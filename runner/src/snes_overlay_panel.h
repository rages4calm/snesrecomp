#ifndef SNES_OVERLAY_PANEL_H
#define SNES_OVERLAY_PANEL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Title-registered modal panels (docs/TITLE_UI_HOOKS.md).
 *
 * A title's own full-screen panel over the frozen game -- a field guide, a
 * help page, a map -- run by the desktop host exactly like its settings
 * menu: the guest is frozen (no frame runs, the game's draw is never
 * called), the audio device pauses (or keeps playing host streams, see
 * keep_audio), buttons held when the panel closes are masked from the guest
 * until released, and a netplay session refuses to open it. The title owns
 * the pixels and the input handling; the host owns the loop.
 *
 * NOTHING here touches guest state. Write RAM from a panel only where the
 * game itself would, and expect the frame after the panel closes to be the
 * frame that was due when it opened.
 *
 * Register from on_machine_ready (or earlier). The descriptor is copied;
 * its strings are not, so keep them alive.
 */

/* What a mouse event was. */
enum {
  kSnesOverlayMouse_Move = 0,
  kSnesOverlayMouse_Down = 1,
  kSnesOverlayMouse_Up = 2,
  kSnesOverlayMouse_Wheel = 3,
};

typedef struct SnesOverlayMouse {
  int event;              /* kSnesOverlayMouse_* */
  /* Panel pixels (0..w-1, 0..h-1 of the image the panel last returned),
   * valid when `inside` is nonzero. */
  int inside;
  int x, y;
  /* The logical field pixel under the pointer, as
   * snesrecomp_desktop_pointer_to_field answers it; -1, -1 over the bars. */
  int field_x, field_y;
  int button;             /* Down/Up: 1 left, 2 middle, 3 right, 4, 5 */
  uint32_t buttons;       /* held after this event: bit (button - 1) */
  int clicks;             /* Down: 1 single, 2 double click, ... */
  int wheel_x, wheel_y;   /* Wheel: whole steps; +y is away from the user */
} SnesOverlayMouse;

typedef struct SnesOverlayPanel {
  const char *name;       /* breadcrumbs and the PPM dump log line */
  /* Asked once per main-loop iteration while no panel is up. Nonzero: open
   * the panel now (edge-detect the title's own hotkey here). NULL: the panel
   * opens only through snes_overlay_panel_open(). */
  int (*open_requested)(void);
  /* Asked on every pump while the panel is up; zero closes it. NULL: open
   * until snes_overlay_panel_close() or the host closes it. */
  int (*is_open)(void);
  /* Runs once every time the panel leaves the screen, whatever closed it
   * (is_open, snes_overlay_panel_close, quit), and when the host refuses a
   * request to open it (netplay, another panel up). NULL: nothing runs. */
  void (*close)(void);
  /* Pad: the player 1 input word (SNES_PAD_* of snes_overlay_draw.h) and a
   * millisecond tick, once per pump, like snes_settings_menu_poll_nav. The
   * title edge-detects and repeats (SNES_OVL_REPEAT_DELAY / _RATE). */
  void (*poll_nav)(uint32_t pad, uint32_t ticks_ms);
  /* Keyboard: an SDL keycode and its repeat flag, for keys that are not
   * player 1's pad buttons (those arrive in poll_nav's word). Escape and
   * Backspace arrive here: close the panel on them. */
  void (*handle_key)(int key, int repeat);
  /* Mouse over the window: motion, buttons and wheel, mapped onto the panel
   * image. NULL: mouse events are dropped, as the host's own panels do. */
  void (*handle_mouse)(const SnesOverlayMouse *mouse);
  /* The panel's pixels: ARGB8888, straight alpha, `w` pixels a row.
   * Authored at twice the logical field (512x448 over 256x224) it lands 1:1;
   * any other size is fitted and centred. Return 0 for nothing this pump
   * (the frozen game shows alone). Required. */
  int (*image)(const uint32_t **pixels, int *w, int *h);
  /* Like SnesDesktopHostGame.settings_menu_audio, for this panel: asked
   * when it opens and on every pump; nonzero keeps the audio device running
   * for host streams only (mod_audio.h). NULL: the device pauses. */
  int (*keep_audio)(void);
  /* Nonzero: on the OpenGL presenter the panel is drawn after the shader
   * chain (docs/TITLE_UI_HOOKS.md, "Panels after the shader"). */
  int after_shader;
  /* Runs each time the panel comes on screen, before its first image. */
  void (*begin)(void);
  /* Typed text, UTF-8, a few bytes at a time. Setting it makes the keyboard
   * a typewriter while the panel is up: letters arrive here, every key
   * arrives in handle_key, and none of them counts as a pad button. */
  void (*handle_text)(const char *utf8);
} SnesOverlayPanel;

#define SNES_OVERLAY_PANEL_MAX 16

/* Copies the descriptor; returns its id (0, 1, ...), or -1 when `image` is
 * missing or SNES_OVERLAY_PANEL_MAX panels are registered. */
int snes_overlay_panel_register(const SnesOverlayPanel *panel);
int snes_overlay_panel_count(void);
/* Forget every panel (tests, a title tearing down). */
void snes_overlay_panel_clear(void);

/* Ask for panel `id` to open at the next main-loop iteration (from a
 * settings-menu action, a title hotkey handled elsewhere). */
void snes_overlay_panel_open(int id);
/* Close panel `id` at the next pump (from inside its own callbacks too). */
void snes_overlay_panel_close(int id);
/* The id of the panel on screen, or -1. */
int snes_overlay_panel_active(void);
/* A panel was asked for and is not open yet: a paused host must go on to it. */
int snes_overlay_panel_pending(void);

/* ---- host side (desktop host_main.c, tests) ---------------------------- */

/* The panel to open now, or -1: a pending snes_overlay_panel_open first,
 * else the first panel whose open_requested() answers nonzero. Every
 * panel's open_requested runs at most once per call. */
int snes_overlay_panel_take_request(void);
/* The host runs panel `id` now / refuses it (close() runs). */
void snes_overlay_panel_begin(int id);
void snes_overlay_panel_refuse(int id);
/* While the active panel stays up: begun, not closed, is_open() nonzero. */
int snes_overlay_panel_is_up(void);
/* The panel left the screen: close() runs once, nothing is active. */
void snes_overlay_panel_end(void);
/* The active panel's descriptor, or NULL. */
const SnesOverlayPanel *snes_overlay_panel_current(void);

/* Panel image to panel pixels: the rectangle the image was fitted into
 * (destination pixels) and a point in the same destination space. Returns
 * 1 and writes x, y when the point is inside. Pure; tested. */
int snes_overlay_panel_map_point(int rx, int ry, int rw, int rh,
                                 int panel_w, int panel_h,
                                 int px, int py, int *x, int *y);

#ifdef __cplusplus
}
#endif

#endif /* SNES_OVERLAY_PANEL_H */
