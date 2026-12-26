/* Settings menu pages (sub-lists): navigation, back, page_left, that a
 * menu without pages behaves as the flat list it always was, and the
 * preview strip of previewable rows. */
#include "snes_settings_menu.h"
#include "snes_overlay_draw.h"
#include "desktop/sdl_compat.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int s_toggle, s_left_calls, s_action_calls, s_inner_left_calls;
static int get_toggle(void *ud) { (void)ud; return s_toggle; }
static void set_toggle(void *ud, int v) { (void)ud; s_toggle = v; }
static void page_left(void *ud) { (void)ud; s_left_calls++; }
static void inner_left(void *ud) { (void)ud; s_inner_left_calls++; }
static void action(void *ud) { (void)ud; s_action_calls++; }
static void back_action(void *ud) { (void)ud; snes_settings_menu_back(); }

static uint32_t s_ticks;
/* One press and release of `button` through the pad path. */
static void press(uint32_t button) {
  snes_settings_menu_poll_nav(0, s_ticks += 16);   /* released first */
  snes_settings_menu_poll_nav(button, s_ticks += 16);
  snes_settings_menu_poll_nav(0, s_ticks += 16);
}

static void test_flat_menu_unchanged(void) {
  snes_settings_menu_clear();
  SnesSettingItem header = { .kind = kSnesSetting_Header, .label = "Audio" };
  SnesSettingItem toggle = { .kind = kSnesSetting_Toggle, .label = "Music",
                             .get = get_toggle, .set = set_toggle };
  SnesSettingItem act = { .kind = kSnesSetting_Action, .label = "Go", .action = action };
  assert(snes_settings_menu_add(&header) && snes_settings_menu_add(&toggle) &&
         snes_settings_menu_add(&act));
  snes_settings_menu_open();
  assert(snes_settings_menu_is_open());
  assert(snes_settings_menu_page() == 0);
  assert(snes_settings_menu_selected() == 1);     /* first selectable */
  press(SNES_PAD_A);
  assert(s_toggle == 1 && snes_settings_menu_take_dirty());
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 2);
  press(SNES_PAD_A);
  assert(s_action_calls == 1);
  snes_settings_menu_back();                       /* nothing to go back to */
  assert(snes_settings_menu_is_open() && snes_settings_menu_page() == 0);
  press(SNES_PAD_B);
  assert(!snes_settings_menu_is_open());
}

static void test_pages(void) {
  snes_settings_menu_clear();
  s_left_calls = s_inner_left_calls = s_action_calls = 0;
  const int jukebox = snes_settings_menu_new_page();
  const int inner = snes_settings_menu_new_page();
  assert(jukebox > 0 && inner > 0 && inner != jukebox);
  SnesSettingItem toggle = { .kind = kSnesSetting_Toggle, .label = "Music",
                             .get = get_toggle, .set = set_toggle };
  SnesSettingItem open_jukebox = { .kind = kSnesSetting_Page, .label = "Jukebox",
                                   .target = jukebox, .page_left = page_left,
                                   .help = "Every song in the game" };
  SnesSettingItem quit = { .kind = kSnesSetting_Action, .label = "Quit", .action = action };
  /* Page items, added between main-list items on purpose. */
  SnesSettingItem song1 = { .kind = kSnesSetting_Action, .label = "Song 1",
                            .action = action, .page = jukebox };
  SnesSettingItem open_inner = { .kind = kSnesSetting_Page, .label = "More",
                                 .target = inner, .page = jukebox,
                                 .page_left = inner_left };
  SnesSettingItem inner_item = { .kind = kSnesSetting_Toggle, .label = "Deep",
                                 .get = get_toggle, .set = set_toggle, .page = inner };
  SnesSettingItem back = { .kind = kSnesSetting_Action, .label = "Back",
                           .action = back_action, .page = jukebox };
  assert(snes_settings_menu_add(&toggle));         /* 0 */
  assert(snes_settings_menu_add(&song1));          /* 1 */
  assert(snes_settings_menu_add(&open_jukebox));   /* 2 */
  assert(snes_settings_menu_add(&open_inner));     /* 3 */
  assert(snes_settings_menu_add(&quit));           /* 4 */
  assert(snes_settings_menu_add(&inner_item));     /* 5 */
  assert(snes_settings_menu_add(&back));           /* 6 */

  snes_settings_menu_open();
  assert(snes_settings_menu_selected() == 0);
  press(SNES_PAD_DOWN);                            /* skips the page's items */
  assert(snes_settings_menu_selected() == 2);
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 4);
  press(SNES_PAD_DOWN);                            /* stops at the end */
  assert(snes_settings_menu_selected() == 4);
  press(SNES_PAD_UP);
  assert(snes_settings_menu_selected() == 2);

  /* A opens the page, at its first item. */
  press(SNES_PAD_A);
  assert(snes_settings_menu_page() == jukebox);
  assert(snes_settings_menu_selected() == 1);
  const uint32_t *pixels = NULL;
  int w = 0, h = 0;
  assert(snes_settings_menu_overlay_image(&pixels, &w, &h) && pixels &&
         w == SNES_SETTINGS_W && h == SNES_SETTINGS_H);
  press(SNES_PAD_A);
  assert(s_action_calls == 1);
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 3);
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 6);
  press(SNES_PAD_DOWN);                            /* the page's last item */
  assert(snes_settings_menu_selected() == 6);

  /* B goes back to the main list, onto the page item; page_left runs. */
  press(SNES_PAD_B);
  assert(snes_settings_menu_is_open());
  assert(snes_settings_menu_page() == 0 && snes_settings_menu_selected() == 2);
  assert(s_left_calls == 1);

  /* Right opens it too; nested page; Escape backs out one level. */
  press(SNES_PAD_RIGHT);
  assert(snes_settings_menu_page() == jukebox);
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 3);
  press(SNES_PAD_A);
  assert(snes_settings_menu_page() == inner && snes_settings_menu_selected() == 5);
  s_toggle = 0;
  press(SNES_PAD_RIGHT);                           /* a toggle still toggles */
  assert(s_toggle == 1);
  assert(snes_settings_menu_overlay_image(&pixels, &w, &h));
  snes_settings_menu_handle_key((int)SDLK_ESCAPE, 0);
  assert(snes_settings_menu_page() == jukebox && snes_settings_menu_selected() == 3);
  assert(s_inner_left_calls == 1 && s_left_calls == 1);

  /* A "Back" action item. */
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 6);
  press(SNES_PAD_A);
  assert(snes_settings_menu_page() == 0 && s_left_calls == 2);

  /* Closing from inside nested pages runs every page_left, innermost first,
   * and the next opening starts on the main list. */
  press(SNES_PAD_A);
  press(SNES_PAD_DOWN);
  press(SNES_PAD_A);
  assert(snes_settings_menu_page() == inner);
  snes_settings_menu_close();
  assert(!snes_settings_menu_is_open());
  assert(s_inner_left_calls == 2 && s_left_calls == 3);
  assert(snes_settings_menu_page() == 0);
  snes_settings_menu_open();
  assert(snes_settings_menu_page() == 0 && snes_settings_menu_selected() == 2);

  /* Items added to the shown page appear at once. */
  press(SNES_PAD_A);
  SnesSettingItem song2 = { .kind = kSnesSetting_Action, .label = "Song 2",
                            .action = action, .page = jukebox };
  assert(snes_settings_menu_add(&song2));          /* 7 */
  press(SNES_PAD_DOWN);
  press(SNES_PAD_DOWN);
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 7);
  snes_settings_menu_close();
  assert(s_left_calls == 4);

  /* B on the main list closes the menu. */
  snes_settings_menu_open();
  press(SNES_PAD_B);
  assert(!snes_settings_menu_is_open() && s_left_calls == 4);
}

/* Previewable rows: the strip only with the preview on and such a row
 * selected; clear above it, the full panel otherwise. */
static void test_preview_strip(void) {
  snes_settings_menu_clear();
  SnesSettingItem plain = { .kind = kSnesSetting_Toggle, .label = "Music",
                            .get = get_toggle, .set = set_toggle };
  SnesSettingItem shader = { .kind = kSnesSetting_Toggle, .label = "Shader",
                             .get = get_toggle, .set = set_toggle, .previewable = 1 };
  assert(snes_settings_menu_add(&plain) && snes_settings_menu_add(&shader));
  const uint32_t *px = NULL;
  int w = 0, h = 0;
  snes_settings_menu_set_preview(0);
  snes_settings_menu_open();
  press(SNES_PAD_DOWN);
  assert(snes_settings_menu_selected() == 1 && !snes_settings_menu_previewing());
  assert(snes_settings_menu_overlay_image(&px, &w, &h) && w == SNES_SETTINGS_W);
  assert(px[0] >> 24);                               /* the full panel */
  snes_settings_menu_set_preview(1);
  assert(snes_settings_menu_previewing());
  assert(snes_settings_menu_overlay_image(&px, &w, &h));
  const int strip_y = SNES_SETTINGS_H - SNES_SETTINGS_STRIP_H;
  for (int y = 0; y < strip_y; y++)
    for (int x = 0; x < w; x++) assert(px[y * w + x] == 0);
  assert(px[(strip_y + 4) * w + 4] >> 24);            /* the strip */
  snes_settings_menu_set_split_labels(1);
  assert(snes_settings_menu_overlay_image(&px, &w, &h));
  assert(px[12 * w + w / 2 - 20] >> 24 && px[12 * w + w / 2 + 20] >> 24);
  snes_settings_menu_set_split_labels(0);
  press(SNES_PAD_UP);                                 /* a plain row: full panel */
  assert(!snes_settings_menu_previewing());
  assert(snes_settings_menu_overlay_image(&px, &w, &h) && (px[0] >> 24));
  press(SNES_PAD_B);
  assert(!snes_settings_menu_is_open() && !snes_settings_menu_previewing());
  snes_settings_menu_set_preview(0);
}

int main(void) {
  test_flat_menu_unchanged();
  test_pages();
  test_preview_strip();
  puts("settings menu tests passed");
  return 0;
}
