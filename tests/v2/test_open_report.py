"""tools/open_report.py's reading half, on a zip the C writer made."""
import json, os, shutil, struct, subprocess, sys, zlib, zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import open_report  # noqa: E402

CC = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc")


@pytest.fixture(scope="module")
def report(tmp_path_factory):
    if not CC:
        pytest.skip("no C compiler")
    out = tmp_path_factory.mktemp("report")
    exe = out / "t.exe"
    src = ROOT / "runner/src"
    subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-O1", f"-I{src}", "-o", str(exe),
                    str(ROOT / "tests/host/problem_report_test.c"),
                    *(str(src / f) for f in ("problem_report.c", "snes_report_panel.c", "snes_overlay_panel.c",
                                             "snes_overlay_draw.c", "snes_overlay_font_latin1.c", "crc32.c")
                      if (src / f).exists())], check=True)
    run = subprocess.run([str(exe), str(out)], capture_output=True, text=True)
    assert run.returncode == 0, run.stdout + run.stderr
    return Path(next(l[4:] for l in run.stdout.splitlines() if l.startswith("zip ")))


def png(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    at, idat, size = 8, b"", None
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        assert struct.unpack(">I", data[at + 8 + n:at + 12 + n])[0] == zlib.crc32(kind + body)
        if kind == b"IHDR":
            size = struct.unpack(">II", body[:8])
        if kind == b"IDAT":
            idat += body
        at += 12 + n
    raw = zlib.decompress(idat)
    assert len(raw) == size[1] * (size[0] * 3 + 1)
    return size, raw


def test_report_reads_back(report):
    with zipfile.ZipFile(report) as z:
        assert z.testzip() is None
        names = z.namelist()
        info = json.loads(z.read("report.json"))
        for n in names:
            if n.endswith(".png"):
                png(z.read(n))
        assert "picture.png" in names and "log.txt" in names
        assert z.read("game/where.txt") == b"map 7, read from <folder>/map.bin"
        assert b"/usr/lib" not in z.read("log.txt")
        size, raw = png(z.read("picture.png"))
        assert size == (64, 32) and raw[4:7] == bytes((0, 0, 77))
        assert info["state"] and info["before_frames"] == 1100 and info["clip_frames"] == 90
        assert "caf\u00e9 \"door\"" in info["note"]
        assert z.read("before.sav")[:2] == bytes((901 & 255, 901 >> 8))
        assert z.read("state.sav")[:2] == bytes((2000 & 255, 2000 >> 8))
        lines = [l for l in z.read("inputs.txt").decode().splitlines() if not l.startswith("#")]
        assert lines == ["100 1:A", "110 1:-", "1100 4:Y"]


def test_rom_is_taken_from_the_callers_folder(report, tmp_path, monkeypatch):
    seen = []
    monkeypatch.chdir(tmp_path)
    (tmp_path / "g").mkdir()
    (tmp_path / "g/g.exe").write_bytes(b"")
    monkeypatch.setattr(open_report.subprocess, "run",
                        lambda cmd, **k: seen.append(cmd) or subprocess.CompletedProcess(cmd, 0))
    monkeypatch.setattr(sys, "argv", ["x", str(report), "--game", "g/g.exe", "--rom", "x.sfc", "--to", "out"])
    assert open_report.main() == 0
    assert seen[0][seen[0].index("--rom") + 1] == str(tmp_path / "x.sfc")


def test_check_never_uses_the_players_renderer():
    text = open_report.settings("[Graphics]\nRenderer = opengl\nShader = //pc/s\nSkin = \\\\pc\\s\nVSync = 1\n",
                                open_report.HIDDEN)
    assert "opengl" not in text and "pc" not in text and "VSync = 1" in text


def test_unpack_refuses_what_a_report_never_holds(report, tmp_path):
    folder = tmp_path / "in"
    assert open_report.unpack(report, folder)["game"] == "Test Game: Two"
    assert (folder / "picture.png").is_file()
    bad = tmp_path / "bad.zip"
    with zipfile.ZipFile(bad, "w") as z:
        z.writestr("report.json", "{}")
        z.writestr("../evil.txt", "x")
    with pytest.raises(SystemExit):
        open_report.unpack(bad, tmp_path / "out")
    assert not (tmp_path / "evil.txt").exists()
