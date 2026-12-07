// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "diagnostic_log.hpp"
#include "audio_telemetry.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <optional>

namespace xone {
using SchedulingClock=std::chrono::steady_clock;

struct SchedulingDelay {
    uint64_t count=0,max_us=0;
    std::array<uint64_t,6> over{};

    void observe(SchedulingClock::time_point from,SchedulingClock::time_point to)noexcept{
        if(from==SchedulingClock::time_point{} || to<from)return;
        const auto elapsed=to-from;
        ++count;
        max_us=std::max(max_us,static_cast<uint64_t>(std::chrono::ceil<std::chrono::microseconds>(elapsed).count()));
        constexpr std::array thresholds={1,2,4,8,16,32};
        for(size_t i=0;i<over.size() && elapsed>std::chrono::milliseconds(thresholds[i]);++i)++over[i];
    }
    Json json()const{
        return {{"Count",count},{"MaxUs",max_us},{"Over1ms",over[0]},{"Over2ms",over[1]},
            {"Over4ms",over[2]},{"Over8ms",over[3]},{"Over16ms",over[4]},{"Over32ms",over[5]}};
    }
};

#if XONE_ENABLE_AUDIO_TELEMETRY
inline std::optional<uint64_t> thread_cpu_100ns(HANDLE thread)noexcept{
    FILETIME created{},exited{},kernel{},user{};
    if(!thread || !GetThreadTimes(thread,&created,&exited,&kernel,&user))return std::nullopt;
    return (uint64_t(kernel.dwHighDateTime)<<32 | kernel.dwLowDateTime)+
        (uint64_t(user.dwHighDateTime)<<32 | user.dwLowDateTime);
}
#endif
}
