// SPDX-License-Identifier: GPL-2.0-or-later
// Test harness: only loopback TCP and synthetic RF events; never opens WinUSB.
#include "usbip_native_output.hpp"
#include "gip_link.hpp"
#include "diagnostic_log.hpp"
#include "session_wake.hpp"
#include <iostream>
#include <thread>
#include <filesystem>
int main(int argc,char **argv){
    if(argc!=3 && argc!=4)return 2;
    try{
        if(GetEnvironmentVariableW(L"XONE_CPP_LOG_DIR",nullptr,0))xone::initialize_diagnostics("probe");
        const auto port=static_cast<uint16_t>(std::stoul(argv[1])),pid=static_cast<uint16_t>(std::stoul(argv[2],nullptr,16));
        const auto status=argc==4?std::filesystem::path(argv[3]).wstring():std::wstring{};
        xone::SessionWake wake;
        xone::WinEvent stopping(true);
        const xone::Bytes mac{1,2,3,4,5,6};
        xone::NativeUsbOutput server(port,mac,pid,pid!=0x0b12,status,false,true,{},&wake);server.event(1,1,mac);
        std::atomic_int next_status=0;
        std::jthread ack([&](std::stop_token stop){
            std::stop_callback signal_stop(stop,[&]{stopping.signal();});
            const HANDLE events[]={stopping.get(),wake.event()};
            while(WaitForMultipleObjects(2,events,FALSE,INFINITE)==WAIT_OBJECT_0+1){
                try{
                    for(const auto &tx:server.poll()){
                        const auto result=xone::RawGipOutput::Time::clock::now();
                        server.complete_at(tx.wcid,tx.token,next_status.exchange(0),{result,
                            tx.audio?result:xone::RawGipOutput::Time{}});
                    }
                }
                catch(const std::exception &e){std::cerr<<e.what()<<'\n';return;}
            }
        });
        std::cout<<"READY\n"<<std::flush;std::string command;
        while(std::getline(std::cin,command)){
            if(command=="audio"){xone::Bytes pcm(386);pcm[1]=6;for(size_t i=2;i<pcm.size();++i)pcm[i]=static_cast<uint8_t>(i);const auto wire=xone::encode_gip({0x60,32,1,0,pcm});server.event(4,1,wire);}
            else if(command=="input")server.event(2,1,xone::Bytes{3,32,1,4,0,0,0,0});
            else if(command=="fail-next"){next_status=-5;std::cout<<"ARMED\n"<<std::flush;}
            else if(command=="quit")break;
        }return 0;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
