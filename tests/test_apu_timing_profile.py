"""Source-profile primitives: rational port ordering and power-on SPC phase."""
from fractions import Fraction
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


def compile_run(tmp_path, code, extra=()):
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("C compiler required")
    path=tmp_path/'probe.c';path.write_text(code,encoding='utf-8');exe=tmp_path/'probe.exe'
    subprocess.run([cc,'-std=c11','-O1','-ffunction-sections','-fdata-sections',
                    '-I'+str(ROOT/'runner/src'),'-I'+str(ROOT/'runner/src/snes'),
                    str(path),*map(str,extra),'-Wl,--gc-sections','-o',str(exe)],check=True,capture_output=True)
    subprocess.run([str(exe)],check=True,timeout=10)


def ceil(x):
    return -((-x.numerator)//x.denominator)


def test_original_port_visibility_uses_rational_midcycle_reads_and_cpu_ties(tmp_path):
    rtl=(ROOT/'runner/src/common_rtl.c').read_text(encoding='utf-8')
    apu=(ROOT/'runner/src/snes/apu.c').read_text(encoding='utf-8')
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include "snes/apu_timing.h"
#define RTL_MASTER_PER_SEC 21477270ull
#define RTL_SMP_HALF_PER_SEC 2050560ull
static struct {uint64_t master_cycles;} g_cpu;
typedef struct {uint64_t portClock;unsigned queue;} ProbeApu;
static ProbeApu apu;
typedef struct {void *unused;ProbeApu *apu;} ProbeMachine;
static ProbeMachine machine={0,&apu};
static ProbeMachine *g_snes=&machine;
static RtlApuTimingProfile s_timing_profile;
static int64_t s_apu_spc_offset;
static uint32_t s_apu_lead,access_lead;
static int s_apu_kr,s_apu_kw;
static uint16_t s_apu_access_adr;
static bool s_apu_access_write;
static uint64_t (*s_cpu_access_clock)(uint64_t,uint32_t);
static uint32_t interp_bridge_access_lead(uint16_t adr,uint32_t fallback) {(void)adr;return access_lead?access_lead:fallback;}
static bool snes_refresh_at_beam(void) {return false;}
static uint64_t snes_next_refresh(void *s,uint64_t now) {(void)s;(void)now;return UINT64_MAX;}
static uint32_t snes_hdma_stall_before(void *s,uint64_t at) {(void)s;(void)at;return 0;}
static unsigned apu_portQueueDepth(void *a) {(void)a;return apu.queue;}
'''
    for src,sig in [(apu,'void apu_set_timing_profile('),(apu,'RtlApuTimingProfile apu_timing_profile('),
                    (rtl,'bool RtlApuUseTimingProfile('),(rtl,'static uint64_t rtl_apu_access_master_clock('),
                    (rtl,'static uint64_t rtl_apu_half_ticks('),(rtl,'static uint64_t rtl_apu_b87_cycles('),
                    (rtl,'static int64_t rtl_apu_spc_cycle('),(rtl,'static uint64_t rtl_apu_write_target('),
                    (rtl,'static uint64_t rtl_apu_read_last(')]:
        code+=function(src,sig)+'\n'
    code+='int main(void) {\n'
    code+='assert(apu_timing_profile()==RTL_APU_TIMING_DEFAULT);assert(!RtlApuUseTimingProfile(99));\n'
    code+='assert(RtlApuUseTimingProfile(RTL_APU_TIMING_BSNES_087));apu.portClock=1;assert(!RtlApuUseTimingProfile(RTL_APU_TIMING_DEFAULT));apu.portClock=0;apu.queue=1;assert(!RtlApuUseTimingProfile(RTL_APU_TIMING_DEFAULT));apu.queue=0;\n'
    # Exact clock ties occur at multiples of the reduced ratio denominator;
    # probe each side of integer and half-cycle crossings with independent
    # Fraction arithmetic, rather than copying the C implementation.
    points={0,1,2,20,21,22,21477272,21477271,21477273}
    for cycle in (1,2,3,5,2398,2399,2404,100000):
        for half in (Fraction(cycle),Fraction(2*cycle+1,2)):
            m=half*21477272/1025296
            points.update(int(m)+delta for delta in (-1,0,1,2) if int(m)+delta>=0)
    for master in sorted(points):
        t=Fraction(master*1025296,21477272)
        write=max(0,ceil(t-Fraction(1,2)));read=max(0,ceil(t)-2)
        code+=f'g_cpu.master_cycles={master}ull;apu.portClock={int(t)}ull;assert(rtl_apu_write_target()=={write}ull);assert(rtl_apu_read_last()=={read}ull);\n'
    code+='apu.portClock=0;assert(RtlApuUseTimingProfile(RTL_APU_TIMING_DEFAULT));\n'
    for master in (0,1,26,1000,1000000,10000000):
        half=master*2050560//21477270
        code+=f'g_cpu.master_cycles={master}ull;apu.portClock={half//2}ull;assert(rtl_apu_write_target()=={(half+3)//2}ull);assert(rtl_apu_read_last()=={half//2}ull);\n'
    code+='}\n'
    compile_run(tmp_path,code)


def test_actual_apu_profile_reset_and_ipl_port_phase(tmp_path):
    # Existing fixture supplies inert audio observers/DSP shadow callbacks.
    code=r'''
#define main old_guest_time_main
#include "FIXTURE"
#undef main
#include <assert.h>
#include "snes/spc.h"
int main(void) {
 Apu *a=apu_init();apu_reset(a);
 assert(apu_timing_profile()==RTL_APU_TIMING_DEFAULT);
 assert(a->cpuCyclesLeft==3 && a->spc->sp==0 && !a->spc->z);
 apu_set_timing_profile(RTL_APU_TIMING_BSNES_087);apu_reset(a);
 assert(a->cpuCyclesLeft==0 && a->spc->pc==0xffc0 && a->spc->sp==0xef && a->spc->z);
 assert(apu_runThroughCycle(a,2397,4096) && a->outPorts[0]==0);
 assert(apu_runThroughCycle(a,2398,4096) && a->outPorts[0]==0xaa);
 assert(apu_runThroughCycle(a,2402,4096) && a->outPorts[1]==0);
 assert(apu_runThroughCycle(a,2403,4096) && a->outPorts[1]==0xbb);
 /* The raw opcode access indices above correspond to source writes at the
  * END of cycles2399 and2404. CPU visibility is tested independently by
  * the rational clock primitive, including strict CPU-priority ties. */
 apu_set_timing_profile(RTL_APU_TIMING_DEFAULT);apu_reset(a);
 assert(a->cpuCyclesLeft==3 && a->spc->sp==0 && !a->spc->z);
 apu_free(a);
}
'''.replace('FIXTURE',(ROOT/'tests/runtime_dispatch/apu_port_guest_time_test.c').as_posix())
    compile_run(tmp_path,code,[ROOT/'runner/src/snes'/name for name in ('apu.c','spc.c','dsp.c','dsp_clock.c')])
