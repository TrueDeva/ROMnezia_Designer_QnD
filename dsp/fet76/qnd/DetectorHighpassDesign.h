// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace fetstudy {
// Zero-DC minimum-phase fit to resonant high-pass magnitudes and stationary peak.
// Stable dimensionless equations; native finite-precision differences are measured separately.
inline std::array<double,5> designDetectorHighpass(double rate) {
    if(!std::isfinite(rate)||rate<44100||rate>192000)throw std::runtime_error("High-pass rate domain");
    constexpr double omega=4.28651*6.283185307179586,q=1.00516;
    const double peakFrequency=omega*std::sqrt(2.0*q*q/(2.0*q*q-1.0));
    const auto magnitude=[&](double w){
        const double w2=w*w,z=omega*omega-w2,v=omega/q*w;
        return w2*w2/(z*z+v*v);
    };
    const auto xAt=[&](double w){const double t=std::tan(w/(2.0*rate));return t*t;};
    const double x0=xAt(peakFrequency),g0=magnitude(peakFrequency);
    // Write N=U*y^2+V*y, D=y^2+X*y+Y, y=tan(w/2fs)^2/x0.
    // Peak constraints give Y=L/g0, X=(V-2L)/g0, U=g0-L.
    // Two remaining magnitudes give a 2x2 system for L,V.
    double rows[2][3]{};
    const double frequencies[2]{peakFrequency*.005,rate*2.84};
    for(unsigned i=0;i<2;++i){
        const double g=magnitude(frequencies[i]),y=xAt(frequencies[i])/x0;
        rows[i][0]=-1.0+2.0*g/g0/y-g/g0/(y*y);
        rows[i][1]=(1.0-g/g0)/y;rows[i][2]=-(g0-g);
    }
    const double determinant=rows[0][0]*rows[1][1]-rows[1][0]*rows[0][1];
    const double l=(rows[0][2]*rows[1][1]-rows[1][2]*rows[0][1])/determinant;
    const double v=(rows[0][0]*rows[1][2]-rows[1][0]*rows[0][2])/determinant;
    const double u=std::sqrt(g0-l),c=std::sqrt(l/g0)*x0;
    const double n=std::sqrt(std::max(0.0,v*x0)),d=std::sqrt((v-2.0*l)/g0*x0+2.0*c),den=1.0+d+c;
    return {(u+n)/den,-2.0*u/den,(u-n)/den,2.0*(c-1.0)/den,(1.0-d+c)/den};
}
}
