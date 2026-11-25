/* SPDX-License-Identifier: GPL-3.0-or-later
   Exercise SC2's guest entry points with generated sample data. Build from
   the repo root with C11 (clang or zig cc) and -DSC2_PS5
   -DRECOMP_DSOUND_TEST_CLOCK -Ithird_party/doa2u-re/recomp-runtime.
   Link this file and runtime/dsound_buffer_adapter.c with dsound_buffer_model.c,
   xbox_adpcm.c, dsound_hrtf.c and dsound_mix_model.c from that include directory.
   On Unix also link libm. Running without arguments checks the PS5 behavior. */
#define main unused_doa_fixture_main
#define recomp_audio_output_submit original_fixture_submit
#include "dsound_buffer_adapter_test.c"
#undef recomp_audio_output_submit
#undef main
#include "../runtime/sc2_audio_effect_onset.h"

enum { BANK = 0x200000, BANK_STRIDE = 0x20000, VOICES = 4 };
static unsigned submissions[VOICES];
static unsigned finishes[VOICES];
static unsigned effect_calls;
static int baseline;

static int predictor(unsigned slot, unsigned block, unsigned channel)
{
    return 1000 + (int)slot * 23 + (int)(block % 97) * 41 + (int)channel;
}

void sc2_ps5_log_stage(const char *line) { (void)line; }
bool sc2_dsound_reverb_loaded(void) { return true; }
void recomp_audio_output_submit(uint32_t slot, const uint8_t *pcm, uint32_t bytes,
    uint32_t rate, uint32_t channels, uint32_t bits, int32_t volume)
{
    CHECK(slot < VOICES);
    ++submissions[slot];
    original_fixture_submit(slot, pcm, bytes, rate, channels, bits, volume);
}

void recomp_audio_output_submit_ps5_effect(uint32_t slot, const uint8_t *pcm, uint32_t bytes,
    uint32_t rate, uint32_t channels, uint32_t bits, int32_t volume)
{
    ++effect_calls;
    recomp_audio_output_submit(slot, pcm, bytes, rate, channels, bits, volume);
}

void recomp_audio_output_finish_ps5_effect(uint32_t slot)
{
    CHECK(slot < VOICES && submissions[slot]);
    ++finishes[slot];
}

static void begin(unsigned channels)
{
    fixture(0x69, (uint16_t)channels, 0);
    memset(submissions, 0, sizeof submissions);
    memset(finishes, 0, sizeof finishes);
    effect_calls = 0;
}

static uint32_t start(unsigned slot, unsigned channels, unsigned blocks,
                      uint32_t rate, uint32_t flags)
{
    CHECK(CALL(0x162da7, DEVICE, DESC, OUTPUT, 0) == 0);
    uint32_t handle = read32(OUTPUT);
    uint32_t address = BANK + BANK_STRIDE * slot;
    uint32_t size = blocks * channels * 36;
    CHECK(size <= BANK_STRIDE);
    memset(recomp_memory(address, size), 0, size);
    for (unsigned block = 0; block < blocks; ++block)
        for (unsigned channel = 0; channel < channels; ++channel)
            write16(address + block * channels * 36 + channel * 4,
                    (uint16_t)predictor(slot, block, channel));
    CHECK(CALL(0x162815, handle, address, size) == 0);
    CHECK(CALL(0x1622c7, handle, rate) == 0);
    CHECK(CALL(0x161dcd, handle, 0, 0, flags) == 0);
    return handle;
}

static uint32_t status_of(uint32_t handle)
{
    CHECK(CALL(0x161e4d, handle, OUTPUT) == 0);
    return read32(OUTPUT);
}

static void expect_pcm(unsigned slot, unsigned channels, unsigned first, unsigned frames)
{
    CHECK(output.channels == channels && output.bits == 16);
    CHECK(output.bytes == frames * channels * 2);
    for (unsigned frame = 0; frame < frames; ++frame) {
        for (unsigned channel = 0; channel < channels; ++channel) {
            int16_t value;
            memcpy(&value, output.pcm + (frame * channels + channel) * 2, sizeof value);
            CHECK(value == predictor(slot, (first + frame) / 64, channel));
        }
    }
}

static void four_effects(void)
{
    uint32_t handles[VOICES];
    begin(1);
    for (unsigned i = 0; i < VOICES; ++i)
        handles[i] = start(i, 1, 2, 1000, RECOMP_DSOUND_PLAY_FROMSTART);
    now = 205;
    for (unsigned i = 0; i < VOICES; ++i) {
        CHECK(status_of(handles[i]) == 0);
        CHECK(submissions[i] == (baseline ? 0u : 1u));
        if (!baseline) expect_pcm(i, 1, 105, 23);
        CHECK(status_of(handles[i]) == 0);
        CHECK(submissions[i] == (baseline ? 0u : 1u));
        CHECK(finishes[i] == (baseline ? 0u : 1u));
    }
    CHECK(output_calls == (baseline ? 0u : VOICES));
    CHECK(effect_calls == (baseline ? 0u : VOICES));
    now += 100;
    recomp_dsound_buffers_pump();
    CHECK(output_calls == (baseline ? 0u : VOICES));
}

static void boundaries_and_replay(void)
{
    begin(2);
    uint32_t h = start(0, 2, 8, 1000, 0);
    now = 100;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 2, 0, 100);
    now = 201;  /* 101 ms gap from a nonzero cursor. */
    CHECK(status_of(h) == 1);
    if (!baseline) expect_pcm(0, 2, 101, 100);
    CHECK(output_calls == (baseline ? 1u : 2u));
    now += 10;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 2, 201, 10);
    CHECK(CALL(0x161df1, h) == 0);
    CHECK(CALL(0x161dcd, h, 0, 0, RECOMP_DSOUND_PLAY_FROMSTART) == 0);
    now += 10;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 2, 0, 10);
    now += 9000;
    unsigned before = output_calls;
    CHECK(status_of(h) == 0 && output_calls == before);
}

/* Match the non-looping voice in slot 1's 205ms capture. Its recorded
   decoded cursor was 166 bytes. Synthetic contents and the unrecorded
   fractional remainder here are controlled by the 66ms first service. */
static void recorded_voice_shape(void)
{
    begin(1);
    uint32_t h = start(0, 1, 512, 1259, RECOMP_DSOUND_PLAY_FROMSTART);
    now = 66;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 1, 0, 83);
    now = 271;
    CHECK(status_of(h) == 1);
    CHECK(output_calls == (baseline ? 1u : 2u));
    if (!baseline) expect_pcm(0, 1, 215, 126);
    now = 272;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 1, 341, 1);
}

static void natural_end(void)
{
    begin(1);
    uint32_t h = start(0, 1, 1, 1000, RECOMP_DSOUND_PLAY_FROMSTART);
    now = 158;  /* Only frames 58 through 63 are in the service window. */
    CHECK(status_of(h) == 0);
    if (!baseline) expect_pcm(0, 1, 58, 6);
    CHECK(finishes[0] == (baseline ? 0u : 1u));
    CHECK(status_of(h) == 0);
    CHECK(CALL(0x161df1, h) == 0);
    CHECK(finishes[0] == (baseline ? 0u : 1u));

    begin(1);
    h = start(0, 1, 1, 1000, 0);
    now = 164;  /* The last frame ended before any recoverable data. */
    CHECK(status_of(h) == 0 && !submissions[0] && !finishes[0]);

    begin(1);
    h = start(0, 1, 1, 1000, 0);
    now = 10;
    CHECK(status_of(h) == 1 && submissions[0] == 1 && !finishes[0]);
    CHECK(CALL(0x161df1, h) == 0);
    CHECK(status_of(h) == 0 && !finishes[0]);

    begin(1);
    h = start(0, 1, 1, 1000, 0);
    for (unsigned i = 0; i < 4; ++i) {
        now += 10;
        CHECK(CALL(0x161dcd, h, 0, 0, RECOMP_DSOUND_PLAY_FROMSTART) == 0);
        CHECK(status_of(h) == 1 && !finishes[0]);
    }
    now += 64;
    CHECK(status_of(h) == 0 && finishes[0] == (baseline ? 0u : 1u));
    CHECK(CALL(0x161dcd, h, 0, 0, RECOMP_DSOUND_PLAY_FROMSTART) == 0);
    now += 64;
    CHECK(status_of(h) == 0 && finishes[0] == (baseline ? 0u : 2u));
}

static void bounded_loop(void)
{
    begin(1);
    uint32_t h = start(0, 1, 8, 1000, RECOMP_DSOUND_PLAY_LOOPING);
    /* Source blocks [1,3) loop. A seek to block 7 normalizes to block 1. */
    CHECK(CALL(0x161e2d, h, 36, 72) == 0);
    CHECK(CALL(0x161e89, h, 7 * 36) == 0);
    CHECK(status_of(h) == 5 && submissions[0] == 0);
    now = 1;
    CHECK(status_of(h) == 5);
    expect_pcm(0, 1, 64, 1);
    now = 100;
    recomp_dsound_buffers_pump();
    expect_pcm(0, 1, 65, 99);
    now = 180;
    recomp_dsound_buffers_pump();
    CHECK(output.bytes == 80 * 2);
    for (unsigned i = 0; i < 80; ++i) {
        int16_t value;
        memcpy(&value, output.pcm + i * 2, sizeof value);
        CHECK(value == predictor(0, i < 28 ? 2 : 1, 0));
    }
    CHECK(!finishes[0]);
    CHECK(CALL(0x161e09, h, 0, 0, 2) == 0);  /* Release the loop into the tail. */
    now = 260;
    CHECK(status_of(h) == 1);
    expect_pcm(0, 1, 116, 80);
    CHECK(!finishes[0]);
}

static void streaming_and_maximum(void)
{
    begin(1);
    uint32_t h = start(0, 1, 2, 1000, RECOMP_DSOUND_PLAY_LOOPING);
    now = 205;
    CHECK(status_of(h) == 5 && output_calls == 0);
    now += 8;
    recomp_dsound_buffers_pump();
    CHECK(output_calls == 1);
    CHECK(effect_calls == 0);
    expect_pcm(0, 1, 77, 8);

    begin(2);
    h = start(0, 2, 450, 200000, 0);
    now = 101;
    CHECK(status_of(h) == 1);
    if (!baseline) expect_pcm(0, 2, 200, 20000);
    CHECK(output_calls == (baseline ? 0u : 1u));
    CHECK(effect_calls == (baseline ? 0u : 1u));

    fixture(1, 1, 0); /* Ordinary PCM retains its installed late-service behavior. */
    effect_calls = 0;
    CHECK(CALL(0x162da7, DEVICE, DESC, OUTPUT, 0) == 0);
    h = read32(OUTPUT);
    CHECK(CALL(0x162815, h, BANK, 2000) == 0);
    CHECK(CALL(0x161dcd, h, 0, 0, 0) == 0);
    now = 205;
    CHECK(status_of(h) == 1 && output_calls == 0);
    now += 10;
    recomp_dsound_buffers_pump();
    CHECK(output_calls == 1 && effect_calls == 0);
}

int main(int argc, char **argv)
{
    baseline = argc == 2 && strcmp(argv[1], "baseline") == 0;
    four_effects();
    boundaries_and_replay();
    recorded_voice_shape();
    natural_end();
    bounded_loop();
    streaming_and_maximum();
    recomp_dsound_buffers_reset();
    CHECK(allocated == freed);
    printf("PASS %s: 205ms/128ms four-voice case: %s; 1259Hz voice shape, natural end, explicit stop, loop region, PCM and 200kHz stereo bounds\n",
           baseline ? "legacy behavior" : "PS5 behavior", baseline ? "0 samples" : "4 x 23 verified nonzero frames");
    return 0;
}
