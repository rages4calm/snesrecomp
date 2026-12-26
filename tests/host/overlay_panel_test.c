/* Title-registered modal panels (snes_overlay_panel.h): open requests,
 * refusal, the close() contract, and pointer mapping onto a fitted panel.
 * No SDL: the host loop itself is checked by the headless PPM dumps. */
#include "snes_overlay_panel.h"
#include "snes_overlay_draw.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_px[4 * 2];
static int s_want_a, s_want_b, s_asked_a, s_asked_b, s_closed_a, s_closed_b;
static int s_open_a = 1;

static int image(const uint32_t **px, int *w, int *h) { *px = s_px; *w = 4; *h = 2; return 1; }
static int req_a(void) { s_asked_a++; return s_want_a; }
static int req_b(void) { s_asked_b++; return s_want_b; }
static int is_open_a(void) { return s_open_a; }
static void close_a(void) { s_closed_a++; }
static void close_b(void) { s_closed_b++; }

static void test_registry(void) {
  snes_overlay_panel_clear();
  SnesOverlayPanel bad = { .name = "no image" };
  assert(snes_overlay_panel_register(&bad) == -1);
  SnesOverlayPanel a = { .name = "a", .open_requested = req_a, .is_open = is_open_a,
                         .close = close_a, .image = image };
  SnesOverlayPanel b = { .name = "b", .open_requested = req_b, .close = close_b, .image = image };
  assert(snes_overlay_panel_register(&a) == 0);
  assert(snes_overlay_panel_register(&b) == 1);
  assert(snes_overlay_panel_count() == 2);
  for (int i = 2; i < SNES_OVERLAY_PANEL_MAX; ++i)
    assert(snes_overlay_panel_register(&b) == i);
  assert(snes_overlay_panel_register(&b) == -1);
  snes_overlay_panel_clear();
  assert(snes_overlay_panel_count() == 0 && snes_overlay_panel_active() == -1);
}

static void setup(void) {
  snes_overlay_panel_clear();
  s_want_a = s_want_b = s_asked_a = s_asked_b = s_closed_a = s_closed_b = 0;
  s_open_a = 1;
  SnesOverlayPanel a = { .name = "a", .open_requested = req_a, .is_open = is_open_a,
                         .close = close_a, .image = image };
  SnesOverlayPanel b = { .name = "b", .open_requested = req_b, .close = close_b, .image = image };
  assert(snes_overlay_panel_register(&a) == 0 && snes_overlay_panel_register(&b) == 1);
}

static void test_requests(void) {
  setup();
  /* Nothing asked: every open_requested still runs once. */
  assert(snes_overlay_panel_take_request() == -1);
  assert(s_asked_a == 1 && s_asked_b == 1);
  /* Both ask: the first wins, and both were asked exactly once. */
  s_want_a = s_want_b = 1;
  assert(snes_overlay_panel_take_request() == 0);
  assert(s_asked_a == 2 && s_asked_b == 2);
  /* An explicit open beats open_requested. */
  s_want_a = s_want_b = 0;
  snes_overlay_panel_open(1);
  assert(snes_overlay_panel_take_request() == 1);
  assert(snes_overlay_panel_take_request() == -1);   /* taken once */
  /* Refused: close() runs, nothing becomes active. */
  snes_overlay_panel_refuse(1);
  assert(s_closed_b == 1 && snes_overlay_panel_active() == -1);
  /* Out-of-range opens are ignored. */
  snes_overlay_panel_open(7);
  snes_overlay_panel_open(-1);
  assert(snes_overlay_panel_take_request() == -1);
}

static void test_open_close(void) {
  setup();
  snes_overlay_panel_begin(0);
  assert(snes_overlay_panel_active() == 0 && snes_overlay_panel_is_up());
  assert(snes_overlay_panel_current() && !strcmp(snes_overlay_panel_current()->name, "a"));
  /* No request is taken while a panel is up. */
  s_want_b = 1;
  assert(snes_overlay_panel_take_request() == -1 && s_asked_b == 0);
  s_want_b = 0;
  /* is_open answering zero closes it; end() runs close() exactly once. */
  s_open_a = 0;
  assert(!snes_overlay_panel_is_up());
  snes_overlay_panel_end();
  assert(s_closed_a == 1 && snes_overlay_panel_active() == -1);
  snes_overlay_panel_end();
  assert(s_closed_a == 1);
  /* snes_overlay_panel_close() closes a panel with no is_open. */
  snes_overlay_panel_begin(1);
  assert(snes_overlay_panel_is_up());
  snes_overlay_panel_close(0);                         /* not the active one */
  assert(snes_overlay_panel_is_up());
  snes_overlay_panel_close(1);
  assert(!snes_overlay_panel_is_up());
  snes_overlay_panel_end();
  assert(s_closed_b == 1);
  /* A fresh opening starts up again. */
  snes_overlay_panel_begin(1);
  assert(snes_overlay_panel_is_up());
  snes_overlay_panel_end();
  assert(s_closed_b == 2);
  /* close() on a pending (not yet taken) open cancels it. */
  snes_overlay_panel_open(1);
  snes_overlay_panel_close(1);
  assert(snes_overlay_panel_take_request() == -1);
}

static void test_mapping(void) {
  /* A 512x448 panel in a 512x448 buffer: 1:1. */
  int rx, ry, rw, rh, x = -1, y = -1;
  assert(snes_ovl_fit_rect(512, 448, 512, 448, &rx, &ry, &rw, &rh));
  assert(rx == 0 && ry == 0 && rw == 512 && rh == 448);
  assert(snes_overlay_panel_map_point(rx, ry, rw, rh, 512, 448, 100, 200, &x, &y));
  assert(x == 100 && y == 200);
  /* The same panel in a widescreen 852x448 buffer: pillared, centred. */
  assert(snes_ovl_fit_rect(852, 448, 512, 448, &rx, &ry, &rw, &rh));
  assert(rx == 170 && ry == 0 && rw == 512 && rh == 448);
  assert(!snes_overlay_panel_map_point(rx, ry, rw, rh, 512, 448, 169, 10, &x, &y));
  assert(snes_overlay_panel_map_point(rx, ry, rw, rh, 512, 448, 170, 10, &x, &y));
  assert(x == 0 && y == 10);
  assert(snes_overlay_panel_map_point(rx, ry, rw, rh, 512, 448, 681, 447, &x, &y));
  assert(x == 511 && y == 447);
  assert(!snes_overlay_panel_map_point(rx, ry, rw, rh, 512, 448, 682, 10, &x, &y));
  /* A small panel scaled up 2x: each destination pixel maps to the source
   * pixel the blit samples there. */
  assert(snes_ovl_fit_rect(512, 448, 256, 224, &rx, &ry, &rw, &rh));
  assert(rw == 512 && rh == 448);
  assert(snes_overlay_panel_map_point(rx, ry, rw, rh, 256, 224, 511, 447, &x, &y));
  assert(x == 255 && y == 223);
  assert(snes_overlay_panel_map_point(rx, ry, rw, rh, 256, 224, 3, 3, &x, &y));
  assert(x == 1 && y == 1);
  /* Degenerate sizes are refused. */
  assert(!snes_ovl_fit_rect(0, 448, 512, 448, &rx, &ry, &rw, &rh));
  assert(!snes_overlay_panel_map_point(0, 0, 0, 0, 512, 448, 0, 0, &x, &y));
}

/* Panels after the shader: a panel blitted into a transparent premultiplied
 * layer, then that layer over the frame, gives the same picture as the
 * panel blitted straight into the frame (within 1 of rounding per channel,
 * exact where the panel is opaque or clear), and the layer's coverage is
 * the panel's alpha. */
static void test_layer_matches_frame_blit(void) {
  enum { PW = 64, PH = 48, DW = 128, DH = 96 };
  static uint32_t panel[PW * PH], layer[DW * DH], direct[DW * DH], frame[DW * DH];
  unsigned seed = 12345;
  for (int i = 0; i < PW * PH; ++i) {
    seed = seed * 1103515245u + 12345u;
    uint32_t a = (seed >> 24) & 0xFFu;
    if (i % 5 == 0) a = 0;
    if (i % 7 == 0) a = 0xFF;
    panel[i] = (a << 24) | ((seed >> 4) & 0xFFFFFFu);
  }
  for (int i = 0; i < DW * DH; ++i)
    frame[i] = direct[i] = 0xFF000000u | (uint32_t)(i * 2654435761u >> 8);
  memset(layer, 0, sizeof(layer));
  int rx, ry, rw, rh;
  assert(snes_ovl_fit_rect(DW, DH, PW, PH, &rx, &ry, &rw, &rh));
  snes_ovl_blit_panel((uint8_t *)direct, DW * 4, DW, DH, panel, PW, PH);
  snes_ovl_blit_panel_rect_layer(layer, DW, DH, panel, PW, PH, rx, ry, rw, rh);
  int exact = 0;
  for (int i = 0; i < DW * DH; ++i) {
    const uint32_t got = snes_ovl_layer_over(layer[i], frame[i]);
    for (int b = 0; b < 24; b += 8) {
      const int d = (int)((got >> b) & 0xFF) - (int)((direct[i] >> b) & 0xFF);
      assert(d >= -1 && d <= 1);
    }
    exact += got == direct[i];
    const int x = i % DW, y = i / DW;
    const uint32_t s = panel[((y - ry) * PH / rh) * PW + (x - rx) * PW / rw];
    if ((s >> 24) == 0 || (s >> 24) == 0xFF) assert(got == direct[i]);
    assert((layer[i] >> 24) == (s >> 24));
  }
  assert(exact > DW * DH / 3);
  /* A second panel over the first keeps source-over: an opaque pixel
   * replaces, a clear one leaves the layer. */
  const uint32_t opaque = 0xFF102030u, clear = 0x00FFFFFFu;
  uint32_t two[2] = { opaque, clear };
  const uint32_t kept = layer[1];
  snes_ovl_blit_panel_rect_layer(layer, DW, DH, two, 2, 1, 0, 0, 2, 1);
  assert(layer[0] == opaque && layer[1] == kept);
}

int main(void) {
  test_layer_matches_frame_blit();
  test_registry();
  test_requests();
  test_open_close();
  test_mapping();
  puts("overlay_panel_test: ok");
  return 0;
}
