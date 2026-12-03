#pragma once

#include "PatchControls.h"

namespace qnd::mu10 {

// Settled SWP00 pitch words from fresh resets at velocities 1, 80 and 127.
// The six original zones keep their pinned 12–107 tables.
constexpr std::uint16_t oboeEdgePitchWord(unsigned key) noexcept {
    constexpr std::array<std::uint16_t, 12> low{
        0xa797U, 0xb405U, 0xb443U, 0xb483U, 0xb4c8U, 0xb511U,
        0xb55eU, 0xb5b0U, 0xb606U, 0xb662U, 0xb6c3U, 0xb72aU};
    constexpr std::array<std::uint16_t, 20> high{
        0x3611U, 0x366dU, 0x36cfU, 0x3737U, 0x3546U, 0x3597U, 0x35ecU,
        0x3646U, 0x36a5U, 0x370bU, 0x3776U, 0x37e7U, 0x4430U, 0x4470U,
        0x44b3U, 0x44fbU, 0x4546U, 0x4597U, 0x45ecU, 0x4646U};
    if (key < low.size()) return low[key];
    if (key >= 108U && key <= 127U) return high[key - 108U];
    return 0;
}

constexpr std::int16_t oboeEdgeQkOffset(unsigned key) noexcept {
    return key < 12U ? -160 : 8086;
}

constexpr std::int8_t oboeGloOffset(unsigned key) noexcept {
    return key >= 112U ? 14 : key >= 87U && key <= 97U ? 4 : 0;
}

struct AttackRegisters {
    std::uint8_t speed;
    std::uint8_t level;
};

inline AttackRegisters oboeAttack(bool upperDescriptor, std::uint8_t value) noexcept {
    // Oboe's two descriptor bases and the shared XG attack cap at values 65–127.
    // See yamaha-mu10-oboe-attack-decay-controls and the full pitch-EG attack table trace.
    constexpr std::array<std::uint8_t, 63> cap{
        41,38,36,34,33,31,29,28,27,26,25,24,23,23,22,22,
        21,21,20,20,19,18,17,17,17,16,15,15,14,14,13,13,
        13,12,12,12,11,11,10,10,9,9,9,8,8,8,7,7,
        6,6,6,5,5,4,4,3,3,3,2,2,2,1,1};
    const int base = upperDescriptor ? 0x30 : 0x3f;
    const int rate = value <= 64
        ? std::min(63, base + (65 - value) / 2)
        : std::min(base, int(cap[value - 65]));
    if (rate == 63) return {0x7f, 0x00};
    return {static_cast<std::uint8_t>(0x80 | (rate * 2)), 0xff};
}

inline std::uint8_t oboeRelease(std::uint8_t original, std::uint8_t value) noexcept {
    // XG cap from the 128-value Oboe Release Time sweep. Keep the two
    // original descriptor rates encoded in the decoded/generated controls.
    constexpr std::array<std::uint8_t, 63> cap{
        45,44,44,43,42,41,41,41,40,39,38,37,36,35,34,34,
        33,33,33,32,32,31,31,30,30,29,29,28,28,27,27,26,
        26,25,25,25,24,24,23,23,22,22,21,21,20,20,20,19,
        18,18,17,17,17,16,16,15,14,14,14,13,13,12,12};
    const int base = (original & 0x7f) / 2;
    const int rate = value <= 64
        ? std::min(55, base + (65 - value) / 2)
        : std::min(base, int(cap[value - 65]));
    return static_cast<std::uint8_t>(rate * 2);
}

inline int oboePanelOffset(float amount) noexcept {
    if (!std::isfinite(amount)) return 0;
    const auto bounded = std::clamp(amount, -1.0f, 1.0f);
    return static_cast<int>(std::lround(bounded * (bounded < 0.f ? 64.f : 63.f)));
}

inline std::uint8_t oboeControlValue(std::uint8_t midiValue, int panelOffset) noexcept {
    return static_cast<std::uint8_t>(std::clamp(midiValue + panelOffset, 0, 127));
}

// XG part cutoff curve and CC71 cutoff-cap order. Use the existing
// key/velocity Q/K baseline so Original also works from generated libraries.
constexpr std::uint16_t oboeFilterWord(std::uint16_t originalCutoff,
                                      bool upperDescriptor, std::uint8_t cutoff,
                                      std::uint8_t resonance, int envelopeOffset = 0) noexcept {
    const int authored = upperDescriptor ? 8 : 0;
    const int bias = resonance - 64;
    const int magnitude = bias < 0 ? std::max(0, authored + bias) : std::max(authored, bias);
    const int packedResonance = (magnitude * 4) & 0xf8;
    const int limit = packedResonance < 0x20 ? 0x7c0 : 0x7ff;
    const int requested = originalCutoff + envelopeOffset + (cutoff - 64) * 16;
    return static_cast<std::uint16_t>((packedResonance << 8) | std::clamp(requested, 1, limit));
}

constexpr std::int32_t oboeFilterResonance(std::uint16_t word) noexcept {
    const unsigned code = (word >> 11U) + 4U;
    return static_cast<std::int32_t>((16U - (code & 7U)) << (4U - (code >> 3U)));
}

// SWP00 software-reference cutoff interpolation. One unit can move on a
// qualifying 44.1 kHz tick. The current frame uses the pre-step coefficient.
constexpr bool oboeCutoffStepDue(std::uint32_t clock, bool transitioning) noexcept {
    const unsigned phaseShift = transitioning ? 2U : 6U;
    const unsigned pattern = transitioning ? 0xeaaaU : 0xeaeaU;
    return (clock & ((1U << phaseShift) - 1U)) == 0U
        && (pattern & (0x8000U >> ((clock >> phaseShift) & 15U))) != 0U;
}

constexpr int oboeFilterHeldLevel(std::uint8_t velocity) noexcept {
    // Both factory descriptors use the same filter EG depth curve. These
    // are the velocity thresholds for each successive 64-unit level.
    constexpr std::array<std::uint8_t, 11> thresholds{13,39,51,59,69,76,86,94,102,111,119};
    return 1856 + 64 * static_cast<int>(
        std::upper_bound(thresholds.begin(), thresholds.end(), velocity) - thresholds.begin());
}

constexpr std::uint8_t oboeFilterVelocity(std::uint8_t velocity, bool softPedal) noexcept {
    // CC67 shifts the Note On index in the filter curve. Indices 0 and 1
    // share the first entry, so keep the filter initializer's 1–127 range.
    return softPedal ? static_cast<std::uint8_t>(std::max(1, int(velocity) - 32)) : velocity;
}

class OboeFilterRelease {
public:
    void start(std::uint8_t velocity) noexcept {
        heldLevel_ = currentLevel_ = oboeFilterHeldLevel(velocity);
        // The XG Oboe trace puts the first service at about 354 reference
        // ticks and the recurring ones about 458 ticks apart. QnD uses
        // those counts in place of the variable firmware scheduler.
        ticksUntilStep_ = 354;
    }

    bool running() const noexcept { return ticksUntilStep_ != 0; }

    int cutoffOffset() const noexcept { return currentLevel_ / 4 - heldLevel_ / 4; }

    bool advance() noexcept {
        if (!running() || --ticksUntilStep_ != 0) return false;
        const auto previous = cutoffOffset();
        currentLevel_ -= 2;
        if (currentLevel_ != 0) ticksUntilStep_ = 458;
        return cutoffOffset() != previous;
    }

private:
    int heldLevel_{};
    int currentLevel_{};
    unsigned ticksUntilStep_{};
};

constexpr std::int32_t oboePortamentoStepQ8(std::uint8_t time) noexcept {
    // Signed displacement uses 256 fractions per pitch unit. These are the
    // advances witnessed in the sealed MU-10 portamento timer sweep. Time
    // zero bypasses the table and completes a running glide at its next visit.
    constexpr std::array<std::int32_t, 128> steps{
        0, 552960, 430080, 307200, 245760, 215040, 184320, 155648,
        122880, 116736, 107520, 98816, 93696, 84480, 76800, 69120,
        61440, 57856, 52736, 47616, 43008, 37888, 33280, 29184,
        23040, 22080, 21120, 20160, 19200, 18240, 17280, 16320,
        15360, 14880, 14400, 13920, 13440, 12960, 12480, 12000,
        11520, 11040, 10560, 10080, 9600, 9120, 8640, 8160,
        7680, 7520, 7360, 7200, 7040, 6880, 6720, 6560,
        6400, 6240, 6080, 5920, 5760, 5600, 5440, 5280,
        5120, 4960, 4800, 4640, 4480, 4320, 4160, 4000,
        3840, 3680, 3520, 3360, 3200, 3040, 2880, 2720,
        2560, 2432, 2304, 2176, 2048, 1920, 1792, 1664,
        1536, 1488, 1440, 1392, 1344, 1296, 1248, 1200,
        1152, 1104, 1056, 1008, 960, 912, 864, 816,
        768, 736, 704, 672, 640, 608, 576, 544,
        512, 480, 448, 416, 384, 352, 320, 288,
        256, 224, 192, 160, 128, 96, 64, 32};
    return steps[time];
}

class OboePortamento {
public:
    void start(std::uint8_t previousKey, std::uint8_t destination, std::uint8_t time) noexcept {
        offsetQ8_ = time == 0 ? 0 : (int(previousKey) - int(destination)) * 100 * 256;
        // The packed-wave XG trace has a first visit at 76 model samples
        // and subsequent visits near 450. Use fixed 44.1 kHz tick counts.
        ticksUntilVisit_ = offsetQ8_ == 0 ? 0U : 76U;
    }

    // Arithmetic shift carries negative fractions toward the next lower
    // integer, matching the signed firmware accumulator.
    int pitchUnits() const noexcept { return offsetQ8_ >> 8; }

    bool advance(std::uint8_t time) noexcept {
        if (ticksUntilVisit_ == 0 || --ticksUntilVisit_ != 0) return false;
        const auto previous = pitchUnits();
        if (time == 0) {
            offsetQ8_ = 0;
        } else {
            const auto step = oboePortamentoStepQ8(time);
            offsetQ8_ = offsetQ8_ < 0 ? std::min<std::int32_t>(offsetQ8_ + step, 0)
                                      : std::max<std::int32_t>(offsetQ8_ - step, 0);
            if (pitchUnits() != 0) ticksUntilVisit_ = 450U;
            else offsetQ8_ = 0;
        }
        return pitchUnits() != previous;
    }

private:
    std::int32_t offsetQ8_{};
    unsigned ticksUntilVisit_{};
};

inline PatchControlProfile oboeControlProfile(bool fullRange) {
    PatchControlProfile profile;
    const int first = fullRange ? 0 : 12, last = fullRange ? 127 : 107;
    profile.runtimeFidelity = std::string(fullRange ? "MU-10 Experimental Oboe, keys 0–127 (128 keys). "
                                                   : "MU-10 Experimental Oboe, keys 12–107 (96 keys). ") +
        "Bounded MAME software reference, "
        "not native SWP00 or hardware parity. TVA Attack and Release edit the volume envelope. "
        "TVF Cutoff and Resonance respond on held notes using the XG part curve. "
        "The factory filter envelope lowers cutoff during release. "
        "CC5 and CC65 control polyphonic portamento. CC67 softens the filter on new notes. "
        "Overlapping strikes of the same key release in strike order. "
        "TVA Decay and TVF envelope editing are unavailable.";
    for (auto& control : profile.controls) {
        control.availability = ControlAvailability::notImplemented;
        control.reason = "Editing is unavailable for this stage of the experimental Oboe.";
    }
    auto& attack = profile.controls[static_cast<std::size_t>(PatchControl::tvaAttack)];
    attack.availability = ControlAvailability::available;
    attack.reason = "Sets volume attack on the next note. Also responds to MIDI CC73.";
    attack.mappingEvidence = "MU-10 XG Attack Time converter and modeled Oboe register writes";
    attack.behaviourEvidence = "Attack controls take effect at the next Note On.";
    attack.targets = {
        {0, first, 86, 1, 127, {0x7f, 0x00}, "SWP00 attack speed and level bytes", "Oboe lower descriptor"},
        {0, 87, last, 1, 127, {0xe0, 0xff}, "SWP00 attack speed and level bytes", "Oboe upper descriptor"}
    };
    auto& release = profile.controls[static_cast<std::size_t>(PatchControl::tvaRelease)];
    release.availability = ControlAvailability::available;
    release.reason = "Sets volume release, including a tail still releasing. Also responds to MIDI CC72.";
    release.mappingEvidence = "MU-10 XG Oboe Release Time sweep and modeled release register writes";
    release.behaviourEvidence = "While sustain is up, held notes and active release tails take the new rate.";
    release.targets = {
        {0, first, 86, 1, 127, {0xcc, 0xff}, "SWP00 Note Off speed and level bytes", "Oboe lower descriptor"},
        {0, 87, last, 1, 127, {0xd0, 0xff}, "SWP00 Note Off speed and level bytes", "Oboe upper descriptor"}
    };
    auto& cutoff = profile.controls[static_cast<std::size_t>(PatchControl::cutoff)];
    cutoff.availability = ControlAvailability::available;
    cutoff.reason = "Moves the filter cutoff smoothly, including on held notes. Original uses the Oboe's key and velocity response.";
    cutoff.mappingEvidence = "MU-10 XG part cutoff curve, Oboe key and velocity Q/K maps";
    cutoff.behaviourEvidence = "Held Oboe cutoff targets slew from the current coefficient in the SWP00 software model.";
    cutoff.targets = {
        {0, first, last, 1, 127, {64}, "XG part cutoff (64 = original)", "Factory Oboe key and velocity Q/K"}
    };
    auto& resonance = profile.controls[static_cast<std::size_t>(PatchControl::resonance)];
    resonance.availability = ControlAvailability::available;
    resonance.reason = "Changes emphasis around the cutoff on held notes. The original amount varies by key range.";
    resonance.mappingEvidence = "MU-10 CC71 resonance packing, Oboe descriptor bases and cutoff cap";
    resonance.behaviourEvidence = "Resonance updates live while the cutoff continues from its current coefficient.";
    resonance.targets = {
        {0, first, 86, 1, 127, {0}, "Authored resonance", "Oboe lower descriptor"},
        {0, 87, last, 1, 127, {8}, "Authored resonance", "Oboe upper descriptor"}
    };
    return profile;
}

} // namespace qnd::mu10
