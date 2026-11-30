/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sc2_host_work_timing.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>

extern "C" void sc2_ps5_log_stage(const char *) __attribute__((weak));

namespace {
struct Samples {
    std::atomic<uint64_t> count{0}, total_ns{0};
};
Samples samples[3];
/* DoWork entry does not yield: the owning host thread serializes these snapshots.
   Pipeline completions from another host thread use atomic counters. */
uint64_t last_audio_entry, previous_count[3], previous_total[3];
uint64_t latest_call_id, latest_poll_begin, latest_poll_return;
std::atomic<uint64_t> last_flush{0}, suppressed{0};
std::atomic<unsigned> reports{0};
constexpr uint64_t second_ns = 1000000000;
constexpr unsigned max_reports = 16;
}

extern "C" uint64_t sc2_host_work_now_ns(void)
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

extern "C" void sc2_host_work_record(unsigned kind, uint64_t begin, uint64_t end)
{
    if (kind >= 3 || end < begin) return;
    samples[kind].total_ns.fetch_add(end - begin, std::memory_order_relaxed);
    samples[kind].count.fetch_add(1, std::memory_order_relaxed);
}

extern "C" void sc2_host_work_begin_audio_poll(uint64_t call_id, uint64_t now)
{
    if (call_id == latest_call_id) latest_poll_begin = now;
}

extern "C" void sc2_host_work_end_audio_poll(uint64_t call_id, uint64_t now)
{
    // An older fiber can return after a newer call has already been entered.
    if (call_id == latest_call_id) latest_poll_return = now;
}

extern "C" Sc2HostAudioInterval sc2_host_work_audio_entry_v2(uint64_t now)
{
    Sc2HostAudioInterval interval{};
    interval.previous_entry_ns = last_audio_entry;
    interval.entry_ns = now;
    interval.call_id = ++latest_call_id;
    interval.preceding_poll_begin_ns = latest_poll_begin;
    interval.preceding_poll_return_ns = latest_poll_return;
    latest_poll_begin = latest_poll_return = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const uint64_t count = samples[i].count.load(std::memory_order_relaxed);
        const uint64_t total = samples[i].total_ns.load(std::memory_order_relaxed);
        interval.completed_count[i] = count - previous_count[i];
        interval.completed_total_ns[i] = total - previous_total[i];
        previous_count[i] = count;
        previous_total[i] = total;
    }
    last_audio_entry = now;
    return interval;
}

extern "C" void sc2_host_work_flush_v2(const Sc2HostAudioInterval *interval, uint64_t now)
{
    if (!interval || !interval->previous_entry_ns ||
        interval->entry_ns < interval->previous_entry_ns ||
        interval->entry_ns - interval->previous_entry_ns <= 100000000 ||
        !sc2_ps5_log_stage || reports.load(std::memory_order_relaxed) >= max_reports) return;
    uint64_t previous = last_flush.load(std::memory_order_relaxed);
    if (now < previous || now - previous < second_ns ||
        !last_flush.compare_exchange_strong(previous, now, std::memory_order_relaxed)) {
        suppressed.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (reports.fetch_add(1, std::memory_order_relaxed) >= max_reports) return;

    /* The interval is an automatic local on the DoWork fiber's stack. A poll
       may yield and another DoWork may complete first. Explicit interval and
       emission times preserve this distinction. Samples count operations that
       completed between the two entry snapshots, including their full elapsed
       time even if they started earlier. In-flight polls are not yet counted.
       Atomic count/total pairs are approximate under concurrent recording.
       Emit after the existing poll returns, outside audio locks. */
    const int saved_errno = errno;
    char line[480];
    std::snprintf(line, sizeof line,
        "host-audio-interval-ns from=%llu to=%llu emit=%llu gap=%llu "
        "pipeline=%llu/%llu pump=%llu/%llu poll=%llu/%llu suppressed=%llu fields=completed-count/full-duration "
        "preceding-poll=%llu/%llu",
        static_cast<unsigned long long>(interval->previous_entry_ns),
        static_cast<unsigned long long>(interval->entry_ns),
        static_cast<unsigned long long>(now),
        static_cast<unsigned long long>(interval->entry_ns - interval->previous_entry_ns),
        static_cast<unsigned long long>(interval->completed_count[0]),
        static_cast<unsigned long long>(interval->completed_total_ns[0]),
        static_cast<unsigned long long>(interval->completed_count[1]),
        static_cast<unsigned long long>(interval->completed_total_ns[1]),
        static_cast<unsigned long long>(interval->completed_count[2]),
        static_cast<unsigned long long>(interval->completed_total_ns[2]),
        static_cast<unsigned long long>(suppressed.exchange(0, std::memory_order_relaxed)),
        static_cast<unsigned long long>(interval->preceding_poll_begin_ns),
        static_cast<unsigned long long>(interval->preceding_poll_return_ns));
    sc2_ps5_log_stage(line);
    errno = saved_errno;
}
