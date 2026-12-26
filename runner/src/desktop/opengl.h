#pragma once
#include <stdint.h>
#include "display_aspect.h"

/* The shared desktop OpenGL presenter (desktop/opengl.c). util.h declares
 * OpenGLRenderer_Create itself; this header carries only the presentation
 * policy a host may need to override. */

#ifdef __cplusplus
extern "C" {
#endif

/* Force the swap interval instead of deriving it from config.
 *
 * Call BEFORE the renderer is created. A host that paces presentation on its
 * own clock (an FPS cap, or a split simulation/presentation rate) passes 0,
 * so SDL_GL_SwapWindow does not block on the display as well and fight that
 * pacing. Left unset, the presenter vsyncs unless config's DisableFrameDelay
 * is on. */
/* Swap interval for the GL presenter: 0 immediate, 1 wait for the panel,
 * -1 late-swap-tearing ("Adaptive"). Call before OpenGLRenderer_Create. */
void snesrecomp_opengl_set_vsync(int interval);
/* The interval the driver reports now (-2 unknown), and an opt-in glFinish
 * after every swap for a host whose pacing comes from vsync itself. */
int snesrecomp_opengl_swap_interval(void);
void snesrecomp_opengl_set_hard_sync(int enabled);
/* Non-NULL: glFinish just before each swap, then this call, so a host can time
 * the frame's rendering apart from the wait for the display. NULL: neither. */
void snesrecomp_opengl_set_before_swap(void (*before_swap)(void));
void snesrecomp_opengl_capture_frame(uint32_t frame);
void snesrecomp_opengl_set_viewport(void (*compute)(int, int, int, int,
                                                   SnesDisplayViewport *));
/* Physical hi-res dots are half a logical column wide. This affects display
 * geometry only, including custom viewport callbacks, never texture data. */
void snesrecomp_opengl_set_horizontal_scale(int scale);
/* A k-times surface (docs/SMOOTH_MOTION.md, E4): the picture is the frame
 * drawn at k times its size in both directions. Display geometry treats it
 * as the frame, so aspect, integer scaling and viewport hooks are unchanged.
 * 1..4; anything else is 1. */
void snesrecomp_opengl_set_supersample(int scale);
/* The picture rectangle the last present used (pointer_map.h); returns 0
 * before the first present. */
struct SnesPresentedViewport;
int snesrecomp_opengl_presented_viewport(struct SnesPresentedViewport *out);
struct SnesHdGpu;
struct SnesHdGpuImage;
struct SnesHdGpuStats;
void snesrecomp_opengl_video_info(const char **gpu, const char **vendor,
    const char **driver, int *vsync);
int snesrecomp_opengl_hd_stats(struct SnesHdGpuStats *stats);
int snesrecomp_opengl_shader_loaded(void);
void snesrecomp_opengl_set_hd_surface(int (*compose)(struct SnesHdGpu *,
    unsigned, unsigned, unsigned, int, struct SnesHdGpuImage *));
void snesrecomp_opengl_set_hd_observer(void (*observe)(unsigned, unsigned));

/* Split before/after preview (docs/TITLE_UI_HOOKS.md, "Split preview").
 * SnesPresentPreview is in present_preview.h. NULL turns it off and frees
 * the baseline. Hosts and titles call snesrecomp_desktop_set_preview. */
struct SnesPresentPreview;
void snesrecomp_opengl_set_preview(const struct SnesPresentPreview *preview);

/* Capture the next fully composited OpenGL frame to screenshots/, as .bmp. */
void OpenGLRenderer_RequestScreenshot(void);
#if SNESRECOMP_STANDARD_REVIEW
/* Allocated top-down RGBA of the complete swapped client; caller frees it. */
unsigned char *OpenGLRenderer_ReadPresented(unsigned *width, unsigned *height);
#endif

#ifdef __cplusplus
}
#endif
