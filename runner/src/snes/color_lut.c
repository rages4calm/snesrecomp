// color_lut.c — see color_lut.h.
//
// Screen models aligned with mstan/psxrecomp revision
// d7815862e18ef939e5e6e5c6947f8c29667982d5 (PolyForm Noncommercial
// 1.0.0). Color-science lineage: JRickey/gba-recomp crates/screen,
// © Jrickey, MIT OR Apache-2.0. See third_party/psxrecomp_color_lut/.

#include "color_lut.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// ── CIE colorimetry (build-time only) ──────────────────────────────
typedef struct { double x, y; } Xy;
typedef struct { Xy red, green, blue, white; } Primaries;
typedef struct { double m[3][3]; } Mat3;

// White point D65 = {0.3127, 0.3290}, inlined in each Primaries below.
static const Primaries kSrgb = {{0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}, {0.3127, 0.3290}};
// SMPTE-C / NTSC consumer-CRT phosphors (the standard model — not a
// per-console SNES measurement).
static const Primaries kSmpteC = {{0.630, 0.340}, {0.310, 0.595}, {0.155, 0.070}, {0.3127, 0.3290}};
// A late near-sRGB Trinitron-class tube, matching PSXRecomp's shared model.
static const Primaries kTrinitron = {{0.625, 0.340}, {0.280, 0.595}, {0.155, 0.070}, {0.3127, 0.3290}};

static void mat_apply(const Mat3* a, const double v[3], double out[3]) {
  for (int i = 0; i < 3; ++i)
    out[i] = a->m[i][0] * v[0] + a->m[i][1] * v[1] + a->m[i][2] * v[2];
}
static Mat3 mat_mul(const Mat3* a, const Mat3* b) {
  Mat3 r; memset(&r, 0, sizeof(r));
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) r.m[i][j] += a->m[i][k] * b->m[k][j];
  return r;
}
static Mat3 mat_inverse(const Mat3* a) {
  Mat3 o;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      int r1 = (j + 1) % 3, r2 = (j + 2) % 3, c1 = (i + 1) % 3, c2 = (i + 2) % 3;
      o.m[i][j] = a->m[r1][c1] * a->m[r2][c2] - a->m[r1][c2] * a->m[r2][c1];
    }
  }
  double det = a->m[0][0] * o.m[0][0] + a->m[0][1] * o.m[1][0] + a->m[0][2] * o.m[2][0];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) o.m[i][j] /= det;
  return o;
}
static void xy_to_xyz(Xy c, double out[3]) {
  out[0] = c.x / c.y; out[1] = 1.0; out[2] = (1.0 - c.x - c.y) / c.y;
}
static Mat3 rgb_to_xyz(const Primaries* p) {
  double r[3], g[3], b[3], w[3];
  xy_to_xyz(p->red, r); xy_to_xyz(p->green, g); xy_to_xyz(p->blue, b);
  xy_to_xyz(p->white, w);
  Mat3 m = {{{r[0], g[0], b[0]}, {r[1], g[1], b[1]}, {r[2], g[2], b[2]}}};
  Mat3 mi = mat_inverse(&m);
  double s[3]; mat_apply(&mi, w, s);
  Mat3 out = m;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) out.m[i][j] *= s[j];
  return out;
}
static Mat3 rgb_to_rgb(const Primaries* src, const Primaries* dst) {
  Mat3 to = rgb_to_xyz(src);
  Mat3 dx = rgb_to_xyz(dst);
  Mat3 from = mat_inverse(&dx);
  return mat_mul(&from, &to);  // src.white == dst.white (both D65)
}
static double srgb_oetf(double v) {
  if (v <= 0.0) return 0.0;
  if (v >= 1.0) return 1.0;
  return v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}
static uint8_t quant(double v) {
  if (v < 0.0) v = 0.0;
  if (v > 1.0) v = 1.0;
  return (uint8_t)(v * 255.0 + 0.5);
}

typedef struct {
  Primaries primaries;
  double gamma;
  double luminance;
  double black_floor;
} PanelModel;

static int panel_model(int kind, PanelModel* out) {
  switch (kind) {
    case SNES_SCREEN_CRT:
      out->primaries = kSmpteC;
      out->gamma = 2.4;
      out->luminance = 0.92;
      out->black_floor = 0.004;
      return 1;
    case SNES_SCREEN_COMPOSITE:
      out->primaries = kSmpteC;
      out->gamma = 2.5;
      out->luminance = 0.90;
      out->black_floor = 0.012;
      return 1;
    case SNES_SCREEN_TRINITRON:
      out->primaries = kTrinitron;
      out->gamma = 2.35;
      out->luminance = 0.95;
      out->black_floor = 0.002;
      return 1;
    default:
      return 0;
  }
}

// ── Colour-vision filters (build-time only) ────────────────────────
// Machado, Oliveira & Fernandes (2009), "A Physiologically-based Model for
// Simulation of Color Vision Deficiency", full-severity (1.0) matrices,
// applied in linear RGB. Published data.
static const Mat3 kProtanSim = {{{0.152286, 1.052583, -0.204868},
                                 {0.114503, 0.786281, 0.099216},
                                 {-0.003882, -0.048116, 1.051998}}};
static const Mat3 kDeutanSim = {{{0.367322, 0.860646, -0.227968},
                                 {0.280085, 0.672501, 0.047413},
                                 {-0.011820, 0.042940, 0.968881}}};
static const Mat3 kTritanSim = {{{1.255528, -0.076749, -0.178779},
                                 {-0.078411, 0.930809, 0.147602},
                                 {0.004733, 0.691367, 0.303900}}};

static double srgb_eotf(double v) {
  if (v <= 0.0) return 0.0;
  if (v >= 1.0) return 1.0;
  return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}
static double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

// Daltonize: simulate, take what the viewer loses (error = original -
// simulated), and add a share of it to channels they still separate. Red-green
// deficiencies lose the red error: it goes into green and blue. Tritan loses
// the blue error: it goes into red and green. `strength` scales the shift.
static void vision_apply(int vision, double strength, double lin[3]) {
  const Mat3* m = NULL;
  const int fix = vision >= SNES_VISION_PROTAN_FIX && vision <= SNES_VISION_TRITAN_FIX;
  switch (vision) {
    case SNES_VISION_PROTAN_FIX: case SNES_VISION_PROTAN_SIM: m = &kProtanSim; break;
    case SNES_VISION_DEUTAN_FIX: case SNES_VISION_DEUTAN_SIM: m = &kDeutanSim; break;
    case SNES_VISION_TRITAN_FIX: case SNES_VISION_TRITAN_SIM: m = &kTritanSim; break;
    default: return;
  }
  double sim[3];
  mat_apply(m, lin, sim);
  if (!fix) {
    for (int i = 0; i < 3; ++i) lin[i] = clamp01(sim[i]);
    return;
  }
  const double e[3] = {lin[0] - sim[0], lin[1] - sim[1], lin[2] - sim[2]};
  const double w = 0.7 * strength;
  double out[3] = {lin[0], lin[1], lin[2]};
  if (vision == SNES_VISION_TRITAN_FIX) {
    out[0] += w * e[2];
    out[1] += w * e[2];
  } else {
    out[1] += w * e[0];
    out[2] += w * e[0];
  }
  for (int i = 0; i < 3; ++i) lin[i] = clamp01(out[i]);
}

// ── State ──────────────────────────────────────────────────────────
static uint32_t* g_lut = NULL;  // 32768 entries, BGR555 -> 0x00RRGGBB
static int g_active = 0;
static int g_screen = SNES_SCREEN_RAW;
static int g_vision = SNES_VISION_NONE;
static int g_strength = SNES_VISION_DEFAULT_STRENGTH;

// A daltonizing filter at zero strength changes nothing: treat it as off, so
// the output stays byte-identical rather than 5-bit quantized.
static int vision_effective(void) {
  if (g_vision <= SNES_VISION_NONE || g_vision >= SNES_VISION_KIND_COUNT) return 0;
  if (g_vision <= SNES_VISION_TRITAN_FIX && g_strength <= 0) return 0;
  return 1;
}

// Linear display light for one BGR555 entry, through the screen model when
// one is selected; for Raw, the 5-bit value expanded to 8 bits and decoded
// as sRGB, which is what the passthrough would have shown.
static void entry_linear(const PanelModel* model, const Mat3* to_disp, int px,
                         double lin_out[3]) {
  const int c5[3] = {px & 31, (px >> 5) & 31, (px >> 10) & 31};
  if (!model) {
    for (int i = 0; i < 3; ++i)
      lin_out[i] = srgb_eotf(((c5[i] << 3) | (c5[i] >> 2)) / 255.0);
    return;
  }
  double lin[3];
  for (int i = 0; i < 3; ++i) {
    double v = pow(c5[i] / 31.0, model->gamma) * model->luminance;
    lin[i] = v > 1.0 ? 1.0 : v;
  }
  double out[3]; mat_apply(to_disp, lin, out);
  for (int i = 0; i < 3; ++i) {
    double v = out[i] < 0.0 ? 0.0 : (out[i] > 1.0 ? 1.0 : out[i]);
    lin_out[i] = model->black_floor + (1.0 - model->black_floor) * v;
  }
}

static int build(void) {
  if (!g_lut) g_lut = (uint32_t*)malloc(32768u * sizeof(uint32_t));
  if (!g_lut) return 0;
  PanelModel model;
  const int has_model = g_screen != SNES_SCREEN_RAW && panel_model(g_screen, &model);
  if (g_screen != SNES_SCREEN_RAW && !has_model) return 0;
  const int vision = vision_effective() ? g_vision : SNES_VISION_NONE;
  const double strength = g_strength / 100.0;
  Mat3 to_disp;
  if (has_model) to_disp = rgb_to_rgb(&model.primaries, &kSrgb);
  for (int px = 0; px < 32768; ++px) {
    double lin[3];
    entry_linear(has_model ? &model : NULL, &to_disp, px, lin);
    vision_apply(vision, strength, lin);
    uint8_t r = quant(srgb_oetf(lin[0]));
    uint8_t g = quant(srgb_oetf(lin[1]));
    uint8_t b = quant(srgb_oetf(lin[2]));
    g_lut[px] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
  }
  return 1;
}

// Rebuild for the current screen + vision selection. Returns 1 when a table
// is active, 0 for passthrough, -1 when a table was wanted and could not be
// built (the map then stays passthrough).
static int rebuild(void) {
  g_active = 0;
  if (g_screen == SNES_SCREEN_RAW && !vision_effective()) return 0;
  if (!build()) return -1;
  g_active = 1;
  return 1;
}

int snes_color_lut_kind_from_name(const char* name, int* kind) {
  if (!name || !kind) return 0;
  if (strcmp(name, "raw") == 0) *kind = SNES_SCREEN_RAW;
  else if (strcmp(name, "crt") == 0) *kind = SNES_SCREEN_CRT;
  else if (strcmp(name, "composite") == 0) *kind = SNES_SCREEN_COMPOSITE;
  else if (strcmp(name, "trinitron") == 0) *kind = SNES_SCREEN_TRINITRON;
  else return 0;
  return 1;
}

const char* snes_color_lut_kind_name(int kind) {
  static const char* const names[SNES_SCREEN_KIND_COUNT] = {
      "Raw", "CRT", "Composite", "Trinitron"};
  return kind >= 0 && kind < SNES_SCREEN_KIND_COUNT ? names[kind] : names[0];
}

int snes_color_lut_setup_kind(int kind) {
  if (kind < SNES_SCREEN_RAW || kind >= SNES_SCREEN_KIND_COUNT) {
    g_screen = SNES_SCREEN_RAW;
    rebuild();
    return -1;
  }
  g_screen = kind;
  int r = rebuild();
  if (kind == SNES_SCREEN_RAW) return 0;
  return r > 0 ? 1 : -1;
}

int snes_color_lut_vision_from_name(const char* name, int* kind) {
  static const struct { const char* name; int kind; } kNames[] = {
      {"none", SNES_VISION_NONE},          {"off", SNES_VISION_NONE},
      {"0", SNES_VISION_NONE},
      {"protan", SNES_VISION_PROTAN_FIX},  {"protanopia", SNES_VISION_PROTAN_FIX},
      {"deutan", SNES_VISION_DEUTAN_FIX},  {"deuteranopia", SNES_VISION_DEUTAN_FIX},
      {"tritan", SNES_VISION_TRITAN_FIX},  {"tritanopia", SNES_VISION_TRITAN_FIX},
      {"protan-sim", SNES_VISION_PROTAN_SIM}, {"protanopia-sim", SNES_VISION_PROTAN_SIM},
      {"deutan-sim", SNES_VISION_DEUTAN_SIM}, {"deuteranopia-sim", SNES_VISION_DEUTAN_SIM},
      {"tritan-sim", SNES_VISION_TRITAN_SIM}, {"tritanopia-sim", SNES_VISION_TRITAN_SIM},
  };
  if (!name || !kind) return 0;
  for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
    const char* a = name;
    const char* b = kNames[i].name;
    while (*a && *b && (*a | 0x20) == *b) { ++a; ++b; }   // ASCII, case-blind
    if (!*a && !*b) { *kind = kNames[i].kind; return 1; }
  }
  return 0;
}

const char* snes_color_lut_vision_name(int kind) {
  static const char* const names[SNES_VISION_KIND_COUNT] = {
      "none", "protanopia", "deuteranopia", "tritanopia",
      "protanopia-sim", "deuteranopia-sim", "tritanopia-sim"};
  return kind >= 0 && kind < SNES_VISION_KIND_COUNT ? names[kind] : names[0];
}

int snes_color_lut_set_vision(int kind, int strength_percent) {
  if (strength_percent < 0) strength_percent = 0;
  if (strength_percent > 100) strength_percent = 100;
  if (kind < SNES_VISION_NONE || kind >= SNES_VISION_KIND_COUNT) return -1;
  g_vision = kind;
  g_strength = strength_percent;
  return rebuild();
}

int snes_color_lut_vision(void) { return g_vision; }
int snes_color_lut_vision_strength(void) { return g_strength; }

int snes_color_lut_setup(void) {
  // SNESRECOMP_COLOR_FILTER=none|protan|deutan|tritan|protan-sim|deutan-sim|tritan-sim
  // (or the full names, e.g. protanopia): colour-blind filter at present
  // time; overrides config. SNESRECOMP_COLOR_FILTER_STRENGTH=0..100 (default
  // 70) scales the daltonizing shift. docs/TITLE_UI_HOOKS.md.
  const char* f = getenv("SNESRECOMP_COLOR_FILTER");
  const char* st = getenv("SNESRECOMP_COLOR_FILTER_STRENGTH");
  int vision = g_vision;
  if (f && f[0] && !snes_color_lut_vision_from_name(f, &vision)) vision = g_vision;
  if (st && st[0]) g_strength = (int)strtol(st, NULL, 10);
  if (g_strength < 0) g_strength = 0;
  if (g_strength > 100) g_strength = 100;
  g_vision = vision;
  // SNESRECOMP_SCREEN=raw|crt|composite|trinitron: present-time screen colour
  // model (CIE colorimetry), composed with the colour filter; the desktop host
  // applies it to the presented picture. Default raw (passthrough).
  const char* e = getenv("SNESRECOMP_SCREEN");
  int kind = SNES_SCREEN_RAW;
  if (e && e[0] && strcmp(e, "raw") != 0 &&
      !snes_color_lut_kind_from_name(e, &kind))
    kind = SNES_SCREEN_RAW;  // compatibility: unknown means raw
  g_screen = kind;
  rebuild();
  return g_screen != SNES_SCREEN_RAW && g_active;
}

int snes_color_lut_active(void) { return g_active; }

void snes_color_lut_map(const uint32_t* src, uint32_t* dst, size_t n) {
  if (!g_active || !g_lut) {  // safety: identity
    if (src != dst) memcpy(dst, src, n * sizeof(uint32_t));
    return;
  }
  for (size_t i = 0; i < n; ++i) {
    uint32_t px = src[i];
    // 0x00RRGGBB -> recover 5-bit per channel -> BGR555 index (R low).
    uint32_t idx = ((px >> 19) & 31) | (((px >> 11) & 31) << 5) | (((px >> 3) & 31) << 10);
    dst[i] = (px & 0xff000000u) | g_lut[idx];
  }
}

void snes_color_lut_map_rect(uint8_t* pixels, size_t pitch, int width, int height) {
  if (!g_active || !g_lut || !pixels || width <= 0 || height <= 0) return;
  for (int y = 0; y < height; ++y) {
    uint32_t* row = (uint32_t*)(pixels + (size_t)y * pitch);
    snes_color_lut_map(row, row, (size_t)width);
  }
}

// ---- baseline (before/after view) ----
static uint32_t* g_base_lut = NULL;
static int g_base_kept, g_base_active, g_base_screen, g_base_vision, g_base_strength;

int snes_color_lut_save_baseline(void) {
  if (g_active && g_lut) {
    if (!g_base_lut) g_base_lut = (uint32_t*)malloc(32768u * sizeof(uint32_t));
    if (!g_base_lut) {
      g_base_kept = 0;
      return 0;
    }
    memcpy(g_base_lut, g_lut, 32768u * sizeof(uint32_t));
  }
  g_base_kept = 1;
  g_base_active = g_active && g_lut;
  g_base_screen = g_screen;
  g_base_vision = g_vision;
  g_base_strength = g_strength;
  return 1;
}

void snes_color_lut_drop_baseline(void) {
  free(g_base_lut);
  g_base_lut = NULL;
  g_base_kept = 0;
  g_base_active = 0;
}

int snes_color_lut_baseline_differs(void) {
  return g_base_kept && (g_base_active != (g_active && g_lut) ||
                         g_base_screen != g_screen || g_base_vision != g_vision ||
                         g_base_strength != g_strength);
}

void snes_color_lut_map_rect_baseline(uint8_t* pixels, size_t pitch, int width, int height) {
  if (!g_base_kept || !g_base_active || !g_base_lut || !pixels || width <= 0 || height <= 0)
    return;
  for (int y = 0; y < height; ++y) {
    uint32_t* row = (uint32_t*)(pixels + (size_t)y * pitch);
    for (int x = 0; x < width; ++x) {
      const uint32_t px = row[x];
      const uint32_t idx = ((px >> 19) & 31) | (((px >> 11) & 31) << 5) | (((px >> 3) & 31) << 10);
      row[x] = (px & 0xff000000u) | g_base_lut[idx];
    }
  }
}

uint16_t snes_color_lut_map_bgr555(uint16_t color) {
  if (!g_active || !g_lut) return color;
  const uint32_t rgb = g_lut[color & 0x7fff];
  return (uint16_t)((color & 0x8000) | ((rgb >> 19) & 31) |
                    (((rgb >> 11) & 31) << 5) | (((rgb >> 3) & 31) << 10));
}
