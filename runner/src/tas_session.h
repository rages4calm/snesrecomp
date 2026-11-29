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
bool snes_tas_begin(uint32_t requested_frames, SnesTasSave save);
bool snes_tas_frame(uint32_t completed_frames);
bool snes_tas_finish(uint32_t completed_frames, bool success);
bool snes_tas_failed(void);

#endif
