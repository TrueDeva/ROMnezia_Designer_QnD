#include "CanvasFullProjection.h"
#include "CanvasSharedWavePool.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace qnd::canvas {
namespace {
using namespace gehenna::adel::backends;
using gehenna::adel::sha256;

constexpr std::size_t nativeMelodicCount = 2838;
constexpr std::size_t nativeMelodicWaveCount = 4997;
constexpr std::size_t melodicCount = 2454;
constexpr std::size_t kitCount = 89;
constexpr std::size_t melodicWaveCount = 4649;
constexpr std::size_t kitWaveCount = 605;
constexpr std::size_t assetCount = 3587;

void require(bool ok, const char* detail)
{
    if (!ok) throw std::invalid_argument(detail);
}

auto melodicAddress(const Sc88DryAlphaPatch& patch) noexcept
{
    return std::tuple(int(patch.toneMap), int(patch.bankMsb), int(patch.program));
}

std::string decimal3(int value)
{
    auto result = std::to_string(value);
    result.insert(0, 3 - result.size(), '0');
    return result;
}

std::string exactId(const FullCatalogueSelector& selector)
{
    require(selector.map >= 1 && selector.map <= 4 && selector.bank >= -1 && selector.bank < 128
            && selector.program >= 0 && selector.program < 128, "Invalid Canvas catalogue coordinates.");
    if (selector.bank == -1) {
        constexpr std::array<std::string_view, 4> prefixes{
            "roland.scva.sc55.drums.pc", "roland.scva.sc88.drums.pc",
            "roland.scva.sc88pro.drums.pc", "roland.scva.sc8820.drums.pc"
        };
        return std::string(prefixes[std::size_t(selector.map - 1)]) + decimal3(selector.program + 1);
    }
    require(selector.map >= 2, "Unexpected Canvas melodic map.");
    constexpr std::array<std::string_view, 3> prefixes{
        "roland.sc88.sc88-map.msb", "roland.scva.sc88pro-map.msb", "roland.scva.sc8820-map.msb"
    };
    return std::string(prefixes[std::size_t(selector.map - 2)]) + decimal3(selector.bank)
        + ".pc" + decimal3(selector.program + 1);
}

void selectRoutes(std::span<const FullCatalogueSelector> selectors,
                  std::span<const Sc88DryAlphaPatch> patches, const ScvaDrumPlayback& drums,
                  CanvasFullControlModel& controls, std::vector<std::string>& ids)
{
    require(selectors.size() == melodicCount + kitCount && patches.size() == nativeMelodicCount
            && std::ranges::is_sorted(patches, {}, melodicAddress)
            && std::ranges::adjacent_find(patches, {}, melodicAddress) == patches.end(),
            "Native Canvas patch or catalogue roster changed.");
    controls.patches.reserve(melodicCount);
    controls.kits.reserve(kitCount);
    ids.reserve(selectors.size());
    for (const auto& selector : selectors) {
        require(selector.id == exactId(selector), "A Canvas catalogue ID differs from its native selector.");
        if (selector.bank == -1) {
            const auto* kit = drums.find(selector.map, selector.program);
            require(kit != nullptr, "A Canvas catalogue kit is missing its exact native selector.");
            controls.kits.push_back(*kit);
        } else {
            const auto key = std::tuple(selector.map, selector.bank, selector.program);
            const auto found = std::ranges::lower_bound(patches, key, {}, melodicAddress);
            require(found != patches.end() && melodicAddress(*found) == key,
                    "A Canvas catalogue patch is missing its exact native selector.");
            controls.patches.push_back(*found);
        }
        ids.emplace_back(selector.id);
    }
    require(controls.patches.size() == melodicCount && controls.kits.size() == kitCount,
            "Canvas catalogue patch and kit counts changed.");
    std::ranges::sort(controls.patches, {}, melodicAddress);
    std::ranges::sort(controls.kits, {}, [](const auto& kit) { return std::tuple(kit.map, kit.program); });
    std::ranges::sort(ids);

    // Match the planner's canonical JSON for a sorted array of stable IDs.
    std::string canonical = "[";
    for (const auto& id : ids) {
        if (canonical.size() != 1) canonical += ',';
        canonical += '"';
        canonical += id;
        canonical += '"';
    }
    canonical += "]\n";
    require(std::ranges::adjacent_find(ids) == ids.end()
            && sha256(std::as_bytes(std::span(canonical))).hex() == fullCanvasCatalogueIdsSha256,
            "Canvas catalogue ID set differs from the qualified roster.");
}

template<class Visit>
void visitWaveBindings(std::span<Sc88DryAlphaPatch> patches, Visit visit)
{
    for (auto& patch : patches) {
        require(patch.partialCount > 0 && patch.partialCount <= patch.partials.size(),
                "Canvas patch has an invalid partial count.");
        bool bound = false;
        for (auto& partial : std::span(patch.partials).first(patch.partialCount)) {
            for (auto& note : partial.notes) {
                if (note.valid()) {
                    visit(note.waveIndex);
                    bound = true;
                }
            }
        }
        require(bound, "Canvas patch has no native waveform routes.");
    }
}

struct CompactWaves {
    std::vector<QndPlaybackWaveView> views;
    std::vector<std::uint16_t> sourceIndices;
};

CompactWaves compactWaves(std::span<Sc88DryAlphaPatch> patches, std::span<const QndPlaybackWave> source,
                          std::size_t expectedCount)
{
    require(source.size() < sc88DryAlphaMissingWave, "Canvas descriptor count exceeds the native index range.");
    std::vector<bool> used(source.size());
    visitWaveBindings(patches, [&](std::uint16_t index) {
        require(index < source.size(), "Canvas note references an unknown native descriptor.");
        used[index] = true;
    });
    require(std::size_t(std::ranges::count(used, true)) == expectedCount,
            "Canvas catalogue-reachable native descriptor roster changed.");

    CompactWaves result;
    result.views.reserve(expectedCount);
    result.sourceIndices.reserve(expectedCount);
    std::vector<std::uint16_t> remap(source.size(), sc88DryAlphaMissingWave);
    for (std::size_t index = 0; index < source.size(); ++index) {
        if (!used[index]) continue;
        remap[index] = std::uint16_t(result.views.size());
        result.views.emplace_back(source[index]);
        result.sourceIndices.push_back(std::uint16_t(index));
    }
    visitWaveBindings(patches, [&](std::uint16_t& index) { index = remap[index]; });
    return result;
}

CanvasControlWave describe(const QndPlaybackWaveView& wave)
{
    return {std::uint32_t(wave.points.size()), wave.loopStartPoint, wave.loopDeltaSum,
            wave.predictorScale, wave.rootKey, wave.playbackMode, wave.absolutePcm,
            wave.qndVscEnd, wave.qndInitialPoint};
}

struct Continuation {
    std::string_view mode;
    bool looped;
};

Continuation continuation(Sc88SamplePlaybackMode mode)
{
    switch (mode) {
        case Sc88SamplePlaybackMode::forwardLoop: return {"forward", true};
        case Sc88SamplePlaybackMode::pingPongLoop: return {"ping-pong", true};
        case Sc88SamplePlaybackMode::oneShot: return {"one-shot", false};
        case Sc88SamplePlaybackMode::reverseOneShot: return {"reverse-one-shot", false};
        default: throw std::invalid_argument("Canvas waveform has an unsupported playback mode.");
    }
}

std::string waveformId(const CanvasControlWave& wave, std::string_view pcmSha256)
{
    const auto mode = continuation(wave.playbackMode);
    require(wave.frames >= 2 && wave.qndInitialPoint == 0 && wave.qndVscEnd == 0 && wave.loopDeltaSum == 0
            && !wave.absolutePcm && (!mode.looped || wave.loopStartPoint < wave.frames),
            "Canvas catalogue uses an unsupported waveform continuation.");
    // Match waveform_identity() and encode() in Plan-CanvasWaveFits.py. The
    // predictor divisor and root remain on the individual descriptors.
    std::string canonical = "{\"absolutePcm\":false,\"decodedPcmSha256\":\"";
    canonical += pcmSha256;
    canonical += "\",\"endOverride\":0,\"frameCount\":";
    canonical += std::to_string(wave.frames);
    canonical += ",\"initialPoint\":0,\"loopDeltaSum\":0,\"loopEndInclusive\":";
    canonical += mode.looped ? std::to_string(wave.frames - 1) : "null";
    canonical += ",\"loopStart\":";
    canonical += mode.looped ? std::to_string(wave.loopStartPoint) : "null";
    canonical += ",\"playbackMode\":\"";
    canonical += mode.mode;
    canonical += "\",\"sampleRate\":32000}\n";
    return "canvas-wave-" + sha256(std::as_bytes(std::span(canonical))).hex();
}

void describeAssets(const SharedWavePool& pool, CanvasFullControlModel& controls,
                    std::vector<FullProjectionAsset>& output)
{
    struct Asset {
        FullProjectionAsset projection;
        CanvasFullControlAsset control;
    };
    std::vector<Asset> assets;
    assets.reserve(assetCount);
    std::map<const float*, std::uint32_t> indices;
    const auto collect = [&](std::span<const QndPlaybackWaveView> waves) {
        for (const auto& wave : waves) {
            if (!indices.try_emplace(wave.points.data(), 0U).second) continue;
            require(wave.points.size() <= std::numeric_limits<std::uint32_t>::max(), "Canvas waveform is too long.");
            const auto geometry = describe(wave);
            const auto digest = sha256(std::as_bytes(wave.points));
            CanvasFullControlAsset control{geometry.frames};
            std::ranges::transform(digest.bytes, control.sourcePcmSha256.begin(), [](auto byte) {
                return std::byte(byte);
            });
            assets.push_back({{waveformId(geometry, digest.hex()), geometry, wave.points}, control});
        }
    };
    collect(pool.melodic());
    collect(pool.kits());
    require(assets.size() == assetCount && assets.size() == pool.uniqueWaveformCount(),
            "Canvas shared point roster changed.");

    const auto id = [](const Asset& asset) -> const std::string& { return asset.projection.id; };
    std::ranges::sort(assets, {}, id);
    require(std::ranges::adjacent_find(assets, {}, id) == assets.end(), "Duplicate Canvas waveform identity.");
    controls.assets.reserve(assets.size());
    output.reserve(assets.size());
    for (auto& asset : assets) {
        indices.at(asset.projection.points.data()) = std::uint32_t(output.size());
        controls.assets.push_back(asset.control);
        output.push_back(std::move(asset.projection));
    }
    const auto bind = [&](std::span<const QndPlaybackWaveView> waves, std::vector<CanvasFullControlWave>& destination) {
        destination.reserve(waves.size());
        for (const auto& wave : waves) destination.push_back({describe(wave), indices.at(wave.points.data())});
    };
    bind(pool.melodic(), controls.melodicWaves);
    bind(pool.kits(), controls.kitWaves);
}

} // namespace

FullProjection::FullProjection(std::span<const Sc88DryAlphaPatch> patches,
    std::span<const QndPlaybackWave> melodic, const Sc88DryInterpolationKernel& interpolation,
    const SccoreReferenceTables& tables, const ScvaDrumPlayback& drums,
    std::span<const FullCatalogueSelector> selectors)
{
    require(melodic.size() == nativeMelodicWaveCount && drums.good() && drums.waves.size() == kitWaveCount
            && drums.waveRecords.size() == drums.waves.size() && drums.toneRecords.size() == drums.tones.size(),
            "Native Canvas waveform or kit roster changed.");
    selectRoutes(selectors, patches, drums, controls_, patchIds_);
    controls_.interpolation = interpolation;
    controls_.melodicTables = tables;
    controls_.kitInterpolation = drums.interpolation;
    controls_.kitTables = drums.tables;
    controls_.kitTones = drums.tones;
    controls_.kitToneRecords = drums.toneRecords;

    auto compactMelodic = compactWaves(controls_.patches, melodic, melodicWaveCount);
    auto compactKits = compactWaves(controls_.kitTones, drums.waves, kitWaveCount);
    controls_.kitWaveRecords.reserve(compactKits.sourceIndices.size());
    for (auto index : compactKits.sourceIndices) controls_.kitWaveRecords.push_back(drums.waveRecords[index]);
    points_ = std::make_unique<SharedWavePool>(compactMelodic.views, compactKits.views);
    describeAssets(*points_, controls_, assets_);
}

FullProjection::~FullProjection() = default;

} // namespace qnd::canvas
