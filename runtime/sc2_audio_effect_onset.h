/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Owner-thread submission explicitly classified by the DSound adapter as
   decoded nonlooping ADPCM. Only a fresh voice's initial silence is omitted. */
void recomp_audio_output_submit_ps5_effect(
    uint32_t slot, const uint8_t *pcm, uint32_t bytes,
    uint32_t sample_rate, uint32_t channels, uint32_t bits_per_sample,
    int32_t volume_hundredth_db);
/* Marks the last submitted samples of a naturally completed ADPCM voice. */
void recomp_audio_output_finish_ps5_effect(uint32_t slot);
#ifdef __cplusplus
}
#endif
