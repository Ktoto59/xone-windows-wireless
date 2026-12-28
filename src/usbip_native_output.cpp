// SPDX-License-Identifier: GPL-2.0-or-later
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <avrt.h>
#include "usbip_native_output.hpp"
#include "usbip_native_core.hpp"
#include "latest_snapshot.hpp"
#include "appliance_config.hpp"
#include "diagnostic_log.hpp"
#include "control_media_queue.hpp"
#include "usbip_client_progress.hpp"
#include "session_wake.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>
#include <atomic>
namespace xone {
namespace {
struct Client {
    SOCKET socket=INVALID_SOCKET;WSAEVENT event=WSA_INVALID_EVENT;
    UsbipClientProgress progress;
    Bytes input,output;
    size_t consumed=0,sent=0;
    unsigned phase=0;
    bool dead=false,parse_pending=false,write_blocked=false;
    XONE_AUDIO_TELEMETRY(
        std::optional<usbip::Core::Clock::time_point> reply_queued;
        uint64_t max_reply_flush_us=0;
    )
    usbip::Core::Clock::time_point last=usbip::Core::Clock::now();
    explicit Client(SOCKET s):socket(s){
        event=WSACreateEvent();
        if(event==WSA_INVALID_EVENT || WSAEventSelect(socket,event,FD_READ|FD_WRITE|FD_CLOSE)){if(event!=WSA_INVALID_EVENT)WSACloseEvent(event);closesocket(socket);socket=INVALID_SOCKET;throw usbip::Error("Cannot register USB client");}
        BOOL nodelay=TRUE;setsockopt(socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char *>(&nodelay),sizeof(nodelay));
    }
    ~Client(){closesocket(socket);WSACloseEvent(event);}
    std::span<const uint8_t> unread()const{return std::span<const uint8_t>(input).subspan(consumed);}
    void consume(size_t bytes){
        consumed+=bytes;
        if(consumed==input.size()){input.clear();consumed=0;}
    }
    bool can_flush()const{return !dead && !write_blocked && sent<output.size();}
    void send(Bytes bytes){
        constexpr size_t limit=4*1024*1024;
        if(output.size()-sent+bytes.size()>limit)throw usbip::Error("USB response queue overflow");
        if(sent && output.size()+bytes.size()>limit){output.erase(output.begin(),output.begin()+sent);sent=0;}
        if(output.empty())output.swap(bytes);
        else output.insert(output.end(),bytes.begin(),bytes.end());
        if(sent<output.size()){const auto now=usbip::Core::Clock::now();XONE_AUDIO_TELEMETRY(if(!reply_queued)reply_queued=now;)progress.queued(now);}
    }
    void flush(){
        if(write_blocked)return;
        if(sent<output.size()){
            constexpr size_t send_budget=32*1024;
            const auto length=std::min(send_budget,output.size()-sent);
            const auto n=::send(socket,reinterpret_cast<const char *>(output.data()+sent),static_cast<int>(length),0);
            if(n==SOCKET_ERROR){if(WSAGetLastError()==WSAEWOULDBLOCK){write_blocked=true;return;}dead=true;return;}
            if(!n){dead=true;return;}
            sent+=static_cast<size_t>(n);
            progress.sent(usbip::Core::Clock::now(),sent<output.size());
            if(sent<output.size())return;
        }
        XONE_AUDIO_TELEMETRY(if(reply_queued){max_reply_flush_us=std::max(max_reply_flush_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(usbip::Core::Clock::now()-*reply_queued).count()));reply_queued.reset();})
        output.clear();sent=0;if(phase==3)dead=true;
    }
    void read(){
        std::array<uint8_t,32768> bytes;
        {const auto n=recv(socket,reinterpret_cast<char *>(bytes.data()),static_cast<int>(bytes.size()),0);
            if(n==SOCKET_ERROR){if(WSAGetLastError()==WSAEWOULDBLOCK)return;dead=true;return;}if(!n){dead=true;return;}
            constexpr size_t limit=131072;
            if(unread().size()+static_cast<size_t>(n)>limit)throw usbip::Error("USB request queue overflow");
            if(consumed && input.size()+static_cast<size_t>(n)>limit){input.erase(input.begin(),input.begin()+consumed);consumed=0;}
            input.insert(input.end(),bytes.begin(),bytes.begin()+n);last=usbip::Core::Clock::now();
        }
    }
};
Bytes import_header(bool ok){return {1,17,0,3,0,0,0,static_cast<uint8_t>(ok?0:1)};}
}
struct NativeUsbOutput::Impl {
    struct Message {
        uint8_t kind,wcid;uint32_t token=0;int status=0;Bytes data;
        usbip::Core::Clock::time_point arrived;
        XONE_AUDIO_TELEMETRY(usbip::Core::Clock::time_point session_routing{},enqueued{};)
    };
    Bytes mac;usbip::Profile profile;usbip::Core core;bool audio,automatic,diagnostics;uint16_t product;uint8_t bound_wcid=0;
    SOCKET listener=INVALID_SOCKET;WSAEVENT accept_event=WSA_INVALID_EVENT;
    HANDLE wake=nullptr,timer=nullptr;std::thread thread;std::mutex mutex;
    bool stopping=false;std::string error;ControlMediaQueue<Message> inbox{4096,4,4};std::vector<RawGipTransmit> tx;
    XONE_AUDIO_TELEMETRY(
        uint64_t reported_mailbox_drops=0;
        usbip::Core::Clock::time_point mailbox_reported_at{};
        std::atomic_uint64_t mailbox_dropped=0;
    )
    std::string last_usb_error;uint64_t usb_closed=0;
    std::vector<std::unique_ptr<Client>> clients;Client *imported=nullptr;
    std::unique_ptr<LatestSnapshot> status_writer;NativeUsbOutput::StateSink state_sink;
    SessionWake *session_wake;
    usbip::Core::Clock::time_point last_status{};bool mmcss=false,mmcss_requested=false,peer_error=false;DWORD mmcss_error=0;
    DWORD worker_tid=0;
    XONE_AUDIO_TELEMETRY(
    SchedulingDelay session_to_mailbox,mailbox_to_dispatch;
    uint64_t worker_iterations=0,max_mailbox_delay_us=0,max_radio_batch_us=0,max_socket_dispatch_us=0;
    uint64_t timer_wakes=0,timer_late_1ms=0,timer_late_8ms=0,max_timer_lateness_us=0,max_tx_completion_dispatch_us=0;
    )
    std::atomic_uint64_t address_revision=0;
    std::atomic_bool streaming_audio=false;
    uint64_t association_id=0,snapshot_sequence=0;
    std::optional<std::tuple<bool,uint8_t,uint64_t,bool,uint64_t,bool,uint64_t,std::string,bool>> published_life;
    Impl(uint16_t port,Bytes address,uint16_t pid,bool with_audio,const std::wstring &status,bool auto_select,bool trace,NativeUsbOutput::StateSink sink,SessionWake *session_signal):mac(std::move(address)),profile(usbip::profile(pid,with_audio)),core(profile,with_audio),audio(with_audio),automatic(auto_select),diagnostics(trace),product(pid),session_wake(session_signal){
        state_sink=std::move(sink);
        if(mac.size()!=6 || port<1024)throw usbip::Error("Invalid native USB route");
        static std::atomic_uint64_t epochs{GetTickCount64()*1000};association_id=++epochs;
        if(automatic){char prefix[16]{};std::snprintf(prefix,sizeof(prefix),"XONE%04X",pid);profile.virtual_serial=prefix;constexpr char digits[]="0123456789ABCDEF";for(auto b:mac){profile.virtual_serial+=digits[b>>4];profile.virtual_serial+=digits[b&15];}}
        WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw usbip::Error("Cannot initialize sockets");
        try{
            wake=CreateEventW(nullptr,TRUE,FALSE,nullptr);timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
            accept_event=WSACreateEvent();listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            if(!wake || !timer || accept_event==WSA_INVALID_EVENT || listener==INVALID_SOCKET)throw usbip::Error("Cannot create native USB server");
            BOOL exclusive=TRUE;if(setsockopt(listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char *>(&exclusive),sizeof(exclusive)))throw usbip::Error("Cannot reserve local USB port");
            sockaddr_in local{};local.sin_family=AF_INET;local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);local.sin_port=htons(port);
            if(bind(listener,reinterpret_cast<sockaddr *>(&local),sizeof(local)) || listen(listener,16) || WSAEventSelect(listener,accept_event,FD_ACCEPT|FD_CLOSE))throw usbip::Error("Cannot bind local USB port");
            if(!status.empty()){
#ifdef XONE_DISABLE_DIAGNOSTICS
                throw usbip::Error("Use memory status with this build");
#else
                const auto path=std::filesystem::path(status),temporary=std::filesystem::path(status+L".tmp");
                status_writer=std::make_unique<LatestSnapshot>([path,temporary](const std::string &text){
                    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
                    {std::ofstream out(temporary,std::ios::binary|std::ios::trunc);if(!out || !out.write(text.data(),static_cast<std::streamsize>(text.size()))){XONE_DIAGNOSTIC("status_write_failed",{},true);return;}}
                    for(unsigned attempt=0;attempt<20;++attempt){if(MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))return;std::this_thread::sleep_for(std::chrono::milliseconds(10));}
                    XONE_DIAGNOSTIC("status_replace_failed",{},true);
                });
#endif
            }
            thread=std::thread([this]{run();});
        }catch(...){release();throw;}
    }
    ~Impl(){ {std::lock_guard lock(mutex);stopping=true;}SetEvent(wake);if(thread.joinable())thread.join();clients.clear();release(); }
    void release(){if(listener!=INVALID_SOCKET)closesocket(listener);if(accept_event!=WSA_INVALID_EVENT)WSACloseEvent(accept_event);if(timer)CloseHandle(timer);if(wake)CloseHandle(wake);WSACleanup();}
#if XONE_ENABLE_AUDIO_TELEMETRY
    void report_mailbox_drops(size_t high_water){
        const auto total=mailbox_dropped.load();const auto now=usbip::Core::Clock::now();
        if(total!=reported_mailbox_drops && now-mailbox_reported_at>=std::chrono::seconds(1)){
            XONE_DIAGNOSTIC("mailbox_audio_dropped",{{"association",association_id},{"count",total-reported_mailbox_drops},{"total",total},{"control_high_water",high_water}},true);
            reported_mailbox_drops=total;mailbox_reported_at=now;
        }
    }
#endif
    void post(Message m){
        std::unique_lock lock(mutex);
        if(m.kind==1 || m.kind==3){tx.clear();inbox.discard_media([](const auto &){return true;});}
        const auto media=m.kind==4;const auto wcid=m.wcid;const auto arrived=m.arrived;
        XONE_AUDIO_TELEMETRY(if(m.session_routing!=usbip::Core::Clock::time_point{})m.enqueued=usbip::Core::Clock::now();)
        try{inbox.push(std::move(m),media,wcid,arrived);}
        catch(const std::overflow_error &){
            const auto queued=inbox.reliable_size();lock.unlock();
            XONE_DIAGNOSTIC("control_mailbox_overflow",{{"association",association_id},{"queued",queued}},true);throw;
        }
        XONE_AUDIO_TELEMETRY(mailbox_dropped=inbox.dropped_media();)
        SetEvent(wake);
    }
    void publish(bool connected=true){
        if(!status_writer && !state_sink)return;const auto &s=core.stats();const auto now=usbip::Core::Clock::now();
        // On teardown clients live until the worker has exited. The final
        // snapshot must not advertise a usable import during this interval.
        const bool live_import=connected && imported!=nullptr;
        const auto current_life=std::tuple{connected,s.wcid,s.generation,peer_error,address_revision.load(),live_import,usb_closed,last_usb_error,s.recovery_required};
        if(published_life==current_life && now-last_status<std::chrono::seconds(2))return;
        Json worker={{"ThreadId",worker_tid},{"RequestedTask",mmcss_requested?Json("Pro Audio"):Json(nullptr)},
            {"RequestedPriority",nullptr},{"Registered",mmcss},{"RegistrationError",mmcss_error},{"PrioritySet",nullptr},
            {"ActiveAtStartup",mmcss}};
        XONE_AUDIO_TELEMETRY(
            const auto cpu_100ns=thread_cpu_100ns(GetCurrentThread());
            worker["Cpu100ns"]=cpu_100ns?Json(*cpu_100ns):Json(nullptr);
            worker["Iterations"]=worker_iterations;
            const auto &init=core.initialization();const auto progress=core.progress();
        )
        std::ostringstream json;json<<std::boolalpha<<"{\"Pid\":"<<product<<",\"Connector\":\""<<device_connector(product).name<<"\",\"UsbImported\":"<<live_import<<",\"VirtualSerial\":\""<<profile.virtual_serial<<"\",\"AssociationId\":"<<association_id<<",\"RadioConnected\":"<<connected<<",\"Ready\":"<<(connected && core.ready())<<",\"Wcid\":"<<unsigned(s.wcid)<<",\"Generation\":"<<(association_id*100+s.generation)
            <<",\"Backend\":\"cpp\",\"PeerProtocolError\":"<<peer_error<<",\"Mac\":\"";
        {std::lock_guard lock(mutex);constexpr char hex[]="0123456789abcdef";for(auto b:mac)json<<hex[b>>4]<<hex[b&15];}
        json<<"\",\"UsbClosed\":"<<usb_closed<<",\"LastUsbError\":"<<Json(last_usb_error).dump();
        XONE_AUDIO_TELEMETRY(json<<",\"PowerCommands\":"<<s.power_commands<<",\"LastPower\":\""<<s.last_power<<"\",\"UsbModeSwitchSuppressed\":"<<s.mode_suppressed;)
        json<<",\"RadioPid\":"<<GetCurrentProcessId()<<",\"SnapshotSequence\":"<<++snapshot_sequence<<",\"PublishedTickMs\":"<<GetTickCount64();
        XONE_AUDIO_TELEMETRY(json<<",\"UsbPending\":{\"InterruptIn\":"<<progress.interrupt_in<<",\"ControlOut\":"<<progress.control_out
            <<",\"Capture\":"<<progress.capture<<",\"Render\":"<<progress.render
            <<",\"ResponseBytes\":"<<(imported?imported->output.size()-imported->sent:0)
            <<",\"PartialRequestBytes\":"<<(imported?imported->unread().size():0)<<'}';)
        json<<",\"RecoveryRequired\":"<<s.recovery_required<<",\"RadioAssociated\":"<<(connected && core.associated())<<",\"UsbImports\":"<<s.usb_imports
            <<",\"Mmcss\":"<<mmcss<<",\"MmcssRequested\":"<<mmcss_requested<<",\"MmcssError\":"<<mmcss_error
            <<",\"AudioWorker\":"<<worker.dump()<<",\"AudioBridge\":"<<audio<<",\"AudioLayoutSupported\":"<<s.layout
            <<",\"AudioTelemetryEnabled\":"<<bool(XONE_ENABLE_AUDIO_TELEMETRY)
            <<",\"MalformedAudioPackets\":"<<s.malformed_audio<<",\"AudioResyncs\":"<<s.audio_resyncs;
        XONE_AUDIO_TELEMETRY(
        json<<",\"MailboxDroppedAudio\":"<<mailbox_dropped.load()
            <<",\"AnnounceReplays\":"<<s.announce_replays<<",\"CaptureWithoutUsb\":"<<s.capture_without_usb
            <<",\"WorkerCpu100ns\":"<<cpu_100ns.value_or(0)<<",\"WorkerIterations\":"<<worker_iterations<<",\"MaxMailboxDelayUs\":"<<max_mailbox_delay_us<<",\"MaxRadioBatchUs\":"<<max_radio_batch_us<<",\"MaxSocketDispatchUs\":"<<max_socket_dispatch_us
            <<",\"UsbInitialization\":{\"Configurations\":"<<init.configurations<<",\"Interfaces\":"<<init.interfaces<<",\"InterruptIn\":"<<init.irq_in<<",\"InterruptOut\":"<<init.irq_out<<",\"InterruptDelivered\":"<<init.irq_delivered<<",\"Capture\":"<<init.capture<<",\"Render\":"<<init.render<<",\"GipCommands\":"<<init.commands<<'}';
        if(diagnostics || state_sink){
        const Json delays={{"SessionToCoreMailbox",session_to_mailbox.json()},{"CoreMailboxToDispatch",mailbox_to_dispatch.json()},
            {"RenderSubmitGap",s.render_submit_gap.json()},{"RenderRefillLate",s.render_refill_late.json()}};
        json<<",\"SchedulingDelays\":"<<delays.dump()
            <<",\"RenderBlockedByTx\":"<<s.render_tx_block.json().dump()<<",\"RenderWaitingForRxClock\":"<<s.render_clock_block.json().dump()
            <<",\"RxPackets\":"<<s.rx<<",\"TxPackets\":"<<s.tx
            <<",\"AudioRxPackets\":"<<s.audio_rx<<",\"AudioTxPackets\":"<<s.audio_tx<<",\"UsbAudioInCompletions\":"<<s.capture_slots<<",\"CaptureDroppedFrames\":"<<s.dropped
            <<",\"CaptureQueueHighWater\":"<<s.capture_high_water<<",\"RenderExpiredRequests\":"<<s.render_expired<<",\"CaptureConcealedFrames\":"<<s.concealed
            <<",\"RenderDroppedFrames\":"<<s.render_dropped_frames<<",\"RenderPredictedPackets\":"<<s.render_predicted<<",\"RenderRephases\":"<<s.render_rephased
            <<",\"RenderQueueHighWater\":"<<s.render_high_water<<",\"RenderPendingHighWater\":"<<s.render_pending_high_water<<",\"RenderPeriodNs\":"<<core.render_period().count()<<",\"MaxRadioAudioGapUs\":"<<s.max_radio_gap_us
            <<",\"RenderExpiredBeforeTx\":"<<s.render_expired_before_tx<<",\"RenderTxExpired\":"<<s.render_tx_expired<<",\"RenderTxFailed\":"<<s.render_tx_failed<<",\"RenderPcmExpiredFrames\":"<<s.render_pcm_expired
            <<",\"MaxRenderLatenessUs\":"<<s.max_render_lateness_us<<",\"MaxRenderPcmAgeUs\":"<<s.max_render_pcm_age_us<<",\"RenderSuccessAfterDeadline\":"<<s.render_success_after_deadline
            <<",\"RenderPcmReceivedFrames\":"<<s.pcm_received<<",\"RenderPcmEnqueuedFrames\":"<<s.pcm_enqueued<<",\"RenderPcmCompletedFrames\":"<<s.pcm_completed
            <<",\"RenderPcmDiscardedFrames\":"<<s.pcm_discarded<<",\"RenderPcmCancelledFrames\":"<<s.pcm_cancelled<<",\"RenderPcmUncertainFrames\":"<<s.pcm_uncertain<<",\"RenderPcmPendingFrames\":"<<s.pcm_pending
            <<",\"RenderPcmLastEnqueuedId\":"<<s.pcm_last_enqueued<<",\"RenderPcmGapFrames\":"<<s.pcm_gap_frames<<",\"RenderPcmOrderErrors\":"<<s.pcm_order_errors<<",\"RenderSendGapBuckets\":"<<Json(s.render_send_gaps).dump()
            <<",\"TimerWakes\":"<<timer_wakes<<",\"TimerLate1ms\":"<<timer_late_1ms<<",\"TimerLate8ms\":"<<timer_late_8ms<<",\"MaxTimerLatenessUs\":"<<max_timer_lateness_us
            <<",\"MaxTxCompletionDispatchUs\":"<<max_tx_completion_dispatch_us<<",\"MaxUsbReplyFlushUs\":"<<(imported?imported->max_reply_flush_us:0)
            <<",\"StaleAudioEvents\":"<<s.stale_audio;
        }
        )
        json<<'}';
        if(state_sink && !state_sink(json.str(),published_life!=current_life))return;
        if constexpr(runtime_logging)if(status_writer)status_writer->publish(json.str());
        published_life=current_life;last_status=now;
    }
    void parse(Client &c){
        constexpr unsigned request_budget=32;
        c.parse_pending=false;
        for(unsigned n=0;n<request_budget;++n){
            const auto input=c.unread();
            if(c.phase==0){
                if(input.size()<8)return;
                if(input[0]!=1 || input[1]!=17 || input[2]!=128 || std::any_of(input.begin()+4,input.begin()+8,[](uint8_t b){return b!=0;}))throw usbip::Error("Invalid USB/IP handshake");
                const auto operation=input[3];c.consume(8);
                if(operation==5){c.send(profile.device_list());c.phase=3;return;}
                if(operation!=3)throw usbip::Error("Unsupported USB/IP operation");c.phase=1;
            }else if(c.phase==1){
                if(input.size()<32)return;const std::array<uint8_t,32> bus{'1','-','1'};
                const bool ok=core.associated() && !imported && std::equal(bus.begin(),bus.end(),input.begin());c.consume(32);c.send(import_header(ok));
                if(!ok){c.phase=3;return;}core.imported();imported=&c;c.phase=2;c.send(profile.metadata());
                XONE_DIAGNOSTIC("usb_imported",{{"association",association_id},{"wcid",core.stats().wcid},{"generation",core.stats().generation}});
            }else if(c.phase==2){
                auto parsed=usbip::request(input);if(!parsed)return;
                c.consume(parsed->second);core.submit(std::move(parsed->first));
            }else return;
        }
        c.parse_pending=!c.unread().empty();
    }
    void client_error(Client &c,const usbip::Error &e){
        last_usb_error=e.what();
        XONE_DIAGNOSTIC("usb_client_error",{{"association",association_id},{"error",last_usb_error}},true);
        c.dead=true;
    }
    void service(){
        streaming_audio=audio && core.ready() && core.stats().layout;
        if(imported && !imported->dead){for(auto &reply:core.replies())imported->send(std::move(reply));}else core.replies();
        auto requests=core.outbound();
#if defined(XONE_TEST_NATIVE_EXPIRY) && !defined(NDEBUG)
        // The dedicated loopback probe stalls after Core admission, before the
        // TX lock. No further input should be required to complete this URB.
        for(const auto &r:requests)if(r.audio)
            std::this_thread::sleep_until(r.media_deadline+std::chrono::milliseconds(1));
#endif
        std::vector<RawGipTransmit> expired;
        bool notify=false;
        {std::unique_lock lock(mutex);
            const bool reset_pending=core.stats().recovery_required || inbox.any_reliable([](const auto &m){return m.kind==1 || m.kind==3;});
            if(reset_pending)tx.clear();
            if(!reset_pending){
                const bool was_empty=tx.empty();
                size_t render=static_cast<size_t>(std::count_if(tx.begin(),tx.end(),[](const auto &r){return r.audio;})),control=tx.size()-render;
                for(auto &request:requests){
                    if(request.audio){
                        if(render>=4 || usbip::Core::Clock::now()>request.media_deadline){expired.push_back(std::move(request));continue;}
                        ++render;
                    }else if(control++>=128){
                        lock.unlock();
                        XONE_DIAGNOSTIC("control_tx_queue_overflow",{{"association",association_id}},true);throw usbip::Error("Native radio control TX queue overflow");
                    }
                    tx.push_back(std::move(request));
                }
                notify=was_empty && !tx.empty();
            }
        }
        if(notify && session_wake)session_wake->notify();
        for(const auto &request:expired){core.note_native_rejection(request.token);core.complete(request.wcid,request.token,-18);}
        // complete() can queue both replies and new work after the drains
        // above. Run another pass even if there is no new RX or socket event.
        if(!expired.empty())SetEvent(wake);
        const auto now=usbip::Core::Clock::now();
        // A live USB interrupt URB may wait indefinitely on an idle device.
        // Limit only incomplete imports; TCP close and RF generation own lifetime.
        for(auto &c:clients){if(c->phase!=2 && now-c->last>std::chrono::seconds(5))c->dead=true;if(c->progress.stalled(now)){c->dead=true;last_usb_error="USB response write stalled";}if(c->phase==2 && !c->unread().empty() && now-c->last>std::chrono::seconds(15)){c->dead=true;last_usb_error="Incomplete USB request timed out";}if(!c->dead)c->flush();}
        std::erase_if(clients,[&](const auto &c){if(!c->dead)return false;if(c.get()==imported){++usb_closed;XONE_DIAGNOSTIC("usb_import_closed",{{"association",association_id},{"wcid",core.stats().wcid},{"count",usb_closed}},core.associated());core.detached();imported=nullptr;std::lock_guard lock(mutex);tx.clear();}return true;});
        publish();
    }
    void run(){
        worker_tid=GetCurrentThreadId();
        wchar_t setting[2]{};const auto setting_length=GetEnvironmentVariableW(L"XONE_USB_MMCSS",setting,2);
        mmcss_requested=audio && !(setting_length==1 && setting[0]==L'0');
        DWORD task_index=0;HANDLE scheduling=mmcss_requested?AvSetMmThreadCharacteristicsW(L"Pro Audio",&task_index):nullptr;
        mmcss=scheduling!=nullptr;if(mmcss_requested && !mmcss)mmcss_error=GetLastError();
        XONE_DIAGNOSTIC("usb_worker_scheduling",{{"association",association_id},{"mmcss_requested",mmcss_requested},{"mmcss",mmcss},{"error",mmcss_error},{"thread_priority",GetThreadPriority(GetCurrentThread())}});
        try{
            publish();
            std::vector<Message> events;
            events.reserve(decltype(inbox)::batch_size);
            for(;;){
                XONE_AUDIO_TELEMETRY(++worker_iterations;const auto batch_started=usbip::Core::Clock::now();)
                events.clear();
                XONE_AUDIO_TELEMETRY(size_t high_water;)
                {
                    std::lock_guard lock(mutex);
                    if(stopping)break;
                    inbox.drain_into(events);
                    XONE_AUDIO_TELEMETRY(mailbox_dropped=inbox.dropped_media();high_water=inbox.reliable_high_water();)
                    if(inbox.empty())ResetEvent(wake);
                }
                XONE_AUDIO_TELEMETRY(report_mailbox_drops(high_water);)
                for(const auto &m:events){
                    XONE_AUDIO_TELEMETRY(max_mailbox_delay_us=std::max(max_mailbox_delay_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(usbip::Core::Clock::now()-m.arrived).count()));)
                    if(m.kind==1 || m.kind==3){std::lock_guard lock(mutex);tx.clear();}
                    if(m.kind==1 || m.kind==3)for(auto &client:clients)client->dead=true;
                    try{
                        if(m.kind==17){
                            const auto dispatch=usbip::Core::Clock::now();
                            XONE_AUDIO_TELEMETRY(
                            session_to_mailbox.observe(m.session_routing,m.enqueued);
                            mailbox_to_dispatch.observe(m.enqueued,dispatch);
                            max_tx_completion_dispatch_us=std::max(max_tx_completion_dispatch_us,
                                static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(dispatch-m.arrived).count()));
                            )
                            core.complete(m.wcid,m.token,m.status,dispatch);
                        }else core.radio(m.kind,m.wcid,m.data,usbip::Core::Clock::now(),m.arrived);
                        if(m.kind==1)peer_error=false;
                    }catch(const usbip::Error &e){
                        XONE_DIAGNOSTIC("peer_protocol_error",{{"association",association_id},{"wcid",m.wcid},{"error",e.what()}},true);
                        peer_error=true;core.radio(3,core.stats().wcid,{});
                        {std::lock_guard lock(mutex);tx.clear();}
                        // Report through poll/router to the RF session. Keeping
                        // a reset core behind a live association cannot recover.
                        throw;
                    }
                }
                if(imported && !imported->dead && imported->parse_pending){
                    try{parse(*imported);}catch(const usbip::Error &e){client_error(*imported,e);}
                }
                core.tick();service();
                XONE_AUDIO_TELEMETRY(max_radio_batch_us=std::max(max_radio_batch_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(usbip::Core::Clock::now()-batch_started).count()));)
                auto deadline=usbip::Core::Clock::now()+std::chrono::seconds(2);if(const auto needed=core.wake_at())deadline=std::min(deadline,*needed);
                const auto delay=std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-usbip::Core::Clock::now()).count();LARGE_INTEGER due;due.QuadPart=-std::max(int64_t(1),static_cast<int64_t>(delay/100));
                if(!SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE))throw usbip::Error("Cannot schedule native USB timer");
                std::array<HANDLE,19> handles{timer,accept_event};DWORD count=2;
                bool socket_work=false;
                for(const auto &c:clients){
                    handles[count++]=c->event;
                    socket_work|=c->parse_pending || c->can_flush();
                }
                // The mailbox was already serviced this pass. Poll socket
                // events before its next batch, including during backlogs.
                handles[count++]=wake;
                const auto ready=WaitForMultipleObjects(count,handles.data(),FALSE,socket_work?0:INFINITE);
                if(ready==WAIT_TIMEOUT)continue;
                if(ready>=WAIT_OBJECT_0+count)throw usbip::Error("Native USB wait failed");
                const auto index=ready-WAIT_OBJECT_0;
                XONE_AUDIO_TELEMETRY(
                if(index==0){
                    ++timer_wakes;const auto late=std::max(int64_t(0),std::chrono::duration_cast<std::chrono::microseconds>(usbip::Core::Clock::now()-deadline).count());
                    max_timer_lateness_us=std::max(max_timer_lateness_us,static_cast<uint64_t>(late));
                    if(late>=1000)++timer_late_1ms;if(late>=8000)++timer_late_8ms;
                }
                )
                if(index==1){
                    WSANETWORKEVENTS flags{};if(WSAEnumNetworkEvents(listener,accept_event,&flags))throw usbip::Error("Native USB listener failed");
                    auto s=accept(listener,nullptr,nullptr);
                    if(s==INVALID_SOCKET){if(WSAGetLastError()!=WSAEWOULDBLOCK)throw usbip::Error("USB accept failed");}
                    else if(clients.size()>=16)closesocket(s);
                    else clients.push_back(std::make_unique<Client>(s));
                }else if(index>=2 && index+1<count){
                    XONE_AUDIO_TELEMETRY(const auto dispatch_started=usbip::Core::Clock::now();)
                    auto &c=*clients[index-2];WSANETWORKEVENTS flags{};
                    try{if(WSAEnumNetworkEvents(c.socket,c.event,&flags))throw usbip::Error("USB socket failed");
                        if(flags.lNetworkEvents&FD_READ){c.read();if(!c.dead)parse(c);}
                        if(flags.lNetworkEvents&FD_WRITE)c.write_blocked=false;
                        if(flags.lNetworkEvents&FD_CLOSE)c.dead=true;
                    }catch(const usbip::Error &e){client_error(c,e);}
                    XONE_AUDIO_TELEMETRY(max_socket_dispatch_us=std::max(max_socket_dispatch_us,static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(usbip::Core::Clock::now()-dispatch_started).count()));)
                }
            }
        }catch(const std::exception &e){
            {std::lock_guard lock(mutex);error=e.what();}
            if(session_wake)session_wake->notify();
            XONE_DIAGNOSTIC("usb_worker_failed",{{"association",association_id},{"error",e.what()}},true);
        }
        XONE_AUDIO_TELEMETRY(core.end_scheduling_observation(usbip::Core::Clock::now());)
        publish(false);if(scheduling)AvRevertMmThreadCharacteristics(scheduling);
    }
};
NativeUsbOutput::NativeUsbOutput(uint16_t port,Bytes mac,uint16_t pid,bool audio,std::wstring status,bool automatic,bool diagnostics,StateSink sink,SessionWake *session_wake):impl_(std::make_unique<Impl>(port,std::move(mac),pid,audio,status,automatic,diagnostics,std::move(sink),session_wake)){}
NativeUsbOutput::~NativeUsbOutput()=default;
bool NativeUsbOutput::target(std::span<const uint8_t> mac)const{std::lock_guard lock(impl_->mutex);return std::equal(mac.begin(),mac.end(),impl_->mac.begin(),impl_->mac.end());}
bool NativeUsbOutput::automatic()const{return impl_->automatic;}
bool NativeUsbOutput::audio_active()const{return impl_->streaming_audio.load();}
bool NativeUsbOutput::claim(std::span<const uint8_t> mac,uint16_t vendor,uint16_t product){
    if(!impl_->automatic || vendor!=0x045e || usb_model(product)!=impl_->product || mac.size()!=6)return false;
    std::lock_guard lock(impl_->mutex);if(impl_->bound_wcid)return false;impl_->mac.assign(mac.begin(),mac.end());++impl_->address_revision;return true;
}
void NativeUsbOutput::event(uint8_t kind,uint8_t wcid,std::span<const uint8_t> data){
    event_at(kind,wcid,data,usbip::Core::Clock::now());
}
void NativeUsbOutput::event_at(uint8_t kind,uint8_t wcid,std::span<const uint8_t> data,Time arrived){
    {std::lock_guard lock(impl_->mutex);if(kind==1)impl_->bound_wcid=wcid;else if(kind==3)impl_->bound_wcid=0;}
    impl_->post({kind,wcid,0,0,{data.begin(),data.end()},arrived});
}
std::vector<RawGipTransmit> NativeUsbOutput::poll(){
    std::vector<RawGipTransmit> out;
    XONE_AUDIO_TELEMETRY(Time polled;)
    {
        std::lock_guard lock(impl_->mutex);
        if(!impl_->error.empty())throw usbip::Error(impl_->error);
        if(impl_->tx.empty())return out;
        out.swap(impl_->tx);
        XONE_AUDIO_TELEMETRY(polled=Time::clock::now();)
    }
    XONE_AUDIO_TELEMETRY(for(auto &request:out)if(request.audio)request.session_polled=polled;)
    return out;
}
void NativeUsbOutput::complete(uint8_t wcid,uint32_t token,int status){complete_at(wcid,token,status,{usbip::Core::Clock::now()});}
void NativeUsbOutput::complete_at(uint8_t wcid,uint32_t token,int status,RawGipCompletionTiming timing){
    impl_->post({17,wcid,token,status,{},timing.finished XONE_AUDIO_TELEMETRY(,timing.session_routing)});
}
}
