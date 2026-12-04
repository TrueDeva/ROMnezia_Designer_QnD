#include "gehenna/adel/rack_profile.h"

#include <algorithm>
#include <unordered_set>

namespace gehenna::adel {

const char* toString(const RackProfileClass profileClass) noexcept {
  switch (profileClass) {
    case RackProfileClass::deviceNative: return "device-native";
    case RackProfileClass::compatibilityProjection: return "compatibility-projection";
    case RackProfileClass::softwareInstrument: return "software-instrument";
    case RackProfileClass::windowsGeneralMidi: return "windows-general-midi";
  }
  return "unknown";
}

const char* toString(const RackProfileReadiness readiness) noexcept {
  switch (readiness) {
    case RackProfileReadiness::catalogued: return "catalogued";
    case RackProfileReadiness::ownerMediaInspectable: return "owner-media-inspectable";
    case RackProfileReadiness::offlineRenderable: return "offline-renderable";
    case RackProfileReadiness::realtime: return "realtime";
  }
  return "unknown";
}

bool RackProfileRegistry::registerProfiles(
    const std::span<const RackProfileDescriptor> profiles) {
  std::unordered_set<std::string_view> incomingIds;
  for (const auto& profile : profiles) {
    if (profile.id.empty() || profile.displayName.empty() || profile.backendId.empty() ||
        profile.modelId.empty() || profile.experiences == 0U ||
        !incomingIds.insert(profile.id).second || find(profile.id) != nullptr)
      return false;
  }

  profiles_.insert(profiles_.end(), profiles.begin(), profiles.end());
  return true;
}

const RackProfileDescriptor* RackProfileRegistry::find(
    const std::string_view profileId) const noexcept {
  const auto profile = std::ranges::find_if(profiles_, [&](const auto& candidate) {
    return candidate.id == profileId;
  });
  return profile == profiles_.end() ? nullptr : &*profile;
}

} // namespace gehenna::adel
