#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct SnesDesktopPresentSurface {
  const uint32_t *pixels;
  size_t pitch;
  int width, height;
} SnesDesktopPresentSurface;
typedef struct SnesViewRect { int x, y, width, height; } SnesViewRect;
typedef struct SnesSurfaceView {
  SnesDesktopPresentSurface surface;
  SnesViewRect source, destination;
} SnesSurfaceView;
/* Ordered opaque views, with black outside their rectangles. No guest state. */
const uint32_t *SnesFrameViewsCompose(int width, int height,
    const SnesSurfaceView *views, unsigned count);
void SnesFrameViewsReset(void);

/* SnesSecondaryView.flags (docs/TITLE_UI_HOOKS.md). Zero is the original
 * behaviour: the new window is arranged beside the main one, and views are
 * presented only with a completed game frame. */
enum {
  /* Open the window where the OS puts it, at initial_width x initial_height;
   * never move or resize the main window. Read when the window is created. */
  kSnesSecondaryView_NoArrange = 1u << 0,
  /* Keep presenting while the guest is held: a host panel (settings, save
   * states, rewind, a title panel) is open, the game is paused, a Lua script
   * pauses it, or the presentation history holds an older picture. The field
   * is then the last completed frame. Only a window that already exists. */
  kSnesSecondaryView_PresentFrozen = 1u << 1,
};
union SDL_Event;
typedef struct SnesSecondaryView {
  const char *title;
  int initial_width, initial_height;
  SnesSurfaceView view;
  unsigned flags;   /* kSnesSecondaryView_* */
  /* Keyboard, text, mouse and window events whose window is this view's go
   * here instead of the game's input handling (HandleInput, handle_event,
   * key bindings). Presses, motion, wheel and text are consumed; a key or
   * button release is also passed on afterwards, so nothing pressed in the
   * main window sticks. Window events are passed on too. NULL: the original
   * routing (the view's key presses reach the game's hotkeys and pads). */
  void (*handle_event)(unsigned index, const union SDL_Event *event);
} SnesSecondaryView;
/* Called first with drawable size 0 to query whether a window is wanted, then
 * with its real drawable size. A zero result removes that view. */
typedef int SnesSecondaryViewCallback(const uint8_t *field, int width, int height,
    unsigned index, int drawable_width, int drawable_height, SnesSecondaryView *out);
