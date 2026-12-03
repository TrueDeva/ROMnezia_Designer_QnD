// SPDX-License-Identifier: MIT
#pragma once
#include "WarblePurpleNative.h"
namespace romnezia::purple::warble {
struct ProfileParameters {
    float speed=100,tolerance=50,mix=100;
    bool bypass=false;
};
// Independent native-software Warble Purple profile. All calls are serialized.
// Prepare/reset are off-thread. No vendor runtime or audio I/O is used.
class WarblePurpleProfile final {
public:
    bool prepare(double rate,const ProfileParameters& parameters,std::uint32_t seed,unsigned block=4096) noexcept {
        if(!std::isfinite(rate)||rate<8000||rate>192000||std::floor(rate)!=rate||!valid(effect(parameters))||block==0||block>65536)return false;
        FloatEnvironment environment;
        if(!core.prepare(rate,effect(parameters),seed,block))return false;
        sampleRate=rate;requested=parameters;noiseSeed=seed;maximumBlock=block;
        delayFrames=static_cast<unsigned>(std::lround(rate*.024));
        rampFrames=std::max(1u,static_cast<unsigned>(std::lround(rate*.020)));
        dry.fill({0,0});position=0;presence=requested.bypass?0.:1.;prepared=true;
        return true;
    }
    bool reset() noexcept {
        if(!prepared)return false;
        return prepare(sampleRate,requested,noiseSeed,maximumBlock);
    }
    bool setParameters(const ProfileParameters& parameters) noexcept {
        if(!valid(effect(parameters)))return false;
        if(prepared&&!core.setSettings(effect(parameters)))return false;
        requested=parameters;return true;
    }
    bool processStereo(const float* left,const float* right,float* outLeft,float* outRight,unsigned frames) noexcept {
        if(frames>65536||(frames&&(!outLeft||!outRight||outLeft==outRight))||(prepared&&frames>maximumBlock))return false;
        FloatEnvironment environment;
        if(!prepared){for(unsigned n=0;n<frames;++n){const auto l=clean(left?left[n]:0.f),r=clean(right?right[n]:0.f);outLeft[n]=l;outRight[n]=r;}return false;}
        for(unsigned n=0;n<frames;++n){
            const float l=clean(left?left[n]:0.f),r=clean(right?right[n]:0.f);
            const auto delayed=dry[position];dry[position]={l,r};if(++position==delayFrames)position=0;
            float wetLeft=0,wetRight=0;
            if(!core.processStereo(&l,&r,&wetLeft,&wetRight,1))return false;
            const double target=requested.bypass?0.:1.,step=1./rampFrames;
            presence+=std::clamp(target-presence,-step,step);
            if(std::abs(target-presence)<1.e-12)presence=target;
            if(presence==0){outLeft[n]=delayed[0];outRight[n]=delayed[1];}
            else if(presence==1){outLeft[n]=wetLeft;outRight[n]=wetRight;}
            else{
                constexpr auto limit=static_cast<double>(std::numeric_limits<float>::max());
                outLeft[n]=f(std::clamp(static_cast<double>(delayed[0])+presence*(static_cast<double>(wetLeft)-delayed[0]),-limit,limit));
                outRight[n]=f(std::clamp(static_cast<double>(delayed[1])+presence*(static_cast<double>(wetRight)-delayed[1]),-limit,limit));
            }
        }
        return true;
    }
    unsigned latencyFrames() const noexcept {return prepared?delayFrames:0;}
    const ProfileParameters& parameters() const noexcept {return requested;}
    const Diagnostics& diagnostics() const noexcept {return core.diagnostics();}
    double activePresence() const noexcept {return presence;}
    static constexpr std::size_t storageBytes() noexcept {return sizeof(WarblePurpleProfile);}
private:
    static Settings effect(const ProfileParameters& p) noexcept {return {p.speed,p.tolerance,p.mix};}
    static float clean(float input) noexcept {return std::isfinite(input)?input:0.f;}
    WarbleNative core;
    std::array<std::array<float,2>,4608> dry{};
    ProfileParameters requested{};
    double sampleRate=48000,presence=1;
    unsigned noiseSeed=1,maximumBlock=4096,delayFrames=0,rampFrames=1,position=0;
    bool prepared=false;
};
} // namespace romnezia::purple::warble
