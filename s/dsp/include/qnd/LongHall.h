// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <vector>

namespace qnd::mitfx {
struct LongHallParameters {
    bool enabled{false};
    float mix{.45f}; // 0..1; split squared dry/wet law, generous return near centre
    float lengthSeconds{6.2f}; // 1..12; low-band nominal decay, fixed hall geometry
};

// Independently authored static stereo hall. No third-party DSP dependencies.
// prepare/reset are off-thread operations; caller serializes controls and audio.
// setParameters/process never allocate, lock, or perform I/O. Current dry has zero latency.
class LongHall {
public:
    bool prepare(double sampleRate) noexcept;
    void reset() noexcept;
    // Bounded logical clear for instrument Panic. Invalidates every delay age
    // without traversing the arena; caller still serializes it with process.
    void resetRealtime() noexcept;
    void setParameters(const LongHallParameters&) noexcept;
    const LongHallParameters& parameters() const noexcept { return requested_; }
    std::array<float,2> processSample(float left,float right) noexcept;
    void process(float* left,float* right,std::size_t frames) noexcept;
    // Includes retained capacity after a lower-rate re-prepare.
    std::size_t delayStorageBytes() const noexcept { return arena_.capacity()*sizeof(float); }
    static LongHallParameters sanitize(LongHallParameters) noexcept;
    static std::array<double,2> mixGains(float mix) noexcept;
private:
    struct Line {
        std::size_t offset{},length{1},position{},valid{};
        double read(const std::vector<float>&) const noexcept;
        double tap(const std::vector<float>&,std::size_t age) const noexcept;
        void write(std::vector<float>&,double) noexcept;
        double allpass(std::vector<float>&,double,double gain) noexcept;
    };
    struct Ramp {
        double value{},target{},step{}; std::size_t remaining{};
        void set(double,std::size_t) noexcept;
        double next() noexcept;
        void snap(double x) noexcept { value=target=x;step=0;remaining=0; }
    };
    void update(bool snap) noexcept;
    LongHallParameters requested_{};
    std::vector<float> arena_;
    std::array<Line,8> late_{},loopDiffusers_{};
    std::array<std::array<Line,4>,2> inputDiffusers_{};
    std::array<Line,2> inputHistory_{};
    std::array<std::array<std::size_t,4>,2> earlyAge_{};
    std::array<std::size_t,2> inputAge_{};
    std::array<double,8> lowState_{},highState_{},loopSeconds_{};
    std::array<double,2> inputLow_{},outputLow_{};
    std::array<std::array<Ramp,3>,8> feedback_{};
    Ramp dry_{},wet_{},send_{};
    double rate_{48000},inputPole_{},lowPole_{},highPole_{},outputPole_{};
    std::size_t fadeFrames_{960},feedbackFrames_{4800};
    bool prepared_{};
};
}
