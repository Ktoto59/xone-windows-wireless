// SPDX-License-Identifier: GPL-2.0-or-later
#include "usb_rx_pool.hpp"
#include "session_wake.hpp"
#include <iostream>
#include <thread>

using namespace xone;

static void require(bool value,const char *message){
    if(!value)throw std::runtime_error(message);
}

struct ScriptedUsb {
    struct Request {
        OVERLAPPED *operation=nullptr;
        uint8_t *buffer=nullptr;
        bool active=false,ready=false,cancelled=false;
        ULONG length=0;
        DWORD error=ERROR_SUCCESS;
    };
    std::array<Request,32> requests;
    unsigned submitted=0,cancelled=0,finished=0;
    unsigned fail_at=0;
    bool immediate=false;

    Request &find(const OVERLAPPED &operation) noexcept {
        for(auto &r:requests)if(r.active && r.operation==&operation)return r;
        std::terminate();
    }
    void complete(unsigned id,ULONG length=1,DWORD error=ERROR_SUCCESS) noexcept {
        auto &r=requests[id];
        if(!r.active || r.ready)std::terminate();
        if(length)r.buffer[0]=static_cast<uint8_t>(id);
        r.length=length;
        r.error=error;
        r.ready=true;
        SetEvent(r.operation->hEvent);
    }
    struct Api {
        ScriptedUsb &source;
        DWORD submit(OVERLAPPED &operation,uint8_t *buffer,ULONG capacity) noexcept {
            for(auto &r:source.requests)
                if(r.active && (r.operation==&operation || r.buffer==buffer))std::terminate();
            if(capacity!=usb_rx_buffer_size || WaitForSingleObject(operation.hEvent,0)!=WAIT_TIMEOUT)std::terminate();
            const auto id=++source.submitted;
            if(source.fail_at==id)return ERROR_DEVICE_NOT_CONNECTED;
            source.requests[id]={&operation,buffer,true};
            if(!source.immediate)return ERROR_IO_PENDING;
            source.complete(id,id==1?0:1);
            return ERROR_SUCCESS;
        }
        DWORD finish(OVERLAPPED &operation,ULONG &length) noexcept {
            auto &r=source.find(operation);
            if(!r.ready && !r.cancelled)std::terminate();
            ++source.finished;
            r.active=false;
            length=r.length;
            return r.error;
        }
        DWORD cancel(OVERLAPPED &operation) noexcept {
            auto &r=source.find(operation);
            if(r.ready)return ERROR_NOT_FOUND;
            if(r.cancelled)std::terminate();
            ++source.cancelled;
            r.cancelled=true;
            r.error=ERROR_OPERATION_ABORTED;
            return ERROR_SUCCESS;
        }
        bool in_flight(const OVERLAPPED &operation)const noexcept{return !source.find(operation).ready;}
    };
};

struct PipeApi {
    HANDLE pipe;
    DWORD submit(OVERLAPPED &operation,uint8_t *buffer,ULONG capacity) noexcept {
        return ReadFile(pipe,buffer,capacity,nullptr,&operation)?ERROR_SUCCESS:GetLastError();
    }
    DWORD finish(OVERLAPPED &operation,ULONG &bytes) noexcept {
        return GetOverlappedResult(pipe,&operation,&bytes,TRUE)?ERROR_SUCCESS:GetLastError();
    }
    DWORD cancel(OVERLAPPED &operation) noexcept {
        return CancelIoEx(pipe,&operation)?ERROR_SUCCESS:GetLastError();
    }
    bool in_flight(const OVERLAPPED &operation)const noexcept{return !HasOverlappedIoCompleted(&operation);}
};

static void check_fifo(unsigned depth){
    ScriptedUsb source;
    UsbRxStats stats;
    {
        UsbRxPool pool(ScriptedUsb::Api{source},depth,stats,{});
        for(auto id=depth;id>0;--id)source.complete(id);
        for(unsigned id=1;id<=depth;++id){
            const auto read=pool.next();
            require(read && read->bytes.size()==1 && read->bytes[0]==id,"FIFO or transfer length changed");
            require(source.submitted==depth+id,"Read was not rearmed before returning data");
            source.complete(depth+id);
            require(read->bytes[0]==id,"Rearmed read overwrote the dispatch buffer");
        }
    }
    require(source.finished==2*depth && !source.cancelled && !stats.drain_errors,"Completion race was not drained");
    require(stats.depth==depth XONE_AUDIO_TELEMETRY(&& stats.min_pending==0 && stats.empty_runs>0),"RX depth metrics");
}

static void check_pipe_stop(){
    struct File {HANDLE value;~File(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}};
    const auto name=L"\\\\.\\pipe\\xone-rx-test-"+std::to_wstring(GetCurrentProcessId());
    const File server{CreateNamedPipeW(name.c_str(),PIPE_ACCESS_INBOUND|FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE|PIPE_READMODE_MESSAGE,1,4096,4096,0,nullptr)};
    require(server.value!=INVALID_HANDLE_VALUE,"Cannot create local RX test pipe");
    const File client{CreateFileW(name.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr)};
    require(client.value!=INVALID_HANDLE_VALUE,"Cannot connect local RX test pipe");
    std::stop_source stop;
    UsbRxStats stats;
    std::atomic_bool passed=false;
    WinEvent waiting(true),dispatched(true);
    std::jthread worker([&]{
        try{
            UsbRxPool pool(PipeApi{server.value},4,stats,stop.get_token());
            waiting.signal();
            const auto read=pool.next();
            require(read && read->bytes.size()==3 && read->bytes[2]==3,"Real overlapped read lost its actual length");
            dispatched.signal();
            require(!pool.next(),"Stop did not interrupt the pending read");
            passed=true;
        }catch(const std::exception &e){std::cerr<<e.what()<<'\n';}
    });
    const auto ready=WaitForSingleObject(waiting.get(),2000);
    const uint8_t data[]={1,2,3};
    DWORD bytes=0;
    const bool sent=ready==WAIT_OBJECT_0 && WriteFile(client.value,data,sizeof(data),&bytes,nullptr);
    const auto received=sent?WaitForSingleObject(dispatched.get(),2000):WAIT_FAILED;
    stop.request_stop();
    worker.join();
    require(received==WAIT_OBJECT_0 && passed && !stats.drain_errors,"Win32 wait/cancel/drain failed");
}

int main(){
    try{
        for(const auto depth:{1u,2u,4u,8u})check_fifo(depth);
        require(parse_usb_rx_depth(L"1")==1u && parse_usb_rx_depth(L"2")==2u &&
            parse_usb_rx_depth(L"4")==4u && parse_usb_rx_depth(L"8")==8u,"Supported RX depth rejected");
        for(const auto invalid:{L"",L"0",L"3",L"04",L"4 ",L"99"})
            require(!parse_usb_rx_depth(invalid),"Invalid RX depth accepted");
        {
            ScriptedUsb source;
            source.immediate=true;
            UsbRxStats stats;
            UsbRxPool pool(ScriptedUsb::Api{source},1,stats,{});
            require(pool.next()->bytes.empty(),"Zero-byte completion was not preserved");
            const auto read=pool.next();
            require(read && read->bytes.size()==1 && read->bytes[0]==2,"Immediate rearm changed the previous bytes");
        }
        {
            ScriptedUsb source;
            source.fail_at=3;
            UsbRxStats stats;
            try{UsbRxPool pool(ScriptedUsb::Api{source},4,stats,{});}
            catch(const std::system_error &e){require(e.code().value()==ERROR_DEVICE_NOT_CONNECTED,"Unexpected submission error");}
            require(source.cancelled==2 && source.finished==2 && stats.submission_errors==1,"Partial startup did not drain");
        }
        {
            ScriptedUsb source;
            source.fail_at=3;
            UsbRxStats stats;
            UsbRxPool pool(ScriptedUsb::Api{source},2,stats,{});
            source.complete(1);
            require(pool.next()->bytes[0]==1,"Failed rearm lost a completed read");
            source.complete(2);
            require(pool.next()->bytes[0]==2,"Failed rearm changed submission order");
            bool failed=false;
            try{pool.next();}catch(const std::system_error &e){failed=e.code().value()==ERROR_DEVICE_NOT_CONNECTED;}
            require(failed && source.submitted==3,"Failed rearm did not surface in order");
        }
        {
            ScriptedUsb source;
            UsbRxStats stats;
            try{
                UsbRxPool pool(ScriptedUsb::Api{source},4,stats,{});
                source.complete(1,0,ERROR_DEVICE_NOT_CONNECTED);
                source.complete(2,0,ERROR_DEVICE_NOT_CONNECTED);
                pool.next();
            }catch(const std::system_error &e){require(e.code().value()==ERROR_DEVICE_NOT_CONNECTED,"Unexpected disconnect code");}
            require(source.cancelled==2 && source.finished==4 && stats.drain_errors==1,"Unplug completions were not drained");
        }
        check_pipe_stop();
        SessionWake wake;
        wake.notify();
        XONE_AUDIO_TELEMETRY(const auto first=wake.take_timestamp();)
        wake.notify();
        XONE_AUDIO_TELEMETRY(require(wake.take_timestamp()>=first,"Concurrent wake timestamp missing");)
        require(WaitForSingleObject(wake.event(),0)==WAIT_OBJECT_0,"Signal before wait was lost");
        require(WaitForSingleObject(wake.event(),0)==WAIT_TIMEOUT,"Wake did not coalesce");
        std::cout<<"PASS RX pool depths, FIFO, immediate/pending reads, rearm, unplug, real Win32 cancellation/drain and coalesced wake\n";
        return 0;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
