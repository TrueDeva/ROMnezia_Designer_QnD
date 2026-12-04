// SPDX-License-Identifier: MIT
#pragma once
#include "EqOffCompressor.h"

namespace fetstudy {
struct EqOffLiveCompressor:EqOffCompressor {
    double powerWeight=1;bool powerFirst=true,dynamicsFirst=true;
    static std::array<float,20> active(std::array<float,20> values){values[1]=1;return values;}
    EqOffLiveCompressor(const std::array<float,20>& values,bool calibrated):EqOffCompressor(active(values),calibrated){controls=values;}
    void update(const std::array<float,20>& values) {
        if(values[0]!=0||values[9]!=0||values[13]!=0||values[18]!=0)
            throw std::runtime_error("Unsupported bypass/external/EQ/range configuration");
        controls=values;routing=routeControl(controls[12],controls[11],sampleRate);
        const auto c=calibrateControl(controls[3],controls[4],controls[5],controls[11],sampleRate,routing.maximumWindow);
        dynamics.envelopeCoefficients=c.envelope;dynamics.gainParameters=c.gain;dynamics.detectorParameters=c.detector;dynamics.linked=routing.linked;
    }
    StereoBlock process(const StereoBlock& input) {
        const double target=controls[1]>.5f?1.0:0.0;
        if(powerFirst){powerWeight=target;powerFirst=false;}
        StereoBlock core{},dry{};const unsigned oldHead=dryDelay.head;
        if(target!=0||powerWeight>0){
            if(dynamicsFirst){resetDynamics(dynamics);dynamicsFirst=false;}
            core=EqOffCompressor::process(input);
            for(unsigned i=0;i<32;++i)for(unsigned ch=0;ch<2;++ch)dry[i][ch]=dryDelay.memory[ch][(oldHead+1024-programLatency+i)&1023];
        }else for(unsigned i=0;i<32;++i)dry[i]=dryDelay.step(input[i],programLatency);
        StereoBlock result{};
        for(unsigned i=0;i<32;++i){
            for(unsigned ch=0;ch<2;++ch)result[i][ch]=(1.0-powerWeight)*dry[i][ch]+powerWeight*core[i][ch];
            powerWeight+=(target-powerWeight)*.001;
        }
        if(powerWeight<.0001)powerWeight=0;
        return result;
    }
};
}
