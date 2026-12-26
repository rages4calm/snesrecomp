#ifndef SNES_CONTROLS_PANEL_H
#define SNES_CONTROLS_PANEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The Controls page of the in-game settings menu (docs/SETTINGS_MENU.md,
 * "Controls"): every key and controller button of player 1, changed inside the
 * game. A player who starts a port without its launcher has no other place to
 * do it, so the desktop host adds the page to every title with a settings
 * menu. A title fills this in (SnesDesktopHostGame.controls) only to name its
 * buttons, give its own actions a default, or leave the page out; every member
 * is optional. */
typedef struct SnesControlsTitle {
  int off;                              /* no page and no start message */
  int no_start_message;                 /* the page, without the first starts' message */
  /* The game's names for the buttons, "A (confirm)", in the order of
   * keybinds.ini: A B X Y L R Start Select Up Down Left Right. NULL, or a NULL
   * entry: the button's own name. */
  const char *const *button_labels;
  /* What "Everything back to default" gives each of input_action_labels: an
   * SDL scancode, and a pad binding as config.ini [Controller] ActionNPad has
   * it (host_pad_binding.h). 0 is none. */
  struct { int key, pad; } action_default[3];
  /* The same for [Controller] SaveStateMenuPad, with
   * editable_state_menu_controller. 0: the engine's own, both sticks pressed. */
  int state_pad_default;
  /* A key the title keeps itself for one of its actions, in a file of its own.
   * own_key: that key now (an SDL keycode), 0 for none. set_own_key: the
   * action gets this key, 0 to take it away; 1 when the title keeps it itself,
   * and ActionNKey is then 0; 0 when it is one for ActionNKey, and the title
   * then forgets its own. Give both or neither. */
  int (*own_key)(int action);
  int (*set_own_key)(int action, int sdl_keycode);
  /* A key the title reads itself, outside every map: what it does ("opens the
   * Field Guide"), and the page refuses it. NULL: free. */
  const char *(*key_taken)(int sdl_keycode);
  /* Which entry of [GamepadMap] Controls (Up Down Left Right Select Start A B
   * X Y L R) really is button `slot`, for a title that lays its own exchange
   * of two buttons over the map. NULL: itself. */
  int (*pad_slot)(int slot);
  /* Replaces the host's own reading of [GamepadMap] after a change, for that
   * same title. NULL: ConfigReloadGamepadMap. */
  void (*reload_pad)(void);
  void (*changed)(void);                /* after any change (touch labels, ...) */
  void (*on_reset)(void);               /* "Everything back to default", last */
} SnesControlsTitle;

/* What the host knows and the page has to. */
typedef struct SnesControlsHost {
  const SnesControlsTitle *title;       /* NULL: all defaults */
  const char *const *action_labels;     /* SnesDesktopHostGame.input_action_labels */
  int action_count;
  int state_pad_editable;               /* .editable_state_menu_controller */
  int launcher_pair;                    /* .in_game_launcher: Select+L3 */
  int report;                           /* "Report a problem" is there */
} SnesControlsHost;

/* Registers the panel; its id for snes_overlay_panel_open, or -1. */
int snes_controls_panel_register(const SnesControlsHost *host);
/* "Esc or Select+L: settings and controls. Tab: fast-forward", with the keys
 * the player really has. Empty when nothing opens the settings. */
void snes_controls_panel_hint(char *out, size_t cap);
/* The page is on screen (a title's touch buttons change with it). */
bool snes_controls_panel_is_open(void);

/* For tests and a title's own checks. Rows are listed from 0; a row that is
 * not a binding ("Everything back to default", "Close") has empty texts. */
int snes_controls_panel_rows(void);
const char *snes_controls_panel_row(int row, char *key, size_t key_cap, char *pad, size_t pad_cap);
const char *snes_controls_panel_note(void);

#ifdef __cplusplus
}
#endif

#endif
