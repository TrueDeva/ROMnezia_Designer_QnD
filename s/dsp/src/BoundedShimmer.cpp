// SPDX-License-Identifier: MIT
#include "qnd/BoundedShimmer.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846, rootHalf=.7071067811865475244;
constexpr std::array<std::size_t, 6> starts{0,4,8,12,16,24}, counts{4,4,4,4,8,8};
// Numeric delay observations from the bounded reference study. No vendor code,
// tables of captured PCM, coefficients extracted as code, or SDK dependencies.
constexpr std::array<double,32> times{60,62,67.2,75.6,60.2,63,69,78.2,
    60.6,64.2,71,81,61.2,65.6,73.2,84,
    90.6,98,106.2,115.2,125,135.6,147.2,159.4,
    87.2,94.2,102,110,120,130.2,141.4,153.2};
double tiny(double x) noexcept {return std::abs(x)<1e-30?0:x;}
double finiteInput(float x) noexcept {return std::isfinite(x)?double(x):0.;}
double randomUnit(std::uint32_t& x) noexcept {
    x^=x<<13;x^=x>>17;x^=x<<5;
    return double(x>>8)*(1./16777216.);
}
double clampFinite(float x,double lo,double hi,double fallback) noexcept {
    return std::isfinite(x)?std::clamp(double(x),lo,hi):fallback;
}
}

void BoundedShimmer::Ring::push(std::vector<float>& a,double x) noexcept {
    a[start+write]=float(tiny(x));write=(write+1)&mask;if(valid<=mask)++valid;
}
double BoundedShimmer::Ring::tap(const std::vector<float>& a,std::size_t age) const noexcept {
    if(age>=valid)return 0;
    return a[start+((write-1-age)&mask)];
}
double BoundedShimmer::Ring::linear(const std::vector<float>& a,double age) const noexcept {
    const auto n=std::size_t(age);const double f=age-double(n);
    return tap(a,n)+f*(tap(a,n+1)-tap(a,n));
}

void BoundedShimmer::Stage::control(double fs,double size,double depth,double spread) noexcept {
    const double hz=rateHz*spread;
    if(countdown==0){
        countdown=interval;
        if(randomUnit(random)>.5)velocity=-velocity;
    }
    --countdown;
    triangle+=velocity*hz*32/fs;
    if(triangle>1){triangle=2-triangle;velocity=-std::abs(velocity);}
    if(triangle< -1){triangle=-2-triangle;velocity=std::abs(velocity);}
    smoothMotion=tiny(smoothMotion+damping*(triangle-smoothMotion));
    age=std::clamp(relative*size+depth*.001*fs*smoothMotion,2.,double(ring.mask-2));
    whole=std::size_t(age);fraction=age-double(whole);
    interpolation=(1-fraction)/(1+fraction);
}
double BoundedShimmer::Stage::tick(std::vector<float>& a,double x,double g,bool bright) noexcept {
    // tap() addresses the last completed sample. The pending write is age zero,
    // so the requested D-sample delay reads age D-1 here.
    const double first=ring.tap(a,whole-1),second=ring.tap(a,whole);
    double delayed;
    if(bright){
        delayed=fraction<1e-9?first:interpolation*(first-previousRead)+second;
        previousRead=tiny(delayed);
    }else delayed=first+fraction*(second-first);
    const double y=delayed-g*x;
    ring.push(a,x+g*y);
    return y;
}
double BoundedShimmer::Grain::tick(std::vector<float>& a,const std::array<double,1025>& w,
                                  double x,double span,double base,double jitter,double increment) noexcept {
    ring.push(a,x);double result=0;
    for(std::size_t i=0;i<2;++i){
        phase[i]+=increment;
        if(phase[i]<0){phase[i]+=1;offset[i]=(2*randomUnit(random)-1)*jitter;}
        else if(phase[i]>=1){phase[i]-=1;offset[i]=(2*randomUnit(random)-1)*jitter;}
        const double at=phase[i]*1024;
        const auto index=std::min<std::size_t>(1023,std::size_t(at));
        const double window=w[index]+(at-double(index))*(w[index+1]-w[index]);
        result+=window*ring.linear(a,base+span-phase[i]*span+offset[i]);
    }
    return result;
}

void BoundedShimmer::Ramp::snap(double x) noexcept {value=target=x;remaining=0;step=0;}
void BoundedShimmer::Ramp::set(double x,std::size_t n) noexcept {
    if(target==x)return;target=x;remaining=n;step=n?(x-value)/double(n):0;if(!n)snap(x);
}
double BoundedShimmer::Ramp::next() noexcept {
    if(remaining){value+=step;if(--remaining==0)value=target;}return value;
}
double BoundedShimmer::Filter::highpass(double x,double a) noexcept {
    const double y=x-hpInput-a*hpOutput;hpInput=x;hpOutput=tiny(y);return y;
}
double BoundedShimmer::Filter::lowpass(double x,double a) noexcept {low=tiny(low+a*(x-low));return low;}
double BoundedShimmer::Filter::numerator(double x,double a) noexcept {const double y=a*x+firInput;firInput=x;return y;}
double BoundedShimmer::Filter::denominator(double x,double a) noexcept {poleOutput=tiny(x-a*poleOutput);return poleOutput;}

BoundedShimmerParameters BoundedShimmer::sanitize(BoundedShimmerParameters p) noexcept {
    if(p.voice!=BoundedShimmerVoice::Bloom&&p.voice!=BoundedShimmerVoice::DualCloud&&p.voice!=BoundedShimmerVoice::Vast)p.voice=BoundedShimmerVoice::Bloom;
    p.mix=float(clampFinite(p.mix,0,1,.4472136));p.returnDb=float(clampFinite(p.returnDb,-18,12,0));
    p.size=float(clampFinite(p.size,.2,1,.55));p.diffusion=float(clampFinite(p.diffusion,0,.94,.91));
    p.feedback=float(clampFinite(p.feedback,0,.85,0));p.motion=float(clampFinite(p.motion,0,1,1));
    p.pitchAmount=float(clampFinite(p.pitchAmount,0,1,0));
    p.tone=float(clampFinite(p.tone,-1,1,0));
    p.lowCutHz=std::isfinite(p.lowCutHz)&&p.lowCutHz>0?float(std::clamp(double(p.lowCutHz),10.,1000.)):0;
    return p;
}
BoundedShimmerParameters BoundedShimmer::forVoice(BoundedShimmerVoice v) noexcept {
    BoundedShimmerParameters p;p.voice=v;
    if(v==BoundedShimmerVoice::DualCloud){p.size=.73f;p.diffusion=.902f;p.feedback=.81f;p.pitchAmount=1;}
    else if(v==BoundedShimmerVoice::Vast){p.size=1;p.diffusion=.9108f;p.feedback=.75f;}
    return sanitize(p);
}
std::array<double,2> BoundedShimmer::mixGains(float mix) noexcept {
    const double m=clampFinite(mix,0,1,.4472136);
    return m<=.5?std::array<double,2>{1,4*m*m}:std::array<double,2>{4*(1-m)*(1-m),1};
}
bool BoundedShimmer::prepare(double fs) noexcept {
    if(!std::isfinite(fs)||fs<8000||fs>192000)return false;
    prepared_=false;rate_=fs;std::size_t offset=0;
    auto allocate=[&](Ring& r,double maximumMs){
        const auto needed=std::size_t(std::ceil(maximumMs*.001*fs))+32;
        std::size_t n=1;while(n<needed)n*=2;
        r={offset,n-1,0};offset+=n;
    };
    for(std::size_t i=0;i<32;++i){
        stages_[i].nominalMs=times[i];allocate(stages_[i].ring,times[i]+2);
    }
    for(auto& r:returns_)allocate(r,88);
    for(auto& g:grains_)allocate(g.ring,160);
    try{memory_.assign(offset,0.f);}catch(...){return false;}
    for(std::size_t i=0;i<window_.size();++i)window_[i]=std::sin(pi*double(i)/1024);
    window_[0]=window_[1024]=0;
    coefficient_=1-std::exp(-16/(.2*fs));fadeFrames_=std::size_t(std::llround(.02*fs));
    span_=std::floor(.14925*fs);
    const double t=fs/(pi*25);splitCoefficient_=(1-t)/(1+t);
    prepared_=true;reset();return true;
}
void BoundedShimmer::updateMix(bool snap) noexcept {
    const auto g=mixGains(requested_.mix);
    const bool enabled=requested_.enabled&&requested_.mix>0;
    const double values[4]={requested_.enabled?g[0]:1,enabled?g[1]:0,
                            std::pow(10.,requested_.returnDb/20.),enabled?1.:0.};
    Ramp* ramps[4]={&dry_,&wetGain_,&trim_,&send_};
    for(std::size_t i=0;i<4;++i)if(snap)ramps[i]->snap(values[i]);else ramps[i]->set(values[i],fadeFrames_);
}
void BoundedShimmer::reset() noexcept {
    input_={};wet_={};feedback_={};filters_={};cursor_=0;guardCount_=inputGuardCount_=0;
    active_=requested_.voice;size_=requested_.size;diffusion_=requested_.diffusion;
    gain_=.9999*requested_.feedback;motion_=requested_.motion;pitchAmount_=requested_.pitchAmount;
    tone_=requested_.tone;lowCut_=requested_.lowCutHz>0?requested_.lowCutHz:active_==BoundedShimmerVoice::Vast?10.:30.;
    for(std::size_t b=0;b<6;++b){
        const auto begin=starts[b],count=counts[b];
        const double largest=std::floor(times[begin+count-1]*.001*rate_);
        for(std::size_t j=0;j<count;++j){
            auto& s=stages_[begin+j];s.ring.write=0;s.ring.valid=0;s.previousRead=0;
            s.relative=largest*times[begin+j]/times[begin+count-1];
            s.random=0x9e3779b9u+std::uint32_t((begin+j+1)*0x1f123bb5u);
            s.triangle=2*randomUnit(s.random)-1;s.velocity=randomUnit(s.random)<.5?-1:1;
            s.smoothMotion=0;s.rateHz=std::pow(b<4?1.059463094:1.0491,double(j));
            s.interval=std::max<std::size_t>(1,std::size_t(rate_/(16*pi*.5*s.rateHz)));
            s.countdown=s.interval;s.damping=1-std::exp(-2*pi*.5*s.rateHz*16/rate_);
        }
    }
    for(auto& r:returns_){r.write=0;r.valid=0;}
    for(std::size_t ch=0;ch<2;++ch){grains_[ch].ring.write=0;grains_[ch].ring.valid=0;grains_[ch].phase={0,.5};grains_[ch].offset={};grains_[ch].random=0x51ed270bu+std::uint32_t(ch)*0x632be5abu;}
    voiceFade_.snap(1);updateMix(true);
}
void BoundedShimmer::setParameters(BoundedShimmerParameters p) noexcept {
    requested_=sanitize(p);
    if(prepared_){updateMix(false);if(requested_.voice!=active_)voiceFade_.set(0,fadeFrames_);}
}
double BoundedShimmer::guarded(double x) noexcept {
    if(!std::isfinite(x)){++guardCount_;return 0;}
    if(std::abs(x)>16){++guardCount_;return std::clamp(x,-16.,16.);}
    return tiny(x);
}
double BoundedShimmer::bank(std::size_t b,double x,bool bright) noexcept {
    for(std::size_t j=0;j<counts[b];++j)x=stages_[starts[b]+j].tick(memory_,x,diffusion_,bright);
    return x;
}
void BoundedShimmer::processStep() noexcept {
    if(requested_.voice!=active_&&voiceFade_.value==0&&voiceFade_.remaining==0){
        active_=requested_.voice;voiceFade_.set(1,fadeFrames_);
    }else if(requested_.voice==active_&&voiceFade_.target==0)voiceFade_.set(1,fadeFrames_);
    const auto smooth=[&](double& x,double target){x+=coefficient_*(target-x);};
    smooth(size_,requested_.size);smooth(diffusion_,requested_.diffusion);smooth(gain_,.9999*requested_.feedback);
    smooth(motion_,requested_.motion);smooth(pitchAmount_,requested_.pitchAmount);
    const bool mono=active_==BoundedShimmerVoice::Bloom,cloud=active_==BoundedShimmerVoice::DualCloud;
    smooth(tone_,requested_.tone);
    smooth(lowCut_,requested_.lowCutHz>0?requested_.lowCutHz:active_==BoundedShimmerVoice::Vast?10.:30.);
    const double hp=lowCut_;
    // Keep the authored passband gain while moving the existing HP pole.
    // Its unnormalised form otherwise boosts treble at high Low Cut settings.
    const double authoredHP=active_==BoundedShimmerVoice::Vast?10.:30.;
    const double hpGain=hp==authoredHP?1.:(rate_+pi*authoredHP)/(rate_+pi*hp);
    const double authoredLP=mono?8000.:cloud?6769.24:6500.;
    const double lp=tone_==0?authoredLP:std::clamp(authoredLP*std::exp(tone_*std::log(4.)),1000.,16000.);
    const double t=rate_/(pi*hp);hpCoefficient_=(1-t)/(1+t);
    lpCoefficient_=1-std::exp(-2*pi*std::min(lp,rate_*.45)/rate_);
    const double baseRate=active_==BoundedShimmerVoice::Vast?.408163265:.5;
    const double depth=mono?.6:cloud?.2:.24;
    for(std::size_t b=0;b<6;++b){
        const double spread=baseRate*(b<4?std::pow(1.082392216,double(b)):1);
        for(std::size_t j=0;j<counts[b];++j)stages_[starts[b]+j].control(rate_,size_,depth*(b<4?1:1.3125)*motion_,spread);
    }
    for(std::size_t n=0;n<16;++n){
        if(mono){
            double x=.5*(input_[0][n]+input_[1][n])+gain_*.5*(feedback_[0][n]+feedback_[1][n]);
            x=hpGain*filters_[2].highpass(x,hpCoefficient_);x=filters_[2].lowpass(x,lpCoefficient_);
            x=filters_[2].numerator(x,splitCoefficient_);
            for(std::size_t b=0;b<4;++b)x=bank(b,x,true);
            x=filters_[2].denominator(x,splitCoefficient_);
            for(std::size_t ch=0;ch<2;++ch){double y=filters_[ch].numerator(x,splitCoefficient_);
                wet_[ch][n]=filters_[ch].denominator(bank(4+ch,y,true),splitCoefficient_);}
        }else{
            for(std::size_t ch=0;ch<2;++ch){
                double x=input_[ch][n]+gain_*feedback_[1-ch][n];
                x=hpGain*filters_[ch].highpass(x,hpCoefficient_);x=filters_[ch].lowpass(x,lpCoefficient_);
                x=filters_[ch].numerator(x,splitCoefficient_);
                x=bank(ch?1:0,x,false);x=bank(ch?2:3,x,false);x=bank(4+ch,x,true);
                wet_[ch][n]=filters_[ch].denominator(x,splitCoefficient_);
            }
        }
    }
    for(std::size_t n=0;n<16;++n){
        double returned[2]{};
        for(std::size_t ch=0;ch<2;++ch){
            wet_[ch][n]=guarded(wet_[ch][n]);returns_[ch].push(memory_,wet_[ch][n]);
            returned[ch]=returns_[ch].linear(memory_,(ch?86.3:83.056)*.001*rate_*size_);
        }
        if(cloud&&pitchAmount_>1e-8){
            const double encoded[2]={rootHalf*(returned[0]+returned[1]),rootHalf*(returned[0]-returned[1])};
            double shifted[2]{};
            for(std::size_t ch=0;ch<2;++ch){
                const double ratio=ch?.5:2.;
                shifted[ch]=grains_[ch].tick(memory_,window_,encoded[ch],span_,.005*rate_,.003*rate_,(-ratio-1)/span_);
            }
            const double decoded[2]={rootHalf*(shifted[0]+shifted[1]),rootHalf*(shifted[0]-shifted[1])};
            for(std::size_t ch=0;ch<2;++ch)returned[ch]+=pitchAmount_*(decoded[ch]-returned[ch]);
        }
        for(std::size_t ch=0;ch<2;++ch)feedback_[ch][n]=guarded(returned[ch]);
    }
}
std::array<float,2> BoundedShimmer::processSample(float left,float right) noexcept {
    const double in[2]={finiteInput(left),finiteInput(right)};
    if(!prepared_)return {float(in[0]),float(in[1])};
    const double dry=dry_.next(),wet=wetGain_.next()*voiceFade_.next()*trim_.next(),send=send_.next();
    std::array<float,2> result{};
    for(std::size_t ch=0;ch<2;++ch){
        const double x=dry*in[ch]+wet*wet_[ch][cursor_];
        result[ch]=dry==1&&wet==0?float(in[ch]):float(std::clamp(x,-double(std::numeric_limits<float>::max()),double(std::numeric_limits<float>::max())));
        const double injection=in[ch]*send;
        inputGuardCount_+=std::abs(injection)>8.;
        input_[ch][cursor_]=std::clamp(injection,-8.,8.);
    }
    if(++cursor_==16){cursor_=0;processStep();}
    return result;
}
void BoundedShimmer::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}
}
}
