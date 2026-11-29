#ifndef SNES_APU_TIMING_H
#define SNES_APU_TIMING_H
/* Startup host policy, fixed identically for all peers before guest execution.
 * This selects a source timing contract, not an in-game clock adjustment.
 * BSNES087 refers to the original SMP/CPU backend vendored in BizHawk2.6.1;
 * it does not claim complete emulator, DSP, hardware or movie accuracy. */
typedef enum RtlApuTimingProfile {
  RTL_APU_TIMING_DEFAULT = 0,
  RTL_APU_TIMING_BSNES_087 = 1
} RtlApuTimingProfile;
#endif
