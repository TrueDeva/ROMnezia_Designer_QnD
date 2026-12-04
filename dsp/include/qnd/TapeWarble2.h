// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cmath>
#include <vector>
namespace qnd::mitfx {
// Native processing clock; select only when preparing a replacement runtime.
enum class NativeBlockProfile : unsigned { frames128=128, frames256=256, frames512=512, callbacks=66048, callbacks512=callbacks };

struct NativeClockConfig {
    NativeBlockProfile profile{NativeBlockProfile::frames256};
    unsigned maximumFrames{256};
    static constexpr NativeClockConfig callbacks(unsigned bound) noexcept {return {NativeBlockProfile::callbacks,bound};}
    static constexpr NativeClockConfig fixed(NativeBlockProfile value) noexcept {return {value,value==NativeBlockProfile::callbacks512?512u:static_cast<unsigned>(value)};}
};

struct TapeWarble2Parameters {
    bool enabled{false};
    float speed{90};     // 0..100; startup hold and correction settling. Zero is Off.
    float tolerance{90}; // 0..100; note tracking response.
    float mix{100};      // 0..100 percent, aligned linear dry/wet.
};
// Explicit rack writes can carry an even or odd number of native revisions.
enum class ParameterRevision { detectValueChange, unchanged, toggle };
using ToleranceRevision = ParameterRevision;

namespace detail {
inline double tapeWarbleSettling(double speed) noexcept {
    if (speed == 0) return 0;
    if (speed == 100) return 1;
    // Preserve the measured setter's operation order and binary coefficient.
    return std::pow(.5, (1 - (speed * .01 + speed * speed * .00030000000000000003) * .25) * 12);
}
}

// General independently authored controller. Call tick once per logical ms.
// Observed Cubase coefficient laws inform it; adaptive dwell/dropout policies
// are authored approximations, not a proprietary controller implementation.
class TapeWarble2Controller {
public:
    void setParameters(float speed,float tolerance,
                       ToleranceRevision revision=ToleranceRevision::detectValueChange,
                       ParameterRevision speedRevision=ParameterRevision::detectValueChange) noexcept;
    void reset() noexcept;
    double tick(double measuredCents,bool valid,double confidence=1) noexcept;
    double trackedCents() const noexcept {return track2_;}
    double correctionCents() const noexcept {return correction_;}
    bool acquired() const noexcept {return acquired_;}
private:
    double speed_{90},tolerance_{90},tracking_{},settling_{};
    double track1_{},track2_{},correction_{},smoothedCorrection_{};
    double previousPitch_{},pitchVelocity_{},relockEvidence_{};
    int hold_{10},age_{};
    bool acquired_{},reseed_{},restartHold_{};
    std::array<double,3> acquisition_{};
    double acquisitionTrack_{},acquisitionMotion_{};
    unsigned acquisitionTicks_{},acquisitionCount_{};
    bool provisional_{},transition_{};
};
// Independent per-channel estimators/controllers drive stereo grains.
// Dry, zero Mix and bypass share the prepared latency. No allocations after prepare.
class TapeWarble2 {
public:
    TapeWarble2() noexcept;
    ~TapeWarble2();
    TapeWarble2(const TapeWarble2&);
    TapeWarble2& operator=(const TapeWarble2&);
    TapeWarble2(TapeWarble2&&) noexcept;
    TapeWarble2& operator=(TapeWarble2&&) noexcept;

    bool prepare(double sampleRate, NativeBlockProfile profile=NativeBlockProfile::frames256) noexcept;
    bool prepare(double sampleRate,NativeClockConfig config) noexcept;
    unsigned nativeFrameLimit()const noexcept{return nativeFrameLimit_;}
    NativeClockConfig nativeClockConfig()const noexcept{return {nativeBlockProfile_,nativeFrameLimit_};}
    NativeBlockProfile nativeBlockProfile() const noexcept { return nativeBlockProfile_; }
    // Declare an ORIGINAL native processing call; delivery chunks do not select its clock.
    bool beginNativeBlock(int frames) noexcept;
    std::size_t nativeBlockRemaining() const noexcept;
    bool processNativeBlockPart(float* left,float* right,std::size_t frames) noexcept;
    void reset() noexcept;
    void setParameters(TapeWarble2Parameters,
                       ToleranceRevision revision=ToleranceRevision::detectValueChange,
                       ParameterRevision speedRevision=ParameterRevision::detectValueChange) noexcept;
    const TapeWarble2Parameters& parameters() const noexcept {return requested_;}
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    static double nativeProcessingRate(double rate) noexcept { return double(float(rate)); }
    static bool nativeRateSupported(double rate) noexcept { return std::isfinite(rate) && rate >= 8000 && rate <= 192000; }
    static std::size_t latencyFramesForRate(double rate,NativeBlockProfile profile=NativeBlockProfile::frames256) noexcept {
        return latencyFramesForRate(rate,NativeClockConfig::fixed(profile));
    }
    static std::size_t latencyFramesForRate(double rate,NativeClockConfig config) noexcept {
        const auto frames=config.maximumFrames;
        const bool callbacks=config.profile==NativeBlockProfile::callbacks;
        if(!frames || frames>32768 || (!callbacks &&
            ((config.profile!=NativeBlockProfile::frames128 && config.profile!=NativeBlockProfile::frames256 && config.profile!=NativeBlockProfile::frames512) || frames!=static_cast<unsigned>(config.profile))))return 0;
        if(!std::isfinite(rate)||rate<8000||rate>192000)return 0;
        const bool native=nativeRateSupported(rate);
        if(!native&&config.profile!=NativeBlockProfile::frames256)return 0;
        return (native ? std::size_t(nativeProcessingRate(rate) * .040) : std::size_t(std::lround(rate * .024)))+(native?frames-1:0);
    }
    std::size_t latencyFrames() const noexcept {return centre_;}
    std::size_t storageBytes() const noexcept;
    double detectedHz() const noexcept {return detectedHz_[0];}
    double detectedHz(std::size_t channel) const noexcept {return detectedHz_[channel<2?channel:0];}
    double confidence() const noexcept {return confidence_[0];}
    double confidence(std::size_t channel) const noexcept {return confidence_[channel<2?channel:0];}
    double correctionCents() const noexcept {return controller_[0].correctionCents();}
    double correctionCents(std::size_t channel) const noexcept {return controller_[channel<2?channel:0].correctionCents();}
    double diagnosticTrackedCents() const noexcept {return controller_[0].trackedCents();}
    double diagnosticTrackedCents(std::size_t channel) const noexcept {return controller_[channel<2?channel:0].trackedCents();}
    bool diagnosticVoiced() const noexcept {return voiced_[0];}
    bool diagnosticVoiced(std::size_t channel) const noexcept {return voiced_[channel<2?channel:0];}
    double diagnosticRatioCents() const noexcept {return 1200*std::log2(ratio_[0]);}
    double diagnosticRatioCents(std::size_t channel) const noexcept {return 1200*std::log2(ratio_[channel<2?channel:0]);}

    static TapeWarble2Parameters sanitize(TapeWarble2Parameters) noexcept;
private:
    struct MappedState;
    static constexpr std::size_t analysisCapacity=1024;
    struct Grain {double delay{};std::size_t age{};};
    void analyze() noexcept;
    double tap(std::size_t channel,double age) const noexcept;
    double analysisSample(std::size_t channel,std::size_t age) const noexcept;
    NativeBlockProfile nativeBlockProfile_{NativeBlockProfile::frames256};
    unsigned nativeFrameLimit_{256};
    TapeWarble2Parameters requested_{};
    std::array<TapeWarble2Controller,2> controller_;
    std::vector<float> history_;
    std::vector<MappedState> mapped_;
    std::array<std::array<float,analysisCapacity>,2> analysis_{};
    std::array<std::array<double,3>,2> low_{};
    std::array<double,2> hpIn_{},hpOut_{};
    std::array<std::array<double,512>,2> difference_{};
    std::array<double,1025> hann_{};
    std::array<std::array<Grain,2>,2> grains_{};
    std::array<double,2> detectedHz_{},confidence_{},measuredCents_{},ratio_{1,1},targetRatio_{1,1};
    double rate_{48000},analysisRate_{8000},lowAlpha_{},hpPole_{},ratioAlpha_{},controlPhase_{1},mix_{1};
    std::size_t capacity_{},write_{},valid_{},centre_{latencyFramesForRate(48000)},grainHop_{480},fadeFrames_{960};
    std::size_t decimation_{6},decimationCount_{},analysisWrite_{},analysisCount_{},hop_{40},hopCount_{},window_{256},maximumLag_{146},minimumLag_{4};
    std::array<bool,2> voiced_{};
    bool prepared_{};
};
}
