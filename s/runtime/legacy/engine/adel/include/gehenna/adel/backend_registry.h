#pragma once

#include "gehenna/adel/backend.h"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace gehenna::adel {

using BackendFactory = std::unique_ptr<Backend> (*)();

// The registry is a control-plane object. It owns only stable descriptors and
// factories; ROM bytes and prepared models remain owned by the caller/backend.
// Register all factories before publishing a model to an audio thread.
class BackendRegistry final {
public:
  [[nodiscard]] bool registerBackend(BackendFactory factory);
  [[nodiscard]] std::unique_ptr<Backend> create(std::string_view backendId) const;
  [[nodiscard]] std::span<const BackendDescriptor> descriptors() const noexcept {
    return descriptors_;
  }

private:
  std::vector<BackendFactory> factories_;
  std::vector<BackendDescriptor> descriptors_;
};

} // namespace gehenna::adel
