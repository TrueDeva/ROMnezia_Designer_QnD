#pragma once

#include "qnd_vsc32_native/adel/backends/vsc32_waveset.h"
#include "qnd_vsc32_native/adel/backend.h"

#include <array>
#include <iosfwd>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>

namespace qnd::virtual_bank {
namespace native = qnd_vsc32_native::adel;

std::span<const std::string_view> patchIds() noexcept;
std::string_view metadataSha256() noexcept;
std::span<const std::string_view> fullPatchIds() noexcept;
std::string_view fullMetadataSha256() noexcept;
std::size_t fullWaveCount() noexcept;

enum class ProjectionPart { waves, controls, fullWaves, fullControls };

void writeProjection(std::ostream&, const native::PreparedModel&, ProjectionPart);

struct PreparedFactory {
    std::unique_ptr<native::Backend> backend;
    std::unique_ptr<native::PreparedModel> model;
    std::array<native::backends::Vsc32DefinitionTopology, 3> topology;
};

struct MissingDriverTables : std::runtime_error {
    using std::runtime_error::runtime_error;
};

PreparedFactory prepareFactory(std::span<const std::byte> controls,
    std::span<const std::span<const float>> waves, const native::Sha256Digest& cacheIdentity,
    std::span<const std::byte> driverVoiceTables = {}, std::span<const std::byte> driverSystemTables = {});

PreparedFactory prepareFullFactory(std::span<const std::byte> controls,
    std::span<const std::span<const float>> waves, const native::Sha256Digest& cacheIdentity,
    std::span<const std::byte> driverVoiceTables, std::span<const std::byte> driverSystemTables);

}

