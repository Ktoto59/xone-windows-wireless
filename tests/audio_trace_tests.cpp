// SPDX-License-Identifier: GPL-2.0-or-later
#include "usbip_native_core.hpp"
#include "gip_link.hpp"
#include "audio_trace_analysis.hpp"
#include <iostream>
#include <thread>
#include <source_location>
using namespace xone;using namespace xone::usbip;using namespace std::chrono_literals;
void check(bool value,const std::source_location where=std::source_location::current()){
    if(!value)throw std::runtime_error("Audio trace assertion at line "+std::to_string(where.line()));
}
void rings(){
    AudioTraceRing<8> ring;
    for(uint64_t n=1;n<=25;++n){AudioTraceEvent e;e.at_ns=n;e.frames.fill(n);ring.push(e);}
    AudioTraceEvent out;check(!ring.read(1,out) && !ring.read(17,out));
    for(uint64_t n=18;n<=25;++n){check(ring.read(n,out));check(out.at_ns==n && out.frames[7]==n);}
    AudioTraceRing<64> concurrent;std::atomic_bool done=false;std::atomic_uint64_t successful=0;
    std::jthread writer([&]{for(uint64_t n=1;n<=100000;++n){
        std::array<uint64_t,25> words;words.fill(n);concurrent.push(std::bit_cast<AudioTraceEvent>(words));
    }done.store(true,std::memory_order_release);});
    do{const auto end=concurrent.published.load(std::memory_order_acquire);
        const auto begin=end>64?end-63:1;
        for(auto n=begin;n<=end;++n)if(concurrent.read(n,out)){
            const auto words=std::bit_cast<std::array<uint64_t,25>>(out);
            for(auto word:words)check(word==n);++successful;
        }
    }while(!done.load(std::memory_order_acquire));
    writer.join();check(successful>0 && concurrent.read(100000,out));
    AudioFrameOrder order;check(order.observe(1)==AudioReason::none);check(order.observe(2)==AudioReason::none);
    check(order.observe(4)==AudioReason::gap);check(order.observe(4)==AudioReason::duplicate);
    check(order.observe(3)==AudioReason::reordered);check(order.observe(2)==AudioReason::duplicate);
    check(order.last==4 && order.gaps==1 && order.duplicates==2 && order.reordered==1);
    AudioFrameOrder permutation;for(auto id:{1u,3u,2u,4u,5u})permutation.observe(id);
    check(permutation.reordered==1 && permutation.duplicates==0 && permutation.gaps==1 && permutation.unresolved==0 && permutation.recovered==1);
}
Request setup(uint32_t seq,std::array<uint8_t,8> bytes){Request r;r.command=1;r.seq=seq;r.setup=bytes;return r;}
Request render(uint32_t seq,unsigned count=8){Request r;r.command=1;r.seq=seq;r.ep=2;r.count=static_cast<int32_t>(count);
    for(unsigned n=0;n<count;++n){auto data=encode_gip({0x60,32,1,0,Bytes(192,0x5a)});
        r.iso.push_back({static_cast<uint32_t>(r.data.size()),static_cast<uint32_t>(data.size()),0,0});r.data.insert(r.data.end(),data.begin(),data.end());}
    r.length=static_cast<int32_t>(r.data.size());return r;
}
void imported(Core &core,Core::Clock::time_point now){core.imported();core.submit(setup(1,{0,9,1,0,0,0,0,0}),now);core.submit(setup(2,{1,11,1,0,1,0,0,0}),now);core.replies();}
struct Run {uint64_t digest=1469598103934665603ULL;size_t sends=0;};
void hash(Run &run,uint64_t value){for(unsigned i=0;i<8;++i){run.digest^=(value>>(8*i))&255;run.digest*=1099511628211ULL;}}
Run stream(AudioTraceLayout *trace){
    audio_trace_layout=trace;Run result;const auto p=profile(0x0b32,true);Core core(p,true);const auto start=Core::Clock::time_point{}+1h;
    core.radio(1,1,Bytes{1,2,3,4,5,6},start);imported(core,start);Bytes body(386);body[1]=6;const auto mic=encode_gip({0x60,32,1,0,body});
    for(unsigned n=0;n<250;++n){const auto now=start+n*8ms;
        if(!core.ready())imported(core,now);
        core.radio(4,1,mic,now,now-100us);core.submit(render(100+n),now);core.tick(now);
        if(const auto wake=core.wake_at(now))hash(result,audio_trace_ns(*wake));
        for(const auto &tx:core.outbound()){
            ++result.sends;for(auto byte:tx.data)hash(result,byte);
            hash(result,audio_trace_ns(tx.scheduled_at));hash(result,audio_trace_ns(tx.media_deadline));
            const auto parsed=parse_gip(tx.data);check(parsed.size()==1 && parsed[0].payload==Bytes(1536,0x5a));
            core.complete(1,tx.token,n==50?-18:n==120?-5:0,now+100us);
        }
        for(const auto &reply:core.replies())for(auto byte:reply)hash(result,byte);
    }
    core.submit(render(1000,2),start+2001ms);core.replies();core.tick(start+2200ms); // accepted orphan expires
    core.radio(3,1,{},start+2201ms);audio_trace_layout=nullptr;return result;
}
void production(){
    const auto off=stream(nullptr);auto layout=std::make_unique<AudioTraceLayout>();
    const auto on=stream(layout.get());check(off.digest==on.digest && off.sends==on.sends);
#ifndef XONE_DISABLE_AUDIO_TRACE
    uint64_t receives=0,stages=0,sends=0,completes=0,aged=0,uncertain=0,rx=0,lifecycle=0;
    for(const auto &lane:layout->lane){const auto end=lane.ring.published.load();for(uint64_t n=1;n<=end;++n){AudioTraceEvent e;check(lane.ring.read(n,e));
        check(e.stream!=0);const auto kind=static_cast<AudioEvent>(e.kind);
        if(kind==AudioEvent::receive){++receives;check(e.frames[0]>0 && e.count<=32 && e.time_b>e.time_a);}
        if(kind==AudioEvent::stage)++stages;
        if(kind==AudioEvent::send){++sends;check(e.count==8 && e.time_b>e.at_ns);for(unsigned i=1;i<8;++i)check(e.frames[i]>e.frames[i-1]);}
        if(kind==AudioEvent::complete){++completes;check(e.token!=0 && e.frames[0]>0);}
        if(kind==AudioEvent::drop && e.reason==uint64_t(AudioReason::age))++aged;
        if(kind==AudioEvent::drop && e.reason==uint64_t(AudioReason::uncertain))++uncertain;
        if(kind==AudioEvent::rx){++rx;check(e.time_b-e.time_a==100000);}
        if(kind==AudioEvent::lifecycle)++lifecycle;
    }}
    check(receives==251 && stages==251 && sends==on.sends && completes==sends && aged>=2 && uncertain>0 && rx==250 && lifecycle>=5);
#else
    for(const auto &lane:layout->lane)check(lane.ring.published.load()==0);check(layout->next_stream.load()==0);
#endif
    std::cout<<"signature="<<off.digest<<" sends="<<off.sends<<'\n';
}
void cost(){
    AudioTraceRing<8192> *unused=nullptr;(void)unused;auto ring=std::make_unique<AudioTraceRing<8192>>();AudioTraceEvent e;e.frames.fill(42);
    for(unsigned n=0;n<8192;++n)ring->push(e);
    std::array<int64_t,101> durations;
    for(auto &elapsed:durations){const auto start=std::chrono::steady_clock::now();for(unsigned n=0;n<1000;++n)ring->push(e);
        elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count()/1000;}
    std::sort(durations.begin(),durations.end());std::cout<<"ring_event_ns median="<<durations[50]<<" p99_batch_average="<<durations[99]<<" mapping_bytes="<<sizeof(AudioTraceLayout)<<'\n';
}
void early_rejection(){
#ifndef XONE_DISABLE_AUDIO_TRACE
    auto layout=std::make_unique<AudioTraceLayout>();audio_trace_layout=layout.get();const auto p=profile(0x0b32,true);
    {Core c(p,true);const auto at=Core::Clock::time_point{}+1h;c.radio(1,1,Bytes{1,2,3,4,5,6},at);imported(c,at);
        Bytes body(386);body[1]=6;c.radio(4,1,encode_gip({0x60,32,1,0,body}),at);
        for(unsigned i=0;i<64;++i)c.submit(render(100+i),at);
        auto rejected=render(999,16);rejected.iso={{0,static_cast<uint32_t>(rejected.length),0,0}};rejected.count=1;
        c.submit(std::move(rejected),at);check(c.stats().pcm_received==512 && c.progress().render==64);
        bool received=false,dropped=false;
        for(const auto &lane:layout->lane)for(uint64_t n=1;n<=lane.ring.published.load();++n){AudioTraceEvent e;check(lane.ring.read(n,e));
            if(e.urb==999 && (e.kind==uint64_t(AudioEvent::receive) || e.kind==uint64_t(AudioEvent::drop))){check(e.frames[0]==513 && e.count==16);received|=e.kind==uint64_t(AudioEvent::receive);
                dropped|=e.kind==uint64_t(AudioEvent::drop) && e.reason==uint64_t(AudioReason::capacity);}}
        check(received && dropped);
    }audio_trace_layout=nullptr;
#endif
}
AudioTraceEvent event(AudioEvent kind,uint32_t token=0){AudioTraceEvent e;e.stream=1;e.generation=1;e.import=1;e.kind=uint64_t(kind);e.token=token;return e;}
void origins(std::vector<AudioTraceEvent> &events,uint64_t first,unsigned count,uint32_t urb,uint64_t ordinal,int32_t frame){
    auto e=event(AudioEvent::receive);e.urb=urb;e.frames[0]=first;e.count=count;e.value_a=ordinal;e.value_b=static_cast<uint32_t>(frame);events.push_back(e);
    e.kind=uint64_t(AudioEvent::stage);events.push_back(e);
    e.kind=uint64_t(AudioEvent::source);e.time_a=static_cast<uint32_t>(frame);e.time_b=0;e.value_b=ordinal;
    for(unsigned at=0;at<count;at+=8){e.value_a=first+at;e.count=std::min(8u,count-at);e.frames.fill(0);
        for(unsigned i=0;i<e.count;++i)e.frames[i]=uint64_t(at+i+1)|(uint64_t(at+i)<<16);events.push_back(e);}
}
void block(std::vector<AudioTraceEvent> &events,uint32_t token,std::array<uint64_t,8> ids){
    auto e=event(AudioEvent::send,token);e.count=8;e.frames=ids;e.error=token;events.push_back(e);
    e=event(AudioEvent::tx_enqueued,token);events.push_back(e);
    e=event(AudioEvent::tx_start,token);events.push_back(e);
    e=event(AudioEvent::usb_submit,token);e.count=1600;events.push_back(e);
}
void success(std::vector<AudioTraceEvent> &events,uint32_t token,uint64_t timestamp){auto e=event(AudioEvent::usb_result,token);e.at_ns=timestamp;e.status=0;e.transferred=1600;events.push_back(e);}
void order_analysis(){
    // Actual packet-shaped metadata: 1,3,2,4,5 in the first eight-frame block.
    // Both physical writes succeed, all source frames occur exactly once, and
    // regenerated radio GIP sequences still increase (1,2).
    std::vector<AudioTraceEvent> e;origins(e,1,16,10,1,100);
    block(e,1,{1,3,2,4,5,6,7,8});block(e,2,{9,10,11,12,13,14,15,16});success(e,1,100);success(e,2,200);
    auto audit=analyze_audio_order(e).at(0);
    check(audit["ConfirmedDiscardedUnique"]==0 && audit["UsbFailures"]==0 && audit["ReceivedWithoutUsbSuccessInWindow"]==0);
    check(audit["UsbSuccessUnique"]==16 && audit["CoreSendOrder"]["Reordered"]==1 && audit["UsbSuccessOrder"]["Reordered"]==1);
    check(audit["CoreSendOrder"]["UnresolvedGaps"]==0 && audit["UsbSuccessOrder"]["UnresolvedGaps"]==0 && audit["WithinUrbBacksteps"]==1);
    check(audit["ReceiveOrder"]["Reordered"]==0 && audit["StageOrder"]["Reordered"]==0 && audit["TxQueueOrder"]["Reordered"]==1);
    std::cout<<"permutation_audit="<<audit.dump()<<'\n';
    e.clear();origins(e,1,8,10,1,100);block(e,1,{1,2,2,4,5,6,7,8});success(e,1,100);
    audit=analyze_audio_order(e).at(0);check(audit["UsbSuccessOrder"]["Duplicates"]==1 && audit["UsbSuccessOrder"]["UnresolvedGaps"]==1);
    check(audit["ReceivedWithoutUsbSuccessInWindow"]==1 && audit["UsbFailures"]==0 && audit["ConfirmedDiscardedUnique"]==0);
    e.clear();origins(e,1,8,10,1,100);block(e,1,{1,2,3,4,5,6,7,8});
    e.back().at_ns=60;e.back().time_b=50;success(e,1,100);e.back().time_b=50;
    audit=analyze_audio_order(e).at(0);check(audit["LateUsbSubmissions"]==1 && audit["SuccessfulAfterMediaDeadline"]==1);
    check(audit["UsbFailures"]==0 && audit["ConfirmedDiscardedUnique"]==0 && audit["ReceivedWithoutUsbSuccessInWindow"]==0);
    // Early-completed short fragments can reuse the same USB/IP sequence ID.
    // Their arrival ordinal, not Request.seq, preserves the two provenances.
    e.clear();origins(e,1,2,50,1,100);origins(e,3,6,50,2,102);block(e,1,{1,3,2,4,5,6,7,8});success(e,1,100);
    audit=analyze_audio_order(e).at(0);check(audit["CrossUrbBacksteps"]==1 && audit["ReceivedWithoutUsbSuccessInWindow"]==0 && audit["ConfirmedDiscardedUnique"]==0);
    e.clear();origins(e,1,2,50,1,100);origins(e,3,6,50,2,102);block(e,1,{1,2,3,4,5,6,7,8});success(e,1,100);
    audit=analyze_audio_order(e).at(0);check(audit["InputUrbSequenceRawRepeats"]==1 && audit["CrossUrbBacksteps"]==0 && audit["CoreSendOrder"]["Reordered"]==0);
    // Ordered core packets, but fully successful physical completions arrive
    // as 1,3,2,4,5. No loss counter is needed to recognize this temporal fault.
    e.clear();origins(e,1,40,10,1,100);
    for(unsigned packet=0;packet<5;++packet){std::array<uint64_t,8> ids;for(unsigned i=0;i<8;++i)ids[i]=packet*8+i+1;block(e,packet+1,ids);}
    uint64_t at=100;for(auto token:{1u,3u,2u,4u,5u})success(e,token,at++);
    audit=analyze_audio_order(e).at(0);check(audit["CoreSendOrder"]["Reordered"]==0 && audit["UsbCompletionTokenBacksteps"]==1);
    check(audit["TxQueueOrder"]["Reordered"]==0 && audit["UsbSubmitOrder"]["Reordered"]==0);
    check(audit["UsbSuccessOrder"]["Reordered"]==8 && audit["UsbSuccessOrder"]["UnresolvedGaps"]==0);
    check(audit["ConfirmedDiscardedUnique"]==0 && audit["UsbFailures"]==0 && audit["ReceivedWithoutUsbSuccessInWindow"]==0);
    std::cout<<"usb_completion_audit="<<audit.dump()<<'\n';
    std::cout<<"PASS: 1,3,2,4,5 permutation with zero loss; short-fragment cross-URB order; successful USB completion permutation\n";
}
void upstream_order(){
#ifndef XONE_DISABLE_AUDIO_TRACE
    auto layout=std::make_unique<AudioTraceLayout>();audio_trace_layout=layout.get();const auto p=profile(0x0b32,true);
    std::vector<AudioTraceEvent> physical;
    {Core c(p,true);const auto start=Core::Clock::time_point{}+1h;c.radio(1,1,Bytes{1,2,3,4,5,6},start);imported(c,start);
        Bytes mic(386);mic[1]=6;unsigned index=0;
        for(auto source:{1,3,2,4,5}){const auto now=start+index*8ms;c.radio(4,1,encode_gip({0x60,32,1,0,mic}),now);
            auto r=render(100+index);r.frame=(source-1)*8;
            // Only synthetic test headers change; all 192-byte PCM payloads
            // remain byte-for-byte identical through production Core.
            for(unsigned i=0;i<8;++i)r.data[r.iso[i].offset+2]=static_cast<uint8_t>((source-1)*8+i+1);
            c.submit(std::move(r),now);auto tx=c.outbound();check(tx.size()==1 && tx[0].data[2]==index+1);
            const auto wire=parse_gip(tx[0].data);check(wire[0].payload==Bytes(1536,0x5a));
            auto submit=event(AudioEvent::usb_submit,tx[0].token);submit.stream=tx[0].trace.stream;submit.generation=tx[0].trace.generation;submit.import=tx[0].trace.import;submit.count=1600;
            physical.push_back(submit);auto done=submit;done.kind=uint64_t(AudioEvent::usb_result);done.at_ns=audio_trace_ns(now+100us);done.transferred=1600;physical.push_back(done);
            c.complete(1,tx[0].token,0,now+100us);c.replies();++index;
        }
        check(c.stats().render_expired==0 && c.stats().render_dropped_frames==0 && c.stats().render_tx_failed==0 && c.stats().pcm_discarded==0);
        std::vector<AudioTraceEvent> records;
        for(const auto &lane:layout->lane)for(uint64_t n=1;n<=lane.ring.published.load();++n){AudioTraceEvent value;check(lane.ring.read(n,value));records.push_back(value);}
        records.insert(records.end(),physical.begin(),physical.end());const auto audit=analyze_audio_order(records).at(0);
        check(audit["StartFrameRawBacksteps"]==1 && audit["IncomingGipRawBacksteps"]==1 && audit["InputUrbOrdinalBacksteps"]==0);
        check(audit["CoreSendOrder"]["Reordered"]==0 && audit["ConfirmedDiscardedUnique"]==0 && audit["UsbSuccessUnique"]==40);
    }audio_trace_layout=nullptr;
#endif
}
int main(int argc,char **argv){try{
    if(argc==2 && std::string_view(argv[1])=="--signature"){production();return 0;}
    rings();production();early_rejection();order_analysis();upstream_order();cost();std::cout<<"PASS: wrap, concurrent atomic snapshot, missing/duplicate/reordered IDs, expiry, pre-admission loss, unchanged PCM/replies/schedules with trace off/on\n";return 0;}
catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
