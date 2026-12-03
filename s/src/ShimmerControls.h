// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <qnd/BoundedShimmer.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace qnd {
enum ShimmerControl { shimmerCharacter, shimmerSize, shimmerFeedback, shimmerMotion,
    shimmerPitch, shimmerReturn, shimmerDiffusion, shimmerTone, shimmerLowCut, shimmerControlCount };
inline constexpr std::array<const char*,shimmerControlCount> shimmerControlIds{
    "character","size","feedback","motion","shimmer","return","diffusion","tone","lowCut"};
inline constexpr std::array<const char*,shimmerControlCount> shimmerControlNames{
    "Character","Size","Feedback","Motion","Shimmer","Return","Diffusion","Tone","Low Cut"};
inline constexpr std::array<float,shimmerControlCount> shimmerMinimum{0,.2f,0,0,0,-18,0,-1,10};
inline constexpr std::array<float,shimmerControlCount> shimmerMaximum{2,1,.85f,1,1,12,.94f,1,1000};
inline std::array<float,shimmerControlCount> shimmerDefaults(int voice=0) noexcept {
    voice=std::clamp(voice,0,2);
    const auto p=mitfx::BoundedShimmer::forVoice(static_cast<mitfx::BoundedShimmerVoice>(voice));
    return {float(voice),p.size,p.feedback,p.motion,p.pitchAmount,p.returnDb,p.diffusion,0,voice==2?10.f:30.f};
}
inline float shimmerMidiValue(int control,float normalized) noexcept {
    const float x=std::clamp(normalized,0.f,1.f);
    if(control==shimmerCharacter)return float(std::lround(2*x));
    if(control==shimmerLowCut)return 10.f*std::pow(100.f,x);
    return shimmerMinimum[size_t(control)]+x*(shimmerMaximum[size_t(control)]-shimmerMinimum[size_t(control)]);
}
inline mitfx::BoundedShimmerParameters shimmerParameters(const std::array<float,shimmerControlCount>& values,float mix) noexcept {
    auto p=mitfx::BoundedShimmer::forVoice(static_cast<mitfx::BoundedShimmerVoice>(std::clamp(int(values[0]),0,2)));
    p.enabled=true;p.mix=mix;p.size=values[shimmerSize];p.feedback=values[shimmerFeedback];p.motion=values[shimmerMotion];
    p.pitchAmount=values[shimmerPitch];p.returnDb=values[shimmerReturn];p.diffusion=values[shimmerDiffusion];
    p.tone=values[shimmerTone];p.lowCutHz=values[shimmerLowCut];return mitfx::BoundedShimmer::sanitize(p);
}
}
