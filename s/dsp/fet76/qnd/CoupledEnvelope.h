// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>

namespace fetstudy {
struct EnvelopeCoefficients {
    double fastCharge{}, fastDecay{}, slowCharge{}, slowDecay{}, bias{};
    std::array<double, 2> floor{};
};
struct EnvelopeState {
    std::array<double, 2> fast{}, slow{};
    void step(const std::array<double, 2>& target, const EnvelopeCoefficients& c) noexcept {
        for (unsigned channel = 0; channel < 2; ++channel) {
            const double residual = std::max((target[channel] - fast[channel]) - slow[channel],
                                             c.floor[channel]) - c.floor[channel];
            fast[channel] = (fast[channel] - c.bias) * (1.0 - c.fastDecay)
                          + c.fastCharge * residual + c.bias;
            slow[channel] = (slow[channel] - c.bias) * (1.0 - c.slowDecay)
                          + c.slowCharge * residual + c.bias;
        }
    }
};
}
