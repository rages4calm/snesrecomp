#pragma once

/* Window-to-field pointer mapping (pure; no SDL, no GL).
 *
 * Each desktop presenter records the rectangle its last present drew the
 * picture into (SnesPresentedViewport, top-left origin, drawable pixels).
 * SnesPointerMapToField turns a pointer position in window coordinates
 * (SDL event coordinates: window points, which differ from drawable pixels
 * on a high-DPI display) into a pixel of the game's logical field. The
 * field width is the logical one, so a hi-res field's half-width dots and a
 * widescreen field's extra columns are both accounted for by the caller
 * passing the logical size; the viewport covers the whole presented frame
 * whatever its buffer density. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SnesPresentedViewport {
  int valid;                  /* zero until a presenter has recorded one */
  int drawable_w, drawable_h; /* the presenter's output size, in pixels */
  int x, y, width, height;    /* picture rectangle, top-left origin */
} SnesPresentedViewport;

/* Returns 1 and writes the field pixel when the pointer is over the picture;
 * returns 0 (outputs untouched) outside it, before any present, or for any
 * degenerate size. window_w/h: the window size in the same units as wx/wy. */
static inline int SnesPointerMapToField(const SnesPresentedViewport *v,
                                        int window_w, int window_h,
                                        float wx, float wy,
                                        int field_w, int field_h,
                                        int *fx, int *fy) {
  if (!v || !v->valid || window_w <= 0 || window_h <= 0 ||
      v->drawable_w <= 0 || v->drawable_h <= 0 ||
      v->width <= 0 || v->height <= 0 || field_w <= 0 || field_h <= 0)
    return 0;
  if (!(wx >= 0.0f) || !(wy >= 0.0f))   /* also NaN */
    return 0;
  /* Window points to drawable pixels (the backing scale). */
  const double px = (double)wx * v->drawable_w / window_w;
  const double py = (double)wy * v->drawable_h / window_h;
  const double rx = px - v->x, ry = py - v->y;
  if (rx < 0.0 || ry < 0.0 || rx >= v->width || ry >= v->height) return 0;
  int x = (int)(rx * field_w / v->width);
  int y = (int)(ry * field_h / v->height);
  if (x >= field_w) x = field_w - 1;
  if (y >= field_h) y = field_h - 1;
  if (fx) *fx = x;
  if (fy) *fy = y;
  return 1;
}

#ifdef __cplusplus
}
#endif
