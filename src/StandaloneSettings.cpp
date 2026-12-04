// SPDX-License-Identifier: AGPL-3.0-only
#include "StandaloneSettings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <vector>

namespace {
constexpr auto legacyPrefix = "ROMnezia QnD v";
constexpr auto stableApplicationName = "ROMneziaDesignerQnD";
using Version = std::array<int, 3>;

juce::InterProcessLock& settingsLock()
{
    static juce::InterProcessLock lock("audio.gehenna.romnezia.designer.qnd.standalone-settings");
    return lock;
}

std::optional<Version> readVersion(const juce::String& text, int parts)
{
    const auto fields = juce::StringArray::fromTokens(text, ".", {});
    if (fields.size() != parts)
        return std::nullopt;

    Version version {};
    for (int i = 0; i < parts; ++i) {
        const auto field = fields[i];
        if (field.isEmpty() || ! field.containsOnly("0123456789")
            || (field.length() > 1 && field.startsWithChar('0')))
            return std::nullopt;

        const auto* first = field.toRawUTF8();
        const auto* last = first + field.getNumBytesAsUTF8();
        const auto parsed = std::from_chars(first, last, version[static_cast<size_t>(i)]);
        if (parsed.ptr != last || parsed.ec != std::errc{})
            return std::nullopt;
    }
    return version;
}
}

namespace qnd {
void migrateStandaloneSettings(const juce::File& legacyRoot, const juce::File& destination,
                               const juce::String& productVersion, LegacySettingsLayout layout)
{
    const auto newest = readVersion(productVersion, 3);
    if (!newest || !legacyRoot.isDirectory() || destination == juce::File{})
        return;

    juce::InterProcessLock::ScopedLockType lock(settingsLock());
    if (!lock.isLocked() || destination.exists() || destination.isSymbolicLink())
        return;

    const bool directories = layout == LegacySettingsLayout::versionDirectories;
    const auto entries = legacyRoot.findChildFiles(
        directories ? juce::File::findDirectories : juce::File::findFiles, false,
        juce::String(legacyPrefix) + (directories ? "*" : "*.settings"));

    struct Candidate {
        juce::File path;
        juce::Time modified;
        Version version;
    };
    std::vector<Candidate> candidates;
    for (const auto& entry : entries) {
        if (entry.isSymbolicLink())
            continue;
        const auto label = directories ? entry.getFileName() : entry.getFileNameWithoutExtension();
        if (!label.startsWith(legacyPrefix))
            continue;
        const auto version = readVersion(label.substring(juce::String(legacyPrefix).length()),
                                         directories ? 3 : 2);
        if (!version || *version > *newest)
            continue;
        const auto file = directories ? entry.getChildFile(label).withFileExtension(".settings") : entry;
        if (file.existsAsFile() && !file.isSymbolicLink())
            candidates.push_back({file, file.getLastModificationTime(), *version});
    }

    if (candidates.empty() || destination.getParentDirectory().createDirectory().failed())
        return;

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.modified == b.modified ? a.version > b.version : a.modified > b.modified;
    });

    juce::PropertiesFile::Options readOnly;
    readOnly.doNotSave = true;
    for (const auto& candidate : candidates) {
        juce::TemporaryFile staged(destination);
        if (!candidate.path.copyFileTo(staged.getFile()))
            continue;

        const juce::PropertiesFile snapshot(staged.getFile(), readOnly);
        if (!snapshot.isValidFile())
            continue;

        if (!destination.exists() && !destination.isSymbolicLink())
            staged.overwriteTargetFileWithTemporary();
        return;
    }
}

void configureStandaloneSettings(juce::PropertiesFile::Options& options,
                                 const juce::String& productVersion)
{
    const auto legacyFile = options.getDefaultFile();
    options.applicationName = stableApplicationName;
    options.processLock = &settingsLock();
    if (legacyFile == juce::File{})
        return;

   #if JUCE_WINDOWS
    migrateStandaloneSettings(legacyFile.getParentDirectory().getParentDirectory(),
                              options.getDefaultFile(), productVersion, LegacySettingsLayout::versionDirectories);
   #else
    migrateStandaloneSettings(legacyFile.getParentDirectory(), options.getDefaultFile(),
                              productVersion, LegacySettingsLayout::sharedFiles);
   #endif
}
}
