// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "win_event.hpp"
#include "audio_telemetry.hpp"
#include <atomic>
#include <chrono>

namespace xone {
class SessionWake {
    using Clock=std::chrono::steady_clock;
    WinEvent event_{false};
    XONE_AUDIO_TELEMETRY(std::atomic<Clock::duration::rep> first_{};)
public:
    // Call after publishing work. Auto-reset preserves a signal delivered
    // between any queue check and the next wait.
    void notify() noexcept {
        XONE_AUDIO_TELEMETRY(
            auto unset=Clock::duration::rep{};
            first_.compare_exchange_strong(unset,Clock::now().time_since_epoch().count(),std::memory_order_relaxed);
        )
        event_.signal();
    }
    HANDLE event()const noexcept{return event_.get();}
#if XONE_ENABLE_AUDIO_TELEMETRY
    Clock::time_point take_timestamp() noexcept {
        return Clock::time_point{Clock::duration{first_.exchange(0,std::memory_order_relaxed)}};
    }
#endif
};
}
