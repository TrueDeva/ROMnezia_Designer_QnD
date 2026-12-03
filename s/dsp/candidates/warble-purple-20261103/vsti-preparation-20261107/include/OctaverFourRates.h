// SPDX-License-Identifier: MIT
#pragma once
// Independent extension of the frozen authored Octaver with an added 88.2kHz preparation rate.
#include "WarbleNativeFrontEnd.h"
namespace romnezia::purple::rates {
class OctaverFourRates final {
public:
    // Off-audio-thread preparation, including exact fresh reference warmup.
    // Four-rate mono core; 88.2kHz extension qualifies separately.
    bool prepare(double rate,Profile profile,std::uint32_t seed,unsigned maximumBlock=4096) noexcept;
    // Allocation/lock/I/O-free and block-partition independent. In-place allowed.
    // nullptr input means silence; output must be valid for nonzero frame count.
    bool process(const float* input,float* output,unsigned frames) noexcept;
    const Diagnostics& diagnostics() const noexcept { return stats; }
private:
    struct Head { float position=0,increment=0,phase=0,windowStep=0; };
    Detector detector;
    Candidate candidate;
    MT mt;
    CRT crt;
    std::array<float,65536> audioRing{};
    std::array<float,1537> windowTable{};
    std::array<Head,4> heads{};
    std::array<int,4> target{},latched{};
    Diagnostics stats{};
    bool ready=false,active=false,hasTracked=false,retireSelected=false;
    unsigned maximumBlock=0,headIndex=0;
    unsigned sampleRate=48000,warmFrames=96000,interval=289,firstApply=290,firstMixUpdate=237;
    unsigned cursorOffset=29504,audioOffset=35072,readerDelay=960;
    float attackStep=1.f/1920,envelopeDecay=.9995513558387756f;
    int coarse=0,formant=0,gainQ11=0,quantInput=0,quantTarget=0,applied=0,smoothed=0,status=0;
    bool quantValid=false;
    float gain=1,envelope=0,period=0,maxPeriod=0,x=0,y=0,cursor=0;
    int stride=256,windowStep=2333;
    float fader=0,readerGain=0,mixAlpha=0,dry=1,wet=0,pendingWet=0,pendingDry=0;
    std::uint64_t absolute=0,sourceFrame=0;
    int ratio(int periodQ0,int cents) const noexcept;
    int pitchQ11(int cents) const noexcept { return truncFloat(mul(2048,f(std::pow(2.0,-cents/1200.0)))); }
    void controller() noexcept;
    void gate(std::int64_t frame,const std::array<int,4>& q) noexcept;
    void advanceHeads() noexcept;
    float sumHeads() const noexcept;
    float feed(float sample) noexcept;
    float sample(float input) noexcept;
};

inline int OctaverFourRates::ratio(int periodQ0,int cents) const noexcept {
    const auto p=mul(f(periodQ0),.0625f), pitch=f(std::pow(2.,-cents/1200.));
    const auto formantRatio=formant?4.f:1.f;
    const auto cap=std::min(mul(sub(mul(p,pitch),1),4),add(p,p)/formantRatio);
    return cap<=0?0:truncFloat(393216.f/cap);
}
inline void OctaverFourRates::controller() noexcept {
    const auto word=warble::packedNativeDetector(detector,sampleRate);
    candidate.enqueue(static_cast<int>((word>>26)&4095),static_cast<int>((word>>14)&4095),word&1);
    const auto q16=candidate.value(static_cast<int>(word&1),0); stats.lastCandidate=q16; ++stats.candidateCalls;
    if(q16>0) {
        const auto next=std::min(mul(f(q16),1.f/65536),maxPeriod);
        period=period<next?std::min(add(period,120),next):period>next?std::max(sub(period,120),next):period;
    }
    target[0]=truncFloat(mul(period,16));
    if(q16<=0) {active=false;return;}
    if(!active) { active=true;if(!hasTracked)stats.firstPositive=static_cast<std::int64_t>(sourceFrame);hasTracked=true; }
    const auto pitch=warble::nativePitch(sampleRate,q16);
    const auto selector=pitch+coarse*100;
    if(!quantValid||(std::abs(selector-quantTarget)>=50&&std::abs(selector-quantInput)>=25)) {
        quantInput=selector; quantTarget=static_cast<int>(std::floor((selector+50)/100.))*100;
    }
    quantValid=true; const auto raw=quantTarget-coarse*100-pitch;
    if(raw==0) applied=smoothed=0;
    else {
        smoothed=smoothed<raw?std::min(smoothed+1,raw):smoothed>raw?std::max(smoothed-1,raw):smoothed;
        applied=applied<smoothed?std::min(applied+1,smoothed):applied>smoothed?std::max(applied-1,smoothed):applied;
    }
    const auto cents=coarse*100+applied;
    target[1]=pitchQ11(cents); target[2]=formant?1024:256; target[3]=ratio(target[0],cents);
}
inline void OctaverFourRates::gate(std::int64_t frame,const std::array<int,4>& q) noexcept {
    const auto x0=x, entryY=y; auto x7=x0;
    if(x0>=0&&x0>=entryY) { x7=sub(x0,mul(f(q[0]),.0625f)); cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+cursorOffset)&65535)),x0); latched=q; stride=q[2]; windowStep=q[3]; }
    auto y0=entryY; const auto eligible=entryY>=0||status==0;
    if(entryY>=0) { status=0; y0=add(y0,mul(mul(f(latched[1]),f(latched[0])),-1.f/32768)); }
    auto& selected=heads[headIndex];retireSelected=eligible;
    if(eligible&&selected.phase>=-30) { retireSelected=false;selected={cursor,f(stride/256.),-1536,f(windowStep/256.)}; headIndex=(headIndex+1)&3; status=-1536; }
    // Delayed x branch occurs after the read/head advancement in sample().
    x=x7; y=y0;
}
inline void OctaverFourRates::advanceHeads() noexcept {
    for(unsigned index=0;index<4;++index) {auto& h=heads[index];if(h.phase<0) { h.position=add(h.position,h.increment); if(h.position>=65536) h.position=sub(h.position,65536); h.phase=add(h.phase,h.windowStep); if(retireSelected&&index==headIndex&&h.windowStep<8)h.windowStep=8; }}
}
inline float OctaverFourRates::sumHeads() const noexcept {
    float total=0;
    for(const auto& h:heads) if(h.phase<0) {
        const auto at=truncFloat(std::floor(h.position)); const auto index=(static_cast<unsigned>(at)+audioOffset)&65535;
        const auto a=audioRing[index], b=audioRing[(index+1)&65535];
        const auto value=add(a,mul(sub(h.position,f(at)),sub(b,a)));
        const auto wp=add(h.phase,1536);
        const auto wi=truncFloat(wp);
        const auto wa=windowTable[static_cast<unsigned>(wi)], wb=windowTable[static_cast<unsigned>(wi)+1];
        const auto weight=add(wa,mul(sub(wp,f(wi)),sub(wb,wa)));
        total=add(total,mul(value,weight));
    }
    return total;
}
inline float OctaverFourRates::feed(float input) noexcept {
    if(absolute>=firstApply&&(absolute-firstApply)%interval==0) {
        if(absolute>=warmFrames) controller();
        const auto peak=truncFloat(envelope); const auto wanted=peak<=255?0:peak<1024?8192:std::min(8192,33554432/peak);
        gainQ11+=static_cast<int>((static_cast<std::int64_t>(wanted-gainQ11)*25797)>>16); gain=f(gainQ11/2048.); crt.next();
    }
    const auto r1=crt.next(),r2=crt.next(),r3=crt.next();
    const auto direct=f(static_cast<double>(input)+mt.next());
    // Preserve the native two double additions before the stereo average,
    // including for this dual-mono input route.
    const auto left=static_cast<double>(direct)+(r1-16384)*1e-16;
    const auto right=static_cast<double>(direct)+(r2-16384)*1e-16;
    const auto raw=f((left+right)*.5);
    audioRing[static_cast<unsigned>(absolute-warmFrames)&65535]=raw;
    detector.process(raw,gain,r3);
    envelope=std::max(std::abs(mul(raw,32768)),mul(envelope,envelopeDecay));
    ++absolute; return direct;
}
inline bool OctaverFourRates::prepare(double rate,Profile profile,std::uint32_t seed,unsigned block) noexcept {
    if((rate!=44100.&&rate!=48000.&&rate!=88200.&&rate!=96000.)||static_cast<unsigned>(profile)>3||block==0||block>65536) return false;
    ready=false;
    FloatEnvironment environment;
    sampleRate=static_cast<unsigned>(rate);warmFrames=sampleRate*2;
    interval=sampleRate*6/1000+1;firstApply=interval+1;
    const auto firstSourceApply=(firstApply+interval-warmFrames%interval)%interval;
    firstMixUpdate=(firstSourceApply+interval-1)%interval;
    readerDelay=sampleRate/50;cursorOffset=(warmFrames-readerDelay)&65535;audioOffset=(65536-(warmFrames&65535))&65535;
    attackStep=f(1./static_cast<int>(mul(40.f,f(sampleRate))/1000.f));
    envelopeDecay=f(std::pow(.99951171875,static_cast<double>(f(44100.f/f(sampleRate)))));
    warble::prepareNativeDetector(detector,sampleRate); warble::prepareNativeCandidate(candidate,sampleRate); mt.reset(seed); crt.reset(); audioRing.fill(0); heads.fill({}); stats={};
    maximumBlock=block; headIndex=0; coarse=(profile==Profile::Menace||profile==Profile::BeyondRecognition)?-12:12;
    formant=(profile==Profile::Destroy||profile==Profile::BeyondRecognition)?62:0;
    active=hasTracked=quantValid=false; gainQ11=quantInput=quantTarget=applied=smoothed=status=0;
    gain=1; envelope=x=y=cursor=fader=wet=pendingWet=pendingDry=0; dry=1; absolute=sourceFrame=0;
    period=mul(mul(f(std::pow(2.,1.75)),1603.6363525390625f),1.f/64);
    maxPeriod=mul(f(std::pow(2.,1.75)),f(f(sampleRate)/27.5f));
    const auto q0=truncFloat(mul(period,16)); target={q0,pitchQ11(coarse*100),formant?1024:256,ratio(q0,coarse*100)};
    latched={q0,2048,256,2333}; stride=256; windowStep=2333;
    const auto angle=f(2*3.141592653589793);
    // Native/reference cos receives a double whose argument was rounded to
    // float first. std::cos(float) selects cosf and changes output by one ULP.
    for(unsigned i=0;i<1536;++i) windowTable[i]=f(std::cos(static_cast<double>(f(mul(f(i),angle)/1536)))*(-.5)+.5);
    windowTable[1536]=0;
    mixAlpha=f(1-std::exp(-1000/(static_cast<double>(7.728600025177002f)*sampleRate)));
    const auto gainAlpha=sub(1,f(std::exp((-1./sampleRate)/.01))); readerGain=0;
    for(unsigned n=0;n<warmFrames;++n) readerGain=add(readerGain,mul(sub(1,readerGain),gainAlpha));
    const auto warmTarget=target;
    for(std::int64_t frame=-static_cast<std::int64_t>(warmFrames);frame<0;++frame) {
        feed(0); const auto oldX=x, oldY=y; gate(frame,warmTarget); advanceHeads();
        if(oldX<oldY&&x>=0) { cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+cursorOffset)&65535)),x); x=sub(x,mul(f(q0),.0625f)); }
        x=add(x,1); y=add(y,1);
    }
    warble::prepareNativeCandidate(candidate,sampleRate); for(int i=0;i<(formant?5:3);++i) crt.next();
    ready=true; stats.target=target; return true;
}
inline float OctaverFourRates::sample(float input) noexcept {
    if(!std::isfinite(input)) { input=0; ++stats.invalidInputs; }
    const auto direct=feed(input); if(active) fader=std::min(1.f,add(fader,attackStep));
    else if(hasTracked)fader=std::max(.5713931322097778f,sub(fader,attackStep));
    const auto oldX=x, oldY=y;
    gate(static_cast<std::int64_t>(sourceFrame),target);
    const auto delayed=mul(audioRing[static_cast<unsigned>(sourceFrame-readerDelay)&65535],0);
    const auto reader=add(mul(sub(sumHeads(),delayed),fader),delayed);
    advanceHeads();
    if(oldX<oldY&&x>=0) { cursor=sub(f(static_cast<unsigned>((sourceFrame+cursorOffset)&65535)),x); x=sub(x,mul(f(target[0]),.0625f)); latched=target; stride=target[2]; windowStep=target[3]; }
    x=add(x,1); y=add(y,1);
    if(sourceFrame==0) latched=target;
    const auto wetTarget=pendingWet,dryTarget=pendingDry;
    if(sourceFrame>=firstMixUpdate&&(sourceFrame-firstMixUpdate)%interval==0) { pendingWet=truncFloat(envelope)>255?1.f:0.f; pendingDry=1-pendingWet; }
    const auto dn=add(dry,mul(sub(dryTarget,dry),mixAlpha)),wn=add(wet,mul(sub(wetTarget,wet),mixAlpha));
    dry=dn==dry?dryTarget:dn; wet=wn==wet?wetTarget:wn;
    const auto output=add(mul(direct,dry),mul(add(0.f,mul(reader,readerGain)),wet));
    ++sourceFrame; stats.frames=sourceFrame; stats.target=target; stats.gain=gain; stats.readerFader=fader;
    stats.filtered=detector.previous; stats.crossings=detector.crossings;
    return output;
}
inline bool OctaverFourRates::process(const float* input,float* output,unsigned frames) noexcept {
    if(!ready||frames>maximumBlock||(frames&&!output)) return false;
    FloatEnvironment environment;
    for(unsigned n=0;n<frames;++n) { const auto value=input?input[n]:0.f; output[n]=sample(value); }
    return true;
}
} // namespace romnezia::purple::rates
