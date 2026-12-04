#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace qnd {

enum class EffectOverload : std::uint32_t {
    none = 0,
    inputGuard = 1u << 0,
    feedbackGuard = 1u << 1,
    fetCircuit = 1u << 2,
    fetOutput = 1u << 3
};

constexpr bool hasOverload(EffectOverload flags, EffectOverload reason) noexcept {
    return (static_cast<std::uint32_t>(flags) & static_cast<std::uint32_t>(reason)) != 0;
}

// Audio-thread observation for the current processing slice or callback.
struct EffectSignal {
    float inputPeak{}, outputPeak{};
    std::uint32_t overloadCount{};
    EffectOverload overload{};
    bool active{};
    int model{-1};

    void observeInput(float left, float right) noexcept { observePeak(inputPeak, left, right); }
    void observeOutput(float left, float right) noexcept { observePeak(outputPeak, left, right); }

    void addOverload(EffectOverload reason, std::uint32_t count) noexcept {
        if (count == 0) return;
        overload = static_cast<EffectOverload>(static_cast<std::uint32_t>(overload)
                                               | static_cast<std::uint32_t>(reason));
        overloadCount += std::min(count, std::numeric_limits<std::uint32_t>::max() - overloadCount);
    }

    void merge(const EffectSignal& observation) noexcept {
        if (!observation.active) return;
        if (!active || model != observation.model) {
            *this = observation;
            return;
        }
        inputPeak = std::max(inputPeak, observation.inputPeak);
        outputPeak = std::max(outputPeak, observation.outputPeak);
        addOverload(observation.overload, observation.overloadCount);
    }

private:
    static void observePeak(float& peak, float left, float right) noexcept {
        if (std::isfinite(left)) peak = std::max(peak, std::abs(left));
        if (std::isfinite(right)) peak = std::max(peak, std::abs(right));
    }
};

// Read by the UI after the processor publishes a completed audio callback.
struct EffectSignalSnapshot {
    float inputPeak{}, outputPeak{};
    float overloadAgeSeconds{std::numeric_limits<float>::infinity()};
    std::uint32_t overloadSerial{}, generation{}, callbackSerial{};
    EffectOverload overload{};
    bool active{};
    bool valid{true};
    int model{-1};
};

}
