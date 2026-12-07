#pragma once

#include <cstdint>

namespace uf::platform {

class ProcessMetrics {
public:
    ProcessMetrics();

    void Sample();

    [[nodiscard]] std::uint64_t working_set_bytes() const noexcept;
    [[nodiscard]] std::uint64_t private_bytes() const noexcept;
    [[nodiscard]] double cpu_percent() const noexcept;

private:
    std::uint64_t last_process_time_100ns_ = 0;
    std::uint64_t last_sample_tick_ms_ = 0;
    std::uint64_t working_set_bytes_ = 0;
    std::uint64_t private_bytes_ = 0;
    double cpu_percent_ = 0.0;
    unsigned int processor_count_ = 1;
};

} // namespace uf::platform
