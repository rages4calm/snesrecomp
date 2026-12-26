"""The in-game Controls page: every key and button changed by real SDL events, saved, and found again."""
from test_host_gamepad_seats import ROOT, _run_with_sdl3

SRC = ROOT / 'runner/src'


def test_controls_page(tmp_path):
    code = (ROOT / 'tests/host/controls_panel_test.c').read_text(encoding='utf-8')
    _run_with_sdl3(tmp_path, 'controls_page', code, [
        SRC / 'desktop/controls_panel.c', SRC / 'keybinds.c',
        SRC / 'snes_overlay_panel.c', SRC / 'snes_overlay_draw.c'])
