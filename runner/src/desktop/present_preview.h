/*
 * present_preview.h -- the presenter's split before/after preview.
 *
 * While a menu is up over the frozen game, the OpenGL presenter can show the
 * picture as it looked when the menu opened (the baseline: shader preset and
 * linear filtering) left of a divider, and as the current settings draw it
 * right of it. Presentation only: nothing reaches the guest, a savestate or
 * a replay. docs/TITLE_UI_HOOKS.md, "Split preview".
 */
#ifndef SNESRECOMP_DESKTOP_PRESENT_PREVIEW_H_
#define SNESRECOMP_DESKTOP_PRESENT_PREVIEW_H_

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SnesPresentPreview {
  /* Nonzero: draw the split on every present until turned off. Zero: the
   * ordinary present, unchanged; the baseline, if any, is kept. */
  int active;
  /* Where the divider sits, 0..1 of the picture width: the baseline is
   * drawn left of it, the live settings from it rightwards. */
  float split;
  /* Nonzero: take the presenter's current state as the baseline with this
   * call (do it when the menu opens, before any row changes the shader).
   * Zero: keep the baseline already taken. */
  int baseline;
} SnesPresentPreview;

#ifdef __cplusplus
}
#endif

#endif  /* SNESRECOMP_DESKTOP_PRESENT_PREVIEW_H_ */
