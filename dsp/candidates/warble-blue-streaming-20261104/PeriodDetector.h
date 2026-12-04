// SPDX-License-Identifier: MIT
#pragma once

#include "BlueClock.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace qnd::blue_candidate {

// Chromatic detector mapped from the 44.1, 48 and 96 kHz observations.
class PeriodDetector {
public:
    static constexpr int referenceDelay = BlueClock::nativeDetectorDelay;
    static constexpr int clockAdvance = BlueClock{}.advance();

    struct Publication {
        bool refreshed{};
        std::uint32_t word{};
        double period{-1};
        int validity{2};
        int provisionalPeriod{};
        bool cleanPhasePreview{};
    };

    explicit PeriodDetector(int inputDelay = referenceDelay,
                            ReplayRate rate = ReplayRate::hz48000,
                            bool previewCompleteCycle = false) noexcept
        : inputDelay_(std::clamp(inputDelay, 0, referenceDelay)),
          config_(rate == ReplayRate::hz44100 ? config44100 :
                  rate == ReplayRate::hz96000 ? config96000 :
                  rate == ReplayRate::hz88200 ? config88200 :
                  rate == ReplayRate::hz48000 ? config48000 : makeConfig(double(rate))),
          previewCompleteCycle_(previewCompleteCycle) {
        candidates_.fill(invalid);
    }

    Publication tick(double input) noexcept {
        delay_[cursor_] = input * 32768;
        const double source = delay_[(cursor_ + delay_.size() - inputDelay_) % delay_.size()];
        cursor_ = (cursor_ + 1) % delay_.size();
        double band = source;
        for (auto& filter : lowPass_)
            band = filter.tick(band, config_.low);
        band = highPass_.tick(band, config_.high);
        band = smooth_.tick(band, config_.smoothing);
        const double level = levelFilter_.tick(source, config_.high, false);
        levelPeak_ = std::max(levelPeak_ * config_.decay, std::abs(level));
        const bool quiet = levelPeak_ <= 10;
        if (previewCompleteCycle_)
            audibleAge_ = quiet ? 0 : std::min(audibleAge_ + 1, 2 * config_.maximum + 1);
        const bool wasHigh = highPhase_;
        std::uint32_t a = 0, b = 0;
        const double upper = positive_.tick(band, config_.decay);
        const double lower = negative_.tick(-band, config_.decay);
        if (quiet) {
            positivePhase_ = highPhase_ = true;
            positiveCount_ = negativeCount_ = 0;
        } else if (positivePhase_) {
            ++positiveCount_;
            if (band >= 0.75 * upper) {
                a = positiveCount_;
                b = negativeCount_;
                positivePhase_ = highPhase_ = false;
                positiveCount_ = negativeCount_ = 0;
            }
        } else {
            ++negativeCount_;
            if (-band >= 0.75 * lower)
                positivePhase_ = highPhase_ = true;
        }
        const bool crossing = level * previousLevel_ <= 0 && (level != 0 || previousLevel_ != 0);
        previousLevel_ = level;
        const int lag = (config_.levelLag ? config_.levelLag : config_.refresh) & 1023;
        if (lag) {
            crossings_ += int(crossing) - int(levelSigns_[signCursor_]);
            levelSigns_[signCursor_] = crossing;
            signCursor_ = (signCursor_ + 1) % lag;
        } else crossings_ = 0;

        stamp_ = (stamp_ + 1) & 1023;
        Publication result;
        if ((wasHigh && !highPhase_) || refreshAge_ > config_.refresh) {
            // Counter overflow carries into the next field before decoding.
            const auto word = (std::uint32_t(stamp_) << 22) + (b << 12) + (a << 2) +
                              (crossings_ > 30 ? 2u : 0u) + std::uint32_t(quiet);
            result = consume(word);
            positive_.setPeriod(result.period, config_.unvoicedLimit);
            negative_.setPeriod(result.period, config_.unvoicedLimit);
            refreshAge_ = 0;
        }
        ++refreshAge_;
        return result;
    }

private:
    static constexpr int invalid = 1023;
    using Taps = std::array<double, 5>;
    struct Config {
        int minimum, maximum, refresh, unvoicedLimit;
        double decay;
        Taps low, high, smoothing;
        int levelLag{}; // Zero retains the historical equal-refresh configuration.
    };
    static constexpr Config config48000{48, 960, 288, 480, 0.9928199810947334,
        {0.0025119149436362183, 0.005023829887272437, 0.0025119149436362183,
         1.8533072579182959, -0.8633549176928409},
        {0.9950602774072217, -1.9901205548144434, 0.9950602774072217,
         1.9900961538062976, -0.9901449558225894},
        {0.006502518659224337, 0.006502518659224337, 0, 0.9869949626815514, 0}};
    static constexpr Config config44100{44, 882, 264, 441, 0.9921875,
        {0.002957553204124263, 0.005915106408248526, 0.002957553204124263,
         1.840379210062569, -0.8522094228790662},
        {0.9946246073018269, -1.9892492146036538, 0.9946246073018269,
         1.9892203195482632, -0.9892781096590445},
        {0.007073522215301396, 0.007073522215301396, 0, 0.9858529555693972, 0}};
    static constexpr Config config96000{96, 1920, 576, 960, 0.9964035232247692,
        {0.0006505978102382622, 0.0013011956204765243, 0.0006505978102382622,
         1.9265663611111623, -0.9291687523521153},
        {0.9975270810721835, -1.995054162144367, 0.9975270810721835,
         1.995048046806994, -0.9950602774817396},
        {0.0032618296787041423, 0.0032618296787041423, 0, 0.9934763406425917, 0}};

    static constexpr Config config88200{88, 1764, 529, 882, 0.9960860906568267,
        {0.0007683218054926435, 0.001536643610985287, 0.0007683218054926435, 1.9200783248437385, -0.923151612065709},
        {0.9973086821005902, -1.9946173642011804, 0.9973086821005902, 1.9946101209960287, -0.9946246074063322},
        {0.0035492693129355202, 0.0035492693129355202, 0, 0.9929014613741288, 0}};

    static Config makeConfig(double rate) noexcept {
        constexpr double pi = 3.14159265358979323846;
        constexpr double damping = 1.414213562373095;
        const auto biquad = [&](double frequency, bool high) {
            const double k = std::tan((frequency * pi) / rate);
            const double square = k * k, d = k * damping;
            const double inverse = 1.0 / ((d + 1.0) + square);
            const double feed = high ? inverse : inverse * square;
            return Taps{feed, high ? inverse * -2.0 : (inverse + inverse) * square,
                        feed, ((1.0 - square) + (1.0 - square)) * inverse,
                        -(((1.0 - d) + square) * inverse)};
        };
        const double k = std::tan((100.0 * pi) / rate);
        const int whole = int(rate);
        return Config{whole / 1000, whole / 50, int(rate * .006), int(rate * .010),
                      std::pow(.9921875, 44100.0 / rate), biquad(793.7, false), biquad(53.5, true),
                      Taps{k / (1.0 + k), k / (1.0 + k), 0.0, (1.0 - k) / (k + 1.0), 0.0},
                      (whole * 6) / 1000};
    }

    struct Filter {
        double x1{}, x2{}, y1{}, y2{};

        double tick(double input, const Taps& taps, bool clip = true) noexcept {
            const auto tidy = [](double v) { return std::abs(v) < 1e-11 ? 0.0 : v; };
            if (clip) {
                x1 = tidy(x1);
                x2 = tidy(x2);
            }
            const double feedback = y1 * taps[3] + y2 * taps[4];
            const double output = (feedback + x2 * taps[2]) + (x1 * taps[1] + input * taps[0]);
            x2 = x1;
            x1 = input;
            y2 = y1;
            y1 = clip ? tidy(output) : output;
            return y1;
        }
    };

    struct Envelope {
        enum class State { seeking, holding, rearming };
        State state{State::seeking};
        double previous{}, reference{}, segmentPeak{}, peak{}, retain{0.9};
        std::uint32_t run{}, age{}, limit{441};

        void setPeriod(double period, int unvoicedLimit) noexcept {
            limit = period > 0 ? std::uint32_t(0.85 * period) : std::uint32_t(unvoicedLimit);
            retain = period > 0 ? 1.0 : 0.8;
        }

        double tick(double sample, double decay) noexcept {
            const double before = previous;
            previous = sample;
            peak *= decay;
            if (peak < 1e-11)
                peak = 0;
            if (sample > 0) {
                if (age <= limit)
                    ++age;
                else if (state == State::holding)
                    state = State::rearming;
                if (state == State::rearming && sample > before) {
                    reference = peak;
                    state = State::seeking;
                }
                if (sample > reference)
                    state = State::seeking;
                if (state == State::seeking) {
                    segmentPeak = std::max(segmentPeak, sample);
                    peak = std::max(peak, sample);
                }
                ++run;
            } else {
                if (before > 0) {
                    if (segmentPeak > reference) {
                        age = run;
                        state = State::holding;
                        reference = segmentPeak * retain;
                    }
                    segmentPeak = 0;
                    run = 0;
                }
                if (age > limit) {
                    reference = peak;
                    state = State::seeking;
                } else {
                    ++age;
                }
            }
            return std::max(peak, reference);
        }
    };

    static bool close(int sample, int reference) noexcept {
        return std::abs(sample - reference) < reference / 8;
    }

    bool withinBounds(int sample) const noexcept {
        return sample >= config_.minimum && sample <= config_.maximum;
    }

    bool inRange(int sample) const noexcept { return sample != invalid && withinBounds(sample); }

    void pushFields(int a, int b) noexcept {
        previous_ = bank_;
        bank_ = (bank_ + 1) & 3;
        const auto& prior = families_[previous_];
        const int straight = a + b;
        const int crossed = a + prior[0];
        families_[bank_] = {b, straight, crossed, straight + prior[1], crossed + prior[2]};
    }

    int bootstrap() noexcept {
        const auto& now = families_[bank_];
        const auto& prior = families_[previous_];
        const bool straight = close(now[1], prior[1]);
        const bool crossed = close(now[2], prior[2]);
        dualMatch_ = straight && crossed;
        if (!straight && !crossed)
            return invalid;
        family_ = straight ? 1 : 2;
        streak_ = 0;
        return now[family_];
    }

    int continuePeriod(int period) noexcept {
        const auto& now = families_[bank_];
        const auto& prior = families_[previous_];
        const int alternate = 3 - family_;
        const bool shortMatch = close(now[family_], period);
        const bool otherMatch = close(now[alternate], period);
        const int longer = family_ + 2;
        const bool longMatch = close(now[longer], period);
        const bool stableLong = close(now[longer], prior[longer]);
        if (shortMatch)
            ++count_;
        if (shortMatch || otherMatch) {
            family_ = shortMatch ? family_ : alternate;
            streak_ = 0;
            return now[family_];
        }
        if (longMatch) {
            // Native's stable-long fallback returns the short family without
            // adding confidence or clearing its streak. The following short
            // match owns that reset.
            if (stableLong && streak_ > 2)
                return now[family_];
            if (!stableLong) {
                streak_ = 0;
                return now[longer];
            }
            ++streak_;
            return now[longer];
        }
        if (!close(now[alternate + 2], period))
            return invalid;
        ++streak_;
        family_ = alternate;
        return now[family_ + 2];
    }

    void pushPeriod(int period, bool clear = false) noexcept {
        if (clear) {
            candidates_.fill(invalid);
            slot_ = 31;
        }
        slot_ = (slot_ + 1) & 31;
        candidates_[slot_] = period;
        following_ = period != invalid;
    }

    Publication consume(std::uint32_t word) noexcept {
        const int timestamp = int(word >> 22);
        const int interval = (timestamp - timestamp_) & 1023;
        timestamp_ = timestamp;
        const int a = int((word >> 12) & 1023);
        const int b = int((word >> 2) & 1023);
        const bool hasFields = a + b != 0;
        const int prior = candidates_[slot_];
        bool activity = (word & 2u) != 0;
        if (word & 1u) {
            if (prior != invalid)
                pushPeriod(invalid);
            following_ = activity = false;
        } else if (activity) {
            if (prior == invalid) {
                following_ = false;
            } else {
                int period = invalid;
                if (following_) {
                    if (hasFields)
                        pushFields(a, b);
                    period = continuePeriod(prior);
                    if (inRange(period)) {
                        rejected_ = 0;
                        activity = false;
                    } else {
                        ++rejected_;
                        period = invalid;
                        if (hasFields) {
                            bank_ = (bank_ + 3) & 3;
                            previous_ = (bank_ + 3) & 3;
                        }
                    }
                }
                pushPeriod(period);
            }
        } else if (hasFields) {
            pushFields(a, b);
            bool continuation = prior != invalid;
            int period = continuation && dualMatch_ ? continuePeriod(prior) : bootstrap();
            if (!continuation) {
                period = inRange(period) ? period : invalid;
                rejected_ = 0;
            } else if (inRange(period)) {
                rejected_ = 0;
            } else {
                continuation = false;
                const bool early = elapsed_ < config_.maximum;
                if (early || rejected_ < 6) {
                    period = bootstrap();
                    if (!withinBounds(period))
                        period = early ? invalid : 0;
                } else {
                    period = invalid;
                }
                rejected_ = inRange(period) ? 0 : rejected_ + 1;
            }
            if (period && (period != invalid || prior != invalid))
                pushPeriod(period, !continuation && !close(period, prior));
            else
                following_ = false;
        }

        Publication result{true, word, -1, activity ? 1 : 2};
        if (candidates_[slot_] == invalid) {
            // A full phase cycle can preview the unshifted wet tap before
            // bootstrap finds a matching pair. Require a recent clean onset
            // and two substantial halves. Candidate history stays unchanged.
            const int cycle = a + b;
            if (previewCompleteCycle_ && (word & 3u) == 0 &&
                inRange(cycle) && 4 * std::min(a, b) >= cycle &&
                audibleAge_ <= 2 * cycle && crossings_ <= 2) {
                result.provisionalPeriod = cycle;
                result.cleanPhasePreview = true;
            }
            elapsed_ = count_ = 0;
            return result;
        }
        if (!activity && inRange(candidates_[slot_]))
            result.provisionalPeriod = candidates_[slot_];
        // Native uses unsigned 32-bit ADD/INC and unsigned threshold tests.
        // Saturating these histories loses the native counter-wrap behavior.
        elapsed_ += std::uint32_t(interval);
        ++count_;
        if (count_ >= 5 || elapsed_ >= config_.maximum) {
            int sum = 0, size = 0;
            while (size < 16) {
                const int period = candidates_[(slot_ - size) & 31];
                if (period == invalid)
                    break;
                ++size;
                sum += period;
                if (sum > config_.maximum)
                    break;
            }
            result.period = double(sum) / size;
            result.validity = 0;
        }
        return result;
    }

    int inputDelay_;
    Config config_;
    bool previewCompleteCycle_;
    std::array<double, referenceDelay + 1> delay_{};
    std::size_t cursor_{}, signCursor_{};
    std::array<bool, 1024> levelSigns_{};
    std::array<Filter, 3> lowPass_{};
    Filter highPass_, smooth_, levelFilter_;
    Envelope positive_, negative_;
    double levelPeak_{}, previousLevel_{};
    bool positivePhase_{true}, highPhase_{};
    std::uint32_t positiveCount_{}, negativeCount_{};
    int crossings_{}, stamp_{}, refreshAge_{}, audibleAge_{};
    // Each entry contains the last half-cycle, two short sums and two long sums.
    std::array<std::array<int, 5>, 4> families_{};
    std::array<int, 32> candidates_{};
    int bank_{}, previous_{}, slot_{31}, family_{1}, timestamp_{1};
    std::uint32_t streak_{}, rejected_{}, count_{}, elapsed_{};
    bool following_{}, dualMatch_{};
};

} // namespace qnd::blue_candidate
