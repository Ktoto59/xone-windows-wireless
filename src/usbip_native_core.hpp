// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "usbip_native_codec.hpp"
#include <chrono>
#include <deque>
#include "device_connector.hpp"
#include "radio_render_timing.hpp"
#include "adaptive_render_timing.hpp"
#include "scheduling_status.hpp"
namespace xone::usbip {
// Owned by one USB/audio thread. No transport IO/sleeps; diagnostics enqueue only.
class Core {
public:
    using Clock=std::chrono::steady_clock;
    // Per-import progress, retained after detach so a failed initialization can
    // be inspected without enabling packet logging. No payloads are retained.
    struct Initialization {
        uint64_t configurations=0,interfaces=0,irq_in=0,irq_out=0,irq_delivered=0,capture=0,render=0,commands=0;
    };
#if XONE_ENABLE_AUDIO_TELEMETRY
    struct RenderTxBlock {
        uint64_t completed=0,expired=0,cancelled=0,failed=0,reset=0,reimported=0,detached=0,teardown=0,total_us=0;
        SchedulingDelay delay;
        Json json()const;
    };
    struct RenderClockBlock {
        uint64_t over_period=0,rephases_on_resume=0;
        SchedulingDelay delay;
        Json json()const;
    };
#endif
    struct Stats {
        uint8_t wcid=0;
        uint64_t generation=0,usb_imports=0,malformed_audio=0,audio_resyncs=0;
        bool layout=false,recovery_required=false;
        XONE_AUDIO_TELEMETRY(
        uint64_t rx=0,tx=0,audio_rx=0,audio_tx=0,capture_slots=0,dropped=0;
        size_t capture_high_water=0;
        uint64_t render_expired=0,concealed=0,mode_suppressed=0;
        uint64_t power_commands=0;std::string last_power;
        uint64_t announce_replays=0,capture_without_usb=0,capture_drop_reports=0,render_expiry_reports=0;
        uint64_t render_dropped_frames=0,render_predicted=0,render_rephased=0,max_radio_gap_us=0;
        size_t render_high_water=0,render_pending_high_water=0;
        uint64_t stale_audio=0,render_expired_before_tx=0,render_tx_expired=0,render_tx_failed=0,render_pcm_expired=0;
        uint64_t max_render_lateness_us=0,max_render_pcm_age_us=0,render_success_after_deadline=0;
        // Frame = 1 ms / 192 bytes of stereo PCM. USB success is not RF receipt.
        uint64_t pcm_received=0,pcm_enqueued=0,pcm_completed=0,pcm_discarded=0,pcm_cancelled=0,pcm_uncertain=0,pcm_pending=0;
        uint64_t pcm_last_enqueued=0,pcm_gap_frames=0,pcm_order_errors=0;
        RenderTxBlock render_tx_block;
        RenderClockBlock render_clock_block;
        SchedulingDelay render_submit_gap,render_refill_late;
        std::array<uint64_t,7> render_send_gaps{}; // <4, <7, <=9, <=12, <=20, <=32, >32 ms
        )
    };
private:
    enum class Kind {irq_in,irq_out,capture,render};
    enum class TxEnd {completed,expired,cancelled,failed,reset,reimported,detached,teardown};
    struct Pending {
        Request request;Kind kind;bool staged=false;uint32_t token=0;Clock::time_point deadline,media_deadline;std::stop_source cancellation{std::nostopstate};
        XONE_AUDIO_TELEMETRY(bool media_lost=false;)
        uint32_t lost_slots=0,sending_slots=0;
        std::array<uint8_t,32> slot_frames{},sent_frames{},sending_frames{};
        struct Source {uint32_t offset;uint8_t slot,gip_sequence;};
        std::array<Source,32> sources{};uint8_t source_count=0;
        XONE_AUDIO_TELEMETRY(uint64_t first_frame=0;)
        unsigned in_flight=0;
        std::array<uint64_t,8> trace_flight{};
        uint64_t trace_first=0,trace_urb_ordinal=0;
        AudioReason trace_reason=AudioReason::cleanup;
        XONE_AUDIO_TELEMETRY(Clock::time_point render_block_deadline{};)
    };
    // One aligned millisecond of stereo PCM; ownership survives aggregation of
    // short USB requests, so expiring/unlinking one request cannot erase another.
    struct RenderFrame {std::array<uint8_t,192> data;Clock::time_point expires;std::optional<uint32_t> owner;size_t slot;uint64_t trace_id;XONE_AUDIO_TELEMETRY(uint64_t id;)};
    const Profile &profile_;bool audio_;std::unique_ptr<Control> control_;
    DeviceConnector connector_;
    Stats stats_;std::map<uint32_t,Pending> pending_;std::map<uint32_t,uint32_t> tokens_;
    XONE_AUDIO_TELEMETRY(Initialization initialization_;)
    std::deque<uint32_t> irq_wait_,capture_wait_,render_wait_;
    std::deque<Bytes> irq_,capture_;std::vector<RenderFrame> pcm_;size_t credits_=0;
    Bytes announce_;
    bool imported_once_=false;
    XONE_AUDIO_TELEMETRY(
        uint64_t reported_capture_drops_=0,reported_render_expired_=0;
        Clock::time_point capture_reported_at_{},render_reported_at_{};
    )
    uint32_t next_token_=0;uint8_t capture_sequence_=1,render_sequence_=1;
    Clock::time_point capture_deadline_{};
    Clock::time_point radio_last_{},render_deadline_{};
    XONE_AUDIO_TELEMETRY(
        Clock::time_point render_last_enqueued_{},render_clock_block_start_{};
        Clock::time_point render_last_submit_{},render_refill_due_{};
        std::chrono::nanoseconds render_clock_block_period_{};
    )
    RadioRenderTiming render_timing_;
    RenderPeriodTiming headset_render_timing_;
    AudioTraceWriter trace_;
    AudioFrameOrder trace_order_;
    uint64_t trace_next_frame_=0;
    uint64_t trace_next_urb_=0,trace_next_rx_=0;
    void trace_received(const Pending &pending,Clock::time_point now);
    void trace_rejected(const Request &request,int status,Clock::time_point now);
    AudioTraceContext trace_context()const{return {trace_.stream(),stats_.generation,stats_.usb_imports};}
    void trace_range(AudioEvent kind,AudioReason reason,Clock::time_point now,uint32_t seq,uint32_t token,
        uint64_t first,uint64_t count,Clock::time_point source={},Clock::time_point deadline={});
    unsigned bad_audio_streak_=0;
    std::optional<Clock::time_point> last_audio_resync_;
    std::deque<Clock::time_point> capture_times_;
    bool clock_active(Clock::time_point now)const;
    void trim_capture(Clock::time_point now);
    void trim_render(Clock::time_point now);
    bool render_clock_active(Clock::time_point now)const;
    XONE_AUDIO_TELEMETRY(void report_media_drops(Clock::time_point now);)
    std::vector<Bytes> replies_;std::vector<RawGipTransmit> outbound_;
    void finish(uint32_t seq,Completion result);
    void fail(uint32_t seq,int32_t status);
    void expire_render(uint32_t seq,Clock::time_point now);
    Completion render_result(const Pending &p,bool expired)const;
    void bad_audio(Clock::time_point now);
    void recover_usb(const char *reason,Clock::time_point now);
    bool cancel(uint32_t seq,bool unlink=false);
    uint32_t transmit(uint32_t seq,Bytes data,bool audio,Clock::time_point now);
#if XONE_ENABLE_AUDIO_TELEMETRY
    void observe_tx_block(Pending &p,Clock::time_point now);
    void end_tx_block(Pending &p,Clock::time_point now,TxEnd end);
    void end_tx_block(Clock::time_point now,TxEnd end);
    void begin_clock_block(Clock::time_point now);
    bool end_clock_block(Clock::time_point now);
#endif
    void clear_audio(Clock::time_point now);
    void reset(Clock::time_point now);
    void detach(Clock::time_point now,TxEnd end);
    void pump(Clock::time_point now);
public:
    Core(const Profile &profile,bool audio);
    ~Core(){if(trace_.enabled())trace_range(AudioEvent::lifecycle,AudioReason::detach,Clock::now(),0,0,0,0);for(auto &[seq,p]:pending_){(void)seq;p.cancellation.request_stop();}}
    bool associated()const{return stats_.wcid!=0;}
    bool ready()const{return associated() && !stats_.recovery_required;}
    struct Progress {size_t interrupt_in=0,control_out=0,capture=0,render=0;};
    Progress progress()const{
        Progress result;
        for(const auto &[seq,p]:pending_){(void)seq;switch(p.kind){
            case Kind::irq_in:++result.interrupt_in;break;case Kind::irq_out:++result.control_out;break;
            case Kind::capture:++result.capture;break;case Kind::render:++result.render;break;
        }}return result;
    }
    const Stats &stats()const{return stats_;}
    std::chrono::nanoseconds render_period()const{return connector_.independent_clock?std::chrono::nanoseconds(std::chrono::milliseconds(8)):
        connector_.pid==0x0b32?headset_render_timing_.period():render_timing_.period();}
    XONE_AUDIO_TELEMETRY(const Initialization &initialization()const{return initialization_;})
    void imported();
    void detached(){detach(Clock::now(),TxEnd::detached);}
#if XONE_ENABLE_AUDIO_TELEMETRY
    void end_scheduling_observation(Clock::time_point now){
        end_tx_block(now,TxEnd::teardown);end_clock_block(now);
    }
#endif
    void submit(Request request,Clock::time_point now=Clock::now());
    void radio(uint8_t kind,uint8_t wcid,std::span<const uint8_t> data,Clock::time_point now=Clock::now(),std::optional<Clock::time_point> arrived={});
    void complete(uint8_t wcid,uint32_t token,int32_t status,Clock::time_point now=Clock::now());
    void note_native_rejection(uint32_t token){if(trace_.enabled())trace_range(AudioEvent::drop,AudioReason::native_queue_or_age,Clock::now(),0,token,0,0);}
    void tick(Clock::time_point now=Clock::now());
    std::optional<Clock::time_point> wake_at(Clock::time_point now=Clock::now())const;
    std::vector<Bytes> replies(){auto result=std::move(replies_);replies_.clear();return result;}
    std::vector<RawGipTransmit> outbound(){auto result=std::move(outbound_);outbound_.clear();return result;}
};
std::vector<Bytes> interrupt_packets(std::span<const uint8_t> data);
}
