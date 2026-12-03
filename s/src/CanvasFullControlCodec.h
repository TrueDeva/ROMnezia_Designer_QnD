#pragma once

#include "CanvasControlCodec.h"
#include "ScvaDrums.h"

#include <array>

namespace gehenna::adel::backends {

inline constexpr std::size_t maxCanvasFullControlBytes = 64U * 1024U * 1024U;

struct CanvasFullControlAsset {
    std::uint32_t frames{};
    // Reference identity for preparation and playback comparison. The selected
    // ledger authenticates the separate generated audio files.
    std::array<std::byte, 32> sourcePcmSha256{};
};

struct CanvasFullControlWave {
    CanvasControlWave geometry;
    std::uint32_t asset{};
};

struct CanvasFullControlModel {
    Sc88DryInterpolationKernel interpolation, kitInterpolation;
    SccoreReferenceTables melodicTables, kitTables;
    std::vector<CanvasFullControlAsset> assets;
    // Native note bindings retain their wave indices within the corresponding
    // melodic or kit descriptor array. Both arrays can reference one asset.
    std::vector<CanvasFullControlWave> melodicWaves, kitWaves;
    std::vector<Sc88DryAlphaPatch> patches, kitTones;
    std::vector<std::uint16_t> kitToneRecords, kitWaveRecords;
    std::vector<ScvaDrumKit> kits;
};

// Control-thread only. The versioned wire contains typed controls and original
// PCM identities, with no waveform points or source image bytes.
std::vector<std::byte> encodeCanvasFullControls(const CanvasFullControlModel&);
CanvasFullControlModel decodeCanvasFullControls(std::span<const std::byte>);

}
