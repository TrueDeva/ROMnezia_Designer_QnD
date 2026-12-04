#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>

namespace qnd::test {
inline auto designerRoster() {
    std::array names{
        "'96 Raider", "Digital Muezzin", "Distressed Kittens", "Dogeza", "Frog Jutsu",
        "Gorky Oboe", "Green-Coded Memories", "Harp2Fanfare", "In the beginning...",
        "Jericho LeadPad", "Lagging GTR", "Lo-Fi Strings", "Los Angeles, the next day",
        "Passport please...", "Quiet Choir", "Space Voice LR V1", "Space Voice LR V2",
        "The Mohawk", "The \"Standard\" Drumkit", "The \"Standard\" Piano", "Unfinished Fantasy"
    };
    std::sort(names.begin(), names.end(), [](const char* a, const char* b) {
        return juce::String(a).compareNatural(b) < 0;
    });
    return names;
}
}
