#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cstdint>
#include <vector>

namespace qnd::presets {
enum class Bank { roadside, factory, user, designer };
inline constexpr Bank defaultBank = Bank::designer;
inline constexpr std::array bankOrder {Bank::designer, Bank::roadside, Bank::user};
// Factory remains a valid saved-session value for the combined Designer bank.
inline constexpr Bank canonicalBank(Bank bank) noexcept
{
    return bank == Bank::factory ? Bank::designer : bank;
}
// Append actions only. These positions are used in session state.
enum class MidiAction { previous, next, browseBank, selectBank, browsePreset, loadPreset, count };
enum class LoadResult { loaded, empty, unavailable, invalid };

struct BrowserRow {
    juce::String id, name, playingNote;
};
struct BrowserView {
    Bank bank = defaultBank, activeBank = defaultBank;
    juce::String activeId;
    int highlighted = -1;
    uint64_t revision = 0, midiBrowseRevision = 0;
    std::vector<BrowserRow> rows;
};
} // namespace qnd::presets
