#include "Env90TvaCore.h"
#include "chronosynth/dmsynth_tva_envelope.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace qnd {
namespace {
constexpr auto maximumTick=std::uint64_t(std::numeric_limits<std::int64_t>::max());
Env90TvaResult convert(const chronosynth::dmsynth::VolumeTvaResult& input) noexcept {
    using S=chronosynth::dmsynth::VolumeTvaStage;
    Env90TvaStage stage=Env90TvaStage::ended;
    switch(input.stage) {
        case S::attack: stage=Env90TvaStage::attack; break;
        case S::decay: stage=Env90TvaStage::decay; break;
        case S::sustain: stage=Env90TvaStage::sustain; break;
        case S::release: stage=Env90TvaStage::release; break;
        case S::ended: break;
    }
    return {input.level,input.next_update_samples,stage};
}
}
Env90TvaCore::Env90TvaCore(const AttackCurve& curve):curve_(curve) {
    if(curve_.front()!=0 || curve_.back()!=1000 ||
       !std::is_sorted(curve_.begin(),curve_.end()) ||
       std::any_of(curve_.begin(),curve_.end(),[](auto n){return n<0||n>1000;}))
        throw std::invalid_argument("Invalid Env90 attack curve; no fallback is permitted");
}
bool Env90TvaCore::beforeRelease(std::uint64_t attack,std::uint64_t decay,
                                std::uint16_t sustain,std::uint64_t elapsed,
                                Env90TvaResult& result) const noexcept {
    if(sustain>1000 || attack>maximumTick || decay>maximumTick || elapsed>maximumTick) return false;
    result=convert(chronosynth::dmsynth::evaluate_volume_tva_before_release(
        {attack,decay,elapsed,sustain},curve_));
    return true;
}
bool Env90TvaCore::release(std::uint16_t startLevel,std::uint64_t duration,
                          std::uint64_t elapsed,Env90TvaResult& result) const noexcept {
    if(startLevel>1000 || duration>maximumTick || elapsed>maximumTick) return false;
    result=convert(chronosynth::dmsynth::evaluate_volume_tva_release({startLevel,duration,elapsed}));
    return true;
}
bool Env90TvaCore::attenuation(std::int32_t level,std::int32_t& result) noexcept {
    if(level<0 || level>1000) return false;
    result=chronosynth::dmsynth::volume_tva_level_to_attenuation(level);
    return true;
}
Env90GainTarget Env90TvaCore::gainTarget(std::int32_t input,
                                       std::span<const std::int32_t,1001> table) noexcept {
    const auto value=chronosynth::dmsynth::lookup_volume_gain_target(input,table);
    return {value.signed_table_index,value.target,static_cast<std::uint32_t>(value.table_offset)};
}
} // namespace qnd
