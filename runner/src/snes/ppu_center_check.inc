/* Centre check (ppu.h, PpuCenterCheckEnable). Part of ppu.c: it draws the line
 * again from a private copy of the PPU with every widescreen setting off. */

extern int snes_frame_counter;

enum { kCenterOther = 5, kCenterLayers = 6, kCenterRows = 241,
       kCenterStride = (kPpuXPixels + kPpuLineBorder * 2) * 2 };

typedef struct CenterRun { int first, last, lines, x0, x1; } CenterRun;
static struct {
  bool on;
  int log_left;
  int frame, last_line;
  Ppu *copy;
  uint32_t *rows; /* one junk surface: pixels, hi-res dots and captures */
  CenterRun run[2][kCenterLayers]; /* this frame: [moved][layer] */
  PpuCenterCheckStats stats;
} s_center;
static const char *const kCenterNames[kCenterLayers] = {
    "BG1", "BG2", "BG3", "BG4", "OBJ", "mix"};

static void CenterFlush(void) {
  for (int moved = 0; moved < 2; moved++)
    for (int l = 0; l < kCenterLayers; l++) {
      CenterRun *r = &s_center.run[moved][l];
      if (!r->lines) continue;
      if (moved) s_center.stats.movedFrames[l]++;
      else s_center.stats.wrongFrames[l]++;
      if (!moved && s_center.log_left > 0) {
        s_center.log_left--;
        fprintf(stderr, "[ws_center] frame %d: %s differs on %d lines (%d-%d), x %d-%d\n",
                s_center.frame, kCenterNames[l], r->lines, r->first, r->last,
                r->x0, r->x1);
      }
      memset(r, 0, sizeof(*r));
    }
}

static void CenterSummary(void) {
  if (!s_center.on) return;
  CenterFlush();
  const PpuCenterCheckStats *st = &s_center.stats;
  fprintf(stderr, "[ws_center] %llu wide lines, %llu differ;",
          (unsigned long long)st->lines, (unsigned long long)st->differ);
  for (int l = 0; l < kCenterLayers; l++)
    fprintf(stderr, " %s %llu/%llu", kCenterNames[l],
            (unsigned long long)st->wrongFrames[l],
            (unsigned long long)st->movedFrames[l]);
  fprintf(stderr, " frames wrong/moved\n");
}

void PpuCenterCheckEnable(bool on) {
  memset(&s_center.stats, 0, sizeof(s_center.stats));
  memset(s_center.run, 0, sizeof(s_center.run));
  s_center.frame = -1;
  s_center.last_line = 0;
  if (on && !s_center.copy) {
    s_center.copy = (Ppu *)calloc(1, sizeof(Ppu));
    s_center.rows = (uint32_t *)calloc((size_t)kCenterRows * kCenterStride, 4);
    if (!s_center.copy || !s_center.rows) {
      free(s_center.copy);
      free(s_center.rows);
      s_center.copy = NULL;
      s_center.rows = NULL;
      on = false;
    }
  }
  s_center.on = on;
}

void PpuGetCenterCheckStats(PpuCenterCheckStats *out) {
  CenterFlush();
  *out = s_center.stats;
}

static void CenterInitFromEnv(void) {
  /* SNESRECOMP_WS_CENTER=1: check every wide line's middle 256 columns against the same line drawn at 4:3 (ppu.h, PpuCenterCheckEnable); a summary is printed at exit. */
  const char *on = getenv("SNESRECOMP_WS_CENTER");
  if (!on || !*on || !strcmp(on, "0")) return;
  /* SNESRECOMP_WS_CENTER_LOG=<n>: max [ws_center] lines to print, one per frame and layer that differs (default 50). Needs SNESRECOMP_WS_CENTER. */
  const char *n = getenv("SNESRECOMP_WS_CENTER_LOG");
  s_center.log_left = n ? atoi(n) : 50;
  PpuCenterCheckEnable(true);
  atexit(CenterSummary);
}

/* A setting on this line is there to move the layer's middle columns. */
static bool CenterMoves(const Ppu *ppu, int layer, int y) {
  if ((ppu->wsWindowScaleLayers | ppu->wsWindowOpenLayers) & (1u << layer))
    return true;
  if (layer == 4)
    return ppu->wsHudOamHeight && (ppu->wsHudOamSlots || ppu->wsHudOamSlots2);
  if (layer > 4) return false;
  if (layer == 2 && y < (ppu->wsHudSplitHeight & 0x7f)) return true;
  for (int slot = 0; slot < kPpuWsAnchorBands; slot++)
    if (y >= ppu->wsAnchorY0[slot][layer] && y < ppu->wsAnchorY1[slot][layer] &&
        ppu->wsAnchorLeftEnd[slot][layer])
      return true;
  return PpuWidescreenLayerElasticBandAt(ppu, (unsigned)layer, y) >= 0 ||
         PpuWidescreenLayerStretchBandActive(ppu, (unsigned)layer, y) ||
         (ppu->widescreenLineEnhancer &&
          (ppu->wsViewportInsetL[layer] | ppu->wsViewportInsetR[layer]));
}

/* The line from a copy of ppu, wide or as the console draws it; layer -1 draws
 * the whole picture, others one layer of one screen without colour maths. */
static const uint32_t *CenterDraw(const Ppu *ppu, int line, bool wide,
                                  int layer, int screen) {
  Ppu *c = s_center.copy;
  memcpy(c, ppu, offsetof(Ppu, vram));
  c->renderVram = PpuRenderVram(ppu);
  c->hdFrame = NULL;
  c->hdCapture = NULL;
  c->renderBuffer = (uint8_t *)s_center.rows;
  c->renderPitch = kCenterStride * 4;
  if (c->hiresBuffer) {
    c->hiresBuffer = c->renderBuffer;
    c->hiresPitch = c->renderPitch;
  }
  for (int i = 0; i < kPpuOverlaySource_Count; i++)
    if (c->overlayRenderBuffer[i]) {
      c->overlayRenderBuffer[i] = c->renderBuffer;
      c->overlayRenderPitch[i] = c->renderPitch;
    }
  if (!wide) {
    PpuSetExtraSpace(c, 0);
    c->wsHudSplitHeight = c->wsHudOamHeight = 0;
    c->wsHudOamSlots = c->wsHudOamSlots2 = 0;
    c->wsBg3WidenY = c->wsLayerWidenMask = 0;
  }
  if (layer >= 0) {
    c->screenEnabled[0] = (uint8_t)(1u << layer);
    c->screenWindowed[0] = ppu->screenWindowed[screen];
    c->screenEnabled[1] = 0;
    c->cgadsub = 0;
    c->cgwsel &= 1; /* direct colour */
  }
  const bool shadow = s_detached_ws_shadow;
  s_detached_ws_shadow = wide;
  PpuDrawDetachedLine(c, line);
  s_detached_ws_shadow = shadow;
  return s_center.rows + (size_t)(line - 1) * kCenterStride + c->extraFrameLeft;
}

static void CenterCheckLine(const Ppu *ppu, int line) {
  if (snes_frame_counter != s_center.frame || line < s_center.last_line) {
    CenterFlush();
    s_center.frame = snes_frame_counter;
  }
  s_center.last_line = line;
  s_center.stats.lines++;
  const uint32_t *wide = (const uint32_t *)(ppu->renderBuffer +
      (size_t)(line - 1) * ppu->renderPitch) + ppu->extraFrameLeft;
  const uint32_t *native = CenterDraw(ppu, line, false, -1, 0);
  if (!memcmp(wide, native, kPpuXPixels * 4)) return;
  s_center.stats.differ++;
  bool differs[kPpuXPixels], blamed = false;
  for (int x = 0; x < kPpuXPixels; x++) differs[x] = wide[x] != native[x];
  for (int layer = 0; layer <= kCenterOther; layer++) {
    int x0 = kPpuXPixels, x1 = -1;
    if (layer == kCenterOther) {
      if (blamed) break;
      for (int x = 0; x < kPpuXPixels; x++)
        if (differs[x]) { if (x < x0) x0 = x; x1 = x; }
    } else {
      for (int screen = 0; screen < 2; screen++) {
        if (!IS_SCREEN_ENABLED(ppu, screen, layer)) continue;
        uint32_t w[kPpuXPixels];
        memcpy(w, CenterDraw(ppu, line, true, layer, screen), sizeof(w));
        const uint32_t *n = CenterDraw(ppu, line, false, layer, screen);
        for (int x = 0; x < kPpuXPixels; x++)
          if (differs[x] && w[x] != n[x]) { if (x < x0) x0 = x; if (x > x1) x1 = x; }
      }
    }
    if (x1 < 0) continue;
    blamed = true;
    CenterRun *r = &s_center.run[CenterMoves(ppu, layer, line)][layer];
    if (!r->lines) *r = (CenterRun){line, line, 0, x0, x1};
    r->lines++;
    if (line > r->last) r->last = line;
    if (line < r->first) r->first = line;
    if (x0 < r->x0) r->x0 = x0;
    if (x1 > r->x1) r->x1 = x1;
  }
}
