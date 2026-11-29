#include "tas_session.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAS_PATH_MAX 2048
#define TAS_MAX_CUTS 100000u
static struct {
  bool active, failed, finished, field_edge;
  uint32_t requested, completed, interval, count;
  uint32_t *cuts;
  char directory[TAS_PATH_MAX];
  SnesTasSave save;
} s_tas;

bool snes_tas_requested(void) {
  const char *p = getenv("SNESRECOMP_TAS_DIR");
  return p && *p;
}
bool snes_tas_failed(void) { return s_tas.failed; }

/* SNESRECOMP_TAS_INPUT_BOUNDARY: host-frame (default) or vblank-edge. Parsed
 * before the session begins so the host can refuse an unknown mode early. */
int snes_tas_input_boundary(void) {
  const char *m = getenv("SNESRECOMP_TAS_INPUT_BOUNDARY");
  if (!m || !*m || !strcmp(m, "host-frame")) return SNES_TAS_INPUT_HOST_FRAME;
  if (!strcmp(m, "vblank-edge")) return SNES_TAS_INPUT_VBLANK_EDGE;
  return -1;
}
bool snes_tas_field_edge_input(void) { return snes_tas_active() && s_tas.field_edge; }
bool snes_tas_active(void) {
  return s_tas.active && !s_tas.failed && !s_tas.finished;
}
uint16_t snes_tas_pad_policy(uint16_t buttons) {
  if (!snes_tas_active()) {
    if ((buttons & 0x30u) == 0x30u) buttons ^= 0x30u;
    if ((buttons & 0xc0u) == 0xc0u) buttons ^= 0xc0u;
  }
  return (uint16_t)(buttons & 0x0fffu);
}

static bool fail(const char *reason) {
  fprintf(stderr, "[tas] %s\n", reason);
  s_tas.failed = true;
  return false;
}

static bool snapshot(uint32_t frame) {
  if (s_tas.count && s_tas.cuts[s_tas.count - 1] == frame) return true;
  if (s_tas.count == TAS_MAX_CUTS) return fail("checkpoint count exceeds bound");
  char path[TAS_PATH_MAX];
  if (snprintf(path, sizeof path, "%s/checkpoint_%09u.sav", s_tas.directory, frame)
      >= (int)sizeof path) return fail("checkpoint path too long");
  /* Reserve before invoking a writer which normally opens with wb. Existing
   * evidence must never be overwritten. This directory is owned by one run. */
  FILE *reservation = fopen(path, "wbx");
  if (!reservation) return fail("checkpoint already exists or cannot be created");
  if (fclose(reservation)) return fail("cannot close checkpoint reservation");
  if (!s_tas.save(path)) return fail("complete machine snapshot was refused or failed");
  s_tas.cuts[s_tas.count++] = frame;
  return true;
}

bool snes_tas_begin(uint32_t requested_frames, SnesTasSave save) {
  if (!snes_tas_requested()) return true;
  if (s_tas.active || s_tas.finished) return fail("session already started");
  s_tas.active = true;
  s_tas.requested = requested_frames;
  s_tas.save = save;
  const char *directory = getenv("SNESRECOMP_TAS_DIR");
  if (!requested_frames || !save || strlen(directory) >= sizeof s_tas.directory)
    return fail("bounded frame count, snapshot callback and output directory required");
  memcpy(s_tas.directory, directory, strlen(directory) + 1);
  const int boundary = snes_tas_input_boundary();
  if (boundary < 0) return fail("unknown SNESRECOMP_TAS_INPUT_BOUNDARY");
  s_tas.field_edge = boundary == SNES_TAS_INPUT_VBLANK_EDGE;
  const char *every = getenv("SNESRECOMP_TAS_CHECKPOINT_EVERY");
  if (every && *every) {
    char *end;
    errno = 0;
    unsigned long n = strtoul(every, &end, 10);
    if (errno || *end || *every == '-' || n > UINT32_MAX)
      return fail("invalid checkpoint interval");
    s_tas.interval = (uint32_t)n;
  }
  if (s_tas.interval && (uint64_t)requested_frames / s_tas.interval + 2u > TAS_MAX_CUTS)
    return fail("requested checkpoint count exceeds bound");
  s_tas.cuts = calloc(TAS_MAX_CUTS, sizeof *s_tas.cuts);
  if (!s_tas.cuts) return fail("cannot allocate checkpoint index");
  return snapshot(0);
}

bool snes_tas_frame(uint32_t frame) {
  if (!s_tas.active) return !s_tas.failed;
  if (s_tas.failed || frame != s_tas.completed + 1 || frame > s_tas.requested)
    return fail("nonconsecutive or excess completed frame");
  s_tas.completed = frame;
  if (s_tas.interval && frame % s_tas.interval == 0) return snapshot(frame);
  return true;
}

/* A frame completed inside a host frame that covered several fields (an
 * atomic general DMA across vblank edges). Its end state never existed at a
 * host boundary, so it cannot carry a checkpoint. */
bool snes_tas_skip_frame(uint32_t frame) {
  if (!s_tas.active) return !s_tas.failed;
  if (s_tas.failed || frame != s_tas.completed + 1 || frame > s_tas.requested)
    return fail("nonconsecutive or excess completed frame");
  if ((s_tas.interval && frame % s_tas.interval == 0) || frame == s_tas.requested)
    return fail("requested checkpoint falls inside a multi-field host frame");
  s_tas.completed = frame;
  return true;
}

bool snes_tas_finish(uint32_t completed_frames, bool success) {
  if (!s_tas.active) return !s_tas.failed;
  if (s_tas.finished) return fail("session already finalized");
  s_tas.finished = true;
  if (completed_frames != s_tas.completed || completed_frames != s_tas.requested)
    success = false;
  if (success && !s_tas.failed && !snapshot(completed_frames)) success = false;
  success = success && !s_tas.failed;
  char path[TAS_PATH_MAX];
  if (snprintf(path, sizeof path, "%s/tas-session.json", s_tas.directory)
      >= (int)sizeof path) return fail("session report path too long");
  FILE *f = fopen(path, "wbx");
  if (!f) return fail("session report already exists or cannot be created");
  fprintf(f, "{\"schema\":\"snesrecomp tas session v1\",\"completed_frames\":%u,"
          "\"requested_frames\":%u,\"success\":%s,\"input_boundary\":\"%s\","
          "\"checkpoints\":[",
          completed_frames, s_tas.requested, success ? "true" : "false",
          s_tas.field_edge ? "vblank-edge" : "host-frame");
  for (uint32_t i = 0; i < s_tas.count; ++i)
    fprintf(f, "%s{\"frame\":%u,\"path\":\"checkpoint_%09u.sav\"}",
            i ? "," : "", s_tas.cuts[i], s_tas.cuts[i]);
  fputs("]}\n", f);
  bool written = !ferror(f);
  if (fclose(f)) written = false;
  free(s_tas.cuts); s_tas.cuts = NULL;
  if (!written) return fail("session report write failed");
  if (!success) return fail("session did not complete successfully");
  return true;
}
