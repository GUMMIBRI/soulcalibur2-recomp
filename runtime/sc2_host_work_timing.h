/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum Sc2HostWorkKind {
    SC2_HOST_PIPELINE_API,
    SC2_HOST_AUDIO_PUMP,
    SC2_HOST_AUDIO_POLL,
    SC2_HOST_WORK_KINDS
};

uint64_t sc2_host_work_now_ns(void);
void sc2_host_work_record(unsigned kind, uint64_t begin, uint64_t end);
typedef struct Sc2HostAudioInterval {
    uint64_t previous_entry_ns, entry_ns;
    uint64_t completed_count[3], completed_total_ns[3];
    uint64_t call_id, preceding_poll_begin_ns, preceding_poll_return_ns;
} Sc2HostAudioInterval;
/* Version both entry points that exchange this structure. An older adapter
   must not link against the enlarged by-value return. */
Sc2HostAudioInterval sc2_host_work_audio_entry_v2(uint64_t now);
void sc2_host_work_begin_audio_poll(uint64_t call_id, uint64_t now);
void sc2_host_work_end_audio_poll(uint64_t call_id, uint64_t now);
void sc2_host_work_flush_v2(const Sc2HostAudioInterval *interval, uint64_t now);

#ifdef __cplusplus
}
#endif
