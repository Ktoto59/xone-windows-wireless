// SPDX-License-Identifier: GPL-2.0-or-later
#include "usbip_native_core.hpp"
#include "gip_link.hpp"
#include <iostream>
#include <source_location>
using namespace xone;using namespace xone::usbip;using namespace std::chrono_literals;
namespace {
void check(bool value,const std::source_location at=std::source_location::current()){
    if(!value)throw Error("PCM continuity assertion at line "+std::to_string(at.line()));
}
Request setup(uint32_t seq,std::array<uint8_t,8> bytes){Request r;r.command=1;r.seq=seq;r.setup=bytes;return r;}
void connect(Core &c,Core::Clock::time_point now){
    c.radio(1,1,Bytes{1,2,3,4,5,6},now);c.imported();
    c.submit(setup(1,{0,9,1,0,0,0,0,0}),now);c.submit(setup(2,{1,11,1,0,1,0,0,0}),now);c.replies();
}
Request render(uint32_t seq,unsigned frames,uint16_t pid,uint64_t &id){
    Request r;r.command=1;r.seq=seq;r.ep=pid==0x0b32?2:1;r.count=static_cast<int32_t>(frames);
    for(unsigned i=0;i<frames;++i){
        Bytes pcm(192,0x5a);++id;for(unsigned b=0;b<8;++b)pcm[b]=static_cast<uint8_t>(id>>(8*b));
        const auto data=encode_gip({0x60,32,static_cast<uint8_t>(i+1),0,pcm});
        r.iso.push_back({static_cast<uint32_t>(r.data.size()),static_cast<uint32_t>(data.size()),0,0});r.data.insert(r.data.end(),data.begin(),data.end());
    }r.length=static_cast<int32_t>(r.data.size());return r;
}
void ledger(const Core &c){
#ifndef XONE_CONTINUITY_BASELINE
    const auto &s=c.stats();check(s.pcm_received==s.pcm_completed+s.pcm_discarded+s.pcm_uncertain+s.pcm_pending);check(s.pcm_order_errors==0);
#else
    (void)c;
#endif
}
uint32_t be(const Bytes &b,size_t at){return uint32_t(b[at])<<24|uint32_t(b[at+1])<<16|uint32_t(b[at+2])<<8|b[at+3];}
Bytes mic(){Bytes p(386);p[1]=6;return encode_gip({0x60,32,1,0,p});}
void unlink(Core &c,uint32_t target,Core::Clock::time_point now){Request r;r.command=2;r.seq=900000;r.unlink_target=target;c.submit(r,now);c.replies();}

// Virtual model of one serialized physical OUT and its callback dispatch.
// Production RadioTxQueue is separately tested with barriers and real threads.
void stream(uint16_t pid,unsigned depth,std::chrono::microseconds jitter,bool loss){
    using Time=Core::Clock::time_point;const auto start=Time{}+1h,end=start+600s,never=Time::max();
    const auto p=profile(pid,true);Core c(p,true);connect(c,start);auto microphone=mic();c.radio(4,1,microphone,start);unsigned rx_sequence=2;
    uint32_t seq=100;uint64_t received=0,last_id=0,output_frames=0,gap_frames=0;uint8_t previous_sequence=0;
    std::deque<RawGipTransmit> media;std::optional<RawGipTransmit> active;unsigned controls=0;
    auto physical_end=never,callback=never;uint32_t callback_token=0;int callback_status=0;
    auto at=start,rx=start+12ms,control=start+13s,blackout=start+15s;
    unsigned rx_gap=0,physical_count=0,expired=0;const std::array gaps{1ms,11ms,12ms};
    auto last_loss=start;uint64_t prior_drops=0;
    auto enqueue=[&]{c.submit(render(seq++,8,pid,received),at);};
    for(unsigned i=0;i<depth;++i)enqueue();
    auto collect=[&]{for(auto &tx:c.outbound()){check(tx.audio);check(tx.data.size()==1542 && tx.data[0]==0x60 && tx.data[1]==32 && tx.data[3]==0x80 && tx.data[4]==0x8c && tx.data[5]==0);
        check(tx.data[2]==(previous_sequence==255?1:previous_sequence+1));previous_sequence=tx.data[2];media.push_back(std::move(tx));}};
    collect();unsigned events=0;
    for(;;){
        check(++events<1000000);ledger(c);
        if(at>=end && c.progress().render==0 && media.empty() && !active && callback==never)break;
        check(at<end+2s);
        // Start control first, matching the production policy. Control holds
        // the same physical OUT as audio; it cannot be preempted once started.
        if(physical_end==never){
            if(controls){--controls;physical_end=at+2ms;}
            else if(!media.empty()){
                check(callback==never);active=std::move(media.front());media.pop_front();++physical_count;
                callback_token=active->token;
                callback_status=(at>active->media_deadline || (loss && !expired && at>=start+41s))?-18:0;
                if(callback_status)++expired;
                else {
                    const auto packet=parse_gip(active->data);check(packet.size()==1 && packet[0].payload.size()==1536);
                    for(unsigned i=0;i<8;++i){uint64_t id=0;for(unsigned b=0;b<8;++b)id|=uint64_t(packet[0].payload[i*192+b])<<(8*b);
                        check(id>last_id);gap_frames+=id-last_id-1;last_id=id;++output_frames;
                        for(unsigned b=8;b<192;++b)check(packet[0].payload[i*192+b]==0x5a);
                    }
                }
                // A delayed physical completion every ~17 seconds, plus normal
                // 100 us writes. A full completion remains success after age.
                physical_end=at+((physical_count%2125==0)?10ms:100us);
            }
        }
        auto next=std::min({rx,control,blackout,physical_end,callback});
        if(const auto wake=c.wake_at(at))next=std::min(next,std::max(at+1ns,*wake));
        check(next>=at && next!=never);at=next;
        if(at>=blackout){at=std::max(at,blackout+jitter);blackout+=15s;}
        while(rx<=at){microphone[2]=static_cast<uint8_t>(rx_sequence);rx_sequence=rx_sequence%255+1;c.radio(4,1,microphone,at,rx);rx+=gaps[rx_gap++%gaps.size()];}
        if(control<=at){controls+=2;control+=13s;}
        if(physical_end<=at){physical_end=never;if(active){callback=at+500us;active.reset();}}
        if(callback<=at){callback=never;c.complete(1,callback_token,callback_status,at);}
        c.tick(at);
        if(c.stats().render_dropped_frames!=prior_drops){last_loss=at;prior_drops=c.stats().render_dropped_frames;}
        for(const auto &reply:c.replies()){check(be(reply,0)==3);if(at<end)enqueue();}
        collect();
    }
    ledger(c);const auto &s=c.stats();gap_frames+=received-last_id;
#ifndef XONE_CONTINUITY_BASELINE
    check(s.pcm_received==received && s.pcm_pending==0 && s.pcm_uncertain==0);
    check(s.pcm_completed==output_frames && s.pcm_discarded==gap_frames);
#endif
    check(c.ready() && s.render_dropped_frames==gap_frames && output_frames==s.audio_tx*8);
    check(s.render_high_water<=32 && s.render_pending_high_water==depth);
    // Ten ms can exceed the remaining age budget of ten queued URBs. Record
    // this boundary honestly, without raising render_age or demanding zero
    // loss under all combined disturbances. Recovery must remain bounded.
    std::cout<<"virtual_seconds=600 pid="<<pid<<" depth="<<depth<<" jitter_us="<<jitter.count()<<" injected_loss="<<loss<<" received="<<received<<" output="<<output_frames<<" lost="<<gap_frames<<" expired_tx="<<s.render_tx_expired<<" expired_pcm="<<s.render_pcm_expired<<'\n';
    check(at-last_loss>10s);
    if(jitter<=5000us || depth==8)check(expired==unsigned(loss) && gap_frames==(loss?8u:0u));
    else check(gap_frames<=32 && gap_frames==s.render_tx_expired*8+s.render_pcm_expired);
}
#ifndef XONE_CONTINUITY_BASELINE
void ownership(uint16_t pid){
    const auto p=profile(pid,true);Core c(p,true);const auto now=Core::Clock::time_point{}+1h;connect(c,now);c.radio(4,1,mic(),now);uint64_t id=0;
    c.submit(render(100,2,pid,id),now);check(c.replies().size()==1);ledger(c);
    c.submit(render(100,6,pid,id),now+1ms);auto tx=c.outbound();check(tx.size()==1);ledger(c);
    unlink(c,100,now+2ms);ledger(c);check(c.stats().pcm_uncertain==8 && c.stats().pcm_pending==0);
    c.complete(1,tx[0].token,0,now+3ms);check(c.outbound().empty());ledger(c); // invalidated callback
    c.submit(render(101,8,pid,id),now+4ms); // staged, waiting for pacing
    unlink(c,101,now+5ms);ledger(c);check(c.stats().pcm_cancelled==8 && c.stats().pcm_discarded==8);
    // Unstaged queued request cancellation must be accounted too.
    c.submit(render(102,8,pid,id),now+6ms);c.tick(now+9ms);tx=c.outbound();check(tx.size()==1);
    c.submit(render(103,8,pid,id),now+10ms);unlink(c,103,now+11ms);ledger(c);check(c.stats().pcm_cancelled==16);
    c.complete(1,tx[0].token,0,now+12ms);c.replies();ledger(c);
    c.submit(render(104,32,pid,id),now+13ms);c.tick(now+17ms);tx=c.outbound();check(tx.size()==1);
    c.complete(1,tx[0].token,0,now+18ms);c.tick(now+200ms);auto done=c.replies();check(done.size()==1);
    check(be(done[0],24)==8*198 && be(done[0],36)==24);ledger(c);
    for(size_t i=0;i<32;++i)check(static_cast<int32_t>(be(done[0],48+i*16+12))==(i<8?0:-18));
    // Orphaned short PCM is discarded on detach, without leaking accounting
    // into a reused USB sequence ID or resetting monotonic frame identifiers.
    c.radio(4,1,mic(),now+201ms);c.submit(render(105,2,pid,id),now+201ms);c.replies();c.detached();ledger(c);check(c.stats().pcm_pending==0);
    check(c.stats().pcm_received==66 && c.stats().pcm_completed==16 && c.stats().pcm_discarded==42);
    check(c.stats().pcm_gap_frames==16 && c.stats().pcm_enqueued==24);
    uint64_t intervals=0;for(auto count:c.stats().render_send_gaps)intervals+=count;check(intervals==2);
}
void partial_slot(uint16_t pid){
    const auto p=profile(pid,true);Core c(p,true);const auto now=Core::Clock::time_point{}+1h;connect(c,now);c.radio(4,1,mic(),now);uint64_t id=0;
    auto request=render(100,16,pid,id);request.iso={{0,static_cast<uint32_t>(request.length),0,0}};request.count=1;
    c.submit(std::move(request),now);auto tx=c.outbound();check(tx.size()==1);c.complete(1,tx[0].token,0,now+100us);
    c.tick(now+8ms);tx=c.outbound();check(tx.size()==1);c.complete(1,tx[0].token,-18,now+8100us);
    const auto done=c.replies();check(done.size()==1 && be(done[0],24)==0 && be(done[0],36)==1);
    check(static_cast<int32_t>(be(done[0],60))==-18 && c.stats().pcm_completed==8 && c.stats().pcm_discarded==8);
    ledger(c);check(c.ready() && c.stats().pcm_pending==0 && c.outbound().empty());
}
#endif
}
int main(){try{
    for(auto pid:{uint16_t(0x0b17),uint16_t(0x0b32)}){
#ifndef XONE_CONTINUITY_BASELINE
        ownership(pid);
        partial_slot(pid);
#endif
        for(auto depth:{8u,10u})for(auto jitter:{500us,1000us,3000us,5000us,10000us})stream(pid,depth,jitter,false);
        stream(pid,10,5000us,true);
    }
    std::cout<<"PASS PCM conservation, every output frame, GIP wrap, cancellation uncertainty, partial ISO and 22 ten-minute streams\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
