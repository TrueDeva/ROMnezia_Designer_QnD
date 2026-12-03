#include "gehenna/adel/backends/gm98_backend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace gehenna::adel::backends {
namespace {

constexpr std::string_view gm16Hash =
    "3229b09b9d7d9f3f4793b0d9b34fe6abc75cfa4a2503c0c90f43ff651ba7f2c0";
constexpr std::string_view dmsynthHash =
    "d7d01a5acb8873ff0b4d8f935ab282f7276a54d0fa0a68eac45257ce08de16bf";
constexpr std::size_t maximumVoices = 96U;

constexpr std::uint32_t fourcc(
    const char a, const char b, const char c, const char d) noexcept {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
      static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8U |
      static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16U |
      static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24U;
}

constexpr auto riffId = fourcc('R', 'I', 'F', 'F');
constexpr auto listId = fourcc('L', 'I', 'S', 'T');

template <typename T>
[[nodiscard]] T readLittle(
    const std::span<const std::byte> data, const std::size_t offset) {
  if (offset > data.size() || data.size() - offset < sizeof(T))
    throw std::runtime_error("GM16.DLS contains a truncated integer");
  T value{};
  std::memcpy(&value, data.data() + offset, sizeof(T));
  return value;
}

struct Chunk {
  std::uint32_t id{};
  std::uint32_t form{};
  std::size_t payload{};
  std::size_t end{};
  bool container{};
};

[[nodiscard]] std::vector<Chunk> children(
    const std::span<const std::byte> data,
    std::size_t begin, const std::size_t end) {
  std::vector<Chunk> result;
  while (begin + 8U <= end) {
    const auto id = readLittle<std::uint32_t>(data, begin);
    const auto size = readLittle<std::uint32_t>(data, begin + 4U);
    const auto payload = begin + 8U;
    if (payload > end || size > end - payload)
      throw std::runtime_error("GM16.DLS RIFF chunk exceeds its container");
    Chunk chunk{id, 0U, payload, payload + size, id == riffId || id == listId};
    if (chunk.container) {
      if (size < 4U) throw std::runtime_error("GM16.DLS has a short LIST chunk");
      chunk.form = readLittle<std::uint32_t>(data, payload);
      chunk.payload += 4U;
    }
    result.push_back(chunk);
    begin = payload + size + (size & 1U);
  }
  return result;
}

[[nodiscard]] std::optional<Chunk> findDirect(
    const std::span<const std::byte> data, const Chunk& parent,
    const std::uint32_t id, const std::uint32_t form = 0U) {
  const auto values = children(data, parent.payload, parent.end);
  const auto match = std::ranges::find_if(values, [id, form](const auto& chunk) {
    return chunk.id == id && (form == 0U || chunk.form == form);
  });
  return match == values.end() ? std::nullopt : std::optional{*match};
}

struct SampleParameters {
  std::uint16_t unityNote{60U};
  std::int16_t fineTune{};
  std::int32_t attenuation{};
  std::uint32_t loopType{};
  std::uint32_t loopStart{};
  std::uint32_t loopLength{};
  bool hasLoop{};
};

[[nodiscard]] std::optional<SampleParameters> parseWsmp(
    const std::span<const std::byte> data, const std::optional<Chunk>& chunk) {
  if (!chunk || chunk->end - chunk->payload < 20U) return std::nullopt;
  SampleParameters result;
  const auto headerSize = readLittle<std::uint32_t>(data, chunk->payload);
  result.unityNote = readLittle<std::uint16_t>(data, chunk->payload + 4U);
  result.fineTune = readLittle<std::int16_t>(data, chunk->payload + 6U);
  result.attenuation = readLittle<std::int32_t>(data, chunk->payload + 8U);
  const auto loopCount = readLittle<std::uint32_t>(data, chunk->payload + 16U);
  if (loopCount > 0U && headerSize >= 20U &&
      chunk->payload + headerSize + 16U <= chunk->end) {
    const auto loop = chunk->payload + headerSize;
    const auto loopSize = readLittle<std::uint32_t>(data, loop);
    if (loopSize >= 16U && loop + loopSize <= chunk->end) {
      result.loopType = readLittle<std::uint32_t>(data, loop + 4U);
      result.loopStart = readLittle<std::uint32_t>(data, loop + 8U);
      result.loopLength = readLittle<std::uint32_t>(data, loop + 12U);
      result.hasLoop = result.loopLength > 1U;
    }
  }
  return result;
}

struct Envelope {
  float attackSeconds{0.004F};
  float decaySeconds{0.35F};
  float releaseSeconds{0.35F};
  float sustain{0.72F};
  float gainDb{};
  bool attackSet{};
  bool decaySet{};
  bool releaseSet{};
  bool sustainSet{};
  bool gainSet{};
};

[[nodiscard]] float timecentsToSeconds(const std::int32_t scale) noexcept {
  const auto timecents = static_cast<double>(scale) / 65536.0;
  return static_cast<float>(std::clamp(
      std::exp2(timecents / 1200.0), 0.0005, 30.0));
}

void applyArticulationChunk(
    const std::span<const std::byte> data, const Chunk& art,
    Envelope& envelope) {
  if (art.end - art.payload < 8U) return;
  const auto headerSize = readLittle<std::uint32_t>(data, art.payload);
  const auto count = readLittle<std::uint32_t>(data, art.payload + 4U);
  if (headerSize < 8U || art.payload + headerSize > art.end) return;
  auto position = art.payload + headerSize;
  for (std::uint32_t index = 0; index < count && position + 12U <= art.end;
       ++index, position += 12U) {
    const auto source = readLittle<std::uint16_t>(data, position);
    const auto control = readLittle<std::uint16_t>(data, position + 2U);
    const auto destination = readLittle<std::uint16_t>(data, position + 4U);
    const auto scale = readLittle<std::int32_t>(data, position + 8U);
    if (source != 0U || control != 0U) continue;
    switch (destination) {
      case 0x0001U:
        // DLS gain destinations use hundredths of a decibel after the
        // 16.16 connection-scale factor.  Treating them as whole dB made
        // attenuated GM16.DLS regions effectively silent.
        envelope.gainDb =
            static_cast<float>(scale) / (100.0F * 65536.0F);
        envelope.gainSet = true;
        break;
      case 0x0206U:
        envelope.attackSeconds = timecentsToSeconds(scale);
        envelope.attackSet = true;
        break;
      case 0x0207U:
        envelope.decaySeconds = timecentsToSeconds(scale);
        envelope.decaySet = true;
        break;
      case 0x0209U:
        envelope.releaseSeconds = timecentsToSeconds(scale);
        envelope.releaseSet = true;
        break;
      case 0x020aU:
        envelope.sustain = std::clamp(
            static_cast<float>(scale) / (1000.0F * 65536.0F), 0.0F, 1.0F);
        envelope.sustainSet = true;
        break;
      default: break;
    }
  }
}

void applyArticulations(
    const std::span<const std::byte> data, const Chunk& parent,
    Envelope& envelope) {
  for (const auto& list : children(data, parent.payload, parent.end)) {
    if (list.id != listId ||
        (list.form != fourcc('l', 'a', 'r', 't') &&
         list.form != fourcc('l', 'a', 'r', '2')))
      continue;
    for (const auto& art : children(data, list.payload, list.end)) {
      if (art.id == fourcc('a', 'r', 't', '1') ||
          art.id == fourcc('a', 'r', 't', '2'))
        applyArticulationChunk(data, art, envelope);
    }
  }
}

void overlayEnvelope(Envelope& destination, const Envelope& source) noexcept {
  if (source.attackSet) destination.attackSeconds = source.attackSeconds;
  if (source.decaySet) destination.decaySeconds = source.decaySeconds;
  if (source.releaseSet) destination.releaseSeconds = source.releaseSeconds;
  if (source.sustainSet) destination.sustain = source.sustain;
  if (source.gainSet) destination.gainDb += source.gainDb;
}

struct DlsWave {
  std::vector<float> points;
  std::uint32_t sampleRate{};
  SampleParameters parameters;
};

struct DlsRegion {
  std::uint8_t keyLow{};
  std::uint8_t keyHigh{127U};
  std::uint8_t velocityLow{};
  std::uint8_t velocityHigh{127U};
  std::uint16_t keyGroup{};
  std::uint32_t waveIndex{};
  std::optional<SampleParameters> parameters;
  Envelope envelope;
};

struct DlsInstrument {
  std::uint8_t bankMsb{};
  std::uint8_t bankLsb{};
  std::uint8_t program{};
  bool percussion{};
  Envelope envelope;
  std::vector<DlsRegion> regions;
};

struct DlsBank {
  std::vector<DlsWave> waves;
  std::vector<DlsInstrument> instruments;
};

[[nodiscard]] DlsBank parseDls(const std::span<const std::byte> data) {
  const auto roots = children(data, 0U, data.size());
  if (roots.size() != 1U || roots.front().id != riffId ||
      roots.front().form != fourcc('D', 'L', 'S', ' '))
    throw std::runtime_error("Exact GM16.DLS is not a RIFF DLS collection");
  const auto& root = roots.front();
  const auto wavePool = findDirect(data, root, listId, fourcc('w', 'v', 'p', 'l'));
  const auto instrumentList = findDirect(data, root, listId, fourcc('l', 'i', 'n', 's'));
  if (!wavePool || !instrumentList)
    throw std::runtime_error("GM16.DLS is missing its wave or instrument list");

  DlsBank bank;
  for (const auto& wave : children(data, wavePool->payload, wavePool->end)) {
    if (wave.id != listId || wave.form != fourcc('w', 'a', 'v', 'e')) continue;
    const auto format = findDirect(data, wave, fourcc('f', 'm', 't', ' '));
    const auto samples = findDirect(data, wave, fourcc('d', 'a', 't', 'a'));
    const auto wsmp = parseWsmp(data, findDirect(data, wave, fourcc('w', 's', 'm', 'p')));
    if (!format || !samples || !wsmp || format->end - format->payload < 16U)
      throw std::runtime_error("GM16.DLS wave lacks PCM format, wsmp, or sample data");
    const auto codec = readLittle<std::uint16_t>(data, format->payload);
    const auto channels = readLittle<std::uint16_t>(data, format->payload + 2U);
    const auto sampleRate = readLittle<std::uint32_t>(data, format->payload + 4U);
    const auto bits = readLittle<std::uint16_t>(data, format->payload + 14U);
    if (codec != 1U || channels != 1U || bits != 16U || sampleRate == 0U ||
        (samples->end - samples->payload) % 2U != 0U)
      throw std::runtime_error("GM16.DLS contains an unsupported wave format");
    DlsWave decoded;
    decoded.sampleRate = sampleRate;
    decoded.parameters = *wsmp;
    const auto count = (samples->end - samples->payload) / 2U;
    decoded.points.resize(count);
    for (std::size_t index = 0; index < count; ++index) {
      const auto value = readLittle<std::int16_t>(data, samples->payload + index * 2U);
      decoded.points[index] = static_cast<float>(value) / 32768.0F;
    }
    if (decoded.parameters.hasLoop &&
        (decoded.parameters.loopStart >= count ||
         decoded.parameters.loopLength > count - decoded.parameters.loopStart))
      throw std::runtime_error("GM16.DLS wave loop exceeds its sample data");
    bank.waves.push_back(std::move(decoded));
  }

  for (const auto& instrument : children(data, instrumentList->payload, instrumentList->end)) {
    if (instrument.id != listId || instrument.form != fourcc('i', 'n', 's', ' ')) continue;
    const auto header = findDirect(data, instrument, fourcc('i', 'n', 's', 'h'));
    const auto regionList = findDirect(data, instrument, listId, fourcc('l', 'r', 'g', 'n'));
    if (!header || !regionList || header->end - header->payload < 12U) continue;
    DlsInstrument decoded;
    const auto rawBank = readLittle<std::uint32_t>(data, header->payload + 4U);
    decoded.percussion = (rawBank & 0x80000000U) != 0U;
    decoded.bankMsb = static_cast<std::uint8_t>((rawBank >> 8U) & 0x7fU);
    decoded.bankLsb = static_cast<std::uint8_t>(rawBank & 0x7fU);
    decoded.program = static_cast<std::uint8_t>(
        readLittle<std::uint32_t>(data, header->payload + 8U) & 0x7fU);
    applyArticulations(data, instrument, decoded.envelope);
    for (const auto& region : children(data, regionList->payload, regionList->end)) {
      if (region.id != listId ||
          (region.form != fourcc('r', 'g', 'n', ' ') &&
           region.form != fourcc('r', 'g', 'n', '2')))
        continue;
      const auto range = findDirect(data, region, fourcc('r', 'g', 'n', 'h'));
      const auto link = findDirect(data, region, fourcc('w', 'l', 'n', 'k'));
      if (!range || !link || range->end - range->payload < 12U ||
          link->end - link->payload < 12U)
        throw std::runtime_error("GM16.DLS region lacks rgnh or wlnk");
      DlsRegion decodedRegion;
      decodedRegion.keyLow = static_cast<std::uint8_t>(
          std::min<std::uint16_t>(127U, readLittle<std::uint16_t>(data, range->payload)));
      decodedRegion.keyHigh = static_cast<std::uint8_t>(
          std::min<std::uint16_t>(127U, readLittle<std::uint16_t>(data, range->payload + 2U)));
      decodedRegion.velocityLow = static_cast<std::uint8_t>(
          std::min<std::uint16_t>(127U, readLittle<std::uint16_t>(data, range->payload + 4U)));
      decodedRegion.velocityHigh = static_cast<std::uint8_t>(
          std::min<std::uint16_t>(127U, readLittle<std::uint16_t>(data, range->payload + 6U)));
      decodedRegion.keyGroup = readLittle<std::uint16_t>(data, range->payload + 10U);
      decodedRegion.waveIndex = readLittle<std::uint32_t>(data, link->payload + 8U);
      if (decodedRegion.waveIndex >= bank.waves.size())
        throw std::runtime_error("GM16.DLS region references an unknown wave");
      decodedRegion.parameters = parseWsmp(
          data, findDirect(data, region, fourcc('w', 's', 'm', 'p')));
      applyArticulations(data, region, decodedRegion.envelope);
      decoded.regions.push_back(std::move(decodedRegion));
    }
    bank.instruments.push_back(std::move(decoded));
  }
  if (bank.waves.size() != 495U || bank.instruments.size() != 235U)
    throw std::runtime_error("GM16.DLS decoded topology does not match the pinned bank");
  std::ranges::sort(bank.instruments, [](const auto& left, const auto& right) {
    return std::tuple{left.percussion, left.bankMsb, left.bankLsb, left.program} <
           std::tuple{right.percussion, right.bankMsb, right.bankLsb, right.program};
  });
  return bank;
}

class Gm98PreparedModel final : public PreparedModel {
public:
  Gm98PreparedModel(BackendDescriptor descriptor, DlsBank bank,
                    std::vector<RomFingerprint> fingerprints)
      : descriptor_(std::move(descriptor)), bank_(std::move(bank)),
        fingerprints_(std::move(fingerprints)) {}

  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override { return "microsoft.gm98.win98se"; }
  std::string_view displayName() const noexcept override {
    return "Windows 98 SE Microsoft GS (GM16.DLS)";
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override {
    return fingerprints_;
  }
  const DlsBank& bank() const noexcept { return bank_; }

private:
  BackendDescriptor descriptor_;
  DlsBank bank_;
  std::vector<RomFingerprint> fingerprints_;
};

class Gm98Engine final : public EngineInstance {
public:
  Gm98Engine(const DlsBank& bank, const double sampleRate)
      : bank_(&bank), sampleRate_(sampleRate) {}

  RenderStatus render(const RenderBlock block) noexcept override {
    if (block.left.size() != block.right.size()) return RenderStatus::invalidBuffer;
    std::ranges::fill(block.left, 0.0F);
    std::ranges::fill(block.right, 0.0F);
    std::size_t eventIndex{};
    for (std::size_t frame = 0; frame < block.left.size(); ++frame) {
      while (eventIndex < block.events.size() &&
             block.events[eventIndex].sampleOffset == frame)
        applyEvent(block.events[eventIndex++]);
      if (eventIndex < block.events.size() &&
          block.events[eventIndex].sampleOffset < frame)
        return RenderStatus::eventOrderViolation;
      renderFrame(block.left[frame], block.right[frame]);
    }
    return eventIndex == block.events.size()
        ? RenderStatus::ok : RenderStatus::eventOrderViolation;
  }

  void reset() noexcept override {
    channels_ = {};
    voices_ = {};
    nextOrder_ = 1U;
  }

private:
  enum class EnvelopeStage : std::uint8_t { attack, decay, sustain, release };

  struct Channel {
    std::uint8_t bankMsb{};
    std::uint8_t bankLsb{};
    std::uint8_t program{};
    std::uint8_t volume{100U};
    std::uint8_t expression{127U};
    std::uint8_t pan{64U};
    std::uint16_t pitchBend{8192U};
    bool percussion{};
    bool sustain{};
  };

  struct Voice {
    const DlsWave* wave{};
    double phase{};
    double increment{};
    std::uint32_t loopStart{};
    std::uint32_t loopEnd{};
    std::uint64_t order{};
    float amplitude{};
    float gain{};
    float sustainLevel{};
    float attackStep{};
    float decayStep{};
    float releaseSeconds{0.35F};
    float releaseStep{};
    std::uint8_t channel{};
    std::uint8_t note{};
    std::uint16_t keyGroup{};
    EnvelopeStage stage{EnvelopeStage::attack};
    bool loop{};
    bool keyReleased{};
    bool active{};
  };

  [[nodiscard]] const DlsInstrument* findInstrument(const Channel& channel) const noexcept {
    const auto key = std::tuple{channel.percussion, channel.bankMsb,
                                channel.bankLsb, channel.program};
    const auto match = std::lower_bound(
        bank_->instruments.begin(), bank_->instruments.end(), key,
        [](const auto& instrument, const auto& coordinate) {
          return std::tuple{instrument.percussion, instrument.bankMsb,
                            instrument.bankLsb, instrument.program} < coordinate;
        });
    if (match != bank_->instruments.end() &&
        std::tuple{match->percussion, match->bankMsb, match->bankLsb, match->program} == key)
      return &*match;
    if (!channel.percussion && channel.bankMsb != 0U) {
      auto fallback = channel;
      fallback.bankMsb = 0U;
      return findInstrument(fallback);
    }
    return nullptr;
  }

  Voice& allocateVoice() noexcept {
    for (auto& voice : voices_) if (!voice.active) return voice;
    return *std::min_element(voices_.begin(), voices_.end(),
        [](const auto& left, const auto& right) {
          if (left.keyReleased != right.keyReleased)
            return left.keyReleased > right.keyReleased;
          return left.order < right.order;
        });
  }

  void beginRelease(Voice& voice) noexcept {
    voice.stage = EnvelopeStage::release;
    // The pinned Win98 dmsynth analysis shows that release begins at the
    // level actually reached at Note Off.  Computing this at note-on from
    // the sustain target caused zero-sustain instruments to fall back to a
    // ~208 second decrement.
    voice.releaseStep = voice.amplitude /
        std::max(1.0F, voice.releaseSeconds * static_cast<float>(sampleRate_));
    if (voice.amplitude <= 0.0F) voice.active = false;
  }

  void releaseVoice(Voice& voice) noexcept {
    voice.keyReleased = true;
    if (channels_[voice.channel].sustain) return;
    beginRelease(voice);
  }

  void noteOff(const std::uint8_t channel, const std::uint8_t note) noexcept {
    for (auto& voice : voices_)
      if (voice.active && voice.channel == channel && voice.note == note &&
          !voice.keyReleased)
        releaseVoice(voice);
  }

  void noteOn(const std::uint8_t channelIndex, const std::uint8_t note,
              const std::uint8_t velocity) noexcept {
    auto& channel = channels_[channelIndex];
    const auto* instrument = findInstrument(channel);
    if (instrument == nullptr) return;
    for (const auto& region : instrument->regions) {
      if (note < region.keyLow || note > region.keyHigh ||
          velocity < region.velocityLow || velocity > region.velocityHigh)
        continue;
      if (region.keyGroup != 0U) {
        for (auto& existing : voices_)
          if (existing.active && existing.channel == channelIndex &&
              existing.keyGroup == region.keyGroup)
            releaseVoice(existing);
      }
      const auto& wave = bank_->waves[region.waveIndex];
      const auto parameters = region.parameters.value_or(wave.parameters);
      Envelope envelope = instrument->envelope;
      overlayEnvelope(envelope, region.envelope);
      auto& voice = allocateVoice();
      voice = {};
      voice.wave = &wave;
      voice.channel = channelIndex;
      voice.note = note;
      voice.keyGroup = region.keyGroup;
      voice.order = nextOrder_++;
      const auto bend = (static_cast<double>(channel.pitchBend) - 8192.0) /
                        8192.0 * 2.0;
      const auto semitones = static_cast<double>(note) - parameters.unityNote +
          bend + static_cast<double>(parameters.fineTune) / 100.0;
      voice.increment = static_cast<double>(wave.sampleRate) / sampleRate_ *
                        std::exp2(semitones / 12.0);
      voice.loop = parameters.hasLoop;
      voice.loopStart = parameters.loopStart;
      voice.loopEnd = parameters.loopStart + parameters.loopLength;
      const auto attenuationDb = static_cast<float>(parameters.attenuation) /
                                 (100.0F * 65536.0F);
      const auto velocityGain = std::pow(
          static_cast<float>(velocity) / 127.0F, 2.0F);
      voice.gain = std::pow(10.0F, (attenuationDb + envelope.gainDb) / 20.0F) *
                   velocityGain;
      voice.sustainLevel = envelope.sustain;
      voice.attackStep = 1.0F /
          std::max(1.0F, envelope.attackSeconds * static_cast<float>(sampleRate_));
      voice.decayStep = (1.0F - voice.sustainLevel) /
          std::max(1.0F, envelope.decaySeconds * static_cast<float>(sampleRate_));
      voice.releaseSeconds = envelope.releaseSeconds;
      voice.active = !wave.points.empty() && voice.increment > 0.0;
    }
  }

  void applyEvent(const RenderEvent& event) noexcept {
    if (event.type != EventType::midi1 || event.midiSize == 0U) return;
    const auto status = event.midi[0];
    if (status < 0x80U || status >= 0xf0U) return;
    const auto command = static_cast<std::uint8_t>(status & 0xf0U);
    const auto channelIndex = static_cast<std::uint8_t>(status & 0x0fU);
    auto& channel = channels_[channelIndex];
    const auto data1 = event.midiSize > 1U ? event.midi[1] : std::uint8_t{};
    const auto data2 = event.midiSize > 2U ? event.midi[2] : std::uint8_t{};
    if (command == 0xb0U) {
      switch (data1) {
        case 0U: channel.bankMsb = data2; break;
        case 7U: channel.volume = data2; break;
        case 10U: channel.pan = data2; break;
        case 11U: channel.expression = data2; break;
        case 32U:
          channel.percussion = data2 == 7U;
          channel.bankLsb = data2 == 6U || data2 == 7U ? 0U : data2;
          break;
        case 64U: {
          const auto previous = channel.sustain;
          channel.sustain = data2 >= 64U;
          if (previous && !channel.sustain)
            for (auto& voice : voices_)
              if (voice.active && voice.channel == channelIndex && voice.keyReleased)
                beginRelease(voice);
          break;
        }
        case 120U:
          for (auto& voice : voices_)
            if (voice.channel == channelIndex) voice = {};
          break;
        case 121U: channel = {}; break;
        case 123U:
          for (auto& voice : voices_)
            if (voice.active && voice.channel == channelIndex) releaseVoice(voice);
          break;
        default: break;
      }
    } else if (command == 0xc0U) {
      channel.program = data1;
    } else if (command == 0xe0U) {
      channel.pitchBend = static_cast<std::uint16_t>(data1 | (data2 << 7U));
    } else if (command == 0x80U ||
               (command == 0x90U && data2 == 0U)) {
      noteOff(channelIndex, data1);
    } else if (command == 0x90U && event.midiSize >= 3U) {
      noteOn(channelIndex, data1, data2);
    }
  }

  [[nodiscard]] float renderVoice(Voice& voice) noexcept {
    if (!voice.active || voice.wave == nullptr || voice.wave->points.empty()) return 0.0F;
    const auto& points = voice.wave->points;
    if (voice.loop && voice.loopEnd > voice.loopStart + 1U) {
      while (voice.phase >= static_cast<double>(voice.loopEnd))
        voice.phase -= static_cast<double>(voice.loopEnd - voice.loopStart);
    } else if (voice.phase >= static_cast<double>(points.size() - 1U)) {
      voice.active = false;
      return 0.0F;
    }
    const auto first = static_cast<std::size_t>(voice.phase);
    const auto second = std::min(first + 1U, points.size() - 1U);
    const auto fraction = static_cast<float>(voice.phase - static_cast<double>(first));
    const auto sample = points[first] + (points[second] - points[first]) * fraction;
    voice.phase += voice.increment;
    switch (voice.stage) {
      case EnvelopeStage::attack:
        voice.amplitude = std::min(1.0F, voice.amplitude + voice.attackStep);
        if (voice.amplitude >= 1.0F) voice.stage = EnvelopeStage::decay;
        break;
      case EnvelopeStage::decay:
        voice.amplitude = std::max(voice.sustainLevel,
                                   voice.amplitude - voice.decayStep);
        if (voice.amplitude <= voice.sustainLevel)
          voice.stage = EnvelopeStage::sustain;
        break;
      case EnvelopeStage::sustain: break;
      case EnvelopeStage::release:
        voice.amplitude = std::max(0.0F, voice.amplitude - voice.releaseStep);
        if (voice.amplitude <= 0.0F) voice.active = false;
        break;
    }
    return sample * voice.amplitude * voice.gain;
  }

  void renderFrame(float& left, float& right) noexcept {
    left = 0.0F;
    right = 0.0F;
    constexpr float halfPi = 1.57079632679489661923F;
    for (auto& voice : voices_) {
      if (!voice.active) continue;
      const auto sample = renderVoice(voice);
      const auto& channel = channels_[voice.channel];
      const auto volume = static_cast<float>(channel.volume) / 127.0F;
      const auto expression = static_cast<float>(channel.expression) / 127.0F;
      const auto gain = volume * volume * expression * expression;
      const auto pan = static_cast<float>(channel.pan) / 127.0F;
      left += sample * gain * std::cos(pan * halfPi);
      right += sample * gain * std::sin(pan * halfPi);
    }
    left = std::tanh(left);
    right = std::tanh(right);
  }

  const DlsBank* bank_{};
  double sampleRate_{};
  std::array<Channel, 16U> channels_{};
  std::array<Voice, maximumVoices> voices_{};
  std::uint64_t nextOrder_{1U};
};

class Gm98Backend final : public Backend {
public:
  Gm98Backend() {
    descriptor_.id = "gehenna.microsoft.gm98.dls";
    descriptor_.displayName = "Windows 98 SE GM16.DLS dry renderer";
    descriptor_.implementationVersion = "gm98-dls-alpha-0.2.0";
    descriptor_.capabilities = {
        true, false, true, true, false, RealtimeClass::safe,
        {"gehenna.microsoft.gm98", "gehenna.dls1.pcm16",
         "gehenna.experimental.dry-realtime-alpha"}};
  }

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    ProbeReport report;
    report.backendId = descriptor_.id;
    report.modelId = "microsoft.gm98.win98se";
    report.displayName = "Windows 98 SE Microsoft GS";
    bool gm16{};
    bool dmsynth{};
    for (const auto& image : images) {
      const auto value = fingerprint(image);
      if (value.sha256.hex() == gm16Hash) {
        gm16 = true;
        report.recognized.push_back(value);
      } else if (value.sha256.hex() == dmsynthHash) {
        dmsynth = true;
        report.recognized.push_back(value);
      }
    }
    if (!gm16) report.missing.push_back({RomRole::unknown, "Win98 SE GM16.DLS"});
    if (!dmsynth) report.missing.push_back({RomRole::unknown, "Win98 SE dmsynth.dll"});
    report.confidence = gm16 && dmsynth ? MatchConfidence::exact
                      : gm16 || dmsynth ? MatchConfidence::structural
                                        : MatchConfidence::none;
    report.caveats.emplace_back(
        "The exact dmsynth.dll pins the period runtime; this dry alpha decodes the exact DLS bank and does not execute the legacy DLL.");
    return report;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
      result.error = "Exact Win98 SE GM16.DLS and dmsynth.dll are required";
      return result;
    }
    std::span<const std::byte> gm16;
    std::vector<RomFingerprint> fingerprints;
    for (const auto& image : images) {
      const auto value = fingerprint(image);
      const auto hash = value.sha256.hex();
      if (hash == gm16Hash) gm16 = image.bytes;
      if (hash == gm16Hash || hash == dmsynthHash)
        fingerprints.push_back(value);
    }
    try {
      result.model = std::make_unique<Gm98PreparedModel>(
          descriptor_, parseDls(gm16), std::move(fingerprints));
    } catch (const std::exception& error) {
      result.error = error.what();
    }
    return result;
  }

  InstanceResult createInstance(const PreparedModel& model, const double sampleRate,
                                const std::uint32_t) const override {
    const auto* gm98 = dynamic_cast<const Gm98PreparedModel*>(&model);
    if (gm98 == nullptr) return {nullptr, "Prepared model belongs to another backend"};
    if (sampleRate < 8000.0 || sampleRate > 384000.0)
      return {nullptr, "Unsupported sample rate"};
    return {std::make_unique<Gm98Engine>(gm98->bank(), sampleRate), {}};
  }

private:
  BackendDescriptor descriptor_;
};

} // namespace

std::unique_ptr<Backend> createGm98Backend() {
  return std::make_unique<Gm98Backend>();
}

} // namespace gehenna::adel::backends
