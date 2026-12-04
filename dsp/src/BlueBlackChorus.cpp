// SPDX-License-Identifier: MIT
#include <qnd/BlueBlackChorus.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
double tiny(double x) noexcept {return std::abs(x)<1e-25?0.:x;}
float bounded(float x,float lo,float hi,float fallback) noexcept {
    return std::isfinite(x)?std::clamp(x,lo,hi):fallback;
}
double advance(double phase,double hz,double rate) noexcept {
    phase+=hz/rate;
    return phase>=1.?phase-1.:phase;
}
float finiteFloat(double x) noexcept {
    return float(std::clamp(x,-double(std::numeric_limits<float>::max()),
                             double(std::numeric_limits<float>::max())));
}
}

void BlueBlackChorus::Ramp::set(double x,std::size_t frames) noexcept {
    if(target==x)return;
    target=x;remaining=frames;step=frames?(x-value)/double(frames):0.;
    if(!frames)snap(x);
}
double BlueBlackChorus::Ramp::next() noexcept {
    if(remaining){value+=step;if(--remaining==0)value=target;}
    return value;
}
void BlueBlackChorus::Mono::clearSignal() noexcept {
    valid=0;highInput=highOutput=preLow=postLow=0.;
}
double BlueBlackChorus::Mono::tap(double age) const noexcept {
    const auto n=std::size_t(age);
    const double fraction=age-double(n);
    const auto at=[&](std::size_t offset) noexcept {
        return offset>=valid?0.:double(history[(write-1-offset)&mask]);
    };
    return at(n)+fraction*(at(n+1)-at(n));
}
double BlueBlackChorus::Mono::wet(double input,double delaySamples,double send,
                                   double preHpPole,double preLpPole) noexcept {
    const double x=std::clamp(input*send,-8.,8.);
    const double high=tiny(x-highInput+preHpPole*highOutput);
    highInput=x;highOutput=high;
    preLow=tiny(preLow+(1.-preLpPole)*(high-preLow));
    history[write]=float(preLow);
    write=(write+1)&mask;
    valid=std::min(valid+1,capacity);
    const double delayed=tap(delaySamples);
    postLow=tiny(postLow+(1.-tonePole.next())*(delayed-postLow));
    return postLow;
}

BlueBlackChorusParameters BlueBlackChorus::sanitize(BlueBlackChorusParameters p) noexcept {
    p.amount=bounded(p.amount,0.f,1.f,.75f);
    for(auto& ch:p.channel){
        ch.rateHz=bounded(ch.rateHz,.12f,6.f,.8f);
        ch.depth=bounded(ch.depth,0.f,1.f,.5f);
        ch.eq=bounded(ch.eq,0.f,1.f,.65f);
        ch.level=bounded(ch.level,0.f,1.f,1.f);
    }
    return p;
}
double BlueBlackChorus::tonePole(float eq) const noexcept {
    // Authored listening start, not a recovered potentiometer/filter law.
    const double cutoff=std::min(1800.*std::pow(10000./1800.,double(eq)),
                                 sampleRate_*.43);
    return std::exp(-2.*pi*cutoff/sampleRate_);
}
void BlueBlackChorus::update(bool snap) noexcept {
    const bool active=requested_.enabled&&requested_.amount>0.f;
    const double wet=requested_.enabled?requested_.amount:0.;
    const double send=active?1.:0.;
    const double linked=requested_.linked?1.:0.;
    if(snap){amount_.snap(wet);send_.snap(send);phaseLink_.snap(linked);}
    else{amount_.set(wet,controlFrames_);send_.set(send,controlFrames_);
         phaseLink_.set(linked,linkFrames_);}
    for(std::size_t ch=0;ch<2;++ch){
        const auto& p=requested_.channel[ch==1&&requested_.linked?0:ch];
        auto& core=mono_[ch];
        if(snap){core.rate.snap(p.rateHz);core.depth.snap(p.depth);
                 core.level.snap(p.level);core.tonePole.snap(tonePole(p.eq));}
        else{core.rate.set(p.rateHz,controlFrames_);
             core.depth.set(p.depth,controlFrames_);
             core.level.set(p.level,controlFrames_);
             core.tonePole.set(tonePole(p.eq),controlFrames_);}
    }
}
bool BlueBlackChorus::prepare(double sampleRate) noexcept {
    prepared_=false;
    if(!std::isfinite(sampleRate)||sampleRate<8000.||sampleRate>192000.)return false;
    std::size_t capacity=1;
    while(capacity<std::size_t(std::ceil(.025*sampleRate))+8)capacity*=2;
    std::array<std::vector<float>,2> staged;
    try{for(auto& buffer:staged)buffer.resize(capacity);}
    catch(...){return false;}
    for(std::size_t ch=0;ch<2;++ch){
        mono_[ch].history.swap(staged[ch]);
        mono_[ch].capacity=capacity;mono_[ch].mask=capacity-1;
    }
    sampleRate_=sampleRate;
    controlFrames_=std::max<std::size_t>(1,std::size_t(std::lround(.02*sampleRate)));
    linkFrames_=std::max<std::size_t>(1,std::size_t(std::lround(.05*sampleRate)));
    preHpPole_=std::exp(-2.*pi*35./sampleRate_);
    preLpPole_=std::exp(-2.*pi*std::min(9000.,sampleRate_*.43)/sampleRate_);
    prepared_=true;reset();return true;
}
void BlueBlackChorus::reset() noexcept {
    for(auto& core:mono_){core.write=0;core.clearSignal();core.phase=.137;}
    if(prepared_)update(true);
}
void BlueBlackChorus::setParameters(BlueBlackChorusParameters p) noexcept {
    const bool wasLinked=requested_.linked;
    requested_=sanitize(p);
    if(!prepared_)return;
    // Once fully linked, the right clock follows the left. This keeps unlink
    // continuous; interrupted link fades retain their current right phase.
    if(wasLinked&&!requested_.linked&&phaseLink_.value>=1.)
        mono_[1].phase=mono_[0].phase;
    update(false);
}
std::array<float,2> BlueBlackChorus::processSample(float left,float right) noexcept {
    const double input[]={std::isfinite(left)?double(left):0.,
                          std::isfinite(right)?double(right):0.};
    if(!prepared_)return {finiteFloat(input[0]),finiteFloat(input[1])};
    const double amount=amount_.next(),send=send_.next(),link=phaseLink_.next();
    const double rateL=mono_[0].rate.next(),rateR=mono_[1].rate.next();
    const double depthL=mono_[0].depth.next(),depthR=mono_[1].depth.next();
    const double levelL=mono_[0].level.next(),levelR=mono_[1].level.next();
    const double waveL=std::sin(2.*pi*mono_[0].phase);
    const double waveR=std::sin(2.*pi*mono_[1].phase);
    const double linkedWaveR=waveR+link*(waveL-waveR);
    // Provisional musical range: 8 ms centre, +/-2.5 ms at full Depth.
    // The First Edition establishes topology, not this numerical law.
    const double ageL=(8.+2.5*depthL*waveL)*.001*sampleRate_;
    const double ageR=(8.+2.5*depthR*linkedWaveR)*.001*sampleRate_;
    const double wetL=mono_[0].wet(input[0],ageL,send,preHpPole_,preLpPole_);
    const double wetR=mono_[1].wet(input[1],ageR,send,preHpPole_,preLpPole_);
    mono_[0].phase=advance(mono_[0].phase,rateL,sampleRate_);
    mono_[1].phase=advance(mono_[1].phase,rateR,sampleRate_);
    if(link==1.&&requested_.linked)mono_[1].phase=mono_[0].phase;
    if(send==0.&&amount==0.)for(auto& core:mono_)core.clearSignal();
    if(amount==0.)return {float(input[0]),float(input[1])};
    return {finiteFloat(input[0]+amount*levelL*wetL),
            finiteFloat(input[1]+amount*levelR*wetR)};
}
void BlueBlackChorus::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t i=0;i<frames;++i){
        const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];
    }
}
std::size_t BlueBlackChorus::delayStorageBytes() const noexcept {
    return (mono_[0].history.capacity()+mono_[1].history.capacity())*sizeof(float);
}

} // namespace qnd::mitfx
