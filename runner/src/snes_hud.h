#ifndef SNES_HUD_H
#define SNES_HUD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Title HUD layer (docs/TITLE_UI_HOOKS.md): small title-drawn elements over
 * the game picture every presented frame -- a speedrun timer, a caption
 * line, a hover outline. Composited by the desktop host where it composes
 * the OSD (under the OSD, so FPS and toasts stay on top), and into the HD
 * Mode 7 OSD layer when that path presents.
 *
 * Presentation only, like the OSD: nothing here is in VRAM, a savestate,
 * a replay or the netplay-visible frame. The host skips the HUD while a
 * modal panel is up; headless capture records it as a window shows it.
 *
 * Coordinates are a HUD canvas twice the logical field: 512x448 over a
 * 256x224 field, wider with widescreen columns. One canvas pixel is half a
 * field pixel, so the 8x8 font at scale 1 is as crisp as the host's menus.
 * Pixels are ARGB8888 with straight alpha (0 = transparent).
 *
 * Two forms, any number of each up to SNES_HUD_MAX in all, drawn in the
 * order they were registered:
 *
 *   image:  the title rasterizes its element and the host places it at an
 *           anchor, SNES_HUD_MARGIN canvas pixels in from the edges.
 *   draw:   the title draws straight into the (cleared) canvas each frame,
 *           e.g. with the snes_overlay_draw.h primitives.
 *
 * Both are called once per presented frame on the main thread, never for
 * frames that are not presented (fast-forward skips, run-ahead). Return 0
 * to show nothing this frame.
 */

typedef enum SnesHudAnchor {
  kSnesHud_TopLeft = 0,
  kSnesHud_Top,
  kSnesHud_TopRight,
  kSnesHud_Left,
  kSnesHud_Center,
  kSnesHud_Right,
  kSnesHud_BottomLeft,
  kSnesHud_Bottom,
  kSnesHud_BottomRight,
} SnesHudAnchor;

/* Image form: *pixels (w x h, w pixels a row) stays valid until the next
 * call; *anchor defaults to kSnesHud_TopLeft. */
typedef int (*SnesHudImageFn)(const uint32_t **pixels, int *w, int *h,
                              SnesHudAnchor *anchor);
/* Draw form: `pixels` is the canvas, `stride` pixels a row, w x h. */
typedef int (*SnesHudDrawFn)(uint32_t *pixels, int stride, int w, int h);

#define SNES_HUD_MAX 16
#define SNES_HUD_MARGIN 4

/* Return an id (0, 1, ...), or -1 for NULL or when SNES_HUD_MAX are
 * registered. */
int snes_hud_register(SnesHudImageFn image);
int snes_hud_register_draw(SnesHudDrawFn draw);
/* Show (1) or hide (0) one element without unregistering it. */
void snes_hud_set_visible(int id, int visible);
int snes_hud_count(void);
void snes_hud_clear(void);

/* ---- host side (desktop host_main.c, tests) ---------------------------- */

typedef struct SnesHudRect {
  int x, y, w, h;   /* canvas pixels; w or h 0: empty */
} SnesHudRect;

/* Where an image of w x h lands on a canvas of cw x ch. */
void snes_hud_anchor_xy(SnesHudAnchor anchor, int cw, int ch, int w, int h,
                        int *x, int *y);

/* Clear the canvas where the previous compose drew (`*dirty`, updated to
 * this frame's), then run every visible element. Returns 1 when anything
 * was drawn. The canvas must start zeroed, and keep its size between calls
 * (a size change: zero it again and reset `*dirty` to empty). */
int snes_hud_compose(uint32_t *canvas, int cw, int ch, SnesHudRect *dirty);

/* Composite `dirty` of the canvas over a frame of dst_w x dst_h (32-bit
 * ARGB rows of `pitch` bytes) that the canvas covers whole, nearest, with
 * the sampling snes_ovl_blit_panel_rect uses. */
void snes_hud_blit(uint8_t *dst, int pitch, int dst_w, int dst_h,
                   const uint32_t *canvas, int cw, int ch, const SnesHudRect *dirty);

/* Keep `layer` (cw x ch, premultiplied, starts zeroed) equal to the canvas
 * premultiplied, for a presenter's post-shader layer: rewrites the union of
 * what the layer last held (`previous`) and what the canvas holds now
 * (`now`), and nothing else. */
void snes_hud_premultiply(const uint32_t *canvas, uint32_t *layer, int cw, int ch,
                          const SnesHudRect *previous, const SnesHudRect *now);

#ifdef __cplusplus
}
#endif

#endif /* SNES_HUD_H */
