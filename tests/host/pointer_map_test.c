/* Window-to-field pointer mapping (runner/src/desktop/pointer_map.h). */
#include "pointer_map.h"

#include <stdio.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { \
  fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static int map(const SnesPresentedViewport *v, int ww, int wh, float x, float y,
               int fw, int fh, int *fx, int *fy) {
  *fx = -7; *fy = -7;
  return SnesPointerMapToField(v, ww, wh, x, y, fw, fh, fx, fy);
}

int main(void) {
  int fx, fy;
  /* 1024x768 window, 4:3 picture filling it: 256x224 field. */
  SnesPresentedViewport full = {1, 1024, 768, 0, 0, 1024, 768};
  CHECK(map(&full, 1024, 768, 0, 0, 256, 224, &fx, &fy) == 1 && fx == 0 && fy == 0);
  CHECK(map(&full, 1024, 768, 1023.9f, 767.9f, 256, 224, &fx, &fy) == 1 &&
        fx == 255 && fy == 223);
  CHECK(map(&full, 1024, 768, 512, 384, 256, 224, &fx, &fy) == 1 && fx == 128 && fy == 112);
  CHECK(map(&full, 1024, 768, 1024, 10, 256, 224, &fx, &fy) == 0 && fx == -7 && fy == -7);
  CHECK(map(&full, 1024, 768, -1, 10, 256, 224, &fx, &fy) == 0);

  /* Pillarboxed: 1920x1080 drawable, 1440x1080 picture at x=240. */
  SnesPresentedViewport pillar = {1, 1920, 1080, 240, 0, 1440, 1080};
  CHECK(map(&pillar, 1920, 1080, 239, 500, 256, 224, &fx, &fy) == 0);   /* left bar */
  CHECK(map(&pillar, 1920, 1080, 1680, 500, 256, 224, &fx, &fy) == 0);  /* right bar */
  CHECK(map(&pillar, 1920, 1080, 240, 0, 256, 224, &fx, &fy) == 1 && fx == 0 && fy == 0);
  CHECK(map(&pillar, 1920, 1080, 960, 540, 256, 224, &fx, &fy) == 1 && fx == 128 && fy == 112);

  /* High DPI: window points are half the drawable pixels. */
  SnesPresentedViewport retina = {1, 2048, 1536, 0, 0, 2048, 1536};
  CHECK(map(&retina, 1024, 768, 512, 384, 256, 224, &fx, &fy) == 1 && fx == 128 && fy == 112);

  /* Widescreen field: 342 logical columns in the same rectangle. */
  SnesPresentedViewport wide = {1, 1920, 1080, 0, 0, 1920, 1080};
  CHECK(map(&wide, 1920, 1080, 0, 0, 342, 224, &fx, &fy) == 1 && fx == 0);
  CHECK(map(&wide, 1920, 1080, 1919.5f, 0, 342, 224, &fx, &fy) == 1 && fx == 341);
  CHECK(map(&wide, 1920, 1080, 960, 0, 342, 224, &fx, &fy) == 1 && fx == 171);

  /* Letterboxed with an odd remainder: y offset honoured. */
  SnesPresentedViewport letter = {1, 800, 900, 0, 150, 800, 600};
  CHECK(map(&letter, 800, 900, 400, 149, 256, 224, &fx, &fy) == 0);
  CHECK(map(&letter, 800, 900, 400, 150, 256, 224, &fx, &fy) == 1 && fy == 0);
  CHECK(map(&letter, 800, 900, 400, 749.9f, 256, 224, &fx, &fy) == 1 && fy == 223);
  CHECK(map(&letter, 800, 900, 400, 750, 256, 224, &fx, &fy) == 0);

  /* Nothing presented yet, degenerate sizes, NaN, NULL outputs. */
  SnesPresentedViewport none = {0};
  CHECK(map(&none, 800, 600, 1, 1, 256, 224, &fx, &fy) == 0);
  CHECK(SnesPointerMapToField(NULL, 800, 600, 1, 1, 256, 224, &fx, &fy) == 0);
  CHECK(map(&full, 0, 768, 1, 1, 256, 224, &fx, &fy) == 0);
  CHECK(map(&full, 1024, 768, 1, 1, 0, 224, &fx, &fy) == 0);
  {
    volatile float zero = 0.0f;
    CHECK(map(&full, 1024, 768, zero / zero, 1, 256, 224, &fx, &fy) == 0);
  }
  CHECK(SnesPointerMapToField(&full, 1024, 768, 5, 5, 256, 224, NULL, NULL) == 1);

  if (failures) { fprintf(stderr, "pointer_map_test: %d failure(s)\n", failures); return 1; }
  printf("pointer_map_test: ok\n");
  return 0;
}
