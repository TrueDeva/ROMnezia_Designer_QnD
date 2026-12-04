#pragma once

#include "gehenna/adel/efx/scva_enhancer.h"
#include "gehenna/adel/efx/scva_flanger.h"
#include "gehenna/adel/efx/scva_modulation.h"
#include "gehenna/adel/efx/scva_stereo_delay.h"
#include "gehenna/adel/efx/scva_stereo_eq.h"
#include "gehenna/adel/efx/scva_spectrum.h"

#include <cstdint>
#include <type_traits>
#include <variant>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaComplexEffectType : std::uint8_t {
  bypass,
  stereoEq,
  enhancer,
  stereoDelay,
  tremolo,
  autoPan,
  spectrum,
  stereoFlanger,
  stereoChorus,
};

/**
 * C++20 owner for the stateful SCVA algorithms whose laws are already
 * evidence-backed.  The public C11 backend remains the ABI/reference path;
 * this class is the complex-model layer used by C++ hosts and future
 * algorithm implementations.  Raw slots use the SCVA 1-based addresses:
 * Stereo-EQ consumes shelf slots 1-4 and Level slot 20, while Enhancer
 * consumes slots 1, 2, 17, 18, and 20. Other slots stay explicit at the C11
 * control boundary and are not silently redirected to a different processor.
 */
class ScvaComplexEffects final {
public:
  static constexpr std::uint32_t stateEnvelopeMagic = 0x53435645U;
  static constexpr std::uint32_t stateEnvelopeVersion = 1U;
  static constexpr std::size_t stateEnvelopeHeaderBytes = 16U;

  ScvaComplexEffects() noexcept;

  void selectFreshDefault(ScvaComplexEffectType type) noexcept;
  /** Select an admitted processor using SCVA's raw type identity. Unknown
   * types return false and leave the current processor untouched. */
  [[nodiscard]] bool selectRawType(std::uint8_t typeMsb,
                                   std::uint8_t typeLsb) noexcept;
  /** Convert an ADEL complex type to its canonical SCVA raw identity. */
  [[nodiscard]] static bool rawTypeFor(ScvaComplexEffectType type,
                                       std::uint8_t* typeMsb,
                                       std::uint8_t* typeLsb) noexcept;
  void reset() noexcept;

  [[nodiscard]] ScvaComplexEffectType type() const noexcept { return type_; }
  /** Return the canonical SCVA raw selector for the currently selected
   * processor. This is the standalone ADEL counterpart to the C11 backend's
   * live_efx_type() query. */
  [[nodiscard]] bool rawType(std::uint8_t* typeMsb,
                             std::uint8_t* typeLsb) const noexcept;

  [[nodiscard]] bool setRawParameter(std::uint8_t slot,
                                     std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool rawParameterPresent(std::uint8_t slot) const noexcept;
  /** Number of present 1-based SCVA raw slots for the selected type. */
  [[nodiscard]] std::size_t rawParameterCount() const noexcept;
  /** Map a zero-based compact control index to its present 1-based slot, or
   * zero when the index is invalid. */
  [[nodiscard]] std::uint8_t rawParameterSlotAt(
      std::size_t parameterIndex) const noexcept;
  [[nodiscard]] std::uint8_t rawParameter(std::uint8_t slot) const noexcept;
  [[nodiscard]] bool scheduleRawParameter(std::uint8_t slot,
                                          std::uint8_t rawValue) noexcept;
  /** Number of scheduled raw writes currently awaiting native apply. */
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t stateSize() const noexcept;
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  /**
   * Serialize a type-tagged, little-endian envelope around the existing
   * processor payload. Unlike serializeState(), the envelope can be restored
   * into an object currently holding a different effect type.
   */
  [[nodiscard]] std::size_t stateEnvelopeSize() const noexcept;
  [[nodiscard]] bool serializeStateEnvelope(
      std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeStateEnvelope(
      std::span<const std::byte> input) noexcept;

  [[nodiscard]] ScvaEnhancerStereoSample process(
      ScvaEnhancerStereoSample input) noexcept;
  /**
   * Render one resolved SCVA controller lane.  The admitted effect-specific
   * target is selected by type (Enhancer Sensitivity, Flanger/Tremolo/Auto Pan
   * Rate, Spectrum Pan, Stereo Delay Feedback).
   * Unsupported target laws leave the normal processor path unchanged.
   */
  [[nodiscard]] ScvaEnhancerStereoSample processWithControllerOverride(
      ScvaEnhancerStereoSample input, std::uint8_t sourceValue,
      std::uint8_t depth) noexcept;
  /**
   * Render two resolved SCVA controller lanes in sequence. This mirrors the
   * C11 backend's two-lane native target reducer while keeping committed raw
   * parameters unchanged. Unsupported target laws use the normal processor
   * path, matching the single-lane override.
   */
  [[nodiscard]] ScvaEnhancerStereoSample processWithControllerOverrides(
      ScvaEnhancerStereoSample input, std::uint8_t firstSourceValue,
      std::uint8_t firstDepth, std::uint8_t secondSourceValue,
      std::uint8_t secondDepth) noexcept;
  /**
   * Render with an already-reduced effective EFX Level. The committed raw
   * Level slot and pending target values are not rewritten or cancelled;
   * normal DSP history and scheduled countdown state advance as they do for
   * process(). This is the portable ADEL routing seam, not a claim that
   * SCCore uses one target law for every EFX.
   */
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;

private:
  using Processor = std::variant<std::monostate, ScvaStereoEqProcessor,
                                 ScvaEnhancerProcessor,
                                 ScvaStereoDelayProcessor,
                                 ScvaFlangerProcessor,
                                 ScvaModulationProcessor,
                                 ScvaSpectrumProcessor>;

  [[nodiscard]] static bool mapEnhancerSlot(
      std::uint8_t slot, ScvaEnhancerParameter& parameter) noexcept;
  [[nodiscard]] static bool mapStereoDelaySlot(
      std::uint8_t slot, ScvaStereoDelayParameter& parameter) noexcept;
  [[nodiscard]] static bool mapFlangerSlot(
      std::uint8_t slot, ScvaFlangerParameter& parameter) noexcept;
  [[nodiscard]] static bool mapModulationSlot(
      std::uint8_t slot, ScvaModulationParameter& parameter) noexcept;

  ScvaComplexEffectType type_{ScvaComplexEffectType::bypass};
  Processor processor_{};
};

} // namespace gehenna::adel::efx
