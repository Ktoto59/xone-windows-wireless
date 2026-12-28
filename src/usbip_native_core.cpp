// SPDX-License-Identifier: GPL-2.0-or-later
#include "usbip_native_core.hpp"
#include "gip_link.hpp"
#include "diagnostic_log.hpp"
#include <algorithm>
namespace xone::usbip {
namespace {
struct Packet {GipPacket decoded;Bytes wire;};
template<class Visitor> void visit_packets(std::span<const uint8_t> data,Visitor visit){
    if(data.empty())throw Error("Empty GIP transfer");
    size_t at=0;
    auto integer=[&]{uint32_t n=0;for(unsigned i=0;i<4;++i){if(at==data.size())throw Error("Short GIP integer");const auto b=data[at++];n|=uint32_t(b&127)<<(7*i);if(!(b&128))return n;}throw Error("Oversized GIP integer");};
    while(at<data.size()){
        const auto start=at;if(data.size()-at<4)throw Error("Short GIP header");GipPacket p{data[at],data[at+1],data[at+2],0,{}};at+=3;
        const auto size=integer();if(p.options&128)p.chunk_offset=integer();if(size>data.size()-at)throw Error("Short GIP body");
        const auto payload=data.subspan(at,size);at+=size;visit(p,payload,data.subspan(start,at-start));
    }
}
std::vector<Packet> packets(std::span<const uint8_t> data){
    std::vector<Packet> result;
    visit_packets(data,[&](GipPacket p,auto payload,auto wire){p.payload.assign(payload.begin(),payload.end());result.push_back({std::move(p),{wire.begin(),wire.end()}});});
    return result;
}
uint8_t sequence(uint8_t &value){const auto result=value;value=value==255?1:static_cast<uint8_t>(value+1);return result;}
Completion accepted(const Request &r){Completion c;c.frame=r.frame;for(const auto &p:r.iso){c.iso.push_back({p.offset,p.length,p.length,0});c.actual+=p.length;}return c;}
}
std::vector<Bytes> interrupt_packets(std::span<const uint8_t> data){
    std::vector<Bytes> result;
    for(auto &packet:packets(data)){
        auto &p=packet.decoded;if(p.command==0x60)throw Error("Audio on interrupt endpoint");
        if(packet.wire.size()<=64){result.push_back(std::move(packet.wire));continue;}
        const auto length=p.payload.size();
        if(!(p.options&128) || p.chunk_offset>65535 || ((p.options&64) && p.chunk_offset<length))throw Error("Invalid interrupt chunk");
        const size_t position=(p.options&64)?0:p.chunk_offset;if(position+length>65535)throw Error("Oversized logical GIP transfer");
        for(size_t at=0;at<length;at+=56){
            const auto n=std::min(size_t(56),length-at);GipPacket part{p.command,static_cast<uint8_t>(p.options&~(16|64)),p.sequence,static_cast<uint32_t>(position+at),{p.payload.begin()+at,p.payload.begin()+at+n}};
            if(!at && (p.options&64)){part.options|=64;part.chunk_offset=p.chunk_offset;}if(at+n==length)part.options|=p.options&16;
            auto wire=encode_gip(part);if(wire.size()>64)throw Error("Oversized USB subchunk");result.push_back(std::move(wire));
        }
    }return result;
}
Core::Core(const Profile &p,bool audio):profile_(p),audio_(audio),connector_(device_connector(p.pid)){pcm_.reserve(32);}
void Core::trace_received(const Pending &p,Clock::time_point now){
    if(!trace_.enabled())return;
    AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=uint64_t(AudioEvent::receive);e.urb=p.request.seq;
    e.count=p.source_count;e.frames[0]=p.trace_first;e.depth=render_wait_.size();e.time_a=audio_trace_ns(now);e.time_b=audio_trace_ns(p.media_deadline);
    e.value_a=p.trace_urb_ordinal;e.value_b=static_cast<uint32_t>(p.request.frame);trace_.emit(e,trace_context());
    e.kind=uint64_t(AudioEvent::source);e.time_a=static_cast<uint32_t>(p.request.frame);e.time_b=p.request.flags;e.value_b=p.trace_urb_ordinal;
    for(size_t at=0;at<p.source_count;at+=8){e.count=std::min(size_t(8),p.source_count-at);e.value_a=p.trace_first+at;e.frames.fill(0);
        for(size_t i=0;i<e.count;++i){const auto &source=p.sources[at+i];e.frames[i]=uint64_t(source.gip_sequence)|(uint64_t(source.slot)<<8)|(uint64_t(at+i)<<16);}
        trace_.emit(e,trace_context());}
}
void Core::trace_rejected(const Request &r,int status,Clock::time_point now){
    if(!trace_.enabled() || !audio_ || r.command!=1 || r.direction || !r.ep || r.iso.empty())return;
    // Rejection-only observation. Count recognizable complete PCM frames without
    // allocations/exceptions, changing validation, or moving the admission check.
    uint64_t count=0;const auto ordinal=++trace_next_urb_;const auto first_candidate=trace_next_frame_+1;
    AudioTraceEvent source;source.at_ns=audio_trace_ns(now);source.kind=uint64_t(AudioEvent::source);source.urb=r.seq;
    source.time_a=static_cast<uint32_t>(r.frame);source.time_b=r.flags;source.value_b=ordinal;source.value_a=first_candidate;
    for(size_t slot_index=0;slot_index<r.iso.size();++slot_index){const auto &slot=r.iso[slot_index];
        if(slot.offset>r.data.size() || slot.length>r.data.size()-slot.offset)break;
        const auto bytes=std::span<const uint8_t>(r.data).subspan(slot.offset,slot.length);size_t at=0;
        while(bytes.size()-at>=4){const auto command=bytes[at],options=bytes[at+1],sequence=bytes[at+2];at+=3;uint32_t length=0;bool complete=false;
            for(unsigned n=0;n<4 && at<bytes.size();++n){const auto b=bytes[at++];length|=uint32_t(b&127)<<(7*n);if(!(b&128)){complete=true;break;}}
            if(!complete || command!=0x60 || options!=32 || length!=192 || length>bytes.size()-at)break;
            source.frames[source.count++]=uint64_t(sequence)|(uint64_t(slot_index)<<8)|(count<<16);
            ++count;at+=length;
            if(source.count==8){trace_.emit(source,trace_context());source.value_a+=8;source.count=0;source.frames.fill(0);}
        }
    }
    if(source.count)trace_.emit(source,trace_context());
    const auto reason=status==-12?AudioReason::capacity:status==-19?AudioReason::route:AudioReason::layout;
    const auto first=count?trace_next_frame_+1:0;trace_next_frame_+=count;
    if(count){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=uint64_t(AudioEvent::receive);e.urb=r.seq;e.frames[0]=first;e.count=count;
        e.time_a=audio_trace_ns(now);e.time_b=audio_trace_ns(now+connector_.render_age);e.value_a=ordinal;e.value_b=static_cast<uint32_t>(r.frame);trace_.emit(e,trace_context());}
    trace_range(AudioEvent::drop,reason,now,r.seq,0,first,count,now,now+connector_.render_age);
}
void Core::trace_range(AudioEvent kind,AudioReason reason,Clock::time_point now,uint32_t seq,uint32_t token,
    uint64_t first,uint64_t count,Clock::time_point source,Clock::time_point deadline){
    if(!trace_.enabled())return;
    AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=static_cast<uint64_t>(kind);e.reason=static_cast<uint64_t>(reason);
    e.urb=seq;e.token=token;e.count=count;e.frames[0]=first;e.depth=render_wait_.size();
    e.time_a=audio_trace_ns(source);e.time_b=audio_trace_ns(deadline);trace_.emit(e,trace_context());
}
bool Core::clock_active(Clock::time_point now)const{return connector_.independent_clock && stats_.layout && radio_last_!=Clock::time_point{} && now-radio_last_<=std::chrono::milliseconds(128);}
bool Core::render_clock_active(Clock::time_point now)const{
    if(connector_.independent_clock)return clock_active(now);
    // RX audio is a local pacing hint, not a protocol grant. Bridge short gaps
    // only after one real render send; stop prediction at the existing 32 ms
    // radio freshness limit. No audio is generated while the worker is stalled.
    return stats_.layout && render_deadline_!=Clock::time_point{} &&
        radio_last_!=Clock::time_point{} && now-radio_last_<std::chrono::milliseconds(32);
}
void Core::trim_render(Clock::time_point now){
    XONE_AUDIO_TELEMETRY(const auto before=pcm_.size();)
    std::erase_if(pcm_,[&](const auto &frame){const bool expired=now>=frame.expires;
        if(expired)trace_range(AudioEvent::drop,AudioReason::age,now,frame.owner.value_or(0),0,frame.trace_id,1,frame.expires-connector_.render_age,frame.expires);
        return expired;});
    XONE_AUDIO_TELEMETRY(
        const auto discarded=before-pcm_.size();
        stats_.render_dropped_frames+=discarded;
        stats_.render_pcm_expired+=discarded;
        stats_.pcm_discarded+=discarded;
        stats_.pcm_pending-=discarded;
    )
}
void Core::trim_capture(Clock::time_point now){
    while(!capture_.empty() && (capture_.size()>32 || now-capture_times_.front()>std::chrono::milliseconds(32))){capture_.pop_front();capture_times_.pop_front();XONE_AUDIO_TELEMETRY(++stats_.dropped;)}
    XONE_AUDIO_TELEMETRY(report_media_drops(now);)
}
#if XONE_ENABLE_AUDIO_TELEMETRY
void Core::report_media_drops(Clock::time_point now){
    if(stats_.dropped!=reported_capture_drops_ && (capture_reported_at_==Clock::time_point{} || now-capture_reported_at_>=std::chrono::seconds(1))){
        XONE_DIAGNOSTIC("capture_dropped",{{"wcid",stats_.wcid},{"count",stats_.dropped-reported_capture_drops_},{"total",stats_.dropped},{"pending_capture",capture_wait_.size()}},true);
        reported_capture_drops_=stats_.dropped;capture_reported_at_=now;++stats_.capture_drop_reports;
    }
    if(stats_.render_expired!=reported_render_expired_ && (render_reported_at_==Clock::time_point{} || now-render_reported_at_>=std::chrono::seconds(1))){
        XONE_DIAGNOSTIC("render_expired",{{"wcid",stats_.wcid},{"generation",stats_.generation},{"count",stats_.render_expired-reported_render_expired_},{"total",stats_.render_expired}},true);
        reported_render_expired_=stats_.render_expired;render_reported_at_=now;++stats_.render_expiry_reports;
    }
}
Json Core::RenderTxBlock::json()const{
    return {{"Episodes",delay.count},{"MaxUs",delay.max_us},{"TotalUs",total_us},
        {"Over8ms",delay.over[3]},{"Over16ms",delay.over[4]},{"Over32ms",delay.over[5]},
        {"Completed",completed},{"Expired",expired},{"Cancelled",cancelled},{"Failed",failed},
        {"Reset",reset},{"Reimported",reimported},{"Detached",detached},{"Teardown",teardown}};
}
Json Core::RenderClockBlock::json()const{
    return {{"Episodes",delay.count},{"MaxUs",delay.max_us},{"OverPeriod",over_period},
        {"RephasesOnResume",rephases_on_resume}};
}
void Core::observe_tx_block(Pending &p,Clock::time_point now){
    // Only track a hold when there is further render work behind the token.
    if(render_wait_.size()>1 || pcm_.size()>=8){
        if(p.render_block_deadline==Clock::time_point{})
            p.render_block_deadline=std::max(now,render_deadline_);
    }else end_tx_block(p,now,TxEnd::cancelled);
}
void Core::end_tx_block(Pending &p,Clock::time_point now,TxEnd end){
    // Retire one continuous hold at a time, and only after its deadline.
    const auto deadline=std::exchange(p.render_block_deadline,Clock::time_point{});
    if(deadline==Clock::time_point{} || now<=deadline)return;
    auto &block=stats_.render_tx_block;
    block.delay.observe(deadline,now);
    block.total_us+=std::chrono::ceil<std::chrono::microseconds>(now-deadline).count();
    switch(end){
        case TxEnd::completed:++block.completed;break;
        case TxEnd::expired:++block.expired;break;
        case TxEnd::cancelled:++block.cancelled;break;
        case TxEnd::failed:++block.failed;break;
        case TxEnd::reset:++block.reset;break;
        case TxEnd::reimported:++block.reimported;break;
        case TxEnd::detached:++block.detached;break;
        case TxEnd::teardown:++block.teardown;break;
    }
}
void Core::end_tx_block(Clock::time_point now,TxEnd end){
    if(!render_wait_.empty()){
        const auto p=pending_.find(render_wait_.front());
        if(p!=pending_.end())end_tx_block(p->second,now,end);
    }
}
void Core::begin_clock_block(Clock::time_point now){
    if(render_clock_block_start_!=Clock::time_point{})return;
    render_clock_block_start_=now;render_clock_block_period_=render_period();
}
bool Core::end_clock_block(Clock::time_point now){
    const auto start=std::exchange(render_clock_block_start_,Clock::time_point{});
    if(start==Clock::time_point{})return false;
    auto &block=stats_.render_clock_block;
    block.delay.observe(start,now);
    if(now-start>render_clock_block_period_)++block.over_period;
    return true;
}
#endif
void Core::clear_audio(Clock::time_point now){
    (void)now;
    XONE_AUDIO_TELEMETRY(end_clock_block(now);)
    headset_render_timing_.clear();
    if(trace_.enabled()){for(const auto &frame:pcm_)trace_range(AudioEvent::drop,AudioReason::cleanup,now,frame.owner.value_or(0),0,frame.trace_id,1,frame.expires-connector_.render_age,frame.expires);
        trace_order_.begin(trace_next_frame_);}
    XONE_AUDIO_TELEMETRY(
        stats_.pcm_discarded+=pcm_.size();
        stats_.pcm_pending-=pcm_.size();
        render_last_enqueued_={};
        render_last_submit_={};render_refill_due_={};
        stats_.pcm_last_enqueued=stats_.pcm_received;
    )
    pcm_.clear();capture_.clear();capture_times_.clear();stats_.layout=false;credits_=0;
    capture_deadline_={};render_deadline_={};radio_last_={};render_timing_.clear();bad_audio_streak_=0;
}
void Core::reset(Clock::time_point now){
    XONE_AUDIO_TELEMETRY(end_tx_block(now,TxEnd::reset);)
    while(!pending_.empty())fail(pending_.begin()->first,-19);
    tokens_.clear();irq_.clear();irq_wait_.clear();capture_wait_.clear();render_wait_.clear();outbound_.clear();clear_audio(now);
    stats_.wcid=0;++stats_.generation;capture_sequence_=render_sequence_=1;
    last_audio_resync_.reset();
    announce_.clear();imported_once_=false;
    XONE_AUDIO_TELEMETRY(initialization_={};)
    stats_.recovery_required=false;
}
void Core::imported(){
    detach(Clock::now(),TxEnd::reimported);
    // Only the immutable identity announcement belongs in a new USB session.
    // Never replay previous acknowledgements, power or audio commands.
    if(imported_once_){irq_.clear();if(!announce_.empty()){irq_.push_back(announce_);XONE_AUDIO_TELEMETRY(++stats_.announce_replays;)}}
    imported_once_=true;++stats_.usb_imports;
    XONE_AUDIO_TELEMETRY(initialization_={};)
    control_=std::make_unique<Control>(profile_);stats_.recovery_required=false;
    if(trace_.enabled())trace_range(AudioEvent::lifecycle,AudioReason::import,Clock::now(),0,0,0,0);
    XONE_AUDIO_TELEMETRY(XONE_DIAGNOSTIC("usb_session_initialized",{{"wcid",stats_.wcid},{"imports",stats_.usb_imports},{"announce_replays",stats_.announce_replays}});)
}
void Core::detach(Clock::time_point now,TxEnd end){
    (void)end;
    XONE_AUDIO_TELEMETRY(end_tx_block(now,end);)
    if(trace_.enabled())trace_range(AudioEvent::lifecycle,AudioReason::detach,now,0,0,0,0);
    while(!pending_.empty())cancel(pending_.begin()->first);
    tokens_.clear();irq_wait_.clear();capture_wait_.clear();render_wait_.clear();outbound_.clear();replies_.clear();control_.reset();clear_audio(now);
}
bool Core::cancel(uint32_t seq,bool unlink){
    const auto it=pending_.find(seq);if(it==pending_.end())return false;
    it->second.cancellation.request_stop();
    if(it->second.token){tokens_.erase(it->second.token);std::erase_if(outbound_,[&](const auto &tx){return tx.token==it->second.token;});}
    if(it->second.kind==Kind::render){
        const auto &p=it->second;
        if(trace_.enabled()){
            const auto now=Clock::now();const auto reason=unlink?AudioReason::unlink:p.trace_reason;
            if(!p.staged)trace_range(AudioEvent::drop,reason,now,seq,p.token,p.trace_first,p.source_count,p.media_deadline-connector_.render_age,p.media_deadline);
            else for(const auto &frame:pcm_)if(frame.owner==seq)trace_range(AudioEvent::drop,reason,now,seq,p.token,frame.trace_id,1,frame.expires-connector_.render_age,frame.expires);
            if(p.in_flight){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=static_cast<uint64_t>(AudioEvent::drop);e.reason=static_cast<uint64_t>(AudioReason::uncertain);
                e.urb=seq;e.token=p.token;e.count=p.in_flight;e.frames=p.trace_flight;e.time_b=audio_trace_ns(p.media_deadline);trace_.emit(e,trace_context());}
        }
        XONE_AUDIO_TELEMETRY(size_t discarded=p.staged?0:p.source_count;)
        if(p.staged){
            XONE_AUDIO_TELEMETRY(const auto before=pcm_.size();)
            std::erase_if(pcm_,[&](const auto &frame){return frame.owner==seq;});
            XONE_AUDIO_TELEMETRY(discarded=before-pcm_.size();)
        }
        XONE_AUDIO_TELEMETRY(
        stats_.pcm_discarded+=discarded;stats_.pcm_pending-=discarded+p.in_flight;
        if(unlink)stats_.pcm_cancelled+=discarded;
        // A cancelled active write may already have reached the adapter. Its
        // callback is invalidated: never claim either delivery or definite loss.
        stats_.pcm_uncertain+=p.in_flight;
        )
    }
    pending_.erase(it);std::erase(irq_wait_,seq);std::erase(capture_wait_,seq);std::erase(render_wait_,seq);return true;
}
void Core::finish(uint32_t seq,Completion result){
    const auto it=pending_.find(seq);if(it==pending_.end())return;
    replies_.push_back(completion(it->second.request,result));cancel(seq);
}
void Core::fail(uint32_t seq,int32_t status){const auto it=pending_.find(seq);if(it!=pending_.end()){
    it->second.trace_reason=status==-12?AudioReason::capacity:status==-95 || status==-71?AudioReason::layout:status==-108?AudioReason::reconfigure:AudioReason::transport;
    finish(seq,failed(it->second.request,status));}}
void Core::expire_render(uint32_t seq,Clock::time_point now){
    const auto it=pending_.find(seq);if(it==pending_.end())return;
    it->second.trace_reason=AudioReason::age;
    auto result=render_result(it->second,true);
    XONE_AUDIO_TELEMETRY(
    if(!it->second.media_lost && std::any_of(result.iso.begin(),result.iso.end(),[](const auto &slot){return slot.status!=0;})){
        ++stats_.render_expired;++stats_.render_expired_before_tx;
    })
    trim_render(now);
    XONE_AUDIO_TELEMETRY(report_media_drops(now);)
    finish(seq,std::move(result));
}
Completion Core::render_result(const Pending &p,bool expired)const{
    auto result=accepted(p.request);
    for(size_t i=0;i<result.iso.size();++i){
        const bool sent=p.slot_frames[i] && p.sent_frames[i]==p.slot_frames[i];
        if((p.lost_slots&(uint32_t(1)<<i)) || (expired && !sent)){
            result.actual-=result.iso[i].actual;result.iso[i].actual=0;result.iso[i].status=-18;
        }
    }
    return result;
}
void Core::bad_audio(Clock::time_point now){
    ++stats_.malformed_audio;
    if(++bad_audio_streak_<8)return;
    // One corrupt/unsupported media frame is not a broken RF association.
    // Sustained bad layout requests USB/audio reinitialization only, at most
    // once per ten seconds. Preserve this cooldown across recover_usb/reset.
    if(last_audio_resync_ && now-*last_audio_resync_<std::chrono::seconds(10))return;
    ++stats_.audio_resyncs;trace_range(AudioEvent::lifecycle,AudioReason::resync,now,0,0,0,0);recover_usb("malformed-audio",now);last_audio_resync_=now;
}
void Core::recover_usb(const char *reason,Clock::time_point now){
    if(trace_.enabled())trace_range(AudioEvent::lifecycle,AudioReason::recovery,Clock::now(),0,0,0,0);
    const auto wcid=stats_.wcid;auto announce=announce_;const auto was_imported=imported_once_;
    reset(now);announce_=std::move(announce);imported_once_=was_imported;stats_.wcid=wcid;stats_.recovery_required=wcid!=0;
    XONE_DIAGNOSTIC(std::string_view(reason).starts_with("control")?"usb_recovery_required":"audio_recovery_required",{{"wcid",wcid},{"generation",stats_.generation},{"reason",reason}},true);
}
uint32_t Core::transmit(uint32_t seq,Bytes data,bool audio,Clock::time_point now){
    do{if(++next_token_==0)++next_token_;}while(tokens_.contains(next_token_));
    auto &p=pending_.at(seq);p.token=next_token_;p.deadline=now+std::chrono::seconds(5);tokens_[next_token_]=seq;
    p.cancellation=std::stop_source{};
    outbound_.push_back({stats_.wcid,next_token_,std::move(data),audio,audio?p.media_deadline:Clock::time_point::max(),p.cancellation.get_token()});
    XONE_AUDIO_TELEMETRY(if(audio)outbound_.back().core_enqueued=Clock::now();)
    return next_token_;
}
void Core::submit(Request r,Clock::time_point now){
    if(diagnostic_verbose)XONE_DIAGNOSTIC("urb_submit",{{"seq",r.seq},{"ep",r.ep},{"direction",r.direction},{"length",r.length},{"pending",pending_.size()}});
    if(!control_)throw Error("URB before USB import");if(pending_.contains(r.seq))throw Error("Duplicate active URB sequence");
    if(r.command==2){
        XONE_AUDIO_TELEMETRY(if(const auto p=pending_.find(r.unlink_target);p!=pending_.end())end_tx_block(p->second,now,TxEnd::cancelled);)
        const bool cancelled=cancel(r.unlink_target,true);replies_.push_back(unlinked(r.seq,cancelled));pump(now);return;}
    auto reject=[&](int32_t status){trace_rejected(r,status,now);replies_.push_back(completion(r,failed(r,status)));};
    if(!r.ep){
        try{
            auto data=control_->submit(r);Completion c;c.actual=static_cast<uint32_t>(data.size());c.data=std::move(data);replies_.push_back(completion(r,c));
            if((r.setup[0]==0 && r.setup[1]==9) || (r.setup[0]==1 && r.setup[1]==11)){
                XONE_AUDIO_TELEMETRY(
                auto &count=r.setup[1]==9?initialization_.configurations:initialization_.interfaces;
                if(++count==1)XONE_DIAGNOSTIC("usb_initialization_control",{{"wcid",stats_.wcid},{"import",stats_.usb_imports},{"request",r.setup[1]},{"value",r.setup[2]|(unsigned(r.setup[3])<<8)},{"index",r.setup[4]|(unsigned(r.setup[5])<<8)}});
                )
                std::vector<uint32_t> disabled;
                for(const auto &[seq,p]:pending_)if(r.setup[1]==9 || !control_->endpoint(static_cast<uint8_t>(p.request.ep|(p.request.direction?128:0))))disabled.push_back(seq);
                for(auto seq:disabled){XONE_AUDIO_TELEMETRY(end_tx_block(pending_.at(seq),now,TxEnd::reset);)fail(seq,-108);}
                if(r.setup[1]==9 || (r.setup[2]==0 && r.setup[3]==0 && r.setup[4]==1 && r.setup[5]==0))clear_audio(now);
            }
        }catch(const Stall &){reject(-32);}pump(now);return;
    }
    const auto *endpoint=control_->endpoint(static_cast<uint8_t>(r.ep|(r.direction?128:0)));
    if(!endpoint){reject(-32);return;}if(bool(r.iso.size())!=(endpoint->type==1)){reject(-22);return;}
    if(pending_.size()>=64){reject(-12);return;}if(!ready()){reject(-19);return;}
    const auto seq=r.seq;const bool iso=endpoint->type==1;
    if(iso && (!audio_ || r.iso.size()>32)){reject(-95);return;}
    const auto kind=iso?(r.direction?Kind::capture:Kind::render):(r.direction?Kind::irq_in:Kind::irq_out);
    if(!iso && !r.direction){
        try{auto parsed=packets(r.data);if(r.length>64 || std::any_of(parsed.begin(),parsed.end(),[](const auto &p){return p.decoded.command==0x60;})){reject(-95);return;}
            XONE_AUDIO_TELEMETRY(for(const auto &p:parsed){
                XONE_AUDIO_TELEMETRY(if(p.decoded.command==5){++stats_.power_commands;stats_.last_power=hex(p.wire);})
                if(p.decoded.command<64){const auto bit=uint64_t(1)<<p.decoded.command;
                    if(!(initialization_.commands&bit))XONE_DIAGNOSTIC("usb_initialization_gip",{{"wcid",stats_.wcid},{"import",stats_.usb_imports},{"command",p.decoded.command},{"length",p.wire.size()}});
                    initialization_.commands|=bit;
                }
            })}
        catch(const Error &){reject(-71);return;}
    }
    XONE_AUDIO_TELEMETRY(
    auto &requests=kind==Kind::irq_in?initialization_.irq_in:kind==Kind::irq_out?initialization_.irq_out:kind==Kind::capture?initialization_.capture:initialization_.render;
    if(++requests==1)XONE_DIAGNOSTIC("usb_initialization_endpoint",{{"wcid",stats_.wcid},{"import",stats_.usb_imports},{"endpoint",r.ep},{"direction",r.direction},{"iso",iso}});
    )
    if(kind==Kind::irq_out && connector_.preserve_wireless){
        const Bytes zero(14),observed{0,0,0,0,0,0,0x55,0x53,0,0,0,0,0,0};Bytes forwarded;
        for(const auto &packet:packets(r.data)){
            const auto &g=packet.decoded;const bool consume=g.command==5 && g.options==32 && g.payload.size()==15 && g.payload[0]==6 &&
                (std::equal(g.payload.begin()+1,g.payload.end(),zero.begin()) || std::equal(g.payload.begin()+1,g.payload.end(),observed.begin()));
            if(consume){XONE_AUDIO_TELEMETRY(++stats_.mode_suppressed;)}else forwarded.insert(forwarded.end(),packet.wire.begin(),packet.wire.end());
        }
        if(forwarded.empty()){Completion c;c.actual=static_cast<uint32_t>(r.length);replies_.push_back(completion(r,c));return;}
        // Retain the USB transfer's original length; only the consumed command
        // is removed from the RF payload below.
        Pending p{std::move(r),kind,false,0,now+std::chrono::seconds(5),now+connector_.render_age};pending_.emplace(seq,std::move(p));transmit(seq,std::move(forwarded),false,now);return;
    }
    Pending p{std::move(r),kind,false,0,now+std::chrono::seconds(5),now+connector_.render_age};pending_.emplace(seq,std::move(p));
    if(kind==Kind::render){
        auto &render=pending_.at(seq);const auto &request=render.request;
        // Parse once without copying PCM. Retain offsets into the already owned
        // URB until staging; the accumulator keeps its existing 32-frame bound.
        try{for(size_t i=0;i<request.iso.size();++i){const auto &slot=request.iso[i];
            visit_packets(std::span<const uint8_t>(request.data).subspan(slot.offset,slot.length),[&](const auto &g,auto payload,auto){
                if(g.command!=0x60 || g.options!=32 || payload.size()!=192)throw Stall("Unsupported render PCM");
                if(render.source_count>=32)throw std::length_error("Render accumulator limit");
                render.sources[render.source_count++]={static_cast<uint32_t>(payload.data()-request.data.data()),static_cast<uint8_t>(i),g.sequence};++render.slot_frames[i];
            });
        }}catch(const Stall &){trace_rejected(request,-95,now);render.source_count=0;fail(seq,-95);return;}catch(const Error &){trace_rejected(request,-71,now);render.source_count=0;fail(seq,-71);return;}catch(const std::length_error &){trace_rejected(request,-12,now);render.source_count=0;fail(seq,-12);return;}
        XONE_AUDIO_TELEMETRY(
            // Arrival at Core, including any delay before socket dispatch. Ignore
            // rejected requests, initial startup and cross-import intervals.
            if(render.source_count){
                stats_.render_submit_gap.observe(render_last_submit_,now);
                render_last_submit_=now;
                const auto due=std::exchange(render_refill_due_,Clock::time_point{});
                if(due!=Clock::time_point{} && now>due)stats_.render_refill_late.observe(due,now);
            }
            render.first_frame=stats_.pcm_received+1;stats_.pcm_received+=render.source_count;stats_.pcm_pending+=render.source_count;
        )
        if(trace_.enabled()){render.trace_first=trace_next_frame_+1;trace_next_frame_+=render.source_count;render.trace_urb_ordinal=++trace_next_urb_;}
    }
    switch(kind){
    case Kind::irq_in:irq_wait_.push_back(seq);break;
    case Kind::capture:capture_wait_.push_back(seq);break;
    case Kind::render:render_wait_.push_back(seq);XONE_AUDIO_TELEMETRY(stats_.render_pending_high_water=std::max(stats_.render_pending_high_water,render_wait_.size());)
        trace_received(pending_.at(seq),now);break;
    case Kind::irq_out:transmit(seq,pending_.at(seq).request.data,false,now);break;
    }pump(now);
}
void Core::pump(Clock::time_point now){
    trim_capture(now);
    trim_render(now);
    auto head=[&](std::deque<uint32_t> &q)->std::optional<uint32_t>{while(!q.empty() && !pending_.contains(q.front()))q.pop_front();return q.empty()?std::optional<uint32_t>{}:q.front();};
    while(auto seq=head(irq_wait_)){
        if(irq_.empty())break;const auto &r=pending_.at(*seq).request;
        if(irq_.front().size()>static_cast<size_t>(r.length)){fail(*seq,-90);continue;}
        XONE_AUDIO_TELEMETRY(if(++initialization_.irq_delivered==1)XONE_DIAGNOSTIC("usb_initialization_reply",{{"wcid",stats_.wcid},{"import",stats_.usb_imports},{"command",irq_.front().front()},{"length",irq_.front().size()}});)
        Completion c;c.data=std::move(irq_.front());irq_.pop_front();c.actual=static_cast<uint32_t>(c.data.size());finish(*seq,std::move(c));
    }
    while(auto seq=head(capture_wait_)){
        const auto &r=pending_.at(*seq).request;const auto count=r.iso.size();if(capture_.size()<count && !clock_active(now))break;
        if(std::any_of(r.iso.begin(),r.iso.end(),[](const Iso &slot){return slot.length<54;})){fail(*seq,-90);continue;}
        if(connector_.independent_clock && capture_deadline_==Clock::time_point{})capture_deadline_=now+std::chrono::milliseconds(8);
        if(now<capture_deadline_)break;
        const auto duration=std::chrono::milliseconds(count);capture_deadline_=std::max(capture_deadline_+duration,now-duration);
        Completion c;c.frame=r.frame;
        for(const auto &slot:r.iso){Bytes frame;if(!capture_.empty()){frame=std::move(capture_.front());capture_.pop_front();capture_times_.pop_front();}else{frame={0x60,32,sequence(capture_sequence_),50,192,0};frame.resize(54);XONE_AUDIO_TELEMETRY(++stats_.concealed;)}c.iso.push_back({slot.offset,slot.length,static_cast<uint32_t>(frame.size()),0});c.data.insert(c.data.end(),frame.begin(),frame.end());}
        c.actual=static_cast<uint32_t>(c.data.size());XONE_AUDIO_TELEMETRY(stats_.capture_slots+=count;)finish(*seq,std::move(c));
    }
    while(auto seq=head(render_wait_)){
        auto &p=pending_.at(*seq);const auto &r=p.request;
        if(p.token){XONE_AUDIO_TELEMETRY(observe_tx_block(p,now);)break;}
        if(now>=p.media_deadline){XONE_AUDIO_TELEMETRY(end_clock_block(now);)expire_render(*seq,now);continue;}
        if(!p.staged){
            if(!stats_.layout){fail(*seq,-95);continue;}
            if(pcm_.size()+p.source_count>32){fail(*seq,-12);continue;}
            for(size_t i=0;i<p.source_count;++i){const auto &source=p.sources[i];
                RenderFrame frame{{},p.media_deadline,*seq,source.slot,p.trace_first+i XONE_AUDIO_TELEMETRY(,p.first_frame+i)};
                std::copy_n(r.data.begin()+source.offset,192,frame.data.begin());pcm_.push_back(std::move(frame));
            }
            XONE_AUDIO_TELEMETRY(stats_.render_high_water=std::max(stats_.render_high_water,pcm_.size());)p.staged=true;
            trace_range(AudioEvent::stage,AudioReason::none,now,*seq,0,p.trace_first,p.source_count,p.media_deadline-connector_.render_age,p.media_deadline);
        }
        if(pcm_.size()<8){
            XONE_AUDIO_TELEMETRY(end_clock_block(now);)
            // These short fragments are accepted into the bounded aggregate.
            // Disown them before USB/IP can reuse this completed sequence ID.
            for(auto &frame:pcm_)if(frame.owner==*seq)frame.owner.reset();
            auto result=render_result(p,false);
            finish(*seq,std::move(result));continue;
        }
        if(now<render_deadline_)break;
        if(connector_.independent_clock){if(!render_clock_active(now)){XONE_AUDIO_TELEMETRY(begin_clock_block(now);)break;}}
        else {
            if(now-radio_last_>=std::chrono::milliseconds(32))credits_=0;
            if(!credits_ && !render_clock_active(now)){XONE_AUDIO_TELEMETRY(begin_clock_block(now);)break;}
            if(credits_)--credits_;XONE_AUDIO_TELEMETRY(else ++stats_.render_predicted;)
        }
        // Re-anchor after a stall, rather than replaying missed timer slots in
        // a burst when asynchronous completions arrive at the same timestamp.
        const auto period=render_period();
        XONE_AUDIO_TELEMETRY(const bool clock_resumed=end_clock_block(now);)
#if XONE_ENABLE_AUDIO_TELEMETRY || !defined(XONE_DISABLE_AUDIO_TRACE)
        const auto scheduled_at=render_deadline_==Clock::time_point{}?now:render_deadline_;
#endif
        XONE_AUDIO_TELEMETRY(
        if(render_deadline_!=Clock::time_point{} && now>render_deadline_)
            stats_.max_render_lateness_us=std::max(stats_.max_render_lateness_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now-render_deadline_).count()));
        )
        if(render_deadline_==Clock::time_point{})render_deadline_=now+period;
        else if(now-render_deadline_>=period){
            XONE_AUDIO_TELEMETRY(++stats_.render_rephased;)
            XONE_AUDIO_TELEMETRY(if(clock_resumed)++stats_.render_clock_block.rephases_on_resume;)
            render_deadline_=now+period;
        }
        else render_deadline_+=period;
        Bytes wire{0x60,32,sequence(render_sequence_),0x80,0x8c,0};
        auto media_deadline=p.media_deadline;
        std::optional<AudioTraceEvent> trace_send;
        if(trace_.enabled()){trace_send.emplace();trace_send->at_ns=audio_trace_ns(now);trace_send->kind=static_cast<uint64_t>(AudioEvent::send);trace_send->urb=*seq;trace_send->count=8;
            trace_send->depth=render_wait_.size();
#ifndef XONE_DISABLE_AUDIO_TRACE
            trace_send->time_a=audio_trace_ns(scheduled_at);
#endif
            trace_send->value_b=audio_trace_ns(now)-audio_trace_ns(p.media_deadline-connector_.render_age);}
        p.sending_slots=0;p.sending_frames.fill(0);
        for(unsigned i=0;i<8;++i){const auto &frame=pcm_[i];if(frame.owner==*seq){p.sending_slots|=uint32_t(1)<<frame.slot;++p.sending_frames[frame.slot];}media_deadline=std::min(media_deadline,frame.expires);wire.insert(wire.end(),frame.data.begin(),frame.data.end());
        XONE_AUDIO_TELEMETRY(
            if(frame.id<=stats_.pcm_last_enqueued)++stats_.pcm_order_errors;
            else stats_.pcm_gap_frames+=frame.id-stats_.pcm_last_enqueued-1;
            stats_.pcm_last_enqueued=frame.id;
        )
            if(trace_.enabled()){
                trace_send->frames[i]=frame.trace_id;p.trace_flight[i]=frame.trace_id;
                const auto previous=trace_order_.last;const auto anomaly=trace_order_.observe(frame.trace_id);
                if(anomaly!=AudioReason::none){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=static_cast<uint64_t>(AudioEvent::anomaly);e.reason=static_cast<uint64_t>(anomaly);
                    e.urb=*seq;e.frames[0]=frame.trace_id;e.value_a=previous;e.value_b=trace_order_.unresolved;trace_.emit(e,trace_context());}
            }
        }
        XONE_AUDIO_TELEMETRY(
        stats_.pcm_enqueued+=8;p.in_flight=8;
        if(render_last_enqueued_!=Clock::time_point{}){
            const auto gap=std::chrono::duration_cast<std::chrono::microseconds>(now-render_last_enqueued_).count();
            ++stats_.render_send_gaps[gap<4000?0:gap<7000?1:gap<=9000?2:gap<=12000?3:gap<=20000?4:gap<=32000?5:6];
        }render_last_enqueued_=now;
        stats_.max_render_pcm_age_us=std::max(stats_.max_render_pcm_age_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now-(media_deadline-connector_.render_age)).count()));
        )
        pcm_.erase(pcm_.begin(),pcm_.begin()+8);
        transmit(*seq,std::move(wire),true,now);
        XONE_AUDIO_TELEMETRY(observe_tx_block(p,now);)
        if(trace_.enabled()){trace_send->token=p.token;trace_send->time_b=audio_trace_ns(media_deadline);
            trace_send->error=outbound_.back().data[2]; // regenerated wire sequence: provenance only
            trace_send->value_a=audio_trace_ns(now)-audio_trace_ns(media_deadline-connector_.render_age);trace_.emit(*trace_send,trace_context());outbound_.back().trace=trace_context();}
        // The oldest constituent frame bounds this physical send only. Keep
        // the request's own deadline for its remaining, possibly fresher PCM.
        outbound_.back().media_deadline=media_deadline;
        XONE_AUDIO_TELEMETRY(outbound_.back().scheduled_at=scheduled_at;)
        break;
    }
    XONE_AUDIO_TELEMETRY(if(render_wait_.empty())end_clock_block(now);)
}
void Core::radio(uint8_t kind,uint8_t wcid,std::span<const uint8_t> data,Clock::time_point now,std::optional<Clock::time_point> arrived){
    if(kind==1){if(!wcid || wcid>16 || data.size()!=6)throw Error("Invalid association");reset(now);stats_.wcid=wcid;trace_range(AudioEvent::lifecycle,AudioReason::associate,now,0,0,0,0);return;}
    if(!wcid || wcid!=stats_.wcid)return;
    if(kind==3){trace_range(AudioEvent::lifecycle,AudioReason::disconnect,now,0,0,0,0);reset(now);return;}
    if(kind==2){
        const auto decoded=packets(data);
        for(const auto &p:decoded)if(p.decoded.command==2 && p.decoded.options==32 && p.decoded.payload.size()>=28 && p.wire.size()<=64){
            const auto &body=p.decoded.payload;
            const auto vendor=body[8]|(unsigned(body[9])<<8),product=body[10]|(unsigned(body[11])<<8);
            if(vendor==0x045e && (product==profile_.pid || (profile_.pid==0x0b17 && product==0x0b31) || (profile_.pid==0x0b12 && product==0x0b13)))announce_=p.wire;
        }
        auto wire=interrupt_packets(data);if(irq_.size()+wire.size()>256)throw Error("Interrupt queue overflow");XONE_AUDIO_TELEMETRY(stats_.rx+=decoded.size();)for(auto &p:wire)irq_.push_back(std::move(p));
    }
    else if(kind==4){
        const auto received=std::min(arrived.value_or(now),now);
        if(trace_.enabled()){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=static_cast<uint64_t>(AudioEvent::rx);e.time_a=audio_trace_ns(received);e.time_b=audio_trace_ns(now);
            if(now-received>=std::chrono::milliseconds(32) || (radio_last_!=Clock::time_point{} && received<radio_last_))e.reason=static_cast<uint64_t>(AudioReason::stale_rx);
            trace_.emit(e,trace_context());}
        if(now-received>=std::chrono::milliseconds(32) || (radio_last_!=Clock::time_point{} && received<radio_last_)){XONE_AUDIO_TELEMETRY(++stats_.stale_audio;)pump(now);return;}
        std::vector<Packet> parsed;
        try{parsed=packets(data);}catch(const Error &){bad_audio(now);pump(now);return;}
        XONE_AUDIO_TELEMETRY(stats_.audio_rx+=parsed.size();)
        std::erase_if(parsed,[&](const auto &p){
            const auto &g=p.decoded;
            if(g.command==0x60 && g.payload.size()==386 && g.payload[0]==0 && g.payload[1]==6){bad_audio_streak_=0;return false;}
            bad_audio(now);return true;
        });
        if(parsed.empty()){pump(now);return;}
        if(trace_.enabled()){const auto ordinal=++trace_next_rx_;for(size_t at=0;at<parsed.size();at+=8){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=uint64_t(AudioEvent::rx_sequence);
            e.time_a=audio_trace_ns(received);e.time_b=audio_trace_ns(now);e.value_a=ordinal;e.count=std::min(size_t(8),parsed.size()-at);
            for(size_t i=0;i<e.count;++i)e.frames[i]=uint64_t(parsed[at+i].decoded.sequence)|(uint64_t(at+i)<<8);trace_.emit(e,trace_context());}}
        XONE_AUDIO_TELEMETRY(if(radio_last_!=Clock::time_point{} && received>radio_last_)stats_.max_radio_gap_us=std::max(stats_.max_radio_gap_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(received-radio_last_).count()));)
        if(!connector_.independent_clock)render_timing_.observe(received,parsed.size());
        if(connector_.pid==0x0b32)headset_render_timing_.observe(received,parsed.size(),parsed.back().decoded.sequence);
        stats_.layout=true;radio_last_=received;if(!audio_)return;
        if(!control_){XONE_AUDIO_TELEMETRY(stats_.capture_without_usb+=parsed.size()*8;)return;}
        if(parsed.size()>8){XONE_AUDIO_TELEMETRY(stats_.dropped+=(parsed.size()-8)*8;)parsed.erase(parsed.begin(),parsed.end()-8);}
        const auto count=parsed.size()*8;
        (void)count;
        for(const auto &p:parsed)for(size_t at=2;at<386;at+=48){Bytes frame{0x60,32,sequence(capture_sequence_),50,192,0};frame.insert(frame.end(),p.decoded.payload.begin()+at,p.decoded.payload.begin()+at+48);capture_.push_back(std::move(frame));capture_times_.push_back(received);}trim_capture(now);
        XONE_AUDIO_TELEMETRY(stats_.capture_high_water=std::max(stats_.capture_high_water,capture_.size());)credits_=std::min(size_t(2),credits_+parsed.size());
    }else throw Error("Unknown radio event");pump(now);
}
void Core::complete(uint8_t wcid,uint32_t token,int32_t status,Clock::time_point now){
    if((status && status!=-18) || diagnostic_verbose)XONE_DIAGNOSTIC("radio_tx_complete",{{"wcid",wcid},{"token",token},{"status",status}},status!=0);
    if(wcid!=stats_.wcid)return;const auto t=tokens_.find(token);if(t==tokens_.end())return;
    const auto seq=t->second;tokens_.erase(t);auto it=pending_.find(seq);if(it==pending_.end())return;auto &p=it->second;p.token=0;
    XONE_AUDIO_TELEMETRY(end_tx_block(p,now,status==-18 || status==-110?TxEnd::expired:status==-125?TxEnd::cancelled:status?TxEnd::failed:TxEnd::completed);)
    if(trace_.enabled() && p.kind==Kind::render){AudioTraceEvent e;e.at_ns=audio_trace_ns(now);e.kind=static_cast<uint64_t>(AudioEvent::complete);e.urb=seq;e.token=token;
        e.status=status;e.count=p.in_flight;e.frames=p.trace_flight;e.depth=render_wait_.size();e.time_a=audio_trace_ns(p.media_deadline-connector_.render_age);e.time_b=audio_trace_ns(p.media_deadline);
        e.reason=static_cast<uint64_t>(status==-18?AudioReason::unsent:status?AudioReason::uncertain:AudioReason::none);trace_.emit(e,trace_context());}
    // A deliberately expired, unsent PCM block is media loss, not RF failure.
    if(status==-18 && p.kind==Kind::render){
        XONE_AUDIO_TELEMETRY(
            ++stats_.render_tx_expired;
            stats_.pcm_discarded+=p.in_flight;
            stats_.pcm_pending-=p.in_flight;
            p.in_flight=0;
            if(!p.media_lost){p.media_lost=true;++stats_.render_expired;}
        )
        p.lost_slots|=p.sending_slots;
        p.sending_slots=0;p.sending_frames.fill(0);
        XONE_AUDIO_TELEMETRY(stats_.render_dropped_frames+=8;report_media_drops(now);)
        // A mixed block can expire because of older, already accepted PCM.
        // Continue its still-fresh tail and report loss only for affected ISO
        // slots when this USB request finishes. No RF reset or stale retry.
        if(now>=p.media_deadline)expire_render(seq,now);
        pump(now);return;
    }
    if(status){const bool control=p.kind==Kind::irq_out;XONE_AUDIO_TELEMETRY(if(p.kind==Kind::render)++stats_.render_tx_failed;)fail(seq,status);recover_usb(control?"control-tx-failed":"audio-tx-failed",now);pump(now);return;}
    XONE_AUDIO_TELEMETRY(if(p.kind==Kind::render && now>=p.media_deadline)++stats_.render_success_after_deadline;)
    if(p.kind==Kind::render){
        XONE_AUDIO_TELEMETRY(
            stats_.pcm_completed+=p.in_flight;
            stats_.pcm_pending-=p.in_flight;
            p.in_flight=0;
            ++stats_.audio_tx;
            // Measure only a clean drain after a successful final block, excluding
            // outstanding TX time and the normal wait until the next render slot.
            // A deliberate application pause can produce the same signal.
            if(render_wait_.size()==1 && pcm_.empty() && !p.media_lost && render_deadline_!=Clock::time_point{})
                render_refill_due_=std::max(now,render_deadline_);
        )
        for(size_t i=0;i<p.sent_frames.size();++i)p.sent_frames[i]+=p.sending_frames[i];
        p.sending_frames.fill(0);p.sending_slots=0;p.deadline=now+std::chrono::seconds(5);
    }
    else {XONE_AUDIO_TELEMETRY(stats_.tx+=packets(p.request.data).size();)Completion c;c.actual=static_cast<uint32_t>(p.request.length);finish(seq,c);}
    pump(now);
}
void Core::tick(Clock::time_point now){
    std::vector<uint32_t> expired;for(const auto &[seq,p]:pending_)if((p.kind==Kind::irq_out || (p.kind==Kind::render && p.token)) && now>=p.deadline)expired.push_back(seq);
    bool control_timeout=false;
    for(auto seq:expired){
        auto &p=pending_.at(seq);control_timeout|=p.kind==Kind::irq_out;
        XONE_AUDIO_TELEMETRY(end_tx_block(p,now,TxEnd::expired);)fail(seq,-19);
    }
    // Only an actual outbound request with an expired completion deadline is
    // evidence of failure. Idle interrupt IN/audio silence have no deadline.
    if(!expired.empty())recover_usb(control_timeout?"control-tx-timeout":"audio-tx-timeout",now);pump(now);
}
std::optional<Core::Clock::time_point> Core::wake_at(Clock::time_point now)const{
    std::optional<Clock::time_point> result;
    // Match tick(): a queued render without a token has no TX timeout.
    // Only the head below can act on its media deadline.
    for(const auto &[seq,p]:pending_){
        (void)seq;
        if((p.kind==Kind::irq_out || (p.kind==Kind::render && p.token)) && (!result || p.deadline<*result))result=p.deadline;
    }
    auto need=[&](Clock::time_point at){if(!result || at<*result)result=at;};
    if(!capture_wait_.empty() && pending_.contains(capture_wait_.front())){const auto &r=pending_.at(capture_wait_.front()).request;if(capture_.size()>=r.iso.size() || clock_active(now))need(capture_deadline_);}
    if(!render_wait_.empty() && pending_.contains(render_wait_.front())){const auto &p=pending_.at(render_wait_.front());if(!p.token){
        need(p.media_deadline);
        if(pcm_.size()>=8 && (render_clock_active(now) || (!connector_.independent_clock && credits_ && now-radio_last_<std::chrono::milliseconds(32))))need(render_deadline_);
    }}
    return result;
}
}
