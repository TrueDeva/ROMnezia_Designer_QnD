#pragma once

#include "gehenna/adel/efx/scva_complex_effects.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaCompositePreviewTopology : std::uint8_t {
  series,
  parallel,
};

/**
 * Opt-in composition owner for component processors already implemented by
 * ADEL. This is intentionally not wired to the 65-entry SCVA selector: it is
 * a deterministic preview/future-dispatcher seam, not a claim that SCCore's
 * composite wet/dry or parameter-routing laws have been recovered.
 *
 * Series chains return one sequentially processed sample. Parallel chains
 * expose each branch independently through processParallel(); the caller owns
 * the final branch mix until the hardware routing law is evidenced.
 */
class ScvaCompositePreview final {
public:
  static constexpr std::size_t maxStages = 5U;
  /** Highest addressable SCVA raw parameter slot. Slots are 1-based. */
  static constexpr std::uint8_t maxRawParameterSlot = 20U;
  static constexpr std::uint32_t stateEnvelopeMagic = 0x53435643U;
  static constexpr std::uint32_t stateEnvelopeVersion = 1U;
  static constexpr std::size_t stateEnvelopeHeaderBytes = 20U;

  ScvaCompositePreview() noexcept;

  [[nodiscard]] bool configure(
      std::span<const ScvaComplexEffectType> stages,
      ScvaCompositePreviewTopology topology) noexcept;
  [[nodiscard]] bool configureFromRegistry(
      std::span<const std::uint8_t> componentFlattenedIds,
      ScvaCompositePreviewTopology topology) noexcept;

  void reset() noexcept;

  [[nodiscard]] std::size_t stageCount() const noexcept { return stage_count_; }
  [[nodiscard]] ScvaCompositePreviewTopology topology() const noexcept {
    return topology_;
  }
  [[nodiscard]] ScvaComplexEffectType stageType(
      std::size_t stage) const noexcept;
  /** Return the canonical SCVA raw identity for an active stage. */
  [[nodiscard]] bool stageRawType(std::size_t stage, std::uint8_t* typeMsb,
                                  std::uint8_t* typeLsb) const noexcept;

  [[nodiscard]] bool setStageRawParameter(
      std::size_t stage, std::uint8_t slot, std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool stageRawParameterPresent(
      std::size_t stage, std::uint8_t slot) const noexcept;
  /** Number of exposed raw controls for a configured stage. */
  [[nodiscard]] std::size_t stageParameterCount(
      std::size_t stage) const noexcept;
  /** Return the 1-based raw slot at a compact control index, or 0 when the
   * stage/index is invalid. The index is zero-based and follows SCVA slot
   * order, so sparse slots remain hidden from UI callers. */
  [[nodiscard]] std::uint8_t stageParameterSlotAt(
      std::size_t stage, std::size_t parameterIndex) const noexcept;
  [[nodiscard]] std::uint8_t stageRawParameter(
      std::size_t stage, std::uint8_t slot) const noexcept;
  [[nodiscard]] bool scheduleStageRawParameter(
      std::size_t stage, std::uint8_t slot, std::uint8_t rawValue) noexcept;
  /** Total scheduled raw writes across all configured preview stages. */
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  void cancelScheduledParameters() noexcept;

  [[nodiscard]] std::size_t stateEnvelopeSize() const noexcept;
  [[nodiscard]] bool serializeStateEnvelope(
      std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeStateEnvelope(
      std::span<const std::byte> input) noexcept;

  [[nodiscard]] ScvaEnhancerStereoSample processSeries(
      ScvaEnhancerStereoSample input) noexcept;
  /**
   * Series preview with a host-supplied effective EFX Level. The committed
   * raw Level slots and pending target values are not rewritten or cancelled;
   * normal DSP history and scheduled countdown state advance. This is a
   * portable control seam, not recovered SCCore composite routing law.
   */
  [[nodiscard]] ScvaEnhancerStereoSample processSeriesWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;
  /** Apply one host-supplied effective raw Level per active stage. The span
   * must contain exactly stageCount() entries; otherwise the chain is not
   * advanced and input is returned unchanged. */
  [[nodiscard]] ScvaEnhancerStereoSample processSeriesWithLevelOverrides(
      ScvaEnhancerStereoSample input,
      std::span<const std::uint8_t> rawLevels) noexcept;
  [[nodiscard]] std::size_t processParallel(
      ScvaEnhancerStereoSample input,
      std::span<ScvaEnhancerStereoSample> outputs) noexcept;
  /**
   * Parallel preview with the same non-mutating effective-Level seam applied
   * independently to each admitted branch.
   */
  [[nodiscard]] std::size_t processParallelWithLevelOverride(
      ScvaEnhancerStereoSample input,
      std::span<ScvaEnhancerStereoSample> outputs,
      std::uint8_t rawLevel) noexcept;
  /** Apply one host-supplied effective raw Level per active branch. The span
   * must contain exactly stageCount() entries; otherwise no branch advances. */
  [[nodiscard]] std::size_t processParallelWithLevelOverrides(
      ScvaEnhancerStereoSample input,
      std::span<ScvaEnhancerStereoSample> outputs,
      std::span<const std::uint8_t> rawLevels) noexcept;

private:
  [[nodiscard]] static bool mapRegistryComponent(
      std::uint8_t flattenedId, ScvaComplexEffectType& type) noexcept;

  std::array<ScvaComplexEffects, maxStages> stages_{};
  std::array<ScvaComplexEffectType, maxStages> types_{};
  std::size_t stage_count_{0U};
  ScvaCompositePreviewTopology topology_{ScvaCompositePreviewTopology::series};
};

} // namespace gehenna::adel::efx
