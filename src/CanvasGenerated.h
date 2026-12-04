#pragma once

#include "gehenna/adel/backend.h"
#include "gehenna/adel/backends/sc88_realtime.h"

#include <iosfwd>
#include <span>
#include <string_view>

namespace qnd::canvas { struct FullCatalogueSelector; }

namespace gehenna::adel::backends {

std::span<const std::string_view> generatedCanvasPatchIds() noexcept;
std::string_view generatedCanvasMapSha256() noexcept;

enum class CanvasProjectionPart { waves, controls };

// Setup only. Both parts are computed from supplied, exact owner inputs.
void writeCanvasProjection(std::ostream&, const PreparedModel&, CanvasProjectionPart);
void writeFullCanvasProjection(std::ostream&, const PreparedModel&, std::span<const std::byte> studio,
    std::span<const qnd::canvas::FullCatalogueSelector>);

// Stored controls contain no PCM. Each replacement is in the verified
// canonical order, at the original source rate and inclusive point extent.
std::unique_ptr<PreparedModel> prepareGeneratedCanvas(const BackendDescriptor&,
    std::span<const std::byte> controls, std::span<const std::span<const float>> waves);

}

