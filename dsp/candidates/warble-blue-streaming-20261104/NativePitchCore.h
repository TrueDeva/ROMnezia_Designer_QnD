// SPDX-License-Identifier: MIT
#pragma once
#include "MappedPitchVoice.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qnd::blue_candidate {
// Private proof: complete canonical input blocks, no advanced/legacy route.
class NativePitchCore {
    friend class VariablePitchCore;
public:
    static constexpr int maximumBlockFrames = 32768;
    explicit NativePitchCore(ReplayRate rate, float speed=90, float tolerance=90, int blockFrames=256)
        : rate_(double(rate)), blockFrames_((blockFrames>=1&&blockFrames<=maximumBlockFrames)?blockFrames:0), voices_{MappedPitchVoice(rate, MappedPitchVoice::LowGrainClock::detector, true),
                                  MappedPitchVoice(rate, MappedPitchVoice::LowGrainClock::detector, true)}, input_(blockFrames_), output_(blockFrames_), events_(blockFrames_) {
        setParameters(speed, tolerance);
    }
    static int latencyFramesForRate(int rate, int blockFrames=256) { return (blockFrames>=1&&blockFrames<=maximumBlockFrames) ? rate / 25 + blockFrames - 1 : 0; }
    int blockSize() const noexcept { return blockFrames_; }
    void setParameters(float speed, float tolerance,
                       mitfx::ToleranceRevision revision=mitfx::ToleranceRevision::detectValueChange,
                       mitfx::ParameterRevision speedRevision=mitfx::ParameterRevision::detectValueChange) noexcept {
        if(events_.empty()) return;
        const auto p=mitfx::TapeWarble2::sanitize({true,speed,tolerance,100});
        auto& e=events_[offset_];e.present=true;e.speed=p.speed;e.tolerance=p.tolerance;
        e.reseed^=revision==mitfx::ToleranceRevision::toggle ||
            (revision==mitfx::ToleranceRevision::detectValueChange && p.tolerance!=requestedTolerance_);
        e.explicitPending^=revision==mitfx::ToleranceRevision::toggle;
        e.restart^=speedRevision==mitfx::ParameterRevision::toggle ||
            (speedRevision==mitfx::ParameterRevision::detectValueChange && p.speed!=requestedSpeed_ && (p.speed==0||p.speed==100));
        requestedSpeed_=p.speed;requestedTolerance_=p.tolerance;
    }
    std::array<float,2> processSample(float left,float right) noexcept {
        if (!blockFrames_) return {};
        input_[offset_]={std::isfinite(left)?left:0.f,std::isfinite(right)?right:0.f};
        if(++offset_==blockFrames_){processBlock();offset_=0;outputCursor_=0;outputReady_=true;}
        if(!outputReady_)return {};
        const auto result=output_[outputCursor_++];
        if(outputCursor_==blockFrames_)outputReady_=false;
        return result;
    }
    // Host partitions never affect the authored canonical block boundaries.
    void process(float* left,float* right,std::size_t count) noexcept {
        for(std::size_t n=0;n<count;++n){const auto y=processSample(left[n],right[n]);left[n]=y[0];right[n]=y[1];}
    }
    void reset() noexcept {
        const auto speed=requestedSpeed_, tolerance=requestedTolerance_;
        for(auto& voice:voices_)voice=MappedPitchVoice(static_cast<ReplayRate>(rate_),MappedPitchVoice::LowGrainClock::detector,true);
        std::fill(input_.begin(),input_.end(),std::array<float,2>{});
        std::fill(output_.begin(),output_.end(),std::array<float,2>{});
        std::fill(events_.begin(),events_.end(),Event{});
        blockFrames_=int(input_.size());offset_=outputCursor_=0;random_=1;
        quiet_=true;lastActive_=outputReady_=false;requestedSpeed_=requestedTolerance_=90;
        setParameters(speed,tolerance);
    }
    std::size_t dynamicStorageBytes()const noexcept{return (input_.capacity()+output_.capacity())*sizeof(std::array<float,2>)+events_.capacity()*sizeof(Event);}
    double sampleRate() const noexcept { return rate_; }
    bool lastBlockActive() const noexcept{return lastActive_;}
    std::uint32_t randomState() const noexcept{return random_;}
private:
    struct Event {float speed{90},tolerance{90};bool present{},reseed{},explicitPending{},restart{};};
    void processBlock() noexcept {
        bool signal=false;
        for(int n=0;n<blockFrames_;++n)signal|=input_[n][0]!=0||input_[n][1]!=0;
        lastActive_=signal||!quiet_;
        for(int n=0;n<blockFrames_;++n){
            auto& e=events_[n];
            if(e.present){for(auto& voice:voices_)voice.applyDeferredParameters(e.speed,e.tolerance,e.reseed,e.explicitPending,e.restart);e={};}
            output_[n]={};
            if(lastActive_)for(std::size_t lane=0;lane<2;++lane){
                random_=214013u*random_+2531011u;
                const double noise=(int((random_>>16)&32767)-16384)*1e-16;
                const double raw=input_[n][lane];
                output_[n][lane]=float(voices_[lane].tick(raw,raw+noise).wet);
            }
        }
        if(lastActive_){
            float sum=0;
            for(std::size_t lane=0;lane<2;++lane)for(int n=0;n<blockFrames_;n+=32)sum+=std::abs(output_[n][lane]);
            quiet_=sum/float(2*((blockFrames_+31)/32))<=1e-6f;
        }
    }
    double rate_{};
    int blockFrames_{},offset_{},outputCursor_{};
    std::array<MappedPitchVoice,2>voices_;
    std::vector<std::array<float,2>>input_,output_;
    std::vector<Event>events_;
    float requestedSpeed_{90},requestedTolerance_{90};
    std::uint32_t random_{1};
    bool quiet_{true},lastActive_{},outputReady_{};
};
}
