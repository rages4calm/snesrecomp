/* Present-time colour LUT: vision filters (runner/src/snes/color_lut.c). */
#include "color_lut.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { \
  fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static uint32_t rgb5(int r, int g, int b) {   /* 5-bit channels, expanded */
  r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
  return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static uint32_t map1(uint32_t px) { uint32_t o; snes_color_lut_map(&px, &o, 1); return o; }
static int ch(uint32_t px, int c) { return (int)((px >> (16 - 8 * c)) & 255); }
static int dist2(uint32_t a, uint32_t b) {
  int d = 0;
  for (int c = 0; c < 3; ++c) { int e = ch(a, c) - ch(b, c); d += e * e; }
  return d;
}

int main(void) {
  /* Default: nothing active, the map is an exact copy (alpha kept). */
  CHECK(snes_color_lut_active() == 0);
  CHECK(snes_color_lut_vision() == SNES_VISION_NONE);
  {
    uint32_t src[4096], dst[4096];
    unsigned x = 12345;
    for (int i = 0; i < 4096; ++i) { x = x * 1103515245u + 12345u; src[i] = x; }
    snes_color_lut_map(src, dst, 4096);
    int same = 1;
    for (int i = 0; i < 4096; ++i) same &= src[i] == dst[i];
    CHECK(same);
    uint8_t buf[16];
    for (int i = 0; i < 16; ++i) buf[i] = (uint8_t)(i * 17);
    snes_color_lut_map_rect(buf, 8, 2, 2);
    same = 1;
    for (int i = 0; i < 16; ++i) same &= buf[i] == (uint8_t)(i * 17);
    CHECK(same);
    CHECK(snes_color_lut_map_bgr555(0x7fff) == 0x7fff);
    CHECK(snes_color_lut_map_bgr555(0x801f) == 0x801f);
  }

  /* Names. */
  int k = -1;
  CHECK(snes_color_lut_vision_from_name("protan", &k) && k == SNES_VISION_PROTAN_FIX);
  CHECK(snes_color_lut_vision_from_name("Deuteranopia", &k) && k == SNES_VISION_DEUTAN_FIX);
  CHECK(snes_color_lut_vision_from_name("TRITAN-SIM", &k) && k == SNES_VISION_TRITAN_SIM);
  CHECK(snes_color_lut_vision_from_name("off", &k) && k == SNES_VISION_NONE);
  CHECK(!snes_color_lut_vision_from_name("protanx", &k));
  CHECK(!snes_color_lut_vision_from_name("", &k));

  /* A daltonizing filter at strength 0 is off; an invalid kind changes nothing. */
  CHECK(snes_color_lut_set_vision(SNES_VISION_PROTAN_FIX, 0) == 0);
  CHECK(snes_color_lut_active() == 0);
  CHECK(snes_color_lut_set_vision(SNES_VISION_KIND_COUNT, 50) == -1);
  CHECK(snes_color_lut_vision() == SNES_VISION_PROTAN_FIX);
  CHECK(snes_color_lut_set_vision(SNES_VISION_NONE, 70) == 0);
  CHECK(snes_color_lut_active() == 0);

  const uint32_t red = rgb5(31, 0, 0), green = rgb5(0, 31, 0), blue = rgb5(0, 0, 31),
                 yellow = rgb5(31, 31, 0);

  /* Daltonize: greys stay grey, red gains green/blue, alpha survives. */
  for (int kind = SNES_VISION_PROTAN_FIX; kind <= SNES_VISION_TRITAN_FIX; ++kind) {
    CHECK(snes_color_lut_set_vision(kind, 70) == 1);
    CHECK(snes_color_lut_active() == 1);
    for (int v = 0; v < 32; v += 3) {
      uint32_t g = rgb5(v, v, v), o = map1(g);
      for (int c = 0; c < 3; ++c) CHECK(abs(ch(o, c) - ch(g, c)) <= 6);
    }
    CHECK((map1(0xAB000000u | red) >> 24) == 0xAB);
  }
  CHECK(snes_color_lut_set_vision(SNES_VISION_PROTAN_FIX, 100) == 1);
  { uint32_t o = map1(red); CHECK(ch(o, 1) > 40 || ch(o, 2) > 40); }
  CHECK(snes_color_lut_set_vision(SNES_VISION_TRITAN_FIX, 100) == 1);
  { uint32_t o = map1(blue); CHECK(ch(o, 0) > 20 || ch(o, 1) > 20); }

  /* Strength scales the shift. */
  CHECK(snes_color_lut_set_vision(SNES_VISION_DEUTAN_FIX, 30) == 1);
  const int weak = dist2(map1(red), red);
  CHECK(snes_color_lut_set_vision(SNES_VISION_DEUTAN_FIX, 100) == 1);
  const int strong = dist2(map1(red), red);
  CHECK(strong > weak && weak > 0);

  /* Simulation: protan/deutan pull red and green together; tritan pulls blue
   * and green together. Strength does not apply. */
  CHECK(snes_color_lut_set_vision(SNES_VISION_PROTAN_SIM, 0) == 1);
  CHECK(dist2(map1(red), map1(yellow)) < dist2(red, yellow));
  CHECK(snes_color_lut_set_vision(SNES_VISION_DEUTAN_SIM, 0) == 1);
  CHECK(dist2(map1(red), map1(green)) < dist2(red, green));
  CHECK(snes_color_lut_set_vision(SNES_VISION_TRITAN_SIM, 0) == 1);
  CHECK(dist2(map1(blue), map1(green)) < dist2(blue, green));

  /* BGR555 path agrees with the pixel path (bit 15 kept). */
  CHECK(snes_color_lut_set_vision(SNES_VISION_PROTAN_FIX, 70) == 1);
  {
    const uint16_t c = 0x801f;   /* red, bit 15 set */
    const uint16_t m = snes_color_lut_map_bgr555(c);
    const uint32_t o = map1(red);
    CHECK((m & 0x8000) == 0x8000);
    CHECK((m & 31) == ch(o, 0) >> 3 && ((m >> 5) & 31) == ch(o, 1) >> 3 &&
          ((m >> 10) & 31) == ch(o, 2) >> 3);
  }

  /* Composes with a screen model, and the model alone is unchanged by a
   * filter that was turned off. */
  CHECK(snes_color_lut_set_vision(SNES_VISION_NONE, 70) == 0);
  CHECK(snes_color_lut_setup_kind(SNES_SCREEN_CRT) == 1);
  const uint32_t crt_red = map1(red);
  CHECK(snes_color_lut_set_vision(SNES_VISION_PROTAN_FIX, 70) == 1);
  CHECK(map1(red) != crt_red);
  CHECK(snes_color_lut_set_vision(SNES_VISION_NONE, 70) == 1);   /* CRT still on */
  CHECK(map1(red) == crt_red);
  CHECK(snes_color_lut_setup_kind(SNES_SCREEN_RAW) == 0);
  CHECK(snes_color_lut_active() == 0);

  if (failures) { fprintf(stderr, "color_lut_test: %d failure(s)\n", failures); return 1; }
  printf("color_lut_test: ok\n");
  return 0;
}
