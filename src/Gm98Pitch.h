#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

// Exact Win98 SE dmsynth.dll parameter/EG2 laws, re-expressed for QnD's
// per-sample renderer. Evidence and remaining timing limits: docs/gm98-pitch-audit/README.md.
// This is the patch's native pitch envelope; it is not a TVA/TVF user effect.
namespace qnd::gm98 {
struct PitchParameters {
    int32_t attackTimecents=INT32_MIN,decayTimecents=INT32_MIN,releaseTimecents=INT32_MIN;
    int sustain=1000,range=0,velocityToAttack=0,keyToDecay=0;
    uint32_t specified=0;
};
inline void applyPitchConnection(PitchParameters& p,uint16_t source,uint16_t control,
                                 uint16_t destination,uint16_t transform,int32_t scale) noexcept {
    if(control!=0 || transform!=0)return;
    // Native SAR followed by a signed WORD store, not floating-point cents.
    const int word=static_cast<int16_t>(scale>>16);
    if(source==5 && destination==3){p.range=std::clamp(word,-1200,1200);p.specified|=1;}
    else if(source==2 && destination==0x30a){p.velocityToAttack=std::clamp(word,-12000,12000);p.specified|=2;}
    else if(source==3 && destination==0x30b){p.keyToDecay=std::clamp(word,-12000,12000);p.specified|=4;}
    else if(source==0)switch(destination){
        case 0x30a:p.attackTimecents=scale;p.specified|=8;break;
        case 0x30b:p.decayTimecents=scale;p.specified|=16;break;
        case 0x30d:p.releaseTimecents=scale;p.specified|=32;break;
        case 0x30e:p.sustain=std::clamp(word,0,1000);p.specified|=64;break;
        default:break;
    }
}
inline void overlayPitchParameters(PitchParameters& dst,const PitchParameters& src) noexcept {
    if(src.specified&1)dst.range=src.range;
    if(src.specified&2)dst.velocityToAttack=src.velocityToAttack;
    if(src.specified&4)dst.keyToDecay=src.keyToDecay;
    if(src.specified&8)dst.attackTimecents=src.attackTimecents;
    if(src.specified&16)dst.decayTimecents=src.decayTimecents;
    if(src.specified&32)dst.releaseTimecents=src.releaseTimecents;
    if(src.specified&64)dst.sustain=src.sustain;
    dst.specified|=src.specified;
}
inline uint64_t nativeTimeFrames(int32_t scale,double rate) noexcept {
    if(scale==INT32_MIN)return 0;
    return static_cast<uint64_t>(std::clamp(rate*std::exp2(double(scale)/(65536.*1200.)),0.,1764000.));
}
inline int nativeRatioQ12(int cents) noexcept {
    cents=std::clamp(cents,-4800,4800);
    const auto fine=[](int x){return int(4096.*std::pow(2.,double(x)/1200.));};
    if(cents>=-100&&cents<=100)return fine(cents);
    const int semitones=cents/100,octaves=semitones/12;
    int fraction=fine(cents%100);
    if(octaves>=0)fraction<<=octaves;else fraction>>=-octaves;
    const int coarse=int(4096.*std::pow(2.,double(semitones%12)/12.));
    return int((int64_t(fraction)*coarse)>>12);
}
class PitchEnvelope {
public:
    uint64_t attackFrames=0,decayFrames=0,releaseFrames=0;
    void start(const PitchParameters& p,double rate,int note,int velocity) noexcept {
        sustain_=std::clamp(p.sustain,0,1000);range_=std::clamp(p.range,-1200,1200);
        age_=releaseAt_=0;released_=false;releaseStart_=0;lastCents_=INT32_MIN;ratio_=1;
        attackFrames=nativeTimeFrames(p.attackTimecents,rate)*uint64_t(nativeRatioQ12(p.velocityToAttack*std::clamp(velocity,0,127)/127))/4096;
        decayFrames=nativeTimeFrames(p.decayTimecents,rate)*uint64_t(nativeRatioQ12(p.keyToDecay*std::clamp(note,0,127)/127))/4096;
        decayFrames=decayFrames*uint64_t(1000-sustain_)/1000;
        releaseFrames=nativeTimeFrames(p.releaseTimecents,rate);
    }
    int level() const noexcept {
        if(!released_ || age_<=releaseAt_)return heldLevel(age_);
        const auto elapsed=age_-releaseAt_;
        return elapsed>=releaseFrames?0:int(uint64_t(releaseStart_)*(releaseFrames-elapsed)/releaseFrames);
    }
    int nextCents() noexcept {const int cents=level()*range_/1000;++age_;return cents;}
    double nextRatio() noexcept {
        if(range_==0)return 1.;
        const int cents=nextCents();
        if(cents!=lastCents_){lastCents_=cents;ratio_=std::exp2(double(cents)/1200.);}
        return ratio_;
    }
    void noteOff() noexcept {
        if(released_)return;
        // Win98 clamps note-off to at least one native sample after admission.
        releaseAt_=std::max<uint64_t>(age_,1);releaseStart_=heldLevel(releaseAt_);
        // L$820 uses the EG1 attack transfer even for EG2's release duration.
        // The subsequent pitch-release value still starts at its LINEAR level.
        int durationLevel=releaseStart_;
        if(releaseAt_<attackFrames){
            const int index=releaseStart_/5;
            durationLevel=index==0?0:int(1000.+(10000./96.)*std::log10(std::pow(index*.005,2.)));
        }
        releaseFrames=releaseFrames*uint64_t(std::clamp(durationLevel,0,1000))/1000;
        released_=true;
    }
private:
    int heldLevel(uint64_t age) const noexcept {
        if(age<attackFrames)return int(age*1000/attackFrames);
        age-=attackFrames;
        if(age<decayFrames)return 1000-int(age*uint64_t(1000-sustain_)/decayFrames);
        return sustain_;
    }
    int sustain_=1000,range_=0,releaseStart_=0,lastCents_=INT32_MIN;
    uint64_t age_=0,releaseAt_=0;
    bool released_=false;
    double ratio_=1;
};
}
