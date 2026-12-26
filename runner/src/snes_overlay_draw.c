/* snes_overlay_draw.c — see snes_overlay_draw.h. */

#include <stddef.h>

#include "snes_overlay_draw.h"

/* ASCII 32..90 (space through 'Z'), row bitmasks LSB = left pixel. Lifted
 * verbatim from snes_savestate_menu.c, which no longer keeps its own. */
static const uint8_t FONT8[59][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, {0x7F,0x06,0x06,0x3E,0x06,0x06,0x7F,0x00},
    {0x7F,0x06,0x06,0x3E,0x06,0x06,0x06,0x00}, {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},
    {0x06,0x06,0x06,0x06,0x06,0x06,0x7F,0x00}, {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x06,0x00}, {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},
};

void snes_ovl_fill_rect(uint32_t *dst, int stride, int h_max,
                        int x0, int y0, int w, int h, uint32_t col)
{
    int x, y;
    for (y = y0; y < y0 + h; y++) {
        if (y < 0 || y >= h_max) continue;
        for (x = x0; x < x0 + w; x++) {
            if (x < 0 || x >= stride) continue;
            dst[y * stride + x] = col;
        }
    }
}

void snes_ovl_stroke_rect(uint32_t *dst, int stride, int h_max,
                          int x, int y, int w, int h, uint32_t col)
{
    snes_ovl_fill_rect(dst, stride, h_max, x, y, w, 1, col);
    snes_ovl_fill_rect(dst, stride, h_max, x, y + h - 1, w, 1, col);
    snes_ovl_fill_rect(dst, stride, h_max, x, y, 1, h, col);
    snes_ovl_fill_rect(dst, stride, h_max, x + w - 1, y, 1, h, col);
}

void snes_ovl_fill_disc(uint32_t *dst, int stride, int h_max,
                        int cx, int cy, int r, uint32_t col)
{
    int x, y;
    for (y = -r; y <= r; y++)
        for (x = -r; x <= r; x++)
            if (x * x + y * y <= r * r)
                snes_ovl_fill_rect(dst, stride, h_max, cx + x, cy + y, 1, 1, col);
}

void snes_ovl_draw_char(uint32_t *dst, int stride, int h_max,
                        int x0, int y0, char c, uint32_t col, int scale)
{
    int x, y, sx, sy;
    const uint8_t *g;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c < 32 || c > 90) c = '?';
    g = FONT8[(int)c - 32];
    for (y = 0; y < 8; y++) {
        uint8_t row = g[y];
        for (x = 0; x < 8; x++) {
            if ((row & (1u << x)) == 0) continue;
            for (sy = 0; sy < scale; sy++)
                for (sx = 0; sx < scale; sx++) {
                    int dx = x0 + x * scale + sx;
                    int dy = y0 + y * scale + sy;
                    if (dx >= 0 && dx < stride && dy >= 0 && dy < h_max)
                        dst[dy * stride + dx] = col;
                }
        }
    }
}

void snes_ovl_draw_text(uint32_t *dst, int stride, int h_max,
                        int x, int y, const char *s, uint32_t col, int scale)
{
    if (!s) return;
    while (*s) {
        snes_ovl_draw_char(dst, stride, h_max, x, y, *s++, col, scale);
        x += 8 * scale;
    }
}

void snes_ovl_draw_button(uint32_t *dst, int stride, int h_max,
                          int x, int y, char label, uint32_t col)
{
    snes_ovl_fill_disc(dst, stride, h_max, x + 9, y + 9, 9, col);
    snes_ovl_fill_disc(dst, stride, h_max, x + 9, y + 9, 8, 0xFF171B25u);
    snes_ovl_draw_char(dst, stride, h_max, x + 5, y + 5, label, col, 1);
}

/* ── Compositing an overlay panel into a host frame buffer ───────────────
 *
 * The overlays hand a host an ARGB panel and let it present that however it
 * presents anything. A host whose window is an SDL_Texture uploads it as a
 * second texture (the pattern in GundamWingEndlessDuelSNESRecomp's main.c).
 * A host with an ABSTRACTED presenter -- one that can be SDL_Renderer or
 * OpenGL depending on config, as SuperMetroidRecomp's is -- cannot do that
 * without writing the blit twice, once per backend.
 *
 * So: composite into the frame buffer instead, before the host hands it to
 * whichever backend is active. Backend-agnostic by construction, and it is
 * the same place a host already draws an FPS counter.
 *
 * Nearest-neighbour and integer-stepped on purpose. The panels are authored
 * at exactly 2x the SNES field (512x448 over 256x224), so the common case is
 * an exact halving with no resampling artefacts; anything else lands on the
 * nearest source pixel rather than inventing colours between them. */
void snes_ovl_blit_panel(uint8_t *dst, int pitch, int dst_w, int dst_h,
                         const uint32_t *panel, int panel_w, int panel_h)
{
    int rx, ry, rw, rh;
    if (!snes_ovl_fit_rect(dst_w, dst_h, panel_w, panel_h, &rx, &ry, &rw, &rh))
        return;
    snes_ovl_blit_panel_rect(dst, pitch, dst_w, dst_h, panel, panel_w, panel_h,
                             rx, ry, rw, rh);
}

void snes_ovl_blit_panel_rect_layer(uint32_t *layer, int layer_w, int layer_h,
                                    const uint32_t *panel, int panel_w, int panel_h,
                                    int rx, int ry, int rw, int rh)
{
    if (!layer || !panel || layer_w <= 0 || layer_h <= 0 ||
        panel_w <= 0 || panel_h <= 0 || rw <= 0 || rh <= 0)
        return;
    for (int y = 0; y < rh; y++) {
        const int dy = ry + y;
        if (dy < 0 || dy >= layer_h)
            continue;
        const uint32_t *src_row = panel + (size_t)(y * panel_h / rh) * panel_w;
        uint32_t *dst_row = layer + (size_t)dy * (size_t)layer_w;
        for (int x = 0; x < rw; x++) {
            const int dx = rx + x;
            if (dx < 0 || dx >= layer_w)
                continue;
            const uint32_t s = src_row[x * panel_w / rw];
            const uint32_t a = s >> 24;
            if (a == 0)
                continue;
            if (a == 0xFFu) {
                dst_row[dx] = s;
                continue;
            }
            /* Premultiply the panel pixel, then source-over the layer. */
            const uint32_t d = dst_row[dx];
            const uint32_t na = 255u - a;
            uint32_t out = (a + ((d >> 24) * na) / 255u) << 24;
            for (unsigned b = 0; b < 24; b += 8)
                out |= ((((s >> b) & 0xFFu) * a) / 255u + (((d >> b) & 0xFFu) * na) / 255u) << b;
            dst_row[dx] = out;
        }
    }
}

int snes_ovl_fit_rect(int dst_w, int dst_h, int panel_w, int panel_h,
                      int *rx, int *ry, int *rw, int *rh)
{
    if (panel_w <= 0 || panel_h <= 0 || dst_w <= 0 || dst_h <= 0)
        return 0;
    /* Largest whole-pixel fit, then centre what is left over. */
    int out_w = dst_w * panel_h < dst_h * panel_w ? dst_w : dst_h * panel_w / panel_h;
    int out_h = out_w * panel_h / panel_w;
    if (out_h > dst_h) {
        out_h = dst_h;
        out_w = out_h * panel_w / panel_h;
    }
    *rx = (dst_w - out_w) / 2;
    *ry = (dst_h - out_h) / 2;
    *rw = out_w;
    *rh = out_h;
    return 1;
}

void snes_ovl_upscale_frame(uint8_t *dst, int pitch, int dst_w, int dst_h,
                            const uint32_t *src, int src_pitch,
                            int src_w, int src_h)
{
    if (!dst || !src || pitch <= 0 || src_pitch <= 0 ||
        dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0)
        return;
    for (int y = 0; y < dst_h; y++) {
        const uint32_t *src_row =
            (const uint32_t *)((const uint8_t *)src +
                               (size_t)(y * src_h / dst_h) * (size_t)src_pitch);
        uint32_t *dst_row = (uint32_t *)(dst + (size_t)y * (size_t)pitch);
        for (int x = 0; x < dst_w; x++)
            dst_row[x] = src_row[x * src_w / dst_w];
    }
}

void snes_ovl_blit_panel_rect(uint8_t *dst, int pitch, int dst_w, int dst_h,
                              const uint32_t *panel, int panel_w, int panel_h,
                              int rx, int ry, int rw, int rh)
{
    if (!dst || !panel || pitch <= 0 ||
        dst_w <= 0 || dst_h <= 0 || panel_w <= 0 || panel_h <= 0 ||
        rw <= 0 || rh <= 0)
        return;

    const int out_w = rw, out_h = rh;
    const int ox = rx, oy = ry;

    for (int y = 0; y < out_h; y++) {
        const int dy = oy + y;
        if (dy < 0 || dy >= dst_h)
            continue;                    /* clip rather than scribble */
        const uint32_t *src_row = panel + (size_t)(y * panel_h / out_h) * panel_w;
        uint32_t *dst_row = (uint32_t *)(dst + (size_t)dy * (size_t)pitch);
        for (int x = 0; x < out_w; x++) {
            const int dx = ox + x;
            if (dx < 0 || dx >= dst_w)
                continue;
            const uint32_t s = src_row[x * panel_w / out_w];
            const uint32_t a = s >> 24;
            if (a == 0)
                continue;            /* fully transparent: leave the game */
            if (a == 0xFFu) {
                dst_row[dx] = s;     /* the common case: opaque panel */
                continue;
            }
            const uint32_t d = dst_row[dx];
            const uint32_t na = 255u - a;
            const uint32_t r = (((s >> 16) & 0xFFu) * a + ((d >> 16) & 0xFFu) * na) / 255u;
            const uint32_t g = (((s >>  8) & 0xFFu) * a + ((d >>  8) & 0xFFu) * na) / 255u;
            const uint32_t b = (((s      ) & 0xFFu) * a + ((d      ) & 0xFFu) * na) / 255u;
            dst_row[dx] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

/* ── Title font and skin ─────────────────────────────────────────────────── */

#include "snes_overlay_font_latin1.h"

static void ovl_put(uint32_t *dst, int stride, int h_max, int x, int y,
                    uint32_t s)
{
    if (x < 0 || x >= stride || y < 0 || y >= h_max) return;
    const uint32_t a = s >> 24;
    if (a == 0) return;
    uint32_t *d = &dst[(size_t)y * (size_t)stride + (size_t)x];
    if (a == 0xFFu) { *d = s; return; }
    const uint32_t o = *d, na = 255u - a;
    const uint32_t r = (((s >> 16) & 0xFFu) * a + ((o >> 16) & 0xFFu) * na) / 255u;
    const uint32_t g = (((s >>  8) & 0xFFu) * a + ((o >>  8) & 0xFFu) * na) / 255u;
    const uint32_t b = (((s      ) & 0xFFu) * a + ((o      ) & 0xFFu) * na) / 255u;
    *d = 0xFF000000u | (r << 16) | (g << 8) | b;
}

/* FONT8 and the Latin-1 font, expanded to one byte a pixel on first use. */
static SnesOvlGlyph s_builtin_glyphs[95];
static uint8_t s_builtin_pixels[95][64];
static SnesOvlFont s_builtin_font;
static SnesOvlGlyph s_latin1_glyphs[224];
static uint8_t s_latin1_pixels[224][88];
static SnesOvlFont s_latin1_font;
static const SnesOvlFont *s_font;

const SnesOvlFont *snes_ovl_font_builtin(void)
{
    if (!s_builtin_font.glyphs) {
        for (int i = 0; i < 95; i++) {
            int c = 32 + i;
            if (c >= 'a' && c <= 'z') c -= 32;   /* what draw_char does */
            if (c > 90) c = '?';
            for (int p = 0; p < 64; p++)
                s_builtin_pixels[i][p] = (uint8_t)((FONT8[c - 32][p >> 3] >> (p & 7)) & 1u);
            s_builtin_glyphs[i] = (SnesOvlGlyph){ 8, 8, 0, 0, 8, s_builtin_pixels[i] };
        }
        s_builtin_font.line_height = 8;
        s_builtin_font.first = 32;
        s_builtin_font.count = 95;
        s_builtin_font.missing = '?';
        s_builtin_font.glyphs = s_builtin_glyphs;
    }
    return &s_builtin_font;
}

const SnesOvlFont *snes_ovl_font_latin1(void)
{
    if (!s_latin1_font.glyphs) {
        for (int i = 0; i < 224; i++) {
            for (int p = 0; p < 88; p++)
                s_latin1_pixels[i][p] =
                    (uint8_t)((kSnesOvlLatin1[i].rows[p >> 3] >> (p & 7)) & 1u);
            const int adv = kSnesOvlLatin1[i].advance;
            s_latin1_glyphs[i] = (SnesOvlGlyph){
                adv ? 8 : 0, adv ? 11 : 0, (int8_t)-kSnesOvlLatin1[i].left, 0,
                (uint8_t)adv, adv ? s_latin1_pixels[i] : NULL };
        }
        s_latin1_font.line_height = 12;
        s_latin1_font.first = 32;
        s_latin1_font.count = 224;
        s_latin1_font.missing = '?';
        s_latin1_font.glyphs = s_latin1_glyphs;
    }
    return &s_latin1_font;
}

void snes_ovl_set_font(const SnesOvlFont *font) { s_font = font; }

const SnesOvlFont *snes_ovl_get_font(void)
{
    return s_font ? s_font : snes_ovl_font_builtin();
}

uint32_t snes_ovl_next_codepoint(const char **sp)
{
    const uint8_t *s = (const uint8_t *)*sp;
    if (!s || !*s) return 0;
    uint32_t c = *s;
    int n = c >= 0xF0 && c < 0xF5 ? 3 : c >= 0xE0 ? (c < 0xF0 ? 2 : 0) : c >= 0xC2 ? 1 : 0;
    uint32_t cp = n == 1 ? (c & 0x1Fu) : n == 2 ? (c & 0x0Fu) : (c & 0x07u);
    for (int i = 1; n && i <= n; i++) {
        if ((s[i] & 0xC0u) != 0x80u) { n = 0; break; }
        cp = (cp << 6) | (s[i] & 0x3Fu);
    }
    if (n == 2 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) n = 0;
    if (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) n = 0;
    if (!n) { *sp = (const char *)(s + 1); return c; }   /* Latin-1 byte */
    *sp = (const char *)(s + 1 + n);
    return cp;
}

static const SnesOvlGlyph *font_glyph(const SnesOvlFont *f, uint32_t cp)
{
    for (int pass = 0; pass < 2; pass++) {
        if (cp >= (uint32_t)f->first && cp - (uint32_t)f->first < (uint32_t)f->count) {
            const SnesOvlGlyph *g = &f->glyphs[cp - (uint32_t)f->first];
            if (g->advance || (g->width && g->height && g->pixels)) return g;
        }
        cp = f->missing ? (uint32_t)f->missing : '?';
    }
    return NULL;
}

int snes_ovl_font_draw_text(uint32_t *dst, int stride, int h_max,
                            int x, int y, const char *s, uint32_t col, int scale)
{
    const SnesOvlFont *f = snes_ovl_get_font();
    const int x0 = x;
    uint32_t cp;
    if (scale < 1) scale = 1;
    while (s && (cp = snes_ovl_next_codepoint(&s)) != 0) {
        if (cp == '\n') { x = x0; y += f->line_height * scale; continue; }
        const SnesOvlGlyph *g = font_glyph(f, cp);
        if (!g) continue;
        if (g->pixels)
            for (int gy = 0; gy < g->height; gy++)
                for (int gx = 0; gx < g->width; gx++) {
                    const uint8_t v = g->pixels[gy * g->width + gx] & 15u;
                    if (!v) continue;
                    const uint32_t c = v == 1 ? col : f->palette[v];
                    const int px = x + (g->x_offset + gx) * scale;
                    const int py = y + (g->y_offset + gy) * scale;
                    /* The text colour is stored as given, as draw_char
                     * does; palette entries blend by their alpha. */
                    for (int sy = 0; sy < scale; sy++)
                        for (int sx = 0; sx < scale; sx++) {
                            const int dx = px + sx, dy = py + sy;
                            if (v != 1) ovl_put(dst, stride, h_max, dx, dy, c);
                            else if (dx >= 0 && dx < stride && dy >= 0 && dy < h_max)
                                dst[(size_t)dy * (size_t)stride + (size_t)dx] = c;
                        }
                }
        x += g->advance * scale;
    }
    return x;
}

int snes_ovl_font_text_width(const char *s, int scale)
{
    const SnesOvlFont *f = snes_ovl_get_font();
    int w = 0, best = 0;
    uint32_t cp;
    if (scale < 1) scale = 1;
    while (s && (cp = snes_ovl_next_codepoint(&s)) != 0) {
        if (cp == '\n') { if (w > best) best = w; w = 0; continue; }
        const SnesOvlGlyph *g = font_glyph(f, cp);
        if (g) w += g->advance * scale;
    }
    return w > best ? w : best;
}

int snes_ovl_font_line_height(int scale)
{
    return snes_ovl_get_font()->line_height * (scale < 1 ? 1 : scale);
}

void snes_ovl_decode_snes_tile(const uint8_t *tile, int bpp, uint8_t out[64])
{
    /* Bitplanes come in pairs: planes 2k and 2k+1 interleave row by row in
     * 16-byte groups. 1bpp is one plane of 8 bytes. */
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            const int bit = 7 - x;
            uint8_t v = 0;
            if (bpp == 1) {
                v = (uint8_t)((tile[y] >> bit) & 1u);
            } else {
                for (int p = 0; p < bpp && p < 8; p++) {
                    const uint8_t byte = tile[(p >> 1) * 16 + y * 2 + (p & 1)];
                    v |= (uint8_t)(((byte >> bit) & 1u) << p);
                }
            }
            out[y * 8 + x] = v;
        }
}

/* One source rectangle into one destination rectangle, tiled or stretched. */
static void nine_part(uint32_t *dst, int stride, int h_max,
                      const SnesOvlNineSlice *src, int src_stride,
                      int sx, int sy, int sw, int sh,
                      int dx, int dy, int dw, int dh, int scale, int stretch)
{
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    for (int y = 0; y < dh; y++) {
        const int py = stretch ? y * sh / dh : (y / scale) % sh;
        const uint32_t *row = src->pixels + (size_t)(sy + py) * (size_t)src_stride;
        for (int x = 0; x < dw; x++) {
            const int px = stretch ? x * sw / dw : (x / scale) % sw;
            ovl_put(dst, stride, h_max, dx + x, dy + y, row[sx + px]);
        }
    }
}

void snes_ovl_draw_9slice(uint32_t *dst, int stride, int h_max,
                          int x, int y, int w, int h,
                          const SnesOvlNineSlice *src, int scale)
{
    if (!dst || !src || !src->pixels || w <= 0 || h <= 0 ||
        src->width <= 0 || src->height <= 0)
        return;
    if (scale < 1) scale = 1;
    const int ss = src->stride > 0 ? src->stride : src->width;
    const int l = src->left, t = src->top, r = src->right, b = src->bottom;
    const int cw = src->width - l - r, ch = src->height - t - b;
    if (l < 0 || t < 0 || r < 0 || b < 0 || cw < 0 || ch < 0) return;
    /* Destination borders, shrunk evenly when the rectangle is too small. */
    int L = l * scale, R = r * scale, T = t * scale, B = b * scale;
    if (L + R > w) { L = L * w / (L + R); R = w - L; }
    if (T + B > h) { T = T * h / (T + B); B = h - T; }
    const int st = (src->flags & SNES_OVL_9SLICE_STRETCH) != 0;
    const int iw = w - L - R, ih = h - T - B;
    /* Corners are never tiled; a shrunk corner keeps its outer pixels. */
    nine_part(dst, stride, h_max, src, ss, 0, 0, l, t, x, y, L, T, scale, 0);
    nine_part(dst, stride, h_max, src, ss, src->width - r, 0, r, t,
              x + w - R, y, R, T, scale, 0);
    nine_part(dst, stride, h_max, src, ss, 0, src->height - b, l, b,
              x, y + h - B, L, B, scale, 0);
    nine_part(dst, stride, h_max, src, ss, src->width - r, src->height - b, r, b,
              x + w - R, y + h - B, R, B, scale, 0);
    nine_part(dst, stride, h_max, src, ss, l, 0, cw, t, x + L, y, iw, T, scale, st);
    nine_part(dst, stride, h_max, src, ss, l, src->height - b, cw, b,
              x + L, y + h - B, iw, B, scale, st);
    nine_part(dst, stride, h_max, src, ss, 0, t, l, ch, x, y + T, L, ih, scale, st);
    nine_part(dst, stride, h_max, src, ss, src->width - r, t, r, ch,
              x + w - R, y + T, R, ih, scale, st);
    if (!(src->flags & SNES_OVL_9SLICE_NO_CENTER))
        nine_part(dst, stride, h_max, src, ss, l, t, cw, ch,
                  x + L, y + T, iw, ih, scale, st);
}
