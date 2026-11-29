"""TAS-only host output consumption must survive process/checkpoint cuts."""
import os
from pathlib import Path
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def test_actual_tas_drain_is_native_clock_free_and_continuation_stable(tmp_path):
    compiler = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("C compiler unavailable")
    host = (ROOT / "runner/src/desktop/host_main.c").read_text(encoding="utf-8")
    dsp = (ROOT / "runner/src/snes/dsp.c").read_text(encoding="utf-8")
    source = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef struct { uint32_t sampleRead, sampleWrite; uint64_t synthesisClock; } Dsp;
static Dsp dsp;
static struct Apu { Dsp *dsp; uint64_t portClock; } apu = { &dsp, 0x12345678 };
static struct Machine { struct Apu *apu; uint64_t masterClock; } machine = { &apu, 0x87654321 };
static struct Machine *g_snes = &machine;
static int locked, lockCalls;
static void RtlApuLock(void) { assert(!locked); locked = 1; lockCalls++; }
static void RtlApuUnlock(void) { assert(locked); locked = 0; }
'''
    source += function(dsp, "uint32_t dsp_trimSamples(") + "\n"
    source += function(host, "static void TasDrainNativeAudio(") + "\n"
    source += r'''
int main(void) {
  static const uint32_t produced[] = {0, 137, 533, 701, 529, 0, 534, 535, 900, 1, 550, 500};
  Dsp cut, final;
  dsp.synthesisClock = 0xabcdef;
  uint32_t expectedRead = 0;
  for (unsigned i = 0; i < sizeof(produced)/sizeof(produced[0]); ++i) {
    dsp.sampleWrite += produced[i];
    uint32_t beforeWrite = dsp.sampleWrite;
    uint32_t available = beforeWrite - expectedRead;
    if (available > 534) expectedRead += available - 534;
    TasDrainNativeAudio();
    assert(dsp.sampleRead == expectedRead && dsp.sampleWrite == beforeWrite);
    assert(dsp.synthesisClock == 0xabcdef && apu.portClock == 0x12345678);
    assert(machine.masterClock == 0x87654321 && !locked);
    if (i == 5) cut = dsp;
  }
  final = dsp;
  /* A fresh host has no resampler phase to restore: the real ring cursors
   * are the complete input to this consumer. Replay the exact suffix. */
  memset(&dsp, 0, sizeof(dsp));
  dsp = cut;
  for (unsigned i = 6; i < sizeof(produced)/sizeof(produced[0]); ++i) {
    dsp.sampleWrite += produced[i];
    TasDrainNativeAudio();
  }
  assert(!memcmp(&final, &dsp, sizeof(dsp)) && lockCalls == 18 && !locked);
}
'''
    path = tmp_path / "tas-audio.c"
    path.write_text(source, encoding="utf-8")
    executable = tmp_path / "tas-audio.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True, timeout=10)


@pytest.mark.parametrize("from_env", [False, True])
def test_native_tas_refuses_unrestored_wav_consumer(tmp_path, from_env):
    host = os.environ.get("SNESRECOMP_TAS_NATIVE_HOST")
    if not host:
        pytest.skip("set SNESRECOMP_TAS_NATIVE_HOST to a freshly built desktop consumer")
    env = {key: value for key, value in os.environ.items() if not key.startswith("SNESRECOMP_")}
    env["SNESRECOMP_TAS_DIR"] = str(tmp_path)
    command = [host, "--exit-at-frame", "1"]
    wav = tmp_path / "unsupported.wav"
    if from_env:
        env["SNESRECOMP_CAPTURE_WAV"] = str(wav)
    else:
        command += ["--capture-wav", str(wav)]
    result = subprocess.run(command, cwd=tmp_path, env=env, capture_output=True, timeout=10)
    assert result.returncode == 2 and b"WAV capture requires host resampler state" in result.stderr
    assert not wav.exists() and not (tmp_path / "tas-session.json").exists()
