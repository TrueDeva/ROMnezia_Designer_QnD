#pragma once

#include "gehenna/adel/types.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gehenna::adel {

enum class NativeRomHandoffStatus {
  identityOnly,
  controlMapped,
  renderableSubset,
};

enum class NativeMappingFeature : std::uint32_t {
  midiByteIngress = 1U << 0U,
  rolandSysExEnvelope = 1U << 1U,
  rolandDt1Dispatch = 1U << 2U,
  controlRomTables = 1U << 3U,
  waveformDecode = 1U << 4U,
  voiceControlFlow = 1U << 5U,
  nativeDspFlow = 1U << 6U,
  renderableSubset = 1U << 7U,
};

using NativeMappingFeatureMask = std::uint32_t;

[[nodiscard]] constexpr bool hasNativeMappingFeature(
    const NativeMappingFeatureMask features,
    const NativeMappingFeature feature) noexcept {
  return (features & static_cast<NativeMappingFeatureMask>(feature)) != 0U;
}

struct PinnedRomArtifactSpec {
  std::string_view logicalName;
  RomRole role{RomRole::unknown};
  std::uint64_t size{};
  Sha256Digest sha256{};
  EvidenceClass evidence{EvidenceClass::nativeDevice};
};

struct PinnedRomSetSpec {
  std::string_view modelId;
  std::string_view displayName;
  std::string_view nativeBackendId;
  std::string_view manifestReference;
  std::string_view mappingEvidenceReference;
  NativeRomHandoffStatus handoffStatus{NativeRomHandoffStatus::identityOnly};
  NativeMappingFeatureMask mappingFeatures{};
  std::span<const PinnedRomArtifactSpec> artifacts;
};

struct PreparedRomImage {
  RomFingerprint fingerprint;
  std::vector<std::byte> bytes;
};

struct RomSetPreparationResult;

// Immutable owner-ROM material prepared on the control thread. Device decoders
// consume this ADEL-owned object instead of retaining caller views or reaching
// into an emulator-specific ROM API.
class PreparedRomSet final {
public:
  [[nodiscard]] const PinnedRomSetSpec& definition() const noexcept {
    return *definition_;
  }
  [[nodiscard]] std::span<const PreparedRomImage> images() const noexcept {
    return images_;
  }
  [[nodiscard]] std::span<const RomFingerprint> fingerprints() const noexcept {
    return fingerprints_;
  }
  [[nodiscard]] const PreparedRomImage* find(std::string_view logicalName) const noexcept;

private:
  PreparedRomSet(const PinnedRomSetSpec& definition,
                 std::vector<PreparedRomImage> images);
  friend RomSetPreparationResult preparePinnedRomSet(
      const PinnedRomSetSpec& definition,
      std::span<const RomImageView> images);

  const PinnedRomSetSpec* definition_{};
  std::vector<PreparedRomImage> images_;
  std::vector<RomFingerprint> fingerprints_;
};

struct RomSetPreparationResult {
  std::unique_ptr<PreparedRomSet> model;
  ProbeReport probe;
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return model != nullptr;
  }
};

[[nodiscard]] std::span<const PinnedRomSetSpec> pinnedRomSets() noexcept;
[[nodiscard]] const PinnedRomSetSpec* findPinnedRomSet(std::string_view modelId) noexcept;
[[nodiscard]] ProbeReport probePinnedRomSet(
    const PinnedRomSetSpec& definition,
    std::span<const RomImageView> images);
[[nodiscard]] RomSetPreparationResult preparePinnedRomSet(
    const PinnedRomSetSpec& definition,
    std::span<const RomImageView> images);
[[nodiscard]] const char* toString(NativeRomHandoffStatus status) noexcept;

} // namespace gehenna::adel
