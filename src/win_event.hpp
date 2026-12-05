// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <system_error>

namespace xone {
class WinEvent {
    HANDLE handle_;
public:
    explicit WinEvent(bool manual_reset):handle_(CreateEventW(nullptr,manual_reset,FALSE,nullptr)){
        if(!handle_)throw std::system_error(GetLastError(),std::system_category(),"CreateEvent");
    }
    ~WinEvent(){CloseHandle(handle_);}
    WinEvent(const WinEvent &)=delete;
    WinEvent &operator=(const WinEvent &)=delete;
    HANDLE get()const noexcept{return handle_;}
    void signal()const noexcept{SetEvent(handle_);}
};

class UsbOperation {
    WinEvent event_{true};
public:
    OVERLAPPED io{};
    UsbOperation(){io.hEvent=event_.get();}
    DWORD reset() noexcept {
        if(!ResetEvent(event_.get()))return GetLastError();
        io={};
        io.hEvent=event_.get();
        return ERROR_SUCCESS;
    }
};
}
