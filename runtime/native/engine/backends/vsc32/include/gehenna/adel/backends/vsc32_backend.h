#pragma once

#include "gehenna/adel/backend.h"
#include "gehenna/adel/backends/vsc32_waveset.h"

#include <memory>

namespace gehenna::adel::backends {

/**
 * Native ADEL backend for the Roland Virtual Sound Canvas 3.2 software
 * family. It prepares caller-supplied WaveSet containers and their
 * bounds-checked topology off the audio thread, then renders a deterministic
 * clean-room dry PCM subset from immutable memory. Prepared coordinates include
 * the owner-help bank/program map and typed partial-zone joins. The runtime is
 * a static native implementation: it never loads or depends on a VSC DLL.
 */
[[nodiscard]] std::unique_ptr<Backend> createVsc32Backend();

/** Create a VSC32 backend with explicit caller-supplied preparation inputs.
 * The options are consumed synchronously by prepare(); the backend does not
 * retain their span after preparation. */
[[nodiscard]] std::unique_ptr<Backend> createVsc32Backend(
    Vsc32PreparationOptions options);

} // namespace gehenna::adel::backends
