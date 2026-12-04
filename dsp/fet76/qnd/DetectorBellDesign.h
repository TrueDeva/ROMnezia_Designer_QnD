// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace fetstudy {
// Unity-DC minimum-phase bell, fitted to three magnitudes and a stationary peak.
// Coefficient order: b0,b1,b2,a1,a2; denominator starts with 1.
inline std::array<double,5> designDetectorBell(double rate) {
    if(!std::isfinite(rate)||rate<44100||rate>192000)throw std::runtime_error("Bell rate domain");
    constexpr double omega=2345.0*6.283185307179586;
    const double peak=std::exp(.1151292546497023*.2);
    const double slope=omega/.1;
    const auto magnitude=[&](double w){
        const double z=omega*omega-w*w;
        return (z*z+slope*slope*peak*peak*w*w)/(z*z+slope*slope*w*w);
    };
    const auto xAt=[&](double w){const double t=std::tan(w/(2.0*rate));return t*t;};
    const double x0=xAt(omega),g0=peak*peak;
    const std::array<double,3> frequencies{omega,rate*(2.49316792988886+.05),omega*.5};
    // Unknowns U,V,X,Y: |N|^2=U*x^2+V*x+Y, |D|^2=x^2+X*x+Y.
    double a[4][5]{};
    for(unsigned i=0;i<3;++i){
        const double x=xAt(frequencies[i]),g=i==0?g0:magnitude(frequencies[i]);
        a[i][0]=x*x;a[i][1]=x;a[i][2]=-g*x;a[i][3]=1.0-g;a[i][4]=g*x*x;
    }
    a[3][0]=2.0*x0;a[3][1]=1.0;a[3][2]=-g0;a[3][4]=2.0*g0*x0;
    for(unsigned col=0;col<4;++col){
        unsigned pivot=col;
        for(unsigned row=col+1;row<4;++row)if(std::abs(a[row][col])>std::abs(a[pivot][col]))pivot=row;
        if(std::abs(a[pivot][col])<1e-20)throw std::runtime_error("Singular bell fit");
        for(unsigned j=col;j<5;++j)std::swap(a[col][j],a[pivot][j]);
        for(unsigned row=col+1;row<4;++row){
            const double scale=a[row][col]/a[col][col];
            for(unsigned j=col;j<5;++j)a[row][j]-=scale*a[col][j];
        }
    }
    std::array<double,4> z{};
    for(int row=3;row>=0;--row){
        double rhs=a[row][4];for(unsigned j=row+1;j<4;++j)rhs-=a[row][j]*z[j];
        z[row]=rhs/a[row][row];
    }
    const double u=std::sqrt(z[0]),c=std::sqrt(z[3]);
    const double n=std::sqrt(z[1]+2.0*u*c),d=std::sqrt(z[2]+2.0*c),den=1.0+d+c;
    return {(u+n+c)/den,2.0*(c-u)/den,(u-n+c)/den,2.0*(c-1.0)/den,(1.0-d+c)/den};
}
}
