#pragma once
#include "gehenna/adel/backends/sc88_realtime.h"
#include <string>
#include <vector>

namespace gehenna::adel::backends {
// Exact SCCore 1.1.6 factory records, prepared on the control thread.
// No factory wave payload is embedded. GS selectors only; no XG/GM2 alias.
struct ScvaDrumKey {
    std::uint16_t tone=0xffff,sourceTone=0xffff;
    std::uint8_t level{},pitch{},group{},pan{},reverb{},chorus{},delay{},receive{};
};
struct ScvaDrumKit {
    std::uint8_t map{},program{},record{};
    std::string name;
    std::array<ScvaDrumKey,128> keys;
};
template<class Wave> struct ScvaDrumBank {
    std::vector<Wave> waves;
    std::vector<Sc88DryAlphaPatch> tones;
    std::vector<std::uint16_t> toneRecords,waveRecords;
    std::vector<ScvaDrumKit> kits;
    SccoreReferenceTables tables;
    Sc88DryInterpolationKernel interpolation;
    std::vector<std::string> sourceFingerprints;
    std::string error;
    bool good() const noexcept {return error.empty() && kits.size()==89 && !waves.empty();}
    const ScvaDrumKit* find(int map,int program) const noexcept {
        for(const auto& kit:kits)if(kit.map==map && kit.program==program)return &kit;
        return nullptr;
    }
};
using ScvaDrumPreparation = ScvaDrumBank<Sc88PreparedDryWave>;
using ScvaDrumPlayback = ScvaDrumBank<QndPlaybackWave>;
inline ScvaDrumPlayback freezeScvaDrums(ScvaDrumPreparation&& rich) {
    if(!rich.good())throw std::invalid_argument("Invalid SCVA drum bank at playback freeze");
    ScvaDrumPlayback playback;
    playback.waves=freezeQndWaves(std::move(rich.waves));
    playback.tones=std::move(rich.tones);playback.toneRecords=std::move(rich.toneRecords);
    playback.waveRecords=std::move(rich.waveRecords);playback.kits=std::move(rich.kits);
    playback.tables=std::move(rich.tables);playback.interpolation=std::move(rich.interpolation);
    playback.sourceFingerprints=std::move(rich.sourceFingerprints);
    playback.error=std::move(rich.error);
    return playback;
}
ScvaDrumPreparation prepareScvaDrums(std::span<const std::byte>);
Sc88DryTvaParameters scvaDrumTvaParameters(const Sc88DryAlphaPartial&,
    const Sc88DryAlphaNoteBinding&,const SccoreReferenceTables&,
    std::uint8_t rateKey,std::uint8_t velocity) noexcept;
}
