// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "qnd/detail/PitchFixController.h"
#include "qnd/detail/PitchCandidateHistory.h"

namespace qnd::mitfx {
struct PitchWarbleParameters {
    bool enabled{false};
    float speed{100.f};      // 50 .. 100; correction movement
    float tolerance{50.f};   // 50 .. 100; persistence of the intended note
    float mix{100.f};        // 1 .. 100 percent; linear, default fully wet
};

// Independent, deliberately bounded musical approximation, not Yamaha DSP.
// One shared monophonic detector/correction drives waveform-aligned stereo grains.
// prepare/reset run off-thread; setParameters/process are serialized by caller.
class PitchWarble {
public:
    bool prepare(double sampleRate);
    void reset() noexcept;
    void setParameters(const PitchWarbleParameters&) noexcept;
    std::array<float,2> processSample(float left, float right) noexcept;
    void process(float* left, float* right, std::size_t frames) noexcept;
    static PitchWarbleParameters sanitize(PitchWarbleParameters) noexcept;
    double detectedHz() const noexcept { return detectedHz_; }
    double confidence() const noexcept { return confidence_; }
    double correctionCents() const noexcept { return correction_; }
    // Nominal centre of the active path, not an exact latency/PDC guarantee.
    std::size_t nominalDelaySamples() const noexcept { return centre_; }
    std::size_t storageBytes() const noexcept;
private:
    friend struct PitchWarbleProbe; // Offline diagnostics; no callback or file I/O in DSP.
    void analyze() noexcept;
    void updateCorrection(double cents, bool valid) noexcept;
    void updateCorrection(double cents, bool valid, double compensationCents) noexcept;
    void submitObservation(double cents,bool valid,double compensationCents) noexcept;
    void updateMechanism() noexcept;
    void alignCandidate() noexcept;
    void resetModulation() noexcept;
    void observeModulation(double rawCents) noexcept;
    bool verifiedMechanism() const noexcept {return parameters_.speed!=100.f||parameters_.tolerance!=50.f;}
    double read(unsigned channel, double delay) const noexcept;
    static constexpr std::size_t analysisCapacity=512;
    std::array<std::array<float,analysisCapacity>,2> analysis_{};
    std::array<std::array<double,4>,2> low_{};
    std::array<double,2> dcIn_{},dcOut_{};
    std::array<double,192> difference_{};
    struct EdgeObservation { std::uint64_t last{}; std::size_t half{},period{}; bool positive{},started{}; };
    std::array<EdgeObservation,2> edges_{};
    std::uint64_t edgeFrame_{};
    std::array<double,16> edgePeriods_{},compensationPeriods_{};
    std::size_t edgeCursor_{},edgeCount_{};
    std::array<double,4> periodHistory_{};
    std::size_t periodCursor_{};
    bool periodAcquired_{};
    std::array<std::vector<float>,2> delay_{};
    struct Grain { double delay{}; std::size_t age{}; };
    std::array<Grain,2> grains_{};
    std::size_t grainHop_{480};
    PitchWarbleParameters parameters_{};
    double rate_{48000.},analysisRate_{8000.},lowAlpha_{},dcAlpha_{};
    double detectedHz_{},confidence_{},correction_{},desired_{},ratio_{1.};
    double track1_{},track2_{},target_{},ageMs_{},lostMs_{};
    std::int32_t previousCandidate_{},trackDerivative_{},trackPivot_{};
    std::int64_t trackAccumulator_{};
    bool trackerArmed_{};
    double enabled_{},mix_{1.};
    std::size_t write_{},analysisWrite_{},analysisCount_{},hopCount_{},decimationCount_{};
    std::size_t decimation_{6},hop_{80},window_{192},maximumLag_{124},minimumLag_{5};
    std::size_t centre_{1152},base_{384},fadeFrames_{960};
    bool prepared_{},acquired_{};
    detail::PitchFixClock mechanismClock_{};
    detail::PitchFixController mechanism_{};
    std::int32_t mechanismCandidate_{};
    double mechanismCompensation_{},mechanismOffset_{};
    bool mechanismValid_{};
    std::array<detail::PitchCandidateHistory,2> candidateHistory_{};
    unsigned candidateChannel_{};
    bool observationValid_{};
    bool compensationCoherent_{true};
    std::array<detail::PitchCandidateHistory::Result,3> candidateSlots_{};unsigned candidateSlot_{};
    bool returnTransition_{};
    double modulationPitch_{},modulationExtreme_{};
    int modulationDirection_{},fallingEvidenceMs_{};
    unsigned modulationAge_{},lastTurn_{},previousTurn_{},turnCount_{};
    bool modulationActive_{};
    std::array<int,4> modulationSteps_{};unsigned modulationStepCursor_{};
    int modulationPrevious_{},cyclePeak_{},previousCyclePeak_{};
    bool transitionActive_{};int transitionMs_{},stableObservationMs_{},observationCandidate_{};
};
}
