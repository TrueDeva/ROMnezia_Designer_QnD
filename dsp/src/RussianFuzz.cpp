// SPDX-License-Identifier: MIT
#include <qnd/RussianFuzz.h>
#include <algorithm>
#include <cmath>
#include <limits>
namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
double tiny(double x) noexcept {return std::abs(x)<1e-24?0:x;}
float bound(float x,float lo,float hi,float fallback) noexcept {return std::isfinite(x)?std::clamp(x,lo,hi):fallback;}
double clip(double x) noexcept {x=std::clamp(x,-1.,1.);return x*(1.5-.5*x*x);}
double low(double x,double pole,double& state) noexcept {state=tiny(x+pole*(state-x));return state;}
}
RussianFuzzParameters RussianFuzz::sanitize(RussianFuzzParameters p) noexcept {
    p.sustain=bound(p.sustain,0,1,.65f);p.tone=bound(p.tone,0,1,.5f);
    p.outputDb=bound(p.outputDb,-36,12,-12);p.mix=bound(p.mix,0,1,1);return p;
}
void RussianFuzz::Ramp::set(double x,std::size_t n) noexcept {if(target==x)return;target=x;remaining=n;step=(x-value)/double(n);}
double RussianFuzz::Ramp::next() noexcept {if(remaining){value+=step;if(--remaining==0)value=target;}return value;}
double RussianFuzz::Fir::tick(double x,const std::array<double,25>& c,FirOutput output) noexcept {
    history[cursor]=x;double y=0;
    if(output!=FirOutput::StoreOnly)y=c[12]*history[cursor>=12?cursor-12:cursor+13];
    // Exact half-band zeros: only the centre and odd taps are nonzero.
    // Upsampling's even phase has zero-valued odd history. Decimation's
    // discarded phase only stores history; neither needs a full dot product.
    if(output==FirOutput::Full)for(std::size_t k=1;k<25;k+=2)y+=c[k]*history[cursor>=k?cursor-k:cursor+25-k];
    if(++cursor==25)cursor=0;return tiny(y);
}
bool RussianFuzz::prepare(double rate) noexcept {
    if(!std::isfinite(rate)||rate<8000||rate>192000)return false;
    rate_=rate;rampFrames_=std::max<std::size_t>(1,std::size_t(std::ceil(.02*rate)));
    // Independently generated 25-tap Hamming half-band; DC gain one and centre .5.
    fir_={};fir_[12]=.5;double sum=0;
    for(int k=1;k<25;k+=2){const double d=k-12.;fir_[std::size_t(k)]=std::sin(.5*pi*d)/(pi*d)*(.54-.46*std::cos(2*pi*k/24.));sum+=fir_[std::size_t(k)];}
    for(int k=1;k<25;k+=2)fir_[std::size_t(k)]*=.5/sum;
    const auto pole=[&](double hz){return std::exp(-2*pi*hz/(4*rate_));};
    hpPole_=pole(18);prePole_=pole(5500);interPole_=pole(6800);
    // Authored unloaded tone branches, not a loaded-pot circuit solution.
    bassPole_=pole(1/(2*pi*22000*10e-9));treblePole_=pole(1/(2*pi*20000*3.9e-9));
    dcPole_=std::exp(-2*pi*5/rate_);prepared_=true;reset();return true;
}
void RussianFuzz::update(bool snap) noexcept {
    const double values[]={std::pow(10.,(6+30*double(requested_.sustain))/20.),requested_.tone,
        std::pow(10.,requested_.outputDb/20.),requested_.enabled?requested_.mix:0};
    Ramp* ramps[]={&drive_,&tone_,&output_,&mix_};
    for(int i=0;i<4;++i)if(snap)ramps[i]->snap(values[i]);else ramps[i]->set(values[i],rampFrames_);
}
void RussianFuzz::setParameters(RussianFuzzParameters p) noexcept {requested_=sanitize(p);if(prepared_)update(false);}
void RussianFuzz::reset() noexcept {channels_={};dryCursor_=0;update(true);}
double RussianFuzz::wet(Channel& ch,double input,double drive,double tone) noexcept {
    double result=0;
    for(int outer=0;outer<2;++outer){const double a=2*ch.upOuter.tick(outer==0?input:0,fir_,outer==0?FirOutput::Centre:FirOutput::Full);double down=0;
        for(int inner=0;inner<2;++inner){const double b=2*ch.upInner.tick(inner==0?a:0,fir_,inner==0?FirOutput::Centre:FirOutput::Full);
            const double h=b-ch.hpInput+hpPole_*ch.hpOutput;ch.hpInput=b;ch.hpOutput=tiny(h);
            const double first=clip(low(h,prePole_,ch.preLow)*drive);
            const double second=clip(3.5*low(first,interPole_,ch.interLow));
            const double bass=low(second,bassPole_,ch.toneLow);
            const double treble=second-low(second,treblePole_,ch.toneHighLow);
            const double voiced=2*((1-tone)*bass+tone*treble);
            const double filtered=ch.downInner.tick(voiced,fir_,inner==0?FirOutput::Full:FirOutput::StoreOnly);if(inner==0)down=filtered;
        }
        const double filtered=ch.downOuter.tick(down,fir_,outer==0?FirOutput::Full:FirOutput::StoreOnly);if(outer==0)result=filtered;
    }
    const double out=result-ch.dcInput+dcPole_*ch.dcOutput;ch.dcInput=result;ch.dcOutput=tiny(out);return out;
}
std::array<float,2> RussianFuzz::processSample(float left,float right) noexcept {
    const std::array<float,2> input{std::isfinite(left)?left:0,std::isfinite(right)?right:0};
    if(!prepared_)return input;
    const double drive=drive_.next(),tone=tone_.next(),gain=output_.next(),mix=mix_.next();std::array<float,2> y{};
    for(std::size_t i=0;i<2;++i){auto& ch=channels_[i];const float dry=ch.dry[dryCursor_];ch.dry[dryCursor_]=input[i];
        const double shaped=wet(ch,std::clamp(double(input[i]),-8.,8.),drive,tone)*gain;
        const double out=(1-mix)*double(dry)+mix*shaped;
        y[i]=mix==0?dry:float(std::clamp(out,-double(std::numeric_limits<float>::max()),double(std::numeric_limits<float>::max())));
    }
    if(++dryCursor_==latencyFrames)dryCursor_=0;return y;
}
void RussianFuzz::process(float* left,float* right,std::size_t frames) noexcept {
    if(!left||!right||left==right)return;
    for(std::size_t n=0;n<frames;++n){const auto y=processSample(left[n],right[n]);left[n]=y[0];right[n]=y[1];}
}
}
