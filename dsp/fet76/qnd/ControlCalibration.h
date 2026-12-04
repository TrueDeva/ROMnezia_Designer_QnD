// SPDX-License-Identifier: MIT
// Scalar calibration facts: timing-surfaces and detector-calibration receipts.
#pragma once
#include "DynamicsControl.h"

namespace fetstudy {
struct ControlCalibration {
    EnvelopeCoefficients envelope;
    GainParameters gain;
    DetectorParameters detector;
    double baseFloor{};
};
inline double surface(const std::array<double,9>& z,float attack,float release) {
    double a=2.0*std::clamp(double(attack),0.0,1.0),r=2.0*std::clamp(double(release),0.0,1.0);
    const unsigned ai=std::min(unsigned(a),1u),ri=std::min(unsigned(r),1u);
    a-=ai;r-=ri;const unsigned i=ri*3+ai;
    return ((1.0-a)*z[i]+a*z[i+1])*(1.0-r)+((1.0-a)*z[i+3]+a*z[i+4])*r;
}
inline ControlCalibration calibrateControl(float attack,float release,float ratio,float detection,double rate,unsigned window) {
    if(!std::isfinite(rate)||rate<=0||!std::isfinite(attack)||!std::isfinite(release)||
       !std::isfinite(ratio)||!std::isfinite(detection))throw std::runtime_error("Calibration domain");
    constexpr std::array<double,9> baseDb{-24.43,-25.209999,-25.309999,-25.1,-25.120001,-24,-24.43,-24,-24.5};
    constexpr std::array<double,9> factor{10,.8,1.75,7,8,8,1,1.3,4};
    constexpr std::array<double,9> fastCharge{18,10,1.9,19,5.01,2.3,20,5,1.9};
    constexpr std::array<double,9> fastDecay{546,300,500,176,207,253,73,30,54};
    constexpr std::array<double,9> slowCharge{900,80,24,1574,804,562,2000,1062,830};
    constexpr std::array<double,9> slowDecay{1440,1400,1400,895,826,936,710,640,660};
    constexpr std::array<double,9> weight{0,.05,.07,.011667,.011,.011,.17,.17,.05};
    constexpr std::array<double,5> ratioFactor{300,580,1400,2500,5000},ratioDb{0,1,3,5,-2};
    const unsigned q=std::min(unsigned(std::clamp(ratio,0.0f,1.0f)*5.0f),4u);
    const unsigned mode=std::min(unsigned(std::clamp(detection,0.0f,1.0f)*5.0f),4u);
    const auto amplitude=[](double db){return std::exp(0.1151292546497023*db);};
    const auto pole=[&](const std::array<double,9>& t){return 1.0-std::exp((1000.0/surface(t,attack,release))*(-1.0/rate));};
    ControlCalibration c;
    c.detector.sensitivity=surface(factor,attack,release)*ratioFactor[q]-1.0;
    c.baseFloor=amplitude(surface(baseDb,attack,release))*c.detector.sensitivity*amplitude(ratioDb[q]);
    c.envelope={pole(fastCharge),pole(fastDecay),pole(slowCharge),pole(slowDecay),q==4?-5.0:0.0,
                {mode==4?100000.0:c.baseFloor,mode==3?100000.0:c.baseFloor}};
    c.gain={surface(weight,attack,release),amplitude(q==4?3.0:-96.0),-1.0,.001,.0025,.25,window};
    c.detector.inputScale=amplitude(-3.0);c.detector.outputScale=1.0/c.detector.inputScale;
    c.detector.feedbackScale=amplitude(-4.5);c.detector.feedbackAlpha=1.0-std::exp(-1.0/(20.986099*.001*rate));
    c.detector.minimum=-amplitude(-20.0);c.detector.knee1=amplitude(-24.85);c.detector.curve1=.78188;
    c.detector.knee2=amplitude(-7.15);c.detector.curve2=36.875;c.detector.bias=-.0007;c.detector.negativeScale=-.98;
    return c;
}
}
