"""The comparison tools can fail: what they must report, and must not."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.parametrize('second,flags,code', [
    ({1: 'aa', 2: 'bb', 3: 'cc'}, [], 0),
    ({1: 'aa', 2: 'bb', 3: 'dd'}, [], 1),
    ({1: 'aa', 2: 'bb'}, [], 2),                  # stopped early
    ({1: 'aa', 2: 'bb'}, ['--partial'], 0),
    ({1: 'aa', 2: 'dd'}, ['--partial'], 1),
    ({7: 'aa'}, ['--partial'], 2),                # nothing in common
])
def test_fp_compare_exit_code(tmp_path, second, flags, code):
    files = []
    for name, frames in (('a.txt', {1: 'aa', 2: 'bb', 3: 'cc'}), ('b.txt', second)):
        files.append(str(tmp_path / name))
        Path(files[-1]).write_text(''.join(f'{f} {h}\n' for f, h in frames.items()))
    run = subprocess.run([sys.executable, str(ROOT / 'tools/fp_compare.py'), *flags, *files],
                         capture_output=True, text=True)
    assert run.returncode == code, run.stdout


def test_cosim_hashes_the_live_flags(tmp_path):
    """Generated code leaves cpu->P stale after CMP, ADC and shifts: neither
    the CPU hash nor its dump may depend on it, and an injected P must reach
    the flags the code reads."""
    compiler = os.environ.get('CC') or shutil.which('gcc') or shutil.which('cc')
    if not compiler:
        pytest.skip('C compiler required')
    source = tmp_path / 'cosim_flags.c'
    source.write_text('''
#include <stdio.h>
#define SNES_COSIM 1
#include "cosim_state.c"
CpuState g_cpu;
/* The device side of the file, which this test never runs. */
Snes *g_snes; uint8_t g_ram[0x20000], g_memsel;
uint64_t g_apu_pace_cycles_estimate, g_apu_last_sync_master, g_main_cpu_cycles_estimate;
void apu_saveload(Apu *a, SaveLoadInfo *s) { (void)a; (void)s; }
void ppu_saveload(Ppu *a, SaveLoadInfo *s) { (void)a; (void)s; }
void dma_saveload(Dma *a, SaveLoadInfo *s) { (void)a; (void)s; }
void cart_saveload(Cart *a, SaveLoadInfo *s) { (void)a; (void)s; }
void dsp_saveload(Dsp *a, SaveLoadInfo *s) { (void)a; (void)s; }
void spc_saveload(Spc *a, SaveLoadInfo *s) { (void)a; (void)s; }
int main(void) {
    char a[256], b[256];
    g_cpu._flag_C = 1; g_cpu._flag_N = 1; g_cpu.P = 0x81;
    uint64_t fresh = hash_cpu(NULL); cosim_state_dump_cpu(a, sizeof a);
    g_cpu.P = 0x00;
    if (hash_cpu(NULL) != fresh) return 1;
    cosim_state_dump_cpu(b, sizeof b);
    if (strcmp(a, b)) return 2;
    if (g_cpu.P != 0x00) return 3;          /* looking changes nothing */
    g_cpu._flag_C = 0;
    if (hash_cpu(NULL) == fresh) return 4;
    if (cosim_state_inject_reg("P", 0x01) || !g_cpu._flag_C || g_cpu._flag_N) return 5;
    return 0;
}
''', encoding='utf-8')
    exe = tmp_path / 'cosim_flags.exe'
    build = subprocess.run([compiler, '-std=c11', '-O1', '-ffunction-sections', '-fdata-sections',
                            '-I', str(ROOT / 'runner/src'), '-I', str(ROOT / 'runner/src/snes'),
                            str(source), '-Wl,--gc-sections', '-o', str(exe)],
                           capture_output=True, text=True)
    assert build.returncode == 0, build.stderr[-3000:]
    assert subprocess.run([str(exe)]).returncode == 0
