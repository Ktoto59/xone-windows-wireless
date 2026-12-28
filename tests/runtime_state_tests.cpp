// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio_telemetry.hpp"
#include "runtime_state.hpp"
#include <iostream>
using namespace xone;using namespace std::chrono_literals;
void require(bool value){if(!value)throw std::runtime_error("Memory IPC assertion failed");}
template<class F> void until(F test){const auto end=std::chrono::steady_clock::now()+3s;while(!test()){if(std::chrono::steady_clock::now()>end)throw std::runtime_error("Memory IPC wait timed out");std::this_thread::sleep_for(1ms);}}
Json process_identity(HANDLE process,DWORD pid){
    FILETIME born{},exit{},kernel{},user{};
    require(GetProcessTimes(process,&born,&exit,&kernel,&user)!=FALSE);
    const auto ticks=(uint64_t(born.dwHighDateTime)<<32|born.dwLowDateTime)+504911232000000000ULL;
    return {{"Pid",pid},{"StartTicks",ticks}};
}
int serve_setup_fixture(const std::filesystem::path &root,std::wstring_view mode){
    if(mode==L"unowned"){
        std::cout<<"READY"<<std::endl;
        std::this_thread::sleep_for(26s);
        return 0;
    }
    RuntimeState memory(root,true);
    const auto host=process_identity(GetCurrentProcess(),GetCurrentProcessId());
    Json radio;
    HANDLE child_process=nullptr;
    if(mode==L"normal" || mode==L"hung"){
        const auto exe=root/L"outputs/xone-probe-cpp.exe";
        auto command=L"\""+exe.wstring()+L"\" run \""+root.wstring()+L"\" "+std::wstring(mode);
        STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
        require(CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child)!=FALSE);
        CloseHandle(child.hThread);child_process=child.hProcess;
        radio=process_identity(child_process,child.dwProcessId);
    }
    const auto publish=[&](const char *phase){
        memory.publish(RuntimeState::host,Json({{"Phase",phase},{"Process",host},{"CleanupErrors",Json::array()}}).dump());
    };
    publish("Testing");
    memory.publish(RuntimeState::running,Json({{"Running",child_process!=nullptr},{"Worker",host},{"Radio",radio}}).dump());
    until([&]{return memory.read(RuntimeState::running).contains("Radio");});
    std::cout<<"READY"<<std::endl;
    const bool stopped=WaitForSingleObject(memory.stop_event(),26000)==WAIT_OBJECT_0;
    bool radio_stopped=true;
    if(child_process){
        radio_stopped=WaitForSingleObject(child_process,0)==WAIT_OBJECT_0;
        CloseHandle(child_process);
    }
    if(stopped && radio_stopped && mode!=L"host-fails"){publish("Stopped");return 0;}
    return 1;
}
int wmain(int argc,wchar_t **argv){try{
    if(argc==4 && std::wstring_view(argv[1])==L"--setup-fixture")
        return serve_setup_fixture(argv[2],argv[3]);
    if(argc==4 && std::wstring_view(argv[1])==L"run"){
        if(std::wstring_view(argv[3])==L"hung"){std::this_thread::sleep_for(23s);return 0;}
        RuntimeState memory(argv[2],false);
        return WaitForSingleObject(memory.radio_stop_event(),20000)==WAIT_OBJECT_0 && !memory.stopped()?0:1;
    }
    if(argc==3 && std::wstring_view(argv[1])==L"--serve"){
        RuntimeState memory(argv[2],true);
        const auto identity=process_identity(GetCurrentProcess(),GetCurrentProcessId());
        memory.publish(RuntimeState::host,Json({{"Phase","Testing"},{"Process",identity},{"RequestedHeadsetReceiveMode","low-latency"}}).dump());
        memory.publish(RuntimeState::running,Json({{"Running",true},{"Worker",identity},{"Radio",identity}}).dump());
        const auto now=GetTickCount64();
        Json audio_schedule={{"RadioPid",GetCurrentProcessId()},{"PublishedTickMs",now},
            {"Profile",{{"Selected","P3"},{"Applied","P3"},{"State","Applied"}}},
            {"Rx",{{"0x84",{{"Depth",4},{"SubmissionErrors",0}}}}}};
        Json controller={{"Wcid",1},{"SessionGeneration",5},{"Mac","fixture-mac"}};
        Json slot={{"RadioPid",GetCurrentProcessId()},{"Wcid",1},{"AssociationId",2},{"Generation",3},{"PublishedTickMs",now},
            {"RadioConnected",false},{"RadioAssociated",false},{"Ready",false},{"UsbImported",false},
            {"RecoveryRequired",false},{"AudioLayoutSupported",true},{"VirtualSerial","fixture-private"}};
        XONE_AUDIO_TELEMETRY(
            audio_schedule["TxMediaQueueDrops"]=0;
            audio_schedule["Delays"]={{"CoreToSession",{{"Count",10},{"MaxUs",8000},{"Over1ms",4}}}};
            controller["UsbTx"]={{"AudioPackets",8},{"MaxUs",2000},{"AudioStartGapBuckets",{0,0,8}}};
            slot["RenderRephases"]=2;
            slot["RenderPcmDiscardedFrames"]=0;
            slot["RenderBlockedByTx"]={{"Episodes",2},{"MaxUs",17000}};
        )
        const Json radio={{"AudioScheduling",audio_schedule},{"Controllers",Json::array({controller})},
            {"AudioTelemetryEnabled",bool(XONE_ENABLE_AUDIO_TELEMETRY)}};
        memory.publish(RuntimeState::radio,radio.dump());
        memory.publish(0,slot.dump());
        until([&]{return memory.read(RuntimeState::host).value("Phase",std::string{})=="Testing";});
        std::cout<<"READY"<<std::endl;return WaitForSingleObject(memory.stop_event(),15000)==WAIT_OBJECT_0?0:1;
    }
    if(argc==3 && std::wstring_view(argv[1])==L"--client"){
        RuntimeState memory(argv[2],false);memory.publish(0,"{\"Generation\":7,\"Ready\":true}",true);
        require(WaitForSingleObject(memory.radio_stop_event(),3000)==WAIT_OBJECT_0);
        require(!memory.stopped());return 0;
    }
    const auto root=std::filesystem::absolute(L"work/memory-state-test-"+std::to_wstring(GetCurrentProcessId()));
    require(!std::filesystem::exists(root));
    {
        RuntimeState owner(root,true),reader(root,false);owner.publish(RuntimeState::host,"{\"Phase\":\"Ready\"}",true);
        until([&]{return reader.read(RuntimeState::host).value("Phase",std::string{})=="Ready";});
        std::mutex mutex;std::condition_variable wake;bool held=false,release=false;
        std::thread slow([&]{HANDLE lock=OpenMutexW(SYNCHRONIZE|MUTEX_MODIFY_STATE,FALSE,(RuntimeState::name(root)+L"-lock").c_str());
            require(lock && WaitForSingleObject(lock,1000)==WAIT_OBJECT_0);{std::unique_lock guard(mutex);held=true;wake.notify_all();wake.wait(guard,[&]{return release;});}ReleaseMutex(lock);CloseHandle(lock);});
        {std::unique_lock lock(mutex);require(wake.wait_for(lock,1s,[&]{return held;}));}
        const auto before=std::chrono::steady_clock::now();for(unsigned n=0;n<1000;++n)owner.publish(1,Json({{"Counter",n}}).dump(),true);
        require(std::chrono::steady_clock::now()-before<250ms);
        {std::lock_guard lock(mutex);release=true;}wake.notify_all();slow.join();
        until([&]{return reader.read(1).value("Counter",0u)==999;});
        bool rejected=false;try{owner.publish(0,std::string(65536,'x'));}catch(const std::runtime_error &){rejected=true;}require(rejected);
        wchar_t executable[32768]{};require(GetModuleFileNameW(nullptr,executable,32768)!=0);
        std::wstring command=L"\""+std::wstring(executable)+L"\" --client \""+root.wstring()+L"\"";
        STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION child{};
        require(CreateProcessW(executable,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child)!=FALSE);
        CloseHandle(child.hThread);until([&]{return reader.read(0).value("Generation",0u)==7;});
        owner.request_radio_stop();require(WaitForSingleObject(child.hProcess,3000)==WAIT_OBJECT_0);DWORD exit=1;require(GetExitCodeProcess(child.hProcess,&exit)!=FALSE && exit==0);CloseHandle(child.hProcess);
        owner.request_stop();require(reader.stopped());
        RuntimeState isolated(root.wstring()+L"-other",true);require(!isolated.stopped() && isolated.read(0).empty());
    }
    bool missing=false;try{RuntimeState reader(root,false);}catch(const std::runtime_error &){missing=true;}require(missing);
    require(!std::filesystem::exists(root));
    std::cout<<"PASS memory IPC: cross-process state/events, coalescing, slow observer isolation, bounds, lifetime and no files\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
