
#ifndef SNES_H
#define SNES_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct Snes Snes;
typedef void (*SnesMasterClockChargeHook)(Snes *snes, uint64_t clocks);
typedef void (*SnesWramWriteLogHook)(uint32_t ram_off, uint8_t value,
                                     const char *via);

#include "cpu.h"
#include "apu.h"
#include "dma.h"
#include "ppu.h"
#include "cart.h"
#include "saveload.h"

struct Snes {
  Cpu* cpu;
  Apu* apu;
  Ppu* ppu;
  Dma* dma;
  Cart* cart;
  uint16 input1_currentState;
  uint16 input2_currentState;
  bool joypadStrobe;
  uint8_t joypad1Index;
  uint8_t joypad2Index;
  uint16_t joypad1Latched;
  uint16_t joypad2Latched;
  bool disableRender;

  // ram data port ($2180-$2183)
  uint32_t ramAdr;
  uint8_t *ram;

  // Guest-visible RDNMI latch. Serialized explicitly in RTLS v10, outside
  // the frozen hPos..divideResult blob so older snapshots keep their layout.
  bool rdnmiPending;

  // Host read scope, not guest state. The caller has charged this access to
  // its master clock; HVBJOY must not add the legacy polling advance too.
  bool cpuReadClocked;
  /* Transient recursion guard while a live event charges the host CPU.
   * Never survives a synchronization call or belongs in a snapshot. */
  bool cpuClockSyncing;
  /* Host ownership: beam evaluates live PPU line/status state for BFD;
   * its later picture replay must not become another hardware scanline. */
  bool ppuBeamState;

  // Field parity: toggles each time the beam wraps to V=0, false after reset.
  // Line 240 of a field with it set is the short line (snes.c). Serialized
  // explicitly in RTLS v12, outside the frozen hPos..divideResult blob.
  bool fieldParity;

  // Host timing anchor; excluded from savestates and reconciled after load.
  uint64_t beamMasterLast;

  // --- saveload blob starts here (hPos .. divideResult) ---
  uint16_t hPos;
  uint16_t vPos;
  double apuCatchupCycles;
  // nmi / irq
  bool hIrqEnabled;
  bool vIrqEnabled;
  bool nmiEnabled;
  uint16_t hTimer;
  uint16_t vTimer;
  bool inNmi;
  bool inIrq;

  /* IRQ comparator instrumentation. A frame-model host cannot measure these
   * from outside: polling the debug server tops out around 20 samples/second
   * against a 60 Hz field, so a match that is swept over is invisible to any
   * external probe. Counted here, they are exact.
   *   dbgIrqLatches   comparator matches that asserted the IRQ line
   *   dbgIrqMissed    FIELDS that ended with the comparator armed and nothing
   *                   latched — i.e. the beam stepped OVER the target, which
   *                   the window test (target inside [h, h+span)) turns into
   *                   no interrupt at all rather than a late one
   *   dbgLastMissedLine  the vTimer value in force when that last happened */
  uint32_t dbgIrqLatches;
  uint32_t dbgIrqMissed;
  uint16_t dbgLastMissedLine;
  uint8_t  dbgLatchedThisField;
  /* Overshoot: arrived on the target line already past the target column, so
   * the match cannot fire this field. The one number that separates "the beam
   * stepped over the interrupt" from "the game never asked for one". */
  uint32_t dbgIrqOvershot;
  uint32_t dbgMissDedupe;
  uint16_t dbgLastOvershotLine;
  uint16_t dbgLastOvershotBy;
  /* Targets programmed behind the beam — see the comment at the $4209 write. */
  uint32_t dbgTargetInPast;
  uint16_t dbgLastPastTarget;
  uint16_t dbgLastPastBeam;
  /* Where the beam actually was when the host delivered NMI, and how far
   * behind the CPU the beam had fallen at that moment. On hardware NMI is a
   * vblank event, so the beam is at ~line 225-262; a value inside the visible
   * field means the host's frame boundary and the PPU's field boundary have
   * drifted apart, and every split the NMI schedules for an early line is
   * already in the past. */
  uint16_t dbgNmiBeamLine;
  uint32_t dbgNmiLateCount;
  uint64_t dbgBeamLagAtNmi;
  bool inVblank;
  /* Beam-timeline HDMA (upstream default): snes_advance_beam runs
   * dma_doHdma at h=1024 of each visible line and dma_initHdma at the field
   * wrap. A frame-model host whose render loop walks the REAL HDMA tables
   * per line (dma_initHdma + dma_doHdma in its draw_ppu_frame) must turn
   * this off via snes_set_hdma_beam_enabled(snes, false), or the tables are
   * consumed twice per frame. Inverted storage so a zeroed struct (tests
   * build Snes on the stack) gets the upstream default: 0 = enabled. */
  bool hdmaBeamOff;
  // joypad
  bool autoJoyRead;
  uint16_t autoJoyTimer;
  bool ppuLatch;
  // multiplication/division
  uint8_t multiplyA;
  uint16_t multiplyResult;
  uint16_t divideA;
  uint16_t divideResult;
};

Snes* snes_init(uint8_t *ram);
void snes_free(Snes* snes);
void snes_reset(Snes* snes, bool hard);
// used by dma, cpu
uint8_t snes_readBBus(Snes* snes, uint8_t adr);
void snes_writeBBus(Snes* snes, uint8_t adr, uint8_t val);
uint8_t snes_read(Snes* snes, uint32_t adr);
void snes_write(Snes* snes, uint32_t adr, uint8_t val);
uint8_t snes_readReg(Snes* snes, uint16_t adr);
void snes_writeReg(Snes* snes, uint16_t adr, uint8_t val);
uint16_t SwapInputBits(uint16_t x);


// snes_other.c functions:

bool snes_loadRom(Snes* snes, const uint8_t* data, int length);
/* Savestate format version for snes_saveload layout (RTLS header). */
void snes_saveload_set_version(uint32_t version);
uint32_t snes_saveload_get_version(void);
void snes_saveload(Snes *snes, SaveLoadInfo *sli);
void snes_catchupApu(Snes *snes);
void snes_advance_master_cycles(Snes *snes, uint32_t clocks);
/* CPU execution observer: live beam-owned HDMA charges the installed host
 * clock hook and walks its additional elapsed time. The raw advance above
 * instead walks an already-accounted physical interval. */
void snes_sync_master_clock(Snes *snes, uint64_t master_clock);
/* Walk physical waiting time without charging stalls again: WAI/idle parks
 * already include the interval during which HDMA holds the CPU bus. */
void snes_sync_master_clock_parked(Snes *snes, uint64_t master_clock);
/* Settle executed CPU time up to a physical field boundary. New HDMA stalls
 * are charged to the CPU but remain beam debt beyond that boundary. */
void snes_sync_master_clock_boundary(Snes *snes, uint64_t master_clock);
/* Scope an independently clocked CPU read. Restore the returned value after
 * dispatch. The caller must synchronize the beam to the charged read clock;
 * ReadRegOpenBus does this for HVBJOY when this scope is active. */
static inline bool snes_set_cpu_read_clocked(Snes *snes, bool clocked) {
  bool previous = snes->cpuReadClocked;
  snes->cpuReadClocked = clocked;
  return previous;
}
/* A host that drives the beam itself (its own per-opcode hPos/vPos walk)
 * must install this: a $420B DMA's guest time is charged through it, and the
 * default (SnesInit installs one) advances g_cpu.master_cycles and syncs the
 * beam, which on such a host moves hPos/vPos behind its back -- the lines
 * crossed never get their HDMA step, the frame-end crossing is never counted
 * and the APU never gets the time. Such a host must also set
 * g_interp_apu_driving, or every $4212 read adds a synthetic 64-clock beam
 * step that can jump over h=1024 and drop that line's HDMA transfer (SimCity
 * scenario view: every 4th scanline one line late, issue #63). */
void snes_set_master_clock_charge_hook(SnesMasterClockChargeHook hook);
/* Notified on every direct WRAM store that bypasses cpu_write8/16 (WMDATA
 * $2180, snes_write's WRAM and mirror stores, i.e. DMA A-bus writes). */
void snes_set_wram_write_log_hook(SnesWramWriteLogHook hook);
/* Next comparator edge for hosts that deliver each raster IRQ separately. */
void snes_set_hdma_beam_enabled(Snes *snes, bool enabled);
void snes_set_ppu_beam_enabled(Snes *snes, bool enabled);
/* Raster-IRQ ownership. A frame-model host that runs the CPU half of a frame
 * first and then delivers every H/V IRQ from its own raster walk, at the line
 * the comparator names, owns the comparator: the CPU-half beam must not ALSO
 * latch it. Latched there, the IRQ has no deliverer inside the CPU half, and
 * the bridge -- which yields to its scheduler whenever an IRQ is pending with
 * I clear -- returns on every instruction from that line to the end of the
 * frame, freezing the guest. Default: enabled (the beam latches). Host policy,
 * not guest state: kept out of the Snes struct and so out of savestates. */
void snes_set_raster_irq_beam_enabled(bool enabled);
/* RDNMI ownership is independent of IRQ/HDMA and field observers. Frame
 * hosts supplying inNmi pulses select false at setup to avoid a second beam
 * edge. Default true; host policy, outside serialized guest state. */
void snes_set_rdnmi_beam_enabled(bool enabled);
/* Opt-in access-clock RDNMI edge/read-clear timing. The beam latches at
 * vblank H=2 and protects the latch from read-clear until H=6. Callers must
 * supply the actual bus-read clock, rather than the instruction start.
 * Default false preserves frame/HLE host behavior. Host policy, not state. */
void snes_set_rdnmi_edge_timing(bool enabled);
/* Opt-in: BizHawk bsnes "randomized initial state" WRAM/APU RAM on cold boot. */
void snes_set_power_ram_bsnes087(bool enabled);
/* Opt-in: $4212 bit 0 (automatic read busy) on bsnes 0.87's global 256-clock
 * tick phase from reset, 4096 clocks long, instead of MesenCE's 4352. Takes
 * effect with the exact HVBJOY read (master-clock APU timeline). */
void snes_set_hvbjoy_bsnes087(bool enabled);
/* The interpreter's view of the CPU's own bus cycles, for device rules that
 * hinge on a cycle edge. Each member may be NULL; see interp_bridge.c. */
typedef struct SnesCpuCycleSource {
  /* 1 if a CPU bus block ended in [lo, hi), 0 if provably none, -1 unknown. */
  int (*block_end_in)(uint64_t lo, uint64_t hi);
  /* The start and speed of the cycle a DMA-unit event due at `t` runs at:
   * 1 found, 0 the CPU has not reached `t`, -1 unknown. */
  int (*cycle_edge_after)(uint64_t t, uint64_t *edge, unsigned *speed);
  /* During a write: clocks from the instruction start to the write's end,
   * and the next instruction's fetch and second-cycle speeds. */
  int (*dma_start_info)(uint32_t *write_end, unsigned *fetch_speed, unsigned *second_speed);
  /* As cycle_edge_after, inside the instruction in progress: 1 when that
   * edge is one of its cycles so far (up to the access being made). */
  int (*cycle_edge_inflight)(uint64_t t, uint64_t *edge, unsigned *speed);
} SnesCpuCycleSource;
void snes_set_cpu_cycle_source(const SnesCpuCycleSource *source);
/* Opt-in: a general DMA started by an interpreted $420B write starts after
 * the next opcode fetch and ends padded to the speed of the next
 * instruction's second cycle (bsnes 0.87 dma_edge), instead of the fixed
 * FastROM lead and 6-clock end. */
void snes_set_dma_fetch_exact(bool enabled);
/* Opt-in: HDMA init/run overhead aligned to the interpreted CPU's cycle grid
 * (8-clock start alignment, end padded to the interrupted cycle's speed, as
 * bsnes 0.87) instead of the flat 18 clocks. */
void snes_set_hdma_cycle_exact(bool enabled);
/* After an interpreted instruction: the time still owed by an HDMA run whose
 * interrupted CPU cycle it decided (0 if none, or not reached yet). */
uint32_t snes_hdma_settle(void);
/* Whether an exact-rule cycle edge (HDMA init/run, V=225 automatic read)
 * falls in [from, to]. False unless one of those rules is enabled. */
bool snes_cycle_edge_near(const Snes *snes, uint64_t from, uint64_t to);
/* During an interpreted access at `access`: the HDMA stall bsnes 0.87 puts
 * before that access within the same instruction (0 if none). */
uint32_t snes_hdma_stall_before(Snes *snes, uint64_t access);
/* Master clock of the first automatic-joypad tick boundary of the field whose
 * V=225 starts at `v225`, under the bsnes 0.87 rule (see snes.c). */
uint64_t snes_autojoy_first_tick_bsnes087(uint64_t v225);
bool snes_rdnmi_edge_timing_enabled(void);
bool snes_next_irq_master(const Snes *snes, uint64_t now, uint64_t *out);

/* Master clocks from the current beam position to the next programmed H/V IRQ
 * match, or 0 when none is scheduled (or one is already pending).
 *
 * For a frame-model host this is a SCHEDULER bound, not a step size: run the
 * CPU only up to the next event, so it cannot execute past a raster split and
 * make the IRQ arrive late. snes_advance_beam's comparator is a window test
 * (target inside [h, h+span)), so an overshoot yields no IRQ at all rather
 * than a late one — and a split scheduled two scanlines after the one that
 * scheduled it, as Gundam Wing does at $00:888E, is lost outright. */
uint32_t snes_master_clocks_until_irq(const Snes *snes);

/* Clocks to the start of scanline `line`, for a host that needs to place its
 * frame boundary on the PPU's field boundary. See the implementation. */
uint32_t snes_master_clocks_until_line(const Snes *snes, uint32_t line);

/* Master clocks line v lasts in a field whose fieldParity is `parity`: 1364,
 * or 1360 for the short line 240 (SNESRECOMP_SHORT_LINE). A field's parity
 * is snes->fieldParity from its V=225 until the beam wraps to V=0. */
uint32_t snes_line_clocks(const Snes *snes, uint32_t v, bool parity);

/* DRAM refresh at the beam (SNESRECOMP_REFRESH_AT_BEAM): 40 master clocks at
 * a fixed H of every line, charged per point the CPU crosses. */
bool snes_refresh_at_beam(void);
/* The first refresh point after master clock `after`. */
uint64_t snes_next_refresh(const Snes *snes, uint64_t after);

/* Freeze (1) / release (0) the beam across an IRQ handler dispatch — see the
 * comment on the implementation. The host's frame loop brackets
 * interp_bridge_run_interrupt with this for raster IRQs. */
void snes_beam_hold(int hold);

extern int snes_frame_counter;
/* Master clocks charged for general DMA since power-on: a frame driver that
 * needs to tell an instruction's own cycles from the DMA it started (the DMA
 * runs in the next instruction's first cycle on hardware) reads the change. */
extern uint64_t g_snes_dma_charged;

#endif
