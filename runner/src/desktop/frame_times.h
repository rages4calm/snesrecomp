#pragma once
/*
 * frame_times.h -- where each shown frame's time went ([General] FrameTimePanel).
 *
 * The host's stage timers (ProfileStart / ProfileEnd in host_main.c) add into
 * the frame in progress; each completed present closes it. Averages, the 95th
 * percentile and the longest are kept for the last RECENT frames (the panel)
 * and for the whole session (the lines written at exit). The session keeps a
 * histogram, not the samples, so its size does not grow; its p95 is exact to
 * one bin (0.1 ms).
 *
 * No clock and no SDL here: tests/host/frame_times_test.c.
 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
  kSnesFrameTime_Guest,    /* running the game (and run-ahead) */
  kSnesFrameTime_Draw,     /* raster and composition */
  kSnesFrameTime_Present,  /* upload, swap and the wait for the display */
  kSnesFrameTime_Wait,     /* the host's own pacing wait */
  kSnesFrameTime_Frame,    /* from one present to the next */
  kSnesFrameTime_Count,
  kSnesFrameTimes_Recent = 240,
  kSnesFrameTimes_Bins = 1000,   /* 0.1 ms each; the last takes the rest */
};

typedef struct SnesFrameTimes {
  double open[kSnesFrameTime_Count];   /* the frame in progress, s */
  double last_present;                 /* 0 none */
  float recent[kSnesFrameTime_Count][kSnesFrameTimes_Recent];
  uint16_t recent_missed[kSnesFrameTimes_Recent];
  unsigned recent_count, recent_head;
  uint32_t bins[kSnesFrameTime_Count][kSnesFrameTimes_Bins];
  double sum[kSnesFrameTime_Count], maximum[kSnesFrameTime_Count];
  uint64_t frames, missed;
} SnesFrameTimes;

typedef struct SnesFrameTimeStats { double mean, p95, maximum; } SnesFrameTimeStats;

static inline const char *SnesFrameTimes_Name(int row) {
  static const char *const names[] = {"guest", "draw", "present", "wait", "frame"};
  return names[row];
}

static inline void SnesFrameTimes_Add(SnesFrameTimes *t, int row, double seconds) {
  if (seconds > 0) t->open[row] += seconds;
}

/* A present completed. `expected` is how long after the previous one it was
 * due, or 0 when nothing paces it (turbo, --unpaced): then nothing can be
 * missed. An interval of 1.5 times that or more missed vblanks (frame slots,
 * on a display that does not run at the game's rate). The first present, and
 * one after a gap of half a second (a menu, a pause), only starts the clock. */
static inline void SnesFrameTimes_Presented(SnesFrameTimes *t, double now, double expected) {
  const double interval = now - t->last_present;
  const bool counts = t->last_present > 0 && interval >= 0 && interval < 0.5;
  t->last_present = now;
  if (counts) {
    unsigned missed = 0;
    if (expected > 0 && interval >= 1.5 * expected)
      missed = (unsigned)(interval / expected + 0.5) - 1;
    t->open[kSnesFrameTime_Frame] = interval;
    for (int r = 0; r < kSnesFrameTime_Count; ++r) {
      const double s = t->open[r];
      const double bin = s * 10000;
      t->recent[r][t->recent_head] = (float)s;
      ++t->bins[r][bin < kSnesFrameTimes_Bins - 1 ? (int)bin : kSnesFrameTimes_Bins - 1];
      t->sum[r] += s;
      if (s > t->maximum[r]) t->maximum[r] = s;
    }
    t->recent_missed[t->recent_head] = (uint16_t)missed;
    t->recent_head = (t->recent_head + 1) % kSnesFrameTimes_Recent;
    if (t->recent_count < kSnesFrameTimes_Recent) ++t->recent_count;
    t->missed += missed;
    ++t->frames;
  }
  memset(t->open, 0, sizeof(t->open));
}

/* The value 95% of `n` samples do not exceed: rank ceil(0.95 n), from 1. */
static inline uint64_t SnesFrameTimes_P95Rank(uint64_t n) { return n - n / 20; }

static inline SnesFrameTimeStats SnesFrameTimes_Session(const SnesFrameTimes *t, int row) {
  SnesFrameTimeStats s = {0};
  if (!t->frames) return s;
  uint64_t rank = SnesFrameTimes_P95Rank(t->frames), seen = 0;
  int bin = 0;
  while (bin < kSnesFrameTimes_Bins - 1 && (seen += t->bins[row][bin]) < rank) ++bin;
  s.mean = t->sum[row] / (double)t->frames;
  s.maximum = t->maximum[row];
  s.p95 = bin == kSnesFrameTimes_Bins - 1 ? s.maximum : fmin(s.maximum, (bin + 1) / 10000.0);
  return s;
}

static inline SnesFrameTimeStats SnesFrameTimes_Recent(const SnesFrameTimes *t, int row) {
  SnesFrameTimeStats s = {0};
  const unsigned n = t->recent_count;
  if (!n) return s;
  /* Only the top twentieth is needed: keep the largest values, sorted. */
  float top[kSnesFrameTimes_Recent / 20 + 1];
  const unsigned want = n - (unsigned)SnesFrameTimes_P95Rank(n) + 1;
  unsigned have = 0;
  for (unsigned i = 0; i < n; ++i) {
    const float v = t->recent[row][i];
    s.mean += v;
    if (have == want && v <= top[have - 1]) continue;
    unsigned j = have < want ? have++ : have - 1;
    for (; j > 0 && top[j - 1] < v; --j) top[j] = top[j - 1];
    top[j] = v;
  }
  s.mean /= n;
  s.maximum = top[0];
  s.p95 = top[want - 1];
  return s;
}

/* The panel's text, one row a line, 22 characters wide at most (a 256-dot
 * picture holds 31). */
static inline void SnesFrameTimes_Panel(const SnesFrameTimes *t, char *out, size_t size) {
  size_t used = (size_t)snprintf(out, size, "MS       AVG  P95  MAX");
  static const char *const labels[] = {"GUEST", "DRAW", "PRESENT", "WAIT", "FRAME"};
  for (int r = 0; r < kSnesFrameTime_Count && used < size; ++r) {
    const SnesFrameTimeStats s = SnesFrameTimes_Recent(t, r);
    const double ms[] = {s.mean * 1000, s.p95 * 1000, s.maximum * 1000};
    used += (size_t)snprintf(out + used, size - used, "\n%-7s", labels[r]);
    for (int i = 0; i < 3 && used < size; ++i)
      used += (size_t)snprintf(out + used, size - used, "%5.*f", ms[i] < 99.95 ? 1 : 0, ms[i]);
  }
  unsigned recent = 0;
  for (unsigned i = 0; i < t->recent_count; ++i) recent += t->recent_missed[i];
  if (used < size)
    snprintf(out + used, size - used, "\nMISSED%5u ALL%7u", recent > 99999 ? 99999 : recent,
             t->missed > 999999 ? 999999u : (unsigned)t->missed);
}
