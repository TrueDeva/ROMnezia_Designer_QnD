#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace qnd {

// Keep the legacy continuous family and its five established detents.
inline constexpr std::array<float, 5> velocityCurvePresetAmounts {
    -1.0f, -0.4150375f, 0.0f, 0.4150375f, 1.0f
};
inline constexpr float velocityForte = 2.f, velocityPad92 = 3.f,
                       velocityPad80 = 4.f, velocityFixed127 = 5.f;

struct VelocityResponse {
    float amount;
    const char* name;
    const char* rowLabel;
};

// The even positions preserve the five normalized host automation detents.
inline constexpr std::array<VelocityResponse, 9> velocityResponses {{
    {-1.f, "Extra Soft", "XSft"},
    {velocityPad80, "Pad 80", "Pad 80"},
    {velocityCurvePresetAmounts[1], "Soft", "Soft"},
    {velocityPad92, "Pad 92", "Pad 92"},
    {0.f, "Original", "Orig"},
    {velocityForte, "Forte", "Forte"},
    {velocityCurvePresetAmounts[3], "Hard", "Hard"},
    {velocityFixed127, "Fixed 127", "F127"},
    {1.f, "Extra Hard", "XHrd"}
}};
inline constexpr int velocityResponseSteps = int(velocityResponses.size()) - 1;

inline constexpr bool isSpecialVelocityResponse(float amount) noexcept
{
    return amount == velocityForte || amount == velocityPad92
        || amount == velocityPad80 || amount == velocityFixed127;
}

inline float boundedVelocityCurveAmount(float amount) noexcept
{
    return std::isfinite(amount) ? std::clamp(amount, -1.0f, 1.0f) : 0.0f;
}

inline float boundedVelocityResponse(float amount) noexcept
{
    return isSpecialVelocityResponse(amount) ? amount : boundedVelocityCurveAmount(amount);
}

inline float velocityCurveAmountForPreset(int preset) noexcept
{
    const auto index = std::clamp(preset, 1, int(velocityCurvePresetAmounts.size())) - 1;
    return velocityCurvePresetAmounts[static_cast<size_t>(index)];
}

inline int velocityCurvePresetForAmount(float amount) noexcept
{
    amount = boundedVelocityCurveAmount(amount);
    int nearest = 0;
    auto distance = std::abs(amount - velocityCurvePresetAmounts[0]);
    for (int i = 1; i < int(velocityCurvePresetAmounts.size()); ++i) {
        const auto candidateDistance = std::abs(amount - velocityCurvePresetAmounts[static_cast<size_t>(i)]);
        if (candidateDistance < distance) {
            nearest = i;
            distance = candidateDistance;
        }
    }
    return nearest + 1;
}

inline int velocityResponseIndex(float amount) noexcept
{
    if (isSpecialVelocityResponse(amount))
        for (int i = 1; i < velocityResponseSteps; i += 2)
            if (velocityResponses[static_cast<size_t>(i)].amount == amount) return i;
    return (velocityCurvePresetForAmount(amount) - 1) * 2;
}

inline float normalizedVelocityResponse(float amount) noexcept
{
    return float(velocityResponseIndex(amount)) / float(velocityResponseSteps);
}

inline float velocityResponseFromNormalized(float value) noexcept
{
    const auto index = static_cast<size_t>(std::lround(std::clamp(value, 0.f, 1.f) * velocityResponseSteps));
    return velocityResponses[index].amount;
}

inline std::uint8_t applyVelocityCurve(std::uint8_t velocity, float amount) noexcept
{
    if (velocity == 0) return 0;
    if (amount == velocityFixed127) return 127;
    if (amount == velocityForte)
        return static_cast<std::uint8_t>(std::lround(1. + 126. * std::pow((velocity - 1.) / 126., .6)));
    if (amount == velocityPad92 || amount == velocityPad80) {
        if (velocity <= 57) return velocity;
        const double span = amount == velocityPad92 ? 35. : 23.;
        // Match the slope at the knee, then ease into the selected ceiling.
        const double headroom = (127. - velocity) / 70.;
        return static_cast<std::uint8_t>(std::lround(57. + span * (1. - std::pow(headroom, 70. / span))));
    }
    if (velocity == 127) return 127;
    amount = boundedVelocityCurveAmount(amount);
    if (std::abs(amount) < 1.0e-6f) return velocity;

    const auto exponent = std::exp2(amount);
    const auto input = static_cast<float>(velocity);
    // Keep the MIDI midpoint fixed while retaining exact identity at amount 0.
    const auto shaped = velocity <= 64
        ? 64.0f * std::pow(input / 64.0f, exponent)
        : 127.0f - 63.0f * std::pow((127.0f - input) / 63.0f, exponent);
    return static_cast<std::uint8_t>(std::clamp(std::lround(shaped), 1l, 127l));
}

} // namespace qnd
