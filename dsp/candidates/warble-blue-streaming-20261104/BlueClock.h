// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <cstddef>
#include <cmath>

namespace qnd::blue_candidate {

struct ReplayRate {
    enum Preset { hz44100 = 44100, hz48000 = 48000, hz88200 = 88200, hz96000 = 96000 };
    constexpr ReplayRate(double rate = 48000) noexcept : value(double(float(rate))) {}
    constexpr operator double() const noexcept { return value; }
    double value;
};

struct BlueClock {
    static constexpr int nativeDetectorDelay = 882;
    static constexpr int nativeGrainDelay = 1764;

    explicit constexpr BlueClock(ReplayRate rate = ReplayRate::hz48000, bool nativePhysical = false) noexcept
        : sampleRate(double(rate)), nativePhysical(nativePhysical) {}

    constexpr int dryLatency() const noexcept { return nativePhysical ? int(sampleRate * .040) : int((24 * sampleRate + 500) / 1000); }
    constexpr int referenceAdvance() const noexcept { return int(sampleRate * .040) - dryLatency(); }
    constexpr int advance() const noexcept {
        // At 96 kHz the full 40 ms to 24 ms translation would require
        // detector input that has not arrived. Advance only to its write head.
        const int requested = referenceAdvance();
        return requested < nativeDetectorDelay ? requested : nativeDetectorDelay;
    }
    constexpr int detectorDelay() const noexcept { return nativeDetectorDelay - advance(); }
    constexpr int grainDelay() const noexcept { return nativeGrainDelay - advance(); }
    constexpr int alignedGrainDelay() const noexcept { return nativeGrainDelay - referenceAdvance(); }
    constexpr int validityFade() const noexcept { return int(sampleRate * .005); }

    double sampleRate;
    bool nativePhysical{};
};

// Canonical input-activity configuration measured with the direct reference
// host. The declared VST tail is separate from this observed callback gate.
// Other host block sizes have not yet qualified an equivalent schedule.
class NativeInputClock {
public:
    static constexpr int blockFrames = 256;

    void begin(float left, float right) noexcept {
        replay_ = 0;
        quietOnset_ = {};
        if (offset_ == 0) {
            laneSignal_ = {};
            active_ = !quiet_;
        }
        const std::array<float, 2> input{left, right};
        for (std::size_t lane = 0; lane < 2; ++lane) {
            if (input[lane] != 0) {
                quietOnset_[lane] = knownQuiet_[lane];
                knownQuiet_[lane] = false;
                laneSignal_[lane] = true;
            }
        }
        if (left != 0 || right != 0) {
            if (!active_) {
                active_ = true;
                replay_ = offset_;
            }
        }
    }

    void observePhysical(std::size_t channel, float wet, int replayOffset = -1) noexcept {
        const int offset = replayOffset >= 0 ? replayOffset : offset_;
        physicalBlock_[offset][channel] = wet;
    }

    void draw() noexcept {
        for (auto& value : noise_) {
            random_ = 214013u * random_ + 2531011u;
            value = (int((random_ >> 16) & 32767) - 16384) * 1e-16;
        }
    }

    void end() noexcept {
        if (++offset_ == blockFrames) {
            for (std::size_t lane = 0; lane < 2; ++lane)
                if (!laneSignal_[lane]) knownQuiet_[lane] = true;
            if (active_) {
                float sum = 0;
                for (std::size_t lane = 0; lane < 2; ++lane)
                    for (int frame = 0; frame < blockFrames; frame += 32)
                        sum += std::abs(physicalBlock_[frame][lane]);
                const float mean = sum / float(2 * (blockFrames / 32));
                quiet_ = mean <= 1e-6f;
            }
            offset_ = 0;
        }
    }

    bool active() const noexcept { return active_; }
    void setReplaying(bool value) noexcept { replaying_ = value; }
    bool quietOnset(std::size_t channel) const noexcept { return quietOnset_[channel] && !replaying_; }
    int replayFrames() const noexcept { return replay_; }
    int blockOffset() const noexcept { return offset_; }
    double noise(std::size_t channel) const noexcept { return noise_[channel]; }

private:
    std::array<double, 2> noise_{};
    std::uint32_t random_{1};
    int offset_{}, replay_{};
    bool active_{}, quiet_{true}, replaying_{};
    std::array<std::array<float, 2>, blockFrames> physicalBlock_{};
    std::array<bool, 2> laneSignal_{}, knownQuiet_{}, quietOnset_{};
};

} // namespace qnd::blue_candidate
