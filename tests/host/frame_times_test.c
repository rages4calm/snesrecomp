/* frame_times_test.c -- the frame-time panel's numbers (runner/src/desktop/
 * frame_times.h), from made-up frames: no clock, no window. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "frame_times.h"

static bool near(double a, double b, double by) { return fabs(a - b) <= by; }

int main(void) {
  static SnesFrameTimes t;
  const double p = 1.0 / 60;
  char text[256];

  /* Nothing shown yet: zeros, not a division by zero. */
  assert(SnesFrameTimes_Session(&t, 0).p95 == 0 && SnesFrameTimes_Recent(&t, 0).mean == 0);
  SnesFrameTimes_Panel(&t, text, sizeof(text));
  assert(strstr(text, "GUEST"));

  /* 1000 frames; one in ten spends 8 ms in the game instead of 3. */
  double now = 5;
  SnesFrameTimes_Presented(&t, now, p);
  assert(t.frames == 0);                       /* the first only starts the clock */
  for (int i = 0; i < 1000; ++i) {
    double guest = i % 10 == 9 ? 0.0081 : 0.0031;
    SnesFrameTimes_Add(&t, kSnesFrameTime_Guest, guest / 2);
    SnesFrameTimes_Add(&t, kSnesFrameTime_Guest, guest / 2);   /* a stage timed in parts */
    SnesFrameTimes_Add(&t, kSnesFrameTime_Draw, 0.001);
    now += p;
    SnesFrameTimes_Presented(&t, now, p);
  }
  for (int recent = 0; recent < 2; ++recent) {
    SnesFrameTimeStats g = recent ? SnesFrameTimes_Recent(&t, kSnesFrameTime_Guest)
                                  : SnesFrameTimes_Session(&t, kSnesFrameTime_Guest);
    assert(near(g.mean, 0.0036, 1e-6) && near(g.p95, 0.0081, 0.0001) && near(g.maximum, 0.0081, 1e-6));
    SnesFrameTimeStats f = recent ? SnesFrameTimes_Recent(&t, kSnesFrameTime_Frame)
                                  : SnesFrameTimes_Session(&t, kSnesFrameTime_Frame);
    assert(near(f.mean, p, 1e-6) && near(f.p95, p, 0.0001));
  }
  assert(t.frames == 1000 && t.missed == 0);

  /* p95 leaves out fewer than one frame in twenty. */
  static SnesFrameTimes few;
  now = 1;
  SnesFrameTimes_Presented(&few, now, 0);
  for (int i = 1; i <= 100; ++i) {
    SnesFrameTimes_Add(&few, kSnesFrameTime_Wait, i * 0.0001);
    SnesFrameTimes_Presented(&few, now += p, 0);
  }
  assert(near(SnesFrameTimes_Recent(&few, kSnesFrameTime_Wait).p95, 0.0095, 1e-6));
  assert(near(SnesFrameTimes_Session(&few, kSnesFrameTime_Wait).p95, 0.0095, 0.00011));

  /* Missed vblanks: a frame two and one three refreshes long are 1 + 2. A lag
   * frame that was due after two, an unpaced one and a menu's gap are none. */
  now = t.last_present;
  SnesFrameTimes_Presented(&t, now += 2 * p, p);
  SnesFrameTimes_Presented(&t, now += 3 * p, p);
  SnesFrameTimes_Presented(&t, now += 1.3 * p, p);
  SnesFrameTimes_Presented(&t, now += 2 * p, 2 * p);
  SnesFrameTimes_Presented(&t, now += 4 * p, 0);
  assert(t.missed == 3 && t.frames == 1005);
  SnesFrameTimes_Presented(&t, now += 2, p);
  assert(t.missed == 3 && t.frames == 1005);

  /* Longer than the histogram: counted, and p95 stays a real time. */
  static SnesFrameTimes slow;
  now = 1;
  SnesFrameTimes_Presented(&slow, now, p);
  for (int i = 0; i < 50; ++i) SnesFrameTimes_Presented(&slow, now += 0.2, p);
  assert(near(SnesFrameTimes_Session(&slow, kSnesFrameTime_Frame).p95, 0.2, 1e-9));

  SnesFrameTimes_Panel(&t, text, sizeof(text));
  puts(text);
  for (const char *line = text; line; ) {
    const char *end = strchr(line, '\n');
    assert((end ? (size_t)(end - line) : strlen(line)) <= 22);
    line = end ? end + 1 : NULL;
  }
  char tiny[20];
  SnesFrameTimes_Panel(&t, tiny, sizeof(tiny));   /* cut short, never overrun */
  assert(strlen(tiny) < sizeof(tiny));
  puts("frame_times: all checks passed");
  return 0;
}
