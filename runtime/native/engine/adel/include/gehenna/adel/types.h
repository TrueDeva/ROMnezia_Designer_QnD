#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gehenna::adel {

using BackendId = std::string;
using ModelId = std::string;
using StateId = std::string;

enum class RomRole {
  unknown,
  control,
  cpu,
  wave,
  firmware,
};

enum class EvidenceClass {
  nativeDevice,
  softwareReference,
  reconstructed,
  independentTool,
  testimony,
  conversion,
  inference,
};

enum class MatchConfidence {
  none,
  structural,
  exact,
};

enum class RealtimeClass {
  safe,
  offlineOnly,
  unavailable,
};

struct Sha256Digest {
  std::array<std::uint8_t, 32> bytes{};

  [[nodiscard]] std::string hex() const;
  [[nodiscard]] static Sha256Digest fromHex(std::string_view value);
  friend bool operator==(const Sha256Digest&, const Sha256Digest&) = default;
};

struct RomImageView {
  std::string_view logicalName;
  RomRole role{RomRole::unknown};
  std::span<const std::byte> bytes;
  EvidenceClass evidence{EvidenceClass::inference};
};

struct RomFingerprint {
  std::string logicalName;
  RomRole role{RomRole::unknown};
  std::uint64_t size{};
  Sha256Digest sha256{};
  EvidenceClass evidence{EvidenceClass::inference};
};

struct MissingArtifact {
  RomRole role{RomRole::unknown};
  std::string description;
};

struct BackendCapabilities {
  bool midi1{};
  bool sysex{};
  bool audioRendering{};
  bool deterministicRendering{};
  bool stateSerialization{};
  RealtimeClass realtime{RealtimeClass::unavailable};
  std::vector<std::string> extensions;
};

struct BackendDescriptor {
  BackendId id;
  std::string displayName;
  std::string implementationVersion;
  BackendCapabilities capabilities;
};

struct ProbeReport {
  BackendId backendId;
  ModelId modelId;
  std::string displayName;
  MatchConfidence confidence{MatchConfidence::none};
  std::vector<RomFingerprint> recognized;
  std::vector<MissingArtifact> missing;
  std::vector<std::string> caveats;

  [[nodiscard]] bool complete() const noexcept {
    return confidence != MatchConfidence::none && missing.empty();
  }
};

[[nodiscard]] Sha256Digest sha256(std::span<const std::byte> data) noexcept;
[[nodiscard]] RomFingerprint fingerprint(const RomImageView& image);
[[nodiscard]] const char* toString(RomRole role) noexcept;
[[nodiscard]] const char* toString(MatchConfidence confidence) noexcept;
[[nodiscard]] const char* toString(RealtimeClass realtime) noexcept;

} // namespace gehenna::adel
