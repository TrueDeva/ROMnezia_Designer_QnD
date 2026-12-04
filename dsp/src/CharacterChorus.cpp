// SPDX-License-Identifier: MIT
#include <qnd/CharacterChorus.h>
#include <algorithm>
#include <cmath>
#include <limits>
namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
double tiny(double x) noexcept {return std::abs(x)<1e-25?0:x;}
float bounded(float x,float lo,float hi,float fallback) noexcept {return std::isfinite(x)?std::clamp(x,lo,hi):fallback;}
double random(std::uint32_t& x) noexcept {x^=x<<13;x^=x>>17;x^=x<<5;return double(x>>8)/16777216.;}
}
void CharacterChorus::Ramp::set(double x,std::size_t n) noexcept {if(target==x)return;target=x;remaining=n;step=n?(x-value)/double(n):0;if(!n)snap(x);}
double CharacterChorus::Ramp::next() noexcept {if(remaining){value+=step;if(--remaining==0)value=target;}return value;}
double CharacterChorus::Filter::hp(double x,double pole) noexcept {const double y=x-highInput+pole*highOutput;highInput=x;highOutput=tiny(y);return y;}
double CharacterChorus::Filter::lp(double x,double pole) noexcept {low=tiny(low+(1-pole)*(x-low));return low;}
CharacterChorusParameters CharacterChorus::forVoice(ChorusVoice voice) noexcept {
    CharacterChorusParameters p;
    if(voice==ChorusVoice::WarmCharacter){p.warmth=1;}
    if(voice==ChorusVoice::IrregularMotion){p.warmth=1;p.irregularity=1;p.width=.85f;p.motion=1.1f;}
    return p;
}
CharacterChorusParameters CharacterChorus::sanitize(CharacterChorusParameters p) noexcept {
    p.mix=bounded(p.mix,0,1,.75f);p.width=bounded(p.width,0,1,.7f);p.motion=bounded(p.motion,0,1.5f,1);
    p.warmth=bounded(p.warmth,0,1,0);p.irregularity=bounded(p.irregularity,0,1,0);p.returnDb=bounded(p.returnDb,-18,12,0);return p;
}
std::array<double,2> CharacterChorus::mixGains(float mix) noexcept {
    const double m=bounded(mix,0,1,.75f);
    // Generous parallel centre; transparent at zero, wet-only at one.
    return m<=.5?std::array<double,2>{1,2*m}:std::array<double,2>{2*(1-m),1};
}
bool CharacterChorus::prepare(double sampleRate) noexcept {
    if(!std::isfinite(sampleRate)||sampleRate<8000||sampleRate>192000)return false;
    prepared_=false;rate_=sampleRate;capacity_=1;
    while(capacity_<std::size_t(std::ceil(.025*rate_))+8)capacity_*=2;
    try{history_.resize(capacity_*2);}catch(...){return false;}mask_=capacity_-1;
    fadeFrames_=std::max<std::size_t>(1,std::size_t(.02*rate_));
    hpPole_=std::exp(-2*pi*35/rate_);lpPole_=std::exp(-2*pi*std::min(8500.,rate_*.43)/rate_);
    colourPole_=std::exp(-2*pi*240/rate_);glidePole_=std::exp(-1/(.16*rate_));sidePole_=std::exp(-2*pi*250/rate_);
    prepared_=true;reset();return true;
}
void CharacterChorus::update(bool snap) noexcept {
    const auto gains=mixGains(requested_.mix);const bool active=requested_.enabled&&requested_.mix>0;
    const double values[]={requested_.enabled?gains[0]:1,active?gains[1]:0,active?1.:0.,requested_.width,requested_.motion,requested_.warmth,requested_.irregularity,std::pow(10.,requested_.returnDb/20.)};
    Ramp* ramps[]={&dry_,&wet_,&send_,&width_,&motion_,&warmth_,&irregularity_,&trim_};
    for(int i=0;i<8;++i)if(snap)ramps[i]->snap(values[i]);else ramps[i]->set(values[i],fadeFrames_);
}
void CharacterChorus::reset() noexcept {
    write_=valid_=randomCountdown_=0;phase_=.137;inputFilters_={};outputFilters_={};sideFilters_={};colourLow_={};glide_={};randomTarget_={};lastWarmth_=-1;
    random_={0x238a154bu,0x981ac25du};update(true);
}
void CharacterChorus::setParameters(CharacterChorusParameters p) noexcept {requested_=sanitize(p);if(prepared_)update(false);}
double CharacterChorus::tap(std::size_t ch,double age) const noexcept {
    const auto n=std::size_t(age);const double f=age-double(n);
    const auto at=[&](std::size_t a){return a>=valid_?0.:double(history_[ch*capacity_+((write_-1-a)&mask_)]);};
    // Linear interpolation is deliberately cheap and gently darkens the wet path.
    return at(n)+f*(at(n+1)-at(n));
}
std::array<float,2> CharacterChorus::processSample(float left,float right) noexcept {
    const double in[]={std::isfinite(left)?double(left):0.,std::isfinite(right)?double(right):0.};
    if(!prepared_)return {float(in[0]),float(in[1])};
    const double dry=dry_.next(),wet=wet_.next()*trim_.next(),send=send_.next();
    const double width=width_.next()/.7,motion=motion_.next(),warmth=warmth_.next(),irregularity=irregularity_.next();
    if(randomCountdown_==0){for(std::size_t ch=0;ch<2;++ch)randomTarget_[ch]=2*random(random_[ch])-1;
        randomCountdown_=std::size_t(rate_*(.65+.7*random(random_[0])));}
    --randomCountdown_;
    for(std::size_t ch=0;ch<2;++ch){
        glide_[ch]+=(1-glidePole_)*(randomTarget_[ch]-glide_[ch]);
        double x=std::clamp(in[ch]*send,-8.,8.);colourLow_[ch]=tiny(colourLow_[ch]+(1-colourPole_)*(x-colourLow_[ch]));
        // New low-band coloration, not a recovered compander or pedal circuit.
        const double low=colourLow_[ch];const double shaped=low/std::sqrt(1+16*low*low);
        x+=warmth*(.25*shaped+.4*(shaped-low));
        x=inputFilters_[ch].hp(x,hpPole_);x=inputFilters_[ch].lp(x,lpPole_);
        history_[ch*capacity_+write_]=float(x);
    }
    write_=(write_+1)&mask_;valid_=std::min(valid_+1,capacity_);
    const double triangle=1-4*std::abs(phase_-.5);double delayed[2]{};
    for(std::size_t ch=0;ch<2;++ch){const double regular=ch?-triangle:triangle;
        const double wave=regular+irregularity*(glide_[ch]-regular);
        const double age=(6.157+1.612*motion*wave)*.001*rate_;
        delayed[ch]=tap(ch,std::clamp(age,2.,double(mask_-2)));
    }
    phase_+=.50633/rate_;if(phase_>=1)phase_-=1;
    // Inverted low-band sum reinforces rather than notches the bass. Keep
    // slow low-frequency pitch motion out of the widened difference signal.
    const double mid=-.175*(delayed[0]+delayed[1]);double side=.825*(delayed[0]-delayed[1])*width;
    for(auto& filter:sideFilters_)side=filter.hp(side,sidePole_)*(.5+.5*sidePole_);
    const double wetSignals[]={mid+side,mid-side};std::array<float,2> result{};
    if(warmth!=lastWarmth_){lastWarmth_=warmth;tonePole_=std::exp(-2*pi*std::min(8500.-warmth*2800.,rate_*.43)/rate_);}
    for(std::size_t ch=0;ch<2;++ch){const double voiced=outputFilters_[ch].lp(wetSignals[ch],tonePole_);
        const double x=dry*in[ch]+wet*voiced;
        result[ch]=dry==1&&wet==0?float(in[ch]):float(std::clamp(x,-double(std::numeric_limits<float>::max()),double(std::numeric_limits<float>::max())));}
    return result;
}
void CharacterChorus::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
}
