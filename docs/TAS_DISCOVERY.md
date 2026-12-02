# Optional TAS replay and checkpoint discovery

TAS discovery is an **additional, opt-in developer method**. Existing static
analysis, disassembly authority, manual routes, coverage capture, regeneration
and validation continue to work unchanged. No movie runs, capture starts or
generation policy changes unless explicitly requested.

A button recording supplies a repeatable route into useful game states. The
controller saves same-build checkpoints, verifies their continuations, then
tries alternate controller inputs from those cuts. This can expose missing
native entry variants, expensive fallback work and reproducible execution errors.
It does not automatically repair or qualify a native gap.

The approach draws on r043v's [deepeel exploration](https://github.com/r043v/deepeel/blob/31528c68dacd4fb5e4fd429a10156f56b2dc8e3b/src/explore/tas.c),
[m0boy SNES sweeps](https://github.com/r043v/m0boy/blob/44c5f89012b963b570e81d149caa7e3397979605/tools/snes_sweep.py)
and the owner's PC Engine checkpoint workflow. This new SNES implementation
uses the runner's existing inputs, snapshots and coverage contracts. No code
from the r043v projects is copied or linked.

The reviewed deepeel revision has no SNES backend. Its
[movie compatibility settings](https://github.com/r043v/deepeel/blob/31528c68dacd4fb5e4fd429a10156f56b2dc8e3b/docs/m0boy-fidelite.fr.md#r%C3%A9glages-de-synchronisation-de-film--dans-deepeel-pas-dans-m0boy)
are recorder/backend specific, and its
[desync comparator](https://github.com/r043v/deepeel/blob/31528c68dacd4fb5e4fd429a10156f56b2dc8e3b/src/core/desync.c)
locates the first differing frame and state block. These are useful design
references, not a ready-made SNES timing profile. m0boy's SNES sweep separately
requires native/interpreted run hashes **and cycles** to agree. The visual map
consumes coverage evidence; it is not a replay-timing dependency. SNESRecomp's
existing co-simulation and coverage facilities should supply the corresponding
evidence before adding another representation.

## Import inputs

Use the original movie file and your own matching ROM. Videos can guide route
selection and comparisons but do not supply exact controller inputs. The tools
do not download ROMs.

```sh
python tools/tas_inputs.py import-bk2 movie.bk2 --rom .local/game.sfc --output .local/recording.json
python tools/tas_inputs.py import-lsmv movie.lsmv --rom .local/game.sfc --output .local/other-recording.json
python tools/tas_inputs.py validate .local/recording.json --rom .local/game.sfc
```

The adapters support NTSC SNES frame-based timelines with one or two standard
digital pads. Foreign states, saved-RAM starts, reset/power actions, LSMV
subframes and unsupported peripherals/layouts refuse explicitly. Imports bind
the exact ROM bytes without trimming copier headers or guessing variants.
Original movie bytes, headers, LogKey and sync settings are retained and checked
again on load. Settings are metadata, not installed configuration.

Canonical `snes-input-recording-1` files contain runs with `frames` and controller
`masks`. Ascending runner bits are B, Y, Select, Start, Up, Down, Left, Right,
A, X, L, R. Recording offsets start at zero; exported host script frames start
at one. Lag input rows remain frames rather than being filtered out.

**Import is not TAS synchronization.** Core timing, lag, initialization and
input latch behavior require separate qualification against the original
movie's reference evidence before claiming its route, timing or ending.
Discovery itself needs none of that (see "Discovery does not need sync"
below): only a claim about the movie's route or ending does.
The discovery controller does not execute an external emulator.

Before presenting a successful TAS demonstration, keep the original input
timeline unchanged and check its observable milestones and ending against the
published reference. Compare the same route on SNESRecomp's interpreted and
compiled paths, then verify checkpoint continuations within each build.
Matching continuations prove repeatability within a build; they cannot detect
an error shared by both executions. A playable board or a retimed recording
does not establish synchronization with the original TAS. Preserve any derived
diagnostic recording separately and label its transformation.

## Build and run

The existing game-neutral internal interpreter needs no generated game project:

```sh
cmake -S cosim -B build/tas-ref -G Ninja -DSNES_COSIM_REF_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/tas-ref --target smw_cosim_ref
python tools/tas_replay.py run .local/recording.json .local/tas-run --rom .local/game.sfc --host build/tas-ref/smw_cosim_ref --checkpoint-frames 600 --trials-per-cohort 4 --chunk-frames 300 --min-frames 600 --stagnation-frames 600 --max-frames 3600 --max-wall-seconds 300
```

Use `.exe` on Windows and supply your compiler/dependency prefix to CMake as
needed. Despite the historical `smw_cosim_ref` name, the target is game-neutral.
It shares runner devices and uses an instruction-granular reference clock;
it is **not an independent accuracy oracle** or exact TAS-timing qualification.
Its existing reference limitations still apply. It reports instruction costs,
without inventing native boundaries or declaring every interpreted PC a gap in
a particular generated program.

A freshly rebuilt game using the shared desktop host can instead use
`--host-kind desktop` to collect actual native/hybrid fallback transfers. The
controller supplies a separate config/save root, disables autosave and captures
through dummy/software video. Optional `--host-config` selects an explicitly
bound config; list relevant external DLLs/data files with repeatable
`--dependency`. An executable hash alone does not cover its entire package.
Old release binaries lack these new session hooks. The controller retains only
an explicit, bound set of OS launch environment values; unrelated runtime/title
overrides such as `SNES_MULTITAP` and Lua ports are not inherited. Native TAS
preserves opposite-direction button combinations exactly; ordinary input keeps
its existing filtering policy.

Whole-program ports which enable automatic controller reads can opt into
retained `$4218–$421F` results by calling `joypad_set_auto_read_latched(1)` from
their initialization hook. Configure this identically for every peer before
loading states. The beam driver performs the automatic read; the API selects
how its results are read. It preserves the last automatic result after host
input changes, including a one-frame button release. It does not implement
intermediate serial shifts during the busy interval. The default retains the
existing two-pad live-read behavior, and the policy is build/host setup rather
than serialized guest state. Other hosts must drive `joypad_auto_read` at their
own automatic-read event before opting in.

`SNESRECOMP_TAS_INPUT_BOUNDARY=vblank-edge` (desktop host; a TAS session, or
plain `--input-script` playback for a visible replay; default `host-frame`)
delivers movie rows where a bsnes-style recorder does. BizHawk (bsnes
compatibility profile) ends every frontend frame at the start of the first
vblank line, V225/H0 without overscan, and installs the next row before the
core resumes: exactly one row per field. The beam frame driver returns a few
clocks after that edge, and a general DMA runs atomically inside its `$420B`
write, so one host frame can span several fields (Illusion of Gaia's boot DMAs
cover about three). In this mode the host installs a row source; the beam
asks it for each field's row at that field's edge and installs it before the
automatic read latches. A host frame covering k fields completes k TAS frames;
a requested checkpoint inside such a frame fails the session instead of
labelling a state that never existed at a host boundary. A frame crossing no
edge, or overscan (recorder edge V240), is refused rather than approximated.
The field count is local to the process, so states and rollback digests are
unchanged. `tas-session.json` records `input_boundary`. This fixes which row is
latched; it does not model intermediate serial bits while the automatic read
is busy.

### BizHawk BSNES (bsnes 0.87) recorder profile

A movie recorded on BizHawk's BSNES core replays only when the port also
reproduces that core's cycle edges. Each switch is opt-in, game-agnostic, and
set from the title's initialization hook before any state loads:

| Switch | bsnes 0.87 behavior it reproduces |
|---|---|
| `RtlApuUseTimingProfile(RTL_APU_TIMING_BSNES_087)`, `RtlApuUseMasterClock(true, 0)` | CPU=21,477,272 / SMP=24,607,104 clock ratio, mid-cycle SMP reads, end-of-cycle SMP writes. An SPC opcode waits only for its port reads; its port writes past the CPU's sync point are staged until the CPU reaches their cycle (a `MOVW` to `$F4/$F5` shows the first byte one cycle early). |
| `snes_set_rdnmi_edge_timing(true)` | RDNMI rise and expiry at H=2 of V225 and V0. |
| `snes_set_power_ram_bsnes087(true)` | "Randomized initial state" WRAM and APU RAM (LFSR seed 0). |
| `snes_set_hvbjoy_bsnes087(true)` | `$4212` bit 0 on the 256-clock automatic-read phase from reset, busy for 4096 clocks; the first tick of a field is decided at the end of the CPU bus block crossing V225. |
| `snes_set_dma_fetch_exact(true)` | A general DMA runs at the edge after the next opcode fetch and pads to that second cycle's speed (8 in slow banks, 6 after a one-byte opcode). |
| `snes_set_hdma_cycle_exact(true)` | HDMA init/run cost: 8-clock start alignment, 8 + transfers, then padding to the interrupted cycle's speed, at the cycle after the one that notices it (run at H=1104, init at line 0 H=12+(line&7)); a port read after that point inside the same instruction waits for it. |

`tools/tas_setup.py` applies this from the movie itself. It reads the
imported recording's core and sync settings, then refuses any recorder other
than BizHawk's libsnes BSNES core (a later bsnes, Snes9x, Faust or lsnes movie
would desync for reasons unrelated to the port):

```sh
python tools/tas_setup.py profile .local/recording.json          # print the switches
python tools/tas_setup.py apply .local/recording.json --project . # write them
```

`apply` fills the `snesrecomp-tas-profile` block that new projects' scaffolded
`src/game_rtl.c` carries (an older port adds the printed block and calls
`GameTasProfile()` from its `.initialize` hook). It covers power-on RAM and an
empty second port from the movie's settings. Run with
`SNESRECOMP_TAS_INPUT_BOUNDARY=vblank-edge`.

The cycle-edge rules use the interpreter's ordered bus cycles (it reports each
read, write and internal cycle in hardware order). A region-paced compiled
instruction that one of those edges falls inside is replayed once by the
interpreter without side effects (reads from a scratch CPU copy, writes
dropped) to recover the same cycle order, and the beam is synced at its end.
Compiled instructions never touch MMIO, which stays interpreted. Aggregate
compiled code and parked time fall back to the default timing.

These traces locate a desync against a reference core. Each is inert unless
set: `SNESRECOMP_NMI_PC_TRACE=<file>` (frame, interrupted PC and master clock
at every NMI), `SNESRECOMP_INSN_TRACE=<file>` with `_FRAMES=a-b` (every
interpreted instruction's PC and clock), `SNESRECOMP_BLOCK_TRACE=<file>` with
`_FRAMES=a-b` (bus-block order), `SNESRECOMP_PORT_LOG=1` and
`SNESRECOMP_SMPIO_LOG=1` with `SNESRECOMP_PORT_LOG_FRAMES=a-b` (CPU and SPC
port traffic, SPC timer registers), `SNESRECOMP_DMA_LOG=1`,
`SNESRECOMP_HDMA_LOG=1`, `SNESRECOMP_JOYPAD_READ_TRACE=<file>` and
`SNESRECOMP_FRAME_STATE_TRACE=<file>`. Compare NMI traces first: the first
frame whose NMI lands on a different PC or clock bounds the search, and an
instruction trace of that frame names the first cycle that differs.

`python tools/tas_setup.py locate nmi --reference ref.csv --ours ours.csv` reports
the first NMI that differs, and the instruction-trace frames to capture next.
`locate frames --reference DIR --ours DIR` compares scene cuts (to and from
black) between two frame captures, for example a reference encode's frames.
This is coarser, and needs Pillow. `python tools/tas_setup.py watch RUN_DIR`
reports a running replay's frame and checkpoint progress. It exits 0 when the
log records a clean exit, 1 on any other exit, and 2 with the last log lines
when nothing in the run directory changes for `--stall-seconds` (default 120).
That way a paused or hung replay is noticed before the window closes.

The whole recording is the default baseline. `--baseline-frames` selects a
prefix. `--process-timeout` must cover the baseline and individual chunks on
your host. `--max-trials` bounds new trials in one invocation.

The runtime reuses `--input-script`, `--exit-at-frame` and `--load-state`.
`SNESRECOMP_TAS_DIR` alone enables new session reports/checkpoints;
`SNESRECOMP_TAS_CHECKPOINT_EVERY` controls periodic cuts. Initial and final cuts
are mandatory. Input/report frame numbers are local to each process, including
after a load. Native snapshots retain the title's `RtlSaveSnapshot` guards;
unsupported snapshot points refuse. Interpreter states have a separate format.
States are bound to the exact host/ROM/config/dependencies by the controller;
they cannot be transferred between native/reference builds or foreign emulators.

Reference TAS states use version 2 to retain live PPU port/write latches in
addition to the rendered picture state. The beam host uses a separate TAS-only
`beam-frame-tas-state-v2` contract which also retains live raster generation
epochs. Ordinary `beam-frame-state-v1` snapshots keep their existing layout and
behavior; incompatible contracts refuse before loading. Native TAS discovery
drains the DSP output ring deterministically without the device-clock host
resampler. TAS WAV capture refuses until resampler continuation is supported;
ordinary playback and non-TAS WAV capture keep their existing paths.

By default each baseline cut is restored in a fresh host, and the exact next
movie segment is replayed. The complete resulting state must match the next
baseline checkpoint byte for byte. Divergence stops with retained evidence.
`--skip-checkpoint-verification` explicitly skips and labels this qualification.
This is internal continuation testing, not foreign-core synchronization.

## Discovery does not need sync

Coverage is the code this build actually executed. A replay that drifts off
the published route still ran real code, so everything it ran is kept and the
movie is always replayed to its end, never cut at the first difference. This
is r043v/deepeel's position (its replays rarely stay in sync either), and it
means discovery works on any port and with any recorder's movie, including
ones snesrecomp cannot reproduce exactly.

Sync still matters for what comes next. Every cut of the baseline seeds the
random runs, and only a replay that stays on route gives cuts deep in the game,
states random input would never reach on its own. Plok shows both sides. Its
synced replay reached the credits with 23,359 observation keys and cuts along
the whole route. With the wrong input boundary it left the route at frame 433:
it still kept 11,882 keys, but every later cut was the game paused in stage
one. A speedrun is also made to finish fast, not to visit everything, so it
skips content that only the random runs from its cuts, or further movies (a
100% run beside an any% run), will reach.

Two reports describe the baseline replay; neither gates coverage:

- `receipts/baseline.stagnation.json` measures novelty per checkpoint segment
  (from the `verify-*` continuations). A stretch of `--movie-stall-frames`
  (default **36000**, ten minutes of game time, deepeel's `CAMP_MOVIE_STALL`)
  with no new observation key is reported as `stagnation`: **probably desynced
  or incompatible**, with the frame where it went quiet. `quiet_at_end_frames`
  names a quiet tail the end of the movie cut short (a Plok replay with the
  wrong input boundary left the route at frame 433 and found nothing new for
  its last 33,367 frames, paused in stage one). Other statuses: `ok`,
  `too_short` (baseline shorter than the threshold) and `not_measured`
  (`--skip-checkpoint-verification`). Novelty counts interpreted-fallback
  keys, not ROM bytes as in deepeel, so replay the baseline on a build that
  still interprets most code; on a mostly compiled build, compiled stretches
  read as quiet.
- `receipts/baseline.sync.json` exists only with `--sync-reference <trace>`
  (desktop host): the baseline's NMI trace (`frame,PC,master clock`) compared
  with the recorder's, reported as `synced`, `diverged` (with the first
  differing interrupt) or `no_trace`. This is the optional exact-sync
  qualification described under the recorder profile; discovery runs the same
  either way. Recorder timing stays out of the default hardware path: it is
  only the per-title opt-in switches above.

`--input-boundary vblank-edge` (desktop host) installs movie rows where a bsnes
recorder does; BizHawk movies need it to follow their route at all.

## Exploration and stopping

Every cut (initial, periodic every `--checkpoint-frames`, final) becomes a
queue item, and every item two tasks of four runs, as in deepeel's campaign
(`src/explore/stack.c`):

| Task | Runs (cohorts) |
| --- | --- |
| Random pads | `random_no_menu` (never Start or Select), `random_no_start` (never Start), `random` twice |
| Splices | `recorded_segments` four times: consecutive movie segments from random positions (5 s each with the deepeel pattern) |

Power-on also gets three more random-pad tasks with their own seeds (deepeel's
`CAMP_BOOT_RANDOM_TASKS 4`).

The default `--input-pattern deepeel` presses each pad state for
`--hold-frames` (8) and holds one press in 32 for 0.5 to 4 s. `block` keeps the
original schedule of one state per `--hold-frames` block. No
PC/register/RAM/RNG edits, forced branches or fabricated interrupts are used.
Random inputs can pause, die or get stuck; removing menu buttons cannot
guarantee progress. Generation is derived from the frame number alone, so the
same inputs result whatever the chunk size. Each chunk starts a fresh process
from the previous real checkpoint. This isolates failures but incurs
startup/snapshot overhead; no speedup is claimed.

Defaults against deepeel (`src/explore/campaign.h` at `0d81175`):

| Parameter | Here | deepeel | Note |
| --- | --- | --- | --- |
| Snapshot interval | `--checkpoint-frames 300` | `CAMP_SNAP_EVERY 300` | same |
| Runs per task | 4 | `CAMP_RANDOM_RUNS 4` | same split: 2 no-Start, 1 of them also no-Select |
| Minimum run | `--min-frames 3600` | `CAMP_RANDOM_MIN 3600` | same |
| Stop after nothing new | `--stagnation-frames 600` | `CAMP_RANDOM_STALL 600` | same |
| Hold pattern | 8 frames, 1 in 32 held 0.5-4 s | `CAMP_RANDOM_HOLD 32` | same |
| Run cap | `--max-frames 36000` | none | a bound on process cost; stagnation still ends most runs first |
| Movie stagnation | `--movie-stall-frames 36000` | `CAMP_MOVIE_STALL 36000` | reported, never cuts the replay |
| Snapshot on gain | `--deep-min-keys 32` | `CAMP_DEEP_MIN 32` | at most one per chunk; counts observation keys, not ROM bytes |
| Requeue productive tasks | `--again-min-keys 64`, `--max-plays 12` | `CAMP_RANDOM_AGAIN 64` / `PASSES 12` | same; keys, not bytes |
| Task priority | yield per process second, score prior, neighbourhood correction, 1 start in 8 to the least-served technique | `CAMP_PRIOR_*`, `CAMP_REGION_*`, `CAMP_FLOOR_EVERY 8` | same constants; keys, not bytes |
| Boot attract | `--boot-min-frames 36000`, `--boot-stall-frames 3600`, `--boot-max-frames 216000` | `CAMP_ATTRACT_MIN` / `STALL` / `MAX` | 0 turns it off |
| Post-movie run | `--post-min-frames 14400`, `--post-stall-frames 7200`, `--post-max-frames 216000` | `CAMP_POST_ATTRACT_MIN 14400` / `STALL 7200` | the cap is deepeel's boot-attract `CAMP_ATTRACT_MAX`; 0 turns it off |

Two runs with no input come before any pad or splice task. The `boot-attract`
run plays the game from power-on with every pad released: at least
`--boot-min-frames`, then until `--boot-stall-frames` pass with nothing new, so
an attract mode or demo loop that shows much of the game plays out. When the
baseline is the whole movie, the `post-movie` run then keeps the game running
from the movie's end state the same way, so the ending and credits play out.
These two runs feed coverage only: their snapshots are recorded but do not
join the queue, as in deepeel since 10c1c01. On Plok the boot attract run found
22 gaps by itself, while the four tasks started from its snapshots found none.
`--idle-snapshots` queues them again, after the cuts (boot attract's first, then
post-movie's); experiments made before this option keep that behaviour.

The queue is a pool of tasks, not a line (`--schedule deepeel`, the default).
The next task is the one expected to find the most new keys per process second:
what its technique (pads or splices) found so far on items of the same kind
(first play or replay) and score magnitude, plus a prior that grows with the
item's score, then corrected by how its 30 s neighbourhood of the game did
against expectation. An item's score is what was found where it was cut: for a
movie cut, the keys the movie found in the segment ending there; for a
snapshot, the keys its chunk found. So snapshots that found a lot, and stretches
where the movie itself kept finding new code, run first, and whichever
technique pays better on this game gets most of the time. One start in eight
goes to the technique served least, so neither starves. Ties go to the lower
bit-reversed item number, which spreads them over the game.

A run that finds `--deep-min-keys` or more new keys in one chunk saves that
chunk's end state as a new item, so exploration continues from places the movie
never went. When a task's four runs together find `--again-min-keys` or more,
that task (not the item's other task) is queued again with fresh seeds, scored
by what it found, up to `--max-plays` plays. Pass-0 trials are named
`trial-<item>-<cohort>-<n>`, later passes `trial-<item>-pNN-<cohort>-<n>`, and
snapshot items take the next free item number. Task picks depend only on
retained receipts (keys found and process seconds), so the audit rebuilds the
same order and a resume continues it. `--schedule cohorts` keeps the old fixed
order (each item once per cohort, in queue order), which is what experiments
created before the weighted schedule keep.

Frame and wall caps stop with their actual reason, even when minimums were not
met. Stagnation requires both minimums, then the specified guest-frame interval
with no new observation keys, evaluated at completed chunk boundaries.
`--min-wall-seconds` defaults to zero; accelerated guest time never substitutes
for wall time. Process wall measurements include startup/shutdown. The hard
wall cap also includes controller processing. A timed-out chunk stays failed.

Novelty is global across the experiment. Keys retain processor, raw PC, M/X and
E; transfer keys also retain caller, transfer kind and fallback reason. Existing
RAM snapshots contribute their historical byte hash. The instruction-cost
collector does **not** retain historical opcode bytes at every PC, so different
self-modifying variants can share a novelty key. This is weaker than the PC
Engine collector's full byte identity, not exhaustive native coverage.

## Evidence and continuation

Experiments retain canonical inputs, launch claims, controller/host/source
hashes, scripts, captures, final-frame PNGs, states, logs and per-chunk gap audits.

```sh
python tools/tas_replay.py audit .local/tas-run
python tools/tas_replay.py resume .local/tas-run --max-trials 12
```

Resume verifies raw artifacts before continuing completed-trial scheduling.
Interrupted/failed trials remain preserved and refused. Investigate and create
a new experiment after fixing their cause; this version does not have the PC
Engine controller's interrupted-attempt recovery.

`receipts/baseline.gaps.json` and per-chunk `*.gaps.json` use the existing
[coverage audit](COVERAGE_FEEDBACK.md). Feed useful original captures into the
normal analysis/regeneration path. Goto landings still need declared boundaries,
RAM code still needs decoded bytes/guards, and bailed/unsafe modes still require
investigation. Build and compare exact routes before qualifying native changes.

Keep experiments in ignored `.local/` or another private directory. They can
contain game code/data/saves and are not distributable test fixtures.

## Visual maps and interchange

The PC Engine visual atlas and interchange format are useful optional follow-up
designs, not TAS replay dependencies. SNES already has source/build-bound v2
coverage records and static disassembly authority. A future map should keep
observed/static/inferred layers separate, leave unknown bytes unknown, and
model mapper-dependent file coordinates explicitly. A PC or colored byte alone
does not authorize native emission.

## Current verification scope

ROM-free tests include an original 32 KiB LoROM fixture executed by the actual
reference CPU and devices. Its six-frame route retires a frame counter six
times and a held-B branch twice. Exact repeat states match; restoring a periodic
cut and replaying its suffix reproduces the uninterrupted complete checkpoint
and final PNG. A separate released-button baseline omits that branch, and
alternate-input exploration discovers its previously unobserved instruction.
The full importer/controller/session path, audit and resume are exercised.

```sh
# After building the target above, set the absolute host path for your shell:
# SNESRECOMP_TAS_REFERENCE_HOST=/absolute/path/to/smw_cosim_ref
python -m pytest tests/test_tas_inputs.py tests/test_tas_replay.py tests/test_tas_session.py tests/test_coverage_replay.py
```

These are authored/internal tests. Private Tic-Tac-Toe consumer tests have also
exercised real compiled execution, fallback capture, retained controller results
and exact checkpoint continuation. Alternate-input trials exposed additional
observations, but those are discovery evidence rather than verified native
promotions.

A precise-timing consumer compiled the observed music-loader entry with
instruction blocks, region pacing and compiled resume, using the existing
master-clock APU timeline. Its 681 original-input frames matched the interpreted
consumer's images and final CPU/master cycle counts. Both builds passed all six
fresh-process checkpoint continuations and seven-run artifact audits. About 2%
of its guest CPU cycles executed as compiled code; this is a small hybrid probe.
Raw states from different tiers retain different private dispatch/cache
bookkeeping, so cross-tier equality is a separate diagnostic comparison from
the controller's exact same-build checkpoint requirement. An earlier aggregate-
timing compiled polling candidate matched images but diverged in CPU/timing;
that candidate does not qualify the native timing baseline.

The published 681-frame Hard-mode Tic-Tac-Toe movie (BizHawk BSNES core)
**synchronizes** on that consumer with vblank-edge delivery, the opt-in BSNES087
APU timing profile and RDNMI edge timing: unchanged inputs reach Hard mode and
"You win" on the published board. Per-frame picture changes correlate 0.993
with the submission encode at zero offset (0.27 one frame off). The controller
run and audit pass on both the hybrid and the all-LLE build, and their
checkpoints differ only in classified host bookkeeping. Without vblank-edge
delivery the same build ends in Normal mode.

The published 26-minute Plok! movie (TASVideos 4365M, BizHawk 2.5.2 BSNES core,
94,999 NMIs) replays to the end credits on an interpreted port with the full
recorder profile above. Every NMI lands on the same PC at the same master clock
as a bsnes 0.87 reference build for the whole run. Hybrid builds generated
with region pacing from static analysis plus a coverage capture hold the same
lockstep for all 94,866 frames.
