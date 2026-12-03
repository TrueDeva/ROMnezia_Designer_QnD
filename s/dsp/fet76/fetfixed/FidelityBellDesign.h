// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace fetfixed {
struct BellSpectralFit {double numeratorEnergy,denominatorEnergy,constant,leading;};

// Independently derived rational magnitude fit:
// H²(x)=(U*x²+V*x+Y)/(x²+X*x+Y), x=w². A stationary peak (p,G)
// eliminates U,V; two additional anchors (a,A),(b,B) determine Y.
// Keep the factored determinant and moment products in this order. Equivalent
// dimensionless solves give different native-reference rounding.
inline BellSpectralFit fidelityBellFit(double p,double G,double a,double A,double b,double B) noexcept {
    const double p2=p*p;
    const double cross=((A-B)+(A-B))*(G-1.0)*a*b*p;
    const double determinant=((B-1.0)*(A-G)*a-(B-G)*(A-1.0)*b)*p2+
        (((a*B-A*b)+(b-a)*G)*((1.0-G)*a*b)-cross);
    const double numerator=(G-B)*(A-G)*a*(a-b)*b*p2;
    const double q=-.5*std::sqrt(std::abs(determinant*-4.0*numerator));
    const double C=std::max(numerator/q,q/determinant),Y=C*C;
    const double R=std::sqrt(std::abs((1.0-G)*Y+p2*G))*(1.0/p);
    const double n2=((Y-(a*a+Y)*A)*G*p+(G-1.0)*A*a*Y+G*A*a*p2+
        ((G*a-p*A)*R+((A-G)+(A-G))*C)*((p*a)*R))/((A-G)*a*p);
    const double d2=(((((G+G)*C+n2)-(G+G)*p)-(C+C)*R)+R*R*(p+p))/G;
    return {n2,d2,C,R};
}

inline std::array<double,5> fidelityBell(double frequency,double q,double db,double rate) noexcept {
    const double k=rate+rate,k2=k*k,omega=frequency*6.283185307179586;
    const double halfReciprocalRate=(1.0/rate)*.5;
    double n,d,C,R;
    if(std::abs(db)<1e-6){
        const double u=std::tan(std::min(omega,rate*2.49316792988886)*halfReciprocalRate)*k;
        n=d=u;C=u*u;R=1.0;
    }else{
        const double halfGain=std::exp(.1151292546497023*(db*.5));
        const double halfAbsolute=std::exp(.1151292546497023*(std::abs(db)*.5));
        if(omega<rate*.0015707963267948967){
            // Below fs/4000 the reference retains the analog bell coefficients
            // for the bilinear transform, without the stationary-peak fit.
            const double effectiveQ=q/halfAbsolute;
            n=(omega*halfGain)/effectiveQ;
            d=omega/(effectiveQ*halfGain);
            C=frequency*frequency*39.47841760435743;R=1.0;
        }else{
        const double effectiveQ=(1.0/halfAbsolute)*q;
        const double numeratorSlope=(omega*halfGain)/effectiveQ;
        const double denominatorSlope=omega/(halfGain*effectiveQ);
        const double constant=frequency*frequency*39.47841760435743;
        const double nEnergy=numeratorSlope*numeratorSlope-2.0*constant;
        const double dEnergy=denominatorSlope*denominatorSlope-2.0*constant;
        const double constant2=constant*constant;
        const double high=rate*2.49316792988886+rate*.05,high2=high*high;
        const double highGain=(high2*nEnergy+constant2+high2*high2)/(high2*dEnergy+constant2+high2*high2);
        const double f2=frequency*frequency,low2=f2*9.869604401089358,low4=f2*f2*97.40909103400243;
        const double lowGain=(low2*nEnergy+constant2+low4)/(low2*dEnergy+constant2+low4);
        const double x0=std::tan(halfReciprocalRate*omega)*k;
        const double x1=std::tan(halfReciprocalRate*high)*k;
        const double x2=std::tan(halfReciprocalRate*(omega*.5))*k;
        const double peak=halfGain*halfGain;
        const auto fit=fidelityBellFit(x0*x0,peak*peak,x1*x1,highGain,x2*x2,lowGain);
        n=std::sqrt(fit.numeratorEnergy);d=std::sqrt(fit.denominatorEnergy);C=fit.constant;R=fit.leading;
        }
    }
    const double leading=k2*R,normalizer=1.0/(k*d+k2+C);
    return {normalizer*(leading+k*n+C),normalizer*((C-leading)+(C-leading)),normalizer*((leading-k*n)+C),
            normalizer*((C-k2)+(C-k2)),normalizer*((k2-k*d)+C)};
}
}
