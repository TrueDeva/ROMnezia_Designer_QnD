#pragma once

#include "gehenna/adel/backend.h"

#include <memory>

namespace gehenna::adel {

// Native control-plane connections for the pinned hardware ROM sets. These
// factories do not claim audio until a device-specific renderer is backed by
// a promoted clean-room evidence contract.
[[nodiscard]] std::unique_ptr<Backend> createNativeSc55Backend();
[[nodiscard]] std::unique_ptr<Backend> createNativeLaBackend();

} // namespace gehenna::adel
