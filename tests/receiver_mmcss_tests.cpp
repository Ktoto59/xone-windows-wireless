// SPDX-License-Identifier: GPL-2.0-or-later
#include "experimental_mmcss.hpp"
#include <array>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <iostream>
#include <latch>
#include <stdexcept>
#include <vector>
using namespace xone;
void check(bool ok){if(!ok)throw std::runtime_error("Receiver MMCSS assertion failed");}
struct SavedEnvironment {
    const wchar_t *name;std::wstring value;bool present=false;
    explicit SavedEnvironment(const wchar_t *key):name(key){
        const auto size=GetEnvironmentVariableW(name,nullptr,0);present=size!=0;
        if(present){value.resize(size);GetEnvironmentVariableW(name,value.data(),size);value.resize(size-1);}
    }
    ~SavedEnvironment(){SetEnvironmentVariableW(name,present?value.c_str():nullptr);}
};
struct WorkerState {
    int joins=0,priorities=0,leaves=0,packets=0,leave_failures=0;
    bool fail_join=false,fail_priority=false,active=false,wrong_thread=false;
    DWORD owner=0,index=0;AVRT_PRIORITY priority=AVRT_PRIORITY_CRITICAL;
};
struct FakeRxApi {
    static inline std::array<WorkerState,2> states;
    static inline thread_local unsigned endpoint=0;
    static WorkerState &state(){return states.at(endpoint-0x84);}
    static HANDLE join(DWORD *index)noexcept{
        auto &s=state();++s.joins;s.owner=GetCurrentThreadId();s.wrong_thread|=*index!=0;
        *index=100+endpoint;s.index=*index;s.active=!s.fail_join;
        return s.fail_join?nullptr:reinterpret_cast<HANDLE>(static_cast<uintptr_t>(endpoint));
    }
    static BOOL priority(HANDLE handle,AVRT_PRIORITY value)noexcept{
        auto &s=state();++s.priorities;s.priority=value;
        s.wrong_thread|=GetCurrentThreadId()!=s.owner || reinterpret_cast<uintptr_t>(handle)!=endpoint;
        return !s.fail_priority;
    }
    static BOOL leave(HANDLE handle)noexcept{
        auto &s=state();++s.leaves;
        s.wrong_thread|=GetCurrentThreadId()!=s.owner || reinterpret_cast<uintptr_t>(handle)!=endpoint;
        if(s.leave_failures>0){--s.leave_failures;return FALSE;}
        s.active=false;return TRUE;
    }
    static DWORD error()noexcept{return 123;}
};
struct Event {unsigned endpoint;DWORD tid;std::string phase;DWORD index;bool ok;DWORD error;AVRT_PRIORITY priority;};
struct Report {
    unsigned endpoint;static inline std::mutex mutex;static inline std::vector<Event> events;
    void operator()(const char *phase,MmcssRole role,AVRT_PRIORITY p,DWORD index,bool ok,DWORD error)const noexcept{
        std::lock_guard lock(mutex);
        events.push_back({endpoint,GetCurrentThreadId(),role==MmcssRole::receiver?phase:"WRONG_ROLE",index,ok,error,p});
    }
};
void pair_case(const wchar_t *mode,bool stop=false,int failure=0){
    SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",mode);
    FakeRxApi::states={};Report::events.clear();
    for(auto &s:FakeRxApi::states){s.fail_join=failure==1;s.fail_priority=failure==2 || failure==4;s.leave_failures=failure==3 || failure==4?1:0;}
    std::latch entered(3);std::array<DWORD,2> tids{};
    std::array<std::jthread,2> workers;
    for(unsigned i=0;i<2;++i)workers[i]=std::jthread([&,i](std::stop_token token){
        const unsigned endpoint=0x84+i;FakeRxApi::endpoint=endpoint;tids[i]=GetCurrentThreadId();
        run_receiver_mmcss_worker<FakeRxApi,Report>(endpoint,[&]{
            auto &s=FakeRxApi::state();
            if(failure==2)s.wrong_thread|=s.active || s.leaves!=1; // rollback precedes work
            if(failure==4)s.wrong_thread|=!s.active || s.leaves!=1; // failed rollback retried on exit
            entered.arrive_and_wait();
            if(stop){std::mutex mutex;std::condition_variable_any wake;std::unique_lock lock(mutex);wake.wait(lock,token,[]{return false;});}
            // Models ordinary receive work after scope entry, including API failures.
            for(int packet=0;packet<8;++packet)++FakeRxApi::state().packets;
        },Report{endpoint});
    });
    entered.arrive_and_wait();
    if(stop)for(auto &worker:workers)worker.request_stop();
    for(auto &worker:workers)worker.join();
    check(tids[0]!=tids[1] && tids[0]!=GetCurrentThreadId() && tids[1]!=GetCurrentThreadId());
    const auto parsed=parse_receiver_mmcss_mode(mode);const bool active=parsed==MmcssMode::normal;
    for(unsigned i=0;i<2;++i){
        const auto &s=FakeRxApi::states[i];check(s.packets==8 && !s.wrong_thread);
        check(s.joins==int(active) && s.priorities==int(active && failure!=1));
        check(s.leaves==(active && failure!=1?(failure==4?2:1):0));
        if(active){check(s.owner==tids[i]);if(failure!=1)check(s.priority==AVRT_PRIORITY_NORMAL);}
    }
    for(const auto &event:Report::events){
        check(event.tid==tids[event.endpoint-0x84] && event.priority==AVRT_PRIORITY_NORMAL);
        check(event.phase!="WRONG_ROLE");
        if(event.phase=="invalid_mode")check(!event.ok && event.error==ERROR_INVALID_PARAMETER);
        else check(event.index==100+event.endpoint && event.error==(event.ok?DWORD{ERROR_SUCCESS}:DWORD{123}));
    }
    if(active){
        check(FakeRxApi::states[0].index!=FakeRxApi::states[1].index);
        check(Report::events.size()==static_cast<size_t>(failure==1?2:failure==4?8:6));
        if(failure)check(std::count_if(Report::events.begin(),Report::events.end(),[](const Event &e){return !e.ok;})>=2);
        if(failure==3 || failure==4)check(std::count_if(Report::events.begin(),Report::events.end(),[](const Event &e){return e.phase=="revert" && !e.ok && e.error==123;})==2);
    }else check(Report::events.size()==(parsed==MmcssMode::invalid?2u:0u));
}
void journal_case(){
    SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",L"pro-audio-normal");
    FakeRxApi::states={};std::vector<Json> rows;
    diagnostic_journal=std::make_unique<DiagnosticJournal>(L"unused","rx-test",DiagnosticJournal::Limits{},
        [&](bool anomaly,const Json &row){if(!anomaly && row["operation"]=="experimental_mmcss")rows.push_back(row);});
    for(unsigned endpoint:{0x84u,0x85u}){
        std::jthread worker([endpoint]{FakeRxApi::endpoint=endpoint;run_receiver_mmcss_worker<FakeRxApi>(endpoint,[]{});});worker.join();
    }
    diagnostic_journal.reset();check(rows.size()==6);
    for(const auto &row:rows){
        const auto &f=row["fields"];check(row["pid"]==GetCurrentProcessId() && row["thread"]!=GetCurrentThreadId());
        check(f["thread_role"]=="Receiver" && f["task"]=="Pro Audio" && f["success"]==true && f["error"]==0);
        check(f["requested_priority"]==AVRT_PRIORITY_NORMAL && f["requested_priority_name"]=="AVRT_PRIORITY_NORMAL");
        check(f["qpc"].get<int64_t>()>0 && f["qpc_frequency"].get<int64_t>()>0);
        check(f["endpoint"]==0x84 || f["endpoint"]==0x85);
        check(f["endpoint_hex"]==(f["endpoint"]==0x84?"0x84":"0x85"));
    }
}
int main(){
    SavedEnvironment rx(L"XONE_MMCSS_RX_MODE"),session(L"XONE_MMCSS_MODE");
    // Session/TX mode cannot implicitly enable RX, nor can RX enable Session/TX.
    SetEnvironmentVariableW(L"XONE_MMCSS_MODE",L"pro-audio-normal");
    pair_case(nullptr);pair_case(L"");pair_case(L"off");
    SetEnvironmentVariableW(L"XONE_MMCSS_MODE",nullptr);
    check(experimental_mmcss_mode()==MmcssMode::off);
    pair_case(L"pro-audio-normal");pair_case(L"pro-audio-normal",true);
    check(experimental_mmcss_mode()==MmcssMode::off);
    for(int failure=1;failure<=4;++failure)pair_case(L"pro-audio-normal",false,failure);
    pair_case(L"unknown");pair_case(L"session-high");pair_case(std::wstring(80,L'x').c_str());
    // Exceptions unwind on the owning thread too.
    FakeRxApi::states={};FakeRxApi::endpoint=0x84;SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",L"pro-audio-normal");
    try{run_receiver_mmcss_worker<FakeRxApi,Report>(0x84,[]{throw 1;},Report{0x84});}catch(int){}
    check(FakeRxApi::states[0].leaves==1);
    journal_case();
    std::cout<<"Receiver MMCSS: independent workers/endpoints, off/default/invalid, NORMAL, failures/rollback, stop/unwind and journal passed\n";
}
