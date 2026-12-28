// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "scheduling_status.hpp"
#include <atomic>
#include <avrt.h>
#include <cwchar>
#include <type_traits>
#include <utility>
#pragma comment(lib,"avrt.lib")

namespace xone {
enum class MmcssMode {off,normal,session_high,invalid};
enum class MmcssRole {session,media_tx,receiver};
inline MmcssMode parse_mmcss_mode(const wchar_t *value)noexcept{
    if(!value || !*value || !std::wcscmp(value,L"off"))return MmcssMode::off;
    if(!std::wcscmp(value,L"pro-audio-normal"))return MmcssMode::normal;
    if(!std::wcscmp(value,L"session-high"))return MmcssMode::session_high;
    return MmcssMode::invalid;
}
// Independent switch: never accept the Session/main HIGH mode for a Receiver.
inline MmcssMode parse_receiver_mmcss_mode(const wchar_t *value)noexcept{
    const auto mode=parse_mmcss_mode(value);
    return mode==MmcssMode::session_high?MmcssMode::invalid:mode;
}
struct ExperimentalAudioProfile {
    // -1 means legacy environment; -2 means an invalid explicit profile.
    int profile=-1;
    MmcssMode session=MmcssMode::off,media_tx=MmcssMode::off,receiver=MmcssMode::off;
    MmcssMode mode(MmcssRole role)const noexcept{return role==MmcssRole::session?session:role==MmcssRole::media_tx?media_tx:receiver;}
    const char *id()const noexcept{
        constexpr const char *ids[]={"P0","P1","P2","P3","P4","P5","P6"};
        return profile>=0 && profile<7?ids[profile]:profile==-1?"legacy":"invalid";
    }
};
// An explicit profile is authoritative: inherited legacy switches cannot alter
// its matrix. Legacy parsing, including session-high, remains unchanged.
inline ExperimentalAudioProfile parse_audio_profile(const wchar_t *profile,const wchar_t *session_tx,const wchar_t *rx)noexcept{
    if(!profile || !*profile){
        const auto common=parse_mmcss_mode(session_tx);
        return {-1,common,common,parse_receiver_mmcss_mode(rx)};
    }
    if(profile[0]!=L'P' || profile[1]<L'0' || profile[1]>L'6' || profile[2]!=L'\0')
        return {-2,MmcssMode::invalid,MmcssMode::invalid,MmcssMode::invalid};
    const auto p=profile[1]-L'0';
    return {p,(p==1 || p==3 || p==4)?MmcssMode::normal:MmcssMode::off,
        (p==1 || p==3 || p==5 || p==6)?MmcssMode::normal:MmcssMode::off,
        (p==2 || p==3 || p==6)?MmcssMode::normal:MmcssMode::off};
}
inline bool has_explicit_audio_profile()noexcept{
    wchar_t unused[1]{};
    return GetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",unused,1)!=0;
}
inline void inherit_configured_audio_profile(const Json &config){
    if(has_explicit_audio_profile())return;
    const auto profile=configured_audio_profile(config);
    if(!profile.empty() && !SetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",profile.c_str()))
        throw std::runtime_error("Cannot configure the radio audio profile");
}
inline ExperimentalAudioProfile experimental_audio_profile()noexcept{
    wchar_t profile[32]{},common[32]{},rx[32]{};
    const auto pn=GetEnvironmentVariableW(L"XONE_AUDIO_PROFILE",profile,32);
    if(pn>=32)return {-2,MmcssMode::invalid,MmcssMode::invalid,MmcssMode::invalid};
#ifdef XONE_DEFAULT_AUDIO_PROFILE_P3
    if(!pn)return parse_audio_profile(L"P3",nullptr,nullptr);
#endif
    const auto cn=GetEnvironmentVariableW(L"XONE_MMCSS_MODE",common,32);
    const auto rn=GetEnvironmentVariableW(L"XONE_MMCSS_RX_MODE",rx,32);
    return parse_audio_profile(profile,cn>=32?L"invalid":common,rn>=32?L"invalid":rx);
}
inline MmcssMode experimental_mmcss_mode(MmcssRole role=MmcssRole::session)noexcept{
    return experimental_audio_profile().mode(role);
}
inline MmcssMode experimental_receiver_mmcss_mode()noexcept{
    return experimental_mmcss_mode(MmcssRole::receiver);
}
inline const char *mmcss_mode_name(MmcssMode mode)noexcept{
    return mode==MmcssMode::off?"off":mode==MmcssMode::normal?"pro-audio-normal":mode==MmcssMode::session_high?"session-high":"invalid";
}
inline void journal_audio_profile_config()noexcept{
    if constexpr(runtime_logging)try{
        const auto config=experimental_audio_profile();
        XONE_DIAGNOSTIC("audio_profile_config",{{"profile_id",config.id()},{"session_mode",mmcss_mode_name(config.session)},
            {"media_tx_mode",mmcss_mode_name(config.media_tx)},{"receiver_mode",mmcss_mode_name(config.receiver)},
            {"valid",config.session!=MmcssMode::invalid && config.media_tx!=MmcssMode::invalid && config.receiver!=MmcssMode::invalid}},
            config.session==MmcssMode::invalid || config.media_tx==MmcssMode::invalid || config.receiver==MmcssMode::invalid);
    }catch(...){}
}
struct MmcssApi {
    static HANDLE join(DWORD *index)noexcept{return AvSetMmThreadCharacteristicsW(L"Pro Audio",index);}
    static BOOL priority(HANDLE handle,AVRT_PRIORITY value)noexcept{return AvSetMmThreadPriority(handle,value);}
    static BOOL leave(HANDLE handle)noexcept{return AvRevertMmThreadCharacteristics(handle);}
    static DWORD error()noexcept{return GetLastError();}
};
struct MmcssRegistration {
    DWORD tid=0,registration_error=0,priority_error=0,revert_error=0;
    MmcssMode mode=MmcssMode::off;
    AVRT_PRIORITY priority=AVRT_PRIORITY_NORMAL;
    bool registered=false,priority_set=false,active=false;

    bool matches(MmcssMode requested)const noexcept{
        return tid && mode==requested && (requested==MmcssMode::off ||
            (requested!=MmcssMode::invalid && registered && priority_set && active));
    }
    Json json(HANDLE thread)const{
        if(!tid)return nullptr;
        const bool requested=mode==MmcssMode::normal || mode==MmcssMode::session_high;
        (void)thread;
        Json status={{"ThreadId",tid},{"RequestedMode",mmcss_mode_name(mode)},
            {"RequestedTask",requested?Json("Pro Audio"):Json(nullptr)},
            {"RequestedPriority",requested?Json(priority==AVRT_PRIORITY_HIGH?"HIGH":"NORMAL"):Json(nullptr)},
            {"Registered",registered},{"RegistrationError",registration_error},
            {"PrioritySet",priority_set},{"PriorityError",priority_error},{"ActiveAtStartup",active},
            {"RollbackError",revert_error}};
        XONE_AUDIO_TELEMETRY(
            const auto cpu=thread_cpu_100ns(thread);
            status["Cpu100ns"]=cpu?Json(*cpu):Json(nullptr);
        )
        return status;
    }
};
// Each worker publishes its startup result once. The existing thread owner
// samples CPU through its own handle during the normal status publication.
class PublishedMmcss {
    MmcssRegistration value_;
    std::atomic_bool ready_{false};
public:
    void publish(const MmcssRegistration &value)noexcept{
        value_=value;ready_.store(true,std::memory_order_release);
    }
    MmcssRegistration read()const noexcept{return ready_.load(std::memory_order_acquire)?value_:MmcssRegistration{};}
};
struct MmcssJournal {
    unsigned endpoint=0;
    void operator()(const char *phase,MmcssRole role,AVRT_PRIORITY priority,DWORD index,bool ok,DWORD error)const noexcept{
        if constexpr(runtime_logging)try{
            LARGE_INTEGER qpc{},frequency{};QueryPerformanceCounter(&qpc);QueryPerformanceFrequency(&frequency);
            Json fields={{"phase",phase},{"thread_role",role==MmcssRole::session?"Session/main":role==MmcssRole::media_tx?"Media TX":"Receiver"},
                {"task","Pro Audio"},{"requested_priority",static_cast<int>(priority)},
                {"requested_priority_name",priority==AVRT_PRIORITY_HIGH?"AVRT_PRIORITY_HIGH":"AVRT_PRIORITY_NORMAL"},
                {"task_index",index},{"success",ok},{"error",error},{"qpc",qpc.QuadPart},{"qpc_frequency",frequency.QuadPart}};
            if(role==MmcssRole::receiver){fields["endpoint"]=endpoint;fields["endpoint_hex"]=endpoint==0x84?"0x84":"0x85";fields["environment_variable"]="XONE_MMCSS_RX_MODE";}
            const auto config=experimental_audio_profile();
            if(config.profile!=-1){fields["profile_id"]=config.id();fields["environment_variable"]="XONE_AUDIO_PROFILE";}
            XONE_DIAGNOSTIC("experimental_mmcss",std::move(fields),!ok);
        }catch(...){} // Diagnostics must never terminate the audio worker.
    }
};
// Construct and destroy on the worker itself. No move, cross-thread ownership,
// per-packet calls, or changes to the Audio core's existing MMCSS registration.
template<class Api=MmcssApi,class Reporter=MmcssJournal>
class ScopedExperimentalMmcss {
    HANDLE handle_=nullptr;DWORD index_=0;
    MmcssRole role_;AVRT_PRIORITY priority_;Reporter report_;
    MmcssRegistration registration_;
    void leave()noexcept{
        const bool ok=Api::leave(handle_)!=FALSE;const auto error=ok?ERROR_SUCCESS:Api::error();
        report_("revert",role_,priority_,index_,ok,error);
        registration_.revert_error=error;
        if(ok)handle_=nullptr;
        registration_.active=handle_!=nullptr;
    }
public:
    explicit ScopedExperimentalMmcss(MmcssRole role)noexcept:ScopedExperimentalMmcss(role,experimental_mmcss_mode(role),Reporter{}){}
    explicit ScopedExperimentalMmcss(MmcssRole role,MmcssMode mode,Reporter report={})noexcept:
        role_(role),priority_(mode==MmcssMode::session_high && role==MmcssRole::session?AVRT_PRIORITY_HIGH:AVRT_PRIORITY_NORMAL),report_(std::move(report)){
        registration_.tid=GetCurrentThreadId();registration_.mode=mode;registration_.priority=priority_;
        if(mode==MmcssMode::off){
            if(experimental_audio_profile().profile>=0)report_("disabled",role_,priority_,index_,true,ERROR_SUCCESS);
            return;
        }
        if(mode==MmcssMode::invalid){
            registration_.registration_error=ERROR_INVALID_PARAMETER;
            report_("invalid_mode",role_,priority_,index_,false,ERROR_INVALID_PARAMETER);return;
        }
        handle_=Api::join(&index_);const auto error=handle_?ERROR_SUCCESS:Api::error();
        registration_.registered=registration_.active=handle_!=nullptr;
        registration_.registration_error=error;
        report_("register",role_,priority_,index_,handle_!=nullptr,error);
        if(!handle_)return;
        const bool ok=Api::priority(handle_,priority_)!=FALSE;const auto priority_error=ok?ERROR_SUCCESS:Api::error();
        registration_.priority_set=ok;registration_.priority_error=priority_error;
        report_("priority",role_,priority_,index_,ok,priority_error);
        if(!ok)leave(); // Roll back a partial registration; retry on exit if revert failed.
    }
    const MmcssRegistration &registration()const noexcept{return registration_;}
    ~ScopedExperimentalMmcss(){if(handle_)leave();}
    ScopedExperimentalMmcss(const ScopedExperimentalMmcss &)=delete;
    ScopedExperimentalMmcss &operator=(const ScopedExperimentalMmcss &)=delete;
};
// Shared worker entry seam for production and mock lifecycle tests. The caller
// invokes this on its jthread, so construction, work and cleanup share one TID.
// The USB loop, stop token and exception handling remain owned by Receiver.
template<class Api=MmcssApi,class Reporter=MmcssJournal,class Work>
void run_receiver_mmcss_worker(unsigned endpoint,Work &&work,Reporter report={},PublishedMmcss *published=nullptr){
    if constexpr(std::is_same_v<Reporter,MmcssJournal>)report.endpoint=endpoint;
    ScopedExperimentalMmcss<Api,Reporter> scope(MmcssRole::receiver,experimental_receiver_mmcss_mode(),std::move(report));
    if(published)published->publish(scope.registration());
    std::forward<Work>(work)();
}
}
