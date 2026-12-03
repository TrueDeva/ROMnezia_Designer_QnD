#pragma once
#include <algorithm>
#include <cmath>
#include <span>

namespace qnd {
// Passive, sine-calibrated rectified-average display. The 300 ms step response
// reaches 99%; this is VU-style ballistics, not a standards-conformance claim.
// Each channel also has an independent mean-square detector for RMS. Sample
// peaks are per process call; the processor retains them between UI polls.
class OutputMeter {
public:
    static constexpr float referenceDbFS = -18.f;
    static constexpr float silenceDbFS = -90.f;
    static constexpr double responseSeconds = 0.3;
    static constexpr double sineCalibration = 1.1107207345395915;

    void prepare(double rate) noexcept {
        const auto sampleRate = std::isfinite(rate) && rate >= 8000.0 ? rate : 48000.0;
        coefficient_ = -std::expm1(std::log(0.01) / (responseSeconds * sampleRate));
        reset();
    }
    void reset() noexcept {
        left_ = right_ = 0.0;
        meanSquare_[0] = meanSquare_[1] = 0.0;
        peaks_[0] = peaks_[1] = 0.f;
    }
    void process(std::span<const float> left, std::span<const float> right) noexcept {
        const auto count = std::min(left.size(), right.size());
        peaks_[0] = peaks_[1] = 0.f;
        for (size_t i = 0; i < count; ++i) {
            const auto l = std::isfinite(left[i]) ? std::abs(double(left[i])) : 0.0;
            const auto r = std::isfinite(right[i]) ? std::abs(double(right[i])) : 0.0;
            left_ += coefficient_ * (l - left_);
            right_ += coefficient_ * (r - right_);
            meanSquare_[0] += coefficient_ * (l * l - meanSquare_[0]);
            meanSquare_[1] += coefficient_ * (r * r - meanSquare_[1]);
            peaks_[0] = std::max(peaks_[0], float(l));
            peaks_[1] = std::max(peaks_[1], float(r));
        }
        // Avoid denormal tails while preserving the displayed silence floor.
        if (left_ < 1e-20) left_ = 0.0;
        if (right_ < 1e-20) right_ = 0.0;
        for (auto& power : meanSquare_)
            if (power < 1e-40) power = 0.0;
    }
    float dbFS() const noexcept {
        return std::max(channelDbFS(0), channelDbFS(1));
    }
    float channelDbFS(int channel, float floor = silenceDbFS) const noexcept {
        const auto level = (channel == 0 ? left_ : right_) * sineCalibration;
        return level > 0.0 ? float(std::max(double(floor), 20.0 * std::log10(level))) : floor;
    }
    float channelRmsDbFS(int channel, float floor = silenceDbFS) const noexcept {
        const auto power = meanSquare_[channel == 0 ? 0 : 1];
        return power > 0.0
            ? float(std::max(double(floor), 10.0 * std::log10(power)))
            : floor;
    }
    float samplePeak(int channel) const noexcept { return peaks_[channel == 0 ? 0 : 1]; }
private:
    double coefficient_ = 0.0, left_ = 0.0, right_ = 0.0;
    double meanSquare_[2] {};
    float peaks_[2] {};
};
}
