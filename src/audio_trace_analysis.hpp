// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Observer only. Maps/sets/JSON here must never be called by an audio producer.
#include "audio_trace.hpp"
#include "appliance_config.hpp"
#include <map>
#include <set>
#include <tuple>
#include <vector>
namespace xone {
inline Json analyze_audio_order(std::span<const AudioTraceEvent> events){
    using Key=std::tuple<uint64_t,uint64_t,uint64_t>;
    struct Origin {uint64_t urb,ordinal;uint32_t frame,flags;uint16_t index;uint8_t sequence,slot;};
    struct Block {std::array<uint64_t,8> ids;uint64_t count,ordinal;};
    struct State {
        std::map<uint64_t,Origin> origins;std::set<uint64_t> received,staged,sent,successful,discarded;
        std::map<uint64_t,Block> blocks;std::map<uint64_t,uint64_t> expected,last_index;
        AudioFrameOrder receive_order,stage_order,send_order,queue_order,start_order,submit_order,usb_order,callback_order;
        bool have_receive=false,have_stage=false,have_send=false,have_queue=false,have_start=false,have_submit=false,have_usb=false,have_callback=false,have_urb=false,have_gip=false;
        uint64_t prior_ordinal=0,prior_urb_seq=0,prior_frame=0,prior_gip=0,prior_source_urb=0;
        uint64_t urb_ordinal_backsteps=0,urb_seq_backsteps=0,start_frame_backsteps=0,gip_backsteps=0,gip_wrap_candidates=0;
        uint64_t urb_seq_repeats=0,start_frame_repeats=0,gip_repeats=0;
        uint64_t cross_urb_backsteps=0,intra_urb_backsteps=0,unknown_origins=0,unknown_tokens=0,source_aliases=0;
        uint64_t dispatched=0,prior_completed=0,completion_backsteps=0,usb_failures=0,byte_unknown=0,byte_mismatch=0;
        uint64_t prior_usb_time=0,completion_time_backsteps=0;
        uint64_t prior_schedule=0,schedule_backsteps=0,late_usb_submit=0,late_usb_success=0;
    };
    std::map<Key,State> states;
    auto state=[&](const AudioTraceEvent &e)->State&{return states[{e.stream,e.generation,e.import}];};
    auto range=[](const AudioTraceEvent &e,auto visit){for(uint64_t i=0;i<std::min(e.count,uint64_t(512));++i)if(e.frames[0])visit(e.frames[0]+i);};
    auto observe=[](AudioFrameOrder &order,bool &have,uint64_t id){if(!have){order.begin(id?id-1:0);have=true;}order.observe(id);};
    // Input must retain each producer lane's publication sequence. Do not use
    // regenerated wire GIP sequence or sort PCM IDs/timestamps into desired order.
    for(const auto &e:events){auto &s=state(e);const auto kind=static_cast<AudioEvent>(e.kind);
        if(kind==AudioEvent::receive){range(e,[&](auto id){s.received.insert(id);observe(s.receive_order,s.have_receive,id);});
            if(e.value_a){
                if(s.have_urb){s.urb_ordinal_backsteps+=e.value_a<=s.prior_ordinal;s.urb_seq_backsteps+=e.urb<s.prior_urb_seq;s.urb_seq_repeats+=e.urb==s.prior_urb_seq;
                    const auto current=std::bit_cast<int32_t>(static_cast<uint32_t>(e.value_b));
                    const auto previous=std::bit_cast<int32_t>(static_cast<uint32_t>(s.prior_frame));
                    s.start_frame_backsteps+=current>=0 && previous>=0 && current<previous;s.start_frame_repeats+=current>=0 && previous>=0 && current==previous;}
                s.have_urb=true;s.prior_ordinal=e.value_a;s.prior_urb_seq=e.urb;s.prior_frame=e.value_b;
            }
        }else if(kind==AudioEvent::source){
            for(size_t i=0;i<std::min(e.count,uint64_t(8));++i){const auto packed=e.frames[i];const auto seq=static_cast<uint8_t>(packed);
                if(s.have_gip && seq<s.prior_gip){++s.gip_backsteps;if(s.prior_gip>=240 && seq<=15)++s.gip_wrap_candidates;}
                if(s.have_gip && seq==s.prior_gip)++s.gip_repeats;
                s.have_gip=true;s.prior_gip=seq;
                const Origin origin{e.urb,e.value_b,static_cast<uint32_t>(e.time_a),static_cast<uint32_t>(e.time_b),static_cast<uint16_t>(packed>>16),seq,static_cast<uint8_t>(packed>>8)};
                s.source_aliases+=!s.origins.emplace(e.value_a+i,origin).second;
            }
        }else if(kind==AudioEvent::stage)range(e,[&](auto id){s.staged.insert(id);observe(s.stage_order,s.have_stage,id);});
        else if(kind==AudioEvent::usb_submit)s.expected[e.token]=e.count;
        else if(kind==AudioEvent::drop && e.reason!=uint64_t(AudioReason::uncertain)){
            // Counted source drops are contiguous ranges. Count=0 annotations
            // and uncertain in-flight writes are not counted as proven loss.
            range(e,[&](auto id){s.discarded.insert(id);});
        }
    }
    for(const auto &e:events){if(e.kind!=uint64_t(AudioEvent::send))continue;auto &s=state(e);
        if(s.prior_schedule && e.time_a<s.prior_schedule)++s.schedule_backsteps;s.prior_schedule=e.time_a;
        const auto count=std::min(e.count,uint64_t(8));s.blocks[e.token]={e.frames,count,++s.dispatched};
        for(size_t i=0;i<count;++i){const auto id=e.frames[i];s.sent.insert(id);observe(s.send_order,s.have_send,id);
            const auto found=s.origins.find(id);if(found==s.origins.end()){++s.unknown_origins;continue;}const auto &origin=found->second;
            if(s.prior_source_urb && origin.ordinal<s.prior_source_urb)++s.cross_urb_backsteps;s.prior_source_urb=origin.ordinal;
            const auto previous=s.last_index.find(origin.ordinal);if(previous!=s.last_index.end() && origin.index<=previous->second)++s.intra_urb_backsteps;
            s.last_index[origin.ordinal]=origin.index;
        }
    }
    for(const auto &e:events){auto &s=state(e);
        if(e.kind==uint64_t(AudioEvent::tx_enqueued) || e.kind==uint64_t(AudioEvent::tx_start) || e.kind==uint64_t(AudioEvent::usb_submit)){
            if(e.kind==uint64_t(AudioEvent::usb_submit) && e.time_b && e.at_ns>e.time_b)++s.late_usb_submit;
            const auto block=s.blocks.find(e.token);if(block==s.blocks.end()){++s.unknown_tokens;continue;}
            for(size_t i=0;i<block->second.count;++i){const auto id=block->second.ids[i];
                if(e.kind==uint64_t(AudioEvent::tx_enqueued))observe(s.queue_order,s.have_queue,id);
                else if(e.kind==uint64_t(AudioEvent::tx_start))observe(s.start_order,s.have_start,id);
                else observe(s.submit_order,s.have_submit,id);
            }
        }
        if(e.kind==uint64_t(AudioEvent::complete)){
            for(size_t i=0;i<std::min(e.count,uint64_t(8));++i)observe(s.callback_order,s.have_callback,e.frames[i]);
            if(e.status==-18)for(size_t i=0;i<std::min(e.count,uint64_t(8));++i)s.discarded.insert(e.frames[i]);
        }
        if(e.kind!=uint64_t(AudioEvent::usb_result))continue;
        if(e.status){++s.usb_failures;continue;}const auto block=s.blocks.find(e.token);
        if(block==s.blocks.end()){++s.unknown_tokens;continue;}
        const auto expected=s.expected.find(e.token);
        if(expected==s.expected.end()){++s.byte_unknown;continue;}
        if(e.transferred!=expected->second){++s.byte_mismatch;continue;}
        if(e.time_b && e.at_ns>e.time_b)++s.late_usb_success;
        if(s.prior_completed && block->second.ordinal<=s.prior_completed)++s.completion_backsteps;s.prior_completed=block->second.ordinal;
        if(s.prior_usb_time && e.at_ns<s.prior_usb_time)++s.completion_time_backsteps;s.prior_usb_time=e.at_ns;
        for(size_t i=0;i<block->second.count;++i){const auto id=block->second.ids[i];s.successful.insert(id);observe(s.usb_order,s.have_usb,id);}
    }
    Json result=Json::array();
    for(const auto &[key,s]:states){if(s.received.empty() && s.sent.empty() && s.successful.empty())continue;
        uint64_t without_success=0;for(const auto id:s.received)without_success+=!s.successful.contains(id);
        auto order=[](const AudioFrameOrder &o){return Json{{"ForwardSkips",o.gaps},{"UnresolvedGaps",o.unresolved},{"RecoveredLateIds",o.recovered},
            {"Duplicates",o.duplicates},{"Reordered",o.reordered},{"AmbiguousOldIds",o.ambiguous}};};
        result.push_back({{"Stream",std::get<0>(key)},{"Generation",std::get<1>(key)},{"Import",std::get<2>(key)},
            {"ReceivedUnique",s.received.size()},{"StagedUnique",s.staged.size()},{"SentUnique",s.sent.size()},{"UsbSuccessUnique",s.successful.size()},
            {"ConfirmedDiscardedUnique",s.discarded.size()},{"ReceivedWithoutUsbSuccessInWindow",without_success},
            {"ReceiveOrder",order(s.receive_order)},{"StageOrder",order(s.stage_order)},{"CoreSendOrder",order(s.send_order)},
            {"TxQueueOrder",order(s.queue_order)},{"TxStartOrder",order(s.start_order)},{"UsbSubmitOrder",order(s.submit_order)},
            {"UsbSuccessOrder",order(s.usb_order)},{"CoreCallbackOrder",order(s.callback_order)},
            {"CrossUrbBacksteps",s.cross_urb_backsteps},{"WithinUrbBacksteps",s.intra_urb_backsteps},
            {"InputUrbOrdinalBacksteps",s.urb_ordinal_backsteps},{"InputUrbSequenceRawBacksteps",s.urb_seq_backsteps},
            {"InputUrbSequenceRawRepeats",s.urb_seq_repeats},{"StartFrameRawRepeats",s.start_frame_repeats},{"IncomingGipRawRepeats",s.gip_repeats},
            {"StartFrameRawBacksteps",s.start_frame_backsteps},{"IncomingGipRawBacksteps",s.gip_backsteps},{"IncomingGipWrapCandidates",s.gip_wrap_candidates},
            {"UsbCompletionTokenBacksteps",s.completion_backsteps},{"UsbCompletionTimeBacksteps",s.completion_time_backsteps},
            {"ScheduledRenderBacksteps",s.schedule_backsteps},{"LateUsbSubmissions",s.late_usb_submit},{"SuccessfulAfterMediaDeadline",s.late_usb_success},
            {"UsbFailures",s.usb_failures},{"UsbByteMismatches",s.byte_mismatch},{"UsbBytesUnconfirmed",s.byte_unknown},
            {"UnknownSourceOrigins",s.unknown_origins},{"UnknownSendTokens",s.unknown_tokens},{"SourceIdAliases",s.source_aliases}});
    }return result;
}
}
