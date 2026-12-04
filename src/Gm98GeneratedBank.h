#pragma once

#include "gehenna/adel/backend.h"

namespace qnd::gm98 {
struct GeneratedWave {
    std::span<const float> samples;
    uint32_t sampleRate{};
};

struct GeneratedZone {
    size_t asset{};
    int keyLow{}, keyHigh{}, velocityLow{}, velocityHigh{}, rootKey{}, tuneCents{};
    int loopStart{}, loopEnd{};
};

struct GeneratedPatch {
    int bankMsb{}, bankLsb{}, program{};
    bool percussion{};
    std::span<const GeneratedZone> zones;
};
}

namespace gehenna::adel::backends {
std::unique_ptr<PreparedModel> prepareGeneratedGm98(
    const BackendDescriptor& descriptor, std::span<const std::byte> controls,
    std::span<const qnd::gm98::GeneratedWave> waves,
    std::span<const qnd::gm98::GeneratedPatch> patches);
}
