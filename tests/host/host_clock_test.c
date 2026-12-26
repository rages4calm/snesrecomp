/*
 * host_clock_test.c — the desktop host's pacing clock (runner/src/desktop/
 * host_clock.c), checked in isolation.
 *
 * These cases came up from SuperMetroidRecomp with the clock itself. Each one
 * is a bug that shipped: a lag frame that made the next N frames burst, a
 * paused window whose wall-time debt was repaid as a sprint, a loader whose
 * 18 hardware periods were counted a second time as 17 extra iterations.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>

#include "host_clock.h"

#ifdef SNES_TEST_REFERENCE_CLOCK
#define COMPLETE(c, start, now, debt, periods) \
  ((void)(start), snes_host_clock_simulation_done(c, now, debt, periods))
#else
#define COMPLETE snes_host_clock_simulation_done_from_start
#endif

static void completed_work_is_not_idle(double work, double present) {
  SnesHostClock c;
  snes_host_clock_reset(&c, 0, SNES_HOST_NTSC_HZ, 60);
  double now=0, idle=0;
  for(unsigned i=0;i<120;++i) {
    if(now<c.next_simulation) {idle+=c.next_simulation-now;now=c.next_simulation;}
    double started=now;now+=work;
    COMPLETE(&c,started,now,false,1);now+=present;
  }
  printf("host work=%.3f present=%.3f: wall=%.6f idle=%.6f fps=%.3f\n",
      work,present,now,idle,120/now);
  assert(idle<1e-9 && fabs(now-120*(work+present))<1e-9);
}

/* ---- Vsync-aligned presentation ------------------------------------------ */

static unsigned long long g_rng = 0x9e3779b97f4a7c15ull;
static double rnd(void) {                 /* deterministic, [0, 1) */
  g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull;
  return (double)(g_rng >> 11) / 9007199254740992.0;
}

/* A synthetic display: vblank k at phase + k * period. A present that blocks
 * returns at its vblank plus latency and scheduling jitter, now and then a
 * millisecond and a half late. */
typedef struct Display {
  double period, phase, latency;
  double jump_at, jump;   /* from jump_at on, vblanks are `jump` later */
} Display;
static double phase_of(const Display *d, double at) {
  return d->jump_at > 0 && at >= d->jump_at ? d->phase + d->jump : d->phase;
}
static double vblank_at(const Display *d, double k) {
  double t = d->phase + k * d->period;
  return t + (phase_of(d, t) - d->phase);
}
static double first_vblank(const Display *d, double at) {
  return ceil((at - phase_of(d, at)) / d->period - 1e-12);
}
static double returned_at(const Display *d, double k) {
  double late = rnd() < 0.03 ? 0.0015 : 0;
  return vblank_at(d, k) + d->latency + rnd() * 0.0006 + late;
}

/* Feed `n` returns, missing a refresh 2% of the time. Returns the last index. */
static double feed(SnesHostVblankEstimator *e, const Display *d, double k, int n) {
  for (int i = 0; i < n; ++i) {
    k += rnd() < 0.02 ? 2 : 1;
    snes_host_vblank_note(e, returned_at(d, k));
  }
  return k;
}

/* The fit predicts the next vblank (as the host sees it: vblank + latency +
 * median jitter) within a tenth of a refresh, at the true period. */
static void check_fit(const SnesHostVblankEstimator *e, const Display *d, double k,
                      const char *what) {
  double next = snes_host_vblank_next(e, vblank_at(d, k) + 0.3 * d->period);
  double want = vblank_at(d, k + 1) + d->latency + 0.0003;
  double period_error = snes_host_vblank_period(e) / d->period - 1;
  printf("vblank %-28s period %.6f ms (%+.4f%%), next vblank off by %+.3f ms, "
         "jitter %.3f ms, epochs %llu, rejected %llu\n", what,
         snes_host_vblank_period(e) * 1000, period_error * 100, (next - want) * 1000,
         e->jitter * 1000, (unsigned long long)e->epochs, (unsigned long long)e->rejected);
  assert(snes_host_vblank_fitted(e));
  assert(fabs(period_error) < 1e-3);
  assert(fabs(next - want) < 0.1 * d->period);
}

/* The whole presentation loop against a synthetic display: simulation on
 * the host clock, presents planned by snes_host_vsync_plan, blocking (or not)
 * at the display's vblanks. */
typedef struct LoopStats {
  unsigned presents, refreshes, double_presents, wrong_vblank, unblocked, even_steps, steps;
  unsigned long long sim_frames;
} LoopStats;
static LoopStats run_loop(Display d, double hint_period, bool blocking, double seconds,
                          double sim_cost, double present_cost) {
  const double sim = SNES_HOST_NTSC_HZ, warm = 2.0;
  SnesHostClock c;
  snes_host_clock_reset(&c, 0, sim, 1 / d.period);
  SnesHostVblankEstimator e;
  snes_host_vblank_reset(&e, hint_period);
  LoopStats s = {0};
  double now = 0, margin = 0, last_scanout = 0, last_alpha = -1, last_vblank = -1;
  unsigned long long last_frame = ~0ull;
  double first_counted = -1, last_counted = -1;
  while (now < seconds) {
    if (!(margin > 0)) margin = snes_host_vsync_margin(0, snes_host_vblank_period(&e), 0, 0);
    SnesHostVsyncPlan plan = snes_host_vsync_plan(&e, now, margin, last_scanout);
    assert(plan.scanout >= now);
    if (snes_host_clock_simulation_due(&c, plan.scanout)) {
      double started = now;
      now += sim_cost * (rnd() < 0.05 ? 3 : 1);
      snes_host_clock_simulation_done_from_start(&c, started, now, false, 1);
      continue;
    }
    if (!plan.present) {
      assert(plan.wait_until >= now - 1e-12 && plan.wait_until < plan.scanout);
      now = plan.wait_until;
      continue;
    }
    double alpha = snes_host_clock_alpha(&c, plan.scanout);
    assert(alpha >= 0 && alpha <= 1);
    if (c.simulation_frames == last_frame) {
      assert(alpha >= last_alpha - 1e-12);          /* monotonic within a game frame */
      if (now > warm) {
        ++s.steps;
        double want = (plan.scanout - last_scanout) * sim;
        if (fabs((alpha - last_alpha) - want) < 0.05 * want) ++s.even_steps;
      }
    }
    last_frame = c.simulation_frames;
    last_alpha = alpha;
    double vblank = first_vblank(&d, now + present_cost);
    double returned = blocking ? returned_at(&d, vblank) : now + present_cost;
    if (now > warm) {
      ++s.presents;
      if (blocking && vblank == last_vblank) ++s.double_presents;
      /* The vblank the estimate expected for this present is the real one. */
      if (blocking && floor((plan.scanout - d.latency - 0.0003 - phase_of(&d, plan.scanout)) /
                            d.period + 0.5) != vblank)
        ++s.wrong_vblank;
      if (first_counted < 0) first_counted = vblank;
      last_counted = vblank;
    }
    last_vblank = vblank;
    margin = snes_host_vsync_margin(margin, snes_host_vblank_period(&e), plan.scanout, returned);
    bool blocked = snes_host_vsync_presented(&e, now, plan.scanout, returned);
    if (now > warm && blocking && !blocked) ++s.unblocked;
    last_scanout = plan.scanout;
    now = returned;
  }
  s.refreshes = first_counted >= 0 ? (unsigned)(last_counted - first_counted + 1) : 0;
  s.sim_frames = c.simulation_frames;
  printf("vsync loop %.2f Hz (hint %.2f Hz, %s): %u presents / %u refreshes, %u doubled, "
         "%u wrong vblank, %u seen as not blocking, %u/%u even alpha steps, %llu game frames in %.0f s, "
         "%llu epochs\n",
         1 / d.period, hint_period > 0 ? 1 / hint_period : 0,
         blocking ? "blocking" : "not blocking", s.presents, s.refreshes, s.double_presents,
         s.wrong_vblank, s.unblocked, s.even_steps, s.steps, s.sim_frames, seconds,
         (unsigned long long)e.epochs);
  return s;
}

static void vsync_aligned_presentation(void) {
  /* Convergence: 240 Hz (really 239.76) with jitter, late returns, misses. */
  Display d = {.period = 1001.0 / 240000, .phase = 0.001234, .latency = 0.0002};
  SnesHostVblankEstimator e;
  snes_host_vblank_reset(&e, 1.0 / 240);
  double k = feed(&e, &d, 100, 300);
  check_fit(&e, &d, k, "239.76 Hz, hint 240:");
  assert(e.epochs == 0);

  /* The refresh changes and nobody says so: eight misfits start an epoch
   * whose period comes from the returns themselves (the hint is wrong). */
  Display d144 = {.period = 1.0 / 144, .phase = vblank_at(&d, k) + 0.0021, .latency = 0.0002};
  k = feed(&e, &d144, 0, 200);
  check_fit(&e, &d144, k, "to 144 Hz, stale hint:");
  assert(e.epochs >= 1);

  /* The 0.25 s display check reports the change: converged within 24. */
  snes_host_vblank_set_hint(&e, 1.0 / 74.97);
  Display d75 = {.period = 1 / 74.97, .phase = vblank_at(&d144, k) + 0.003, .latency = 0.0002};
  k = feed(&e, &d75, 0, 24);
  check_fit(&e, &d75, k, "to 74.97 Hz, hint updated:");

  /* A hint far off from the start (DWM reporting another monitor): 240 Hz
   * returns with a 60 Hz hint. */
  snes_host_vblank_reset(&e, 1.0 / 60);
  k = feed(&e, &d, 0, 100);
  check_fit(&e, &d, k, "240 Hz, 60 Hz hint:");

  /* A pause longer than 0.5 s restarts the phase, and it re-fits. */
  snes_host_vblank_reset(&e, 1.0 / 144);
  k = feed(&e, &d144, 0, 100);
  unsigned long long epochs = e.epochs;
  k = feed(&e, &d144, k + 300, 40);
  assert(e.epochs == epochs + 1);
  check_fit(&e, &d144, k, "144 Hz after a 2 s pause:");

  /* Nothing to go on: the next vblank is "now", and garbage is ignored. */
  snes_host_vblank_reset(&e, NAN);
  assert(snes_host_vblank_next(&e, 1.5) == 1.5);
  snes_host_vblank_note(&e, NAN);
  assert(e.count == 0);

  /* Margin: grows on a miss, decays otherwise, stays in range. */
  double m = snes_host_vsync_margin(0, 0.004, 0, 0);
  assert(fabs(m - 0.001) < 1e-12);
  double grown = snes_host_vsync_margin(m, 0.004, 1.0, 1.004);
  assert(grown > m && grown <= 0.002);
  assert(snes_host_vsync_margin(grown, 0.004, 1.0, 1.0002) < grown);
  for (int i = 0; i < 100000; ++i) m = snes_host_vsync_margin(m, 0.004, 1.0, 1.0002);
  assert(fabs(m - 0.0005) < 1e-12);

  /* The loop: one present per refresh, at the vblank predicted, alpha in
   * [0, 1], monotonic within a game frame and stepping evenly. */
  static const struct { double hz, hint; } kLoops[] = {
    {239.76, 240}, {144, 144}, {74.97, 75}, {120, 120},
    {165, 165}, {60, 60},
  };
  for (size_t i = 0; i < sizeof(kLoops) / sizeof(kLoops[0]); ++i) {
    Display ld = {.period = 1 / kLoops[i].hz, .phase = 0.0007, .latency = 0.0002};
    LoopStats s = run_loop(ld, 1 / kLoops[i].hint, true, 10, 0.0012, 0.0006);
    assert(s.double_presents == 0);
    assert(s.presents >= 0.98 * s.refreshes);
    assert(s.wrong_vblank <= s.presents / 50 && s.unblocked <= s.presents / 50);
    assert(s.even_steps >= 0.95 * s.steps);
    assert(s.sim_frames >= 598 && s.sim_frames <= 602);
  }
  /* The vblank phase moves under a running loop (the window went to another
   * display at the same rate): a new epoch locks on to it. */
  {
    Display ld = {.period = 1 / 144.0, .phase = 0.0007, .latency = 0.0002,
                  .jump_at = 5.0, .jump = 0.45 / 144};
    LoopStats s = run_loop(ld, 1 / 144.0, true, 10, 0.0012, 0.0006);
    assert(s.double_presents == 0);
    assert(s.wrong_vblank <= s.presents / 50 && s.unblocked <= s.presents / 50);
  }
  /* Presents that take longer than a refresh land on every other one. */
  {
    Display ld = {.period = 1 / 240.0, .phase = 0.0007, .latency = 0.0002};
    LoopStats s = run_loop(ld, 1 / 240.0, true, 10, 0.0012, 0.005);
    assert(s.double_presents == 0);
    assert(s.presents >= 0.45 * s.refreshes && s.presents <= 0.55 * s.refreshes);
    assert(s.wrong_vblank <= s.presents / 50 && s.unblocked <= s.presents / 50);
    assert(s.even_steps >= 0.95 * s.steps);
  }
  /* Presents that do not block (vsync off in the driver, a hidden desktop):
   * the plan paces them on the predicted grid instead of spinning. */
  Display nb = {.period = 1 / 144.0, .phase = 0, .latency = 0};
  LoopStats s = run_loop(nb, 1 / 144.0, false, 10, 0.0012, 0.0006);
  assert(s.presents >= 0.97 * 144 * 8 && s.presents <= 1.01 * 144 * 8);
  assert(s.sim_frames >= 598 && s.sim_frames <= 602);
}

/* ---- Automatic frame delay ----------------------------------------------- */

/* A lockstep game with vsync on, driven the way the host's main loop does it,
 * against a simulated display. The frame reads its input when it starts, runs
 * for the CPU cost, swaps, and the swap returns at the first vblank at least
 * `gpu` after it. No driver queue is modelled, with or without the delay. */
typedef struct DelayCase {
  const char *what;
  double hz, hint_hz, wander;      /* real rate; reported rate; slow drift, relative */
  double work, work_jitter;        /* s; plus 0..work_jitter, uniform */
  double spike, spike_every;       /* a frame this long, this often; s */
  double gpu, wake_late;           /* s; 0..wake_late timer overshoot */
  bool unblocked;                  /* swaps return at once */
  bool lag;                        /* one frame in 50 spans two periods */
} DelayCase;
typedef struct DelayResult {
  double mean, p95, max, fps;      /* input to vblank, s; game frames a second */
  unsigned frames, missed;         /* refreshes that got no new frame */

} DelayResult;

static int by_value(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static DelayResult run_delay(const DelayCase *c, bool on, double seconds, double count_from,
                             SnesHostFrameDelay *out) {
  static double seen[20000];
  const double sim = SNES_HOST_NTSC_HZ;
  g_rng = 0x9e3779b97f4a7c15ull;
  SnesHostClock clock;
  SnesHostVblankEstimator e;
  SnesHostFrameDelay d = {0};
  snes_host_clock_reset(&clock, 0, sim, sim);
  snes_host_vblank_reset(&e, 1 / c->hint_hz);
  snes_host_frame_delay_reset(&d, 0);
  DelayResult r = {0};
  double now = 0, vblank = 0.004, next_spike = c->spike_every > 0 ? c->spike_every : INFINITY;
  double planned = 0, last_shown = 0, sum = 0, first = 0, owed_periods = 1;
  while (now < seconds) {
    double start_at = 0;
    bool forced = on && snes_host_frame_delay_plan(&d, &e, now, &start_at);
    if (forced ? start_at > now : !snes_host_clock_simulation_due(&clock, now)) {
      now = (forced ? start_at : clock.next_simulation) + rnd() * c->wake_late;
      planned = forced ? start_at : 0;
      continue;
    }
    double input_at = now, periods = c->lag && rnd() < 0.02 ? 2 : 1;
    double work = c->work + rnd() * c->work_jitter;
    if (now >= next_spike) { work = c->spike; next_spike += c->spike_every; }
    now += work;
    double swap_at = now, shown;
    /* Vblanks: a period that wanders by +-wander over 20 s. */
    while (vblank < swap_at + c->gpu)
      vblank += (1 + c->wander * sin(vblank * 6.283185307 / 20)) / c->hz;
    shown = vblank;
    now = c->unblocked ? swap_at + 0.0001
                       : shown + 0.0001 + rnd() * 0.0002 + (rnd() < 0.01 ? 0.001 : 0);
    if (on) {
      snes_host_frame_delay_presented(&d, &e, planned > 0 ? planned : input_at, swap_at, now, periods);
      assert(d.delay >= 0 && d.delay <= 1 / c->hz);
    }
    planned = 0;
    if (forced)
      clock.next_simulation = d.scanout > 0 ? d.scanout - 1 / c->hz : input_at;
    snes_host_clock_simulation_done_from_start(&clock, input_at, swap_at, false, periods);
    if (input_at >= count_from && r.frames < 20000) {
      if (first == 0) first = input_at;
      else r.missed += (unsigned)fmax(0, floor((shown - last_shown) * c->hz + 0.5) - owed_periods);
      seen[r.frames++] = shown - input_at;
      sum += shown - input_at;
    }
    owed_periods = periods;
    last_shown = shown;
  }
  assert(r.frames > 100);
  r.fps = (r.frames - 1) / (last_shown - first);
  r.mean = sum / r.frames;
  qsort(seen, r.frames, sizeof(seen[0]), by_value);
  r.p95 = seen[(unsigned)(0.95 * (r.frames - 1))];
  r.max = seen[r.frames - 1];
  if (out) *out = d;
  return r;
}

static void automatic_frame_delay(void) {
  assert(snes_host_frame_delay_rate_ok(60, SNES_HOST_NTSC_HZ));
  assert(snes_host_frame_delay_rate_ok(60000.0 / 1001, SNES_HOST_NTSC_HZ));
  assert(snes_host_frame_delay_rate_ok(50, 50.007));                       /* PAL */
  const double others[] = {0, 48, 50, 61, 74.97, 75, 100, 120, 144, 165, 240};
  for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
    assert(!snes_host_frame_delay_rate_ok(others[i], SNES_HOST_NTSC_HZ));

  /* Nothing is known at the start, and after a pause nothing is assumed. */
  SnesHostFrameDelay d = {0};
  SnesHostVblankEstimator e;
  double at = 0;
  snes_host_frame_delay_reset(&d, 0);
  snes_host_vblank_reset(&e, 1.0 / 60);
  assert(!snes_host_frame_delay_plan(&d, &e, 1, &at));

  static const DelayCase cases[] = {
    {"light, 60.000 Hz", 60, 60, 0, 0.002, 0.001, 0, 0, 0.0002, 0.0005, false, false},
    {"light, 59.94 Hz", 60000.0 / 1001, 60, 0, 0.002, 0.001, 0, 0, 0.0002, 0.0005, false, false},
    {"medium, 60 Hz", 60, 60, 0, 0.005, 0.002, 0, 0, 0.0002, 0.0005, false, false},
    {"heavy, 60 Hz", 60, 60, 0, 0.012, 0.002, 0, 0, 0.0002, 0.0005, false, false},
    {"refresh drifts +-0.1%", 60, 60, 0.001, 0.003, 0.001, 0, 0, 0.0002, 0.0005, false, false},
    {"12 ms frame every 5 s", 60, 60, 0, 0.003, 0.001, 0.012, 5, 0.0002, 0.0005, false, false},
    {"25 ms frame every 5 s", 60, 60, 0, 0.003, 0.001, 0.025, 5, 0.0002, 0.0005, false, false},
    {"6 ms unseen GPU work", 60, 60, 0, 0.003, 0.001, 0, 0, 0.006, 0.0005, false, false},
    {"lag frames, 2 periods", 60, 60, 0, 0.003, 0.001, 0, 0, 0.0002, 0.0005, false, true},
  };
  for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    const DelayCase *c = &cases[i];
    const double seconds = 130, from = 10;
    DelayResult off = run_delay(c, false, seconds, from, NULL);
    DelayResult on = run_delay(c, true, seconds, from, &d);
    printf("frame delay (SIMULATED) %-22s input to vblank mean/p95/max: off %5.2f/%5.2f/%5.2f ms, "
           "on %5.2f/%5.2f/%5.2f ms; vblanks missed %u -> %u of %u; %.3f -> %.3f fps\n", c->what,
           off.mean * 1000, off.p95 * 1000, off.max * 1000, on.mean * 1000, on.p95 * 1000,
           on.max * 1000, off.missed, on.missed, on.frames, off.fps, on.fps);
    assert(d.frames > 0.95 * on.frames && d.given_up == 0);
    assert(on.mean < off.mean);
    if (i < 6) assert(on.mean < c->work + c->work_jitter + 0.0045 || c->spike > 0);
    assert(on.missed <= off.missed + 8);
    assert(fabs(on.fps - off.fps) < 0.2);
  }

  /* A slow frame cuts the delay before the next one; it comes back slowly. */
  {
    const double p = 1.0 / 60;
    snes_host_frame_delay_reset(&d, 0);
    snes_host_vblank_reset(&e, p);
    double t = 0;
    for (int i = 0; i < 1000; ++i) {       /* 3 ms frames until settled */
      bool on = snes_host_frame_delay_plan(&d, &e, t, &at);
      double start = on && at > t ? at : t;
      t += p;
      snes_host_frame_delay_presented(&d, &e, start, start + 0.003, t, 1);
    }
    const double settled = d.delay;
    assert(fabs(settled - (p - 0.003 - SNES_HOST_FRAME_DELAY_MARGIN)) < 1e-6);
    assert(snes_host_frame_delay_plan(&d, &e, t, &at));
    t += p;                                 /* one 4.4 ms frame: still in time */
    snes_host_frame_delay_presented(&d, &e, at, at + 0.0044, t, 1);
    assert(d.missed == 0 && fabs(settled - d.delay - 0.0014) < 1e-6);
    for (int i = 0; i < 64 + 10; ++i) {
      const double before = d.delay;
      assert(snes_host_frame_delay_plan(&d, &e, t, &at));
      t += p;
      snes_host_frame_delay_presented(&d, &e, at, at + 0.003, t, 1);
      assert(d.delay - before <= SNES_HOST_FRAME_DELAY_RESTORE + 1e-12);
    }
    assert(d.delay > settled - 0.0014 && d.delay < settled);
    /* A menu: the frame after it is not delayed; nor is one after a stall. */
    assert(!snes_host_frame_delay_plan(&d, &e, t + 0.2, &at));
    snes_host_frame_delay_idle(&d);
    assert(!snes_host_frame_delay_plan(&d, &e, t, &at));
  }

  /* Swaps that never wait (vsync forced off in the driver, a hidden window):
   * never in force, and the timer's own rate. */
  DelayCase free_run = cases[0];
  free_run.unblocked = true;
  DelayResult loose = run_delay(&free_run, true, 60, 5, &d);
  assert(d.frames == 0 && fabs(loose.fps - SNES_HOST_NTSC_HZ) < 0.05);

  /* Swaps stop waiting while the delay is in force: it gives up within a few
   * frames, never runs the game faster, and retries only after a hold. */
  {
    const double p = 1.0 / 60;
    snes_host_vblank_reset(&e, p);
    d = (SnesHostFrameDelay){0};
    snes_host_frame_delay_reset(&d, 0);
    double t = 0;
    for (int i = 0; i < 600; ++i) {
      bool on = snes_host_frame_delay_plan(&d, &e, t, &at);
      double start = on && at > t ? at : t;
      t += p;
      snes_host_frame_delay_presented(&d, &e, start, start + 0.003, t, 1);
    }
    const double from = t;
    int n = 0;
    while (snes_host_frame_delay_plan(&d, &e, t, &at)) {
      if (at > t) t = at;
      snes_host_frame_delay_presented(&d, &e, t, t + 0.003, t + 0.0031, 1);
      t += 0.0031;
      assert(++n <= SNES_HOST_FRAME_DELAY_EARLY);
    }
    assert(d.given_up == 1 && t - from > (n - 1) * p);
    assert(d.off_until > t + 9);
  }

  /* The reported rate is wrong for the display: not trusted. */
  DelayCase wrong = cases[0];
  wrong.hz = 59;
  run_delay(&wrong, true, 30, 5, &d);
  assert(d.frames == 0);
}

/* Each picture advances the game by the same amount, however uneven the work:
 * the host loop with drawing costs from `least` to `most` seconds. */
static void pictures_move_evenly(double hz, double least, double most) {
  SnesHostClock c;
  snes_host_clock_reset(&c, 0, SNES_HOST_NTSC_HZ, hz);
  double now = 0, last = -1;
  unsigned seed = 1;
  while (c.presentations < 2000) {
    if (snes_host_clock_simulation_due(&c, now) && !snes_host_clock_presentation_first(&c, now)) {
      double started = now;
      snes_host_clock_simulation_done_from_start(&c, started, now += 0.0012, false, 1);
    }
    if (snes_host_clock_presentation_due(&c, now)) {
      double at = (double)c.simulation_frames +
                  snes_host_clock_alpha(&c, snes_host_clock_presentation_time(&c, now));
      if (last >= 0) assert(fabs(at - last - SNES_HOST_NTSC_HZ / hz) < 1e-6);
      last = at;
      snes_host_clock_presentation_done(&c, now);
      seed = seed * 1103515245u + 12345u;
      now += least + (most - least) * ((seed >> 16) & 0x7fff) / 32767.0;
    } else {
      now = fmax(now, snes_host_clock_next_deadline(&c));
    }
  }
  assert(c.missed_presentations == 0);
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  vsync_aligned_presentation();
  automatic_frame_delay();
  pictures_move_evenly(119.89, 0.004, 0.008);
  pictures_move_evenly(90, 0.002, 0.010);
  pictures_move_evenly(143.98, 0.003, 0.006);
  /* Slow CPU work and serial guest/presentation work must run at their real
   * capacity; re-anchoring after completion adds an artificial idle period. */
  completed_work_is_not_idle(0.018,0);
  completed_work_is_not_idle(0.011,0.008);
  const double sim = SNES_HOST_NTSC_HZ;
  const unsigned rates[] = {60, 90, 120, 144, 165, 240, 360};
  for (unsigned r = 0; r < sizeof(rates) / sizeof(rates[0]); ++r) {
    SnesHostClock clock;
    snes_host_clock_reset(&clock, 0, sim, rates[r]);
    for (int ms = 0; ms <= 10000; ++ms) {
      double now = ms / 1000.0;
      while (snes_host_clock_simulation_due(&clock, now))
        snes_host_clock_simulation_done(&clock, now, false, 1);
      if (snes_host_clock_presentation_due(&clock, now))
        snes_host_clock_presentation_done(&clock, now);
      double alpha = snes_host_clock_alpha(&clock, now);
      assert(alpha >= 0 && alpha <= 1);
    }
    /* Ten seconds of NTSC frames, whatever the presentation rate. */
    assert(clock.simulation_frames == 601);
    assert(clock.presentations >= rates[r] * 10 - 1 &&
           clock.presentations <= rates[r] * 10 + 1);
  }

  /* Realtime play must discard stalled wall-time debt: five seconds without
   * a simulated frame is one frame, not three hundred. */
  SnesHostClock stalled;
  snes_host_clock_reset(&stalled, 0, sim, 144);
  snes_host_clock_presentation_done(&stalled, 5);
  assert(stalled.simulation_frames == 0 && snes_host_clock_simulation_due(&stalled, 5));
  while (snes_host_clock_simulation_due(&stalled, 5))
    snes_host_clock_simulation_done(&stalled, 5, false, 1);
  assert(stalled.simulation_frames == 1);
  SnesHostClock dispatch;
  snes_host_clock_reset(&dispatch,0,sim,144);
  COMPLETE(&dispatch,5,5,false,1);
  assert(dispatch.simulation_frames==1 && !snes_host_clock_simulation_due(&dispatch,5));
  /* Dropping a late dispatch cannot throw away genuine multi-period guest
   * work; preserve-debt loading still retains its original clock phase. */
  snes_host_clock_reset(&dispatch,0,sim,144);
  COMPLETE(&dispatch,5,5.1,false,18);
  assert(fabs(dispatch.next_simulation-(5+18/sim))<1e-9);
  snes_host_clock_reset(&dispatch,0,sim,144);
  COMPLETE(&dispatch,5,5.1,true,18);
  assert(fabs(dispatch.next_simulation-18/sim)<1e-9);

  /* A title may ask to PRESERVE the debt (a loading phase that refills a
   * guest-driven audio queue) -- then the backlog is repaid in full. */
  SnesHostClock loading;
  snes_host_clock_reset(&loading, 0, sim, 144);
  while (snes_host_clock_simulation_due(&loading, 5))
    snes_host_clock_simulation_done(&loading, 5, true, 1);
  assert(loading.simulation_frames == 301);

  /* A frame that spanned 18 hardware periods already generated their audio.
   * Waiting those periods must not trigger 17 extra game iterations. */
  SnesHostClock extended;
  snes_host_clock_reset(&extended, 0, sim, 165);
  snes_host_clock_simulation_done(&extended, 0.23, true, 18);
  assert(fabs(extended.next_simulation - 18 / sim) < 1e-9);
  assert(!snes_host_clock_simulation_due(&extended, 0.29));
  snes_host_clock_simulation_done(&extended, 18 / sim, false, 1);
  assert(fabs(extended.next_simulation - 19 / sim) < 1e-9);

  /* A PAL title passes its own rate; nothing in the clock is NTSC. */
  SnesHostClock pal;
  snes_host_clock_reset(&pal, 0, 50.0, 50.0);
  for (int ms = 0; ms <= 1000; ++ms) {
    double now = ms / 1000.0;
    while (snes_host_clock_simulation_due(&pal, now))
      snes_host_clock_simulation_done(&pal, now, false, 1);
  }
  assert(pal.simulation_frames >= 50 && pal.simulation_frames <= 51); /* 1.0 vs 50 x 0.02 in floating point */

  /* Presentation-rate policy: an explicit supported fps wins, otherwise the
   * display's refresh, clamped; garbage falls back to 60. */
  assert(snes_host_valid_fps(0) && snes_host_valid_fps(144) && !snes_host_valid_fps(100));
  assert(snes_host_presentation_hz(0, 165) == 165);
  assert(snes_host_presentation_hz(0, 1000) == 360);
  assert(snes_host_presentation_hz(0, NAN) == 60);
  assert(snes_host_presentation_hz(120, 165) == 120);
  assert(snes_host_presentation_hz(100, 165) == 165);

  /* Refresh lock: a whole number of refreshes per frame when refresh/N is
   * within 0.4% of the game's rate, nothing otherwise. */
  {
    const double tol = SNES_HOST_REFRESH_LOCK_TOLERANCE;
    const unsigned max = SNES_HOST_REFRESH_LOCK_MAX;
    static const struct { double hz; unsigned want; } kLock[] = {
      {60, 1}, {60000.0 / 1001, 1}, {120, 2}, {120000.0 / 1001, 2},
      {180, 3}, {240, 4}, {240000.0 / 1001, 4}, {360, 6},
      /* No whole multiple: these keep the timer (and FrameBlend). */
      {74.97, 0}, {75, 0}, {90, 0}, {100, 0}, {144, 0}, {165, 0},
      {50, 0}, {30, 0}, {59.5, 0}, {61, 0},
    };
    for (size_t i = 0; i < sizeof(kLock) / sizeof(kLock[0]); ++i) {
      unsigned got = snes_host_refresh_lock(kLock[i].hz, sim, tol, max);
      if (got != kLock[i].want)
        printf("refresh lock %.4f Hz: got %u, want %u\n", kLock[i].hz, got, kLock[i].want);
      assert(got == kLock[i].want);
    }
    /* 600 Hz would be 10 refreshes: past the cap. A PAL title locks to 50. */
    assert(snes_host_refresh_lock(600, sim, tol, max) == 0);
    assert(snes_host_refresh_lock(100, 50.0, tol, max) == 2);
    assert(snes_host_refresh_lock(NAN, sim, tol, max) == 0);
    assert(snes_host_refresh_lock(60, 0, tol, max) == 0);
    assert(snes_host_refresh_lock(0, sim, tol, max) == 0);

    /* Capped turbo: k times the guest rate; 0/1/out of range = uncapped. */
    assert(snes_host_turbo_speed_valid(0) && snes_host_turbo_speed_valid(2) &&
           snes_host_turbo_speed_valid(4) && snes_host_turbo_speed_valid(16));
    assert(!snes_host_turbo_speed_valid(1) && !snes_host_turbo_speed_valid(17));
    assert(snes_host_turbo_hz(sim, 0) == 0 && snes_host_turbo_hz(sim, 1) == 0);
    assert(snes_host_turbo_hz(sim, 17) == 0 && snes_host_turbo_hz(0, 2) == 0);
    assert(snes_host_turbo_hz(NAN, 2) == 0);
    assert(fabs(snes_host_turbo_hz(sim, 2) - 2 * sim) < 1e-9);
    assert(fabs(snes_host_turbo_hz(50.0, 4) - 200.0) < 1e-9);
    {
      /* A clock reset to the capped rate, with frames that take no time,
       * runs exactly k frames per guest period: 2x for 10 s is 1,202 frames
       * at NTSC. Slow frames drop their debt as usual (no catch-up burst). */
      SnesHostClock fast;
      const double hz = snes_host_turbo_hz(sim, 2);
      snes_host_clock_reset(&fast, 0, hz, 60);
      double t = 0;
      unsigned frames = 0;
      while (t < 10.0) {
        if (!snes_host_clock_simulation_due(&fast, t)) { t = fast.next_simulation; continue; }
        snes_host_clock_simulation_done_from_start(&fast, t, t, false, 1);
        ++frames;
      }
      assert(frames >= 1201 && frames <= 1203);
    }

    /* The floor: a locked clock whose presents block once per refresh never
     * waits on its own timer, and one whose presents do not block runs at
     * most 5% fast instead of bursting. */
    const double locked = 60.0, period = 1 / locked;
    SnesHostClock lock;
    snes_host_clock_reset(&lock, 0, locked * SNES_HOST_REFRESH_LOCK_FLOOR, locked);
    double now = 0, waited = 0;
    for (int i = 0; i < 600; ++i) {
      if (!snes_host_clock_simulation_due(&lock, now)) { waited += lock.next_simulation - now; now = lock.next_simulation; }
      double started = now;
      now = (floor(now / period + 1e-9) + 1) * period;  /* present returns at the next vblank */
      snes_host_clock_simulation_done_from_start(&lock, started, now, false, 1);
    }
    assert(waited == 0);
    snes_host_clock_reset(&lock, 0, locked * SNES_HOST_REFRESH_LOCK_FLOOR, locked);
    now = 0;
    for (int i = 0; i < 600; ++i) {
      if (!snes_host_clock_simulation_due(&lock, now)) now = lock.next_simulation;
      double started = now;
      now += 0.002;                                     /* presents return at once */
      snes_host_clock_simulation_done_from_start(&lock, started, now, false, 1);
    }
    assert(599 / (now - 0.002) <= locked * SNES_HOST_REFRESH_LOCK_FLOOR * 1.0001);

    /* The cadence monitor: blocking presents pass, non-blocking ones fail
     * after 30 samples, and a pause restarts the measurement. */
    SnesHostLockMonitor m;
    snes_host_lock_monitor_reset(&m);
    bool ok = true;
    for (int i = 0; i <= 120 && ok; ++i)
      ok = snes_host_lock_monitor_note(&m, i * period + (i % 3) * 0.0004, period);
    assert(ok);
    snes_host_lock_monitor_reset(&m);
    int failed_at = -1;
    for (int i = 0; i <= 120; ++i)
      if (!snes_host_lock_monitor_note(&m, i * 0.004, period)) { failed_at = i; break; }
    assert(failed_at >= 30 && failed_at <= 32);
    snes_host_lock_monitor_reset(&m);
    for (int i = 0; i <= 20; ++i) assert(snes_host_lock_monitor_note(&m, i * 0.004, period));
    assert(snes_host_lock_monitor_note(&m, 1.0, period));   /* a pause: start over */
    for (int i = 1; i <= 25; ++i) assert(snes_host_lock_monitor_note(&m, 1.0 + i * 0.004, period));
  }

  /* A title speed switches the rate many times: the pending frame keeps its
   * time and the next ones follow at the new rate, with no wait and no burst. */
  {
    const double sim = SNES_HOST_NTSC_HZ;
    SnesHostClock c;
    snes_host_clock_reset(&c, 5, sim, 60);
    double now = 5, expected = 5;
    unsigned speed = 1;
    for (int i = 0; i < 2000; ++i) {
      assert(!snes_host_clock_simulation_due(&c, expected - 1e-6));
      assert(snes_host_clock_simulation_due(&c, expected + 1e-6));
      now = expected;
      if (speed > 1) snes_host_clock_turbo_done(&c, now, 1);
      else snes_host_clock_simulation_done_from_start(&c, now, now, false, 1);
      expected += 1 / (sim * speed);
      if (i % 7 == 6) {
        speed = speed == 1 ? 2 + (unsigned)i % 3 : 1;
        snes_host_clock_set_simulation_hz(&c, sim * speed);
      }
    }
    const double due = c.next_simulation, hz = c.simulation_hz;
    snes_host_clock_set_simulation_hz(&c, 0);
    snes_host_clock_set_simulation_hz(&c, NAN);
    assert(c.next_simulation == due && c.simulation_hz == hz);
  }

  /* Capped turbo keeps a frame's overrun. Each wait overshoots its deadline
   * by 0.3 ms (timer granularity) and each frame takes 0.5 ms of work plus
   * the occasional turbo present; at 16x (1.04 ms a frame) the old policy
   * dropped that overshoot every frame and ran at ~12x. */
  {
    for (unsigned k = 2; k <= 16; k *= 2) {
      double hz = snes_host_turbo_hz(SNES_HOST_NTSC_HZ, k);
      for (int keep = 0; keep < 2; ++keep) {
        SnesHostClock c;
        snes_host_clock_reset(&c, 0, hz, 60);
        double now = 0;
        const int frames = 4000;
        for (int i = 0; i < frames; ++i) {
          if (!snes_host_clock_simulation_due(&c, now)) now = c.next_simulation + 0.0003;
          double started = now;
          now += 0.0005 + (i % 20 == 0 ? 0.001 : 0);   /* work; a present at ~50 fps */
          if (keep) snes_host_clock_turbo_done(&c, now, 1);
          else snes_host_clock_simulation_done_from_start(&c, started, now, false, 1);
        }
        double rate = frames / now / SNES_HOST_NTSC_HZ;
        printf("turbo %2ux %s: %.2fx\n", k, keep ? "keeps debt" : "drops debt", rate);
        if (keep) assert(fabs(rate / k - 1) < 0.01);
      }
    }
    /* A long stall owes at most SNES_HOST_TURBO_DEBT_PERIODS frames (plus the
     * one due now). */
    double hz = snes_host_turbo_hz(SNES_HOST_NTSC_HZ, 16);
    SnesHostClock c;
    snes_host_clock_reset(&c, 0, hz, 60);
    snes_host_clock_turbo_done(&c, 1.0, 1);           /* a 1 s hitch */
    int burst = 0;
    double now = 1.0;
    while (snes_host_clock_simulation_due(&c, now)) {
      snes_host_clock_turbo_done(&c, now, 1);
      ++burst;
    }
    assert(burst >= SNES_HOST_TURBO_DEBT_PERIODS && burst <= SNES_HOST_TURBO_DEBT_PERIODS + 1);
  }

  /* Presents at two lock periods each (each frame just misses its refresh)
   * release the lock; one per period holds, a noisy mix holds, lag frames
   * with their periods counted hold. */
  {
    const double period = 1.0 / 60;
    SnesHostLockMonitor m;
    snes_host_lock_monitor_reset(&m);
    int failed_at = -1;
    for (int i = 0; i <= 120; ++i)
      if (!snes_host_lock_monitor_note(&m, i * 2 * period, period)) { failed_at = i; break; }
    assert(failed_at >= 30 && failed_at <= 32 && snes_host_lock_monitor_slow(&m));
    snes_host_lock_monitor_reset(&m);
    double t = 0;
    for (int i = 0; i <= 600; ++i) {
      t += (rnd() < 0.25 ? 2 : 1) * period + rnd() * 1e-4;   /* 25% misses */
      assert(snes_host_lock_monitor_note(&m, t, period));
    }
    assert(!snes_host_lock_monitor_slow(&m));
    snes_host_lock_monitor_reset(&m);
    for (int i = 0; i <= 300; ++i)                     /* a 30 fps game, periods = 2 */
      assert(snes_host_lock_monitor_note(&m, i * 2 * period, 2 * period));
    /* 120 Hz locked at N = 2: expected 2 refreshes, presents at 2 hold. */
    snes_host_lock_monitor_reset(&m);
    for (int i = 0; i <= 300; ++i)
      assert(snes_host_lock_monitor_note(&m, i * 2.0 / 120, 2.0 / 120));
  }

  /* Back-off: 10, 20, 40 ... 240 while each retry fails quickly; a retry
   * that held for a minute starts again at 10. */
  {
    double b = snes_host_pacing_backoff(0, INFINITY);
    assert(b == SNES_HOST_PACING_RETRY_MIN);
    b = snes_host_pacing_backoff(b, 1);  assert(b == 20);
    b = snes_host_pacing_backoff(b, 1);  assert(b == 40);
    for (int i = 0; i < 10; ++i) b = snes_host_pacing_backoff(b, 1);
    assert(b == SNES_HOST_PACING_RETRY_MAX);
    assert(snes_host_pacing_backoff(b, 61) == SNES_HOST_PACING_RETRY_MIN);
  }

  /* The near-rate vsync path: only displays within 1.5 Hz of the game. */
  {
    assert(snes_host_vsync_near_rate(60.0, SNES_HOST_NTSC_HZ));
    assert(snes_host_vsync_near_rate(59.94, SNES_HOST_NTSC_HZ));
    assert(snes_host_vsync_near_rate(61.0, SNES_HOST_NTSC_HZ));
    assert(!snes_host_vsync_near_rate(75.0, SNES_HOST_NTSC_HZ));
    assert(!snes_host_vsync_near_rate(120.0, SNES_HOST_NTSC_HZ));
    assert(!snes_host_vsync_near_rate(144.0, SNES_HOST_NTSC_HZ));
    assert(!snes_host_vsync_near_rate(0, SNES_HOST_NTSC_HZ));
  }

  /* Vsync fallback on a 60 Hz display. */
  {
    const double refresh = 1.0 / 60;
    SnesHostVsyncFallback f;
    /* One refresh per present, with jitter: never engages. */
    snes_host_vsync_fallback_reset(&f);
    double t = 0;
    for (int i = 0; i < 36000; ++i) {                 /* ten minutes */
      t += refresh + (rnd() - 0.5) * 2e-3;
      assert(!snes_host_vsync_fallback_update(&f, t));
      assert(!snes_host_vsync_fallback_note(&f, t, refresh));
    }
    /* A noisy mix (a third of the frames miss): never engages either. */
    snes_host_vsync_fallback_reset(&f);
    t = 0;
    for (int i = 0; i < 36000; ++i) {
      t += (rnd() < 1.0 / 3 ? 2 : 1) * refresh;
      assert(!snes_host_vsync_fallback_note(&f, t, refresh));
    }
    /* A 30 fps game whose frames span two guest periods: not slow. */
    snes_host_vsync_fallback_reset(&f);
    for (int i = 0; i < 3000; ++i)
      assert(!snes_host_vsync_fallback_note(&f, i * 2 * refresh, 2 * refresh));
    /* Every present at two refreshes: engages within ~half a second of
     * half speed, holds vsync off for the back-off, then retries. The
     * machine stays slow: holds grow 10, 20, 40 s, so over ten minutes it
     * retries a handful of times rather than oscillating. */
    snes_host_vsync_fallback_reset(&f);
    t = 0;
    int engaged_at = -1, retries = 0, slow_presents = 0;
    bool was_off = false;
    while (t < 600) {
      bool off = snes_host_vsync_fallback_update(&f, t);
      if (was_off && !off) ++retries;
      was_off = off;
      if (off) { t += 0.017; continue; }          /* timer-paced, vsync off */
      t += 2 * refresh;                           /* vsync on: two refreshes */
      ++slow_presents;
      if (snes_host_vsync_fallback_note(&f, t, refresh) && engaged_at < 0)
        engaged_at = slow_presents;
    }
    printf("vsync fallback: engaged after %d slow presents; %u fallbacks, "
           "%d retries, %d slow presents in 600 s, last hold %.0f s\n",
           engaged_at, f.fallbacks, retries, slow_presents, f.backoff);
    assert(engaged_at >= 30 && engaged_at <= 32);
    assert(f.fallbacks <= 7 && slow_presents < 7 * 32);   /* holds 10..240 s */
    assert(f.backoff >= 160);
    /* The slow stretch ends (the machine catches up) while vsync is off:
     * the next retry holds, and a later slow stretch starts again at 10 s. */
    while (snes_host_vsync_fallback_update(&f, t)) t += 0.017;
    for (int i = 0; i < 6000; ++i) {              /* 100 s at one refresh */
      t += refresh;
      assert(!snes_host_vsync_fallback_note(&f, t, refresh));
    }
    for (int i = 0; i < 40 && !f.until; ++i) {
      t += 2 * refresh;
      snes_host_vsync_fallback_note(&f, t, refresh);
    }
    assert(f.until > 0 && f.backoff == SNES_HOST_PACING_RETRY_MIN);
    /* Engaging from the lock: no-op while already engaged. */
    unsigned n = f.fallbacks;
    snes_host_vsync_fallback_engage(&f, t);
    assert(f.fallbacks == n);
  }

  puts("host_clock: all checks passed");
  return 0;
}
