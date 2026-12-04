// SPDX-License-Identifier: MIT
#pragma once
#include "ExternalSidechain.h"
namespace fetstudy {
struct MeteredExternalCompressor:ExternalSidechainCompressor {
    // Gain minima, pre-trim matrix peaks, post-Mix/pre-Listen peaks, wrapper reduction.
    std::array<double,7> meters{};
    MeteredExternalCompressor(const std::array<float,20>& values,bool calibrated):ExternalSidechainCompressor(values,calibrated){
        const auto range=programGainTransform;
        programGainTransform=[this,range](auto raw){const auto gain=range(raw);
            for(unsigned ch=0;ch<2;++ch)meters[ch]=std::min(meters[ch],gain[ch]);return gain;};
        mixedOutputObserver=[this](auto value){for(unsigned ch=0;ch<2;++ch)meters[4+ch]=std::max(meters[4+ch],std::abs(value[ch]));};
    }
    StereoBlock process(const StereoBlock& main,const StereoBlock& external){
        meters={1,1,0,0,0,0,0};const bool wet=controls[1]>.5f||(!powerFirst&&powerWeight>0);
        auto matrix=inputMatrix;auto delayedDry=dryDelay;const auto parameters=matrixParameters(0x10,controls[11],controls[10]);
        for(const auto& sample:main){const auto value=wet?processMatrix(sample,matrix,parameters):delayedDry.step(sample,programLatency);
            for(unsigned ch=0;ch<2;++ch)meters[2+ch]=std::max(meters[2+ch],std::abs(value[ch]));}
        const auto audio=ExternalSidechainCompressor::process(main,external);
        if(!wet){meters[4]=meters[2];meters[5]=meters[3];}
        meters[6]=double(1.f-std::min(float(meters[0]),float(meters[1])));return audio;
    }
};
}
