#include "CanvasFullLibrary.h"

#include <gehenna/adel/types.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace qnd::canvas {
namespace {
using namespace gehenna::adel::backends;

CanvasFullControlModel readControls(const GeneratedLibrary* media)
{
    if (media == nullptr)
        throw std::invalid_argument("Missing decoded Canvas library.");
    const auto& bytes = media->canvasControls;
    return decodeCanvasFullControls(
        {static_cast<const std::byte*>(bytes.getData()), bytes.getSize()});
}

std::vector<QndPlaybackWaveView> bindWaves(std::span<const CanvasFullControlWave> descriptors,
                                          std::span<const std::span<const float>> assets, PcmPurpose purpose)
{
    std::vector<QndPlaybackWaveView> result;
    result.reserve(descriptors.size());
    for (const auto& descriptor : descriptors) {
        if (descriptor.asset >= assets.size())
            throw std::invalid_argument("Canvas control refers to an unavailable waveform.");
        const auto& info = descriptor.geometry;
        const auto points = assets[descriptor.asset];
        if (points.size() != info.frames)
            throw std::invalid_argument("Canvas waveform differs from its native frame count.");
        const bool looped = info.playbackMode == Sc88SamplePlaybackMode::forwardLoop
                         || info.playbackMode == Sc88SamplePlaybackMode::pingPongLoop;
        if (purpose == PcmPurpose::generated && looped && info.loopStartPoint != 0
            && points[info.loopStartPoint - 1] != points.back())
            throw std::invalid_argument("A generated Canvas loop does not close.");
        QndPlaybackWaveView wave;
        wave.points = points;
        wave.loopStartPoint = info.loopStartPoint;
        wave.loopDeltaSum = info.loopDeltaSum;
        wave.predictorScale = info.predictorScale;
        wave.rootKey = info.rootKey;
        wave.playbackMode = info.playbackMode;
        wave.absolutePcm = info.absolutePcm;
        wave.qndVscEnd = info.qndVscEnd;
        wave.qndInitialPoint = info.qndInitialPoint;
        wave.verified = true;
        result.push_back(wave);
    }
    return result;
}
}

FullLibrary::FullLibrary(std::unique_ptr<const GeneratedLibrary> media, PcmPurpose purpose)
    : media_(std::move(media)), controls_(readControls(media_.get()))
{
    if (media_->assets.size() != controls_.assets.size())
        throw std::invalid_argument("Canvas wave ledger and control roster differ.");
    std::vector<std::span<const float>> assets;
    assets.reserve(media_->assets.size());
    for (std::size_t index = 0; index < media_->assets.size(); ++index) {
        const auto& asset = media_->assets[index];
        const auto& spec = controls_.assets[index];
        if (asset.pcm.getNumChannels() != 1 || asset.sampleRate != 32000.
            || std::size_t(asset.pcm.getNumSamples()) != spec.frames)
            throw std::invalid_argument("Canvas waveform is missing or has an invalid format.");
        const auto points = std::span(asset.pcm.getReadPointer(0), std::size_t(spec.frames));
        if (purpose == PcmPurpose::originalReference) {
            const auto hash = gehenna::adel::sha256(std::as_bytes(points));
            if (std::memcmp(hash.bytes.data(), spec.sourcePcmSha256.data(), spec.sourcePcmSha256.size()) != 0)
                throw std::invalid_argument("Canvas reference waveform differs from the original decoded PCM.");
        }
        assets.push_back(points);
    }
    melodic_ = bindWaves(controls_.melodicWaves, assets, purpose);
    kits_ = bindWaves(controls_.kitWaves, assets, purpose);
}

const FullLibrary::Patch* FullLibrary::findMelodic(int map, int bank, int program) const noexcept
{
    const auto key = std::tuple(map, bank, program);
    const auto address = [](const auto& patch) {
        return std::tuple(int(patch.toneMap), int(patch.bankMsb), int(patch.program));
    };
    const auto& patches = controls_.patches;
    const auto found = std::ranges::lower_bound(patches, key, {}, address);
    return found != patches.end() && address(*found) == key ? &*found : nullptr;
}

const FullLibrary::Kit* FullLibrary::findKit(int map, int program) const noexcept
{
    const auto& kits = controls_.kits;
    const auto found = std::ranges::find_if(kits, [&](const auto& kit) {
        return kit.map == map && kit.program == program;
    });
    return found != kits.end() ? &*found : nullptr;
}

}
