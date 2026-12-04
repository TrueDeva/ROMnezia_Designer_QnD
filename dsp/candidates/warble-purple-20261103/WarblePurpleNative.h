#pragma once
// Independently authored native Warble Purple audio core.
// Independently authored streaming audio core; admission remains scoped to the
// source-identified native comparisons in the accompanying qualification report.
#include "WarbleNativeControl.h"
#include "WarbleNativeFrontEnd.h"
namespace romnezia::purple::warble {
struct Settings { float speed=100,tolerance=50,mix=100; };
inline bool valid(const Settings& s) noexcept {
    return std::isfinite(s.speed)&&std::isfinite(s.tolerance)&&s.speed>=50&&s.speed<=100&&s.tolerance>=50&&s.tolerance<=100&&std::isfinite(s.mix)&&s.mix>=1&&s.mix<=100;
}
class WarbleNative final {
public:
    // Off-audio-thread preparation, including exact fresh reference warmup.
    // Integer sample rates8..192kHz; stereo follows the native common-detector
    // and dual-mono-reader route. See WARBLE_NATIVE.md for qualified evidence.
    bool prepare(double rate,const Settings& parameters,std::uint32_t seed,unsigned maximumBlock=4096) noexcept;
    // Allocation/lock/I/O-free and block-partition independent. In-place allowed.
    // nullptr input means silence; output must be valid for nonzero frame count.
    bool process(const float* input,float* output,unsigned frames) noexcept;
    bool processStereo(const float* left,const float* right,float* outputLeft,float* outputRight,unsigned frames) noexcept;
    bool setSettings(const Settings& parameters) noexcept;
    const Diagnostics& diagnostics() const noexcept { return stats; }
private:
    struct Head { float position=0,increment=0,phase=0,windowStep=0; };
    struct DryLane {
        std::array<Head,4> heads{};
        std::array<int,4> latched{};
        unsigned headIndex=0;int stride=256,windowStep=2333,status=0;
        float x=0,y=0,cursor=0,fader=0;
        float read(std::uint64_t frame,const std::array<int,4>& q,const std::array<float,65536>& audio,const std::array<float,1537>& window,bool active,bool tracked,unsigned cursorOffset,unsigned audioOffset,float rampUp,unsigned readerDelay) noexcept {
            if(active)fader=std::min(1.f,add(fader,rampUp));
            else if(tracked)fader=1; // Native lane0 default unvoiced floor is unity.
            const auto oldX=x,entryY=y;auto x7=x;
            if(x>=0&&x>=entryY){x7=sub(x,mul(f(q[0]),.0625f));cursor=sub(f(static_cast<unsigned>((frame+cursorOffset)&65535)),x);latched=q;stride=q[2];windowStep=q[3];}
            auto y0=entryY;const auto eligible=entryY>=0||status==0;
            if(entryY>=0){status=0;y0=add(y0,mul(mul(f(latched[1]),f(latched[0])),-1.f/32768));}
            auto& selected=heads[headIndex];bool retireDry=eligible;
            if(eligible&&selected.phase>=-30){retireDry=false;selected={cursor,f(stride/256.),-1536,f(windowStep/256.)};headIndex=(headIndex+1)&3;status=-1536;}
            x=x7;y=y0;float total=0;
            for(const auto& h:heads)if(h.phase<0){
                const auto at=truncFloat(std::floor(h.position));const auto index=(static_cast<unsigned>(at)+audioOffset)&65535;
                const auto value=add(audio[index],mul(sub(h.position,f(at)),sub(audio[(index+1)&65535],audio[index])));
                const auto wp=add(h.phase,1536);const auto wi=truncFloat(wp);
                const auto weight=add(window[static_cast<unsigned>(wi)],mul(sub(wp,f(wi)),sub(window[static_cast<unsigned>(wi)+1],window[static_cast<unsigned>(wi)])));
                total=add(total,mul(value,weight));
            }
            const auto baseline=mul(audio[static_cast<unsigned>(frame-readerDelay)&65535],0);
            const auto result=add(mul(sub(total,baseline),fader),baseline);
            for(unsigned index=0;index<4;++index){auto& h=heads[index];if(h.phase<0){h.position=add(h.position,h.increment);if(h.position>=65536)h.position=sub(h.position,65536);h.phase=add(h.phase,h.windowStep);if(retireDry&&index==headIndex&&h.windowStep<8)h.windowStep=8;}}
            if(oldX<entryY&&x>=0){cursor=sub(f(static_cast<unsigned>((frame+cursorOffset)&65535)),x);x=sub(x,mul(f(q[0]),.0625f));latched=q;stride=q[2];windowStep=q[3];}
            x=add(x,1);y=add(y,1);if(frame==0)latched=q;
            return result;
        }
    } dryLane;
    Selector selector;
    Slew correction;
    std::array<std::int32_t,64> selectorConfig{};
    Settings settings{};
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
    float attackStep=1.f/1920,dryAttackStep=1.f/240,envelopeDecay=.9995513558387756f;
    int coarse=0,formant=0,gainQ11=0,quantInput=0,quantTarget=0,applied=0,smoothed=0,status=0;
    bool quantValid=false;
    float gain=1,envelope=0,period=0,maxPeriod=0,x=0,y=0,cursor=0;
    int stride=256,windowStep=2333;
    float fader=0,readerGain=0,mixAlpha=0,dry=1,wet=0,pendingWet=0,pendingDry=0;
    float outerDry=0,outerWet=1,outerDryTarget=0,outerWetTarget=1;
    float originalDry=1,originalWet=0,originalDryTarget=0,originalWetTarget=1;
    std::uint64_t absolute=0,sourceFrame=0;
    static int mixIndex(float percent) noexcept {return truncFloat(add(mul(percent/100.f,126.f),.5f));}
    static float mixWeight(unsigned index) noexcept {return index==126?1.f:f(static_cast<double>((static_cast<std::uint64_t>(index)<<30)/127)*0x1p-30);}
    int ratio(int periodQ0,int cents) const noexcept;
    int pitchQ11(int cents) const noexcept { return truncFloat(mul(2048,f(std::pow(2.0,-cents/1200.0)))); }
    void controller() noexcept;
    void gate(std::int64_t frame,const std::array<int,4>& q) noexcept;
    void advanceHeads() noexcept;
    float sumHeads() const noexcept;
    float feed(float left,float right) noexcept;
    float sample(float left,float right) noexcept;
    float sanitize(float input) noexcept {if(std::isfinite(input))return input;++stats.invalidInputs;return 0;}
};

inline int WarbleNative::ratio(int periodQ0,int cents) const noexcept {
    const auto p=mul(f(periodQ0),.0625f), pitch=f(std::pow(2.,-cents/1200.));
    const auto formantRatio=formant?4.f:1.f;
    const auto cap=std::min(mul(sub(mul(p,pitch),1),4),add(p,p)/formantRatio);
    return cap<=0?0:truncFloat(393216.f/cap);
}
inline void WarbleNative::controller() noexcept {
    const auto word=packedNativeDetector(detector,sampleRate);
    // Native packet halves are unsigned12 values before their16-bit enqueue.
    candidate.enqueue(static_cast<int>((word>>26)&4095),static_cast<int>((word>>14)&4095),word&1);
    const auto q16=candidate.value(static_cast<int>(word&1),0);stats.lastCandidate=q16;++stats.candidateCalls;
    if(q16>0) {
        const auto next=std::min(mul(f(q16),1.f/65536),maxPeriod);
        period=period<next?std::min(add(period,120),next):period>next?std::max(sub(period,120),next):period;
    }
    target[0]=truncFloat(mul(period,16));
    if(q16<=0){active=false;return;}
    if(!active){
        // Native reacquisition invalidates selector and slew revisions while
        // preserving their histories; the next update performs acquisition.
        for(unsigned channel=0;channel<2;++channel)selector.state[channel*14]=selectorConfig[0x7c/4+channel*6]-1;
        correction.state[1]=0;correction.state[0]=0;
        active=true;
        if(!hasTracked)stats.firstPositive=static_cast<std::int64_t>(sourceFrame);
        hasTracked=true;
    }
    const auto pitch=nativePitch(sampleRate,q16);
    std::array<std::int32_t,20> input{};input[1]=4;input[2]=static_cast<int>(interval);input[3]=6;input[5]=pitch;input[6]=1;
    std::array<std::int32_t,2> selected{};
    if(!selector.step(selectorConfig.data(),input.data(),selected.data()))return;
    const auto desired=selected[1]-pitch;
    const auto cents=correction.step(desired,6,1,settings.speed==100?0:speedRate(settings.speed),settings.speed==100?1:0,0);
    target[1]=pitchQ11(cents);target[2]=256;target[3]=ratio(target[0],cents);
}
inline void WarbleNative::gate(std::int64_t frame,const std::array<int,4>& q) noexcept {
    const auto x0=x, entryY=y; auto x7=x0;
    if(x0>=0&&x0>=entryY) { x7=sub(x0,mul(f(q[0]),.0625f)); cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+cursorOffset)&65535)),x0); latched=q; stride=q[2]; windowStep=q[3]; }
    auto y0=entryY; const auto eligible=entryY>=0||status==0;
    if(entryY>=0) { status=0; y0=add(y0,mul(mul(f(latched[1]),f(latched[0])),-1.f/32768)); }
    auto& selected=heads[headIndex];retireSelected=eligible;
    if(eligible&&selected.phase>=-30) { retireSelected=false; selected={cursor,f(stride/256.),-1536,f(windowStep/256.)}; headIndex=(headIndex+1)&3; status=-1536; }
    // Delayed x branch occurs after the read/head advancement in sample().
    x=x7; y=y0;
}
inline void WarbleNative::advanceHeads() noexcept {
    for(unsigned index=0;index<4;++index){auto& h=heads[index];if(h.phase<0){
        h.position=add(h.position,h.increment);if(h.position>=65536)h.position=sub(h.position,65536);h.phase=add(h.phase,h.windowStep);
        // When a launch is blocked by its still-active selected head, native
        // retirement accelerates that head to at least8 window units/sample.
        if(retireSelected&&index==headIndex&&h.windowStep<8)h.windowStep=8;
    }}
}
inline float WarbleNative::sumHeads() const noexcept {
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
inline float WarbleNative::feed(float left,float right) noexcept {
    if(absolute>=firstApply&&(absolute-firstApply)%interval==0) {
        if(absolute>=warmFrames) controller();
        const auto peak=truncFloat(envelope); const auto wanted=peak<=255?0:peak<1024?8192:std::min(8192,33554432/peak);
        gainQ11+=static_cast<int>((static_cast<std::int64_t>(wanted-gainQ11)*25797)>>16); gain=f(gainQ11/2048.); crt.next();
    }
    const auto r1=crt.next(),r2=crt.next(),r3=crt.next();
    const auto conditioning=mt.next();
    const auto directLeft=f(static_cast<double>(left)+conditioning),directRight=f(static_cast<double>(right)+conditioning);
    const auto direct=mul(add(directLeft,directRight),.5f);
    const auto a=static_cast<double>(directLeft)+(r1-16384)*1e-16;
    const auto b=static_cast<double>(directRight)+(r2-16384)*1e-16;
    const auto raw=f((a+b)*.5);
    audioRing[static_cast<unsigned>(absolute-warmFrames)&65535]=raw;
    detector.process(raw,gain,r3);
    envelope=std::max(std::abs(mul(raw,32768)),mul(envelope,envelopeDecay));
    ++absolute; return direct;
}
inline bool WarbleNative::prepare(double rate,const Settings& parameters,std::uint32_t seed,unsigned block) noexcept {
    if(!std::isfinite(rate)||rate<8000.||rate>192000.||std::floor(rate)!=rate||!valid(parameters)||block==0||block>65536)return false;
    ready=false;
    FloatEnvironment environment;
    sampleRate=static_cast<unsigned>(rate);warmFrames=sampleRate*2;
    interval=sampleRate*6/1000+1;firstApply=interval+1;
    const auto firstSourceApply=(firstApply+interval-warmFrames%interval)%interval;
    firstMixUpdate=(firstSourceApply+interval-1)%interval;
    readerDelay=sampleRate/50;cursorOffset=(warmFrames-readerDelay)&65535;audioOffset=(65536-(warmFrames&65535))&65535;
    attackStep=f(1./static_cast<int>(mul(40.f,f(sampleRate))/1000.f));
    dryAttackStep=f(1./static_cast<int>(mul(5.f,f(sampleRate))/1000.f));
    envelopeDecay=f(std::pow(.99951171875,static_cast<double>(f(44100.f/f(sampleRate)))));
    prepareNativeDetector(detector,sampleRate); prepareNativeCandidate(candidate,sampleRate); mt.reset(seed); crt.reset(); audioRing.fill(0); heads.fill({}); stats={};
    maximumBlock=block; headIndex=0; coarse=formant=0; settings=parameters;
    // Original public scalar rounds the normalized Mix to its native0..126
    // index. Native integer linear table is independently reconstructed by
    // floor(index*2^30/127), with the upper endpoint saturated to unity.
    const auto index=static_cast<unsigned>(mixIndex(parameters.mix));
    outerDry=outerDryTarget=mixWeight(126-index);outerWet=outerWetTarget=mixWeight(index);
    selector.reset();correction.state.fill(0);selectorConfig.fill(0);
    selectorConfig[0x74/4]=0;selectorConfig[0x78/4]=12700;
    for(unsigned channel=0;channel<2;++channel) {
        const auto at=0x7c/4+channel*6;
        selectorConfig[at]=1;selectorConfig[at+1]=asWord(toleranceAlpha(channel==0?50.f:settings.tolerance));
        selectorConfig[at+2]=1;selectorConfig[at+3]=1;selectorConfig[at+5]=50;
    }
    for(unsigned n=0;n<12;++n)selectorConfig[0xac/4+n]=1;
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
    const std::array<int,4> neutral{q0,2048,256,2333};
    for(std::int64_t frame=-static_cast<std::int64_t>(warmFrames);frame<0;++frame) {
        feed(0,0); const auto oldX=x, oldY=y; gate(frame,neutral); advanceHeads();
        if(oldX<oldY&&x>=0) { cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+cursorOffset)&65535)),x); x=sub(x,mul(f(q0),.0625f)); }
        x=add(x,1); y=add(y,1);
    }
    dryLane.heads=heads;dryLane.latched=latched;dryLane.headIndex=headIndex;
    dryLane.stride=stride;dryLane.windowStep=windowStep;dryLane.status=status;
    dryLane.x=x;dryLane.y=y;dryLane.cursor=cursor;dryLane.fader=0;
    originalDry=1;originalWet=0;originalDryTarget=0;originalWetTarget=1;
    prepareNativeCandidate(candidate,sampleRate); for(int i=0;i<(formant?5:3);++i) crt.next();
    ready=true; stats.target=target; return true;
}
inline float WarbleNative::sample(float left,float right) noexcept {
    const auto direct=feed(left,right);
    if(active) fader=std::min(1.f,add(fader,attackStep));
    else if(hasTracked) {
        // Native default unvoiced lower bound, established by the constructor
        // scalar at RVA41be6c and setter193a0, then clamped by reader173c0.
        fader=std::max(.5713931322097778f,sub(fader,attackStep));
    }
    const auto oldX=x, oldY=y;
    const std::array<int,4> neutral{1348,2048,256,2333};
    gate(static_cast<std::int64_t>(sourceFrame),sourceFrame==0?neutral:target);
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
    const std::array<int,4> originalTarget{target[0],2048,256,ratio(target[0],0)};
    const auto originalReader=dryLane.read(sourceFrame,originalTarget,audioRing,windowTable,active,hasTracked,cursorOffset,audioOffset,dryAttackStep,readerDelay);
    const auto originalDn=add(originalDry,mul(sub(originalDryTarget,originalDry),mixAlpha));
    const auto originalWn=add(originalWet,mul(sub(originalWetTarget,originalWet),mixAlpha));
    originalDry=originalDn==originalDry?originalDryTarget:originalDn;
    originalWet=originalWn==originalWet?originalWetTarget:originalWn;
    if(sourceFrame>=firstMixUpdate&&(sourceFrame-firstMixUpdate)%interval==0){originalWetTarget=truncFloat(envelope)>255?1.f:0.f;originalDryTarget=1-originalWetTarget;}
    const auto originalInner=mul(add(mul(direct,originalDry),mul(originalReader,originalWet)),readerGain);
    // Native voice bus starts from +0 before adding its active voice. This
    // ordered addition also preserves the native sign of exact-zero results.
    const auto wetBus=add(0.f,mul(reader,readerGain));
    const auto inner=add(mul(direct,dry),mul(wetBus,wet));
    const auto nextOuterDry=add(outerDry,mul(sub(outerDryTarget,outerDry),mixAlpha));
    const auto nextOuterWet=add(outerWet,mul(sub(outerWetTarget,outerWet),mixAlpha));
    outerDry=nextOuterDry==outerDry?outerDryTarget:nextOuterDry;
    outerWet=nextOuterWet==outerWet?outerWetTarget:nextOuterWet;
    const auto output=add(mul(originalInner,outerDry),mul(inner,outerWet));
    ++sourceFrame; stats.frames=sourceFrame; stats.target=target; stats.gain=gain; stats.readerFader=fader;
    stats.filtered=detector.previous; stats.crossings=detector.crossings;
    return output;
}
inline bool WarbleNative::process(const float* input,float* output,unsigned frames) noexcept {
    if(!ready||frames>maximumBlock||(frames&&!output)) return false;
    FloatEnvironment environment;
    for(unsigned n=0;n<frames;++n) { const auto value=sanitize(input?input[n]:0.f); output[n]=sample(value,value); }
    return true;
}

inline bool WarbleNative::setSettings(const Settings& parameters) noexcept {
    if(!ready||!valid(parameters))return false;
    FloatEnvironment environment;
    const auto nextMix=mixIndex(parameters.mix);
    const auto toleranceChanged=parameters.tolerance!=settings.tolerance;
    const auto dirty=parameters.speed!=settings.speed||toleranceChanged||nextMix!=mixIndex(settings.mix);
    settings=parameters;
    if(!dirty)return true;
    if(toleranceChanged){
        selectorConfig[0x98/4]=asWord(toleranceAlpha(parameters.tolerance));
        selectorConfig[0x9c/4]=wrapAdd(selectorConfig[0x9c/4],1);
    }
    // One serialized native parameter transaction: preserve filter, grain and
    // slew histories, but copy the fresh candidate and activity-control image.
    prepareNativeCandidate(candidate,sampleRate);
    pendingDry=pendingWet=0;originalDryTarget=0;originalWetTarget=1;
    outerDryTarget=mixWeight(126-static_cast<unsigned>(nextMix));outerWetTarget=mixWeight(static_cast<unsigned>(nextMix));
    crt.next(); // Original reader reconfiguration consumes one CRT draw.
    return true;
}
inline bool WarbleNative::processStereo(const float* left,const float* right,float* outputLeft,float* outputRight,unsigned frames) noexcept {
    if(!ready||frames>maximumBlock||(frames&&(!outputLeft||!outputRight)))return false;
    FloatEnvironment environment;
    for(unsigned n=0;n<frames;++n){
        const auto l=sanitize(left?left[n]:0.f),r=sanitize(right?right[n]:0.f);
        const auto value=sample(l,r);outputLeft[n]=value;outputRight[n]=value;
    }
    return true;
}
} // namespace romnezia::purple::warble
