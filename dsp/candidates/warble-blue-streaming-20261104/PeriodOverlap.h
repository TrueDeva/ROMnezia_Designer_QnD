// SPDX-License-Identifier: MIT
#pragma once

#include "BlueClock.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace qnd::blue_candidate {

// Chromatic, no-formant shifter. Requests run on the causal Blue clock.
// The current ring turn fills as input arrives. Wrapped tails use history.
class PeriodOverlap {
public:
    static constexpr int dryLatency = BlueClock{}.dryLatency();
    static constexpr int sourceDelay = BlueClock{}.grainDelay();

    struct Request {
        double period;
        double correctionCents;
        bool valid;
        bool alignGrains{};
        bool alignPhasePreview{};
        bool restartAlignedGrains{};
        bool moveToAlignedTap{};
    };

    struct Sample {
        double wet;
        double dry;
        double weight;
        bool needsFallback;
        double grainPhaseInput;

        double mixed() const noexcept { return dry + weight * (wet - dry); }

        // This is a wet voice with its own unvoiced transition. Hosts blend
        // it with the separate fixed-latency dry sample for Mix and bypass.
        double phaseMatchedWet() const noexcept {
            return grainPhaseInput + weight * (wet - grainPhaseInput);
        }
    };

    explicit PeriodOverlap(ReplayRate rate = ReplayRate::hz48000, bool physicalClock = false) noexcept
        : clock_(rate, physicalClock), grainDelay_(physicalClock ? BlueClock::nativeGrainDelay : clock_.grainDelay()), physicalClock_(physicalClock) {
        constexpr double pi = 3.14159265358979323846;
        for (std::size_t i = 0; i < 256; ++i)
            taper_[i] = i < 128 ? 1.0 : 0.5 - 0.5 * std::cos(double(i) * pi / 128.0);
    }

    bool supports(double period) const noexcept {
        // Native validity is supplied by the detector's integer limits.
        if (physicalClock_) return period > 0 && std::isfinite(period);
        // The authored fallback retains its separate frequency guard.
        return period >= clock_.sampleRate / 1000 - 1e-9 &&
               period <= clock_.sampleRate / 50 + 1e-9;
    }

    void prime(double input) noexcept {
        write(input);
        ++frame_;
    }

    void seed(double copyTimer, double overlapTimer, double weight, bool active) noexcept {
        copyTimer_ = copyTimer;
        overlapTimer_ = overlapTimer;
        weight_ = weight;
        active_ = active;
    }

    Sample tick(double input, Request request) noexcept {
        write(input);
        fillArrivedSamples();
        const bool fits = supports(request.period);
        const bool active = request.valid && fits && std::isfinite(request.correctionCents);
        // The upper-route vote can arrive after the hidden overlap has
        // started. Restart the placement clock before that voice fades in.
        const bool firstActiveSample = active && (!active_ || request.restartAlignedGrains);
        if (firstActiveSample) {
            grainDelay_ = physicalClock_ ? BlueClock::nativeGrainDelay : (request.alignGrains ? clock_.alignedGrainDelay() : clock_.grainDelay());
            copyTimer_ = overlapTimer_ = 1.0;
            placementsUsed_ = 0;
            latest_.count = 0;
            if (pendingUsed_ == 0)
                arenaNext_ = 0;
        }
        // On an established return, keep the overlap clock and the existing
        // placements. Only subsequent copies read from the aligned tap.
        if (request.moveToAlignedTap)
            grainDelay_ = clock_.alignedGrainDelay();
        active_ = active;
        weight_ = active ? 1.0 : weight_ - 1.0 / clock_.validityFade();
        bool storageReady = true;
        if (weight_ > 0) {
            copyTimer_ -= 1;
            overlapTimer_ -= 1;
            if (copyTimer_ <= 0 && fits)
                storageReady = copy(request.period);
            if (storageReady && overlapTimer_ <= 0 && latest_.count > 1) {
                // Acquisition places the first grain on the unity clock,
                // even when Speed 100 already requests nonzero correction.
                const double reciprocal = active && !firstActiveSample
                    ? 1.0 / std::pow(2.0, request.correctionCents * (1.0 / 1200.0)) : 1.0;
                storageReady = place(reciprocal);
            }
        }
        const double dry = input_[index(frame_ - clock_.dryLatency())];
        // Finish the previous grain release on its own tap before using the
        // aligned phase input for a provisional acquisition.
        const int phaseDelay = request.alignPhasePreview && weight_ <= 0
            ? clock_.alignedGrainDelay() : grainDelay_;
        const double grainPhaseInput = input_[index(frame_ - phaseDelay)];
        const double wet = renderPlacements();
        ++frame_;
        return {wet, dry, storageReady ? std::max(0.0, weight_) : 0.0,
                !storageReady || (request.valid && !active), grainPhaseInput};
    }

private:
    static constexpr std::size_t ringSize = 4096;
    // A copy remains addressable through its last placement. With a maximum
    // period of 1920, that takes at most three periods. Copy spacing pays for
    // each pair of periods in the arena, so 16K slots cover the normal interval.
    static constexpr std::size_t arenaSize = 16384;
    // Placement and arena guards keep retained storage bounded. Wider
    // correction histories require separate capacity qualification.
    static constexpr std::size_t maxPlacements = 96;
    static constexpr std::size_t maxPending = 8;
    static std::size_t index(std::int64_t frame) noexcept {
        return static_cast<std::size_t>(frame) & (ringSize - 1);
    }

    void write(double input) noexcept {
        const auto slot = index(frame_);
        input_[slot] = residual_[slot] = input;
    }

    bool copy(double period) noexcept {
        const double length = physicalClock_ ? std::min(2 * period, 4096.0) : 2 * period;
        const int count = static_cast<int>(length);
        if (pendingUsed_ == pending_.size() || !arenaAvailable(count)) {
            copyTimer_ = 1;
            return false;
        }
        copyPhase_ = copyTimer_;
        copyPeriod_ = period;
        const double step = 256 / length;
        const int requested = static_cast<int>(std::ceil(length));
        const int fresh = std::min(requested, BlueClock::nativeGrainDelay + 1);
        Copy grain{{arenaNext_, count}, frame_ - grainDelay_, fresh, 0, step, -copyPhase_ * step};
        latest_ = grain.data;
        arenaNext_ += count;
        copyTimer_ += period;

        fillFresh(grain);
        if (grain.filled < fresh)
            pending_[pendingUsed_++] = grain;
        if (fresh < requested) {
            // The native reader wraps to the previous ring turn beyond its
            // write head. Those samples already exist on Blue's clock.
            double phase = grain.phase;
            for (int i = grain.filled; i < fresh; ++i)
                phase += step;
            for (int i = fresh; i < requested; ++i) {
                writeGrainSample(grain, i, grain.source + i - std::int64_t(ringSize), phase);
                phase += step;
            }
        }
        return true;
    }

    struct Grain {
        std::uint64_t storage{};
        int count{};
    };

    struct Copy {
        Grain data;
        std::int64_t source{};
        int fresh{}, filled{};
        double step{}, phase{};
    };

    void writeGrainSample(const Copy& grain, int position, std::int64_t source, double phase) noexcept {
        const double lookup = std::min(256.0, phase);
        const auto left = static_cast<std::size_t>(lookup);
        const double weight = taper_[left] + (lookup - double(left)) * (taper_[left + 1] - taper_[left]);
        auto& residual = residual_[index(source)];
        const double sample = residual * weight;
        // The rounded-up sample affects the residual, while unity-rate
        // placement uses only the rounded-down grain length.
        if (position < grain.data.count)
            arena_[(grain.data.storage + position) & (arenaSize - 1)] = sample;
        residual -= sample;
    }

    void fillFresh(Copy& grain) noexcept {
        while (grain.filled < grain.fresh && grain.source + grain.filled <= frame_) {
            writeGrainSample(grain, grain.filled, grain.source + grain.filled, grain.phase);
            grain.phase += grain.step;
            ++grain.filled;
        }
    }

    void fillArrivedSamples() noexcept {
        // A newer copy may share future samples with an older copy. Apply
        // both tapers in copy order when the source sample arrives.
        std::size_t live = 0;
        for (std::size_t i = 0; i < pendingUsed_; ++i) {
            auto& grain = pending_[i];
            fillFresh(grain);
            if (grain.filled < grain.fresh)
                pending_[live++] = grain;
        }
        pendingUsed_ = live;
    }

    bool arenaAvailable(int count) const noexcept {
        auto oldest = arenaNext_;
        for (std::size_t i = 0; i < placementsUsed_; ++i)
            oldest = std::min(oldest, placements_[i].storage);
        for (std::size_t i = 0; i < pendingUsed_; ++i)
            oldest = std::min(oldest, pending_[i].data.storage);
        return arenaNext_ + count - oldest <= arenaSize;
    }

    bool place(double reciprocal) noexcept {
        if (placementsUsed_ == placements_.size())
            return false;
        const double offset = copyPhase_ - overlapTimer_;
        const int whole = static_cast<int>(std::floor(offset));
        const double f = offset - whole;
        const int prefix = std::max(0, -whole);
        const int firstTap = std::max(1, whole);
        const int lastTap = std::max(3, whole + 3);
        for (std::size_t i = 0; i < pendingUsed_; ++i) {
            const auto& grain = pending_[i];
            if (grain.data.storage == latest_.storage &&
                std::max(firstTap, grain.filled + 1) <= std::min({lastTap, grain.fresh, grain.data.count})) {
                // A missed placement can leave the overlap clock behind.
                // Restart on the next frame and use the causal phase tap here.
                overlapTimer_ = 1;
                return false;
            }
        }
        const double previous = f - 1, next = f + 1, later = f - 2;
        const double a = (previous * f) * (later * (-1.0 / 6.0));
        const double b = (previous * next) * (later * 0.5);
        const double c = ((next * f) * later) * -0.5;
        const double d = ((next * f) * previous) * (1.0 / 6.0);
        placements_[placementsUsed_++] = {frame_, latest_.storage, latest_.count, std::max(0, whole), prefix,
                                           overlapTimer_, a, b, c, d};
        overlapTimer_ += copyPeriod_ * reciprocal;
        return true;
    }

    struct Placement {
        std::int64_t start;
        std::uint64_t storage;
        int count, first, prefix;
        double timer, a, b, c, d;
    };

    double grainAt(const Placement& placement, int index) const noexcept {
        if (index <= 0 || index > placement.count)
            return 0;
        // At output time the cubic taps are near the destination offset in
        // the grain, so even the tail's latest needed tap has already arrived.
#ifndef NDEBUG
        for (std::size_t i = 0; i < pendingUsed_; ++i) {
            const auto& grain = pending_[i];
            assert(placement.storage != grain.data.storage || index <= grain.filled || index > grain.fresh);
        }
#endif
        return arena_[(placement.storage + index - 1) & (arenaSize - 1)];
    }

    double renderPlacements() noexcept {
        double sum = 0;
        std::size_t live = 0;
        for (std::size_t slot = 0; slot < placementsUsed_; ++slot) {
            const auto& p = placements_[slot];
            const int elapsed = static_cast<int>(frame_ - p.start);
            const int i = p.first + elapsed - p.prefix;
            if (elapsed < p.prefix)
                sum += (elapsed - p.timer) * (grainAt(p, 1) / (p.prefix - p.timer));
            else if (i < p.count - 1)
                sum = ((p.d * grainAt(p, i + 3) + sum) + p.c * grainAt(p, i + 2)) +
                      (p.a * grainAt(p, i) + p.b * grainAt(p, i + 1));
            else
                continue;
            placements_[live++] = p;
        }
        placementsUsed_ = live;
        return sum;
    }

    BlueClock clock_;
    int grainDelay_;
    bool physicalClock_{};
    std::array<double, ringSize> input_{}, residual_{};
    std::array<double, arenaSize> arena_{};
    std::array<Placement, maxPlacements> placements_{};
    std::array<double, 258> taper_{};
    std::array<Copy, maxPending> pending_{};
    Grain latest_;
    std::uint64_t arenaNext_{};
    std::size_t placementsUsed_{}, pendingUsed_{};
    std::int64_t frame_{};
    double copyTimer_{1}, overlapTimer_{1}, copyPeriod_{}, copyPhase_{}, weight_{};
    bool active_{};
};

} // namespace qnd::blue_candidate
