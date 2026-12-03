#pragma once

#include <gehenna/adel/backends/sc88_dry_voice.h>
#include <gehenna/adel/types.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace qnd::canvas {

// Own the original decoded points once per Canvas waveform identity. Bindings
// retain their native indices and scalar fields, including root and predictor.
class SharedWavePool final {
public:
    using Wave = gehenna::adel::backends::QndPlaybackWaveView;

    SharedWavePool(std::span<const Wave> melodic, std::span<const Wave> kits)
    {
        static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);
        using Mode = gehenna::adel::backends::Sc88SamplePlaybackMode;
        using Digest = decltype(gehenna::adel::Sha256Digest::bytes);
        using Identity = std::tuple<Digest, std::size_t, Mode, std::size_t, std::size_t,
                                    std::size_t, std::int64_t, bool>;
        std::map<Identity, std::size_t> index;

        const auto bind = [&](std::span<const Wave> source, std::vector<Wave>& destination) {
            destination.reserve(source.size());
            for (const auto& wave : source)
            {
                if (!wave.valid() || wave.points.empty())
                    throw std::invalid_argument("Invalid Canvas wave descriptor");

                const auto bytes = std::as_bytes(wave.points);
                const bool looped = wave.playbackMode == Mode::forwardLoop
                                 || wave.playbackMode == Mode::pingPongLoop;
                // The planner uses one 32 kHz point clock and a fixed inclusive
                // loop endpoint (the final stored point) for these native waves.
                const Identity identity{gehenna::adel::sha256(bytes).bytes, wave.points.size(),
                    wave.playbackMode, looped ? wave.loopStartPoint : 0u,
                    wave.qndInitialPoint, wave.qndVscEnd, wave.loopDeltaSum, wave.absolutePcm};
                const auto [entry, added] = index.try_emplace(identity, points_.size());
                if (added)
                {
                    if (!std::ranges::all_of(wave.points, [](float point) { return std::isfinite(point); }))
                        throw std::invalid_argument("Non-finite Canvas wave points");
                    points_.emplace_back(wave.points.begin(), wave.points.end());
                    storedPointCount_ += wave.points.size();
                }
                else if (!std::ranges::equal(bytes, std::as_bytes(std::span(points_[entry->second]))))
                {
                    throw std::runtime_error("Canvas waveform digest collision");
                }

                auto binding = wave;
                binding.points = points_[entry->second];
                destination.push_back(binding);
            }
        };

        bind(melodic, melodic_);
        bind(kits, kits_);
    }

    SharedWavePool(const SharedWavePool&) = delete;
    SharedWavePool& operator=(const SharedWavePool&) = delete;

    [[nodiscard]] std::span<const Wave> melodic() const noexcept { return melodic_; }
    [[nodiscard]] std::span<const Wave> kits() const noexcept { return kits_; }
    [[nodiscard]] std::size_t uniqueWaveformCount() const noexcept { return points_.size(); }
    [[nodiscard]] std::size_t storedPointCount() const noexcept { return storedPointCount_; }

private:
    // Each allocation remains stable as its vector moves during construction.
    std::vector<std::vector<float>> points_;
    std::vector<Wave> melodic_;
    std::vector<Wave> kits_;
    std::size_t storedPointCount_{};
};

} // namespace qnd::canvas
