// SPDX-License-Identifier: GPL-2.0-or-later
// Private numeric IPC fixture, no hardware or installed runtime.
#include "audio_trace_ipc.hpp"
#include <iostream>
int wmain(int argc,wchar_t **argv){try{
    if(argc!=2)return 2;xone::AudioTraceMapping mapping(argv[1],true);xone::AudioTraceWriter writer(mapping.get());
    const auto now=xone::audio_trace_ns(std::chrono::steady_clock::now());
    for(uint64_t i=0;i<9000;++i){xone::AudioTraceEvent e;e.at_ns=now-4500000000ULL+i*500000;e.kind=1;e.count=8;e.frames[0]=i*8+1;
        writer.emit(e,{101,2,3});}
    std::cout<<"ready\n"<<std::flush;std::cin.get();return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
