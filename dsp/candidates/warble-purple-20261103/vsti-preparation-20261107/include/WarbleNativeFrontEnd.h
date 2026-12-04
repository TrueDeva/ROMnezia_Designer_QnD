#pragma once
// Authored rate-dependent configuration around the frozen Purple arithmetic.
// Native component and audio qualifications are recorded in WARBLE_NATIVE.md.
#include "PurpleRealtime.h"
namespace romnezia::purple::warble {
inline int nativePitch(unsigned rate,int q16) noexcept {
    const auto centsPerLog=1200.f/f(std::log(2.));
    const auto referencePeriod=f(rate)/27.5f;
    const auto offset=add(mul(f(std::log(static_cast<double>(referencePeriod))),centsPerLog),2100);
    const auto rawPeriod=mul(f(q16),1.f/65536);
    return truncFloat(sub(offset,mul(f(std::log(static_cast<double>(rawPeriod))),centsPerLog)));
}
inline void prepareNativeDetector(Detector& detector,unsigned rate) noexcept {
        detector.prepare();auto& coefficients=detector.coefficients;auto& smoothing=detector.smoothing;
        if(rate==48000)return;
        const auto q=f(1/std::sqrt(2.0));
        const auto biquad=[q,rate](double hz,bool high) noexcept {
            const auto k=f(std::tan(hz*3.141592653589793/rate));
            const auto ratio=k/q,square=mul(k,k),den=add(add(ratio,1),square);
            const auto b0=high?1.f:square,b1=high?-2.f:mul(add(k,k),k);
            return std::array<float,5>{b0/den,b1/den,b0/den,add(sub(1,square),sub(1,square))/den,-add(sub(1,ratio),square)/den};
        };
        const auto lp=biquad(450,false),hp=biquad(140,true);
        for(unsigned s=0;s<6;++s)for(unsigned k=0;k<5;++k)coefficients[s*5+k]=(s<3?lp:hp)[k];
        const auto k=f(std::tan(100*3.141592653589793/rate)),den=add(k,1);
        const std::array<float,5> one{k/den,k/den,0,sub(1,k)/den,0};
        for(unsigned j=0;j<5;++j)coefficients[20+j]=one[j];
        const auto exponent=f(44100.f/f(rate));
        smoothing={f(std::pow(.998291015625,exponent)),f(std::pow(.998291015625,exponent)),f(std::pow(.9921875,exponent))};
}
inline std::uint64_t packedNativeDetector(const Detector& detector,unsigned rate) noexcept {
    const auto lookback=rate*6/1000;const auto cursor=detector.cursor;
    const auto delta=(detector.crossingHistory[cursor]-detector.crossingHistory[(cursor+lookback)&2047])&0xffc;
    return detector.word|(delta>=0x4c?2:0);
}
inline void prepareNativeCandidate(Candidate& candidate,unsigned rate) noexcept {
        candidate.reset();
        // Native bounds use rounded double divisions then signed16 storage.
        candidate.put(0x280,static_cast<std::int16_t>(rate/1000.+.5));
        candidate.put(0x284,static_cast<std::int16_t>(rate/50.+.5));
        candidate.put(0x290,static_cast<int>(rate*.02+.5));
}
} // namespace romnezia::purple::warble
