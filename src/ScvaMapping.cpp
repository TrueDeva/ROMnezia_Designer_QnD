#include "ScvaMapping.h"
// Parameter equations adapted from TabulaSonora-spec / scvx_engine.py at
// 5aa97108c5ca8992a1b52e7186f28a0c7c691fd8, Copyright (c) 2026 Kevin López
// Brante, BSD-3-Clause. That specification pins the same SCCore.dll SHA used
// here; the offline melodic timing helper accepts source-derived per-stage
// part-rate biases, while generated playback currently supplies neutral ones.
// See docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt and docs/fidelity-audit.
// Runtime filter topology/cadence remains the QnD alpha renderer; these
// source-native tables and target equations do not establish audio parity.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>
namespace qnd {
namespace {
constexpr std::array<unsigned, 8> mutedTrumpetRoot91WheelPoints{{
    0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
constexpr std::array<double, 8> mutedTrumpetRoot91CorrectionPointsCents{{
    0.0, -0.029483520, 0.031288383, 0.101121419, 0.166038290,
    0.315534815, 0.473809361, 0.500396929}};

double mutedTrumpetRoot91CorrectionCents(const unsigned wheel) noexcept {
    for (std::size_t index = 1U;
         index < mutedTrumpetRoot91WheelPoints.size(); ++index) {
        if (wheel <= mutedTrumpetRoot91WheelPoints[index]) {
            const auto span = static_cast<double>(
                mutedTrumpetRoot91WheelPoints[index] -
                mutedTrumpetRoot91WheelPoints[index - 1U]);
            const auto fraction =
                (static_cast<double>(wheel) -
                 mutedTrumpetRoot91WheelPoints[index - 1U]) / span;
            return mutedTrumpetRoot91CorrectionPointsCents[index - 1U] +
                fraction * (mutedTrumpetRoot91CorrectionPointsCents[index] -
                            mutedTrumpetRoot91CorrectionPointsCents[index - 1U]);
        }
    }
    return mutedTrumpetRoot91CorrectionPointsCents.back();
}

constexpr std::array<unsigned, 13> mutedTrumpetRoot87Note111WheelPoints{{
    0U, 8U, 16U, 24U, 32U, 64U, 96U, 104U, 112U, 120U, 124U, 126U, 127U}};
constexpr std::array<double, 13> mutedTrumpetRoot87Note111CorrectionPointsCents{{
    0.0, -0.033085, 0.028231, 0.093260, 0.154591, 0.315490,
    0.472819, 0.427871, 0.746446, 1.294776, 1.427771, 1.366363,
    1.300222}};

double mutedTrumpetRoot87Note111CorrectionCents(const unsigned wheel) noexcept {
    for (std::size_t index = 1U;
         index < mutedTrumpetRoot87Note111WheelPoints.size(); ++index) {
        if (wheel <= mutedTrumpetRoot87Note111WheelPoints[index]) {
            const auto span = static_cast<double>(
                mutedTrumpetRoot87Note111WheelPoints[index] -
                mutedTrumpetRoot87Note111WheelPoints[index - 1U]);
            const auto fraction =
                (static_cast<double>(wheel) -
                 mutedTrumpetRoot87Note111WheelPoints[index - 1U]) / span;
            return mutedTrumpetRoot87Note111CorrectionPointsCents[index - 1U] +
                fraction * (mutedTrumpetRoot87Note111CorrectionPointsCents[index] -
                            mutedTrumpetRoot87Note111CorrectionPointsCents[index - 1U]);
        }
    }
    return mutedTrumpetRoot87Note111CorrectionPointsCents.back();
}
} // namespace

double scvaCc1PitchModulationSemitones(
    const std::uint8_t modulation, const double phaseRadians,
    const bool sampleRootKey, const std::uint16_t toneIndex,
    const std::uint8_t sampleWaveRootKey,
    const std::uint8_t midiNote) noexcept {
    if (!std::isfinite(phaseRadians)) return 0.0;
    constexpr double commonPeakSemitonesAt127 = 0.461;
    // SCCore 1.1.6 paired captures for Honkytonk Piano (tone 20, notes
    // 89/90) place its non-root response near 0.45 semitones at CC1=127;
    // keep the independently measured JP8/MutedTrumpet profiles unchanged.
    // SC-88Pro map 3/bank 2/program 102 (tone 948) is a two-partial,
    // 13.9008 Hz case. Its note-72 source/product wheel sweep shows the shared
    // peak overstated the paired response by 0.95-4.15 cents; this tone-only
    // coefficient matches that measured layered output. Other notes, velocity
    // zones and sample roots on tone 948 remain less completely qualified.
    const double peakSemitonesAt127 = toneIndex == 20U ? 0.450 :
        toneIndex == 948U ? 0.414 : commonPeakSemitonesAt127;
    const auto wheel = std::min<unsigned>(modulation, 127U);
    if (wheel == 0U) return 0.0;
    if (!sampleRootKey && toneIndex == 551U &&
        sampleWaveRootKey == 87U && midiNote >= 112U) {
        // SCCore endpoint captures at notes 112/127 are byte-identical for
        // CC1=0 versus 127 at the sampled velocities. Apply the bounded
        // upper-zone suppression; intermediate keys were not all captured.
        return 0.0;
    }
    auto peakSemitones =
        peakSemitonesAt127 * static_cast<double>(wheel) / 127.0;
    double phaseCorrectionRadians = 0.0;
    if (sampleRootKey) {
        double correctionCents = 0.0;
        if (toneIndex == 0U) {
            // Bounded SCCore fit for Acoustic Piano sample roots. Do not
            // generalize this correction to other tones.
            correctionCents = 2.8 * std::clamp(
                (static_cast<double>(wheel) - 8.0) / 24.0, 0.0, 1.0);
        } else if (toneIndex == 20U && sampleWaveRootKey == 89U) {
            // Honkytonk's measured note-89 root separates from its note-90
            // transposed neighbor by about 2.3 cents at CC1=64/127. Gate the
            // smaller lift to the observed root-89 waveform only.
            correctionCents = 2.3 * std::clamp(
                (static_cast<double>(wheel) - 8.0) / 24.0, 0.0, 1.0);
        } else if (toneIndex == 55U && sampleWaveRootKey == 61U) {
            // JP8 Clav. 1's exact SCCore root-61 capture is up to 3.16 cents
            // deeper than the native renderer. Note 60 selects this same
            // sample zone as a transposed key and retains the shared curve.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.08217, 0.00327, 0.40467, 1.60897, 2.78880,
                3.07586, 3.16118}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 55U && sampleWaveRootKey == 70U) {
            // JP8 Clav. 1 root 70 needs a separate high-wheel lift: the
            // same-zone transposed note 72 stays within 0.34 cents of source.
            // Endpoint repeats were byte-identical; phase remains within
            // 0.006 radians, so only the measured depth curve is transferred.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.07176, 0.02816, 0.05119, 0.82286, 2.67089,
                3.00116, 3.04397}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 55U && sampleWaveRootKey == 76U) {
            // Exact root 76 is up to 2.93 cents deeper and has a small,
            // wheel-dependent phase offset. Note 78 selects this descriptor
            // as a transposed key and retains the common profile. Repeated
            // source/product captures at 0/48/56/127 were byte-identical.
            constexpr std::array<unsigned, 16> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 40U, 48U, 56U, 64U, 96U, 104U,
                112U, 120U, 124U, 126U, 127U}};
            constexpr std::array<double, 16> correctionPointsCents{{
                0.0, -0.04425, 0.01945, 0.05453, 0.12338, 0.08639,
                0.16013, 0.99957, 1.70024, 2.41309, 2.45359, 2.66028,
                2.84188, 2.92493, 2.92527, 2.86012}};
            constexpr std::array<double, 16> phaseCorrectionPointsRadians{{
                0.0, 0.003531, -0.000752, 0.006037, 0.002494, 0.004058,
                0.004593, 0.004721, 0.006635, 0.005670, 0.007607,
                0.009068, 0.010484, 0.011031, 0.011193, 0.010969}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    phaseCorrectionRadians =
                        phaseCorrectionPointsRadians[index - 1U] +
                        fraction * (phaseCorrectionPointsRadians[index] -
                                    phaseCorrectionPointsRadians[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 55U && sampleWaveRootKey == 82U) {
            // The exact root-82 response separates mainly above CC1=96, while
            // same-zone transposed note 84 remains within 0.43 cents. Matched
            // source captures are stable across velocities 32/100/127; keep
            // this empirical depth transfer on the selected root only.
            constexpr std::array<unsigned, 13> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 104U, 112U, 120U,
                124U, 126U, 127U}};
            constexpr std::array<double, 13> correctionPointsCents{{
                0.0, -0.05641, 0.02318, 0.06851, 0.11864, 0.22937,
                0.34286, 0.77190, 1.53507, 1.89695, 2.01139, 2.00570,
                1.99120}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 551U && sampleWaveRootKey == 64U) {
            // SCCore root-64 captures are about 1.2 cents deeper than the
            // baseline at CC1=64/127; same-zone note 63 stays on baseline.
            // Use this tone/root-only empirical transfer, not a global lift.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.684967, 0.874248, 0.983703, 1.047872, 1.203421,
                1.304793, 1.226934}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 551U && sampleWaveRootKey == 67U) {
            // Root 67 repeats the root-only deficit (up to 3.06 cents); its
            // same-zone transposed note 66 remains within 0.34 cents.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.010062, 0.501322, 1.237259, 1.899693, 2.872481,
                3.063281, 2.970426}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 551U && sampleWaveRootKey == 73U) {
            // SCCore 1.1.6 note-73 root captures show a distinct CC1 depth
            // curve from transposed note 72, which selects the same root-73
            // wave. Fit only this selected root; the note-72 negative control
            // retains the baseline curve. Three source velocities agree at
            // CC1=64/127; the full wheel curve is measured at velocity 100.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.035737, 0.543235, 1.303852, 2.064985, 2.927318,
                2.967864, 2.748487}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 551U && sampleWaveRootKey == 91U) {
            // The selected root (note 91) and the top of its mapped zone
            // (note 96) were measured across the complete wheel. Their
            // source-minus-product correction curves agree within 0.019c;
            // notes 92-95 independently agree at CC1=127. Apply the shared
            // sub-cent profile to this exact root-91 zone only.
            correctionCents = mutedTrumpetRoot91CorrectionCents(wheel);
        } else if (toneIndex == 551U) {
            // Exact SCCore/product paired captures identify additional
            // MutedTrumpet root-only transfers. The five profiles below were
            // measured at velocity 100 across the full wheel and checked at
            // velocities 32/127 for CC1 64/127. Neighboring transposed notes
            // retain the shared curve; unmeasured roots receive no correction.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<std::uint8_t, 5> rootKeys{{
                58U, 76U, 79U, 82U, 84U}};
            constexpr std::array<std::array<double, 8>, 5> correctionsCents{{
                {{0.0, -0.029225, 0.032726, 0.102671, 0.166371,
                  2.443978, 3.045910, 3.189689}},
                {{0.0, -0.031604, 0.026030, 0.089536, 0.155452,
                  2.328252, 2.915282, 2.981224}},
                {{0.0, -0.029134, 0.030386, 0.188205, 1.056094,
                  2.897521, 3.202425, 3.188725}},
                {{0.0, -0.025952, 0.031072, 0.106192, 0.659301,
                  2.713883, 3.116744, 3.164692}},
                {{0.0, -0.031039, 0.046176, 0.102090, 0.184429,
                  0.314328, 2.299541, 2.801349}},
            }};
            for (std::size_t profile = 0U; profile < rootKeys.size(); ++profile) {
                if (sampleWaveRootKey != rootKeys[profile]) continue;
                for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                    if (wheel <= wheelPoints[index]) {
                        const auto span = static_cast<double>(
                            wheelPoints[index] - wheelPoints[index - 1U]);
                        const auto fraction =
                            (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                            span;
                        correctionCents = correctionsCents[profile][index - 1U] +
                            fraction * (correctionsCents[profile][index] -
                                        correctionsCents[profile][index - 1U]);
                        break;
                    }
                }
                break;
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 38U) {
            // Measured transfer for the lowest Harpsichord sample-root zone.
            // All knots retain paired source/product residuals; only the
            // actual selected root key receives this profile.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.966329, 2.420173, 2.822174, 2.998368, 3.232776,
                3.429750, 3.431418}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 43U) {
            // Independent measured transfer for the narrow lower-middle
            // Harpsichord zone. Low-wheel source fits are noisy; preserve
            // those residuals without asserting a sharp onset threshold.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.717709, 2.116738, 2.549649, 2.698439, 2.947612,
                3.185333, 3.281822}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 49U) {
            // Independent empirical transfer for the low Harpsichord zone.
            // Root 49 separates from transposed notes starting at CC1=24;
            // keep the correction tied to the exact selected PCM root.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.043441, 0.035252, 0.356457, 1.573959, 2.930292,
                3.260751, 3.322025}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 60U) {
            // Empirical correction for the Harpsichord tone-39 wave-root
            // descriptor selected at MIDI note 60. Root 67 has its own
            // separately measured curve; other roots remain unqualified.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.0, 0.020, 0.096, 0.288, 2.685, 3.120, 3.224}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 67U) {
            // Independent empirical transfer for tone-39 descriptor root 67.
            // This differs materially from root 60 at CC1 >= 32; keep each
            // selected sample-root response separately gated.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.0, 0.025291, 0.089938, 1.003264, 2.829137,
                3.156826, 3.140495}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 73U) {
            // Independent empirical transfer for tone-39 descriptor root 73.
            // Keep the adjacent-zone correction gated to this exact sample root.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, 0.0, 0.012478, 0.074964, 0.334389, 2.687000,
                3.143000, 3.249000}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 81U) {
            // Independent empirical transfer for tone-39 descriptor root 81.
            // Neighboring notes 80/82 remain on the baseline profile.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.031727686, 0.021306400, 0.749067603, 2.007947573,
                2.983390, 3.265680, 3.339220}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 87U) {
            // Independent empirical transfer for tone-39 descriptor root 87.
            // Its response separates from transposed notes above CC1=32; keep
            // this correction gated to the measured root note only.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.042677865, 0.036102709, 0.088489518, 0.171314500,
                2.635133909, 3.113681140, 3.181302624}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 94U) {
            // Independent empirical transfer for tone-39 descriptor root 94.
            // The measured root separates at CC1=32; neighboring transposed
            // notes remain on the common profile.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.045578980, 0.029393386, 0.087609411, 0.550095328,
                2.764506756, 3.172230065, 3.246893479}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 101U) {
            // Independent empirical transfer for tone-39 descriptor root 101.
            // The clear root-specific lift appears at CC1>=64; retain separate
            // measured knots and do not apply it to transposed zone notes.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.035794169, 0.029069434, 0.080734197, 0.183658451,
                2.635255883, 3.109042141, 3.233753936}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 39U && sampleWaveRootKey == 108U) {
            // Independent empirical transfer for tone-39 descriptor root 108.
            // The source separates at CC1=96/127; adjacent notes 107/109 stay
            // on the common profile. Keep this late-zone lift root-gated.
            constexpr std::array<unsigned, 8> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
            constexpr std::array<double, 8> correctionPointsCents{{
                0.0, -0.032909171, 0.018252386, 0.076697817,
                0.146292574, 0.289875751, 2.182849188, 2.713665220}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        } else if (toneIndex == 139U) {
            // Empirical correction points for Church Org.1 tone 139 at its
            // selected root (CC1 0/8/16/24/32/40/48/56/64/96/127).
            // This is a bounded software-reference interpolation, not a
            // recovered native law or hardware-parity claim.
            constexpr std::array<unsigned, 11> wheelPoints{{
                0U, 8U, 16U, 24U, 32U, 40U, 48U, 56U, 64U, 96U, 127U}};
            constexpr std::array<double, 11> correctionPointsCents{{
                0.0, 0.0, 0.0281066215, 0.3355132109, 1.5431107965,
                2.1988652794, 2.5395279985, 2.7835217386, 2.8928300916,
                3.2007959990, 3.3286127856}};
            for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
                if (wheel <= wheelPoints[index]) {
                    const auto span = static_cast<double>(
                        wheelPoints[index] - wheelPoints[index - 1U]);
                    const auto fraction =
                        (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                        span;
                    correctionCents = correctionPointsCents[index - 1U] +
                        fraction * (correctionPointsCents[index] -
                                    correctionPointsCents[index - 1U]);
                    break;
                }
            }
        }
        peakSemitones += correctionCents / 100.0;
    }
    if (!sampleRootKey && toneIndex == 551U &&
        sampleWaveRootKey == 91U && midiNote == 90U) {
        // SCCore captures separate the transposed lower edge (note 90) from
        // notes 88-89 and 91-96, although all resolve to wave root 91.
        // Keep this exact note/wave transfer independent of the sample-root
        // profiles above; source-minus-product corrections at the measured
        // CC1 grid are -0.024633/0.033030/0.101868/0.165169/0.310432/
        // 0.467002/1.025890 cents for velocity 100.
        constexpr std::array<unsigned, 8> wheelPoints{{
            0U, 8U, 16U, 24U, 32U, 64U, 96U, 127U}};
        constexpr std::array<double, 8> correctionPointsCents{{
            0.0, -0.024633276, 0.033030471, 0.101868003, 0.165169008,
            0.310431959, 0.467001909, 1.025890450}};
        for (std::size_t index = 1U; index < wheelPoints.size(); ++index) {
            if (wheel <= wheelPoints[index]) {
                const auto span = static_cast<double>(
                    wheelPoints[index] - wheelPoints[index - 1U]);
                const auto fraction =
                    (static_cast<double>(wheel) - wheelPoints[index - 1U]) /
                    span;
                const auto correctionCents =
                    correctionPointsCents[index - 1U] +
                    fraction * (correctionPointsCents[index] -
                                correctionPointsCents[index - 1U]);
                peakSemitones += correctionCents / 100.0;
                break;
            }
        }
    } else if (!sampleRootKey && toneIndex == 551U &&
               sampleWaveRootKey == 91U &&
               ((midiNote >= 88U && midiNote <= 89U) ||
                (midiNote >= 92U && midiNote <= 96U))) {
        peakSemitones += mutedTrumpetRoot91CorrectionCents(wheel) / 100.0;
    } else if (!sampleRootKey && toneIndex == 551U &&
               sampleWaveRootKey == 87U && midiNote == 111U) {
        // Note 111 remains CC1-active, but its paired source/product depth
        // residual is distinct and non-monotonic above CC1=96. Preserve the
        // measured knots and interpolate only between adjacent observations.
        peakSemitones +=
            mutedTrumpetRoot87Note111CorrectionCents(wheel) / 100.0;
    }
    return peakSemitones * std::sin(phaseRadians + phaseCorrectionRadians);
}

double scvaCc1Lfo1RateHz(
    const ScvaFilterTables& tables,
    const std::uint16_t toneCommonRateIndex) noexcept {
    if (!tables.lfoRatesPresent) return 0.0;
    const auto row = std::min<std::size_t>(toneCommonRateIndex, 127U);
    const auto increment = tables.lfoRates[row];
    if (increment == 0U) return 0.0;
    // SCCore applies this phase increment at the measured 100 Hz control
    // cadence: increment * 100 / 2^16 cycles per second.
    return static_cast<double>(increment) * 100.0 / 65536.0;
}

double scvaCc1PhaseEpochOffsetFrames(
    const double sampleRate, const std::uint64_t sampleClock) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate < 100.0) return 0.0;

    // Preserve the measured 480/360-frame rule at 48 kHz. At other rates,
    // scale by the 100 Hz control cadence without accumulating integer-frame
    // drift at rates whose control period is fractional (for example 22.05 kHz).
    const auto periodFrames = sampleRate / 100.0;
    const auto epochFrame = std::fmod(static_cast<double>(sampleClock),
                                      periodFrames);
    const auto wrapFrame = 0.75 * periodFrames;
    return epochFrame >= wrapFrame ? epochFrame - periodFrames : epochFrame;
}

std::uint64_t scvaCc1ControlTickIndex(
    const double sampleRate, const std::uint64_t noteAgeFrames) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate < 100.0) return 0U;

    const auto ticks = static_cast<long double>(noteAgeFrames) * 100.0L /
        static_cast<long double>(sampleRate);
    if (!(ticks > 0.0L)) return 0U;
    const auto maximum = static_cast<long double>(
        std::numeric_limits<std::uint64_t>::max());
    if (ticks >= maximum) return std::numeric_limits<std::uint64_t>::max();
    return static_cast<std::uint64_t>(ticks);
}

// Established v0.4.26 playback reader. Parked native-candidate tables and
// their qualification guards remain exclusive to read() below.
ScvaFilterTables ScvaFilterTables::readAccepted(std::span<const std::byte> b) {
    if(b.size()!=27347456)throw std::runtime_error("SCVA filter image rejected");
    auto byte=[&](size_t p){if(p>=b.size())throw std::runtime_error("SCVA table bounds");return std::to_integer<uint32_t>(b[p]);};
    auto word=[&](size_t p){return byte(p)|(byte(p+1)<<8);};
    auto dword=[&](size_t p){return word(p)|(word(p+2)<<16);};
    const size_t pe=dword(0x3c),sections=pe+24+word(pe+20);
    auto offset=[&](size_t rva)->size_t {
        for(size_t i=0;i<word(pe+6);++i){size_t s=sections+i*40,va=dword(s+12),n=dword(s+16);
            if(rva>=va&&rva-va<n)return dword(s+20)+rva-va;}
        throw std::runtime_error("SCVA table RVA rejected");
    };
    auto load=[&](auto& a,size_t rva,int width,bool sign=false){size_t p=offset(rva);
        for(size_t i=0;i<a.size();++i){auto v=width==1?byte(p+i):width==2?word(p+i*2):dword(p+i*4);
            a[i]=sign?int(int16_t(v)):int(v);}};
    ScvaFilterTables t;
    load(t.lfoRates,0x19a2790,2);t.lfoRatesPresent=true;
    load(t.keyDepth,0x1a02a20,2,true);load(t.keyRate,0x1a03920,1);
    t.acceptedKeyRate.resize(32768);load(t.acceptedKeyRate,0x1a03920,1);
    auto tva=std::make_shared<ScvaTvaTables>();
    load(tva->rateKey,0x1a023a0,1);load(tva->releaseKey,0x1a020a0,1);
    load(tva->levelKey,0x1a026a0,1);load(tva->velocityCurve,0x19a2b00,1);
    load(tva->shape,0x19a7a90,2);
    load(t.rates,0x19a2900,2);load(t.rateOut,0x19a3060,2);
    load(t.scale,0x19a28e8,1);load(t.shape,0x19a2890,1);
    load(t.depth,0x19a2f00,2);load(t.reso,0x19a2b88,2,true);
    load(t.warp,0x19a83d0,2);load(t.ceiling,0x19a7ed0,2);
    load(t.qLp,0x19a7cd0,2);load(t.qT6,0x19a7fd0,2);
    load(t.exp,0x1986420,4);load(t.types,0x1987b00,4);
    if(t.exp[0]!=131072 || t.exp[256]!=262144 || t.ceiling[64]*4!=245760 || t.rateOut[128]!=256 ||
       t.lfoRates[42]!=2752 || t.lfoRates[43]!=2817 || t.lfoRates[60]!=3932)
        throw std::runtime_error("SCVA filter table identity mismatch");
    if(tva->shape.front()!=0 || tva->shape.back()!=65535 ||
       !std::is_sorted(tva->shape.begin(),tva->shape.end()))
        throw std::runtime_error("SCVA TVA shape table identity mismatch");
    t.tva=std::move(tva);
    return t;
}
void ScvaFilterTables::loadPitchLfoTables(
    const std::span<const std::byte> b, ScvaFilterTables& destination) {
    if(b.size()!=27347456U)throw std::runtime_error("SCVA filter image rejected");
    const auto byte=[&](const std::size_t p) {
        if(p>=b.size())throw std::runtime_error("SCVA LFO table bounds");
        return std::to_integer<std::uint32_t>(b[p]);
    };
    const auto word=[&](const std::size_t p) {
        return byte(p)|(byte(p+1U)<<8U);
    };
    const auto dword=[&](const std::size_t p) {
        return word(p)|(word(p+2U)<<16U);
    };
    const std::size_t pe=dword(0x3cU);
    const std::size_t sections=pe+24U+word(pe+20U);
    const auto offset=[&](const std::size_t rva) {
        for(std::size_t i=0;i<word(pe+6U);++i) {
            const auto s=sections+i*40U;
            const auto va=dword(s+12U),size=dword(s+16U);
            if(rva>=va && rva-va<size)return std::size_t(dword(s+20U))+rva-va;
        }
        throw std::runtime_error("SCVA LFO table RVA rejected");
    };
    const auto load=[&](auto& values,const std::size_t rva,const bool signed16=false) {
        const auto p=offset(rva);
        constexpr auto width=sizeof(typename std::remove_reference_t<decltype(values)>::value_type);
        for(std::size_t i=0;i<values.size();++i) {
            const auto raw=width==1U?byte(p+i):word(p+i*width);
            const auto value=signed16 && raw>=0x8000U?std::int32_t(raw)-0x10000:std::int32_t(raw);
            values[i]=static_cast<typename std::remove_reference_t<decltype(values)>::value_type>(value);
        }
    };
    load(destination.lfoSine,0x19a1740U);
    load(destination.lfoRates,0x19a2790U);
    destination.lfoRatesPresent=true;
    load(destination.lfoPitchDepths,0x19a2690U);
    load(destination.lfoDelays,0x1a2590U);
    load(destination.lfoWaveMap,0x187ae0U);
    load(destination.lfoWavetable,0x1a17f0U,true);
    if(destination.lfoRates[127]!=13107U)
        throw std::runtime_error("SCVA LFO rate identity mismatch");
    if(destination.lfoPitchDepths[6]!=60U)
        throw std::runtime_error("SCVA LFO pitch-depth identity mismatch");
    if(destination.lfoWaveMap[0]!=0U)
        throw std::runtime_error("SCVA LFO waveform-map identity mismatch");
}
int ScvaFilterTables::cutoffUnits(int c,int res) const noexcept {
    c=std::clamp(c,0,32767);res=std::clamp(res,4,127);
    const int h=c>>8,l=c&255;
    return std::min(warp[h]+((warp[h+1]-warp[h])*l>>8),ceiling[res])*4;
}
double ScvaFilterTables::coefficient(int units) const noexcept {
    int x=std::clamp(units,0,0x3ffff),u=(x>>6)&255,fr=x&63;
    int v=(exp[u]*(64-fr)+exp[u+1]*fr)>>6;
    v>>=15-((x>>14)&15);return std::min(32767,v>>3)/16384.;
}

namespace {
std::uint16_t readU16(std::span<const std::uint8_t> bytes,
                      const std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(std::uint16_t(bytes[offset+1U])<<8U);
}

std::int16_t wrapS16(const std::int32_t value) noexcept {
    const auto bits=static_cast<std::uint16_t>(value);
    return bits<0x8000U?static_cast<std::int16_t>(bits):
        static_cast<std::int16_t>(std::int32_t(bits)-0x10000);
}

std::int16_t readS16(std::span<const std::uint8_t> bytes,
                     const std::size_t offset) noexcept {
    return wrapS16(readU16(bytes,offset));
}

std::int32_t arithmeticShiftRight(const std::int32_t value,
                                  const unsigned int bits) noexcept {
    const auto divisor=std::int32_t(1)<<bits;
    auto quotient=value/divisor;
    if(value<0 && value%divisor!=0) --quotient;
    return quotient;
}

bool deterministicWaveform(const std::uint8_t waveform) noexcept {
    return waveform==0U || (waveform>=4U && waveform<=31U);
}

std::int32_t waveformValue(const ScvaFilterTables& tables,
                           const std::uint8_t selector,
                           const std::uint16_t phase) noexcept {
    const std::uint32_t p=phase;
    if(selector==0U) {
        const auto value=std::int32_t(tables.lfoSine[(p>>8U)&0x7fU]);
        return value*(p>0x8000U?-0x80:0x80);
    }
    if(selector==4U) return p<0x8000U?0x7fff:-0x7fff;
    if(selector==5U) return wrapS16(std::int32_t(p)-0x8000);
    if(selector==6U) {
        const auto quadrant=p>>14U;
        if(quadrant==1U) return wrapS16(-std::int32_t(p*2U)-1);
        if(quadrant==3U) return wrapS16(std::int32_t(p*2U)+1);
        return wrapS16((quadrant==2U?-std::int32_t(p):std::int32_t(p))*2);
    }
    if(selector==7U) {
        const auto quadrant=p>>14U;
        if(quadrant==1U) return wrapS16(-std::int32_t(p*2U)-1+0x8001);
        if(quadrant==3U) return wrapS16(std::int32_t(p*2U)-0x7ffe);
        return wrapS16((quadrant==2U?-std::int32_t(p):std::int32_t(p))*2-0x7fff);
    }
    if(selector>=8U && selector<32U) {
        const auto base=std::size_t(selector-8U)*129U;
        const auto index=std::size_t(p>>9U);
        const auto fraction=std::int32_t((p>>1U)&0xffU);
        const auto a=std::int32_t(tables.lfoWavetable[base+index]);
        const auto b=std::int32_t(tables.lfoWavetable[base+index+1U]);
        return wrapS16(arithmeticShiftRight((b-a)*fraction,8U)+a);
    }
    return 0;
}

ScvaPitchLfoConfig finishPitchConfig(const std::uint8_t waveByte,
    const std::uint16_t phaseIncrement,const std::uint16_t delayIncrement,
    const std::uint16_t fadeIncrement,const std::int16_t depth,
    const std::uint8_t waveform) noexcept {
    ScvaPitchLfoConfig result;
    result.initialPhase=static_cast<std::uint16_t>((waveByte&0xc0U)<<8U);
    result.phaseIncrement=phaseIncrement;
    result.delayIncrement=delayIncrement;
    result.fadeIncrement=fadeIncrement;
    result.pitchDepthMilliSemitones=depth;
    result.waveform=waveform;
    result.partLevelInherited=(waveByte&0x20U)!=0U;
    result.supported=!result.partLevelInherited && deterministicWaveform(waveform);
    return result;
}

std::int32_t tvfRampTarget(const ScvaFilterTables& tables,
                           const std::uint32_t units) noexcept {
    if(units==0U)return 0;
    const auto index=std::size_t((units>>6U)&0xffU);
    const auto fraction=std::int64_t(units&0x3fU);
    const auto interpolated=std::int64_t(tables.exp[index])*(64-fraction)+
        std::int64_t(tables.exp[index+1U])*fraction;
    const auto rounded=static_cast<std::int32_t>(arithmeticShiftRight(
        static_cast<std::int32_t>(interpolated+(interpolated<0?63:0)),6U));
    const auto shift=15U-((units>>14U)&0xfU);
    return arithmeticShiftRight(rounded,shift);
}

float tvfRampOutput(const ScvaFilterTables& tables,
                    const std::int32_t current) noexcept {
    if(current==0)return tables.rampZeroOutput;
    const auto quantized=wrapS16(arithmeticShiftRight(current,3U));
    return static_cast<float>(quantized)*tables.rampOutputScale;
}
}

bool scvaTvfDampingTargetUnits(
    const ScvaFilterTables& tables,const std::uint8_t filterType,
    const int resonance,const int cutoffUnits,
    std::int32_t& targetUnits) noexcept {
    if(!tables.tvfRampTablesPresent || resonance<0 || resonance>255 ||
       cutoffUnits<0 || cutoffUnits>0x3ffff || filterType==3U ||
       filterType==5U || filterType>6U)return false;

    const int clampedResonance=std::clamp(resonance,4,127);
    const int target=filterType==0U&&clampedResonance==64
        ?tables.qLp[(cutoffUnits>>10)&255]*4
        :filterType==6U?tables.qT6[(cutoffUnits>>10)&255]*4
        :clampedResonance*2048;
    targetUnits=target;
    return true;
}

ScvaPitchLfoConfig scvaLfo1PitchConfig(
    const ScvaFilterTables& tables,const std::span<const std::uint8_t,8> toneCommon,
    const std::span<const std::uint8_t,110> partialRaw) noexcept {
    const auto waveByte=toneCommon[0];
    const auto rateIndex=std::min<std::uint16_t>(0x7fU,readU16(toneCommon,2));
    const auto delayRaw=readS16(toneCommon,4);
    const auto delayIndex=static_cast<std::uint16_t>(std::clamp<int>(delayRaw,0,0x7f));
    const int depthByte=partialRaw[0x15];
    const int rawDepth=depthByte>=0x80?depthByte-0x100:depthByte;
    const auto depthIndex=rawDepth<0
        ? static_cast<std::uint16_t>(-rawDepth)&0x7fU
        : static_cast<std::uint16_t>(std::min(0x7f,rawDepth));
    const auto depth=(rawDepth<0?-1:1)*
        static_cast<std::int32_t>(tables.lfoPitchDepths[depthIndex]);
    return finishPitchConfig(waveByte,tables.lfoRates[rateIndex],
        tables.lfoDelays[delayIndex],readU16(toneCommon,6),depth,
        tables.lfoWaveMap[waveByte&0x1fU]);
}

ScvaPitchLfoConfig scvaLfo2PitchConfig(
    const ScvaFilterTables& tables,const std::span<const std::uint8_t,110> partialRaw) noexcept {
    const auto waveByte=partialRaw[0x06];
    const auto delayRaw=readS16(partialRaw,0x0a);
    const auto delay=delayRaw>0?std::uint16_t(delayRaw):std::uint16_t(0xffffU);
    return finishPitchConfig(waveByte,readU16(partialRaw,0x08),delay,
        readU16(partialRaw,0x0c),readS16(partialRaw,0x16),
        tables.lfoWaveMap[waveByte&0x1fU]);
}

ScvaPitchLfoState scvaInitialPitchLfoState(
    const ScvaPitchLfoConfig& config) noexcept {
    ScvaPitchLfoState state;
    state.phase=config.initialPhase;
    return state;
}

std::int32_t scvaPitchLfoAdvance(const ScvaFilterTables& tables,
    const ScvaPitchLfoConfig& config,ScvaPitchLfoState& state) noexcept {
    if(state.firstTickPending) {
        state.firstTickPending=false;
        return 0;
    }
    if(!config.supported || config.phaseIncrement==0U) return 0;

    state.phase=static_cast<std::uint16_t>(state.phase+config.phaseIncrement);
    if(state.delayAccumulator<0xffffU) {
        if(config.delayIncrement==0U) return 0;
        state.delayAccumulator=static_cast<std::uint16_t>(std::min<std::uint32_t>(
            0xffffU,std::uint32_t(state.delayAccumulator)+config.delayIncrement));
        if(state.delayAccumulator<0xffffU) return 0;
    }
    if(state.fadeAccumulator<0xffffU)
        state.fadeAccumulator=static_cast<std::uint16_t>(std::min<std::uint32_t>(
            0xffffU,std::uint32_t(state.fadeAccumulator)+config.fadeIncrement));

    return waveformValue(tables,config.waveform,state.phase);
}

std::int32_t scvaPitchLfoApplyDepth(const ScvaPitchLfoConfig& config,
    const ScvaPitchLfoState& state,const std::int32_t wave) noexcept {
    if(!config.supported || state.firstTickPending || state.delayAccumulator<0xffffU ||
       config.pitchDepthMilliSemitones==0) return 0;
    const int depth=std::clamp<int>(config.pitchDepthMilliSemitones,-6000,6000);
    const int effective=state.fadeAccumulator==0xffffU?depth:
        (std::abs(depth)*state.fadeAccumulator>>16U)*(depth>=0?1:-1);
    const int magnitude=(std::abs(wave)*std::abs(effective)*2+0x8000)>>16U;
    return (wave>=0)==(effective>=0)?magnitude:-magnitude;
}

std::int32_t scvaPitchLfoNext(const ScvaFilterTables& tables,
    const ScvaPitchLfoConfig& config,ScvaPitchLfoState& state) noexcept {
    const auto wave=scvaPitchLfoAdvance(tables,config,state);
    return scvaPitchLfoApplyDepth(config,state,wave);
}

bool scvaPitchLfoSampleClockTick(const double sampleRate,
    double& sampleAccumulator) noexcept {
    if(!std::isfinite(sampleRate) || sampleRate<100.0 ||
       !std::isfinite(sampleAccumulator) || sampleAccumulator<0.0 ||
       sampleAccumulator>=sampleRate)return false;
    sampleAccumulator+=100.0;
    if(sampleAccumulator<sampleRate)return false;
    sampleAccumulator-=sampleRate;
    return true;
}

ScvaNativeTvaTimingCandidate scvaMelodicTvaTimingCandidate(
    const ScvaFilterTables& tables,std::span<const std::uint8_t,110> raw,
    int renderedNote,int partialLevel,
    std::array<std::uint8_t,5> patchEgDefaults,
    std::array<std::uint8_t,5> partEgOffsets) noexcept {
    ScvaNativeTvaTimingCandidate result;
    if(!tables.tva || renderedNote<0 || renderedNote>127 ||
       partialLevel<0 || partialLevel>127)return result;
    const int mainRow=raw[0x65],releaseRow=raw[0x66];
    if(mainRow>=128 || releaseRow>=128)return result;
    for(std::size_t i=0;i<5U;++i)
        if(patchEgDefaults[i]>127U || partEgOffsets[i]>127U)return result;
    const int note=renderedNote;
    auto rateScale=[&](int b,int modifier) noexcept {
        int u=modifier-64;
        if(!u)return 256;
        if(u<0) {
            const int signedByte=(b&0xff)>=0x80?(b&0xff)-0x100:(b&0xff);
            b=(-signedByte)&255;
            if(!b)b=255;
            u=-u;
        }
        b=int(int16_t(b-128));
        if(!b)return 256;
        const int v=(std::abs(b)*tables.scale[std::size_t(u)]*2)>>8;
        return tables.rateOut[std::size_t(128+(b<0?-v:v))&511U];
    };
    auto levelScale=[&](int level,int modifier) noexcept {
        const int x=64-level,y=modifier-64;
        if(!x || !y)return 256;
        const int product=std::abs(x)*tables.scale[std::size_t((std::abs(y)*2)&255)]*4;
        const int v=arithmeticShiftRight(wrapS16(product),8U);
        return tables.rateOut[std::size_t(128+((x<0)!=(y<0)?-v:v))&511U];
    };
    const int mainRate=rateScale(
        (int(tables.tva->rateKey[std::size_t(mainRow)*128U+std::size_t(note)])-128)&255,
        raw[0x67]);
    // SCCore FUN_18005ee30 at VA 0x18005ee30 indexes g_kf_tvarate1 for
    // block[0x66] * 0x80 + voice key (param_1 + 0x161), with block[0x68].
    // The pinned Python model mistakenly uses its main KF0 table here.
    const int releaseRate=rateScale(
        (int(tables.tva->releaseKey[std::size_t(releaseRow)*128U+std::size_t(note)])-128)&255,
        raw[0x68]);
    const int earlyVelocity=levelScale(partialLevel,raw[0x69]);
    const int lateVelocity=levelScale(partialLevel,raw[0x6a]);
    for(std::size_t i=0;i<5U;++i) {
        const auto selector=raw[0x5eU+i];
        // SCCore indexes the rate curve with the seven-bit selector plus
        // ((patch EG default + part EG offset) * 2 - 0x100). Negative indices
        // are zero-time; upper indices clamp to the final native table row.
        const int partRateBias=(int(patchEgDefaults[i])+int(partEgOffsets[i]))*2-256;
        const int rateIndex=int(selector&0x7fU)+partRateBias;
        const int time=rateIndex<0?0:
            tables.rates[std::size_t(std::min(rateIndex,127))];
        const int rate=i==4U?releaseRate:mainRate;
        const int velocity=i<2U?earlyVelocity:lateVelocity;
        const auto scaled=std::min<std::int64_t>(65535,
            (std::int64_t(rate)*std::int64_t(time))>>8);
        const auto milliseconds=time<9?std::int64_t(0):
            (std::int64_t(velocity)*scaled)>>8;
        if(milliseconds<0)return ScvaNativeTvaTimingCandidate{};
        result.stageSeconds[i]=double(i==4U && milliseconds<=10?4:milliseconds)/1000.;
        result.stageExponential[i]=(selector&0x80U)==0U;
    }
    result.valid=true;
    return result;
}
ScvaNativeTvaLevelCandidate scvaMelodicTvaLevelCandidate(
    const ScvaFilterTables& tables,std::span<const std::uint8_t,110> raw,
    int renderedNote,int partialLevel,int zoneLevel,int toneLevel) noexcept {
    ScvaNativeTvaLevelCandidate result;
    if(!tables.tva || !tables.tva->levelTablesPresent ||
       renderedNote<0 || renderedNote>127 ||
       partialLevel<0 || partialLevel>127 || zoneLevel<0 || zoneLevel>127 ||
       toneLevel<0 || toneLevel>127)return result;
    const auto levelRow=raw[0x54];
    if(levelRow>=128U)return result;

    int base=65535-tables.tva->levelCurve[raw[0x53]];
    const int keyLevelByte=int(tables.tva->levelKey[
        std::size_t(levelRow)*128U+std::size_t(renderedNote)]);
    const int keyLevel=keyLevelByte>=128?keyLevelByte-256:keyLevelByte;
    const int depth=int(raw[0x55])-64;
    if(keyLevel!=0 && depth!=0) {
        const int curveIndex=((std::abs(keyLevel)*
            tables.scale[std::size_t(std::abs(depth))]*2)>>8)&255;
        const int term=tables.tva->velocityCurve[std::size_t(curveIndex)]*256;
        base=std::clamp(base+(((keyLevel<0)==(depth<0))?term:-term),1,65535);
    }
    for(const int level:{partialLevel,zoneLevel,toneLevel})
        base=std::max(1,base-tables.tva->levelCurve[std::size_t(level)]);
    result.baseLevelUnits=base;

    for(std::size_t stage=0;stage<result.stageGains.size();++stage) {
        const int level=base-tables.tva->levelCurve[raw[0x5aU+stage]];
        if(level<=0) {
            result.stageGains[stage]=0.0;
            continue;
        }
        const int clamped=std::clamp(level,0,65535);
        const auto high=std::uint64_t(tables.tva->amplitudeHigh[
            std::size_t(clamped>>8)]);
        const auto low=std::uint64_t(tables.tva->amplitudeLow[
            std::size_t(clamped&255)]);
        const auto amplitude=(high*low)>>16;
        result.stageGains[stage]=2.0*double(amplitude)/65535.0;
    }
    result.valid=true;
    return result;
}
ScvaNativeTvfTargetCandidate scvaNativeTvfTargetCandidate(
    const ScvaFilterTables& t,std::span<const std::uint8_t,110> r,
    int note,int velocity) noexcept {
    ScvaNativeTvfTargetCandidate result;
    const int type=int(r[0x31]);
    result.filterType=static_cast<std::uint8_t>(type);
    if(type==5 || type>6)return result;
    result.valid=true;
    result.active=type!=3;
    if(!result.active)return result;
    if(!t.tvfRampTablesPresent || !t.tvfReleaseRateKeyPresent ||
       r[0x47]>=t.tvfReleaseRateKey.size()/128U) {
        result.valid=false;
        return result;
    }
    result.tvfReleaseRateKeyRowAvailable=true;

    const int resonance=std::clamp(int(r[0x30]),4,127);
    const int key=std::clamp(note,0,127);
    const int vel=std::clamp(velocity,0,127);
    const int keyDepth=t.keyDepth[(r[0x32]&15)*128+key];
    const int depthSelector=int(r[0x33]);
    const int velocityDepth=depthSelector<64
        ?t.depth[(0x128+128-depthSelector*2)/2]
        :t.depth[(0xa8+depthSelector*2)/2];
    const int peak=(keyDepth*velocityDepth)>>9;
    const int signedPeak=depthSelector<64?-peak:peak;
    const int mod=int(r[0x4a])-64;
    int cutoffScale=32767;
    if(mod<0)cutoffScale=t.reso[-mod&63]*(127-vel)-32767;
    if(mod>0)cutoffScale=32767-t.reso[mod&63]*(127-vel);
    const int base=std::min(32767,int(r[0x2f])*256+signedPeak);
    result.initialCutoffUnits=t.cutoffUnits(base,resonance);
    result.initialCoefficient=t.coefficient(result.initialCutoffUnits);

    auto rateScale=[&](int byte,int modifier) {
        int amount=modifier-64;
        if(amount==0)return 256;
        if(amount<0){byte=(-int(std::int8_t(byte)))&255;if(!byte)byte=255;amount=-amount;}
        byte=int(std::int16_t(byte-128));
        if(!byte)return 256;
        const int scaled=byte*t.scale[amount&255];
        const int index=byte<0?128-((-byte*scaled*2)>>8):128+((byte*scaled*2)>>8);
        return t.rateOut[index&511];
    };
    auto levelScale=[&](int level,int amount) {
        const int x=64-level,y=amount-64;
        if(!x||!y)return 256;
        const int product=std::abs(x)*t.scale[(std::abs(y)*2)&255];
        const int shift=int(std::int16_t(product*4))>>8;
        return t.rateOut[(128+((y<0)!=(x<0)?-shift:shift))&511];
    };
    const int envelopeDepth=int(r[0x38])|(int(r[0x39])<<8);
    for(std::size_t i=0;i<result.stageCutoffUnits.size();++i) {
        const int offset=int(r[0x3a+i])-64;
        const auto delta=((std::int64_t(envelopeDepth)*std::abs(cutoffScale)&0x7fffffff)>>15)*
            t.shape[std::abs(offset)]>>7;
        const int target=base+int(((offset<0)!=(cutoffScale<0))?-delta:delta);
        result.stageCutoffUnits[i]=t.cutoffUnits(target,resonance);

        const int row=int(r[i==4U?0x47:0x46]);
        const int keyRate=i==4U
            ?t.tvfReleaseRateKey[std::size_t(row)*128U+std::size_t(key)]
            :t.keyRate[std::size_t(row)*128U+std::size_t(key)];
        const int rate=rateScale((keyRate-128)&255,int(r[i==4U?0x49:0x48]));
        const int amount=int(r[i<2U?0x4b:0x4c]);
        const int velocityRate=levelScale(vel,amount);
        const int nativeMs=t.rates[r[0x3f+i]&127];
        const std::int64_t scaledRate=std::min(std::int64_t(65535),
            (std::int64_t(rate)*nativeMs)>>8);
        const std::int64_t milliseconds=nativeMs<9?0:
            (std::int64_t(velocityRate)*scaledRate)>>8;
        result.stageSeconds[i]=double(milliseconds)/1000.;
        if(i==0U) {
            // FUN_180061210 / FUN_1800616f0 seed voice+0xD0 from 0x4000
            // plus the clamped stage-0 envelope duration; voice+0xE0 is 0x0100.
            const auto duration=static_cast<std::uint8_t>(std::clamp<std::int64_t>(milliseconds,0,10));
            result.frequencyRampDurationIndexMs=duration;
            result.frequencyRampControlWord=static_cast<std::uint16_t>(0x4000U|t.tvfRampRate[duration]);
            result.dampingRampControlWord=0x0100U;
            result.frequencyRampRate12=result.frequencyRampControlWord&0x0fffU;
            result.dampingRampRate12=result.dampingRampControlWord&0x0fffU;
            result.frequencyRampDividerIndex=static_cast<std::uint8_t>((result.frequencyRampControlWord>>12)&3U);
            result.dampingRampDividerIndex=static_cast<std::uint8_t>((result.dampingRampControlWord>>12)&3U);
            result.frequencyRampInitialFlags=static_cast<std::uint16_t>(
                t.tvfRampModeFlags[(result.frequencyRampControlWord>>14)&3U] |
                t.rampDividerFlags[result.frequencyRampDividerIndex]);
            result.dampingRampInitialFlags=static_cast<std::uint16_t>(
                t.rampDividerFlags[result.dampingRampDividerIndex]&0xfffe);
        }
    }

    const int units=result.initialCutoffUnits;
    std::int32_t initialQUnits{};
    if(!scvaTvfDampingTargetUnits(
           t,result.filterType,resonance,units,initialQUnits)) {
        result.valid=false;
        return result;
    }
    const double q=double(initialQUnits)/131072.;
    result.initialDampingCoefficient=q;
    // FUN_180089b60 manually seeds Q current/target in this raw domain; this
    // is not the generic setter path and its mode flags are intentionally
    // absent. The same cutoff-to-Q conversion is used for dynamic positions.
    result.dampingRampInitialCurrentUnits=initialQUnits;
    result.dampingRampInitialTargetUnits=result.dampingRampInitialCurrentUnits;
    result.dampingRampInitialStep=result.dampingRampInitialCurrentUnits<<10;
    result.dampingRampInitialOutput=tvfRampOutput(
        t,result.dampingRampInitialCurrentUnits);
    result.baseResonanceQ=1./std::max(.03125,q);
    for(std::size_t i=0;i<result.stageCutoffUnits.size();++i) {
        const int stageUnits=result.stageCutoffUnits[i];
        std::int32_t stageQUnits{};
        if(!scvaTvfDampingTargetUnits(
               t,result.filterType,resonance,stageUnits,stageQUnits)) {
            result.valid=false;
            return result;
        }
        result.stageDampingTargetUnits[i]=stageQUnits;
        result.stageFrequencyCoefficients[i]=t.coefficient(stageUnits);
        // The native ramp publishes Q through its quantized float cache, not
        // the unrounded raw-unit ratio. Keep the endpoint candidate in that
        // same coefficient domain for recurrence-vector preparation.
        result.stageDampingCoefficients[i]=tvfRampOutput(t,stageQUnits);
    }
    return result;
}
bool scvaTvfRecurrenceStep(
    const ScvaFilterTables& tables,std::uint8_t filterType,double input,
    double f,double q,ScvaTvfRecurrenceState& state,double& output) noexcept {
    if(!std::isfinite(input))return false;
    if(filterType==3U){output=input;return true;}
    if(filterType>6U || filterType==5U || !tables.tvfStabilityLimitPresent ||
       !std::isfinite(f) || f<0.0 || f>2.0 || !std::isfinite(q) || q<=0.0 ||
       !std::isfinite(state.low) || !std::isfinite(state.band))return false;
    const double qIndexValue=q*512.0;
    if(qIndexValue<0.0 || qIndexValue>=double(tables.tvfStabilityLimit.size()))
        return false;
    const auto qIndex=static_cast<std::size_t>(qIndexValue);
    const double stableF=std::min(f,double(tables.tvfStabilityLimit[qIndex]));

    const auto tap=tables.types[filterType]&0xc00;
    const double nextLow=state.low+stableF*state.band;
    const double high=input-(q*state.band+nextLow);
    const double nextBand=state.band+stableF*high;
    double nextOutput{};
    switch(tap) {
    case 0x000: nextOutput=nextLow; break;
    case 0x400: nextOutput=nextBand; break;
    case 0x800: nextOutput=high; break;
    case 0xc00: nextOutput=nextLow-high; break;
    default: return false;
    }
    if(!std::isfinite(nextLow) || !std::isfinite(nextBand) ||
       !std::isfinite(nextOutput))return false;
    state.low=nextLow;
    state.band=nextBand;
    output=nextOutput;
    return true;
}

bool scvaTvfRampControlTick(
    const ScvaFilterTables& tables,ScvaTvfRampState& state,
    float& output) noexcept {
    if(!tables.tvfRampTablesPresent)return false;
    if((state.flags&1U)==0U) {
        output=state.cachedOutput;
        return true;
    }

    const auto dividerIndex=static_cast<std::size_t>((state.flags>>3U)&3U);
    const auto counter=state.counter+1U;
    state.counter=counter;
    if((counter&static_cast<std::uint32_t>(tables.rampCounterMasks[dividerIndex]))!=0U) {
        output=state.cachedOutput;
        return true;
    }

    const auto next=std::int64_t(state.current)+state.step;
    state.current=static_cast<std::int32_t>(state.step<1
        ?std::max(next,std::int64_t(state.target))
        :std::min(next,std::int64_t(state.target)));
    if(state.current==state.target) {
        state.step=0;
        state.flags=static_cast<std::uint16_t>(state.flags&~1U);
    }
    state.cachedOutput=tvfRampOutput(tables,state.current);
    output=state.cachedOutput;
    return true;
}

bool scvaTvfRampSetTarget(
    const ScvaFilterTables& tables,ScvaTvfRampState& state,
    const std::uint16_t controlFlags,const std::uint32_t initialValueUnits,
    const std::uint32_t targetValueUnits,const std::uint16_t rate12,
    const bool resetFromInitial,float& output) noexcept {
    if(!tables.tvfRampTablesPresent || targetValueUnits>0x3ffffU ||
       rate12>0x0fffU || (resetFromInitial && initialValueUnits>0x3ffffU))return false;

    const auto current=resetFromInitial
        ?tvfRampTarget(tables,initialValueUnits):state.current;
    const auto target=tvfRampTarget(tables,targetValueUnits);
    const auto step=arithmeticShiftRight((target-current)*std::int32_t(rate12),13U);

    if(resetFromInitial)state.counter=0U;
    state.rate12=rate12;
    state.flags=static_cast<std::uint16_t>(controlFlags&0xfffeU);
    state.current=current;
    state.target=target;
    state.step=step==0 && current<target?1:step;
    if(current!=target)state.flags=static_cast<std::uint16_t>(state.flags|1U);
    state.cachedOutput=tvfRampOutput(tables,state.current);
    output=state.cachedOutput;
    return true;
}

bool scvaTvfDampingRampRetarget(
    const ScvaFilterTables& tables,ScvaTvfRampState& state,
    const std::uint16_t controlWord,const std::int32_t targetValueUnits,
    float& output) noexcept {
    if(!tables.tvfRampTablesPresent || targetValueUnits<0 ||
       targetValueUnits>0x3ffff)return false;

    const auto dividerIndex=static_cast<std::size_t>((controlWord>>12U)&3U);
    const auto dividerFlags=static_cast<std::uint16_t>(
        tables.rampDividerFlags[dividerIndex]&0xfffe);
    state.rate12=static_cast<std::uint16_t>(controlWord&0x0fffU);
    state.flags=dividerFlags;
    state.target=targetValueUnits;
    if(state.current!=state.target)
        state.flags=static_cast<std::uint16_t>(state.flags|1U);
    output=state.cachedOutput;
    return true;
}

bool scvaTvfDampingRampRetargetFromCutoff(
    const ScvaFilterTables& tables,ScvaTvfRampState& state,
    const std::uint8_t filterType,const int resonance,const int cutoffUnits,
    const std::uint16_t controlWord,float& output) noexcept {
    if(filterType!=0U || resonance!=64)return false;
    std::int32_t targetUnits{};
    if(!scvaTvfDampingTargetUnits(
           tables,filterType,resonance,cutoffUnits,targetUnits))return false;
    return scvaTvfDampingRampRetarget(
        tables,state,controlWord,targetUnits,output);
}

std::optional<gehenna::adel::backends::Sc88DryTvfParameters> scvaFilterParameters(
    const ScvaFilterTables& t,std::span<const uint8_t,110> r,double rate,int note,int velocity,int* diagnosticBase) noexcept {
    using P=gehenna::adel::backends::Sc88DryTvfParameters;
    if(r[0x46]>=128 || r[0x47]>=6)return std::nullopt;
    P p;p.initialCutoffHz=std::min(20000.,rate*.45);p.stageCutoffHz.fill(p.initialCutoffHz);
    const int type=r[0x31],res=std::clamp(int(r[0x30]),4,127);
    if(type>6||type==3){p.mode=P::Mode::bypass;return p;}
    switch(t.types[type]&0xc00){case 0:p.mode=P::Mode::lowPass;break;case 0x400:p.mode=P::Mode::bandPass;break;
        case 0x800:p.mode=P::Mode::highPass;break;default:p.mode=P::Mode::notch;break;}
    const int key=std::clamp(note,0,127),vel=std::clamp(velocity,0,127);
    const int k=t.keyDepth[(r[0x32]&15)*128+key],d=r[0x33];
    const int v=d<64?t.depth[(0x128+128-d*2)/2]:t.depth[(0xa8+d*2)/2];
    const int peak=(k*v)>>9;
    const int signedPeak=d<64?-peak:peak;
    int c0=32767;const int mod=int(r[0x4a])-64;
    if(mod<0)c0=t.reso[-mod&63]*(127-vel)-32767;
    if(mod>0)c0=32767-t.reso[mod&63]*(127-vel);
    const int depth=r[0x38]|(r[0x39]<<8);
    const int base=std::min(32767,int(r[0x2f])*256+signedPeak);
    if(diagnosticBase)*diagnosticBase=base;
    auto hz=[&](int c){const auto f=t.coefficient(t.cutoffUnits(c,res));
        return std::clamp(32000./3.14159265358979323846*std::asin(std::min(1.,f/2.)),10.,rate*.45);};
    p.initialCutoffHz=hz(base);
    auto rateScale=[&](int b,int m){int u=m-64;if(u==0)return 256;
        if(u<0){b=(-int(int8_t(b)))&255;if(!b)b=255;u=-u;}b=int(int16_t(b-128));
        if(!b)return 256;int sc=t.scale[u&255];int index=b<0?128-((-b*sc*2)>>8):128+((b*sc*2)>>8);
        return t.rateOut[index&511];};
    auto levelScale=[&](int a,int b){int s2=64-a,s1=b-64;if(!s1||!s2)return 256;
        int value=std::abs(s2)*t.scale[(std::abs(s1)*2)&255];
        int sh=int(int16_t(value*4))>>8;
        return t.rateOut[(128+((s1<0)!=(s2<0)?-sh:sh))&511];};
    for(int i=0;i<5;++i) {
        const int off=int(r[0x3a+i])-64;
        const auto delta=((int64_t(depth)*std::abs(c0)&0x7fffffff)>>15)*t.shape[std::abs(off)]>>7;
        const int target=base+int(((off<0)!=(c0<0))?-delta:delta);
        p.stageCutoffHz[i]=hz(target);
        const bool releaseStage=i==4U;
        const int row=int(r[releaseStage?0x47:0x46]);
        if(releaseStage && (!t.tvfReleaseRateKeyPresent ||
            std::size_t(row)>=t.tvfReleaseRateKey.size()/128U))return std::nullopt;
        const int keyRate=releaseStage
            ?t.tvfReleaseRateKey[std::size_t(row)*128U+std::size_t(key)]
            :t.keyRate[std::size_t(row)*128U+std::size_t(key)];
        const int mult=rateScale((keyRate-128)&255,r[releaseStage?0x49:0x48]);
        const int vm=levelScale(vel,r[i<2?0x4b:0x4c]);
        const int ms=t.rates[r[0x3f+i]&127];
        p.stageSeconds[i]=ms<9?0.:double((vm*std::min(int64_t(65535),int64_t(mult)*ms>>8))>>8)/1000.;
    }
    const int units=t.cutoffUnits(base,res);
    double q=res/64.;
    if(type==0&&res==64)q=t.qLp[(units>>10)&255]/32768.;
    else if(type==6)q=t.qT6[(units>>10)&255]/32768.;
    p.resonanceQ=1./std::max(.03125,q);
    return p;
}
// Accepted v0.4.26 playback law. New source-derived helpers above stay offline.
gehenna::adel::backends::Sc88DryTvfParameters scvaAcceptedFilterParameters(
    const ScvaFilterTables& t,std::span<const uint8_t,110> r,double rate,int note,int velocity,int* diagnosticBase) noexcept {
    using P=gehenna::adel::backends::Sc88DryTvfParameters;
    P p;p.initialCutoffHz=std::min(20000.,rate*.45);p.stageCutoffHz.fill(p.initialCutoffHz);
    const int type=r[0x31],res=std::clamp(int(r[0x30]),4,127);
    if(type>6||type==3){p.mode=P::Mode::bypass;return p;}
    switch(t.types[type]&0xc00){case 0:p.mode=P::Mode::lowPass;break;case 0x400:p.mode=P::Mode::bandPass;break;
        case 0x800:p.mode=P::Mode::highPass;break;default:p.mode=P::Mode::notch;break;}
    const int key=std::clamp(note,0,127),vel=std::clamp(velocity,0,127);
    const int k=t.keyDepth[(r[0x32]&15)*128+key],d=r[0x33];
    const int v=d<64?t.depth[(0x128+128-d*2)/2]:t.depth[(0xa8+d*2)/2];
    const int peak=(k*v)>>9;
    const int signedPeak=d<64?-peak:peak;
    int c0=32767;const int mod=int(r[0x4a])-64;
    if(mod<0)c0=t.reso[-mod&63]*(127-vel)-32767;
    if(mod>0)c0=32767-t.reso[mod&63]*(127-vel);
    const int depth=r[0x38]|(r[0x39]<<8);
    const int base=std::min(32767,int(r[0x2f])*256+signedPeak);
    if(diagnosticBase)*diagnosticBase=base;
    auto hz=[&](int c){const auto f=t.coefficient(t.cutoffUnits(c,res));
        return std::clamp(32000./3.14159265358979323846*std::asin(std::min(1.,f/2.)),10.,rate*.45);};
    p.initialCutoffHz=hz(base);
    auto rateScale=[&](int b,int m){int u=m-64;if(u==0)return 256;
        if(u<0){b=(-int(int8_t(b)))&255;if(!b)b=255;u=-u;}b=int(int16_t(b-128));
        if(!b)return 256;int sc=t.scale[u&255];int index=b<0?128-((-b*sc*2)>>8):128+((b*sc*2)>>8);
        return t.rateOut[index&511];};
    auto levelScale=[&](int a,int b){int s2=64-a,s1=b-64;if(!s1||!s2)return 256;
        int value=std::abs(s2)*t.scale[(std::abs(s1)*2)&255];
        int sh=int(int16_t(value*4))>>8;
        return t.rateOut[(128+((s1<0)!=(s2<0)?-sh:sh))&511];};
    for(int i=0;i<5;++i) {
        const int off=int(r[0x3a+i])-64;
        const auto delta=((int64_t(depth)*std::abs(c0)&0x7fffffff)>>15)*t.shape[std::abs(off)]>>7;
        const int target=base+int(((off<0)!=(c0<0))?-delta:delta);
        p.stageCutoffHz[i]=hz(target);
        const int row=r[i==4?0x47:0x46];
        const int mult=rateScale(((t.acceptedKeyRate.empty()?(size_t(row*128+key)<t.keyRate.size()?t.keyRate[row*128+key]:0):t.acceptedKeyRate[row*128+key])-128)&255,r[i==4?0x49:0x48]);
        const int vm=levelScale(vel,r[i<2?0x4b:0x4c]);
        const int ms=t.rates[r[0x3f+i]&127];
        p.stageSeconds[i]=ms<9?0.:double((vm*std::min(int64_t(65535),int64_t(mult)*ms>>8))>>8)/1000.;
    }
    const int units=t.cutoffUnits(base,res);
    double q=res/64.;
    if(type==0&&res==64)q=t.qLp[(units>>10)&255]/32768.;
    else if(type==6)q=t.qT6[(units>>10)&255]/32768.;
    p.resonanceQ=1./std::max(.03125,q);
    return p;
}
}
