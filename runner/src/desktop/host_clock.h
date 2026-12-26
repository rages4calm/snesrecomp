#pragma once

/*
 * host_clock.h — the desktop host's simulation/presentation pacing clock.
 *
 * Two independent deadlines: when the next guest frame is due, and when the
 * next presented frame is due. They coincide for an ordinary host (present
 * every simulated frame). A host with a custom presenter may present at the
 * display's refresh rate while simulating at the guest's, interpolating
 * between simulated frames; `alpha` is the interpolation weight.
 *
 * Debt policy: an ordinary slow frame drops its wall-time debt (the next
 * deadline is re-anchored to now) so the guest never bursts forward to catch
 * up. A game may ask to PRESERVE the debt for phases where bursting is the
 * right thing -- Super Metroid's door transitions, whose non-interactive
 * frames refill the guest-driven audio queue -- through the host descriptor's
 * keep_pacing_debt hook.
 *
 * Moved up from SuperMetroidRecomp's sm_video.c, where it was called SmClock
 * and hardwired to that title's frame rate. Nothing in it was Super Metroid.
 */

#include <stdbool.h>
#include <stdint.h>

#include <retro_presentation/pacing.h>

#ifdef __cplusplus
extern "C" {
#endif

/* NTSC SNES field rate: 21.477272 MHz / (262 * 1364). */
#define SNES_HOST_NTSC_HZ 60.098811862

/* Deadline arithmetic is recomp-presentation-core's RetroFramePacer, in
 * picosecond ticks from the last reset (exact fractional periods, no drift);
 * this unit keeps only the engine's debt policy. The double fields are
 * read-only mirrors in the caller's seconds. */
typedef struct SnesHostClock {
  double next_simulation, next_presentation;
  double simulation_hz, presentation_hz;
  uint64_t simulation_frames, presentations, missed_presentations;
  double origin, period_carry;
  RetroFramePacer simulation, presentation;
  uint64_t simulation_deadline, presentation_deadline;
} SnesHostClock;

void   snes_host_clock_reset(SnesHostClock *c, double now,
                             double simulation_hz, double presentation_hz);
bool   snes_host_clock_simulation_due(const SnesHostClock *c, double now);
/* `elapsed_periods` is how many guest frame periods the simulated frame
 * actually spanned (RtlLastFramePeriods()); a lag frame spans more than one. */
void   snes_host_clock_simulation_done(SnesHostClock *c, double now,
                                       bool preserve_debt, double elapsed_periods);
/* Whole-frame owner: pass the actual dispatch and completion timestamps.
 * A late restart is measured from dispatch, so completed work counts toward
 * the period instead of creating another idle wait. The completion-only API
 * above retains its existing policy for legacy callers without dispatch time. */
void snes_host_clock_simulation_done_from_start(SnesHostClock *c,
    double started_at, double now, bool preserve_debt, double elapsed_periods);
/* Change the guest rate and keep the frame that is already due where it is:
 * the frames after it follow at the new rate, so a switch neither waits nor
 * bursts. (A reset makes the next frame due at once.) */
void   snes_host_clock_set_simulation_hz(SnesHostClock *c, double simulation_hz);
bool   snes_host_clock_presentation_due(const SnesHostClock *c, double now);
/* A picture is due that belongs before the next simulated frame, even if that
 * frame is due too. */
bool   snes_host_clock_presentation_first(const SnesHostClock *c, double now);
/* The display deadline of the picture drawn at `now`. Pass it to alpha: the
 * display shows pictures evenly however unevenly their drawing starts. */
double snes_host_clock_presentation_time(const SnesHostClock *c, double now);
/* A new display rate starts a fresh presentation cadence at `now`. */
void   snes_host_clock_set_presentation_hz(SnesHostClock *c, double now,
                                           double presentation_hz);
void   snes_host_clock_presentation_done(SnesHostClock *c, double now);
double snes_host_clock_alpha(const SnesHostClock *c, double now);
double snes_host_clock_next_deadline(const SnesHostClock *c);

/* Which presentation rate to run at: an explicit fps if it is one the clock
 * supports, else the display's refresh, clamped to a sane range. 0 = display. */
bool   snes_host_valid_fps(unsigned fps);
double snes_host_presentation_hz(unsigned fps, double display_refresh);

/* ---- Capped fast-forward ([General] TurboSpeed) ---------------------------
 *
 * Turbo runs the guest as fast as the host can by default. A cap paces the
 * held-Turbo clock at `multiplier` times the guest's own rate instead
 * (2x = 120.2 Hz for NTSC). */
#define SNES_HOST_TURBO_SPEED_MAX 16
/* True for the speeds TurboSpeed accepts: 0 (uncapped) or 2..16. */
bool   snes_host_turbo_speed_valid(unsigned multiplier);
/* The rate held turbo is paced at: simulation_hz * multiplier, or 0 for
 * "as fast as possible" (multiplier 0, 1, out of range, or a bad rate). */
double snes_host_turbo_hz(double simulation_hz, unsigned multiplier);
/* Held-turbo frame completion. At 16x a frame is due every 1.04 ms, so the
 * timer's wake-up overshoot and the turbo present are a large share of each
 * period; dropping them (the ordinary policy) ran 16x at about 12x. Capped
 * turbo keeps what a late frame owes, up to SNES_HOST_TURBO_DEBT_PERIODS
 * turbo periods: no long catch-up burst after a pause or a hitch. */
#define SNES_HOST_TURBO_DEBT_PERIODS 4
void   snes_host_clock_turbo_done(SnesHostClock *c, double now,
                                  double elapsed_periods);

/* ---- Refresh lock ([Graphics] FramePacing = lock) ------------------------
 *
 * A fixed-rate display shows each presented frame for a whole number of
 * refreshes. 60.0988 Hz content on a 60 Hz panel is close enough that vsync
 * back-pressure absorbs the difference; on 120/180/240 Hz the timer-paced
 * frame lands on 2 refreshes almost always and on 1 or 3 once every ~10 s, a
 * visible hitch. The lock instead holds every guest frame for exactly N
 * refreshes (swap interval N) and lets the game run at refresh/N, at most
 * `tolerance` (relative) away from its own rate. The audio consumer is told
 * the new production rate (RtlAudioSetPaceScale) so it neither starves nor
 * overflows. */
#define SNES_HOST_REFRESH_LOCK_TOLERANCE 0.004  /* 0.4%: inside the audio servo */
#define SNES_HOST_REFRESH_LOCK_MAX 8
/* The timer still runs while locked, this much faster than refresh/N, as a
 * floor: presents that block on the display always reach it late, so it
 * never waits; presents that do not block (vsync forced off in the driver,
 * an occluded window) cannot run the game more than 5% fast. */
#define SNES_HOST_REFRESH_LOCK_FLOOR 1.05

/* Refreshes per guest frame (1..max_refreshes) for which refresh_hz / N is
 * within `tolerance` of simulation_hz, or 0 when no whole number is. */
unsigned snes_host_refresh_lock(double refresh_hz, double simulation_hz,
                                double tolerance, unsigned max_refreshes);

/* Watches the present cadence while locked. A present that blocks on the
 * display returns about once per expected period; if the mean interval runs
 * well short of that, the driver is not waiting and the lock is not real. */
typedef struct SnesHostLockMonitor {
  double last, mean;   /* last present; mean interval, s */
  double ratio;        /* mean of interval / expected */
  unsigned samples;
  unsigned slow_run;   /* consecutive intervals at SLOW_RATIO or more */
} SnesHostLockMonitor;
/* An interval this many expected periods or more is a missed refresh: the
 * frame waited for the next one. SLOW_RUN of them in a row means presents
 * have settled at two refreshes each and the game runs at half speed; an
 * occasional miss (a noisy machine) never makes a run that long. */
#define SNES_HOST_PACING_SLOW_RATIO 1.5
#define SNES_HOST_PACING_SLOW_RUN 30
void snes_host_lock_monitor_reset(SnesHostLockMonitor *m);
/* Note one completed present; `expected_period` is what this interval
 * should be (the caller scales it by the frame's guest periods, so a lag
 * frame is not "slow"). Returns false once the lock has evidently failed:
 * 30+ presents with a mean ratio under 0.85 (presents do not block), or a
 * slow run (snes_host_lock_monitor_slow). A gap of more than four periods
 * (a pause, a menu) restarts the measurement. */
bool snes_host_lock_monitor_note(SnesHostLockMonitor *m, double now,
                                 double expected_period);
/* True once SNES_HOST_PACING_SLOW_RUN presents in a row missed a refresh. */
bool snes_host_lock_monitor_slow(const SnesHostLockMonitor *m);

/* Retry back-off after a pacing fallback: the first hold is RETRY_MIN
 * seconds; a fallback within STABLE seconds of the last retry doubles it,
 * up to RETRY_MAX, so a machine that cannot make the refresh pays one short
 * slow stretch per hold instead of oscillating. `held_for` is how long the
 * mode held since the last retry (a large value: it held, start over). */
#define SNES_HOST_PACING_RETRY_MIN 10.0
#define SNES_HOST_PACING_RETRY_MAX 240.0
#define SNES_HOST_PACING_STABLE 60.0
double snes_host_pacing_backoff(double previous, double held_for);

/* ---- Vsync on a display near the game's rate -----------------------------
 *
 * Vsync On (or Adaptive, which the presenter turns into On where the driver
 * lacks it) is kept only for a display within SNES_HOST_VSYNC_NEAR_HZ of the
 * game's rate. If a frame then takes just over one refresh, every present
 * waits for the next one and the game runs at exactly half speed. The
 * fallback watches the present cadence and turns vsync off (the timer paces,
 * as on any other display) once presents settle at about two refreshes,
 * holding it off for a back-off period before trying again. */
#define SNES_HOST_VSYNC_NEAR_HZ 1.5
bool snes_host_vsync_near_rate(double refresh_hz, double simulation_hz);

typedef struct SnesHostVsyncFallback {
  SnesHostLockMonitor monitor;
  double until;        /* vsync off until then; 0: not in force */
  double backoff;      /* length of the last hold, s */
  double retried_at;   /* when vsync was last given back, 0 never */
  unsigned fallbacks;
} SnesHostVsyncFallback;
void snes_host_vsync_fallback_reset(SnesHostVsyncFallback *f);
/* Is the fallback in force at `now`? Gives vsync back once the hold ends. */
bool snes_host_vsync_fallback_update(SnesHostVsyncFallback *f, double now);
/* Note one present made with vsync in force; `expected_period` as for the
 * lock monitor (refresh period times the frame's guest periods). Returns
 * true when this present engages the fallback. */
bool snes_host_vsync_fallback_note(SnesHostVsyncFallback *f, double now,
                                   double expected_period);
/* Engage now on outside evidence (a refresh lock released as slow). */
void snes_host_vsync_fallback_engage(SnesHostVsyncFallback *f, double now);

/* ---- Vsync-aligned decoupled presentation (presentation_vsync hook) -------
 *
 * A title that decouples presentation (presentation_hz) and opts in to
 * presentation_vsync presents with swap interval 1, once per display
 * refresh, and interpolates each present for the moment it will be scanned
 * out rather than the moment it was dispatched. That moment comes from this
 * estimator, which phase-locks to the host's own present-return times: a
 * blocking swap with interval 1 (and glFinish) returns at a vblank. The
 * display's reported refresh (SDL mode, DWM) is used only as a hint for the
 * period: at 240 Hz DWM's vblank timestamp was measured several refreshes
 * stale (docs/FRAME_PACING.md), so it is never used for phase.
 *
 * Model: vblank k of the current epoch is at anchor + k * period. Samples are
 * the present-return times with their vblank index. The period is the median
 * of 32 pairwise slopes across the sample window and the anchor the median
 * of the per-sample offsets, so late returns (a scheduling hiccup) and missed
 * refreshes (an index that skips) do not move the fit. A return more than a
 * quarter refresh off the fit is rejected; six of the last sixteen (the
 * refresh rate changed under us), a gap of more than 0.5 s, or a new hint more than 0.5%
 * off the old one start a new epoch. A new epoch takes its period from the
 * hint when the first eight return intervals are a whole multiple of it,
 * else from their median (the hint was wrong). */
#define SNES_HOST_VBLANK_SAMPLES 64
#define SNES_HOST_VBLANK_WARMUP 8    /* samples before the period is checked */
#define SNES_HOST_VBLANK_FITTED 16   /* samples before the fit is trusted */

typedef struct SnesHostVblankEstimator {
  double hint;         /* refresh period the display reports, s (0: unknown) */
  double period;       /* estimated refresh period, s */
  double anchor;       /* time of vblank index 0 in this epoch */
  double jitter;       /* median |residual| of the fit, s */
  double t[SNES_HOST_VBLANK_SAMPLES];
  int64_t k[SNES_HOST_VBLANK_SAMPLES];
  unsigned count, head;          /* ring of accepted samples; head = next slot */
  double last_t;                 /* last accepted sample */
  int64_t last_k;
  unsigned misfits;              /* the last 16 samples, 1 = rejected */
  bool fitted;
  uint64_t samples, rejected, epochs;
} SnesHostVblankEstimator;

void   snes_host_vblank_reset(SnesHostVblankEstimator *e, double hint_period);
/* A new refresh-period hint (the 0.25 s display check). A change of more
 * than 0.5% (another display, a mode change) starts a new epoch. */
void   snes_host_vblank_set_hint(SnesHostVblankEstimator *e, double hint_period);
/* Note one present's return time. */
void   snes_host_vblank_note(SnesHostVblankEstimator *e, double returned_at);
bool   snes_host_vblank_fitted(const SnesHostVblankEstimator *e);
/* The period predictions use: the fit, else the epoch's seed, else the hint. */
double snes_host_vblank_period(const SnesHostVblankEstimator *e);
/* The first predicted vblank at or after `at`. Before the fit, the grid runs
 * from the last return at the seed period; with no sample at all, `at`. */
double snes_host_vblank_next(const SnesHostVblankEstimator *e, double at);

/* One step of the presentation loop. `scanout` is the vblank the next present
 * should land on: the first one at least `margin` (the time a present needs)
 * after `now`. When that refresh already has a present (`last_scanout`, 0 for
 * none), `present` is false: wait until `wait_until`, then plan again, rather
 * than queue a second present for one refresh. It is also false while the
 * vblank before `scanout` is still ahead and the margin is under a refresh:
 * a present dispatched then could land a refresh early with the wrong alpha.
 * `skipped` counts refreshes
 * since the last present that got none. */
typedef struct SnesHostVsyncPlan {
  double scanout, wait_until;
  unsigned skipped;
  bool present;
} SnesHostVsyncPlan;
SnesHostVsyncPlan snes_host_vsync_plan(const SnesHostVblankEstimator *e, double now,
                                       double margin, double last_scanout);
/* After a present dispatched at `dispatched_at` for `scanout` returned at
 * `returned_at`: note the return in the estimator when the present blocked,
 * that is when it took a quarter refresh or more, or came back no earlier
 * than a quarter refresh before its scanout. A blocking present that comes
 * back far from the fit is still noted: enough of those start a new epoch at
 * the phase the presenter really waits for. A present that came back at once
 * and well before its scanout did not wait for the display (a flip queue
 * with room, vsync forced off, an occluded window): its return is not a
 * vblank, so the predicted grid point is noted instead, and the plan keeps
 * such presents on the grid rather than spinning. Returns whether the
 * present blocked. */
bool snes_host_vsync_presented(SnesHostVblankEstimator *e, double dispatched_at,
                               double scanout, double returned_at);
/* Adapt the margin: grow it when a present returned a refresh or more after
 * its predicted scanout (it missed), cut it by half a refresh when it came
 * back half a refresh or more early (the margin was too long, or presents do
 * not block), shrink it slowly otherwise. Kept within
 * [min(0.5 ms, period / 4), 2.5 periods]: a present that takes longer than a
 * refresh needs a margin that long to land where planned. A margin of 0
 * starts at period / 4. */
double snes_host_vsync_margin(double margin, double period, double scanout,
                              double returned_at);


/* ---- Automatic frame delay ([General] AutoFrameDelay) ---------------------
 *
 * With vsync pacing the game, a present returns at a vblank, the next frame
 * reads its input at once, finishes a few milliseconds later and then waits
 * most of a refresh to be seen. The frame delay moves that wait in front of
 * the input: start the frame at
 *     next vblank - (longest recent frame + margin)
 * so the picture is the same but the input it shows is newer.
 *
 * It needs to know when vblanks happen (SnesHostVblankEstimator, fed by the
 * returns of blocking presents) and how long frames take (the longest of the
 * last WORK_FRAMES, from the planned start to the buffer swap). A slow or
 * missed frame cuts the delay before the very next frame; it comes back by
 * RESTORE seconds per frame. Repeated misses (or one the CPU time does not
 * explain) also set a floor under the lead, for a hold that doubles while
 * misses keep coming
 * (snes_host_pacing_backoff), so a game with a regular heavy frame settles on
 * a delay that fits it rather than missing once per spike.
 *
 * Only for one refresh per game frame: a display within
 * SNES_HOST_REFRESH_LOCK_TOLERANCE of the game's rate. On any other display
 * the timer paces the game and input is already read right after its wait.
 * Every frame still aims at its own vblank, so the game cannot run faster
 * than the display while the delay is in force. */
#define SNES_HOST_FRAME_DELAY_WORK_FRAMES 64
#define SNES_HOST_FRAME_DELAY_MARGIN 0.0015     /* swap this long before the vblank */
#define SNES_HOST_FRAME_DELAY_RESTORE 0.00005   /* 50 us a frame: 3 ms a second */
#define SNES_HOST_FRAME_DELAY_WAITED 16         /* blocking presents before trusting */
#define SNES_HOST_FRAME_DELAY_EARLY 8           /* early returns before giving up */

typedef struct SnesHostFrameDelay {
  double margin;
  double work[SNES_HOST_FRAME_DELAY_WORK_FRAMES];
  unsigned work_count, work_head;
  double delay;            /* start this long after a vblank, s */
  double scanout;          /* vblank of the last present, 0 none */
  double target;           /* vblank the frame in progress aims at, 0: not in force */
  double owed;             /* guest periods not yet given a refresh */
  unsigned waited_run, early_run;
  double held_lead, held_until;      /* lead floor after a miss */
  double hold, released_at;          /* its length; when it last ran out */
  double missed_at;
  double off_until, off_hold, on_since;   /* presents did not wait: give up a while */
  uint64_t frames, missed, given_up;
  double delay_sum;        /* over `frames`, for the mean */
} SnesHostFrameDelay;

/* One refresh per game frame on this display? */
bool   snes_host_frame_delay_rate_ok(double refresh_hz, double simulation_hz);
/* Forget everything but the counters. margin 0: the default. */
void   snes_host_frame_delay_reset(SnesHostFrameDelay *d, double margin);
/* The frame chain was broken (a menu, a pause, a frame not presented): the
 * next frame is not delayed. What was learned about work stays. */
void   snes_host_frame_delay_idle(SnesHostFrameDelay *d);
/* When the next frame should read its input and start. False: the delay is
 * not in force (no trustworthy vblank estimate, no recent present) and the
 * caller paces as usual. True with *start_at <= now: run now. May be called
 * again after the wait. */
bool   snes_host_frame_delay_plan(SnesHostFrameDelay *d, const SnesHostVblankEstimator *e,
                                  double now, double *start_at);
/* After the frame's present. `started_at`: the planned start if the caller
 * waited for it (a late wake-up is then counted as work), else when the frame
 * really started. `swap_at`: the buffer swap was called, rendering done.
 * `returned_at`: it returned. `periods`: guest periods the frame spanned.
 * Feeds the estimator. */
void   snes_host_frame_delay_presented(SnesHostFrameDelay *d, SnesHostVblankEstimator *e,
                                       double started_at, double swap_at,
                                       double returned_at, double periods);

#ifdef __cplusplus
}
#endif
