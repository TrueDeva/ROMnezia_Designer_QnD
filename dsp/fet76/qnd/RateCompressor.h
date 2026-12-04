// SPDX-License-Identifier: MIT
#pragma once
#include "Meters.h"
namespace fetstudy {
// Rate-specific immutable filter calibration; no intermediate signal/state inputs.
struct RateCompressor:MeteredExternalCompressor {
    RateCompressor(const std::array<float,20>& values,double rate,const std::array<double,16>* bank):MeteredExternalCompressor(values,true){
        if(!std::isfinite(rate)||rate<44100||rate>192000||std::floor(rate)!=rate)throw std::runtime_error("Rate model domain");
        sampleRate=rate;programLatency=unsigned(rate*.005);
        auto pre=bank?std::array<double,5>{(*bank)[0],(*bank)[1],(*bank)[2],(*bank)[3],(*bank)[4]}:designDetectorBell(rate);
        auto middle=bank?OnePoleState{(*bank)[5],(*bank)[6],(*bank)[7],0}:designDetectorLowpass(rate);
        auto post=bank?std::array<double,5>{(*bank)[8],(*bank)[9],(*bank)[10],(*bank)[11],(*bank)[12]}:designDetectorHighpass(rate);
        auto last=bank?OnePoleState{(*bank)[13],(*bank)[14],(*bank)[15],0}:designOutputHighpass(rate);
        for(unsigned ch=0;ch<2;++ch){auto& d=dynamics.detector[ch];d.pre={pre[0],pre[1],pre[2],pre[3],pre[4],0,0};d.middle=middle;
            d.post={post[0],post[1],post[2],post[3],post[4],0,0};program[ch].state=d;output[ch].highpass=last;}
        outputParameters=outputCircuitParameters(rate);update(values);resetDynamics(dynamics);
    }
};
}
