#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace qnd {
inline constexpr float consoleSilenceDbFS = -160.f;
inline constexpr float consoleReadoutDbFS(float db) noexcept { return std::max(-99.f, db); }
struct ConsoleLevels {
    std::array<float,2> averageDb {consoleSilenceDbFS,consoleSilenceDbFS};
    std::array<float,2> rmsDb {consoleSilenceDbFS,consoleSilenceDbFS};
    std::array<float,2> samplePeak {};
    float preProtectionPeak = 0.f, liveReductionDb = 0.f, maximumReductionDb = 0.f;
    uint32_t generation = 0;
};

// Message-thread display state only. This never changes or normalizes audio.
class ConsoleMeterState {
public:
    static float db(float linear) noexcept {
        return std::isfinite(linear) && linear > 0.f ? std::max(consoleSilenceDbFS,20.f*std::log10(linear)) : consoleSilenceDbFS;
    }
    static float levelPosition(float value) noexcept {
        if(!std::isfinite(value))return 0.f;
        // More travel in the top 24 dB; the fixed endpoints remain -60 and 0.
        return std::clamp(value < -24.f ? (value+60.f)*(.45f/36.f)
                                      : .45f+(value+24.f)*(.55f/24.f),0.f,1.f);
    }
    static float reductionPosition(float value) noexcept {
        return std::isfinite(value) ? std::clamp(value/24.f,0.f,1.f) : 0.f;
    }
    void reset(uint32_t generation) noexcept {
        generation_=generation;average.fill(consoleSilenceDbFS);heldPeak.fill(consoleSilenceDbFS);holdSeconds_.fill(0.f);
        rms.fill(consoleSilenceDbFS);
        liveReduction=maximumReduction=0.f;maximumPre=maximumOutput=consoleSilenceDbFS;
    }
    void update(const ConsoleLevels& levels,float elapsedSeconds) noexcept {
        if(generation_!=levels.generation)reset(levels.generation);
        const auto elapsed=std::isfinite(elapsedSeconds)?std::clamp(elapsedSeconds,0.f,1.f):0.f;
        for(size_t i=0;i<2;++i) {
            average[i]=std::isfinite(levels.averageDb[i]) ? levels.averageDb[i] : consoleSilenceDbFS;
            rms[i]=std::isfinite(levels.rmsDb[i]) ? levels.rmsDb[i] : consoleSilenceDbFS;
            const auto peak=db(levels.samplePeak[i]);
            maximumOutput=std::max(maximumOutput,peak);
            if(peak > consoleSilenceDbFS && peak >= heldPeak[i]) {heldPeak[i]=peak;holdSeconds_[i]=1.f;}
            else {
                const auto decayTime=std::max(0.f,elapsed-holdSeconds_[i]);
                holdSeconds_[i]=std::max(0.f,holdSeconds_[i]-elapsed);
                heldPeak[i]=std::max({consoleSilenceDbFS,peak,heldPeak[i]-12.f*decayTime});
            }
            if (!hasSignal(i)) heldPeak[i] = consoleSilenceDbFS;
        }
        liveReduction=std::isfinite(levels.liveReductionDb)?std::max(0.f,levels.liveReductionDb):0.f;
        if(std::isfinite(levels.maximumReductionDb))maximumReduction=std::max(maximumReduction,levels.maximumReductionDb);
        maximumPre=std::max(maximumPre,db(levels.preProtectionPeak));
    }
    bool hasSignal(size_t channel) const noexcept {
        return rms[channel] > consoleSilenceDbFS || average[channel] > consoleSilenceDbFS
            || holdSeconds_[channel] > 0.f;
    }
    std::array<float,2> average {consoleSilenceDbFS,consoleSilenceDbFS},rms {consoleSilenceDbFS,consoleSilenceDbFS},heldPeak {consoleSilenceDbFS,consoleSilenceDbFS};
    float liveReduction=0.f,maximumReduction=0.f,maximumPre=consoleSilenceDbFS,maximumOutput=consoleSilenceDbFS;
private:
    uint32_t generation_=0;
    std::array<float,2> holdSeconds_ {};
};
}
