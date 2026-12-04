#include "CanvasControlCodec.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace gehenna::adel::backends {
namespace {

constexpr std::string_view magic = "QNDCCTRL";
constexpr std::uint16_t version = 2;
// The original Studio renderer receives one pitch lattice unit per 0.1 cent.
constexpr double pitchUnitsPerOctave = 12000.0;
constexpr std::int32_t nativePitchCode = std::numeric_limits<std::int32_t>::min();
constexpr std::int32_t minStudioPitchCode = -288000;
constexpr std::int32_t maxStudioPitchCode = 144000;
constexpr std::size_t maxPatches = 6;
constexpr std::size_t maxWaves = 72;
constexpr std::uint32_t maxWaveFrames = 1048576;
constexpr std::uint32_t maxTotalFrames = 2000000;
constexpr std::size_t acceptedKeyRateCount = 32768;
static_assert(sizeof(float) == 4 && sizeof(double) == 8
              && std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);

void require(bool ok, const char* detail)
{
    if (!ok) throw std::invalid_argument(detail);
}

struct Writer {
    static constexpr bool reading = false;
    std::vector<std::byte> bytes;

    template<class Wire, class T>
    void transfer(const T& value)
    {
        std::uint64_t bits{};
        if constexpr (std::is_same_v<Wire, float>) {
            bits = std::bit_cast<std::uint32_t>(float(value));
        } else {
            if constexpr (!std::is_same_v<Wire, std::remove_cv_t<T>>)
                require(std::in_range<Wire>(value), "Canvas control exceeds its wire field.");
            bits = static_cast<std::make_unsigned_t<Wire>>(value);
        }
        for (unsigned shift = 0; shift < sizeof(Wire) * 8U; shift += 8U)
            bytes.push_back(std::byte((bits >> shift) & 0xffU));
    }

    void fixed(std::uint8_t byte) { transfer<std::uint8_t>(byte); }
};

struct Reader {
    static constexpr bool reading = true;
    std::span<const std::byte> bytes;
    std::size_t position{};

    template<class Wire, class T>
    void transfer(T& value)
    {
        require(sizeof(Wire) <= bytes.size() - position, "Truncated Canvas control capsule.");
        std::uint64_t bits{};
        for (unsigned shift = 0; shift < sizeof(Wire) * 8U; shift += 8U)
            bits |= std::uint64_t(std::to_integer<std::uint8_t>(bytes[position++])) << shift;
        if constexpr (std::is_same_v<Wire, float>) {
            value = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
        } else {
            value = std::bit_cast<Wire>(static_cast<std::make_unsigned_t<Wire>>(bits));
        }
    }

    void fixed(std::uint8_t byte)
    {
        std::uint8_t actual{};
        transfer<std::uint8_t>(actual);
        require(byte == actual, "Canvas capsule format or source identity changed.");
    }
};

template<class Archive, class Value>
void field(Archive& archive, Value& value)
{
    using T = std::remove_cv_t<Value>;
    if constexpr (std::is_enum_v<T>) {
        std::underlying_type_t<T> encoded{};
        if constexpr (!Archive::reading) encoded = static_cast<decltype(encoded)>(value);
        archive.template transfer<decltype(encoded)>(encoded);
        if constexpr (Archive::reading) value = static_cast<T>(encoded);
    } else if constexpr (std::is_same_v<T, bool>) {
        std::uint8_t encoded{};
        if constexpr (!Archive::reading) encoded = value ? 1 : 0;
        archive.template transfer<std::uint8_t>(encoded);
        if constexpr (Archive::reading) {
            require(encoded <= 1, "Invalid Canvas control flag.");
            value = encoded != 0;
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

constexpr std::uint8_t hexValue(char digit)
{
    return static_cast<std::uint8_t>(digit <= '9' ? digit - '0' : digit - 'a' + 10);
}

template<class Archive>
void header(Archive& archive)
{
    for (const char byte : magic) archive.fixed(static_cast<std::uint8_t>(byte));
    archive.fixed(std::uint8_t(version & 0xffU));
    archive.fixed(std::uint8_t(version >> 8U));
    for (std::size_t i = 0; i < canvasControlSourceSha256.size(); i += 2U)
        archive.fixed(std::uint8_t(hexValue(canvasControlSourceSha256[i]) * 16U
                                  + hexValue(canvasControlSourceSha256[i + 1U])));
}

template<class Archive, class Model>
void roster(Archive& archive, Model& model)
{
    std::uint8_t patchCount{}, waveCount{};
    if constexpr (!Archive::reading) {
        require(!model.patches.empty() && model.patches.size() <= maxPatches
                && !model.waves.empty() && model.waves.size() <= maxWaves,
                "Canvas control roster is outside its bounded extent.");
        patchCount = static_cast<std::uint8_t>(model.patches.size());
        waveCount = static_cast<std::uint8_t>(model.waves.size());
    }
    fields(archive, patchCount, waveCount);
    if constexpr (Archive::reading) {
        require(patchCount > 0 && patchCount <= maxPatches && waveCount > 0 && waveCount <= maxWaves,
                "Canvas control roster is outside its bounded extent.");
        model.patches.resize(patchCount);
        model.waves.resize(waveCount);
    }
}

template<class Archive, class Kernel>
void interpolation(Archive& archive, Kernel& kernel)
{
    for (auto& row : kernel.phases) numbers<float>(archive, row);
    if constexpr (Archive::reading) kernel.error = Sc88DryInterpolationKernelError::none;
}

template<class Archive, class Tva>
void acceptedTva(Archive& archive, Tva& tva)
{
    numbers<std::uint8_t>(archive, tva.rateKey);
    numbers<std::uint8_t>(archive, tva.releaseKey);
    numbers<std::uint8_t>(archive, tva.levelKey);
    numbers<std::uint16_t>(archive, tva.shape);
    numbers<std::uint8_t>(archive, tva.velocityCurve);
}

template<class Archive, class Filter>
void acceptedScva(Archive& archive, Filter& filter)
{
    if constexpr (Archive::reading) filter.acceptedKeyRate.resize(acceptedKeyRateCount);
    numbers<std::uint8_t>(archive, filter.acceptedKeyRate);
    if constexpr (Archive::reading)
        std::copy_n(filter.acceptedKeyRate.begin(), filter.keyRate.size(), filter.keyRate.begin());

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
        filter.lfoRatesPresent = true;
        auto tva = std::make_shared<qnd::ScvaTvaTables>();
        acceptedTva(archive, *tva);
        filter.tva = std::move(tva);
    } else {
        acceptedTva(archive, *filter.tva);
    }
}

template<class Archive, class Tables>
void referenceTables(Archive& archive, Tables& tables)
{
    numbers<std::uint16_t>(archive, tables.levelCurve);
    numbers<std::uint16_t>(archive, tables.amplitudeHigh);
    numbers<std::uint16_t>(archive, tables.amplitudeLow);
    numbers<std::uint16_t>(archive, tables.rateCurve);
    numbers<std::uint8_t>(archive, tables.velocityCrossfade);
    acceptedScva(archive, tables.qndScva);
}

template<class Archive, class Pitch>
void pitch(Archive& archive, Pitch& value)
{
    fields(archive, value.midiNote, value.sampleRootKey, value.descriptorInitialPitchQ14,
        value.descriptorSustainPitchQ14, value.partialFinePitchQ14, value.partialKeyFollowQ14,
        value.partialCoarsePitchSemitones, value.unconsumedZonePitchRatioDelta,
        value.unconsumedTonePitchCurve);
}

double pitchFromCode(std::int32_t code)
{
    require(code == nativePitchCode || (code >= minStudioPitchCode && code <= maxStudioPitchCode),
            "Canvas Studio pitch code is outside its range.");
    if (code == nativePitchCode) return 0.0;
    // Match prepareSccoreReference, with one local binary64 division.
    return std::exp2(static_cast<double>(code) / pitchUnitsPerOctave);
}

std::int32_t pitchCode(double ratio)
{
    if (std::bit_cast<std::uint64_t>(ratio) == 0U) return nativePitchCode;
    require(std::isfinite(ratio) && ratio > 0.0, "Invalid direct Canvas pitch ratio.");
    const double approximate = std::log2(ratio) * pitchUnitsPerOctave;
    require(approximate >= double(minStudioPitchCode) - .5
            && approximate <= double(maxStudioPitchCode) + .5,
            "Canvas Studio pitch ratio is outside the source lattice.");
    const auto code = static_cast<std::int32_t>(std::llround(approximate));
    require(std::bit_cast<std::uint64_t>(pitchFromCode(code)) == std::bit_cast<std::uint64_t>(ratio),
            "Canvas Studio pitch ratio does not reconstruct exactly on this producer.");
    return code;
}

template<class Archive, class Ratio>
void directPitch(Archive& archive, Ratio& ratio)
{
    std::int32_t code{};
    if constexpr (!Archive::reading) code = pitchCode(ratio);
    field(archive, code);
    if constexpr (Archive::reading) ratio = pitchFromCode(code);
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

template<class Archive, class Partial>
void partial(Archive& archive, Partial& p)
{
    forensics(archive, p.forensics);
    fields(archive, p.rawToneCommonLevel, p.source, p.sccoreToneLevel);
    numbers<std::uint8_t>(archive, p.sccoreParameters);
    for (auto& note : p.notes) {
        field(archive, note.waveIndex);
        pitch(archive, note.pitch);
        directPitch(archive, note.directInitialPitchRatio);
        directPitch(archive, note.directSustainPitchRatio);
        field(archive, note.zoneLevel);
    }
}

template<class Archive, class Patch>
void patch(Archive& archive, Patch& p)
{
    fields(archive, p.toneMap, p.bankMsb, p.program, p.partialCount,
        p.qndScvaCc1Lfo1RateIndex, p.qndScvaCc1ToneIndex);
    require(p.partialCount >= 1 && p.partialCount <= 2, "Canvas partial count is outside this format.");
    for (std::size_t i = 0; i < p.partialCount; ++i) partial(archive, p.partials[i]);
}

template<class Archive, class Wave>
void wave(Archive& archive, Wave& value)
{
    field(archive, value.frames);
    archive.template transfer<std::uint32_t>(value.loopStartPoint);
    fields(archive, value.loopDeltaSum, value.predictorScale, value.rootKey,
        value.playbackMode, value.absolutePcm);
    archive.template transfer<std::uint32_t>(value.qndVscEnd);
    archive.template transfer<std::uint32_t>(value.qndInitialPoint);
}

template<class Archive, class Model>
void body(Archive& archive, Model& model)
{
    header(archive);
    roster(archive, model);
    interpolation(archive, model.interpolation);
    referenceTables(archive, model.tables);
    for (auto& item : model.patches) patch(archive, item);
    for (auto& item : model.waves) wave(archive, item);
}

template<class... Ranges>
bool allZero(const Ranges&... ranges)
{
    return (std::ranges::all_of(ranges, [](auto entry) { return entry == 0; }) && ...);
}

void validateTables(const SccoreReferenceTables& tables)
{
    const auto& filter = tables.qndScva;
    require(filter.acceptedKeyRate.size() == acceptedKeyRateCount
            && std::ranges::equal(filter.keyRate, std::span(filter.acceptedKeyRate).first(filter.keyRate.size()))
            && filter.lfoRatesPresent && filter.tva, "The accepted Canvas table set is incomplete.");
    require(!filter.tvfReleaseRateKeyPresent && !filter.tvfStabilityLimitPresent && !filter.tvfRampTablesPresent
            && filter.rampZeroOutput == 0.f && filter.rampOutputScale == 0.f
            && allZero(filter.tvfReleaseRateKey, filter.lfoSine, filter.lfoPitchDepths, filter.lfoDelays,
                       filter.lfoWaveMap, filter.lfoWavetable, filter.tvfStabilityLimit,
                       filter.tvfRampRate, filter.tvfRampModeFlags, filter.rampDividerFlags, filter.rampCounterMasks),
            "This Canvas format uses the accepted tables only.");
    const auto& tva = *filter.tva;
    require(!tva.levelTablesPresent && allZero(tva.levelCurve, tva.amplitudeHigh, tva.amplitudeLow)
            && tva.shape.front() == 0 && tva.shape.back() == 65535 && std::ranges::is_sorted(tva.shape),
            "The accepted Canvas TVA table set changed.");
    require(filter.exp[0] == 131072 && filter.exp[256] == 262144
            && std::ranges::is_sorted(filter.exp)
            && std::ranges::all_of(filter.exp, [](int x) { return x >= 131072 && x <= 262144; })
            && filter.ceiling[64] == 61440 && filter.rateOut[128] == 256
            && filter.lfoRates[42] == 2752 && filter.lfoRates[43] == 2817 && filter.lfoRates[60] == 3932,
            "The accepted Canvas filter table set changed.");
}

void validateWave(const CanvasControlWave& wave)
{
    const bool looped = wave.playbackMode == Sc88SamplePlaybackMode::forwardLoop
                     || wave.playbackMode == Sc88SamplePlaybackMode::pingPongLoop;
    const bool oneShot = wave.playbackMode == Sc88SamplePlaybackMode::oneShot
                      || wave.playbackMode == Sc88SamplePlaybackMode::reverseOneShot;
    require(wave.frames >= 2 && wave.frames <= maxWaveFrames && wave.rootKey < 128
            && wave.qndInitialPoint < wave.frames && wave.loopStartPoint < wave.frames
            && wave.loopDeltaSum == 0 && (!looped || wave.loopStartPoint + 1 < wave.frames)
            && !wave.absolutePcm && wave.qndVscEnd == 0 && (looped || oneShot)
            && (wave.predictorScale == 1.f / 131072.f || wave.predictorScale == 1.f / 134217728.f),
            "Invalid Canvas playback-wave controls.");
}

bool validVelocityCurve(const std::array<std::uint8_t, 0x6e>& raw)
{
    // The accepted SCCore path indexes sixteen adjacent 128-byte curves.
    // Reversed ranges can address the next row, but never outside the table.
    if (raw[0x4f] <= raw[0x51] || (raw[0x4e] & 15U) != 15U) return true;
    const int low = raw[0x51], high = raw[0x4f];
    for (int velocity = low; velocity <= std::min(high, 127); ++velocity) {
        const int scaled = ((velocity - low) * 256) / (high - low);
        const int index = (low - std::min(127, scaled >> 1)) & 255;
        if (index >= 128) return false;
    }
    return true;
}

void validatePartial(const Sc88DryAlphaPartial& partial, bool sccore,
                     std::span<const CanvasControlWave> waves)
{
    require(partial.qndVscFilter == nullptr && partial.vsc32ToneLevel == 127 && allZero(partial.vsc32Parameters),
            "Canvas controls must not contain Virtual Bank data.");
    if (sccore) {
        const auto& raw = partial.sccoreParameters;
        require(partial.source == Sc88DryAlphaSource::sccoreReference && partial.sccoreToneLevel <= 127
                && raw[0x33] <= 127 && raw[0x53] <= 127 && raw[0x5a] <= 127 && raw[0x5b] <= 127
                && raw[0x5c] <= 127 && raw[0x5d] <= 127 && validVelocityCurve(raw),
                "Canvas Studio partial has out-of-range controls.");
    } else {
        require(partial.source == Sc88DryAlphaSource::nativeSc88 && partial.sccoreToneLevel == 127
                && allZero(partial.sccoreParameters), "88 Series partial contains unexpected Studio controls.");
    }
    const auto validRatio = [sccore](double ratio) {
        return sccore ? std::isfinite(ratio) && ratio > 0.0 && ratio <= 4096.0 : ratio == 0.0;
    };
    for (std::size_t key = 0; key < partial.notes.size(); ++key) {
        const auto& note = partial.notes[key];
        require(note.waveIndex < waves.size() && note.pitch.midiNote == key && note.pitch.sampleRootKey < 128
                && note.zoneLevel < 128 && validRatio(note.directInitialPitchRatio) && validRatio(note.directSustainPitchRatio),
                "A Canvas note references invalid waveform or pitch controls.");
        const auto& selected = waves[note.waveIndex];
        require(sccore ? selected.predictorScale == 1.f / 134217728.f
                       : (selected.predictorScale == 1.f / 131072.f
                          && note.pitch.sampleRootKey == selected.rootKey),
                "A Canvas note does not match its prepared source family.");
    }
}

void validate(const CanvasControlModel& model)
{
    require(model.interpolation.valid(), "The Canvas interpolation kernel is invalid.");
    for (const auto& row : model.interpolation.phases) {
        require(std::ranges::all_of(row, [](float point) { return std::isfinite(point) && std::abs(point) <= 2.f; }),
                "Canvas interpolation has an invalid coefficient.");
    }
    validateTables(model.tables);
    require(!model.waves.empty() && model.waves.size() <= maxWaves
            && !model.patches.empty() && model.patches.size() <= maxPatches,
            "Canvas control roster is outside its bounded extent.");
    std::uint64_t totalFrames = 0;
    for (const auto& item : model.waves) {
        validateWave(item);
        totalFrames += item.frames;
    }
    require(totalFrames <= maxTotalFrames, "Canvas source wave extent exceeds the Factory budget.");
    int precedingKey = -1;
    for (const auto& item : model.patches) {
        const auto map = static_cast<std::uint8_t>(item.toneMap);
        const bool sccore = item.toneMap != GsToneMap::sc88;
        const int identity = (int(map) * 128 + item.bankMsb) * 128 + item.program;
        require(map >= 2 && map <= 4 && item.bankMsb < 128 && item.program < 128 && identity > precedingKey
                && item.partialCount >= 1 && item.partialCount <= 2,
                "Canvas addresses are not distinct supported coordinates.");
        precedingKey = identity;
        require(sccore ? item.qndScvaCc1ToneIndex < 2363
                       : item.qndScvaCc1ToneIndex == 0xffffU && item.qndScvaCc1Lfo1RateIndex == 0xffffU,
                "Canvas patch has an invalid modulation identity.");
        for (std::size_t i = 0; i < item.partialCount; ++i)
            validatePartial(item.partials[i], sccore, model.waves);
    }
}
}

CanvasControlModel describeCanvasControls(const Sc88DryInterpolationKernel& interpolation,
    const SccoreReferenceTables& tables, std::span<const Sc88DryAlphaPatch> patches,
    std::span<const QndPlaybackWave> waves)
{
    CanvasControlModel model;
    require(patches.size() <= maxPatches && waves.size() <= maxWaves, "Unbounded Canvas source roster.");
    model.interpolation = interpolation;
    model.tables = tables;
    model.patches.assign(patches.begin(), patches.end());
    model.waves.reserve(waves.size());
    for (const auto& item : waves) {
        require(item.valid() && item.points.size() <= maxWaveFrames, "Invalid source Canvas wave.");
        model.waves.push_back({static_cast<std::uint32_t>(item.points.size()), item.loopStartPoint,
            item.loopDeltaSum, item.predictorScale, item.rootKey, item.playbackMode,
            item.absolutePcm, item.qndVscEnd, item.qndInitialPoint});
    }
    validate(model);
    return model;
}

std::vector<std::byte> encodeCanvasControls(const CanvasControlModel& model)
{
    validate(model);
    Writer writer;
    writer.bytes.reserve(160U * 1024U);
    body(writer, model);
    require(writer.bytes.size() <= maxCanvasControlBytes, "Canvas control capsule exceeds its byte budget.");
    return std::move(writer.bytes);
}

CanvasControlModel decodeCanvasControls(std::span<const std::byte> bytes)
{
    require(bytes.size() <= maxCanvasControlBytes, "Canvas control capsule exceeds its byte budget.");
    Reader reader{bytes};
    CanvasControlModel model;
    body(reader, model);
    require(reader.position == bytes.size(), "Trailing Canvas control bytes.");
    validate(model);
    return model;
}

}
