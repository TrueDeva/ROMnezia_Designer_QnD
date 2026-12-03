#include "gehenna/adel/native_rom.h"

#include <algorithm>
#include <array>
#include <utility>

namespace gehenna::adel {
namespace {

constexpr auto feature(const NativeMappingFeature value) noexcept {
  return static_cast<NativeMappingFeatureMask>(value);
}

const std::array sc55Artifacts{
    PinnedRomArtifactSpec{
        "sc55-control-v1.21", RomRole::control, 262144U,
        Sha256Digest::fromHex(
            "effc6132d68f7e300aaef915ccdd08aba93606c22d23e580daf9ea6617913af1"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "sc55-cpu-v1.13", RomRole::cpu, 32768U,
        Sha256Digest::fromHex(
            "7e1bacd1d7c62ed66e465ba05597dcd60dfc13fc23de0287fdbce6cf906c6544"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "sc55-wave-a-v0.20", RomRole::wave, 1048576U,
        Sha256Digest::fromHex(
            "5655509a531804f97ea2d7ef05b8fec20ebf46216b389a84c44169257a4d2007"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "sc55-wave-b-v0.20", RomRole::wave, 1048576U,
        Sha256Digest::fromHex(
            "c655b159792d999b90df9e4fa782cf56411ba1eaa0bb3ac2bdaf09e1391006b1"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "sc55-wave-c-v0.20", RomRole::wave, 1048576U,
        Sha256Digest::fromHex(
            "334b2d16be3c2362210fdbec1c866ad58badeb0f84fd9bf5d0ac599baf077cc2"),
        EvidenceClass::nativeDevice},
};

const std::array sc88Artifacts{
    PinnedRomArtifactSpec{
        "sc88-control-v1.01", RomRole::control, 524288U,
        Sha256Digest::fromHex(
            "875f561d009fba79296c745b02a83df91105346e292f575d16cf484a17b85be8"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "sc88-xp-gs-v1.00-canonical", RomRole::wave, 8388608U,
        Sha256Digest::fromHex(
            "8112d08d0a847c2308a29cb11217f23f8c3ecaf4127a028ca3b46e7b7debafa1"),
        EvidenceClass::conversion},
};

const std::array mt32Artifacts{
    PinnedRomArtifactSpec{
        "mt32-old-control-v1.07-mux0", RomRole::control, 32768U,
        Sha256Digest::fromHex(
            "967d2e3c782d87015b4a0b08348baf6bef9ad7fa7fb0d2e35d83b3158850bafd"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "mt32-old-control-v1.07-mux1", RomRole::control, 32768U,
        Sha256Digest::fromHex(
            "f2889cdd5e8dce2989d0a63628480191eba50aa46e3ee349fcc4926045ebaf91"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "mt32-pcm", RomRole::wave, 524288U,
        Sha256Digest::fromHex(
            "d9164063f293410cf33f2f64cdcea6893b44723fe41938e07ec9aef58b406238"),
        EvidenceClass::nativeDevice},
};

const std::array cm32lArtifacts{
    PinnedRomArtifactSpec{
        "cm32l-control-v1.02", RomRole::control, 65536U,
        Sha256Digest::fromHex(
            "08d68695e5bff6bbcbb751d6e4453db9f5ead0b5f41e86480798a04376dfe090"),
        EvidenceClass::nativeDevice},
    PinnedRomArtifactSpec{
        "cm32l-pcm", RomRole::wave, 1048576U,
        Sha256Digest::fromHex(
            "0dc50190bb7ea3fb212c970346b771a511772b528801e7eda6d27efda8c40698"),
        EvidenceClass::nativeDevice},
};

// These MU-10 binaries are retained software-reference ROMs, not independently
// attested physical reads. Keep the model identity-only until the decoder,
// extent, timing, and device-law contracts are evidence-complete.
const std::array mu10Artifacts{
    PinnedRomArtifactSpec{
        "yamaha-mu10-v005-control-reference", RomRole::control, 524288U,
        Sha256Digest::fromHex(
            "e02a5b068e44cf4d50726986a9cddfd7e5f0955f79ed89a707536cbb1a5a513d"),
        EvidenceClass::softwareReference},
    PinnedRomArtifactSpec{
        "yamaha-mu10-v005-wave-reference", RomRole::wave, 4194304U,
        Sha256Digest::fromHex(
            "9756a9371d3c057b6fd7e1d6716c5e31fac9515356d056ab1ce651306a53ace9"),
        EvidenceClass::softwareReference},
};

const std::array definitions{
    PinnedRomSetSpec{
        "roland.sc55.v1.21", "Roland SC-55 control v1.21 / CPU v1.13 / wave v0.20",
        "gehenna.roland.sc55", "research/manifests/roms/roland-sc55-v121.json",
        "research/notes/native-adel-rom-api-v1.md#sc-55",
        NativeRomHandoffStatus::controlMapped,
        feature(NativeMappingFeature::midiByteIngress) |
            feature(NativeMappingFeature::rolandSysExEnvelope) |
            feature(NativeMappingFeature::rolandDt1Dispatch),
        sc55Artifacts},
    PinnedRomSetSpec{
        "roland.sc88.v1.00", "Roland SC-88 control v1.01 / XP-GS wave v1.00",
        "gehenna.roland.sc88", "research/manifests/roms/roland-sc88-v100.json",
        "research/notes/native-adel-rom-api-v1.md#sc-88",
        NativeRomHandoffStatus::renderableSubset,
        feature(NativeMappingFeature::controlRomTables) |
            feature(NativeMappingFeature::waveformDecode) |
            feature(NativeMappingFeature::renderableSubset),
        sc88Artifacts},
    PinnedRomSetSpec{
        "roland.mt32.old.v1.07", "Roland MT-32 old-generation control v1.07 / PCM",
        "gehenna.roland.la", "research/manifests/roms/roland-mt32-old-v107.json",
        "research/notes/native-adel-rom-api-v1.md#mt-32-and-cm-32l",
        NativeRomHandoffStatus::identityOnly, 0U, mt32Artifacts},
    PinnedRomSetSpec{
        "roland.cm32l.v1.02", "Roland CM-32L control v1.02 / PCM",
        "gehenna.roland.la", "research/manifests/roms/roland-cm32l-v102.json",
        "research/notes/native-adel-rom-api-v1.md#mt-32-and-cm-32l",
        NativeRomHandoffStatus::identityOnly, 0U, cm32lArtifacts},
    PinnedRomSetSpec{
        "yamaha.mu10.v0.05",
        "Yamaha MU-10 v0.05 software-reference ROM set",
        "gehenna.yamaha.mu10",
        "research/manifests/roms/yamaha-mu10-rom-only-inputs-v1.json",
        "research/notes/yamaha-mu10-adel-identity-backend-v1.md",
        NativeRomHandoffStatus::identityOnly, 0U, mu10Artifacts},
};

struct MatchState {
  std::vector<RomFingerprint> fingerprints;
  std::vector<bool> used;
  std::vector<std::size_t> definitionToInput;
};

MatchState match(const PinnedRomSetSpec& definition,
                 const std::span<const RomImageView> images) {
  MatchState state;
  state.fingerprints.reserve(images.size());
  for (const auto& image : images) state.fingerprints.push_back(fingerprint(image));
  state.used.resize(images.size());
  state.definitionToInput.assign(definition.artifacts.size(), images.size());

  for (std::size_t expectedIndex = 0; expectedIndex < definition.artifacts.size();
       ++expectedIndex) {
    const auto& expected = definition.artifacts[expectedIndex];
    for (std::size_t inputIndex = 0; inputIndex < images.size(); ++inputIndex) {
      const auto& candidate = state.fingerprints[inputIndex];
      if (!state.used[inputIndex] && candidate.role == expected.role &&
          candidate.size == expected.size && candidate.sha256 == expected.sha256) {
        state.used[inputIndex] = true;
        state.definitionToInput[expectedIndex] = inputIndex;
        break;
      }
    }
  }
  return state;
}

} // namespace

PreparedRomSet::PreparedRomSet(const PinnedRomSetSpec& definition,
                               std::vector<PreparedRomImage> images)
    : definition_(&definition), images_(std::move(images)) {
  fingerprints_.reserve(images_.size());
  for (const auto& image : images_) fingerprints_.push_back(image.fingerprint);
}

const PreparedRomImage* PreparedRomSet::find(
    const std::string_view logicalName) const noexcept {
  const auto found = std::ranges::find_if(images_, [logicalName](const auto& image) {
    return image.fingerprint.logicalName == logicalName;
  });
  return found == images_.end() ? nullptr : &*found;
}

std::span<const PinnedRomSetSpec> pinnedRomSets() noexcept {
  return definitions;
}

const PinnedRomSetSpec* findPinnedRomSet(const std::string_view modelId) noexcept {
  const auto found = std::ranges::find_if(definitions, [modelId](const auto& candidate) {
    return candidate.modelId == modelId;
  });
  return found == definitions.end() ? nullptr : &*found;
}

ProbeReport probePinnedRomSet(const PinnedRomSetSpec& definition,
                              const std::span<const RomImageView> images) {
  ProbeReport report;
  report.backendId = definition.nativeBackendId;
  report.modelId = definition.modelId;
  report.displayName = definition.displayName;

  const auto state = match(definition, images);
  for (std::size_t expectedIndex = 0; expectedIndex < definition.artifacts.size();
       ++expectedIndex) {
    const auto inputIndex = state.definitionToInput[expectedIndex];
    if (inputIndex < images.size()) {
      auto recognized = state.fingerprints[inputIndex];
      recognized.logicalName = definition.artifacts[expectedIndex].logicalName;
      recognized.evidence = definition.artifacts[expectedIndex].evidence;
      report.recognized.push_back(std::move(recognized));
    } else {
      const auto& expected = definition.artifacts[expectedIndex];
      report.missing.push_back({
          expected.role,
          std::string{expected.logicalName} + " (" + std::to_string(expected.size) +
              " bytes; SHA-256 " + expected.sha256.hex() + ")"});
    }
  }

  report.confidence = report.missing.empty()
                          ? MatchConfidence::exact
                          : (report.recognized.empty() ? MatchConfidence::none
                                                       : MatchConfidence::structural);
  const auto unusedCount = static_cast<std::size_t>(
      std::ranges::count(state.used, false));
  if (unusedCount != 0U) {
    report.caveats.push_back(std::to_string(unusedCount) +
                             " supplied image(s) did not belong to this pinned set.");
  }
  report.caveats.push_back(
      "Native handoff status: " + std::string{toString(definition.handoffStatus)} +
      "; see " + std::string{definition.mappingEvidenceReference} + ".");
  return report;
}

RomSetPreparationResult preparePinnedRomSet(
    const PinnedRomSetSpec& definition,
    const std::span<const RomImageView> images) {
  RomSetPreparationResult result;
  result.probe = probePinnedRomSet(definition, images);
  if (!result.probe.complete() || result.probe.confidence != MatchConfidence::exact) {
    result.error = "The exact complete pinned ROM set is required for " +
                   std::string{definition.modelId};
    return result;
  }

  const auto state = match(definition, images);
  std::vector<PreparedRomImage> prepared;
  prepared.reserve(definition.artifacts.size());
  for (std::size_t expectedIndex = 0; expectedIndex < definition.artifacts.size();
       ++expectedIndex) {
    const auto& expected = definition.artifacts[expectedIndex];
    const auto inputIndex = state.definitionToInput[expectedIndex];
    const auto& input = images[inputIndex];
    RomFingerprint value = state.fingerprints[inputIndex];
    value.logicalName = expected.logicalName;
    value.evidence = expected.evidence;
    prepared.push_back({std::move(value),
                        std::vector<std::byte>{input.bytes.begin(), input.bytes.end()}});
  }
  result.model = std::unique_ptr<PreparedRomSet>(
      new PreparedRomSet(definition, std::move(prepared)));
  return result;
}

const char* toString(const NativeRomHandoffStatus status) noexcept {
  switch (status) {
    case NativeRomHandoffStatus::identityOnly: return "identity-only";
    case NativeRomHandoffStatus::controlMapped: return "control-mapped";
    case NativeRomHandoffStatus::renderableSubset: return "renderable-subset";
  }
  return "identity-only";
}

} // namespace gehenna::adel
