// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace fetstudy {
struct MatrixParameters {std::array<double,4> coefficients;double monoGain,alpha;};
struct MatrixState {std::array<double,4> coefficients{};bool first=true;};
// Coefficient order m00,m10,m01,m11. Stages use measured engine field offsets.
inline MatrixParameters matrixParameters(unsigned stage,float detection,float externalGain) {
    if(!std::isfinite(detection)||!std::isfinite(externalGain))throw std::runtime_error("Matrix control domain");
    const unsigned mode=std::min(unsigned(std::clamp(detection,0.0f,1.0f)*5.0f),4u);
    const double scale=std::exp(-2.0*.1151292546497023),inverse=1.0/scale;
    const bool ms=mode>=3;MatrixParameters p{{},1.0,double(.001f)};
    if(stage==0x10||stage==0x40){
        const double gain=stage==0x10?scale:std::exp((double(externalGain)*48.0-24.0)*.1151292546497023)*scale;
        p.monoGain=gain;p.coefficients=ms?std::array<double,4>{gain*.5,gain*.5,gain*.5,-gain*.5}:std::array<double,4>{gain,0,0,gain};
    }else if(stage==0x70){
        p.monoGain=ms?1.0:inverse;p.coefficients=ms?std::array<double,4>{inverse,inverse,inverse,-inverse}:std::array<double,4>{inverse,0,0,inverse};
    }else if(stage==0xd8){
        p.monoGain=inverse;
        if(mode==3)p.coefficients={inverse,inverse,0,0};
        else if(mode==4)p.coefficients={0,0,inverse,inverse};
        else p.coefficients={inverse,0,0,inverse};
    }else throw std::runtime_error("Matrix stage");
    return p;
}
inline std::array<double,2> processMatrix(std::array<double,2> input,MatrixState& state,const MatrixParameters& p) {
    if(state.first){state.coefficients=p.coefficients;state.first=false;}
    for(unsigned i=0;i<4;++i)state.coefficients[i]+=(p.coefficients[i]-state.coefficients[i])*p.alpha;
    const auto& m=state.coefficients;
    return {input[1]*m[2]+input[0]*m[0],input[1]*m[3]+input[0]*m[1]};
}
}
