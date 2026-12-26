"""A stick, or a D-pad reported as two axes, gives every one of its eight directions."""
import os
import pathlib
import re
import shutil
import subprocess

import pytest

ROOT = pathlib.Path(__file__).resolve().parents[1]


def _function(source, name):
    match = re.search(r'(?m)^static (?:void|float) ' + name + r'\([^;{]*\)\s*\{', source)
    assert match, name
    depth, end = 1, match.end()
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end]


STUBS = r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
typedef uint8_t uint8;
typedef uint32_t uint32;
typedef int16_t Sint16;
enum { SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY, SDL_CONTROLLER_AXIS_RIGHTX,
       SDL_CONTROLLER_AXIS_RIGHTY, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_CONTROLLER_AXIS_TRIGGERRIGHT };
enum { kGamepadBtn_L2, kGamepadBtn_R2 };
typedef struct {
  int last_axis_x, last_axis_y, axis_buttons, right_axis_x, right_axis_y, left_trigger, right_trigger;
} GamepadInfo;
static GamepadInfo g_gamepad[1];
static int deadzone;
static int ConfigPlayerDeadzone(int player) { return deadzone; }
static void HandleGamepadInput(GamepadInfo *gi, int button, bool pressed) {}
'''


def test_every_direction_at_full_deflection(tmp_path):
    cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')
    if not cc:
        pytest.skip('C compiler required')
    source = (ROOT / 'runner/src/desktop/host_main.c').read_text(encoding='utf-8')
    cfile = tmp_path / 'stick.c'
    cfile.write_text(STUBS + _function(source, 'ApproximateAtan2') + '\n' +
                     _function(source, 'HandleGamepadAxisInput') + r'''
enum { U = 1 << 4, D = 1 << 5, L = 1 << 6, R = 1 << 7 };
static int bad;
static void check(const char *name, int x, int y, int want) {
  HandleGamepadAxisInput(g_gamepad, SDL_CONTROLLER_AXIS_LEFTX, (Sint16)x);
  HandleGamepadAxisInput(g_gamepad, SDL_CONTROLLER_AXIS_LEFTY, (Sint16)y);
  if (g_gamepad[0].axis_buttons == want) return;
  printf("%s (%d,%d), deadzone %d: expected 0x%02x, got 0x%02x\n", name, x, y, deadzone, want,
         g_gamepad[0].axis_buttons);
  ++bad;
}
int main(void) {
  static const int deadzones[] = {3277, 0, 32767};   /* the default, 0%, 100% */
  for (int i = 0; i < 3; ++i) {
    deadzone = deadzones[i];
    /* Both axes at their low end: an old USB pad's D-pad held up and left. */
    check("up left", -32768, -32768, U | L);
    check("up", 0, -32768, U);
    check("up right", 32767, -32768, U | R);
    check("right", 32767, 0, R);
    check("down right", 32767, 32767, D | R);
    check("down", 0, 32767, D);
    check("down left", -32768, 32767, D | L);
    check("left", -32768, 0, L);
    check("centre", 0, 0, 0);
  }
  return bad != 0;
}
''', encoding='utf-8')
    exe = tmp_path / ('stick.exe' if os.name == 'nt' else 'stick')
    subprocess.run([cc, '-std=c11', str(cfile), '-o', str(exe)], check=True)
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    assert run.returncode == 0, run.stdout
