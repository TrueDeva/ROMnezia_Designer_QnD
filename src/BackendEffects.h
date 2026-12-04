#pragma once
#include "CanvasEffects.h"
#include "EffectSignal.h"
#include "EffectsRackControls.h"
#include "StudioChorus.h"
#include "qnd/DriveCabinet.h"
#include "qnd/Equalizer.h"
#include "qnd/TapeWarble2.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace qnd {
struct WarbleParameterWrite {
    std::uint32_t frame;
    float value;
    std::uint32_t writes;
    int control=warbleToleranceControl;
};
// Boundary telemetry only: the control thread never reads a live DSP object.
struct BlueCallbackDiagnostics {
    bool callbackMode{},lastEligible{},lastAccepted{},scopeActive{};
    unsigned capacity{};
    std::uint64_t lastOriginalFrames{},remaining{},rejections{},aborts{};
};

// QnD-native Layer effects. These make no original-device DSP claim.
// Tone, Drive, Chorus, Echo and Tape Warble reorder within this rack only.
// Amount zero is exact bypass once the opt-in processor ramps have settled.
class BackendEffects {
public:
    BackendEffects();
    ~BackendEffects();
    BackendEffects(const BackendEffects&) = delete;
    BackendEffects& operator=(const BackendEffects&) = delete;
    void prepare(double sampleRate, int maximumBlock, bool sc55Canvas = false,
                 mitfx::NativeClockConfig clock = {});
    void reset();
    void setChorusPosition(double ppq,double bpm) noexcept;
    // Announce one positive ORIGINAL callback, not its delivery subdivisions.
    // Callback mode snapshots readiness here; a reset aborts the whole scope.
    bool beginOriginalCallback(std::size_t frames,bool eligible=true) noexcept;
    bool endOriginalCallback() noexcept;
    BlueCallbackDiagnostics blueCallbackDiagnostics() const noexcept;
    void process(std::span<float> left, std::span<float> right,
                 const std::array<float, 4>& amounts,
                 const mitfx::DriveCabinetParameters* driveCabinet = nullptr,
                 const mitfx::EqualizerParameters* equalizer = nullptr) noexcept;
    // Caller prepares missing models off-thread before publishing an immutable
    // routing plan. Lazy calls never touch already prepared cores.
    // initialAmounts is only for a serialized, never-published initial plan:
    // selected models snap their authored defaults before the first sample.
    // preparationAmounts supplies current values for lazy Purple warmup without
    // initializing or changing the audible rack.
    bool prepareRack(const LayerEffectsState&,
                     const std::array<float,layerRackFamilyCount>* initialAmounts = nullptr,
                     const std::array<float,layerRackFamilyCount>* preparationAmounts = nullptr) noexcept;
    // Preserve the original four-family seam for existing hosts and test tools.
    bool prepareRack(const LayerEffectsState&,const std::array<float,4>* initialAmounts) noexcept;
    bool rackReady(const LayerEffectsState&) const noexcept;
    bool octaverRecipePrepared(int model) const noexcept;
    // Set before publishing a fresh Runtime. Armed models retain prepared pitch epochs.
    void keepPreparedModels(bool keep) noexcept { keepPreparedModels_=keep; }
    // Poll on the control thread after a callback reset as well as UI edits.
    // Purple reset/preparation and reclamation are never audio-thread work.
    bool rackPreparationPending() const noexcept;
    static bool purpleSupportedAtRate(double sampleRate) noexcept;
    // Fixed native-software Octaver recipes, with an authored independent-L/R
    // host policy. No rate conversion or additional intrinsic host delay.
    static bool octaverSupportedAtRate(double sampleRate) noexcept;
    static constexpr std::uint32_t purpleSeed = 346934049u;
    static unsigned warbleSlotLatencyFrames(const LayerEffectsState&,double sampleRate=48000.0,mitfx::NativeClockConfig clock={}) noexcept;
    static unsigned maximumWarbleLatencyFrames(double sampleRate=48000.0,mitfx::NativeClockConfig clock={}) noexcept;
    static unsigned maximumRackLatencyFrames(double sampleRate=48000.0,mitfx::NativeClockConfig clock={}) noexcept;
    static unsigned rackLatencyFrames(const LayerEffectsState&,double sampleRate=48000.0,mitfx::NativeClockConfig clock={}) noexcept;
    // False rejects an invalid/unprepared plan without modifying its buffers.
    // A sticky latency reservation may be cleared only by a serialized reset.
    bool processRack(std::span<float> left, std::span<float> right,
                     const std::array<float,layerRackFamilyCount>& amounts,
                     const LayerEffectsState&, double hostBpm = 0,
                     std::span<const WarbleParameterWrite> parameterWrites = {}) noexcept;
    bool processRack(std::span<float> left,std::span<float> right,
                     const std::array<float,4>& amounts,const LayerEffectsState&,
                     double hostBpm=0) noexcept;
    const std::array<EffectSignal,layerRackFamilyCount>& layerSignals() const noexcept { return layerSignals_; }
private:
    bool keepPreparedModels_=false;
    struct PurpleRuntime;
    std::unique_ptr<PurpleRuntime> purple_;
    struct OctaverRuntime;
    std::unique_ptr<OctaverRuntime> octaver_;
    static bool validRackState(const LayerEffectsState&) noexcept;
    void initializeRack(const LayerEffectsState&,const std::array<float,layerRackFamilyCount>&,
                        double hostBpm) noexcept;
    void configureRack(const LayerEffectsState&, const std::array<float,layerRackFamilyCount>&,
                       double hostBpm) noexcept;
    void configureWarble(const LayerEffectsState&,float amount) noexcept;
    bool setRackReferenceDelay(unsigned delay,bool initial=false) noexcept;
    std::array<float,2> advanceRackReference(std::array<float,2> input) noexcept;
    std::array<float,2> processBlue(std::array<float,2> input) noexcept;
    std::array<float,2> audibleBlue(std::array<float,2> wet,std::array<float,2> dry,bool& audible) noexcept;
    bool blueAvailableForScope() const noexcept;
    void retireBlueWet() noexcept;
    void abortBlueScope(bool rejection,bool resetCore=true) noexcept;
    void publishBlueTelemetry() noexcept;
    std::array<float,2> originalTone(std::array<float,2>,float coefficient,float amount) noexcept;
    std::array<float,2> processStudioChorus(std::array<float,2> input,float presence) noexcept;
    void configureOriginalChorusReturn(float db,bool initial=false) noexcept;
    float advanceOriginalChorusReturn() noexcept;
    std::array<float,2> originalEcho(std::array<float,2>,float amount) noexcept;
    double sampleRate_{44100.0};
    std::array<float, 2> toneState_{};
    StudioChorus studioChorus_;
    std::array<std::vector<float>, 2> echo_;
    std::size_t echoWrite_{};
    float originalChorusReturn_{1.f},originalChorusReturnTarget_{1.f},originalChorusReturnStep_{};
    std::size_t originalChorusReturnRemaining_{};
    // Opt-in MIT processor at the existing Drive position. The adapter and
    // legacy helpers retain the application's license. No stored IDs change.
    mitfx::DriveCabinet driveCabinet_;
    float driveSelection_{};
    // Explicit opt-in replacement at Tone; legacy callers retain the old law.
    mitfx::Equalizer equalizer_;
    float eqSelection_{},eqAmount_{};
    // A source-qualified Designer profile, not original-device DSP parity.
    CanvasDelay sc55Echo_;
    bool sc55Canvas_{};
    float echoReturn_{}, echoReturnTarget_{}, echoReturnStep_{};
    std::size_t echoReturnRemaining_{}, echoReturnRampFrames_{1};
    // These cores belong to their logical family, regardless of its rack order.
    mitfx::RussianFuzz fuzz_;
    mitfx::CharacterChorus characterChorus_;
    mitfx::TempoEcho tempoEcho_;
    mitfx::TapeWarble2 tapeWarble_;
    mitfx::NativeClockConfig nativeClock_{};
    bool originalScopeActive_{},originalScopeEligible_{},originalScopeAccepted_{},originalScopeReady_{},originalScopeAborted_{},originalPacketOpened_{},originalFallbackRendered_{},missingDeclarationReported_{};
    std::size_t originalScopeFrames_{};
    std::uint64_t originalRejections_{},originalAborts_{};
    std::atomic<std::uint64_t> blueTelemetrySequence_{0},blueTelemetryFrames_{0},blueTelemetryRemaining_{0},blueTelemetryRejections_{0},blueTelemetryAborts_{0};
    std::atomic<unsigned> blueTelemetryFlags_{0},blueTelemetryCapacity_{256};
    std::optional<std::uint32_t> warbleSpeedWrites_,warbleToleranceWrites_;
    bool equalizerReady_{}, driveReady_{}, fuzzReady_{};
    std::atomic<bool> characterChorusReady_{false}, tempoEchoReady_{false}, tapeWarbleReady_{false};
    std::atomic<unsigned> blueProcessedFrames_{0};
    std::atomic<bool> blueRecoveryRequired_{false},blueInitialOracle_{false};
    double blueRecoveryPresence_{};
    bool rackEngaged_{}, rackLatencyReserved_{}, fuzzLatencyReserved_{}, rackResetPending_{};
    std::array<int,layerRackFamilyCount> rackModels_{0,0,0,0,0,0}, rackOrder_{0,1,2,3,4,5};
    std::array<float,layerRackFamilyCount> rackBypassGain_{1,1,1,1,1,1};
    std::array<float,layerRackFamilyCount> rackActiveAmounts_{};
    std::array<EffectSignal,layerRackFamilyCount> layerSignals_{};
    float rackToneAmount_{}, rackGain_{1.f};
    unsigned rackFade_{}; // 0 settled, 1 fade down/commit, 2 fade up.
    std::array<std::array<float,mitfx::RussianFuzz::latencyFrames>,2> drivePadding_{};
    std::array<std::vector<float>,2> rackDry_{};
    std::size_t drivePaddingWrite_{}, rackDryWrite_{},rackDryValid_{};
    std::size_t rackDryCapacity_{},rackDryDelay_{};
    unsigned warbleDelay_{};
    // There are at most six legal total reference taps in one latency epoch:
    // 0/P/B crossed with the independent 0/18-frame Fuzz reservation.
    std::array<unsigned,6> referenceDelays_{};
    std::array<double,6> referenceWeights_{1.,0.,0.,0.,0.,0.};
    std::array<double,6> referenceStartWeights_{1.,0.,0.,0.,0.,0.};
    unsigned referenceCount_{1},referenceTarget_{},referenceFadePosition_{};
    bool referenceFading_{};
};
}
