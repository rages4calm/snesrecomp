/* snes_hud.c -- see snes_hud.h. */

#include "snes_hud.h"

#include <stddef.h>
#include <string.h>

typedef struct HudLayer {
  SnesHudImageFn image;
  SnesHudDrawFn draw;
  int hidden;
} HudLayer;

static HudLayer s_layers[SNES_HUD_MAX];
static int s_count;

static int Add(SnesHudImageFn image, SnesHudDrawFn draw) {
  if ((!image && !draw) || s_count >= SNES_HUD_MAX) return -1;
  s_layers[s_count] = (HudLayer){ image, draw, 0 };
  return s_count++;
}

int snes_hud_register(SnesHudImageFn image) { return image ? Add(image, NULL) : -1; }
int snes_hud_register_draw(SnesHudDrawFn draw) { return draw ? Add(NULL, draw) : -1; }

void snes_hud_set_visible(int id, int visible) {
  if (id >= 0 && id < s_count) s_layers[id].hidden = !visible;
}

int snes_hud_count(void) { return s_count; }

void snes_hud_clear(void) {
  memset(s_layers, 0, sizeof(s_layers));
  s_count = 0;
}

void snes_hud_anchor_xy(SnesHudAnchor anchor, int cw, int ch, int w, int h,
                        int *x, int *y) {
  const int col = (int)anchor % 3, row = (int)anchor / 3;
  const int m = SNES_HUD_MARGIN;
  *x = col == 0 ? m : col == 1 ? (cw - w) / 2 : cw - w - m;
  *y = row == 0 ? m : row == 1 ? (ch - h) / 2 : ch - h - m;
}

static void Union(SnesHudRect *r, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  if (r->w <= 0 || r->h <= 0) { *r = (SnesHudRect){ x, y, w, h }; return; }
  const int x1 = r->x + r->w > x + w ? r->x + r->w : x + w;
  const int y1 = r->y + r->h > y + h ? r->y + r->h : y + h;
  r->x = r->x < x ? r->x : x;
  r->y = r->y < y ? r->y : y;
  r->w = x1 - r->x;
  r->h = y1 - r->y;
}

static void Clip(SnesHudRect *r, int cw, int ch) {
  int x0 = r->x < 0 ? 0 : r->x, y0 = r->y < 0 ? 0 : r->y;
  int x1 = r->x + r->w > cw ? cw : r->x + r->w;
  int y1 = r->y + r->h > ch ? ch : r->y + r->h;
  if (x1 <= x0 || y1 <= y0) { *r = (SnesHudRect){ 0, 0, 0, 0 }; return; }
  *r = (SnesHudRect){ x0, y0, x1 - x0, y1 - y0 };
}

/* Straight-alpha `s` over straight-alpha `d`. */
static uint32_t Over(uint32_t s, uint32_t d) {
  const uint32_t sa = s >> 24;
  if (sa == 255u || (d >> 24) == 0) return s;
  if (sa == 0) return d;
  const uint32_t da = d >> 24;
  const uint32_t keep = da * (255u - sa);            /* /255 */
  const uint32_t oa255 = sa * 255u + keep;           /* out alpha * 255 */
  uint32_t out = (oa255 / 255u) << 24;
  for (unsigned b = 0; b < 24; b += 8) {
    const uint32_t c = (((s >> b) & 255u) * sa * 255u + ((d >> b) & 255u) * keep) / oa255;
    out |= c << b;
  }
  return out;
}

int snes_hud_compose(uint32_t *canvas, int cw, int ch, SnesHudRect *dirty) {
  if (!canvas || cw <= 0 || ch <= 0 || !dirty) return 0;
  SnesHudRect old = *dirty;
  Clip(&old, cw, ch);
  for (int y = old.y; y < old.y + old.h; ++y)
    memset(canvas + (size_t)y * cw + old.x, 0, (size_t)old.w * 4);
  SnesHudRect now = { 0, 0, 0, 0 };
  int drew = 0;
  for (int i = 0; i < s_count; ++i) {
    const HudLayer *l = &s_layers[i];
    if (l->hidden) continue;
    if (l->draw) {
      if (l->draw(canvas, cw, cw, ch)) {
        drew = 1;
        Union(&now, 0, 0, cw, ch);   /* anywhere: the whole canvas is dirty */
      }
      continue;
    }
    const uint32_t *px = NULL;
    int w = 0, h = 0;
    SnesHudAnchor anchor = kSnesHud_TopLeft;
    if (!l->image(&px, &w, &h, &anchor) || !px || w <= 0 || h <= 0) continue;
    if ((unsigned)anchor > (unsigned)kSnesHud_BottomRight) anchor = kSnesHud_TopLeft;
    int x0, y0;
    snes_hud_anchor_xy(anchor, cw, ch, w, h, &x0, &y0);
    SnesHudRect r = { x0, y0, w, h };
    Clip(&r, cw, ch);
    if (!r.w) continue;
    for (int y = r.y; y < r.y + r.h; ++y) {
      const uint32_t *src = px + (size_t)(y - y0) * w + (r.x - x0);
      uint32_t *dst = canvas + (size_t)y * cw + r.x;
      for (int x = 0; x < r.w; ++x) dst[x] = Over(src[x], dst[x]);
    }
    Union(&now, r.x, r.y, r.w, r.h);
    drew = 1;
  }
  Clip(&now, cw, ch);
  *dirty = now;
  return drew;
}

void snes_hud_premultiply(const uint32_t *canvas, uint32_t *layer, int cw, int ch,
                          const SnesHudRect *previous, const SnesHudRect *now) {
  if (!canvas || !layer || cw <= 0 || ch <= 0) return;
  SnesHudRect r = { 0, 0, 0, 0 };
  if (previous) Union(&r, previous->x, previous->y, previous->w, previous->h);
  if (now) Union(&r, now->x, now->y, now->w, now->h);
  Clip(&r, cw, ch);
  for (int y = r.y; y < r.y + r.h; ++y) {
    const uint32_t *src = canvas + (size_t)y * cw + r.x;
    uint32_t *dst = layer + (size_t)y * cw + r.x;
    for (int x = 0; x < r.w; ++x) {
      const uint32_t s = src[x], a = s >> 24;
      if (a == 255u || a == 0) { dst[x] = a ? s : 0; continue; }
      uint32_t out = a << 24;
      for (unsigned b = 0; b < 24; b += 8) out |= ((((s >> b) & 255u) * a) / 255u) << b;
      dst[x] = out;
    }
  }
}

void snes_hud_blit(uint8_t *dst, int pitch, int dst_w, int dst_h,
                   const uint32_t *canvas, int cw, int ch, const SnesHudRect *dirty) {
  if (!dst || !canvas || !dirty || pitch <= 0 || dst_w <= 0 || dst_h <= 0 ||
      cw <= 0 || ch <= 0 || dirty->w <= 0 || dirty->h <= 0)
    return;
  /* The destination pixels whose nearest source (x * cw / dst_w, as the
   * panel blit samples) falls inside `dirty`. */
  const int x0 = (int)(((long long)dirty->x * dst_w + cw - 1) / cw);
  const int x1 = (int)(((long long)(dirty->x + dirty->w) * dst_w + cw - 1) / cw);
  const int y0 = (int)(((long long)dirty->y * dst_h + ch - 1) / ch);
  const int y1 = (int)(((long long)(dirty->y + dirty->h) * dst_h + ch - 1) / ch);
  for (int y = y0; y < y1 && y < dst_h; ++y) {
    const uint32_t *src = canvas + (size_t)((long long)y * ch / dst_h) * cw;
    uint32_t *row = (uint32_t *)(dst + (size_t)y * (size_t)pitch);
    for (int x = x0; x < x1 && x < dst_w; ++x) {
      const uint32_t s = src[(long long)x * cw / dst_w];
      const uint32_t a = s >> 24;
      if (a == 0) continue;
      if (a == 255u) { row[x] = s; continue; }
      const uint32_t d = row[x], na = 255u - a;
      const uint32_t r = (((s >> 16) & 255u) * a + ((d >> 16) & 255u) * na) / 255u;
      const uint32_t g = (((s >> 8) & 255u) * a + ((d >> 8) & 255u) * na) / 255u;
      const uint32_t b = ((s & 255u) * a + (d & 255u) * na) / 255u;
      row[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
  }
}
