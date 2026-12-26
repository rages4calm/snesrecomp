/* Exercise the same reload used at desktop game startup and launcher return. */
#define _POSIX_C_SOURCE 200809L
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include "keybinds.h"
#include "appimage_path.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/stat.h>
#include <unistd.h>
#endif

int main(void) {
    assert(snesrecomp_path_is_inside("/tmp/.mount_a/usr/bin/Game", "/tmp/.mount_a"));
    assert(snesrecomp_path_is_inside("/tmp/.mount_a/usr/bin/Game", "/tmp/.mount_a/"));
    assert(!snesrecomp_path_is_inside("/tmp/.mount_ab/Game", "/tmp/.mount_a"));
    assert(!snesrecomp_path_is_inside("/home/u/.local/share/game/Game", "/tmp/.mount_a"));
    assert(!snesrecomp_path_is_inside("/tmp/.mount_a", "/tmp/.mount_a"));
    assert(!snesrecomp_path_is_inside("/Game", ""));
#if defined(__linux__)
    char root[] = "/tmp/snes-keybinds-XXXXXX", cwd[4096];
    char user[4096], mount[4096], exe[4096], app[4096], ini[4096], payload_ini[4096];
    const char *old_app = getenv("APPIMAGE");
    char *saved_app = old_app ? strdup(old_app) : NULL;
    const char *old_dir = getenv("APPDIR");
    char *saved_dir = old_dir ? strdup(old_dir) : NULL;
    assert(!unsetenv("APPDIR"));
    assert(getcwd(cwd, sizeof(cwd)) && mkdtemp(root));
    snprintf(user, sizeof(user), "%s/user", root);
    snprintf(mount, sizeof(mount), "%s/mount", root);
    snprintf(exe, sizeof(exe), "%s/mount/Game", root);
    snprintf(app, sizeof(app), "%s/user/Game.AppImage", root);
    snprintf(ini, sizeof(ini), "%s/user/keybinds.ini", root);
    snprintf(payload_ini, sizeof(payload_ini), "%s/mount/keybinds.ini", root);
    assert(!mkdir(user, 0700) && !mkdir(mount, 0700));
    FILE *f = fopen(ini, "w"); assert(f);
    fputs("[player1]\nb = F9\ny = F10\n", f); assert(!fclose(f));
    assert(!setenv("APPIMAGE", app, 1) && !chdir(root));
    keybinds_init(exe);
    assert(keybinds_get()->p1.b == SDL_SCANCODE_F9);
    assert(keybinds_get()->p1.y == SDL_SCANCODE_F10);
    uint8_t keys[512] = {0}; keys[SDL_SCANCODE_F9] = 1;
    assert(keybinds_read_player_runner(keys, 1) == 1);
    keybinds_set_button(1, 1, SDL_SCANCODE_F11);
    keybinds_save();
    keybinds_init(exe);
    assert(keybinds_get()->p1.b == SDL_SCANCODE_F11);
    assert(keybinds_get()->p1.y == SDL_SCANCODE_F10);
    assert(access(payload_ini, F_OK) != 0);

    /* This test's own folder as APPDIR: the program is inside, so the file
     * beside the .AppImage is used, also through a symlink. */
    char self[4096], link[4096];
    ssize_t len = readlink("/proc/self/exe", self, sizeof(self) - 1);
    assert(len > 0); self[len] = '\0'; *strrchr(self, '/') = '\0';
    snprintf(link, sizeof(link), "%s/link", root);
    assert(!symlink(self, link));
    assert(!setenv("APPDIR", self, 1));
    assert(snesrecomp_appimage_path() && !strcmp(snesrecomp_appimage_path(), app));
    assert(!setenv("APPDIR", link, 1));
    assert(snesrecomp_appimage_path() && !strcmp(snesrecomp_appimage_path(), app));
    assert(!unlink(link));

    /* A game installed elsewhere and started from an AppImage's launcher
     * inherits both variables, but keeps its own folder. */
    f = fopen(payload_ini, "w"); assert(f);
    fputs("[player1]\nb = F8\n", f); assert(!fclose(f));
    assert(!setenv("APPDIR", user, 1));
    assert(!snesrecomp_appimage_path());
    keybinds_init(exe);
    assert(keybinds_get()->p1.b == SDL_SCANCODE_F8);
    assert(!unsetenv("APPDIR"));

    /* Ordinary Linux executables still honor the supplied executable path. */
    assert(!unsetenv("APPIMAGE"));
    f = fopen(payload_ini, "w"); assert(f);
    fputs("[player1]\nb = F12\n", f); assert(!fclose(f));
    keybinds_init(exe);
    assert(keybinds_get()->p1.b == SDL_SCANCODE_F12);
    if (saved_app) { assert(!setenv("APPIMAGE", saved_app, 1)); free(saved_app); }
    if (saved_dir) { assert(!setenv("APPDIR", saved_dir, 1)); free(saved_dir); }
    assert(!chdir(cwd));
    assert(!unlink(ini) && !unlink(payload_ini));
    assert(!rmdir(user) && !rmdir(mount) && !rmdir(root));
    puts("AppImage keyboard startup, reload and persistence passed");
#else
    puts("AppImage keyboard paths apply only on Linux");
#endif
    return 0;
}
