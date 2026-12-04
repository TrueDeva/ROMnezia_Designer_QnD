// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace qnd::mitfx {
enum class FetRatio { Four, Eight, Twelve, Twenty, All };
enum class FetStereo { Linked, Dual };
struct FetCompressorParameters {
    bool enabled{false};
    float inputDb{24.f}; // 0..48, retained QnD drive coordinates
    float attack{4.f}; // 1..7, larger = faster
    float release{4.f};
    FetRatio ratio{FetRatio::Four};
    float outputDb{-24.f}; // -48..+12; above0 is QnD's wet trim extension
    float mix{1.f};
    float sidechainHz{}; // Off, or20..1200Hz, detector only
    FetStereo stereo{FetStereo::Linked};
};
struct FetOverload {
    std::uint32_t circuitClamps{}, outputClamps{};
};

// Frozen independently authored15_FET core with existing QnD control/state
// coordinates. One process() call represents one actual rack callback (split
// at control changes); processSample() is a1-frame callback. Native automation
// history intentionally depends on callback boundaries. Fixed-size DSP plus
// bounded scratch allocated only in prepare(), off-thread. Serialize methods;
// destroy/reprepare off-thread. No host floating-point mode changes.
class FetCompressor {
public:
    FetCompressor() noexcept;
    ~FetCompressor();
    FetCompressor(const FetCompressor&)=delete;
    FetCompressor& operator=(const FetCompressor&)=delete;
    bool prepare(double sampleRate,std::size_t maximumBlock=4096) noexcept;
    void reset() noexcept;
    void setParameters(const FetCompressorParameters&) noexcept;
    std::array<float,2> processSample(float left,float right) noexcept;
    // Invalid pointers/oversized calls reject before mutation. Nonfinite audio
    // becomes zero, retaining QnD's boundary policy. Exact channel alias rejects.
    bool process(float* left,float* right,std::size_t frames) noexcept;
    static bool nativeRateSupported(double sampleRate) noexcept;
    static std::size_t latencySamples(double sampleRate) noexcept;
    std::size_t latencySamples() const noexcept;
    static constexpr std::size_t maximumLatencySamples=992;
    static constexpr std::size_t maximumBlockFrames=262144;
    double gainReductionDb() const noexcept { return reduction_; }
    FetOverload lastOverload() const noexcept { return lastOverload_; }
    const std::array<double,2>& channelReductionDb() const noexcept { return displayed_; }
    const FetCompressorParameters& parameters() const noexcept { return parameters_; }
    static FetCompressorParameters sanitize(FetCompressorParameters) noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    FetCompressorParameters parameters_{};
    std::array<double,2> displayed_{};
    double reduction_{};
    FetOverload lastOverload_{};
};
}
