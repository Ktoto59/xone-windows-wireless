// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <span>
#include <type_traits>

namespace xone {
enum class AudioEvent:uint64_t {receive=1,stage,send,complete,drop,rx,tx_start,usb_result,lifecycle,anomaly,usb_submit,source,rx_sequence,tx_enqueued};
enum class AudioReason:uint64_t {none=0,age,unlink,cleanup,transport,capacity,layout,reconfigure,uncertain,
    stale_rx,associate,disconnect,import,detach,resync,recovery,queue_full,route,duplicate,reordered,gap,native_queue_or_age,unsent};
struct AudioTraceContext {uint64_t stream=0,generation=0,import=0;};
// Fixed numeric schema. time_a/time_b semantics depend on kind (see documentation).
// No payload, pointer, address, device identifier, string or secret can be stored.
struct AudioTraceEvent {
    uint64_t at_ns=0,stream=0,generation=0,import=0,kind=0,reason=0,urb=0,token=0,count=0,depth=0;
    uint64_t time_a=0,time_b=0,value_a=0,value_b=0;
    int64_t status=0;uint64_t error=0,transferred=0;
    std::array<uint64_t,8> frames{};
};
static_assert(sizeof(AudioTraceEvent)==25*sizeof(uint64_t));
static_assert(std::atomic<uint64_t>::is_always_lock_free);
inline uint64_t audio_trace_ns(std::chrono::steady_clock::time_point at){
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(at.time_since_epoch()).count());
}
// All payload words are atomic too: a C++ seqlock over non-atomic payload would
// be a data race. Each lane has exactly one producer, independent readers.
template<size_t Capacity> struct AudioTraceRing {
    struct Slot {std::atomic<uint64_t> version{0};std::array<std::atomic<uint64_t>,25> words{};};
    std::atomic<uint64_t> published{0};
    std::array<Slot,Capacity> slots;
    // Use member initialization for each Slot. Aggregate value-initialization
    // of the production-size array can exhaust the MSVC compiler heap.
    AudioTraceRing() noexcept {}
    void push(const AudioTraceEvent &event)noexcept{
        const auto sequence=published.load(std::memory_order_relaxed)+1;
        auto &slot=slots[(sequence-1)%Capacity];
        slot.version.store(sequence*2+1,std::memory_order_release);
        const auto words=std::bit_cast<std::array<uint64_t,25>>(event);
        for(size_t i=0;i<words.size();++i)slot.words[i].store(words[i],std::memory_order_release);
        slot.version.store(sequence*2,std::memory_order_release);
        published.store(sequence,std::memory_order_release);
    }
    bool read(uint64_t sequence,AudioTraceEvent &event)const noexcept{
        if(!sequence)return false;const auto &slot=slots[(sequence-1)%Capacity];
        if(slot.version.load(std::memory_order_acquire)!=sequence*2)return false;
        std::array<uint64_t,25> words;
        for(size_t i=0;i<words.size();++i)words[i]=slot.words[i].load(std::memory_order_acquire);
        if(slot.version.load(std::memory_order_acquire)!=sequence*2)return false;
        event=std::bit_cast<AudioTraceEvent>(words);return true;
    }
};
struct AudioTraceLayout {
    static constexpr uint64_t signature=0x5841554454523031ULL,capacity=8192,lanes=18;
    struct Lane {std::atomic<uint64_t> owner{0};AudioTraceRing<capacity> ring;};
    std::atomic<uint64_t> magic{0};uint64_t schema=1,session=0,process=0;
    std::atomic<uint64_t> next_stream{0},exhausted{0};std::array<Lane,lanes> lane;
};
// Set once on the radio main thread before creating producers; clear after join.
inline AudioTraceLayout *audio_trace_layout=nullptr;
class AudioTraceWriter {
    AudioTraceLayout::Lane *lane_=nullptr;uint64_t stream_=0;
public:
    explicit AudioTraceWriter(AudioTraceLayout *layout=audio_trace_layout)noexcept{
#ifndef XONE_DISABLE_AUDIO_TRACE
        if(layout){stream_=layout->next_stream.fetch_add(1,std::memory_order_relaxed)+1;
            for(auto &lane:layout->lane){uint64_t free=0;if(lane.owner.compare_exchange_strong(free,stream_,std::memory_order_relaxed)){lane_=&lane;break;}}
            if(!lane_)layout->exhausted.fetch_add(1,std::memory_order_relaxed);}
#else
        (void)layout;
#endif
    }
    ~AudioTraceWriter(){if(lane_)lane_->owner.store(0,std::memory_order_release);}
    AudioTraceWriter(const AudioTraceWriter &)=delete;AudioTraceWriter &operator=(const AudioTraceWriter &)=delete;
    bool enabled()const noexcept{return lane_!=nullptr;}
    uint64_t stream()const noexcept{return lane_?stream_:0;}
    void emit(AudioTraceEvent event,AudioTraceContext context={})noexcept{
        if(!lane_)return;
        event.stream=context.stream?context.stream:stream_;event.generation=context.generation;event.import=context.import;
        lane_->ring.push(event);
    }
};
struct AudioUsbTrace {AudioTraceWriter *writer=nullptr;AudioTraceContext context;uint64_t token=0,queued=0,scheduled=0,deadline=0;};
inline thread_local const AudioUsbTrace *audio_usb_trace=nullptr;
class AudioUsbTraceScope {
    AudioUsbTrace trace_;const AudioUsbTrace *previous_=nullptr;bool active_=false;
public:
    AudioUsbTraceScope(AudioTraceWriter &writer,AudioTraceContext context,uint32_t token,
        std::chrono::steady_clock::time_point queued,std::chrono::steady_clock::time_point scheduled,std::chrono::steady_clock::time_point deadline){
        if(writer.enabled() && context.stream){trace_={&writer,context,token,audio_trace_ns(queued),audio_trace_ns(scheduled),audio_trace_ns(deadline)};
            previous_=audio_usb_trace;audio_usb_trace=&trace_;active_=true;}
    }
    ~AudioUsbTraceScope(){if(active_)audio_usb_trace=previous_;}
};
inline void audio_trace_usb_submit(size_t requested){
    if(const auto *trace=audio_usb_trace){AudioTraceEvent e;e.at_ns=audio_trace_ns(std::chrono::steady_clock::now());e.kind=static_cast<uint64_t>(AudioEvent::usb_submit);
        e.token=trace->token;e.count=requested;e.time_a=trace->queued;e.time_b=trace->deadline;e.value_a=trace->scheduled;trace->writer->emit(e,trace->context);}
}
// Diagnostic observer only: never used to accept/drop/reorder actual media.
struct AudioFrameOrder {
    uint64_t last=0,gaps=0,duplicates=0,reordered=0;
    uint64_t baseline=0,unresolved=0,recovered=0,ambiguous=0;
    std::array<uint64_t,256> seen{};
    void begin(uint64_t prior){*this={};last=baseline=prior;}
    AudioReason observe(uint64_t id)noexcept{
        auto &previous=seen[id%seen.size()];
        if(id && previous==id){++duplicates;return AudioReason::duplicate;}previous=id;
        if(id<=last){++reordered;
            if(id>baseline && last-id<seen.size() && unresolved){--unresolved;++recovered;}else ++ambiguous;
            return AudioReason::reordered;}
        const auto missing=id-last-1;gaps+=missing;unresolved+=missing;last=id;return missing?AudioReason::gap:AudioReason::none;
    }
};
}
