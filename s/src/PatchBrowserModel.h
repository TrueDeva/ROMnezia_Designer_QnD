#pragma once
#include "BackendLibrary.h"
#include <string_view>

namespace qnd {

// Public labels never replace the catalog values used for playback and recall.
std::string patchDisplayName(const Patch&);
std::string patchBankDisplayName(const Patch&);
std::string patchBankDetailDisplayName(const Patch&);

// Presentation only. This model never resolves an engine, edits a patch, or
// substitutes an identity in a program. Construct/query on the UI/control thread.
class PatchBrowserModel {
public:
    explicit PatchBrowserModel(const std::vector<Patch>& patches);

    std::vector<std::string> bankNames() const;
    std::vector<std::string> familyNames(std::string_view bank = {}) const;
    std::vector<int> visiblePatchIndices(std::string_view bank, std::string_view family,
                                         std::string_view query, bool allAddresses) const;
    int canonicalIndexForExact(int exactIndex) const noexcept;
    std::string bankForExact(int exactIndex) const;
    std::string bankDisplayNameForExact(int exactIndex) const;
    std::string displayName(int index, bool allAddresses) const;
    std::string provenance(int index, bool allAddresses) const;
    std::string tooltip(int index, bool allAddresses, int selectedExact = -1) const;
    std::size_t aliasCountForExact(int exactIndex) const noexcept;
    const std::vector<int>& aliasesForExact(int exactIndex) const noexcept;
    const char* groupingRuleForExact(int exactIndex) const noexcept;

private:
    std::vector<Patch> patches_;
    std::vector<int> canonical_;
    std::vector<std::vector<int>> aliases_;
    std::vector<std::string> banks_, search_;
    std::vector<unsigned char> rules_;
    bool valid(int index) const noexcept;
};

} // namespace qnd
