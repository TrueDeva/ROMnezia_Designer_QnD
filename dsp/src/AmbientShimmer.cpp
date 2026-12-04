// SPDX-License-Identifier: MIT
#include "qnd/AmbientShimmer.h"
#include "SpectralPitchCloud.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846,norm=.3535533905932737622;
double clean(double x) noexcept {return std::isfinite(x)&&std::abs(x)>=1e-30?x:0.;}
float store(double x) noexcept {constexpr double limit=std::numeric_limits<float>::max();return float(std::clamp(clean(x),-limit,limit));}
constexpr double lateMs[8]={107.3,139.7,181.1,229.3,283.7,349.1,421.3,499.9};
constexpr double loopMs[8]={23.1,31.7,41.3,53.9,67.7,83.3,101.9,127.1};
constexpr double inputMs[6]={31.7,53.1,83.9,127.7,191.3,283.7};
constexpr double outL[8]={1,1,-1,-1,1,1,-1,-1},outR[8]={1,-1,-1,1,-1,1,1,-1};
}
AmbientShimmer::AmbientShimmer()=default;
AmbientShimmer::~AmbientShimmer()=default;
AmbientShimmer::AmbientShimmer(AmbientShimmer&&) noexcept=default;
AmbientShimmer& AmbientShimmer::operator=(AmbientShimmer&&) noexcept=default;
std::size_t AmbientShimmer::spectralStorageBytes() const noexcept {return spectral_?sizeof(SpectralPitchCloud):0;}
double AmbientShimmer::Line::read(const std::vector<float>& a,double age) const noexcept {
    const auto whole=std::size_t(age);const double f=age-double(whole);
    // Prepared/read ages stay inside this line; one subtraction replaces an
    // integer division on every modulated/grain tap without changing indices.
    auto j=position+length-whole;if(j>=length)j-=length;const auto k=j?j-1:length-1;
    return (1-f)*a[offset+j]+f*a[offset+k];
}
double AmbientShimmer::Line::oldest(const std::vector<float>& a) const noexcept {return a[offset+position];}
void AmbientShimmer::Line::write(std::vector<float>& a,double x) noexcept {a[offset+position]=store(x);if(++position==length)position=0;}
double AmbientShimmer::Line::allpass(std::vector<float>& a,double x,double g) noexcept {const double y=oldest(a)-g*x;write(a,x+g*y);return y;}
void AmbientShimmer::Ramp::snap(double x) noexcept {value=target=x;step=0;remaining=0;}
void AmbientShimmer::Ramp::set(double x,std::size_t n) noexcept {if(x==target)return;target=x;remaining=n;if(n)step=(x-value)/double(n);else snap(x);}
double AmbientShimmer::Ramp::next() noexcept {if(remaining){value+=step;if(--remaining==0)value=target;}return value;}
double AmbientShimmer::Oscillator::next() noexcept {const double y=s;const double nextS=s*dc+c*ds;c=c*dc-s*ds;s=nextS;return y;}
AmbientShimmerParameters AmbientShimmer::sanitize(AmbientShimmerParameters p) noexcept {
    if(p.character!=ShimmerCharacter::DarkBloom&&p.character!=ShimmerCharacter::OctaveCloud&&p.character!=ShimmerCharacter::VastSpace)p.character=ShimmerCharacter::DarkBloom;
    auto clamp=[](float x,float lo,float hi,float fallback){return std::isfinite(x)?std::clamp(x,lo,hi):fallback;};
    p.mix=clamp(p.mix,0,1,.45f);p.lengthSeconds=clamp(p.lengthSeconds,5,60,26);
    p.shimmer=clamp(p.shimmer,0,1,0);p.motion=clamp(p.motion,0,1,.7f);p.returnDb=clamp(p.returnDb,-18,12,0);return p;
}
AmbientShimmerParameters AmbientShimmer::forCharacter(ShimmerCharacter c) noexcept {
    AmbientShimmerParameters p;p.character=c;
    if(c==ShimmerCharacter::OctaveCloud){p.lengthSeconds=41;p.shimmer=.75f;p.motion=.16f;p.returnDb=5;}
    else if(c==ShimmerCharacter::VastSpace){p.lengthSeconds=45;p.motion=.22f;p.returnDb=3;}
    return sanitize(p);
}
std::array<double,2> AmbientShimmer::mixGains(float x) noexcept {
    const double m=std::isfinite(x)?std::clamp(double(x),0.,1.):.45;
    return m<=.5?std::array<double,2>{1,4*m*m}:std::array<double,2>{4*(1-m)*(1-m),1};
}
bool AmbientShimmer::prepare(double rate) noexcept {
    if(!std::isfinite(rate)||rate<8000||rate>192000)return false;
    prepared_=false;rate_=rate;std::size_t offset=0;
    auto assign=[&](Line& l,double ms){l={offset,std::max<std::size_t>(1,std::size_t(std::llround(ms*.001*rate_))),0};offset+=l.length;};
    for(std::size_t i=0;i<8;++i){
        auto samples=std::size_t(std::llround(lateMs[i]*.001*rate_));
        while([&]{for(std::size_t j=0;j<i;++j)if(std::gcd(samples,std::size_t(age_[j]))!=1)return true;return false;}())++samples;
        age_[i]=double(samples);assign(late_[i],(age_[i]+.0015*rate_+4)/rate_*1000);
        assign(loopA_[i],loopMs[i]);assign(loopB_[i],loopMs[i]*1.37);
        loopSeconds_[i]=(age_[i]+double(loopA_[i].length+loopB_[i].length))/rate_;
        const double angle=2*pi*(.071+.0217*double(i))/rate_;
        oscillators_[i].ds=std::sin(angle);oscillators_[i].dc=std::cos(angle);
    }
    for(std::size_t ch=0;ch<2;++ch){for(std::size_t j=0;j<6;++j)assign(inputDiffusers_[ch][j],inputMs[j]*(ch?1.071:1));assign(cloudDiffusers_[ch],ch?53:37);}
    try{arena_.assign(offset,0.f);if(!spectral_)spectral_=std::make_unique<SpectralPitchCloud>();}catch(...){return false;}
    spectral_->prepare(rate_);
    const auto pole=[&](double hz){return std::exp(-2*pi*hz/rate_);};
    inputPole_=pole(20);lowPole_=pole(600);highPole_=pole(2200);pitchPole_=pole(std::min(3000.,rate_*.12));pitchHpPole_=pole(55);
    // Broad wet-only low-mid reduction for Vast; Bloom remains bit-exact.
    const double a=std::pow(10.,-3.5/40.),w=2*pi*280/rate_,alpha=std::sin(w)/(2*.65),a0=1+alpha/a;
    vastBell_={(1+alpha*a)/a0,-2*std::cos(w)/a0,(1-alpha*a)/a0,-2*std::cos(w)/a0,(1-alpha/a)/a0};
    fadeFrames_=std::size_t(std::llround(.02*rate_));slowFrames_=std::size_t(std::llround(.1*rate_));
    prepared_=true;reset();return true;
}
void AmbientShimmer::update(bool snap) noexcept {
    const auto gains=mixGains(requested_.mix);const bool audible=requested_.enabled&&requested_.mix>0;
    const auto set=[&](Ramp& r,double x,std::size_t frames){if(snap)r.snap(x);else r.set(x,frames);};
    set(dry_,requested_.enabled?gains[0]:1,fadeFrames_);set(wet_,audible?gains[1]:0,fadeFrames_);set(send_,audible?1:0,fadeFrames_);
    set(amount_,requested_.shimmer,slowFrames_);set(motion_,requested_.motion,slowFrames_);set(trim_,std::pow(10.,requested_.returnDb/20.),fadeFrames_);
    set(cloudFeedback_,.95*std::sqrt(double(requested_.shimmer)),slowFrames_);
    double diffusion=.82,tone=6300,hiRatio=.45,midRatio=.86;
    if(requested_.character==ShimmerCharacter::OctaveCloud){diffusion=.76;tone=4000;hiRatio=.32;}
    if(requested_.character==ShimmerCharacter::VastSpace){diffusion=.86;tone=3600;hiRatio=.45;midRatio=1.;}
    set(lowMidCut_,requested_.character==ShimmerCharacter::VastSpace?1.:0.,slowFrames_);
    set(diffusion_,diffusion,slowFrames_);set(tonePole_,std::exp(-2*pi*tone/rate_),slowFrames_);
    const double times[3]={requested_.lengthSeconds,midRatio*requested_.lengthSeconds,hiRatio*requested_.lengthSeconds};
    for(std::size_t i=0;i<8;++i)for(std::size_t b=0;b<3;++b)set(feedback_[i][b],std::pow(10.,-3*loopSeconds_[i]/times[b]),slowFrames_);
}
void AmbientShimmer::reset() noexcept {
    std::fill(arena_.begin(),arena_.end(),0.f);
    for(auto* lines:{&late_,&loopA_,&loopB_})for(auto& l:*lines)l.position=0;
    for(auto& ch:inputDiffusers_)for(auto& l:ch)l.position=0;for(auto& l:cloudDiffusers_)l.position=0;
    lowState_={};highState_={};inputLow_={};outputLow_={};pitchLow_={};cloud_={};pitchFilter_={};
    vastBellState_={};spectralFeedback_=0;if(spectral_)spectral_->reset();renormCounter_=0;
    for(std::size_t i=0;i<8;++i){const double phase=2*pi*double(i)*.173;oscillators_[i].s=std::sin(phase);oscillators_[i].c=std::cos(phase);}
    update(true);
}
void AmbientShimmer::setParameters(const AmbientShimmerParameters& p) noexcept {requested_=sanitize(p);if(prepared_)update(false);}
std::array<float,2> AmbientShimmer::processSample(float left,float right) noexcept {
    const double in[2]={std::isfinite(left)?left:0.,std::isfinite(right)?right:0.};
    if(!prepared_)return {float(in[0]),float(in[1])};
    const double dry=dry_.next(),wet=wet_.next(),send=send_.next(),amount=amount_.next(),motion=motion_.next(),trim=trim_.next(),diffusion=diffusion_.next(),tonePole=tonePole_.next();
    double input[2]{};
    for(std::size_t ch=0;ch<2;++ch){
        inputLow_[ch]=clean(inputPole_*inputLow_[ch]+(1-inputPole_)*in[ch]*send);input[ch]=in[ch]*send-inputLow_[ch];
        for(std::size_t j=0;j<6;++j)input[ch]=inputDiffusers_[ch][j].allpass(arena_,input[ch],diffusion);
    }
    std::array<double,8> v{};double bed[2]{};
    for(std::size_t i=0;i<8;++i){
        const double age=age_[i]+motion*.0015*rate_*oscillators_[i].next();const double x=late_[i].read(arena_,age);
        bed[0]+=outL[i]*x*norm;bed[1]+=outR[i]*x*norm;
        lowState_[i]=clean(lowPole_*lowState_[i]+(1-lowPole_)*x);highState_[i]=clean(highPole_*highState_[i]+(1-highPole_)*x);
        const double gl=feedback_[i][0].next(),gm=feedback_[i][1].next(),gh=feedback_[i][2].next();
        v[i]=loopA_[i].allpass(arena_,gh*x+(gm-gh)*highState_[i]+(gl-gm)*lowState_[i],.68);
        v[i]=loopB_[i].allpass(arena_,v[i],.63);
    }
    for(std::size_t stride=1;stride<8;stride*=2)for(std::size_t base=0;base<8;base+=2*stride)
        for(std::size_t j=0;j<stride;++j){const double a=v[base+j],b=v[base+j+stride];v[base+j]=a+b;v[base+j+stride]=a-b;}
    for(std::size_t i=0;i<8;++i)late_[i].write(arena_,norm*(v[i]+input[0]+(i%2?-input[1]:input[1])));
    // Reduced-rate spectral cloud removes the periodic grain sweep. Spectral
    // energy mapping is non-expansive; recursive coefficient remains <= .95.
    const double feedback=cloudFeedback_.next();
    double source=feedback*spectralFeedback_;
    for(std::size_t ch=0;ch<2;++ch){
        pitchLow_[ch]=clean(pitchHpPole_*pitchLow_[ch]+(1-pitchHpPole_)*bed[ch]);
        source+=.7071067811865475244*(bed[ch]-pitchLow_[ch]);
    }
    for(auto& state:pitchFilter_){state=clean(pitchPole_*state+(1-pitchPole_)*source);source=state;}
    const auto pitch=spectral_->processSample(source);const double mono=.45*pitch[0]+.55*pitch[1];
    spectralFeedback_=clean(.7*pitch[0]+.3*pitch[1]);
    for(std::size_t ch=0;ch<2;++ch)cloud_[ch]=clean(cloudDiffusers_[ch].allpass(arena_,mono,.55));
    const double lowMidCut=lowMidCut_.next();
    std::array<float,2> result{};
    for(std::size_t ch=0;ch<2;++ch){
        outputLow_[ch]=clean(tonePole*outputLow_[ch]+(1-tonePole)*((1-.8*amount)*bed[ch]+2.4*amount*cloud_[ch]));
        auto& z=vastBellState_[ch];const double filtered=vastBell_[0]*outputLow_[ch]+z[0];
        z[0]=clean(vastBell_[1]*outputLow_[ch]-vastBell_[3]*filtered+z[1]);z[1]=clean(vastBell_[2]*outputLow_[ch]-vastBell_[4]*filtered);
        const double shaped=lowMidCut>0?outputLow_[ch]+lowMidCut*(filtered-outputLow_[ch]):outputLow_[ch];
        result[ch]=dry==1&&wet==0?float(in[ch]):store(dry*in[ch]+wet*.7*trim*shaped);
    }
    if(++renormCounter_==4096){renormCounter_=0;for(auto& o:oscillators_){const double scale=1/std::sqrt(o.s*o.s+o.c*o.c);o.s*=scale;o.c*=scale;}}
    return result;
}
void AmbientShimmer::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right)return;for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
}
