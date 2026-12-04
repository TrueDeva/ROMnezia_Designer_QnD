#pragma once
// Authored native-behavior Warble Purple controller. Neutral chromatic profile.
// Separate from the frozen approximate prepared adapter and Octaver presets.
#include "PurpleRealtime.h"

namespace romnezia::purple::warble {
inline std::int32_t wrapAdd(std::int32_t a,std::int32_t b) noexcept {
    return signedWord(static_cast<std::uint32_t>(a)+static_cast<std::uint32_t>(b));
}
inline std::int32_t integerFilter(std::int32_t input,std::int32_t previous,std::uint32_t weight) noexcept {
    const auto difference=static_cast<std::uint32_t>(input)-static_cast<std::uint32_t>(previous);
    const auto product=signedWord(difference*weight);
    return wrapAdd(previous,static_cast<std::int32_t>(static_cast<std::int64_t>(product)>>16));
}
inline std::uint32_t filterWeight(float alpha,unsigned elapsed) noexcept {
    const auto residual=sub(1,alpha); auto power=residual;
    for(unsigned n=1;n<elapsed;++n) power=mul(power,residual);
    return static_cast<std::uint32_t>((1-static_cast<double>(power))*65536.);
}
inline float fromWord(std::int32_t value) noexcept { float x;std::memcpy(&x,&value,4);return x; }
inline std::int32_t asWord(float value) noexcept { std::int32_t x;std::memcpy(&x,&value,4);return x; }
inline float toleranceAlpha(float tolerance) noexcept {
    if(tolerance==100) return 0;
    const auto normalized=tolerance/100.f;
    return f(std::pow(2.,static_cast<double>(mul(mul(normalized,normalized),-9))));
}
inline float speedRate(float speed) noexcept {
    if(speed<=0) return 0;
    const auto exponent=f(static_cast<double>(add(mul(speed,-.25f),1))*.425);
    return f(std::pow(.5,static_cast<double>(exponent)))/10.f;
}

struct Selector final {
    // Two14-word channels: revision, previous, derivative, two integer filters,
    // residual accumulator, adaptive flag, age/revision, cached quantizer state.
    std::array<std::int32_t,28> state{};
    void reset() noexcept {
        state.fill(0);state[13]=state[27]=12700;
    }
    bool step(const std::int32_t* config,const std::int32_t* input,std::int32_t* target) noexcept {
        if(config[0]!=0) return false;
        unsigned mask=0;for(unsigned n=0;n<12;++n) mask|=static_cast<unsigned>(config[0xac/4+n])<<n;
        if(mask!=4095||config[0x74/4]!=0||config[0x78/4]!=12700) return false;
        const auto pitch=input[0x14/4];const auto elapsed=static_cast<unsigned>(input[0xc/4]);
        if(elapsed==0||elapsed>1000) return false;
        for(unsigned channel=0;channel<2;++channel) {
            auto* s=state.data()+channel*14;const auto* c=config+0x7c/4+channel*6;
            if(s[0]!=c[0]) { s[0]=c[0];s[6]=s[7]=0; }
            if(s[8]!=c[2]) { s[8]=c[2];s[7]=0; }
            const auto velocity=wrappedProduct(wrapAdd(pitch,-s[1]),100);s[1]=pitch;
            int filtered=pitch;
            bool filtering=true;
            if(s[7]<c[3]) {
                s[7]=wrapAdd(s[7],static_cast<int>(elapsed));
                if(s[7]<c[3]) filtering=false;
                else { s[3]=s[4]=pitch;s[2]=velocity; }
            }
            if(filtering) {
                auto alpha=fromWord(c[1]);
                if(s[6]) {
                    s[6]=0;
                    const auto extra=f(std::min(975,2*std::abs(pitch-s[3]))+25)/1000.f;
                    if(extra>alpha) alpha=extra;
                }
                const auto weight=filterWeight(alpha,elapsed);
                s[2]=integerFilter(velocity,s[2],filterWeight(.15f,elapsed));
                s[3]=integerFilter(pitch,s[3],weight);s[4]=integerFilter(s[3],s[4],weight);
                const auto residual=pitch-s[4];
                if((residual>0&&s[5]<0)||(residual<0&&s[5]>0)) s[5]=0;
                if(residual>80) s[5]=wrapAdd(s[5],residual+80);
                else if(residual<-80) s[5]=wrapAdd(s[5],residual-80);
                const auto movement=std::abs(s[2]);
                if(movement<80&&s[5]!=0) s[5]=wrapAdd(s[5],(s[5]>0?1:-1)*(3200-30*movement));
                if(std::abs(s[5])>40000) s[6]=1;
                filtered=s[4];
            }
            const auto coarse=config[0xdc/4];const auto value=filtered-c[4]+coarse;
            const auto threshold=c[5];
            const auto refresh=s[11]!=4095||s[12]!=0||s[13]!=12700;
            if(refresh||(std::abs(value-s[10])>=threshold&&std::abs(value-s[9])>=threshold/2)) {
                s[9]=value;s[10]=std::clamp(static_cast<int>(std::floor((value+50)/100.))*100,0,12700);
                s[11]=4095;s[12]=0;s[13]=12700;
            }
            target[channel]=s[10]-coarse;
        }
        return true;
    }
};

struct Slew final {
    // Native reader fields: published correction, cached revision, current, age.
    std::array<std::int32_t,4> state{};
    int step(int desired,unsigned elapsed,int revision,float rate,int immediate,int acquireMs) noexcept {
        if(immediate==1) { state[0]=desired;return desired; }
        if(state[1]!=revision) { state[1]=revision;state[3]=0; }
        if(state[3]<acquireMs) { state[3]+=static_cast<int>(elapsed);state[2]=desired;state[0]=desired;return desired; }
        const auto current=state[2];
        if(current==desired) { state[0]=desired;return desired; }
        const auto movement=std::max(1,truncFloat(mul(f(elapsed),rate)));
        if(desired==0) state[2]=0;
        else state[2]=current>desired?std::max(desired,current-movement):std::min(desired,current+movement);
        state[0]=state[2];return state[0];
    }
};
} // namespace romnezia::purple::warble
