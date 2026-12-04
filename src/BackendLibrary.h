#pragma once
#include <iosfwd>
#include "PatchControls.h"
#include "gehenna/adel/types.h"
#include "gehenna/adel/render.h"
#include <atomic>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace qnd {
class Availability {
public:
    Availability() = default;
    Availability(bool value) noexcept : value_(value) {}
    Availability(const Availability& other) noexcept : value_(bool(other)) {}
    Availability& operator=(const Availability& other) noexcept { return *this=bool(other); }
    Availability& operator=(bool value) noexcept {value_.store(value);return *this;}
    operator bool() const noexcept {return value_.load();}
private:
    std::atomic<bool> value_{false};
};
enum class PatchObject { melodic, drumKit };
inline const char* patchObjectLabel(PatchObject object) noexcept {
    return object == PatchObject::drumKit ? "Drum Kits" : "Melodic";
}
struct Patch {
    std::string id, name, source, category, bankLabel;
    int bankMsb{}, bankLsb{}, program{};
    PatchObject object = PatchObject::melodic;
    // Exact prepared instrument selected outside the MIDI variation map.
    // -1 retains the ordinary program or canonical kit path.
    int nativeTone = -1;
    Availability available{};
    std::string availabilityReason;
    float trimDb=0;
};
struct Mu10EvidenceInfo {
    std::string modelId;
    std::vector<gehenna::adel::RomFingerprint> sourceImages;
    gehenna::adel::Sha256Digest transformedControlSha256{};
};
// Explicit-state static candidate projection only. The input bytes are not
// asserted to be naturally reached firmware/MIDI state; rowBytes are not a
// decoded sample or playable voice.
struct Mu10CandidateInputs {
    std::uint8_t mode{};
    std::uint8_t objectField01{};
    std::uint8_t objectField02{};
    std::uint8_t objectField03{};
    std::uint8_t eventKey{};
    std::uint8_t eventVelocity{};
    std::uint8_t ram603652{};
    std::uint8_t ram603655{};
    std::uint8_t threshold606a60{};
    std::uint8_t context606a34Plus08{};
    std::uint8_t context606a34PlusBa{};
    std::uint16_t helperR1{};
    std::uint8_t global60336f{};
    std::uint8_t global60336a{};
    std::uint8_t global603362{};
};
struct Mu10CandidateProjection {
    std::uint32_t c582SourceOffset{};
    std::uint8_t c582Value{};
    std::uint8_t c582Route{};
    std::uint8_t disposition{};
    std::uint8_t routeKind{};
    std::uint8_t selectorFirst{};
    std::uint8_t selectorSecond{};
    std::uint8_t threshold{};
    std::uint32_t recordCandidate{};
    std::uint32_t descriptorPointerCandidate{};
    std::uint32_t selectorInputPointerCandidate{};
    std::uint32_t selectedRowAddress{};
    std::array<std::uint8_t, 16> rowBytes{};
};
// Direct 0x4BED0 row-chain inputs for a ROM-backed selector candidate.
// Values remain raw/caller-supplied; in particular thresholdCandidate is not
// asserted to be a MIDI-derived or naturally reached firmware value.
struct Mu10SelectorRowInputs {
    std::uint8_t selectorFirst{};
    std::uint8_t selectorSecond{};
    std::uint8_t thresholdCandidate{};
};
struct Mu10SelectorRowProjection {
    std::uint32_t firstRowAddress{};
    std::uint32_t selectedRowAddress{};
    std::uint32_t rowsExamined{};
    bool matched{};
    std::array<std::uint8_t, 16> rowBytes{};
};
struct Mu10RowWaveCandidateProjection {
    std::uint32_t selectedRowAddress{};
    std::array<std::uint8_t, 2> rawStartBytes{};
    std::array<std::uint8_t, 2> rawLoopBytes{};
    std::uint32_t candidateWaveOffset{};
    bool withinWaveImage{};
    bool has16BytePrefix{};
    std::array<std::uint8_t, 16> wavePrefix{};
};
struct Mu10StagedRowField {
    std::uint8_t stagingOffset{};
    std::uint8_t value{};
};
struct Mu10SelectedRowStageProjection {
    std::uint32_t selectedRowAddress{};
    std::uint32_t firmwareStagingBase{};
    std::array<std::uint8_t, 16> rawRowBytes{};
    std::array<Mu10StagedRowField, 8> fields{};
};
struct Mu10SelectorThresholdInputs {
    std::uint8_t context606a34Plus08{};
    std::uint8_t descriptorPlus0f{};
    std::uint8_t context606a34PlusBa{};
    std::uint16_t helperR1{};
    std::uint8_t global60336f{};
    std::uint8_t global60336a{};
    std::uint8_t global603362{};
};
struct Mu10ThresholdSourceInputs {
    std::uint8_t descriptorPlus11{};
    std::uint8_t descriptorPlus12{};
    std::uint8_t eventKey{};
};
struct Mu10ThresholdSourceProjection {
    std::uint8_t descriptorIndex{};
    std::uint32_t lookupTableOffset{};
    std::uint8_t lookupScale{};
    std::int16_t signedKeyDelta{};
    std::uint8_t magnitude{};
    std::uint16_t product{};
    std::uint8_t quotient{};
    std::uint16_t remainder{};
    std::uint8_t adjustedThreshold{};
};
struct Mu10ThresholdedRowStageInputs {
    Mu10ThresholdSourceInputs thresholdSource;
    Mu10SelectorThresholdInputs thresholdInputs;
    std::uint8_t selectorFirst{};
    std::uint8_t selectorSecond{};
};
struct Mu10ThresholdedRowStageProjection {
    Mu10ThresholdSourceProjection thresholdSource;
    std::uint8_t computedThreshold{};
    Mu10SelectedRowStageProjection rowStage;
};
// Composed explicit-state data candidate for preparation/inspection. This is
// not an allocated voice, a playable patch, or an ADEL audio capability.
struct Mu10ThresholdedVoiceDataCandidateProjection {
    Mu10ThresholdedRowStageProjection thresholdedStage;
    Mu10RowWaveCandidateProjection rowWaveCandidate;
};
// ROM descriptor identity plus explicitly captured live state. Descriptor
// fields and selector bytes are read from the prepared transformed ROM.
struct Mu10RomDescriptorVoiceDataInputs {
    std::uint32_t descriptorRomOffset{};
    std::uint8_t eventKey{};
    std::uint8_t objectPlus08{};
    std::uint8_t objectPlusBa{};
    std::uint16_t helperR1{};
    std::uint8_t global60336f{};
    std::uint8_t global60336a{};
    std::uint8_t global603362{};
};
struct Mu10RomDescriptorVoiceDataProjection {
    std::uint32_t descriptorRomOffset{};
    std::array<std::uint8_t, 2> selectorBytes{};
    std::uint8_t descriptorPlus0f{};
    std::uint8_t descriptorPlus11{};
    std::uint8_t descriptorPlus12{};
    Mu10ThresholdedVoiceDataCandidateProjection voiceData;
};
class LayerEngine {
public:
    virtual ~LayerEngine() = default;
    virtual void render(std::span<float> left, std::span<float> right,
                        std::span<const gehenna::adel::RenderEvent> events) noexcept = 0;
    virtual void reset() noexcept = 0;
    // Profiles are immutable after engine preparation. Unsupported engines
    // expose disabled controls; querying does not create a profile on demand.
    virtual const PatchControlProfile& patchControlProfile() const noexcept;
    virtual void setPatchShape(const PatchShape&) noexcept {}
    // Explicit host-rate conversion delay, excluding native MIDI/control cadence.
    virtual unsigned latencySamples() const noexcept { return 0; }
};
class BackendLibrary {
public:
    BackendLibrary();
    // A selected generated root is resolved at construction, including failure.
    explicit BackendLibrary(std::optional<std::filesystem::path> generatedRoot);
    ~BackendLibrary();
    // Control worker only. Returns an empty string when a prepared cache can be selected.
    // Progress is optional and stops short of 100 until the caller saves the selection.
    static std::string preparedSelectionProblem(const std::filesystem::path& folder,
                                                std::atomic<int>* progress = nullptr);
    bool generatedMode() const noexcept;
    bool generatedMediaReady() const noexcept;
    // The prepared Virtual Bank reached strict renderer admission without a required owner sidecar.
    bool generatedVirtualDriverTablesRequired() const noexcept;
    bool load(const std::filesystem::path& ownerFolder);
    // Control-thread development ROM intake. With the separate opt-in QnD
    // Oboe build flag, this also prepares the bounded program-68 software-
    // reference patch. The folder remains external and read-only.
    bool prepareMu10Evidence(const std::filesystem::path& romFolder);
    // Hash-bound source identity for the prepared model; absent until the exact
    // software-reference pair has been accepted.
    std::optional<Mu10EvidenceInfo> mu10EvidenceInfo() const;
    std::string mu10EvidenceStatus() const;
    // Control-thread-only projection through the static C11 candidate path.
    // Returns false without changing projection on error or when disabled.
    bool inspectMu10Candidate(const Mu10CandidateInputs& inputs,
        Mu10CandidateProjection& projection, std::string& error) const;
    // Control-thread-only selector-row candidate using explicit raw selector
    // bytes and threshold. It does not establish the threshold's firmware
    // producer or add a playable voice.
    bool inspectMu10SelectorRow(const Mu10SelectorRowInputs& inputs,
        Mu10SelectorRowProjection& projection, std::string& error) const;
    // Returns raw selected-row +04..+05 and +07..+08 bytes plus the +09..+0B
    // candidate, and (when in range) a 16-byte wave-ROM prefix. Pair ordering
    // is retained; no atomic-register, playback, or sample semantics are inferred.
    bool inspectMu10RowWaveCandidate(const Mu10SelectorRowInputs& inputs,
        Mu10RowWaveCandidateProjection& projection, std::string& error) const;
    // Composes row selection with the hash-pinned C11 firmware row-byte
    // staging rule. Fields are raw RAM offsets/values; no SWP00 law is inferred.
    bool inspectMu10SelectedRowStage(const Mu10SelectorRowInputs& inputs,
        Mu10SelectedRowStageProjection& projection, std::string& error) const;
    // Computes the bounded descriptor-index-0 key-delta route from the
    // prepared control ROM. Nonzero indices/remainders remain unsupported.
    bool inspectMu10ThresholdSource(const Mu10ThresholdSourceInputs& inputs,
        Mu10ThresholdSourceProjection& projection, std::string& error) const;
    // Composes the hash-pinned C11 0x4BE46 arithmetic with ROM row selection
    // and C11 row staging. All helper operands remain explicit raw bytes; this
    // does not infer their producers or generalize one event to other routes.
    bool inspectMu10ThresholdedRowStage(
        const Mu10ThresholdedRowStageInputs& inputs,
        Mu10ThresholdedRowStageProjection& projection, std::string& error) const;
    // Composes the bounded threshold/row/staging path with the exact prepared
    // wave-image candidate. All selector/context bytes remain explicit inputs.
    bool inspectMu10ThresholdedVoiceDataCandidate(
        const Mu10ThresholdedRowStageInputs& inputs,
        Mu10ThresholdedVoiceDataCandidateProjection& projection,
        std::string& error) const;
    // Reads selector and descriptor fields at an explicit ROM offset, then
    // composes the bounded C11 threshold/row/staging path with wave bytes.
    // Object/global state still must come from an evidenced runtime snapshot.
    bool inspectMu10RomDescriptorVoiceData(
        const Mu10RomDescriptorVoiceDataInputs& inputs,
        Mu10RomDescriptorVoiceDataProjection& projection,
        std::string& error) const;
    const std::vector<Patch>& patches() const;
    std::string status() const;
    std::string mediaFolder() const;
    std::unique_ptr<LayerEngine> createEngine(std::size_t patchIndex,
        double sampleRate, std::uint32_t maxBlock) const;
    // Legacy shared-sampler diagnostic only, with its provisional TVF bypassed.
    // This is NOT a same-renderer A/B against the current native VSC signal path.
    std::unique_ptr<LayerEngine> createVscFilterProbe(std::size_t patchIndex,
        double sampleRate, std::uint32_t maxBlock) const;
private:
    BackendLibrary(std::optional<std::filesystem::path> generatedRoot, std::atomic<int>* progress);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Setup-only interfaces. Neither uses the installed library selection.
void writeMu10CacheProjection(std::ostream&, const std::filesystem::path& exactOwnerFolder);
void verifyMu10Cache(const std::filesystem::path& cache);
void writeCanvasCacheProjection(std::ostream&,const std::filesystem::path& control,
    const std::filesystem::path& wave,const std::filesystem::path& studio,bool controlsOnly);
void writeCanvasFullCacheProjection(std::ostream&,const std::filesystem::path& control,
    const std::filesystem::path& wave,const std::filesystem::path& studio);
void writeVirtualCacheProjection(std::ostream&,const std::array<std::filesystem::path,4>& ownerFiles,
    bool controlsOnly,bool full=false);
}
