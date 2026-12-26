# Smooth motion: vsync-aligned decoupled presentation

A title can draw pictures between two 60 Hz game frames: it decouples
presentation (`presentation_hz`) and the host calls its `draw_frame` with an
`alpha` between the last two simulated frames. Super Metroid has done this
since the host clock was shared. That path is timer-paced at swap interval 0:
on a fixed 74, 144 or 240 Hz panel the presents tear or land unevenly against
the refreshes, and `alpha` is taken at the moment the present is dispatched,
not the moment it is seen.

This page describes the opt-in that fixes the presentation side (engine item
E3 of the smooth-motion design), and then the engine pieces a title uses to
draw the in-between pictures: the motion record (E1), the transformed render
(E2), a k-times presentation surface (E4) and fractional brightness and fixed
colour (E5), under
[Drawing in-betweens](#drawing-in-betweens-e1-e2-e4-e5). None of them
interpolates anything by itself; what moves between frames, and by how much,
is still the title's decision. All of them are presentation only: the guest
runs the same frames with them on or off.

## Opting in

```c
static double MyPresentationHz(double refresh) { return smooth ? refresh : 0; }
static int MyPresentationVsync(void) { return smooth; }

static const SnesDesktopHostGame kGameHost = {
    ...
    .presentation_hz    = MyPresentationHz,
    .presentation_vsync = MyPresentationVsync,
};
```

`presentation_vsync` is asked only while `presentation_hz` decouples. While it
returns nonzero, and play is paced and real-time, the host:

- presents with **swap interval 1**, one present per display refresh;
- computes `alpha` for the **predicted scanout** of that present: the first
  predicted vblank at least a margin after the present is dispatched;
- runs the next game frame when that scanout reaches the frame's deadline, so
  `alpha` climbs from about 0 to about 1 across each game frame in even steps
  of `refresh period × 60.0988`;
- never queues two presents for one refresh: if the refresh the plan lands on
  already has one, it waits for that refresh to pass. A present that would
  miss its vblank is planned for the one it will actually make, with the
  `alpha` for that one, and the refreshes in between are counted as missed;
- turns on `glFinish` after each OpenGL swap (as the refresh lock does), so a
  swap returns at the flip;
- re-reads the refresh rate in the 0.25 s display check that already follows
  display changes; a change of more than 0.5% restarts the estimate.

The host falls back to today's timer-paced decoupled path, at swap interval 0,
during turbo, `--unpaced`, `DisableFrameDelay`, netplay, capture mode, dummy
or offscreen video, and on the software renderer. `FramePacing = lock` stays
out of force while presentation is decoupled, as before. A title without the
hook, or returning 0, behaves exactly as before; Super Metroid does not set it.

The log says which path is in force:
`presentation: vsync-aligned, one present per refresh (display reports 74.973 Hz)`
or `presentation: timer-paced at swap interval 0 (turbo, unpaced, netplay or this presenter)`.

## Where the scanout time comes from

The display's own vblank timestamp is not good enough: at 240 Hz the DWM value
(`DwmGetCompositionTimingInfo`, the `vblank_seconds` column of FRAME_TIMING)
was often several refreshes stale ([FRAME_PACING.md](FRAME_PACING.md)). The
host phase-locks to its own present-return times instead
(`SnesHostVblankEstimator`, `runner/src/desktop/host_clock.c`):

- **Samples.** A blocking swap with interval 1 returns at a vblank. The
  estimator keeps the last 64 returns with their vblank index; vblank *k* is
  at `anchor + k × period`.
- **Period.** The median of 32 pairwise slopes across the window, accepted
  when within 2% of the current estimate. A real change of rate starts a new
  epoch instead.
- **Phase.** The median of the samples' offsets. Late returns (a scheduling
  hiccup) and missed refreshes (an index that skips) do not move a median.
- **Rejection.** A return more than a quarter refresh from the fit is
  rejected. Six rejections in the last sixteen, a gap over 0.5 s, or a new
  hint more than 0.5% off start a new epoch.
- **Seeding.** After eight returns of a new epoch, the period is the display's
  reported refresh (SDL's mode for the window's display, else DWM's period)
  when the return intervals are a whole multiple of it, and their median
  otherwise. So a wrong hint is overruled; the hint never sets the phase.
- **Presents that do not wait.** A present that comes back at once and well
  before its scanout was queued, not waited for (SDL's Direct3D 11 renderer
  has a flip queue). The host then waits for the compositor (`DwmFlush`), whose
  return is a vblank sample. Where there is none, the predicted vblank is noted
  instead and presents stay on the predicted grid rather than spinning.
- **Margin.** The time a present needs before its vblank starts at a quarter
  refresh. It grows by half, plus 0.5 ms, when a present lands a refresh
  late, drops by half a refresh when one lands half a refresh early, and
  otherwise shrinks by 5 µs per present, within 0.5 ms (or a quarter refresh,
  if less) and 2.5 refreshes.

The per-present plan (`snes_host_vsync_plan`) is a pure function of the
estimator, the time, the margin and the last planned scanout, so the whole
loop is checked against synthetic displays in `tests/host/host_clock_test.c`.

## Measuring it

`SNESRECOMP_FRAME_TIMING=<csv>` now also writes:

- two columns in the per-frame CSV: `present_alpha` (the first present of
  that frame) and `scanout_seconds` (its predicted scanout; 0 when not
  vsync-aligned);
- `<csv>.presents.csv`, one row per present in every mode: `frame`,
  `dispatch_seconds`, `return_seconds`, `alpha`, `aligned`,
  `scanout_seconds`, the estimator's `vblank_period_seconds` and whether it
  is `fitted`, whether the present `blocked` and whether the host waited for
  the compositor (`flushed`), the `margin_seconds`, and DWM's
  `dwm_vblank_seconds` / `dwm_refresh_seconds` for comparison.

On a working display, successive `scanout_seconds` should be one refresh
apart, `return_seconds − scanout_seconds` should sit near 0, and `alpha` should
rise in even steps within each `frame`.

## Results, 2026-12-19

**Unit test** (`tests/host/host_clock_test.c`, synthetic displays; returns
carry 0.2 ms latency, 0-0.6 ms jitter, a 1.5 ms late return 3% of the time and,
for the estimator cases, a missed refresh 2% of the time):

| Case | Period error | Next vblank error |
| --- | --- | --- |
| 239.76 Hz, hint 240 | −0.019% | +0.003 ms |
| switch to 144 Hz, hint not updated | −0.043% (one new epoch) | −0.095 ms |
| switch to 74.97 Hz, hint updated, 24 returns later | −0.020% | +0.079 ms |
| 240 Hz with a 60 Hz hint | −0.002% | −0.023 ms |
| 144 Hz after a 2 s pause | +0.021% | −0.046 ms |

The full loop (simulation on the host clock, presents blocking at the
synthetic vblank, game frames costing 1.2 ms and 3.6 ms 5% of the time),
10 s each, counted after 2 s:

| Display | Presents / refreshes | Two on one refresh | Planned vblank wrong | Even alpha steps |
| --- | --- | --- | --- | --- |
| 239.76 Hz | 1,887 / 1,918 | 0 | 10 | 1,406 / 1,406 |
| 144 Hz | 1,152 / 1,152 | 0 | 0 | 671 / 671 |
| 74.97 Hz | 600 / 600 | 0 | 0 | 119 / 119 |
| 120 Hz | 960 / 960 | 0 | 0 | 479 / 479 |
| 165 Hz | 1,320 / 1,320 | 0 | 0 | 839 / 839 |
| 60 Hz | 480 / 480 | 0 | 0 | (one present per frame) |
| 144 Hz, phase moves by 0.45 refresh at 5 s | 1,152 / 1,152 | 0 | 0 | 671 / 671 |
| 240 Hz, presents take 5 ms | 945 / 1,919 (every other) | 0 | 16 | 464 / 464 |
| 144 Hz, presents do not block | 1,152 in 8 s (144.0/s) | 0 | - | 671 / 671 |

Every case keeps `alpha` in [0, 1], never decreasing within a game frame, and
runs 602 game frames in 10 s.

**Host, functional only.** The frame pacing test ROM, with a scratch copy of
its port opting in, 900 frames on a hidden desktop (no window on the user's
screen) of a 74.97 Hz display, frames 150 on:

| Run | Presents/s | Planned scanouts 1 refresh apart | α out of [0, 1] / decreasing | Even α steps | Period (DWM) | Return − scanout, median (p1..p99) |
| --- | --- | --- | --- | --- | --- | --- |
| OpenGL | 75.05 | 935 / 935 | 0 / 0 | 186 / 186 | 13.3389 ms (13.3380) | +0.020 ms (−0.35..+1.11) |
| Direct3D 11 | 75.05 | 935 / 935 | 0 / 0 | 186 / 186 | 13.3373 ms (13.3333) | −0.007 ms (−0.46..+1.40) |

A hidden desktop has no real scanout. Presents there do block at the display's
rate, but whether a swap waits by itself or the host has to wait for the
compositor changed from run to run, for both presenters. These runs show the
loop works (one present per refresh, no doubles, correct `alpha`), not that the
picture is smooth on a panel.

**Guest state.** The per-frame WRAM CRC and CPU registers
(`SNESRECOMP_STATE_TRACE`) were byte-identical over 900 frames for
vsync-aligned OpenGL, vsync-aligned Direct3D 11, timer-paced decoupled and
lockstep presentation, and over 300 frames for an unpaced run with the hook on
(which falls back as described). Kirby Super Star and Super Mario World, which
do not opt in, passed the six-mode exactness check against the same engine
without this change (WRAM every frame, exit counters, last-frame state).

## Not verified here

The only display available was 74.97 Hz, and nothing was run on it visibly.
Still to check on real hardware, ideally with the frame pacing kit:

- 120, 144, 165 and 240 Hz panels: `return_seconds − scanout_seconds` near 0,
  one present per refresh, and whether motion actually looks even. At 240 Hz
  the refresh lock showed 3/5-refresh pairs with OpenGL in a DWM-composed
  window; whether interval-1 swaps hold every refresh there is unknown.
- Direct3D 11 with `DwmFlush` on a real composed desktop, exclusive
  fullscreen (where there is no compositor to wait for), and VRR displays
  (where "the refresh" follows the presents).
- Latency: a present waits for the next vblank after it is drawn, as with any
  vsync; plus the one frame any between-frames interpolation costs.
- Mixed refresh rates on two monitors and dragging the window between them.

## Drawing in-betweens (E1, E2, E4, E5)

A present between game frames N-1 and N at weight `alpha` should show the
picture of N with whatever moved moved back by `(1 - alpha)` of its step. A
title can know what moved (its camera, its actors); the engine provides the
means to draw that picture without touching the game:

- **E1, the motion record** (`runner/src/snes_motion.h`): an immutable copy of
  each *shown* field, in a ring of three;
- **E2, the transformed render**: draw a record again on private PPU copies,
  with the registers and OAM rewritten, at a sub-pixel scale;
- **E4, a k-times surface**: present that sub-pixel picture without rounding
  it back to whole pixels;
- **E5, fine levels**: draw a line of that picture at a master brightness or
  fixed colour (COLDATA) between two register values, for fades.

Not here: a GPU compositor (E6).

### Opting in

```c
#include "snes_motion.h"

typedef struct MyMotion { int16_t camera_x, camera_y; } MyMotion;

static int MyMotionRecord(void) { return smooth; }
static void MyMotionCapture(SnesMotionRecord *r) {
  MyMotion *m = r->game;                 /* zeroed, motion_game_bytes long */
  m->camera_x = ...; m->camera_y = ...;  /* from WRAM: this is the shown field */
}
static int MyPresentScale(int w, int h) { return smooth ? 2 : 1; }

/* Every layer moves with the camera here; a real title decides per layer. */
static void MoveLine(void *ctx, const SnesMotionRecord *r,
                     const SnesMotionPhase *ph, unsigned y, SnesRenderRegisters *regs) {
  const double *d = ctx;                 /* the move, in pixels, per axis */
  for (int l = 0; l < 4; ++l) {
    regs->hScroll[l] += (int)floor(ph->fx - d[0]);
    regs->vScroll[l] += (int)floor(ph->fy - d[1]);
  }
}
static int Draw(uint8_t *dst, size_t pitch, int w, int h, int k, double alpha) {
  const SnesMotionRecord *n = SnesMotionLatest(), *p = SnesMotionPrevious();
  if (!n || n->refused || n->width != w || n->height != h) return 0;
  double d[2] = {0, 0};
  if (p && !p->refused) { /* the camera's step, from n->game and p->game */
    d[0] = (1 - alpha) * step_x; d[1] = (1 - alpha) * step_y;
  }
  const SnesMotionTransform t = {MoveLine, NULL};
  return SnesMotionRender(n, (unsigned)k, &t, d, dst, pitch, NULL);
}
static int MyDrawFrame(uint8_t *dst, size_t pitch, const uint8_t *field,
                       int w, int h, double alpha) { return Draw(dst, pitch, w, h, 1, alpha); }
static int MyDrawFrameScaled(uint8_t *dst, size_t pitch, const uint8_t *field,
                             int w, int h, int k, double alpha) { return Draw(dst, pitch, w, h, k, alpha); }

static const SnesDesktopHostGame kGameHost = {
    ...
    .presentation_hz   = MyPresentationHz,     /* E3, above */
    .motion_record     = MyMotionRecord,
    .motion_game_bytes = sizeof(MyMotion),
    .motion_capture    = MyMotionCapture,
    .present_scale     = MyPresentScale,
    .draw_frame        = MyDrawFrame,
    .draw_frame_scaled = MyDrawFrameScaled,
};
```

`motion_record` is asked once per shown field; while it returns nonzero the
host records. Turning it off drops the history.

### E1: the record

The host arms the recorder around the game's `draw_ppu_frame` in
`CaptureSimulationFrame`, which is the only place a shown field is drawn, so
run-ahead's picture capture (the speculated frame that is actually shown) is
what gets recorded, and its hidden frames are not. A PPU line observer
(`PpuSetPictureLineObserver`, `ppu.h`) sees the live PPU immediately before
each visible line is drawn with pixels, in the beam frame driver's replay and
in line-owned paths alike, and the record keeps, per line y = 0..223:

- the 0x40-byte register image (`SnesRenderRegisters`: effective scrolls, the
  Mode 7 matrix, INIDISP, COLDATA, windows, ...);
- CGRAM, OAM, high OAM and VRAM images, each shared between lines while it is
  unchanged (`SnesRasterSnapshotStore`, the raster journal's store). VRAM is
  only compared when the PPU's VRAM write counter moved, so a field normally
  costs one VRAM copy or none (1.4 copies a field on Breath of Fire's title,
  2.3 in a widescreen town);
- the PPU's host-side picture state as it was on line 1: the widescreen side
  budget and rendered margins (`budget`, `side_left`, `side_right`,
  `frame_left`, `frame_right`), the per-layer widescreen policies, and
  whether a WS shadow layer was active (`ws_shadow`). A title that changes
  the side budget while drawing line 1 again (Breath of Fire's FieldPolicy
  does) gets what the line was finally drawn with.

A title's display palette (`PpuSetPictureLinePalette`, [TITLE_UI_HOOKS.md](TITLE_UI_HOOKS.md#display-palette))
runs before the observer, so a line's CGRAM image is the palette the line
was shown with, and a record drawn again matches the shown field. The
game's own CGRAM is untouched.

After the field, the host calls the title's `motion_capture(record)` to fill
`record->game` (zeroed, `motion_game_bytes` long) with whatever the title
needs to know what moved: camera position, actor positions. That runs before
`end_sim_frame`, with WRAM as the shown field left it.

`SnesMotionLatest()` and `SnesMotionPrevious()` give the newest record and
the one shown immediately before it, `SnesMotionFind(serial)` any record still
held, `SnesMotionSerial()` the newest serial. Two records are consecutive
shown fields when their serials differ by one in the same epoch. `Previous`
is NULL across a cut: a console reset, a state load, a rewind, closing an
overlay or menu (the host's `on_reset` path drops history), and the first
field after a field drawn without pixels (turbo's skipped pictures, netplay
re-simulation), which is recorded as `kSnesMotionRefuse_Incomplete`.

A record is **refused** (`refused != 0`, `SnesMotionRender` returns false) when
it cannot be drawn again faithfully: not every line was drawn, hi-res lines
(presented by the hi-res path), host extra objects (caller-owned pointers), a
widescreen line enhancer callback, host-overlay extraction surfaces, extra
bottom rows, or out of memory.

### E2: the transformed render

`SnesMotionRender(record, k, transform, context, out, pitch, stats)` draws the
record again into `record->width * k` by `record->height * k` pixels, in the
PPU's own format, through `PpuDrawDetachedLine` on private `Ppu` copies. It
never touches the live PPU, guest state, snapshots or determinism digests.

Output pixel (X*k + sx, Y*k + sy) comes from sub-sample phase (sx, sy). For
each phase the host calls the title's `line(context, record, phase, y, regs)`
for every line with that line's captured register image, and its
`oam(context, record, phase, first_y, oam, high_oam)` once per distinct OAM
image. A layer moved by a fractional `d` pixels is drawn, in phase `fx`, at
the integer offset `floor(fx - d)`: the PPU still samples by whole scroll
steps, and the k phases together place the layer at 1/k-pixel precision.
Phases whose rewritten registers and OAM come out identical are drawn once,
so a uniform move costs at most 2 draws per axis, not k. Distinct phases are
drawn in parallel on the shared render workers (`render_workers.h`), one
private `Ppu` per worker; the call returns when all are done. With fewer
distinct phases than about twice the workers (k = 1 is always one), each
phase is split into bands of lines, up to 8, so a single picture is drawn by
every worker too. A band starts from the record's captured host state: a
line depends only on that state and its own register image, CGRAM, OAM and
VRAM (the mosaic and brightness tables are caches each line rebuilds), so the
bands are byte-identical to the lines drawn in order.

The transform can rewrite anything in the register image: BG H/VOFS, the
Mode 7 matrix, centre and scroll, INIDISP, COLDATA, window edges. With no
transform and k = 1 the result is byte-identical to the field that was
captured: that is the identity gate below.

**Widescreen.** Records keep the widescreen side budget they were drawn
with, so margins render as they did. Side tiles that come from the global
WS shadow (world-keyed tiles a title's provider supplies) are asked for again
at the transformed scroll, so a shifted camera shows consistent sides. The
shadow describes the newest field, so such a record is drawn only while it is
still the newest record; an older `ws_shadow` record is refused.

Such a record is drawn on the workers inside a *WS shadow session*
(`WsShadowSessionBegin` in `ws_shadow.h`), which gives every worker the
entries the calling thread would have got drawing the lines in order, while
nothing shared is written during the draw:

- the title's provider is asked at most once per world tile per worker, under
  a lock (never concurrently, but possibly on a worker thread). A provider
  must answer from state that does not change during the draw, as it already
  had to for a draw that asks for one tile on several lines;
- exact provider tiles go into the shadow's tile history when the draw ends
  rather than while it runs; until then a worker reads such a cell as the
  value that entry gives it, so the draw and the history come out as before;
- margin statistics are counted per worker and added at the end;
- the periodic fold's per-row period cache is per worker, seeded from the
  shared one and not written back. It only caches what the live map shows, so
  it can matter only if the map changed in VRAM after the field read it.

The shadow refuses a session while its margin audit is on or a layer uses a
VRAM margin filter (a title callback without the provider's contract); the
record is then drawn on the calling thread, one phase after another, as
before. The motion render turns the detached-line WS shadow switch
(`PpuSetDetachedWsShadow`, now per thread) on for its own workers only. A widescreen line enhancer, a
title's post-process of the live field (Breath of Fire's battle-side blur)
and HD Mode 7 are not part of the record; a title that wants them on an
in-between applies them to the output itself.

### E4: the k-times surface

While a title's `present_scale(frame_w, frame_h)` returns k = 2..4, the host
presents a surface of `frame_w * k` by `frame_h * k` and fills it through
`draw_frame_scaled(dst, pitch, field, frame_w, frame_h, k, alpha)`; returning
0 there makes the host draw the 1x frame and enlarge it by pixel repetition.
The presenter treats the surface as the frame (`snesrecomp_opengl_set_supersample`
and the SDL viewport): the same aspect, integer scaling and `compute_viewport`
as at 1x. The OSD is drawn at the surface's size; screenshots, frame dumps,
`SNESRECOMP_SCREENSHOT_DIR` and the presentation history see the surface; the
frozen backdrop behind menus keeps one sample per pixel, at frame size.

The host keeps k = 1 for hi-res fields, an enhanced renderer's field, and
while a display shader is chosen (a CRT or scanline shader reads its input's
size as the console's). HD Mode 7 is not drawn while k > 1. Every change of k
reallocates the presenter's texture, so keep k steady while it is wanted.

### E5: fine brightness and fixed colour

INIDISP's brightness has 16 levels and a game fades by stepping it; Breath of
Fire steps it once every 2 fields at a door (15 to 0, cut, 0 to 15). An
in-between that only has whole levels shows ramp, hold, ramp, hold. E5 lets a
transform draw a line at a level between two register values. It is only
reachable through `SnesMotionRender`: the transform's third member,

```c
static void FadeLevels(void *ctx, const SnesMotionRecord *r, const SnesMotionPhase *ph,
                       unsigned y, const SnesRenderRegisters *regs, SnesMotionLevels *lv) {
  const double *b = ctx;                  /* brightness, in INIDISP steps */
  lv->brightness = (uint16_t)lround(*b * 256);
}
const SnesMotionTransform t = {MoveLine, NULL, FadeLevels};
```

`SnesMotionLevels` holds `brightness` in 1/256 of an INIDISP step (level *l*
is `l * 256`, 0..3840; Belthasar's `bri256` *b* is `b * 15`) and `fixed[3]`,
COLDATA's red, green and blue in 1/256 of a unit (0..7936). It starts as the
line's own registers (after the line callback) times 256; values over the
maximum are clamped. The integer parts replace the line's brightness nibble
and COLDATA; the forced blank bit still blanks the line.

How a fraction is drawn, so that whole values are exactly the registers'
picture and a fraction lies between its two neighbours:

- **Brightness.** The PPU composes through a per-line table from 5-bit
  component to 8-bit output (`brightnessMult`, and its halved copy). On a
  detached line with a fraction *f* the table is filled with
  `(a * (256 - f) + b * f + 128) >> 8`, *a* and *b* being the hardware levels
  at the integer brightness and the next one. Composition is unchanged. The
  compatibility renderer and the native mode 7 line read the same table.
- **Fixed colour.** Colour math is per channel and the fixed colour enters it
  before the table, with clamping and halving, so a table cannot express it.
  A line with a COLDATA fraction is drawn twice, with the fractional
  components at their integer value and one above, and each channel is
  blended by its own component's fraction. Only such lines pay for it.

Both together give, per channel, the bilinear blend of the four integer
pictures. The fractions live in host-only `Ppu` fields (`fineBrightness`,
`fineFixed`) that only detached draws (`PpuDrawDetachedLine`) honour; the
live PPU never sets them, and nothing guest-visible, serialized or hashed
changes. Phases with the same levels are still drawn once.

**HD Mode 7 is not drawn in a motion render** (E2 never drew it): a record
does not carry the HD frame, and its GPU path has its own brightness uniform.
A title that shows HD Mode 7 during a fade keeps whole levels there.

### Diagnostics

- `SNESRECOMP_MOTION_GATE=1` records every shown field (any title, opted in
  or not), draws it again with no transform at k = 1 and compares the result
  with the field just drawn, then draws it again through an E5 levels hook
  that keeps whole levels and compares that too (`levels_identical`,
  `levels_different`). It prints the first few differences and, at exit,
  `{"snesrecomp_motion_gate":{"fields":..,"identical":..,"different":..,
  "refused":..,"failed":..,"refused_<reason>":..,"levels_identical":..,...}}`.
- `SNESRECOMP_MOTION_GATE=2` also draws each identical field at every line's
  brightness *l*, *l* + 1/2 and *l* + 1 (*l* below the captured level, at
  most 14), and the same for each COLDATA component, and checks every
  channel of the half step is the rounded mean of the two integer pictures.
  `half_brightness` and `half_fixed` are `[channels where the two integer
  pictures differ, of those exactly the mean, not]`.
- `SNESRECOMP_MOTION_SERIAL=1` draws every motion render on the calling
  thread, one whole phase after another, WS shadow records through the shared
  shadow (the way before sessions and line bands). `SNESRECOMP_MOTION_COMPARE=1`
  draws every render a second time that way and compares the two byte for
  byte; with `SNESRECOMP_HOST_PROFILE=1` the exit report adds
  `stage=motion-compare renders=.. different=..` and `stage=motion-render-ws
  parallel=.. serial=..` (WS shadow records drawn in a session, and on the
  calling thread).
- `SNESRECOMP_MOTION_BENCH=<k>[d]` records every shown field and draws it again
  at scale k with a synthetic move (BG1-3 by 1/4, 1/2 and 3/4 px, sprites by
  5/8 px; `d` moves both axes), for its cost.
- With `SNESRECOMP_HOST_PROFILE=1` the exit report adds
  `video profile: stage=motion-record` (per field) and `stage=motion-render`
  (per call: phases asked for, draws made).

### Results, 2026-12-19

Release build (clang, Windows), headless (`SDL_VIDEODRIVER=dummy`), unpaced,
3,000 frames per run, `SNESRECOMP_RUNAHEAD=0` unless stated.

**Identity gate** (k = 1, no transform, byte for byte):

| Title, run | Fields | Identical | Refused |
| --- | --- | --- | --- |
| Breath of Fire, boot and name entry, `BOF_WS=0` | 3,000 | 3,000 | 0 |
| same, `BOF_WS=1` 16:9 (342 px) | 3,000 | 3,000 | 0 |
| same, 16:9 with the battle blur on | 3,000 | 3,000 | 0 |
| same, 16:9 with run-ahead 1 | 3,000 | 3,000 | 0 |
| Breath of Fire, five save states (towns, field, battles), scripted walking, 4:3 and 16:9 | 30,000 | 30,000 | 0 |
| Frame pacing test ROM | 3,000 | 3,000 | 0 |

**Guest state.** Against the engine without this change, the WRAM trace of
every frame and the end-of-run dumps were identical in every run above, and
in every cost run below. With the feature off (Breath of Fire at 4:3 and
16:9, the pacing test, and the pacing test probe with its hooks off) the
presented screenshot at frame 2,400 was identical too.

**Cost** per call, mean / max in ms (max includes the first field's
allocations). Recording: 0.029 to 0.043 mean, 3 to 8 max, on every run.
Without recording, the whole raster capture of a Breath of Fire field is
0.34 ms (4:3 field) and 1.49 ms (16:9 town).

| Render (BENCH) | BoF field, 4:3 | BoF name entry, 4:3 | BoF town, 16:9 + WS shadow (serial) |
| --- | --- | --- | --- |
| k = 1 | 0.28 / 0.61 | 0.30 / 0.72 | 0.81 / 1.54 |
| k = 2, horizontal (2 draws) | 0.36 / 1.06 | 0.36 / 0.95 | 1.71 / 7.36 |
| k = 4, horizontal (4 draws) | 0.46 / 2.58 | 0.46 / 1.88 | 3.63 / 6.76 |
| k = 2, diagonal (4 draws) | 0.42 / 2.56 | 0.53 / 3.49 | - |
| k = 4, diagonal (16 draws) | 1.44 / 2.89 | 1.55 / 5.39 | 13.12 / 21.15 |

The bench moves three layers by different amounts, so its diagonal case
draws every phase; a camera pan that moves all layers alike needs 4 draws at
any k. A 240 Hz present has 4.2 ms. On the 4:3 field every case fits with
the workers; a widescreen record with WS shadow sides was then drawn serially
and fitted only at k <= 2 for a one-axis move, and not at k = 4 diagonal (see
the parallel WS shadow results below).

**Probe.** A scratch copy of the pacing test's port (not committed) opts in,
decouples presentation at 240 Hz and interpolates BG1's scroll between the
last two records with `SnesMotionRender`. Paced, dummy video, every present
of frames 200..260 dumped: the BG1 offset between consecutive presents was
within one output column (1/k px) of the continuous motion for every pair at
k = 1 (243 pairs), k = 2 (82 pairs, 71 with a half-pixel part) and k = 4 at
120 Hz (60 pairs). At k >= 2 the per-present PPM dump itself limits the run
to about one present per frame; without dumping, the same runs made about four
renders a frame (0.25, 0.30 and 0.40 ms mean at k = 1, 2, 4).

### E5 results, 2026-12-19

Release build (clang, Windows), headless, unpaced, 3,000 frames per run.
Breath of Fire is the `bof-wt/m10` tree built against this engine.

**Unit test** (`tests/ppu/ppu_motion_test.c`): in mode 1 (span renderer)
with fixed-colour add, add-half, subtract and subtract-half, mode 4
(compatibility renderer) with add and subtract, and mode 7 EXTBG (native
mode 7 line) with add and subtract-half: brightness `l * 256` through the
hook equals a live field drawn at INIDISP *l* for l = 0..15; whole COLDATA
through the hook equals a live field with that COLDATA; *l* + 1/2 and
COLDATA + 1/2 are per channel the rounded mean of the neighbouring live
fields (0.5 to 2.6 million differing channels per variant for brightness,
50 to 140 thousand for COLDATA); a red-only quarter blends red alone, by a
quarter; and the live PPU is untouched.

**Gate** (`SNESRECOMP_MOTION_GATE=2`), every field identical, identical
through the levels hook, and every half step the exact rounded mean:

| Run | Fields | Half brightness channels | Half COLDATA channels |
| --- | --- | --- | --- |
| BoF boot and name entry, 4:3 | 3,000 | 54,385,219 | 0 (no fixed-colour math) |
| same, 16:9 | 3,000 | 54,385,219 | 0 |
| BoF, five save states with scripted walking, 4:3 | 15,000 | 612,946,259 | 236,704,337 |
| same, 16:9 | 15,000 | 748,901,156 | 354,484,433 |
| Frame pacing test ROM | 3,000 | 515,966,208 | 0 |

`GATE=1` on Breath of Fire boot: 3,000 / 3,000 identical, 3,000 / 3,000
identical through the levels hook.

**Guest state.** Against the engine without E5 (591bf3bc), the WRAM trace
and end dumps were identical for every run above and for a feature-off run
of each (BoF 4:3, 16:9, pacing test); the presented screenshot at frame 2,400
was identical too, with the feature off and on.

**Door fades (probe).** A scratch build (not committed) drew, for every
field whose brightness differs from the field before it, that field at the
previous level, a quarter, half and three quarters of the way, and its own
level. Breath of Fire's map changes in three of the save states fade 15 to
0, one step every 2 fields, black, then 0 to 15, as the design measured;
240 such fields at 4:3 and 240 at 16:9 (and 194 in the boot run's fades) all
came out with mean luma in order across the five pictures (a field going
from 7 to 6: 3.219, 3.081, 2.943, 2.803, 2.664). A render at a
fractional brightness cost 0.25 to 0.37 ms median at 4:3 and 0.37 to 0.87 ms
at 16:9 (p95 0.5 / 3.7 ms), in line with the plain k = 1 renders above: the table is rebuilt
per line instead of per change, 32 entries.

### Parallel WS shadow renders and line bands, 2026-12-19

Release build (clang, Windows), headless, unpaced, 3,000 frames per run,
Breath of Fire (`bof-wt/m10` tree) against the engine before this change
(02634cf9) and after. 4:3 is `BOF_WS=0`; 16:9 and 32:9 are `BOF_WS=1` with
`BOF_WS_ASPECT`. Sources: the boot and name entry, and five save states
(towns, field, battles) with scripted walking.

**Same output.** `SNESRECOMP_MOTION_GATE=1` and `=2` at 4:3, 16:9 and 32:9
from each of the six sources: 54,000 fields, every one identical to the live
field, identical through the levels hook, and every half step the exact
rounded mean. `SNESRECOMP_MOTION_COMPARE=1` with the bench at k = 1, 2, 4, 2d
and 4d, at 16:9 and 32:9, from the boot and three save states: 120,000
renders (about 68,000 of them WS shadow records, every one drawn in a
session), each byte-identical to the same render drawn the serial way. The
unit test draws a widescreen field whose sides come from a provider with
exact, override and miss answers, moved by 8 1/3 px, at k = 1, 2 and 4, on
the workers and on the calling thread from the same shadow state: same
pixels, same tile history, same margin statistics (it fails if the history
entries are not made, or if a worker reads a queued cell from the history).

**Guest state.** In every run above and below, the WRAM trace of every frame
and the end-of-run dumps were identical to the engine before; with the
feature off (18 runs: three aspects, six sources) the presented screenshot at
frame 2,400 was identical too.

**Cost** of one render, mean / max in ms, bench move, four participants (the
render workers' default). Another process was using 25 to 40 % of the CPU
during these runs, so the maxima are noisy; the runs before and after were
interleaved, two at a time.

| Run | before | after | after, `MOTION_SERIAL=1` |
| --- | --- | --- | --- |
| town, 16:9, k = 1 | 1.11 / 2.64 | 0.36 / 0.88 | 1.18 / 6.98 |
| town, 16:9, k = 2 | 2.38 / 5.59 | 0.58 / 2.17 | 2.22 / 3.21 |
| town, 16:9, k = 4 | 4.57 / 11.62 | 1.09 / 7.33 | 4.54 / 8.25 |
| town, 16:9, k = 4 diagonal | 17.19 / 27.57 | 3.08 / 5.31 | 17.54 / 24.14 |
| town, 32:9, k = 1 | 4.23 / 74.49 | 1.23 / 22.21 | 4.18 / 46.37 |
| town, 32:9, k = 2 | 8.06 / 46.98 | 1.57 / 4.14 | 6.20 / 9.41 |
| town, 32:9, k = 4 | 12.84 / 17.31 | 2.70 / 4.52 | 13.33 / 22.55 |
| town, 32:9, k = 4 diagonal | 53.55 / 200.19 | 8.50 / 42.22 | 48.09 / 123.53 |
| field, 16:9, k = 1 | 0.61 / 1.43 | 0.22 / 0.56 | 0.62 / 1.08 |
| field, 32:9, k = 1 | 1.42 / 2.98 | 0.47 / 1.23 | 1.41 / 2.42 |
| field, 32:9, k = 4 | 10.96 / 44.47 | 2.42 / 27.19 | 7.24 / 12.72 |
| town, 4:3, k = 1 | 0.32 / 0.59 | 0.15 / 0.45 | - |
| town, 4:3, k = 4 diagonal | 1.56 / 2.45 | 1.55 / 2.43 | - |

("town" is the save state whose fields are all WS shadow records at 16:9 and
32:9, "field" the one with 86 % of them.) A WS shadow record now costs about
what a 4:3 one did per pixel: on average a third of before at k = 1, a fifth to a sixth
at k = 4 diagonal. A 16:9 in-between fits a 240 Hz present (4.2 ms) at every
k for a one-axis move and at k = 4 diagonal; at 32:9 it fits at k <= 4 for a
one-axis move, not at k = 4 diagonal. At 4:3, k = 1 halves (line bands); with
16 phases there was already one per worker.

### Limits and not verified

- Only presentation through the desktop host is wired. Nothing was shown on a
  real display; the k-times surface was checked through the host's own
  present dumps and the dummy SDL presenter, not on OpenGL or Direct3D 11.
- The record keeps line 1's host-side state for the whole field. A legacy
  `ppu_runLine` host whose widescreen OAM motion changes per line is drawn
  with line 1's.
- VRAM changes are found through the PPU's VRAM write counter; a writer that
  changes `ppu->vram` without counting would be missed within a field.
- WS shadow sessions were measured on Breath of Fire only (one provider, with a
  periodic fold layer on the world map). The VRAM-filter and audit paths still
  draw serially, and were not timed.
- Drawing a WS shadow record asks the title's provider again and so bumps the
  shadow's own statistics and tile history (presentation state only). In a
  session the provider is asked once per tile per worker rather than once per
  line that shows the tile, so a provider with its own counters sees fewer
  calls; its answers, the history and the statistics are the same.
- E6 (a GPU compositor) is not part of this. E5 levels are not applied to
  HD Mode 7, which motion renders do not draw.
- The cost of a COLDATA fraction (the affected lines drawn twice) was not
  timed on a game; Breath of Fire's fades only step brightness.
- Choosing the levels (fitting the fade's period, so a step every 2 fields
  becomes an even ramp) is the title's job; no title does it yet.
