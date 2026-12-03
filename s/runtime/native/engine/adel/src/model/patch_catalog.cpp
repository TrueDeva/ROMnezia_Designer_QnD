#include "gehenna/adel/patch_catalog.h"

namespace gehenna::adel {
namespace {

constexpr std::string_view evidence =
    "research/profiles/moondragon-vst-homage/program-profile.csv";

constexpr std::array catalog{
    PatchDescriptor{"gm.049.string-ensemble-1", "String Ensemble 1", "Ensemble", 0, 0, 48, evidence},
    PatchDescriptor{"gm.001.acoustic-grand-piano", "Acoustic Grand Piano", "Piano", 0, 0, 0, evidence},
    PatchDescriptor{"gm.047.orchestral-harp", "Orchestral Harp", "Strings", 0, 0, 46, evidence},
    PatchDescriptor{"gm.034.electric-bass-finger", "Electric Bass (finger)", "Bass", 0, 0, 33, evidence},
    PatchDescriptor{"gm.026.acoustic-guitar-steel", "Acoustic Guitar (steel)", "Guitar", 0, 0, 25, evidence},
    PatchDescriptor{"gm.057.trumpet", "Trumpet", "Brass", 0, 0, 56, evidence},
    PatchDescriptor{"gm.074.flute", "Flute", "Pipe", 0, 0, 73, evidence},
    PatchDescriptor{"gm.048.timpani", "Timpani", "Strings", 0, 0, 47, evidence},
};

} // namespace

std::span<const PatchDescriptor> proofOfConceptPatches() noexcept {
  return catalog;
}

std::array<RenderEvent, 3>
makePatchSelectionEvents(const PatchDescriptor& patch,
                         const std::uint8_t channel,
                         const std::uint32_t sampleOffset) noexcept {
  const auto midiChannel = static_cast<std::uint8_t>(channel & 0x0fU);
  return {{
      {sampleOffset, EventType::midi1,
       {static_cast<std::uint8_t>(0xb0U | midiChannel), 0, patch.bankMsb}, 3, {}},
      {sampleOffset, EventType::midi1,
       {static_cast<std::uint8_t>(0xb0U | midiChannel), 32, patch.bankLsb}, 3, {}},
      {sampleOffset, EventType::midi1,
       {static_cast<std::uint8_t>(0xc0U | midiChannel), patch.program, 0}, 2, {}},
  }};
}

} // namespace gehenna::adel
