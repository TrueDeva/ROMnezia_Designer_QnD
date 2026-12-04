#include "gehenna/adel/native_rom_backend.h"

#include "gehenna/adel/native_rom.h"

#include <array>
#include <utility>

namespace gehenna::adel {
namespace {

class NativeEvidenceModel final : public PreparedModel {
public:
  NativeEvidenceModel(BackendDescriptor descriptor,
                      std::unique_ptr<PreparedRomSet> roms)
      : descriptor_(std::move(descriptor)), roms_(std::move(roms)) {}

  const BackendDescriptor& backend() const noexcept override { return descriptor_; }
  std::string_view modelId() const noexcept override {
    return roms_->definition().modelId;
  }
  std::string_view displayName() const noexcept override {
    return roms_->definition().displayName;
  }
  std::span<const RomFingerprint> fingerprints() const noexcept override {
    return roms_->fingerprints();
  }

private:
  BackendDescriptor descriptor_;
  std::unique_ptr<PreparedRomSet> roms_;
};

class NativePinnedBackend final : public Backend {
public:
  NativePinnedBackend(BackendDescriptor descriptor,
                      std::span<const std::string_view> modelIds)
      : descriptor_(std::move(descriptor)), modelIds_(modelIds.begin(), modelIds.end()) {}

  const BackendDescriptor& descriptor() const noexcept override { return descriptor_; }

  ProbeReport probe(const std::span<const RomImageView> images) const override {
    ProbeReport best;
    for (const auto modelId : modelIds_) {
      const auto* definition = findPinnedRomSet(modelId);
      if (definition == nullptr) continue;
      auto candidate = probePinnedRomSet(*definition, images);
      candidate.backendId = descriptor_.id;
      if (candidate.complete()) return candidate;
      if (candidate.recognized.size() > best.recognized.size()) best = std::move(candidate);
    }
    if (best.backendId.empty()) {
      best.backendId = descriptor_.id;
      best.displayName = descriptor_.displayName;
    }
    return best;
  }

  PreparationResult prepare(const std::span<const RomImageView> images) const override {
    PreparationResult result;
    result.probe = probe(images);
    if (!result.probe.complete()) {
      result.error = "No complete exact pinned ROM set matched the native backend";
      return result;
    }
    const auto* definition = findPinnedRomSet(result.probe.modelId);
    if (definition == nullptr) {
      result.error = "Matched ROM model is absent from the ADEL catalog";
      return result;
    }
    auto prepared = preparePinnedRomSet(*definition, images);
    if (!prepared) {
      result.error = std::move(prepared.error);
      return result;
    }
    result.model = std::make_unique<NativeEvidenceModel>(
        descriptor_, std::move(prepared.model));
    return result;
  }

  InstanceResult createInstance(const PreparedModel& model, double,
                                std::uint32_t) const override {
    if (model.backend().id != descriptor_.id)
      return {nullptr, "Prepared model belongs to another backend"};
    return {nullptr,
            "The pinned ROM set is connected natively, but its clean-room "
            "voice/DSP handoff is not yet evidence-complete"};
  }

private:
  BackendDescriptor descriptor_;
  std::vector<std::string_view> modelIds_;
};

} // namespace

std::unique_ptr<Backend> createNativeSc55Backend() {
  BackendDescriptor descriptor;
  descriptor.id = "gehenna.roland.sc55";
  descriptor.displayName = "ADEL native SC-55 ROM connection";
  descriptor.implementationVersion = "adel-native-rom-v1";
  descriptor.capabilities = {
      true, true, false, false, false, RealtimeClass::unavailable,
      {"gehenna.roland.gs-midi1", "gehenna.ghidra.h8500",
       "gehenna.native-rom.control-mapped"}};
  static constexpr std::array models{std::string_view{"roland.sc55.v1.21"}};
  return std::make_unique<NativePinnedBackend>(std::move(descriptor), models);
}

std::unique_ptr<Backend> createNativeLaBackend() {
  BackendDescriptor descriptor;
  descriptor.id = "gehenna.roland.la";
  descriptor.displayName = "ADEL native Roland LA ROM connection";
  descriptor.implementationVersion = "adel-native-rom-v1";
  descriptor.capabilities = {
      false, false, false, false, false, RealtimeClass::unavailable,
      {"gehenna.roland.la", "gehenna.native-rom.identity-only"}};
  static constexpr std::array models{
      std::string_view{"roland.mt32.old.v1.07"},
      std::string_view{"roland.cm32l.v1.02"}};
  return std::make_unique<NativePinnedBackend>(std::move(descriptor), models);
}

} // namespace gehenna::adel
