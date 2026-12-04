// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace fetstudy {
struct GainRampState {double gain=1.0;bool first=true;};
struct GainRampParameters {double up,down,span;};
inline GainRampParameters gainRampParameters() {
    const double up=std::exp(.6931471805599453*.00020833333333333335);
    return {up,1.0/up,2.0*std::log(up)};
}
inline double gainRampTarget(bool output,unsigned channel,float detection,float normalizedGain) {
    if(channel>1||!std::isfinite(detection)||!std::isfinite(normalizedGain))throw std::runtime_error("Ramp control domain");
    const unsigned mode=std::min(unsigned(std::clamp(detection,0.0f,1.0f)*5.0f),4u);
    if((mode==3&&channel==1)||(mode==4&&channel==0))return output?1.0/.158489:.158489;
    return std::exp((double(normalizedGain)*48.0-24.0)*.1151292546497023);
}
inline std::array<double,32> processGainRamp(const std::array<double,32>& input,GainRampState& s,double target) {
    if(!std::isfinite(target)||target<=0)throw std::runtime_error("Ramp target domain");
    const auto p=gainRampParameters();std::array<double,32> output{};
    if(s.first||std::abs(target-s.gain)<(std::exp(32.0*p.span)-1.0)*target){
        s.gain=target;s.first=false;
        for(unsigned i=0;i<32;++i)output[i]=target*input[i];
    }else{
        const double factor=target>s.gain?p.up:p.down;
        for(unsigned i=0;i<32;++i){s.gain*=factor;output[i]=s.gain*input[i];}
    }
    return output;
}
}
