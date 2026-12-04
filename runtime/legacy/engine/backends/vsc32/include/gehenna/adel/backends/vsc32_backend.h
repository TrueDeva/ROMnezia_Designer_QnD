#pragma once

#include "gehenna/adel/backend.h"
#include "gehenna/adel/backends/vsc32_feature_contracts.h"
#include "gehenna/adel/backends/vsc32_manual_contract.h"

#include <memory>

namespace gehenna::adel::backends {

/**
 * Evidence/onboarding backend for the Roland Virtual Sound Canvas 3.2
 * software family. Probe identifies owner-supplied WaveSet containers;
 * preparation may decode them into an immutable in-memory model, while the
 * realtime instance consumes only that prepared model and never performs
 * owner-media I/O or parsing on the audio thread.
 */
[[nodiscard]] std::unique_ptr<Backend> createVsc32Backend();

} // namespace gehenna::adel::backends
