/* The Controls page (runner/src/desktop/controls_panel.c), driven by real SDL
 * events and a virtual pad, on real keybinds.ini and config.ini files in the
 * working directory. argv[1], when given, is a prefix for two pictures. */
#include "config.h"
#include "controls_panel.h"
#include "host_main.h"
#include "keybinds.h"
#include "sdl_compat.h"
#include "snes_overlay_draw.h"
#include "snes_overlay_panel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Die(const char *error) { fprintf(stderr, "FAIL: Die(%s)\n", error); exit(1); }

static const char kIni[] = "controls_panel_test.ini";
const char *snesrecomp_desktop_config_path(void) { return kIni; }
int snesrecomp_desktop_config_set(const char *s, const char *k, const char *v) { return ConfigSetKey(kIni, s, k, v); }
int snesrecomp_desktop_config_get(const char *s, const char *k, char *out, size_t cap) { return ConfigGetKey(kIni, s, k, out, cap); }

static int bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); bad = 1; } } while (0)

static SDL_Joystick *pad;
static uint32_t now = 1000;
static int id;

static void pump(uint32_t word) {
  SDL_Event e;
  SDL_UpdateJoysticks();
  while (SDL_PollEvent(&e)) { }
  if (!snes_overlay_panel_is_up()) return;
  now += 16;
  snes_overlay_panel_current()->poll_nav(word, now);
}
static void press(uint32_t word) { pump(word); pump(0); }
static void key(SDL_Keycode code, SDL_Keymod mod, bool down) {
  SDL_Event e;
  memset(&e, 0, sizeof(e));
  e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.key = code;
  e.key.mod = mod;
  e.key.scancode = SDL_GetScancodeFromKey(code, NULL);
  e.key.down = down;
  SDL_PushEvent(&e);
}
static void button(int b, bool down) { SDL_SetJoystickVirtualButton(pad, b, down); pump(0); }

static void open_page(void) {
  snes_overlay_panel_open(id);
  snes_overlay_panel_begin(snes_overlay_panel_take_request());
  pump(0);
}
static int row_of(const char *label) {
  char a[96], b[64];
  for (int i = 0; i < snes_controls_panel_rows(); i++)
    if (!strcmp(snes_controls_panel_row(i, a, sizeof(a), b, sizeof(b)), label)) return i;
  printf("FAIL: no row %s\n", label);
  exit(1);
}
/* The page opens on the first row, left column. */
static void go(const char *label, int gamepad) {
  snes_overlay_panel_end();
  open_page();
  for (int i = row_of(label); i > 0; i--) press(SNES_PAD_DOWN);
  if (gamepad) press(SNES_PAD_RIGHT);
}
static void set_key(const char *label, SDL_Keycode code, SDL_Keymod mod) {
  go(label, 0);
  press(SNES_PAD_A);
  key(code, mod, true); pump(0);
  key(code, mod, false); pump(0); pump(0);
}
static void set_pad(const char *label, int first, int second) {
  go(label, 1);
  press(SNES_PAD_A);
  button(first, true);
  if (second >= 0) { button(second, true); button(second, false); }
  if (first == kGamepadBtn_Guide) SDL_Delay(300);   /* SDL holds a Guide press for a quarter second */
  button(first, false);
  pump(0);
}
static void expect(int line, const char *label, const char *k, const char *p) {
  char a[96], b[64];
  snes_controls_panel_row(row_of(label), a, sizeof(a), b, sizeof(b));
  if ((k && strcmp(a, k)) || (p && strcmp(b, p))) {
    printf("FAIL %d: %s is \"%s\" / \"%s\", expected \"%s\" / \"%s\" (note: %s)\n", line, label, a, b,
           k ? k : a, p ? p : b, snes_controls_panel_note());
    bad = 1;
  }
}
#define ROW(label, k, p) expect(__LINE__, label, k, p)
#define NOTE(part) CHECK(strstr(snes_controls_panel_note(), part), "note \"%s\" lacks \"%s\"", snes_controls_panel_note(), part)

static char *slurp(void) {
  static char s[16384];
  FILE *f = fopen(kIni, "rb");
  s[f ? fread(s, 1, sizeof(s) - 1, f) : 0] = 0;
  if (f) fclose(f);
  return s;
}
static void write_ini(const char *s) { FILE *f = fopen(kIni, "wb"); if (!f) exit(1); fputs(s, f); fclose(f); }
/* What the next start would read. */
static void restart(void) {
  memset(g_config.settings_gesture, 0, sizeof(g_config.settings_gesture));
  memset(g_config.rewind_gesture, 0, sizeof(g_config.rewind_gesture));
  ParseConfigFile(kIni);
  ConfigReloadKeyMap(kIni);
  ConfigReloadGamepadMap(kIni);
  keybinds_init_file("keybinds_test.ini");
}
static void all_rows(char *out, size_t cap) {
  char a[96], b[64];
  size_t n = 0;
  out[0] = 0;
  for (int i = 0; i < snes_controls_panel_rows(); i++) {
    const char *l = snes_controls_panel_row(i, a, sizeof(a), b, sizeof(b));
    n += (size_t)snprintf(out + n, cap - n, "%s=%s/%s\n", l, a, b);
  }
}
static void picture(const char *prefix, const char *name) {
  const uint32_t *px;
  int w, h;
  char path[1024];
  if (!prefix) return;
  snprintf(path, sizeof(path), "%s-%s.ppm", prefix, name);
  FILE *f = fopen(path, "wb");
  if (!f || !snes_overlay_panel_current()->image(&px, &w, &h)) exit(1);
  fprintf(f, "P6 %d %d 255\n", w, h);
  for (int i = 0; i < w * h; i++) {
    const uint8_t c[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
    fwrite(c, 1, 3, f);
  }
  fclose(f);
}

static const char *taken(int k) { return k == SDLK_G ? "opens the Field Guide" : NULL; }
static int exchanged(int slot) { return slot == 6 || slot == 7 ? 13 - slot : slot; }
static int changes;
/* The second action keeps the letters M and N itself. */
static int letter;
static int own_letter(int action) { return action == 1 ? letter : 0; }
static int set_own(int action, int k) {
  if (action != 1) return 0;
  letter = k == SDLK_M || k == SDLK_N ? k : 0;
  return letter != 0;
}
static void on_change(void) { changes++; }

int main(int argc, char **argv) {
  const char *prefix = argc > 1 ? argv[1] : NULL;
  static const char *const kActions[] = { "Party rotate", "Field Guide" };
  static char before[4096], after[4096];
  char text[160];
  if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) { puts(SDL_GetError()); return 70; }
  SDL_VirtualJoystickDesc d;
  SDL_INIT_INTERFACE(&d);
  d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  d.vendor_id = 0x1209; d.product_id = 2;
  d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  d.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
  d.name = "Pad";
  const SDL_JoystickID joy = SDL_AttachVirtualJoystick(&d);
  SDL_OpenGamepad(joy);
  pad = SDL_OpenJoystick(joy);
  if (!pad) { puts(SDL_GetError()); return 71; }

  remove("keybinds_test.ini");
  write_ini("# mine\n[General]\nAutosave = 1\n\n[KeyMap]\n# a comment\nTurbo = Tab\nLoad = F1, F2, F3, F4\nWindowBigger = Ctrl+Up\n"
            "\n[GamepadMap]\nControls = DpadUp, DpadDown, DpadLeft, DpadRight, Back, Start, B, A, Y, X, Lb, Rb\nSave = Back+L3, Back+R3\n");
  ConfigUseSettingsMenuDefaults();
  ConfigEnableInputActions(2);
  ConfigEnableStateMenuPadBinding();
  restart();
  g_config.state_menu_pad_binding = 1000 + (1 << 7) + (1 << 8);
  g_config.input_action_key[0] = SDL_SCANCODE_E;
  g_config.input_action_pad[0] = kGamepadBtn_R3 + 1;
  SnesControlsTitle title = { .action_default = { { SDL_SCANCODE_E, kGamepadBtn_R3 + 1 } }, .key_taken = taken, .changed = on_change };
  SnesControlsHost host = { .title = &title, .action_labels = kActions, .action_count = 2, .state_pad_editable = 1 };
  id = snes_controls_panel_register(&host);
  open_page();

  ROW("A", "X", "B"); ROW("Select", NULL, "Back");
  ROW("Fast-forward", "Tab", ""); ROW("These settings", "Escape", "Back+Lb"); ROW("Rewind", "F8", "Back+R3");
  ROW("Save-state list", "F7", "L3+R3"); ROW("Party rotate", "E", "R3"); ROW("Field Guide", "", "");
  ROW("Load state 1", "F1", ""); ROW("Save state 1", "Shift+F1", "Back+L3");
  all_rows(before, sizeof(before));
  snes_controls_panel_hint(text, sizeof(text));
  CHECK(!strcmp(text, "Esc or Select+LB: settings and controls. Tab: fast-forward."), "hint: %s", text);
  picture(prefix, "top");

  /* Keyboard: the game's buttons. */
  set_key("A", SDLK_Q, 0); ROW("A", "Q", "B");
  CHECK(changes == 1, "changes %d", changes);
  set_key("A", SDLK_Z, 0); ROW("A", "Z", NULL); ROW("B", "Q", NULL); NOTE("changed places");
  set_key("X", SDLK_TAB, 0); ROW("X", "Tab", NULL); ROW("Fast-forward", "", NULL); NOTE("Fast-forward has none now");
  set_key("Y", SDLK_E, 0); ROW("Y", "E", NULL); ROW("Party rotate", "", "R3");
  set_key("L", SDLK_ESCAPE, 0); NOTE("nothing changed");
  set_key("R", SDLK_G, 0); NOTE("opens the Field Guide");
  /* Hotkeys. X no longer plays, so it is free although [KeyMap] still has it as a control. */
  set_key("Fast-forward", SDLK_X, 0); ROW("Fast-forward", "X", NULL);
  set_key("Fast-forward", SDLK_Z, 0); ROW("Fast-forward", "X", NULL); NOTE("The game uses that key for A");
  set_key("Fast-forward", SDLK_F7, 0); ROW("Fast-forward", "F7", NULL); ROW("Save-state list", "", NULL);
  set_key("Rewind", SDLK_F2, 0); ROW("Rewind", "F2", NULL); ROW("Load state 1", "F1", NULL); NOTE("Load state 2");
  set_key("Rewind", SDLK_F12, 0); ROW("Rewind", "F12", NULL);          /* an old release's key, chosen on purpose */
  set_key("Rewind", SDLK_R, SDL_KMOD_LSHIFT); ROW("Rewind", "Shift+R", NULL);
  set_key("Rewind", SDLK_COMMA, 0); ROW("Rewind", "Shift+R", NULL); NOTE("cannot be used");
  set_key("Pause", SDLK_ESCAPE, 0); ROW("Pause", "P", NULL);
  set_key("These settings", SDLK_F10, 0); ROW("These settings", "F10", NULL);
  set_key("Pause", SDLK_F10, 0); ROW("Pause", "P", NULL); NOTE("Move that one first");
  set_key("These settings", SDLK_ESCAPE, 0); ROW("These settings", "Escape", NULL);
  go("These settings", 0); press(SNES_PAD_X); ROW("These settings", "Escape", NULL); NOTE("need a key");
  go("Pause", 0); press(SNES_PAD_X); ROW("Pause", "", NULL);
  set_key("Field Guide", SDLK_H, 0); ROW("Field Guide", "H", NULL);

  /* Controller. */
  set_pad("A", kGamepadBtn_A, -1); ROW("A", NULL, "A"); ROW("B", NULL, "B"); NOTE("changed places");
  set_pad("Fast-forward", kGamepadBtn_L1, -1); ROW("Fast-forward", NULL, ""); NOTE("hold two together");
  set_pad("Fast-forward", kGamepadBtn_Back, kGamepadBtn_X); ROW("Fast-forward", NULL, "Back+X");
  CHECK(FindCmdForGamepadButton(kGamepadBtn_X, 1u << kGamepadBtn_Back | 1u << kGamepadBtn_X) == kKeys_Turbo, "Back+X");
  set_pad("Pause", kGamepadBtn_Back, kGamepadBtn_L1); ROW("Pause", NULL, ""); NOTE("Move that one first");
  set_pad("Pause", kGamepadBtn_L1, kGamepadBtn_Back); ROW("Pause", NULL, "");      /* the pair in the other order */
  set_pad("These settings", kGamepadBtn_Guide, -1); ROW("These settings", NULL, "Guide");
  CHECK(!strcmp(g_config.settings_gesture, "none"), "gesture %s", g_config.settings_gesture);
  set_pad("Pause", kGamepadBtn_Back, kGamepadBtn_L1); ROW("Pause", NULL, "Back+Lb");
  set_pad("Save-state list", kGamepadBtn_R3, -1); ROW("Save-state list", NULL, "R3"); ROW("Party rotate", NULL, "");
  CHECK(g_config.state_menu_pad_binding == -1 && !g_config.input_action_key[0] && g_config.input_action_pad[0] == -1, "cleared");
  set_pad("Field Guide", kGamepadBtn_L3, -1); ROW("Field Guide", "H", "L3");
  set_pad("Save state 1", kGamepadBtn_Back, kGamepadBtn_Y);
  CHECK(strstr(slurp(), "Save = Back+Y, Back+R3\n"), "the second slot's button stays");
  go("Rewind", 1); press(SNES_PAD_X); ROW("Rewind", "Shift+R", ""); NOTE("no button");
  go("B", 1); press(SNES_PAD_X); ROW("B", NULL, "B"); NOTE("The game needs");
  go("B", 1); press(SNES_PAD_A); picture(prefix, "asking");
  now += 9000; pump(0); NOTE("nothing changed");

  /* The next start finds it all, and the player's own lines. */
  all_rows(before + 2048, 2048);
  restart();
  all_rows(after, sizeof(after));
  CHECK(!strcmp(before + 2048, after), "after a restart:\n%s\nnot\n%s", after, before + 2048);
  CHECK(strstr(slurp(), "# mine\n") && strstr(slurp(), "# a comment\n") && strstr(slurp(), "Autosave = 1\n"), "lines kept");

  /* Everything back, asked twice. */
  go("Everything back to default", 0);
  press(SNES_PAD_A); NOTE("Press again");
  all_rows(after, sizeof(after)); CHECK(!strcmp(before + 2048, after), "one press resets nothing");
  press(SNES_PAD_A); NOTE("back to default");
  all_rows(after, sizeof(after));
  /* Only the save slot's button differs: it was the player's own, not a default. */
  ROW("Save state 1", "Shift+F1", "");
  char *own = strstr(before, "Back+L3");
  memmove(own, own + 7, strlen(own + 7) + 1);
  CHECK(!strcmp(before, after), "after the reset:\n%s\nnot\n%s", after, before);
  CHECK(strstr(slurp(), "WindowBigger = Ctrl+Up\n"), "a key without a default stays");
  restart();
  all_rows(after, sizeof(after));
  CHECK(!strcmp(before, after), "after the reset and a restart:\n%s", after);

  /* A title's own exchange of A and B, and a save-state pair that cannot be moved. */
  snes_overlay_panel_end();
  snes_overlay_panel_clear();
  title = (SnesControlsTitle){ .own_key = own_letter, .set_own_key = set_own, .state_pad_default = 2040, .action_default = { { 0, 0 }, { SDL_SCANCODE_M, 0 } } };
  host = (SnesControlsHost){ .title = &title, .action_labels = kActions, .action_count = 2, .state_pad_editable = 1 };
  id = snes_controls_panel_register(&host);
  open_page();
  CHECK(snes_controls_panel_is_open(), "open");
  set_key("Field Guide", SDLK_N, 0); ROW("Field Guide", "N", NULL);
  CHECK(letter == SDLK_N && !g_config.input_action_key[1], "the title keeps N");
  set_key("Party rotate", SDLK_N, 0); ROW("Party rotate", "N", NULL); ROW("Field Guide", "", NULL); NOTE("Field Guide has none now");
  set_key("Field Guide", SDLK_H, 0); ROW("Field Guide", "H", NULL); CHECK(!letter, "H is not the title's");
  set_key("Field Guide", SDLK_M, 0); set_key("Rewind", SDLK_M, 0); ROW("Rewind", "M", NULL); ROW("Field Guide", "", NULL);
  go("Everything back to default", 0); press(SNES_PAD_A); press(SNES_PAD_A);
  ROW("Field Guide", "M", ""); ROW("Party rotate", "", ""); ROW("Save-state list", "F7", "Back+Rb");
  snes_overlay_panel_end();
  CHECK(!snes_controls_panel_is_open(), "closed");
  snes_overlay_panel_clear();
  title = (SnesControlsTitle){ .pad_slot = exchanged };
  host = (SnesControlsHost){ .title = &title, .launcher_pair = 1 };
  id = snes_controls_panel_register(&host);
  open_page();
  ROW("A", NULL, "A"); ROW("B", NULL, "B"); ROW("Save-state list", NULL, "Back+Rb");
  set_pad("A", kGamepadBtn_L2 - 1, -1);                       /* D-pad right: changes places with Right */
  ROW("A", NULL, "DpadRight"); ROW("Right", NULL, "A"); ROW("B", NULL, "B");
  set_pad("Pause", kGamepadBtn_Back, kGamepadBtn_R1); ROW("Pause", NULL, ""); NOTE("opens the save states");
  set_pad("Pause", kGamepadBtn_Back, kGamepadBtn_L3); ROW("Pause", NULL, ""); NOTE("opens the launcher");
  go("Save-state list", 1); press(SNES_PAD_X); NOTE("always works");
  press(SNES_PAD_B);
  CHECK(!snes_overlay_panel_is_up(), "B closes");
  snes_overlay_panel_end();
  if (!bad) puts("controls_panel_test: OK");
  return bad;
}
