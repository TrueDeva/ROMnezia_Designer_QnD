#pragma once
#include "Env90TvaCore.h"
#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace qnd {
// Audio-service reference ticks are NOT renderer samples or a MIDI timestamp
// conversion. These helpers implement only the separately mapped clock math.
struct Env90ServiceClock {
    static bool map(std::int64_t sampleDelta,std::uint32_t rate,std::int64_t& ticks) noexcept;
    static std::int64_t correctOffset(std::int64_t offset,std::int64_t mapped,
                                      std::int64_t clock) noexcept;
};
struct Env90PreparedVoice {
    std::uint32_t attack{},decay{},release{},selectionKey{};
    std::uint16_t sustain{};
    std::uint8_t keyGroup{};
    bool selfNonexclusive{};
    bool channelNoteOnNormalRelease{}; // Explicit incoming-channel flag snapshot.
    // Explicit caller-prepared initializer/other-provider values. No missing
    // LFO/PitchEG clock is inferred from the VolEG sustain constant.
    std::uint64_t initialInterval{},rendererInterval{};
    std::array<std::uint64_t,3> otherIntervals{}; // pitch LFO, PitchEG, volume LFO
    std::int32_t leftLevel{},rightLevel{},initialLeftInput{},initialRightInput{};
    std::int32_t initialLeftGain{},initialRightGain{},phaseStep{};
};
enum class Env90EventKind { noteOn,noteOff,sustain,allNotesOff,allSoundOff };
struct Env90NativeEvent {
    std::uint64_t sample{}; // Already in renderer-native sample coordinates.
    Env90EventKind kind{};
    std::uint8_t channel{},key{},value{},profile{};
};
struct Env90ControlSample { std::int64_t weightedLeft{},weightedRight{};
    bool operator==(const Env90ControlSample&) const = default; };
struct Env90SourceSample {
    std::int16_t sample{};
    bool available{true}; // Sample extent, independent of its numerical value.
};
struct Env90SourceVoice {
    std::uint32_t id{},selectionKey{};
    std::uint64_t nativeStart{};
    std::uint8_t profile{},channel{},key{},velocity{};
};
struct Env90PathCallbacks {
    // All callbacks must be non-reentrant: no engine mutation, allocation,
    // deallocation, locks, I/O or throwing. Reclaim source storage off-thread.
    void* context{};
    // Stateless/prepared-source lookup by native sample time. Must not throw,
    // allocate, lock, mutate the engine, or depend on host pull partitioning.
    Env90SourceSample (*source)(void*,const Env90SourceVoice&,std::uint64_t,std::int32_t) noexcept {};
    // Explicit raw renderer control result, not inferred from PCM or gain.
    bool (*rendererResult)(void*,const Env90SourceVoice&,std::uint64_t,std::uint64_t) noexcept {};
    void (*retired)(void*,const Env90SourceVoice&,std::uint64_t) noexcept {};
};
struct Env90SegmentObservation {
    std::uint32_t voiceId{};
    std::uint64_t start{},end{},oldInterval{},nextInterval{},blockEntryCursorBits{};
    std::int32_t level{},attenuation{},leftTarget{},rightTarget{};
    bool continues{};
};
struct Env90VoiceObservation {
    std::uint32_t id{};
    std::uint8_t channel{},key{};
    bool active{},held{},pending{};
    std::uint64_t start{},releaseTime{},releaseDuration{},cursor{},interval{};
    std::uint16_t releaseLevel{};
};
// Isolated, bounded scalar VolEG composition. It is not the GM98 bank parser,
// sample decoder/finalizer, host-rate bridge, or a complete DMSynth renderer.
class Env90ControlPath {
public:
    static constexpr unsigned maximumVoices=32, maximumRequestFrames=1024;
    Env90ControlPath(const Env90TvaCore::AttackCurve&,std::span<const std::int32_t,1001> gainWords,
                     std::span<const Env90PreparedVoice> profiles,std::uint32_t nativeRate=44100);
    ~Env90ControlPath();
    Env90ControlPath(const Env90ControlPath&)=delete;
    Env90ControlPath& operator=(const Env90ControlPath&)=delete;
    // Processes one explicit native Render extent. All supplied events must
    // already be due by its inclusive endpoint and ordered by arrival/time.
    // Changing native extents may change native ramps. Host pulls below do not.
    bool beginNativeRequest(unsigned frames,std::span<const Env90NativeEvent>,
                            Env90PathCallbacks,std::span<Env90SegmentObservation> trace={}) noexcept;
    unsigned pull(std::span<Env90ControlSample>) noexcept;
    void reset(Env90PathCallbacks={}) noexcept; // Product hard panic, distinct from CC120.
    std::uint64_t renderedNativeSamples() const noexcept;
    unsigned activeVoices() const noexcept;
    unsigned traceCount() const noexcept; // Total observations; span may be shorter.
    unsigned snapshot(std::span<Env90VoiceObservation>) const noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace qnd
