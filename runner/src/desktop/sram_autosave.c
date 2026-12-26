#include "sram_autosave.h"

#include "common_rtl.h"
#include "sdl_compat.h"
#include "snes_osd.h"
#include "sram_watch.h"

#include <stdio.h>

#if SNESRECOMP_SDL3
typedef SDL_AtomicInt SaveAtomic;
#define SaveSet SDL_SetAtomicInt
#define SaveGet SDL_GetAtomicInt
#else
typedef SDL_atomic_t SaveAtomic;
#define SaveSet SDL_AtomicSet
#define SaveGet SDL_AtomicGet
#endif

static SramWatch s_watch;
static bool s_started;
static int s_frames;
static uint64_t s_state_loads;
static char s_path[RTL_SAVE_PATH_MAX];

/* The write in progress: an own copy of the bytes and of the path, so the game
 * and the save folder can change under it. */
static SDL_Thread *s_thread;
static uint8_t *s_image;
static size_t s_image_size;
static char s_image_path[RTL_SAVE_PATH_MAX];
static SaveAtomic s_done;
static bool s_failing;   /* the last write failed */

static int SaveThread(void *unused) {
  (void)unused;
  const int ok = RtlWriteSramImage(s_image_path, s_image, s_image_size);
  SaveSet(&s_done, 1);
  return ok;
}

static void SaveFinished(int ok) {
  free(s_image);
  s_image = NULL;
  if (ok) sram_watch_kept(&s_watch);
  else sram_watch_failed(&s_watch);
  /* Said once, not at every retry, and again when it is on the disk. */
  if (!ok != s_failing)
    snes_osd_push(ok ? "The save is on the disk now"
                     : "The save could not be written to disk, trying again", 6000);
  s_failing = !ok;
}

static void JoinSave(void) {
  if (!s_thread) return;
  int ok = 0;
  SDL_WaitThread(s_thread, &ok);
  s_thread = NULL;
  SaveFinished(ok);
}

static void Rebase(void) {
  s_frames = 0;
  s_state_loads = RtlStateLoadCount();
  RtlSramFilePath(s_path, sizeof(s_path));
  sram_watch_rebase(&s_watch, g_sram, g_sram_size > 0 ? (size_t)g_sram_size : 0);
}

/* Someone else reads or writes the save file: a title's own save code, a
 * content switch, netplay. Never two writers on one file. */
static void OtherSramAccess(void) {
  JoinSave();
  Rebase();
}

void SnesHostSramAutosaveStart(void) {
  s_started = true;
  Rebase();
  RtlSetSramFileHook(OtherSramAccess);
}

static void StartSave(void) {
  s_image_size = s_watch.size;
  s_image = malloc(s_image_size);
  if (!s_image) { sram_watch_failed(&s_watch); return; }
  memcpy(s_image, s_watch.seen, s_image_size);
  memcpy(s_image_path, s_path, sizeof(s_image_path));
  RtlEnsureSaveDir();
  SaveSet(&s_done, 0);
  s_thread = SDL_CreateThread(SaveThread, "battery-save", NULL);
  if (!s_thread) SaveFinished(SaveThread(NULL));   /* no worker: write here */
}

void SnesHostSramAutosaveFrame(int (*allowed)(void)) {
  if (!s_started) return;
  if (s_thread && SaveGet(&s_done)) JoinSave();
  /* A loaded state brings its own copy of the save. That is no save the player
   * made, so it does not replace the file until the game saves again or exits. */
  if (RtlStateLoadCount() != s_state_loads) { Rebase(); return; }
  if (++s_frames < kSramWatchFrames) return;
  s_frames = 0;
  char path[RTL_SAVE_PATH_MAX];
  RtlSramFilePath(path, sizeof(path));
  if ((size_t)(g_sram_size > 0 ? g_sram_size : 0) != s_watch.size || !g_sram ||
      strcmp(path, s_path) != 0) {
    Rebase();   /* another cartridge or save folder */
    return;
  }
  if (s_thread) return;   /* a very slow disk: look again when it is done */
  if (!sram_watch_look(&s_watch, g_sram)) return;
  if (!s_path[0] || (allowed && !allowed())) return;
  StartSave();
}

void SnesHostSramAutosaveStop(void) {
  if (!s_started) return;
  RtlSetSramFileHook(NULL);
  JoinSave();
  sram_watch_free(&s_watch);
  s_started = s_failing = false;
}
