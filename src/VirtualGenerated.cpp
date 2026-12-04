#include "VirtualGenerated.h"
#include "VirtualFullGeneratedMetadata.h"
#include "VirtualGeneratedMetadata.h"
#include "Vsc32ControlProjection.h"
#include "qnd_vsc32_native/adel/backends/vsc32_backend.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <ostream>
#include <stdexcept>

namespace qnd::virtual_bank {
namespace {
using namespace native;
using namespace native::backends;
using qnd::vsc32::encodeVsc32Controls;
using qnd::vsc32::decodeVsc32Controls;
static_assert(std::string_view{detail::metadataSha256} == qnd::vsc32::controlMapSha256);
static_assert(std::string_view{full_detail::mapSha256} == qnd::vsc32::fullControlMapSha256);

void require(bool condition, const char* message) {
    if (!condition)
        throw std::invalid_argument(message);
}

void verifyTopology(std::span<const Vsc32PreparedBank> banks) {
    require(banks.size() == 3, "The Virtual Bank requires three exact profiles.");
    for (size_t p = 0; p < banks.size(); ++p)
        require(static_cast<size_t>(banks[p].profile) == p, "The Virtual Bank profile order changed.");

    for (const auto& patch : detail::patches) {
        const auto& topology = banks[patch.profile].topology;
        require(topology.variationTablePresent &&
                    topology.variationToneIndices[patch.bank * 128 + patch.program] == patch.tone &&
                    patch.tone < topology.tones.size(), "A verified Virtual Bank patch is missing.");
        const auto& tone = topology.tones[patch.tone];
        require(tone.partialMask == 1, "A verified Virtual Bank partial changed.");
        for (const auto& zone : patch.zones) {
            const auto& wave = detail::waves[zone.asset];
            const auto& partial = tone.partials[zone.partial];
            require(zone.sample < topology.samples.size() && wave.profile == patch.profile &&
                        partial.zoneIndex == zone.zone && std::max(1U, unsigned(partial.lower)) == zone.velocityLow &&
                        std::min(127U, unsigned(partial.upper)) == zone.velocityHigh,
                    "The Virtual Bank zone or velocity response changed.");
            const auto& d = topology.samples[zone.sample];
            require(d.pcmOffset == wave.offset && d.sampleLength == wave.frames &&
                        d.attackEnd == zone.attackEnd && d.loopMode == zone.loopMode &&
                        d.loopLength == wave.loopEnd - wave.loopStart && d.rootKey == zone.rootKey &&
                        d.pitch == zone.pitchWord && d.fineVolume == zone.fineVolumeWord && d.gainByte0 == zone.gainByte,
                    "A Virtual Bank sample descriptor differs from the verified map.");
            for (auto key = zone.keyLow; key <= zone.keyHigh; ++key)
                require(vsc32SelectZoneSample(topology, partial, static_cast<uint8_t>(key)) == zone.sample,
                        "A Virtual Bank note differs from its verified sample route.");
        }
    }
}

std::vector<RomFingerprint> expectedSources() {
    std::vector<RomFingerprint> sources;
    for (const auto& profile : vsc32Profiles())
        sources.push_back({"Virtual Bank " + std::to_string(static_cast<unsigned>(profile.profile) + 1),
                           RomRole::wave, profile.sourceBytes, Sha256Digest::fromHex(profile.sha256),
                           EvidenceClass::softwareReference});
    sources.push_back({"Virtual Bank control data", RomRole::firmware, 974114U,
        Sha256Digest::fromHex("c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439"),
        EvidenceClass::softwareReference});
    return sources;
}

void write32(std::ostream& output, uint32_t value) {
    const std::array bytes{static_cast<char>(value), static_cast<char>(value >> 8),
                           static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
    output.write(bytes.data(), bytes.size());
}

void verifyFullTopology(std::span<const Vsc32PreparedBank> banks) {
    require(banks.size() == 3, "The full Virtual Bank requires three exact profiles.");
    for (size_t index = 0; index < banks.size(); ++index)
        require(static_cast<size_t>(banks[index].profile) == index, "The Virtual Bank profile order changed.");
    for (const auto& binding : full_detail::bindings) {
        const auto& topology = banks[binding.profile].topology;
        require(binding.sample < topology.samples.size(), "A Virtual Bank sample descriptor is missing.");
        const auto& sample = topology.samples[binding.sample];
        const auto& wave = full_detail::waves[binding.asset];
        require(sample.sampleLength == wave.frames && sample.loopLength == wave.loopLength &&
                    sample.loopMode == wave.loopMode && sample.attackEnd == 0,
                "A Virtual Bank sample differs from the qualified geometry.");
    }
    for (const auto& route : full_detail::routes) {
        const auto& topology = banks[route.profile].topology;
        if (route.kit) {
            require(topology.drumProgramTablePresent &&
                        topology.drumProgramKitIndices[route.program] < topology.drumKits.size(),
                    "A verified Virtual Bank kit is missing.");
        } else {
            require(topology.variationTablePresent &&
                        topology.variationToneIndices[route.bank * 128 + route.program] < topology.tones.size(),
                    "A verified Virtual Bank variation is missing.");
        }
    }
}

void writeFullProjection(std::ostream& output, const native::PreparedModel& model, ProjectionPart part) {
    const auto banks = preparedVsc32Banks(model);
    verifyFullTopology(banks);
    if (part == ProjectionPart::fullControls) {
        const auto encoded = qnd::vsc32::encodeVsc32FullControls(model);
        require(native::sha256(encoded).hex() == qnd::vsc32::fullControlPayloadSha256,
                "The full Virtual Bank controls differ from the qualified source.");
        output.write(reinterpret_cast<const char*>(encoded.data()), encoded.size());
        return;
    }
    output.write("QNDVRAW2", 8);
    write32(output, static_cast<uint32_t>(full_detail::waves.size()));
    for (const auto& wave : full_detail::waves) {
        const auto& bank = banks[wave.profile];
        const auto& descriptor = bank.topology.samples[wave.sample];
        require(size_t(descriptor.pcmOffset) + wave.frames <= bank.pcm.size(),
                "A Virtual Bank waveform has an invalid source extent.");
        write32(output, wave.profile);
        write32(output, wave.sample);
        write32(output, descriptor.pcmOffset);
        write32(output, descriptor.sampleLength);
        write32(output, descriptor.loopLength);
        write32(output, descriptor.loopMode);
        write32(output, descriptor.attackEnd);
        output.write(reinterpret_cast<const char*>(bank.pcm.data() + descriptor.pcmOffset), wave.frames);
    }
}

void prepareRenderer(PreparedFactory& result, std::vector<Vsc32PreparedBank> banks,
                     const native::Sha256Digest& cacheIdentity,
                     std::span<const std::byte> driverVoiceTables, std::span<const std::byte> driverSystemTables) {
    std::shared_ptr<const Vsc32DriverVoiceTables> verifiedVoiceTables;
    if (!driverVoiceTables.empty()) {
        auto decoded = decodeVsc32DriverVoiceTables(driverVoiceTables);
        require(decoded.has_value(), "Virtual Bank driver tables differ from the verified projection.");
        verifiedVoiceTables = std::make_shared<const Vsc32DriverVoiceTables>(std::move(*decoded));
    }
    std::shared_ptr<const Vsc32DriverSystemTables> verifiedSystemTables;
    if (!driverSystemTables.empty()) {
        auto decoded = decodeVsc32DriverSystemTables(driverSystemTables);
        require(decoded.has_value(), "Virtual Bank system tables differ from the verified projection.");
        verifiedSystemTables = std::make_shared<const Vsc32DriverSystemTables>(std::move(*decoded));
    }
    for (size_t index = 0; index < banks.size(); ++index) {
        auto& bank = banks[index];
        require(bank.pcm.empty(), "Virtual Bank controls contained unexpected source samples.");
        bank.driverVoiceTables = verifiedVoiceTables;
        bank.driverSystemTables = verifiedSystemTables;
        result.topology[index] = bank.topology;
    }
    result.backend = createVsc32Backend();
    auto model = prepareGeneratedVsc32(result.backend->descriptor(), std::move(banks),
                                       Vsc32Profile::sc88pro, expectedSources(), cacheIdentity);
    if (!model)
        throw std::runtime_error("Virtual Bank playback preparation rejected: " + model.error);
    auto validation = result.backend->createInstance(*model.model, 44100., 128);
    if (!validation) {
        const auto message = "Virtual Bank renderer rejected the prepared library: " + validation.error;
#if defined(QND_VSC_OWNER_VOICE_TABLES)
        if ((driverVoiceTables.empty() &&
             validation.error == "Virtual Bank requires verified owner driver voice tables. Run Setup again.") ||
            (driverSystemTables.empty() &&
             validation.error == "Virtual Bank requires verified owner driver system tables. Run Setup again."))
            throw MissingDriverTables(message);
#endif
        throw std::runtime_error(message);
    }
    result.model = std::move(model.model);
}
}

std::span<const std::string_view> patchIds() noexcept { return detail::ids; }
std::string_view metadataSha256() noexcept { return detail::metadataSha256; }
std::span<const std::string_view> fullPatchIds() noexcept { return full_detail::ids; }
std::string_view fullMetadataSha256() noexcept { return full_detail::metadataSha256; }
std::size_t fullWaveCount() noexcept { return full_detail::waves.size(); }

void writeProjection(std::ostream& output, const native::PreparedModel& model, ProjectionPart part) {
    if (part == ProjectionPart::fullWaves || part == ProjectionPart::fullControls) {
        writeFullProjection(output, model, part);
        if (!output.flush())
            throw std::runtime_error("The full Virtual Bank projection did not complete.");
        return;
    }
    const auto banks = preparedVsc32Banks(model);
    verifyTopology(banks);
    if (part == ProjectionPart::controls) {
        const auto encoded = encodeVsc32Controls(model);
        require(!encoded.empty() && native::sha256(encoded).hex() == qnd::vsc32::controlPayloadSha256,
                "Virtual Bank control projection did not match the verified source.");
        output.write(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    } else {
        output.write("VSCWAVE1", 8);
        write32(output, static_cast<uint32_t>(detail::waves.size()));
        for (const auto& wave : detail::waves) {
            const auto& pcm = banks[wave.profile].pcm;
            require(size_t(wave.offset) + wave.frames <= pcm.size(),
                    "A Virtual Bank waveform has an invalid source extent.");
            write32(output, wave.profile);
            write32(output, wave.offset);
            write32(output, wave.frames);
            output.write(reinterpret_cast<const char*>(pcm.data() + wave.offset), wave.frames);
        }
    }
    if (!output.flush())
        throw std::runtime_error("The Virtual Bank projection did not complete.");
}

PreparedFactory prepareFactory(std::span<const std::byte> controls,
    std::span<const std::span<const float>> waves, const native::Sha256Digest& cacheIdentity,
    std::span<const std::byte> driverVoiceTables, std::span<const std::byte> driverSystemTables) {
    require(native::sha256(controls).hex() == qnd::vsc32::controlPayloadSha256,
            "Virtual Bank controls differ from the verified Factory map.");
    auto banks = decodeVsc32Controls(controls);
    require(banks.has_value() && waves.size() == detail::waves.size(),
            "The complete Virtual Bank control and sample set is required.");
    verifyTopology(*banks);

    for (size_t index = 0; index < waves.size(); ++index) {
        const auto& shape = detail::waves[index];
        const auto& points = waves[index];
        require(points.size() == shape.frames &&
                    std::ranges::all_of(points, [](float sample) { return std::isfinite(sample); }),
                "A Virtual Bank replacement waveform has invalid samples.");
        require(points[shape.loopStart] == points[shape.loopEnd],
                "A Virtual Bank replacement waveform does not close its loop.");
    }

    PreparedFactory result;
    for (auto& bank : *banks)
        bank.generatedPcm.resize(bank.topology.samples.size());
    for (const auto& patch : detail::patches) {
        auto& bank = (*banks)[patch.profile];
        for (const auto& zone : patch.zones) {
            auto& target = bank.generatedPcm[zone.sample];
            if (target.empty())
                target.assign(waves[zone.asset].begin(), waves[zone.asset].end());
        }
    }

    prepareRenderer(result, std::move(*banks), cacheIdentity, driverVoiceTables, driverSystemTables);
    return result;
}

PreparedFactory prepareFullFactory(std::span<const std::byte> controls,
    std::span<const std::span<const float>> waves, const native::Sha256Digest& cacheIdentity,
    std::span<const std::byte> driverVoiceTables, std::span<const std::byte> driverSystemTables) {
    require(controls.size() <= qnd::vsc32::maxFullControlBytes &&
                native::sha256(controls).hex() == qnd::vsc32::fullControlPayloadSha256,
            "The full Virtual Bank controls differ from the qualified source.");
    auto banks = qnd::vsc32::decodeVsc32FullControls(controls);
    require(banks.has_value() && waves.size() == full_detail::waves.size(),
            "The complete Virtual Bank v2 control and sample set is required.");
    verifyFullTopology(*banks);

    std::vector<std::shared_ptr<const std::vector<float>>> shared;
    shared.reserve(waves.size());
    for (size_t index = 0; index < waves.size(); ++index) {
        const auto& shape = full_detail::waves[index];
        const auto points = waves[index];
        require(points.size() == shape.frames &&
                    std::ranges::all_of(points, [](float sample) { return std::isfinite(sample); }),
                "A full Virtual Bank waveform has invalid samples.");
        const size_t boundary = shape.frames - shape.loopLength - 1;
        if (shape.loopMode == 2) {
            require(std::ranges::all_of(points.subspan(boundary + 1), [](float sample) {
                        return std::bit_cast<uint32_t>(sample) == 0;
                    }) && (shape.guardDeltaSigned8 != 0 || points[boundary] == 0.f),
                    "A full Virtual Bank one-shot has an invalid terminal suffix.");
        } else {
            const auto delta = double(points.back()) - points[boundary];
            require(delta == 0. || delta == double(shape.guardDeltaSigned8) / 128.,
                    "A full Virtual Bank waveform differs from its native loop guard.");
        }
        shared.push_back(std::make_shared<const std::vector<float>>(points.begin(), points.end()));
    }
    for (auto& bank : *banks)
        bank.sharedGeneratedPcm.resize(bank.topology.samples.size());
    for (const auto& binding : full_detail::bindings)
        (*banks)[binding.profile].sharedGeneratedPcm[binding.sample] = shared[binding.asset];

    PreparedFactory result;
    prepareRenderer(result, std::move(*banks), cacheIdentity, driverVoiceTables, driverSystemTables);
    return result;
}

}

