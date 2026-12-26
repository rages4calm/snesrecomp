/* See gles_present.h and docs/ANDROID_SHADERS.md. */
#include "gles_present.h"

#include <GLES3/gl3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"
#include "glsl_shader.h"

#if SNESRECOMP_SDL3
#define DeleteGlContext SDL_GL_DestroyContext
#else
#define DeleteGlContext SDL_GL_DeleteContext
#endif

static SDL_Window *s_window;
static SDL_GLContext s_context;
static GlslShader *s_shader;
static GLuint s_program, s_vao, s_vbo;
static GlTextureWithSize s_frame, s_blur, s_overlay;

/* What SDL's own renderer asks for. It re-creates the window when the
 * attributes say anything else, so they are only changed around our context. */
static void SetVersionAttributes(int major) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
}

static GLuint Compile(GLenum type, const char *source) {
  GLint ok = 0;
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok) return shader;
  glDeleteShader(shader);
  return 0;
}

/* The plain picture, the blurred borders and the layer over the preset. */
static bool BuildPlain(void) {
  static const char kVertex[] =
      "#version 300 es\n"
      "layout(location = 0) in vec2 corner;\n"
      "out vec2 uv;\n"
      "void main() {\n"
      "  uv = vec2(corner.x, 1.0 - corner.y);\n"
      "  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
  static const char kFragment[] =
      "#version 300 es\n"
      "precision highp float;\n"
      "uniform sampler2D picture;\n"
      "in vec2 uv;\n"
      "out vec4 color;\n"
      "void main() { color = texture(picture, uv); }\n";
  static const GLfloat kCorners[] = { 0, 0, 1, 0, 0, 1, 1, 1 };
  GLint ok = 0;
  GLuint vs = Compile(GL_VERTEX_SHADER, kVertex), fs = Compile(GL_FRAGMENT_SHADER, kFragment);
  if (vs && fs) {
    s_program = glCreateProgram();
    glAttachShader(s_program, vs);
    glAttachShader(s_program, fs);
    glLinkProgram(s_program);
    glGetProgramiv(s_program, GL_LINK_STATUS, &ok);
  }
  glDeleteShader(vs);
  glDeleteShader(fs);
  if (!ok) return false;
  glGenVertexArrays(1, &s_vao);
  glGenBuffers(1, &s_vbo);
  glBindVertexArray(s_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s_vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kCorners), kCorners, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);
  return true;
}

/* ES has no BGRA upload: the bytes go up as they are and the sampler puts the
 * channels right. SNES frames carry a zero alpha byte, so it reads as one. */
static void Upload(GlTextureWithSize *t, const uint32_t *pixels, int w, int h, bool alpha) {
  glActiveTexture(GL_TEXTURE0);
  if (!t->gl_texture) {
    glGenTextures(1, &t->gl_texture);
    t->width = t->height = 0;
    glBindTexture(GL_TEXTURE_2D, t->gl_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, alpha ? GL_ALPHA : GL_ONE);
  }
  glBindTexture(GL_TEXTURE_2D, t->gl_texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  if (t->width == w && t->height == h) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  } else {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    t->width = (uint16)w;
    t->height = (uint16)h;
  }
}

static void DrawPlain(const GlTextureWithSize *t, bool linear) {
  const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t->gl_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glUseProgram(s_program);
  glBindVertexArray(s_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glBindVertexArray(0);
  glUseProgram(0);
}

bool SnesGlesPresent_Active(void) { return s_context != NULL; }
bool SnesGlesPresent_ShaderLoaded(void) { return s_shader != NULL; }

bool SnesGlesPresent_SetShader(const char *preset) {
  if (!s_context) return false;
  SDL_GL_MakeCurrent(s_window, s_context);
  if (s_shader) GlslShader_Destroy(s_shader);
  s_shader = NULL;
  if (!preset || !preset[0]) return true;
  for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; i++) {}
  s_shader = GlslShader_CreateFromFile(preset);
  if (!s_shader) return false;
  /* Drivers finish a compile at the first draw; have that now, not in play. */
  int w = 0, h = 0;
  snesrecomp_sdl_get_drawable_size(s_window, &w, &h);
  GlslShader_Warm(s_shader, w, h);
  const GLenum error = glGetError();
  if (error == GL_NO_ERROR) return true;
  fprintf(stderr, "[gles] '%s' does not run on this device (GL error 0x%x)\n", preset, error);
  GlslShader_Destroy(s_shader);
  s_shader = NULL;
  return false;
}

bool SnesGlesPresent_Open(SDL_Window *window, const char *preset) {
  if (s_context) return SnesGlesPresent_SetShader(preset);
  SDL_GLContext before = SDL_GL_GetCurrentContext();
  SetVersionAttributes(3);
  s_window = window;
  s_context = SDL_GL_CreateContext(window);
  SetVersionAttributes(2);
  const char *why = NULL;
  if (!s_context) {
    why = SDL_GetError();
  } else {
    GLint major = 0;
    SDL_GL_MakeCurrent(window, s_context);
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    if (major < 3) why = "the context is older than OpenGL ES 3";
    else if (!BuildPlain()) why = "the plain program does not build";
    else if (!SnesGlesPresent_SetShader(preset)) why = "the preset does not build";
  }
  if (!why) {
    fprintf(stderr, "[gles] '%s' on %s, %s\n", preset, (const char *)glGetString(GL_RENDERER),
            (const char *)glGetString(GL_VERSION));
    return true;
  }
  fprintf(stderr, "[gles] no picture filter: %s\n", why);
  SnesGlesPresent_Close();
  if (before) SDL_GL_MakeCurrent(window, before);
  return false;
}

void SnesGlesPresent_ContextLost(void) {
  /* The objects went with the context. GL ignores deletes of names it does
   * not know, so the shader can still free its own memory the usual way. */
  if (!s_context) return;
  SDL_GLContext context = s_context;
  if (s_shader) GlslShader_Destroy(s_shader);
  s_context = NULL;
  s_shader = NULL;
  s_program = s_vao = s_vbo = 0;
  memset(&s_frame, 0, sizeof(s_frame));
  memset(&s_blur, 0, sizeof(s_blur));
  memset(&s_overlay, 0, sizeof(s_overlay));
  /* SDL puts a context of its own in place of a lost one; nothing owns it. */
  SDL_GLContext stand_in = SDL_GL_GetCurrentContext();
  if (stand_in) SDL_GL_MakeCurrent(s_window, NULL);
  if (stand_in && stand_in != context) DeleteGlContext(stand_in);
  DeleteGlContext(context);
}

void SnesGlesPresent_Close(void) {
  if (!s_context) return;
  SDL_GL_MakeCurrent(s_window, s_context);
  if (s_shader) GlslShader_Destroy(s_shader);
  s_shader = NULL;
  SDL_GL_MakeCurrent(s_window, NULL);
  SnesGlesPresent_ContextLost();     /* the context takes the rest with it */
}

void SnesGlesPresent_SetSwapInterval(int interval) {
  if (!s_context) return;
  SDL_GL_MakeCurrent(s_window, s_context);
  SDL_GL_SetSwapInterval(interval);
}

int SnesGlesPresent_SwapInterval(void) {
  if (!s_context) return -2;
#if SNESRECOMP_SDL3
  int interval = 0;
  return SDL_GL_GetSwapInterval(&interval) ? interval : -2;
#else
  return SDL_GL_GetSwapInterval();
#endif
}

void SnesGlesPresent_Draw(const SnesGlesFrame *f) {
  if (!s_context || !f->pixels || f->w <= 0 || f->h <= 0 || f->view_w <= 0 || f->view_h <= 0) return;
  const int y = f->out_h - (f->y + f->view_h);     /* GL counts from the bottom */
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDisable(GL_BLEND);
  glViewport(0, 0, f->out_w, f->out_h);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  if (f->blur) {
    Upload(&s_blur, f->blur, f->blur_w, f->blur_h, false);
    DrawPlain(&s_blur, true);
  }
  Upload(&s_frame, f->pixels, f->w, f->h, false);
  if (s_shader) {
    GlslShader_Render(s_shader, &s_frame, f->x, y, f->view_w, f->view_h);
  } else {
    glViewport(f->x, y, f->view_w, f->view_h);
    DrawPlain(&s_frame, f->linear);
  }
  if (f->overlay) {
    Upload(&s_overlay, f->overlay, f->overlay_w, f->overlay_h, true);
    glViewport(f->x, y, f->view_w, f->view_h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    DrawPlain(&s_overlay, false);
    glDisable(GL_BLEND);
  }
}

bool SnesGlesPresent_Read(uint32_t *rgba, int w, int h) {
  if (!s_context || w <= 0 || h <= 0) return false;
  uint32_t *row = malloc((size_t)w * 4);
  if (!row) return false;
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  for (int y = 0; y < h / 2; y++) {
    uint32_t *a = rgba + (size_t)y * w, *b = rgba + (size_t)(h - 1 - y) * w;
    memcpy(row, a, (size_t)w * 4);
    memcpy(a, b, (size_t)w * 4);
    memcpy(b, row, (size_t)w * 4);
  }
  free(row);
  return glGetError() == GL_NO_ERROR;
}

void SnesGlesPresent_Swap(void) {
  if (s_context) SDL_GL_SwapWindow(s_window);
}
