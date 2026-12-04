#pragma once
#include "PluginProcessor.h"
#include "PatchControls.h"
#include "PatchBrowserModel.h"

namespace qnd {
class Editor final : public juce::AudioProcessorEditor,
                     public juce::DragAndDropContainer,
                     private juce::Timer,
                     private juce::Slider::Listener {
public:
    explicit Editor(Processor&);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress&) override;
    bool keyStateChanged(bool) override;

private:
    class RackLookAndFeel;
    class BrowserModel;
    class PresetBrowser;
    class SaveProgramPanel;
    class SettingsPanel;
    class LayerRow;
    class MasterSlot;
    class EffectDetailsButton;
    class EffectPowerButton;
    class LayerEffectCard;
    class EffectParameterRow;
    class ShapeControl;
    class PerformanceWheel;
    class PerformancePedal;
    class InstrumentKeyboard;
    class OutputConsoleMeter;
    class MasterOrnament;
    class AboutWordmark final : public juce::TextButton {
    public:
        bool hitTest(int x, int y) override;
        void paintButton(juce::Graphics&, bool over, bool down) override;
    };
    class SaveButton final : public juce::TextButton {
    public:
        std::function<void()> onMenu;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        bool keyPressed(const juce::KeyPress&) override;
    private:
        bool menuGesture = false;
    };
    class MasterGainControl final : public juce::Slider {
    public:
        std::function<void()> onGestureEnd;
        void cancelStudy76Gesture();
        bool hitTest(int x, int y) override;
        double valueToProportionOfLength(double value) override;
        void mouseDown(const juce::MouseEvent&) override;
        void mouseDrag(const juce::MouseEvent&) override;
        void mouseUp(const juce::MouseEvent&) override;
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        bool keyPressed(const juce::KeyPress&) override;
        void focusLost(FocusChangeType) override;
    private:
        bool armed = false;
        double startGain = 0.0;
    };
    class LimiterControl final : public juce::Slider {
    public:
        int study76Index() const;
        void setStudy76Index(int);
        void stepStudy76(int direction) { setStudy76Index(study76Index() + direction); }
        bool isStudy76() const { return bool(getProperties()["qnd.study76"]); }
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        bool hitTest(int x,int y) override {
            if(bool(getProperties()["qnd.instrumentStrip"])&&y<27&&x<52)return false;
            return juce::Slider::hitTest(x,y);
        }
        double valueToProportionOfLength(double value) override {
            if(!bool(getProperties()["qnd.instrumentStrip"]))return juce::Slider::valueToProportionOfLength(value);
            const double enabledStart=18./double(juce::jmax(19,getWidth()-22));
            return value<0.?0.:enabledStart+(1.-enabledStart)*juce::jlimit(0.,22.,value)/22.;
        }
        double proportionOfLengthToValue(double proportion) override {
            if(!bool(getProperties()["qnd.instrumentStrip"]))return juce::Slider::proportionOfLengthToValue(proportion);
            const double enabledStart=18./double(juce::jmax(19,getWidth()-22));
            if(proportion<enabledStart*.5)return -1.;
            if(proportion<enabledStart)return 0.;
            return juce::jlimit(0.,22.,22.*(proportion-enabledStart)/(1.-enabledStart));
        }
        double snapValue(double attemptedValue, DragMode) override {
            return attemptedValue < -.5 ? -1. : juce::jmax(0., attemptedValue);
        }
        bool keyPressed(const juce::KeyPress& key) override {
            if(!key.getModifiers().isAnyModifierKeyDown()){
                const bool increase=key==juce::KeyPress::rightKey||key==juce::KeyPress::upKey;
                const bool decrease=key==juce::KeyPress::leftKey||key==juce::KeyPress::downKey;
                if (isStudy76() && (increase || decrease)) {
                    stepStudy76(increase ? 1 : -1);
                    return true;
                }
                if(increase&&getValue()<0.){setValue(0.,juce::sendNotificationSync);return true;}
                if(decrease&&getValue()<=0.){setValue(-1.,juce::sendNotificationSync);return true;}
            }
            return juce::Slider::keyPressed(key);
        }
    };
    class LimiterReset final : public juce::TextButton {
    public:
        explicit LimiterReset(const juce::String& title="LIM") : juce::TextButton(title) {}
        void mouseDoubleClick(const juce::MouseEvent& event) override {
            if (event.mods.isLeftButtonDown()) triggerClick();
        }
        void mouseDown(const juce::MouseEvent&) override {}
        void mouseUp(const juce::MouseEvent&) override {}
    };
    class LibraryPicker;
    class CompatibilityButton;
    class DetailsPanel;
    class ShimmerPanel;
    void showShimmerControls(int slot);
    void showLayerEffectDetails(int effect);
    void closeShimmerControls();
    void moveLayerEffectCard(int fromFamily,int toFamily,uint64_t layerToken,uint64_t generation);
    void moveMasterEffectCard(int fromCard,int toCard,uint64_t generation);
    juce::String layerEffectModelLabel(int layer,int family) const;
    void layoutEffectCards();
    void showAbout(juce::Button& opener);
    void showDebugReport();
    void showDetails(bool browserSound);
    void showLibraryDetails();
    void timerCallback() override;
    void rebuildFilters(int changedStage);
    void updateResults();
    void syncBrowserSelection(bool force = false);
    void updateCompatibilityButton();
    void refreshState();
    void selectLayer(int);
    void loadPatch(int patchIndex, int targetLayer);
    bool assignPatchPreservingEffectDetails(int patchIndex, int targetLayer);
    void chooseProgram();
    void saveProgram();
    void showSaveProgramMenu();
    enum class ProgramSaveMode { saveAs, editNoteCopy, editNoteUpdate };
    void showSaveProgramPanel(const juce::String& message = {}, ProgramSaveMode mode = ProgramSaveMode::saveAs);
    void closeSaveProgramPanel();
    void chooseProgramSaveLocation();
    void finishProgramSave(Processor::ProgramSaveResult);
    void chooseLibraryCache();
    void chooseOriginalMedia();
    bool updateLibraryPicker();
    void showLibraryPickerMessage(juce::MessageBoxIconType, const juce::String& message,
                                  const juce::String& title = "Sound library");
    enum class NoticeKind { ordinary, midiLearn, selectedLayer };
    void setNotice(const juce::String&, int ticks = 48, NoticeKind = NoticeKind::ordinary);
    void showControlValue(const juce::String& name, const juce::String& value);
    void showControlValue(const juce::String& name, juce::Slider&);
    int midiTargetFor(const juce::Component*) const noexcept;
    void sliderValueChanged(juce::Slider*) override {}
    void sliderDragStarted(juce::Slider*) override;
    void sliderDragEnded(juce::Slider*) override;
    void beginHostGesture(juce::Component&, int target);
    void endHostGestures(juce::Component* within = nullptr);
    void notifyHostEdit(int target);
    void notifyHostEdit(const juce::Component& control) { notifyHostEdit(midiTargetFor(&control)); }
    void notifyLayerRackEdit(int layer, int family, const Processor::LayerView& previous);
    void notifyPatchShapeEdit(int layer, const PatchShape& previous);
    void notifyDrenchedEdit(int slot, const std::array<float, shimmerControlCount>& previous);
    juce::String midiTooltip(const juce::String&, int) const;
    void updateMidiLearnTooltips();
    void showMidiLearnMenu(int target, juce::Point<int> screenPosition);
    void finishMidiLearnMenu(int target, int choice);
    void showSettings();
    void closeSettings();
    void configureSlider(juce::Slider&, const juce::String&, double, double, double,
                         const juce::String& suffix = {});
    bool computerKeyboardAllowed() const;
    void restorePerformanceFocus();
    bool updateTypingKeys();
    void releaseTypingKeys();
    void cancelMomentaryPerformance();
    void focusLost(FocusChangeType) override;
    void focusOfChildComponentChanged(FocusChangeType) override;

    Processor& processor;
    PatchBrowserModel patchBrowser;
    std::unique_ptr<RackLookAndFeel> theme;
    std::unique_ptr<BrowserModel> browserModel;
    juce::ListBox browser;
    juce::TextEditor search, programName;
    juce::TextButton clearToneSearch {"Clear text"};
    std::array<juce::ComboBox, 2> filters;
    struct VersionPlaque final : juce::Label {
        void paint(juce::Graphics&) override;
    };
    VersionPlaque versionBadge;
    juce::Label resultCount, selectedName, notice, layerHeading, outputLevel, outputReduction, programDirty;
    struct MasterCornerOverlay final : juce::Component {
        void paint(juce::Graphics&) override;
    };
    juce::Component masterPanelFrame, performancePanelFrame, masterRailFrame;
    MasterCornerOverlay masterCorners;
    juce::String displayedLibraryStatus;
    juce::TextButton newButton, loadButton, settingsButton;
    SaveButton saveButton;
    AboutWordmark aboutWordmark;
    juce::TextButton previousProgramButton {""}, nextProgramButton {""}, presetsButton {""};
    std::unique_ptr<PresetBrowser> presetBrowser;
    std::unique_ptr<SaveProgramPanel> saveProgramPanel;
    std::unique_ptr<SettingsPanel> settingsPanel;
    std::unique_ptr<CompatibilityButton> compatibilityButton;
    juce::TextButton panicButton {"MP"};
    juce::TextButton debugButton {"DBG"};
    LimiterControl limiterControl;
    LimiterControl ampControl;
    juce::TextButton limiterLower {"<"}, limiterRaise {">"};
    juce::TextButton ampLower {"<"}, ampRaise {">"};
    LimiterReset limiterReset;
    LimiterReset ampReset {"AMP"};
    juce::TextButton shapeOriginal {"Original"};
    juce::TextButton shapeDetails {"Details"}, browserDetails {"Details"};
    std::unique_ptr<juce::Component> aboutPanel;
    std::unique_ptr<juce::Component> debugPanel;
    std::unique_ptr<DetailsPanel> detailsPanel;
    std::unique_ptr<ShimmerPanel> shimmerPanel;
    int editingMasterSlot=-1;
    int editingLayerIndex=-1, editingLayerEffect=-1;
    std::array<std::unique_ptr<LayerRow>, Processor::layerCount> rows;
    MasterGainControl masterGain;
    std::array<juce::Slider, layerRackFamilyCount> layerEffects;
    std::array<std::unique_ptr<EffectDetailsButton>, layerRackFamilyCount> layerEffectDetails;
    std::array<std::unique_ptr<LayerEffectCard>, layerRackFamilyCount> layerEffectCards;
    std::array<std::unique_ptr<MasterSlot>, 4> masterSlots;
    std::array<std::unique_ptr<ShapeControl>, patchControlCount> shapeControls;
    PatchControlProfile selectedControlProfile;
    std::unique_ptr<PerformanceWheel> pitchWheel, modWheel;
    std::unique_ptr<PerformancePedal> sustainPedal, sostenutoPedal;
    std::unique_ptr<InstrumentKeyboard> keyboard;
    std::unique_ptr<OutputConsoleMeter> outputMeter;
    std::unique_ptr<MasterOrnament> masterOrnament;
    juce::TooltipWindow tooltips;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<LibraryPicker> libraryPicker;
    std::vector<int> results;
    juce::Rectangle<int> browserPanel, rackPanel, shapePanel, backendPanel, masterPanel;
    juce::Rectangle<int> tvaArea, tvfArea;
    juce::Rectangle<int> rackListArea;
    juce::Rectangle<int> performancePanel, keyboardFrame, masterRailPanel, infoStripArea;
    std::array<juce::Rectangle<int>, layerRackFamilyCount> backendCells;
    int selectedLayer = 0;
    int displayedBrowserPatch = -2;
    unsigned displayedRevision = ~0u;
    uint64_t displayedMidiRevision = ~uint64_t(0);
    int noticeTicks = 0;
    NoticeKind noticeKind = NoticeKind::ordinary;
    juce::Component::SafePointer<juce::Slider> noticeSlider;
    double meterUpdateTime = 0.0;
    unsigned performanceTicks = 0;
    struct HostGesture {
        juce::Component::SafePointer<juce::Component> control;
        int target;
    };
    std::vector<HostGesture> hostGestures;
    std::array<bool, 17> typingKeys {};
    std::array<bool, 17> blockedTypingKeys {};
    bool refreshing = false;
    bool layoutReady = false;
    bool closing = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Editor)
};
}
