#ifndef SNESRECOMP_SRAM_AUTOSAVE_H
#define SNESRECOMP_SRAM_AUTOSAVE_H

/* Writes the battery save soon after the game changed it, so a crash, a killed
 * process or a power cut costs at most the last second and not the session
 * (docs/LAUNCHER_DESIGN.md, "When the battery save is written").
 *
 * All calls are from the main thread. The file itself is written on a worker,
 * so a slow disk does not cost a frame. */

/* Start watching, after the save was read. */
void SnesHostSramAutosaveStart(void);
/* Once per finished frame. `allowed` is asked only when a write is due. */
void SnesHostSramAutosaveFrame(int (*allowed)(void));
/* Wait for a write in progress and stop watching. The final write at exit is
 * the caller's, as before. */
void SnesHostSramAutosaveStop(void);

#endif
