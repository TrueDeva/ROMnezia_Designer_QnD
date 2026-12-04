#pragma once

#include "gehenna/adel/backend.h"
#include "gehenna/adel/rack_profile.h"

#include <memory>
#include <span>

namespace gehenna::adel::backends {

[[nodiscard]] std::unique_ptr<Backend> createSc88Backend();

/** Native hardware profile backed by exact owner ROM recognition. */
[[nodiscard]] std::span<const RackProfileDescriptor> sc88RackProfiles() noexcept;

} // namespace gehenna::adel::backends
