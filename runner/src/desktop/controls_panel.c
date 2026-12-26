/* The Controls page of the in-game settings menu; see controls_panel.h.
 *
 * It began as Breath of Fire II's own page. A change counts at once and is
 * saved at once, where the engine and a port's launcher keep it:
 *
 *   keybinds.ini [player1]                the Super Nintendo buttons on the keyboard
 *   config.ini [KeyMap]                   the hotkeys
 *   config.ini [GamepadMap]               the Super Nintendo buttons and the shortcuts on a controller
 *   config.ini [Controller] ActionN...    the title's own actions
 *   config.ini [Controller] ...Gesture,   the built-in pairs (Select+L, Select+R3, the save-state list's). One stays in
 *              SaveStateMenuPad           charge until its row gets another button, and is off from then on.
 *
 * What cannot go wrong: a game button always keeps a key and a button (two
 * that want the same one change places, and a shortcut never takes one from
 * the game); the key and the button for the settings can be moved but not
 * lost; Esc and eight seconds without a press both leave a row as it was.
 *
 * Presses are taken from SDL's own events (an event watch), because the host
 * hands a panel only the Super Nintendo word. */
#include "controls_panel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "host_main.h"
#include "host_pad_binding.h"
#include "keybinds.h"
#include "sdl_compat.h"
#include "snes_overlay_draw.h"
#include "snes_overlay_panel.h"

enum { kW = 512, kH = 448, kTop = 72, kRowH = 24, kShown = 12, kWaitMs = 8000 };
enum { kGameButtons = 12, kMaxRows = 32, kPadButtons = kGamepadBtn_Count };
enum { COL_KEY, COL_PAD };
/* The first twelve rows are the game's buttons, in the order of keybinds.ini. */
enum { BTN_L = 4, BTN_R = 5, BTN_SELECT = 7 };

typedef enum RowKind { kRow_Button, kRow_Command, kRow_Action, kRow_Reset, kRow_Close } RowKind;
typedef struct Row {
  RowKind kind;
  const char *label;        /* in the list */
  const char *name;         /* in a sentence */
  int id;                   /* Button: 0..11; Command: kKeys_*; Action: 0..2 */
  const char *line;         /* Command: its [GamepadMap] name */
} Row;

static const struct { const char *name; int slot; } kButtons[kGameButtons] = {
  /* slot: the place in [GamepadMap] Controls */
  { "A", 6 }, { "B", 7 }, { "X", 8 }, { "Y", 9 }, { "L", 10 }, { "R", 11 },
  { "Start", 5 }, { "Select", 4 }, { "Up", 0 }, { "Down", 1 }, { "Left", 2 }, { "Right", 3 },
};

static const Row kCommands[] = {
  { kRow_Command, "Fast-forward", "Fast-forward", kKeys_Turbo, "Turbo" },
  { kRow_Command, "Rewind", "Rewind", kKeys_Rewind, "Rewind" },
  { kRow_Command, "These settings", "The settings", kKeys_SettingsMenu, "SettingsMenu" },
  { kRow_Command, "Save-state list", "Save-state list", kKeys_SaveStateMenu, "SaveStateMenu" },
  { kRow_Command, "Save state 1", "Save state 1", kKeys_Save, "Save" },
  { kRow_Command, "Load state 1", "Load state 1", kKeys_Load, "Load" },
  { kRow_Command, "Pause", "Pause", kKeys_PauseDimmed, "PauseDimmed" },
#if !defined(__ANDROID__)
  { kRow_Command, "Fullscreen", "Fullscreen", kKeys_Fullscreen, "Fullscreen" },
  { kRow_Command, "Screenshot", "Screenshot", kKeys_Screenshot, "Screenshot" },
#endif
  { kRow_Command, "Report a problem", "Report a problem", kKeys_ReportProblem, "ReportProblem" },
};

static const char kDefaultControls[] = "DpadUp, DpadDown, DpadLeft, DpadRight, Back, Start, B, A, Y, X, Lb, Rb";
/* As [GamepadMap] spells them, in the order of kGamepadBtn_ (and of SDL's buttons up to the D-pad). */
static const char *const kPadNames[kPadButtons] = { "A", "B", "X", "Y", "Back", "Guide", "Start", "L3", "R3", "Lb", "Rb",
                                                    "DpadUp", "DpadDown", "DpadLeft", "DpadRight", "L2", "R2" };

typedef struct Pad { int mod, btn; } Pad;            /* -1 is none; mod is the one held first */
static const Pad kNone = { -1, -1 };

static SnesControlsHost s_host;
static SnesControlsTitle s_title;
static Row s_rows[kMaxRows];
static int s_count;

static uint32_t s_px[kW * kH];
static int s_open, s_close, s_watching;
static int s_row, s_col, s_first, s_asked_reset;     /* s_first: the row at the top of the list */
static uint32_t s_prev, s_repeat_at, s_now, s_until;
static char s_note[192];
/* Taking a press: which device is listened to, and what came. */
static int s_taking, s_quiet;                        /* s_quiet: what was just pressed is not a press on the page */
static int s_got_key, s_got_mod, s_mod_key, s_cancel;
static SDL_Scancode s_got_scan;
static uint32_t s_held, s_stale;                     /* controller buttons down; those that were down before the question */
static int s_order[2];
static Pad s_got_pad;

static const char *config_file(void) { return snesrecomp_desktop_config_path(); }

static int failed(void) {
  snprintf(s_note, sizeof(s_note), "Could not be saved. Is the game's folder read-only?");
  return 0;
}

static int controller_set(const char *key, const char *value) {
  return snesrecomp_desktop_config_set("Controller", key, value) == 1 ? 1 : failed();
}

static int action_set(int action, const char *what, int value) {
  char key[16], number[16];
  snprintf(key, sizeof(key), "Action%d%s", action + 1, what);
  snprintf(number, sizeof(number), "%d", value);
  return controller_set(key, number);
}

/* ---- comma lists --------------------------------------------------------- */

static int same_text(const char *a, const char *b, size_t n) {
  if (strlen(b) != n) return 0;
  for (size_t i = 0; i < n; i++) {
    const int x = a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : a[i], y = b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i];
    if (x != y) return 0;
  }
  return 1;
}

/* Entry `i` of a comma list, blanks cut. Returns whether the list has it. */
static int list_get(const char *list, int i, char *out, size_t cap) {
  const char *p = list;
  for (; i > 0; i--) {
    p = strchr(p, ',');
    if (!p) { out[0] = 0; return 0; }
    p++;
  }
  size_t n = strcspn(p, ",");
  while (n && (*p == ' ' || *p == '\t')) { p++; n--; }
  while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
  snprintf(out, cap, "%.*s", (int)n, p);
  return 1;
}

/* The list with entry `i` changed; the list grows to hold it. */
static void list_set(const char *list, int i, const char *value, char *out, size_t cap) {
  char one[96];
  size_t n = 0;
  out[0] = 0;
  for (int k = 0; k < 24; k++) {
    const int there = list_get(list, k, one, sizeof(one));
    if (!there && k > i) break;
    n += (size_t)snprintf(out + n, cap - n, "%s%s", k ? ", " : "", k == i ? value : one);
    if (n >= cap) { out[cap - 1] = 0; return; }
  }
}

/* ---- keyboard ------------------------------------------------------------ */

static SDL_Keycode key_of_scan(SDL_Scancode sc) {
#if SNESRECOMP_SDL3
  return SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
#else
  return SDL_GetKeyFromScancode(sc);
#endif
}

/* The name on this keyboard of the key at a place on it. */
static void scan_label(int sc, char *out, size_t cap) {
  const char *n = "";
  if (sc > 512 && sc <= 517) { snprintf(out, cap, "Mouse %d", sc - 512); return; }
  if (sc > SDL_SCANCODE_UNKNOWN && sc < SDL_SCANCODE_COUNT) {
    n = SDL_GetKeyName(key_of_scan((SDL_Scancode)sc));
    if (!n || !n[0]) n = SDL_GetScancodeName((SDL_Scancode)sc);
  }
  snprintf(out, cap, "%s", n ? n : "");
}

static int own_key(int action) { return s_title.own_key ? s_title.own_key(action) : 0; }

/* An action's key, or none (0, 0): in the title's own file or in config.ini. */
static int action_key_set(int action, int scan, SDL_Keycode key) {
  const int kept = s_title.set_own_key && s_title.set_own_key(action, (int)key);
  return action_set(action, "Key", kept ? 0 : scan);
}

static void key_text(const Row *r, char *out, size_t cap) {
  out[0] = 0;
  if (r->kind == kRow_Button) scan_label((int)keybinds_get_button(1, r->id), out, cap);
  else if (r->kind == kRow_Action) {
    const int own = own_key(r->id);
    if (own) snprintf(out, cap, "%s", SDL_GetKeyName((SDL_Keycode)own));
    else scan_label(g_config.input_action_key[r->id], out, cap);
  }
  else if (r->kind == kRow_Command) {
    SDL_Keycode key;
    int mod;
    if (ConfigKeyOfCmd(r->id, &key, &mod)) ConfigKeyText(key, mod, out, cap);
  }
}

static const char *command_name(int cmd, char *out, size_t cap) {
  for (int i = 0; i < s_count; i++)
    if (s_rows[i].kind == kRow_Command && s_rows[i].id == cmd) return s_rows[i].name;
  if (cmd > kKeys_Save && cmd <= kKeys_Save_Last) snprintf(out, cap, "Save state %d", cmd - kKeys_Save + 1);
  else if (cmd > kKeys_Load && cmd <= kKeys_Load_Last) snprintf(out, cap, "Load state %d", cmd - kKeys_Load + 1);
  else switch (cmd) {
    case kKeys_Reset: return "Reset";
    case kKeys_Pause: return "Pause";
    case kKeys_WindowBigger: return "Bigger window";
    case kKeys_WindowSmaller: return "Smaller window";
    case kKeys_DisplayPerf: return "Frame rate";
    case kKeys_ToggleRenderer: return "Renderer";
    case kKeys_ToggleWidescreen: return "Widescreen";
    case kKeys_VolumeUp: return "Volume up";
    case kKeys_VolumeDown: return "Volume down";
    case kKeys_OpenLauncher: return "Launcher";
    default: return ConfigCmdName(cmd, out, cap);
  }
  return out;
}

/* Takes a key from the hotkey that has it. 0 when that one must keep it, or
 * the file cannot be written. `lost` gets its name. */
static int free_hotkey(SDL_Keycode key, int mod, int mine, char *lost, size_t cap) {
  char name[48];
  const int cmd = FindCmdForSdlKey(key, (SDL_Keymod)mod);
  /* A game control in [KeyMap] plays no part: keybinds.ini has the keyboard. */
  if (!cmd || cmd == mine || ConfigSeatForControl(cmd) >= 0) return 1;
  if (cmd == kKeys_SettingsMenu) {
    snprintf(s_note, sizeof(s_note), "That key opens these settings. Move that one first.");
    return 0;
  }
  snprintf(lost, cap, "%s", command_name(cmd, name, sizeof(name)));
  return ConfigFreeKey(config_file(), key, mod) ? 1 : failed();
}

static int free_action_key(int sc, SDL_Keycode key, int mine, char *lost, size_t cap) {
  for (int i = kGameButtons; i < s_count; i++) {
    const Row *r = &s_rows[i];
    if (r->kind != kRow_Action || r->id == mine ||
        (g_config.input_action_key[r->id] != sc && own_key(r->id) != (int)key)) continue;
    if (!action_key_set(r->id, 0, 0)) return 0;
    snprintf(lost, cap, "%s", r->name);
  }
  return 1;
}

static void now_is(const Row *r, const char *what, const char *lost) {
  if (lost[0]) snprintf(s_note, sizeof(s_note), "%s: %s. %s has none now.", r->name, what, lost);
  else snprintf(s_note, sizeof(s_note), "%s: %s.", r->name, what);
}

static int bind_key(const Row *r, SDL_Scancode sc, SDL_Keycode key, int mod) {
  char lost[64] = "", label[96];
  const char *name = SDL_GetScancodeName(sc);
  const int plain = r->kind != kRow_Command;
  if (sc == SDL_SCANCODE_UNKNOWN || !name || !name[0]) goto unusable;
  if (plain) mod = 0;
  if (!mod && s_title.key_taken && (name = s_title.key_taken((int)key)) != NULL) {
    snprintf(s_note, sizeof(s_note), "That key %s. Pick another one.", name);
    return 0;
  }
  if (r->kind == kRow_Button) {
    const SDL_Scancode old = keybinds_get_button(1, r->id);
    int other = -1;
    for (int i = 0; i < kGameButtons; i++) if (i != r->id && keybinds_get_button(1, i) == sc) other = i;
    if (other < 0) {
      if (!free_hotkey(key, 0, 0, lost, sizeof(lost)) || !free_action_key((int)sc, key, -1, lost, sizeof(lost))) return 0;
    } else keybinds_set_button(1, other, old);
    keybinds_set_button(1, r->id, sc);
    keybinds_save();
    scan_label((int)sc, label, sizeof(label));
    now_is(r, label, lost);
    if (other >= 0) snprintf(s_note, sizeof(s_note), "%s and %s changed places.", r->name, s_rows[other].name);
    return 1;
  }
  if (!mod) for (int i = 0; i < kGameButtons; i++)
    if (keybinds_get_button(1, i) == sc) {
      snprintf(s_note, sizeof(s_note), "The game uses that key for %s. Pick another one.", s_rows[i].name);
      return 0;
    }
  if (r->kind == kRow_Action) {
    if (!free_hotkey(key, 0, 0, lost, sizeof(lost)) || !free_action_key((int)sc, key, r->id, lost, sizeof(lost)) ||
        !action_key_set(r->id, (int)sc, key)) return 0;
    scan_label((int)sc, label, sizeof(label));
    now_is(r, label, lost);
    return 1;
  }
  ConfigKeyText(key, mod, label, sizeof(label));
  if (!label[0] || strpbrk(label, ",#")) goto unusable;   /* the file could not hold it */
  if (!free_hotkey(key, mod, r->id, lost, sizeof(lost)) || (!mod && !free_action_key((int)sc, key, -1, lost, sizeof(lost)))) return 0;
  if (!ConfigBindKey(config_file(), r->id, key, mod)) {
    snprintf(s_note, sizeof(s_note), "That key did not take. Pick another one.");
    return 0;
  }
  now_is(r, label, lost);
  return 1;
unusable:
  snprintf(s_note, sizeof(s_note), "That key cannot be used here. Pick another one.");
  return 0;
}

/* ---- controller ---------------------------------------------------------- */

static int same_pad(Pad a, Pad b) {
  return a.btn >= 0 && ((a.btn == b.btn && a.mod == b.mod) || (a.mod >= 0 && a.btn == b.mod && a.mod == b.btn));
}

static Pad parse_pad(const char *s) {
  Pad p = kNone;
  for (;;) {
    int hit = -1;
    size_t n = strcspn(s, "+");
    const char *next = s[n] ? s + n + 1 : NULL;
    while (n && (*s == ' ' || *s == '\t')) { s++; n--; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    for (int i = 0; i < kPadButtons; i++) if (same_text(s, kPadNames[i], n)) hit = i;
    if (same_text(s, "L1", n)) hit = kGamepadBtn_L1;
    if (same_text(s, "R1", n)) hit = kGamepadBtn_R1;
    if (hit < 0) return kNone;
    if (!next) { p.btn = hit; return p; }
    if (p.mod >= 0) return kNone;                    /* three at once: by hand only */
    p.mod = hit;
    s = next;
  }
}

static void pad_word(Pad p, char *out, size_t cap) {
  if (p.btn < 0) out[0] = 0;
  else snprintf(out, cap, "%s%s%s", p.mod >= 0 ? kPadNames[p.mod] : "", p.mod >= 0 ? "+" : "", kPadNames[p.btn]);
}

/* [Controller]'s number for a binding (host_pad_binding.h): SDL's button plus
 * one, 109 and 111 for the triggers, 1000 and a bit for each of a pair. */
static int pad_code(Pad p) {
  if (p.btn < 0) return -1;
  if (p.mod >= 0) return 1000 + (1 << p.mod) + (1 << p.btn);
  return p.btn == kGamepadBtn_L2 ? 109 : p.btn == kGamepadBtn_R2 ? 111 : p.btn + 1;
}

static Pad pad_of_code(int code) {
  Pad p = kNone;
  if (code <= 0) return p;
  if (code < 1000) {
    for (int i = 0; i < kPadButtons; i++) if (pad_code((Pad){ -1, i }) == code) p.btn = i;
    return p;
  }
  for (int i = 0; i <= kGamepadBtn_DpadRight; i++) {
    if (!((code - 1000) >> i & 1)) continue;
    if (p.btn >= 0 && p.mod >= 0) return kNone;      /* three at once */
    if (p.btn >= 0) p.mod = p.btn;
    p.btn = i;
  }
  return p;
}

static int slot_of(int button) {
  const int slot = kButtons[button].slot;
  return s_title.pad_slot ? s_title.pad_slot(slot) : slot;
}

static void controls_line(char *out, size_t cap) {
  if (!snesrecomp_desktop_config_get("GamepadMap", "Controls", out, cap) || !out[0]) snprintf(out, cap, "%s", kDefaultControls);
}

static Pad button_pad(int button) {
  char line[512], one[64];
  controls_line(line, sizeof(line));
  list_get(line, slot_of(button), one, sizeof(one));
  return parse_pad(one);
}

/* The engine's own pair for a command, while it is in charge. */
static const char *gesture_key(int cmd) {
  return cmd == kKeys_SettingsMenu ? "SettingsGesture" : cmd == kKeys_Rewind ? "RewindGesture" : NULL;
}
static const char *gesture_normal(int cmd) { return cmd == kKeys_SettingsMenu ? "Select+L" : "Select+R3"; }

static Pad gesture_pad(const char *text) {
  int two[2] = { -1, -1 };
  const char *plus = strchr(text, '+');
  if (!plus) return kNone;
  for (int k = 0; k < 2; k++) {
    const char *at = k ? plus + 1 : text;
    size_t n = k ? strlen(at) : (size_t)(plus - text);
    while (n && *at == ' ') { at++; n--; }
    while (n && at[n - 1] == ' ') n--;
    if (same_text(at, "L3", n)) two[k] = kGamepadBtn_L3;
    else if (same_text(at, "R3", n)) two[k] = kGamepadBtn_R3;
    else if (same_text(at, "Back", n)) two[k] = button_pad(BTN_SELECT).btn;
    else for (int i = 0; i < kGameButtons; i++) if (same_text(at, kButtons[i].name, n)) two[k] = button_pad(i).btn;
  }
  return two[0] >= 0 && two[1] >= 0 ? (Pad){ two[0], two[1] } : kNone;
}

static Pad built_in(int cmd) {
  if (cmd == kKeys_SaveStateMenu)
    return s_host.state_pad_editable ? pad_of_code(g_config.state_menu_pad_binding) : gesture_pad("Select+R");
  if (!gesture_key(cmd)) return kNone;
  const char *text = cmd == kKeys_SettingsMenu ? g_config.settings_gesture : g_config.rewind_gesture;
  return gesture_pad(text[0] ? text : gesture_normal(cmd));
}

static int built_in_off(int cmd) {
  if (cmd == kKeys_SaveStateMenu)
    return !s_host.state_pad_editable || g_config.state_menu_pad_binding <= 0 || controller_set("SaveStateMenuPad", "-1");
  const char *key = gesture_key(cmd);
  return !key || built_in(cmd).btn < 0 || controller_set(key, "none");
}

static Pad pad_get(const Row *r) {
  char line[512], one[64];
  if (r->kind == kRow_Button) return button_pad(r->id);
  if (r->kind == kRow_Action) return pad_of_code(g_config.input_action_pad[r->id]);
  if (r->kind != kRow_Command) return kNone;
  if (snesrecomp_desktop_config_get("GamepadMap", r->line, line, sizeof(line))) {
    list_get(line, 0, one, sizeof(one));
    const Pad p = parse_pad(one);
    if (p.btn >= 0) return p;
  }
  return built_in(r->id);
}

static int write_pad_line(const char *key, const char *value) {
  const int ok = ConfigWritePadLine(config_file(), key, value);
  if (s_title.reload_pad) s_title.reload_pad();
  else ConfigReloadGamepadMap(config_file());
  return ok ? 1 : failed();
}

static int pad_put(const Row *r, Pad p) {
  char line[512] = "", out[640], word[32], rest[64];
  pad_word(p, word, sizeof(word));
  if (r->kind == kRow_Action) return action_set(r->id, "Pad", pad_code(p));
  if (r->kind == kRow_Button) {
    controls_line(line, sizeof(line));
    list_set(line, slot_of(r->id), word, out, sizeof(out));
    return write_pad_line("Controls", out);
  }
  if (same_pad(built_in(r->id), p)) word[0] = 0;     /* the engine's own pair does it already */
  else if (!built_in_off(r->id)) return 0;
  const int had = snesrecomp_desktop_config_get("GamepadMap", r->line, line, sizeof(line));
  if (!had && !word[0]) return 1;
  /* The other save slots' buttons, set by hand, stay. */
  const int more = (r->id == kKeys_Save || r->id == kKeys_Load) && list_get(line, 1, rest, sizeof(rest));
  list_set(more ? line : "", 0, word, out, sizeof(out));
  return write_pad_line(r->line, out);
}

/* What the buttons are called on the controller in use. */
static const char *pad_label(int btn) {
  static const char *const kXbox[kPadButtons] = { "A", "B", "X", "Y", "Select", "Guide", "Start", "L3", "R3", "LB", "RB",
                                                  "D-pad up", "D-pad down", "D-pad left", "D-pad right", "LT", "RT" };
#if SNESRECOMP_SDL3
  int n = 0;
  const char *own = NULL;
  SDL_JoystickID *all = SDL_GetGamepads(&n);
  SDL_Gamepad *pad = NULL;
  for (int i = 0; all && i < n && !pad; i++) pad = SDL_GetGamepadFromID(all[i]);   /* the ones the host opened */
  SDL_free(all);
  const SDL_GamepadType type = pad ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN;
  const int sony = type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
  const int nintendo = type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
  if (btn >= 0 && btn < 4 && pad) switch (SDL_GetGamepadButtonLabel(pad, (SDL_GamepadButton)btn)) {
  case SDL_GAMEPAD_BUTTON_LABEL_A: own = "A"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_B: own = "B"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_X: own = "X"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_Y: own = "Y"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_CROSS: own = "Cross"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: own = "Circle"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: own = "Square"; break;
  case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: own = "Triangle"; break;
  default: break;
  }
  if (own) return own;
  if (sony || nintendo) switch (btn) {
  case kGamepadBtn_L1: return sony ? "L1" : "L";
  case kGamepadBtn_R1: return sony ? "R1" : "R";
  case kGamepadBtn_L2: return sony ? "L2" : "ZL";
  case kGamepadBtn_R2: return sony ? "R2" : "ZR";
  default: break;
  }
#endif
  return btn >= 0 && btn < kPadButtons ? kXbox[btn] : "";
}

static void pad_text(Pad p, char *out, size_t cap) {
  if (p.btn < 0) out[0] = 0;
  else if (p.mod < 0) snprintf(out, cap, "%s", pad_label(p.btn));
  else {
    char a[24];
    snprintf(a, sizeof(a), "%s", pad_label(p.mod));
    snprintf(out, cap, "%s+%s", a, pad_label(p.btn));
  }
}

static int bind_pad(const Row *r, Pad p) {
  char label[64], lost[64] = "";
  if (r->kind != kRow_Command) p.mod = -1;
  pad_text(p, label, sizeof(label));
  if (r->kind == kRow_Button) {
    const Pad old = pad_get(r);
    for (int i = 0; i < kGameButtons; i++)
      if (i != r->id && same_pad(button_pad(i), p)) {
        if (!pad_put(&s_rows[i], old) || !pad_put(r, p)) return 0;
        snprintf(s_note, sizeof(s_note), "%s and %s changed places.", r->name, s_rows[i].name);
        return 1;
      }
  } else if (p.mod < 0) {
    for (int i = 0; i < kGameButtons; i++)
      if (same_pad(button_pad(i), p)) {
        snprintf(s_note, sizeof(s_note), r->kind == kRow_Action ? "The game uses that for %s. Pick another one."
                 : "The game uses that for %s. Pick another one, or hold two together.", s_rows[i].name);
        return 0;
      }
  } else {
    const char *what = NULL;
    if (s_host.launcher_pair && same_pad(gesture_pad(g_config.launcher_gesture[0] ? g_config.launcher_gesture : "Select+L3"), p))
      what = "opens the launcher";
    else if (r->id != kKeys_SaveStateMenu && !s_host.state_pad_editable && same_pad(built_in(kKeys_SaveStateMenu), p))
      what = "opens the save states";
    if (what) { snprintf(s_note, sizeof(s_note), "%s already %s. Pick another pair.", label, what); return 0; }
  }
  for (int i = kGameButtons; i < s_count; i++) {
    const Row *other = &s_rows[i];
    if (other == r || !same_pad(pad_get(other), p)) continue;
    if (other->kind == kRow_Command && other->id == kKeys_SettingsMenu) {
      snprintf(s_note, sizeof(s_note), "%s opens these settings. Move that one first.", label);
      return 0;
    }
    if (!pad_put(other, kNone)) return 0;
    snprintf(lost, sizeof(lost), "%s", other->name);
  }
  if (!pad_put(r, p)) return 0;
  now_is(r, label, lost);
  return 1;
}

/* ---- both ---------------------------------------------------------------- */

static void changed(void) { if (s_title.changed) s_title.changed(); }

static void clear_cell(void) {
  const Row *r = &s_rows[s_row];
  if (r->kind == kRow_Reset || r->kind == kRow_Close) return;
  if (r->kind == kRow_Button) {
    snprintf(s_note, sizeof(s_note), "The game needs %s. Pick another one instead.", r->name);
    return;
  }
  if (r->kind == kRow_Command && r->id == kKeys_SettingsMenu) {
    snprintf(s_note, sizeof(s_note), "These settings need a %s. Pick another one instead.", s_col == COL_PAD ? "button" : "key");
    return;
  }
  if (s_col == COL_PAD) {
    if (!pad_put(r, kNone)) return;
    char still[64];
    pad_text(pad_get(r), still, sizeof(still));
    if (still[0]) snprintf(s_note, sizeof(s_note), "%s: %s always works.", r->name, still);
    else now_is(r, "no button", "");
  } else {
    if (r->kind == kRow_Action ? !action_key_set(r->id, 0, 0)
                               : !ConfigBindKey(config_file(), r->id, SDLK_UNKNOWN, 0)) { failed(); return; }
    now_is(r, "no key", "");
  }
  changed();
}

static void reset_all(void) {
  char number[16], line[512];
  int ok = 1;
  keybinds_reset_player(1);
  keybinds_save();
  ok &= ConfigResetKeys(config_file());
  for (int i = 0; i < s_count; i++) {
    const Row *r = &s_rows[i];
    if (r->kind == kRow_Command && snesrecomp_desktop_config_get("GamepadMap", r->line, line, sizeof(line)))
      ok &= ConfigWritePadLine(config_file(), r->line, "");
    if (r->kind != kRow_Action) continue;
    const int scan = s_title.action_default[r->id].key;
    ok &= action_key_set(r->id, scan, scan ? key_of_scan((SDL_Scancode)scan) : 0);
    ok &= action_set(r->id, "Pad", s_title.action_default[r->id].pad);
  }
  ok &= write_pad_line("Controls", kDefaultControls);
  ok &= controller_set("SettingsGesture", gesture_normal(kKeys_SettingsMenu));
  ok &= controller_set("RewindGesture", gesture_normal(kKeys_Rewind));
  if (s_host.state_pad_editable) {
    snprintf(number, sizeof(number), "%d", s_title.state_pad_default ? s_title.state_pad_default : SNES_HOST_STATE_MENU_PAD_DEFAULT);
    ok &= controller_set("SaveStateMenuPad", number);
  }
  if (s_title.on_reset) s_title.on_reset();
  if (ok) snprintf(s_note, sizeof(s_note), "Every key and button is back to default.");
  else failed();
  changed();
}

static int pad_there(void) {
  if (s_held) return 1;
#if SNESRECOMP_SDL3
  int n = 0;
  SDL_free(SDL_GetJoysticks(&n));
  return n > 0;
#else
  return SDL_NumJoysticks() > 0;
#endif
}

static void take(void) {
  const Row *r = &s_rows[s_row];
  s_note[0] = 0;
  if (r->kind == kRow_Close) { s_close = 1; return; }
  if (r->kind == kRow_Reset) {
    if (s_asked_reset) reset_all();
    else snprintf(s_note, sizeof(s_note), "This resets every key and button. Press again to do it.");
    s_asked_reset ^= 1;
    return;
  }
  if (s_col == COL_PAD && !pad_there()) { snprintf(s_note, sizeof(s_note), "No controller is connected."); return; }
  s_taking = 1;
  s_got_key = s_got_mod = s_mod_key = s_cancel = 0;
  s_got_scan = SDL_SCANCODE_UNKNOWN;
  s_got_pad = kNone;
  s_stale = s_held;
  s_order[0] = s_order[1] = -1;
  s_until = s_now + kWaitMs;
}

/* ---- presses ------------------------------------------------------------- */

static void pad_event(int btn, int down) {
  if (btn < 0 || btn >= kPadButtons) return;
  const uint32_t bit = 1u << btn;
  if (!!(s_held & bit) == !!down) return;
  s_held ^= bit;
  if (!s_taking || s_col != COL_PAD || s_got_pad.btn >= 0) return;
  if (s_stale & bit) { s_stale &= ~bit; return; }
  if (down) {
    if (s_order[0] < 0) s_order[0] = btn;
    else if (s_order[1] < 0) s_order[1] = btn;
    if (s_rows[s_row].kind != kRow_Command) s_got_pad = (Pad){ -1, btn };   /* one button: nothing to wait for */
  } else if (s_order[0] >= 0) {
    /* The first one let go ends it: two that were down together are a pair, the one held first comes first. */
    s_got_pad = s_order[1] >= 0 ? (Pad){ s_order[0], s_order[1] } : (Pad){ -1, s_order[0] };
  }
}

static int is_modifier(SDL_Keycode key) {
  return key == SDLK_LSHIFT || key == SDLK_RSHIFT || key == SDLK_LCTRL || key == SDLK_RCTRL || key == SDLK_LALT || key == SDLK_RALT;
}

static void key_event(const SDL_Event *e, int down) {
  if (!s_taking || s_got_key || (down && SNESRECOMP_SDL_EVENT_REPEAT(*e))) return;
  const Row *r = &s_rows[s_row];
  const SDL_Keycode key = SNESRECOMP_SDL_EVENT_KEY(*e);
  if (down && key == SDLK_ESCAPE &&
      !(s_col == COL_KEY && r->kind == kRow_Command && r->id == kKeys_SettingsMenu)) { s_cancel = 1; return; }
  if (s_col != COL_KEY) return;
  if (down && is_modifier(key) && r->kind == kRow_Command) { s_mod_key = (int)key; return; }   /* Shift+... may follow */
  if (!down && (!s_mod_key || (int)key != s_mod_key)) return;
  s_got_key = (int)key;
  s_got_mod = down && !is_modifier(key) ? (int)SNESRECOMP_SDL_EVENT_MOD(*e) : 0;
#if SNESRECOMP_SDL3
  s_got_scan = e->key.scancode;
#else
  s_got_scan = e->key.keysym.scancode;
#endif
}

/* A controller SDL has no layout for reports plain joystick events, which the host reads in the Xbox order. */
static int is_plain_stick(SDL_JoystickID id) {
#if SNESRECOMP_SDL3
  return !SDL_IsGamepad(id);
#else
  return SDL_GameControllerFromInstanceID(id) == NULL;
#endif
}

/* SDL calls this on the thread that pumps events, the main one, as each event arrives. What came is acted on in poll_nav. */
#if SNESRECOMP_SDL3
static bool SDLCALL on_event(void *ud, SDL_Event *e)
#else
static int SDLCALL on_event(void *ud, SDL_Event *e)
#endif
{
  (void)ud;
  if (!s_open || s_close) return 1;
  switch (e->type) {
  case SDL_KEYDOWN: key_event(e, 1); break;
  case SDL_KEYUP: key_event(e, 0); break;
  case SDL_CONTROLLERBUTTONDOWN:
  case SDL_CONTROLLERBUTTONUP: {
    const int b = SNESRECOMP_SDL_EVENT_BUTTON(*e);
    if (b <= kGamepadBtn_DpadRight) pad_event(b, e->type == SDL_CONTROLLERBUTTONDOWN);
    break;
  }
  case SDL_CONTROLLERAXISMOTION: {
    const int axis = SNESRECOMP_SDL_EVENT_AXIS(*e), v = SNESRECOMP_SDL_EVENT_AXIS_VALUE(*e);
    const int btn = axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? kGamepadBtn_L2 : axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT ? kGamepadBtn_R2 : -1;
    if (btn >= 0 && (v >= 16000 || v < 8000)) pad_event(btn, v >= 16000);
    break;
  }
  case SDL_JOYBUTTONDOWN:
  case SDL_JOYBUTTONUP:
    if (e->jbutton.button <= kGamepadBtn_DpadRight && is_plain_stick(e->jbutton.which)) pad_event(e->jbutton.button, e->type == SDL_JOYBUTTONDOWN);
    break;
  case SDL_JOYHATMOTION:
    if (e->jhat.hat == 0 && is_plain_stick(e->jhat.which)) {
      pad_event(kGamepadBtn_DpadUp, e->jhat.value & SDL_HAT_UP);
      pad_event(kGamepadBtn_DpadDown, e->jhat.value & SDL_HAT_DOWN);
      pad_event(kGamepadBtn_DpadLeft, e->jhat.value & SDL_HAT_LEFT);
      pad_event(kGamepadBtn_DpadRight, e->jhat.value & SDL_HAT_RIGHT);
    }
    break;
  case SDL_CONTROLLERDEVICEREMOVED:
  case SDL_JOYDEVICEREMOVED:
    s_held = s_stale = 0;
    break;
  default: break;
  }
  return 1;
}

static void watch(int on) {
  if (on == s_watching) return;
  s_watching = on;
  if (on) { SDL_AddEventWatch(on_event, NULL); return; }
#if SNESRECOMP_SDL3
  SDL_RemoveEventWatch(on_event, NULL);
#else
  SDL_DelEventWatch(on_event, NULL);
#endif
}

/* ---- drawing ------------------------------------------------------------- */

static const uint32_t kBack = 0xF4101A28u, kEdge = 0xFFC8D0E0u, kWhite = 0xFFFFFFFFu, kDim = 0xFF98A6B8u,
                      kGold = 0xFFFFD24Du, kBox = 0xFF22344Cu, kLit = 0xFF46648Cu;
static const int kColX[2] = { 262, 382 }, kColW[2] = { 114, 114 };

static int width(const char *s, int scale) { return snes_ovl_font_text_width(s, scale); }
static void text(int x, int y, const char *s, uint32_t colour, int scale) { snes_ovl_font_draw_text(s_px, kW, kH, x, y, s, colour, scale); }

/* `s` in `w` pixels: large letters, small ones when it is long, cut when it is longer still. */
static void fitted(int x, int y, int w, const char *s, uint32_t colour) {
  char shown[96];
  const int small = width(s, 2) > w;
  size_t n = (size_t)snprintf(shown, sizeof(shown), "%s", s);
  if (n >= sizeof(shown)) n = sizeof(shown) - 1;
  while (n > 1 && small && width(shown, 1) > w) shown[--n] = 0;
  text(x, y + (small ? 6 : 0), shown, colour, small ? 1 : 2);
}

static void cell(int col, int y, const char *s, int lit) {
  const int x = kColX[col], w = kColW[col];
  snes_ovl_fill_rect(s_px, kW, kH, x, y, w, kRowH - 2, lit ? kLit : kBox);
  if (lit) snes_ovl_stroke_rect(s_px, kW, kH, x, y, w, kRowH - 2, kGold);
  fitted(x + 6, y, w - 12, s[0] ? s : "-", s[0] ? kWhite : kDim);
}

/* The note in one or two lines of large letters. */
static void note(const char *s, int y) {
  char line[sizeof(s_note)];
  size_t cut = 0;
  if (width(s, 2) <= kW - 40) { text(20, y, s, kGold, 2); return; }
  for (size_t i = 0; s[i] && i < sizeof(line) - 1; i++) {
    if (s[i] != ' ') continue;
    snprintf(line, sizeof(line), "%.*s", (int)i, s);
    if (width(line, 2) > kW - 40) break;
    cut = i;
  }
  if (!cut) { fitted(20, y, kW - 40, s, kGold); return; }
  snprintf(line, sizeof(line), "%.*s", (int)cut, s);
  text(20, y, line, kGold, 2);
  fitted(20, y + 22, kW - 40, s + cut + 1, kGold);
}

static void render(void) {
  const SnesOvlFont *before = snes_ovl_get_font();
  snes_ovl_set_font(snes_ovl_font_latin1());   /* small letters too: the host's own has capitals only */
  memset(s_px, 0, sizeof(s_px));
  snes_ovl_fill_rect(s_px, kW, kH, 0, 0, kW, kH, kBack);
  snes_ovl_stroke_rect(s_px, kW, kH, 6, 6, kW - 12, kH - 12, kEdge);
  text(20, 14, "Controls", kGold, 2);
  text(kColX[COL_KEY] + 6, 44, "Key", kDim, 2);
  text(kColX[COL_PAD] + 6, 44, "Gamepad", kDim, 2);
  for (int i = 0; i < kShown && s_first + i < s_count; i++) {
    const int y = kTop + kRowH * i, on = s_first + i == s_row;
    const Row *r = &s_rows[s_first + i];
    char value[96];
    if (r->kind == kRow_Reset || r->kind == kRow_Close) {
      if (on) snes_ovl_fill_rect(s_px, kW, kH, 14, y, width(r->label, 2) + 12, kRowH - 2, kLit);
      text(20, y, r->label, on ? kWhite : kGold, 2);
      continue;
    }
    fitted(20, y, kColX[COL_KEY] - 28, r->label, on ? kWhite : kEdge);
    for (int col = 0; col < 2; col++) {
      const int lit = on && col == s_col;
      if (col == COL_KEY) key_text(r, value, sizeof(value));
      else pad_text(pad_get(r), value, sizeof(value));
      cell(col, y, lit && s_taking ? "press..." : value, lit);
    }
  }
  /* Where the list stands. */
  snes_ovl_fill_rect(s_px, kW, kH, 500, kTop, 3, kRowH * kShown - 2, kBox);
  snes_ovl_fill_rect(s_px, kW, kH, 500, kTop + (kRowH * kShown - 2) * s_first / s_count, 3, (kRowH * kShown - 2) * kShown / s_count, kEdge);
  const Row *r = &s_rows[s_row];
  if (s_taking) {
    char ask[160];
    const int pair = r->kind == kRow_Command;
    if (s_col == COL_KEY) snprintf(ask, sizeof(ask), "%s: press a key%s.", r->name, pair ? ", or Shift, Ctrl or Alt and a key" : "");
    else snprintf(ask, sizeof(ask), "%s: press a button%s.", r->name, pair ? ", or two together" : " on the controller");
    note(ask, 366);
  } else if (s_note[0]) note(s_note, 366);
  if (s_taking) {
    char wait[80];
    const int esc = r->kind != kRow_Command || r->id != kKeys_SettingsMenu || s_col != COL_KEY;
    snprintf(wait, sizeof(wait), "%s %d s keeps the old one.", esc ? "Esc, or waiting" : "Waiting", (int)(s_until - s_now + 999) / 1000);
    text(20, 416, wait, kDim, 1);
  } else text(20, 416, "A or Enter: change.  X or Delete: take away.  B or Esc: close.", kDim, 1);
  text(20, 428, "The left stick always works as the D-pad. Changes are saved at once.", kDim, 1);
  snes_ovl_set_font(before == snes_ovl_font_builtin() ? NULL : before);
}

/* ---- panel --------------------------------------------------------------- */

static void move(uint32_t pad) {
  const int was = s_row;
  if (pad & SNES_PAD_UP) s_row = s_row ? s_row - 1 : s_count - 1;
  if (pad & SNES_PAD_DOWN) s_row = s_row + 1 < s_count ? s_row + 1 : 0;
  if (pad & (SNES_PAD_LEFT | SNES_PAD_RIGHT)) s_col = (pad & SNES_PAD_RIGHT) != 0;
  if (s_row < s_first) s_first = s_row;
  if (s_row >= s_first + kShown) s_first = s_row - kShown + 1;
  if (s_row != was) s_note[0] = 0, s_asked_reset = 0;
}

static int any_key(void) {
  int n = 0;
#if SNESRECOMP_SDL3
  const bool *k = SDL_GetKeyboardState(&n);
#else
  const uint8_t *k = SDL_GetKeyboardState(&n);
#endif
  for (int i = 0; i < n; i++)
    if (k[i] && i != SDL_SCANCODE_CAPSLOCK && i != SDL_SCANCODE_NUMLOCKCLEAR && i != SDL_SCANCODE_SCROLLLOCK) return 1;
  return 0;
}

static void poll_nav(uint32_t pad, uint32_t ticks) {
  const uint32_t arrows = pad & (SNES_PAD_UP | SNES_PAD_DOWN | SNES_PAD_LEFT | SNES_PAD_RIGHT);
  const uint32_t press = pad & ~s_prev;
  s_now = ticks;
  s_prev = pad;
  if (!s_open || s_close) return;
  if (s_taking) {
    const Row *r = &s_rows[s_row];
    int did = 0;
    if (s_cancel || (int32_t)(ticks - s_until) >= 0) snprintf(s_note, sizeof(s_note), "%s: nothing changed.", r->name);
    else if (s_col == COL_KEY && s_got_key) did = bind_key(r, s_got_scan, (SDL_Keycode)s_got_key, s_got_mod & (KMOD_SHIFT | KMOD_CTRL | KMOD_ALT));
    else if (s_col == COL_PAD && s_got_pad.btn >= 0) did = bind_pad(r, s_got_pad);
    else return;
    if (did) changed();
    s_taking = 0;
    s_quiet = 1;
    return;
  }
  if (s_quiet) { s_quiet = pad || s_held || any_key(); return; }
  if (press & arrows) { move(press & arrows); s_repeat_at = ticks + SNES_OVL_REPEAT_DELAY; }
  else if (arrows && (int32_t)(ticks - s_repeat_at) >= 0) { move(arrows); s_repeat_at = ticks + SNES_OVL_REPEAT_RATE; }
  /* Start is Enter on the keyboard as shipped, and Enter comes in here as Start. */
  if (press & (SNES_PAD_A | SNES_PAD_START)) take();
  else if (press & SNES_PAD_X) clear_cell();
  else if (press & SNES_PAD_B) s_close = 1;
}

/* Keys that are not one of the game's buttons; those come in through poll_nav. */
static void handle_key(int key, int repeat) {
  if (s_taking || s_quiet) return;
  if (key == SDLK_UP) move(SNES_PAD_UP);
  else if (key == SDLK_DOWN) move(SNES_PAD_DOWN);
  else if (key == SDLK_LEFT) move(SNES_PAD_LEFT);
  else if (key == SDLK_RIGHT) move(SNES_PAD_RIGHT);
  else if (repeat) return;
  else if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) take();
  else if (key == SDLK_DELETE) clear_cell();
  else if (key == SDLK_ESCAPE || key == SDLK_BACKSPACE) s_close = 1;
}

static void handle_mouse(const SnesOverlayMouse *m) {
  if (s_taking) return;
  if (m->event == kSnesOverlayMouse_Wheel) {
    move(m->wheel_y > 0 ? (s_row ? SNES_PAD_UP : 0) : m->wheel_y < 0 && s_row + 1 < s_count ? SNES_PAD_DOWN : 0);
    return;
  }
  if (m->event != kSnesOverlayMouse_Down || m->button != 1 || !m->inside || m->y < kTop || m->y >= kTop + kRowH * kShown) return;
  const int row = s_first + (m->y - kTop) / kRowH;
  if (row >= s_count) return;
  if (row != s_row) s_asked_reset = 0;
  s_row = row;
  const int binding = s_rows[row].kind != kRow_Reset && s_rows[row].kind != kRow_Close;
  if (binding && m->x < kColX[COL_KEY]) return;
  s_col = m->x >= kColX[COL_PAD];
  take();
}

static void begin(void) {
  s_open = 1;
  s_close = s_row = s_first = s_col = s_taking = s_quiet = s_asked_reset = 0;
  s_prev = ~0u;                                      /* what opened the page is not a press on it */
  s_held = s_stale = 0;
  s_note[0] = 0;
  watch(1);
}

static int is_open(void) { return !s_close; }

static void on_close(void) {
  watch(0);
  s_open = s_taking = s_close = 0;
}

static int image(const uint32_t **px, int *w, int *h) {
  render();
  *px = s_px;
  *w = kW;
  *h = kH;
  return 1;
}

int snes_controls_panel_register(const SnesControlsHost *host) {
  memset(&s_host, 0, sizeof(s_host));
  memset(&s_title, 0, sizeof(s_title));
  if (host) s_host = *host;
  if (s_host.title) s_title = *s_host.title;
  s_count = 0;
  for (int i = 0; i < kGameButtons; i++) {
    const char *own = s_title.button_labels ? s_title.button_labels[i] : NULL;
    s_rows[s_count++] = (Row){ kRow_Button, own ? own : kButtons[i].name, kButtons[i].name, i, NULL };
  }
  /* The title's own actions next: they are part of how the game is played. */
  for (int i = 0; s_host.action_labels && i < s_host.action_count && i < 3; i++)
    if (s_host.action_labels[i])
      s_rows[s_count++] = (Row){ kRow_Action, s_host.action_labels[i], s_host.action_labels[i], i, NULL };
  for (size_t i = 0; i < sizeof(kCommands) / sizeof(kCommands[0]); i++)
    if (kCommands[i].id != kKeys_ReportProblem || s_host.report) s_rows[s_count++] = kCommands[i];
  s_rows[s_count++] = (Row){ kRow_Reset, "Everything back to default", "", 0, NULL };
  s_rows[s_count++] = (Row){ kRow_Close, "Close", "", 0, NULL };
  return snes_overlay_panel_register(&(SnesOverlayPanel){
      .name = "controls", .is_open = is_open, .close = on_close, .begin = begin, .poll_nav = poll_nav,
      .handle_key = handle_key, .handle_mouse = handle_mouse, .image = image, .after_shader = 1 });
}

void snes_controls_panel_hint(char *out, size_t cap) {
  char settings[96] = "", pad[64] = "", turbo[96] = "";
  SDL_Keycode key;
  int mod;
  out[0] = 0;
  if (ConfigKeyOfCmd(kKeys_SettingsMenu, &key, &mod)) {
    if (key == SDLK_ESCAPE && !mod) snprintf(settings, sizeof(settings), "Esc");
    else ConfigKeyText(key, mod, settings, sizeof(settings));
  }
  if (ConfigKeyOfCmd(kKeys_Turbo, &key, &mod)) ConfigKeyText(key, mod, turbo, sizeof(turbo));
  for (int i = 0; i < s_count; i++)
    if (s_rows[i].kind == kRow_Command && s_rows[i].id == kKeys_SettingsMenu) pad_text(pad_get(&s_rows[i]), pad, sizeof(pad));
  if (!settings[0] && !pad[0]) return;
  const int n = snprintf(out, cap, "%s%s%s: settings and controls.", settings, settings[0] && pad[0] ? " or " : "", pad);
  if (turbo[0] && n > 0 && (size_t)n < cap) snprintf(out + n, cap - (size_t)n, " %s: fast-forward.", turbo);
}

bool snes_controls_panel_is_open(void) { return s_open && !s_close; }

int snes_controls_panel_rows(void) { return s_count; }

const char *snes_controls_panel_row(int row, char *key, size_t key_cap, char *pad, size_t pad_cap) {
  if (row < 0 || row >= s_count) return NULL;
  key_text(&s_rows[row], key, key_cap);
  pad_word(pad_get(&s_rows[row]), pad, pad_cap);
  return s_rows[row].label;
}

const char *snes_controls_panel_note(void) { return s_note; }
