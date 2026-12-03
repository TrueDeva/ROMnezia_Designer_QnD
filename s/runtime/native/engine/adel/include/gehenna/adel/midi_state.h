#pragma once

#include "gehenna/adel/efx/scva_insertion_routing.h"
#include "gehenna/adel/render.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel {

constexpr std::size_t midiPortCount = 2;
constexpr std::size_t midiChannelCount = 16;
constexpr std::size_t gsPartCount = midiPortCount * midiChannelCount;
constexpr std::size_t gsDrumMapCount = 2;
constexpr std::size_t gsDrumKeyCount = 128;
constexpr std::size_t gsUnsupportedWriteJournalCapacity = 32;

enum class MidiResetMode : std::uint8_t {
  gm1,
  gm2,
  gs,
};

enum class MidiApplyResult : std::uint8_t {
  ignored,
  changed,
  reset,
  invalid,
  unsupported,
};

enum class GsSystemMode : std::uint8_t {
  singleModule = 0,
  doubleModule = 1,
};

// Raw map numbers are part of the resolved device state. SC-88 hardware uses
// selected/SC-55/SC-88; later Sound Canvas implementations add the remaining
// values without changing the backend-neutral contract.
enum class GsToneMap : std::uint8_t {
  selected = 0,
  sc55 = 1,
  sc88 = 2,
  sc88Pro = 3,
  sc8820 = 4,
};

enum class GsAssignMode : std::uint8_t {
  single = 0,
  limitedMulti = 1,
  fullMulti = 2,
};

enum class GsParameterSelect : std::uint8_t {
  none,
  rpn,
  nrpn,
};

enum class RolandDt1DecodeStatus : std::uint8_t {
  ok,
  invalidFraming,
  notRoland,
  notGsModel,
  notDataSet1,
  missingData,
  invalidDataByte,
  invalidChecksum,
};

struct GsAddress {
  std::uint8_t high{};
  std::uint8_t middle{};
  std::uint8_t low{};

  friend bool operator==(const GsAddress&, const GsAddress&) = default;
};

[[nodiscard]] GsAddress incrementGsAddress(GsAddress address) noexcept;

struct RolandDt1MessageView {
  std::uint8_t deviceId{};
  std::uint8_t modelId{};
  GsAddress address{};
  std::span<const std::uint8_t> data;
};

struct RolandDt1DecodeResult {
  RolandDt1DecodeStatus status{RolandDt1DecodeStatus::invalidFraming};
  RolandDt1MessageView message{};

  [[nodiscard]] bool ok() const noexcept { return status == RolandDt1DecodeStatus::ok; }
};

// Accepts either an on-wire F0...F7 message or the unframed payload exposed by
// common plug-in APIs. A trailing F7 on an otherwise unframed SMF payload is
// also accepted. The returned data span aliases the caller's storage.
[[nodiscard]] RolandDt1DecodeResult
decodeRolandGsDt1(std::span<const std::uint8_t> bytes) noexcept;

struct GsToneSelection {
  std::uint8_t bankMsb{};
  std::uint8_t bankLsb{};
  std::uint8_t program{};
  GsToneMap resolvedMap{GsToneMap::sc88};

  friend bool operator==(const GsToneSelection&, const GsToneSelection&) = default;
};

struct MidiChannelState {
  // Bank Select is pending until Program Change. tone is the active, resolved
  // selection a waveform provider is allowed to consume.
  std::uint8_t bankMsb{};
  std::uint8_t bankLsb{};
  GsToneSelection tone{};

  std::uint8_t modulation{};
  std::uint8_t volume{100};
  std::uint8_t pan{64};
  std::uint8_t expression{127};
  std::uint8_t reverbSend{40};
  std::uint8_t chorusSend{};
  std::uint8_t delaySend{};
  // Roland/VSC portamento controller lanes. CC#5 is the owner speed-table
  // selector consumed by FUN_001ADB10; CC#65/84 retain the standard switch
  // and source-note controls for backends that implement the voice join.
  std::uint8_t portamentoTime{};
  bool portamentoSwitch{};
  std::uint8_t portamentoControl{0xffU};
  std::uint16_t pitchBend{8192};
  std::uint8_t pitchBendSensitivity{2};
  std::uint16_t masterFineTune{8192};
  std::uint8_t masterCoarseTune{64};
  GsParameterSelect parameterSelect{GsParameterSelect::none};
  std::uint8_t rpnMsb{127};
  std::uint8_t rpnLsb{127};
  std::uint8_t nrpnMsb{127};
  std::uint8_t nrpnLsb{127};
  std::uint8_t dataEntryMsb{};
  std::uint8_t dataEntryLsb{};

  std::uint8_t receiveChannel{};
  bool receiveProgramChange{true};
  bool receiveControlChange{true};
  bool receiveBankSelect{true};
  bool receiveBankSelectLsb{true};
  bool receiveNrpn{true};
  bool receiveNotes{true};

  GsAssignMode assignMode{GsAssignMode::limitedMulti};
  std::uint8_t rhythmMap{}; // 0=normal, 1=Map 1, 2=Map 2.
  std::uint8_t keyShift{64};
  std::uint8_t velocitySenseDepth{64};
  std::uint8_t velocitySenseOffset{64};
  std::uint8_t keyboardRangeLow{};
  std::uint8_t keyboardRangeHigh{127};
  std::uint8_t cc1Controller{16};
  std::uint8_t cc2Controller{17};
  std::array<std::uint8_t, 8> toneModify{64, 64, 64, 64, 64, 64, 64, 64};
  std::array<std::uint8_t, 12> scaleTuning{64, 64, 64, 64, 64, 64,
                                          64, 64, 64, 64, 64, 64};
  GsToneMap toneMapNumber{GsToneMap::selected};
  GsToneMap selectedToneMap{GsToneMap::sc88};
  bool eqEnabled{true};
  bool efxAssigned{};

  [[nodiscard]] bool drumPart() const noexcept { return rhythmMap != 0; }

  friend bool operator==(const MidiChannelState&, const MidiChannelState&) = default;
};

struct GsReverbState {
  std::uint8_t macro{4};
  std::uint8_t character{4};
  std::uint8_t preLowPassFilter{};
  std::uint8_t level{64};
  std::uint8_t time{64};
  std::uint8_t delayFeedback{};
  std::uint8_t predelayTime{};

  friend bool operator==(const GsReverbState&, const GsReverbState&) = default;
};

struct GsChorusState {
  std::uint8_t macro{2};
  std::uint8_t preLowPassFilter{};
  std::uint8_t level{64};
  std::uint8_t feedback{8};
  std::uint8_t delay{80};
  std::uint8_t rate{3};
  std::uint8_t depth{19};
  std::uint8_t sendToReverb{};
  std::uint8_t sendToDelay{};

  friend bool operator==(const GsChorusState&, const GsChorusState&) = default;
};

struct GsDelayState {
  std::uint8_t macro{};
  std::uint8_t preLowPassFilter{};
  std::uint8_t timeCenter{0x61};
  std::uint8_t timeRatioLeft{1};
  std::uint8_t timeRatioRight{1};
  std::uint8_t levelCenter{127};
  std::uint8_t levelLeft{};
  std::uint8_t levelRight{};
  std::uint8_t level{64};
  std::uint8_t feedback{0x50};
  std::uint8_t sendToReverb{};

  friend bool operator==(const GsDelayState&, const GsDelayState&) = default;
};

struct GsEqState {
  std::uint8_t lowFrequency{};  // 0=200 Hz, 1=400 Hz.
  std::int8_t lowGainDb{};
  std::uint8_t highFrequency{}; // 0=3 kHz, 1=6 kHz.
  std::int8_t highGainDb{};

  friend bool operator==(const GsEqState&, const GsEqState&) = default;
};

struct MidiGlobalState {
  std::array<std::uint8_t, 4> masterTune{0, 4, 0, 0};
  // Universal MIDI fine-tune (14-bit, center 8192) is distinct from the GS
  // 0x40:0x00 master-tune byte lane and is retained for live pitch joins.
  std::uint16_t universalFineTune{8192};
  std::uint8_t masterVolume{127};
  std::uint8_t masterKeyShift{64};
  std::uint8_t masterPan{64};
  GsReverbState reverb{};
  GsChorusState chorus{};
  GsDelayState delay{};
  GsEqState eq{};
  efx::ScvaEfxRoutingState insertionEfxRouting{};

  friend bool operator==(const MidiGlobalState&, const MidiGlobalState&) = default;
};

struct GsDrumKeyState {
  // Bit n records that parameter n was explicitly overridden after the current
  // Drum Set was selected. Unmarked values must come from the selected bank's
  // immutable drum definition rather than from invented generic defaults.
  std::uint16_t overrideMask{};
  std::uint8_t playNote{};
  std::int8_t pitchCoarse{};
  std::uint8_t level{127};
  std::uint8_t assignGroup{};
  std::uint8_t pan{64};
  std::uint8_t reverbSend{127};
  std::uint8_t chorusSend{127};
  std::uint8_t delaySend{127};
  bool receiveNoteOff{};
  bool receiveNoteOn{true};

  friend bool operator==(const GsDrumKeyState&, const GsDrumKeyState&) = default;
};

struct GsDrumMapState {
  std::array<GsDrumKeyState, gsDrumKeyCount> keys{};

  friend bool operator==(const GsDrumMapState&, const GsDrumMapState&) = default;
};

struct GsModuleState {
  MidiGlobalState global{};
  std::array<GsDrumMapState, gsDrumMapCount> drumMaps{};

  friend bool operator==(const GsModuleState&, const GsModuleState&) = default;
};

struct GsSystemState {
  GsSystemMode mode{GsSystemMode::singleModule};
  std::array<std::uint8_t, gsPartCount> channelMessageRxPort{};

  friend bool operator==(const GsSystemState&, const GsSystemState&) = default;
};

struct GsUnsupportedWrite {
  GsAddress address{};
  std::uint8_t value{};
  std::uint8_t sourcePort{};

  friend bool operator==(const GsUnsupportedWrite&, const GsUnsupportedWrite&) = default;
};

struct GsReducerDiagnostics {
  std::uint64_t generation{};
  std::uint64_t midi1Messages{};
  std::uint64_t dt1Messages{};
  std::uint64_t dt1DataBytes{};
  std::uint64_t appliedDt1Bytes{};
  std::uint64_t unsupportedDt1Bytes{};
  std::uint64_t invalidMessages{};
  std::array<GsUnsupportedWrite, gsUnsupportedWriteJournalCapacity> unsupportedWrites{};
  std::size_t unsupportedWriteCount{};
  bool unsupportedWriteOverflow{};

  friend bool operator==(const GsReducerDiagnostics&, const GsReducerDiagnostics&) = default;
};

// A value-only copy of the protocol reducer.  Backends use this to put their
// MIDI/GS control plane into a portable instance snapshot without exposing
// mutable references to the live reducer.
struct GsDeviceStateSnapshot {
  std::array<MidiChannelState, gsPartCount> parts{};
  std::array<GsModuleState, midiPortCount> modules{};
  GsSystemState system{};
  GsReducerDiagnostics diagnostics{};

  friend bool operator==(const GsDeviceStateSnapshot&,
                         const GsDeviceStateSnapshot&) = default;
};

// Fixed-size, allocation-free GS device state. It owns protocol state only: no
// sample handles, DSP objects, JUCE types, or backend-specific patch records.
class GsDeviceState final {
public:
  GsDeviceState() noexcept;

  void reset(MidiResetMode mode) noexcept;
  void clearDiagnostics() noexcept { diagnostics_ = {}; }

  [[nodiscard]] MidiApplyResult applyMidi1(std::span<const std::uint8_t> message) noexcept {
    return applyMidi1(0, message);
  }
  [[nodiscard]] MidiApplyResult applyMidi1(std::size_t sourcePort,
                                           std::span<const std::uint8_t> message) noexcept;
  [[nodiscard]] MidiApplyResult applySysEx(std::span<const std::uint8_t> message) noexcept {
    return applySysEx(0, message);
  }
  [[nodiscard]] MidiApplyResult applySysEx(std::size_t sourcePort,
                                           std::span<const std::uint8_t> message) noexcept;
  [[nodiscard]] MidiApplyResult applyEvent(const RenderEvent& event) noexcept {
    return applyEvent(0, event);
  }
  [[nodiscard]] MidiApplyResult applyEvent(std::size_t sourcePort,
                                           const RenderEvent& event) noexcept;

  [[nodiscard]] const MidiChannelState& channel(std::size_t index) const noexcept {
    return parts_[index < gsPartCount ? index : 0];
  }
  [[nodiscard]] const MidiChannelState& part(std::size_t port,
                                             std::size_t channel) const noexcept;
  [[nodiscard]] const std::array<MidiChannelState, gsPartCount>& parts() const noexcept {
    return parts_;
  }
  [[nodiscard]] const MidiGlobalState& global(std::size_t module = 0) const noexcept;
  [[nodiscard]] const GsModuleState& module(std::size_t index) const noexcept {
    return modules_[index < midiPortCount ? index : 0];
  }
  [[nodiscard]] const GsSystemState& system() const noexcept { return system_; }
  [[nodiscard]] const GsReducerDiagnostics& diagnostics() const noexcept {
    return diagnostics_;
  }

  [[nodiscard]] GsDeviceStateSnapshot snapshot() const noexcept {
    return {parts_, modules_, system_, diagnostics_};
  }
  void restore(const GsDeviceStateSnapshot& snapshot) noexcept {
    parts_ = snapshot.parts;
    modules_ = snapshot.modules;
    system_ = snapshot.system;
    diagnostics_ = snapshot.diagnostics;
  }

private:
  static void resetChannelControllers(MidiChannelState& channel) noexcept;
  void resetModule(std::size_t module, MidiResetMode mode) noexcept;
  void resetFromMessage(std::size_t sourcePort, MidiResetMode mode) noexcept;
  void setSystemMode(GsSystemMode mode) noexcept;
  MidiApplyResult applyRolandDataSet(std::size_t sourcePort,
                                     const RolandDt1MessageView& message) noexcept;
  MidiApplyResult applyRolandParameter(std::size_t sourcePort, GsAddress address,
                                       std::uint8_t value) noexcept;
  void recordUnsupported(std::size_t sourcePort, GsAddress address,
                         std::uint8_t value) noexcept;

  std::array<MidiChannelState, gsPartCount> parts_{};
  std::array<GsModuleState, midiPortCount> modules_{};
  GsSystemState system_{};
  GsReducerDiagnostics diagnostics_{};
};

// Compatibility name retained while callers migrate to the explicit device
// terminology.
using MidiState = GsDeviceState;

} // namespace gehenna::adel
