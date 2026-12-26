/* Smooth motion record (E1), transformed render (E2) and fine levels (E5),
 * synthetic.
 * A live field is drawn line by line with a raster scroll split, a palette
 * change and OAM; the recorder captures it; the record is drawn again:
 *  - identity, k = 1: byte-identical to the live field;
 *  - integer transforms (BG1 scroll, a moved sprite): identical to a live
 *    field drawn with those registers;
 *  - k = 2 and 4 with a fractional BG1 move: each output column phase equals
 *    the live field at the floor()ed scroll for that phase; equal phases are
 *    drawn once;
 *  - history: latest / previous / drop, and that the live PPU is untouched;
 *  - a widescreen field whose BG1 sides come from a WS shadow provider, drawn
 *    on the render workers (a WS shadow session) and on the calling thread,
 *    at k = 1, 2 and 4: the same pixels, tile history and margin statistics;
 *  - E5, in mode 1 (span renderer), mode 4 (compatibility renderer) and
 *    mode 7 EXTBG (native mode 7 line), with fixed-colour add, subtract and
 *    half math: whole brightness and COLDATA levels through the levels hook
 *    equal live fields drawn with those registers; a half step is, per
 *    channel, the rounded mean of the two neighbouring integer fields.
 * No ROM or platform frontend. */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes/ppu.h"
#include "snes/snes.h"
#include "snes/ws_shadow.h"
#include "snes_motion.h"

Snes *g_snes;
int snes_frame_counter;
unsigned char g_snesrecomp_last_hdmaen;


static int failures;
static void check(bool condition, const char *message) {
  if (!condition) { fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}

enum { kW = 256, kH = 224, kPitch = kW * 4 };

static void set_pixel_4bpp(Ppu *ppu, unsigned tile_base, unsigned x, unsigned y, unsigned color) {
  const unsigned bit = 7 - x;
  uint16_t *lo = &ppu->vram[tile_base + y], *hi = &ppu->vram[tile_base + 8 + y];
  *lo = (uint16_t)((*lo & ~(0x0101u << bit)) | ((color & 1) << bit) | ((color >> 1 & 1) << (bit + 8)));
  *hi = (uint16_t)((*hi & ~(0x0101u << bit)) | ((color >> 2 & 1) << bit) | ((color >> 3 & 1) << (bit + 8)));
}

/* E5 scene variants: brightness, COLDATA, colour math, mode. */
static uint8_t g_scene_inidisp = 0x0f, g_scene_mode = 1, g_scene_cgadsub;
static uint16_t g_scene_fixed;

static void setup_scene(Ppu *ppu) {
  ppu_reset(ppu);
  ppu->inidisp = g_scene_inidisp;
  ppu->bgmode = g_scene_mode;
  ppu->fixedColor = g_scene_fixed;
  ppu->cgadsub = g_scene_cgadsub;
  ppu->m7matrix[0] = ppu->m7matrix[3] = 0x100;
  if (g_scene_mode == 7) ppu->setini = 0x40;   /* EXTBG: the native mode 7 line */
  ppu->screenEnabled[0] = 0x11;   /* BG1 + OBJ */
  ppu->bgXsc[0] = 0x04;           /* BG1 map at word 0x400 */
  ppu->bgTileAdr = 0x0001;        /* BG1 tiles at word 0x1000 */
  ppu->obsel = 0x02;              /* OBJ tiles at word 0x4000, 8x8 / 16x16 */
  for (unsigned i = 0; i < 256; ++i)
    ppu->cgram[i] = (uint16_t)((i * 7 & 31) | ((i * 13 & 31) << 5) | ((i * 3 & 31) << 10));
  /* With colour math, a backdrop that subtracting from does not floor. */
  ppu->cgram[0] = g_scene_cgadsub ? (uint16_t)(20 | 25 << 5 | 30 << 10) : 0;
  for (unsigned t = 0; t < 16; ++t)
    for (unsigned y = 0; y < 8; ++y)
      for (unsigned x = 0; x < 8; ++x) {
        set_pixel_4bpp(ppu, 0x1000 + t * 16, x, y, (t + x * 3 + y) % 15 + 1);
        set_pixel_4bpp(ppu, 0x4000 + t * 16, x, y, (x + y) & 1 ? 0 : (t + x) % 15 + 1);
      }
  for (unsigned i = 0; i < 32 * 32; ++i) ppu->vram[0x400 + i] = (uint16_t)((i * 5 + i / 32) % 16);
  for (unsigned slot = 0; slot < 128; ++slot) ppu->oam[slot * 2] = 0xf000;
  memset(ppu->highOam, 0, sizeof(ppu->highOam));
  /* Two sprites: slot 0 at (40, 30), slot 1 at (200, 120). */
  ppu->oam[0] = (uint16_t)(30 << 8 | 40); ppu->oam[1] = 0x0003;
  ppu->oam[2] = (uint16_t)(120 << 8 | 200); ppu->oam[3] = 0x0205;
}

typedef struct Field { int bg1_dx, bg1_dy, sprite_dx; } Field;


/* Draw a live field: a scroll split every 16 lines and a palette entry
 * that changes at line 100, as HDMA would. */
static void draw_field(Ppu *ppu, uint8_t *pixels, const Field *f) {
  setup_scene(ppu);
  ppu->oam[0] = (uint16_t)(30 << 8 | ((40 + f->sprite_dx) & 0xff));
  memset(pixels, 0xcd, (size_t)kPitch * kH);
  PpuBeginDrawing(ppu, pixels, kPitch, 0);
  ppu_runLine(ppu, 0);
  for (int line = 1; line <= kH; ++line) {
    ppu->hScroll[0] = (uint16_t)(5 + line / 16 + f->bg1_dx);
    ppu->vScroll[0] = (uint16_t)(3 + f->bg1_dy);
    if (line == 100) ppu->cgram[7] = 0x7c1f;
    ppu_runLine(ppu, line);
  }
  ++snes_frame_counter;
}

static int g_dx_numerator;   /* move BG1 by g_dx_numerator / g_dx_denominator px */
static int g_dx_denominator = 1;
static int g_sprite_dx;

static void move_line(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned y, SnesRenderRegisters *regs) {
  (void)context; (void)record; (void)y;
  /* The layer's content moves left by d: it is sampled at x + fx + d. */
  const double d = (double)g_dx_numerator / g_dx_denominator;
  regs->hScroll[0] = (uint16_t)(regs->hScroll[0] + (int)floor(phase->fx + d + 1e-9));
}

static void move_oam(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned first_y, uint16_t oam[256], uint8_t high_oam[32]) {
  (void)context; (void)record; (void)phase; (void)first_y; (void)high_oam;
  oam[0] = (uint16_t)((oam[0] & 0xff00) | ((oam[0] + g_sprite_dx) & 0xff));
}

static bool same_rows(const uint8_t *a, size_t pitch_a, const uint8_t *b, size_t pitch_b, int w, int h);

/* E5 levels hook: brightness and COLDATA in 1/256 steps; -1 keeps. */
static int g_lv_brightness = -1, g_lv_fixed[3] = {-1, -1, -1};
static void set_levels(void *context, const SnesMotionRecord *record,
    const SnesMotionPhase *phase, unsigned y, const SnesRenderRegisters *regs,
    SnesMotionLevels *levels) {
  (void)context; (void)record; (void)phase; (void)y; (void)regs;
  if (g_lv_brightness >= 0) levels->brightness = (uint16_t)g_lv_brightness;
  for (int c = 0; c < 3; ++c)
    if (g_lv_fixed[c] >= 0) levels->fixed[c] = (uint16_t)g_lv_fixed[c];
}
static uint16_t rgb555(unsigned r, unsigned g, unsigned b) { return (uint16_t)(r | g << 5 | b << 10); }

/* Per byte (alpha excluded): mid is the rounded mean of lo and hi. Counts
 * the channels where lo and hi differ. */
static bool rounded_mean(const uint8_t *mid, const uint8_t *lo, const uint8_t *hi, size_t bytes,
    unsigned long *varied) {
  for (size_t i = 0; i < bytes; ++i) {
    if ((i & 3) == 3) continue;
    if (lo[i] != hi[i]) ++*varied;
    if (mid[i] != (uint8_t)((lo[i] + hi[i] + 1) >> 1)) return false;
  }
  return true;
}

static void draw_field(Ppu *ppu, uint8_t *pixels, const struct Field *f);

/* WS shadow session. A provider with every kind of answer: exact tiles (some
 * with another palette), margin overrides, and misses (then history or the
 * blank tile). Called under the session lock, so the count is safe. */
enum { kWsExtra = 64, kWsW = kW + 2 * kWsExtra, kWsPitch = kWsW * 4 };
enum { kWsTx0 = 80, kWsTx1 = 220, kWsTy0 = 40, kWsTy1 = 110 };
static unsigned g_ws_provider_calls;
static WsShadowSource ws_provider(void *context, uint32_t tx, uint32_t ty, uint16_t *entry) {
  (void)context;
  ++g_ws_provider_calls;
  switch ((tx * 7 + ty * 3) % 6) {
  case 0: *entry = (uint16_t)((tx + ty) % 16); return kWsShadowExact;
  case 1: *entry = (uint16_t)((tx * 3 % 16) | 0x0400); return kWsShadowExact;
  case 2: *entry = 9; return kWsShadowMarginOverride;
  case 3: return kWsShadowMiss;
  case 4: *entry = (uint16_t)(ty % 16 | 0x4000); return kWsShadowExact;  /* h-flip */
  default: return kWsShadowMiss;
  }
}

/* A widescreen field with the scroll split of draw_field, BG1's sides from
 * the provider. Resets the shadow first, so every call starts alike. */
static const SnesMotionRecord *record_ws_field(Ppu *ppu, uint8_t *pixels, uint32_t frame) {
  WsShadowReset();
  setup_scene(ppu);
  PpuSetExtraSpace(ppu, kWsExtra);
  ppu->hScroll[0] = 5;
  ppu->vScroll[0] = 3;
  WsShadowSetWorld(0, 1000, 500);
  WsShadowSetScroll(0, 5, 3);
  WsShadowSetWorldProvider(0, ws_provider, NULL, false);
  WsShadowSetBlankTile(0, 2);
  WsShadowFrame(ppu);
  SnesMotionBeginField(frame);
  memset(pixels, 0xcd, (size_t)kWsPitch * kH);
  PpuBeginDrawing(ppu, pixels, kWsPitch, 0);
  ppu_runLine(ppu, 0);
  for (int line = 1; line <= kH; ++line) {
    ppu->hScroll[0] = (uint16_t)(5 + line / 16);
    ppu->vScroll[0] = 3;
    ppu_runLine(ppu, line);
  }
  return SnesMotionEndField();
}

typedef struct WsOutcome {
  WsShadowMarginStat stats;   /* added by the render */
  uint8_t cell[kWsTy1 - kWsTy0][kWsTx1 - kWsTx0];
  uint16_t entry[kWsTy1 - kWsTy0][kWsTx1 - kWsTx0];
} WsOutcome;

static bool ws_render(Ppu *live, uint8_t *field, unsigned k, bool serial, uint8_t *out,
    WsOutcome *o, SnesMotionRenderStats *stats) {
  const SnesMotionRecord *record = record_ws_field(live, field, 200 + k);
  if (!record || record->refused || !record->ws_shadow || record->width != kWsW) return false;
  WsShadowMarginStat a, b;
  WsShadowGetMarginStats(0, &a);
  const SnesMotionTransform t = {move_line, NULL, NULL};
  g_dx_numerator = 25; g_dx_denominator = 3;  /* 8 1/3 px: new side columns */
  SnesMotionSetSerial(serial);
  memset(out, 0x55, (size_t)kWsPitch * k * kH * k);
  const bool ok = SnesMotionRender(record, k, &t, NULL, out, (size_t)kWsPitch * k, stats);
  SnesMotionSetSerial(false);
  WsShadowGetMarginStats(0, &b);
  memset(o, 0, sizeof(*o));
  o->stats.westHit = b.westHit - a.westHit; o->stats.westMiss = b.westMiss - a.westMiss;
  o->stats.eastHit = b.eastHit - a.eastHit; o->stats.eastMiss = b.eastMiss - a.eastMiss;
  o->stats.westBlank = b.westBlank - a.westBlank; o->stats.eastBlank = b.eastBlank - a.eastBlank;
  o->stats.westFold = b.westFold - a.westFold; o->stats.eastFold = b.eastFold - a.eastFold;
  o->stats.westRawFallback = b.westRawFallback - a.westRawFallback;
  o->stats.eastRawFallback = b.eastRawFallback - a.eastRawFallback;
  for (unsigned ty = kWsTy0; ty < kWsTy1; ++ty)
    for (unsigned tx = kWsTx0; tx < kWsTx1; ++tx)
      o->cell[ty - kWsTy0][tx - kWsTx0] =
          (uint8_t)WsShadowDebugCell(0, tx, ty, &o->entry[ty - kWsTy0][tx - kWsTx0]);
  return ok;
}

static void check_ws_session(Ppu *live) {
  uint8_t *field = malloc((size_t)kWsPitch * kH);
  uint8_t *a = malloc((size_t)kWsPitch * kH * 16), *b = malloc((size_t)kWsPitch * kH * 16);
  WsOutcome *oa = malloc(sizeof(WsOutcome)), *ob = malloc(sizeof(WsOutcome));
  if (!field || !a || !b || !oa || !ob) { check(false, "ws session: memory"); return; }
  char message[160];
  /* The record of an ordinary field draws through the session too: the
   * identity against the live widescreen field. */
  const SnesMotionRecord *record = record_ws_field(live, field, 199);
  check(record && !record->refused && record->ws_shadow, "ws session: a WS shadow field is recorded");
  SnesMotionRenderStats stats;
  check(record && SnesMotionRender(record, 1, NULL, NULL, a, kWsPitch, &stats) &&
        same_rows(a, kWsPitch, field, kWsPitch, kWsW, kH),
        "ws session: identity k=1 is byte-identical to the live widescreen field");
  unsigned parallel = 0;
  for (unsigned k = 1; k <= 4; k *= 2) {
    g_ws_provider_calls = 0;
    const bool ok_a = ws_render(live, field, k, false, a, oa, &stats);
    if (stats.participants > 1) ++parallel;
    const unsigned calls = g_ws_provider_calls;
    const bool ok_b = ws_render(live, field, k, true, b, ob, &stats);
    snprintf(message, sizeof(message), "ws session k=%u: both renders succeed", k);
    check(ok_a && ok_b, message);
    snprintf(message, sizeof(message), "ws session k=%u: workers and calling thread draw the same pixels", k);
    check(!memcmp(a, b, (size_t)kWsPitch * k * kH * k), message);
    snprintf(message, sizeof(message), "ws session k=%u: the same tile history", k);
    check(!memcmp(oa->cell, ob->cell, sizeof(oa->cell)) && !memcmp(oa->entry, ob->entry, sizeof(oa->entry)), message);
    snprintf(message, sizeof(message), "ws session k=%u: the same margin statistics", k);
    check(!memcmp(&oa->stats, &ob->stats, sizeof(oa->stats)) &&
          oa->stats.westHit + oa->stats.eastHit > 0 && oa->stats.westBlank + oa->stats.eastBlank > 0, message);
    snprintf(message, sizeof(message), "ws session k=%u: the provider is asked", k);
    check(calls > 0, message);
  }
  if (!parallel) printf("ppu_motion_test: no render workers here; the ws session was not exercised\n");
  WsShadowReset();
  PpuSetExtraSpace(live, 0);
  free(field); free(a); free(b); free(oa); free(ob);
}

/* E5 for one scene variant: the record is drawn at full brightness and
 * fixed colour (10, 20, 5); live fields are drawn at the values asked for. */
static void check_levels(Ppu *live, uint8_t *field, uint8_t *lo, uint8_t *hi, uint8_t *out,
    uint8_t mode, uint8_t cgadsub, const char *name) {
  char message[160];
  static const struct Field plain = {0, 0, 0};
  const SnesMotionTransform t = {NULL, NULL, set_levels};
  SnesMotionRenderStats stats;
  g_scene_mode = mode; g_scene_cgadsub = cgadsub;
  g_scene_inidisp = 0x0f; g_scene_fixed = rgb555(10, 20, 5);
  SnesMotionBeginField(100);
  draw_field(live, field, &plain);
  const SnesMotionRecord *record = SnesMotionEndField();
  snprintf(message, sizeof(message), "%s: recorded", name);
  check(record && !record->refused, message);
  if (!record || record->refused) return;
  const Ppu before = *live;
  const size_t bytes = (size_t)kPitch * kH;

  /* Whole brightness levels equal live fields at that INIDISP. */
  bool whole = true;
  for (int level = 0; level <= 15; ++level) {
    g_lv_brightness = level * 256;
    g_scene_inidisp = (uint8_t)level;
    draw_field(live, lo, &plain);
    whole &= SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats) &&
        same_rows(out, kPitch, lo, kPitch, kW, kH);
  }
  snprintf(message, sizeof(message), "%s: brightness l*256 equals the integer field, l = 0..15", name);
  check(whole, message);
  /* Half steps: the rounded mean of the neighbours, channel by channel. */
  bool half = true;
  unsigned long varied = 0;
  for (int level = 0; level < 15; ++level) {
    g_scene_inidisp = (uint8_t)level; draw_field(live, lo, &plain);
    g_scene_inidisp = (uint8_t)(level + 1); draw_field(live, hi, &plain);
    g_lv_brightness = level * 256 + 128;
    half &= SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats) &&
        rounded_mean(out, lo, hi, bytes, &varied);
  }
  snprintf(message, sizeof(message), "%s: brightness l + 1/2 lies between l and l + 1 (%lu channels differ)",
           name, varied);
  check(half && varied > 0, message);
  printf("  %s\n", message);
  g_lv_brightness = -1;
  g_scene_inidisp = 0x0f;

  /* Whole COLDATA through the hook equals a live field with that COLDATA. */
  g_lv_fixed[0] = 11 * 256; g_lv_fixed[1] = 0; g_lv_fixed[2] = 31 * 256;
  g_scene_fixed = rgb555(11, 0, 31);
  draw_field(live, lo, &plain);
  check(SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats) &&
        same_rows(out, kPitch, lo, kPitch, kW, kH), "whole COLDATA through the hook equals the integer field");
  /* COLDATA (10.5, 20.5, 5.5) between (10, 20, 5) and (11, 21, 6). */
  g_scene_fixed = rgb555(10, 20, 5); draw_field(live, lo, &plain);
  g_scene_fixed = rgb555(11, 21, 6); draw_field(live, hi, &plain);
  g_lv_fixed[0] = 10 * 256 + 128; g_lv_fixed[1] = 20 * 256 + 128; g_lv_fixed[2] = 5 * 256 + 128;
  varied = 0;
  half = SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats) && rounded_mean(out, lo, hi, bytes, &varied);
  snprintf(message, sizeof(message), "%s: COLDATA + 1/2 lies between the integer fields (%lu channels differ)",
           name, varied);
  check(half && varied > 0, message);
  printf("  %s\n", message);
  /* Red alone at 10.25: green and blue are the integer field's. */
  g_lv_fixed[0] = 10 * 256 + 64; g_lv_fixed[1] = 20 * 256; g_lv_fixed[2] = 5 * 256;
  g_scene_fixed = rgb555(11, 20, 5); draw_field(live, hi, &plain);
  bool quarter = SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats);
  for (size_t i = 0; i < bytes && quarter; i += 4) {
    quarter = out[i] == lo[i] && out[i + 1] == lo[i + 1] &&
        out[i + 2] == (uint8_t)((lo[i + 2] * 192u + hi[i + 2] * 64u + 128u) >> 8);
  }
  snprintf(message, sizeof(message), "%s: COLDATA red + 1/4 blends red only, by 1/4", name);
  check(quarter, message);
  /* Both at once: the brightness table blend inside the fixed colour blend. */
  g_lv_brightness = 7 * 256 + 128;
  g_lv_fixed[0] = 10 * 256; g_lv_fixed[1] = 20 * 256; g_lv_fixed[2] = 5 * 256;
  bool both = SnesMotionRender(record, 1, &t, NULL, lo, kPitch, &stats);
  g_lv_fixed[0] = 11 * 256; g_lv_fixed[1] = 21 * 256; g_lv_fixed[2] = 6 * 256;
  both = both && SnesMotionRender(record, 1, &t, NULL, hi, kPitch, &stats);
  g_lv_fixed[0] = 10 * 256 + 128; g_lv_fixed[1] = 20 * 256 + 128; g_lv_fixed[2] = 5 * 256 + 128;
  varied = 0;
  both = both && SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats) &&
      rounded_mean(out, lo, hi, bytes, &varied);
  snprintf(message, sizeof(message), "%s: brightness 7.5 with COLDATA + 1/2", name);
  check(both, message);
  g_lv_brightness = -1;
  g_lv_fixed[0] = g_lv_fixed[1] = g_lv_fixed[2] = -1;
  /* draw_field changed the live PPU on purpose; the renders must not. */
  Ppu after_draw = *live;
  check(SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats), "levels render");
  snprintf(message, sizeof(message), "%s: a levels render leaves the live PPU untouched", name);
  check(!memcmp(&after_draw, live, sizeof(after_draw)) && !live->fineBrightness &&
        !live->fineFixed[0] && !live->fineFixed[1] && !live->fineFixed[2], message);
  (void)before;
  g_scene_mode = 1; g_scene_cgadsub = 0; g_scene_fixed = 0; g_scene_inidisp = 0x0f;
}

static bool same_rows(const uint8_t *a, size_t pitch_a, const uint8_t *b, size_t pitch_b, int w, int h) {
  for (int y = 0; y < h; ++y)
    if (memcmp(a + (size_t)y * pitch_a, b + (size_t)y * pitch_b, (size_t)w * 4)) return false;
  return true;
}

int main(void) {
  static Snes snes;
  Ppu *live = ppu_init();
  if (!live) return 2;
  snes.ppu = live;
  g_snes = &snes;
  uint8_t *field = malloc((size_t)kPitch * kH), *reference = malloc((size_t)kPitch * kH);
  uint8_t *out = malloc((size_t)kPitch * kH * 16);
  if (!field || !reference || !out) return 2;

  /* E1: record a field. */
  SnesMotionSetEnabled(true, 16);
  check(SnesMotionLatest() == NULL, "no record before the first field");
  const Field plain = {0, 0, 0};
  SnesMotionBeginField(10);
  draw_field(live, field, &plain);
  SnesMotionRecord *record = SnesMotionEndField();
  check(record && record->refused == 0, "a complete field is recorded");
  if (!record) return 1;
  check(record->width == 256 && record->height == 224, "record geometry");
  check(record->frame == 10 && record->serial == 1, "record frame and serial");
  check(record->game && record->game_bytes == 16, "title block allocated");
  check(record->cgram[0] == record->cgram[98] && record->cgram[98] != record->cgram[99],
        "palette images shared until the line that changes it");
  check(record->vram[0] == record->vram[223], "unchanged VRAM is one image");
  check(record->regs[0].hScroll[0] == 5 && record->regs[223].hScroll[0] == 5 + 224 / 16,
        "per-line registers");
  check(SnesMotionPrevious() == NULL, "one record has no predecessor");

  /* E2 identity gate. */
  SnesMotionRenderStats stats;
  Ppu before = *live;
  memset(out, 0x55, (size_t)kPitch * kH);
  check(SnesMotionRender(record, 1, NULL, NULL, out, kPitch, &stats), "identity render");
  check(same_rows(out, kPitch, field, kPitch, kW, kH), "identity k=1 is byte-identical to the live field");
  check(stats.renders == 1, "identity draws once");
  check(!memcmp(&before, live, sizeof(before)), "rendering leaves the live PPU untouched");

  /* Integer transforms against live fields with the same registers. */
  SnesMotionTransform t = {move_line, move_oam, NULL};
  g_dx_numerator = 3; g_dx_denominator = 1; g_sprite_dx = 5;
  check(SnesMotionRender(record, 1, &t, NULL, out, kPitch, &stats), "moved render");
  const Field moved = {3, 0, 5};
  draw_field(live, reference, &moved);
  check(same_rows(out, kPitch, reference, kPitch, kW, kH), "BG1 +3 and sprite +5 match a live field");

  /* k = 2, BG1 moved by 1/2: column phase 0 samples floor(0 + .5) = 0,
   * phase 1 floor(.5 + .5) = 1. Rows: both vertical phases are equal. */
  for (unsigned k = 2; k <= 4; k += 2) {
    g_dx_numerator = 1; g_dx_denominator = 2; g_sprite_dx = 0;
    const size_t pitch = (size_t)kPitch * k;
    check(SnesMotionRender(record, k, &t, NULL, out, pitch, &stats), "k render");
    check(stats.phases == k * k && stats.renders == 2, "k render draws the two distinct phases once");
    bool ok = true;
    for (unsigned sx = 0; sx < k && ok; ++sx) {
      const Field f = {(int)floor((double)sx / k + 0.5 + 1e-9), 0, 0};
      draw_field(live, reference, &f);
      for (unsigned row = 0; row < (unsigned)kH * k && ok; ++row) {
        const uint32_t *o = (const uint32_t *)(out + row * pitch);
        const uint32_t *r = (const uint32_t *)(reference + (row / k) * kPitch);
        for (unsigned x = 0; x < kW; ++x)
          if (o[x * k + sx] != r[x]) { ok = false; break; }
      }
    }
    check(ok, k == 2 ? "k=2 phases equal live fields at their integer scrolls"
                     : "k=4 phases equal live fields at their integer scrolls");
  }

  /* History. */
  for (uint32_t frame = 11; frame <= 12; ++frame) {
    SnesMotionBeginField(frame);
    draw_field(live, field, &plain);
    SnesMotionEndField();
  }
  const SnesMotionRecord *latest = SnesMotionLatest(), *previous = SnesMotionPrevious();
  check(latest && latest->frame == 12 && latest->serial == 3, "latest is the newest field");
  check(previous && previous->frame == 11 && previous->serial == 2, "previous is the field before it");
  check(SnesMotionFind(1) && SnesMotionFind(1)->frame == 10, "three records are held");
  SnesMotionBeginField(13);
  draw_field(live, field, &plain);
  SnesMotionEndField();
  check(SnesMotionFind(1) == NULL && SnesMotionFind(2) != NULL, "a fourth field replaces the oldest");
  SnesMotionDropHistory();
  check(SnesMotionLatest() == NULL && SnesMotionPrevious() == NULL, "dropping history is a cut");
  SnesMotionBeginField(14);
  draw_field(live, field, &plain);
  SnesMotionEndField();
  check(SnesMotionLatest() && SnesMotionPrevious() == NULL, "the first field after a cut has no predecessor");

  /* An incomplete field is refused, and so is drawing it. */
  SnesMotionBeginField(15);
  setup_scene(live);
  PpuBeginDrawing(live, field, kPitch, 0);
  for (int line = 1; line <= 100; ++line) ppu_runLine(live, line);
  record = SnesMotionEndField();
  check(record && (record->refused & kSnesMotionRefuse_Incomplete), "a partial field is refused");
  check(!SnesMotionRender(record, 1, NULL, NULL, out, kPitch, &stats), "a refused record does not render");
  /* Pixels off (run-ahead's hidden frames): nothing is observed. */
  SnesMotionBeginField(16);
  bool was = PpuSetPixelsRequested(false);
  draw_field(live, field, &plain);
  PpuSetPixelsRequested(was);
  record = SnesMotionEndField();
  check(record && (record->refused & kSnesMotionRefuse_Incomplete), "a field drawn without pixels is not recorded");
  /* E5: fine brightness and COLDATA. */
  {
    uint8_t *lo = malloc((size_t)kPitch * kH), *hi = malloc((size_t)kPitch * kH);
    if (!lo || !hi) return 2;
    static const struct { uint8_t mode, cgadsub; const char *name; } kVariants[] = {
      {1, 0x21, "mode 1, add"}, {1, 0x61, "mode 1, add half"},
      {1, 0xa1, "mode 1, subtract"}, {1, 0xe1, "mode 1, subtract half"},
      {4, 0x21, "mode 4, add"}, {4, 0xa1, "mode 4, subtract"},
      {7, 0x21, "mode 7 EXTBG, add"}, {7, 0xe3, "mode 7 EXTBG, subtract half"},
    };
    for (size_t i = 0; i < sizeof(kVariants) / sizeof(kVariants[0]); ++i)
      check_levels(live, field, lo, hi, out, kVariants[i].mode, kVariants[i].cgadsub, kVariants[i].name);
    /* A uniform level does not split phases: k = 2 with brightness 7.5 is
     * one draw. */
    SnesMotionBeginField(101);
    draw_field(live, field, &plain);
    record = SnesMotionEndField();
    g_lv_brightness = 7 * 256 + 128;
    const SnesMotionTransform lt = {NULL, NULL, set_levels};
    check(record && SnesMotionRender(record, 2, &lt, NULL, out, (size_t)kPitch * 2, &stats) &&
          stats.renders == 1, "uniform levels draw one phase at k = 2");
    g_lv_brightness = -1;
    free(lo); free(hi);
  }

  check_ws_session(live);

  /* Disarmed: no observer, no record. */
  SnesMotionSetEnabled(false, 0);
  SnesMotionBeginField(17);
  draw_field(live, field, &plain);
  check(SnesMotionEndField() == NULL && SnesMotionLatest() == NULL, "disarmed records nothing");

  SnesMotionShutdown();
  free(field); free(reference); free(out);
  ppu_free(live);
  if (failures) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
  printf("ppu_motion_test: ok\n");
  return 0;
}
