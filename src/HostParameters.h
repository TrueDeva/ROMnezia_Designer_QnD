// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "EffectsRackControls.h"
#include "PatchControls.h"
#include "ShimmerControls.h"
#include "VelocityCurve.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <utility>

namespace qnd::host {

enum class Control {
    layerGain, layerPan, layerTranspose, layerVelocity, layerMute, layerSolo, layerPolarity,
    layerShape, layerAmount, layerRack,
    masterType, masterAmount, masterRack, masterShimmer,
    outputGain, outputAmp, limiterEnabled, limiterThreshold,
    pitchBend, modWheel, sustain, sostenuto,
    masterEqModel, masterEqControl
};

struct Target {
    Control control;
    int slot = 0;
    int index = 0;
    bool operator==(const Target&) const = default;
};

using Read = float (*)(void*, Target) noexcept;
using Write = void (*)(void*, Target, float) noexcept;

inline constexpr int layerParameterCount = 7 + int(patchControlCount) + layerRackFamilyCount + layerRackControlCount;
inline constexpr int masterParameterCount = 2 + legacyMasterRackControlCount + shimmerControlCount;
inline constexpr int masterParameterBase = 8 * layerParameterCount;
inline constexpr int outputParameterBase = masterParameterBase + 4 * masterParameterCount;
inline constexpr size_t masterEqParameterBase = outputParameterBase + 8;
inline constexpr int masterEqParameterStride = 1 + masterEqControlCount;
inline constexpr size_t parameterCount = masterEqParameterBase + 4 * masterEqParameterStride;
static_assert(masterEqParameterBase == 840);

constexpr size_t parameterIndex(Target target) noexcept {
    const auto [control, slot, index] = target;
    const auto controlIndex = static_cast<int>(control);
    if (controlIndex < 0 || control > Control::masterEqControl) return parameterCount;
    if (control >= Control::masterEqModel) {
        if (slot < 0 || slot >= 4) return parameterCount;
        const auto base = masterEqParameterBase + size_t(slot * masterEqParameterStride);
        if (control == Control::masterEqModel) return base;
        return index >= masterEqOutputControl && index < masterRackControlCount
            ? base + 1 + size_t(index - masterEqOutputControl) : parameterCount;
    }
    if (control <= Control::layerRack) {
        if (slot < 0 || slot >= 8) return parameterCount;
        const int base = slot * layerParameterCount;
        if (control <= Control::layerPolarity) return size_t(base + controlIndex);
        if (control == Control::layerShape)
            return index >= 0 && index < int(patchControlCount) ? size_t(base + 7 + index) : parameterCount;
        int family = index;
        if (control == Control::layerRack) {
            if (index < 0 || index >= layerRackControlCount) return parameterCount;
            family = 2; // Original Chorus Return is declared separately.
            if (index != originalChorusReturnControl)
                for (family = 0; index >= layerRackOffsets[size_t(family)] + layerRackCounts[size_t(family)]; ++family) {}
        }
        if (family < 0 || family >= layerRackFamilyCount) return parameterCount;
        // The Original Chorus Return is declared after the other rack fields,
        // but belongs between Geometry and Echo in the host's parameter tree.
        const int familyBase = base + 7 + int(patchControlCount)
             + layerRackOffsets[size_t(family)] + family + (family > 2 ? 1 : 0);
        if (control == Control::layerAmount) return size_t(familyBase);
        const int offset = index == originalChorusReturnControl ? layerRackCounts[2]
                         : index - layerRackOffsets[size_t(family)];
        return size_t(familyBase + 1 + offset);
    }
    if (control <= Control::masterShimmer) {
        if (slot < 0 || slot >= 4) return parameterCount;
        const int base = masterParameterBase + slot * masterParameterCount;
        switch (control) {
            case Control::masterType: return size_t(base);
            case Control::masterAmount: return size_t(base + 1);
            case Control::masterRack:
                return index >= 0 && index < legacyMasterRackControlCount ? size_t(base + 2 + index) : parameterCount;
            default:
                return index >= 0 && index < shimmerControlCount ? size_t(base + 2 + legacyMasterRackControlCount + index) : parameterCount;
        }
    }
    return size_t(outputParameterBase + controlIndex - int(Control::outputGain));
}

namespace detail {

enum class Curve { linear, skewed, bellQ, detector, velocity, pitch };
enum class Display { numeric, percent, pan, rangePercent, gain, pitch, choice, boolean };

struct Range {
    static constexpr float detectorStart = .03f;

    float minimum, maximum, initial;
    int steps = 0;
    Curve curve = Curve::linear;
    Display display = Display::numeric;
    juce::String unit;
    juce::StringArray choices;
    int decimals = 1;
    double skew = 1.;

    void setSkewForCentre(double centre) noexcept {
        curve = Curve::skewed;
        skew = std::log(.5) / std::log((centre - minimum) / (maximum - minimum));
    }

    float fromNormalized(float value) const noexcept {
        const auto n = std::clamp(value, 0.f, 1.f);
        if (n == 0.f) return minimum;
        if (n == 1.f) return maximum;
        if (curve == Curve::velocity)
            return velocityResponseFromNormalized(n);
        if (curve == Curve::pitch) {
            const auto scale = n <= .5f ? 16384.f : 16382.f;
            return std::round(8192.f + (n - .5f) * scale);
        }
        if (curve == Curve::bellQ) return mitfx::Equalizer::bellQFromNormalized(n);
        if (curve == Curve::detector)
            return n < detectorStart ? 0.f : float(20. * std::pow(60., (double(n) - detectorStart) / (1. - detectorStart)));
        if (curve == Curve::skewed) return float(minimum + (maximum - minimum) * std::exp(std::log(double(n)) / skew));
        const auto actual = minimum + (maximum - minimum) * n;
        return steps > 0 ? std::round(actual) : actual;
    }

    float toNormalized(float value) const noexcept {
        if (curve == Curve::velocity) return normalizedVelocityResponse(value);
        const auto actual = std::clamp(std::isfinite(value) ? value : initial, minimum, maximum);
        if (actual == minimum) return 0.f;
        if (actual == maximum) return 1.f;
        if (curve == Curve::pitch) return .5f + (actual - 8192.f) / (actual <= 8192.f ? 16384.f : 16382.f);
        if (curve == Curve::bellQ) return mitfx::Equalizer::normalizedFromBellQ(actual);
        if (curve == Curve::detector)
            return actual < 20.f ? 0.f : float(detectorStart + (1. - detectorStart) * std::log(double(actual) / 20.) / std::log(60.));
        if (curve == Curve::skewed) return float(std::pow((double(actual) - minimum) / (maximum - minimum), skew));
        const auto snapped = steps > 0 ? std::round(actual) : actual;
        return (snapped - minimum) / (maximum - minimum);
    }
};

inline Range booleanRange(bool initial = false) {
    return {0.f, 1.f, float(initial), 2, Curve::linear, Display::boolean, {}, {"Off", "On"}};
}

inline Range choiceRange(juce::StringArray choices, int initial = 0) {
    const int count = choices.size();
    return {0.f, float(count - 1), float(initial), count, Curve::linear, Display::choice, {}, std::move(choices)};
}

inline juce::String numbered(const char* label, int index) {
    return juce::String(label) + " " + juce::String(index + 1).paddedLeft('0', 2);
}

inline juce::String choiceLabel(const juce::String& label) {
    // Shared descriptors store compact tokens. Keep user-visible wording here.
    constexpr std::pair<std::string_view, std::string_view> names[] {
        {"Graphic8", "Graphic EQ"}, {"Parametric5", "Parametric EQ"}, {"DriveCabinet", "Drive + Cabinet"},
        {"RussianFuzz", "Russian Fuzz"}, {"CharacterChorus", "Geometry Chorus"}, {"TempoEcho", "Tempo Echo"},
        {"Open1x12", "Open 1x12"}, {"Closed2x12", "Closed 2x12"}, {"Stack4x12", "Stack 4x12"},
        {"MorePresence", "More Presence"}, {"WarmCharacter", "Warm Character"}, {"IrregularMotion", "Irregular Motion"},
        {"QuarterStereo", "Quarter Stereo"}, {"DottedPingPong", "Dotted Ping-Pong"}, {"DarkTriplet", "Dark Triplet"},
        {"ManualTempo", "Manual Tempo"}, {"HostTempo", "Host Sync"}, {"PingPong", "Ping-Pong"},
        {"ThirtySecond", "1/32"}, {"Sixteenth", "1/16"}, {"Eighth", "1/8"}, {"Quarter", "1/4"}, {"Half", "1/2"},
        {"Db12", "12 dB/oct"}, {"Db24", "24 dB/oct"}, {"Four", "4:1"}, {"Eight", "8:1"},
        {"Twelve", "12:1"}, {"Twenty", "20:1"}, {"Warble Blue", "Blue"}, {"Warble Purple", "Purple"},
    };
    const std::string_view key(label.toRawUTF8());
    for (const auto& [from, to] : names)
        if (from == key) return juce::String::fromUTF8(to.data(), int(to.size()));
    return label;
}

inline Range rackRange(const RackControlDescriptor& descriptor) {
    if (descriptor.options[0] != '\0') {
        auto choices = juce::StringArray::fromTokens(descriptor.options, "|", "");
        for (auto& item : choices) item = choiceLabel(item);
        return choiceRange(std::move(choices), int(descriptor.defaultValue));
    }
    if (std::string_view(descriptor.unit) == "boolean") return booleanRange(descriptor.defaultValue != 0.f);

    const std::string_view id(descriptor.id);
    Range result {descriptor.minimum, descriptor.maximum, descriptor.defaultValue};
    if (descriptor.logarithmic) result.setSkewForCentre(std::sqrt(double(descriptor.minimum) * descriptor.maximum));
    if (id.starts_with("tone.bell.") && id.ends_with(".q")) result.curve = Curve::bellQ;
    if (id == "fet.sidechain") result.curve = Curve::detector;
    if (id == "warble.speed" || id == "warble.tolerance") {
        result.display = Display::rangePercent;
        result.unit = "%";
    } else if (descriptor.displayScale == 100.f) {
        result.display = Display::percent;
        result.unit = "%";
    } else if (std::string_view unit(descriptor.unit); unit != "normalized" && !unit.starts_with("1..7")) {
        result.unit = unit == "seconds" ? "s" : descriptor.unit;
    }
    if (result.unit == "Hz") result.decimals = 0;
    if (result.unit == "Q") result.decimals = 2;
    return result;
}

inline Range shimmerRange(int control, float initial) {
    if (control == shimmerCharacter) return choiceRange({"Veil", "Halo", "Abyss"});
    Range result {shimmerMinimum[size_t(control)], shimmerMaximum[size_t(control)], initial};
    if (control == shimmerLowCut) {
        result.setSkewForCentre(100.);
        result.unit = "Hz";
        result.decimals = 0;
    } else if (control == shimmerReturn) {
        result.unit = "dB";
    } else {
        result.display = control == shimmerTone ? Display::rangePercent : Display::percent;
        result.unit = "%";
    }
    return result;
}

inline juce::String layerRackName(int control) {
    if (control == originalChorusReturnControl) return "Duet Chorus Return";
    if (control == 40) return "Cabinet Output";
    if (control == 43) return "Fuzz Output";
    return layerRackDescriptors[size_t(control)].name;
}

inline juce::String masterRackName(int control) {
    const auto name = juce::String(masterRackDescriptors[size_t(control)].name);
    if (control == 0) return name;
    return (control == 1 ? "Long Hall " : "FET ") + name;
}

} // namespace detail

class Parameter final : public juce::AudioProcessorParameterWithID {
public:
    Parameter(Target target, juce::String id, juce::String name, detail::Range range,
              void* owner, Read read, Write write)
        : juce::AudioProcessorParameterWithID({std::move(id), 1}, name,
              juce::AudioProcessorParameterWithIDAttributes().withLabel(range.unit)),
          destination(target), values(std::move(range)), context(owner), readValue(read), writeValue(write) {}

    Target target() const noexcept { return destination; }
    float getValue() const override { return values.toNormalized(readValue(context, destination)); }
    float getDefaultValue() const override { return values.toNormalized(values.initial); }
    void setValue(float normalized) override {
        // Incoming host writes travel through the processor's RT path.
        if (std::isfinite(normalized)) writeValue(context, destination, values.fromNormalized(normalized));
    }
    void notifyHostValue() { sendValueChangedMessageToListeners(getValue()); }
    int getNumSteps() const override { return isDiscrete() ? values.steps : juce::AudioProcessorParameter::getNumSteps(); }
    bool isDiscrete() const override { return values.steps != 0; }
    bool isBoolean() const override { return values.display == detail::Display::boolean; }

    juce::String getText(float normalized, int maximumLength) const override {
        using detail::Display;
        const auto actual = values.fromNormalized(std::isfinite(normalized) ? normalized : getDefaultValue());
        juce::String text;
        if (!values.choices.isEmpty()) {
            const int choice = values.curve == detail::Curve::velocity ? velocityResponseIndex(actual) : int(actual);
            text = values.choices[choice];
        } else if (values.display == Display::pan) {
            const auto percent = std::lround(actual * 100.f);
            text = percent == 0 ? juce::String("Centre") : juce::String(percent < 0 ? "L" : "R") + juce::String(std::abs(percent));
        } else if (values.display == Display::pitch) {
            const auto percent = std::lround((actual - 8192.f) * 100.f / (actual < 8192.f ? 8192.f : 8191.f));
            text = actual == 8192.f ? juce::String("Centre") : juce::String(percent) + "%";
        } else if (values.display == Display::gain && actual <= values.minimum) {
            text = "-inf";
        } else if (values.curve == detail::Curve::detector && actual == 0.f) {
            text = "Off";
        } else {
            float displayed = actual;
            if (values.display == Display::percent) displayed = actual * 100.f;
            if (values.display == Display::rangePercent) displayed = values.toNormalized(actual) * 100.f;
            if (destination.control == Control::modWheel) displayed = actual * 100.f / 127.f;
            text = juce::String(displayed, values.decimals);
            if (values.unit.isNotEmpty()) text += (values.unit == "%" ? "" : " ") + values.unit;
        }
        return maximumLength > 0 ? text.substring(0, maximumLength) : text;
    }

    float getValueForText(const juce::String& input) const override {
        using detail::Display;
        auto text = input.trim();
        for (int i = 0; i < values.choices.size(); ++i)
            if (text.equalsIgnoreCase(values.choices[i])) return float(i) / float(values.steps - 1);
        if (values.display == Display::gain && text.equalsIgnoreCase("-inf")) return 0.f;
        if (values.curve == detail::Curve::detector && text.equalsIgnoreCase("Off")) return 0.f;
        if ((values.display == Display::pan || values.display == Display::pitch)
            && (text.equalsIgnoreCase("Centre") || text.equalsIgnoreCase("Center") || text.equalsIgnoreCase("C"))) return .5f;

        float sign = 1.f;
        if (values.display == Display::pan && (text.startsWithIgnoreCase("L") || text.startsWithIgnoreCase("R"))) {
            sign = text.startsWithIgnoreCase("L") ? -1.f : 1.f;
            text = text.substring(1).trimStart();
        }
        const char* start = text.toRawUTF8();
        char* end = nullptr;
        const auto number = std::strtof(start, &end);
        if (end == start || !std::isfinite(number)) return getValue();
        const auto suffix = juce::String::fromUTF8(end).trim();
        if (suffix.isNotEmpty() && !suffix.equalsIgnoreCase(values.unit)) return getValue();
        if (values.display == Display::pitch) return std::clamp(.5f + number / 200.f, 0.f, 1.f);
        if (values.display == Display::pan) return values.toNormalized(sign * number * .01f);
        if (values.display == Display::rangePercent) return std::clamp(number * .01f, 0.f, 1.f);
        if (destination.control == Control::modWheel) return values.toNormalized(number * 1.27f);
        if (values.curve == detail::Curve::velocity) return std::clamp(std::round(number) * .25f, 0.f, 1.f);
        const float actual = values.display == Display::percent ? number * .01f : number;
        return values.toNormalized(actual);
    }

private:
    Target destination;
    detail::Range values;
    void* context;
    Read readValue;
    Write writeValue;
};

using Registry = std::array<Parameter*, parameterCount>;

template <typename ProcessorType>
Registry registerParameters(ProcessorType& processor, void* owner, Read read, Write write) {
    using namespace detail;
    static_assert(ProcessorType::layerCount == 8 && ProcessorType::effectCount == 4);
    Registry registry{};
    size_t constructed = 0;
    const auto group = [](const juce::String& id, const juce::String& name) {
        return std::make_unique<juce::AudioProcessorParameterGroup>("qnd." + id, name, " / ");
    };
    const auto add = [&](juce::AudioProcessorParameterGroup& parent, Target target,
                         const juce::String& id, const juce::String& name, Range range) {
        auto param = std::make_unique<Parameter>(target, "qnd." + id, name, std::move(range), owner, read, write);
        const auto index = parameterIndex(target);
        jassert(index == constructed && index < parameterCount && registry[index] == nullptr);
        registry[index] = param.get();
        ++constructed;
        parent.addChild(std::move(param));
    };
    const Range amount {0.f, 1.f, 0.f, 0, Curve::linear, Display::percent, "%"};
    constexpr std::array familyIds {"tone", "drive", "chorus", "echo", "warble", "octaver"};
    constexpr std::array familyNames {"Tone", "Drive", "Geometry", "Echo", "Warbler", "Octaver"};
    constexpr int tune = ProcessorType::layerTransposeLimit;

    auto layers = group("layers", "Layers");
    for (int slot = 0; slot < ProcessorType::layerCount; ++slot) {
        const auto prefix = "layer." + juce::String(slot + 1);
        auto layer = group(prefix, numbered("Layer", slot));
        add(*layer, {Control::layerGain, slot}, prefix + ".gain", "Volume", {-60.f, 6.f, 0.f, 0, Curve::linear, Display::numeric, "dB"});
        add(*layer, {Control::layerPan, slot}, prefix + ".pan", "Pan", {-1.f, 1.f, 0.f, 0, Curve::linear, Display::pan});
        add(*layer, {Control::layerTranspose, slot}, prefix + ".transpose", "Transpose", {-float(tune), float(tune), 0.f, 2 * tune + 1, Curve::linear, Display::numeric, "st", {}, 0});
        juce::StringArray velocityNames;
        for (const auto& response : velocityResponses) velocityNames.add(response.name);
        add(*layer, {Control::layerVelocity, slot}, prefix + ".velocity", "Velocity Response",
            {-1.f, 1.f, 0.f, int(velocityResponses.size()), Curve::velocity, Display::choice, {}, std::move(velocityNames)});
        add(*layer, {Control::layerMute, slot}, prefix + ".mute", "Mute", booleanRange());
        add(*layer, {Control::layerSolo, slot}, prefix + ".solo", "Solo", booleanRange());
        add(*layer, {Control::layerPolarity, slot}, prefix + ".polarity", "Invert Polarity", booleanRange());

        auto shape = group(prefix + ".shape", "Envelope and Filter");
        for (int index = 0; index < int(patchControlCount); ++index) {
            const auto name = (index < 3 ? "Volume " : "Filter ") + juce::String(patchControlNames[size_t(index)]);
            add(*shape, {Control::layerShape, slot, index}, prefix + "." + patchControlIds[size_t(index)],
                name, {-1.f, 1.f, 0.f, 0, Curve::linear, Display::numeric, {}, {}, 2});
        }
        layer->addChild(std::move(shape));
        for (int family = 0; family < layerRackFamilyCount; ++family) {
            const auto effectPrefix = prefix + "." + familyIds[size_t(family)];
            auto effect = group(effectPrefix, familyNames[size_t(family)]);
            add(*effect, {Control::layerAmount, slot, family}, effectPrefix + ".amount",
                family >= 4 ? "Mix" : "Amount", amount);
            const int begin = layerRackOffsets[size_t(family)];
            const int end = begin + layerRackCounts[size_t(family)];
            for (int index = begin; index < end; ++index) {
                const auto& descriptor = layerRackDescriptors[size_t(index)];
                add(*effect, {Control::layerRack, slot, index}, prefix + "." + descriptor.id,
                    layerRackName(index), rackRange(descriptor));
            }
            if (family == 2) {
                const auto& descriptor = layerRackDescriptors[originalChorusReturnControl];
                add(*effect, {Control::layerRack, slot, originalChorusReturnControl}, prefix + "." + descriptor.id,
                    layerRackName(originalChorusReturnControl), rackRange(descriptor));
            }
            layer->addChild(std::move(effect));
        }
        layers->addChild(std::move(layer));
    }
    processor.addParameterGroup(std::move(layers));

    auto inserts = group("inserts", "Master Effects");
    constexpr std::array masterTypes {"Off", "Original Reverb", "Duet Chorus", "Phaser", "Original Compressor",
        "Canvas Room 1", "Canvas Room 2", "Canvas Room 3", "Canvas Hall 1", "Canvas Hall 2",
        "Canvas Plate", "Canvas Delay", "Canvas Panning Delay", "Canvas Moving Hall",
        "Console Room", "Console Studio A", "Console Studio B", "Console Studio C", "Console Hall", "Console Space",
        "Console Echo", "Console Delay", "Console Pipe", "Lush Hall", "Easy Shimmer", "GM Room", "Drenched",
        "Long Hall", "FET Compressor"};
    // Its normalized detents are part of existing DAW projects.
    static_assert(masterTypes.size() == ProcessorType::fetCompressor + 1);
    juce::StringArray masterChoices;
    for (const auto* name : masterTypes) masterChoices.add(name);
    auto masterAmount = amount;
    masterAmount.initial = .35f;
    const auto initialShimmer = shimmerDefaults();
    for (int slot = 0; slot < ProcessorType::effectCount; ++slot) {
        const auto prefix = "master." + juce::String(slot + 1);
        auto insert = group(prefix, numbered("Insert", slot));
        add(*insert, {Control::masterType, slot}, prefix + ".type", "Type", choiceRange(masterChoices));
        add(*insert, {Control::masterAmount, slot}, prefix + ".amount", "Amount", masterAmount);
        for (int index = 0; index < legacyMasterRackControlCount; ++index) {
            const auto& descriptor = masterRackDescriptors[size_t(index)];
            add(*insert, {Control::masterRack, slot, index}, prefix + "." + descriptor.id,
                masterRackName(index), rackRange(descriptor));
        }
        auto shimmer = group(prefix + ".shimmer", "Drenched");
        for (int index = 0; index < shimmerControlCount; ++index)
            add(*shimmer, {Control::masterShimmer, slot, index}, prefix + ".shimmer." + shimmerControlIds[size_t(index)],
                shimmerControlNames[size_t(index)], shimmerRange(index, initialShimmer[size_t(index)]));
        insert->addChild(std::move(shimmer));
        inserts->addChild(std::move(insert));
    }
    processor.addParameterGroup(std::move(inserts));

    auto output = group("output", "Output");
    add(*output, {Control::outputGain}, "output.gain", "Volume",
        {ProcessorType::masterGainMinimumDb, ProcessorType::masterGainMaximumDb, ProcessorType::masterGainDefaultDb,
         0, Curve::linear, Display::gain, "dB"});
    add(*output, {Control::outputAmp}, "output.amp", "Amp",
        {0.f, ProcessorType::masterAmpMaximumDb, ProcessorType::masterAmpDefaultDb, 0, Curve::linear, Display::numeric, "dB"});
    add(*output, {Control::limiterEnabled}, "output.limiter.enable", "Limiter Enabled", booleanRange(true));
    add(*output, {Control::limiterThreshold}, "output.limiter.threshold", "Limiter Threshold",
        {-24.f, -2.f, -2.f, 0, Curve::linear, Display::numeric, "dBFS"});
    processor.addParameterGroup(std::move(output));

    auto performance = group("performance", "Performance");
    add(*performance, {Control::pitchBend}, "performance.pitch", "Pitch Wheel",
        {0.f, 16383.f, 8192.f, 16384, Curve::pitch, Display::pitch, "%"});
    add(*performance, {Control::modWheel}, "performance.mod", "Modulation Wheel",
        {0.f, 127.f, 0.f, 128, Curve::linear, Display::numeric, "%", {}, 0});
    add(*performance, {Control::sustain}, "performance.sustain", "Sustain (CC64)", booleanRange());
    add(*performance, {Control::sostenuto}, "performance.sostenuto", "Sostenuto (CC66)", booleanRange());
    processor.addParameterGroup(std::move(performance));

    auto masterEq = group("master-eq", "Master EQ");
    for (int slot = 0; slot < ProcessorType::effectCount; ++slot) {
        const auto prefix = "master." + juce::String(slot + 1) + ".eq";
        auto insert = group(prefix, numbered("Insert", slot));
        add(*insert, {Control::masterEqModel, slot}, prefix + ".model", "EQ Model",
            choiceRange({"Off", "Graphic EQ", "Parametric EQ"}));
        for (int index = masterEqOutputControl; index < masterRackControlCount; ++index) {
            const auto& descriptor = masterRackDescriptors[size_t(index)];
            add(*insert, {Control::masterEqControl, slot, index},
                prefix + "." + juce::String(descriptor.id).fromFirstOccurrenceOf(".", false, false),
                descriptor.name, rackRange(descriptor));
        }
        masterEq->addChild(std::move(insert));
    }
    processor.addParameterGroup(std::move(masterEq));
    jassert(constructed == registry.size());
    return registry;
}

} // namespace qnd::host
