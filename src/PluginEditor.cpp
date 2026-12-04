#include "PluginEditor.h"
#include "AboutPanel.h"
#include "DebugReportPanel.h"
#include "Fonts.h"
#include "VelocityCurve.h"
#include "EffectRackPresentation.h"
#include "EffectsRackControls.h"
#ifndef QND_ENABLE_HISTORICAL_GLYPH_ARTWORK
#define QND_ENABLE_HISTORICAL_GLYPH_ARTWORK 1
#endif
#ifndef QND_ENABLE_MASTER_SEAL_ARTWORK
#define QND_ENABLE_MASTER_SEAL_ARTWORK QND_ENABLE_HISTORICAL_GLYPH_ARTWORK
#endif
#if QND_ENABLE_HISTORICAL_GLYPH_ARTWORK
#include "RpgBracketGlyphs.h"
#endif
#if QND_ENABLE_MASTER_SEAL_ARTWORK
#include <QndBrandData.h>
#endif
#include "RpgNumericReadout.h"
#include "InstrumentBehaviorSummary.h"
#include "DesignerEffects.h"
#include "LushReverb.h"
#include "Study76Master.h"
#include "ConsoleFinish.h"
#include "PresetLibrary.h"
#include <QndFaderData.h>
#include <QndStudy76Data.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <future>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace qnd {
namespace {
const juce::Colour background {0xff141516}, panel {0xff1c1d1e}, raised {0xff252729};
const juce::Colour border {0xff363635}, cream {0xfff5eee5}, secondary {0xffa8a7a1};
const juce::Colour gold {0xffe1bc8c}, ink {0xff171615}, green {0xffa5cbb0};
const juce::Colour presetPhosphor {0xffa4eed9}, presetGlass {0xff111919};
const juce::Colour effectAmber {0xffffa448};
const juce::Identifier layerEffectDisplayProperty {"qnd.layerEffectDisplay"};
const juce::Identifier masterAmountBypassedProperty {"qnd.masterAmountBypassed"};
const juce::Identifier effectSignalLightProperty {"qnd.effectSignalLight"};
enum class LayerEffectDisplay { ordinary, ready, preparing, active, bypassed, off, unavailable };
enum class EffectSignalLight { dark, blue, green, yellow, orange, red, idle };

constexpr double effectSignalIdleMs = 150.;
constexpr double effectOverloadHoldMs = 1000.;

EffectSignalLight gradeEffectPeak(float peak) noexcept
{
    static const float quiet = juce::Decibels::decibelsToGain(-24.f);
    static const float high = juce::Decibels::decibelsToGain(-6.f);
    static const float nearOverload = juce::Decibels::decibelsToGain(-1.f);
    if (!(peak > 0.f)) return EffectSignalLight::dark;
    if (peak < quiet) return EffectSignalLight::blue;
    if (peak < high) return EffectSignalLight::green;
    if (peak < nearOverload) return EffectSignalLight::yellow;
    return EffectSignalLight::orange;
}

juce::Colour effectSignalColour(EffectSignalLight light) noexcept
{
    constexpr std::array<juce::uint32, 7> colours {
        0xff15191a, 0xff59bcff, 0xff59df8a, 0xffffdc66, 0xffff9a47, 0xffff4657, 0xff365f86
    };
    return juce::Colour(colours[size_t(light)]);
}

EffectSignalLight effectSignalLight(const juce::Slider& slider)
{
    return static_cast<EffectSignalLight>(int(slider.getProperties().getWithDefault(effectSignalLightProperty, 0)));
}

juce::Rectangle<int> effectSignalLampArea(juce::Rectangle<int> card)
{
    return card.removeFromRight(20).removeFromBottom(24);
}

void drawEffectSignalLamp(juce::Graphics& g, juce::Rectangle<int> area, EffectSignalLight light)
{
    const auto lens = area.toFloat().withSizeKeepingCentre(5.f, 5.f);
    const auto socket = lens.expanded(1.f);
    g.setColour(juce::Colour(0xff090b0c));
    g.fillEllipse(socket);
    g.setColour(juce::Colour(0xff504944).withAlpha(.65f));
    g.drawEllipse(socket, .7f);

    const auto colour = effectSignalColour(light);
    if (light != EffectSignalLight::dark) {
        g.setColour(colour.withAlpha(.18f));
        g.fillEllipse(lens.expanded(2.f));
    }
    g.setColour(colour);
    g.fillEllipse(lens);
    if (light != EffectSignalLight::dark) {
        g.setColour(colour.interpolatedWith(cream, .4f));
        g.fillEllipse(lens.reduced(1.15f));
    }
}

struct EffectSignalDisplay {
    void observe(const EffectSignalSnapshot& signal, double now) noexcept
    {
        if (!signal.valid) return;
        const bool newRoute = signal.generation != last.generation || signal.model != last.model;
        if (newRoute || !signal.active) {
            overloadUntil = 0.;
            overload = EffectOverload::none;
        }
        if (!primed || newRoute || signal.callbackSerial != last.callbackSerial)
            lastCallbackAt = now;
        const double overloadAge = 1000. * signal.overloadAgeSeconds;
        if (signal.active && signal.overload != EffectOverload::none && overloadAge < effectOverloadHoldMs
            && (!primed || newRoute || signal.overloadSerial != last.overloadSerial)) {
            overloadUntil = now + effectOverloadHoldMs - (!primed || newRoute ? overloadAge : 0.);
            overload = signal.overload;
        }
        last = signal;
        primed = true;
    }

    EffectSignalLight lightFor(int model, double now) const noexcept
    {
        if (!last.active || last.model != model) return EffectSignalLight::dark;
        if (overload != EffectOverload::none && now < overloadUntil) return EffectSignalLight::red;
        if (now - lastCallbackAt >= effectSignalIdleMs) return EffectSignalLight::dark;
        return gradeEffectPeak(std::max(last.inputPeak, last.outputPeak));
    }

    EffectSignalSnapshot last;
    EffectOverload overload = EffectOverload::none;
    double lastCallbackAt = 0.;
    double overloadUntil = 0.;
    bool primed = false;
};

juce::String effectOverloadHint(const juce::String& name, EffectOverload overload)
{
    const auto prefix = name + juce::String::fromUTF8(" \xc2\xb7 Internal overload \xc2\xb7 ");
    if (hasOverload(overload, EffectOverload::fetCircuit)) return prefix + "Input circuit. Lower FET Input.";
    if (hasOverload(overload, EffectOverload::fetOutput)) return prefix + "Output guard. Lower FET Output.";
    if (hasOverload(overload, EffectOverload::feedbackGuard)) return prefix + "Feedback guard. Lower feedback or the incoming level.";
    if (hasOverload(overload, EffectOverload::inputGuard)) return prefix + "Input guard. Lower the incoming level.";
    return {};
}

void setEffectSignalTips(juce::Slider& amount, juce::Button& details, const juce::String& description,
                         const juce::String& amountTooltip, const juce::String& detailsTooltip,
                         const juce::String& warning)
{
    const auto withWarning = [&warning](const juce::String& hint) {
        return warning.isEmpty() ? hint : warning + "\n" + hint;
    };
    const auto tooltip = withWarning(amountTooltip);
    amount.setDescription(withWarning(description));
    amount.setTooltip(tooltip);
    for (auto* child : amount.getChildren())
        if (auto* value = dynamic_cast<juce::Label*>(child)) value->setTooltip(tooltip);
    details.setDescription(withWarning(detailsTooltip));
    details.setTooltip(withWarning(detailsTooltip));
}

LayerEffectDisplay layerEffectDisplay(const juce::Slider& slider)
{
    return static_cast<LayerEffectDisplay>(int(slider.getProperties().getWithDefault(layerEffectDisplayProperty, 0)));
}

bool layerEffectDark(LayerEffectDisplay display)
{
    return display == LayerEffectDisplay::bypassed || display == LayerEffectDisplay::off
        || display == LayerEffectDisplay::unavailable;
}

constexpr int presetArrowWidth = 28;
constexpr int toneSearchClearWidth = 56;
constexpr int presetArrowInset = 3;
constexpr int presetDirtyWidth = 14;
// Numbered layer identity. Alternate warm/chromatic rows with violet, blue,
// cyan and cool silver. Red belongs to the Master.
const juce::Colour masterFaderRed {0xffd24c49};
const std::array<juce::Colour, Processor::layerCount> layerIdentityColours {{
    juce::Colour(0xfff68c36), juce::Colour(0xff944ec1),
    juce::Colour(0xffe8db61), juce::Colour(0xff4693f1),
    juce::Colour(0xffeb8ec4), juce::Colour(0xff5fcce5),
    juce::Colour(0xff33a868), juce::Colour(0xffd4d6e3)
}};
juce::Colour layerIdentityColour(int slot) noexcept
{
    return juce::isPositiveAndBelow(slot, int(layerIdentityColours.size()))
        ? layerIdentityColours[size_t(slot)] : border;
}

const char* effectNames[] {"Tone", "Drive", "Geometry", "Echo", "Warbler", "Octaver"};

LayerEffectDisplay layerEffectDisplayFor(const Processor& processor, const Processor::LayerView& layer, int family)
{
    if (layer.patch < 0) return LayerEffectDisplay::ordinary;
    const int model = layer.rack.model(family);
    if (layer.rack.bypass(family)) return LayerEffectDisplay::bypassed;
    if (layerEffectModelOff(family, model)) return LayerEffectDisplay::off;
    if (!processor.layerEffectModelAvailable(family, model)) return LayerEffectDisplay::unavailable;
    const float amount = family == 5 ? layer.octaverAmount : family == 4 ? layer.tapeWarbleAmount
                                                                       : layer.effects[size_t(family)];
    if (amount <= 0.f) return LayerEffectDisplay::ready;
    return layer.rack.deferred(family) ? LayerEffectDisplay::preparing : LayerEffectDisplay::active;
}

constexpr std::array layerMidiControlNames {
    "Volume", "Pan", "Tune", "Velocity", "TVA Attack", "TVA Decay", "TVA Release",
    "TVF Attack", "TVF Decay", "TVF Release", "Cutoff", "Resonance",
    "Tone", "Drive", "Geometry", "Echo", "Warbler", "Octaver"
};
static_assert(layerMidiControlNames.size() == size_t(midi::LayerControl::count));

enum MidiLearnChoice {
    learnDefault = 1, learnClear, learnPickup, learnRelative1, learnRelative2, learnRelative3,
    learnMenuSize = learnRelative3
};

void addRelativeLearnItems(juce::PopupMenu& menu, int offset, midi::Binding binding, bool enabled = true)
{
    constexpr std::array labels {"Relative 1", "Relative 2", "Relative 3"};
    for (size_t i = 0; i < labels.size(); ++i) {
        const auto encoding = static_cast<midi::Encoding>(int(midi::Encoding::relative1) + int(i));
        menu.addItem(offset + learnRelative1 + int(i), labels[i], enabled,
                     binding.cc >= 0 && binding.encoding == encoding);
    }
}

int layerRackTarget(int layer,int control) noexcept {
    if(control==originalChorusReturnControl)return Processor::midiTargetOriginalChorusReturn(layer);
    return control>=octaverModelControl?Processor::midiTargetLayerOctaver(layer,control-octaverModelControl+1):control>=layerRackOffsets[4]&&control<layerRackOffsets[4]+layerRackCounts[4]
        ?Processor::midiTargetLayerWarble(layer,control-layerRackOffsets[4]+1)
        :Processor::midiTargetLayerRack(layer,control);
}
int layerAmountTarget(int layer,int family) noexcept {
    return family==5?Processor::midiTargetLayerOctaver(layer,0):family==4?Processor::midiTargetLayerWarble(layer,0):Processor::midiTargetLayerEffect(layer,family);
}
// These names retain the underlying Type IDs. Family menus are presentation only.
const char* masterModelNames[] {"Off", "Original Reverb", "Duet Chorus", "Phaser", "Original Compressor",
    "Canvas Room 1", "Canvas Room 2", "Canvas Room 3", "Canvas Hall 1", "Canvas Hall 2", "Canvas Plate",
    "Canvas Delay", "Canvas Panning Delay", "Canvas Moving Hall", "Console Room", "Console Studio A",
    "Console Studio B", "Console Studio C", "Console Hall", "Console Space", "Console Echo", "Console Delay", "Console Pipe",
    "Lush Hall", "Easy Shimmer", "GM Room", "Drenched", "Long Hall", "FET Compressor", "Graphic EQ", "Parametric EQ"};
static_assert(std::size(masterModelNames) == Processor::masterEffectMaximum + 1);
constexpr bool masterEffectUsesMix(int type) noexcept
{
    return type == Processor::boundedShimmer || type == Processor::longHall
        || type == Processor::fetCompressor || masterEqualizerMode(type) != 0;
}
constexpr bool isUnavailableConsoleEffect(int type) noexcept
{
    return masterFamilyForType(type) == MasterEffectFamily::psx && !masterEffectAvailable(type);
}
constexpr auto unavailableConsoleMessage = "Unavailable in this build. Settings retained.";

// Lead with Original and the performance choices. Keep the existing curves together.
constexpr std::array velocityMenuOrder {4, 5, 3, 1, 7, 0, 2, 6, 8};
// Preserve JUCE's default QWERTY mapping and base octave. The editor owns only
// computer-key holds so child control focus cannot interrupt their note-offs.
constexpr char typingNoteKeys[] = "awsedftgyhujkolp;";
constexpr int typingBaseNote = 72;

juce::Font face(float size, bool bold = false)
{
    return designFont(size, bold ? FontFace::uiStrong : FontFace::ui);
}

void text(juce::Graphics& g, const juce::String& value, juce::Rectangle<int> bounds,
          float size, juce::Colour colour, bool bold = false,
          juce::Justification justification = juce::Justification::centredLeft)
{
    g.setColour(colour);
    g.setFont(face(size, bold));
    g.drawFittedText(value, bounds, justification, 1);
}

void section(juce::Graphics& g, juce::Rectangle<int> bounds, juce::Colour accent = border,
             float surfaceTint = .055f)
{
    const auto area = bounds.toFloat();
    g.setGradientFill(juce::ColourGradient(panel.interpolatedWith(accent, surfaceTint),area.getX(),area.getY(),
                                         panel,area.getRight(),area.getBottom(),false));
    g.fillRoundedRectangle(area,8.f);
    g.setColour(border.interpolatedWith(accent,.56f));
    g.drawRoundedRectangle(area.reduced(.5f),8.f,1.f);
    g.setColour(juce::Colours::white.withAlpha(0.025f));
    g.drawHorizontalLine(bounds.getY() + 1, float(bounds.getX() + 10), float(bounds.getRight() - 10));
}

void displayText(juce::Graphics& g, const juce::String& value, juce::Rectangle<int> bounds,
                 float size, FontFace font, juce::Colour colour)
{
    g.setColour(colour);
    g.setFont(designFont(size, font));
    g.drawFittedText(value, bounds, juce::Justification::centredLeft, 1);
}

juce::String patchName(const Processor& p, int index)
{
    return index >= 0 && index < int(p.patches().size())
        ? juce::String(patchDisplayName(p.patches()[size_t(index)])) : juce::String("Empty layer");
}

constexpr auto libraryRecoveryNotice = "Sound library unavailable. Choose a library in Settings, then reload QnD.";

juce::String playerLibraryStatus(const Processor& processor)
{
    if (processor.generatedMediaRecovery()) return libraryRecoveryNotice;
    const auto& library = processor.patches();
    const auto ready = std::count_if(library.begin(), library.end(), [](const auto& patch) {
        return bool(patch.available);
    });
    return ready > 0 ? juce::String(int(ready)) + " playable library addresses."
                     : juce::String("No playable sounds. Connect a sound library using the folder icon.");
}

juce::String libraryFitSummary(const juce::var& settings)
{
    const auto mode = settings["mode"].toString();
    const auto fit = settings["fit"].toString();
    if ((mode != "residual" && mode != "approximation") || fit.length() <= 2
        || fit.length() > 16 || !fit.startsWith("0.") || !fit.substring(2).containsOnly("0123456789"))
        return {};
    const auto label = mode == "residual" ? "Residual" : "Approximation";
    return juce::String::fromUTF8(label) + " / fit " + fit;
}

struct PreparedLibraryChoice {
    juce::File folder;
    juce::String label;
};

bool isLibraryStagingPath(juce::File folder)
{
    while (true) {
        if (folder.getFileName().containsIgnoreCase(".incoming-")) return true;
        auto parent = folder.getParentDirectory();
        if (parent == folder) return false;
        folder = std::move(parent);
    }
}

std::vector<PreparedLibraryChoice> findPreparedLibraries(const juce::File& cache)
{
    std::vector<PreparedLibraryChoice> choices;
    if (isLibraryStagingPath(cache)) return choices;

    const auto addPackage = [&](const juce::File& folder) {
        if (folder.getFileName().containsIgnoreCase(".incoming-")
            || !folder.getChildFile("gm98-controls.dls").existsAsFile()
            || !folder.getChildFile("setup-ledger.sha256").existsAsFile()
            || !folder.getChildFile("sample-ledger.json").existsAsFile()
            || !folder.getChildFile("patch-metadata.json").existsAsFile())
            return;

        // Discovery reads only small labels. The complete package is checked on selection.
        auto label = folder.getFileName();
        const auto receiptFile = folder.getChildFile("library-receipt.json");
        juce::var receipt;
        if (receiptFile.existsAsFile() && receiptFile.getSize() <= 256 * 1024
            && juce::JSON::parse(receiptFile.loadFileAsString(), receipt).wasOk()
            && int(receipt["schema"]) == 1 && receipt["banks"].isArray()) {
            const auto fit = libraryFitSummary(receipt);
            const auto& banks = *receipt["banks"].getArray();
            const auto bankLabel = banks.size() == 1
                ? banks[0]["label"].toString().upToFirstOccurrenceOf("\n", false, false).substring(0, 40)
                : juce::String(banks.size()) + " banks";
            const auto splitName = receipt["package"].toString();
            if (label == splitName && label.length() > 42)
                label = label.fromLastOccurrenceOf("-", false, false);
            if (bankLabel.isNotEmpty() && fit.isNotEmpty())
                label = bankLabel + " / " + fit + "  (" + label + ")";
        }
        choices.push_back({folder, std::move(label)});
    };

    addPackage(cache);
    for (const auto& base : {cache, cache.getChildFile("Libraries")}) {
        if (!base.isDirectory()) continue;
        for (const auto& child : base.findChildFiles(juce::File::findDirectories, false, "*",
                                                     juce::File::FollowSymlinks::no))
            addPackage(child);
    }
    std::sort(choices.begin(), choices.end(), [](const auto& first, const auto& second) {
        const auto byLabel = first.label.compareNatural(second.label);
        return byLabel < 0 || (byLabel == 0 && first.folder.getFullPathName() < second.folder.getFullPathName());
    });
    return choices;
}

juce::String shapeValue(double value)
{
    if (std::abs(value) < 0.0005) return "Original";
    return (value > 0 ? "+" : "") + juce::String(value, 2);
}

juce::String controlDetails(size_t index, const PatchControlProfile& profile)
{
    auto description = juce::String(index < 3 ? "TVA / " : "TVF / ") + patchControlNames[index];
    const auto& info = profile.controls[index];
    const auto editing = patchControlEditAvailability(profile, index);
    description += " · " + juce::String(availabilityLabel(editing));
    if (editing == ControlAvailability::available) {
        if (info.canonical >= 0 && size_t(info.canonical) != index
            && size_t(info.canonical) < patchControlCount)
            description += " · Linked to " + juce::String(info.canonical < 3 ? "TVA " : "TVF ")
                         + patchControlNames[size_t(info.canonical)];
    } else if(editing==ControlAvailability::someTones)
        description += " · Editing is disabled for this sound.";
    return description;
}


juce::String musicianControlTooltip(size_t index, const PatchControlProfile& profile,
                                    bool hasPatch, ControlAvailability editing)
{
    if (!hasPatch) return "Load a sound to use this control.";
    switch (editing) {
        case ControlAvailability::notUsed: return "This sound has no active target for this control.";
        case ControlAvailability::someTones: return "Editing affects only some tones and is disabled. Open Details.";
        case ControlAvailability::notVerified: return "Editing is unverified for this sound. Open Details.";
        case ControlAvailability::notImplemented: return "This sound uses its original setting. Editing is unavailable.";
        case ControlAvailability::available: break;
    }
    const auto& info = profile.controls[index];
    if (info.canonical >= 0 && size_t(info.canonical) != index && size_t(info.canonical) < patchControlCount)
        return "Linked to " + juce::String(info.canonical < 3 ? "Volume " : "Filter ")
            + patchControlNames[size_t(info.canonical)] + ". Adjust that control to change both.";
    if (profile.patchId.starts_with("yamaha.mu10.experimental.")
        && (index == size_t(PatchControl::cutoff) || index == size_t(PatchControl::resonance)))
        return juce::String(info.reason);
    static const char* descriptions[] {
        "Changes how quickly the sound comes in. Applies to new notes.",
        "Changes how quickly the sound settles after its attack. Applies to new notes.",
        "Changes how the sound fades after release. Also affects notes already sounding.",
        "Changes how quickly the filter opens or closes. Applies to new notes.",
        "Changes how the filter settles after its attack. Applies to new notes.",
        "Changes how the filter moves after release. Also affects notes already sounding.",
        "Changes the filter frequency. Applies to new notes.",
        "Emphasizes frequencies around the filter cutoff. Applies to new notes."
    };
    return descriptions[index];
}

juce::String soundTooltip(const Patch& patch, const char* action)
{
    return juce::String(patchDisplayName(patch)) + " / " + juce::String(patchBankDisplayName(patch))
        + (patch.available ? action : ". Playback unavailable. Open Details.");
}

const char* instrumentMidiHint(BehaviorStatus status)
{
    switch (status) {
        case BehaviorStatus::implemented: return "Handled by this sound library.";
        case BehaviorStatus::toneDependent: return "Response varies by sound.";
        case BehaviorStatus::bounded: return "Available within the range shown.";
        case BehaviorStatus::notImplemented: return "Unavailable for this sound.";
        case BehaviorStatus::dryBlocked: return "Use the effects rack to add reverb or chorus.";
        case BehaviorStatus::fixedLayer: return "Choose sounds in the Tone Library.";
        case BehaviorStatus::qndHandled: return "Handled by QnD.";
        case BehaviorStatus::unverified: return "Response unverified.";
    }
    return "";
}

}

class Editor::LibraryPicker final {
public:
    juce::File cache;
    std::future<std::vector<PreparedLibraryChoice>> search;
    std::future<juce::Result> selection;
    std::shared_ptr<std::atomic<int>> selectionProgress = std::make_shared<std::atomic<int>>(0);
    juce::ScopedMessageBox message;
};

class Editor::DetailsPanel final : public juce::Component {
    class ResearchDisclosure final : public juce::Button {
    public:
        ResearchDisclosure():juce::Button("Research / evidence"){setClickingTogglesState(true);}
        void paintButton(juce::Graphics& g,bool over,bool down)override{
            auto r=getLocalBounds().toFloat().reduced(.5f);g.setColour(over||down?raised:background);g.fillRoundedRectangle(r,4);
            g.setColour(border);g.drawRoundedRectangle(r,4,1);g.setColour(gold);const float y=getHeight()*.5f;juce::Path arrow;
            if(getToggleState()){arrow.startNewSubPath(13,y-3);arrow.lineTo(21,y-3);arrow.lineTo(17,y+3);}else{arrow.startNewSubPath(14,y-4);arrow.lineTo(20,y);arrow.lineTo(14,y+4);}arrow.closeSubPath();g.fillPath(arrow);
            g.setColour(cream);g.setFont(::qnd::face(13,true));g.drawText("Research / evidence",juce::Rectangle<int>{32,0,getWidth()-48,getHeight()},juce::Justification::centredLeft,false);
            if(hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(r,4,1);}
        }
    };
public:
    std::function<void()> onClose;
    DetailsPanel()
    {
        setComponentID("details.panel"); setName("Sound details");
        setWantsKeyboardFocus(true); setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        title.setFont(face(20.0f, true)); title.setComponentID("details.title");
        title.setColour(juce::Label::textColourId,gold);
        content.setComponentID("details.content"); content.setName("Sound provenance and control details");
        content.setMultiLine(true, true); content.setReadOnly(true); content.setScrollbarsShown(true);
        content.setFont(face(13.0f)); content.setColour(juce::TextEditor::backgroundColourId, background);
        content.setColour(juce::TextEditor::textColourId, cream); content.setExplicitFocusOrder(3);
        content.setVisible(false);
        research.setComponentID("details.research.toggle");research.setExplicitFocusOrder(2);
        research.setTooltip("Expand source identities, mapping evidence and diagnostics.");
        research.onClick=[this]{content.setVisible(research.getToggleState());resized();repaint();};
        playback.setComponentID("details.playback");playback.setMultiLine(true,true);playback.setReadOnly(true);playback.setScrollbarsShown(true);playback.setFont(face(13));
        playback.setColour(juce::TextEditor::backgroundColourId,juce::Colours::transparentBlack);playback.setColour(juce::TextEditor::outlineColourId,juce::Colours::transparentBlack);playback.setColour(juce::TextEditor::textColourId,cream);
        playback.setExplicitFocusOrder(1);addAndMakeVisible(playback);
        for(size_t i=0;i<metadata.size();++i){auto& value=metadata[i];value.setComponentID("details.sound."+juce::String(int(i)));value.setFont(face(14,true));value.setColour(juce::Label::textColourId,cream);value.setMinimumHorizontalScale(.85f);addAndMakeVisible(value);}
        for(size_t i=0;i<controls.size();++i){auto& label=controls[i];label.setComponentID("details.envelope."+juce::String(patchControlIds[i]));label.setText(patchControlNames[i],juce::dontSendNotification);label.setFont(face(12,true));label.setJustificationType(juce::Justification::centred);addAndMakeVisible(label);}
        for(size_t i=0;i<midiNames.size();++i)for(auto* label:{&midiNames[i],&midiNumbers[i],&midiResults[i]}){label->setFont(face(12));label->setColour(juce::Label::textColourId,cream);addAndMakeVisible(*label);}
        learn.setComponentID("details.learn");learn.setMultiLine(true,true);learn.setReadOnly(true);learn.setScrollbarsShown(true);learn.setFont(face(12));
        learn.setColour(juce::TextEditor::backgroundColourId,juce::Colours::transparentBlack);learn.setColour(juce::TextEditor::outlineColourId,juce::Colours::transparentBlack);learn.setColour(juce::TextEditor::textColourId,cream);addAndMakeVisible(learn);
        close.setComponentID("details.close"); close.setTooltip("Close Details"); close.setExplicitFocusOrder(4);
        close.onClick = [this] { if (onClose) onClose(); };
        addAndMakeVisible(title);addChildComponent(content);addAndMakeVisible(research);addAndMakeVisible(close);
    }
    void setContent(const juce::String& heading,const juce::String& body,const Patch* patch,const PatchControlProfile* profile,int layer,const juce::StringArray& bindings)
    {
        setLibraryMode(false);
        title.setText(heading, juce::dontSendNotification); content.setText(body, false);
        content.moveCaretToTop(false); content.setDescription("Read-only source, mapping and control information. Escape closes Details.");
        research.setToggleState(false,juce::dontSendNotification);content.setVisible(false);
        const juce::String values[] {patch ? juce::String(patchBankDisplayName(*patch)) : "Empty layer",
            patch ? juce::String(patch->category) : "-", patch ? juce::String(patchBankDetailDisplayName(*patch)) : "-",
            patch ? juce::String(patchObjectLabel(patch->object)) : "-"};
        for(size_t i=0;i<metadata.size();++i){metadata[i].setText(values[i],juce::dontSendNotification);metadata[i].setTooltip(values[i]);}
        ready=patch&&bool(patch->available);hasProfile=profile!=nullptr;
        status=patch?(ready?"Ready":"Unavailable"):"Empty";
        juce::String message;
        if(!patch)message="Load a sound into this layer.";
        else if(!ready)message="Playback is unavailable for this sound.";
        else if(profile)message="Layer "+juce::String(layer+1).paddedLeft('0',2)+" / Player MIDI behavior";
        else message="Library sound / Envelope editing shown after loading";
        playback.setText(message,false);playback.moveCaretToTop(false);
        for(size_t i=0;i<controls.size();++i){
            const auto editing=profile?patchControlEditAvailability(*profile,i):ControlAvailability::notVerified;
            const bool enabled=editing==ControlAvailability::available;
            controls[i].setColour(juce::Label::textColourId,enabled?gold:secondary.withAlpha(.55f));
            controls[i].setTooltip(profile?musicianControlTooltip(i,*profile,true,editing):"Load this sound into a layer to inspect this control.");
            controls[i].setDescription(controls[i].getTooltip());}
        behavior=describeInstrumentBehavior(patch);juce::String researchBody=body+"\n\nPLAYER MIDI SUPPORT\nImplementation review, not all-patch audio or hardware parity.\n";
        for(size_t i=0;i<behavior.size();++i){const auto& row=behavior[i];midiNames[i].setText(row.name,juce::dontSendNotification);midiNumbers[i].setText(row.midi,juce::dontSendNotification);midiResults[i].setText(row.result,juce::dontSendNotification);
            const bool uncertain=row.status==BehaviorStatus::unverified||row.status==BehaviorStatus::notImplemented;
            midiNumbers[i].setColour(juce::Label::textColourId,secondary);midiResults[i].setColour(juce::Label::textColourId,uncertain?secondary:gold);
            const auto hint = instrumentMidiHint(row.status);
            midiResults[i].setComponentID("details.midi.result."+juce::String(int(i)));midiResults[i].setDescription(hint);
            for(auto* label:{&midiNames[i],&midiNumbers[i],&midiResults[i]})label->setTooltip(hint);
            researchBody+="\n"+juce::String(row.name)+" / "+row.midi+" / "+row.result+"\n"+juce::String(row.explanation)+"\n";}
        const auto fullBindings=bindings.joinIntoString("\n");
        juce::String shown=layer<0?"Open a loaded layer to see its assignments.":bindings.isEmpty()?"None for this layer.":bindings[0];
        if(bindings.size()>1)shown+="\n"+bindings[1];if(bindings.size()>2)shown+="\n+"+juce::String(bindings.size()-2)+" more in Research";
        learn.setText(shown,false);learn.moveCaretToTop(false);learn.setTooltip(bindings.size()>2?"See all assignments in Research.":"");getProperties().set("learnCount",bindings.size());
        researchBody += "\n\nMIDI LEARN / QND LAYER ASSIGNMENTS\n"
            + (fullBindings.isEmpty() ? juce::String("None.") : fullBindings)
            + "\nFixed-layer CCs can also reach the instrument. QnD consumes selected-layer and profile controls.\n";
        content.setText(researchBody,false);content.moveCaretToTop(false);
        getProperties().set("profileKnown",hasProfile);getProperties().set("patchId",patch?juce::String(patch->id):juce::String());
        resized();repaint();
    }
    void setLibraryContent(const juce::String& summary, const juce::String& receipt)
    {
        setLibraryMode(true);
        title.setText("Library Details", juce::dontSendNotification);
        playback.setText(summary, false);
        playback.moveCaretToTop(false);
        research.setToggleState(false, juce::dontSendNotification);
        content.setVisible(false);
        content.setText(receipt, false);
        content.moveCaretToTop(false);
        content.setDescription("Read-only receipt for the active sound library.");
        resized();
        repaint();
    }
    void resized() override
    {
        if(getWidth()<100||getHeight()<100)return;
        const bool expanded = research.getToggleState();
        const int width = juce::jmin(libraryMode && !expanded ? 540 : 1000, getWidth()-48);
        const int preferredHeight = libraryMode ? (expanded ? 600 : 230) : (expanded ? 840 : 600);
        const int height = juce::jmin(preferredHeight, getHeight()-48);
        frame=getLocalBounds().withSizeKeepingCentre(width,height);auto area=frame.reduced(20);auto header=area.removeFromTop(34);
        getProperties().set("frame.x",frame.getX());getProperties().set("frame.y",frame.getY());
        getProperties().set("frame.width",frame.getWidth());getProperties().set("frame.height",frame.getHeight());
        close.setBounds(header.removeFromRight(66));title.setBounds(header.withTrimmedRight(12));area.removeFromTop(14);
        if (libraryMode) {
            playback.setBounds(area.removeFromTop(70));
            area.removeFromTop(10);
            research.setBounds(area.removeFromTop(34));
            area.removeFromTop(8);
            content.setBounds(area);
            return;
        }
        auto cards=area.removeFromTop(432);soundGroup=cards.removeFromLeft(300);cards.removeFromLeft(12);playbackGroup=cards;
        for(size_t i=0;i<metadata.size();++i)metadata[i].setBounds(soundGroup.getX()+14,soundGroup.getY()+46+int(i)*37,soundGroup.getWidth()-28,27);
        playback.setBounds(playbackGroup.reduced(14,0).withTrimmedTop(39).withHeight(31));
        for(size_t i=0;i<controls.size();++i){const int row=i<3?0:1,column=i<3?int(i):int(i)-3;
            const int controlWidth=(soundGroup.getWidth()-28)/(row==0?3:5);controls[i].setBounds(soundGroup.getX()+14+column*controlWidth,soundGroup.getY()+228+row*55,controlWidth-3,23);controls[i].setFont(face(11,true));}
        learn.setBounds(soundGroup.reduced(14,0).withTrimmedTop(365).withHeight(54));
        for(size_t i=0;i<behavior.size();++i){const int y=playbackGroup.getY()+96+int(i)*24;
            midiNames[i].setBounds(playbackGroup.getX()+14,y,186,23);midiNumbers[i].setBounds(playbackGroup.getX()+203,y,98,23);midiResults[i].setBounds(playbackGroup.getX()+305,y,playbackGroup.getWidth()-319,23);}
        area.removeFromTop(12);research.setBounds(area.removeFromTop(34));area.removeFromTop(8);content.setBounds(area);
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colours::black.withAlpha(.70f));section(g,frame);g.setColour(gold.withAlpha(.65f));g.drawRoundedRectangle(frame.toFloat().reduced(.5f),8,1);
        if (libraryMode) return;
        for(auto r:{soundGroup,playbackGroup}){g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);g.setColour(gold.withAlpha(.4f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);}
        displayText(g,"Sound",soundGroup.reduced(14,0).withTrimmedTop(9).withHeight(24),16,FontFace::heading,cream);
        displayText(g,"Playing behavior",playbackGroup.reduced(14,0).withTrimmedTop(9).withHeight(24),16,FontFace::heading,cream);
        text(g,status,{playbackGroup.getRight()-125,playbackGroup.getY()+9,110,24},12,ready?gold:secondary,true,juce::Justification::centredRight);
        const char* labels[]={"SOURCE","FAMILY","COLLECTION","OBJECT"};
        for(int i=0;i<4;++i)text(g,labels[i],{soundGroup.getX()+18,soundGroup.getY()+30+i*37,soundGroup.getWidth()-36,17},9,secondary,true);
        text(g,"ENVELOPE EDITING",{soundGroup.getX()+18,soundGroup.getY()+190,250,18},10,secondary,true);
        text(g,"TVA / Volume",{soundGroup.getX()+18,soundGroup.getY()+209,240,19},11,cream,true);
        text(g,"TVF / Filter",{soundGroup.getX()+18,soundGroup.getY()+264,240,19},11,cream,true);
        text(g,"MIDI LEARN / QND",{soundGroup.getX()+18,soundGroup.getY()+340,250,20},11,gold,true);
        text(g,"CONTROL",{playbackGroup.getX()+18,playbackGroup.getY()+73,180,18},9,secondary,true);text(g,"MIDI",{playbackGroup.getX()+207,playbackGroup.getY()+73,98,18},9,secondary,true);
        text(g,"PLAYER SUPPORT",{playbackGroup.getX()+309,playbackGroup.getY()+73,200,18},9,secondary,true);
        g.setColour(border.withAlpha(.5f));for(int i=0;i<12;++i)g.drawHorizontalLine(playbackGroup.getY()+119+i*24,float(playbackGroup.getX()+14),float(playbackGroup.getRight()-14));
    }
    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey) { if (onClose) onClose(); return true; }
        return false;
    }
private:
    void setLibraryMode(bool enabled)
    {
        libraryMode = enabled;
        setName(enabled ? "Library Details" : "Sound details");
        content.setName(enabled ? "Active library receipt" : "Sound provenance and control details");
        learn.setVisible(!enabled);
        for (auto& label : metadata) label.setVisible(!enabled);
        for (auto& label : controls) label.setVisible(!enabled);
        for (size_t i = 0; i < behavior.size(); ++i)
            for (auto* label : {&midiNames[i], &midiNumbers[i], &midiResults[i]}) label->setVisible(!enabled);
    }
    juce::Label title;
    juce::TextEditor content,playback,learn;
    std::array<juce::Label,4> metadata;std::array<juce::Label,patchControlCount> controls;
    std::array<InstrumentBehaviorRow,12> behavior{};std::array<juce::Label,12> midiNames,midiNumbers,midiResults;
    ResearchDisclosure research;juce::Rectangle<int> frame,soundGroup,playbackGroup;
    juce::String status;bool ready=false,hasProfile=false,libraryMode=false;
    juce::TextButton close {"Close"};
};

double Editor::MasterGainControl::valueToProportionOfLength(double value)
{
    return study76::active(*this) ? study76::volumeProportion(value)
                                  : juce::Slider::valueToProportionOfLength(value);
}

bool Editor::MasterGainControl::hitTest(int x, int y)
{
    if (!study76::active(*this)) return juce::Slider::hitTest(x, y);
    const int readoutY = int(getProperties()["fader.readout.y"]);
    const auto capHeight = double(getProperties().getWithDefault("fader.cap.height",study76::capHeight));
    const int travelEnd = int(getProperties()["fader.travel.bottom"]) + juce::roundToInt(capHeight * .5);
    return y >= readoutY || (y <= travelEnd && std::abs(x - getWidth() / 2) <= juce::roundToInt(capHeight * .36));
}

void Editor::MasterGainControl::mouseDown(const juce::MouseEvent& event)
{
    if (!study76::active(*this)) { juce::Slider::mouseDown(event); return; }
    if (!event.mods.isLeftButtonDown()) return;
    startGain = std::min(0.0, getValue());
    armed = true;
}

void Editor::MasterGainControl::mouseDrag(const juce::MouseEvent& event)
{
    if (!study76::active(*this)) { juce::Slider::mouseDrag(event); return; }
    if (!armed || (!bool(getProperties()["qnd.study76.drag"])
                   && std::abs(event.getDistanceFromDragStartY()) < 3)) return;
    const int travel = int(getProperties()["fader.travel.bottom"]) - int(getProperties()["fader.travel.top"]);
    if (travel <= 0) return;
    if (!bool(getProperties()["qnd.study76.drag"])) {
        getProperties().set("qnd.study76.drag", true);
        if (auto* editor = findParentComponentOfClass<Editor>()) {
            editor->beginHostGesture(*this, Processor::midiTargetMasterGain());
            editor->repaint(editor->masterRailPanel);
        }
    }
    const double fine = event.mods.isShiftDown() ? 0.1 : 1.0;
    const double position = study76::volumeProportion(startGain)
        - event.getDistanceFromDragStartY() * fine / double(travel);
    setValue(study76::volumeAtProportion(position), juce::sendNotificationSync);
    repaint();
}

void Editor::MasterGainControl::mouseUp(const juce::MouseEvent& event)
{
    if (!study76::active(*this)) { juce::Slider::mouseUp(event); return; }
    const bool hadGesture = armed;
    cancelStudy76Gesture();
    if (hadGesture && onGestureEnd) onGestureEnd();
}

void Editor::MasterGainControl::cancelStudy76Gesture()
{
    armed = false;
    if (bool(getProperties()["qnd.study76.drag"])) {
        getProperties().set("qnd.study76.drag", false);
        if (auto* editor = findParentComponentOfClass<Editor>()) {
            editor->endHostGestures(this);
            editor->repaint(editor->masterRailPanel);
        }
        repaint();
    }
}

void Editor::MasterGainControl::mouseWheelMove(const juce::MouseEvent& event,
                                              const juce::MouseWheelDetails& wheel)
{
    if (!study76::active(*this)) { juce::Slider::mouseWheelMove(event, wheel); return; }
    if (const int direction = study76::wheelDirection(event, wheel)) {
        const auto gain = getValue();
        setValue(std::min(std::max(0.0,gain),gain + 0.1 * direction), juce::sendNotificationSync);
    }
}

bool Editor::MasterGainControl::keyPressed(const juce::KeyPress& key)
{
    if (armed && key == juce::KeyPress::escapeKey) {
        cancelStudy76Gesture();
        if (onGestureEnd) onGestureEnd();
        return true;
    }
    if(study76::active(*this) && (key==juce::KeyPress::upKey || key==juce::KeyPress::downKey)) {
        const auto gain = getValue();
        setValue(std::min(std::max(0.0,gain),gain+(key==juce::KeyPress::upKey?.1:-.1)),juce::sendNotificationSync);
        return true;
    }
    return juce::Slider::keyPressed(key);
}

void Editor::MasterGainControl::focusLost(FocusChangeType type)
{
    cancelStudy76Gesture();
    juce::Slider::focusLost(type);
}

int Editor::LimiterControl::study76Index() const
{
    if(getComponentID()=="output.amp") return juce::roundToInt(10.0*getValue());
    return getValue() < 0.0 ? 221 : 220 - juce::roundToInt(10.0 * getValue());
}

void Editor::LimiterControl::setStudy76Index(int index)
{
    if(getComponentID()=="output.amp") {
        setValue(juce::jlimit(0,480,index)*.1,juce::sendNotificationSync);
        return;
    }
    index = juce::jlimit(0, 221, index);
    setValue(index == 221 ? -1.0 : (220 - index) * 0.1, juce::sendNotificationSync);
}

void Editor::LimiterControl::mouseWheelMove(const juce::MouseEvent& event,
                                           const juce::MouseWheelDetails& wheel)
{
    if (!isStudy76()) { juce::Slider::mouseWheelMove(event, wheel); return; }
    if (const int direction = study76::wheelDirection(event, wheel))
        stepStudy76(direction);
}

class Editor::RackLookAndFeel final : public juce::LookAndFeel_V4 {
    class Study76ValueLabel final : public juce::Label {
    public:
        explicit Study76ValueLabel(juce::Slider& slider) : control(slider) {}

        void mouseDown(const juce::MouseEvent& event) override {
            if (!study76::active(control)) { juce::Label::mouseDown(event); return; }
            if (!event.mods.isLeftButtonDown() || isBeingEdited()) return;
            pending = true;
            if (auto* limiter = dynamic_cast<LimiterControl*>(&control))
                startIndex = limiter->study76Index();
        }

        void mouseDrag(const juce::MouseEvent& event) override {
            if (!study76::active(control)) { juce::Label::mouseDrag(event); return; }
            if (!pending) return;
            const int distance = event.getDistanceFromDragStartX();
            if (!dragging && std::abs(distance) < 4) return;
            if (!dragging)
                if (auto* editor = findParentComponentOfClass<Editor>())
                    editor->beginHostGesture(control, editor->midiTargetFor(&control));
            dragging = true;
            if (auto* limiter = dynamic_cast<LimiterControl*>(&control)) {
                control.getProperties().set("qnd.limiterDragging", true);
                const int steps = juce::roundToInt(double(distance) / 4.0);
                limiter->setStudy76Index(startIndex + steps);
            }
        }

        void mouseUp(const juce::MouseEvent& event) override {
            if (!study76::active(control)) { juce::Label::mouseUp(event); return; }
            if (!pending) return;
            const bool edit = !dragging && getLocalBounds().contains(event.getPosition());
            auto* editor = findParentComponentOfClass<Editor>();
            if (dragging && editor != nullptr) editor->endHostGestures(&control);
            pending = dragging = false;
            control.getProperties().set("qnd.limiterDragging", false);
            if (edit && isEditable()) showEditor();
            else if (editor != nullptr) editor->restorePerformanceFocus();
        }

        void mouseDoubleClick(const juce::MouseEvent& event) override {
            if (!study76::active(control)) juce::Label::mouseDoubleClick(event);
        }

        void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override {
            if (study76::active(control) && !isBeingEdited())
                control.mouseWheelMove(event.getEventRelativeTo(&control), wheel);
            else
                juce::Label::mouseWheelMove(event, wheel);
        }
    private:
        juce::Slider& control;
        bool pending = false, dragging = false;
        int startIndex = 0;
    };
    class RowValueLabel final : public juce::Label {
    public:
        explicit RowValueLabel(juce::Slider& value):slider(value){setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);}
        void mouseDown(const juce::MouseEvent& e)override{
            if(e.mods.isLeftButtonDown()&&e.getNumberOfClicks()==1&&!isBeingEdited()){
                forwarding=true;slider.getProperties().set("qnd.valueDrag",true);slider.mouseDown(e.getEventRelativeTo(&slider));slider.repaint();
            }else juce::Label::mouseDown(e);
        }
        void mouseDrag(const juce::MouseEvent& e)override{if(forwarding)slider.mouseDrag(e.getEventRelativeTo(&slider));else juce::Label::mouseDrag(e);}
        void mouseUp(const juce::MouseEvent& e)override{
            if(forwarding){slider.mouseUp(e.getEventRelativeTo(&slider));forwarding=false;slider.getProperties().set("qnd.valueDrag",false);slider.repaint();}
            else juce::Label::mouseUp(e);
        }
        void mouseDoubleClick(const juce::MouseEvent& e)override{juce::Label::mouseDoubleClick(e);}
        void mouseEnter(const juce::MouseEvent& e)override{juce::Label::mouseEnter(e);slider.repaint();}
        void mouseExit(const juce::MouseEvent& e)override{juce::Label::mouseExit(e);slider.repaint();}
        void mouseWheelMove(const juce::MouseEvent&,const juce::MouseWheelDetails&)override{}
    private:
        juce::Slider& slider;bool forwarding=false;
    };
public:
    static bool isMasterSaddle(const juce::Slider& slider) {
        return bool(slider.getProperties()["qnd.masterSaddle"]);
    }
    static float masterCapHeight(const juce::Slider& slider) {
        if (study76::active(slider)) return float(slider.getProperties().getWithDefault("fader.cap.scale-height",study76::capHeight));
        return juce::jlimit(80.f,104.f,float(slider.getWidth())*.76f);
    }
    RackLookAndFeel()
    {
        setColour(juce::TextButton::buttonColourId, raised);
        setColour(juce::TextButton::buttonOnColourId, gold);
        setColour(juce::TextButton::textColourOffId, cream);
        setColour(juce::TextButton::textColourOnId, ink);
        setColour(juce::ToggleButton::textColourId, cream);
        setColour(juce::ToggleButton::tickColourId, gold);
        setColour(juce::ToggleButton::tickDisabledColourId, secondary);
        setColour(juce::ComboBox::backgroundColourId, background);
        setColour(juce::ComboBox::textColourId, cream);
        setColour(juce::ComboBox::outlineColourId, border);
        setColour(juce::ComboBox::arrowColourId, gold);
        setColour(juce::PopupMenu::backgroundColourId, raised);
        setColour(juce::PopupMenu::textColourId, cream);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, gold);
        setColour(juce::PopupMenu::highlightedTextColourId, ink);
        setColour(juce::TextEditor::backgroundColourId, background);
        setColour(juce::TextEditor::textColourId, cream);
        setColour(juce::TextEditor::outlineColourId, border);
        setColour(juce::TextEditor::focusedOutlineColourId, gold);
        setColour(juce::TextEditor::highlightColourId, gold.withAlpha(0.3f));
        setColour(juce::Label::textColourId, secondary);
        setColour(juce::Slider::textBoxTextColourId, cream);
        setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::trackColourId, gold);
        setColour(juce::Slider::thumbColourId, cream);
        setColour(juce::Slider::backgroundColourId, border);
        setColour(juce::ListBox::backgroundColourId, background);
        setColour(juce::ListBox::outlineColourId, border);
        setColour(juce::ScrollBar::thumbColourId, gold.withAlpha(0.38f));
        setColour(juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour(0xffded8ca));
        setColour(juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour(0xff222325));
        setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, gold.withAlpha(0.8f));
        setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, gold.withAlpha(0.25f));
    }

    juce::Font getTextButtonFont(juce::TextButton&, int) override { return face(13.0f, true); }
    juce::Font getComboBoxFont(juce::ComboBox& box) override { return face(bool(box.getProperties()["qnd.masterFamily"])?12.5f:13.f); }
    juce::Font getLabelFont(juce::Label& label) override
    {
        const auto id = label.getComponentID();
        if(auto* box=dynamic_cast<juce::ComboBox*>(label.getParentComponent());box&&bool(box->getProperties()["qnd.masterFamily"]))return getComboBoxFont(*box);
        if (auto* slider = dynamic_cast<juce::Slider*>(label.getParentComponent());
            slider && bool(slider->getProperties()["qnd.rackAmount"]))
            return face(14.f, true);
        if(id=="output.gain.value")return face(24,true);
        if(id=="output.limiter.value"||id=="output.amp.value")return face(24,true);
        if (id == "product.version" || id == "program.layers"
            || id == "output.level" || id == "output.reduction" || id == "details.title"
            || id == "program.browser.note.name" || id == "program.browser.note.caption"
            || id.startsWith("effects.details.octaver.") || id=="effects.details.lush.octave" || id=="effects.details.lush.predelay")
            return label.getFont();
        return face(12.5f);
    }
    juce::Font getPopupMenuFont() override { return face(14.0f); }
    void drawLabel(juce::Graphics& g,juce::Label& label) override {
        if(auto* box=dynamic_cast<juce::ComboBox*>(label.getParentComponent());box&&bool(box->getProperties()["qnd.masterEmpty"])&&!label.isBeingEdited()){
            text(g,"Add effect",label.getLocalBounds().reduced(1,0),12.5f,secondary);return;
        }
        const auto id=label.getComponentID();const bool gain=id=="output.gain.value",peak=id=="output.level",reduction=id=="output.reduction";
        const bool amp=id=="output.amp.value";
        const auto* parent=label.getParentComponent();
        if (const auto* slider = dynamic_cast<const juce::Slider*>(parent); slider && !label.isBeingEdited()) {
            const auto display = layerEffectDisplay(*slider);
            if (layerEffectDark(display)) {
                const auto value = display == LayerEffectDisplay::off ? juce::String("OFF") : label.getText();
                text(g, value, label.getLocalBounds(), 14.f, secondary.withMultipliedAlpha(slider->isEnabled() ? 1.f : .45f),
                     true, juce::Justification::centred);
                return;
            }
        }
        if (!label.isBeingEdited() && (study76::active(label) || (parent && study76::active(*parent)))
            && (gain || peak || reduction || amp || id == "output.limiter.value")) {
            const auto bounds = label.getLocalBounds();
            const auto* editor = label.findParentComponentOfClass<Editor>();
            if (editor == nullptr) return;
            const auto rail = label.getLocalArea(editor, editor->masterRailPanel).toFloat();
            const auto words = juce::StringArray::fromTokens(label.getText(), " ", "");
            if (peak) {
                const auto value = study76::parseNumber(words[1]);
                if (value) study76::number(g, study76::glyphs::peak, rail, value,
                                              *value >= 0.0 ? juce::Colour(0xffff7668) : study76::mint);
                else study76::idleNumber(g, study76::glyphs::peak, rail, study76::mint);
            } else if (reduction) {
                const auto value = study76::parseNumber(words[1]);
                if (value && *value > 0.0) {
                    study76::number(g, study76::glyphs::grLeft, rail, value, study76::amber);
                    study76::number(g, study76::glyphs::grRight, rail, value, study76::amber);
                } else {
                    study76::idleNumber(g, study76::glyphs::grLeft, rail, study76::amber);
                    study76::idleNumber(g, study76::glyphs::grRight, rail, study76::amber);
                }
            } else if (gain) {
                const bool dragging = bool(parent->getProperties()["qnd.study76.drag"]);
                const auto colour=dragging ? study76::mint.brighter(.18f) : study76::mint;
                if(const auto value=study76::parseNumber(words[0]))
                    study76::number(g, study76::glyphs::gain, rail, value,colour,dragging ? 1.25f : 1.0f);
                else
                    text(g,label.getText(),bounds,rail.getWidth()*.069f,colour,true,juce::Justification::centred);
            } else if (amp) {
                const auto ampRail=rail.translated(0.f,rail.getHeight()*study76::ampFooterPixels/study76::extendedHeight);
                study76::number(g,study76::glyphs::lim,ampRail,study76::parseNumber(words[0]),study76::amber);
            } else if (label.getText().equalsIgnoreCase("Off")) {
                study76::paintGlyph(g, study76::glyphs::off, study76::projectGlyphs(rail, study76::glyphs::lim.anchorY),
                                    study76::amber, true);
            } else {
                study76::number(g, study76::glyphs::lim, rail, study76::parseNumber(words[0]), study76::amber);
            }
            if ((gain || amp || id == "output.limiter.value") && label.isMouseOver()) {
                g.setColour(study76::mint.withAlpha(.35f));
                g.drawHorizontalLine(label.getHeight() - 1, 1.f, float(label.getWidth() - 1));
            }
            return;
        }
        const bool instrumentStrip=bool(label.getProperties()["console.instrumentStrip"])
            ||(parent&&bool(parent->getProperties()["qnd.instrumentStrip"]));
        auto textWidth=[](const juce::Font& font,const juce::String& value){juce::GlyphArrangement glyphs;glyphs.addLineOfText(font,value,0,0);return glyphs.getBoundingBox(0,-1,true).getWidth();};
        auto drawPair=[&](const juce::String& value,const juce::String& unit,int baseline,juce::Colour colour){
            const auto number=face(24,true),unitFont=face(20);
            g.setColour(colour);g.setFont(unitFont);g.drawSingleLineText(unit,label.getWidth(),baseline,juce::Justification::right);
            g.setFont(number);g.drawSingleLineText(value,juce::roundToInt(float(label.getWidth())-textWidth(unitFont,unit)-4.f),baseline,juce::Justification::right);
        };
        if(id=="output.limiter.value"&&!label.isBeingEdited()){
            const auto words=juce::StringArray::fromTokens(label.getText()," ","");
            if(instrumentStrip){
                if(words.size()<2){g.setColour(secondary);g.setFont(face(24));g.drawSingleLineText(label.getText(),label.getWidth(),20,juce::Justification::right);}
                else drawPair(words[0],"dBFS",20,juce::Colour(0xffeb883b));
                return;
            }
            const int baseline=label.getHeight()-3;
            if(words.size()<2){g.setColour(secondary);g.setFont(face(24,true));g.drawSingleLineText(label.getText(),label.getWidth()/2,baseline,juce::Justification::horizontallyCentred);return;}
            const auto number=face(24,true),unit=face(20);
            auto width=[](const juce::Font& font,const juce::String& value){juce::GlyphArrangement glyphs;glyphs.addLineOfText(font,value,0,0);return glyphs.getBoundingBox(0,-1,true).getWidth()+1.f;};
            const float numberWidth=width(number,words[0]),unitWidth=width(unit,"dBFS"),gap=3.f;
            const float x=(float(label.getWidth())-numberWidth-gap-unitWidth)*.5f;
            g.setColour(juce::Colour(0xffeb883b));g.setFont(number);g.drawSingleLineText(words[0],juce::roundToInt(x+numberWidth),baseline,juce::Justification::right);
            g.setFont(unit);g.drawSingleLineText("dBFS",juce::roundToInt(x+numberWidth+gap),baseline);return;
        }
        if((gain||peak||reduction)&&!label.isBeingEdited()){
            auto b=label.getLocalBounds();const auto words=juce::StringArray::fromTokens(label.getText()," ","");
            auto draw=[&](const juce::String& value,juce::Rectangle<int> bounds,float size,FontFace font,juce::Colour colour,int baseline,juce::Justification align=juce::Justification::left){
                g.setColour(colour);g.setFont(designFont(size,font));const int anchor=align.testFlags(juce::Justification::right)?bounds.getRight():bounds.getX();g.drawSingleLineText(value,anchor,baseline,align);};
            if(instrumentStrip){
                const juce::Colour muted(0xffa8b2b8),ice(0xffd4f4ff),amber(0xffeb883b);
                if(gain){g.setColour(muted);g.setFont(face(24));g.drawSingleLineText(label.getText(),label.getWidth()/2,20,juce::Justification::horizontallyCentred);}
                else if(peak){
                    draw("PK",b,20,FontFace::heading,gold,14);
                    draw("dBFS",b,20,FontFace::ui,muted,14,juce::Justification::right);
                    label.getProperties().set("output.numeric.font",rpgReadout.available()?"RM2000 compact3x":"Source Sans3 fallback");
                    if(!rpgReadout.draw(g,words[1],b,53,ice)){
                        g.setColour(ice);g.setFont(face(48,true));g.drawSingleLineText(words[1],label.getWidth()/2,53,juce::Justification::horizontallyCentred);
                    }
                }
                else {draw("GR",b,20,FontFace::heading,gold,25);drawPair(words[1],"dB",25,amber);}
            }
            else if(gain){
                auto width=[](const juce::Font& font,const juce::String& value){juce::GlyphArrangement glyphs;glyphs.addLineOfText(font,value,0,0);return glyphs.getBoundingBox(0,-1,true).getWidth();};
                const auto caption=designFont(20,FontFace::heading),number=face(24,true),unit=face(20);
                const float captionWidth=width(caption,"GAIN"),numberWidth=width(number,words[0]),unitWidth=width(unit,"dB");
                const float captionGap=4.f,unitGap=3.f,total=captionWidth+captionGap+numberWidth+unitGap+unitWidth;
                const float x=(float(label.getWidth())-total)*.5f;
                // Centre the visible capitals around the row centre while
                // sharing one baseline across the three pinned typefaces.
                const int baseline=juce::roundToInt(float(label.getHeight())*.5f+6.f);
                g.setColour(gold);g.setFont(caption);g.drawSingleLineText("GAIN",juce::roundToInt(x),baseline);
                g.setColour(cream);g.setFont(number);g.drawSingleLineText(words[0],juce::roundToInt(x+captionWidth+captionGap),baseline);
                g.setColour(cream.withAlpha(.85f));g.setFont(unit);g.drawSingleLineText("dB",juce::roundToInt(x+captionWidth+captionGap+numberWidth+unitGap),baseline);
            }
            else if(bool(label.getProperties()["console.engraved"])){
                auto heading=b.removeFromTop(24);auto unit=heading.removeFromRight(peak?36:24);
                draw(peak?"PK":"GR",heading,20,FontFace::heading,gold,20);
                draw(peak?"dBFS":"dB",unit,20,FontFace::ui,peak?cream.withAlpha(.85f):juce::Colour(0xffeb883b),20,juce::Justification::right);
                draw(words[1],b.withTrimmedRight(1),36,FontFace::uiStrong,peak?juce::Colour(0xffd4f4ff):juce::Colour(0xffeb883b),54,juce::Justification::right);
            }
            else {const bool prominent=peak&&bool(label.getProperties()["console.prominent"]);
                auto heading=b.removeFromTop(prominent?15:14);auto unit=heading.removeFromRight(peak?32:19);
                text(g,peak?(prominent?"PK":"PEAK"):"GR",heading,11,gold,true);text(g,peak?"dBFS":"dB",unit,11,secondary,false,juce::Justification::centredRight);
                text(g,words[1],b,prominent?27.f:reduction?20.f:17.f,peak?juce::Colour(0xffd4f4ff):label.findColour(juce::Label::textColourId),true,juce::Justification::centredRight);}
            if(gain&&(label.isMouseOver()||label.hasKeyboardFocus(true))){g.setColour(gold);g.drawHorizontalLine(label.getHeight()-2,0.f,float(label.getWidth()));}
            return;
        }
        juce::LookAndFeel_V4::drawLabel(g,label);
    }

    juce::Label* createSliderTextBox(juce::Slider& slider) override
    {
        auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
        const auto id=slider.getComponentID();
        if (bool(slider.getProperties()["qnd.rackAmount"]))
            label->setFont(face(14.f, true));
        if (isMasterSaddle(slider) || id == "output.limiter" || id == "output.amp") {
            auto* value = new Study76ValueLabel(slider);
            label->copyAllExplicitColoursTo(*value);
            delete label;
            label = value;
        }
        if(isMasterSaddle(slider)){label->setComponentID("output.gain.value");label->setFont(face(24,true));label->setJustificationType(juce::Justification::centredRight);}
        if(id=="output.limiter"||id=="output.amp"){
            label->setComponentID(id+".value");label->setFont(face(24,true));
            label->setJustificationType(juce::Justification::centred);label->setKeyboardType(juce::TextInputTarget::decimalKeyboard);
        }
        if(bool(slider.getProperties()["qnd.rowParameter"])){
            auto* rowLabel=new RowValueLabel(slider);label->copyAllExplicitColoursTo(*rowLabel);rowLabel->setFont(label->getFont());delete label;label=rowLabel;
            label->setJustificationType(juce::Justification::centred);label->setKeyboardType(juce::TextInputTarget::decimalKeyboard);
        }
        label->onEditorShow = [label, &slider] {
            if (auto* input = label->getCurrentTextEditor()) {
                if(slider.getComponentID()=="output.limiter"&&slider.getValue()>=0.)input->setText(juce::String(-2.-slider.getValue(),1),false);
                if (isMasterSaddle(slider) && study76::active(slider))
                    input->setText(slider.getValue()<=Processor::masterGainMinimumDb?"-inf":juce::String(slider.getValue(), 1), false);
                if(slider.getComponentID()=="output.amp")input->setText(juce::String(slider.getValue(),1),false);
                if (slider.getComponentID().startsWith("layer.selected.shape.")) {
                    const auto value = slider.getValue();
                    // Original is an idle display label, not editable input.
                    input->setText(std::abs(value) < 0.0005 ? "0" : juce::String(value, 2), false);
                }
                input->selectAll();
            }
        };
        label->onEditorHide = [label, &slider] {
            if (!study76::active(slider)) return;
            juce::Component::SafePointer<juce::Label> safe(label);
            juce::MessageManager::callAsync([safe] {
                if (safe == nullptr || safe->isBeingEdited()) return;
                auto* editor = safe->findParentComponentOfClass<Editor>();
                if (editor != nullptr) editor->restorePerformanceFocus();
            });
        };
        return label;
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& colour,
                              bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced(0.5f);
        const auto& id = b.getComponentID();
        if (id == "program.previous" || id == "program.next") {
            const bool focused = b.hasKeyboardFocus(true);
            if (over || down || focused) {
                g.setColour(presetPhosphor.withAlpha(down ? .2f : .09f));
                g.fillRoundedRectangle(r, 2.f);
            }
            if (focused) {
                g.setColour(presetPhosphor.withAlpha(.62f));
                g.drawRoundedRectangle(r.reduced(1.f), 2.f, 1.f);
            }
            g.setColour(presetPhosphor.withAlpha(b.isEnabled() ? (over || focused ? 1.f : .85f) : .38f));
#if QND_ENABLE_HISTORICAL_GLYPH_ARTWORK
            const auto& rows = id == "program.previous" ? brand::rpgLess : brand::rpgGreater;
            constexpr int pixel = 2;
            const auto origin = b.getLocalBounds().withSizeKeepingCentre(
                brand::rpgBracketWidth * pixel, brand::rpgBracketHeight * pixel).getPosition();
            for (int y = 0; y < brand::rpgBracketHeight; ++y)
                for (int x = 0; x < brand::rpgBracketWidth; ++x)
                    if (rows[size_t(y)] & (1u << (brand::rpgBracketWidth - 1 - x)))
                        g.fillRect(origin.x+x*pixel, origin.y+y*pixel, pixel, pixel);
#else
            const float direction = id == "program.previous" ? -1.f : 1.f;
            const auto centre = r.getCentre();
            juce::Path chevron;
            chevron.startNewSubPath(centre.x - 3.f * direction, centre.y - 6.f);
            chevron.lineTo(centre.x + 3.f * direction, centre.y);
            chevron.lineTo(centre.x - 3.f * direction, centre.y + 6.f);
            g.strokePath(chevron, juce::PathStrokeType(1.75f));
#endif
            return;
        }
        if (study76::active(b)) {
            if (over || down || b.hasKeyboardFocus(true)) {
                g.setColour(study76::amber.withAlpha(down ? .18f : .08f));
                g.fillRoundedRectangle(r, 3.f);
            }
            return;
        }
        g.setColour(colour.withMultipliedBrightness(down ? 0.85f : over ? 1.22f : 1.0f)
                          .withMultipliedAlpha(b.isEnabled() ? 1.0f : 0.4f));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour((over || b.hasKeyboardFocus(true)) ? gold : border);
        g.drawRoundedRectangle(r, 4.0f, 1.0f);
    }

    static void drawHeaderPictogram(juce::Graphics& g, const juce::TextButton& button,
                                    const juce::String& id)
    {
        juce::Graphics::ScopedSaveState origin(g);
        const auto centre = button.getLocalBounds().toFloat().getCentre();
        g.addTransform(juce::AffineTransform::translation(centre.x, centre.y));
        g.setColour(gold.withAlpha(button.isEnabled() ? 1.f : .35f));
        const juce::PathStrokeType stroke(1.15f, juce::PathStrokeType::curved,
                                         juce::PathStrokeType::rounded);
        juce::Path glyph;
        if (id == "program.new") {
            glyph.startNewSubPath(0.f, 7.f);
            glyph.lineTo(-6.f, 7.f);
            glyph.lineTo(-6.f, -7.f);
            glyph.lineTo(1.f, -7.f);
            glyph.lineTo(5.f, -3.f);
            glyph.lineTo(5.f, -.5f);
            glyph.startNewSubPath(1.f, -7.f);
            glyph.lineTo(1.f, -3.f);
            glyph.lineTo(5.f, -3.f);
            glyph.startNewSubPath(1.f, 3.5f);
            glyph.lineTo(8.f, 3.5f);
            glyph.startNewSubPath(4.5f, 0.f);
            glyph.lineTo(4.5f, 7.f);
        } else if (id == "program.save") {
            glyph.startNewSubPath(-7.f, -7.f);
            glyph.lineTo(4.f, -7.f);
            glyph.lineTo(7.f, -4.f);
            glyph.lineTo(7.f, 7.f);
            glyph.lineTo(-7.f, 7.f);
            glyph.closeSubPath();
            glyph.startNewSubPath(-4.f, -7.f);
            glyph.lineTo(-4.f, -2.f);
            glyph.lineTo(3.f, -2.f);
            glyph.lineTo(3.f, -7.f);
            glyph.addRoundedRectangle(-4.f, 1.f, 8.f, 6.f, 1.f);
        } else if (id == "program.load") {
            glyph.startNewSubPath(-7.5f, 6.f);
            glyph.lineTo(-7.5f, -5.f);
            glyph.lineTo(-2.5f, -5.f);
            glyph.lineTo(-.5f, -3.f);
            glyph.lineTo(6.5f, -3.f);
            glyph.lineTo(6.5f, -.5f);
            glyph.startNewSubPath(-7.5f, 6.f);
            glyph.lineTo(-5.f, -.5f);
            glyph.lineTo(8.f, -.5f);
            glyph.lineTo(5.5f, 6.f);
            glyph.closeSubPath();
        } else {
            constexpr int teeth = 8;
            constexpr float step = juce::MathConstants<float>::twoPi / teeth;
            const juce::Point<float> originCentre;
            glyph.startNewSubPath(originCentre.getPointOnCircumference(5.8f, -.32f * step));
            for (int tooth = 0; tooth < teeth; ++tooth) {
                const float angle = step * float(tooth);
                for (const auto [offset, radius] : {std::pair{-.32f, 5.8f}, std::pair{-.23f, 7.6f},
                                                    std::pair{.23f, 7.6f}, std::pair{.32f, 5.8f}}) {
                    glyph.lineTo(originCentre.getPointOnCircumference(radius, angle + offset * step));
                }
            }
            glyph.closeSubPath();
            glyph.addEllipse(-2.45f, -2.45f, 4.9f, 4.9f);
        }
        g.strokePath(glyph, stroke);
    }

    void drawButtonText(juce::Graphics& g,juce::TextButton& button,bool over,bool down) override {
        if (study76::active(button)) return; // The approved control symbols are on the plate.
        const auto& id = button.getComponentID();
        if (id == "program.new" || id == "program.save" || id == "program.load"
            || id == "product.settings") {
            drawHeaderPictogram(g, button, id);
            return;
        }
        if (button.getComponentID() == "program.presets") {
            const float y = button.getHeight() * .5f;
            g.setColour(gold.withAlpha(button.isEnabled() ? 1.f : .35f));
            g.drawRoundedRectangle(8.f, y-6.f, 3.5f, 12.f, .8f, 1.f);
            g.drawRoundedRectangle(12.4f, y-6.f, 3.5f, 12.f, .8f, 1.f);
            g.drawLine(17.f, y-5.5f, 20.f, y+5.5f, 1.2f);
            g.setFont(face(13.f, true));
            g.drawFittedText("Presets", button.getLocalBounds().withTrimmedLeft(23).withTrimmedRight(11),
                             juce::Justification::centredLeft, 1);
            const float x = float(button.getWidth() - 9);
            g.drawLine(x-2.5f,y-1.f,x,y+1.5f,1.f);
            g.drawLine(x,y+1.5f,x+2.5f,y-1.f,1.f);
            return;
        }
        if (button.getComponentID() == "performance.panic" || button.getComponentID() == "product.debug") {
            const auto p = button.getLocalBounds().toFloat().getCentre();
            g.setColour(gold.withAlpha(button.isEnabled() ? 1.f : .35f));
            if (button.getComponentID() == "performance.panic") {
                g.drawRoundedRectangle(p.x-7,p.y-7,14,14,3.f,1.1f);
                g.fillRoundedRectangle(p.x-3,p.y-3,6,6,.7f);
            } else {
                g.drawRoundedRectangle(p.x-4,p.y-5,8,11,3.5f,1.1f);
                g.drawLine(p.x,p.y-1.5f,p.x,p.y+4.5f,1.f);
                g.drawLine(p.x-2,p.y-4.5f,p.x-4,p.y-7,1.f);
                g.drawLine(p.x+2,p.y-4.5f,p.x+4,p.y-7,1.f);
                for (float y : {-2.f,1.f,4.f}) {
                    g.drawLine(p.x-4,p.y+y,p.x-7,p.y+y-1,1.f);
                    g.drawLine(p.x+4,p.y+y,p.x+7,p.y+y-1,1.f);
                }
            }
            return;
        }
        if(button.getComponentID()=="master.shimmer.reset"||button.getComponentID()=="layer.selected.shape.original"){
            const float x=button.getWidth()*.5f,y=button.getHeight()*.5f;g.setColour(gold.withAlpha(button.isEnabled()?1.f:.35f));
            juce::Path arc;arc.startNewSubPath(x-7,y-2);
            arc.cubicTo(x-6,y-7,x,y-9,x+5,y-5);
            arc.cubicTo(x+11,y,x+5,y+10,x-2,y+7);
            arc.cubicTo(x-4,y+6,x-5,y+5,x-6,y+4);
            juce::Path arrow;arrow.startNewSubPath(x-7,y-8);arrow.lineTo(x-7,y-2);arrow.lineTo(x-1,y-2);
            arc.addPath(arrow);arc.applyTransform(arc.getTransformToScaleToFit(x-6,y-6,12,12,true));
            g.strokePath(arc,juce::PathStrokeType(1.1f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));return;
        }
        if(button.getComponentID()=="layer.selected.shape.details"||button.getComponentID()=="browser.details"){
            const float x=button.getWidth()*.5f,y=button.getHeight()*.5f;g.setColour(gold.withAlpha(button.isEnabled()?1.f:.35f));
            g.drawEllipse(x-6,y-6,12,12,1.1f);g.fillEllipse(x-.8f,y-3.8f,1.6f,1.6f);g.drawLine(x,y-1,x,y+3.5f,1.2f);return;
        }
        juce::LookAndFeel_V4::drawButtonText(g,button,over,down);
    }
    void drawRotarySlider(juce::Graphics& g,int x,int y,int width,int height,float position,float start,float end,juce::Slider& slider) override {
        if(bool(slider.getProperties()["qnd.limiterDetent"])){
            const bool enabled=slider.getValue()>=0.;
            const float amount=juce::jlimit(0.f,1.f,float(slider.getValue()/22.));
            const float dialOffset=float(slider.getProperties().getWithDefault("qnd.limiterDialOffset",0.f));
            const float cx=x+width*.5f,cy=y+height*.49f+dialOffset,r=juce::jmin(22.f,juce::jmin(width*.31f,height*.36f));
            const juce::Colour amber(0xffeb883b);const auto body=juce::Rectangle<float>(cx-r,cy-r,2*r,2*r);
            const float minimum=-2.18f,maximum=2.18f,angle=enabled?minimum+amount*(maximum-minimum):-2.6f;
            juce::Path track;track.addCentredArc(cx,cy,r+5,r+5,0,minimum,maximum,true);
            g.setColour(juce::Colour(0xff34444d));g.strokePath(track,juce::PathStrokeType(1.2f));
            if(enabled){juce::Path active;active.addCentredArc(cx,cy,r+5,r+5,0,minimum,angle,true);
                g.setColour(amber.withAlpha(.8f));g.strokePath(active,juce::PathStrokeType(1.4f));}
            for(int tick=0;tick<=4;++tick){const float a=minimum+float(tick)*(maximum-minimum)/4.f;
                g.setColour(secondary.withAlpha(.6f));g.drawLine(cx+std::sin(a)*(r+7),cy-std::cos(a)*(r+7),cx+std::sin(a)*(r+9),cy-std::cos(a)*(r+9),.8f);}
            g.setColour(enabled?secondary.withAlpha(.5f):cream);
            g.fillEllipse(cx+std::sin(-2.6f)*(r+6)-1.4f,cy-std::cos(-2.6f)*(r+6)-1.4f,2.8f,2.8f);
            g.setColour(juce::Colours::black.withAlpha(.85f));g.fillEllipse(body.expanded(2).translated(0,2));
            juce::ColourGradient finish(juce::Colour(0xff3f494e),cx-r,cy-r,juce::Colour(0xff080b0e),cx+r,cy+r,false);
            finish.addColour(.38,juce::Colour(0xff171d21));finish.addColour(.64,juce::Colour(0xff20292f));g.setGradientFill(finish);g.fillEllipse(body);
            g.setColour(juce::Colour(0xff53616a));g.drawEllipse(body,.7f);
            for(int i=0;i<20;++i){const float a=float(i)*juce::MathConstants<float>::twoPi/20.f;
                g.setColour(juce::Colours::black.withAlpha(.38f));g.drawLine(cx+std::sin(a)*(r-2),cy-std::cos(a)*(r-2),cx+std::sin(a)*r,cy-std::cos(a)*r,.7f);}
            g.setColour(cream);g.drawLine(cx+std::sin(angle)*r*.25f,cy-std::cos(angle)*r*.25f,cx+std::sin(angle)*r*.78f,cy-std::cos(angle)*r*.78f,1.7f);
            const juce::Rectangle<float> lamp(cx+31.f,float(y)+6.f+dialOffset,4.f,4.f);
            if(enabled){g.setColour(amber.withAlpha(.14f));g.fillEllipse(lamp.expanded(2));}
            g.setColour(enabled?amber:juce::Colour(0xff443329));g.fillEllipse(lamp);
            if(slider.hasKeyboardFocus(true)){g.setColour(gold);g.drawEllipse(body.expanded(3),1);}return;
        }
        const float diameter=juce::jmin(bool(slider.getProperties()["qnd.compactEq"])?37.f:49.f,float(juce::jmin(width,height))-5.f),r=diameter*.5f;
        const float cx=x+width*.5f,cy=y+height*.5f,alpha=slider.isEnabled()?1.f:.28f;
        const auto knob=juce::Rectangle<float>(cx-r,cy-r,diameter,diameter);
        g.setColour(juce::Colours::black.withAlpha(.5f*alpha));g.fillEllipse(knob.translated(1,2).expanded(2));
        juce::ColourGradient material(juce::Colour(0xff4b4a43).withAlpha(alpha),cx-r,cy-r,juce::Colour(0xff202222).withAlpha(alpha),cx+r,cy+r,false);
        material.addColour(.48,juce::Colour(0xff2b2d2a).withAlpha(alpha));g.setGradientFill(material);g.fillEllipse(knob);
        const auto display = layerEffectDisplay(slider);
        const bool ordinary = display == LayerEffectDisplay::ordinary;
        const bool active = display == LayerEffectDisplay::active;
        const bool dark = layerEffectDark(display);
        g.setColour((dark ? secondary : gold).withAlpha((dark ? .27f : .50f)*alpha));g.drawEllipse(knob,1);
        juce::Path range;range.addCentredArc(cx,cy,r+2,r+2,0,start,end,true);g.setColour(border.withAlpha(alpha));g.strokePath(range,juce::PathStrokeType(1.4f));
        const float angle = display == LayerEffectDisplay::off ? start : start + position*(end-start);
        if (ordinary || active) {
            juce::Path value;value.addCentredArc(cx,cy,r+2,r+2,0,start,angle,true);
            if (active) {
                g.setColour(effectAmber.withAlpha(.22f*alpha));
                g.strokePath(value,juce::PathStrokeType(4.5f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
            }
            g.setColour((active ? effectAmber : gold).withAlpha(alpha));
            g.strokePath(value,juce::PathStrokeType(active ? 2.f : 1.4f));
        }
        const juce::Point<float> direction {std::sin(angle), -std::cos(angle)};
        const juce::Point<float> centre {cx, cy};
        const juce::Line<float> pointer {centre + direction*(r*.35f), centre + direction*(r*.78f)};
        if (active) {
            g.setColour(effectAmber.withAlpha(.26f*alpha));
            g.drawLine(pointer, 4.5f);
        }
        const auto pointerColour = ordinary ? cream : active ? effectAmber.brighter(.3f)
            : dark ? secondary.withAlpha(.5f) : effectAmber.withAlpha(.59f);
        g.setColour(pointerColour.withMultipliedAlpha(alpha));
        g.drawLine(pointer, active ? 2.3f : 2.f);
        if(slider.hasKeyboardFocus(true)){g.setColour(gold);g.drawEllipse(knob.expanded(4),1);}
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minPos, float maxPos, const juce::Slider::SliderStyle style,
                          juce::Slider& slider) override
    {
        if ((slider.getComponentID() == "output.limiter" || slider.getComponentID()=="output.amp") && study76::active(slider)) return;
        if(style==juce::Slider::LinearHorizontal&&bool(slider.getProperties()["qnd.instrumentStrip"])){
            const juce::Colour amber(0xffeb883b),muted(0xffa8b2b8);
            const bool enabled=slider.getValue()>=0.;
            const float off=slider.getPositionOfValue(-1.),first=slider.getPositionOfValue(0.),last=slider.getPositionOfValue(22.);
            const float mid=float(y)+float(height)*.5f,thumb=slider.getPositionOfValue(slider.getValue());
            g.setColour(juce::Colour(0xff05080a));g.fillRoundedRectangle(first-4.f,mid-2.f,last-first+8.f,5.f,2.f);
            g.setColour(juce::Colour(0xff455059));g.drawHorizontalLine(juce::roundToInt(mid),first,last);
            for(int tick=0;tick<5;++tick){const float tickX=first+(last-first)*float(tick)/4.f;g.drawVerticalLine(juce::roundToInt(tickX),mid+6.f,mid+9.f);}
            if(enabled){g.setColour(amber.withAlpha(.55f));g.drawHorizontalLine(juce::roundToInt(mid),first,thumb);}
            g.setColour(enabled?muted:cream);g.drawEllipse(off-2.f,mid-2.f,4.f,4.f,1.f);
            const auto grip=juce::Rectangle<float>(thumb-8.f,mid-6.f,16.f,13.f);
            g.setColour(juce::Colours::black.withAlpha(.8f));g.fillRoundedRectangle(grip.translated(0,2),2.f);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff596065),thumb,grip.getY(),juce::Colour(0xff0b0e10),thumb,grip.getBottom(),false));g.fillRoundedRectangle(grip,2.f);
            g.setColour(juce::Colour(0xff70767a));g.drawRoundedRectangle(grip.reduced(.5f),2.f,.7f);
            g.setColour(enabled?cream:muted);g.drawVerticalLine(juce::roundToInt(thumb),mid-3.f,mid+4.f);
            if(slider.hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(grip.expanded(2.f),3.f,1.f);}
            return;
        }
        if (style == juce::Slider::LinearVertical && isMasterSaddle(slider)) {
            juce::Graphics::ScopedSaveState state(g);
            const bool newRail = study76::active(slider);
            const bool dragging = bool(slider.getProperties()["qnd.study76.drag"]);
            const auto& image = newRail ? (dragging ? study76DragCap : study76RestCap) : masterCap;
            const float h=masterCapHeight(slider),w=h*float(image.getWidth())/float(juce::jmax(1, image.getHeight()));
            const auto cap=juce::Rectangle<float>(float(x)+float(width)*.5f-w*.5f,sliderPos-h*.5f,w,h);
            auto& props=slider.getProperties();
            props.set("fader.cap.x",cap.getX());props.set("fader.cap.y",cap.getY());
            props.set("fader.cap.width",cap.getWidth());props.set("fader.cap.height",cap.getHeight());
            props.set("gain.cap.width",cap.getWidth());props.set("gain.cap.height",cap.getHeight());
            props.set("fader.centre.y",sliderPos);
            if (!newRail) {
                const auto shadow=cap.reduced(w*.19f,h*.10f).translated(1.0f,4.f);
                g.setColour(juce::Colours::black.withAlpha(.52f));g.fillRoundedRectangle(shadow,5.f);
            }
            g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
            g.setOpacity(slider.isEnabled()?1.f:.3f);
            g.drawImage(image,cap,juce::RectanglePlacement::stretchToFit);
            if(slider.hasKeyboardFocus(true)){
                g.setColour(gold.withAlpha(.8f));g.drawRoundedRectangle(cap.reduced(w*.15f,h*.065f).expanded(2.f),5.f,1.f);
            }
            return;
        }
        if (style == juce::Slider::LinearVertical && bool(slider.getProperties()["qnd.graphic8"])) {
            juce::Graphics::ScopedSaveState state(g);
            const float cx=float(x)+float(width)*.5f;
            g.setColour(juce::Colour(0xff090b0b));g.fillRoundedRectangle(cx-2.f,float(y),4.f,float(height),2.f);
            g.setColour(border);g.drawVerticalLine(int(cx),float(y),float(y+height));
            const bool narrow=bool(slider.getProperties()["qnd.narrowEqOutput"]);
            const float capWidth=narrow?32.f:40.f,capHeight=narrow?40.f:50.f;
            const auto cap=juce::Rectangle<float>(cx-capWidth*.5f,sliderPos-capHeight*.5f,capWidth,capHeight);
            g.setColour(juce::Colours::black.withAlpha(.65f));g.fillRoundedRectangle(cap.reduced(capWidth*.2f,capHeight*.14f).translated(1,3),3.f);
            g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
            g.setOpacity(slider.isEnabled()?1.f:.3f);
            const auto& image=bool(slider.getProperties()["qnd.graphicOutput"])?eqRedCap:eqBlackCap;
            g.drawImage(image,cap,juce::RectanglePlacement::stretchToFit);
            if(slider.isMouseOverOrDragging()||slider.hasKeyboardFocus(true)){
                g.setColour(gold);g.drawRoundedRectangle(cap.reduced(6,3),3.f,1.f);
            }
            return;
        }
        if (style != juce::Slider::LinearHorizontal) {
            juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minPos, maxPos, style, slider);
            return;
        }
        // Bitmap materials are decoded once when the editor's theme is created.
        // JUCE still owns hit testing, value laws, text entry and all gestures.
        if (bool(slider.getProperties()["qnd.noritakeFader"])) {
            drawNoritakeFader(g,x,y,width,height,sliderPos,slider);
            return;
        }
        juce::Graphics::ScopedSaveState state(g);
        const auto alpha = slider.isEnabled() ? 1.0f : 0.28f;
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        const auto mid = float(y) + float(height) * 0.5f;
        const auto track = juce::Rectangle<float>(float(x) - 4.0f, mid - 2.2f, float(width) + 8.0f, 4.4f);
        g.setColour(juce::Colour(0xff0b0c0c).withAlpha(alpha));
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(juce::Colour(0xff464540).withAlpha(0.6f * alpha));
        g.drawRoundedRectangle(track, 2.0f, 0.7f);
        const auto trim = slider.findColour(juce::Slider::trackColourId);
        g.setColour(trim.withAlpha(0.8f * alpha));
        if (slider.getComponentID().startsWith("layer.selected.shape.")) {
            const float original = float(x) + float(width) * 0.5f;
            g.fillRoundedRectangle(juce::jmin(original, sliderPos), mid - 0.6f,
                                   std::abs(sliderPos - original), 1.2f, 0.6f);
            g.setColour(secondary.withAlpha(alpha));
            g.drawVerticalLine(int(original), mid - 5.0f, mid + 5.0f);
        } else {
            g.fillRoundedRectangle(float(x), mid - 0.6f,
                                   juce::jmax(0.0f, sliderPos - float(x)), 1.2f, 0.6f);
        }
        const bool compact = slider.getComponentID().startsWith("layer.selected.effect.")
                          || slider.getComponentID().startsWith("master.slot.");
        const auto& image = compact ? consoleCap : saddleCap;
        const float capHeight = juce::jmin(compact ? 14.0f : 20.0f, float(height) - 1.0f);
        const float capWidth = capHeight * float(image.getWidth()) / float(image.getHeight());
        const auto cap = juce::Rectangle<float>(sliderPos - capWidth * 0.5f, mid - capHeight * 0.5f,
                                                capWidth, capHeight);
        g.setColour(juce::Colours::black.withAlpha(0.48f * alpha));
        g.fillRoundedRectangle(cap.reduced(1.5f).translated(0.8f, 1.5f), 1.5f);
        g.setOpacity(alpha);
        g.drawImage(image, cap, juce::RectanglePlacement::stretchToFit);
        // Keep the baked ivory inlay readable at native UI size and high DPI.
        g.setColour(juce::Colour(0xffd8cfbb).withAlpha(alpha));
        g.drawLine(sliderPos, cap.getY() + capHeight * 0.19f,
                   sliderPos, cap.getBottom() - capHeight * 0.19f, 1.0f);
        if (slider.isEnabled() && slider.hasKeyboardFocus(true)) {
            g.setColour(gold.withAlpha(0.7f));
            g.drawRoundedRectangle(cap.expanded(1.0f), 2.5f, 0.8f);
        }
    }

    int getSliderThumbRadius(juce::Slider& slider) override
    {
        if(bool(slider.getProperties()["qnd.graphic8"]))return bool(slider.getProperties()["qnd.narrowEqOutput"])?20:25;
        if(isMasterSaddle(slider))return int(std::ceil(masterCapHeight(slider)*.5f));
        if(bool(slider.getProperties()["qnd.noritakeFader"]))return 14;
        return slider.getSliderStyle() == juce::Slider::LinearHorizontal
            ? 10 : juce::LookAndFeel_V4::getSliderThumbRadius(slider);
    }

    juce::Slider::SliderLayout getSliderLayout(juce::Slider& slider) override {
        if ((slider.getComponentID() == "output.limiter" || slider.getComponentID()=="output.amp") && study76::active(slider))
            return {{}, slider.getLocalBounds()};
        if(slider.getComponentID()=="output.limiter"&&bool(slider.getProperties()["qnd.instrumentStrip"])){
            juce::Slider::SliderLayout result;
            result.sliderBounds={6,34,slider.getWidth()-22,2};
            result.textBoxBounds={52,0,slider.getWidth()-58,24};
            return result;
        }
        if(!isMasterSaddle(slider))return juce::LookAndFeel_V4::getSliderLayout(slider);
        juce::Slider::SliderLayout result;
        if(slider.getProperties().contains("fader.travel.bottom")){
            const int top=int(slider.getProperties()["fader.travel.top"]),bottom=int(slider.getProperties()["fader.travel.bottom"]);
            result.sliderBounds={0,top,slider.getWidth(),bottom-top};
        }else result.sliderBounds=slider.getLocalBounds().withTrimmedBottom(31).reduced(0,getSliderThumbRadius(slider));
        result.textBoxBounds={0,int(slider.getProperties().getWithDefault("fader.readout.y",slider.getHeight()-24)),
            slider.getWidth(),int(slider.getProperties().getWithDefault("fader.readout.height",24))};
        return result;
    }

private:
    void drawNoritakeFader(juce::Graphics& g, int x, int y, int width, int height,
                          float position, juce::Slider& slider) const
    {
        const bool dragging = slider.isEnabled() && slider.isMouseButtonDown();
        const float mid = float(y)+float(height)*.5f;
        const float start = float(x);

        if (slider.getComponentID().startsWith("layer.selected.shape.")) {
            drawLayerFader(g, start, mid, float(width), float(height), position, slider);
            return;
        }

        const bool bypassed = bool(slider.getProperties()[masterAmountBypassedProperty]);
        const auto accent = masterFaderRed;
        const auto opacity = !slider.isEnabled() ? .38f : bypassed ? .72f : 1.f;
        const auto well = juce::Rectangle<float>(float(x)-5.f,mid-4.5f,float(width)+10.f,9.f);
        const auto inset = well.reduced(1.4f,1.3f);

        juce::Graphics::ScopedSaveState state(g);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff384146).withAlpha(opacity),
            well.getX(),well.getY(),juce::Colour(0xff0b0d0f).withAlpha(opacity),
            well.getX(),well.getBottom(),false));
        g.fillRoundedRectangle(well,3.f);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff040607).withAlpha(opacity),
            inset.getX(),inset.getY(),juce::Colour(0xff192024).withAlpha(opacity),
            inset.getX(),inset.getBottom(),false));
        g.fillRoundedRectangle(inset,2.f);
        g.setColour(juce::Colour(0xff020304).withAlpha(.78f*opacity));
        g.fillRoundedRectangle(inset.withSizeKeepingCentre(inset.getWidth()-3.f,2.7f),1.f);
        g.setColour(juce::Colour(0xff66858c).withAlpha(.25f*opacity));
        g.drawLine(inset.getX()+2.f,mid+2.2f,inset.getRight()-2.f,mid+2.2f,.65f);
        if (!bypassed) {
            g.setColour(accent.withAlpha((dragging ? .78f : .5f) * opacity));
            g.fillRoundedRectangle(juce::jmin(start, position), mid - .6f,
                                   std::abs(position - start), 1.2f, .6f);
        }
        const auto& sprite = bypassed ? masterGhostCap : dragging ? study76DragCap : study76RestCap;
        // Rotate the authored Master cap with one scale on both axes.
        const float capHeight = juce::jlimit(1.f,14.f,float(height)-1.f);
        const float scale = capHeight / float(sprite.getWidth());
        const float capWidth = float(sprite.getHeight())*scale;
        const auto cap = juce::Rectangle<float>(position-capWidth*.5f,mid-capHeight*.5f,capWidth,capHeight);
        g.setColour(juce::Colours::black.withAlpha(.58f*opacity));
        g.fillRoundedRectangle(cap.reduced(1.f,1.4f).translated(.6f,1.3f),2.f);
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.setOpacity(bypassed ? .45f : opacity);
        g.drawImageTransformed(sprite,juce::AffineTransform::translation(-sprite.getWidth()*.5f,-sprite.getHeight()*.5f)
            .rotated(juce::MathConstants<float>::halfPi).scaled(scale).translated(position,mid));
        if (slider.isEnabled() && slider.hasKeyboardFocus(true)) {
            g.setColour((bypassed ? secondary : accent.interpolatedWith(cream, .4f)).withAlpha(.8f));
            g.drawRoundedRectangle(cap.expanded(1.f),2.f,.85f);
        }
    }

    void drawLayerFader(juce::Graphics& g, float start, float mid, float travel, float height,
                        float position, juce::Slider& slider) const
    {
        const int slot = int(slider.getProperties().getWithDefault("qnd.noritakeLayer", -1));
        const auto frame = juce::isPositiveAndBelow(slot, Processor::layerCount)
            ? size_t(slot) : layerFaderCaps.size() - 1;
        const float opacity = slider.isEnabled() ? 1.f : .38f;
        const float scale = juce::jlimit(.25f, 1.f, (height - 1.f) / 13.f);
        const auto well = juce::Rectangle<float>(start - 10.f, mid - 5.5f * scale,
                                                 travel + 20.f, 11.f * scale);
        const auto lip = well.reduced(1.2f, 1.2f * scale);

        juce::Graphics::ScopedSaveState state(g);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff0a0c0e).withAlpha(opacity),
            well.getX(), well.getY(), juce::Colour(0xff3a4247).withAlpha(opacity),
            well.getX(), well.getBottom(), false));
        g.fillRect(well);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff343c42).withAlpha(opacity),
            lip.getX(), lip.getY(), juce::Colour(0xff1a1e21).withAlpha(opacity),
            lip.getX(), lip.getBottom(), false));
        g.fillRect(lip);
        g.setColour(juce::Colour(0xff050608).withAlpha(opacity));
        g.fillRect(lip.withSizeKeepingCentre(lip.getWidth() - 2.f, 3.1f * scale));

        // Light the upper bevel and its short returns at the square ends.
        const auto returns = well.withTrimmedTop(scale).withHeight(4.f * scale);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff536068).withAlpha(opacity),
            returns.getX(), returns.getY(), juce::Colour(0xff30383d).withAlpha(opacity),
            returns.getX(), returns.getBottom(), false));
        g.fillRect(returns.withWidth(1.f));
        g.fillRect(returns.withLeft(returns.getRight() - 1.f));
        g.setColour(juce::Colour(0xff5d6971).withAlpha(opacity));
        g.fillRect(well.withHeight(scale));

        // The scale is etched into both ledges of the well.
        constexpr int intervals = 12;
        for (int i = 0; i <= intervals; ++i) {
            const float x = start + travel * float(i) / float(intervals);
            const bool major = i % (intervals / 2) == 0;
            const float tickHeight = (major ? 2.1f : 1.35f) * scale;
            const float tickWidth = major ? 1.2f : .8f;
            g.setColour(juce::Colour(0xffc4d1d1).withAlpha((major ? .7f : .36f) * opacity));
            g.fillRect(x - tickWidth * .5f, mid - 1.85f * scale - tickHeight, tickWidth, tickHeight);
            g.fillRect(x - tickWidth * .5f, mid + 1.85f * scale, tickWidth, tickHeight);
        }

        const auto grip = juce::Rectangle<float>(18.f * scale, 9.f * scale).withCentre({position, mid});
        g.setColour(juce::Colours::black.withAlpha(.56f * opacity));
        g.fillRoundedRectangle(grip.translated(.35f, .85f), 1.6f);
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.setOpacity(opacity);
        g.drawImage(layerFaderCaps[frame],
            juce::Rectangle<float>(22.f * scale, 13.f * scale).withCentre(grip.getCentre()),
            juce::RectanglePlacement::stretchToFit);
        if (slider.isEnabled() && (slider.isMouseButtonDown() || slider.hasKeyboardFocus(true))) {
            g.setColour(layerIdentityColour(slot).interpolatedWith(cream, .4f).withAlpha(.75f));
            g.drawRoundedRectangle(grip.expanded(.8f), 1.4f, .85f);
        }
    }

    RpgNumericReadout rpgReadout;
    const std::array<juce::Image, Processor::layerCount + 1> layerFaderCaps = [] {
        const auto atlas = juce::ImageCache::getFromMemory(QndFaderData::layer_fader_caps_png,
                                                         QndFaderData::layer_fader_caps_pngSize);
        std::array<juce::Image, Processor::layerCount + 1> frames;
        constexpr int frameWidth = 132, frameHeight = 78;
        jassert(atlas.getWidth() == int(frames.size()) * frameWidth && atlas.getHeight() == frameHeight);
        for (size_t index = 0; index < frames.size(); ++index)
            frames[index] = atlas.getClippedImage({int(index) * frameWidth, 0, frameWidth, frameHeight});
        return frames;
    }();
    const juce::Image study76RestCap = juce::ImageCache::getFromMemory(QndStudy76Data::study76_saddle_rest_png, QndStudy76Data::study76_saddle_rest_pngSize);
    const juce::Image study76DragCap = juce::ImageCache::getFromMemory(QndStudy76Data::study76_saddle_drag_png, QndStudy76Data::study76_saddle_drag_pngSize);
    const juce::Image masterGhostCap = [this] {
        auto ghost = study76RestCap.createCopy();
        ghost.desaturate();
        return ghost;
    }();
    const juce::Image saddleCap = juce::ImageCache::getFromMemory(QndFaderData::saddlecap_png, QndFaderData::saddlecap_pngSize);
    const juce::Image consoleCap = juce::ImageCache::getFromMemory(QndFaderData::consolecap_png, QndFaderData::consolecap_pngSize);
    const juce::Image masterCap = juce::ImageCache::getFromMemory(QndFaderData::soundcraft_saddle_png, QndFaderData::soundcraft_saddle_pngSize);
    const juce::Image eqBlackCap = juce::ImageCache::getFromMemory(QndFaderData::eq_saddle_black_png, QndFaderData::eq_saddle_black_pngSize);
    const juce::Image eqRedCap = juce::ImageCache::getFromMemory(QndFaderData::eq_saddle_red_png, QndFaderData::eq_saddle_red_pngSize);
};

class Editor::CompatibilityButton final : public juce::TextButton {
public:
    CompatibilityButton() : juce::TextButton("All compatibility addresses  OFF")
    {
        setComponentID("browser.compatibility");
        setName("All compatibility addresses");
        setTitle(getName());
        setClickingTogglesState(true);
        setToggleState(false, juce::dontSendNotification);
        setWantsKeyboardFocus(true);
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(.5f);
        const bool on = getToggleState();
        g.setColour(on ? juce::Colour(0xff253b39) : raised.withMultipliedBrightness(down ? .85f : over ? 1.22f : 1.f));
        g.fillRoundedRectangle(bounds,4.f);
        g.setColour(on ? juce::Colour(0xff8ed8c8) : over ? gold : border);
        g.drawRoundedRectangle(bounds,4.f,1.f);
        const auto centre = bounds.getCentre();
        g.setColour(on ? juce::Colour(0xffb3f1e1) : gold);
        for (int i = -1; i <= 1; ++i) {
            const float y = centre.y + float(i)*4.f;
            g.fillRoundedRectangle(centre.x-6.f,y-1.f,3.f,2.f,.45f);
            g.drawLine(centre.x-1.f,y,centre.x+6.f,y,1.f);
        }
        if (hasKeyboardFocus(false)) {
            g.setColour(getToggleState() ? ink : gold);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 3.0f, 1.1f);
        }
    }
    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto modifiers = key.getModifiers();
        if (isEnabled() && key.isKeyCode(juce::KeyPress::spaceKey)
            && !modifiers.isCtrlDown() && !modifiers.isAltDown() && !modifiers.isCommandDown()) {
            if (!spaceHeld) triggerClick();
            spaceHeld = true;
            return true;
        }
        return juce::TextButton::keyPressed(key);
    }
    bool keyStateChanged(bool isDown) override
    {
        if (!juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::spaceKey)) spaceHeld = false;
        return juce::TextButton::keyStateChanged(isDown);
    }
    void focusLost(FocusChangeType type) override
    {
        spaceHeld = false;
        juce::TextButton::focusLost(type);
    }
private:
    bool spaceHeld = false;
};

bool Editor::AboutWordmark::hitTest(int x, int y)
{
    // The version badge sits to the right of DESIGNER.
    return getLocalBounds().contains(x, y) && (y < 39 || x < 138);
}

void Editor::AboutWordmark::paintButton(juce::Graphics& g, bool over, bool down)
{
    if (over || hasKeyboardFocus(true)) {
        g.setColour(gold.withAlpha(down ? .95f : .65f));
        g.drawHorizontalLine(58, 17.f, 82.f);
    }
}

#if QND_ENABLE_MASTER_SEAL_ARTWORK
class Editor::MasterOrnament final : public juce::Button {
public:
    MasterOrnament() : juce::Button(juce::String::fromUTF8("About ROMn\xc3\xa9zia"))
    {
        setComponentID("master.ornament");
        setTitle(getName());
        setTooltip(getName());
        setWantsKeyboardFocus(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);

        int size = 0;
        const auto* data = QndBrandData::getNamedResource("masterroundseal_png", size);
        const auto art = data ? juce::ImageFileFormat::loadFrom(data, size_t(size)) : juce::Image{};
        const bool sourceLoaded = art.isValid() && art.hasAlphaChannel();
        getProperties().set("sourceLoaded", sourceLoaded);
        setEnabled(sourceLoaded);
        if (!sourceLoaded) return;

        cache = juce::Image(juce::Image::ARGB, width * 2, height * 2, true);
        juce::Graphics g(cache);
        g.addTransform(juce::AffineTransform::scale(2.f));
        const auto bounds = juce::Rectangle<float>(float(width), float(height));
        const auto centre = bounds.getCentre();
        const auto glowCentre = centre.translated(0.f, 1.f);
        {
            juce::Graphics::ScopedSaveState halo(g);
            g.addTransform(juce::AffineTransform::scale(1.f, .51f, glowCentre.x, glowCentre.y));
            auto glow = juce::ColourGradient(juce::Colour(0xffffb441).withAlpha(.20f),
                                              glowCentre, juce::Colour(0x00ffb441),
                                              glowCentre.translated(66.f, 0.f), true);
            glow.addColour(.5, juce::Colour(0xffffb441).withAlpha(.055f));
            g.setGradientFill(glow);
            g.fillEllipse(juce::Rectangle<float>(132.f, 132.f).withCentre(glowCentre));
        }
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImage(art, bounds);
        getProperties().set("cacheBuilds", 1);
        getProperties().set("cacheBytes", cache.getWidth() * cache.getHeight() * 4);
    }

    bool hitTest(int x, int y) override
    {
        const auto delta = juce::Point<float>(float(x), float(y)) - getLocalBounds().toFloat().getCentre();
        return cache.isValid() && delta.getDistanceFromOrigin() <= sealRadius;
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (!cache.isValid()) return;
        const auto bounds = getLocalBounds().toFloat();
        g.drawImage(cache, bounds.withSizeKeepingCentre(float(width), float(height)));
        if (over || hasKeyboardFocus(true)) {
            g.setColour(gold.withAlpha(down ? .9f : .6f));
            const float diameter = sealRadius * 2.f;
            g.drawEllipse(bounds.withSizeKeepingCentre(diameter, diameter), .9f);
        }
    }

private:
    static constexpr int width = 144, height = 64;
    static constexpr float sealRadius = 24.f;
    juce::Image cache;
};
#else
class Editor::MasterOrnament final : public juce::Component {};
#endif

class Editor::OutputConsoleMeter final : public juce::Component,
                                    public juce::SettableTooltipClient {
public:
    OutputConsoleMeter()
    {
        setComponentID("output.vu");setName("Gehenna output console meter");setTitle(getName());
        setDescription("Independent left and right output levels, held sample peaks and live output protection gain reduction.");
        setWantsKeyboardFocus(false);setLevels({},0.f);
    }
    std::function<void()> onReset;
    juce::Rectangle<int> signalField() const {
        if (isStudy76()) {
            const study76::FaceGeometry geometry(getLocalBounds().toFloat());
            const int top = juce::roundToInt(geometry.rowY(study76::rows - 1));
            const int bottom = juce::roundToInt(geometry.rowY(0));
            const int left = juce::roundToInt(float(getWidth()) * .20f);
            return {left, top, juce::jmax(1, getWidth() - 2 * left), juce::jmax(1, bottom - top)};
        }
        const bool conceptB=int(getProperties()["console.style"])==1;
        return {30,88,juce::jmax(1,getWidth()-60),juce::jmax(1,getHeight()-(conceptB?326:240))};
    }
    bool isStudy76() const { return int(getProperties()["console.style"]) == study76::style; }
    void resized() override {
        getProperties().set("meter.row.count", isStudy76() ? study76::rows : 60);
        getProperties().set("meter.gain.floor.y", isStudy76()
            ? signalField().getBottom()
            : signalField().getBottom());
        const auto field=signalField();
        for(const auto& entry:std::array<std::pair<const char*,int>,4>{{{"x",field.getX()},{"y",field.getY()},{"width",field.getWidth()},{"height",field.getHeight()}}})
            getProperties().set(juce::String("meter.field.")+entry.first,entry.second);
    }
    void setLevels(const Processor::ConsoleLevels& levels,float elapsed)
    {
        generation=levels.generation;state.update(levels,elapsed);
        for(size_t i=0;i<2;++i){
            const auto prefix=i==0?"meter.left.":"meter.right.";
            getProperties().set(juce::String(prefix)+"average",state.average[i]);
            getProperties().set(juce::String(prefix)+"rms",state.rms[i]);
            getProperties().set(juce::String(prefix)+"eco", !state.hasSignal(i));
            getProperties().set(juce::String(prefix)+"peak",state.heldPeak[i]);
            const float position = isStudy76() ? float(study76::nearestRow(state.heldPeak[i])) / float(study76::rows - 1)
                                               : ConsoleMeterState::levelPosition(state.heldPeak[i]);
            getProperties().set(juce::String(prefix)+"position",position);
            getProperties().set(juce::String(prefix)+"clip",state.heldPeak[i]>=0.f);
        }
        getProperties().set("meter.gr.live",state.liveReduction);getProperties().set("meter.gr.maximum",state.maximumReduction);
        getProperties().set("meter.gr.position",ConsoleMeterState::reductionPosition(state.liveReduction));
        const auto reading=[](float db){return db<=consoleSilenceDbFS?juce::String("--"):juce::String(db,1);};
        technicalInfo=juce::String("L / R delivered output\nCyan: sine-calibrated VU-style average, 300 ms to 99%."
            "\nIce-white: sample peak, 1 s hold then 12 dB/s fall. Not true peak.")
            + juce::String(isStudy76() ? "\nBlue numbers: per-channel RMS. Red peak: delivered sample peak at or above 0 dBFS."
                                       : "\nHot amber: upper six dB; red requires a delivered sample peak at or above 0 dBFS.")
            + juce::String(isStudy76() ? "\nOutput scale: -132 to 0 dBFS."
                                       : "\nFixed -60 to 0 dBFS scale; reference mark -18 dBFS.")
            +
            "\nAmber: linked output-protection GR, 0..24 dB bottom-up."
            "\nBefore protection peak: "+reading(state.maximumPre)+" dBFS"
            "\nDelivered peak: "+reading(state.maximumOutput)+" dBFS"
            "\nLive GR: "+juce::String(state.liveReduction,1)+" dB / maximum GR: "+juce::String(state.maximumReduction,1)+" dB"
            "\nMaxima since opening/reset; click the scale or housing to reset readings. Audio is unchanged.";
        setTooltip("Blue shows stereo output. Amber shows limiter reduction. Pale marks hold peaks. Click to clear peak history.");
        setDescription(getTooltip());
        repaint();
    }
    void mouseDown(const juce::MouseEvent& event) override {
        if(!event.mods.isLeftButtonDown())return;
        const auto average=state.average;const auto rms=state.rms;const auto live=state.liveReduction;
        state.reset(generation);if(onReset)onReset();
        Processor::ConsoleLevels cleared;cleared.generation=generation;cleared.averageDb=average;cleared.rmsDb=rms;
        cleared.liveReductionDb=live;setLevels(cleared,0.f);
    }
    void paint(juce::Graphics& g) override
    {
        if (isStudy76()) { paintStudy76(g); return; }
        const juce::Colour cyan(0xff72d9f7),amber(0xffeb883b),ice(0xffd4f4ff),red(0xffe75e52);
        const auto outer=getLocalBounds().toFloat().reduced(.5f);
        juce::ColourGradient shell(juce::Colour(0xff25313a),0,0,juce::Colour(0xff080d12),float(getWidth()),0,false);
        shell.addColour(.15,juce::Colour(0xff101820));shell.addColour(.84,juce::Colour(0xff111922));
        g.setGradientFill(shell);g.fillRoundedRectangle(outer,8.f);
        g.setColour(juce::Colour(0xff42505a));g.drawRoundedRectangle(outer,8.f,1.f);
        g.setColour(juce::Colours::white.withAlpha(.035f));g.drawRoundedRectangle(outer.reduced(2.f),6.f,1.f);
        g.setColour(gold);g.setFont(designFont(19.f,FontFace::heading));
        g.drawFittedText("Master",{8,17,getWidth()-16,27},juce::Justification::centred,1);
        const auto field=signalField().toFloat();
        const auto well=field.expanded(5.f,7.f);
        g.setColour(juce::Colours::black.withAlpha(.8f));g.fillRoundedRectangle(well.expanded(2.f),4.f);
        g.setColour(juce::Colour(0xff1e2b35));g.drawRoundedRectangle(well,3.f,1.f);
        g.setColour(juce::Colour(0xff02070b));g.fillRoundedRectangle(well.reduced(1.f),2.f);
        const float railW=field.getWidth()*.30f,space=field.getWidth()*.10f;
        const float centres[]{field.getX()+space+railW*.5f,field.getRight()-space-railW*.5f};
        for(int db:{0,-6,-12,-18,-24,-36,-48,-60}){
            const float yy=field.getBottom()-ConsoleMeterState::levelPosition(float(db))*field.getHeight();
            text(g,juce::String(db),{0,int(yy)-7,21,14},10.f,db==0?ice:juce::Colour(0xff8eb6c7),false,juce::Justification::centredRight);
            g.setColour(cyan.withAlpha(db==-18?.6f:.25f));g.drawLine(field.getX()-6.f,yy,field.getX()-2.f,yy,.8f);
        }
        for(size_t channel=0;channel<2;++channel){
            const auto rail=juce::Rectangle<float>(centres[channel]-railW*.5f,field.getY(),railW,field.getHeight());
            const int labelX=juce::roundToInt(channel==0?rail.getX()+2.f:rail.getRight()-2.f);
            text(g,channel==0?"L":"R",{labelX-7,int(field.getY())-16,14,12},10.f,ice,false,juce::Justification::centred);
            const float step=rail.getHeight()/60.f,cellH=juce::jmax(1.f,step-2.f),cellW=(railW-4.f)/3.f;
            const float average=ConsoleMeterState::levelPosition(state.average[channel]);
            for(int row=0;row<60;++row){
                const float pos=(float(row)+.5f)/60.f,yy=rail.getBottom()-float(row+1)*step;
                const bool lit=pos<=average,caution=pos>=ConsoleMeterState::levelPosition(-6.f);
                const auto colour=caution?amber:cyan;
                for(int col=0;col<3;++col){
                    const auto cell=juce::Rectangle<float>(rail.getX()+float(col)*(cellW+2.f),yy,cellW,cellH);
                    if(lit){
                        g.setColour(colour.withAlpha(.10f));g.fillRoundedRectangle(cell.expanded(2.3f,1.8f),1.f);
                        g.setColour(colour.withAlpha(.17f));g.fillRoundedRectangle(cell.expanded(1.1f,.8f),.8f);
                        g.setGradientFill(juce::ColourGradient(colour.brighter(.28f),cell.getX(),cell.getY(),colour,cell.getX(),cell.getBottom(),false));
                    }else g.setColour(juce::Colour(caution?0xff24170e:0xff081721));
                    g.fillRoundedRectangle(cell,.6f);
                }
            }
            if(state.heldPeak[channel]>-60.f){
                const float yy=rail.getBottom()-ConsoleMeterState::levelPosition(state.heldPeak[channel])*rail.getHeight();
                const auto colour=state.heldPeak[channel]>=0.f?red:state.heldPeak[channel]>=-6.f?amber:ice;
                for(int col=0;col<3;++col){
                    const auto mark=juce::Rectangle<float>(rail.getX()+float(col)*(cellW+2.f),yy-1.f,cellW,2.f);
                    g.setColour(colour.withAlpha(.18f));g.fillRect(mark.expanded(1.5f));g.setColour(colour);g.fillRect(mark);
                }
            }
        }
        g.setColour(juce::Colour(0xff010305));g.fillRoundedRectangle(getWidth()*.5f-4.f,field.getY()-3.f,8.f,field.getHeight()+6.f,2.f);
        g.setColour(juce::Colour(0xff31404a).withAlpha(.55f));g.drawVerticalLine(getWidth()/2-4,field.getY(),field.getBottom());
        // GR has its own bottom-to-top 0..24 dB rail, behind the fader cap.
        const float grPosition=ConsoleMeterState::reductionPosition(state.liveReduction),step=field.getHeight()/60.f;
        for(int row=0;row<60;++row){const bool lit=(float(row)+.5f)/60.f<=grPosition;
            const auto cell=juce::Rectangle<float>(getWidth()*.5f-3.f,field.getBottom()-float(row+1)*step,6.f,juce::jmax(1.f,step-2.f));
            if(lit){g.setColour(amber.withAlpha(.18f));g.fillRoundedRectangle(cell.expanded(1.5f),1.f);}
            g.setColour(lit?amber:juce::Colour(0xff1d170e));g.fillRoundedRectangle(cell,.7f);}
        const int style=int(getProperties()["console.style"]);
        if(style==1){
            const int top=getHeight()-190;
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff111b23),6.f,float(top),juce::Colour(0xff080e13),float(getWidth()-6),float(top+184),false));
            g.fillRect(6,top,getWidth()-12,185);
            g.setColour(juce::Colour(0xff34434b));
            for(int offset:{28,137})g.drawHorizontalLine(top+offset,16.f,float(getWidth()-16));
            const auto gr=juce::Rectangle<float>(18.f,float(top+124),float(getWidth()-36),3.f);
            g.setColour(juce::Colour(0xff2b251d));g.fillRoundedRectangle(gr,1.5f);
            const float amount=juce::jlimit(0.f,1.f,state.liveReduction/24.f);
            if(amount>0.f){g.setColour(amber);g.fillRoundedRectangle(gr.withWidth(gr.getWidth()*amount),1.5f);}
            g.setColour(gold);g.setFont(designFont(20,FontFace::heading));g.drawSingleLineText("LIM",18,top+157);
        }
        else {
            const auto deck=juce::Rectangle<float>(10.f,float(getHeight()-112),float(getWidth()-20),106.f);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff02070b),deck.getX(),deck.getY(),juce::Colour(0xff0b171e),deck.getX(),deck.getBottom(),false));g.fillRoundedRectangle(deck,3);
            g.setColour(style==2?gold.withAlpha(.28f):juce::Colour(0xff293f4d));g.drawRoundedRectangle(deck.reduced(.5f),3,1);
            g.setColour(ice.withAlpha(.045f));g.drawHorizontalLine(int(deck.getY())+2,14,float(getWidth()-14));
            g.setColour(cyan.withAlpha(.18f));g.drawHorizontalLine(getHeight()-85,16.f,float(getWidth()-16));
            const int pairY=getHeight()-(style==2?82:34),limY=getHeight()-(style==2?34:66);
            g.drawVerticalLine(getWidth()/2,float(pairY+3),float(pairY+28));
            text(g,"LIM",{getWidth()/2-54,limY,28,12},8.5f,gold,true,juce::Justification::centred);}
    }
    const juce::String& details() const noexcept {return technicalInfo;}
    float samplePeakDb() const noexcept {return std::max(state.heldPeak[0],state.heldPeak[1]);}
    float liveReductionDb() const noexcept {return state.liveReduction;}
    bool signalPresent() const noexcept {return state.hasSignal(0) || state.hasSignal(1);}
private:
    void paintStudy76(juce::Graphics& g)
    {
        using namespace study76;
        const auto bounds = getLocalBounds().toFloat();
        const FaceGeometry geometry(bounds);
        const auto drawPatch = [&](const juce::Image& image, art::Rect region) {
            if (region.y1 < footerStartY) {
                // The RMS cue crops overlap the old guide rows. Use only
                // their footer portion on the extended face.
                constexpr float trimY = .667f;
                const int cut = juce::roundToInt(float(image.getHeight()) * (trimY - region.y1)
                                                / (region.y2 - region.y1));
                g.drawImage(image.getClippedImage({0, cut, image.getWidth(), image.getHeight() - cut}),
                            geometry.region(region.x1, trimY, region.x2, region.y2),
                            juce::RectanglePlacement::stretchToFit);
            } else {
                g.drawImage(image, geometry.region(region.x1, region.y1, region.x2, region.y2),
                            juce::RectanglePlacement::stretchToFit);
            }
        };
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImage(study76ApprovedPlate, bounds, juce::RectanglePlacement::stretchToFit);
        if (const auto* editor = findParentComponentOfClass<Editor>())
            if (bool(editor->masterGain.getProperties()["qnd.study76.drag"]))
                drawPatch(study76VolumeDrag, art::volumeDrag);
        const float grDb = signalPresent() ? state.liveReduction : 0.f;
        if (state.hasSignal(0) && state.rms[0] > consoleSilenceDbFS && std::round(state.rms[0] * 10.f) < 0.f)
            drawPatch(study76LeftNegative, art::rmsLeftNegative);
        if (state.hasSignal(1) && state.rms[1] > consoleSilenceDbFS && std::round(state.rms[1] * 10.f) < 0.f)
            drawPatch(study76RightNegative, art::rmsRightNegative);

        const auto pair = [&](art::Rect bottom, int row, juce::Colour colour) {
            const float sourceY = (bottom.y1 + bottom.y2) * .5f + float(extraRows - row) * sourceRowPitch;
            const float halfPair = (bottom.y2 - bottom.y1) * .5f;
            for (const float sign : {-1.f, 1.f}) {
                const float centre = sourceY + sign * halfPair * .63f;
                const auto bar = geometry.stroke(bottom.x1, bottom.x2, centre - halfPair * .25f,
                                                 centre + halfPair * .25f);
                g.setColour(colour.withAlpha(.18f));
                g.fillRoundedRectangle(bar.expanded(.65f, .5f), .65f);
                g.setColour(colour);
                g.fillRoundedRectangle(bar, .3f);
            }
        };
        constexpr std::array out {art::outputLeftBottom, art::outputRightBottom};
        constexpr std::array gr {art::reductionLeftBottom, art::reductionRightBottom};
        const float grFraction = ConsoleMeterState::reductionPosition(grDb);
        for (size_t ch = 0; ch < 2; ++ch) {
            const int held = state.heldPeak[ch] >= floorDb ? nearestRow(state.heldPeak[ch]) : -1;
            const bool clip = state.heldPeak[ch] >= 0.f;
            for (int row = 0; row < study76::rows; ++row) {
                if (row == held)
                    pair(out[ch], row, clip ? juce::Colour(0xffff7668) : mint);
                else if (state.average[ch] >= rowDb(row))
                    pair(out[ch], row, blue);
                if (grFraction > 0.f && float(row + 1) / float(study76::rows) <= grFraction)
                    pair(gr[ch], row, amber);
            }
            const auto& rmsRole = ch == 0 ? glyphs::rmsLeft : glyphs::rmsRight;
            const auto rms = state.rms[ch];
            if (rms > consoleSilenceDbFS)
                study76::number(g, rmsRole, bounds, consoleReadoutDbFS(rms), blue);
            else
                study76::idleNumber(g, rmsRole, bounds, blue);
        }
    }
    const juce::Image study76ApprovedPlate = juce::ImageCache::getFromMemory(
        QndStudy76Data::study76_amp_png, QndStudy76Data::study76_amp_pngSize);
    const juce::Image study76VolumeDrag = juce::ImageCache::getFromMemory(
        QndStudy76Data::study76_amp_volume_drag_png, QndStudy76Data::study76_amp_volume_drag_pngSize);
    const juce::Image study76LeftNegative = juce::ImageCache::getFromMemory(
        QndStudy76Data::study76_rms_left_negative_png, QndStudy76Data::study76_rms_left_negative_pngSize);
    const juce::Image study76RightNegative = juce::ImageCache::getFromMemory(
        QndStudy76Data::study76_rms_right_negative_png, QndStudy76Data::study76_rms_right_negative_pngSize);
    juce::String technicalInfo;ConsoleMeterState state;uint32_t generation=0;
};

class Editor::PerformancePedal final : public juce::TextButton {
public:
    PerformancePedal(Processor& owner, int cc)
        : juce::TextButton(cc == 64 ? "H1" : "SO"), processor(owner), controller(cc),
          activity(owner.performancePedalActivity(cc))
    {
        setComponentID(cc == 64 ? "performance.sustain" : "performance.sostenuto");
        setName(cc == 64 ? "Sustain / Hold 1" : "Sostenuto");
        setTitle(getName());
        setDescription(cc == 64 ? "CC64 sustain pedal. Hold to engage; Shift-click to latch."
                               : "CC66 sostenuto pedal. Hold to engage; Shift-click to latch.");
        setTooltip(cc == 64
            ? "Hold notes after releasing keys. Hold to engage; Shift-click to latch. Naturally decaying sounds may still fade."
            : "Hold notes already down on Virtual Bank and 55 Series sounds. Shift-click to latch.");
        setClickingTogglesState(false);
        setWantsKeyboardFocus(true);
        sync();
    }

    void sync()
    {
        const auto nextActivity = processor.performancePedalActivity(controller);
        if (nextActivity != activity) { activity = nextActivity; flashTicks = 6; }
        else if (flashTicks > 0) --flashTicks;
        latched = processor.performancePedalLatched(controller);
        setToggleState(processor.performancePedalValue(controller) >= 64, juce::dontSendNotification);
        // Passive properties also make received activity independently inspectable.
        getProperties().set("pedal.activity", juce::var(juce::int64(activity)));
        getProperties().set("pedal.latched", latched);
        getProperties().set("pedal.flash", flashTicks > 0);
        repaint();
    }

    void cancelMomentary()
    {
        // This gesture owns a non-latched press. Do not rely on an audio-thread
        // display snapshot here: an older queued latch may still be displayed.
        if (momentary) {
            processor.setPerformancePedal(controller, false);
            processor.notifyHostParameterChanged(hostTarget(), 0.f);
            processor.endHostParameterGesture(hostTarget());
        }
        momentary = keyGesture = false;
        sync();
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        juce::TextButton::mouseDown(event);
        if (isEnabled() && event.mods.isLeftButtonDown()) engage(event.mods.isShiftDown());
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        const juce::ScopedValueSetter<bool> guard(mouseClick, true);
        juce::TextButton::mouseUp(event);
        cancelMomentary();
    }

    void clicked() override
    {
        // Accessibility Invoke/triggerClick has no pointer down/up gesture.
        // Give it a persistent toggle; ordinary mouse clicks are handled above.
        if (!mouseClick) engage(true);
    }

    void mouseExit(const juce::MouseEvent& event) override
    {
        juce::TextButton::mouseExit(event);
        if (!event.mods.isLeftButtonDown()) cancelMomentary();
    }

    void focusLost(FocusChangeType cause) override
    {
        juce::TextButton::focusLost(cause);
        cancelMomentary();
    }

    void visibilityChanged() override
    {
        juce::TextButton::visibilityChanged();
        if (!isShowing()) cancelMomentary();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (!isEnabled() || (!key.isKeyCode(juce::KeyPress::spaceKey)
            && !key.isKeyCode(juce::KeyPress::returnKey))) return false;
        if (!keyGesture) { keyGesture = true; engage(key.getModifiers().isShiftDown()); }
        return true;
    }

    bool keyStateChanged(bool) override
    {
        if (keyGesture && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::spaceKey)
            && !juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::returnKey)) {
            cancelMomentary();
            return true;
        }
        return false;
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(getToggleState() ? gold.withAlpha(0.20f)
            : raised.withMultipliedBrightness(down ? 0.85f : over ? 1.22f : 1.0f));
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(latched || over || hasKeyboardFocus(true) ? gold : border);
        g.drawRoundedRectangle(bounds, 4.0f, latched ? 1.5f : 1.0f);
        qnd::text(g, getButtonText(), getLocalBounds(), 10.5f, getToggleState() ? gold : cream, true,
             juce::Justification::centred);
        if (latched) { g.setColour(gold); g.fillRoundedRectangle(float(getWidth() - 9), 3.0f, 5.0f, 2.0f, 1.0f); }
        if (flashTicks > 0) { g.setColour(gold); g.fillEllipse(float(getWidth() - 6), float(getHeight() - 6), 2.5f, 2.5f); }
    }

private:
    int hostTarget() const noexcept {
        return controller == 64 ? Processor::hostTargetSustain : Processor::hostTargetSostenuto;
    }

    void engage(bool shift)
    {
        if (shift) {
            if (momentary) cancelMomentary();
            const bool latch = !processor.performancePedalLatched(controller);
            momentary = false;
            processor.setPerformancePedal(controller, latch, latch);
            processor.notifyHostParameterEdit(hostTarget(), latch ? 1.f : 0.f);
        } else if (!momentary && !processor.performancePedalLatched(controller)) {
            momentary = true;
            processor.beginHostParameterGesture(hostTarget());
            processor.setPerformancePedal(controller, true);
            processor.notifyHostParameterChanged(hostTarget(), 1.f);
        }
        sync();
    }
    Processor& processor;
    const int controller;
    uint32_t activity;
    int flashTicks = 0;
    bool momentary = false, keyGesture = false, latched = false, mouseClick = false;
};

class Editor::PerformanceWheel final : public juce::Slider {
public:
    std::function<void()> onGestureStart, onGestureEnd;
    explicit PerformanceWheel(bool isPitch)
        : pitch(isPitch), poses(pitch
            ? juce::ImageCache::getFromMemory(QndConsoleData::performance_wheel_pitch_png,
                                             QndConsoleData::performance_wheel_pitch_pngSize)
            : juce::ImageCache::getFromMemory(QndConsoleData::performance_wheel_mod_png,
                                             QndConsoleData::performance_wheel_mod_pngSize))
    {
        setComponentID(pitch ? "performance.pitch" : "performance.mod");
        setName(pitch ? "Pitch wheel" : "Modulation wheel");
        setTitle(getName());
        setDescription(pitch ? "Bend the pitch. Release to return to centre."
                             : "Add modulation on sounds that respond. Double-click to reset.");
        setTooltip(getDescription());
        setSliderStyle(juce::Slider::LinearVertical);
        setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        setRange(0, pitch ? 16383 : 127, 1);
        setValue(pitch ? 8192 : 0, juce::dontSendNotification);
        setDoubleClickReturnValue(true, pitch ? 8192 : 0);
        setSliderSnapsToMousePosition(false);
        setMouseDragSensitivity(150);
        setScrollWheelEnabled(false);
        setWantsKeyboardFocus(true);
        textFromValueFunction = [this](double value) {
            if (!pitch) return juce::String(juce::roundToInt(value * 100.0 / 127.0)) + "%";
            if (juce::roundToInt(value) == 8192) return juce::String("Centre");
            const auto percent = juce::roundToInt((value - 8192.0) * 100.0 / (value < 8192 ? 8192.0 : 8191.0));
            return (percent > 0 ? "+" : "") + juce::String(percent) + "%";
        };
    }

    void sync(int value)
    {
        if (!gesture && !keyGesture)
            setValue(value, juce::dontSendNotification);
    }

    void endGesture()
    {
        const bool wasHeld = gesture || keyGesture;
        gesture = keyGesture = false;
        if (pitch && wasHeld) setValue(8192, juce::sendNotificationSync);
        if (wasHeld && onGestureEnd) onGestureEnd();
        repaint();
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (event.mods.isLeftButtonDown() && isEnabled() && !gesture) {
            gesture = true;
            if (onGestureStart) onGestureStart();
        }
        juce::Slider::mouseDown(event);
        repaint();
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        juce::Slider::mouseUp(event);
        endGesture();
    }

    void mouseDoubleClick(const juce::MouseEvent& event) override
    {
        if(pitch) { juce::Slider::mouseDoubleClick(event); return; }
        if(!isEnabled())return;
        endGesture();
        setValue(0.,juce::dontSendNotification);
        if(onValueChange)onValueChange();
        repaint();
    }

    void focusLost(FocusChangeType cause) override
    {
        juce::Slider::focusLost(cause);
        endGesture();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto code = key.getKeyCode();
        const bool direction = code == juce::KeyPress::upKey || code == juce::KeyPress::downKey
            || code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey;
        const bool start = pitch && direction && !keyGesture;
        if (start && onGestureStart) onGestureStart();
        const bool handled = juce::Slider::keyPressed(key);
        if (handled && pitch) keyGesture = true;
        else if (start && onGestureEnd) onGestureEnd();
        return handled;
    }

    bool keyStateChanged(bool down) override
    {
        if (!down && keyGesture) {
            endGesture();
            return true;
        }
        return juce::Slider::keyStateChanged(down);
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds();
        text(g, pitch ? "PITCH" : "MOD", bounds.removeFromTop(15), 10.0f, secondary, true,
             juce::Justification::centred);
        const auto valueBounds = bounds.removeFromBottom(15);
        // The frame includes the fixed well and the lit lens on the rotating valley.
        constexpr int columns = 8, frameWidth = 84, frameHeight = 216, lastFrame = 40;
        const auto wheel = bounds.withSizeKeepingCentre(frameWidth / 2, frameHeight / 2);
        const auto frame = juce::roundToInt(valueToProportionOfLength(getValue()) * lastFrame);
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImage(poses, wheel.getX(), wheel.getY(), wheel.getWidth(), wheel.getHeight(),
                    (frame % columns) * frameWidth, (frame / columns) * frameHeight, frameWidth, frameHeight);
        if (gesture || hasKeyboardFocus(true)) {
            g.setColour(gold.withAlpha(.72f));
            g.drawRoundedRectangle(wheel.toFloat().expanded(.5f), 8.f, 1.f);
        }
        if (pitch) {
            g.setColour(gold.withAlpha(0.6f));
            const auto y = float(wheel.getCentreY()) - .5f;
            g.fillRect(float(wheel.getX()) - 4.f, y, 2.f, 1.f);
            g.fillRect(float(wheel.getRight()) + 2.f, y, 2.f, 1.f);
        }
        text(g, getTextFromValue(getValue()), valueBounds, 10.0f, cream, false,
             juce::Justification::centred);
    }

private:
    const bool pitch;
    const juce::Image poses;
    bool gesture = false, keyGesture = false;
};

// Key geometry and bevel treatment follow MooD-X InstrumentControls. QnD keeps
// UI ownership in processor.keyboard and reads external highlights separately.
class Editor::InstrumentKeyboard final : public juce::MidiKeyboardComponent {
public:
    explicit InstrumentKeyboard(Processor& owner)
        : juce::MidiKeyboardComponent(owner.keyboard, horizontalKeyboard), processor(owner)
    {
        setComponentID("performance.keyboard");
        setName("Piano keyboard");
        setTitle("Piano keyboard");
        setDescription("Play with the mouse or computer keyboard. Gold keys show notes held by MIDI or this keyboard.");
        setOctaveForMiddleC(4);
        setScrollButtonsVisible(false);
        setBlackNoteLengthProportion(0.62f);
        setBlackNoteWidthProportion(0.62f);
        setVelocity(0.8f, true);
        // Computer typing is routed by the editor after focused child controls
        // handle navigation. Keep JUCE's piano mouse geometry and ownership.
        clearKeyMappings();
        setColour(whiteNoteColourId, juce::Colour(0xffeee5d7));
        setColour(blackNoteColourId, ink);
        setColour(keySeparatorLineColourId, juce::Colour(0xff77756e));
        setColour(shadowColourId, juce::Colours::black.withAlpha(0.25f));
        setColour(textLabelColourId, ink);
    }

    ~InstrumentKeyboard() override
    {
        juce::MidiKeyboardComponent::focusLost(focusChangedDirectly);
    }

    void refreshExternalNotes()
    {
        bool changed = false;
        for (int note = 0; note < 128; ++note) {
            const auto held = processor.externalNoteOn(note);
            if (external[size_t(note)] != held) {
                external[size_t(note)] = held;
                changed = true;
            }
        }
        if (changed) repaint();
    }

    void resized() override
    {
        if (sizing || getWidth() <= 0) return;
        const juce::ScopedValueSetter<bool> guard(sizing, true);
        juce::MidiKeyboardComponent::focusLost(focusChangedDirectly);
        const bool wide = getWidth() >= 57 * 18;
        const int first = wide ? 12 : 24, last = wide ? 108 : 96;
        const int whiteKeys = wide ? 57 : 43;
        setAvailableRange(first, last);
        setKeyWidth(float(getWidth()) / float(whiteKeys));
        setLowestVisibleKey(first);
        juce::MidiKeyboardComponent::resized();
    }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}

    void drawWhiteNote(int note, juce::Graphics& g, juce::Rectangle<float> r,
                       bool down, bool hover, juce::Colour, juce::Colour) override
    {
        down = down || external[size_t(note)];
        const auto top = down ? juce::Colour(0xffbb956b)
                             : hover ? juce::Colour(0xfffbf2e2) : juce::Colour(0xffcec8bc);
        const auto bottom = down ? juce::Colour(0xffefd0a3) : juce::Colour(0xffeee5d7);
        g.setGradientFill(juce::ColourGradient(top, r.getTopLeft(), bottom, r.getBottomLeft(), false));
        g.fillRect(r);
        g.setColour(juce::Colour(0xff77756e));
        g.drawVerticalLine(juce::roundToInt(r.getRight() - 1), r.getY(), r.getBottom());
        g.setColour(juce::Colour(0xffa39d90));
        g.fillRect(r.withTop(r.getBottom() - 3.0f));
        g.setColour(cream.withAlpha(down ? 0.22f : 0.5f));
        g.drawHorizontalLine(juce::roundToInt(r.getBottom() - 4.0f), r.getX() + 1, r.getRight() - 1);
        if (down) {
            g.setColour(gold);
            g.fillRect(r.withHeight(4.0f));
        }
        if (note % 12 == 0) {
            text(g, juce::MidiMessage::getMidiNoteName(note, true, true, 4),
                 r.withTop(r.getBottom() - 21).toNearestInt(), 10.5f, ink, note == 60,
                 juce::Justification::centred);
            if (note == 60) {
                g.setColour(juce::Colour(0xff8f6c37));
                g.fillEllipse(r.getCentreX() - 2, r.getBottom() - 27, 4, 4);
            }
        }
    }

    void drawBlackNote(int note, juce::Graphics& g, juce::Rectangle<float> r,
                       bool down, bool hover, juce::Colour) override
    {
        down = down || external[size_t(note)];
        g.setColour(juce::Colours::black.withAlpha(0.25f));
        g.fillRect(r.translated(2, 2));
        g.setGradientFill(juce::ColourGradient(down ? juce::Colour(0xff7c6244) : juce::Colour(0xff353737),
                                              r.getTopLeft(), ink, r.getBottomLeft(), false));
        g.fillRect(r);
        g.setColour(down ? gold : hover ? gold.withAlpha(0.75f) : juce::Colour(0xff666762));
        g.fillRect(r.reduced(2, 0).withTop(r.getBottom() - 5).withHeight(2));
        g.setColour(cream.withAlpha(0.1f));
        g.drawVerticalLine(juce::roundToInt(r.getX() + 1), r.getY() + 1, r.getBottom() - 5);
    }

private:
    Processor& processor;
    std::array<bool, 128> external {};
    bool sizing = false;
};

class Editor::BrowserModel final : public juce::ListBoxModel {
public:
    explicit BrowserModel(Editor& owner) : editor(owner) {}
    int getNumRows() override { return int(editor.results.size()); }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return;
        const auto& p = editor.processor.patches()[size_t(editor.results[size_t(row)])];
        if (selected) {
            g.setColour(gold.withAlpha(0.12f));
            g.fillRect(0, 0, width, height);
            g.setColour(gold);
            g.fillRect(0, 4, 3, height - 8);
        } else if (row % 2 == 1) {
            g.setColour(juce::Colours::white.withAlpha(0.015f));
            g.fillAll();
        }
        g.setColour(p.available ? green : secondary.withAlpha(0.3f));
        g.fillEllipse(12.0f, 16.0f, 5.0f, 5.0f);
        const bool allAddresses = editor.compatibilityButton->getToggleState();
        const int index = editor.results[size_t(row)];
        text(g, juce::String(editor.patchBrowser.displayName(index, allAddresses)), {25, 5, width - 38, 20}, 14.0f,
             p.available ? cream : secondary.withAlpha(0.52f), selected);
        auto detail = juce::String(editor.patchBrowser.provenance(index, allAddresses));
        const int selectedExact = editor.processor.layer(editor.selectedLayer).patch;
        if (!allAddresses && selectedExact != index
            && editor.patchBrowser.canonicalIndexForExact(selectedExact) == index)
            detail = juce::String(editor.patchBrowser.provenance(selectedExact, true)) + "  /  saved";
        if (!p.available) detail += p.availabilityReason.find("catalogued") != std::string::npos
            ? "  -  playback pending" : "  -  media needed";
        text(g, detail, {25, 25, width - 38, 15}, 10.5f,
             p.available ? secondary : secondary.withAlpha(0.45f));
    }
    juce::String getTooltipForRow(int row) override
    {
        if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
        const int index = editor.results[size_t(row)];
        const auto& p = editor.processor.patches()[size_t(index)];
        return soundTooltip(p, ". Drag to a layer or double-click to load.");
    }
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow(row, getNumRows()))
            editor.loadPatch(editor.results[size_t(row)], editor.selectedLayer);
    }
    void returnKeyPressed(int row) override
    {
        if (juce::isPositiveAndBelow(row, getNumRows()))
            editor.loadPatch(editor.results[size_t(row)], editor.selectedLayer);
    }
    juce::var getDragSourceDescription(const juce::SparseSet<int>& selected) override
    {
        if (selected.size() == 0) return {};
        const auto row = selected[0];
        if (!juce::isPositiveAndBelow(row, getNumRows())) return {};
        const int index = editor.results[size_t(row)];
        if (!editor.processor.patches()[size_t(index)].available) return {};
        return "qnd-patch:" + juce::String(index);
    }
private:
    Editor& editor;
};

// Centre numeric values between the fixed icon and the drag indicator.
class RowParameter final : public juce::Slider {
public:
    explicit RowParameter(int kind):icon(kind) {
        getProperties().set("qnd.rowParameter",true);setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        setSliderStyle(juce::Slider::RotaryHorizontalDrag);
        setTextBoxStyle(juce::Slider::TextBoxLeft,false,64,24);
        setMouseDragSensitivity(180);
        setWantsKeyboardFocus(true);
        setScrollWheelEnabled(false);
        setVelocityModeParameters(.1,1,0,true,juce::ModifierKeys::shiftModifier);
    }
    void resized() override {
        juce::Slider::resized();
        for(auto* child:getChildren())if(auto* label=dynamic_cast<juce::Label*>(child)){
            const auto valueArea=getLocalBounds().reduced(21,0);
            label->setBounds(valueArea.withSizeKeepingCentre(valueArea.getWidth(),juce::jmin(20,valueArea.getHeight())));
            label->setBorderSize(juce::BorderSize<int>(0));label->setMinimumHorizontalScale(.9f);
            label->setJustificationType(juce::Justification::centred);
            label->setEditable(false,isEnabled());
            label->setColour(juce::Label::outlineColourId,juce::Colours::transparentBlack);
            label->setColour(juce::Label::backgroundColourId,juce::Colours::transparentBlack);
            label->setColour(juce::Label::textColourId,cream);
        }
    }
    void enablementChanged() override {juce::Slider::enablementChanged();resized();}
    void paint(juce::Graphics& g) override {
        const auto bounds=getLocalBounds().toFloat().reduced(.5f);
        const bool dragging=isMouseButtonDown()||bool(getProperties()["qnd.valueDrag"]),hover=isMouseOver(true);
        g.setColour(dragging?gold.withAlpha(.16f):hover?raised:background.withAlpha(.45f));
        g.fillRoundedRectangle(bounds,3.f);
        g.setColour(dragging||hover||hasKeyboardFocus(true)?gold:border.withAlpha(.65f));
        g.drawRoundedRectangle(bounds,3.f,1.f);
        const float y=getHeight()*.5f;
        if(hover||dragging){g.setColour(gold.withAlpha(.85f));const float x=getWidth()-10.f;
            g.drawLine(x-3,y,x-1,y-2,1.f);g.drawLine(x-3,y,x-1,y+2,1.f);g.drawLine(x+3,y,x+1,y-2,1.f);g.drawLine(x+3,y,x+1,y+2,1.f);}
        g.setColour(gold.withAlpha(isEnabled()?1.f:.3f));
        if(icon==0){
            juce::Path speaker;speaker.startNewSubPath(6,y-2);speaker.lineTo(9,y-2);
            speaker.lineTo(12,y-5);speaker.lineTo(12,y+5);speaker.lineTo(9,y+2);speaker.lineTo(6,y+2);speaker.closeSubPath();
            g.strokePath(speaker,juce::PathStrokeType(1.2f));
            juce::Path wave;wave.addCentredArc(11,y,5,5,0,.8f,2.34f,true);g.strokePath(wave,juce::PathStrokeType(1.1f));
        }else if(icon==1){
            g.drawLine(5,y,17,y,1.1f);g.drawLine(5,y,8,y-3,1.1f);g.drawLine(5,y,8,y+3,1.1f);
            g.drawLine(17,y,14,y-3,1.1f);g.drawLine(17,y,14,y+3,1.1f);g.drawLine(11,y-5,11,y+5,1.1f);
        }else text(g,juce::String::fromUTF8("¢"),{3,0,17,getHeight()},16,gold,true,juce::Justification::centred);
    }
private:
    int icon;
};

class Editor::LayerRow final : public juce::Component, public juce::DragAndDropTarget,
                               public juce::SettableTooltipClient {
    class InfoButton final : public juce::Button {
    public:
        InfoButton():juce::Button("Sound Details"){}
        void paintButton(juce::Graphics& g,bool over,bool down) override {
            const auto b=getLocalBounds().toFloat().reduced(.5f);
            g.setColour(down?gold:over?border:raised);g.fillRoundedRectangle(b,3);
            g.setColour((down?ink:gold).withAlpha(isEnabled()?1.f:.3f));
            const auto c=b.getCentre();g.drawEllipse(c.x-6,c.y-6,12,12,1.1f);
            g.fillEllipse(c.x-.8f,c.y-3.8f,1.6f,1.6f);g.drawLine(c.x,c.y-1,c.x,c.y+3.5f,1.2f);
            if(hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(b,3,1);}
        }
    };
    class EffectStatus final : public juce::Component {
    public:
        EffectStatus()
        {
            setTitle("Layer effect activity");
            setDescription("Select the layer to see its effect names and controls.");
            setInterceptsMouseClicks(false, false);
        }

        void setOrder(const std::array<int, layerRackFamilyCount>& next)
        {
            if (order == next) return;
            order = next;
            repaint();
        }

        void setLights(const std::array<EffectSignalLight, layerRackFamilyCount>& next)
        {
            if (lights == next) return;
            lights = next;
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(.5f);
            if (bounds.isEmpty()) return;
            g.setColour(juce::Colour(0xff101316));
            g.fillRoundedRectangle(bounds, 3.f);
            g.setColour(juce::Colour(0xff3b4146));
            g.drawRoundedRectangle(bounds, 3.f, 1.f);
            g.setColour(juce::Colour(0xff080a0c));
            g.drawRoundedRectangle(bounds.reduced(1.5f), 2.f, .8f);

            const bool stacked = getWidth() < inlineWidth;
            const float iconX = bounds.getX() + (stacked ? 8.f : 9.5f);
            const float iconY = bounds.getCentreY();
            const float halfWidth = stacked ? 4.5f : 5.5f;
            g.setColour(gold.withAlpha(.90f));
            for (int lane = 0; lane < 3; ++lane) {
                const float y = iconY + (float(lane) - 1.f) * 4.f;
                const float x = iconX + (lane == 1 ? 2.f : -1.5f);
                g.drawLine(iconX - halfWidth, y, iconX + halfWidth, y, 1.f);
                g.fillRoundedRectangle(x - 1.3f, y - 1.5f, 2.6f, 3.f, .45f);
            }

            const int columns = stacked ? 3 : 6;
            const float left = bounds.getX() + (stacked ? 16.f : 21.f);
            const float pitch = (bounds.getRight() - left - 3.5f) / float(columns);
            const float diameter = stacked ? 6.f : 5.5f;
            constexpr std::array initials {"T", "D", "G", "E", "W", "O"};
            for (int slot = 0; slot < layerRackFamilyCount; ++slot) {
                const auto family = size_t(order[size_t(slot)]);
                const auto light = lights[family];
                const float x = left + pitch * (float(slot % columns) + .5f);
                const float y = iconY + (stacked ? (slot < columns ? -5.5f : 5.5f) : 5.f);
                const auto lens = juce::Rectangle<float>(diameter, diameter).withCentre({x, y});
                g.setColour(juce::Colour(0xff060708));
                g.fillEllipse(lens.expanded(1.f));
                if (light == EffectSignalLight::dark) {
                    g.setColour(juce::Colour(0xff54616b));
                    g.drawEllipse(lens, 1.f);
                } else {
                    const auto colour = effectSignalColour(light);
                    if (light != EffectSignalLight::idle) {
                        g.setColour(colour.withAlpha(.18f));
                        g.fillEllipse(lens.expanded(1.7f));
                    }
                    g.setColour(colour);
                    g.fillEllipse(lens);
                    if (light == EffectSignalLight::red) {
                        g.setColour(juce::Colour(0xffffccaa));
                        g.drawEllipse(lens.expanded(1.f), .65f);
                    }
                }
                if (!stacked)
                    text(g, initials[family], {int(x)-4, int(y)-14, 8, 10}, 9.f,
                         light == EffectSignalLight::dark ? secondary : cream, true, juce::Justification::centred);
            }
        }

        static constexpr int inlineWidth = 96, compactWidth = 52;

    private:
        std::array<int, layerRackFamilyCount> order {0, 1, 2, 3, 4, 5};
        std::array<EffectSignalLight, layerRackFamilyCount> lights {};
    };
    class VelocityButton final : public juce::Button {
    public:
        VelocityButton():juce::Button("Velocity response"){}
        int response=velocityResponseIndex(0.f);
        void paintButton(juce::Graphics& g,bool over,bool down) override {
            const auto b=getLocalBounds().toFloat().reduced(.5f);
            g.setColour(over||down?raised:background.withAlpha(.45f));g.fillRoundedRectangle(b,3);
            g.setColour(hasKeyboardFocus(true)?gold:border.withAlpha(.65f));g.drawRoundedRectangle(b,3,1);
            g.setColour(gold.withAlpha(isEnabled()?1.f:.3f));
            const float y=getHeight()*.5f+5;
            for(int n=0;n<3;++n)g.fillRect(5.f+4*n,y-float(4+3*n),2.f,float(4+3*n));
            ::qnd::text(g,velocityResponses[size_t(response)].rowLabel,getLocalBounds().withTrimmedLeft(17).withTrimmedRight(4),12,isEnabled()?cream:secondary,false,juce::Justification::centred);
        }
    };
public:
    LayerRow(Editor& owner,int slot):editor(owner),index(slot),gain(0),pan(1),transpose(2) {
        setComponentID("layer."+juce::String(index+1));setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        mute.setButtonText("M");solo.setButtonText("S");clear.setButtonText("x");
        for(auto* b:{&mute,&solo,&clear})addAndMakeVisible(*b);
        addAndMakeVisible(info);addAndMakeVisible(velocity);
        addChildComponent(effectStatus);
        effectStatus.setComponentID(getComponentID()+".fxStatus");
        mute.setComponentID(getComponentID()+".mute");solo.setComponentID(getComponentID()+".solo");
        clear.setComponentID(getComponentID()+".clear");clear.setTooltip("Clear this layer");
        info.setComponentID(getComponentID()+".details");info.setTooltip("Sound Details");
        velocity.setComponentID(getComponentID()+".velocityCurve");
        gain.setComponentID(getComponentID()+".gain");pan.setComponentID(getComponentID()+".pan");transpose.setComponentID(getComponentID()+".transpose");
        gain.setName("Layer "+juce::String(index+1)+" volume");pan.setName("Layer "+juce::String(index+1)+" pan");transpose.setName("Layer "+juce::String(index+1)+" transpose in semitones");
        gain.setDescription("Drag the number to change volume. Double-click the number to type or the icon to reset.");
        pan.setDescription("Drag the number to move the sound left or right. Double-click the number to type or the icon to reset.");
        transpose.setDescription("Drag the number to transpose by semitones. Double-click the number to type or the icon to reset.");
        gain.setRange(-60,6,.1);pan.setRange(-100,100,1);
        transpose.setRange(-Processor::layerTransposeLimit,Processor::layerTransposeLimit,1);
        gain.setTextValueSuffix(" dB");transpose.setTextValueSuffix(" st");
        pan.textFromValueFunction=[](double value){return std::abs(value)<.5?juce::String("C"):juce::String(value<0?"L":"R")+juce::String(int(std::abs(value)));};
        pan.valueFromTextFunction=[](const juce::String& input){const auto value=input.trim().toUpperCase();return value.startsWith("C")?0.:value.startsWith("L")?-std::abs(value.substring(1).getDoubleValue()):value.startsWith("R")?std::abs(value.substring(1).getDoubleValue()):value.getDoubleValue();};
        pan.updateText();
        for(auto* s:{&gain,&pan,&transpose}){
            addAndMakeVisible(*s);s->setDoubleClickReturnValue(true,0);
            s->onDragStart=[this]{editor.selectLayer(index);};
            s->addListener(&editor);
        }
        const auto layerLabel = "Layer " + juce::String(index + 1);
        gain.onValueChange = [this, layerLabel] {
            if (syncing) return;
            editor.processor.setLayerGain(index, float(gain.getValue()));
            editor.notifyHostEdit(gain);
            editor.showControlValue(layerLabel + " Volume", gain);
        };
        pan.onValueChange = [this, layerLabel] {
            if (syncing) return;
            editor.processor.setLayerPan(index, float(pan.getValue() * .01));
            editor.notifyHostEdit(pan);
            editor.showControlValue(layerLabel + " Pan", pan);
        };
        transpose.onValueChange = [this, layerLabel] {
            if (syncing) return;
            editor.processor.setLayerTranspose(index, int(transpose.getValue()));
            editor.notifyHostEdit(transpose);
            editor.showControlValue(layerLabel + " Tune", transpose);
        };
        mute.onClick=[this]{editor.processor.setLayerMute(index,!editor.processor.layer(index).mute);editor.notifyHostEdit(mute);editor.refreshState();};
        solo.onClick=[this]{editor.processor.setLayerSolo(index,!editor.processor.layer(index).solo);editor.notifyHostEdit(solo);editor.refreshState();};
        clear.onClick=[this]{editor.processor.clearLayer(index);editor.refreshState();};
        info.onClick=[this]{editor.selectLayer(index);editor.showDetails(false);};
        velocity.onClick=[this]{
            editor.selectLayer(index);
            juce::PopupMenu menu;
            const auto selected = velocityResponseIndex(editor.processor.layer(index).velocityCurve);
            for (const int response : velocityMenuOrder) {
                if (response == 0) menu.addSeparator();
                menu.addItem(response + 1, velocityResponses[size_t(response)].name, true, selected == response);
            }
            const auto token=editor.processor.layerIdentity(index),generation=editor.processor.programGeneration();
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&velocity),[safe=juce::Component::SafePointer<LayerRow>(this),token,generation](int choice){
                if(!safe)return;
                auto& processor=safe->editor.processor;
                const int layer=processor.findLayerIdentity(token);
                if (juce::isPositiveAndBelow(choice - 1, int(velocityResponses.size()))
                    && layer >= 0 && processor.programGeneration() == generation) {
                    const auto& response = velocityResponses[size_t(choice - 1)];
                    processor.setLayerVelocityCurve(layer, response.amount);
                    safe->editor.notifyHostEdit(Processor::midiTargetLayerVelocity(layer));
                    safe->editor.refreshState();
                    safe->editor.showControlValue("Layer " + juce::String(layer + 1) + " Velocity",
                                                  response.name);
                }
                safe->editor.restorePerformanceFocus();
            });
        };
    }
    void sync() {
        syncing=true;const auto state=editor.processor.layer(index);const bool loaded=state.patch>=0;
        mute.setToggleState(state.mute,juce::dontSendNotification);solo.setToggleState(state.solo,juce::dontSendNotification);
        gain.setValue(state.gain,juce::dontSendNotification);pan.setValue(state.pan*100.,juce::dontSendNotification);transpose.setValue(state.transpose,juce::dontSendNotification);
        velocity.response=velocityResponseIndex(state.velocityCurve);
        velocity.setName("Velocity response: "+juce::String(velocityResponses[size_t(velocity.response)].name));
        for(juce::Component* c:std::array<juce::Component*,8>{&gain,&pan,&transpose,&velocity,&mute,&solo,&clear,&info}){c->setEnabled(loaded);c->setVisible(loaded);}
        effectStatus.setVisible(loaded);
        effectStatus.setOrder(state.rack.order);
        for (int family = 0; family < layerRackFamilyCount; ++family)
            activeModels[size_t(family)] = layerEffectDisplayFor(editor.processor, state, family) == LayerEffectDisplay::active
                ? state.rack.model(family) : -1;
        refreshEffectSignals(juce::Time::getMillisecondCounterHiRes());
        setTooltip(loaded ? soundTooltip(editor.processor.patches()[size_t(state.patch)], ". Click to select this layer.")
                          : juce::String("Drop a patch here"));
        setDescription(getTooltip());
        refreshMidiTooltips();syncing=false;resized();repaint();
    }
    void refreshEffectSignals(double now);

    void refreshMidiTooltips() {
        mute.setTooltip(editor.midiTooltip("Mute this layer",Processor::midiTargetLayerMute(index)));
        solo.setTooltip(editor.midiTooltip("Solo this layer",Processor::midiTargetLayerSolo(index)));
        gain.setTooltip(editor.midiTooltip(gain.getDescription(),Processor::midiTargetLayerGain(index)));
        pan.setTooltip(editor.midiTooltip(pan.getDescription(),Processor::midiTargetLayerPan(index)));
        transpose.setTooltip(editor.midiTooltip(transpose.getDescription(),Processor::midiTargetLayerTranspose(index)));
        velocity.setDescription("Choose how strongly the sound responds to key velocity.");
        velocity.setTooltip(editor.midiTooltip(velocity.getDescription(),Processor::midiTargetLayerVelocity(index)));
    }
    void resized() override {
        auto area=getLocalBounds().reduced(7,juce::jmax(3,(getHeight()-29)/2));
        const int keyWidth=getWidth()<740?22:24,gap=3;
        for(juce::Component* c:std::array<juce::Component*,4>{&clear,&info,&solo,&mute}){c->setBounds(area.removeFromRight(keyWidth));area.removeFromRight(gap);}
        area.removeFromRight(5);area.removeFromLeft(25);
        nameArea=area.removeFromLeft(getWidth()<740?124:132);area.removeFromLeft(9);
        dividerX=nameArea.getRight()+4;
        const int stripWidth = area.getWidth() >= 409 ? EffectStatus::inlineWidth : EffectStatus::compactWidth;
        effectStatus.setBounds(area.removeFromRight(stripWidth));
        area.removeFromRight(gap);
        const int fieldSpace = std::max(0, area.getWidth() - 3 * gap);
        // Keep the three numeric fields wide enough for their units at minimum size.
        const int cell = std::max(fieldSpace / 4, std::min(72, std::max(0, (fieldSpace - 54) / 3)));
        for (auto* control : {&gain, &pan, &transpose}) {
            control->setBounds(area.removeFromLeft(cell));
            area.removeFromLeft(gap);
        }
        velocity.setBounds(area);
    }
    void paint(juce::Graphics& g) override {
        const auto state=editor.processor.layer(index);const bool selected=index==editor.selectedLayer,target=index==editor.editingLayerIndex;
        const bool loaded=juce::isPositiveAndBelow(state.patch,int(editor.processor.patches().size()));
        const auto accent=layerIdentityColour(index);
        auto area=getLocalBounds().toFloat().reduced(.5f);
        if(loaded){
            g.setGradientFill(juce::ColourGradient(background.interpolatedWith(accent,selected?.18f:.07f),
                area.getX(),area.getY(),background,area.getRight(),area.getBottom(),false));
        }else g.setColour(background);
        g.fillRoundedRectangle(area,4);
        g.setColour(loaded?accent.withAlpha(selected||target?1.f:.45f):selected?secondary:border.withAlpha(.65f));
        g.drawRoundedRectangle(area,4,loaded&&(selected||target)?2.f:1.f);
        if(loaded){
            g.setColour(accent);
            g.fillRoundedRectangle(area.getX()+1.f,area.getY()+7.f,3.f,juce::jmax(0.f,area.getHeight()-14.f),1.f);
        }
        // A neutral inset preserves the drop cue without replacing slot identity.
        if(dragOver){g.setColour(cream.withAlpha(.85f));g.drawRoundedRectangle(area.reduced(3.f),2.f,1.f);}
        displayText(g,juce::String(index+1).paddedLeft('0',2),{9,0,24,getHeight()},12,FontFace::pixel,loaded?accent:secondary);
        if(!loaded)text(g,"Drop a patch here",{38,0,getWidth()-50,getHeight()},13,secondary.withAlpha(.65f));
        else {
            const auto& patch=editor.processor.patches()[size_t(state.patch)];
            const int centre=getHeight()/2;
            text(g,juce::String(patchDisplayName(patch)),{nameArea.getX(),centre-17,nameArea.getWidth(),19},13,state.mute?secondary:cream,true);
            text(g,juce::String(patchBankDisplayName(patch)),{nameArea.getX(),centre+1,nameArea.getWidth(),15},10.5f,secondary);
            g.setColour(accent.withAlpha(.22f));g.drawVerticalLine(dividerX,6.f,float(getHeight()-6));
        }
    }
    void mouseDown(const juce::MouseEvent&) override {editor.selectLayer(index);}
    void mouseDrag(const juce::MouseEvent& event) override {
        if(event.getDistanceFromDragStart()>6&&editor.processor.layer(index).patch>=0&&!editor.isDragAndDropActive())editor.startDragging("qnd-layer:"+juce::String(index),this);
    }
    bool isInterestedInDragSource(const SourceDetails& d) override {const auto v=d.description.toString();return v.startsWith("qnd-patch:")||v.startsWith("qnd-layer:");}
    void itemDragEnter(const SourceDetails&) override {dragOver=true;repaint();}
    void itemDragExit(const SourceDetails&) override {dragOver=false;repaint();}
    void itemDropped(const SourceDetails& d) override {
        dragOver=false;const auto value=d.description.toString();
        if(value.startsWith("qnd-patch:"))editor.loadPatch(value.fromFirstOccurrenceOf(":",false,false).getIntValue(),index);
        else if(value.startsWith("qnd-layer:")){const int from=value.fromFirstOccurrenceOf(":",false,false).getIntValue();if(juce::isPositiveAndBelow(from,Processor::layerCount)){editor.processor.moveLayer(from,index);editor.selectLayer(index);}}
        repaint();
    }
private:
    Editor& editor;int index,dividerX=0;bool dragOver=false,syncing=false;
    juce::Rectangle<int> nameArea;
    RowParameter gain,pan,transpose;VelocityButton velocity;InfoButton info;
    EffectStatus effectStatus;
    std::array<int, layerRackFamilyCount> activeModels {};
    juce::TextButton mute,solo,clear;
};

class Editor::EffectDetailsButton final : public juce::Button {
public:
    EffectDetailsButton():juce::Button("Effect Details"){}
    void paintButton(juce::Graphics& g,bool over,bool down) override {
        const auto bounds=getLocalBounds().toFloat().reduced(.5f);
        const bool active=down||getToggleState();
        g.setColour(active?gold:over?juce::Colour(0xff5b4c38):juce::Colour(0xff3c3429));g.fillRoundedRectangle(bounds,3);
        g.setColour(gold.withAlpha(isEnabled()?(.55f+float(over)*.35f):.20f));g.drawRoundedRectangle(bounds,3,1);
        g.setColour((active?ink:cream).withAlpha(isEnabled()?1.f:.35f));
        const float left=getWidth()*.23f,right=getWidth()*.77f;
        for(int i=0;i<3;++i){const float y=getHeight()*(.28f+.22f*i),x=getWidth()*(i==1?.64f:.40f);
            g.drawLine(left,y,right,y,1.1f);g.fillRoundedRectangle(x-1.8f,y-2.f,3.6f,4.f,.6f);}
        if(hasKeyboardFocus(true)){g.setColour(cream);g.drawRoundedRectangle(bounds.reduced(1.5f),2,1);}

    }
};

class Editor::EffectPowerButton final : public juce::Button {
public:
    EffectPowerButton():juce::Button("Bypass effect"){setButtonText("Bypass");setClickingTogglesState(true);}
    void setLayerDisplay(LayerEffectDisplay next) {
        if (layerDisplay == next) return;
        layerDisplay = next;
        repaint();
    }
    void paintButton(juce::Graphics& g,bool over,bool down) override {
        g.setColour(down?gold.withAlpha(.18f):over?border:raised);g.fillRoundedRectangle(getLocalBounds().toFloat(),3);
        const bool dark = layerEffectDark(layerDisplay);
        const auto colour = layerDisplay == LayerEffectDisplay::ordinary ? (getToggleState() ? secondary : gold)
            : dark ? secondary : layerDisplay == LayerEffectDisplay::active ? effectAmber : gold.withAlpha(.67f);
        g.setColour(colour.withMultipliedAlpha(isEnabled() ? 1.f : .35f));
        const float x=float(getWidth())*.5f,y=float(getHeight())*.56f,r=4.5f;
        juce::Path ring;ring.addCentredArc(x,y,r,r,0,.55f,juce::MathConstants<float>::twoPi-.55f,true);
        g.strokePath(ring,juce::PathStrokeType(1.25f));g.drawLine(x,y-r-1,x,y,1.25f);
        if(isEnabled() && (dark || (bool(getProperties()["qnd.masterCard"]) && getToggleState())))
            g.drawLine(x-6,y+5,x+6,y-6,dark ? 1.3f : 1.15f);
        if(hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f),3,1);}
    }
private:
    LayerEffectDisplay layerDisplay = LayerEffectDisplay::ordinary;
};

class GeometryModeKey final : public juce::Button {
public:
    GeometryModeKey():juce::Button("Geometry mode"){}
    int mode=0;
    void paintButton(juce::Graphics& g,bool over,bool down)override{
        const bool pressed=getToggleState()||down;auto r=getLocalBounds().toFloat().reduced(2);
        g.setColour(juce::Colour(0xff070909));g.fillRoundedRectangle(r,3);
        auto face=r.reduced(2,2).translated(0,pressed?1.f:-1.f).withTrimmedBottom(pressed?0.f:2.f);
        const auto base=mode==0?juce::Colour(0xffa62c29):juce::Colour(0xffd4d1be);
        juce::ColourGradient finish(base.brighter(over?.30f:.12f),face.getX(),face.getY(),base.darker(pressed?.25f:.1f),face.getRight(),face.getBottom(),false);
        g.setGradientFill(finish);g.fillRoundedRectangle(face,2);
        g.setColour(juce::Colours::white.withAlpha(pressed?.16f:.45f));g.drawHorizontalLine(int(face.getY()+1),face.getX()+2,face.getRight()-2);
        g.setColour(mode==0?cream:ink);g.setFont(::qnd::face(15,true));g.drawText(juce::String(mode),face,juce::Justification::centred,false);
        if(getToggleState()){g.setColour(mode==0?juce::Colour(0xffe45845):gold);g.fillRoundedRectangle(r.getCentreX()-5,r.getBottom()-2,10,1.5f,.5f);}
        if(hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(r,3,1);}
    }
};

class FetRatioKey final : public juce::Button {
public:
    FetRatioKey():juce::Button("FET ratio"){}
    void paintButton(juce::Graphics& g,bool over,bool down)override{
        auto r=getLocalBounds().toFloat().reduced(2);const bool pressed=down||getToggleState();
        g.setColour(juce::Colour(0xff090b0c));g.fillRoundedRectangle(r,3);
        auto cap=r.reduced(2).translated(0,pressed?1.f:-1.f).withTrimmedBottom(pressed?0.f:2.f);
        const auto base=pressed?juce::Colour(0xffd7c8a8):juce::Colour(0xff303333);
        g.setGradientFill(juce::ColourGradient(base.brighter(over?.22f:.06f),cap.getX(),cap.getY(),base.darker(.2f),cap.getX(),cap.getBottom(),false));g.fillRoundedRectangle(cap,2);
        g.setColour(juce::Colours::white.withAlpha(pressed?.25f:.16f));g.drawHorizontalLine(int(cap.getY()+1),cap.getX()+2,cap.getRight()-2);
        g.setColour((pressed?ink:cream).withAlpha(isEnabled()?1.f:.35f));g.setFont(::qnd::face(14,true));g.drawText(getButtonText(),cap,juce::Justification::centred,false);
        if(hasKeyboardFocus(true)){g.setColour(gold);g.drawRoundedRectangle(r,3,1);}
    }
};

class Editor::LayerEffectCard final : public juce::Component, public juce::DragAndDropTarget {
public:
    LayerEffectCard(Editor& owner,int family):editor(owner),index(family){
        setComponentID("layer.selected.effect."+juce::String(index+1)+".card");
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        addAndMakeVisible(editor.layerEffects[size_t(index)]);
        addAndMakeVisible(*editor.layerEffectDetails[size_t(index)]);
        power.setComponentID("layer.selected.effect."+juce::String(index+1)+".bypass");
        power.setName("Bypass "+juce::String(effectNames[index])+" on this layer");
        power.onClick=[this]{
            if (editor.processor.setLayerRackControlForProgram(editor.processor.programGeneration(),
                editor.processor.layerIdentity(editor.selectedLayer),layerRackOffsets[size_t(index)]+1,power.getToggleState()?1.f:0.f))
                editor.notifyHostEdit(power);
            editor.refreshState();
        };
        addAndMakeVisible(power);
    }
    void sync(const Processor::LayerView& layer){
        auto& knob = editor.layerEffects[size_t(index)];
        const auto next = layerEffectDisplayFor(editor.processor, layer, index);
        if (next != layerEffectDisplay(knob)) {
            knob.getProperties().set(layerEffectDisplayProperty, int(next));
            knob.repaint();
            repaint();
        }
        power.setLayerDisplay(next);
        power.setToggleState(layer.rack.bypass(index), juce::dontSendNotification);
        power.setEnabled(layer.patch >= 0);
        baseDescription = descriptionFor(next);
        signalModel = layer.rack.model(index);
        signalAvailable = next == LayerEffectDisplay::active;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        signals[size_t(editor.selectedLayer)].observe(editor.processor.effectSignalForLayer(editor.selectedLayer, index), now);
        applySignal(now, true);

        const auto powerTip = next == LayerEffectDisplay::off || next == LayerEffectDisplay::unavailable
            ? baseDescription : layer.rack.bypass(index) ? juce::String("Enable ") + effectNames[index]
                                                     : juce::String("Bypass ") + effectNames[index];
        power.setTooltip(editor.midiTooltip(powerTip, layerRackTarget(editor.selectedLayer, layerRackOffsets[size_t(index)]+1)));
    }
    void refreshSignal(double now)
    {
        for (int layer = 0; layer < Processor::layerCount; ++layer)
            signals[size_t(layer)].observe(editor.processor.effectSignalForLayer(layer, index), now);
        applySignal(now, false);
    }

    EffectSignalLight lightForLayer(int layer, int model, double now) const noexcept
    {
        return signals[size_t(layer)].lightFor(model, now);
    }

    void resized() override {
        auto area=getLocalBounds().reduced(4,0);area.removeFromTop(28);
        editor.layerEffects[size_t(index)].setBounds(area.withTrimmedBottom(2));
        editor.layerEffectDetails[size_t(index)]->setBounds(getWidth()-25,4,21,21);
        power.setBounds(4,getHeight()-20,16,16);
    }
    void paint(juce::Graphics& g) override {
        const bool target=editor.editingLayerIndex==editor.selectedLayer&&editor.editingLayerEffect==index;
        const auto& knob = editor.layerEffects[size_t(index)];
        const bool dark = layerEffectDark(layerEffectDisplay(knob));
        editor.layerEffectDetails[size_t(index)]->setToggleState(target,juce::dontSendNotification);
        g.setColour(dragOver?gold.withAlpha(.20f):target?gold.withAlpha(.10f):background);g.fillRoundedRectangle(getLocalBounds().toFloat(),5);
        g.setColour(target||dragOver?gold:border.withAlpha(.5f));g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(.5f),5,target?1.5f:1.f);
        const auto details = editor.layerEffectDetails[size_t(index)]->getBounds();
        text(g, effectNames[index], {4, details.getY(), details.getX() - 6, details.getHeight()},
             13.f, dark ? secondary : gold, true);
        drawEffectSignalLamp(g, effectSignalLampArea(getLocalBounds()), effectSignalLight(knob));
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if(e.getDistanceFromDragStart()<=6||editor.isDragAndDropActive()||editor.processor.layer(editor.selectedLayer).patch<0)return;
        const auto token=editor.processor.layerIdentity(editor.selectedLayer);
        if(token)editor.startDragging("qnd-layer-effect:"+juce::String(juce::int64(editor.processor.programGeneration()))+":"
            +juce::String(juce::int64(token))+":"+juce::String(index),this);
    }
    bool isInterestedInDragSource(const SourceDetails& d) override {
        const auto parts=juce::StringArray::fromTokens(d.description.toString(),":","");
        return parts.size()==4&&parts[0]=="qnd-layer-effect"
            &&editor.processor.layer(editor.selectedLayer).patch>=0
            &&uint64_t(parts[1].getLargeIntValue())==editor.processor.programGeneration()
            &&uint64_t(parts[2].getLargeIntValue())==editor.processor.layerIdentity(editor.selectedLayer)
            &&juce::isPositiveAndBelow(parts[3].getIntValue(),layerRackFamilyCount);
    }
    void itemDragEnter(const SourceDetails&) override {dragOver=true;repaint();}
    void itemDragExit(const SourceDetails&) override {dragOver=false;repaint();}
    void itemDropped(const SourceDetails& d) override {
        dragOver=false;if(isInterestedInDragSource(d)){
            const auto parts=juce::StringArray::fromTokens(d.description.toString(),":","");
            editor.moveLayerEffectCard(parts[3].getIntValue(),index,uint64_t(parts[2].getLargeIntValue()),uint64_t(parts[1].getLargeIntValue()));
        }repaint();
    }
private:
    void applySignal(double now, bool refreshTips)
    {
        auto& knob = editor.layerEffects[size_t(index)];
        const auto& signal = signals[size_t(editor.selectedLayer)];
        const auto light = signalAvailable ? signal.lightFor(signalModel, now) : EffectSignalLight::dark;
        if (knob.getProperties().set(effectSignalLightProperty, int(light))) repaint(effectSignalLampArea(getLocalBounds()));

        const auto warning = light == EffectSignalLight::red ? signal.overload : EffectOverload::none;
        if (!refreshTips && warning == displayedOverload) return;
        displayedOverload = warning;
        const juce::String family = effectNames[index];
        juce::String hint;
        if (warning != EffectOverload::none) {
            const auto model = editor.layerEffectModelLabel(editor.selectedLayer, index);
            hint = effectOverloadHint(model == "Original" ? family : model, warning);
        }
        setEffectSignalTips(knob, *editor.layerEffectDetails[size_t(index)], baseDescription,
            editor.midiTooltip(baseDescription, layerAmountTarget(editor.selectedLayer, index)),
            "Open " + family + " Details for this layer", hint);
    }

    juce::String descriptionFor(LayerEffectDisplay display) const {
        switch (display) {
            case LayerEffectDisplay::ready: return "Turn to activate " + juce::String(effectNames[index]);
            case LayerEffectDisplay::preparing: return "Preparing " + juce::String(effectNames[index]);
            case LayerEffectDisplay::bypassed: return "Bypassed. Use the power button to enable.";
            case LayerEffectDisplay::off:
                if (!editor.processor.layerEffectModelAvailable(index, 1))
                    return index == 5 ? "Octaver supports 44.1, 48, 88.2 and 96 kHz." : "Blue is unavailable at this sample rate.";
                return index == 5 ? "Turn up to activate Menace" : "Turn up to activate Blue";
            case LayerEffectDisplay::unavailable: return "Model unavailable at this sample rate.";
            default: return juce::String(effectNames[index]) + (index == 4 ? " Mix" : " Amount");
        }
    }

    Editor& editor;int index;bool dragOver=false;EffectPowerButton power;
    std::array<EffectSignalDisplay, Processor::layerCount> signals;
    juce::String baseDescription;
    EffectOverload displayedOverload = EffectOverload::none;
    int signalModel = -1;
    bool signalAvailable = false;
};

void Editor::LayerRow::refreshEffectSignals(double now)
{
    if (!effectStatus.isVisible()) return;
    std::array<EffectSignalLight, layerRackFamilyCount> lights {};
    for (size_t family = 0; family < lights.size(); ++family) {
        const int model = activeModels[family];
        if (model < 0) continue;
        const auto light = editor.layerEffectCards[family]->lightForLayer(index, model, now);
        lights[family] = light == EffectSignalLight::dark ? EffectSignalLight::idle : light;
    }
    effectStatus.setLights(lights);
}

class Editor::MasterSlot final : public juce::Component, public juce::DragAndDropTarget {
public:
    MasterSlot(Editor& owner, int slot) : editor(owner), index(slot)
    {
        setComponentID("master.slot." + juce::String(index + 1));
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        addAndMakeVisible(type);addAndMakeVisible(amount);addAndMakeVisible(edit);
        addAndMakeVisible(power);power.setComponentID(getComponentID()+".bypass");power.setName("Bypass master slot "+juce::String(index+1));
        power.getProperties().set("qnd.masterCard",true);
        power.onClick=[this]{
            if (editor.processor.setMasterRackControlForProgram(editor.processor.programGeneration(),index,0,power.getToggleState()?1.f:0.f))
                editor.notifyHostEdit(power);
            editor.refreshState();
        };
        edit.setComponentID(getComponentID()+".edit");edit.setName("Details for master slot "+juce::String(index+1));
        edit.setTooltip("Open this effect's controls.");
        edit.onClick=[this]{editor.showShimmerControls(index);};
        type.setComponentID(getComponentID() + ".type");
        type.getProperties().set("qnd.masterFamily",true);
        for (int family = 0; family < int(masterEffectFamilyNames.size()); ++family) {
            const auto effectFamily = static_cast<MasterEffectFamily>(family);
            if (!isUnavailableConsoleEffect(masterFamilyDefaultType(effectFamily)))
                type.addItem(masterFamilyLabel(effectFamily), family + 1);
        }
        type.setTooltip(editor.midiTooltip("Choose a master effect.",
                                           Processor::midiTargetMasterType(index)));
        amount.getProperties().set("qnd.rackAmount",true);
        editor.configureSlider(amount, getComponentID() + ".amount", 0, 100, 1, "%");
        amount.getProperties().set("qnd.noritakeFader",true);
        amount.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 54, 20);
        amount.setTooltip("Adjust how strongly this effect is applied.");
        type.onChange = [this] {
            if (!editor.refreshing) {
                const int current = editor.processor.masterEffect(index);
                const int selection = type.getSelectedId();
                if (selection == 0 && isUnavailableConsoleEffect(current)) return;
                const auto family = static_cast<MasterEffectFamily>(selection - 1);
                const bool newCanvas=family==MasterEffectFamily::canvas&&current==Processor::off;
                int replacement=newCanvas?Processor::canvasHall1:masterFamilySelectionType(family,current);
                if(masterFamilyForType(current)!=family&&!editor.processor.masterEffectModelAvailable(replacement))
                    for(const int candidate:masterFamilyTypes(family))if(editor.processor.masterEffectModelAvailable(candidate)){replacement=candidate;break;}
                if(replacement!=current){
                    const auto previousAmount=editor.processor.masterAmount(index);
                    if(newCanvas)editor.processor.setMasterAmount(index,.12f);
                    editor.processor.setMasterEffect(index,replacement);
                    if (const int selected = editor.processor.masterEffect(index); selected != current) {
                        editor.notifyHostEdit(type);
                        if (masterEqualizerMode(selected) != masterEqualizerMode(current))
                            editor.notifyHostEdit(Processor::midiTargetMasterEqModel(index));
                    }
                    if (editor.processor.masterAmount(index) != previousAmount) editor.notifyHostEdit(amount);
                }
                editor.refreshState();editor.restorePerformanceFocus();
            }
        };
        amount.onValueChange = [this] {
            if (editor.refreshing) return;
            editor.processor.setMasterAmount(index, float(amount.getValue() * 0.01));
            editor.notifyHostEdit(amount);
            editor.showControlValue("Master " + juce::String(index + 1) + " Amount", amount);
        };
    }
    void sync()
    {
        const int effect=editor.processor.masterEffect(index);
        const bool empty=effect==Processor::off,bypassed=!empty&&editor.processor.masterEffectsState(index).bypass();
        const bool unavailable = isUnavailableConsoleEffect(effect);
        getProperties().set("slot.state", unavailable ? "unavailable" : empty ? "empty" : bypassed ? "bypassed" : "active");
        setName("Master slot " + juce::String(index + 1) + ": " + (empty ? juce::String("Empty")
            : (unavailable ? "Unavailable, " : bypassed ? "Bypassed, " : "Enabled, ") + juce::String(masterModelNames[effect])));
        type.setSelectedId(unavailable ? 0 : int(masterFamilyForType(effect)) + 1, juce::dontSendNotification);
        type.setTextWhenNothingSelected(unavailable ? juce::String("Unavailable") : juce::String{});
        type.getProperties().set("effectType",effect);
        type.getProperties().set("qnd.masterEmpty", empty);
        type.setAlpha(bypassed && !unavailable ? .88f : 1.f);
        type.setName(empty?"Add effect to master slot "+juce::String(index+1):"Master slot "+juce::String(index+1)+" effect family");
        amount.setValue(editor.processor.masterAmount(index) * 100.0, juce::dontSendNotification);
        amount.setEnabled(!empty && !unavailable);
        amount.setVisible(!empty);
        amount.setAlpha(unavailable ? .55f : 1.f);
        if (amount.getProperties().set(masterAmountBypassedProperty, bypassed && !unavailable))
            amount.repaint();
        signalModel = effect;
        signalAvailable = !empty && !bypassed && !unavailable;
        signal.observe(editor.processor.effectSignalForMaster(index), juce::Time::getMillisecondCounterHiRes());
        power.setEnabled(!empty && !unavailable);
        edit.setEnabled(!empty);
        edit.setAlpha(empty ? .45f : bypassed ? .79f : 1.f);
        power.setToggleState(editor.processor.masterEffectsState(index).bypass(),juce::dontSendNotification);
        resized();repaint();
        refreshMidiTooltip();
    }
    void refreshMidiTooltip()
    {
        const auto effect = editor.processor.masterEffect(index);
        if (isUnavailableConsoleEffect(effect)) {
            technicalInfo = juce::String(masterModelNames[effect]) + "\n" + unavailableConsoleMessage;
            type.setTooltip(editor.midiTooltip("Choose another effect family.", Processor::midiTargetMasterType(index)));
            baseDescription = "Saved wet return";
            applySignal(juce::Time::getMillisecondCounterHiRes(), true);
            power.setTooltip(unavailableConsoleMessage);
            return;
        }
        const bool canvas = effect >= Processor::canvasRoom1 && effect <= Processor::canvasMovingHall;
        const bool console = effect >= Processor::psxRoom && effect <= Processor::psxPipe;
        const bool lush = effect == Processor::lushHall || effect == Processor::lushShimmer;
        const bool gmRoom = effect == Processor::dmsynthWin98Default;
        auto typeDescription = canvas
            ? juce::String("Canvas space. Amount adjusts the reverb return.")
            : console ? juce::String("Console space. Amount adjusts the reverb return.")
            : "JUCE master effect " + juce::String(index + 1);
        if(effect==Processor::reverb)
            typeDescription="Original Reverb / JUCE stereo space.\nAmount combines room size, wet level and dry balance; it is not a separate decay control.";
        else if(effect==Processor::chorus)
            typeDescription="Duet Chorus layers two tempo-synced stereo delays. The 20 ms voice cycles once in four beats, and the 18 ms voice cycles twice per beat. Amount blends in both voices.";
        else if(effect==Processor::phaser)
            typeDescription="Phaser / JUCE modulation.\nAmount combines depth and wet balance. The sweep rate stays fixed at 0.3 Hz.";
        else if(effect==Processor::compressor)
            typeDescription="Original Compressor / JUCE dynamics with automatic level compensation.\nAmount combines threshold and ratio. Attack stays at 12 ms and Release at 120 ms.";
        else if(effect==Processor::lushHall)
            typeDescription = "Lush Hall / dense, long stereo hall.\nFixed decay; Amount adjusts wet return only.";
        else if(effect==Processor::lushShimmer)
            typeDescription = "Easy Shimmer / smooth octave-up cloud over a longer stereo hall.\nFixed decay; Amount adjusts wet return only.";
        else if(gmRoom)
            typeDescription = "GM Room uses a fixed 22.05 kHz stereo reverb.\nDecay is 1 s and internal Mix is -10 dB. Amount adjusts the wet return.";
        else if(effect==Processor::boundedShimmer)
            typeDescription="Drenched / Veil, Halo and Abyss.\nMix balances dry and wet; Details opens the character and space controls.";
        else if(effect==Processor::longHall)
            typeDescription="Long Hall / the accepted dense stereo hall.\nDetails adjusts Length from 1 to 12 seconds. Mix stays on the rack.";
        else if(effect==Processor::fetCompressor)
            typeDescription="FET-76 style compressor / independently voiced dynamics.\nThe starting settings are development defaults, not a hardware-match claim. Details includes detector filtering and stereo behavior.";
        else if(effect==Processor::masterGraphicEq)
            typeDescription="Graphic EQ / eight fixed-frequency bands. Details adjusts the bands and EQ output.";
        else if(effect==Processor::masterParametricEq)
            typeDescription="Parametric EQ / three bell bands, high-pass and low-pass filters. Details opens the response graph and band controls.";
        if(effect==Processor::psxEcho)
            typeDescription += "\nFeedback leaves a long echo tail. MIDI Panic clears it.";
        const auto amountDescription = masterEffectUsesMix(effect)?juce::String("Blend the dry sound with the effect.") : canvas || console || lush || gmRoom
            ? juce::String("Adjust the effect return level.")
            : juce::String("Adjust how strongly this effect is applied.");
        technicalInfo = typeDescription + "\n" + amountDescription;
        type.setDescription(effect == Processor::off ? "Add an effect."
            : juce::String(masterModelNames[effect]) + ". Choose an effect family or open Details to select a model.");
        type.setTooltip(editor.midiTooltip(type.getDescription(), Processor::midiTargetMasterType(index)));
        baseDescription = amountDescription;
        applySignal(juce::Time::getMillisecondCounterHiRes(), true);
        power.setTooltip(editor.midiTooltip(effect==Processor::off?"Empty slot":editor.processor.masterEffectsState(index).bypass()?"Bypassed. Click to enable; settings retained.":"Enabled. Click to bypass; settings retained.",Processor::midiTargetMasterRack(index,0)));
    }
    void refreshSignal(double now)
    {
        signal.observe(editor.processor.effectSignalForMaster(index), now);
        applySignal(now, false);
    }
    const juce::String& details() const noexcept { return technicalInfo; }
    void resized() override
    {
        auto bounds = getLocalBounds().reduced(8, 3);
        bounds.removeFromTop(22);
        bounds.removeFromTop(2);
        modelNameArea=bounds.removeFromTop(18).expanded(4,0);bounds.removeFromTop(2);
        type.setBounds(bounds.removeFromTop(18));bounds.removeFromTop(1);
        amount.setBounds(bounds);edit.setBounds(getWidth()-30,2,22,22);
        power.setBounds(getWidth()-58,2,22,22);
    }
    void paint(juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced(.5f);
        const int effect = editor.processor.masterEffect(index);
        const bool empty = effect == Processor::off;
        const bool muted = isUnavailableConsoleEffect(effect) || (!empty && power.getToggleState());
        const auto accent = layerIdentityColour(index);
        using Card = consoleFinish::Card;
        consoleFinish::drawMasterCard(g, getLocalBounds(), empty ? Card::empty : muted ? Card::bypassed : Card::active);

        auto outline = empty ? juce::Colour(0xff514940)
            : muted ? accent.interpolatedWith(juce::Colour(0xff342923), .62f) : accent.withAlpha(.65f);
        if (dragOver) {
            g.setColour(gold.withAlpha(.2f));
            g.fillRoundedRectangle(r, 5.f);
            outline = gold;
        } else if (editor.editingMasterSlot == index) {
            outline = cream.withAlpha(.65f);
        }
        g.setColour(outline);
        g.drawRoundedRectangle(r, 5.f, 1.f);

        const auto numberColour = empty ? juce::Colour(0xffa39b91)
            : accent.interpolatedWith(cream, .35f).withAlpha(muted ? .90f : 1.f);
        text(g,juce::String(index+1).paddedLeft('0',2),{8,5,22,16},11,numberColour,true);
        const auto shortName=effect==Processor::reverb?juce::String("Orig. Reverb"):effect==Processor::chorus?juce::String("Duet Chorus"):
            effect==Processor::compressor?juce::String("Orig. Comp."):juce::String(masterModelNames[effect]);
        const auto nameColour = empty ? juce::Colour(0xffa59d94)
            : muted ? juce::Colour(0xffb4afa5) : cream;
        text(g,empty?juce::String("Empty"):shortName,modelNameArea,15,nameColour,true,juce::Justification::centred);
        if(effect!=Processor::off){const bool mix=masterEffectUsesMix(effect);
            const bool wet=effect>=Processor::canvasRoom1&&effect<=Processor::psxPipe||effect==Processor::lushHall||effect==Processor::lushShimmer||effect==Processor::dmsynthWin98Default;
            const int roleWidth = (getWidth() - amount.getTextBoxWidth()) / 2 - 7;
            text(g,mix?"Mix":wet?"Rtn":"Amt",{5,getHeight()-24,roleWidth,20},11,secondary);
            drawEffectSignalLamp(g, effectSignalLampArea(getLocalBounds()), effectSignalLight(amount));
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if(e.getDistanceFromDragStart()>6&&!editor.isDragAndDropActive())
            editor.startDragging("qnd-master-effect:"+juce::String(juce::int64(editor.processor.programGeneration()))+":"+juce::String(index),this);
    }
    bool isInterestedInDragSource(const SourceDetails& d) override {
        const auto parts=juce::StringArray::fromTokens(d.description.toString(),":","");
        return parts.size()==3&&parts[0]=="qnd-master-effect"
            &&uint64_t(parts[1].getLargeIntValue())==editor.processor.programGeneration()
            &&juce::isPositiveAndBelow(parts[2].getIntValue(),Processor::effectCount);
    }
    void itemDragEnter(const SourceDetails&) override {dragOver=true;repaint();}
    void itemDragExit(const SourceDetails&) override {dragOver=false;repaint();}
    void itemDropped(const SourceDetails& d) override {
        dragOver=false;if(isInterestedInDragSource(d)){
            const auto parts=juce::StringArray::fromTokens(d.description.toString(),":","");
            editor.moveMasterEffectCard(parts[2].getIntValue(),index,uint64_t(parts[1].getLargeIntValue()));
        }repaint();
    }
private:
    void applySignal(double now, bool refreshTips)
    {
        const auto light = signalAvailable ? signal.lightFor(signalModel, now) : EffectSignalLight::dark;
        if (amount.getProperties().set(effectSignalLightProperty, int(light))) repaint(effectSignalLampArea(getLocalBounds()));

        const auto warning = light == EffectSignalLight::red ? signal.overload : EffectOverload::none;
        if (!refreshTips && warning == displayedOverload) return;
        displayedOverload = warning;
        const auto hint = warning == EffectOverload::none ? juce::String{}
            : effectOverloadHint(masterModelNames[signalModel], warning);
        setEffectSignalTips(amount, edit, baseDescription,
            editor.midiTooltip(baseDescription, Processor::midiTargetMasterAmount(index)),
            "Open this effect's controls.", hint);
    }

    Editor& editor;
    int index;
    juce::ComboBox type;
    juce::Slider amount;
    EffectDetailsButton edit;
    EffectPowerButton power;
    juce::String technicalInfo, baseDescription;
    EffectSignalDisplay signal;
    EffectOverload displayedOverload = EffectOverload::none;
    int signalModel = -1;
    bool signalAvailable = false;
    juce::Rectangle<int> modelNameArea;
    bool dragOver=false;
};

// Secondary controls use one compact, scrollable column. Core units are kept
// separate from display percentages; numeric entry edits the displayed unit.
class Editor::EffectParameterRow final : public juce::Component {
public:
    EffectParameterRow(Editor& editor,const juce::String& id,const juce::String& name,
                       double lo,double hi,double interval,const juce::String& suffix,
                       double displayScale,std::function<void(float)> change,double displayOrigin=0.)
        :scale(displayScale),origin(displayOrigin) {
        setComponentID(id+".row");label.setText(name,juce::dontSendNotification);
        label.setFont(face(12));label.setColour(juce::Label::textColourId,cream);addAndMakeVisible(label);
        editor.configureSlider(slider,id,lo,hi,interval,suffix);
        slider.setName(name);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight,false,86,22);addAndMakeVisible(slider);
        slider.onValueChange=[this,change]{if(!syncing)change(float(origin+slider.getValue()/scale));};
    }
    EffectParameterRow(const juce::String& id,const juce::String& name,
                       const juce::StringArray& items,std::function<void(float)> change) {
        setComponentID(id+".row");label.setText(name,juce::dontSendNotification);
        label.setFont(face(12));label.setColour(juce::Label::textColourId,cream);addAndMakeVisible(label);
        choice.setComponentID(id);choice.setName(name);choice.addItemList(items,1);addAndMakeVisible(choice);
        choice.onChange=[this,change]{if(!syncing)change(float(choice.getSelectedId()-1));};isChoice=true;
    }
    void sync(float value,bool enabled=true){
        syncing=true;setEnabled(enabled);
        if(isChoice)choice.setSelectedId(juce::roundToInt(value)+1,juce::dontSendNotification);
        else {
            auto* focus=juce::Component::getCurrentlyFocusedComponent();
            const bool typing=focus&&slider.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!slider.isMouseButtonDown())slider.setValue(displayValue(value),juce::dontSendNotification);
        }
        syncing=false;
    }
    void setTooltip(const juce::String& tip) {
        const auto description = tip.upToFirstOccurrenceOf("\n", false, false);
        slider.setTooltip(tip); slider.setDescription(description);
        choice.setTooltip(tip); choice.setDescription(description);
        label.setTooltip(tip);
    }
    void setLabel(const juce::String& name){label.setText(name,juce::dontSendNotification);}
    void graphicFader(const juce::String& name){
        vertical=true;label.setText(name,juce::dontSendNotification);label.setJustificationType(juce::Justification::centred);
        label.setFont(face(12,true));slider.setSliderStyle(juce::Slider::LinearVertical);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);slider.getProperties().set("qnd.graphic8",true);
        slider.getProperties().set("qnd.graphicOutput",name=="Out");
    }
    void eqKnob(){rotary=true;label.setJustificationType(juce::Justification::centred);label.setFont(face(12,true));
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,90,22);
        slider.setNumDecimalPlacesToDisplay(slider.getTextValueSuffix().contains("Hz")?0:slider.getName().endsWith(" Q")?2:1);}
    void compactEq(){label.setFont(face(10,true));slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,50,20);slider.getProperties().set("qnd.compactEq",true);}
    void narrowGraphicOutput(){slider.getProperties().set("qnd.narrowEqOutput",true);slider.getProperties().set("qnd.graphicOutput",true);}
    void compactSlope(Editor& editor){
        const auto id=choice.getComponentID();choice.setComponentID(id+".choice");choice.setVisible(false);
        editor.configureSlider(slider,id,0,1,1,{});addAndMakeVisible(slider);
        slider.textFromValueFunction=[](double value){return value>=.5?juce::String("24"):juce::String("12");};
        slider.valueFromTextFunction=[](const juce::String& value){return value.getDoubleValue()>=18.?1.:0.;};
        slider.onValueChange=[this]{if(!syncing){choice.setSelectedId(int(slider.getValue())+1,juce::dontSendNotification);if(choice.onChange)choice.onChange();}};
        isChoice=false;eqKnob();compactEq();label.setText("dB/oct",juce::dontSendNotification);
        slider.setName("Filter slope: 12 or 24 dB per octave");
    }
    void choiceKnob(Editor& editor){
        const auto id=choice.getComponentID();choice.setComponentID(id+".choice");choice.setVisible(false);
        editor.configureSlider(slider,id,0,juce::jmax(1,choice.getNumItems()-1),1,{});addAndMakeVisible(slider);
        slider.textFromValueFunction=[this](double value){return choice.getItemText(juce::roundToInt(value));};
        slider.onValueChange=[this]{if(!syncing){choice.setSelectedId(juce::roundToInt(slider.getValue())+1,juce::dontSendNotification);if(choice.onChange)choice.onChange();}};
        isChoice=false;eqKnob();slider.setTextBoxStyle(juce::Slider::TextBoxBelow,true,112,22);
    }
    int graphicGuideY(double value) const {return slider.getY()+juce::roundToInt(slider.getPositionOfValue(value));}
    void cancelEntry(){syncing=true;slider.hideTextBox(true);syncing=false;}
    void setDefault(float value){slider.setDoubleClickReturnValue(true,displayValue(value));}
    void logarithmicMidpoint(double midpoint){slider.setSkewFactorFromMidPoint(midpoint);}
    void bellQMapping(){
        slider.setNormalisableRange(juce::NormalisableRange<double>(.3,8.,
            [](double,double,double p){return p<=.75?.3*std::pow(2./.3,p/.75):2.*std::pow(4.,(p-.75)/.25);},
            [](double,double,double v){return v<=2.?.75*std::log(v/.3)/std::log(2./.3):.75+.25*std::log(v/2.)/std::log(4.);}
        ));
    }
    void detectorFrequency(){
        slider.setTextValueSuffix({}); // The formatter owns both "Off" and the Hz unit.
        slider.setNormalisableRange(juce::NormalisableRange<double>(0.,1200.,
            [](double,double,double p){return p<=.03?0.:20.*std::pow(60.,(p-.03)/.97);},
            [](double,double,double v){return v<20.?0.:.03+.97*std::log(v/20.)/std::log(60.);},
            [](double,double,double v){return v<10.?0.:juce::jlimit(20.,1200.,std::round(v));}
        ));
        slider.textFromValueFunction=[](double v){return v<20.?juce::String("Off"):juce::String(v,0)+" Hz";};
        slider.valueFromTextFunction=[](const juce::String& s){return s.containsIgnoreCase("off")?0.:s.getDoubleValue();};
    }
    void resized() override {
        if(compactChoice){auto area=getLocalBounds();label.setBounds(area.removeFromTop(20));choice.setBounds(area.withSizeKeepingCentre(juce::jmin(48,area.getWidth()),24));return;}
        if(rotary){auto area=getLocalBounds();label.setBounds(area.removeFromTop(20));slider.setBounds(area);return;}
        if(vertical){auto area=getLocalBounds();label.setBounds(area.removeFromTop(22));area.removeFromTop(8);slider.setBounds(area);return;}
        auto area=getLocalBounds().reduced(0,3);label.setBounds(area.removeFromLeft(156));area.removeFromLeft(10);
        slider.setBounds(area);choice.setBounds(area);
    }
private:
    double displayValue(float value) const {return (double(value)-origin)*scale;}
    juce::Label label;juce::Slider slider;juce::ComboBox choice;
    double scale=1,origin=0;bool syncing=false,isChoice=false,vertical=false,rotary=false,compactChoice=false;
};

// The plot uses the very same steady-state response designer as the audio EQ.
// Band selection changes only emphasis; every individual curve stays visible.
class ParametricEqGraph final : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<mitfx::EqualizerParameters()> read;
    std::function<void(int,float)> write;
    std::function<void(int)> select;
    std::function<void(int)> beginGesture;
    std::function<void()> endGesture;
    int selected=2;double sampleRate=48000.;
    ParametricEqGraph(){setComponentID("effects.details.eq.graph");setName("Parametric EQ response and band handles");
        setTooltip("Drag left or right to tune a band. Drag vertically for bell gain. Scroll for Q. Hold Shift for fine adjustment.");}
    static int frequencyControl(int band){const int ids[]={12,20,24,28,16};return ids[band];}
    static int qControl(int band){const int ids[]={13,22,26,30,17};return ids[band];}
    static int enabledControl(int band){const int ids[]={11,19,23,27,15};return ids[band];}
    static int gainControl(int band) { return band > 0 && band < 4 ? 21 + (band - 1) * 4 : -1; }
    juce::Rectangle<float> plot() const{return getLocalBounds().toFloat().withTrimmedLeft(38).withTrimmedRight(12).withTrimmedTop(12).withTrimmedBottom(24);}
    double maximumFrequency() const {return std::min(20000.,sampleRate*.49);}
    float xFor(double f)const{auto r=plot();return r.getX()+float(std::log(std::max(20.,f)/20.)/std::log(maximumFrequency()/20.))*r.getWidth();}
    float yFor(double db)const{auto r=plot();return r.getCentreY()-float(juce::jlimit(-18.,18.,db)/36.)*r.getHeight();}
    static float frequency(const mitfx::EqualizerParameters& p,int b){return b==0?p.highPass.frequency:b==4?p.lowPass.frequency:p.bells[size_t(b-1)].frequency;}
    static float q(const mitfx::EqualizerParameters& p,int b){return b==0?p.highPass.q:b==4?p.lowPass.q:p.bells[size_t(b-1)].q;}
    static bool enabled(const mitfx::EqualizerParameters& p,int b){return b==0?p.highPass.enabled:b==4?p.lowPass.enabled:p.bells[size_t(b-1)].enabled;}
    static mitfx::EqualizerParameters isolated(mitfx::EqualizerParameters p,int band){
        p.enabled=true;p.outputDb=0;p.highPass.enabled=band==0;p.lowPass.enabled=band==4;
        for(int i=0;i<3;++i)p.bells[size_t(i)].enabled=band==i+1;return p;
    }
    juce::Point<float> handle(const mitfx::EqualizerParameters& p,int b)const{
        const double db=b==0||b==4?mitfx::Equalizer::responseDb(isolated(p,b),sampleRate,frequency(p,b)):p.bells[size_t(b-1)].gainDb;
        return {xFor(frequency(p,b)),yFor(db)};
    }
    juce::Colour colour(int b)const{const juce::uint32 c[]={0xff8fa39d,0xffcfab76,0xff91b9c4,0xffb7a5bc,0xffb8b39a};return juce::Colour(c[b]);}
    void paint(juce::Graphics& g)override{
        if(!read)return;const auto p=read();auto r=plot();
        for(int db:{12,6,0,-6,-12}){g.setColour(db==0?gold.withAlpha(.48f):border);g.drawHorizontalLine(int(yFor(db)),r.getX(),r.getRight());
            text(g,(db>0?"+":"")+juce::String(db),{0,int(yFor(db))-8,30,16},10,db==0?gold:secondary,false,juce::Justification::centredRight);}
        for(int f:{20,100,1000,10000,20000})if(f<=maximumFrequency()){
            g.setColour(border);g.drawVerticalLine(int(xFor(f)),r.getY(),r.getBottom());
            const auto label=f>=1000?juce::String(f/1000)+"k":juce::String(f);
            text(g,label,{int(xFor(f))-18,int(r.getBottom())+5,36,17},10,secondary,false,juce::Justification::centred);}
        text(g,"dB",{0,0,30,14},9,secondary);
        auto path=[&](const mitfx::EqualizerParameters& params){juce::Path result;for(int n=0;n<=220;++n){
            const double f=20.*std::pow(maximumFrequency()/20.,n/220.);const float x=xFor(f),y=yFor(mitfx::Equalizer::responseDb(params,sampleRate,f));
            if(!n)result.startNewSubPath(x,y);else result.lineTo(x,y);}return result;};
        {juce::Graphics::ScopedSaveState clipped(g);g.reduceClipRegion(r.toNearestInt());
            for(int b=0;b<5;++b){auto line=path(isolated(p,b));g.setColour(colour(b).withAlpha(enabled(p,b)?(b==selected?.95f:.65f):.28f));
                if(enabled(p,b))g.strokePath(line,juce::PathStrokeType(b==selected?1.7f:1.1f));
                else {juce::Path dashed;const float lengths[]={3,4};juce::PathStrokeType(1.f).createDashedStroke(dashed,line,lengths,2);g.fillPath(dashed);}}
            auto combined=path(p);g.setColour(cream);g.strokePath(combined,juce::PathStrokeType(2.f));
        }
        for(int b=0;b<5;++b){const auto at=handle(p,b);
            getProperties().set("handle."+juce::String(b)+".x",at.x);getProperties().set("handle."+juce::String(b)+".y",at.y);
            g.setColour(background);g.fillEllipse(at.x-5,at.y-5,10,10);
            g.setColour(colour(b).withAlpha(enabled(p,b)?1.f:.6f));g.drawEllipse(at.x-5,at.y-5,10,10,b==selected?2.f:1.f);
            const juce::String label=(b==0?juce::String("HP"):b==4?juce::String("LP"):juce::String(b))+(enabled(p,b)?"":" · Off");
            text(g,label,{juce::jlimit(0,getWidth()-54,int(at.x)-27),int(at.y)-25,54,17},10,colour(b),b==selected,juce::Justification::centred);}
    }
    int nearest(juce::Point<float> at)const{
        const auto p=read();int band=selected;float best=1e9f;
        for(int b=0;b<5;++b){const float distance=handle(p,b).getDistanceFrom(at);if(distance<best){best=distance;band=b;}}
        if(best<18)return band;
        if(!plot().contains(at))return -1;
        const double f=20.*std::pow(maximumFrequency()/20.,(at.x-plot().getX())/plot().getWidth());best=1e9f;
        for(int b=0;b<5;++b){const float distance=std::abs(at.y-yFor(mitfx::Equalizer::responseDb(isolated(p,b),sampleRate,f)));
            if(distance<best){best=distance;band=b;}}return best<14?band:-1;
    }
    void mouseDown(const juce::MouseEvent& e)override{if(!read||!write)return;finishDrag();dragBand=nearest(e.position);if(dragBand<0)return;
        selected=dragBand;start=e.position;const auto p=read();startFrequency=frequency(p,dragBand);startGain=dragBand>0&&dragBand<4?p.bells[size_t(dragBand-1)].gainDb:0;
        if(select)select(dragBand);if(dragBand>=0&&beginGesture)beginGesture(dragBand);repaint();}
    void mouseDrag(const juce::MouseEvent& e)override{if(dragBand<0)return;const float fine=e.mods.isShiftDown()?.1f:1.f;const auto delta=(e.position-start)*fine;
        const float f=juce::jlimit(20.f,float(maximumFrequency()),float(startFrequency*std::pow(maximumFrequency()/20.,delta.x/plot().getWidth())));
        const auto gain = gainControl(dragBand);
        write(frequencyControl(dragBand),std::round(f));if(gain>=0)write(gain,juce::jlimit(-12.f,12.f,startGain-delta.y*36.f/plot().getHeight()));}
    void mouseUp(const juce::MouseEvent&)override{finishDrag();}
    void visibilityChanged() override { if (!isVisible()) finishDrag(); }
    void finishDrag() {
        if (dragBand < 0) return;
        dragBand = -1;
        if (endGesture) endGesture();
    }
    void mouseWheelMove(const juce::MouseEvent& e,const juce::MouseWheelDetails& wheel)override{if(!read||!write)return;int b=nearest(e.position);if(b<0)return;
        selected=b;if(select)select(b);const bool bell=b>0&&b<4;write(qControl(b),juce::jlimit(bell?.3f:.5f,bell?8.f:2.f,q(read(),b)*std::pow(2.f,wheel.deltaY*(e.mods.isShiftDown()?.2f:2.f))));}
private:int dragBand=-1;juce::Point<float> start;float startFrequency=1000,startGain=0;
};

// Cached, offline-only model response. Each family owns a separate core and
// never reads or disturbs live audio history. Heights are relative to each IR peak.
class SpaceResponseGraph final : public juce::Component, public juce::SettableTooltipClient {
public:
    enum class Family {canvas,psx,lush};
    explicit SpaceResponseGraph(Family family=Family::canvas):family_(family){const bool psx=family==Family::psx,lush=family==Family::lush;
        setComponentID(lush?"effects.details.lush.space":psx?"effects.details.psx.space":"effects.details.canvas.space");setName(lush?"Easy Shimmer generated cloud response":psx?"Console model frequency-time response":"Canvas recipe frequency-time response");
        setTooltip("Preview how the selected effect decays across frequencies.");}
    void setRecipe(int type){if(type==current)return;current=type;const int index=type-firstType();
        if(index<0||index>=(family_==Family::lush?2:9))return;auto& data=cache[size_t(index)];if(!data.ready)generate(type,data,family_);repaint();}
    void paint(juce::Graphics& g)override{
        const int index=current-firstType();if(index<0||index>=(family_==Family::lush?2:9))return;const auto& data=cache[size_t(index)];if(!data.ready)return;
        const int frames=data.frames;
        text(g,family_==Family::lush?"CLOUD RESPONSE":family_==Family::psx?"MODEL RESPONSE":"RECIPE RESPONSE",{12,0,getWidth()-160,24},11,gold,true);
        text(g,"Relative dB",{getWidth()-140,0,128,24},10,secondary,false,juce::Justification::centredRight);
        const float span=float(getWidth()-102),height=float(getHeight()-62);
        const juce::Point<float> origin{48.f,float(getHeight()-30)};
        auto point=[&](float frequency,float time,float db){return juce::Point<float>{origin.x+span*(.75f*frequency+.22f*time),
            origin.y-height*(.31f*time+.62f*(db+72.f)/72.f)};};
        g.setColour(border);
        for(int t=0;t<=4;++t){const auto a=point(0,t*.25f,-72),b=point(1,t*.25f,-72);g.drawLine({a,b},.7f);}
        for(int f=0;f<=4;++f){const auto a=point(f*.25f,0,-72),b=point(f*.25f,1,-72);g.drawLine({a,b},.7f);}
        for(int db:{0,-24,-48,-72}){const auto p=point(0,0,float(db));
            text(g,juce::String(db),{0,int(p.y)-8,38,16},10,secondary,false,juce::Justification::centredRight);}
        g.setColour(secondary.withAlpha(.5f));g.drawLine({point(0,0,-72),point(0,0,0)},.8f);
        for(int t=frames-1;t>=0;--t){juce::Path line,fill;
            for(int f=0;f<frequencies;++f){const auto p=point(float(f)/(frequencies-1),float(t)/(frames-1),data.db[size_t(t*frequencies+f)]);
                if(!f){line.startNewSubPath(p);fill.startNewSubPath(point(0,float(t)/(frames-1),-72));fill.lineTo(p);}else{line.lineTo(p);fill.lineTo(p);}}
            fill.lineTo(point(1,float(t)/(frames-1),-72));fill.closeSubPath();
            const float depth=1.f-float(t)/(frames-1);
            g.setColour(juce::Colour(0xff84c8db).withAlpha(.018f+.035f*depth));g.fillPath(fill);
            juce::ColourGradient light(gold.withAlpha(.22f+.65f*depth),origin.x,0,
                juce::Colour(0xff91d7e7).withAlpha(.18f+.7f*depth),origin.x+span*.75f,0,false);
            g.setGradientFill(light);g.strokePath(line,juce::PathStrokeType(.8f+.4f*depth));
        }
        for(int f:{63,250,1000,4000,16000}){const float x=float(std::log(double(f)/63.)/std::log(16000./63.));const auto p=point(x,0,-72);
            const auto label=f>=1000?juce::String(f/1000)+"k":juce::String(f);
            text(g,label,{int(p.x)-18,int(p.y)+5,36,17},10,secondary,false,juce::Justification::centred);}
        for(int t=0;t<=2;++t){const auto p=point(1,t*.5f,-72);
            text(g,juce::String(data.duration*t*.5f,1)+" s",{int(p.x)+4,int(p.y)-6,46,16},10,secondary);}
        text(g,"Hz",{getWidth()/3,getHeight()-16,35,14},9,secondary);
        text(g,"Time",{getWidth()-50,int(getHeight()-height*.31f-57),44,16},10,secondary);
    }
private:
    static constexpr int times=80,frequencies=36,fftSize=4096;
    struct Data{bool ready=false;int frames=40;float duration=1;std::array<float,times*frequencies> db{};};
    std::array<Data,9> cache;int current=-1;const Family family_;
    int firstType() const{return family_==Family::psx?Processor::psxRoom:family_==Family::lush?Processor::lushHall:canvasFirstType;}
    static void generate(int type,Data& data,Family family){const bool psxMode=family==Family::psx,lushMode=family==Family::lush;
        if (psxMode && isUnavailableConsoleEffect(type)) return;
        constexpr double rate=48000.;
        if(psxMode||lushMode){data.duration=6;data.frames=80;}
        else {const auto& preset=canvasPresets[size_t(type-canvasFirstType)];
        const bool delay=type==11||type==12;
        const double scale=.5+.5*canvasEffectiveTime(preset.time)/56.;
        const double cycle=.0035*preset.time,gain=canvasCycleGain(preset.feedback);
        data.duration=float(std::clamp(delay?cycle*(-3./std::log10(std::max(.0001,double(gain))))*1.1:preset.decaySeconds*scale*1.5,1.,8.));}
        const int samples=int(std::ceil(data.duration*rate));std::vector<float> left(size_t(samples),0),right(size_t(samples),0);
        if(lushMode){LushCore core;core.prepare(rate);core.select(type);
            for(int n=0;n<samples;++n){const auto wet=core.process(n==0?1.f:0.f,n==0?1.f:0.f);left[size_t(n)]=wet[0];right[size_t(n)]=wet[1];}}
#if QND_ENABLE_MOODX_PSX
        else if(psxMode){psx::PsxReverb core;core.setSampleRate(rate);core.setDepth(1);core.setMode(static_cast<psx::ReverbMode>(type-Processor::psxRoom+1));core.reset();
            for(int n=0;n<samples;++n){const auto wet=core.process(n==0?1.f:0.f,n==0?1.f:0.f);left[size_t(n)]=wet.left;right[size_t(n)]=wet.right;}}
#endif
        else {CanvasCore core;core.prepare(rate);core.select(type);
            for(int n=0;n<samples;++n){const auto wet=core.process(n==0?1.f:0.f,n==0?1.f:0.f);left[size_t(n)]=wet[0];right[size_t(n)]=wet[1];}}
        juce::dsp::FFT fft(12);std::vector<float> scratch(fftSize*2),window(fftSize);
        for(int n=0;n<fftSize;++n)window[size_t(n)]=.5f-.5f*std::cos(juce::MathConstants<float>::twoPi*n/(fftSize-1));
        std::array<double,times*frequencies> power{};double maximum=1.e-30;
        for(int t=0;t<data.frames;++t){const int centre=int(double(t)*(samples-1)/(data.frames-1));
            for(int channel=0;channel<2;++channel){std::fill(scratch.begin(),scratch.end(),0.f);const auto& signal=channel?right:left;
                for(int n=0;n<fftSize;++n){const int i=centre+n-fftSize/2;if(i>=0&&i<samples)scratch[size_t(n)]=signal[size_t(i)]*window[size_t(n)];}
                fft.performFrequencyOnlyForwardTransform(scratch.data(),true);
                for(int f=0;f<frequencies;++f){const double hz=63.*std::pow(16000./63.,double(f)/(frequencies-1));
                    const int bin=juce::jlimit(1,fftSize/2-2,int(std::lround(hz*fftSize/rate)));double value=0;
                    for(int b=bin-1;b<=bin+1;++b)value+=double(scratch[size_t(b)])*scratch[size_t(b)];
                    power[size_t(t*frequencies+f)]+=value/6.;}
            }
        }
        for(double value:power)maximum=std::max(maximum,value);
        for(size_t i=0;i<power.size();++i)data.db[i]=float(std::clamp(10.*std::log10(std::max(1.e-30,power[i])/maximum),-72.,0.));
        data.ready=true;
    }
};

class FetConsoleMeter final : public juce::Component {
public:
    FetConsoleMeter(){setComponentID("effects.details.fet.meter");setName("FET gain reduction, 0 to 30 dB scale");setInterceptsMouseClicks(false,false);}
    void setReadings(float reduction,float left,float right,bool dual){
        auto sane=[](float v){return std::isfinite(v)?std::max(0.f,v):0.f;};
        reduction_=sane(reduction);left_=sane(left);right_=sane(right);dual_=dual;
        getProperties().set("reductionDb",reduction_);getProperties().set("leftDb",left_);getProperties().set("rightDb",right_);repaint();
    }
    void paint(juce::Graphics& g)override{
        auto bezel=getLocalBounds().toFloat().reduced(.5f);g.setColour(juce::Colour(0xff090c0d));g.fillRoundedRectangle(bezel,7);
        g.setColour(gold.withAlpha(.4f));g.drawRoundedRectangle(bezel,7,1);
        const auto glass=bezel.reduced(7);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xffecdfbf),glass.getX(),glass.getY(),juce::Colour(0xffbda982),glass.getX(),glass.getBottom(),false));g.fillRoundedRectangle(glass,4);
        g.setColour(juce::Colour(0xff302e27));g.drawRoundedRectangle(glass.reduced(.5f),4,1);
        text(g,"GAIN REDUCTION",{20,13,180,20},11,ink,true);
        text(g,juce::String(reduction_,1)+" dB",{getWidth()-140,12,118,23},15,ink,true,juce::Justification::centredRight);
        const juce::Point<float> pivot{getWidth()*.5f,getHeight()-24.f};const float radius=std::min(getWidth()*.40f,getHeight()*.66f);
        auto point=[&](float db,float r){const float angle=juce::degreesToRadians(55.f-110.f*juce::jlimit(0.f,30.f,db)/30.f);return pivot+juce::Point<float>{std::sin(angle)*r,-std::cos(angle)*r};};
        juce::Path arc;for(int n=0;n<=120;++n){const auto at=point(n*.25f,radius);if(!n)arc.startNewSubPath(at);else arc.lineTo(at);}g.setColour(ink.withAlpha(.8f));g.strokePath(arc,juce::PathStrokeType(1.2f));
        for(int db=0;db<=30;++db){const auto a=point(float(db),radius),b=point(float(db),radius-(db%5==0?11.f:5.f));
            g.setColour(ink.withAlpha(db%5==0?.9f:.5f));g.drawLine({a,b},db%5==0?1.3f:.8f);
            if(db%5==0){const auto label=point(float(db),radius+15);text(g,juce::String(db),{int(label.x)-14,int(label.y)-8,28,16},11,ink,true,juce::Justification::centred);}}
        text(g,"dB",{getWidth()/2-24,int(pivot.y-radius)+35,48,19},11,ink,false,juce::Justification::centred);
        const auto tip=point(reduction_,radius-3),redStart=point(reduction_,radius-24),shadow=juce::Point<float>{1.5f,2.f};
        g.setColour(juce::Colours::black.withAlpha(.2f));g.drawLine({pivot+shadow,tip+shadow},2.2f);
        g.setColour(juce::Colour(0xff272a2b));g.drawLine({pivot,tip},1.3f);g.setColour(juce::Colour(0xffb62e27));g.drawLine({redStart,tip},2.f);
        g.setColour(juce::Colour(0xff252a2b));g.fillEllipse(pivot.x-7,pivot.y-7,14,14);g.setColour(juce::Colour(0xff77746b));g.fillEllipse(pivot.x-3,pivot.y-3,6,6);
        text(g,"L "+juce::String(left_,1),{24,getHeight()-34,115,20},12,ink,true);
        text(g,"R "+juce::String(right_,1),{getWidth()-139,getHeight()-34,115,20},12,ink,true,juce::Justification::centredRight);
        text(g,dual_?"DUAL":"LINKED",{getWidth()/2-70,getHeight()-17,140,12},8,ink,false,juce::Justification::centred);
    }
private:
    float reduction_{},left_{},right_{};bool dual_=false;
};

// One nonmodal editor is shared by Layer and Master Details. The historical
// Shimmer component IDs remain stable for its already-integrated controls.
class Editor::ShimmerPanel final : public juce::Component {
public:
    explicit ShimmerPanel(Editor& owner):editor(owner) {
        setComponentID("master.shimmer.panel");setName("Effect Details");setWantsKeyboardFocus(true);
        close.setComponentID("master.shimmer.close");close.setTooltip("Close effect Details");
        close.onClick=[this]{editor.closeShimmerControls();};addAndMakeVisible(close);
        model.setComponentID("effects.details.model");model.setName("Effect model");addChildComponent(model);
        model.onChange=[this]{
            if(syncing)return;
            const int replacement=model.getSelectedId()-1;
            if(validMaster()){
                const int current=editor.processor.masterEffect(slot);
                const auto previousAmount=editor.processor.masterAmount(slot);
                if(masterFamilyContains(masterFamilyForType(current),replacement)&&replacement!=current
                    &&editor.processor.setMasterEffectForProgram(generation,slot,replacement)) {
                    editor.notifyHostEdit(modelMidiTarget());
                    if (editor.processor.masterAmount(slot) != previousAmount)
                        editor.notifyHostEdit(Processor::midiTargetMasterAmount(slot));
                }
            } else if(const int layer=resolvedLayer();layer>=0){
                const auto previous = editor.processor.layer(layer);
                if(previous.rack.model(layerEffect)!=replacement
                    &&editor.processor.setLayerRackControlForProgram(generation,layerToken,layerRackOffsets[size_t(layerEffect)],float(replacement)))
                    editor.notifyLayerRackEdit(layer,layerEffect,previous);
            }
            editor.refreshState();editor.restorePerformanceFocus();
        };
        bypass.setComponentID("effects.details.bypass");bypass.setTooltip("Bypass this effect without changing its Amount or saved controls.");
        bypass.onClick=[this]{if(syncing)return;
            const auto value = bypass.getToggleState()?1.f:0.f;
            const auto target = bypassMidiTarget();
            const bool changed = validMaster() ? editor.processor.setMasterRackControlForProgram(generation,slot,0,value)
                : target >= 0 && editor.processor.setLayerRackControlForProgram(generation,layerToken,layerRackOffsets[size_t(layerEffect)]+1,value);
            if (changed) editor.notifyHostEdit(target);
            editor.refreshState();
        };addAndMakeVisible(bypass);
        body.setComponentID("effects.details.body");body.setFont(face(13));
        body.setColour(juce::Label::textColourId,cream);body.setJustificationType(juce::Justification::topLeft);
        addAndMakeVisible(body);
        status.setComponentID("effects.details.status");status.setFont(face(11));
        status.setColour(juce::Label::textColourId,secondary);addAndMakeVisible(status);
        viewport.setComponentID("effects.details.controls");viewport.setScrollBarsShown(true,false);
        viewport.setViewedComponent(&fields,false);addChildComponent(viewport);
        for(int i=0;i<2;++i){auto& value=octaverReadouts[size_t(i)];
            value.setComponentID(i==0?"effects.details.octaver.pitch":"effects.details.octaver.formant");
            value.setName(i==0?"Fixed recipe pitch shift":"Fixed recipe formant setting");
            value.setFont(face(i==0?28:22,true));value.setJustificationType(juce::Justification::centred);
            value.setColour(juce::Label::textColourId,cream);value.setInterceptsMouseClicks(false,false);addChildComponent(value);}
        addChildComponent(eqGraph);
        addChildComponent(fetMeter);
        const char* ratioNames[]={"4","8","12","20","All"};
        for(int i=0;i<5;++i){auto& key=fetRatioKeys[size_t(i)];key.setButtonText(ratioNames[i]);key.setName("FET ratio "+juce::String(ratioNames[i]));
            key.setComponentID("effects.details.fet.ratio."+juce::String(i));key.setTooltip("Select ratio "+juce::String(ratioNames[i])+". Right-click to learn the existing Ratio control.");
            key.onClick=[this,i]{if(fetMode){writePreparedControl(5,float(i),controlsRevision);editor.restorePerformanceFocus();}};addChildComponent(key);}
        driveStage.setComponentID("effects.details.drive.stage");driveStage.setName("Bypass saturation stage");
        driveStage.setTooltip("Bypass the saturation stage while keeping tone and cabinet controls active.");
        driveStage.onClick=[this]{if(driveMode)writePreparedControl(33,driveStage.getToggleState()?0.f:1.f,controlsRevision);};addChildComponent(driveStage);
        driveLeather=juce::Image(juce::Image::RGB,128,128,true);
        {juce::Graphics leather(driveLeather);leather.fillAll(juce::Colour(0xff101212));juce::Random grain(0xac30);
            for(int i=0;i<1800;++i){const float x=grain.nextFloat()*128,y=grain.nextFloat()*128;
                leather.setColour(juce::Colour::greyLevel(.04f+grain.nextFloat()*.045f));leather.fillEllipse(x,y,.8f+grain.nextFloat(),.5f+grain.nextFloat());}}
        addChildComponent(canvasSpace);
        editor.configureSlider(canvasReturn,"effects.details.canvas.return",0,100,1,"%");
        canvasReturn.setName("Canvas wet Return");canvasReturn.setSliderStyle(juce::Slider::LinearVertical);
        canvasReturn.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);
        canvasReturn.getProperties().set("qnd.graphic8",true);canvasReturn.getProperties().set("qnd.graphicOutput",true);canvasReturn.getProperties().set("qnd.narrowEqOutput",true);
        canvasReturn.onValueChange=[this]{if(!syncing&&canvasMode&&validMaster()){
            editor.processor.setMasterAmount(slot,float(canvasReturn.getValue()*.01));editor.notifyHostEdit(canvasReturn);editor.refreshState();}};addChildComponent(canvasReturn);
        addChildComponent(psxSpace);
        editor.configureSlider(psxReturn,"effects.details.psx.return",0,100,1,"%");
        psxReturn.setName("Console wet Return");psxReturn.setSliderStyle(juce::Slider::LinearVertical);
        psxReturn.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);
        psxReturn.getProperties().set("qnd.graphic8",true);psxReturn.getProperties().set("qnd.graphicOutput",true);psxReturn.getProperties().set("qnd.narrowEqOutput",true);
        psxReturn.onValueChange=[this]{if(!syncing&&psxMode&&validMaster()){
            editor.processor.setMasterAmount(slot,float(psxReturn.getValue()*.01));editor.notifyHostEdit(psxReturn);editor.refreshState();}};addChildComponent(psxReturn);
        addChildComponent(lushSpace);
        editor.configureSlider(lushReturn,"effects.details.lush.return",0,100,1,"%");
        lushReturn.setName("Easy Shimmer wet Return");lushReturn.setSliderStyle(juce::Slider::LinearVertical);
        lushReturn.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);
        lushReturn.getProperties().set("qnd.graphic8",true);lushReturn.getProperties().set("qnd.graphicOutput",true);lushReturn.getProperties().set("qnd.narrowEqOutput",true);
        lushReturn.onValueChange=[this]{if(!syncing&&lushMode&&validMaster()){
            editor.processor.setMasterAmount(slot,float(lushReturn.getValue()*.01));editor.notifyHostEdit(lushReturn);editor.refreshState();}};addChildComponent(lushReturn);
        for(int i=0;i<2;++i){auto& fact=lushFacts[size_t(i)];fact.setComponentID(i==0?"effects.details.lush.octave":"effects.details.lush.predelay");
            fact.setName(i==0?"Fixed octave cloud pitch":"Fixed wet predelay");fact.setText(i==0?"+12 st":"38 ms",juce::dontSendNotification);
            fact.setFont(face(21,true));fact.setColour(juce::Label::textColourId,cream);fact.setJustificationType(juce::Justification::centred);
            fact.setInterceptsMouseClicks(false,false);addChildComponent(fact);}
        editor.configureSlider(reverbAmount,"effects.details.reverb.amount",0,100,1,"%");
        reverbAmount.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);reverbAmount.setTextBoxStyle(juce::Slider::TextBoxBelow,false,90,22);
        reverbAmount.onValueChange=[this]{if(!syncing&&fixedReverbMode&&validMaster()){
            editor.processor.setMasterAmount(slot,float(reverbAmount.getValue()*.01));editor.notifyHostEdit(reverbAmount);editor.refreshState();}};addChildComponent(reverbAmount);
        const char* geometryNames[]={"Off","Presence","Warm","Motion"};
        for(int i=0;i<4;++i){auto& key=geometryKeys[size_t(i)];key.mode=i;
            key.setName("Geometry "+juce::String(geometryNames[i]));key.setComponentID("effects.details.geometry.mode."+juce::String(i));
            key.setTooltip(i==0?"Bypass Geometry, retaining the current controls.":"Recall "+juce::String(geometryNames[i])+" using the existing character settings.");
            key.onClick=[this,i]{if(!geometryMode)return;
                if(i>0)writePreparedControl(46,float(i-1),controlsRevision);
                writePreparedControl(45,i==0?1.f:0.f,controlsRevision);editor.restorePerformanceFocus();};addChildComponent(key);}
        eqGraph.read=[this]{
            if(validMaster()){
                const int type=editor.processor.masterEffect(slot);
                if(masterEqualizerMode(type)!=0)return rackMasterEqualizer(editor.processor.masterEffectsState(slot),type);
            }
            const int layer=resolvedLayer();
            return layer>=0?rackEqualizer(editor.processor.layerEffectsState(layer)):mitfx::EqualizerParameters{};
        };
        eqGraph.write=[this](int control,float value){writePreparedControl(control,value,controlsRevision);};
        eqGraph.select=[this](int band){selectedEqBand=band;sync();};
        eqGraph.beginGesture = [this](int band) {
            if (!parametricMode) return;
            editor.beginHostGesture(eqGraph, preparedControlMidiTarget(ParametricEqGraph::frequencyControl(band)));
            if (const auto gain = ParametricEqGraph::gainControl(band); gain >= 0)
                editor.beginHostGesture(eqGraph, preparedControlMidiTarget(gain));
        };
        eqGraph.endGesture = [this] { editor.endHostGestures(&eqGraph); };
        for(int b=0;b<5;++b){auto& enable=eqBandEnabled[size_t(b)];enable.setButtonText(b==0?"High-pass":b==4?"Low-pass":"Bell "+juce::String(b));
            enable.setComponentID("effects.details.eq.band."+juce::String(b)+".enabled");
            enable.onClick=[this,b]{if(!syncing)writePreparedControl(ParametricEqGraph::enabledControl(b),eqBandEnabled[size_t(b)].getToggleState()?1.f:0.f,controlsRevision);};addChildComponent(enable);}
        character.setComponentID("master.shimmer.character");character.setName("Character");character.addItemList({"Veil","Halo","Abyss"},1);
        character.onChange=[this]{if(!syncing&&validShimmer()){
            const auto previous = editor.processor.masterShimmerControls(slot);
            if (editor.processor.setMasterShimmerControlForProgram(generation,slot,shimmerCharacter,float(character.getSelectedId()-1)))
                editor.notifyDrenchedEdit(slot, previous);
            sync();}};
        addAndMakeVisible(character);
        editor.configureSlider(modelRotary,"effects.details.model.rotary",0,1,1,{});
        editor.configureSlider(characterRotary,"master.shimmer.character.rotary",0,2,1,{});
        for(auto* control:{&modelRotary,&characterRotary}){control->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            control->setTextBoxStyle(juce::Slider::TextBoxBelow,true,138,22);addChildComponent(*control);}
        modelRotary.setName("Effect model");
        modelRotary.setWantsKeyboardFocus(true);
        modelRotary.setMouseDragSensitivity(120);
        modelRotary.setScrollWheelEnabled(true);
        characterRotary.setName("Drenched character");
        editor.configureSlider(originalChorusAmount,"effects.details.layer.chorus.amount",0,100,1,"%");
        originalChorusAmount.setName("Chorus Amount");originalChorusAmount.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        originalChorusAmount.setTextBoxStyle(juce::Slider::TextBoxBelow,false,92,22);addChildComponent(originalChorusAmount);
        editor.configureSlider(originalChorusReturn,"effects.details.originalChorus.return",-18,12,.1," dB");
        originalChorusReturn.setName("Duet Chorus wet Return");originalChorusReturn.setDoubleClickReturnValue(true,0);
        originalChorusReturn.setSliderStyle(juce::Slider::LinearVertical);
        originalChorusReturn.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);
        originalChorusReturn.getProperties().set("qnd.graphic8",true);
        originalChorusReturn.getProperties().set("qnd.graphicOutput",true);
        originalChorusReturn.getProperties().set("qnd.narrowEqOutput",true);
        originalChorusReturn.onValueChange=[this]{if(!syncing&&originalChorusMode&&resolvedLayer()>=0){
            if (editor.processor.setLayerRackControlForProgram(generation,layerToken,originalChorusReturnControl,float(originalChorusReturn.getValue())))
                editor.notifyHostEdit(originalChorusReturn);
            editor.refreshState();}};
        addChildComponent(originalChorusReturn);
        originalChorusAmount.onValueChange=[this]{if(syncing||!originalChorusMode)return;const int layer=resolvedLayer();if(layer<0)return;
            editor.processor.setLayerEffect(layer,2,float(originalChorusAmount.getValue()*.01));editor.notifyHostEdit(originalChorusAmount);editor.refreshState();};
        modelRotary.textFromValueFunction=[this](double value){const auto name=model.getItemText(juce::roundToInt(value));return psxMode?name.replace("Console ",""):canvasMode?name.replace("Canvas ",""):warblerMode?name.replace("Warble ",""):name;};
        characterRotary.textFromValueFunction=[this](double value){return character.getItemText(juce::roundToInt(value));};
        modelRotary.onValueChange=[this]{
            if(syncing)return;
            auto index=juce::roundToInt(modelRotary.getValue());
            const int selected=model.getSelectedItemIndex();
            const int direction=index>=selected?1:-1;
            while(index>=0&&index<model.getNumItems()){
                const int id=model.getItemId(index);
                if(model.isItemEnabled(id)){
                    model.setSelectedId(id,juce::dontSendNotification);
                    if(model.onChange)model.onChange();
                    return;
                }
                index+=direction;
            }
            sync();
        };
        characterRotary.onValueChange=[this]{if(syncing||!validShimmer())return;
            character.setSelectedId(juce::roundToInt(characterRotary.getValue())+1,juce::dontSendNotification);if(character.onChange)character.onChange();};
        reset.setComponentID("master.shimmer.reset");reset.setName("Reset character settings");reset.setTooltip("Restore this Character's settings, keeping Mix and Return.");
        reset.onClick=[this]{if(validShimmer()){
            const auto previous = editor.processor.masterShimmerControls(slot);
            if (editor.processor.resetMasterShimmerCharacterForProgram(generation,slot)) editor.notifyDrenchedEdit(slot,previous);
            sync();}};addAndMakeVisible(reset);
        for(int c=1;c<shimmerControlCount;++c){
            auto& slider=sliders[size_t(c-1)];auto& label=labels[size_t(c-1)];
            const auto id="master.shimmer."+juce::String(shimmerControlIds[size_t(c)]);
            const double lo=c==shimmerReturn?-18:c==shimmerLowCut?10:c==shimmerSize?20:0;
            const double hi=c==shimmerReturn?12:c==shimmerLowCut?1000:c==shimmerFeedback?85:c==shimmerDiffusion?94:100;
            editor.configureSlider(slider,id,lo,hi,c==shimmerLowCut?1:.1,c==shimmerReturn?" dB":c==shimmerLowCut?" Hz":"%");
            slider.setName(shimmerControlNames[size_t(c)]);
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,78,22);
            slider.setNumDecimalPlacesToDisplay(c==shimmerLowCut?0:1);
            if(c==shimmerReturn){slider.setSliderStyle(juce::Slider::LinearVertical);slider.setTextBoxStyle(juce::Slider::TextBoxBelow,false,54,22);
                slider.getProperties().set("qnd.graphic8",true);slider.getProperties().set("qnd.graphicOutput",true);slider.getProperties().set("qnd.narrowEqOutput",true);}
            if(c==shimmerLowCut)slider.setSkewFactorFromMidPoint(100);
            label.setText(shimmerControlNames[size_t(c)],juce::dontSendNotification);label.setFont(face(12,true));label.setJustificationType(juce::Justification::centred);
            label.setComponentID(id+".label");label.setColour(juce::Label::textColourId,cream);
            slider.onValueChange=[this,c]{
                if(syncing||!validShimmer())return;double value=sliders[size_t(c-1)].getValue();
                if(c==shimmerTone)value=value*.02-1;
                else if(c!=shimmerLowCut&&c!=shimmerReturn)value*=.01;
                if (editor.processor.setMasterShimmerControlForProgram(generation,slot,c,float(value))) editor.notifyHostEdit(midiTarget(c));
            };
            addAndMakeVisible(slider);addAndMakeVisible(label);
        }
    }
    ~ShimmerPanel() override {viewport.setViewedComponent(nullptr,false);}
    void open(int index){
        cancelEntry();
        slot=index;layerToken=0;layerEffect=-1;generation=editor.processor.programGeneration();
        title="MASTER "+juce::String(slot+1).paddedLeft('0',2);setName("Effect Details / "+title);sync();
    }
    void openLayer(int index,int effect){
        cancelEntry();
        slot=-1;layerEffect=effect;generation=editor.processor.programGeneration();
        layerToken=editor.processor.layerIdentity(index);
        const int patch=editor.processor.layer(index).patch;
        pinnedPatch=juce::isPositiveAndBelow(patch,int(editor.processor.patches().size()))
            ?juce::String(editor.processor.patches()[size_t(patch)].id):juce::String();
        pinnedName=patchName(editor.processor,patch);
        title="LAYER "+juce::String(index+1).paddedLeft('0',2)+" / "+effectNames[effect];
        setName("Effect Details / "+title);sync();
    }
    struct PatchReplacementTarget {
        uint64_t generation=0,layerToken=0;
        int layer=-1,effect=-1;
    };
    PatchReplacementTarget capturePatchReplacement(int index) const {
        if(!isVisible()||resolvedLayer()!=index)return {};
        return {generation,layerToken,index,layerEffect};
    }
    void rebindPatchReplacement(const PatchReplacementTarget& previous,int patchIndex){
        // Only the explicit patch-load operation may advance a live panel to
        // the replacement rack. Clear, restore and expired targets stay pinned.
        if(previous.layer<0||!isVisible()||slot>=0
            ||generation!=previous.generation||layerToken!=previous.layerToken||layerEffect!=previous.effect
            ||generation!=editor.processor.programGeneration()
            ||editor.processor.layer(previous.layer).patch!=patchIndex)return;
        if(editor.processor.layerIdentity(previous.layer)!=previous.layerToken)
            openLayer(previous.layer,previous.effect);
    }
    bool validMaster() const {
        return slot>=0&&slot<Processor::effectCount&&generation==editor.processor.programGeneration();
    }
    bool validShimmer() const {return validMaster()&&editor.processor.masterEffect(slot)==Processor::boundedShimmer;}
    int resolvedLayer() const {
        if(slot>=0||!layerToken||generation!=editor.processor.programGeneration())return -1;
        const int index=editor.processor.findLayerIdentity(layerToken);
        if(index<0)return -1;
        const int patch=editor.processor.layer(index).patch;
        return juce::isPositiveAndBelow(patch,int(editor.processor.patches().size()))
            &&juce::String(editor.processor.patches()[size_t(patch)].id)==pinnedPatch?index:-1;
    }
    int midiTarget(int control) const {return validShimmer()?Processor::midiTargetShimmer(slot,control):-1;}
    int modelMidiTarget() const {
        if(validMaster())return masterEqualizerMode(editor.processor.masterEffect(slot))!=0
            ?Processor::midiTargetMasterEqModel(slot):Processor::midiTargetMasterType(slot);
        const int layer=resolvedLayer();return layer<0?-1:layerRackTarget(layer,layerRackOffsets[size_t(layerEffect)]);
    }
    int bypassMidiTarget() const {
        if(validMaster())return Processor::midiTargetMasterRack(slot,0);
        const int layer=resolvedLayer();return layer<0?-1:layerRackTarget(layer,layerRackOffsets[size_t(layerEffect)]+1);
    }
    int canvasReturnMidiTarget() const{return canvasMode&&validMaster()?Processor::midiTargetMasterAmount(slot):-1;}
    int psxReturnMidiTarget() const{return psxMode&&validMaster()?Processor::midiTargetMasterAmount(slot):-1;}
    int lushReturnMidiTarget() const{return lushMode&&validMaster()?Processor::midiTargetMasterAmount(slot):-1;}
    int originalChorusReturnMidiTarget() const{const int layer=resolvedLayer();return originalChorusMode&&layer>=0?Processor::midiTargetOriginalChorusReturn(layer):-1;}
    int reverbAmountMidiTarget() const{return fixedReverbMode&&validMaster()?Processor::midiTargetMasterAmount(slot):-1;}
    int preparedControlMidiTarget(int control) const {
        if(validMaster()){
            if(masterEqualizerMode(editor.processor.masterEffect(slot))!=0)control=masterEqControlForTone(control);
            return Processor::midiTargetMasterRack(slot,control);
        }
        const int layer=resolvedLayer();return layer<0?-1:layerRackTarget(layer,control);
    }
    int preparedMidiTarget(const juce::String& id) const {
        if (parametricMode)
            for (size_t band = 0; band < eqBandEnabled.size(); ++band)
                if (id == eqBandEnabled[band].getComponentID())
                    return preparedControlMidiTarget(ParametricEqGraph::enabledControl(int(band)));
        for(const auto& entry:parameterRows)if(id==entry.second->getComponentID()||id+".row"==entry.second->getComponentID())
            return preparedControlMidiTarget(entry.first);
        return -1;
    }
    void cancelEntry(){
        eqGraph.finishDrag();
        editor.endHostGestures(this);
        syncing=true;++controlsRevision;fieldsSignature=-1;
        reverbAmount.hideTextBox(true);
        psxReturn.hideTextBox(true);
        lushReturn.hideTextBox(true);
        originalChorusReturn.hideTextBox(true);
        for(auto& slider:sliders)slider.hideTextBox(true);
        for(auto& entry:parameterRows)entry.second->cancelEntry();syncing=false;
    }
    void writePreparedControl(int control,float value,uint64_t expectedRevision){
        if(syncing||expectedRevision!=controlsRevision)return;
        if(validMaster()){
            const auto type=editor.processor.masterEffect(slot);
            if(fieldsSignature!=1000+type)return;
            if(masterEqualizerMode(type)!=0)control=masterEqControlForTone(control);
            const auto previous = editor.processor.masterEffectsState(slot).values[size_t(control)];
            if (editor.processor.setMasterRackControlForProgram(generation,slot,control,value) && previous != value)
                editor.notifyHostEdit(Processor::midiTargetMasterRack(slot,control));
        } else {
            const int layer=resolvedLayer();if(layer<0)return;
            const auto previous = editor.processor.layer(layer);
            if(fieldsSignature!=layerEffect*10+previous.rack.model(layerEffect))return;
            if (editor.processor.setLayerRackControlForProgram(generation,layerToken,control,value)) {
                if (control == 46 || control == 54) editor.notifyLayerRackEdit(layer, layerEffect, previous);
                else if (previous.rack.values[size_t(control)] != value) editor.notifyHostEdit(layerRackTarget(layer,control));
            }
        }
        editor.refreshState();
    }
    static juce::String optionLabel(const juce::String& value){
        if(value=="Graphic8")return "Graphic EQ / 8 bands";if(value=="Parametric5")return "Parametric EQ / 5 bands";
        if(value=="CharacterChorus")return "Geometry Chorus";
        if(value=="DriveCabinet")return "Drive + Cabinet";if(value=="RussianFuzz")return "Russian Fuzz";
        if(value=="CharacterChorus")return "Character Chorus (listening pending)";if(value=="TempoEcho")return "Tempo Echo";
        if(value=="Open1x12")return "Open 1x12";if(value=="Closed2x12")return "Closed 2x12";if(value=="Stack4x12")return "Stack 4x12";
        if(value=="MorePresence")return "More Presence";if(value=="WarmCharacter")return "Warm Character";if(value=="IrregularMotion")return "Irregular Motion";
        if(value=="QuarterStereo")return "Quarter Stereo";if(value=="DottedPingPong")return "Dotted Ping-Pong";if(value=="DarkTriplet")return "Dark Triplet";
        if(value=="ManualTempo")return "Manual tempo";if(value=="HostTempo")return "Host sync";
        if(value=="ThirtySecond")return "1/32";if(value=="Sixteenth")return "1/16";if(value=="Eighth")return "1/8";
        if(value=="Quarter")return "1/4";if(value=="Half")return "1/2";if(value=="Whole")return "Whole";
        if(value=="PingPong")return "Ping-Pong";if(value=="Db12")return "12 dB/octave";if(value=="Db24")return "24 dB/octave";
        if(value=="Four")return "4";if(value=="Eight")return "8";if(value=="Twelve")return "12";if(value=="Twenty")return "20";
        return value;
    }
    static juce::StringArray options(const char* source){
        auto result=juce::StringArray::fromTokens(source,"|","");for(auto& item:result)item=optionLabel(item);return result;
    }
    void syncPreparedRows(const LayerEffectsState& layerState,const MasterEffectsState& masterState,int type){
        const bool master=slot>=0;const int signature=master?1000+type:layerEffect*10+layerState.model(layerEffect);
        const int masterEqMode=master?masterEqualizerMode(type):0;
        const bool masterEq=masterEqMode!=0;
        const auto descriptorFor=[&](int control)->const RackControlDescriptor& {
            return master&&!masterEq?masterRackDescriptors[size_t(control)]:layerRackDescriptors[size_t(control)];
        };
        if(signature!=fieldsSignature){
            ++controlsRevision;
            eqGraph.finishDrag();
            for (auto& entry : parameterRows) {
                editor.endHostGestures(entry.second.get());
                entry.second->cancelEntry();
            }
            parameterRows.clear();
            fieldsSignature=signature;viewport.setViewPosition(0,0);
            const int count=masterEq?toneControlCount:master?legacyMasterRackControlCount:layerRackControlCount;
            for(int control=0;control<count;++control){
                if(masterEq){
                    if(!toneControlVisible(masterEqMode,control))continue;
                }else if(master?(type==Processor::longHall?control!=1:control<2):
                    ((!layerRackControlVisible(layerState,layerEffect,control)&&!(layerEffect==4&&(control==warbleSpeedControl||control==warbleToleranceControl)))||control<=layerRackOffsets[size_t(layerEffect)]+1))continue;
                if(!master&&layerEffect==5)continue;
                const auto& d=descriptorFor(control);
                const auto id=masterEq?juce::String("effects.details.master.eq.")+(d.id+5)
                    :juce::String("effects.details.")+(master?"master.":"layer.")+d.id;
                auto name=juce::String(d.name).replace("FreQuency","Frequency");
                for(int bell=0;bell<3;++bell)if(name.startsWith("Bell "+juce::String(bell)+" ")){
                    name="Bell "+juce::String(bell+1)+" "+name.fromFirstOccurrenceOf(" ",false,false).fromFirstOccurrenceOf(" ",false,false);break;
                }
                if(!master&&control==64)name="Width";
                if(!master&&control==65)name="Return";
                const auto revision=controlsRevision;
                auto change=[this,control,revision](float value){writePreparedControl(control,value,revision);};
                std::unique_ptr<EffectParameterRow> row;
                if(d.discrete())row=std::make_unique<EffectParameterRow>(id,name,d.options[0]?options(d.options):juce::StringArray{"Off","On"},change);
                else {
                    // Warbler shows the position within its qualified range.
                    const bool warbler=!master&&layerEffect==4;
                    const double origin=warbler?d.minimum:0.;
                    const double scale=warbler?100./(double(d.maximum)-d.minimum):d.displayScale;
                    const double interval=juce::String(d.unit)=="Hz"?1.:warbler?.1*scale:.1;
                    const auto suffix=warbler||d.displayScale==100.f?juce::String("%"):
                        juce::String(d.unit)=="1..7 higher=faster"?juce::String():master&&type==Processor::longHall?juce::String(" s"):" "+juce::String(d.unit);
                    row=std::make_unique<EffectParameterRow>(editor,id,name,(double(d.minimum)-origin)*scale,
                        (double(d.maximum)-origin)*scale,interval,suffix,scale,change,origin);
                    row->setDefault(!master&&layerEffect==4&&layerState.model(4)==2? (control==warbleSpeedControl?100.f:control==warbleToleranceControl?50.f:d.defaultValue):d.defaultValue);
                    if(d.logarithmic&&d.minimum>0)row->logarithmicMidpoint(std::sqrt(double(d.minimum)*d.maximum)*d.displayScale);
                    if(juce::String(d.id).startsWith("tone.bell.")&&juce::String(d.id).endsWith(".q"))row->bellQMapping();
                    if(master&&!masterEq&&control==7)row->detectorFrequency();
                }
                if(graphicMode){
                    const char* bands[]={"63","125","250","500","1k","2k","4k","8k"};
                    row->graphicFader(control==2?juce::String("Output"):juce::String(bands[control-3]));
                    if(control==2)row->narrowGraphicOutput();
                }
                if(parametricMode){
                    if(control==2){row->graphicFader("Out");row->narrowGraphicOutput();}
                    else if(!d.discrete()){row->eqKnob();row->compactEq();}
                    else if(control==14||control==18)row->compactSlope(editor);
                }
                if(!master&&layerEffect==2&&layerState.model(2)==1){
                    if(control==51){row->graphicFader("Return");row->narrowGraphicOutput();}
                    else if(!d.discrete())row->eqKnob();
                }
                if(!master&&layerEffect==1&&layerState.model(1)==1){
                    if(control==40){row->graphicFader("Output");row->narrowGraphicOutput();}
                    else if(control==38)row->choiceKnob(editor);
                    else if(!d.discrete())row->eqKnob();
                }
                if(!master&&layerEffect==3&&layerState.model(3)==1){
                    if(control==65){row->graphicFader("Return");row->narrowGraphicOutput();}
                    else if(d.discrete())row->choiceKnob(editor);
                    else if(!d.discrete())row->eqKnob();
                    if(control==55)row->setLabel("Mode");
                }
                if(master&&type==Processor::fetCompressor){if(d.discrete())row->choiceKnob(editor);else row->eqKnob();}
                if(master&&type==Processor::longHall)row->eqKnob();
                if(!master&&layerEffect==4)row->eqKnob();
                const bool detachedOutput=eqFamilyMode&&control==toneOutputControl;
                const bool detachedLayerControl=!master&&((layerEffect==2&&layerState.model(2)==1&&control==51)
                    ||(layerEffect==1&&layerState.model(1)==1&&control==40)
                    ||(layerEffect==3&&layerState.model(3)==1&&(control==54||control==55||control==65)));
                if(detachedOutput||detachedLayerControl)addAndMakeVisible(*row);
                else fields.addAndMakeVisible(*row);
                parameterRows.emplace_back(control,std::move(row));
            }
        }
        for(auto& entry:parameterRows){
            const int control=entry.first;const auto& d=descriptorFor(control);
            bool contextual=true;
            if(!master&&layerEffect==3){
                const int mode=int(layerState.values[55]);
                contextual=true; // Keep the timing bank stable; inactive controls are disabled below.
                if(control==57)entry.second->setLabel(mode==2?"Fallback BPM":"Manual BPM");
            }
            entry.second->setVisible(contextual);
            const bool available=master?editor.processor.masterEffectModelAvailable(type):editor.processor.layerEffectModelAvailable(layerEffect,layerState.model(layerEffect));
            bool enabled=available&&(master||layerRackControlEditable(layerState,layerEffect,control));
            if(!master&&layerEffect==4)enabled=enabled&&layerState.model(4)!=0;
            if(!master&&layerEffect==3&&control==56)enabled=enabled&&layerState.values[55]==0;
            if(!master&&layerEffect==3&&control==57)enabled=enabled&&layerState.values[55]!=0;
            if(!master&&layerEffect==3&&(control==58||control==59))enabled=enabled&&layerState.values[55]!=0;
            const int stateControl=masterEq?masterEqControlForTone(control):control;
            entry.second->sync(master?masterState.values[size_t(stateControl)]:layerState.values[size_t(control)],enabled);
            auto tip=juce::String(d.name).replace("FreQuency","Frequency");
            if(!master&&control==warbleSpeedControl)tip="How quickly pitch correction settles.";
            if(!master&&control==warbleToleranceControl)tip="How the tracker responds to pitch changes.";
            if(!master&&layerEffect==3&&control==55)tip="Free uses milliseconds. Manual sets BPM. Host Sync falls back to the saved BPM.";
            if(!master&&layerEffect==3&&control==57)tip="Tempo for Manual mode and Host Sync fallback.";
            if(type==Processor::fetCompressor&&(control==3||control==4))tip+=" / higher is faster";
            if(!available)tip+=" / unavailable at this sample rate";
            else if(!enabled)tip+=control==39?" / select a Cabinet to use the microphone position":" / inactive in this time mode";
            entry.second->setTooltip(editor.midiTooltip(tip,preparedControlMidiTarget(control)));
        }
    }
    void sync(){
        syncing=true;
        const int layer=resolvedLayer();const bool active=slot>=0?validMaster():layer>=0;
        const bool shimmer=active&&validShimmer();
        drenchedMode=shimmer;
        const auto layerState=layer>=0?editor.processor.layerEffectsState(layer):LayerEffectsState{};
        const auto masterState=slot>=0&&active?editor.processor.masterEffectsState(slot):MasterEffectsState{};
        const int effect=slot>=0&&active?editor.processor.masterEffect(slot):-1;
        const int masterEqMode=masterEqualizerMode(effect);
        const int eqMode=slot>=0?masterEqMode:layerEffect==0?layerState.model(0):0;
        eqFamilyMode=active&&(slot>=0?masterEqMode!=0:layerEffect==0);
        graphicMode=eqFamilyMode&&eqMode==1;
        parametricMode=eqFamilyMode&&eqMode==2;
        geometryMode=active&&slot<0&&layerEffect==2&&layerState.model(2)==1;
        geometryFamilyMode=active&&slot<0&&layerEffect==2;
        driveFamilyMode=active&&slot<0&&layerEffect==1;driveMode=driveFamilyMode&&layerState.model(1)==1;
        echoFamilyMode=active&&slot<0&&layerEffect==3;echoMode=echoFamilyMode&&layerState.model(3)==1;
        warblerMode=active&&slot<0&&layerEffect==4;
        originalChorusMode=geometryFamilyMode&&!geometryMode;
        modulationMode=active&&slot>=0&&masterFamilyForType(effect)==MasterEffectFamily::modulation;
        fetFamilyMode=active&&slot>=0&&masterFamilyForType(effect)==MasterEffectFamily::compressor;
        fetMode=fetFamilyMode&&effect==Processor::fetCompressor;
        hallFamilyMode=active&&slot>=0&&masterFamilyForType(effect)==MasterEffectFamily::reverb;
        hallMode=hallFamilyMode&&effect==Processor::longHall;
        fixedReverbMode=hallFamilyMode&&!hallMode;
        canvasMode=active&&slot>=0&&effect>=canvasFirstType&&effect<=canvasLastType;
        consoleUnavailableMode = active && slot >= 0 && isUnavailableConsoleEffect(effect);
        psxMode=active&&slot>=0&&!consoleUnavailableMode&&effect>=Processor::psxRoom&&effect<=Processor::psxPipe;
        shimmerFamilyMode=active&&slot>=0&&masterFamilyForType(effect)==MasterEffectFamily::shimmer;
        lushMode=active&&slot>=0&&effect==Processor::lushShimmer;
        const bool prepared=active&&(slot>=0?(effect==Processor::longHall||effect==Processor::fetCompressor||masterEqMode!=0)
            :layerState.model(layerEffect)!=0);
        const bool octaver=active&&slot<0&&layerEffect==5;
        octaverMode=octaver;
        editor.editingMasterSlot=slot>=0&&active?slot:-1;
        editor.editingLayerIndex=layer;editor.editingLayerEffect=layer>=0?layerEffect:-1;
        reset.setVisible(shimmer);body.setVisible(!shimmer&&(!prepared||octaver));viewport.setVisible(prepared&&!octaver);
        for(size_t i=0;i<sliders.size();++i){sliders[i].setVisible(shimmer);labels[i].setVisible(shimmer);}
        model.setEnabled(active && !consoleUnavailableMode);
        bypass.setEnabled(active && !consoleUnavailableMode);
        bypass.setVisible(!consoleUnavailableMode);
        bypass.setToggleState(active&&(slot>=0?masterState.bypass():layerState.bypass(layerEffect)),juce::dontSendNotification);
        if(active)bypass.setTooltip(editor.midiTooltip("Bypass this effect without changing its Amount or saved controls.",bypassMidiTarget()));
        if(!active){
            body.setText("Open Details on another effect.",juce::dontSendNotification);
            status.setText("Effect unavailable",juce::dontSendNotification);
        } else if (consoleUnavailableMode) {
            title = "MASTER " + juce::String(slot + 1).paddedLeft('0', 2) + " / " + masterModelNames[effect];
            body.setText(unavailableConsoleMessage, juce::dontSendNotification);
        } else if(slot>=0){
            const auto family=masterFamilyForType(effect);
            if(modelFamily!=int(family)||modelIsLayer){
                model.clear(juce::dontSendNotification);
                for(const int type:masterFamilyTypes(family))model.addItem(masterModelNames[type],type+1);
                modelFamily=int(family);modelIsLayer=false;
            }
            model.setSelectedId(effect+1,juce::dontSendNotification);
            for(const int type:masterFamilyTypes(family))model.setItemEnabled(type+1,editor.processor.masterEffectModelAvailable(type));
            model.setName(juce::String(masterFamilyLabel(family))+" model");
            model.getProperties().set("effectType",effect);
            model.setTooltip(editor.midiTooltip("Choose a model within this family. Amount stays on the rack.",modelMidiTarget()));
            title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / "+masterFamilyLabel(family);
            body.setText(effect==Processor::off?"This slot is off. Choose a family on the rack to use it."
                :juce::String(masterModelNames[effect])+"\n\n"+editor.masterSlots[size_t(slot)]->details(),juce::dontSendNotification);
            status.setText(shimmer||prepared?"Mix stays on the rack":"Amount stays on the rack / select a model above",juce::dontSendNotification);
        } else {
            if(!modelIsLayer||modelFamily!=layerEffect){
                model.clear(juce::dontSendNotification);model.addItemList(options(layerRackDescriptors[size_t(layerRackOffsets[size_t(layerEffect)])].options),1);
                modelIsLayer=true;modelFamily=layerEffect;
            }
            model.setName(octaver?juce::String("Octaver recipe"):layerEffect==4?juce::String("Warbler profile")
                :eqFamilyMode?juce::String("EQ model"):juce::String(effectNames[layerEffect])+" model");
            for(int choice=0;choice<model.getNumItems();++choice)model.setItemEnabled(choice+1,editor.processor.layerEffectModelAvailable(layerEffect,choice));
            model.setSelectedId(layerState.model(layerEffect)+1,juce::dontSendNotification);
            model.setTooltip(editor.midiTooltip(octaver?"Choose an Octaver Purple recipe. Amount stays on the card."
                :layerEffect==4?"Choose this layer's pitch profile. Amount stays on the card."
                :"Choose this layer's effect model. Amount stays on the card.",modelMidiTarget()));
            title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / "+pinnedName+" / "+effectNames[layerEffect];
            const char* descriptions[]={
                "Original Tone\n\nA gentle low-pass colour control. Raising Amount progressively darkens this layer; zero leaves it unchanged.",
                "Original Drive\n\nSoft saturation with small-signal gain compensation. Amount increases the saturation and blends it into this layer; zero leaves it unchanged.",
                "Duet Chorus\n\nTwo stereo voices run in parallel at whole-note and eighth-note rates. Amount blends in the chorus. Return adjusts the delayed voices.",
                "Original Echo\n\nStereo repeats. Amount adjusts the echo return.",
                "Warbler\n\nChoose a Warble profile above.",
                "Octaver\n\nChoose an Octaver Purple recipe above."};
            body.setText(pinnedName+"\n\n"+descriptions[layerEffect],juce::dontSendNotification);
            if(octaver&&layerState.model(5)>0){
                const char* recipes[]={"One octave down.","One octave up.",
                    "One octave up with maximum formant shift.","One octave down with maximum formant shift."};
                body.setText(editor.layerEffectModelLabel(layer,5)+"\n\n"+recipes[layerState.model(5)-1],juce::dontSendNotification);
            }
            status.setText("Adjust Amount on the layer rack.",juce::dontSendNotification);
            if(prepared&&layerEffect==2)status.setText("Adjust Mix on the layer rack.",juce::dontSendNotification);
            else if(prepared&&layerEffect==3){
                const auto timing=mitfx::TempoEcho::resolveTiming(rackEcho(layerState,1,editor.processor.effectsHostBpm()),editor.processor.getSampleRate()>0?editor.processor.getSampleRate():44100.);
                auto timingText=juce::String(timing.effectiveSeconds*1000.,1)+" ms";
                if(layerState.values[55]==2)timingText+=timing.hostFallback?" / host unavailable: manual fallback":" / host "+juce::String(timing.bpm,1)+" BPM";
                if(timing.clamped)timingText+=" / limited to supported delay range";
                status.setText(timingText+" / Mix stays on the rack",juce::dontSendNotification);
            } else if(prepared&&layerEffect==4)status.setText("Speed / Tolerance in Details / Mix stays on the rack",juce::dontSendNotification);
        }
        if(prepared||warblerMode){
            syncPreparedRows(layerState,masterState,effect);
            if(effect==Processor::fetCompressor)status.setText("GR "+juce::String(editor.processor.masterFetReduction(slot),1)
                +" dB / L "+juce::String(editor.processor.masterFetChannelReduction(slot,0),1)
                +" R "+juce::String(editor.processor.masterFetChannelReduction(slot,1),1)+" dB",juce::dontSendNotification);
        } else for(auto& entry:parameterRows)entry.second->setVisible(false);
        if(active&&editor.processor.effectsPreparationPending())status.setText("Preparing selected effects / saved controls remain available",juce::dontSendNotification);
        if(active&&!octaver&&!consoleUnavailableMode&&(slot>=0?!editor.processor.masterEffectModelAvailable(effect):!editor.processor.layerEffectModelAvailable(layerEffect,layerState.model(layerEffect))))
            status.setText("Selected model unavailable at this sample rate / choose another model",juce::dontSendNotification);
        if(shimmer){
            const auto values=editor.processor.masterShimmerControls(slot);
            character.setSelectedId(int(values[0])+1,juce::dontSendNotification);
            character.setTooltip(editor.midiTooltip("Choose the Shimmer character; Mix and Return stay unchanged.",Processor::midiTargetShimmer(slot,shimmerCharacter)));
            const char* tips[]={"", "Change the size and duration of the space.","Let more of the tail circulate for a longer wash.",
                "Change the movement within the reverb.","Halo only: blend octave grains into its feedback.","Adjust the wet return without changing the rack Mix.",
                "Shape the density, buildup and decay together.","Darken or brighten the reverb. The centre keeps this Character's original tone.",
                "Remove bass from the reverb while keeping the dry instrument unchanged."};
            for(int c=1;c<shimmerControlCount;++c){
                auto& slider=sliders[size_t(c-1)];auto* focus=juce::Component::getCurrentlyFocusedComponent();
                const bool typing=focus&&slider.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
                double v=values[size_t(c)];if(c==shimmerTone)v=(v+1)*50;else if(c!=shimmerLowCut&&c!=shimmerReturn)v*=100;
                if(!typing&&!slider.isMouseButtonDown())slider.setValue(v,juce::dontSendNotification);
                slider.setEnabled(c!=shimmerPitch||int(values[0])==1);labels[size_t(c-1)].setAlpha(slider.isEnabled()?1.f:.45f);
                slider.setTooltip(editor.midiTooltip(tips[c],Processor::midiTargetShimmer(slot,c)));
            }
        }
        eqGraph.setVisible(parametricMode);
        canvasSpace.setVisible(canvasMode);canvasReturn.setVisible(canvasMode);
        psxSpace.setVisible(psxMode);psxReturn.setVisible(psxMode);
        lushSpace.setVisible(lushMode);lushReturn.setVisible(lushMode);for(auto& fact:lushFacts)fact.setVisible(lushMode);
        if(lushMode){lushSpace.setRecipe(effect);
            auto* focus=juce::Component::getCurrentlyFocusedComponent();const bool typing=focus&&lushReturn.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!lushReturn.isMouseButtonDown())lushReturn.setValue(editor.processor.masterAmount(slot)*100.,juce::dontSendNotification);
            lushReturn.setTooltip(editor.midiTooltip("Wet Return; dry stays unchanged.",Processor::midiTargetMasterAmount(slot)));}
        if(psxMode){psxSpace.setRecipe(effect);
            auto* focus=juce::Component::getCurrentlyFocusedComponent();const bool typing=focus&&psxReturn.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!psxReturn.isMouseButtonDown())psxReturn.setValue(editor.processor.masterAmount(slot)*100.,juce::dontSendNotification);
            psxReturn.setTooltip(editor.midiTooltip("Wet Return; dry stays unchanged.",Processor::midiTargetMasterAmount(slot)));}
        driveStage.setVisible(driveMode);if(driveMode)driveStage.setToggleState(layerState.values[33]<.5f,juce::dontSendNotification);
        fetMeter.setVisible(fetMode);
        if(fetMode)fetMeter.setReadings(editor.processor.masterFetReduction(slot),editor.processor.masterFetChannelReduction(slot,0),editor.processor.masterFetChannelReduction(slot,1),masterState.values[8]>.5f);
        for(int i=0;i<5;++i){auto& key=fetRatioKeys[size_t(i)];key.setVisible(fetMode);key.setEnabled(fetMode&&editor.processor.masterEffectModelAvailable(effect));
            key.setToggleState(fetMode&&int(masterState.values[5])==i,juce::dontSendNotification);}
        if(canvasMode){canvasSpace.setRecipe(effect);
            auto* focus=juce::Component::getCurrentlyFocusedComponent();const bool typing=focus&&canvasReturn.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!canvasReturn.isMouseButtonDown())canvasReturn.setValue(editor.processor.masterAmount(slot)*100.,juce::dontSendNotification);
            canvasReturn.setTooltip(editor.midiTooltip("Wet Return, linked to this master slot's Amount. The dry instrument stays unchanged.",Processor::midiTargetMasterAmount(slot)));}
        reverbAmount.setVisible(fixedReverbMode);
        if(fixedReverbMode){auto* focus=juce::Component::getCurrentlyFocusedComponent();
            const bool typing=focus&&reverbAmount.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!reverbAmount.isMouseButtonDown())reverbAmount.setValue(editor.processor.masterAmount(slot)*100.,juce::dontSendNotification);
            reverbAmount.setEnabled(editor.processor.masterEffectModelAvailable(effect));
            reverbAmount.setName(effect==Processor::reverb?"Reverb Amount":"Reverb Return");
            reverbAmount.setTooltip(editor.midiTooltip(effect==Processor::reverb?"Amount: room size and wet/dry balance.":"Wet Return; dry stays unchanged.",Processor::midiTargetMasterAmount(slot)));}
        bool geometryRecall=false;
        if(geometryMode){const auto voice=mitfx::CharacterChorus::forVoice(static_cast<mitfx::ChorusVoice>(int(layerState.values[46])));
            geometryRecall=std::abs(layerState.values[47]-voice.width)<.0001f&&std::abs(layerState.values[48]-voice.motion)<.0001f
                &&std::abs(layerState.values[49]-voice.warmth)<.0001f&&std::abs(layerState.values[50]-voice.irregularity)<.0001f;}
        for(int i=0;i<4;++i){auto& key=geometryKeys[size_t(i)];key.setVisible(geometryMode);
            key.setEnabled(geometryMode&&editor.processor.layerEffectModelAvailable(2,1));
            key.setToggleState(geometryMode&&(i==0?layerState.bypass(2):!layerState.bypass(2)&&geometryRecall&&int(layerState.values[46])==i-1),juce::dontSendNotification);}
        geometryCustom=geometryMode&&!layerState.bypass(2)&&!geometryRecall;
        for(auto& enable:eqBandEnabled)enable.setVisible(parametricMode);
        originalChorusAmount.setVisible(originalChorusMode);
        originalChorusReturn.setVisible(originalChorusMode);
        if(originalChorusMode){auto* focus=juce::Component::getCurrentlyFocusedComponent();
            const bool typing=focus&&originalChorusAmount.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typing&&!originalChorusAmount.isMouseButtonDown())originalChorusAmount.setValue(editor.processor.layer(layer).effects[2]*100.,juce::dontSendNotification);
            originalChorusAmount.setTooltip(editor.midiTooltip("Blend from dry at 0% to the default two-voice chorus at 100%.",Processor::midiTargetLayerEffect(layer,2)));
            const bool typingReturn=focus&&originalChorusReturn.isParentOf(focus)&&dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr;
            if(!typingReturn&&!originalChorusReturn.isMouseButtonDown())originalChorusReturn.setValue(layerState.values[originalChorusReturnControl],juce::dontSendNotification);
            originalChorusReturn.setTooltip(editor.midiTooltip("Adjust the level of the two delayed voices. Double-click for unity gain (0 dB).",Processor::midiTargetOriginalChorusReturn(layer)));}
        const int modelCount=model.getNumItems();
        const bool canSelectModel=active&&!consoleUnavailableMode&&modelCount>1;
        modelRotary.setVisible(canSelectModel);
        modelRotary.setEnabled(canSelectModel);
        if(canSelectModel){
            modelRotary.setName(model.getName());
            const int textWidth=octaverMode||hallFamilyMode?202:138;
            if(modelRotary.getTextBoxWidth()!=textWidth)
                modelRotary.setTextBoxStyle(juce::Slider::TextBoxBelow,true,textWidth,22);
            if(modelRotary.getMaximum()!=modelCount-1)
                modelRotary.setRange(0,modelCount-1,1);
            modelRotary.setValue(model.getSelectedItemIndex(),juce::dontSendNotification);
            modelRotary.updateText();
            modelRotary.setTooltip(model.getTooltip());
        }
        characterRotary.setVisible(drenchedMode);
        characterRotary.setEnabled(drenchedMode);
        if(drenchedMode){
            characterRotary.setValue(character.getSelectedItemIndex(),juce::dontSendNotification);
            characterRotary.setTooltip(character.getTooltip());
        }
        for(auto& value:octaverReadouts)value.setVisible(octaverMode);
        if(octaverMode){const int recipe=layerState.model(5);const bool on=recipe!=0;
            octaverReadouts[0].setText(on?(recipe==1||recipe==4?juce::String::fromUTF8("−12 st"):juce::String("+12 st")):juce::String::fromUTF8("—"),juce::dontSendNotification);
            octaverReadouts[1].setText(on?(recipe>=3?"Raised":"Neutral"):juce::String::fromUTF8("—"),juce::dontSendNotification);
            for(auto& value:octaverReadouts)value.setAlpha(on?1.f:.4f);
        }
        constrain();
        if(parametricMode){
            eqGraph.selected=selectedEqBand;eqGraph.sampleRate=editor.processor.getSampleRate()>0?editor.processor.getSampleRate():44100.;eqGraph.repaint();
            for (size_t band = 0; band < eqBandEnabled.size(); ++band) {
                auto& toggle = eqBandEnabled[band];
                const auto control = ParametricEqGraph::enabledControl(int(band));
                const auto value=slot>=0?masterState.values[size_t(masterEqControlForTone(control))]:layerState.values[size_t(control)];
                toggle.setToggleState(value > .5f, juce::dontSendNotification);
                toggle.setTooltip(editor.midiTooltip("Enable this EQ band", editor.midiTargetFor(&toggle)));
            }
        }
        if(graphicMode||parametricMode){
            title=juce::String(slot>=0?"MASTER ":"LAYER ")+juce::String((slot>=0?slot:layer)+1).paddedLeft('0',2)
                +(graphicMode?" / Graphic EQ":" / Parametric EQ");
            status.setVisible(false);
        }
        else if(drenchedMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / Drenched";status.setVisible(false);}
        else if(lushMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / Easy Shimmer";body.setVisible(false);status.setVisible(false);}
        else if(geometryMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Geometry Chorus";status.setVisible(false);}
        else if(geometryFamilyMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Duet Chorus";
            body.setVisible(false);status.setVisible(false);}
        else if(canvasMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+(effect==11||effect==12?" / Canvas Delay":" / Canvas Reverb");body.setVisible(false);status.setVisible(false);}
        else if(psxMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / Console Reverb";body.setVisible(false);status.setVisible(false);}
        else if(driveMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Drive + Cabinet";body.setVisible(false);status.setVisible(false);}
        else if(echoMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Tempo Echo";body.setVisible(false);status.setVisible(false);}
        else if(fetMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / FET Compressor";body.setVisible(false);status.setVisible(false);}
        else if(hallMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / Long Hall";body.setVisible(false);status.setVisible(false);}
        else if(fixedReverbMode){title="MASTER "+juce::String(slot+1).paddedLeft('0',2)+" / "+masterModelNames[effect];body.setVisible(false);viewport.setVisible(false);status.setVisible(false);}
        else if(warblerMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Warbler";body.setVisible(false);viewport.setVisible(true);
            const bool unavailable=!editor.processor.layerEffectModelAvailable(4,layerState.model(4));status.setVisible(unavailable);
            if(unavailable)status.setText("Unavailable at "+juce::String(editor.processor.getSampleRate()*.001,1)+" kHz",juce::dontSendNotification);}
        else if(octaverMode){title="LAYER "+juce::String(layer+1).paddedLeft('0',2)+" / Octaver";body.setVisible(false);viewport.setVisible(false);
            const bool unavailable=!editor.processor.layerEffectModelAvailable(5,1);status.setVisible(unavailable);
            if(unavailable)status.setText("Supports 44.1, 48, 88.2 and 96 kHz",juce::dontSendNotification);}
        else status.setVisible(!consoleUnavailableMode);
        getProperties().set("targetActive",active);getProperties().set("targetLayer",layer);
        getProperties().set("targetMasterSlot",active?slot:-1);
        syncing=false;resized();repaint();
        for(auto& card:editor.masterSlots)if(card)card->repaint();
        for(auto& row:editor.rows)if(row)row->repaint();
        editor.repaint(editor.backendPanel);
    }
    juce::Point<int> panelSizeForFamily() const
    {
        if(consoleUnavailableMode) return {440,120};
        if(hallFamilyMode) return {480,260};
        if(warblerMode||octaverMode) return {600,260};
        if(eqFamilyMode) return {960,500};
        if(driveFamilyMode) return {900,360};
        if(geometryFamilyMode) return {760,392};
        if(echoFamilyMode) return {1000,500};
        if(shimmerFamilyMode) return {840,392};
        if(fetFamilyMode) return {940,476};
        if(canvasMode||psxMode) return {880,460};
        if(modulationMode) return {680,300};
        return {680,392};
    }
    void constrain(){
        const int bottom=editor.masterPanel.getY()-8;
        const auto size=panelSizeForFamily();
        const int height=juce::jmin(size.y,juce::jmax(260,bottom-84));
        if(getWidth()!=size.x||getHeight()!=height)setSize(size.x,height);
        setTopLeftPosition(juce::jlimit(12,std::max(12,editor.getWidth()-getWidth()-12),getX()),
                           juce::jlimit(84,std::max(84,bottom-getHeight()),getY()));
    }
    void resized() override {
        auto area=getLocalBounds().reduced(18,12);auto header=area.removeFromTop(28);close.setBounds(header.removeFromRight(66));
        if (consoleUnavailableMode) {
            body.setBounds(area.withTrimmedTop(10));
            return;
        }
        if(hallFamilyMode){
            bypass.setBounds(header.removeFromRight(40).withSizeKeepingCentre(26,26));
            area.removeFromTop(30);area.removeFromBottom(20);const int width=(area.getWidth()-12)/2;
            hallGroups[0]=area.removeFromLeft(width);area.removeFromLeft(12);hallGroups[1]=area;
            modelRotary.setBounds(hallGroups[0].reduced(4,0).withTrimmedTop(28).withTrimmedBottom(4));
            viewport.setBounds(hallGroups[1]);viewport.setScrollBarsShown(false,false);fields.setSize(viewport.getWidth(),viewport.getHeight());
            for(auto& entry:parameterRows)entry.second->setBounds(fields.getLocalBounds().reduced(4).withTrimmedTop(4));
            reverbAmount.setBounds(hallGroups[1].reduced(4,0).withTrimmedTop(28).withTrimmedBottom(4));
            return;
        }
        if(octaverMode){
            bypass.setBounds(header.removeFromRight(40).withSizeKeepingCentre(26,26));
            area.removeFromTop(30);area.removeFromBottom(20);octaverGroups[0]=area.removeFromLeft(228);area.removeFromLeft(12);
            const int width=(area.getWidth()-12)/2;octaverGroups[1]=area.removeFromLeft(width);area.removeFromLeft(12);octaverGroups[2]=area;
            modelRotary.setBounds(octaverGroups[0].reduced(4,0).withTrimmedTop(28).withTrimmedBottom(4));
            for(int i=0;i<2;++i)octaverReadouts[size_t(i)].setBounds(octaverGroups[size_t(i+1)].reduced(4).withTrimmedTop(28).withTrimmedBottom(8));
            status.setBounds(18,getHeight()-30,getWidth()-36,20);return;
        }
        if(warblerMode){
            bypass.setBounds(header.removeFromRight(40).withSizeKeepingCentre(26,26));
            area.removeFromTop(30);area.removeFromBottom(20);const int width=(area.getWidth()-24)/3;
            for(auto& group:warblerGroups){group=area.removeFromLeft(width);area.removeFromLeft(12);}
            modelRotary.setBounds(warblerGroups[0].reduced(4,0).withTrimmedTop(28).withTrimmedBottom(4));
            viewport.setBounds(warblerGroups[1].getUnion(warblerGroups[2]));viewport.setScrollBarsShown(false,false);fields.setSize(viewport.getWidth(),viewport.getHeight());
            for(auto& entry:parameterRows){const int index=entry.first==warbleSpeedControl?1:2;
                entry.second->setBounds(warblerGroups[size_t(index)].reduced(4).withTrimmedTop(4).translated(-viewport.getX(),-viewport.getY()));}
            status.setBounds(18,getHeight()-30,getWidth()-36,20);return;
        }
        // Keep the hit targets at the same coordinates while the model changes.
        const bool hasModel=modelRotary.isVisible();
        bypass.setBounds(area.getRight()-45,83,26,26);
        if(hasModel){
            modelRotary.setBounds(20,70,170,74);
            characterRotary.setBounds(210,70,170,74);
            reset.setBounds(392,83,26,26);
            area.removeFromTop(112);
        } else {
            bypass.setBounds(header.removeFromRight(40).withSizeKeepingCentre(26,26));
            area.removeFromTop(8);
        }
        area.removeFromBottom(8);
        status.setBounds(area.withY(area.getBottom()-24).withHeight(24));
        body.setBounds(area.reduced(2,8).withTrimmedBottom(24));

        if(originalChorusMode){
            geometryReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            originalChorusControls=area.removeFromLeft(174);area.removeFromLeft(12);originalChorusVisual=area;
            originalChorusAmount.setBounds(originalChorusControls.reduced(4,0).withTrimmedTop(49).withTrimmedBottom(6));
            originalChorusReturn.setBounds(geometryReturnGroup.reduced(6,0).withTrimmedTop(36).withTrimmedBottom(4));
            return;
        }
        if(lushMode){
            shimmerReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            auto facts=area.removeFromBottom(55);area.removeFromBottom(8);
            lushGraphGroup=area;
            const int width=(facts.getWidth()-8)/2;
            for(int i=0;i<2;++i){
                lushFactGroups[size_t(i)]=facts.removeFromLeft(width);
                facts.removeFromLeft(8);
                lushFacts[size_t(i)].setBounds(lushFactGroups[size_t(i)].withTrimmedTop(23).withTrimmedBottom(4));
            }
            lushSpace.setBounds(lushGraphGroup.reduced(4));
            lushReturn.setBounds(shimmerReturnGroup.reduced(6,0).withTrimmedTop(36).withTrimmedBottom(4));
            return;
        }
        if(fetMode){
            viewport.setBounds(area);viewport.setScrollBarsShown(false,false);fields.setSize(area.getWidth(),area.getHeight());
            fetGainGroup=area.removeFromLeft(304);area.removeFromLeft(12);fetRatioGroup=area.removeFromLeft(88);area.removeFromLeft(12);
            fetSecondaryGroup=area.removeFromBottom(86);area.removeFromBottom(12);fetMeter.setBounds(area);
            const int keyHeight=(fetRatioGroup.getHeight()-34)/5;
            for(int i=0;i<5;++i)fetRatioKeys[size_t(i)].setBounds(fetRatioGroup.getX()+8,fetRatioGroup.getY()+30+i*keyHeight,fetRatioGroup.getWidth()-16,keyHeight-4);
            auto bank=fetGainGroup.withTrimmedTop(30);const int cellHeight=(bank.getHeight()-10)/2,cellWidth=bank.getWidth()/2;
            for(auto& entry:parameterRows){const int c=entry.first;entry.second->setVisible(c!=5);
                if(c==2||c==6||c==3||c==4){const int column=c==6||c==4?1:0,row=c==3||c==4?1:0;
                    auto box=juce::Rectangle<int>{bank.getX()+column*cellWidth+4,bank.getY()+row*(cellHeight+10),cellWidth-8,cellHeight-4};
                    entry.second->setBounds(box.translated(-viewport.getX(),-viewport.getY()));}
                else if(c==7||c==8){const int width=fetSecondaryGroup.getWidth()/2;
                    entry.second->setBounds(fetSecondaryGroup.getX()-viewport.getX()+(c-7)*width+6,fetSecondaryGroup.getY()-viewport.getY()+4,width-12,fetSecondaryGroup.getHeight()-8);}}
            return;
        }
        if(echoMode){
            echoReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            viewport.setBounds(area);viewport.setScrollBarsShown(false,false);fields.setSize(area.getWidth(),area.getHeight());
            echoGroups[0]=area.removeFromTop(158);area.removeFromTop(10);
            echoGroups[1]=area.removeFromLeft(320);area.removeFromLeft(12);echoGroups[2]=area;
            for(auto& entry:parameterRows){const int c=entry.first;entry.second->setVisible(c>=54&&c<=65);
                if(c==54)entry.second->setBounds(200,48,180,96);
                else if(c==55)entry.second->setBounds(382,48,180,96);
                else if(c==65)entry.second->setBounds(echoReturnGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4));
                else if(c>=56&&c<=64){const int group=c<=59?0:c<=61?1:2,count=group==0?4:group==1?2:3,index=group==0?(c==58?0:c==59?1:c==57?2:3):group==1?c-60:c-62;
                    auto box=echoGroups[size_t(group)].translated(-viewport.getX(),-viewport.getY()).withTrimmedTop(30);const int width=box.getWidth()/count;
                    entry.second->setBounds(box.getX()+index*width+4,box.getY(),width-8,box.getHeight()-4);}}
            return;
        }
        if(driveMode){
            driveOutputGroup=area.removeFromRight(64);area.removeFromRight(12);driveGroups[0]=area.removeFromLeft(132);area.removeFromLeft(12);
            driveGroups[1]=area.removeFromLeft(360);area.removeFromLeft(12);driveGroups[2]=area;
            driveStage.setBounds(driveGroups[0].getRight()-28,driveGroups[0].getY()+5,22,20);
            viewport.setBounds(driveGroups[0].getUnion(driveGroups[2]));viewport.setScrollBarsShown(false,false);fields.setSize(viewport.getWidth(),viewport.getHeight());
            for(auto& entry:parameterRows){const int c=entry.first;entry.second->setVisible(c>=34&&c<=40);
                if(c==40)entry.second->setBounds(driveOutputGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4));
                else if(c>=34&&c<=39){const int group=c==34?0:c<=37?1:2,count=group==0?1:group==1?3:2,index=group==0?0:group==1?c-35:c-38;
                    auto box=driveGroups[size_t(group)].translated(-viewport.getX(),-viewport.getY()).withTrimmedTop(38);const int width=box.getWidth()/count;
                    entry.second->setBounds(box.getX()+index*width+4,box.getY(),width-8,box.getHeight()-4);}}
            return;
        }
        if(canvasMode||psxMode){canvasReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            if(canvasMode){canvasProfileGroup=area.removeFromBottom(58);area.removeFromBottom(8);}
            canvasGraphGroup=area;(psxMode?psxSpace:canvasSpace).setBounds(area.reduced(4));
            (psxMode?psxReturn:canvasReturn).setBounds(canvasReturnGroup.reduced(6,0).withTrimmedTop(30).withTrimmedBottom(4));return;}
        if(geometryMode){
            geometryReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            for(int i=0;i<4;++i)geometryKeys[size_t(i)].setBounds(330+i*62,79,62,36);
            geometryGroups[0]=area.removeFromLeft((area.getWidth()-12)/2);area.removeFromLeft(12);geometryGroups[1]=area;
            viewport.setScrollBarsShown(false,false);viewport.setBounds(geometryGroups[0].getUnion(geometryGroups[1]));fields.setSize(viewport.getWidth(),viewport.getHeight());
            for(auto& entry:parameterRows){const int c=entry.first;entry.second->setVisible(c>=47&&c<=51);
                if(c==51)entry.second->setBounds(geometryReturnGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4));
                else if(c>=47&&c<=50){const int group=(c-47)/2,column=(c-47)%2;auto box=geometryGroups[size_t(group)].translated(-viewport.getX(),-viewport.getY()).withTrimmedTop(30);
                    const int width=box.getWidth()/2;entry.second->setBounds(box.getX()+column*width+4,box.getY(),width-8,box.getHeight()-4);}}
            return;
        }
        if(drenchedMode){
            shimmerReturnGroup=area.removeFromRight(64);area.removeFromRight(12);
            const int unit=(area.getWidth()-24)/7;
            for(int group=0;group<3;++group){const int count=group==0?3:2;auto box=area.removeFromLeft(group==2?area.getWidth():unit*count);
                shimmerGroups[size_t(group)]=box;area.removeFromLeft(12);
                const int controls[3][3]={{shimmerSize,shimmerDiffusion,shimmerFeedback},{shimmerMotion,shimmerPitch,0},{shimmerTone,shimmerLowCut,0}};
                box.removeFromTop(30);const int width=box.getWidth()/count;
                for(int n=0;n<count;++n){const int index=controls[group][n]-1;auto cell=box.removeFromLeft(width).reduced(4,4);
                    labels[size_t(index)].setBounds(cell.removeFromTop(20));sliders[size_t(index)].setBounds(cell);}
            }
            // All value boxes are 22px high and finish 4px above their group bottom.
            auto output=shimmerReturnGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4);
            labels[size_t(shimmerReturn-1)].setBounds(output.removeFromTop(22));
            output.removeFromTop(8);sliders[size_t(shimmerReturn-1)].setBounds(output);return;
        }
        if(graphicMode||parametricMode){
            eqOutputGroup=area.removeFromRight(64);area.removeFromRight(12);
        }
        if(parametricMode){
            eqGraph.setBounds(area.removeFromTop(165));area.removeFromTop(8);
            viewport.setScrollBarsShown(false,false);viewport.setBounds(area);
            const int groupWidth=area.getWidth()/5;
            for(int b=0;b<5;++b){eqGroups[size_t(b)]={area.getX()+b*groupWidth,area.getY(),groupWidth-4,area.getHeight()};
                eqBandEnabled[size_t(b)].setBounds(eqGroups[size_t(b)].withTrimmedLeft(4).withHeight(25));}
            for(auto& entry:parameterRows){const int c=entry.first;int band=-1,column=-1;
                for(int b=0;b<5;++b){if(c==ParametricEqGraph::frequencyControl(b)){band=b;column=0;}
                    if(c==ParametricEqGraph::qControl(b)){band=b;column=(b==0||b==4)?1:2;}
                    if(b>0&&b<4&&c==21+(b-1)*4){band=b;column=1;}}
                if(c==14){band=0;column=2;}if(c==18){band=4;column=2;}
                entry.second->setVisible(band>=0||c==2);
                if(c==2){entry.second->setLabel("Output");entry.second->setBounds(eqOutputGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4));}
                else if(band>=0){const int width=(groupWidth-8)/3;
                    if(c!=14&&c!=18)entry.second->setLabel(c==ParametricEqGraph::frequencyControl(band)?"Freq":c==ParametricEqGraph::qControl(band)?"Q":"Gain");
                    entry.second->setBounds(band*groupWidth+column*width+2,30,width,area.getHeight()-34);}}
            fields.setSize(area.getWidth(),area.getHeight());return;
        }
        viewport.setBounds(graphicMode?area.withTrimmedTop(6).withTrimmedBottom(4):area.reduced(0,4));
        viewport.setScrollBarsShown(!graphicMode,false);
        const int fieldWidth=juce::jmax(1,viewport.getWidth()-(graphicMode?0:viewport.getScrollBarThickness()+2));
        if(graphicMode){
            fields.setSize(fieldWidth,viewport.getHeight());
            const int column=(fieldWidth-42)/8;
            for(auto& entry:parameterRows){
                if(entry.first==2)
                    entry.second->setBounds(eqOutputGroup.reduced(6,0).withTrimmedTop(6).withTrimmedBottom(4));
                else
                    entry.second->setBounds(42+(entry.first-3)*column,0,column,viewport.getHeight());
            }
        } else {
            int rowY=0;for(auto& entry:parameterRows)if(entry.second->isVisible()){entry.second->setBounds(0,rowY,fieldWidth,32);rowY+=32;}
            fields.setSize(fieldWidth,juce::jmax(viewport.getHeight(),rowY));
        }
    }
    void paint(juce::Graphics& g) override {
        g.setColour(panel);g.fillRoundedRectangle(getLocalBounds().toFloat(),8);
        if(driveMode){g.setTiledImageFill(driveLeather,0,0,1.f);g.fillRoundedRectangle(getLocalBounds().toFloat(),8);}
        g.setColour(gold);g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1),8,1.5f);
        text(g,title,{20,12,getWidth()-110,28},16,gold,true);
        if (consoleUnavailableMode) return;
        if(modelRotary.isVisible()&&!hallFamilyMode&&!warblerMode&&!octaverMode)
            text(g,canvasMode?"Space":"Model",modelRotary.getBounds().translated(0,-22).withHeight(20),12,cream,true,juce::Justification::centred);
        if(drenchedMode)
            text(g,"Character",characterRotary.getBounds().translated(0,-22).withHeight(20),12,cream,true,juce::Justification::centred);
        if(lushMode){
            for(const auto r:{lushGraphGroup,shimmerReturnGroup}){g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.55f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);}
            g.setColour(juce::Colour(0xffb54340));g.fillRect(shimmerReturnGroup.getX()+4,shimmerReturnGroup.getY(),shimmerReturnGroup.getWidth()-8,2);
            text(g,"Return",shimmerReturnGroup.withTrimmedTop(6).withHeight(22),12,cream,false,juce::Justification::centred);
            const char* names[]={"Octave cloud","Pre-delay"};for(int i=0;i<2;++i){const auto r=lushFactGroups[size_t(i)];
                g.setColour(raised.withAlpha(.55f));g.fillRoundedRectangle(r.toFloat().reduced(6,0),4);
                text(g,names[i],r.withTrimmedTop(4).withHeight(19),11,secondary,false,juce::Justification::centred);}return;
        }
        if(hallFamilyMode){
            for(auto r:hallGroups){g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.65f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);}
            text(g,"Model",hallGroups[0].withTrimmedTop(8).withHeight(20),12,cream,true,juce::Justification::centred);
            if(fixedReverbMode){const int type=editor.processor.masterEffect(slot);
                text(g,type==Processor::reverb?"Amount":"Return",hallGroups[1].withTrimmedTop(8).withHeight(20),12,cream,true,juce::Justification::centred);}
        }
        if(octaverMode){
            const auto accent=juce::Colour(0xffa88ac6);const char* captions[]={"Recipe","Pitch","Formant"};
            for(int i=0;i<3;++i){const auto r=octaverGroups[size_t(i)].toFloat();
                g.setColour(i==0?accent.interpolatedWith(background,.91f):background);g.fillRoundedRectangle(r,4);
                g.setColour(accent.withAlpha(.65f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1.f);
                text(g,captions[i],octaverGroups[size_t(i)].withTrimmedTop(8).withHeight(20),12,cream,true,juce::Justification::centred);}
        }
        if(warblerMode){
            const int layer=resolvedLayer();const int profile=layer<0?0:editor.processor.layerEffectsState(layer).model(4);
            const auto accent=profile==1?juce::Colour(0xff6fadc2):profile==2?juce::Colour(0xffa88ac6):gold;
            for(int i=0;i<3;++i){const auto r=warblerGroups[size_t(i)].toFloat();
                g.setColour(i==0?accent.interpolatedWith(background,.91f):background);g.fillRoundedRectangle(r,4);
                g.setColour(accent.withAlpha(.65f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1.f);}
            text(g,"Profile",warblerGroups[0].withTrimmedTop(8).withHeight(20),12,cream,true,juce::Justification::centred);
        }
        if(originalChorusMode){
            for(auto r:{originalChorusControls,originalChorusVisual}){g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.5f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);}
            g.setColour(background);g.fillRoundedRectangle(geometryReturnGroup.toFloat(),4);
            g.setColour(juce::Colour(0xffb54340));g.fillRect(geometryReturnGroup.getX()+4,geometryReturnGroup.getY(),geometryReturnGroup.getWidth()-8,2);
            text(g,"Return",geometryReturnGroup.withTrimmedTop(6).withHeight(22),12,cream,false,juce::Justification::centred);
            text(g,"VOICE",originalChorusControls.withTrimmedLeft(10).withHeight(26),11,gold,true);
            text(g,"Amount",{originalChorusAmount.getX(),originalChorusControls.getY()+27,originalChorusAmount.getWidth(),20},12,cream,true,juce::Justification::centred);
            text(g,"DELAY MODULATION",originalChorusVisual.withTrimmedLeft(12).withHeight(28),11,gold,true);
            const double hostBpm=editor.processor.effectsHostBpm();
            const double bpm=std::isfinite(hostBpm)&&hostBpm>0?hostBpm:120.;
            text(g,juce::String(bpm,1)+" BPM",originalChorusVisual.withTrimmedLeft(originalChorusVisual.getWidth()-98).withTrimmedRight(12).withHeight(28),11,secondary,false,juce::Justification::centredRight);
            auto plot=originalChorusVisual.toFloat().withTrimmedLeft(44).withTrimmedRight(14).withTrimmedTop(50).withTrimmedBottom(46);
            for(int i=0;i<3;++i){const float y=plot.getY()+plot.getHeight()*float(i)*.5f;g.setColour(border);g.drawHorizontalLine(int(y),plot.getX(),plot.getRight());
                text(g,juce::String(22-3*i)+" ms",{originalChorusVisual.getX()+2,int(y)-8,38,16},10,secondary,false,juce::Justification::centredRight);}
            const int layer=resolvedLayer();const float amount=layer<0?0:editor.processor.layer(layer).effects[2];
            const bool active=layer>=0&&!editor.processor.layerEffectsState(layer).bypass(2);
            const juce::Colour colours[]={gold,juce::Colour(0xff91b9c4)};
            for(int stage=0;stage<2;++stage){juce::Path curve;
                const float centreMs=stage==0?20.f:18.f, excursionMs=stage==0?2.f:.9f, cycles=stage==0?1.f:8.f;
                for(int n=0;n<=192;++n){const float p=float(n)/192.f,x=plot.getX()+plot.getWidth()*p;
                    const float delayMs=centreMs-excursionMs*std::sin(p*cycles*juce::MathConstants<float>::twoPi);
                    const float y=plot.getY()+plot.getHeight()*(22.f-delayMs)/6.f;
                    if(n==0)curve.startNewSubPath(x,y);else curve.lineTo(x,y);}
                g.setColour(colours[stage].withAlpha(active?.32f+amount*.6f:.22f));g.strokePath(curve,juce::PathStrokeType(1.6f));
                const int x=originalChorusVisual.getX()+44+stage*74,y=originalChorusVisual.getBottom()-28;
                g.setColour(colours[stage]);g.drawLine(float(x),float(y+8),float(x+18),float(y+8),1.6f);
                text(g,stage==0?"1/1":"1/8",{x+24,y,40,17},11,cream);}
            text(g,"4 beats",{originalChorusVisual.getRight()-94,originalChorusVisual.getBottom()-28,80,17},10,secondary,false,juce::Justification::centredRight);
            return;
        }
        if(fetMode){
            text(g,"FET",{360,67,300,40},27,gold,true);g.setColour(gold.withAlpha(.35f));g.drawHorizontalLine(112,360,715);
            for(auto r:{fetGainGroup,fetRatioGroup,fetSecondaryGroup}){g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.5f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);}
            text(g,"GAIN / TIMING",fetGainGroup.withTrimmedLeft(12).withHeight(27),11,gold,true);
            text(g,"RATIO",fetRatioGroup.withHeight(27),11,gold,true,juce::Justification::centred);
            const int middle=fetGainGroup.getY()+30+(fetGainGroup.getHeight()-40)/2;
            text(g,"1 - 7 / FASTER >",{fetGainGroup.getX()+65,middle+1,fetGainGroup.getWidth()-130,10},8,secondary,false,juce::Justification::centred);
        }
        if(echoMode){
            const char* names[]={"TIMING","FEEDBACK","COLOUR"};
            for(int i=0;i<3;++i){auto r=echoGroups[size_t(i)];
                g.setGradientFill(juce::ColourGradient(juce::Colour(0xff292725),float(r.getX()),float(r.getY()),juce::Colour(0xff202223),float(r.getX()),float(r.getBottom()),false));g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(juce::Colour(0xff45423c).withAlpha(.7f));g.drawRoundedRectangle(r.toFloat().reduced(.5f),4,1.f);
                g.setColour(gold.withAlpha(.5f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);
                text(g,names[i],r.withTrimmedLeft(12).withHeight(27),11,gold,true);}
            g.setColour(background);g.fillRoundedRectangle(echoReturnGroup.toFloat(),4);
            g.setColour(juce::Colour(0xffb54340));g.fillRect(echoReturnGroup.getX()+4,echoReturnGroup.getY(),echoReturnGroup.getWidth()-8,2);
            const int layer=resolvedLayer();if(layer>=0){
                const auto s=editor.processor.layerEffectsState(layer);
                const auto timing=mitfx::TempoEcho::resolveTiming(rackEcho(s,1,editor.processor.effectsHostBpm()),editor.processor.getSampleRate()>0?editor.processor.getSampleRate():48000.);
                const auto bpm=juce::String(timing.bpm,1)+" BPM";
                const auto delay=juce::String(timing.effectiveSeconds*1000.,1)+" ms";
                const bool free=s.values[55]==0;
                const auto source=free?juce::String("Free time"):delay+(s.values[55]==2?(timing.hostFallback?" / Manual fallback":" / Host sync"):" / Manual");
                const auto counter=echoGroups[0].withTrimmedLeft(echoGroups[0].getWidth()/2).withY(72).withHeight(28);
                text(g,free?delay:bpm,counter,20,cream,true,juce::Justification::centred);
                text(g,source+(timing.clamped?" / limited":""),counter.withY(106).withHeight(20),11,secondary,false,juce::Justification::centred);
            }
        }
        if(driveMode){
            text(g,"DRIVE",{360,64,210,38},25,gold,true);
            g.setColour(gold.withAlpha(.35f));g.drawHorizontalLine(105,360,650);
            const char* headings[]={"GAIN","TONE STACK","CABINET"};
            for(int i=0;i<4;++i){auto r=(i==3?driveOutputGroup:driveGroups[size_t(i)]).toFloat();
                juce::ColourGradient finish(juce::Colour(0xff572823),r.getX(),r.getY(),juce::Colour(0xff321a1b),r.getX(),r.getBottom(),false);
                g.setGradientFill(finish);g.fillRoundedRectangle(r,5);g.setColour(cream.withAlpha(.4f));g.drawRoundedRectangle(r.reduced(2),4,1.f);
                if(i<3)text(g,headings[i],r.toNearestInt().withTrimmedLeft(12).withHeight(30),11,cream,true);
            }
        }
        if((canvasMode||psxMode)&&validMaster()){
            g.setColour(background);g.fillRoundedRectangle(canvasGraphGroup.toFloat(),4);g.fillRoundedRectangle(canvasReturnGroup.toFloat(),4);
            g.setColour(gold.withAlpha(.5f));g.fillRect(canvasGraphGroup.getX()+6,canvasGraphGroup.getY(),canvasGraphGroup.getWidth()-12,1);
            g.setColour(juce::Colour(0xffb54340));g.fillRect(canvasReturnGroup.getX()+4,canvasReturnGroup.getY(),canvasReturnGroup.getWidth()-8,2);
            text(g,"Return",canvasReturnGroup.withTrimmedTop(6).withHeight(22),12,cream,false,juce::Justification::centred);
            if(canvasMode){
            const int type=editor.processor.masterEffect(slot);const auto& preset=canvasPresets[size_t(type-canvasFirstType)];const bool delay=type==11||type==12;
            const double decay=preset.decaySeconds*(.5+.5*canvasEffectiveTime(preset.time)/56.);
            const juce::String names[]={delay?"Cycle":"Decay target",delay?"Feedback":"Damping",delay?"Routing":"Diffusion"};
            const juce::String values[]={delay?juce::String(preset.time*3.5,0)+" ms":juce::String(decay,decay<1?2:1)+" s",
                delay?juce::String(canvasCycleGain(preset.feedback)*100.,1)+"%":juce::String(preset.dampingHz*.001,1)+" kHz",
                delay?juce::String(type==12?"Panning":"Stereo"):juce::String(preset.diffusion*100,0)+"%"};
            auto cells=canvasProfileGroup;const int width=(cells.getWidth()-16)/3;
            for(int i=0;i<3;++i){auto cell=cells.removeFromLeft(width);cells.removeFromLeft(8);g.setColour(background);g.fillRoundedRectangle(cell.toFloat(),4);
                text(g,names[i],cell.withTrimmedLeft(12).withHeight(24),11,secondary);
                text(g,values[i],cell.withTrimmedLeft(12).withTrimmedTop(24).withHeight(28),15,cream,true);}}
        }
        if(geometryMode){const char* captions[]={"OFF","PRESENCE","WARM","MOTION"};
            for(int i=0;i<4;++i)text(g,captions[i],{330+i*62,115,62,17},9,i==0?secondary:gold,false,juce::Justification::centred);
            if(geometryCustom)text(g,"Custom",{590,83,75,28},11,secondary);
            const char* headings[]={"STEREO FIELD","TEXTURE"};
            for(int i=0;i<2;++i){auto r=geometryGroups[size_t(i)];g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.5f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);text(g,headings[i],r.withTrimmedLeft(10).withHeight(26),11,gold,true);}
            auto r=geometryReturnGroup.toFloat();g.setColour(background);g.fillRoundedRectangle(r,4);g.setColour(juce::Colour(0xffb54340));g.fillRect(r.getX()+4,r.getY(),r.getWidth()-8,2.f);}
        if(drenchedMode){
            const char* headings[]={"SPACE","MOVEMENT","COLOUR"};
            for(int i=0;i<3;++i){auto r=shimmerGroups[size_t(i)];g.setColour(background);g.fillRoundedRectangle(r.toFloat(),4);
                g.setColour(gold.withAlpha(.5f));g.fillRect(r.getX()+6,r.getY(),r.getWidth()-12,1);
                text(g,headings[i],r.withTrimmedLeft(10).withHeight(26),11,gold,true);}
            auto r=shimmerReturnGroup.toFloat();g.setColour(background);g.fillRoundedRectangle(r,4);
            g.setColour(juce::Colour(0xffb54340));g.fillRect(r.getX()+4,r.getY(),r.getWidth()-8,2.f);
        }
        if(parametricMode){for(int b=0;b<5;++b){auto r=eqGroups[size_t(b)].toFloat();g.setColour(background);g.fillRoundedRectangle(r,4);
            g.setColour(eqGraph.colour(b).withAlpha(.65f));g.fillRect(r.getX()+4,r.getY(),r.getWidth()-8,2.f);}}
        if(graphicMode||parametricMode){
            auto r=eqOutputGroup.toFloat();g.setColour(background);g.fillRoundedRectangle(r,4);
            g.setColour(juce::Colour(0xffb54340));g.fillRect(r.getX()+4,r.getY(),r.getWidth()-8,2.f);
        }
        if(graphicMode&&!parameterRows.empty()){
            const auto band=std::find_if(parameterRows.begin(),parameterRows.end(),[](const auto& row){return row.first==3;});
            if(band==parameterRows.end())return;
            auto* row=band->second.get();
            for(int db:{12,6,0,-6,-12}){
                const int y=getLocalPoint(row,juce::Point<int>{0,row->graphicGuideY(db)}).y;
                g.setColour(db==0?gold.withAlpha(.58f):border.withAlpha(.8f));
                g.drawHorizontalLine(y,float(viewport.getX()+39),float(viewport.getRight()-4));
                text(g,(db>0?"+":"")+juce::String(db),{viewport.getX(),y-8,32,16},11,db==0?gold:secondary,false,juce::Justification::centredRight);
            }
            text(g,"dB",{viewport.getX()+2,viewport.getY(),30,20},10,secondary);
        }
    }
    void mouseDown(const juce::MouseEvent& e) override {dragging=e.y<40;if(dragging)dragger.startDraggingComponent(this,e);}
    void mouseDrag(const juce::MouseEvent& e) override {if(dragging){dragger.dragComponent(this,e,nullptr);constrain();}}
    bool keyPressed(const juce::KeyPress& key) override
    {
        return key == juce::KeyPress::escapeKey && editor.keyPressed(key);
    }
private:
    Editor& editor;int slot=-1,layerEffect=-1,modelFamily=-1;uint64_t layerToken=0,generation=0;
    bool eqFamilyMode=false,modulationMode=false;
    bool syncing=false,dragging=false,modelIsLayer=false,graphicMode=false,parametricMode=false,drenchedMode=false,shimmerFamilyMode=false,geometryMode=false,geometryCustom=false,geometryFamilyMode=false,originalChorusMode=false,canvasMode=false,driveMode=false,driveFamilyMode=false,echoMode=false,echoFamilyMode=false,fetMode=false,fetFamilyMode=false,warblerMode=false,octaverMode=false,hallMode=false,hallFamilyMode=false,fixedReverbMode=false;
    juce::Slider reverbAmount;
    std::array<juce::Rectangle<int>,2> hallGroups;
    std::array<juce::Rectangle<int>,3> octaverGroups;std::array<juce::Label,2> octaverReadouts;
    std::array<juce::Rectangle<int>,3> warblerGroups;
    FetConsoleMeter fetMeter;std::array<FetRatioKey,5> fetRatioKeys;juce::Rectangle<int> fetGainGroup,fetRatioGroup,fetSecondaryGroup;
    std::array<juce::Rectangle<int>,3> echoGroups;juce::Rectangle<int> echoReturnGroup;
    EffectPowerButton driveStage;juce::Image driveLeather;std::array<juce::Rectangle<int>,3> driveGroups;juce::Rectangle<int> driveOutputGroup;
    bool psxMode=false, consoleUnavailableMode=false;SpaceResponseGraph psxSpace{SpaceResponseGraph::Family::psx};juce::Slider psxReturn;
    bool lushMode=false;SpaceResponseGraph lushSpace{SpaceResponseGraph::Family::lush};juce::Slider lushReturn;
    juce::Rectangle<int> lushGraphGroup;std::array<juce::Rectangle<int>,2> lushFactGroups;std::array<juce::Label,2> lushFacts;
    SpaceResponseGraph canvasSpace;juce::Slider canvasReturn;juce::Rectangle<int> canvasReturnGroup,canvasGraphGroup,canvasProfileGroup;
    juce::Slider originalChorusAmount,originalChorusReturn;juce::Rectangle<int> originalChorusControls,originalChorusVisual;
    std::array<GeometryModeKey,4> geometryKeys;
    std::array<juce::Rectangle<int>,2> geometryGroups;juce::Rectangle<int> geometryReturnGroup;
    int selectedEqBand=2;
    ParametricEqGraph eqGraph;std::array<juce::ToggleButton,5> eqBandEnabled;
    std::array<juce::Rectangle<int>,5> eqGroups;
    juce::Rectangle<int> eqOutputGroup;
    std::array<juce::Rectangle<int>,3> shimmerGroups;juce::Rectangle<int> shimmerReturnGroup;
    int fieldsSignature=-1;uint64_t controlsRevision=0;
    juce::String title,pinnedPatch,pinnedName;
    juce::ComponentDragger dragger;
    juce::ComboBox model,character;
    juce::Slider modelRotary,characterRotary;
    juce::Label body,status;
    juce::Viewport viewport;juce::Component fields;
    std::vector<std::pair<int,std::unique_ptr<EffectParameterRow>>> parameterRows;
    std::array<juce::Slider,8> sliders;
    std::array<juce::Label,8> labels;
    juce::TextButton close{"Close"},reset{"Reset Character"};
    EffectPowerButton bypass;
};

void Editor::showShimmerControls(int slot){
    if(slot<0||slot>=Processor::effectCount||juce::Component::getCurrentlyModalComponent()!=nullptr)return;
    if(!shimmerPanel){
        shimmerPanel=std::make_unique<ShimmerPanel>(*this);addChildComponent(*shimmerPanel);
        shimmerPanel->setBounds((getWidth()-680)/2,std::max(84,(masterPanel.getY()-392)/2),680,392);
    }
    shimmerPanel->open(slot);shimmerPanel->constrain();shimmerPanel->setVisible(true);shimmerPanel->toFront(true);
}
void Editor::showLayerEffectDetails(int effect){
    if(effect<0||effect>=layerRackFamilyCount||processor.layer(selectedLayer).patch<0
        ||juce::Component::getCurrentlyModalComponent()!=nullptr)return;
    if(!shimmerPanel){
        shimmerPanel=std::make_unique<ShimmerPanel>(*this);addChildComponent(*shimmerPanel);
        shimmerPanel->setBounds((getWidth()-680)/2,std::max(84,(masterPanel.getY()-392)/2),680,392);
    }
    shimmerPanel->openLayer(selectedLayer,effect);shimmerPanel->constrain();shimmerPanel->setVisible(true);shimmerPanel->toFront(true);
}
void Editor::closeShimmerControls(){
    if(shimmerPanel){shimmerPanel->cancelEntry();shimmerPanel->setVisible(false);}
    editingMasterSlot=editingLayerIndex=editingLayerEffect=-1;
    for(auto& card:masterSlots)if(card)card->repaint();
    for(auto& row:rows)if(row)row->repaint();repaint(backendPanel);
    if(isShowing()&&!closing)grabKeyboardFocus();
}

juce::String Editor::layerEffectModelLabel(int layer,int family) const {
    const auto state=processor.layerEffectsState(layer);const int selected=state.model(family);
    if(selected==0)return family==2?"Duet Chorus":family>=4?"Off":"Original";
    if(family==0)return selected==1?"Graphic EQ / 8":"Parametric EQ / 5";
    if(family==1)return selected==1?"Drive + Cabinet":"Russian Fuzz";
    if(family==2)return "Character Chorus";
    if(family==3)return "Tempo Echo";
    const auto profiles=juce::StringArray::fromTokens(layerRackDescriptors[size_t(layerRackOffsets[family])].options,"|","");
    return juce::isPositiveAndBelow(selected,profiles.size())?profiles[selected]:juce::String("Unavailable profile");
}
void Editor::moveLayerEffectCard(int fromFamily,int toFamily,uint64_t token,uint64_t generation){
    if(processor.moveLayerEffectForProgram(generation,token,fromFamily,toFamily))refreshState();
}
void Editor::moveMasterEffectCard(int fromCard,int toCard,uint64_t generation){
    if(processor.moveMasterEffectForProgram(generation,fromCard,toCard))refreshState();
}
void Editor::layoutEffectCards(){
    if(!layoutReady)return;
    auto fx=backendPanel.reduced(14,8);fx.removeFromTop(32);const int width=fx.getWidth()/layerRackFamilyCount;
    for(const int family:processor.layerEffectsState(selectedLayer).order){
        backendCells[size_t(family)]=fx.removeFromLeft(width).reduced(3,0);
        layerEffectCards[size_t(family)]->setBounds(backendCells[size_t(family)]);
    }
    auto master=masterPanel.reduced(14,8);const int masterWidth=master.getWidth()/4;master.removeFromTop(32);
    for(const int slot:processor.masterEffectsOrder())masterSlots[size_t(slot)]->setBounds(master.removeFromLeft(masterWidth).reduced(3,0));
}

class Editor::ShapeControl final : public juce::Component {
public:
    ShapeControl(Editor& owner, size_t controlIndex) : editor(owner), index(controlIndex)
    {
        const auto id = "layer.selected.shape." + juce::String(patchControlIds[index]);
        setComponentID(id + ".cell");
        editor.configureSlider(slider, id, -1, 1, 0.01);
        slider.getProperties().set("qnd.noritakeFader",true);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 18);
        slider.setDoubleClickReturnValue(true, 0);
        slider.textFromValueFunction = [](double value) { return shapeValue(value); };
        slider.valueFromTextFunction = [](const juce::String& value) {
            return value.containsIgnoreCase("original") ? 0.0 : value.getDoubleValue();
        };
        // The slider is constructed before its cell joins the editor hierarchy.
        // Give its text box the editor theme now, including numeric-on-entry.
        slider.setLookAndFeel(&editor.getLookAndFeel());
        slider.setTitle(juce::String(index < 3 ? "TVA " : "TVF ") + patchControlNames[index]);
        status.setComponentID(id + ".status");
        status.setJustificationType(juce::Justification::centred);
        status.setMinimumHorizontalScale(0.85f);
        linkedValue.setComponentID(id + ".linkedValue");
        linkedValue.setJustificationType(juce::Justification::centred);
        linkedValue.setColour(juce::Label::textColourId, secondary);
        for (auto* component : std::initializer_list<juce::Component*> {&slider, &status, &linkedValue})
            addAndMakeVisible(*component);
        slider.onValueChange = [this] {
            if (editor.refreshing || !active) return;
            const auto layer = editor.selectedLayer;
            const auto previous = editor.processor.layer(layer).shape;
            editor.processor.setPatchControl(layer, int(index), float(slider.getValue()));
            editor.notifyPatchShapeEdit(layer, previous);
            editor.showControlValue(slider.getTitle(), slider);
        };
        slider.onDragStart = [this] { slider.repaint(); };
        slider.onDragEnd = [this] { slider.repaint(); };
    }

    void sync(const PatchControlInfo& info, const PatchShape& shape,
              const PatchControlProfile& profile, bool hasPatch)
    {
        const auto editing = patchControlEditAvailability(profile, index);
        active = hasPatch && editing == ControlAvailability::available;
        slider.getProperties().set("qnd.noritakeLayer",hasPatch ? editor.selectedLayer : -1);
        canonicalIndex = info.canonical >= 0 && size_t(info.canonical) < patchControlCount
            ? info.canonical : int(index);
        const bool linked = active && canonicalIndex != int(index);
        slider.setRange(info.minimum, info.maximum, 0.01);
        slider.setValue(hasPatch ? shape.values[size_t(canonicalIndex)] : info.original, juce::dontSendNotification);
        slider.setEnabled(active && !linked);
        slider.setVisible(!linked);
        linkedValue.setVisible(linked);
        linkedValue.setText(shapeValue(shape.values[size_t(canonicalIndex)]), juce::dontSendNotification);
        juce::String state;
        if (!hasPatch) state = "Load a sound";
        else if (linked) state = "Linked to " + juce::String(canonicalIndex < 3 ? "Volume" : "Filter");
        else {
            switch (editing) {
                case ControlAvailability::available: state = "Amount"; break;
                case ControlAvailability::someTones: state = "Some tones"; break;
                case ControlAvailability::notUsed: state = "Not used"; break;
                case ControlAvailability::notVerified: state = "Unverified"; break;
                case ControlAvailability::notImplemented: state = "Unavailable"; break;
            }
        }
        status.setText(state, juce::dontSendNotification);
        status.setColour(juce::Label::textColourId, active ? secondary : secondary.withAlpha(0.72f));
        const auto tooltip = musicianControlTooltip(index, profile, hasPatch, editing);
        slider.setTooltip(tooltip);
        status.setTooltip(tooltip);
        linkedValue.setTooltip(tooltip);
        slider.setDescription(tooltip);
        status.setDescription(tooltip);
        linkedValue.setDescription(tooltip);
        repaint();
    }
    void refreshMidiTooltip()
    {
        if (active && canonicalIndex == int(index))
            slider.setTooltip(editor.midiTooltip(slider.getTooltip(),
                Processor::midiTargetLayerShape(editor.selectedLayer, int(index))));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(5, 0);
        area.removeFromTop(20);
        status.setBounds(area.removeFromTop(28));
        slider.setBounds(area.removeFromTop(37));
        linkedValue.setBounds(slider.getBounds());
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(background.withAlpha(active ? 1.0f : 0.6f));
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        text(g, patchControlNames[index], getLocalBounds().reduced(5, 0).removeFromTop(22),
             13.0f, active ? gold : secondary, true, juce::Justification::centred);
    }

private:
    Editor& editor;
    size_t index;
    int canonicalIndex = 0;
    bool active = false;
    juce::Slider slider;
    juce::Label status, linkedValue;
};

void Editor::SaveButton::mouseDown(const juce::MouseEvent& event)
{
    menuGesture = event.mods.isPopupMenu();
    if (menuGesture) {
        if (onMenu) onMenu();
    } else {
        juce::TextButton::mouseDown(event);
    }
}

void Editor::SaveButton::mouseUp(const juce::MouseEvent& event)
{
    if (!menuGesture) juce::TextButton::mouseUp(event);
    menuGesture = false;
}

bool Editor::SaveButton::keyPressed(const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::F10Key && key.getModifiers().isShiftDown()) {
        if (onMenu) onMenu();
        return true;
    }
    return juce::TextButton::keyPressed(key);
}

namespace {
juce::String presetFolderLabel(const juce::File& folder, const juce::File& root = presets::userProgramFolder())
{
    return folder == root ? "Programs" : folder.getRelativePathFrom(root).replaceCharacter('\\', '/');
}
}

class Editor::SaveProgramPanel final : public juce::Component {
public:
    explicit SaveProgramPanel(Editor& owner) : editor(owner)
    {
        setComponentID("program.save.panel");
        setTitle("Save as User preset");
        title.setText("Save as User preset", juce::dontSendNotification);
        title.setFont(face(16.f, true));
        title.setColour(juce::Label::textColourId, gold);
        name.setComponentID("program.save.name");
        name.setTitle("Preset name");
        name.setInputRestrictions(128);
        name.setSelectAllWhenFocused(true);
        name.onReturnKey = [this] { saveHere(); };
        name.onEscapeKey = [this] { editor.closeSaveProgramPanel(); };
        name.onTextChange = [this] { setMessage({}); };
        includePlayingNote.setComponentID("program.save.includePlayingNote");
        includePlayingNote.onClick = [this] { updateNoteLayout(); };
        playingNote.setComponentID("program.save.playingNote");
        playingNote.setTitle("Playing note");
        playingNote.setTextToShowWhenEmpty("Write a playing note", secondary);
        playingNote.setInputRestrictions(presets::playingNoteLimit);
        playingNote.setMultiLine(true, true);
        playingNote.setReturnKeyStartsNewLine(false);
        playingNote.onReturnKey = [this] { saveHere(); };
        playingNote.onEscapeKey = [this] { editor.closeSaveProgramPanel(); };
        folderLabel.setText("Folder", juce::dontSendNotification);
        folderLabel.setColour(juce::Label::textColourId, secondary);
        folder.setComponentID("program.save.folder");
        folder.setTitle("Preset folder");
        folder.onChange = [this] { setMessage({}); };
        status.setComponentID("program.save.status");
        status.setColour(juce::Label::textColourId, gold);
        save.setComponentID("program.save.confirm");
        save.onClick = [this] { saveHere(); };
        elsewhere.setComponentID("program.save.elsewhere");
        elsewhere.onClick = [this] { editor.chooseProgramSaveLocation(); };
        cancel.setComponentID("program.save.cancel");
        cancel.onClick = [this] { editor.closeSaveProgramPanel(); };
        for (auto* component : std::array<juce::Component*, 10>{
                 &title, &name, &includePlayingNote, &playingNote, &folderLabel, &folder, &status, &save, &elsewhere, &cancel})
            addAndMakeVisible(*component);
    }

    void open(const juce::String& message, ProgramSaveMode newMode)
    {
        generation = editor.processor.programGeneration();
        setMode(newMode);
        name.setText(editor.processor.programName(), false);
        const auto currentNote = editor.processor.programPlayingNote();
        playingNote.setText(currentNote, false);
        includePlayingNote.setToggleState(mode != ProgramSaveMode::saveAs || currentNote.isNotEmpty(),
                                         juce::dontSendNotification);
        folders = presets::userProgramFolders();
        folder.clear(juce::dontSendNotification);
        for (size_t i = 0; i < folders.size(); ++i)
            folder.addItem(presetFolderLabel(folders[i]), int(i) + 1);
        folder.setSelectedId(1, juce::dontSendNotification);
        setMessage(message);
        setVisible(true);
        toFront(false);
        auto& input = mode == ProgramSaveMode::saveAs ? name : playingNote;
        input.grabKeyboardFocus();
        input.selectAll();
    }

    bool isUpdating() const { return mode == ProgramSaveMode::editNoteUpdate; }

    void offerCopy(const juce::String& message)
    {
        setMode(ProgramSaveMode::editNoteCopy);
        setMessage(message);
    }

    void setMessage(const juce::String& message)
    {
        status.setText(message, juce::dontSendNotification);
        updateNoteLayout();
    }

    juce::String presetName() const { return name.getText().trim(); }
    juce::String presetPlayingNote() const
    {
        return includePlayingNote.getToggleState() ? playingNote.getText() : juce::String{};
    }
    juce::String fileStem() const { return juce::File::createLegalFileName(presetName()).trim(); }
    juce::File selectedFolder() const
    {
        const int index = folder.getSelectedItemIndex();
        return juce::isPositiveAndBelow(index, int(folders.size())) ? folders[size_t(index)] : presets::userProgramFolder();
    }
    bool validName()
    {
        if (presetName().isNotEmpty() && fileStem().isNotEmpty()) return true;
        setMessage("Enter a preset name.");
        return false;
    }

    bool isCurrent() const { return generation == editor.processor.programGeneration(); }
    uint64_t generation = 0;

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 7);
        title.setBounds(area.removeFromTop(23));
        name.setBounds(area.removeFromTop(28));
        area.removeFromTop(6);
        includePlayingNote.setBounds(area.removeFromTop(24));
        if (includePlayingNote.getToggleState())
            playingNote.setBounds(area.removeFromTop(noteFieldHeight));
        area.removeFromTop(6);
        if (!isUpdating()) {
            auto destination = area.removeFromTop(28);
            folderLabel.setBounds(destination.removeFromLeft(51));
            folder.setBounds(destination);
        }
        area.removeFromTop(7);
        auto buttons = area.removeFromBottom(28);
        save.setBounds(buttons.removeFromRight(isUpdating() ? 96 : 62));
        buttons.removeFromRight(5);
        cancel.setBounds(buttons.removeFromRight(65));
        elsewhere.setBounds(buttons.removeFromLeft(114));
        status.setBounds(area);
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(panel);
        g.fillRoundedRectangle(area, 6.f);
        g.setColour(gold.withAlpha(.56f));
        g.drawRoundedRectangle(area, 6.f, 1.f);
    }

private:
    static constexpr int noteFieldHeight = 57;

    void setMode(ProgramSaveMode newMode)
    {
        mode = newMode;
        const auto heading = isUpdating() ? "Edit playing note"
            : mode == ProgramSaveMode::editNoteCopy ? "Save a copy with your note" : "Save as User preset";
        setTitle(heading);
        title.setText(heading, juce::dontSendNotification);
        name.setReadOnly(isUpdating());
        save.setButtonText(isUpdating() ? "Update preset" : "Save");
        folder.setVisible(!isUpdating());
        folderLabel.setVisible(!isUpdating());
    }

    void updateNoteLayout()
    {
        const bool include = includePlayingNote.getToggleState();
        playingNote.setVisible(include);
        const int statusHeight = status.getText().isNotEmpty() ? 22 : 0;
        setSize(getWidth(), 174 - (isUpdating() ? 28 : 0) + (include ? noteFieldHeight : 0) + statusHeight);
    }

    void saveHere()
    {
        if (!isCurrent()) { editor.closeSaveProgramPanel(); return; }
        if (isUpdating()) {
            editor.finishProgramSave(editor.processor.saveCurrentUserPreset(presetPlayingNote(), generation));
            return;
        }
        if (!validName()) return;
        const auto destination = selectedFolder();
        const auto root = presets::userProgramFolder();
        if (!presets::isManagedUserProgramFolder(destination)
            || (destination == root ? root.createDirectory().failed() : !destination.isDirectory())) {
            setMessage("Preset folder is unavailable.");
            return;
        }
        const auto file = destination.getChildFile(fileStem() + ".qndprogram");
        editor.finishProgramSave(editor.processor.saveUserPresetAs(file, presetName(), generation,
                                                                  presetPlayingNote()));
    }

    Editor& editor;
    ProgramSaveMode mode = ProgramSaveMode::saveAs;
    std::vector<juce::File> folders;
    juce::Label title, status, folderLabel;
    juce::TextEditor name, playingNote;
    juce::ToggleButton includePlayingNote {"Save with a custom note"};
    juce::ComboBox folder;
    juce::TextButton save {"Save"}, elsewhere {juce::String::fromUTF8("Save elsewhere\xe2\x80\xa6")}, cancel {"Cancel"};
};

class Editor::PresetBrowser final : public juce::Component, private juce::ListBoxModel {
public:
    explicit PresetBrowser(Editor& owner) : editor(owner)
    {
        setComponentID("program.browser");
        setName("Program presets");
        addAndMakeVisible(libraries);
        addAndMakeVisible(designer);
        addAndMakeVisible(roadside);
        addAndMakeVisible(list);
        addAndMakeVisible(empty);
        addAndMakeVisible(noteCaption);
        addAndMakeVisible(noteName);
        addAndMakeVisible(noteBody);
        addAndMakeVisible(loadButton);
        addAndMakeVisible(editNoteButton);
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
        addChildComponent(deleteButton);
        deleteButton.setComponentID("program.browser.delete");
        deleteButton.setTooltip("Remove the selected Designer preset from the next build.");
        deleteButton.onClick = [this] { confirmDelete(); };
#endif
        for (auto* control : std::array<juce::Component*, 8>{&search, &folder, &newFolder, &openFolder,
                                                            &folderName, &createFolder, &cancelFolder, &count})
            addAndMakeVisible(*control);
        libraries.setComponentID("program.browser.library");
        libraries.setTitle("Preset library");
        libraries.addItem("Built-in",1);
        libraries.addItem("User",2);
        libraries.onChange = [this] {
            chooseBrowsingBank(libraries.getSelectedId() == 2 ? Bank::user : builtInBank);
        };
        designer.setComponentID("program.browser.designer");
        designer.onClick = [this] { chooseBrowsingBank(Bank::designer); };
        roadside.setComponentID("program.browser.roadside");
        roadside.onClick = [this] { chooseBrowsingBank(Bank::roadside); };
        designer.setClickingTogglesState(false);
        roadside.setClickingTogglesState(false);
        search.setComponentID("program.browser.search");
        search.setTitle("Search presets");
        search.setTextToShowWhenEmpty("Search presets", secondary);
        search.onTextChange = [this] { filterChanged(); };
        search.onReturnKey = [this] { load(juce::jmax(0, list.getSelectedRow())); };
        search.onEscapeKey = [this] {
            if (search.getText().isNotEmpty()) { search.setText({}, false); filterChanged(); }
            else close();
        };
        folder.setComponentID("program.browser.folder");
        folder.setTitle("User preset folder");
        folder.onChange = [this] {
            if (synchronizing) return;
            selectedFolder = folderAt(folder.getSelectedId());
            updateFolderTooltips();
            filterChanged();
        };
        newFolder.setComponentID("program.browser.newFolder");
        newFolder.onClick = [this] { setCreatingFolder(!creatingFolder); };
        openFolder.setComponentID("program.browser.openFolder");
        openFolder.onClick = [this] {
            const auto target = folderOnDisk();
            if (presets::isManagedUserProgramFolder(target) && target.isDirectory() && target.startAsProcess()) return;
            editor.setNotice("Could not open the preset folder.");
        };
        folderName.setComponentID("program.browser.folderName");
        folderName.setTitle("New folder name");
        folderName.setTextToShowWhenEmpty("Folder name", secondary);
        folderName.setInputRestrictions(80);
        folderName.onReturnKey = [this] { addFolder(); };
        folderName.onEscapeKey = [this] { setCreatingFolder(false); };
        createFolder.setComponentID("program.browser.createFolder");
        createFolder.onClick = [this] { addFolder(); };
        cancelFolder.onClick = [this] { setCreatingFolder(false); };
        count.setColour(juce::Label::textColourId, secondary);
        count.setJustificationType(juce::Justification::centredRight);
        list.setComponentID("program.browser.entries");
        list.setRowSelectedOnMouseDown(false);
        list.setRowHeight(25);
        list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        list.setOutlineThickness(0);
        list.getViewport()->setScrollBarThickness(8);
        empty.setColour(juce::Label::textColourId, secondary);
        empty.setJustificationType(juce::Justification::centred);
        noteCaption.setComponentID("program.browser.note.caption");
        noteCaption.setText("Playing note", juce::dontSendNotification);
        noteCaption.setFont(face(14.f, true));
        noteCaption.setColour(juce::Label::textColourId, presetPhosphor);
        noteName.setComponentID("program.browser.note.name");
        noteName.setFont(face(23.f, true));
        noteName.setColour(juce::Label::textColourId, cream);
        noteName.setJustificationType(juce::Justification::topLeft);
        noteBody.setComponentID("program.browser.note.body");
        noteBody.setTitle("Playing note");
        noteBody.setMultiLine(true, true);
        noteBody.setReadOnly(true);
        noteBody.setCaretVisible(false);
        noteBody.setIndents(0, 0);
        noteBody.setBorder(juce::BorderSize<int>(0));
        noteBody.setFont(face(16.f));
        noteBody.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        noteBody.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        noteBody.setColour(juce::TextEditor::focusedOutlineColourId, presetPhosphor.withAlpha(.4f));
        loadButton.setComponentID("program.browser.load");
        loadButton.onClick = [this] { load(list.getSelectedRow()); };
        editNoteButton.setComponentID("program.browser.editNote");
        editNoteButton.onClick = [this] { editPlayingNote(); };
        list.setModel(this);
        syncBrowser(false);
        checkpoint();
    }

    ~PresetBrowser() override { list.setModel(nullptr); }

    void toggle()
    {
        if (isVisible()) { close(); return; }
        editor.processor.openPresetBrowser();
        syncBrowser(false);
        setVisible(true);
        resized();
        toFront(false);
        if (isShowing()) {
            if (visibleRows.empty()) search.grabKeyboardFocus();
            else list.grabKeyboardFocus();
        }
    }

    void close()
    {
        if (!isVisible()) return;
        const bool restoreFocus = hasKeyboardFocus(true);
        setVisible(false);
        creatingFolder = false;
        if (restoreFocus) editor.restorePerformanceFocus();
    }

    void step(int direction)
    {
        editor.releaseTypingKeys();
        finishLoad(editor.processor.stepPreset(direction));
    }

    void newProgram()
    {
        editor.closeSaveProgramPanel();
        syncBrowser(false);
        checkpoint();
        close();
    }

    void savedUserProgram()
    {
        if (isVisible()) {
            editor.processor.openPresetBrowser();
            populateFolders();
        }
        syncBrowser(false);
        checkpoint();
    }

    void syncMarker()
    {
        if (generation != editor.processor.programGeneration()) {
            editor.releaseTypingKeys();
            editor.programName.setText(editor.processor.programName(), false);
            newProgram();
            return;
        }
        syncBrowser(true);
        const auto revision = editor.processor.revision.load();
        const auto midi = editor.processor.midiMappingRevision();
        if (observedRevision == revision && observedMidi == midi) return;
        editor.programDirty.setVisible(editor.processor.isProgramDirty());
        observedRevision = revision;
        observedMidi = midi;
    }

    bool showNavigationMidiMenu(const juce::Component* source, juce::Point<int> position)
    {
        using Action = presets::MidiAction;
        const auto within = [source](const juce::Component& component) {
            return source == &component || component.isParentOf(source);
        };
        const bool bank = within(libraries) || within(designer) || within(roadside);
        if (!bank && !within(list)) return false;
        const std::array actions {bank ? Action::browseBank : Action::browsePreset,
                                  bank ? Action::selectBank : Action::loadPreset};
        const std::array<const char*,2> labels {bank ? "Browse banks" : "Browse presets",
                                               bank ? "Select bank" : "Load highlighted preset"};
        juce::PopupMenu menu;
        const auto rowPoint = list.getLocalPoint(nullptr, position);
        const auto rowIndex = viewRow(list.getRowContainingPosition(rowPoint.x, rowPoint.y));
        const auto userFile = !bank && view.bank == Bank::user && rowIndex >= 0
            ? juce::File(view.rows[size_t(rowIndex)].id) : juce::File();
        constexpr int copyBase = 100;
        constexpr int openLocation = 99;
        std::vector<juce::File> destinations;
        if (userFile.existsAsFile()) {
            juce::PopupMenu targets;
            for (const auto& destination : presets::userProgramFolders()) {
                if (destination == userFile.getParentDirectory()) continue;
                targets.addItem(copyBase + int(destinations.size()), presetFolderLabel(destination));
                destinations.push_back(destination);
            }
            if (!destinations.empty()) menu.addSubMenu("Copy to folder", targets);
#if JUCE_WINDOWS
            menu.addItem(openLocation, "Show preset in Explorer");
#else
            menu.addItem(openLocation, "Show preset on disk");
#endif
            menu.addSeparator();
        }
        for (size_t i = 0; i < actions.size(); ++i) {
            juce::PopupMenu binding;
            const auto current = editor.processor.midiBindingForTarget(Processor::midiTargetPresetAction(actions[i]));
            const int offset = int(i) * learnMenuSize;
            if (actions[i] == Action::browseBank || actions[i] == Action::browsePreset)
                addRelativeLearnItems(binding, offset, current);
            else
                binding.addItem(offset + learnDefault, current.cc >= 0
                    ? "Replace MIDI Learn (CC " + juce::String(current.cc) + ")" : "MIDI Learn");
            binding.addItem(offset + learnClear, "Clear MIDI Learn", current.cc >= 0);
            menu.addSubMenu(labels[i], binding);
        }
        juce::Component::SafePointer<PresetBrowser> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({position.x, position.y, 1, 1}),
            [safe, actions, userFile, destinations = std::move(destinations)](int result) {
                if (safe == nullptr || result <= 0) return;
                if (result == openLocation) { userFile.revealToUser(); return; }
                const int index = result - copyBase;
                if (juce::isPositiveAndBelow(index, int(destinations.size()))) {
                    const auto& destination = destinations[size_t(index)];
                    const auto copied = presets::copyUserProgramToFolder(userFile, destination);
                    if (copied.wasOk()) safe->refreshUserFolders();
                    safe->editor.setNotice(copied.wasOk() ? "Copied to " + presetFolderLabel(destination) : copied.getErrorMessage());
                    return;
                }
                const int action = (result - 1) / learnMenuSize;
                if (juce::isPositiveAndBelow(action, int(actions.size())))
                    safe->editor.finishMidiLearnMenu(Processor::midiTargetPresetAction(actions[size_t(action)]),
                                                     (result - 1) % learnMenuSize + 1);
            });
        return true;
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.getKeyCode() == juce::KeyPress::F10Key && key.getModifiers().isShiftDown()
            && list.hasKeyboardFocus(true) && list.getSelectedRow() >= 0) {
            const auto row = list.getRowPosition(list.getSelectedRow(), true);
            return showNavigationMidiMenu(&list, list.localPointToGlobal(row.getCentre()));
        }
        return false;
    }

    void resized() override
    {
        auto local = getLocalBounds().reduced(12);
        auto tools = local.removeFromTop(29);
        libraries.setBounds(tools.removeFromLeft(99));
        tools.removeFromLeft(7);
        search.setBounds(tools);
        local.removeFromTop(7);
        const bool showBuiltIn = view.bank != Bank::user;
        designer.setVisible(showBuiltIn);
        roadside.setVisible(showBuiltIn);
        folder.setVisible(!showBuiltIn);
        newFolder.setVisible(!showBuiltIn);
        openFolder.setVisible(!showBuiltIn);
        const bool editingFolder = !showBuiltIn && creatingFolder;
        folderName.setVisible(editingFolder);
        createFolder.setVisible(editingFolder);
        cancelFolder.setVisible(editingFolder);
        if (showBuiltIn) {
            auto banks = local.removeFromTop(27);
            constexpr int tabGap = 5;
            designer.setBounds(banks.removeFromLeft((banks.getWidth() - tabGap) / 2));
            banks.removeFromLeft(tabGap);
            roadside.setBounds(banks);
        } else {
            auto tools = local.removeFromTop(27);
            openFolder.setBounds(tools.removeFromRight(120));
            tools.removeFromRight(5);
            newFolder.setBounds(tools.removeFromRight(116));
            tools.removeFromRight(5);
            folder.setBounds(tools);
            if (editingFolder) {
                local.removeFromTop(5);
                auto create = local.removeFromTop(27);
                cancelFolder.setBounds(create.removeFromRight(67));
                create.removeFromRight(5);
                createFolder.setBounds(create.removeFromRight(68));
                create.removeFromRight(5);
                folderName.setBounds(create);
            }
        }
        local.removeFromTop(7);
        notesArea = local.removeFromRight(juce::jmin(255, local.getWidth() * 2 / 5));
        local.removeFromRight(10);
        count.setBounds(local.removeFromBottom(19));
        list.setBounds(local);
        empty.setBounds(local);

        auto note = notesArea.reduced(13);
        auto noteHeader = note.removeFromTop(21);
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
        const bool canDelete = view.bank == Bank::designer;
        deleteButton.setVisible(canDelete);
        if (canDelete) {
            deleteButton.setBounds(noteHeader.removeFromRight(60));
            noteHeader.removeFromRight(6);
        }
#endif
        noteCaption.setBounds(noteHeader);
        note.removeFromTop(4);
        noteName.setBounds(note.removeFromTop(noteTitleHeight(note.getWidth())));
        note.removeFromTop(8);
        auto actions = note.removeFromBottom(30);
        constexpr int actionGap = 6;
        editNoteButton.setBounds(actions.removeFromRight((actions.getWidth() - actionGap) / 2));
        actions.removeFromRight(actionGap);
        loadButton.setBounds(actions);
        note.removeFromBottom(12);
        noteBody.setBounds(note.reduced(3, 0));
    }

    void paint(juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(panel);g.fillRoundedRectangle(r,6.f);
        g.setColour(gold.withAlpha(.56f));g.drawRoundedRectangle(r,6.f,1.f);
        const auto notes = notesArea.toFloat().reduced(.5f);
        g.setColour(presetGlass);
        g.fillRoundedRectangle(notes, 4.f);
        g.setColour(presetPhosphor.withAlpha(.23f));
        g.drawRoundedRectangle(notes, 4.f, 1.f);
    }

private:
    using Bank = presets::Bank;

    void checkpoint()
    {
        generation = editor.processor.programGeneration();
        observedRevision = editor.processor.revision.load();
        observedMidi = editor.processor.midiMappingRevision();
        editor.programDirty.setVisible(editor.processor.isProgramDirty());
    }

    void syncBrowser(bool allowMidiReveal)
    {
        auto updated = editor.processor.presetBrowserView(view.revision);
        if (!updated) return;
        const bool reveal = allowMidiReveal && updated->midiBrowseRevision != view.midiBrowseRevision;
        const bool changeBank = updated->bank != view.bank;
        view = std::move(*updated);
        const juce::ScopedValueSetter<bool> applying(synchronizing, true);
        if (view.bank != Bank::user) {
            builtInBank = view.bank;
            creatingFolder = false;
        } else if (changeBank || folders.empty() || !isVisible()) {
            populateFolders();
        }
        libraries.setSelectedId(view.bank == Bank::user ? 2 : 1, juce::dontSendNotification);
        designer.setToggleState(view.bank == Bank::designer, juce::dontSendNotification);
        roadside.setToggleState(view.bank == Bank::roadside, juce::dontSendNotification);
        if (reveal && juce::isPositiveAndBelow(view.highlighted, int(view.rows.size()))
            && !matches(view.rows[size_t(view.highlighted)])) {
            search.setText({}, false);
            selectedFolder = juce::File();
            folder.setSelectedId(1, juce::dontSendNotification);
            updateFolderTooltips();
        }
        updateRows(changeBank);
        if (reveal && !isVisible()) {
            setVisible(true);
            toFront(false);
        }
        resized();
        list.repaint();
    }

    juce::File folderAt(int item) const
    {
        const int index = item - 2;
        return juce::isPositiveAndBelow(index, int(folders.size())) ? folders[size_t(index)] : juce::File();
    }

    int folderItem(const juce::File& file) const
    {
        const auto found = std::find(folders.begin(), folders.end(), file);
        return found == folders.end() ? 1 : int(found - folders.begin()) + 2;
    }

    juce::File folderOnDisk() const
    {
        return selectedFolder == juce::File() ? userRoot : selectedFolder;
    }

    void updateFolderTooltips()
    {
        const auto path = folderOnDisk().getFullPathName();
        newFolder.setTooltip("Create a preset folder inside " + path);
        openFolder.setTooltip("Open this preset folder on disk. " + path);
    }

    void populateFolders()
    {
        folders = presets::userProgramFolders();
        folder.clear(juce::dontSendNotification);
        folder.addItem("All presets", 1);
        for (size_t i = 0; i < folders.size(); ++i)
            folder.addItem(presetFolderLabel(folders[i]), int(i) + 2);
        const auto item = folderItem(selectedFolder);
        folder.setSelectedId(item, juce::dontSendNotification);
        selectedFolder = folderAt(item);
        updateFolderTooltips();
    }

    void refreshUserFolders()
    {
        populateFolders();
        editor.processor.openPresetBrowser();
        editor.processor.selectPresetBank(Bank::user);
        syncBrowser(false);
    }

    void setCreatingFolder(bool enabled)
    {
        creatingFolder = enabled;
        folderName.setText({}, false);
        resized();
        if (isShowing()) {
            if (enabled) folderName.grabKeyboardFocus();
            else newFolder.grabKeyboardFocus();
        }
    }

    void addFolder()
    {
        const auto parent = folderOnDisk();
        const auto name = folderName.getText().trim();
        const auto created = presets::createUserProgramFolder(parent, name);
        if (created.failed()) {
            editor.setNotice(created.getErrorMessage());
            return;
        }
        selectedFolder = parent.getChildFile(name);
        search.setText({}, false);
        setCreatingFolder(false);
        refreshUserFolders();
        editor.setNotice("Created " + presetFolderLabel(selectedFolder));
    }

    bool matches(const presets::BrowserRow& row) const
    {
        if (view.bank == Bank::user && selectedFolder != juce::File()
            && juce::File(row.id).getParentDirectory() != selectedFolder)
            return false;
        const auto query = search.getText().trim();
        return query.isEmpty() || row.name.containsIgnoreCase(query);
    }

    int viewRow(int row) const
    {
        return juce::isPositiveAndBelow(row, int(visibleRows.size())) ? visibleRows[size_t(row)] : -1;
    }

    void updateRows(bool scrollToTop)
    {
        const juce::ScopedValueSetter<bool> applying(synchronizing, true);
        visibleRows.clear();
        for (size_t i = 0; i < view.rows.size(); ++i)
            if (matches(view.rows[i])) visibleRows.push_back(int(i));
        list.updateContent();
        const auto selected = std::find(visibleRows.begin(), visibleRows.end(), view.highlighted);
        if (selected != visibleRows.end()) list.selectRow(int(selected - visibleRows.begin()));
        else {
            list.deselectAllRows();
            if (scrollToTop) list.scrollToEnsureRowIsOnscreen(0);
        }
        const bool filtered = search.getText().trim().isNotEmpty();
        empty.setVisible(visibleRows.empty());
        empty.setText(filtered ? "No matching presets" : view.bank == Bank::user ? "No presets in this folder" : "No available presets",
                      juce::dontSendNotification);
        count.setText(juce::String(int(visibleRows.size())) + (visibleRows.size() == 1 ? " preset" : " presets"),
                      juce::dontSendNotification);
        showPlayingNote(list.getSelectedRow());
        list.repaint();
    }

    void showPlayingNote(int row)
    {
        const int source = viewRow(row);
        const auto* selected = source < 0 ? nullptr : &view.rows[size_t(source)];
        const int titleWidth = noteName.getWidth();
        const int oldHeight = noteTitleHeight(titleWidth);
        noteName.setText(selected == nullptr ? juce::String{} : rowDisplayName(*selected),
                         juce::dontSendNotification);
        const bool hasNote = selected != nullptr && selected->playingNote.isNotEmpty();
        const auto message = hasNote ? selected->playingNote
            : selected == nullptr ? juce::String("Select a preset to see its playing note.")
                                   : juce::String("This patch got no note\n"
                                                  "Sad little afterthought\n"
                                                  "Press something and hold\n"
                                                  "Perhaps it's something you sought");
        if (noteBody.getText() != message) {
            noteBody.setColour(juce::TextEditor::textColourId, hasNote ? cream : secondary);
            noteBody.setText(message, false);
            noteBody.moveCaretToTop(false);
        }
        loadButton.setEnabled(selected != nullptr);
        editNoteButton.setEnabled(selected != nullptr);
        editNoteButton.setButtonText(selected != nullptr && !isActive(*selected) ? "Load & edit note" : "Edit note");
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
        deleteButton.setEnabled(view.bank == Bank::designer && selected != nullptr);
#endif
        if (oldHeight != noteTitleHeight(titleWidth)) resized();
    }

    int noteTitleHeight(int width) const
    {
        if (noteName.getText().isEmpty()) return 0;
        const auto layout = juce::GlyphArrangement::getStringWidth(noteName.getFont(), noteName.getText());
        return layout > width - noteName.getBorderSize().getLeftAndRight() ? 54 : 29;
    }

    void filterChanged()
    {
        updateRows(true);
        if (view.highlighted >= 0 && list.getSelectedRow() < 0) {
            view.highlighted = -1;
            editor.processor.highlightPreset(view.highlighted);
        }
    }

    void chooseBrowsingBank(Bank bank)
    {
        editor.processor.selectPresetBank(bank);
        syncBrowser(false);
    }

    void finishLoad(presets::LoadResult result)
    {
        using Result = presets::LoadResult;
        if (result != Result::loaded) {
            if (result == Result::empty) editor.setNotice("No presets in this bank");
            else if (result == Result::unavailable) editor.setNotice("Check the media library for this preset");
            else editor.setNotice("This preset could not be loaded");
            return;
        }
        newProgram();
        editor.programName.setText(editor.processor.programName(),false);
        editor.refreshState();
        editor.restorePerformanceFocus();
    }

    bool isActive(const presets::BrowserRow& preset) const
    {
        return view.activeBank == view.bank && view.activeId == preset.id;
    }

    void editPlayingNote()
    {
        const int row = list.getSelectedRow();
        const int source = viewRow(row);
        if (source < 0) return;
        const auto mode = view.bank == Bank::user ? ProgramSaveMode::editNoteUpdate : ProgramSaveMode::editNoteCopy;
        if (!isActive(view.rows[size_t(source)]) && !load(row)) return;
        editor.showSaveProgramPanel({}, mode);
    }

#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
    void confirmDelete()
    {
        const int row = list.getSelectedRow();
        const int source = viewRow(row);
        if (view.bank != Bank::designer || source < 0) return;
        const auto& preset = view.rows[size_t(source)];
        editor.releaseTypingKeys();
        const auto safe = juce::Component::SafePointer<PresetBrowser>(this);
        deleteConfirmation = juce::AlertWindow::showScopedAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle("Delete Designer preset?")
            .withMessage("Remove " + preset.name + " from Designer? The next build will omit this preset.")
            .withButton("Delete from Designer").withButton("Cancel").withAssociatedComponent(this),
            [safe, row, id = preset.id, name = preset.name](int choice) {
                if (safe == nullptr || safe->editor.closing || choice != 1) return;
                const auto result = safe->editor.processor.excludeDesignerPreset(id);
                safe->syncBrowser(false);
                if (result.wasOk() && safe->view.bank == Bank::designer && !safe->visibleRows.empty())
                    safe->list.selectRow(juce::jmin(row, int(safe->visibleRows.size()) - 1));
                safe->editor.setNotice(result.wasOk() ? "Removed from Designer / " + name
                                                       : result.getErrorMessage());
            });
    }
#endif

    bool load(int row)
    {
        const int source = viewRow(row);
        if (source < 0) return false;
        editor.releaseTypingKeys();
        const auto result = editor.processor.loadPreset(view.bank, view.rows[size_t(source)].id);
        finishLoad(result);
        return result == presets::LoadResult::loaded;
    }

    int getNumRows() override { return int(visibleRows.size()); }
    void selectedRowsChanged(int row) override
    {
        if (!synchronizing) {
            view.highlighted = viewRow(row);
            showPlayingNote(row);
            editor.processor.highlightPreset(view.highlighted);
        }
    }

    juce::String rowDisplayName(const presets::BrowserRow& preset) const
    {
        if (view.bank == Bank::roadside && preset.name.startsWith("Roadside Bureau "))
            return preset.name.substring(16);
        return preset.name;
    }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        const int source = viewRow(row);
        if (source < 0) return;
        const auto& preset = view.rows[size_t(source)];
        const auto r = juce::Rectangle<float>(0,0,float(width),float(height)).reduced(1.f,1.f);
        const bool active = isActive(preset);
        g.setColour(selected ? gold.withAlpha(.15f) : ink.withAlpha(.55f));
        g.fillRoundedRectangle(r,3.f);
        if (active) {
            g.setColour(gold);g.fillEllipse(8.f,float(height)*.5f-2.f,4.f,4.f);
        }
        g.setColour(cream);g.setFont(face(13.f,active));
        auto labelArea = juce::Rectangle<int>(19, 0, juce::jmax(1, width - 29), height);
        if (view.bank == Bank::user && selectedFolder == juce::File()) {
            const auto folderText = rowFolderLabel(preset);
            g.setColour(secondary);
            g.setFont(face(11.f));
            g.drawFittedText(folderText, labelArea.removeFromRight(labelArea.getWidth() / 3),
                             juce::Justification::centredRight, 1);
            labelArea.removeFromRight(8);
            g.setColour(cream);
            g.setFont(face(13.f, active));
        }
        g.drawFittedText(rowDisplayName(preset), labelArea, juce::Justification::centredLeft, 1);
    }

    juce::String rowFolderLabel(const presets::BrowserRow& preset) const
    {
        const auto parent = juce::File(preset.id).getParentDirectory();
        return parent == userRoot || parent.isAChildOf(userRoot) ? presetFolderLabel(parent, userRoot)
                                                               : parent.getFileName();
    }

    juce::String getNameForRow(int row) override
    {
        const int source = viewRow(row);
        if (source < 0) return {};
        const auto& preset = view.rows[size_t(source)];
        return view.bank == Bank::user && selectedFolder == juce::File()
            ? preset.name + " / " + rowFolderLabel(preset) : preset.name;
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent& event) override
    {
        if (event.mods.isLeftButtonDown() && !event.mods.isPopupMenu()) load(row);
    }

    void returnKeyPressed(int row) override { load(row); }

    Editor& editor;
    juce::ComboBox libraries, folder;
    juce::TextEditor search, folderName, noteBody;
    juce::TextButton designer {"Designer"}, roadside {"Roadside Bureau"};
    juce::TextButton newFolder {"New preset folder"};
#if JUCE_WINDOWS
    juce::TextButton openFolder {"Open in Explorer"};
#else
    juce::TextButton openFolder {"Open on disk"};
#endif
    juce::TextButton createFolder {"Create"}, cancelFolder {"Cancel"};
    juce::TextButton loadButton {"Load preset"};
    juce::TextButton editNoteButton {"Edit note"};
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
    juce::TextButton deleteButton {"Delete"};
    juce::ScopedMessageBox deleteConfirmation;
#endif
    juce::ListBox list {"Presets",nullptr};
    juce::Label empty, count, noteCaption, noteName;
    juce::Rectangle<int> notesArea;
    presets::BrowserView view;
    std::vector<juce::File> folders;
    std::vector<int> visibleRows;
    const juce::File userRoot = presets::userProgramFolder();
    juce::File selectedFolder;
    Bank builtInBank = Bank::designer;
    bool creatingFolder = false;
    std::uint64_t generation = 0, observedMidi = 0;
    unsigned observedRevision = 0;
    bool synchronizing = false;
};

class Editor::SettingsPanel final : public juce::Component {
public:
    explicit SettingsPanel(Editor& owner) : editor(owner)
    {
        setComponentID("product.settings.panel");
        setTitle("Settings");
        for (auto* item : std::array<juce::Component*, 9>{
                 &libraryTitle, &controllerTitle, &mediaFolder, &changeLibrary, &libraryDetails,
                 &originalFiles, &switcher, &modelPreparation, &modelReadiness})
            addAndMakeVisible(*item);
        for (auto* heading : {&libraryTitle, &controllerTitle}) {
            heading->setFont(face(14.f, true));
            heading->setColour(juce::Label::textColourId, gold);
        }
        libraryTitle.setText("Sound library", juce::dontSendNotification);
        controllerTitle.setText("Controller scheme", juce::dontSendNotification);
        switcher.setComponentID("settings.controller");
        switcher.setTitle("Controller scheme");
        for (size_t i = 0; i < profiles.size(); ++i) {
            auto& button = profiles[i];
            button.setComponentID(profileIds[i]);
            button.setRadioGroupId(1);
            button.setColour(juce::TextButton::buttonOnColourId, presetPhosphor.withAlpha(.22f));
            button.setColour(juce::TextButton::textColourOnId, presetPhosphor);
            button.onClick = [this, i] { chooseProfile(i); };
            switcher.addAndMakeVisible(button);
        }
        mediaFolder.onClick = [this] {
            editor.closeSettings();
            const auto active = editor.processor.activeMediaFolder();
            if (!active.isDirectory() || !active.startAsProcess())
                editor.setNotice("Could not open the media folder.");
        };
        changeLibrary.onClick = [this] { editor.closeSettings(); editor.chooseLibraryCache(); };
        libraryDetails.onClick = [this] { editor.closeSettings(); editor.showLibraryDetails(); };
        originalFiles.onClick = [this] { editor.closeSettings(); editor.chooseOriginalMedia(); };
        modelPreparation.setComponentID("settings.automation.prepareModels");
        modelPreparation.setTitle(modelPreparation.getButtonText());
        modelPreparation.setColour(juce::ToggleButton::textColourId, cream);
        modelPreparation.setColour(juce::ToggleButton::tickColourId, gold);
        modelPreparation.setTooltip("Prepare effect model changes and their latency before playback.");
        modelPreparation.setDescription(modelPreparation.getTooltip());
        modelPreparation.onClick = [this] {
            if (editor.processor.canChangeModelAutomationPreparation())
                editor.processor.setModelAutomationPreparationEnabled(modelPreparation.getToggleState());
            syncModelPreparation();
        };
        modelReadiness.setComponentID("settings.automation.readiness");
        modelReadiness.setFont(face(12.f));
        modelReadiness.setColour(juce::Label::textColourId,secondary);
    }

    void refresh()
    {
        const auto& processor = editor.processor;
        mediaFolder.setEnabled(processor.activeMediaFolder().isDirectory());
        const bool busy = processor.libraryWorkInProgress()
            || (editor.libraryPicker && (editor.libraryPicker->search.valid() || editor.libraryPicker->selection.valid()));
        changeLibrary.setEnabled(!busy);
        originalFiles.setEnabled(!busy);
        const bool showOriginals = !processor.generatedMediaMode();
        originalFiles.setVisible(showOriginals);
        const bool hosted = processor.wrapperType != juce::AudioProcessor::wrapperType_Standalone;
        modelPreparation.setVisible(hosted);
        modelReadiness.setVisible(hosted);
        setSize(270, (showOriginals ? 202 : 173) + (hosted ? 54 : 0));
        syncProfile();
        if (hosted) syncModelPreparation();
    }

    void syncProfile()
    {
        const auto selected = activeProfile();
        for (size_t i = 0; i < profiles.size(); ++i)
            profiles[i].setToggleState(i == selected, juce::dontSendNotification);
    }

    void focusCurrentProfile() { profiles[activeProfile()].grabKeyboardFocus(); }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey) {
            editor.closeSettings();
            return true;
        }
        const auto code = key.getKeyCode();
        if (code != juce::KeyPress::leftKey && code != juce::KeyPress::rightKey) return false;
        for (size_t i = 0; i < profiles.size(); ++i) {
            if (!profiles[i].hasKeyboardFocus(false)) continue;
            const auto next = (i + (code == juce::KeyPress::rightKey ? 1u : profiles.size() - 1u)) % profiles.size();
            chooseProfile(next);
            profiles[next].grabKeyboardFocus();
            return true;
        }
        return false;
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(9, 7);
        libraryTitle.setBounds(area.removeFromTop(22));
        for (auto* button : {&mediaFolder, &changeLibrary, &libraryDetails, &originalFiles}) {
            if (!button->isVisible()) continue;
            button->setBounds(area.removeFromTop(25));
            area.removeFromTop(4);
        }
        area.removeFromTop(3);
        controllerTitle.setBounds(area.removeFromTop(21));
        switcher.setBounds(area.removeFromTop(26));
        auto row = switcher.getLocalBounds();
        profiles[0].setBounds(row.removeFromLeft(44));
        for (size_t i = 1; i < profiles.size(); ++i) {
            row.removeFromLeft(3);
            profiles[i].setBounds(row.removeFromLeft(row.getWidth() / int(profiles.size() - i)));
        }
        if (modelPreparation.isVisible()) {
            area.removeFromTop(7);
            modelPreparation.setBounds(area.removeFromTop(25));
            modelReadiness.setBounds(area.removeFromTop(18).withTrimmedLeft(22));
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat().reduced(.5f);
        g.setColour(panel);
        g.fillRoundedRectangle(area, 6.f);
        g.setColour(gold.withAlpha(.56f));
        g.drawRoundedRectangle(area, 6.f, 1.f);
    }

private:
    using Profile = midi::ControllerProfile;
    static constexpr std::array profileIds {"settings.controller.off", "settings.controller.mkii",
                                            "settings.controller.mkiii"};
    size_t activeProfile() const
    {
        const auto& processor = editor.processor;
        if (!processor.midiControllerProfileEnabled()) return 0;
        return processor.midiControllerProfile() == Profile::miniLab3 ? 2u : 1u;
    }

    void chooseProfile(size_t choice)
    {
        auto& processor = editor.processor;
        const auto profile = choice == 0 ? processor.midiControllerProfile()
            : choice == 1 ? Profile::miniLabMkII : Profile::miniLab3;
        processor.setMidiControllerProfile(profile, choice != 0);
        syncProfile();
        editor.setNotice(choice == 0 ? juce::String("Controller scheme off")
                                     : profiles[choice].getButtonText() + " enabled");
    }

    void syncModelPreparation()
    {
        const auto& processor = editor.processor;
        const bool enabled = processor.modelAutomationPreparationEnabled();
        const bool ready = enabled && processor.modelAutomationPreparationReady();
        const bool editable = processor.canChangeModelAutomationPreparation();
        modelPreparation.setToggleState(enabled, juce::dontSendNotification);
        modelPreparation.setEnabled(editable);
        juce::String readiness = ready ? "Ready" : enabled ? "Not ready" : "Off";
        if (!editable) readiness += juce::String::fromUTF8(" \xc2\xb7 Stop playback to change");
        modelReadiness.setText(readiness, juce::dontSendNotification);
        modelPreparation.setDescription(modelPreparation.getTooltip() + " " + readiness + ".");
    }

    Editor& editor;
    juce::Label libraryTitle, controllerTitle, modelReadiness;
    juce::TextButton mediaFolder {"Open media folder"}, changeLibrary {juce::String::fromUTF8("Change library\xe2\x80\xa6")};
    juce::TextButton libraryDetails {"Library details"}, originalFiles {"Choose original sound files"};
    juce::ToggleButton modelPreparation {"Prepare model automation"};
    juce::Component switcher;
    std::array<juce::TextButton, 3> profiles {juce::TextButton{"Off"}, juce::TextButton{"MiniLab MkII"},
                                             juce::TextButton{"MiniLab MkIII"}};
};

Editor::Editor(Processor& p)
    : AudioProcessorEditor(p), processor(p), patchBrowser(p.patches()), theme(std::make_unique<RackLookAndFeel>()),
      browserModel(std::make_unique<BrowserModel>(*this)), browser("Patches", nullptr),
      compatibilityButton(std::make_unique<CompatibilityButton>()),
      pitchWheel(std::make_unique<PerformanceWheel>(true)), modWheel(std::make_unique<PerformanceWheel>(false)),
      sustainPedal(std::make_unique<PerformancePedal>(p, 64)), sostenutoPedal(std::make_unique<PerformancePedal>(p, 66)),
      keyboard(std::make_unique<InstrumentKeyboard>(p)), outputMeter(std::make_unique<OutputConsoleMeter>()),
#if QND_ENABLE_MASTER_SEAL_ARTWORK
      masterOrnament(std::make_unique<MasterOrnament>()),
#endif
      tooltips(this, 650)
{
    selectedLayer = processor.midiSelectedLayer();
    setLookAndFeel(theme.get());
    setOpaque(true);
    setComponentID("designer.editor");
    setWantsKeyboardFocus(true);
    addMouseListener(this, true);
    presetBrowser = std::make_unique<PresetBrowser>(*this);
    saveProgramPanel = std::make_unique<SaveProgramPanel>(*this);
    settingsPanel = std::make_unique<SettingsPanel>(*this);
    browser.setModel(browserModel.get());
    for (auto* component : std::initializer_list<juce::Component*> {
            &browser, &search, &programName, &resultCount, &selectedName, &notice,
            &aboutWordmark, &newButton, &saveButton, &loadButton, &settingsButton,
            &previousProgramButton, &nextProgramButton, &presetsButton, compatibilityButton.get(),
            &panicButton, &debugButton, &masterGain, pitchWheel.get(), modWheel.get(), keyboard.get(),
            sustainPedal.get(), sostenutoPedal.get(), &limiterControl, &limiterLower, &limiterRaise, &limiterReset,
            outputMeter.get(),
#if QND_ENABLE_MASTER_SEAL_ARTWORK
            masterOrnament.get(),
#endif
            &outputLevel, &outputReduction, &versionBadge, &layerHeading, &shapeOriginal, &shapeDetails, &browserDetails,
            &masterPanelFrame, &performancePanelFrame, &masterRailFrame, &masterCorners})
        addAndMakeVisible(*component);
    addChildComponent(programDirty);
    addChildComponent(presetBrowser.get());
    addChildComponent(saveProgramPanel.get());
    addChildComponent(settingsPanel.get());

    outputMeter->toBack();
    masterRailFrame.setComponentID("master.rail");masterRailFrame.setName("Master output rail");
    masterRailFrame.setInterceptsMouseClicks(false,false);
    masterCorners.setInterceptsMouseClicks(false, false);
    masterCorners.setAccessible(false);

    masterPanelFrame.setComponentID("master.panel");
    masterPanelFrame.setName("Master section");
    masterPanelFrame.setInterceptsMouseClicks(false, false);
    performancePanelFrame.setComponentID("performance.panel");
    performancePanelFrame.setName("Performance section");
    performancePanelFrame.setInterceptsMouseClicks(false, false);

    browser.setComponentID("browser.results");
    browser.setExplicitFocusOrder(4);
    browser.setRowHeight(44);
    browser.setMultipleSelectionEnabled(false);
    browser.setOutlineThickness(0);
    browser.getViewport()->setScrollBarThickness(8);
    search.setComponentID("browser.search");
    search.setExplicitFocusOrder(1);
    search.setFont(face(14.0f));
    search.setTextToShowWhenEmpty("Search patches...", secondary);
    search.setIndents(10, 8);
    const auto searchBorder = search.getBorder();
    search.setBorder({searchBorder.getTop(), searchBorder.getLeft(), searchBorder.getBottom(),
                      toneSearchClearWidth + 5});
    search.setTooltip("Find sounds by name, family, bank or program address.");
    search.onTextChange = [this] { updateResults(); };
    clearToneSearch.setComponentID("browser.search.clear");
    clearToneSearch.setTitle("Clear search text");
    clearToneSearch.setTooltip("Clear the search text.");
    clearToneSearch.setWantsKeyboardFocus(false);
    clearToneSearch.setMouseClickGrabsKeyboardFocus(false);
    clearToneSearch.onClick = [this] {
        search.setText({}, false);
        updateResults();
        if (search.isShowing()) search.grabKeyboardFocus();
    };
    search.addChildComponent(clearToneSearch);
    const char* filterIds[] {"browser.source", "browser.family"};
    for (size_t i = 0; i < filters.size(); ++i) {
        addAndMakeVisible(filters[i]);
        filters[i].setComponentID(filterIds[i]);
        filters[i].setExplicitFocusOrder(int(i) + 2);
        filters[i].onChange = [this, i] { if (!refreshing) rebuildFilters(int(i)); };
    }
    filters[0].setDescription("Choose an instrument bank.");
    filters[0].setTooltip(filters[0].getDescription());
    filters[1].setDescription("Choose an instrument family.");
    filters[1].setTooltip(filters[1].getDescription());
    compatibilityButton->setExplicitFocusOrder(5);
    compatibilityButton->onClick = [this] {
        updateCompatibilityButton();
        updateResults();
    };
    updateCompatibilityButton();
    programName.setComponentID("program.name");
    programName.setTitle("Program name");
    programName.setFont(face(19.0f, true));
    programName.setJustification(juce::Justification::centred);
    constexpr int nameInset = presetArrowInset + presetArrowWidth + presetDirtyWidth + 2;
    programName.setBorder({1, nameInset, 1, nameInset});
    programName.setIndents(0, 0);
    programName.setColour(juce::TextEditor::backgroundColourId, presetGlass);
    programName.setColour(juce::TextEditor::outlineColourId, presetPhosphor.withAlpha(.3f));
    programName.setColour(juce::TextEditor::focusedOutlineColourId, presetPhosphor.withAlpha(.75f));
    versionBadge.setComponentID("product.version");
    versionBadge.setFont(designFont(13.0f, FontFace::pixel));
    versionBadge.setText("QnD " QND_VERSION_LABEL, juce::dontSendNotification);
    versionBadge.setColour(juce::Label::textColourId, gold);
    versionBadge.setJustificationType(juce::Justification::centred);
    versionBadge.setTooltip("ROMnézia Designer " + versionBadge.getText());
    layerHeading.setComponentID("program.layers");
    layerHeading.setText("Program layers", juce::dontSendNotification);
    layerHeading.setFont(designFont(18.0f, FontFace::heading));
    layerHeading.setColour(juce::Label::textColourId, cream);
    layerHeading.setBorderSize(juce::BorderSize<int>(0));
    outputLevel.setComponentID("output.level");
    outputLevel.setName("Output sample peak");
    outputLevel.setTitle(outputLevel.getName());
    outputLevel.setFont(face(11.0f));
    outputLevel.setText("PK -- dBFS", juce::dontSendNotification);
    outputLevel.setColour(juce::Label::textColourId, cream);
    outputLevel.setBorderSize(juce::BorderSize<int>(0));
    outputLevel.setDescription("Highest recent output peak. Click the meter to clear it.");
    outputLevel.setTooltip(outputLevel.getDescription());
    outputLevel.setInterceptsMouseClicks(false, false);
    outputReduction.setComponentID("output.reduction");
    outputReduction.setName("Live output protection gain reduction");
    outputReduction.setTitle(outputReduction.getName());
    outputReduction.setFont(face(11.0f, true));
    outputReduction.setText("GR 0.0 dB", juce::dontSendNotification);
    outputReduction.setColour(juce::Label::textColourId, cream);
    outputReduction.setBorderSize(juce::BorderSize<int>(0));
    outputReduction.setJustificationType(juce::Justification::centredLeft);
    outputReduction.setDescription("Shows the limiter's gain reduction.");
    outputReduction.setTooltip(outputReduction.getDescription());
    outputReduction.setInterceptsMouseClicks(false, false);
    outputMeter->onReset=[this]{
        processor.takeConsoleLevels();processor.takeOutputPeak();
        outputLevel.setText("PK -- dBFS",juce::dontSendNotification);
    };
    programName.onTextChange = [this] {
        if (!refreshing) {
            processor.setProgramName(programName.getText());
            presetBrowser->syncMarker();
        }
    };
    programDirty.setComponentID("program.unsaved");
    programDirty.setTitle("Unsaved changes");
    programDirty.setText("*",juce::dontSendNotification);
    programDirty.setColour(juce::Label::textColourId,presetPhosphor);
    programDirty.setJustificationType(juce::Justification::centred);
    programDirty.setInterceptsMouseClicks(false,false);
    const auto headerAction = [](juce::TextButton& button, const char* id, const juce::String& name) {
        button.setComponentID(id);
        button.setName(name);
        button.setTitle(name);
        button.setTooltip(name);
    };
    headerAction(newButton, "program.new", "New program");
    headerAction(saveButton, "program.save", "Save program");
    saveButton.setTooltip("Save program\nRight-click or Shift+F10 for Save As");
    saveButton.setMouseClickGrabsKeyboardFocus(false);
    saveButton.onMenu = [this] { showSaveProgramMenu(); };
    headerAction(loadButton, "program.load", "Load program");
    headerAction(aboutWordmark, "product.about", juce::String::fromUTF8("About ROMn\xc3\xa9zia"));
    aboutWordmark.setWantsKeyboardFocus(true);
    aboutWordmark.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    headerAction(settingsButton, "product.settings", "Settings");
    previousProgramButton.setComponentID("program.previous");
    previousProgramButton.setTitle("Previous preset");
    previousProgramButton.setTooltip("Previous preset in the current bank");
    nextProgramButton.setComponentID("program.next");
    nextProgramButton.setTitle("Next preset");
    nextProgramButton.setTooltip("Next preset in the current bank");
    presetsButton.setComponentID("program.presets");
    presetsButton.setTitle("Browse presets");
    presetsButton.setTooltip("Browse presets\nRight-click a bank or preset list for MIDI Learn");
    panicButton.setComponentID("performance.panic");
    newButton.onClick = [this] {
        processor.newProgram();
        presetBrowser->newProgram();
        refreshState();
        setNotice("New program ready");
    };
    saveButton.onClick = [this] { saveProgram(); };
    loadButton.onClick = [this] { chooseProgram(); };
    previousProgramButton.onClick = [this] { presetBrowser->step(-1); };
    nextProgramButton.onClick = [this] { presetBrowser->step(1); };
    presetsButton.onClick = [this] { presetBrowser->toggle(); };
    settingsButton.onClick = [this] { showSettings(); };
    panicButton.setName("MIDI Panic");
    panicButton.setTitle("MIDI Panic");
    panicButton.setDescription("Stop all notes and reset pitch, modulation and held MIDI controllers.");
    panicButton.onClick = [this] {
        releaseTypingKeys();
        keyboard->focusLost(juce::Component::focusChangedDirectly);
        pitchWheel->endGesture();
        processor.panicFromUI();
        pitchWheel->sync(processor.pitchWheel());
        modWheel->sync(processor.modWheel());
        keyboard->refreshExternalNotes();
        setNotice("MIDI Panic / notes and controllers reset");
    };
    panicButton.setTooltip("MIDI Panic / stop all notes and reset held controllers");
    aboutWordmark.onClick = [this] { showAbout(aboutWordmark); };
#if QND_ENABLE_MASTER_SEAL_ARTWORK
    masterOrnament->onClick = [this] { showAbout(*masterOrnament); };
#endif
    debugButton.setComponentID("product.debug");debugButton.setName("Save debug state");debugButton.setTitle(debugButton.getName());
    debugButton.setDescription("Open the problem report form (Ctrl+Shift+D).");
    debugButton.setTooltip(debugButton.getDescription());
    debugButton.onClick=[this]{showDebugReport();};
    resultCount.setComponentID("browser.count");
    selectedName.setComponentID("layer.selected.name");
    notice.setComponentID("program.status");
    if (processor.generatedMediaRecovery())
        notice.setText(libraryRecoveryNotice, juce::dontSendNotification);
    versionBadge.setInterceptsMouseClicks(false, false);
    for (auto* label : {&resultCount, &selectedName, &notice, &layerHeading})
        label->setInterceptsMouseClicks(false, false);
    notice.setJustificationType(juce::Justification::centredLeft);
    notice.setBorderSize(juce::BorderSize<int>(0,8,0,8));
    notice.setMinimumHorizontalScale(0.8f);

    for (int i = 0; i < Processor::layerCount; ++i) {
        rows[size_t(i)] = std::make_unique<LayerRow>(*this, i);
        addAndMakeVisible(*rows[size_t(i)]);
        // Row sliders were constructed before inheriting the editor's theme.
        rows[size_t(i)]->sendLookAndFeelChange();
    }
    shapeDetails.setComponentID("layer.selected.shape.details");
    shapeDetails.setDescription("Open layer and output Details.");
    shapeDetails.setTooltip(shapeDetails.getDescription());
    shapeDetails.onClick = [this] { showDetails(false); };
    browserDetails.setComponentID("browser.details");
    browserDetails.setTooltip("View the selected library sound's details");
    browserDetails.setExplicitFocusOrder(6);
    browserDetails.onClick = [this] { showDetails(true); };
    shapeOriginal.setComponentID("layer.selected.shape.original");
    shapeOriginal.setButtonText({});shapeOriginal.setName("Reset envelopes to Original");
    shapeOriginal.setTitle("Reset envelopes to Original");
    shapeOriginal.setTooltip("Restore this layer's original TVA and TVF settings. Effects remain as set.");
    shapeOriginal.setDescription(shapeOriginal.getTooltip());
    shapeOriginal.onClick = [this] {
        const auto layer = selectedLayer;
        const auto previous = processor.layer(layer).shape;
        processor.resetPatchControls(layer);
        notifyPatchShapeEdit(layer, previous);
        refreshState();
        restorePerformanceFocus();
    };
    for (size_t i = 0; i < shapeControls.size(); ++i) {
        shapeControls[i] = std::make_unique<ShapeControl>(*this, i);
        addAndMakeVisible(*shapeControls[i]);
    }
    for (int i = 0; i < layerRackFamilyCount; ++i) {
        auto& control = layerEffects[size_t(i)];
        addAndMakeVisible(control);
        control.getProperties().set("qnd.rackAmount",true);
        configureSlider(control, "layer.selected.effect." + juce::String(i + 1), 0, 100, 1, "%");
        control.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        control.setVelocityModeParameters(.1,1,0,true,juce::ModifierKeys::shiftModifier);
        control.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 40, 18);
        control.setDoubleClickReturnValue(true, 0);
        control.setName(juce::String(effectNames[i]) + (i == 4 ? " Mix" : " Amount"));
        control.onValueChange = [this, i] {
            if (refreshing) return;
            auto& amount = layerEffects[size_t(i)];
            const auto layer = selectedLayer;
            const auto previous = processor.layer(layer);
            processor.setLayerEffect(layer, i, float(amount.getValue() * 0.01));
            notifyLayerRackEdit(layer, i, previous);
            layerEffectCards[size_t(i)]->sync(processor.layer(layer));
            showControlValue(juce::String(effectNames[i]) + (i == 4 ? " Mix" : " Amount"), amount);
        };
        layerEffectDetails[size_t(i)]=std::make_unique<EffectDetailsButton>();
        auto& edit=*layerEffectDetails[size_t(i)];
        edit.setComponentID("layer.selected.effect."+juce::String(i+1)+".details");
        edit.setName(juce::String(effectNames[i])+" effect Details");
        edit.setTooltip("Open "+juce::String(effectNames[i])+" Details for this layer");
        edit.onClick=[this,i]{showLayerEffectDetails(i);};addAndMakeVisible(edit);
        layerEffectCards[size_t(i)]=std::make_unique<LayerEffectCard>(*this,i);
        addAndMakeVisible(*layerEffectCards[size_t(i)]);
    }
    for(int i=0;i<Processor::effectCount;++i){
        masterSlots[size_t(i)] = std::make_unique<MasterSlot>(*this, i);
        addAndMakeVisible(*masterSlots[size_t(i)]);
    }
    configureSlider(masterGain, "master.gain", Processor::masterGainMinimumDb,
                    Processor::masterGainMaximumDb, 0.1);
    masterGain.getProperties().set("qnd.masterSaddle",true);
    masterGain.setSliderStyle(juce::Slider::LinearVertical);
    masterGain.setTextBoxStyle(juce::Slider::TextBoxBelow,false,100,24);
    masterGain.setName("Master output gain");masterGain.setWantsKeyboardFocus(true);
    masterGain.setDoubleClickReturnValue(true, Processor::masterGainDefaultDb);
    masterGain.textFromValueFunction=[](double value) {
        if(value<=Processor::masterGainMinimumDb) return juce::String::fromUTF8("-\xe2\x88\x9e");
        if(value<-99.) return juce::String("LO");
        return juce::String(value,1)+" dB";
    };
    masterGain.valueFromTextFunction = [this](const juce::String& value) {
        const auto input=value.trim();
        if(input.equalsIgnoreCase("-inf") || input==juce::String::fromUTF8("-\xe2\x88\x9e")
           || input==juce::String::fromUTF8("\xe2\x88\x92\xe2\x88\x9e")) return double(Processor::masterGainMinimumDb);
        if(const auto parsed=study76::parseNumber(input)) {
            const auto current=masterGain.getValue();
            if(current>0. && std::abs(*parsed-current)<.05) return current; // Leaving an existing boost alone preserves it.
            return std::min(0.0,*parsed);
        }
        return masterGain.getValue();
    };
    masterGain.onValueChange = [this] {
        if (refreshing) return;
        processor.setMasterGain(float(masterGain.getValue()));
        notifyHostEdit(masterGain);
        showControlValue("Volume", masterGain);
    };
    masterGain.onGestureEnd = [this] { restorePerformanceFocus(); };
    configureSlider(limiterControl,"output.limiter",-1,22,.1,{});limiterControl.setName("Output limiter threshold");
    limiterControl.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);limiterControl.setTextBoxStyle(juce::Slider::TextBoxBelow,false,80,28);
    limiterControl.setMouseDragSensitivity(220);limiterControl.setRotaryParameters(juce::MathConstants<float>::twoPi-2.6f,juce::MathConstants<float>::twoPi+2.18f,true);
    limiterControl.getProperties().set("qnd.limiterDetent",true);limiterControl.setDoubleClickReturnValue(true,0);
    limiterControl.textFromValueFunction=[](double value){return value<0.?juce::String("Off"):juce::String(-2.-value,1)+" dBFS";};
    limiterControl.valueFromTextFunction=[this](const juce::String& value) {
        const auto input = value.trim();
        if (input.equalsIgnoreCase("off") || input.equalsIgnoreCase("bypass")) return -1.0;
        if (const auto threshold = study76::parseNumber(input)) return juce::jlimit(0.,22.,-2.-*threshold);
        return limiterControl.getValue();
    };
    limiterControl.updateText();
    limiterControl.setDescription("Compensating limiter threshold, -2 to -24 dBFS, with an Off detent. Double-click restores -2 dBFS.");
    limiterControl.onValueChange = [this] {
        if (refreshing) return;
        const auto value = limiterControl.getValue();
        const auto previousThreshold = processor.outputLimiterThresholdDb();
        const auto previousEnabled = processor.outputLimiterEnabled();
        if (value < 0. && value != -1.) limiterControl.setValue(-1., juce::dontSendNotification);
        if (value >= 0.) processor.setOutputLimiterThresholdDb(float(-2. - value));
        processor.setOutputLimiterEnabled(value >= 0.);
        if (processor.outputLimiterThresholdDb() != previousThreshold) notifyHostEdit(limiterControl);
        if (processor.outputLimiterEnabled() != previousEnabled) notifyHostEdit(Processor::hostTargetLimiterEnabled);
        showControlValue("LIM", limiterControl);
    };
    limiterControl.onDragStart=[this]{limiterControl.getProperties().set("qnd.limiterDragging",true);};
    limiterControl.onDragEnd=[this]{limiterControl.getProperties().set("qnd.limiterDragging",false);refreshState();restorePerformanceFocus();};
    limiterLower.setComponentID("output.limiter.lower");
    limiterLower.setName("Lower limiter threshold");
    limiterLower.setTooltip("Lower limiter threshold by 0.1 dB");
    limiterLower.onClick = [this] { limiterControl.stepStudy76(-1); restorePerformanceFocus(); };
    limiterRaise.setComponentID("output.limiter.raise");
    limiterRaise.setName("Raise limiter threshold");
    limiterRaise.setTooltip("Raise limiter threshold by 0.1 dB");
    limiterRaise.onClick = [this] { limiterControl.stepStudy76(1); restorePerformanceFocus(); };
    limiterReset.setComponentID("output.limiter.reset");
    limiterReset.setName("Limiter threshold reset");
    limiterReset.setTooltip("Double-click to restore -2 dBFS");
    limiterReset.onClick = [this] { limiterControl.setStudy76Index(220); restorePerformanceFocus(); };
    addAndMakeVisible(ampControl);
    configureSlider(ampControl,"output.amp",0,Processor::masterAmpMaximumDb,.1," dB");
    ampControl.setSliderStyle(juce::Slider::LinearHorizontal);
    ampControl.setTextBoxStyle(juce::Slider::TextBoxBelow,false,80,28);
    ampControl.setName("Master AMP");
    ampControl.valueFromTextFunction=[this](const juce::String& value) {
        return study76::parseNumber(value).value_or(ampControl.getValue());
    };
    ampControl.onValueChange = [this] {
        if (refreshing) return;
        processor.setMasterAmp(float(ampControl.getValue()));
        notifyHostEdit(ampControl);
        showControlValue("AMP", ampControl);
    };
    ampControl.getProperties().set("qnd.study76",true);
    ampLower.setComponentID("output.amp.lower");
    ampLower.setTooltip("Lower AMP by 0.1 dB");
    ampLower.onClick=[this]{ampControl.stepStudy76(-1);restorePerformanceFocus();};
    ampRaise.setComponentID("output.amp.raise");
    ampRaise.setTooltip("Raise AMP by 0.1 dB");
    ampRaise.onClick=[this]{ampControl.stepStudy76(1);restorePerformanceFocus();};
    ampReset.setComponentID("output.amp.reset");
    ampReset.setName("Reset AMP");
    ampReset.setTooltip("Double-click to restore +24 dB");
    ampReset.onClick=[this]{ampControl.setStudy76Index(240);restorePerformanceFocus();};
    for(auto* button:{&ampLower,&ampRaise,static_cast<juce::TextButton*>(&ampReset)})addAndMakeVisible(button);
    for (auto* button : {&limiterLower, &limiterRaise, static_cast<juce::TextButton*>(&limiterReset),
                         &ampLower, &ampRaise, static_cast<juce::TextButton*>(&ampReset)}) {
        button->getProperties().set("qnd.study76", true);
        button->setMouseClickGrabsKeyboardFocus(false);
    }
    pitchWheel->onValueChange = [this] {
        processor.setPitchWheel(juce::roundToInt(pitchWheel->getValue()));
        notifyHostEdit(Processor::hostTargetPitchBend);
    };
    modWheel->onValueChange = [this] {
        processor.setModWheel(juce::roundToInt(modWheel->getValue()));
        notifyHostEdit(Processor::hostTargetModWheel);
    };
    pitchWheel->onGestureStart = [this] { beginHostGesture(*pitchWheel, Processor::hostTargetPitchBend); };
    modWheel->onGestureStart = [this] { beginHostGesture(*modWheel, Processor::hostTargetModWheel); };
    pitchWheel->onGestureEnd = [this] { endHostGestures(pitchWheel.get()); };
    modWheel->onGestureEnd = [this] { endHostGestures(modWheel.get()); };
    pitchWheel->sync(processor.pitchWheel());
    modWheel->sync(processor.modWheel());
    keyboard->refreshExternalNotes();
    rebuildFilters(-1);
    refreshState();
    layoutReady = true;
    setResizable(true, true);
    setResizeLimits(1180, 900, 1900, 1300);
    setSize(1340, 940);
    processor.takeOutputPeak();
    processor.takeLimitingPeakDb();
    processor.takeConsoleLevels();
    meterUpdateTime=juce::Time::getMillisecondCounterHiRes();
    startTimerHz(30);
}

Editor::~Editor()
{
    closing = true;
    stopTimer();
    releaseTypingKeys();
    sustainPedal->cancelMomentary();
    sostenutoPedal->cancelMomentary();
    processor.releasePerformancePedals();
    removeMouseListener(this);
    keyboard->focusLost(juce::Component::focusChangedDirectly);
    pitchWheel->endGesture();
    modWheel->endGesture();
    endHostGestures();
    chooser.reset();
    saveProgramPanel.reset();
    libraryPicker.reset();
    debugPanel.reset();
    aboutPanel.reset();
    detailsPanel.reset();
    shimmerPanel.reset();
    browser.setModel(nullptr);
    setLookAndFeel(nullptr);
}

void Editor::configureSlider(juce::Slider& control, const juce::String& id,
                             double min, double max, double step, const juce::String& suffix)
{
    control.setComponentID(id);
    control.setSliderStyle(juce::Slider::LinearHorizontal);
    control.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 19);
    control.setRange(min, max, step);
    control.setTextValueSuffix(suffix);
    control.setScrollWheelEnabled(false);
    control.addListener(this);
}

void Editor::sliderDragStarted(juce::Slider* slider)
{
    if (slider != nullptr) beginHostGesture(*slider, midiTargetFor(slider));
}

void Editor::sliderDragEnded(juce::Slider* slider)
{
    if (slider != nullptr) endHostGestures(slider);
}

void Editor::beginHostGesture(juce::Component& control, int target)
{
    if (target < 0 || closing) return;
    if (std::any_of(hostGestures.begin(), hostGestures.end(), [target](const auto& gesture) {
            return gesture.target == target;
        })) return;
    hostGestures.push_back({&control, target});
    processor.beginHostParameterGesture(target);
}

void Editor::endHostGestures(juce::Component* within)
{
    for (size_t i = hostGestures.size(); i > 0; --i) {
        const auto at = hostGestures.begin() + (i - 1);
        auto* control = at->control.getComponent();
        if (within != nullptr && control != nullptr && control != within && !within->isParentOf(control)) continue;
        const auto target = at->target;
        hostGestures.erase(at);
        processor.endHostParameterGesture(target);
    }
}

void Editor::notifyHostEdit(int target)
{
    if (target < 0) return;
    const auto active = std::any_of(hostGestures.begin(), hostGestures.end(), [target](const auto& gesture) {
        return gesture.target == target;
    });
    if (active) processor.notifyHostParameterChanged(target);
    else processor.notifyHostParameterEdit(target);
}

void Editor::notifyLayerRackEdit(int layer, int family, const Processor::LayerView& previous)
{
    const auto next = processor.layer(layer);
    const auto amount = [family](const Processor::LayerView& state) {
        return family == 5 ? state.octaverAmount : family == 4 ? state.tapeWarbleAmount : state.effects[size_t(family)];
    };
    const auto offset = layerRackOffsets[size_t(family)];
    for (int control = offset; control < offset + layerRackCounts[size_t(family)]; ++control)
        if (previous.rack.values[size_t(control)] != next.rack.values[size_t(control)])
            notifyHostEdit(layerRackTarget(layer, control));
    if (amount(previous) != amount(next)) notifyHostEdit(layerAmountTarget(layer, family));
}

void Editor::notifyPatchShapeEdit(int layer, const PatchShape& previous)
{
    const auto next = processor.layer(layer).shape;
    for (size_t control = 0; control < patchControlCount; ++control)
        if (previous.values[control] != next.values[control])
            notifyHostEdit(Processor::midiTargetLayerShape(layer, int(control)));
}

void Editor::notifyDrenchedEdit(int slot, const std::array<float, shimmerControlCount>& previous)
{
    const auto next = processor.masterShimmerControls(slot);
    for (int control = 0; control < shimmerControlCount; ++control)
        if (previous[size_t(control)] != next[size_t(control)])
            notifyHostEdit(Processor::midiTargetShimmer(slot, control));
}

int Editor::midiTargetFor(const juce::Component* component) const noexcept
{
    for (auto* current = component; current != nullptr && current != this; current = current->getParentComponent()) {
        const auto id = current->getComponentID();
        if (id == "program.previous") return Processor::midiTargetPresetAction(presets::MidiAction::previous);
        if (id == "program.next") return Processor::midiTargetPresetAction(presets::MidiAction::next);
        if(id=="output.limiter"||id.startsWith("output.limiter."))return Processor::midiTargetLimiter();
        if(id=="output.amp"||id.startsWith("output.amp."))return Processor::midiTargetMasterAmp();
        if(id.startsWith("layer.selected.effect.")&&id.endsWith(".details"))return -1;
        if(id.startsWith("layer.selected.effect.")&&id.endsWith(".bypass")){
            const int family=id.substring(22).getIntValue()-1;
            return juce::isPositiveAndBelow(family,layerRackFamilyCount)?layerRackTarget(selectedLayer,layerRackOffsets[size_t(family)]+1):-1;
        }
        if (id == "layer.selected.gain") return Processor::midiTargetLayerGain(selectedLayer);
        if (id == "layer.selected.pan") return Processor::midiTargetLayerPan(selectedLayer);
        if (id == "layer.selected.transpose") return Processor::midiTargetLayerTranspose(selectedLayer);
        if (id == "layer.selected.velocityCurve") return Processor::midiTargetLayerVelocity(selectedLayer);
        if(id.startsWith("layer.")&&!id.startsWith("layer.selected.")){
            const int layer=id.substring(6).upToFirstOccurrenceOf(".",false,false).getIntValue()-1;
            if(juce::isPositiveAndBelow(layer,Processor::layerCount)){
                if(id.endsWith(".gain"))return Processor::midiTargetLayerGain(layer);
                if(id.endsWith(".pan"))return Processor::midiTargetLayerPan(layer);
                if(id.endsWith(".transpose"))return Processor::midiTargetLayerTranspose(layer);
                if(id.endsWith(".velocityCurve"))return Processor::midiTargetLayerVelocity(layer);
            }
        }
        if (id == "master.gain") return Processor::midiTargetMasterGain();
        if (id.startsWith("layer.selected.effect.")&&!id.endsWith(".details")) {
            const int effect = id.substring(22).getIntValue() - 1;
            if (effect >= 0 && effect < layerRackFamilyCount) return layerAmountTarget(selectedLayer,effect);
        }
        if (id.startsWith("layer.selected.shape.")) {
            const auto prefix = juce::String("layer.selected.shape.");
            for (size_t i = 0; i < patchControlCount; ++i) {
                const auto control = prefix + patchControlIds[i];
                if (id == control || id == control + ".cell")
                    return Processor::midiTargetLayerShape(selectedLayer, int(i));
            }
        }
        if(shimmerPanel&&shimmerPanel->isVisible()&&id.startsWith("master.shimmer.")){
            for(int c=0;c<shimmerControlCount;++c)
                if(id=="master.shimmer."+juce::String(shimmerControlIds[size_t(c)]))return shimmerPanel->midiTarget(c);
        }
        if((id=="effects.details.model"||id=="effects.details.model.rotary")&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->modelMidiTarget();
        if(id=="master.shimmer.character.rotary"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->midiTarget(shimmerCharacter);
        if(id=="effects.details.bypass"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->bypassMidiTarget();
        if(id=="effects.details.canvas.return"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->canvasReturnMidiTarget();
        if(id=="effects.details.psx.return"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->psxReturnMidiTarget();
        if(id=="effects.details.lush.return"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->lushReturnMidiTarget();
        if(id=="effects.details.originalChorus.return"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->originalChorusReturnMidiTarget();
        if(id=="effects.details.reverb.amount"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->reverbAmountMidiTarget();
        if(id=="effects.details.drive.stage"&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->preparedMidiTarget("effects.details.layer.drive.drive.enabled");
        if(id.startsWith("effects.details.fet.ratio.")&&shimmerPanel&&shimmerPanel->isVisible())return shimmerPanel->preparedMidiTarget("effects.details.master.fet.ratio");
        if(id=="effects.details.layer.chorus.amount"&&shimmerPanel&&shimmerPanel->isVisible()){
            const int layer=shimmerPanel->resolvedLayer();return layer<0?-1:Processor::midiTargetLayerEffect(layer,2);}
        if(id.startsWith("effects.details.geometry.mode.")&&shimmerPanel&&shimmerPanel->isVisible())return id.endsWith(".0")?shimmerPanel->bypassMidiTarget():shimmerPanel->preparedMidiTarget("effects.details.layer.chorus.character");
        if(id.startsWith("effects.details.")&&shimmerPanel&&shimmerPanel->isVisible()){
            const int target=shimmerPanel->preparedMidiTarget(id);if(target>=0)return target;
        }
        if (id.startsWith("master.slot.") && id.endsWith(".amount")) {
            const int slot = id.substring(12).upToFirstOccurrenceOf(".", false, false).getIntValue() - 1;
            if (slot >= 0 && slot < Processor::effectCount) return Processor::midiTargetMasterAmount(slot);
        }
        if (id.startsWith("master.slot.") && id.endsWith(".type")) {
            const int slot = id.substring(12).upToFirstOccurrenceOf(".", false, false).getIntValue() - 1;
            if (slot >= 0 && slot < Processor::effectCount) return Processor::midiTargetMasterType(slot);
        }
        if(id.startsWith("master.slot.")&&id.endsWith(".bypass")){
            const int slot=id.substring(12).upToFirstOccurrenceOf(".",false,false).getIntValue()-1;
            return juce::isPositiveAndBelow(slot,Processor::effectCount)?Processor::midiTargetMasterRack(slot,0):-1;
        }
        if (id.startsWith("layer.") && (id.endsWith(".mute") || id.endsWith(".solo"))) {
            const int layer = id.substring(6).upToFirstOccurrenceOf(".", false, false).getIntValue() - 1;
            if (layer >= 0 && layer < Processor::layerCount)
                return id.endsWith(".mute") ? Processor::midiTargetLayerMute(layer) : Processor::midiTargetLayerSolo(layer);
        }
    }
    return -1;
}

juce::String Editor::midiTooltip(const juce::String& base, int target) const
{
    auto result = base.upToFirstOccurrenceOf("\nMIDI Learn:", false, false);
    if (target < 0) return result;
    const int cc = processor.midiCCForTarget(target);
    result += cc >= 0 ? "\nMIDI Learn: CC " + juce::String(cc) + " (right-click to change)"
                      : "\nMIDI Learn: right-click to assign a CC";
    const int selectedTarget = Processor::selectedLayerMidiTargetFor(target);
    if (const int selectedCC = processor.midiCCForTarget(selectedTarget); selectedCC >= 0)
        result += "\nSelected layer: CC " + juce::String(selectedCC);
    return result;
}

void Editor::updateMidiLearnTooltips()
{
    previousProgramButton.setTooltip(midiTooltip("Previous preset in the current bank",
        Processor::midiTargetPresetAction(presets::MidiAction::previous)));
    nextProgramButton.setTooltip(midiTooltip("Next preset in the current bank",
        Processor::midiTargetPresetAction(presets::MidiAction::next)));
    juce::String masterDescription = "Volume / drag, scroll or type. Double-click to restore -24 dB.";
    if (processor.midiCCForTarget(Processor::midiTargetMasterGain()) >= 0
        && processor.masterGainMidiMaximumDb() > 0.f)
        masterDescription += "\nSaved MIDI range ends at +" + juce::String(processor.masterGainMidiMaximumDb(),0) + " dB.";
    masterGain.setTooltip(midiTooltip(masterDescription, Processor::midiTargetMasterGain()));
    limiterControl.setTooltip(midiTooltip("Scroll, drag or click to edit. Right of -2 dBFS is Off.",Processor::midiTargetLimiter()));
    ampControl.setTooltip(midiTooltip("AMP / gain before the limiter. Scroll, drag or click to edit.", Processor::midiTargetMasterAmp()));
    for (auto& shape : shapeControls) shape->refreshMidiTooltip();
    for (auto& slot : masterSlots) slot->refreshMidiTooltip();
    const auto layer = processor.layer(selectedLayer);
    for (auto& card : layerEffectCards) if(card)card->sync(layer);
    if(shimmerPanel&&shimmerPanel->isVisible())shimmerPanel->sync();
    for (auto& row : rows) row->refreshMidiTooltips();
}

void Editor::showMidiLearnMenu(int target, juce::Point<int> screenPosition)
{
    if (target < 0) return;
    juce::PopupMenu menu;
    const int current = processor.midiCCForTarget(target);
    bool canLearn = true;
    for (int layer = 0; layer < Processor::layerCount; ++layer)
        for (size_t i = 0; i < patchControlCount; ++i)
            if (target == Processor::midiTargetLayerShape(layer, int(i)))
                canLearn = patchControlEditable(processor.patchControlProfile(layer), i);
    menu.addItem(learnDefault, canLearn
        ? (current >= 0 ? "Replace MIDI Learn (CC " + juce::String(current) + ")" : "MIDI Learn")
        : juce::String("MIDI Learn unavailable for this sound"), canLearn);
    menu.addItem(learnClear, "Clear MIDI Learn", current >= 0);
    const int selectedTarget = Processor::selectedLayerMidiTargetFor(target);
    if (selectedTarget >= 0) {
        const auto binding = processor.midiBindingForTarget(selectedTarget);
        juce::PopupMenu selected;
        selected.addItem(learnMenuSize + learnPickup, "Pickup", canLearn,
                         binding.cc >= 0 && binding.takeover == midi::Takeover::pickup);
        addRelativeLearnItems(selected, learnMenuSize, binding, canLearn);
        if (binding.cc >= 0) selected.addItem(learnMenuSize + learnClear, "Clear MIDI Learn");
        menu.addSubMenu("Selected layer", selected, canLearn || binding.cc >= 0);
    }
    juce::Component::SafePointer<Editor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({screenPosition.x, screenPosition.y, 1, 1}),
        [safe, target, selectedTarget](int result) {
            if (safe == nullptr || result <= 0) return;
            if (result > learnMenuSize) safe->finishMidiLearnMenu(selectedTarget, result - learnMenuSize);
            else safe->finishMidiLearnMenu(target, result);
        });
}
void Editor::finishMidiLearnMenu(int target, int choice)
{
    if (target < 0) return;
    if (choice == learnClear) {
        processor.clearMidiLearn(target);
        updateMidiLearnTooltips();
        setNotice("MIDI Learn cleared", 9, NoticeKind::midiLearn);
        return;
    }
    bool armed = false;
    if (choice == learnDefault) armed = processor.beginMidiLearn(target);
    else if (choice == learnPickup)
        armed = processor.beginMidiLearn(target, midi::Encoding::absolute, midi::Takeover::pickup);
    else if (choice >= learnRelative1 && choice <= learnRelative3) {
        const auto encoding = static_cast<midi::Encoding>(int(midi::Encoding::relative1) + choice - learnRelative1);
        armed = processor.beginMidiLearn(target, encoding, midi::Takeover::jump);
    } else return;
    if (armed) setNotice("MIDI Learn / move a CC", 0);
    else setNotice("MIDI Learn unavailable", 9, NoticeKind::midiLearn);
}

void Editor::showSettings()
{
    if (settingsPanel->isVisible()) { closeSettings(); return; }
    presetBrowser->close();
    closeSaveProgramPanel();
    releaseTypingKeys();
    settingsPanel->refresh();
    settingsPanel->setTopRightPosition(settingsButton.getRight(), settingsButton.getBottom() + 5);
    settingsPanel->setVisible(true);
    settingsPanel->toFront(false);
    settingsPanel->focusCurrentProfile();
}

void Editor::closeSettings()
{
    if (!settingsPanel->isVisible()) return;
    const bool heldFocus = settingsPanel->hasKeyboardFocus(true);
    settingsPanel->setVisible(false);
    if (heldFocus) restorePerformanceFocus();
}

void Editor::mouseDown(const juce::MouseEvent& event)
{
    if (settingsPanel->isVisible() && event.originalComponent != &settingsButton
        && event.originalComponent != settingsPanel.get() && !settingsPanel->isParentOf(event.originalComponent))
        closeSettings();
    if (presetBrowser && presetBrowser->isVisible() && event.originalComponent != &presetsButton
        && event.originalComponent != presetBrowser.get() && !presetBrowser->isParentOf(event.originalComponent))
        presetBrowser->close();
    if (!event.mods.isRightButtonDown()) return;
    if (presetBrowser && presetBrowser->isVisible()
        && presetBrowser->showNavigationMidiMenu(event.originalComponent, event.getScreenPosition())) return;
    const int target = midiTargetFor(event.originalComponent);
    if (target >= 0) showMidiLearnMenu(target, event.getScreenPosition());
}

void Editor::restorePerformanceFocus()
{
    // Popup completion and model/Details rebuilding may leave no focused child.
    // Recover on the next message, after JUCE finishes dismissing the menu.
    juce::Component::SafePointer<Editor> safe(this);
    juce::MessageManager::callAsync([safe] {
        if(safe==nullptr||!safe->isShowing()||juce::Component::getCurrentlyModalComponent()!=nullptr)return;
        auto* peer=safe->getPeer();if(peer==nullptr)return;
        bool ownsActiveFocus=peer->isFocused();
#if JUCE_WINDOWS
        // A dismissed native popup may leave GetFocus null or on this peer's
        // ancestor. Recover only inside the already-foreground owning window.
        const auto window=static_cast<HWND>(peer->getNativeHandle());
        const auto foreground=GetForegroundWindow(),focus=GetFocus();
        const bool ownForeground=foreground!=nullptr&&(foreground==window||IsChild(foreground,window));
        const bool relatedFocus=focus==nullptr||focus==window||IsChild(window,focus)||IsChild(focus,window);
        ownsActiveFocus=ownsActiveFocus||(ownForeground&&relatedFocus);
#endif
        if(!ownsActiveFocus)return; // Never activate another host/app window.
        for(auto* focus=juce::Component::getCurrentlyFocusedComponent();focus!=nullptr;focus=focus->getParentComponent()) {
            if(dynamic_cast<juce::TextInputTarget*>(focus)!=nullptr)return;
            if(focus==safe.getComponent())break;
        }
        auto* focused=juce::Component::getCurrentlyFocusedComponent();
        if(focused!=nullptr) {
            if(focused==safe.getComponent()||safe->isParentOf(focused))return; // Preserve arrow/Tab navigation in live controls.
            if(!focused->isParentOf(safe.getComponent()))return; // An unrelated host control owns the focus.
        }
        safe->grabKeyboardFocus();
    });
}

bool Editor::computerKeyboardAllowed() const
{
    if (juce::Component::getCurrentlyModalComponent() != nullptr) return false;
    if (settingsPanel->isVisible() && settingsPanel->hasKeyboardFocus(true)) return false;
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (focused == nullptr || (focused != this && !isParentOf(focused))) return false;
    for (auto* component = focused; component != nullptr; component = component->getParentComponent()) {
        // Includes slider value editors and editable ComboBox labels, not just
        // the search/program fields. Their typing must never become notes.
        if (dynamic_cast<juce::TextInputTarget*>(component) != nullptr) return false;
        if (component == this) break;
    }
    return true;
}

void Editor::releaseTypingKeys()
{
    for (size_t i = 0; i < typingKeys.size(); ++i) if (typingKeys[i]) {
        if (juce::KeyPress::isKeyCurrentlyDown(int(typingNoteKeys[i]))) blockedTypingKeys[i] = true;
        typingKeys[i] = false;
        processor.keyboard.noteOff(2, typingBaseNote + int(i), 0);
    }
}

bool Editor::updateTypingKeys()
{
    const bool hadKeys = std::any_of(typingKeys.begin(), typingKeys.end(), [](bool down) { return down; });
    const bool allowed = computerKeyboardAllowed();
    for (size_t i = 0; i < typingKeys.size(); ++i) {
        const bool physicalDown = juce::KeyPress::isKeyCurrentlyDown(int(typingNoteKeys[i]));
        if (!physicalDown) blockedTypingKeys[i] = false;
        else if (!allowed) blockedTypingKeys[i] = true;
    }
    if (!allowed) { releaseTypingKeys(); return hadKeys; }
    bool changed = false;
    for (size_t i = 0; i < typingKeys.size(); ++i)
        if (typingKeys[i] && !juce::KeyPress::isKeyCurrentlyDown(int(typingNoteKeys[i]))) {
            typingKeys[i] = false;
            processor.keyboard.noteOff(2, typingBaseNote + int(i), 0);
            changed = true;
        }
    return changed;
}

bool Editor::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && settingsPanel->isVisible()) {
        closeSettings();
        return true;
    }
    if (key == juce::KeyPress::escapeKey && saveProgramPanel->isVisible()) {
        closeSaveProgramPanel();
        return true;
    }
    if (key == juce::KeyPress::escapeKey && processor.cancelMidiLearn()) {
        setNotice("MIDI Learn cancelled", 9, NoticeKind::midiLearn);
        return true;
    }
    if (key == juce::KeyPress::escapeKey && presetBrowser && presetBrowser->isVisible()) {
        presetBrowser->close();
        return true;
    }
    if(key==juce::KeyPress::escapeKey&&shimmerPanel&&shimmerPanel->isVisible()){closeShimmerControls();return true;}
    const auto mods=key.getModifiers();
    if(key.getKeyCode()=='D'&&mods.isCtrlDown()&&mods.isShiftDown()&&!mods.isAltDown()) {
        if(juce::Component::getCurrentlyModalComponent()==nullptr)showDebugReport();
        return true;
    }
    if (!computerKeyboardAllowed()) { releaseTypingKeys(); return false; }
    for (size_t i = 0; i < typingKeys.size(); ++i)
        if (key == juce::KeyPress(int(typingNoteKeys[i]), {}, 0)) {
            if (blockedTypingKeys[i]) return true;
            if (!typingKeys[i]) {
                typingKeys[i] = true;
                processor.keyboard.noteOn(2, typingBaseNote + int(i), 0.8f);
            }
            return true;
        }
    return false;
}

bool Editor::keyStateChanged(bool)
{
    // JUCE dispatches focused-child handlers before the parent. Physical-key
    // polling here and in the display timer only releases our existing holds;
    // it never starts notes from letters held in a text field or another app.
    return updateTypingKeys();
}

void Editor::cancelMomentaryPerformance()
{
    if (noticeSlider != nullptr) {
        noticeSlider = nullptr;
        noticeTicks = 0;
    }
    masterGain.cancelStudy76Gesture();
    releaseTypingKeys();
    sustainPedal->cancelMomentary();
    sostenutoPedal->cancelMomentary();
    keyboard->focusLost(juce::Component::focusChangedDirectly);
    pitchWheel->endGesture();
    modWheel->endGesture();
    endHostGestures();
}

void Editor::focusLost(FocusChangeType)
{
    if (!closing && !hasKeyboardFocus(true)) cancelMomentaryPerformance();
}

void Editor::focusOfChildComponentChanged(FocusChangeType)
{
    // Child-to-child focus changes keep the editor focused and keep latches.
    // OS/window deactivation clears only momentary UI gestures, not hardware.
    if (!closing && !hasKeyboardFocus(true)) cancelMomentaryPerformance();
}

void Editor::showDetails(bool browserSound)
{
    if (juce::Component::getCurrentlyModalComponent() != nullptr) return;
    int patchIndex = processor.layer(selectedLayer).patch;
    if (browserSound) {
        const int row = browser.getSelectedRow();
        if (!juce::isPositiveAndBelow(row, int(results.size()))) { setNotice("Select a library sound to view Details"); return; }
        patchIndex = results[size_t(row)];
    }
    const bool hasPatch = juce::isPositiveAndBelow(patchIndex, int(processor.patches().size()));
    if (browserSound && !hasPatch) return;
    juce::String heading = "Program / Details";
    juce::String body = "Program: " + processor.programName() + "\nThe selected layer is empty.";
    if (hasPatch) {
        const auto& patch = processor.patches()[size_t(patchIndex)];
        heading = juce::String(patchDisplayName(patch)) + " / Details";
        body = "Bank  " + juce::String(patchBankDisplayName(patch))
            + "\nFamily  " + juce::String(patch.category)
            + "\nCompatibility address  MSB " + juce::String(patch.bankMsb)
            + " / LSB " + juce::String(patch.bankLsb)
            + " / PC " + juce::String(patch.program+1) + " (MIDI " + juce::String(patch.program) + ")";
        if (!patch.available) body += "\nPlayback unavailable at this address in the active library.";
        const int layerPatch=processor.layer(selectedLayer).patch;
        if(browserSound&&layerPatch>=0&&layerPatch!=patchIndex&&patchBrowser.canonicalIndexForExact(layerPatch)==patchIndex){
            const auto& exact=processor.patches()[size_t(layerPatch)];
            body += "\nSelected layer address  MSB " + juce::String(exact.bankMsb)
                 + " / LSB " + juce::String(exact.bankLsb) + " / PC " + juce::String(exact.program+1);
        }
    }
    if (!browserSound) {
        body += "\n\nOUTPUT METER\n" + outputMeter->details();
        body += "\n\nPERFORMANCE CONTROLS\n"
            "Sustain / Hold 1 (CC64) is handled by all engines; percussion and naturally decaying sounds may still fade. "
            "Sostenuto (CC66) holds notes already down on Virtual Bank and 55 Series sounds. "
            "Hold a pedal button for momentary use; Shift-click latches or unlatches it. The gold marker shows a UI latch. "
            "Flashes monitor received controller activity, not proof of an audible response. "
            "Releasing a UI pedal preserves a held hardware pedal; MIDI Panic clears both.";
        for (size_t i = 0; i < masterSlots.size(); ++i)
            body += "\n\nMASTER SLOT " + juce::String(int(i + 1)) + "\n" + masterSlots[i]->details();
        if (hasPatch) {
            const auto profile = processor.patchControlProfile(selectedLayer);
            body += "\n\nENVELOPE CONTROLS";
            for (size_t i = 0; i < patchControlCount; ++i) body += "\n" + controlDetails(i, profile);
        } else {
            body += "\n\nLoad a sound into this layer to inspect its source and envelope-control profile.";
        }
    } else body += "\n\nLoad this sound into a layer to inspect its complete envelope-control profile.";
    releaseTypingKeys();
    if (!detailsPanel) {
        detailsPanel = std::make_unique<DetailsPanel>(); addChildComponent(*detailsPanel);
    }
    detailsPanel->onClose = [this, browserSound] {
        detailsPanel->exitModalState(0); detailsPanel->setVisible(false);
        if (isShowing()) (browserSound ? browserDetails : shapeDetails).grabKeyboardFocus();
    };
    const auto profile=hasPatch&&!browserSound?processor.patchControlProfile(selectedLayer):PatchControlProfile{};
    const auto* patch=hasPatch?&processor.patches()[size_t(patchIndex)]:nullptr;
    juce::StringArray bindings;juce::Array<int> seen;
    if(!browserSound){auto add=[&](int target,const juce::String& name){if(seen.contains(target))return;seen.add(target);const int cc=processor.midiCCForTarget(target);if(cc>=0)bindings.add("CC"+juce::String(cc)+" / "+name);};
        add(Processor::midiTargetLayerGain(selectedLayer),"Level");add(Processor::midiTargetLayerPan(selectedLayer),"Pan");add(Processor::midiTargetLayerTranspose(selectedLayer),"Tune");
        add(Processor::midiTargetLayerVelocity(selectedLayer),"Velocity");add(Processor::midiTargetLayerPolarity(selectedLayer),"Polarity");add(Processor::midiTargetLayerMute(selectedLayer),"Mute");add(Processor::midiTargetLayerSolo(selectedLayer),"Solo");
        for(size_t i=0;i<patchControlCount;++i)add(Processor::midiTargetLayerShape(selectedLayer,int(i)),juce::String(i<3?"TVA ":"TVF ")+patchControlNames[i]);
        for(int i=0;i<layerRackFamilyCount;++i)add(layerAmountTarget(selectedLayer,i),juce::String(effectNames[i])+" Amount");
        for(int i=0;i<layerRackControlCount;++i)add(layerRackTarget(selectedLayer,i),layerRackDescriptors[size_t(i)].name);
    }
    detailsPanel->setContent(heading,body,patch,patch&&!browserSound&&profile.patchId==patch->id?&profile:nullptr,browserSound?-1:selectedLayer,bindings);
    detailsPanel->setBounds(getLocalBounds()); detailsPanel->setVisible(true); detailsPanel->toFront(true);
    detailsPanel->enterModalState(true, nullptr, false);
}

void Editor::showLibraryDetails()
{
    if (juce::Component::getCurrentlyModalComponent() != nullptr) return;
    juce::String summary = "No prepared library is active.";
    juce::String body = summary;
    const auto folder = processor.activeMediaFolder();
    if (processor.generatedMediaMode() && folder != juce::File()) {
        summary = playerLibraryStatus(processor);
        body = folder.getFileName() + "\n" + processor.libraryStatus();
        const auto file = folder.getChildFile("library-receipt.json");
        const auto receiptText = file.existsAsFile() && file.getSize() <= 256 * 1024
            ? file.loadFileAsString() : juce::String{};
        juce::var receipt;
        if (juce::JSON::parse(receiptText, receipt).wasOk() && receipt.isObject()
            && int(receipt["schema"]) == 1 && receipt["banks"].isArray()) {
            if (const auto fit = libraryFitSummary(receipt); fit.isNotEmpty()) summary += "\n" + fit;
            body += "\n\n" + receiptText;
        } else {
            const auto legacy = folder.getChildFile("preparation-receipt.json");
            const auto legacyText = legacy.existsAsFile() && legacy.getSize() <= 1024 * 1024
                ? legacy.loadFileAsString() : juce::String{};
            juce::var prepared;
            if (juce::JSON::parse(legacyText, prepared).wasOk() && prepared["settings"].isObject()) {
                if (const auto fit = libraryFitSummary(prepared["settings"]); fit.isNotEmpty()) summary += "\n" + fit;
                body += "\n\n" + legacyText;
            } else {
                body += "\n\nThis package has no readable library receipt.";
            }
        }
    }
    releaseTypingKeys();
    if (!detailsPanel) {
        detailsPanel = std::make_unique<DetailsPanel>();
        addChildComponent(*detailsPanel);
    }
    detailsPanel->onClose = [this] {
        detailsPanel->exitModalState(0);
        detailsPanel->setVisible(false);
        restorePerformanceFocus();
    };
    detailsPanel->setLibraryContent(summary, body);
    detailsPanel->setBounds(getLocalBounds());
    detailsPanel->setVisible(true);
    detailsPanel->toFront(true);
    detailsPanel->enterModalState(true, nullptr, false);
}

void Editor::showAbout(juce::Button& opener)
{
    if (juce::Component::getCurrentlyModalComponent() != nullptr) return;
    releaseTypingKeys();
    if (!aboutPanel) {
        aboutPanel = std::make_unique<AboutPanel>();
        addChildComponent(*aboutPanel);
    }
    auto& panel = static_cast<AboutPanel&>(*aboutPanel);
    juce::Component::SafePointer<juce::Button> source(&opener);
    panel.onClose = [this, source] {
        aboutPanel->exitModalState(0);
        aboutPanel->setVisible(false);
        if (source != nullptr && source->isShowing() && source->isEnabled())
            source->grabKeyboardFocus();
        else
            restorePerformanceFocus();
    };
    panel.setLibraryStatus(playerLibraryStatus(processor));
    aboutPanel->setBounds(getLocalBounds());
    aboutPanel->setVisible(true);
    aboutPanel->toFront(true);
    aboutPanel->enterModalState(true, nullptr, false);
}

void Editor::showDebugReport()
{
    if(juce::Component::getCurrentlyModalComponent()!=nullptr)return;
    // Capture BEFORE relinquishing keyboard ownership. The window must not
    // erase the stuck-note/pedal evidence it was opened to diagnose.
    auto snapshot=processor.captureDebugState();juce::Array<juce::var> uiNotes;
    for(int note=0;note<128;++note)if(processor.keyboard.isNoteOnForChannels(3,note))uiNotes.add(note);
    snapshot.context.getProperty("performance",{}).getDynamicObject()->setProperty("heldUiNotes",uiNotes);
    snapshot.context.getDynamicObject()->setProperty("selectedLayer",selectedLayer+1);
    snapshot.context.getDynamicObject()->setProperty("editorWidth",getWidth());
    snapshot.context.getDynamicObject()->setProperty("editorHeight",getHeight());
    cancelMomentaryPerformance();
    auto window=std::make_unique<DebugReportPanel>(std::move(snapshot));
    window->onClose=[this]{
        debugPanel->exitModalState(0);debugPanel->setVisible(false);
        if(isShowing())grabKeyboardFocus();
    };
    debugPanel=std::move(window);addAndMakeVisible(*debugPanel);
    debugPanel->setBounds(getLocalBounds());debugPanel->toFront(true);
    debugPanel->enterModalState(true,nullptr,false);
}

void Editor::resized()
{
    if (!layoutReady) return;
    releaseTypingKeys();
    if (aboutPanel) aboutPanel->setBounds(getLocalBounds());
    if (debugPanel) debugPanel->setBounds(getLocalBounds());
    if (detailsPanel) detailsPanel->setBounds(getLocalBounds());
    const int margin = 20, gap = 14;
    auto body = getLocalBounds().reduced(margin);
    body.removeFromTop(64);
    aboutWordmark.setBounds(20, 15, 216, 59);
    // Keep the output instrument together at the right. The left performance
    // strip keeps its height and the editor's existing minimum size.
    const int consoleStyle=juce::jlimit(0,study76::style,int(getProperties().getWithDefault("master.console.style",study76::style)));
    const bool newRail = consoleStyle == study76::style;
    infoStripArea=newRail?body.removeFromBottom(22):juce::Rectangle<int>{};
    const int preferred=(consoleStyle==1 || newRail)?juce::jlimit(172,196,juce::roundToInt(float(getWidth())*.136f))
                                     :juce::jlimit(136,172,juce::roundToInt(float(getWidth())*.116f));
    const int fullHeightWidth=int(std::ceil(body.getHeight()*study76::sourceWidth/study76::extendedHeight));
    const int railWidth=newRail ? juce::jlimit(preferred,juce::jmax(preferred,body.getWidth()-860),fullHeightWidth)
                                : preferred;
    const auto railReservation = body.removeFromRight(railWidth);
    masterRailPanel = newRail ? study76::fittedFace(railReservation) : railReservation;
    outputMeter->getProperties().set("console.style",consoleStyle);
    masterRailFrame.setBounds(railReservation);outputMeter->setBounds(masterRailPanel);outputMeter->resized();
    masterCorners.setBounds(masterRailPanel.expanded(consoleFinish::cornerMargin));
    masterCorners.setVisible(newRail);
    if (masterOrnament)
        masterOrnament->setBounds(masterRailPanel.getX(),14,masterRailPanel.getWidth(),64);
    body.removeFromRight(gap);
    performancePanel = body.removeFromBottom(148);
    performancePanelFrame.setBounds(performancePanel);
    auto performance = performancePanel.reduced(10, 5);
    pitchWheel->setBounds(performance.removeFromLeft(54));
    performance.removeFromLeft(6);
    modWheel->setBounds(performance.removeFromLeft(54));
    performance.removeFromLeft(12);
    keyboardFrame = performance;
    auto utilities = keyboardFrame.withHeight(28);
    debugButton.setBounds(utilities.removeFromRight(34));
    utilities.removeFromRight(6);
    panicButton.setBounds(utilities.removeFromRight(28));
    utilities.removeFromRight(6);
    sostenutoPedal->setBounds(utilities.removeFromRight(28));
    utilities.removeFromRight(6);
    sustainPedal->setBounds(utilities.removeFromRight(28));
    keyboard->setBounds(keyboardFrame.withTrimmedTop(32).withTrimmedBottom(5));
    body.removeFromBottom(8);
    auto effects = body.removeFromBottom(154);
    const int browserWidth = juce::jlimit(300, 420, int(float(body.getWidth()) * 0.29f));
    backendPanel = effects.removeFromLeft((effects.getWidth()-gap)/2);
    effects.removeFromLeft(gap);
    masterPanel = effects;
    masterPanelFrame.setBounds(masterPanel);
    body.removeFromBottom(8);
    shapePanel = body.removeFromBottom(136);
    body.removeFromBottom(8);
    browserPanel = body.removeFromLeft(browserWidth);
    versionBadge.setBounds(browserPanel.getRight() - consoleFinish::versionPlaqueWidth, 55,
                           consoleFinish::versionPlaqueWidth, consoleFinish::versionPlaqueHeight);
    body.removeFromLeft(gap);
    rackPanel = body;
    layerHeading.setBounds(rackPanel.withTrimmedLeft(14).withTrimmedTop(10).withTrimmedRight(14).withHeight(26));
    auto header = rackPanel.reduced(14, 0).withY(38).withHeight(33);
    constexpr int actionWidth = 30, actionGap = 6;
    auto actions = header.removeFromRight(4 * actionWidth + 3 * actionGap);
    for (auto* button : std::array<juce::TextButton*, 4>{&newButton, &saveButton, &loadButton, &settingsButton}) {
        button->setBounds(actions.removeFromLeft(actionWidth));
        actions.removeFromLeft(actionGap);
    }
    header.removeFromRight(actionGap);
    header = header.withWidth(juce::jmin(590, header.getWidth()));
    presetsButton.setBounds(header.removeFromRight(80));
    header.removeFromRight(5);
    programName.setBounds(header);
    auto inset = header.reduced(presetArrowInset);
    previousProgramButton.setBounds(inset.removeFromLeft(presetArrowWidth));
    nextProgramButton.setBounds(inset.removeFromRight(presetArrowWidth));
    programDirty.setBounds(inset.removeFromRight(presetDirtyWidth));
    notice.setBounds(infoStripArea);
    const int popupRight = presetsButton.getRight();
    const int popupLeft = juce::jmax(margin,popupRight-650);
    presetBrowser->setBounds(popupLeft,presetsButton.getBottom()+5,popupRight-popupLeft,392);
    const auto savePanelWidth = 340;
    saveProgramPanel->setBounds(juce::jmax(margin, saveButton.getRight() - savePanelWidth),
                                saveButton.getBottom() + 5, savePanelWidth, saveProgramPanel->getHeight());
    settingsPanel->setTopRightPosition(settingsButton.getRight(), settingsButton.getBottom() + 5);

    auto b = browserPanel.reduced(14);
    auto browserActions = b.withHeight(25);
    browserDetails.setBounds(browserActions.removeFromRight(27));
    browserActions.removeFromRight(5);
    compatibilityButton->setBounds(browserActions.removeFromRight(27));
    b.removeFromTop(28);
    search.setBounds(b.removeFromTop(32));
    clearToneSearch.setBounds(search.getLocalBounds().reduced(3, 4).removeFromRight(toneSearchClearWidth));
    b.removeFromTop(7);
    auto filterRows = b.removeFromTop(58);
    for (int i = 0; i < int(filters.size()); ++i) {
        auto filterRow = filterRows.removeFromTop(29);
        filterRow.removeFromLeft(66);
        filters[size_t(i)].setBounds(filterRow.withHeight(27));
    }
    b.removeFromTop(1);
    auto countRow = b.removeFromTop(24);
    resultCount.setBounds(countRow);
    browser.setBounds(b);
    // Initial state selection precedes the editor's first real layout. Once the
    // viewport has a size, reveal its selected sound without loading a patch.
    if (browser.getSelectedRow() >= 0) browser.scrollToEnsureRowIsOnscreen(browser.getSelectedRow());

    auto r = rackPanel.reduced(12,8);
    r.removeFromTop(30);
    rackListArea = r;
    const int rowGap = getHeight() < 960 ? 3 : 5;
    const int rowHeight = juce::jmax(1,(r.getHeight()-rowGap*(Processor::layerCount-1))/Processor::layerCount);
    for(auto& row:rows){row->setBounds(r.removeFromTop(rowHeight));r.removeFromTop(rowGap);}
    selectedName.setVisible(false);

    auto shape = shapePanel.reduced(14, 8);
    const int shapeWidth = (shape.getWidth() - 12) / int(patchControlCount);
    tvaArea = shape.removeFromLeft(shapeWidth * 3);
    shape.removeFromLeft(12);
    tvfArea = shape;
    auto shapeActions = tvfArea.withY(tvfArea.getY() + 2).withHeight(25);
    shapeOriginal.setBounds(shapeActions.removeFromRight(27));
    shapeActions.removeFromRight(6);shapeDetails.setBounds(shapeActions.removeFromRight(27));
    auto tvaCells = tvaArea.withTrimmedTop(34).withHeight(86);
    auto tvfCells = tvfArea.withTrimmedTop(34).withHeight(86);
    for (size_t i = 0; i < shapeControls.size(); ++i) {
        auto& cells = i < 3 ? tvaCells : tvfCells;
        const auto width = i == shapeControls.size() - 1 ? cells.getWidth() : shapeWidth;
        shapeControls[i]->setBounds(cells.removeFromLeft(width).reduced(3, 0));
    }

    const auto field=outputMeter->signalField();
    // Keep the approved cap's native size when the instrument bed gets wider.
    masterGain.getProperties().set("qnd.study76", newRail);
    limiterControl.getProperties().set("qnd.study76", newRail);
    outputLevel.getProperties().set("qnd.study76", newRail);
    outputReduction.getProperties().set("qnd.study76", newRail);
    for (auto* button : {&limiterLower, &limiterRaise, static_cast<juce::TextButton*>(&limiterReset)})
        button->setVisible(newRail);
    ampControl.setVisible(newRail);
    for(auto* button:{&ampLower,&ampRaise,static_cast<juce::TextButton*>(&ampReset)})button->setVisible(newRail);
    const int gainWidth=newRail?57:consoleStyle==1?107:railWidth-48;
    // JUCE reserves one thumb radius at each travel end. Match that native
    // travel to the signal field while keeping gain dB and dBFS independent.
    masterGain.getProperties().set("fader.cap.scale-height",study76::capHeight*masterRailPanel.getWidth()/172.f);
    masterGain.setSize(gainWidth,100);
    const int radius=theme->getSliderThumbRadius(masterGain);
    const int gainY=masterRailPanel.getY()+field.getY()-radius;
    const study76::FaceGeometry masterFace(masterRailPanel.toFloat());
    const int gainReadoutY = newRail ? juce::roundToInt(masterFace.y(.682f))
                                   : masterRailPanel.getBottom() - (consoleStyle==1?190:109);
    const int gainReadoutHeight = newRail ? juce::roundToInt(masterFace.y(.717f)) - gainReadoutY : 24;
    masterGain.setBounds(masterRailPanel.getCentreX()-gainWidth/2,gainY,gainWidth,
                         (newRail ? gainReadoutY + gainReadoutHeight : masterRailPanel.getBottom()-(consoleStyle==1?160:85))-gainY);
    masterGain.getProperties().set("fader.travel.top",radius);
    masterGain.getProperties().set("fader.travel.bottom",radius
        + int(outputMeter->getProperties()["meter.gain.floor.y"]) - field.getY());
    masterGain.getProperties().set("qnd.instrumentStrip",consoleStyle==1);
    masterGain.getProperties().set("fader.readout.y",gainReadoutY-masterGain.getY());
    masterGain.getProperties().set("fader.readout.height",gainReadoutHeight);
    masterGain.resized();
    outputLevel.getProperties().set("console.prominent",consoleStyle==1);
    outputLevel.getProperties().set("console.engraved",consoleStyle==1);outputReduction.getProperties().set("console.engraved",consoleStyle==1);
    outputLevel.getProperties().set("console.instrumentStrip",consoleStyle==1);outputReduction.getProperties().set("console.instrumentStrip",consoleStyle==1);
    limiterControl.getProperties().set("qnd.instrumentStrip",consoleStyle==1);
    limiterControl.setSliderStyle(newRail||consoleStyle==1?juce::Slider::LinearHorizontal:juce::Slider::RotaryHorizontalVerticalDrag);
    limiterControl.getProperties().set("qnd.limiterDialOffset",consoleStyle==1?8.f:0.f);
    if (newRail) {
        const auto layoutTrim = [&](juce::Slider& value,juce::Button& lower,juce::Button& raise,
                                    juce::Button& reset,float offset,study76::art::Rect resetArea) {
            const auto box=masterFace.region(.331f,.904f+offset,.674f,.951f+offset).toNearestInt();
            const auto hit=[&](study76::art::Rect art){
                const auto ink=masterFace.region(art.x1,art.y1+offset,art.x2,art.y2+offset).toNearestInt();
                return ink.expanded(5,0).withY(box.getY()).withHeight(box.getHeight());
            };
            value.setBounds(box);
            const auto left=hit(study76::art::limiterLower),right=hit(study76::art::limiterRaise);
            lower.setBounds(left.withRight(juce::jmin(left.getRight(),box.getX())));
            raise.setBounds(right.withLeft(juce::jmax(right.getX(),box.getRight())));
            reset.setBounds(hit(resetArea));
            value.resized();
        };
        layoutTrim(limiterControl,limiterLower,limiterRaise,limiterReset,0.f,study76::art::limiterReset);
        layoutTrim(ampControl,ampLower,ampRaise,ampReset,study76::ampOffset,{.131f,.922f,.214f,.930f});
        outputLevel.setBounds(masterFace.region(.13f, .741f, .87f, .838f).toNearestInt());
        outputReduction.setBounds(masterFace.region(.13f, .846f, .87f, .895f).toNearestInt());
    } else if(consoleStyle==1){limiterControl.setBounds(masterRailPanel.getX()+12,masterRailPanel.getBottom()-53,railWidth-24,49);
        outputLevel.setBounds(masterRailPanel.getX()+18,masterRailPanel.getBottom()-155,railWidth-36,56);
        outputReduction.setBounds(masterRailPanel.getX()+18,masterRailPanel.getBottom()-99,railWidth-36,27);}
    else {limiterControl.setBounds(masterRailPanel.getCentreX()-23,masterRailPanel.getBottom()-(consoleStyle==2?50:82),46,42);
        const int pairY=masterRailPanel.getBottom()-(consoleStyle==2?82:34),cell=(railWidth-38)/2;
        outputLevel.setBounds(masterRailPanel.getX()+16,pairY,cell,29);
        outputReduction.setBounds(masterRailPanel.getRight()-16-cell,pairY,cell,29);}
    layoutEffectCards();
    if(shimmerPanel&&shimmerPanel->isVisible())shimmerPanel->constrain();
}

void Editor::VersionPlaque::paint(juce::Graphics& g)
{
    if (consoleFinish::drawVersionPlaque(g, getLocalBounds().toFloat(), getText()))
        return;

    g.setColour(gold.withAlpha(.12f));
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 3.f);
    juce::Label::paint(g);
}

void Editor::MasterCornerOverlay::paint(juce::Graphics& g)
{
    consoleFinish::drawCorners(g, getLocalBounds().reduced(consoleFinish::cornerMargin), consoleFinish::master);
}

void Editor::paint(juce::Graphics& g)
{
    consoleFinish::drawChassis(g, getLocalBounds());
    if (!infoStripArea.isEmpty()) {
        const auto strip = infoStripArea.toFloat().reduced(.5f,2.f);
        g.setColour(juce::Colour(0xff101313));
        g.fillRoundedRectangle(strip,3.f);
        g.setColour(juce::Colour(0xff3b4645).withAlpha(.65f));
        g.drawRoundedRectangle(strip,3.f,.75f);
    }
    g.setColour(gold.withAlpha(0.48f));
    g.fillRect(20, 22, 3, 45);
    displayText(g, juce::String::fromUTF8("ROMn\xc3\xa9zia"), {36, 15, 240, 37},
                34.0f, FontFace::expressive, cream);
    displayText(g, "DESIGNER", {37, 55, 120, 18}, 14.0f, FontFace::heading, gold);
    using Face = consoleFinish::Face;
    consoleFinish::drawPanel(g, browserPanel, Face::library);
    consoleFinish::drawPanel(g, rackPanel, Face::layers);
    consoleFinish::drawPanel(g, masterPanel, Face::masterEffects);
    consoleFinish::drawPanel(g, performancePanel, Face::piano);
    if (outputMeter->isStudy76())
        consoleFinish::drawSeam(g, masterRailPanel);
    const bool selectedLayerLoaded = juce::isPositiveAndBelow(processor.layer(selectedLayer).patch,
                                                              int(processor.patches().size()));
    const int layerFinish = selectedLayerLoaded ? selectedLayer + 1 : consoleFinish::emptyLayer;
    consoleFinish::drawLayerPanel(g, shapePanel, layerFinish, false);
    consoleFinish::drawLayerPanel(g, backendPanel, layerFinish, true);
    displayText(g, "Tone Library", browserPanel.withTrimmedLeft(14).withTrimmedRight(90).withTrimmedTop(10).withHeight(26),
                18.0f, FontFace::heading, cream);
    const char* filterLabels[] {"Bank", "Family"};
    for (int i = 0; i < int(filters.size()); ++i)
        text(g, filterLabels[i], {browserPanel.getX() + 14, filters[size_t(i)].getY(), 64, 27}, 10.5f, secondary);
    bool tvaAvailable = false, tvfAvailable = false;
    for (size_t i = 0; i < patchControlCount; ++i)
        (i < 3 ? tvaAvailable : tvfAvailable) |= patchControlEditable(selectedControlProfile, i);
    displayText(g, "TVA / Volume envelope", tvaArea.withHeight(27),
                15.0f, FontFace::heading, tvaAvailable ? cream : secondary);
    displayText(g, "TVF / Filter envelope", tvfArea.withTrimmedRight(70).withHeight(27),
                15.0f, FontFace::heading, tvfAvailable ? cream : secondary);
    g.setColour(border);
    g.drawVerticalLine(tvaArea.getRight() + 6, float(shapePanel.getY() + 12), float(shapePanel.getBottom() - 26));
    displayText(g, "Layer " + juce::String(selectedLayer + 1).paddedLeft('0', 2) + " effects",
         backendPanel.withTrimmedLeft(16).withTrimmedTop(10).withHeight(24), 16.0f, FontFace::heading, cream);

    displayText(g, "Master effects", masterPanel.withTrimmedLeft(17).withTrimmedTop(10).withHeight(24),
                16.0f, FontFace::heading, cream);
    text(g, "PIANO", keyboardFrame.withHeight(14), 10.0f, gold, true);
    g.setColour(juce::Colours::black.withAlpha(0.4f));
    g.fillRect(keyboard->getBounds().withY(keyboard->getBottom()).withHeight(4));
    g.setColour(gold.withAlpha(0.22f));
    g.drawHorizontalLine(keyboard->getY() - 1, float(keyboard->getX()), float(keyboard->getRight()));
    if (results.empty())
        text(g, "No patches match these filters", browser.getBounds().reduced(16), 14.0f,
             secondary, false, juce::Justification::centred);
}

void Editor::rebuildFilters(int changedStage)
{
    const auto previousRefresh = refreshing;
    refreshing = true;
    for (int stage = changedStage + 1; stage < int(filters.size()); ++stage) {
        const auto bank = filters[0].getSelectedId() > 1 ? filters[0].getText().toStdString() : std::string{};
        const auto values = stage == 0 ? patchBrowser.bankNames() : patchBrowser.familyNames(bank);
        auto& filter = filters[size_t(stage)];
        filter.clear(juce::dontSendNotification);
        filter.addItem(stage == 0 ? "All banks" : "All families", 1);
        int item = 2;
        for (const auto& value : values) filter.addItem(juce::String(value), item++);
        filter.setSelectedId(1, juce::dontSendNotification);
    }
    refreshing = previousRefresh;
    updateResults();
}

void Editor::updateResults()
{
    clearToneSearch.setVisible(search.getTotalNumChars() > 0);
    const bool allAddresses = compatibilityButton->getToggleState();
    results = patchBrowser.visiblePatchIndices(
        filters[0].getSelectedId() > 1 ? filters[0].getText().toStdString() : std::string{},
        filters[1].getSelectedId() > 1 ? filters[1].getText().toStdString() : std::string{},
        search.getText().toStdString(), allAddresses);
    const auto& patches = processor.patches();
    int playable = 0;
    for (int index : results) if (patches[size_t(index)].available) ++playable;
    browser.updateContent();
    syncBrowserSelection(true);
    browser.repaint();
    resultCount.setText(juce::String(int(results.size())) + (allAddresses ? " addresses  /  " : " sounds  /  ")
                       + juce::String(playable) + " playable", juce::dontSendNotification);
    repaint();
}

void Editor::syncBrowserSelection(bool force)
{
    const int exact = processor.layer(selectedLayer).patch;
    if (!force && displayedBrowserPatch == exact) return;
    displayedBrowserPatch = exact;
    const int visible = compatibilityButton->getToggleState()
        ? exact : patchBrowser.canonicalIndexForExact(exact);
    const auto row = std::find(results.begin(), results.end(), visible);
    if (row == results.end()) browser.deselectAllRows();
    else browser.selectRow(int(row - results.begin()));
    // List selection is presentation only. Loading is explicit (Enter,
    // double-click or drag); refresh never substitutes a saved address.
}

void Editor::updateCompatibilityButton()
{
    const bool on = compatibilityButton->getToggleState();
    compatibilityButton->setButtonText(on ? "All compatibility addresses  ON" : "All compatibility addresses  OFF");
    compatibilityButton->setDescription(on
        ? "Showing every sound address. Activate to group equivalent sounds."
        : "Equivalent sounds are grouped. Activate to show every address.");
    compatibilityButton->setTooltip(compatibilityButton->getDescription());
}

void Editor::selectLayer(int index)
{
    const int layer = juce::jlimit(0, Processor::layerCount - 1, index);
    if (layer != selectedLayer) {
        for (auto& amount : layerEffects) endHostGestures(&amount);
        for (auto& shape : shapeControls) if (shape != nullptr) endHostGestures(shape.get());
        if (noticeKind == NoticeKind::selectedLayer) setNotice({}, 0);
    }
    selectedLayer = layer;
    processor.setMidiSelectedLayer(layer);
    refreshState();
}

void Editor::loadPatch(int patchIndex, int targetLayer)
{
    if (!juce::isPositiveAndBelow(patchIndex, int(processor.patches().size()))) return;
    if (!processor.patches()[size_t(patchIndex)].available) {
        const auto& patch = processor.patches()[size_t(patchIndex)];
        setNotice(patch.availabilityReason.find("catalogued") != std::string::npos
            ? "Playback for this source is pending; open Details for more information"
            : "Choose the matching owner media folder to play this patch");
        return;
    }
    if (assignPatchPreservingEffectDetails(patchIndex, targetLayer)) {
        selectLayer(targetLayer);
        setNotice(patchName(processor, patchIndex) + " loaded in layer " + juce::String(targetLayer + 1));
        restorePerformanceFocus();
    } else setNotice("This patch could not be loaded; check the media folder");
}

bool Editor::assignPatchPreservingEffectDetails(int patchIndex,int targetLayer)
{
    const auto detailsTarget=shimmerPanel?shimmerPanel->capturePatchReplacement(targetLayer)
        :ShimmerPanel::PatchReplacementTarget{};
    if(!processor.assignPatch(targetLayer,patchIndex))return false;
    if(shimmerPanel)shimmerPanel->rebindPatchReplacement(detailsTarget,patchIndex);
    return true;
}

void Editor::refreshState()
{
    refreshing = true;
    presetBrowser->syncMarker();
    if (!programName.hasKeyboardFocus(true))
        programName.setText(processor.programName(), false);
    for (auto& row : rows) row->sync();
    const auto state = processor.layer(selectedLayer);
    selectedControlProfile = processor.patchControlProfile(selectedLayer);
    bool anyShapeControl = false;
    for (size_t i = 0; i < shapeControls.size(); ++i) {
        shapeControls[i]->sync(selectedControlProfile.controls[i], state.shape,
                               selectedControlProfile, state.patch >= 0);
        anyShapeControl = anyShapeControl || patchControlEditable(selectedControlProfile, i)
            || std::abs(state.shape.values[i] - selectedControlProfile.controls[i].original) > 0.0005f;
    }
    shapeOriginal.setEnabled(state.patch >= 0 && anyShapeControl);
    shapeDetails.setEnabled(true);
    const bool hiddenAlias = state.patch >= 0 && patchBrowser.canonicalIndexForExact(state.patch) != state.patch;
    selectedName.setText("SELECTED  " + juce::String(selectedLayer + 1).paddedLeft('0', 2) + "  /  "
                        + patchName(processor, state.patch) + (hiddenAlias ? "  /  original address" : ""), juce::dontSendNotification);
    selectedName.setTooltip(state.patch >= 0
        ? soundTooltip(processor.patches()[size_t(state.patch)], "") : juce::String("Empty layer"));
    for (int i = 0; i < layerRackFamilyCount; ++i) {
        const float amount=i==5?state.octaverAmount:i==4?state.tapeWarbleAmount:state.effects[size_t(i)];
        const bool off = layerEffectModelOff(i, state.rack.model(i)) && !state.rack.bypass(i);
        layerEffects[size_t(i)].setValue(off ? 0. : amount * 100.0, juce::dontSendNotification);
        layerEffects[size_t(i)].setEnabled(state.patch >= 0);
        layerEffectDetails[size_t(i)]->setEnabled(state.patch>=0);
    }
    for(int i=0;i<Processor::effectCount;++i)masterSlots[size_t(i)]->sync();
    if (!bool(masterGain.getProperties()["qnd.study76.drag"]))
        masterGain.setValue(processor.masterGain(), juce::dontSendNotification);
    bool editingLimiter=false;
    for(auto* child:limiterControl.getChildren())if(auto* label=dynamic_cast<juce::Label*>(child);label&&label->isBeingEdited())editingLimiter=true;
    if(!bool(limiterControl.getProperties()["qnd.limiterDragging"])&&!editingLimiter){
        limiterControl.setValue(processor.outputLimiterEnabled()?juce::jlimit(0.,22.,-2.-double(processor.outputLimiterThresholdDb())):-1.,juce::dontSendNotification);
        limiterControl.updateText();
    }
    bool editingAmp = false;
    for (auto* child : ampControl.getChildren())
        if (auto* label = dynamic_cast<juce::Label*>(child); label && label->isBeingEdited())
            editingAmp = true;
    if (!bool(ampControl.getProperties()["qnd.limiterDragging"]) && !editingAmp) {
        ampControl.setValue(processor.masterAmp(), juce::dontSendNotification);
        ampControl.updateText();
    }
    layoutEffectCards();
    const auto status = processor.libraryStatus();
    if (displayedLibraryStatus != status) rebuildFilters(-1);
    displayedLibraryStatus = status;
    syncBrowserSelection();
    browser.repaint();
    displayedRevision = processor.revision.load();
    updateMidiLearnTooltips();
    displayedMidiRevision = processor.midiMappingRevision();
    refreshing = false;
    repaint();
}

void Editor::timerCallback()
{
    const bool libraryBusy = updateLibraryPicker();
    updateTypingKeys();
    sustainPedal->sync();
    sostenutoPedal->sync();
    pitchWheel->sync(processor.pitchWheel());
    modWheel->sync(processor.modWheel());
    keyboard->refreshExternalNotes();
    const auto now=juce::Time::getMillisecondCounterHiRes();
    outputMeter->setLevels(processor.takeConsoleLevels(),float((now-meterUpdateTime)*.001));
    meterUpdateTime=now;
    for (auto& slot : masterSlots) slot->refreshSignal(now);
    for (auto& card : layerEffectCards) card->refreshSignal(now);
    for (auto& row : rows) row->refreshEffectSignals(now);
    processor.takeOutputPeak();
    const float peakDb = outputMeter->samplePeakDb();
    const bool deep = outputMeter->isStudy76();
    const bool peakVisible = deep ? outputMeter->signalPresent() && peakDb > consoleSilenceDbFS
                                  : peakDb > -80.f;
    outputLevel.setText(!peakVisible ? "PK -- dBFS"
                                     : "PK " + juce::String(deep ? consoleReadoutDbFS(peakDb) : peakDb, 1) + " dBFS",
                        juce::dontSendNotification);
    const float reduction=deep ? (outputMeter->signalPresent() ? std::min(99.f,outputMeter->liveReductionDb()) : 0.f)
                               : outputMeter->liveReductionDb();
    outputReduction.setText("GR " + juce::String(reduction, 1) + " dB", juce::dontSendNotification);
    outputReduction.setColour(juce::Label::textColourId, reduction > 0.05f
        ? juce::Colour(0xffeb883b) : cream);
    // Keep performance feedback fluid without rebuilding the browser/rack at 30 Hz.
    if (++performanceTicks % 4 != 0) return;
    if (settingsPanel->isVisible()) settingsPanel->refresh();
    if (displayedMidiRevision != processor.midiMappingRevision()) {
        updateMidiLearnTooltips();
        displayedMidiRevision = processor.midiMappingRevision();
    }
    if (displayedRevision != processor.revision.load()) refreshState();
    else {
        presetBrowser->syncMarker();
        if (shimmerPanel && shimmerPanel->isVisible()) shimmerPanel->sync();
    }
    if (libraryBusy) {
        const auto text = libraryPicker->search.valid()
            ? juce::String("Looking for prepared libraries...")
            : "Checking library (" + juce::String(libraryPicker->selectionProgress->load(std::memory_order_relaxed)) + "%)";
        notice.setText(text, juce::dontSendNotification);
        return;
    }
    if (processor.generatedMediaRecovery()) {
        setNotice({}, 0);
        return;
    }
    if (processor.midiLearnTarget() >= 0) {
        setNotice("MIDI Learn / move a CC", 0);
        return;
    }
    if (const int cc = processor.takeLearnedMidiCC(); cc >= 0) {
        setNotice("MIDI Learn / CC " + juce::String(cc) + " assigned", 9, NoticeKind::midiLearn);
        return;
    }
    if (auto* slider = noticeSlider.getComponent()) {
        const auto& gesture = slider->getProperties();
        if (slider->isMouseButtonDown(true) || bool(gesture["qnd.study76.drag"])
            || bool(gesture["qnd.limiterDragging"]) || bool(gesture["qnd.valueDrag"]))
            return;
    }
    if (noticeTicks > 0 && --noticeTicks > 0 && noticeKind == NoticeKind::midiLearn) return;
    if (const auto feedback = processor.takeSelectedLayerMidiFeedback()) {
        const auto index = size_t(feedback->control);
        if (index < layerMidiControlNames.size()) {
            setNotice("Layer " + juce::String(feedback->layer + 1) + " / " + layerMidiControlNames[index]
                          + (feedback->waiting ? " / Pickup" : " / Active"), 9, NoticeKind::selectedLayer);
            return;
        }
    }
    if (noticeTicks > 0) return;
    noticeKind = NoticeKind::ordinary;
    noticeSlider = nullptr;
    const auto shortHint = [this](juce::Component* target) {
        if (target == nullptr || !isParentOf(target)) return juce::String{};
        for (auto* c = target; c != nullptr && c != this; c = c->getParentComponent())
            if (auto* hint = dynamic_cast<juce::TooltipClient*>(c)) {
                const auto line = hint->getTooltip().upToFirstOccurrenceOf("\n", false, false).trim();
                if (line.isNotEmpty()) return line.substring(0, 128);
            }
        return juce::String{};
    };
    auto help = shortHint(juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse());
    if (help.isEmpty()) help = shortHint(juce::Component::getCurrentlyFocusedComponent());
    notice.setText(help, juce::dontSendNotification);
}

void Editor::setNotice(const juce::String& message, int ticks, NoticeKind kind)
{
    noticeKind = kind;
    noticeSlider = nullptr;
    if (processor.generatedMediaRecovery()) {
        notice.setText(libraryRecoveryNotice, juce::dontSendNotification);
        noticeTicks = 0;
    } else if (processor.midiLearnTarget() >= 0) {
        notice.setText("MIDI Learn / move a CC", juce::dontSendNotification);
        noticeTicks = 0;
    } else {
        notice.setText(message, juce::dontSendNotification);
        noticeTicks = ticks;
    }
}

void Editor::showControlValue(const juce::String& name, const juce::String& value)
{
    constexpr int adjustmentTicks = 9;
    setNotice(name + " / " + value, adjustmentTicks);
}

void Editor::showControlValue(const juce::String& name, juce::Slider& slider)
{
    showControlValue(name, slider.getTextFromValue(slider.getValue()));
    noticeSlider = &slider;
}

void Editor::saveProgram()
{
    if (!saveProgramPanel->isVisible()) finishProgramSave(processor.saveCurrentUserPreset());
}

void Editor::showSaveProgramMenu()
{
    juce::PopupMenu menu;
    menu.addItem(1, juce::String::fromUTF8("Save As\xe2\x80\xa6"));
    const auto generation = processor.programGeneration();
    juce::Component::SafePointer<Editor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&saveButton).withParentComponent(this),
        [safe, generation](int choice) {
            if (safe == nullptr || safe->closing) return;
            if (choice == 1 && safe->processor.programGeneration() == generation) safe->showSaveProgramPanel();
            else safe->restorePerformanceFocus();
        });
}

void Editor::showSaveProgramPanel(const juce::String& message, ProgramSaveMode mode)
{
    presetBrowser->close();
    releaseTypingKeys();
    saveProgramPanel->open(message, mode);
}

void Editor::closeSaveProgramPanel()
{
    if (!saveProgramPanel || !saveProgramPanel->isVisible()) return;
    saveProgramPanel->setVisible(false);
    restorePerformanceFocus();
}

void Editor::finishProgramSave(Processor::ProgramSaveResult result)
{
    using Result = Processor::ProgramSaveResult;
    switch (result) {
        case Result::saved:
            closeSaveProgramPanel();
            programName.setText(processor.programName(), false);
            presetBrowser->savedUserProgram();
            setNotice("Saved / " + processor.programName());
            break;
        case Result::needsNewFile:
            if (saveProgramPanel->isVisible() && saveProgramPanel->isUpdating()) {
                saveProgramPanel->offerCopy("Save a copy to keep your note.");
                break;
            }
            showSaveProgramPanel();
            break;
        case Result::fileChanged:
            if (saveProgramPanel->isVisible() && saveProgramPanel->isUpdating())
                saveProgramPanel->offerCopy("Preset file changed or moved. Save a copy.");
            else showSaveProgramPanel("Preset file changed or moved. Save a copy.");
            break;
        case Result::alreadyExists:
            saveProgramPanel->setMessage("Name already in use. Choose another name.");
            break;
        case Result::failed:
            if (saveProgramPanel->isVisible()) saveProgramPanel->setMessage("Could not save the preset.");
            else setNotice("Could not save the preset");
            break;
        case Result::programChanged:
            closeSaveProgramPanel();
            break;
    }
}

void Editor::chooseProgramSaveLocation()
{
    auto& panel = *saveProgramPanel;
    if (!panel.isCurrent() || !panel.validName()) return;
    auto folder = panel.selectedFolder();
    if (!folder.isDirectory()) folder = presets::documents();
    chooser = std::make_unique<juce::FileChooser>("Save as User preset",
        folder.getChildFile(panel.fileStem() + ".qndprogram"), "*.qndprogram", true, false, this);
    juce::Component::SafePointer<Editor> safe(this);
    const auto name = panel.presetName();
    const auto note = panel.presetPlayingNote();
    const auto generation = panel.generation;
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe, name, note, generation](const juce::FileChooser& selection) {
            if (safe == nullptr || safe->closing || !safe->saveProgramPanel->isVisible()
                || safe->saveProgramPanel->generation != generation) return;
            const auto file = selection.getResult();
            if (file == juce::File()) return;
            safe->finishProgramSave(safe->processor.saveUserPresetAs(file.withFileExtension(".qndprogram"),
                                                                   name, generation, note));
        });
}

void Editor::chooseProgram()
{
    closeSaveProgramPanel();
    auto folder = presets::userProgramFolder();
    if (!folder.isDirectory()) folder = presets::documents();
    chooser = std::make_unique<juce::FileChooser>("Load QnD program", folder, "*.qndprogram", true, false, this);
    juce::Component::SafePointer<Editor> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe](const juce::FileChooser& selection) {
            if (safe == nullptr || safe->closing) return;
            const auto file = selection.getResult();
            if (file == juce::File()) { safe->restorePerformanceFocus(); return; }
            const bool loaded = safe->processor.loadProgram(file, true);
            if (loaded) {
                safe->presetBrowser->newProgram();
                safe->programName.setText(safe->processor.programName(), false);
                safe->refreshState();
            }
            safe->setNotice(loaded ? "Loaded / " + safe->processor.programName() : "This program could not be loaded");
            safe->restorePerformanceFocus();
    });
}

void Editor::chooseLibraryCache()
{
    if (!libraryPicker) libraryPicker = std::make_unique<LibraryPicker>();
    if (libraryPicker->search.valid() || libraryPicker->selection.valid()) return;
    if (processor.libraryWorkInProgress()) {
        showLibraryPickerMessage(juce::MessageBoxIconType::InfoIcon, "A library check is still running.");
        return;
    }

    auto start = libraryPicker->cache;
    const auto active = processor.activeMediaFolder();
    if (!start.isDirectory() && processor.generatedMediaMode() && active != juce::File())
        start = active.getParentDirectory();
    if (!start.isDirectory())
        start = juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory)
                    .getChildFile("Gehenna2035/ROMneziaQnD/Assets");
    if (!start.isDirectory()) start = juce::File::getSpecialLocation(juce::File::userHomeDirectory);

    releaseTypingKeys();
    chooser = std::make_unique<juce::FileChooser>("Choose the cache folder containing your prepared libraries",
        start, "*", true, false, this);
    juce::Component::SafePointer<Editor> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe](const juce::FileChooser& choice) {
            if (safe == nullptr || safe->closing) return;
            const auto cache = choice.getResult();
            if (cache == juce::File()) {
                safe->restorePerformanceFocus();
                return;
            }
            safe->libraryPicker->cache = cache;
            try {
                auto& search = safe->libraryPicker->search;
                search = safe->processor.startLibraryWork([cache] { return findPreparedLibraries(cache); });
                if (!search.valid()) safe->showLibraryPickerMessage(juce::MessageBoxIconType::InfoIcon, "A library check is still running.");
            } catch (const std::exception&) {
                safe->showLibraryPickerMessage(juce::MessageBoxIconType::WarningIcon, "Could not start the library search.");
            }
        });
}

void Editor::showLibraryPickerMessage(juce::MessageBoxIconType icon, const juce::String& message,
                                      const juce::String& title)
{
    const auto safe = juce::Component::SafePointer<Editor>(this);
    libraryPicker->message = juce::AlertWindow::showScopedAsync(juce::MessageBoxOptions()
        .withIconType(icon).withTitle(title).withMessage(message)
        .withButton("OK").withAssociatedComponent(this), [safe](int) {
            if (safe != nullptr && !safe->closing) safe->restorePerformanceFocus();
        });
}

bool Editor::updateLibraryPicker()
{
    if (!libraryPicker) return false;
    auto& search = libraryPicker->search;
    auto& selection = libraryPicker->selection;
    if (!search.valid() && !selection.valid()) return false;

    // Poll on the editor timer. The worker never calls into the host or UI.
    constexpr auto noWait = std::chrono::seconds(0);
    if (search.valid() ? search.wait_for(noWait) != std::future_status::ready
                       : selection.wait_for(noWait) != std::future_status::ready) return true;

    try {
        if (search.valid()) {
            auto choices = search.get();
            if (choices.empty()) {
                showLibraryPickerMessage(juce::MessageBoxIconType::InfoIcon,
                    "No prepared libraries found. Choose the cache folder that contains your completed libraries, "
                    "or a library folder with library-receipt.json inside.");
                return false;
            }

            juce::PopupMenu menu;
            menu.addSectionHeader("Choose a prepared library");
            const auto active = processor.activeMediaFolder();
            for (size_t index = 0; index < choices.size(); ++index)
                menu.addItem(int(index) + 1, choices[index].label, true, choices[index].folder == active);
            const auto safe = juce::Component::SafePointer<Editor>(this);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&settingsButton).withParentComponent(this),
                [safe, choices = std::move(choices)](int action) {
                    if (safe == nullptr || safe->closing) return;
                    if (action <= 0 || size_t(action) > choices.size()) {
                        safe->restorePerformanceFocus();
                        return;
                    }
                    auto& work = safe->libraryPicker->selection;
                    if (work.valid()) return;
                    try {
                        const auto folder = choices[size_t(action - 1)].folder;
                        const auto progress = safe->libraryPicker->selectionProgress;
                        progress->store(0, std::memory_order_relaxed);
                        work = safe->processor.startLibraryWork([folder, progress] {
                            return Processor::selectPreparedLibrary(folder, progress.get());
                        });
                        if (!work.valid()) safe->showLibraryPickerMessage(juce::MessageBoxIconType::InfoIcon, "A library check is still running.");
                    } catch (const std::exception&) {
                        safe->showLibraryPickerMessage(juce::MessageBoxIconType::WarningIcon, "Could not start the library check.");
                    }
                });
        } else {
            const auto result = selection.get();
            if (result.wasOk()) {
                const bool standalone = processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone;
                setNotice(standalone ? "Library selected (100%). Reopen QnD to apply."
                                     : "Library selected (100%). Reload the plug-in to apply.", 30);
                const auto* message = standalone
                    ? "Quit and reopen QnD to use this library."
                    : "Reload the plug-in to use this library. Save, close, and reopen your DAW project.";
                showLibraryPickerMessage(juce::MessageBoxIconType::InfoIcon, message, "Library selected");
            } else {
                showLibraryPickerMessage(juce::MessageBoxIconType::WarningIcon, result.getErrorMessage());
            }
        }
    } catch (const std::exception&) {
        showLibraryPickerMessage(juce::MessageBoxIconType::WarningIcon, "Could not read the sound library.");
    }
    return false;
}

void Editor::chooseOriginalMedia()
{
    if (processor.generatedMediaMode()) return;
    chooser = std::make_unique<juce::FileChooser>("Choose the folder containing the original sound files",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory), "");
    juce::Component::SafePointer<Editor> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safe](const juce::FileChooser& selection) {
            if (safe == nullptr) return;
            const auto folder = selection.getResult();
            if (folder == juce::File()) {
                safe->restorePerformanceFocus();
                return;
            }
            const bool loaded = safe->processor.loadMediaFolder(folder);
            safe->rebuildFilters(-1);
            safe->refreshState();
            safe->setNotice(loaded ? "Media folder connected" : "No supported media found in this folder");
            safe->restorePerformanceFocus();
        });
}
}
