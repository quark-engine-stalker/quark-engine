#pragma once

#include <cstdint>
#include "quark_feature_settings.h"

namespace quark_memory
{
constexpr std::uint32_t pressure_poll_interval_ms = 2000;
constexpr std::uint32_t inactive_weather_idle_ms = 60000;

constexpr std::uint32_t active_weather_idle_ms(bool pressure)
{
    return pressure ? 30000 : 180000;
}

inline bool enabled()
{
    return quark_features::memory_management.load(std::memory_order_relaxed) &&
        quark_features::memory_management_allowed();
}

constexpr bool under_pressure(std::uint64_t total_mib, std::uint64_t available_mib,
    std::uint64_t commit_headroom_mib, bool was_under_pressure)
{
    const std::uint64_t tenth = total_mib / 10;
    const std::uint64_t physical_floor = tenth < 512 ? 512 : tenth > 3072 ? 3072 : tenth;
    const std::uint64_t hysteresis = was_under_pressure ? 512 : 0;
    return available_mib <= physical_floor + hysteresis || commit_headroom_mib <= 768 + hysteresis;
}
}
