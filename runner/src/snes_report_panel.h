#ifndef SNES_REPORT_PANEL_H
#define SNES_REPORT_PANEL_H

#include <stddef.h>
#include "snes_overlay_panel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The "Report a problem" panel (docs/PROBLEM_REPORTS.md): a note typed on a
 * keyboard, or picked letter by letter with a pad, mouse or finger, then the
 * answer with the file's name. SDL-free; the host writes the report. */
typedef struct SnesReportPanelHost {
    /* Write the report with this note. 1 and the file's path, or 0. */
    int (*save)(const char *note, char *path, size_t cap);
    /* Show the finished file: its folder on a computer, the share sheet on a
     * phone. NULL: no such button. */
    void (*show)(const char *path);
    const char *show_label;
    /* Bring up the phone's own keyboard. NULL: no such button. */
    void (*keyboard)(void);
    const char *send_to;     /* "Send it to ..."; NULL: the port's author */
    const char *note;        /* the page's last sentence; NULL: send it privately */
} SnesReportPanelHost;

/* Registers the panel and returns its id (snes_overlay_panel_open), or -1. */
int snes_report_panel_register(const SnesReportPanelHost *host);
/* The note so far (tests). */
const char *snes_report_panel_note(void);

#ifdef __cplusplus
}
#endif

#endif
