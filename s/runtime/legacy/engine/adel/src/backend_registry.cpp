#include "gehenna/adel/backend_registry.h"

#include <algorithm>

namespace gehenna::adel {

bool BackendRegistry::registerBackend(const BackendFactory factory) {
  if (factory == nullptr) return false;
  auto backend = factory();
  if (backend == nullptr || backend->descriptor().id.empty()) return false;
  if (std::ranges::any_of(descriptors_, [&](const auto& descriptor) {
        return descriptor.id == backend->descriptor().id;
      }))
    return false;

  factories_.push_back(factory);
  descriptors_.push_back(backend->descriptor());
  return true;
}

std::unique_ptr<Backend> BackendRegistry::create(const std::string_view backendId) const {
  for (std::size_t index = 0; index < descriptors_.size(); ++index) {
    if (descriptors_[index].id == backendId) return factories_[index]();
  }
  return nullptr;
}

} // namespace gehenna::adel
