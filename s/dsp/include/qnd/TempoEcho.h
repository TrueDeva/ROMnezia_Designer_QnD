// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace qnd::mitfx {
enum class EchoTimeMode { Free, ManualTempo, HostTempo };
enum class EchoDivision { ThirtySecond, Sixteenth, Eighth, Quarter, Half, Whole };
enum class EchoFeel { Straight, Dotted, Triplet };
enum class EchoRouting { Stereo, PingPong };
enum class EchoVoice { QuarterStereo, DottedPingPong, DarkTriplet };
struct TempoEchoParameters {
    bool enabled{false};
    EchoTimeMode timeMode{EchoTimeMode::ManualTempo};
    EchoDivision division{EchoDivision::Quarter};
    EchoFeel feel{EchoFeel::Straight};
    EchoRouting routing{EchoRouting::Stereo};
    float freeTimeMs{375},manualBpm{110};
    double hostBpm{0}; // Missing/invalid host tempo falls back to manualBpm.
    float mix{.35f},feedback{.42f},lowCutHz{100},highCutHz{6000};
    float width{1},returnDb{0};
};
struct EchoTiming {
    double requestedSeconds{},effectiveSeconds{},bpm{};
    bool usingHostTempo{},hostFallback{},clamped{};
};
// Independent C++17 delay. prepare allocates off-thread; subsequent operations
// allocate nothing. Caller serializes controls/audio/reset. No host SDK needed.
// Dry is undelayed. Time edits crossfade fixed taps over 50ms, without Doppler.
class TempoEcho {
public:
    static constexpr double maximumDelaySeconds=8;
    TempoEcho()=default;
    TempoEcho(const TempoEcho&)=delete;
    TempoEcho& operator=(const TempoEcho&)=delete;
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(TempoEchoParameters) noexcept;
    const TempoEchoParameters& parameters() const noexcept {return requested_;}
    EchoTiming timing() const noexcept {return resolveTiming(requested_,rate_);}
    bool timeTransitionActive() const noexcept {return transitionRemaining_!=0;}
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    std::size_t delayStorageBytes() const noexcept {return history_.capacity()*sizeof(float);}
    std::uint64_t overloadCount() const noexcept {return overloads_;}
    std::uint64_t inputGuardCount() const noexcept {return inputGuards_;}
    static TempoEchoParameters sanitize(TempoEchoParameters) noexcept;
    static TempoEchoParameters forVoice(EchoVoice) noexcept;
    static EchoTiming resolveTiming(TempoEchoParameters,double sampleRate=48000) noexcept;
    static std::array<double,2> mixGains(float) noexcept;
private:
    struct Ramp {double value{},target{},step{};std::size_t remaining{};
        void snap(double x) noexcept {value=target=x;step=0;remaining=0;}
        void set(double,std::size_t) noexcept;double next() noexcept;};
    struct Head {double samples{1};std::size_t whole{1};double fraction{};
        void set(double) noexcept;};
    struct Filter {double hpIn{},hpOut{},low{};double tick(double,double,double) noexcept;};
    void update(bool snap) noexcept;
    void beginTimeChange(double) noexcept;
    double tap(std::size_t channel,const Head&) const noexcept;
    TempoEchoParameters requested_{};
    std::vector<float> history_;
    std::array<Filter,2> filters_{};
    std::size_t capacity_{},write_{},valid_{},fadeFrames_{960},timeFadeFrames_{2400},transitionRemaining_{};
    double rate_{48000},pendingSamples_{1};
    Head current_{},next_{};
    Ramp dry_{},wet_{},send_{},feedback_{},lowPole_{},highPole_{},ping_{},width_{},trim_{};
    std::uint64_t overloads_{},inputGuards_{};
    bool prepared_{};
};
}
