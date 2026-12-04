#pragma once

#include <array>
#include <cstdint>

namespace gehenna::adel::backends {

// Reconstructed software-reference contract, not hardware SC-series evidence.
// VSC.vxd SHA-256 c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439.
// AAE28 / DAT1A2C34 establish five 0x3c-byte blocks in this order.
enum class Vsc32ControllerSource : std::uint8_t {
    modulation, pitchBend, channelPressure, customCc1, customCc2
};

enum Vsc32ControllerDirty : std::uint8_t {
    vsc32ControllerPitch = 1u << 0,
    vsc32ControllerGain = 1u << 1,
    vsc32ControllerLfoRate = 1u << 2,
    vsc32ControllerPitchLfo = 1u << 3,
    vsc32ControllerTvaLfo = 1u << 4,
    vsc32ControllerTvfCutoff = 1u << 5,
    vsc32ControllerTvfLfo = 1u << 6
};

struct Vsc32ControllerBlock {
    float value{};                    // native +00
    float pitchDepth{};               // +04
    float pitchContribution{};        // +08
    float tvaGainDepth{};              // +0c
    float tvaGainContribution{1.0F};   // +10
    float lfoRateDepth{};              // +14
    std::int32_t lfoRateContribution{};// +18, integer (not a float)
    float pitchLfoDepth{};             // +1c
    float pitchLfoContribution{};      // +20
    float tvaLfoDepth{};               // +24
    float tvaLfoContribution{};        // +28
    float tvfCutoffDepth{};            // +2c
    float tvfCutoffContribution{};     // +30
    float tvfLfoDepth{};               // +34
    float tvfLfoContribution{};        // +38
};
static_assert(sizeof(Vsc32ControllerBlock) == 0x3c);

struct Vsc32ControllerAggregates {
    float pitchCents{};        // part +2f8, five contributions summed
    float tvaGain{1.0F};       // +300, five contributions multiplied
    std::int32_t lfoRate{};    // +308, five integer contributions summed
    float pitchLfo{};          // +310
    float tvaLfo{};            // +318
    float tvfCutoff{};         // +320
    float tvfLfo{};            // +328
};

// Fixed-size, allocation-free, pointer-free state for one already-routed part.
struct Vsc32ControllerState {
    std::array<Vsc32ControllerBlock, 5> blocks{};
    Vsc32ControllerAggregates aggregates{};
    // Original channel ingress word0, shared by RPN and NRPN byte pairs.
    // A9799 initializes the null value; A75EF nulls it on CC121.
    std::uint16_t parameterSelect{0x3fff};
    // Last CC6 combined entry is pointer-free derived routing metadata. The
    // original ingress persistently stores only the pending CC38 LSB word+6.
    std::uint16_t dataEntry{};
    std::uint8_t dataEntryMsb{};
    std::uint8_t dataEntryLsb{};
    std::array<std::uint8_t, 2> customCcNumbers{16, 17};
    bool receiveControlChange{true};    // native part +1b2
    bool receiveModulation{true};       // +1b7
    bool receivePitchBend{true};        // +1af
    bool receiveChannelPressure{true};  // +1b0
    bool receiveRpn{true};              // +1b5
};

struct Vsc32ControllerUpdate {
    bool handled{};
    bool changed{};
    std::uint8_t dirtyAggregates{};
};

// Cold engine reset: native AAE28 block defaults and A9799 null ingress.
// A protocol GS reset restores blocks but must preserve ingress history at
// the caller; CC121 is a different reset implemented by ApplyControllerMidi.
void vsc32ResetControllerState(Vsc32ControllerState&) noexcept;

// MIDI must already be routed to the part. Status channel bits are ignored.
// CC custom lanes run before the standard CC dispatch (A9FB1 -> ACA85).
// Selectors98/100 and99/101 share low/high bytes; CC38 stages LSB, CC6
// dispatches using the combined value. These ingress writes are ungated.
// CC121 nulls selection/resets MW/PB; pressure/custom/staging survive.
[[nodiscard]] Vsc32ControllerUpdate vsc32ApplyControllerMidi(
    Vsc32ControllerState&, std::uint8_t status,
    std::uint8_t data1, std::uint8_t data2 = 0) noexcept;

// Caller validates Roland DT1 identity/checksum and routes the part first.
// middle=0x1p: receive gates / custom CC numbers; middle=0x2p: range rows.
// low source groups 00/10/20/40/50 select MW/PB/CAT/CC1/CC2 respectively;
// within each group: pitch, cutoff, gain, rate, pitch-LFO, TVF-LFO, TVA-LFO.
[[nodiscard]] Vsc32ControllerUpdate vsc32ApplyControllerGs(
    Vsc32ControllerState&, std::uint8_t middle,
    std::uint8_t low, std::uint8_t value) noexcept;

// RPN00 ignores cents and clamps MSB semitones to24 (AB7AA). CC/RPN gates
// apply, but the pitch-bend receive gate does not gate this range writer.
[[nodiscard]] Vsc32ControllerUpdate vsc32SetControllerPitchBendSensitivity(
    Vsc32ControllerState&, std::uint8_t semitones,
    std::uint8_t cents = 0) noexcept;

// Validate normalized bounds, admitted depth bounds, exact contribution joins
// and aggregates before restoring external state. No allocation or repair.
[[nodiscard]] bool vsc32ControllerStateValid(const Vsc32ControllerState&) noexcept;

} // namespace gehenna::adel::backends
