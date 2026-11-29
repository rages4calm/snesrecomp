/* Exact edge oracle: BizHawk 2.6.1 vendored BSNES cpu/timing/irq.cpp
 * poll_interrupts/rdnmi; timing.cpp ticks by 2 and polls on H&2.
 * This peripheral probe exercises the real beam walk and register code.
 * Native consumer tests must additionally qualify the actual bus-read clock. */
#define main hdma_harness_main
#include "hdma_timing_test.c"
#undef main
#include <assert.h>

static void at_vblank_start(Snes *s, unsigned line) {
  s->vPos=(uint16_t)(line-1);s->hPos=1360;
  s->rdnmiPending=false;s->inNmi=false;
  snes_advance_master_cycles(s,4);
  assert(s->vPos==line && s->hPos==0);
}
int main(void) {
  Cpu cpu={0};Dma dma={0};Ppu ppu={0};Snes s={0};
  s.cpu=&cpu;s.dma=&dma;s.ppu=&ppu;s.ram=ram;s.hdmaBeamOff=1;
  /* Default behavior remains the legacy H=0, immediate read-clear policy. */
  assert(!snes_rdnmi_edge_timing_enabled());
  at_vblank_start(&s,225);
  assert(snes_readReg(&s,0x4210)==0x82);
  assert(snes_readReg(&s,0x4210)==2);
  s.vPos=261;s.hPos=1360;s.rdnmiPending=true;
  snes_advance_master_cycles(&s,4);
  assert(s.vPos==0 && s.hPos==0 && snes_readReg(&s,0x4210)==2);
  snes_set_rdnmi_edge_timing(true);
  for(unsigned nmi=0;nmi<2;++nmi) {
    s.nmiEnabled=nmi;
    at_vblank_start(&s,225);
    assert(!s.rdnmiPending && snes_readReg(&s,0x4210)==2);
    snes_advance_master_cycles(&s,2);
    assert(s.hPos==2 && s.rdnmiPending);
    assert(snes_readReg(&s,0x4210)==0x82 && s.rdnmiPending);
    snes_advance_master_cycles(&s,2);
    assert(s.hPos==4 && snes_readReg(&s,0x4210)==0x82 && s.rdnmiPending);
    /* Later polling can see the SAME edge again, even long after hold. */
    snes_advance_master_cycles(&s,80);
    assert(snes_readReg(&s,0x4210)==0x82 && !s.rdnmiPending);
    assert(snes_readReg(&s,0x4210)==2);
    snes_advance_master_cycles(&s,100);
    assert(snes_readReg(&s,0x4210)==2); /* no re-latch on later advance */
    at_vblank_start(&s,225);snes_advance_master_cycles(&s,6);
    assert(s.hPos==6 && snes_readReg(&s,0x4210)==0x82);
    assert(!s.rdnmiPending && snes_readReg(&s,0x4210)==2);
  }
  /* Coarse beam batches must latch even when they cross the entire hold. */
  at_vblank_start(&s,225);snes_advance_master_cycles(&s,200);
  assert(snes_readReg(&s,0x4210)==0x82 && snes_readReg(&s,0x4210)==2);
  /* vcounter(2) delays the falling edge too: unread latch survives V0/H0
   * and H1, then expires at H2. A read before expiry still clears normally. */
  for(unsigned h=0;h<=2;++h) {
    s.vPos=261;s.hPos=1360;s.rdnmiPending=true;
    snes_advance_master_cycles(&s,4+h);
    assert(s.vPos==0 && s.hPos==h);
    assert(snes_readReg(&s,0x4210)==(h<2 ? 0x82 : 2));
    assert(!s.rdnmiPending);
  }
  s.vPos=261;s.hPos=1360;s.rdnmiPending=true;
  snes_advance_master_cycles(&s,104);
  assert(s.vPos==0 && s.hPos==100 && !s.rdnmiPending);
  /* Overscan changes the source vblank line, not the edge phase. */
  ppu.setini=4;
  at_vblank_start(&s,225);snes_advance_master_cycles(&s,6);
  assert(snes_readReg(&s,0x4210)==2);
  at_vblank_start(&s,240);snes_advance_master_cycles(&s,2);
  assert(snes_readReg(&s,0x4210)==0x82 && s.rdnmiPending);
  snes_advance_master_cycles(&s,4);
  assert(snes_readReg(&s,0x4210)==0x82 && snes_readReg(&s,0x4210)==2);
  /* Frame hosts retain independent ownership and inNmi read-clear. */
  snes_set_rdnmi_beam_enabled(false);ppu.setini=0;
  at_vblank_start(&s,225);snes_advance_master_cycles(&s,2);
  assert(!s.rdnmiPending);
  s.inNmi=true;
  assert(snes_readReg(&s,0x4210)==0x82 && snes_readReg(&s,0x4210)==2);
  snes_set_rdnmi_beam_enabled(true);snes_set_rdnmi_edge_timing(false);
  puts("RDNMI opt-in: H2 rising/falling edges, H2/H4 hold, H6 clear, duplicate poll, batch, overscan, ownership PASS");
  return 0;
}
