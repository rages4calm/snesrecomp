/* The Android filter presenter (desktop/gles_present.c) on a real OpenGL ES 3
 * context, taking a window over from SDL_Renderer as the host does. Needs a
 * GPU or ANGLE, so it is run by hand: docs/ANDROID_SHADERS.md, "Testing".
 * Built without SNESRECOMP_GLES3_SHADERS it draws the same picture with the
 * same presets on desktop OpenGL 3.3 instead, for a side by side comparison.
 *
 * usage: gles_present_test <folder with assets/shaders> <output folder> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "sdl_compat.h"
#include "types.h"
#if SNESRECOMP_GLES3_SHADERS
#include "gles_present.h"
#else
#include "gl_core_3_1.h"
#include "glsl_shader.h"
#endif

Config g_config;
void NORETURN Die(const char *error) { printf("FAIL %s\n", error); exit(1); }

enum { W = 256, H = 224, OW = 1000, OH = 720, VX = 100, VY = 24, VW = 768, VH = 672 };
static uint32_t frame[W * H], out[OW * OH];
static int failures;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  fflush(stdout);
  if (!ok) failures = 1;
}
#if SNESRECOMP_GLES3_SHADERS
static uint32_t overlay[W * H];
static uint32_t at(int x, int y) { return out[(size_t)y * OW + x] & 0xffffff; }  /* 0xBBGGRR */
#endif

static void save(const char *folder, const char *name) {
  char path[1024];
  snprintf(path, sizeof(path), "%s/%s.ppm", folder, name);
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P6\n%d %d\n255\n", OW, OH);
  for (int i = 0; i < OW * OH; i++) fwrite(&out[i], 1, 3, f);
  fclose(f);
}

/* Colour bars, a one-pixel checkerboard, diagonals and a marked corner, with
 * the zero alpha byte the PPU leaves. */
static void picture(void) {
  static const uint32_t bars[8] = { 0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x404040 };
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      frame[y * W + x] = y < 96 ? bars[x / 32] : y < 160 ? ((x ^ y) & 1 ? 0xe0e0e0 : 0x202020)
          : ((x + y) % 24 < 3 || (x - y + 512) % 24 < 3 ? 0xffc060 : (uint32_t)(x / 2) << 16 | (uint32_t)y << 8 | 0x60);
  for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) frame[y * W + x] = 0xff0000;
}

int main(int argc, char **argv) {
  static const char *const presets[] = { "crt-soft", "lcd-grid", "sharp", "warm-composite", "HQ2x", "HQ3x", "HQ4x", "xBRZ" };
  if (argc < 3) return 2;
  picture();
  SDL_SetMainReady();
  if (!snesrecomp_sdl_init(SDL_INIT_VIDEO)) Die(SDL_GetError());
  char path[1024];
#if SNESRECOMP_GLES3_SHADERS
  SDL_Window *window = snesrecomp_sdl_create_window("test", OW, OH, SDL_WINDOW_HIDDEN);
  if (!window) Die(SDL_GetError());
  SDL_Renderer *renderer = snesrecomp_sdl_create_renderer_named(window, "opengles2", 0);
  if (!renderer) Die(SDL_GetError());
  SDL_RenderClear(renderer);
  SDL_RenderPresent(renderer);

  check(!SnesGlesPresent_Open(window, "no/such/preset.glslp") && !SnesGlesPresent_Active(), "a missing preset is refused");
  SDL_SetRenderDrawColor(renderer, 10, 200, 30, 255);
  SDL_RenderClear(renderer);
  SDL_Surface *back = SDL_RenderReadPixels(renderer, NULL);
  Uint8 r = 0, g = 0, b = 0;
  if (back) SDL_ReadSurfacePixel(back, 5, 5, &r, &g, &b, NULL);
  check(back && r == 10 && g == 200 && b == 30, "SDL's renderer still draws after a refusal");
  SDL_DestroySurface(back);

  snprintf(path, sizeof(path), "%s/assets/shaders/crt-soft.glslp", argv[1]);
  check(SnesGlesPresent_Open(window, path), "the preset opens on an ES 3 context");
  if (!SnesGlesPresent_Active()) return 1;
  SDL_DestroyRenderer(renderer);
  SnesGlesPresent_SetSwapInterval(0);

  SnesGlesFrame f = { .pixels = frame, .w = W, .h = H, .out_w = OW, .out_h = OH, .x = VX, .y = VY, .view_w = VW, .view_h = VH };
  check(SnesGlesPresent_SetShader(NULL) && !SnesGlesPresent_ShaderLoaded(), "no preset");
  SnesGlesPresent_Draw(&f);
  check(SnesGlesPresent_Read(out, OW, OH), "read back");
  int bad = 0;
  for (int y = 0; y < VH; y++)
    for (int x = 0; x < VW; x++) {
      const uint32_t want = frame[y / 3 * W + x / 3];
      bad += at(VX + x, VY + y) != ((want & 0xff) << 16 | (want & 0xff00) | (want >> 16 & 0xff));
    }
  check(bad == 0, "the plain picture is pixel exact, right way up, right colours");
  check(at(2, 2) == 0 && at(OW - 2, OH - 2) == 0, "black outside the picture");
  save(argv[2], "plain");

  static uint32_t blue[4] = { 0x102030, 0x102030, 0x102030, 0x102030 };
  overlay[0] = 0xff00ff00;       /* opaque green; the rest see-through */
  overlay[1] = 0x80000000;       /* half black */
  f.overlay = overlay; f.overlay_w = W; f.overlay_h = H;
  f.blur = blue; f.blur_w = f.blur_h = 2;
  SnesGlesPresent_Draw(&f);
  SnesGlesPresent_Read(out, OW, OH);
  check(at(VX + 1, VY + 1) == 0x00ff00 && (at(VX + 4, VY + 1) & 0xff) - 0x7eu < 3 && at(VX + 7, VY + 1) == 0x0000ff,
        "a layer goes over the picture with its alpha");
  check(at(2, 2) == 0x302010, "the borders are filled when asked");
  f.overlay = f.blur = NULL;

  for (unsigned i = 0; i < sizeof(presets) / sizeof(presets[0]); i++) {
    snprintf(path, sizeof(path), "%s/assets/shaders/%s.glslp", argv[1], presets[i]);
    const bool ok = SnesGlesPresent_SetShader(path);
    check(ok, presets[i]);
    if (!ok) continue;
    for (int n = 0; n < 3; n++) { SnesGlesPresent_Draw(&f); if (n < 2) SnesGlesPresent_Swap(); }
    SnesGlesPresent_Read(out, OW, OH);
    check(at(2, 2) == 0, "  and stays inside the picture");
    save(argv[2], presets[i]);
  }

  SnesGlesPresent_ContextLost();
  check(!SnesGlesPresent_Active() && SnesGlesPresent_Open(window, path), "it opens again after a lost context");
  SnesGlesPresent_Draw(&f);
  static uint32_t first[OW * OH];
  memcpy(first, out, sizeof(out));
  SnesGlesPresent_Read(out, OW, OH);
  check(!memcmp(first, out, sizeof(out)), "and draws the same picture");
  SnesGlesPresent_Close();
  renderer = snesrecomp_sdl_create_renderer_named(window, "opengles2", 0);
  check(renderer && SDL_RenderClear(renderer), "SDL's renderer takes the window back");
#else
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_Window *window = snesrecomp_sdl_create_window("test", OW, OH, SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
  if (!window || !SDL_GL_CreateContext(window) || !ogl_LoadFunctions()) Die(SDL_GetError());
  printf("%s\n", (const char *)glGetString(GL_VERSION));
  /* A target of our own: a hidden window's pixels are not promised. */
  GLuint fbo, target, tex;
  glGenTextures(1, &target);
  glBindTexture(GL_TEXTURE_2D, target);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, OW, OH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
  glGenTextures(1, &tex);
  for (unsigned i = 0; i < sizeof(presets) / sizeof(presets[0]); i++) {
    snprintf(path, sizeof(path), "%s/assets/shaders/%s.glslp", argv[1], presets[i]);
    GlslShader *gs = GlslShader_CreateFromFile(path);
    check(gs != NULL, presets[i]);
    if (!gs) continue;
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame);
    GlTextureWithSize t = { tex, W, H };
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GlslShader_Render(gs, &t, VX, OH - VY - VH, VW, VH);
    for (int y = 0; y < OH; y++) glReadPixels(0, OH - 1 - y, OW, 1, GL_RGBA, GL_UNSIGNED_BYTE, out + y * OW);
    save(argv[2], presets[i]);
    GlslShader_Destroy(gs);
  }
#endif
  SDL_Quit();
  puts(failures ? "FAILED" : "PASSED");
  return failures;
}
