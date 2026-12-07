// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "raw_gip.hpp"
#include "usb_write_completion.hpp"
#include "experimental_mmcss.hpp"
#include "session_wake.hpp"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <algorithm>
#include <optional>
#include <stdexcept>

namespace xone {
// One physical OUT operation at a time. Success is delivered only after the
// sender completes. Bounded outstanding work includes unconsumed completions.
class RadioTxQueue {
public:
    using Clock=std::chrono::steady_clock;
    using Sender=std::function<UsbTransmitResult(std::span<const uint8_t>,std::stop_token,Clock::time_point)>;
    struct Work {
        uint8_t wcid;uint32_t token;uint64_t epoch;bool audio;
        Clock::time_point deadline;std::vector<Bytes> packets;std::stop_token cancellation;AudioTraceContext trace;
        XONE_AUDIO_TELEMETRY(Clock::time_point queued=Clock::now(),scheduled_at{},enqueued{};)
    };
    struct Result {
        uint8_t wcid;uint32_t token;uint64_t epoch;bool audio;int status;
        uint32_t native_error=0,transferred=0;Clock::time_point finished{};
        XONE_AUDIO_TELEMETRY(
            uint64_t packets=0,over_8ms=0;
            int64_t last_us=0,max_us=0,queue_us=0,start_lateness_us=0;
            Clock::time_point started{},usb_result{},enqueued{};
        )
    };
private:
    static constexpr size_t control_limit=256,media_limit=64;
    Sender sender_;SessionWake *session_wake_;std::mutex mutex_;std::condition_variable wake_;
    std::deque<Work> control_,media_;std::vector<Result> done_;
    size_t controls_=0,medias_=0;bool closing_=false;
    uint8_t active_wcid_=0;uint64_t active_epoch_=0;std::stop_source active_stop_;
    PublishedMmcss mmcss_;
    std::jthread worker_;
    XONE_AUDIO_TELEMETRY(
        AudioTraceWriter trace_writer_;
        std::array<Clock::time_point,16> trace_last_start_{};
        std::array<uint64_t,16> trace_last_stream_{};
    )
    static Result result(const Work &w,int status){auto r=Result{w.wcid,w.token,w.epoch,w.audio,status};r.finished=Clock::now();return r;}
    void run(){
        const ScopedExperimentalMmcss<> scheduling(MmcssRole::media_tx);
        mmcss_.publish(scheduling.registration());
        for(;;){
            Work work{};std::stop_token stop;std::stop_source active(std::nostopstate);
            {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return closing_ || !control_.empty() || !media_.empty();});
                if(closing_){for(const auto &w:control_)done_.push_back(result(w,-19));for(const auto &w:media_)done_.push_back(result(w,-19));control_.clear();media_.clear();return;}
                auto &queue=control_.empty()?media_:control_;work=std::move(queue.front());queue.pop_front();
                active_wcid_=work.wcid;active_epoch_=work.epoch;active_stop_=std::stop_source{};active=active_stop_;stop=active.get_token();}
            auto completed=result(work,0);
            XONE_AUDIO_TELEMETRY(
            completed.enqueued=work.enqueued;
            completed.queue_us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-work.queued).count();
            )
            try{
                XONE_AUDIO_TELEMETRY(AudioUsbTraceScope usb_trace(trace_writer_,work.trace,work.token,work.queued,work.scheduled_at,work.deadline);)
                std::stop_callback cancelled(work.cancellation,[active]()mutable{active.request_stop();});
                for(const auto &packet:work.packets){
                    if(stop.stop_requested()){completed.status=-19;break;}
                    if(work.audio && Clock::now()>work.deadline){completed.status=-18;break;}
                    XONE_AUDIO_TELEMETRY(
                    const auto before=Clock::now();
                    if(trace_writer_.enabled() && work.audio && work.trace.stream){
                        AudioTraceEvent e;e.at_ns=audio_trace_ns(before);e.kind=static_cast<uint64_t>(AudioEvent::tx_start);e.token=work.token;
                        e.time_a=audio_trace_ns(work.scheduled_at);e.time_b=audio_trace_ns(work.deadline);e.value_a=audio_trace_ns(before)-audio_trace_ns(work.queued);
                        const auto index=work.wcid-1;
                        if(trace_last_stream_[index]==work.trace.stream)e.value_b=audio_trace_ns(before)-audio_trace_ns(trace_last_start_[index]);
                        trace_last_stream_[index]=work.trace.stream;trace_last_start_[index]=before;trace_writer_.emit(e,work.trace);
                    }
                    if(completed.started==Clock::time_point{})completed.started=before;
                    if(work.audio && work.scheduled_at!=Clock::time_point{})completed.start_lateness_us=std::max(int64_t(0),std::chrono::duration_cast<std::chrono::microseconds>(before-work.scheduled_at).count());
                    )
                    const auto sent=sender_(packet,stop,work.audio?work.deadline:Clock::time_point::max());
                    XONE_AUDIO_TELEMETRY(completed.usb_result=Clock::now();)
                    completed.status=sent.status;completed.native_error=sent.native_error;completed.transferred=sent.transferred;
                    XONE_AUDIO_TELEMETRY(
                    completed.last_us=std::chrono::duration_cast<std::chrono::microseconds>(completed.usb_result-before).count();
                    completed.max_us=std::max(completed.max_us,completed.last_us);
                    )
                    if(completed.status)break;
                    XONE_AUDIO_TELEMETRY(++completed.packets;if(completed.last_us>8000)++completed.over_8ms;)
                }
            }catch(...){completed.status=-19;}
            completed.finished=Clock::now();
            XONE_AUDIO_TELEMETRY(
            if(trace_writer_.enabled() && work.audio && work.trace.stream){AudioTraceEvent e;e.at_ns=audio_trace_ns(completed.finished);e.kind=static_cast<uint64_t>(AudioEvent::usb_result);
                e.token=work.token;e.time_a=audio_trace_ns(completed.started);e.time_b=audio_trace_ns(work.deadline);
                e.status=completed.status;e.error=completed.native_error;e.transferred=completed.transferred;e.count=completed.packets;
                e.value_a=completed.queue_us;trace_writer_.emit(e,work.trace);}
            )
            bool notify;
            {std::lock_guard lock(mutex_);active_wcid_=0;notify=done_.empty();done_.push_back(std::move(completed));}
            if(notify && session_wake_)session_wake_->notify();
        }
    }
public:
    explicit RadioTxQueue(Sender sender,SessionWake *session_wake=nullptr):sender_(std::move(sender)),session_wake_(session_wake){
        if(!sender_)throw std::invalid_argument("Missing radio sender");
        done_.reserve(control_limit+media_limit);
        worker_=std::jthread([this]{run();});
    }
    ~RadioTxQueue(){stop();}
    MmcssRegistration mmcss_registration()const noexcept{return mmcss_.read();}
    HANDLE worker_handle()noexcept{return worker_.joinable()?worker_.native_handle():nullptr;}
    bool push(Work work,AudioTraceWriter *observer=nullptr,Clock::time_point *enqueued=nullptr){
        (void)observer;(void)enqueued;
        if(!work.wcid || work.wcid>16 || work.packets.empty() || work.packets.size()>8 || std::any_of(work.packets.begin(),work.packets.end(),[](const auto &p){return p.empty() || p.size()>4096;}))throw std::invalid_argument("Invalid radio work");
        std::lock_guard lock(mutex_);
        if(closing_)return false;
        if(work.audio){
            if(medias_>=media_limit || std::count_if(media_.begin(),media_.end(),[&](const auto &w){return w.wcid==work.wcid;})>=4)return false;
            media_.push_back(std::move(work));++medias_;
            XONE_AUDIO_TELEMETRY(
            // Commit the timestamp at the insertion boundary, before the worker can pop it.
            media_.back().enqueued=Clock::now();
            if(enqueued)*enqueued=media_.back().enqueued;
            if(observer && observer->enabled() && media_.back().trace.stream){const auto &queued=media_.back();AudioTraceEvent e;
                e.at_ns=audio_trace_ns(Clock::now());e.kind=uint64_t(AudioEvent::tx_enqueued);e.token=queued.token;e.depth=media_.size();
                e.time_a=audio_trace_ns(queued.queued);e.time_b=audio_trace_ns(queued.deadline);e.value_a=audio_trace_ns(queued.scheduled_at);observer->emit(e,queued.trace);}
            )
        }else{if(controls_>=control_limit)throw std::overflow_error("Reliable radio TX queue overflow");control_.push_back(std::move(work));++controls_;}
        wake_.notify_one();return true;
    }
    void poll_into(std::vector<Result> &result,Clock::time_point *polled=nullptr){
        result.clear();
        if(result.capacity()<control_limit+media_limit)result.reserve(control_limit+media_limit);
        std::lock_guard lock(mutex_);
        if(done_.empty())return;
        result.swap(done_);
        (void)polled;
        XONE_AUDIO_TELEMETRY(if(polled)*polled=Clock::now();)
        for(const auto &r:result)if(r.audio)--medias_;else --controls_;
    }
    std::vector<Result> poll(){
        std::vector<Result> result;
        poll_into(result);
        return result;
    }
    void cancel(uint8_t wcid,uint64_t epoch){
        std::optional<std::stop_source> stop;
        bool notify;
        {std::lock_guard lock(mutex_);
            const bool was_empty=done_.empty();
            auto discard=[&](auto &queue){std::erase_if(queue,[&](const auto &w){if(w.wcid!=wcid || w.epoch!=epoch)return false;done_.push_back(result(w,-19));return true;});};
            discard(control_);discard(media_);if(active_wcid_==wcid && active_epoch_==epoch)stop=active_stop_;
            notify=was_empty && !done_.empty();}
        if(stop)stop->request_stop();
        if(notify && session_wake_)session_wake_->notify();
    }
    void stop(){
        std::stop_source stop;
        {std::lock_guard lock(mutex_);closing_=true;stop=active_stop_;}
        stop.request_stop();wake_.notify_one();if(worker_.joinable())worker_.join();
    }
};
}
