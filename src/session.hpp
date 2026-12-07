// SPDX-License-Identifier: GPL-2.0-or-later
// Port of xone transport/dongle.c, Copyright (C) 2021 Severin von Wnuck-Lipinski.
#pragma once
#include "gip_link.hpp"
#include "auth.hpp"
#include "input_output.hpp"
#include "audio_output.hpp"
#include "raw_gip.hpp"
#include "radio_tx_queue.hpp"
#include <memory>
#include <chrono>
#include <map>
extern "C" {
#include "mt76/mt76.h"
}
namespace xone {
Bytes wlan_packet(uint8_t wcid,std::span<const uint8_t> client,std::span<const uint8_t> host,bool encrypted,std::span<const uint8_t> gip,bool audio=false);
std::vector<std::string> identification_classes(std::span<const uint8_t> data);
struct ControllerStatus {
    uint8_t wcid;
    std::string mac;
    bool encrypted,share_pressed;
    GamepadCapabilities capabilities;
    std::optional<BatteryStatus> battery;
    std::string kind;
    struct Audio { std::string stage; uint32_t input_rate,output_rate; uint8_t input_channels,output_channels; uint64_t received_packets,silence_packets,playback_packets,capture_packets; AudioEndpoints endpoints; bool synthetic_parent; };
    std::optional<Audio> audio;
    std::string authentication;
    uint8_t auth_version,peer_auth_version;
    struct UsbTx { uint64_t packets=0,over_8ms=0,expired=0,failed=0,audio_packets=0,control_packets=0,audio_queue_over_1ms=0,audio_queue_over_4ms=0,audio_queue_over_8ms=0;
        std::array<uint64_t,7> audio_start_gaps{};
        std::chrono::steady_clock::time_point last_audio_started{};
        int64_t max_us=0,last_us=0,max_queue_us=0,max_start_lateness_us=0;int last_error_status=0;uint32_t last_native_error=0,last_error_bytes=0; } usb_tx;
    uint64_t malformed_gip_packets=0;
    bool output_recovering=false;
    unsigned output_recovery_attempt=0;
    std::string output_error;
    uint64_t session_generation=0,repeated_associations=0;
    std::optional<uint16_t> association_sequence,last_association_sequence;
};
class Session {
    struct Client;
    xone_mt76 &mt_;
    InputOutput *output_;
    AudioOutput *audio_output_;
    RawGipOutput *raw_output_;
    std::unique_ptr<RadioTxQueue> tx_queue_;
    std::vector<RadioTxQueue::Result> tx_results_;
    XONE_AUDIO_TELEMETRY(
        uint64_t tx_media_drops_=0;
        SchedulingDelay core_to_session_,session_to_tx_,tx_queue_to_start_,tx_operation_,tx_result_to_session_;
    )
    AudioTraceWriter audio_trace_;
    uint64_t tx_epoch_=0;
    bool trace_;
    std::array<std::unique_ptr<Client>,16> clients_;
    bool pairing_=false;
    bool idle_channel_scan_=false;
    bool radio_suspended_=false;
    std::chrono::steady_clock::time_point pair_deadline_;
    std::chrono::steady_clock::time_point pair_scan_last_;
    size_t pair_scan_index_=0;
    uint64_t inputs_=0,authenticated_=0,rumbles_=0;
    uint64_t status_revision_=0;
    struct Removal {std::string mac,reason;uint8_t wcid;uint64_t tick_ms;};
    std::vector<Removal> removals_;
    struct OutputRecovery {unsigned attempts=0;std::chrono::steady_clock::time_point last{};};
    std::map<Bytes,OutputRecovery> output_retries_;
    std::map<Bytes,std::chrono::steady_clock::time_point> association_retries_;
    void check(int result,const char *operation);
    void pairing(bool enabled);
    void remove(uint8_t wcid,const char *reason="session-close");
public:
    explicit Session(xone_mt76 &mt,InputOutput *output=nullptr,bool trace=true,AudioOutput *audio_output=nullptr,RawGipOutput *raw_output=nullptr,RadioTxQueue::Sender sender={},SessionWake *wake=nullptr);
    ~Session();
    void process(const RadioEvent &event);
    void tick(std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now(),bool periodic=true);
    XONE_AUDIO_TELEMETRY(uint64_t tx_media_drops()const{return tx_media_drops_;})
    MmcssRegistration tx_mmcss_registration()const noexcept{return tx_queue_?tx_queue_->mmcss_registration():MmcssRegistration{};}
    HANDLE tx_worker_handle()noexcept{return tx_queue_?tx_queue_->worker_handle():nullptr;}
    XONE_AUDIO_TELEMETRY(Json scheduling_delays()const;)
    void close();
    uint64_t inputs() const { return inputs_; }
    uint64_t authenticated() const { return authenticated_; }
    uint64_t rumbles() const { return rumbles_; }
    uint64_t status_revision() const { return status_revision_; }
    const auto &removals() const {return removals_;}
    std::vector<ControllerStatus> status() const;
    bool audio_active() const;
    bool pairing_active() const { return pairing_; }
    void begin_pairing() { pairing(true); }
    void enable_idle_channel_scan();
    bool has_clients() const;
    void suspend_idle_radio();
    void resume_idle_radio();
};
}
