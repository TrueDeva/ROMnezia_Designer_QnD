// SPDX-License-Identifier: MIT
#pragma once
#include "RangeControl.h"

namespace fetstudy {
inline double eqBellFrequency(float value){return std::exp(std::log(30.0)+double(value)*(std::log(16000.0)-std::log(30.0)));}
inline double eqBellDecibels(float value){return double(value)*24.0-12.0;}
inline float eqLpNormalized(float value){return std::clamp(value*1.1111f,0.0f,1.0f);}
inline double eqLpFrequency(float value){return std::exp(std::log(3000.0)+double(eqLpNormalized(value))*(std::log(20000.0)-std::log(3000.0)));}

// Fit unity-DC bell magnitude at three frequencies plus a stationary center.
// Dimensionless equations remove the subtraction of almost-unit gains.
inline std::array<double,5> designEqBell(double frequency,double q,double db,double rate) {
    if(!std::isfinite(frequency)||frequency<30||frequency>16000.001||q<=0||!std::isfinite(db)||std::abs(db)>12.001||
       !std::isfinite(rate)||rate<44100||rate>192000)throw std::runtime_error("Bell design domain");
    const double omega=frequency*6.283185307179586;
    if(std::abs(db)<1e-6){
        const double t=std::tan(std::min(omega,rate*2.49316792988886)/(2.0*rate)),den=1.0+t+t*t;
        const double a1=2.0*(t*t-1.0)/den,a2=(1.0-t+t*t)/den;return {1.0,a1,a2,a1,a2};
    }
    const double delta=std::expm1(2.0*.1151292546497023*db);
    const double denominatorSlope=db>0?omega/q:omega/(q*std::exp(.1151292546497023*db));
    const auto xAt=[&](double w){const double t=std::tan(w/(2.0*rate));return t*t;};
    const double x0=xAt(omega);double rows[2][3]{};
    const double frequencies[2]{rate*(2.49316792988886+.05),omega*.5};
    for(unsigned i=0;i<2;++i){
        const double w=frequencies[i],y=xAt(w)/x0,z=omega*omega-w*w,s=denominatorSlope*w;
        const double fraction=s*s/(z*z+s*s);
        rows[i][0]=-y*y+2.0*y-fraction;rows[i][1]=(1.0-fraction)*y;rows[i][2]=-(1.0-fraction)*y*y;
    }
    const double det=rows[0][0]*rows[1][1]-rows[1][0]*rows[0][1];
    const double l=(rows[0][2]*rows[1][1]-rows[1][2]*rows[0][1])/det;
    const double x=(rows[0][0]*rows[1][2]-rows[1][0]*rows[0][2])/det;
    const double u=std::sqrt(1.0+delta*(1.0-l)),c=std::sqrt(l)*x0;
    const double n=std::sqrt(((1.0+delta)*x+2.0*delta*l)*x0+2.0*u*c),d=std::sqrt(x*x0+2.0*c),den=1.0+d+c;
    return {(u+n+c)/den,2.0*(c-u)/den,(u-n+c)/den,2.0*(c-1.0)/den,(1.0-d+c)/den};
}
inline std::array<double,3> designEqLowpass(double frequency,double rate) {
    const double omega=frequency*6.283185307179586,second=rate*1.5672,first=std::min(omega,second*.8),k=rate+rate;
    const double u=k*std::tan((.5/rate)*first),v=k*std::tan((.5/rate)*second),p=u*u,q=v*v;
    const double g=omega*omega/(omega*omega+first*first),h=omega*omega/(omega*omega+second*second);
    const double det=p*(1.0-h)-q*(1.0-g);
    const double slope=std::sqrt((g*p*(1.0-h)-h*q*(1.0-g))/det),pole=std::sqrt((p*h*q-q*g*p)/det);
    return {(slope*k+pole)/(k+pole),(pole-slope*k)/(k+pole),(pole-k)/(pole+k)};
}
struct StereoEqBell {
    std::array<double,5> coefficients{},target{};std::array<std::array<double,2>,2> memory{};bool first=true;
    std::array<double,2> step(std::array<double,2> input) {
        if(first){coefficients=target;first=false;}
        for(unsigned i=0;i<5;++i)coefficients[i]+=(target[i]-coefficients[i])*.0005;
        std::array<double,2> result{};
        for(unsigned ch=0;ch<2;++ch){
            const double y=coefficients[0]*input[ch]+memory[ch][0];
            memory[ch][0]=(coefficients[1]*input[ch]+memory[ch][1])-coefficients[3]*y;
            memory[ch][1]=coefficients[2]*input[ch]-coefficients[4]*y;result[ch]=y;
        }
        return result;
    }
};
struct FullEqCompressor:RangeCompressor {
    StereoEqBell bell;SidechainHp lowpass;
    static std::array<float,20> noEq(std::array<float,20> values){values[13]=0;return values;}
    void configureEq(){
        const bool enabled=controls[13]>=.5f;hp.target=designSidechainHp(controls[14],enabled,sampleRate);
        if(enabled){const double db=eqBellDecibels(controls[16]);bell.target=designEqBell(eqBellFrequency(controls[15]),.5*std::exp(.1151292546497023*std::abs(db)),db,sampleRate);}
        else bell.target={1,0,0,0,0};
        lowpass.target=enabled&&controls[17]*1.1111f<1.0f?designEqLowpass(eqLpFrequency(controls[17]),sampleRate):std::array<double,3>{1,0,0};
    }
    FullEqCompressor(const std::array<float,20>& values,bool calibrated):RangeCompressor(noEq(values),calibrated){
        controls=values;configureEq();sidechainTransform=[this](auto input){return lowpass.step(bell.step(hp.step(input)));};
    }
    void update(const std::array<float,20>& values){RangeCompressor::update(noEq(values));controls=values;configureEq();}
};
}
