// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace fetfixed {
// Two-anchor first-order rational magnitude fit with zero DC numerator.
// Keep the difference of weighted anchors before multiplying by the second
// anchor, preserving the observed finite-precision elimination policy.
inline std::array<double,3> fidelityHighpass(double frequency,double rate) noexcept {
    const double omega=frequency*6.283185307179586;
    const double high=rate*1.5672,low=std::min(omega,high*.8),k=rate+rate;
    const double reciprocalHalfRate=(1.0/rate)*.5;
    const double u=std::tan(reciprocalHalfRate*low)*k;
    const double v=std::tan(reciprocalHalfRate*high)*k;
    const double x=u*u,y=v*v,omega2=omega*omega;
    const double low2=low*low,high2=rate*rate*2.45611584;
    const double g=low2/(low2+omega2),h=high2/(high2+omega2);
    const double c=((x*g-x*h)*y)/(x*h-g*y);
    const double a=(((g-h)*c+x*g)-y*h)/(x-y);
    const double slope=std::sqrt(a),pole=std::sqrt(c),normalizer=1.0/(pole+k);
    return {normalizer*(slope*k),normalizer*(-slope*k),normalizer*(pole-k)};
}
}
