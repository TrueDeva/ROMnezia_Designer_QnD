#pragma once

#include "BackendLibrary.h"
#include "PresetNavigation.h"
#include "PresetNotes.h"
#include <QndProgramBankData.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>

namespace qnd::presets {
struct Preset {
    juce::String id, name;
    std::unique_ptr<juce::XmlElement> program;
};

inline constexpr int programLimit = 4 * 1024 * 1024;

inline bool isDesignerProgram(const juce::String& id)
{
    return id.startsWith("legacy-") || id.startsWith("designer-");
}

inline juce::File documents()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

inline juce::File userProgramFolder(const juce::File& documentsFolder = documents())
{
    return documentsFolder.getChildFile(juce::String::fromUTF8("ROMn\xc3\xa9zia")).getChildFile("Programs");
}

inline bool isManagedUserProgramFolder(const juce::File& folder, const juce::File& docs = documents())
{
    const auto root = userProgramFolder(docs);
    if (folder != root && !folder.isAChildOf(root)) return false;
    if (root.getParentDirectory().isSymbolicLink()) return false;
    for (auto current = folder; ; current = current.getParentDirectory()) {
        if (current.isSymbolicLink()) return false;
        if (current == root) return true;
    }
}

inline std::vector<juce::File> userProgramFolders(const juce::File& docs = documents())
{
    const auto root = userProgramFolder(docs);
    std::vector<juce::File> folders {root};
    if (!isManagedUserProgramFolder(root, docs)) return folders;
    for (const auto& folder : root.findChildFiles(juce::File::findDirectories | juce::File::ignoreHiddenFiles,
                                                  true, "*", juce::File::FollowSymlinks::no))
        if (isManagedUserProgramFolder(folder, docs)) folders.push_back(folder);
    std::sort(folders.begin() + 1, folders.end(), [&root](const auto& lhs, const auto& rhs) {
        const auto order = lhs.getRelativePathFrom(root).compareNatural(rhs.getRelativePathFrom(root));
        return order != 0 ? order < 0 : lhs < rhs;
    });
    return folders;
}

juce::Result createUserProgramFolder(const juce::File& parent, const juce::String& folderName,
                                     const juce::File& docs = documents());
juce::Result copyUserProgramToFolder(const juce::File& source, const juce::File& destinationFolder,
                                    const juce::File& docs = documents());

inline bool resolves(const juce::XmlElement& program, const std::vector<Patch>& patches)
{
    if (!program.hasTagName("QNDProgram") || program.getStringAttribute("name").trim().isEmpty())
        return false;
    for (auto* layer : program.getChildIterator()) {
        if (!layer->hasTagName("Layer")) continue;
        const auto patchId = layer->getStringAttribute("patchId").toStdString();
        if (patchId.empty()) continue;
        if (std::none_of(patches.begin(), patches.end(), [&patchId](const auto& patch) {
                return patch.id == patchId && patch.available;
            }))
            return false;
    }
    return true;
}

inline juce::MemoryBlock readProgram(const juce::File& file)
{
    juce::MemoryBlock bytes;
    if (file.existsAsFile() && file.getSize() <= programLimit) {
        if (auto stream = file.createInputStream())
            stream->readIntoMemoryBlock(bytes, programLimit + 1);
    }
    if (bytes.getSize() > programLimit) bytes.reset();
    return bytes;
}

inline std::unique_ptr<juce::XmlElement> parse(const juce::MemoryBlock& bytes)
{
    if (bytes.getSize() == 0) return {};
    return juce::XmlDocument::parse(juce::String::createStringFromData(bytes.getData(), (int)bytes.getSize()));
}

inline juce::String fileDigest(const juce::MemoryBlock& bytes)
{
    return bytes.isEmpty() ? juce::String{} : juce::SHA256(bytes).toHexString();
}

inline std::vector<Preset> embeddedPrograms(Bank bank, const std::vector<Patch>& patches)
{
    if (bank == Bank::user) return {};
    std::vector<Preset> result;
    for (int i = 0; i < QndProgramBankData::namedResourceListSize; ++i) {
        const auto* resource = QndProgramBankData::namedResourceList[i];
        const juce::String fileName(QndProgramBankData::getNamedResourceOriginalFilename(resource));
        if (fileName.startsWith("roadside-bureau-") != (bank == Bank::roadside)) continue;
        int size = 0;
        const auto* data = QndProgramBankData::getNamedResource(resource, size);
        if (data == nullptr || size <= 0) continue;
        auto xml = juce::XmlDocument::parse(juce::String::fromUTF8(data, size));
        if (xml == nullptr || !resolves(*xml, patches)) continue;
        const auto name = xml->getStringAttribute("name");
        result.push_back({fileName, name, std::move(xml)});
    }
    if (bank == Bank::roadside && result.size() != 10) return {};
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.name.compareNatural(rhs.name) < 0;
    });
    return result;
}

inline std::vector<Preset> userPrograms(const std::vector<Patch>& patches, const juce::Array<juce::File>& chosen,
                                        const juce::File& folder = documents())
{
    auto files = folder.findChildFiles(juce::File::findFiles, false, "*.qndprogram");
    const auto root = userProgramFolder(folder);
    if (isManagedUserProgramFolder(root, folder))
        for (const auto& file : root.findChildFiles(juce::File::findFiles | juce::File::ignoreHiddenFiles, true,
                                                   "*.qndprogram", juce::File::FollowSymlinks::no))
            if (!file.isSymbolicLink()) files.addIfNotAlreadyThere(file);
    for (const auto& file : chosen) files.addIfNotAlreadyThere(file);
    std::vector<Preset> result;
    for (const auto& file : files) {
        auto xml = parse(readProgram(file));
        if (xml == nullptr || !resolves(*xml, patches)) continue;
        const auto name = xml->getStringAttribute("name");
        result.push_back({file.getFullPathName(), name, std::move(xml)});
    }
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        const auto names = lhs.name.compareNatural(rhs.name);
        return names == 0 ? lhs.id < rhs.id : names < 0;
    });
    return result;
}

#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
inline juce::File designerPresetExclusionFile()
{
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile)
        .getSiblingFile("designer-preset-exclusions.txt");
}

inline juce::StringArray designerPresetExclusions(const juce::File& file)
{
    juce::StringArray ids;
    ids.addLines(file.loadFileAsString());
    ids.trim();
    ids.removeEmptyStrings();
    return ids;
}
#endif

// Accessed on the control side under the processor's control mutex.
class Navigator {
public:
    bool scanned() const noexcept { return indexed; }
    uint64_t revision() const noexcept { return change; }
    Bank activeBank() const noexcept { return active; }
    Bank browseBank() const noexcept { return browsing; }
    const juce::String& activeId() const noexcept { return identity; }

    void invalidate() noexcept { indexed = false; ++change; }
    void scan(const std::vector<Patch>& patches)
    {
        auto designer = embeddedPrograms(Bank::designer, patches);
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
        const auto exclusions = designerPresetExclusions(designerPresetExclusionFile());
        if (active == Bank::designer && exclusions.contains(identity)) identity.clear();
        std::erase_if(designer, [&](const Preset& preset) { return exclusions.contains(preset.id); });
#endif
        banks[size_t(Bank::designer)] = std::move(designer);
        banks[size_t(Bank::roadside)] = embeddedPrograms(Bank::roadside, patches);
        banks[size_t(Bank::user)] = userPrograms(patches, chosenUserFiles);
        if (identity.isEmpty() && entries(active).empty()
            && (active == Bank::designer || active == Bank::roadside)) {
            const auto previous = active;
            for (const auto bank : bankOrder) {
                if (!entries(bank).empty()) {
                    active = bank;
                    break;
                }
            }
            if (browsing == previous && confirmed == previous)
                browsing = confirmed = active;
        }
        highlighted = activeRow(browsing);
        indexed = true;
        ++change;
    }
    void open() { chooseBank(active); }
    void chooseBank(Bank bank)
    {
        confirmed = browsing = canonicalBank(bank);
        highlighted = activeRow(browsing);
        ++change;
    }
    void highlight(int row)
    {
        const int selection = juce::isPositiveAndBelow(row, int(entries(browsing).size())) ? row : -1;
        if (highlighted == selection) return;
        highlighted = selection;
        ++change;
    }
    void moveBank(int delta)
    {
        if (delta == 0) return;
        std::array<Bank,bankOrder.size()> available {};
        int count = 0;
        int current = -1;
        for (const auto bank : bankOrder) {
            if (entries(bank).empty()) continue;
            if (bank == browsing) current = count;
            available[size_t(count++)] = bank;
        }
        if (count == 0) return;
        browsing = available[size_t(wrap(current, delta, count))];
        highlighted = activeRow(browsing);
        ++change;
        ++midiBrowseChange;
    }
    void confirmBank()
    {
        confirmed = browsing;
        ++change;
        ++midiBrowseChange;
    }
    void movePreset(int delta)
    {
        if (delta == 0) return;
        const int count = int(entries(confirmed).size());
        if (count == 0) return;
        if (browsing != confirmed) {
            browsing = confirmed;
            highlighted = activeRow(confirmed);
        }
        highlighted = wrap(highlighted, delta, count);
        ++change;
        ++midiBrowseChange;
    }
    const Preset* highlightedPreset() const
    {
        const auto& bank = entries(browsing);
        return browsing == confirmed && juce::isPositiveAndBelow(highlighted, int(bank.size()))
            ? &bank[size_t(highlighted)] : nullptr;
    }
    const Preset* step(int direction) const
    {
        const auto& bank = entries(active);
        if (bank.empty() || direction == 0) return nullptr;
        return &bank[size_t(wrap(activeRow(active), direction, int(bank.size())))];
    }
    const Preset* find(Bank bank, const juce::String& id) const
    {
        const auto& programs = entries(bank);
        const auto item = std::find_if(programs.begin(), programs.end(), [&id](const auto& program) {
            return program.id == id;
        });
        return item == programs.end() ? nullptr : &*item;
    }
    void loaded(Bank bank, const juce::String& id)
    {
        identity = id;
        active = canonicalBank(bank);
        chooseBank(active);
    }
    void resetActive() { loaded(active, {}); }
    void userProgram(const juce::File& file)
    {
        chosenUserFiles.addIfNotAlreadyThere(file);
        loaded(Bank::user, file.getFullPathName());
        invalidate();
    }
    BrowserView view() const
    {
        BrowserView view {browsing, active, identity, highlighted, change, midiBrowseChange, {}};
        const auto& programs = entries(browsing);
        view.rows.reserve(programs.size());
        for (const auto& program : programs) {
            auto note = normalizePlayingNote(program.program->getStringAttribute("usageNote"));
            if (note.isEmpty() && browsing != Bank::user)
                note = builtInPlayingNote(program.id);
            view.rows.push_back({program.id, program.name, std::move(note)});
        }
        return view;
    }

private:
    const std::vector<Preset>& entries(Bank bank) const { return banks[size_t(canonicalBank(bank))]; }
    int activeRow(Bank bank) const
    {
        if (bank != active) return -1;
        const auto* program = find(bank, identity);
        return program == nullptr ? -1 : int(program - entries(bank).data());
    }
    static int wrap(int row, int delta, int count) noexcept
    {
        if (row < 0) row = delta > 0 ? count - 1 : 0;
        const int next = (row + delta % count) % count;
        return next < 0 ? next + count : next;
    }

    std::array<std::vector<Preset>,size_t(Bank::designer) + 1> banks;
    juce::Array<juce::File> chosenUserFiles;
    Bank active = defaultBank, browsing = defaultBank, confirmed = defaultBank;
    juce::String identity;
    int highlighted = -1;
    uint64_t change = 1, midiBrowseChange = 0;
    bool indexed = false;
};
} // namespace qnd::presets
