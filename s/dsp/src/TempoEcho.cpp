// SPDX-License-Identifier: MIT
#include <qnd/TempoEcho.h>
#include <algorithm>
#include <cmath>
#include <limits>
namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
float bounded(float v,float lo,float hi,float fallback) noexcept {return std::isfinite(v)?std::clamp(v,lo,hi):fallback;}
double tiny(double v) noexcept {return std::abs(v)<1e-25?0:v;}
}
void TempoEcho::Ramp::set(double x,std::size_t n) noexcept {if(target==x)return;target=x;remaining=n;step=n?(x-value)/double(n):0;if(!n)snap(x);}
double TempoEcho::Ramp::next() noexcept {if(remaining){value+=step;if(--remaining==0)value=target;}return value;}
void TempoEcho::Head::set(double x) noexcept {
    if(std::abs(x-std::round(x))<1e-9)x=std::round(x);
    samples=x;whole=std::size_t(x);fraction=x-double(whole);
}
double TempoEcho::Filter::tick(double x,double hpPole,double lpPole) noexcept {
    const double h=x-hpIn+hpPole*hpOut;hpIn=x;hpOut=tiny(h);
    // Normalized high-pass: changing Low Cut does not boost loop treble.
    const double y=h*(.5+.5*hpPole);low=tiny(low+(1-lpPole)*(y-low));return low;
}
TempoEchoParameters TempoEcho::sanitize(TempoEchoParameters p) noexcept {
    if(p.timeMode!=EchoTimeMode::Free&&p.timeMode!=EchoTimeMode::ManualTempo&&p.timeMode!=EchoTimeMode::HostTempo)p.timeMode=EchoTimeMode::Free;
    if(int(p.division)<0||int(p.division)>int(EchoDivision::Whole))p.division=EchoDivision::Quarter;
    if(p.feel!=EchoFeel::Straight&&p.feel!=EchoFeel::Dotted&&p.feel!=EchoFeel::Triplet)p.feel=EchoFeel::Straight;
    if(p.routing!=EchoRouting::Stereo&&p.routing!=EchoRouting::PingPong)p.routing=EchoRouting::Stereo;
    p.freeTimeMs=bounded(p.freeTimeMs,.1f,8000,375);p.manualBpm=bounded(p.manualBpm,30,300,110);
    if(!std::isfinite(p.hostBpm)||p.hostBpm<30||p.hostBpm>300)p.hostBpm=0;
    p.mix=bounded(p.mix,0,1,.35f);p.feedback=bounded(p.feedback,0,.9f,.42f);
    p.lowCutHz=bounded(p.lowCutHz,10,1000,100);p.highCutHz=bounded(p.highCutHz,200,18000,6000);
    p.width=bounded(p.width,0,1,1);p.returnDb=bounded(p.returnDb,-18,12,0);return p;
}
TempoEchoParameters TempoEcho::forVoice(EchoVoice voice) noexcept {
    TempoEchoParameters p;
    if(voice==EchoVoice::DottedPingPong){p.division=EchoDivision::Eighth;p.feel=EchoFeel::Dotted;p.routing=EchoRouting::PingPong;p.mix=.4f;p.feedback=.52f;p.lowCutHz=150;p.highCutHz=4000;}
    if(voice==EchoVoice::DarkTriplet){p.division=EchoDivision::Eighth;p.feel=EchoFeel::Triplet;p.mix=.32f;p.feedback=.58f;p.lowCutHz=220;p.highCutHz=2800;}
    return p;
}
EchoTiming TempoEcho::resolveTiming(TempoEchoParameters p,double sampleRate) noexcept {
    p=sanitize(p);if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>192000)sampleRate=48000;
    EchoTiming t;t.usingHostTempo=p.timeMode==EchoTimeMode::HostTempo&&p.hostBpm!=0;t.hostFallback=p.timeMode==EchoTimeMode::HostTempo&&!t.usingHostTempo;
    t.bpm=p.timeMode==EchoTimeMode::Free?0:t.usingHostTempo?p.hostBpm:p.manualBpm;
    if(p.timeMode==EchoTimeMode::Free)t.requestedSeconds=p.freeTimeMs*.001;
    else {const double beats[]={.125,.25,.5,1,2,4};const double feel=p.feel==EchoFeel::Dotted?1.5:p.feel==EchoFeel::Triplet?2./3.:1;
        t.requestedSeconds=60/t.bpm*beats[int(p.division)]*feel;}
    t.effectiveSeconds=std::clamp(t.requestedSeconds,1/sampleRate,maximumDelaySeconds);
    t.clamped=t.effectiveSeconds!=t.requestedSeconds;return t;
}
std::array<double,2> TempoEcho::mixGains(float mix) noexcept {
    const double m=bounded(mix,0,1,.35f);return m<=.5?std::array<double,2>{1,2*m}:std::array<double,2>{2*(1-m),1};
}
bool TempoEcho::prepare(double sampleRate) noexcept {
    if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>192000)return false;
    prepared_=false;rate_=sampleRate;capacity_=std::size_t(std::ceil(maximumDelaySeconds*rate_))+2;
    try{history_.resize(capacity_*2);}catch(...){return false;}
    fadeFrames_=std::max<std::size_t>(1,std::size_t(std::ceil(.02*rate_)));timeFadeFrames_=std::max<std::size_t>(1,std::size_t(std::ceil(.05*rate_)));
    prepared_=true;reset();return true;
}
void TempoEcho::beginTimeChange(double samples) noexcept {
    if(std::abs(samples-current_.samples)<1e-6)return;
    next_.set(samples);transitionRemaining_=timeFadeFrames_;
}
void TempoEcho::update(bool snap) noexcept {
    const auto g=mixGains(requested_.mix);const bool active=requested_.enabled&&requested_.mix>0;
    const double values[]={requested_.enabled?g[0]:1,active?g[1]:0,active?1.:0.,requested_.feedback,
        std::exp(-2*pi*requested_.lowCutHz/rate_),std::exp(-2*pi*std::min(double(requested_.highCutHz),rate_*.45)/rate_),
        requested_.routing==EchoRouting::PingPong?1.:0.,requested_.width,std::pow(10.,requested_.returnDb/20.)};
    Ramp* ramps[]={&dry_,&wet_,&send_,&feedback_,&lowPole_,&highPole_,&ping_,&width_,&trim_};
    for(int i=0;i<9;++i)if(snap)ramps[i]->snap(values[i]);else ramps[i]->set(values[i],fadeFrames_);
    pendingSamples_=resolveTiming(requested_,rate_).effectiveSeconds*rate_;
    if(snap){current_.set(pendingSamples_);next_=current_;transitionRemaining_=0;}
    else if(!transitionRemaining_)beginTimeChange(pendingSamples_);
}
void TempoEcho::setParameters(TempoEchoParameters p) noexcept {requested_=sanitize(p);if(prepared_)update(false);}
void TempoEcho::reset() noexcept {write_=valid_=0;filters_={};overloads_=inputGuards_=0;update(true);}
double TempoEcho::tap(std::size_t channel,const Head& h) const noexcept {
    const auto at=[&](std::size_t age){if(age>valid_)return 0.;const auto index=write_>=age?write_-age:write_+capacity_-age;return double(history_[channel*capacity_+index]);};
    const double a=at(h.whole);return a+h.fraction*(at(h.whole+1)-a);
}
std::array<float,2> TempoEcho::processSample(float left,float right) noexcept {
    const double in[]={std::isfinite(left)?double(left):0.,std::isfinite(right)?double(right):0.};
    if(!prepared_)return {float(in[0]),float(in[1])};
    const double dry=dry_.next(),wet=wet_.next()*trim_.next(),send=send_.next(),fb=feedback_.next(),hp=lowPole_.next(),lp=highPole_.next(),ping=ping_.next(),width=width_.next();
    const double a=transitionRemaining_?1-double(transitionRemaining_)/double(timeFadeFrames_):0;
    double delayed[2]{},filtered[2]{};
    for(std::size_t ch=0;ch<2;++ch){delayed[ch]=tap(ch,current_);if(transitionRemaining_)delayed[ch]+=a*(tap(ch,next_)-delayed[ch]);filtered[ch]=filters_[ch].tick(delayed[ch],hp,lp);}
    const double inputL=in[0]*send,inputR=in[1]*send;
    inputGuards_+=std::abs(inputL)>8.;
    inputGuards_+=std::abs(inputR)>8.;
    const double l=std::clamp(inputL,-8.,8.),r=std::clamp(inputR,-8.,8.);
    const double injection[]={l+ping*(.5*(l+r)-l),(1-ping)*r};
    for(std::size_t ch=0;ch<2;++ch){double x=injection[ch]+fb*(filtered[ch]+ping*(filtered[1-ch]-filtered[ch]));
        if(!std::isfinite(x)||std::abs(x)>16){++overloads_;x=std::isfinite(x)?std::clamp(x,-16.,16.):0;}
        history_[ch*capacity_+write_]=float(tiny(x));}
    if(++write_==capacity_)write_=0;if(valid_<capacity_)++valid_;
    const double mid=.5*(delayed[0]+delayed[1]),side=.5*(delayed[0]-delayed[1])*width;
    const double voiced[]={mid+side,mid-side};std::array<float,2> result{};
    for(std::size_t ch=0;ch<2;++ch){const double x=dry*in[ch]+wet*voiced[ch];result[ch]=dry==1&&wet==0?float(in[ch]):float(std::clamp(x,-double(std::numeric_limits<float>::max()),double(std::numeric_limits<float>::max())));}
    if(transitionRemaining_&&--transitionRemaining_==0){current_=next_;beginTimeChange(pendingSamples_);}
    return result;
}
void TempoEcho::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
}
