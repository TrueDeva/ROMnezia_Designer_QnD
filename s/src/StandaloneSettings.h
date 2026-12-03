// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace qnd {
enum class LegacySettingsLayout { versionDirectories, sharedFiles };

void migrateStandaloneSettings(const juce::File& legacyRoot, const juce::File& destination,
                               const juce::String& productVersion, LegacySettingsLayout layout);
void configureStandaloneSettings(juce::PropertiesFile::Options& options,
                                 const juce::String& productVersion);
}
