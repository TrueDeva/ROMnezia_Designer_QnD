// SPDX-License-Identifier: MIT
#pragma once
#include "DynamicsControl.h"

namespace fetstudy {
inline OnePoleState designOutputHighpass(double rate) {
    if(!std::isfinite(rate)||rate<44100||rate>192000)throw std::runtime_error("Output filter rate domain");
    constexpr double omega=8.11728*6.283185307179586;
    const double high=rate*1.5672,low=std::min(omega,high*.8),k=rate+rate;
    const double u=k*std::tan(low/(2.0*rate)),v=k*std::tan(high/(2.0*rate)),x=u*u,y=v*v;
    const double g=low*low/(omega*omega+low*low),h=high*high/(omega*omega+high*high);
    const double determinant=g*y-h*x;
    const double slope=std::sqrt(g*h*(y-x)/determinant),pole=std::sqrt(x*y*(h-g)/determinant);
    const double b=slope*k/(k+pole);return {b,-b,(pole-k)/(pole+k),0};
}
inline std::array<double,13> outputCircuitParameters(double rate) {
    const auto amp=[](double db){return std::exp(.1151292546497023*db);};
    const double scale=amp(-11.2),upper=amp(-6.25),lower=-amp(-8.75);
    return {scale,1.0/scale,amp(48.333099),amp(.775),amp(-12.875),
        1.0-std::exp(-1.0/(156.802002*.001*rate)),1.0-std::exp(-1.0/(50.0*.001*rate)),
        upper,lower,upper,lower,amp(-59.5),85.625};
}
struct OutputCircuit {
    OnePoleState highpass;double upperServo{},lowerServo{};unsigned upperHits{},lowerHits{},kneeHits{};
    double step(double input,const std::array<double,13>& p) {
        const double driven=input*p[0]+upperServo,upper=std::min(driven,p[7]);if(upper!=driven)++upperHits;
        upperServo+=((upper-driven)*p[2]-upperServo)*p[5];
        const double lowerDriven=upper+lowerServo,lower=std::max(lowerDriven,p[10]),error=lower-lowerDriven;
        if(error>0)++lowerHits;lowerServo+=(error*p[3]-lowerServo)*p[6];if(error*p[4]>p[11])++kneeHits;
        const double shaped=DetectorState::limitPositive(error*p[4],p[11],p[12]);
        return highpass.step(lower+shaped)*p[1];
    }
};
}
