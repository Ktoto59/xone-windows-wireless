// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "runtime_state.hpp"
#include "audio_trace.hpp"
#include <new>
namespace xone {
// Separate schema/mapping: existing runtime memory ABI and status fields stay intact.
class AudioTraceMapping {
    HANDLE mapping_=nullptr;AudioTraceLayout *view_=nullptr;bool owner_=false;
public:
    AudioTraceMapping(const std::filesystem::path &root,bool owner):owner_(owner){
        const auto name=RuntimeState::name(root)+L"-audio-trace-v1";
        mapping_=owner?CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
            static_cast<DWORD>(sizeof(AudioTraceLayout)),name.c_str()):OpenFileMappingW(FILE_MAP_READ,FALSE,name.c_str());
        if(!mapping_)throw std::runtime_error("Audio trace unavailable (start current radio with XONE_AUDIO_TRACE=1)");
        if(owner && GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(mapping_);throw std::runtime_error("Old audio trace mapping still held by an observer");}
        const auto access=owner?FILE_MAP_READ|FILE_MAP_WRITE:FILE_MAP_READ;
        view_=static_cast<AudioTraceLayout *>(MapViewOfFile(mapping_,access,0,0,sizeof(AudioTraceLayout)));
        if(!view_){CloseHandle(mapping_);throw std::runtime_error("Cannot map audio trace");}
        if(owner){
            // Never reinitialize storage retained by a reader of an old session.
            new(view_) AudioTraceLayout{};FILETIME created,exited,kernel,user;
            if(!GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user)){
                UnmapViewOfFile(view_);CloseHandle(mapping_);throw std::runtime_error("Cannot identify audio trace process");}
            view_->session=(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
            view_->process=GetCurrentProcessId();view_->magic.store(AudioTraceLayout::signature,std::memory_order_release);
        }else if(view_->magic.load(std::memory_order_acquire)!=AudioTraceLayout::signature || view_->schema!=1){
            UnmapViewOfFile(view_);CloseHandle(mapping_);throw std::runtime_error("Unsupported audio trace schema");
        }
    }
    ~AudioTraceMapping(){if(owner_ && audio_trace_layout==view_)audio_trace_layout=nullptr;UnmapViewOfFile(view_);CloseHandle(mapping_);}
    AudioTraceLayout *get()const{return view_;}
};
}
