#pragma once

#include <qnd_vsc32_native/adel/backend.h>
#include <qnd_vsc32_native/adel/backends/vsc32_waveset.h>

#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace qnd::vsc32 {

inline constexpr std::string_view controlMapSha256 =
    "cded5ff03e9bd915d404bece02a3ec088acea3c4505e7dd05ba14bdcd13551f6";
inline constexpr std::string_view controlPayloadSha256 =
    "36df25241d8c90bc7fdde5f1b09c8f40568e6f83f09af96eadd5ccff14dd17c1";

inline constexpr std::string_view fullControlMapSha256 =
    "28f00f47d8ff1ad22bc81911a12165a9fd24f09d58e15632acfadf0b055a06c9";
inline constexpr std::string_view fullControlPayloadSha256 =
    "3a30d1b871b7487e8e5acacb486834bdcb70210e32c75dc33e6d9d57a90f4441";
inline constexpr std::size_t maxFullControlBytes = 2U * 1024U * 1024U;

// Uses the native model prepared from the four exact owner inputs. Throws if
// the model cannot be projected into this fixed six-patch layout.
[[nodiscard]] std::vector<std::byte> encodeVsc32Controls(
    const qnd_vsc32_native::adel::PreparedModel& model);

// The caller verifies the complete capsule against its independent trusted
// digest before decoding. No original or generated wave payload is included.
[[nodiscard]] std::optional<std::vector<qnd_vsc32_native::adel::backends::Vsc32PreparedBank>>
decodeVsc32Controls(std::span<const std::byte> bytes);

// V2 keeps native record indices, literal variation selects, and drum
// controls. The capsule contains neither source nor fitted waveforms.
[[nodiscard]] std::vector<std::byte> encodeVsc32FullControls(
    const qnd_vsc32_native::adel::PreparedModel& model);

[[nodiscard]] std::optional<std::vector<qnd_vsc32_native::adel::backends::Vsc32PreparedBank>>
decodeVsc32FullControls(std::span<const std::byte> bytes);

} // namespace qnd::vsc32

