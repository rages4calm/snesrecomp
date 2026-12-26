"""Idle-loop table: wait loops the runtime may fast-forward.

See docs/IDLE_POLL.md, "Table loops".

A wait loop is a short cycle of instructions that only reads memory and
branches back to its head. If nothing changes what it reads, every iteration
takes the same path at the same cost, so the runtime can charge whole
iterations without executing them, up to just before the next event.

This pass finds such cycles in the ROM bytes themselves, not in the analyzed
program, so loops in functions the analysis refuses or never reaches are found
too. It proves only the static part:

- every instruction is a load, compare or bit test (LDA/LDX/LDY/CMP/CPX/CPY/
  BIT/AND/ORA/EOR) with an immediate, direct-page, absolute or long operand
  (plain or indexed by X/Y), a register transfer or carry/overflow flag
  instruction, NOP, or a conditional branch;
- the cycle closes with a conditional branch or BRA back to the head; every
  other branch in it is one the loop path falls through (it leaves the loop);
- nothing in it stores, pushes or pulls, calls, returns, jumps through memory,
  moves blocks, waits, changes M/X/E/I/D or the direct-page/bank registers, or
  counts (INC/DEC/INX/...);
- an indexed read does not follow, within the iteration, an instruction that
  writes its index register, so its address is a function of the registers at
  the head.

What can only be known at run time (the read addresses land in WRAM or ROM,
the registers repeat, no event is due) the runtime checks before every skip.

Entries are keyed by ROM offset (independent of bank mirrors and mapping) and
the M/X widths the bytes were decoded with; each carries a hash of its bytes so
the runtime can check that the bytes it executes are the ones decoded here.
"""
from __future__ import annotations

import snes65816 as d
import snes_cycles as sc

MAX_INSNS = 8
MAX_BYTES = 32
# Offsets are scanned in 32 KiB windows: the unit every SNES ROM mapping keeps
# contiguous in CPU address space, so a loop inside one window has the same
# byte layout wherever the cartridge maps it.
WINDOW = 0x8000

# Step flags (cpu_state.h IDLE_STEP_*).
STEP_DP = 0x01        # +1 cycle when D.l != 0
STEP_XCROSS = 0x02    # +1 cycle when the index crosses a page (8-bit index)
STEP_INDEX_X = 0x04   # read indexed by X
STEP_INDEX_Y = 0x08   # read indexed by Y
STEP_CLOSING = 0x10   # the branch back to the head (taken)

_READ_MNEMS = {'LDA', 'LDX', 'LDY', 'CMP', 'CPX', 'CPY', 'BIT', 'AND', 'ORA',
               'EOR'}
_READ_MODES = {d.IMM, d.DP, d.DP_X, d.DP_Y, d.ABS, d.ABS_X, d.ABS_Y, d.LONG,
               d.LONG_X}
# Transfers and flag instructions that recompute the same value each lap
# (the runtime still requires the head state to repeat exactly).
_PLAIN_OPS = {
    0xAA: 'X', 0xA8: 'Y', 0x8A: 'A', 0x98: 'A', 0x9B: 'Y', 0xBB: 'X',
    0xBA: 'X', 0x7B: 'A', 0x3B: 'A',            # TAX TAY TXA TYA TXY TYX TSX TDC TSC
    0x18: None, 0x38: None, 0xB8: None, 0xEA: None,   # CLC SEC CLV NOP
}
_CONDITIONAL = {0x10, 0x30, 0xF0, 0xD0, 0x90, 0xB0, 0x50, 0x70}
_BRA = 0x80
_INDEX_OF_MODE = {d.DP_X: 'X', d.ABS_X: 'X', d.LONG_X: 'X',
                  d.DP_Y: 'Y', d.ABS_Y: 'Y'}


def fnv1a32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def _read_width(mnem: str, mode: int, m: int, x: int) -> int:
    if mode == d.IMM:
        return 0
    if mnem in ('LDX', 'LDY', 'CPX', 'CPY'):
        return 1 if x else 2
    return 1 if m else 2


def _decode(rom: bytes, off: int, m: int, x: int):
    return d.decode_insn(rom, off, 0x8000 | (off & 0x7FFF), 0, m, x)


def _loop_at(rom: bytes, head: int, close: int, m: int, x: int):
    """The steps of the cycle head..close (close = the branch back), or None."""
    steps = []
    written = set()
    cur = head
    while cur <= close:
        if len(steps) >= MAX_INSNS:
            return None
        insn = _decode(rom, cur, m, x)
        if insn is None or cur + insn.length > close + 2:
            return None
        op = insn.opcode
        flags = 0
        width = 0
        mode = 0xFF
        operand = 0
        if cur == close:
            if op not in _CONDITIONAL and op != _BRA:
                return None
            flags |= STEP_CLOSING
        elif op in _CONDITIONAL:
            pass                      # an exit: falls through on the loop path
        elif op in _PLAIN_OPS:
            if _PLAIN_OPS[op]:
                written.add(_PLAIN_OPS[op])
        elif insn.mnem in _READ_MNEMS and insn.mode in _READ_MODES:
            index = _INDEX_OF_MODE.get(insn.mode)
            if index and index in written:
                return None
            width = _read_width(insn.mnem, insn.mode, m, x)
            if width:
                mode = insn.mode
                operand = insn.operand
            if sc.dp_add(op):
                flags |= STEP_DP
            if x and sc.xcross_add(op):
                flags |= STEP_XCROSS
            if index == 'X':
                flags |= STEP_INDEX_X
            elif index == 'Y':
                flags |= STEP_INDEX_Y
            if insn.mnem in ('LDA',):
                written.add('A')
            elif insn.mnem in ('LDX',):
                written.add('X')
            elif insn.mnem in ('LDY',):
                written.add('Y')
            elif insn.mnem in ('AND', 'ORA', 'EOR'):
                written.add('A')
        else:
            return None
        cyc = sc.instr_static_cycles(op, m, x)
        if (flags & STEP_CLOSING) and op in _CONDITIONAL:
            cyc += 1                  # taken
        steps.append((cur - head, op, insn.length, cyc, flags, width, mode,
                      operand))
        cur += insn.length
    if cur != close + 2 or not any(step[5] for step in steps):
        return None
    return steps


def scan_idle_loops(rom: bytes) -> list:
    """Every wait loop in `rom` (headerless image), for every M/X width the
    bytes decode as one. Returns sorted (offset, mx, length, hash, steps)."""
    out = {}
    size = len(rom)
    for close in range(size - 1):
        op = rom[close]
        if op not in _CONDITIONAL and op != _BRA:
            continue
        disp = rom[close + 1]
        disp = disp - 256 if disp >= 128 else disp
        head = close + 2 + disp
        if head < 0 or head > close or close + 2 - head > MAX_BYTES:
            continue
        if head // WINDOW != (close + 1) // WINDOW:
            continue
        for m in (0, 1):
            for x in (0, 1):
                steps = _loop_at(rom, head, close, m, x)
                if steps is None:
                    continue
                length = close + 2 - head
                key = (head, (m << 1) | x, length)
                out[key] = (head, (m << 1) | x, length,
                            fnv1a32(rom[head:head + length]), steps)
    return [out[k] for k in sorted(out)]


# ── Scan loops (docs/IDLE_POLL.md, "Scan loops") ───────────────────────────
# A longer wait loop that walks a few slots and may write, such as a task
# scheduler that finds no runnable task: it counts down a slot counter, walks
# an index, and closes with a JMP (or a branch) back to a head that resets the
# counter. One pass from the head is a function of the registers and the
# memory it touches, so when a whole pass ends in exactly the state it began
# in (registers and every byte it wrote) and read nothing but WRAM and ROM,
# every later pass repeats it until something outside the loop changes that
# state: an interrupt, DMA or a coprocessor, all of which the runtime's limit
# already stops before. The scanner proves only the static part:
#
# - the region from the head to the closing JMP abs / branch is decoded
#   straight through, each branch inside it lands on an instruction boundary
#   of that decode, and a branch out of it is an exit;
# - every instruction is a read (the table-loop reads, ADC and SBC), a
#   register op (transfer, INX INY DEX DEY XBA, an accumulator INC DEC ASL
#   LSR ROL ROR, CLC SEC CLV NOP), a branch, or a write to a fixed direct-page
#   or absolute address (STA STX STY STZ INC DEC ASL LSR ROL ROR TSB TRB);
# - nothing pushes, pulls, calls, returns, jumps elsewhere, moves blocks,
#   waits, or changes M/X/E/I/D or the direct-page/bank registers;
# - it reads memory at least once and writes at most 16 bytes.
#
# The written addresses are fixed given D and DB, so the runtime can check that
# a pass left them as it found them. Everything else (a whole pass seen from
# the same registers, only WRAM written, no device read, no hook on the path)
# it checks before a skip.
STEP_WRITE = 0x20     # a scan loop's write (cpu_state.h IDLE_STEP_WRITE)
SCAN_MAX_BYTES = 64
SCAN_MAX_WRITE_BYTES = 16
_JMP_ABS = 0x4C
_SCAN_READ_MNEMS = _READ_MNEMS | {'ADC', 'SBC'}
_SCAN_WRITE_MNEMS = {'STA', 'STX', 'STY', 'STZ', 'INC', 'DEC', 'ASL', 'LSR',
                     'ROL', 'ROR', 'TSB', 'TRB'}
_SCAN_WRITE_MODES = {d.DP, d.ABS}
_SCAN_REG_MNEMS = {'INX', 'INY', 'DEX', 'DEY', 'XBA'}
_SCAN_ACC_MNEMS = {'INC', 'DEC', 'ASL', 'LSR', 'ROL', 'ROR'}


def _scan_at(rom: bytes, head: int, close: int, m: int, x: int):
    """The writes of the scan loop head..close (close = the instruction back to
    the head), as table steps, and its length; or None."""
    boundaries = set()
    targets = []
    writes = []
    reads = 0
    cur = head
    while cur <= close:
        insn = _decode(rom, cur, m, x)
        if insn is None:
            return None
        boundaries.add(cur)
        op = insn.opcode
        mnem = insn.mnem
        if cur == close:
            if op == _JMP_ABS:
                if (insn.operand & 0x7FFF) != (head & 0x7FFF):
                    return None
            elif op in _CONDITIONAL or op == _BRA:
                disp = rom[cur + 1]
                if cur + 2 + (disp - 256 if disp >= 128 else disp) != head:
                    return None
            else:
                return None
        elif op in _CONDITIONAL or op == _BRA:
            disp = rom[cur + 1]
            targets.append((op, cur + 2 + (disp - 256 if disp >= 128 else disp)))
        elif (op in _PLAIN_OPS or mnem in _SCAN_REG_MNEMS or
              (mnem in _SCAN_ACC_MNEMS and insn.mode == d.ACC)):
            pass
        elif mnem in _SCAN_READ_MNEMS and insn.mode in _READ_MODES:
            if insn.mode != d.IMM:
                reads += 1
        elif mnem in _SCAN_WRITE_MNEMS and insn.mode in _SCAN_WRITE_MODES:
            width = (1 if x else 2) if mnem in ('STX', 'STY') else (1 if m else 2)
            writes.append((cur - head, op, insn.length, 0, STEP_WRITE, width,
                           insn.mode, insn.operand))
            if mnem not in ('STA', 'STX', 'STY', 'STZ'):
                reads += 1
        else:
            return None
        cur += insn.length
    length = cur - head
    if (close not in boundaries or length > SCAN_MAX_BYTES or not reads or
            sum(w[5] for w in writes) > SCAN_MAX_WRITE_BYTES):
        return None
    for op, target in targets:
        if head <= target < cur:
            if target not in boundaries:
                return None           # into an instruction
        elif op == _BRA:
            return None               # always leaves: never a pass
    return writes, length


def scan_scan_loops(rom: bytes) -> list:
    """Every scan loop in `rom` that is not a table loop, for every M/X width
    the bytes decode as one. Returns sorted (offset, mx, length, hash, steps)."""
    out = {}
    size = len(rom)
    for close in range(size - 1):
        op = rom[close]
        if op == _JMP_ABS:
            if close + 2 >= size:
                continue
            target = rom[close + 1] | (rom[close + 2] << 8)
            head = (close & ~(WINDOW - 1)) | (target & (WINDOW - 1))
        elif op in _CONDITIONAL or op == _BRA:
            disp = rom[close + 1]
            head = close + 2 + (disp - 256 if disp >= 128 else disp)
        else:
            continue
        # The runtime looks for a loop head at a backward transfer of less
        # than 64 bytes within one bank.
        if head < 0 or head > close or close - head >= 64:
            continue
        if head // WINDOW != close // WINDOW:
            continue
        for m in (0, 1):
            for x in (0, 1):
                if op != _JMP_ABS and _loop_at(rom, head, close, m, x) is not None:
                    continue          # a table loop already
                got = _scan_at(rom, head, close, m, x)
                if got is None:
                    continue
                steps, length = got
                if (head + length - 1) // WINDOW != head // WINDOW:
                    continue
                key = (head, (m << 1) | x, length)
                out[key] = (head, (m << 1) | x, length,
                            fnv1a32(rom[head:head + length]), steps)
    return [out[k] for k in sorted(out)]


def emit_idle_loop_table(rom: bytes) -> str:
    """C source of `g_idle_loops` (cpu_state.h IdleLoopTable)."""
    # A scan loop's steps are its writes (STEP_WRITE); cpu_state.h tells the
    # kinds apart by that flag, so the entry layout is unchanged.
    loops = sorted(scan_idle_loops(rom) + scan_scan_loops(rom),
                   key=lambda e: (e[0], e[1], e[2], len(e[4]) == 0 or
                                  bool(e[4][0][4] & STEP_WRITE)))
    lines = ["", ('/* Wait loops the runtime may fast-forward '
             '(docs/IDLE_POLL.md, "Table loops"). */')]
    lines.append("static const IdleLoopStep k_idle_loop_steps[] = {")
    first = []
    n = 0
    for _off, _mx, _len, _h, steps in loops:
        first.append(n)
        for (rel, op, length, cyc, flags, width, mode, operand) in steps:
            lines.append(f"    {{ {rel}, 0x{op:02X}, {length}, {cyc}, 0x{flags:02X}, "
                         f"{width}, {mode}, 0x{operand:06X}u }},")
            n += 1
    if not n:
        lines.append("    { 0, 0, 0, 0, 0, 0, 0, 0 },")
    lines.append("};")
    lines.append("static const IdleLoopEntry k_idle_loop_entries[] = {")
    for (off, mx, length, h, steps), f in zip(loops, first):
        lines.append(f"    {{ 0x{off:06X}u, 0x{h:08X}u, {f}u, {mx}, {length}, "
                     f"{len(steps)} }},")
    if not loops:
        lines.append("    { 0xFFFFFFFFu, 0, 0, 0, 0, 0 },")
    lines.append("};")
    lines.append("const IdleLoopTable g_idle_loops = {")
    lines.append(f"    k_idle_loop_entries, {len(loops)}u, k_idle_loop_steps,")
    lines.append("};")
    lines.append("")
    return "\n".join(lines)
