/* Overlay font and 9-slice (snes_overlay_draw.h, docs/TITLE_UI_HOOKS.md).
 * OVERLAY_FONT_PPM=<path> also writes a sheet of the built-in Latin-1 font. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes_overlay_draw.h"

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail = 1; } } while (0)

enum { W = 320, HH = 64 };
static uint32_t a[W * HH], b[W * HH];

static void clear(uint32_t *p, uint32_t v) { for (int i = 0; i < W * HH; i++) p[i] = v; }

static void test_builtin_matches_draw_text(void) {
    static const char *const texts[] = {
        "Hello, World 123", "abc xyz [] {} ~", "SAVE STATE 9: 12:34", "",
    };
    CHECK(snes_ovl_get_font() == snes_ovl_font_builtin());
    for (int t = 0; t < 4; t++)
        for (int scale = 1; scale <= 2; scale++) {
            clear(a, 0xFF102030u); clear(b, 0xFF102030u);
            snes_ovl_draw_text(a, W, HH, 3, 5, texts[t], 0xFFFFEEDDu, scale);
            int end = snes_ovl_font_draw_text(b, W, HH, 3, 5, texts[t], 0xFFFFEEDDu, scale);
            CHECK(memcmp(a, b, sizeof(a)) == 0);
            CHECK(end == 3 + (int)strlen(texts[t]) * 8 * scale);
            CHECK(snes_ovl_font_text_width(texts[t], scale) == (int)strlen(texts[t]) * 8 * scale);
        }
    CHECK(snes_ovl_font_line_height(1) == 8);
    /* Clipped at every edge, as draw_text is. */
    clear(a, 0); clear(b, 0);
    snes_ovl_draw_text(a, W, HH, W - 5, HH - 3, "MW", 0xFFFFFFFFu, 2);
    snes_ovl_draw_text(a, W, HH, -6, -4, "MW", 0xFFFFFFFFu, 2);
    snes_ovl_font_draw_text(b, W, HH, W - 5, HH - 3, "MW", 0xFFFFFFFFu, 2);
    snes_ovl_font_draw_text(b, W, HH, -6, -4, "MW", 0xFFFFFFFFu, 2);
    CHECK(memcmp(a, b, sizeof(a)) == 0);
}

static void test_utf8(void) {
    const char *s = "A\xC3\xA9\xE9\xE2\x82\xAC\xF0\x9F\x98\x80\xC3";
    CHECK(snes_ovl_next_codepoint(&s) == 'A');
    CHECK(snes_ovl_next_codepoint(&s) == 0xE9);    /* UTF-8 e-acute */
    CHECK(snes_ovl_next_codepoint(&s) == 0xE9);    /* a bare Latin-1 byte */
    CHECK(snes_ovl_next_codepoint(&s) == 0x20AC);
    CHECK(snes_ovl_next_codepoint(&s) == 0x1F600);
    CHECK(snes_ovl_next_codepoint(&s) == 0xC3);    /* truncated sequence */
    CHECK(snes_ovl_next_codepoint(&s) == 0);
}

static void test_latin1(void) {
    const SnesOvlFont *f = snes_ovl_font_latin1();
    snes_ovl_set_font(f);
    CHECK(snes_ovl_get_font() == f);
    CHECK(snes_ovl_font_line_height(2) == 24);
    for (int cp = 32; cp < 256; cp++) {
        const SnesOvlGlyph *g = &f->glyphs[cp - f->first];
        const int absent = cp >= 0x7F && cp <= 0x9F;
        CHECK(absent ? g->advance == 0 : g->advance > 0);
        int ink = 0;
        if (g->pixels) for (int i = 0; i < g->width * g->height; i++) ink += g->pixels[i];
        if (!absent && cp != 0x20 && cp != 0xA0) CHECK(ink > 0);
    }
    /* Proportional: i is narrower than m; accents add no width. */
    CHECK(snes_ovl_font_text_width("i", 1) < snes_ovl_font_text_width("m", 1));
    CHECK(snes_ovl_font_text_width("e", 1) == snes_ovl_font_text_width("\xC3\xA9", 1));
    /* Absent code points draw '?'. */
    CHECK(snes_ovl_font_text_width("\xE2\x82\xAC", 1) == snes_ovl_font_text_width("?", 1));
    CHECK(snes_ovl_font_text_width("ab\nabcd\nc", 1) == snes_ovl_font_text_width("abcd", 1));
    /* Lowercase differs from uppercase now. */
    clear(a, 0); clear(b, 0);
    snes_ovl_font_draw_text(a, W, HH, 0, 0, "a", 0xFFFFFFFFu, 1);
    snes_ovl_font_draw_text(b, W, HH, 0, 0, "A", 0xFFFFFFFFu, 1);
    CHECK(memcmp(a, b, sizeof(a)) != 0);
    snes_ovl_set_font(NULL);
    CHECK(snes_ovl_get_font() == snes_ovl_font_builtin());
}

static void test_custom_font(void) {
    /* Two glyphs: 'x' 3x2 with palette pixels, offset; 'y' blank, advance 5. */
    static const uint8_t px[] = { 1, 2, 0, 0, 3, 1 };
    static SnesOvlGlyph g[2] = {
        { 3, 2, 1, 2, 4, px },
        { 0, 0, 0, 0, 5, NULL },
    };
    SnesOvlFont f = { 7, 'x', 2, g, 'x', {0} };
    f.palette[2] = 0xFF00FF00u;
    f.palette[3] = 0x80FF0000u;   /* half-transparent red */
    snes_ovl_set_font(&f);
    clear(a, 0xFF000000u);
    int end = snes_ovl_font_draw_text(a, W, HH, 10, 20, "xyz", 0xFFFFFFFFu, 1);
    CHECK(end == 10 + 4 + 5 + 4);   /* z is absent: the 'x' fallback */
    CHECK(a[22 * W + 11] == 0xFFFFFFFFu);
    CHECK(a[22 * W + 12] == 0xFF00FF00u);
    CHECK(a[22 * W + 13] == 0xFF000000u);
    CHECK(a[23 * W + 12] == 0xFF800000u);   /* 0x80 of red over black */
    CHECK(a[23 * W + 13] == 0xFFFFFFFFu);
    CHECK(snes_ovl_font_text_width("xy", 2) == 18);
    CHECK(snes_ovl_font_line_height(3) == 21);
    snes_ovl_set_font(NULL);
}

static void test_tiles(void) {
    uint8_t t[64], out[64];
    memset(t, 0, sizeof(t));
    /* 2bpp: row 0 plane 0 = 0x80 (x=0), plane 1 = 0x01 (x=7) */
    t[0] = 0x80; t[1] = 0x01;
    snes_ovl_decode_snes_tile(t, 2, out);
    CHECK(out[0] == 1 && out[7] == 2 && out[1] == 0);
    /* 4bpp: planes 2/3 live 16 bytes on. Row 3, x=4: all four planes. */
    memset(t, 0, sizeof(t));
    t[3 * 2] = 0x08; t[3 * 2 + 1] = 0x08; t[16 + 3 * 2] = 0x08; t[16 + 3 * 2 + 1] = 0x08;
    snes_ovl_decode_snes_tile(t, 4, out);
    CHECK(out[3 * 8 + 4] == 15);
    for (int i = 0; i < 64; i++) if (i != 3 * 8 + 4) CHECK(out[i] == 0);
    memset(t, 0, sizeof(t));
    t[5] = 0x81;
    snes_ovl_decode_snes_tile(t, 1, out);
    CHECK(out[5 * 8] == 1 && out[5 * 8 + 7] == 1 && out[5 * 8 + 1] == 0);
}

static void test_9slice(void) {
    /* 4x4 source: corners 1-pixel C, edges E (two shades), centre 2x2 M. */
    enum { C = 0xFF0000FFu, E1 = 0xFF00FF00u, E2 = 0xFF00AA00u, M1 = 0xFFFF0000u, M2 = 0xFFAA0000u };
    static const uint32_t src[16] = {
        C, E1, E2, C,
        E1, M1, M2, E1,
        E2, M2, M1, E2,
        C, E1, E2, C,
    };
    SnesOvlNineSlice n = { src, 4, 4, 0, 1, 1, 1, 1, 0 };
    clear(a, 0xFF000000u);
    snes_ovl_draw_9slice(a, W, HH, 2, 3, 7, 5, &n, 1);
    CHECK(a[3 * W + 2] == C && a[3 * W + 8] == C && a[7 * W + 2] == C && a[7 * W + 8] == C);
    /* Top edge tiles E1 E2 E1 E2 E1. */
    CHECK(a[3 * W + 3] == E1 && a[3 * W + 4] == E2 && a[3 * W + 5] == E1);
    /* Centre tiles the 2x2. */
    CHECK(a[4 * W + 3] == M1 && a[4 * W + 4] == M2 && a[5 * W + 3] == M2 && a[4 * W + 5] == M1);
    CHECK(a[3 * W + 1] == 0xFF000000u && a[3 * W + 9] == 0xFF000000u && a[8 * W + 2] == 0xFF000000u);
    /* Scale 2: corners 2x2, tiles step every 2 pixels. */
    clear(a, 0);
    snes_ovl_draw_9slice(a, W, HH, 0, 0, 10, 10, &n, 2);
    CHECK(a[0] == C && a[1] == C && a[W + 1] == C && a[2] == E1 && a[3] == E1 && a[4] == E2);
    /* Stretch: a 10-wide inside maps the 2 source columns 5 + 5. */
    n.flags = SNES_OVL_9SLICE_STRETCH;
    clear(a, 0);
    snes_ovl_draw_9slice(a, W, HH, 0, 0, 12, 12, &n, 1);
    CHECK(a[1] == E1 && a[5] == E1 && a[6] == E2 && a[10] == E2 && a[11] == C);
    /* No centre: the inside is untouched. */
    n.flags = SNES_OVL_9SLICE_NO_CENTER;
    clear(a, 0x12345678u);
    snes_ovl_draw_9slice(a, W, HH, 0, 0, 6, 6, &n, 1);
    CHECK(a[2 * W + 2] == 0x12345678u && a[0] == C && a[2 * W] == E2);
    /* Too small for both borders, and off the buffer: clipped, no crash. */
    n.flags = 0;
    clear(a, 0);
    snes_ovl_draw_9slice(a, W, HH, 0, 0, 1, 1, &n, 3);
    CHECK(a[0] == C && a[1] == 0);
    snes_ovl_draw_9slice(a, W, HH, W - 2, HH - 2, 50, 50, &n, 2);
    snes_ovl_draw_9slice(a, W, HH, -20, -20, 25, 25, &n, 2);
    /* Alpha: 0 leaves the destination. */
    static const uint32_t holes[9] = { 0, 0, 0, 0, 0xFFFFFFFFu, 0, 0, 0, 0 };
    SnesOvlNineSlice hn = { holes, 3, 3, 0, 1, 1, 1, 1, 0 };
    clear(a, 0xFF010203u);
    snes_ovl_draw_9slice(a, W, HH, 0, 0, 4, 4, &hn, 1);
    CHECK(a[0] == 0xFF010203u && a[W + 1] == 0xFFFFFFFFu && a[2 * W + 2] == 0xFFFFFFFFu);
}

static void write_sheet(const char *path) {
    /* All of Latin-1 at scale 2, 16 a row, plus a sentence. */
    enum { SW = 16 * 20 + 16, SH = 15 * 24 + 60 };
    uint32_t *p = calloc((size_t)SW * SH, 4);
    if (!p) return;
    for (int i = 0; i < SW * SH; i++) p[i] = 0xFF202838u;
    snes_ovl_set_font(snes_ovl_font_latin1());
    for (int cp = 32; cp < 256; cp++) {
        char s[3];
        s[0] = (char)(0xC0 | (cp >> 6)); s[1] = (char)(0x80 | (cp & 0x3F)); s[2] = 0;
        if (cp < 0x80) { s[0] = (char)cp; s[1] = 0; }
        const int i = cp - 32;
        snes_ovl_font_draw_text(p, SW, SH, 8 + (i % 16) * 20, 8 + (i / 16) * 24, s, 0xFFF0F0E0u, 2);
    }
    snes_ovl_font_draw_text(p, SW, SH, 8, SH - 50,
        "The quick brown fox jumps over\nthe lazy dog. Fran\xC3\xA7ois \xC3\x84gypten \xC3\x9F", 0xFFFFD24Du, 1);
    snes_ovl_set_font(NULL);
    snes_ovl_font_draw_text(p, SW, SH, 8, SH - 20, "Built-in FONT8: lowercase folds", 0xFF6BE06Bu, 1);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", SW, SH);
        for (int i = 0; i < SW * SH; i++) {
            fputc((p[i] >> 16) & 255, f); fputc((p[i] >> 8) & 255, f); fputc(p[i] & 255, f);
        }
        fclose(f);
        printf("  wrote %s\n", path);
    }
    free(p);
}

int main(void) {
    test_builtin_matches_draw_text();
    test_utf8();
    test_latin1();
    test_custom_font();
    test_tiles();
    test_9slice();
    /* OVERLAY_FONT_PPM=<path>: also write a PPM sheet of the built-in Latin-1 font. */
    const char *sheet = getenv("OVERLAY_FONT_PPM");
    if (sheet) write_sheet(sheet);
    if (g_fail) return 1;
    printf("overlay font: ok\n");
    return 0;
}
