#include "CanvasFullControlCodec.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace gehenna::adel::backends {
namespace {

constexpr std::string_view magic = "QNDCFUL2";
constexpr std::size_t maxAssets = 5602, maxMelodicWaves = 4997, maxKitWaves = 605;
constexpr std::size_t maxPatches = 2838, maxTones = 2363, maxKits = 89;
constexpr std::size_t maxKitWaveRecord = 4259, maxKitRecord = 88, maxKitName = 12;
constexpr std::uint32_t maxWaveFrames = 1048576;
constexpr std::uint64_t maxAssetFrames = 42000000;
constexpr std::size_t acceptedKeyRateCount = 32768;
constexpr float nativeScale = 1.f / 131072.f, studioScale = 1.f / 134217728.f;
static_assert(sizeof(float) == 4 && sizeof(double) == 8
              && std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);

void require(bool ok, const char* detail)
{
    if (!ok) throw std::invalid_argument(detail);
}

template<class T>
auto toBits(T value)
{
    if constexpr (std::is_same_v<T, float>) return std::bit_cast<std::uint32_t>(value);
    else if constexpr (std::is_same_v<T, double>) return std::bit_cast<std::uint64_t>(value);
    else return static_cast<std::make_unsigned_t<T>>(value);
}

struct Writer {
    static constexpr bool reading = false;
    std::vector<std::byte> bytes;

    template<class Wire, class Value>
    void transfer(const Value& value)
    {
        if constexpr (!std::is_same_v<Wire, Value>)
            require(std::in_range<Wire>(value), "Full Canvas control exceeds its wire field.");
        const auto bits = std::uint64_t(toBits(static_cast<Wire>(value)));
        for (unsigned shift = 0; shift < sizeof(Wire) * 8; shift += 8)
            bytes.push_back(std::byte((bits >> shift) & 0xffU));
    }
};

struct Reader {
    static constexpr bool reading = true;
    std::span<const std::byte> bytes;
    std::size_t position{};

    std::size_t remaining() const noexcept { return bytes.size() - position; }

    template<class Wire, class Value>
    void transfer(Value& value)
    {
        require(sizeof(Wire) <= remaining(), "Truncated full Canvas controls.");
        std::uint64_t bits{};
        for (unsigned shift = 0; shift < sizeof(Wire) * 8; shift += 8)
            bits |= std::uint64_t(std::to_integer<unsigned char>(bytes[position++])) << shift;
        value = std::bit_cast<Wire>(static_cast<decltype(toBits(Wire{}))>(bits));
    }
};

template<class Archive, class Value>
void field(Archive& archive, Value& value)
{
    using T = std::remove_cv_t<Value>;
    if constexpr (std::is_enum_v<T>) {
        std::underlying_type_t<T> raw{};
        if constexpr (!Archive::reading) raw = static_cast<decltype(raw)>(value);
        archive.template transfer<decltype(raw)>(raw);
        if constexpr (Archive::reading) value = static_cast<T>(raw);
    } else if constexpr (std::is_same_v<T, bool>) {
        std::uint8_t raw{};
        if constexpr (!Archive::reading) raw = value ? 1 : 0;
        archive.template transfer<std::uint8_t>(raw);
        if constexpr (Archive::reading) {
            require(raw <= 1, "Invalid full Canvas flag.");
            value = raw != 0;
        }
    } else {
        archive.template transfer<T>(value);
    }
}

template<class Archive, class... Values>
void fields(Archive& archive, Values&... values)
{
    (field(archive, values), ...);
}

template<class Wire, class Archive, class Range>
void numbers(Archive& archive, Range& range)
{
    for (auto& value : range) archive.template transfer<Wire>(value);
}

template<class Archive, class Range>
void count(Archive& archive, Range& range, std::size_t maximum, std::size_t minimumRecord)
{
    std::uint32_t size{};
    if constexpr (!Archive::reading) {
        require(!range.empty() && range.size() <= maximum, "Invalid full Canvas roster size.");
        size = static_cast<std::uint32_t>(range.size());
    }
    field(archive, size);
    if constexpr (Archive::reading) {
        require(size > 0 && size <= maximum && size <= archive.remaining() / minimumRecord,
                "Invalid full Canvas roster extent.");
        range.resize(size);
    }
}

template<class Archive, class Kernel>
void interpolation(Archive& archive, Kernel& kernel)
{
    for (auto& row : kernel.phases) numbers<float>(archive, row);
    if constexpr (Archive::reading) kernel.error = Sc88DryInterpolationKernelError::none;
}

template<class Archive, class Tva>
void tvaTables(Archive& archive, Tva& tva)
{
    numbers<std::uint8_t>(archive, tva.rateKey);
    numbers<std::uint8_t>(archive, tva.releaseKey);
    numbers<std::uint8_t>(archive, tva.levelKey);
    numbers<std::uint16_t>(archive, tva.shape);
    numbers<std::uint8_t>(archive, tva.velocityCurve);
}

template<class Archive, class Tables>
void referenceTables(Archive& archive, Tables& tables)
{
    numbers<std::uint16_t>(archive, tables.levelCurve);
    numbers<std::uint16_t>(archive, tables.amplitudeHigh);
    numbers<std::uint16_t>(archive, tables.amplitudeLow);
    numbers<std::uint16_t>(archive, tables.rateCurve);
    numbers<std::uint8_t>(archive, tables.velocityCrossfade);

    auto& filter = tables.qndScva;
    if constexpr (Archive::reading) filter.acceptedKeyRate.resize(acceptedKeyRateCount);
    numbers<std::uint8_t>(archive, filter.acceptedKeyRate);
    numbers<std::int16_t>(archive, filter.keyDepth);
    numbers<std::uint16_t>(archive, filter.lfoRates);
    numbers<std::uint16_t>(archive, filter.rates);
    numbers<std::uint16_t>(archive, filter.ceiling);
    numbers<std::uint16_t>(archive, filter.warp);
    numbers<std::uint8_t>(archive, filter.scale);
    numbers<std::uint8_t>(archive, filter.shape);
    numbers<std::uint16_t>(archive, filter.depth);
    numbers<std::int16_t>(archive, filter.reso);
    numbers<std::uint16_t>(archive, filter.qLp);
    numbers<std::uint16_t>(archive, filter.qT6);
    numbers<std::uint16_t>(archive, filter.rateOut);
    numbers<std::int32_t>(archive, filter.exp);
    numbers<std::int32_t>(archive, filter.types);
    if constexpr (Archive::reading) {
        std::copy_n(filter.acceptedKeyRate.begin(), filter.keyRate.size(), filter.keyRate.begin());
        filter.lfoRatesPresent = true;
        auto tva = std::make_shared<qnd::ScvaTvaTables>();
        tvaTables(archive, *tva);
        filter.tva = std::move(tva);
    } else {
        tvaTables(archive, *filter.tva);
    }
}

template<class Archive, class Forensics>
void forensics(Archive& archive, Forensics& p)
{
    fields(archive, p.pan, p.rawLfo2Waveform, p.rawLfo2Rate, p.rawLfo2Delay, p.rawLfo2Fade,
        p.rawFinePitch, p.rawRandomPitch, p.rawPitchKeyFollow, p.coarsePitch,
        p.rawPitchLfo1Depth, p.rawPitchLfo2Depth, p.rawPitchEnvelopeDepth);
    numbers<std::uint16_t>(archive, p.rawPitchEnvelopeLevels);
    numbers<std::uint8_t>(archive, p.rawPitchEnvelopeTimes);
    fields(archive, p.rawPitchTimeKeyFollowT1T4, p.rawPitchTimeKeyFollowT5,
        p.rawPitchEnvelopeVelocity, p.rawPitchEnvelopeTimeVelocity);
    fields(archive, p.rawTvfVelocityCurve, p.rawTvfBaseCutoff, p.rawTvfResonance, p.rawTvfType,
        p.rawTvfKeyCurve, p.rawTvfKeyFollow, p.rawTvfLfo1Depth, p.rawTvfLfo2Depth,
        p.rawTvfEnvelopeDepth);
    numbers<std::uint16_t>(archive, p.rawTvfEnvelopeLevels);
    numbers<std::uint8_t>(archive, p.rawTvfEnvelopeTimes);
    fields(archive, p.rawTvfTimeKeyFollowT1T4, p.rawTvfTimeKeyFollowT5, p.rawTvfCutoffVelocity,
        p.rawTvfTimeVelocityT1T2, p.rawTvfTimeVelocityT3T5);
    fields(archive, p.rawTvaVelocityCurve, p.rawTvaLevel, p.rawTvaBiasPoint, p.rawTvaBiasLevel,
        p.rawTvaLfo1Depth, p.rawTvaLfo2Depth);
    numbers<std::uint16_t>(archive, p.rawTvaEnvelopeLevels);
    numbers<std::uint8_t>(archive, p.rawTvaEnvelopeTimes);
    numbers<std::uint8_t>(archive, p.rawTvaEnvelopeShapes);
    fields(archive, p.rawTvaTimeKeyFollowT1T4, p.rawTvaTimeKeyFollowT5, p.rawTvaTimeVelocityT1T2,
        p.rawTvaTimeVelocityT3T5, p.rawTrailer);
}

template<class Archive, class Patch>
void patch(Archive& archive, Patch& p)
{
    fields(archive, p.toneMap, p.bankMsb, p.program, p.partialCount,
        p.qndScvaCc1Lfo1RateIndex, p.qndScvaCc1ToneIndex);
    require(p.partialCount >= 1 && p.partialCount <= p.partials.size(), "Invalid full Canvas partial count.");
    for (std::size_t index = 0; index < p.partialCount; ++index) {
        auto& partial = p.partials[index];
        forensics(archive, partial.forensics);
        fields(archive, partial.rawToneCommonLevel, partial.source, partial.sccoreToneLevel);
        numbers<std::uint8_t>(archive, partial.sccoreParameters);
        for (auto& note : partial.notes) {
            auto& pitch = note.pitch;
            fields(archive, note.waveIndex, pitch.midiNote, pitch.sampleRootKey,
                pitch.descriptorInitialPitchQ14, pitch.descriptorSustainPitchQ14, pitch.partialFinePitchQ14,
                pitch.partialKeyFollowQ14, pitch.partialCoarsePitchSemitones,
                pitch.unconsumedZonePitchRatioDelta, pitch.unconsumedTonePitchCurve,
                note.directInitialPitchRatio, note.directSustainPitchRatio, note.zoneLevel);
        }
    }
}

template<class Archive, class Wave>
void descriptor(Archive& archive, Wave& wave)
{
    auto& g = wave.geometry;
    fields(archive, wave.asset, g.frames);
    archive.template transfer<std::uint32_t>(g.loopStartPoint);
    fields(archive, g.loopDeltaSum, g.predictorScale, g.rootKey, g.playbackMode, g.absolutePcm);
    archive.template transfer<std::uint32_t>(g.qndVscEnd);
    archive.template transfer<std::uint32_t>(g.qndInitialPoint);
}

template<class Archive, class Kit>
void kit(Archive& archive, Kit& value)
{
    fields(archive, value.map, value.program, value.record);
    std::uint8_t nameSize{};
    if constexpr (!Archive::reading) nameSize = static_cast<std::uint8_t>(value.name.size());
    field(archive, nameSize);
    require(nameSize > 0 && nameSize <= maxKitName, "Invalid full Canvas kit name extent.");
    if constexpr (Archive::reading) value.name.resize(nameSize);
    for (auto& character : value.name) {
        std::uint8_t raw{};
        if constexpr (!Archive::reading) raw = static_cast<std::uint8_t>(character);
        field(archive, raw);
        if constexpr (Archive::reading) character = static_cast<char>(raw);
    }
    for (auto& key : value.keys)
        fields(archive, key.tone, key.sourceTone, key.level, key.pitch, key.group, key.pan,
            key.reverb, key.chorus, key.delay, key.receive);
}

template<class Archive, class Model>
void body(Archive& archive, Model& model)
{
    for (auto character : magic) {
        auto raw = static_cast<std::uint8_t>(character);
        field(archive, raw);
        require(raw == static_cast<std::uint8_t>(character), "Unexpected full Canvas control format.");
    }

    interpolation(archive, model.interpolation);
    interpolation(archive, model.kitInterpolation);
    referenceTables(archive, model.melodicTables);
    referenceTables(archive, model.kitTables);

    count(archive, model.assets, maxAssets, 36);
    for (auto& asset : model.assets) {
        field(archive, asset.frames);
        for (auto& byte : asset.sourcePcmSha256) field(archive, byte);
    }

    count(archive, model.melodicWaves, maxMelodicWaves, 35);
    for (auto& wave : model.melodicWaves) descriptor(archive, wave);

    count(archive, model.kitWaves, maxKitWaves, 37);
    if constexpr (Archive::reading) model.kitWaveRecords.resize(model.kitWaves.size());
    for (std::size_t index = 0; index < model.kitWaves.size(); ++index) {
        field(archive, model.kitWaveRecords[index]);
        descriptor(archive, model.kitWaves[index]);
    }

    // One full note table is at least 4 KiB. Check that much before allocating.
    count(archive, model.patches, maxPatches, 4096);
    for (auto& value : model.patches) patch(archive, value);

    count(archive, model.kitTones, maxTones, 4096);
    if constexpr (Archive::reading) model.kitToneRecords.resize(model.kitTones.size());
    for (std::size_t index = 0; index < model.kitTones.size(); ++index) {
        field(archive, model.kitToneRecords[index]);
        patch(archive, model.kitTones[index]);
    }

    count(archive, model.kits, maxKits, 128 * 12);
    for (auto& value : model.kits) kit(archive, value);
}

template<class... Ranges>
bool allZero(const Ranges&... ranges)
{
    return (std::ranges::all_of(ranges, [](auto sample) { return sample == decltype(sample){}; }) && ...);
}

void validateTables(const Sc88DryInterpolationKernel& kernel, const SccoreReferenceTables& tables)
{
    require(kernel.valid(), "Invalid full Canvas interpolation kernel.");
    for (const auto& row : kernel.phases)
        require(std::ranges::all_of(row, [](float value) { return std::isfinite(value) && std::abs(value) <= 2.f; }),
                "Invalid full Canvas interpolation coefficient.");

    const auto& filter = tables.qndScva;
    require(filter.acceptedKeyRate.size() == acceptedKeyRateCount && filter.tva && filter.lfoRatesPresent
            && std::ranges::equal(filter.keyRate, std::span(filter.acceptedKeyRate).first(filter.keyRate.size())),
            "Incomplete full Canvas table set.");
    require(!filter.tvfReleaseRateKeyPresent && !filter.tvfStabilityLimitPresent && !filter.tvfRampTablesPresent
            && filter.rampZeroOutput == 0.f && filter.rampOutputScale == 0.f
            && allZero(filter.tvfReleaseRateKey, filter.lfoSine, filter.lfoPitchDepths, filter.lfoDelays,
                       filter.lfoWaveMap, filter.lfoWavetable, filter.tvfStabilityLimit, filter.tvfRampRate,
                       filter.tvfRampModeFlags, filter.rampDividerFlags, filter.rampCounterMasks),
            "Full Canvas uses the accepted SCVA table domain.");
    const auto& tva = *filter.tva;
    require(!tva.levelTablesPresent && allZero(tva.levelCurve, tva.amplitudeHigh, tva.amplitudeLow)
            && tva.shape.front() == 0 && tva.shape.back() == 65535 && std::ranges::is_sorted(tva.shape),
            "Invalid full Canvas TVA table set.");
    require(filter.exp.front() == 131072 && filter.exp.back() == 262144 && std::ranges::is_sorted(filter.exp)
            && filter.ceiling[64] == 61440 && filter.rateOut[128] == 256
            && filter.lfoRates[42] == 2752 && filter.lfoRates[43] == 2817 && filter.lfoRates[60] == 3932,
            "Invalid full Canvas filter table set.");
}

bool looped(const CanvasControlWave& wave)
{
    return wave.playbackMode == Sc88SamplePlaybackMode::forwardLoop
        || wave.playbackMode == Sc88SamplePlaybackMode::pingPongLoop;
}

auto pointGeometry(const CanvasControlWave& wave)
{
    return std::tuple(wave.frames, wave.playbackMode, wave.qndInitialPoint,
        looped(wave) ? wave.loopStartPoint : std::size_t{});
}

void validateWaves(const CanvasFullControlModel& model)
{
    std::uint64_t totalFrames = 0;
    for (const auto& asset : model.assets) {
        require(asset.frames >= 2 && asset.frames <= maxWaveFrames && !allZero(asset.sourcePcmSha256),
                "Invalid full Canvas asset identity.");
        totalFrames += asset.frames;
    }
    require(totalFrames <= maxAssetFrames, "Full Canvas asset frames exceed the library budget.");

    std::vector<const CanvasControlWave*> geometry(model.assets.size());
    const auto check = [&](const auto& descriptors, bool drums) {
        for (const auto& descriptor : descriptors) {
            const auto& g = descriptor.geometry;
            const auto index = descriptor.asset;
            const bool shot = g.playbackMode == Sc88SamplePlaybackMode::oneShot
                           || g.playbackMode == Sc88SamplePlaybackMode::reverseOneShot;
            require(index < model.assets.size() && g.frames == model.assets[index].frames
                    && g.rootKey < 128 && g.qndInitialPoint < g.frames && g.loopStartPoint < g.frames
                    && (looped(g) || shot) && !g.absolutePcm && g.qndVscEnd == 0 && g.loopDeltaSum == 0
                    && (g.predictorScale == studioScale || (!drums && g.predictorScale == nativeScale)),
                    "Invalid full Canvas waveform descriptor.");
            if (geometry[index])
                require(pointGeometry(*geometry[index]) == pointGeometry(g), "Conflicting full Canvas asset geometry.");
            geometry[index] = &g;
        }
    };
    check(model.melodicWaves, false);
    check(model.kitWaves, true);
    require(std::ranges::find(geometry, nullptr) == geometry.end(), "Unbound full Canvas asset.");
    std::vector<std::size_t> indices(geometry.size());
    std::iota(indices.begin(), indices.end(), std::size_t{});
    const auto identity = [&](std::size_t index) {
        return std::tuple(model.assets[index].sourcePcmSha256, pointGeometry(*geometry[index]));
    };
    std::ranges::sort(indices, {}, identity);
    require(std::ranges::adjacent_find(indices, {}, identity) == indices.end(), "Duplicate full Canvas asset identity.");
}

bool validVelocityCurve(const std::array<std::uint8_t, 0x6e>& raw)
{
    // A reversed velocity range can address the next row but may not pass the
    // final 128-byte curve in the renderer's accepted crossfade table.
    if (raw[0x4f] <= raw[0x51] || (raw[0x4e] & 15U) != 15U) return true;
    const int low = raw[0x51], high = raw[0x4f];
    for (int velocity = low; velocity <= std::min(high, 127); ++velocity) {
        const int scaled = ((velocity - low) * 256) / (high - low);
        if (((low - std::min(127, scaled >> 1)) & 255) >= 128) return false;
    }
    return true;
}

void validatePatch(const Sc88DryAlphaPatch& patch, std::span<const CanvasFullControlWave> waves,
                   bool studio, bool drums)
{
    require(patch.partialCount > 0 && patch.partialCount <= (drums ? 2 : patch.partials.size()),
            "Invalid full Canvas patch partial count.");
    const auto noCc1 = patch.qndScvaCc1ToneIndex == 0xffffU && patch.qndScvaCc1Lfo1RateIndex == 0xffffU;
    require(noCc1 || (studio && !drums && patch.qndScvaCc1ToneIndex < maxTones),
            "Invalid full Canvas modulation identity.");

    bool anyNote = false;
    for (const auto& partial : std::span(patch.partials).first(patch.partialCount)) {
        const auto& raw = partial.sccoreParameters;
        require(!partial.qndVscFilter && partial.vsc32ToneLevel == 127 && allZero(partial.vsc32Parameters),
                "Full Canvas contains non-Canvas partial controls.");
        if (studio) {
            require(partial.source == Sc88DryAlphaSource::sccoreReference && partial.sccoreToneLevel < 128,
                    "Invalid Studio Bank partial source.");
            require(drums ? raw[0x54] < 128 && raw[0x65] < 128 && raw[0x66] < 128
                          : raw[0x53] < 128 && raw[0x5a] < 128 && raw[0x5b] < 128
                            && raw[0x5c] < 128 && raw[0x5d] < 128 && validVelocityCurve(raw),
                    "Out-of-range Studio Bank table selector.");
        } else {
            require(partial.source == Sc88DryAlphaSource::nativeSc88 && partial.sccoreToneLevel == 127 && allZero(raw),
                    "Invalid 88 Series partial source.");
        }

        for (std::size_t key = 0; key < partial.notes.size(); ++key) {
            const auto& note = partial.notes[key];
            require(std::isfinite(note.directInitialPitchRatio) && std::isfinite(note.directSustainPitchRatio),
                    "Non-finite full Canvas pitch ratio.");
            if (!note.valid()) {
                require(!drums, "Unbound full Canvas kit tone.");
                continue;
            }
            anyNote = true;
            require(note.waveIndex < waves.size() && note.zoneLevel < 128 && note.pitch.sampleRootKey < 128
                    && (drums || note.pitch.midiNote == key), "Invalid full Canvas note binding.");
            const auto& wave = waves[note.waveIndex].geometry;
            if (studio) {
                require(wave.predictorScale == studioScale && note.directInitialPitchRatio > 0.0
                        && note.directSustainPitchRatio > 0.0 && note.directInitialPitchRatio <= 4096.0
                        && note.directSustainPitchRatio <= 4096.0, "Invalid Studio Bank note pitch.");
            } else {
                require(wave.predictorScale == nativeScale && note.pitch.sampleRootKey == wave.rootKey
                        && note.directInitialPitchRatio == 0.0 && note.directSustainPitchRatio == 0.0,
                        "Invalid 88 Series note pitch.");
            }
        }
    }
    require(anyNote, "Full Canvas patch has no playable note binding.");
}

template<std::size_t Upper>
void validateRecords(std::span<const std::uint16_t> records, std::size_t expected)
{
    require(records.size() == expected, "Invalid full Canvas kit record count.");
    std::array<bool, Upper> used{};
    for (auto record : records) {
        require(record < used.size() && !used[record], "Invalid full Canvas kit source record.");
        used[record] = true;
    }
}

void validate(const CanvasFullControlModel& model)
{
    const auto sizeIn = [](const auto& list, std::size_t maximum) { return !list.empty() && list.size() <= maximum; };
    require(sizeIn(model.assets, maxAssets) && sizeIn(model.melodicWaves, maxMelodicWaves)
            && sizeIn(model.kitWaves, maxKitWaves) && sizeIn(model.patches, maxPatches)
            && sizeIn(model.kitTones, maxTones) && sizeIn(model.kits, maxKits), "Invalid full Canvas roster.");

    validateTables(model.interpolation, model.melodicTables);
    validateTables(model.kitInterpolation, model.kitTables);
    validateWaves(model);
    validateRecords<maxTones>(model.kitToneRecords, model.kitTones.size());
    validateRecords<maxKitWaveRecord>(model.kitWaveRecords, model.kitWaves.size());

    int previous = -1;
    for (const auto& patch : model.patches) {
        const int map = static_cast<int>(patch.toneMap);
        const int address = (map * 128 + patch.bankMsb) * 128 + patch.program;
        require(map >= 2 && map <= 4 && patch.bankMsb < 128 && patch.program < 128 && address > previous,
                "Full Canvas melodic addresses must be distinct and ordered.");
        previous = address;
        validatePatch(patch, model.melodicWaves, patch.toneMap != GsToneMap::sc88, false);
    }
    for (const auto& tone : model.kitTones) validatePatch(tone, model.kitWaves, true, true);

    std::array<std::array<bool, 128>, 4> selectors{};
    for (const auto& kit : model.kits) {
        require(kit.map > 0 && kit.map <= selectors.size() && kit.program < 128 && kit.record < maxKitRecord
                && !selectors[kit.map - 1][kit.program], "Invalid or duplicate full Canvas kit selector.");
        selectors[kit.map - 1][kit.program] = true;
        require(!kit.name.empty() && kit.name.size() <= maxKitName && std::ranges::all_of(kit.name, [](unsigned char c) {
            return c >= 0x20 && c <= 0x7e;
        }), "Invalid full Canvas kit name.");
        for (const auto& key : kit.keys) {
            require(key.pitch < 128 && key.level < 128 && key.pan < 128 && key.reverb < 128
                    && key.chorus < 128 && key.delay < 128, "Invalid full Canvas kit key controls.");
            require(key.tone == 0xffffU ? key.sourceTone == 0xffffU
                    : key.tone < model.kitToneRecords.size() && key.sourceTone == model.kitToneRecords[key.tone],
                    "Invalid full Canvas kit key tone identity.");
        }
    }
}

}

std::vector<std::byte> encodeCanvasFullControls(const CanvasFullControlModel& model)
{
    validate(model);
    Writer writer;
    writer.bytes.reserve(std::min(maxCanvasFullControlBytes, (model.patches.size() + model.kitTones.size()) * 8192));
    body(writer, model);
    require(writer.bytes.size() <= maxCanvasFullControlBytes, "Full Canvas controls exceed their byte budget.");
    return std::move(writer.bytes);
}

CanvasFullControlModel decodeCanvasFullControls(std::span<const std::byte> bytes)
{
    require(bytes.size() <= maxCanvasFullControlBytes, "Full Canvas controls exceed their byte budget.");
    Reader reader{bytes};
    CanvasFullControlModel model;
    body(reader, model);
    require(reader.remaining() == 0, "Trailing full Canvas control bytes.");
    validate(model);
    return model;
}

}
