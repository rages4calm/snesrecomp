#include "mod_audio.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The isolated mixer test supplies the host serialization hooks. */
void RtlApuLock(void) {}
void RtlApuUnlock(void) {}

static void test_noop_and_mono(void) {
    int16_t out[4] = { 11, -12, 13, -14 };
    snes_mod_audio_mix(out, 2, 32040, 2);
    assert(out[0] == 11 && out[1] == -12 && out[2] == 13 && out[3] == -14);

    const int16_t pcm[] = { 1000, -1000 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        pcm, 2, 32040, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip != SNES_MOD_AUDIO_CLIP_INVALID);
    assert(snes_mod_audio_play(clip, 50));
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 2, 32040, 2);
    assert(out[0] == 500 && out[1] == 500);
    assert(out[2] == -500 && out[3] == -500);
    snes_mod_audio_unregister(clip);
}

static void test_overlap_and_saturation(void) {
    const int16_t pcm[] = { 1000 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        pcm, 1, 32040, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip);
    assert(snes_mod_audio_play(clip, 100));
    assert(snes_mod_audio_play(clip, 100));
    int16_t out[2] = { 100, -100 };
    snes_mod_audio_mix(out, 1, 32040, 2);
    assert(out[0] == 2100 && out[1] == 1900);
    snes_mod_audio_unregister(clip);

    const int16_t loud[] = { 30000 };
    clip = snes_mod_audio_register_pcm_s16(
        loud, 1, 32040, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip && snes_mod_audio_play(clip, 200) && snes_mod_audio_play(clip, 200));
    out[0] = -1; out[1] = 1;
    snes_mod_audio_mix(out, 1, 32040, 2);
    assert(out[0] == 32767 && out[1] == 32767);
    snes_mod_audio_unregister(clip);
}

static void test_rate_conversion_and_stereo(void) {
    const int16_t ramp[] = { 0, 1000, 2000 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        ramp, 3, 8000, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip && snes_mod_audio_play(clip, 100));
    int16_t out[8] = {};
    snes_mod_audio_mix(out, 4, 16000, 2);
    assert(out[0] == 0 && out[2] == 500 && out[4] == 1000 && out[6] == 1500);
    assert(out[1] == 0 && out[3] == 500 && out[5] == 1000 && out[7] == 1500);
    snes_mod_audio_unregister(clip);

    const int16_t stereo[] = { 1200, -900 };
    clip = snes_mod_audio_register_pcm_s16(
        stereo, 1, 32040, SNES_MOD_AUDIO_CHANNELS_STEREO);
    assert(clip && snes_mod_audio_play(clip, 100));
    int16_t stereo_out[2] = {};
    snes_mod_audio_mix(stereo_out, 1, 32040, 2);
    assert(stereo_out[0] == 1200 && stereo_out[1] == -900);
    snes_mod_audio_unregister(clip);
}

static void test_stop_and_unregister(void) {
    const int16_t pcm[] = { 1234, 1234 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        pcm, 2, 32040, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip && snes_mod_audio_play(clip, 100));
    uint32_t generation = snes_mod_audio_reset_generation();
    snes_mod_audio_stop_all();
    assert(snes_mod_audio_reset_generation() == generation + 1u);
    int16_t out[2] = {};
    snes_mod_audio_mix(out, 1, 32040, 2);
    assert(out[0] == 0 && out[1] == 0);
    assert(snes_mod_audio_play(clip, 100));
    snes_mod_audio_unregister(clip);
    assert(!snes_mod_audio_play(clip, 100));
    snes_mod_audio_mix(out, 1, 32040, 2);
    assert(out[0] == 0 && out[1] == 0);
}

static void test_voices_and_loops(void) {
    const int16_t pcm[] = { 100, 200, 300, 400 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        pcm, 4, 32040, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip);
    /* Loop frames 1..3 (exclusive end): 200,300,200,300,... */
    SNESModAudioVoice loop = snes_mod_audio_play_loop(clip, 100, 1, 3);
    assert(loop != SNES_MOD_AUDIO_VOICE_INVALID);
    assert(snes_mod_audio_voice_active(loop));
    int16_t out[12] = {};
    snes_mod_audio_mix(out, 6, 32040, 2);
    /* Phase starts at 0 -> first frame is 100, then wraps inside 1..3. */
    assert(out[0] == 100 && out[2] == 200 && out[4] == 300 && out[6] == 200 &&
           out[8] == 300 && out[10] == 200);
    assert(snes_mod_audio_voice_active(loop));
    /* Gain change applies live. */
    assert(snes_mod_audio_set_voice_gain(loop, 50));
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 1, 32040, 2);
    assert(out[0] == 150 || out[0] == 100); /* 300*0.5 or 200*0.5 */
    /* Pitch: double speed skips every other frame. */
    assert(snes_mod_audio_set_voice_pitch(loop, 2048));
    snes_mod_audio_set_voice_gain(loop, 100);
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 4, 32040, 2);
    for (int i = 0; i < 4; i++) assert(out[i * 2] == 200 || out[i * 2] == 300);
    snes_mod_audio_stop_voice(loop);
    assert(!snes_mod_audio_voice_active(loop));
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 2, 32040, 2);
    assert(out[0] == 0 && out[2] == 0);
    /* One-shot voice handle expires by itself. */
    SNESModAudioVoice shot = snes_mod_audio_play_voice(clip, 100);
    assert(shot && snes_mod_audio_voice_active(shot));
    snes_mod_audio_mix(out, 8, 32040, 2);
    assert(!snes_mod_audio_voice_active(shot));
    assert(!snes_mod_audio_set_voice_gain(shot, 10));
    /* Stale handles from a reused slot are rejected. */
    SNESModAudioVoice again = snes_mod_audio_play_voice(clip, 100);
    assert(again != shot);
    snes_mod_audio_stop_voice(shot); /* must not stop `again` */
    assert(snes_mod_audio_voice_active(again));
    snes_mod_audio_stop_all();
    snes_mod_audio_unregister(clip);
}


/* ── Streaming voices ─────────────────────────────────────────────────── */

typedef struct RampSource {
    int32_t next;      /* value of the next frame produced */
    int64_t produced;  /* frames handed out */
    int limit;         /* frames still allowed; -1 = unlimited */
    int end;           /* return -1 on the next pull */
    int calls;
    uint32_t channels;
} RampSource;

static int ramp_pull(void *user, int16_t *dst, int max_frames) {
    RampSource *r = (RampSource *)user;
    r->calls++;
    if (r->end) return -1;
    int n = max_frames;
    if (r->limit >= 0 && n > r->limit) n = r->limit;
    for (int i = 0; i < n; ++i) {
        for (uint32_t c = 0; c < r->channels; ++c)
            dst[(size_t)i * r->channels + c] =
                (int16_t)(c == 0 ? r->next : -r->next);
        r->next = (r->next + 1) % 30000;
    }
    if (r->limit >= 0) r->limit -= n;
    r->produced += n;
    return n;
}

static void test_stream_same_rate(void) {
    RampSource r = { .limit = -1, .channels = 2 };
    SNESModAudioStream s = snes_mod_audio_play_stream(ramp_pull, &r, 48000, 2, 100);
    assert(s != SNES_MOD_AUDIO_STREAM_INVALID && snes_mod_audio_stream_active(s));
    int16_t out[2000 * 2];
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 2000, 48000, 2);
    for (int i = 0; i < 2000; ++i) assert(out[i * 2] == i && out[i * 2 + 1] == -i);
    /* Continuity across blocks and refills. */
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 2000, 48000, 2);
    for (int i = 0; i < 2000; ++i) assert(out[i * 2] == 2000 + i);
    assert(snes_mod_audio_stream_underruns(s) == 0);
    /* Clips' stop_all leaves streams alone. */
    snes_mod_audio_stop_all();
    assert(snes_mod_audio_stream_active(s));
    snes_mod_audio_stop_stream(s);
    assert(!snes_mod_audio_stream_active(s));
    const int calls = r.calls;
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 100, 48000, 2);
    assert(r.calls == calls && out[0] == 0 && out[198] == 0);
}

static void test_stream_resample_ramp(void) {
    /* 32 kHz mono ramp onto 48 kHz stereo: output n is source n*2/3. */
    RampSource r = { .limit = -1, .channels = 1 };
    SNESModAudioStream s = snes_mod_audio_play_stream(ramp_pull, &r, 32000, 1, 100);
    assert(s);
    static int16_t out[4800 * 2];
    int done = 0;
    while (done < 4800) {   /* odd block sizes, like a real device */
        const int n = done + 333 > 4800 ? 4800 - done : 333;
        memset(out + done * 2, 0, (size_t)n * 4);
        snes_mod_audio_mix(out + done * 2, n, 48000, 2);
        done += n;
    }
    for (int i = 0; i < 4800; ++i) {
        const double want = i * 32000.0 / 48000.0;
        assert(out[i * 2] == out[i * 2 + 1]);
        assert(fabs(out[i * 2] - want) <= 1.0);
    }
    /* It consumed what it played (plus at most one buffer of read-ahead). */
    assert(r.produced >= 3200 && r.produced <= 3200 + 513 + 1);
    snes_mod_audio_stop_stream(s);
}

typedef struct SineSource {
    double phase, step;
} SineSource;

static int sine_pull(void *user, int16_t *dst, int max_frames) {
    SineSource *src = (SineSource *)user;
    for (int i = 0; i < max_frames; ++i) {
        dst[i] = (int16_t)lrint(10000.0 * sin(src->phase));
        src->phase += src->step;
    }
    return max_frames;
}

static void test_stream_resample_sine(void) {
    /* A 1 kHz tone at 32040 Hz (the S-DSP rate) arrives at 44.1 kHz with the
     * same frequency and an error well under 1% of full scale. */
    const double pi = 3.14159265358979323846;
    SineSource src = { 0.0, 2.0 * pi * 1000.0 / 32040.0 };
    SNESModAudioStream s = snes_mod_audio_play_stream(sine_pull, &src, 32040, 1, 100);
    assert(s);
    static int16_t out[44100];
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 44100, 44100, 1);
    double worst = 0;
    const uint64_t step = ((uint64_t)32040 << 32) / 44100;
    for (int i = 0; i < 44100; ++i) {
        const double t = (double)(step * (uint64_t)i) / 4294967296.0; /* source frames */
        const double want = 10000.0 * sin(2.0 * pi * 1000.0 / 32040.0 * t);
        const double err = fabs(out[i] - want);
        if (err > worst) worst = err;
    }
    /* Linear interpolation of a 1 kHz tone at 32 kHz: at most
     * A * (w^2/8) = 10000 * 0.0385/8 ~ 48, plus rounding. */
    assert(worst < 60.0);
    snes_mod_audio_stop_stream(s);
}

static void test_stream_underrun_end_and_gain(void) {
    RampSource r = { .limit = 10, .channels = 1, .next = 100 };
    SNESModAudioStream s = snes_mod_audio_play_stream(ramp_pull, &r, 48000, 1, 100);
    assert(s);
    int16_t out[64];
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 32, 48000, 1);
    /* Nine frames play (the tenth waits for its neighbour), then silence. */
    for (int i = 0; i < 9; ++i) assert(out[i] == 100 + i);
    for (int i = 9; i < 32; ++i) assert(out[i] == 0);
    assert(snes_mod_audio_stream_active(s));
    assert(snes_mod_audio_stream_underruns(s) == 23);
    /* Data arrives again: playback resumes where it held. */
    r.limit = -1;
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 4, 48000, 1);
    assert(out[0] == 109 && out[1] == 110 && out[3] == 112);
    /* A gain change ramps over the next block, then holds. */
    assert(snes_mod_audio_set_stream_gain(s, 0));
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 4, 48000, 1);
    assert(out[0] > 0 && out[3] == 0 && out[1] >= out[2]);
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix(out, 4, 48000, 1);
    assert(out[0] == 0 && out[3] == 0);
    /* Clips are not mixed by mix_streams; streams are. */
    const int16_t pcm[] = { 1000, 1000, 1000, 1000 };
    SNESModAudioClip clip = snes_mod_audio_register_pcm_s16(
        pcm, 4, 48000, SNES_MOD_AUDIO_CHANNELS_MONO);
    assert(clip && snes_mod_audio_play(clip, 100));
    snes_mod_audio_set_stream_gain(s, 100);
    snes_mod_audio_mix_streams(out, 1, 48000, 1);  /* ramps 0 -> 100 */
    memset(out, 0, sizeof(out));
    snes_mod_audio_mix_streams(out, 2, 48000, 1);
    assert(out[0] > 0 && out[0] < 1000);
    snes_mod_audio_stop_all();
    snes_mod_audio_unregister(clip);
    /* A negative pull ends the stream (once its buffered frames have
     * played) and frees the slot. */
    r.end = 1;
    for (int block = 0; block < 16 && snes_mod_audio_stream_active(s); ++block) {
        memset(out, 0, sizeof(out));
        snes_mod_audio_mix(out, 64, 48000, 1);
    }
    assert(!snes_mod_audio_stream_active(s));
    assert(!snes_mod_audio_set_stream_gain(s, 50));
}

static void test_stream_slots_and_arguments(void) {
    RampSource r = { .limit = -1, .channels = 2 };
    assert(!snes_mod_audio_play_stream(NULL, &r, 32000, 2, 100));
    assert(!snes_mod_audio_play_stream(ramp_pull, &r, 7999, 2, 100));
    assert(!snes_mod_audio_play_stream(ramp_pull, &r, 32000, 3, 100));
    SNESModAudioStream h[SNES_MOD_AUDIO_MAX_STREAMS];
    for (int i = 0; i < SNES_MOD_AUDIO_MAX_STREAMS; ++i) {
        h[i] = snes_mod_audio_play_stream(ramp_pull, &r, 32000, 2, 100);
        assert(h[i]);
    }
    assert(!snes_mod_audio_play_stream(ramp_pull, &r, 32000, 2, 100));
    snes_mod_audio_stop_stream(h[1]);
    SNESModAudioStream again = snes_mod_audio_play_stream(ramp_pull, &r, 32000, 2, 100);
    assert(again && again != h[1]);
    snes_mod_audio_stop_stream(h[1]);      /* stale: must not stop `again` */
    assert(snes_mod_audio_stream_active(again));
    for (int i = 0; i < SNES_MOD_AUDIO_MAX_STREAMS; ++i) snes_mod_audio_stop_stream(h[i]);
    snes_mod_audio_stop_stream(again);
}

int main(void) {
    test_voices_and_loops();
    test_noop_and_mono();
    test_overlap_and_saturation();
    test_rate_conversion_and_stereo();
    test_stop_and_unregister();
    test_stream_same_rate();
    test_stream_resample_ramp();
    test_stream_resample_sine();
    test_stream_underrun_end_and_gain();
    test_stream_slots_and_arguments();
    puts("mod audio tests passed");
    return 0;
}
