#pragma once

#include <algorithm>
#include <cstdint>

namespace qnd_vsc32_native::adel::backends {

struct WideTvfState {
    double history{};
};

// Generated PCM stays in its normalized floating domain. Cutoff comes from
// the existing native ramp, whose public path admits nonnegative Q15 values.
// Signed-word history, saturation, routing and conversion remain separate.
inline double stepWideTvf(WideTvfState& state, double input, std::int16_t cutoffQ15,
                          std::uint8_t selector, std::int16_t outputQ15, bool enabled) noexcept
{
    if (!enabled)
        return input;

    const double coefficient = std::max(0, int(cutoffQ15)) / 32768.0;
    const double residual = input - state.history;
    state.history += coefficient * residual;

    double selected = 0.0;
    switch (selector) {
        case 0: selected = input; break;
        case 1: selected = state.history; break;
        case 2: selected = residual; break;
    }
    return selected * (double(outputQ15) / 32768.0);
}

} // namespace qnd_vsc32_native::adel::backends

