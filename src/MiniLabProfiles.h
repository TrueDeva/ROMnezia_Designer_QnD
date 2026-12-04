#pragma once

#include "MidiControlBinding.h"
#include <array>

namespace qnd::midi {

enum class ControllerProfile { off, miniLabMkII, miniLab3 };

// MkII uses Analog Lab Memory 1. MiniLab 3 uses the Arturia program.
// Physical CC evidence is pinned in docs/minilab-controller-evidence-20261121.md.
// This table covers absolute editing controls. Preset navigation is learned separately.
constexpr int defaultControllerCC(ControllerProfile profile, LayerControl control) noexcept
{
    if (profile != ControllerProfile::miniLabMkII && profile != ControllerProfile::miniLab3)
        return -1;

    const bool mkII = profile == ControllerProfile::miniLabMkII;
    switch (control) {
        case LayerControl::cutoff:     return 74;
        case LayerControl::resonance:  return 71;
        case LayerControl::tone:       return 76;
        case LayerControl::drive:      return 77;
        case LayerControl::geometry:   return 93;
        case LayerControl::echo:       return 18;
        case LayerControl::warbler:    return 19;
        case LayerControl::octaver:    return 16;
        case LayerControl::gain:       return mkII ? 17 : 82;
        case LayerControl::tvaAttack:  return mkII ? 73 : 83;
        case LayerControl::tvaDecay:   return mkII ? 75 : 85;
        case LayerControl::tvaRelease: return mkII ? 72 : 17;
        case LayerControl::pan:        return mkII ? 91 : -1;
        case LayerControl::tune:       return mkII ? 79 : -1;
        default:                       return -1;
    }
}

namespace detail {

constexpr bool uniqueEditingCCs(ControllerProfile profile) noexcept
{
    std::array<bool, 128> seen {};
    for (int index = 0; index < static_cast<int>(LayerControl::count); ++index) {
        const int cc = defaultControllerCC(profile, static_cast<LayerControl>(index));
        if (cc == -1)
            continue;
        if (cc < 0 || cc > 127 || seen[static_cast<unsigned>(cc)])
            return false;
        seen[static_cast<unsigned>(cc)] = true;
    }
    return true;
}

} // namespace detail

static_assert(detail::uniqueEditingCCs(ControllerProfile::miniLabMkII));
static_assert(detail::uniqueEditingCCs(ControllerProfile::miniLab3));

} // namespace qnd::midi
