#include "gehenna/adel/efx/scva_enhancer_mixer.h"

namespace gehenna::adel::efx {

ScvaEnhancerMixFrame ScvaEnhancerInsertionMixer::process(
    const std::span<const ScvaInsertionPartFrame, scvaInsertionPartCount> parts) noexcept {
  ScvaEnhancerMixFrame frame;
  for (const auto& part : parts) {
    auto& destination = part.efxAssigned ? frame.efxInput : frame.normalOutput;
    destination.left += part.audio.left;
    destination.right += part.audio.right;
  }
  frame.efxOutput = enhancer_.process(frame.efxInput);
  frame.mainOutput = {
    frame.normalOutput.left + frame.efxOutput.left,
    frame.normalOutput.right + frame.efxOutput.right,
  };
  return frame;
}

} // namespace gehenna::adel::efx
