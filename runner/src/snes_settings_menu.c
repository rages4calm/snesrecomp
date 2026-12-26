/* snes_settings_menu.c -- see snes_settings_menu.h. */

#include "snes_settings_menu.h"
#include "snes_overlay_draw.h"
#include "desktop/sdl_compat.h"

#include <stdio.h>
#include <string.h>

#define W SNES_SETTINGS_W
#define H SNES_SETTINGS_H
#define MAX_ITEMS 512
#define TITLE_H 40
#define ROW_H 22
#define LIST_Y 46
#define LIST_ROWS 14
#define LIST_END (LIST_Y + LIST_ROWS * ROW_H)   /* 354 */
#define HELP_Y (LIST_END + 10)
#define HINT_H 38
#define TEXT_X 28
#define CHARS ((W - 2 * TEXT_X) / 8)            /* 57 */

#define COL_PANEL   0xF00F1118u
#define COL_BAR     0xFF171B25u
#define COL_TITLE   0xFFFFD24Du
#define COL_HEADER  0xFF8FB8FFu
#define COL_RULE    0xFF2C3A58u
#define COL_TEXT    0xFFE2E5EBu
#define COL_VALUE   0xFFB2B8C2u
#define COL_DIM     0xFF6E7582u
#define COL_INFO    0xFF9AA2B0u
#define COL_SEL_BG  0xFF2B2830u
#define COL_SEL     0xFFFFD24Du
#define COL_NEXT    0xFFFFA94Du
#define COL_WARN    0xFFFF6B6Bu

#define MAX_DEPTH 8

static SnesSettingItem s_items[MAX_ITEMS];
static int s_count;
/* The shown page's items, as indices into s_items. s_sel, s_scroll and
 * s_confirm are positions in this view. */
static int s_view[MAX_ITEMS];
static int s_dropped; /* rows refused since the last clear; warned once */
static int s_view_count;
static int s_page, s_next_page = 1;
/* Pages opened from the main list: what to restore when each is left. */
typedef struct PageLevel {
  int page, sel, scroll, item;   /* item: the Page item that opened the next */
} PageLevel;
static PageLevel s_stack[MAX_DEPTH];
static int s_depth;
static int s_open, s_sel = -1, s_scroll, s_dirty;
static int s_confirm = -1;               /* item awaiting its second A, or -1 */
static uint32_t s_prev_inputs;
static int s_repeat_dir, s_hrepeat_dir, s_hrepeat_count, s_key_repeat;
static uint32_t s_repeat_next, s_hrepeat_next;
static uint32_t s_panel[W * H];

/* The view's item i. */
#define VIEW(i) (&s_items[s_view[i]])

static void build_view(void) {
  s_view_count = 0;
  for (int i = 0; i < s_count; i++)
    if (s_items[i].page == s_page) s_view[s_view_count++] = i;
}

int snes_settings_menu_add(const SnesSettingItem *item) {
  if (!item) return 0;
  if (s_count >= MAX_ITEMS) {
    /* Never silently: a dropped row hides the host's own SYSTEM section. */
    if (!s_dropped++)
      fprintf(stderr, "[settings_menu] more than %d rows; dropping \"%s\" and later rows\n",
              MAX_ITEMS, item->label ? item->label : "");
    return 0;
  }
  s_items[s_count++] = *item;
  if (item->page == s_page) s_view[s_view_count++] = s_count - 1;
  return 1;
}
void snes_settings_menu_clear(void) {
  s_count = 0; s_sel = -1; s_scroll = 0; s_dropped = 0;
  s_page = 0; s_depth = 0; s_next_page = 1; s_view_count = 0;
}
int snes_settings_menu_count(void) { return s_count; }
int snes_settings_menu_selected(void) {
  return s_sel >= 0 && s_sel < s_view_count ? s_view[s_sel] : -1;
}
int snes_settings_menu_new_page(void) { return s_next_page++; }
int snes_settings_menu_page(void) { return s_page; }

static int selectable(int i) {
  return i >= 0 && i < s_view_count && VIEW(i)->kind != kSnesSetting_Header &&
         VIEW(i)->kind != kSnesSetting_Info;
}

static void select_step(int dir) {
  int i = s_sel;
  for (int n = 0; n < s_view_count; n++) {
    i += dir;
    if (i < 0 || i >= s_view_count) return;   /* stop at the ends */
    if (selectable(i)) {
      s_sel = i;
      s_confirm = -1;
      return;
    }
  }
}

/* Show `page` with the selection on its first selectable item. */
static void show_page(int page, int sel, int scroll) {
  s_page = page;
  build_view();
  s_sel = sel;
  s_scroll = scroll;
  s_confirm = -1;
  if (!selectable(s_sel)) {
    s_sel = -1;
    select_step(1);
  }
}

static void enter_page(void) {
  if (!selectable(s_sel) || s_depth >= MAX_DEPTH) return;
  const SnesSettingItem *it = VIEW(s_sel);
  if (it->target <= 0 || it->target == s_page) return;
  s_stack[s_depth++] = (PageLevel){ s_page, s_sel, s_scroll, s_view[s_sel] };
  show_page(it->target, -1, 0);
}

void snes_settings_menu_back(void) {
  if (s_depth == 0) return;
  const PageLevel level = s_stack[--s_depth];
  show_page(level.page, level.sel, level.scroll);
  const SnesSettingItem *it = &s_items[level.item];
  if (it->page_left) it->page_left(it->ud);
}

void snes_settings_menu_open(void) {
  if (s_open || s_count == 0) return;
  if (s_page != 0 || s_view_count != s_count) {
    s_depth = 0;
    show_page(0, s_sel, s_scroll);
  }
  s_open = 1;
  s_confirm = -1;
  s_repeat_dir = s_hrepeat_dir = 0;
  s_prev_inputs = ~0u;   /* whatever is held at opening is not a press */
  if (!selectable(s_sel)) {
    s_sel = -1;
    select_step(1);
  }
}

void snes_settings_menu_close(void) {
  s_open = 0;
  s_confirm = -1;
  while (s_depth > 0) snes_settings_menu_back();   /* runs each page_left */
}
int snes_settings_menu_is_open(void) { return s_open; }
int snes_settings_menu_take_dirty(void) {
  int d = s_dirty;
  s_dirty = 0;
  return d;
}

/* ---- changing values ------------------------------------------------------ */
/* `mult` speeds a held Range up (1, 10, 100 steps at a time). */
static void change(int dir, int mult) {
  if (!selectable(s_sel)) return;
  SnesSettingItem *it = VIEW(s_sel);
  if (it->kind == kSnesSetting_Page) {
    if (dir > 0) enter_page();
    return;
  }
  if (!it->get || !it->set) return;
  int v = it->get(it->ud), nv = v;
  switch (it->kind) {
  case kSnesSetting_Toggle:
    nv = !v;
    break;
  case kSnesSetting_Choice:
    if (it->count <= 0) return;
    nv = (v + (dir < 0 ? it->count - 1 : 1)) % it->count;
    break;
  case kSnesSetting_Range: {
    const int step = it->step > 0 ? it->step : 1;
    nv = v + dir * step * (mult > 0 ? mult : 1);
    /* Round onto the step's grid, toward where the value came from, so a
     * range that starts at 1 still goes 1000, 2000, ... */
    if (step > 1 && nv > 0) {
      if (dir > 0) nv = nv / step * step;
      else nv = (nv + step - 1) / step * step;
    }
    if (nv < it->min) nv = it->min;
    if (nv > it->max) nv = it->max;
    break;
  }
  default:
    return;
  }
  if (nv != v) {
    it->set(it->ud, nv);
    s_dirty = 1;
  }
}

static void activate(void) {
  if (!selectable(s_sel)) return;
  SnesSettingItem *it = VIEW(s_sel);
  if (it->kind == kSnesSetting_Page) {
    enter_page();
    return;
  }
  if (it->kind == kSnesSetting_Action) {
    if (it->confirm && s_confirm != s_sel) {
      s_confirm = s_sel;
      return;
    }
    s_confirm = -1;
    if (it->action) it->action(it->ud);
    return;
  }
  if (it->kind == kSnesSetting_Range) return;   /* Left/Right only */
  change(+1, 1);
}

static int held_mult(int repeats) { return repeats >= 16 ? 100 : repeats >= 6 ? 10 : 1; }

void snes_settings_menu_poll_nav(uint32_t inputs, uint32_t ticks_ms) {
  if (!s_open) {
    s_prev_inputs = inputs;
    return;
  }
  const uint32_t pressed = inputs & ~s_prev_inputs;
  s_prev_inputs = inputs;
  if (pressed & SNES_PAD_B) {
    if (s_confirm >= 0) s_confirm = -1;
    else if (s_depth > 0) snes_settings_menu_back();
    else snes_settings_menu_close();
    return;
  }
  if (pressed & SNES_PAD_A) {
    activate();
    return;
  }

  /* Left/Right: a press changes once; a held direction repeats on a Range. */
  const int hdir = (inputs & SNES_PAD_RIGHT) ? 1 : (inputs & SNES_PAD_LEFT) ? -1 : 0;
  if (pressed & (SNES_PAD_LEFT | SNES_PAD_RIGHT)) {
    s_hrepeat_dir = hdir;
    s_hrepeat_count = 0;
    s_hrepeat_next = ticks_ms + SNES_OVL_REPEAT_DELAY;
    change(hdir ? hdir : ((pressed & SNES_PAD_RIGHT) ? 1 : -1), 1);
  } else if (!hdir || hdir != s_hrepeat_dir) {
    s_hrepeat_dir = 0;
  } else if (selectable(s_sel) && VIEW(s_sel)->kind == kSnesSetting_Range &&
             (int32_t)(ticks_ms - s_hrepeat_next) >= 0) {
    s_hrepeat_next = ticks_ms + SNES_OVL_REPEAT_RATE;
    change(hdir, held_mult(++s_hrepeat_count));
  }

  const int dir = (inputs & SNES_PAD_DOWN) ? 1 : (inputs & SNES_PAD_UP) ? -1 : 0;
  if (!dir) {
    s_repeat_dir = 0;
    return;
  }
  if (dir != s_repeat_dir) {
    s_repeat_dir = dir;
    s_repeat_next = ticks_ms + SNES_OVL_REPEAT_DELAY;
    select_step(dir);
  } else if ((int32_t)(ticks_ms - s_repeat_next) >= 0) {
    s_repeat_next = ticks_ms + SNES_OVL_REPEAT_RATE;
    select_step(dir);
  }
}

void snes_settings_menu_handle_key(int key, int repeat) {
  if (!s_open) return;
  if (key == (int)SDLK_UP) { select_step(-1); return; }
  if (key == (int)SDLK_DOWN) { select_step(1); return; }
  if (key == (int)SDLK_LEFT || key == (int)SDLK_RIGHT) {
    const int dir = key == (int)SDLK_RIGHT ? 1 : -1;
    if (!repeat) {
      s_key_repeat = 0;
      change(dir, 1);
    } else if (selectable(s_sel) && VIEW(s_sel)->kind == kSnesSetting_Range) {
      change(dir, held_mult(++s_key_repeat / 2));
    }
    return;
  }
  if (repeat) return;
  if (key == (int)SDLK_ESCAPE || key == (int)SDLK_BACKSPACE) {
    if (s_confirm >= 0) s_confirm = -1;
    else if (s_depth > 0) snes_settings_menu_back();
    else snes_settings_menu_close();
  } else if (key == (int)SDLK_RETURN || key == (int)SDLK_SPACE) {
    activate();
  }
}

/* ---- panel ---------------------------------------------------------------- */
static void value_string(const SnesSettingItem *it, char *out, size_t cap) {
  out[0] = 0;
  int v = it->get ? it->get(it->ud) : 0;
  switch (it->kind) {
  case kSnesSetting_Toggle:
    snprintf(out, cap, "%s", v ? "ON" : "OFF");
    break;
  case kSnesSetting_Choice:
    snprintf(out, cap, "%s", it->choices && v >= 0 && v < it->count ? it->choices[v] : "?");
    break;
  case kSnesSetting_Range:
  case kSnesSetting_Info:
    if (it->value_text) it->value_text(it->ud, v, out, cap);
    else if (it->kind == kSnesSetting_Range) snprintf(out, cap, "%d", v);
    break;
  default:
    break;
  }
}

/* Text cut to `max` glyphs, with ".." when it did not fit. */
static void draw_clipped(int x, int y, const char *s, int max, uint32_t col) {
  char buf[128];
  if (max <= 0) return;
  if (max > (int)sizeof(buf) - 1) max = (int)sizeof(buf) - 1;
  const int len = (int)strlen(s);
  if (len <= max) {
    snes_ovl_draw_text(s_panel, W, H, x, y, s, col, 1);
    return;
  }
  if (max < 3) return;
  memcpy(buf, s, (size_t)(max - 2));
  buf[max - 2] = '.';
  buf[max - 1] = '.';
  buf[max] = 0;
  snes_ovl_draw_text(s_panel, W, H, x, y, buf, col, 1);
}

/* Word-wrapped help text: at most `lines` lines from y, 12 px apart. */
static void draw_wrapped(int y, const char *s, int lines, uint32_t col) {
  const char *p = s;
  for (int line = 0; line < lines && *p; line++) {
    while (*p == ' ') p++;
    int len = (int)strlen(p);
    if (len <= CHARS) {
      snes_ovl_draw_text(s_panel, W, H, TEXT_X, y + line * 12, p, col, 1);
      return;
    }
    int cut = CHARS;
    while (cut > 0 && p[cut] != ' ') cut--;
    if (cut == 0) cut = CHARS;
    char buf[CHARS + 1];
    if (line == lines - 1) {   /* the last line that fits: end it with ".." */
      cut = CHARS - 2;
      while (cut > 0 && p[cut] != ' ') cut--;
      if (cut == 0) cut = CHARS - 2;
      memcpy(buf, p, (size_t)cut);
      buf[cut] = '.';
      buf[cut + 1] = '.';
      buf[cut + 2] = 0;
    } else {
      memcpy(buf, p, (size_t)cut);
      buf[cut] = 0;
    }
    snes_ovl_draw_text(s_panel, W, H, TEXT_X, y + line * 12, buf, col, 1);
    p += cut;
  }
}

/* A small solid triangle (scroll marks): up when dir < 0. */
static void draw_arrow(int cx, int y, int dir, uint32_t col) {
  for (int r = 0; r < 4; r++) {
    const int row = dir < 0 ? r : 3 - r;
    snes_ovl_fill_rect(s_panel, W, H, cx - row, y + r, row * 2 + 1, 1, col);
  }
}

/* View item i as a list row at y. */
static void draw_row(int i, int y) {
  char val[96], shown[128];
  const SnesSettingItem *it = VIEW(i);
  const int x = TEXT_X + it->indent * 16;
  if (it->kind == kSnesSetting_Header) {
    draw_clipped(20, y + 8, it->label, (W - 40) / 8, COL_HEADER);
    snes_ovl_fill_rect(s_panel, W, H, 20, y + 18, W - 40, 1, COL_RULE);
    return;
  }
  const int sel = i == s_sel;
  const int dim = it->dimmed && it->dimmed(it->ud);
  if (sel) {
    snes_ovl_fill_rect(s_panel, W, H, 14, y + 2, W - 28, ROW_H - 2, COL_SEL_BG);
    snes_ovl_stroke_rect(s_panel, W, H, 14, y + 2, W - 28, ROW_H - 2, COL_SEL);
  }
  value_string(it, val, sizeof(val));
  if (it->kind == kSnesSetting_Action)
    snprintf(val, sizeof(val), "%s", s_confirm == i ? "PRESS A AGAIN" : "");
  if (it->kind == kSnesSetting_Page && !val[0])
    snprintf(val, sizeof(val), ">");
  int pending = 0;
  if (it->restart && it->running && it->get)
    pending = it->running(it->ud) != it->get(it->ud);
  if (it->kind == kSnesSetting_Info && !it->label[0]) {
    draw_clipped(x, y + 9, val, CHARS - it->indent * 2, COL_INFO);
    return;
  }
  shown[0] = 0;
  if (val[0]) {
    if ((it->kind == kSnesSetting_Choice || it->kind == kSnesSetting_Range ||
         it->kind == kSnesSetting_Toggle) && sel)
      snprintf(shown, sizeof(shown), "< %s >", val);
    else
      snprintf(shown, sizeof(shown), "%s", val);
  }
  /* Right column: [NEXT LAUNCH] value. */
  int right = W - TEXT_X;
  if (shown[0]) {
    const int len = (int)strlen(shown);
    right -= len * 8;
    snes_ovl_draw_text(s_panel, W, H, right, y + 9, shown,
                       s_confirm == i ? COL_WARN : sel ? 0xFFFFFFFFu : dim ? COL_DIM : COL_VALUE, 1);
  }
  if (pending) {
    static const char kNext[] = "NEXT LAUNCH";
    right -= (int)(sizeof(kNext) - 1) * 8 + 8;
    snes_ovl_draw_text(s_panel, W, H, right, y + 9, kNext, COL_NEXT, 1);
  }
  const uint32_t fg = it->kind == kSnesSetting_Info ? COL_INFO
                      : sel ? COL_SEL : dim ? COL_DIM : COL_TEXT;
  draw_clipped(x, y + 9, it->label, (right - 8 - x) / 8, fg);
}

static void draw_help(int y, int lines);
static void draw_hints(void);

static void rasterize(void) {
  for (int i = 0; i < W * H; i++) s_panel[i] = COL_PANEL;
  snes_ovl_fill_rect(s_panel, W, H, 0, 0, W, TITLE_H, COL_BAR);
  {
    /* A page is titled by the item that opened it, in the title's 16 px
     * glyphs while it fits and in 8 px ones when it does not. */
    const char *title = s_depth > 0 ? s_items[s_stack[s_depth - 1].item].label
                                    : "SETTINGS";
    if ((int)strlen(title) * 16 <= W - 40)
      snes_ovl_draw_text(s_panel, W, H, 20, 12, title, COL_TITLE, 2);
    else
      draw_clipped(20, 16, title, (W - 40) / 8, COL_TITLE);
  }

  /* Keep the selection in view. */
  if (s_sel >= 0) {
    if (s_sel < s_scroll) s_scroll = s_sel;
    if (s_sel >= s_scroll + LIST_ROWS) s_scroll = s_sel - LIST_ROWS + 1;
    /* Show the section header above the first item when scrolled to it. */
    if (s_scroll > 0 && VIEW(s_scroll - 1)->kind == kSnesSetting_Header &&
        s_sel - (s_scroll - 1) < LIST_ROWS)
      s_scroll--;
  }
  if (s_scroll < 0) s_scroll = 0;

  for (int row = 0; row < LIST_ROWS; row++) {
    const int i = s_scroll + row;
    if (i >= s_view_count) break;
    draw_row(i, LIST_Y + row * ROW_H);
  }

  /* More above / below. */
  if (s_scroll > 0) draw_arrow(W - 20, LIST_Y - 4, -1, COL_HEADER);
  if (s_scroll + LIST_ROWS < s_view_count) draw_arrow(W - 20, LIST_END + 1, 1, COL_HEADER);

  /* The selected item: whether it waits for a restart, then its help. */
  snes_ovl_fill_rect(s_panel, W, H, 20, LIST_END + 6, W - 40, 1, COL_RULE);
  draw_help(HELP_Y, 3);
  draw_hints();
}

/* The selected item's restart note and help, from y, in at most `lines`. */
static void draw_help(int y, int lines) {
  if (!selectable(s_sel)) return;
  const SnesSettingItem *it = VIEW(s_sel);
  if (it->restart) {
    snes_ovl_draw_text(s_panel, W, H, TEXT_X, y, "CHANGES APPLY ON THE NEXT LAUNCH", COL_NEXT, 1);
    y += 14;
    lines--;
  }
  if (it->help && it->help[0] && lines > 0)
    draw_wrapped(y, it->help, lines, COL_INFO);
}

/* The hint row along the bottom. */
static void draw_hints(void) {
  const int hy = H - HINT_H;
  snes_ovl_fill_rect(s_panel, W, H, 0, hy, W, HINT_H, COL_BAR);
  snes_ovl_draw_button(s_panel, W, H, 20, hy + 10, 'A', SNES_OVL_COL_A);
  snes_ovl_draw_text(s_panel, W, H, 44, hy + 15, "CHOOSE", COL_TEXT, 1);
  snes_ovl_draw_text(s_panel, W, H, 116, hy + 15, "LEFT/RIGHT CHANGE", COL_TEXT, 1);
  snes_ovl_draw_button(s_panel, W, H, 280, hy + 10, 'B', SNES_OVL_COL_B);
  snes_ovl_draw_text(s_panel, W, H, 304, hy + 15,
                     s_depth > 0 ? "BACK (ESC)" : "BACK TO GAME (ESC)", COL_TEXT, 1);
}

/* ---- preview strip ---------------------------------------------------------- */
#define STRIP_Y (H - SNES_SETTINGS_STRIP_H)            /* 298 */
#define STRIP_ROWS 3
#define STRIP_LIST_Y (STRIP_Y + 6)
#define STRIP_RULE_Y (STRIP_LIST_Y + STRIP_ROWS * ROW_H + 4)
#define COL_TAG 0xE0171B25u

static int s_preview, s_split_labels;

void snes_settings_menu_set_preview(int enabled) { s_preview = enabled != 0; }
int snes_settings_menu_previewing(void) {
  return s_open && s_preview && selectable(s_sel) && VIEW(s_sel)->previewable;
}
void snes_settings_menu_set_split_labels(int on) { s_split_labels = on != 0; }

/* A label on a dark tag: right-aligned to x when `right`, else from x. */
static void draw_tag(int x, int y, const char *s, int right) {
  const int w = (int)strlen(s) * 8 + 12;
  const int x0 = right ? x - w : x;
  snes_ovl_fill_rect(s_panel, W, H, x0, y, w, 16, COL_TAG);
  snes_ovl_draw_text(s_panel, W, H, x0 + 6, y + 4, s, COL_TITLE, 1);
}

/* Clear above the strip, so the picture shows; the strip lists the selected
 * row between its neighbours, then its help and the hints. */
static void rasterize_strip(void) {
  for (int i = 0; i < W * STRIP_Y; i++) s_panel[i] = 0;
  for (int i = W * STRIP_Y; i < W * H; i++) s_panel[i] = COL_PANEL;
  snes_ovl_fill_rect(s_panel, W, H, 0, STRIP_Y, W, 2, COL_RULE);
  int first = s_sel - 1;
  if (first > s_view_count - STRIP_ROWS) first = s_view_count - STRIP_ROWS;
  if (first < 0) first = 0;
  for (int row = 0; row < STRIP_ROWS && first + row < s_view_count; row++)
    draw_row(first + row, STRIP_LIST_Y + row * ROW_H);
  if (first > 0) draw_arrow(W - 20, STRIP_LIST_Y - 2, -1, COL_HEADER);
  if (first + STRIP_ROWS < s_view_count)
    draw_arrow(W - 20, STRIP_RULE_Y - 3, 1, COL_HEADER);
  snes_ovl_fill_rect(s_panel, W, H, 20, STRIP_RULE_Y, W - 40, 1, COL_RULE);
  draw_help(STRIP_RULE_Y + 8, 2);
  draw_hints();
  if (s_split_labels) {
    draw_tag(W / 2 - 6, 8, "BEFORE", 1);
    draw_tag(W / 2 + 6, 8, "AFTER", 0);
  }
}

int snes_settings_menu_overlay_image(const uint32_t **pixels, int *w, int *h) {
  if (!s_open) {
    if (pixels) *pixels = NULL;
    return 0;
  }
  if (snes_settings_menu_previewing()) rasterize_strip();
  else rasterize();
  if (pixels) *pixels = s_panel;
  if (w) *w = W;
  if (h) *h = H;
  return 1;
}
