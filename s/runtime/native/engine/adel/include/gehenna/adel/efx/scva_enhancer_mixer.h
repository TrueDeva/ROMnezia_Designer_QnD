#pragma once

#include "gehenna/adel/efx/scva_enhancer.h"

#include <cstddef>
#include <span>

namespace gehenna::adel::efx {

constexpr std::size_t scvaInsertionPartCount = 16U;

struct ScvaInsertionPartFrame {
  ScvaEnhancerStereoSample audio{};
  bool efxAssigned{};
};

struct ScvaEnhancerMixFrame {
  ScvaEnhancerStereoSample normalOutput{};
  ScvaEnhancerStereoSample efxInput{};
  ScvaEnhancerStereoSample efxOutput{};
  ScvaEnhancerStereoSample mainOutput{};
};

/**
 * One shared SCVA Enhancer insertion path for one 16-part module.
 *
 * Inputs are already-panned stereo part samples. Assigned parts are summed
 * before the single processor; bypassed parts remain on the normal path. This
 * class intentionally stops at the post-EFX node: common EQ and system-effect
 * send gain laws belong to later stages.
 */
class ScvaEnhancerInsertionMixer {
public:
  void reset() noexcept { enhancer_.reset(); }

  [[nodiscard]] ScvaEnhancerProcessor& enhancer() noexcept { return enhancer_; }
  [[nodiscard]] const ScvaEnhancerProcessor& enhancer() const noexcept {
    return enhancer_;
  }

  [[nodiscard]] ScvaEnhancerMixFrame process(
      std::span<const ScvaInsertionPartFrame, scvaInsertionPartCount> parts) noexcept;

private:
  ScvaEnhancerProcessor enhancer_;
};

} // namespace gehenna::adel::efx
