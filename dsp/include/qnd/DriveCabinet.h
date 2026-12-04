// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>

namespace qnd::mitfx {

enum class Cabinet { None, Open1x12, Closed2x12, Stack4x12 };

struct DriveCabinetParameters {
    bool enabled{false};
    bool driveEnabled{true};
    float gainDb{24.f};       // 0 .. 36 dB, before saturation
    float outputDb{-12.f};   // -36 .. +12 dB, wet path only
    float bassDb{0.f}, midDb{0.f}, trebleDb{0.f}; // -12 .. +12 dB
    Cabinet cabinet{Cabinet::Closed2x12};
    float microphone{0.5f};  // 0 = center/bright, 1 = edge/dark
    float mix{1.f};          // linear dry/wet; zero settles to exact dry
};

// One stereo layer stream. Call prepare off-thread. All subsequent methods
// are bounded and allocation-free. Parameter changes and process must be
// serialized by the caller; this class does not own atomics or host state.
class DriveCabinet {
public:
    // Reject invalid rates without changing the existing configuration.
    bool prepare(double sampleRate) noexcept;
    // Clear all history and snap to the most recently requested parameters.
    void reset() noexcept;
    void setParameters(const DriveCabinetParameters&) noexcept;
    std::array<float, 2> processSample(float left, float right) noexcept;
    // Null or exactly aliased channels are rejected without advancing state.
    void process(float* left, float* right, std::size_t frames) noexcept;
    double sampleRate() const noexcept { return sampleRate_; }
    static DriveCabinetParameters sanitize(DriveCabinetParameters) noexcept;

private:
    struct Biquad {
        std::array<double, 5> c{1., 0., 0., 0., 0.};
        std::array<double, 2> z{};
        double process(double) noexcept;
        void clear() noexcept { z = {}; }
    };
    struct Bank {
        std::array<std::array<Biquad, 9>, 2> filters{};
        std::array<double, 2> preLow{}, previous{}, dcIn{}, dcOut{};
        DriveCabinetParameters voicing{};
        void clear() noexcept;
    };
    struct Ramp {
        double value{}, target{}, step{};
        std::size_t remaining{};
        void set(double, std::size_t) noexcept;
        double next() noexcept;
        void snap(double v) noexcept { value = target = v; step = 0.; remaining = 0; }
    };
    void configure(Bank&, const DriveCabinetParameters&) noexcept;
    void beginTransition() noexcept;
    std::array<double, 2> processBank(Bank&, double, double, double) noexcept;
    static bool sameVoicing(const DriveCabinetParameters&, const DriveCabinetParameters&) noexcept;
    double sampleRate_{44100.}, preCoefficient_{}, dcCoefficient_{};
    std::size_t rampFrames_{882}, transitionRemaining_{};
    bool prepared_{};
    unsigned active_{};
    std::array<Bank, 2> banks_{};
    DriveCabinetParameters requested_{};
    Ramp gain_{}, output_{}, wet_{};
};
}
