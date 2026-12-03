#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace qnd_vsc32_native::adel::backends {

// Matches the native D4E10 sample address and Q15 fraction. Generated samples
// are already finite float PCM. The existing signed-byte reader remains separate.
inline float sampleAtFloat(std::span<const float> pcm, std::uint32_t sampleLength,
                           std::uint16_t loopLength, std::uint8_t loopMode,
                           std::uint64_t phaseQ15) noexcept
{
    if (sampleLength == 0 || sampleLength > pcm.size() || (loopMode == 0 && loopLength > sampleLength))
        return 0.0f;

    const auto last = static_cast<std::size_t>(sampleLength - 1);
    const auto phase = std::min(phaseQ15, std::uint64_t(last) << 15);
    const auto lower = static_cast<std::size_t>(phase >> 15);
    const auto fraction = phase & 0x7fffU;
    // The native reader clamps the phase at the last frame, so a last-frame
    // lookup has zero fraction, including the forward-loop guard.
    if (fraction == 0)
        return pcm[lower];

    const double first = pcm[lower];
    const double next = pcm[lower + 1];
    return static_cast<float>(first + (next - first) * (double(fraction) / 32768.0));
}

} // namespace qnd_vsc32_native::adel::backends

