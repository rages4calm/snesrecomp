#ifndef SNES_OVERLAY_DRAW_H
#define SNES_OVERLAY_DRAW_H

#include <stdint.h>

/*
 * Shared 2D primitives for the runner's in-game overlays.
 *
 * There were already TWO copies of an 8x8 font in this directory -- FONT8 in
 * snes_savestate_menu.c and FONT8X8 in snes_osd.c -- and snes_rewind.c carried
 * a comment claiming there was only one, which is why its filmstrip has a
 * progress bar instead of a caption: "rather than a second copy... keeping one
 * font in one file is worth a plainer caption". Adding text to the rewind
 * overlay would have made a third. This is that one file.
 *
 * Everything takes an explicit stride so a caller can draw into a panel of any
 * width; the savestate menu previously hardcoded SSM_W inside draw_char, which
 * is what made it unshareable.
 *
 * Colours are ARGB8888, matching what both overlays hand to the host.
 */

/* Runner input word bits, as produced by read_keyboard()/read_gamepad().
 * Restated here because every overlay needs them and each had its own copy;
 * snes_rewind.c's copy was WRONG (it used bit 5 for "Left" and bit 3 for "A"),
 * which is why its pad navigation responded to Up/Down and Start. */
#define SNES_PAD_B      (1u << 0)
#define SNES_PAD_Y      (1u << 1)
#define SNES_PAD_SELECT (1u << 2)
#define SNES_PAD_START  (1u << 3)
#define SNES_PAD_UP     (1u << 4)
#define SNES_PAD_DOWN   (1u << 5)
#define SNES_PAD_LEFT   (1u << 6)
#define SNES_PAD_RIGHT  (1u << 7)
#define SNES_PAD_A      (1u << 8)
#define SNES_PAD_X      (1u << 9)
#define SNES_PAD_L      (1u << 10)
#define SNES_PAD_R      (1u << 11)

/* Nav auto-repeat for overlays, in milliseconds: how long a held direction
 * waits before it starts repeating, and how fast it repeats after that.
 * Same numbers the save-state menu has always used, shared so the two
 * overlays feel identical under a held d-pad. */
#define SNES_OVL_REPEAT_DELAY 350u
#define SNES_OVL_REPEAT_RATE   90u

/* Composite an overlay panel (ARGB8888, from snes_savestate_menu_overlay_image
 * or snes_rewind_overlay_image) into a host frame buffer, scaled to fit and
 * centred, alpha-blended.
 *
 * For a host whose presenter is chosen at runtime -- SDL_Renderer or OpenGL,
 * per config -- this is the only way to show an overlay once rather than once
 * per backend: draw it into the frame the host is about to present, at the
 * same seam where it would draw an FPS counter. `dst` is 32-bit ARGB at
 * `pitch` BYTES per row. */
void snes_ovl_blit_panel(uint8_t *dst, int pitch, int dst_w, int dst_h,
                         const uint32_t *panel, int panel_w, int panel_h);

/* The rectangle snes_ovl_blit_panel fits a panel into (destination
 * pixels). Returns 0 for a degenerate size. */
int snes_ovl_fit_rect(int dst_w, int dst_h, int panel_w, int panel_h,
                      int *rx, int *ry, int *rw, int *rh);

/* The same, into an explicit destination rectangle.
 *
 * The two overlays want different placements, and centring both is wrong:
 * the save-state browser is an opaque panel over the whole game rect, while
 * the rewind filmstrip belongs in the bottom third of it, annotating the
 * frame it describes. A host that centres the filmstrip puts it across the
 * middle of the screen, which is not what the module draws for. */
void snes_ovl_blit_panel_rect(uint8_t *dst, int pitch, int dst_w, int dst_h,
                              const uint32_t *panel, int panel_w, int panel_h,
                              int rx, int ry, int rw, int rh);

/* The same placement and sampling as snes_ovl_blit_panel_rect, over a
 * transparent LAYER instead of a frame: the layer holds PREMULTIPLIED ARGB
 * (zero = clear), and the result stays premultiplied with its coverage in
 * alpha, for a presenter that draws the layer after its shader chain
 * (RendererFuncs.SetOverlay). The panel is straight alpha, as always. */
void snes_ovl_blit_panel_rect_layer(uint32_t *layer, int layer_w, int layer_h,
                                    const uint32_t *panel, int panel_w, int panel_h,
                                    int rx, int ry, int rw, int rh);

/* `layer` (premultiplied) over an opaque ARGB pixel. */
static inline uint32_t snes_ovl_layer_over(uint32_t layer, uint32_t opaque)
{
    const uint32_t na = 255u - (layer >> 24);
    uint32_t out = 0xFF000000u;
    for (unsigned b = 0; b < 24; b += 8) {
        uint32_t c = ((layer >> b) & 0xFFu) + (((opaque >> b) & 0xFFu) * na) / 255u;
        out |= (c > 255u ? 255u : c) << b;
    }
    return out;
}

/* Nearest-neighbour upscale of an ARGB frame into a larger buffer.
 *
 * A host that freezes the guest to show an overlay still has to present
 * something behind it, and presenting at the panel's own resolution rather
 * than the game's is what keeps the panel's text crisp. The frozen field is
 * scaled up to fill; it is a static backdrop, so nearest is right and cheap. */
void snes_ovl_upscale_frame(uint8_t *dst, int pitch, int dst_w, int dst_h,
                            const uint32_t *src, int src_pitch,
                            int src_w, int src_h);

void snes_ovl_fill_rect(uint32_t *dst, int stride, int h_max,
                        int x0, int y0, int w, int h, uint32_t col);
void snes_ovl_stroke_rect(uint32_t *dst, int stride, int h_max,
                          int x, int y, int w, int h, uint32_t col);
void snes_ovl_fill_disc(uint32_t *dst, int stride, int h_max,
                        int cx, int cy, int r, uint32_t col);
void snes_ovl_draw_char(uint32_t *dst, int stride, int h_max,
                        int x0, int y0, char c, uint32_t col, int scale);
void snes_ovl_draw_text(uint32_t *dst, int stride, int h_max,
                        int x, int y, const char *s, uint32_t col, int scale);

/* A SNES face button: filled disc with its letter punched out of the middle.
 * The colours are the Super Famicom's, which is the closest thing the SNES has
 * to psxrecomp's shape-coded PlayStation glyphs. 18x18 including the ring. */
void snes_ovl_draw_button(uint32_t *dst, int stride, int h_max,
                          int x, int y, char label, uint32_t col);

/* The palette both overlays use for face buttons, so a hint row reads the same
 * wherever it appears. */
#define SNES_OVL_COL_A  0xFF6BE06Bu
#define SNES_OVL_COL_B  0xFFFF6B6Bu
#define SNES_OVL_COL_X  0xFF5FA8FFu
#define SNES_OVL_COL_Y  0xFFFFD24Du

/* ── Title font and skin (docs/TITLE_UI_HOOKS.md, "Overlay font and skin") ──
 *
 * Opt-in. snes_ovl_draw_char/draw_text above always draw the built-in 8x8
 * FONT8 (uppercase ASCII), because the host's own panels lay text out in
 * 8-pixel cells; nothing a title sets changes them. Text drawn with the
 * snes_ovl_font_* calls uses the current font: until a title calls
 * snes_ovl_set_font that is FONT8 itself (the same pixels as draw_text), so
 * code can move to these calls without a visible change.
 *
 * A font is a set of variable-size glyphs indexed by code point (Latin-1, or
 * further if the title supplies it), with one byte per pixel: 0 transparent,
 * 1 the colour the caller passes, 2..15 the font's own palette (a ROM font's
 * shadow or outline). Strings are UTF-8; a byte that does not start a valid
 * sequence is taken as Latin-1. A code point the font lacks draws its
 * `missing` glyph ('?' when 0). */
typedef struct SnesOvlGlyph {
    uint8_t width, height;      /* bitmap size in font pixels (0 for a blank) */
    int8_t x_offset, y_offset;  /* bitmap's top-left from the pen and line top */
    uint8_t advance;            /* pen step in font pixels; 0 with no bitmap = absent */
    const uint8_t *pixels;      /* width*height bytes, row-major */
} SnesOvlGlyph;

typedef struct SnesOvlFont {
    int line_height;            /* font pixels from one line's top to the next */
    int first, count;           /* glyphs[i] is code point first + i */
    const SnesOvlGlyph *glyphs;
    int missing;                /* code point drawn for an absent one; 0 = '?' */
    uint32_t palette[16];       /* ARGB for pixel values 2..15 */
} SnesOvlFont;

/* NULL restores FONT8. The font is not copied: it must outlive its use. */
void snes_ovl_set_font(const SnesOvlFont *font);
const SnesOvlFont *snes_ovl_get_font(void);
/* FONT8 as a font: 8x8 cells, lowercase drawn as uppercase, '?' otherwise. */
const SnesOvlFont *snes_ovl_font_builtin(void);
/* A built-in proportional font with lowercase and all of Latin-1 (8x11
 * cells, line height 12): for a title that has no ROM font to decode. */
const SnesOvlFont *snes_ovl_font_latin1(void);

/* Draws `s` with the current font at (x, y) = the line's top-left, each font
 * pixel scale x scale. Returns the pen's x after the last glyph. A '\n'
 * starts a new line at the original x. */
int snes_ovl_font_draw_text(uint32_t *dst, int stride, int h_max,
                            int x, int y, const char *s, uint32_t col, int scale);
/* Width in pixels of the longest line of `s`, and the line height. */
int snes_ovl_font_text_width(const char *s, int scale);
int snes_ovl_font_line_height(int scale);
/* Decodes UTF-8 (Latin-1 for an invalid byte) one code point at a time;
 * returns 0 at the end of the string. */
uint32_t snes_ovl_next_codepoint(const char **s);

/* Decodes one 8x8 SNES planar tile (bpp 1, 2, 4 or 8; the PPU's VRAM layout)
 * into 64 colour indices, row-major. For a title turning its ROM font or
 * window frame into SnesOvlGlyph pixels or a 9-slice source. */
void snes_ovl_decode_snes_tile(const uint8_t *tile, int bpp, uint8_t out[64]);

/* A 9-slice frame: the source's corners are drawn as they are, its edges
 * repeat (or stretch) along the sides, and its centre fills the inside. */
typedef struct SnesOvlNineSlice {
    const uint32_t *pixels;     /* ARGB; alpha 0 leaves the destination */
    int width, height, stride;  /* stride in pixels; 0 = width */
    int left, top, right, bottom;  /* border sizes in source pixels */
    unsigned flags;             /* SNES_OVL_9SLICE_* */
} SnesOvlNineSlice;
#define SNES_OVL_9SLICE_STRETCH   1u  /* stretch edges and centre (nearest) */
#define SNES_OVL_9SLICE_NO_CENTER 2u  /* frame only */

/* Fills the destination rectangle (x, y, w, h) with the frame, borders at
 * `scale` times their source size. A rectangle smaller than the two borders
 * shows the corners clipped to it. */
void snes_ovl_draw_9slice(uint32_t *dst, int stride, int h_max,
                          int x, int y, int w, int h,
                          const SnesOvlNineSlice *src, int scale);

#endif /* SNES_OVERLAY_DRAW_H */
