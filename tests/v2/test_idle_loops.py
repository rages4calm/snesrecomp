"""Idle-loop table: which byte sequences are wait loops the runtime may skip."""
import os
import shutil
import subprocess

import pytest

from _helpers import REPO
import snes65816 as d
from v2.idle_loops import (scan_idle_loops, emit_idle_loop_table, fnv1a32,
                           STEP_DP, STEP_XCROSS, STEP_INDEX_X, STEP_CLOSING)


def _rom(code: str, at: int = 0x0100) -> bytes:
    rom = bytearray([0xEA] * 0x8000)        # NOP padding: never a loop
    blob = bytes.fromhex(code)
    rom[at:at + len(blob)] = blob
    return bytes(rom)


def _loops(code: str, at: int = 0x0100):
    return {(off, mx): (length, steps) for off, mx, length, _h, steps
            in scan_idle_loops(_rom(code, at))}


def test_dp_wait_is_found_for_every_width():
    loops = _loops("A5 10 F0 FC")                 # LDA $10 / BEQ
    assert set(loops) == {(0x100, 0), (0x100, 1), (0x100, 2), (0x100, 3)}
    length, steps = loops[(0x100, 3)]
    assert length == 4
    # (off, op, len, cyc, flags, width, mode, operand); the C test S30 in
    # tests/interp816/bridge_test.c uses these same entries.
    assert steps == [(0, 0xA5, 2, 3, STEP_DP, 1, d.DP, 0x10),
                     (2, 0xF0, 2, 3, STEP_CLOSING, 0, 0xFF, 0)]
    assert loops[(0x100, 1)][1][0] == (0, 0xA5, 2, 4, STEP_DP, 2, d.DP, 0x10)


def test_indexed_rom_read_and_exit_branch():
    # LDA $88F0,X / CMP $12 / BEQ: the C test's page-crossing case.
    _, steps = _loops("BD F0 88 C5 12 F0 F9")[(0x100, 3)]
    assert steps[0] == (0, 0xBD, 3, 4, STEP_XCROSS | STEP_INDEX_X, 1, d.ABS_X, 0x88F0)
    # A forward branch that leaves the loop is part of its path, not taken.
    _, steps = _loops("A5 10 30 04 A5 12 80 F8")[(0x100, 3)]   # LDA / BMI out / LDA / BRA
    assert [s[1] for s in steps] == [0xA5, 0x30, 0xA5, 0x80]
    assert steps[1][3] == 2 and steps[3][3] == 3


@pytest.mark.parametrize("code,why", [
    ("A5 10 85 14 F0 FA", "store"),
    ("A5 10 E6 14 F0 FA", "read-modify-write"),
    ("48 A5 10 68 F0 FA", "push and pull"),
    ("E2 20 A5 10 F0 FA", "width change"),
    ("A5 10 C2 20 F0 FA", "width change"),
    ("A5 10 E8 D0 FB", "counter"),
    ("A5 10 20 00 90 F0 F9", "call"),
    ("78 A5 10 58 F0 FA", "I changes"),
    ("CB A5 10 F0 FB", "WAI"),
    ("A6 10 BD 00 20 F0 F9", "index written before an indexed read"),
    ("A3 01 F0 FC", "stack-relative read"),
    ("B2 10 F0 FC", "pointer read"),
    ("A9 01 D0 FC", "no memory read"),
])
def test_rejected(code, why):
    assert _loops(code) == {}, why


def test_a_loop_never_straddles_a_32k_window():
    assert _loops("A5 10 F0 FC", at=0x7FFE) == {}


def test_table_compiles_with_the_runtime_types(tmp_path):
    compiler = shutil.which(os.environ.get("CC", "cc")) or shutil.which("gcc")
    if not compiler:
        pytest.skip("no C compiler")
    rom = _rom("A5 10 F0 FC")
    source = ('#include "cpu_state.h"\n#include <assert.h>\n'
              + emit_idle_loop_table(rom) + r'''
int main(void) {
    assert(g_idle_loops.count == 4);
    const IdleLoopEntry *e = &g_idle_loops.entries[3];
    assert(e->rom_offset == 0x100 && e->mx == 3 && e->len == 4 && e->n_steps == 2);
    assert(e->hash == HASH);
    const IdleLoopStep *s = &g_idle_loops.steps[e->first_step];
    assert(s[0].op == 0xA5 && s[0].cyc == 3 && s[0].width == 1 &&
           s[0].flags == IDLE_STEP_DP && s[0].operand == 0x10);
    assert(s[1].op == 0xF0 && s[1].off == 2 && s[1].flags == IDLE_STEP_CLOSING);
    return 0;
}
''').replace("HASH", f"0x{fnv1a32(rom[0x100:0x104]):08X}u")
    c = tmp_path / "table.c"
    c.write_text(source, encoding="utf-8")
    exe = tmp_path / ("table.exe" if os.name == "nt" else "table")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(REPO / "runner" / "src"), str(c), "-o", str(exe)],
                   check=True, capture_output=True)
    subprocess.run([str(exe)], check=True)


# ── Scan loops (docs/IDLE_POLL.md, "Scan loops") ──────────────────────────
from v2.idle_loops import scan_scan_loops, STEP_WRITE  # noqa: E402

# Breath of Fire's task-slot scan at $80B2 (USA, M1X1): LDA #4 / STA $0081 /
# LDY #0 / LDA $0098 / BNE out / LDA $0040,Y / BMI next / CMP #4 / BEQ out /
# BCS out / next: TYA / CLC / ADC #$10 / TAY / DEC $0081 / BNE slot /
# JMP head. The C test S30 runs the same loop.
TASK_SCAN = ("A9 04 8D 81 00 A0 00 AD 98 00 D0 24 B9 40 00 30 06 C9 04 F0 1B"
             " B0 19 98 18 69 10 A8 CE 81 00 D0 E6 4C 00 81")


def _scans(code: str, at: int = 0x0100):
    return {(off, mx): (length, steps) for off, mx, length, _h, steps
            in scan_scan_loops(_rom(code, at))}


def test_task_scan_is_a_scan_loop_with_its_writes():
    scans = _scans(TASK_SCAN)
    length, steps = scans[(0x100, 3)]
    assert length == 0x24
    assert steps == [(0x02, 0x8D, 3, 0, STEP_WRITE, 1, d.ABS, 0x0081),
                     (0x1C, 0xCE, 3, 0, STEP_WRITE, 1, d.ABS, 0x0081)]
    # 16-bit widths decode other bytes: LDA #imm takes 3, so no closing JMP
    # lands back on the head.
    assert (0x100, 0) not in scans and (0x100, 1) not in scans
    assert scan_idle_loops(_rom(TASK_SCAN)) == [] or all(
        e[0] != 0x100 for e in scan_idle_loops(_rom(TASK_SCAN)))


def test_a_table_loop_is_not_also_a_scan_loop():
    assert _scans("A5 10 F0 FC") == {}


def test_branch_closed_scan_and_16bit_writes():
    # STZ $20 / LDA $10 / BEQ head: a pass writes 1 or 2 bytes by width.
    scans = _scans("64 20 A5 10 F0 FA")
    assert scans[(0x100, 3)][1] == [(0, 0x64, 2, 0, STEP_WRITE, 1, d.DP, 0x20)]
    assert scans[(0x100, 1)][1] == [(0, 0x64, 2, 0, STEP_WRITE, 2, d.DP, 0x20)]


@pytest.mark.parametrize("code,why", [
    ("8D 81 00 9D 00 02 AD 98 00 4C 00 81", "indexed store"),
    ("8D 81 00 48 68 AD 98 00 4C 00 81", "push and pull"),
    ("8D 81 00 20 00 90 4C 00 81", "call"),
    ("8D 81 00 C2 20 AD 98 00 4C 00 81", "width change"),
    ("8D 81 00 B2 10 4C 00 81", "pointer read"),
    ("8D 81 00 A9 01 4C 00 81", "no memory read"),
    ("8D 81 00 AD 98 00 4C 00 82", "jumps elsewhere"),
    ("8D 81 00 AD 98 00 80 05 4C 00 81", "BRA out of the loop"),
    ("8D 81 00 AD 98 00 D0 01 4C 00 81", "branch into an instruction"),
])
def test_scan_rejected(code, why):
    assert (0x100, 3) not in _scans(code), why


def test_scan_table_compiles_with_the_runtime_types(tmp_path):
    compiler = shutil.which(os.environ.get("CC", "cc")) or shutil.which("gcc")
    if not compiler:
        pytest.skip("no C compiler")
    rom = _rom(TASK_SCAN)
    table = emit_idle_loop_table(rom)
    source = ('#include "cpu_state.h"\n#include <assert.h>\n'
              f'#define ABS_MODE {d.ABS}\n' + table + r'''
int main(void) {
    unsigned scans = 0;
    for (unsigned i = 0; i < g_idle_loops.count; i++) {
        const IdleLoopEntry *e = &g_idle_loops.entries[i];
        if (e->rom_offset != 0x100 || e->mx != 3 || !e->n_steps ||
            !(g_idle_loops.steps[e->first_step].flags & IDLE_STEP_WRITE))
            continue;
        const IdleLoopStep *s = &g_idle_loops.steps[e->first_step];
        assert(e->len == 0x24 && e->n_steps == 2);
        assert(s[0].flags == IDLE_STEP_WRITE && s[0].operand == 0x81 &&
               s[0].mode == ABS_MODE && s[1].off == 0x1C);
        scans++;
    }
    assert(scans == 1);
    return 0;
}
''')
    c = tmp_path / "scan.c"
    c.write_text(source, encoding="utf-8")
    exe = tmp_path / ("scan.exe" if os.name == "nt" else "scan")
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(REPO / "runner" / "src"), str(c), "-o", str(exe)],
                   check=True, capture_output=True)
    subprocess.run([str(exe)], check=True)
