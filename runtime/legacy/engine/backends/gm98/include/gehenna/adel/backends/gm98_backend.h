#pragma once

#include "gehenna/adel/backend.h"

#include <memory>

namespace gehenna::adel::backends {

/** Exact Win98 GM16.DLS dry realtime-alpha renderer. */
[[nodiscard]] std::unique_ptr<Backend> createGm98Backend();

} // namespace gehenna::adel::backends
