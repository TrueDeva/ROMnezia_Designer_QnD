#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

// Bounded Win98 EG1 timing corrections for QnD's continuous per-sample
// renderer. This is not the original segment scheduler or Q12 gain mixer.
// See docs/envelope-controls/gm98-intake-2026-10-17.md before extending it.
namespace qnd::gm98 {
// Original DX6.1 compiler's normalized EG1 Attack/Decay when the pinned
// GM16.DLS omits those fields. All 235 instruments / 1498 regions were checked
// against three archived compiler runs. This is NOT the zero-duration native
// envelope constructor and does not admit new editable controls.
// Evidence: docs/envelope-controls/gm98-defaults-2026-10-18.md.
inline constexpr std::int32_t loaderDefaultTimecents = -783819269;
inline float volumeTimeSeconds(std::int32_t timecents) noexcept {
    if (timecents == std::numeric_limits<std::int32_t>::min()) return 0.f;
    // The hash-pinned bank's maximum is about 40 seconds. The prior renderer
    // clipped that authored time to 30 seconds and raised zero time to 0.5 ms.
    // 120 seconds is QnD's existing shaping safety bound, not a native limit.
    return static_cast<float>(std::clamp(
        std::exp2(double(timecents) / (65536. * 1200.)), 0., 120.));
}
inline double volumeDecayStep(double sustain, double seconds, double rate,
                              bool verifiedSustain) noexcept {
    if (!verifiedSustain) return (1.f - static_cast<float>(sustain)) /
        std::max(1.f, static_cast<float>(seconds) * static_cast<float>(rate));
    const auto sustainWord = std::clamp(std::lround(sustain * 1000.), 0L, 1000L);
    const double distance = double(1000 - sustainWord) / 1000.;
    // 0x69F3 shortens D by (1000-sustain)/1000. Do not apply this to an
    // unevidenced renderer sustain default. Key sensitivity is a separate gap.
    const auto baseFrames = static_cast<std::uint64_t>(seconds * rate);
    const double duration = double(baseFrames * std::uint64_t(1000 - sustainWord) / 1000);
    return distance / std::max(1., duration);
}
inline double volumeReleaseStep(double level, double seconds, double rate,
                                bool verifiedRelease) noexcept {
    level = std::clamp(level, 0., 1.);
    const double base = seconds * rate;
    // 0x6924 shortens R by the attenuation level reached at Note Off.
    // Preserve QnD's continuous level rather than importing unqualified native
    // table quantization or snapping an already-sounding envelope.
    const double duration = verifiedRelease ? std::floor(std::floor(base) * level) :
        std::max(1.f, static_cast<float>(seconds) * static_cast<float>(rate));
    return level / std::max(1., duration);
}
inline double volumeLiveReleaseStep(double level, double seconds, double rate) noexcept {
    // Designer edits preserve the current level and native proportional time.
    // The existing five-ms edit guard and two-ms slope slew are QnD policy.
    const double remaining = std::max(rate * .005,
        std::floor(std::floor(seconds * rate) * std::clamp(level, 0., 1.)));
    return level / remaining;
}
}
