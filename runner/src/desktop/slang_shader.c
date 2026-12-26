/* slang_shader.c -- see slang_shader.h and docs/SLANG_SHADERS.md. */
#include "slang_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes_osd.h"

#if SNESRECOMP_LIBRASHADER

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
/* The loader header first: it brings <windows.h>, whose APIENTRY the GL
 * loader then reuses instead of redefining. Only the OpenGL runtime is
 * enabled; nothing here needs a Vulkan or Direct3D header. */
#define LIBRA_RUNTIME_OPENGL
#include "librashader_ld.h"

#include "gl_core_3_1.h"
#include "sdl_compat.h"
#include "snes_settings_menu.h"

#ifdef _WIN32
static const char kLibName[] = "librashader.dll";
#elif defined(__APPLE__)
static const char kLibName[] = "librashader.dylib";
#else
static const char kLibName[] = "librashader.so";
#endif

enum { kMaxParams = 384 };

static libra_instance_t g_lib;
static int g_lib_state;            /* 0 untried, 1 loaded, <0 failed */
static SnesSlangStatus g_lib_status;
static SnesSlangStatus g_status = kSnesSlang_Ok;

/* One filter chain and everything that belongs to it, so two can exist: the
 * live one the settings rows edit, and a baseline the presenter's split
 * preview keeps from when a menu opened (opengl.c). */
struct SnesSlangChain {
  libra_gl_filter_chain_t chain;
  char preset_key[1024];           /* the path as configured: the override key */
  size_t frame_count;
  GLuint tin, tout, fbo_read, fbo_draw;
  int tin_w, tin_h, tout_w, tout_h;
  SnesSlangParam params[kMaxParams];
  unsigned char param_dirty[kMaxParams];
  int param_count;
  int param_sel;
  int any_dirty;
};

static SnesSlangChain *g_live;     /* NULL: no slang preset runs */

static SnesSlangOverrides g_overrides;
static int g_overrides_loaded;

/* ---- library ----------------------------------------------------------- */

static void *GetProc(const char *name) {
#if SNESRECOMP_SDL3
  SDL_FunctionPointer f = SDL_GL_GetProcAddress(name);
  void *p;
  memcpy(&p, &f, sizeof(p));
  return p;
#else
  return SDL_GL_GetProcAddress(name);
#endif
}
static const void *GlLoader(const char *name) { return GetProc(name); }

static _LIBRASHADER_IMPL_HANDLE OpenLib(const char *path) {
#ifdef _WIN32
  wchar_t wide[1024];
  if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, (int)(sizeof(wide) / sizeof(wide[0]))))
    return NULL;
  return LoadLibraryW(wide);
#else
  return dlopen(path, RTLD_LAZY | RTLD_LOCAL);
#endif
}

static void CloseLib(_LIBRASHADER_IMPL_HANDLE h) {
#ifdef _WIN32
  FreeLibrary(h);
#else
  dlclose(h);
#endif
}

/* librashader_load_instance() only searches the platform's default path for
 * the bare file name, which on Linux and macOS never includes the game's own
 * folder. The same assignment macros, over a handle we opened: the env
 * override, then beside the executable, then the system search path. */
static int LoadLibrashader(void) {
  if (g_lib_state) return g_lib_state > 0;
  g_lib = __librashader_make_null_instance();
  g_lib_state = -1;
  g_lib_status = kSnesSlang_LibMissing;

  char candidates[4][1024];
  int n = 0;
  const char *env = getenv("SNESRECOMP_LIBRASHADER");
  if (env && *env) snprintf(candidates[n++], sizeof(candidates[0]), "%s", env);
#if SNESRECOMP_SDL3
  const char *base = SDL_GetBasePath();
#else
  char *base = SDL_GetBasePath();
#endif
  if (base) snprintf(candidates[n++], sizeof(candidates[0]), "%s%s", base, kLibName);
#if !SNESRECOMP_SDL3
  SDL_free(base);
#endif
  snprintf(candidates[n++], sizeof(candidates[0]), "%s", kLibName);
#if !defined(_WIN32) && !defined(__APPLE__)
  /* Distribution packages install the SONAME (ABI 2) without the dev link. */
  snprintf(candidates[n++], sizeof(candidates[0]), "%s.%d", kLibName, LIBRASHADER_CURRENT_ABI);
#endif

  for (int i = 0; i < n; i++) {
    _LIBRASHADER_IMPL_HANDLE h = OpenLib(candidates[i]);
    if (!h) continue;
    libra_instance_t inst = __librashader_make_null_instance();
    _LIBRASHADER_ASSIGN(h, inst, instance_abi_version);
    _LIBRASHADER_ASSIGN(h, inst, instance_api_version);
    size_t abi = inst.instance_abi_version();
    if (abi != LIBRASHADER_CURRENT_ABI) {
      fprintf(stderr, "slang: %s has C ABI %u, this host needs %u; skipped\n",
              candidates[i], (unsigned)abi, (unsigned)LIBRASHADER_CURRENT_ABI);
      g_lib_status = kSnesSlang_AbiMismatch;
      CloseLib(h);
      continue;
    }
    _LIBRASHADER_ASSIGN(h, inst, error_errno);
    _LIBRASHADER_ASSIGN(h, inst, error_free);
    _LIBRASHADER_ASSIGN(h, inst, error_write);
    _LIBRASHADER_ASSIGN(h, inst, error_free_string);
    _LIBRASHADER_ASSIGN(h, inst, preset_create);
    _LIBRASHADER_ASSIGN(h, inst, preset_free);
    _LIBRASHADER_ASSIGN(h, inst, preset_get_runtime_params);
    _LIBRASHADER_ASSIGN(h, inst, preset_free_runtime_params);
    _LIBRASHADER_ASSIGN(h, inst, gl_filter_chain_create);
    _LIBRASHADER_ASSIGN(h, inst, gl_filter_chain_frame);
    _LIBRASHADER_ASSIGN(h, inst, gl_filter_chain_free);
    _LIBRASHADER_ASSIGN(h, inst, gl_filter_chain_set_param);
    _LIBRASHADER_ASSIGN(h, inst, gl_filter_chain_get_param);
    inst.instance_loaded = true;
    g_lib = inst;
    g_lib_state = 1;
    g_lib_status = kSnesSlang_Ok;
    fprintf(stderr, "slang: loaded %s (C ABI %u, API %u)\n", candidates[i],
            (unsigned)abi, (unsigned)inst.instance_api_version());
    return 1;   /* the handle stays open for the life of the process */
  }
  if (g_lib_status == kSnesSlang_LibMissing)
    fprintf(stderr, "slang: %s not found (beside the executable, in "
            "SNESRECOMP_LIBRASHADER, or on the library path)\n", kLibName);
  return 0;
}

/* The API version every options struct is filled for: ours, or the loaded
 * library's when it is older (API versions only append fields). */
static LIBRASHADER_API_VERSION ApiVersion(void) {
  LIBRASHADER_API_VERSION v = g_lib.instance_api_version();
  return v < LIBRASHADER_CURRENT_VERSION ? v : LIBRASHADER_CURRENT_VERSION;
}

static void ReportError(const char *what, libra_error_t err) {
  char *msg = NULL;
  if (err && g_lib.error_write(err, &msg) == 0 && msg) {
    fprintf(stderr, "slang: %s: %s\n", what, msg);
    g_lib.error_free_string(&msg);
  } else {
    fprintf(stderr, "slang: %s\n", what);
  }
  if (err) g_lib.error_free(&err);
}

static void Fail(SnesSlangStatus status) {
  g_status = status;
  snes_osd_push(SnesSlang_StatusText(status), 5000);
}

/* ---- GL state the presenter relies on ---------------------------------- */

typedef struct {
  GLint read_fbo, draw_fbo, program, vao, array_buffer, active_texture, tex0;
  GLint viewport[4], unpack_alignment, unpack_row_length;
  GLboolean scissor, blend, srgb, depth, cull;
} SavedGl;

static void SaveGl(SavedGl *s) {
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s->read_fbo);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s->draw_fbo);
  glGetIntegerv(GL_CURRENT_PROGRAM, &s->program);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s->vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s->array_buffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &s->active_texture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &s->tex0);
  glGetIntegerv(GL_VIEWPORT, s->viewport);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &s->unpack_alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &s->unpack_row_length);
  s->scissor = glIsEnabled(GL_SCISSOR_TEST);
  s->blend = glIsEnabled(GL_BLEND);
  s->srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);
  s->depth = glIsEnabled(GL_DEPTH_TEST);
  s->cull = glIsEnabled(GL_CULL_FACE);
}

static void SetEnabled(GLenum cap, GLboolean on) { if (on) glEnable(cap); else glDisable(cap); }

static void RestoreGl(const SavedGl *s) {
  /* librashader binds sampler objects; the presenter sets filtering on the
   * texture itself, which a bound sampler would silently override. The
   * 3.1 loader has no sampler entry points, so fetch the one we need. */
  static void (GL_APIENTRY *bind_sampler)(GLuint, GLuint);
  static int looked_up;
  if (!looked_up) {
    looked_up = 1;
    void *p = GetProc("glBindSampler");
    memcpy(&bind_sampler, &p, sizeof(p));
  }
  if (bind_sampler)
    for (GLuint unit = 0; unit < 16; unit++) bind_sampler(unit, 0);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)s->read_fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s->draw_fbo);
  glUseProgram((GLuint)s->program);
  glBindVertexArray((GLuint)s->vao);
  glBindBuffer(GL_ARRAY_BUFFER, (GLuint)s->array_buffer);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, (GLuint)s->tex0);
  glActiveTexture((GLenum)s->active_texture);
  glViewport(s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3]);
  glPixelStorei(GL_UNPACK_ALIGNMENT, s->unpack_alignment);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, s->unpack_row_length);
  SetEnabled(GL_SCISSOR_TEST, s->scissor);
  SetEnabled(GL_BLEND, s->blend);
  SetEnabled(GL_FRAMEBUFFER_SRGB, s->srgb);
  SetEnabled(GL_DEPTH_TEST, s->depth);
  SetEnabled(GL_CULL_FACE, s->cull);
}

/* ---- parameters and their saved overrides ------------------------------ */

static const char *OverridesPath(void) {
  const char *env = getenv("SNESRECOMP_SLANG_PARAMS_FILE");
  return env && *env ? env : "slang_params.txt";
}

static void LoadOverrides(void) {
  if (g_overrides_loaded) return;
  g_overrides_loaded = 1;
  SnesSlangOverrides_Clear(&g_overrides);
  FILE *f = fopen(OverridesPath(), "rb");
  if (!f) return;
  char *buf = (char *)malloc(256 * 1024);
  if (buf) {
    size_t n = fread(buf, 1, 256 * 1024 - 1, f);
    buf[n] = 0;
    SnesSlangOverrides_Parse(&g_overrides, buf);
    free(buf);
  }
  fclose(f);
}

static void SaveOverrides(void) {
  size_t cap = (size_t)kSnesSlangMaxOverrides * 340 + 256;
  char *buf = (char *)malloc(cap);
  if (!buf) return;
  size_t n = SnesSlangOverrides_Write(&g_overrides, buf, cap);
  FILE *f = fopen(OverridesPath(), "wb");
  if (f) { fwrite(buf, 1, n, f); fclose(f); }
  free(buf);
}

static int FindParam(const SnesSlangChain *c, const char *name) {
  for (int i = 0; i < c->param_count; i++)
    if (!strcmp(c->params[i].name, name)) return i;
  return -1;
}

static void SetParamValue(SnesSlangChain *c, int i, float v) {
  SnesSlangParam *p = &c->params[i];
  if (v < p->minimum) v = p->minimum;
  if (v > p->maximum) v = p->maximum;
  p->value = v;
  c->param_dirty[i] = 1;
  c->any_dirty = 1;
}

static void ApplyEnvParam(void *ud, const char *name, float value) {
  SnesSlangChain *c = (SnesSlangChain *)ud;
  int i = FindParam(c, name);
  if (i >= 0) SetParamValue(c, i, value);
  else fprintf(stderr, "slang: SNESRECOMP_SLANG_PARAMS: preset has no parameter '%s'\n", name);
}

static void CollectParams(SnesSlangChain *c, libra_shader_preset_t *preset) {
  c->param_count = 0;
  c->param_sel = 0;
  libra_preset_param_list_t list;
  memset(&list, 0, sizeof(list));
  libra_error_t err = g_lib.preset_get_runtime_params(preset, &list);
  if (err) { ReportError("reading the preset's parameters", err); return; }
  for (uint64_t i = 0; i < list.length && c->param_count < kMaxParams; i++) {
    const libra_preset_param_t *src = &list.parameters[i];
    if (!src->name) continue;
    SnesSlangParam *p = &c->params[c->param_count++];
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", src->name);
    snprintf(p->desc, sizeof(p->desc), "%s", src->description ? src->description : "");
    p->initial = p->value = src->initial;
    p->minimum = src->minimum;
    p->maximum = src->maximum;
    p->step = src->step;
  }
  if (list.length > (uint64_t)kMaxParams)
    fprintf(stderr, "slang: preset has %llu parameters; the menu shows the first %d\n",
            (unsigned long long)list.length, kMaxParams);
  g_lib.preset_free_runtime_params(list);
}

/* The preset file may set a parameter itself; that value, not the shader's
 * #pragma default, is the baseline an override is measured against. */
static void SeedParamsFromChain(SnesSlangChain *c) {
  memset(c->param_dirty, 0, sizeof(c->param_dirty));
  c->any_dirty = 0;
  for (int i = 0; i < c->param_count; i++) {
    float v;
    libra_error_t err = g_lib.gl_filter_chain_get_param(&c->chain, c->params[i].name, &v);
    if (!err) c->params[i].initial = c->params[i].value = v;
    else g_lib.error_free(&err);
  }
  LoadOverrides();
  for (int i = 0; i < c->param_count; i++) {
    float v;
    if (SnesSlangOverrides_Get(&g_overrides, c->preset_key, c->params[i].name, &v))
      SetParamValue(c, i, v);
  }
  SnesSlang_ParseParamList(getenv("SNESRECOMP_SLANG_PARAMS"), ApplyEnvParam, c);
}

static void FlushParams(SnesSlangChain *c) {
  if (!c->any_dirty || !c->chain) return;
  c->any_dirty = 0;
  for (int i = 0; i < c->param_count; i++) {
    if (!c->param_dirty[i]) continue;
    c->param_dirty[i] = 0;
    libra_error_t err = g_lib.gl_filter_chain_set_param(&c->chain, c->params[i].name, c->params[i].value);
    if (err) ReportError(c->params[i].name, err);
  }
}

/* ---- presenter side ---------------------------------------------------- */

static char *ResolvePresetPath(const char *path) {
  /* Bundled-style paths resolve beside the executable, like .glslp ones. */
  if (!strncmp(path, "assets/shaders/", 15)) {
#if SNESRECOMP_SDL3
    const char *base = SDL_GetBasePath();
#else
    char *base = SDL_GetBasePath();
#endif
    char *full = NULL;
    if (base) {
      size_t size = strlen(base) + strlen(path) + 1;
      full = (char *)malloc(size);
      if (full) {
        snprintf(full, size, "%s%s", base, path);
        FILE *probe = fopen(full, "rb");
        if (probe) fclose(probe);
        else { free(full); full = NULL; }
      }
    }
#if !SNESRECOMP_SDL3
    SDL_free(base);
#endif
    if (full) return full;
  }
  size_t size = strlen(path) + 1;
  char *copy = (char *)malloc(size);
  if (copy) memcpy(copy, path, size);
  return copy;
}

static void DeleteTargets(SnesSlangChain *c) {
  if (c->tin) glDeleteTextures(1, &c->tin);
  if (c->tout) glDeleteTextures(1, &c->tout);
  if (c->fbo_read) glDeleteFramebuffers(1, &c->fbo_read);
  if (c->fbo_draw) glDeleteFramebuffers(1, &c->fbo_draw);
  c->tin = c->tout = c->fbo_read = c->fbo_draw = 0;
  c->tin_w = c->tin_h = c->tout_w = c->tout_h = 0;
}

/* The libra chain and the GL targets go; the struct stays (a chain that
 * failed a frame keeps its slot until its owner frees it). */
static void ReleaseChain(SnesSlangChain *c) {
  if (c->chain) {
    libra_error_t err = g_lib.gl_filter_chain_free(&c->chain);
    if (err) ReportError("freeing the filter chain", err);
    c->chain = NULL;
  }
  DeleteTargets(c);
  c->param_count = 0;
  c->param_sel = 0;
  c->any_dirty = 0;
  c->preset_key[0] = 0;
}

void SnesSlang_FreeChain(SnesSlangChain *c) {
  if (!c) return;
  ReleaseChain(c);
  free(c);
}

void SnesSlang_Unload(void) {
  SnesSlangChain *c = g_live;
  g_live = NULL;
  SnesSlang_FreeChain(c);
}

SnesSlangChain *SnesSlang_Detach(void) {
  SnesSlangChain *c = g_live;
  g_live = NULL;
  return c;
}

void SnesSlang_Attach(SnesSlangChain *c) {
  if (c == g_live) return;
  SnesSlang_Unload();
  if (c && !c->chain) { SnesSlang_FreeChain(c); c = NULL; }
  g_live = c;
  if (c) g_status = kSnesSlang_Ok;
}

int SnesSlang_ChainUsable(const SnesSlangChain *c) { return c && c->chain != NULL; }

int SnesSlang_Load(const char *path) {
  SnesSlang_Unload();
  if (!path || !*path) return 0;
  if (!LoadLibrashader()) { Fail(g_lib_status); return 0; }
  SnesSlangChain *c = (SnesSlangChain *)calloc(1, sizeof(*c));
  if (!c) { Fail(kSnesSlang_ChainFailed); return 0; }

  char *resolved = ResolvePresetPath(path);
  if (!resolved) { free(c); Fail(kSnesSlang_PresetFailed); return 0; }
  libra_shader_preset_t preset = NULL;
  libra_error_t err = g_lib.preset_create(resolved, &preset);
  if (err || !preset) {
    char what[1200];
    snprintf(what, sizeof(what), "reading %s", resolved);
    ReportError(what, err);
    free(resolved);
    free(c);
    Fail(kSnesSlang_PresetFailed);
    return 0;
  }
  CollectParams(c, &preset);

  filter_chain_gl_opt_t opt;
  memset(&opt, 0, sizeof(opt));
  opt.version = ApiVersion();
  opt.glsl_version = 330;   /* the presenter asks for 4.0, accepts 3.3 */
  opt.use_dsa = false;      /* needs 4.5; also keeps the on-disk cache off */
  opt.force_no_mipmaps = false;
  opt.disable_cache = true; /* write nothing outside the game's folders */

  SavedGl saved;
  SaveGl(&saved);
  err = g_lib.gl_filter_chain_create(&preset, GlLoader, &opt, &c->chain);
  RestoreGl(&saved);
  if (preset) g_lib.preset_free(&preset);   /* create consumes it on success */
  if (err || !c->chain) {
    char what[1200];
    snprintf(what, sizeof(what), "compiling %s", resolved);
    ReportError(what, err);
    free(resolved);
    free(c);
    Fail(kSnesSlang_ChainFailed);
    return 0;
  }
  fprintf(stderr, "slang: %s ready, %d parameters\n", resolved, c->param_count);
  free(resolved);
  snprintf(c->preset_key, sizeof(c->preset_key), "%s", path);
  c->frame_count = 0;
  g_status = kSnesSlang_Ok;
  SeedParamsFromChain(c);
  g_live = c;
  return 1;
}

int SnesSlang_Active(void) { return g_live != NULL && g_live->chain != NULL; }
SnesSlangStatus SnesSlang_LastStatus(void) { return g_status; }

static void EnsureTexture(GLuint *tex, int *cur_w, int *cur_h, int w, int h) {
  if (*tex && *cur_w == w && *cur_h == h) return;
  if (!*tex) glGenTextures(1, tex);
  glBindTexture(GL_TEXTURE_2D, *tex);
  /* librashader samples with mipmap filters: a texture that claims more
   * levels than it has samples black. */
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  *cur_w = w;
  *cur_h = h;
}

/* Runs chain `c` on the source into c->tout (vw x vh, GL bottom-left
 * origin). 1 on success, GL state then as SaveGl found it except for the
 * bindings the caller's blit sets up; 0 on failure, state restored and the
 * chain released (the live one is unloaded and the OSD says why). */
static int RunChain(SnesSlangChain *c, unsigned src_texture, int src_w, int src_h,
                    int vw, int vh, SavedGl *saved) {
  SaveGl(saved);
  glDisable(GL_SCISSOR_TEST);
  glActiveTexture(GL_TEXTURE0);
  if (!c->fbo_read) glGenFramebuffers(1, &c->fbo_read);
  if (!c->fbo_draw) glGenFramebuffers(1, &c->fbo_draw);
  EnsureTexture(&c->tin, &c->tin_w, &c->tin_h, src_w, src_h);
  EnsureTexture(&c->tout, &c->tout_w, &c->tout_h, vw, vh);

  /* The presenter uploads the top row first; GL (and every slang shader)
   * expects the bottom row at t = 0. Flip once, at source resolution, so
   * shaders with a vertical sense (scanline phase, masks, curvature
   * corners) see the picture the right way up. */
  glBindFramebuffer(GL_READ_FRAMEBUFFER, c->fbo_read);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src_texture, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, c->fbo_draw);
  glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->tin, 0);
  glBlitFramebuffer(0, 0, src_w, src_h, 0, src_h, src_w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);

  FlushParams(c);

  libra_image_gl_t in = { c->tin, GL_RGBA8, (uint32_t)src_w, (uint32_t)src_h };
  libra_image_gl_t out = { c->tout, GL_RGBA8, (uint32_t)vw, (uint32_t)vh };
  frame_gl_opt_t fo;
  memset(&fo, 0, sizeof(fo));
  fo.version = ApiVersion();
  fo.clear_history = c->frame_count == 0;
  fo.frame_direction = 1;   /* the host never plays frames backwards */
  fo.rotation = 0;
  fo.total_subframes = 1;
  fo.current_subframe = 1;
  fo.aspect_ratio = 0.0f;   /* inferred from the source */
  fo.frames_per_second = 60.0f;
  fo.brightness_nits = 200.0f;
  libra_error_t err = g_lib.gl_filter_chain_frame(&c->chain, c->frame_count, in, out,
                                                  NULL, NULL, &fo);
  c->frame_count++;
  if (err) {
    ReportError("drawing a frame; slang preset dropped", err);
    RestoreGl(saved);
    if (c == g_live) {
      SnesSlang_Unload();
      Fail(kSnesSlang_FrameFailed);
    } else {
      ReleaseChain(c);
    }
    return 0;
  }
  return 1;
}

int SnesSlang_Render(unsigned src_texture, int src_w, int src_h,
                     int vx, int vy, int vw, int vh) {
  if (!g_live || !g_live->chain || !src_texture || src_w <= 0 || src_h <= 0 || vw <= 0 || vh <= 0)
    return 0;
  SnesSlangChain *c = g_live;
  SavedGl saved;
  if (!RunChain(c, src_texture, src_w, src_h, vw, vh, &saved)) return 0;

  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, c->fbo_read);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->tout, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)saved.draw_fbo);
  glBlitFramebuffer(0, 0, vw, vh, vx, vy, vx + vw, vy + vh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  /* Detach the presenter's texture so the FBO holds no reference to it. */
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
  RestoreGl(&saved);
  return 1;
}

unsigned SnesSlang_RenderToTexture(SnesSlangChain *c, unsigned src_texture,
                                   int src_w, int src_h, int out_w, int out_h) {
  if (!c) c = g_live;
  if (!c || !c->chain || !src_texture || src_w <= 0 || src_h <= 0 || out_w <= 0 || out_h <= 0)
    return 0;
  SavedGl saved;
  if (!RunChain(c, src_texture, src_w, src_h, out_w, out_h, &saved)) return 0;
  RestoreGl(&saved);
  return c->tout;
}

/* ---- settings rows ----------------------------------------------------- */

static void Upper(const char *src, char *out, size_t cap) {
  size_t k = 0;
  for (; src[k] && k + 1 < cap; k++) {
    char c = src[k];
    out[k] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
  }
  out[k] = 0;
}

/* The rows edit the live chain; a detached baseline keeps its own values. */
static int LiveHasParams(void) { return g_live && g_live->chain && g_live->param_count > 0; }

static int RowsDimmed(void *ud) { (void)ud; return !LiveHasParams(); }

static int ParamSelGet(void *ud) { (void)ud; return g_live ? g_live->param_sel : 0; }
static void ParamSelSet(void *ud, int v) {
  (void)ud;
  if (!g_live) return;
  if (v >= g_live->param_count) v = g_live->param_count - 1;
  if (v < 0) v = 0;
  g_live->param_sel = v;
}
static void ParamSelText(void *ud, int v, char *out, size_t cap) {
  (void)ud; (void)v;
  if (!SnesSlang_Active()) { snprintf(out, cap, "NO SLANG PRESET"); return; }
  if (!g_live->param_count) { snprintf(out, cap, "NONE"); return; }
  const SnesSlangParam *p = &g_live->params[g_live->param_sel];
  char label[128];
  snprintf(label, sizeof(label), "%d/%d %s", g_live->param_sel + 1, g_live->param_count,
           p->desc[0] ? p->desc : p->name);
  Upper(label, out, cap);
}

static int ParamValueGet(void *ud) {
  (void)ud;
  if (!LiveHasParams()) return 0;
  const SnesSlangParam *p = &g_live->params[g_live->param_sel];
  return SnesSlangParam_ToIndex(p, p->value);
}
static void ParamValueSet(void *ud, int v) {
  (void)ud;
  if (!LiveHasParams()) return;
  SnesSlangChain *c = g_live;
  SnesSlangParam *p = &c->params[c->param_sel];
  float value = SnesSlangParam_FromIndex(p, v);
  if (value == p->value) return;
  SetParamValue(c, c->param_sel, value);
  LoadOverrides();
  if (!SnesSlangOverrides_Set(&g_overrides, c->preset_key, p->name, p->value, p->initial))
    fprintf(stderr, "slang: %s is full; %s not saved\n", OverridesPath(), p->name);
  SaveOverrides();
}
static void ParamValueText(void *ud, int v, char *out, size_t cap) {
  (void)ud; (void)v;
  if (!LiveHasParams()) { snprintf(out, cap, "-"); return; }
  const SnesSlangParam *p = &g_live->params[g_live->param_sel];
  char value[32];
  SnesSlangParam_FormatValue(p->value, value, sizeof(value));
  if (p->value != p->initial) {
    char dflt[32];
    SnesSlangParam_FormatValue(p->initial, dflt, sizeof(dflt));
    snprintf(out, cap, "%s (PRESET %s)", value, dflt);
  } else {
    snprintf(out, cap, "%s", value);
  }
}

void SnesSlang_RegisterSettings(void) {
  SnesSettingItem it;
  memset(&it, 0, sizeof(it));
  it.kind = kSnesSetting_Range; it.label = "SLANG PARAMETER"; it.indent = 1;
  it.get = ParamSelGet; it.set = ParamSelSet; it.value_text = ParamSelText;
  it.min = 0; it.max = kMaxParams - 1; it.step = 1; it.dimmed = RowsDimmed;
  it.help = "PICKS ONE SETTING OF THE RUNNING SLANG PRESET; THE ROW BELOW CHANGES IT.";
  snes_settings_menu_add(&it);
  memset(&it, 0, sizeof(it));
  it.kind = kSnesSetting_Range; it.label = "SLANG VALUE"; it.indent = 1;
  it.get = ParamValueGet; it.set = ParamValueSet; it.value_text = ParamValueText;
  it.min = 0; it.max = 100000; it.step = 1; it.dimmed = RowsDimmed;
  it.help = "SHOWS AT ONCE. KEPT PER PRESET IN SLANG_PARAMS.TXT.";
  snes_settings_menu_add(&it);
}

#else  /* !SNESRECOMP_LIBRASHADER */

/* Built without librashader: a .slangp choice says so and the presenter
 * draws the plain picture. */
static SnesSlangStatus g_status = kSnesSlang_Ok;

int SnesSlang_Load(const char *path) {
  if (!path || !*path) return 0;
  g_status = kSnesSlang_NotBuilt;
  fprintf(stderr, "slang: %s needs a build with SNESRECOMP_LIBRASHADER=ON\n", path);
  snes_osd_push(SnesSlang_StatusText(g_status), 5000);
  return 0;
}
void SnesSlang_Unload(void) {}
int SnesSlang_Active(void) { return 0; }
SnesSlangStatus SnesSlang_LastStatus(void) { return g_status; }
int SnesSlang_Render(unsigned src_texture, int src_w, int src_h,
                     int vx, int vy, int vw, int vh) {
  (void)src_texture; (void)src_w; (void)src_h; (void)vx; (void)vy; (void)vw; (void)vh;
  return 0;
}
void SnesSlang_RegisterSettings(void) {}
SnesSlangChain *SnesSlang_Detach(void) { return NULL; }
void SnesSlang_Attach(SnesSlangChain *c) { (void)c; }
void SnesSlang_FreeChain(SnesSlangChain *c) { (void)c; }
int SnesSlang_ChainUsable(const SnesSlangChain *c) { (void)c; return 0; }
unsigned SnesSlang_RenderToTexture(SnesSlangChain *c, unsigned src_texture,
                                   int src_w, int src_h, int out_w, int out_h) {
  (void)c; (void)src_texture; (void)src_w; (void)src_h; (void)out_w; (void)out_h;
  return 0;
}

#endif  /* SNESRECOMP_LIBRASHADER */
