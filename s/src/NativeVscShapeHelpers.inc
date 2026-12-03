// Included inside the generated, isolated native namespace only.
// This is a Designer extension, not a claim about original Roland controls.
namespace {
std::array<float,8U> designerEligibleShape(unsigned profile,unsigned tone,unsigned partial,
                                         const std::array<float,8U>& shape) noexcept {
  std::array<float,8U> result{};
  const auto mask = qnd::nativeVscControlMask(profile,tone,partial);
  for (unsigned control=0; control<7; ++control)
    if (mask & (1U<<control)) result[control]=shape[control];
  return result;
}
std::uint16_t designerDuration(std::uint16_t ticks, float amount) noexcept {
  if (amount == 0.0F) return ticks; // preserve Original before any arithmetic
  constexpr double tickSeconds = 500.0 / 44100.0;
  const auto seconds = std::clamp((double(ticks) * tickSeconds + .001) *
      std::exp2(4.0 * double(amount)) - .001, 0.0, 120.0);
  return static_cast<std::uint16_t>(std::clamp(std::llround(seconds / tickSeconds),
                                             0LL, 65535LL));
}
void designerShapeDurations(std::array<std::uint16_t, 5U>& durations,
                           const std::array<float, 8U>& shape,
                           std::size_t family) noexcept {
  for (std::size_t i = 0; i < durations.size(); ++i)
    durations[i] = designerDuration(durations[i], shape[family + (i < 2 ? 0 : i < 4 ? 1 : 2)]);
}
float designerCutoff(float original, float amount) noexcept {
  return amount == 0.0F ? original : original + amount * 2400.0F;
}
std::uint16_t designerRemaining(std::uint16_t remaining,
                               std::uint16_t oldDuration,
                               std::uint16_t newDuration) noexcept {
  return static_cast<std::uint16_t>(std::clamp(std::llround(
      double(remaining) * std::max<unsigned>(1U, newDuration) /
      std::max<unsigned>(1U, oldDuration)), 1LL, 65535LL));
}
}
