#include "GeneratedLibrary.h"
#include "CanvasControlCodec.h"
#include "CanvasFullControlCodec.h"
#include "Vsc32ControlProjection.h"
#include "qnd_vsc32_native/adel/backends/vsc32_driver_voice_tables.h"
#include "qnd_vsc32_native/adel/backends/vsc32_driver_system_tables.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace qnd {
namespace {
using juce::String;
using juce::var;

[[noreturn]] void invalid(const char* message) { throw std::runtime_error(message); }

juce::MemoryBlock readBytes(const juce::File& file, const char* problem)
{
    juce::MemoryBlock bytes;
    if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.isEmpty())
        invalid(problem);
    return bytes;
}

bool hasOneObject(std::string_view input)
{
    const auto start = input.find_first_not_of(" \t\r\n");
    if (start == input.npos || input[start] != '{' || input.find('\0') != input.npos)
        return false;
    size_t depth = 0;
    bool quoted = false, escaped = false;
    for (size_t i = start; i < input.size(); ++i) {
        const char ch = input[i];
        if (quoted) {
            if (ch == '"' && !escaped) quoted = false;
            escaped = ch == '\\' && !escaped;
        } else if (ch == '"') {
            quoted = true;
        } else if (ch == '{') {
            ++depth;
        } else if (ch == '}' && --depth == 0) {
            // JUCE's object parser can return before the end of the input.
            return input.find_first_not_of(" \t\r\n", i + 1) == input.npos;
        }
    }
    return false;
}

var parseJson(const juce::MemoryBlock& bytes)
{
    const char* data = static_cast<const char*>(bytes.getData());
    var document;
    if (bytes.getSize() > size_t(std::numeric_limits<int>::max())
        || !hasOneObject({data, bytes.getSize()})
        || !juce::JSON::parse(String::fromUTF8(data, int(bytes.getSize())), document).wasOk()
        || !document.isObject())
        invalid("Invalid media JSON.");
    return document;
}

String text(const var& value)
{
    if (!value.isString() || value.toString().isEmpty())
        invalid("Missing media identifier or path.");
    return value.toString();
}

String sha256(const var& value)
{
    const auto hash = text(value);
    if (hash.length() != 64 || !hash.containsOnly("0123456789abcdef"))
        invalid("Invalid SHA-256 in media ledger.");
    return hash;
}

int integer(const var& value, int low, int high)
{
    if ((!value.isInt() && !value.isInt64()) || juce::int64(value) < low || juce::int64(value) > high)
        invalid("Invalid media metadata number.");
    return int(value);
}

const juce::Array<var>& entries(const var& value)
{
    const auto* array = value.getArray();
    if (array == nullptr || array->isEmpty())
        invalid("Missing media records.");
    return *array;
}

void validateRelativeMediaPath(const String& name)
{
    const auto relative = std::filesystem::u8path(name.toStdString());
    if (relative.has_root_path() || name.containsAnyOf("\\:")
        || std::any_of(relative.begin(), relative.end(), [](const auto& part) {
            return part == ".." || part == ".";
        }))
        invalid("Media path must stay inside the library.");
}

juce::File assetFile(const juce::File& directory, const std::filesystem::path& root,
                     const String& name)
{
    namespace fs = std::filesystem;
    validateRelativeMediaPath(name);
    const auto file = directory.getChildFile(name);
    if (!file.existsAsFile())
        invalid("Missing media file.");
    const auto path = fs::canonical(fs::u8path(file.getFullPathName().toStdString()));
    const auto fromRoot = path.lexically_relative(root);
    if (fromRoot.empty() || fromRoot.is_absolute() || *fromRoot.begin() == "..")
        invalid("Media path must stay inside the library.");
    return file;
}

juce::MemoryBlock readVirtualDriverTables(const juce::File& directory, const std::filesystem::path& root,
                                         const char* name, std::size_t size, std::string_view digest)
{
    const auto sidecar = directory.getChildFile(name);
    if (!sidecar.exists() && !sidecar.isSymbolicLink())
        return {};

    // The one permitted byte identity is independent of the sample ledger.
    const auto file = assetFile(directory, root, name);
    auto stream = file.createInputStream();
    juce::MemoryBlock bytes;
    if (stream == nullptr
        || stream->readIntoMemoryBlock(bytes, size + 1) != size
        || juce::SHA256(bytes).toHexString() != String(digest.data(), digest.size()))
        invalid("Virtual Bank driver tables differ from the verified projection.");
    return bytes;
}

GeneratedLibrary::Asset decodeAsset(const var& info, const juce::File& directory,
                                    const std::filesystem::path& root,
                                    juce::AudioFormatManager& formats,
                                    int nativeFrames = 0, double nativeRate = 0.)
{
    GeneratedLibrary::Asset asset;
    asset.id = text(info["id"]);
    asset.sha256 = sha256(info["sha256"]);
    const auto file = assetFile(directory, root, text(info["path"]));
    if (nativeFrames != 0 && file.getSize() > juce::int64(nativeFrames) * 8 + 1024 * 1024)
        invalid("A native-rate library sample exceeds its size bound.");
    const auto bytes = readBytes(file, "Cannot read a media file.");
    if (juce::SHA256(bytes).toHexString() != asset.sha256)
        invalid("Media file does not match its SHA-256.");

    // Decode the same verified bytes, even if the on-disk file changes.
    std::unique_ptr<juce::AudioFormatReader> reader(
        formats.createReaderFor(std::make_unique<juce::MemoryInputStream>(bytes, false)));
    if (reader == nullptr || !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0
        || reader->numChannels < 1 || reader->numChannels > 2 || reader->lengthInSamples < 1
        || reader->lengthInSamples > std::numeric_limits<int>::max())
        invalid("Unsupported or unreadable sample.");
    if (nativeFrames != 0 && (reader->numChannels != 1 || reader->sampleRate != nativeRate
                               || reader->lengthInSamples != nativeFrames))
        invalid("The sound library requires mono samples at their native rate and length.");
    asset.sampleRate = reader->sampleRate;
    const auto frames = int(reader->lengthInSamples);
    asset.pcm.setSize(int(reader->numChannels), frames);
    if (!reader->read(&asset.pcm, 0, frames, 0, true, reader->numChannels == 2))
        invalid("Could not decode a complete sample.");
    for (int channel = 0; channel < asset.pcm.getNumChannels(); ++channel) {
        const auto* samples = asset.pcm.getReadPointer(channel);
        if (!std::all_of(samples, samples + frames, [](float value) { return std::isfinite(value); }))
            invalid("Sample contains a non-finite value.");
    }
    return asset;
}

GeneratedLibrary::Zone readZone(const var& value, const GeneratedLibrary& library,
                                const std::map<String, size_t>& assetIds)
{
    GeneratedLibrary::Zone zone;
    const auto id = text(value["asset"]);
    const auto found = assetIds.find(id);
    if (found == assetIds.end())
        invalid("Patch references an unknown sample.");
    zone.asset = found->second;
    zone.keyLow = integer(value["keyLow"], 0, 127);
    zone.keyHigh = integer(value["keyHigh"], zone.keyLow, 127);
    zone.velocityLow = integer(value["velocityLow"], 1, 127);
    zone.velocityHigh = integer(value["velocityHigh"], zone.velocityLow, 127);
    zone.rootKey = integer(value["rootKey"], 0, 127);
    zone.tuneCents = integer(value["tuneCents"], -32768, 32767);
    if (auto* object = value.getDynamicObject(); object == nullptr || !object->hasProperty("loop"))
        invalid("Patch zone must specify a loop or a one-shot.");
    const auto& loop = value["loop"];
    if (!loop.isVoid()) {
        const int frames = library.assets[zone.asset].pcm.getNumSamples();
        zone.loopStart = integer(loop["start"], 0, frames - 1);
        zone.loopEnd = integer(loop["end"], zone.loopStart + 1, frames);
    }
    return zone;
}

void validateLaTonesWaves(const var& metadata, const GeneratedLibrary& library,
                         const std::map<String, size_t>& assetIds)
{
    std::set<String> waveIds;
    for (const auto& descriptor : entries(metadata["mt32Waves"])) {
        const auto id = text(descriptor["id"]);
        const auto location = assetIds.find(id);
        if (location == assetIds.end() || !waveIds.insert(id).second)
            invalid("Missing or duplicate LA Tones waveform.");

        const auto frames = integer(descriptor["frames"], 1, 262144);
        const auto& asset = library.assets[location->second];
        if (asset.sampleRate != 32000. || asset.pcm.getNumChannels() != 1 || asset.pcm.getNumSamples() != frames)
            invalid("LA Tones requires native-rate mono waveforms with the original length.");
        if (auto* object = descriptor.getDynamicObject(); object == nullptr || !object->hasProperty("loop"))
            invalid("LA Tones waveform must specify a loop or a one-shot.");
        const auto& loop = descriptor["loop"];
        if (!loop.isVoid()) {
            integer(loop["start"], 0, 0);
            integer(loop["end"], frames, frames);
        }
    }
    if (waveIds.size() != library.assets.size())
        invalid("Unexpected waveform in the LA Tones bank.");
}

constexpr std::size_t canvasJsonByteLimit = 4 * 1024 * 1024;
constexpr int canvasAssetCountLimit = 8192;
constexpr int canvasWaveFrameLimit = 2'000'001;
constexpr std::size_t canvasTotalFrameLimit = 64 * 1024 * 1024;
constexpr auto canvasRepair = " Repair the library or reinstall, then reload QnD.";

juce::MemoryBlock readCanvasFile(const GeneratedCanvasFileReader& read, const String& path,
                                 std::size_t limit)
{
    validateRelativeMediaPath(path);
    auto bytes = read(path, limit);
    if (bytes.isEmpty() || bytes.getSize() > limit)
        invalid("A Canvas library file is missing or exceeds its size bound.");
    return bytes;
}

void verifyCanvasPin(const juce::MemoryBlock& bytes, const var& digest, std::string_view expected)
{
    if (expected.size() != 64 || sha256(digest) != String::fromUTF8(expected.data(), 64)
        || juce::SHA256(bytes).toHexString() != String::fromUTF8(expected.data(), 64))
        invalid("Canvas patch metadata or controls differ from the verified map.");
}

std::span<const std::byte> nativeFloatWavePayload(const juce::MemoryBlock& bytes, int frames, unsigned rate)
{
    static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little
                  && std::numeric_limits<float>::is_iec559);
    const auto input = std::span(static_cast<const std::byte*>(bytes.getData()), bytes.getSize());
    const auto tag = [&](std::size_t offset, const char* name) {
        return std::memcmp(input.data() + offset, name, 4) == 0;
    };
    const auto word = [&](std::size_t offset, unsigned count) {
        std::uint32_t value{};
        for (unsigned i = 0; i < count; ++i)
            value |= std::to_integer<std::uint32_t>(input[offset + i]) << (8 * i);
        return value;
    };
    if (input.size() < 12 || !tag(0, "RIFF") || word(4, 4) != input.size() - 8 || !tag(8, "WAVE"))
        invalid("Invalid native WAV container.");

    bool hasFormat = false;
    std::span<const std::byte> payload;
    std::size_t offset = 12;
    while (input.size() - offset >= 8) {
        const auto extent = std::size_t(word(offset + 4, 4));
        const auto start = offset + 8;
        if (extent > input.size() - start || (extent % 2 != 0 && extent == input.size() - start))
            invalid("Truncated native WAV chunk.");
        if (tag(offset, "fmt ")) {
            if (hasFormat || extent < 16 || word(start, 2) != 3 || word(start + 2, 2) != 1
                || word(start + 4, 4) != rate || word(start + 8, 4) != rate * 4
                || word(start + 12, 2) != 4 || word(start + 14, 2) != 32)
                invalid("The library requires native-rate mono float32 WAV.");
            hasFormat = true;
        } else if (tag(offset, "data")) {
            if (!payload.empty() || extent != std::size_t(frames) * sizeof(float))
                invalid("Native WAV data differs from the declared frame count.");
            payload = input.subspan(start, extent);
        }
        offset = start + extent + extent % 2;
    }
    if (!hasFormat || payload.empty() || offset != input.size())
        invalid("Incomplete native WAV.");
    return payload;
}

GeneratedLibrary::Asset decodeVirtualFullAsset(const var& record, const juce::File& directory,
    const std::filesystem::path& root, int frames)
{
    constexpr unsigned rate = 22'050;
    GeneratedLibrary::Asset asset;
    asset.id = text(record["id"]);
    asset.sha256 = sha256(record["sha256"]);
    const auto file = assetFile(directory, root, text(record["path"]));
    if (file.getSize() > juce::int64(frames) * sizeof(float) + 1024 * 1024)
        invalid("A Virtual Bank waveform exceeds its size bound.");
    const auto bytes = readBytes(file, "Cannot read a Virtual Bank waveform.");
    if (juce::SHA256(bytes).toHexString() != asset.sha256)
        invalid("Virtual Bank waveform does not match its SHA-256.");
    const auto points = nativeFloatWavePayload(bytes, frames, rate);
    asset.sampleRate = rate;
    asset.pcm.setSize(1, frames);
    auto* pcm = asset.pcm.getWritePointer(0);
    std::memcpy(pcm, points.data(), points.size());
    if (!std::all_of(pcm, pcm + frames, [](float point) { return std::isfinite(point); }))
        invalid("Virtual Bank waveform contains a non-finite value.");
    return asset;
}
}

void requirePreparedLibrarySeal(const juce::File& directory)
{
    namespace fs = std::filesystem;
    const auto root = fs::canonical(fs::u8path(directory.getFullPathName().toStdString()));
    const auto sealedFile = [&](const String& name) {
        const auto file = assetFile(directory, root, name);
        const auto target = fs::canonical(fs::u8path(file.getFullPathName().toStdString()));
        if (target.lexically_relative(root) != fs::u8path(name.toStdString()))
            invalid("A library descriptor points to a different file.");
        return file;
    };
    const auto rootLedger = parseJson(readBytes(sealedFile("sample-ledger.json"), "Missing sample ledger."));
    constexpr const char* optionalBanks[] = {"sc55", "mu10", "mt32", "canvas", "virtual"};
    std::set<String> bankIds {"gm98"};
    for (const auto* bank : optionalBanks) {
        if (rootLedger.getDynamicObject()->hasProperty(String(bank) + "PatchesSha256"))
            bankIds.insert(bank);
    }

    std::map<String, String> descriptors;
    constexpr const char* descriptorNames[] = {"sample-ledger.json", "patch-metadata.json", "preparation-receipt.json"};
    for (const auto& bank : bankIds) {
        const auto prefix = bank == "gm98" ? String{} : bank + "/";
        auto ledgerSeal = sealedFile(prefix + "setup-ledger.sha256").createInputStream();
        if (ledgerSeal == nullptr || ledgerSeal->getTotalLength() > 70)
            invalid("The prepared library ledger seal could not be read.");
        const auto ledgerHash = ledgerSeal->readEntireStreamAsString().trim();
        for (const auto* name : descriptorNames) {
            auto stream = sealedFile(prefix + name).createInputStream();
            if (stream == nullptr || stream->getTotalLength() <= 0)
                invalid("A prepared library descriptor could not be read.");
            descriptors.emplace(prefix + name, juce::SHA256(*stream).toHexString());
        }
        if (descriptors.at(prefix + "sample-ledger.json") != ledgerHash)
            invalid("A library sample ledger differs from its saved seal.");
    }

    const auto receiptFile = directory.getChildFile("library-receipt.json");
    if (!receiptFile.exists() && !receiptFile.isSymbolicLink()) return; // Earlier sealed Setup libraries.
    if (receiptFile.getSize() > 65536)
        invalid("The prepared library receipt is too large.");
    const auto receipt = parseJson(readBytes(sealedFile("library-receipt.json"), "Cannot read the library receipt."));
    integer(receipt["schema"], 1, 1);
    for (const auto& bank : entries(receipt["banks"])) {
        const auto id = text(bank["bank"]);
        const auto prefix = id == "gm98" ? String{} : id + "/";
        if (bankIds.erase(id) != 1 || entries(bank["descriptors"]).size() != 3)
            invalid("The library receipt describes different sound banks.");
        for (const auto& record : entries(bank["descriptors"])) {
            const auto name = text(record["file"]);
            const auto found = descriptors.find(name);
            if (found == descriptors.end() || name.substring(0, name.lastIndexOfChar('/') + 1) != prefix
                || found->second != sha256(record["sha256"]))
                invalid("The library files differ from their preparation receipt.");
            descriptors.erase(found);
        }
    }
    if (!bankIds.empty() || !descriptors.empty())
        invalid("The library receipt is missing required descriptors.");
}

GeneratedLibraryLoad loadGeneratedLibrary(const juce::File& directory,
                                          std::span<const std::string> requiredPatchIds,
                                          std::string_view expectedPatchMetadataSha256,
                                          GeneratedPatchFormat format)
{
    try {
        const bool laTones = format == GeneratedPatchFormat::laTones;
        const bool canvas = format == GeneratedPatchFormat::canvas;
        const bool fullVirtual = format == GeneratedPatchFormat::virtualBankFull;
        const bool virtualBank = format == GeneratedPatchFormat::virtualBank || fullVirtual;
        const bool orderedWaves = canvas || virtualBank;
        if ((laTones || orderedWaves) && expectedPatchMetadataSha256.empty())
            invalid("This library requires a verified native patch map.");
        const auto ledgerBytes = readBytes(directory.getChildFile("sample-ledger.json"),
                                           "Missing sample ledger.");
        const auto ledger = parseJson(ledgerBytes);
        const auto patchBytes = readBytes(directory.getChildFile("patch-metadata.json"),
                                          "Missing patch metadata.");
        const auto patchDigest = juce::SHA256(patchBytes).toHexString();
        if (patchDigest != sha256(ledger["patchesSha256"]))
            invalid("Patch metadata does not match the sample ledger.");
        if (!expectedPatchMetadataSha256.empty() &&
            patchDigest != String::fromUTF8(expectedPatchMetadataSha256.data(), int(expectedPatchMetadataSha256.size())))
            invalid("Patch metadata differs from the native control map.");
        const auto metadata = parseJson(patchBytes);
        integer(ledger["schema"], 1, 1);
        integer(metadata["schema"], 1, 1);

        auto library = std::make_unique<GeneratedLibrary>();
        if (ledger.getDynamicObject()->hasProperty("sc55PatchesSha256"))
            library->sc55PatchMetadataSha256 = sha256(ledger["sc55PatchesSha256"]);
        if (ledger.getDynamicObject()->hasProperty("mu10PatchesSha256"))
            library->mu10PatchMetadataSha256 = sha256(ledger["mu10PatchesSha256"]);
        if (ledger.getDynamicObject()->hasProperty("mt32PatchesSha256"))
            library->mt32PatchMetadataSha256 = sha256(ledger["mt32PatchesSha256"]);
        if (ledger.getDynamicObject()->hasProperty("canvasPatchesSha256"))
            library->canvasPatchMetadataSha256 = sha256(ledger["canvasPatchesSha256"]);
        if (ledger.getDynamicObject()->hasProperty("virtualPatchesSha256"))
            library->virtualPatchMetadataSha256 = sha256(ledger["virtualPatchesSha256"]);
        if (virtualBank)
            library->ledgerSha256 = juce::SHA256(ledgerBytes).toHexString();
        if (ledger.getDynamicObject()->hasProperty("mu10ControlsSha256")) {
            library->mu10Controls = readBytes(directory.getChildFile("mu10-controls.bin"),
                                                "Missing MU-10 patch controls.");
            if (juce::SHA256(library->mu10Controls).toHexString() != sha256(ledger["mu10ControlsSha256"]))
                invalid("MU-10 patch controls do not match their SHA-256.");
        }
        if (ledger.getDynamicObject()->hasProperty("gm98ControlsSha256")) {
            constexpr auto exactControls = "4d7d722b70194cf81a23e3a67e9a01149a06636663418bd05dd59209cf74caa2";
            const auto expected = sha256(ledger["gm98ControlsSha256"]);
            library->gm98Controls = readBytes(directory.getChildFile("gm98-controls.dls"),
                                              "Missing GM98 patch controls.");
            if (expected != String(exactControls) || juce::SHA256(library->gm98Controls).toHexString() != expected)
                invalid("GM98 patch controls did not match the prepared library.");
        }
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto root = std::filesystem::canonical(
            std::filesystem::u8path(directory.getFullPathName().toStdString()));
        if (canvas != ledger.getDynamicObject()->hasProperty("canvasControlsSha256"))
            invalid("Studio Bank and 88 Series controls belong in their prepared bank.");
        if (virtualBank != ledger.getDynamicObject()->hasProperty("virtualControlsSha256"))
            invalid("Virtual Bank controls belong in their prepared bank.");
        std::map<String, std::pair<int, size_t>> nativeWaves;
        if (canvas) {
            constexpr auto maxControls = juce::int64(gehenna::adel::backends::maxCanvasControlBytes);
            const auto controlFile = assetFile(directory, root, "canvas-controls.bin");
            if (controlFile.getSize() > maxControls)
                invalid("Studio Bank and 88 Series controls exceed their size bound.");
            library->canvasControls = readBytes(controlFile, "Missing Studio Bank and 88 Series controls.");
            const auto expected = gehenna::adel::backends::canvasControlPayloadSha256;
            const auto declared = sha256(ledger["canvasControlsSha256"]);
            if (declared != String(expected.data(), expected.size())
                || juce::SHA256(library->canvasControls).toHexString() != declared)
                invalid("Studio Bank and 88 Series controls do not match their SHA-256.");
        }
        if (virtualBank) {
            const auto file = assetFile(directory, root, "virtual-controls.bin");
            const auto maxControls = fullVirtual ? vsc32::maxFullControlBytes : 1024 * 1024;
            if (file.getSize() <= 0 || size_t(file.getSize()) > maxControls)
                invalid("Virtual Bank controls exceed their size bound.");
            library->virtualControls = readBytes(file, "Missing Virtual Bank controls.");
            const auto declared = sha256(ledger["virtualControlsSha256"]);
            if ((fullVirtual && declared != String(vsc32::fullControlPayloadSha256.data(), 64)) ||
                juce::SHA256(library->virtualControls).toHexString() != declared)
                invalid("Virtual Bank controls do not match their SHA-256.");
            using namespace qnd_vsc32_native::adel::backends;
            library->virtualDriverVoiceTables = readVirtualDriverTables(directory, root, "virtual-driver-tables.bin",
                vsc32DriverVoiceTableSize, vsc32DriverVoiceTableSha256);
            library->virtualDriverSystemTables = readVirtualDriverTables(directory, root, "virtual-driver-system.bin",
                vsc32DriverSystemTableSize, vsc32DriverSystemTableSha256);
        }
        if (orderedWaves) {
            const auto& descriptors = entries(metadata[canvas ? "canvasWaves" : "vscWaves"]);
            library->assets.resize(size_t(descriptors.size()));
            size_t index = 0;
            for (const auto& descriptor : descriptors) {
                const auto id = text(descriptor["id"]);
                const auto frames = integer(descriptor["frames"], 1, canvas ? 2'000'001 : 65535);
                if (!nativeWaves.emplace(id, std::pair{frames, index++}).second)
                    invalid("Duplicate native wave in the patch map.");
            }
        }
        std::map<String, size_t> assetIds;
        for (const auto& record : entries(ledger["assets"])) {
            const auto id = text(record["id"]);
            const auto location = nativeWaves.find(id);
            if (orderedWaves && location == nativeWaves.end())
                invalid("Unexpected sample in the native patch map.");
            const auto index = orderedWaves ? location->second.second : library->assets.size();
            if (!assetIds.emplace(id, index).second)
                invalid("Duplicate media identifier.");
            auto asset = fullVirtual ? decodeVirtualFullAsset(record, directory, root, location->second.first)
                : decodeAsset(record, directory, root, formats, orderedWaves ? location->second.first : 0,
                              virtualBank ? 22050. : 32000.);
            if (orderedWaves)
                library->assets[index] = std::move(asset);
            else
                library->assets.push_back(std::move(asset));
        }
        if (orderedWaves && assetIds.size() != nativeWaves.size())
            invalid("A native wave is missing.");

        if (laTones)
            validateLaTonesWaves(metadata, *library, assetIds);
        std::set<std::string> patchIds;
        for (const auto& record : entries(metadata["patches"])) {
            GeneratedLibrary::Patch patch;
            patch.id = text(record["id"]).toStdString();
            if (!patchIds.insert(patch.id).second)
                invalid("Duplicate patch identifier.");
            if (laTones) {
                std::set<String> patchWaves;
                const auto* references = record["waveIds"].getArray();
                if (references == nullptr || (references->isEmpty() && expectedPatchMetadataSha256 != laTonesFullMetadataSha256))
                    invalid("Missing LA Tones wave dependencies.");
                // A timbre made entirely by the LA oscillators has no sample dependency.
                for (const auto& reference : *references) {
                    const auto id = text(reference);
                    if (!assetIds.contains(id) || !patchWaves.insert(id).second)
                        invalid("LA Tones patch references a missing or duplicate waveform.");
                }
            } else if (!orderedWaves) {
                for (const auto& zone : entries(record["zones"]))
                    patch.zones.push_back(readZone(zone, *library, assetIds));
            }
            library->patches.push_back(std::move(patch));
        }
        if (!std::all_of(requiredPatchIds.begin(), requiredPatchIds.end(),
                         [&patchIds](const auto& id) { return patchIds.contains(id); }))
            invalid("Required patch is missing from the generated library.");
        return {std::move(library), {}};
    } catch (const std::filesystem::filesystem_error&) {
        return {{}, "Cannot access the media library. Repair it or reinstall, then reload QnD."};
    } catch (const std::exception& error) {
        return {{}, String(error.what()) + " Repair the library or reinstall, then reload QnD."};
    }
}

GeneratedLibraryLoad loadGeneratedCanvasFullLibrary(const GeneratedCanvasFileReader& read,
                                                     std::span<const std::string> requiredPatchIds,
                                                     std::string_view expectedPatchMetadataSha256,
                                                     std::string_view expectedControlSha256)
{
    try {
        const auto ledgerBytes = readCanvasFile(read, "sample-ledger.json", canvasJsonByteLimit);
        const auto ledger = parseJson(ledgerBytes);
        integer(ledger["schema"], 1, 1);
        const auto metadataBytes = readCanvasFile(read, "patch-metadata.json", canvasJsonByteLimit);
        verifyCanvasPin(metadataBytes, ledger["patchesSha256"], expectedPatchMetadataSha256);
        const auto metadata = parseJson(metadataBytes);
        integer(metadata["schema"], 1, 1);

        auto library = std::make_unique<GeneratedLibrary>();
        library->canvasControls = readCanvasFile(read, "canvas-full-controls.bin",
            gehenna::adel::backends::maxCanvasFullControlBytes);
        verifyCanvasPin(library->canvasControls, ledger["canvasFullControlsSha256"], expectedControlSha256);
        library->ledgerSha256 = juce::SHA256(ledgerBytes).toHexString();

        std::set<std::string> patchIds;
        for (const auto& item : entries(metadata["patches"])) {
            auto id = text(item["id"]).toStdString();
            if (!patchIds.insert(id).second)
                invalid("Duplicate Canvas patch identifier.");
            library->patches.push_back({std::move(id), {}});
        }
        const std::set<std::string> expectedIds(requiredPatchIds.begin(), requiredPatchIds.end());
        if (expectedIds.size() != requiredPatchIds.size() || patchIds != expectedIds)
            invalid("Canvas patch identifiers differ from the required map.");

        const auto& waves = entries(metadata["canvasWaves"]);
        const auto& records = entries(ledger["assets"]);
        if (waves.size() > canvasAssetCountLimit || records.size() != waves.size())
            invalid("Canvas waveform count differs from the verified map.");
        std::map<String, std::pair<int, std::size_t>> geometry;
        std::size_t index = 0, totalFrames = 0;
        for (const auto& wave : waves) {
            const auto id = text(wave["id"]);
            const auto frames = integer(wave["frames"], 1, canvasWaveFrameLimit);
            totalFrames += std::size_t(frames);
            if (totalFrames > canvasTotalFrameLimit || !geometry.emplace(id, std::pair{frames, index++}).second)
                invalid("Canvas waveform map contains a duplicate or exceeds its point limit.");
        }

        library->assets.resize(std::size_t(waves.size()));
        for (const auto& record : records) {
            const auto id = text(record["id"]);
            const auto location = geometry.find(id);
            if (location == geometry.end())
                invalid("Duplicate or unexpected Canvas waveform in the ledger.");
            const auto [frames, slot] = location->second;
            geometry.erase(location);
            auto& asset = library->assets[slot];
            asset.id = id;
            asset.sha256 = sha256(record["sha256"]);
            const auto bytes = readCanvasFile(read, text(record["path"]),
                std::size_t(frames) * sizeof(float) + 1024 * 1024);
            if (juce::SHA256(bytes).toHexString() != asset.sha256)
                invalid("Canvas WAV does not match its SHA-256.");
            const auto points = nativeFloatWavePayload(bytes, frames, 32'000);
            asset.sampleRate = 32'000.;
            asset.pcm.setSize(1, frames);
            auto* pcm = asset.pcm.getWritePointer(0);
            std::memcpy(pcm, points.data(), points.size());
            if (!std::all_of(pcm, pcm + frames, [](float point) { return std::isfinite(point); }))
                invalid("Canvas WAV contains a non-finite value.");
        }
        return {std::move(library), {}};
    } catch (const std::exception& error) {
        return {{}, String(error.what()) + canvasRepair};
    }
}

GeneratedLibraryLoad loadGeneratedCanvasFullLibrary(const juce::File& directory,
                                                     std::span<const std::string> requiredPatchIds,
                                                     std::string_view expectedPatchMetadataSha256,
                                                     std::string_view expectedControlSha256)
{
    namespace fs = std::filesystem;
    std::error_code error;
    const auto root = fs::canonical(fs::u8path(directory.getFullPathName().toStdString()), error);
    if (error)
        return {{}, "Cannot access the Canvas library." + String(canvasRepair)};
    const auto read = [&](const String& relative, std::size_t limit) {
        const auto file = assetFile(directory, root, relative);
        auto stream = file.createInputStream();
        juce::MemoryBlock bytes;
        if (stream != nullptr)
            stream->readIntoMemoryBlock(bytes, static_cast<std::ptrdiff_t>(limit + 1));
        return bytes;
    };
    return loadGeneratedCanvasFullLibrary(read, requiredPatchIds, expectedPatchMetadataSha256,
                                          expectedControlSha256);
}
}
