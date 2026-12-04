#pragma once

#include "gehenna/adel/types.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gehenna::adel {

enum class RackProfileClass {
  deviceNative,
  compatibilityProjection,
  softwareInstrument,
  windowsGeneralMidi,
};

enum class RackProfileReadiness {
  catalogued,
  ownerMediaInspectable,
  offlineRenderable,
  realtime,
};

enum class RackExperience : std::uint8_t {
  player = 1U << 0U,
  playback = 1U << 1U,
};

using RackExperienceMask = std::uint8_t;

[[nodiscard]] constexpr RackExperienceMask
rackExperiences(const RackExperience first) noexcept {
  return static_cast<RackExperienceMask>(first);
}

[[nodiscard]] constexpr RackExperienceMask
rackExperiences(const RackExperience first, const RackExperience second) noexcept {
  return static_cast<RackExperienceMask>(first) |
         static_cast<RackExperienceMask>(second);
}

struct RackProfileDescriptor {
  std::string id;
  std::string displayName;
  std::string backendId;
  std::string modelId;
  RackProfileClass profileClass{RackProfileClass::deviceNative};
  RackProfileReadiness readiness{RackProfileReadiness::catalogued};
  RackExperienceMask experiences{};
  bool ownerMediaRequired{};
  EvidenceClass evidenceClass{EvidenceClass::inference};
  std::string evidenceReference;
  std::string status;
};

[[nodiscard]] constexpr bool supportsExperience(
    const RackProfileDescriptor& profile,
    const RackExperience experience) noexcept {
  return (profile.experiences & static_cast<RackExperienceMask>(experience)) != 0U;
}

[[nodiscard]] const char* toString(RackProfileClass profileClass) noexcept;
[[nodiscard]] const char* toString(RackProfileReadiness readiness) noexcept;

// Control-plane registry shared by Player and Playback. Registration copies
// descriptors and is complete before any profile is published to an audio
// thread. An input batch is rejected atomically when it contains an invalid or
// duplicate stable ID.
class RackProfileRegistry final {
public:
  [[nodiscard]] bool registerProfiles(std::span<const RackProfileDescriptor> profiles);
  [[nodiscard]] const RackProfileDescriptor* find(std::string_view profileId) const noexcept;
  [[nodiscard]] std::span<const RackProfileDescriptor> profiles() const noexcept {
    return profiles_;
  }

private:
  std::vector<RackProfileDescriptor> profiles_;
};

} // namespace gehenna::adel
