/* Title HUD layer (snes_hud.h): anchors, compose with dirty-rect clearing,
 * draw-form layers, visibility, and the blit's sampling against the panel
 * blit it must match. No SDL. */
#include "snes_hud.h"
#include "snes_overlay_draw.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CW 512
#define CH 448
static uint32_t s_canvas[CW * CH];
static uint32_t s_img[10 * 6];
static SnesHudAnchor s_anchor = kSnesHud_TopRight;
static int s_show = 1, s_draw_calls;

static int image(const uint32_t **px, int *w, int *h, SnesHudAnchor *a) {
  if (!s_show) return 0;
  *px = s_img; *w = 10; *h = 6; *a = s_anchor;
  return 1;
}
static int draw(uint32_t *px, int stride, int w, int h) {
  s_draw_calls++;
  assert(stride == CW && w == CW && h == CH);
  snes_ovl_fill_rect(px, stride, h, 100, 100, 4, 4, 0xFF00FF00u);
  return 1;
}

static int count_nonzero(void) {
  int n = 0;
  for (int i = 0; i < CW * CH; ++i) n += s_canvas[i] != 0;
  return n;
}

static void test_anchors(void) {
  int x, y;
  snes_hud_anchor_xy(kSnesHud_TopLeft, CW, CH, 10, 6, &x, &y);
  assert(x == SNES_HUD_MARGIN && y == SNES_HUD_MARGIN);
  snes_hud_anchor_xy(kSnesHud_TopRight, CW, CH, 10, 6, &x, &y);
  assert(x == CW - 10 - SNES_HUD_MARGIN && y == SNES_HUD_MARGIN);
  snes_hud_anchor_xy(kSnesHud_Center, CW, CH, 10, 6, &x, &y);
  assert(x == (CW - 10) / 2 && y == (CH - 6) / 2);
  snes_hud_anchor_xy(kSnesHud_BottomRight, CW, CH, 10, 6, &x, &y);
  assert(x == CW - 10 - SNES_HUD_MARGIN && y == CH - 6 - SNES_HUD_MARGIN);
  snes_hud_anchor_xy(kSnesHud_Bottom, CW, CH, 10, 6, &x, &y);
  assert(x == (CW - 10) / 2 && y == CH - 6 - SNES_HUD_MARGIN);
}

static void test_compose(void) {
  snes_hud_clear();
  memset(s_canvas, 0, sizeof(s_canvas));
  for (int i = 0; i < 10 * 6; ++i) s_img[i] = 0xFFFF0000u;
  s_img[0] = 0;                                  /* one transparent pixel */
  assert(snes_hud_register(NULL) == -1 && snes_hud_register_draw(NULL) == -1);
  const int id = snes_hud_register(image);
  assert(id == 0 && snes_hud_count() == 1);
  SnesHudRect dirty = { 0, 0, 0, 0 };
  assert(snes_hud_compose(s_canvas, CW, CH, &dirty));
  assert(dirty.x == CW - 10 - SNES_HUD_MARGIN && dirty.y == SNES_HUD_MARGIN &&
         dirty.w == 10 && dirty.h == 6);
  assert(count_nonzero() == 59);
  /* Moved: last frame's pixels are cleared, the new ones drawn. */
  s_anchor = kSnesHud_BottomLeft;
  assert(snes_hud_compose(s_canvas, CW, CH, &dirty));
  assert(count_nonzero() == 59 && dirty.x == SNES_HUD_MARGIN);
  assert(s_canvas[(CH - 6 - SNES_HUD_MARGIN) * CW + SNES_HUD_MARGIN + 1] == 0xFFFF0000u);
  /* Nothing this frame: cleared, and the compose says so. */
  s_show = 0;
  assert(!snes_hud_compose(s_canvas, CW, CH, &dirty));
  assert(count_nonzero() == 0 && dirty.w == 0);
  s_show = 1;
  /* Hidden: not called, nothing drawn. */
  snes_hud_set_visible(id, 0);
  assert(!snes_hud_compose(s_canvas, CW, CH, &dirty) && count_nonzero() == 0);
  snes_hud_set_visible(id, 1);
  /* A draw-form layer dirties the whole canvas; its pixels are cleared on
   * the next compose once it stops drawing. */
  assert(snes_hud_register_draw(draw) == 1);
  assert(snes_hud_compose(s_canvas, CW, CH, &dirty) && s_draw_calls == 1);
  assert(dirty.w == CW && dirty.h == CH && count_nonzero() == 59 + 16);
  snes_hud_clear();
  assert(!snes_hud_compose(s_canvas, CW, CH, &dirty) && count_nonzero() == 0);
}

static void test_alpha_over(void) {
  /* Two half-transparent images over each other keep straight alpha. */
  snes_hud_clear();
  memset(s_canvas, 0, sizeof(s_canvas));
  for (int i = 0; i < 10 * 6; ++i) s_img[i] = 0x80FFFFFFu;
  s_anchor = kSnesHud_TopLeft;
  snes_hud_register(image);
  snes_hud_register(image);
  SnesHudRect dirty = { 0, 0, 0, 0 };
  assert(snes_hud_compose(s_canvas, CW, CH, &dirty));
  const uint32_t p = s_canvas[SNES_HUD_MARGIN * CW + SNES_HUD_MARGIN];
  assert((p & 0xFFFFFFu) == 0xFFFFFFu);
  assert((p >> 24) >= 0xBF && (p >> 24) <= 0xC1);   /* 1 - 0.5 * 0.5 */
  snes_hud_clear();
}

static void test_blit_matches_panel_blit(void) {
  /* A dirty-limited HUD blit equals a whole-canvas panel blit, at 1x and
   * at 2x scale, for a canvas whose pixels are all inside `dirty`. */
  static uint32_t canvas[CW * CH];
  memset(canvas, 0, sizeof(canvas));
  srand(7);
  const SnesHudRect dirty = { 37, 21, 91, 53 };
  for (int y = dirty.y; y < dirty.y + dirty.h; ++y)
    for (int x = dirty.x; x < dirty.x + dirty.w; ++x)
      canvas[y * CW + x] = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
  const int sizes[][2] = { { 256, 224 }, { 512, 448 }, { 852, 448 }, { 300, 200 } };
  for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); ++k) {
    const int w = sizes[k][0], h = sizes[k][1];
    uint32_t *a = malloc((size_t)w * h * 4), *b = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; ++i) a[i] = b[i] = 0xFF000000u | (uint32_t)(i * 2654435761u >> 8);
    snes_ovl_blit_panel_rect((uint8_t *)a, w * 4, w, h, canvas, CW, CH, 0, 0, w, h);
    snes_hud_blit((uint8_t *)b, w * 4, w, h, canvas, CW, CH, &dirty);
    assert(!memcmp(a, b, (size_t)w * h * 4));
    free(a);
    free(b);
  }
}

/* The post-shader layer copy: premultiplied, and cleared where the canvas
 * no longer draws. */
static void test_premultiply(void) {
  static uint32_t canvas[CW * CH], layer[CW * CH];
  memset(canvas, 0, sizeof(canvas));
  memset(layer, 0, sizeof(layer));
  snes_hud_clear();
  for (int i = 0; i < 10 * 6; ++i) s_img[i] = 0x80FF8040u;
  s_img[1] = 0xFF123456u;
  s_anchor = kSnesHud_TopLeft;
  s_show = 1;
  snes_hud_register(image);
  SnesHudRect dirty = { 0, 0, 0, 0 }, held = { 0, 0, 0, 0 };
  assert(snes_hud_compose(canvas, CW, CH, &dirty));
  snes_hud_premultiply(canvas, layer, CW, CH, &held, &dirty);
  held = dirty;
  const int at = SNES_HUD_MARGIN * CW + SNES_HUD_MARGIN;
  assert(layer[at] == 0x80804020u);            /* 0xFF*0x80/255 = 0x80 ... */
  assert(layer[at + 1] == 0xFF123456u);        /* opaque: unchanged */
  assert(layer[0] == 0 && layer[at - 1] == 0);
  /* Moved away: the old place is cleared in the layer too. */
  s_anchor = kSnesHud_BottomRight;
  assert(snes_hud_compose(canvas, CW, CH, &dirty));
  snes_hud_premultiply(canvas, layer, CW, CH, &held, &dirty);
  assert(layer[at] == 0 && layer[at + 1] == 0);
  int n = 0;
  for (int i = 0; i < CW * CH; ++i) n += layer[i] != 0;
  assert(n == 60);
  snes_hud_clear();
}

int main(void) {
  test_anchors();
  test_compose();
  test_alpha_over();
  test_blit_matches_panel_blit();
  test_premultiply();
  puts("hud_test: ok");
  return 0;
}
