#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qnd {
inline constexpr auto laTonesFullMetadataSha256 = "1c376f13a01c1f2e444460bafd0491ab1f4978f2b56eeaab63a5bd2577dac074";
inline constexpr int laTonesFullPatchCount = 159;
inline constexpr int laTonesFullWaveCount = 128;

struct GeneratedLibrary {
    struct Asset {
        juce::String id;
        juce::String sha256;
        double sampleRate{};
        juce::AudioBuffer<float> pcm;
    };
    struct Zone {
        size_t asset{};
        int keyLow{}, keyHigh{}, velocityLow{}, velocityHigh{}, rootKey{}, tuneCents{};
        int loopStart{}, loopEnd{}; // Exclusive end. Zero end denotes a one-shot.
    };
    struct Patch {
        std::string id;
        std::vector<Zone> zones;
    };
    std::vector<Asset> assets;
    std::vector<Patch> patches;
    juce::MemoryBlock gm98Controls;
    juce::MemoryBlock mu10Controls;
    juce::MemoryBlock canvasControls;
    juce::MemoryBlock virtualControls;
    juce::MemoryBlock virtualDriverVoiceTables;
    juce::MemoryBlock virtualDriverSystemTables;
    juce::String sc55PatchMetadataSha256;
    juce::String mu10PatchMetadataSha256;
    juce::String mt32PatchMetadataSha256;
    juce::String canvasPatchMetadataSha256;
    juce::String virtualPatchMetadataSha256;
    juce::String ledgerSha256;
};

struct GeneratedLibraryLoad {
    std::unique_ptr<const GeneratedLibrary> library;
    juce::String problem;
};

enum class GeneratedPatchFormat { zones, laTones, canvas, virtualBank, virtualBankFull };

// Throws if a prepared package is incomplete or its descriptors differ from its seal.
void requirePreparedLibrarySeal(const juce::File& directory);

// Control thread only. A failed read never exposes a partially decoded bank.
GeneratedLibraryLoad loadGeneratedLibrary(const juce::File& directory,
                                          std::span<const std::string> requiredPatchIds,
                                          std::string_view expectedPatchMetadataSha256 = {},
                                          GeneratedPatchFormat format = GeneratedPatchFormat::zones);

using GeneratedCanvasFileReader =
    std::function<juce::MemoryBlock(const juce::String& relativePath, std::size_t byteLimit)>;

// The same bounded parser accepts preparation streams or a selected library folder.
GeneratedLibraryLoad loadGeneratedCanvasFullLibrary(const GeneratedCanvasFileReader& read,
                                                     std::span<const std::string> requiredPatchIds,
                                                     std::string_view expectedPatchMetadataSha256,
                                                     std::string_view expectedControlSha256);
GeneratedLibraryLoad loadGeneratedCanvasFullLibrary(const juce::File& directory,
                                                     std::span<const std::string> requiredPatchIds,
                                                     std::string_view expectedPatchMetadataSha256,
                                                     std::string_view expectedControlSha256);
}
