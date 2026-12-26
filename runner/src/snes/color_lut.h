// color_lut.h — present-time screen-color simulation for SNES (C).
//
// PRESENT-TIME ONLY. Never touches emulation or the verify path: the raw
// renderBuffer (0x00RRGGBB, the frame-hashed / oracle output) is left
// untouched; this maps a COPY for display. Default "raw" screen with no
// vision filter = exact passthrough, so default output is byte-identical.
// Opt-in via SNESRECOMP_SCREEN / SNESRECOMP_COLOR_FILTER or the API. The
// desktop host applies it (docs/TITLE_UI_HOOKS.md).
//
// The model is first-principles CIE colorimetry (standard SMPTE-C / NTSC CRT
// phosphors → sRGB, CRT gamma) — published standards, not guessed per-console
// SNES-CRT measurements. Caveat: applied to the brightness-scaled 8-bit
// framebuffer (5-bit recovered via >>3), matching the GBA approach; a future
// hook at the CGRAM 15-bit level would be more precise.
//
// Screen models aligned with mstan/psxrecomp revision
// d7815862e18ef939e5e6e5c6947f8c29667982d5 (PolyForm Noncommercial
// 1.0.0). Color-science lineage: JRickey/gba-recomp crates/screen,
// © Jrickey, MIT OR Apache-2.0. See third_party/psxrecomp_color_lut/.

#ifndef SNESRECOMP_COLOR_LUT_H
#define SNESRECOMP_COLOR_LUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SnesScreenKind {
  SNES_SCREEN_RAW = 0,
  SNES_SCREEN_CRT,
  SNES_SCREEN_COMPOSITE,
  SNES_SCREEN_TRINITRON,
  SNES_SCREEN_KIND_COUNT,
} SnesScreenKind;

// Colour-vision filter, composed after the screen model. *_FIX kinds
// daltonize (Machado, Oliveira & Fernandes 2009 full-severity simulation in
// linear light, then the lost difference moved into channels the viewer can
// still separate, scaled by a 0..100 strength); *_SIM kinds show what a viewer
// with that deficiency sees, for testing. NONE (default) adds nothing, and
// with the Raw screen the map is then never active: byte-identical output.
typedef enum SnesVisionKind {
  SNES_VISION_NONE = 0,
  SNES_VISION_PROTAN_FIX,
  SNES_VISION_DEUTAN_FIX,
  SNES_VISION_TRITAN_FIX,
  SNES_VISION_PROTAN_SIM,
  SNES_VISION_DEUTAN_SIM,
  SNES_VISION_TRITAN_SIM,
  SNES_VISION_KIND_COUNT,
} SnesVisionKind;
#define SNES_VISION_DEFAULT_STRENGTH 70

// Build the LUT from SNESRECOMP_SCREEN (raw|crt|composite|trinitron) and
// SNESRECOMP_COLOR_FILTER / SNESRECOMP_COLOR_FILTER_STRENGTH, which override
// whatever snes_color_lut_set_vision chose before (an unset variable keeps
// it). Re-callable. Returns 1 if a non-passthrough screen model is active,
// else 0.
int snes_color_lut_setup(void);
// Select the screen model, keeping the vision filter. Returns 1 if a
// non-passthrough model is active, 0 for Raw, or -1 for invalid input or
// allocation failure.
int snes_color_lut_setup_kind(int kind);
int snes_color_lut_kind_from_name(const char* name, int* kind);
const char* snes_color_lut_kind_name(int kind);
// Select the vision filter (SNES_VISION_*) and its strength (clamped to
// 0..100; a *_FIX kind at 0 is off). Rebuilds the table at once (a few ms).
// Returns 1 when the map is active, 0 for passthrough, -1 for an invalid kind
// (nothing changed) or allocation failure.
int snes_color_lut_set_vision(int kind, int strength_percent);
int snes_color_lut_vision(void);
int snes_color_lut_vision_strength(void);
// none/off, protan(opia), deutan/deuteranopia, tritan(opia), and each with
// -sim; case-blind. Returns 0 for anything else.
int snes_color_lut_vision_from_name(const char* name, int* kind);
const char* snes_color_lut_vision_name(int kind);
int snes_color_lut_active(void);

// Map `n` 0x00RRGGBB pixels from src into dst (graded; src == dst is fine).
// dst is for PRESENT only. Identity (a copy) when no table is active.
void snes_color_lut_map(const uint32_t* src, uint32_t* dst, size_t n);
// In place over a pitched 32-bit buffer; does nothing when inactive.
void snes_color_lut_map_rect(uint8_t* pixels, size_t pitch, int width, int height);
// One BGR555 colour (CGRAM order, bit 15 kept) through the table, quantized
// back to 5 bits a channel: for palette-driven presentation such as the HD
// Mode 7 jobs. Identity when inactive.
uint16_t snes_color_lut_map_bgr555(uint16_t color);

// Baseline for a before/after view (the desktop host's settings-menu split
// preview): keep a copy of the table in effect now, so a later choice can be
// shown beside it. Saving again replaces it; drop frees it. Returns 1 when
// kept (also for passthrough), 0 on allocation failure (nothing kept).
int snes_color_lut_save_baseline(void);
void snes_color_lut_drop_baseline(void);
// A baseline is kept and the screen model, vision filter or strength now
// differs from it.
int snes_color_lut_baseline_differs(void);
// As snes_color_lut_map_rect, with the baseline's table; nothing when no
// baseline is kept or it was passthrough.
void snes_color_lut_map_rect_baseline(uint8_t* pixels, size_t pitch, int width, int height);

#ifdef __cplusplus
}
#endif

#endif  // SNESRECOMP_COLOR_LUT_H
