/* WsShadowRequireSource: a margin shows a real source or nothing, never the
 * wrapped far side of the tilemap. Real PPU, real WS shadow. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes/ppu.h"
#include "snes/snes.h"
#include "snes/ws_shadow.h"

Snes *g_snes;
int snes_frame_counter;
unsigned char g_snesrecomp_last_hdmaen;
void debug_server_on_oam_render(void) {}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

enum { kExtra = 40, kWide = 256 + 2 * kExtra, kMap = 0x5000, kChars = 0x1000,
       kScreen = 1, kSource = 2, kJunk = 3, kEmpty = 9 };
static Ppu *s_ppu;
static uint32_t s_pixels[240 * kWide];
static uint32_t s_colour[4]; /* what each tile's colour looks like drawn */
static bool s_known = true;

static WsShadowSource Source(void *context, uint32_t x, uint32_t y, uint16_t *e) {
  (void)context; (void)x; (void)y;
  *e = kSource;
  return s_known ? kWsShadowExact : kWsShadowMiss;
}

static void Tile(int tile, int colour) {
  for (int row = 0; row < 8; row++) {
    s_ppu->vram[kChars + tile * 16 + row] =
        (uint16_t)((colour & 1 ? 0xff : 0) | (colour & 2 ? 0xff00 : 0));
    s_ppu->vram[kChars + tile * 16 + row + 8] = 0;
  }
}

/* A new frame: the ports' order of calls, up to the source. */
static void Begin(int scroll) {
  snes_frame_counter++;
  s_ppu->hScroll[0] = (uint16_t)scroll;
  /* The game keeps the native columns; everything else is another place. */
  for (int x = 0; x < 64; x++)
    for (int y = 0; y < 32; y++)
      s_ppu->vram[kMap + ((x & 32) << 5) + y * 32 + (x & 31)] =
          (uint16_t)(((x - (scroll >> 3)) & 63) <= 32 ? kScreen : kJunk);
  PpuSetExtraSpace(s_ppu, kExtra);
  WsShadowReset();
}
static void Register(bool provider, int scroll) {
  WsShadowSetWorld(0, (uint32_t)(4096 + scroll), 0);
  WsShadowSetScroll(0, (uint32_t)scroll, 0);
  if (provider) WsShadowSetWorldProvider(0, Source, NULL, false);
  WsShadowFrame(s_ppu);
}
static void Draw(void) {
  memset(s_pixels, 0xee, sizeof(s_pixels));
  PpuBeginDrawing(s_ppu, (uint8_t *)s_pixels, kWide * 4, kPpuRenderFlags_NewRenderer);
  ppu_runLine(s_ppu, 0);
  for (int y = 1; y <= 8; y++) ppu_runLine(s_ppu, y);
  for (int x = 0; x < 256; x++) CHECK(s_pixels[2 * kWide + kExtra + x] == s_colour[1]);
}
/* The colour of the outermost and innermost whole margin tiles. */
static bool Sides(int tile) {
  const uint32_t *row = s_pixels + 2 * kWide, want = s_colour[tile];
  return row[0] == want && row[kExtra - 9] == want &&
         row[kExtra + 256 + 8] == want && row[kWide - 1] == want;
}

int main(void) {
  s_ppu = ppu_init();
  CHECK(s_ppu);
  ppu_reset(s_ppu);
  s_ppu->inidisp = 15;
  s_ppu->bgmode = 1;
  s_ppu->bgXsc[0] = (kMap >> 8) | 1;
  s_ppu->bgTileAdr = kChars >> 12;
  s_ppu->screenEnabled[0] = 1;
  for (int t = 0; t < 1024; t++) Tile(t, 3);
  Tile(kScreen, 1); Tile(kSource, 2); Tile(kEmpty, 0);
  s_ppu->cgram[0] = 0x7c00; s_ppu->cgram[1] = 0x001f;
  s_ppu->cgram[2] = 0x03e0; s_ppu->cgram[3] = 0x7fff;
  s_colour[0] = 0x0000ff; s_colour[1] = 0xff0000;
  s_colour[2] = 0x00ff00; s_colour[3] = 0xffffff;

  /* Not asked: the far side of the map shows, as before. */
  Begin(0); Draw(); CHECK(Sides(3));
  /* Asked, no source: nothing at the sides, the middle untouched (Draw). */
  Begin(0); CHECK(WsShadowRequireSource(s_ppu, 1, 2) == 1); Draw(); CHECK(Sides(0));
  /* The source came back: closed for two frames, then open. */
  for (int i = 0; i < 4; i++) {
    Begin(0); Register(true, 0);
    CHECK(WsShadowRequireSource(s_ppu, 1, 2) == (i < 2)); Draw();
    CHECK(Sides(i < 2 ? 0 : 2));
  }
  /* A source that comes and goes keeps the layer closed: no flicker. */
  for (int i = 0; i < 6; i++) {
    Begin(0); if (i & 1) Register(true, 0);
    CHECK(WsShadowRequireSource(s_ppu, 1, 2) == 1); Draw(); CHECK(Sides(0));
  }
  /* Not needed for a while: opens at once. The port's own clamp is kept. */
  Begin(0); CHECK(WsShadowRequireSource(s_ppu, 0, 2) == 0); Draw(); CHECK(Sides(3));
  Begin(0); Register(true, 0); PpuSetWidescreenLayerClamp(s_ppu, 8);
  CHECK(WsShadowRequireSource(s_ppu, 1, 2) == 0 && s_ppu->wsLayerClamp == 8);
  Draw(); CHECK(Sides(2));
  /* A registration counts for its own frame only. */
  Begin(0); Register(true, 0); (void)WsShadowRequireSource(s_ppu, 1, 0);
  CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 1);

  /* The source does not know these cells: empty, and the tile the native edge
   * cuts keeps its native half (scroll 3; Draw checks the middle). */
  WsShadowMarginStat before, after;
  WsShadowGetMarginStats(0, &before);
  s_known = false;
  Begin(3); Register(true, 3); CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 0);
  Draw(); CHECK(Sides(0));
  Begin(3); Register(false, 3); CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 0);
  Draw(); CHECK(Sides(0));
  WsShadowGetMarginStats(0, &after);
  CHECK(after.westHidden > before.westHidden && after.eastHidden > before.eastHidden);
  CHECK(after.westRawFallback == before.westRawFallback &&
        after.eastRawFallback == before.eastRawFallback);
  /* History the port has collected still shows. */
  Begin(0); Register(false, 0);
  for (uint32_t x = 480; x < 512; x++) WsShadowForceTile(0, x, 0, kSource);
  CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 0); Draw();
  CHECK(s_pixels[2 * kWide] == s_colour[2] && s_pixels[3 * kWide - 1] == s_colour[0]);
  /* The port's own blank tile comes first; without the call, wrapped again. */
  Begin(0); WsShadowSetBlankTile(0, kSource); Register(false, 0);
  (void)WsShadowRequireSource(s_ppu, 1, 0); Draw(); CHECK(Sides(2));
  WsShadowSetBlankTile(0, -1);
  Begin(0); Register(false, 0); Draw(); CHECK(Sides(3));

  /* No empty character to draw with, a layer the shadow does not serve, and a
   * mode whose renderer does not ask it: closed. */
  Tile(kEmpty, 3); s_known = true;
  Begin(0); Register(true, 0); CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 1);
  Tile(kEmpty, 0);
  Begin(0); Register(true, 0); CHECK(WsShadowRequireSource(s_ppu, 5, 0) == 4);
  s_ppu->bgmode = 3;
  Begin(0); Register(true, 0); CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 1);
  s_ppu->bgmode = 0;
  Begin(0); Register(true, 0); CHECK(WsShadowRequireSource(s_ppu, 1, 0) == 1);
  CHECK(WsShadowRequireSource(NULL, 1, 0) == 0);
  puts("ws_require_source_test: ok");
  return 0;
}
