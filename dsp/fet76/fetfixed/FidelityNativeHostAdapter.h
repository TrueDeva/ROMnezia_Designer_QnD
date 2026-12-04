// SPDX-License-Identifier: MIT
#pragma once
#include "FidelityCompressor.h"
#include "NativeControlQueueAdapter.h"
namespace fetfixed {
using FidelityNativeHostAdapter=BasicNativeControlQueueAdapter<FidelityCompressor>;
static_assert(std::is_trivially_copyable_v<FidelityNativeHostAdapter>);
}
