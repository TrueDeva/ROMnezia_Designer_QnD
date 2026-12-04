// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fetstudy {
struct ControlRouting {unsigned maximumWindow{};bool linked{},reversed{};int delaySamples{};};
inline ControlRouting routeControl(float warp,float detection,double rate) {
    if(!std::isfinite(warp)||!std::isfinite(detection)||!std::isfinite(rate)||rate<=0)
        throw std::runtime_error("Routing domain");
    const unsigned mode=std::min(unsigned(std::clamp(detection,0.0f,1.0f)*5.0f),4u);
    double position=2.0*std::clamp(double(warp),0.0,1.0);
    const unsigned index=std::min(unsigned(position),1u);position-=index;
    constexpr double knots[3]={-5.0,0.0,10.0};
    const int shift=int(((1.0-position)*knots[index]+position*knots[index+1])*.001*rate);
    return {unsigned(std::max(1,-shift)),mode==2,mode==0,int(rate*.005)+shift};
}
}
