#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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
  // ADEL ingress defaults to port A for legacy callers.  Multi-port
  // producers (for example WinMM/VxD adapters) may carry the source port
  // explicitly so a backend can join the event with the matching module and
  // per-part state without a side-channel wrapper.
  std::uint8_t sourcePort{};
};

struct RenderBlock {
  std::span<float> left;
  std::span<float> right;
  // Events are sorted by sampleOffset and offsets are within the buffer.
  // The caller retains all storage for the duration of render().
  std::span<const RenderEvent> events;
};

enum class RenderStatus {
  ok,
  invalidBuffer,
  eventOrderViolation,
  unsupportedEvent,
  backendFailure,
};

class EngineInstance {
public:
  virtual ~EngineInstance() = default;
  // A realtime-safe backend must not allocate, lock, perform I/O, or throw
  // through this boundary. Offline-only backends disclose that capability.
  [[nodiscard]] virtual RenderStatus render(RenderBlock block) noexcept = 0;
  virtual void reset() noexcept = 0;
};

} // namespace gehenna::adel
