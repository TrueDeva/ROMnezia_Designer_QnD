// SPDX-License-Identifier: AGPL-3.0-only
#include "StandaloneSettings.h"

#include <iostream>
#include <stdexcept>

namespace {
using Layout = qnd::LegacySettingsLayout;

const juce::String currentVersion = "0.4.48";
const juce::String applicationPrefix = "ROMnezia QnD v";
const juce::Time epoch(1700000000000LL);
constexpr unsigned char stateBytes[] = {0x4a, 0x55, 0x43, 0x45, 0x00, 0x80, 0xff, 0x27};

void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

juce::PropertiesFile::Options settingsOptions()
{
    juce::PropertiesFile::Options options;
    options.millisecondsBeforeSaving = -1;
    return options;
}

juce::File windowsLegacy(const juce::File& root, const juce::String& version)
{
    return root.getChildFile(applicationPrefix + version).getChildFile("ROMnezia QnD v0.4.settings");
}

juce::File macLegacy(const juce::File& root, const juce::String& majorMinor)
{
    return root.getChildFile(applicationPrefix + majorMinor + ".settings");
}

juce::MemoryBlock readBytes(const juce::File& file)
{
    juce::MemoryBlock bytes;
    check(file.loadFileAsData(bytes), "Cannot read settings fixture bytes");
    return bytes;
}

juce::MemoryBlock writeSettings(const juce::File& file, const juce::String& witness, int secondsAfterEpoch)
{
    juce::PropertiesFile settings(file, settingsOptions());
    juce::XmlElement audio("DEVICESETUP");
    audio.setAttribute("deviceType", "Fixture Audio Backend");
    audio.setAttribute("audioOutputDeviceName", "Fixture Output");
    audio.setAttribute("audioDeviceRate", 48000);
    settings.setValue("audioSetup", &audio);
    settings.setValue("filterState", juce::MemoryBlock(stateBytes, sizeof(stateBytes)).toBase64Encoding());
    settings.setValue("lastStateFile", file.getSiblingFile(juce::String::fromUTF8("Pr\xc3\xa9set & keys.qndprogram")).getFullPathName());
    settings.setValue("shouldMuteInput", true);
    settings.setValue("windowX", 135);
    settings.setValue("windowY", 78);
    settings.setValue("fixtureWitness", witness);
    check(settings.save(), "Could not write JUCE settings fixture");
    check(file.setLastModificationTime(epoch + juce::RelativeTime::seconds(secondsAfterEpoch)),
          "Could not pin settings fixture modification time");
    return readBytes(file);
}

void writeInvalidSettings(const juce::File& file, int secondsAfterEpoch)
{
    check(file.getParentDirectory().createDirectory().wasOk()
              && file.replaceWithText("<PROPERTIES><VALUE name=\"truncated\""),
          "Could not write the corrupt settings fixture");
    check(file.setLastModificationTime(epoch + juce::RelativeTime::seconds(secondsAfterEpoch)),
          "Could not date the corrupt settings fixture");
}

void checkMigrated(const juce::File& stable, const juce::File& source, const juce::MemoryBlock& original)
{
    check(stable.existsAsFile() && readBytes(stable) == original, "Migration chose or altered the settings snapshot");
    check(readBytes(source) == original, "Migration removed or changed the legacy snapshot");

    auto options = settingsOptions();
    options.doNotSave = true;
    juce::PropertiesFile settings(stable, options);
    const auto audio = settings.getXmlValue("audioSetup");
    juce::MemoryBlock state;
    check(settings.isValidFile() && audio && audio->hasTagName("DEVICESETUP")
              && audio->getStringAttribute("audioOutputDeviceName") == "Fixture Output"
              && audio->getIntAttribute("audioDeviceRate") == 48000
              && state.fromBase64Encoding(settings.getValue("filterState"))
              && state == juce::MemoryBlock(stateBytes, sizeof(stateBytes)),
          "Migration did not preserve the opaque audio or processor settings");
    check(settings.getBoolValue("shouldMuteInput") && settings.getIntValue("windowX") == 135
              && settings.getIntValue("windowY") == 78
              && settings.getValue("lastStateFile") == source.getSiblingFile(
                     juce::String::fromUTF8("Pr\xc3\xa9set & keys.qndprogram")).getFullPathName(),
          "Migration did not retain mute, window or Unicode file settings");
}

void versionDirectories(const juce::File& root)
{
    const auto legacy = root.getChildFile("windows-legacy");
    const auto stable = root.getChildFile("windows-stable").getChildFile("QnD.settings");
    const auto expected = windowsLegacy(legacy, "0.4.10");
    const auto tie = windowsLegacy(legacy, "0.4.9");
    const auto newerVersion = windowsLegacy(legacy, "0.4.47");
    writeSettings(tie, "Numeric tie loser", 20);
    const auto original = writeSettings(expected, "Numeric tie winner", 20);
    check(expected.getLastModificationTime() == tie.getLastModificationTime(), "Settings fixture failed to produce a timestamp tie");
    writeSettings(newerVersion, "Higher version edited earlier", 10);
    writeInvalidSettings(windowsLegacy(legacy, "0.4.46"), 30);
    writeSettings(windowsLegacy(legacy, "0.4.49"), "Future", 40);

    qnd::migrateStandaloneSettings(legacy, stable, currentVersion, Layout::versionDirectories);
    checkMigrated(stable, expected, original);

    const auto maintained = writeSettings(stable, "Current stable preferences", 25);
    writeSettings(newerVersion, "A legacy app has since closed", 60);
    qnd::migrateStandaloneSettings(legacy, stable, currentVersion, Layout::versionDirectories);
    check(readBytes(stable) == maintained, "A subsequent launch replaced the existing stable settings");
}

void sharedFiles(const juce::File& root)
{
    const auto legacy = root.getChildFile(juce::String::fromUTF8("R\xc3\xa9glages historiques"));
    const auto stable = root.getChildFile("mac-stable").getChildFile("QnD.settings");
    const auto expected = macLegacy(legacy, "0.4");
    writeSettings(macLegacy(legacy, "0.3"), "Earlier minor release", 10);
    const auto original = writeSettings(expected, "All 0.4 patch releases use this file", 20);
    writeSettings(macLegacy(legacy, "0.5"), "Future minor release", 30);

    qnd::migrateStandaloneSettings(legacy, stable, currentVersion, Layout::sharedFiles);
    checkMigrated(stable, expected, original);

    const auto occupied = root.getChildFile("existing-stable.settings");
    writeInvalidSettings(occupied, 50);
    const auto before = readBytes(occupied);
    qnd::migrateStandaloneSettings(legacy, occupied, currentVersion, Layout::sharedFiles);
    check(readBytes(occupied) == before, "Migration replaced an already existing settings file");
}

void freshProfile(const juce::File& root)
{
    const auto legacy = root.getChildFile("fresh-legacy");
    const auto stable = root.getChildFile("fresh-stable").getChildFile("QnD.settings");
    qnd::migrateStandaloneSettings(legacy, stable, currentVersion, Layout::versionDirectories);
    check(!stable.exists() && !legacy.exists(), "Fresh profile gained an unsolicited settings snapshot");

    writeInvalidSettings(windowsLegacy(legacy, "0.4.47"), 10);
    qnd::migrateStandaloneSettings(legacy, stable, currentVersion, Layout::versionDirectories);
    check(!stable.exists(), "Malformed legacy settings were published as current settings");
}
} // namespace

int main(int argc, char** argv)
{
    try {
        check(argc == 2, "Usage: QndStandaloneSettingsTests <absolute scratch parent>");
        const auto parentArgument = juce::String::fromUTF8(argv[1]);
        check(juce::File::isAbsolutePath(parentArgument), "Standalone settings tests require an absolute scratch parent");
        const auto root = juce::File(parentArgument).getChildFile("standalone-settings-" + juce::Uuid().toString());
        check(root.createDirectory().wasOk(), "Cannot create the isolated settings-test directory");

        versionDirectories(root);
        sharedFiles(root);
        freshProfile(root);

        std::cout << "PASS standalone settings migration, stable precedence and isolated Unicode profile\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL standalone settings: " << error.what() << '\n';
        return 1;
    }
}
