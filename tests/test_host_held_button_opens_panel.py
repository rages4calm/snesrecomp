"""A button still held when a panel opens is not a press in that panel."""
import os
import pathlib
import re
import shutil
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[1]
HOST = 'runner/src/desktop/host_main.c'
MENU = 'runner/src/snes_savestate_menu.c'


def _function(path, name):
    source = (ROOT / path).read_text(encoding='utf-8')
    match = re.search(r'(?m)^(?:static )?(?:void|int|uint32) ' + name + r'\([^;]*?\)\s*\{', source)
    assert match, name
    depth, end = 1, match.end()
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end] + '\n'


STUBS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "snes_overlay_draw.h"
typedef uint32_t uint32;
#define SSM_BTN_B SNES_PAD_B
#define SSM_BTN_A SNES_PAD_A
#define SSM_BTN_X SNES_PAD_X
#define SSM_BTN_UP SNES_PAD_UP
#define SSM_BTN_DOWN SNES_PAD_DOWN
#define SSM_OPEN_GESTURE (SNES_PAD_SELECT | SNES_PAD_R)
#define SSM_REPEAT_DELAY 1000
#define SSM_REPEAT_RATE 1000
static int s_open, s_mirror, s_thumbs_scanned, s_repeat_dir, s_dirty;
static uint32_t s_prev_inputs, s_repeat_next;
static char s_status[64];
static int loads, saves;
static int snes_netplay_active(void) { return 0; }
static int snes_netplay_is_host(void) { return 1; }
static int snes_netplay_menu_ready(void) { return 1; }
static int snes_netplay_menu_open(void) { return 1; }
static void list_rows(void) {}
static void menu_submit(int save) { if (save) saves++; else loads++; s_open = 0; }
static void menu_move(int dir) { (void)dir; }
static int snes_savestate_menu_is_open(void) { return s_open; }
static void snes_savestate_menu_close(void) { s_open = 0; }
int snes_savestate_menu_open(uint32_t inputs);

static struct { bool editable_state_menu_controller; } game, *g_game = &game;
static int g_savestate_menu_hotkey;
static bool g_state_menu_pad_hotkey;
static uint32 device;                 /* what is physically held */
static uint32 OverlayNavInputs(void) { return device; }

typedef struct { void (*poll_nav)(uint32_t, uint32_t); } SnesOverlayPanel;
static uint32_t panel_word;
static int panel_closed;
static void panel_poll(uint32_t pad, uint32_t ticks) { (void)ticks; panel_word = pad; }
static SnesOverlayPanel panel;
static const SnesOverlayPanel *snes_overlay_panel_current(void) { return &panel; }
static void TitlePanelClose(void) { panel_closed++; }
static uint32_t g_panel_held_at_open;
'''

MAIN = r'''
static void check(bool ok, const char *what) {
  if (!ok) { printf("FAIL %s\n", what); exit(1); }
}
static void pump(uint32 held) {
  device = held;
  snes_savestate_menu_poll_nav(OverlayNavInputs(), 0);
}
int main(void) {
  /* way 0: the settings row or F7; 1: the title's own pad chord; 2: Select+R */
  for (int way = 0; way < 3; ++way) {
    for (int x = 0; x < 2; ++x) {
      const uint32 button = x ? SNES_PAD_X : SNES_PAD_A;
      const uint32 chord = way == 2 ? SNES_PAD_SELECT | SNES_PAD_R : 0;
      loads = saves = s_open = 0;
      game.editable_state_menu_controller = way == 1;
      device = 0;
      StateMenuPollOpen(0);
      if (way == 0) g_savestate_menu_hotkey = 1;
      if (way == 1) g_state_menu_pad_hotkey = true;
      device = button | chord;
      check(StateMenuPollOpen(chord) == 1 && s_open, "the list opens");
      for (int i = 0; i < 5; ++i) pump(button | chord);
      check(!loads && !saves && s_open, "a held button acted as the list opened");
      pump(0);
      check(!loads && !saves && s_open, "letting go acted");
      pump(button);
      check(loads == !x && saves == x, "a fresh press does not act");
    }
  }

  /* A game's own panel, with and without a pad handler. */
  panel.poll_nav = panel_poll;
  g_panel_held_at_open = SNES_PAD_A;
  TitlePanelPollNav(SNES_PAD_A, 0);
  check(panel_word == 0, "the panel saw the A that opened it");
  TitlePanelPollNav(SNES_PAD_A | SNES_PAD_DOWN, 0);
  check(panel_word == SNES_PAD_DOWN, "another button is lost while A is held");
  TitlePanelPollNav(0, 0);
  TitlePanelPollNav(SNES_PAD_A, 0);
  check(panel_word == SNES_PAD_A, "a fresh A is lost");
  panel.poll_nav = NULL;
  TitlePanelPollNav(0, 0);
  g_panel_held_at_open = SNES_PAD_B;
  TitlePanelPollNav(SNES_PAD_B, 0);
  check(!panel_closed, "a held B closed the panel as it opened");
  TitlePanelPollNav(0, 0);
  TitlePanelPollNav(SNES_PAD_B, 0);
  check(panel_closed == 1, "a fresh B does not close the panel");
  return 0;
}
'''


def test_held_button_is_not_a_press(tmp_path):
    cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')
    if not cc:
        pytest.skip('C compiler required')
    code = STUBS + ''.join(_function(MENU, name) for name in (
        'snes_savestate_menu_poll_open', 'snes_savestate_menu_open',
        'snes_savestate_menu_note_held', 'snes_savestate_menu_poll_nav'))
    code += _function(HOST, 'StateMenuPollOpen') + _function(HOST, 'TitlePanelPollNav') + MAIN
    cfile = tmp_path / 'held.c'
    cfile.write_text(code, encoding='utf-8')
    exe = tmp_path / 'held.exe'
    build = subprocess.run([cc, '-std=c11', '-I', str(ROOT / 'runner/src'), str(cfile), '-o', str(exe)],
                           capture_output=True, text=True)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    assert run.returncode == 0, run.stdout + run.stderr
