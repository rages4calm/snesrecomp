#include "snes_savestate_menu.h"
#include "common_rtl.h"
#include "desktop/sdl_compat.h"
#include "snes_overlay_draw.h"
#include <assert.h>
#include "netplay/snes_netplay.h"

static int value = 7;
static char toast[96];
static int online, save_fails;

int snes_netplay_active(void) { return online; }
int snes_netplay_is_host(void) { return 1; }
int snes_netplay_menu_ready(void) { return 1; }
int snes_netplay_menu_paused(void) { return 0; }
int snes_netplay_menu_open(void) { return 1; }
int snes_netplay_menu_save(int slot) { assert(slot < SNES_SAVESTATE_SLOTS); return 1; }
int snes_netplay_menu_load(int slot) { assert(slot < SNES_SAVESTATE_SLOTS); return 1; }
int snes_netplay_menu_close(void) { return 1; }
void snes_netplay_menu_cursor(int slot) { if (online) assert(slot < SNES_SAVESTATE_SLOTS); }

void RtlEnsureSaveDir(void) {}
void RtlSaveSlotPath(int slot, char *out, size_t cap) {
    snprintf(out, cap, "menu-test-%d.sav", slot);
}
bool RtlSaveSnapshot(const char *path) {
    if (save_fails) return false;
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(&value, sizeof(value), 1, f) == 1;
    fclose(f);
    return ok;
}
void RtlNoteStateLoadSource(int source) { (void)source; }
bool RtlLoadSnapshot(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(&value, sizeof(value), 1, f) == 1;
    fclose(f);
    return ok;
}
void snes_osd_push(const char *text, int ms) {
    (void)ms; snprintf(toast, sizeof(toast), "%s", text);
}
void snes_osd_push_slot_saved(int slot) { snprintf(toast, sizeof(toast), "saved %d", slot); }
void snes_osd_push_slot_loaded(int slot) { snprintf(toast, sizeof(toast), "loaded %d", slot); }
void snes_osd_push_slot_empty(int slot) { snprintf(toast, sizeof(toast), "empty %d", slot); }

static void open_menu(void) {
    snes_savestate_menu_poll_open(0);
    assert(snes_savestate_menu_poll_open((1u << 2) | (1u << 11)));
    snes_savestate_menu_poll_nav(0, 1);
}

/* The panel's status line shows exactly `text`: the same pixels, nothing after it. */
static int footer_says(const char *text) {
    static uint32_t want[512 * 448];
    const uint32_t *panel; int w, h;
    assert(snes_savestate_menu_overlay_image(&panel, &w, &h) && w == 512 && h == 448);
    memset(want, 0, sizeof(want));
    snes_ovl_draw_text(want, w, h, 20, 436, text, 0xFFFFD24Du, 1);
    for (int i = 436 * w; i < 444 * w; ++i)
        if ((panel[i] == 0xFFFFD24Du) != (want[i] == 0xFFFFD24Du)) return 0;
    return 1;
}

/* The status line counts slots as the rows above it do: "SLOT 01" is index 0. */
static void test_status_names_the_row(void) {
    char path[96], thumb[128], text[48];
    for (int slot = 0; slot < SNES_SAVESTATE_SLOTS; ++slot) {
        RtlSaveSlotPath(slot, path, sizeof(path));
        snprintf(thumb, sizeof(thumb), "%s.thumb", path);
        open_menu();
        while (snes_savestate_menu_selected() != slot)
            snes_savestate_menu_handle_nav_key(SDLK_DOWN, 0);
        snes_savestate_menu_poll_nav(1u << 9, 30);
        snprintf(text, sizeof(text), "SAVED SLOT %02d", slot + 1);
        if (!footer_says(text)) {
            char other[48];
            snprintf(other, sizeof(other), "SAVED SLOT %02d", slot + 2);
            printf("row SLOT %02d: expected \"%s\", the panel says %s\n", slot + 1, text,
                   footer_says(other) ? other : "something else");
            exit(1);
        }
        remove(path);
        snes_savestate_menu_poll_nav(0, 31);
        snes_savestate_menu_poll_nav(1u << 8, 32);
        snprintf(text, sizeof(text), "SLOT %02d IS EMPTY", slot + 1);
        assert(footer_says(text));
        snes_savestate_menu_netplay_status("SLOT %02d: HOST COPY RECEIVED", slot);
        snprintf(text, sizeof(text), "SLOT %02d: HOST COPY RECEIVED", slot + 1);
        assert(footer_says(text));
        snes_savestate_menu_handle_key(SDLK_1, 0);
        snes_savestate_menu_close();
        remove(thumb);
    }
}

/* States a player already has in any numbered slot show up, load and can be
 * saved over, with a pad alone and with the footer's keys alone. */
static void test_every_slot(void) {
    char path[96], thumb[128];
    for (int keys = 0; keys < 2; ++keys) {
        for (int slot = 0; slot < SNES_SAVESTATE_SLOTS; ++slot) {
            value = 100 + slot;
            RtlSaveSlotPath(slot, path, sizeof(path));
            assert(RtlSaveSnapshot(path));
        }
        for (int slot = 0; slot < SNES_SAVESTATE_SLOTS; ++slot) {
            for (int save = 0; save < 2; ++save) {
                open_menu();
                const int from = snes_savestate_menu_selected();
                for (int i = 0; i < (slot - from + SNES_SAVESTATE_SLOTS + 1) %
                                    (SNES_SAVESTATE_SLOTS + 1); ++i) {
                    if (keys) snes_savestate_menu_handle_nav_key(SDLK_DOWN, 0);
                    else {
                        snes_savestate_menu_poll_nav(1u << 5, 20);
                        snes_savestate_menu_poll_nav(0, 21);
                    }
                }
                assert(snes_savestate_menu_selected() == slot);
                value = 200 + slot;
                if (keys) snes_savestate_menu_handle_nav_key(save ? SDLK_s : SDLK_x, 0);
                else snes_savestate_menu_poll_nav(save ? 1u << 9 : 1u << 8, 22);
                if (!save) assert(!snes_savestate_menu_is_open() && value == 100 + slot);
                else {
                    int stored = 0;
                    RtlSaveSlotPath(slot, path, sizeof(path));
                    FILE *f = fopen(path, "rb");
                    assert(f && fread(&stored, sizeof(stored), 1, f) == 1);
                    fclose(f);
                    assert(stored == 200 + slot);
                    snes_savestate_menu_close();
                }
            }
        }
    }
    /* The number row jumps to each slot: 1-9, 0, - and =. */
    const int row[SNES_SAVESTATE_SLOTS] = { SDLK_1, SDLK_2, SDLK_3, SDLK_4, SDLK_5, SDLK_6,
        SDLK_7, SDLK_8, SDLK_9, SDLK_0, SDLK_MINUS, SDLK_EQUALS };
    open_menu();
    for (int slot = 0; slot < SNES_SAVESTATE_SLOTS; ++slot) {
        snes_savestate_menu_handle_key(row[slot], 0);
        assert(snes_savestate_menu_selected() == slot);
    }
    snes_savestate_menu_handle_key(SDLK_1, 0);
    snes_savestate_menu_close();
    for (int slot = 0; slot < SNES_SAVESTATE_SLOTS; ++slot) {
        RtlSaveSlotPath(slot, path, sizeof(path));
        snprintf(thumb, sizeof(thumb), "%s.thumb", path);
        remove(path); remove(thumb);
    }
    value = 7;
}

/* A state in a slot above the quick one, saved with a key the player once
 * typed into config.ini, is listed after it. Empty ones are not, and netplay
 * keeps its twelve. */
static void test_slot_above_the_quick_one(void) {
    char path[96];
    value = 55;
    RtlSaveSlotPath(16, path, sizeof(path));
    assert(RtlSaveSnapshot(path));
    open_menu();
    snes_savestate_menu_handle_key(SDLK_q, 0);
    snes_savestate_menu_handle_nav_key(SDLK_DOWN, 0);
    assert(snes_savestate_menu_selected() == 16);
    snes_savestate_menu_handle_nav_key(SDLK_DOWN, 0);
    assert(snes_savestate_menu_selected() == 0);
    snes_savestate_menu_handle_nav_key(SDLK_UP, 0);
    assert(snes_savestate_menu_selected() == 16);
    const uint32_t *pixels; int w, h;
    assert(snes_savestate_menu_overlay_image(&pixels, &w, &h));
    value = 7;
    snes_savestate_menu_poll_nav(1u << 8, 2);
    assert(value == 55 && !snes_savestate_menu_is_open());
    online = 1;
    open_menu();
    assert(snes_savestate_menu_selected() == 0);
    snes_savestate_menu_poll_nav(1u << 4, 3);
    assert(snes_savestate_menu_selected() == SNES_SAVESTATE_SLOTS - 1);
    snes_savestate_menu_handle_key(SDLK_1, 0);
    snes_savestate_menu_close();
    online = 0;
    remove(path);
    value = 7;
}

/* Shortcuts outside the menu say how it went, and tell the host whether the
 * machine may have changed. */
static void test_shortcuts(void) {
    enum { kSlot = 5 };
    char path[96], thumb[128];
    RtlSaveSlotPath(kSlot, path, sizeof(path));
    snprintf(thumb, sizeof(thumb), "%s.thumb", path);
    remove(path);
    value = 31;
    assert(snes_savestate_menu_shortcut_load(kSlot) == 0);
    assert(!strcmp(toast, "empty 5") && value == 31);
    assert(snes_savestate_menu_shortcut_save(kSlot) == 1 && !strcmp(toast, "saved 5"));
    value = 32;
    assert(snes_savestate_menu_shortcut_load(kSlot) == 1);
    assert(!strcmp(toast, "loaded 5") && value == 31);
    FILE *f = fopen(path, "wb"); assert(f);      /* a damaged file */
    fputc(1, f); fclose(f);
    assert(snes_savestate_menu_shortcut_load(kSlot) == -1);
    assert(!strcmp(toast, "Slot 06 load failed"));
    assert(snes_savestate_menu_shortcut_save(-1) == 0);
    save_fails = 1;
    assert(snes_savestate_menu_shortcut_save(kSlot) == 0);
    assert(!strcmp(toast, "Slot 06 save failed"));
    assert(snes_savestate_menu_shortcut_save(SNES_SAVESTATE_QUICK_SLOT) == 0);
    assert(!strcmp(toast, "Quick slot save failed"));
    save_fails = 0;
    /* Scripts and automatic saves stay silent. */
    toast[0] = 0;
    assert(snes_savestate_menu_write_slot(kSlot) && !toast[0]);
    assert(!snes_savestate_menu_is_open());
    remove(path); remove(thumb);
    value = 7;
}

int main(void) {
    test_shortcuts();
    test_status_names_the_row();
    test_every_slot();
    test_slot_above_the_quick_one();
    int x, y, w, h;
    snes_savestate_menu_viewport(1920, 1080, &x, &y, &w, &h);
    assert(x == 240 && y == 0 && w == 1440 && h == 1080);
    snes_savestate_menu_viewport(2520, 1080, &x, &y, &w, &h);
    assert(x == 540 && y == 0 && w == 1440 && h == 1080);
    snes_savestate_menu_viewport(800, 600, &x, &y, &w, &h);
    assert(x == 0 && y == 0 && w == 800 && h == 600);
    snes_savestate_menu_viewport(900, 1200, &x, &y, &w, &h);
    assert(x == 0 && y == 262 && w == 900 && h == 675);

    open_menu();
    snes_savestate_menu_handle_key(SDLK_q, 0);
    assert(snes_savestate_menu_selected() == SNES_SAVESTATE_QUICK_SLOT);
    snes_savestate_menu_poll_nav(1u << 8, 2);
    assert(snes_savestate_menu_is_open());
    assert(strcmp(toast, "Quick slot is empty") == 0);
    snes_savestate_menu_poll_nav(0, 3);
    snes_savestate_menu_handle_key(SDLK_1, 0);
    snes_savestate_menu_poll_nav(1u << 9, 4);
    snes_savestate_menu_close();

    uint32_t picture[16];
    for (int i = 0; i < 16; ++i) picture[i] = 0xff112233;
    snes_savestate_menu_note_frame(picture, 4, 4);
    char path[96];
    value = 42;
    RtlSaveSlotPath(SNES_SAVESTATE_QUICK_SLOT, path, sizeof(path));
    assert(RtlSaveSnapshot(path));
    snes_savestate_menu_note_slot_saved(SNES_SAVESTATE_QUICK_SLOT);
    char thumb[128]; snprintf(thumb, sizeof(thumb), "%s.thumb", path);
    FILE *f = fopen(thumb, "rb"); assert(f); fclose(f);
    open_menu();
    snes_savestate_menu_handle_key(SDLK_q, 0);
    value = 99;
    snes_savestate_menu_poll_nav(1u << 8, 5);
    assert(!snes_savestate_menu_is_open() && value == 42);
    assert(strcmp(toast, "Quick state loaded") == 0);
    open_menu();
    snes_savestate_menu_handle_key(SDLK_1, 0);
    snes_savestate_menu_poll_nav(1u << 8, 6);
    assert(value == 7); /* quick save did not overwrite numbered slot 01 */
    assert(!snes_savestate_menu_is_open());
    online = 1;
    open_menu();
    snes_savestate_menu_handle_key(SDLK_EQUALS, 0);
    assert(snes_savestate_menu_selected() == 11);
    snes_savestate_menu_poll_nav(1u << 5, 10);
    assert(snes_savestate_menu_selected() == 0); /* original network slot range */
    snes_savestate_menu_handle_key(SDLK_q, 0);
    assert(snes_savestate_menu_selected() == 0);
    assert(!snes_savestate_menu_netplay_write_slot(SNES_SAVESTATE_QUICK_SLOT));
    snes_savestate_menu_close();
    remove(path); remove(thumb); remove("menu-test-0.sav");
    puts("Save browser: centered aspect, quick slot, thumbnail and numbered isolation passed");
    return 0;
}
