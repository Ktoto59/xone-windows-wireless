// SPDX-License-Identifier: GPL-2.0-or-later
#include "radio_tx_queue.hpp"
#include <future>
#include <iostream>
#include <atomic>
using namespace xone;using namespace std::chrono_literals;
void require(bool value){if(!value)throw std::runtime_error("Radio TX assertion failed");}
RadioTxQueue::Work work(uint32_t token,bool audio=false,uint8_t peer=1,uint64_t epoch=1){return {peer,token,epoch,audio,RadioTxQueue::Clock::now()+1s,{{static_cast<uint8_t>(token)}}};}
template<class F> void until(F test){const auto end=RadioTxQueue::Clock::now()+2s;while(!test()){if(RadioTxQueue::Clock::now()>end)throw std::runtime_error("Radio TX wait timed out");std::this_thread::sleep_for(1ms);}}
int main(){try{
    {
        SessionWake wake;
        WinEvent entered(true),finish(true);
        RadioTxQueue queue([&](std::span<const uint8_t>,std::stop_token,RadioTxQueue::Clock::time_point){
            entered.signal();
            return WaitForSingleObject(finish.get(),2000)==WAIT_OBJECT_0?0:-110;
        },&wake);
        require(queue.push(work(1)));
        require(WaitForSingleObject(entered.get(),1000)==WAIT_OBJECT_0);
        require(WaitForSingleObject(wake.event(),0)==WAIT_TIMEOUT);
        finish.signal();
        require(WaitForSingleObject(wake.event(),1000)==WAIT_OBJECT_0);
        const auto completed=queue.poll();
        require(completed.size()==1 && completed[0].status==0 && completed[0].token==1);
    }
    {
        SessionWake wake;
        WinEvent stop(true),allow_completion(true);
        RadioTxQueue queue([&](std::span<const uint8_t>,std::stop_token,RadioTxQueue::Clock::time_point){
            return WaitForSingleObject(allow_completion.get(),2000)==WAIT_OBJECT_0?0:-110;
        },&wake);
        // Model simultaneous RX/outbound publication and a real TX result on
        // their shared auto-reset event. A coalesced signal must leave no work.
        std::atomic_uint pending=0;
        auto produce=[&](unsigned bit){pending.fetch_or(bit);wake.notify();};
        std::jthread rx([&]{produce(1);}),outbound([&]{produce(2);});
        require(queue.push(work(1,true)));
        allow_completion.signal();
        rx.join();outbound.join();
        unsigned seen=0;size_t results=0;
        const HANDLE handles[]={stop.get(),wake.event()};
        while(seen!=3 || !results){
            require(WaitForMultipleObjects(2,handles,FALSE,1000)==WAIT_OBJECT_0+1);
            seen|=pending.exchange(0);results+=queue.poll().size();
        }
        // A producer can finish signaling just after that work was consumed.
        queue.stop();
        require(results==1 && queue.poll().empty());
        WaitForSingleObject(wake.event(),0);
        require(WaitForSingleObject(wake.event(),0)==WAIT_TIMEOUT);
        stop.signal();require(WaitForMultipleObjects(2,handles,FALSE,1000)==WAIT_OBJECT_0);
    }
    {
        std::mutex mutex;std::condition_variable changed;bool entered=false,release=false;std::vector<int> sent;
        RadioTxQueue queue([&](std::span<const uint8_t> data,std::stop_token,RadioTxQueue::Clock::time_point deadline){
            require((data[0]==2)==(deadline!=RadioTxQueue::Clock::time_point::max()));
            std::unique_lock lock(mutex);sent.push_back(data[0]);if(data[0]==1){entered=true;changed.notify_all();changed.wait(lock,[&]{return release;});}return 0;
        });
        queue.push(work(1));{std::unique_lock lock(mutex);require(changed.wait_for(lock,1s,[&]{return entered;}));}
        require(queue.poll().empty()); // An accepted request is not USB success.
        const auto before=RadioTxQueue::Clock::now();
        auto media=work(2,true);XONE_AUDIO_TELEMETRY(media.scheduled_at=before-10ms;)
        require(queue.push(std::move(media)));require(queue.push(work(3)));auto expired=work(4,true);expired.deadline=RadioTxQueue::Clock::now()-1ms;require(queue.push(std::move(expired)));
        require(RadioTxQueue::Clock::now()-before<100ms); // Slow USB cannot hold producers.
        {std::lock_guard lock(mutex);release=true;}changed.notify_all();
        std::vector<RadioTxQueue::Result> results;until([&]{auto r=queue.poll();results.insert(results.end(),r.begin(),r.end());return results.size()==4;});
        require((sent==std::vector<int>{1,3,2}));
        require(std::all_of(results.begin(),results.end(),[&](const auto &r){return r.finished>=before && r.finished<=RadioTxQueue::Clock::now();}));
        XONE_AUDIO_TELEMETRY(require(std::any_of(results.begin(),results.end(),[](const auto &r){return r.token==2 && r.start_lateness_us>=10000;}));)
        XONE_AUDIO_TELEMETRY(require(std::any_of(results.begin(),results.end(),[&](const auto &r){return r.token==2 && r.started>=before && r.started<=r.finished;}));)
        require(std::any_of(results.begin(),results.end(),[](const auto &r){return r.token==4 && r.status==-18;}));
        XONE_AUDIO_TELEMETRY(require(std::any_of(results.begin(),results.end(),[](const auto &r){return r.token==4 && r.started==RadioTxQueue::Clock::time_point{};}));)
    }
    {
        std::atomic_bool entered=false;
        RadioTxQueue queue([&](std::span<const uint8_t>,std::stop_token stop,RadioTxQueue::Clock::time_point){entered=true;while(!stop.stop_requested())std::this_thread::sleep_for(1ms);return -19;});
        queue.push(work(1,false,1,10));until([&]{return entered.load();});queue.push(work(2,true,1,10));
        queue.cancel(1,10);
        std::vector<RadioTxQueue::Result> result;until([&]{auto r=queue.poll();result.insert(result.end(),r.begin(),r.end());return result.size()==2;});
        require(std::all_of(result.begin(),result.end(),[](const auto &r){return r.status==-19 && r.epoch==10;}));
        const auto before=RadioTxQueue::Clock::now();queue.stop();require(RadioTxQueue::Clock::now()-before<500ms);
    }
    {
        std::atomic_bool entered=false;
        RadioTxQueue queue([&](std::span<const uint8_t>,std::stop_token stop,RadioTxQueue::Clock::time_point){entered=true;while(!stop.stop_requested())std::this_thread::sleep_for(1ms);return -19;});
        queue.push(work(1));until([&]{return entered.load();});
        for(unsigned n=0;n<4;++n)require(queue.push(work(2+n,true)));
        require(!queue.push(work(6,true)));
        for(unsigned n=0;n<255;++n)require(queue.push(work(7+n)));
        bool overflow=false;try{queue.push(work(300));}catch(const std::overflow_error &){overflow=true;}require(overflow);
        queue.stop();require(queue.poll().size()==260);
    }
    {
        std::atomic_uint entered=0;std::atomic_bool release=false;std::stop_source consumer;
        RadioTxQueue queue([&](std::span<const uint8_t>,std::stop_token stop,RadioTxQueue::Clock::time_point){++entered;while(!release && !stop.stop_requested())std::this_thread::sleep_for(1ms);return stop.stop_requested()?-19:0;});
        auto active=work(1);active.cancellation=consumer.get_token();queue.push(std::move(active));until([&]{return entered.load()==1;});
        auto waiting=work(2);waiting.cancellation=consumer.get_token();queue.push(std::move(waiting));consumer.request_stop();
        std::vector<RadioTxQueue::Result> results;until([&]{auto r=queue.poll();results.insert(results.end(),r.begin(),r.end());return results.size()==2;});
        require(entered==1 && std::all_of(results.begin(),results.end(),[](const auto &r){return r.status==-19;}));
    }
    {
        RadioTxQueue queue([](std::span<const uint8_t>,std::stop_token,RadioTxQueue::Clock::time_point){return UsbTransmitResult{-110,121,17};});
        queue.push(work(1));std::vector<RadioTxQueue::Result> result;until([&]{result=queue.poll();return !result.empty();});
        require(result[0].status==-110 && result[0].native_error==121 && result[0].transferred==17);
    }
#ifndef XONE_DISABLE_AUDIO_TRACE
    {
        auto layout=std::make_unique<AudioTraceLayout>();audio_trace_layout=layout.get();
        {
            AudioTraceWriter enqueue_observer;
            RadioTxQueue queue([](std::span<const uint8_t>,std::stop_token,RadioTxQueue::Clock::time_point){
                require(audio_usb_trace && audio_usb_trace->context.stream==55);audio_trace_usb_submit(17);return UsbTransmitResult{-110,121,17};});
            auto request=work(99,true);request.trace={55,7,3};request.scheduled_at=RadioTxQueue::Clock::now()-1ms;queue.push(std::move(request),&enqueue_observer);
            std::vector<RadioTxQueue::Result> result;until([&]{result=queue.poll();return !result.empty();});require(result[0].status==-110);
        }
        uint64_t enqueued=0,start=0,submit=0,finish=0;
        for(const auto &lane:layout->lane)for(uint64_t n=1;n<=lane.ring.published.load();++n){AudioTraceEvent e;require(lane.ring.read(n,e));
            require(e.stream==55 && e.generation==7 && e.import==3 && e.token==99);
            if(e.kind==uint64_t(AudioEvent::tx_enqueued))enqueued=e.at_ns;
            if(e.kind==uint64_t(AudioEvent::tx_start)){start=e.at_ns;require(e.time_a<start && e.time_b>start);}
            if(e.kind==uint64_t(AudioEvent::usb_submit)){submit=e.at_ns;require(e.count==17);}
            if(e.kind==uint64_t(AudioEvent::usb_result)){finish=e.at_ns;require(e.status==-110 && e.error==121 && e.transferred==17);}
        }
        require(enqueued && enqueued<=start && start<=submit && submit<=finish);audio_trace_layout=nullptr;
    }
#endif
    std::cout<<"PASS bounded asynchronous radio TX: real completions, control priority, expiry, cancellation, backpressure, native error and shutdown\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
