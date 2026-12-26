/* When the desktop host writes the battery save (desktop/sram_watch.h). */
#include "desktop/sram_watch.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  uint8_t memory[8] = {0};
  SramWatch w = {0};
  assert(!sram_watch_look(&w, memory));            /* nothing to watch */
  sram_watch_rebase(&w, memory, sizeof(memory));
  for (int i = 0; i < 500; ++i) assert(!sram_watch_look(&w, memory));   /* no change, no write */

  memory[0] = 1;                                   /* a save: one write, once it is quiet */
  for (int i = 0; i < kSramWatchSettle; ++i) assert(!sram_watch_look(&w, memory));
  assert(sram_watch_look(&w, memory));
  assert(w.seen[0] == 1);
  sram_watch_kept(&w);
  for (int i = 0; i < 500; ++i) assert(!sram_watch_look(&w, memory));

  memory[1] = 1;                                   /* still being written: wait */
  assert(!sram_watch_look(&w, memory));
  memory[2] = 1;
  for (int i = 0; i < kSramWatchSettle; ++i) assert(!sram_watch_look(&w, memory));
  assert(sram_watch_look(&w, memory));
  int asked = 0;                                   /* refused: asked again, not every look */
  for (int i = 0; i < 2 * kSramWatchLimit; ++i) asked += sram_watch_look(&w, memory);
  assert(asked == 2);
  sram_watch_kept(&w);

  memory[5] = 1;                                   /* failed: asked again soon, without a new change */
  while (!sram_watch_look(&w, memory)) {}
  for (int again = 0; again < 2; ++again) {
    sram_watch_failed(&w);
    for (int i = 1; i < kSramWatchRetry; ++i) assert(!sram_watch_look(&w, memory));
    assert(sram_watch_look(&w, memory));
  }
  sram_watch_kept(&w);
  for (int i = 0; i < 500; ++i) assert(!sram_watch_look(&w, memory));

  asked = 0;                                       /* working memory: every limit */
  for (int i = 0; i < 3 * kSramWatchLimit; ++i) {
    memory[3] = (uint8_t)(i + 1);
    if (sram_watch_look(&w, memory)) { ++asked; sram_watch_kept(&w); }
  }
  assert(asked == 3);

  memory[4] = 9;                                   /* a loaded state or a read file is no save */
  sram_watch_rebase(&w, memory, sizeof(memory));
  for (int i = 0; i < 500; ++i) assert(!sram_watch_look(&w, memory));
  sram_watch_rebase(&w, NULL, 0);
  assert(!w.size && !sram_watch_look(&w, memory));
  puts("battery save watch: settle, limit, refusal and rebase passed");
  return 0;
}
