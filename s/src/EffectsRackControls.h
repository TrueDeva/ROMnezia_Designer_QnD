// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "EffectRackPresentation.h"
#include <qnd/Equalizer.h>
#include <qnd/DriveCabinet.h>
#include <qnd/RussianFuzz.h>
#include <qnd/CharacterChorus.h>
#include <qnd/TempoEcho.h>
#include <qnd/TapeWarble2.h>
#include <qnd/LongHall.h>
#include <qnd/FetCompressor.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
namespace qnd {
inline constexpr int layerRackMidiControlCount=66;
inline constexpr int originalChorusReturnControl=72;
inline constexpr int layerRackControlCount=73, layerRackFamilyCount=6, legacyMasterRackControlCount=9;
inline constexpr int toneOutputControl=2, toneControlCount=31;
inline constexpr int masterEqOutputControl=legacyMasterRackControlCount;
inline constexpr int masterEqControlCount=toneControlCount-toneOutputControl;
inline constexpr int masterRackControlCount=legacyMasterRackControlCount+masterEqControlCount;
constexpr int masterEqControlForTone(int toneControl) noexcept {
    return masterEqOutputControl+toneControl-toneOutputControl;
}
constexpr int toneControlForMasterEq(int control) noexcept {
    return toneOutputControl+control-masterEqOutputControl;
}
constexpr int masterEqTypeForMode(int mode) noexcept {
    return mode==1?masterGraphicEqType:mode==2?masterParametricEqType:0;
}
constexpr bool toneControlVisible(int mode,int control) noexcept {
    return mode!=0&&(control==toneOutputControl||(mode==1?control>=3&&control<=10:control>=11&&control<toneControlCount));
}
inline constexpr unsigned masterEqInitialized=4u;
inline constexpr std::array<int,6> layerRackOffsets{0,31,44,52,66,70};
inline constexpr bool isOctaverPitchModel(int model) noexcept {return model>=3&&model<=6;}
inline constexpr int warbleSpeedControl=layerRackOffsets[4]+2;
inline constexpr int warbleToleranceControl=warbleSpeedControl+1;
static_assert(warbleToleranceControl+1==70);
inline constexpr int octaverModelControl=70,octaverBypassControl=71;
inline constexpr unsigned layerRackModelFlag(int family,int model) noexcept {return 1u<<unsigned(family==5?18+model:family*3+model);}
inline constexpr std::array<int,6> layerRackCounts{31,13,8,14,4,2};
inline constexpr unsigned starterDeferredFamilies = (1u << 3) | (1u << 4) | (1u << 5);
inline constexpr float starterBlueControl = 50.f;
inline constexpr bool layerEffectModelOff(int family, int model) noexcept {
    return (family == 4 || family == 5) && model == 0;
}
struct RackControlDescriptor {
    const char* id; const char* name; float minimum,maximum,defaultValue;
    const char* options; const char* unit; float displayScale; bool logarithmic;
    bool discrete() const noexcept {return options[0]||std::string_view(unit)=="boolean";}
};
inline constexpr std::array<RackControlDescriptor,layerRackControlCount> layerRackDescriptors{{
    {"tone.model","Model",0.0f,2.0f,0.0f,"Original|Graphic8|Parametric5","",1.0f,false},
    {"tone.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"tone.outputDb","Output",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.0","63 Hz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.1","125 Hz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.2","250 Hz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.3","500 Hz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.4","1 kHz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.5","2 kHz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.6","4 kHz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.graphicDb.7","8 kHz",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.highPass.enabled","HP Enabled",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"tone.highPass.frequency","HP Frequency",20.0f,20000.0f,40.0f,"","Hz",1.0f,true},
    {"tone.highPass.q","HP Q",0.5f,2.0f,0.70710678f,"","Q",1.0f,false},
    {"tone.highPass.slope","HP Slope",0.0f,1.0f,0.0f,"Db12|Db24","dB/octave",1.0f,false},
    {"tone.lowPass.enabled","LP Enabled",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"tone.lowPass.frequency","LP Frequency",20.0f,20000.0f,16000.0f,"","Hz",1.0f,true},
    {"tone.lowPass.q","LP Q",0.5f,2.0f,0.70710678f,"","Q",1.0f,false},
    {"tone.lowPass.slope","LP Slope",0.0f,1.0f,0.0f,"Db12|Db24","dB/octave",1.0f,false},
    {"tone.bell.0.enabled","Bell 1 Enabled",0.0f,1.0f,1.0f,"","boolean",1.0f,false},
    {"tone.bell.0.frequency","Bell 1 Frequency",20.0f,20000.0f,250.0f,"","Hz",1.0f,true},
    {"tone.bell.0.gainDb","Bell 1 Gain",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.bell.0.q","Bell 1 Q",0.3f,8.0f,0.70710678f,"","Q",1.0f,false},
    {"tone.bell.1.enabled","Bell 2 Enabled",0.0f,1.0f,1.0f,"","boolean",1.0f,false},
    {"tone.bell.1.frequency","Bell 2 Frequency",20.0f,20000.0f,1000.0f,"","Hz",1.0f,true},
    {"tone.bell.1.gainDb","Bell 2 Gain",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.bell.1.q","Bell 2 Q",0.3f,8.0f,0.70710678f,"","Q",1.0f,false},
    {"tone.bell.2.enabled","Bell 3 Enabled",0.0f,1.0f,1.0f,"","boolean",1.0f,false},
    {"tone.bell.2.frequency","Bell 3 Frequency",20.0f,20000.0f,4000.0f,"","Hz",1.0f,true},
    {"tone.bell.2.gainDb","Bell 3 Gain",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"tone.bell.2.q","Bell 3 Q",0.3f,8.0f,0.70710678f,"","Q",1.0f,false},
    {"drive.model","Model",0.0f,2.0f,0.0f,"Original|DriveCabinet|RussianFuzz","",1.0f,false},
    {"drive.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"drive.drive.enabled","Drive enabled",0.0f,1.0f,1.0f,"","boolean",1.0f,false},
    {"drive.drive.gain","Drive",0.0f,36.0f,24.0f,"","dB",1.0f,false},
    {"drive.drive.bass","Bass",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"drive.drive.mid","Mid",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"drive.drive.treble","Treble",-12.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"drive.drive.cabinet","Cabinet",0.0f,3.0f,2.0f,"None|Open1x12|Closed2x12|Stack4x12","normalized",1.0f,false},
    {"drive.drive.mic","Microphone",0.0f,1.0f,0.5f,"","normalized",100.0f,false},
    {"drive.drive.output","Output",-36.0f,12.0f,-12.0f,"","dB",1.0f,false},
    {"drive.fuzz.sustain","Sustain",0.0f,1.0f,0.65f,"","normalized",100.0f,false},
    {"drive.fuzz.tone","Tone",0.0f,1.0f,0.5f,"","normalized",100.0f,false},
    {"drive.fuzz.output","Output",-36.0f,12.0f,-12.0f,"","dB",1.0f,false},
    {"chorus.model","Model",0.0f,1.0f,0.0f,"Duet Chorus|CharacterChorus","",1.0f,false},
    {"chorus.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"chorus.character","Character",0.0f,2.0f,0.0f,"MorePresence|WarmCharacter|IrregularMotion","normalized",1.0f,false},
    {"chorus.width","Width",0.0f,1.0f,0.7f,"","normalized",100.0f,false},
    {"chorus.motion","Motion",0.0f,1.5f,1.0f,"","normalized",100.0f,false},
    {"chorus.warmth","Warmth",0.0f,1.0f,0.0f,"","normalized",100.0f,false},
    {"chorus.irregularity","Irregularity",0.0f,1.0f,0.0f,"","normalized",100.0f,false},
    {"chorus.returnDb","Return",-18.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"echo.model","Model",0.0f,1.0f,0.0f,"Original|TempoEcho","",1.0f,false},
    {"echo.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"echo.character","Character",0.0f,2.0f,0.0f,"QuarterStereo|DottedPingPong|DarkTriplet","normalized",1.0f,false},
    {"echo.timeMode","Time mode",0.0f,2.0f,1.0f,"Free|ManualTempo|HostTempo","normalized",1.0f,false},
    {"echo.freeTime","Time",0.1f,8000.0f,375.0f,"","ms",1.0f,true},
    {"echo.manualBpm","Manual tempo",30.0f,300.0f,110.0f,"","BPM",1.0f,false},
    {"echo.division","Division",0.0f,5.0f,3.0f,"ThirtySecond|Sixteenth|Eighth|Quarter|Half|Whole","normalized",1.0f,false},
    {"echo.feel","Feel",0.0f,2.0f,0.0f,"Straight|Dotted|Triplet","normalized",1.0f,false},
    {"echo.feedback","Feedback",0.0f,0.9f,0.42f,"","normalized",100.0f,false},
    {"echo.routing","Routing",0.0f,1.0f,0.0f,"Stereo|PingPong","normalized",1.0f,false},
    {"echo.lowCut","Low Cut",10.0f,1000.0f,100.0f,"","Hz",1.0f,true},
    {"echo.highCut","High Cut",200.0f,18000.0f,6000.0f,"","Hz",1.0f,true},
    {"echo.width","Width",0.0f,1.0f,1.0f,"","normalized",100.0f,false},
    {"echo.returnDb","Return",-18.0f,12.0f,0.0f,"","dB",1.0f,false},
    {"warble.model","Profile",0.0f,2.0f,0.0f,"Off|Warble Blue|Warble Purple","",1.0f,false},
    {"warble.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"warble.speed","Speed",50.0f,100.0f,90.0f,"","",1.0f,false},
    {"warble.tolerance","Tolerance",50.0f,100.0f,90.0f,"","",1.0f,false},
    {"octaver.model","Recipe",0.0f,4.0f,0.0f,"Off|Menace|Scream|Destroy|Beyond Recognition","",1.0f,false},
    {"octaver.bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"chorus.originalReturnDb","Return",-18.0f,12.0f,0.0f,"","dB",1.0f,false}
}};
inline constexpr auto masterRackDescriptors=[] {
    std::array<RackControlDescriptor,masterRackControlCount> descriptors{{

    {"bypass","Bypass",0.0f,1.0f,0.0f,"","boolean",1.0f,false},
    {"hall.length","Length",1.0f,12.0f,6.2f,"","seconds",1.0f,true},
    {"fet.input","Input",0.0f,48.0f,24.0f,"","dB",1.0f,false},
    {"fet.attack","Attack",1.0f,7.0f,4.0f,"","1..7 higher=faster",1.0f,false},
    {"fet.release","Release",1.0f,7.0f,4.0f,"","1..7 higher=faster",1.0f,false},
    {"fet.ratio","Ratio",0.0f,4.0f,0.0f,"Four|Eight|Twelve|Twenty|All","normalized",1.0f,false},
    {"fet.output","Output",-48.0f,12.0f,-24.0f,"","dB",1.0f,false},
    {"fet.sidechain","Detector HP",0.0f,1200.0f,0.0f,"","Hz",1.0f,false},
    {"fet.stereo","Stereo",0.0f,1.0f,0.0f,"Linked|Dual","normalized",1.0f,false}
    }};
    for(int tone=toneOutputControl;tone<toneControlCount;++tone)
        descriptors[masterEqControlForTone(tone)]=layerRackDescriptors[tone];
    return descriptors;
}();
// The Master reuses the Tone laws and keeps its controls in a separate state.
constexpr bool masterRackControlVisible(int type,int control) noexcept {
    if(control==0)return true;
    if(control==1)return type==27; // Long Hall
    if(control<legacyMasterRackControlCount)return type==28; // FET
    return toneControlVisible(masterEqualizerMode(type),toneControlForMasterEq(control));
}
inline bool validRackValue(const RackControlDescriptor& d,float v) noexcept {
    if(std::string_view(d.id)=="fet.sidechain"&&v>0&&v<20)return false;
    return std::isfinite(v)&&v>=d.minimum&&v<=d.maximum&&(!d.discrete()||std::floor(v)==v);
}
inline float rackMidiValue(const RackControlDescriptor& d,float x) noexcept {
    x=std::clamp(x,0.f,1.f);
    const auto id=std::string_view(d.id);
    if(id.starts_with("tone.bell.")&&id.ends_with(".q"))return mitfx::Equalizer::bellQFromNormalized(x);
    if(id=="fet.sidechain")return x==0?0.f:20.f*std::pow(60.f,(x-1.f/127.f)/(1.f-1.f/127.f));
    float v=d.logarithmic?d.minimum*std::pow(d.maximum/d.minimum,x):d.minimum+x*(d.maximum-d.minimum);
    return d.discrete()?std::round(v):v;
}
struct LayerEffectsState {
    std::array<float,layerRackControlCount> values=[] {std::array<float,layerRackControlCount> v{};for(int i=0;i<layerRackControlCount;++i)v[i]=layerRackDescriptors[i].defaultValue;return v;}();
    std::array<int,6> order{0,1,2,3,4,5};
    bool latencyReserved=false; // Sticky 18-frame reservation until Init/load/prepare.
    bool blueLatencyReserved=false; // Sticky native Blue reservation, independent of Purple.
    bool tapeWarbleLatencyReserved=false; // Sticky fixed 24 ms reserve until Init/load/prepare.
    bool legacyPitchTopology=false; // Version5 Octaver owned the common dry/wet pad.
    unsigned starterDeferred=0;
    // Live revisions. State files store only the values.
    std::optional<std::uint32_t> warbleSpeedWrites,warbleToleranceWrites;
    std::optional<std::uint32_t>& warbleWrites(int control) noexcept {
        return control==warbleSpeedControl?warbleSpeedWrites:warbleToleranceWrites;
    }
    int model(int family) const noexcept {return int(values[layerRackOffsets[family]]);}
    bool bypass(int family) const noexcept {return values[layerRackOffsets[family]+1]!=0;}
    bool deferred(int family) const noexcept {return (starterDeferred & (1u << family)) != 0;}
    void hideDeferredModels() noexcept {
        if (!starterDeferred) return;
        for (int family = 3; family < layerRackFamilyCount; ++family) {
            if (!deferred(family)) continue;
            const int offset = layerRackOffsets[family];
            values[offset] = 0.f;
            values[offset + 1] = 1.f;
        }
    }
    bool original() const noexcept {for(int f=0;f<layerRackFamilyCount;++f)if(model(f)!=0||bypass(f)||order[size_t(f)]!=f)return false;return !latencyReserved&&!tapeWarbleLatencyReserved&&!blueLatencyReserved;}
};
inline void initializeStarterRack(LayerEffectsState& rack) noexcept {
    auto& v = rack.values;
    v[0] = 2.f;
    v[2] = -1.f;
    constexpr std::array<float, 3> frequencies{125.f, 750.f, 4500.f};
    constexpr std::array<float, 3> gains{2.f, -2.f, 2.f};
    for (int i = 0; i < 3; ++i) {
        v[20 + 4 * i] = frequencies[size_t(i)];
        v[21 + 4 * i] = gains[size_t(i)];
        v[22 + 4 * i] = .71f;
    }
    v[31] = 1.f;
    v[34] = 12.f;
    v[35] = -1.f;
    v[37] = 2.f;
    v[38] = 1.f;
    v[40] = -8.f;
    v[52] = 1.f;
    v[55] = float(mitfx::EchoTimeMode::HostTempo);
    v[57] = 80.f;
    v[60] = .25f;
    v[66] = 1.f;
    v[warbleSpeedControl] = v[warbleToleranceControl] = starterBlueControl;
    v[octaverModelControl] = 1.f;
    rack.starterDeferred = starterDeferredFamilies;
}
struct MasterEffectsState {
    std::array<float,masterRackControlCount> values=[] {std::array<float,masterRackControlCount> v{};for(int i=0;i<masterRackControlCount;++i)v[i]=masterRackDescriptors[i].defaultValue;return v;}();
    bool latencyReserved=false;
    bool bypass() const noexcept {return values[0]!=0;}
};
inline bool validRackOrder(const std::array<int,4>& order) noexcept {auto sorted=order;std::sort(sorted.begin(),sorted.end());return sorted==std::array<int,4>{0,1,2,3};}
inline unsigned packRackOrder(const std::array<int,4>& order) noexcept {unsigned v=0;for(int i=0;i<4;++i)v|=unsigned(order[i])<<(2*i);return v;}
inline std::array<int,4> unpackRackOrder(unsigned v) noexcept {return {int(v&3),int((v>>2)&3),int((v>>4)&3),int((v>>6)&3)};}
inline bool validLayerRackOrder(const std::array<int,6>& order) noexcept {auto sorted=order;std::sort(sorted.begin(),sorted.end());return sorted==std::array<int,6>{0,1,2,3,4,5};}
inline unsigned packLayerRackOrder(const std::array<int,6>& order) noexcept {unsigned v=0;for(int i=0;i<6;++i)v|=unsigned(order[i])<<(3*i);return v;}
inline std::array<int,6> unpackLayerRackOrder(unsigned v) noexcept {return {int(v&7),int((v>>3)&7),int((v>>6)&7),int((v>>9)&7),int((v>>12)&7),int((v>>15)&7)};}
inline std::array<int,6> appendWarbleRackOrder(const std::array<int,4>& order) noexcept {return {order[0],order[1],order[2],order[3],4,5};}
inline std::array<int,6> appendOctaverRackOrder(const std::array<int,5>& order) noexcept {return {order[0],order[1],order[2],order[3],order[4],5};}
inline int layerRackFamily(int control) noexcept {if(control==originalChorusReturnControl)return 2;if(control<0||control>=layerRackControlCount)return -1;for(int family=0;family<layerRackFamilyCount;++family)if(control>=layerRackOffsets[size_t(family)]&&control<layerRackOffsets[size_t(family)]+layerRackCounts[size_t(family)])return family;return -1;}
inline bool layerRackControlVisible(const LayerEffectsState& s,int family,int control) noexcept {
    if(layerRackFamily(control)!=family)return false;const int first=layerRackOffsets[family],m=s.model(family);
    if(control==originalChorusReturnControl)return m==0;
    if(control<=first+1)return true;if(m==0)return false;
    if(family==0)return toneControlVisible(m,control);
    if(family==1)return m==1?control>=33&&control<=40:control>=41;
    return true;
}
inline bool layerRackControlEditable(const LayerEffectsState& s,int family,int control) noexcept {
    if(!layerRackControlVisible(s,family,control))return false;
    if(family==1&&control==39&&s.values[38]==0)return false;
    if(family==3&&control==56&&s.values[55]!=0)return false;
    if(family==3&&(control==58||control==59)&&s.values[55]==0)return false;
    return true;
}
inline mitfx::EqualizerParameters equalizerFromToneControls(const float* values,int mode,bool enabled) noexcept {
    mitfx::EqualizerParameters p;
    p.enabled=enabled;
    p.mode=mode==2?mitfx::EqMode::Parametric5:mitfx::EqMode::Graphic8;
    p.outputDb=values[0];
    for(int i=0;i<8;++i)p.graphicDb[i]=values[1+i];
    p.highPass={values[9]!=0,values[10],values[11],static_cast<mitfx::EqSlope>(int(values[12]))};
    p.lowPass={values[13]!=0,values[14],values[15],static_cast<mitfx::EqSlope>(int(values[16]))};
    for(int i=0;i<3;++i){const int n=17+i*4;p.bells[i]={values[n]!=0,values[n+1],values[n+2],values[n+3]};}
    return mitfx::Equalizer::sanitize(p);
}
inline mitfx::EqualizerParameters rackEqualizer(const LayerEffectsState& s) noexcept {
    return equalizerFromToneControls(s.values.data()+toneOutputControl,s.model(0),!s.bypass(0));
}
inline mitfx::EqualizerParameters rackMasterEqualizer(const MasterEffectsState& s,int type) noexcept {
    return equalizerFromToneControls(s.values.data()+masterEqOutputControl,masterEqualizerMode(type),!s.bypass());
}
inline mitfx::DriveCabinetParameters rackDrive(const LayerEffectsState& s,float amount) noexcept {
    mitfx::DriveCabinetParameters p;p.enabled=!s.bypass(1);p.mix=amount;p.driveEnabled=s.values[33]!=0;p.gainDb=s.values[34];p.bassDb=s.values[35];p.midDb=s.values[36];p.trebleDb=s.values[37];p.cabinet=static_cast<mitfx::Cabinet>(int(s.values[38]));p.microphone=s.values[39];p.outputDb=s.values[40];return mitfx::DriveCabinet::sanitize(p);
}
inline mitfx::RussianFuzzParameters rackFuzz(const LayerEffectsState& s,float amount) noexcept {return mitfx::RussianFuzz::sanitize({!s.bypass(1),s.values[41],s.values[42],s.values[43],amount});}
inline mitfx::CharacterChorusParameters rackChorus(const LayerEffectsState& s,float amount) noexcept {return mitfx::CharacterChorus::sanitize({!s.bypass(2),amount,s.values[47],s.values[48],s.values[49],s.values[50],s.values[51]});}
inline mitfx::TempoEchoParameters rackEcho(const LayerEffectsState& s,float amount,double hostBpm=0) noexcept {
    mitfx::TempoEchoParameters p;p.enabled=!s.bypass(3);p.mix=amount;p.timeMode=static_cast<mitfx::EchoTimeMode>(int(s.values[55]));p.freeTimeMs=s.values[56];p.manualBpm=s.values[57];p.division=static_cast<mitfx::EchoDivision>(int(s.values[58]));p.feel=static_cast<mitfx::EchoFeel>(int(s.values[59]));p.feedback=s.values[60];p.routing=static_cast<mitfx::EchoRouting>(int(s.values[61]));p.lowCutHz=s.values[62];p.highCutHz=s.values[63];p.width=s.values[64];p.returnDb=s.values[65];p.hostBpm=hostBpm;return mitfx::TempoEcho::sanitize(p);
}
inline mitfx::TapeWarble2Parameters rackWarble(const LayerEffectsState& s,float amount) noexcept {
    return mitfx::TapeWarble2::sanitize({s.model(4)==1&&!s.bypass(4),s.values[warbleSpeedControl],s.values[warbleToleranceControl],std::clamp(amount,0.f,1.f)*100.f});
}
inline mitfx::LongHallParameters rackHall(const MasterEffectsState& s,float amount) noexcept {return mitfx::LongHall::sanitize({!s.bypass(),amount,s.values[1]});}
inline mitfx::FetCompressorParameters rackFet(const MasterEffectsState& s,float amount) noexcept {
    mitfx::FetCompressorParameters p;p.enabled=!s.bypass();p.mix=amount;p.inputDb=s.values[2];p.attack=s.values[3];p.release=s.values[4];p.ratio=static_cast<mitfx::FetRatio>(int(s.values[5]));p.outputDb=s.values[6];p.sidechainHz=s.values[7];p.stereo=static_cast<mitfx::FetStereo>(int(s.values[8]));return mitfx::FetCompressor::sanitize(p);
}
inline void applyChorusCharacter(LayerEffectsState& s,int voice) noexcept {const auto p=mitfx::CharacterChorus::forVoice(static_cast<mitfx::ChorusVoice>(voice));s.values[46]=float(voice);s.values[47]=p.width;s.values[48]=p.motion;s.values[49]=p.warmth;s.values[50]=p.irregularity;s.values[51]=p.returnDb;}
inline float applyEchoCharacter(LayerEffectsState& s,int voice) noexcept {const auto p=mitfx::TempoEcho::forVoice(static_cast<mitfx::EchoVoice>(voice));s.values[54]=float(voice);s.values[55]=float(p.timeMode);s.values[56]=p.freeTimeMs;s.values[57]=p.manualBpm;s.values[58]=float(p.division);s.values[59]=float(p.feel);s.values[60]=p.feedback;s.values[61]=float(p.routing);s.values[62]=p.lowCutHz;s.values[63]=p.highCutHz;s.values[64]=p.width;s.values[65]=p.returnDb;return p.mix;}
} // namespace qnd
