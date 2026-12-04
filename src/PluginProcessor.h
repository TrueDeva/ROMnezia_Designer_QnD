#pragma once
#include "ConsoleMeterState.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "BackendLibrary.h"
#include "BackendEffects.h"
#include "DebugCapture.h"
#include "DebugReport.h"
#include "ShimmerControls.h"
#include "EffectsRackControls.h"
#include "EffectSignal.h"
#include "PresetNavigation.h"
#include "ProgramOutputEnvelope.h"
#include "MidiControlBinding.h"
#include "MiniLabProfiles.h"
#include "HostParameters.h"
#include <array>
#include <atomic>
#include <bit>
#include <future>
#include <mutex>
#include <type_traits>
#include <utility>

namespace qnd {
namespace presets { struct Preset; }
class Processor final : public juce::AudioProcessor, private juce::MidiKeyboardState::Listener, private juce::Timer {
public:
    static constexpr int layerCount = 8, effectCount = 4;
    static constexpr int layerTransposeLimit = 60;
    static constexpr float masterGainMinimumDb = -132.f, masterGainMaximumDb = 20.f;
    static constexpr float legacyMasterGainMinimumDb = -60.f;
    static constexpr float masterGainDefaultDb = -24.f, masterAmpDefaultDb = 24.f, masterAmpMaximumDb = 48.f;
    static constexpr int midiLayerTargetCount = 3 + effectCount + int(patchControlCount);
    static constexpr int midiMasterTargetBase = layerCount * midiLayerTargetCount;
    static constexpr int midiTargetMasterTypeBase = midiMasterTargetBase + 1 + effectCount;
    static constexpr int midiTargetLayerMuteBase = midiTargetMasterTypeBase + effectCount;
    static constexpr int midiTargetLayerSoloBase = midiTargetLayerMuteBase + layerCount;
    // Appended after the original target layout so existing MIDI Learn CC
    // assignments remain stable when velocity curves are introduced.
    static constexpr int midiTargetLayerVelocityBase = midiTargetLayerSoloBase + layerCount;
    static constexpr int midiTargetLayerPolarityBase = midiTargetLayerVelocityBase + layerCount;
    static constexpr int midiTargetShimmerBase = midiTargetLayerPolarityBase + layerCount;
    static constexpr int midiTargetLayerRackBase = midiTargetShimmerBase + effectCount * shimmerControlCount;
    static constexpr int midiTargetMasterRackBase = midiTargetLayerRackBase + layerCount * layerRackMidiControlCount;
    static constexpr int midiTargetLegacyCount = midiTargetMasterRackBase + effectCount * legacyMasterRackControlCount;
    static constexpr int tapeWarbleMidiControlCount = 5; // Amount, profile, bypass, Speed, Tolerance.
    static constexpr int midiTargetTapeWarbleBase = midiTargetLegacyCount;
    static constexpr int midiTargetPreOctaverCount = midiTargetTapeWarbleBase + layerCount * tapeWarbleMidiControlCount;
    static constexpr int octaverMidiControlCount = 3; // Amount, recipe, bypass; append-only IDs.
    static constexpr int midiTargetOctaverBase = midiTargetPreOctaverCount;
    static constexpr int midiTargetPreChorusReturnCount = midiTargetOctaverBase + layerCount * octaverMidiControlCount;
    static constexpr int midiTargetOriginalChorusReturnBase = midiTargetPreChorusReturnCount;
    static constexpr int midiTargetPreLimiterCount = midiTargetOriginalChorusReturnBase + layerCount;
    static constexpr int midiTargetPreAmpCount = midiTargetPreLimiterCount + 1;
    static constexpr int midiTargetCount = midiTargetPreAmpCount + 1;
    static constexpr int midiTargetSelectedLayerBase = midiTargetCount + int(presets::MidiAction::count);
    static constexpr int midiTargetMasterEqBase = midiTargetSelectedLayerBase + int(midi::LayerControl::count);
    static constexpr int masterEqMidiStride = 1 + masterEqControlCount;
    static constexpr int midiLearnTargetCount = midiTargetMasterEqBase + effectCount * masterEqMidiStride;
    static constexpr bool isMasterEqMidiTarget(int id) noexcept {
        return id>=midiTargetMasterEqBase&&id<midiLearnTargetCount;
    }
    static constexpr bool isFixedMidiTarget(int id) noexcept {
        return (id>=0&&id<midiTargetCount)||isMasterEqMidiTarget(id);
    }
    // Append only: saved programs and learned controller laws use these IDs.
    enum MasterEffect { off, reverb, chorus, phaser, compressor,
        canvasRoom1, canvasRoom2, canvasRoom3, canvasHall1, canvasHall2,
        canvasPlate, canvasDelay, canvasPanningDelay, canvasMovingHall,
        psxRoom, psxStudioA, psxStudioB, psxStudioC, psxHall, psxSpace, psxEcho, psxDelay, psxPipe,
        lushHall, lushShimmer, dmsynthWin98Default, boundedShimmer, longHall, fetCompressor, masterGraphicEq=masterGraphicEqType, masterParametricEq=masterParametricEqType };
    static constexpr int masterEffectMaximum = masterParametricEq;
    struct LayerView {
        int patch = -1;
        float gain = 0.0f, pan = 0.0f, velocityCurve = 0.0f;
        int transpose = 0;
        bool mute = false, solo = false, polarityInverted = false;
        std::array<float, 4> effects {};
        float tapeWarbleAmount = 0.f, octaverAmount = 0.f;
        bool legacyPitchControls = false;
        PatchShape shape;
        LayerEffectsState rack;
        unsigned rackInitialized=0;
    };
    Processor();
    explicit Processor(std::optional<std::filesystem::path> generatedRoot);
    ~Processor() override;
    const juce::String getName() const override { return QND_HOST_PLUGIN_NAME; }
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // SC55 native release quantization can reach ~524.3 s; allow effect settling.
    double getTailLengthSeconds() const override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override;
    void changeProgramName(int, const juce::String&) override;
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    const std::vector<Patch>& patches() const { return library_.patches(); }
    juce::String libraryStatus() const;
    bool generatedMediaMode() const noexcept { return library_.generatedMode(); }
    bool generatedMediaRecovery() const noexcept {
        return library_.generatedMode() && !library_.generatedMediaReady();
    }
    bool loadMediaFolder(const juce::File&);
    // Verifies a prepared package off the audio thread and selects it for new instances.
    static juce::Result selectPreparedLibrary(const juce::File& folder, std::atomic<int>* progress = nullptr);
    bool libraryWorkInProgress() const;
    template <typename Work>
    auto startLibraryWork(Work work) -> std::future<std::invoke_result_t<Work>>
    {
        if (libraryWorkInProgress()) return {};
        std::packaged_task<std::invoke_result_t<Work>()> task(std::move(work));
        auto result = task.get_future();
        // The result can be discarded with the editor. The processor owns
        // the async worker and joins it before the plug-in can unload.
        libraryWorker_ = std::async(std::launch::async, [task = std::move(task)]() mutable { task(); });
        return result;
    }
    juce::File activeMediaFolder() const;
    LayerView layer(int) const;
    // Transient editor targets. Follow layer movement, expire on replacement,
    // Clear, Init or successful restore. Never enter saved state or MIDI IDs.
    uint64_t layerIdentity(int) const noexcept;
    int findLayerIdentity(uint64_t) const noexcept;
    uint64_t programGeneration() const noexcept { return programGeneration_.load(std::memory_order_acquire); }
    bool assignPatch(int slot, int patchIndex);
    void clearLayer(int);
    void moveLayer(int from, int to);
    void setLayerGain(int, float);
    void setLayerPan(int, float);
    void setLayerTranspose(int, int);
    void setLayerVelocityCurve(int, float);
    void setLayerMute(int, bool);
    void setLayerSolo(int, bool);
    void setLayerPolarity(int, bool inverted);
    void setLayerEffect(int layer, int effect, float amount);
    PatchControlProfile patchControlProfile(int layer) const;
    void setPatchControl(int layer,int control,float amount);
    void resetPatchControls(int layer);
    void setMasterEffect(int slot, int type);
    int masterEffect(int slot) const;
    void setMasterAmount(int slot, float amount);
    float masterAmount(int slot) const;
    std::array<float,shimmerControlCount> masterShimmerControls(int slot) const noexcept;
    void setMasterShimmerControl(int slot,int control,float value) noexcept;
    void resetMasterShimmerCharacter(int slot) noexcept;
    // Details callbacks run on the control thread. Serialize their target check
    // with host restoration; never call these guarded helpers from processBlock.
    bool setMasterEffectForProgram(uint64_t generation,int slot,int type);
    bool setMasterShimmerControlForProgram(uint64_t generation,int slot,int control,float value);
    bool resetMasterShimmerCharacterForProgram(uint64_t generation,int slot);
    LayerEffectsState layerEffectsState(int layer) const noexcept;
    MasterEffectsState masterEffectsState(int slot) const noexcept;
    EffectSignalSnapshot effectSignalForLayer(int layer,int family) const noexcept;
    EffectSignalSnapshot effectSignalForMaster(int slot) const noexcept;
    std::array<int,4> masterEffectsOrder() const noexcept;
    bool setLayerRackControlForProgram(uint64_t generation,uint64_t layerToken,int control,float value);
    bool setMasterRackControlForProgram(uint64_t generation,int slot,int control,float value);
    bool moveLayerEffectForProgram(uint64_t generation,uint64_t layerToken,int family,int beforeFamily);
    bool moveMasterEffectForProgram(uint64_t generation,int slot,int beforeSlot);
    bool layerEffectModelAvailable(int family,int model) const noexcept;
    bool masterEffectModelAvailable(int type) const noexcept;
    bool modelAutomationPreparationEnabled() const noexcept { return modelAutomationPreparationEnabled_.load(std::memory_order_acquire); }
    bool modelAutomationPreparationReady() const noexcept { return modelAutomationPreparationReady_.load(std::memory_order_acquire); }
    bool canChangeModelAutomationPreparation() const noexcept { return !modelAutomationTransportPlaying_.load(std::memory_order_acquire); }
    void setModelAutomationPreparationEnabled(bool);
    bool effectsPreparationPending() const noexcept { return effectsDirty_.load(std::memory_order_acquire)||effectsApplying_.load(std::memory_order_acquire); }
    double effectsHostBpm() const noexcept { return effectsHostBpm_.load(); }
    float masterFetReduction(int slot) const noexcept { return slot>=0&&slot<4?masterFetReduction_[slot].load():0.f; }
    float masterFetChannelReduction(int slot,int channel) const noexcept {return slot>=0&&slot<4&&channel>=0&&channel<2?masterFetChannelReduction_[slot][channel].load():0.f;}
    // Control thread, also available to headless hosts/tests without a GUI timer.
    void preparePendingEffects();
    void setMasterGain(float db);
    float masterGain() const;
    void setMasterAmp(float db);
    float masterAmp() const;
    void setOutputLimiterEnabled(bool);
    bool outputLimiterEnabled() const noexcept { return outputLimiterEnabled_.load(std::memory_order_relaxed); }
    void setOutputLimiterThresholdDb(float);
    float outputLimiterThresholdDb() const noexcept {return outputLimiterThresholdDb_.load(std::memory_order_relaxed);}
    float masterGainMidiMaximumDb() const noexcept;
    static constexpr int midiTargetLayerGain(int layer) noexcept { return layer * midiLayerTargetCount; }
    static constexpr int midiTargetLayerPan(int layer) noexcept { return midiTargetLayerGain(layer) + 1; }
    static constexpr int midiTargetLayerTranspose(int layer) noexcept { return midiTargetLayerGain(layer) + 2; }
    static constexpr int midiTargetLayerEffect(int layer,int effect) noexcept {
        return midiTargetLayerGain(layer) + 3 + effect;
    }
    static constexpr int midiTargetLayerShape(int layer,int control) noexcept {
        return midiTargetLayerGain(layer) + 3 + effectCount + control;
    }
    static constexpr int midiTargetMasterGain() noexcept { return midiMasterTargetBase; }
    static constexpr int midiTargetMasterAmount(int slot) noexcept { return midiMasterTargetBase + 1 + slot; }
    static constexpr int midiTargetMasterType(int slot) noexcept { return midiTargetMasterTypeBase + slot; }
    static constexpr int midiTargetLayerMute(int layer) noexcept { return midiTargetLayerMuteBase + layer; }
    static constexpr int midiTargetLayerSolo(int layer) noexcept { return midiTargetLayerSoloBase + layer; }
    static constexpr int midiTargetLayerVelocity(int layer) noexcept { return midiTargetLayerVelocityBase + layer; }
    static constexpr int midiTargetLayerPolarity(int layer) noexcept { return midiTargetLayerPolarityBase + layer; }
    static constexpr int midiTargetShimmer(int slot,int control) noexcept { return midiTargetShimmerBase + slot*shimmerControlCount + control; }
    static constexpr int midiTargetLayerRack(int layer,int control) noexcept { return midiTargetLayerRackBase + layer*layerRackMidiControlCount + control; }
    static constexpr int midiTargetMasterEqModel(int slot) noexcept {
        return midiTargetMasterEqBase+slot*masterEqMidiStride;
    }
    static constexpr int midiTargetMasterRack(int slot,int control) noexcept {
        if(control>=masterEqOutputControl)return midiTargetMasterEqModel(slot)+1+control-masterEqOutputControl;
        return midiTargetMasterRackBase+slot*legacyMasterRackControlCount+control;
    }
    static constexpr int midiTargetLayerWarble(int layer,int control) noexcept { return midiTargetTapeWarbleBase + layer*tapeWarbleMidiControlCount + control; }
    static constexpr int midiTargetLayerOctaver(int layer,int control) noexcept { return midiTargetOctaverBase + layer*octaverMidiControlCount + control; }
    static constexpr int midiTargetOriginalChorusReturn(int layer) noexcept {return midiTargetOriginalChorusReturnBase+layer;}
    static constexpr int midiTargetLimiter() noexcept {return midiTargetPreLimiterCount;}
    static constexpr int midiTargetMasterAmp() noexcept {return midiTargetPreAmpCount;}
    static constexpr int hostTargetLimiterEnabled=1000, hostTargetPitchBend=1001, hostTargetModWheel=1002,
                         hostTargetSustain=1003, hostTargetSostenuto=1004;
    void beginHostParameterGesture(int);
    void endHostParameterGesture(int);
    void notifyHostParameterChanged(int);
    void notifyHostParameterChanged(int,float normalized);
    void notifyHostParameterEdit(int);
    void notifyHostParameterEdit(int,float normalized);
    void flushHostParameters() noexcept;
    static constexpr int midiTargetPresetAction(presets::MidiAction action) noexcept {
        return midiTargetCount + int(action);
    }
    static constexpr int midiTargetSelectedLayerControl(midi::LayerControl control) noexcept {
        return midiTargetSelectedLayerBase + int(control);
    }
    static int selectedLayerMidiTargetFor(int fixedTarget) noexcept;
    void setMidiSelectedLayer(int layer) noexcept;
    int midiSelectedLayer() const noexcept;
    midi::ControllerProfile midiControllerProfile() const noexcept;
    bool midiControllerProfileEnabled() const noexcept;
    void setMidiControllerProfile(midi::ControllerProfile, bool enabled) noexcept;
    std::optional<midi::LayerFeedback> takeSelectedLayerMidiFeedback() noexcept;
    midi::Binding midiBindingForTarget(int target) const noexcept;
    bool beginMidiLearn(int target) noexcept;
    bool beginMidiLearn(int target, midi::Encoding, midi::Takeover) noexcept;
    bool cancelMidiLearn() noexcept;
    void clearMidiLearn(int target) noexcept;
    int midiLearnTarget() const noexcept;
    int takeLearnedMidiCC() noexcept;
    int midiCCForTarget(int target) const noexcept;
    uint64_t midiMappingRevision() const noexcept { return midiMappingRevision_.load(std::memory_order_relaxed); }
    float outputPeak() const noexcept {return outputPeak_.load();}
    float takeOutputPeak() noexcept {return outputPeakHold_.exchange(0.f,std::memory_order_relaxed);}
    float outputVuDb() const noexcept {return outputVuDb_.load(std::memory_order_relaxed);}
    float limitingDb() const noexcept {return limitingDb_.load();}
    // Message-thread display consumes peaks retained between timer ticks.
    float takeLimitingPeakDb() noexcept {return limitingPeakDb_.exchange(0.f,std::memory_order_relaxed);}
    using ConsoleLevels = qnd::ConsoleLevels;
    // Passive atomic snapshots; maxima survive gaps between GUI timer ticks.
    ConsoleLevels takeConsoleLevels() noexcept;
    juce::String programName() const;
    juce::String programPlayingNote() const;
    void setProgramName(const juce::String&);
    bool saveProgram(const juce::File&);
    bool loadProgram(const juce::File&, bool asUserPreset = false);
    enum class ProgramSaveResult { saved, needsNewFile, fileChanged, alreadyExists, failed, programChanged };
    ProgramSaveResult saveCurrentUserPreset(std::optional<juce::String> playingNote = std::nullopt,
                                            std::optional<uint64_t> expectedGeneration = std::nullopt);
#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
    juce::Result excludeDesignerPreset(const juce::String& id);
#endif
    ProgramSaveResult saveUserPresetAs(const juce::File&, const juce::String& name, uint64_t expectedGeneration,
                                      std::optional<juce::String> playingNote = std::nullopt);
    bool isProgramDirty() const;
    void getProgramStateInformation(juce::MemoryBlock&) const;
    void openPresetBrowser();
    std::optional<presets::BrowserView> presetBrowserView(uint64_t observed = 0) const;
    void selectPresetBank(presets::Bank);
    void highlightPreset(int row);
    presets::LoadResult loadPreset(presets::Bank, const juce::String& id);
    presets::LoadResult stepPreset(int direction);
    // Control/message thread only. Never consumes meter holds or changes DSP.
    DebugSnapshot captureDebugState() const;
    void newProgram();
    void panic() noexcept;
    // Message-thread performance input; the fixed queue shares note/controller ordering.
    void panicFromUI();
    void setPitchWheel(int value) noexcept;
    void setModWheel(int value) noexcept;
    // Transient UI pedals share the performance queue. UI and external pedal
    // ownership are independent: releasing either cannot cancel the other.
    void setPerformancePedal(int controller, bool down, bool latched = false) noexcept;
    void releasePerformancePedals() noexcept;
    int performancePedalValue(int controller) const noexcept;
    uint32_t performancePedalActivity(int controller) const noexcept;
    bool performancePedalLatched(int controller) const noexcept;
    int pitchWheel() const noexcept { return displayedPitch_.load(std::memory_order_relaxed); }
    int modWheel() const noexcept { return displayedMod_.load(std::memory_order_relaxed); }
    bool externalNoteOn(int note) const noexcept {
        return note >= 0 && note < 128 && externalNotes_[size_t(note)].load(std::memory_order_relaxed) != 0;
    }
    juce::MidiKeyboardState keyboard;
    std::atomic<unsigned> revision { 0 };

private:
    std::future<void> libraryWorker_;
    struct LayerControl {
        std::atomic<int> patch {-1}, transpose {0};
        std::atomic<float> gain {0}, pan {0}, velocityCurve {0};
        std::atomic<bool> mute {false}, solo {false}, polarityInverted {false};
        std::array<std::atomic<float>,4> effects {};
        std::atomic<float> tapeWarbleAmount{0.f},octaverAmount{0.f};
        std::atomic<bool> legacyPitchControls{false};
        std::array<std::atomic<float>,patchControlCount> shape {};
        std::array<std::atomic<float>,layerRackControlCount> rack{};
        // Publish the value and its write count together to the audio thread.
        std::atomic<std::uint64_t> warbleSpeed{
            std::bit_cast<std::uint32_t>(layerRackDescriptors[warbleSpeedControl].defaultValue)};
        std::atomic<std::uint64_t> warbleTolerance{
            std::bit_cast<std::uint32_t>(layerRackDescriptors[warbleToleranceControl].defaultValue)};
        std::uint64_t setWarbleParameter(int control,float value,bool advanceRevision) noexcept;
        std::atomic<unsigned> rackOrder{181896},rackInitialized{0};
        std::atomic<unsigned> starterDeferred{0};
        std::atomic<bool> latencyReserved{false};
        std::atomic<bool> tapeWarbleLatencyReserved{false},blueLatencyReserved{false};
        bool canSelectPitchDefault(int family) const noexcept {
            const int offset = layerRackOffsets[size_t(family)];
            return patch.load() >= 0 && layerEffectModelOff(family, int(rack[offset].load()))
                && rack[offset + 1].load() == 0.f;
        }
        bool warbleStartsAtZero() const noexcept {
            return (starterDeferred.load() & (1u << 4)) || canSelectPitchDefault(4);
        }
    };
    struct Runtime;
    static bool editableMidiTarget(int,const Runtime&) noexcept;
    bool editableShimmerMidiTarget(int) const noexcept;
    bool editableRackMidiTarget(int) const noexcept;
    void setLayerRackControl(int layer,int control,float value,Runtime* runtime=nullptr,int frame=0) noexcept;
    void writeLayerEffectAmount(int layer,int family,float amount,bool allowAutoActivation=true) noexcept;
    void requestDeferredActivation(int layer,int family,float amount) noexcept;
    void setMasterRackControl(int slot,int control,float value) noexcept;
    void timerCallback() override { processPresetMidi(); serviceStoppedHostWrites(); preparePendingEffects(); refreshHostParameterReadback(); }
    void prepareEffectsLocked(Runtime&,bool initial=false);
    bool prepareModelAutomationResources(Runtime&);
    void notifyPublishedLatency();
    float mixCompensation(const Runtime&) const noexcept;
    void rebuildLocked();
    void storeLayer(int, const LayerView&);
    juce::ValueTree stateTree() const;
    bool restoreTree(const juce::ValueTree&, bool seedBuiltInRack = false);
    void checkpointProgram(const juce::String& fileDigest = {});
    ProgramSaveResult writeUserPresetLocked(const juce::File&, const juce::String& name, const juce::String& playingNote,
                                           bool update);
    float masterOutputGain() const noexcept;
    void updateMasterTrim(float value, bool amp) noexcept;
    static constexpr uint64_t packMasterTrim(float volume, float amp) noexcept {
        return uint64_t(std::bit_cast<uint32_t>(volume)) | (uint64_t(std::bit_cast<uint32_t>(amp)) << 32);
    }
    void handleNoteOn(juce::MidiKeyboardState*, int, int, float) override;
    void handleNoteOff(juce::MidiKeyboardState*, int, int, float) override;
    bool enqueueKeyboard(unsigned) noexcept;
    void resetConsoleLevels() noexcept;
    bool trackPerformance(unsigned& message, bool fromKeyboard) noexcept;
    void resetPerformance() noexcept;
    void resetPedals() noexcept;
    static constexpr int pedalIndex(int controller) noexcept {
        return controller == 64 ? 0 : controller == 66 ? 1 : -1;
    }
    // These flags never enter backend MIDI; they identify the queue's UI owner.
    static constexpr unsigned uiPedalFlag = 1u << 24;
    static constexpr unsigned hostPedalFlag = 1u << 25;
    static constexpr unsigned hostPerformanceFlag = 1u << 26;
    host::Parameter* hostParameterFor(int) const noexcept;
    float readHostParameter(host::Target) const noexcept;
    void enqueueHostParameter(host::Target,float) noexcept;
    void applyHostParameter(Runtime&,host::Target,float,bool allowAutoActivation) noexcept;
    void drainHostParameterWrites(Runtime&) noexcept;
    void serviceStoppedHostWrites(bool snapshot=false);
    void refreshHostParameterReadback();
    bool writePatchShape(Runtime&,int layer,size_t control,float value,bool normalized) noexcept;
    host::Registry hostParameters_{};
    std::array<std::atomic<uint64_t>,host::parameterCount> hostPending_{};
    std::atomic<uint32_t> hostStateEpoch_{1}, lastHostCallbackMs_{0};
    std::atomic<bool> hostWritePending_{false};
    std::atomic<bool> hostReadbackPending_{false};
    std::atomic_flag hostCallbackActive_ = ATOMIC_FLAG_INIT;
    std::array<std::atomic<unsigned>,4> hostPerformanceCommands_{};
    std::array<bool,2> hostPedals_{};
    bool applyMappedMidi(unsigned message, Runtime&,int frame, bool fromKeyboard) noexcept;
    bool applyPresetMidi(unsigned message, int learnedTarget) noexcept;
    bool applySelectedLayerMidi(unsigned message, Runtime&, bool learning) noexcept;
    bool applyLayerMidiValue(int layer, int local, float value, Runtime&) noexcept;
    void processPresetMidi();
    void scanPresetsLocked();
    presets::LoadResult loadPresetLocked(presets::Bank, const presets::Preset*);
    BackendLibrary library_;
    std::array<LayerControl,layerCount> layers_;
    std::array<std::atomic<uint64_t>,layerCount> layerIdentities_{};
    uint64_t nextLayerIdentity_=1; // Message/control thread under controlMutex_.
    std::atomic<uint64_t> programGeneration_{1};
    std::array<std::atomic<int>,effectCount> masterTypes_;
    std::array<std::atomic<float>,effectCount> masterAmounts_;
    std::array<std::array<std::atomic<float>,shimmerControlCount>,effectCount> masterShimmer_{};
    std::array<std::atomic<bool>,effectCount> shimmerInitialized_{};
    std::array<std::array<std::atomic<float>,masterRackControlCount>,effectCount> masterRack_{};
    std::array<std::atomic<bool>,effectCount> masterLatencyReserved_{};
    std::array<std::atomic<unsigned>,effectCount> masterRackInitialized_{};
    std::atomic<unsigned> masterOrder_{228};
    std::atomic<bool> effectsDirty_{false};
    std::atomic<bool> effectsApplying_{false};
    std::atomic<bool> modelAutomationPreparationEnabled_{false},modelAutomationPreparationReady_{false};
    std::atomic<bool> modelAutomationTransportPlaying_{false};
    int effectsPrewarmTarget_=-1; // controlMutex_; distinct from an armed MIDI Learn target.
    std::atomic<double> effectsHostBpm_{0},effectsRate_{44100};
    std::array<std::atomic<float>,effectCount> masterFetReduction_{};
    std::array<std::atomic<int>,effectCount> masterAudibleTypes_{};
    std::array<std::array<std::atomic<float>,2>,effectCount> masterFetChannelReduction_{};
    // The audio thread publishes each coherent observation once per callback.
    struct EffectSignalMeter {
        void publish(const EffectSignal&,uint32_t runtime,uint32_t callback,uint64_t frame,bool reset) noexcept;
        EffectSignalSnapshot read(uint32_t runtime,double sampleRate) const noexcept;

        std::atomic<uint32_t> sequence{0}, runtimeId{0}, generation{0}, callbackSerial{0};
        std::atomic<uint32_t> overloadSerial{0};
        std::atomic<uint64_t> callbackEndFrame{0}, overloadEndFrame{0};
        std::atomic<EffectOverload> overload{EffectOverload{}};
        std::atomic<int> model{-1};
        std::atomic<float> inputPeak{0}, outputPeak{0};
    };
    std::array<std::array<EffectSignalMeter,layerRackFamilyCount>,layerCount> layerSignalMeters_{};
    std::array<EffectSignalMeter,effectCount> masterSignalMeters_{};
    std::atomic<uint32_t> effectSignalRuntime_{0};
    uint32_t effectSignalCallback_=0; // Audio thread only.
    // Publish both trims together when restoring or starting a program.
    std::atomic<uint64_t> masterTrim_ {packMasterTrim(masterGainDefaultDb, masterAmpDefaultDb)};
    std::atomic<float> outputPeak_ {0}, limitingDb_ {0};
    std::atomic<bool> outputLimiterEnabled_ {true};
    std::atomic<float> outputLimiterThresholdDb_ {-2.f};
    std::atomic<float> limitingPeakDb_ {0};
    std::atomic<float> outputPeakHold_ {0};
    std::atomic<float> outputVuDb_ {-90};
    std::array<std::atomic<float>,2> outputAverageDb_ {std::atomic<float>{consoleSilenceDbFS},std::atomic<float>{consoleSilenceDbFS}};
    std::array<std::atomic<float>,2> outputRmsDb_ {std::atomic<float>{consoleSilenceDbFS},std::atomic<float>{consoleSilenceDbFS}};
    std::array<std::atomic<float>,2> outputChannelPeakHold_ {};
    std::atomic<float> preProtectionPeakHold_ {0.f}, liveReductionDb_ {0.f};
    std::atomic<uint32_t> consoleGeneration_ {0};
    std::array<std::atomic<int>,midiLearnTargetCount> midiMappings_ {};
    static constexpr size_t presetActionCount = size_t(presets::MidiAction::count);
    struct PresetState;
    std::unique_ptr<PresetState> presets_;
    struct SelectedLayerMidiState;
    std::unique_ptr<SelectedLayerMidiState> selectedLayerMidi_;
    // Keep the master CC and its range law in one atomic value.
    static constexpr int masterMidiExtendedFlag = 1 << 8;
    static constexpr int masterMidiVolumeFlag = 1 << 9;
    static constexpr int legacyPitchMidiFlag = 1 << 8; // Target-local Amount/bypass law; cleared by relearning.
    std::atomic<int> midiLearnTarget_ {-1};
    std::atomic<int> learnedMidiAssignment_ {-1};
    std::atomic<uint64_t> midiMappingRevision_ {0};
    enum PanicReset : unsigned {
        resetPerformanceState = 1u << 0,
        resetAudioOnPanic = 1u << 1,
        resetAudioOnRelease = 1u << 2
    };
    void requestPanic(unsigned resetFlags) noexcept;
    std::atomic<unsigned> panic_ {0};
    mutable std::mutex controlMutex_;
    // Published graph latency, not a reference into a runtime being rebuilt.
    std::atomic<int> publishedLatency_ {0};
    std::atomic_flag latencyNotificationActive_ = ATOMIC_FLAG_INIT;
    juce::String name_ {"Init"};
    juce::String programPlayingNote_;
    double rate_ = 44100;
    int maxBlock_ = 512;
    int hostMaximumBlock_ = 0;
    mitfx::NativeClockConfig blueClockConfig_ {};
    std::unique_ptr<Runtime> current_;
    std::vector<std::unique_ptr<Runtime>> retired_;
    std::atomic<Runtime*> published_ {nullptr}, hazard_ {nullptr};
    std::atomic<uint64_t> programAudioEpoch_ {0};
    uint64_t programOutputPreparation_ = 0; // Audio thread only.
    ProgramOutputEnvelope programOutput_;
    std::array<unsigned,512> keyboardQueue_ {};
    std::atomic<uint64_t> keyboardRead_ {0}, keyboardWrite_ {0}, panicThrough_ {0};
    std::atomic<int> displayedPitch_ {8192}, displayedMod_ {0};
    std::array<std::atomic<int>,2> displayedPedals_ {};
    std::array<std::atomic<uint32_t>,2> pedalActivity_ {};
    // Queue position and optimistic UI latch are one atomic snapshot. An audio
    // reset can clear older requests without overwriting a later UI gesture.
    std::array<std::atomic<uint64_t>,2> pedalRequests_ {};
    std::array<std::atomic<unsigned>,128> externalNotes_ {};
    // Only the audio thread owns these; MIDI display never enters MidiKeyboardState.
    // UI channel tags distinguish mouse (1) and typing (2) ownership; backend
    // parts still receive the existing collapsed-channel MIDI stream.
    std::array<unsigned,128> uiNotes_ {};
    int activePitch_ = 8192, activeMod_ = 0;
    std::array<int,2> externalPedals_ {}, activePedals_ {};
    std::array<bool,2> uiPedals_ {};
    std::unique_ptr<DebugCaptureRing<2048,8>> debugMidi_ = std::make_unique<DebugCaptureRing<2048,8>>();
    std::unique_ptr<DebugCaptureRing<1024,8>> debugAudio_ = std::make_unique<DebugCaptureRing<1024,8>>();
    uint64_t debugFrame_ = 0; // Audio thread only; cumulative across prepares.
    std::atomic<uint64_t> debugEpoch_ {0}, debugQueueDrops_ {0}, debugLongMidi_ {0};
    std::atomic<double> debugRate_ {44100};
    std::atomic<int> debugMaximumBlock_ {512};
    std::atomic<bool> debugPrepared_ {false};
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Processor)
};
}
