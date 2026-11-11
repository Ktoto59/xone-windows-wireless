// SPDX-License-Identifier: GPL-2.0-or-later
// Observer process only: JSON, allocations and stdout never run on audio workers.
#include "audio_trace_ipc.hpp"
#include "audio_trace_analysis.hpp"
#include <iostream>
#include <vector>
#include <algorithm>
using namespace xone;
int wmain(int argc,wchar_t **argv){try{
    SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
    std::filesystem::path root;uint64_t marker_qpc=0;unsigned before=5,after=3;
    for(int i=1;i<argc;i+=2){if(i+1>=argc)throw std::runtime_error("Missing argument value");
        const std::wstring key=argv[i];
        if(key==L"--root")root=argv[i+1];else if(key==L"--marker-qpc")marker_qpc=std::stoull(argv[i+1]);
        else if(key==L"--before")before=static_cast<unsigned>(std::stoul(argv[i+1]));
        else if(key==L"--after")after=static_cast<unsigned>(std::stoul(argv[i+1]));else throw std::runtime_error("Unknown argument");
    }
    if(root.empty() || before>8 || after>5)throw std::runtime_error("Use --root PATH --before 0..8 --after 0..5");
    AudioTraceMapping mapping(root,false);const auto &layout=*mapping.get();
    LARGE_INTEGER counter,frequency;FILETIME utc;
    const auto steady_before=audio_trace_ns(std::chrono::steady_clock::now());QueryPerformanceCounter(&counter);
    const auto steady_after=audio_trace_ns(std::chrono::steady_clock::now());QueryPerformanceFrequency(&frequency);GetSystemTimePreciseAsFileTime(&utc);
    if(!marker_qpc)marker_qpc=static_cast<uint64_t>(counter.QuadPart);
    const auto delta=static_cast<int64_t>(marker_qpc)-counter.QuadPart;
    if(delta/frequency.QuadPart>3600 || delta/frequency.QuadPart<-3600)throw std::runtime_error("Marker is outside the one-hour QPC clock window");
    const auto marker_ns=static_cast<int64_t>(steady_before+(steady_after-steady_before)/2)+
        static_cast<int64_t>(static_cast<long double>(delta)*1000000000.0L/frequency.QuadPart);
    if(marker_ns<0 || uint64_t(marker_ns)<uint64_t(before)*1000000000)throw std::runtime_error("Marker precedes monotonic clock origin");
    const auto from=uint64_t(marker_ns)-uint64_t(before)*1000000000,to=uint64_t(marker_ns)+uint64_t(after)*1000000000;
    HANDLE process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,static_cast<DWORD>(layout.process));
    FILETIME created{},exited{},kernel{},user{};
    const bool alive=process && WaitForSingleObject(process,0)==WAIT_TIMEOUT && GetProcessTimes(process,&created,&exited,&kernel,&user) &&
        ((uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime)==layout.session;
    if(process)CloseHandle(process);
    struct Row {uint64_t lane,sequence;AudioTraceEvent event;};std::vector<Row> rows;Json lanes=Json::array();
    for(size_t n=0;n<layout.lane.size();++n){const auto &lane=layout.lane[n];
        const auto end=lane.ring.published.load(std::memory_order_acquire);if(!end)continue;
        const auto begin=end>AudioTraceLayout::capacity?end-AudioTraceLayout::capacity+1:1;
        uint64_t missed=0,oldest=UINT64_MAX,newest=0;
        for(auto seq=begin;seq<=end;++seq){AudioTraceEvent e;
            if(!lane.ring.read(seq,e)){++missed;continue;}oldest=std::min(oldest,e.at_ns);newest=std::max(newest,e.at_ns);
            if(e.at_ns>=from && e.at_ns<=to)rows.push_back({n,seq,e});
        }
        lanes.push_back({{"Lane",n},{"BeginSequence",begin},{"EndSequence",end},{"Overwritten",begin-1},{"ReadMisses",missed},
            {"OldestNs",oldest==UINT64_MAX?Json(nullptr):Json(oldest)},{"NewestNs",newest},{"CoversStart",oldest<=from}});
    }
    std::vector<AudioTraceEvent> publication_order;publication_order.reserve(rows.size());for(const auto &row:rows)publication_order.push_back(row.event);
    const auto order_analysis=analyze_audio_order(publication_order);
    // Retain publication order per lane. Timestamp sorting could conceal a
    // temporal regression; cross-lane correlation uses explicit context/token.
    const std::array<const char *,15> kinds{"unknown","receive","stage","send","complete","drop","rx","tx_start","usb_result","lifecycle","anomaly","usb_submit","source","rx_sequence","tx_enqueued"};
    const std::array<const char *,23> reasons{"none","age","unlink","cleanup","transport","capacity","layout","reconfigure","uncertain","stale_rx","associate","disconnect","import","detach","resync","recovery","queue_full","route","duplicate","reordered","gap","native_queue_or_age","unsent"};
    Json events=Json::array();for(const auto &row:rows){const auto &e=row.event;
        Json origins=Json::array();if(e.kind==uint64_t(AudioEvent::source))for(size_t i=0;i<std::min(e.count,uint64_t(8));++i)
            origins.push_back({{"FrameId",e.value_a+i},{"GipSequence",e.frames[i]&255},{"IsoSlot",(e.frames[i]>>8)&255},{"IndexInUrb",e.frames[i]>>16}});
        events.push_back({{"Lane",row.lane},{"Sequence",row.sequence},{"AtNs",e.at_ns},{"Stream",e.stream},{"Generation",e.generation},{"Import",e.import},
            {"Kind",e.kind},{"KindName",e.kind<kinds.size()?kinds[e.kind]:"unknown"},{"Reason",e.reason},{"ReasonName",e.reason<reasons.size()?reasons[e.reason]:"unknown"},
            {"Urb",e.urb},{"Token",e.token},{"Count",e.count},{"Depth",e.depth},
            {"TimeA",e.time_a},{"TimeB",e.time_b},{"ValueA",e.value_a},{"ValueB",e.value_b},{"Status",e.status},
            {"NativeError",e.kind==uint64_t(AudioEvent::usb_result)?Json(e.error):Json(nullptr)},{"Transferred",e.transferred},{"Frames",e.frames},
            {"OutgoingGipSequence",e.kind==uint64_t(AudioEvent::send)?Json(e.error):Json(nullptr)},
            {"UrbOrdinal",e.kind==uint64_t(AudioEvent::receive)?Json(e.value_a):e.kind==uint64_t(AudioEvent::source)?Json(e.value_b):Json(nullptr)},
            {"StartFrame",e.kind==uint64_t(AudioEvent::receive)?Json(std::bit_cast<int32_t>(static_cast<uint32_t>(e.value_b))):e.kind==uint64_t(AudioEvent::source)?Json(std::bit_cast<int32_t>(static_cast<uint32_t>(e.time_a))):Json(nullptr)},
            {"UrbFlags",e.kind==uint64_t(AudioEvent::source)?Json(e.time_b):Json(nullptr)},{"FrameOrigins",origins}});
    }
    bool complete=alive && !lanes.empty() && steady_before>=to && layout.exhausted.load()==0;
    for(const auto &lane:lanes)complete=complete && lane["CoversStart"].get<bool>() && lane["ReadMisses"].get<uint64_t>()==0;
    Json result={{"Schema",1},{"Session",layout.session},{"ProviderAlive",alive},{"Complete",complete},{"CapacityPerLane",AudioTraceLayout::capacity},
        {"MappingBytes",sizeof(AudioTraceLayout)},{"ExhaustedWriters",layout.exhausted.load()},
        {"MarkerQpc",marker_qpc},{"MarkerNs",marker_ns},{"FromNs",from},{"ToNs",to},{"SnapshotNs",steady_after},{"PostWindowElapsed",steady_before>=to},
        {"Clock",{{"Qpc",counter.QuadPart},{"Frequency",frequency.QuadPart},{"SteadyBeforeNs",steady_before},{"SteadyAfterNs",steady_after},
            {"UncertaintyNs",(steady_after-steady_before+1)/2},{"Utc100ns",(uint64_t(utc.dwHighDateTime)<<32)|utc.dwLowDateTime}}},
        {"Lanes",lanes},{"OrderAnalysis",order_analysis},{"Events",events}};
    std::cout<<result.dump()<<'\n';return alive?0:3;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 2;}}
