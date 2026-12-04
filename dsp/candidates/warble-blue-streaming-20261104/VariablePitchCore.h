// SPDX-License-Identifier: MIT
#pragma once
#include "NativePitchCore.h"

namespace qnd::blue_candidate {
// Original native processing-call boundaries are supplied separately from
// sample delivery. The prepared maximum supplies a fixed causal output delay.
class VariablePitchCore {
public:
    static constexpr int maximumBlockFrames=32768;
    static constexpr int maximumAdditionalDelay=maximumBlockFrames-1;
    explicit VariablePitchCore(ReplayRate rate,float speed=90,float tolerance=90,int frameLimit=512)
        : engine_(rate,speed,tolerance,frameLimit), frameLimit_(frameLimit>=1&&frameLimit<=maximumBlockFrames?frameLimit:0),output_(ringSize(frameLimit_)) {}
    bool beginBlock(int frames) noexcept {
        if(remaining_ || frames<1 || frames>frameLimit_)return false;
        engine_.blockFrames_=frames;
        engine_.offset_=0;
        first_=frame_;
        remaining_=frames;
        return true;
    }
    void setParameters(float speed,float tolerance,
                       mitfx::ToleranceRevision revision=mitfx::ToleranceRevision::detectValueChange,
                       mitfx::ParameterRevision speedRevision=mitfx::ParameterRevision::detectValueChange) noexcept {
        engine_.setParameters(speed,tolerance,revision,speedRevision);
    }
    std::array<float,2> processSample(float left,float right) noexcept {
        if(!remaining_)return {};
        engine_.input_[engine_.offset_++]={std::isfinite(left)?left:0.f,std::isfinite(right)?right:0.f};
        if(!--remaining_){
            engine_.processBlock();
            for(int n=0;n<engine_.blockFrames_;++n)
                output_[(first_+frameLimit_-1+n)&(output_.size()-1)]=engine_.output_[n];
            engine_.offset_=0;
        }
        auto& pending=output_[frame_++&(output_.size()-1)];
        const auto result=pending;
        pending={};
        return result;
    }
    bool lastBlockActive()const noexcept{return engine_.lastBlockActive();}
    std::uint32_t randomState()const noexcept{return engine_.randomState();}
    void reset()noexcept{engine_.reset();std::fill(output_.begin(),output_.end(),std::array<float,2>{});frame_=first_=0;remaining_=0;}
    std::size_t dynamicStorageBytes()const noexcept{return engine_.dynamicStorageBytes()+output_.capacity()*sizeof(std::array<float,2>);}
    double sampleRate()const noexcept{return engine_.sampleRate();}
    int remainingFrames()const noexcept{return remaining_;}
    bool blockPending()const noexcept{return remaining_!=0;}
private:
    static std::size_t ringSize(int bound)noexcept{std::size_t n=1;while(n<std::size_t(2*bound))n*=2;return n;}
    NativePitchCore engine_;
    int frameLimit_{};
    std::vector<std::array<float,2>>output_;
    std::uint64_t frame_{},first_{};
    int remaining_{};
};
}
