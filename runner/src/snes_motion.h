#ifndef SNESRECOMP_SNES_MOTION_H
#define SNESRECOMP_SNES_MOTION_H

/* Smooth motion, engine items E1, E2 and E5 (docs/SMOOTH_MOTION.md).
 *
 * E1, the motion record: while a title opts in, the host keeps an immutable
 * copy of each SHOWN field (the one CaptureSimulationFrame drew, including
 * run-ahead's speculated picture) in a ring of three: every line's register
 * image, palette, OAM and high OAM, VRAM (shared between lines while it does
 * not change), the PPU's host-side picture state (widescreen side budget and
 * layer policies) and an optional block of title data. A reset, state load,
 * rewind commit or overlay close (the host's on_reset path) drops history.
 *
 * E2, the transformed render: draw a record again on private PPU copies, with
 * per-line register rewrites and a per-frame OAM rewrite, at k x k sub-sample
 * phases, into a k-times surface. Never touches the live PPU, guest state,
 * snapshots or determinism digests. With no transform and k = 1 the result is
 * byte-identical to the field that was captured (the identity gate).
 *
 * Main thread only, except that renders fan out to render workers inside
 * SnesMotionRender, which returns only when they are done. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "snes/ppu.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  kSnesMotionLines = 224,
  kSnesMotionHistory = 3,
  kSnesMotionMaxScale = 4,
};

/* Why a record cannot be drawn again. Zero: it can. */
enum {
  kSnesMotionRefuse_Incomplete = 1 << 0,   /* not every line 1..224 was drawn */
  kSnesMotionRefuse_Hires = 1 << 1,        /* hi-res lines: presented by the hi-res path */
  kSnesMotionRefuse_ExtraObjects = 1 << 2, /* host objects: caller-owned pointers */
  kSnesMotionRefuse_LineEnhancer = 1 << 3, /* a widescreen line enhancer callback */
  kSnesMotionRefuse_Overlay = 1 << 4,      /* host-overlay extraction surfaces */
  kSnesMotionRefuse_Memory = 1 << 5,       /* out of memory while recording */
  kSnesMotionRefuse_Overscan = 1 << 6,     /* extra bottom rows */
};

typedef struct SnesMotionRecordPrivate SnesMotionRecordPrivate;

typedef struct SnesMotionRecord {
  /* serial counts every shown field the recorder saw (refused ones too);
   * frame is the host's simulation frame number for it; epoch changes when
   * history is dropped. Two records are consecutive shown fields when their
   * serials differ by one in the same epoch. */
  uint32_t serial, frame, epoch;
  unsigned refused;                 /* kSnesMotionRefuse_* bits */
  /* Output geometry: pixels per row and rows. width is
   * 256 + frame_left + frame_right, the live renderBuffer's layout. */
  int width, height;
  /* The widescreen side budget at capture: extraLeftRight, the rendered
   * margins (extraLeftCur / extraRightCur) and the frame origin. */
  uint16_t budget, side_left, side_right, frame_left, frame_right;
  /* A global WS shadow layer (world-keyed side tiles) was active. */
  bool ws_shadow;
  /* Per line y = 0..223 (screen row y, beam line y + 1): the registers and
   * the memory images it was drawn from. Images are shared between lines
   * while they do not change. Read-only. */
  SnesRenderRegisters regs[kSnesMotionLines];
  const uint16_t *cgram[kSnesMotionLines];
  const uint16_t *oam[kSnesMotionLines];
  const uint8_t *high_oam[kSnesMotionLines];
  const uint16_t *vram[kSnesMotionLines];
  /* Title data, motion_game_bytes long, zeroed per record and filled by the
   * title's motion_capture hook. NULL when the title asked for none. */
  void *game;
  size_t game_bytes;
  SnesMotionRecordPrivate *priv;
} SnesMotionRecord;

/* ── E1: recording. Host-driven. ──────────────────────────────────────── */

/* Arm or disarm recording. game_bytes sizes each record's title block.
 * Disarming drops history; arming again starts empty. */
void SnesMotionSetEnabled(bool enabled, size_t game_bytes);
bool SnesMotionEnabled(void);
/* Around the shown field's draw_ppu_frame. End returns the record just made
 * (refused or not), or NULL when not armed. */
void SnesMotionBeginField(uint32_t frame);
SnesMotionRecord *SnesMotionEndField(void);
/* The timeline jumped: older records never pair with newer ones. */
void SnesMotionDropHistory(void);

/* The newest record of the current epoch, or NULL. */
const SnesMotionRecord *SnesMotionLatest(void);
/* The record shown immediately before the newest one (serial - 1, same
 * epoch), or NULL: a cut. Either may be refused; check ->refused. */
const SnesMotionRecord *SnesMotionPrevious(void);
/* The newest record's serial; 0 before the first. */
uint32_t SnesMotionSerial(void);
/* The record with this serial in the current epoch, if still held. */
const SnesMotionRecord *SnesMotionFind(uint32_t serial);

/* ── E2: the transformed render. ──────────────────────────────────────── */

/* One sub-sample phase of a k-times render. Output pixel (X*k + sx, Y*k + sy)
 * comes from phase (sx, sy)'s 1x picture at (X, Y), so the phase samples
 * source position (X + fx, Y + fy), fx = sx / k, fy = sy / k. A transform
 * that moves a layer by a fractional d pixels draws it, in this phase, at
 * the integer offset floor(fx - d) (the PPU samples by integer scroll). */
typedef struct SnesMotionPhase {
  unsigned k, sx, sy;
  double fx, fy;
} SnesMotionPhase;

/* Rewrite line y's register image for one phase: effective BG1-4 H/VOFS,
 * the Mode 7 matrix, centre and scroll (m7matrix[0..7] = A, B, C, D, X, Y,
 * HOFS, VOFS), INIDISP, COLDATA (fixedColor), window edges, or anything else
 * in the image. regs starts as the captured image. Called on the calling
 * thread, before any render. */
typedef void SnesMotionLineFn(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned y, SnesRenderRegisters *regs);
/* Move OAM entries for one phase. oam / high_oam start as the captured image
 * first used on line first_y; lines that share that image share the result.
 * Called on the calling thread. */
typedef void SnesMotionOamFn(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned first_y, uint16_t oam[256],
    uint8_t high_oam[32]);
/* E5: a line's brightness and fixed colour finer than the registers hold.
 * brightness is INIDISP's master brightness in 1/256 of a step: level l is
 * l * 256, so 0..3840 (kSnesMotionBrightnessMax); Belthasar's bri256 b is
 * b * 15. fixed[] is COLDATA's red, green and blue in 1/256 of a unit:
 * component c is c * 256, so 0..7936 (kSnesMotionFixedMax). Each output
 * channel is the linear blend of the line drawn at the integer value below
 * and the one above, so whole values draw exactly what the registers would,
 * and a fraction lies between the two neighbouring integer pictures. */
enum {
  kSnesMotionBrightnessMax = 15 * 256,
  kSnesMotionFixedMax = 31 * 256,
};
typedef struct SnesMotionLevels {
  uint16_t brightness;
  uint16_t fixed[3];  /* r, g, b */
} SnesMotionLevels;
/* Set line y's levels for one phase. levels starts as regs' own values (the
 * INIDISP brightness and COLDATA after the line callback), times 256; values
 * above the maximum are clamped. The result replaces regs' brightness nibble
 * and COLDATA (their integer parts) for this line; INIDISP's forced blank bit
 * still blanks the line. Called on the calling thread, after line. */
typedef void SnesMotionLevelsFn(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned y, const SnesRenderRegisters *regs,
    SnesMotionLevels *levels);
typedef struct SnesMotionTransform {
  SnesMotionLineFn *line;   /* NULL: registers as captured */
  SnesMotionOamFn *oam;     /* NULL: OAM as captured */
  SnesMotionLevelsFn *levels; /* NULL: whole levels, as the registers say (E5) */
} SnesMotionTransform;

typedef struct SnesMotionRenderStats {
  unsigned phases;        /* k * k */
  unsigned renders;       /* distinct phases actually drawn */
  unsigned participants;  /* threads that drew them */
  unsigned bands;         /* line bands each phase was split into */
  double plan_ms, render_ms, gather_ms;
} SnesMotionRenderStats;

/* Draw record with transform at scale k (1..kSnesMotionMaxScale) into out:
 * record->width * k columns by record->height * k rows of 32-bit pixels, the
 * PPU's own format, pitch bytes per row. Margins the PPU does not draw are
 * black. Phases whose effective registers and OAM are identical are drawn
 * once. Returns false, leaving out untouched, for a refused record, a bad k
 * or out of memory.
 *
 * Phases, and bands of lines within a phase, are drawn on the shared render
 * workers; the call returns when all are done.
 *
 * A record whose side tiles come from the global WS shadow (ws_shadow) can
 * only be drawn while it is still the latest record (the shadow describes
 * that field); an older one is refused. The shadow's provider is asked for
 * the side tiles at the transformed scroll, so a shifted camera shows a
 * consistent side picture. Such a record is drawn on the workers too, inside
 * a WS shadow session (ws_shadow.h): the provider is then asked at most once
 * per world tile per worker, under a lock, possibly on a worker thread. A
 * session the shadow refuses (margin audit, VRAM margin filter) draws it on
 * the calling thread, one phase after another. */
bool SnesMotionRender(const SnesMotionRecord *record, unsigned k,
    const SnesMotionTransform *transform, void *context,
    uint8_t *out, size_t pitch, SnesMotionRenderStats *stats);

/* Diagnostics and tests: draw every render on the calling thread, one whole
 * phase after another, WS shadow records through the shared shadow, as
 * SNESRECOMP_MOTION_SERIAL=1 does. The output is the same either way. */
void SnesMotionSetSerial(bool serial);

/* Opt-in diagnostics (SNESRECOMP_HOST_PROFILE): wall-time totals of the
 * recorder (per field) and of SnesMotionRender (per call). */
typedef struct SnesMotionProfile {
  unsigned record_count, render_count, render_phases, render_draws;
  double record_ms, record_max_ms, render_ms, render_max_ms;
  uint64_t vram_copies, line_count;
  /* Renders of WS shadow records: in a session on the workers, and on the
   * calling thread. */
  unsigned render_ws_parallel, render_ws_serial;
  /* SNESRECOMP_MOTION_COMPARE=1: renders also drawn serially and compared. */
  unsigned compare_count, compare_different;
} SnesMotionProfile;
void SnesMotionGetProfile(SnesMotionProfile *out);

/* Release every buffer and worker. Recording stays as configured. */
void SnesMotionShutdown(void);

#ifdef __cplusplus
}
#endif
#endif
