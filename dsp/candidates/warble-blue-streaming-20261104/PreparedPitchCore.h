// SPDX-License-Identifier: MIT
#pragma once
#include "VariablePitchCore.h"

namespace qnd::blue_candidate {
// One engine serves fixed clocks and explicitly declared native callbacks.
class PreparedPitchCore {
public:
    explicit PreparedPitchCore(ReplayRate rate,float speed=90,float tolerance=90,int profile=256,int capacity=0)
        : engine_(rate,speed,tolerance,capacity?capacity:(profile==66048?512:profile)),fixedFrames_(profile==66048?0:profile) {}
    void setParameters(float speed,float tolerance,
                       mitfx::ToleranceRevision revision=mitfx::ToleranceRevision::detectValueChange,
                       mitfx::ParameterRevision speedRevision=mitfx::ParameterRevision::detectValueChange) noexcept {
        engine_.setParameters(speed,tolerance,revision,speedRevision);
    }
    bool beginBlock(int frames) noexcept {return !fixedFrames_ && engine_.beginBlock(frames);}
    std::array<float,2> processSample(float left,float right) noexcept {
        if(fixedFrames_ && !engine_.blockPending())engine_.beginBlock(fixedFrames_);
        return engine_.processSample(left,right);
    }
    void reset()noexcept{engine_.reset();}
    std::size_t dynamicStorageBytes()const noexcept{return engine_.dynamicStorageBytes();}
    int remainingFrames()const noexcept{return engine_.remainingFrames();}
    double sampleRate()const noexcept{return engine_.sampleRate();}
    bool lastBlockActive()const noexcept{return engine_.lastBlockActive();}
    std::uint32_t randomState()const noexcept{return engine_.randomState();}
private:
    VariablePitchCore engine_;
    int fixedFrames_{};
};
}
