#ifndef SNES_PROBLEM_REPORT_H
#define SNES_PROBLEM_REPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Problem reports (docs/PROBLEM_REPORTS.md): one zip a player can send, that
 * opens on another computer at the moment something went wrong.
 *
 *   report.txt / report.json   the note, game, version, system, where
 *   picture.png                what was on screen
 *   state.sav                  a save state of the moment
 *   before.sav, inputs.txt     15 to 30 seconds earlier, and every button
 *                              since, in --input-script form
 *   clip/f000.png ...          the last 3 seconds, every second frame
 *   settings.txt               config.ini without names, paths and tokens
 *   log.txt                    the host's log without folders and user name
 *   game/...                   whatever the title adds
 *
 * Never the ROM. The states do hold game memory, so a report is something to
 * send to the port's author, not to post.
 *
 * While on it keeps the pictures (at most SNES_REPORT_CLIP_BYTES) and two
 * states in memory. Nothing reaches the disk before the player asks. No SDL
 * here; the desktop host does the wiring.
 */

#define SNES_REPORT_NOTE_MAX   400
#define SNES_REPORT_KEEP       10                 /* newest zips kept */
#define SNES_REPORT_CLIP_BYTES (24u << 20)
#define SNES_REPORT_SEGMENT    900                /* frames between states */
#define SNES_REPORT_SEATS      4

/* Off frees everything that was kept. */
void snes_report_enable(int on);
int  snes_report_enabled(void);

/* Right before each real guest frame (never a speculated one), with the
 * buttons that frame gets, one runner pad word per seat. */
void snes_report_note_input(const uint16_t pads[SNES_REPORT_SEATS]);
/* The machine changed in a way the buttons do not explain (a reset, frames
 * nobody noted): the replay starts again from here. State loads and rewinds
 * are noticed without it. */
void snes_report_break(void);
/* After each real frame that drew a picture: XRGB, `w` pixels a row. */
void snes_report_note_frame(const uint32_t *pixels, int w, int h);

typedef struct SnesReport SnesReport;

/* For a title's own additions, from SnesReportRequest.extra: a file under
 * game/ in the zip. Text is cleaned like the log. 1 on success. */
int snes_report_add_file(SnesReport *r, const char *name, const void *data, size_t size);
int snes_report_add_text(SnesReport *r, const char *name, const char *text);

typedef struct SnesReportRequest {
    const char *dir;            /* folder for the zip, made if missing */
    const char *game, *version;
    const char *system;         /* "Windows x64", "Android arm64", ... */
    const char *note;           /* UTF-8, may be empty */
    const uint32_t *picture;    /* XRGB; NULL: the last noted frame */
    int picture_w, picture_h;
    const char *settings_path;  /* config.ini, or NULL */
    const char *log_text;       /* or NULL */
    uint32_t frame;
    void (*extra)(SnesReport *r);
} SnesReportRequest;

/* Writes <dir>/report-<game>-<date>-<time>.zip and removes the oldest
 * beyond SNES_REPORT_KEEP. Returns 1 and the path in `out`, or 0. A partly
 * written file is never left under that name. */
int snes_report_write(const SnesReportRequest *req, char *out, size_t cap);

void snes_report_make_dir(const char *dir);

/* Exposed for tests. Both return malloc'd text (NULL: out of memory). */
char *snes_report_clean_settings(const char *ini);
char *snes_report_clean_text(const char *text);

#ifdef __cplusplus
}
#endif

#endif
