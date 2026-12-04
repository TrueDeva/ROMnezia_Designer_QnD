// SPDX-License-Identifier: MIT
#pragma once
#include "SidechainHp.h"

namespace fetstudy {
inline double rangeDecibels(float normalized) {
    if(!std::isfinite(normalized))throw std::runtime_error("Range domain");
    constexpr std::array<double,7> knots{-100,-36,-24,-12,-6,-3,0};
    const double position=double(std::clamp(normalized,0.0f,1.0f))*6.0;
    const unsigned index=std::min(unsigned(position),5u);const double fraction=position-index;
    return (1.0-fraction)*knots[index]+fraction*knots[index+1];
}
inline double rangeFloor(float normalized){return std::exp(.1151292546497023*rangeDecibels(normalized));}
inline std::array<double,2> limitProgramGain(std::array<double,2> gain,double floor) {
    for(auto& value:gain)value=std::clamp(value,floor,1.0);return gain;
}
struct RangeCompressor:HpCompressor {
    double minimumGain{};
    static std::array<float,20> noRange(std::array<float,20> values){values[18]=0;return values;}
    RangeCompressor(const std::array<float,20>& values,bool calibrated):HpCompressor(noRange(values),calibrated){
        controls=values;minimumGain=rangeFloor(controls[18]);
        programGainTransform=[this](auto gain){return limitProgramGain(gain,minimumGain);};
    }
    void update(const std::array<float,20>& values){HpCompressor::update(noRange(values));controls=values;minimumGain=rangeFloor(controls[18]);}
};
}
