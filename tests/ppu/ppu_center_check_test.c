/* PpuCenterCheckEnable: the native 256 columns of a wide line against the same
 * line at 4:3. Real PPU, real WS shadow, a real mistake for every kind. */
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

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

enum { kExtra = 40, kWide = 256 + 2 * kExtra, kLines = 32 };
static Ppu *s_ppu;
static uint32_t s_pixels[240 * kWide], s_plain[240 * kWide];

static WsShadowSource Source(void *context, uint32_t x, uint32_t y, uint16_t *e) {
  (void)context; (void)x; (void)y;
  *e = 5;
  return kWsShadowOverride;
}

static void Begin(void) {
  snes_frame_counter++;
  WsShadowReset();
  PpuSetExtraSpace(s_ppu, kExtra);
  PpuSetWsHudOamShift(s_ppu, 0);
  PpuSetWidescreenHudSplit(s_ppu, 0, 0, 0);
  s_ppu->bgmode = 1;
  s_ppu->screenEnabled[0] = 0x13;
  s_ppu->screenEnabled[1] = 0;
  s_ppu->cgadsub = s_ppu->cgwsel = 0;
  s_ppu->hScroll[0] = s_ppu->hScroll[1] = 0;
}
static void DrawInto(uint32_t *pixels) {
  memset(pixels, 0xee, sizeof(s_pixels));
  PpuBeginDrawing(s_ppu, (uint8_t *)pixels, kWide * 4, kPpuRenderFlags_NewRenderer);
  ppu_runLine(s_ppu, 0);
  for (int y = 1; y <= kLines; y++) ppu_runLine(s_ppu, y);
}
/* Draws with the check on and off (same picture), and compares the counts:
 * one letter per layer, w wrong, m moved, - neither. */
static void Expect(const char *want, int differ) {
  PpuCenterCheckStats st;
  PpuCenterCheckEnable(false);
  DrawInto(s_plain);
  PpuCenterCheckEnable(true);
  DrawInto(s_pixels);
  PpuGetCenterCheckStats(&st);
  CHECK(!memcmp(s_plain, s_pixels, sizeof(s_pixels)));
  char got[7] = "------";
  for (int l = 0; l < 6; l++)
    if (st.wrongFrames[l]) got[l] = 'w';
    else if (st.movedFrames[l]) got[l] = 'm';
  if (strcmp(got, want) || st.lines != kLines || (int)st.differ != differ) {
    fprintf(stderr, "FAIL frame %d: %s, %d of %d lines; wanted %s, %d\n",
            snes_frame_counter, got, (int)st.differ, (int)st.lines, want, differ);
    exit(1);
  }
}

int main(void) {
  s_ppu = ppu_init();
  CHECK(s_ppu);
  ppu_reset(s_ppu);
  s_ppu->inidisp = 15;
  s_ppu->bgXsc[0] = 0x51; /* BG1 and BG2, 64x32 maps */
  s_ppu->bgXsc[1] = 0x59;
  s_ppu->bgTileAdr = 0x0011;
  for (int i = 0; i < 256; i++) s_ppu->cgram[i] = (uint16_t)(i * 1237 & 0x7fff);
  /* BG1: tiles with a different colour in every column of the map, and gaps
   * that show BG2. */
  for (int t = 1; t < 32; t++)
    for (int row = 0; row < 8; row++) {
      s_ppu->vram[0x1000 + t * 16 + row] =
          (uint16_t)((t & 1 ? 0x3c : 0) | (t & 2 ? 0x5a00 : 0));
      s_ppu->vram[0x1000 + t * 16 + 8 + row] =
          (uint16_t)((t & 4 ? 0x3c : 0) | (t & 8 ? 0x6600 : 0));
    }
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 64; x++) {
      const int at = ((x & 32) << 5) + y * 32 + (x & 31);
      s_ppu->vram[0x5000 + at] = (uint16_t)(1 + (x * 5 + y * 3) % 31);
      s_ppu->vram[0x5800 + at] = (uint16_t)(0x400 | (1 + (x * 7 + y * 11) % 31));
    }
  for (int i = 0; i < 128; i++) s_ppu->oam[i * 2] = 0xf000;
  s_ppu->oam[0] = 0x0408; /* a sprite at 8,4, tile 7, in front */
  s_ppu->oam[1] = 0x3007;
  s_ppu->obsel = 0;
  for (int w = 0; w < 16; w++) s_ppu->vram[7 * 16 + w] = 0x7e7e;

  Begin(); Expect("------", 0);
  /* The view slid all the way to either side. */
  Begin(); PpuSetWidescreenViewAnchor(s_ppu, true);
  PpuSetExtraSideSpace(s_ppu, 0, 2 * kExtra, 0); Expect("------", 0);
  Begin(); PpuSetWidescreenViewAnchor(s_ppu, true);
  PpuSetExtraSideSpace(s_ppu, 2 * kExtra, 0, 0); Expect("------", 0);
  /* Margins filled in the usual ways leave the middle alone. */
  Begin(); PpuSetWidescreenLayerMirror(s_ppu, 1);
  PpuSetWidescreenLayerRepeat(s_ppu, 2); Expect("------", 0);

  /* A world mirror whose world ends inside the native picture (lines 10-19). */
  Begin(); s_ppu->hScroll[0] = 16;
  PpuSetWidescreenLayerWorldMirrorBand(s_ppu, 0, 10, 20, 0, 256);
  Expect("w-----", 10);
  /* A margin source that also answers inside the picture. */
  Begin(); WsShadowSetWorld(1, 1000, 0); WsShadowSetScroll(1, 0, 0);
  WsShadowSetWorldProvider(1, Source, NULL, true); WsShadowFrame(s_ppu);
  Expect("-w----", kLines);
  /* The same on the sub screen, only visible through colour maths. */
  Begin(); s_ppu->screenEnabled[0] = 0x11; s_ppu->screenEnabled[1] = 0x02;
  s_ppu->cgwsel = 2; s_ppu->cgadsub = 0x01;
  WsShadowSetWorld(1, 1000, 0); WsShadowSetScroll(1, 0, 0);
  WsShadowSetWorldProvider(1, Source, NULL, true); WsShadowFrame(s_ppu);
  Expect("-w----", kLines);

  /* Settings that are meant to move the picture's own columns. */
  Begin(); CHECK(PpuSetWidescreenLayerElasticSplitBandSlot(
      s_ppu, 0, 0, 4, 12, 40, 48, 208, 216));
  Expect("m-----", 8);
  Begin(); PpuSetWsHudOamBand(s_ppu, 32, 64, 192); PpuSetWsHudOamShift(s_ppu, 4);
  Expect("----m-", 8);
  /* Both at once: each layer is judged on its own. */
  Begin(); PpuSetWsHudOamBand(s_ppu, 32, 64, 192); PpuSetWsHudOamShift(s_ppu, 4);
  s_ppu->hScroll[0] = 16;
  PpuSetWidescreenLayerWorldMirrorBand(s_ppu, 0, 1, 33, 0, 256);
  Expect("w---m-", kLines);

  /* No side margins: nothing to check. */
  Begin(); PpuSetExtraSideSpace(s_ppu, 0, 0, 0);
  PpuCenterCheckEnable(true); DrawInto(s_pixels);
  PpuCenterCheckStats st;
  PpuGetCenterCheckStats(&st);
  CHECK(st.lines == 0);
  puts("ppu_center_check_test: ok");
  return 0;
}
