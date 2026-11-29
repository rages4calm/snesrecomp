"""Retained automatic-read results for optional whole-program consumers."""
import os
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def compile_and_run(tmp_path, body):
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("C compiler required")
    source = tmp_path / "test.c"
    source.write_text(body, encoding="utf-8")
    exe = tmp_path / "test.exe"
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                    str(ROOT / "runner/src"), "-I", str(ROOT / "runner/src/snes"),
                    str(source), str(ROOT / "runner/src/snes/joypad.c"), "-o", str(exe)],
                   check=True, capture_output=True)
    subprocess.run([str(exe)], check=True, capture_output=True)


def test_latched_two_pad_results_survive_release_and_state_restore(tmp_path):
    # Expected register values follow SNES serial order, independently of the
    # implementation: Start=word bit12, A=word bit7, X=word bit6.
    compile_and_run(tmp_path, r'''
#include <assert.h>
#include <string.h>
#include "snes/snes.h"
#include "snes/joypad.h"
#include "snes/saveload.h"
static unsigned char saved[1024];
static unsigned count;
static int restoring;
static void stream(SaveLoadInfo *sli, void *data, size_t size) {
  (void)sli;
  assert(count + size <= sizeof(saved));
  if (restoring) memcpy(data, saved + count, size);
  else memcpy(saved + count, data, size);
  count += (unsigned)size;
}
int main(void) {
  Snes s;
  memset(&s, 0, sizeof(s));
  joypad_reset_state();
  /* Legacy default is still live, without requiring an auto-read. */
  s.input1_currentState = 8;
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0x10);
  s.input1_currentState = 0;
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0);
  joypad_set_auto_read_latched(1);
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0);
  s.input1_currentState = 8;
  s.input2_currentState = 0x300;
  joypad_auto_read(&s);
  s.input1_currentState = s.input2_currentState = 0;
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0x10);
  assert(joypad_auto_read_reg_addr(&s, 0x4218) == 0);
  assert(joypad_auto_read_reg_addr(&s, 0x421a) == 0xc0);
  assert(joypad_auto_read_reg_addr(&s, 0x421b) == 0);
  for (unsigned reg = 0x421c; reg <= 0x421f; ++reg)
    assert(joypad_auto_read_reg_addr(&s, reg) == 0);
  SaveLoadInfo io = {stream, 0};
  joypad_saveload(&io);
  joypad_auto_read(&s);
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0);
  count = 0; restoring = 1;
  joypad_saveload(&io);
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0x10);
  joypad_set_auto_read_latched(0);
  assert(joypad_auto_read_reg_addr(&s, 0x4219) == 0);
  return 0;
}
''')


@pytest.mark.parametrize("name", ["auto_joypad_test.c", "manual_joypad_test.c", "multitap_test.c"])
def test_existing_controller_contracts_remain_unchanged(tmp_path, name):
    compile_and_run(tmp_path, (ROOT / "tests/joypad" / name).read_text(encoding="utf-8"))
