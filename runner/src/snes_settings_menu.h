#ifndef SNES_SETTINGS_MENU_H
#define SNES_SETTINGS_MENU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * In-game settings: a full-screen panel over the frozen game, like the
 * save-state browser (snes_savestate_menu.h) and drawn the same way (a
 * software panel any presenter can show, pad or keyboard). Ported from the
 * Illusion of Gaia port's menu, with room for a help text under the list.
 *
 * The menu is a list of items registered at start-up: the host registers
 * its own (display, audio, achievements, system), a game adds its own
 * (snes_settings_menu_add from its on_machine_ready hook). Items read and
 * write through callbacks, so the menu holds no settings of its own.
 *
 * An item marked `restart` changes what the NEXT launch does, not this one.
 * Give it `running` (the value this session started with) and the row says
 * "NEXT LAUNCH" whenever the chosen value differs from what is running.
 *
 * Pages (sub-lists). Every item lives on a page; page 0 is the main list
 * and the default, so a menu built without pages is one flat list, as it
 * always was. Get a page id from snes_settings_menu_new_page(), add a
 * kSnesSetting_Page item with `target` = that id (A or Right opens it; its
 * label becomes the page title), and add the page's own items with `page` =
 * that id. B (or Escape, Backspace) goes back to the list that opened the
 * page, with its selection; on the main list B closes the menu, and the key
 * or gesture that opened the menu closes it from any page. Pages nest up to
 * 8 deep. The page
 * item's optional page_left(ud) runs when its page is left, by B, by
 * snes_settings_menu_back() or by the menu closing (a jukebox page stops its
 * song there). Items may be added to a page while it is shown.
 *
 * Host wiring, like the save-state browser: open it from a command
 * (snes_settings_menu_open), then while snes_settings_menu_is_open() run a
 * modal loop that calls poll_nav / handle_key and presents
 * snes_settings_menu_overlay_image().
 */

#define SNES_SETTINGS_W 512
#define SNES_SETTINGS_H 448

typedef enum {
  kSnesSetting_Header,   /* section title, not selectable */
  kSnesSetting_Info,     /* a line of text from value_text, not selectable */
  kSnesSetting_Toggle,   /* get/set 0 or 1; A or Left/Right flips */
  kSnesSetting_Choice,   /* get/set 0..count-1 over `choices` */
  kSnesSetting_Range,    /* get/set min..max by step (held: faster) */
  kSnesSetting_Action,   /* A runs action(); `confirm` asks for a second A */
  kSnesSetting_Page,     /* A or Right opens page `target` (a sub-list) */
} SnesSettingKind;

typedef struct SnesSettingItem {
  SnesSettingKind kind;
  const char *label;                  /* drawn in capitals (8x8 font) */
  int (*get)(void *ud);
  void (*set)(void *ud, int value);
  /* Optional text for the value (Range, Info); NULL: the number. */
  void (*value_text)(void *ud, int value, char *out, size_t cap);
  const char *const *choices;         /* Choice labels */
  int count;                          /* Choice: number of choices */
  int min, max, step;                 /* Range */
  void (*action)(void *ud);           /* Action */
  void *ud;
  int restart;                        /* applies on the next launch */
  int confirm;                        /* Action: press A twice */
  /* Optional, shown under the list while the item is selected. */
  const char *help;
  /* restart items: the value in effect this session (NULL: unknown). */
  int (*running)(void *ud);
  /* Drawn dimmed (still changeable): e.g. an option of a feature that is
   * off. NULL: never. */
  int (*dimmed)(void *ud);
  int indent;                         /* option rows under their feature */
  /* The page this item is listed on: 0 (the main list) or an id from
   * snes_settings_menu_new_page(). */
  int page;
  int target;                         /* Page: the page it opens */
  /* Page: runs when the page it opened is left (back, or the menu closes). */
  void (*page_left)(void *ud);
  /* Nonzero: while this row is selected and the menu's preview is on
   * (snes_settings_menu_set_preview), the menu shrinks to a strip at the
   * bottom so the picture above shows the change; the desktop host then
   * draws a before/after split over the frozen frame. Ignored otherwise. */
  int previewable;
} SnesSettingItem;

/* Items are copied (strings are not: keep them alive). */
int snes_settings_menu_add(const SnesSettingItem *item);
void snes_settings_menu_clear(void);
int snes_settings_menu_count(void);

void snes_settings_menu_open(void);
void snes_settings_menu_close(void);
int snes_settings_menu_is_open(void);
/* Set while open when any item changed: the host persists its settings. */
int snes_settings_menu_take_dirty(void);
/* The selected item's index (tests). */
int snes_settings_menu_selected(void);

/* A fresh page id (1, 2, ...) for kSnesSetting_Page.target and item.page.
 * Ids restart after snes_settings_menu_clear(). */
int snes_settings_menu_new_page(void);
/* The page shown: 0 for the main list. */
int snes_settings_menu_page(void);
/* Leave the page shown for the list that opened it (as B does); on the main
 * list this does nothing. For an Action item such as "Back". */
void snes_settings_menu_back(void);

/* Pad: Up/Down select, Left/Right change, A toggles/runs, B closes. */
void snes_settings_menu_poll_nav(uint32_t inputs, uint32_t ticks_ms);
/* Keyboard (SDL keycodes): arrows, Enter/Space, Escape/Backspace. A host
 * whose keyboard also drives the pad word must not pass the keys that are
 * pad controls here as well (they would act twice). */
void snes_settings_menu_handle_key(int key, int repeat);

int snes_settings_menu_overlay_image(const uint32_t **pixels, int *w, int *h);

/* Preview strip (docs/SETTINGS_MENU.md, "Previewable rows"). Off by default,
 * so a menu looks as it always did. On: while a `previewable` row is
 * selected the image is clear above a SNES_SETTINGS_STRIP_H strip at the
 * bottom, which lists the selected row with its neighbours, its help and the
 * hint line. The desktop host turns it on for SnesDesktopHostGame
 * .settings_preview. */
#define SNES_SETTINGS_STRIP_H 150
void snes_settings_menu_set_preview(int enabled);
/* Open, preview on, and the selected row previewable: the strip is shown. */
int snes_settings_menu_previewing(void);
/* The host draws a split at the middle of the picture: label the halves
 * BEFORE and AFTER, beside the divider at the top of the image. */
void snes_settings_menu_set_split_labels(int on);

#ifdef __cplusplus
}
#endif

#endif
