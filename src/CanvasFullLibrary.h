#pragma once

#include "CanvasFullControlCodec.h"
#include "GeneratedLibrary.h"

namespace qnd::canvas {

// Exact catalogue-pruned native payloads qualified with the Windows projector.
inline constexpr std::string_view fullCanvasMetadataSha256 =
    "ac24dc380da239e27ddfad59e7fb4ec5055fef30731757e581b93c8620c926c0";
inline constexpr std::string_view fullCanvasControlSha256 =
    "b2efbeafa7cf5f31d6acc5401f9d65e693751a5c8b74368f9cd03aa6f832272b";

enum class PcmPurpose { generated, originalReference };

// Owns the decoded ledger audio alongside the native control topology.
// The descriptor views and all renderer references borrow from this owner.
class FullLibrary final {
public:
    using ControlModel = gehenna::adel::backends::CanvasFullControlModel;
    using Wave = gehenna::adel::backends::QndPlaybackWaveView;
    using Patch = gehenna::adel::backends::Sc88DryAlphaPatch;
    using Kit = gehenna::adel::backends::ScvaDrumKit;

    FullLibrary(std::unique_ptr<const GeneratedLibrary>, PcmPurpose);
    FullLibrary(const FullLibrary&) = delete;
    FullLibrary& operator=(const FullLibrary&) = delete;

    [[nodiscard]] const GeneratedLibrary& media() const noexcept { return *media_; }
    [[nodiscard]] const ControlModel& controls() const noexcept { return controls_; }
    [[nodiscard]] std::span<const Wave> melodic() const noexcept { return melodic_; }
    [[nodiscard]] std::span<const Wave> kits() const noexcept { return kits_; }
    [[nodiscard]] const Patch* findMelodic(int map, int bank, int program) const noexcept;
    [[nodiscard]] const Kit* findKit(int map, int program) const noexcept;

private:
    std::unique_ptr<const GeneratedLibrary> media_;
    ControlModel controls_;
    std::vector<Wave> melodic_, kits_;
};

}
