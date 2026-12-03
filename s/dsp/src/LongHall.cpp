// SPDX-License-Identifier: MIT
#include "qnd/LongHall.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846, norm=.3535533905932737622;
double clean(double x) noexcept { return std::isfinite(x)&&std::abs(x)>=1e-30?x:0.; }
float store(double x) noexcept {
    constexpr double limit=std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(clean(x),-limit,limit));
}
constexpr std::array<double,8> lateMs{39.354,39.375,99.813,118.188,133.292,139.375,245.438,260.667};
constexpr std::array<double,8> loopMs{3.1,5.3,7.9,11.3,13.9,17.3,19.7,23.3};
constexpr double inputMs[2][4]={{9.313,15.313,26.750,47.521},{8.083,12.667,24.271,47.521}};
constexpr double earlyMs[2][4]={{19.2,27.5,41.9,64.3},{24.6,34.9,52.5,76.3}};
constexpr double earlyGain[4]={.08,.065,.05,.045};
constexpr double outL[8]={1,1,-1,-1,1,1,-1,-1};
constexpr double outR[8]={1,-1,-1,1,-1,1,1,-1};
}
double LongHall::Line::read(const std::vector<float>& a) const noexcept { return valid<length?0.:a[offset+position]; }
double LongHall::Line::tap(const std::vector<float>& a,std::size_t age) const noexcept {
    return age>valid?0.:a[offset+(position+length-age)%length];
}
void LongHall::Line::write(std::vector<float>& a,double x) noexcept {
    a[offset+position]=store(x);valid=std::min(length,valid+1); if(++position==length)position=0;
}
double LongHall::Line::allpass(std::vector<float>& a,double x,double g) noexcept {
    const double y=read(a)-g*x;write(a,x+g*y);return y;
}
void LongHall::Ramp::set(double x,std::size_t n) noexcept {
    if(x==target)return;target=x;remaining=n;
    if(n)step=(x-value)/double(n);else snap(x);
}
double LongHall::Ramp::next() noexcept {
    if(remaining){value+=step;if(--remaining==0)value=target;}return value;
}
LongHallParameters LongHall::sanitize(LongHallParameters p) noexcept {
    p.mix=std::isfinite(p.mix)?std::clamp(p.mix,0.f,1.f):.45f;
    p.lengthSeconds=std::isfinite(p.lengthSeconds)?std::clamp(p.lengthSeconds,1.f,12.f):6.2f;
    return p;
}
std::array<double,2> LongHall::mixGains(float x) noexcept {
    const double m=std::isfinite(x)?std::clamp(double(x),0.,1.):.45;
    return m<=.5?std::array<double,2>{1.,4*m*m}:std::array<double,2>{4*(1-m)*(1-m),1.};
}
bool LongHall::prepare(double sampleRate) noexcept {
    if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>192000)return false;
    prepared_=false;rate_=sampleRate;std::size_t offset=0;
    auto assign=[&](Line& l,double ms){l={offset,std::max<std::size_t>(1,std::size_t(std::llround(ms*.001*rate_))),0};offset+=l.length;};
    // Observed timing magnitudes inform new geometry; these are not native wiring/coefficients.
    for(std::size_t i=0;i<8;++i){
        assign(late_[i],lateMs[i]);
        // Avoid duplicate/common-factor resonances at each host rate.
        --late_[i].length;
        do{++late_[i].length;}while([&]{for(std::size_t j=0;j<i;++j)if(std::gcd(late_[i].length,late_[j].length)!=1)return true;return false;}());
        offset=late_[i].offset+late_[i].length;
        assign(loopDiffusers_[i],loopMs[i]);
        loopSeconds_[i]=double(late_[i].length+loopDiffusers_[i].length)/rate_;
    }
    for(std::size_t ch=0;ch<2;++ch){
        for(std::size_t j=0;j<4;++j){assign(inputDiffusers_[ch][j],inputMs[ch][j]);earlyAge_[ch][j]=std::size_t(std::llround(earlyMs[ch][j]*.001*rate_));}
        assign(inputHistory_[ch],80.);inputAge_[ch]=std::size_t(std::llround(.0192*rate_));
    }
    try{arena_.assign(offset,0.f);}catch(...){return false;}
    const auto pole=[&](double hz){return std::exp(-2*pi*hz/rate_);};
    inputPole_=pole(32);lowPole_=pole(800);highPole_=pole(2500);outputPole_=pole(6300);
    fadeFrames_=std::size_t(std::llround(rate_*.02));feedbackFrames_=std::size_t(std::llround(rate_*.1));
    prepared_=true;reset();return true;
}
void LongHall::update(bool snap) noexcept {
    const auto gains=mixGains(requested_.mix);const bool audible=requested_.enabled&&requested_.mix>0;
    const auto set=[&](Ramp& r,double x,std::size_t frames){if(snap)r.snap(x);else r.set(x,frames);};
    set(dry_,requested_.enabled?gains[0]:1.,fadeFrames_);
    set(wet_,audible?gains[1]:0.,fadeFrames_);set(send_,audible?1.:0.,fadeFrames_);
    const double t[3]={requested_.lengthSeconds,.94*requested_.lengthSeconds,.36*requested_.lengthSeconds};
    for(std::size_t i=0;i<8;++i)for(std::size_t b=0;b<3;++b)
        set(feedback_[i][b],std::pow(10.,-3*loopSeconds_[i]/t[b]),feedbackFrames_);
}
void LongHall::reset() noexcept {
    std::fill(arena_.begin(),arena_.end(),0.f);
    resetRealtime();
}
void LongHall::resetRealtime() noexcept {
    for(auto& l:late_)l.position=l.valid=0;for(auto& l:loopDiffusers_)l.position=l.valid=0;
    for(auto& channel:inputDiffusers_)for(auto& l:channel)l.position=l.valid=0;
    for(auto& l:inputHistory_)l.position=l.valid=0;
    lowState_={};highState_={};inputLow_={};outputLow_={};update(true);
}
void LongHall::setParameters(const LongHallParameters& p) noexcept { requested_=sanitize(p);if(prepared_)update(false); }
std::array<float,2> LongHall::processSample(float left,float right) noexcept {
    const double dryIn[2]={std::isfinite(left)?left:0.,std::isfinite(right)?right:0.};
    if(!prepared_)return {float(dryIn[0]),float(dryIn[1])};
    const double dry=dry_.next(),wet=wet_.next(),send=send_.next();
    double diffused[2]{},early[2]{};
    for(std::size_t ch=0;ch<2;++ch){
        inputLow_[ch]=clean(inputPole_*inputLow_[ch]+(1-inputPole_)*dryIn[ch]*send);
        const double hp=dryIn[ch]*send-inputLow_[ch];
        diffused[ch]=inputHistory_[ch].tap(arena_,inputAge_[ch]);
        for(std::size_t j=0;j<4;++j)early[ch]+=earlyGain[j]*inputHistory_[ch].tap(arena_,earlyAge_[ch][j]);
        inputHistory_[ch].write(arena_,hp);
        constexpr double g[4]={.62,.62,.55,.5};
        for(std::size_t j=0;j<4;++j)diffused[ch]=inputDiffusers_[ch][j].allpass(arena_,diffused[ch],g[j]);
    }
    std::array<double,8> v{};double returnL=0,returnR=0;
    for(std::size_t i=0;i<8;++i){
        const double x=late_[i].read(arena_);returnL+=outL[i]*x*norm;returnR+=outR[i]*x*norm;
        lowState_[i]=clean(lowPole_*lowState_[i]+(1-lowPole_)*x);
        highState_[i]=clean(highPole_*highState_[i]+(1-highPole_)*x);
        const double gl=feedback_[i][0].next(),gm=feedback_[i][1].next(),gh=feedback_[i][2].next();
        v[i]=loopDiffusers_[i].allpass(arena_,gh*x+(gm-gh)*highState_[i]+(gl-gm)*lowState_[i],.5);
    }
    // Orthogonal 8x8 Hadamard feedback: energy preserving before passive damping.
    for(std::size_t stride=1;stride<8;stride*=2)for(std::size_t base=0;base<8;base+=2*stride)
        for(std::size_t j=0;j<stride;++j){const double a=v[base+j],b=v[base+j+stride];v[base+j]=a+b;v[base+j+stride]=a-b;}
    for(std::size_t i=0;i<8;++i)late_[i].write(arena_,norm*(v[i]+diffused[0]+(i%2?-diffused[1]:diffused[1])));
    const double returns[2]={returnL+early[0]-.02*early[1],returnR+early[1]+.02*early[0]};
    std::array<float,2> result{};
    for(std::size_t ch=0;ch<2;++ch){
        outputLow_[ch]=clean(outputPole_*outputLow_[ch]+(1-outputPole_)*returns[ch]);
        result[ch]=(dry==1.&&wet==0.)?float(dryIn[ch]):store(dry*dryIn[ch]+wet*1.25*outputLow_[ch]);
    }
    return result;
}
void LongHall::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right)return;
    for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
}
