/*
 * slang_shader.h -- RetroArch slang presets (.slangp) on the desktop OpenGL
 * presenter, through librashader (SnowflakePowered/librashader).
 *
 * Opt-in twice over:
 *   - at build time, SNESRECOMP_LIBRASHADER=ON compiles the real runtime
 *     (it needs only the vendored MIT headers, never the library);
 *   - at run time, librashader.dll / .so / .dylib is loaded when a .slangp
 *     preset is chosen. Absent library, wrong ABI, a preset that fails to
 *     parse or compile, or a frame that fails: the presenter draws the plain
 *     picture and the OSD says why. No shaders ship with the host.
 *
 * The presenter (opengl.c) owns the GL context and calls Load/Render/Unload
 * on its thread. The settings rows (host_main.c) only edit a parameter
 * table; the values reach the filter chain on the next Render.
 *
 * See docs/SLANG_SHADERS.md.
 */
#ifndef SNESRECOMP_DESKTOP_SLANG_SHADER_H_
#define SNESRECOMP_DESKTOP_SLANG_SHADER_H_

#include "slang_preset.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Builds the filter chain for `path` (the GL context must be current).
 * Returns 1 on success. On failure nothing is loaded, the OSD shows
 * SnesSlang_StatusText(SnesSlang_LastStatus()) and the error is logged. */
int SnesSlang_Load(const char *path);
void SnesSlang_Unload(void);
int SnesSlang_Active(void);
SnesSlangStatus SnesSlang_LastStatus(void);

/* Runs the chain on `src_texture` (src_w x src_h, top row first as the
 * presenter uploads it) and puts the result into the viewport rectangle of
 * the default framebuffer (GL bottom-left origin). GL state the presenter
 * relies on is restored. Returns 1 when it drew; 0 means the caller draws
 * the plain picture (the chain failed this frame and was unloaded). */
int SnesSlang_Render(unsigned src_texture, int src_w, int src_h,
                     int vx, int vy, int vw, int vh);

/* Two rows under SHADER in the in-game settings: which parameter, and its
 * value. Dimmed while no slang preset runs. */
void SnesSlang_RegisterSettings(void);

/* A filter chain with its own targets, frame history and parameter values.
 * The functions above act on the live one; the presenter's split preview
 * (opengl.c, docs/TITLE_UI_HOOKS.md) keeps a second one as its baseline.
 *   Detach: the live chain leaves (NULL if none); no preset then runs and
 *           the settings rows are dimmed until a Load or an Attach.
 *   Attach: `c` becomes the live chain (the current one is freed).
 *   FreeChain: frees a detached chain (NULL is fine).
 *   ChainUsable: `c` still has a working filter chain.
 *   RenderToTexture: runs `c` (NULL: the live chain) on the source like
 *           SnesSlang_Render but skips the final blit; returns the chain's own out_w x out_h output
 *           texture (GL bottom-left origin, valid until the chain's next
 *           frame or its release), or 0 when it failed (the chain is then
 *           released; the live one is unloaded as SnesSlang_Render does).
 * Built without librashader these are no-ops returning NULL / 0. */
typedef struct SnesSlangChain SnesSlangChain;
SnesSlangChain *SnesSlang_Detach(void);
void SnesSlang_Attach(SnesSlangChain *c);
void SnesSlang_FreeChain(SnesSlangChain *c);
int SnesSlang_ChainUsable(const SnesSlangChain *c);
unsigned SnesSlang_RenderToTexture(SnesSlangChain *c, unsigned src_texture,
                                   int src_w, int src_h, int out_w, int out_h);

#ifdef __cplusplus
}
#endif

#endif  /* SNESRECOMP_DESKTOP_SLANG_SHADER_H_ */
