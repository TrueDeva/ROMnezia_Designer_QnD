#include "gehenna/adel/backends/vsc32_controllers.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace gehenna::adel::backends {
namespace {

// F32 operands and explicit original FSTP boundaries. Wide intermediates keep
// the original no-intermediate-F32 five-source aggregate evaluation order.
constexpr float kUnipolarScale = 0.007874015718698502F; // DAT1A01F4
constexpr float kPitchLfoScale = 4.724409580230713F;    // DAT1A0A44
constexpr float kTvfLfoScale = 18.89763832092285F;      // DAT1A0A40

constexpr std::size_t index(Vsc32ControllerSource source) noexcept
{
    return static_cast<std::size_t>(source);
}

void merge(Vsc32ControllerUpdate& target, Vsc32ControllerUpdate value) noexcept
{
    target.handled = target.handled || value.handled;
    target.changed = target.changed || value.changed;
    target.dirtyAggregates |= value.dirtyAggregates;
}

void aggregate(Vsc32ControllerState& state, std::uint8_t lanes) noexcept
{
    const auto& b = state.blocks;
    if ((lanes & vsc32ControllerPitch) != 0)
        state.aggregates.pitchCents = static_cast<float>(
            static_cast<double>(b[0].pitchContribution) + b[1].pitchContribution
            + b[2].pitchContribution + b[3].pitchContribution + b[4].pitchContribution);
    if ((lanes & vsc32ControllerGain) != 0)
        state.aggregates.tvaGain = static_cast<float>(
            static_cast<double>(b[0].tvaGainContribution) * b[1].tvaGainContribution
            * b[2].tvaGainContribution * b[3].tvaGainContribution * b[4].tvaGainContribution);
    if ((lanes & vsc32ControllerLfoRate) != 0)
        state.aggregates.lfoRate = b[0].lfoRateContribution + b[1].lfoRateContribution
            + b[2].lfoRateContribution + b[3].lfoRateContribution + b[4].lfoRateContribution;
    if ((lanes & vsc32ControllerPitchLfo) != 0)
        state.aggregates.pitchLfo = static_cast<float>(
            static_cast<double>(b[0].pitchLfoContribution) + b[1].pitchLfoContribution
            + b[2].pitchLfoContribution + b[3].pitchLfoContribution + b[4].pitchLfoContribution);
    if ((lanes & vsc32ControllerTvaLfo) != 0)
        state.aggregates.tvaLfo = static_cast<float>(
            static_cast<double>(b[0].tvaLfoContribution) + b[1].tvaLfoContribution
            + b[2].tvaLfoContribution + b[3].tvaLfoContribution + b[4].tvaLfoContribution);
    if ((lanes & vsc32ControllerTvfCutoff) != 0)
        state.aggregates.tvfCutoff = static_cast<float>(
            static_cast<double>(b[0].tvfCutoffContribution) + b[1].tvfCutoffContribution
            + b[2].tvfCutoffContribution + b[3].tvfCutoffContribution + b[4].tvfCutoffContribution);
    if ((lanes & vsc32ControllerTvfLfo) != 0)
        state.aggregates.tvfLfo = static_cast<float>(
            static_cast<double>(b[0].tvfLfoContribution) + b[1].tvfLfoContribution
            + b[2].tvfLfoContribution + b[3].tvfLfoContribution + b[4].tvfLfoContribution);
}

void contribution(Vsc32ControllerBlock& b, std::uint8_t lane) noexcept
{
    const auto product = [value = b.value](float depth) {
        return static_cast<float>(static_cast<double>(value) * depth);
    };
    switch (lane) {
    case vsc32ControllerPitch: b.pitchContribution = product(b.pitchDepth); break;
    case vsc32ControllerGain: {
        // AD1B7 stores the linear factor before squaring it (AD1BA..1CC).
        const auto factor = static_cast<float>(
            static_cast<double>(b.value) * b.tvaGainDepth + 1.0);
        b.tvaGainContribution = static_cast<float>(static_cast<double>(factor) * factor);
        break;
    }
    case vsc32ControllerLfoRate:
        // Native A48CE uses truncation towards zero, not nearest rounding.
        b.lfoRateContribution = static_cast<std::int32_t>(
            static_cast<double>(b.value) * b.lfoRateDepth);
        break;
    case vsc32ControllerPitchLfo: b.pitchLfoContribution = product(b.pitchLfoDepth); break;
    case vsc32ControllerTvaLfo: b.tvaLfoContribution = product(b.tvaLfoDepth); break;
    case vsc32ControllerTvfCutoff: b.tvfCutoffContribution = product(b.tvfCutoffDepth); break;
    case vsc32ControllerTvfLfo: b.tvfLfoContribution = product(b.tvfLfoDepth); break;
    default: break;
    }
}

Vsc32ControllerUpdate setValue(Vsc32ControllerState& state,
    Vsc32ControllerSource source, float value) noexcept
{
    auto& b = state.blocks[index(source)];
    Vsc32ControllerUpdate result{true, false, 0};
    if (b.value == value)
        return result;
    b.value = value;
    result.changed = true;
    // AD0FC deliberately skips zero-depth lanes; range setters remove an old
    // contribution when a nonzero active source's depth is changed to zero.
    if (b.pitchDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerPitch;
    if (b.tvaGainDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerGain;
    if (b.lfoRateDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerLfoRate;
    if (b.pitchLfoDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerPitchLfo;
    if (b.tvaLfoDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerTvaLfo;
    if (b.tvfCutoffDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerTvfCutoff;
    if (b.tvfLfoDepth != 0.0F) result.dirtyAggregates |= vsc32ControllerTvfLfo;
    for (std::uint8_t lane = 1; lane <= vsc32ControllerTvfLfo; lane <<= 1)
        if ((result.dirtyAggregates & lane) != 0) contribution(b, lane);
    aggregate(state, result.dirtyAggregates);
    return result;
}

Vsc32ControllerUpdate setDepth(Vsc32ControllerState& state,
    Vsc32ControllerSource source, std::uint8_t lane, float value) noexcept
{
    auto& b = state.blocks[index(source)];
    float* depth = nullptr;
    switch (lane) {
    case vsc32ControllerPitch: depth = &b.pitchDepth; break;
    case vsc32ControllerGain: depth = &b.tvaGainDepth; break;
    case vsc32ControllerLfoRate: depth = &b.lfoRateDepth; break;
    case vsc32ControllerPitchLfo: depth = &b.pitchLfoDepth; break;
    case vsc32ControllerTvaLfo: depth = &b.tvaLfoDepth; break;
    case vsc32ControllerTvfCutoff: depth = &b.tvfCutoffDepth; break;
    case vsc32ControllerTvfLfo: depth = &b.tvfLfoDepth; break;
    default: return {};
    }
    Vsc32ControllerUpdate result{true, false, 0};
    if (*depth == value) return result;
    *depth = value;
    result.changed = true;
    if (b.value != 0.0F) {
        contribution(b, lane);
        aggregate(state, lane);
        result.dirtyAggregates = lane;
    }
    return result;
}

} // namespace

void vsc32ResetControllerState(Vsc32ControllerState& state) noexcept
{
    state = {};
    // Literal scalar initialization evidence DAT1A2AB8 / DAT1A2AF8.
    state.blocks[index(Vsc32ControllerSource::modulation)].pitchLfoDepth = 47.24409484863281F;
    state.blocks[index(Vsc32ControllerSource::pitchBend)].pitchDepth = 200.0F;
}

Vsc32ControllerUpdate vsc32ApplyControllerMidi(Vsc32ControllerState& state,
    std::uint8_t status, std::uint8_t data1, std::uint8_t data2) noexcept
{
    if (data1 > 127 || data2 > 127) return {};
    const auto command = static_cast<std::uint8_t>(status & 0xf0);
    if (command == 0xe0) {
        if (!state.receivePitchBend) return {true, false, 0};
        const auto bend = static_cast<int>(data1) + (static_cast<int>(data2) << 7) - 8192;
        return setValue(state, Vsc32ControllerSource::pitchBend,
            static_cast<float>(static_cast<double>(bend) / 8192.0));
    }
    if (command == 0xd0) {
        if (!state.receiveChannelPressure) return {true, false, 0};
        return setValue(state, Vsc32ControllerSource::channelPressure,
            static_cast<float>(static_cast<double>(data1) * kUnipolarScale));
    }
    if (command != 0xb0) return {};
    Vsc32ControllerUpdate result{};
    if (state.receiveControlChange) {
        const auto value = static_cast<float>(static_cast<double>(data2) * kUnipolarScale);
        for (std::size_t lane = 0; lane != 2; ++lane) {
            if (data1 == state.customCcNumbers[lane])
                merge(result, setValue(state, lane == 0
                    ? Vsc32ControllerSource::customCc1 : Vsc32ControllerSource::customCc2, value));
        }
        if (data1 == 1 && state.receiveModulation)
            merge(result, setValue(state, Vsc32ControllerSource::modulation, value));
    }
    if (data1 == 1) result.handled = true;
    // A9FB1 accepts these channel ingress operations independently of part
    // receive gates. Only the eventual selected producer applies its gates.
    if (data1 == 98 || data1 == 100) {
        const auto selector = static_cast<std::uint16_t>((state.parameterSelect & 0x3f80U) | data2);
        merge(result, {true, state.parameterSelect != selector, 0});
        state.parameterSelect = selector;
    } else if (data1 == 99 || data1 == 101) {
        const auto selector = static_cast<std::uint16_t>(
            (state.parameterSelect & 0x007fU) | (static_cast<std::uint16_t>(data2) << 7U));
        merge(result, {true, state.parameterSelect != selector, 0});
        state.parameterSelect = selector;
    } else if (data1 == 38) {
        merge(result, {true, state.dataEntryLsb != data2, 0});
        state.dataEntryLsb = data2;
    } else if (data1 == 6) {
        const auto entry = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(data2) << 7U) | state.dataEntryLsb);
        merge(result, {true, state.dataEntry != entry, 0});
        state.dataEntry = entry;
        state.dataEntryMsb = data2;
        if (state.parameterSelect == 0)
            merge(result, vsc32SetControllerPitchBendSensitivity(state, data2, state.dataEntryLsb));
    }
    if (data1 == 121) {
        // A7646 calls the ungated writers directly. CAT/CC1/CC2 survive.
        merge(result, {true, state.parameterSelect != 0x3fffU, 0});
        state.parameterSelect = 0x3fffU;
        merge(result, setValue(state, Vsc32ControllerSource::pitchBend, 0.0F));
        merge(result, setValue(state, Vsc32ControllerSource::modulation, 0.0F));
    }
    return result;
}

Vsc32ControllerUpdate vsc32ApplyControllerGs(Vsc32ControllerState& state,
    std::uint8_t middle, std::uint8_t low, std::uint8_t value) noexcept
{
    if (value > 127) return {};
    if ((middle & 0xf0) == 0x10) {
        bool* gate = nullptr;
        switch (low) {
        case 0x03: gate = &state.receivePitchBend; break;
        case 0x04: gate = &state.receiveChannelPressure; break;
        case 0x06: gate = &state.receiveControlChange; break;
        case 0x09: gate = &state.receiveRpn; break;
        case 0x0b: gate = &state.receiveModulation; break;
        case 0x1f:
        case 0x20: {
            // A8386 ignores numbers >=96 rather than clamping them.
            if (value >= 96) return {true, false, 0};
            auto& number = state.customCcNumbers[low == 0x1f ? 0 : 1];
            const bool changed = number != value;
            number = value;
            return {true, changed, 0};
        }
        default: return {};
        }
        const bool changed = *gate != (value != 0);
        *gate = value != 0;
        return {true, changed, 0};
    }
    if ((middle & 0xf0) != 0x20 || low > 0x5b) return {};
    const auto group = static_cast<std::uint8_t>(low >> 4);
    const auto parameter = static_cast<std::uint8_t>(low & 0x0f);
    if (group == 3 || parameter > 6) return {true, false, 0};
    const auto source = static_cast<Vsc32ControllerSource>(group < 3 ? group : group - 1);
    const auto signedValue = static_cast<int>(value) - 64;
    switch (parameter) {
    case 0: {
        const int lower = source == Vsc32ControllerSource::pitchBend ? 64 : 40;
        const auto admitted = std::clamp(static_cast<int>(value), lower, 88);
        return setDepth(state, source, vsc32ControllerPitch,
            static_cast<float>((admitted - 64) * 100));
    }
    case 1: return setDepth(state, source, vsc32ControllerTvfCutoff,
        static_cast<float>(signedValue * 150));
    case 2: return setDepth(state, source, vsc32ControllerGain,
        static_cast<float>(static_cast<double>(signedValue) * 0.015625));
    case 3: return setDepth(state, source, vsc32ControllerLfoRate,
        static_cast<float>(static_cast<double>(signedValue) * 0.9921875));
    case 4: return setDepth(state, source, vsc32ControllerPitchLfo,
        static_cast<float>(static_cast<double>(value) * kPitchLfoScale));
    case 5: return setDepth(state, source, vsc32ControllerTvfLfo,
        static_cast<float>(static_cast<double>(value) * kTvfLfoScale));
    case 6: return setDepth(state, source, vsc32ControllerTvaLfo,
        static_cast<float>(static_cast<double>(value) * kUnipolarScale));
    default: return {};
    }
}

Vsc32ControllerUpdate vsc32SetControllerPitchBendSensitivity(Vsc32ControllerState& state,
    std::uint8_t semitones, std::uint8_t cents) noexcept
{
    if (semitones > 127 || cents > 127) return {};
    if (!state.receiveControlChange || !state.receiveRpn) return {true, false, 0};
    // AB7B8 bounds the combined14bit entry at0xc00, then AB7CE discards LSB.
    // Consequently all cents are ignored and values above24 become24.
    return setDepth(state, Vsc32ControllerSource::pitchBend, vsc32ControllerPitch,
        static_cast<float>(std::min(static_cast<int>(semitones), 24) * 100));
}

bool vsc32ControllerStateValid(const Vsc32ControllerState& state) noexcept
{
    // A byte-corrupted serialized bool must be rejected before it is read as
    // a bool (which would itself have an invalid object representation).
    const std::array<const bool*, 5> gates{&state.receiveControlChange,
        &state.receiveModulation, &state.receivePitchBend,
        &state.receiveChannelPressure, &state.receiveRpn};
    for (const auto* gate : gates)
        if (*reinterpret_cast<const unsigned char*>(gate) > 1U) return false;
    if (state.parameterSelect > 0x3fffU || state.dataEntry > 0x3fffU
        || state.dataEntryLsb > 127U || state.dataEntryMsb > 127U
        || state.dataEntryMsb != static_cast<std::uint8_t>(state.dataEntry >> 7U)) return false;
    if (state.customCcNumbers[0] >= 96 || state.customCcNumbers[1] >= 96) return false;
    const auto bounded = [](float value, float lower, float upper) {
        return std::isfinite(value) && value >= lower && value <= upper;
    };
    auto expected = state;
    for (std::size_t i = 0; i != state.blocks.size(); ++i) {
        const auto& b = state.blocks[i];
        const bool bend = i == index(Vsc32ControllerSource::pitchBend);
        if (!bounded(b.value, bend ? -1.0F : 0.0F, bend ? 8191.0F / 8192.0F : 1.0F)
            || !bounded(b.pitchDepth, bend ? 0.0F : -2400.0F, 2400.0F)
            || !bounded(b.tvaGainDepth, -1.0F, 63.0F / 64.0F)
            || !bounded(b.lfoRateDepth, -63.5F, 62.5078125F)
            || !bounded(b.pitchLfoDepth, 0.0F, 600.0F)
            || !bounded(b.tvaLfoDepth, 0.0F, 1.0F)
            || !bounded(b.tvfCutoffDepth, -9600.0F, 9450.0F)
            || !bounded(b.tvfLfoDepth, 0.0F, 2400.0F)) return false;
        for (std::uint8_t lane = 1; lane <= vsc32ControllerTvfLfo; lane <<= 1)
            contribution(expected.blocks[i], lane);
        const auto& e = expected.blocks[i];
        if (b.pitchContribution != e.pitchContribution
            || b.tvaGainContribution != e.tvaGainContribution
            || b.lfoRateContribution != e.lfoRateContribution
            || b.pitchLfoContribution != e.pitchLfoContribution
            || b.tvaLfoContribution != e.tvaLfoContribution
            || b.tvfCutoffContribution != e.tvfCutoffContribution
            || b.tvfLfoContribution != e.tvfLfoContribution) return false;
    }
    aggregate(expected, 0x7f);
    const auto& a = state.aggregates;
    const auto& e = expected.aggregates;
    return a.pitchCents == e.pitchCents && a.tvaGain == e.tvaGain
        && a.lfoRate == e.lfoRate && a.pitchLfo == e.pitchLfo
        && a.tvaLfo == e.tvaLfo && a.tvfCutoff == e.tvfCutoff && a.tvfLfo == e.tvfLfo;
}

} // namespace gehenna::adel::backends
