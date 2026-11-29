"""tools/tas_setup.py: recorder profiles, refusals, apply, locate and watch."""
from pathlib import Path
import io
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tas_setup  # noqa: E402

LIBSNES = "BizHawk.Emulation.Cores.Nintendo.SNES.LibsnesCore+SnesSyncSettings, BizHawk.Emulation.Cores"


def bk2(core="BSNES", settings=None):
    header = {"Core": core, "OriginalEmuVersion": "Version 2.5.2", "Platform": "SNES"}
    metadata = {"header": header}
    if settings is not None:
        metadata["sync_settings"] = {"o": settings}
    return "bk2", metadata


def test_bizhawk_bsnes_profile_follows_sync_settings():
    profile = tas_setup.select_profile(*bk2(settings={
        "$type": LIBSNES, "LeftPort": 1, "RightPort": 0, "RandomizedInitialState": True}))
    assert profile["name"] == "bizhawk-bsnes087"
    assert profile["ports"] == [1, 0] and profile["power_ram"]
    assert profile["environment"] == {"SNESRECOMP_TAS_INPUT_BOUNDARY": "vblank-edge"}
    block = tas_setup.profile_block(profile)
    for call in ("RtlApuUseTimingProfile(RTL_APU_TIMING_BSNES_087)", "snes_set_hvbjoy_bsnes087(true)",
                 "snes_set_dma_fetch_exact(true)", "snes_set_hdma_cycle_exact(true)",
                 "snes_set_power_ram_bsnes087(true)", "RtlSetPadConnected(1, 0)"):
        assert call in block
    zeroed = tas_setup.select_profile(*bk2(settings={
        "$type": LIBSNES, "LeftPort": 1, "RightPort": 1, "RandomizedInitialState": False}))
    block = tas_setup.profile_block(zeroed)
    assert "power_ram" not in block and "RtlSetPadConnected" not in block


def test_missing_settings_assume_bizhawk_defaults():
    profile = tas_setup.select_profile(*bk2())
    assert profile["ports"] == [1, 1] and profile["power_ram"] and profile["notes"]


@pytest.mark.parametrize("kind,metadata", [
    bk2("BSNESv115+", {"$type": "BizHawk.Emulation.Cores.Nintendo.BSNES.BsnesCore+SnesSyncSettings, X"}),
    bk2("Snes9x"),
    bk2("BSNES", {"$type": "BizHawk.Emulation.Cores.Nintendo.BSNES.BsnesCore+SnesSyncSettings, X"}),
    bk2("BSNES", {"$type": LIBSNES, "LeftPort": 1, "RightPort": 2}),
    bk2("BSNES", {"$type": LIBSNES, "LeftPort": 0, "RightPort": 1}),
    ("lsmv", {}),
])
def test_unmodeled_recorders_refuse(kind, metadata):
    with pytest.raises(tas_setup.Refusal):
        tas_setup.select_profile(kind, metadata)


def _project(tmp_path, eol="\n"):
    template = (ROOT / "tools/new_project/templates/game_rtl.c.in").read_text(encoding="utf-8")
    src = tmp_path / "src"
    src.mkdir()
    (src / "game_rtl.c").write_bytes(template.replace("\n", eol).encode("utf-8"))
    return src / "game_rtl.c"


@pytest.mark.parametrize("eol", ["\n", "\r\n"])
def test_apply_fills_the_scaffold_block_once(tmp_path, eol):
    rtl = _project(tmp_path, eol)
    profile = tas_setup.select_profile(*bk2(settings={"$type": LIBSNES, "LeftPort": 1, "RightPort": 0}))
    path, changed = tas_setup.apply_profile(tmp_path, profile)
    assert changed and path == rtl
    text = rtl.read_bytes().decode("utf-8")
    assert "snes_set_hdma_cycle_exact(true);" in text and "GameTasProfile();" in text
    assert text.count("snesrecomp-tas-profile:begin") == 1
    if eol == "\r\n":
        assert "\n" not in text.replace("\r\n", "")
    assert tas_setup.apply_profile(tmp_path, profile)[1] is False


def test_apply_without_markers_prints_the_block(tmp_path):
    (tmp_path / "src").mkdir()
    (tmp_path / "src/game_rtl.c").write_text("void f(void) {}\n", encoding="utf-8")
    profile = tas_setup.select_profile(*bk2())
    with pytest.raises(tas_setup.Refusal, match="GameTasProfile"):
        tas_setup.apply_profile(tmp_path, profile)


def test_profile_block_compiles(tmp_path):
    cc = shutil.which("gcc") or shutil.which("cc")
    if cc is None:
        pytest.skip("C compiler unavailable")
    profile = tas_setup.select_profile(*bk2(settings={"$type": LIBSNES, "LeftPort": 1, "RightPort": 0}))
    source = tmp_path / "block.c"
    source.write_text(tas_setup.profile_block(profile) + "void call(void) { GameTasProfile(); }\n",
                      encoding="utf-8")
    done = subprocess.run([cc, "-std=c11", "-fsyntax-only", "-Wall", "-Werror", "-I", str(ROOT / "runner/src"),
                           "-I", str(ROOT / "runner/src/snes"), str(source)], capture_output=True, text=True)
    assert done.returncode == 0, done.stderr


def test_locate_nmi_names_the_first_divergence(tmp_path):
    reference = tmp_path / "ref.csv"
    ours = tmp_path / "ours.csv"
    reference.write_text("2,87E38B,306932\n3,87E39D,664314\n4,87E426,1021660\n", encoding="utf-8")
    ours.write_text("1,87E38B,306932,1,00,0\n2,87E39D,664314\n3,87E426,1021668\n", encoding="utf-8")
    found = tas_setup.locate_nmi(reference, ours)
    assert found["index"] == 2 and found["ours"] == (3, "87E426", 1021668)
    ours.write_text("1,87E38B,306932\n2,87E39D,664314\n3,87E426,1021660\n", encoding="utf-8")
    assert tas_setup.locate_nmi(reference, ours)["index"] is None


def test_locate_frames_compares_scene_cuts(tmp_path):
    image = pytest.importorskip("PIL.Image")

    def capture(directory, dark_frames):
        directory.mkdir()
        for frame in range(1, 13):
            shade = 0 if frame in dark_frames else 200
            image.new("L", (8, 8), shade).save(directory / f"frame_{frame:06d}.png")

    capture(tmp_path / "ref", {4, 5, 9})
    capture(tmp_path / "same", {4, 5, 9})
    capture(tmp_path / "late", {4, 5, 10})
    assert tas_setup.locate_frames(tmp_path / "ref", tmp_path / "same")["index"] is None
    found = tas_setup.locate_frames(tmp_path / "ref", tmp_path / "late")
    assert found["index"] == 2 and found["reference"] == (9, "to-black")


class FakeClock:
    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


def test_watch_reports_a_stall_and_an_exit(tmp_path):
    run = tmp_path / "run"
    (run / "frames").mkdir(parents=True)
    (run / "run.log").write_text("[host] booted\n", encoding="utf-8")
    clock = FakeClock()
    out = io.StringIO()
    assert tas_setup.watch(run, stall_seconds=30, interval=10, out=out, clock=clock, sleep=clock.sleep) == 2
    assert "STALL" in out.getvalue() and "[host] booted" in out.getvalue()
    (run / "run.log").write_text("[host +1s] exit: RUN_FRAMES reached after 9 frames\n", encoding="utf-8")
    out = io.StringIO()
    assert tas_setup.watch(run, stall_seconds=30, interval=10, out=out, clock=clock, sleep=clock.sleep) == 0
    assert "finished" in out.getvalue()
