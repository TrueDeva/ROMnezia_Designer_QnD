// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <vector>

namespace qnd::mitfx {

struct BlueBlackChannelParameters {
    float rateHz{.8f};
    float depth{.5f};
    float eq{.65f};
    float level{1.f};
};

struct BlueBlackChorusParameters {
    bool enabled{false};
    bool linked{true};
    float amount{.75f};
    std::array<BlueBlackChannelParameters,2> channel{};
};

// Independently authored circuit-inspired candidate: one mono wet path per
// channel, with separate histories. prepare allocates off-thread; the caller
// serializes prepare, controls, process and reset. Dry latency is zero.
class BlueBlackChorus {
public:
    BlueBlackChorus()=default;
    BlueBlackChorus(const BlueBlackChorus&)=delete;
    BlueBlackChorus& operator=(const BlueBlackChorus&)=delete;

    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(BlueBlackChorusParameters) noexcept;
    const BlueBlackChorusParameters& parameters() const noexcept {return requested_;}
    std::array<float,2> processSample(float left,float right) noexcept;
    // In-place planar stereo: left and right must be distinct buffers.
    // Null or aliased buffers are left unchanged.
    void process(float* left,float* right,std::size_t frames) noexcept;
    std::size_t delayStorageBytes() const noexcept;
    static BlueBlackChorusParameters sanitize(BlueBlackChorusParameters) noexcept;

private:
    struct Ramp {
        double value{},target{},step{};
        std::size_t remaining{};
        void set(double,std::size_t) noexcept;
        double next() noexcept;
        void snap(double x) noexcept {value=target=x;step=0;remaining=0;}
    };
    struct Mono {
        std::vector<float> history;
        std::size_t capacity{},mask{},write{},valid{};
        double phase{},highInput{},highOutput{},preLow{},postLow{};
        Ramp rate{},depth{},level{},tonePole{};
        void clearSignal() noexcept;
        double tap(double age) const noexcept;
        double wet(double input,double delaySamples,double send,double preHpPole,
                   double preLpPole) noexcept;
    };
    void update(bool snap) noexcept;
    double tonePole(float eq) const noexcept;
    BlueBlackChorusParameters requested_{};
    std::array<Mono,2> mono_{};
    Ramp amount_{},send_{},phaseLink_{};
    double sampleRate_{48000},preHpPole_{},preLpPole_{};
    std::size_t controlFrames_{960},linkFrames_{2400};
    bool prepared_{};
};

} // namespace qnd::mitfx
