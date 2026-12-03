#pragma once

#include "gehenna/adel/render.h"
#include "gehenna/adel/types.h"

#include <memory>
#include <span>
#include <string>

namespace gehenna::adel {

class PreparedModel {
public:
  virtual ~PreparedModel() = default;
  [[nodiscard]] virtual const BackendDescriptor& backend() const noexcept = 0;
  [[nodiscard]] virtual std::string_view modelId() const noexcept = 0;
  [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
  [[nodiscard]] virtual std::span<const RomFingerprint> fingerprints() const noexcept = 0;
};

struct PreparationResult {
  std::unique_ptr<PreparedModel> model;
  ProbeReport probe;
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return model != nullptr;
  }
};

struct InstanceResult {
  std::unique_ptr<EngineInstance> instance;
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return instance != nullptr;
  }
};

class Backend {
public:
  virtual ~Backend() = default;
  [[nodiscard]] virtual const BackendDescriptor& descriptor() const noexcept = 0;
  [[nodiscard]] virtual ProbeReport probe(std::span<const RomImageView> images) const = 0;
  [[nodiscard]] virtual PreparationResult prepare(std::span<const RomImageView> images) const = 0;
  [[nodiscard]] virtual InstanceResult createInstance(
      const PreparedModel& model,
      double sampleRate,
      std::uint32_t maximumBlockSize) const = 0;
};

} // namespace gehenna::adel
