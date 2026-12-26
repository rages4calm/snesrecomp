"""ReportSave as the host compiles it, started with neither --data-dir nor --config."""
import os
import pathlib
import subprocess

import pytest
from test_host_live_settings import DESKTOP, ROOT, _function

STUBS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#include "problem_report.h"
#define CHECK(x) do { if (!(x)) { printf("failed: %s\n", #x); exit(1); } } while (0)
enum { kOutputMethod_SDL, kOutputMethod_SDLSoftware, kOutputMethod_OpenGL };
static struct { int output_method; } g_config;
static struct { const char *display_name, *build_version;
  struct { void (*extra)(SnesReport *); } *problem_report; } *g_game;
static bool g_config_dirty = true;
static int g_frozen_w, g_frozen_h, wrote;
static unsigned g_present_frame;
static unsigned char g_frozen_frame[4];
static const char *g_active_config_file;            /* no --config */
const char *snesrecomp_data_dir(void) { return NULL; }   /* no --data-dir */
static const char *SDL_GetPlatform(void) { return "Test"; }
static void WriteConfigFile(const char *f) { CHECK(!f); wrote++; }
static char *ReportLogText(const char *d) { (void)d; return NULL; }
static void host_report_breadcrumb(const char *f, ...) { (void)f; }
void snes_report_make_dir(const char *d) { (void)d; }
static char dir[2000], ini[2000];
int snes_report_write(const SnesReportRequest *q, char *out, size_t cap) {
  snprintf(dir, sizeof dir, "%s", q->dir);
  snprintf(ini, sizeof ini, "%s", q->settings_path ? q->settings_path : "(none)");
  snprintf(out, cap, "x"); return 1;
}
'''
MAIN = r'''
int main(int argc, char **argv) {
  (void)argc;
  static __typeof__(*g_game->problem_report) report;
  static __typeof__(*g_game) game = {"Game", "1", &report};
  g_game = &game;
  char path[64];
  CHECK(ReportSave("note", path, sizeof path));
  for (char *c = dir; *c; c++) if (*c == '\\') *c = '/';
  if (strcmp(dir, argv[1]) || strcmp(ini, "config.ini") || !wrote) {
    printf("dir %s\nsettings %s\nwrote %d\n", dir, ini, wrote); return 1;
  }
  return 0;
}
'''


def _cc():
    return os.environ.get('CC') or pytest.skip('CC required')


def test_a_report_without_data_dir_or_config(tmp_path):
    source = (DESKTOP / 'host_main.c').read_text(encoding='utf-8')
    path_fn = source[source.index('const char *snesrecomp_desktop_config_path(void) {'):]
    path_fn = path_fn[:path_fn.index('\n}') + 3]
    c = tmp_path / 'r.c'
    c.write_text(STUBS + path_fn + _function(source, 'ReportSave') + MAIN, encoding='utf-8')
    exe = tmp_path / 'r.exe'
    subprocess.run([_cc(), '-std=gnu11', f'-I{ROOT / "runner/src"}', str(c), '-o', str(exe)], check=True)
    want = (tmp_path.resolve() / 'reports').as_posix()
    run = subprocess.run([str(exe), want], cwd=tmp_path, capture_output=True, text=True)
    assert run.returncode == 0, run.stdout + run.stderr


@pytest.mark.parametrize('header', ['problem_report.h', 'snes_report_panel.h'])
def test_report_headers_compile_alone(tmp_path, header):
    c = tmp_path / 'h.c'
    c.write_text(f'#include "{header}"\n', encoding='utf-8')
    subprocess.run([_cc(), '-std=c11', '-ffreestanding', '-fsyntax-only', f'-I{ROOT / "runner/src"}', str(c)], check=True)
