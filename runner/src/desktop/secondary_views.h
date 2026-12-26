#pragma once
#include <stdbool.h>
#include "frame_views.h"
#include "sdl_compat.h"
bool SnesSecondaryViewsPresent(SDL_Window *primary, const uint8_t *field,
    int width, int height, SnesSecondaryViewCallback *describe);
/* While the guest is held (host panel, pause, history hold): presents only
 * existing windows flagged kSnesSecondaryView_PresentFrozen. */
bool SnesSecondaryViewsPresentFrozen(SDL_Window *primary, const uint8_t *field,
    int width, int height, SnesSecondaryViewCallback *describe);
/* True when the event was a view window's close, or an input event given to
 * a view's handle_event that the caller must not handle as well. */
bool SnesSecondaryViewsEvent(const SDL_Event *event);
/* SDL window ID of view `index`, 0 when it has no window (input scripts). */
uint32_t SnesSecondaryViewWindowID(unsigned index);
void SnesSecondaryViewsDestroy(void);
