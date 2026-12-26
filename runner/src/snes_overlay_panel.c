/* snes_overlay_panel.c -- see snes_overlay_panel.h. */

#include "snes_overlay_panel.h"

#include <string.h>

static SnesOverlayPanel s_panels[SNES_OVERLAY_PANEL_MAX];
static int s_count;
static int s_pending = -1;     /* snes_overlay_panel_open, not yet taken */
static int s_active = -1;      /* begun and not ended */
static int s_close_asked;      /* snes_overlay_panel_close on the active one */

int snes_overlay_panel_register(const SnesOverlayPanel *panel) {
  if (!panel || !panel->image || s_count >= SNES_OVERLAY_PANEL_MAX) return -1;
  s_panels[s_count] = *panel;
  return s_count++;
}

int snes_overlay_panel_count(void) { return s_count; }

void snes_overlay_panel_clear(void) {
  memset(s_panels, 0, sizeof(s_panels));
  s_count = 0;
  s_pending = s_active = -1;
  s_close_asked = 0;
}

void snes_overlay_panel_open(int id) {
  if (id >= 0 && id < s_count && s_active < 0) s_pending = id;
}

void snes_overlay_panel_close(int id) {
  if (id == s_pending) s_pending = -1;
  if (id >= 0 && id == s_active) s_close_asked = 1;
}

int snes_overlay_panel_active(void) { return s_active; }
int snes_overlay_panel_pending(void) { return s_pending >= 0 && s_active < 0; }

int snes_overlay_panel_take_request(void) {
  if (s_active >= 0) return -1;
  int want = s_pending;
  s_pending = -1;
  /* Every open_requested runs, so a title's edge detector sees each frame
   * once whichever panel wins; the first that asks wins. */
  for (int i = 0; i < s_count; ++i)
    if (s_panels[i].open_requested && s_panels[i].open_requested() && want < 0)
      want = i;
  return want;
}

void snes_overlay_panel_begin(int id) {
  if (id < 0 || id >= s_count) return;
  s_active = id;
  s_close_asked = 0;
  if (s_panels[id].begin) s_panels[id].begin();
}

void snes_overlay_panel_refuse(int id) {
  if (id < 0 || id >= s_count) return;
  if (s_panels[id].close) s_panels[id].close();
}

int snes_overlay_panel_is_up(void) {
  if (s_active < 0 || s_close_asked) return 0;
  const SnesOverlayPanel *p = &s_panels[s_active];
  return !p->is_open || p->is_open();
}

void snes_overlay_panel_end(void) {
  if (s_active < 0) return;
  const int id = s_active;
  s_active = -1;
  s_close_asked = 0;
  if (s_panels[id].close) s_panels[id].close();
}

const SnesOverlayPanel *snes_overlay_panel_current(void) {
  return s_active >= 0 ? &s_panels[s_active] : NULL;
}

int snes_overlay_panel_map_point(int rx, int ry, int rw, int rh,
                                 int panel_w, int panel_h,
                                 int px, int py, int *x, int *y) {
  if (rw <= 0 || rh <= 0 || panel_w <= 0 || panel_h <= 0) return 0;
  const int dx = px - rx, dy = py - ry;
  if (dx < 0 || dy < 0 || dx >= rw || dy >= rh) return 0;
  /* The same source pixel the blit samples for this destination pixel
   * (snes_ovl_blit_panel_rect), so a click lands on what is drawn there. */
  if (x) *x = dx * panel_w / rw;
  if (y) *y = dy * panel_h / rh;
  return 1;
}
