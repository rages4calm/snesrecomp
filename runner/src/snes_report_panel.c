/* snes_report_panel.c: see snes_report_panel.h. */
#include "snes_report_panel.h"

#include <stdio.h>
#include <string.h>

#include "problem_report.h"
#include "snes_overlay_draw.h"

enum { W = 512, H = 448, PAD = 12, kMaxItems = 64, kNoteLines = 4 };
enum { kText = 0xFFF2F4FF, kDim = 0xFF9AA3C0, kKey = 0xFF2A3156, kPicked = 0xFF4A6BE8,
       kPath = 0xFF8FB0FF, kBack = 0xF20E1226, kBox = 0xFF060914 };
enum { kType, kSpace, kDelete, kKeyboard, kSave, kClose, kShow };

typedef struct Item { int row, x, y, w, h, act; const char *label, *text; } Item;

static SnesReportPanelHost s_host;
static struct {
    int open, page, sel, count, id;      /* page 0: the note, 1: saved, 2: failed, 3: saving */
    int shown;                           /* page 3 has been drawn */
    Item item[kMaxItems];
    char note[SNES_REPORT_NOTE_MAX + 1], path[1200];
    uint32_t prev, next_repeat;
} s = {.id = -1};
static uint32_t s_px[W * H];
static char s_keys[40][2];

static void item(int row, int x, int y, int w, int h, int act, const char *label, const char *text) {
    if (s.count < kMaxItems) s.item[s.count++] = (Item){row, x, y, w, h, act, label, text};
}

static void layout(void) {
    s.count = 0;
    if (s.page == 3) return;
    if (s.page) {
        int x = PAD;
        if (s.page == 1 && s_host.show) {
            item(0, x, 396, 236, 36, kShow, s_host.show_label ? s_host.show_label : "Open folder", NULL);
            x = 264;
        }
        item(0, x, 396, 236, 36, kClose, "Back to game", NULL);
        s.sel = 0;
        return;
    }
    /* Whole phrases, so a pad player need not spell anything. */
    static const char *const words[5][2] = {{"Picture", "The picture is wrong. "},
        {"Sound", "The sound is wrong. "}, {"Stuck", "I am stuck. "},
        {"Slow", "It runs slowly. "}, {"Buttons", "The buttons are wrong. "}};
    static const int wide[5] = {110, 92, 90, 82, 110};
    for (int i = 0, x = PAD; i < 5; x += wide[i++] + 1) item(0, x, 166, wide[i], 30, kType, words[i][0], words[i][1]);
    static const char rows[] = "1234567890qwertyuiopasdfghjkl'zxcvbnm,.?";
    for (int i = 0; i < 40; i++) {
        s_keys[i][0] = rows[i];
        item(1 + i / 10, PAD + i % 10 * 49, 204 + i / 10 * 35, 47, 33, kType, s_keys[i], s_keys[i]);
    }
    const int kb = s_host.keyboard != NULL;
    item(5, PAD, 346, kb ? 160 : 242, 34, kSpace, "Space", NULL);
    if (kb) item(5, PAD + 163, 346, 162, 34, kKeyboard, "Keyboard", NULL);
    item(5, kb ? PAD + 328 : PAD + 245, 346, kb ? 160 : 243, 34, kDelete, "Delete", NULL);
    item(6, PAD, 388, 242, 36, kSave, "Save report", NULL);
    item(6, PAD + 245, 388, 243, 36, kClose, "Cancel", NULL);
}

static void close_panel(void) { s.open = 0; }

static void type_text(const char *t) {
    size_t n = strlen(s.note);
    while (*t) {                          /* whole characters only */
        size_t len = 1;
        while (((unsigned char)t[len] & 0xC0) == 0x80) len++;
        if (n + len > SNES_REPORT_NOTE_MAX) break;
        if ((unsigned char)*t >= 32 && *t != 127) {
            memcpy(s.note + n, t, len);
            n += len;
        }
        t += len;
    }
    s.note[n] = 0;
}
static void delete_one(void) {
    size_t n = strlen(s.note);
    while (n && ((unsigned char)s.note[n - 1] & 0xC0) == 0x80) n--;
    if (n) n--;
    s.note[n] = 0;
}
/* Packing takes a moment on a phone: say so first, work on the next pump. */
static void save(void) {
    s.page = 3;
    s.shown = 0;
    layout();
}
static void save_now(void) {
    s.page = s_host.save(s.note, s.path, sizeof s.path) ? 1 : 2;
    layout();
}
static void press(int i) {
    const Item *it = &s.item[i];
    switch (it->act) {
    case kType:
        /* The first letter of the note is a capital, as people write. */
        if (!*s.note && it->text[0] >= 'a' && it->text[0] <= 'z' && !it->text[1]) {
            const char up[2] = {(char)(it->text[0] - 32), 0};
            type_text(up);
        } else type_text(it->text);
        break;
    case kSpace: type_text(" "); break;
    case kDelete: delete_one(); break;
    case kKeyboard: s_host.keyboard(); break;
    case kSave: save(); break;
    case kShow: s_host.show(s.path); break;
    default: close_panel(); break;
    }
}

static void move(int dx, int dy) {
    const Item *at = &s.item[s.sel];
    int best = -1, score = 0;
    const int cx = at->x + at->w / 2;
    for (int i = 0; i < s.count; i++) {
        const Item *it = &s.item[i];
        const int off = it->x + it->w / 2 - cx, dist = off < 0 ? -off : off;
        if (dy ? it->row != at->row + dy : (it->row != at->row || off * dx <= 0)) continue;
        if (best < 0 || dist < score) { best = i; score = dist; }
    }
    if (best >= 0) s.sel = best;
}

static void poll_nav(uint32_t pad, uint32_t now) {
    const uint32_t pressed = pad & ~s.prev, dirs = SNES_PAD_UP | SNES_PAD_DOWN | SNES_PAD_LEFT | SNES_PAD_RIGHT;
    s.prev = pad;
    if (s.page == 3) {
        if (s.shown) save_now();
        return;
    }
    uint32_t go = pressed & dirs;
    if (go) s.next_repeat = now + SNES_OVL_REPEAT_DELAY;
    else if ((pad & dirs) && (int32_t)(now - s.next_repeat) >= 0) {
        go = pad & dirs;
        s.next_repeat = now + SNES_OVL_REPEAT_RATE;
    }
    if (go & SNES_PAD_UP) move(0, -1);
    else if (go & SNES_PAD_DOWN) move(0, 1);
    else if (go & SNES_PAD_LEFT) move(-1, 0);
    else if (go & SNES_PAD_RIGHT) move(1, 0);
    if (pressed & SNES_PAD_A) press(s.sel);
    else if (pressed & SNES_PAD_B) { if (!s.page && *s.note) delete_one(); else close_panel(); }
    else if (pressed & SNES_PAD_START) { if (s.page) close_panel(); else save(); }
}

static void handle_key(int key, int repeat) {
    if (s.page == 3) return;
    enum { kRight = 0x4000004F, kLeft, kDown, kUp, kKeypadEnter = 0x40000058 };   /* SDL keycodes */
    switch (key) {
    case 8: if (!s.page) delete_one(); break;
    case 27: if (!repeat) close_panel(); break;
    case 13: case kKeypadEnter:
        if (repeat) break;
        if (s.page) press(s.sel); else save();
        break;
    case kRight: move(1, 0); break;
    case kLeft: move(-1, 0); break;
    case kDown: move(0, 1); break;
    case kUp: move(0, -1); break;
    default: break;
    }
}
static void handle_text(const char *t) { if (!s.page) type_text(t); }

static void handle_mouse(const SnesOverlayMouse *m) {
    if (!m->inside || (m->event != kSnesOverlayMouse_Move && m->event != kSnesOverlayMouse_Down)) return;
    for (int i = 0; i < s.count; i++) {
        const Item *it = &s.item[i];
        if (m->x < it->x || m->x >= it->x + it->w || m->y < it->y || m->y >= it->y + it->h) continue;
        s.sel = i;
        if (m->event == kSnesOverlayMouse_Down && m->button == 1) press(i);
        return;
    }
}

/* ---- pixels ---- */

static void text(int x, int y, const char *t, uint32_t col) {
    snes_ovl_font_draw_text(s_px, W, H, x, y, t, col, 2);
}
/* Breaks `t` into lines no wider than `width`; draws the last `most`.
 * Returns the y after them. */
static int wrapped(int x, int y, int width, const char *t, uint32_t col, int most) {
    enum { kMost = 40 };
    char line[kMost][128];
    int n = 0;
    while (*t && n < kMost) {
        size_t len = 0, fits = 0, word = 0;
        char *o = line[n];
        while (t[len] && t[len] != '\n' && len + 5 < sizeof line[0]) {
            size_t k = 1;
            while (((unsigned char)t[len + k] & 0xC0) == 0x80) k++;
            memcpy(o, t, len + k);
            o[len + k] = 0;
            if (snes_ovl_font_text_width(o, 2) > width) break;
            len += k;
            fits = len;
            if (t[len] == ' ' || !t[len] || t[len] == '\n') word = len;
        }
        if (t[fits] && t[fits] != '\n' && word) fits = word;
        if (!fits && *t != '\n') fits = 1;
        o[fits] = 0;
        t += fits;
        if (*t == '\n') t++;
        else while (*t == ' ' && t[1]) t++;
        n++;
    }
    const int lh = snes_ovl_font_line_height(2);
    for (int i = n > most ? n - most : 0; i < n; i++, y += lh) text(x, y, line[i], col);
    return y;
}

static int image(const uint32_t **px, int *w, int *h) {
    const SnesOvlFont *font = snes_ovl_get_font();
    snes_ovl_set_font(snes_ovl_font_latin1());
    for (int i = 0; i < W * H; i++) s_px[i] = kBack;
    snes_ovl_stroke_rect(s_px, W, H, 0, 0, W, H, kPicked);
    if (!s.page) {
        text(PAD, 10, "Report a problem", kText);
        snes_ovl_fill_rect(s_px, W, H, PAD, 42, W - 2 * PAD, 114, kBox);
        snes_ovl_stroke_rect(s_px, W, H, PAD, 42, W - 2 * PAD, 114, kKey);
        if (*s.note) {
            char t[sizeof s.note + 1];
            snprintf(t, sizeof t, "%s_", s.note);
            wrapped(PAD + 8, 50, W - 2 * PAD - 16, t, kText, kNoteLines);
        } else {
            wrapped(PAD + 8, 50, W - 2 * PAD - 16,
                    "What went wrong? Type it, or pick words below. "
                    "The last seconds of play go with it.", kDim, kNoteLines);
        }
    } else if (s.page == 3) {
        text(PAD, 10, "Saving the report...", kText);
        s.shown = 1;
    } else if (s.page == 1) {
        const char *leaf = s.path;
        char t[400];
        for (const char *c = s.path; *c; c++) if (*c == '/' || *c == '\\') leaf = c + 1;
        text(PAD, 10, "Report saved", kText);
#ifndef __ANDROID__   /* where the file is; on a phone it goes to Downloads */
        leaf = s.path;
#endif
        int y = wrapped(PAD, 42, W - 2 * PAD, leaf, kPath, 4) + 8;
        snprintf(t, sizeof t, "Send this one file to %.160s.",
                 s_host.send_to && *s_host.send_to ? s_host.send_to : "the person who made this version");
        y = wrapped(PAD, y, W - 2 * PAD, t, kText, 5) + 8;
        snprintf(t, sizeof t, "It holds a save state and pictures of the game, but not your ROM, "
                 "your name or your folders. %.240s", s_host.note && *s_host.note ? s_host.note :
                 "Send it privately: please do not post it where everyone can download it.");
        wrapped(PAD, y, W - 2 * PAD, t, kDim, 10);
    } else {
        text(PAD, 10, "Report not saved", kText);
        wrapped(PAD, 48, W - 2 * PAD, "The file could not be written. "
                "Is the disk full, the game's folder read-only, or its path very long?", kText, 6);
    }
    for (int i = 0; i < s.count; i++) {
        const Item *it = &s.item[i];
        snes_ovl_fill_rect(s_px, W, H, it->x, it->y, it->w, it->h, i == s.sel ? kPicked : kKey);
        text(it->x + (it->w - snes_ovl_font_text_width(it->label, 2)) / 2, it->y + (it->h - 24) / 2,
             it->label, kText);
    }
    snes_ovl_set_font(font == snes_ovl_font_builtin() ? NULL : font);
    *px = s_px; *w = W; *h = H;
    return 1;
}

static int is_open(void) { return s.open; }
static void begin(void) {
    const int id = s.id;
    memset(&s, 0, sizeof s);
    s.id = id;
    s.open = 1;
    s.prev = ~0u;                        /* buttons held from the menu are not presses */
    layout();
}

int snes_report_panel_register(const SnesReportPanelHost *host) {
    if (!host || !host->save) return -1;
    s_host = *host;
    const SnesOverlayPanel p = {.name = "report a problem", .is_open = is_open,
        .begin = begin, .poll_nav = poll_nav, .handle_key = handle_key, .handle_text = handle_text,
        .handle_mouse = handle_mouse, .image = image};
    return s.id = snes_overlay_panel_register(&p);
}
const char *snes_report_panel_note(void) { return s.note; }
