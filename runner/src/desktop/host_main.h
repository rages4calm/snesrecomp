#pragma once

/*
 * host_main.h — the framework's desktop host, as a linkable unit.
 *
 * A game repo's main.c is a thin shim: it fills in a SnesDesktopHostGame
 * (identity, and the hooks this particular title needs) and calls
 * snesrecomp_desktop_main(). Everything a port used to carry in its own
 * 2,000-line main.c -- the pre-boot launcher, ROM resolution and digest
 * checks, config.ini and keybinds.ini, the window and the SDL / OpenGL
 * presenters, audio, gamepads, the in-game save-state browser and rewind
 * filmstrip, the OSD, the pacing clock, crash handlers and the post-mortem
 * report, the scripted-input harness -- lives here, and reaches every port
 * by pulling. The same shape as snesrecomp_target_post_mortem() and the
 * other snesrecomp_target_* helpers, one level up: snesrecomp_target_desktop_host().
 *
 * Why a unit and not an include: tools/new_project copies its main.c template
 * into the new repo at scaffold time, so a fix to the template reached no
 * project that already existed. Two ports scaffolded a week apart from the
 * same framework had different hosts, and neither could get the other's
 * fixes without a hand merge. mmx23_host_main.inc solved the same problem
 * for the two Mega Man X hosts by being included into each, parameterized by
 * macros; this is that idea with a struct instead of macros, so a port can be
 * built against it without defining anything at all.
 *
 * Derived from SuperMetroidRecomp's src/main.c (2026-09), itself a descendant
 * of the MMX host, with what the new-project template had that it lacked:
 * mod packages, Generate & rebuild, the netplay barrier, --launcher /
 * --no-launcher, and the ROM-beside-the-exe resolution.
 *
 * The host DEFINES the following symbols the framework leaves to hosts, so a
 * shim must not: Die, RtlApuLock/RtlApuUnlock, g_spc_player, RtlDrawPpuFrame,
 * g_ws_active, g_ws_extra, g_new_ppu, MkDir, ChangeWindowScale. It does NOT
 * define debug_on_* (those belong with the trace build; see
 * host_contract.c in a scaffolded project).
 */

#include <stddef.h>
#include <stdint.h>
#include "display_aspect.h"
#include "local_views.h"
#include "rom_identity.h"
#include "hires_present.h"
#include "frame_views.h"
#include "present_preview.h"
struct SnesWidescreenMod;

#ifdef __cplusplus
extern "C" {
#endif

struct RtlGameInfo;
struct SpcPlayer;
struct RecompLauncherCModProvider;
struct SnesHdFrame;
struct RecompLauncherCGameInfo;
struct SnesReplaySessionGame;
struct SnesHostLobbyOpts;
struct SnesNetplayConfig;
struct RecompLauncherCSettings;
struct SnesHdGpu;
struct SnesHdGpuImage;
struct SnesHdGpuStats;
struct SnesMotionRecord;
struct SDL_Window;
union SDL_Event;


/* Per-frame numbers a game's after_run_frame hook may want. Wall-clock
 * figures are diagnostics only; nothing here samples or changes guest state. */
typedef struct SnesDesktopHostFrameStats {
  unsigned frame;            /* 1-based count of simulated frames so far */
  double run_seconds;        /* since the main loop started */
  double guest_seconds;      /* wall time RtlRunFrame took for this frame */
  int audio_output_rate;     /* device rate, 0 when audio is disabled */
} SnesDesktopHostFrameStats;

/* Optional normal-report audio observations. Pass the exact visible Diagnostics
 * recording predicate on the simulation thread after real frames, and once with NULL/final=1 from
 * on_shutdown, before audio/video teardown. Off performs no queries or output. */
void snesrecomp_desktop_audio_diagnostics(int enabled,
    const SnesDesktopHostFrameStats *frame, int final_snapshot);
#define SNESRECOMP_HAS_AUDIO_REPORT_DIAGNOSTICS 1


/* Read-only notifications for a title's existing visible Diagnostics recorder.
 * Durations are seconds; unavailable backend-specific values stay negative.
 * No observer means no additional timing or CPU-time queries. */
typedef enum SnesHostPhase {
  SNES_HOST_GUEST, SNES_HOST_RASTER, SNES_HOST_ACQUIRE, SNES_HOST_COMPOSE,
  SNES_HOST_PRESENT, SNES_HOST_TRACE, SNES_HOST_GAME_HOOK, SNES_HOST_EVENTS,
  SNES_HOST_WAIT, SNES_HOST_PHASE_COUNT,
  SNES_HOST_TEXTURE_LOCK, SNES_HOST_TEXTURE_UNLOCK, SNES_HOST_CLEAR,
  SNES_HOST_BLIT, SNES_HOST_SWAP, SNES_HOST_INPUT
} SnesHostPhase;
typedef enum SnesHostObservationKind {
  SNES_HOST_SESSION, SNES_HOST_PHASE, SNES_HOST_ITERATION, SNES_HOST_EVENT,
  SNES_HOST_END
} SnesHostObservationKind;
struct SDL_Renderer;
typedef struct SnesHostObservation {
  SnesHostObservationKind kind;
  SnesHostPhase phase;
  unsigned frame;
  uint64_t presentations, missed_presentations;
  double at, seconds, thread_cpu_seconds, wanted_seconds, refresh_hz;
  struct SDL_Window *window;
  struct SDL_Renderer *renderer; /* NULL on the GL backend. */
  int width, height, vsync, paused;
  int shader_loaded;
  int controller_id, controller_x, controller_y, controller_attached;
  uint32_t controller_buttons;
  const char *backend, *event;
  const char *gpu, *gpu_vendor, *driver;
  const struct SnesHdGpuStats *hd_gpu;
} SnesHostObservation;

struct SnesReport;
typedef struct SnesProblemReportTitle {
  /* Finishes "Send this one file to ...": a name and a place, in plain
   * words. NULL: "the person who made this version". */
  const char *send_to;
  /* Adds the title's own facts (snes_report_add_text, problem_report.h). */
  void (*extra)(struct SnesReport *report);
  /* Replaces the last sentence of the "Report saved" page, which asks for
   * the file to be sent privately. Up to about 200 characters. NULL keeps
   * it. What the zip holds is always said before it. */
  const char *note;
} SnesProblemReportTitle;

typedef struct SnesDesktopHostGame {
  /* ── Identity ─────────────────────────────────────────────────────────── */
  const char *display_name;      /* "Super Metroid" (report header, launcher) */
  const char *window_title;      /* NULL: "<display_name> (Recompiled)" */
  const char *launcher_title;    /* NULL: "<display_name> — Launcher" */
  const char *region;            /* "JPN" (launcher subtitle); NULL: none */
  const char *rom_file;          /* SNESRECOMP_ROM_FILE: a copy beside the exe
                                    is picked up without a prompt; NULL: skip */
  const char *expected_sha256_hex; /* 64 hex chars, or NULL/"" = cannot verify */
  const char *expected_crc32_hex;  /* 8 hex chars, or NULL/"" */
  const char *game_id;           /* mod-package target id; NULL: mods off */
  const char *build_version;     /* "dev" or the release stamp */
  const char *env_prefix;        /* "SM": SM_RUN_FRAMES etc. are honoured as
                                    fallbacks for SNESRECOMP_RUN_FRAMES; NULL:
                                    only the SNESRECOMP_ spellings */
  const char *sram_path;         /* "saves/save.srm" shows the launcher's
                                    SAVES panel; NULL: no battery SRAM */
  const char *default_config_ini;/* written when no config.ini exists; NULL:
                                    the framework's default text */
  const struct RtlGameInfo *game_info;  /* required */
  int num_players;               /* 1..8; 0 = 1 */
  int debug_port;                /* TCP debug server; 0 = 4377 */
  int widescreen_supported;      /* legacy launcher controls */
  const struct SnesWidescreenMod *(*widescreen_mod)(void); /* declared Widescreen mod */
  int msu1_supported;            /* launcher: show the MSU-1 panel */
  double simulation_hz;          /* 0 = NTSC (60.0988 Hz) */
  /* Guest-side polling that decides the default frame width. Left at 0 the
   * host presents 256x224. */
  int frame_width, frame_height;
  /* Use the runner's widened PPU field instead of a game-owned compositor. */
  int native_widescreen;
  int display_aspect_supported; /* expose the three SNES pixel-aspect choices */
  int shader_supported;        /* expose GLSL presets (OpenGL; OpenGL ES 3 on Android) */
  int blur_borders_supported;  /* BLURRED BORDERS row (OpenGL presenter) */

  /* ── Hooks. Every one is optional. ────────────────────────────────────── */

  /* Build the title's SPC player (audio upload interception); NULL leaves
   * g_spc_player NULL and the guest's own APU upload path untouched. */
  struct SpcPlayer *(*create_spc_player)(void);

  /* Launcher Mods page. When the project builds with mod packages
   * (SNESRECOMP_ENABLE_MODS) the framework's mod runtime provider is used
   * unless this returns one, in which case this one wins. */
  const struct RecompLauncherCModProvider *(*mods_provider)(void);

  /* Gameplay Diagnostics recorder (diagnostics/replay_session.h). When set,
   * the host registers it and owns --replay-diagnostic, playback save-root
   * isolation, the audio report, quit/exit code 2 on a failed or incomplete
   * replay and shutdown draining. The title still calls
   * SnesReplaySessionBegin/End(/Rendered) from its frame hooks. */
  const struct SnesReplaySessionGame *replay_session;

  /* Optional immutable jobs for a game-owned compositor. Without this hook,
   * the host lazily captures ordinary PPU frames. Native/custom output and
   * adaptive widescreen remain authoritative. */
  const struct SnesHdFrame *(*hd_frame)(void);

  /* After config.ini (+config.local.ini) is parsed and before the launcher
   * opens. Load per-title settings here. */
  void (*after_config)(void);
  /* The ROM bytes just read, before SnesInit. */
  void (*on_rom_loaded)(const uint8_t *rom, size_t size);
  /* The guest's timeline just jumped: reset, save-state load, an overlay
   * closed after freezing it. Presenters drop interpolation history here. */
  void (*on_reset)(void);
  /* Immediately before RtlRunFrame. */
  void (*before_run_frame)(void);
  /* Immediately after RtlRunFrame (guest state is at a frame boundary). */
  void (*after_run_frame)(const SnesDesktopHostFrameStats *stats);
  /* Return nonzero while the guest is in a phase whose wall-time debt the
   * pacing clock should PRESERVE (see host_clock.h). Default: never. */
  int (*keep_pacing_debt)(void);
  /* Return nonzero when the frame just simulated was a guest stall the
   * player should not sit through: the guest spun on a device with
   * interrupts off and drew nothing new (FFMQ's song upload). The host does
   * not present that frame, runs the next one at once instead of waiting
   * for its wall-clock slot, and trims the audio the stall queued (as after
   * turbo). Guest state is untouched: the same frames run with the same
   * inputs. Only consulted in paced real-time play (not netplay, turbo,
   * capture or unpaced script runs). Default: never. */
  int (*guest_stall)(void);

  /* ── Presenter. All optional; the defaults present the PPU field as is. ── */

  /* Decide this frame's dimensions from the window's drawable size. */
  void (*prepare_frame)(int drawable_w, int drawable_h, int *frame_w, int *frame_h);
  /* Around the game's draw_ppu_frame (the raster). `field` is the PPU's
   * 256-wide ARGB output, pitch 256*4. */
  void (*begin_sim_frame)(unsigned number);
  void (*end_sim_frame)(const uint8_t *field, unsigned number);
  /* Compose the frame to present. Return nonzero after writing frame_w x
   * frame_h ARGB pixels into dst; return 0 to have the host copy the PPU
   * field. `alpha` interpolates between the last two simulated frames when
   * the presentation clock runs faster than the simulation (else 1). */
  int (*draw_frame)(uint8_t *dst, size_t pitch, const uint8_t *field,
                    int frame_w, int frame_h, double alpha);
  /* Presentation rate. Return 0 to present every simulated frame at the
   * simulation rate (the default). Return a rate to decouple presentation:
   * the host then re-presents the captured frame between simulated ones,
   * calling draw_frame with a fractional alpha. Called with the display's
   * refresh rate, or 0 when the host only asks whether decoupling is wanted
   * (before a window exists). */
  double (*presentation_hz)(double display_refresh);
  /* Window size at scale 1 for a frame of this width (default: 4:3 on 224). */
  int (*window_base_width)(int frame_w);
  int (*window_base_height)(void);
  /* Override presentation geometry in both SDL and OpenGL. Leave NULL to
   * use the configured SNES pixel aspect. Does not change guest geometry. */
  void (*compute_viewport)(int frame_w, int frame_h, int drawable_w, int drawable_h,
                           SnesDisplayViewport *viewport);

  /* ── Appended additively. Every field below is optional and zero means
   *    "exactly what this host did before the field existed". ──────────── */

  /* The launcher's aspect row, when this title's choices are not the three
   * SNES pixel aspects. A port that rasterizes its own field (F-Zero's
   * "Fit to window") owns the list and the meaning of the index; leave NULL
   * and display_aspect_supported keeps drawing 4:3 / 8:7 / 1:1 as before.
   * The chosen index reaches the port through after_config reading its own
   * store, or through g_config.display_aspect when these are NULL. */
  const char *const *aspect_labels;
  int num_aspect_labels;
  const char *aspect_setting_label;   /* NULL: "Display aspect" */
  const char *aspect_setting_help;    /* NULL: the SNES pixel-aspect text */

  /* SHA-1 digests that identify a good dump, for a title catalogued by SHA-1
   * rather than SHA-256. Purely additive to expected_sha256_hex: a port may
   * set either, both, or neither. Lowercase or uppercase hex, 40 chars. */
  const char *const *known_sha1_hex;
  int num_known_sha1;

  /* Offer the launcher's rewind rows (on/off, buffer depth, interval) and
   * persist them to config.ini [Rewind]. The host honours [Rewind] Enabled,
   * Depth and Interval with or without this; without it WriteConfigFile
   * leaves any [Rewind] lines in the file untouched. The ring
   * holds whole-machine snapshots, so a port that wants it off out of the box
   * ships `[Rewind] Enabled = 0` in default_config_ini. */
  int rewind_settings;
  /* Opt in to reopening the launcher mid-game: [KeyMap] OpenLauncher
   * (default Ctrl+L) or [Controller] LauncherGesture (default Select+L3)
   * freezes the guest and opens the full launcher over it. Settings that can
   * change live (display, audio volume, input, hotkeys, rewind, run-ahead)
   * apply on RESUME; a change that cannot (renderer, audio rate, mods, ROM)
   * restarts the game through a temporary save state, so the player resumes
   * exactly where they left off. Zero keeps today's behaviour exactly. */
  int in_game_launcher;

  /* Optional title policy after the shared launcher has been seeded. */
  void (*configure_launcher)(struct RecompLauncherCGameInfo *info);
  /* Title match rules and cosmetic policy; lobby lifecycle stays in the host. */
  const struct SnesHostLobbyOpts *(*lobby_options)(void);
  /* Before a netplay launch commits mods. from_lobby distinguishes an
   * agreed room plan from direct/environment launch. Return 0 to refuse. */
  int (*prepare_netplay)(int from_lobby, char *reason, size_t reason_cap);
  /* Validate that required title plugins actually activated before linking. */
  int (*netplay_ready)(char *reason, size_t reason_cap);
  /* After the gameplay loop ends, before SDL resources are destroyed or a
   * relaunch begins. Stop title-owned workers here. No further frames run. */
  void (*on_shutdown)(void);

  /* Known dumps of this title and the ones players confuse with it: other
   * revisions and regions, collection re-releases, sibling games whose ROMs
   * a mod also asks for. The launcher, the command-line/file-picker path and
   * mod source-ROM pickers name a refused ROM from this list ("This is Mega
   * Man X (USA). Mega Man X needs Mega Man X (USA) (Rev 1) (SHA-256 ...)")
   * instead of only reporting a digest mismatch. The entry whose SHA-256 is
   * expected_sha256_hex (or whose SHA-1 is in known_sha1_hex) is the
   * supported one; with none, the host supplies "<display_name> (<region>)".
   * NULL/0: refusals still give the file's digests and internal header. */
  const SnesRomRevision *rom_revisions;
  int num_rom_revisions;
  /* One line added to every refusal. NULL: a note that headered (.smc) and
   * headerless (.sfc) copies of the right dump both work. */
  const char *rom_help;
  /* Optional native producer publishes the primary 256x224 ARGB field after
   * raster-state capture. The host owns this writable surface. A separate
   * draw_frame may retain a wider image for presentation. */
  void (*publish_native_field)(uint8_t *field, unsigned number);
  /* Controller shortcut shown in Controls, independent of keyboard KeyMap.
   * Default both stick clicks; the player can capture another chord or clear it.
   * Zero retains the established Select+R behavior for existing consumers. */
  int editable_state_menu_controller;
  /* Rewind key this title shipped before F8 ("R"), if it was not F12. An old
   * config.ini that names it is moved to F8. NULL: none. */
  const char *old_rewind_key;
  /* Compose 2*frame_w physical dots per row when the completed PPU field
   * contains hi-res lines. Geometry arguments retain their logical size;
   * the presenter, capture and OSD share the resulting physical surface.
   * Return zero to use SnesHiresPresent's centered authentic field. A custom
   * draw_frame opts in through this hook so its own composition stays under
   * its ownership; a host without draw_frame gets hi-res automatically. */
  int (*draw_hires_frame)(uint8_t *dst, size_t pitch,
                          const SnesHiresField *field,
                          int frame_w, int frame_h, double alpha);
  /* Optional Player 1 title actions, initially unbound. At most three; the
   * canonical word carries them beside both SNES pads (runner_input.h).
   * The title consumes them after recording, before guest controller reads. */
  const char *const *input_action_labels;
  int input_action_count;
  /* An existing visible title mod may request the common coverage bundle. */
  int (*coverage_bundle_enabled)(void);
  void (*attach_window)(struct SDL_Window *window);
  int (*handle_event)(const union SDL_Event *event);
  int (*poll_pause)(int paused);
  int (*present_frame)(const uint8_t *field, int field_width, int field_height,
      int drawable_width, int drawable_height, SnesDesktopPresentSurface *out);
  /* After registration, machine creation and mod activation, before frame 1. */
  void (*on_machine_ready)(void);
  SnesSecondaryViewCallback *secondary_view;
  /* Prepare a writable in-memory cartridge after observing the original input.
   * The title may replace its allocation; the on-disk image remains read-only. */
  int (*prepare_rom)(uint8_t **rom, size_t *size, const char *path);
  const struct RtlGameInfo *(*select_game_info)(void);
  /* Bind existing title content/music preferences to the shared launcher. */
  void (*configure_launcher_settings)(struct RecompLauncherCGameInfo *info,
                                      struct RecompLauncherCSettings *settings);
  /* Drain title content workers while the launcher's settings still exist,
   * before the shared host persists the final choices. */
  void (*launcher_closed)(struct RecompLauncherCSettings *settings);
  /* Declare a title simulation profile after the common launch is decoded.
   * Transport creation, admission, replay and shutdown stay in the engine. */
  int (*configure_netplay)(struct SnesNetplayConfig *config, int from_lobby,
                           int session_variant, char *reason, size_t reason_cap);
  /* A title-owned camera layout over the shared immutable HD jobs. The common
   * presenter owns context, sampler, filters, OSD and swap. Zero uses its normal
   * single-frame/portable path. */
  int (*render_hd_surface)(struct SnesHdGpu *gpu, unsigned scale,
      unsigned width, unsigned height, int visible_samples, struct SnesHdGpuImage *out);
  void (*hd_presented)(unsigned requested_scale, unsigned effective_gpu_scale);
  /* Custom compositors may not implement speculative or blended surfaces.
   * These capability declarations hide controls and leave saved choices intact. */
  int run_ahead_unsupported;
  int frame_blend_unsupported;
  /* A custom completed surface explicitly opts into shared HD composition.
   * Zero preserves existing present_frame hosts' portable presentation. */
  int present_hd;
  /* Session/end are delivered once even when per-frame timings are disabled. */
  int (*host_observation_enabled)(void);
  void (*host_observation)(const SnesHostObservation *observation);
  int netplay_peer_timeout_ms; /* 0 keeps the shared admission default. */
  /* NULL-terminated package ids required by this distribution, independent of
   * whether their features are enabled. Refuse a partial extraction early. */
  const char *const *required_mod_packages;
  /* Shutdown runs before final battery write and netplay/rewind teardown,
   * after frame autosave. Keep state needed by that teardown alive. */
  int (*sram_read_allowed)(void);
  int (*sram_write_allowed)(void);
  /* Zero preserves existing hosts; opt in to the selected, verified image. */
  int lobby_rom_fingerprint;
  /* Migrate title-owned settings/resources before validating a launch plan. */
  void (*mods_initialized)(void);
  /* First two existing input actions perform shared quick save/load. */
  int quick_state_actions;
  int (*quick_state_allowed)(void); /* NULL allows it outside netplay. */
  /* Optional content only: report failures through the Mods provider and keep
   * stock playable. Runs on a worker, before prepare_rom, with shared UI. */
  void (*prepare_content)(const char *original_path);
  const char *content_preparation_label;
  /* A reporting callback requests the window only when actual work starts. */
  int content_preparation_reports_progress;
  /* App battery/state base; NULL derives it from sram_path, then saves. */
  const char *save_root;
  /* Nonzero: the in-game settings menu (snes_settings_menu.h) over the
   * frozen game, opened by [KeyMap] SettingsMenu (default Escape) or
   * [Controller] SettingsGesture (default Select+L). The host lists its own
   * display, audio, RetroAchievements and system items; the title adds its
   * own from on_machine_ready (between audio and achievements). Zero keeps
   * existing hosts exactly as they were. */
  int settings_menu;
  /* Asked when the settings menu opens and on every menu pump. Nonzero keeps
   * the audio device running while the menu is open, playing host streams
   * only (mod_audio.h snes_mod_audio_play_stream: a jukebox, a preview).
   * The guest stays frozen and its own audio is neither produced nor
   * consumed: no S-DSP, MSU-1 or clip output, so the game resumes exactly
   * as it would have. NULL (or zero) pauses the device, as before. */
  int (*settings_menu_audio)(void);
  /* Fast-forward (the Turbo hotkey, a script's `turbo on|off`, the host
   * clearing it, a title speed in force) went on (1) or off (0). Called once per change on the main
   * thread, at a frame boundary before the next frame runs, so the first
   * fast frame already sees it. Presentation only: guest state must not
   * depend on it. NULL: nothing is called. */
  void (*turbo_changed)(int on);
  /* Vsync-aligned decoupled presentation (docs/SMOOTH_MOTION.md). Asked
   * only while presentation_hz decouples. Return nonzero to present with
   * swap interval 1, once per display refresh, with draw_frame's alpha taken
   * for the predicted scanout of that present (phase-locked to the host's
   * own present-return times) instead of the dispatch time. A present that
   * would land on a refresh that already has one waits instead. Turbo,
   * unpaced, DisableFrameDelay, netplay, capture, dummy video and the
   * software renderer keep the timer-paced decoupled path. NULL or zero:
   * the timer-paced path at swap interval 0, exactly as before. */
  int (*presentation_vsync)(void);

  /* Optional synthesized input, ORed into the guest input word once per
   * emulated frame, after the title actions and before the script, capture,
   * debug-server and mod inputs, so replays, rewind and run-ahead record it
   * like a real press. `human` is the word assembled so far (runner_input.h
   * layout). Not called while paused or frozen under a panel, and never in a
   * netplay session. NULL changes nothing. docs/TITLE_UI_HOOKS.md. */
  uint32_t (*title_inputs)(uint32_t human);
  /* Nonzero: the settings menu offers COLOUR FILTER and FILTER STRENGTH
   * ([Graphics] ColorFilter / ColorFilterStrength). The filter itself is
   * applied for every title that selects one (config, SNESRECOMP_COLOR_FILTER
   * or snes_color_lut_set_vision); default none is byte-identical. */
  int color_filter_supported;
  /* A save state was loaded: a numbered or quick slot (hotkey, savestate
   * menu, script, Lua, debug server), a state file (--load-state,
   * --resume-state, Lua savestate.load(path)), a rewind commit, or a state
   * a netplay session applied. `source` is the slot number (>= 0, quick slot
   * SNES_SAVESTATE_QUICK_SLOT) or kRtlStateLoadFile / kRtlStateLoadRewind /
   * kRtlStateLoadOther (common_rtl.h). Called on the main thread right after
   * the host's on_reset for that load, before the next frame runs (a state a
   * netplay session applied: at the start of the next main-loop pass).
   * Several loads between two calls are reported once, with the last
   * source. Not called for a reset,
   * a closed overlay, or the rollbacks run-ahead and netplay make internally.
   * NULL: nothing is called. docs/TITLE_UI_HOOKS.md. */
  void (*on_state_loaded)(int source);


  /* Smooth motion record (docs/SMOOTH_MOTION.md, E1). Asked before each
   * shown field (the one CaptureSimulationFrame draws, run-ahead's speculated
   * picture included). While it returns nonzero the host keeps the last
   * three shown fields as immutable records (snes_motion.h) that the title's
   * draw_frame can draw again with SnesMotionRender, and drops them on every
   * on_reset. Presentation only: recording never changes guest state. NULL
   * or zero records nothing and costs nothing. */
  int (*motion_record)(void);
  /* Bytes of title data per record (record->game), zeroed per record. */
  size_t motion_game_bytes;
  /* After a shown field is recorded, before end_sim_frame: fill
   * record->game (camera, object table, map id). The record may be refused
   * (record->refused); the title may still note why. Guest memory may be
   * read, never written. */
  void (*motion_capture)(struct SnesMotionRecord *record);

  /* A k-times presentation surface (docs/SMOOTH_MOTION.md, E4), so a
   * sub-pixel in-between is not rounded away. Asked before each present:
   * return k, 1..4 (anything else is 1). Above 1 the host presents a surface
   * of frame_w * k by frame_h * k and calls draw_frame_scaled to fill it; the
   * presenter scales it like the frame itself (same aspect, integer scaling
   * and compute_viewport), and the OSD, colour filter, screenshots and frame
   * dumps work on it at that size. Hi-res fields, an enhanced renderer's
   * field and a chosen display shader keep k = 1; HD Mode 7 is not drawn
   * while k > 1. Keep k steady while it is wanted: every change of size
   * reallocates the presenter's texture. NULL: k = 1. */
  int (*present_scale)(int frame_w, int frame_h);
  /* Fill frame_w * scale by frame_h * scale ARGB pixels (frame_w, frame_h
   * are the logical frame). Return 0 to have the host draw the frame at 1x
   * (draw_frame or the PPU field) and enlarge it by pixel repetition. */
  int (*draw_frame_scaled)(uint8_t *dst, size_t pitch, const uint8_t *field,
                           int frame_w, int frame_h, int scale, double alpha);

  /* Nonzero: on the OpenGL presenter, host panels (settings, save states,
   * rewind), title panels (snes_overlay_panel.h) and the title HUD
   * (snes_hud.h) are drawn after the shader chain, nearest and unfiltered,
   * over the frozen or live picture that still goes through it. Zero keeps
   * them composited into the picture before the shader, as before; a title
   * panel can still opt in alone (SnesOverlayPanel.after_shader). The SDL
   * presenter always composites. docs/TITLE_UI_HOOKS.md. */
  int ui_after_shader;

  /* Nonzero: the settings menu previews. While a row marked `previewable`
   * (SHADER, SMOOTHING, COLOUR FILTER, FILTER STRENGTH, and any title row
   * that sets it) is selected, the menu shrinks to a strip at the bottom and,
   * on the OpenGL presenter, the frozen picture above is split: left of the
   * middle as it looked when the menu opened, right of it with the current
   * values. On the SDL presenters only the strip changes. Zero keeps every
   * menu as it was. docs/SETTINGS_MENU.md, "Previewable rows". */
  int settings_preview;
  /* Nonzero: the settings menu offers SMOOTHING ([Graphics] LinearFiltering,
   * snesrecomp_desktop_set_smoothing). */
  int smoothing_supported;
  /* Non-NULL: "Report a problem" (docs/PROBLEM_REPORTS.md). A row in the
   * settings menu and [KeyMap] ReportProblem (default F9) write one zip with
   * a save state, the last seconds of play and a note, for the player to
   * send. The host keeps those seconds in memory while [General]
   * ProblemReports is on, as it is by default. NULL costs nothing. */
  const struct SnesProblemReportTitle *problem_report;
  /* The settings menu's Controls page (controls_panel.h): every key and
   * controller button, changed inside the game. NULL: the page with the
   * button's own names, which is what most titles want. */
  const struct SnesControlsTitle *controls;
} SnesDesktopHostGame;

/* The whole program. Returns the process exit code. */
int snesrecomp_desktop_main(const SnesDesktopHostGame *game, int argc, char **argv);
/* For title setting save hooks; respects an explicitly selected config file. */
const char *snesrecomp_desktop_config_path(void);

/* The last simulated frame's width, as decided by prepare_frame (256 by
 * default). For per-title code that composes against the current frame. */
int snesrecomp_desktop_frame_width(void);
int snesrecomp_desktop_frame_height(void);
void snesrecomp_desktop_set_widescreen(int enabled);
/* Selected PPU renderer, shared by hotkeys and diagnostic playback. Setting
 * this also updates the live config; it does not write the user's file. */
int snesrecomp_desktop_new_renderer(void);
void snesrecomp_desktop_set_new_renderer(int enabled);

/* Ask the host to reset its pacing clock at the next opportunity (a title
 * that just changed its presentation settings). */
void snesrecomp_desktop_request_clock_reset(void);

/* Held-Turbo speed for this session: 0 = as fast as possible (the default),
 * 2..16 = paced at that many times the guest's rate (2x = 120.2 Hz NTSC).
 * Starts from config.ini [General] TurboSpeed; this does not write the file.
 * Returns 0 and changes nothing for any other value. Unpaced runs
 * (--unpaced, DisableFrameDelay = 1), capture and netplay are never capped. */
int snesrecomp_desktop_set_turbo_speed(int multiplier);
int snesrecomp_desktop_turbo_speed(void);

/* A speed-up the title asks for itself, apart from the player's Turbo
 * (docs/FRAME_PACING.md, "Title speed"): 0 or 1 = normal, 2..16 = that many
 * times the guest's rate. Main thread, at any frame boundary; in force from
 * the next frame. Never written to config.ini, and unrelated to TurboSpeed.
 * While the player holds Turbo, Turbo decides. A console reset or a loaded
 * save state clears it before on_reset. Netplay, capture and unpaced runs
 * (--unpaced, DisableFrameDelay = 1) ignore it. Returns 0 and changes nothing
 * for any other value. The second call returns what was asked for, 0 = normal. */
int snesrecomp_desktop_set_title_speed(int multiplier);
int snesrecomp_desktop_title_speed(void);

/* A title's own config.ini keys, set and persisted at once through the
 * engine's writer (comments and unknown lines kept), on the main thread.
 * The key is applied to the live configuration first, as the parser would:
 * a title binding (ConfigSetBindings) or an engine key ([General]
 * TurboSpeed, [Graphics] ColorFilter, ...) takes effect now and stays what
 * the host writes later; an engine key or value the engine does not accept
 * is refused. [KeyMap], [GamepadMap] and [Controller.<guid>] are refused.
 * Names may not hold '#', '[', ']' or line breaks (keys not '='), values not
 * '#', line breaks or surrounding blanks. Returns 1 when written, 0 when
 * refused (nothing changed), -1 when applied but config.ini could not be
 * written. docs/TITLE_UI_HOOKS.md. */
int snesrecomp_desktop_config_set(const char *section, const char *key, const char *value);
/* The current value: live for a key the host writes or a title binding,
 * else as config.ini (then config.local.ini) has it. Returns 1 if found,
 * with `out` holding it (truncated to `cap`), 0 if not. */
int snesrecomp_desktop_config_get(const char *section, const char *key, char *out, size_t cap);

/* Map a pointer position in window coordinates (SDL mouse event x/y) onto
 * the logical field: 0..snesrecomp_desktop_frame_width()-1 by
 * 0..snesrecomp_desktop_frame_height()-1, widescreen columns included and
 * hi-res dot density divided out. Uses the picture rectangle the active
 * presenter (OpenGL or SDL_Renderer) drew the last frame into, including the
 * title's compute_viewport and integer scaling. Returns 0 (outputs untouched)
 * when the pointer is outside the picture or nothing was presented yet;
 * either output may be NULL. docs/TITLE_UI_HOOKS.md. */
int snesrecomp_desktop_pointer_to_field(float wx, float wy, int *fx, int *fy);

/* The OS pointer over the focused game window. Hidden is today's policy and
 * the default: hidden over the game, shown while a host panel is open or the
 * window lacks focus. Visible always shows it. OverPicture shows it while it
 * is over the picture and hides it over the bars. Panels and unfocused
 * windows always show it, whatever the mode. Unknown values mean Hidden. */
enum {
  kSnesPointer_Hidden = 0,
  kSnesPointer_Visible = 1,
  kSnesPointer_OverPicture = 2,
};
void snesrecomp_desktop_set_pointer_mode(int mode);
int snesrecomp_desktop_pointer_mode(void);

/* Split before/after preview over the frozen game (present_preview.h):
 * baseline left of the divider, live settings right of it, on the OpenGL
 * presenter. Call with .baseline = 1 when your menu or panel opens, then
 * .active = 1 while a previewable row is selected. NULL ends it and frees
 * the baseline; the host also ends it when the settings menu or a title
 * panel closes. Returns 1 on the OpenGL presenter, 0 elsewhere (the call
 * does nothing there). docs/TITLE_UI_HOOKS.md, "Split preview". */
int snesrecomp_desktop_set_preview(const SnesPresentPreview *preview);

/* Presenter settings for a title's own rows, applied at once: the host's
 * g_config is updated and the presenter rebuilt (a preset is compiled now),
 * the way the host's own SHADER row does it. Under a split preview only the
 * live side changes; the baseline keeps what it was taken with. Without
 * kSnesDesktopSet_Save nothing asks for config.ini to be written (a later
 * write for another reason still writes the live value); with it the value
 * is written as the host's own rows are (when the menu closes, at exit).
 * Main thread. docs/TITLE_UI_HOOKS.md, "Presenter settings". */
enum { kSnesDesktopSet_Save = 1u };
/* A .glslp or .slangp path (relative paths as in config.ini), or NULL / ""
 * for none; the host copies it. Returns 1 when the running presenter applies
 * it, 0 when it was stored but needs the OpenGL presenter (the SDL ones run
 * no shader; it applies at the next start on OpenGL), -1 when refused (a
 * path of 1024 bytes or more; nothing changed). */
int snesrecomp_desktop_set_shader(const char *preset, unsigned flags);
/* The preset in effect, NULL for none. Valid until the next change. */
const char *snesrecomp_desktop_shader(void);
/* Linear filtering ("smoothing") of the picture: 0 nearest, nonzero linear.
 * Returns 1. */
int snesrecomp_desktop_set_smoothing(int linear, unsigned flags);
int snesrecomp_desktop_smoothing(void);

#ifdef __cplusplus
}
#endif
