#include "platform/windows/process_metrics.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>

namespace uf::platform {
namespace {

std::uint64_t filetime_ticks(const FILETIME& value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return ticks.QuadPart;
}

} // namespace

ProcessMetrics::ProcessMetrics() {
    processor_count_ = std::max<DWORD>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    Sample();
    cpu_percent_ = 0.0;
}

void ProcessMetrics::Sample() {
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) != FALSE) {
        const std::uint64_t process_time = filetime_ticks(kernel) + filetime_ticks(user);
        const std::uint64_t now = GetTickCount64();
        if (last_sample_tick_ms_ != 0 && now > last_sample_tick_ms_ &&
            process_time >= last_process_time_100ns_) {
            const double elapsed_ms = static_cast<double>(now - last_sample_tick_ms_);
            const double used_ms =
                static_cast<double>(process_time - last_process_time_100ns_) / 10000.0;
            const double overall = (used_ms / elapsed_ms) * 100.0 /
                                   static_cast<double>(processor_count_);
            cpu_percent_ = std::clamp(overall, 0.0, 100.0);
        }
        last_process_time_100ns_ = process_time;
        last_sample_tick_ms_ = now;
    }

    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                             sizeof(counters)) != FALSE) {
        working_set_bytes_ = counters.WorkingSetSize;
        private_bytes_ = counters.PrivateUsage;
    }
}

std::uint64_t ProcessMetrics::working_set_bytes() const noexcept {
    return working_set_bytes_;
}

std::uint64_t ProcessMetrics::private_bytes() const noexcept {
    return private_bytes_;
}

double ProcessMetrics::cpu_percent() const noexcept {
    return cpu_percent_;
}

} // namespace uf::platform
