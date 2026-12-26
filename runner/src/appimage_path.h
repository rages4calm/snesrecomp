/*
 * appimage_path.h: is this program really the one inside $APPIMAGE?
 *
 * Header-only, so keybinds.c and host_paths.c agree without a link dependency.
 * On Linux, define _GNU_SOURCE before the first system header (readlink,
 * realpath).
 */
#pragma once

#include <stdlib.h>
#include <string.h>

/* 1 when the absolute path `path` lies inside the folder `dir`. */
static inline int snesrecomp_path_is_inside(const char *path, const char *dir) {
    size_t n = strlen(dir);
    while (n && dir[n - 1] == '/') n--;
    return n && !strncmp(path, dir, n) && path[n] == '/';
}

#if defined(__linux__)
#include <unistd.h>

/* The user-visible .AppImage file this program runs from, or NULL. Every
 * program an AppImage starts inherits APPIMAGE, including a game installed
 * elsewhere, so it only counts when the executable lies under $APPDIR, the
 * AppImage's mount or extraction folder. Without APPDIR it is trusted. */
static inline const char *snesrecomp_appimage_path(void) {
    /* The user-visible .AppImage file: config.ini, keybinds.ini, rom.cfg and
     * saves go beside it. Ignored when APPDIR is set and the running program
     * is not inside that folder. */
    const char *appimage = getenv("APPIMAGE");
    /* The folder the AppImage runtime mounted or extracted. Decides whether
     * APPIMAGE describes the running program. */
    const char *appdir = getenv("APPDIR");
    if (!appimage || !*appimage) return NULL;
    if (!appdir || !*appdir) return appimage;
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return appimage;
    exe[n] = '\0';
    /* /proc/self/exe has no symlinks left in it; APPDIR may. */
    char *real = realpath(appdir, NULL);
    int inside = snesrecomp_path_is_inside(exe, real ? real : appdir);
    free(real);
    return inside ? appimage : NULL;
}
#endif
