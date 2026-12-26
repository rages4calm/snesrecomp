/* $4212 at the access's own clock (SNESRECOMP_HBLANK_EXACT, _HVBJOY_EXACT)
 * and the DRAM refresh points (snes_next_refresh), on the real beam. The
 * access lead is the harness's fallback, 20 clocks. */
#define rtl_cpu_master_now harness_rtl_cpu_master_now
#define joypad_auto_read harness_joypad_auto_read
#define main hdma_harness_main
#include "hdma_timing_test.c"
#undef main
#undef joypad_auto_read
#undef rtl_cpu_master_now
#include <assert.h>
#include <stdlib.h>

static uint64_t s_now;
uint64_t rtl_cpu_master_now(void) { return s_now; }

static uint8_t read_at(Snes *s, uint64_t now) { s_now = now; return snes_readReg(s, 0x4212); }

/* The automatic reads the beam walk performs (joypad_auto_read). */
static unsigned s_auto_reads;
void joypad_auto_read(struct Snes *snes) { (void)snes; ++s_auto_reads; }

/* Walk line 224 into line 225 (it starts at `line`) up to `to` clocks into it;
 * return how many automatic reads the walk latched. */
static unsigned walk_vblank(Snes *s, uint64_t line, uint64_t to) {
  s->vPos = 224; s->hPos = 0; s->beamMasterLast = line - 1364;
  s_auto_reads = 0;
  snes_sync_master_clock(s, line + to);
  return s_auto_reads;
}

int main(void) {
  setenv("SNESRECOMP_HBLANK_EXACT", "1", 1);
  setenv("SNESRECOMP_HVBJOY_EXACT", "1", 1);
  Snes s = {0};
  Dma dma = {0};
  s.dma = &dma;
  s.hdmaBeamOff = true;
  g_interp_apu_driving = 1;

  /* Bit 7 at the read's clock, 20 clocks past the instruction's start, while
   * the beam itself is still on line 224. */
  s.vPos = 224; s.hPos = 1300; s.beamMasterLast = 1000;
  assert((read_at(&s, 1000) & 0x80) == 0);       /* H 1320 of line 224 */
  assert((read_at(&s, 1050) & 0x80) == 0x80);    /* H 6 of line 225 */
  assert(s.vPos == 224 && s.hPos == 1300);       /* the beam did not move */

  /* Bit 0: the automatic read from the first clock 128 past a multiple of 256
   * and at least 3 after line 225 began, for 4352 clocks. */
  s.autoJoyRead = true;
  s.vPos = 225; s.hPos = 0; s.beamMasterLast = 256000;
  assert((read_at(&s, 256128 - 20 - 1) & 1) == 0);
  assert((read_at(&s, 256128 - 20) & 1) == 1);
  assert((read_at(&s, 256128 + 4351 - 20) & 1) == 1);
  assert((read_at(&s, 256128 + 4352 - 20) & 1) == 0);
  s.beamMasterLast = 256126;                     /* line 225 at 128 - 2: the next 128 */
  assert((read_at(&s, 256128 - 20) & 1) == 0);
  assert((read_at(&s, 256384 - 20) & 1) == 1);

  /* Bit 6 (H-blank) at the read's clock: from H 1096 (dot 274) to H 3 of the next line. */
  s.autoJoyRead = false;
  s.vPos = 10; s.hPos = 0; s.beamMasterLast = 8000;
  assert((read_at(&s, 8000 + 1095 - 20) & 0x40) == 0);
  assert((read_at(&s, 8000 + 1096 - 20) & 0x40) == 0x40);
  assert((read_at(&s, 8000 + 1363 - 20) & 0x40) == 0x40);
  assert((read_at(&s, 8000 + 1364 + 3 - 20) & 0x40) == 0x40);
  assert((read_at(&s, 8000 + 1364 + 4 - 20) & 0x40) == 0);
  /* Turned on ($4200 bit 0) after the read's decision point, 128 clocks past
   * its start: no read in this field, the bit stays 0. Before it: the read. */
  s.autoJoyRead = true;
  s.beamMasterLast = 256000;
  s.vPos = 225; s.hPos = 0;
  s.autoJoyEnableClock = 256128 + 128;
  assert((read_at(&s, 256128 + 1000) & 1) == 0);
  s.autoJoyEnableClock = 256128 + 127;
  assert((read_at(&s, 256128 + 1000) & 1) == 1);
  s.autoJoyEnableClock = 0;

  /* The same decision drives the read itself: the walk reads the pads once, at
   * the decision point (line 225 from 256000: H 256), and not at all in a
   * field whose read was turned on after it. */
  assert(walk_vblank(&s, 256000, 256) == 0);
  snes_sync_master_clock(&s, 256000 + 257);
  assert(s_auto_reads == 1);
  snes_sync_master_clock(&s, 256000 + 4000);
  assert(s_auto_reads == 1);
  s.autoJoyEnableClock = 256000 + 256;
  assert(walk_vblank(&s, 256000, 4000) == 0);
  s.autoJoyEnableClock = 256000 + 255;
  assert(walk_vblank(&s, 256000, 4000) == 1);
  s.autoJoyRead = false;
  assert(walk_vblank(&s, 256000, 4000) == 0);

  /* A $4200 write records its own clock: the CPU's plus the access lead
   * (the harness reports none, so the 20-clock fallback). */
  s.autoJoyEnableClock = 0;
  s.vPos = 224; s.hPos = 0; s.beamMasterLast = 256000 - 1364;
  s_now = 256000 + 235;
  snes_writeReg(&s, 0x4200, 0x01);
  assert(s.autoJoyRead && s.autoJoyEnableClock == 256000 + 255);
  snes_writeReg(&s, 0x4200, 0x01);              /* already on: unchanged */
  assert(s.autoJoyEnableClock == 256000 + 255);
  s_auto_reads = 0;
  snes_sync_master_clock(&s, 256000 + 4000);
  assert(s_auto_reads == 1);
  snes_writeReg(&s, 0x4200, 0x00);
  s_now = 256000 + 236;                          /* 20 later: 256, too late */
  snes_writeReg(&s, 0x4200, 0x01);
  assert(s.autoJoyEnableClock == 256000 + 256);
  assert(walk_vblank(&s, 256000, 4000) == 0);
  assert((read_at(&s, 256000 + 1000) & 1) == 0);

  /* Reconciliation preserves the restored enable timestamp. */
  s.autoJoyEnableClock = 999999999;
  snes_rebase_master_clock(&s, 256000);
  assert(s.beamMasterLast == 256000 && s.autoJoyEnableClock == 999999999);
  s.vPos = 225; s.hPos = 0;
  assert((read_at(&s, 256128 + 1000) & 1) == 0);
  assert(walk_vblank(&s, 256000, 4000) == 0);
  s.autoJoyEnableClock = 0;

  /* Refresh points: H = 538 - (the line's start & 7). */
  s.vPos = 10; s.hPos = 0; s.beamMasterLast = 8000;          /* start & 7 = 0 */
  assert(snes_next_refresh(&s, 8000) == 8538);
  assert(snes_next_refresh(&s, 8538) == 8000 + 1364 + 538 - 4);
  s.beamMasterLast = 8004;                                   /* start & 7 = 4 */
  assert(snes_next_refresh(&s, 8004) == 8004 + 534);

  /* What the idle-loop skip asks: $4212's bits at a clock, and the next clock
   * one of them changes, against the bits themselves clock by clock; the next
   * RDNMI against the walk. */
  assert(snes_hvbjoy_by_clock(&s));
  g_interp_apu_driving = 0;
  assert(!snes_hvbjoy_by_clock(&s));             /* a read ticks the beam */
  g_interp_apu_driving = 1;
  s.autoJoyEnableClock = 0;
  static const struct { int v, h; bool joy; } from[] = {
      {10, 0, false}, {10, 3, false}, {10, 4, false}, {10, 1095, false}, {10, 1096, false},
      {223, 1000, true}, {224, 1363, true}, {225, 0, true}, {225, 100, true}, {225, 700, true},
      {228, 200, true}, {229, 1300, true}, {240, 1200, false}, {261, 1100, true}, {0, 0, true}};
  for (unsigned k = 0; k < sizeof from / sizeof *from; k++) {
    s.vPos = (uint16_t)from[k].v; s.hPos = (uint16_t)from[k].h;
    s.autoJoyRead = from[k].joy; s.beamMasterLast = 300000 + k * 77;
    for (unsigned mask = 1; mask < 256; mask <<= 1) {
      if (!(mask & 0xc1)) continue;
      const uint64_t next = snes_next_hvbjoy_change(&s, (uint8_t)mask);
      const uint8_t now = snes_hvbjoy_at(&s, s.beamMasterLast) & mask;
      uint64_t t = s.beamMasterLast + 1;
      const uint64_t end = t + 262u * 1364u;
      while (t < end && (snes_hvbjoy_at(&s, t) & mask) == now) t++;
      assert(next > s.beamMasterLast && next <= t);
      if (mask != 1) assert(next == t);          /* bit 0 may be told early */
    }
    s_now = s.beamMasterLast + 500;
    assert((snes_hvbjoy_at(&s, s_now + 20) & 0xc1) == (read_at(&s, s_now) & 0xc1));
    if (!(from[k].v == 225 && from[k].h == 0)) {
      Snes w = s;
      const uint64_t set = snes_next_rdnmi_master(&w);
      w.rdnmiPending = false;
      while (w.beamMasterLast + 1000 < set) snes_sync_master_clock(&w, w.beamMasterLast + 1000);
      snes_sync_master_clock(&w, set - 1);
      assert(!w.rdnmiPending);
      snes_sync_master_clock(&w, set);
      assert(w.rdnmiPending && w.vPos == 225 && w.hPos == 0);
    }
  }
  s.vPos = 225; s.hPos = 0; s.beamMasterLast = 5000;
  assert(snes_next_rdnmi_master(&s) == 5000);

  puts("$4212 at the access: vblank and auto-joypad edges, one read decision; refresh points PASS");
  return 0;
}
