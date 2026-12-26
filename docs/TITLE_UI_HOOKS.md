# Title UI hooks: pointer, synthesized input, state loads, colour filter, panels, split preview, presenter settings, display palette

Small, opt-in desktop-host facilities for a title that adds its own
interface on top of the game (mouse in menus, accessibility filters, its own
pause panels). Every one is off unless the title or the player turns it on,
and none of them touches guest state except through the recorded input word.

## Pointer to field

```c
#include "host_main.h"
int  snesrecomp_desktop_pointer_to_field(float wx, float wy, int *fx, int *fy);
void snesrecomp_desktop_set_pointer_mode(int mode);  /* kSnesPointer_* */
int  snesrecomp_desktop_pointer_mode(void);
```

`snesrecomp_desktop_pointer_to_field` takes a pointer position in window
coordinates (the `x`/`y` of an SDL mouse event, as the title's `handle_event`
hook sees it) and answers the logical field pixel under it:
`0..snesrecomp_desktop_frame_width()-1` by
`0..snesrecomp_desktop_frame_height()-1`. It uses the picture rectangle the
active presenter drew the last frame into, so it follows the window size,
the pixel shape, integer scaling, the title's `compute_viewport` hook and
the high-DPI backing scale. Widescreen columns are part of the field; a
hi-res field's half-width dots are divided out (the answer is in logical
columns). It returns 0, leaving the outputs alone, when the pointer is over
the bars or nothing has been presented yet. A title that draws its menus 4:3
in the middle of a widescreen field subtracts its own pillar:
`x_game = fx - (snesrecomp_desktop_frame_width() - 256) / 2`.

Both presenters record the rectangle: the OpenGL presenter in `EndDraw`
(converted from GL's bottom-left origin), the SDL_Renderer presenter in
`BeginDraw`. The maths is `pointer_map.h` (`SnesPointerMapToField`), tested
by `tests/host/pointer_map_test.c`. A `present_frame` host that presents a
surface whose geometry is not the field's maps that surface itself.

`snesrecomp_desktop_set_pointer_mode` decides whether the OS pointer shows
over the focused game window:

| Mode | Over the picture | Over the bars |
|---|---|---|
| `kSnesPointer_Hidden` (default, today's policy) | hidden | hidden |
| `kSnesPointer_Visible` | shown | shown |
| `kSnesPointer_OverPicture` | shown | hidden |

A host panel (settings, save states, rewind) and an unfocused window always
show it, whatever the mode. The mode is reset to Hidden when the host shuts
down.

## Title inputs before recording

```c
uint32_t (*title_inputs)(uint32_t human);   /* SnesDesktopHostGame */
```

Called once per emulated frame, after the title actions (`PollTitleActions`)
and before the input script, capture input, debug server and mod transforms
are merged. `human` is the word assembled so far, in the canonical layout of
`runner_input.h` (pads in bits 0-11 and 12-23, title actions in 24-29;
use `SnesInputPackSeat`). The return
value is ORed into it, so a synthesized press is recorded by replays, rewind
and run-ahead exactly like a real one, and the guest sees it the same frame.
It is not called while paused or while a panel holds the guest, and it is
**never called in a netplay session** (the peer could not reproduce it).
NULL, the default, changes nothing.

Use it for presses the player asked for through another device: a mouse
click that should become A, a hover that should step the game's own cursor
with d-pad presses. Write RAM only where the game itself would.

## State loaded

```c
void (*on_state_loaded)(int source);   /* SnesDesktopHostGame */
```

Called when a save state has been loaded, so a title can drop what it built
from the timeline the player left: half-spoken text, a lap split, a per-slot
statistics sidecar. `on_reset` cannot tell this apart: it also fires when the
console is reset and whenever a host panel (settings, save states, rewind)
closes over a frozen guest, with or without a load.

| Load | `source` |
|---|---|
| A numbered slot or the quick slot: hotkey, savestate menu, input script, Lua `savestate.loadslot`, debug server | the slot number (quick slot `SNES_SAVESTATE_QUICK_SLOT`) |
| A state file by path: `--load-state`, `--resume-state`, Lua `savestate.load(path)` | `kRtlStateLoadFile` (-1) |
| A rewind commit | `kRtlStateLoadRewind` (-2) |
| Any other in-memory snapshot: a state a netplay session applied, a diagnostics replay checkpoint | `kRtlStateLoadOther` (-3) |

Not reported: a console reset, a panel closed without a load, a load that
failed (the machine is untouched), and the rollbacks run-ahead and netplay
make internally. Those return to a moment the player already saw, and
run-ahead makes one every frame.

It runs on the main thread after the load and after that load's `on_reset`,
before the next frame. A state a netplay session applied is reported at the
start of the next main-loop pass. If several loads happen before a report
(a netplay load, then a hotkey load), one call names the last source.
NULL, the default, changes nothing.

The count and source live in the runtime (`RtlStateLoadCount`,
`RtlStateLoadSource`, `common_rtl.h`). A caller that loads a slot by path
names it first with `RtlNoteStateLoadSource(slot)`, as `RtlSaveLoad` and the
savestate menu do.

## Keeping in-game saves when a state is loaded

```c
bool (*battery_has_save)(const uint8_t *sram, size_t size);   /* RtlGameInfo */
```

A save state carries the whole battery save from the moment it was made, and
the host writes battery memory to disk at exit and soon after the game saves. So a slot loaded by accident
can put an old or empty save over the player's real ones (the `.bak` beside the
file holds only the revision before the last write). Set this hook and a slot
load keeps the saves the player has now.

It is asked before each slot load. Return true when `sram` holds a save, found
by whatever the game itself checks: a marker, a checksum. When it returns false
the state's copy is used, so a state still works on a fresh install. Slots and
the quick slot only: a state file by path, rewind, netplay and rollback restore
everything, as before.

Opt-in, because it is wrong for a cartridge that also works in that memory
(Super FX and many SA-1 games, or a game that keeps live data beside its
saves): the state would resume with memory from another moment.

## Colour filter (colour-blind daltonization)

```c
#include "snes/color_lut.h"
int snes_color_lut_set_vision(int kind, int strength_percent); /* SNES_VISION_* */
int snes_color_lut_vision(void);
int snes_color_lut_vision_strength(void);
```

`SNES_VISION_NONE` (default) leaves every presented pixel byte-identical.
`SNES_VISION_PROTAN_FIX`, `DEUTAN_FIX` and `TRITAN_FIX` daltonize: they
simulate the deficiency with the full-severity Machado, Oliveira & Fernandes
(2009) matrices in linear light, then move the lost difference into channels
the viewer can still tell apart, scaled by `strength_percent` (0-100,
default 70). `*_SIM` simulates the deficiency, for testing what a player
sees. The filter composes with the `SNESRECOMP_SCREEN` screen models: the
lookup table is built through both steps.

The desktop host applies it at present time only:

- to the presented buffer, after the frozen-frame copy and before the OSD,
  so OSD text and toasts keep their colours;
- to the frozen frame under a host panel, so a change made in the settings
  menu shows at once behind it;
- to the HD Mode 7 jobs' palette, objects and fixed colour on the GPU path,
  so an HD Mode 7 scene is filtered like the rest of the game (a line in
  direct-colour mode and a title's own `render_hd_surface` are not).

The PPU's own buffer, thumbnails, rewind and every hash or dump of guest
state are untouched. Frame dumps and screenshots taken of the presented
frame show the filter. The table quantizes to 5 bits a channel, which is
exact for SNES colour but not for a title's own higher-precision
`present_frame` surface.

Selection, in the order the host applies it (a later step wins):

1. `config.ini` `[Graphics] ColorFilter` (`none`, `protanopia`,
   `deuteranopia`, `tritanopia`, or one of those with `-sim`) and
   `ColorFilterStrength` (0-100, default 70), read at start-up and written
   back only once a file has them or the player sets them;
2. `SNESRECOMP_COLOR_FILTER=none|protan|deutan|tritan|protan-sim|deutan-sim|tritan-sim`
   (the full names work too) and `SNESRECOMP_COLOR_FILTER_STRENGTH=0..100`,
   for testing; an unset variable keeps the config's choice;
3. the title's `on_machine_ready`, which runs after both and may call
   `snes_color_lut_set_vision` from its own options file;
4. the in-game settings rows **COLOUR FILTER** (off, the three
   daltonizing filters, then the three simulations: every
   `SnesVisionKind`, so a `-sim` chosen by config, launcher or environment
   shows as itself) and **FILTER STRENGTH** (dimmed for off and the
   simulations), shown when the title sets `color_filter_supported` in its
   `SnesDesktopHostGame`. A change applies at once, behind the open menu,
   and is saved to `config.ini`; opening and closing the menu without
   changing the row writes nothing.

`SNESRECOMP_SCREEN=crt|composite|trinitron` selects a screen model the same
way; it now takes effect in the desktop host too.

## Title config keys

```c
#include "host_main.h"
int snesrecomp_desktop_config_set(const char *section, const char *key, const char *value);
int snesrecomp_desktop_config_get(const char *section, const char *key, char *out, size_t cap);
```

A title's own settings in the player's `config.ini` (the file the host
parsed, `snesrecomp_desktop_config_path()`), set and persisted at once
without the title editing the file. `config_set` merges that one line through
the host's own writer: the key is replaced where it stands (or where it is
commented out), a new key goes at the end of its section, a new section at
the end of the file, and every other line, comment and unknown key is kept.
Call both on the main thread.

The value is applied to the live configuration first, the way the parser
applies a line at start-up:

- a key the title declared with `ConfigSetBindings` (config.h) is parsed
  into its variable now, and the host's own write at exit writes that same
  value; a value the binding cannot parse is refused;
- an engine key (`[General] TurboSpeed`, `[Graphics] ColorFilter`,
  `[Sound] Volume`, ...) goes into the host's `g_config` now, so the value the
  host uses, the one it writes back at exit and the file agree. A key or
  value the engine does not accept in its own sections (`[General]`,
  `[Graphics]`, `[Sound]`, `[Features]`, `[Netplay]`, `[Controller]`,
  `[Rewind]`, `[Diagnostics]`) is refused, so a title cannot put a key the
  engine would reject at the next start (or a future engine key) there; keep
  the title's own keys in its own section. Keys the host reads live
  (TurboSpeed, the colour filter, which is re-applied) take effect at once;
  the rest at the next start, as if the player had edited the file;
- any other key in the title's own section is stored as given.

`[KeyMap]`, `[GamepadMap]` and the launcher's `[Controller.<guid>]` profiles
are refused: they are bindings, not one-key settings (the settings menu's
[Controls page](SETTINGS_MENU.md#controls-every-key-and-button-changed-in-the-game)
changes them). Section and key names
may not contain `#`, `[`, `]` or a line break (a key not `=`, nor start with
`!`), and a value may not contain `#` (the parser starts a comment there), a
line break, or leading or trailing blanks; those are refused rather than
written in a form that would read back differently.

`config_set` returns 1 when written, 0 when refused (nothing changed), and
-1 when the value was applied but the file could not be written.
`config_get` returns 1 with the value in `out` (truncated to `cap`): the live
value for a key the host writes or a title binding, otherwise the last value
in `config.ini`, then `config.local.ini` (the order the host parsed them, so
a local override wins). It returns 0 for a key neither has. A key the title
sets is written to `config.ini` only; one `config.local.ini` overrides still
reads from there at the next start.

A section that is neither the engine's nor declared with `ConfigSetBindings`
still parses (the host ignores it) but prints `Invalid .ini section` once at
start-up; declare the title's keys with bindings to have them parsed into
variables and silence it.

```c
static int s_jukebox_volume = 80;
static const SnesConfigBinding kBofBindings[] = {
    {"BreathOfFire", "JukeboxVolume", SNES_CONFIG_INT, &s_jukebox_volume},
};
/* before the host parses config.ini: */ ConfigSetBindings(kBofBindings, 1);
/* later, when the player changes it: */
snesrecomp_desktop_config_set("BreathOfFire", "JukeboxVolume", "65");  /* live and saved */
snesrecomp_desktop_config_set("General", "TurboSpeed", "3");           /* the host's own key */
```

The work is `ConfigSetKey` / `ConfigGetKey` in `desktop/config.c`;
`tests/host/config_roundtrip_test.c` covers a free key, a binding, engine
keys, the refusals, kept comments and lines, and both values surviving the
host's full write and a restart.

## Modal panels

```c
#include "snes_overlay_panel.h"
int  snes_overlay_panel_register(const SnesOverlayPanel *panel); /* id or -1 */
void snes_overlay_panel_open(int id);
void snes_overlay_panel_close(int id);
int  snes_overlay_panel_active(void);                             /* id or -1 */
```

A title's own full-screen panel over the frozen game (a field guide, a help
page, a map), run by the host with the settings menu's own loop: the guest
is frozen (no frame runs and the game's draw is never called), the audio
device pauses, key presses go to the panel and never through the game's
hotkeys, buttons still held when it closes are masked from the guest until
released, and a netplay session refuses it with a toast. The title owns the
pixels and the input handling; the host owns the loop.

```c
static uint32_t s_px[512 * 448];
static int s_open;
static int guide_requested(void) { return (s_open = GuideHotkeyPressed()); }
static int guide_is_open(void)   { return s_open; }
static void guide_close(void)    { s_open = 0; }
static void guide_nav(uint32_t pad, uint32_t ms) { /* SNES_PAD_* edges; B: s_open = 0 */ }
static void guide_key(int key, int repeat)        { if (key == SDLK_ESCAPE) s_open = 0; }
static void guide_mouse(const SnesOverlayMouse *m) { /* m->x, m->y: panel pixels */ }
static int guide_image(const uint32_t **px, int *w, int *h) {
  snes_ovl_fill_rect(s_px, 512, 448, 0, 0, 512, 448, 0xF00F1118u);
  snes_ovl_draw_text(s_px, 512, 448, 20, 12, "FIELD GUIDE", 0xFFFFD24Du, 2);
  *px = s_px; *w = 512; *h = 448;
  return 1;
}
void GuideOnMachineReady(void) {
  snes_overlay_panel_register(&(SnesOverlayPanel){
      .name = "field guide", .open_requested = guide_requested,
      .is_open = guide_is_open, .close = guide_close, .poll_nav = guide_nav,
      .handle_key = guide_key, .handle_mouse = guide_mouse, .image = guide_image});
}
```

The descriptor is copied; keep its strings alive. Every field but `image` is
optional:

| Field | Called | Notes |
|---|---|---|
| `open_requested()` | once per main-loop iteration while no panel is up | nonzero opens it now; edge-detect your hotkey here. Every panel is asked each iteration; the first that asks wins. |
| `is_open()` | every pump while up | zero closes it. NULL: open until `snes_overlay_panel_close` or the host closes it. |
| `close()` | once each time the panel leaves the screen, whatever closed it; and when an open request is refused | NULL: nothing. |
| `poll_nav(pad, ms)` | every pump | player 1's word (`SNES_PAD_*`) and a millisecond tick, as `snes_settings_menu_poll_nav` gets them; edge-detect and repeat yourself (`SNES_OVL_REPEAT_DELAY` / `_RATE`). NULL: B closes. |
| `handle_key(key, repeat)` | per key press | SDL keycode; keys that are player 1's pad buttons arrive only through `poll_nav`. NULL: Escape or Backspace closes. |
| `begin()` | each time the panel comes on screen, before its first image | reset the page and selection here. |
| `handle_text(utf8)` | typed text, while the panel is up | setting it makes the keyboard a typewriter: letters come here, every key also comes to `handle_key`, and none counts as a pad button. NULL: no text. |
| `handle_mouse(m)` | per motion, button and wheel event over the window | `m->x`, `m->y` in panel pixels (valid when `m->inside`), `m->field_x/y` from `snesrecomp_desktop_pointer_to_field` (-1 over the bars), `button`, `buttons` held, `clicks`, `wheel_x/y` steps. NULL: mouse events are dropped, as the host's own panels drop them. |
| `image(px, w, h)` | every pump | ARGB8888, straight alpha, `w` pixels a row. Authored at twice the logical field (512x448 over 256x224) it lands 1:1; any size is fitted and centred, like the settings menu. Return 0 to show only the frozen game this pump. |
| `keep_audio()` | when it opens and every pump | the panel's `settings_menu_audio`: nonzero keeps the device running for host streams only (`mod_audio.h`), the guest's own audio stays frozen. NULL: the device pauses. |

`snes_overlay_panel_open(id)` opens a panel from anywhere else (a settings
menu action, say); it is taken at the next main-loop iteration, before any
`open_requested`. `snes_overlay_panel_close(id)` closes it at the next pump,
also from inside its own callbacks. The OS pointer shows while a panel is up,
whatever the pointer mode. The panel's mapping onto the window is the one the
last presentation used, so it follows the window size, the pixel shape,
integer scaling and widescreen columns.

Headless checks, the settings menu's grammar (`SNESRECOMP_SETTINGS_SCRIPT`)
with mouse and keys added:

- `SNESRECOMP_PANEL_SCRIPT="W,P,D,A,P,C100:200,P,K27"`: one step every six
  pumps. `U D L R A B` press a pad button, `W` waits, `P` writes the next
  presented frame to `SNESRECOMP_PANEL_DUMP-<n>.ppm` (n from 0), `C<x>:<y>`
  is a left click at that panel pixel (press and release through
  `handle_mouse`), `K<keycode>` a key press through `handle_key` (27 is
  Escape). A script that ends with the panel still open closes it 60 pumps
  later, so a headless run cannot hang. The script runs on across openings.
- `SNESRECOMP_PANEL_DUMP=<prefix>`: where `P` writes. The picture is the
  frozen game at twice the field with the panel and OSD over it, as the
  presenter receives it (512x448 on the stock field).

The panels are run by `RunModalPanelLoop` in `desktop/host_main.c`, which the
settings menu uses too; its scripted dumps and behaviour are unchanged.
`tests/host/overlay_panel_test.c` covers the request, refusal and close
contract and the pointer mapping onto a fitted panel.

## HUD layer

```c
#include "snes_hud.h"
int  snes_hud_register(int (*image)(const uint32_t **px, int *w, int *h,
                                    SnesHudAnchor *anchor));
int  snes_hud_register_draw(int (*draw)(uint32_t *px, int stride, int w, int h));
void snes_hud_set_visible(int id, int visible);
```

Small title-drawn elements over the game every presented frame: a speedrun
timer, a caption line, a hover outline. The host composites them where it
composes the OSD, under the OSD (FPS and toasts stay on top), on both present
paths (the PPU picture and a title's `present_frame` surface), and into the HD
Mode 7 OSD layer when that path presents. Like the OSD it is presentation
only: not in VRAM, a savestate, a replay, rewind or the netplay-visible state.
It is skipped while a modal panel is up (the frozen picture behind a panel
is copied before the HUD is drawn). Headless capture (`--capture-out`)
records it, like the OSD, panels and the post-shader layer, as a window
shows it.

Coordinates are a canvas twice the logical field: 512x448 over a 256x224
field, wider with widescreen columns (`2 * snesrecomp_desktop_frame_width()`).
Pixels are ARGB8888 with straight alpha. Two forms, drawn in the order they
were registered (up to `SNES_HUD_MAX` in all):

- **image**: return a small image and an anchor (`kSnesHud_TopLeft`, `Top`,
  `TopRight`, `Left`, `Center`, `Right`, `BottomLeft`, `Bottom`,
  `BottomRight`); it is placed `SNES_HUD_MARGIN` (4) canvas pixels in from
  the edges. Return 0 to show nothing this frame.

  ```c
  static uint32_t s_timer[96 * 20];
  static int timer_image(const uint32_t **px, int *w, int *h, SnesHudAnchor *a) {
    if (!s_timer_on) return 0;
    snes_ovl_fill_rect(s_timer, 96, 20, 0, 0, 96, 20, 0xA0000000u);
    snes_ovl_draw_text(s_timer, 96, 20, 4, 2, TimerText(), 0xFFFFD24Du, 2);
    *px = s_timer; *w = 96; *h = 20; *a = kSnesHud_TopRight;
    return 1;
  }
  /* on_machine_ready: */ snes_hud_register(timer_image);
  ```

- **draw**: a per-frame draw callback into the cleared canvas (`stride`
  pixels a row), for anything not shaped like one rectangle; the
  `snes_overlay_draw.h` primitives take the same arguments. Return 0 when
  nothing was drawn.

Both are called once per presented frame on the main thread, never for a
frame that is not presented. The canvas is cleared only where the previous
frame drew, and composited only there, so a small element costs about its
own size. On the PPU path the frame is the field at 1x, so the canvas lands
at half size: one field pixel shows every other canvas pixel. Draw with 2x2
pixels (text scale 2) there; a 1-pixel line at an odd coordinate can vanish.

`tests/host/hud_test.c` covers the anchors, clearing, alpha and that the
dirty-limited blit matches the panel blit pixel for pixel.

## Panels after the shader

```c
/* SnesDesktopHostGame */  int ui_after_shader;
/* SnesOverlayPanel */     int after_shader;
/* RendererFuncs (util.h) */
void (*SetOverlay)(const uint32_t *argb, int w, int h);
```

By default every panel is composited into the frozen picture before the
presenter's shader chain, so a CRT or LCD shader also filters the menu text.
On the OpenGL presenter a title can instead have its UI drawn after the
shader, nearest and unfiltered, while the game behind it still goes through
the shader:

- `ui_after_shader = 1` in the host descriptor: every panel (settings, save
  states, rewind, title panels), the OSD over a frozen panel frame, and the
  title HUD (live frames too) go to the post-shader layer.
- `after_shader = 1` in one `SnesOverlayPanel`: only that panel (and the OSD
  while it is up).

It is opt-in because it visibly changes any existing port that runs a
shader: its menus stop being filtered. With neither flag set, and on the
SDL presenter (`SetOverlay` is NULL there), everything is composited as
before. The OSD over live gameplay frames stays in the picture either way.

The layer is ARGB8888 with premultiplied alpha, the size of the frozen panel
frame (or the HUD canvas), stretched over the same rectangle as the picture
with nearest sampling and drawn by the next `EndDraw` only.
`SNESRECOMP_SETTINGS_DUMP` and `SNESRECOMP_PANEL_DUMP` write the layer
composited over the frozen picture as presented before the shader, so the
dumps do not depend on the flag. `tests/host/overlay_panel_test.c` checks
that a panel in the layer, composited over the frame, matches the panel
blitted into the frame (exact where the panel is opaque or clear, within 1
per channel elsewhere); `tests/host/hud_test.c` checks the HUD's
premultiplied copy.

## Player views: second windows

```c
#include "frame_views.h"
SnesSecondaryViewCallback *secondary_view;   /* SnesDesktopHostGame */
typedef struct SnesSecondaryView {
  const char *title;
  int initial_width, initial_height;
  SnesSurfaceView view;
  unsigned flags;                                         /* kSnesSecondaryView_* */
  void (*handle_event)(unsigned index, const union SDL_Event *event);
} SnesSecondaryView;
```

A title's `secondary_view` callback describes up to seven extra OS windows
(index 0..6): asked with drawable size 0 whether view *i* is wanted, then
with the window's real drawable size for the surface and the source and
destination rectangles. The host fills `*out` with zeros before each call,
so the fields below stay off unless the callback sets them.

| Field | Zero (the original behaviour) | Set |
|---|---|---|
| `kSnesSecondaryView_NoArrange` in `flags` | the first view opened moves and resizes the main window to sit side by side with it | the view opens where the OS puts it, at `initial_width` x `initial_height`; the main window is left alone |
| `kSnesSecondaryView_PresentFrozen` in `flags` | the view is presented only with a completed game frame, so it stops updating while a host panel is open | the view is also presented from the host panels' loops (settings, save states, rewind and any panel drawn through the frozen-frame presenter), while a Lua script pauses the game and while the presentation history holds an older picture. The `field` argument is then the last completed frame. A view is never created while the guest is held |
| `handle_event` | keys pressed in the view window reach the game's hotkeys and pads like keys in the main window | keyboard, text, mouse (motion, buttons, wheel) and window events of that window go to `handle_event(index, event)` instead. Presses, motion, wheel and text stop there. A key or mouse button release and a window event are passed on to the normal handling afterwards, so a key held when focus moved to the view cannot stick |

The flags and the handler are read from every description, so a title can
change them while the window is open; `NoArrange` only matters when a window
is created. Closing a view's window (its close button) closes that view for
the session, now also while a host panel is open. The game's own pause
already presented the views, since it presents the frozen game frame.
`SnesSecondaryViewWindowID(index)` (`secondary_views.h`) answers the SDL
window ID of an open view (0 when it has none).

## Overlay font and skin

```c
#include "snes_overlay_draw.h"
void snes_ovl_set_font(const SnesOvlFont *font);      /* NULL: FONT8 */
const SnesOvlFont *snes_ovl_get_font(void);
const SnesOvlFont *snes_ovl_font_builtin(void);       /* FONT8 as a font */
const SnesOvlFont *snes_ovl_font_latin1(void);        /* built-in, opt-in */
int  snes_ovl_font_draw_text(uint32_t *dst, int stride, int h_max,
                             int x, int y, const char *s, uint32_t col, int scale);
int  snes_ovl_font_text_width(const char *s, int scale);
int  snes_ovl_font_line_height(int scale);
uint32_t snes_ovl_next_codepoint(const char **s);
void snes_ovl_decode_snes_tile(const uint8_t *tile, int bpp, uint8_t out[64]);
void snes_ovl_draw_9slice(uint32_t *dst, int stride, int h_max,
                          int x, int y, int w, int h,
                          const SnesOvlNineSlice *src, int scale);
```

For a title's own overlay text (a bestiary, captions) in the game's own
lettering: the title decodes its font and window frame from the ROM and
hands them over. Nothing changes until it does.

**Fonts.** A `SnesOvlFont` is an array of `SnesOvlGlyph`s for the code
points `first .. first+count-1` (Latin-1, or beyond), each with its own
bitmap size, offset from the pen and the line top, and advance, so a
proportional ROM font keeps its spacing. Pixels are one byte each: 0
transparent, 1 the colour the caller passes, 2..15 `palette[]` (ARGB,
blended by its alpha), for a shadow or outline the ROM font has. A code
point the font lacks draws `missing` ('?' when 0). Strings are UTF-8; a
byte that does not start a valid sequence is taken as Latin-1, so a plain
Latin-1 string works too. `'\n'` starts a new line at the original x,
`line_height` below. The font is not copied.

`snes_ovl_decode_snes_tile` turns one 8x8 planar tile (1, 2, 4 or 8 bpp,
the PPU's layout) into 64 colour indices, the usual first step from a ROM
font or frame to glyph pixels.

**What uses it.** Only `snes_ovl_font_*`. The original `snes_ovl_draw_text`
and `snes_ovl_draw_char` always draw FONT8, the 8x8 uppercase ASCII font,
because the host's own panels (settings, save states, rewind, OSD) lay their
text out in 8-pixel cells; a title's font never reaches them. With no font
set, `snes_ovl_font_draw_text` draws FONT8 too, pixel for pixel the same as
`snes_ovl_draw_text` for ASCII (lowercase folded to uppercase, anything else
`?`), so title code can use the new calls from the start.

**Built-in fallback.** FONT8 has no lowercase. A title without a ROM font
that wants mixed case calls `snes_ovl_set_font(snes_ovl_font_latin1())`:
a proportional font with every printable Latin-1 character in 8x11 cells
(line height 12). Its ASCII is the public-domain font8x8 set the OSD already
uses; the accented letters are composed from it and the remaining symbols
are drawn. `tools/gen_ovl_latin1_font.py` generates
`runner/src/snes_overlay_font_latin1.h`.

**9-slice.** `snes_ovl_draw_9slice` fills a rectangle with a frame cut from
an ARGB source (`left`, `top`, `right`, `bottom` border sizes): corners as
they are, edges and centre tiled, all at `scale`. `SNES_OVL_9SLICE_STRETCH`
stretches the edges and centre instead (nearest), `SNES_OVL_9SLICE_NO_CENTER`
draws the frame only. Source alpha 0 leaves the destination; partial alpha
blends. A rectangle smaller than both borders shrinks them evenly.

`tests/host/overlay_font_test.c` covers both; `OVERLAY_FONT_PPM=<path>`
makes it write a sheet of the Latin-1 font.

## Scripted mouse

Input scripts (`--script <file>`, grammar in `LoadScript`, `host_main.c`)
can move and click the mouse, for headless checks of a title's pointer UI:

```text
mouse move X Y [view N]
mouse down <button> X Y [view N] [clicks C]
mouse up <button> X Y [view N] [clicks C]
mouse wheel DX DY [view N]
```

`X Y` are window coordinates of the main window (what a real SDL mouse
event carries and `snesrecomp_desktop_pointer_to_field` takes), or of player
view `N`'s window with `view N`. Buttons: `left`, `middle`, `right`, `x1`,
`x2`; `clicks 2` makes a double click. `wheel` scrolls by `DX DY` at the last
scripted position.

Each line pushes one ordinary SDL event into SDL's queue (it does not move
the OS pointer), so it takes the normal route: a player view's
`handle_event` for a view window, then the mouse key bindings, the title's
`handle_event`, and the host (Ctrl+wheel window scale, Shift+double-click
borders). A motion event carries the scripted buttons held. Like `turbo`,
the commands take no frame of their own; the event is read at the next
event poll, so it reaches `handle_event` one frame boundary after the line
runs. A `view N` line for a view without a window is logged and skipped.

`snesrecomp_desktop_pointer_to_field` answers from the picture rectangle
the presenter drew last, which a headless run under the dummy video driver
also records, so a script can check the mapping end to end at any window
size, widescreen field or `compute_viewport` the title uses.

## Scripted keys and controller buttons

`press` hands the game its buttons directly, so it cannot test key bindings.
Two script commands go in as a device would:

```text
key <name> [N]
pad <button> [N]
```

`key` holds a keyboard key for `N` frames (default 1). The name is SDL's, with
`_` for a space and optional `alt+`, `ctrl+` or `shift+`: `key alt+Return`,
`key Left_Shift 30`. It takes the normal route: hotkeys from
`[KeyMap]`, the game's buttons from `keybinds.ini`.

`pad` holds a button of a virtual controller by its SDL name (`a`, `b`,
`dpup`, `leftshoulder`, `start`...), so `[GamepadMap]` applies. A script with a
`pad` line attaches that controller itself and leaves real ones closed.

An unknown name ends the run with exit code 3. When a key or button is let go,
stderr shows the pad word the game last saw, the window size and whether it is
full screen:

```text
script f=120 key 'X' released: pad1=001 window=512x448 fullscreen=0
```

## Scripted presses and title_inputs

By default the script's pad presses are ORed in after `title_inputs` runs,
so the `human` word a title sees holds only the player's own buttons; that
order is what recordings and replays were made with. A script that tests a
title's own input logic (a hover that becomes d-pad steps, a click that
becomes A, a hook that reacts to held buttons) adds the line

```text
script-pads human
```

anywhere in the file. For that run the script's presses join the word
before `title_inputs` is called, as a player's presses would, and the
title's return value is ORed in after them. `script-pads after` (the
default) keeps the original order. The frame the guest runs gets the same
bits either way unless the title's hook answers differently.

## Split preview

```c
#include "host_main.h"   /* SnesPresentPreview: present_preview.h */
typedef struct SnesPresentPreview {
  int active;      /* draw the split on every present until turned off */
  float split;     /* divider, 0..1 of the picture width */
  int baseline;    /* nonzero: take the presenter's state as the baseline now */
} SnesPresentPreview;
int snesrecomp_desktop_set_preview(const SnesPresentPreview *preview);
```

A before/after view over the frozen game while a menu or panel is up: left
of the divider the picture as the presenter drew it when the baseline was
taken, right of it as the current settings draw it, with a 2-pixel light
divider between. The baseline is the shader preset (none, `.glslp` or
`.slangp`) and linear filtering. Presentation only, like the panels: no
guest state, savestate, replay or netplay state sees it.

The host's own settings menu drives it by itself for a title that sets
`settings_preview` ([SETTINGS_MENU.md](SETTINGS_MENU.md#previewable-rows)).
A title's own panel drives it like this, changing the settings through the
[presenter setters](#presenter-settings):

```c
/* when the menu opens, before any row changes a setting: */
snesrecomp_desktop_set_preview(&(SnesPresentPreview){ .baseline = 1 });
/* while a previewable row is selected (the divider can move every pump): */
snesrecomp_desktop_set_preview(&(SnesPresentPreview){ .active = 1, .split = 0.5f });
/* row deselected: the ordinary present, baseline kept */
snesrecomp_desktop_set_preview(&(SnesPresentPreview){ .active = 0 });
```

- `NULL` ends it and frees the baseline. The host also ends it when the
  settings menu or a title panel closes (`RunModalPanelLoop`), so a preview
  never reaches gameplay.
- A call with `baseline = 0` before any baseline was taken takes one.
- Returns 1 on the OpenGL presenter. On the SDL presenters it returns 0 and
  does nothing: they have one picture path and nothing to draw a second
  side with.
- With `active = 0` (and with no call at all) the present is the same code
  path as before, byte for byte.

How the OpenGL presenter (`desktop/opengl.c`) does it:

- The baseline shares the live chain until a setting changes it. Then
  `Reconfigure` hands the outgoing chain (GLSL `GlslShader`, or a slang
  `SnesSlangChain` from `SnesSlang_Detach`) to the baseline instead of
  destroying it, and changing back to the baseline's preset hands it back,
  so a menu never compiles a preset twice. Only `NULL` and the presenter's
  `Destroy` free it.
- The plain program sets the picture texture's wrap mode itself (GL's
  default, repeat) before it draws. A GLSL preset sets its own on the same
  texture, and it used to stay: a linear-filtered plain picture after a
  preset was dropped, or beside a GLSL baseline, read the border along its
  top edge and one texel per row on the quad's diagonal (1,674 pixels,
  at most 19 levels, on the 960x720 check below).
- `EndDraw` draws the live path exactly as without a preview, then the
  baseline over the part left of the split only: the plain program under a
  scissor, a GLSL preset with its last pass scissored
  (`GlslShader_RenderClipped`), a slang chain into its own output
  (`SnesSlang_RenderToTexture`, which skips the final blit) and a blit of
  that part. Then the divider, then the panel layer (`SetOverlay`). Each
  side is therefore pixel for pixel what its path draws alone. (Rendering
  both sides into textures and compositing them is not: on an NVIDIA window
  a preset drawn into a texture puts its mask edges on other columns than
  drawn into the window, measured on `crt-soft.glslp`.)
- Slang chains are self-contained (`SnesSlangChain`: chain, targets, frame
  count, parameters), so the live chain and a baseline chain coexist. The
  settings rows edit the live chain only.
- If a baseline slang chain fails a frame it is released and the live
  picture shows on both sides.
- Limits: the baseline holds the preset and linear filtering only; pixel
  shape, integer scaling, widescreen and HD Mode 7 changes show on both
  sides. While the baseline still shares the live chain, a slang parameter
  change shows on both sides too. Expect about twice the GPU work while the
  split is on (the game is frozen).

Verified 2026-12-19 on Breath of Fire, real OpenGL (NVIDIA RTX 5070, driver
621.24) on a hidden desktop, 960x720 window, a test panel over the frozen
frame: for none, `crt-soft.glslp`, `crt-easymode.slangp` and
`crt-geom.slangp` as baseline and live in seven combinations, plus a
linear-filter change and a split at 0.25, every column left of the divider
equals a run of the baseline alone and every column right of it equals a
run of the live settings alone; with the shader changed and changed back,
or unchanged, the picture differs from the plain present only in the
divider's 2x720 pixels. With the preview off the GL screenshot is
identical to the engine before this feature for none, GLSL and slang.

## Presenter settings

```c
#include "host_main.h"
enum { kSnesDesktopSet_Save = 1u };
int snesrecomp_desktop_set_shader(const char *preset, unsigned flags);   /* NULL or "": none */
const char *snesrecomp_desktop_shader(void);                             /* NULL: none */
int snesrecomp_desktop_set_smoothing(int linear, unsigned flags);
int snesrecomp_desktop_smoothing(void);
```

For a title's own display rows: change the preset or the linear filtering
("smoothing") of the picture now. The host updates `g_config` and rebuilds
the presenter at once (a preset is compiled in this call, as the host's own
SHADER row does), so a title no longer writes `g_config` and calls
`snesrecomp_set_vsync(snesrecomp_get_vsync())` to force a rebuild.

- The preset path is copied (relative paths resolve as in `config.ini`,
  beside the exe first). `set_shader` returns 1 when the running presenter
  applies it, 0 when it was stored but only the OpenGL presenter can run it
  (the SDL presenters run no shader; it applies at the next start on
  OpenGL), and -1 for a path of 1024 bytes or more (nothing changed).
  `set_smoothing` returns 1; the SDL presenters set it on their texture.
- `kSnesDesktopSet_Save` marks the configuration for writing, as the host's
  own rows do: written when the settings menu closes after a change, and at
  exit. Without it nothing asks for a write, so a value tried in a preview
  and put back costs no write; a write that happens for another reason
  still writes the value in effect.
- Under a [split preview](#split-preview) only the live side changes: the
  baseline keeps the preset and filtering it was taken with (the OpenGL
  presenter hands the outgoing chain to the baseline, and back when the
  preset returns to the baseline's).
- Main thread, like every presenter call.

```c
static void shader_row_set(void *ud, int v) {
  snesrecomp_desktop_set_shader(v ? kPresets[v] : NULL, kSnesDesktopSet_Save);
}
static void cancel(void) {   /* put back what the page opened with */
  snesrecomp_desktop_set_shader(s_before_shader, 0);
  snesrecomp_desktop_set_smoothing(s_before_linear, 0);
}
```

Verified 2026-12-19 on Breath of Fire, real OpenGL (NVIDIA, 960x720
window, hidden desktop) with a transparent test panel: baseline taken, then
`set_shader("crt-soft.glslp")` (or `set_shader(NULL)` and
`set_smoothing(1)` from a `crt-soft` start) and the split turned on: every
column left of the divider equals a run with the baseline settings alone,
every column right of it a run with the new settings alone. Without
`kSnesDesktopSet_Save`, `config.ini` kept the values the run started with.

## Display palette

```c
#include "snes/ppu.h"
typedef int PpuPictureLinePalette(const Ppu *ppu, int line, uint16_t cgram[256], void *context);
void PpuSetPictureLinePalette(PpuPictureLinePalette *hook, void *context);
```

A display-only palette per picture line: recolour packs, accessibility
palettes, a highlighted party member. The hook is called just before each
visible line of the live picture is drawn with pixels: on the beam frame
driver's replay (`ppu_renderRasterLine`, also when a title's raster observer
draws a line again) and on the line-owned path (`ppu_runLine`) alike, for
lines 1..240, a line drawn twice called twice. `cgram` holds the 256
BGR555 colours the line would be drawn with, after the line's own mid-frame
writes; change any and return nonzero, and the line is drawn with them.
Return 0 to draw the game's colours (the buffer is then ignored).

The PPU's CGRAM is swapped for that line's draw only and put back right
after it, before the next guest write can happen, so the game never sees the
substitute: guest reads of CGRAM, savestates, rewind, run-ahead's
snapshots, netplay, frame hashes and CGRAM dumps keep the game's colours.
Run-ahead's hidden frames, state-only lines, detached and private `Ppu`
copies (smooth motion's renders, thumbnails) are never called.

What reads the line's draw sees the substitute: the pixels, the HD Mode 7
jobs' palette, the WS shadow, and the picture-line observer
(`PpuSetPictureLineObserver`), which is called after the hook. A [smooth
motion](SMOOTH_MOTION.md) record therefore keeps the colours the line was
**shown** with, and its in-betweens match the shown fields; the record's
title data (`motion_capture`) reads WRAM, which the hook never touches. The
colour filter (`snes_color_lut_*`) still applies on top, at present time.

```c
static int pack_line(const Ppu *ppu, int line, uint16_t cgram[256], void *ctx) {
  (void)ppu; (void)line; (void)ctx;
  int changed = 0;
  for (int slot = 8; slot < 16; slot++)          /* sprite palettes */
    changed |= ApplyPackFor(slot, &cgram[slot * 16]);
  return changed;
}
/* on_machine_ready: */ PpuSetPictureLinePalette(pack_line, NULL);
```

NULL, the default, costs one test per line; with a hook set, a 512-byte copy
and the call per line, plus two copies on the lines it changes. Main thread
(set it from `on_machine_ready` or between frames).

Verified 2026-12-19 on Breath of Fire, headless, 3,000 frames: a test hook
rotating the colour channels of CGRAM 1..255 on every line was called
672,000 times (224 a field; with run-ahead 2, still 672,000: hidden frames
are not called), the screenshot changed, and the WRAM trace and the end
dumps of WRAM, CGRAM, VRAM, OAM, registers and APU were byte-identical to
the engine without the hook (with and without run-ahead).
`SNESRECOMP_MOTION_GATE=1` and `=2` with the hook reported 3,000 of 3,000
fields identical.
