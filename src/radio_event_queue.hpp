// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "control_media_queue.hpp"
#include "protocol.hpp"
namespace xone {
inline bool gip_audio_only(std::span<const GipPacket> packets){
    return !packets.empty() && std::all_of(packets.begin(),packets.end(),[](const auto &p){return p.command==0x60;});
}
inline bool radio_audio_only(const RadioEvent &event){
    if(event.kind!=RadioEvent::Kind::gip)return false;
    if(event.decoded_gip)return gip_audio_only(*event.decoded_gip);
    try{
        return gip_audio_only(parse_gip(event.payload));
    }catch(const std::exception &){return false;} // Unknown/mixed data stays reliable.
}
class RadioEventQueue {
    ControlMediaQueue<RadioEvent> queue_;
public:
    using Clock=ControlMediaQueue<RadioEvent>::Clock;
    void push(RadioEvent event,Clock::time_point now=Clock::now()){
        const auto media=radio_audio_only(event);
        push_classified(std::move(event),media,now);
    }
    void push_classified(RadioEvent event,bool media,Clock::time_point now){
        event.arrived=now;
        if(event.kind==RadioEvent::Kind::ignored)return;
        if(event.kind==RadioEvent::Kind::lost || event.kind==RadioEvent::Kind::disassociation)
            queue_.discard_media([&](const auto &e){return e.wcid==event.wcid;});
        if(event.kind==RadioEvent::Kind::association)
            queue_.discard_media([&](const auto &e){return e.address==event.address;});
        const auto wcid=event.wcid;
        queue_.push(std::move(event),media,wcid,now);
    }
    auto drain(Clock::time_point now=Clock::now()){return queue_.drain(now);}
    void drain_into(std::vector<RadioEvent> &batch,Clock::time_point now=Clock::now()){queue_.drain_into(batch,now);}
    bool empty()const{return queue_.empty();}
    XONE_AUDIO_TELEMETRY(uint64_t dropped_media()const{return queue_.dropped_media();})
    XONE_AUDIO_TELEMETRY(size_t reliable_high_water()const{return queue_.reliable_high_water();})
};
}
