#pragma once
#include <juce_dsp/juce_dsp.h>
#include <vector>
namespace qnd {
// Stereo-linked 4x oversampled lookahead protection. Float headroom is retained
// throughout the synth/FX path. All storage is prepared off the audio thread.
class OutputProtection {
public:
    void prepare(double rate,int maximumBlock,bool enabled=true,float thresholdDb=-2.f);
    void reset() noexcept;
    // Legacy always-enabled, unity-compensation reference path.
    void process(float*,float*,int) noexcept;
    void process(float*,float*,int,bool enabled) noexcept;
    void process(float*,float*,int,bool enabled,float thresholdDb) noexcept;
    int latency() const noexcept {return latency_;}
    float reductionDb() const noexcept;
    // Latest stereo-linked attenuation before compensation; no block peak hold.
    float liveReductionDb() const noexcept;
    float peak() const noexcept {return peak_;}
private:
    void processWithBypass(float*,float*,int) noexcept;
    juce::dsp::Oversampling<float> oversampling_{2,2,juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR,true,true};
    std::vector<float> left_,right_,maxValues_;
    std::vector<uint64_t> maxPositions_;
    size_t read_=0,head_=0,tail_=0;
    uint64_t position_=0;
    int delay_=0,latency_=0;
    float gain_=1,release_=0,attack_=0,peak_=0,reduction_=1,liveReduction_=1;
    juce::SmoothedValue<float> limitingPresence_;
    juce::SmoothedValue<float> boostDb_;
    bool targetEnabled_=true;
};
}
