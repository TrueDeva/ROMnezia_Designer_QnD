// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>

namespace qnd::mitfx {
enum class EqMode { Graphic8, Parametric5 };
enum class EqSlope { Db12, Db24 };
struct EqBell {
    bool enabled{true};
    float frequency{1000.f}, gainDb{}, q{.70710678f};
};
struct EqCut {
    bool enabled{false};
    float frequency{40.f}, q{.70710678f};
    EqSlope slope{EqSlope::Db12};
};
struct EqualizerParameters {
    bool enabled{false};
    EqMode mode{EqMode::Graphic8};
    std::array<float,8> graphicDb{}; // -12 .. +12 dB at graphicFrequencies
    EqCut highPass{};
    std::array<EqBell,3> bells{{{true,250.f,0.f,.70710678f},
                               {true,1000.f,0.f,.70710678f},
                               {true,4000.f,0.f,.70710678f}}};
    EqCut lowPass{false,16000.f,.70710678f,EqSlope::Db12};
    float outputDb{}; // -12 .. +12 dB, independent of mode
};

// Independent MIT stereo EQ, summed layer stream, no block buffering.
// Caller serializes controls/audio. No allocations, locks or I/O in any method.
class Equalizer {
public:
    inline static constexpr std::array<float,8> graphicFrequencies{63,125,250,500,1000,2000,4000,8000};
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(const EqualizerParameters&) noexcept;
    const EqualizerParameters& parameters() const noexcept { return requested_; }
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    static EqualizerParameters sanitize(EqualizerParameters) noexcept;
    // First 75%: Q .3..2; final 25%: Q 2..8. Logarithmic within each region.
    static float bellQFromNormalized(float) noexcept;
    static float normalizedFromBellQ(float) noexcept;
    // Requested steady-state response, including output/enable; not fade state.
    static double responseDb(const EqualizerParameters&,double sampleRate,double frequency) noexcept;
private:
    using Coefficients=std::array<double,5>;
    struct Kernel { std::array<Coefficients,8> c{}; std::size_t count{}; };
    struct Bank {
        Kernel kernel{};
        std::array<std::array<std::array<double,2>,8>,2> state{};
        std::array<double,2> process(double,double) noexcept;
    };
    struct Ramp {
        double value{},target{},step{}; std::size_t remaining{};
        void set(double,std::size_t) noexcept;
        double next() noexcept;
        void snap(double x) noexcept { value=target=x;step=0;remaining=0; }
    };
    static Kernel design(const EqualizerParameters&,double) noexcept;
    static bool same(const Kernel&,const Kernel&) noexcept;
    static bool sameDesign(const EqualizerParameters&,const EqualizerParameters&) noexcept;
    void beginTransition() noexcept;
    EqualizerParameters requested_{};
    Kernel desired_{};
    std::array<Bank,2> banks_{};
    Ramp enable_{},output_{};
    double sampleRate_{44100.};
    std::size_t fadeFrames_{882},remaining_{};
    unsigned active_{};
    bool prepared_{};
};
}
