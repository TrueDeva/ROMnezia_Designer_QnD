#include "Vsc32ControlProjection.h"

#include <qnd_vsc32_native/adel/backends/vsc32_backend.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace qnd::vsc32 {
namespace {
namespace native = qnd_vsc32_native::adel;
namespace vsc = native::backends;
using Bank = vsc::Vsc32PreparedBank;
using Topology = vsc::Vsc32DefinitionTopology;
using Index = std::uint16_t;

constexpr std::string_view signature = "QNDVSC01";
constexpr std::string_view fullSignature = "QNDVSC02";
constexpr std::string_view driverDigest =
    "c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439";
constexpr std::size_t driverSize = 974114U;

constexpr Index missing = 0xffff;
constexpr std::size_t toneOffset = 0x34;
constexpr std::size_t toneBytes = 0xd8;
constexpr std::size_t zoneOffset = 0x4f1d4;
constexpr std::size_t zoneBytes = 60;
constexpr std::size_t sampleOffset = 0x56704;
constexpr std::size_t sampleBytes = 16;
constexpr std::size_t variationOffset = 0x5c4c4;
constexpr std::size_t definitionBytes = variationOffset + 2 * Topology::variationEntryCount;
constexpr std::size_t drumProgramOffset = 0x644c4;
constexpr std::size_t zoneCount = 500;
constexpr std::size_t nativeSampleCounts[]{605, 910, 1110};
constexpr std::size_t mapFamilyBytes = 16 * 128;

struct Program {
    Index number; // Saved names use one-based program numbers.
    Index tone;
    Index zone;
};

struct Profile {
    std::span<const Program> programs;
    std::span<const Index> samples;
    std::size_t toneCount;
    std::size_t zoneCount;
};

constexpr Program sc55Programs[]{{49, 103, 61}, {53, 110, 68}};
constexpr Program sc88Programs[]{{46, 160, 87}};
constexpr Program sc88proPrograms[]{{5, 13, 4}, {89, 525, 20}, {90, 529, 193}};
constexpr Index sc55Samples[]{261, 262, 263, 284, 287};
constexpr Index sc88Samples[]{386, 387};
constexpr Index sc88proSamples[]{24, 25, 26, 27, 28, 41, 99, 100, 711, 712, 713};
constexpr std::array profiles{
    Profile{sc55Programs, sc55Samples, 111, 69},
    Profile{sc88Programs, sc88Samples, 161, 88},
    Profile{sc88proPrograms, sc88proSamples, 530, 194},
};

static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);

void require(bool condition)
{
    if (!condition) throw std::invalid_argument("Invalid Virtual Bank control projection");
}

void writeLe16(std::span<std::byte> bytes, std::size_t offset, std::uint16_t value)
{
    bytes[offset] = static_cast<std::byte>(value & 0xffU);
    bytes[offset + 1] = static_cast<std::byte>(value >> 8U);
}

std::uint16_t readLe16(std::span<const std::byte> bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint16_t>(bytes[offset]) |
        (std::to_integer<std::uint16_t>(bytes[offset + 1]) << 8U));
}

class Writer {
public:
    void raw(std::span<const std::byte> value) { bytes.insert(bytes.end(), value.begin(), value.end()); }

    void scalar(std::uint8_t value) { bytes.push_back(static_cast<std::byte>(value)); }

    void scalar(std::uint16_t value)
    {
        scalar(static_cast<std::uint8_t>(value));
        scalar(static_cast<std::uint8_t>(value >> 8U));
    }

    void scalar(float value)
    {
        require(std::isfinite(value));
        const auto bits = std::bit_cast<std::uint32_t>(value);
        scalar(static_cast<std::uint16_t>(bits));
        scalar(static_cast<std::uint16_t>(bits >> 16U));
    }

    template <class Values>
    void values(Values& values)
    {
        for (const auto value : values) scalar(value);
    }

    std::vector<std::byte> bytes;
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : rest(bytes) {}

    std::span<const std::byte> take(std::size_t count)
    {
        require(count <= rest.size());
        const auto value = rest.first(count);
        rest = rest.subspan(count);
        return value;
    }

    void raw(std::span<std::byte> target)
    {
        const auto piece = take(target.size());
        std::copy(piece.begin(), piece.end(), target.begin());
    }

    void scalar(std::uint8_t& value) { value = std::to_integer<std::uint8_t>(take(1).front()); }
    void scalar(std::uint16_t& value) { value = readLe16(take(2), 0); }

    void scalar(float& value)
    {
        const auto encoded = take(4);
        const auto bits = static_cast<std::uint32_t>(readLe16(encoded, 0)) |
                          (static_cast<std::uint32_t>(readLe16(encoded, 2)) << 16U);
        value = std::bit_cast<float>(bits);
        require(std::isfinite(value));
    }

    template <class Values>
    void values(Values& values)
    {
        for (auto& value : values) scalar(value);
    }

    std::span<const std::byte> rest;
};

template <class Codec, class Banks>
void driverTables(Codec& codec, Banks& bank)
{
    for (auto& row : bank.pitchCurveRows) codec.values(row);
    codec.values(bank.portamentoDurationTable);
    codec.values(bank.pitchDurationMapA);
    codec.values(bank.pitchDurationMapB);
    codec.values(bank.pitchEnvelopeScaleTable);
    codec.values(bank.tvfDurationMapA);
    codec.values(bank.tvfDurationMapB);
    codec.values(bank.tvfCutoffLowFactors);
    codec.values(bank.tvfCutoffHighFactors);
    codec.values(bank.tvfCutoffPositiveOctaves);
    codec.values(bank.tvfCutoffNegativeOctaves);
    codec.values(bank.gainMapRows);
    codec.values(bank.gainKeyMapRows);
    codec.values(bank.gainCurve);
    codec.values(bank.tvaAttackMapRows);
    codec.values(bank.tvaReleaseMapRows);
    codec.values(bank.panTable);
}

std::vector<std::byte> encodeDriverTables(const Bank& bank)
{
    require(std::ranges::all_of(bank.pitchCurveRowPresent, [](bool present) { return present; }) &&
            bank.portamentoDurationTablePresent && bank.pitchDurationMapsPresent &&
            bank.pitchEnvelopeScaleTablePresent && bank.tvfDurationMapsPresent &&
            bank.tvfCutoffFactorsPresent && bank.gainTablesPresent &&
            bank.tvaDurationMapsPresent && bank.panTablePresent &&
            !bank.privateCallbackStatesPresent && !bank.packedTvfOwnerStatesPresent);
    require(bank.pitchDurationMapA.size() == mapFamilyBytes &&
            bank.pitchDurationMapB.size() == mapFamilyBytes &&
            bank.tvfDurationMapA.size() == mapFamilyBytes &&
            bank.tvfDurationMapB.size() == mapFamilyBytes);
    Writer writer;
    driverTables(writer, bank);
    return std::move(writer.bytes);
}

Bank readDriverTables(Reader& reader)
{
    Bank bank;
    bank.pitchDurationMapA.resize(mapFamilyBytes);
    bank.pitchDurationMapB.resize(mapFamilyBytes);
    bank.tvfDurationMapA.resize(mapFamilyBytes);
    bank.tvfDurationMapB.resize(mapFamilyBytes);
    driverTables(reader, bank);
    bank.pitchCurveRowPresent.fill(true);
    bank.portamentoDurationTablePresent = true;
    bank.pitchDurationMapsPresent = true;
    bank.pitchEnvelopeScaleTablePresent = true;
    bank.tvfDurationMapsPresent = true;
    bank.tvfCutoffFactorsPresent = true;
    bank.gainTablesPresent = true;
    bank.tvaDurationMapsPresent = true;
    bank.panTablePresent = true;
    return bank;
}

bool isSelectedSample(const Profile& selected, Index sample)
{
    return std::ranges::find(selected.samples, sample) != selected.samples.end();
}

void verifyTopology(const Profile& selected, const Topology& topology)
{
    require(topology.variationTablePresent);
    std::vector<bool> reached(selected.samples.size(), false);
    for (const auto& program : selected.programs) {
        require(topology.variationToneIndices[program.number - 1] == program.tone &&
                program.tone < topology.tones.size() && program.zone < topology.zones.size());
        const auto& tone = topology.tones[program.tone];
        require(tone.partialMask == 1 && tone.partials[0].zoneIndex == program.zone &&
                tone.partials[0].lower <= 1 && tone.partials[0].upper == 127 &&
                tone.pitchCurveSelector < Bank::pitchCurveRowCount);
        for (unsigned key = 0; key < 128; ++key) {
            const auto sample = vsc::vsc32SelectZoneSample(
                topology, tone.partials[0], static_cast<std::uint8_t>(key));
            const auto span = std::ranges::find(selected.samples, sample);
            require(span != selected.samples.end() && sample < topology.samples.size());
            reached[static_cast<std::size_t>(span - selected.samples.begin())] = true;
        }
    }
    require(std::ranges::all_of(reached, [](bool found) { return found; }));
    for (const auto sample : selected.samples) {
        const auto& descriptor = topology.samples[sample];
        require(descriptor.loopMode == 0 && descriptor.sampleLength >= 2 &&
                descriptor.loopLength > 0 && descriptor.loopLength < descriptor.sampleLength);
    }
}

std::span<const std::byte> definitionRecord(
    const Bank& bank, std::size_t offset, std::size_t size)
{
    const std::span<const std::byte> definition(bank.definition);
    require(offset <= definition.size() && size <= definition.size() - offset);
    return definition.subspan(offset, size);
}

void writeProfile(Writer& writer, const Bank& bank, const Profile& selected)
{
    verifyTopology(selected, bank.topology);
    for (const auto& program : selected.programs) {
        const auto& tone = bank.topology.tones[program.tone];
        require(tone.record.size() == toneBytes);
        writer.raw(tone.record);

        const auto record = definitionRecord(bank, zoneOffset + zoneBytes * program.zone, zoneBytes);
        std::array<std::byte, zoneBytes> zone;
        std::ranges::copy(record, zone.begin());
        // Preserve the exact selected note lanes and remove unused raw pointers.
        for (std::size_t slot = 0; slot < 16; ++slot) {
            const auto offset = 28 + 2 * slot;
            if (!isSelectedSample(selected, readLe16(zone, offset))) writeLe16(zone, offset, missing);
        }
        writer.raw(zone);
    }
    for (const auto sample : selected.samples)
        writer.raw(definitionRecord(bank, sampleOffset + sampleBytes * sample, sampleBytes));
}

Topology readProfile(Reader& reader, const Profile& selected, std::uint64_t pcmExtent)
{
    // Native topology decoding has fixed table locations and contiguous
    // terminated tone/sample records. Scratch filler records are removed
    // before exposing a sparse topology with the original IDs intact.
    std::vector<std::byte> definition(definitionBytes);
    std::span<std::byte> scratch(definition);
    const auto sampleCount = static_cast<std::size_t>(selected.samples.back()) + 1;
    for (std::size_t index = 0; index < selected.toneCount; ++index)
        definition[toneOffset + toneBytes * index] = std::byte{'x'};
    for (std::size_t index = 0; index < sampleCount; ++index)
        definition[sampleOffset + sampleBytes * index + 6] = std::byte{1};
    for (std::size_t index = 0; index < 500; ++index)
        std::ranges::fill(scratch.subspan(zoneOffset + zoneBytes * index + 28, 32), std::byte{0xff});
    std::ranges::fill(scratch.subspan(variationOffset), std::byte{0xff});

    for (const auto& program : selected.programs) {
        reader.raw(scratch.subspan(toneOffset + toneBytes * program.tone, toneBytes));
        reader.raw(scratch.subspan(zoneOffset + zoneBytes * program.zone, zoneBytes));
        writeLe16(scratch, variationOffset + 2 * (program.number - 1), program.tone);
    }
    for (const auto sample : selected.samples)
        reader.raw(scratch.subspan(sampleOffset + sampleBytes * sample, sampleBytes));

    auto parsed = vsc::decodeVsc32DefinitionTopology(scratch, pcmExtent);
    require(parsed.has_value());
    require(parsed->tones.size() == selected.toneCount && parsed->samples.size() == sampleCount);
    verifyTopology(selected, *parsed);

    Topology topology;
    topology.toneTableOffset = parsed->toneTableOffset;
    topology.toneRecordBytes = parsed->toneRecordBytes;
    topology.zoneTableOffset = parsed->zoneTableOffset;
    topology.zoneRecordBytes = parsed->zoneRecordBytes;
    topology.sampleTableOffset = parsed->sampleTableOffset;
    topology.sampleRecordBytes = parsed->sampleRecordBytes;
    topology.variationTablePresent = true;
    topology.variationMappedCount = static_cast<std::uint16_t>(selected.programs.size());
    topology.variationToneIndices = parsed->variationToneIndices;
    topology.tones.resize(selected.toneCount);
    topology.zones.resize(selected.zoneCount);
    topology.samples.resize(sampleCount);
    for (const auto& program : selected.programs) {
        topology.tones[program.tone] = std::move(parsed->tones[program.tone]);
        topology.zones[program.zone] = std::move(parsed->zones[program.zone]);
    }
    for (const auto sample : selected.samples) topology.samples[sample] = parsed->samples[sample];
    return topology;
}

void verifyOwnerInputs(std::span<const native::RomFingerprint> fingerprints)
{
    require(fingerprints.size() == 4);
    const auto contains = [&](native::RomRole role, std::uint64_t size, std::string_view sha) {
        const auto digest = native::Sha256Digest::fromHex(sha);
        return std::ranges::any_of(fingerprints, [&](const auto& id) {
            return id.role == role && id.size == size && id.sha256 == digest;
        });
    };
    for (const auto& profile : vsc::vsc32Profiles())
        require(contains(native::RomRole::wave, profile.sourceBytes, profile.sha256));
    require(contains(native::RomRole::firmware, driverSize, driverDigest));
}

void writeFullProfile(Writer& writer, const Bank& bank, const vsc::Vsc32ProfileDescriptor& profile)
{
    const auto& topology = bank.topology;
    require(bank.profile == profile.profile && bank.definition.size() == profile.definitionBytes &&
            bank.pcm.size() == profile.pcmSampleValues &&
            topology.variationTablePresent && topology.drumProgramTablePresent &&
            bank.drumDefinitionsPresent && bank.drumDefinitionsOwnerDerived &&
            topology.zones.size() == zoneCount &&
            topology.samples.size() == nativeSampleCounts[static_cast<std::size_t>(profile.profile)] &&
            !topology.tones.empty() && topology.tones.size() <= (zoneOffset - toneOffset) / toneBytes);
    writer.scalar(static_cast<Index>(topology.tones.size()));
    writer.raw(definitionRecord(bank, toneOffset, topology.tones.size() * toneBytes));
    writer.raw(definitionRecord(bank, zoneOffset, zoneCount * zoneBytes));
    writer.raw(definitionRecord(bank, sampleOffset, topology.samples.size() * sampleBytes));
    writer.raw(definitionRecord(bank, variationOffset, definitionBytes - variationOffset));
    writer.raw(definitionRecord(bank, drumProgramOffset, bank.definition.size() - drumProgramOffset));
}

void readFullProfile(Reader& reader, Bank& bank, const vsc::Vsc32ProfileDescriptor& profile)
{
    // Rebuild only the interpreted spans in the native decoder's scratch
    // layout. Gaps retain zero terminators and are never part of the capsule.
    Index tones{};
    reader.scalar(tones);
    require(tones > 0 && tones <= (zoneOffset - toneOffset) / toneBytes);
    const auto samples = nativeSampleCounts[static_cast<std::size_t>(profile.profile)];
    std::vector<std::byte> definition(profile.definitionBytes);
    std::span<std::byte> scratch(definition);
    reader.raw(scratch.subspan(toneOffset, tones * toneBytes));
    reader.raw(scratch.subspan(zoneOffset, zoneCount * zoneBytes));
    reader.raw(scratch.subspan(sampleOffset, samples * sampleBytes));
    reader.raw(scratch.subspan(variationOffset, definitionBytes - variationOffset));
    reader.raw(scratch.subspan(drumProgramOffset));
    auto topology = vsc::decodeVsc32DefinitionTopology(scratch, profile.pcmSampleValues);
    require(topology.has_value() && topology->tones.size() == tones &&
            topology->samples.size() == samples &&
            topology->variationTablePresent && topology->drumProgramTablePresent &&
            !topology->drumKits.empty());
    const auto kit = topology->drumProgramKitIndices.front();
    const auto& keys = topology->drumKits[kit == 0xffU ? 0U : kit].keys;
    for (std::size_t map = 0; map < Bank::drumDefinitionMapCount; ++map)
        std::ranges::copy(keys, bank.drumDefinitions.begin() + map * Bank::drumDefinitionKeyCount);
    bank.drumDefinitionsPresent = true;
    bank.drumDefinitionsOwnerDerived = true;
    bank.profile = profile.profile;
    bank.topology = std::move(*topology);
}

} // namespace

std::vector<std::byte> encodeVsc32Controls(const native::PreparedModel& model)
{
    verifyOwnerInputs(model.fingerprints());
    const auto banks = vsc::preparedVsc32Banks(model);
    require(banks.size() == profiles.size());

    Writer writer;
    writer.raw(std::as_bytes(std::span(signature)));
    const auto identity = native::Sha256Digest::fromHex(controlMapSha256);
    writer.raw(std::as_bytes(std::span(identity.bytes)));

    const auto tables = encodeDriverTables(banks.front());
    writer.raw(tables);
    for (std::size_t index = 0; index < profiles.size(); ++index) {
        const auto& bank = banks[index];
        require(bank.profile == vsc::vsc32Profiles()[index].profile &&
                bank.definition.size() == vsc::vsc32Profiles()[index].definitionBytes &&
                bank.pcm.size() == vsc::vsc32Profiles()[index].pcmSampleValues &&
                encodeDriverTables(bank) == tables);
        writeProfile(writer, bank, profiles[index]);
    }
    return std::move(writer.bytes);
}

std::optional<std::vector<Bank>> decodeVsc32Controls(std::span<const std::byte> bytes)
{
    try {
        Reader reader(bytes);
        require(std::ranges::equal(reader.take(signature.size()), std::as_bytes(std::span(signature))));
        const auto identity = native::Sha256Digest::fromHex(controlMapSha256);
        require(std::ranges::equal(reader.take(identity.bytes.size()),
                                  std::as_bytes(std::span(identity.bytes))));
        const auto tables = readDriverTables(reader);
        std::vector<Bank> banks;
        banks.reserve(profiles.size());
        for (std::size_t index = 0; index < profiles.size(); ++index) {
            const auto& profile = vsc::vsc32Profiles()[index];
            auto& bank = banks.emplace_back(tables);
            bank.profile = profile.profile;
            bank.topology = readProfile(reader, profiles[index], profile.pcmSampleValues);
        }
        require(reader.rest.empty());
        return banks;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

std::vector<std::byte> encodeVsc32FullControls(const native::PreparedModel& model)
{
    verifyOwnerInputs(model.fingerprints());
    const auto banks = vsc::preparedVsc32Banks(model);
    const auto specifications = vsc::vsc32Profiles();
    require(banks.size() == specifications.size() && banks.size() == std::size(nativeSampleCounts));

    Writer writer;
    writer.raw(std::as_bytes(std::span(fullSignature)));
    const auto identity = native::Sha256Digest::fromHex(fullControlMapSha256);
    writer.raw(std::as_bytes(std::span(identity.bytes)));
    const auto tables = encodeDriverTables(banks.front());
    writer.raw(tables);
    for (std::size_t index = 0; index < banks.size(); ++index) {
        require(encodeDriverTables(banks[index]) == tables);
        writeFullProfile(writer, banks[index], specifications[index]);
    }
    require(writer.bytes.size() <= maxFullControlBytes);
    return std::move(writer.bytes);
}

std::optional<std::vector<Bank>> decodeVsc32FullControls(std::span<const std::byte> bytes)
{
    try {
        require(bytes.size() <= maxFullControlBytes);
        Reader reader(bytes);
        const auto identity = native::Sha256Digest::fromHex(fullControlMapSha256);
        require(std::ranges::equal(reader.take(fullSignature.size()), std::as_bytes(std::span(fullSignature))) &&
                std::ranges::equal(reader.take(identity.bytes.size()), std::as_bytes(std::span(identity.bytes))));
        const auto tables = readDriverTables(reader);
        const auto specifications = vsc::vsc32Profiles();
        require(specifications.size() == std::size(nativeSampleCounts));
        std::vector<Bank> banks;
        banks.reserve(specifications.size());
        for (const auto& profile : specifications)
            readFullProfile(reader, banks.emplace_back(tables), profile);
        require(reader.rest.empty());
        return banks;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

} // namespace qnd::vsc32

