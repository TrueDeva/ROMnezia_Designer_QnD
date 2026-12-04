#include "gehenna/adel/backends/vsc32_backend.h"

#include "gehenna/adel/backends/vsc32_realtime.h"
#include "gehenna/adel/backends/vsc32_waveset.h"

#include <array>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <bit>
#include <limits>
#include <string_view>
#include <utility>

namespace gehenna::adel::backends {
namespace {

// Hash-pinned software-reference evidence only. These addresses identify
// lookup rows in the original LE image; neither executable code nor raw
// owner table values are compiled into ADEL.
constexpr std::string_view ownerDriverSha256 =
    "c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439";

std::span<const std::byte> ownerDriverSource(
    const std::span<const RomImageView> images,
    const Vsc32PreparationOptions& options) {
  // Explicit caller options remain authoritative. Otherwise the common
  // ADEL image boundary may supply the exact driver as external firmware-
  // role software evidence; no filesystem search or DLL load is performed.
  if (!options.ownerDriverImage.empty()) return options.ownerDriverImage;
  for (const auto& image : images)
    if (image.role == RomRole::firmware && image.bytes.size() == 974114U &&
        sha256(image.bytes).hex() == ownerDriverSha256)
      return image.bytes;
  return {};
}

std::optional<std::vector<std::byte>> ownerDriverData(
    const std::span<const std::byte> source) {
  if (source.size() < 0x40U || sha256(source).hex() != ownerDriverSha256)
    return std::nullopt;
  const auto u32 = [&](const std::size_t offset) {
    std::uint32_t result = 0U;
    for (unsigned byte = 0U; byte < 4U; ++byte)
      result |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
          source[offset + byte])) << (byte * 8U);
    return result;
  };
  const auto header = static_cast<std::size_t>(u32(0x3cU));
  if (header > source.size() || source.size() - header < 0x84U ||
      source[header] != std::byte{'L'} || source[header + 1U] != std::byte{'E'})
    return std::nullopt;
  const auto objects = header + u32(header + 0x40U);
  const auto pageMap = header + u32(header + 0x48U);
  const auto dataPages = static_cast<std::size_t>(u32(header + 0x80U));
  const auto pageBytes = static_cast<std::size_t>(u32(header + 0x28U));
  if (objects > source.size() || source.size() - objects < 24U || pageBytes != 512U)
    return std::nullopt;
  const auto imageBytes = static_cast<std::size_t>(u32(objects));
  const auto firstPage = static_cast<std::size_t>(u32(objects + 12U));
  const auto pages = static_cast<std::size_t>(u32(objects + 16U));
  if (imageBytes != 879512U || firstPage != 1U || pages != 1718U ||
      pageMap > source.size() || pages > (source.size() - pageMap) / 4U)
    return std::nullopt;
  std::vector<std::byte> image(imageBytes);
  for (std::size_t page = 0U; page < pages; ++page) {
    const auto map = pageMap + page * 4U;
    const auto physical =
        (std::to_integer<std::uint32_t>(source[map]) << 16U) |
        (std::to_integer<std::uint32_t>(source[map + 1U]) << 8U) |
        std::to_integer<std::uint32_t>(source[map + 2U]);
    if (physical == 0U) return std::nullopt;
    const auto raw = dataPages + (physical - 1U) * pageBytes;
    const auto destination = page * pageBytes;
    const auto amount = std::min(pageBytes, imageBytes - destination);
    if (raw > source.size() || amount > source.size() - raw) return std::nullopt;
    std::copy_n(source.begin() + raw, amount, image.begin() + destination);
  }
  // Only raw data rows are read below. Native pointer families were recovered
  // independently with all source-list fixups repaired; their sixteen-row
  // target geometry is represented by addresses, not an executable loader.
  return image;
}

void prepareOwnerDriverTables(Vsc32PreparedBank& bank,
                             const std::span<const std::byte> image,
                             const Vsc32PreparationOptions& options) {
  const auto u16 = [&](const std::size_t offset) {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint16_t>(image[offset]) |
        (std::to_integer<std::uint16_t>(image[offset + 1U]) << 8U));
  };
  const auto u32 = [&](const std::size_t offset) {
    std::uint32_t result = 0U;
    for (unsigned byte = 0U; byte < 4U; ++byte)
      result |= std::to_integer<std::uint32_t>(image[offset + byte]) << (byte * 8U);
    return result;
  };
  if (options.pitchCurveRows.empty()) {
    for (std::size_t row = 0U; row < 8U; ++row) {
      for (std::size_t key = 0U; key < 128U; ++key)
        bank.pitchCurveRows[row][key] = std::bit_cast<float>(
            u32(0xa0a60U + (row * 128U + key) * 4U));
      bank.pitchCurveRowPresent[row] = true;
    }
  }
  if (options.portamentoDurationTable.empty()) {
    for (std::size_t key = 0U; key < 128U; ++key)
      bank.portamentoDurationTable[key] = u16(0xa1c60U + key * 2U);
    bank.portamentoDurationTablePresent = true;
  }
  if (options.pitchEnvelopeScaleTable.empty()) {
    for (std::size_t key = 0U; key < 128U; ++key)
      bank.pitchEnvelopeScaleTable[key] = u16(0xa1b60U + key * 2U);
    bank.pitchEnvelopeScaleTablePresent = true;
  }
  const auto family = [&](std::vector<std::uint8_t>& output,
                          const std::size_t first, const std::size_t other) {
    output.resize(16U * 128U);
    for (std::size_t row = 0U; row < 16U; ++row)
      for (std::size_t key = 0U; key < 128U; ++key)
        output[row * 128U + key] = std::to_integer<std::uint8_t>(
            image[(row == 0U ? first : other) + key]);
  };
  if (options.pitchDurationMapA.empty() && options.pitchDurationMapB.empty()) {
    family(bank.pitchDurationMapA, 0xa1a60U, 0xa1ae0U);
    family(bank.pitchDurationMapB, 0xa1a60U, 0xa1ae0U);
    bank.pitchDurationMapsPresent = true;
  }
  if (options.tvfDurationMapA.empty() && options.tvfDurationMapB.empty()) {
    family(bank.tvfDurationMapA, 0xa377cU, 0xa37fcU);
    family(bank.tvfDurationMapB, 0xa377cU, 0xa37fcU);
    bank.tvfDurationMapsPresent = true;
  }
  if (options.tvfCutoffLowFactors.empty()) {
    const auto factors = [&](auto& output, const std::size_t offset) {
      for (std::size_t entry = 0U; entry < output.size(); ++entry)
        output[entry] = std::bit_cast<float>(u32(offset + entry * 4U));
    };
    factors(bank.tvfCutoffLowFactors, 0xa3b10U);
    factors(bank.tvfCutoffHighFactors, 0xa3f10U);
    factors(bank.tvfCutoffPositiveOctaves, 0xa3fccU);
    factors(bank.tvfCutoffNegativeOctaves, 0xa3ffcU);
    bank.tvfCutoffFactorsPresent = true;
  }
  if (options.gainMapRows.empty()) {
    for (std::size_t row = 0U; row < 16U; ++row) {
      // Repaired DAT_001A1EB0 has twelve distinct 128-byte source rows;
      // selectors 12..15 alias row zero. Preserve the owner's full byte
      // indexing window, including adjacent bytes for indices 128..255.
      const auto gainRva = 0x9ed64U + (row < 12U ? row * 128U : 0U);
      // DAT_001A1EF0's sixteen key rows alias four source objects. None is
      // a null row: the old unresolved-pointer export falsely zeroed row0.
      const auto keyRva = row == 0U ? 0x9f364U :
          row == 1U ? 0x9f3e4U : row == 4U ? 0x9f4e4U : 0x9f464U;
      for (std::size_t key = 0U; key < 256U; ++key) {
        bank.gainMapRows[row * 256U + key] =
            std::to_integer<std::uint8_t>(image[gainRva + key]);
        bank.gainKeyMapRows[row * 256U + key] =
            std::to_integer<std::uint8_t>(image[keyRva + key]);
      }
    }
    // A4B88 indexes signed -240..240 around DAT_0019FB24, not forward
    // from it. The bounded, bias-240 span begins 240 floats earlier.
    for (std::size_t index = 0U; index < bank.gainCurve.size(); ++index)
      bank.gainCurve[index] = std::bit_cast<float>(u32(0x9f764U + index * 4U));
    bank.gainTablesPresent = true;
  }
  if (options.tvaAttackMapRows.empty()) {
    for (std::size_t row = 0U; row < 16U; ++row) {
      const auto attackRva = row == 0U ? 0x9fee8U :
          row == 1U ? 0x9ff68U : row == 4U ? 0xa0068U : 0x9ffe8U;
      const auto releaseRva = row == 0U ? 0x9fee8U :
          row == 1U ? 0xa00e8U : row == 4U ? 0xa0168U : 0x9ffe8U;
      for (std::size_t key = 0U; key < 128U; ++key) {
        bank.tvaAttackMapRows[row * 128U + key] =
            std::to_integer<std::uint8_t>(image[attackRva + key]);
        bank.tvaReleaseMapRows[row * 128U + key] =
            std::to_integer<std::uint8_t>(image[releaseRva + key]);
      }
    }
    bank.tvaDurationMapsPresent = true;
  }
  if (options.panTable.empty()) {
    for (std::size_t index = 0U; index < bank.panTable.size(); ++index)
      bank.panTable[index] = std::bit_cast<float>(u32(0x9eb60U + index * 4U));
    bank.panTablePresent = true;
  }
}

class Vsc32Model final : public PreparedModel {
public:
  Vsc32Model(BackendDescriptor descriptor, std::vector<RomFingerprint> fingerprints,
             std::vector<Vsc32PreparedBank> banks, const Vsc32Profile defaultProfile)
    : descriptor_(std::move(descriptor)), fingerprints_(std::move(fingerprints)),
      banks_(std::move(banks)), defaultProfile_(defaultProfile) {}

  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override { return "roland.vsc32.v3.2.family"; }
  std::string_view displayName() const noexcept override {
    return "Roland Virtual Sound Canvas 3.2 software family";
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override {
    return fingerprints_;
  }
  [[nodiscard]] std::span<const Vsc32PreparedBank> banks() const noexcept {
    return banks_;
  }
  [[nodiscard]] Vsc32Profile defaultProfile() const noexcept { return defaultProfile_; }

private:
  BackendDescriptor descriptor_;
  std::vector<RomFingerprint> fingerprints_;
  std::vector<Vsc32PreparedBank> banks_;
  Vsc32Profile defaultProfile_;
};

std::size_t bindingIndex(const std::uint8_t program,
                         const std::uint8_t note,
                         const std::uint8_t bankMsb) noexcept {
  return (static_cast<std::size_t>(bankMsb) * 128U + program) * 128U + note;
}

bool namesEquivalent(const std::string_view left,
                     const std::string_view right) noexcept {
  std::size_t leftIndex = 0U;
  std::size_t rightIndex = 0U;
  for (;;) {
    while (leftIndex < left.size() &&
           !std::isalnum(static_cast<unsigned char>(left[leftIndex]))) ++leftIndex;
    while (rightIndex < right.size() &&
           !std::isalnum(static_cast<unsigned char>(right[rightIndex]))) ++rightIndex;
    if (leftIndex == left.size() || rightIndex == right.size())
      return leftIndex == left.size() && rightIndex == right.size();
    const auto l = static_cast<char>(std::tolower(
        static_cast<unsigned char>(left[leftIndex++])));
    const auto r = static_cast<char>(std::tolower(
        static_cast<unsigned char>(right[rightIndex++])));
    if (l != r) return false;
  }
}

void prepareVoiceBindings(Vsc32PreparedBank& bank) {
  bank.voiceSampleIndices.assign(Vsc32PreparedBank::voiceBindingCount,
                                 vsc32MissingSample);
  bank.voiceToneIndices.assign(Vsc32PreparedBank::voiceBindingCount,
                               vsc32MissingSample);
  bank.voiceSecondarySampleIndices.assign(Vsc32PreparedBank::voiceBindingCount,
                                          vsc32MissingSample);
  if (bank.topology.tones.empty() || bank.topology.zones.empty() ||
      bank.topology.samples.empty()) return;

  std::array<std::uint16_t, 128U * 128U> toneIndices{};
  toneIndices.fill(vsc32MissingSample);
  for (const auto& coordinate : vsc32ProgramMap(bank.profile)) {
    std::uint16_t selected = vsc32MissingSample;
    for (std::size_t toneIndex = 0U; toneIndex < bank.topology.tones.size(); ++toneIndex) {
      if (bank.topology.tones[toneIndex].name == coordinate.name) {
        selected = static_cast<std::uint16_t>(toneIndex);
        break;
      }
    }
    if (selected == vsc32MissingSample) {
      for (std::size_t toneIndex = 0U; toneIndex < bank.topology.tones.size(); ++toneIndex) {
        if (namesEquivalent(bank.topology.tones[toneIndex].name, coordinate.name)) {
          selected = static_cast<std::uint16_t>(toneIndex);
          break;
        }
      }
    }
    if (selected != vsc32MissingSample)
      toneIndices[static_cast<std::size_t>(coordinate.bankMsb) * 128U + coordinate.program] = selected;
  }

  for (std::size_t bankMsb = 0U; bankMsb < 128U; ++bankMsb) {
    for (std::size_t program = 0U; program < 128U; ++program) {
      auto toneIndex = toneIndices[bankMsb * 128U + program];
      if (bank.topology.variationTablePresent) {
        // AAFE2 consumes the literal word, including FFFF. A similarly
        // named DAT tone is not a fallback for an unsupported selection.
        toneIndex = bank.topology.variationToneIndices[
            bankMsb * 128U + program];
      }
      if (toneIndex == vsc32MissingSample || toneIndex >= bank.topology.tones.size()) continue;
      const auto& tone = bank.topology.tones[toneIndex];
      const auto mask = tone.partialMask;
      for (std::size_t note = 0U; note < 128U; ++note) {
        const auto index = bindingIndex(static_cast<std::uint8_t>(program),
                                        static_cast<std::uint8_t>(note),
                                        static_cast<std::uint8_t>(bankMsb));
        bank.voiceToneIndices[index] = toneIndex;
        if ((mask & 0x01U) != 0U)
          bank.voiceSampleIndices[index] = vsc32SelectZoneSample(
              bank.topology, tone.partials[0], static_cast<std::uint8_t>(note));
        if ((mask & 0x02U) != 0U)
          bank.voiceSecondarySampleIndices[index] = vsc32SelectZoneSample(
              bank.topology, tone.partials[1], static_cast<std::uint8_t>(note));
      }
    }
  }
}

class Vsc32Backend final : public Backend {
public:
  explicit Vsc32Backend(Vsc32PreparationOptions options = {})
      : preparationOptions_(options) {
    descriptor_.id = "gehenna.roland.vsc32";
    descriptor_.displayName = "ROMnézia VSC 3.2 evidence backend";
    descriptor_.implementationVersion = "0.4.0-native-dry-c-api";
    descriptor_.capabilities = {
      true, true, true, true, true, RealtimeClass::safe,
      {"gehenna.roland.gs",
       "gehenna.roland.vsc32.owner-waveset",
       "gehenna.roland.vsc32.native-dry-subset",
       "gehenna.roland.vsc32.scalar-effects.chorus-delay-reverb0",
       "gehenna.roland.vsc32.typed-program-zone-resolution",
       "gehenna.roland.vsc32.state-snapshot-v1",
       "gehenna.roland.vsc32.c11-api-v1",
       "gehenna.roland.vsc32.profile.sc55",
       "gehenna.roland.vsc32.profile.sc88",
       "gehenna.roland.vsc32.profile.sc88pro"}};
  }

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    ProbeReport report;
    report.backendId = descriptor_.id;
    report.modelId = "roland.vsc32.v3.2.family";
    report.displayName = "Roland Virtual Sound Canvas 3.2";

    const auto profiles = vsc32Profiles();
    std::array<bool, 3U> found{};
    bool sawStructuralContainer = false;
    for (const auto& image : images) {
      if (image.role != RomRole::wave) continue;
      sawStructuralContainer =
        inspectVsc32Container(image.bytes).structurallyValid || sawStructuralContainer;
      const auto* identified = identifyVsc32Container(image.bytes);
      if (identified == nullptr) continue;

      for (std::size_t index = 0; index < profiles.size(); ++index) {
        if (&profiles[index] != identified || found[index]) continue;
        found[index] = true;
        report.recognized.push_back(fingerprint(image));
      }
    }
    const auto driver = ownerDriverSource(images, preparationOptions_);
    if (!driver.empty() && sha256(driver).hex() == ownerDriverSha256) {
      // Canonical naming and software-reference class make explicit-option
      // and firmware-image onboarding produce the same model identity.
      report.recognized.push_back(fingerprint({
          "VSC.vxd", RomRole::firmware, driver, EvidenceClass::softwareReference}));
    }

    bool complete = true;
    for (std::size_t index = 0; index < profiles.size(); ++index) {
      if (found[index]) continue;
      complete = false;
      report.missing.push_back({
        RomRole::wave,
        std::string{profiles[index].sourceFile} + " exact VSC 3.2 owner WaveSet container"});
    }

    if (complete) report.confidence = MatchConfidence::exact;
    else if (sawStructuralContainer || !report.recognized.empty())
      report.confidence = MatchConfidence::structural;

    report.caveats.emplace_back(
      "The SC-55/SC-88/SC-88Pro labels identify VSC 3.2 software profiles, not the similarly named hardware models.");
    report.caveats.emplace_back(
      "The native realtime path is a deterministic clean-room renderer: shared ADEL GM/GS MIDI state, owner-help/native variation coordinates, typed tone partial zone indices, recovered key-follow/upper-key multisample selection and sixteen descriptor slots, owner drum-kit mappings, supported Roland SysEx, controllers, pitch bend, native-Q15 phase/interpolation, mapped sample loops, two-partial layering, a scalar TVA stage with hash-bound duration/shape tables, the recovered TVF/LFO source-record fan-out, the bounded packed TVF consumer, and scalar chorus/delay plus owner reverb macro-0..5/6..7 workspaces are implemented. Private packed coefficient/resonance generation, complete per-voice LFO producer/application joins, transition/negative-overflow/finalizer parity, and packed x87/SSE parity remain open. The ADEL-owned v1 state snapshot and C11 façade are available, but neither claims native-owner DSP equivalence.");
    report.caveats.emplace_back(
      "No VSC DLL or operating-system component is loaded at runtime. Owner WaveSet containers and all derived definition/PCM data are caller-supplied evidence consumed during prepare() and must not be packaged.");
    if (driver.empty())
      report.caveats.emplace_back(
          "The optional exact owner VSC.vxd data image is absent. Native pitch-curve, portamento, pitch-envelope, TVA/TVF-duration, TVF-cutoff factor, velocity/key gain and pan lookup evidence remains unavailable unless explicitly supplied; WaveSets alone do not establish owner DSP fidelity.");
    return report;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
      result.error = "The exact complete VSC 3.2 vsc55/vsc88/vsc88pro WaveSet is required";
      return result;
    }
    std::optional<std::vector<std::byte>> driverData;
    if (preparationOptions_.defaultProfile != Vsc32Profile::sc55 &&
        preparationOptions_.defaultProfile != Vsc32Profile::sc88 &&
        preparationOptions_.defaultProfile != Vsc32Profile::sc88pro) {
      result.error = "The supplied VSC32 default sound-set profile is invalid";
      return result;
    }
    const auto driver = ownerDriverSource(images, preparationOptions_);
    if (!driver.empty()) {
      driverData = ownerDriverData(driver);
      if (!driverData) {
        result.error = "The supplied owner VSC.vxd data image does not match the exact hash-pinned VSC 3.2 driver";
        return result;
      }
      result.probe.caveats.emplace_back(
          "Native pitch/TVF lookup rows were copied off-thread from the exact hash-pinned owner VSC.vxd image; the driver was read as data, never loaded or executed.");
    }
    std::vector<Vsc32PreparedBank> banks;
    banks.reserve(vsc32Profiles().size());
    for (const auto& profile : vsc32Profiles()) {
      const RomImageView* source = nullptr;
      for (const auto& image : images) {
        if (image.role != RomRole::wave) continue;
        if (identifyVsc32Container(image.bytes) == &profile) {
          source = &image;
          break;
        }
      }
      if (source == nullptr) {
        result.error = "An exact VSC 3.2 WaveSet disappeared during preparation";
        return result;
      }
      auto bank = decodeVsc32Container(profile.profile, source->bytes);
      if (!bank) {
        result.error = "The exact VSC 3.2 WaveSet failed mapped container decoding";
        return result;
      }
      auto topology = decodeVsc32DefinitionTopology(bank->definition, bank->pcm.size());
      if (!topology) {
        result.error = "The exact VSC 3.2 WaveSet failed bounds-checked definition topology decoding";
        return result;
      }
      bank->topology = std::move(*topology);
      if (preparationOptions_.pitchCurveRowCount >
              Vsc32PreparedBank::pitchCurveRowCount ||
          (preparationOptions_.pitchCurveRowCount == 0U &&
           !preparationOptions_.pitchCurveRows.empty()) ||
          (preparationOptions_.pitchCurveRowCount != 0U &&
           preparationOptions_.pitchCurveRows.size() !=
               preparationOptions_.pitchCurveRowCount *
                   Vsc32PreparedBank::pitchCurveEntryCount)) {
        result.error = "The supplied VSC32 pitch-curve table has invalid geometry";
        return result;
      }
      for (std::size_t row = 0U;
           row < preparationOptions_.pitchCurveRowCount; ++row) {
        const auto curveSource = preparationOptions_.pitchCurveRows.subspan(
            row * Vsc32PreparedBank::pitchCurveEntryCount,
            Vsc32PreparedBank::pitchCurveEntryCount);
        for (std::size_t key = 0U;
             key < Vsc32PreparedBank::pitchCurveEntryCount; ++key) {
          if (!std::isfinite(curveSource[key])) {
            result.error = "The supplied VSC32 pitch-curve table contains a non-finite value";
            return result;
          }
          bank->pitchCurveRows[row][key] = curveSource[key];
        }
        bank->pitchCurveRowPresent[row] = true;
      }
      if (!preparationOptions_.portamentoDurationTable.empty() &&
          preparationOptions_.portamentoDurationTable.size() !=
              Vsc32PreparedBank::portamentoDurationEntryCount) {
        result.error = "The supplied VSC32 portamento-duration table has invalid geometry";
        return result;
      }
      if (!preparationOptions_.portamentoDurationTable.empty()) {
        std::copy(preparationOptions_.portamentoDurationTable.begin(),
                  preparationOptions_.portamentoDurationTable.end(),
                  bank->portamentoDurationTable.begin());
        bank->portamentoDurationTablePresent = true;
      }
      constexpr auto pitchMapBytes =
          Vsc32PreparedBank::pitchDurationMapSelectorCount *
          Vsc32PreparedBank::pitchDurationMapEntryCount;
      const auto pitchMapAEmpty = preparationOptions_.pitchDurationMapA.empty();
      const auto pitchMapBEmpty = preparationOptions_.pitchDurationMapB.empty();
      if (pitchMapAEmpty != pitchMapBEmpty ||
          (!pitchMapAEmpty &&
           (preparationOptions_.pitchDurationMapA.size() != pitchMapBytes ||
            preparationOptions_.pitchDurationMapB.size() != pitchMapBytes))) {
        result.error = "The supplied VSC32 pitch-duration map families have invalid geometry";
        return result;
      }
      if (!pitchMapAEmpty) {
        bank->pitchDurationMapA.assign(preparationOptions_.pitchDurationMapA.begin(),
                                       preparationOptions_.pitchDurationMapA.end());
        bank->pitchDurationMapB.assign(preparationOptions_.pitchDurationMapB.begin(),
                                       preparationOptions_.pitchDurationMapB.end());
        bank->pitchDurationMapsPresent = true;
      }
      if (!preparationOptions_.pitchEnvelopeScaleTable.empty() &&
          preparationOptions_.pitchEnvelopeScaleTable.size() !=
              Vsc32PreparedBank::pitchEnvelopeScaleEntryCount) {
        result.error = "The supplied VSC32 pitch-envelope scale table has invalid geometry";
        return result;
      }
      if (!preparationOptions_.pitchEnvelopeScaleTable.empty()) {
        std::copy(preparationOptions_.pitchEnvelopeScaleTable.begin(),
                  preparationOptions_.pitchEnvelopeScaleTable.end(),
                  bank->pitchEnvelopeScaleTable.begin());
        bank->pitchEnvelopeScaleTablePresent = true;
      }
      constexpr auto tvfMapBytes =
          Vsc32PreparedBank::tvfDurationMapSelectorCount * 128U;
      const auto tvfAEmpty = preparationOptions_.tvfDurationMapA.empty();
      const auto tvfBEmpty = preparationOptions_.tvfDurationMapB.empty();
      if (tvfAEmpty != tvfBEmpty ||
          (!tvfAEmpty && (preparationOptions_.tvfDurationMapA.size() != tvfMapBytes ||
                         preparationOptions_.tvfDurationMapB.size() != tvfMapBytes))) {
        result.error = "The supplied VSC32 TVF-duration map families have invalid geometry";
        return result;
      }
      if (!tvfAEmpty) {
        bank->tvfDurationMapA.assign(preparationOptions_.tvfDurationMapA.begin(),
                                    preparationOptions_.tvfDurationMapA.end());
        bank->tvfDurationMapB.assign(preparationOptions_.tvfDurationMapB.begin(),
                                    preparationOptions_.tvfDurationMapB.end());
        bank->tvfDurationMapsPresent = true;
      }
      const auto lowEmpty = preparationOptions_.tvfCutoffLowFactors.empty();
      if (preparationOptions_.tvfCutoffHighFactors.empty() != lowEmpty ||
          preparationOptions_.tvfCutoffPositiveOctaves.empty() != lowEmpty ||
          preparationOptions_.tvfCutoffNegativeOctaves.empty() != lowEmpty ||
          (!lowEmpty &&
           (preparationOptions_.tvfCutoffLowFactors.size() != bank->tvfCutoffLowFactors.size() ||
            preparationOptions_.tvfCutoffHighFactors.size() != bank->tvfCutoffHighFactors.size() ||
            preparationOptions_.tvfCutoffPositiveOctaves.size() != bank->tvfCutoffPositiveOctaves.size() ||
            preparationOptions_.tvfCutoffNegativeOctaves.size() != bank->tvfCutoffNegativeOctaves.size()))) {
        result.error = "The supplied VSC32 TVF-cutoff factor tables have invalid geometry";
        return result;
      }
      if (!lowEmpty) {
        const auto factors = [](const auto source, auto& target) {
          if (std::any_of(source.begin(), source.end(),
                [](const float value) { return !std::isfinite(value) || value <= 0.0F; }))
            return false;
          std::copy(source.begin(), source.end(), target.begin());
          return true;
        };
        if (!factors(preparationOptions_.tvfCutoffLowFactors, bank->tvfCutoffLowFactors) ||
            !factors(preparationOptions_.tvfCutoffHighFactors, bank->tvfCutoffHighFactors) ||
            !factors(preparationOptions_.tvfCutoffPositiveOctaves, bank->tvfCutoffPositiveOctaves) ||
            !factors(preparationOptions_.tvfCutoffNegativeOctaves, bank->tvfCutoffNegativeOctaves)) {
          result.error = "The supplied VSC32 TVF-cutoff factor tables contain invalid values";
          return result;
        }
        bank->tvfCutoffFactorsPresent = true;
      }
      const auto gainEmpty = preparationOptions_.gainMapRows.empty();
      if (preparationOptions_.gainKeyMapRows.empty() != gainEmpty ||
          preparationOptions_.gainCurve.empty() != gainEmpty ||
          (!gainEmpty &&
           (preparationOptions_.gainMapRows.size() != bank->gainMapRows.size() ||
            preparationOptions_.gainKeyMapRows.size() != bank->gainKeyMapRows.size() ||
            preparationOptions_.gainCurve.size() != bank->gainCurve.size()))) {
        result.error = "The supplied VSC32 gain lookup families have invalid geometry";
        return result;
      }
      if (!gainEmpty) {
        if (std::any_of(preparationOptions_.gainCurve.begin(),
                       preparationOptions_.gainCurve.end(),
                       [](const float value) { return !std::isfinite(value) || value < 0.0F; })) {
          result.error = "The supplied VSC32 gain curve contains invalid values";
          return result;
        }
        std::copy(preparationOptions_.gainMapRows.begin(),
                  preparationOptions_.gainMapRows.end(), bank->gainMapRows.begin());
        std::copy(preparationOptions_.gainKeyMapRows.begin(),
                  preparationOptions_.gainKeyMapRows.end(), bank->gainKeyMapRows.begin());
        std::copy(preparationOptions_.gainCurve.begin(),
                  preparationOptions_.gainCurve.end(), bank->gainCurve.begin());
        bank->gainTablesPresent = true;
      }
      const auto tvaEmpty = preparationOptions_.tvaAttackMapRows.empty();
      if (preparationOptions_.tvaReleaseMapRows.empty() != tvaEmpty ||
          (!tvaEmpty &&
           (preparationOptions_.tvaAttackMapRows.size() != bank->tvaAttackMapRows.size() ||
            preparationOptions_.tvaReleaseMapRows.size() != bank->tvaReleaseMapRows.size()))) {
        result.error = "The supplied VSC32 TVA-duration map families have invalid geometry";
        return result;
      }
      if (!tvaEmpty) {
        std::copy(preparationOptions_.tvaAttackMapRows.begin(),
                  preparationOptions_.tvaAttackMapRows.end(), bank->tvaAttackMapRows.begin());
        std::copy(preparationOptions_.tvaReleaseMapRows.begin(),
                  preparationOptions_.tvaReleaseMapRows.end(), bank->tvaReleaseMapRows.begin());
        bank->tvaDurationMapsPresent = true;
      }
      if (!preparationOptions_.panTable.empty()) {
        if (preparationOptions_.panTable.size() != bank->panTable.size() ||
            std::any_of(preparationOptions_.panTable.begin(),
                        preparationOptions_.panTable.end(),
                        [](const float value) {
                          return !std::isfinite(value) || value < 0.0F || value > 1.0F;
                        })) {
          result.error = "The supplied VSC32 pan coefficient table is invalid";
          return result;
        }
        std::copy(preparationOptions_.panTable.begin(),
                  preparationOptions_.panTable.end(), bank->panTable.begin());
        bank->panTablePresent = true;
      }
      if (driverData) prepareOwnerDriverTables(*bank, *driverData, preparationOptions_);
      if (!preparationOptions_.privateCallbackStates.empty() &&
          preparationOptions_.privateCallbackStates.size() !=
              Vsc32PreparedBank::privateCallbackStateCount) {
        result.error = "The supplied VSC32 private callback state table has invalid geometry";
        return result;
      }
      if (!preparationOptions_.privateCallbackStates.empty()) {
        std::copy(preparationOptions_.privateCallbackStates.begin(),
                  preparationOptions_.privateCallbackStates.end(),
                  bank->privateCallbackStates.begin());
        bank->privateCallbackStatesPresent = true;
      }
      if (!preparationOptions_.packedTvfOwnerStates.empty() &&
          preparationOptions_.packedTvfOwnerStates.size() !=
              Vsc32PreparedBank::packedTvfOwnerStateCount) {
        result.error = "The supplied VSC32 packed-TVF owner table has invalid geometry";
        return result;
      }
      if (!preparationOptions_.packedTvfOwnerStates.empty()) {
        std::copy(preparationOptions_.packedTvfOwnerStates.begin(),
                  preparationOptions_.packedTvfOwnerStates.end(),
                  bank->packedTvfOwnerStates.begin());
        bank->packedTvfOwnerStatesPresent = true;
      }
      if (!preparationOptions_.drumDefinitions.empty() &&
          preparationOptions_.drumDefinitions.size() !=
              Vsc32PreparedBank::drumDefinitionCount) {
        result.error = "The supplied VSC32 drum-definition table has invalid geometry";
        return result;
      }
      if (!preparationOptions_.drumDefinitions.empty()) {
        std::copy(preparationOptions_.drumDefinitions.begin(),
                  preparationOptions_.drumDefinitions.end(),
                  bank->drumDefinitions.begin());
        bank->drumDefinitionsPresent = true;
      } else if (bank->topology.drumProgramTablePresent &&
                 !bank->topology.drumKits.empty()) {
        auto kit = bank->topology.drumProgramKitIndices[0U];
        if (kit == 0xffU) kit = 0U; // AAD67's native initialization fallback.
        for (std::size_t map = 0U; map < Vsc32PreparedBank::drumDefinitionMapCount; ++map)
          std::copy(bank->topology.drumKits[kit].keys.begin(),
                    bank->topology.drumKits[kit].keys.end(),
                    bank->drumDefinitions.begin() +
                        map * Vsc32PreparedBank::drumDefinitionKeyCount);
        bank->drumDefinitionsPresent = true;
        bank->drumDefinitionsOwnerDerived = true;
      }
      prepareVoiceBindings(*bank);
      banks.push_back(std::move(*bank));
    }
    result.model = std::make_unique<Vsc32Model>(
        descriptor_, result.probe.recognized, std::move(banks), preparationOptions_.defaultProfile);
    return result;
  }

  InstanceResult createInstance(const PreparedModel& model, const double sampleRate,
                                const std::uint32_t maximumBlockSize) const override {
    const auto* vsc32 = dynamic_cast<const Vsc32Model*>(&model);
    if (vsc32 == nullptr || model.backend().id != descriptor_.id)
      return {nullptr, "Prepared model does not belong to the VSC32 backend"};
    if (!std::isfinite(sampleRate) || !vsc32RateModeFor(sampleRate).has_value() ||
        maximumBlockSize == 0U)
      return {nullptr, "VSC32 requires 11.025, 22.05, or 44.1 kHz and a non-zero block size"};
    for (const auto& bank : vsc32->banks()) {
      const auto pitchRowsComplete = std::all_of(
          bank.topology.tones.begin(), bank.topology.tones.end(),
          [&](const auto& tone) {
            return tone.partialMask == 0U ||
                (tone.pitchCurveSelector < bank.pitchCurveRowPresent.size() &&
                 bank.pitchCurveRowPresent[tone.pitchCurveSelector]);
          });
      if (!pitchRowsComplete || !bank.portamentoDurationTablePresent ||
          !bank.pitchDurationMapsPresent || !bank.pitchEnvelopeScaleTablePresent ||
          !bank.tvfDurationMapsPresent || !bank.tvfCutoffFactorsPresent ||
          !bank.gainTablesPresent || !bank.tvaDurationMapsPresent ||
          !bank.panTablePresent)
        return {nullptr,
            "VSC32 native playback requires the exact hash-pinned VSC.vxd read as data "
            "during preparation, or complete externally supplied native lookup evidence "
            "for pitch, portamento, TVA/TVF envelopes, cutoff, gain and pan. "
            "WaveSet-only preparation remains available for inspection; no DLL/driver is executed."};
    }
    return {std::make_unique<Vsc32DryEngine>(vsc32->banks(), sampleRate, maximumBlockSize,
                                           vsc32->defaultProfile()), {}};
  }

private:
  BackendDescriptor descriptor_;
  Vsc32PreparationOptions preparationOptions_{};
};

} // namespace

std::unique_ptr<Backend> createVsc32Backend() {
  return std::make_unique<Vsc32Backend>();
}

std::unique_ptr<Backend> createVsc32Backend(
    const Vsc32PreparationOptions options) {
  return std::make_unique<Vsc32Backend>(options);
}

} // namespace gehenna::adel::backends
