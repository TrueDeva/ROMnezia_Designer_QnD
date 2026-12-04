// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace qnd::mitfx {
enum class BoundedShimmerVoice { Bloom, DualCloud, Vast };

struct BoundedShimmerParameters {
    bool enabled{false};
    BoundedShimmerVoice voice{BoundedShimmerVoice::Bloom};
    float mix{.4472136f}; // Split squared curve: dry 1, wet .8 at this setting.
    float returnDb{0};
    float size{.55f}; // Delay-length multiplier, not an RT60 claim.
    float diffusion{.91f};
    float feedback{0};
    float motion{1}; // Multiplier for the voice's authored motion depths.
    float pitchAmount{0}; // DualCloud feedback only; other voices are unpitched.
    float tone{0}; // -1 dark / 0 authored / +1 bright; changes existing wet LP.
    float lowCutHz{0}; // 0 selects authored 30/10 Hz; explicit range 10..1000 Hz.
};

// Independently authored bounded diffuser/grain reverb, C++17 standard library.
// prepare is off-thread; reset logically clears history in bounded time.
// Serialize controls/audio; reset, controls and audio allocate nothing.
// Dry has zero latency; the wet network runs in persistent 16-frame steps.
class BoundedShimmer {
public:
    BoundedShimmer()=default;
    BoundedShimmer(const BoundedShimmer&)=delete;
    BoundedShimmer& operator=(const BoundedShimmer&)=delete;
    BoundedShimmer(BoundedShimmer&&)=delete;
    BoundedShimmer& operator=(BoundedShimmer&&)=delete;
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(BoundedShimmerParameters) noexcept;
    const BoundedShimmerParameters& parameters() const noexcept { return requested_; }
    std::array<float, 2> processSample(float left, float right) noexcept;
    void process(float* left, float* right, std::size_t frames) noexcept;
    std::size_t delayStorageBytes() const noexcept { return memory_.capacity()*sizeof(float); }
    std::uint64_t feedbackGuardCount() const noexcept { return guardCount_; }
    std::uint64_t inputGuardCount() const noexcept { return inputGuardCount_; }
    static BoundedShimmerParameters forVoice(BoundedShimmerVoice) noexcept;
    static BoundedShimmerParameters sanitize(BoundedShimmerParameters) noexcept;
    static std::array<double, 2> mixGains(float) noexcept;
private:
    struct Ring {
        std::size_t start{}, mask{}, write{}, valid{};
        void push(std::vector<float>&, double) noexcept;
        double tap(const std::vector<float>&, std::size_t age) const noexcept;
        double linear(const std::vector<float>&, double age) const noexcept;
    };
    struct Stage {
        Ring ring;
        double nominalMs{}, relative{}, age{}, fraction{}, interpolation{}, previousRead{};
        double triangle{}, velocity{}, smoothMotion{}, rateHz{}, damping{};
        std::uint32_t random{1};
        std::size_t whole{}, countdown{}, interval{};
        void control(double sampleRate, double size, double depthMs, double rateSpread) noexcept;
        double tick(std::vector<float>&, double x, double g, bool bright) noexcept;
    };
    struct Grain {
        Ring ring;
        std::array<double, 2> phase{0, .5}, offset{};
        std::uint32_t random{1};
        double tick(std::vector<float>&, const std::array<double, 1025>&, double input,
                    double span, double base, double jitter, double increment) noexcept;
    };
    struct Ramp {
        double value{}, target{}, step{};
        std::size_t remaining{};
        void snap(double) noexcept;
        void set(double, std::size_t) noexcept;
        double next() noexcept;
    };
    struct Filter {
        double hpInput{}, hpOutput{}, low{}, firInput{}, poleOutput{};
        double highpass(double x, double a) noexcept;
        double lowpass(double x, double a) noexcept;
        double numerator(double x, double a) noexcept;
        double denominator(double x, double a) noexcept;
    };
    void processStep() noexcept;
    double bank(std::size_t index, double input, bool bright) noexcept;
    void updateMix(bool snap) noexcept;
    double guarded(double) noexcept;
    BoundedShimmerParameters requested_{};
    BoundedShimmerVoice active_{BoundedShimmerVoice::Bloom};
    std::vector<float> memory_;
    std::array<Stage, 32> stages_{};
    std::array<Ring, 2> returns_{};
    std::array<Grain, 2> grains_{};
    std::array<Filter, 3> filters_{};
    std::array<double, 1025> window_{};
    std::array<std::array<double, 16>, 2> input_{}, wet_{}, feedback_{};
    Ramp dry_{}, wetGain_{}, trim_{}, send_{}, voiceFade_{};
    double rate_{48000}, coefficient_{}, size_{.55}, diffusion_{.91}, gain_{}, motion_{1}, pitchAmount_{};
    double tone_{}, lowCut_{30};
    double hpCoefficient_{}, lpCoefficient_{}, splitCoefficient_{}, span_{};
    std::size_t cursor_{}, fadeFrames_{960};
    std::uint64_t guardCount_{},inputGuardCount_{};
    bool prepared_{};
};
}
