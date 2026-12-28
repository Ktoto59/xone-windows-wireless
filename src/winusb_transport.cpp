// SPDX-License-Identifier: GPL-2.0-or-later
#include "winusb_transport.hpp"
#include "audio_trace.hpp"
#include "adapter_catalog.hpp"
#include "diagnostic_log.hpp"
#include <setupapi.h>
#include <devpkey.h>
#include <usbiodef.h>
#include <iostream>
#include <stdexcept>
#include <array>
#include <cwctype>
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace xone {
std::string utf8(const std::wstring &text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),result.data(),size,nullptr,nullptr);
    return result;
}
std::string win_error(DWORD error) {
    wchar_t *message = nullptr;
    const DWORD count = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,error,0,reinterpret_cast<wchar_t *>(&message),0,nullptr);
    std::string result = count ? utf8(std::wstring(message,count)) : "Unknown Windows error";
    if (message) LocalFree(message);
    while (!result.empty() && (result.back()=='\r' || result.back()=='\n')) result.pop_back();
    return "Windows error " + std::to_string(error) + ": " + result;
}
static std::string transfer_error(const char *operation,uint8_t pipe,size_t requested,DWORD error) {
    XONE_DIAGNOSTIC("usb_transfer_error",{{"operation",operation},{"endpoint",pipe},{"requested",requested},{"win32_error",error}},true);
    SYSTEMTIME now{};GetSystemTime(&now);
    std::ostringstream message;
    message<<operation<<": "<<win_error(error)<<" [endpoint=0x"<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(pipe)<<std::dec
           <<" requested="<<requested<<" utc="<<std::setw(4)<<now.wYear<<'-'<<std::setw(2)<<now.wMonth<<'-'<<std::setw(2)<<now.wDay
           <<'T'<<std::setw(2)<<now.wHour<<':'<<std::setw(2)<<now.wMinute<<':'<<std::setw(2)<<now.wSecond<<'.'<<std::setw(3)<<now.wMilliseconds<<"Z]";
    return message.str();
}
struct InfoSet {
    HDEVINFO value;
    ~InfoSet() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};
static std::wstring registry_property(HDEVINFO set, SP_DEVINFO_DATA &device, DWORD key) {
    DWORD size = 0, type = 0;
    SetupDiGetDeviceRegistryPropertyW(set,&device,key,&type,nullptr,0,&size);
    if (!size) return {};
    std::vector<wchar_t> buffer((size+sizeof(wchar_t)-1)/sizeof(wchar_t)+1,0);
    if (!SetupDiGetDeviceRegistryPropertyW(set,&device,key,&type,reinterpret_cast<BYTE *>(buffer.data()),size,nullptr)) return {};
    return buffer.data();
}
static std::wstring device_property(HDEVINFO set, SP_DEVINFO_DATA &device, const DEVPROPKEY &key) {
    DWORD size = 0;
    DEVPROPTYPE type = 0;
    SetupDiGetDevicePropertyW(set,&device,&key,&type,nullptr,0,&size,0);
    if (!size) return {};
    std::vector<wchar_t> buffer((size+sizeof(wchar_t)-1)/sizeof(wchar_t)+1,0);
    if (!SetupDiGetDevicePropertyW(set,&device,&key,&type,reinterpret_cast<BYTE *>(buffer.data()),size,nullptr,0)) return {};
    return type == DEVPROP_TYPE_STRING ? buffer.data() : std::wstring{};
}
static std::wstring instance_id(HDEVINFO set, SP_DEVINFO_DATA &device) {
    std::array<wchar_t,1024> value{};
    if (!SetupDiGetDeviceInstanceIdW(set,&device,value.data(),static_cast<DWORD>(value.size()),nullptr)) return {};
    return value.data();
}
std::vector<DeviceInfo> adapters() {
    InfoSet all{SetupDiGetClassDevsW(nullptr,nullptr,nullptr,DIGCF_PRESENT|DIGCF_ALLCLASSES)};
    if (all.value == INVALID_HANDLE_VALUE) throw std::runtime_error(win_error(GetLastError()));
    std::vector<DeviceInfo> result;
    for (DWORD i = 0;;++i) {
        SP_DEVINFO_DATA device{}; device.cbSize=sizeof(device);
        if (!SetupDiEnumDeviceInfo(all.value,i,&device)) {
            if (GetLastError()!=ERROR_NO_MORE_ITEMS) throw std::runtime_error(win_error(GetLastError()));
            break;
        }
        auto id = instance_id(all.value,device);
        if (!supported_adapter_instance(id)) continue;
        auto name = registry_property(all.value,device,SPDRP_FRIENDLYNAME);
        if (name.empty()) name=registry_property(all.value,device,SPDRP_DEVICEDESC);
        result.push_back({id,name,registry_property(all.value,device,SPDRP_SERVICE),
            device_property(all.value,device,DEVPKEY_Device_DriverInfPath),
            device_property(all.value,device,DEVPKEY_Device_DriverVersion),{}});
    }
    // Enumerate only interfaces that belong to the actual adapter instance.
    for (const auto &guid : {interface_guid,GUID_DEVINTERFACE_USB_DEVICE}) {
        InfoSet interfaces{SetupDiGetClassDevsW(&guid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE)};
        if (interfaces.value==INVALID_HANDLE_VALUE) throw std::runtime_error(win_error(GetLastError()));
        for (DWORD i=0;;++i) {
            SP_DEVICE_INTERFACE_DATA iface{}; iface.cbSize=sizeof(iface);
            if (!SetupDiEnumDeviceInterfaces(interfaces.value,nullptr,&guid,i,&iface)) {
                if (GetLastError()!=ERROR_NO_MORE_ITEMS) throw std::runtime_error(win_error(GetLastError()));
                break;
            }
            DWORD size=0;
            SetupDiGetDeviceInterfaceDetailW(interfaces.value,&iface,nullptr,0,&size,nullptr);
            if (size<sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
            std::vector<BYTE> buffer(size);
            auto *detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
            detail->cbSize=sizeof(*detail);
            SP_DEVINFO_DATA device{}; device.cbSize=sizeof(device);
            if (!SetupDiGetDeviceInterfaceDetailW(interfaces.value,&iface,detail,size,nullptr,&device)) continue;
            const auto id=instance_id(interfaces.value,device);
            for (auto &entry : result) if (entry.instance==id) {
                const std::wstring path=detail->DevicePath;
                if (std::find(entry.paths.begin(),entry.paths.end(),path)==entry.paths.end()) entry.paths.push_back(path);
            }
        }
    }
    return result;
}
WinUsbTransport::WinUsbTransport(const DeviceInfo &device) {
    if (_wcsicmp(device.service.c_str(),L"WinUSB"))
        throw std::runtime_error("Raw USB access is unavailable: adapter is bound to " + utf8(device.service) +
            ". The experimental WinUSB package has not been installed. See docs/WINUSB.md. No driver was changed.");
    DWORD last=ERROR_FILE_NOT_FOUND;
    for (const auto &path : device.paths) {
        HANDLE file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OVERLAPPED,nullptr);
        if (file==INVALID_HANDLE_VALUE) { last=GetLastError(); continue; }
        WINUSB_INTERFACE_HANDLE usb=nullptr;
        if (WinUsb_Initialize(file,&usb)) { file_=file; usb_=usb; break; }
        last=GetLastError(); CloseHandle(file);
    }
    if (!usb_) throw std::runtime_error("Cannot open adapter: " + win_error(last));
    try {
        USB_INTERFACE_DESCRIPTOR descriptor{};
        if (!WinUsb_QueryInterfaceSettings(usb_,0,&descriptor)) throw std::runtime_error(win_error(GetLastError()));
        bool out=false,cmd=false,wlan=false;
        for (UCHAR i=0;i<descriptor.bNumEndpoints;++i) {
            WINUSB_PIPE_INFORMATION pipe{};
            if (!WinUsb_QueryPipe(usb_,0,i,&pipe)) throw std::runtime_error(win_error(GetLastError()));
            if (pipe.PipeType != UsbdPipeTypeBulk) continue;
            out |= pipe.PipeId==0x04; cmd |= pipe.PipeId==0x85; wlan |= pipe.PipeId==0x84;
            // IN reads stay queued until data arrives or the Receiver cancels.
            if (!set_timeout(pipe.PipeId,(pipe.PipeId&0x80)?0:250))
                throw std::runtime_error(win_error(GetLastError()));
        }
        if (!out || !cmd || !wlan) throw std::runtime_error("Unexpected USB layout: required bulk endpoints 04/84/85 missing.");
        bridge={this,control_callback,bulk_callback,0};
    } catch (...) {
        WinUsb_Free(usb_); CloseHandle(file_); usb_=nullptr; file_=INVALID_HANDLE_VALUE; throw;
    }
}
WinUsbTransport::~WinUsbTransport() { if (usb_) WinUsb_Free(usb_); if (file_!=INVALID_HANDLE_VALUE) CloseHandle(file_); if(power_devices_!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(power_devices_); }
bool WinUsbTransport::set_timeout(uint8_t pipe,unsigned timeout) {
    std::lock_guard lock(timeout_mutex_);
    return timeouts_.set(pipe,timeout,[this](uint8_t endpoint,unsigned requested){
        ULONG policy=requested;
        return WinUsb_SetPipePolicy(usb_,endpoint,PIPE_TRANSFER_TIMEOUT,sizeof(policy),&policy)!=FALSE;
    });
}
int WinUsbTransport::control_callback(void *context,u8 request,u8 type,u16 value,u16 index,void *data,u16 size,unsigned timeout) {
    const auto started=runtime_logging?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    auto &self=*static_cast<WinUsbTransport *>(context);
    if (!self.set_timeout(0,timeout)){const auto error=GetLastError();XONE_LOG(std::cerr<<transfer_error("Control timeout policy",0,size,error)<<'\n');return -EREMOTEIO;}
    WINUSB_SETUP_PACKET setup{type,request,value,index,size};
    ULONG transferred=0;
    if (!WinUsb_ControlTransfer(self.usb_,setup,static_cast<PUCHAR>(data),size,&transferred,nullptr)) {
        const DWORD error=GetLastError();
        XONE_LOG(std::cerr << transfer_error("Control transfer",0,size,error) << '\n'); return -EREMOTEIO;
    }
    if(diagnostic_verbose)XONE_DIAGNOSTIC("usb_control",{{"request",request},{"type",type},{"requested",size},{"actual",transferred},{"elapsed_us",std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count()}});
    return static_cast<int>(transferred);
}
int WinUsbTransport::bulk_callback(void *context,u8 pipe,void *data,int size,int *actual,unsigned timeout) {
    const auto started=runtime_logging?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    auto &self=*static_cast<WinUsbTransport *>(context);
    std::lock_guard lock(self.write_mutex_);
    ULONG transferred=0;
    if (!self.set_timeout(pipe,timeout)){const auto error=GetLastError();XONE_LOG(std::cerr<<transfer_error("Write timeout policy",pipe,static_cast<size_t>(size),error)<<'\n');return -EREMOTEIO;}
    if (!WinUsb_WritePipe(self.usb_,pipe,static_cast<PUCHAR>(data),static_cast<ULONG>(size),&transferred,nullptr)) {
        const DWORD error=GetLastError();
        XONE_LOG(std::cerr << transfer_error("Bulk write",pipe,static_cast<size_t>(size),error) << '\n'); return -EREMOTEIO;
    }
    if constexpr(runtime_logging){
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count();
        if(diagnostic_verbose || elapsed>8000 || transferred!=static_cast<ULONG>(size))XONE_DIAGNOSTIC("usb_write",{{"endpoint",pipe},{"requested",size},{"actual",transferred},{"elapsed_us",elapsed}},elapsed>8000 || transferred!=static_cast<ULONG>(size));
    }
    *actual=static_cast<int>(transferred); return 0;
}
UsbTransmitResult WinUsbTransport::write_async(std::span<const uint8_t> packet,std::stop_token stop,std::chrono::steady_clock::time_point deadline){
    using Clock=std::chrono::steady_clock;
    std::unique_lock lock(write_mutex_,std::defer_lock);
    const auto lock_started=Clock::now();
    const auto lock_deadline=std::min(deadline,lock_started+std::chrono::seconds(1));
    while(!lock.owns_lock()){
        if(stop.stop_requested())return usb_write_failure(ERROR_OPERATION_ABORTED,true);
        if(Clock::now()>=lock_deadline)return deadline==Clock::time_point::max()?usb_write_failure(ERROR_SEM_TIMEOUT):UsbTransmitResult{-18};
        if(lock.try_lock_until(std::min(lock_deadline,Clock::now()+std::chrono::milliseconds(10))))break;
    }
    XONE_AUDIO_TELEMETRY(
    const auto lock_us=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-lock_started).count());
    max_write_lock_us_.store(std::max(max_write_lock_us_.load(std::memory_order_relaxed),lock_us),std::memory_order_relaxed);
    )
    if(stop.stop_requested())return usb_write_failure(ERROR_OPERATION_ABORTED,true);
    if(std::chrono::steady_clock::now()>deadline)return -18;
    if(packet.empty() || packet.size()>4096)return {-5,ERROR_INVALID_PARAMETER};
    if(!set_timeout(4,1000))return usb_write_failure(GetLastError());
    if(const auto error=write_operation_.reset())return usb_write_failure(error);
    auto &operation=write_operation_.io;
    // The caller owns packet storage until completion/cancellation is drained.
    audio_trace_usb_submit(packet.size());
    const BOOL immediate=WinUsb_WritePipe(usb_,4,const_cast<PUCHAR>(packet.data()),static_cast<ULONG>(packet.size()),nullptr,&operation);
    if(!immediate){const auto error=GetLastError();if(error!=ERROR_IO_PENDING)return usb_write_failure(error,stop.stop_requested());}
    ULONG transferred=0;
    if(!immediate){
        return finish_usb_write(packet.size(),stop,deadline,
            [&](DWORD timeout){return WaitForSingleObject(operation.hEvent,timeout);},
            [&]{if(!CancelIoEx(file_,&operation) && GetLastError()!=ERROR_NOT_FOUND)++write_drain_errors_;},
            [&]{
                const bool ok=WinUsb_GetOverlappedResult(usb_,&operation,&transferred,TRUE)!=FALSE;
                const auto error=ok?ERROR_SUCCESS:GetLastError();
                if(error && error!=ERROR_OPERATION_ABORTED && error!=ERROR_SEM_TIMEOUT)++write_drain_errors_;
                return UsbWriteCompletion{ok,transferred,error};
            });
    }
    if(!WinUsb_GetOverlappedResult(usb_,&operation,&transferred,FALSE))return usb_write_failure(GetLastError());
    return {transferred==packet.size()?0:-5,0,transferred};
}
bool WinUsbTransport::prepare_idle_power(const DeviceInfo &device){
    USB_CONFIGURATION_DESCRIPTOR config{};ULONG actual=0;
    if(!WinUsb_GetDescriptor(usb_,USB_CONFIGURATION_DESCRIPTOR_TYPE,0,0,reinterpret_cast<PUCHAR>(&config),sizeof(config),&actual))
        throw std::runtime_error(transfer_error("Configuration descriptor",0,sizeof(config),GetLastError()));
    if(actual!=sizeof(config) || !(config.bmAttributes&0x20)){
        XONE_DIAGNOSTIC("idle_power_unavailable",{{"reason","USB remote wake is not advertised"}},true);return false;
    }
    InfoSet devices{SetupDiGetClassDevsW(nullptr,nullptr,nullptr,DIGCF_PRESENT|DIGCF_ALLCLASSES)};
    SP_DEVINFO_DATA info{};info.cbSize=sizeof(info);
    if(devices.value==INVALID_HANDLE_VALUE || !SetupDiOpenDeviceInfoW(devices.value,device.instance.c_str(),nullptr,0,&info))
        throw std::runtime_error("Cannot inspect adapter idle-power configuration: "+win_error(GetLastError()));
    const HKEY key=SetupDiOpenDevRegKey(devices.value,&info,DICS_FLAG_GLOBAL,0,DIREG_DEV,KEY_QUERY_VALUE);
    const auto key_error=key==INVALID_HANDLE_VALUE?GetLastError():ERROR_SUCCESS;
    DWORD enabled=0,ignore_wake=0,size=sizeof(DWORD);
    if(key!=INVALID_HANDLE_VALUE){
        if(RegGetValueW(key,nullptr,L"DeviceIdleEnabled",RRF_RT_REG_DWORD,nullptr,&enabled,&size)!=ERROR_SUCCESS)enabled=0;
        size=sizeof(DWORD);RegGetValueW(key,nullptr,L"DeviceIdleIgnoreWakeEnable",RRF_RT_REG_DWORD,nullptr,&ignore_wake,&size);
        RegCloseKey(key);
    }
    if(!enabled || ignore_wake){
        XONE_DIAGNOSTIC("idle_power_unavailable",{{"reason","Adapter requires wake-capable idle configuration; run Set-AdapterIdlePower.ps1"},{"key_error",key_error},{"idle_enabled",enabled},{"ignore_wake",ignore_wake}},true);return false;
    }
    UCHAR suspend=FALSE;
    if(!WinUsb_SetPowerPolicy(usb_,AUTO_SUSPEND,sizeof(suspend),&suspend))throw std::runtime_error("Disable USB autosuspend: "+win_error(GetLastError()));
    ULONG delay=1000;
    if(!WinUsb_SetPowerPolicy(usb_,SUSPEND_DELAY,sizeof(delay),&delay))throw std::runtime_error("USB suspend delay: "+win_error(GetLastError()));
    idle_power_ready_=true;
    power_devices_=devices.value;devices.value=INVALID_HANDLE_VALUE;power_info_=info;
    XONE_DIAGNOSTIC("idle_power_ready",{{"usb_suspend_delay_ms",delay},{"remote_wake",true}});
    return true;
}
void WinUsbTransport::auto_suspend(bool enabled){
    if(!idle_power_ready_)throw std::runtime_error("USB idle power is not prepared");
    UCHAR value=enabled?TRUE:FALSE;
    if(!WinUsb_SetPowerPolicy(usb_,AUTO_SUSPEND,sizeof(value),&value)){
        const auto error=GetLastError();XONE_DIAGNOSTIC("usb_power_policy_failed",{{"enable",enabled},{"win32_error",error}},true);
        throw std::runtime_error("USB autosuspend: "+win_error(error));
    }
    idle_seen_low_power_=false;
}
bool WinUsbTransport::idle_wake_observed(){
    if(!idle_power_ready_ || power_observation_failed_)return false;
    CM_POWER_DATA power{};DWORD type=0,actual=0;
    // This is a cached PnP property, not an adapter control transfer. Reading it
    // must not wake USB. Firmware may signal USB remote wake before delivering
    // any packet; normal MAC routing must then be restored to receive association.
    if(!SetupDiGetDeviceRegistryPropertyW(power_devices_,&power_info_,SPDRP_DEVICE_POWER_DATA,&type,reinterpret_cast<PBYTE>(&power),sizeof(power),&actual) || actual<sizeof(power)){
        const auto error=GetLastError();power_observation_failed_=true;
        XONE_DIAGNOSTIC("usb_power_observation_failed",{{"win32_error",error}},true);return false;
    }
    if(power.PD_MostRecentPowerState==PowerDeviceD1 || power.PD_MostRecentPowerState==PowerDeviceD2 || power.PD_MostRecentPowerState==PowerDeviceD3)idle_seen_low_power_=true;
    return idle_seen_low_power_ && power.PD_MostRecentPowerState==PowerDeviceD0;
}
DWORD WinUsbTransport::RxApi::submit(OVERLAPPED &operation,uint8_t *buffer,ULONG capacity) noexcept {
    return WinUsb_ReadPipe(usb,pipe,buffer,capacity,nullptr,&operation)?ERROR_SUCCESS:GetLastError();
}
DWORD WinUsbTransport::RxApi::finish(OVERLAPPED &operation,ULONG &bytes) noexcept {
    return WinUsb_GetOverlappedResult(usb,&operation,&bytes,TRUE)?ERROR_SUCCESS:GetLastError();
}
DWORD WinUsbTransport::RxApi::cancel(OVERLAPPED &operation) noexcept {
    return CancelIoEx(file,&operation)?ERROR_SUCCESS:GetLastError();
}
bool WinUsbTransport::RxApi::in_flight(const OVERLAPPED &operation)const noexcept {
    return !HasOverlappedIoCompleted(&operation);
}
void WinUsbTransport::describe() const {
    USB_INTERFACE_DESCRIPTOR descriptor{};
    if (!WinUsb_QueryInterfaceSettings(usb_,0,&descriptor)) throw std::runtime_error(win_error(GetLastError()));
    std::cout << "USB interface " << unsigned(descriptor.bInterfaceNumber) << '\n';
    for (UCHAR i=0;i<descriptor.bNumEndpoints;++i) {
        WINUSB_PIPE_INFORMATION pipe{};
        if (!WinUsb_QueryPipe(usb_,0,i,&pipe)) throw std::runtime_error(win_error(GetLastError()));
        std::cout << "  endpoint 0x" << std::hex << unsigned(pipe.PipeId) << std::dec
            << " type=" << pipe.PipeType << " max-packet=" << pipe.MaximumPacketSize << '\n';
    }
}
}
