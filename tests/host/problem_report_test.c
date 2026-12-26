/* The report recorder, its zip and the "Report a problem" panel, without a
 * game: the machine's state is a counter. argv[1]: a folder to write into.
 * tests/v2/test_open_report.py reads the zip it leaves with zipfile. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L   /* setenv */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "problem_report.h"
#include "snes_overlay_draw.h"
#include "snes_report_panel.h"

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

unsigned char g_ram[0x20000];
static unsigned char g_state[5000];
static unsigned long long g_generation;
static int g_can_save = 1;
size_t RtlSaveSnapshotFileBytes(void *d, size_t cap) {
    if (!g_can_save) return 0;
    if (d) { if (cap < sizeof g_state) return 0; memcpy(d, g_state, sizeof g_state); }
    return sizeof g_state;
}
unsigned long long RtlStateGeneration(void) { return g_generation; }

static const char *g_dir;
static char g_last[1200], g_shown[1200];
static void extra(SnesReport *r) {
    CHECK(snes_report_add_text(r, "where.txt", "map 7, read from C:\\Games\\Mine\\map.bin"));
    CHECK(!snes_report_add_text(r, "../up.txt", "no"));
}
static int save(const char *note, char *path, size_t cap) {
    static uint32_t pic[64 * 32];
    for (int i = 0; i < 64 * 32; i++) pic[i] = 0xFF000000u | (uint32_t)i * 77u;
    const SnesReportRequest q = {.dir = g_dir, .game = "Test Game: Two", .version = "1.2", .system = "Test x64",
        .note = note, .picture = pic, .picture_w = 64, .picture_h = 32, .frame = 2000,
        .log_text = "{\"module\": \"/usr/lib/thing.so\"}", .extra = extra};
    const int ok = snes_report_write(&q, path, cap);
    if (ok) snprintf(g_last, sizeof g_last, "%s", path);
    return ok;
}
static void show(const char *p) { snprintf(g_shown, sizeof g_shown, "%s", p); }

static void play(int from, int to, uint16_t (*pad)(int)) {
    static uint32_t px[32 * 16];
    for (int f = from; f <= to; f++) {
        g_state[0] = (unsigned char)f; g_state[1] = (unsigned char)(f >> 8);
        const uint16_t p[4] = {pad(f), 0, 0, (uint16_t)(f == to ? 2 : 0)};
        snes_report_note_input(p);
        for (int i = 0; i < 32 * 16; i++) px[i] = (uint32_t)f * 0x010203u;
        snes_report_note_frame(px, 32, 16);
    }
}
static uint16_t held(int f) { return f >= 1000 && f < 1010 ? 0x100 : f == 1500 ? 0x30 : 0; }

static void eq(char *got, const char *want) {
    if (!got || strcmp(got, want)) { printf("FAILED: got\n%s\nwanted\n%s\n", got ? got : "(null)", want); exit(1); }
    free(got);
}
static void tap(const SnesOverlayPanel *p, uint32_t pad) { static uint32_t t; p->poll_nav(0, ++t); p->poll_nav(pad, ++t); }
static void shot(const SnesOverlayPanel *p, const char *name) {
    const uint32_t *px; int w, h; char path[1300];
    CHECK(p->image(&px, &w, &h) && w == 512 && h == 448);
    snprintf(path, sizeof path, "%s/%s.ppm", g_dir, name);
    FILE *f = fopen(path, "wb"); CHECK(f);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { fputc(px[i] >> 16 & 255, f); fputc(px[i] >> 8 & 255, f); fputc(px[i] & 255, f); }
    fclose(f);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    g_dir = argv[1];
#ifdef _WIN32
    _putenv("USERNAME=somebody");
#else
    setenv("USER", "somebody", 1);
#endif
    /* private details */
    eq(snes_report_clean_text("open C:\\Users\\Some Body\\My Games\\cfg.ini failed; somebody's x86/64"),
       "open <folder>/cfg.ini failed; <user>'s x86/64");
    eq(snes_report_clean_text("{\"m\": \"D:\\\\Games\\\\Fun\", \"p\": \"/home/bob/.local/a.so\"} see https://a.b/c"),
       "{\"m\": \"<folder>\", \"p\": \"<folder>/a.so\"} see https://a.b/c");
    eq(snes_report_clean_text("peer 203.0.113.77:7777, Windows 10.0.26200.1, v1.2.3.4.5, 0.5, 1.0"),
       "peer <address>:7777, Windows 10.0.26200.1, v1.2.3.4.5, 0.5, 1.0");
    eq(snes_report_clean_text("audio output[0]: Headphones (John Smith's AirPods)\naudio output device=Bob's TV rate=48000\nend"),
       "audio output[0]: <device>\naudio output device=<device> rate=48000\nend");
    eq(snes_report_clean_text("rom /home/john.q smith/roms/smw.sfc loaded, file:///home/john/x.txt ~/john/y"),
       "rom <folder>/smw.sfc loaded, <folder>/x.txt <folder>");
    eq(snes_report_clean_text("dir: \"C:\\Games\\John Smith SMW\" (ok) at 21:32:46"), "dir: \"<folder>\" (ok) at 21:32:46");
    eq(snes_report_clean_text("peer 2001:db8::1, john.q@mail.example.com wrote"), "peer <address>, <mail> wrote");
    eq(snes_report_clean_settings("[Controller.0300abc]\nDeadzone = 5"), "[Controller.removed]\nDeadzone = 5\n");
    eq(snes_report_clean_settings("[N]\nServer = 203.0.113.77\nLan=10.0.0.5"),
       "[N]\nServer = <address>\nLan = <address>\n");
    eq(snes_report_clean_settings("# mine\r\n[Netplay]\r\nPlayerName = Bob\r\nPort=7777\r\n[A]\r\n"
           "GbaRom=C:\\x\\y.gba\r\nShader = off\r\nGuidP1 = 0300abcdef1234567890\r\nSkin = ../up\r\nmail = a\r\n"
           "SourceP1 = 1\r\nContact = a@b.c\r\nUserId = 123456789012"),
       "[Netplay]\n# PlayerName = (left out)\nPort = 7777\n[A]\n# GbaRom = (left out)\nShader = off\n"
       "# GuidP1 = (left out)\n# Skin = (left out)\n# mail = (left out)\nSourceP1 = 1\n# Contact = (left out)\n"
       "# UserId = (left out)\n");

    /* the panel, by pad and by keyboard */
    const SnesReportPanelHost host = {.save = save, .show = show, .show_label = "Open folder", .send_to = "Carl on Discord"};
    const int id = snes_report_panel_register(&host);
    CHECK(id >= 0);
    snes_report_enable(1);
    play(1, 2000, held);          /* states at frames 1, 901, 1801: keeps two */
    snes_overlay_panel_open(id);
    CHECK(snes_overlay_panel_take_request() == id);
    snes_overlay_panel_begin(id);
    const SnesOverlayPanel *p = snes_overlay_panel_current();
    CHECK(p && snes_overlay_panel_is_up());
    p->poll_nav(SNES_PAD_A, 0);   /* still held from the menu: not a press */
    CHECK(!*snes_report_panel_note());
    shot(p, "empty");
    tap(p, SNES_PAD_A);
    CHECK(!strcmp(snes_report_panel_note(), "The picture is wrong. "));
    tap(p, SNES_PAD_DOWN); tap(p, SNES_PAD_RIGHT); tap(p, SNES_PAD_A);
    tap(p, SNES_PAD_B);
    CHECK(!strcmp(snes_report_panel_note(), "The picture is wrong. "));
    p->handle_text("caf\xC3\xA9"); p->handle_key(8, 0); p->handle_text("\xC3\xA9 \"door\"\x01");
    CHECK(!strcmp(snes_report_panel_note(), "The picture is wrong. caf\xC3\xA9 \"door\""));
    p->handle_mouse(&(SnesOverlayMouse){.event = kSnesOverlayMouse_Down, .inside = 1, .x = 30, .y = 360, .button = 1});
    CHECK(strlen(snes_report_panel_note()) == 35);
    p->handle_text("After the second castle the sky turns purple and stays that way until I go back inside.");
    shot(p, "typed");
    tap(p, SNES_PAD_START);
    tap(p, SNES_PAD_START);
    CHECK(!*g_last);              /* says "saving" before it works */
    shot(p, "saving");
    p->poll_nav(0, 0);
    CHECK(*g_last);
    shot(p, "saved");
    printf("zip %s\n", g_last);
    tap(p, SNES_PAD_A);
    CHECK(!strcmp(g_shown, g_last));
    tap(p, SNES_PAD_B);
    CHECK(!snes_overlay_panel_is_up());
    snes_overlay_panel_end();

    /* a load starts the replay again; a machine that refuses states does not
     * lose the report; only the newest ten stay */
    char path[1200], second[1100];
    snprintf(second, sizeof second, "%s/second", g_dir);
    g_dir = second;               /* the first report stays for the reader */
    g_can_save = 0; g_generation++;
    play(1, 40, held);
    CHECK(save("no state", path, sizeof path));
    remove(path);
    for (int i = 0; i < 12; i++) {
        snprintf(path, sizeof path, "%s/report-Old-20200101-0000%02d.zip", g_dir, i);
        FILE *f = fopen(path, "wb"); CHECK(f); fclose(f);
    }
    snprintf(path, sizeof path, "%s/report-mine.zip", g_dir);
    FILE *f = fopen(path, "wb"); CHECK(f); fclose(f);
    char newest[1200];
    CHECK(save("last", newest, sizeof newest));
    int old = 0;
    for (int i = 0; i < 12; i++) {
        char o[1200];
        snprintf(o, sizeof o, "%s/report-Old-20200101-0000%02d.zip", g_dir, i);
        if ((f = fopen(o, "rb"))) { fclose(f); old++; CHECK(i >= 3); remove(o); }
    }
    CHECK(old == 9);
    CHECK((f = fopen(path, "rb"))); fclose(f);    /* not our name: left alone */
    /* a title's own last sentence, at a length that fills the page */
    SnesReportPanelHost own = host;
    own.note = "Attach it to a new issue on the GitHub page. Anyone can download it there, and it holds "
               "a save state: send it by private message if you would rather not share that.";
    const int id2 = snes_report_panel_register(&own);
    snes_overlay_panel_begin(id2);
    p = snes_overlay_panel_current();
    p->handle_key(13, 0);
    shot(p, "own-saving");
    p->poll_nav(0, 0);
    shot(p, "own");
    snes_overlay_panel_end();
    snes_report_enable(0);
    CHECK(!save("off", path, 0));
    puts("problem report: ok");
    return 0;
}
