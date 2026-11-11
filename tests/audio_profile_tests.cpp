// SPDX-License-Identifier: GPL-2.0-or-later
#include "experimental_mmcss.hpp"
#include <array>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace xone;
void check(bool ok,const std::source_location where=std::source_location::current()){
    if(!ok){std::cerr<<"Audio profile assertion failed at "<<where.line()<<'\n';throw std::runtime_error("Audio profile assertion failed");}
}
struct SavedEnvironment {
    const wchar_t *name;std::wstring value;bool present=false;
    explicit SavedEnvironment(const wchar_t *key):name(key){
        const auto size=GetEnvironmentVariableW(name,nullptr,0);present=size!=0;
        if(present){value.resize(size);GetEnvironmentVariableW(name,value.data(),size);value.resize(size-1);}
    }
    ~SavedEnvironment(){SetEnvironmentVariableW(name,present?value.c_str():nullptr);}
};
struct Fake {
    static inline int joins=0,priorities=0,leaves=0;
    static inline bool fail_join=false,fail_priority=false,fail_leave=false;
    static inline DWORD owner=0;static inline AVRT_PRIORITY requested=AVRT_PRIORITY_CRITICAL;
    static void reset(){joins=priorities=leaves=0;fail_join=fail_priority=fail_leave=false;owner=0;}
    static HANDLE join(DWORD *index)noexcept{++joins;owner=GetCurrentThreadId();check(*index==0);*index=17;return fail_join?nullptr:reinterpret_cast<HANDLE>(1);}
    static BOOL priority(HANDLE,AVRT_PRIORITY value)noexcept{++priorities;check(owner==GetCurrentThreadId());requested=value;return !fail_priority;}
    static BOOL leave(HANDLE)noexcept{++leaves;check(owner==GetCurrentThreadId());return !fail_leave;}
    static DWORD error()noexcept{return 123;}
};
struct Event {std::string phase;MmcssRole role;AVRT_PRIORITY priority;DWORD tid,index;bool success;DWORD error;};
struct Report {
    static inline std::vector<Event> events;
    void operator()(const char *phase,MmcssRole role,AVRT_PRIORITY priority,DWORD index,bool success,DWORD error)const noexcept{
        events.push_back({phase,role,priority,GetCurrentThreadId(),index,success,error});
    }
};
using Scope=ScopedExperimentalMmcss<Fake,Report>;
void scope_case(MmcssRole role,bool enabled,unsigned endpoint=0){
    Fake::reset();Report::events.clear();DWORD tid=0;
    std::jthread worker([&]{
        tid=GetCurrentThreadId();
        if(endpoint)run_receiver_mmcss_worker<Fake,Report>(endpoint,[]{});
        else {Scope scope(role);}
    });worker.join();
    check(tid!=GetCurrentThreadId());
    check(Fake::joins==int(enabled) && Fake::priorities==int(enabled) && Fake::leaves==int(enabled));
    check(Report::events.size()==(enabled?3u:1u));
    for(const auto &event:Report::events)check(event.tid==tid && event.role==role && event.priority==AVRT_PRIORITY_NORMAL && event.success && event.error==0);
    check(Report::events.front().phase==(enabled?"register":"disabled"));
    if(enabled){check(Fake::requested==AVRT_PRIORITY_NORMAL);check(Report::events.back().phase=="revert");}
}
int main(){
    SavedEnvironment profile(L"XONE_AUDIO_PROFILE"),common(L"XONE_MMCSS_MODE"),rx(L"XONE_MMCSS_RX_MODE");
    const std::array<std::array<bool,3>,7> matrix={{{false,false,false},{true,true,false},{false,false,true},{true,true,true},{true,false,false},{false,true,false},{false,true,true}}};
    constexpr std::array<MmcssRole,3> roles={MmcssRole::session,MmcssRole::media_tx,MmcssRole::receiver};
    // Explicit matrix overrides every inherited legacy value, including HIGH.
    for(const auto *legacy:{L"off",L"pro-audio-normal",L"session-high",L"bad"}){
        SetEnvironmentVariableW(L"XONE_MMCSS_MODE",legacy);SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",legacy);
        for(int p=0;p<7;++p){
            const auto id=L"P"+std::to_wstring(p);SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",id.c_str());
            const auto config=experimental_audio_profile();check(config.profile==p && config.id()==std::string("P")+std::to_string(p));
            for(size_t r=0;r<roles.size();++r){
                check(config.mode(roles[r])==(matrix[p][r]?MmcssMode::normal:MmcssMode::off));
                scope_case(roles[r],matrix[p][r],roles[r]==MmcssRole::receiver?0x84:0);
            }
            scope_case(MmcssRole::receiver,matrix[p][2],0x85);
        }
    }
    for(const auto *bad:{L"P",L"P7",L"p0",L"P00",L"unknown"}){
        SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",bad);const auto config=experimental_audio_profile();check(config.profile==-2);
        for(const auto role:roles){
            check(config.mode(role)==MmcssMode::invalid);Fake::reset();Report::events.clear();{Scope scope(role);}
            check(Fake::joins==0 && Fake::priorities==0 && Fake::leaves==0);
            check(Report::events.size()==1 && Report::events[0].phase=="invalid_mode" && !Report::events[0].success);
        }
    }
    SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",std::wstring(80,L'P').c_str());
    check(experimental_audio_profile().profile==-2);
#ifdef XONE_DEFAULT_AUDIO_PROFILE_P6
    SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",nullptr);
    SetEnvironmentVariableW(L"XONE_MMCSS_MODE",L"session-high");
    SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",L"off");
    check(experimental_audio_profile().profile==6);
    scope_case(MmcssRole::session,false);
    scope_case(MmcssRole::media_tx,true);
    scope_case(MmcssRole::receiver,true,0x84);
    scope_case(MmcssRole::receiver,true,0x85);
#else
    for(const auto *absent:{static_cast<const wchar_t *>(nullptr),L""}){
        SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",absent);
        for(const auto *legacy:{static_cast<const wchar_t *>(nullptr),L"",L"off",L"pro-audio-normal",L"session-high",L"bad"}){
            SetEnvironmentVariableW(L"XONE_MMCSS_MODE",legacy);
            for(const auto *receiver:{static_cast<const wchar_t *>(nullptr),L"off",L"pro-audio-normal",L"session-high",L"bad"}){
                SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",receiver);const auto config=experimental_audio_profile();
                check(config.profile==-1 && config.session==parse_mmcss_mode(legacy) && config.media_tx==parse_mmcss_mode(legacy));
                check(config.receiver==parse_receiver_mmcss_mode(receiver));
                check(experimental_mmcss_mode()==parse_mmcss_mode(legacy) && experimental_receiver_mmcss_mode()==parse_receiver_mmcss_mode(receiver));
            }
        }
    }
    SetEnvironmentVariableW(L"XONE_MMCSS_MODE",std::wstring(80,L'x').c_str());
    SetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",std::wstring(80,L'x').c_str());
    check(experimental_mmcss_mode()==MmcssMode::invalid && experimental_receiver_mmcss_mode()==MmcssMode::invalid);
#endif
    // Failure rollback and worker restart use the selected per-role mode.
    SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",L"P3");
    for(const auto role:roles){
        Fake::reset();Fake::fail_join=true;{Scope scope(role);}check(Fake::joins==1 && Fake::priorities==0 && Fake::leaves==0);
        Fake::reset();Fake::fail_priority=true;{Scope scope(role);check(Fake::leaves==1);}check(Fake::leaves==1);
        Fake::reset();Fake::fail_priority=Fake::fail_leave=true;{Scope scope(role);check(Fake::leaves==1);Fake::fail_leave=false;}check(Fake::leaves==2);
        Fake::reset();try{Scope scope(role);throw 1;}catch(int){}check(Fake::leaves==1);
        for(int restart=0;restart<4;++restart)scope_case(role,true,role==MmcssRole::receiver?0x84:0);
    }
    // Startup telemetry carries the matrix once; scopes identify disabled TIDs.
    std::vector<Json> rows;
    diagnostic_journal=std::make_unique<DiagnosticJournal>(L"unused","profile-test",DiagnosticJournal::Limits{},[&](bool anomaly,const Json &row){
        if(!anomaly && (row["operation"]=="audio_profile_config" || row["operation"]=="experimental_mmcss"))rows.push_back(row);
    });
    SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",L"P4");journal_audio_profile_config();
    {ScopedExperimentalMmcss<Fake> scope(MmcssRole::media_tx);}
    diagnostic_journal.reset();check(rows.size()==2);
    check(rows[0]["operation"]=="audio_profile_config" && rows[0]["fields"]["profile_id"]=="P4" && rows[0]["fields"]["valid"]==true);
    check(rows[0]["fields"]["session_mode"]=="pro-audio-normal" && rows[0]["fields"]["media_tx_mode"]=="off" && rows[0]["fields"]["receiver_mode"]=="off");
    check(rows[1]["fields"]["phase"]=="disabled" && rows[1]["pid"]==GetCurrentProcessId() && rows[1]["thread"]==GetCurrentThreadId());
    std::cout<<"Seven audio profiles: matrix/independence, legacy precedence, invalid/overlong, no extra APIs, failure rollback, same-thread Revert/restart and journal passed\n";
}
