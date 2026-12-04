// SPDX-License-Identifier: MIT
// Independently authored standard bilinear peaking/HP/LP biquads and controls.
// Formula reference: https://www.w3.org/TR/audio-eq-cookbook/ (RBJ cookbook).
#include "qnd/Equalizer.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
constexpr double butterQ=.7071067811865475;
float bound(float x,float lo,float hi,float fallback) noexcept {
    return std::isfinite(x)?std::clamp(x,lo,hi):fallback;
}
double flush(double x) noexcept {return std::abs(x)<1.e-28?0.:x;}
float audio(double x) noexcept {
    constexpr double limit=std::numeric_limits<float>::max();return float(std::clamp(x,-limit,limit));
}
std::array<double,5> coefficients(int type,double rate,double hz,double q,double gain) noexcept {
    hz=std::clamp(hz,20.,rate*.45);
    const double w=2.*pi*hz/rate,cs=std::cos(w),sn=std::sin(w),alpha=sn/(2.*q);
    double b0,b1,b2,a0,a1,a2;
    if(type==0) {
        const double a=std::pow(10.,gain/40.);
        b0=1.+alpha*a;b1=-2.*cs;b2=1.-alpha*a;
        a0=1.+alpha/a;a1=-2.*cs;a2=1.-alpha/a;
    } else {
        b0=(1.+(type==1?cs:-cs))*.5;b1=(type==1?-2.:2.)*b0;b2=b0;
        a0=1.+alpha;a1=-2.*cs;a2=1.-alpha;
    }
    return {b0/a0,b1/a0,b2/a0,a1/a0,a2/a0};
}
}
EqualizerParameters Equalizer::sanitize(EqualizerParameters p) noexcept {
    if(p.mode!=EqMode::Graphic8&&p.mode!=EqMode::Parametric5)p.mode=EqMode::Graphic8;
    for(auto& gain:p.graphicDb)gain=bound(gain,-12,12,0);
    const EqualizerParameters defaults;
    for(unsigned i=0;i<3;++i) {
        auto& b=p.bells[i];b.frequency=bound(b.frequency,20,20000,defaults.bells[i].frequency);
        b.gainDb=bound(b.gainDb,-12,12,0);b.q=bound(b.q,.3f,8,.70710678f);
    }
    auto cut=[](EqCut& c,float fallback) noexcept {
        c.frequency=bound(c.frequency,20,20000,fallback);c.q=bound(c.q,.5f,2,.70710678f);
        if(c.slope!=EqSlope::Db12&&c.slope!=EqSlope::Db24)c.slope=EqSlope::Db12;
    };
    cut(p.highPass,40);cut(p.lowPass,16000);p.outputDb=bound(p.outputDb,-12,12,0);return p;
}
float Equalizer::bellQFromNormalized(float value) noexcept {
    const double n=bound(value,0,1,0);
    return float(n<=.75?.3*std::pow(2./.3,n/.75):2.*std::pow(4.,(n-.75)/.25));
}
float Equalizer::normalizedFromBellQ(float value) noexcept {
    const double q=bound(value,.3f,8,.70710678f);
    return float(q<=2?.75*std::log(q/.3)/std::log(2./.3):.75+.25*std::log(q/2.)/std::log(4.));
}
Equalizer::Kernel Equalizer::design(const EqualizerParameters& p,double rate) noexcept {
    Kernel k;
    const auto add=[&](int type,double hz,double q,double gain=0.) noexcept {
        k.c[k.count++]=coefficients(type,rate,hz,q,gain);
    };
    if(p.mode==EqMode::Graphic8) {
        for(unsigned i=0;i<8;++i)if(p.graphicDb[i]!=0.f) {
            // Bands beyond the safe host-rate ceiling are inactive, not stacked
            // onto the same clamped frequency as another graphic band.
            if(graphicFrequencies[i]<=rate*.45)add(0,graphicFrequencies[i],1.,p.graphicDb[i]);
        }
    } else {
        const auto cut=[&](int type,const EqCut& c) noexcept {
            if(!c.enabled)return;
            if(c.slope==EqSlope::Db12)add(type,c.frequency,c.q);
            else {
                // At the neutral Q these form a fourth-order Butterworth pair.
                const double resonance=double(c.q)/butterQ;
                add(type,c.frequency,.541196100146197*resonance);
                add(type,c.frequency,1.306562964876377*resonance);
            }
        };
        cut(1,p.highPass);
        for(const auto& b:p.bells)if(b.enabled&&b.gainDb!=0.f)add(0,b.frequency,b.q,b.gainDb);
        cut(2,p.lowPass);
    }
    return k;
}
bool Equalizer::same(const Kernel& a,const Kernel& b) noexcept {
    if(a.count!=b.count)return false;
    for(std::size_t i=0;i<a.count;++i)if(a.c[i]!=b.c[i])return false;
    return true;
}
bool Equalizer::sameDesign(const EqualizerParameters& a,const EqualizerParameters& b) noexcept {
    if(a.mode!=b.mode)return false;
    if(a.mode==EqMode::Graphic8)return a.graphicDb==b.graphicDb;
    auto sameCut=[](const EqCut& x,const EqCut& y) noexcept {
        return x.enabled==y.enabled&&(!x.enabled||(x.frequency==y.frequency&&x.q==y.q&&x.slope==y.slope));
    };
    if(!sameCut(a.highPass,b.highPass)||!sameCut(a.lowPass,b.lowPass))return false;
    for(unsigned i=0;i<3;++i) {
        const auto& x=a.bells[i];const auto& y=b.bells[i];
        if(x.enabled!=y.enabled)return false;
        if(x.enabled&&(x.frequency!=y.frequency||x.gainDb!=y.gainDb||x.q!=y.q))return false;
    }
    return true;
}
bool Equalizer::prepare(double rate) noexcept {
    if(!std::isfinite(rate)||rate<8000.||rate>384000.)return false;
    sampleRate_=rate;fadeFrames_=std::max(std::size_t(1),std::size_t(std::lround(.02*rate)));
    prepared_=true;reset();return true;
}
void Equalizer::reset() noexcept {
    requested_=sanitize(requested_);desired_=design(requested_,sampleRate_);
    banks_={};for(auto& b:banks_)b.kernel=desired_;
    active_=0;remaining_=0;enable_.snap(requested_.enabled?1.:0.);
    output_.snap(std::pow(10.,requested_.outputDb/20.));
}
void Equalizer::Ramp::set(double targetValue,std::size_t frames) noexcept {
    if(target==targetValue)return;target=targetValue;remaining=frames;
    step=(target-value)/double(frames);
}
double Equalizer::Ramp::next() noexcept {
    if(remaining){value+=step;if(--remaining==0)value=target;}return value;
}
void Equalizer::beginTransition() noexcept {
    if(same(banks_[active_].kernel,desired_))return;
    auto& incoming=banks_[1-active_];incoming={};incoming.kernel=desired_;remaining_=fadeFrames_;
}
void Equalizer::setParameters(const EqualizerParameters& input) noexcept {
    const auto p=sanitize(input);const bool changed=!sameDesign(requested_,p);requested_=p;
    enable_.set(p.enabled?1.:0.,fadeFrames_);output_.set(std::pow(10.,p.outputDb/20.),fadeFrames_);
    if(changed)desired_=design(p,sampleRate_);
    if(prepared_&&remaining_==0)beginTransition();
}
std::array<double,2> Equalizer::Bank::process(double l,double r) noexcept {
    std::array<double,2> out{l,r};
    for(unsigned channel=0;channel<2;++channel)for(std::size_t i=0;i<kernel.count;++i) {
        const auto& c=kernel.c[i];auto& z=state[channel][i];const double x=out[channel];
        const double y=c[0]*x+z[0];
        z[0]=flush(c[1]*x-c[3]*y+z[1]);z[1]=flush(c[2]*x-c[4]*y);out[channel]=y;
    }
    return out;
}
std::array<float,2> Equalizer::processSample(float left,float right) noexcept {
    if(!prepared_)return {left,right};
    const double l=std::isfinite(left)?left:0.,r=std::isfinite(right)?right:0.;
    auto y=banks_[active_].process(l,r);
    if(remaining_) {
        const auto incoming=banks_[1-active_].process(l,r);
        const double blend=double(fadeFrames_-remaining_+1)/double(fadeFrames_);
        for(unsigned c=0;c<2;++c)y[c]+=(incoming[c]-y[c])*blend;
        if(--remaining_==0){active_=1-active_;beginTransition();}
    }
    const double gain=output_.next(),wet=enable_.next();
    if(wet==0.)return {float(l),float(r)};
    return {audio(l+(y[0]*gain-l)*wet),audio(r+(y[1]*gain-r)*wet)};
}
void Equalizer::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
double Equalizer::responseDb(const EqualizerParameters& input,double rate,double frequency) noexcept {
    if(!std::isfinite(rate)||rate<8000||rate>384000||!std::isfinite(frequency)||frequency<=0||frequency>=rate*.5)return 0.;
    const auto p=sanitize(input);if(!p.enabled)return 0.;const auto k=design(p,rate);
    const auto z=std::polar(1.,-2.*pi*frequency/rate),z2=z*z;
    double magnitude=std::pow(10.,p.outputDb/20.);
    for(std::size_t i=0;i<k.count;++i){const auto& c=k.c[i];magnitude*=std::abs((c[0]+c[1]*z+c[2]*z2)/(1.+c[3]*z+c[4]*z2));}
    return 20.*std::log10(std::max(1.e-30,magnitude));
}
}
