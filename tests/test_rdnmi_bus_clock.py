"""Exercise production register/word dispatch and interpreter access timestamps."""
from pathlib import Path
import os
import shutil
import subprocess
import pytest

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def test_rdnmi_production_word_dispatch_samples_each_byte_without_rewinding(tmp_path):
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("C compiler unavailable")
    rtl = (ROOT / "runner/src/common_rtl.c").read_text(encoding="utf-8")
    bridge = (ROOT / "runner/src/snes/interp_bridge.c").read_text(encoding="utf-8")
    cpu = (ROOT / "runner/src/cpu_state.c").read_text(encoding="utf-8")
    # Keep the real dispatch/access functions. Unrelated devices are inert;
    # the beam observer asserts sample order rather than reproducing it.
    source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "cpu_state.h"
#define CART_SUPERFX 1
#define CART_SDD1 2
struct Cart { int type; void *sa1; };
struct Apu { uint8_t outPorts[4]; };
typedef struct Snes { struct Cart *cart; struct Apu *apu; } Snes;
static struct Cart cart;
static struct Apu apu;
static Snes machine = {&cart,&apu};
static Snes *g_snes = &machine;
static void *g_ppu, *g_dma;
CpuState g_cpu;
uint8_t g_memsel;
static bool s_guest_scope_active, edge, refresh;
static uint64_t refresh_at, beam, observed[8];
static unsigned observed_count;
static bool snes_rdnmi_edge_timing_enabled(void) {return edge;}
static bool snes_refresh_at_beam(void) {return refresh;}
static uint64_t snes_next_refresh(Snes *s,uint64_t now) {(void)s;(void)now;return refresh_at;}
static void snes_sync_master_clock(Snes *s,uint64_t clock) {
  (void)s; assert(clock>=beam); beam=clock;assert(observed_count<8);observed[observed_count++]=clock;
}
static uint8_t recomp_read_internal_reg(uint16_t reg) {return reg==0x4210?0x82:0x40;}
static bool cart_has_sa1(void *c) {(void)c;return false;}
static uint8_t sa1_cpu_read(void *c,unsigned b,unsigned a,uint8_t bus) {(void)c;(void)b;(void)a;return bus;}
static bool msu1_enabled(void) {return false;}
static uint8_t msu1_read(unsigned r) {(void)r;return 0;}
static void cart_sync_coprocessors(void *c,uint64_t m) {(void)c;(void)m;}
static uint8_t cart_read(void *c,unsigned b,unsigned a) {(void)c;(void)b;(void)a;return 0;}
static uint8_t ppu_read(void *p,unsigned r) {(void)p;(void)r;return 0;}
static uint8_t snes_read(Snes *s,unsigned r) {(void)s;(void)r;return 0;}
static uint8_t snes_readBBus(Snes *s,unsigned r) {(void)s;(void)r;return 0;}
static uint8_t snes_readReg(Snes *s,unsigned r) {(void)s;(void)r;return 0;}
static uint8_t dma_read(void *d,unsigned r) {(void)d;(void)r;return 0;}
void RtlApuLock(void) {}
void RtlApuUnlock(void) {}
void rtl_sync_apu_for_access_locked(uint16_t r) {(void)r;}
static bool rtl_apu_master_clock(void) {return false;}
static uint8_t rtl_apu_port_observers_read(uint16_t r,uint8_t v) {(void)r;return v;}
void rtl_port_log_cpu(uint16_t r,char w,uint8_t v) {(void)r;(void)w;(void)v;}
static uint64_t s_interp_bus_master;
static unsigned s_interp_bus_cycles;
static int s_interp_bus_timing_active;
static uint16_t s_access_adr;
static uint32_t s_access_lead_lo,s_access_lead_hi;
static void blk_add(unsigned c) {(void)c;}
static void cyc_add(unsigned c) {(void)c;}
'''
    for owning_source, signature in [
        (cpu, "uint32_t cpu_region_speed("),
        (bridge, "static unsigned bridge_region_speed("),
        (bridge, "static void bridge_timing_bus("),
        (bridge, "static void bridge_note_access("),
        (bridge, "uint32_t interp_bridge_access_lead("),
        (rtl, "uint8 ReadRegOpenBus("),
        (rtl, "uint8 ReadReg("),
        (rtl, "uint16 ReadRegWord("),
    ]:
        source += function(owning_source, signature) + "\n"
    source += r'''
static void lda_bus(int word) {
  s_interp_bus_master=0;s_interp_bus_cycles=0;s_interp_bus_timing_active=1;
  bridge_timing_bus(0x009f0c,0);bridge_timing_bus(0x009f0d,0);bridge_timing_bus(0x009f0e,0);
  bridge_timing_bus(0x004210,0);if(word)bridge_timing_bus(0x004211,0);
  bridge_note_access(0x004210,word);
}
static void reset_probe(void) {observed_count=0;g_cpu.master_cycles=1000;beam=1000;}
int main(void) {
  lda_bus(1);assert(interp_bridge_access_lead(0x4210,99)==26);
  assert(interp_bridge_access_lead(0x4211,99)==32);
  reset_probe();edge=false;assert(ReadRegWord(0x4210)==0x4082);
  assert(observed_count==2 && observed[0]==1000 && observed[1]==1000);
  reset_probe();edge=true;assert(ReadRegWord(0x4210)==0x4082);
  assert(observed_count==2 && observed[0]==1026 && observed[1]==1032);
  assert(g_cpu.master_cycles==1000); /* no early instruction retirement */
  g_cpu.master_cycles+=s_interp_bus_master;snes_sync_master_clock(g_snes,g_cpu.master_cycles);
  assert(beam==1036);
  reset_probe();refresh=true;refresh_at=1008;assert(ReadRegWord(0x4210)==0x4082);
  assert(observed[0]==1066 && observed[1]==1072 && g_cpu.master_cycles==1000);
  g_cpu.master_cycles+=s_interp_bus_master+40;snes_sync_master_clock(g_snes,g_cpu.master_cycles);
  assert(beam==1076);refresh=false;
  reset_probe();lda_bus(0);assert(ReadReg(0x4210)==0x82 && beam==1026);
  assert(g_cpu.master_cycles==1000);
  reset_probe();(void)ReadReg(0x4212);assert(beam==1000); /* unrelated policy unchanged */
  reset_probe();s_interp_bus_timing_active=0;(void)ReadRegWord(0x4210);
  assert(observed[0]==1000 && observed[1]==1000); /* access lead cannot leak from a previous opcode */
}
'''
    path = tmp_path / "bus.c"
    path.write_text(source, encoding="utf-8")
    exe = tmp_path / "bus.exe"
    done = subprocess.run([cc,"-std=c11","-Wall","-Wextra","-Werror",
                          "-I",str(ROOT/"runner/src"),str(path),"-o",str(exe)],capture_output=True,text=True)
    assert done.returncode == 0, done.stderr
    subprocess.run([str(exe)],check=True,timeout=10)
