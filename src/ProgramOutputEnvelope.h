#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace qnd {
// Audio-thread-only handoff. The outgoing graph shares controls with the
// incoming program, so fade its last audible output instead of rendering it
// after its controls have changed.
class ProgramOutputEnvelope {
public:
    static int framesForRate(double rate) noexcept {
        return int(std::clamp(std::round(rate * .006), 2.0, double(historyCapacity / 2)));
    }

    void reset() noexcept {
        available_ = 0;
        fadeOutLength_ = 0;
        fadeInPosition_ = fadeInLength_;
    }

    void process(float* left, float* right, int count, std::uint64_t requested,
                 std::uint64_t rendered, int fadeFrames) noexcept {
        if (requested != requested_) {
            requested_ = requested;
            startFade(fadeFrames);
        }
        const bool ready = rendered == requested;
        int frame = 0;
        for (; frame < count && (fadeOutPosition_ < fadeOutLength_
                                  || (ready && fadeInPosition_ < fadeInLength_)); ++frame) {
            const float incoming = ready ? smooth(fadeInPosition_, fadeInLength_) : 0.f;
            const float outgoing = std::min(1.f - incoming, 1.f - smooth(fadeOutPosition_, fadeOutLength_));
            const auto back = std::min(fadeOutPosition_, available_ - 1);
            const auto source = (anchor_ - 1 - std::size_t(back)) & historyMask;
            left[frame] = incoming * left[frame] + outgoing * history_[0][source];
            right[frame] = incoming * right[frame] + outgoing * history_[1][source];
            if (fadeOutPosition_ < fadeOutLength_) ++fadeOutPosition_;
            if (ready && fadeInPosition_ < fadeInLength_) ++fadeInPosition_;
        }
        if (!ready) {
            std::fill_n(left + frame, count - frame, 0.f);
            std::fill_n(right + frame, count - frame, 0.f);
        }
        remember(left, right, count);
    }

private:
    static constexpr int historyCapacity = 4096;
    static constexpr std::size_t historyMask = historyCapacity - 1;

    static float smooth(int position, int length) noexcept {
        if (position >= length - 1) return 1.f;
        const float phase = float(position) / float(length - 1);
        return phase * phase * (3.f - 2.f * phase);
    }

    void startFade(int frames) noexcept {
        bool audible = false;
        // Check the recent output, including a possible waveform zero
        // crossing. Silent recall retains the exact attack of the next note.
        for (int i = 0; i < std::min(available_, 32) && !audible; ++i) {
            const auto frame = (cursor_ - 1 - std::size_t(i)) & historyMask;
            audible = std::abs(history_[0][frame]) > 1.e-8f || std::abs(history_[1][frame]) > 1.e-8f;
        }
        anchor_ = cursor_;
        fadeOutLength_ = audible ? std::max(2, std::min(available_, frames)) : 0;
        fadeOutPosition_ = fadeInPosition_ = 0;
        fadeInLength_ = audible ? frames : 0;
    }

    void remember(const float* left, const float* right, int count) noexcept {
        const auto kept = std::size_t(std::min(count, historyCapacity));
        const auto first = std::min(kept, historyCapacity - cursor_);
        const auto copy = [kept, first, count, this](const float* input, auto& history) {
            const auto* start = input + count - kept;
            std::copy_n(start, first, history.data() + cursor_);
            std::copy_n(start + first, kept - first, history.data());
        };
        copy(left, history_[0]);
        copy(right, history_[1]);
        cursor_ = (cursor_ + kept) & historyMask;
        available_ = std::min(historyCapacity, available_ + count);
    }

    std::array<std::array<float, historyCapacity>, 2> history_{};
    std::uint64_t requested_ = 0;
    std::size_t cursor_ = 0, anchor_ = 0;
    int available_ = 0;
    int fadeOutLength_ = 0, fadeOutPosition_ = 0;
    int fadeInLength_ = 0, fadeInPosition_ = 0;
};
}
