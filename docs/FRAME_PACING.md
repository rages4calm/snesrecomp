# Frame pacing on displays that are not 60 Hz

An NTSC SNES game runs at 60.0988 frames a second. A fixed-rate display can
only show each frame for a whole number of refreshes. At about 60 Hz that
number is 1 for every frame and motion is even. At any other rate it varies,
and an evenly scrolling game appears to stutter even though every frame was
produced on time:

| Display | Refreshes per game frame (timer pacing) |
| --- | --- |
| 60 Hz | 1, every frame |
| 74.97 Hz (measured, below) | 1 for about 3 frames, then 2 |
| 120 Hz | 2, except 1 or 3 about once every 10 s |
| 144 Hz | 2 or 3, alternating unevenly |
| 165 Hz | 2 or 3, alternating unevenly |

The host cannot see this from its own timestamps: present calls stay evenly
spaced at 16.64 ms. The stutter happens when the display scans the frames out.

`[Graphics] FramePacing` in config.ini chooses how game frames meet the
display. The in-game settings menu offers it as **Frame pacing** under
Display. The default changes nothing.

| Value | Menu | What it does |
| --- | --- | --- |
| `auto` (default) | Auto | The host's own timer at the game's rate. Driver vsync is used only when the display runs at about the game's rate. This is how every port behaved before the setting existed. |
| `lock` | Lock to refresh | On a display within 0.4% of a whole multiple of the game's rate (60, 120, 180, 240 Hz and their 59.94-style variants), every game frame is held for exactly N refreshes. The game then runs at refresh/N, about 0.16% slower at 60.000 Hz. On other displays it behaves as `auto`, and the log says why. |
| `vrr` | Variable refresh | `auto` with a sharper timer for G-Sync and FreeSync displays (see below). |

Pacing is host presentation only. The guest runs the same frames in every
mode. With no input, a 1,320-frame Kirby Super Star run gave a byte-identical
per-frame WRAM CRC and register trace in each of these cases: the old build
unpaced, the new build unpaced, and the new build locked and running 25% fast.

## Lock to refresh

This is the "sync to exact content framerate" option found in emulators.

- **Swap interval N.** The presenter holds each frame for N refreshes
  (`SDL_GL_SetSwapInterval(N)` or `SDL_SetRenderVSync(N)`). The blocking
  present paces the game. The lock overrides the VSync setting while it is in
  force.
- **Bounded latency.** On the OpenGL presenter, `glFinish` runs after each
  swap while the lock is in force. The swap then returns when the frame has
  been flipped rather than when it was queued, so the game stays at most one
  frame ahead of the display. The SDL renderers (Direct3D 11, Vulkan) keep
  their driver queue. Their latency is the same as the existing VSync-on path
  at 60 Hz.
- **Timer floor.** The host timer keeps running at 1.05 × refresh/N. A
  present that blocks is always later than that, so the timer never waits. If
  presents stop blocking (vsync forced off in the driver, or an occluded
  window), the game cannot run more than 5% fast.
- **Cadence check.** While locked, the host compares the mean present
  interval with the refresh period. If, after 30 presents, the mean is under
  85% of the period, the lock is dropped for 10 s and the log says so. A
  presenter that reports a different swap interval than asked for is dropped
  for 30 s. SDL's Vulkan renderer accepts only 0 and 1, and SDL2 has no
  interval above 1. The lock is also dropped when 30 presents in a row each
  take 1.5 lock periods or more: every frame missed its refresh and the game
  was running at half speed. That release retries after 10 s, then 20, 40 ...
  up to 240 s while each retry fails within a minute (see the next section).
  The interval each present is held to is scaled by the frame's guest periods
  (`RtlLastFramePeriods()`), so a game that lags at 30 fps is not "slow".
- **Audio.** The guest still produces 534 SPC samples per frame, so audio
  production follows the game rate. The host tells the audio consumer
  (`RtlAudioSetPaceScale`) to drain at the same scale. The pitch shifts by the
  same 0.16%, about 3 cents, which is inaudible. The occupancy servo
  (`common_rtl.c`) keeps its full ±0.5% for ordinary clock drift. Without the
  scale, the servo would absorb a 0.16% deficit by itself, at the cost of a
  third of its range.
- **Not in force** during turbo, `--unpaced`, `DisableFrameDelay`, netplay,
  a game with its own presentation rate (`presentation_hz`), dummy or
  offscreen video, or the software renderer. A game with its own rate can
  opt in to presenting once per refresh instead, with its in-between pictures
  timed for the refresh they are seen on: see
  [SMOOTH_MOTION.md](SMOOTH_MOTION.md).

## Automatic frame delay (less input lag with vsync)

With vsync pacing the game, a present returns at a vblank and the next frame
starts at once: it reads its input, runs, draws, and then waits most of a
refresh to be shown. The input on screen is always about one refresh old,
however fast the machine is.

`[General] AutoFrameDelay = 1` (default 0) moves that wait in front of the
input. The host waits until

    next vblank - (longest of the last 64 frames + 1.5 ms)

then reads input, runs the frame and presents it for the same vblank.
`SNESRECOMP_AUTO_FRAME_DELAY=0|1` overrides the setting for one run. It is
not `DisableFrameDelay`, which turns pacing off. Only the time at which input
is read changes. The guest runs the same frames.

**Rules** (`SnesHostFrameDelay` in `host_clock.h`):

- A slow frame shortens the delay before the next frame starts. The delay
  comes back by 0.05 ms per frame, about 3 ms a second.
- A second miss within a minute, or a miss that the CPU time does not explain
  (the GPU or the compositor needed longer), also keeps the delay short for
  10 s. That hold doubles, up to 240 s, while a miss follows the end of each
  hold within a minute. A game with a regular heavy frame therefore settles on a delay
  that fits it. A sudden frame slower than anything recent can still miss one
  vblank that it would have made without the delay. That is the price of the
  feature.
- The vblank time comes from the returns of blocking presents
  (`SnesHostVblankEstimator`). There is no delay until 16 presents in a row
  have waited and fit the display's reported rate within 0.5%. If presents
  stop waiting, the delay is dropped after 8 of them and tried again later.
- While the delay is in force, `glFinish` runs before and after each OpenGL
  swap. The first tells the host how long the GPU needed. The second keeps
  the driver from queuing frames. SDL's other renderers do not report GPU
  time, so they use a 3 ms margin and wait for the Windows compositor.

**When it is not used.** The log says which of these applies
(`auto frame delay: not in force: ...`): Turbo, `--unpaced`,
`DisableFrameDelay`, capture, netplay, a playing replay, a scripted run,
dummy or offscreen video, the software renderer, vsync off, a game with its
own presentation rate, and any display outside 0.4% of the game's rate.

| Display | What happens |
| --- | --- |
| 60 or 59.94 Hz, vsync on or `FramePacing = lock` | The delay applies. |
| 75, 120, 144, 165, 240 Hz | No delay. In `auto` the host's timer paces these with vsync off, so input is already read after the wait. `lock` at 120 Hz and up does leave a wait after the input; the delay does not cover it. |
| VRR (G-Sync, FreeSync) above 60 Hz | No delay, for the same reason: the frame is shown when it is presented. |
| VRR with the desktop at 60 Hz | Treated as a fixed 60 Hz display. `FramePacing = vrr` turns the delay off. |

### Simulated results

These are simulations, not measurements of a display. The first table is
`tests/host/host_clock_test.c`: a simulated clock and vblank, 120 s per case
after 10 s to settle,
a frame timer that wakes up to 0.5 ms late, swaps that return 0.1 to 0.3 ms
after the vblank, and no driver queue in either column. "Work" is the CPU
time from reading input to the swap. Times are from reading input to the
vblank that shows the frame.

| Case (simulated) | Off, mean / p95 | On, mean / p95 | Vblanks missed, off / on |
| --- | --- | --- | --- |
| 2–3 ms work, 60.000 Hz | 16.4 / 16.6 ms | 4.4 / 4.7 ms | 0 / 0 |
| 2–3 ms work, 59.94 Hz | 16.5 / 16.6 ms | 4.4 / 4.7 ms | 0 / 0 |
| 5–7 ms work | 16.4 / 16.6 ms | 8.4 / 8.7 ms | 0 / 0 |
| 12–14 ms work | 16.4 / 16.6 ms | 15.4 / 15.7 ms | 0 / 0 |
| 3–4 ms work, refresh drifting ±0.1% | 16.4 / 16.6 ms | 5.4 / 5.7 ms | 0 / 0 |
| 3–4 ms work, one 12 ms frame every 5 s | 16.5 / 16.6 ms | 12.8 / 13.6 ms | 0 / 3 |
| 3–4 ms work, one 25 ms frame every 5 s | 16.5 / 16.6 ms | 9.8 / 10.0 ms | 23 / 23 |
| 3–4 ms work, plus 6 ms of GPU time the host cannot see | 16.4 / 16.6 ms | 14.6 / 15.0 ms | 0 / 3 |
| 3–4 ms work, 2% lag frames | 12.3 / 16.5 ms | 5.4 / 5.7 ms | 2 / 0 |

The second is a real game and the real host loop, waiting on a simulated
60 Hz vblank (`SNESRECOMP_FRAME_DELAY_SIM_HZ=60`, dummy video, a 2,645-frame
script). Two pairs of runs, off and on side by side, on a machine busy
compiling other things: the mean time from reading input to the present's
return fell from 15.1 to 10.0 ms and from 16.1 to 12.1 ms. Off missed 4
vblanks in both runs; on missed 5 and 4. The per-frame WRAM and CPU register
trace was identical unpaced, with the delay off, and with it on.

`SNESRECOMP_FRAME_DELAY_SIM_HZ=<hz>` makes every paced present wait for the
next tick of a clock at that rate, and lets the delay run in a scripted or
unseen run. It is a test aid: do not set it for play. At exit the log has the
delay's totals (`auto frame delay: ...`).

**Still to check on a real display, by a person:**

1. A 60 Hz display, `VSync = 1`, `AutoFrameDelay = 1`. The log should say
   `auto frame delay: on`, and at exit `delayed_frames` should be close to
   the frame count, with few `missed_vblanks` and `given_up=0`.
2. Scrolling must stay as even as with the setting off, with no tearing.
   Repeat in fullscreen, in a window, and with a heavy shader.
3. The lag itself: film the controller and the screen at 240 fps or more, or
   use a photodiode tester, with the setting off and on.
4. The same with `Renderer = direct3d11`, whose GPU time the host cannot see.

## Half speed on a 60 Hz display

On a display within 1.5 Hz of the game's rate the saved VSync choice is kept
(`snes_host_vsync_near_rate()`). With VSync on, a frame that takes just over
one refresh (a slow machine, a heavy shader) waits for the next one, every
frame does the same, and the game runs at exactly half speed. Turbo turns
vsync off, which is why the game then looked right (a Breath of Fire report,
2026-12).

The host now watches the present cadence on that path
(`SnesHostVsyncFallback` in `host_clock.h`). After 30 presents in a row that
each took 1.5 refreshes or more (scaled by the frame's guest periods), vsync
is turned off and the timer paces the game, as on any other display; the log
says `frame pacing: presents take two refreshes each`. Vsync comes back after
10 s. If it falls back again within a minute of coming back the hold doubles,
up to 240 s, so a machine that cannot make the refresh pays about half a
second of half speed per hold rather than oscillating; a retry that holds for
a minute starts the back-off over. An occasional missed refresh never makes a
run of 30. Displays not near 60 Hz (75, 120, 144 Hz) already run with vsync
off and are not affected. A refresh lock released the same way also engages
this fallback, so the timer path does not repeat the half-speed second.

Only unit-tested (`tests/host/host_clock_test.c`): the development machine
has a 75 Hz display, and presents on the hidden test desktop do not block.

## Variable refresh (G-Sync, FreeSync, "adaptive sync")

A variable-refresh display refreshes when a frame arrives, so it runs at
60.1 Hz and every frame is shown once. The host needs nothing special for
this, because the `auto` path already presents each frame as soon as it is
due, without waiting for vsync, whenever the display is not running at about
60 Hz. Whether the display actually switches into VRR depends on the
presenter and the driver.

- **Direct3D 11** (`Renderer = direct3d11`, or `auto` with
  `OutputMethod = SDL`). SDL 3.4 creates a flip-model swap chain
  (`DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL`) with
  `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING` when the system supports it. At swap
  interval 0 in a window or borderless fullscreen it presents with
  `DXGI_PRESENT_ALLOW_TEARING`, which is Microsoft's stated requirement for
  VRR in windowed mode
  ([Variable refresh rate displays](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/variable-refresh-rate-displays)).
  This is the most reliable route.
- **OpenGL** (the default `OutputMethod`, needed for shaders and HD Mode 7).
  VRR in a window depends on the GPU driver. On NVIDIA, both of these are
  needed: G-Sync enabled for "windowed and full screen mode", and *Vulkan /
  OpenGL present method* set to *Prefer layered on DXGI swapchain*, so the GL
  window presents through a DXGI flip chain. Neither is documented by NVIDIA
  for OpenGL specifically.
- **Exclusive fullscreen** (`Fullscreen = 2`) is the case G-Sync and FreeSync
  drivers have supported longest, with either presenter. Not tested here.
- **The display must run faster than the game.** At a desktop refresh of
  about 60 Hz the host uses ordinary vsync (interval 1), which VRR also
  handles. The VRR range must include 60 Hz. Most do.
- **The cable matters.** NVIDIA cards run a FreeSync ("G-Sync Compatible")
  monitor only over DisplayPort, or over HDMI 2.1 with HDMI VRR. Over an
  older HDMI link the driver shows no G-Sync page, and the display stays at a
  fixed rate. Many FreeSync monitors with HDMI 1.4 inputs are in this group.
  Connect with DisplayPort, or use `lock` with the desktop set to 60 Hz.

`FramePacing = vrr` adds one thing to `auto`: the last millisecond of each
frame wait is spun instead of slept. A VRR display shows the present time
directly, so the waiter's sub-millisecond overshoot becomes frame-time
jitter. It costs about 1 ms of CPU per frame. Measured at 74.97 Hz (OpenGL,
windowed, 1,170 frames, one run), the present-interval standard deviation
was 0.25 ms, against 0.34–0.55 ms over six `auto`/old-build runs, and the
p1–p99 spread 16.0–17.3 ms against about 15.7–17.6 ms. The rest is the
game's own per-frame work, which still sits between the wake and the
present.

SDL has no API that reports whether VRR is engaged, and neither does this
host. Check with the monitor's on-screen refresh counter, or with the
driver's G-Sync indicator.

## Other fixed rates (74, 75, 144, 165 Hz)

No pacing fixes these without VRR, because 60.0988 does not divide into them.
The choices are these:

- `[Graphics] FrameBlend = 1`. Each presented frame is averaged with the
  previous one, which softens the 1/2-refresh alternation into blur. It costs
  sharpness, and some ports disable it.
- Set the display to 60 or 120 Hz and use `FramePacing = lock`.
- A VRR-capable display, as above.

## Fast-forward (Turbo) speed and the title hook

Held Turbo runs the guest as fast as the host can, with presentation capped
at 50 fps and the audio producer never waiting. That stays the default.

`[General] TurboSpeed = k` (k = 2..16) caps it instead: while Turbo is held
the same pacing clock runs at k times the guest's own rate (2 = 120.2 Hz,
4 = 240.4 Hz for NTSC). Everything else stays on the Turbo path (no run-ahead,
no producer wait, at most 50 presents a second, vsync and refresh lock off).
A late frame keeps what it owes, up to four turbo periods
(`snes_host_clock_turbo_done()`): at 16x a frame is due every 1.04 ms, and
dropping each frame's timer overshoot and the turbo present's cost (the
normal-play policy, used here until 2026-12-21) made 16x run slow. A longer
hitch still costs at most a four-frame catch-up.
`0`, the default, and any other value mean "as fast as possible". A title can
change it for the session with `snesrecomp_desktop_set_turbo_speed(k)` (it
returns 0 and changes nothing for an invalid k) and read it with
`snesrecomp_desktop_turbo_speed()`; neither writes config.ini. Unpaced runs
(`--unpaced`, `DisableFrameDelay = 1`), capture and netplay are never capped.
`snes_host_turbo_hz()` in `host_clock.h` holds the rate rule and is covered
by `tests/host/host_clock_test.c`.

Measured headless on the frame-pacing test port, 600 Turbo frames
(2026-12-19): uncapped 0.25 s, `TurboSpeed = 2` 4.985 s (120.4 fps),
`TurboSpeed = 4` 2.493 s (240.7 fps), and 3 set through the API 3.324 s
(180.5 fps). The low-WRAM trace was identical in all of them.

With the debt kept (2026-12-21, same port, a real OpenGL window on a hidden
desktop at 74.97 Hz, rate from the present log, frames 300 on): 16x went
from 948 fps (15.78x, two runs) to 961.7 fps (16.00x, two runs); 8x and 2x
were already on target (480.8 and 120.2 fps) and stay there. The shortfall
grows with the timer's overshoot and the present's cost, so a machine with
a coarser timer or a slower present loses more than this one did. An
unpaced 5,000-frame run with Turbo toggled had a byte-identical state trace.

A title that needs to react to Turbo (to play its music at 1x from a private
SPC core while the game runs fast, say) sets
`SnesDesktopHostGame.turbo_changed(int on)`. It is called once per change, on
the main thread at a frame boundary before the next frame runs, whether Turbo
came from the hotkey, a script's `turbo on|off` or the host clearing it, and
when a title speed (below) goes on or off.

## Title speed

A title can run its own scenes faster, a battle for instance, without the
player holding Turbo:

```c
int snesrecomp_desktop_set_title_speed(int multiplier);  /* 0 or 1 = normal, 2..16 */
int snesrecomp_desktop_title_speed(void);
```

Call it on the main thread at a frame boundary; it is in force from the next
frame and can change as often as the title likes. It is never written to
config.ini and has nothing to do with `TurboSpeed`.

- The guest runs the same frames with the same inputs, only sooner.
- One picture in every `multiplier` guest frames is drawn and presented, so
  the picture keeps its normal rate (Turbo presents at most 50 a second). The
  swap interval, the refresh lock and the presenter are left as they are, and
  the frame already due keeps its time (`snes_host_clock_set_simulation_hz()`).
- A game with its own presentation rate (smooth motion) shows whole guest
  frames while the speed is in force, without interpolation.
- No run-ahead or automatic frame delay, and audio takes the Turbo path.
  `turbo_changed` is called, so music kept at normal tempo works unchanged.
  A title that plays that music from its own normal-speed copy hears it skip
  ahead at each release: keep the copy audible until the song changes or the
  scene ends.
- While the player holds Turbo, Turbo decides (its cap, or no cap); there is
  no second `turbo_changed(1)`. On release the title speed applies again.
- The on-screen TURBO label is for the player's own Turbo only.
- A console reset or a loaded save state clears it before `on_reset`, so a
  title sets it again from `on_reset`, `on_state_loaded` or a frame hook.
- Netplay, capture and unpaced runs ignore it.

An input script sets it with `titlespeed N`.

Measured 2026-12-22 on the frame-pacing test port (dummy video, and a real
OpenGL window on a hidden desktop, with and without smooth motion): 2x, 3x and
4x ran at 120.2, 180.3 and 240.4 fps with 60.1 pictures a second, and a run
with ten switches and Turbo on top had the same state trace as an unpaced 1x
run. It also showed that paced fast-forward let audio queue up between its
frames, so normal play afterwards waited for the queue (0.5 and 22 ms frames
in turn). The surplus is now trimmed there too, for capped Turbo as well.

## Frame-time panel

`[General] FrameTimePanel = 1` (default 0), or
`SNESRECOMP_FRAME_TIME_PANEL=0|1` for one run, shows a small table at the
bottom left of the picture, updated twice a second:

    MS       AVG  P95  MAX
    GUEST    1.3  2.6  6.8
    DRAW     0.6  0.9  1.7
    PRESENT  9.0  9.6 14.2
    WAIT     5.7  6.3  6.9
    FRAME   16.7 16.8 33.4
    MISSED    1 ALL      3

The table covers the last 240 shown frames. The rows are milliseconds for
each frame shown:

- **GUEST**: running the game, run-ahead included, and any time the game
  waited for the audio device to catch up.
- **DRAW**: raster and composition on the CPU.
- **PRESENT**: upload and swap. With vsync this includes waiting for the
  display.
- **WAIT**: the host's own pacing wait (the timer, or the automatic frame
  delay).
- **FRAME**: from one present to the next. Input and events, the log and game
  hooks make up the difference from the other rows.
- **MISSED**: vblanks that got no new frame, in the table's window and (ALL)
  since the start. One is counted for each extra frame period when a present
  comes 1.5 periods or more after the one before. On a display that does not
  run at the game's rate these are frame slots, not vblanks. Unpaced and Turbo
  frames are never counted as missed.

At exit the log has the same numbers for the whole session, as lines that
start with `frame times:`. This also works in headless runs and in a tester's
log. The session p95 is exact to 0.1 ms. The host has no scanout feedback, so
a missed vblank is inferred from when presents return.

## Measuring it

`SNESRECOMP_FRAME_TIMING=<csv>` ([WINDOWS_STARTUP_TIMING.md](WINDOWS_STARTUP_TIMING.md))
now also records, for every present, the display's most recent vblank and
refresh period from DWM's composition clock (`vblank_seconds`,
`refresh_seconds`, Windows only, 0 elsewhere) and the lock in force
(`lock_refreshes`). The refresh a present lands on is estimated as the first
vblank after it completes. The difference between consecutive frames' vblank
indexes is the number of refreshes that frame was held for. At 240 Hz this
estimate proved unreliable (results below); there, divide the present
interval by `refresh_seconds` instead.

The same capture also writes each frame's first `present_alpha` and, under
vsync-aligned presentation, its predicted `scanout_seconds`, plus a
companion `<csv>.presents.csv` with one row per present
([SMOOTH_MOTION.md](SMOOTH_MOTION.md#measuring-it)).

For measurement only, `SNESRECOMP_FRAME_PACING=auto|lock|vrr` overrides the
setting for one run. `SNESRECOMP_FRAME_PACING_LOCK_REFRESHES=N` forces a lock
of N refreshes whatever the display, so the mechanism can be checked on a
display that is not a 60 Hz multiple. The game then runs at the wrong speed.

### Results, 2026-12-16

Setup: RTX 5070, Samsung LS32B30 at 74.97 Hz (DWM reports the primary
monitor's clock; these runs were on the only display), Windows 11, OpenGL presenter,
windowed, SDL 3.4.10. The game was Kirby Super Star (interpreter-only test
port), frames 150–1,320 with no input.

| Mode | Present interval mean / sd | p1–p99 | Refreshes held per frame |
| --- | --- | --- | --- |
| Before (old build; VSync = 1, effective interval 0 at this rate) | 16.639 / 0.370 ms | 15.77–17.50 ms | not recorded |
| `auto` | 16.639 / 0.482 ms | 15.66–17.62 ms | 1 ×881, 2 ×289 |
| Repeats: before ×2, `auto` ×2 | sd 0.546, 0.336 / 0.445, 0.417 ms | about 15.8–17.5 ms | `auto`: 1 ×879–881, 2 ×289–290 |
| `vrr` | 16.639 / 0.245 ms | 16.02–17.32 ms | 1 ×880, 2 ×290 (fixed 74.97 Hz, no VRR here) |
| `lock` (74.97 Hz is not a multiple) | 16.638 / 0.392 ms | 15.76–17.66 ms | 1 ×880, 2 ×290; log: "not in force" |
| `lock`, forced N = 1 | 13.338 / 0.132 ms | 13.09–13.57 ms | 1 ×1,170 |
| `lock`, forced N = 2 | 26.676 / 0.244 ms | 26.37–27.00 ms | 2 ×1,170 |

The `auto` row is the Breath of Fire report reproduced: a quarter of the
frames are held for two refreshes, and the hold pattern changes on 49% of
frames. Old build and `auto` are the same within run-to-run spread; the
per-present DWM query does not add measurable jitter. The vblank estimate
can misplace a present that completes right at a vblank (one frame of
1,170 came out as "0 refreshes" in one run).

The forced locks show the mechanism: the swap interval holds every frame for
exactly N refreshes, and the present cadence follows the display's vblank. In the forced N = 1 (+24.75%) and N = 2 (−37.6%) runs, audio
(`SNESRECOMP_AUDIO_STATS`) dropped nothing and underflowed only during
start-up priming. Ring occupancy stayed at 1,499–2,413 natives, against
1,550–2,087 for `auto`.

### Results at a real 60 Hz, 2026-12-19

The LS32B30 does offer 1920×1080 at 60 Hz (listed in its supported source
modes; `ChangeDisplaySettings` with `CDS_TEST` accepts it). The desktop was
switched to 60 Hz for the run only, then restored to 75 Hz. The game was
Breath of Fire, paced, windowed OpenGL, audio silent, walking from a save
state; frames 150 to the end minus 30, 1,558 frames.

| Mode | Present interval mean / sd | p1–p99 | Refreshes held per frame |
| --- | --- | --- | --- |
| `auto` | 16.666 / 0.187 ms | 16.31–16.98 ms | 1 ×1,557 |
| `lock` | 16.666 / 0.033 ms | 16.57–16.75 ms | 1 ×1,455, plus 51 adjacent 0/2 pairs |

`lock` logged `frame pacing: locked, 1 refresh per frame, game at 60.0000 Hz
(-0.164%)` and requested one refresh on every frame. Its present interval is
about 5.7 times steadier than `auto`. The 0/2 pairs are the vblank-estimate
artifact described above: each pair sums to two refreshes over two frames,
and the interval spread shows no real doubled frame.

**Not measured here:**

- A 120 or 240 Hz lock. This display has no such mode.
- Scanout. The refresh counts are estimated from DWM's vblank clock, not
  observed on the panel.
- Whether VRR engaged. The LS32B30 is a FreeSync panel, but G-Sync
  Compatible state was not checked, and the runs were windowed OpenGL.
- The SDL Direct3D 11 presenter in lock mode.
- Latency.

These need a player with the hardware, as in the checklist below.

### Results at 240 Hz, 2026-12-19 (outside tester)

Setup: RTX 3090, Samsung Odyssey G95SC (5120×1440) at 240 Hz over HDMI,
Windows 11, SDL 3.4. The program was the
[frame pacing test kit](https://github.com/rages4calm/snes-frame-pacing-test)
(a homebrew ROM that scrolls a checkerboard 2 pixels per frame), run
unattended with the window focused and the GPU otherwise idle. Each pass ran
1,800 frames; frames 150 to the end minus 30 are summarised (1,619
intervals). Refreshes per frame are the present interval divided by the
4.1666 ms refresh period, rounded.

| Mode | Present interval mean / sd | p1–p99 | Max | Refreshes per frame |
| --- | --- | --- | --- | --- |
| `auto`, OpenGL, windowed | 16.639 / 0.259 ms | 16.09–17.27 ms | 19.01 ms | 4 ×1,617, 3 ×1, 5 ×1 |
| `vrr`, OpenGL, windowed | 16.639 / 0.125 ms | 16.27–16.97 ms | 17.67 ms | 4 ×1,619 |
| `vrr`, Direct3D 11, borderless | 16.640 / 0.325 ms | 15.59–17.77 ms | 18.71 ms | 4 ×1,617, 3 ×2 |
| `lock`, OpenGL, windowed | 16.667 / 1.125 ms | 12.55–20.71 ms | 22.44 ms | 4 ×1,477, 3 ×71, 5 ×71 |

- **`vrr` OpenGL was the steadiest**, and `auto` was close behind: 60.1 fps
  fits 240 Hz nearly evenly, so `auto` already holds almost every frame for
  four refreshes.
- **`lock` at 240 Hz was the worst.** It logged `frame pacing: locked, 4
  refreshes per frame, game at 59.9997 Hz (-0.165%)`, and the mean is exactly
  four refreshes, but 69 of the 71 three-refresh frames sit next to a
  five-refresh frame. Unlike the 60 Hz 0/2 pairs above, these are in the
  present intervals themselves (49 intervals over 20 ms), so they are real
  uneven frames. A likely cause, not confirmed: swap interval 4 in a
  DWM-composed OpenGL window is not held exactly by the driver. Until that is
  understood, do not recommend `lock` above 120 Hz; `auto` or `vrr` is better
  there.
- **The DWM vblank estimate failed at 240 Hz.** The `vblank_seconds` value
  read at present time was often several refreshes stale, so the "refreshes
  held" counts from it scattered from 0 to 21 on frames whose present
  intervals were smooth. At high refresh rates, count refreshes from the
  present intervals instead (kit 2 does this).
- **VRR state is unknown.** The run was unattended, so the monitor's refresh
  readout was not recorded, and DWM reported a fixed 4.1666 ms period
  throughout.

### Checklist for a player

1. **120 or 60 Hz display, `FramePacing = lock`.** Walking or scrolling
   should be perfectly even. The log should contain
   `frame pacing: locked, 2 refreshes per frame` (or `1`). A
   `FRAME_TIMING` capture should show `refreshes held` equal to N on every
   frame. Done at 60 Hz on 2026-12-19 (results above); 120 Hz is untested.
   At 240 Hz the lock held four refreshes on average but paired 3/5
   refreshes on about 4% of frames (results above).
2. **144 or 165 Hz without VRR.** `lock` should log "not in force". Compare
   `FrameBlend = 1` against off.
3. **G-Sync or FreeSync display.** Try `Renderer = direct3d11` first, then
   OpenGL with the NVIDIA settings above. Use the monitor's refresh readout:
   it should sit at about 60 Hz in game. Compare `auto` against `vrr`.
4. **74/75 Hz FreeSync (this report's display).** Same as item 3. With VRR
   engaged, the stutter in the table above should disappear.
