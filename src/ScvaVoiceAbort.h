#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace qnd {

// QnD anti-pop guard, not a replacement native allocator. SCCore 1.1.6's
// abort command requests a zero-target linear amplitude ramp (0x4080):
// 64 gain steps at two internal 32 kHz samples/step, approximately 4 ms.
// Native slot reuse can overwrite that command before it renders. We retain
// only the discarded voice's short waveform continuation, independently of
// normal TVA Release, to let this amplitude fade finish. See the abort audit.
class ScvaVoiceAbort {
public:
    explicit ScvaVoiceAbort(double sampleRate)
        : frames_(static_cast<std::size_t>(std::max(1.0,
              std::ceil(sampleRate * .004)))) {}

    // Caller supplies a copied sampler/filter and a frozen current TVA gain.
    // Preparation allocated the ring; neither admission nor mixing allocates.
    // Accumulation has no extra-voice pool to overflow under a same-frame chord.
    template<class NextSample>
    void retire(unsigned channel, float panLeft, float panRight,
                NextSample&& nextSample) noexcept {
        std::size_t i = 0;
        accumulate(channel, panLeft, panRight, frames_.size(), [&]() noexcept {
            const auto fade = 1.0f - static_cast<float>(++i)
                / static_cast<float>(frames_.size());
            return nextSample() * fade;
        });
    }

    // Overflow continuation already carries its original fade/progress.
    // It must not receive a second fade or restart at full amplitude.
    template<class NextSample>
    void accumulate(unsigned channel, float panLeft, float panRight,
                    std::size_t count, NextSample&& nextSample) noexcept {
        if (channel >= 16) return;
        count = std::min(count, frames_.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto sample = nextSample();
            auto& frame = frames_[(cursor_ + i) % frames_.size()];
            frame[channel * 2] += sample * panLeft;
            frame[channel * 2 + 1] += sample * panRight;
        }
        remaining_ = std::max(remaining_, count);
    }

    std::size_t frameCount() const noexcept { return frames_.size(); }

    template<class MixChannel>
    void mix(MixChannel&& mixChannel) noexcept {
        if (remaining_ == 0) return;
        auto& frame = frames_[cursor_];
        for (unsigned channel = 0; channel < 16; ++channel) {
            const auto left = frame[channel * 2];
            const auto right = frame[channel * 2 + 1];
            if (left != 0.0f || right != 0.0f) mixChannel(channel, left, right);
        }
        frame.fill(0.0f);
        cursor_ = (cursor_ + 1) % frames_.size();
        --remaining_;
    }

    void clear(unsigned channel) noexcept {
        if (channel >= 16) return;
        for (auto& frame : frames_) {
            frame[channel * 2] = 0.0f;
            frame[channel * 2 + 1] = 0.0f;
        }
    }

    void reset() noexcept {
        for (auto& frame : frames_) frame.fill(0.0f);
        cursor_ = remaining_ = 0;
    }

private:
    std::vector<std::array<float, 32>> frames_;
    std::size_t cursor_{}, remaining_{};
};

} // namespace qnd
