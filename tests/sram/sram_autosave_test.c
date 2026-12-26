/* A battery save that cannot be written is tried again (desktop/sram_autosave.c). */
#include "common_rtl.h"
#include "desktop/sram_autosave.h"
#include "desktop/sram_watch.h"
#include "sdl_compat.h"
#include "recomp_persistence/atomic_file.h"
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define SAVE "sram_autosave_test.srm"
/* Not assert(): on Windows a failure would open a message box. */
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
uint8 *g_sram;
int g_sram_size;
static int s_messages, s_writes;
void RtlSetSramFileHook(void (*hook)(void)) { (void)hook; }
uint64_t RtlStateLoadCount(void) { return 0; }
void RtlEnsureSaveDir(void) {}
void RtlSramFilePath(char *buf, size_t size) { snprintf(buf, size, "%s", SAVE); }
int RtlWriteSramImage(const char *path, const uint8 *bytes, size_t size) {
  ++s_writes;
  return recomp_atomic_file_store(path, bytes, size);
}
void snes_osd_push(const char *text, int ms) { (void)text; (void)ms; ++s_messages; }

/* Runs the looks; the pause lets the worker finish in between. */
static void looks(int count) {
  for (int i = 0; i < count; ++i) {
    for (int f = 0; f < kSramWatchFrames; ++f) SnesHostSramAutosaveFrame(NULL);
    SDL_Delay(3);
  }
}

static int on_disk(void) {
  FILE *f = fopen(SAVE, "rb");
  const int first = f ? fgetc(f) : -1;
  if (f) fclose(f);
  return first;
}

int main(void) {
  uint8 memory[8] = {0};
  g_sram = memory;
  g_sram_size = sizeof(memory);
  remove(SAVE);
  CHECK(recomp_atomic_file_store(SAVE, memory, sizeof(memory)));
  SnesHostSramAutosaveStart();

  /* Another program holds the file while the game saves, then lets go. */
#ifdef _WIN32
  HANDLE lock = CreateFileA(SAVE, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
  CHECK(lock != INVALID_HANDLE_VALUE);
#else
  CHECK(remove(SAVE) == 0 && mkdir(SAVE, 0700) == 0);
#endif
  memory[0] = 7;
  looks(kSramWatchSettle + 3 * kSramWatchRetry);
  CHECK(s_writes >= 2 && s_messages == 1);
#ifdef _WIN32
  CloseHandle(lock);
#else
  CHECK(rmdir(SAVE) == 0);
#endif
  looks(2 * kSramWatchRetry);
  CHECK(on_disk() == 7);       /* without a new save and without a clean exit */
  CHECK(s_messages == 2);

  const int writes = s_writes;  /* and then it is left alone */
  looks(2 * kSramWatchLimit);
  CHECK(s_writes == writes);
  SnesHostSramAutosaveStop();
  remove(SAVE);
  puts("battery save: a failed write is tried again until it works");
  return 0;
}
