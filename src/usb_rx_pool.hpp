// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "win_event.hpp"
#include "audio_telemetry.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace xone {
inline constexpr unsigned default_usb_rx_depth=4, max_usb_rx_depth=8;
inline constexpr size_t usb_rx_buffer_size=0x8400;

inline std::optional<unsigned> parse_usb_rx_depth(std::wstring_view value){
    if(value==L"1")return 1;
    if(value==L"2")return 2;
    if(value==L"4")return 4;
    if(value==L"8")return 8;
    return {};
}

struct UsbRxStats {
    std::atomic_uint64_t depth{},submission_errors{},drain_errors{};
    XONE_AUDIO_TELEMETRY(std::atomic_uint64_t min_pending{},empty_runs{},max_rearm_us{},max_dispatch_us{};)
};

// Owned by one Receiver. WinUSB queues per pipe with RAW_IO disabled; retire
// in submission order even if a later OVERLAPPED is already signaled.
template<class Api> class UsbRxPool {
    using Clock=std::chrono::steady_clock;
    struct Slot {
        UsbOperation operation;
        std::unique_ptr<uint8_t[]> buffer{new uint8_t[usb_rx_buffer_size]};
        bool pending=false;
        DWORD error=ERROR_SUCCESS;
    };
    struct SignalStop {
        const WinEvent &event;
        void operator()()const noexcept{event.signal();}
    };
    Api api_;
    UsbRxStats &stats_;
    unsigned depth_,head_=0;
    std::array<std::optional<Slot>,max_usb_rx_depth> slots_;
    std::unique_ptr<uint8_t[]> completed_{new uint8_t[usb_rx_buffer_size]};
    WinEvent stop_event_{true};
    std::stop_token stop_;
    std::stop_callback<SignalStop> signal_stop_;
    bool submission_failed_=false;
    XONE_AUDIO_TELEMETRY(bool empty_run_=false;)

    DWORD submit(Slot &slot) noexcept {
        auto error=slot.operation.reset();
        if(!error)error=api_.submit(slot.operation.io,slot.buffer.get(),usb_rx_buffer_size);
        slot.pending=error==ERROR_IO_PENDING;
        slot.error=slot.pending?ERROR_SUCCESS:error;
        if(slot.error){++stats_.submission_errors;submission_failed_=true;}
        return slot.error;
    }
    void drain() noexcept {
        for(auto &slot:slots_)if(slot && slot->pending){
            const auto error=api_.cancel(slot->operation.io);
            if(error!=ERROR_SUCCESS && error!=ERROR_NOT_FOUND)++stats_.drain_errors;
        }
        for(auto &slot:slots_)if(slot && slot->pending){
            ULONG ignored=0;
            const auto error=api_.finish(slot->operation.io,ignored);
            if(error!=ERROR_SUCCESS && error!=ERROR_OPERATION_ABORTED)++stats_.drain_errors;
            slot->pending=false;
        }
    }
#if XONE_ENABLE_AUDIO_TELEMETRY
    void sample_pending() noexcept {
        uint64_t count=0;
        for(unsigned i=0;i<depth_;++i)
            if(slots_[i]->pending && api_.in_flight(slots_[i]->operation.io))++count;
        stats_.min_pending.store(std::min(stats_.min_pending.load(std::memory_order_relaxed),count),std::memory_order_relaxed);
        if(count==0 && !empty_run_)++stats_.empty_runs;
        empty_run_=count==0;
    }
#endif
public:
    struct Read {std::span<const uint8_t> bytes;Clock::time_point observed;};

    UsbRxPool(Api api,unsigned depth,UsbRxStats &stats,std::stop_token stop)
        :api_(std::move(api)),stats_(stats),depth_(depth),stop_(stop),signal_stop_(stop_,SignalStop{stop_event_}){
        if(depth_==0 || depth_>max_usb_rx_depth)throw std::invalid_argument("Invalid USB RX depth");
        for(unsigned i=0;i<depth_;++i)slots_[i].emplace();
        if(stop_.stop_requested())return;
        stats_.depth=depth_;
        XONE_AUDIO_TELEMETRY(stats_.min_pending=depth_;)
        for(unsigned i=0;i<depth_ && !stop_.stop_requested();++i){
            if(const auto error=submit(*slots_[i])){
                drain();
                throw std::system_error(error,std::system_category(),"Submit USB read");
            }
        }
    }
    ~UsbRxPool(){drain();}
    UsbRxPool(const UsbRxPool &)=delete;
    UsbRxPool &operator=(const UsbRxPool &)=delete;

    // The returned span stays valid until the next call. Switching buffers
    // before rearming leaves a full read depth while the caller parses it.
    std::optional<Read> next(){
        if(stop_.stop_requested())return {};
        auto &slot=*slots_[head_];
        if(slot.error)throw std::system_error(slot.error,std::system_category(),"Rearm USB read");
        if(slot.pending){
            const HANDLE handles[]={stop_event_.get(),slot.operation.io.hEvent};
            const auto ready=WaitForMultipleObjects(2,handles,FALSE,INFINITE);
            if(ready==WAIT_OBJECT_0 || stop_.stop_requested())return {};
            if(ready!=WAIT_OBJECT_0+1)
                throw std::system_error(GetLastError(),std::system_category(),"Wait for USB read");
        }
        ULONG bytes=0;
        const auto error=api_.finish(slot.operation.io,bytes);
        const auto observed=Clock::now();
        slot.pending=false;
        if(stop_.stop_requested())return {};
        if(error)throw std::system_error(error,std::system_category(),"Complete USB read");
        if(bytes>usb_rx_buffer_size)throw std::runtime_error("Invalid USB read length");

        XONE_AUDIO_TELEMETRY(sample_pending();)
        completed_.swap(slot.buffer);
        if(!submission_failed_ && !stop_.stop_requested()){
            submit(slot);
            XONE_AUDIO_TELEMETRY(
            if(slot.pending && api_.in_flight(slot.operation.io))empty_run_=false;
            const auto us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-observed).count();
            stats_.max_rearm_us.store(std::max(stats_.max_rearm_us.load(std::memory_order_relaxed),
                static_cast<uint64_t>(us)),std::memory_order_relaxed);
            )
        }
        head_=(head_+1)%depth_;
        return Read{{completed_.get(),bytes},observed};
    }
};
}
