/* Smooth motion: the motion record (E1) and the transformed render (E2).
 * See snes_motion.h and docs/SMOOTH_MOTION.md. Presentation only: nothing
 * here writes guest memory, the live PPU, snapshots or digests. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L  /* clock_gettime under -std=c11 */
#endif
#include "snes_motion.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raster_snapshot.h"
#include "render_workers.h"
#include "snes/snes.h"
#include "snes/ws_shadow.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double MotionNowMs(void) {
  static LARGE_INTEGER frequency;
  LARGE_INTEGER now;
  if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&now);
  return (double)now.QuadPart * 1000.0 / (double)frequency.QuadPart;
}
#else
#include <time.h>
static double MotionNowMs(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
#endif

extern Snes *g_snes;

/* The PPU's host-side picture state: everything before the four memory
 * arrays. Register images replace its first 0x40 bytes per line. */
#define MOTION_PREFIX_BYTES offsetof(Ppu, cgram)
/* A line drawn more than once (a title redraws one after deciding its
 * policy) appends images; leave room for every line twice. */
enum { kMotionImageLimit = kSnesMotionLines * 2 };

struct SnesMotionRecordPrivate {
  uint8_t *prefix;
  SnesRasterSnapshotStore cgram, oam, high_oam, vram;
  bool seen[kSnesMotionLines];
  unsigned seen_count;
  bool started, failed, overscan;
  const uint16_t *vram_source;
  uint32_t vram_count;
  const uint16_t *vram_image;
};

typedef struct MotionPlan {
  SnesRenderRegisters regs[kSnesMotionLines];
  /* E5: per line, the fraction above the brightness and COLDATA r, g, b in
   * regs (Ppu fineBrightness, fineFixed). All zero without a levels hook. */
  uint8_t fine[kSnesMotionLines][4];
  uint16_t line_oam[kSnesMotionLines]; /* index into oam images */
  unsigned oam_images;
  uint16_t (*oam)[256];
  uint8_t (*high_oam)[32];
} MotionPlan;

static struct {
  bool enabled;
  size_t game_bytes;
  SnesMotionRecord *ring[kSnesMotionHistory];
  unsigned next;          /* ring slot the next field records into */
  SnesMotionRecord *recording, *latest;
  uint32_t serial, epoch;
  double field_ms;        /* observer time of the field being recorded */
  /* Rendering. */
  bool pool_tried;
  SnesRenderWorkers *pool;
  Ppu *work[SNES_RENDER_WORKERS_MAX];
  MotionPlan *plans[kSnesMotionMaxScale * kSnesMotionMaxScale];
  unsigned plan_oam_capacity[kSnesMotionMaxScale * kSnesMotionMaxScale];
  uint8_t *phase_pixels[kSnesMotionMaxScale * kSnesMotionMaxScale];
  size_t phase_bytes[kSnesMotionMaxScale * kSnesMotionMaxScale];
  SnesMotionProfile profile;
} g_motion;

/* ── Recording ──────────────────────────────────────────────────────── */

static void FreeRecord(SnesMotionRecord *record) {
  if (!record) return;
  if (record->priv) {
    SnesRasterSnapshotDestroy(&record->priv->cgram);
    SnesRasterSnapshotDestroy(&record->priv->oam);
    SnesRasterSnapshotDestroy(&record->priv->high_oam);
    SnesRasterSnapshotDestroy(&record->priv->vram);
    free(record->priv->prefix);
    free(record->priv);
  }
  free(record->game);
  free(record);
}

static void FreeRing(void) {
  if (g_motion.recording) PpuSetPictureLineObserver(NULL, NULL);
  for (unsigned i = 0; i < kSnesMotionHistory; ++i) {
    FreeRecord(g_motion.ring[i]);
    g_motion.ring[i] = NULL;
  }
  g_motion.recording = g_motion.latest = NULL;
  g_motion.next = 0;
}

static SnesMotionRecord *RecordSlot(unsigned slot) {
  SnesMotionRecord *record = g_motion.ring[slot];
  if (record && record->game_bytes == g_motion.game_bytes) return record;
  FreeRecord(record);
  g_motion.ring[slot] = NULL;
  record = calloc(1, sizeof(*record));
  if (!record) return NULL;
  record->priv = calloc(1, sizeof(*record->priv));
  if (record->priv) record->priv->prefix = malloc(MOTION_PREFIX_BYTES);
  if (g_motion.game_bytes) record->game = calloc(1, g_motion.game_bytes);
  record->game_bytes = g_motion.game_bytes;
  if (!record->priv || !record->priv->prefix || (g_motion.game_bytes && !record->game)) {
    FreeRecord(record);
    return NULL;
  }
  g_motion.ring[slot] = record;
  return record;
}

void SnesMotionSetEnabled(bool enabled, size_t game_bytes) {
  if (enabled == g_motion.enabled && game_bytes == g_motion.game_bytes) return;
  FreeRing();
  ++g_motion.epoch;
  g_motion.enabled = enabled;
  g_motion.game_bytes = enabled ? game_bytes : 0;
}

bool SnesMotionEnabled(void) { return g_motion.enabled; }

static void StartField(SnesMotionRecordPrivate *priv, const Ppu *ppu) {
  priv->started = true;
  priv->failed = !SnesRasterSnapshotBegin(&priv->cgram, sizeof(ppu->cgram), kMotionImageLimit) ||
      !SnesRasterSnapshotBegin(&priv->oam, sizeof(ppu->oam), kMotionImageLimit) ||
      !SnesRasterSnapshotBegin(&priv->high_oam, sizeof(ppu->highOam), kMotionImageLimit) ||
      !SnesRasterSnapshotBegin(&priv->vram, sizeof(ppu->vram), kMotionImageLimit);
  memset(priv->seen, 0, sizeof(priv->seen));
  priv->seen_count = 0;
  priv->vram_source = priv->vram_image = NULL;
  memcpy(priv->prefix, ppu, MOTION_PREFIX_BYTES);
}

static void ObserveLine(const Ppu *ppu, int line, void *context) {
  SnesMotionRecord *record = context;
  SnesMotionRecordPrivate *priv = record->priv;
  const double start = MotionNowMs();
  if (line > kSnesMotionLines) {
    priv->overscan = true;
    return;
  }
  if (line < 1) return;
  /* Line 1 starts the field, and starts it again when a title redraws it
   * (Breath of Fire decides its widescreen policy on line 1, then redraws
   * that line with it): its PPU host state is the field's. */
  if (line == 1) StartField(priv, ppu);
  if (!priv->started || priv->failed) return;
  const unsigned y = (unsigned)line - 1;
  memcpy(&record->regs[y], ppu, sizeof(record->regs[y]));
  record->cgram[y] = SnesRasterSnapshotCapture(&priv->cgram, ppu->cgram, true);
  record->oam[y] = SnesRasterSnapshotCapture(&priv->oam, ppu->oam, true);
  record->high_oam[y] = SnesRasterSnapshotCapture(&priv->high_oam, ppu->highOam, true);
  /* VRAM is 64 KB: share the previous line's image while the PPU's write
   * counter says no store happened, rather than comparing it every line.
   * Title-owned picture memory (renderVram) has no counter: compare. */
  const uint16_t *source = PpuRenderVram(ppu);
  if (priv->vram_image && source == priv->vram_source && source == ppu->vram &&
      ppu->vramWriteCount == priv->vram_count) {
    record->vram[y] = priv->vram_image;
  } else {
    record->vram[y] = SnesRasterSnapshotCapture(&priv->vram, source, true);
    priv->vram_image = record->vram[y];
    priv->vram_source = source;
    priv->vram_count = ppu->vramWriteCount;
    ++g_motion.profile.vram_copies;
  }
  if (!record->cgram[y] || !record->oam[y] || !record->high_oam[y] || !record->vram[y]) {
    priv->failed = true;
    return;
  }
  if (!priv->seen[y]) { priv->seen[y] = true; ++priv->seen_count; }
  ++g_motion.profile.line_count;
  g_motion.field_ms += MotionNowMs() - start;
}

void SnesMotionBeginField(uint32_t frame) {
  if (!g_motion.enabled) return;
  if (g_motion.recording) PpuSetPictureLineObserver(NULL, NULL);
  g_motion.recording = NULL;
  /* Never the newest or the one before it: the ring's oldest slot. */
  SnesMotionRecord *record = RecordSlot(g_motion.next);
  if (!record) return;
  SnesMotionRecordPrivate *priv = record->priv;
  priv->started = priv->failed = priv->overscan = false;
  priv->seen_count = 0;
  record->frame = frame;
  g_motion.recording = record;
  g_motion.field_ms = 0;
  PpuSetPictureLineObserver(ObserveLine, record);
}

static bool PpuHasOverlaySurfaces(const Ppu *ppu) {
  for (unsigned i = 0; i < kPpuOverlaySource_Count; ++i)
    if (ppu->overlayRenderBuffer[i]) return true;
  return false;
}

SnesMotionRecord *SnesMotionEndField(void) {
  SnesMotionRecord *record = g_motion.recording;
  if (!g_motion.enabled || !record) return NULL;
  const double start = MotionNowMs();
  PpuSetPictureLineObserver(NULL, NULL);
  g_motion.recording = NULL;
  SnesMotionRecordPrivate *priv = record->priv;
  const Ppu *live = g_snes ? g_snes->ppu : NULL;
  unsigned refused = 0;
  if (!priv->started || priv->seen_count != kSnesMotionLines) refused |= kSnesMotionRefuse_Incomplete;
  if (priv->failed) refused |= kSnesMotionRefuse_Memory;
  if (priv->overscan) refused |= kSnesMotionRefuse_Overscan;
  if (!refused && live) {
    const Ppu *field = (const Ppu *)priv->prefix;
    /* A policy the title set after line 1 without redrawing it governs every
     * other line: keep the live layout rather than line 1's. */
    if (live->extraLeftCur != field->extraLeftCur || live->extraRightCur != field->extraRightCur ||
        live->extraFrameLeft != field->extraFrameLeft || live->extraFrameRight != field->extraFrameRight ||
        live->extraLeftRight != field->extraLeftRight)
      memcpy(priv->prefix + sizeof(SnesRenderRegisters), (const uint8_t *)live + sizeof(SnesRenderRegisters),
             MOTION_PREFIX_BYTES - sizeof(SnesRenderRegisters));
    if (live->hiresAny) refused |= kSnesMotionRefuse_Hires;
    if (live->extraObjectCount || field->extraObjectCount) refused |= kSnesMotionRefuse_ExtraObjects;
    if (live->widescreenLineEnhancer || field->widescreenLineEnhancer)
      refused |= kSnesMotionRefuse_LineEnhancer;
    if (PpuHasOverlaySurfaces(live) || PpuHasOverlaySurfaces(field)) refused |= kSnesMotionRefuse_Overlay;
    if (live->extraBottomCur) refused |= kSnesMotionRefuse_Overscan;
  }
  const Ppu *field = (const Ppu *)priv->prefix;
  record->refused = refused;
  record->serial = ++g_motion.serial;
  record->epoch = g_motion.epoch;
  record->height = kSnesMotionLines;
  record->budget = field->extraLeftRight;
  record->side_left = field->extraLeftCur;
  record->side_right = field->extraRightCur;
  record->frame_left = field->extraFrameLeft;
  record->frame_right = field->extraFrameRight;
  record->width = kPpuXPixels + field->extraFrameLeft + field->extraFrameRight;
  record->ws_shadow = false;
  for (int layer = 0; layer < 4; ++layer)
    if (WsShadowLayerActive(layer)) record->ws_shadow = true;
  if (record->game) memset(record->game, 0, record->game_bytes);
  g_motion.latest = record;
  g_motion.next = (g_motion.next + 1) % kSnesMotionHistory;
  const double ms = g_motion.field_ms + MotionNowMs() - start;
  g_motion.profile.record_ms += ms;
  if (ms > g_motion.profile.record_max_ms) g_motion.profile.record_max_ms = ms;
  ++g_motion.profile.record_count;
  return record;
}

void SnesMotionDropHistory(void) { ++g_motion.epoch; }

const SnesMotionRecord *SnesMotionLatest(void) {
  const SnesMotionRecord *record = g_motion.latest;
  return record && record->epoch == g_motion.epoch ? record : NULL;
}

const SnesMotionRecord *SnesMotionFind(uint32_t serial) {
  for (unsigned i = 0; i < kSnesMotionHistory; ++i) {
    const SnesMotionRecord *record = g_motion.ring[i];
    if (record && record != g_motion.recording && record->serial == serial &&
        record->epoch == g_motion.epoch && serial)
      return record;
  }
  return NULL;
}

const SnesMotionRecord *SnesMotionPrevious(void) {
  const SnesMotionRecord *latest = SnesMotionLatest();
  return latest ? SnesMotionFind(latest->serial - 1) : NULL;
}

uint32_t SnesMotionSerial(void) {
  const SnesMotionRecord *latest = SnesMotionLatest();
  return latest ? latest->serial : 0;
}

/* ── Rendering ──────────────────────────────────────────────────────── */

static unsigned OamSegments(const SnesMotionRecord *record) {
  unsigned count = 0;
  for (unsigned y = 0; y < kSnesMotionLines; ++y)
    if (!y || record->oam[y] != record->oam[y - 1] || record->high_oam[y] != record->high_oam[y - 1])
      ++count;
  return count;
}

static MotionPlan *PlanSlot(unsigned index, unsigned oam_images) {
  MotionPlan *plan = g_motion.plans[index];
  if (!plan) {
    plan = g_motion.plans[index] = calloc(1, sizeof(*plan));
    if (!plan) return NULL;
  }
  if (g_motion.plan_oam_capacity[index] < oam_images) {
    free(plan->oam); free(plan->high_oam);
    plan->oam = malloc(sizeof(*plan->oam) * oam_images);
    plan->high_oam = malloc(sizeof(*plan->high_oam) * oam_images);
    g_motion.plan_oam_capacity[index] = plan->oam && plan->high_oam ? oam_images : 0;
    if (!g_motion.plan_oam_capacity[index]) return NULL;
  }
  return plan;
}

/* E5: ask the title for line y's fine levels and split them into the
 * register image's integer parts and the PPU's fractions. */
static void ApplyLevels(MotionPlan *plan, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, const SnesMotionTransform *transform, void *context,
    unsigned y) {
  SnesRenderRegisters *regs = &plan->regs[y];
  SnesMotionLevels levels;
  levels.brightness = (uint16_t)((regs->inidisp & 0xf) << 8);
  for (int c = 0; c < 3; ++c) levels.fixed[c] = (uint16_t)(((regs->fixedColor >> (5 * c)) & 0x1f) << 8);
  transform->levels(context, record, phase, y, regs, &levels);
  unsigned brightness = levels.brightness;
  if (brightness > kSnesMotionBrightnessMax) brightness = kSnesMotionBrightnessMax;
  regs->inidisp = (uint8_t)((regs->inidisp & 0xf0) | (brightness >> 8));
  plan->fine[y][0] = (uint8_t)brightness;
  uint16_t fixed = (uint16_t)(regs->fixedColor & 0x8000);
  for (int c = 0; c < 3; ++c) {
    unsigned v = levels.fixed[c];
    if (v > kSnesMotionFixedMax) v = kSnesMotionFixedMax;
    fixed = (uint16_t)(fixed | (v >> 8) << (5 * c));
    plan->fine[y][1 + c] = (uint8_t)v;
  }
  regs->fixedColor = fixed;
}

static void BuildPlan(MotionPlan *plan, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, const SnesMotionTransform *transform, void *context) {
  memcpy(plan->regs, record->regs, sizeof(plan->regs));
  if (transform && transform->line)
    for (unsigned y = 0; y < kSnesMotionLines; ++y)
      transform->line(context, record, phase, y, &plan->regs[y]);
  memset(plan->fine, 0, sizeof(plan->fine));
  if (transform && transform->levels)
    for (unsigned y = 0; y < kSnesMotionLines; ++y)
      ApplyLevels(plan, record, phase, transform, context, y);
  unsigned image = 0;
  for (unsigned y = 0; y < kSnesMotionLines; ++y) {
    if (y && record->oam[y] == record->oam[y - 1] && record->high_oam[y] == record->high_oam[y - 1]) {
      plan->line_oam[y] = plan->line_oam[y - 1];
      continue;
    }
    memcpy(plan->oam[image], record->oam[y], sizeof(plan->oam[image]));
    memcpy(plan->high_oam[image], record->high_oam[y], sizeof(plan->high_oam[image]));
    if (transform && transform->oam)
      transform->oam(context, record, phase, y, plan->oam[image], plan->high_oam[image]);
    plan->line_oam[y] = (uint16_t)image++;
  }
  plan->oam_images = image;
}

static bool SamePlan(const MotionPlan *a, const MotionPlan *b) {
  return a->oam_images == b->oam_images &&
      !memcmp(a->regs, b->regs, sizeof(a->regs)) &&
      !memcmp(a->fine, b->fine, sizeof(a->fine)) &&
      !memcmp(a->line_oam, b->line_oam, sizeof(a->line_oam)) &&
      !memcmp(a->oam, b->oam, sizeof(*a->oam) * a->oam_images) &&
      !memcmp(a->high_oam, b->high_oam, sizeof(*a->high_oam) * a->oam_images);
}

/* Lines [y0, y1) of one phase on a private PPU: the captured host state,
 * then each line's effective registers and images, drawn with the ordinary
 * line renderer. A line depends only on that state and its own images (the
 * mosaic and brightness tables are caches the line rebuilds), so a band of
 * lines drawn from the captured state is the same as those lines drawn after
 * the ones above them. */
static void RenderPlan(Ppu *p, const SnesMotionRecord *record, const MotionPlan *plan,
    uint8_t *pixels, size_t pitch, unsigned y0, unsigned y1) {
  memcpy(p, record->priv->prefix, MOTION_PREFIX_BYTES);
  p->renderBuffer = pixels;
  p->renderPitch = (uint32_t)pitch;
  p->renderVram = NULL;
  p->extraObjects = NULL;
  p->extraObjectCount = 0;
  p->hdFrame = NULL;
  p->hdCapture = NULL;
  p->hiresBuffer = NULL;
  p->hiresPitch = 0;
  p->widescreenLineEnhancer = NULL;
  p->widescreenLineEnhancerContext = NULL;
  memset(p->overlayRenderBuffer, 0, sizeof(p->overlayRenderBuffer));
  for (unsigned y = y0; y < y1; ++y)
    memset(pixels + y * pitch, 0, (size_t)record->width * 4);
  /* No line 0: the replay that drew the field starts at line 1 from the
   * state the prefix holds (mosaic table, field parity, sprite history). */
  const uint16_t *palette = NULL;
  unsigned oam = ~0u;
  for (unsigned y = y0; y < y1; ++y) {
    memcpy(p, &plan->regs[y], sizeof(plan->regs[y]));
    p->fineBrightness = plan->fine[y][0];
    memcpy(p->fineFixed, &plan->fine[y][1], sizeof(p->fineFixed));
    if (record->cgram[y] != palette) {
      palette = record->cgram[y];
      memcpy(p->cgram, palette, sizeof(p->cgram));
    }
    if (plan->line_oam[y] != oam) {
      oam = plan->line_oam[y];
      memcpy(p->oam, plan->oam[oam], sizeof(p->oam));
      memcpy(p->highOam, plan->high_oam[oam], sizeof(p->highOam));
    }
    p->renderVram = record->vram[y];
    PpuDrawDetachedLine(p, (int)y + 1);
  }
}

typedef struct RenderJob {
  const SnesMotionRecord *record;
  unsigned k, distinct[kSnesMotionMaxScale * kSnesMotionMaxScale];
  unsigned source[kSnesMotionMaxScale * kSnesMotionMaxScale];
  uint8_t *direct;   /* k = 1 with one plan: draw straight into out */
  size_t direct_pitch;
  uint8_t *out;
  size_t pitch;
  unsigned bands;  /* tasks per distinct phase: bands of lines */
  bool session;    /* WS shadow session: bind each participant */
  bool used_slot[SNES_RENDER_WORKERS_MAX];
} RenderJob;

/* Task i: band i % bands of distinct phase i / bands. */
static void RenderRange(void *context, size_t begin, size_t end, unsigned slot) {
  RenderJob *job = context;
  job->used_slot[slot] = true;
  bool ws_was = false;
  if (job->session) {
    ws_was = PpuDetachedWsShadow();
    PpuSetDetachedWsShadow(true);
    WsShadowSessionBindThread(slot);
  }
  const unsigned lines = (unsigned)job->record->height;
  for (size_t i = begin; i < end; ++i) {
    const unsigned phase = job->distinct[i / job->bands], band = (unsigned)(i % job->bands);
    const unsigned y0 = band * lines / job->bands, y1 = (band + 1) * lines / job->bands;
    if (job->direct)
      RenderPlan(g_motion.work[slot], job->record, g_motion.plans[phase], job->direct,
                 job->direct_pitch, y0, y1);
    else
      RenderPlan(g_motion.work[slot], job->record, g_motion.plans[phase],
                 g_motion.phase_pixels[phase], (size_t)job->record->width * 4, y0, y1);
  }
  if (job->session) {
    WsShadowSessionUnbindThread();
    PpuSetDetachedWsShadow(ws_was);
  }
}

/* Interleave the phase pictures: output row r is source row r / k of the
 * phases with sy = r % k. */
static void GatherRange(void *context, size_t begin, size_t end, unsigned slot) {
  (void)slot;
  RenderJob *job = context;
  const unsigned k = job->k, width = (unsigned)job->record->width;
  for (size_t r = begin; r < end; ++r) {
    const unsigned y = (unsigned)r / k, sy = (unsigned)r % k;
    uint32_t *dst = (uint32_t *)(job->out + r * job->pitch);
    const uint32_t *src[kSnesMotionMaxScale];
    for (unsigned sx = 0; sx < k; ++sx)
      src[sx] = (const uint32_t *)g_motion.phase_pixels[job->source[sy * k + sx]] + (size_t)y * width;
    if (k == 2) {
      for (unsigned x = 0; x < width; ++x) { dst[0] = src[0][x]; dst[1] = src[1][x]; dst += 2; }
    } else if (k == 4) {
      for (unsigned x = 0; x < width; ++x) {
        dst[0] = src[0][x]; dst[1] = src[1][x]; dst[2] = src[2][x]; dst[3] = src[3][x]; dst += 4;
      }
    } else {
      for (unsigned x = 0; x < width; ++x)
        for (unsigned sx = 0; sx < k; ++sx) *dst++ = src[sx][x];
    }
  }
}

static bool EnsureWorkers(unsigned count) {
  for (unsigned i = 0; i < count; ++i)
    if (!g_motion.work[i] && !(g_motion.work[i] = calloc(1, sizeof(Ppu)))) return false;
  return true;
}

/* SNESRECOMP_MOTION_SERIAL=1: draw every motion render on the calling thread,
 * one whole phase after another, with WS shadow records through the shared
 * shadow as before sessions existed (the reference for MOTION_COMPARE). */
static int g_force_serial = -1;
static bool MotionForceSerial(void) {
  if (g_force_serial < 0) {
    const char *v = getenv("SNESRECOMP_MOTION_SERIAL");
    g_force_serial = v && v[0] && v[0] != '0';
  }
  return g_force_serial != 0;
}

void SnesMotionSetSerial(bool serial) { g_force_serial = serial; }

/* SNESRECOMP_MOTION_COMPARE=1: draw every motion render a second time the
 * serial way (MOTION_SERIAL) and compare the two byte for byte; the profile
 * counts them and the first differences are printed. Diagnostics only. */
static bool MotionCompare(void) {
  static int compare = -1;
  if (compare < 0) {
    const char *v = getenv("SNESRECOMP_MOTION_COMPARE");
    compare = v && v[0] && v[0] != '0';
  }
  return compare != 0;
}

static bool RenderImpl(const SnesMotionRecord *record, unsigned k,
    const SnesMotionTransform *transform, void *context,
    uint8_t *out, size_t pitch, SnesMotionRenderStats *stats, bool force_serial, bool account) {
  if (stats) memset(stats, 0, sizeof(*stats));
  if (!record || record->refused || !record->priv || k < 1 || k > kSnesMotionMaxScale ||
      !out || record->width <= 0 || pitch < (size_t)record->width * k * 4)
    return false;
  /* The WS shadow holds the latest field's world placement and provider. */
  const bool ws = record->ws_shadow;
  if (ws && record != SnesMotionLatest()) return false;
  const double t0 = MotionNowMs();
  const unsigned phases = k * k, oam_images = OamSegments(record);
  RenderJob job;
  memset(&job, 0, sizeof(job));
  job.record = record;
  job.k = k;
  unsigned distinct = 0;
  for (unsigned i = 0; i < phases; ++i) {
    MotionPlan *plan = PlanSlot(i, oam_images);
    if (!plan) return false;
    const SnesMotionPhase phase = {k, i % k, i / k, (double)(i % k) / k, (double)(i / k) / k};
    BuildPlan(plan, record, &phase, transform, context);
    job.source[i] = i;
    for (unsigned j = 0; j < distinct; ++j)
      if (SamePlan(plan, g_motion.plans[job.distinct[j]])) { job.source[i] = job.distinct[j]; break; }
    if (job.source[i] == i) job.distinct[distinct++] = i;
  }
  const size_t phase_bytes = (size_t)record->width * record->height * 4;
  if (k == 1) {
    job.direct = out;
    job.direct_pitch = pitch;
  } else {
    for (unsigned j = 0; j < distinct; ++j) {
      const unsigned i = job.distinct[j];
      if (g_motion.phase_bytes[i] < phase_bytes) {
        free(g_motion.phase_pixels[i]);
        g_motion.phase_pixels[i] = malloc(phase_bytes);
        g_motion.phase_bytes[i] = g_motion.phase_pixels[i] ? phase_bytes : 0;
        if (!g_motion.phase_pixels[i]) return false;
      }
    }
  }
  if (!force_serial && !g_motion.pool_tried) {
    g_motion.pool_tried = true;
    g_motion.pool = SnesRenderWorkersCreate(0);
  }
  SnesRenderWorkers *pool = force_serial ? NULL : g_motion.pool;
  unsigned participants = pool ? SnesRenderWorkersCount(pool) : 1;
  if (!EnsureWorkers(participants)) return false;
  /* About two tasks per participant: whole phases when there are enough of
   * them, otherwise each phase in bands of lines (k = 1 is one phase). */
  job.bands = 1;
  if (participants > 1) {
    job.bands = (2 * participants + distinct - 1) / distinct;
    if (job.bands > 8) job.bands = 8;
  }
  /* A WS shadow record draws on the workers only inside a session; without
   * one (refused, or no workers) it draws on this thread through the shared
   * shadow, one phase after another. */
  bool ws_serial = false;
  if (ws) {
    job.session = participants > 1 && WsShadowSessionBegin(participants);
    if (!job.session) {
      ws_serial = true;
      pool = NULL;
      participants = 1;
      job.bands = 1;
    }
  }
  const double t1 = MotionNowMs();
  bool ok;
  if (ws_serial) {
    const bool was = PpuDetachedWsShadow();
    PpuSetDetachedWsShadow(true);
    RenderRange(&job, 0, distinct, 0);
    PpuSetDetachedWsShadow(was);
    ok = true;
  } else {
    ok = SnesRenderWorkersRun(pool, (size_t)distinct * job.bands, 1, RenderRange, &job);
  }
  if (job.session) WsShadowSessionEnd();
  const double t2 = MotionNowMs();
  if (ok && k > 1) {
    job.out = out;
    job.pitch = pitch;
    const size_t rows = (size_t)record->height * k;
    ok = SnesRenderWorkersRun(pool, rows, 32, GatherRange, &job);
  }
  const double t3 = MotionNowMs();
  unsigned used = 0;
  for (unsigned i = 0; i < SNES_RENDER_WORKERS_MAX; ++i) used += job.used_slot[i];
  if (stats) {
    stats->phases = phases;
    stats->renders = distinct;
    stats->participants = used;
    stats->bands = job.bands;
    stats->plan_ms = t1 - t0;
    stats->render_ms = t2 - t1;
    stats->gather_ms = t3 - t2;
  }
  if (account) {
    const double ms = t3 - t0;
    g_motion.profile.render_ms += ms;
    if (ms > g_motion.profile.render_max_ms) g_motion.profile.render_max_ms = ms;
    ++g_motion.profile.render_count;
    g_motion.profile.render_phases += phases;
    g_motion.profile.render_draws += distinct;
    if (job.session) ++g_motion.profile.render_ws_parallel;
    if (ws_serial) ++g_motion.profile.render_ws_serial;
  }
  return ok;
}

bool SnesMotionRender(const SnesMotionRecord *record, unsigned k,
    const SnesMotionTransform *transform, void *context,
    uint8_t *out, size_t pitch, SnesMotionRenderStats *stats) {
  const bool force_serial = MotionForceSerial();
  const bool ok = RenderImpl(record, k, transform, context, out, pitch, stats, force_serial, true);
  if (!ok || force_serial || !MotionCompare()) return ok;
  static uint8_t *reference;
  static size_t reference_bytes;
  const size_t row = (size_t)record->width * k * 4, rows = (size_t)record->height * k;
  if (row * rows > reference_bytes) {
    free(reference);
    reference = malloc(row * rows);
    reference_bytes = reference ? row * rows : 0;
    if (!reference) return ok;
  }
  if (!RenderImpl(record, k, transform, context, reference, row, NULL, true, false)) return ok;
  ++g_motion.profile.compare_count;
  for (size_t y = 0; y < rows; ++y) {
    if (!memcmp(out + y * pitch, reference + y * row, row)) continue;
    if (++g_motion.profile.compare_different <= 8) {
      const uint32_t *a = (const uint32_t *)(out + y * pitch), *b = (const uint32_t *)(reference + y * row);
      size_t x = 0;
      while (a[x] == b[x]) ++x;
      fprintf(stderr, "[motion_compare] frame %u k %u differs: first at row %zu column %zu "
              "(parallel %08x, serial %08x), ws_shadow %d\n",
              record->frame, k, y, x, a[x], b[x], record->ws_shadow);
    }
    break;
  }
  return ok;
}

void SnesMotionGetProfile(SnesMotionProfile *out) {
  if (out) *out = g_motion.profile;
}

void SnesMotionShutdown(void) {
  FreeRing();
  SnesRenderWorkersDestroy(g_motion.pool);
  g_motion.pool = NULL;
  g_motion.pool_tried = false;
  for (unsigned i = 0; i < SNES_RENDER_WORKERS_MAX; ++i) { free(g_motion.work[i]); g_motion.work[i] = NULL; }
  for (unsigned i = 0; i < kSnesMotionMaxScale * kSnesMotionMaxScale; ++i) {
    if (g_motion.plans[i]) { free(g_motion.plans[i]->oam); free(g_motion.plans[i]->high_oam); }
    free(g_motion.plans[i]); g_motion.plans[i] = NULL;
    g_motion.plan_oam_capacity[i] = 0;
    free(g_motion.phase_pixels[i]); g_motion.phase_pixels[i] = NULL;
    g_motion.phase_bytes[i] = 0;
  }
}
