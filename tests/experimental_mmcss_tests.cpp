// SPDX-License-Identifier: GPL-2.0-or-later
#include "experimental_mmcss.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>
#include <type_traits>
using namespace xone;
void require(bool value){if(!value)throw std::runtime_error("MMCSS lifecycle assertion failed");}
struct Fake {
    static inline int joins=0,priorities=0,leaves=0;
    static inline bool fail_join=false,fail_priority=false,fail_leave=false;
    static inline DWORD owner=0;static inline AVRT_PRIORITY requested=AVRT_PRIORITY_CRITICAL;
    static void reset(){joins=priorities=leaves=0;fail_join=fail_priority=fail_leave=false;owner=0;}
    static HANDLE join(DWORD *index)noexcept{++joins;owner=GetCurrentThreadId();require(*index==0);*index=42;return fail_join?nullptr:reinterpret_cast<HANDLE>(1);}
    static BOOL priority(HANDLE,AVRT_PRIORITY p)noexcept{++priorities;require(owner==GetCurrentThreadId());requested=p;return !fail_priority;}
    static BOOL leave(HANDLE)noexcept{++leaves;require(owner==GetCurrentThreadId());return !fail_leave;}
    static DWORD error()noexcept{return 123;}
};
struct Event {std::string phase;DWORD index;bool ok;DWORD error;};
struct Report {
    static inline std::vector<Event> events;
    void operator()(const char *phase,MmcssRole,AVRT_PRIORITY,DWORD index,bool ok,DWORD error)const noexcept{events.push_back({phase,index,ok,error});}
};
using Scope=ScopedExperimentalMmcss<Fake,Report>;
static_assert(!std::is_move_constructible_v<Scope> && !std::is_copy_constructible_v<Scope>);
struct NativeReport {
    bool *failed;
    void operator()(const char *phase,MmcssRole role,AVRT_PRIORITY priority,DWORD index,bool ok,DWORD error)const noexcept{
        if(!ok)*failed=true;
        MmcssJournal{}(phase,role,priority,index,ok,error);
    }
};
int main(int argc,char **argv){
    if(argc==3 && std::string(argv[1])=="--native-smoke"){
        initialize_diagnostics("mmcss-smoke",argv[2]);
        bool session_failed=false,tx_failed=false;
        std::thread session([&]{ScopedExperimentalMmcss<MmcssApi,NativeReport> scope(MmcssRole::session,MmcssMode::normal,{&session_failed});});
        std::thread tx([&]{ScopedExperimentalMmcss<MmcssApi,NativeReport> scope(MmcssRole::media_tx,MmcssMode::normal,{&tx_failed});});
        session.join();tx.join();diagnostic_journal.reset();
        require(!session_failed && !tx_failed);
        std::cout<<"Native Pro Audio NORMAL/NORMAL API lifecycle passed (no hardware or ETW assertion)\n";return 0;
    }
    require(parse_mmcss_mode(nullptr)==MmcssMode::off && parse_mmcss_mode(L"")==MmcssMode::off);
    require(parse_mmcss_mode(L"off")==MmcssMode::off && parse_mmcss_mode(L"pro-audio-normal")==MmcssMode::normal);
    require(parse_mmcss_mode(L"session-high")==MmcssMode::session_high && parse_mmcss_mode(L"typo")==MmcssMode::invalid);
    for(auto role:{MmcssRole::session,MmcssRole::media_tx})for(auto mode:{MmcssMode::off,MmcssMode::normal,MmcssMode::session_high,MmcssMode::invalid}){
        Fake::reset();Report::events.clear();
        {Scope scope(role,mode);require(Fake::leaves==0);}
        const bool active=mode==MmcssMode::normal || mode==MmcssMode::session_high;
        require(Fake::joins==int(active) && Fake::priorities==int(active) && Fake::leaves==int(active));
        if(active){require(Fake::requested==(role==MmcssRole::session && mode==MmcssMode::session_high?AVRT_PRIORITY_HIGH:AVRT_PRIORITY_NORMAL));require(Report::events.size()==3 && Report::events.back().index==42);}
    }
    Fake::reset();Fake::fail_join=true;Report::events.clear();
    {Scope scope(MmcssRole::session,MmcssMode::normal);}
    require(Fake::priorities==0 && Fake::leaves==0 && Report::events[0].error==123);
    Fake::reset();Fake::fail_priority=true;
    {Scope scope(MmcssRole::session,MmcssMode::normal);require(Fake::leaves==1);}
    require(Fake::leaves==1);
    Fake::reset();Fake::fail_priority=Fake::fail_leave=true;
    {Scope scope(MmcssRole::media_tx,MmcssMode::normal);require(Fake::leaves==1);Fake::fail_leave=false;}
    require(Fake::leaves==2);
    Fake::reset();try{Scope scope(MmcssRole::media_tx,MmcssMode::normal);throw 1;}catch(int){}
    require(Fake::leaves==1);
    // Recreated workers each own a fresh task index and clean up on that worker.
    for(int i=0;i<20;++i){Fake::reset();std::thread worker([]{Scope scope(MmcssRole::media_tx,MmcssMode::normal);});worker.join();require(Fake::joins==1 && Fake::leaves==1 && Fake::owner!=GetCurrentThreadId());}
    std::cout<<"MMCSS lifecycle, modes, failures, unwind and worker recreation passed\n";
}
