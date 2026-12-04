// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <span>

namespace qnd {
// Presentation indices are never DSP identities or learned Type CC values.
// DSP/state/MIDI identities remain independent of this family presentation.
enum class MasterEffectFamily : int { off, canvas, reverb, shimmer, compressor, modulation, psx, equalizer };
inline constexpr std::array<const char*,8> masterEffectFamilyNames{{
    "Off","Canvas","Reverb","Shimmer","Compressor","Modulation","Console","EQ"}};
inline constexpr std::array<int,1> offFamilyTypes{{0}};
inline constexpr int masterGraphicEqType = 29, masterParametricEqType = 30;
inline constexpr std::array<int,2> equalizerFamilyTypes{{masterParametricEqType,masterGraphicEqType}};
constexpr int masterEqualizerMode(int type) noexcept {
    return type==masterGraphicEqType?1:type==masterParametricEqType?2:0;
}
inline constexpr std::array<int,2> compressorFamilyTypes{{28,4}};
inline constexpr std::array<int,9> canvasFamilyTypes{{5,6,7,8,9,10,11,12,13}};
inline constexpr std::array<int,4> reverbFamilyTypes{{27,1,23,25}};
inline constexpr std::array<int,2> shimmerFamilyTypes{{26,24}}, modulationFamilyTypes{{2,3}};
inline constexpr std::array<int,9> psxFamilyTypes{{14,15,16,17,18,19,20,21,22}};
constexpr std::span<const int> masterFamilyTypes(MasterEffectFamily family) noexcept {
    switch(family) {
        case MasterEffectFamily::canvas:return canvasFamilyTypes;
        case MasterEffectFamily::reverb:return reverbFamilyTypes;
        case MasterEffectFamily::shimmer:return shimmerFamilyTypes;
        case MasterEffectFamily::compressor:return compressorFamilyTypes;
        case MasterEffectFamily::modulation:return modulationFamilyTypes;
        case MasterEffectFamily::psx:return psxFamilyTypes;
        case MasterEffectFamily::equalizer:return equalizerFamilyTypes;
        default:return offFamilyTypes;
    }
}
constexpr const char* masterFamilyLabel(MasterEffectFamily family) noexcept {
    const int index=static_cast<int>(family);
    return index>=0&&index<int(masterEffectFamilyNames.size())?masterEffectFamilyNames[std::size_t(index)]:"Off";
}
constexpr MasterEffectFamily masterFamilyForType(int type) noexcept {
    if(type>=5&&type<=13)return MasterEffectFamily::canvas;
    if(type>=14&&type<=22)return MasterEffectFamily::psx;
    switch(type) {
        case 1:case 23:case 25:case 27:return MasterEffectFamily::reverb;
        case 24:case 26:return MasterEffectFamily::shimmer;
        case 4:case 28:return MasterEffectFamily::compressor;
        case 2:case 3:return MasterEffectFamily::modulation;
        case masterGraphicEqType:case masterParametricEqType:return MasterEffectFamily::equalizer;
        default:return MasterEffectFamily::off;
    }
}
constexpr bool masterFamilyContains(MasterEffectFamily family,int type) noexcept {
    for(const auto candidate:masterFamilyTypes(family))if(type==candidate)return true;
    return false;
}
constexpr int masterFamilyDefaultType(MasterEffectFamily family) noexcept {
    return masterFamilyTypes(family).front();
}
constexpr int masterFamilySelectionType(MasterEffectFamily family,int currentType) noexcept {
    return masterFamilyContains(family,currentType)?currentType:masterFamilyDefaultType(family);
}
} // namespace qnd
