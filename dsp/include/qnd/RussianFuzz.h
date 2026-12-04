// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
namespace qnd::mitfx {
struct RussianFuzzParameters {
    bool enabled{false};
    float sustain{.65f}; // 0..1; gain/distortion, not envelope release time.
    float tone{.5f};     // 0 = bass/dark, 1 = treble/bright.
    float outputDb{-12}; // Wet-only output, -36..+12 dB.
    float mix{1};        // Linear dry/wet, 0..1.
};
// Independent family-inspired fuzz, not an exact pedal/circuit simulation.
// Fixed 4x oversampling; constant 18-frame latency INCLUDING dry/bypass.
// All operations allocate nothing. Caller serializes controls/audio/reset.
class RussianFuzz {
public:
    static constexpr std::size_t latencyFrames=18;
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(RussianFuzzParameters) noexcept;
    const RussianFuzzParameters& parameters() const noexcept {return requested_;}
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    static RussianFuzzParameters sanitize(RussianFuzzParameters) noexcept;
private:
    enum class FirOutput { Full, Centre, StoreOnly };
    struct Fir {std::array<double,25> history{};std::size_t cursor{};
        double tick(double,const std::array<double,25>&,FirOutput) noexcept;};
    struct Channel {
        Fir upOuter,upInner,downInner,downOuter;
        std::array<float,latencyFrames> dry{};
        double hpInput{},hpOutput{},preLow{},interLow{},toneLow{},toneHighLow{},dcInput{},dcOutput{};
    };
    struct Ramp {double value{},target{},step{};std::size_t remaining{};
        void snap(double x) noexcept {value=target=x;step=0;remaining=0;}
        void set(double,std::size_t) noexcept;double next() noexcept;};
    void update(bool snap) noexcept;
    double wet(Channel&,double,double,double) noexcept;
    RussianFuzzParameters requested_{};
    std::array<Channel,2> channels_{};
    std::array<double,25> fir_{};
    Ramp drive_,tone_,output_,mix_;
    double rate_{48000},hpPole_{},prePole_{},interPole_{},bassPole_{},treblePole_{},dcPole_{};
    std::size_t rampFrames_{960},dryCursor_{};
    bool prepared_{};
};
}
