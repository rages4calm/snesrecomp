#!/usr/bin/env python3
"""Generate runner/src/snes_overlay_font_latin1.h: the built-in opt-in overlay
font (docs/TITLE_UI_HOOKS.md, "Overlay font and skin").

Printable ASCII is the public-domain font8x8_basic set (the same bitmaps as
FONT8X8 in snes_osd.c and FONT8 in snes_overlay_draw.c). The Latin-1 upper
half is composed from those letters plus drawn diacritics, and the remaining
symbols are drawn below. Cells are 8 wide and 11 high: rows 0-1 hold an
uppercase letter's accent, row 2 keeps it off the letter, rows 3-10 are the
8x8 glyph (baseline under row 9, descenders in row 10). A lowercase accent
sits in rows 2-3, over the glyph's two empty top rows. Every glyph is trimmed to its inked columns and given a
one-column gap, so the font is proportional.

usage: python tools/gen_ovl_latin1_font.py   (rewrites the header in place)
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
OSD = ROOT / "runner" / "src" / "snes_osd.c"
OUT = ROOT / "runner" / "src" / "snes_overlay_font_latin1.h"
H = 11


def ascii_glyphs():
    text = OSD.read_text(encoding="utf-8")
    body = text[text.index("FONT8X8[95][8] = {"):]
    body = body[:body.index("};")]
    rows = re.findall(r"\{((?:0x[0-9A-Fa-f]{2},?){8})\}", body)
    assert len(rows) == 95, len(rows)
    out = {}
    for i, r in enumerate(rows):
        out[32 + i] = [0, 0, 0] + [int(v, 16) for v in r.split(",")]
    return out


def art(*lines):
    """8-column rows, '#' inked; column 0 is the leftmost (LSB)."""
    rows = []
    for ln in lines:
        ln = ln.ljust(8, ".")
        rows.append(sum(1 << x for x, c in enumerate(ln[:8]) if c == "#"))
    return rows


def cell(*lines):
    """Drawn as 10 rows (2 accent rows + 8 glyph rows); the gap row is added."""
    rows = art(*lines)
    assert len(rows) == 10, (lines, len(rows))
    return rows[:2] + [0] + rows[2:]


A = ascii_glyphs()

# Two-row accents, centred over columns 1-5 where the letters sit.
MARK = {
    "grave": art(".##.....", "..##...."),
    "acute": art("...##...", "..##...."),
    "circ": art("..##....", ".#..#..."),
    "tilde": art(".##.#...", "#.##...."),
    "diaer": art(".#..#...", "........"),
    "ring": art("..##....", ".#..#..."),
}
# Lowercase letters: the accent sits in cell rows 2-3 (their glyph rows 0-1
# are empty, except i, which is drawn dotless).
DOTLESS_I = [0, 0, 0, 0x00, 0x00, 0x0E, 0x0C, 0x0C, 0x0C, 0x1E, 0x00]


def accented(base, mark, upper):
    g = list(A[ord(base)]) if base != "i" else list(DOTLESS_I)
    m = MARK[mark]
    if upper:
        if mark == "diaer":
            g[1] |= m[0]
        else:
            g[0] |= m[0]
            g[1] |= m[1]
    else:
        g[2] |= m[0]
        g[3] |= m[1]
        if mark == "diaer":
            g[2], g[3] = 0, m[0]
    return g


G = dict(A)
for cp, (base, mark) in {
    0xC0: ("A", "grave"), 0xC1: ("A", "acute"), 0xC2: ("A", "circ"), 0xC3: ("A", "tilde"),
    0xC4: ("A", "diaer"), 0xC5: ("A", "ring"),
    0xC8: ("E", "grave"), 0xC9: ("E", "acute"), 0xCA: ("E", "circ"), 0xCB: ("E", "diaer"),
    0xCC: ("I", "grave"), 0xCD: ("I", "acute"), 0xCE: ("I", "circ"), 0xCF: ("I", "diaer"),
    0xD1: ("N", "tilde"),
    0xD2: ("O", "grave"), 0xD3: ("O", "acute"), 0xD4: ("O", "circ"), 0xD5: ("O", "tilde"),
    0xD6: ("O", "diaer"),
    0xD9: ("U", "grave"), 0xDA: ("U", "acute"), 0xDB: ("U", "circ"), 0xDC: ("U", "diaer"),
    0xDD: ("Y", "acute"),
}.items():
    G[cp] = accented(base, mark, True)
    G[cp + 0x20] = accented(base.lower(), mark, False)
G[0xFF] = accented("y", "diaer", False)

G.update({
    0xA0: cell(*["........"] * 10),
    0xA1: cell("........", "........", "..##....", "........", "..##....", "..##....",
               ".####...", ".####...", "..##....", "........"),
    0xA2: cell("........", "........", "...#....", "..####..", ".##.....", ".##.....",
               ".##.....", "..####..", "...#....", "........"),
    0xA3: cell("........", "........", "..###...", ".##.##..", ".##.....", "####....",
               ".##.....", "##......", "######..", "........"),
    0xA4: cell("........", "........", "........", "#....#..", ".####...", ".#..#...",
               ".#..#...", ".####...", "#....#..", "........"),
    0xA5: cell("........", "........", "##..##..", "##..##..", ".####...", "######..",
               "..##....", "######..", "..##....", "........"),
    0xA6: cell("........", "........", "..##....", "..##....", "..##....", "........",
               "..##....", "..##....", "..##....", "........"),
    0xA7: cell("........", "........", ".####...", "##......", ".###....", "##.##...",
               ".###....", "...##...", ".####...", "........"),
    0xA8: cell(".#..#...", *["........"] * 9),
    0xA9: cell("........", "........", ".#####..", "#.....#.", "#..##.#.", "#.#...#.",
               "#..##.#.", "#.....#.", ".#####..", "........"),
    0xAA: cell("........", "........", ".###....", "....#...", ".####...", "#...#...",
               ".####...", "........", "#####...", "........"),
    0xAB: cell("........", "........", "........", "..#..#..", ".#..#...", "#..#....",
               ".#..#...", "..#..#..", "........", "........"),
    0xAC: cell("........", "........", "........", "........", "######..", "....##..",
               "....##..", "........", "........", "........"),
    0xAD: cell("........", "........", "........", "........", "........", ".####...",
               "........", "........", "........", "........"),
    0xAE: cell("........", "........", ".#####..", "#.....#.", "#.###.#.", "#.#.#.#.",
               "#.##..#.", "#.#.#.#.", ".#####..", "........"),
    0xAF: cell("######..", *["........"] * 9),
    0xB0: cell("........", "........", "..##....", ".#..#...", "..##....", "........",
               "........", "........", "........", "........"),
    0xB1: cell("........", "........", "..##....", "..##....", "######..", "..##....",
               "..##....", "........", "######..", "........"),
    0xB2: cell("........", "........", ".##.....", "#..#....", "..#.....", ".#......",
               "####....", "........", "........", "........"),
    0xB3: cell("........", "........", "###.....", "...#....", ".##.....", "...#....",
               "###.....", "........", "........", "........"),
    0xB4: cell("...##...", "..##....", *["........"] * 8),
    0xB5: cell("........", "........", "........", "........", "##..##..", "##..##..",
               "##..##..", "##..##..", "#####.#.", "##......"),
    0xB6: cell("........", "........", ".######.", "####.#..", "####.#..", ".###.#..",
               "...#.#..", "...#.#..", "...#.#..", "........"),
    0xB7: cell("........", "........", "........", "........", "........", "..##....",
               "..##....", "........", "........", "........"),
    0xB8: cell(*["........"] * 8, "...#....", "..##...."),
    0xB9: cell("........", "........", ".#......", "##......", ".#......", ".#......",
               "###.....", "........", "........", "........"),
    0xBA: cell("........", "........", ".###....", "#...#...", "#...#...", ".###....",
               "........", "#####...", "........", "........"),
    0xBB: cell("........", "........", "........", "#..#....", ".#..#...", "..#..#..",
               ".#..#...", "#..#....", "........", "........"),
    0xBC: cell("........", "#.......", "#....#..", "#...#...", "...#....", "..#..#..",
               ".#..##..", "#..#.#..", "...####.", ".....#.."),
    0xBD: cell("........", "#.......", "#....#..", "#...#...", "...#....", "..#.##..",
               ".#.#..#.", "#....#..", "....#...", "...####."),
    0xBE: cell("........", "##......", ".#...#..", "##..#...", ".#.#....", "#.#..#..",
               ".#..##..", "#..#.#..", "...####.", ".....#.."),
    0xBF: cell("........", "........", "..##....", "........", "..##....", ".##.....",
               "##......", "##..##..", ".####...", "........"),
    0xC6: cell("........", "........", "..#####.", ".##.#...", "##..#...", "######..",
               "##..#...", "##..#...", "##..###.", "........"),
    0xC7: cell("........", "........", "..####..", ".##..##.", "##......", "##......",
               "##......", ".##..##.", "..####..", "...##..."),
    0xD0: cell("........", "........", "#####...", ".##.##..", ".##..##.", "####.##.",
               ".##..##.", ".##.##..", "#####...", "........"),
    0xD7: cell("........", "........", "........", "##...##.", ".##.##..", "..###...",
               ".##.##..", "##...##.", "........", "........"),
    0xD8: cell("........", "........", "..###.#.", ".##.##..", "##..###.", "##.#.##.",
               "###..##.", ".##.##..", "#.###...", "........"),
    0xDE: cell("........", "........", "####....", ".##.....", ".#####..", ".##..##.",
               ".#####..", ".##.....", "####....", "........"),
    0xDF: cell("........", "........", ".####...", "##..##..", "##..##..", "##.##...",
               "##..##..", "##..##..", "##.##...", "##......"),
    0xE6: cell("........", "........", "........", "........", ".##.##..", "...#..#.",
               ".######.", "#..#....", ".##.###.", "........"),
    0xE7: cell("........", "........", "........", "........", ".####...", "##..##..",
               "##......", "##..##..", ".####...", "...##..."),
    0xF0: cell("........", "........", ".#.##...", "..##....", ".#.##...", ".#####..",
               "##..##..", "##..##..", ".####...", "........"),
    0xF7: cell("........", "........", "........", "..##....", "........", "######..",
               "........", "..##....", "........", "........"),
    0xF8: cell("........", "........", "........", "........", ".####.#.", "##..##..",
               "##.###..", "###.##..", "#.####..", "........"),
    0xFE: cell("........", "........", "###.....", ".##.....", ".#####..", ".##..##.",
               ".##..##.", ".#####..", ".##.....", "####...."),
})


def trimmed(rows, cp):
    mask = 0
    for r in rows:
        mask |= r
    if mask == 0:
        return 0, 4 if cp in (0x20, 0xA0) else 0
    lo = (mask & -mask).bit_length() - 1
    hi = mask.bit_length() - 1
    return lo, hi - lo + 2


def main():
    lines = [
        "/* Generated by tools/gen_ovl_latin1_font.py -- do not edit. */",
        "/* Built-in opt-in overlay font: Latin-1 32..255, 8x11 cells, LSB = left.",
        " * ASCII is the public-domain font8x8_basic set; the upper half is composed",
        " * from it and drawn. {rows[11], first inked column, advance}. */",
        "static const struct { uint8_t rows[11]; uint8_t left, advance; }",
        "    kSnesOvlLatin1[224] = {",
    ]
    for cp in range(32, 256):
        g = G.get(cp)
        if 0x7F <= cp <= 0x9F:   # DEL and the C1 controls: absent
            lines.append("    {{0}, 0, 0}, /* U+%04X absent */" % cp)
            continue
        if g is None:
            raise SystemExit("missing glyph U+%04X" % cp)
        assert len(g) == H
        lo, adv = trimmed(g, cp)
        lines.append("    {{%s}, %d, %d}, /* U+%04X */" % (
            ",".join("0x%02X" % v for v in g), lo, adv, cp))
    lines.append("};")
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("wrote", OUT)


if __name__ == "__main__":
    main()
