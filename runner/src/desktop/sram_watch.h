#ifndef SNESRECOMP_SRAM_WATCH_H
#define SNESRECOMP_SRAM_WATCH_H

/* Decides when battery memory is worth writing to disk while the game runs.
 * No I/O and no globals: sram_autosave.c owns the file.
 *
 * A save is written once the memory has stopped changing for kSramWatchSettle
 * looks, so a half-made save is not caught in between. A cartridge that also
 * works in this memory (Super FX, many SA-1 games) never stops changing; it is
 * written every kSramWatchLimit looks instead, which is what bounds the loss. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
  kSramWatchFrames = 10,   /* frames between two looks */
  kSramWatchSettle = 6,    /* about one second */
  kSramWatchLimit = 180,   /* about thirty seconds */
  kSramWatchRetry = 30,    /* about five seconds */
};

typedef struct SramWatch {
  uint8_t *seen;           /* at the last look */
  uint8_t *kept;           /* as last written, read or loaded */
  size_t size;             /* 0: nothing to watch */
  int still, pending;
} SramWatch;

static inline void sram_watch_free(SramWatch *w) {
  free(w->seen);
  free(w->kept);
  memset(w, 0, sizeof(*w));
}

/* What is in memory now needs no write of its own. */
static inline void sram_watch_rebase(SramWatch *w, const uint8_t *now, size_t size) {
  if (!now) size = 0;
  if (size != w->size) {
    sram_watch_free(w);
    if (!size) return;
    w->seen = malloc(size);
    w->kept = malloc(size);
    if (!w->seen || !w->kept) { sram_watch_free(w); return; }
    w->size = size;
  }
  if (!size) return;
  memcpy(w->seen, now, size);
  memcpy(w->kept, now, size);
  w->still = w->pending = 0;
}

/* One look. Returns 1 when `seen` should be written; the caller then reports
 * the result with sram_watch_kept or sram_watch_failed before it looks again,
 * or reports nothing and is asked again after the next limit. */
static inline int sram_watch_look(SramWatch *w, const uint8_t *now) {
  if (!w->size) return 0;
  if (memcmp(w->seen, now, w->size) != 0) {
    memcpy(w->seen, now, w->size);
    w->still = 0;
  } else if (w->still < kSramWatchSettle) {
    ++w->still;
  }
  if (memcmp(w->kept, now, w->size) == 0) { w->pending = 0; return 0; }
  ++w->pending;
  if (w->still == kSramWatchSettle) {
    w->still = kSramWatchSettle + 1;   /* asked once per quiet spell */
    w->pending = 0;
    return 1;
  }
  if (w->pending < kSramWatchLimit) return 0;
  w->pending = 0;
  return 1;
}

static inline void sram_watch_kept(SramWatch *w) {
  if (w->size) memcpy(w->kept, w->seen, w->size);
}

/* The write did not reach the disk: ask again soon, also if nothing changes. */
static inline void sram_watch_failed(SramWatch *w) {
  w->pending = kSramWatchLimit - kSramWatchRetry;
}

#endif
