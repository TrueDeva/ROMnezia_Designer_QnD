// SPDX-License-Identifier: MIT
#pragma once
#include "DynamicsControl.h"

namespace fetstudy {
// Unity-DC one-pole fit to two analog low-pass magnitude constraints.
inline OnePoleState designDetectorLowpass(double rate) {
    if(!std::isfinite(rate)||rate<=0)throw std::runtime_error("Filter rate domain");
    constexpr double omega=18000.0*6.283185307179586;
    const double second=rate*1.5672;
    const double first=std::min(omega,second*.8);
    const double k=rate+rate;
    const double u=k*std::tan((.5/rate)*first),v=k*std::tan((.5/rate)*second);
    const double p=u*u,q=v*v;
    const double g=(omega*omega)/(omega*omega+first*first);
    const double h=(omega*omega)/(omega*omega+second*second);
    const double determinant=p*(1.0-h)-q*(1.0-g);
    const double numeratorSlopeSquared=(g*p*(1.0-h)-h*q*(1.0-g))/determinant;
    const double poleSquared=(p*h*q-q*g*p)/determinant;
    if(numeratorSlopeSquared<0||poleSquared<0)throw std::runtime_error("Magnitude fit domain");
    const double slope=std::sqrt(numeratorSlopeSquared),pole=std::sqrt(poleSquared);
    return {(slope*k+pole)/(k+pole),(pole-slope*k)/(k+pole),(pole-k)/(pole+k),0.0};
}
}
