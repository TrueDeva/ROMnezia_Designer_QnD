#include "gehenna/adel/backends/sc88_backend.h"
#include "gehenna/adel/backends/sc88_control_rom.h"
#include "gehenna/adel/backends/sc88_dry_voice.h"
#include "gehenna/adel/backends/sc88_pitch.h"
#include "gehenna/adel/backends/sc88_realtime.h"
#include "gehenna/adel/backends/sccore_reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace gehenna::adel::backends {
namespace {

const std::array rackProfiles{
  RackProfileDescriptor{
    "roland.sc88.native",
    "Roland SC-88 (native hardware map)",
    "gehenna.roland.sc88",
    "roland.sc88.v1.00",
    RackProfileClass::deviceNative,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::nativeDevice,
    "research/profiles/roland-sc88/sc88-map-patches.csv",
    "All 418 native SC-88-map coordinates are catalogued and available to "
    "the owner-ROM-backed dry realtime alpha."},
};

constexpr std::size_t sc88MelodicPatchCount = 418U;

const auto controlHash = Sha256Digest::fromHex(
  "875f561d009fba79296c745b02a83df91105346e292f575d16cf484a17b85be8");
const auto waveHash = Sha256Digest::fromHex(
  "8112d08d0a847c2308a29cb11217f23f8c3ecaf4127a028ca3b46e7b7debafa1");
const auto sccoreHash = Sha256Digest::fromHex(
  "117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1");

class Sc88Model final : public PreparedModel {
public:
  Sc88Model(BackendDescriptor descriptor, std::vector<RomFingerprint> fingerprints,
            Sc88DryInterpolationKernel interpolationKernel,
            SccoreReferenceTables referenceTables,
            std::vector<Sc88PreparedDryWave> waves,
            std::vector<Sc88DryAlphaPatch> patches)
    : descriptor_(std::move(descriptor)), fingerprints_(std::move(fingerprints)),
      interpolationKernel_(std::move(interpolationKernel)),
      referenceTables_(std::move(referenceTables)),
      waves_(std::move(waves)), patches_(std::move(patches)) {}

  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override {
    return "roland.canvas.sc88-scva-reference";
  }
  std::string_view displayName() const noexcept override {
    return "Roland SC-88 / SC-88Pro / SC-8820 audible reference model";
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override { return fingerprints_; }
  [[nodiscard]] std::span<const Sc88PreparedDryWave> waves() const noexcept {
    return waves_;
  }
  [[nodiscard]] std::span<const Sc88DryAlphaPatch> patches() const noexcept {
    return patches_;
  }
  [[nodiscard]] const Sc88DryInterpolationKernel& interpolationKernel() const noexcept {
    return interpolationKernel_;
  }
  [[nodiscard]] const SccoreReferenceTables& referenceTables() const noexcept {
    return referenceTables_;
  }

private:
  BackendDescriptor descriptor_;
  std::vector<RomFingerprint> fingerprints_;
  Sc88DryInterpolationKernel interpolationKernel_;
  SccoreReferenceTables referenceTables_;
  std::vector<Sc88PreparedDryWave> waves_;
  std::vector<Sc88DryAlphaPatch> patches_;
};

const Sc88MultisampleRecord* resolveMultisample(
    const Sc88ControlRomLayout& layout, const std::uint16_t reference) {
  const auto offset = layout.multisampleTableOffset + reference;
  const auto match = std::find_if(layout.multisamples.begin(), layout.multisamples.end(),
      [offset](const auto& candidate) { return candidate.offset == offset; });
  return match == layout.multisamples.end() ? nullptr : &*match;
}

const Sc88SampleDescriptor* resolveDescriptor(
    const Sc88ControlRomLayout& layout, const std::uint16_t reference) {
  const auto match = std::find_if(layout.sampleDescriptors.begin(),
      layout.sampleDescriptors.end(), [reference](const auto& candidate) {
        return candidate.reference == reference;
      });
  return match == layout.sampleDescriptors.end() ? nullptr : &*match;
}

class Sc88Backend final : public Backend {
public:
  Sc88Backend() {
    descriptor_.id = "gehenna.roland.sc88";
    descriptor_.displayName = "ROMnézia SC-88 evidence backend";
    descriptor_.implementationVersion = "0.4.0-alpha.1";
    descriptor_.capabilities = {
      true, false, true, true, false, RealtimeClass::safe,
      {"gehenna.roland.gs-midi1", "gehenna.roland.sc88.xp-gs-wave",
       "gehenna.roland.sc88.dry-alpha",
       "gehenna.roland.sccore.sc88pro-sc8820-reference"}};
  }

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    ProbeReport report;
    report.backendId = descriptor_.id;
    report.modelId = "roland.sc88.v1.00";
    report.displayName = "Roland SC-88 v1.00";

    bool foundControl = false;
    bool foundWave = false;
    bool foundSccore = false;
    bool sawStructuralControl = false;
    std::size_t decodedDrumSets = 0;
    std::size_t decodedMultisamples = 0;
    std::size_t decodedSampleDescriptors = 0;
    std::size_t decodedTones = 0;
    std::size_t decodedToneBanks = 0;
    bool sawStructuralWave = false;
    for (const auto& image : images) {
      if (image.role == RomRole::control && image.bytes.size() == 524288U) {
        auto value = fingerprint(image);
        const auto layout = decodeSc88ControlRom(image.bytes);
        sawStructuralControl = layout.headerMatched;
        decodedDrumSets = layout.drumSets.size();
        decodedMultisamples = layout.multisamples.size();
        decodedSampleDescriptors = layout.sampleDescriptors.size();
        decodedTones = layout.tones.size();
        decodedToneBanks = layout.toneMapBanks.size();
        if (value.sha256 == controlHash) {
          foundControl = true;
          report.recognized.push_back(std::move(value));
        } else {
          if (sawStructuralControl) report.recognized.push_back(std::move(value));
        }
      }
      if (image.role == RomRole::wave && image.bytes.size() == 8388608U) {
        auto value = fingerprint(image);
        if (value.sha256 == waveHash) {
          foundWave = true;
          report.recognized.push_back(std::move(value));
        } else {
          constexpr std::string_view marker{"Roland XP-GS    Ver.1.00"};
          const auto* begin = reinterpret_cast<const char*>(image.bytes.data());
          const std::string_view bytes{begin, image.bytes.size()};
          sawStructuralWave = bytes.find(marker) != std::string_view::npos;
        }
      }
      if (image.evidence == EvidenceClass::softwareReference &&
          image.bytes.size() == 27'347'456U) {
        auto value = fingerprint(image);
        if (value.sha256 == sccoreHash) {
          foundSccore = true;
          report.recognized.push_back(std::move(value));
        }
      }
    }

    if (!foundControl) report.missing.push_back({RomRole::control, "SC-88 v1.00 512 KiB control ROM"});
    if (!foundWave) report.missing.push_back({RomRole::wave, "SC-88 XP-GS v1.00 canonical 8 MiB waveform bank"});
    if (!foundSccore)
      report.missing.push_back({RomRole::unknown,
          "Sound Canvas VA v1.1.6 SCCore.dll sampler reference"});

    if (foundControl && foundWave && foundSccore) {
      report.confidence = MatchConfidence::exact;
    } else if (foundControl || foundWave || sawStructuralControl || sawStructuralWave) {
      report.confidence = MatchConfidence::structural;
    }
    if (sawStructuralControl) {
      report.caveats.emplace_back(
        "SC-88 control layout anchor decoded: " + std::to_string(decodedDrumSets) +
        " measured drum-set records (128 raw entries each) and " +
        std::to_string(decodedMultisamples) + " indexed multisamples, " +
        std::to_string(decodedSampleDescriptors) + " sample descriptors, " +
        std::to_string(decodedTones) + " tone records, and " +
        std::to_string(decodedToneBanks) +
        " SC-88 Bank Select rows; TVA/TVF/LFO bytes remain raw.");
    }
    report.caveats.emplace_back(
      "The realtime dry alpha covers all 418 melodic SC-88 map coordinates. "
      "It has no drums, effects, SysEx, DAC model, or hardware-conformance claim.");
    report.caveats.emplace_back("XP-GS v1.00 evidence must not be redistributed with the product.");
    report.caveats.emplace_back(
      "The exact four-tap sampler table is read in memory from the immutable "
      "owner SCCore cache and is not redistributed as a derived artifact.");
    report.caveats.emplace_back(
      "The same exact SCCore image supplies the private SC-88Pro and SC-8820 "
      "reference maps; decoded data is prepared in memory and never republished.");
    return report;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
      result.error = "An exact, complete SC-88 v1.00 control/wave evidence set is required";
      return result;
    }
    std::span<const std::byte> controlBytes;
    std::span<const std::byte> waveBytes;
    std::span<const std::byte> sccoreBytes;
    for (const auto& image : images) {
      const auto digest = sha256(image.bytes);
      if (image.role == RomRole::control && digest == controlHash)
        controlBytes = image.bytes;
      if (image.role == RomRole::wave && digest == waveHash)
        waveBytes = image.bytes;
      if (image.evidence == EvidenceClass::softwareReference &&
          image.bytes.size() == 27'347'456U && digest == sccoreHash)
        sccoreBytes = image.bytes;
    }
    auto interpolationKernel = decodeSc88DryInterpolationKernel(sccoreBytes);
    if (!interpolationKernel.valid()) {
      result.error = "The exact SCCore sampler interpolation table could not be decoded";
      return result;
    }
    const auto layout = decodeSc88ControlRom(controlBytes);
    std::vector<Sc88PreparedDryWave> waves;
    waves.reserve(layout.sampleDescriptors.size());
    std::unordered_map<std::uint16_t, std::uint16_t> waveIndices;
    std::vector<Sc88DryAlphaPatch> patches;
    patches.reserve(sc88MelodicPatchCount);

    for (const auto& bank : layout.toneMapBanks) {
      for (std::uint16_t program = 0U; program < 128U; ++program) {
        const auto* tone = layout.resolveTone(
            bank.bankMsb, static_cast<std::uint8_t>(program));
        if (tone == nullptr) continue;
        if (tone->partials.empty()) {
          result.error = "A mapped SC-88 tone has no decoded partials";
          return result;
        }
        Sc88DryAlphaPatch patch;
        patch.bankMsb = bank.bankMsb;
        patch.program = static_cast<std::uint8_t>(program);
        patch.partialCount = static_cast<std::uint8_t>(
            std::min<std::size_t>(tone->partials.size(), patch.partials.size()));
        std::size_t preparedNotes = 0U;
        for (std::size_t partialIndex = 0U;
             partialIndex < patch.partialCount; ++partialIndex) {
          const auto& sourcePartial = tone->partials[partialIndex];
          auto& preparedPartial = patch.partials[partialIndex];
          preparedPartial.forensics = sourcePartial.forensics;
          preparedPartial.rawToneCommonLevel = tone->forensics.rawLevel;
          const auto* multisample = resolveMultisample(
              layout, sourcePartial.multisampleReference);
          if (multisample == nullptr) continue;
          for (std::uint16_t note = 0U; note < 128U; ++note) {
            const auto zone = std::find_if(
                multisample->zones.begin(), multisample->zones.end(),
                [note](const auto& candidate) { return note <= candidate.keyHigh; });
            if (zone == multisample->zones.end() ||
                zone->sampleDescriptorReference == 0xffffU)
              continue;
            const auto* descriptor = resolveDescriptor(
                layout, zone->sampleDescriptorReference);
            if (descriptor == nullptr) continue;
            auto [waveIndex, inserted] = waveIndices.try_emplace(
                descriptor->reference,
                static_cast<std::uint16_t>(waves.size()));
            if (inserted) {
              auto wave = prepareSc88DryWave(waveBytes, *descriptor);
              if (!wave.valid()) {
                waveIndices.erase(waveIndex);
                continue;
              }
              waves.push_back(std::move(wave));
            }
            auto& binding = preparedPartial.notes[note];
            binding.waveIndex = waveIndex->second;
            binding.pitch = makeSc88StaticPitchContext(
                static_cast<std::uint8_t>(note), *descriptor, *zone,
                tone->forensics, sourcePartial.forensics);
            ++preparedNotes;
          }
        }
        if (preparedNotes == 0U) {
          result.error =
              "A mapped SC-88 tone did not yield playable owner-ROM notes";
          return result;
        }
        patches.push_back(std::move(patch));
      }
    }
    if (patches.size() != sc88MelodicPatchCount) {
      result.error = "The exact SC-88 map did not yield all 418 melodic patches";
      return result;
    }
    auto reference = prepareSccoreReference(sccoreBytes, waves.size());
    if (!reference) {
      result.error = reference.error;
      return result;
    }
    waves.insert(waves.end(),
                 std::make_move_iterator(reference.waves.begin()),
                 std::make_move_iterator(reference.waves.end()));
    patches.insert(patches.end(),
                   std::make_move_iterator(reference.patches.begin()),
                   std::make_move_iterator(reference.patches.end()));
    std::sort(patches.begin(), patches.end(), [](const auto& left, const auto& right) {
      return std::tuple{left.toneMap, left.bankMsb, left.program} <
             std::tuple{right.toneMap, right.bankMsb, right.program};
    });
    result.model = std::make_unique<Sc88Model>(
        descriptor_, result.probe.recognized, std::move(interpolationKernel),
        std::move(reference.tables),
        std::move(waves), std::move(patches));
    return result;
  }

  InstanceResult createInstance(const PreparedModel& model, const double sampleRate,
                                const std::uint32_t maximumBlockSize) const override {
    const auto* sc88 = dynamic_cast<const Sc88Model*>(&model);
    if (sc88 == nullptr || model.backend().id != descriptor_.id)
      return {nullptr, "Prepared model does not belong to the SC-88 backend"};
    if (!std::isfinite(sampleRate) || sampleRate < 8000.0 ||
        maximumBlockSize == 0U)
      return {nullptr, "A finite sample rate >= 8 kHz and a non-zero block size are required"};
    return {std::make_unique<Sc88DryAlphaEngine>(
                sc88->waves(), sc88->patches(), sc88->interpolationKernel(),
                sc88->referenceTables(),
                sampleRate, maximumBlockSize), {}};
  }

private:
  BackendDescriptor descriptor_;
};

} // namespace

std::unique_ptr<Backend> createSc88Backend() {
  return std::make_unique<Sc88Backend>();
}

std::span<const RackProfileDescriptor> sc88RackProfiles() noexcept {
  return rackProfiles;
}

} // namespace gehenna::adel::backends
