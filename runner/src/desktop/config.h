/* Adapted from snesrev/smw src/config.h (MIT, (c) 2023 snesrev, (c) 2021
 * elzo_d). See THIRD_PARTY_ATTRIBUTION.md; this project's own work here is
 * PolyForm Noncommercial, the retained upstream material stays MIT. */
#pragma once
/* Shared Mega Man X trilogy desktop configuration contract. */
#include "types.h"
#include <stddef.h>
#include "sdl_compat.h"
#include "display_aspect.h"
#include "snes/hd_jobs.h"

/* Controller seats the desktop host can drive: two console ports, or up to
 * eight with a Super Multitap in each (docs/MULTITAP.md). */
#define kSnesHostPadSeats 8

enum {
  kKeys_Null,
  kKeys_Controls,
  kKeys_Controls_Last = kKeys_Controls + 11,

  kKeys_ControlsP2,
  kKeys_ControlsP2_Last = kKeys_ControlsP2 + 11,

  kKeys_Load,
  kKeys_Load_Last = kKeys_Load + 19,
  kKeys_Save,
  kKeys_Save_Last = kKeys_Save + 19,
  kKeys_Fullscreen,
  kKeys_Reset,
  kKeys_Pause,
  kKeys_PauseDimmed,
  kKeys_Turbo,
  kKeys_WindowBigger,
  kKeys_WindowSmaller,
  kKeys_DisplayPerf,
  kKeys_ToggleRenderer,
  kKeys_ToggleWidescreen,
  kKeys_VolumeUp,
  kKeys_VolumeDown,
  /* Save-state slot browser (snes_savestate_menu.c). Appended here rather
   * than inserted above so the kKeys_Load / kKeys_Save 20-slot ranges keep
   * their numbering — those are index arithmetic, not just enum labels. */
  kKeys_SaveStateMenu,
  /* Local rewind filmstrip (snes_rewind.c). Appended for the same reason as
   * SaveStateMenu: the Load/Save ranges above are index arithmetic. */
  kKeys_Rewind,
  /* OpenGL-only framebuffer capture. Kept separate from the diagnostic
   * SNESRECOMP_SCREENSHOT path, which is driven by environment variables. */
  kKeys_Screenshot,
  /* Reopen the launcher mid-game (SnesDesktopHostGame.in_game_launcher).
   * Appended for the same reason as SaveStateMenu. */
  kKeys_OpenLauncher,
  /* Multitap seats 3..8. Appended so every earlier command keeps its value.
   * Their keyboard half lives in keybinds.ini like seats 1 and 2; these ids
   * exist for [GamepadMap] ControlsP3.. and an optional [KeyMap] binding. */
  kKeys_ControlsP3,
  kKeys_ControlsP3_Last = kKeys_ControlsP3 + 11,
  kKeys_ControlsP4,
  kKeys_ControlsP4_Last = kKeys_ControlsP4 + 11,
  kKeys_ControlsP5,
  kKeys_ControlsP5_Last = kKeys_ControlsP5 + 11,
  kKeys_ControlsP6,
  kKeys_ControlsP6_Last = kKeys_ControlsP6 + 11,
  kKeys_ControlsP7,
  kKeys_ControlsP7_Last = kKeys_ControlsP7 + 11,
  kKeys_ControlsP8,
  kKeys_ControlsP8_Last = kKeys_ControlsP8 + 11,
  /* Append commands so existing ids and positional defaults stay intact. */
  kKeys_ToggleVSync,
  kKeys_ToggleFrameBlend,
  kKeys_ToggleRunAhead,
  kKeys_PresentationDebug,
  kKeys_PresentationStepForward,
  kKeys_PresentationStepBack,
  /* In-game settings (snes_settings_menu.c), for a host that offers it
   * (SnesDesktopHostGame.settings_menu). Appended like the rest. */
  kKeys_SettingsMenu,
  /* "Report a problem" (SnesDesktopHostGame.problem_report). */
  kKeys_ReportProblem,
  kKeys_Total,
};

enum {
  kOutputMethod_SDL,
  kOutputMethod_SDLSoftware,
  kOutputMethod_OpenGL,
};

/* config.ini [Graphics] VSync. Off and On keep the historical 0/1 spellings so
 * an existing config.ini reads identically; Adaptive is written as the word,
 * and maps to a late-swap-tearing interval (-1) where the driver has one. */
enum {
  kSnesVSync_Off = 0,
  kSnesVSync_On = 1,
  kSnesVSync_Adaptive = 2,
};

/* [Graphics] FramePacing: how game frames meet the display.
 *   auto  the host's own timer at the game's rate; driver vsync only when the
 *         display runs at about the game's rate (the behaviour every port
 *         had before this setting existed). Also what a variable-refresh
 *         (G-Sync / FreeSync) display wants: each frame is presented as
 *         soon as it is due and the display follows.
 *   lock  on a display at about 60, 120, 180 or 240 Hz (within 0.4% of a
 *         whole multiple of the game's rate), hold every game frame for
 *         exactly that many refreshes and run the game at refresh/N, with
 *         the audio rate following. Elsewhere it behaves as auto.
 *   vrr   auto, plus a sharper timer: the last millisecond of each wait is
 *         spun so presents land within a fraction of a millisecond of the
 *         deadline, which a variable-refresh display shows directly. */
enum {
  kSnesFramePacing_Auto = 0,
  kSnesFramePacing_Lock = 1,
  kSnesFramePacing_Vrr = 2,
};


typedef struct Config {
  int window_width;
  int window_height;
  bool new_renderer;
  bool ignore_aspect_ratio;
  uint8 display_aspect;
  uint8 fullscreen;
  uint8 window_scale;
  bool enable_audio;
  bool linear_filtering;
  bool blur_borders;   /* fill the bars beside the picture with a blur of it */
  bool integer_scaling; /* Keep source rows equally tall, including custom views. */
  SnesHdSettings mode7; /* Local presentation; defaults to GPU 8x. */
  uint8 output_method;
  uint16 audio_freq;
  uint8 audio_channels;
  uint16 audio_samples;
  bool autosave;
  bool no_sprite_limits;
  // Render genuine extra PPU columns to match the current display aspect.
  // This is host presentation state, not emulated game state.
  bool widescreen;
  bool display_perf_title;
  /* [General] RetroAchievements: Casual achievements. On by default; the host
   * still starts the client only when a sign-in token is stored beside the
   * executable (SnesRa_HasToken), so no token means no client and no
   * network. RetroAchievements = 0 turns it off with a token present. */
  bool retroachievements;

  // Skip the per-frame SDL_Delay pacing. Off by default (pacing on) so audio
  // stays in sync; cfg-only escape hatch (DisableFrameDelay = 1) for users on
  // an exactly-60 Hz / vsync-correct display who want the perf.
  bool disable_frame_delay;
  /* [General] TurboSpeed: held Turbo runs at this many times the guest's
   * rate, 2..16; 0 (the default) is as fast as possible, as before.
   * snesrecomp_desktop_set_turbo_speed() changes it for this session. */
  uint8 turbo_speed;

  /* [Graphics] ShaderWarmup (default 1): build and draw every GPU program the
   * presentation settings can use before the frame that needs it; 0 restores
   * build-on-first-use. SNESRECOMP_SHADER_WARMUP overrides. shader_warmup.h. */
  bool shader_warmup;
  /* [General] ControllerThread (default 0): poll controllers on their own
   * thread (SDL3 desktop builds). SNESRECOMP_CONTROLLER_THREAD overrides.
   * pad_poller.h. */
  bool controller_thread;
  /* [General] AutoFrameDelay (default 0): with vsync on a display at about the
   * game's rate, wait before reading input instead of after drawing, so input
   * reaches the screen sooner. Host timing only; not DisableFrameDelay, which
   * turns pacing off. SNESRECOMP_AUTO_FRAME_DELAY overrides. host_clock.h. */
  bool auto_frame_delay;
  /* [General] FrameTimePanel (default 0): a small on-screen table of where
   * each frame's time goes, and the same numbers in the log at exit.
   * SNESRECOMP_FRAME_TIME_PANEL overrides. frame_times.h. */
  bool frame_time_panel;
  /* [General] ProblemReports (default 1): for a host that offers problem
   * reports, keep the last seconds of play in memory so a report can show
   * them, and bind the key. docs/PROBLEM_REPORTS.md. */
  bool problem_reports;

  // Boot straight to the game, skipping the GUI launcher, on subsequent runs.
  // Set from the launcher's dashboard checkbox. Force the launcher back with the
  // --launcher argument or by setting SkipLauncher = 0 in config.ini.
  bool skip_launcher;
  bool expose_coverage_mod;
  int coverage_capture; /* -1 absent: use Mods selection */

  /* Netplay display name, persisted so the lobby does not prompt on every
   * launch. Framework-owned (config.ini [Netplay] PlayerName) so every SNES
   * port inherits it — the alternative was a copy of this field in each
   * game's own config, which is how MetalWarriors carried it. */
  char netplay_player_name[64];

  /* Rewind's controller gesture, config.ini [Controller] RewindGesture:
   * pad buttons joined with '+', e.g. "Select+R3" (the default when empty),
   * or "none". The host parses it; the SNES pad has no stick buttons, so
   * L3/R3 come from the gamepad itself. */
  char rewind_gesture[64];
  /* [Controller] LauncherGesture: the same syntax, opening the launcher
   * mid-game for a host that offers it (default "Select+L3"). */
  char launcher_gesture[64];
  /* [Controller] SettingsGesture: the same syntax, opening the in-game
   * settings for a host that offers them (default "Select+L"). */
  char settings_gesture[64];
  /* Portable launcher pad binding; 0 uses the host default, -1 disables. */
  int state_menu_pad_binding;
  int input_action_key[3], input_action_pad[3];

  /* Presentation and emulation options the desktop host offers through the
   * launcher's Display page, persisted by WriteConfigFile:
   *   [Graphics] FrameBlend  average each presented frame with the previous
   *                          one (alternate-frame flicker reads as translucency)
   *   [Graphics] VSync       driver vsync at present time (default on);
   *                          tri-state, kSnesVSync_* below. The launcher has
   *                          offered Off/On/Adaptive for as long as the row
   *                          has existed; this host used to store a bool, so
   *                          Adaptive silently came back as On on the next
   *                          launch. Legacy 0/1/true/false spellings still
   *                          read exactly as before.
   *   [Graphics] Renderer    "auto" (SDL's pick), "opengl" (the native GL
   *                          presenter), "software", or an SDL render driver
   *                          name such as "vulkan"; empty follows OutputMethod
   *   [General]  RunAhead    frames of local input-latency hiding (0 = off)
   * The [Video] / [Emulation] spellings a per-game host used for the same
   * settings are accepted on read. */
  bool frame_blend;
  uint8 vsync;
  /* [Graphics] FramePacing, kSnesFramePacing_* below (default auto). */
  uint8 frame_pacing;
  /* [Graphics] ColorFilter: a colour-blind filter applied at present time
   * (none, protanopia, deuteranopia, tritanopia, or *-sim to simulate; see
   * snes/color_lut.h and docs/TITLE_UI_HOOKS.md). Kept as written; the host
   * interprets it. Empty is none. ColorFilterStrength: 0..100 (default 70). */
  char color_filter[24];
  int color_filter_strength;

  /* config.ini [Rewind], honoured for every port; written back only for a host
   * whose descriptor sets rewind_settings.
   * The ring holds whole-machine snapshots on a frame cadence, so depth and
   * interval are memory decisions, not cosmetics. Seeded from snes_rewind.c's
   * own defaults; a port that wants rewind off out of the box ships
   * `Enabled = 0` in its default_config_ini rather than changing these. */
  bool rewind_enabled;
  int rewind_depth;
  int rewind_interval;
  int run_ahead;
  char renderer[32];
  /* [Sound] Volume, 0..100 (default 100): the mixer level the VolumeUp /
   * VolumeDown keys move in 5% steps and the launcher's slider edits. */
  int volume;

  /* Oracle-build only. When false, main.c skips snes_oracle_init_default
   * and calls snes_oracle_set_disabled_by_game so the dispatcher refuses
   * every emu_* command with a structured warning naming the reason. For
   * MMX, this defaults to OFF in mmx.ini because the freeze repro path
   * is save-state load, which the from-boot oracle cannot follow — a
   * prior session wasted real time chasing false divergences before
   * noticing. See snes_oracle_backend.h header doc. */
  bool enable_snes9x_oracle;

  char *memory_buffer;
  const char *shader;

  bool enable_gamepad[kSnesHostPadSeats];
  /* Which input device drives each player, from config.ini [Controller]
   * SourceP1/SourceP2 as the launcher writes it: 0 none, 1 keyboard,
   * 2 gamepad. Player 1 defaults to keyboard so a config without the section
   * behaves as it always did; player 2 defaults to none, because a second
   * keyboard player sharing one keyboard has to be asked for. */
  int player_src[kSnesHostPadSeats];
  int gamepad_deadzone;
  int gamepad_deadzone_player[kSnesHostPadSeats]; /* -1 inherits the shared radius */

  // Which players have keyboard controls
  uint8 has_keyboard_controls;
  /* Saved SDL model preference. Live instance reservations distinguish
   * identical controllers; an empty GUID preserves legacy automatic seating. */
  char player_guid[kSnesHostPadSeats][33];
} Config;

enum {
  kGamepadBtn_Invalid = -1,
  kGamepadBtn_A,
  kGamepadBtn_B,
  kGamepadBtn_X,
  kGamepadBtn_Y,
  kGamepadBtn_Back,
  kGamepadBtn_Guide,
  kGamepadBtn_Start,
  kGamepadBtn_L3,
  kGamepadBtn_R3,
  kGamepadBtn_L1,
  kGamepadBtn_R1,
  kGamepadBtn_DpadUp,
  kGamepadBtn_DpadDown,
  kGamepadBtn_DpadLeft,
  kGamepadBtn_DpadRight,
  kGamepadBtn_L2,
  kGamepadBtn_R2,
  kGamepadBtn_Count,
};

extern Config g_config;

/* Set when a config parameter has been changed live this session: the
 * volume/fullscreen hotkeys, any snesrecomp_set_* helper (host_api.h), or a
 * game that writes a g_config field directly (e.g. the pause menu's Display
 * rows). The shutdown path rewrites config.ini from it so the launcher opens
 * on the settings the player left. If you write a g_config field yourself,
 * set this or the write will not be persisted. Declared here rather than in
 * host_api.h so a game that only includes config.h can mark its writes
 * without pulling in the desktop host's API header. */
extern bool g_config_dirty;

void ConfigUsePresentationDebugDefaults(void);
/* Opt in before parsing: binds [KeyMap] OpenLauncher to Ctrl+L by default. */
void ConfigUseInGameLauncherDefaults(void);
/* Escape opens the in-game settings (SnesDesktopHostGame.settings_menu). */
void ConfigUseSettingsMenuDefaults(void);
void ConfigUseProblemReportDefaults(void);
void ParseConfigFile(const char *filename);
/* [Graphics] FramePacing spellings: auto/timer/0, lock/1, vrr/2. Shared with
 * the SNESRECOMP_FRAME_PACING override. Returns false for anything else. */
bool ParseFramePacing(const char *value, uint8 *result);
const char *FramePacingName(uint8 mode);
// Re-apply only the [KeyMap] section (launcher hotkey editor wrote it after
// the initial parse). Keyboard command map is rebuilt; gamepad map and all
// scalar settings are left alone.
void ConfigReloadKeyMap(const char *filename);
// Re-apply only the [GamepadMap] button bindings (the launcher's controller
// page wrote them after the initial parse). The gamepad command map is
// rebuilt; every scalar setting, EnableGamepadN and the deadzone included,
// keeps its live value.
void ConfigReloadGamepadMap(const char *filename);

/* One binding at a time, for the in-game Controls page (controls_panel.h).
 * The keyboard calls change the command's [KeyMap] line in `filename`, every
 * other line kept, and read the section again, so the change counts at once;
 * each returns 1, or 0 when the file could not be written or the binding did
 * not take. Load and Save hold one key for each of their first slots.
 *
 * ConfigKeyOfCmd: the first key a command answers to now; false for none.
 * ConfigKeyText: "Ctrl+Alt+Shift+Key", as [KeyMap] spells it.
 * ConfigCmdName: the command's [KeyMap] name, with the slot for Load/Save.
 * ConfigBindKey: `code` becomes the command's only key (SDLK_UNKNOWN: none).
 *   The caller frees the key first; one that is still taken changes nothing.
 * ConfigFreeKey: whatever hotkey has the key loses it; its other keys stay.
 * ConfigResetKeys: every hotkey line the file has names its default again;
 *   one with no default (WindowBigger) is left alone.
 * ConfigWritePadLine: a [GamepadMap] line, written only. The caller reads the
 *   section again with ConfigReloadGamepadMap, or the title does. */
bool ConfigKeyOfCmd(int cmd, SDL_Keycode *code, int *mod);
void ConfigKeyText(SDL_Keycode code, int mod, char *out, size_t size);
const char *ConfigCmdName(int cmd, char *out, size_t size);
int ConfigBindKey(const char *filename, int cmd, SDL_Keycode code, int mod);
int ConfigFreeKey(const char *filename, SDL_Keycode code, int mod);
int ConfigResetKeys(const char *filename);
int ConfigWritePadLine(const char *filename, const char *key, const char *value);
/* True when ParseConfigFile read a [KeyMap] line that carried a former
 * generated default and mapped it to the current one; WriteConfigFile then
 * rewrites that line. The host writes the file once when this is set. */
bool ConfigKeyMapMigrated(void);
/* The same for the save-state panel and rewind lines that still named a key
 * shipped before F7 and F8. */
bool ConfigStateKeysMigrated(void);
/* A rewind key this title shipped before F8, other than F12 ("Shift+F12").
 * Call before ParseConfigFile. */
void ConfigSetOldRewindKey(const char *name);
/* Hotkeys to load and save a slot exist for slots 1-4 only. */
enum { kSlotHotkeys = 4 };
/* True when the file carried the former generated GamepadDeadzone (10000 raw
 * units, 30%) and it was read as the current default instead. The caller
 * rewrites config.ini once so the file says what the game is using. */
bool ConfigDeadzoneMigrated(void);

/* True when config.ini actually named [Controller] SourceP<player+1>. A file
 * written before this key existed has not said anything about the player's
 * device, and the caller falls back to the older EnableGamepadN spelling
 * rather than to the seeded default. player is 0 or 1. */
bool ConfigHasPlayerSource(int player);
bool ConfigHasWidescreen(void);
/* Accept an empty preference or a 32-digit SDL GUID, canonicalized to lowercase.
 * Invalid input leaves the previous preference untouched. */
bool ConfigSetPlayerGuid(int player, const char *value);

/* Seats the host routes (2 without a multitap, up to kSnesHostPadSeats).
 * WriteConfigFile persists EnableGamepadN / SourcePN only for these, so a
 * two-player title's config.ini keeps exactly its two-seat keys. */
void ConfigSetPadSeats(int seats);
int ConfigPadSeats(void);

/* Controller command range of seat `seat` (0-based), or 0 when none. */
static inline int ConfigSeatControlsBase(int seat) {
  if (seat == 0) return kKeys_Controls;
  if (seat == 1) return kKeys_ControlsP2;
  if (seat >= 2 && seat < kSnesHostPadSeats) return kKeys_ControlsP3 + (seat - 2) * 12;
  return 0;
}
/* Seat (0-based) owning controller command `cmd`, or -1. */
static inline int ConfigSeatForControl(int cmd) {
  if (cmd >= kKeys_Controls && cmd <= kKeys_Controls_Last) return 0;
  if (cmd >= kKeys_ControlsP2 && cmd <= kKeys_ControlsP2_Last) return 1;
  if (cmd >= kKeys_ControlsP3 && cmd <= kKeys_ControlsP8_Last) return 2 + (cmd - kKeys_ControlsP3) / 12;
  return -1;
}

/* Opt in to persisting [Rewind]. A host that does not offer the launcher's
 * rewind rows never calls this, and WriteConfigFile then leaves whatever the
 * file says about rewind exactly as it found it. */
void ConfigEnableRewindKeys(void);
/* Permit the opted-in host to persist its editable controller shortcut. */
void ConfigEnableStateMenuPadBinding(void);
void ConfigEnableInputActions(int count);

/* Analog stick deadzone, in raw axis units of a 32767 full scale. 10% is the
 * default because it clears a resting stick on the pads players actually own
 * without eating a third of the throw, which 10000 (30%) did. */
#define SNES_CONFIG_DEFAULT_DEADZONE 3277
#define SNES_CONFIG_LEGACY_DEADZONE  10000
// Persist the launcher-editable settings back into `filename` (or config.ini)
// with a surgical, comment-preserving in-place update. Called after the GUI
// launcher returns PLAY.
void WriteConfigFile(const char *filename);

/* One key, for a title (snesrecomp_desktop_config_set/get in host_main.h,
 * docs/TITLE_UI_HOOKS.md). ConfigSetKey applies `value` to the live
 * configuration as the parser would (a title binding first, then an engine
 * key, which must be one the engine accepts), then merges that line alone
 * into `filename`, keeping every other line. [KeyMap], [GamepadMap] and
 * [Controller.<guid>] are refused. Returns 1 when written, 0 when refused
 * (nothing changed), -1 when applied but the file could not be written.
 * ConfigGetKey answers the live value of a key the writer owns or a binding,
 * else the last value in `filename` then config.local.ini; 1 if found. */
int ConfigSetKey(const char *filename, const char *section, const char *key,
                 const char *value);
int ConfigGetKey(const char *filename, const char *section, const char *key,
                 char *out, size_t cap);

/* Extra title settings use the shared parser/writer. Bindings and their data
 * remain alive for the process. A legacy codec for a core key must update its
 * core storage too; the writer retains the core key's canonical format.
 * Defaults and special enum meanings belong in the title, not this parser.
 * There is no limit on the number of bindings. */
typedef enum SnesConfigBindingType {
  SNES_CONFIG_BOOL, SNES_CONFIG_U8, SNES_CONFIG_U16, SNES_CONFIG_INT,
  SNES_CONFIG_FLOAT, SNES_CONFIG_DOUBLE, SNES_CONFIG_STRING
} SnesConfigBindingType;
typedef struct SnesConfigBinding {
  const char *section, *key;
  SnesConfigBindingType type;
  void *data;
  size_t capacity; /* string buffer capacity */
  int (*parse)(void *data, const char *value);
  /* Give a parse its format too. Without one the writer keeps the text parse
   * last took while the value is unchanged, then falls back to a plain number
   * (one line on stderr says so), which parse must be able to read. */
  int (*format)(const void *data, char *out, size_t capacity);
} SnesConfigBinding;
void ConfigSetBindings(const SnesConfigBinding *bindings, int count);
int ConfigPlayerDeadzone(int player);
int FindCmdForSdlKey(SDL_Keycode code, SDL_Keymod mod);
int FindCmdForGamepadButton(int button, uint32 modifiers);
/* True when a [GamepadMap] line such as Back+X uses `button` as the held half. */
bool GamepadButtonStartsShortcut(int button);
