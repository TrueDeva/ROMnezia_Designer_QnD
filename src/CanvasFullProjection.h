#pragma once

#include "CanvasFullControlCodec.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qnd::canvas {

class SharedWavePool;

inline constexpr std::string_view fullCanvasCatalogueIdsSha256 =
    "eff2a636ff696afb61f4f478a1392430aadcd9443e4cf626f4b2353726e2cdda";

struct FullCatalogueSelector {
    std::string_view id;
    int map{}, bank{}, program{}; // bank == -1 denotes an SCVA kit.
};

struct FullProjectionAsset {
    std::string id;
    gehenna::adel::backends::CanvasControlWave geometry;
    std::span<const float> points;
};

// Control-thread projection from the verified raw native models. The result
// owns the retained original points and is independent of the source inputs.
class FullProjection final {
public:
    FullProjection(std::span<const gehenna::adel::backends::Sc88DryAlphaPatch> patches,
        std::span<const gehenna::adel::backends::QndPlaybackWave> melodic,
        const gehenna::adel::backends::Sc88DryInterpolationKernel&,
        const gehenna::adel::backends::SccoreReferenceTables&,
        const gehenna::adel::backends::ScvaDrumPlayback&,
        std::span<const FullCatalogueSelector>);
    ~FullProjection();

    FullProjection(const FullProjection&) = delete;
    FullProjection& operator=(const FullProjection&) = delete;

    [[nodiscard]] const auto& controls() const noexcept { return controls_; }
    [[nodiscard]] std::span<const FullProjectionAsset> assets() const noexcept { return assets_; }
    [[nodiscard]] std::span<const std::string> patchIds() const noexcept { return patchIds_; }

private:
    std::unique_ptr<const SharedWavePool> points_;
    gehenna::adel::backends::CanvasFullControlModel controls_;
    std::vector<FullProjectionAsset> assets_;
    std::vector<std::string> patchIds_;
};

} // namespace qnd::canvas
