#pragma once

#include "gehenna/adel/backends/sc88_realtime.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gehenna::adel::backends {

inline constexpr std::string_view canvasControlSourceSha256 =
    "548dd6b469e8fcc27903b1effcbbdd46cfd0009d490b5e882f963d2c83f19cfe";
inline constexpr std::string_view canvasControlPayloadSha256 =
    "213f9e2c03638f829d52a8280cceee4abde4c51d76edf73b8954d0b93b1741a6";
inline constexpr std::size_t maxCanvasControlBytes = 512U * 1024U;

struct CanvasControlWave {
    std::uint32_t frames{};
    std::size_t loopStartPoint{};
    std::int64_t loopDeltaSum{};
    float predictorScale{};
    std::uint8_t rootKey{};
    Sc88SamplePlaybackMode playbackMode{Sc88SamplePlaybackMode::unknown};
    bool absolutePcm{};
    std::size_t qndVscEnd{}, qndInitialPoint{};
};

struct CanvasControlModel {
    Sc88DryInterpolationKernel interpolation;
    SccoreReferenceTables tables;
    std::vector<Sc88DryAlphaPatch> patches;
    std::vector<CanvasControlWave> waves;
};

// Control-thread only. No original PCM or owner input files are serialized.
CanvasControlModel describeCanvasControls(const Sc88DryInterpolationKernel&, const SccoreReferenceTables&,
    std::span<const Sc88DryAlphaPatch>, std::span<const QndPlaybackWave>);
std::vector<std::byte> encodeCanvasControls(const CanvasControlModel&);
CanvasControlModel decodeCanvasControls(std::span<const std::byte>);

}
