// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace qnd::mitfx {
enum class ChorusVoice { MorePresence, WarmCharacter, IrregularMotion };
struct CharacterChorusParameters {
    bool enabled{false};
    float mix{.75f};
    float width{.7f};
    float motion{1};
    float warmth{0};
    float irregularity{0};
    float returnDb{0};
};
// Independent, feed-forward stereo delay chorus. No vendor code/dependencies.
// prepare allocates off-thread; caller serializes controls/audio/reset.
// All other operations are bounded and allocation-free. Dry latency is zero.
class CharacterChorus {
public:
    CharacterChorus()=default;
    CharacterChorus(const CharacterChorus&)=delete;
    CharacterChorus& operator=(const CharacterChorus&)=delete;
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(CharacterChorusParameters) noexcept;
    const CharacterChorusParameters& parameters() const noexcept {return requested_;}
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    std::size_t delayStorageBytes() const noexcept {return history_.capacity()*sizeof(float);}
    static CharacterChorusParameters forVoice(ChorusVoice) noexcept;
    static CharacterChorusParameters sanitize(CharacterChorusParameters) noexcept;
    static std::array<double,2> mixGains(float) noexcept;
private:
    struct Ramp{double value{},target{},step{};std::size_t remaining{};
        void set(double,std::size_t) noexcept;double next() noexcept;
        void snap(double x) noexcept {value=target=x;remaining=0;step=0;}};
    struct Filter{double low{},highInput{},highOutput{};
        double hp(double,double) noexcept;double lp(double,double) noexcept;};
    double tap(std::size_t channel,double age) const noexcept;
    void update(bool snap) noexcept;
    CharacterChorusParameters requested_{};
    std::vector<float> history_;
    std::size_t capacity_{},mask_{},write_{},valid_{},fadeFrames_{960};
    std::array<Filter,2> inputFilters_{},outputFilters_{};
    std::array<Filter,2> sideFilters_{};
    std::array<double,2> colourLow_{},glide_{};
    std::array<double,2> randomTarget_{};
    std::array<std::uint32_t,2> random_{};
    std::size_t randomCountdown_{};
    Ramp dry_{},wet_{},send_{},width_{},motion_{},warmth_{},irregularity_{},trim_{};
    double rate_{48000},phase_{},hpPole_{},lpPole_{},colourPole_{},glidePole_{},sidePole_{},tonePole_{},lastWarmth_{-1};
    bool prepared_{};
};
}
