#include "beam_frame_driver.h"
#include "cpu_state.h"
#include "common_rtl.h"
#include "snes/saveload.h"
#include "snes/ppu.h"
#include "tas_session.h"
#include <string.h>

typedef struct {
  uint32_t magic, size, resume_pc, wai_halted;
} BeamFrameState;
#define BEAM_STATE_MAGIC 0x31534642u /* BFS1 */
#define BEAM_TAS_STATE_MAGIC 0x32534642u /* BFS2; TAS-only whole snapshot */
typedef struct {
  uint32_t vram_writes, oam_writes;
} BeamTasEpochs;
static BeamTasEpochs s_loaded_tas_epochs;
static bool s_loaded_tas_epochs_valid;

static size_t beam_state_header_size(void) {
  return sizeof(BeamFrameState) + (snes_tas_requested() ? sizeof(BeamTasEpochs) : 0);
}

static bool beam_state_valid(const BeamFrameState *s) {
  return s->magic == (snes_tas_requested() ? BEAM_TAS_STATE_MAGIC : BEAM_STATE_MAGIC) &&
      s->size == beam_state_header_size() &&
      s->wai_halted <= 1 && s->resume_pc <= 0xffffffu &&
      (!s->resume_pc || cpu_pc24_resumable(s->resume_pc));
}

const char *snes_beam_frame_driver_state_identity(void) {
  return snes_tas_requested() ? "beam-frame-tas-state-v2" : "beam-frame-state-v1";
}

bool snes_beam_frame_driver_state_preflight(const void *data, size_t size) {
  if (!data || size < 8) return false;
  uint32_t expected_version, version;
  size_t guest = RtlSnapshotGuestSize(&expected_version);
  size_t execution = RtlExecutionStateSize();
  size_t raster = ppu_rasterStateSize();
  size_t header_size = beam_state_header_size();
  size_t extra = header_size + execution + raster;
  memcpy(&version, (const uint8_t *)data + 4, sizeof version);
  if (!guest || guest > SIZE_MAX - extra || version != expected_version ||
      size != guest + extra) return false;
  BeamFrameState state;
  const uint8_t *chunk = (const uint8_t *)data + guest;
  memcpy(&state, chunk, sizeof state);
  return beam_state_valid(&state) &&
      RtlExecutionStateValid(chunk + header_size, execution) &&
      ppu_rasterStateValid(chunk + header_size + execution, raster);
}

void snes_beam_frame_driver_state_save(SaveLoadInfo *sli) {
  const bool tas = snes_tas_requested();
  BeamFrameState state = {tas ? BEAM_TAS_STATE_MAGIC : BEAM_STATE_MAGIC,
                         (uint32_t)beam_state_header_size(), 0, 0};
  bool wai;
  snes_beam_frame_driver_get_position(&state.resume_pc, &wai);
  state.wai_halted = wai;
  sli->func(sli, &state, sizeof state);
  if (tas) {
    /* Raster pictures retain these generation tags, but ordinary device
     * loads intentionally bump a fresh PPU's counters rather than restoring
     * them. Complete TAS checkpoints also carry the live tags so later
     * pictures reproduce the same history after a process continuation.
     * Keep ordinary BFS1 files and their load behavior unchanged. */
    BeamTasEpochs epochs = {g_ppu->vramWriteCount, g_ppu->oamWriteCount};
    sli->func(sli, &epochs, sizeof epochs);
  }
  RtlSaveExecutionState(sli);
  if (!ppu_rasterStateSave(sli)) RtlStateStreamFail(sli);
}

void snes_beam_frame_driver_state_load(SaveLoadInfo *sli, uint32_t version) {
  (void)version;
  BeamFrameState state;
  s_loaded_tas_epochs_valid = false;
  sli->func(sli, &state, sizeof state);
  if (!beam_state_valid(&state)) {
    RtlStateStreamFail(sli);
    return;
  }
  if (snes_tas_requested()) {
    sli->func(sli, &s_loaded_tas_epochs, sizeof s_loaded_tas_epochs);
    s_loaded_tas_epochs_valid = true;
  }
  if (!RtlLoadExecutionState(sli) ||
      !ppu_rasterStateLoad(sli)) {
    RtlStateStreamFail(sli);
    return;
  }
  snes_beam_frame_driver_set_position(state.resume_pc, state.wai_halted != 0);
}

void snes_beam_frame_driver_state_loaded(uint32_t version) {
  (void)version;
  /* Restore the existing full CPU/bridge/APU/MMIO residue after the generic
   * loader's beam reconciliation. Do not maintain a partial second copy. */
  RtlApplyExecutionState();
  if (s_loaded_tas_epochs_valid) {
    g_ppu->vramWriteCount = s_loaded_tas_epochs.vram_writes;
    g_ppu->oamWriteCount = s_loaded_tas_epochs.oam_writes;
    s_loaded_tas_epochs_valid = false;
  }
}
