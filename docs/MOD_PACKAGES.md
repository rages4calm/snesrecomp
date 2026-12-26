# SNESRecomp mod packages and trusted plugins

For a hands-on guide to making mods with ordinary tools, start with
[`MOD_AUTHORING.md`](MOD_AUTHORING.md).

SNES mod support is an explicit per-game build feature:

```cmake
set(SNESRECOMP_ENABLE_MODS ON CACHE BOOL "" FORCE)
include(${SNESRECOMP_ROOT}/runner/runner.cmake)
```

The framework default is `OFF`; every project the scaffolder produces sets it
`ON` (`tools/new_project`), ships an empty `mods/preloaded` catalog, and wires
the runtime in `src/main.c` -- a title cannot exchange mods with a netplay peer
without it, so it is not left to be remembered. An enabled build also enables
recomp-ui's Mods surface, but that surface remains hidden until the game
initializes the runtime and supplies its provider.

## Product and trust model

The design follows psxrecomp's package/feature split:

- A **package** is an installation, update, provenance, and trust boundary.
- A **feature** is independently enabled and may have boolean, choice, or
  bounded-integer options.
- A **trusted plugin** is game-owned native behavior already statically linked
  into the executable and registered under a stable ID.

`.snesmod` archives are ZIP files with a root `manifest.toml`. Archives contain
data only. They cannot provide native code, symbols, DLLs, or library paths.
The loader accepts stored and DEFLATE entries, verifies CRCs, rejects encrypted
or unsafe paths, caps archives at 4096 files and 256 MiB expanded, stages
extraction, validates the manifest, and publishes a version atomically.

## Package layout

The runtime is initialized with a root directory beside the executable, and
everything else hangs off that root:

```text
<exe-dir>/mods/preloaded/          <- the root a scaffolded title passes to
  state.toml                          snes_mod_runtime_initialize_c()
  packages/
    example.display/
      1.0.0/
        manifest.toml
```

`state.toml` is USER state (which features are on, with which options), written
at run time. `packages/` is BUILD output.

**A title never spells that destination.** It declares where its own packages
come from and the framework stages them:

```cmake
snesrecomp_target_mod_catalog(<target> ${CMAKE_SOURCE_DIR}/mods/preloaded)
```

`runner.cmake` owns the layout, so changing it later touches one file instead
of every port, and two guards make "the title forgot" impossible: a project
with packages that never declares them fails to CONFIGURE, and a declared
package that does not arrive fails the BUILD. Pass `NONE` instead of a
directory to state, explicitly, that a title ships no catalog. Built-in
features should default to disabled.

Older titles predate this: they hand-wrote a `copy_directory` into
`<exe-dir>/mods` and initialize the runtime from `mods` rather than
`mods/preloaded`. That layout still works — the root is whatever the title
passes — but it is per-title, which is exactly what the function above exists
to end. Moving one is two lines: the CMake call, and the root string in
`main.c`.

## Manifest format 1

```toml
format_version = 1
id = "example.display"
version = "1.0.0"
name = "Example Display Enhancements"
author = "Example Author"
description = "Game-specific presentation features."
license = "MIT"
resolver = "declarative"
save_compatibility = "shared"

[[target]]
game_id = "example-game-us"
rom_sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

[[feature]]
id = "widescreen"
name = "Widescreen (16:9)"
description = "Enables the game's surveyed widescreen implementation."
group = "Display"
default_enabled = false

[[plugin]]
feature = "widescreen"
id = "example.widescreen"
```

A feature that only works on top of another declares it with `requires`, a
comma-separated list of `package-id/feature-id`:

```toml
[[feature]]
id = "learner"
name = "Learner Mode"
requires = "example.coop/coop"
```

Enabling the feature enables everything it requires (transitively, each one
settling its own plugin rivals). Turning a requirement off, or deselecting it
because a rival claimed the same plugin, turns its dependents off too. The
launcher appends "Requires <name>." to the feature's description. A
requirement that is not installed, or a saved state that holds a dependent
without its requirement, is a validation error, so the plan is refused rather
than run partly.

Options use the same feature-oriented concepts exposed by recomp-ui:

```toml
[[option]]
feature = "example-feature"
id = "mode"
label = "Mode"
type = "choice"
default = "stock"

[[option.choice]]
value = "stock"
label = "Stock"

[[option.choice]]
value = "enhanced"
label = "Enhanced"
```

Supported option types are `boolean`, `choice`, and bounded `integer`. The
initial SNES runtime exposes options and persists them for plugins that add
typed query services later; the first MMX integrations need only activation.

## Trusted host PCM overlays

Trusted static plugins may register bounded copied signed-16 PCM (16 MiB total)
with `snes_mod_audio_register_pcm_s16`, then start overlap-safe one-shots with
`snes_mod_audio_play`. Clips declare mono/stereo layout and source rate; the
runner resamples them deterministically onto the actual output-device rate and
mixes with integer gain (0-200%) and stereo saturation. Unregistering a clip
stops its voices; reset and successful save-state loads stop every voice while
keeping registrations available for the active trusted plugin plan.

The mixer has no SDL device or callback of its own. In `RtlRenderAudio` it runs
immediately after the S-DSP output has been delivered at the device rate by
recomp-audio-core and MSU-1 has been mixed over it. This preserves the normal
device clock. With no registered or playing clips the mix call is a no-op and
native/MSU output is unchanged.

### Streaming voices

A stream is PCM the caller produces on demand rather than a registered clip:
a private second SPC core playing music at 1x while the game fast-forwards, a
jukebox, a decoder. `mod_audio.h`:

```c
typedef int (*SNESModAudioPull)(void *user, int16_t *dst, int max_frames);
SNESModAudioStream snes_mod_audio_play_stream(SNESModAudioPull pull, void *user,
                                              uint32_t sample_rate,
                                              uint32_t channels,
                                              int gain_percent);
int      snes_mod_audio_set_stream_gain(SNESModAudioStream stream, int gain_percent);
void     snes_mod_audio_stop_stream(SNESModAudioStream stream);
int      snes_mod_audio_stream_active(SNESModAudioStream stream);
uint32_t snes_mod_audio_stream_underruns(SNESModAudioStream stream);
```

- Up to `SNES_MOD_AUDIO_MAX_STREAMS` (4) at once; rate 8000-192000 Hz, mono
  or stereo, gain 0-200%.
- The mixer pulls source frames as the device consumes them (at most 513
  buffered per stream) and resamples them onto the device rate by linear
  interpolation with a 32.32 phase, after the guest S-DSP, MSU-1 and clip mix.
  It is clocked by the audio device, never by guest frames, so a stream plays
  at 1x whatever the guest does (turbo, a stall, a frozen menu).
- `pull` runs on the audio thread with the APU lock held. It returns the frames
  it wrote; fewer than asked is an underrun (that output is silent, the stream
  holds its place and stays active), a negative value ends the stream. After
  `snes_mod_audio_stop_stream` returns, `pull` is never called again for that
  handle.
- A gain change ramps over the next device block, so a crossfade is a gain
  step per frame on each of two streams.
- Streams are host presentation, not guest state: `snes_mod_audio_stop_all`
  (reset, state load) leaves them alone, and they are mixed even while the
  host plays no guest audio: during the startup prefill and, when the title
  opts in, over the frozen game in the settings menu.
- A private second core behind a stream (its own `apu_init()`) feeds the
  global audio trace (`audio_trace.h`: samples, DSP register writes,
  consumption, S-SMP port traffic) like the console's APU unless told not to:
  `apu_setAudioTrace(apu, false)` keeps that instance, and its `Dsp`, out of
  it, so the trace, the debug server's audio queries and the diagnostics
  built on them describe the game alone. It is host policy (never serialized)
  and changes nothing the instance produces; the default stays traced. A bare
  `Dsp` sets `dsp->noAudioTrace = true`.

A title that wants a stream audible in the settings menu (a jukebox page)
sets `SnesDesktopHostGame.settings_menu_audio`. The host asks it when the
menu opens and on every menu pump; while it returns nonzero the audio device
keeps running and plays host streams only, without a gap at either edge (the
block being played is kept, not cleared). The guest stays frozen: its S-DSP
ring, the render servo and fade, MSU-1 and clips are neither produced nor
consumed, so the game resumes exactly as it would have, and without added
latency: at close the guest's own audio continues at once from its ring as
it was left (its fill level and priming kept, not re-primed), and when the
rest of the block being played is silence (no stream, or a silent one) it is
dropped, so the guest's audio is what the device's next request gets. A
block that carries stream audio still plays out. When the hook is NULL
or returns zero the device is paused, as before. The breadcrumb at menu close
counts the host-only blocks played. Headless `--capture-wav` has no device:
there each menu pump (or title panel pump with `keep_audio`) appends one
simulated frame's worth of the streams alone to the WAV (about 799 samples at
the capture's 48 kHz, the same per-frame counts guest frames get), so a stream
played in the menu is captured; one step per pump keeps a scripted capture
deterministic. Without host-only audio the capture is unchanged.
- With no stream active, nothing changes: the guest mix is byte-identical.

## Plugin registration

Game code registers trusted behavior before `main()`:

```c
#include "mod_runtime.h"

static void enable_widescreen(void) {
  GameDisplay_SetWidescreenEnabled(true);
}

static void reset_display_mods(void) {
  GameDisplay_SetWidescreenEnabled(false);
}

SNES_MOD_CONSTRUCTOR(register_display_mods) {
  snes_mod_register_reset_callback(reset_display_mods);
  snes_mod_register_activation_plugin(
      "example.widescreen", enable_widescreen);
}
```

On Play, the runtime verifies the selected stock ROM, resolves all enabled
features, rejects missing or multiply claimed plugin IDs, persists state, runs
each registered reset callback, then activates the resolved plugins. Reset
callbacks make the package state authoritative over old config files: disabling
widescreen restores native 4:3 on the next launch even if a legacy config once
stored `Widescreen = 1`.

An optional `experimental = true` in a `[[feature]]` marks it with the
launcher's Experimental channel badge. Omitted or false remains Stable;
this metadata does not change activation, defaults or network identity.

A feature may declare `distinct_options = "first-position,second-position"`
to require distinct values for two or more of its choice options. The IDs must
refer to choice options in that same feature. Enabled features with duplicate
assignments show a diagnostic using the option labels and cannot commit a plan
until corrected. Disabled features do not block Play. This supports exclusive
control positions and similar assignments without a separate settings system.

Features that claim the same plugin ID are alternatives. Enabling one, by
feature or by package, deselects every other enabled feature claiming any of
its plugins, so a package can declare mutual exclusion by also claiming its
rival's plugin. A saved state that still has two claimants enabled is reported
as a conflict on Play. `tests/mod_resources/exclusive_plugin_test.cpp` covers
this through the real launcher provider.

Trusted runtime mods support guest-RAM writes, guarded writes to the loaded
game image/cartridge, hooks and content overlays/imports. Keep the original
on-disk image read-only and use it as the recompilation input; loaded-image
writes are a separate runtime contract. Preserve target identity, expected-byte
guards, conflict checking, plan fingerprints and transactional rollback.
Those checks validate operations and must never become a blanket prohibition
on guest-RAM or in-memory image writes. Package order is not an implicit patch
priority, and runtime capabilities do not authorize arbitrary downloaded code.

## Temporary session selections

`snes_mod_runtime_begin_temporary_c()` snapshots the current feature choices
and package versions once. A lobby may then enable required features or adopt
the host's canonical configuration and commit it normally. Commits persist the
offline choices while the temporary selection is active. Resource picker
paths (including shared source ROM paths) remain local durable preferences.
`snes_mod_runtime_end_temporary_c()` restores offline choices, clears the
committed plan/cosmetic grants, and revalidates. Call it when leaving the
netplay flow without launching. No paths enter the network's effective set.

The desktop host exposes `configure_launcher`, `prepare_netplay` and
`netplay_ready` title hooks to stage a session policy, reject an invalid plan
before commit, and reject required plugins that failed to activate. A failed
network start never silently falls back to offline play. Netplay cold boots
without local SRAM/autosaves and blocks state-changing emulator shortcuts;
the synchronized game's own pause controls remain available.

## Deprecated patched-ROM recompilation path

Do not recompile ROM hacks or use the legacy `[[patch]]` plus recompiled
content-variant path for new mods. Reimplement the hack's intended behavior
and data through a `.snesmod` against the supported stock ROM. See
[the authoring guide](MOD_AUTHORING.md#reimplement-an-existing-rom-hack).

The engine retains legacy manifest parsing for compatibility and reports a
deprecation warning when a package declares `[[patch]]`. This is not an
authoring recommendation. The remaining program-module and selector internals
are described in [Content Variants](CONTENT_VARIANTS.md) for maintainers.
Title-specific ingestion/import engines, including Super Mario World's and
F-Zero Forever's, are separate work and are not deprecated by this notice.
