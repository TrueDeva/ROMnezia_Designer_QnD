#pragma once

#include "gehenna/adel/render.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel {

constexpr std::size_t midiPortCount = 2;
constexpr std::size_t midiChannelCount = 16;
// GS Rx. CHANNEL uses the value 16 (0x10) for OFF; MIDI channel indices remain
// zero-based 0..15 everywhere else in the reducer and ADEL projections.
inline constexpr std::uint8_t midiReceiveChannelOff =
    static_cast<std::uint8_t>(midiChannelCount);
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

// MIDI channel-mode controllers are kept separate from the GS assign mode:
// the former is a per-channel receive/voice contract (CC124..127), while the
// latter is a Roland module allocation setting.
enum class MidiChannelMode : std::uint8_t {
  omniOff = 124,
  omniOn = 125,
  mono = 126,
  poly = 127,
};

// MIDI 1.0 bounds the Mono Mode On data byte to 0..16. Zero is the
// specification's special "number of channels equals receiver voices"
// value; other channel-mode data bytes retain the ordinary 7-bit domain.
inline constexpr bool midiChannelModeValueValid(
    const MidiChannelMode mode, const std::uint8_t value) noexcept {
  return value < 128U &&
         (mode != MidiChannelMode::mono || value <= midiChannelCount);
}

enum class MidiReceiveMask : std::uint8_t {
  notes,
  programChange,
  bankSelect,
  bankSelectLsb,
  controlChange,
  pitchBend,
  channelPressure,
  modulation,
  volume,
  pan,
  expression,
  holdPedal,
  sostenuto,
  portamento,
  portamentoControl,
  effectSends,
  rpn,
  nrpn,
  dataEntry,
  channelMode,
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
  std::uint8_t channelPressure{};
  std::uint8_t volume{100};
  std::uint8_t pan{64};
  std::uint8_t expression{127};
  std::uint8_t portamentoTime{};
  std::uint8_t portamentoControl{};
  std::uint8_t reverbSend{40};
  std::uint8_t chorusSend{};
  std::uint8_t delaySend{};
  bool holdPedal{};
  bool sostenutoPedal{};
  bool portamento{};
  bool softPedal{};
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
  bool receivePitchBend{true};
  bool receiveChannelPressure{true};
  bool receiveModulation{true};
  bool receiveVolume{true};
  bool receivePan{true};
  bool receiveExpression{true};
  bool receiveHoldPedal{true};
  bool receiveSostenuto{true};
  bool receivePortamento{true};
  bool receivePortamentoControl{true};
  bool receiveEffectSends{true};
  bool receiveRpn{true};
  bool receiveDataEntry{true};
  bool receiveChannelMode{true};

  MidiChannelMode channelMode{MidiChannelMode::poly};
  // Preserve the data byte carried by channel-mode messages.  It is the
  // requested mono voice count for CC126 (and remains observable for the
  // other mode selectors), rather than being discarded after decoding the
  // controller number.
  std::uint8_t channelModeValue{};
  // MIDI Channel Mode 122 (Local Control) is a persistent routing state. It
  // is intentionally separate from Reset All Controllers (CC121), which does
  // not alter Local Control.
  bool localControl{true};
  std::uint64_t allSoundOffGeneration{};
  std::uint64_t allNotesOffGeneration{};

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
  // The recovered GS part tables overlap several named controls but also
  // expose contiguous opaque regions. Keep the wire bytes and write masks so
  // ADEL projections remain lossless without inventing private meanings.
  std::array<std::uint8_t, 16> flagBlockRaw{};
  std::uint16_t flagBlockWrittenMask{};
  std::array<std::uint8_t, 16> voiceReserveRaw{};
  std::uint16_t voiceReserveWrittenMask{};
  GsToneMap toneMapNumber{GsToneMap::selected};
  GsToneMap selectedToneMap{GsToneMap::sc88};
  bool eqEnabled{true};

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
  std::uint8_t masterVolume{127};
  std::uint8_t masterKeyShift{64};
  std::uint8_t masterPan{64};
  // Universal real-time master tuning uses a separate state pair from the
  // GS four-byte master-tune field and per-part RPN tuning.
  std::uint16_t universalMasterFineTune{8192};
  std::uint8_t universalMasterCoarseTune{64};
  // Universal real-time 04/05 parameter-list writes retain the raw accepted
  // list values separately from the GS-named effect fields.  The recovered
  // VSC handlers expose private field indices, not a proven public semantic
  // crosswalk; preserving these bytes keeps the ADEL state lossless without
  // inventing owner-DSP names.
  std::array<std::uint8_t, 2> universalReverbParameters{};
  std::array<std::uint8_t, 5> universalChorusParameters{};
  GsReverbState reverb{};
  GsChorusState chorus{};
  GsDelayState delay{};
  GsEqState eq{};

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

// VSC 3.2's Performance page exposes these values independently of MIDI
// state.  Keep them typed and deterministic so a native ADEL backend can
// publish them without depending on the legacy UI or owner DLL.
enum class Vsc32SampleRate : std::uint32_t {
  hz11025 = 11'025,
  hz22050 = 22'050,
  hz44100 = 44'100,
};

struct Vsc32PerformanceSettings {
  Vsc32SampleRate sampleRate{Vsc32SampleRate::hz22050};
  std::uint16_t maxPolyphony{64};
  std::uint8_t cpuLoadLimitPercent{70};
  std::uint16_t responseTenthsMs{4'535};
  std::uint8_t volumePercent{80};
  bool reverbEnabled{true};
  bool chorusEnabled{true};
  bool delayEnabled{true};
  bool tvfEnabled{true};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return (sampleRate == Vsc32SampleRate::hz11025 ||
            sampleRate == Vsc32SampleRate::hz22050 ||
            sampleRate == Vsc32SampleRate::hz44100) &&
           // The VSC performance page is backed by a 128-voice owner
           // allocator.  Do not allow a native caller to publish a setting
           // that the documented VSC model cannot represent.
           maxPolyphony > 0 && maxPolyphony <= 128 &&
           cpuLoadLimitPercent <= 100 && responseTenthsMs > 0 &&
           volumePercent <= 100;
  }

  friend bool operator==(const Vsc32PerformanceSettings&,
                         const Vsc32PerformanceSettings&) = default;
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

// Fixed-size, allocation-free GS device state. It owns protocol state only: no
// sample handles, DSP objects, JUCE types, or backend-specific patch records.
class GsDeviceState final {
public:
  GsDeviceState() noexcept;

  void reset(MidiResetMode mode) noexcept;
  void clearDiagnostics() noexcept { diagnostics_ = {}; }

  // GM1 System On requires a minimum 50 ms quiet interval before subsequent
  // traffic.  The reducer has no wall clock, so callers advance this explicit
  // deterministic guard from their scheduler.
  void advanceTimeMs(std::uint32_t elapsedMs) noexcept;
  [[nodiscard]] bool gm1ResetGuardActive() const noexcept {
    return gm1ResetGuardRemainingMs_ != 0;
  }
  [[nodiscard]] std::uint32_t gm1ResetGuardRemainingMs() const noexcept {
    return gm1ResetGuardRemainingMs_;
  }
  [[nodiscard]] bool setReceiveMask(std::size_t port, std::size_t channel,
                                    MidiReceiveMask mask, bool enabled) noexcept;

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
  std::uint32_t gm1ResetGuardRemainingMs_{};
};

// Compatibility name retained while callers migrate to the explicit device
// terminology.
using MidiState = GsDeviceState;

} // namespace gehenna::adel
