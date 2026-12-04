#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace gehenna::adel {

enum class EventType {
  midi1,
  sysex,
};

struct RenderEvent {
  std::uint32_t sampleOffset{};
  EventType type{EventType::midi1};
  std::array<std::uint8_t, 3> midi{};
  std::uint8_t midiSize{};
  std::span<const std::uint8_t> sysex;
};

struct RenderBlock {
  std::span<float> left;
  std::span<float> right;
  // Events are sorted by sampleOffset and offsets are within the buffer.
  // The caller retains all storage for the duration of render().
  std::span<const RenderEvent> events;
};

struct Pcm16RenderBlock {
  std::span<std::int16_t> left;
  std::span<std::int16_t> right;
  // Events are sorted by sampleOffset and offsets are within the buffer.
  // The caller retains all storage for the duration of renderPcm16().
  std::span<const RenderEvent> events;
};

struct AudioFormat {
  std::uint16_t formatTag{1U};
  std::uint16_t channels{2U};
  std::uint32_t sampleRate{22050U};
  std::uint32_t averageBytesPerSecond{88200U};
  std::uint16_t blockAlign{4U};
  std::uint16_t bitsPerSample{16U};
};

struct RunningStats {
  std::uint32_t sizeBytes{0x20U};
  std::uint32_t validStats{};
  std::uint32_t voices{};
  std::uint32_t totalCpu{};
  std::uint32_t cpuPerVoice{};
  std::uint32_t lostNotes{};
  std::uint32_t freeMemory{};
  std::int32_t peakVolume{};
  std::uint32_t synthMemoryUse{};
};

struct VoiceState {
  bool exists{};
  std::uint64_t samplePosition{};
};

// Architecture-independent value form of the DirectMusic Synth8 auxiliary
// voice call.  It deliberately contains no HANDLE, COM, or pointer fields.
struct PlayVoiceRequest {
  // DirectMusic REFERENCE_TIME is a signed 64-bit 100-ns timeline value.
  std::int64_t referenceTime{};
  std::uint64_t voiceId{};
  std::uint32_t channelGroup{1U};
  std::uint32_t channel{};
  std::uint32_t downloadId{};
  std::int32_t pitch{};
  std::int32_t volume{};
  std::int64_t voiceStart{};
  std::int64_t loopStart{};
  std::int64_t loopEnd{};
};

inline constexpr std::uint32_t kRefreshLastBuffer = 0x00000001U;

inline constexpr std::uint32_t kRunningStatsVoices = 0x01U;
inline constexpr std::uint32_t kRunningStatsTotalCpu = 0x02U;
inline constexpr std::uint32_t kRunningStatsCpuPerVoice = 0x04U;
inline constexpr std::uint32_t kRunningStatsLostNotes = 0x08U;
inline constexpr std::uint32_t kRunningStatsPeakVolume = 0x10U;
inline constexpr std::uint32_t kRunningStatsFreeMemory = 0x20U;

using ClockReadCallback = bool (*)(void* context, std::uint64_t& ticks) noexcept;
struct ClockSource {
  void* context{};
  ClockReadCallback read{};
};

using SynthSinkBindCallback = bool (*)(void* context, void* synth) noexcept;
using SynthSinkUnbindCallback = void (*)(void* context) noexcept;
using SynthSinkLatencyCallback = bool (*)(void* context, std::uint64_t& ticks) noexcept;
using SynthSinkFormatCallback = bool (*)(void* context, AudioFormat& format) noexcept;
using SynthSinkPlayBufferCallback = bool (*)(void* context, std::uint64_t referenceTime,
                                              std::span<const std::byte> buffer) noexcept;
struct SynthSinkCallbacks {
  void* context{};
  SynthSinkBindCallback bind{};
  SynthSinkUnbindCallback unbind{};
  SynthSinkLatencyCallback readLatency{};
  SynthSinkFormatCallback readFormat{};
  SynthSinkPlayBufferCallback playBuffer{};
};

inline constexpr std::uint32_t kPortEffectReverb = 0x00000001U;
inline constexpr std::uint32_t kPortEffectChorus = 0x00000002U;

// Convert an already-mixed normalized sample to the signed PCM16 contract
// exposed by DirectMusic.  Mixer accumulation and rounding order remain a
// backend-specific parity gate; this adapter itself is deterministic and
// architecture-independent.
[[nodiscard]] inline std::int16_t floatToPcm16(const float sample) noexcept {
  if (!(sample == sample)) return 0;
  if (sample <= -1.0F) return std::numeric_limits<std::int16_t>::min();
  if (sample >= 1.0F) return std::numeric_limits<std::int16_t>::max();
  return static_cast<std::int16_t>(sample * 32768.0F);
}

enum class RenderStatus {
  ok,
  invalidBuffer,
  eventOrderViolation,
  unsupportedEvent,
  backendFailure,
};

// State operations are intentionally outside the realtime render boundary.
// Implementations must report the exact portable state size before callers
// provide storage, and must reject malformed or incompatible snapshots
// without partially mutating the instance.
enum class StateStatus {
  ok,
  unsupported,
  invalidBuffer,
  incompatibleState,
};

class EngineInstance {
public:
  virtual ~EngineInstance() = default;
  // A realtime-safe backend must not allocate, lock, perform I/O, or throw
  // through this boundary. Offline-only backends disclose that capability.
  [[nodiscard]] virtual RenderStatus render(RenderBlock block) noexcept = 0;
  [[nodiscard]] virtual RenderStatus renderPcm16(Pcm16RenderBlock block) noexcept {
    (void)block;
    return RenderStatus::backendFailure;
  }
  // DirectMusic configures these effects when opening a synth port.  The
  // default implementation is deliberately inert for backends without a
  // portable port-effect model.
  [[nodiscard]] virtual bool setPortEffectFlags(std::uint32_t flags) noexcept {
    (void)flags;
    return false;
  }
  [[nodiscard]] virtual std::uint32_t portEffectFlags() const noexcept { return 0U; }
  // DirectMusic Activate gates the render surface after a port is opened.
  // Backends without an activation concept keep their native behavior.
  [[nodiscard]] virtual bool setActive(bool active) noexcept {
    (void)active;
    return false;
  }
  [[nodiscard]] virtual bool isActive() const noexcept { return true; }
  [[nodiscard]] virtual bool setChannelPriority(std::uint32_t group,
                                                 std::uint32_t channel,
                                                 std::uint32_t priority) noexcept {
    (void)group;
    (void)channel;
    (void)priority;
    return false;
  }
  [[nodiscard]] virtual bool getChannelPriority(std::uint32_t group,
                                                 std::uint32_t channel,
                                                 std::uint32_t& priority) const noexcept {
    (void)group;
    (void)channel;
    (void)priority;
    return false;
  }
  [[nodiscard]] virtual bool setChannelGroups(std::uint32_t groups) noexcept {
    (void)groups;
    return false;
  }
  [[nodiscard]] virtual std::uint32_t channelGroups() const noexcept { return 1U; }
  [[nodiscard]] virtual bool getRunningStats(RunningStats& stats) const noexcept {
    (void)stats;
    return false;
  }
  [[nodiscard]] virtual bool setMasterClock(ClockSource clock) noexcept {
    (void)clock;
    return false;
  }
  [[nodiscard]] virtual bool getLatencyClock(std::uint64_t& ticks) const noexcept {
    (void)ticks;
    return false;
  }
  [[nodiscard]] virtual bool getRenderFormat(AudioFormat& format) const noexcept {
    (void)format;
    return false;
  }
  [[nodiscard]] virtual bool playBuffer(
      std::uint64_t referenceTime, std::span<const std::byte> buffer) noexcept {
    (void)referenceTime;
    (void)buffer;
    return false;
  }
  [[nodiscard]] virtual bool unloadPreparedModel() noexcept { return false; }
  [[nodiscard]] virtual bool isPreparedModelLoaded() const noexcept { return true; }
  [[nodiscard]] virtual bool stopVoice(std::uint64_t voiceId) noexcept {
    (void)voiceId;
    return false;
  }
  [[nodiscard]] virtual bool getVoiceState(std::uint64_t voiceId,
                                           VoiceState& state) const noexcept {
    (void)voiceId;
    (void)state;
    return false;
  }
  [[nodiscard]] virtual bool playVoice(const PlayVoiceRequest& request) noexcept {
    (void)request;
    return false;
  }
  [[nodiscard]] virtual bool refresh(std::uint32_t downloadId,
                                     std::uint32_t flags) noexcept {
    (void)downloadId;
    (void)flags;
    return false;
  }
  [[nodiscard]] virtual bool assignChannelToBuses(
      std::uint32_t group, std::uint32_t channel,
      std::span<const std::uint32_t> buses) noexcept {
    (void)group;
    (void)channel;
    (void)buses;
    return false;
  }
  [[nodiscard]] virtual bool getChannelBuses(
      std::uint32_t group, std::uint32_t channel,
      std::span<std::uint32_t> buses, std::size_t& count) const noexcept {
    (void)group;
    (void)channel;
    (void)buses;
    count = 0U;
    return false;
  }
  [[nodiscard]] virtual bool setSynthSink(const SynthSinkCallbacks* sink) noexcept {
    (void)sink;
    return false;
  }
  // DirectMusic closes a port before releasing its COM-facing instance.  A
  // backend may expose the lifecycle boundary without requiring callers to
  // know the implementation type.
  [[nodiscard]] virtual bool close() noexcept { return false; }
  [[nodiscard]] virtual bool isOpen() const noexcept { return true; }
  virtual void reset() noexcept = 0;

  [[nodiscard]] virtual std::size_t stateSize() const noexcept { return 0U; }
  [[nodiscard]] virtual StateStatus serializeState(
      std::span<std::byte> output) const noexcept {
    (void)output;
    return StateStatus::unsupported;
  }
  [[nodiscard]] virtual StateStatus deserializeState(
      std::span<const std::byte> input) noexcept {
    (void)input;
    return StateStatus::unsupported;
  }
};

} // namespace gehenna::adel
