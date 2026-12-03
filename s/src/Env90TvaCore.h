#pragma once
#include <array>
#include <cstdint>
#include <span>

namespace qnd {
// First native-TVA implementation slice. All durations and elapsed values are
// caller-prepared native integer sample units, never host seconds. This core
// owns no MIDI clock, pedal, voice retirement, shaping edits or gain ramp.
enum class Env90TvaStage { attack, decay, sustain, release, ended };
struct Env90TvaResult {
    std::int32_t level{}; // Native evaluator 0..1000, not linear amplitude.
    std::uint64_t nextUpdateSamples{};
    Env90TvaStage stage{Env90TvaStage::ended};
    bool operator==(const Env90TvaResult&) const = default;
};
struct Env90GainTarget {
    std::int32_t signedIndex{}, value{};
    std::uint32_t offset{};
};
class Env90TvaCore {
public:
    using AttackCurve=std::array<std::int16_t,201>;
    // Preparation only. Copies a qualified immutable table; rejects malformed
    // tables instead of silently substituting a linear or synthetic curve.
    explicit Env90TvaCore(const AttackCurve& curve);
    bool beforeRelease(std::uint64_t attack, std::uint64_t decay,
                       std::uint16_t sustain, std::uint64_t elapsed,
                       Env90TvaResult& result) const noexcept;
    bool release(std::uint16_t startLevel, std::uint64_t duration,
                 std::uint64_t elapsed, Env90TvaResult& result) const noexcept;
    static bool attenuation(std::int32_t level, std::int32_t& result) noexcept;
    // The caller must supply actual gain words. This does not synthesize the
    // native runtime-generated x87/CRT gain table or combine channel gains.
    static Env90GainTarget gainTarget(std::int32_t input,
                                     std::span<const std::int32_t,1001> table) noexcept;
private:
    AttackCurve curve_;
};
} // namespace qnd
