#ifndef SNESRECOMP_TAS_SESSION_H
#define SNESRECOMP_TAS_SESSION_H

#include <stdbool.h>
#include <stdint.h>

/* Optional, headless discovery protocol. Counters are local completed frames;
 * a restored machine's historical clock is deliberately left unchanged.
 * Caller supplies its genuine complete-state writer and retains responsibility
 * for snapshot admission. No foreign state conversion occurs here. */
typedef bool (*SnesTasSave)(const char *path);
bool snes_tas_requested(void);
/* Cached after admission, so ordinary frame/input paths do not inspect env. */
bool snes_tas_active(void);
/* Existing hardware-input policy outside a TAS session; inside one, retain
 * all recorded digital bits, including opposing directions allowed by TAS. */
uint16_t snes_tas_pad_policy(uint16_t buttons);
bool snes_tas_begin(uint32_t requested_frames, SnesTasSave save);
bool snes_tas_frame(uint32_t completed_frames);
/* Completes a frame inside a multi-field host frame; refuses checkpoint frames. */
bool snes_tas_skip_frame(uint32_t frame);
bool snes_tas_finish(uint32_t completed_frames, bool success);
bool snes_tas_failed(void);
enum { SNES_TAS_INPUT_HOST_FRAME = 0, SNES_TAS_INPUT_VBLANK_EDGE = 1 };
/* -1 for an unrecognised SNESRECOMP_TAS_INPUT_BOUNDARY value. */
int snes_tas_input_boundary(void);
/* True in an active session that delivers each next row at the vblank edge. */
bool snes_tas_field_edge_input(void);

#endif
