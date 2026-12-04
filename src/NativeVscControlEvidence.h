#pragma once
#include <array>
#include <cstdint>

namespace qnd {
// Independently measured Designer response on the pinned native renderer.
// A witness is an implementation qualification, not original-engine parity
// or a claim that every key/velocity/phase has the same audible response.
struct NativeVscControlWitness {
    unsigned profile, tone, partial, bank, program, note, velocity, mask;
    // Signed endpoint; magnitude 1 = 100 ms Note Off, 2 = 500 ms Note Off.
    std::array<std::int8_t,7> probes;
};
#include "NativeVscControlEvidence.inc"
inline constexpr auto nativeVscControlMasks = [] {
    std::array<std::uint8_t,9000> masks{};
    for (const auto& row : nativeVscControlWitnesses)
        if (row.profile < 3 && row.tone < 1500 && row.partial < 2)
            masks[row.profile*3000+row.tone*2+row.partial]=std::uint8_t(row.mask&127U);
    return masks;
}();
inline constexpr std::uint8_t nativeVscControlMask(unsigned profile,unsigned tone,unsigned partial) noexcept {
    return profile < 3 && tone < 1500 && partial < 2
        ? nativeVscControlMasks[profile*3000+tone*2+partial] : 0;
}
inline const NativeVscControlWitness* nativeVscControlWitness(unsigned profile,unsigned tone,unsigned partial) noexcept {
    for (const auto& row : nativeVscControlWitnesses)
        if (row.profile==profile && row.tone==tone && row.partial==partial) return &row;
    return nullptr;
}
}
