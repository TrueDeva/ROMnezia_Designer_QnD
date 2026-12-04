// SPDX-License-Identifier: MIT
#pragma once

#include "PeriodDetector.h"
#include "PeriodOverlap.h"
#include <qnd/TapeWarble2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qnd::blue_candidate {

// Independently authored streaming wet voice on Blue's output clock.
// Mix and bypass belong to the caller's fixed dry path.
class MappedPitchVoice {
public:
    enum class LowGrainClock { detector, wetReference };
    static constexpr double lowRegisterLimitHz = 125;

    struct Sample {
        double wet;
        double period;
        double correction;
        bool controlTick;
        bool explicitTracking;
        bool phasePreview;
        bool lowHarmonic;
        bool upperAdmitted;
        bool preservePhasePreview;
        bool cleanPhasePreview;
        double requestPeriod;
    };

    explicit MappedPitchVoice(ReplayRate rate,
                              LowGrainClock lowGrainClock = LowGrainClock::detector,
                              bool nativePhysicalClock = false) noexcept
        : clock_(rate, nativePhysicalClock), detector_(clock_.detectorDelay(), rate,
                                 lowGrainClock == LowGrainClock::wetReference &&
                                 clock_.advance() == clock_.referenceAdvance()), overlap_(rate, nativePhysicalClock),
          positiveDetector_(clock_.detectorDelay(), rate), negativeDetector_(clock_.detectorDelay(), rate),
          lowGrainClock_(lowGrainClock),
          logReference_(std::log(double(int(clock_.sampleRate)) * 0.03636363636363636)) {
        for (int frame = 0; frame < clock_.advance(); ++frame) {
            detector_.tick(0);
            if (usesUpperAgreement()) {
                positiveDetector_.tick(0);
                negativeDetector_.tick(0);
            }
        }
        setParameters(90, 90);
    }

    void setParameters(float speed, float tolerance,
                       mitfx::ToleranceRevision revision=mitfx::ToleranceRevision::detectValueChange,
                       mitfx::ParameterRevision speedRevision=mitfx::ParameterRevision::detectValueChange) noexcept {
        const auto parameters = mitfx::TapeWarble2::sanitize({true, speed, tolerance, 100});
        const bool reseed = revision == mitfx::ToleranceRevision::toggle ||
            (revision == mitfx::ToleranceRevision::detectValueChange && parameters.tolerance != tolerance_);
        const bool restart = speedRevision == mitfx::ParameterRevision::toggle ||
            (speedRevision == mitfx::ParameterRevision::detectValueChange && speed_ != parameters.speed &&
             (parameters.speed == 0 || parameters.speed == 100));
        applyDeferredParameters(parameters.speed, parameters.tolerance, reseed,
                                revision == mitfx::ToleranceRevision::toggle, restart);
    }

    // Revisions have independent XOR clocks; a coalesced final value cannot
    // recreate their parity by ordinary value-change detection.
    void applyDeferredParameters(float speed, float tolerance, bool reseed,
                                 bool explicitPending, bool restart) noexcept {
        const auto r = reseed ? mitfx::ToleranceRevision::toggle : mitfx::ToleranceRevision::unchanged;
        const auto s = restart ? mitfx::ParameterRevision::toggle : mitfx::ParameterRevision::unchanged;
        controller_.setParameters(speed, tolerance, r, s);
        positive_.controller.setParameters(speed, tolerance, r, s);
        negative_.controller.setParameters(speed, tolerance, r, s);
        highTolerance_ = tolerance >= 90;
        tolerance_ = tolerance;
        if (explicitPending) pendingTolerance_ = !pendingTolerance_;
        if (restart) restartHold_ = !restartHold_;
        speed_ = speed;
        hold_ = speed <= 50 ? 50 : 100 - int(speed);
        settling_ = mitfx::detail::tapeWarbleSettling(speed);
    }

    Sample tick(double input) noexcept {
        return tick(input, input);
    }

    Sample tick(double input, double conditionedInput, double fundamental = 0, double confidence = 1,
                double legacyTrackedCents = 0) noexcept {
        if (usesUpperAgreement())
            observeUpperPeriods(input);
        const double trustedFundamental = confidence >= .95 ? fundamental : 0;
        const auto publication = detector_.tick(conditionedInput);
        bool quietPhaseCue = false;
        if (publication.refreshed) {
            if ((publication.word & 1u) != 0) {
                quietPublications_ = std::min(2, quietPublications_ + 1);
            } else {
                quietPhaseCue = quietPublications_ >= 2;
                quietPublications_ = 0;
            }
        }
        if (publication.refreshed) {
            const bool wasValid = period_ > 0;
            period_ = publication.period;
            provisionalPeriod_ = publication.provisionalPeriod;
            cents_ = period_ > 0 ? periodCents(period_) : 7200;
            requestPeriod_ = std::pow(2.0, (cents_ - 2100) * (-1.0 / 1200)) * clock_.sampleRate * (1.0 / 27.5);
            if (!wasValid && period_ > 0) {
                phase_ = 1;
                voicedFrames_ = 0;
                // A low signal can first publish an overtone. Use the
                // independent fundamental only to select the wet timeline.
                lowHarmonic_ = isLowHarmonic(period_, trustedFundamental);
                upperNote_ = chromaticNote(cents_);
                upperWait_ = usesUpperAgreement() && highTolerance_ && !explicitTracking_ &&
                    !lowHarmonic_ && period_ < clock_.sampleRate / lowRegisterLimitHz ? clock_.validityFade() : 0;
                upperMidpoint_ = upperWait_ > 0 && isUpperMidpoint(fundamental, confidence);
                upperSplit_ = false;
                upperAgreementTicks_ = 0;
                const bool causalLowAcquisition =
                    clock_.advance() != clock_.referenceAdvance() &&
                    lowGrainClock_ == LowGrainClock::wetReference &&
                    (period_ >= clock_.sampleRate / lowRegisterLimitHz || lowHarmonic_);
                startupPhaseEnd_ = causalLowAcquisition ? hold_ * clock_.sampleRate / 1000 : 0;
            } else if (wasValid && period_ <= 0) {
                controller_.tick(0, false);
                age_ = 0;
                correction_ = smoothedCorrection_ = 0;
                restartHold_ = false;
                lowHarmonic_ = false;
                upperWait_ = 0;
                upperSplit_ = false;
            }
        }

        const bool valid = period_ > 0;
        const bool controlTick = valid && phase_ >= 1;
        if (controlTick) {
            explicitTracking_ = explicitTracking_ || pendingTolerance_;
            pendingTolerance_ = false;
            phase_ -= 1;
            control();
        }
        if (valid)
            phase_ += 1000.0 / clock_.sampleRate;
        // The wet timeline for a low acquisition also applies with fixed
        // controls. PeriodOverlap holds the selected tap through the release.
        const bool alignLowGrains = lowGrainClock_ == LowGrainClock::wetReference;
        const bool lowGrainAlignment = alignLowGrains &&
            (period_ >= clock_.sampleRate / lowRegisterLimitHz || lowHarmonic_);
        // An overtone preview only brings in the unshifted phase. With no
        // startup hold, wait for validity before choosing that timeline.
        const bool phasePreview = !valid && (provisionalPeriod_ >= clock_.sampleRate / lowRegisterLimitHz ||
            (hold_ > 0 && isLowHarmonic(provisionalPeriod_, trustedFundamental)));
        const auto upperRoute = confirmUpperRoute(controlTick, trustedFundamental, legacyTrackedCents);
        const bool upperAdmitted = upperRoute != UpperRoute::none;
        // At 44.1 and 48 kHz the hidden overlap already uses the aligned tap.
        const bool needsGrainRestart = upperRoute == UpperRoute::acquisition &&
            clock_.advance() != clock_.referenceAdvance();
        const auto shifter = overlap_.tick(conditionedInput, {requestPeriod_, correction_, valid,
                                                   explicitTracking_ || lowGrainAlignment || upperAdmitted,
                                                   alignLowGrains && phasePreview,
                                                   needsGrainRestart,
                                                   upperRoute == UpperRoute::relock});
        double wet = shifter.phaseMatchedWet();
        if (startupPhaseEnd_ > 0) {
            // The causal detector qualifies the note later than the native
            // wet timeline. Keep the aligned phase through the unshifted
            // startup interval while the overlap scheduler runs underneath.
            // A live Speed write can shorten this interval, never reopen it.
            startupPhaseEnd_ = std::min(startupPhaseEnd_, int(hold_ * clock_.sampleRate / 1000));
            if (!valid || correction_ != 0 || voicedFrames_ >= startupPhaseEnd_)
                startupPhaseEnd_ = 0;
            else {
                const double weight = std::min(1.0, double(startupPhaseEnd_ - voicedFrames_) / clock_.validityFade());
                wet += weight * (shifter.grainPhaseInput - wet);
                ++voicedFrames_;
            }
        }
        // A clean phase cue selects the unshifted tap, not a candidate pitch.
        // Later provisional pitches cannot contradict that phase. Stop at
        // validity; the live unshifted tap follows silence without retaining pitch.
        const bool preservePhasePreview = !valid;
        return {wet, period_, correction_, controlTick, explicitTracking_, phasePreview, lowHarmonic_, upperAdmitted,
                preservePhasePreview, publication.cleanPhasePreview ||
                    (!valid && (quietPhaseCue || quietPublications_ >= 2) &&
                     clock_.advance() == clock_.referenceAdvance()), requestPeriod_};
    }

private:
    enum class UpperRoute { none, acquisition, relock };

    struct ConditionedTrack {
        double firstPeriod{}, currentPeriod{}, cents{}, phase{};
        int firstAge{};
        mitfx::TapeWarble2Controller controller;
    };

    bool usesUpperAgreement() const noexcept {
        return lowGrainClock_ == LowGrainClock::wetReference;
    }

    double periodCents(double period) const noexcept {
        return 2100 + (logReference_ - std::log(period)) * (1200 / std::log(2.0));
    }

    static int chromaticNote(double cents) noexcept {
        return int(std::floor(cents * .01 + .5));
    }

    void observeUpperPeriods(double input) noexcept {
        // Follow one lane's stride in the measured conditioning sequence.
        // Both polarities see the same phase, so inversion swaps their votes.
        dither_ = 214013u * dither_ + 2531011u;
        const double noise = (int((dither_ >> 16) & 32767) - 16384) * 1e-16;
        dither_ = 214013u * dither_ + 2531011u;
        observeConditionedTrack(positive_, positiveDetector_.tick(input + noise));
        observeConditionedTrack(negative_, negativeDetector_.tick(-input + noise));
    }

    void observeConditionedTrack(ConditionedTrack& track, PeriodDetector::Publication publication) noexcept {
        if (track.firstAge <= 2 * clock_.validityFade())
            ++track.firstAge;
        if (publication.refreshed) {
            const bool wasValid = track.currentPeriod > 0;
            track.currentPeriod = publication.period;
            if (track.currentPeriod > 0) {
                track.cents = periodCents(track.currentPeriod);
                if (!wasValid) {
                    track.firstPeriod = track.currentPeriod;
                    track.firstAge = 0;
                    track.phase = 1;
                }
            } else if (wasValid) {
                track.firstPeriod = 0;
                track.controller.tick(0, false);
            }
        }
        if (track.currentPeriod > 0) {
            if (track.phase >= 1) {
                track.phase -= 1;
                track.controller.tick(track.cents, true);
            }
            track.phase += 1000.0 / clock_.sampleRate;
        }
    }

    bool isUpperMidpoint(double fundamental, double confidence) const noexcept {
        const double maxPeriod = clock_.sampleRate / lowRegisterLimitHz;
        if (!(confidence >= .90) || !(fundamental > lowRegisterLimitHz) || !std::isfinite(fundamental) ||
            provisionalPeriod_ <= 0 || provisionalPeriod_ >= maxPeriod)
            return false;

        // The publication includes the onset history that can seed an
        // adjacent note. Check that the newest candidate represents the
        // same pitch as the independent detector before waiting for a vote.
        const double provisional = periodCents(provisionalPeriod_);
        const double independent = 6900 + 1200 * std::log2(fundamental / 440);
        const int independentNote = chromaticNote(independent);
        // The aligned rates can corroborate the newest period in cents even
        // when the two estimates round to opposite sides of the midpoint.
        const bool aligned = clock_.advance() == clock_.referenceAdvance();
        // The independent onset estimate can lag the native candidate by
        // more than 15 cents. Keep its aligned-rate acquisition tolerance
        // distinct from the established-period and 96 kHz agreement gates.
        const double acquisitionAgreement = aligned ? 20 : 15;
        return std::abs(independentNote - upperNote_) == 1 &&
            // An aligned acquisition must actually be near that boundary.
            // Agreement on an onset-biased target alone does not qualify
            // a later vibrato crossing for the mapped route.
            (!aligned || std::abs(independent - 50 * (independentNote + upperNote_)) < acquisitionAgreement) &&
            std::abs(provisional - cents_) < 100 &&
            (aligned || chromaticNote(provisional) == independentNote) &&
            std::abs(provisional - independent) < acquisitionAgreement;
    }

    UpperRoute confirmUpperRoute(bool controlTick, double fundamental, double legacyTrackedCents) noexcept {
        if (upperWait_ == 0 && !upperSplit_)
            return UpperRoute::none;
        if (!highTolerance_ || explicitTracking_ || period_ >= clock_.sampleRate / lowRegisterLimitHz) {
            upperWait_ = 0;
            upperSplit_ = false;
            return UpperRoute::none;
        }
        const int note = chromaticNote(controller_.trackedCents());
        if (upperWait_ > 0) {
            --upperWait_;
            const int maxAge = 2 * clock_.validityFade();
            if (positive_.firstPeriod <= 0 || negative_.firstPeriod <= 0 ||
                positive_.firstAge > maxAge || negative_.firstAge > maxAge)
                return UpperRoute::none;
            upperWait_ = 0;
            const int positive = chromaticNote(periodCents(positive_.firstPeriod));
            const int negative = chromaticNote(periodCents(negative_.firstPeriod));
            if (positive == upperNote_ && negative == upperNote_ && upperMidpoint_ && note == upperNote_)
                return UpperRoute::acquisition;
            upperSplit_ = std::max({upperNote_, positive, negative}) -
                std::min({upperNote_, positive, negative}) >= 2;
        }

        if (!upperSplit_)
            return UpperRoute::none;
        if (positive_.currentPeriod <= 0 || negative_.currentPeriod <= 0) {
            upperSplit_ = false;
            return UpperRoute::none;
        }
        if (!controlTick)
            return UpperRoute::none;

        // A wide onset disagreement can resolve when the trackers relock.
        // Require the same new target and coherent periods before joining it.
        const bool coherent = note != upperNote_ && note != chromaticNote(legacyTrackedCents) &&
            note == chromaticNote(positive_.controller.trackedCents()) &&
            note == chromaticNote(negative_.controller.trackedCents()) &&
            std::abs(positive_.cents - cents_) < 15 && std::abs(negative_.cents - cents_) < 15 &&
            fundamental > lowRegisterLimitHz &&
            std::abs(6900 + 1200 * std::log2(fundamental / 440) - cents_) < 20;
        if (!coherent) {
            upperAgreementTicks_ = 0;
        } else if (note == upperAgreementNote_) {
            ++upperAgreementTicks_;
        } else {
            upperAgreementNote_ = note;
            upperAgreementTicks_ = 1;
        }
        if (upperAgreementTicks_ < 3)
            return UpperRoute::none;
        upperSplit_ = false;
        return UpperRoute::relock;
    }

    bool isLowHarmonic(double period, double fundamental) const noexcept {
        return clock_.sampleRate == 96000 && fundamental > 0 && fundamental <= lowRegisterLimitHz &&
            period > 0 && period < clock_.sampleRate / lowRegisterLimitHz &&
            2 * fundamental * period <= clock_.sampleRate;
    }

    void control() noexcept {
        controller_.tick(cents_, true);
        if (restartHold_) {
            age_ = 0;
            restartHold_ = false;
        }
        if (age_ < hold_) {
            ++age_;
            correction_ = 0;
            return;
        }
        // Native default configured chromatic range: MIDI 32 through 83.
        const double targetCents = std::clamp(100 * std::floor(controller_.trackedCents() * 0.01 + 0.5), 3200.0, 8300.0);
        const double target = targetCents - cents_;
        if (speed_ == 100) {
            correction_ = target;
            return;
        }
        if (speed_ == 0 || target == 0)
            smoothedCorrection_ = 0;
        else {
            const double filtered = smoothedCorrection_ + settling_ * (target - smoothedCorrection_);
            smoothedCorrection_ = target > 0 ? std::min(target, filtered) : std::max(target, filtered);
        }
        correction_ = smoothedCorrection_;
    }

    BlueClock clock_;
    PeriodDetector detector_;
    PeriodOverlap overlap_;
    PeriodDetector positiveDetector_, negativeDetector_;
    ConditionedTrack positive_, negative_;
    mitfx::TapeWarble2Controller controller_;
    LowGrainClock lowGrainClock_;
    double logReference_, speed_{-1}, settling_{}, correction_{}, phase_{};
    double period_{-1}, cents_{7200}, requestPeriod_{};
    double smoothedCorrection_{};
    int hold_{}, age_{}, provisionalPeriod_{};
    int quietPublications_{};
    int voicedFrames_{}, startupPhaseEnd_{};
    int upperNote_{}, upperWait_{}, upperAgreementNote_{}, upperAgreementTicks_{};
    std::uint32_t dither_{1};
    bool highTolerance_{}, upperMidpoint_{}, upperSplit_{};
    bool lowHarmonic_{};
    bool restartHold_{}, pendingTolerance_{}, explicitTracking_{};
    float tolerance_{90};

};

} // namespace qnd::blue_candidate
