// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace fetfixed {
// Independent two-anchor magnitude fit for an analog first-order low-pass.
// Fit |H(jw)|^2=(A*w^2+B)/(w^2+C), imposing unity DC and two
// prescribed magnitudes. Evaluate B from the first constraint after solving
// A,C rather than replacing it algebraically with C in finite precision.
// The anchor policy and rounding order are observed numeric behavior; no
// native implementation or instruction sequence is included.
inline std::array<double,3> fidelityLowpass(double frequency,double rate) noexcept {
    const double omega=frequency*6.283185307179586;
    const double high=rate*1.5672,low=std::min(omega,high*.8),k=rate+rate;
    const double reciprocalHalfRate=(1.0/rate)*.5;
    const double u=std::tan(reciprocalHalfRate*low)*k;
    const double v=std::tan(reciprocalHalfRate*high)*k;
    const double x=u*u,y=v*v,omega2=omega*omega;
    const double g=omega2/(low*low+omega2);
    const double h=omega2/(rate*rate*2.45611584+omega2);
    const double difference=x-y;
    const double c=(g-h)*x*y/((x*h-g*y)-difference);
    const double a=(((g-h)*c+x*g)-y*h)/difference;
    const double b=std::max(0.0,(c+x)*g-a*x);
    const double slope=std::sqrt(a),constant=std::sqrt(b),pole=std::sqrt(c);
    const double normalizer=1.0/(pole+k);
    return {normalizer*(constant+slope*k),normalizer*(constant-slope*k),normalizer*(pole-k)};
}
}
