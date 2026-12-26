# In-game settings menu: title items, pages, audio and previewable rows

The desktop host's settings menu (`runner/src/snes_settings_menu.h`) is a
full-screen panel over the frozen game, opened by `[KeyMap] SettingsMenu`
(default Escape) or `[Controller] SettingsGesture` (default Select+L) when the
title sets `SnesDesktopHostGame.settings_menu = 1`. The host lists its own
display, audio, RetroAchievements and system items; a title adds its own from
its `on_machine_ready` hook with `snes_settings_menu_add`. Items read and
write through callbacks, so the menu holds no settings of its own.

## Pages (sub-lists)

Every item lives on a page. Page 0 is the main list and the default, so a
menu built without pages is the flat list it always was.

```c
static void jukebox_left(void *ud) { /* stop the preview song */ }

void my_title_menu_items(void) {
  const int jukebox = snes_settings_menu_new_page();
  snes_settings_menu_add(&(SnesSettingItem){
      .kind = kSnesSetting_Page, .label = "Jukebox", .target = jukebox,
      .page_left = jukebox_left, .help = "Play any song in the game."});
  for (int i = 0; i < song_count; i++)
    snes_settings_menu_add(&(SnesSettingItem){
        .kind = kSnesSetting_Action, .label = song_names[i],
        .action = play_song, .ud = (void *)(intptr_t)i, .page = jukebox});
}
```

- `snes_settings_menu_new_page()` returns a fresh page id (1, 2, ...).
- A `kSnesSetting_Page` item shows `>` and opens page `target` on A or Right.
  The opened page is titled with the item's label and starts on its first
  selectable item.
- Items with `.page = id` are listed only on that page. They may be added in
  any order, and while the page is shown.
- B (or Escape, Backspace) goes back to the list that opened the page, with
  its selection restored; on the main list it closes the menu. The key or
  gesture that opened the menu closes it from any page.
  `snes_settings_menu_back()` does the same from an Action item ("Back").
- `page_left(ud)` on the Page item runs whenever its page is left: by B, by
  `snes_settings_menu_back()`, or by the menu closing while the page (or a
  page below it) is open. Pages nest up to 8 deep; closing runs each
  `page_left`, innermost first, and the next opening starts on the main list.
- `snes_settings_menu_page()` returns the page shown (0 for the main list).
  `snes_settings_menu_selected()` still returns an index into all items in the
  order they were added.

`tests/host/settings_menu_test.c` covers navigation across interleaved pages,
nesting, back, `page_left` and a flat menu (run by `tests/run_c_tests.sh`
where SDL headers are found; `SNESRECOMP_TEST_SDL3_INCLUDE=<dir>` supplies
them without pkg-config).

## Controls: every key and button, changed in the game

Every title with the settings menu has a **CONTROLS** row under SYSTEM, with
nothing to write (`runner/src/desktop/controls_panel.h`). It lists player 1's
twelve buttons, the title's `input_action_labels`, fast-forward, rewind, the
settings, the save-state list, save and load state 1, pause, fullscreen,
screenshot and "Report a problem", each with its key and its controller button.
Pick one and press the new one: it counts at once and is saved, in
`keybinds.ini` and `config.ini`, where a launcher finds it too.

- Two of the game's own buttons that want the same key or button change places.
  A shortcut cannot take one the game needs; taken from another shortcut, the
  page says which one has none now.
- A shortcut can be a key with Shift, Ctrl or Alt, or two controller buttons
  held together. The built-in pairs (Select+L, Select+R3, the save-state list's)
  are shown on their rows and stop when the row gets another button.
- The settings can be moved to another key or button, never left without one.
- Esc, or eight seconds without a press, keeps the old one.
- "Everything back to default" is asked twice.

The first three starts also show "Esc or Select+LB: settings and controls. Tab:
fast-forward.", with the keys the player really has, counted in `config.ini`
`[Messages] SettingsKeyShown`. It never shows in a scripted, captured, unpaced
or unseen run, nor on Android.

`SnesDesktopHostGame.controls` points to a `SnesControlsTitle` when a title
wants to change something; every member is optional:

```c
static const char *const kButtons[12] = {
    "A (confirm)", "B (cancel)", "X (menu)" /* , Y L R Start Select Up Down Left Right */ };
static const SnesControlsTitle kControls = {
    .button_labels = kButtons,
    .action_default = {{SDL_SCANCODE_E, 9}},   /* what "back to default" gives action 1 */
};
```

| Member | Use |
|---|---|
| `off` | No page and no start message, for a port that adds nothing to its game |
| `no_start_message` | The page alone |
| `button_labels` | What the buttons do in this game |
| `action_default` | The default key and pad button of each `input_action_labels` row |
| `state_pad_default` | The default of `SaveStateMenuPad`, when it is not both sticks |
| `own_key`, `set_own_key` | An action's key the title keeps in a file of its own |
| `key_taken` | Keys the title reads itself; the page refuses them and says why |
| `pad_slot`, `reload_pad` | For a title that exchanges two buttons on top of `[GamepadMap]` |
| `changed`, `on_reset` | Called after a change, and at the end of a reset |

A button the player took away from an action is saved as `-1`, a key as `0`. A
title that fills in a default must therefore do it for a key only when
`config.ini` does not name `ActionNKey`.

`snes_controls_panel_is_open()` answers whether the page is on screen.

Not on the page: player 2 and up, mouse buttons, and the sticks.

### What a player needs is in the game

A port's own launcher is not the only way in. RecompLauncher, Steam or a
shortcut start the game with `--no-launcher`, and that player never sees it. So
**nothing a player needs may live only in the launcher**: put it in this menu as
well, and let the launcher read what was changed in the game.

## Audio while the menu is open

By default the host pauses the audio device while the menu is open. A title
that wants sound there (a jukebox page playing songs from a private SPC core)
sets `SnesDesktopHostGame.settings_menu_audio`, a function the host asks when
the menu opens and on every menu pump. While it returns nonzero the device
runs and plays the host streaming voices of `mod_audio.h`
(`snes_mod_audio_play_stream`) only. The guest stays frozen and its own
audio (S-DSP ring, MSU-1, clips) is neither produced nor consumed. See
[MOD_PACKAGES.md](MOD_PACKAGES.md#streaming-voices).

## Previewable rows

A title that sets `SnesDesktopHostGame.settings_preview` gets a before/after
view while a display row is selected. Off (the default), every menu looks
and behaves as before.

- An item with `.previewable = 1` shrinks the menu, while it is selected,
  to a strip `SNES_SETTINGS_STRIP_H` (150) panel pixels high at the bottom:
  the selected row between its neighbours, its help (two lines) and the
  hint line. The picture above is the frozen game.
- On the OpenGL presenter the host also splits that picture at the middle
  (`snesrecomp_desktop_set_preview`, [TITLE_UI_HOOKS.md](TITLE_UI_HOOKS.md#split-preview)):
  left as it looked when the menu opened (BEFORE), right with the current
  values (AFTER), labelled at the top beside the divider. The baseline is
  taken as the menu opens, so nothing is applied twice and B needs no
  undo: rows apply live, as always. Moving to a row that is not previewable
  brings the full menu back and ends the split; the baseline stays until the
  menu closes.
- On the SDL presenters only the strip changes (they cannot draw two
  pictures), so the change fills the picture.

The host marks its own rows that can be shown honestly this way:

| Row | Left of the divider | Notes |
|---|---|---|
| SHADER | the baseline chain | the presenter's split |
| SMOOTHING | the baseline's filtering | new row, shown when the title sets `smoothing_supported` ([Graphics] LinearFiltering) |
| COLOUR FILTER, FILTER STRENGTH | the filter the menu opened with | the filter is applied to the frozen copy on the CPU, so the host maps the left half with a copy of the opening table (`snes_color_lut_save_baseline`) and the right half with the live one. Exact away from the divider; a shader that samples neighbours blends the two within its reach of it |

Not marked: the slang parameter rows (while the baseline shares the live
chain a parameter change shows on both sides), pixel shape, integer
scaling, widescreen and HD Mode 7 (both sides change). A title marks its own
rows the same way; a row the split cannot show (widescreen sides, say)
still gets the strip, so the player sees the whole picture change.

The module side, for a host of its own: `snes_settings_menu_set_preview(1)`
turns the strip on, `snes_settings_menu_previewing()` says whether it is
shown now, and `snes_settings_menu_set_split_labels(1)` draws the BEFORE /
AFTER labels. `tests/host/settings_menu_test.c` covers the strip.

Verified 2026-12-19 on Breath of Fire, real OpenGL (NVIDIA, 960x720 window,
hidden desktop) through `SNESRECOMP_SETTINGS_SCRIPT`: SHADER none to
`crt-soft`, SMOOTHING off to on, and COLOUR FILTER off to protanopia, each
changed while its row was selected: above the strip, every column left of
the divider equals a run that opened the menu with the old value and every
column right of it a run that opened it with the new one. With
`settings_preview` unset, the settings-menu dumps, screenshots, WRAM traces
and end dumps match the engine before this change.
