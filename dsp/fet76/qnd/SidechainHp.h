// SPDX-License-Identifier: MIT
#pragma once
#include "EqOffLiveCompressor.h"

namespace fetstudy {
inline float sidechainHpNormalized(float panel) {return std::clamp((panel-.1f)*1.1111f,0.0f,1.0f);}
inline double sidechainHpFrequency(float panel) {
    return std::exp(double(sidechainHpNormalized(panel))*(std::log(1200.0)-std::log(20.0))+std::log(20.0));
}
inline std::array<double,3> designSidechainHp(float panel,bool enabled,double rate=48000) {
    if(!enabled||panel<=.1f)return {1.0,0.0,0.0};
    const double omega=sidechainHpFrequency(panel)*6.283185307179586,k=rate+rate;
    const double high=rate*1.5672,low=std::min(omega,high*.8);
    const double u=k*std::tan(low/(2.0*rate)),v=k*std::tan(high/(2.0*rate)),x=u*u,y=v*v;
    const double g=low*low/(omega*omega+low*low),h=high*high/(omega*omega+high*high),det=g*y-h*x;
    const double slope=std::sqrt(g*h*(y-x)/det),pole=std::sqrt(x*y*(h-g)/det),b=slope*k/(k+pole);
    return {b,-b,(pole-k)/(pole+k)};
}
struct SidechainHp {
    std::array<double,3> coefficients{},target{};std::array<double,2> memory{};bool first=true;
    std::array<double,2> step(std::array<double,2> input) {
        if(first){coefficients=target;first=false;}
        for(unsigned i=0;i<3;++i)coefficients[i]+=(target[i]-coefficients[i])*.0005;
        std::array<double,2> result{};
        for(unsigned ch=0;ch<2;++ch){result[ch]=coefficients[0]*input[ch]+memory[ch];memory[ch]=coefficients[1]*input[ch]-coefficients[2]*result[ch];}
        return result;
    }
};
struct HpCompressor:EqOffLiveCompressor {
    SidechainHp hp;
    static std::array<float,20> noEq(std::array<float,20> values){values[13]=0;return values;}
    void setHpTarget(){
        if(controls[13]>=.5f&&(controls[16]!=.5f||controls[17]!=1))throw std::runtime_error("Bell/LP EQ outside HP model");
        hp.target=designSidechainHp(controls[14],controls[13]>=.5f,sampleRate);
    }
    HpCompressor(const std::array<float,20>& values,bool calibrated):EqOffLiveCompressor(noEq(values),calibrated){
        controls=values;setHpTarget();sidechainTransform=[this](auto x){return hp.step(x);};
    }
    HpCompressor(const HpCompressor&)=delete;HpCompressor& operator=(const HpCompressor&)=delete;
    void update(const std::array<float,20>& values){EqOffLiveCompressor::update(noEq(values));controls=values;setHpTarget();}
};
}
