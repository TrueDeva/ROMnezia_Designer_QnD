// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <stdexcept>

namespace fetstudy {
struct GainParameters {
    double weight{}, knee{}, offset{}, weightAlpha{}, shapeAlpha{}, quadratic{};
    unsigned window{};
};
struct GainState {
    double weight{};
    std::array<double, 2> knee{}, offset{}, shaped{}, gain{};
    std::array<std::deque<double>, 2> history;
    void step(const std::array<double, 2>& fast, const std::array<double, 2>& slow,
              const GainParameters& p) {
        if (p.window < 1 || p.window > 1024)throw std::runtime_error("Gain window domain");
        weight += (p.weight - weight) * p.weightAlpha;
        for (unsigned ch = 0; ch < 2; ++ch) {
            knee[ch] += (p.knee - knee[ch]) * p.shapeAlpha;
            offset[ch] += (p.offset - offset[ch]) * p.shapeAlpha;
            const double control = fast[ch] * weight + slow[ch] + (1.0 - offset[ch]) * knee[ch];
            const double positive = std::max(control, 0.0);
            shaped[ch] = control < knee[ch] + knee[ch]
                       ? (positive * positive * p.quadratic) / knee[ch]
                       : control - knee[ch];
            history[ch].push_front(shaped[ch]);
            while (history[ch].size() > p.window)history[ch].pop_back();
            gain[ch] = std::exp(-*std::max_element(history[ch].begin(), history[ch].end()));
        }
    }
};
}
