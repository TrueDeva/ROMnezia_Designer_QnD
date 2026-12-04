// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <memory>
#include <vector>

namespace qnd::mitfx {
class SpectralPitchCloud;
enum class ShimmerCharacter { DarkBloom, OctaveCloud, VastSpace };
struct AmbientShimmerParameters {
    bool enabled{false};
    ShimmerCharacter character{ShimmerCharacter::DarkBloom};
    float mix{.45f}, lengthSeconds{26.f}, shimmer{}, motion{.7f}, returnDb{4.f};
};

// Independent MIT ambient bed and recursive dual-octave cloud.
// prepare/reset off-thread; caller serializes control and processing.
// No allocation, locks, disposal or I/O in controls/audio. Dry latency is zero.
class AmbientShimmer {
public:
    AmbientShimmer();
    ~AmbientShimmer();
    AmbientShimmer(AmbientShimmer&&) noexcept;
    AmbientShimmer& operator=(AmbientShimmer&&) noexcept;
    AmbientShimmer(const AmbientShimmer&)=delete;
    AmbientShimmer& operator=(const AmbientShimmer&)=delete;
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(const AmbientShimmerParameters&) noexcept;
    const AmbientShimmerParameters& parameters() const noexcept { return requested_; }
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    std::size_t delayStorageBytes() const noexcept { return arena_.capacity()*sizeof(float); }
    std::size_t spectralStorageBytes() const noexcept;
    static AmbientShimmerParameters sanitize(AmbientShimmerParameters) noexcept;
    // Explicit preset loading; setParameters never overwrites user Mix/Length/etc.
    static AmbientShimmerParameters forCharacter(ShimmerCharacter) noexcept;
    static std::array<double,2> mixGains(float) noexcept;
private:
    struct Line {
        std::size_t offset{},length{1},position{};
        double read(const std::vector<float>&,double age) const noexcept;
        double oldest(const std::vector<float>&) const noexcept;
        void write(std::vector<float>&,double) noexcept;
        double allpass(std::vector<float>&,double,double) noexcept;
    };
    struct Ramp {
        double value{},target{},step{};std::size_t remaining{};
        void snap(double) noexcept;
        void set(double,std::size_t) noexcept;
        double next() noexcept;
    };
    struct Oscillator { double s{},c{1},ds{},dc{1};double next() noexcept; };
    void update(bool snap) noexcept;
    AmbientShimmerParameters requested_{};
    std::unique_ptr<SpectralPitchCloud> spectral_;
    std::vector<float> arena_;
    std::array<Line,8> late_{},loopA_{},loopB_{};
    std::array<std::array<Line,6>,2> inputDiffusers_{};
    std::array<Line,2> cloudDiffusers_{};
    std::array<double,8> age_{},loopSeconds_{},lowState_{},highState_{};
    std::array<std::array<Ramp,3>,8> feedback_{};
    std::array<Oscillator,8> oscillators_{};
    std::array<double,2> inputLow_{},outputLow_{},pitchLow_{},cloud_{};
    std::array<double,4> pitchFilter_{};
    std::array<double,5> vastBell_{};
    std::array<std::array<double,2>,2> vastBellState_{};
    Ramp dry_{},wet_{},send_{},amount_{},cloudFeedback_{},motion_{},trim_{},diffusion_{},tonePole_{},lowMidCut_{};
    double rate_{48000},inputPole_{},lowPole_{},highPole_{},pitchPole_{},pitchHpPole_{};
    double spectralFeedback_{};
    std::size_t fadeFrames_{960},slowFrames_{4800},renormCounter_{};
    bool prepared_{};
};
}
