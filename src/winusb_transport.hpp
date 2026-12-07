// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winusb.h>
#include <setupapi.h>
#include <string>
#include <vector>
#include <cstdint>
#include <span>
#include <stop_token>
#include <mutex>
#include <chrono>
#include "platform/xone_compat.h"
#include "pipe_timeouts.hpp"
#include "usb_write_completion.hpp"
#include "usb_rx_pool.hpp"

namespace xone {
inline constexpr GUID interface_guid = {0x215e9d83,0x9720,0x4a4c,{0x8c,0xf2,0xe8,0xf4,0x0e,0x36,0x6c,0x21}};
struct DeviceInfo {
    std::wstring instance, name, service, inf, version;
    std::vector<std::wstring> paths;
};
std::string utf8(const std::wstring &text);
std::vector<DeviceInfo> adapters();
std::string win_error(DWORD error);
class WinUsbTransport {
    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb_ = nullptr;
    bool idle_power_ready_=false;
    HDEVINFO power_devices_=INVALID_HANDLE_VALUE;
    SP_DEVINFO_DATA power_info_{};
    bool idle_seen_low_power_=false;
    bool power_observation_failed_=false;
    PipeTimeouts timeouts_;
    std::mutex timeout_mutex_;
    std::timed_mutex write_mutex_;
    UsbOperation write_operation_;
    XONE_AUDIO_TELEMETRY(std::atomic_uint64_t max_write_lock_us_{};)
    std::atomic_uint64_t write_drain_errors_{};
    struct RxApi {
        HANDLE file;
        WINUSB_INTERFACE_HANDLE usb;
        uint8_t pipe;
        DWORD submit(OVERLAPPED &,uint8_t *,ULONG) noexcept;
        DWORD finish(OVERLAPPED &,ULONG &) noexcept;
        DWORD cancel(OVERLAPPED &) noexcept;
        bool in_flight(const OVERLAPPED &)const noexcept;
    };
    bool set_timeout(uint8_t pipe,unsigned timeout);
    static int control_callback(void *, u8, u8, u16, u16, void *, u16, unsigned);
    static int bulk_callback(void *, u8, void *, int, int *, unsigned);
public:
    usb_device bridge{};
    explicit WinUsbTransport(const DeviceInfo &device);
    ~WinUsbTransport();
    WinUsbTransport(const WinUsbTransport &) = delete;
    WinUsbTransport &operator=(const WinUsbTransport &) = delete;
    UsbRxPool<RxApi> rx_pool(uint8_t pipe,unsigned depth,UsbRxStats &stats,std::stop_token stop){
        return {{file_,usb_,pipe},depth,stats,stop};
    }
    XONE_AUDIO_TELEMETRY(uint64_t max_write_lock_us()const noexcept{return max_write_lock_us_.load(std::memory_order_relaxed);})
    uint64_t write_drain_errors()const noexcept{return write_drain_errors_.load(std::memory_order_relaxed);}
    UsbTransmitResult write_async(std::span<const uint8_t> packet,std::stop_token stop,std::chrono::steady_clock::time_point deadline);
    bool prepare_idle_power(const DeviceInfo &device);
    void auto_suspend(bool enabled);
    bool idle_wake_observed();
    void describe() const;
};
}
