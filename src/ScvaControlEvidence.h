#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace qnd {
// Coordinates are exact prepared source identities, never display aliases.
// A response witness qualifies the documented input, not all-key audibility
// or original SCCore audio parity. Unknown source coordinates grant no edit.
struct ScvaControlWitness {
    std::uint64_t key;
    std::uint8_t keyHigh, velocityLow, velocityHigh, note, velocity, mask;
    // Signed endpoints. Magnitude 1=100ms, 2=500ms, 3=20ms Note Off.
    std::array<std::int8_t,8> probes;
};
inline constexpr std::uint64_t scvaMelodicControlKey(unsigned map,unsigned bank,
        unsigned program,unsigned partial,unsigned key) noexcept {
    return (std::uint64_t(map)<<32)|(std::uint64_t(bank)<<24)|
        (std::uint64_t(program)<<16)|(std::uint64_t(partial)<<8)|key;
}
inline constexpr std::uint64_t scvaKitControlKey(unsigned record,unsigned partial,unsigned key) noexcept {
    return (std::uint64_t{1}<<40)|(std::uint64_t(record)<<32)|(std::uint64_t(partial)<<8)|key;
}
#include "ScvaControlEvidence.inc"
inline const ScvaControlWitness* scvaControlWitness(std::uint64_t key) noexcept {
    auto found=std::upper_bound(scvaControlWitnesses.begin(),scvaControlWitnesses.end(),key,
        [](std::uint64_t value,const auto& row){return value<row.key;});
    if(found==scvaControlWitnesses.begin())return nullptr;
    --found;
    return ((found->key^key)&~std::uint64_t{255})==0 && (key&255)<=found->keyHigh ? &*found : nullptr;
}
inline unsigned scvaControlMask(std::uint64_t key) noexcept {
    const auto* row=scvaControlWitness(key);return row?row->mask:0U;
}
inline unsigned scvaControlMask(std::uint64_t key,const std::array<std::uint8_t,0x6e>& raw) noexcept {
    const auto* row=scvaControlWitness(key);
    const auto low=std::max(1,int(std::min(raw[0x4f],raw[0x51])));
    const auto high=std::min(127,int(std::max(raw[0x4f],raw[0x51])));
    return row && low==row->velocityLow && high==row->velocityHigh?row->mask:0U;
}
inline bool scvaControlUnused(const std::array<std::uint8_t,0x6e>& r,
                             unsigned c,bool ignoresNoteOff=false) noexcept {
    if(ignoresNoteOff && (c==2 || c==5))return true;
    if(c==1)return r[0x5b]==r[0x5c] && r[0x5c]==r[0x5d];
    if(c<3)return false;
    if(r[0x31]==3)return true;
    if(r[0x31]>6 || r[0x31]==5)return false;
    if(c<6 && !(r[0x38] || r[0x39]))return true;
    if(c<6 && std::all_of(r.begin()+0x3a,r.begin()+0x3f,[](auto v){return v==64;}))return true;
    return c==4 && r[0x3b]==r[0x3c] && r[0x3c]==r[0x3d];
}
}
