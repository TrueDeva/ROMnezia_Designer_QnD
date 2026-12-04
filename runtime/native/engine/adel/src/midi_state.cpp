#include "gehenna/adel/midi_state.h"

#include <algorithm>
#include <array>

namespace gehenna::adel {
namespace {

constexpr std::uint8_t rolandManufacturerId = 0x41;
constexpr std::uint8_t gsModelId = 0x42;
constexpr std::uint8_t dataSet1Command = 0x12;

constexpr std::size_t clampPort(const std::size_t port) noexcept {
  return port < midiPortCount ? port : 0;
}

constexpr std::size_t blockToChannel(const std::uint8_t block) noexcept {
  if (block == 0) return 9;
  if (block <= 9) return static_cast<std::size_t>(block - 1);
  return static_cast<std::size_t>(block);
}

constexpr GsToneMap mapFromRaw(const std::uint8_t raw,
                               const GsToneMap selected) noexcept {
  switch (raw) {
    case 0: return selected;
    case 1: return GsToneMap::sc55;
    case 2: return GsToneMap::sc88;
    case 3: return GsToneMap::sc88Pro;
    case 4: return GsToneMap::sc8820;
    default: return selected;
  }
}

constexpr std::span<const std::uint8_t>
unframeSysEx(std::span<const std::uint8_t> bytes, bool& valid) noexcept {
  valid = false;
  if (bytes.empty()) return {};
  if (bytes.front() == 0xf0) {
    if (bytes.size() < 3 || bytes.back() != 0xf7) return {};
    valid = true;
    return bytes.subspan(1, bytes.size() - 2);
  }
  valid = true;
  if (bytes.back() == 0xf7) return bytes.first(bytes.size() - 1);
  return bytes;
}

constexpr std::int8_t signedCentered(const std::uint8_t value) noexcept {
  return static_cast<std::int8_t>(static_cast<int>(value) - 64);
}

constexpr std::uint16_t drumOverrideBit(const std::uint8_t parameter) noexcept {
  return parameter < 10 ? static_cast<std::uint16_t>(1U << parameter) : 0;
}

constexpr std::uint16_t drumPitchCoarseOverride = 1U << 10U;

} // namespace

GsAddress incrementGsAddress(GsAddress address) noexcept {
  if (++address.low < 0x80) return address;
  address.low = 0;
  if (++address.middle < 0x80) return address;
  address.middle = 0;
  address.high = static_cast<std::uint8_t>((address.high + 1U) & 0x7fU);
  return address;
}

RolandDt1DecodeResult decodeRolandGsDt1(
    const std::span<const std::uint8_t> bytes) noexcept {
  bool framingValid = false;
  const auto body = unframeSysEx(bytes, framingValid);
  if (!framingValid || body.size() < 9) {
    return {RolandDt1DecodeStatus::invalidFraming, {}};
  }
  if (body[0] != rolandManufacturerId)
    return {RolandDt1DecodeStatus::notRoland, {}};
  for (const auto value : body.subspan(1)) {
    if ((value & 0x80U) != 0)
      return {RolandDt1DecodeStatus::invalidDataByte, {}};
  }
  if (body[2] != gsModelId)
    return {RolandDt1DecodeStatus::notGsModel, {}};
  if (body[3] != dataSet1Command)
    return {RolandDt1DecodeStatus::notDataSet1, {}};

  const auto data = body.subspan(7, body.size() - 8);
  if (data.empty()) return {RolandDt1DecodeStatus::missingData, {}};
  std::uint32_t sum = 0;
  for (std::size_t index = 4; index + 1 < body.size(); ++index) sum += body[index];
  const auto expected = static_cast<std::uint8_t>((128U - (sum & 0x7fU)) & 0x7fU);
  if (expected != body.back())
    return {RolandDt1DecodeStatus::invalidChecksum, {}};

  return {RolandDt1DecodeStatus::ok,
          {body[1], body[2], {body[4], body[5], body[6]}, data}};
}

GsDeviceState::GsDeviceState() noexcept {
  system_.mode = GsSystemMode::singleModule;
  for (std::size_t index = 0; index < gsPartCount; ++index)
    system_.channelMessageRxPort[index] =
        static_cast<std::uint8_t>(index / midiChannelCount);
  reset(MidiResetMode::gs);
  clearDiagnostics();
}

void GsDeviceState::resetChannelControllers(MidiChannelState& channel) noexcept {
  channel.modulation = 0;
  channel.expression = 127;
  channel.portamentoTime = 0;
  channel.portamentoSwitch = false;
  channel.portamentoControl = 0xffU;
  channel.pitchBend = 8192;
  channel.parameterSelect = GsParameterSelect::none;
  channel.rpnMsb = 127;
  channel.rpnLsb = 127;
  channel.nrpnMsb = 127;
  channel.nrpnLsb = 127;
  channel.dataEntryMsb = 0;
  channel.dataEntryLsb = 0;
}

void GsDeviceState::resetModule(const std::size_t moduleIndex,
                                const MidiResetMode mode) noexcept {
  const auto module = clampPort(moduleIndex);
  modules_[module] = {};
  for (std::size_t map = 0; map < gsDrumMapCount; ++map) {
    for (std::size_t key = 0; key < gsDrumKeyCount; ++key) {
      auto& state = modules_[module].drumMaps[map].keys[key];
      state = {};
      state.playNote = static_cast<std::uint8_t>(key);
      state.level = 127;
      state.pan = 64;
      state.reverbSend = 127;
      state.chorusSend = 127;
      state.delaySend = 127;
      state.receiveNoteOn = true;
    }
  }

  const auto firstPart = module * midiChannelCount;
  for (std::size_t channelIndex = 0; channelIndex < midiChannelCount; ++channelIndex) {
    auto& partState = parts_[firstPart + channelIndex];
    const auto selectedMap = partState.selectedToneMap;
    partState = {};
    partState.receiveChannel = static_cast<std::uint8_t>(channelIndex);
    partState.selectedToneMap = selectedMap;
    partState.toneMapNumber = GsToneMap::selected;
    partState.tone = {0, 0, 0, selectedMap};
    if (channelIndex == 9) {
      partState.assignMode = GsAssignMode::single;
      partState.rhythmMap = 1;
    }
    if (mode == MidiResetMode::gm1) {
      partState.receiveBankSelect = false;
      partState.receiveBankSelectLsb = false;
      partState.receiveNrpn = false;
    } else if (mode == MidiResetMode::gm2) {
      partState.receiveNrpn = false;
    }
  }
}

void GsDeviceState::reset(const MidiResetMode mode) noexcept {
  resetModule(0, mode);
  resetModule(1, mode);
  ++diagnostics_.generation;
}

void GsDeviceState::resetFromMessage(const std::size_t sourcePort,
                                     const MidiResetMode mode) noexcept {
  if (system_.mode == GsSystemMode::singleModule) {
    reset(mode);
    return;
  }
  resetModule(clampPort(sourcePort), mode);
  ++diagnostics_.generation;
}

void GsDeviceState::setSystemMode(const GsSystemMode mode) noexcept {
  system_.mode = mode;
  for (std::size_t index = 0; index < gsPartCount; ++index)
    system_.channelMessageRxPort[index] =
        static_cast<std::uint8_t>(index / midiChannelCount);
  // The SC-88 manual specifies that System Mode Set performs initialization and
  // leaves Bank Select and NRPN reception enabled, matching GS initialization.
  reset(MidiResetMode::gs);
}

const MidiChannelState& GsDeviceState::part(const std::size_t port,
                                            const std::size_t channel) const noexcept {
  const auto index = clampPort(port) * midiChannelCount +
                     (channel < midiChannelCount ? channel : 0);
  return parts_[index];
}

const MidiGlobalState& GsDeviceState::global(const std::size_t module) const noexcept {
  const auto effective = system_.mode == GsSystemMode::singleModule ? 0 : clampPort(module);
  return modules_[effective].global;
}

MidiApplyResult GsDeviceState::applyMidi1(
    const std::size_t sourcePort,
    const std::span<const std::uint8_t> message) noexcept {
  if (sourcePort >= midiPortCount || message.size() < 2 || message.size() > 3) {
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }
  const auto status = message[0];
  if ((status & 0x80U) == 0 || status >= 0xf0U) {
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }
  for (std::size_t index = 1; index < message.size(); ++index) {
    if ((message[index] & 0x80U) != 0) {
      ++diagnostics_.invalidMessages;
      return MidiApplyResult::invalid;
    }
  }

  const auto command = static_cast<std::uint8_t>(status & 0xf0U);
  const auto inputChannel = static_cast<std::uint8_t>(status & 0x0fU);
  if (((command == 0xc0U || command == 0xd0U) && message.size() != 2) ||
      ((command != 0xc0U && command != 0xd0U) && message.size() != 3)) {
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }

  ++diagnostics_.midi1Messages;
  bool matched = false;
  bool changed = false;
  for (std::size_t partIndex = 0; partIndex < gsPartCount; ++partIndex) {
    auto& partState = parts_[partIndex];
    if (system_.channelMessageRxPort[partIndex] != sourcePort ||
        partState.receiveChannel != inputChannel)
      continue;
    matched = true;

    if (command == 0x80U || command == 0x90U || command == 0xa0U || command == 0xd0U)
      continue;

    if (command == 0xc0U) {
      if (!partState.receiveProgramChange) continue;
      partState.tone.bankMsb = partState.receiveBankSelect ? partState.bankMsb : 0;
      partState.tone.bankLsb =
          partState.receiveBankSelectLsb ? partState.bankLsb : 0;
      partState.tone.program = message[1];
      partState.tone.resolvedMap =
          mapFromRaw(partState.tone.bankLsb, partState.selectedToneMap);
      partState.toneMapNumber = static_cast<GsToneMap>(
          partState.tone.bankLsb <= 4 ? partState.tone.bankLsb : 0);
      changed = true;
      continue;
    }

    if (command == 0xe0U) {
      partState.pitchBend = static_cast<std::uint16_t>(
          static_cast<std::uint16_t>(message[1]) |
          (static_cast<std::uint16_t>(message[2]) << 7U));
      changed = true;
      continue;
    }

    if (command != 0xb0U || !partState.receiveControlChange) continue;
    const auto controller = message[1];
    const auto value = message[2];
    switch (controller) {
      case 0:
        if (partState.receiveBankSelect) {
          partState.bankMsb = value;
          changed = true;
        }
        break;
      case 1: partState.modulation = value; changed = true; break;
      case 5: partState.portamentoTime = value; changed = true; break;
      case 6: {
        partState.dataEntryMsb = value;
        if (partState.parameterSelect == GsParameterSelect::rpn) {
          if (partState.rpnMsb == 0 && partState.rpnLsb == 0)
            partState.pitchBendSensitivity = value;
          else if (partState.rpnMsb == 0 && partState.rpnLsb == 1)
            partState.masterFineTune = static_cast<std::uint16_t>(
                (static_cast<std::uint16_t>(value) << 7U) | partState.dataEntryLsb);
          else if (partState.rpnMsb == 0 && partState.rpnLsb == 2)
            partState.masterCoarseTune = value;
          else
            break;
          changed = true;
        } else if (partState.parameterSelect == GsParameterSelect::nrpn &&
                   partState.receiveNrpn) {
          const auto msb = partState.nrpnMsb;
          const auto lsb = partState.nrpnLsb;
          if (msb == 0x01) {
            std::size_t modify = 8;
            switch (lsb) {
              case 0x08: modify = 0; break;
              case 0x09: modify = 1; break;
              case 0x20: modify = 2; break;
              case 0x21: modify = 3; break;
              case 0x63: modify = 4; break;
              case 0x64: modify = 5; break;
              case 0x66: modify = 6; break;
              case 0x0a: modify = 7; break;
              default: break;
            }
            if (modify < partState.toneModify.size()) {
              partState.toneModify[modify] = value;
              changed = true;
            }
          } else if (partState.rhythmMap >= 1 && partState.rhythmMap <= 2 &&
                     lsb < gsDrumKeyCount) {
            const auto group = partIndex / midiChannelCount;
            const auto module = system_.mode == GsSystemMode::singleModule ? 0 : group;
            auto& key = modules_[module]
                            .drumMaps[partState.rhythmMap - 1]
                            .keys[lsb];
            switch (msb) {
              case 0x18:
                key.pitchCoarse = signedCentered(value);
                key.overrideMask |= drumPitchCoarseOverride;
                changed = true;
                break;
              case 0x1a: key.level = value; key.overrideMask |= drumOverrideBit(2); changed = true; break;
              case 0x1c: key.pan = value; key.overrideMask |= drumOverrideBit(4); changed = true; break;
              case 0x1d: key.reverbSend = value; key.overrideMask |= drumOverrideBit(5); changed = true; break;
              case 0x1e: key.chorusSend = value; key.overrideMask |= drumOverrideBit(6); changed = true; break;
              case 0x1f: key.delaySend = value; key.overrideMask |= drumOverrideBit(9); changed = true; break;
              default: break;
            }
          }
        }
        break;
      }
      case 7: partState.volume = value; changed = true; break;
      case 10: partState.pan = value; changed = true; break;
      case 11: partState.expression = value; changed = true; break;
      case 32:
        if (partState.receiveBankSelect) {
          partState.bankLsb = partState.receiveBankSelectLsb ? value : 0;
          changed = true;
        }
        break;
      case 38:
        partState.dataEntryLsb = value;
        if (partState.parameterSelect == GsParameterSelect::rpn &&
            partState.rpnMsb == 0 && partState.rpnLsb == 1) {
          partState.masterFineTune = static_cast<std::uint16_t>(
              (static_cast<std::uint16_t>(partState.dataEntryMsb) << 7U) | value);
          changed = true;
        }
        break;
      case 65: partState.portamentoSwitch = value >= 64U; changed = true; break;
      case 91: partState.reverbSend = value; changed = true; break;
      case 93: partState.chorusSend = value; changed = true; break;
      case 94: partState.delaySend = value; changed = true; break;
      case 84: partState.portamentoControl = value; changed = true; break;
      case 98:
        partState.nrpnLsb = value;
        partState.parameterSelect = GsParameterSelect::nrpn;
        changed = true;
        break;
      case 99:
        partState.nrpnMsb = value;
        partState.parameterSelect = GsParameterSelect::nrpn;
        changed = true;
        break;
      case 100:
        partState.rpnLsb = value;
        partState.parameterSelect =
            partState.rpnMsb == 127 && value == 127 ? GsParameterSelect::none
                                                    : GsParameterSelect::rpn;
        changed = true;
        break;
      case 101:
        partState.rpnMsb = value;
        partState.parameterSelect =
            value == 127 && partState.rpnLsb == 127 ? GsParameterSelect::none
                                                    : GsParameterSelect::rpn;
        changed = true;
        break;
      case 120:
      case 123:
        changed = true;
        break;
      case 121:
        resetChannelControllers(partState);
        changed = true;
        break;
      default: break;
    }
  }

  if (changed) {
    ++diagnostics_.generation;
    return MidiApplyResult::changed;
  }
  return matched ? MidiApplyResult::ignored : MidiApplyResult::ignored;
}

void GsDeviceState::recordUnsupported(const std::size_t sourcePort,
                                      const GsAddress address,
                                      const std::uint8_t value) noexcept {
  if (diagnostics_.unsupportedWriteCount < diagnostics_.unsupportedWrites.size()) {
    diagnostics_.unsupportedWrites[diagnostics_.unsupportedWriteCount++] =
        {address, value, static_cast<std::uint8_t>(sourcePort)};
  } else {
    diagnostics_.unsupportedWriteOverflow = true;
  }
}

MidiApplyResult GsDeviceState::applyRolandParameter(
    const std::size_t sourcePort, const GsAddress address,
    const std::uint8_t value) noexcept {
  if (address.high == 0x00) {
    if (address.middle == 0x00 && address.low == 0x7f && value <= 1) {
      setSystemMode(static_cast<GsSystemMode>(value));
      return MidiApplyResult::reset;
    }
    if (address.middle == 0x01 && address.low < gsPartCount && value <= 1) {
      system_.channelMessageRxPort[address.low] = value;
      return MidiApplyResult::changed;
    }
    return MidiApplyResult::unsupported;
  }

  const bool oppositeSide = address.high == 0x50 || address.high == 0x51;
  const auto normalizedHigh = static_cast<std::uint8_t>(
      oppositeSide ? address.high - 0x10U : address.high);
  const auto group = clampPort(sourcePort) ^ static_cast<std::size_t>(oppositeSide);
  const auto module = system_.mode == GsSystemMode::singleModule ? 0 : group;

  if (normalizedHigh == 0x41) {
    const auto map = static_cast<std::size_t>(address.middle >> 4U);
    const auto parameter = static_cast<std::uint8_t>(address.middle & 0x0fU);
    if (map >= gsDrumMapCount || address.low >= gsDrumKeyCount)
      return MidiApplyResult::unsupported;
    auto& key = modules_[module].drumMaps[map].keys[address.low];
    switch (parameter) {
      case 1: key.playNote = value; break;
      case 2: key.level = value; break;
      case 3: key.assignGroup = value; break;
      case 4: key.pan = value; break;
      case 5: key.reverbSend = value; break;
      case 6: key.chorusSend = value; break;
      case 7: key.receiveNoteOff = value != 0; break;
      case 8: key.receiveNoteOn = value != 0; break;
      case 9: key.delaySend = value; break;
      default: return MidiApplyResult::unsupported;
    }
    key.overrideMask |= drumOverrideBit(parameter);
    return MidiApplyResult::changed;
  }

  if (normalizedHigh != 0x40) return MidiApplyResult::unsupported;
  auto& common = modules_[module].global;
  if (address.middle == 0x00) {
    if (address.low <= 3) common.masterTune[address.low] = value;
    else if (address.low == 0x04) common.masterVolume = value;
    else if (address.low == 0x05) common.masterKeyShift = value;
    else if (address.low == 0x06) common.masterPan = value;
    else if (address.low == 0x7f && value == 0) {
      resetFromMessage(group, MidiResetMode::gs);
      return MidiApplyResult::reset;
    } else return MidiApplyResult::unsupported;
    return MidiApplyResult::changed;
  }

  if (address.middle == 0x01) {
    auto& reverb = common.reverb;
    auto& chorus = common.chorus;
    auto& delay = common.delay;
    switch (address.low) {
      case 0x30: reverb.macro = value; break;
      case 0x31: reverb.character = value; break;
      case 0x32: reverb.preLowPassFilter = value; break;
      case 0x33: reverb.level = value; break;
      case 0x34: reverb.time = value; break;
      case 0x35: reverb.delayFeedback = value; break;
      case 0x37: reverb.predelayTime = value; break;
      case 0x38: chorus.macro = value; break;
      case 0x39: chorus.preLowPassFilter = value; break;
      case 0x3a: chorus.level = value; break;
      case 0x3b: chorus.feedback = value; break;
      case 0x3c: chorus.delay = value; break;
      case 0x3d: chorus.rate = value; break;
      case 0x3e: chorus.depth = value; break;
      case 0x3f: chorus.sendToReverb = value; break;
      case 0x40: chorus.sendToDelay = value; break;
      case 0x50: delay.macro = value; break;
      case 0x51: delay.preLowPassFilter = value; break;
      case 0x52: delay.timeCenter = value; break;
      case 0x53: delay.timeRatioLeft = value; break;
      case 0x54: delay.timeRatioRight = value; break;
      case 0x55: delay.levelCenter = value; break;
      case 0x56: delay.levelLeft = value; break;
      case 0x57: delay.levelRight = value; break;
      case 0x58: delay.level = value; break;
      case 0x59: delay.feedback = value; break;
      case 0x5a: delay.sendToReverb = value; break;
      default: return MidiApplyResult::unsupported;
    }
    return MidiApplyResult::changed;
  }

  if (address.middle == 0x02) {
    switch (address.low) {
      case 0x00: common.eq.lowFrequency = value; break;
      case 0x01: common.eq.lowGainDb = signedCentered(value); break;
      case 0x02: common.eq.highFrequency = value; break;
      case 0x03: common.eq.highGainDb = signedCentered(value); break;
      default: return MidiApplyResult::unsupported;
    }
    return MidiApplyResult::changed;
  }

  if (address.middle == 0x03) {
    auto& routing = common.insertionEfxRouting;
    switch (address.low) {
      case 0x17: routing.sends.reverb = value; break;
      case 0x18: routing.sends.chorus = value; break;
      case 0x19: routing.sends.delay = value; break;
      case 0x1f:
        if (value > 1U) return MidiApplyResult::invalid;
        routing.sendThroughEq = value != 0U;
        break;
      default: return MidiApplyResult::unsupported;
    }
    return MidiApplyResult::changed;
  }

  if (address.middle >= 0x10 && address.middle <= 0x1f) {
    const auto channelIndex = blockToChannel(address.middle & 0x0fU);
    if (channelIndex >= midiChannelCount) return MidiApplyResult::unsupported;
    auto& partState = parts_[group * midiChannelCount + channelIndex];
    switch (address.low) {
      case 0x00:
        partState.bankMsb = value;
        partState.tone.bankMsb = value;
        break;
      case 0x01:
        partState.tone.program = value;
        break;
      case 0x02: partState.receiveChannel = value; break;
      case 0x05: partState.receiveProgramChange = value != 0; break;
      case 0x06: partState.receiveControlChange = value != 0; break;
      case 0x08: partState.receiveNotes = value != 0; break;
      case 0x0a: partState.receiveNrpn = value != 0; break;
      case 0x14:
        if (value > 2) return MidiApplyResult::invalid;
        partState.assignMode = static_cast<GsAssignMode>(value);
        break;
      case 0x15:
        if (value > 2) return MidiApplyResult::invalid;
        partState.rhythmMap = value;
        break;
      case 0x16: partState.keyShift = value; break;
      case 0x19: partState.volume = value; break;
      case 0x1a: partState.velocitySenseDepth = value; break;
      case 0x1b: partState.velocitySenseOffset = value; break;
      case 0x1c: partState.pan = value; break;
      case 0x1d: partState.keyboardRangeLow = value; break;
      case 0x1e: partState.keyboardRangeHigh = value; break;
      case 0x1f: partState.cc1Controller = value; break;
      case 0x20: partState.cc2Controller = value; break;
      case 0x21: partState.chorusSend = value; break;
      case 0x22: partState.reverbSend = value; break;
      case 0x23: partState.receiveBankSelect = value != 0; break;
      case 0x24: partState.receiveBankSelectLsb = value != 0; break;
      case 0x2c: partState.delaySend = value; break;
      default:
        if (address.low >= 0x30 && address.low <= 0x37)
          partState.toneModify[address.low - 0x30] = value;
        else if (address.low >= 0x40 && address.low <= 0x4b)
          partState.scaleTuning[address.low - 0x40] = value;
        else
          return MidiApplyResult::unsupported;
        break;
    }
    return MidiApplyResult::changed;
  }

  if (address.middle >= 0x40 && address.middle <= 0x4f) {
    const auto channelIndex = blockToChannel(address.middle & 0x0fU);
    if (channelIndex >= midiChannelCount) return MidiApplyResult::unsupported;
    auto& partState = parts_[group * midiChannelCount + channelIndex];
    switch (address.low) {
      case 0x00:
        if (value > 4) return MidiApplyResult::invalid;
        partState.toneMapNumber = static_cast<GsToneMap>(value);
        partState.tone.bankLsb = value;
        partState.tone.resolvedMap = mapFromRaw(value, partState.selectedToneMap);
        break;
      case 0x01:
        if (value < 1 || value > 4) return MidiApplyResult::invalid;
        partState.selectedToneMap = static_cast<GsToneMap>(value);
        if (partState.toneMapNumber == GsToneMap::selected)
          partState.tone.resolvedMap = partState.selectedToneMap;
        break;
      case 0x20: partState.eqEnabled = value != 0; break;
      case 0x22:
        if (value > 1U) return MidiApplyResult::invalid;
        partState.efxAssigned = value != 0U;
        break;
      default: return MidiApplyResult::unsupported;
    }
    return MidiApplyResult::changed;
  }

  return MidiApplyResult::unsupported;
}

MidiApplyResult GsDeviceState::applyRolandDataSet(
    const std::size_t sourcePort,
    const RolandDt1MessageView& message) noexcept {
  ++diagnostics_.dt1Messages;
  diagnostics_.dt1DataBytes += message.data.size();

  auto address = message.address;
  bool changed = false;
  bool reset = false;
  bool unsupported = false;
  for (const auto value : message.data) {
    const auto result = applyRolandParameter(sourcePort, address, value);
    if (result == MidiApplyResult::changed || result == MidiApplyResult::reset) {
      ++diagnostics_.appliedDt1Bytes;
      changed = true;
      reset = reset || result == MidiApplyResult::reset;
    } else if (result == MidiApplyResult::unsupported) {
      ++diagnostics_.unsupportedDt1Bytes;
      unsupported = true;
      recordUnsupported(sourcePort, address, value);
    } else if (result == MidiApplyResult::invalid) {
      ++diagnostics_.invalidMessages;
      return MidiApplyResult::invalid;
    }
    address = incrementGsAddress(address);
  }
  if (changed && !reset) ++diagnostics_.generation;
  if (reset) return MidiApplyResult::reset;
  if (changed) return MidiApplyResult::changed;
  return unsupported ? MidiApplyResult::unsupported : MidiApplyResult::ignored;
}

MidiApplyResult GsDeviceState::applySysEx(
    const std::size_t sourcePort,
    const std::span<const std::uint8_t> message) noexcept {
  if (sourcePort >= midiPortCount) {
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }

  bool framingValid = false;
  const auto body = unframeSysEx(message, framingValid);
  if (!framingValid) {
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }
  for (const auto value : body) {
    if ((value & 0x80U) != 0) {
      ++diagnostics_.invalidMessages;
      return MidiApplyResult::invalid;
    }
  }
  if (body.size() == 4 && body[0] == 0x7e && body[2] == 0x09) {
    if (body[3] == 0x01) {
      resetFromMessage(sourcePort, MidiResetMode::gm1);
      return MidiApplyResult::reset;
    }
    if (body[3] == 0x03) {
      resetFromMessage(sourcePort, MidiResetMode::gm2);
      return MidiApplyResult::reset;
    }
  }

  // Universal Real-Time/Non-Real-Time tuning uses the standard 14-bit
  // big-endian data pair. The device byte is intentionally accepted as
  // broadcast or addressed input; the shared reducer owns module routing and
  // the VSC renderer consumes the resulting global scalar.
  if (body.size() == 6 && (body[0] == 0x7e || body[0] == 0x7f) &&
      body[2] == 0x04 && body[3] == 0x03) {
    const auto value = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(body[4] & 0x7fU) << 7U) |
        static_cast<std::uint16_t>(body[5] & 0x7fU));
    modules_[0].global.universalFineTune = value;
    ++diagnostics_.generation;
    return MidiApplyResult::changed;
  }

  const auto decoded = decodeRolandGsDt1(message);
  if (!decoded.ok()) {
    if (decoded.status == RolandDt1DecodeStatus::notRoland ||
        decoded.status == RolandDt1DecodeStatus::notGsModel ||
        decoded.status == RolandDt1DecodeStatus::notDataSet1)
      return MidiApplyResult::unsupported;
    ++diagnostics_.invalidMessages;
    return MidiApplyResult::invalid;
  }
  return applyRolandDataSet(sourcePort, decoded.message);
}

MidiApplyResult GsDeviceState::applyEvent(const std::size_t sourcePort,
                                          const RenderEvent& event) noexcept {
  if (event.type == EventType::midi1)
    return applyMidi1(sourcePort, std::span{event.midi}.first(event.midiSize));
  if (event.type == EventType::sysex) return applySysEx(sourcePort, event.sysex);
  return MidiApplyResult::unsupported;
}

} // namespace gehenna::adel
