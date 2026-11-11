// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "radio_render_timing.hpp"
#include <array>
#include <algorithm>
#include <cmath>
namespace xone {
// Bounded RX-position PLL. Delivery timestamps only update frequency; they
// never move Core's next-send deadline. Storage and work are bounded.
class AdaptiveRenderTiming {
public:
    using Clock=RadioRenderTiming::Clock;using Time=Clock::time_point;
    using Duration=RadioRenderTiming::Duration;
    static constexpr size_t capacity=1024;
private:
    struct Sample {double position=0,time=0;};
    std::array<Sample,capacity> samples_{};
    size_t size_=0,head_=0,updates_=0,window_=128;
    double position_=0,oscillator_=0,period_=8000000,horizon_=1024,slew_=32000;
    Time origin_{};std::optional<Time> previous_;
    uint8_t sequence_=0;
    void start(Time t,uint8_t sequence){
        size_=1;head_=1;updates_=0;position_=oscillator_=0;
        samples_[0]={0,0};origin_=t;previous_=t;sequence_=sequence;period_=8000000;
    }
public:
    // Parameters exposed only to deterministic replay, never user configuration.
    AdaptiveRenderTiming(size_t window=128,double horizon=1024,double slew=32000)
        :window_(std::clamp(window,size_t(32),capacity)),horizon_(horizon),slew_(slew){}
    Duration period()const{return Duration(static_cast<int64_t>(std::llround(period_)));}
    void clear(){previous_.reset();sequence_=0;period_=8000000;size_=head_=0;}
    void observe(Time arrived,size_t packets,uint8_t last_sequence=0){
        using namespace std::chrono;
        if(!packets || (previous_ && arrived<*previous_))return;
        if(!previous_){start(arrived,last_sequence);return;}
        // GIP sequence is 1..255. A short loss still identifies packet position;
        // duplicates/reordering and long gaps cannot identify a continuous fit.
        const auto expected=sequence_?uint8_t((unsigned(sequence_)-1+packets)%255+1):0;
        const auto gap=duration<double,std::nano>(arrived-*previous_).count();
        size_t advance=packets;
        bool broken_sequence=false;
        if(sequence_ && last_sequence && expected!=last_sequence){
            const auto distance=(unsigned(last_sequence)+255-unsigned(sequence_))%255;
            if(gap<32000000 && distance>=packets && distance<=packets+3)advance=distance;
            else broken_sequence=true;
        }
        const bool broken_gap=gap>=32000000 &&
            (packets==1 || gap>static_cast<double>(packets)*period_+16000000);
        if(broken_gap || broken_sequence){
            start(arrived,last_sequence);return;
        }
        previous_=arrived;sequence_=last_sequence;
        // Integrate the rounded period actually used by Core, so fractional
        // nanoseconds cannot leave an unobserved, linearly growing phase error.
        position_+=static_cast<double>(advance);oscillator_+=static_cast<double>(advance)*static_cast<double>(period().count());
        samples_[head_]={position_,duration<double,std::nano>(arrived-origin_).count()};
        head_=(head_+1)%window_;size_=std::min(window_,size_+1);updates_+=advance;
        if(size_<window_ || updates_<32)return;
        const auto elapsed_packets=updates_;updates_=0;
        // Center positions/times to avoid cancellation during multi-hour runs.
        const auto base=samples_[head_];double sx=0,sy=0,sxx=0,sxy=0;
        for(size_t i=0;i<size_;++i){const auto x=samples_[i].position-base.position,y=samples_[i].time-base.time;
            sx+=x;sy+=y;sxx+=x*x;sxy+=x*y;}
        const auto n=static_cast<double>(size_),den=n*sxx-sx*sx;
        if(den<=0)return;
        const auto rate=(n*sxy-sx*sy)/den;
        if(rate<7500000 || rate>8500000)return;
        const auto fitted=base.time+sy/n+rate*(position_-base.position-sx/n);
        // Integral phase error is discharged gradually through frequency.
        // No deadline rescue, phase jumps, or catch-up sends.
        const auto target=std::clamp(rate+(fitted-oscillator_)/horizon_,7500000.0,8500000.0);
        const auto limit=slew_*static_cast<double>(elapsed_packets)*.008;
        period_+=std::clamp(target-period_,-limit,limit);
    }
};
// Both A/B builds use the same Core and diagnostics. Only this adapter differs.
class RenderPeriodTiming {
#if defined(XONE_RENDER_BASELINE)
    RadioRenderTiming timing_;
#elif defined(XONE_RENDER_NOMINAL)
    RadioRenderTiming timing_;
#else
    AdaptiveRenderTiming timing_;
#endif
public:
    auto period()const{
#if defined(XONE_RENDER_NOMINAL)
        return std::chrono::nanoseconds(std::chrono::milliseconds(8));
#else
        return timing_.period();
#endif
    }
    void clear(){timing_.clear();}
    void observe(RadioRenderTiming::Time t,size_t packets,uint8_t sequence){
#if defined(XONE_RENDER_BASELINE) || defined(XONE_RENDER_NOMINAL)
        (void)sequence;timing_.observe(t,packets);
#else
        timing_.observe(t,packets,sequence);
#endif
    }
};
}
