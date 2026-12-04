#pragma once
#include "gehenna/adel/backends/sc88_dry_articulation.h"
#include "gehenna/adel/backends/sc88_dry_voice.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>

namespace qnd {
gehenna::adel::backends::Sc88PreparedDryWave prepareVscPcmWave(
    std::span<const std::byte,16> descriptor,std::span<const std::byte> pcm);
// Prepared from the exact owner VSC.vxd, never embedded in the product.
struct VscFilterRecipe {
    float baseHz{};
    std::array<float,129> cutoffCurve{};
    std::array<float,128> keyCents{},velocityDepthCents{};
};
struct VscNativeTables {
    std::array<float,129> cutoff{};
    std::array<float,128> velocityDepth{};
    std::array<std::array<std::uint8_t,128>,5> velocityCurves{};
    std::array<std::array<std::uint16_t,128>,10> filterKeyCurves{};
    std::array<std::array<float,128>,4> pitchCurves{};
    static VscNativeTables load(const std::filesystem::path& module);
    VscFilterRecipe filterRecipe(std::span<const std::uint8_t,92> raw) const;
};
gehenna::adel::backends::Sc88DryTvfParameters vscFilterParameters(
    const VscFilterRecipe&,std::span<const std::uint8_t,92> raw,
    double sampleRate,std::uint8_t note,std::uint8_t velocity) noexcept;
}
