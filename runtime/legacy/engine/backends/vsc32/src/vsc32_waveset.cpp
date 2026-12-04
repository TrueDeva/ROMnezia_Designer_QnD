#include "gehenna/adel/backends/vsc32_waveset.h"

#include "gehenna/adel/types.h"

#include <array>
#include <limits>

namespace gehenna::adel::backends {
namespace {

constexpr std::array profiles{
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc55,
    "roland.vsc32.sc55",
    "VSC 3.2 SC-55-compatible software set",
    "vsc55.dat",
    1807804U,
    422588U,
    1385216U,
    "397804c02ec7b1fc57b842fd6a1a331ebf9962404538b57f2c8d01732e6647cb"},
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc88,
    "roland.vsc32.sc88",
    "VSC 3.2 SC-88-compatible software set",
    "vsc88.dat",
    2820984U,
    428408U,
    2392576U,
    "9c37024333e0f7fb26c4be20ad0bf50368fb3baf83ed9719fedbb249abb4d9f2"},
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc88pro,
    "roland.vsc32.sc88pro",
    "VSC 3.2 SC-88Pro-compatible software set",
    "vsc88pro.dat",
    3965564U,
    441212U,
    3524352U,
    "add215cbb6be16d50d589b8743d740a1645baf37d924d2cda7594659ad3f8393"},
};

const std::array rackProfiles{
  RackProfileDescriptor{
    "roland.vsc32.sc55",
    "Roland Virtual Sound Canvas 3.2 (SC-55 mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank drives the melodic realtime alpha; SC-55 hardware equivalence is not claimed."},
  RackProfileDescriptor{
    "roland.vsc32.sc88",
    "Roland Virtual Sound Canvas 3.2 (SC-88 mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank drives the melodic realtime alpha; SC-88 hardware equivalence is not claimed."},
  RackProfileDescriptor{
    "roland.vsc32.sc88pro",
    "Roland Virtual Sound Canvas 3.2 (SC-88Pro mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank drives the melodic realtime alpha; SC-88Pro hardware equivalence is not claimed."},
};

std::uint32_t readLittleEndian24(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return std::to_integer<std::uint32_t>(bytes[offset]) |
         (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
         (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U);
}

} // namespace

std::span<const Vsc32ProfileDescriptor> vsc32Profiles() noexcept {
  return profiles;
}

std::span<const RackProfileDescriptor> vsc32RackProfiles() noexcept {
  return rackProfiles;
}

Vsc32ContainerLayout inspectVsc32Container(
    const std::span<const std::byte> bytes) noexcept {
  Vsc32ContainerLayout result;
  constexpr std::size_t minimumHeaderBytes = 84U;
  constexpr std::size_t declaredSizeOffset = 0x20U;
  constexpr std::size_t pcmOffsetOffset = 0x28U;
  if (bytes.size() < minimumHeaderBytes ||
      bytes.size() > std::numeric_limits<std::uint32_t>::max())
    return result;

  result.declaredBytes = readLittleEndian24(bytes, declaredSizeOffset);
  result.pcmOffset = readLittleEndian24(bytes, pcmOffsetOffset);
  if (result.declaredBytes != bytes.size() ||
      result.pcmOffset < minimumHeaderBytes ||
      result.pcmOffset >= result.declaredBytes)
    return result;

  result.structurallyValid = true;
  result.definitionBytes = result.pcmOffset;
  result.wavePayloadBytes = result.declaredBytes - result.pcmOffset;
  // XOR reversal and byte de-transposition preserve length. The mapped VSC
  // scalar renderer consumes one signed 8-bit sample per payload byte.
  result.pcmSampleValues = result.wavePayloadBytes;
  return result;
}

const Vsc32ProfileDescriptor* identifyVsc32Container(
    const std::span<const std::byte> bytes) {
  const auto layout = inspectVsc32Container(bytes);
  if (!layout.structurallyValid) return nullptr;

  const auto digest = sha256(bytes).hex();
  for (const auto& profile : profiles) {
    if (bytes.size() == profile.sourceBytes && digest == profile.sha256 &&
        layout.definitionBytes == profile.definitionBytes &&
        layout.pcmSampleValues == profile.pcmSampleValues)
      return &profile;
  }
  return nullptr;
}

} // namespace gehenna::adel::backends
