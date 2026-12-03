#include "BackendLibrary.h"
#include "CanvasGenerated.h"
#include "CanvasFullProjection.h"
#include "CanvasFullLibrary.h"
#include "VirtualGenerated.h"
#include "GeneratedLibrary.h"
#include "Gm98GeneratedBank.h"
#include "LegacyBackends.h"
#include "PatchLevels.h"
#include "ScvaDrums.h"
#include "NativeVscControlEvidence.h"
#include "gehenna/adel/backend.h"
#include "gehenna/adel/backends/gm98_backend.h"
#include "gehenna/adel/backends/sc88_backend.h"
#include "gehenna/adel/backends/sc88_realtime.h"
#include "gehenna/adel/backends/vsc32_pitch.h"
#include "gehenna/adel/backends/vsc32_waveset.h"
#if QND_HAS_MU10_EVIDENCE_BACKEND
#include "gehenna/adel/backends/mu10_backend.h"
#include "mu10_note_path_c582_candidate.h"
#include QND_MU10_EVIDENCE_SELECTOR_ROW_HEADER
#include "mu10_selected_row_stage.h"
#include "mu10_selector_threshold.h"
#include "mu10/threshold_source.h"
#include "mu10/wave_address_candidate.h"
#include "mu10/rom_voice_data_candidate.h"
#endif
#if QND_HAS_MU10_OBOE_BACKEND
#include "mu10_experimental_backend.h"
#include "qnd_mu10_generated.h"
#include <juce_cryptography/juce_cryptography.h>
#endif
#include "qnd_vsc32_native/adel/backend.h"
#include "qnd_vsc32_native/adel/backends/vsc32_backend.h"
#include "qnd_vsc32_native/adel/backends/vsc32_realtime.h"
#include "qnd_vsc32_native/adel/backends/vsc32_waveset.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>

namespace qnd {
namespace {
using namespace gehenna::adel;
using namespace gehenna::adel::backends;
namespace native = qnd_vsc32_native::adel;
namespace nativeVsc = qnd_vsc32_native::adel::backends;
extern const char* const catalogMetadata[5180];
const PatchControlProfile unavailableLayerControls;

PatchControlProfile prepareLayerControls(const PatchControlEngine* engine,const Patch& patch,
    const std::vector<std::string>& sourceFingerprints) {
    auto profile=engine ? engine->patchControlProfile(patch.bankMsb,patch.bankLsb,patch.program)
                        : PatchControlProfile{};
    if(patch.object==PatchObject::drumKit && patch.id.starts_with("roland.scva.")) {
        profile.runtimeFidelity="Factory SCVA GS kit mappings, native PCM and TVA table/shape/time mapping; alpha waveform/filter runtime. Original-engine audio parity remains unestablished.";
    }
    if(patch.id.starts_with("roland.sc88.sc88-map.")) {
        profile.runtimeFidelity="SC-88 QnD dry alpha: TVA/TVF shaping uses provisional QnD adapters; the archived ADEL TVA path applies a provisional 4x Release duration scale before QnD shaping, not a native SC-88 law. Native field roles, units, curves and reader joins are unverified. QnD's four-tap sampler applies SCCore 1.1.6 software-reference coefficient data; equivalence to SCCore's interpolation algorithm, native SC-88 interpolation law and hardware/audio parity are unverified.";
        for(auto& control:profile.controls) {
            if(control.enabled())
                control.editRestriction="SC-88 native envelope and filter mappings are unverified. Saved shaping still plays.";
        }
    }
    profile.sourceFingerprints.insert(profile.sourceFingerprints.end(),
        sourceFingerprints.begin(),sourceFingerprints.end());
    finalizeControlProfile(profile,patch.id);
    return profile;
}

template<class Fingerprint>
std::string sourceFingerprint(const Fingerprint& source) {
    // These are model-input labels, never owner-media filesystem paths. Include
    // every prepared-model input because shared tables may affect a patch.
    return "model-input:"+source.logicalName+";sha256="+source.sha256.hex()+
        ";bytes="+std::to_string(source.size)+";role="+std::to_string(static_cast<int>(source.role))+
        ";evidence="+std::to_string(static_cast<int>(source.evidence));
}
std::vector<std::string> modelSourceFingerprints(const PreparedModel& model) {
    std::vector<std::string> result;
    result.reserve(model.fingerprints().size());
    for(const auto& source:model.fingerprints())result.push_back(sourceFingerprint(source));
    return result;
}

std::string pathUtf8(const std::filesystem::path& path) {
    const auto text=path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()),text.size());
}
std::filesystem::path generatedMediaIoRoot(const std::filesystem::path& folder)
{
    auto root = std::filesystem::absolute(folder);
#if JUCE_WINDOWS
    // The cache may be opened by a DAW without a long-path manifest.
    root.make_preferred();
    if (root.native().starts_with(LR"(\\?\)") || root.native().starts_with(LR"(\\.\)"))
        return root;
    const auto native = root.lexically_normal().native();
    if (native.starts_with(LR"(\\)"))
        return std::filesystem::path(LR"(\\?\UNC\)" + native.substr(2));
    return std::filesystem::path(LR"(\\?\)" + native);
#else
    return root;
#endif
}

enum class PatchKind { vsc,gm,canvas,scvaDrum,legacy,mu10,unavailable };
PatchKind patchKind(const Patch& patch) {
    if(patch.id.starts_with("yamaha.mu10.experimental.")) return PatchKind::mu10;
    if(patch.id.starts_with("roland.vsc32.")) return PatchKind::vsc;
    if(patch.id.starts_with("microsoft.gm98.")) return PatchKind::gm;
    if(patch.id.starts_with("roland.scva.") && patch.object==PatchObject::drumKit)return PatchKind::scvaDrum;
    if(patch.id.starts_with("roland.sc88.") || patch.id.starts_with("roland.scva.")) return PatchKind::canvas;
    if(patch.id.starts_with("roland.sc55.") || patch.id.starts_with("roland.mt32.")) return PatchKind::legacy;
    return PatchKind::unavailable;
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Missing owner file: " + path.filename().string());
    const auto count = input.tellg();
    if (count <= 0 || count > 64 * 1024 * 1024)
        throw std::runtime_error("Invalid owner file size: " + path.filename().string());
    std::vector<std::byte> bytes(static_cast<std::size_t>(count));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), count))
        throw std::runtime_error("Unable to read owner file: " + path.filename().string());
    return bytes;
}

// Legacy shared-sampler diagnostic, derived from lane04's earlier alpha mapping.
// Input recipe: 04_vsc32/worktrees/vsc32-pitch-fix/engine/backends/vsc32/
// src/vsc32_backend.cpp, SHA256:
// 84ae1c53a667280fda7669cd714ef3b47848704a4878c83786c5fc4b2eca7868.
// Exact owner-container hashes are checked by identifyVsc32Container before
// parsing. This consumes VSC software data; no hardware identity is inferred.
// This is retained only for historical filter diagnostics. Production VSC
// layers below use the isolated current native renderer, not this recipe.
struct VscBank {
    VscNativeTables native;
    std::vector<std::string> sourceFingerprints;
    std::vector<VscFilterRecipe> filterRecipes;
    std::vector<Sc88PreparedDryWave> waves;
    std::vector<Sc88DryAlphaPatch> patches;
    Sc88DryInterpolationKernel interpolation;
};
// The current ADEL ABI deliberately differs from the archived shared engines.
// A build-local namespaced snapshot isolates both code and types; no native
// EngineInstance or RenderEvent crosses the archived ADEL virtual boundary.
struct NativeVscBank {
    std::unique_ptr<native::Backend> backend;
    std::shared_ptr<const native::PreparedModel> model;
    std::array<nativeVsc::Vsc32DefinitionTopology,3> topology;
    std::vector<std::string> sourceFingerprints;
    std::filesystem::path ownerFolder;
    bool fullGenerated{};
};
struct BankCache {
    std::mutex mutex;
    std::string key,problems;
    std::weak_ptr<NativeVscBank> vsc;
    std::weak_ptr<const PreparedModel> gm,canvas;
    std::weak_ptr<const ScvaDrumPlayback> scvaDrums;
    bool hadScvaDrums{};
    bool hadVsc{},hadGm{},hadCanvas{};
};
BankCache& bankCache() {static BankCache cache;return cache;}
std::filesystem::path vscModulePath(const std::filesystem::path& folder) {
    auto module=folder/"VSC.vxd";
    std::error_code error;
#ifdef QND_DEFAULT_VSC_MODULE
    if(!std::filesystem::is_regular_file(module,error))module=std::filesystem::path(QND_DEFAULT_VSC_MODULE);
#endif
    return module;
}
std::string mediaCacheKey(const std::filesystem::path& folder) {
    std::error_code error;
    auto key=pathUtf8(std::filesystem::absolute(folder,error).lexically_normal());
    for(const auto* name:{"vsc55.dat","vsc88.dat","vsc88pro.dat","gm16.dls","dmsynth.dll"}) {
        const auto file=folder/name;
        error.clear();const auto size=std::filesystem::file_size(file,error);
        key+='|'+std::to_string(error ? 0 : size);
        error.clear();const auto stamp=std::filesystem::last_write_time(file,error);
        key+='|'+std::to_string(error ? 0 : stamp.time_since_epoch().count());
    }
    const auto module=vscModulePath(folder);
    key+='|'+pathUtf8(module);
    error.clear();const auto size=std::filesystem::file_size(module,error);
    key+='|'+std::to_string(error?0:size);
    error.clear();const auto stamp=std::filesystem::last_write_time(module,error);
    key+='|'+std::to_string(error?0:stamp.time_since_epoch().count());
    return key;
}
std::array<std::filesystem::path,3> canvasFiles(const std::filesystem::path& folder) {
    std::filesystem::path assetRoot=folder;
    std::error_code error;
#ifdef QND_DEFAULT_ASSET_DIR
    if(!std::filesystem::exists(folder/"SC-88/v1.00",error)) assetRoot=std::filesystem::path(QND_DEFAULT_ASSET_DIR);
#endif
    const auto select=[&](const char* name,const char* relative) {
        error.clear();
        return std::filesystem::is_regular_file(folder/name,error) ? folder/name : assetRoot/relative;
    };
    return {select("control.bin","SC-88/v1.00/control.bin"),
        select("wave.bin","SC-88/v1.00/wave.bin"),
        select("SCCore.dll","Sound-Canvas-VA/v1.1.6-reference/SCCore.dll")};
}
#if QND_HAS_MU10_OBOE_BACKEND
std::filesystem::path mu10File(const std::filesystem::path& folder,const char* name) {
    const auto local=folder/name;
    std::error_code error;
    if(std::filesystem::is_regular_file(local,error))return local;
#ifdef QND_DEFAULT_MU10_DIR
    return std::filesystem::path(QND_DEFAULT_MU10_DIR)/name;
#else
    return local;
#endif
}
#endif
std::string canvasCacheKey(const std::array<std::filesystem::path,3>& paths) {
    std::string result;
    for(const auto& path:paths) {
        result+='|'+pathUtf8(path);
        std::error_code error;
        const auto size=std::filesystem::file_size(path,error);
        result+='|'+std::to_string(error ? 0 : size);
        error.clear();const auto stamp=std::filesystem::last_write_time(path,error);
        result+='|'+std::to_string(error ? 0 : stamp.time_since_epoch().count());
    }
    return result;
}
constexpr std::size_t toneOffset = 0x34, toneStride = 216;
constexpr std::size_t multiOffset = 0x4f1d4, descriptorOffset = 0x56704;
constexpr std::size_t variationOffset = 0x5c4c4;
std::uint8_t u8(std::span<const std::byte> b, std::size_t p) {
    if (p >= b.size()) throw std::runtime_error("VSC definition bounds rejected");
    return std::to_integer<std::uint8_t>(b[p]);
}
std::uint16_t u16(std::span<const std::byte> b, std::size_t p) {
    return static_cast<std::uint16_t>(u8(b,p) | (static_cast<unsigned>(u8(b,p+1)) << 8));
}
std::uint32_t u24(std::span<const std::byte> b, std::size_t p) {
    return u16(b,p) | (static_cast<std::uint32_t>(u8(b,p+2)) << 16);
}
void appendVscBank(VscBank& bank, const std::filesystem::path& file, int expectedProfile) {
    auto bytes = readFile(file);
    const auto* profile = identifyVsc32Container(bytes);
    if (!profile || static_cast<int>(profile->profile) != expectedProfile)
        throw std::runtime_error("VSC owner hash/profile rejected: " + file.filename().string());
    const auto layout = inspectVsc32Container(bytes);
    if (!layout.structurallyValid || layout.pcmOffset < variationOffset + 32768)
        throw std::runtime_error("VSC container geometry rejected");
    constexpr std::array<const char*,3> sourceNames{"vsc55.dat","vsc88.dat","vsc88pro.dat"};
    bank.sourceFingerprints.push_back(sourceFingerprint(fingerprint(
        {sourceNames.at(expectedProfile),RomRole::wave,bytes,EvidenceClass::softwareReference})));
    const std::array key{u8(bytes,80),u8(bytes,81),u8(bytes,82),u8(bytes,83)};
    for (std::size_t p=0x34; p<bytes.size(); ++p) bytes[p] ^= std::byte(key[p%4]);
    std::size_t a=layout.pcmOffset,b=a,c=a;
    while(a<bytes.size()) {
        if (b >= bytes.size()) throw std::runtime_error("VSC PCM transpose rejected");
        std::swap(bytes[a++],bytes[b]); b+=256;
        if(b>=bytes.size()) b=++c;
    }
    const auto definition=std::span<const std::byte>(bytes).first(layout.pcmOffset);
    const auto pcm=std::span<const std::byte>(bytes).subspan(layout.pcmOffset);
    constexpr std::array<std::size_t,3> toneCounts{486,783,1220};
    constexpr std::array<std::size_t,3> multiCounts{231,342,458};
    constexpr std::array<std::size_t,3> waveCounts{605,910,1110};
    constexpr std::array<std::size_t,3> patchCounts{384,576,932};
    const auto waveBase=bank.waves.size();
    for(std::size_t i=0;i<waveCounts[expectedProfile];++i) {
        const auto d=descriptorOffset+i*16;
        bank.waves.push_back(prepareVscPcmWave(std::span<const std::byte,16>(definition.subspan(d,16)),pcm));
    }
    std::size_t mapped=0;
    for(int msb=0;msb<128;++msb) for(int pc=0;pc<128;++pc) {
        const auto reference=u16(definition,variationOffset+(static_cast<std::size_t>(msb)*128+pc)*2);
        if(reference==0xffff) continue;
        if(reference>=toneCounts[expectedProfile]) throw std::runtime_error("VSC tone index rejected");
        const auto t=toneOffset+reference*toneStride;
        Sc88DryAlphaPatch patch;
        patch.toneMap=static_cast<GsToneMap>(expectedProfile+2);
        patch.bankMsb=static_cast<std::uint8_t>(msb); patch.program=static_cast<std::uint8_t>(pc);
        for(int slot=0;slot<2;++slot) {
            if(!(u8(definition,t+18)&(1<<slot))) continue;
            const auto p=t+32+slot*92;
            const auto multi=u16(definition,p+2);
            if(multi==0xffff) continue;
            if(multi>=multiCounts[expectedProfile]) throw std::runtime_error("VSC multisample index rejected");
            auto& partial=patch.partials[patch.partialCount];
            partial.source=Sc88DryAlphaSource::vsc32;
            partial.vsc32ToneLevel=u8(definition,t+12);
            for(std::size_t r=0;r<92;++r) partial.vsc32Parameters[r]=u8(definition,p+r);
            const auto& raw=partial.vsc32Parameters;
            bank.filterRecipes.push_back(bank.native.filterRecipe(raw));
            partial.qndVscFilter=&bank.filterRecipes.back();
            partial.forensics.pan=static_cast<std::int8_t>(static_cast<int>(raw[9])-64);
            partial.forensics.rawPitchKeyFollow=static_cast<std::int16_t>(
                std::clamp((static_cast<int>(raw[13])-64)*16384/10,-32768,32767));
            const auto m=multiOffset+multi*60;
            std::size_t bound=0;
            for(int note=0;note<128;++note) {
                const int selected=std::clamp(note+static_cast<int>(raw[10])-raw[1],0,127);
                std::size_t zone=0;
                while(zone<15 && selected>u8(definition,m+12+zone) && u8(definition,m+12+zone)<127) ++zone;
                const auto descriptor=u16(definition,m+28+zone*2);
                if(descriptor==0xffff) continue;
                if(descriptor>=waveCounts[expectedProfile]) throw std::runtime_error("VSC descriptor index rejected");
                const auto d=descriptorOffset+descriptor*16;
                const auto cents=vsc32StaticPitchCents({static_cast<std::uint8_t>(note),
                    static_cast<std::uint8_t>(note),raw[10],raw[11],raw[13],u8(definition,d+11),u16(definition,d+12),0.,
                    bank.native.pitchCurves.at(u8(definition,t+19))[note]});
                auto& binding=partial.notes[note];
                binding.waveIndex=static_cast<std::uint16_t>(waveBase+descriptor);
                binding.directInitialPitchRatio=vsc32PcmClockHz/32000.0*vsc32PitchRatio(cents);
                binding.directSustainPitchRatio=binding.directInitialPitchRatio;
                ++bound;
            }
            if(bound) ++patch.partialCount;
        }
        if(!patch.partialCount) throw std::runtime_error("VSC tone contains no playable partial");
        bank.patches.push_back(std::move(patch)); ++mapped;
    }
    if(mapped!=patchCounts[expectedProfile]) throw std::runtime_error("VSC mapped patch count rejected");
}

std::shared_ptr<VscBank> prepareVscDiagnosticBank(const std::filesystem::path& folder) {
    auto bank=std::make_shared<VscBank>();
    const auto module=vscModulePath(folder);
    bank->native=VscNativeTables::load(module);
    const auto bytes=readFile(module);
    const auto identity=fingerprint({"VSC.vxd",RomRole::unknown,bytes,EvidenceClass::softwareReference});
    if(identity.sha256.hex()!="c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439")
        throw std::runtime_error("Legacy VSC diagnostic source fingerprint changed during preparation");
    bank->sourceFingerprints.push_back(sourceFingerprint(identity));
    bank->filterRecipes.reserve(2*(384+576+932));
    appendVscBank(*bank,folder/"vsc55.dat",0);
    appendVscBank(*bank,folder/"vsc88.dat",1);
    appendVscBank(*bank,folder/"vsc88pro.dat",2);
    return bank;
}

std::size_t nativeProfileIndex(const Patch& patch) noexcept {
    return patch.bankLsb>=2 && patch.bankLsb<=4 ? std::size_t(patch.bankLsb-2) : 3;
}
const nativeVsc::Vsc32DefinitionTopology::ToneRecord* nativeTone(
    const NativeVscBank& bank,const Patch& patch) noexcept {
    const auto profile=nativeProfileIndex(patch);
    if(profile>=bank.topology.size() || patch.bankMsb<0 || patch.bankMsb>=128 ||
       patch.program<0 || patch.program>=128)return nullptr;
    const std::array coordinate{std::uint8_t(patch.bankMsb),std::uint8_t(patch.program)};
    const auto prepared=nativeVsc::preparedVsc32Banks(*bank.model);
    const auto* system=prepared.empty()?nullptr:prepared.front().driverSystemTables.get();
    if(nativeVsc::vsc32GsToneDenied(system,coordinate))return nullptr;
    const auto& topology=bank.topology[profile];
    if(!topology.variationTablePresent)return nullptr;
    const auto index=topology.variationToneIndices[std::size_t(patch.bankMsb)*128+patch.program];
    return index<1500 && index<topology.tones.size() ? &topology.tones[index] : nullptr;
}
bool nativePatchSupported(const NativeVscBank& bank,const Patch& patch) noexcept {
    if(patch.object==PatchObject::drumKit) {
        const auto profile=nativeProfileIndex(patch);
        if(profile>=bank.topology.size() || patch.program<0 || patch.program>=128)return false;
        const auto& topology=bank.topology[profile];
        if(!topology.drumProgramTablePresent)return false;
        const auto index=topology.drumProgramKitIndices[patch.program];
        if(index>=topology.drumKits.size())return false;
        const auto& kit=topology.drumKits[index];
        // Bind the catalog identity to the prepared owner's actual kit, never
        // to a melodic-program fallback or an inferred name.
        auto name=std::string_view(kit.name);
        while(!name.empty() && name.back()==' ')name.remove_suffix(1);
        if(name!=patch.name)return false;
        for(unsigned key=0;key<128;++key) {
            const auto tone=kit.toneIndices[key];
            const auto& entry=kit.keys[key];
            if(!entry.receiveNoteOn || !entry.level || tone>=topology.tones.size())continue;
            const auto& record=topology.tones[tone];
            for(unsigned partial=0;partial<2;++partial) {
                const auto& source=record.partials[partial];
                if(!(record.partialMask&(1U<<partial)) || std::max<int>(source.lower,1)>
                    std::min<int>(source.upper,127))continue;
                const auto sample=nativeVsc::vsc32SelectZoneSample(topology,source,entry.playNote&127U);
                if(sample<topology.samples.size() && topology.samples[sample].sampleLength>0)return true;
            }
        }
        return false;
    }
    const auto* tone=nativeTone(bank,patch);
    if(!tone)return false;
    const auto& topology=bank.topology[nativeProfileIndex(patch)];
    for(std::size_t partial=0;partial<2;++partial) {
        const auto& source=tone->partials[partial];
        if(!(tone->partialMask&(1U<<partial)) || std::max<int>(source.lower,1)>
            std::min<int>(source.upper,127))continue;
        for(unsigned key=0;key<128;++key) {
            const auto sample=nativeVsc::vsc32SelectZoneSample(topology,source,std::uint8_t(key));
            if(sample<topology.samples.size() && topology.samples[sample].sampleLength>0)return true;
        }
    }
    return false;
}
std::shared_ptr<NativeVscBank> prepareNativeVscBank(const std::filesystem::path& folder) {
    auto bank=std::make_shared<NativeVscBank>();
    bank->ownerFolder=folder;
    std::array<std::vector<std::byte>,4> bytes;
    constexpr std::array<const char*,3> names{"vsc55.dat","vsc88.dat","vsc88pro.dat"};
    for(std::size_t profile=0;profile<3;++profile)bytes[profile]=readFile(folder/names[profile]);
    bytes[3]=readFile(vscModulePath(folder));
    const std::array images{
        native::RomImageView{names[0],native::RomRole::wave,bytes[0],native::EvidenceClass::softwareReference},
        native::RomImageView{names[1],native::RomRole::wave,bytes[1],native::EvidenceClass::softwareReference},
        native::RomImageView{names[2],native::RomRole::wave,bytes[2],native::EvidenceClass::softwareReference},
        native::RomImageView{"VSC.vxd",native::RomRole::firmware,bytes[3],native::EvidenceClass::softwareReference}};
    bank->backend=nativeVsc::createVsc32Backend();
    auto prepared=bank->backend->prepare(images);
    if(!prepared)throw std::runtime_error("Current native VSC preparation rejected: "+prepared.error);
    bank->model=std::shared_ptr<const native::PreparedModel>(std::move(prepared.model));
    // Factory validation is essential: a DAT-only inspection model is not a
    // playable model. No owner code is loaded or executed by this preparation.
    auto validation=bank->backend->createInstance(*bank->model,44100.,500);
    if(!validation)throw std::runtime_error("Current native VSC playback rejected: "+validation.error);
    for(const auto& source:bank->model->fingerprints())bank->sourceFingerprints.push_back(sourceFingerprint(source));
    for(std::size_t profile=0;profile<3;++profile) {
        auto decoded=nativeVsc::decodeVsc32Container(static_cast<nativeVsc::Vsc32Profile>(profile),bytes[profile]);
        if(!decoded)throw std::runtime_error("Current native VSC catalogue container rejected");
        auto topology=nativeVsc::decodeVsc32DefinitionTopology(decoded->definition,decoded->pcm.size());
        if(!topology)throw std::runtime_error("Current native VSC catalogue topology rejected");
        bank->topology[profile]=std::move(*topology);
    }
    return bank;
}

PatchControlProfile nativeVscControls(const NativeVscBank& bank,const Patch& patch) {
    PatchControlProfile result;
    result.sourceFingerprints=bank.sourceFingerprints;
    result.runtimeFidelity=bank.ownerFolder.empty()
        ? "Prepared Virtual Bank float input with the native voice clock and control routes."
        : "Current native ADEL VSC32 implementation; Designer edits and non-44.1kHz host conversion are separate adaptations. Original-engine PCM parity is not established.";
    if(patch.object==PatchObject::drumKit) {
        for(auto& control:result.controls) {
            control.availability=ControlAvailability::notImplemented;
            control.reason="Native per-key kit playback is implemented; Designer kit-region shaping profiles are not implemented. Original per-key envelopes remain active.";
        }
        finalizeControlProfile(result,patch.id);return result;
    }
    const auto* tone=nativeTone(bank,patch);
    if(!tone) {finalizeControlProfile(result,patch.id);return result;}
    const auto& topology=bank.topology[nativeProfileIndex(patch)];
    std::array<unsigned,patchControlCount> supported{};
    std::array<unsigned,patchControlCount> unused{};
    const auto toneIndex=unsigned(tone-topology.tones.data());
    unsigned admittedPartials=0;
    for(unsigned index=0;index<2;++index) {
        if(!(tone->partialMask&(1U<<index)))continue;
        const auto& partial=tone->partials[index];
        const auto low=std::max<int>(partial.lower,1),high=std::min<int>(partial.upper,127);
        if(low>high)continue;
        std::vector<ControlTarget> regions;
        for(unsigned key=0;key<128;) {
            const auto sample=nativeVsc::vsc32SelectZoneSample(topology,partial,std::uint8_t(key));
            const auto first=key++;
            while(key<128 && nativeVsc::vsc32SelectZoneSample(topology,partial,std::uint8_t(key))==sample)++key;
            if(sample>=topology.samples.size() || topology.samples[sample].sampleLength==0)continue;
            ControlTarget target;
            target.partial=index;target.keyLow=int(first);target.keyHigh=int(key-1);
            target.velocityLow=low;target.velocityHigh=high;
            target.origin="Native owner partial "+std::to_string(index)+" / exact AB3ED sample "+std::to_string(sample)+" / raw A4F80 velocity gate";
            regions.push_back(std::move(target));
        }
        if(regions.empty())continue;
        ++admittedPartials;
        const auto mask=nativeVscControlMask(unsigned(nativeProfileIndex(patch)),toneIndex,index);
        const auto* witness=nativeVscControlWitness(unsigned(nativeProfileIndex(patch)),toneIndex,index);
        const auto filterMode=partial.tvfSource27&3U;
        const bool flatTvaDecay=partial.tvaTargetSources[1]==partial.tvaTargetSources[2] &&
            partial.tvaTargetSources[2]==partial.tvaTargetSources[3];
        const bool flatTvfDecay=(partial.tvfLevelSources[1]&127U)==(partial.tvfLevelSources[2]&127U) &&
            (partial.tvfLevelSources[2]&127U)==(partial.tvfLevelSources[3]&127U);
        const bool neutralTvf=std::all_of(partial.tvfLevelSources.begin(),partial.tvfLevelSources.end(),
            [](std::uint8_t value){return (value&127U)==64;});
        for(std::size_t control=0;control<7;++control) {
            const bool noFunction=(control==1 && flatTvaDecay) ||
                (control>=3 && filterMode>=2) ||
                (control>=3 && control<6 && neutralTvf) ||
                (control==4 && flatTvfDecay);
            if(noFunction)++unused[control];
            if(!(mask&(1U<<control)) || !witness)continue;
            ++supported[control];
            auto& info=result.controls[control];
            info.mappingEvidence="docs/envelope-controls/vsc32-control-audit-v0.4.24.md";
            info.behaviourEvidence="QnD.VscControlFunctions";
            info.reason=control<6
                ? "Independent isolated-partial PCM response witness on the pinned native duration path. Attack/Decay affect subsequent notes; Release preserves active phase and level. Response depends on key, velocity and note age."
                : "Independent isolated-partial PCM response to the native cutoff-domain offset, captured for subsequent notes. Native caps can limit one direction; no synthetic filter.";
            for(auto target:regions) {
                target.origin+=" / qualified response key "+std::to_string(witness->note)+
                    " velocity "+std::to_string(witness->velocity)+" / probe "+
                    std::to_string(int(witness->probes[control]));
                if(control<6) {
                    const auto& durations=control<3 ? partial.tvaDurationSources : partial.tvfDurationSources;
                    const auto group=control%3;
                    const auto first=group==0 ? 0U : group==1 ? 2U : 4U;
                    const auto last=group==2 ? 4U : first+1;
                    for(auto stage=first;stage<=last;++stage)target.originalValues.push_back(durations[stage]);
                    target.units="raw native duration selectors (not seconds); post-lookup native control ticks";
                    target.origin+=control<3 ? " / A4C07 TVA" : " / AFA5E TVF";
                } else {
                    target.originalValues={double(partial.tvfSource25),double(partial.tvfSource28),double(partial.tvfSource29)};
                    target.units="native cutoff-domain source selectors; Amount offsets by 2400 cents";
                    target.origin+=" / AF8CF and native coefficient recurrence";
                }
                info.targets.push_back(std::move(target));
            }
        }
    }
    for(std::size_t control=0;control<7;++control) {
        auto& info=result.controls[control];
        if(supported[control])info.availability=supported[control]==admittedPartials
            ? ControlAvailability::available : ControlAvailability::someTones;
        else {
            info.availability=admittedPartials && unused[control]==admittedPartials
                ? ControlAvailability::notUsed : ControlAvailability::notVerified;
            info.reason=info.availability==ControlAvailability::notUsed
                ? "Native topology has no function for this edit: flat Decay, neutral TVF trajectory or explicit filter bypass in every admitted partial."
                : "No qualifying independent PCM response witness for this patch/partial in the documented key/velocity and early/held-note tests. This is not proof of universal inactivity.";
        }
    }
    result.controls[7].availability=ControlAvailability::notImplemented;
    result.controls[7].reason="No verified native resonance-edit producer is integrated. A guessed resonance filter is not substituted.";
    finalizeControlProfile(result,patch.id);
    return result;
}

class NativeVscLayer final : public LayerEngine {
public:
    NativeVscLayer(std::shared_ptr<const NativeVscBank> owner,std::unique_ptr<native::EngineInstance> engine,
        Patch patch,double hostRate,std::uint32_t maximumBlock)
        : owner_(std::move(owner)),engine_(std::move(engine)),patch_(std::move(patch)),
          controls_(nativeVscControls(*owner_,patch_)),hostRate_(std::uint32_t(std::llround(hostRate))),
          maximumBlock_(maximumBlock),direct_(hostRate_==44100),
          left_(std::size_t(std::ceil(double(maximumBlock)*44100./hostRate))+2),right_(left_.size()) {
        nativeEngine_=dynamic_cast<nativeVsc::Vsc32DryEngine*>(engine_.get());
        if(!nativeEngine_)throw std::runtime_error("Native VSC instance type rejected");
        nativeEngine_->selectProfile(static_cast<nativeVsc::Vsc32Profile>(nativeProfileIndex(patch_)));
    }
    const PatchControlProfile& patchControlProfile() const noexcept override {return controls_;}
    unsigned latencySamples() const noexcept override {
        return direct_ ? 0 : unsigned((std::uint64_t(hostRate_)*2+44099)/44100);
    }
    void setPatchShape(const PatchShape& input) noexcept override {
        const auto next=permittedShape(input,controls_);
        if(next==shape_)return;
        shape_=next;nativeEngine_->setDesignerShape(shape_.values);
    }
    void reset() noexcept override {
        engine_->reset();nativeEngine_->setDesignerShape(shape_.values);
        configured_=false;hostFrame_=nativeFrame_=0;queuedCount_=0;
        for(auto& history:history_)history.fill(0.f);
    }
    void render(std::span<float> left,std::span<float> right,std::span<const RenderEvent> input) noexcept override {
        if(left.size()!=right.size())return;
        if(!configured_ && !configure()) {fail(left,right);return;}
        std::size_t offset=0,eventIndex=0;
        while(offset<left.size()) {
            const auto frames=std::min<std::size_t>(maximumBlock_,left.size()-offset);
            while(eventIndex<input.size() && (input[eventIndex].sampleOffset<offset+frames ||
                (offset+frames==left.size() && input[eventIndex].sampleOffset==left.size()))) {
                const auto& event=input[eventIndex++];
                if(event.sampleOffset<offset || event.type!=EventType::midi1 ||
                    event.midiSize<2 || event.midiSize>3)continue;
                const auto command=event.midi[0]&0xf0U;
                if(command<0x80 || command>=0xf0 || command==0xc0)continue;
                if((command==0xd0 && event.midiSize!=2) || (command!=0xd0 && event.midiSize!=3))continue;
                if(event.midi[1]>=128 || (event.midiSize==3 && event.midi[2]>=128))continue;
                if(command==0xb0 && (event.midi[1]==0 || event.midi[1]==32 ||
                    event.midi[1]==91 || event.midi[1]==93 || event.midi[1]==94))continue;
                if(queuedCount_==queued_.size()) {fail(left.subspan(offset),right.subspan(offset));return;}
                auto& queued=queued_[queuedCount_++];
                queued.frame=ceilNative(hostFrame_+event.sampleOffset-offset);
                queued.midi=event.midi;queued.midi[0]=std::uint8_t(command|midiChannel());queued.size=event.midiSize;
                if(queued.frame<nativeFrame_ || (queuedCount_>1 && queued.frame<queued_[queuedCount_-2].frame)) {
                    fail(left.subspan(offset),right.subspan(offset));return;
                }
            }
            const auto needed=direct_ ? std::uint64_t(frames) : floorNative(hostFrame_+frames-1)+1-nativeFrame_;
            if(needed>left_.size()) {fail(left.subspan(offset),right.subspan(offset));return;}
            std::size_t count=0;
            while(count<queuedCount_ && (queued_[count].frame<nativeFrame_+needed ||
                (direct_ && queued_[count].frame==nativeFrame_+needed))) {
                const auto& queued=queued_[count];
                events_[count]={std::uint32_t(queued.frame-nativeFrame_),native::EventType::midi1,queued.midi,queued.size,{}};
                ++count;
            }
            auto targetLeft=direct_ ? left.subspan(offset,frames) : std::span(left_).first(std::size_t(needed));
            auto targetRight=direct_ ? right.subspan(offset,frames) : std::span(right_).first(std::size_t(needed));
            if((needed || count) && engine_->render({targetLeft,targetRight,std::span(events_).first(count)})!=native::RenderStatus::ok) {
                fail(left.subspan(offset),right.subspan(offset));return;
            }
            for(std::size_t index=count;index<queuedCount_;++index)queued_[index-count]=queued_[index];
            queuedCount_-=count;
            if(!direct_) {
                const auto at=[&](unsigned channel,std::int64_t frame) noexcept {
                    if(frame<0)return 0.f;
                    if(std::uint64_t(frame)>=nativeFrame_)return channel==0 ? left_[std::size_t(std::uint64_t(frame)-nativeFrame_)] : right_[std::size_t(std::uint64_t(frame)-nativeFrame_)];
                    const auto distance=nativeFrame_-std::uint64_t(frame);
                    return distance<=history_[channel].size() ?
                        history_[channel][history_[channel].size()-std::size_t(distance)] : 0.f;
                };
                for(std::size_t frame=0;frame<frames;++frame) {
                    const auto current=hostFrame_+frame;
                    const auto delay=latencySamples();
                    if(current<delay) {left[offset+frame]=right[offset+frame]=0.f;continue;}
                    const auto host=current-delay;
                    const auto source=std::int64_t(floorNative(host));
                    const auto phase=double((host%hostRate_)*44100%hostRate_)/hostRate_;
                    const auto interpolate=[&](unsigned channel) noexcept {
                        const double a=at(channel,source-1),b=at(channel,source),c=at(channel,source+1),d=at(channel,source+2);
                        // Causal Catmull-Rom with exactly the declared integer
                        // host-frame latency. Delay is at least two native
                        // frames, so no future-note lookahead is needed.
                        return float(b+phase*(.5*(c-a)+phase*(a-2.5*b+2*c-.5*d+phase*(.5*(d-a)+1.5*(b-c)))));
                    };
                    left[offset+frame]=interpolate(0);right[offset+frame]=interpolate(1);
                }
                for(std::size_t frame=0;frame<needed;++frame) {
                    for(unsigned channel=0;channel<2;++channel) {
                        auto& history=history_[channel];
                        for(std::size_t index=1;index<history.size();++index)history[index-1]=history[index];
                        history.back()=channel==0 ? left_[frame] : right_[frame];
                    }
                }
            }
            nativeFrame_+=needed;hostFrame_+=frames;offset+=frames;
        }
    }
private:
    unsigned midiChannel() const noexcept {return patch_.object==PatchObject::drumKit ? 9U : 0U;}
    std::uint64_t floorNative(std::uint64_t host) const noexcept {
        return host/hostRate_*44100+(host%hostRate_)*44100/hostRate_;
    }
    std::uint64_t ceilNative(std::uint64_t host) const noexcept {
        return floorNative(host)+((host%hostRate_)*44100%hostRate_!=0);
    }
    bool configure() noexcept {
        static constexpr auto dry=[] {
            std::array<std::array<std::uint8_t,11>,3> messages{};
            constexpr std::array<std::uint8_t,3> addresses{0x33,0x3a,0x58};
            for(std::size_t index=0;index<3;++index)messages[index]={0xf0,0x41,0x10,0x42,0x12,0x40,1,addresses[index],0,
                std::uint8_t((128-((0x40+1+addresses[index])&127))&127),0xf7};
            return messages;
        }();
        std::array<native::RenderEvent,8> setup{{
            {0,native::EventType::midi1,{0xb0,0,std::uint8_t(patch_.bankMsb)},3,{}},
            {0,native::EventType::midi1,{0xc0,std::uint8_t(patch_.program),0},2,{}},
            {0,native::EventType::midi1,{0xb0,91,0},3,{}},
            {0,native::EventType::midi1,{0xb0,93,0},3,{}},
            {0,native::EventType::midi1,{0xb0,94,0},3,{}},
            {0,native::EventType::sysex,{},0,dry[0]},
            {0,native::EventType::sysex,{},0,dry[1]},
            {0,native::EventType::sysex,{},0,dry[2]}}};
        for(auto& event:setup) if(event.type==native::EventType::midi1)
            event.midi[0]=std::uint8_t(event.midi[0]|midiChannel());
        configured_=engine_->render({{},{},setup})==native::RenderStatus::ok;
        return configured_;
    }
    void fail(std::span<float> left,std::span<float> right) noexcept {
        std::fill(left.begin(),left.end(),0.f);std::fill(right.begin(),right.end(),0.f);reset();
    }
    struct QueuedEvent {std::uint64_t frame{};std::array<std::uint8_t,3> midi{};std::uint8_t size{};};
    std::shared_ptr<const NativeVscBank> owner_;
    std::unique_ptr<native::EngineInstance> engine_;
    nativeVsc::Vsc32DryEngine* nativeEngine_{};
    Patch patch_;
    const PatchControlProfile controls_;
    PatchShape shape_;
    const std::uint32_t hostRate_,maximumBlock_;
    const bool direct_;
    std::vector<float> left_,right_;
    // Fixed history also covers the largest admitted down-clock ratio. At
    // 48/96 kHz only the last four native samples can be required across calls.
    std::array<std::array<float,16>,2> history_{};
    std::array<QueuedEvent,4096> queued_{};
    std::array<native::RenderEvent,4096> events_{};
    std::size_t queuedCount_{};
    std::uint64_t hostFrame_{},nativeFrame_{};
    bool configured_{};
};

class PreparedLayer final : public LayerEngine {
public:
    PreparedLayer(std::shared_ptr<const void> owner, std::unique_ptr<EngineInstance> engine,
        Patch patch, std::uint32_t maximumBlock,const std::vector<std::string>& sourceFingerprints)
        : owner_(std::move(owner)),engine_(std::move(engine)),patch_(std::move(patch)),
          controlEngine_(dynamic_cast<PatchControlEngine*>(engine_.get())),
          controls_(prepareLayerControls(controlEngine_,patch_,sourceFingerprints)),maximumBlock_(maximumBlock),
          channel_(patchKind(patch_)==PatchKind::scvaDrum ? 9 : 0) {}
    void reset() noexcept override {
        engine_->reset();
        if(controlEngine_) controlEngine_->setPatchShape(shape_);
        configured_=false;
    }
    const PatchControlProfile& patchControlProfile() const noexcept override {return controls_;}
    void setPatchShape(const PatchShape& shape) noexcept override {
        const auto permitted=permittedShape(shape,controls_);
        if(permitted==shape_)return;
        shape_=permitted;
        if(controlEngine_)controlEngine_->setPatchShape(shape_);
    }
    void render(std::span<float> left,std::span<float> right,
        std::span<const RenderEvent> input) noexcept override {
        if(left.size()!=right.size()) return;
        std::size_t offset=0,eventIndex=0;
        while(offset<left.size()) {
            const auto frames=std::min<std::size_t>(maximumBlock_,left.size()-offset);
            std::size_t count=0;
            bool overflow=false;
            const auto restoreIdentity=[&](std::uint32_t timestamp) {
                if(events_.size()-count<6) {overflow=true;return;}
                const auto cc=[&](int control,int value) {
                    events_[count++]={timestamp,EventType::midi1,{static_cast<std::uint8_t>(0xb0|channel_),static_cast<std::uint8_t>(control),static_cast<std::uint8_t>(value)},3,{}};
                };
                cc(0,patch_.bankMsb); cc(32,patch_.bankLsb);
                events_[count++]={timestamp,EventType::midi1,{static_cast<std::uint8_t>(0xc0|channel_),static_cast<std::uint8_t>(patch_.program),0},2,{}};
                cc(91,0); cc(93,0); cc(94,0);
            };
            if(!configured_) {
                restoreIdentity(0);
                configured_=true;
            }
            while(eventIndex<input.size() && input[eventIndex].sampleOffset<offset+frames) {
                auto event=input[eventIndex++];
                if(event.sampleOffset<offset) continue;
                if(event.type==EventType::sysex) {
                    const auto message=event.sysex;
                    if(message.size()!=11 || message[0]!=0xf0 || message[1]!=0x41 ||
                       message[2]!=0x10 || message[3]!=0x42 || message[4]!=0x12 ||
                       message[5]!=0x40 || message[6]!=0x11 || message[7]!=0x0b ||
                       message[8]>1 || message[10]!=0xf7) continue;
                    const auto checksum=static_cast<std::uint8_t>(
                        (128U-((0x40U+0x11U+0x0bU+message[8])&0x7fU))&0x7fU);
                    if(message[9]!=checksum) continue;
                    if(count==events_.size()) { overflow=true; continue; }
                    event.sampleOffset-=static_cast<std::uint32_t>(offset);
                    event.sourcePort=0;
                    events_[count++]=event;
                    continue;
                }
                if(event.type!=EventType::midi1 || event.midiSize<1 || event.midiSize>3) continue;
                const auto command=event.midi[0]&0xf0;
                if(command<0x80 || command>=0xf0 || command==0xc0) continue;
                if(command==0xb0 && (event.midi[1]==0 || event.midi[1]==32 ||
                   event.midi[1]==91 || event.midi[1]==93 || event.midi[1]==94)) continue;
                if(count==events_.size()) { overflow=true; continue; }
                event.sampleOffset-=static_cast<std::uint32_t>(offset);
                event.midi[0]=static_cast<std::uint8_t>(command|channel_); event.sourcePort=0;
                events_[count++]=event;
                // Reset All Controllers has valid controller semantics but
                // the underlying GM alpha also clears bank/program. Restore
                // this layer's fixed identity at the same MIDI timestamp.
                if(command==0xb0 && event.midi[1]==121) restoreIdentity(event.sampleOffset);
            }
            auto l=left.subspan(offset,frames),r=right.subspan(offset,frames);
            if(overflow || engine_->render({l,r,std::span<const RenderEvent>(events_).first(count)})!=RenderStatus::ok) {
                std::fill(l.begin(),l.end(),0.f);std::fill(r.begin(),r.end(),0.f);reset();
            }
            offset+=frames;
        }
    }
private:
    // owner declared first, destroyed last; every renderer span remains valid.
    std::shared_ptr<const void> owner_;
    std::unique_ptr<EngineInstance> engine_;
    Patch patch_;
    PatchControlEngine* controlEngine_{};
    const PatchControlProfile controls_;
    PatchShape shape_;
    std::uint32_t maximumBlock_;
    const std::uint8_t channel_;
    std::array<RenderEvent,4096> events_{};
    bool configured_{};
};

std::vector<Patch> makeCatalog() {
    std::vector<Patch> result;
    result.reserve(5180);
    for(const auto* line:catalogMetadata) {
        std::array<std::string,9> columns;
        std::istringstream row(line);
        for(auto& column:columns) std::getline(row,column,'\t');
        if(columns[0].empty() || columns[6].empty()) continue;
        Patch patch;
        patch.id=std::move(columns[0]);patch.name=std::move(columns[1]);
        patch.source=std::move(columns[2]);patch.category=std::move(columns[3]);
        patch.bankMsb=std::stoi(columns[4]);patch.bankLsb=std::stoi(columns[5]);patch.program=std::stoi(columns[6]);
        patch.object=columns[7]=="drum-kit" ? PatchObject::drumKit : PatchObject::melodic;
        if(!columns[8].empty())patch.nativeTone=std::stoi(columns[8]);
        // Browser families use authored catalog roles, never sound-name guesses.
        // Chromatic Percussion remains distinct from melodic drum tones/menus.
        if(patch.object==PatchObject::drumKit) patch.category="Drum Kits";
        else if(patch.category=="Percussive" || patch.category=="Percussion") patch.category="Melodic Percussion";
        patch.bankLabel=patch.object==PatchObject::drumKit ? "Drum kits" : patch.nativeTone>=0 || (patch.id.starts_with("roland.mt32.")&&patch.bankMsb==3) ? "Native rhythm tones" : patch.bankMsb==0 ? "Capital tones" : "Variation "+std::to_string(patch.bankMsb);
        // Source: lane04 research/profiles/roland-vsc32/README.md, Authority
        // and coverage. These owner-help coordinates contain 0xffff in the
        // exact vsc88.dat variation table; QnD does not substitute capital tones.
        if(patch.id=="roland.vsc32.sc88.msb009.pc040" ||
           patch.id=="roland.vsc32.sc88.msb008.pc066")
            patch.availabilityReason="Listed in VSC owner help, but this SC-88 WaveSet coordinate is absent. Capital-tone substitution is disabled to preserve patch identity.";
        else if(patch.id.starts_with("roland.sc55."))
            patch.availabilityReason="Needs exact owner SC-55 v1.21 control, CPU and wave ROMs. EmuSC rendering; hardware parity is not claimed.";
        else if(patch.id.starts_with("roland.mt32."))
            patch.availabilityReason="Needs exact owner MT-32 old v1.07 control and PCM ROMs. Munt float rendering.";
        else patch.availabilityReason="The matching exact owner-media set must be loaded locally.";
        patch.trimDb=patchTrimsDb[result.size()];
        result.push_back(std::move(patch));
    }
#if QND_HAS_MU10_OBOE_BACKEND
    Patch mu10Oboe;
    mu10Oboe.id="yamaha.mu10.experimental.msb000.pc068";
    mu10Oboe.name="Oboe";
    mu10Oboe.source="MU-10 Experimental";
    mu10Oboe.category="Reed";
    mu10Oboe.bankLabel="XG";
    mu10Oboe.program=68;
    // Existing -18 LUFS calibration recipe, keys 48/60/72 at velocity 100;
    // only this appended experimental model receives the new measured trim.
    mu10Oboe.trimDb=19.969839f;
    mu10Oboe.availabilityReason="Requires the exact MU-10 v0.05 software-reference control and wave ROM pair. Output is a bounded MAME-reference dry model, not native-device parity.";
    result.push_back(std::move(mu10Oboe));
#endif
    return result;
}
}

const PatchControlProfile& LayerEngine::patchControlProfile() const noexcept {return unavailableLayerControls;}

namespace {
std::unique_ptr<PreparedModel> prepareGeneratedBank(const Backend& backend,
        const GeneratedLibrary& library, std::span<const Patch> catalog,
        std::size_t expectedPatches) {
    if(library.patches.size()!=expectedPatches)
        throw std::runtime_error("The generated patch roster does not match QnD.");
    if(library.gm98Controls.isEmpty())
        throw std::runtime_error("Missing GM98 patch controls.");

    std::vector<gm98::GeneratedWave> waves;
    waves.reserve(library.assets.size());
    for(const auto& asset : library.assets) {
        if(asset.pcm.getNumChannels()!=1 || asset.sampleRate<=0.0 ||
           asset.sampleRate>std::numeric_limits<std::uint32_t>::max() ||
           asset.sampleRate!=std::floor(asset.sampleRate))
            throw std::runtime_error("A generated GM98 wave has an unsupported format.");
        waves.push_back({
            {asset.pcm.getReadPointer(0), static_cast<std::size_t>(asset.pcm.getNumSamples())},
            static_cast<std::uint32_t>(asset.sampleRate)});
    }

    std::vector<std::vector<gm98::GeneratedZone>> allZones;
    std::vector<gm98::GeneratedPatch> patches;
    allZones.reserve(expectedPatches);
    patches.reserve(expectedPatches);
    for(const auto& patch : catalog) {
        if(patchKind(patch)!=PatchKind::gm) continue;
        const auto entry=std::ranges::find(library.patches, patch.id, &GeneratedLibrary::Patch::id);
        if(entry==library.patches.end())
            throw std::runtime_error("A required generated GM98 patch is missing.");
        auto& zones=allZones.emplace_back();
        zones.reserve(entry->zones.size());
        for(const auto& zone : entry->zones) {
            zones.push_back({zone.asset, zone.keyLow, zone.keyHigh, zone.velocityLow,
                zone.velocityHigh, zone.rootKey, zone.tuneCents, zone.loopStart, zone.loopEnd});
        }
        // Catalogue LSB 6/7 selects the product family; the DLS bank uses LSB 0.
        patches.push_back({patch.bankMsb, 0, patch.program, patch.object==PatchObject::drumKit, zones});
    }
    const auto bytes=std::span{static_cast<const std::byte*>(library.gm98Controls.getData()),
                               library.gm98Controls.getSize()};
    return prepareGeneratedGm98(backend.descriptor(), bytes, waves, patches);
}

constexpr auto laTonesPatchMap="5047134e859b93329718538c141564ac16d45f295614e63124f54590dcc291f8";
constexpr std::array<std::string_view,5> laTonesPatchIds{
    "roland.mt32.old-v107.drums.factory",
    "roland.mt32.old-v107.pc001",
    "roland.mt32.old-v107.pc049",
    "roland.mt32.old-v107.pc052",
    "roland.mt32.old-v107.pc065"
};
bool isGeneratedCanvasPatch(const Patch& patch) {
    const auto ids=generatedCanvasPatchIds();
    return std::ranges::find(ids,std::string_view{patch.id})!=ids.end();
}

bool isFullCanvasPatch(const Patch& patch) {
    const auto kind = patchKind(patch);
    return kind == PatchKind::canvas || kind == PatchKind::scvaDrum;
}

bool isGeneratedVirtualPatch(const NativeVscBank& bank,const Patch& patch) {
    if (bank.fullGenerated) {
        const auto ids=virtual_bank::fullPatchIds();
        return std::ranges::binary_search(ids,std::string_view{patch.id});
    }
    const auto ids=virtual_bank::patchIds();
    return std::ranges::find(ids,std::string_view{patch.id})!=ids.end();
}

std::shared_ptr<NativeVscBank> prepareVirtualCache(const juce::File& folder,bool full) {
    const auto expected=full ? virtual_bank::fullPatchIds() : virtual_bank::patchIds();
    const std::vector<std::string> ids(expected.begin(),expected.end());
    const auto digest=full ? virtual_bank::fullMetadataSha256() : virtual_bank::metadataSha256();
    const auto format=full ? GeneratedPatchFormat::virtualBankFull : GeneratedPatchFormat::virtualBank;
    const auto bank=loadGeneratedLibrary(folder,ids,digest,format);
    if(!bank.library) throw std::runtime_error(bank.problem.toStdString());
    const auto& library=*bank.library;
    if(library.patches.size()!=ids.size() || library.assets.size()!=(full ? virtual_bank::fullWaveCount() : 17)
        || library.virtualControls.isEmpty()
        || !library.gm98Controls.isEmpty() || !library.mu10Controls.isEmpty()
        || !library.sc55PatchMetadataSha256.isEmpty() || !library.mu10PatchMetadataSha256.isEmpty()
        || !library.mt32PatchMetadataSha256.isEmpty() || !library.canvasPatchMetadataSha256.isEmpty()
        || !library.virtualPatchMetadataSha256.isEmpty())
        throw std::runtime_error("Unexpected Virtual Bank library contents.");
    std::vector<std::span<const float>> waves;
    waves.reserve(library.assets.size());
    for(const auto& asset : library.assets)
        waves.emplace_back(asset.pcm.getReadPointer(0),size_t(asset.pcm.getNumSamples()));
    const std::span controls{static_cast<const std::byte*>(library.virtualControls.getData()),
                             library.virtualControls.getSize()};
    const std::span driverVoiceTables{static_cast<const std::byte*>(library.virtualDriverVoiceTables.getData()),
                                     library.virtualDriverVoiceTables.getSize()};
    const std::span driverSystemTables{static_cast<const std::byte*>(library.virtualDriverSystemTables.getData()),
                                      library.virtualDriverSystemTables.getSize()};
    const auto identity=native::Sha256Digest::fromHex(library.ledgerSha256.toStdString());
    auto prepared=full
        ? virtual_bank::prepareFullFactory(controls,waves,identity,driverVoiceTables,driverSystemTables)
        : virtual_bank::prepareFactory(controls,waves,identity,driverVoiceTables,driverSystemTables);
    auto result=std::make_shared<NativeVscBank>();
    result->fullGenerated=full;
    result->backend=std::move(prepared.backend);
    result->model=std::move(prepared.model);
    result->topology=std::move(prepared.topology);
    for(const auto& source : result->model->fingerprints())
        result->sourceFingerprints.push_back(sourceFingerprint(source));
    return result;
}

std::unique_ptr<PreparedModel> prepareCanvasCache(const Backend& backend, const juce::File& folder) {
    const auto expected=generatedCanvasPatchIds();
    const std::vector<std::string> ids(expected.begin(),expected.end());
    const auto bank=loadGeneratedLibrary(folder,ids,generatedCanvasMapSha256(),GeneratedPatchFormat::canvas);
    if(!bank.library) throw std::runtime_error(bank.problem.toStdString());
    const auto& library=*bank.library;
    if(library.patches.size()!=ids.size() || library.assets.size()!=72 || library.canvasControls.isEmpty()
        || !library.gm98Controls.isEmpty() || !library.mu10Controls.isEmpty()
        || !library.sc55PatchMetadataSha256.isEmpty() || !library.mu10PatchMetadataSha256.isEmpty()
        || !library.mt32PatchMetadataSha256.isEmpty() || !library.canvasPatchMetadataSha256.isEmpty()
        || !library.virtualPatchMetadataSha256.isEmpty())
        throw std::runtime_error("Unexpected Studio Bank or 88 Series library contents.");
    std::vector<std::span<const float>> waves;
    waves.reserve(library.assets.size());
    for(const auto& asset : library.assets)
        waves.emplace_back(asset.pcm.getReadPointer(0),size_t(asset.pcm.getNumSamples()));
    const std::span controls{static_cast<const std::byte*>(library.canvasControls.getData()),
                             library.canvasControls.getSize()};
    return prepareGeneratedCanvas(backend.descriptor(),controls,waves);
}

std::shared_ptr<const canvas::FullLibrary> prepareFullCanvasCache(const juce::File& folder,
    std::span<const Patch> catalogue) {
    std::vector<std::string> ids;
    for (const auto& patch : catalogue)
        if (isFullCanvasPatch(patch)) ids.push_back(patch.id);
    auto loaded = loadGeneratedCanvasFullLibrary(folder, ids, canvas::fullCanvasMetadataSha256,
                                                 canvas::fullCanvasControlSha256);
    if (!loaded.library)
        throw std::runtime_error(loaded.problem.toStdString());
    auto bank = std::make_shared<const canvas::FullLibrary>(std::move(loaded.library), canvas::PcmPurpose::generated);
    for (const auto& patch : catalogue) {
        if (patchKind(patch) == PatchKind::scvaDrum) {
            const auto* kit = bank->findKit(patch.bankLsb, patch.program);
            if (kit == nullptr || kit->name != patch.name)
                throw std::runtime_error("A generated Studio Band kit is missing its exact selector.");
        } else if (patchKind(patch) == PatchKind::canvas
                   && bank->findMelodic(patch.bankLsb, patch.bankMsb, patch.program) == nullptr) {
            throw std::runtime_error("A generated Canvas patch is missing its exact selector.");
        }
    }
    return bank;
}

constexpr auto mu10OboePatchId="yamaha.mu10.experimental.msb000.pc068";
constexpr auto mu10OboePatchMap="d7f4aabbec838c8b869f11c5f2a02e5a3647d1fde90a0b8c24d0677e7ce997eb";
constexpr auto mu10OboeFullPatchMap="042545922b80e3d5a0e13d0ca112686fc4310322e7ed6ad74e05fab6e1df74e1";

#if QND_HAS_MU10_OBOE_BACKEND
std::unique_ptr<PreparedModel> prepareMu10Reference(const Backend& backend,
    const std::filesystem::path& controlPath, const std::filesystem::path& wavePath) {
    auto control=readFile(controlPath);
    auto wave=readFile(wavePath);
    const std::array images{
        RomImageView{"xs289a0.ic07",RomRole::control,control,EvidenceClass::softwareReference},
        RomImageView{"xr709a0.ic11",RomRole::wave,wave,EvidenceClass::softwareReference}};
    auto prepared=backend.prepare(images);
    if(!prepared) throw std::runtime_error(prepared.error);
    return std::move(prepared.model);
}

std::unique_ptr<PreparedModel> prepareMu10Cache(const juce::File& folder, juce::String patchMap = {}) {
    if (patchMap.isEmpty()) {
        const auto metadata = folder.getChildFile("patch-metadata.json");
        if (!metadata.existsAsFile() || metadata.getSize() > 4096)
            throw std::runtime_error("Missing or oversized MU-10 patch metadata.");
        patchMap = juce::SHA256(metadata).toHexString();
    }
    const bool fullRange = patchMap == mu10OboeFullPatchMap;
    if (!fullRange && patchMap != mu10OboePatchMap)
        throw std::runtime_error("MU-10 patch metadata differs from the qualified Oboe maps.");
    const auto controlsDigest = fullRange
        ? "667f580f0698cbe14ec61dea50e012f4c35618a093259495bd7b2e12b7d0f1b5"
        : "594093dca8d9686a0875946c6afbb79bf0643d34ab7a5e0120d4c8606809cc6a";
    const std::array<std::string,1> ids{mu10OboePatchId};
    const auto bank=loadGeneratedLibrary(folder,ids,fullRange ? mu10OboeFullPatchMap : mu10OboePatchMap);
    if(!bank.library) throw std::runtime_error("MU-10: "+bank.problem.toStdString());
    const auto& library=*bank.library;
    if(library.patches.size()!=1 || library.assets.size()!=(fullRange ? 9U : 8U) || !library.gm98Controls.isEmpty()
        || !library.sc55PatchMetadataSha256.isEmpty() || !library.mu10PatchMetadataSha256.isEmpty()
        || !library.mt32PatchMetadataSha256.isEmpty() || !library.canvasPatchMetadataSha256.isEmpty()
        || !library.virtualPatchMetadataSha256.isEmpty())
        throw std::runtime_error("Unexpected MU-10 generated library contents.");
    if(library.mu10Controls.isEmpty() || juce::SHA256(library.mu10Controls).toHexString()!=controlsDigest)
        throw std::runtime_error("MU-10 patch controls differ from the qualified Oboe map.");

    const auto samples=[&](const juce::String& id) -> std::span<const float> {
        const auto asset=std::ranges::find(library.assets,id,&GeneratedLibrary::Asset::id);
        if(asset==library.assets.end() || asset->sampleRate!=44100. || asset->pcm.getNumChannels()!=1)
            throw std::runtime_error("Missing or incompatible generated Oboe wave: "+id.toStdString());
        return {asset->pcm.getReadPointer(0),size_t(asset->pcm.getNumSamples())};
    };
    using romnezia::mu10::experimental::GeneratedOboeWave;
    const std::array firstKeys{fullRange ? 0 : 12,62,70,76,87,98,112};
    std::array<GeneratedOboeWave,firstKeys.size()> waves{};
    const auto zoneCount = fullRange ? waves.size() : waves.size() - 1;
    for(size_t index=0;index<zoneCount;++index) {
        const int key=firstKeys[index];
        const auto id="mu10-oboe-"+juce::String(key).paddedLeft('0',3);
        waves[index]={samples(id),index==0||key==70?samples(id+"-carried"):std::span<const float>{}};
    }
    const std::span controlBytes{static_cast<const std::byte*>(library.mu10Controls.getData()),
                                 library.mu10Controls.getSize()};
    auto model=romnezia::mu10::experimental::prepareGeneratedOboe(controlBytes,std::span(waves).first(zoneCount));
    if(!model) throw std::runtime_error("Cannot prepare the generated Oboe.");
    return model;
}
#endif
}

void writeMu10CacheProjection(std::ostream& stream,const std::filesystem::path& ownerFolder) {
#if QND_HAS_MU10_OBOE_BACKEND
    const auto backend=romnezia::mu10::experimental::createBackend();
    const auto original=prepareMu10Reference(*backend,ownerFolder/"xs289a0.ic07",ownerFolder/"xr709a0.ic11");
    romnezia::mu10::experimental::writeGeneratedOboeProjection(stream,*original);
#else
    (void)stream;
    (void)ownerFolder;
    throw std::runtime_error("This setup tool does not include the MU-10 Oboe renderer.");
#endif
}

void verifyMu10Cache(const std::filesystem::path& cache) {
#if QND_HAS_MU10_OBOE_BACKEND
    const auto absolute=pathUtf8(std::filesystem::absolute(cache));
    prepareMu10Cache(juce::File(juce::String::fromUTF8(absolute.c_str())));
#else
    (void)cache;
    throw std::runtime_error("This setup tool does not include the MU-10 Oboe renderer.");
#endif
}

namespace {
template<class Write>
void projectCanvasOwner(const std::filesystem::path& controlPath,
    const std::filesystem::path& wavePath,const std::filesystem::path& studioPath, Write write) {
    const auto control=readFile(controlPath), wave=readFile(wavePath), studio=readFile(studioPath);
    const std::array images{
        RomImageView{"88 Series control",RomRole::control,control,EvidenceClass::nativeDevice},
        RomImageView{"88 Series canonical wave",RomRole::wave,wave,EvidenceClass::reconstructed},
        RomImageView{"Studio Bank reference",RomRole::unknown,studio,EvidenceClass::softwareReference}
    };
    const auto backend=createSc88Backend();
    auto original=backend->prepare(images);
    if(!original) throw std::runtime_error(original.error);
    write(*original.model, std::span<const std::byte>(studio));
}
}

void writeCanvasCacheProjection(std::ostream& stream,const std::filesystem::path& controlPath,
    const std::filesystem::path& wavePath,const std::filesystem::path& studioPath,bool controlsOnly) {
    projectCanvasOwner(controlPath, wavePath, studioPath, [&](const auto& model, auto) {
        writeCanvasProjection(stream, model, controlsOnly ? CanvasProjectionPart::controls : CanvasProjectionPart::waves);
    });
}

void writeCanvasFullCacheProjection(std::ostream& stream, const std::filesystem::path& controlPath,
    const std::filesystem::path& wavePath, const std::filesystem::path& studioPath) {
    const auto patches = makeCatalog();
    std::vector<canvas::FullCatalogueSelector> catalogue;
    for (const auto& patch : patches) {
        if (isFullCanvasPatch(patch))
            catalogue.push_back({patch.id, patch.bankLsb, patch.object == PatchObject::drumKit ? -1 : patch.bankMsb,
                                 patch.program});
    }
    projectCanvasOwner(controlPath, wavePath, studioPath, [&](const auto& model, auto studio) {
        writeFullCanvasProjection(stream, model, studio, catalogue);
    });
}

void writeVirtualCacheProjection(std::ostream& stream,const std::array<std::filesystem::path,4>& paths,
                                 bool controlsOnly,bool full) {
    std::array<std::vector<std::byte>,4> bytes;
    for(size_t index=0;index<paths.size();++index)
        bytes[index]=readFile(paths[index]);
    const std::array inputs{
        native::RomImageView{"Virtual Bank 1",native::RomRole::wave,bytes[0],native::EvidenceClass::softwareReference},
        native::RomImageView{"Virtual Bank 2",native::RomRole::wave,bytes[1],native::EvidenceClass::softwareReference},
        native::RomImageView{"Virtual Bank 3",native::RomRole::wave,bytes[2],native::EvidenceClass::softwareReference},
        native::RomImageView{"Virtual Bank control data",native::RomRole::firmware,bytes[3],native::EvidenceClass::softwareReference}
    };
    const auto backend=nativeVsc::createVsc32Backend();
    auto original=backend->prepare(inputs);
    if(!original) throw std::runtime_error(original.error);
    auto validation=backend->createInstance(*original.model,44100.,128);
    if(!validation) throw std::runtime_error(validation.error);
    using Part = virtual_bank::ProjectionPart;
    virtual_bank::writeProjection(stream,*original.model,
        full ? (controlsOnly ? Part::fullControls : Part::fullWaves)
             : (controlsOnly ? Part::controls : Part::waves));
}

struct BackendLibrary::Impl {
    std::vector<Patch> catalog=makeCatalog();
    std::shared_ptr<NativeVscBank> vsc;
    std::shared_ptr<VscBank> vscDiagnostic;
    std::unique_ptr<Backend> gmBackend=createGm98Backend();
    std::unique_ptr<Backend> canvasBackend=createSc88Backend();
#if QND_HAS_MU10_EVIDENCE_BACKEND
    std::unique_ptr<Backend> mu10Backend=createMu10Backend();
    std::shared_ptr<const PreparedModel> mu10EvidenceModel;
#endif
#if QND_HAS_MU10_OBOE_BACKEND
    std::unique_ptr<Backend> mu10OboeBackend=romnezia::mu10::experimental::createBackend();
#endif
    std::shared_ptr<const PreparedModel> mu10OboeModel;
    std::string mu10EvidenceStatus="MU-10 evidence backend is not enabled in this build.";
    std::shared_ptr<const PreparedModel> gmModel,canvasModel;
    std::shared_ptr<const canvas::FullLibrary> canvasFullModel;
    std::shared_ptr<const ScvaDrumPlayback> scvaDrums;
    std::unique_ptr<LegacyBanks> legacy;
    std::string folder,status="Select the local owner-media folder to enable patches.";
    bool generatedMode{};
    bool generatedVirtualDriverTablesRequired{};
};
namespace {
constexpr int sealedLibraryProgress = 10;
constexpr int verifiedBanksProgress = 90;
constexpr int verifiedLibraryProgress = 95;
}

BackendLibrary::BackendLibrary():BackendLibrary(std::nullopt) {}
BackendLibrary::BackendLibrary(std::optional<std::filesystem::path> generatedRoot)
    :BackendLibrary(std::move(generatedRoot), nullptr) {}

BackendLibrary::BackendLibrary(std::optional<std::filesystem::path> generatedRoot, std::atomic<int>* progress)
    :impl_(std::make_unique<Impl>()) {
    if(!generatedRoot) {
#ifdef QND_DEFAULT_MEDIA_DIR
        load(std::filesystem::path(QND_DEFAULT_MEDIA_DIR));
#endif
        return;
    }

    impl_->generatedMode=true;
    std::vector<std::string> gmIds;
    for(const auto& patch : impl_->catalog)
        if(patchKind(patch)==PatchKind::gm) gmIds.push_back(patch.id);

    try {
        impl_->folder=pathUtf8(*generatedRoot);
        if(generatedRoot->empty())
            throw std::runtime_error("The generated library folder is missing.");
        const auto root=generatedMediaIoRoot(*generatedRoot);
        const auto file=juce::File(juce::String::fromUTF8(pathUtf8(root).c_str()));
        const auto loaded=loadGeneratedLibrary(file, gmIds);
        if(loaded.library) {
            if(!loaded.library->mu10Controls.isEmpty())
                throw std::runtime_error("MU-10 patch controls belong inside the MU-10 bank.");
            auto model=prepareGeneratedBank(*impl_->gmBackend, *loaded.library,
                                            impl_->catalog, gmIds.size());
            if(!model) throw std::runtime_error("The generated GM98 bank could not be prepared.");

            const auto& bank = *loaded.library;
            const int bankCount = 1 + !bank.sc55PatchMetadataSha256.isEmpty()
                                    + !bank.mt32PatchMetadataSha256.isEmpty()
                                    + !bank.mu10PatchMetadataSha256.isEmpty()
                                    + !bank.canvasPatchMetadataSha256.isEmpty()
                                    + !bank.virtualPatchMetadataSha256.isEmpty();
            int completedBanks = 0;
            const auto bankVerified = [&] {
                if (progress != nullptr)
                    progress->store(sealedLibraryProgress
                        + (verifiedBanksProgress - sealedLibraryProgress) * ++completedBanks / bankCount,
                        std::memory_order_relaxed);
            };
            bankVerified();

            const auto bankRoot = [&](const char* key,const char* name) {
                const auto path=std::filesystem::canonical(root/key);
                if(path.parent_path()!=std::filesystem::canonical(root))
                    throw std::runtime_error(std::string("The ")+name+" bank must stay inside the generated library.");
                return path;
            };
            const auto standaloneBank = [](const GeneratedLibrary& bank) {
                return bank.gm98Controls.isEmpty() && bank.mu10Controls.isEmpty()
                    && bank.sc55PatchMetadataSha256.isEmpty() && bank.mu10PatchMetadataSha256.isEmpty()
                    && bank.mt32PatchMetadataSha256.isEmpty() && bank.canvasPatchMetadataSha256.isEmpty()
                    && bank.virtualPatchMetadataSha256.isEmpty();
            };

            std::filesystem::path sc55Root, mt32Root;
            GeneratedLibraryLoad sc55, mt32;
            std::vector<std::string> sc55Ids, mt32Ids;
            if(!loaded.library->sc55PatchMetadataSha256.isEmpty()) {
                constexpr auto exactMap="efab6577b5bc0895562866e69f13e6f8bde8ccfbf92fc3cae5ae1343b15ceee9";
                if(loaded.library->sc55PatchMetadataSha256!=exactMap)
                    throw std::runtime_error("SC-55 patch metadata differs from the native control map.");
                sc55Root=bankRoot("sc55","SC-55");
                for(const auto& patch : impl_->catalog)
                    if(patch.id.starts_with("roland.sc55.")) sc55Ids.push_back(patch.id);
                sc55=loadGeneratedLibrary(file.getChildFile("sc55"),sc55Ids,exactMap);
                if(!sc55.library) throw std::runtime_error("SC-55: "+sc55.problem.toStdString());
                if(sc55.library->patches.size()!=sc55Ids.size() || !standaloneBank(*sc55.library))
                    throw std::runtime_error("Unexpected SC-55 generated bank contents.");
            }
            if(!loaded.library->mt32PatchMetadataSha256.isEmpty()) {
                const auto& digest = loaded.library->mt32PatchMetadataSha256;
                const bool complete = digest == laTonesFullMetadataSha256;
                if (!complete && digest != laTonesPatchMap)
                    throw std::runtime_error("LA Tones patch metadata differs from the supported library maps.");
                if (complete) {
                    for (const auto& patch : impl_->catalog)
                        if (patch.id.starts_with("roland.mt32.old-v107.")) mt32Ids.push_back(patch.id);
                    if (mt32Ids.size() != laTonesFullPatchCount)
                        throw std::runtime_error("The LA Tones catalog differs from the complete library map.");
                } else {
                    mt32Ids.assign(laTonesPatchIds.begin(), laTonesPatchIds.end());
                }
                mt32Root=bankRoot("mt32","LA Tones");
                mt32=loadGeneratedLibrary(file.getChildFile("mt32"),mt32Ids,
                    complete ? laTonesFullMetadataSha256 : laTonesPatchMap, GeneratedPatchFormat::laTones);
                if(!mt32.library) throw std::runtime_error("LA Tones: "+mt32.problem.toStdString());
                if(mt32.library->patches.size()!=mt32Ids.size()
                   || mt32.library->assets.size() != (complete ? laTonesFullWaveCount : 28)
                   || !standaloneBank(*mt32.library))
                    throw std::runtime_error("Unexpected LA Tones generated bank contents.");
            }

            std::unique_ptr<LegacyBanks> legacy;
            size_t sc55Count=0, laTonesCount=0;
            if(sc55.library || mt32.library) {
                legacy=std::make_unique<LegacyBanks>(sc55Root,sc55.library.get(),mt32Root,mt32.library.get());
                sc55Count=size_t(std::ranges::count_if(impl_->catalog,[&](const Patch& patch) {
                    return patch.id.starts_with("roland.sc55.") && legacy->supports(patch);
                }));
                laTonesCount=size_t(std::ranges::count_if(impl_->catalog,[&](const Patch& patch) {
                    return patch.id.starts_with("roland.mt32.old-v107.") && legacy->supports(patch);
                }));
                if(sc55Count!=sc55Ids.size())
                    throw std::runtime_error("The native SC-55 patch roster does not match QnD.");
                if (sc55.library) bankVerified();
                if(laTonesCount!=mt32Ids.size())
                    throw std::runtime_error("The native LA Tones patch roster does not match QnD.");
                if (mt32.library) bankVerified();
            }
            std::shared_ptr<const PreparedModel> mu10;
            if(!loaded.library->mu10PatchMetadataSha256.isEmpty()) {
#if QND_HAS_MU10_OBOE_BACKEND
                bankRoot("mu10","MU-10");
                mu10=prepareMu10Cache(file.getChildFile("mu10"),loaded.library->mu10PatchMetadataSha256);
                bankVerified();
#else
                throw std::runtime_error("This build does not include the generated Oboe renderer.");
#endif
            }
            std::shared_ptr<const PreparedModel> canvasV1;
            std::shared_ptr<const canvas::FullLibrary> canvasFull;
            size_t canvasCount=0;
            if(!loaded.library->canvasPatchMetadataSha256.isEmpty()) {
                const auto digest=generatedCanvasMapSha256();
                const auto& selected = loaded.library->canvasPatchMetadataSha256;
                const auto fullMap = canvas::fullCanvasMetadataSha256;
                bankRoot("canvas","Studio Bank and 88 Series");
                if (selected == juce::String(fullMap.data(), fullMap.size())) {
                    canvasFull = prepareFullCanvasCache(file.getChildFile("canvas"), impl_->catalog);
                    canvasCount = canvasFull->media().patches.size();
                } else {
                    if (selected != juce::String(digest.data(), digest.size()))
                        throw std::runtime_error("Studio Bank and 88 Series metadata differ from the qualified Factory map.");
                    canvasV1=prepareCanvasCache(*impl_->canvasBackend,file.getChildFile("canvas"));
                    canvasCount=size_t(std::ranges::count_if(impl_->catalog,isGeneratedCanvasPatch));
                    if(!canvasV1 || canvasCount!=generatedCanvasPatchIds().size())
                        throw std::runtime_error("The Studio Bank and 88 Series patch roster does not match QnD.");
                }
                bankVerified();
            }
            std::shared_ptr<NativeVscBank> virtualBank;
            size_t virtualCount=0;
            if(!loaded.library->virtualPatchMetadataSha256.isEmpty()) {
                const auto digest=virtual_bank::metadataSha256();
                const auto fullDigest=virtual_bank::fullMetadataSha256();
                const auto& selected=loaded.library->virtualPatchMetadataSha256;
                const bool full=selected==juce::String(fullDigest.data(),fullDigest.size());
                if(!full && selected!=juce::String(digest.data(),digest.size()))
                    throw std::runtime_error("Virtual Bank metadata differs from the qualified Factory map.");
                bankRoot("virtual","Virtual Bank");
                try {
                    virtualBank=prepareVirtualCache(file.getChildFile("virtual"),full);
                } catch (const virtual_bank::MissingDriverTables&) {
                    impl_->generatedVirtualDriverTablesRequired=true;
                    throw;
                }
                virtualCount=size_t(std::ranges::count_if(impl_->catalog,[&](const auto& patch) {
                    return isGeneratedVirtualPatch(*virtualBank,patch) && nativePatchSupported(*virtualBank,patch);
                }));
                const auto expected=full ? virtual_bank::fullPatchIds() : virtual_bank::patchIds();
                if(virtualCount!=expected.size())
                    throw std::runtime_error("The Virtual Bank patch roster does not match QnD.");
                bankVerified();
            }
            impl_->status=std::to_string(gmIds.size()+sc55Count+laTonesCount+size_t(bool(mu10))+canvasCount+virtualCount)
                +" generated patches ready.";
            impl_->legacy=std::move(legacy);
            impl_->mu10OboeModel=std::move(mu10);
            impl_->canvasModel=std::move(canvasV1);
            impl_->canvasFullModel=std::move(canvasFull);
            impl_->vsc=std::move(virtualBank);
            impl_->gmModel=std::move(model);
        } else {
            impl_->status=loaded.problem.toStdString();
        }
    } catch(const std::filesystem::filesystem_error&) {
        impl_->status="Cannot access the generated library. Repair it or reinstall, then reload QnD.";
    } catch(const std::exception& error) {
        impl_->status=error.what();
        if(!impl_->status.ends_with("reload QnD."))
            impl_->status+=" Repair the library or reinstall, then reload QnD.";
    } catch(const std::string& error) {
        impl_->status=error+" Repair the library or reinstall, then reload QnD.";
    }

    for(auto& patch : impl_->catalog) {
        const bool isGm=patchKind(patch)==PatchKind::gm;
        const bool isLegacy=impl_->legacy && (patch.id.starts_with("roland.sc55.") || patch.id.starts_with("roland.mt32.old-v107."))
            && impl_->legacy->supports(patch);
        const bool isMu10=impl_->mu10OboeModel && patch.id==mu10OboePatchId;
        const bool isCanvas=(impl_->canvasFullModel && isFullCanvasPatch(patch))
                         || (impl_->canvasModel && isGeneratedCanvasPatch(patch));
        const bool isVirtual=impl_->vsc && isGeneratedVirtualPatch(*impl_->vsc,patch);
        patch.available=generatedMediaReady() && (isGm || isLegacy || isMu10 || isCanvas || isVirtual);
        patch.availabilityReason=patch.available ? std::string{}
            : (generatedMediaReady() ? "This patch is outside the generated library." : impl_->status);
    }
}
BackendLibrary::~BackendLibrary()=default;
std::string BackendLibrary::preparedSelectionProblem(const std::filesystem::path& folder, std::atomic<int>* progress) {
    if (progress != nullptr) progress->store(0, std::memory_order_relaxed);
    try {
        const auto root = generatedMediaIoRoot(folder);
        requirePreparedLibrarySeal(juce::File(juce::String::fromUTF8(pathUtf8(root).c_str())));
        if (progress != nullptr) progress->store(sealedLibraryProgress, std::memory_order_relaxed);
        const BackendLibrary candidate(folder, progress);
        if (candidate.generatedMediaReady()) {
            if (progress != nullptr) progress->store(verifiedLibraryProgress, std::memory_order_relaxed);
            return {};
        }
        auto problem = candidate.status();
        const auto advice = problem.find(" Repair the library or reinstall, then reload QnD.");
        if (advice != std::string::npos) problem.resize(advice);
        return problem;
    } catch (const std::filesystem::filesystem_error&) {
        return "Some files in this library folder are missing or unreadable.";
    } catch (const std::exception& error) {
        return error.what();
    }
}
bool BackendLibrary::generatedMode() const noexcept {return impl_->generatedMode;}
bool BackendLibrary::generatedMediaReady() const noexcept {
    return generatedMode() && static_cast<bool>(impl_->gmModel);
}
bool BackendLibrary::generatedVirtualDriverTablesRequired() const noexcept {
    return impl_->generatedVirtualDriverTablesRequired;
}
const std::vector<Patch>& BackendLibrary::patches() const {return impl_->catalog;}
std::string BackendLibrary::status() const {return impl_->status;}
std::string BackendLibrary::mediaFolder() const {return impl_->folder;}
bool BackendLibrary::prepareMu10Evidence(const std::filesystem::path& folder) {
    if(generatedMode()) {
        impl_->mu10EvidenceStatus="MU-10 evidence is unavailable in generated library mode.";
        return false;
    }
#if QND_HAS_MU10_EVIDENCE_BACKEND
    try {
        auto control=readFile(folder/"xs289a0.ic07");
        auto wave=readFile(folder/"xr709a0.ic11");
        const std::array images{
            RomImageView{"xs289a0.ic07",RomRole::control,control,EvidenceClass::softwareReference},
            RomImageView{"xr709a0.ic11",RomRole::wave,wave,EvidenceClass::softwareReference}};
        auto prepared=impl_->mu10Backend->prepare(images);
        if(!prepared) throw std::runtime_error(prepared.error);
#if QND_HAS_MU10_OBOE_BACKEND
        auto oboePrepared=impl_->mu10OboeBackend->prepare(images);
        if(!oboePrepared) throw std::runtime_error(oboePrepared.error);
        impl_->mu10OboeModel=std::shared_ptr<const PreparedModel>(std::move(oboePrepared.model));
        for(auto& patch:impl_->catalog) {
            if(patch.id=="yamaha.mu10.experimental.msb000.pc068") {
                patch.available=true;
                patch.availabilityReason="Exact MU-10 software-reference pair prepared; bounded dry MAME-reference Oboe model, with hardware parity unclaimed.";
            }
        }
#endif
        impl_->mu10EvidenceModel=std::shared_ptr<const PreparedModel>(std::move(prepared.model));
        impl_->mu10EvidenceStatus=
            "Exact MU-10 v0.05 software-reference pair prepared in ADEL. "
#if QND_HAS_MU10_OBOE_BACKEND
            "Bounded program-68 Oboe dry renderer prepared from MAME software-reference traces; "
            "native SWP00 behavior and physical-ROM custody remain open.";
#else
            "No playable patch or audio renderer is admitted; physical-ROM custody remains open.";
#endif
        return true;
    } catch(const std::exception& error) {
        impl_->mu10EvidenceModel.reset();
#if QND_HAS_MU10_OBOE_BACKEND
        impl_->mu10OboeModel.reset();
        for(auto& patch:impl_->catalog) {
            if(patch.id=="yamaha.mu10.experimental.msb000.pc068") {
                patch.available=false;
                patch.availabilityReason="MU-10 Oboe software-reference preparation failed: "+std::string{error.what()};
            }
        }
#endif
        impl_->mu10EvidenceStatus="MU-10 evidence preparation failed: "+std::string{error.what()};
        return false;
    }
#else
    (void)folder;
    impl_->mu10EvidenceStatus="MU-10 evidence preparation is disabled in this build.";
    return false;
#endif
}
std::optional<Mu10EvidenceInfo> BackendLibrary::mu10EvidenceInfo() const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    if(!impl_->mu10EvidenceModel) return std::nullopt;
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) return std::nullopt;
    Mu10EvidenceInfo info;
    info.modelId=std::string{model->modelId()};
    const auto fingerprints=model->fingerprints();
    info.sourceImages.assign(fingerprints.begin(),fingerprints.end());
    info.transformedControlSha256=sha256(model->transformedControlImage());
    return info;
#else
    return std::nullopt;
#endif
}
std::string BackendLibrary::mu10EvidenceStatus() const {return impl_->mu10EvidenceStatus;}
bool BackendLibrary::inspectMu10Candidate(const Mu10CandidateInputs& inputs,
    Mu10CandidateProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    if(!impl_->mu10EvidenceModel) {
        error="No exact MU-10 software-reference pair is prepared.";
        return false;
    }
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) {
        error="Prepared MU-10 model has an unexpected implementation type.";
        return false;
    }
    const auto control=model->transformedControlImage();
    mu10_note_path_c582_candidate_inputs raw{};
    raw.mode=inputs.mode;
    raw.object_field_01=inputs.objectField01;
    raw.object_field_02=inputs.objectField02;
    raw.object_field_03=inputs.objectField03;
    raw.event_and_threshold.event_key=inputs.eventKey;
    raw.event_and_threshold.event_velocity=inputs.eventVelocity;
    raw.event_and_threshold.ram_603652=inputs.ram603652;
    raw.event_and_threshold.ram_603655=inputs.ram603655;
    raw.event_and_threshold.threshold_606a60=inputs.threshold606a60;
    raw.event_and_threshold.context_606a34_plus_08=inputs.context606a34Plus08;
    raw.event_and_threshold.context_606a34_plus_ba=inputs.context606a34PlusBa;
    raw.event_and_threshold.helper_r1=inputs.helperR1;
    raw.event_and_threshold.global_60336f=inputs.global60336f;
    raw.event_and_threshold.global_60336a=inputs.global60336a;
    raw.event_and_threshold.global_603362=inputs.global603362;
    mu10_note_path_c582_candidate_result result{};
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(control.data());
    const auto status=mu10_note_path_c582_candidate_resolve(
        bytes,control.size(),&raw,&result);
    if(status!=0) {
        error="MU-10 C582-to-row candidate rejected the explicit state (status "+
            std::to_string(status)+").";
        return false;
    }
    Mu10CandidateProjection next;
    next.c582SourceOffset=result.c6_source.source_offset;
    next.c582Value=result.c6_source.value;
    next.c582Route=result.c6_source.route;
    next.disposition=result.note_path.disposition;
    next.routeKind=result.note_path.route_kind;
    next.selectorFirst=result.note_path.selector_first;
    next.selectorSecond=result.note_path.selector_second;
    next.threshold=result.note_path.threshold;
    next.recordCandidate=result.note_path.record_candidate;
    next.descriptorPointerCandidate=result.note_path.descriptor_pointer_candidate;
    next.selectorInputPointerCandidate=result.note_path.selector_input_pointer_candidate;
    next.selectedRowAddress=result.note_path.selected_row_address;
    std::copy(std::begin(result.note_path.row_bytes),
        std::end(result.note_path.row_bytes),next.rowBytes.begin());
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10SelectorRow(const Mu10SelectorRowInputs& inputs,
    Mu10SelectorRowProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    if(!impl_->mu10EvidenceModel) {
        error="No exact MU-10 software-reference pair is prepared.";
        return false;
    }
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) {
        error="Prepared MU-10 model has an unexpected implementation type.";
        return false;
    }
    const auto control=model->transformedControlImage();
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(control.data());
    mu10_selector_row_selection result{};
    const auto status=mu10_selector_row_select(bytes,control.size(),
        inputs.selectorFirst,inputs.selectorSecond,inputs.thresholdCandidate,&result);
    if(status!=0) {
        error="MU-10 selector-row candidate rejected explicit raw inputs (status "+
            std::to_string(status)+").";
        return false;
    }
    Mu10SelectorRowProjection next;
    next.firstRowAddress=result.first_row_address;
    next.selectedRowAddress=result.selected_row_address;
    next.rowsExamined=result.rows_examined;
    next.matched=result.matched!=0U;
    if(next.matched) {
        if(next.selectedRowAddress>control.size() ||
            control.size()-next.selectedRowAddress<next.rowBytes.size()) {
            error="MU-10 selector-row candidate returned a row outside the prepared image.";
            return false;
        }
        std::copy_n(bytes+next.selectedRowAddress,next.rowBytes.size(),
            next.rowBytes.begin());
    }
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10RowWaveCandidate(
    const Mu10SelectorRowInputs& inputs,
    Mu10RowWaveCandidateProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    Mu10SelectorRowProjection selected;
    if(!inspectMu10SelectorRow(inputs,selected,error)) return false;
    if(!selected.matched) {
        error="MU-10 selector did not match a row; no wave-offset candidate is available.";
        return false;
    }
    if(!impl_->mu10EvidenceModel) {
        error="No exact MU-10 software-reference pair is prepared.";
        return false;
    }
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) {
        error="Prepared MU-10 model has an unexpected implementation type.";
        return false;
    }
    qnd_mu10_row_wave_candidate_result extracted{};
    const auto status=qnd_mu10_row_wave_candidate_extract(
        selected.rowBytes.data(),selected.rowBytes.size(),&extracted);
    if(status!=QND_MU10_ROW_WAVE_CANDIDATE_OK) {
        error="MU-10 row-wave candidate extractor rejected the selected row (status "+
            std::to_string(status)+").";
        return false;
    }
    const auto wave=model->waveImage();
    Mu10RowWaveCandidateProjection next;
    next.selectedRowAddress=selected.selectedRowAddress;
    std::copy(std::begin(extracted.raw_start_bytes),
        std::end(extracted.raw_start_bytes),next.rawStartBytes.begin());
    std::copy(std::begin(extracted.raw_loop_bytes),
        std::end(extracted.raw_loop_bytes),next.rawLoopBytes.begin());
    next.candidateWaveOffset=extracted.candidate_offset;
    next.withinWaveImage=next.candidateWaveOffset<wave.size();
    constexpr std::size_t prefixSize=16U;
    if(next.withinWaveImage &&
        wave.size()-next.candidateWaveOffset>=prefixSize) {
        for(std::size_t i=0;i<prefixSize;++i)
            next.wavePrefix[i]=std::to_integer<std::uint8_t>(
                wave[next.candidateWaveOffset+i]);
        next.has16BytePrefix=true;
    }
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10SelectedRowStage(
    const Mu10SelectorRowInputs& inputs,
    Mu10SelectedRowStageProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    Mu10SelectorRowProjection selected;
    if(!inspectMu10SelectorRow(inputs,selected,error)) return false;
    if(!selected.matched) {
        error="MU-10 selector did not match a row; no staging projection is available.";
        return false;
    }
    std::array<std::uint8_t,MU10_SELECTED_ROW_STAGING_BYTES> staging{};
    const auto status=mu10_selected_row_stage(selected.rowBytes.data(),
        selected.rowBytes.size(),staging.data(),staging.size());
    if(status!=0) {
        error="MU-10 selected-row C11 staging rejected the ROM-backed row (status "+
            std::to_string(status)+").";
        return false;
    }
    constexpr std::array<std::uint8_t,8> stagedOffsets{
        0x02U,0x03U,0x1CU,0x1DU,0x15U,0x16U,0x17U,0x18U};
    Mu10SelectedRowStageProjection next;
    next.selectedRowAddress=selected.selectedRowAddress;
    next.firmwareStagingBase=0x00606A78U;
    next.rawRowBytes=selected.rowBytes;
    for(std::size_t i=0;i<stagedOffsets.size();++i) {
        next.fields[i].stagingOffset=stagedOffsets[i];
        next.fields[i].value=staging[stagedOffsets[i]];
    }
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10ThresholdSource(
    const Mu10ThresholdSourceInputs& inputs,
    Mu10ThresholdSourceProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    if(!impl_->mu10EvidenceModel) {
        error="No exact MU-10 software-reference pair is prepared.";
        return false;
    }
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) {
        error="Prepared MU-10 model has an unexpected implementation type.";
        return false;
    }
    if(inputs.descriptorPlus11!=0U) {
        error="MU-10 threshold-source mapping is qualified only for descriptor index 0.";
        return false;
    }
    constexpr std::uint32_t tableOffset=0x00000C62U;
    constexpr std::uint16_t divisor=100U;
    const auto control=model->transformedControlImage();
    if(control.size()<=tableOffset) {
        error="Prepared MU-10 control image does not contain the index-0 threshold scale byte.";
        return false;
    }
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(control.data());
    const auto lookupScale=bytes[tableOffset];
    const qnd_mu10_threshold_source_inputs raw{
        inputs.descriptorPlus12,inputs.eventKey,lookupScale,divisor};
    qnd_mu10_threshold_source_result result{};
    const auto status=qnd_mu10_threshold_source_adjust(&raw,&result);
    if(status!=QND_MU10_THRESHOLD_SOURCE_OK) {
        error="MU-10 threshold-source C11 projection rejected the index-0 event (status "+
            std::to_string(status)+"); unsupported remainder/range paths remain explicit.";
        return false;
    }
    Mu10ThresholdSourceProjection next;
    next.descriptorIndex=inputs.descriptorPlus11;
    next.lookupTableOffset=tableOffset;
    next.lookupScale=lookupScale;
    next.signedKeyDelta=result.signed_delta;
    next.magnitude=result.magnitude;
    next.product=result.product;
    next.quotient=result.quotient;
    next.remainder=result.remainder;
    next.adjustedThreshold=result.adjusted_threshold;
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10ThresholdedRowStage(
    const Mu10ThresholdedRowStageInputs& inputs,
    Mu10ThresholdedRowStageProjection& projection,std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    Mu10ThresholdSourceProjection thresholdSource;
    if(!inspectMu10ThresholdSource(inputs.thresholdSource,thresholdSource,error))
        return false;
    const mu10_selector_threshold_inputs raw{
        thresholdSource.adjustedThreshold,
        inputs.thresholdInputs.context606a34Plus08,
        inputs.thresholdInputs.descriptorPlus0f,
        inputs.thresholdInputs.context606a34PlusBa,
        inputs.thresholdInputs.helperR1,
        inputs.thresholdInputs.global60336f,
        inputs.thresholdInputs.global60336a,
        inputs.thresholdInputs.global603362};
    std::uint8_t threshold{};
    const auto thresholdStatus=mu10_selector_threshold_adjust(&raw,&threshold);
    if(thresholdStatus!=0) {
        error="MU-10 selector-threshold C11 candidate rejected the explicit raw operands (status "+
            std::to_string(thresholdStatus)+").";
        return false;
    }
    Mu10SelectedRowStageProjection rowStage;
    const Mu10SelectorRowInputs selectorInputs{
        inputs.selectorFirst,inputs.selectorSecond,threshold};
    if(!inspectMu10SelectedRowStage(selectorInputs,rowStage,error)) return false;
    Mu10ThresholdedRowStageProjection next;
    next.thresholdSource=thresholdSource;
    next.computedThreshold=threshold;
    next.rowStage=rowStage;
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10ThresholdedVoiceDataCandidate(
    const Mu10ThresholdedRowStageInputs& inputs,
    Mu10ThresholdedVoiceDataCandidateProjection& projection,
    std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    Mu10ThresholdedRowStageProjection staged;
    if(!inspectMu10ThresholdedRowStage(inputs,staged,error)) return false;
    const Mu10SelectorRowInputs selectorInputs{
        inputs.selectorFirst,inputs.selectorSecond,staged.computedThreshold};
    Mu10RowWaveCandidateProjection waveCandidate;
    if(!inspectMu10RowWaveCandidate(selectorInputs,waveCandidate,error)) return false;
    Mu10ThresholdedVoiceDataCandidateProjection next;
    next.thresholdedStage=staged;
    next.rowWaveCandidate=waveCandidate;
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::inspectMu10RomDescriptorVoiceData(
    const Mu10RomDescriptorVoiceDataInputs& inputs,
    Mu10RomDescriptorVoiceDataProjection& projection,
    std::string& error) const {
#if QND_HAS_MU10_EVIDENCE_BACKEND
    if(!impl_->mu10EvidenceModel) {
        error="No exact MU-10 software-reference pair is prepared.";
        return false;
    }
    const auto* model=dynamic_cast<const Mu10PreparedModel*>(
        impl_->mu10EvidenceModel.get());
    if(model==nullptr) {
        error="Prepared MU-10 model has an unexpected implementation type.";
        return false;
    }
    const auto control=model->transformedControlImage();
    const auto wave=model->waveImage();
    const qnd_mu10_rom_voice_data_inputs rawInputs{
        reinterpret_cast<const std::uint8_t*>(control.data()),control.size(),
        reinterpret_cast<const std::uint8_t*>(wave.data()),wave.size(),
        inputs.descriptorRomOffset,inputs.eventKey,inputs.objectPlus08,
        inputs.objectPlusBa,inputs.helperR1,inputs.global60336f,
        inputs.global60336a,inputs.global603362};
    qnd_mu10_rom_voice_data_result rawResult{};
    const auto status=qnd_mu10_rom_voice_data_candidate(&rawInputs,&rawResult);
    if(status!=QND_MU10_ROM_VOICE_DATA_OK) {
        error="MU-10 C11 descriptor-to-row-to-wave candidate rejected the explicit inputs (status "+
            std::to_string(status)+"); unresolved paths remain explicit.";
        return false;
    }
    Mu10RomDescriptorVoiceDataProjection next;
    next.descriptorRomOffset=rawResult.descriptor_rom_offset;
    next.selectorBytes={rawResult.selector_bytes[0],rawResult.selector_bytes[1]};
    next.descriptorPlus0f=rawResult.descriptor_plus_0f;
    next.descriptorPlus11=rawResult.descriptor_plus_11;
    next.descriptorPlus12=rawResult.descriptor_plus_12;
    auto& stage=next.voiceData.thresholdedStage;
    stage.thresholdSource.descriptorIndex=rawResult.descriptor_index;
    stage.thresholdSource.lookupTableOffset=rawResult.lookup_table_offset;
    stage.thresholdSource.lookupScale=rawResult.lookup_scale;
    stage.thresholdSource.signedKeyDelta=rawResult.signed_key_delta;
    stage.thresholdSource.magnitude=rawResult.magnitude;
    stage.thresholdSource.product=rawResult.product;
    stage.thresholdSource.quotient=rawResult.quotient;
    stage.thresholdSource.remainder=rawResult.remainder;
    stage.thresholdSource.adjustedThreshold=rawResult.adjusted_threshold;
    stage.computedThreshold=rawResult.selector_threshold;
    auto& rowStage=stage.rowStage;
    rowStage.selectedRowAddress=rawResult.selected_row_address;
    rowStage.firmwareStagingBase=rawResult.firmware_staging_base;
    std::copy(std::begin(rawResult.raw_row),std::end(rawResult.raw_row),
        rowStage.rawRowBytes.begin());
    for(std::size_t i=0;i<rowStage.fields.size();++i) {
        rowStage.fields[i].stagingOffset=rawResult.stage_fields[i].staging_offset;
        rowStage.fields[i].value=rawResult.stage_fields[i].value;
    }
    auto& waveCandidate=next.voiceData.rowWaveCandidate;
    waveCandidate.selectedRowAddress=rawResult.selected_row_address;
    waveCandidate.rawStartBytes={rawResult.raw_start_bytes[0],rawResult.raw_start_bytes[1]};
    waveCandidate.rawLoopBytes={rawResult.raw_loop_bytes[0],rawResult.raw_loop_bytes[1]};
    waveCandidate.candidateWaveOffset=rawResult.candidate_wave_offset;
    waveCandidate.withinWaveImage=rawResult.within_wave_image!=0U;
    waveCandidate.has16BytePrefix=rawResult.has_wave_prefix!=0U;
    std::copy(std::begin(rawResult.wave_prefix),std::end(rawResult.wave_prefix),
        waveCandidate.wavePrefix.begin());
    projection=next;
    error.clear();
    return true;
#else
    (void)inputs;
    (void)projection;
    error="MU-10 evidence backend is disabled in this build.";
    return false;
#endif
}
bool BackendLibrary::load(const std::filesystem::path& folder) {
    if(generatedMode()) return false;
    auto legacy=std::make_unique<LegacyBanks>(folder);
    std::shared_ptr<NativeVscBank> vsc;
    std::shared_ptr<const PreparedModel> gm,canvas;
    std::shared_ptr<const ScvaDrumPlayback> scvaDrums;
    std::string mu10OboeProblem;
#if QND_HAS_MU10_OBOE_BACKEND
    std::shared_ptr<const PreparedModel> mu10Oboe;
    try {
        mu10Oboe=prepareMu10Reference(*impl_->mu10OboeBackend,mu10File(folder,"xs289a0.ic07"),
                                      mu10File(folder,"xr709a0.ic11"));
    } catch(const std::exception& error) {
        mu10OboeProblem=error.what();
    }
#endif
    std::string problems;
    const auto canvasPaths=canvasFiles(folder);
    const auto key=mediaCacheKey(folder)+canvasCacheKey(canvasPaths);
    auto& cache=bankCache();
    // Control-thread cache only. Hash-validated banks are immutable, shared
    // across plugin instances, and invalidated when source file identity changes.
    std::unique_lock cacheLock(cache.mutex);
    bool cached=false;
    if(cache.key==key) {
        vsc=cache.vsc.lock();gm=cache.gm.lock();canvas=cache.canvas.lock();problems=cache.problems;
        scvaDrums=cache.scvaDrums.lock();
        cached=(!cache.hadVsc || vsc) && (!cache.hadGm || gm) &&
            (!cache.hadCanvas || canvas) && (!cache.hadScvaDrums || scvaDrums) && (vsc || gm || canvas || scvaDrums);
    }
    if(!cached) {vsc.reset();gm.reset();canvas.reset();scvaDrums.reset();problems.clear();}
    if(!cached) try {
        vsc=prepareNativeVscBank(folder);
    } catch(const std::exception& error) {vsc.reset();problems=error.what();}
    if(!cached) try {
        auto dls=readFile(folder/"gm16.dls"),dll=readFile(folder/"dmsynth.dll");
        const std::array images{RomImageView{"GM16.DLS",RomRole::wave,dls,EvidenceClass::softwareReference},
            RomImageView{"dmsynth.dll",RomRole::unknown,dll,EvidenceClass::softwareReference}};
        auto prepared=impl_->gmBackend->prepare(images);
        if(!prepared) throw std::runtime_error(prepared.error);
        gm=std::shared_ptr<const PreparedModel>(std::move(prepared.model));
    } catch(const std::exception& error) {if(!problems.empty()) problems+="; ";problems+=error.what();}
    if(!cached) try {
        auto control=readFile(canvasPaths[0]),wave=readFile(canvasPaths[1]),sccore=readFile(canvasPaths[2]);
        const std::array images{RomImageView{"SC-88 control",RomRole::control,control,EvidenceClass::nativeDevice},
            RomImageView{"SC-88 reconstructed canonical wave",RomRole::wave,wave,EvidenceClass::reconstructed},
            RomImageView{"SCCore.dll software reference",RomRole::unknown,sccore,EvidenceClass::softwareReference}};
        auto prepared=impl_->canvasBackend->prepare(images);
        if(!prepared) throw std::runtime_error(prepared.error);
        canvas=std::shared_ptr<const PreparedModel>(std::move(prepared.model));
    } catch(const std::exception& error) {if(!problems.empty()) problems+="; ";problems+=error.what();}
    cache.key=key;cache.vsc=vsc;cache.gm=gm;cache.canvas=canvas;cache.problems=problems;
    if(!cached) try {
        const auto image=readFile(canvasPaths[2]);
        const auto identity=fingerprint({"SCCore.dll 1.1.6 factory drums",RomRole::unknown,image,EvidenceClass::softwareReference});
        if(identity.sha256.hex()!="117e6aa147a96fbde5e10d2caf16c89965acc1e44235fd245992216cc620bdb1")
            throw std::runtime_error("SCVA factory core hash rejected");
        auto prepared=prepareScvaDrums(image);
        if(!prepared.good())throw std::runtime_error(prepared.error);
        prepared.sourceFingerprints.push_back(sourceFingerprint(identity));
        // Freeze validated preparation off-thread before immutable publication.
        // Playback retains exact points/loop metadata without preparation deltas.
        scvaDrums=std::make_shared<const ScvaDrumPlayback>(freezeScvaDrums(std::move(prepared)));
    } catch(const std::exception& error) {if(!problems.empty())problems+="; ";problems+=error.what();}
    cache.scvaDrums=scvaDrums;cache.hadScvaDrums=static_cast<bool>(scvaDrums);cache.problems=problems;
    cache.hadVsc=static_cast<bool>(vsc);cache.hadGm=static_cast<bool>(gm);cache.hadCanvas=static_cast<bool>(canvas);
    cacheLock.unlock();
    if(!vsc && !gm && !canvas && !scvaDrums
#if QND_HAS_MU10_OBOE_BACKEND
       && !mu10Oboe
#endif
       && !std::any_of(impl_->catalog.begin(),impl_->catalog.end(),[&](const Patch& p){return legacy->supports(p);})) {
        impl_->status=(impl_->vsc || impl_->gmModel || impl_->canvasModel)
            ? "Could not load requested media; kept current library: "+problems
            : "No owner media loaded: "+problems;
        return false;
    }
    // Atomic-at-control-boundary commit; the processor must serialize control
    // operations. Existing engines retain their previous immutable models.
    impl_->vsc=std::move(vsc);impl_->gmModel=std::move(gm);impl_->canvasModel=std::move(canvas);impl_->folder=pathUtf8(folder);
    impl_->scvaDrums=std::move(scvaDrums);
#if QND_HAS_MU10_OBOE_BACKEND
    impl_->mu10OboeModel=std::move(mu10Oboe);
#endif
    impl_->vscDiagnostic.reset();
    impl_->legacy=std::move(legacy);
    if(!impl_->legacy->status().empty())problems+=" | "+impl_->legacy->status();
    std::size_t available=0;
    for(auto& patch:impl_->catalog) {
        const auto kind=patchKind(patch);
        patch.available=kind==PatchKind::gm ? static_cast<bool>(impl_->gmModel) :
            kind==PatchKind::legacy ? impl_->legacy->supports(patch) :
            kind==PatchKind::canvas ? static_cast<bool>(impl_->canvasModel) :
            kind==PatchKind::scvaDrum ? impl_->scvaDrums && impl_->scvaDrums->find(patch.bankLsb,patch.program) :
            kind==PatchKind::mu10 ? static_cast<bool>(impl_->mu10OboeModel) :
            kind==PatchKind::vsc ? static_cast<bool>(impl_->vsc) : false;
        if(kind==PatchKind::mu10 && !patch.available && !mu10OboeProblem.empty())
            patch.availabilityReason="MU-10 Oboe software-reference preparation failed: "+mu10OboeProblem;
        if(patch.available && kind==PatchKind::vsc) {
            patch.available=nativePatchSupported(*impl_->vsc,patch);
            if(!patch.available && patch.availabilityReason=="The matching exact owner-media set must be loaded locally.")
                patch.availabilityReason="The current native VSC resolver rejects this exact coordinate or has no admitted sample/velocity region. Tone substitution is disabled.";
        }
        if(patch.available) ++available;
    }
    impl_->status=std::to_string(available)+" / "+std::to_string(impl_->catalog.size())+" patches ready | Native VSC dry / other backends retain their disclosed limits";
#if QND_HAS_MU10_OBOE_BACKEND
    impl_->status+=" | MU-10 Oboe software-reference only";
#endif
    if(!problems.empty()) impl_->status+=" | "+problems;
    return available!=0;
}
std::unique_ptr<LayerEngine> BackendLibrary::createEngine(std::size_t index,double sampleRate,std::uint32_t block) const {
    if(index>=impl_->catalog.size() || !impl_->catalog[index].available || !std::isfinite(sampleRate) || sampleRate<8000 || sampleRate>384000 || block==0) return {};
    const auto& patch=impl_->catalog[index];
    if (impl_->canvasFullModel && isFullCanvasPatch(patch)) {
        const auto& bank = *impl_->canvasFullModel;
        const auto& controls = bank.controls();
        std::unique_ptr<Sc88DryAlphaEngine> engine;
        if (patchKind(patch) == PatchKind::scvaDrum) {
            const auto* kit = bank.findKit(patch.bankLsb, patch.program);
            if (kit == nullptr) return {};
            engine = std::make_unique<Sc88DryAlphaEngine>(bank.kits(), std::span<const Sc88DryAlphaPatch>{},
                controls.kitInterpolation, controls.kitTables, sampleRate, block);
            engine->setScvaDrumKit(kit, controls.kitTones);
        } else {
            engine = std::make_unique<Sc88DryAlphaEngine>(bank.melodic(), controls.patches,
                controls.interpolation, controls.melodicTables, sampleRate, block);
        }
        const std::vector<std::string> fingerprints{
            "Generated Canvas controls SHA-256 " + std::string(canvas::fullCanvasControlSha256)};
        return std::make_unique<PreparedLayer>(impl_->canvasFullModel, std::move(engine), patch, block, fingerprints);
    }
    if(patchKind(patch)==PatchKind::scvaDrum) {
        const auto& bank=*impl_->scvaDrums;
        const auto* kit=bank.find(patch.bankLsb,patch.program);
        if(!kit || kit->name!=patch.name)return {};
        auto engine=std::make_unique<Sc88DryAlphaEngine>(bank.waves,std::span<const Sc88DryAlphaPatch>{},bank.interpolation,bank.tables,sampleRate,block);
        engine->setScvaDrumKit(kit,bank.tones);
        return std::make_unique<PreparedLayer>(impl_->scvaDrums,std::move(engine),patch,block,bank.sourceFingerprints);
    }
    if(patchKind(patch)==PatchKind::legacy)return impl_->legacy->create(patch,sampleRate,block);
    if(patchKind(patch)==PatchKind::vsc) {
        // Exact integer host clocks keep the bridge phase and event timestamps
        // independent of callback splits. Supported DAW clocks include 44.1,
        // 48 and 96 kHz; the native engine itself remains at 44.1 kHz.
        if(!impl_->vsc || std::abs(sampleRate-std::round(sampleRate))>1.e-6)return {};
        const auto nativeBlock=(std::uint64_t(block)*44100+std::uint64_t(std::llround(sampleRate))-1)/
            std::uint64_t(std::llround(sampleRate))+2;
        if(nativeBlock>std::numeric_limits<std::uint32_t>::max())return {};
        auto result=impl_->vsc->backend->createInstance(*impl_->vsc->model,44100.,std::uint32_t(nativeBlock));
        if(!result)return {};
        return std::make_unique<NativeVscLayer>(impl_->vsc,std::move(result.instance),patch,sampleRate,block);
    }
    std::shared_ptr<const void> owner;
    std::unique_ptr<EngineInstance> engine;
    std::vector<std::string> sourceFingerprints;
    if(patchKind(patch)==PatchKind::mu10) {
#if QND_HAS_MU10_OBOE_BACKEND
        if(!impl_->mu10OboeModel) return {};
        auto result=impl_->mu10OboeBackend->createInstance(*impl_->mu10OboeModel,sampleRate,block);
        if(!result) return {};
        engine=std::move(result.instance);owner=impl_->mu10OboeModel;
        sourceFingerprints=modelSourceFingerprints(*impl_->mu10OboeModel);
#else
        return {};
#endif
    } else if(patchKind(patch)==PatchKind::gm) {
        auto result=impl_->gmBackend->createInstance(*impl_->gmModel,sampleRate,block);
        if(!result) return {};
        engine=std::move(result.instance);owner=impl_->gmModel;
        sourceFingerprints=modelSourceFingerprints(*impl_->gmModel);
    } else if(patchKind(patch)==PatchKind::canvas) {
        auto result=impl_->canvasBackend->createInstance(*impl_->canvasModel,sampleRate,block);
        if(!result) return {};
        engine=std::move(result.instance);owner=impl_->canvasModel;
        sourceFingerprints=modelSourceFingerprints(*impl_->canvasModel);
    } else return {};
    return std::make_unique<PreparedLayer>(std::move(owner),std::move(engine),patch,block,sourceFingerprints);
}
std::unique_ptr<LayerEngine> BackendLibrary::createVscFilterProbe(std::size_t index,double sampleRate,std::uint32_t block) const {
    if(index>=impl_->catalog.size() || !impl_->catalog[index].available ||
       patchKind(impl_->catalog[index])!=PatchKind::vsc || !impl_->vsc || generatedMode() ||
       !std::isfinite(sampleRate) || sampleRate<8000 || sampleRate>384000 || block==0)return {};
    struct ProbeOwner {std::shared_ptr<VscBank> bank;std::array<Sc88DryAlphaPatch,1> patches;};
    const auto& identity=impl_->catalog[index];
    auto owner=std::make_shared<ProbeOwner>();
    // Off-thread historical diagnostic only: do not make the production model
    // depend on the archived shared-sampler tables, topology or host-rate path.
    if(!impl_->vscDiagnostic)impl_->vscDiagnostic=prepareVscDiagnosticBank(impl_->vsc->ownerFolder);
    owner->bank=impl_->vscDiagnostic;
    const auto found=std::find_if(owner->bank->patches.begin(),owner->bank->patches.end(),[&](const auto& p){
        return static_cast<int>(p.toneMap)==identity.bankLsb && p.bankMsb==identity.bankMsb && p.program==identity.program;});
    if(found==owner->bank->patches.end())return {};
    owner->patches[0]=*found;
    for(auto& partial:owner->patches[0].partials)partial.vsc32Parameters[39]=2;
    auto engine=std::make_unique<Sc88DryAlphaEngine>(owner->bank->waves,owner->patches,
        owner->bank->interpolation,sampleRate,block);
    const auto& sourceFingerprints=owner->bank->sourceFingerprints;
    return std::make_unique<PreparedLayer>(std::move(owner),std::move(engine),identity,block,sourceFingerprints);
}
}

// Derived catalog metadata only. Source: lane04 research/profiles CSVs.
// No owner samples, ROM bytes, DLL contents, or decoded payloads are embedded.
// roland-vsc32/vsc32-v32-software-sets.csv SHA256:
// 71edfca241b77246c2fc924f475c7d47e565b6d001ec5d3136858a4c22b1b88b.
// microsoft-gm98/gm98-win98se-patches.csv SHA256:
// 2f5981b7b5ed601792df93e8d83649dc8c089d1449dc7019cd4d1ea8ce456ae1.
// roland-sc88/sc88-map-patches.csv SHA256:
// c526814e40872986656af14bc4096992fa67bd2f99182e30e55deab8ff4bcaf1.
// roland-sc88pro/sc88pro-map-reference.csv SHA256:
// 5f7e88266e67beee5c72df34be364af55a82c06901f91e0a0ce996cc705e3fb5.
// roland-sc8820/sc8820-map-reference.csv SHA256:
// 8be09f02f8339a403743aae1177b9b163fefef393d25dd59699e6b794d377f16.
// roland-sc55/sc55-native-patches.csv SHA256:
// 7082cb239c6ad2285e0487a4658cb83e15ccd526cb30682ad22bbc3d43dc7b20.
// roland-mt32/mt32-old-v107-factory.csv SHA256:
// 79e27709977451fdc78356bd2963b9f72b773f45e5e64ea773f5710379e46250.
namespace qnd { namespace {
const char* const catalogMetadata[5180] = {
    "roland.vsc32.sc88pro.msb000.pc001\tPiano 1\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t0",
    "roland.vsc32.sc88.msb000.pc001\tPiano 1\tVSC 3.2 / SC-88\tPiano\t0\t3\t0",
    "roland.vsc32.sc55.msb000.pc001\tPiano 1\tVSC 3.2 / SC-55\tPiano\t0\t2\t0",
    "roland.vsc32.sc88pro.msb008.pc001\tPiano 1w\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t0",
    "roland.vsc32.sc88.msb008.pc001\tPiano 1w\tVSC 3.2 / SC-88\tPiano\t8\t3\t0",
    "roland.vsc32.sc55.msb008.pc001\tPiano 1w\tVSC 3.2 / SC-55\tPiano\t8\t2\t0",
    "roland.vsc32.sc88pro.msb016.pc001\tPiano 1d\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t0",
    "roland.vsc32.sc88.msb016.pc001\tPiano 1d\tVSC 3.2 / SC-88\tPiano\t16\t3\t0",
    "roland.vsc32.sc55.msb016.pc001\tPiano 1d\tVSC 3.2 / SC-55\tPiano\t16\t2\t0",
    "roland.vsc32.sc88pro.msb024.pc001\tPiano + Str.\tVSC 3.2 / SC-88Pro\tPiano\t24\t4\t0",
    "roland.vsc32.sc88pro.msb000.pc002\tPiano 2\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t1",
    "roland.vsc32.sc88.msb000.pc002\tPiano 2\tVSC 3.2 / SC-88\tPiano\t0\t3\t1",
    "roland.vsc32.sc55.msb000.pc002\tPiano 2\tVSC 3.2 / SC-55\tPiano\t0\t2\t1",
    "roland.vsc32.sc88pro.msb008.pc002\tPiano 2w\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t1",
    "roland.vsc32.sc88.msb008.pc002\tPiano 2w\tVSC 3.2 / SC-88\tPiano\t8\t3\t1",
    "roland.vsc32.sc55.msb008.pc002\tPiano 2w\tVSC 3.2 / SC-55\tPiano\t8\t2\t1",
    "roland.vsc32.sc88pro.msb016.pc002\tDance Piano\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t1",
    "roland.vsc32.sc88pro.msb000.pc003\tPiano 3\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t2",
    "roland.vsc32.sc88.msb000.pc003\tPiano 3\tVSC 3.2 / SC-88\tPiano\t0\t3\t2",
    "roland.vsc32.sc55.msb000.pc003\tPiano 3\tVSC 3.2 / SC-55\tPiano\t0\t2\t2",
    "roland.vsc32.sc88pro.msb001.pc003\tEG+Rhodes 1\tVSC 3.2 / SC-88Pro\tPiano\t1\t4\t2",
    "roland.vsc32.sc88.msb001.pc003\tEG+Rhodes 1\tVSC 3.2 / SC-88\tPiano\t1\t3\t2",
    "roland.vsc32.sc88pro.msb002.pc003\tEG+Rhodes 2\tVSC 3.2 / SC-88Pro\tPiano\t2\t4\t2",
    "roland.vsc32.sc88.msb002.pc003\tEG+Rhodes 2\tVSC 3.2 / SC-88\tPiano\t2\t3\t2",
    "roland.vsc32.sc88pro.msb008.pc003\tPiano 3w\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t2",
    "roland.vsc32.sc88.msb008.pc003\tPiano 3w\tVSC 3.2 / SC-88\tPiano\t8\t3\t2",
    "roland.vsc32.sc55.msb008.pc003\tPiano 3w\tVSC 3.2 / SC-55\tPiano\t8\t2\t2",
    "roland.vsc32.sc88pro.msb000.pc004\tHonky-tonk\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t3",
    "roland.vsc32.sc88.msb000.pc004\tHonky-tonk\tVSC 3.2 / SC-88\tPiano\t0\t3\t3",
    "roland.vsc32.sc55.msb000.pc004\tHonky-tonk\tVSC 3.2 / SC-55\tPiano\t0\t2\t3",
    "roland.vsc32.sc88pro.msb008.pc004\tHonky-tonk w\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t3",
    "roland.vsc32.sc88.msb008.pc004\tHonky-tonk w\tVSC 3.2 / SC-88\tPiano\t8\t3\t3",
    "roland.vsc32.sc55.msb008.pc004\tHonky-tonk w\tVSC 3.2 / SC-55\tPiano\t8\t2\t3",
    "roland.vsc32.sc88pro.msb000.pc005\tE.Piano 1\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t4",
    "roland.vsc32.sc88.msb000.pc005\tE.Piano 1\tVSC 3.2 / SC-88\tPiano\t0\t3\t4",
    "roland.vsc32.sc55.msb000.pc005\tE.Piano 1\tVSC 3.2 / SC-55\tPiano\t0\t2\t4",
    "roland.vsc32.sc88pro.msb008.pc005\tDetuned EP 1\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t4",
    "roland.vsc32.sc88.msb008.pc005\tDetuned EP 1\tVSC 3.2 / SC-88\tPiano\t8\t3\t4",
    "roland.vsc32.sc55.msb008.pc005\tDetuned EP 1\tVSC 3.2 / SC-55\tPiano\t8\t2\t4",
    "roland.vsc32.sc88pro.msb009.pc005\tCho. E.Piano\tVSC 3.2 / SC-88Pro\tPiano\t9\t4\t4",
    "roland.vsc32.sc88pro.msb010.pc005\tSilentRhodes\tVSC 3.2 / SC-88Pro\tPiano\t10\t4\t4",
    "roland.vsc32.sc88pro.msb016.pc005\tE.Piano 1w\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t4",
    "roland.vsc32.sc88.msb016.pc005\tE.Piano 1w\tVSC 3.2 / SC-88\tPiano\t16\t3\t4",
    "roland.vsc32.sc55.msb016.pc005\tE.Piano 1w\tVSC 3.2 / SC-55\tPiano\t16\t2\t4",
    "roland.vsc32.sc88pro.msb017.pc005\tDist E.Piano\tVSC 3.2 / SC-88Pro\tPiano\t17\t4\t4",
    "roland.vsc32.sc88pro.msb024.pc005\t60's E.Piano\tVSC 3.2 / SC-88Pro\tPiano\t24\t4\t4",
    "roland.vsc32.sc88.msb024.pc005\t60's E.Piano\tVSC 3.2 / SC-88\tPiano\t24\t3\t4",
    "roland.vsc32.sc55.msb024.pc005\t60's E.Piano\tVSC 3.2 / SC-55\tPiano\t24\t2\t4",
    "roland.vsc32.sc88pro.msb025.pc005\tHard Rhodes\tVSC 3.2 / SC-88Pro\tPiano\t25\t4\t4",
    "roland.vsc32.sc88.msb025.pc005\tHard Rhodes\tVSC 3.2 / SC-88\tPiano\t25\t3\t4",
    "roland.vsc32.sc88pro.msb026.pc005\tMellowRhodes\tVSC 3.2 / SC-88Pro\tPiano\t26\t4\t4",
    "roland.vsc32.sc88.msb026.pc005\tMellowRhodes\tVSC 3.2 / SC-88\tPiano\t26\t3\t4",
    "roland.vsc32.sc88pro.msb000.pc006\tE.Piano 2\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t5",
    "roland.vsc32.sc88.msb000.pc006\tE.Piano 2\tVSC 3.2 / SC-88\tPiano\t0\t3\t5",
    "roland.vsc32.sc55.msb000.pc006\tE.Piano 2\tVSC 3.2 / SC-55\tPiano\t0\t2\t5",
    "roland.vsc32.sc88pro.msb008.pc006\tDetuned EP 2\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t5",
    "roland.vsc32.sc88.msb008.pc006\tDetuned EP 2\tVSC 3.2 / SC-88\tPiano\t8\t3\t5",
    "roland.vsc32.sc55.msb008.pc006\tDetuned EP 2\tVSC 3.2 / SC-55\tPiano\t8\t2\t5",
    "roland.vsc32.sc88pro.msb016.pc006\tE.Piano 2w\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t5",
    "roland.vsc32.sc88.msb016.pc006\tE.Piano 2w\tVSC 3.2 / SC-88\tPiano\t16\t3\t5",
    "roland.vsc32.sc55.msb016.pc006\tE.Piano 2w\tVSC 3.2 / SC-55\tPiano\t16\t2\t5",
    "roland.vsc32.sc88pro.msb024.pc006\tHard FM EP\tVSC 3.2 / SC-88Pro\tPiano\t24\t4\t5",
    "roland.vsc32.sc88.msb024.pc006\tHard FM EP\tVSC 3.2 / SC-88\tPiano\t24\t3\t5",
    "roland.vsc32.sc88pro.msb000.pc007\tHarpsichord\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t6",
    "roland.vsc32.sc88.msb000.pc007\tHarpsichord\tVSC 3.2 / SC-88\tPiano\t0\t3\t6",
    "roland.vsc32.sc55.msb000.pc007\tHarpsichord\tVSC 3.2 / SC-55\tPiano\t0\t2\t6",
    "roland.vsc32.sc88pro.msb001.pc007\tHarpsichord2\tVSC 3.2 / SC-88Pro\tPiano\t1\t4\t6",
    "roland.vsc32.sc88pro.msb008.pc007\tCoupled Hps.\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t6",
    "roland.vsc32.sc88.msb008.pc007\tCoupled Hps.\tVSC 3.2 / SC-88\tPiano\t8\t3\t6",
    "roland.vsc32.sc55.msb008.pc007\tCoupled Hps.\tVSC 3.2 / SC-55\tPiano\t8\t2\t6",
    "roland.vsc32.sc88pro.msb016.pc007\tHarpsi.w\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t6",
    "roland.vsc32.sc88.msb016.pc007\tHarpsi.w\tVSC 3.2 / SC-88\tPiano\t16\t3\t6",
    "roland.vsc32.sc55.msb016.pc007\tHarpsi.w\tVSC 3.2 / SC-55\tPiano\t16\t2\t6",
    "roland.vsc32.sc88pro.msb024.pc007\tHarpsi.o\tVSC 3.2 / SC-88Pro\tPiano\t24\t4\t6",
    "roland.vsc32.sc88.msb024.pc007\tHarpsi.o\tVSC 3.2 / SC-88\tPiano\t24\t3\t6",
    "roland.vsc32.sc55.msb024.pc007\tHarpsi.o\tVSC 3.2 / SC-55\tPiano\t24\t2\t6",
    "roland.vsc32.sc88pro.msb032.pc007\tSynth Harpsi\tVSC 3.2 / SC-88Pro\tPiano\t32\t4\t6",
    "roland.vsc32.sc88pro.msb000.pc008\tClav.\tVSC 3.2 / SC-88Pro\tPiano\t0\t4\t7",
    "roland.vsc32.sc88.msb000.pc008\tClav.\tVSC 3.2 / SC-88\tPiano\t0\t3\t7",
    "roland.vsc32.sc55.msb000.pc008\tClav.\tVSC 3.2 / SC-55\tPiano\t0\t2\t7",
    "roland.vsc32.sc88pro.msb008.pc008\tComp Clav.\tVSC 3.2 / SC-88Pro\tPiano\t8\t4\t7",
    "roland.vsc32.sc88pro.msb016.pc008\tReso Clav.\tVSC 3.2 / SC-88Pro\tPiano\t16\t4\t7",
    "roland.vsc32.sc88pro.msb024.pc008\tClav.o\tVSC 3.2 / SC-88Pro\tPiano\t24\t4\t7",
    "roland.vsc32.sc88pro.msb032.pc008\tAnalog Clav.\tVSC 3.2 / SC-88Pro\tPiano\t32\t4\t7",
    "roland.vsc32.sc88pro.msb033.pc008\tJP8 Clav. 1\tVSC 3.2 / SC-88Pro\tPiano\t33\t4\t7",
    "roland.vsc32.sc88pro.msb035.pc008\tJP8 Clav. 2\tVSC 3.2 / SC-88Pro\tPiano\t35\t4\t7",
    "roland.vsc32.sc88pro.msb000.pc009\tCelesta\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t8",
    "roland.vsc32.sc88.msb000.pc009\tCelesta\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t8",
    "roland.vsc32.sc55.msb000.pc009\tCelesta\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t8",
    "roland.vsc32.sc88pro.msb001.pc009\tPop Celesta\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t1\t4\t8",
    "roland.vsc32.sc88pro.msb000.pc010\tGlockenspiel\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t9",
    "roland.vsc32.sc88.msb000.pc010\tGlockenspiel\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t9",
    "roland.vsc32.sc55.msb000.pc010\tGlockenspiel\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t9",
    "roland.vsc32.sc88pro.msb000.pc011\tMusic Box\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t10",
    "roland.vsc32.sc88.msb000.pc011\tMusic Box\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t10",
    "roland.vsc32.sc55.msb000.pc011\tMusic Box\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t10",
    "roland.vsc32.sc88pro.msb000.pc012\tVibraphone\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t11",
    "roland.vsc32.sc88.msb000.pc012\tVibraphone\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t11",
    "roland.vsc32.sc55.msb000.pc012\tVibraphone\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t11",
    "roland.vsc32.sc88pro.msb001.pc012\tHard Vibe\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t1\t4\t11",
    "roland.vsc32.sc88.msb001.pc012\tHard Vibe\tVSC 3.2 / SC-88\tChromatic Percussion\t1\t3\t11",
    "roland.vsc32.sc88pro.msb008.pc012\tVib.w\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t8\t4\t11",
    "roland.vsc32.sc88.msb008.pc012\tVib.w\tVSC 3.2 / SC-88\tChromatic Percussion\t8\t3\t11",
    "roland.vsc32.sc55.msb008.pc012\tVib.w\tVSC 3.2 / SC-55\tChromatic Percussion\t8\t2\t11",
    "roland.vsc32.sc88pro.msb009.pc012\tVibraphones\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t9\t4\t11",
    "roland.vsc32.sc88pro.msb000.pc013\tMarimba\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t12",
    "roland.vsc32.sc88.msb000.pc013\tMarimba\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t12",
    "roland.vsc32.sc55.msb000.pc013\tMarimba\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t12",
    "roland.vsc32.sc88pro.msb008.pc013\tMarimba w\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t8\t4\t12",
    "roland.vsc32.sc88.msb008.pc013\tMarimba w\tVSC 3.2 / SC-88\tChromatic Percussion\t8\t3\t12",
    "roland.vsc32.sc55.msb008.pc013\tMarimba w\tVSC 3.2 / SC-55\tChromatic Percussion\t8\t2\t12",
    "roland.vsc32.sc88pro.msb016.pc013\tBarafon\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t16\t4\t12",
    "roland.vsc32.sc88.msb016.pc013\tBarafon\tVSC 3.2 / SC-88\tChromatic Percussion\t16\t3\t12",
    "roland.vsc32.sc88pro.msb017.pc013\tBarafon 2\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t17\t4\t12",
    "roland.vsc32.sc88.msb017.pc013\tBarafon 2\tVSC 3.2 / SC-88\tChromatic Percussion\t17\t3\t12",
    "roland.vsc32.sc88pro.msb024.pc013\tLog Drum\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t24\t4\t12",
    "roland.vsc32.sc88.msb024.pc013\tLog Drum\tVSC 3.2 / SC-88\tChromatic Percussion\t24\t3\t12",
    "roland.vsc32.sc88pro.msb000.pc014\tXylophone\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t13",
    "roland.vsc32.sc88.msb000.pc014\tXylophone\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t13",
    "roland.vsc32.sc55.msb000.pc014\tXylophone\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t13",
    "roland.vsc32.sc88pro.msb000.pc015\tTubular-bell\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t14",
    "roland.vsc32.sc88.msb000.pc015\tTubular-bell\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t14",
    "roland.vsc32.sc55.msb000.pc015\tTubular-bell\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t14",
    "roland.vsc32.sc88pro.msb008.pc015\tChurch Bell\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t8\t4\t14",
    "roland.vsc32.sc88.msb008.pc015\tChurch Bell\tVSC 3.2 / SC-88\tChromatic Percussion\t8\t3\t14",
    "roland.vsc32.sc55.msb008.pc015\tChurch Bell\tVSC 3.2 / SC-55\tChromatic Percussion\t8\t2\t14",
    "roland.vsc32.sc88pro.msb009.pc015\tCarillon\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t9\t4\t14",
    "roland.vsc32.sc88.msb009.pc015\tCarillon\tVSC 3.2 / SC-88\tChromatic Percussion\t9\t3\t14",
    "roland.vsc32.sc55.msb009.pc015\tCarillon\tVSC 3.2 / SC-55\tChromatic Percussion\t9\t2\t14",
    "roland.vsc32.sc88pro.msb000.pc016\tSantur\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t0\t4\t15",
    "roland.vsc32.sc88.msb000.pc016\tSantur\tVSC 3.2 / SC-88\tChromatic Percussion\t0\t3\t15",
    "roland.vsc32.sc55.msb000.pc016\tSantur\tVSC 3.2 / SC-55\tChromatic Percussion\t0\t2\t15",
    "roland.vsc32.sc88pro.msb001.pc016\tSantur 2\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t1\t4\t15",
    "roland.vsc32.sc88.msb001.pc016\tSantur 2\tVSC 3.2 / SC-88\tChromatic Percussion\t1\t3\t15",
    "roland.vsc32.sc88pro.msb008.pc016\tCimbalom\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t8\t4\t15",
    "roland.vsc32.sc88.msb008.pc016\tCimbalom\tVSC 3.2 / SC-88\tChromatic Percussion\t8\t3\t15",
    "roland.vsc32.sc88pro.msb016.pc016\tZither 1\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t16\t4\t15",
    "roland.vsc32.sc88pro.msb017.pc016\tZither 2\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t17\t4\t15",
    "roland.vsc32.sc88pro.msb024.pc016\tDulcimer\tVSC 3.2 / SC-88Pro\tChromatic Percussion\t24\t4\t15",
    "roland.vsc32.sc88pro.msb000.pc017\tOrgan 1\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t16",
    "roland.vsc32.sc88.msb000.pc017\tOrgan 1\tVSC 3.2 / SC-88\tOrgan\t0\t3\t16",
    "roland.vsc32.sc55.msb000.pc017\tOrgan 1\tVSC 3.2 / SC-55\tOrgan\t0\t2\t16",
    "roland.vsc32.sc88pro.msb001.pc017\tOrgan 101\tVSC 3.2 / SC-88Pro\tOrgan\t1\t4\t16",
    "roland.vsc32.sc88.msb001.pc017\tOrgan 101\tVSC 3.2 / SC-88\tOrgan\t1\t3\t16",
    "roland.vsc32.sc88pro.msb008.pc017\tDetuned Or.1\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t16",
    "roland.vsc32.sc88.msb008.pc017\tDetuned Or.1\tVSC 3.2 / SC-88\tOrgan\t8\t3\t16",
    "roland.vsc32.sc55.msb008.pc017\tDetuned Or.1\tVSC 3.2 / SC-55\tOrgan\t8\t2\t16",
    "roland.vsc32.sc88pro.msb009.pc017\tOrgan 109\tVSC 3.2 / SC-88Pro\tOrgan\t9\t4\t16",
    "roland.vsc32.sc88.msb009.pc017\tOrgan 109\tVSC 3.2 / SC-88\tOrgan\t9\t3\t16",
    "roland.vsc32.sc88pro.msb016.pc017\t60's Organ 1\tVSC 3.2 / SC-88Pro\tOrgan\t16\t4\t16",
    "roland.vsc32.sc88.msb016.pc017\t60's Organ 1\tVSC 3.2 / SC-88\tOrgan\t16\t3\t16",
    "roland.vsc32.sc55.msb016.pc017\t60's Organ 1\tVSC 3.2 / SC-55\tOrgan\t16\t2\t16",
    "roland.vsc32.sc88pro.msb017.pc017\t60's Organ 2\tVSC 3.2 / SC-88Pro\tOrgan\t17\t4\t16",
    "roland.vsc32.sc88.msb017.pc017\t60's Organ 2\tVSC 3.2 / SC-88\tOrgan\t17\t3\t16",
    "roland.vsc32.sc88pro.msb018.pc017\t60's Organ 3\tVSC 3.2 / SC-88Pro\tOrgan\t18\t4\t16",
    "roland.vsc32.sc88.msb018.pc017\t60's Organ 3\tVSC 3.2 / SC-88\tOrgan\t18\t3\t16",
    "roland.vsc32.sc88pro.msb019.pc017\tFarf Organ\tVSC 3.2 / SC-88Pro\tOrgan\t19\t4\t16",
    "roland.vsc32.sc88pro.msb024.pc017\tCheese Organ\tVSC 3.2 / SC-88Pro\tOrgan\t24\t4\t16",
    "roland.vsc32.sc88.msb024.pc017\tCheese Organ\tVSC 3.2 / SC-88\tOrgan\t24\t3\t16",
    "roland.vsc32.sc88pro.msb025.pc017\tD-50 Organ\tVSC 3.2 / SC-88Pro\tOrgan\t25\t4\t16",
    "roland.vsc32.sc88pro.msb026.pc017\tJUNO Organ\tVSC 3.2 / SC-88Pro\tOrgan\t26\t4\t16",
    "roland.vsc32.sc88pro.msb027.pc017\tHybrid Organ\tVSC 3.2 / SC-88Pro\tOrgan\t27\t4\t16",
    "roland.vsc32.sc88pro.msb028.pc017\tVS Organ\tVSC 3.2 / SC-88Pro\tOrgan\t28\t4\t16",
    "roland.vsc32.sc88pro.msb029.pc017\tDigi Church\tVSC 3.2 / SC-88Pro\tOrgan\t29\t4\t16",
    "roland.vsc32.sc88pro.msb032.pc017\tOrgan 4\tVSC 3.2 / SC-88Pro\tOrgan\t32\t4\t16",
    "roland.vsc32.sc88.msb032.pc017\tOrgan 4\tVSC 3.2 / SC-88\tOrgan\t32\t3\t16",
    "roland.vsc32.sc55.msb032.pc017\tOrgan 4\tVSC 3.2 / SC-55\tOrgan\t32\t2\t16",
    "roland.vsc32.sc88pro.msb033.pc017\tEven Bar\tVSC 3.2 / SC-88Pro\tOrgan\t33\t4\t16",
    "roland.vsc32.sc88.msb033.pc017\tEven Bar\tVSC 3.2 / SC-88\tOrgan\t33\t3\t16",
    "roland.vsc32.sc88pro.msb040.pc017\tOrgan Bass\tVSC 3.2 / SC-88Pro\tOrgan\t40\t4\t16",
    "roland.vsc32.sc88.msb040.pc017\tOrgan Bass\tVSC 3.2 / SC-88\tOrgan\t40\t3\t16",
    "roland.vsc32.sc88pro.msb048.pc017\t5th Organ\tVSC 3.2 / SC-88Pro\tOrgan\t48\t4\t16",
    "roland.vsc32.sc88pro.msb000.pc018\tOrgan 2\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t17",
    "roland.vsc32.sc88.msb000.pc018\tOrgan 2\tVSC 3.2 / SC-88\tOrgan\t0\t3\t17",
    "roland.vsc32.sc55.msb000.pc018\tOrgan 2\tVSC 3.2 / SC-55\tOrgan\t0\t2\t17",
    "roland.vsc32.sc88pro.msb001.pc018\tOrgan 201\tVSC 3.2 / SC-88Pro\tOrgan\t1\t4\t17",
    "roland.vsc32.sc88.msb001.pc018\tOrgan 201\tVSC 3.2 / SC-88\tOrgan\t1\t3\t17",
    "roland.vsc32.sc88pro.msb002.pc018\tE.Organ 16+2\tVSC 3.2 / SC-88Pro\tOrgan\t2\t4\t17",
    "roland.vsc32.sc88pro.msb008.pc018\tDetuned Or.2\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t17",
    "roland.vsc32.sc88.msb008.pc018\tDetuned Or.2\tVSC 3.2 / SC-88\tOrgan\t8\t3\t17",
    "roland.vsc32.sc55.msb008.pc018\tDetuned Or.2\tVSC 3.2 / SC-55\tOrgan\t8\t2\t17",
    "roland.vsc32.sc88pro.msb009.pc018\tOctave Organ\tVSC 3.2 / SC-88Pro\tOrgan\t9\t4\t17",
    "roland.vsc32.sc88pro.msb032.pc018\tOrgan 5\tVSC 3.2 / SC-88Pro\tOrgan\t32\t4\t17",
    "roland.vsc32.sc88.msb032.pc018\tOrgan 5\tVSC 3.2 / SC-88\tOrgan\t32\t3\t17",
    "roland.vsc32.sc55.msb032.pc018\tOrgan 5\tVSC 3.2 / SC-55\tOrgan\t32\t2\t17",
    "roland.vsc32.sc88pro.msb000.pc019\tOrgan 3\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t18",
    "roland.vsc32.sc88.msb000.pc019\tOrgan 3\tVSC 3.2 / SC-88\tOrgan\t0\t3\t18",
    "roland.vsc32.sc55.msb000.pc019\tOrgan 3\tVSC 3.2 / SC-55\tOrgan\t0\t2\t18",
    "roland.vsc32.sc88pro.msb008.pc019\tRotary Org.\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t18",
    "roland.vsc32.sc88.msb008.pc019\tRotary Org.\tVSC 3.2 / SC-88\tOrgan\t8\t3\t18",
    "roland.vsc32.sc88pro.msb016.pc019\tRotary Org.S\tVSC 3.2 / SC-88Pro\tOrgan\t16\t4\t18",
    "roland.vsc32.sc88.msb016.pc019\tRotary Org.S\tVSC 3.2 / SC-88\tOrgan\t16\t3\t18",
    "roland.vsc32.sc88pro.msb017.pc019\tRock Organ 1\tVSC 3.2 / SC-88Pro\tOrgan\t17\t4\t18",
    "roland.vsc32.sc88pro.msb018.pc019\tRock Organ 2\tVSC 3.2 / SC-88Pro\tOrgan\t18\t4\t18",
    "roland.vsc32.sc88pro.msb024.pc019\tRotary Org.F\tVSC 3.2 / SC-88Pro\tOrgan\t24\t4\t18",
    "roland.vsc32.sc88.msb024.pc019\tRotary Org.F\tVSC 3.2 / SC-88\tOrgan\t24\t3\t18",
    "roland.vsc32.sc88pro.msb000.pc020\tChurch Org.1\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t19",
    "roland.vsc32.sc88.msb000.pc020\tChurch Org.1\tVSC 3.2 / SC-88\tOrgan\t0\t3\t19",
    "roland.vsc32.sc55.msb000.pc020\tChurch Org.1\tVSC 3.2 / SC-55\tOrgan\t0\t2\t19",
    "roland.vsc32.sc88pro.msb008.pc020\tChurch Org.2\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t19",
    "roland.vsc32.sc88.msb008.pc020\tChurch Org.2\tVSC 3.2 / SC-88\tOrgan\t8\t3\t19",
    "roland.vsc32.sc55.msb008.pc020\tChurch Org.2\tVSC 3.2 / SC-55\tOrgan\t8\t2\t19",
    "roland.vsc32.sc88pro.msb016.pc020\tChurch Org.3\tVSC 3.2 / SC-88Pro\tOrgan\t16\t4\t19",
    "roland.vsc32.sc88.msb016.pc020\tChurch Org.3\tVSC 3.2 / SC-88\tOrgan\t16\t3\t19",
    "roland.vsc32.sc55.msb016.pc020\tChurch Org.3\tVSC 3.2 / SC-55\tOrgan\t16\t2\t19",
    "roland.vsc32.sc88pro.msb024.pc020\tOrgan Flute\tVSC 3.2 / SC-88Pro\tOrgan\t24\t4\t19",
    "roland.vsc32.sc88.msb024.pc020\tOrgan Flute\tVSC 3.2 / SC-88\tOrgan\t24\t3\t19",
    "roland.vsc32.sc88pro.msb032.pc020\tTrem.Flute\tVSC 3.2 / SC-88Pro\tOrgan\t32\t4\t19",
    "roland.vsc32.sc88.msb032.pc020\tTrem.Flute\tVSC 3.2 / SC-88\tOrgan\t32\t3\t19",
    "roland.vsc32.sc88pro.msb033.pc020\tTheater Org.\tVSC 3.2 / SC-88Pro\tOrgan\t33\t4\t19",
    "roland.vsc32.sc88pro.msb000.pc021\tReed Organ\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t20",
    "roland.vsc32.sc88.msb000.pc021\tReed Organ\tVSC 3.2 / SC-88\tOrgan\t0\t3\t20",
    "roland.vsc32.sc55.msb000.pc021\tReed Organ\tVSC 3.2 / SC-55\tOrgan\t0\t2\t20",
    "roland.vsc32.sc88pro.msb008.pc021\tWind Organ\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t20",
    "roland.vsc32.sc88pro.msb000.pc022\tAccordion Fr\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t21",
    "roland.vsc32.sc88.msb000.pc022\tAccordion Fr\tVSC 3.2 / SC-88\tOrgan\t0\t3\t21",
    "roland.vsc32.sc55.msb000.pc022\tAccordion Fr\tVSC 3.2 / SC-55\tOrgan\t0\t2\t21",
    "roland.vsc32.sc88pro.msb008.pc022\tAccordion It\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t21",
    "roland.vsc32.sc88.msb008.pc022\tAccordion It\tVSC 3.2 / SC-88\tOrgan\t8\t3\t21",
    "roland.vsc32.sc55.msb008.pc022\tAccordion It\tVSC 3.2 / SC-55\tOrgan\t8\t2\t21",
    "roland.vsc32.sc88pro.msb009.pc022\tDist. Accord\tVSC 3.2 / SC-88Pro\tOrgan\t9\t4\t21",
    "roland.vsc32.sc88pro.msb016.pc022\tCho. Accord\tVSC 3.2 / SC-88Pro\tOrgan\t16\t4\t21",
    "roland.vsc32.sc88pro.msb024.pc022\tHard Accord\tVSC 3.2 / SC-88Pro\tOrgan\t24\t4\t21",
    "roland.vsc32.sc88pro.msb025.pc022\tSoft Accord\tVSC 3.2 / SC-88Pro\tOrgan\t25\t4\t21",
    "roland.vsc32.sc88pro.msb000.pc023\tHarmonica\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t22",
    "roland.vsc32.sc88.msb000.pc023\tHarmonica\tVSC 3.2 / SC-88\tOrgan\t0\t3\t22",
    "roland.vsc32.sc55.msb000.pc023\tHarmonica\tVSC 3.2 / SC-55\tOrgan\t0\t2\t22",
    "roland.vsc32.sc88pro.msb001.pc023\tHarmonica 2\tVSC 3.2 / SC-88Pro\tOrgan\t1\t4\t22",
    "roland.vsc32.sc88.msb001.pc023\tHarmonica 2\tVSC 3.2 / SC-88\tOrgan\t1\t3\t22",
    "roland.vsc32.sc88pro.msb000.pc024\tBandoneon\tVSC 3.2 / SC-88Pro\tOrgan\t0\t4\t23",
    "roland.vsc32.sc88.msb000.pc024\tBandoneon\tVSC 3.2 / SC-88\tOrgan\t0\t3\t23",
    "roland.vsc32.sc55.msb000.pc024\tBandoneon\tVSC 3.2 / SC-55\tOrgan\t0\t2\t23",
    "roland.vsc32.sc88pro.msb008.pc024\tBandoneon 2\tVSC 3.2 / SC-88Pro\tOrgan\t8\t4\t23",
    "roland.vsc32.sc88pro.msb016.pc024\tBandoneon 3\tVSC 3.2 / SC-88Pro\tOrgan\t16\t4\t23",
    "roland.vsc32.sc88pro.msb000.pc025\tNylon-str.Gt\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t24",
    "roland.vsc32.sc88.msb000.pc025\tNylon-str.Gt\tVSC 3.2 / SC-88\tGuitar\t0\t3\t24",
    "roland.vsc32.sc55.msb000.pc025\tNylon-str.Gt\tVSC 3.2 / SC-55\tGuitar\t0\t2\t24",
    "roland.vsc32.sc88pro.msb008.pc025\tUkulele\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t24",
    "roland.vsc32.sc88.msb008.pc025\tUkulele\tVSC 3.2 / SC-88\tGuitar\t8\t3\t24",
    "roland.vsc32.sc55.msb008.pc025\tUkulele\tVSC 3.2 / SC-55\tGuitar\t8\t2\t24",
    "roland.vsc32.sc88pro.msb016.pc025\tNylon Gt.o\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t24",
    "roland.vsc32.sc88.msb016.pc025\tNylon Gt.o\tVSC 3.2 / SC-88\tGuitar\t16\t3\t24",
    "roland.vsc32.sc55.msb016.pc025\tNylon Gt.o\tVSC 3.2 / SC-55\tGuitar\t16\t2\t24",
    "roland.vsc32.sc88pro.msb024.pc025\tVelo Harmnix\tVSC 3.2 / SC-88Pro\tGuitar\t24\t4\t24",
    "roland.vsc32.sc88.msb024.pc025\tVelo Harmnix\tVSC 3.2 / SC-88\tGuitar\t24\t3\t24",
    "roland.vsc32.sc88pro.msb032.pc025\tNylon Gt.2\tVSC 3.2 / SC-88Pro\tGuitar\t32\t4\t24",
    "roland.vsc32.sc88.msb032.pc025\tNylon Gt.2\tVSC 3.2 / SC-88\tGuitar\t32\t3\t24",
    "roland.vsc32.sc55.msb032.pc025\tNylon Gt.2\tVSC 3.2 / SC-55\tGuitar\t32\t2\t24",
    "roland.vsc32.sc88pro.msb040.pc025\tLequint Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t40\t4\t24",
    "roland.vsc32.sc88.msb040.pc025\tLequint Gt.\tVSC 3.2 / SC-88\tGuitar\t40\t3\t24",
    "roland.vsc32.sc88pro.msb000.pc026\tSteel-str.Gt\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t25",
    "roland.vsc32.sc88.msb000.pc026\tSteel-str.Gt\tVSC 3.2 / SC-88\tGuitar\t0\t3\t25",
    "roland.vsc32.sc55.msb000.pc026\tSteel-str.Gt\tVSC 3.2 / SC-55\tGuitar\t0\t2\t25",
    "roland.vsc32.sc88pro.msb008.pc026\t12-str.Gt\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t25",
    "roland.vsc32.sc88.msb008.pc026\t12-str.Gt\tVSC 3.2 / SC-88\tGuitar\t8\t3\t25",
    "roland.vsc32.sc55.msb008.pc026\t12-str.Gt\tVSC 3.2 / SC-55\tGuitar\t8\t2\t25",
    "roland.vsc32.sc88pro.msb009.pc026\tNylon+Steel\tVSC 3.2 / SC-88Pro\tGuitar\t9\t4\t25",
    "roland.vsc32.sc88.msb009.pc026\tNylon+Steel\tVSC 3.2 / SC-88\tGuitar\t9\t3\t25",
    "roland.vsc32.sc88pro.msb016.pc026\tMandolin\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t25",
    "roland.vsc32.sc88.msb016.pc026\tMandolin\tVSC 3.2 / SC-88\tGuitar\t16\t3\t25",
    "roland.vsc32.sc55.msb016.pc026\tMandolin\tVSC 3.2 / SC-55\tGuitar\t16\t2\t25",
    "roland.vsc32.sc88pro.msb017.pc026\tMandolin 2\tVSC 3.2 / SC-88Pro\tGuitar\t17\t4\t25",
    "roland.vsc32.sc88pro.msb018.pc026\tMandolin 3\tVSC 3.2 / SC-88Pro\tGuitar\t18\t4\t25",
    "roland.vsc32.sc88pro.msb032.pc026\tSteel Gt.2\tVSC 3.2 / SC-88Pro\tGuitar\t32\t4\t25",
    "roland.vsc32.sc88.msb032.pc026\tSteel Gt.2\tVSC 3.2 / SC-88\tGuitar\t32\t3\t25",
    "roland.vsc32.sc88pro.msb000.pc027\tJazz Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t26",
    "roland.vsc32.sc88.msb000.pc027\tJazz Gt.\tVSC 3.2 / SC-88\tGuitar\t0\t3\t26",
    "roland.vsc32.sc55.msb000.pc027\tJazz Gt.\tVSC 3.2 / SC-55\tGuitar\t0\t2\t26",
    "roland.vsc32.sc88pro.msb001.pc027\tMellow Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t1\t4\t26",
    "roland.vsc32.sc88.msb001.pc027\tMellow Gt.\tVSC 3.2 / SC-88\tGuitar\t1\t3\t26",
    "roland.vsc32.sc88pro.msb008.pc027\tHawaiian Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t26",
    "roland.vsc32.sc88.msb008.pc027\tHawaiian Gt.\tVSC 3.2 / SC-88\tGuitar\t8\t3\t26",
    "roland.vsc32.sc55.msb008.pc027\tHawaiian Gt.\tVSC 3.2 / SC-55\tGuitar\t8\t2\t26",
    "roland.vsc32.sc88pro.msb000.pc028\tClean Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t27",
    "roland.vsc32.sc88.msb000.pc028\tClean Gt.\tVSC 3.2 / SC-88\tGuitar\t0\t3\t27",
    "roland.vsc32.sc55.msb000.pc028\tClean Gt.\tVSC 3.2 / SC-55\tGuitar\t0\t2\t27",
    "roland.vsc32.sc88pro.msb001.pc028\tClean Half\tVSC 3.2 / SC-88Pro\tGuitar\t1\t4\t27",
    "roland.vsc32.sc88pro.msb002.pc028\tOpen Hard 1\tVSC 3.2 / SC-88Pro\tGuitar\t2\t4\t27",
    "roland.vsc32.sc88pro.msb003.pc028\tOpen Hard 2\tVSC 3.2 / SC-88Pro\tGuitar\t3\t4\t27",
    "roland.vsc32.sc88pro.msb004.pc028\tJC Clean Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t4\t4\t27",
    "roland.vsc32.sc88pro.msb008.pc028\tChorus Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t27",
    "roland.vsc32.sc88.msb008.pc028\tChorus Gt.\tVSC 3.2 / SC-88\tGuitar\t8\t3\t27",
    "roland.vsc32.sc55.msb008.pc028\tChorus Gt.\tVSC 3.2 / SC-55\tGuitar\t8\t2\t27",
    "roland.vsc32.sc88pro.msb009.pc028\tJC Chorus Gt\tVSC 3.2 / SC-88Pro\tGuitar\t9\t4\t27",
    "roland.vsc32.sc88pro.msb016.pc028\tTC FrontPick\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t27",
    "roland.vsc32.sc88pro.msb017.pc028\tTC Rear Pick\tVSC 3.2 / SC-88Pro\tGuitar\t17\t4\t27",
    "roland.vsc32.sc88pro.msb018.pc028\tTC Clean ff\tVSC 3.2 / SC-88Pro\tGuitar\t18\t4\t27",
    "roland.vsc32.sc88pro.msb019.pc028\tTC Clean 2:\tVSC 3.2 / SC-88Pro\tGuitar\t19\t4\t27",
    "roland.vsc32.sc88pro.msb000.pc029\tMuted Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t28",
    "roland.vsc32.sc88.msb000.pc029\tMuted Gt.\tVSC 3.2 / SC-88\tGuitar\t0\t3\t28",
    "roland.vsc32.sc55.msb000.pc029\tMuted Gt.\tVSC 3.2 / SC-55\tGuitar\t0\t2\t28",
    "roland.vsc32.sc88pro.msb001.pc029\tMuted Dis.Gt\tVSC 3.2 / SC-88Pro\tGuitar\t1\t4\t28",
    "roland.vsc32.sc88.msb001.pc029\tMuted Dis.Gt\tVSC 3.2 / SC-88\tGuitar\t1\t3\t28",
    "roland.vsc32.sc88pro.msb002.pc029\tTC Muted Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t2\t4\t28",
    "roland.vsc32.sc88pro.msb008.pc029\tFunk Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t28",
    "roland.vsc32.sc88.msb008.pc029\tFunk Gt.\tVSC 3.2 / SC-88\tGuitar\t8\t3\t28",
    "roland.vsc32.sc55.msb008.pc029\tFunk Gt.\tVSC 3.2 / SC-55\tGuitar\t8\t2\t28",
    "roland.vsc32.sc88pro.msb016.pc029\tFunk Gt.2\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t28",
    "roland.vsc32.sc88.msb016.pc029\tFunk Gt.2\tVSC 3.2 / SC-88\tGuitar\t16\t3\t28",
    "roland.vsc32.sc55.msb016.pc029\tFunk Gt.2\tVSC 3.2 / SC-55\tGuitar\t16\t2\t28",
    "roland.vsc32.sc88pro.msb000.pc030\tOverdrive Gt\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t29",
    "roland.vsc32.sc88.msb000.pc030\tOverdrive Gt\tVSC 3.2 / SC-88\tGuitar\t0\t3\t29",
    "roland.vsc32.sc55.msb000.pc030\tOverdrive Gt\tVSC 3.2 / SC-55\tGuitar\t0\t2\t29",
    "roland.vsc32.sc88pro.msb001.pc030\tOverdrive 2\tVSC 3.2 / SC-88Pro\tGuitar\t1\t4\t29",
    "roland.vsc32.sc88pro.msb002.pc030\tOverdrive 3\tVSC 3.2 / SC-88Pro\tGuitar\t2\t4\t29",
    "roland.vsc32.sc88pro.msb003.pc030\tMore Drive\tVSC 3.2 / SC-88Pro\tGuitar\t3\t4\t29",
    "roland.vsc32.sc88pro.msb008.pc030\tLP OverDrvGt\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t29",
    "roland.vsc32.sc88pro.msb009.pc030\tLP OverDrv:\tVSC 3.2 / SC-88Pro\tGuitar\t9\t4\t29",
    "roland.vsc32.sc88pro.msb000.pc031\tDistortionGt\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t30",
    "roland.vsc32.sc88.msb000.pc031\tDistortionGt\tVSC 3.2 / SC-88\tGuitar\t0\t3\t30",
    "roland.vsc32.sc55.msb000.pc031\tDistortionGt\tVSC 3.2 / SC-55\tGuitar\t0\t2\t30",
    "roland.vsc32.sc88pro.msb001.pc031\tDist.Gt2\tVSC 3.2 / SC-88Pro\tGuitar\t1\t4\t30",
    "roland.vsc32.sc88.msb001.pc031\tDist.Gt2\tVSC 3.2 / SC-88\tGuitar\t1\t3\t30",
    "roland.vsc32.sc88pro.msb002.pc031\tDazed Guitar\tVSC 3.2 / SC-88Pro\tGuitar\t2\t4\t30",
    "roland.vsc32.sc88.msb002.pc031\tDazed Guitar\tVSC 3.2 / SC-88\tGuitar\t2\t3\t30",
    "roland.vsc32.sc88pro.msb003.pc031\tDistortion:\tVSC 3.2 / SC-88Pro\tGuitar\t3\t4\t30",
    "roland.vsc32.sc88pro.msb004.pc031\tDist.Fast :\tVSC 3.2 / SC-88Pro\tGuitar\t4\t4\t30",
    "roland.vsc32.sc88pro.msb008.pc031\tFeedback Gt.\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t30",
    "roland.vsc32.sc88.msb008.pc031\tFeedback Gt.\tVSC 3.2 / SC-88\tGuitar\t8\t3\t30",
    "roland.vsc32.sc55.msb008.pc031\tFeedback Gt.\tVSC 3.2 / SC-55\tGuitar\t8\t2\t30",
    "roland.vsc32.sc88pro.msb009.pc031\tFeedback Gt2\tVSC 3.2 / SC-88Pro\tGuitar\t9\t4\t30",
    "roland.vsc32.sc88.msb009.pc031\tFeedback Gt2\tVSC 3.2 / SC-88\tGuitar\t9\t3\t30",
    "roland.vsc32.sc88pro.msb016.pc031\tPower Guitar\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t30",
    "roland.vsc32.sc88.msb016.pc031\tPower Guitar\tVSC 3.2 / SC-88\tGuitar\t16\t3\t30",
    "roland.vsc32.sc88pro.msb017.pc031\tPower.Gt.2\tVSC 3.2 / SC-88Pro\tGuitar\t17\t4\t30",
    "roland.vsc32.sc88.msb017.pc031\tPower.Gt.2\tVSC 3.2 / SC-88\tGuitar\t17\t3\t30",
    "roland.vsc32.sc88pro.msb018.pc031\t5th Dist.\tVSC 3.2 / SC-88Pro\tGuitar\t18\t4\t30",
    "roland.vsc32.sc88.msb018.pc031\t5th Dist.\tVSC 3.2 / SC-88\tGuitar\t18\t3\t30",
    "roland.vsc32.sc88pro.msb024.pc031\tRock Rhythm\tVSC 3.2 / SC-88Pro\tGuitar\t24\t4\t30",
    "roland.vsc32.sc88.msb024.pc031\tRock Rhythm\tVSC 3.2 / SC-88\tGuitar\t24\t3\t30",
    "roland.vsc32.sc88pro.msb025.pc031\tRock Rhythm2\tVSC 3.2 / SC-88Pro\tGuitar\t25\t4\t30",
    "roland.vsc32.sc88.msb025.pc031\tRock Rhythm2\tVSC 3.2 / SC-88\tGuitar\t25\t3\t30",
    "roland.vsc32.sc88pro.msb000.pc032\tGt.Harmonics\tVSC 3.2 / SC-88Pro\tGuitar\t0\t4\t31",
    "roland.vsc32.sc88.msb000.pc032\tGt.Harmonics\tVSC 3.2 / SC-88\tGuitar\t0\t3\t31",
    "roland.vsc32.sc55.msb000.pc032\tGt.Harmonics\tVSC 3.2 / SC-55\tGuitar\t0\t2\t31",
    "roland.vsc32.sc88pro.msb008.pc032\tGt.Feedback\tVSC 3.2 / SC-88Pro\tGuitar\t8\t4\t31",
    "roland.vsc32.sc88.msb008.pc032\tGt.Feedback\tVSC 3.2 / SC-88\tGuitar\t8\t3\t31",
    "roland.vsc32.sc55.msb008.pc032\tGt.Feedback\tVSC 3.2 / SC-55\tGuitar\t8\t2\t31",
    "roland.vsc32.sc88pro.msb009.pc032\tGt.Feedback2\tVSC 3.2 / SC-88Pro\tGuitar\t9\t4\t31",
    "roland.vsc32.sc88pro.msb016.pc032\tAc.Gt.Harmnx\tVSC 3.2 / SC-88Pro\tGuitar\t16\t4\t31",
    "roland.vsc32.sc88.msb016.pc032\tAc.Gt.Harmnx\tVSC 3.2 / SC-88\tGuitar\t16\t3\t31",
    "roland.vsc32.sc88pro.msb024.pc032\tE.Bass Harm.\tVSC 3.2 / SC-88Pro\tGuitar\t24\t4\t31",
    "roland.vsc32.sc88pro.msb000.pc033\tAcoustic Bs.\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t32",
    "roland.vsc32.sc88.msb000.pc033\tAcoustic Bs.\tVSC 3.2 / SC-88\tBass\t0\t3\t32",
    "roland.vsc32.sc55.msb000.pc033\tAcoustic Bs.\tVSC 3.2 / SC-55\tBass\t0\t2\t32",
    "roland.vsc32.sc88pro.msb001.pc033\tRockabilly\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t32",
    "roland.vsc32.sc88pro.msb008.pc033\tWild A.Bass\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t32",
    "roland.vsc32.sc88pro.msb016.pc033\tBass + OHH\tVSC 3.2 / SC-88Pro\tBass\t16\t4\t32",
    "roland.vsc32.sc88pro.msb000.pc034\tFingered Bs.\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t33",
    "roland.vsc32.sc88.msb000.pc034\tFingered Bs.\tVSC 3.2 / SC-88\tBass\t0\t3\t33",
    "roland.vsc32.sc55.msb000.pc034\tFingered Bs.\tVSC 3.2 / SC-55\tBass\t0\t2\t33",
    "roland.vsc32.sc88pro.msb001.pc034\tFingered Bs2\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t33",
    "roland.vsc32.sc88.msb001.pc034\tFingered Bs2\tVSC 3.2 / SC-88\tBass\t1\t3\t33",
    "roland.vsc32.sc88pro.msb002.pc034\tJazz Bass\tVSC 3.2 / SC-88Pro\tBass\t2\t4\t33",
    "roland.vsc32.sc88.msb002.pc034\tJazz Bass\tVSC 3.2 / SC-88\tBass\t2\t3\t33",
    "roland.vsc32.sc88pro.msb003.pc034\tJazz Bass 2\tVSC 3.2 / SC-88Pro\tBass\t3\t4\t33",
    "roland.vsc32.sc88pro.msb004.pc034\tRock Bass\tVSC 3.2 / SC-88Pro\tBass\t4\t4\t33",
    "roland.vsc32.sc88pro.msb008.pc034\tChorusJazzBs\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t33",
    "roland.vsc32.sc88pro.msb016.pc034\tF.Bass/Harm.\tVSC 3.2 / SC-88Pro\tBass\t16\t4\t33",
    "roland.vsc32.sc88pro.msb000.pc035\tPicked Bass\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t34",
    "roland.vsc32.sc88.msb000.pc035\tPicked Bass\tVSC 3.2 / SC-88\tBass\t0\t3\t34",
    "roland.vsc32.sc55.msb000.pc035\tPicked Bass\tVSC 3.2 / SC-55\tBass\t0\t2\t34",
    "roland.vsc32.sc88pro.msb001.pc035\tPicked Bass2\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t34",
    "roland.vsc32.sc88pro.msb002.pc035\tPicked Bass3\tVSC 3.2 / SC-88Pro\tBass\t2\t4\t34",
    "roland.vsc32.sc88pro.msb003.pc035\tPicked Bass4\tVSC 3.2 / SC-88Pro\tBass\t3\t4\t34",
    "roland.vsc32.sc88pro.msb008.pc035\tMute PickBs.\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t34",
    "roland.vsc32.sc88.msb008.pc035\tMute PickBs.\tVSC 3.2 / SC-88\tBass\t8\t3\t34",
    "roland.vsc32.sc88pro.msb016.pc035\tP.Bass/Harm.\tVSC 3.2 / SC-88Pro\tBass\t16\t4\t34",
    "roland.vsc32.sc88pro.msb000.pc036\tFretless Bs.\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t35",
    "roland.vsc32.sc88.msb000.pc036\tFretless Bs.\tVSC 3.2 / SC-88\tBass\t0\t3\t35",
    "roland.vsc32.sc55.msb000.pc036\tFretless Bs.\tVSC 3.2 / SC-55\tBass\t0\t2\t35",
    "roland.vsc32.sc88pro.msb001.pc036\tFretless Bs2\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t35",
    "roland.vsc32.sc88.msb001.pc036\tFretless Bs2\tVSC 3.2 / SC-88\tBass\t1\t3\t35",
    "roland.vsc32.sc88pro.msb002.pc036\tFretless Bs3\tVSC 3.2 / SC-88Pro\tBass\t2\t4\t35",
    "roland.vsc32.sc88.msb002.pc036\tFretless Bs3\tVSC 3.2 / SC-88\tBass\t2\t3\t35",
    "roland.vsc32.sc88pro.msb003.pc036\tFretless Bs4\tVSC 3.2 / SC-88Pro\tBass\t3\t4\t35",
    "roland.vsc32.sc88.msb003.pc036\tFretless Bs4\tVSC 3.2 / SC-88\tBass\t3\t3\t35",
    "roland.vsc32.sc88pro.msb004.pc036\tSyn Fretless\tVSC 3.2 / SC-88Pro\tBass\t4\t4\t35",
    "roland.vsc32.sc88.msb004.pc036\tSyn Fretless\tVSC 3.2 / SC-88\tBass\t4\t3\t35",
    "roland.vsc32.sc88pro.msb005.pc036\tMr.Smooth\tVSC 3.2 / SC-88Pro\tBass\t5\t4\t35",
    "roland.vsc32.sc88.msb005.pc036\tMr.Smooth\tVSC 3.2 / SC-88\tBass\t5\t3\t35",
    "roland.vsc32.sc88pro.msb008.pc036\tWood+FlessBs\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t35",
    "roland.vsc32.sc88pro.msb000.pc037\tSlap Bass 1\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t36",
    "roland.vsc32.sc88.msb000.pc037\tSlap Bass 1\tVSC 3.2 / SC-88\tBass\t0\t3\t36",
    "roland.vsc32.sc55.msb000.pc037\tSlap Bass 1\tVSC 3.2 / SC-55\tBass\t0\t2\t36",
    "roland.vsc32.sc88pro.msb001.pc037\tSlap Pop\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t36",
    "roland.vsc32.sc88pro.msb008.pc037\tReso Slap\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t36",
    "roland.vsc32.sc88.msb008.pc037\tReso Slap\tVSC 3.2 / SC-88\tBass\t8\t3\t36",
    "roland.vsc32.sc88pro.msb009.pc037\tUnison Slap\tVSC 3.2 / SC-88Pro\tBass\t9\t4\t36",
    "roland.vsc32.sc88pro.msb000.pc038\tSlap Bass 2\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t37",
    "roland.vsc32.sc88.msb000.pc038\tSlap Bass 2\tVSC 3.2 / SC-88\tBass\t0\t3\t37",
    "roland.vsc32.sc55.msb000.pc038\tSlap Bass 2\tVSC 3.2 / SC-55\tBass\t0\t2\t37",
    "roland.vsc32.sc88pro.msb008.pc038\tFM Slap\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t37",
    "roland.vsc32.sc88pro.msb000.pc039\tSynth Bass 1\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t38",
    "roland.vsc32.sc88.msb000.pc039\tSynth Bass 1\tVSC 3.2 / SC-88\tBass\t0\t3\t38",
    "roland.vsc32.sc55.msb000.pc039\tSynth Bass 1\tVSC 3.2 / SC-55\tBass\t0\t2\t38",
    "roland.vsc32.sc88pro.msb001.pc039\tSynth Bass101\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t38",
    "roland.vsc32.sc88.msb001.pc039\tSynth Bass101\tVSC 3.2 / SC-88\tBass\t1\t3\t38",
    "roland.vsc32.sc55.msb001.pc039\tSynth Bass101\tVSC 3.2 / SC-55\tBass\t1\t2\t38",
    "roland.vsc32.sc88pro.msb002.pc039\tCS Bass\tVSC 3.2 / SC-88Pro\tBass\t2\t4\t38",
    "roland.vsc32.sc88pro.msb003.pc039\tJP-4 Bass\tVSC 3.2 / SC-88Pro\tBass\t3\t4\t38",
    "roland.vsc32.sc88pro.msb004.pc039\tJP-8 Bass\tVSC 3.2 / SC-88Pro\tBass\t4\t4\t38",
    "roland.vsc32.sc88pro.msb005.pc039\tP5 Bass\tVSC 3.2 / SC-88Pro\tBass\t5\t4\t38",
    "roland.vsc32.sc88pro.msb006.pc039\tJPMG Bass\tVSC 3.2 / SC-88Pro\tBass\t6\t4\t38",
    "roland.vsc32.sc88pro.msb008.pc039\tSynth Bass 3\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t38",
    "roland.vsc32.sc88.msb008.pc039\tSynth Bass 3\tVSC 3.2 / SC-88\tBass\t8\t3\t38",
    "roland.vsc32.sc55.msb008.pc039\tSynth Bass 3\tVSC 3.2 / SC-55\tBass\t8\t2\t38",
    "roland.vsc32.sc88pro.msb009.pc039\tTB303 Bass\tVSC 3.2 / SC-88Pro\tBass\t9\t4\t38",
    "roland.vsc32.sc88.msb009.pc039\tTB303 Bass\tVSC 3.2 / SC-88\tBass\t9\t3\t38",
    "roland.vsc32.sc88pro.msb010.pc039\tTekno Bass\tVSC 3.2 / SC-88Pro\tBass\t10\t4\t38",
    "roland.vsc32.sc88.msb010.pc039\tTekno Bass\tVSC 3.2 / SC-88\tBass\t10\t3\t38",
    "roland.vsc32.sc88pro.msb011.pc039\tTB303 Bass 2\tVSC 3.2 / SC-88Pro\tBass\t11\t4\t38",
    "roland.vsc32.sc88pro.msb012.pc039\tKicked TB303\tVSC 3.2 / SC-88Pro\tBass\t12\t4\t38",
    "roland.vsc32.sc88pro.msb013.pc039\tTB303 Saw Bs\tVSC 3.2 / SC-88Pro\tBass\t13\t4\t38",
    "roland.vsc32.sc88pro.msb014.pc039\tRubber303 Bs\tVSC 3.2 / SC-88Pro\tBass\t14\t4\t38",
    "roland.vsc32.sc88pro.msb015.pc039\tReso 303 Bs\tVSC 3.2 / SC-88Pro\tBass\t15\t4\t38",
    "roland.vsc32.sc88pro.msb016.pc039\tReso SH Bass\tVSC 3.2 / SC-88Pro\tBass\t16\t4\t38",
    "roland.vsc32.sc88.msb016.pc039\tReso SH Bass\tVSC 3.2 / SC-88\tBass\t16\t3\t38",
    "roland.vsc32.sc88pro.msb017.pc039\tTB303 Sqr Bs\tVSC 3.2 / SC-88Pro\tBass\t17\t4\t38",
    "roland.vsc32.sc88pro.msb018.pc039\tTB303 DistBs\tVSC 3.2 / SC-88Pro\tBass\t18\t4\t38",
    "roland.vsc32.sc88pro.msb024.pc039\tArpeggio Bs\tVSC 3.2 / SC-88Pro\tBass\t24\t4\t38",
    "roland.vsc32.sc88pro.msb000.pc040\tSynth Bass 2\tVSC 3.2 / SC-88Pro\tBass\t0\t4\t39",
    "roland.vsc32.sc88.msb000.pc040\tSynth Bass 2\tVSC 3.2 / SC-88\tBass\t0\t3\t39",
    "roland.vsc32.sc55.msb000.pc040\tSynth Bass 2\tVSC 3.2 / SC-55\tBass\t0\t2\t39",
    "roland.vsc32.sc88pro.msb001.pc040\tSynthBass201\tVSC 3.2 / SC-88Pro\tBass\t1\t4\t39",
    "roland.vsc32.sc88.msb001.pc040\tSynthBass201\tVSC 3.2 / SC-88\tBass\t1\t3\t39",
    "roland.vsc32.sc88pro.msb002.pc040\tModular Bass\tVSC 3.2 / SC-88Pro\tBass\t2\t4\t39",
    "roland.vsc32.sc88.msb002.pc040\tModular Bass\tVSC 3.2 / SC-88\tBass\t2\t3\t39",
    "roland.vsc32.sc88pro.msb003.pc040\tSeq Bass\tVSC 3.2 / SC-88Pro\tBass\t3\t4\t39",
    "roland.vsc32.sc88.msb003.pc040\tSeq Bass\tVSC 3.2 / SC-88\tBass\t3\t3\t39",
    "roland.vsc32.sc88pro.msb004.pc040\tMG Bass\tVSC 3.2 / SC-88Pro\tBass\t4\t4\t39",
    "roland.vsc32.sc88pro.msb005.pc040\tMg Oct Bass1\tVSC 3.2 / SC-88Pro\tBass\t5\t4\t39",
    "roland.vsc32.sc88pro.msb006.pc040\tMG Oct Bass2\tVSC 3.2 / SC-88Pro\tBass\t6\t4\t39",
    "roland.vsc32.sc88pro.msb007.pc040\tMG Blip Bs:\tVSC 3.2 / SC-88Pro\tBass\t7\t4\t39",
    "roland.vsc32.sc88pro.msb008.pc040\tSynth Bass 4\tVSC 3.2 / SC-88Pro\tBass\t8\t4\t39",
    "roland.vsc32.sc88.msb008.pc040\tSynth Bass 4\tVSC 3.2 / SC-88\tBass\t8\t3\t39",
    "roland.vsc32.sc55.msb008.pc040\tSynth Bass 4\tVSC 3.2 / SC-55\tBass\t8\t2\t39",
    "roland.vsc32.sc88pro.msb009.pc040\tX Wire Bass\tVSC 3.2 / SC-88Pro\tBass\t9\t4\t39",
    "roland.vsc32.sc88.msb009.pc040\tX Wire Bass\tVSC 3.2 / SC-88\tBass\t9\t3\t39",
    "roland.vsc32.sc88pro.msb010.pc040\tX Wire Bass\tVSC 3.2 / SC-88Pro\tBass\t10\t4\t39",
    "roland.vsc32.sc88pro.msb011.pc040\tWireStr Bass\tVSC 3.2 / SC-88Pro\tBass\t11\t4\t39",
    "roland.vsc32.sc88pro.msb012.pc040\tBlip Bass :\tVSC 3.2 / SC-88Pro\tBass\t12\t4\t39",
    "roland.vsc32.sc88pro.msb013.pc040\tRubberBass 1\tVSC 3.2 / SC-88Pro\tBass\t13\t4\t39",
    "roland.vsc32.sc88pro.msb016.pc040\tRubber Bass\tVSC 3.2 / SC-88Pro\tBass\t16\t4\t39",
    "roland.vsc32.sc88.msb016.pc040\tRubber Bass\tVSC 3.2 / SC-88\tBass\t16\t3\t39",
    "roland.vsc32.sc55.msb016.pc040\tRubber Bass\tVSC 3.2 / SC-55\tBass\t16\t2\t39",
    "roland.vsc32.sc88pro.msb017.pc040\tSH101 Base 1\tVSC 3.2 / SC-88Pro\tBass\t17\t4\t39",
    "roland.vsc32.sc88.msb017.pc040\tSH101 Base 1\tVSC 3.2 / SC-88\tBass\t17\t3\t39",
    "roland.vsc32.sc88pro.msb018.pc040\tSH101 Bass 2\tVSC 3.2 / SC-88Pro\tBass\t18\t4\t39",
    "roland.vsc32.sc88.msb018.pc040\tSH101 Bass 2\tVSC 3.2 / SC-88\tBass\t18\t3\t39",
    "roland.vsc32.sc88pro.msb019.pc040\tSmooth Bass\tVSC 3.2 / SC-88Pro\tBass\t19\t4\t39",
    "roland.vsc32.sc88.msb019.pc040\tSmooth Bass\tVSC 3.2 / SC-88\tBass\t19\t3\t39",
    "roland.vsc32.sc88pro.msb020.pc040\tSH101 Bass 3\tVSC 3.2 / SC-88Pro\tBass\t20\t4\t39",
    "roland.vsc32.sc88pro.msb021.pc040\tSpike Bass\tVSC 3.2 / SC-88Pro\tBass\t21\t4\t39",
    "roland.vsc32.sc88pro.msb022.pc040\tHouse Bass:\tVSC 3.2 / SC-88Pro\tBass\t22\t4\t39",
    "roland.vsc32.sc88pro.msb023.pc040\tKG Bass\tVSC 3.2 / SC-88Pro\tBass\t23\t4\t39",
    "roland.vsc32.sc88pro.msb024.pc040\tSync Bass\tVSC 3.2 / SC-88Pro\tBass\t24\t4\t39",
    "roland.vsc32.sc88pro.msb025.pc040\tMG 5th Bass\tVSC 3.2 / SC-88Pro\tBass\t25\t4\t39",
    "roland.vsc32.sc88pro.msb026.pc040\tRND Bass\tVSC 3.2 / SC-88Pro\tBass\t26\t4\t39",
    "roland.vsc32.sc88pro.msb027.pc040\tWowMG Bass\tVSC 3.2 / SC-88Pro\tBass\t27\t4\t39",
    "roland.vsc32.sc88pro.msb028.pc040\tBubble Bass\tVSC 3.2 / SC-88Pro\tBass\t28\t4\t39",
    "roland.vsc32.sc88pro.msb000.pc041\tViolin\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t40",
    "roland.vsc32.sc88.msb000.pc041\tViolin\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t40",
    "roland.vsc32.sc55.msb000.pc041\tViolin\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t40",
    "roland.vsc32.sc88pro.msb001.pc041\tViolin Atk:\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t1\t4\t40",
    "roland.vsc32.sc88pro.msb008.pc041\tSlow Violine\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t8\t4\t40",
    "roland.vsc32.sc88.msb008.pc041\tSlow Violine\tVSC 3.2 / SC-88\tStrings / Orchestra\t8\t3\t40",
    "roland.vsc32.sc55.msb008.pc041\tSlow Violine\tVSC 3.2 / SC-55\tStrings / Orchestra\t8\t2\t40",
    "roland.vsc32.sc88pro.msb000.pc042\tViola\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t41",
    "roland.vsc32.sc88.msb000.pc042\tViola\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t41",
    "roland.vsc32.sc55.msb000.pc042\tViola\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t41",
    "roland.vsc32.sc88pro.msb001.pc042\tViola Atk.:\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t1\t4\t41",
    "roland.vsc32.sc88pro.msb000.pc043\tCello\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t42",
    "roland.vsc32.sc88.msb000.pc043\tCello\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t42",
    "roland.vsc32.sc55.msb000.pc043\tCello\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t42",
    "roland.vsc32.sc88pro.msb001.pc043\tCello Atk.:\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t1\t4\t42",
    "roland.vsc32.sc88pro.msb000.pc044\tContrabass\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t43",
    "roland.vsc32.sc88.msb000.pc044\tContrabass\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t43",
    "roland.vsc32.sc55.msb000.pc044\tContrabass\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t43",
    "roland.vsc32.sc88pro.msb000.pc045\tTremolo Str\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t44",
    "roland.vsc32.sc88.msb000.pc045\tTremolo Str\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t44",
    "roland.vsc32.sc55.msb000.pc045\tTremolo Str\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t44",
    "roland.vsc32.sc88pro.msb008.pc045\tSlow Tremolo\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t8\t4\t44",
    "roland.vsc32.sc88.msb008.pc045\tSlow Tremolo\tVSC 3.2 / SC-88\tStrings / Orchestra\t8\t3\t44",
    "roland.vsc32.sc88pro.msb009.pc045\tSuspense Str\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t9\t4\t44",
    "roland.vsc32.sc88.msb009.pc045\tSuspense Str\tVSC 3.2 / SC-88\tStrings / Orchestra\t9\t3\t44",
    "roland.vsc32.sc88pro.msb000.pc046\tPizzicatoStr\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t45",
    "roland.vsc32.sc88.msb000.pc046\tPizzicatoStr\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t45",
    "roland.vsc32.sc55.msb000.pc046\tPizzicatoStr\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t45",
    "roland.vsc32.sc88pro.msb001.pc046\tVcs&Cbs Pizz\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t1\t4\t45",
    "roland.vsc32.sc88pro.msb002.pc046\tChamber Pizz\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t2\t4\t45",
    "roland.vsc32.sc88pro.msb003.pc046\tSt.Pizzicato\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t3\t4\t45",
    "roland.vsc32.sc88pro.msb008.pc046\tSolo Pizz.\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t8\t4\t45",
    "roland.vsc32.sc88pro.msb016.pc046\tSolo Spic.\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t16\t4\t45",
    "roland.vsc32.sc88pro.msb000.pc047\tHarp\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t46",
    "roland.vsc32.sc88.msb000.pc047\tHarp\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t46",
    "roland.vsc32.sc55.msb000.pc047\tHarp\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t46",
    "roland.vsc32.sc88pro.msb016.pc047\tSynth Harp\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t16\t4\t46",
    "roland.vsc32.sc88pro.msb000.pc048\tTimpani\tVSC 3.2 / SC-88Pro\tStrings / Orchestra\t0\t4\t47",
    "roland.vsc32.sc88.msb000.pc048\tTimpani\tVSC 3.2 / SC-88\tStrings / Orchestra\t0\t3\t47",
    "roland.vsc32.sc55.msb000.pc048\tTimpani\tVSC 3.2 / SC-55\tStrings / Orchestra\t0\t2\t47",
    "roland.vsc32.sc88pro.msb000.pc049\tStrings\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t48",
    "roland.vsc32.sc88.msb000.pc049\tStrings\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t48",
    "roland.vsc32.sc55.msb000.pc049\tStrings\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t48",
    "roland.vsc32.sc88pro.msb001.pc049\tStrings 2\tVSC 3.2 / SC-88Pro\tEnsemble\t1\t4\t48",
    "roland.vsc32.sc88.msb001.pc049\tStrings 2\tVSC 3.2 / SC-88\tEnsemble\t1\t3\t48",
    "roland.vsc32.sc88pro.msb002.pc049\tChamberStr:\tVSC 3.2 / SC-88Pro\tEnsemble\t2\t4\t48",
    "roland.vsc32.sc88pro.msb003.pc049\tCello sect.\tVSC 3.2 / SC-88Pro\tEnsemble\t3\t4\t48",
    "roland.vsc32.sc88pro.msb008.pc049\tOrchestra\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t48",
    "roland.vsc32.sc88.msb008.pc049\tOrchestra\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t48",
    "roland.vsc32.sc55.msb008.pc049\tOrchestra\tVSC 3.2 / SC-55\tEnsemble\t8\t2\t48",
    "roland.vsc32.sc88pro.msb009.pc049\tOrchestra 2\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t48",
    "roland.vsc32.sc88.msb009.pc049\tOrchestra 2\tVSC 3.2 / SC-88\tEnsemble\t9\t3\t48",
    "roland.vsc32.sc88pro.msb010.pc049\tTremolo Orch\tVSC 3.2 / SC-88Pro\tEnsemble\t10\t4\t48",
    "roland.vsc32.sc88.msb010.pc049\tTremolo Orch\tVSC 3.2 / SC-88\tEnsemble\t10\t3\t48",
    "roland.vsc32.sc88pro.msb011.pc049\tChoir Str.\tVSC 3.2 / SC-88Pro\tEnsemble\t11\t4\t48",
    "roland.vsc32.sc88.msb011.pc049\tChoir Str.\tVSC 3.2 / SC-88\tEnsemble\t11\t3\t48",
    "roland.vsc32.sc88pro.msb012.pc049\tStrings+Horn\tVSC 3.2 / SC-88Pro\tEnsemble\t12\t4\t48",
    "roland.vsc32.sc88pro.msb016.pc049\tSt.Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t16\t4\t48",
    "roland.vsc32.sc88.msb016.pc049\tSt.Strings\tVSC 3.2 / SC-88\tEnsemble\t16\t3\t48",
    "roland.vsc32.sc88pro.msb024.pc049\tVelo Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t24\t4\t48",
    "roland.vsc32.sc88.msb024.pc049\tVelo Strings\tVSC 3.2 / SC-88\tEnsemble\t24\t3\t48",
    "roland.vsc32.sc88pro.msb032.pc049\tOct Strings1\tVSC 3.2 / SC-88Pro\tEnsemble\t32\t4\t48",
    "roland.vsc32.sc88pro.msb033.pc049\tOct Strings2\tVSC 3.2 / SC-88Pro\tEnsemble\t33\t4\t48",
    "roland.vsc32.sc88pro.msb000.pc050\tSlow Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t49",
    "roland.vsc32.sc88.msb000.pc050\tSlow Strings\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t49",
    "roland.vsc32.sc55.msb000.pc050\tSlow Strings\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t49",
    "roland.vsc32.sc88pro.msb001.pc050\tSlowStrings2\tVSC 3.2 / SC-88Pro\tEnsemble\t1\t4\t49",
    "roland.vsc32.sc88.msb001.pc050\tSlowStrings2\tVSC 3.2 / SC-88\tEnsemble\t1\t3\t49",
    "roland.vsc32.sc88pro.msb008.pc050\tLegato Str.\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t49",
    "roland.vsc32.sc88.msb008.pc050\tLegato Str.\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t49",
    "roland.vsc32.sc88pro.msb009.pc050\tWarm Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t49",
    "roland.vsc32.sc88.msb009.pc050\tWarm Strings\tVSC 3.2 / SC-88\tEnsemble\t9\t3\t49",
    "roland.vsc32.sc88pro.msb010.pc050\tSt.Slow Str.\tVSC 3.2 / SC-88Pro\tEnsemble\t10\t4\t49",
    "roland.vsc32.sc88.msb010.pc050\tSt.Slow Str.\tVSC 3.2 / SC-88\tEnsemble\t10\t3\t49",
    "roland.vsc32.sc88pro.msb000.pc051\tSyn.Strings1\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t50",
    "roland.vsc32.sc88.msb000.pc051\tSyn.Strings1\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t50",
    "roland.vsc32.sc55.msb000.pc051\tSyn.Strings1\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t50",
    "roland.vsc32.sc88pro.msb001.pc051\tOB Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t1\t4\t50",
    "roland.vsc32.sc88.msb001.pc051\tOB Strings\tVSC 3.2 / SC-88\tEnsemble\t1\t3\t50",
    "roland.vsc32.sc88pro.msb002.pc051\tStackStrings\tVSC 3.2 / SC-88Pro\tEnsemble\t2\t4\t50",
    "roland.vsc32.sc88pro.msb003.pc051\tJP Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t3\t4\t50",
    "roland.vsc32.sc88pro.msb008.pc051\tSyn.Strings3\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t50",
    "roland.vsc32.sc88.msb008.pc051\tSyn.Strings3\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t50",
    "roland.vsc32.sc55.msb008.pc051\tSyn.Strings3\tVSC 3.2 / SC-55\tEnsemble\t8\t2\t50",
    "roland.vsc32.sc88pro.msb009.pc051\tSyn.Strings4\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t50",
    "roland.vsc32.sc88pro.msb016.pc051\tHigh Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t16\t4\t50",
    "roland.vsc32.sc88pro.msb017.pc051\tHybrid Str.\tVSC 3.2 / SC-88Pro\tEnsemble\t17\t4\t50",
    "roland.vsc32.sc88pro.msb024.pc051\tTron Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t24\t4\t50",
    "roland.vsc32.sc88pro.msb025.pc051\tNoiz Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t25\t4\t50",
    "roland.vsc32.sc88pro.msb000.pc052\tSyn.Strings2\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t51",
    "roland.vsc32.sc88.msb000.pc052\tSyn.Strings2\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t51",
    "roland.vsc32.sc55.msb000.pc052\tSyn.Strings2\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t51",
    "roland.vsc32.sc88pro.msb001.pc052\tSyn.Strings5\tVSC 3.2 / SC-88Pro\tEnsemble\t1\t4\t51",
    "roland.vsc32.sc88pro.msb002.pc052\tJUNO Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t2\t4\t51",
    "roland.vsc32.sc88pro.msb008.pc052\tAir Strings\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t51",
    "roland.vsc32.sc88pro.msb000.pc053\tChoir Aahs\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t52",
    "roland.vsc32.sc88.msb000.pc053\tChoir Aahs\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t52",
    "roland.vsc32.sc55.msb000.pc053\tChoir Aahs\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t52",
    "roland.vsc32.sc88pro.msb008.pc053\tSt.Choir\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t52",
    "roland.vsc32.sc88.msb008.pc053\tSt.Choir\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t52",
    "roland.vsc32.sc88pro.msb009.pc053\tMello Choir\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t52",
    "roland.vsc32.sc88.msb009.pc053\tMello Choir\tVSC 3.2 / SC-88\tEnsemble\t9\t3\t52",
    "roland.vsc32.sc88pro.msb010.pc053\tChurch Choir\tVSC 3.2 / SC-88Pro\tEnsemble\t10\t4\t52",
    "roland.vsc32.sc88pro.msb016.pc053\tChoir Hahs\tVSC 3.2 / SC-88Pro\tEnsemble\t16\t4\t52",
    "roland.vsc32.sc88pro.msb024.pc053\tChorus Lahs\tVSC 3.2 / SC-88Pro\tEnsemble\t24\t4\t52",
    "roland.vsc32.sc88pro.msb032.pc053\tChoir Aahs 2\tVSC 3.2 / SC-88Pro\tEnsemble\t32\t4\t52",
    "roland.vsc32.sc55.msb032.pc053\tChoir Aahs 2\tVSC 3.2 / SC-55\tEnsemble\t32\t2\t52",
    "roland.vsc32.sc88pro.msb033.pc053\tMale Aah+Str\tVSC 3.2 / SC-88Pro\tEnsemble\t33\t4\t52",
    "roland.vsc32.sc88pro.msb000.pc054\tVoice Oohs\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t53",
    "roland.vsc32.sc88.msb000.pc054\tVoice Oohs\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t53",
    "roland.vsc32.sc55.msb000.pc054\tVoice Oohs\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t53",
    "roland.vsc32.sc88pro.msb008.pc054\tVoice Dahs\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t53",
    "roland.vsc32.sc88pro.msb000.pc055\tSynVox\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t54",
    "roland.vsc32.sc88.msb000.pc055\tSynVox\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t54",
    "roland.vsc32.sc55.msb000.pc055\tSynVox\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t54",
    "roland.vsc32.sc88pro.msb008.pc055\tSyn.Voice\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t54",
    "roland.vsc32.sc88.msb008.pc055\tSyn.Voice\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t54",
    "roland.vsc32.sc88pro.msb009.pc055\tSilent Night\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t54",
    "roland.vsc32.sc88pro.msb016.pc055\tVP330 Choir\tVSC 3.2 / SC-88Pro\tEnsemble\t16\t4\t54",
    "roland.vsc32.sc88pro.msb017.pc055\tVinyl Choir\tVSC 3.2 / SC-88Pro\tEnsemble\t17\t4\t54",
    "roland.vsc32.sc88pro.msb000.pc056\tOrchestraHit\tVSC 3.2 / SC-88Pro\tEnsemble\t0\t4\t55",
    "roland.vsc32.sc88.msb000.pc056\tOrchestraHit\tVSC 3.2 / SC-88\tEnsemble\t0\t3\t55",
    "roland.vsc32.sc55.msb000.pc056\tOrchestraHit\tVSC 3.2 / SC-55\tEnsemble\t0\t2\t55",
    "roland.vsc32.sc88pro.msb008.pc056\tImpact Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t8\t4\t55",
    "roland.vsc32.sc88.msb008.pc056\tImpact Hit\tVSC 3.2 / SC-88\tEnsemble\t8\t3\t55",
    "roland.vsc32.sc88pro.msb009.pc056\tPhilly Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t9\t4\t55",
    "roland.vsc32.sc88.msb009.pc056\tPhilly Hit\tVSC 3.2 / SC-88\tEnsemble\t9\t3\t55",
    "roland.vsc32.sc88pro.msb010.pc056\tDouble Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t10\t4\t55",
    "roland.vsc32.sc88.msb010.pc056\tDouble Hit\tVSC 3.2 / SC-88\tEnsemble\t10\t3\t55",
    "roland.vsc32.sc88pro.msb011.pc056\tPerc. Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t11\t4\t55",
    "roland.vsc32.sc88pro.msb012.pc056\tShock Wave\tVSC 3.2 / SC-88Pro\tEnsemble\t12\t4\t55",
    "roland.vsc32.sc88pro.msb016.pc056\tLo Fi Rave\tVSC 3.2 / SC-88Pro\tEnsemble\t16\t4\t55",
    "roland.vsc32.sc88.msb016.pc056\tLo Fi Rave\tVSC 3.2 / SC-88\tEnsemble\t16\t3\t55",
    "roland.vsc32.sc88pro.msb017.pc056\tTechno Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t17\t4\t55",
    "roland.vsc32.sc88pro.msb018.pc056\tDist. Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t18\t4\t55",
    "roland.vsc32.sc88pro.msb019.pc056\tBam Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t19\t4\t55",
    "roland.vsc32.sc88pro.msb020.pc056\tBit Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t20\t4\t55",
    "roland.vsc32.sc88pro.msb021.pc056\tBim Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t21\t4\t55",
    "roland.vsc32.sc88pro.msb022.pc056\tTechnorg Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t22\t4\t55",
    "roland.vsc32.sc88pro.msb023.pc056\tRave Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t23\t4\t55",
    "roland.vsc32.sc88pro.msb024.pc056\tStrings Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t24\t4\t55",
    "roland.vsc32.sc88pro.msb025.pc056\tStack Hit\tVSC 3.2 / SC-88Pro\tEnsemble\t25\t4\t55",
    "roland.vsc32.sc88pro.msb000.pc057\tTrumpet\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t56",
    "roland.vsc32.sc88.msb000.pc057\tTrumpet\tVSC 3.2 / SC-88\tBrass\t0\t3\t56",
    "roland.vsc32.sc55.msb000.pc057\tTrumpet\tVSC 3.2 / SC-55\tBrass\t0\t2\t56",
    "roland.vsc32.sc88pro.msb001.pc057\tTrumpet 2\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t56",
    "roland.vsc32.sc88.msb001.pc057\tTrumpet 2\tVSC 3.2 / SC-88\tBrass\t1\t3\t56",
    "roland.vsc32.sc88pro.msb002.pc057\tTrumpet :\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t56",
    "roland.vsc32.sc88pro.msb008.pc057\tFlugel Horn\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t56",
    "roland.vsc32.sc88.msb008.pc057\tFlugel Horn\tVSC 3.2 / SC-88\tBrass\t8\t3\t56",
    "roland.vsc32.sc88pro.msb016.pc057\t4th Trumpets\tVSC 3.2 / SC-88Pro\tBrass\t16\t4\t56",
    "roland.vsc32.sc88pro.msb024.pc057\tBright Tp.\tVSC 3.2 / SC-88Pro\tBrass\t24\t4\t56",
    "roland.vsc32.sc88.msb024.pc057\tBright Tp.\tVSC 3.2 / SC-88\tBrass\t24\t3\t56",
    "roland.vsc32.sc88pro.msb025.pc057\tWarm Tp.\tVSC 3.2 / SC-88Pro\tBrass\t25\t4\t56",
    "roland.vsc32.sc88.msb025.pc057\tWarm Tp.\tVSC 3.2 / SC-88\tBrass\t25\t3\t56",
    "roland.vsc32.sc88pro.msb032.pc057\tSyn. Trumpet\tVSC 3.2 / SC-88Pro\tBrass\t32\t4\t56",
    "roland.vsc32.sc88pro.msb000.pc058\tTrombone\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t57",
    "roland.vsc32.sc88.msb000.pc058\tTrombone\tVSC 3.2 / SC-88\tBrass\t0\t3\t57",
    "roland.vsc32.sc55.msb000.pc058\tTrombone\tVSC 3.2 / SC-55\tBrass\t0\t2\t57",
    "roland.vsc32.sc88pro.msb001.pc058\tTrombone 2\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t57",
    "roland.vsc32.sc88.msb001.pc058\tTrombone 2\tVSC 3.2 / SC-88\tBrass\t1\t3\t57",
    "roland.vsc32.sc55.msb001.pc058\tTrombone 2\tVSC 3.2 / SC-55\tBrass\t1\t2\t57",
    "roland.vsc32.sc88pro.msb002.pc058\tTwin bones\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t57",
    "roland.vsc32.sc88pro.msb008.pc058\tBs. Trombone\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t57",
    "roland.vsc32.sc88pro.msb000.pc059\tTuba\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t58",
    "roland.vsc32.sc88.msb000.pc059\tTuba\tVSC 3.2 / SC-88\tBrass\t0\t3\t58",
    "roland.vsc32.sc55.msb000.pc059\tTuba\tVSC 3.2 / SC-55\tBrass\t0\t2\t58",
    "roland.vsc32.sc88pro.msb001.pc059\tTuba 2\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t58",
    "roland.vsc32.sc88.msb001.pc059\tTuba 2\tVSC 3.2 / SC-88\tBrass\t1\t3\t58",
    "roland.vsc32.sc88pro.msb000.pc060\tMutedTrumpet\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t59",
    "roland.vsc32.sc88.msb000.pc060\tMutedTrumpet\tVSC 3.2 / SC-88\tBrass\t0\t3\t59",
    "roland.vsc32.sc55.msb000.pc060\tMutedTrumpet\tVSC 3.2 / SC-55\tBrass\t0\t2\t59",
    "roland.vsc32.sc88pro.msb008.pc060\tMuted Horns\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t59",
    "roland.vsc32.sc88pro.msb000.pc061\tFrench Horn\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t60",
    "roland.vsc32.sc88.msb000.pc061\tFrench Horn\tVSC 3.2 / SC-88\tBrass\t0\t3\t60",
    "roland.vsc32.sc55.msb000.pc061\tFrench Horn\tVSC 3.2 / SC-55\tBrass\t0\t2\t60",
    "roland.vsc32.sc88pro.msb001.pc061\tFrench Horn2\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t60",
    "roland.vsc32.sc88.msb001.pc061\tFrench Horn2\tVSC 3.2 / SC-88\tBrass\t1\t3\t60",
    "roland.vsc32.sc55.msb001.pc061\tFrench Horn2\tVSC 3.2 / SC-55\tBrass\t1\t2\t60",
    "roland.vsc32.sc88pro.msb002.pc061\tHorn + Orche\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t60",
    "roland.vsc32.sc88pro.msb003.pc061\tWide FreHrns\tVSC 3.2 / SC-88Pro\tBrass\t3\t4\t60",
    "roland.vsc32.sc88pro.msb008.pc061\tFr.Horn Solo\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t60",
    "roland.vsc32.sc88.msb008.pc061\tFr.Horn Solo\tVSC 3.2 / SC-88\tBrass\t8\t3\t60",
    "roland.vsc32.sc88pro.msb009.pc061\tDual Horns\tVSC 3.2 / SC-88Pro\tBrass\t9\t4\t60",
    "roland.vsc32.sc88pro.msb016.pc061\tHorn Orch\tVSC 3.2 / SC-88Pro\tBrass\t16\t4\t60",
    "roland.vsc32.sc88.msb016.pc061\tHorn Orch\tVSC 3.2 / SC-88\tBrass\t16\t3\t60",
    "roland.vsc32.sc88pro.msb024.pc061\tF.Horn Rip\tVSC 3.2 / SC-88Pro\tBrass\t24\t4\t60",
    "roland.vsc32.sc88pro.msb000.pc062\tBrass 1\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t61",
    "roland.vsc32.sc88.msb000.pc062\tBrass 1\tVSC 3.2 / SC-88\tBrass\t0\t3\t61",
    "roland.vsc32.sc55.msb000.pc062\tBrass 1\tVSC 3.2 / SC-55\tBrass\t0\t2\t61",
    "roland.vsc32.sc88pro.msb001.pc062\tBrass ff\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t61",
    "roland.vsc32.sc88pro.msb002.pc062\tBones Sect.\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t61",
    "roland.vsc32.sc88pro.msb008.pc062\tBrass 2\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t61",
    "roland.vsc32.sc88.msb008.pc062\tBrass 2\tVSC 3.2 / SC-88\tBrass\t8\t3\t61",
    "roland.vsc32.sc55.msb008.pc062\tBrass 2\tVSC 3.2 / SC-55\tBrass\t8\t2\t61",
    "roland.vsc32.sc88pro.msb009.pc062\tBrass 3\tVSC 3.2 / SC-88Pro\tBrass\t9\t4\t61",
    "roland.vsc32.sc88pro.msb010.pc062\tBrass sfz\tVSC 3.2 / SC-88Pro\tBrass\t10\t4\t61",
    "roland.vsc32.sc88pro.msb016.pc062\tBrass Fall\tVSC 3.2 / SC-88Pro\tBrass\t16\t4\t61",
    "roland.vsc32.sc88.msb016.pc062\tBrass Fall\tVSC 3.2 / SC-88\tBrass\t16\t3\t61",
    "roland.vsc32.sc88pro.msb017.pc062\tTrumpet Fall\tVSC 3.2 / SC-88Pro\tBrass\t17\t4\t61",
    "roland.vsc32.sc88pro.msb024.pc062\tOctave Brass\tVSC 3.2 / SC-88Pro\tBrass\t24\t4\t61",
    "roland.vsc32.sc88pro.msb025.pc062\tBrass + Reed\tVSC 3.2 / SC-88Pro\tBrass\t25\t4\t61",
    "roland.vsc32.sc88pro.msb000.pc063\tSynth Brass 1\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t62",
    "roland.vsc32.sc88.msb000.pc063\tSynth Brass 1\tVSC 3.2 / SC-88\tBrass\t0\t3\t62",
    "roland.vsc32.sc55.msb000.pc063\tSynth Brass 1\tVSC 3.2 / SC-55\tBrass\t0\t2\t62",
    "roland.vsc32.sc88pro.msb001.pc063\tPoly Brass\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t62",
    "roland.vsc32.sc88.msb001.pc063\tPoly Brass\tVSC 3.2 / SC-88\tBrass\t1\t3\t62",
    "roland.vsc32.sc88pro.msb002.pc063\tStack Brass\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t62",
    "roland.vsc32.sc88pro.msb003.pc063\tSH-5 Brass\tVSC 3.2 / SC-88Pro\tBrass\t3\t4\t62",
    "roland.vsc32.sc88pro.msb004.pc063\tMKS Brass\tVSC 3.2 / SC-88Pro\tBrass\t4\t4\t62",
    "roland.vsc32.sc88pro.msb008.pc063\tSynth Brass3\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t62",
    "roland.vsc32.sc88.msb008.pc063\tSynth Brass3\tVSC 3.2 / SC-88\tBrass\t8\t3\t62",
    "roland.vsc32.sc55.msb008.pc063\tSynth Brass3\tVSC 3.2 / SC-55\tBrass\t8\t2\t62",
    "roland.vsc32.sc88pro.msb009.pc063\tQuack Brass\tVSC 3.2 / SC-88Pro\tBrass\t9\t4\t62",
    "roland.vsc32.sc88.msb009.pc063\tQuack Brass\tVSC 3.2 / SC-88\tBrass\t9\t3\t62",
    "roland.vsc32.sc88pro.msb016.pc063\tAnalogBrass1\tVSC 3.2 / SC-88Pro\tBrass\t16\t4\t62",
    "roland.vsc32.sc88.msb016.pc063\tAnalogBrass1\tVSC 3.2 / SC-88\tBrass\t16\t3\t62",
    "roland.vsc32.sc55.msb016.pc063\tAnalogBrass1\tVSC 3.2 / SC-55\tBrass\t16\t2\t62",
    "roland.vsc32.sc88pro.msb017.pc063\tHybrid Brass\tVSC 3.2 / SC-88Pro\tBrass\t17\t4\t62",
    "roland.vsc32.sc88pro.msb000.pc064\tSynth Brass 2\tVSC 3.2 / SC-88Pro\tBrass\t0\t4\t63",
    "roland.vsc32.sc88.msb000.pc064\tSynth Brass 2\tVSC 3.2 / SC-88\tBrass\t0\t3\t63",
    "roland.vsc32.sc55.msb000.pc064\tSynth Brass 2\tVSC 3.2 / SC-55\tBrass\t0\t2\t63",
    "roland.vsc32.sc88pro.msb001.pc064\tSoft Brass\tVSC 3.2 / SC-88Pro\tBrass\t1\t4\t63",
    "roland.vsc32.sc88.msb001.pc064\tSoft Brass\tVSC 3.2 / SC-88\tBrass\t1\t3\t63",
    "roland.vsc32.sc88pro.msb002.pc064\tWarm Brass\tVSC 3.2 / SC-88Pro\tBrass\t2\t4\t63",
    "roland.vsc32.sc88pro.msb008.pc064\tSynth Brass4\tVSC 3.2 / SC-88Pro\tBrass\t8\t4\t63",
    "roland.vsc32.sc88.msb008.pc064\tSynth Brass4\tVSC 3.2 / SC-88\tBrass\t8\t3\t63",
    "roland.vsc32.sc55.msb008.pc064\tSynth Brass4\tVSC 3.2 / SC-55\tBrass\t8\t2\t63",
    "roland.vsc32.sc88pro.msb009.pc064\tOB Brass\tVSC 3.2 / SC-88Pro\tBrass\t9\t4\t63",
    "roland.vsc32.sc88pro.msb010.pc064\tReso Brass\tVSC 3.2 / SC-88Pro\tBrass\t10\t4\t63",
    "roland.vsc32.sc88pro.msb016.pc064\tAnalogBrass2\tVSC 3.2 / SC-88Pro\tBrass\t16\t4\t63",
    "roland.vsc32.sc88.msb016.pc064\tAnalogBrass2\tVSC 3.2 / SC-88\tBrass\t16\t3\t63",
    "roland.vsc32.sc55.msb016.pc064\tAnalogBrass2\tVSC 3.2 / SC-55\tBrass\t16\t2\t63",
    "roland.vsc32.sc88pro.msb017.pc064\tVelo Brass 2\tVSC 3.2 / SC-88Pro\tBrass\t17\t4\t63",
    "roland.vsc32.sc88.msb017.pc064\tVelo Brass 2\tVSC 3.2 / SC-88\tBrass\t17\t3\t63",
    "roland.vsc32.sc88pro.msb000.pc065\tSoprano Sax\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t64",
    "roland.vsc32.sc88.msb000.pc065\tSoprano Sax\tVSC 3.2 / SC-88\tReed\t0\t3\t64",
    "roland.vsc32.sc55.msb000.pc065\tSoprano Sax\tVSC 3.2 / SC-55\tReed\t0\t2\t64",
    "roland.vsc32.sc88pro.msb008.pc065\tSoprano Exp.\tVSC 3.2 / SC-88Pro\tReed\t8\t4\t64",
    "roland.vsc32.sc88pro.msb000.pc066\tAlto Sax\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t65",
    "roland.vsc32.sc88.msb000.pc066\tAlto Sax\tVSC 3.2 / SC-88\tReed\t0\t3\t65",
    "roland.vsc32.sc55.msb000.pc066\tAlto Sax\tVSC 3.2 / SC-55\tReed\t0\t2\t65",
    "roland.vsc32.sc88pro.msb008.pc066\tHyper Alto\tVSC 3.2 / SC-88Pro\tReed\t8\t4\t65",
    "roland.vsc32.sc88.msb008.pc066\tHyper Alto\tVSC 3.2 / SC-88\tReed\t8\t3\t65",
    "roland.vsc32.sc88pro.msb009.pc066\tGrow Sax\tVSC 3.2 / SC-88Pro\tReed\t9\t4\t65",
    "roland.vsc32.sc88pro.msb016.pc066\tAltoSax + Tp\tVSC 3.2 / SC-88Pro\tReed\t16\t4\t65",
    "roland.vsc32.sc88pro.msb000.pc067\tTenor Sax\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t66",
    "roland.vsc32.sc88.msb000.pc067\tTenor Sax\tVSC 3.2 / SC-88\tReed\t0\t3\t66",
    "roland.vsc32.sc55.msb000.pc067\tTenor Sax\tVSC 3.2 / SC-55\tReed\t0\t2\t66",
    "roland.vsc32.sc88pro.msb001.pc067\tTenor Sax :\tVSC 3.2 / SC-88Pro\tReed\t1\t4\t66",
    "roland.vsc32.sc88pro.msb008.pc067\tBreathyTenor\tVSC 3.2 / SC-88Pro\tReed\t8\t4\t66",
    "roland.vsc32.sc88.msb008.pc067\tBreathyTenor\tVSC 3.2 / SC-88\tReed\t8\t3\t66",
    "roland.vsc32.sc88pro.msb009.pc067\tSt.Tenor Sax\tVSC 3.2 / SC-88Pro\tReed\t9\t4\t66",
    "roland.vsc32.sc88pro.msb000.pc068\tBaritone Sax\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t67",
    "roland.vsc32.sc88.msb000.pc068\tBaritone Sax\tVSC 3.2 / SC-88\tReed\t0\t3\t67",
    "roland.vsc32.sc55.msb000.pc068\tBaritone Sax\tVSC 3.2 / SC-55\tReed\t0\t2\t67",
    "roland.vsc32.sc88pro.msb001.pc068\tBari. Sax :\tVSC 3.2 / SC-88Pro\tReed\t1\t4\t67",
    "roland.vsc32.sc88pro.msb000.pc069\tOboe\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t68",
    "roland.vsc32.sc88.msb000.pc069\tOboe\tVSC 3.2 / SC-88\tReed\t0\t3\t68",
    "roland.vsc32.sc55.msb000.pc069\tOboe\tVSC 3.2 / SC-55\tReed\t0\t2\t68",
    "roland.vsc32.sc88pro.msb008.pc069\tOboe Exp.\tVSC 3.2 / SC-88Pro\tReed\t8\t4\t68",
    "roland.vsc32.sc88pro.msb016.pc069\tMulti Reed\tVSC 3.2 / SC-88Pro\tReed\t16\t4\t68",
    "roland.vsc32.sc88pro.msb000.pc070\tEnglish Horn\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t69",
    "roland.vsc32.sc88.msb000.pc070\tEnglish Horn\tVSC 3.2 / SC-88\tReed\t0\t3\t69",
    "roland.vsc32.sc55.msb000.pc070\tEnglish Horn\tVSC 3.2 / SC-55\tReed\t0\t2\t69",
    "roland.vsc32.sc88pro.msb000.pc071\tBassoon\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t70",
    "roland.vsc32.sc88.msb000.pc071\tBassoon\tVSC 3.2 / SC-88\tReed\t0\t3\t70",
    "roland.vsc32.sc55.msb000.pc071\tBassoon\tVSC 3.2 / SC-55\tReed\t0\t2\t70",
    "roland.vsc32.sc88pro.msb000.pc072\tClarinet\tVSC 3.2 / SC-88Pro\tReed\t0\t4\t71",
    "roland.vsc32.sc88.msb000.pc072\tClarinet\tVSC 3.2 / SC-88\tReed\t0\t3\t71",
    "roland.vsc32.sc55.msb000.pc072\tClarinet\tVSC 3.2 / SC-55\tReed\t0\t2\t71",
    "roland.vsc32.sc88pro.msb008.pc072\tBs Clarinet\tVSC 3.2 / SC-88Pro\tReed\t8\t4\t71",
    "roland.vsc32.sc88.msb008.pc072\tBs Clarinet\tVSC 3.2 / SC-88\tReed\t8\t3\t71",
    "roland.vsc32.sc88pro.msb016.pc072\tMulti Wind\tVSC 3.2 / SC-88Pro\tReed\t16\t4\t71",
    "roland.vsc32.sc88pro.msb000.pc073\tPiccolo\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t72",
    "roland.vsc32.sc88.msb000.pc073\tPiccolo\tVSC 3.2 / SC-88\tPipe\t0\t3\t72",
    "roland.vsc32.sc55.msb000.pc073\tPiccolo\tVSC 3.2 / SC-55\tPipe\t0\t2\t72",
    "roland.vsc32.sc88pro.msb001.pc073\tPiccolo :\tVSC 3.2 / SC-88Pro\tPipe\t1\t4\t72",
    "roland.vsc32.sc88pro.msb008.pc073\tNay\tVSC 3.2 / SC-88Pro\tPipe\t8\t4\t72",
    "roland.vsc32.sc88pro.msb009.pc073\tNay Tremolo\tVSC 3.2 / SC-88Pro\tPipe\t9\t4\t72",
    "roland.vsc32.sc88pro.msb016.pc073\tDi\tVSC 3.2 / SC-88Pro\tPipe\t16\t4\t72",
    "roland.vsc32.sc88pro.msb000.pc074\tFlute\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t73",
    "roland.vsc32.sc88.msb000.pc074\tFlute\tVSC 3.2 / SC-88\tPipe\t0\t3\t73",
    "roland.vsc32.sc55.msb000.pc074\tFlute\tVSC 3.2 / SC-55\tPipe\t0\t2\t73",
    "roland.vsc32.sc88pro.msb001.pc074\tFlute 2 :\tVSC 3.2 / SC-88Pro\tPipe\t1\t4\t73",
    "roland.vsc32.sc88pro.msb002.pc074\tFlute Exp.\tVSC 3.2 / SC-88Pro\tPipe\t2\t4\t73",
    "roland.vsc32.sc88pro.msb003.pc074\tFlt Travelso\tVSC 3.2 / SC-88Pro\tPipe\t3\t4\t73",
    "roland.vsc32.sc88pro.msb008.pc074\tFlute + Vln\tVSC 3.2 / SC-88Pro\tPipe\t8\t4\t73",
    "roland.vsc32.sc88pro.msb016.pc074\tTron Flute\tVSC 3.2 / SC-88Pro\tPipe\t16\t4\t73",
    "roland.vsc32.sc88pro.msb000.pc075\tRecorder\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t74",
    "roland.vsc32.sc88.msb000.pc075\tRecorder\tVSC 3.2 / SC-88\tPipe\t0\t3\t74",
    "roland.vsc32.sc55.msb000.pc075\tRecorder\tVSC 3.2 / SC-55\tPipe\t0\t2\t74",
    "roland.vsc32.sc88pro.msb000.pc076\tPan Flute\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t75",
    "roland.vsc32.sc88.msb000.pc076\tPan Flute\tVSC 3.2 / SC-88\tPipe\t0\t3\t75",
    "roland.vsc32.sc55.msb000.pc076\tPan Flute\tVSC 3.2 / SC-55\tPipe\t0\t2\t75",
    "roland.vsc32.sc88pro.msb008.pc076\tKawala\tVSC 3.2 / SC-88Pro\tPipe\t8\t4\t75",
    "roland.vsc32.sc88.msb008.pc076\tKawala\tVSC 3.2 / SC-88\tPipe\t8\t3\t75",
    "roland.vsc32.sc88pro.msb016.pc076\tZampona\tVSC 3.2 / SC-88Pro\tPipe\t16\t4\t75",
    "roland.vsc32.sc88pro.msb017.pc076\tZampona Atk\tVSC 3.2 / SC-88Pro\tPipe\t17\t4\t75",
    "roland.vsc32.sc88pro.msb000.pc077\tBottle Blow\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t76",
    "roland.vsc32.sc88.msb000.pc077\tBottle Blow\tVSC 3.2 / SC-88\tPipe\t0\t3\t76",
    "roland.vsc32.sc55.msb000.pc077\tBottle Blow\tVSC 3.2 / SC-55\tPipe\t0\t2\t76",
    "roland.vsc32.sc88pro.msb000.pc078\tShakuhachi\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t77",
    "roland.vsc32.sc88.msb000.pc078\tShakuhachi\tVSC 3.2 / SC-88\tPipe\t0\t3\t77",
    "roland.vsc32.sc55.msb000.pc078\tShakuhachi\tVSC 3.2 / SC-55\tPipe\t0\t2\t77",
    "roland.vsc32.sc88pro.msb001.pc078\tShakuhachi:\tVSC 3.2 / SC-88Pro\tPipe\t1\t4\t77",
    "roland.vsc32.sc88pro.msb000.pc079\tWhistle\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t78",
    "roland.vsc32.sc88.msb000.pc079\tWhistle\tVSC 3.2 / SC-88\tPipe\t0\t3\t78",
    "roland.vsc32.sc55.msb000.pc079\tWhistle\tVSC 3.2 / SC-55\tPipe\t0\t2\t78",
    "roland.vsc32.sc88pro.msb001.pc079\tWhistle 2\tVSC 3.2 / SC-88Pro\tPipe\t1\t4\t78",
    "roland.vsc32.sc88pro.msb000.pc080\tOcarina\tVSC 3.2 / SC-88Pro\tPipe\t0\t4\t79",
    "roland.vsc32.sc88.msb000.pc080\tOcarina\tVSC 3.2 / SC-88\tPipe\t0\t3\t79",
    "roland.vsc32.sc55.msb000.pc080\tOcarina\tVSC 3.2 / SC-55\tPipe\t0\t2\t79",
    "roland.vsc32.sc88pro.msb000.pc081\tSquare Wave\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t80",
    "roland.vsc32.sc88.msb000.pc081\tSquare Wave\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t80",
    "roland.vsc32.sc55.msb000.pc081\tSquare Wave\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t80",
    "roland.vsc32.sc88pro.msb001.pc081\tSquare\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t80",
    "roland.vsc32.sc88.msb001.pc081\tSquare\tVSC 3.2 / SC-88\tSynth Lead\t1\t3\t80",
    "roland.vsc32.sc55.msb001.pc081\tSquare\tVSC 3.2 / SC-55\tSynth Lead\t1\t2\t80",
    "roland.vsc32.sc88pro.msb002.pc081\tHollow Mini\tVSC 3.2 / SC-88Pro\tSynth Lead\t2\t4\t80",
    "roland.vsc32.sc88.msb002.pc081\tHollow Mini\tVSC 3.2 / SC-88\tSynth Lead\t2\t3\t80",
    "roland.vsc32.sc88pro.msb003.pc081\tMellow FM\tVSC 3.2 / SC-88Pro\tSynth Lead\t3\t4\t80",
    "roland.vsc32.sc88.msb003.pc081\tMellow FM\tVSC 3.2 / SC-88\tSynth Lead\t3\t3\t80",
    "roland.vsc32.sc88pro.msb004.pc081\tCC Solo\tVSC 3.2 / SC-88Pro\tSynth Lead\t4\t4\t80",
    "roland.vsc32.sc88.msb004.pc081\tCC Solo\tVSC 3.2 / SC-88\tSynth Lead\t4\t3\t80",
    "roland.vsc32.sc88pro.msb005.pc081\tShmoog\tVSC 3.2 / SC-88Pro\tSynth Lead\t5\t4\t80",
    "roland.vsc32.sc88.msb005.pc081\tShmoog\tVSC 3.2 / SC-88\tSynth Lead\t5\t3\t80",
    "roland.vsc32.sc88pro.msb006.pc081\tLM Square\tVSC 3.2 / SC-88Pro\tSynth Lead\t6\t4\t80",
    "roland.vsc32.sc88.msb006.pc081\tLM Square\tVSC 3.2 / SC-88\tSynth Lead\t6\t3\t80",
    "roland.vsc32.sc88pro.msb008.pc081\tSine Wave\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t80",
    "roland.vsc32.sc88.msb008.pc081\tSine Wave\tVSC 3.2 / SC-88\tSynth Lead\t8\t3\t80",
    "roland.vsc32.sc55.msb008.pc081\tSine Wave\tVSC 3.2 / SC-55\tSynth Lead\t8\t2\t80",
    "roland.vsc32.sc88pro.msb009.pc081\tSine Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t9\t4\t80",
    "roland.vsc32.sc88pro.msb010.pc081\tKG Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t10\t4\t80",
    "roland.vsc32.sc88pro.msb016.pc081\tP5 Square\tVSC 3.2 / SC-88Pro\tSynth Lead\t16\t4\t80",
    "roland.vsc32.sc88pro.msb017.pc081\tOB Square\tVSC 3.2 / SC-88Pro\tSynth Lead\t17\t4\t80",
    "roland.vsc32.sc88pro.msb018.pc081\tJP-8 Square\tVSC 3.2 / SC-88Pro\tSynth Lead\t18\t4\t80",
    "roland.vsc32.sc88pro.msb024.pc081\tPulse Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t24\t4\t80",
    "roland.vsc32.sc88pro.msb025.pc081\tJP8 PulseLd1\tVSC 3.2 / SC-88Pro\tSynth Lead\t25\t4\t80",
    "roland.vsc32.sc88pro.msb026.pc081\tJP8 PulseLd2\tVSC 3.2 / SC-88Pro\tSynth Lead\t26\t4\t80",
    "roland.vsc32.sc88pro.msb027.pc081\tMG Reso. Pls\tVSC 3.2 / SC-88Pro\tSynth Lead\t27\t4\t80",
    "roland.vsc32.sc88pro.msb000.pc082\tSaw Wave\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t81",
    "roland.vsc32.sc88.msb000.pc082\tSaw Wave\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t81",
    "roland.vsc32.sc55.msb000.pc082\tSaw Wave\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t81",
    "roland.vsc32.sc88pro.msb001.pc082\tSaw\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t81",
    "roland.vsc32.sc88.msb001.pc082\tSaw\tVSC 3.2 / SC-88\tSynth Lead\t1\t3\t81",
    "roland.vsc32.sc55.msb001.pc082\tSaw\tVSC 3.2 / SC-55\tSynth Lead\t1\t2\t81",
    "roland.vsc32.sc88pro.msb002.pc082\tPulse Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t2\t4\t81",
    "roland.vsc32.sc88.msb002.pc082\tPulse Saw\tVSC 3.2 / SC-88\tSynth Lead\t2\t3\t81",
    "roland.vsc32.sc88pro.msb003.pc082\tFeline GR\tVSC 3.2 / SC-88Pro\tSynth Lead\t3\t4\t81",
    "roland.vsc32.sc88.msb003.pc082\tFeline GR\tVSC 3.2 / SC-88\tSynth Lead\t3\t3\t81",
    "roland.vsc32.sc88pro.msb004.pc082\tBig Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t4\t4\t81",
    "roland.vsc32.sc88.msb004.pc082\tBig Lead\tVSC 3.2 / SC-88\tSynth Lead\t4\t3\t81",
    "roland.vsc32.sc88pro.msb005.pc082\tVelo Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t5\t4\t81",
    "roland.vsc32.sc88.msb005.pc082\tVelo Lead\tVSC 3.2 / SC-88\tSynth Lead\t5\t3\t81",
    "roland.vsc32.sc88pro.msb006.pc082\tGR-300\tVSC 3.2 / SC-88Pro\tSynth Lead\t6\t4\t81",
    "roland.vsc32.sc88.msb006.pc082\tGR-300\tVSC 3.2 / SC-88\tSynth Lead\t6\t3\t81",
    "roland.vsc32.sc88pro.msb007.pc082\tLA Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t7\t4\t81",
    "roland.vsc32.sc88.msb007.pc082\tLA Saw\tVSC 3.2 / SC-88\tSynth Lead\t7\t3\t81",
    "roland.vsc32.sc88pro.msb008.pc082\tDoctor Solo\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t81",
    "roland.vsc32.sc88.msb008.pc082\tDoctor Solo\tVSC 3.2 / SC-88\tSynth Lead\t8\t3\t81",
    "roland.vsc32.sc55.msb008.pc082\tDoctor Solo\tVSC 3.2 / SC-55\tSynth Lead\t8\t2\t81",
    "roland.vsc32.sc88pro.msb009.pc082\tFat Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t9\t4\t81",
    "roland.vsc32.sc88pro.msb011.pc082\tD-50 Fat Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t11\t4\t81",
    "roland.vsc32.sc88pro.msb016.pc082\tWaspy Synth\tVSC 3.2 / SC-88Pro\tSynth Lead\t16\t4\t81",
    "roland.vsc32.sc88.msb016.pc082\tWaspy Synth\tVSC 3.2 / SC-88\tSynth Lead\t16\t3\t81",
    "roland.vsc32.sc88pro.msb017.pc082\tPM Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t17\t4\t81",
    "roland.vsc32.sc88pro.msb018.pc082\tCS Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t18\t4\t81",
    "roland.vsc32.sc88pro.msb024.pc082\tMG Saw 1\tVSC 3.2 / SC-88Pro\tSynth Lead\t24\t4\t81",
    "roland.vsc32.sc88pro.msb025.pc082\tMG Saw 2\tVSC 3.2 / SC-88Pro\tSynth Lead\t25\t4\t81",
    "roland.vsc32.sc88pro.msb026.pc082\tOB Saw 1\tVSC 3.2 / SC-88Pro\tSynth Lead\t26\t4\t81",
    "roland.vsc32.sc88pro.msb027.pc082\tOB Saw 2\tVSC 3.2 / SC-88Pro\tSynth Lead\t27\t4\t81",
    "roland.vsc32.sc88pro.msb028.pc082\tD-50 Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t28\t4\t81",
    "roland.vsc32.sc88pro.msb029.pc082\tSH-101 Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t29\t4\t81",
    "roland.vsc32.sc88pro.msb030.pc082\tCS Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t30\t4\t81",
    "roland.vsc32.sc88pro.msb031.pc082\tMG Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t31\t4\t81",
    "roland.vsc32.sc88pro.msb032.pc082\tOB Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t32\t4\t81",
    "roland.vsc32.sc88pro.msb033.pc082\tP5 Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t33\t4\t81",
    "roland.vsc32.sc88pro.msb034.pc082\tMG unison\tVSC 3.2 / SC-88Pro\tSynth Lead\t34\t4\t81",
    "roland.vsc32.sc88pro.msb035.pc082\tOct Saw Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t35\t4\t81",
    "roland.vsc32.sc88pro.msb040.pc082\tSequenceSaw1\tVSC 3.2 / SC-88Pro\tSynth Lead\t40\t4\t81",
    "roland.vsc32.sc88pro.msb041.pc082\tSequenceSaw2\tVSC 3.2 / SC-88Pro\tSynth Lead\t41\t4\t81",
    "roland.vsc32.sc88pro.msb042.pc082\tReso Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t42\t4\t81",
    "roland.vsc32.sc88pro.msb043.pc082\tCheese Saw 1\tVSC 3.2 / SC-88Pro\tSynth Lead\t43\t4\t81",
    "roland.vsc32.sc88pro.msb044.pc082\tCheese Saw 2\tVSC 3.2 / SC-88Pro\tSynth Lead\t44\t4\t81",
    "roland.vsc32.sc88pro.msb045.pc082\tRhythmic Saw\tVSC 3.2 / SC-88Pro\tSynth Lead\t45\t4\t81",
    "roland.vsc32.sc88pro.msb000.pc083\tSyn.Calliope\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t82",
    "roland.vsc32.sc88.msb000.pc083\tSyn.Calliope\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t82",
    "roland.vsc32.sc55.msb000.pc083\tSyn.Calliope\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t82",
    "roland.vsc32.sc88pro.msb001.pc083\tVent Synth\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t82",
    "roland.vsc32.sc88.msb001.pc083\tVent Synth\tVSC 3.2 / SC-88\tSynth Lead\t1\t3\t82",
    "roland.vsc32.sc88pro.msb002.pc083\tPure PanLead\tVSC 3.2 / SC-88Pro\tSynth Lead\t2\t4\t82",
    "roland.vsc32.sc88.msb002.pc083\tPure PanLead\tVSC 3.2 / SC-88\tSynth Lead\t2\t3\t82",
    "roland.vsc32.sc88pro.msb000.pc084\tChiffer Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t83",
    "roland.vsc32.sc88.msb000.pc084\tChiffer Lead\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t83",
    "roland.vsc32.sc55.msb000.pc084\tChiffer Lead\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t83",
    "roland.vsc32.sc88pro.msb001.pc084\tTB Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t83",
    "roland.vsc32.sc88pro.msb008.pc084\tMad Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t83",
    "roland.vsc32.sc88pro.msb000.pc085\tCharang\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t84",
    "roland.vsc32.sc88.msb000.pc085\tCharang\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t84",
    "roland.vsc32.sc55.msb000.pc085\tCharang\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t84",
    "roland.vsc32.sc88pro.msb008.pc085\tDist.Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t84",
    "roland.vsc32.sc88.msb008.pc085\tDist.Lead\tVSC 3.2 / SC-88\tSynth Lead\t8\t3\t84",
    "roland.vsc32.sc88pro.msb009.pc085\tAcid Guitar1\tVSC 3.2 / SC-88Pro\tSynth Lead\t9\t4\t84",
    "roland.vsc32.sc88pro.msb010.pc085\tAcid Guitar2\tVSC 3.2 / SC-88Pro\tSynth Lead\t10\t4\t84",
    "roland.vsc32.sc88pro.msb016.pc085\tP5 Sync Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t16\t4\t84",
    "roland.vsc32.sc88pro.msb017.pc085\tFat SyncLead\tVSC 3.2 / SC-88Pro\tSynth Lead\t17\t4\t84",
    "roland.vsc32.sc88pro.msb018.pc085\tRock Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t18\t4\t84",
    "roland.vsc32.sc88pro.msb019.pc085\t5th DecaSync\tVSC 3.2 / SC-88Pro\tSynth Lead\t19\t4\t84",
    "roland.vsc32.sc88pro.msb020.pc085\tDirty Sync\tVSC 3.2 / SC-88Pro\tSynth Lead\t20\t4\t84",
    "roland.vsc32.sc88pro.msb024.pc085\tJUNO Sub Osc\tVSC 3.2 / SC-88Pro\tSynth Lead\t24\t4\t84",
    "roland.vsc32.sc88pro.msb000.pc086\tSolo Vox\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t85",
    "roland.vsc32.sc88.msb000.pc086\tSolo Vox\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t85",
    "roland.vsc32.sc55.msb000.pc086\tSolo Vox\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t85",
    "roland.vsc32.sc88pro.msb008.pc086\tVox Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t85",
    "roland.vsc32.sc88pro.msb009.pc086\tLFO Vox\tVSC 3.2 / SC-88Pro\tSynth Lead\t9\t4\t85",
    "roland.vsc32.sc88pro.msb000.pc087\t5th Saw Wave\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t86",
    "roland.vsc32.sc88.msb000.pc087\t5th Saw Wave\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t86",
    "roland.vsc32.sc55.msb000.pc087\t5th Saw Wave\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t86",
    "roland.vsc32.sc88pro.msb001.pc087\tBig Fives\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t86",
    "roland.vsc32.sc88.msb001.pc087\tBig Fives\tVSC 3.2 / SC-88\tSynth Lead\t1\t3\t86",
    "roland.vsc32.sc88pro.msb002.pc087\t5th Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t2\t4\t86",
    "roland.vsc32.sc88pro.msb003.pc087\t5th Ana.Clav\tVSC 3.2 / SC-88Pro\tSynth Lead\t3\t4\t86",
    "roland.vsc32.sc88pro.msb008.pc087\t4th Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t8\t4\t86",
    "roland.vsc32.sc88pro.msb000.pc088\tBass & Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t0\t4\t87",
    "roland.vsc32.sc88.msb000.pc088\tBass & Lead\tVSC 3.2 / SC-88\tSynth Lead\t0\t3\t87",
    "roland.vsc32.sc55.msb000.pc088\tBass & Lead\tVSC 3.2 / SC-55\tSynth Lead\t0\t2\t87",
    "roland.vsc32.sc88pro.msb001.pc088\tBig & Raw\tVSC 3.2 / SC-88Pro\tSynth Lead\t1\t4\t87",
    "roland.vsc32.sc88.msb001.pc088\tBig & Raw\tVSC 3.2 / SC-88\tSynth Lead\t1\t3\t87",
    "roland.vsc32.sc88pro.msb002.pc088\tFat & Perky\tVSC 3.2 / SC-88Pro\tSynth Lead\t2\t4\t87",
    "roland.vsc32.sc88.msb002.pc088\tFat & Perky\tVSC 3.2 / SC-88\tSynth Lead\t2\t3\t87",
    "roland.vsc32.sc88pro.msb003.pc088\tJUNO Rave\tVSC 3.2 / SC-88Pro\tSynth Lead\t3\t4\t87",
    "roland.vsc32.sc88pro.msb004.pc088\tJP8 BsLead 1\tVSC 3.2 / SC-88Pro\tSynth Lead\t4\t4\t87",
    "roland.vsc32.sc88pro.msb005.pc088\tJP8 BsLead 2\tVSC 3.2 / SC-88Pro\tSynth Lead\t5\t4\t87",
    "roland.vsc32.sc88pro.msb006.pc088\tSH-5 Bs.Lead\tVSC 3.2 / SC-88Pro\tSynth Lead\t6\t4\t87",
    "roland.vsc32.sc88pro.msb000.pc089\tFantasia\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t88",
    "roland.vsc32.sc88.msb000.pc089\tFantasia\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t88",
    "roland.vsc32.sc55.msb000.pc089\tFantasia\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t88",
    "roland.vsc32.sc88pro.msb001.pc089\tFantasia 2\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t88",
    "roland.vsc32.sc88.msb001.pc089\tFantasia 2\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t88",
    "roland.vsc32.sc88pro.msb002.pc089\tNew Age Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t88",
    "roland.vsc32.sc88pro.msb003.pc089\tBell Heaven\tVSC 3.2 / SC-88Pro\tSynth Pad\t3\t4\t88",
    "roland.vsc32.sc88pro.msb000.pc090\tWarm Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t89",
    "roland.vsc32.sc88.msb000.pc090\tWarm Pad\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t89",
    "roland.vsc32.sc55.msb000.pc090\tWarm Pad\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t89",
    "roland.vsc32.sc88pro.msb001.pc090\tThick Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t89",
    "roland.vsc32.sc88.msb001.pc090\tThick Pad\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t89",
    "roland.vsc32.sc88pro.msb002.pc090\tHorn Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t89",
    "roland.vsc32.sc88.msb002.pc090\tHorn Pad\tVSC 3.2 / SC-88\tSynth Pad\t2\t3\t89",
    "roland.vsc32.sc88pro.msb003.pc090\tRotary Strng\tVSC 3.2 / SC-88Pro\tSynth Pad\t3\t4\t89",
    "roland.vsc32.sc88.msb003.pc090\tRotary Strng\tVSC 3.2 / SC-88\tSynth Pad\t3\t3\t89",
    "roland.vsc32.sc88pro.msb004.pc090\tSoft Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t4\t4\t89",
    "roland.vsc32.sc88.msb004.pc090\tSoft Pad\tVSC 3.2 / SC-88\tSynth Pad\t4\t3\t89",
    "roland.vsc32.sc88pro.msb008.pc090\tOctave Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t8\t4\t89",
    "roland.vsc32.sc88pro.msb009.pc090\tStack Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t9\t4\t89",
    "roland.vsc32.sc88pro.msb000.pc091\tPolysynth\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t90",
    "roland.vsc32.sc88.msb000.pc091\tPolysynth\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t90",
    "roland.vsc32.sc55.msb000.pc091\tPolysynth\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t90",
    "roland.vsc32.sc88pro.msb001.pc091\t80's PolySyn\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t90",
    "roland.vsc32.sc88.msb001.pc091\t80's PolySyn\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t90",
    "roland.vsc32.sc88pro.msb002.pc091\tPolysynth 2\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t90",
    "roland.vsc32.sc88pro.msb003.pc091\tPoly King\tVSC 3.2 / SC-88Pro\tSynth Pad\t3\t4\t90",
    "roland.vsc32.sc88pro.msb008.pc091\tPower Stack\tVSC 3.2 / SC-88Pro\tSynth Pad\t8\t4\t90",
    "roland.vsc32.sc88pro.msb009.pc091\tOctave Stack\tVSC 3.2 / SC-88Pro\tSynth Pad\t9\t4\t90",
    "roland.vsc32.sc88pro.msb010.pc091\tReso Stack\tVSC 3.2 / SC-88Pro\tSynth Pad\t10\t4\t90",
    "roland.vsc32.sc88pro.msb011.pc091\tTechno Stack\tVSC 3.2 / SC-88Pro\tSynth Pad\t11\t4\t90",
    "roland.vsc32.sc88pro.msb000.pc092\tSpace Voice\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t91",
    "roland.vsc32.sc88.msb000.pc092\tSpace Voice\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t91",
    "roland.vsc32.sc55.msb000.pc092\tSpace Voice\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t91",
    "roland.vsc32.sc88pro.msb001.pc092\tHeaven II\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t91",
    "roland.vsc32.sc88.msb001.pc092\tHeaven II\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t91",
    "roland.vsc32.sc88pro.msb002.pc092\tSC Heaven\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t91",
    "roland.vsc32.sc88pro.msb008.pc092\tCosmic Voice\tVSC 3.2 / SC-88Pro\tSynth Pad\t8\t4\t91",
    "roland.vsc32.sc88pro.msb009.pc092\tAuh Vox\tVSC 3.2 / SC-88Pro\tSynth Pad\t9\t4\t91",
    "roland.vsc32.sc88pro.msb010.pc092\tAuhAuh\tVSC 3.2 / SC-88Pro\tSynth Pad\t10\t4\t91",
    "roland.vsc32.sc88pro.msb011.pc092\tVocorderman\tVSC 3.2 / SC-88Pro\tSynth Pad\t11\t4\t91",
    "roland.vsc32.sc88pro.msb000.pc093\tBowed Glass\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t92",
    "roland.vsc32.sc88.msb000.pc093\tBowed Glass\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t92",
    "roland.vsc32.sc55.msb000.pc093\tBowed Glass\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t92",
    "roland.vsc32.sc88pro.msb001.pc093\tSoftBellPad\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t92",
    "roland.vsc32.sc88pro.msb002.pc093\tJP8 Sqr Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t92",
    "roland.vsc32.sc88pro.msb003.pc093\t7thBelPad\tVSC 3.2 / SC-88Pro\tSynth Pad\t3\t4\t92",
    "roland.vsc32.sc88pro.msb000.pc094\tMetal Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t93",
    "roland.vsc32.sc88.msb000.pc094\tMetal Pad\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t93",
    "roland.vsc32.sc55.msb000.pc094\tMetal Pad\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t93",
    "roland.vsc32.sc88pro.msb001.pc094\tTine Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t93",
    "roland.vsc32.sc88.msb001.pc094\tTine Pad\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t93",
    "roland.vsc32.sc88pro.msb002.pc094\tPanner Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t93",
    "roland.vsc32.sc88.msb002.pc094\tPanner Pad\tVSC 3.2 / SC-88\tSynth Pad\t2\t3\t93",
    "roland.vsc32.sc88pro.msb000.pc095\tHalo Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t94",
    "roland.vsc32.sc88.msb000.pc095\tHalo Pad\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t94",
    "roland.vsc32.sc55.msb000.pc095\tHalo Pad\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t94",
    "roland.vsc32.sc88pro.msb001.pc095\tVox Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t94",
    "roland.vsc32.sc88pro.msb002.pc095\tVox Sweep\tVSC 3.2 / SC-88Pro\tSynth Pad\t2\t4\t94",
    "roland.vsc32.sc88pro.msb008.pc095\tHorror Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t8\t4\t94",
    "roland.vsc32.sc88pro.msb000.pc096\tSweep Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t0\t4\t95",
    "roland.vsc32.sc88.msb000.pc096\tSweep Pad\tVSC 3.2 / SC-88\tSynth Pad\t0\t3\t95",
    "roland.vsc32.sc55.msb000.pc096\tSweep Pad\tVSC 3.2 / SC-55\tSynth Pad\t0\t2\t95",
    "roland.vsc32.sc88pro.msb001.pc096\tPolar Pad\tVSC 3.2 / SC-88Pro\tSynth Pad\t1\t4\t95",
    "roland.vsc32.sc88.msb001.pc096\tPolar Pad\tVSC 3.2 / SC-88\tSynth Pad\t1\t3\t95",
    "roland.vsc32.sc88pro.msb008.pc096\tConverge\tVSC 3.2 / SC-88Pro\tSynth Pad\t8\t4\t95",
    "roland.vsc32.sc88.msb008.pc096\tConverge\tVSC 3.2 / SC-88\tSynth Pad\t8\t3\t95",
    "roland.vsc32.sc88pro.msb009.pc096\tShwimmer\tVSC 3.2 / SC-88Pro\tSynth Pad\t9\t4\t95",
    "roland.vsc32.sc88.msb009.pc096\tShwimmer\tVSC 3.2 / SC-88\tSynth Pad\t9\t3\t95",
    "roland.vsc32.sc88pro.msb010.pc096\tCelestial Pd\tVSC 3.2 / SC-88Pro\tSynth Pad\t10\t4\t95",
    "roland.vsc32.sc88.msb010.pc096\tCelestial Pd\tVSC 3.2 / SC-88\tSynth Pad\t10\t3\t95",
    "roland.vsc32.sc88pro.msb011.pc096\tBag Sweep\tVSC 3.2 / SC-88Pro\tSynth Pad\t11\t4\t95",
    "roland.vsc32.sc88pro.msb000.pc097\tIce Rain\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t96",
    "roland.vsc32.sc88.msb000.pc097\tIce Rain\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t96",
    "roland.vsc32.sc55.msb000.pc097\tIce Rain\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t96",
    "roland.vsc32.sc88pro.msb001.pc097\tHarmo Rain\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t96",
    "roland.vsc32.sc88.msb001.pc097\tHarmo Rain\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t96",
    "roland.vsc32.sc88pro.msb002.pc097\tAfrican Wood\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t96",
    "roland.vsc32.sc88.msb002.pc097\tAfrican Wood\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t96",
    "roland.vsc32.sc88pro.msb003.pc097\tAnklung Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t96",
    "roland.vsc32.sc88pro.msb004.pc097\tRattle Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t96",
    "roland.vsc32.sc88pro.msb008.pc097\tClavi Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t96",
    "roland.vsc32.sc88.msb008.pc097\tClavi Pad\tVSC 3.2 / SC-88\tSynth SFX\t8\t3\t96",
    "roland.vsc32.sc88pro.msb000.pc098\tSoundtrack\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t97",
    "roland.vsc32.sc88.msb000.pc098\tSoundtrack\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t97",
    "roland.vsc32.sc55.msb000.pc098\tSoundtrack\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t97",
    "roland.vsc32.sc88pro.msb001.pc098\tAncestral\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t97",
    "roland.vsc32.sc88.msb001.pc098\tAncestral\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t97",
    "roland.vsc32.sc88pro.msb002.pc098\tPrologue\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t97",
    "roland.vsc32.sc88.msb002.pc098\tPrologue\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t97",
    "roland.vsc32.sc88pro.msb003.pc098\tPrologue 2\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t97",
    "roland.vsc32.sc88pro.msb004.pc098\tHols Strings\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t97",
    "roland.vsc32.sc88pro.msb008.pc098\tRave\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t97",
    "roland.vsc32.sc88.msb008.pc098\tRave\tVSC 3.2 / SC-88\tSynth SFX\t8\t3\t97",
    "roland.vsc32.sc88pro.msb000.pc099\tCrystal\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t98",
    "roland.vsc32.sc88.msb000.pc099\tCrystal\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t98",
    "roland.vsc32.sc55.msb000.pc099\tCrystal\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t98",
    "roland.vsc32.sc88pro.msb001.pc099\tSyn Mallet\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t98",
    "roland.vsc32.sc88.msb001.pc099\tSyn Mallet\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t98",
    "roland.vsc32.sc55.msb001.pc099\tSyn Mallet\tVSC 3.2 / SC-55\tSynth SFX\t1\t2\t98",
    "roland.vsc32.sc88pro.msb002.pc099\tSoft Crystal\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t98",
    "roland.vsc32.sc88.msb002.pc099\tSoft Crystal\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t98",
    "roland.vsc32.sc88pro.msb003.pc099\tRound Glock\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t98",
    "roland.vsc32.sc88.msb003.pc099\tRound Glock\tVSC 3.2 / SC-88\tSynth SFX\t3\t3\t98",
    "roland.vsc32.sc88pro.msb004.pc099\tLoud Glock\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t98",
    "roland.vsc32.sc88.msb004.pc099\tLoud Glock\tVSC 3.2 / SC-88\tSynth SFX\t4\t3\t98",
    "roland.vsc32.sc88pro.msb005.pc099\tGlockenChime\tVSC 3.2 / SC-88Pro\tSynth SFX\t5\t4\t98",
    "roland.vsc32.sc88.msb005.pc099\tGlockenChime\tVSC 3.2 / SC-88\tSynth SFX\t5\t3\t98",
    "roland.vsc32.sc88pro.msb006.pc099\tClear Bells\tVSC 3.2 / SC-88Pro\tSynth SFX\t6\t4\t98",
    "roland.vsc32.sc88.msb006.pc099\tClear Bells\tVSC 3.2 / SC-88\tSynth SFX\t6\t3\t98",
    "roland.vsc32.sc88pro.msb007.pc099\tChristmasBel\tVSC 3.2 / SC-88Pro\tSynth SFX\t7\t4\t98",
    "roland.vsc32.sc88.msb007.pc099\tChristmasBel\tVSC 3.2 / SC-88\tSynth SFX\t7\t3\t98",
    "roland.vsc32.sc88pro.msb008.pc099\tVibra Bells\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t98",
    "roland.vsc32.sc88.msb008.pc099\tVibra Bells\tVSC 3.2 / SC-88\tSynth SFX\t8\t3\t98",
    "roland.vsc32.sc88pro.msb009.pc099\tDigi Bells\tVSC 3.2 / SC-88Pro\tSynth SFX\t9\t4\t98",
    "roland.vsc32.sc88.msb009.pc099\tDigi Bells\tVSC 3.2 / SC-88\tSynth SFX\t9\t3\t98",
    "roland.vsc32.sc88pro.msb010.pc099\tMusic Bell\tVSC 3.2 / SC-88Pro\tSynth SFX\t10\t4\t98",
    "roland.vsc32.sc88pro.msb011.pc099\tAnalog Bell\tVSC 3.2 / SC-88Pro\tSynth SFX\t11\t4\t98",
    "roland.vsc32.sc88pro.msb016.pc099\tChoral Bells\tVSC 3.2 / SC-88Pro\tSynth SFX\t16\t4\t98",
    "roland.vsc32.sc88.msb016.pc099\tChoral Bells\tVSC 3.2 / SC-88\tSynth SFX\t16\t3\t98",
    "roland.vsc32.sc88pro.msb017.pc099\tAir Bells\tVSC 3.2 / SC-88Pro\tSynth SFX\t17\t4\t98",
    "roland.vsc32.sc88.msb017.pc099\tAir Bells\tVSC 3.2 / SC-88\tSynth SFX\t17\t3\t98",
    "roland.vsc32.sc88pro.msb018.pc099\tBell Harp\tVSC 3.2 / SC-88Pro\tSynth SFX\t18\t4\t98",
    "roland.vsc32.sc88.msb018.pc099\tBell Harp\tVSC 3.2 / SC-88\tSynth SFX\t18\t3\t98",
    "roland.vsc32.sc88pro.msb019.pc099\tGamelimba\tVSC 3.2 / SC-88Pro\tSynth SFX\t19\t4\t98",
    "roland.vsc32.sc88.msb019.pc099\tGamelimba\tVSC 3.2 / SC-88\tSynth SFX\t19\t3\t98",
    "roland.vsc32.sc88pro.msb020.pc099\tJUNO Bell\tVSC 3.2 / SC-88Pro\tSynth SFX\t20\t4\t98",
    "roland.vsc32.sc88pro.msb000.pc100\tAtmosphere\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t99",
    "roland.vsc32.sc88.msb000.pc100\tAtmosphere\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t99",
    "roland.vsc32.sc55.msb000.pc100\tAtmosphere\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t99",
    "roland.vsc32.sc88pro.msb001.pc100\tWarm Atmos\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t99",
    "roland.vsc32.sc88.msb001.pc100\tWarm Atmos\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t99",
    "roland.vsc32.sc88pro.msb002.pc100\tNylon Harp\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t99",
    "roland.vsc32.sc88.msb002.pc100\tNylon Harp\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t99",
    "roland.vsc32.sc88pro.msb003.pc100\tHarpvox\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t99",
    "roland.vsc32.sc88.msb003.pc100\tHarpvox\tVSC 3.2 / SC-88\tSynth SFX\t3\t3\t99",
    "roland.vsc32.sc88pro.msb004.pc100\tHollowReleas\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t99",
    "roland.vsc32.sc88.msb004.pc100\tHollowReleas\tVSC 3.2 / SC-88\tSynth SFX\t4\t3\t99",
    "roland.vsc32.sc88pro.msb005.pc100\tNylon+Rhodes\tVSC 3.2 / SC-88Pro\tSynth SFX\t5\t4\t99",
    "roland.vsc32.sc88.msb005.pc100\tNylon+Rhodes\tVSC 3.2 / SC-88\tSynth SFX\t5\t3\t99",
    "roland.vsc32.sc88pro.msb006.pc100\tAmbient Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t6\t4\t99",
    "roland.vsc32.sc88.msb006.pc100\tAmbient Pad\tVSC 3.2 / SC-88\tSynth SFX\t6\t3\t99",
    "roland.vsc32.sc88pro.msb007.pc100\tInvisible\tVSC 3.2 / SC-88Pro\tSynth SFX\t7\t4\t99",
    "roland.vsc32.sc88pro.msb008.pc100\tPulsey Key\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t99",
    "roland.vsc32.sc88pro.msb009.pc100\tNoise Piano\tVSC 3.2 / SC-88Pro\tSynth SFX\t9\t4\t99",
    "roland.vsc32.sc88pro.msb000.pc101\tBrightness\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t100",
    "roland.vsc32.sc88.msb000.pc101\tBrightness\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t100",
    "roland.vsc32.sc55.msb000.pc101\tBrightness\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t100",
    "roland.vsc32.sc88pro.msb001.pc101\tShining Star\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t100",
    "roland.vsc32.sc88pro.msb002.pc101\tOB Stab\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t100",
    "roland.vsc32.sc88pro.msb008.pc101\tOrg Bell\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t100",
    "roland.vsc32.sc88pro.msb000.pc102\tGoblin\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t101",
    "roland.vsc32.sc88.msb000.pc102\tGoblin\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t101",
    "roland.vsc32.sc55.msb000.pc102\tGoblin\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t101",
    "roland.vsc32.sc88pro.msb001.pc102\tGoblinson\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t101",
    "roland.vsc32.sc88.msb001.pc102\tGoblinson\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t101",
    "roland.vsc32.sc88pro.msb002.pc102\t50's Sci-Fi\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t101",
    "roland.vsc32.sc88.msb002.pc102\t50's Sci-Fi\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t101",
    "roland.vsc32.sc88pro.msb003.pc102\tAbduction\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t101",
    "roland.vsc32.sc88pro.msb004.pc102\tAuhbient\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t101",
    "roland.vsc32.sc88pro.msb005.pc102\tLFO Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t5\t4\t101",
    "roland.vsc32.sc88pro.msb006.pc102\tRandom Str\tVSC 3.2 / SC-88Pro\tSynth SFX\t6\t4\t101",
    "roland.vsc32.sc88pro.msb007.pc102\tRandom Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t7\t4\t101",
    "roland.vsc32.sc88pro.msb008.pc102\tLowBirds Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t101",
    "roland.vsc32.sc88pro.msb009.pc102\tFalling Down\tVSC 3.2 / SC-88Pro\tSynth SFX\t9\t4\t101",
    "roland.vsc32.sc88pro.msb010.pc102\tLFO RAVE\tVSC 3.2 / SC-88Pro\tSynth SFX\t10\t4\t101",
    "roland.vsc32.sc88pro.msb011.pc102\tLFO Horror\tVSC 3.2 / SC-88Pro\tSynth SFX\t11\t4\t101",
    "roland.vsc32.sc88pro.msb012.pc102\tLFO Techno\tVSC 3.2 / SC-88Pro\tSynth SFX\t12\t4\t101",
    "roland.vsc32.sc88pro.msb013.pc102\tAlternative\tVSC 3.2 / SC-88Pro\tSynth SFX\t13\t4\t101",
    "roland.vsc32.sc88pro.msb014.pc102\tUFO FX\tVSC 3.2 / SC-88Pro\tSynth SFX\t14\t4\t101",
    "roland.vsc32.sc88pro.msb015.pc102\tGargle Man\tVSC 3.2 / SC-88Pro\tSynth SFX\t15\t4\t101",
    "roland.vsc32.sc88pro.msb016.pc102\tSweep FX\tVSC 3.2 / SC-88Pro\tSynth SFX\t16\t4\t101",
    "roland.vsc32.sc88pro.msb000.pc103\tEcho Drops\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t102",
    "roland.vsc32.sc88.msb000.pc103\tEcho Drops\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t102",
    "roland.vsc32.sc55.msb000.pc103\tEcho Drops\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t102",
    "roland.vsc32.sc88pro.msb001.pc103\tEcho Bell\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t102",
    "roland.vsc32.sc88.msb001.pc103\tEcho Bell\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t102",
    "roland.vsc32.sc55.msb001.pc103\tEcho Bell\tVSC 3.2 / SC-55\tSynth SFX\t1\t2\t102",
    "roland.vsc32.sc88pro.msb002.pc103\tEcho Pan\tVSC 3.2 / SC-88Pro\tSynth SFX\t2\t4\t102",
    "roland.vsc32.sc88.msb002.pc103\tEcho Pan\tVSC 3.2 / SC-88\tSynth SFX\t2\t3\t102",
    "roland.vsc32.sc55.msb002.pc103\tEcho Pan\tVSC 3.2 / SC-55\tSynth SFX\t2\t2\t102",
    "roland.vsc32.sc88pro.msb003.pc103\tEcho Pan 2\tVSC 3.2 / SC-88Pro\tSynth SFX\t3\t4\t102",
    "roland.vsc32.sc88.msb003.pc103\tEcho Pan 2\tVSC 3.2 / SC-88\tSynth SFX\t3\t3\t102",
    "roland.vsc32.sc88pro.msb004.pc103\tBig Panner\tVSC 3.2 / SC-88Pro\tSynth SFX\t4\t4\t102",
    "roland.vsc32.sc88.msb004.pc103\tBig Panner\tVSC 3.2 / SC-88\tSynth SFX\t4\t3\t102",
    "roland.vsc32.sc88pro.msb005.pc103\tReso Panner\tVSC 3.2 / SC-88Pro\tSynth SFX\t5\t4\t102",
    "roland.vsc32.sc88.msb005.pc103\tReso Panner\tVSC 3.2 / SC-88\tSynth SFX\t5\t3\t102",
    "roland.vsc32.sc88pro.msb006.pc103\tWater Piano\tVSC 3.2 / SC-88Pro\tSynth SFX\t6\t4\t102",
    "roland.vsc32.sc88.msb006.pc103\tWater Piano\tVSC 3.2 / SC-88\tSynth SFX\t6\t3\t102",
    "roland.vsc32.sc88pro.msb008.pc103\tPan Sequence\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t102",
    "roland.vsc32.sc88pro.msb009.pc103\tAqua\tVSC 3.2 / SC-88Pro\tSynth SFX\t9\t4\t102",
    "roland.vsc32.sc88pro.msb000.pc104\tStar Theme\tVSC 3.2 / SC-88Pro\tSynth SFX\t0\t4\t103",
    "roland.vsc32.sc88.msb000.pc104\tStar Theme\tVSC 3.2 / SC-88\tSynth SFX\t0\t3\t103",
    "roland.vsc32.sc55.msb000.pc104\tStar Theme\tVSC 3.2 / SC-55\tSynth SFX\t0\t2\t103",
    "roland.vsc32.sc88pro.msb001.pc104\tStar Theme 2\tVSC 3.2 / SC-88Pro\tSynth SFX\t1\t4\t103",
    "roland.vsc32.sc88.msb001.pc104\tStar Theme 2\tVSC 3.2 / SC-88\tSynth SFX\t1\t3\t103",
    "roland.vsc32.sc88pro.msb008.pc104\tDream Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t8\t4\t103",
    "roland.vsc32.sc88pro.msb009.pc104\tSilky Pad\tVSC 3.2 / SC-88Pro\tSynth SFX\t9\t4\t103",
    "roland.vsc32.sc88pro.msb016.pc104\tNew Century\tVSC 3.2 / SC-88Pro\tSynth SFX\t16\t4\t103",
    "roland.vsc32.sc88pro.msb017.pc104\t7th Atmos.\tVSC 3.2 / SC-88Pro\tSynth SFX\t17\t4\t103",
    "roland.vsc32.sc88pro.msb018.pc104\tGalaxy Way\tVSC 3.2 / SC-88Pro\tSynth SFX\t18\t4\t103",
    "roland.vsc32.sc88pro.msb000.pc105\tSitar\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t104",
    "roland.vsc32.sc88.msb000.pc105\tSitar\tVSC 3.2 / SC-88\tEthnic\t0\t3\t104",
    "roland.vsc32.sc55.msb000.pc105\tSitar\tVSC 3.2 / SC-55\tEthnic\t0\t2\t104",
    "roland.vsc32.sc88pro.msb001.pc105\tSitar 2\tVSC 3.2 / SC-88Pro\tEthnic\t1\t4\t104",
    "roland.vsc32.sc88.msb001.pc105\tSitar 2\tVSC 3.2 / SC-88\tEthnic\t1\t3\t104",
    "roland.vsc32.sc55.msb001.pc105\tSitar 2\tVSC 3.2 / SC-55\tEthnic\t1\t2\t104",
    "roland.vsc32.sc88pro.msb002.pc105\tDetune Sitar\tVSC 3.2 / SC-88Pro\tEthnic\t2\t4\t104",
    "roland.vsc32.sc88pro.msb003.pc105\tSitar 3\tVSC 3.2 / SC-88Pro\tEthnic\t3\t4\t104",
    "roland.vsc32.sc88pro.msb008.pc105\tTambra\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t104",
    "roland.vsc32.sc88.msb008.pc105\tTambra\tVSC 3.2 / SC-88\tEthnic\t8\t3\t104",
    "roland.vsc32.sc88pro.msb016.pc105\tTamboura\tVSC 3.2 / SC-88Pro\tEthnic\t16\t4\t104",
    "roland.vsc32.sc88.msb016.pc105\tTamboura\tVSC 3.2 / SC-88\tEthnic\t16\t3\t104",
    "roland.vsc32.sc88pro.msb000.pc106\tBanjo\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t105",
    "roland.vsc32.sc88.msb000.pc106\tBanjo\tVSC 3.2 / SC-88\tEthnic\t0\t3\t105",
    "roland.vsc32.sc55.msb000.pc106\tBanjo\tVSC 3.2 / SC-55\tEthnic\t0\t2\t105",
    "roland.vsc32.sc88pro.msb001.pc106\tMuted Banjo\tVSC 3.2 / SC-88Pro\tEthnic\t1\t4\t105",
    "roland.vsc32.sc88.msb001.pc106\tMuted Banjo\tVSC 3.2 / SC-88\tEthnic\t1\t3\t105",
    "roland.vsc32.sc88pro.msb008.pc106\tRabab\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t105",
    "roland.vsc32.sc88.msb008.pc106\tRabab\tVSC 3.2 / SC-88\tEthnic\t8\t3\t105",
    "roland.vsc32.sc88pro.msb009.pc106\tSan Xian\tVSC 3.2 / SC-88Pro\tEthnic\t9\t4\t105",
    "roland.vsc32.sc88pro.msb016.pc106\tGopichant\tVSC 3.2 / SC-88Pro\tEthnic\t16\t4\t105",
    "roland.vsc32.sc88.msb016.pc106\tGopichant\tVSC 3.2 / SC-88\tEthnic\t16\t3\t105",
    "roland.vsc32.sc88pro.msb024.pc106\tOud\tVSC 3.2 / SC-88Pro\tEthnic\t24\t4\t105",
    "roland.vsc32.sc88.msb024.pc106\tOud\tVSC 3.2 / SC-88\tEthnic\t24\t3\t105",
    "roland.vsc32.sc88pro.msb028.pc106\tOud+Strings\tVSC 3.2 / SC-88Pro\tEthnic\t28\t4\t105",
    "roland.vsc32.sc88pro.msb032.pc106\tPi Pa\tVSC 3.2 / SC-88Pro\tEthnic\t32\t4\t105",
    "roland.vsc32.sc88pro.msb000.pc107\tShamisen\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t106",
    "roland.vsc32.sc88.msb000.pc107\tShamisen\tVSC 3.2 / SC-88\tEthnic\t0\t3\t106",
    "roland.vsc32.sc55.msb000.pc107\tShamisen\tVSC 3.2 / SC-55\tEthnic\t0\t2\t106",
    "roland.vsc32.sc88pro.msb001.pc107\tTsugaru\tVSC 3.2 / SC-88Pro\tEthnic\t1\t4\t106",
    "roland.vsc32.sc88.msb001.pc107\tTsugaru\tVSC 3.2 / SC-88\tEthnic\t1\t3\t106",
    "roland.vsc32.sc88pro.msb008.pc107\tSyn Shamisen\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t106",
    "roland.vsc32.sc88pro.msb000.pc108\tKoto\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t107",
    "roland.vsc32.sc88.msb000.pc108\tKoto\tVSC 3.2 / SC-88\tEthnic\t0\t3\t107",
    "roland.vsc32.sc55.msb000.pc108\tKoto\tVSC 3.2 / SC-55\tEthnic\t0\t2\t107",
    "roland.vsc32.sc88pro.msb001.pc108\tGu Zheng\tVSC 3.2 / SC-88Pro\tEthnic\t1\t4\t107",
    "roland.vsc32.sc88pro.msb008.pc108\tTaisho Koto\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t107",
    "roland.vsc32.sc88.msb008.pc108\tTaisho Koto\tVSC 3.2 / SC-88\tEthnic\t8\t3\t107",
    "roland.vsc32.sc55.msb008.pc108\tTaisho Koto\tVSC 3.2 / SC-55\tEthnic\t8\t2\t107",
    "roland.vsc32.sc88pro.msb016.pc108\tKanoon\tVSC 3.2 / SC-88Pro\tEthnic\t16\t4\t107",
    "roland.vsc32.sc88.msb016.pc108\tKanoon\tVSC 3.2 / SC-88\tEthnic\t16\t3\t107",
    "roland.vsc32.sc88pro.msb019.pc108\tKanoon+Choir\tVSC 3.2 / SC-88Pro\tEthnic\t19\t4\t107",
    "roland.vsc32.sc88pro.msb024.pc108\tOct Harp\tVSC 3.2 / SC-88Pro\tEthnic\t24\t4\t107",
    "roland.vsc32.sc88pro.msb000.pc109\tKalimba\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t108",
    "roland.vsc32.sc88.msb000.pc109\tKalimba\tVSC 3.2 / SC-88\tEthnic\t0\t3\t108",
    "roland.vsc32.sc55.msb000.pc109\tKalimba\tVSC 3.2 / SC-55\tEthnic\t0\t2\t108",
    "roland.vsc32.sc88pro.msb008.pc109\tSanza\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t108",
    "roland.vsc32.sc88pro.msb000.pc110\tBag Pipe\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t109",
    "roland.vsc32.sc88.msb000.pc110\tBag Pipe\tVSC 3.2 / SC-88\tEthnic\t0\t3\t109",
    "roland.vsc32.sc55.msb000.pc110\tBag Pipe\tVSC 3.2 / SC-55\tEthnic\t0\t2\t109",
    "roland.vsc32.sc88pro.msb008.pc110\tDidgeridoo\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t109",
    "roland.vsc32.sc88pro.msb000.pc111\tFiddle\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t110",
    "roland.vsc32.sc88.msb000.pc111\tFiddle\tVSC 3.2 / SC-88\tEthnic\t0\t3\t110",
    "roland.vsc32.sc55.msb000.pc111\tFiddle\tVSC 3.2 / SC-55\tEthnic\t0\t2\t110",
    "roland.vsc32.sc88pro.msb008.pc111\tEr Hu\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t110",
    "roland.vsc32.sc88pro.msb009.pc111\tGao Hu\tVSC 3.2 / SC-88Pro\tEthnic\t9\t4\t110",
    "roland.vsc32.sc88pro.msb000.pc112\tShanai\tVSC 3.2 / SC-88Pro\tEthnic\t0\t4\t111",
    "roland.vsc32.sc88.msb000.pc112\tShanai\tVSC 3.2 / SC-88\tEthnic\t0\t3\t111",
    "roland.vsc32.sc55.msb000.pc112\tShanai\tVSC 3.2 / SC-55\tEthnic\t0\t2\t111",
    "roland.vsc32.sc88pro.msb001.pc112\tShannai 2\tVSC 3.2 / SC-88Pro\tEthnic\t1\t4\t111",
    "roland.vsc32.sc88.msb001.pc112\tShannai 2\tVSC 3.2 / SC-88\tEthnic\t1\t3\t111",
    "roland.vsc32.sc88pro.msb008.pc112\tPungi\tVSC 3.2 / SC-88Pro\tEthnic\t8\t4\t111",
    "roland.vsc32.sc88.msb008.pc112\tPungi\tVSC 3.2 / SC-88\tEthnic\t8\t3\t111",
    "roland.vsc32.sc88pro.msb016.pc112\tHichiriki\tVSC 3.2 / SC-88Pro\tEthnic\t16\t4\t111",
    "roland.vsc32.sc88.msb016.pc112\tHichiriki\tVSC 3.2 / SC-88\tEthnic\t16\t3\t111",
    "roland.vsc32.sc88pro.msb024.pc112\tMizmar\tVSC 3.2 / SC-88Pro\tEthnic\t24\t4\t111",
    "roland.vsc32.sc88pro.msb032.pc112\tSuona 1\tVSC 3.2 / SC-88Pro\tEthnic\t32\t4\t111",
    "roland.vsc32.sc88pro.msb033.pc112\tSuona 2\tVSC 3.2 / SC-88Pro\tEthnic\t33\t4\t111",
    "roland.vsc32.sc88pro.msb000.pc113\tTinkle Bell\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t112",
    "roland.vsc32.sc88.msb000.pc113\tTinkle Bell\tVSC 3.2 / SC-88\tPercussive\t0\t3\t112",
    "roland.vsc32.sc55.msb000.pc113\tTinkle Bell\tVSC 3.2 / SC-55\tPercussive\t0\t2\t112",
    "roland.vsc32.sc88pro.msb008.pc113\tBonang\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t112",
    "roland.vsc32.sc88.msb008.pc113\tBonang\tVSC 3.2 / SC-88\tPercussive\t8\t3\t112",
    "roland.vsc32.sc88pro.msb009.pc113\tGender\tVSC 3.2 / SC-88Pro\tPercussive\t9\t4\t112",
    "roland.vsc32.sc88.msb009.pc113\tGender\tVSC 3.2 / SC-88\tPercussive\t9\t3\t112",
    "roland.vsc32.sc88pro.msb010.pc113\tGamelan Gong\tVSC 3.2 / SC-88Pro\tPercussive\t10\t4\t112",
    "roland.vsc32.sc88.msb010.pc113\tGamelan Gong\tVSC 3.2 / SC-88\tPercussive\t10\t3\t112",
    "roland.vsc32.sc88pro.msb011.pc113\tSt.Gamelan\tVSC 3.2 / SC-88Pro\tPercussive\t11\t4\t112",
    "roland.vsc32.sc88.msb011.pc113\tSt.Gamelan\tVSC 3.2 / SC-88\tPercussive\t11\t3\t112",
    "roland.vsc32.sc88pro.msb012.pc113\tJang Gu\tVSC 3.2 / SC-88Pro\tPercussive\t12\t4\t112",
    "roland.vsc32.sc88pro.msb016.pc113\tRAMA Cymbal\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t112",
    "roland.vsc32.sc88.msb016.pc113\tRAMA Cymbal\tVSC 3.2 / SC-88\tPercussive\t16\t3\t112",
    "roland.vsc32.sc88pro.msb000.pc114\tAgogo\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t113",
    "roland.vsc32.sc88.msb000.pc114\tAgogo\tVSC 3.2 / SC-88\tPercussive\t0\t3\t113",
    "roland.vsc32.sc55.msb000.pc114\tAgogo\tVSC 3.2 / SC-55\tPercussive\t0\t2\t113",
    "roland.vsc32.sc88pro.msb008.pc114\tAtarigane\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t113",
    "roland.vsc32.sc88.msb008.pc114\tAtarigane\tVSC 3.2 / SC-88\tPercussive\t8\t3\t113",
    "roland.vsc32.sc88pro.msb016.pc114\tTambourine\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t113",
    "roland.vsc32.sc88pro.msb000.pc115\tSteel Drums\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t114",
    "roland.vsc32.sc88.msb000.pc115\tSteel Drums\tVSC 3.2 / SC-88\tPercussive\t0\t3\t114",
    "roland.vsc32.sc55.msb000.pc115\tSteel Drums\tVSC 3.2 / SC-55\tPercussive\t0\t2\t114",
    "roland.vsc32.sc88pro.msb001.pc115\tIsland Mlt\tVSC 3.2 / SC-88Pro\tPercussive\t1\t4\t114",
    "roland.vsc32.sc88pro.msb000.pc116\tWoodblock\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t115",
    "roland.vsc32.sc88.msb000.pc116\tWoodblock\tVSC 3.2 / SC-88\tPercussive\t0\t3\t115",
    "roland.vsc32.sc55.msb000.pc116\tWoodblock\tVSC 3.2 / SC-55\tPercussive\t0\t2\t115",
    "roland.vsc32.sc88pro.msb008.pc116\tCastanets\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t115",
    "roland.vsc32.sc88.msb008.pc116\tCastanets\tVSC 3.2 / SC-88\tPercussive\t8\t3\t115",
    "roland.vsc32.sc55.msb008.pc116\tCastanets\tVSC 3.2 / SC-55\tPercussive\t8\t2\t115",
    "roland.vsc32.sc88pro.msb016.pc116\tAngklung\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t115",
    "roland.vsc32.sc88pro.msb017.pc116\tAngkl Rhythm\tVSC 3.2 / SC-88Pro\tPercussive\t17\t4\t115",
    "roland.vsc32.sc88pro.msb024.pc116\tFinger Snaps\tVSC 3.2 / SC-88Pro\tPercussive\t24\t4\t115",
    "roland.vsc32.sc88pro.msb032.pc116\t909 HandClap\tVSC 3.2 / SC-88Pro\tPercussive\t32\t4\t115",
    "roland.vsc32.sc88pro.msb000.pc117\tTaiko\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t116",
    "roland.vsc32.sc88.msb000.pc117\tTaiko\tVSC 3.2 / SC-88\tPercussive\t0\t3\t116",
    "roland.vsc32.sc55.msb000.pc117\tTaiko\tVSC 3.2 / SC-55\tPercussive\t0\t2\t116",
    "roland.vsc32.sc88pro.msb001.pc117\tSmall Taiko\tVSC 3.2 / SC-88Pro\tPercussive\t1\t4\t116",
    "roland.vsc32.sc88pro.msb008.pc117\tConcert BD\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t116",
    "roland.vsc32.sc88.msb008.pc117\tConcert BD\tVSC 3.2 / SC-88\tPercussive\t8\t3\t116",
    "roland.vsc32.sc55.msb008.pc117\tConcert BD\tVSC 3.2 / SC-55\tPercussive\t8\t2\t116",
    "roland.vsc32.sc88pro.msb016.pc117\tJungle BD\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t116",
    "roland.vsc32.sc88pro.msb017.pc117\tTechno BD\tVSC 3.2 / SC-88Pro\tPercussive\t17\t4\t116",
    "roland.vsc32.sc88pro.msb018.pc117\tBounce\tVSC 3.2 / SC-88Pro\tPercussive\t18\t4\t116",
    "roland.vsc32.sc88pro.msb000.pc118\tMelo. Tom 1\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t117",
    "roland.vsc32.sc88.msb000.pc118\tMelo. Tom 1\tVSC 3.2 / SC-88\tPercussive\t0\t3\t117",
    "roland.vsc32.sc55.msb000.pc118\tMelo. Tom 1\tVSC 3.2 / SC-55\tPercussive\t0\t2\t117",
    "roland.vsc32.sc88pro.msb001.pc118\tReal Tom\tVSC 3.2 / SC-88Pro\tPercussive\t1\t4\t117",
    "roland.vsc32.sc88.msb001.pc118\tReal Tom\tVSC 3.2 / SC-88\tPercussive\t1\t3\t117",
    "roland.vsc32.sc88pro.msb008.pc118\tMelo. Tom 2\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t117",
    "roland.vsc32.sc88.msb008.pc118\tMelo. Tom 2\tVSC 3.2 / SC-88\tPercussive\t8\t3\t117",
    "roland.vsc32.sc55.msb008.pc118\tMelo. Tom 2\tVSC 3.2 / SC-55\tPercussive\t8\t2\t117",
    "roland.vsc32.sc88pro.msb009.pc118\tRock Tom\tVSC 3.2 / SC-88Pro\tPercussive\t9\t4\t117",
    "roland.vsc32.sc88.msb009.pc118\tRock Tom\tVSC 3.2 / SC-88\tPercussive\t9\t3\t117",
    "roland.vsc32.sc88pro.msb016.pc118\tRash SD\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t117",
    "roland.vsc32.sc88pro.msb017.pc118\tHouse SD\tVSC 3.2 / SC-88Pro\tPercussive\t17\t4\t117",
    "roland.vsc32.sc88pro.msb018.pc118\tJungle SD\tVSC 3.2 / SC-88Pro\tPercussive\t18\t4\t117",
    "roland.vsc32.sc88pro.msb019.pc118\t909 SD\tVSC 3.2 / SC-88Pro\tPercussive\t19\t4\t117",
    "roland.vsc32.sc88pro.msb000.pc119\tSynth Drum\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t118",
    "roland.vsc32.sc88.msb000.pc119\tSynth Drum\tVSC 3.2 / SC-88\tPercussive\t0\t3\t118",
    "roland.vsc32.sc55.msb000.pc119\tSynth Drum\tVSC 3.2 / SC-55\tPercussive\t0\t2\t118",
    "roland.vsc32.sc88pro.msb008.pc119\t808 Tom\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t118",
    "roland.vsc32.sc88.msb008.pc119\t808 Tom\tVSC 3.2 / SC-88\tPercussive\t8\t3\t118",
    "roland.vsc32.sc55.msb008.pc119\t808 Tom\tVSC 3.2 / SC-55\tPercussive\t8\t2\t118",
    "roland.vsc32.sc88pro.msb009.pc119\tElec Perc\tVSC 3.2 / SC-88Pro\tPercussive\t9\t4\t118",
    "roland.vsc32.sc88.msb009.pc119\tElec Perc\tVSC 3.2 / SC-88\tPercussive\t9\t3\t118",
    "roland.vsc32.sc55.msb009.pc119\tElec Perc\tVSC 3.2 / SC-55\tPercussive\t9\t2\t118",
    "roland.vsc32.sc88pro.msb010.pc119\tSine Perc.\tVSC 3.2 / SC-88Pro\tPercussive\t10\t4\t118",
    "roland.vsc32.sc88pro.msb011.pc119\t606 Tom\tVSC 3.2 / SC-88Pro\tPercussive\t11\t4\t118",
    "roland.vsc32.sc88pro.msb012.pc119\t909 Tom\tVSC 3.2 / SC-88Pro\tPercussive\t12\t4\t118",
    "roland.vsc32.sc88pro.msb000.pc120\tReverse Cym.\tVSC 3.2 / SC-88Pro\tPercussive\t0\t4\t119",
    "roland.vsc32.sc88.msb000.pc120\tReverse Cym.\tVSC 3.2 / SC-88\tPercussive\t0\t3\t119",
    "roland.vsc32.sc55.msb000.pc120\tReverse Cym.\tVSC 3.2 / SC-55\tPercussive\t0\t2\t119",
    "roland.vsc32.sc88pro.msb001.pc120\tReverse Cym2\tVSC 3.2 / SC-88Pro\tPercussive\t1\t4\t119",
    "roland.vsc32.sc88.msb001.pc120\tReverse Cym2\tVSC 3.2 / SC-88\tPercussive\t1\t3\t119",
    "roland.vsc32.sc88pro.msb002.pc120\tReverse Cym3\tVSC 3.2 / SC-88Pro\tPercussive\t2\t4\t119",
    "roland.vsc32.sc88pro.msb008.pc120\tRev.Snare 1\tVSC 3.2 / SC-88Pro\tPercussive\t8\t4\t119",
    "roland.vsc32.sc88.msb008.pc120\tRev.Snare 1\tVSC 3.2 / SC-88\tPercussive\t8\t3\t119",
    "roland.vsc32.sc88pro.msb009.pc120\tRev.Snare 2\tVSC 3.2 / SC-88Pro\tPercussive\t9\t4\t119",
    "roland.vsc32.sc88.msb009.pc120\tRev.Snare 2\tVSC 3.2 / SC-88\tPercussive\t9\t3\t119",
    "roland.vsc32.sc88pro.msb016.pc120\tRev.Kick 1\tVSC 3.2 / SC-88Pro\tPercussive\t16\t4\t119",
    "roland.vsc32.sc88.msb016.pc120\tRev.Kick 1\tVSC 3.2 / SC-88\tPercussive\t16\t3\t119",
    "roland.vsc32.sc88pro.msb017.pc120\tRev.ConBD\tVSC 3.2 / SC-88Pro\tPercussive\t17\t4\t119",
    "roland.vsc32.sc88.msb017.pc120\tRev.ConBD\tVSC 3.2 / SC-88\tPercussive\t17\t3\t119",
    "roland.vsc32.sc88pro.msb024.pc120\tRev.Tom 1\tVSC 3.2 / SC-88Pro\tPercussive\t24\t4\t119",
    "roland.vsc32.sc88.msb024.pc120\tRev.Tom 1\tVSC 3.2 / SC-88\tPercussive\t24\t3\t119",
    "roland.vsc32.sc88pro.msb025.pc120\tRev.Tom 2\tVSC 3.2 / SC-88Pro\tPercussive\t25\t4\t119",
    "roland.vsc32.sc88.msb025.pc120\tRev.Tom 2\tVSC 3.2 / SC-88\tPercussive\t25\t3\t119",
    "roland.vsc32.sc88pro.msb000.pc121\tGt.FretNoise\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t120",
    "roland.vsc32.sc88.msb000.pc121\tGt.FretNoise\tVSC 3.2 / SC-88\tSFX\t0\t3\t120",
    "roland.vsc32.sc55.msb000.pc121\tGt.FretNoise\tVSC 3.2 / SC-55\tSFX\t0\t2\t120",
    "roland.vsc32.sc88pro.msb001.pc121\tGt.Cut Noise\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t120",
    "roland.vsc32.sc88.msb001.pc121\tGt.Cut Noise\tVSC 3.2 / SC-88\tSFX\t1\t3\t120",
    "roland.vsc32.sc55.msb001.pc121\tGt.Cut Noise\tVSC 3.2 / SC-55\tSFX\t1\t2\t120",
    "roland.vsc32.sc88pro.msb002.pc121\tString Slap\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t120",
    "roland.vsc32.sc88.msb002.pc121\tString Slap\tVSC 3.2 / SC-88\tSFX\t2\t3\t120",
    "roland.vsc32.sc55.msb002.pc121\tString Slap\tVSC 3.2 / SC-55\tSFX\t2\t2\t120",
    "roland.vsc32.sc88pro.msb003.pc121\tGt.CutNoise2\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t120",
    "roland.vsc32.sc88.msb003.pc121\tGt.CutNoise2\tVSC 3.2 / SC-88\tSFX\t3\t3\t120",
    "roland.vsc32.sc88pro.msb004.pc121\tDist.CutNoiz\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t120",
    "roland.vsc32.sc88.msb004.pc121\tDist.CutNoiz\tVSC 3.2 / SC-88\tSFX\t4\t3\t120",
    "roland.vsc32.sc88pro.msb005.pc121\tBass Slide\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t120",
    "roland.vsc32.sc88.msb005.pc121\tBass Slide\tVSC 3.2 / SC-88\tSFX\t5\t3\t120",
    "roland.vsc32.sc88pro.msb006.pc121\tPick Scrape\tVSC 3.2 / SC-88Pro\tSFX\t6\t4\t120",
    "roland.vsc32.sc88.msb006.pc121\tPick Scrape\tVSC 3.2 / SC-88\tSFX\t6\t3\t120",
    "roland.vsc32.sc88pro.msb008.pc121\tGt. FX Menu\tVSC 3.2 / SC-88Pro\tSFX\t8\t4\t120",
    "roland.vsc32.sc88pro.msb009.pc121\tBartok Pizz.\tVSC 3.2 / SC-88Pro\tSFX\t9\t4\t120",
    "roland.vsc32.sc88pro.msb010.pc121\tGuitar Slap\tVSC 3.2 / SC-88Pro\tSFX\t10\t4\t120",
    "roland.vsc32.sc88pro.msb011.pc121\tChord Stroke\tVSC 3.2 / SC-88Pro\tSFX\t11\t4\t120",
    "roland.vsc32.sc88pro.msb012.pc121\tBiwa Stroke\tVSC 3.2 / SC-88Pro\tSFX\t12\t4\t120",
    "roland.vsc32.sc88pro.msb013.pc121\tBiwa Tremolo\tVSC 3.2 / SC-88Pro\tSFX\t13\t4\t120",
    "roland.vsc32.sc88pro.msb000.pc122\tBreath Noise\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t121",
    "roland.vsc32.sc88.msb000.pc122\tBreath Noise\tVSC 3.2 / SC-88\tSFX\t0\t3\t121",
    "roland.vsc32.sc55.msb000.pc122\tBreath Noise\tVSC 3.2 / SC-55\tSFX\t0\t2\t121",
    "roland.vsc32.sc88pro.msb001.pc122\tFl.Key Click\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t121",
    "roland.vsc32.sc88.msb001.pc122\tFl.Key Click\tVSC 3.2 / SC-88\tSFX\t1\t3\t121",
    "roland.vsc32.sc55.msb001.pc122\tFl.Key Click\tVSC 3.2 / SC-55\tSFX\t1\t2\t121",
    "roland.vsc32.sc88pro.msb000.pc123\tSeashore\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t122",
    "roland.vsc32.sc88.msb000.pc123\tSeashore\tVSC 3.2 / SC-88\tSFX\t0\t3\t122",
    "roland.vsc32.sc55.msb000.pc123\tSeashore\tVSC 3.2 / SC-55\tSFX\t0\t2\t122",
    "roland.vsc32.sc88pro.msb001.pc123\tRain\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t122",
    "roland.vsc32.sc88.msb001.pc123\tRain\tVSC 3.2 / SC-88\tSFX\t1\t3\t122",
    "roland.vsc32.sc55.msb001.pc123\tRain\tVSC 3.2 / SC-55\tSFX\t1\t2\t122",
    "roland.vsc32.sc88pro.msb002.pc123\tThunder\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t122",
    "roland.vsc32.sc88.msb002.pc123\tThunder\tVSC 3.2 / SC-88\tSFX\t2\t3\t122",
    "roland.vsc32.sc55.msb002.pc123\tThunder\tVSC 3.2 / SC-55\tSFX\t2\t2\t122",
    "roland.vsc32.sc88pro.msb003.pc123\tWind\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t122",
    "roland.vsc32.sc88.msb003.pc123\tWind\tVSC 3.2 / SC-88\tSFX\t3\t3\t122",
    "roland.vsc32.sc55.msb003.pc123\tWind\tVSC 3.2 / SC-55\tSFX\t3\t2\t122",
    "roland.vsc32.sc88pro.msb004.pc123\tStream\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t122",
    "roland.vsc32.sc88.msb004.pc123\tStream\tVSC 3.2 / SC-88\tSFX\t4\t3\t122",
    "roland.vsc32.sc55.msb004.pc123\tStream\tVSC 3.2 / SC-55\tSFX\t4\t2\t122",
    "roland.vsc32.sc88pro.msb005.pc123\tBubble\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t122",
    "roland.vsc32.sc88.msb005.pc123\tBubble\tVSC 3.2 / SC-88\tSFX\t5\t3\t122",
    "roland.vsc32.sc88pro.msb006.pc123\tWind 2\tVSC 3.2 / SC-88Pro\tSFX\t6\t4\t122",
    "roland.vsc32.sc88pro.msb016.pc123\tPink Noise\tVSC 3.2 / SC-88Pro\tSFX\t16\t4\t122",
    "roland.vsc32.sc88pro.msb017.pc123\tWhite Noise\tVSC 3.2 / SC-88Pro\tSFX\t17\t4\t122",
    "roland.vsc32.sc88pro.msb000.pc124\tBird\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t123",
    "roland.vsc32.sc88.msb000.pc124\tBird\tVSC 3.2 / SC-88\tSFX\t0\t3\t123",
    "roland.vsc32.sc55.msb000.pc124\tBird\tVSC 3.2 / SC-55\tSFX\t0\t2\t123",
    "roland.vsc32.sc88pro.msb001.pc124\tDog\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t123",
    "roland.vsc32.sc88.msb001.pc124\tDog\tVSC 3.2 / SC-88\tSFX\t1\t3\t123",
    "roland.vsc32.sc55.msb001.pc124\tDog\tVSC 3.2 / SC-55\tSFX\t1\t2\t123",
    "roland.vsc32.sc88pro.msb002.pc124\tHorse-Gallop\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t123",
    "roland.vsc32.sc88.msb002.pc124\tHorse-Gallop\tVSC 3.2 / SC-88\tSFX\t2\t3\t123",
    "roland.vsc32.sc55.msb002.pc124\tHorse-Gallop\tVSC 3.2 / SC-55\tSFX\t2\t2\t123",
    "roland.vsc32.sc88pro.msb003.pc124\tBird 2\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t123",
    "roland.vsc32.sc88.msb003.pc124\tBird 2\tVSC 3.2 / SC-88\tSFX\t3\t3\t123",
    "roland.vsc32.sc55.msb003.pc124\tBird 2\tVSC 3.2 / SC-55\tSFX\t3\t2\t123",
    "roland.vsc32.sc88pro.msb004.pc124\tKitty\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t123",
    "roland.vsc32.sc88.msb004.pc124\tKitty\tVSC 3.2 / SC-88\tSFX\t4\t3\t123",
    "roland.vsc32.sc88pro.msb005.pc124\tGrowl\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t123",
    "roland.vsc32.sc88.msb005.pc124\tGrowl\tVSC 3.2 / SC-88\tSFX\t5\t3\t123",
    "roland.vsc32.sc88pro.msb000.pc125\tTelephone 1\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t124",
    "roland.vsc32.sc88.msb000.pc125\tTelephone 1\tVSC 3.2 / SC-88\tSFX\t0\t3\t124",
    "roland.vsc32.sc55.msb000.pc125\tTelephone 1\tVSC 3.2 / SC-55\tSFX\t0\t2\t124",
    "roland.vsc32.sc88pro.msb001.pc125\tTelephone 2\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t124",
    "roland.vsc32.sc88.msb001.pc125\tTelephone 2\tVSC 3.2 / SC-88\tSFX\t1\t3\t124",
    "roland.vsc32.sc55.msb001.pc125\tTelephone 2\tVSC 3.2 / SC-55\tSFX\t1\t2\t124",
    "roland.vsc32.sc88pro.msb002.pc125\tDoorCreaking\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t124",
    "roland.vsc32.sc88.msb002.pc125\tDoorCreaking\tVSC 3.2 / SC-88\tSFX\t2\t3\t124",
    "roland.vsc32.sc55.msb002.pc125\tDoorCreaking\tVSC 3.2 / SC-55\tSFX\t2\t2\t124",
    "roland.vsc32.sc88pro.msb003.pc125\tDoor\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t124",
    "roland.vsc32.sc88.msb003.pc125\tDoor\tVSC 3.2 / SC-88\tSFX\t3\t3\t124",
    "roland.vsc32.sc55.msb003.pc125\tDoor\tVSC 3.2 / SC-55\tSFX\t3\t2\t124",
    "roland.vsc32.sc88pro.msb004.pc125\tScratch\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t124",
    "roland.vsc32.sc88.msb004.pc125\tScratch\tVSC 3.2 / SC-88\tSFX\t4\t3\t124",
    "roland.vsc32.sc55.msb004.pc125\tScratch\tVSC 3.2 / SC-55\tSFX\t4\t2\t124",
    "roland.vsc32.sc88pro.msb005.pc125\tWind Chimes\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t124",
    "roland.vsc32.sc88.msb005.pc125\tWind Chimes\tVSC 3.2 / SC-88\tSFX\t5\t3\t124",
    "roland.vsc32.sc88pro.msb007.pc125\tScratch 2\tVSC 3.2 / SC-88Pro\tSFX\t7\t4\t124",
    "roland.vsc32.sc88.msb007.pc125\tScratch 2\tVSC 3.2 / SC-88\tSFX\t7\t3\t124",
    "roland.vsc32.sc88pro.msb008.pc125\tScratchKey\tVSC 3.2 / SC-88Pro\tSFX\t8\t4\t124",
    "roland.vsc32.sc88pro.msb009.pc125\tTapeRewind\tVSC 3.2 / SC-88Pro\tSFX\t9\t4\t124",
    "roland.vsc32.sc88pro.msb010.pc125\tPhono Noise\tVSC 3.2 / SC-88Pro\tSFX\t10\t4\t124",
    "roland.vsc32.sc88pro.msb011.pc125\tMC-500 Beep\tVSC 3.2 / SC-88Pro\tSFX\t11\t4\t124",
    "roland.vsc32.sc88pro.msb000.pc126\tHelicopter\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t125",
    "roland.vsc32.sc88.msb000.pc126\tHelicopter\tVSC 3.2 / SC-88\tSFX\t0\t3\t125",
    "roland.vsc32.sc55.msb000.pc126\tHelicopter\tVSC 3.2 / SC-55\tSFX\t0\t2\t125",
    "roland.vsc32.sc88pro.msb001.pc126\tCar-Engine\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t125",
    "roland.vsc32.sc88.msb001.pc126\tCar-Engine\tVSC 3.2 / SC-88\tSFX\t1\t3\t125",
    "roland.vsc32.sc55.msb001.pc126\tCar-Engine\tVSC 3.2 / SC-55\tSFX\t1\t2\t125",
    "roland.vsc32.sc88pro.msb002.pc126\tCar-Stop\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t125",
    "roland.vsc32.sc88.msb002.pc126\tCar-Stop\tVSC 3.2 / SC-88\tSFX\t2\t3\t125",
    "roland.vsc32.sc55.msb002.pc126\tCar-Stop\tVSC 3.2 / SC-55\tSFX\t2\t2\t125",
    "roland.vsc32.sc88pro.msb003.pc126\tCar-Pass\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t125",
    "roland.vsc32.sc88.msb003.pc126\tCar-Pass\tVSC 3.2 / SC-88\tSFX\t3\t3\t125",
    "roland.vsc32.sc55.msb003.pc126\tCar-Pass\tVSC 3.2 / SC-55\tSFX\t3\t2\t125",
    "roland.vsc32.sc88pro.msb004.pc126\tCar-Crash\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t125",
    "roland.vsc32.sc88.msb004.pc126\tCar-Crash\tVSC 3.2 / SC-88\tSFX\t4\t3\t125",
    "roland.vsc32.sc55.msb004.pc126\tCar-Crash\tVSC 3.2 / SC-55\tSFX\t4\t2\t125",
    "roland.vsc32.sc88pro.msb005.pc126\tSiren\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t125",
    "roland.vsc32.sc88.msb005.pc126\tSiren\tVSC 3.2 / SC-88\tSFX\t5\t3\t125",
    "roland.vsc32.sc88pro.msb006.pc126\tTrain\tVSC 3.2 / SC-88Pro\tSFX\t6\t4\t125",
    "roland.vsc32.sc88.msb006.pc126\tTrain\tVSC 3.2 / SC-88\tSFX\t6\t3\t125",
    "roland.vsc32.sc55.msb006.pc126\tTrain\tVSC 3.2 / SC-55\tSFX\t6\t2\t125",
    "roland.vsc32.sc88pro.msb007.pc126\tJetplane\tVSC 3.2 / SC-88Pro\tSFX\t7\t4\t125",
    "roland.vsc32.sc88.msb007.pc126\tJetplane\tVSC 3.2 / SC-88\tSFX\t7\t3\t125",
    "roland.vsc32.sc55.msb007.pc126\tJetplane\tVSC 3.2 / SC-55\tSFX\t7\t2\t125",
    "roland.vsc32.sc88pro.msb008.pc126\tStarship\tVSC 3.2 / SC-88Pro\tSFX\t8\t4\t125",
    "roland.vsc32.sc88.msb008.pc126\tStarship\tVSC 3.2 / SC-88\tSFX\t8\t3\t125",
    "roland.vsc32.sc55.msb008.pc126\tStarship\tVSC 3.2 / SC-55\tSFX\t8\t2\t125",
    "roland.vsc32.sc88pro.msb009.pc126\tBurst Noise\tVSC 3.2 / SC-88Pro\tSFX\t9\t4\t125",
    "roland.vsc32.sc88.msb009.pc126\tBurst Noise\tVSC 3.2 / SC-88\tSFX\t9\t3\t125",
    "roland.vsc32.sc55.msb009.pc126\tBurst Noise\tVSC 3.2 / SC-55\tSFX\t9\t2\t125",
    "roland.vsc32.sc88pro.msb010.pc126\tCalculating\tVSC 3.2 / SC-88Pro\tSFX\t10\t4\t125",
    "roland.vsc32.sc88pro.msb011.pc126\tPerc. Bang\tVSC 3.2 / SC-88Pro\tSFX\t11\t4\t125",
    "roland.vsc32.sc88pro.msb000.pc127\tApplause\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t126",
    "roland.vsc32.sc88.msb000.pc127\tApplause\tVSC 3.2 / SC-88\tSFX\t0\t3\t126",
    "roland.vsc32.sc55.msb000.pc127\tApplause\tVSC 3.2 / SC-55\tSFX\t0\t2\t126",
    "roland.vsc32.sc88pro.msb001.pc127\tLaughing\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t126",
    "roland.vsc32.sc88.msb001.pc127\tLaughing\tVSC 3.2 / SC-88\tSFX\t1\t3\t126",
    "roland.vsc32.sc55.msb001.pc127\tLaughing\tVSC 3.2 / SC-55\tSFX\t1\t2\t126",
    "roland.vsc32.sc88pro.msb002.pc127\tScreaming\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t126",
    "roland.vsc32.sc88.msb002.pc127\tScreaming\tVSC 3.2 / SC-88\tSFX\t2\t3\t126",
    "roland.vsc32.sc55.msb002.pc127\tScreaming\tVSC 3.2 / SC-55\tSFX\t2\t2\t126",
    "roland.vsc32.sc88pro.msb003.pc127\tPunch\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t126",
    "roland.vsc32.sc88.msb003.pc127\tPunch\tVSC 3.2 / SC-88\tSFX\t3\t3\t126",
    "roland.vsc32.sc55.msb003.pc127\tPunch\tVSC 3.2 / SC-55\tSFX\t3\t2\t126",
    "roland.vsc32.sc88pro.msb004.pc127\tHeart Beat\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t126",
    "roland.vsc32.sc88.msb004.pc127\tHeart Beat\tVSC 3.2 / SC-88\tSFX\t4\t3\t126",
    "roland.vsc32.sc55.msb004.pc127\tHeart Beat\tVSC 3.2 / SC-55\tSFX\t4\t2\t126",
    "roland.vsc32.sc88pro.msb005.pc127\tFootsteps\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t126",
    "roland.vsc32.sc88.msb005.pc127\tFootsteps\tVSC 3.2 / SC-88\tSFX\t5\t3\t126",
    "roland.vsc32.sc88pro.msb006.pc127\tApplause 2\tVSC 3.2 / SC-88Pro\tSFX\t6\t4\t126",
    "roland.vsc32.sc88.msb006.pc127\tApplause 2\tVSC 3.2 / SC-88\tSFX\t6\t3\t126",
    "roland.vsc32.sc88pro.msb007.pc127\tSmall Club\tVSC 3.2 / SC-88Pro\tSFX\t7\t4\t126",
    "roland.vsc32.sc88pro.msb008.pc127\tApplauseWave\tVSC 3.2 / SC-88Pro\tSFX\t8\t4\t126",
    "roland.vsc32.sc88pro.msb016.pc127\tVoice One\tVSC 3.2 / SC-88Pro\tSFX\t16\t4\t126",
    "roland.vsc32.sc88pro.msb017.pc127\tVoice Two\tVSC 3.2 / SC-88Pro\tSFX\t17\t4\t126",
    "roland.vsc32.sc88pro.msb018.pc127\tVoice Three\tVSC 3.2 / SC-88Pro\tSFX\t18\t4\t126",
    "roland.vsc32.sc88pro.msb019.pc127\tVoice Tah\tVSC 3.2 / SC-88Pro\tSFX\t19\t4\t126",
    "roland.vsc32.sc88pro.msb020.pc127\tVoice Whey\tVSC 3.2 / SC-88Pro\tSFX\t20\t4\t126",
    "roland.vsc32.sc88pro.msb000.pc128\tGun Shot\tVSC 3.2 / SC-88Pro\tSFX\t0\t4\t127",
    "roland.vsc32.sc88.msb000.pc128\tGun Shot\tVSC 3.2 / SC-88\tSFX\t0\t3\t127",
    "roland.vsc32.sc55.msb000.pc128\tGun Shot\tVSC 3.2 / SC-55\tSFX\t0\t2\t127",
    "roland.vsc32.sc88pro.msb001.pc128\tMachine Gun\tVSC 3.2 / SC-88Pro\tSFX\t1\t4\t127",
    "roland.vsc32.sc88.msb001.pc128\tMachine Gun\tVSC 3.2 / SC-88\tSFX\t1\t3\t127",
    "roland.vsc32.sc55.msb001.pc128\tMachine Gun\tVSC 3.2 / SC-55\tSFX\t1\t2\t127",
    "roland.vsc32.sc88pro.msb002.pc128\tLasergun\tVSC 3.2 / SC-88Pro\tSFX\t2\t4\t127",
    "roland.vsc32.sc88.msb002.pc128\tLasergun\tVSC 3.2 / SC-88\tSFX\t2\t3\t127",
    "roland.vsc32.sc55.msb002.pc128\tLasergun\tVSC 3.2 / SC-55\tSFX\t2\t2\t127",
    "roland.vsc32.sc88pro.msb003.pc128\tExplosion\tVSC 3.2 / SC-88Pro\tSFX\t3\t4\t127",
    "roland.vsc32.sc88.msb003.pc128\tExplosion\tVSC 3.2 / SC-88\tSFX\t3\t3\t127",
    "roland.vsc32.sc55.msb003.pc128\tExplosion\tVSC 3.2 / SC-55\tSFX\t3\t2\t127",
    "roland.vsc32.sc88pro.msb004.pc128\tEruption\tVSC 3.2 / SC-88Pro\tSFX\t4\t4\t127",
    "roland.vsc32.sc88pro.msb005.pc128\tBig Shot\tVSC 3.2 / SC-88Pro\tSFX\t5\t4\t127",
    "roland.vsc32.sc88pro.msb127.pc001\tAcou Piano 1\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t0",
    "roland.vsc32.sc88.msb127.pc001\tAcou Piano 1\tVSC 3.2 / SC-88\tPiano\t127\t3\t0",
    "roland.vsc32.sc55.msb127.pc001\tAcou Piano 1\tVSC 3.2 / SC-55\tPiano\t127\t2\t0",
    "roland.vsc32.sc88pro.msb127.pc002\tAcou Piano 2\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t1",
    "roland.vsc32.sc88.msb127.pc002\tAcou Piano 2\tVSC 3.2 / SC-88\tPiano\t127\t3\t1",
    "roland.vsc32.sc55.msb127.pc002\tAcou Piano 2\tVSC 3.2 / SC-55\tPiano\t127\t2\t1",
    "roland.vsc32.sc88pro.msb127.pc003\tAcou Piano 3\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t2",
    "roland.vsc32.sc88.msb127.pc003\tAcou Piano 3\tVSC 3.2 / SC-88\tPiano\t127\t3\t2",
    "roland.vsc32.sc55.msb127.pc003\tAcou Piano 3\tVSC 3.2 / SC-55\tPiano\t127\t2\t2",
    "roland.vsc32.sc88pro.msb127.pc004\tElec Piano 1\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t3",
    "roland.vsc32.sc88.msb127.pc004\tElec Piano 1\tVSC 3.2 / SC-88\tPiano\t127\t3\t3",
    "roland.vsc32.sc55.msb127.pc004\tElec Piano 1\tVSC 3.2 / SC-55\tPiano\t127\t2\t3",
    "roland.vsc32.sc88pro.msb127.pc005\tElec Piano 2\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t4",
    "roland.vsc32.sc88.msb127.pc005\tElec Piano 2\tVSC 3.2 / SC-88\tPiano\t127\t3\t4",
    "roland.vsc32.sc55.msb127.pc005\tElec Piano 2\tVSC 3.2 / SC-55\tPiano\t127\t2\t4",
    "roland.vsc32.sc88pro.msb127.pc006\tElec Piano 3\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t5",
    "roland.vsc32.sc88.msb127.pc006\tElec Piano 3\tVSC 3.2 / SC-88\tPiano\t127\t3\t5",
    "roland.vsc32.sc55.msb127.pc006\tElec Piano 3\tVSC 3.2 / SC-55\tPiano\t127\t2\t5",
    "roland.vsc32.sc88pro.msb127.pc007\tElec Piano 4\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t6",
    "roland.vsc32.sc88.msb127.pc007\tElec Piano 4\tVSC 3.2 / SC-88\tPiano\t127\t3\t6",
    "roland.vsc32.sc55.msb127.pc007\tElec Piano 4\tVSC 3.2 / SC-55\tPiano\t127\t2\t6",
    "roland.vsc32.sc88pro.msb127.pc008\tHonkytonk\tVSC 3.2 / SC-88Pro\tPiano\t127\t4\t7",
    "roland.vsc32.sc88.msb127.pc008\tHonkytonk\tVSC 3.2 / SC-88\tPiano\t127\t3\t7",
    "roland.vsc32.sc55.msb127.pc008\tHonkytonk\tVSC 3.2 / SC-55\tPiano\t127\t2\t7",
    "roland.vsc32.sc88pro.msb127.pc009\tElec Org 1\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t8",
    "roland.vsc32.sc88.msb127.pc009\tElec Org 1\tVSC 3.2 / SC-88\tOrgan\t127\t3\t8",
    "roland.vsc32.sc55.msb127.pc009\tElec Org 1\tVSC 3.2 / SC-55\tOrgan\t127\t2\t8",
    "roland.vsc32.sc88pro.msb127.pc010\tElec Org 2\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t9",
    "roland.vsc32.sc88.msb127.pc010\tElec Org 2\tVSC 3.2 / SC-88\tOrgan\t127\t3\t9",
    "roland.vsc32.sc55.msb127.pc010\tElec Org 2\tVSC 3.2 / SC-55\tOrgan\t127\t2\t9",
    "roland.vsc32.sc88pro.msb127.pc011\tElec Org 3\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t10",
    "roland.vsc32.sc88.msb127.pc011\tElec Org 3\tVSC 3.2 / SC-88\tOrgan\t127\t3\t10",
    "roland.vsc32.sc55.msb127.pc011\tElec Org 3\tVSC 3.2 / SC-55\tOrgan\t127\t2\t10",
    "roland.vsc32.sc88pro.msb127.pc012\tElec Org 4\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t11",
    "roland.vsc32.sc88.msb127.pc012\tElec Org 4\tVSC 3.2 / SC-88\tOrgan\t127\t3\t11",
    "roland.vsc32.sc55.msb127.pc012\tElec Org 4\tVSC 3.2 / SC-55\tOrgan\t127\t2\t11",
    "roland.vsc32.sc88pro.msb127.pc013\tPipe Org 1\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t12",
    "roland.vsc32.sc88.msb127.pc013\tPipe Org 1\tVSC 3.2 / SC-88\tOrgan\t127\t3\t12",
    "roland.vsc32.sc55.msb127.pc013\tPipe Org 1\tVSC 3.2 / SC-55\tOrgan\t127\t2\t12",
    "roland.vsc32.sc88pro.msb127.pc014\tPipe Org 2\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t13",
    "roland.vsc32.sc88.msb127.pc014\tPipe Org 2\tVSC 3.2 / SC-88\tOrgan\t127\t3\t13",
    "roland.vsc32.sc55.msb127.pc014\tPipe Org 2\tVSC 3.2 / SC-55\tOrgan\t127\t2\t13",
    "roland.vsc32.sc88pro.msb127.pc015\tPipe Org 3\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t14",
    "roland.vsc32.sc88.msb127.pc015\tPipe Org 3\tVSC 3.2 / SC-88\tOrgan\t127\t3\t14",
    "roland.vsc32.sc55.msb127.pc015\tPipe Org 3\tVSC 3.2 / SC-55\tOrgan\t127\t2\t14",
    "roland.vsc32.sc88pro.msb127.pc016\tAccordion\tVSC 3.2 / SC-88Pro\tOrgan\t127\t4\t15",
    "roland.vsc32.sc88.msb127.pc016\tAccordion\tVSC 3.2 / SC-88\tOrgan\t127\t3\t15",
    "roland.vsc32.sc55.msb127.pc016\tAccordion\tVSC 3.2 / SC-55\tOrgan\t127\t2\t15",
    "roland.vsc32.sc88pro.msb127.pc017\tHarpsi 1\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t16",
    "roland.vsc32.sc88.msb127.pc017\tHarpsi 1\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t16",
    "roland.vsc32.sc55.msb127.pc017\tHarpsi 1\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t16",
    "roland.vsc32.sc88pro.msb127.pc018\tHarpsi 2\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t17",
    "roland.vsc32.sc88.msb127.pc018\tHarpsi 2\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t17",
    "roland.vsc32.sc55.msb127.pc018\tHarpsi 2\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t17",
    "roland.vsc32.sc88pro.msb127.pc019\tHarpsi 3\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t18",
    "roland.vsc32.sc88.msb127.pc019\tHarpsi 3\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t18",
    "roland.vsc32.sc55.msb127.pc019\tHarpsi 3\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t18",
    "roland.vsc32.sc88pro.msb127.pc020\tClavi 1\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t19",
    "roland.vsc32.sc88.msb127.pc020\tClavi 1\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t19",
    "roland.vsc32.sc55.msb127.pc020\tClavi 1\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t19",
    "roland.vsc32.sc88pro.msb127.pc021\tClavi 2\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t20",
    "roland.vsc32.sc88.msb127.pc021\tClavi 2\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t20",
    "roland.vsc32.sc55.msb127.pc021\tClavi 2\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t20",
    "roland.vsc32.sc88pro.msb127.pc022\tClavi 3\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t21",
    "roland.vsc32.sc88.msb127.pc022\tClavi 3\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t21",
    "roland.vsc32.sc55.msb127.pc022\tClavi 3\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t21",
    "roland.vsc32.sc88pro.msb127.pc023\tCelesta 1\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t22",
    "roland.vsc32.sc88.msb127.pc023\tCelesta 1\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t22",
    "roland.vsc32.sc55.msb127.pc023\tCelesta 1\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t22",
    "roland.vsc32.sc88pro.msb127.pc024\tCelesta 2\tVSC 3.2 / SC-88Pro\tKeyboard\t127\t4\t23",
    "roland.vsc32.sc88.msb127.pc024\tCelesta 2\tVSC 3.2 / SC-88\tKeyboard\t127\t3\t23",
    "roland.vsc32.sc55.msb127.pc024\tCelesta 2\tVSC 3.2 / SC-55\tKeyboard\t127\t2\t23",
    "roland.vsc32.sc88pro.msb127.pc025\tSyn Brass 1\tVSC 3.2 / SC-88Pro\tSynth Brass\t127\t4\t24",
    "roland.vsc32.sc88.msb127.pc025\tSyn Brass 1\tVSC 3.2 / SC-88\tSynth Brass\t127\t3\t24",
    "roland.vsc32.sc55.msb127.pc025\tSyn Brass 1\tVSC 3.2 / SC-55\tSynth Brass\t127\t2\t24",
    "roland.vsc32.sc88pro.msb127.pc026\tSyn Brass 2\tVSC 3.2 / SC-88Pro\tSynth Brass\t127\t4\t25",
    "roland.vsc32.sc88.msb127.pc026\tSyn Brass 2\tVSC 3.2 / SC-88\tSynth Brass\t127\t3\t25",
    "roland.vsc32.sc55.msb127.pc026\tSyn Brass 2\tVSC 3.2 / SC-55\tSynth Brass\t127\t2\t25",
    "roland.vsc32.sc88pro.msb127.pc027\tSyn Brass 3\tVSC 3.2 / SC-88Pro\tSynth Brass\t127\t4\t26",
    "roland.vsc32.sc88.msb127.pc027\tSyn Brass 3\tVSC 3.2 / SC-88\tSynth Brass\t127\t3\t26",
    "roland.vsc32.sc55.msb127.pc027\tSyn Brass 3\tVSC 3.2 / SC-55\tSynth Brass\t127\t2\t26",
    "roland.vsc32.sc88pro.msb127.pc028\tSyn Brass 4\tVSC 3.2 / SC-88Pro\tSynth Brass\t127\t4\t27",
    "roland.vsc32.sc88.msb127.pc028\tSyn Brass 4\tVSC 3.2 / SC-88\tSynth Brass\t127\t3\t27",
    "roland.vsc32.sc55.msb127.pc028\tSyn Brass 4\tVSC 3.2 / SC-55\tSynth Brass\t127\t2\t27",
    "roland.vsc32.sc88pro.msb127.pc029\tSyn Bass 1\tVSC 3.2 / SC-88Pro\tSynth Bass\t127\t4\t28",
    "roland.vsc32.sc88.msb127.pc029\tSyn Bass 1\tVSC 3.2 / SC-88\tSynth Bass\t127\t3\t28",
    "roland.vsc32.sc55.msb127.pc029\tSyn Bass 1\tVSC 3.2 / SC-55\tSynth Bass\t127\t2\t28",
    "roland.vsc32.sc88pro.msb127.pc030\tSyn Bass 2\tVSC 3.2 / SC-88Pro\tSynth Bass\t127\t4\t29",
    "roland.vsc32.sc88.msb127.pc030\tSyn Bass 2\tVSC 3.2 / SC-88\tSynth Bass\t127\t3\t29",
    "roland.vsc32.sc55.msb127.pc030\tSyn Bass 2\tVSC 3.2 / SC-55\tSynth Bass\t127\t2\t29",
    "roland.vsc32.sc88pro.msb127.pc031\tSyn Bass 3\tVSC 3.2 / SC-88Pro\tSynth Bass\t127\t4\t30",
    "roland.vsc32.sc88.msb127.pc031\tSyn Bass 3\tVSC 3.2 / SC-88\tSynth Bass\t127\t3\t30",
    "roland.vsc32.sc55.msb127.pc031\tSyn Bass 3\tVSC 3.2 / SC-55\tSynth Bass\t127\t2\t30",
    "roland.vsc32.sc88pro.msb127.pc032\tSyn Bass 4\tVSC 3.2 / SC-88Pro\tSynth Bass\t127\t4\t31",
    "roland.vsc32.sc88.msb127.pc032\tSyn Bass 4\tVSC 3.2 / SC-88\tSynth Bass\t127\t3\t31",
    "roland.vsc32.sc55.msb127.pc032\tSyn Bass 4\tVSC 3.2 / SC-55\tSynth Bass\t127\t2\t31",
    "roland.vsc32.sc88pro.msb127.pc033\tFantasy\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t32",
    "roland.vsc32.sc88.msb127.pc033\tFantasy\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t32",
    "roland.vsc32.sc55.msb127.pc033\tFantasy\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t32",
    "roland.vsc32.sc88pro.msb127.pc034\tHarmo Pan\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t33",
    "roland.vsc32.sc88.msb127.pc034\tHarmo Pan\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t33",
    "roland.vsc32.sc55.msb127.pc034\tHarmo Pan\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t33",
    "roland.vsc32.sc88pro.msb127.pc035\tChorale\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t34",
    "roland.vsc32.sc88.msb127.pc035\tChorale\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t34",
    "roland.vsc32.sc55.msb127.pc035\tChorale\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t34",
    "roland.vsc32.sc88pro.msb127.pc036\tGlasses\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t35",
    "roland.vsc32.sc88.msb127.pc036\tGlasses\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t35",
    "roland.vsc32.sc55.msb127.pc036\tGlasses\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t35",
    "roland.vsc32.sc88pro.msb127.pc037\tSoundtrack\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t36",
    "roland.vsc32.sc88.msb127.pc037\tSoundtrack\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t36",
    "roland.vsc32.sc55.msb127.pc037\tSoundtrack\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t36",
    "roland.vsc32.sc88pro.msb127.pc038\tAtmosphere\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t37",
    "roland.vsc32.sc88.msb127.pc038\tAtmosphere\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t37",
    "roland.vsc32.sc55.msb127.pc038\tAtmosphere\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t37",
    "roland.vsc32.sc88pro.msb127.pc039\tWarm Bell\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t38",
    "roland.vsc32.sc88.msb127.pc039\tWarm Bell\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t38",
    "roland.vsc32.sc55.msb127.pc039\tWarm Bell\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t38",
    "roland.vsc32.sc88pro.msb127.pc040\tFunny Vox\tVSC 3.2 / SC-88Pro\tSynth 1\t127\t4\t39",
    "roland.vsc32.sc88.msb127.pc040\tFunny Vox\tVSC 3.2 / SC-88\tSynth 1\t127\t3\t39",
    "roland.vsc32.sc55.msb127.pc040\tFunny Vox\tVSC 3.2 / SC-55\tSynth 1\t127\t2\t39",
    "roland.vsc32.sc88pro.msb127.pc041\tEcho Bell\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t40",
    "roland.vsc32.sc88.msb127.pc041\tEcho Bell\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t40",
    "roland.vsc32.sc55.msb127.pc041\tEcho Bell\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t40",
    "roland.vsc32.sc88pro.msb127.pc042\tIce Rain\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t41",
    "roland.vsc32.sc88.msb127.pc042\tIce Rain\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t41",
    "roland.vsc32.sc55.msb127.pc042\tIce Rain\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t41",
    "roland.vsc32.sc88pro.msb127.pc043\tOboe 2001\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t42",
    "roland.vsc32.sc88.msb127.pc043\tOboe 2001\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t42",
    "roland.vsc32.sc55.msb127.pc043\tOboe 2001\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t42",
    "roland.vsc32.sc88pro.msb127.pc044\tEcho Pan\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t43",
    "roland.vsc32.sc88.msb127.pc044\tEcho Pan\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t43",
    "roland.vsc32.sc55.msb127.pc044\tEcho Pan\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t43",
    "roland.vsc32.sc88pro.msb127.pc045\tDoctor Solo\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t44",
    "roland.vsc32.sc88.msb127.pc045\tDoctor Solo\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t44",
    "roland.vsc32.sc55.msb127.pc045\tDoctor Solo\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t44",
    "roland.vsc32.sc88pro.msb127.pc046\tSchool Daze\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t45",
    "roland.vsc32.sc88.msb127.pc046\tSchool Daze\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t45",
    "roland.vsc32.sc55.msb127.pc046\tSchool Daze\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t45",
    "roland.vsc32.sc88pro.msb127.pc047\tBellsinger\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t46",
    "roland.vsc32.sc88.msb127.pc047\tBellsinger\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t46",
    "roland.vsc32.sc55.msb127.pc047\tBellsinger\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t46",
    "roland.vsc32.sc88pro.msb127.pc048\tSquare Wave\tVSC 3.2 / SC-88Pro\tSynth 2\t127\t4\t47",
    "roland.vsc32.sc88.msb127.pc048\tSquare Wave\tVSC 3.2 / SC-88\tSynth 2\t127\t3\t47",
    "roland.vsc32.sc55.msb127.pc048\tSquare Wave\tVSC 3.2 / SC-55\tSynth 2\t127\t2\t47",
    "roland.vsc32.sc88pro.msb127.pc049\tStr Sect 1\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t48",
    "roland.vsc32.sc88.msb127.pc049\tStr Sect 1\tVSC 3.2 / SC-88\tStrings\t127\t3\t48",
    "roland.vsc32.sc55.msb127.pc049\tStr Sect 1\tVSC 3.2 / SC-55\tStrings\t127\t2\t48",
    "roland.vsc32.sc88pro.msb127.pc050\tStr Sect 2\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t49",
    "roland.vsc32.sc88.msb127.pc050\tStr Sect 2\tVSC 3.2 / SC-88\tStrings\t127\t3\t49",
    "roland.vsc32.sc55.msb127.pc050\tStr Sect 2\tVSC 3.2 / SC-55\tStrings\t127\t2\t49",
    "roland.vsc32.sc88pro.msb127.pc051\tStr Sect 3\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t50",
    "roland.vsc32.sc88.msb127.pc051\tStr Sect 3\tVSC 3.2 / SC-88\tStrings\t127\t3\t50",
    "roland.vsc32.sc55.msb127.pc051\tStr Sect 3\tVSC 3.2 / SC-55\tStrings\t127\t2\t50",
    "roland.vsc32.sc88pro.msb127.pc052\tPizzicato\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t51",
    "roland.vsc32.sc88.msb127.pc052\tPizzicato\tVSC 3.2 / SC-88\tStrings\t127\t3\t51",
    "roland.vsc32.sc55.msb127.pc052\tPizzicato\tVSC 3.2 / SC-55\tStrings\t127\t2\t51",
    "roland.vsc32.sc88pro.msb127.pc053\tViolin 1\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t52",
    "roland.vsc32.sc88.msb127.pc053\tViolin 1\tVSC 3.2 / SC-88\tStrings\t127\t3\t52",
    "roland.vsc32.sc55.msb127.pc053\tViolin 1\tVSC 3.2 / SC-55\tStrings\t127\t2\t52",
    "roland.vsc32.sc88pro.msb127.pc054\tViolin 2\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t53",
    "roland.vsc32.sc88.msb127.pc054\tViolin 2\tVSC 3.2 / SC-88\tStrings\t127\t3\t53",
    "roland.vsc32.sc55.msb127.pc054\tViolin 2\tVSC 3.2 / SC-55\tStrings\t127\t2\t53",
    "roland.vsc32.sc88pro.msb127.pc055\tCello 1\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t54",
    "roland.vsc32.sc88.msb127.pc055\tCello 1\tVSC 3.2 / SC-88\tStrings\t127\t3\t54",
    "roland.vsc32.sc55.msb127.pc055\tCello 1\tVSC 3.2 / SC-55\tStrings\t127\t2\t54",
    "roland.vsc32.sc88pro.msb127.pc056\tCello 2\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t55",
    "roland.vsc32.sc88.msb127.pc056\tCello 2\tVSC 3.2 / SC-88\tStrings\t127\t3\t55",
    "roland.vsc32.sc55.msb127.pc056\tCello 2\tVSC 3.2 / SC-55\tStrings\t127\t2\t55",
    "roland.vsc32.sc88pro.msb127.pc057\tContrabass\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t56",
    "roland.vsc32.sc88.msb127.pc057\tContrabass\tVSC 3.2 / SC-88\tStrings\t127\t3\t56",
    "roland.vsc32.sc55.msb127.pc057\tContrabass\tVSC 3.2 / SC-55\tStrings\t127\t2\t56",
    "roland.vsc32.sc88pro.msb127.pc058\tHarp 1\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t57",
    "roland.vsc32.sc88.msb127.pc058\tHarp 1\tVSC 3.2 / SC-88\tStrings\t127\t3\t57",
    "roland.vsc32.sc55.msb127.pc058\tHarp 1\tVSC 3.2 / SC-55\tStrings\t127\t2\t57",
    "roland.vsc32.sc88pro.msb127.pc059\tHarp 2\tVSC 3.2 / SC-88Pro\tStrings\t127\t4\t58",
    "roland.vsc32.sc88.msb127.pc059\tHarp 2\tVSC 3.2 / SC-88\tStrings\t127\t3\t58",
    "roland.vsc32.sc55.msb127.pc059\tHarp 2\tVSC 3.2 / SC-55\tStrings\t127\t2\t58",
    "roland.vsc32.sc88pro.msb127.pc060\tGuitar 1\tVSC 3.2 / SC-88Pro\tGuitar\t127\t4\t59",
    "roland.vsc32.sc88.msb127.pc060\tGuitar 1\tVSC 3.2 / SC-88\tGuitar\t127\t3\t59",
    "roland.vsc32.sc55.msb127.pc060\tGuitar 1\tVSC 3.2 / SC-55\tGuitar\t127\t2\t59",
    "roland.vsc32.sc88pro.msb127.pc061\tGuitar 2\tVSC 3.2 / SC-88Pro\tGuitar\t127\t4\t60",
    "roland.vsc32.sc88.msb127.pc061\tGuitar 2\tVSC 3.2 / SC-88\tGuitar\t127\t3\t60",
    "roland.vsc32.sc55.msb127.pc061\tGuitar 2\tVSC 3.2 / SC-55\tGuitar\t127\t2\t60",
    "roland.vsc32.sc88pro.msb127.pc062\tElec Gtr 1\tVSC 3.2 / SC-88Pro\tGuitar\t127\t4\t61",
    "roland.vsc32.sc88.msb127.pc062\tElec Gtr 1\tVSC 3.2 / SC-88\tGuitar\t127\t3\t61",
    "roland.vsc32.sc55.msb127.pc062\tElec Gtr 1\tVSC 3.2 / SC-55\tGuitar\t127\t2\t61",
    "roland.vsc32.sc88pro.msb127.pc063\tElec Gtr 2\tVSC 3.2 / SC-88Pro\tGuitar\t127\t4\t62",
    "roland.vsc32.sc88.msb127.pc063\tElec Gtr 2\tVSC 3.2 / SC-88\tGuitar\t127\t3\t62",
    "roland.vsc32.sc55.msb127.pc063\tElec Gtr 2\tVSC 3.2 / SC-55\tGuitar\t127\t2\t62",
    "roland.vsc32.sc88pro.msb127.pc064\tSitar\tVSC 3.2 / SC-88Pro\tGuitar\t127\t4\t63",
    "roland.vsc32.sc88.msb127.pc064\tSitar\tVSC 3.2 / SC-88\tGuitar\t127\t3\t63",
    "roland.vsc32.sc55.msb127.pc064\tSitar\tVSC 3.2 / SC-55\tGuitar\t127\t2\t63",
    "roland.vsc32.sc88pro.msb127.pc065\tAcou Bass 1\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t64",
    "roland.vsc32.sc88.msb127.pc065\tAcou Bass 1\tVSC 3.2 / SC-88\tBass\t127\t3\t64",
    "roland.vsc32.sc55.msb127.pc065\tAcou Bass 1\tVSC 3.2 / SC-55\tBass\t127\t2\t64",
    "roland.vsc32.sc88pro.msb127.pc066\tAcou Bass 2\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t65",
    "roland.vsc32.sc88.msb127.pc066\tAcou Bass 2\tVSC 3.2 / SC-88\tBass\t127\t3\t65",
    "roland.vsc32.sc55.msb127.pc066\tAcou Bass 2\tVSC 3.2 / SC-55\tBass\t127\t2\t65",
    "roland.vsc32.sc88pro.msb127.pc067\tElec Bass 1\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t66",
    "roland.vsc32.sc88.msb127.pc067\tElec Bass 1\tVSC 3.2 / SC-88\tBass\t127\t3\t66",
    "roland.vsc32.sc55.msb127.pc067\tElec Bass 1\tVSC 3.2 / SC-55\tBass\t127\t2\t66",
    "roland.vsc32.sc88pro.msb127.pc068\tElec Bass 2\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t67",
    "roland.vsc32.sc88.msb127.pc068\tElec Bass 2\tVSC 3.2 / SC-88\tBass\t127\t3\t67",
    "roland.vsc32.sc55.msb127.pc068\tElec Bass 2\tVSC 3.2 / SC-55\tBass\t127\t2\t67",
    "roland.vsc32.sc88pro.msb127.pc069\tSlap Bass 1\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t68",
    "roland.vsc32.sc88.msb127.pc069\tSlap Bass 1\tVSC 3.2 / SC-88\tBass\t127\t3\t68",
    "roland.vsc32.sc55.msb127.pc069\tSlap Bass 1\tVSC 3.2 / SC-55\tBass\t127\t2\t68",
    "roland.vsc32.sc88pro.msb127.pc070\tSlap Bass 2\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t69",
    "roland.vsc32.sc88.msb127.pc070\tSlap Bass 2\tVSC 3.2 / SC-88\tBass\t127\t3\t69",
    "roland.vsc32.sc55.msb127.pc070\tSlap Bass 2\tVSC 3.2 / SC-55\tBass\t127\t2\t69",
    "roland.vsc32.sc88pro.msb127.pc071\tFretless 1\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t70",
    "roland.vsc32.sc88.msb127.pc071\tFretless 1\tVSC 3.2 / SC-88\tBass\t127\t3\t70",
    "roland.vsc32.sc55.msb127.pc071\tFretless 1\tVSC 3.2 / SC-55\tBass\t127\t2\t70",
    "roland.vsc32.sc88pro.msb127.pc072\tFretless 2\tVSC 3.2 / SC-88Pro\tBass\t127\t4\t71",
    "roland.vsc32.sc88.msb127.pc072\tFretless 2\tVSC 3.2 / SC-88\tBass\t127\t3\t71",
    "roland.vsc32.sc55.msb127.pc072\tFretless 2\tVSC 3.2 / SC-55\tBass\t127\t2\t71",
    "roland.vsc32.sc88pro.msb127.pc073\tFlute 1\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t72",
    "roland.vsc32.sc88.msb127.pc073\tFlute 1\tVSC 3.2 / SC-88\tWind 1\t127\t3\t72",
    "roland.vsc32.sc55.msb127.pc073\tFlute 1\tVSC 3.2 / SC-55\tWind 1\t127\t2\t72",
    "roland.vsc32.sc88pro.msb127.pc074\tFlute 2\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t73",
    "roland.vsc32.sc88.msb127.pc074\tFlute 2\tVSC 3.2 / SC-88\tWind 1\t127\t3\t73",
    "roland.vsc32.sc55.msb127.pc074\tFlute 2\tVSC 3.2 / SC-55\tWind 1\t127\t2\t73",
    "roland.vsc32.sc88pro.msb127.pc075\tPiccolo 1\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t74",
    "roland.vsc32.sc88.msb127.pc075\tPiccolo 1\tVSC 3.2 / SC-88\tWind 1\t127\t3\t74",
    "roland.vsc32.sc55.msb127.pc075\tPiccolo 1\tVSC 3.2 / SC-55\tWind 1\t127\t2\t74",
    "roland.vsc32.sc88pro.msb127.pc076\tPiccolo 2\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t75",
    "roland.vsc32.sc88.msb127.pc076\tPiccolo 2\tVSC 3.2 / SC-88\tWind 1\t127\t3\t75",
    "roland.vsc32.sc55.msb127.pc076\tPiccolo 2\tVSC 3.2 / SC-55\tWind 1\t127\t2\t75",
    "roland.vsc32.sc88pro.msb127.pc077\tRecorder\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t76",
    "roland.vsc32.sc88.msb127.pc077\tRecorder\tVSC 3.2 / SC-88\tWind 1\t127\t3\t76",
    "roland.vsc32.sc55.msb127.pc077\tRecorder\tVSC 3.2 / SC-55\tWind 1\t127\t2\t76",
    "roland.vsc32.sc88pro.msb127.pc078\tPan Pipes\tVSC 3.2 / SC-88Pro\tWind 1\t127\t4\t77",
    "roland.vsc32.sc88.msb127.pc078\tPan Pipes\tVSC 3.2 / SC-88\tWind 1\t127\t3\t77",
    "roland.vsc32.sc55.msb127.pc078\tPan Pipes\tVSC 3.2 / SC-55\tWind 1\t127\t2\t77",
    "roland.vsc32.sc88pro.msb127.pc079\tSax 1\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t78",
    "roland.vsc32.sc88.msb127.pc079\tSax 1\tVSC 3.2 / SC-88\tWind 2\t127\t3\t78",
    "roland.vsc32.sc55.msb127.pc079\tSax 1\tVSC 3.2 / SC-55\tWind 2\t127\t2\t78",
    "roland.vsc32.sc88pro.msb127.pc080\tSax 2\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t79",
    "roland.vsc32.sc88.msb127.pc080\tSax 2\tVSC 3.2 / SC-88\tWind 2\t127\t3\t79",
    "roland.vsc32.sc55.msb127.pc080\tSax 2\tVSC 3.2 / SC-55\tWind 2\t127\t2\t79",
    "roland.vsc32.sc88pro.msb127.pc081\tSax 3\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t80",
    "roland.vsc32.sc88.msb127.pc081\tSax 3\tVSC 3.2 / SC-88\tWind 2\t127\t3\t80",
    "roland.vsc32.sc55.msb127.pc081\tSax 3\tVSC 3.2 / SC-55\tWind 2\t127\t2\t80",
    "roland.vsc32.sc88pro.msb127.pc082\tSax 4\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t81",
    "roland.vsc32.sc88.msb127.pc082\tSax 4\tVSC 3.2 / SC-88\tWind 2\t127\t3\t81",
    "roland.vsc32.sc55.msb127.pc082\tSax 4\tVSC 3.2 / SC-55\tWind 2\t127\t2\t81",
    "roland.vsc32.sc88pro.msb127.pc083\tClarinet 1\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t82",
    "roland.vsc32.sc88.msb127.pc083\tClarinet 1\tVSC 3.2 / SC-88\tWind 2\t127\t3\t82",
    "roland.vsc32.sc55.msb127.pc083\tClarinet 1\tVSC 3.2 / SC-55\tWind 2\t127\t2\t82",
    "roland.vsc32.sc88pro.msb127.pc084\tClarinet 2\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t83",
    "roland.vsc32.sc88.msb127.pc084\tClarinet 2\tVSC 3.2 / SC-88\tWind 2\t127\t3\t83",
    "roland.vsc32.sc55.msb127.pc084\tClarinet 2\tVSC 3.2 / SC-55\tWind 2\t127\t2\t83",
    "roland.vsc32.sc88pro.msb127.pc085\tOboe\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t84",
    "roland.vsc32.sc88.msb127.pc085\tOboe\tVSC 3.2 / SC-88\tWind 2\t127\t3\t84",
    "roland.vsc32.sc55.msb127.pc085\tOboe\tVSC 3.2 / SC-55\tWind 2\t127\t2\t84",
    "roland.vsc32.sc88pro.msb127.pc086\tEngl Horn\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t85",
    "roland.vsc32.sc88.msb127.pc086\tEngl Horn\tVSC 3.2 / SC-88\tWind 2\t127\t3\t85",
    "roland.vsc32.sc55.msb127.pc086\tEngl Horn\tVSC 3.2 / SC-55\tWind 2\t127\t2\t85",
    "roland.vsc32.sc88pro.msb127.pc087\tBassoon\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t86",
    "roland.vsc32.sc88.msb127.pc087\tBassoon\tVSC 3.2 / SC-88\tWind 2\t127\t3\t86",
    "roland.vsc32.sc55.msb127.pc087\tBassoon\tVSC 3.2 / SC-55\tWind 2\t127\t2\t86",
    "roland.vsc32.sc88pro.msb127.pc088\tHarmonica\tVSC 3.2 / SC-88Pro\tWind 2\t127\t4\t87",
    "roland.vsc32.sc88.msb127.pc088\tHarmonica\tVSC 3.2 / SC-88\tWind 2\t127\t3\t87",
    "roland.vsc32.sc55.msb127.pc088\tHarmonica\tVSC 3.2 / SC-55\tWind 2\t127\t2\t87",
    "roland.vsc32.sc88pro.msb127.pc089\tTrumpet 1\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t88",
    "roland.vsc32.sc88.msb127.pc089\tTrumpet 1\tVSC 3.2 / SC-88\tBrass\t127\t3\t88",
    "roland.vsc32.sc55.msb127.pc089\tTrumpet 1\tVSC 3.2 / SC-55\tBrass\t127\t2\t88",
    "roland.vsc32.sc88pro.msb127.pc090\tTrumpet 2\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t89",
    "roland.vsc32.sc88.msb127.pc090\tTrumpet 2\tVSC 3.2 / SC-88\tBrass\t127\t3\t89",
    "roland.vsc32.sc55.msb127.pc090\tTrumpet 2\tVSC 3.2 / SC-55\tBrass\t127\t2\t89",
    "roland.vsc32.sc88pro.msb127.pc091\tTrombone 1\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t90",
    "roland.vsc32.sc88.msb127.pc091\tTrombone 1\tVSC 3.2 / SC-88\tBrass\t127\t3\t90",
    "roland.vsc32.sc55.msb127.pc091\tTrombone 1\tVSC 3.2 / SC-55\tBrass\t127\t2\t90",
    "roland.vsc32.sc88pro.msb127.pc092\tTrombone 2\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t91",
    "roland.vsc32.sc88.msb127.pc092\tTrombone 2\tVSC 3.2 / SC-88\tBrass\t127\t3\t91",
    "roland.vsc32.sc55.msb127.pc092\tTrombone 2\tVSC 3.2 / SC-55\tBrass\t127\t2\t91",
    "roland.vsc32.sc88pro.msb127.pc093\tFr Horn 1\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t92",
    "roland.vsc32.sc88.msb127.pc093\tFr Horn 1\tVSC 3.2 / SC-88\tBrass\t127\t3\t92",
    "roland.vsc32.sc55.msb127.pc093\tFr Horn 1\tVSC 3.2 / SC-55\tBrass\t127\t2\t92",
    "roland.vsc32.sc88pro.msb127.pc094\tFr Horn 2\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t93",
    "roland.vsc32.sc88.msb127.pc094\tFr Horn 2\tVSC 3.2 / SC-88\tBrass\t127\t3\t93",
    "roland.vsc32.sc55.msb127.pc094\tFr Horn 2\tVSC 3.2 / SC-55\tBrass\t127\t2\t93",
    "roland.vsc32.sc88pro.msb127.pc095\tTuba\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t94",
    "roland.vsc32.sc88.msb127.pc095\tTuba\tVSC 3.2 / SC-88\tBrass\t127\t3\t94",
    "roland.vsc32.sc55.msb127.pc095\tTuba\tVSC 3.2 / SC-55\tBrass\t127\t2\t94",
    "roland.vsc32.sc88pro.msb127.pc096\tBrs Sect 1\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t95",
    "roland.vsc32.sc88.msb127.pc096\tBrs Sect 1\tVSC 3.2 / SC-88\tBrass\t127\t3\t95",
    "roland.vsc32.sc55.msb127.pc096\tBrs Sect 1\tVSC 3.2 / SC-55\tBrass\t127\t2\t95",
    "roland.vsc32.sc88pro.msb127.pc097\tBrs Sect 2\tVSC 3.2 / SC-88Pro\tBrass\t127\t4\t96",
    "roland.vsc32.sc88.msb127.pc097\tBrs Sect 2\tVSC 3.2 / SC-88\tBrass\t127\t3\t96",
    "roland.vsc32.sc55.msb127.pc097\tBrs Sect 2\tVSC 3.2 / SC-55\tBrass\t127\t2\t96",
    "roland.vsc32.sc88pro.msb127.pc098\tVibe 1\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t97",
    "roland.vsc32.sc88.msb127.pc098\tVibe 1\tVSC 3.2 / SC-88\tMallet\t127\t3\t97",
    "roland.vsc32.sc55.msb127.pc098\tVibe 1\tVSC 3.2 / SC-55\tMallet\t127\t2\t97",
    "roland.vsc32.sc88pro.msb127.pc099\tVibe 2\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t98",
    "roland.vsc32.sc88.msb127.pc099\tVibe 2\tVSC 3.2 / SC-88\tMallet\t127\t3\t98",
    "roland.vsc32.sc55.msb127.pc099\tVibe 2\tVSC 3.2 / SC-55\tMallet\t127\t2\t98",
    "roland.vsc32.sc88pro.msb127.pc100\tSyn Mallet\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t99",
    "roland.vsc32.sc88.msb127.pc100\tSyn Mallet\tVSC 3.2 / SC-88\tMallet\t127\t3\t99",
    "roland.vsc32.sc55.msb127.pc100\tSyn Mallet\tVSC 3.2 / SC-55\tMallet\t127\t2\t99",
    "roland.vsc32.sc88pro.msb127.pc101\tWindbell\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t100",
    "roland.vsc32.sc88.msb127.pc101\tWindbell\tVSC 3.2 / SC-88\tMallet\t127\t3\t100",
    "roland.vsc32.sc55.msb127.pc101\tWindbell\tVSC 3.2 / SC-55\tMallet\t127\t2\t100",
    "roland.vsc32.sc88pro.msb127.pc102\tGlock\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t101",
    "roland.vsc32.sc88.msb127.pc102\tGlock\tVSC 3.2 / SC-88\tMallet\t127\t3\t101",
    "roland.vsc32.sc55.msb127.pc102\tGlock\tVSC 3.2 / SC-55\tMallet\t127\t2\t101",
    "roland.vsc32.sc88pro.msb127.pc103\tTube Bell\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t102",
    "roland.vsc32.sc88.msb127.pc103\tTube Bell\tVSC 3.2 / SC-88\tMallet\t127\t3\t102",
    "roland.vsc32.sc55.msb127.pc103\tTube Bell\tVSC 3.2 / SC-55\tMallet\t127\t2\t102",
    "roland.vsc32.sc88pro.msb127.pc104\tXylophone\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t103",
    "roland.vsc32.sc88.msb127.pc104\tXylophone\tVSC 3.2 / SC-88\tMallet\t127\t3\t103",
    "roland.vsc32.sc55.msb127.pc104\tXylophone\tVSC 3.2 / SC-55\tMallet\t127\t2\t103",
    "roland.vsc32.sc88pro.msb127.pc105\tMarimba\tVSC 3.2 / SC-88Pro\tMallet\t127\t4\t104",
    "roland.vsc32.sc88.msb127.pc105\tMarimba\tVSC 3.2 / SC-88\tMallet\t127\t3\t104",
    "roland.vsc32.sc55.msb127.pc105\tMarimba\tVSC 3.2 / SC-55\tMallet\t127\t2\t104",
    "roland.vsc32.sc88pro.msb127.pc106\tKoto\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t105",
    "roland.vsc32.sc88.msb127.pc106\tKoto\tVSC 3.2 / SC-88\tSpecial\t127\t3\t105",
    "roland.vsc32.sc55.msb127.pc106\tKoto\tVSC 3.2 / SC-55\tSpecial\t127\t2\t105",
    "roland.vsc32.sc88pro.msb127.pc107\tSho\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t106",
    "roland.vsc32.sc88.msb127.pc107\tSho\tVSC 3.2 / SC-88\tSpecial\t127\t3\t106",
    "roland.vsc32.sc55.msb127.pc107\tSho\tVSC 3.2 / SC-55\tSpecial\t127\t2\t106",
    "roland.vsc32.sc88pro.msb127.pc108\tShakuhachi\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t107",
    "roland.vsc32.sc88.msb127.pc108\tShakuhachi\tVSC 3.2 / SC-88\tSpecial\t127\t3\t107",
    "roland.vsc32.sc55.msb127.pc108\tShakuhachi\tVSC 3.2 / SC-55\tSpecial\t127\t2\t107",
    "roland.vsc32.sc88pro.msb127.pc109\tWhistle 1\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t108",
    "roland.vsc32.sc88.msb127.pc109\tWhistle 1\tVSC 3.2 / SC-88\tSpecial\t127\t3\t108",
    "roland.vsc32.sc55.msb127.pc109\tWhistle 1\tVSC 3.2 / SC-55\tSpecial\t127\t2\t108",
    "roland.vsc32.sc88pro.msb127.pc110\tWhistle 2\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t109",
    "roland.vsc32.sc88.msb127.pc110\tWhistle 2\tVSC 3.2 / SC-88\tSpecial\t127\t3\t109",
    "roland.vsc32.sc55.msb127.pc110\tWhistle 2\tVSC 3.2 / SC-55\tSpecial\t127\t2\t109",
    "roland.vsc32.sc88pro.msb127.pc111\tBottleblow\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t110",
    "roland.vsc32.sc88.msb127.pc111\tBottleblow\tVSC 3.2 / SC-88\tSpecial\t127\t3\t110",
    "roland.vsc32.sc55.msb127.pc111\tBottleblow\tVSC 3.2 / SC-55\tSpecial\t127\t2\t110",
    "roland.vsc32.sc88pro.msb127.pc112\tBreathpipe\tVSC 3.2 / SC-88Pro\tSpecial\t127\t4\t111",
    "roland.vsc32.sc88.msb127.pc112\tBreathpipe\tVSC 3.2 / SC-88\tSpecial\t127\t3\t111",
    "roland.vsc32.sc55.msb127.pc112\tBreathpipe\tVSC 3.2 / SC-55\tSpecial\t127\t2\t111",
    "roland.vsc32.sc88pro.msb127.pc113\tTimpani\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t112",
    "roland.vsc32.sc88.msb127.pc113\tTimpani\tVSC 3.2 / SC-88\tPercussion\t127\t3\t112",
    "roland.vsc32.sc55.msb127.pc113\tTimpani\tVSC 3.2 / SC-55\tPercussion\t127\t2\t112",
    "roland.vsc32.sc88pro.msb127.pc114\tMelodic Tom\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t113",
    "roland.vsc32.sc88.msb127.pc114\tMelodic Tom\tVSC 3.2 / SC-88\tPercussion\t127\t3\t113",
    "roland.vsc32.sc55.msb127.pc114\tMelodic Tom\tVSC 3.2 / SC-55\tPercussion\t127\t2\t113",
    "roland.vsc32.sc88pro.msb127.pc115\tDeep Snare\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t114",
    "roland.vsc32.sc88.msb127.pc115\tDeep Snare\tVSC 3.2 / SC-88\tPercussion\t127\t3\t114",
    "roland.vsc32.sc55.msb127.pc115\tDeep Snare\tVSC 3.2 / SC-55\tPercussion\t127\t2\t114",
    "roland.vsc32.sc88pro.msb127.pc116\tElec Perc 1\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t115",
    "roland.vsc32.sc88.msb127.pc116\tElec Perc 1\tVSC 3.2 / SC-88\tPercussion\t127\t3\t115",
    "roland.vsc32.sc55.msb127.pc116\tElec Perc 1\tVSC 3.2 / SC-55\tPercussion\t127\t2\t115",
    "roland.vsc32.sc88pro.msb127.pc117\tElec Perc 2\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t116",
    "roland.vsc32.sc88.msb127.pc117\tElec Perc 2\tVSC 3.2 / SC-88\tPercussion\t127\t3\t116",
    "roland.vsc32.sc55.msb127.pc117\tElec Perc 2\tVSC 3.2 / SC-55\tPercussion\t127\t2\t116",
    "roland.vsc32.sc88pro.msb127.pc118\tTaiko\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t117",
    "roland.vsc32.sc88.msb127.pc118\tTaiko\tVSC 3.2 / SC-88\tPercussion\t127\t3\t117",
    "roland.vsc32.sc55.msb127.pc118\tTaiko\tVSC 3.2 / SC-55\tPercussion\t127\t2\t117",
    "roland.vsc32.sc88pro.msb127.pc119\tTaiko Rim\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t118",
    "roland.vsc32.sc88.msb127.pc119\tTaiko Rim\tVSC 3.2 / SC-88\tPercussion\t127\t3\t118",
    "roland.vsc32.sc55.msb127.pc119\tTaiko Rim\tVSC 3.2 / SC-55\tPercussion\t127\t2\t118",
    "roland.vsc32.sc88pro.msb127.pc120\tCymbal\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t119",
    "roland.vsc32.sc88.msb127.pc120\tCymbal\tVSC 3.2 / SC-88\tPercussion\t127\t3\t119",
    "roland.vsc32.sc55.msb127.pc120\tCymbal\tVSC 3.2 / SC-55\tPercussion\t127\t2\t119",
    "roland.vsc32.sc88pro.msb127.pc121\tCastanets\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t120",
    "roland.vsc32.sc88.msb127.pc121\tCastanets\tVSC 3.2 / SC-88\tPercussion\t127\t3\t120",
    "roland.vsc32.sc55.msb127.pc121\tCastanets\tVSC 3.2 / SC-55\tPercussion\t127\t2\t120",
    "roland.vsc32.sc88pro.msb127.pc122\tTriangle\tVSC 3.2 / SC-88Pro\tPercussion\t127\t4\t121",
    "roland.vsc32.sc88.msb127.pc122\tTriangle\tVSC 3.2 / SC-88\tPercussion\t127\t3\t121",
    "roland.vsc32.sc55.msb127.pc122\tTriangle\tVSC 3.2 / SC-55\tPercussion\t127\t2\t121",
    "roland.vsc32.sc88pro.msb127.pc123\tOrche Hit\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t122",
    "roland.vsc32.sc88.msb127.pc123\tOrche Hit\tVSC 3.2 / SC-88\tEffects\t127\t3\t122",
    "roland.vsc32.sc55.msb127.pc123\tOrche Hit\tVSC 3.2 / SC-55\tEffects\t127\t2\t122",
    "roland.vsc32.sc88pro.msb127.pc124\tTelephone\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t123",
    "roland.vsc32.sc88.msb127.pc124\tTelephone\tVSC 3.2 / SC-88\tEffects\t127\t3\t123",
    "roland.vsc32.sc55.msb127.pc124\tTelephone\tVSC 3.2 / SC-55\tEffects\t127\t2\t123",
    "roland.vsc32.sc88pro.msb127.pc125\tBird Tweet\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t124",
    "roland.vsc32.sc88.msb127.pc125\tBird Tweet\tVSC 3.2 / SC-88\tEffects\t127\t3\t124",
    "roland.vsc32.sc55.msb127.pc125\tBird Tweet\tVSC 3.2 / SC-55\tEffects\t127\t2\t124",
    "roland.vsc32.sc88pro.msb127.pc126\tOne Note Jam\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t125",
    "roland.vsc32.sc88.msb127.pc126\tOne Note Jam\tVSC 3.2 / SC-88\tEffects\t127\t3\t125",
    "roland.vsc32.sc55.msb127.pc126\tOne Note Jam\tVSC 3.2 / SC-55\tEffects\t127\t2\t125",
    "roland.vsc32.sc88pro.msb127.pc127\tWater Bell\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t126",
    "roland.vsc32.sc88.msb127.pc127\tWater Bell\tVSC 3.2 / SC-88\tEffects\t127\t3\t126",
    "roland.vsc32.sc55.msb127.pc127\tWater Bell\tVSC 3.2 / SC-55\tEffects\t127\t2\t126",
    "roland.vsc32.sc88pro.msb127.pc128\tJungle Tune\tVSC 3.2 / SC-88Pro\tEffects\t127\t4\t127",
    "roland.vsc32.sc88.msb127.pc128\tJungle Tune\tVSC 3.2 / SC-88\tEffects\t127\t3\t127",
    "roland.vsc32.sc55.msb127.pc128\tJungle Tune\tVSC 3.2 / SC-55\tEffects\t127\t2\t127",
    "microsoft.gm98.msb000.pc001\tPiano 1\tGM-98\tPiano\t0\t6\t0",
    "microsoft.gm98.msb008.pc001\tPiano 1\tGM-98\tPiano\t8\t6\t0",
    "microsoft.gm98.msb016.pc001\tPiano 1d\tGM-98\tPiano\t16\t6\t0",
    "microsoft.gm98.msb000.pc002\tPiano 2\tGM-98\tPiano\t0\t6\t1",
    "microsoft.gm98.msb008.pc002\tPiano 2\tGM-98\tPiano\t8\t6\t1",
    "microsoft.gm98.msb000.pc003\tPiano 3\tGM-98\tPiano\t0\t6\t2",
    "microsoft.gm98.msb008.pc003\tPiano 3\tGM-98\tPiano\t8\t6\t2",
    "microsoft.gm98.msb000.pc004\tHonky-tonk\tGM-98\tPiano\t0\t6\t3",
    "microsoft.gm98.msb008.pc004\tHonky-tonk\tGM-98\tPiano\t8\t6\t3",
    "microsoft.gm98.msb000.pc005\tE.Piano 1\tGM-98\tPiano\t0\t6\t4",
    "microsoft.gm98.msb008.pc005\tDetuned EP 1\tGM-98\tPiano\t8\t6\t4",
    "microsoft.gm98.msb016.pc005\tE.Piano 1v\tGM-98\tPiano\t16\t6\t4",
    "microsoft.gm98.msb024.pc005\t60's E.Piano\tGM-98\tPiano\t24\t6\t4",
    "microsoft.gm98.msb000.pc006\tE.Piano 2\tGM-98\tPiano\t0\t6\t5",
    "microsoft.gm98.msb008.pc006\tDetuned EP 2\tGM-98\tPiano\t8\t6\t5",
    "microsoft.gm98.msb016.pc006\tE.Piano 2v\tGM-98\tPiano\t16\t6\t5",
    "microsoft.gm98.msb000.pc007\tHarpsichord\tGM-98\tPiano\t0\t6\t6",
    "microsoft.gm98.msb008.pc007\tCoupled Hps.\tGM-98\tPiano\t8\t6\t6",
    "microsoft.gm98.msb016.pc007\tHarpsichord\tGM-98\tPiano\t16\t6\t6",
    "microsoft.gm98.msb024.pc007\tHarpsi.o\tGM-98\tPiano\t24\t6\t6",
    "microsoft.gm98.msb000.pc008\tClav.\tGM-98\tPiano\t0\t6\t7",
    "microsoft.gm98.msb000.pc009\tCelesta\tGM-98\tChromatic Percussion\t0\t6\t8",
    "microsoft.gm98.msb000.pc010\tGlockenspiel\tGM-98\tChromatic Percussion\t0\t6\t9",
    "microsoft.gm98.msb000.pc011\tMusic Box\tGM-98\tChromatic Percussion\t0\t6\t10",
    "microsoft.gm98.msb000.pc012\tVibraphone\tGM-98\tChromatic Percussion\t0\t6\t11",
    "microsoft.gm98.msb008.pc012\tVibraphone\tGM-98\tChromatic Percussion\t8\t6\t11",
    "microsoft.gm98.msb000.pc013\tMarimba\tGM-98\tChromatic Percussion\t0\t6\t12",
    "microsoft.gm98.msb008.pc013\tMarimba\tGM-98\tChromatic Percussion\t8\t6\t12",
    "microsoft.gm98.msb000.pc014\tXylophone\tGM-98\tChromatic Percussion\t0\t6\t13",
    "microsoft.gm98.msb000.pc015\tTubular-bell\tGM-98\tChromatic Percussion\t0\t6\t14",
    "microsoft.gm98.msb008.pc015\tChurch Bell\tGM-98\tChromatic Percussion\t8\t6\t14",
    "microsoft.gm98.msb009.pc015\tCarillon\tGM-98\tChromatic Percussion\t9\t6\t14",
    "microsoft.gm98.msb000.pc016\tSantur\tGM-98\tChromatic Percussion\t0\t6\t15",
    "microsoft.gm98.msb000.pc017\tOrgan 1\tGM-98\tOrgan\t0\t6\t16",
    "microsoft.gm98.msb008.pc017\tDetuned Or.1\tGM-98\tOrgan\t8\t6\t16",
    "microsoft.gm98.msb016.pc017\t60's Organ 1\tGM-98\tOrgan\t16\t6\t16",
    "microsoft.gm98.msb032.pc017\tOrgan 4\tGM-98\tOrgan\t32\t6\t16",
    "microsoft.gm98.msb000.pc018\tOrgan 2\tGM-98\tOrgan\t0\t6\t17",
    "microsoft.gm98.msb008.pc018\tDetuned Or.2\tGM-98\tOrgan\t8\t6\t17",
    "microsoft.gm98.msb032.pc018\tOrgan 5\tGM-98\tOrgan\t32\t6\t17",
    "microsoft.gm98.msb000.pc019\tOrgan 3\tGM-98\tOrgan\t0\t6\t18",
    "microsoft.gm98.msb000.pc020\tChurch Org.1\tGM-98\tOrgan\t0\t6\t19",
    "microsoft.gm98.msb008.pc020\tChurch Org.2\tGM-98\tOrgan\t8\t6\t19",
    "microsoft.gm98.msb016.pc020\tChurch Org.3\tGM-98\tOrgan\t16\t6\t19",
    "microsoft.gm98.msb000.pc021\tReed Organ\tGM-98\tOrgan\t0\t6\t20",
    "microsoft.gm98.msb000.pc022\tAccordion Fr\tGM-98\tOrgan\t0\t6\t21",
    "microsoft.gm98.msb008.pc022\tAccordion It\tGM-98\tOrgan\t8\t6\t21",
    "microsoft.gm98.msb000.pc023\tHarmonica\tGM-98\tOrgan\t0\t6\t22",
    "microsoft.gm98.msb000.pc024\tBandoneon\tGM-98\tOrgan\t0\t6\t23",
    "microsoft.gm98.msb000.pc025\tNylon-str.Gt\tGM-98\tGuitar\t0\t6\t24",
    "microsoft.gm98.msb008.pc025\tUkulele\tGM-98\tGuitar\t8\t6\t24",
    "microsoft.gm98.msb016.pc025\tNylon Gt.o\tGM-98\tGuitar\t16\t6\t24",
    "microsoft.gm98.msb032.pc025\tNylon Gt.2\tGM-98\tGuitar\t32\t6\t24",
    "microsoft.gm98.msb000.pc026\tSteel-str.Gt\tGM-98\tGuitar\t0\t6\t25",
    "microsoft.gm98.msb008.pc026\t12-str.Gt\tGM-98\tGuitar\t8\t6\t25",
    "microsoft.gm98.msb016.pc026\tMandolin\tGM-98\tGuitar\t16\t6\t25",
    "microsoft.gm98.msb000.pc027\tJazz Gt.\tGM-98\tGuitar\t0\t6\t26",
    "microsoft.gm98.msb008.pc027\tHawaiian Gt.\tGM-98\tGuitar\t8\t6\t26",
    "microsoft.gm98.msb000.pc028\tClean Gt.\tGM-98\tGuitar\t0\t6\t27",
    "microsoft.gm98.msb008.pc028\tChorus Gt.\tGM-98\tGuitar\t8\t6\t27",
    "microsoft.gm98.msb000.pc029\tMuted Gt.\tGM-98\tGuitar\t0\t6\t28",
    "microsoft.gm98.msb008.pc029\tFunk Gt.\tGM-98\tGuitar\t8\t6\t28",
    "microsoft.gm98.msb016.pc029\tFunk Gt.2\tGM-98\tGuitar\t16\t6\t28",
    "microsoft.gm98.msb000.pc030\tOverdrive Gt\tGM-98\tGuitar\t0\t6\t29",
    "microsoft.gm98.msb000.pc031\tDistortionGt\tGM-98\tGuitar\t0\t6\t30",
    "microsoft.gm98.msb008.pc031\tFeedback Gt.\tGM-98\tGuitar\t8\t6\t30",
    "microsoft.gm98.msb000.pc032\tGt.Harmonics\tGM-98\tGuitar\t0\t6\t31",
    "microsoft.gm98.msb008.pc032\tGt. Feedback\tGM-98\tGuitar\t8\t6\t31",
    "microsoft.gm98.msb000.pc033\tAcoustic Bs.\tGM-98\tBass\t0\t6\t32",
    "microsoft.gm98.msb000.pc034\tFingered Bs.\tGM-98\tBass\t0\t6\t33",
    "microsoft.gm98.msb000.pc035\tPicked Bs.\tGM-98\tBass\t0\t6\t34",
    "microsoft.gm98.msb000.pc036\tFretless Bs.\tGM-98\tBass\t0\t6\t35",
    "microsoft.gm98.msb000.pc037\tSlap Bass 1\tGM-98\tBass\t0\t6\t36",
    "microsoft.gm98.msb000.pc038\tSlap Bass 2\tGM-98\tBass\t0\t6\t37",
    "microsoft.gm98.msb000.pc039\tSynth Bass 1\tGM-98\tBass\t0\t6\t38",
    "microsoft.gm98.msb001.pc039\tSynthBass101\tGM-98\tBass\t1\t6\t38",
    "microsoft.gm98.msb008.pc039\tSynth Bass 3\tGM-98\tBass\t8\t6\t38",
    "microsoft.gm98.msb000.pc040\tSynth Bass 2\tGM-98\tBass\t0\t6\t39",
    "microsoft.gm98.msb008.pc040\tSynth Bass 4\tGM-98\tBass\t8\t6\t39",
    "microsoft.gm98.msb016.pc040\tRubber Bass\tGM-98\tBass\t16\t6\t39",
    "microsoft.gm98.msb000.pc041\tViolin\tGM-98\tStrings / Orchestra\t0\t6\t40",
    "microsoft.gm98.msb008.pc041\tSlow Violin\tGM-98\tStrings / Orchestra\t8\t6\t40",
    "microsoft.gm98.msb000.pc042\tViola\tGM-98\tStrings / Orchestra\t0\t6\t41",
    "microsoft.gm98.msb000.pc043\tCello\tGM-98\tStrings / Orchestra\t0\t6\t42",
    "microsoft.gm98.msb000.pc044\tContrabass\tGM-98\tStrings / Orchestra\t0\t6\t43",
    "microsoft.gm98.msb000.pc045\tTremolo Str\tGM-98\tStrings / Orchestra\t0\t6\t44",
    "microsoft.gm98.msb000.pc046\tPizzicatoStr\tGM-98\tStrings / Orchestra\t0\t6\t45",
    "microsoft.gm98.msb000.pc047\tHarp\tGM-98\tStrings / Orchestra\t0\t6\t46",
    "microsoft.gm98.msb000.pc048\tTimpani\tGM-98\tStrings / Orchestra\t0\t6\t47",
    "microsoft.gm98.msb000.pc049\tStrings\tGM-98\tEnsemble\t0\t6\t48",
    "microsoft.gm98.msb008.pc049\tOrchestra\tGM-98\tEnsemble\t8\t6\t48",
    "microsoft.gm98.msb000.pc050\tSlow Strings\tGM-98\tEnsemble\t0\t6\t49",
    "microsoft.gm98.msb000.pc051\tSyn.Strings1\tGM-98\tEnsemble\t0\t6\t50",
    "microsoft.gm98.msb008.pc051\tSyn.Strings3\tGM-98\tEnsemble\t8\t6\t50",
    "microsoft.gm98.msb000.pc052\tSyn.Strings2\tGM-98\tEnsemble\t0\t6\t51",
    "microsoft.gm98.msb000.pc053\tChoir Aahs\tGM-98\tEnsemble\t0\t6\t52",
    "microsoft.gm98.msb032.pc053\tChoir Aahs 2\tGM-98\tEnsemble\t32\t6\t52",
    "microsoft.gm98.msb000.pc054\tVoice Oohs\tGM-98\tEnsemble\t0\t6\t53",
    "microsoft.gm98.msb000.pc055\tSynVox\tGM-98\tEnsemble\t0\t6\t54",
    "microsoft.gm98.msb000.pc056\tOrchestraHit\tGM-98\tEnsemble\t0\t6\t55",
    "microsoft.gm98.msb000.pc057\tTrumpet\tGM-98\tBrass\t0\t6\t56",
    "microsoft.gm98.msb000.pc058\tTrombone\tGM-98\tBrass\t0\t6\t57",
    "microsoft.gm98.msb001.pc058\tTrombone 2\tGM-98\tBrass\t1\t6\t57",
    "microsoft.gm98.msb000.pc059\tTuba\tGM-98\tBrass\t0\t6\t58",
    "microsoft.gm98.msb000.pc060\tMutedTrumpet\tGM-98\tBrass\t0\t6\t59",
    "microsoft.gm98.msb000.pc061\tFrench Horns\tGM-98\tBrass\t0\t6\t60",
    "microsoft.gm98.msb001.pc061\tFr.Horn 2\tGM-98\tBrass\t1\t6\t60",
    "microsoft.gm98.msb000.pc062\tBrass 1\tGM-98\tBrass\t0\t6\t61",
    "microsoft.gm98.msb008.pc062\tBrass 2\tGM-98\tBrass\t8\t6\t61",
    "microsoft.gm98.msb000.pc063\tSynth Brass1\tGM-98\tBrass\t0\t6\t62",
    "microsoft.gm98.msb008.pc063\tSynth Brass3\tGM-98\tBrass\t8\t6\t62",
    "microsoft.gm98.msb016.pc063\tAnalogBrass1\tGM-98\tBrass\t16\t6\t62",
    "microsoft.gm98.msb000.pc064\tSynth Brass2\tGM-98\tBrass\t0\t6\t63",
    "microsoft.gm98.msb008.pc064\tSynth Brass4\tGM-98\tBrass\t8\t6\t63",
    "microsoft.gm98.msb016.pc064\tAnalogBrass2\tGM-98\tBrass\t16\t6\t63",
    "microsoft.gm98.msb000.pc065\tSoprano Sax\tGM-98\tReed\t0\t6\t64",
    "microsoft.gm98.msb000.pc066\tAlto Sax\tGM-98\tReed\t0\t6\t65",
    "microsoft.gm98.msb000.pc067\tTenor Sax\tGM-98\tReed\t0\t6\t66",
    "microsoft.gm98.msb000.pc068\tBaritone Sax\tGM-98\tReed\t0\t6\t67",
    "microsoft.gm98.msb000.pc069\tOboe\tGM-98\tReed\t0\t6\t68",
    "microsoft.gm98.msb000.pc070\tEnglish Horn\tGM-98\tReed\t0\t6\t69",
    "microsoft.gm98.msb000.pc071\tBassoon\tGM-98\tReed\t0\t6\t70",
    "microsoft.gm98.msb000.pc072\tClarinet\tGM-98\tReed\t0\t6\t71",
    "microsoft.gm98.msb000.pc073\tPiccolo\tGM-98\tPipe\t0\t6\t72",
    "microsoft.gm98.msb000.pc074\tFlute\tGM-98\tPipe\t0\t6\t73",
    "microsoft.gm98.msb000.pc075\tRecorder\tGM-98\tPipe\t0\t6\t74",
    "microsoft.gm98.msb000.pc076\tPan Flute\tGM-98\tPipe\t0\t6\t75",
    "microsoft.gm98.msb000.pc077\tBottle Blow\tGM-98\tPipe\t0\t6\t76",
    "microsoft.gm98.msb000.pc078\tShakuhachi\tGM-98\tPipe\t0\t6\t77",
    "microsoft.gm98.msb000.pc079\tWhistle\tGM-98\tPipe\t0\t6\t78",
    "microsoft.gm98.msb000.pc080\tOcarina\tGM-98\tPipe\t0\t6\t79",
    "microsoft.gm98.msb000.pc081\tSquare Wave\tGM-98\tSynth Lead\t0\t6\t80",
    "microsoft.gm98.msb001.pc081\tSquare\tGM-98\tSynth Lead\t1\t6\t80",
    "microsoft.gm98.msb008.pc081\tSine Wave\tGM-98\tSynth Lead\t8\t6\t80",
    "microsoft.gm98.msb000.pc082\tSaw Wave\tGM-98\tSynth Lead\t0\t6\t81",
    "microsoft.gm98.msb001.pc082\tSaw\tGM-98\tSynth Lead\t1\t6\t81",
    "microsoft.gm98.msb008.pc082\tDoctor Solo\tGM-98\tSynth Lead\t8\t6\t81",
    "microsoft.gm98.msb000.pc083\tSyn.Calliope\tGM-98\tSynth Lead\t0\t6\t82",
    "microsoft.gm98.msb000.pc084\tChiffer Lead\tGM-98\tSynth Lead\t0\t6\t83",
    "microsoft.gm98.msb000.pc085\tCharang\tGM-98\tSynth Lead\t0\t6\t84",
    "microsoft.gm98.msb000.pc086\tSolo Vox\tGM-98\tSynth Lead\t0\t6\t85",
    "microsoft.gm98.msb000.pc087\t5th Saw Wave\tGM-98\tSynth Lead\t0\t6\t86",
    "microsoft.gm98.msb000.pc088\tBass & Lead\tGM-98\tSynth Lead\t0\t6\t87",
    "microsoft.gm98.msb000.pc089\tFantasia\tGM-98\tSynth Pad\t0\t6\t88",
    "microsoft.gm98.msb000.pc090\tWarm Pad\tGM-98\tSynth Pad\t0\t6\t89",
    "microsoft.gm98.msb000.pc091\tPolysynth\tGM-98\tSynth Pad\t0\t6\t90",
    "microsoft.gm98.msb000.pc092\tSpace Voice\tGM-98\tSynth Pad\t0\t6\t91",
    "microsoft.gm98.msb000.pc093\tBowed Glass\tGM-98\tSynth Pad\t0\t6\t92",
    "microsoft.gm98.msb000.pc094\tMetal Pad\tGM-98\tSynth Pad\t0\t6\t93",
    "microsoft.gm98.msb000.pc095\tHalo Pad\tGM-98\tSynth Pad\t0\t6\t94",
    "microsoft.gm98.msb000.pc096\tSweep Pad\tGM-98\tSynth Pad\t0\t6\t95",
    "microsoft.gm98.msb000.pc097\tIce Rain\tGM-98\tSynth SFX\t0\t6\t96",
    "microsoft.gm98.msb000.pc098\tSoundtrack\tGM-98\tSynth SFX\t0\t6\t97",
    "microsoft.gm98.msb000.pc099\tCrystal\tGM-98\tSynth SFX\t0\t6\t98",
    "microsoft.gm98.msb001.pc099\tSyn Mallet\tGM-98\tSynth SFX\t1\t6\t98",
    "microsoft.gm98.msb000.pc100\tAtmosphere\tGM-98\tSynth SFX\t0\t6\t99",
    "microsoft.gm98.msb000.pc101\tBrightness\tGM-98\tSynth SFX\t0\t6\t100",
    "microsoft.gm98.msb000.pc102\tGoblin\tGM-98\tSynth SFX\t0\t6\t101",
    "microsoft.gm98.msb000.pc103\tEcho Drops\tGM-98\tSynth SFX\t0\t6\t102",
    "microsoft.gm98.msb001.pc103\tEcho Bell\tGM-98\tSynth SFX\t1\t6\t102",
    "microsoft.gm98.msb002.pc103\tEcho Pan\tGM-98\tSynth SFX\t2\t6\t102",
    "microsoft.gm98.msb000.pc104\tStar Theme\tGM-98\tSynth SFX\t0\t6\t103",
    "microsoft.gm98.msb000.pc105\tSitar\tGM-98\tEthnic\t0\t6\t104",
    "microsoft.gm98.msb001.pc105\tSitar 2\tGM-98\tEthnic\t1\t6\t104",
    "microsoft.gm98.msb000.pc106\tBanjo\tGM-98\tEthnic\t0\t6\t105",
    "microsoft.gm98.msb000.pc107\tShamisen\tGM-98\tEthnic\t0\t6\t106",
    "microsoft.gm98.msb000.pc108\tKoto\tGM-98\tEthnic\t0\t6\t107",
    "microsoft.gm98.msb008.pc108\tTaisho Koto\tGM-98\tEthnic\t8\t6\t107",
    "microsoft.gm98.msb000.pc109\tKalimba\tGM-98\tEthnic\t0\t6\t108",
    "microsoft.gm98.msb000.pc110\tBagpipe\tGM-98\tEthnic\t0\t6\t109",
    "microsoft.gm98.msb000.pc111\tFiddle\tGM-98\tEthnic\t0\t6\t110",
    "microsoft.gm98.msb000.pc112\tShanai\tGM-98\tEthnic\t0\t6\t111",
    "microsoft.gm98.msb000.pc113\tTinkle Bell\tGM-98\tPercussive\t0\t6\t112",
    "microsoft.gm98.msb000.pc114\tAgogo\tGM-98\tPercussive\t0\t6\t113",
    "microsoft.gm98.msb000.pc115\tSteel Drums\tGM-98\tPercussive\t0\t6\t114",
    "microsoft.gm98.msb000.pc116\tWoodblock\tGM-98\tPercussive\t0\t6\t115",
    "microsoft.gm98.msb008.pc116\tCastanets\tGM-98\tPercussive\t8\t6\t115",
    "microsoft.gm98.msb000.pc117\tTaiko\tGM-98\tPercussive\t0\t6\t116",
    "microsoft.gm98.msb008.pc117\tConcert BD\tGM-98\tPercussive\t8\t6\t116",
    "microsoft.gm98.msb000.pc118\tMelo. Tom 1\tGM-98\tPercussive\t0\t6\t117",
    "microsoft.gm98.msb008.pc118\tMelo. Tom 2\tGM-98\tPercussive\t8\t6\t117",
    "microsoft.gm98.msb000.pc119\tSynth Drum\tGM-98\tPercussive\t0\t6\t118",
    "microsoft.gm98.msb008.pc119\t808 Tom\tGM-98\tPercussive\t8\t6\t118",
    "microsoft.gm98.msb009.pc119\tElec Perc.\tGM-98\tPercussive\t9\t6\t118",
    "microsoft.gm98.msb000.pc120\tReverse Cym.\tGM-98\tPercussive\t0\t6\t119",
    "microsoft.gm98.msb000.pc121\tGt.FretNoise\tGM-98\tSFX\t0\t6\t120",
    "microsoft.gm98.msb001.pc121\tGt.Cut Noise\tGM-98\tSFX\t1\t6\t120",
    "microsoft.gm98.msb002.pc121\tString Slap\tGM-98\tSFX\t2\t6\t120",
    "microsoft.gm98.msb000.pc122\tBreath Noise\tGM-98\tSFX\t0\t6\t121",
    "microsoft.gm98.msb001.pc122\tFl.Key Click\tGM-98\tSFX\t1\t6\t121",
    "microsoft.gm98.msb000.pc123\tSeashore\tGM-98\tSFX\t0\t6\t122",
    "microsoft.gm98.msb001.pc123\tRain\tGM-98\tSFX\t1\t6\t122",
    "microsoft.gm98.msb002.pc123\tThunder\tGM-98\tSFX\t2\t6\t122",
    "microsoft.gm98.msb003.pc123\tWind\tGM-98\tSFX\t3\t6\t122",
    "microsoft.gm98.msb004.pc123\tStream\tGM-98\tSFX\t4\t6\t122",
    "microsoft.gm98.msb005.pc123\tBubble\tGM-98\tSFX\t5\t6\t122",
    "microsoft.gm98.msb000.pc124\tBird\tGM-98\tSFX\t0\t6\t123",
    "microsoft.gm98.msb001.pc124\tDog\tGM-98\tSFX\t1\t6\t123",
    "microsoft.gm98.msb002.pc124\tHorse-Gallop\tGM-98\tSFX\t2\t6\t123",
    "microsoft.gm98.msb003.pc124\tBird 2\tGM-98\tSFX\t3\t6\t123",
    "microsoft.gm98.msb000.pc125\tTelephone 1\tGM-98\tSFX\t0\t6\t124",
    "microsoft.gm98.msb001.pc125\tTelephone 2\tGM-98\tSFX\t1\t6\t124",
    "microsoft.gm98.msb002.pc125\tDoorCreaking\tGM-98\tSFX\t2\t6\t124",
    "microsoft.gm98.msb003.pc125\tDoor\tGM-98\tSFX\t3\t6\t124",
    "microsoft.gm98.msb004.pc125\tScratch\tGM-98\tSFX\t4\t6\t124",
    "microsoft.gm98.msb005.pc125\tWind Chimes\tGM-98\tSFX\t5\t6\t124",
    "microsoft.gm98.msb000.pc126\tHelicopter\tGM-98\tSFX\t0\t6\t125",
    "microsoft.gm98.msb001.pc126\tCar-Engine\tGM-98\tSFX\t1\t6\t125",
    "microsoft.gm98.msb002.pc126\tCar-Stop\tGM-98\tSFX\t2\t6\t125",
    "microsoft.gm98.msb003.pc126\tCar-Pass\tGM-98\tSFX\t3\t6\t125",
    "microsoft.gm98.msb004.pc126\tCar-Crash\tGM-98\tSFX\t4\t6\t125",
    "microsoft.gm98.msb005.pc126\tSiren\tGM-98\tSFX\t5\t6\t125",
    "microsoft.gm98.msb006.pc126\tTrain\tGM-98\tSFX\t6\t6\t125",
    "microsoft.gm98.msb007.pc126\tJetplane\tGM-98\tSFX\t7\t6\t125",
    "microsoft.gm98.msb008.pc126\tStarship\tGM-98\tSFX\t8\t6\t125",
    "microsoft.gm98.msb009.pc126\tBurst Noise\tGM-98\tSFX\t9\t6\t125",
    "microsoft.gm98.msb000.pc127\tApplause\tGM-98\tSFX\t0\t6\t126",
    "microsoft.gm98.msb001.pc127\tLaughing\tGM-98\tSFX\t1\t6\t126",
    "microsoft.gm98.msb002.pc127\tScreaming\tGM-98\tSFX\t2\t6\t126",
    "microsoft.gm98.msb003.pc127\tPunch\tGM-98\tSFX\t3\t6\t126",
    "microsoft.gm98.msb004.pc127\tHeart Beat\tGM-98\tSFX\t4\t6\t126",
    "microsoft.gm98.msb005.pc127\tFootsteps\tGM-98\tSFX\t5\t6\t126",
    "microsoft.gm98.msb000.pc128\tGun Shot\tGM-98\tSFX\t0\t6\t127",
    "microsoft.gm98.msb001.pc128\tMachine Gun\tGM-98\tSFX\t1\t6\t127",
    "microsoft.gm98.msb002.pc128\tLasergun\tGM-98\tSFX\t2\t6\t127",
    "microsoft.gm98.msb003.pc128\tExplosion\tGM-98\tSFX\t3\t6\t127",
    "microsoft.gm98.drums.pc001\tStandard\tGM-98\tDrum Kit\t0\t7\t0\tdrum-kit",
    "microsoft.gm98.drums.pc009\tRoom\tGM-98\tDrum Kit\t0\t7\t8\tdrum-kit",
    "microsoft.gm98.drums.pc017\tPower\tGM-98\tDrum Kit\t0\t7\t16\tdrum-kit",
    "microsoft.gm98.drums.pc025\tElectronic\tGM-98\tDrum Kit\t0\t7\t24\tdrum-kit",
    "microsoft.gm98.drums.pc026\tTR-808\tGM-98\tDrum Kit\t0\t7\t25\tdrum-kit",
    "microsoft.gm98.drums.pc033\tJazz\tGM-98\tDrum Kit\t0\t7\t32\tdrum-kit",
    "microsoft.gm98.drums.pc041\tBrush\tGM-98\tDrum Kit\t0\t7\t40\tdrum-kit",
    "microsoft.gm98.drums.pc049\tOrchestra\tGM-98\tDrum Kit\t0\t7\t48\tdrum-kit",
    "microsoft.gm98.drums.pc057\tSFX\tGM-98\tDrum Kit\t0\t7\t56\tdrum-kit",
    "roland.sc88.sc88-map.msb000.pc001\tPiano 1\tSC-88 / Native alpha\tPiano\t0\t2\t0",
    "roland.sc88.sc88-map.msb000.pc002\tPiano 2\tSC-88 / Native alpha\tPiano\t0\t2\t1",
    "roland.sc88.sc88-map.msb000.pc003\tPiano 3\tSC-88 / Native alpha\tPiano\t0\t2\t2",
    "roland.sc88.sc88-map.msb000.pc004\tHonky-tonk\tSC-88 / Native alpha\tPiano\t0\t2\t3",
    "roland.sc88.sc88-map.msb000.pc005\tE.Piano 1\tSC-88 / Native alpha\tPiano\t0\t2\t4",
    "roland.sc88.sc88-map.msb000.pc006\tE.Piano 2\tSC-88 / Native alpha\tPiano\t0\t2\t5",
    "roland.sc88.sc88-map.msb000.pc007\tHarpsichord\tSC-88 / Native alpha\tPiano\t0\t2\t6",
    "roland.sc88.sc88-map.msb000.pc008\tClav.\tSC-88 / Native alpha\tPiano\t0\t2\t7",
    "roland.sc88.sc88-map.msb000.pc009\tCelesta\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t8",
    "roland.sc88.sc88-map.msb000.pc010\tGlockenspiel\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t9",
    "roland.sc88.sc88-map.msb000.pc011\tMusic Box\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t10",
    "roland.sc88.sc88-map.msb000.pc012\tVibraphone\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t11",
    "roland.sc88.sc88-map.msb000.pc013\tMarimba\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t12",
    "roland.sc88.sc88-map.msb000.pc014\tXylophone\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t13",
    "roland.sc88.sc88-map.msb000.pc015\tTubular-bell\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t14",
    "roland.sc88.sc88-map.msb000.pc016\tSantur\tSC-88 / Native alpha\tChromatic Percussion\t0\t2\t15",
    "roland.sc88.sc88-map.msb000.pc017\tOrgan 1\tSC-88 / Native alpha\tOrgan\t0\t2\t16",
    "roland.sc88.sc88-map.msb000.pc018\tOrgan 2\tSC-88 / Native alpha\tOrgan\t0\t2\t17",
    "roland.sc88.sc88-map.msb000.pc019\tOrgan 3\tSC-88 / Native alpha\tOrgan\t0\t2\t18",
    "roland.sc88.sc88-map.msb000.pc020\tChurch Org.1\tSC-88 / Native alpha\tOrgan\t0\t2\t19",
    "roland.sc88.sc88-map.msb000.pc021\tReed Organ\tSC-88 / Native alpha\tOrgan\t0\t2\t20",
    "roland.sc88.sc88-map.msb000.pc022\tAccordion Fr\tSC-88 / Native alpha\tOrgan\t0\t2\t21",
    "roland.sc88.sc88-map.msb000.pc023\tHarmonica\tSC-88 / Native alpha\tOrgan\t0\t2\t22",
    "roland.sc88.sc88-map.msb000.pc024\tBandoneon\tSC-88 / Native alpha\tOrgan\t0\t2\t23",
    "roland.sc88.sc88-map.msb000.pc025\tNylon-str.Gt\tSC-88 / Native alpha\tGuitar\t0\t2\t24",
    "roland.sc88.sc88-map.msb000.pc026\tSteel-str.Gt\tSC-88 / Native alpha\tGuitar\t0\t2\t25",
    "roland.sc88.sc88-map.msb000.pc027\tJazz Gt.\tSC-88 / Native alpha\tGuitar\t0\t2\t26",
    "roland.sc88.sc88-map.msb000.pc028\tClean Gt.\tSC-88 / Native alpha\tGuitar\t0\t2\t27",
    "roland.sc88.sc88-map.msb000.pc029\tMuted Gt.\tSC-88 / Native alpha\tGuitar\t0\t2\t28",
    "roland.sc88.sc88-map.msb000.pc030\tOverdrive Gt\tSC-88 / Native alpha\tGuitar\t0\t2\t29",
    "roland.sc88.sc88-map.msb000.pc031\tDistortionGt\tSC-88 / Native alpha\tGuitar\t0\t2\t30",
    "roland.sc88.sc88-map.msb000.pc032\tGt.Harmonics\tSC-88 / Native alpha\tGuitar\t0\t2\t31",
    "roland.sc88.sc88-map.msb000.pc033\tAcoustic Bs.\tSC-88 / Native alpha\tBass\t0\t2\t32",
    "roland.sc88.sc88-map.msb000.pc034\tFingered Bs.\tSC-88 / Native alpha\tBass\t0\t2\t33",
    "roland.sc88.sc88-map.msb000.pc035\tPicked Bass\tSC-88 / Native alpha\tBass\t0\t2\t34",
    "roland.sc88.sc88-map.msb000.pc036\tFretless Bs.\tSC-88 / Native alpha\tBass\t0\t2\t35",
    "roland.sc88.sc88-map.msb000.pc037\tSlap Bass 1\tSC-88 / Native alpha\tBass\t0\t2\t36",
    "roland.sc88.sc88-map.msb000.pc038\tSlap Bass 2\tSC-88 / Native alpha\tBass\t0\t2\t37",
    "roland.sc88.sc88-map.msb000.pc039\tSynth Bass 1\tSC-88 / Native alpha\tBass\t0\t2\t38",
    "roland.sc88.sc88-map.msb000.pc040\tSynth Bass 2\tSC-88 / Native alpha\tBass\t0\t2\t39",
    "roland.sc88.sc88-map.msb000.pc041\tViolin\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t40",
    "roland.sc88.sc88-map.msb000.pc042\tViola\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t41",
    "roland.sc88.sc88-map.msb000.pc043\tCello\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t42",
    "roland.sc88.sc88-map.msb000.pc044\tContrabass\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t43",
    "roland.sc88.sc88-map.msb000.pc045\tTremolo Str\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t44",
    "roland.sc88.sc88-map.msb000.pc046\tPizzicatoStr\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t45",
    "roland.sc88.sc88-map.msb000.pc047\tHarp\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t46",
    "roland.sc88.sc88-map.msb000.pc048\tTimpani\tSC-88 / Native alpha\tStrings / Orchestra\t0\t2\t47",
    "roland.sc88.sc88-map.msb000.pc049\tStrings\tSC-88 / Native alpha\tEnsemble\t0\t2\t48",
    "roland.sc88.sc88-map.msb000.pc050\tSlow Strings\tSC-88 / Native alpha\tEnsemble\t0\t2\t49",
    "roland.sc88.sc88-map.msb000.pc051\tSyn.Strings1\tSC-88 / Native alpha\tEnsemble\t0\t2\t50",
    "roland.sc88.sc88-map.msb000.pc052\tSyn.Strings2\tSC-88 / Native alpha\tEnsemble\t0\t2\t51",
    "roland.sc88.sc88-map.msb000.pc053\tChoir Aahs\tSC-88 / Native alpha\tEnsemble\t0\t2\t52",
    "roland.sc88.sc88-map.msb000.pc054\tVoice Oohs\tSC-88 / Native alpha\tEnsemble\t0\t2\t53",
    "roland.sc88.sc88-map.msb000.pc055\tSynVox\tSC-88 / Native alpha\tEnsemble\t0\t2\t54",
    "roland.sc88.sc88-map.msb000.pc056\tOrchestraHit\tSC-88 / Native alpha\tEnsemble\t0\t2\t55",
    "roland.sc88.sc88-map.msb000.pc057\tTrumpet\tSC-88 / Native alpha\tBrass\t0\t2\t56",
    "roland.sc88.sc88-map.msb000.pc058\tTrombone\tSC-88 / Native alpha\tBrass\t0\t2\t57",
    "roland.sc88.sc88-map.msb000.pc059\tTuba\tSC-88 / Native alpha\tBrass\t0\t2\t58",
    "roland.sc88.sc88-map.msb000.pc060\tMutedTrumpet\tSC-88 / Native alpha\tBrass\t0\t2\t59",
    "roland.sc88.sc88-map.msb000.pc061\tFrench Horns\tSC-88 / Native alpha\tBrass\t0\t2\t60",
    "roland.sc88.sc88-map.msb000.pc062\tBrass 1\tSC-88 / Native alpha\tBrass\t0\t2\t61",
    "roland.sc88.sc88-map.msb000.pc063\tSynth Brass1\tSC-88 / Native alpha\tBrass\t0\t2\t62",
    "roland.sc88.sc88-map.msb000.pc064\tSynth Brass2\tSC-88 / Native alpha\tBrass\t0\t2\t63",
    "roland.sc88.sc88-map.msb000.pc065\tSoprano Sax\tSC-88 / Native alpha\tReed\t0\t2\t64",
    "roland.sc88.sc88-map.msb000.pc066\tAlto Sax\tSC-88 / Native alpha\tReed\t0\t2\t65",
    "roland.sc88.sc88-map.msb000.pc067\tTenor Sax\tSC-88 / Native alpha\tReed\t0\t2\t66",
    "roland.sc88.sc88-map.msb000.pc068\tBaritone Sax\tSC-88 / Native alpha\tReed\t0\t2\t67",
    "roland.sc88.sc88-map.msb000.pc069\tOboe\tSC-88 / Native alpha\tReed\t0\t2\t68",
    "roland.sc88.sc88-map.msb000.pc070\tEnglish Horn\tSC-88 / Native alpha\tReed\t0\t2\t69",
    "roland.sc88.sc88-map.msb000.pc071\tBassoon\tSC-88 / Native alpha\tReed\t0\t2\t70",
    "roland.sc88.sc88-map.msb000.pc072\tClarinet\tSC-88 / Native alpha\tReed\t0\t2\t71",
    "roland.sc88.sc88-map.msb000.pc073\tPiccolo\tSC-88 / Native alpha\tPipe\t0\t2\t72",
    "roland.sc88.sc88-map.msb000.pc074\tFlute\tSC-88 / Native alpha\tPipe\t0\t2\t73",
    "roland.sc88.sc88-map.msb000.pc075\tRecorder\tSC-88 / Native alpha\tPipe\t0\t2\t74",
    "roland.sc88.sc88-map.msb000.pc076\tPan Flute\tSC-88 / Native alpha\tPipe\t0\t2\t75",
    "roland.sc88.sc88-map.msb000.pc077\tBottle Blow\tSC-88 / Native alpha\tPipe\t0\t2\t76",
    "roland.sc88.sc88-map.msb000.pc078\tShakuhachi\tSC-88 / Native alpha\tPipe\t0\t2\t77",
    "roland.sc88.sc88-map.msb000.pc079\tWhistle\tSC-88 / Native alpha\tPipe\t0\t2\t78",
    "roland.sc88.sc88-map.msb000.pc080\tOcarina\tSC-88 / Native alpha\tPipe\t0\t2\t79",
    "roland.sc88.sc88-map.msb000.pc081\tSquare Wave\tSC-88 / Native alpha\tSynth Lead\t0\t2\t80",
    "roland.sc88.sc88-map.msb000.pc082\tSaw Wave\tSC-88 / Native alpha\tSynth Lead\t0\t2\t81",
    "roland.sc88.sc88-map.msb000.pc083\tSyn.Calliope\tSC-88 / Native alpha\tSynth Lead\t0\t2\t82",
    "roland.sc88.sc88-map.msb000.pc084\tChiffer Lead\tSC-88 / Native alpha\tSynth Lead\t0\t2\t83",
    "roland.sc88.sc88-map.msb000.pc085\tCharang\tSC-88 / Native alpha\tSynth Lead\t0\t2\t84",
    "roland.sc88.sc88-map.msb000.pc086\tSolo Vox\tSC-88 / Native alpha\tSynth Lead\t0\t2\t85",
    "roland.sc88.sc88-map.msb000.pc087\t5th Saw Wave\tSC-88 / Native alpha\tSynth Lead\t0\t2\t86",
    "roland.sc88.sc88-map.msb000.pc088\tBass & Lead\tSC-88 / Native alpha\tSynth Lead\t0\t2\t87",
    "roland.sc88.sc88-map.msb000.pc089\tFantasia\tSC-88 / Native alpha\tSynth Pad\t0\t2\t88",
    "roland.sc88.sc88-map.msb000.pc090\tWarm Pad\tSC-88 / Native alpha\tSynth Pad\t0\t2\t89",
    "roland.sc88.sc88-map.msb000.pc091\tPolysynth\tSC-88 / Native alpha\tSynth Pad\t0\t2\t90",
    "roland.sc88.sc88-map.msb000.pc092\tSpace Voice\tSC-88 / Native alpha\tSynth Pad\t0\t2\t91",
    "roland.sc88.sc88-map.msb000.pc093\tBowed Glass\tSC-88 / Native alpha\tSynth Pad\t0\t2\t92",
    "roland.sc88.sc88-map.msb000.pc094\tMetal Pad\tSC-88 / Native alpha\tSynth Pad\t0\t2\t93",
    "roland.sc88.sc88-map.msb000.pc095\tHalo Pad\tSC-88 / Native alpha\tSynth Pad\t0\t2\t94",
    "roland.sc88.sc88-map.msb000.pc096\tSweep Pad\tSC-88 / Native alpha\tSynth Pad\t0\t2\t95",
    "roland.sc88.sc88-map.msb000.pc097\tIce Rain\tSC-88 / Native alpha\tSynth SFX\t0\t2\t96",
    "roland.sc88.sc88-map.msb000.pc098\tSoundtrack\tSC-88 / Native alpha\tSynth SFX\t0\t2\t97",
    "roland.sc88.sc88-map.msb000.pc099\tCrystal\tSC-88 / Native alpha\tSynth SFX\t0\t2\t98",
    "roland.sc88.sc88-map.msb000.pc100\tAtmosphere\tSC-88 / Native alpha\tSynth SFX\t0\t2\t99",
    "roland.sc88.sc88-map.msb000.pc101\tBrightness\tSC-88 / Native alpha\tSynth SFX\t0\t2\t100",
    "roland.sc88.sc88-map.msb000.pc102\tGoblin\tSC-88 / Native alpha\tSynth SFX\t0\t2\t101",
    "roland.sc88.sc88-map.msb000.pc103\tEcho Drops\tSC-88 / Native alpha\tSynth SFX\t0\t2\t102",
    "roland.sc88.sc88-map.msb000.pc104\tStar Theme\tSC-88 / Native alpha\tSynth SFX\t0\t2\t103",
    "roland.sc88.sc88-map.msb000.pc105\tSitar\tSC-88 / Native alpha\tEthnic\t0\t2\t104",
    "roland.sc88.sc88-map.msb000.pc106\tBanjo\tSC-88 / Native alpha\tEthnic\t0\t2\t105",
    "roland.sc88.sc88-map.msb000.pc107\tShamisen\tSC-88 / Native alpha\tEthnic\t0\t2\t106",
    "roland.sc88.sc88-map.msb000.pc108\tKoto\tSC-88 / Native alpha\tEthnic\t0\t2\t107",
    "roland.sc88.sc88-map.msb000.pc109\tKalimba\tSC-88 / Native alpha\tEthnic\t0\t2\t108",
    "roland.sc88.sc88-map.msb000.pc110\tBagpipe\tSC-88 / Native alpha\tEthnic\t0\t2\t109",
    "roland.sc88.sc88-map.msb000.pc111\tFiddle\tSC-88 / Native alpha\tEthnic\t0\t2\t110",
    "roland.sc88.sc88-map.msb000.pc112\tShanai\tSC-88 / Native alpha\tEthnic\t0\t2\t111",
    "roland.sc88.sc88-map.msb000.pc113\tTinkle Bell\tSC-88 / Native alpha\tPercussive\t0\t2\t112",
    "roland.sc88.sc88-map.msb000.pc114\tAgogo\tSC-88 / Native alpha\tPercussive\t0\t2\t113",
    "roland.sc88.sc88-map.msb000.pc115\tSteel Drums\tSC-88 / Native alpha\tPercussive\t0\t2\t114",
    "roland.sc88.sc88-map.msb000.pc116\tWoodblock\tSC-88 / Native alpha\tPercussive\t0\t2\t115",
    "roland.sc88.sc88-map.msb000.pc117\tTaiko\tSC-88 / Native alpha\tPercussive\t0\t2\t116",
    "roland.sc88.sc88-map.msb000.pc118\tMelo. Tom 1\tSC-88 / Native alpha\tPercussive\t0\t2\t117",
    "roland.sc88.sc88-map.msb000.pc119\tSynth Drum\tSC-88 / Native alpha\tPercussive\t0\t2\t118",
    "roland.sc88.sc88-map.msb000.pc120\tReverse Cym.\tSC-88 / Native alpha\tPercussive\t0\t2\t119",
    "roland.sc88.sc88-map.msb000.pc121\tGt.FretNoise\tSC-88 / Native alpha\tSFX\t0\t2\t120",
    "roland.sc88.sc88-map.msb000.pc122\tBreath Noise\tSC-88 / Native alpha\tSFX\t0\t2\t121",
    "roland.sc88.sc88-map.msb000.pc123\tSeashore\tSC-88 / Native alpha\tSFX\t0\t2\t122",
    "roland.sc88.sc88-map.msb000.pc124\tBird\tSC-88 / Native alpha\tSFX\t0\t2\t123",
    "roland.sc88.sc88-map.msb000.pc125\tTelephone 1\tSC-88 / Native alpha\tSFX\t0\t2\t124",
    "roland.sc88.sc88-map.msb000.pc126\tHelicopter\tSC-88 / Native alpha\tSFX\t0\t2\t125",
    "roland.sc88.sc88-map.msb000.pc127\tApplause\tSC-88 / Native alpha\tSFX\t0\t2\t126",
    "roland.sc88.sc88-map.msb000.pc128\tGun Shot\tSC-88 / Native alpha\tSFX\t0\t2\t127",
    "roland.sc88.sc88-map.msb001.pc003\tEG+Rhodes 1\tSC-88 / Native alpha\tPiano\t1\t2\t2",
    "roland.sc88.sc88-map.msb001.pc012\tHard Vibe\tSC-88 / Native alpha\tChromatic Percussion\t1\t2\t11",
    "roland.sc88.sc88-map.msb001.pc016\tSantur 2\tSC-88 / Native alpha\tChromatic Percussion\t1\t2\t15",
    "roland.sc88.sc88-map.msb001.pc017\tOrgan 101\tSC-88 / Native alpha\tOrgan\t1\t2\t16",
    "roland.sc88.sc88-map.msb001.pc018\tOrgan 201\tSC-88 / Native alpha\tOrgan\t1\t2\t17",
    "roland.sc88.sc88-map.msb001.pc023\tHarmonica 2\tSC-88 / Native alpha\tOrgan\t1\t2\t22",
    "roland.sc88.sc88-map.msb001.pc027\tMellow Gt.\tSC-88 / Native alpha\tGuitar\t1\t2\t26",
    "roland.sc88.sc88-map.msb001.pc029\tMuted Dis.Gt\tSC-88 / Native alpha\tGuitar\t1\t2\t28",
    "roland.sc88.sc88-map.msb001.pc031\tDist. Gt2\tSC-88 / Native alpha\tGuitar\t1\t2\t30",
    "roland.sc88.sc88-map.msb001.pc034\tFingered Bs2\tSC-88 / Native alpha\tBass\t1\t2\t33",
    "roland.sc88.sc88-map.msb001.pc036\tFretless Bs2\tSC-88 / Native alpha\tBass\t1\t2\t35",
    "roland.sc88.sc88-map.msb001.pc039\tSynthBass101\tSC-88 / Native alpha\tBass\t1\t2\t38",
    "roland.sc88.sc88-map.msb001.pc040\tSynthBass201\tSC-88 / Native alpha\tBass\t1\t2\t39",
    "roland.sc88.sc88-map.msb001.pc049\tStrings 2\tSC-88 / Native alpha\tEnsemble\t1\t2\t48",
    "roland.sc88.sc88-map.msb001.pc050\tSlowStrings2\tSC-88 / Native alpha\tEnsemble\t1\t2\t49",
    "roland.sc88.sc88-map.msb001.pc051\tOB Strings\tSC-88 / Native alpha\tEnsemble\t1\t2\t50",
    "roland.sc88.sc88-map.msb001.pc057\tTrumpet 2\tSC-88 / Native alpha\tBrass\t1\t2\t56",
    "roland.sc88.sc88-map.msb001.pc058\tTrombone 2\tSC-88 / Native alpha\tBrass\t1\t2\t57",
    "roland.sc88.sc88-map.msb001.pc059\tTuba 2\tSC-88 / Native alpha\tBrass\t1\t2\t58",
    "roland.sc88.sc88-map.msb001.pc061\tFr.Horn 2\tSC-88 / Native alpha\tBrass\t1\t2\t60",
    "roland.sc88.sc88-map.msb001.pc063\tPoly Brass\tSC-88 / Native alpha\tBrass\t1\t2\t62",
    "roland.sc88.sc88-map.msb001.pc064\tSoft Brass\tSC-88 / Native alpha\tBrass\t1\t2\t63",
    "roland.sc88.sc88-map.msb001.pc081\tSquare\tSC-88 / Native alpha\tSynth Lead\t1\t2\t80",
    "roland.sc88.sc88-map.msb001.pc082\tSaw\tSC-88 / Native alpha\tSynth Lead\t1\t2\t81",
    "roland.sc88.sc88-map.msb001.pc083\tVent Synth\tSC-88 / Native alpha\tSynth Lead\t1\t2\t82",
    "roland.sc88.sc88-map.msb001.pc087\tBig Fives\tSC-88 / Native alpha\tSynth Lead\t1\t2\t86",
    "roland.sc88.sc88-map.msb001.pc088\tBig & Raw\tSC-88 / Native alpha\tSynth Lead\t1\t2\t87",
    "roland.sc88.sc88-map.msb001.pc089\tFantasia 2\tSC-88 / Native alpha\tSynth Pad\t1\t2\t88",
    "roland.sc88.sc88-map.msb001.pc090\tThick Pad\tSC-88 / Native alpha\tSynth Pad\t1\t2\t89",
    "roland.sc88.sc88-map.msb001.pc091\t80's PolySyn\tSC-88 / Native alpha\tSynth Pad\t1\t2\t90",
    "roland.sc88.sc88-map.msb001.pc092\tHeaven II\tSC-88 / Native alpha\tSynth Pad\t1\t2\t91",
    "roland.sc88.sc88-map.msb001.pc094\tTine Pad\tSC-88 / Native alpha\tSynth Pad\t1\t2\t93",
    "roland.sc88.sc88-map.msb001.pc096\tPolar Pad\tSC-88 / Native alpha\tSynth Pad\t1\t2\t95",
    "roland.sc88.sc88-map.msb001.pc097\tHarmo Rain\tSC-88 / Native alpha\tSynth SFX\t1\t2\t96",
    "roland.sc88.sc88-map.msb001.pc098\tAncestral\tSC-88 / Native alpha\tSynth SFX\t1\t2\t97",
    "roland.sc88.sc88-map.msb001.pc099\tSyn Mallet\tSC-88 / Native alpha\tSynth SFX\t1\t2\t98",
    "roland.sc88.sc88-map.msb001.pc100\tWarm Atmos\tSC-88 / Native alpha\tSynth SFX\t1\t2\t99",
    "roland.sc88.sc88-map.msb001.pc102\tGoblinson\tSC-88 / Native alpha\tSynth SFX\t1\t2\t101",
    "roland.sc88.sc88-map.msb001.pc103\tEcho Bell\tSC-88 / Native alpha\tSynth SFX\t1\t2\t102",
    "roland.sc88.sc88-map.msb001.pc104\tStar Theme 2\tSC-88 / Native alpha\tSynth SFX\t1\t2\t103",
    "roland.sc88.sc88-map.msb001.pc105\tSitar 2\tSC-88 / Native alpha\tEthnic\t1\t2\t104",
    "roland.sc88.sc88-map.msb001.pc106\tMuted Banjo\tSC-88 / Native alpha\tEthnic\t1\t2\t105",
    "roland.sc88.sc88-map.msb001.pc107\tTsugaru\tSC-88 / Native alpha\tEthnic\t1\t2\t106",
    "roland.sc88.sc88-map.msb001.pc112\tShanai 2\tSC-88 / Native alpha\tEthnic\t1\t2\t111",
    "roland.sc88.sc88-map.msb001.pc118\tReal Tom\tSC-88 / Native alpha\tPercussive\t1\t2\t117",
    "roland.sc88.sc88-map.msb001.pc120\tReverse Cym2\tSC-88 / Native alpha\tPercussive\t1\t2\t119",
    "roland.sc88.sc88-map.msb001.pc121\tGt.Cut Noise\tSC-88 / Native alpha\tSFX\t1\t2\t120",
    "roland.sc88.sc88-map.msb001.pc122\tFl.Key Click\tSC-88 / Native alpha\tSFX\t1\t2\t121",
    "roland.sc88.sc88-map.msb001.pc123\tRain\tSC-88 / Native alpha\tSFX\t1\t2\t122",
    "roland.sc88.sc88-map.msb001.pc124\tDog\tSC-88 / Native alpha\tSFX\t1\t2\t123",
    "roland.sc88.sc88-map.msb001.pc125\tTelephone 2\tSC-88 / Native alpha\tSFX\t1\t2\t124",
    "roland.sc88.sc88-map.msb001.pc126\tCar-Engine\tSC-88 / Native alpha\tSFX\t1\t2\t125",
    "roland.sc88.sc88-map.msb001.pc127\tLaughing\tSC-88 / Native alpha\tSFX\t1\t2\t126",
    "roland.sc88.sc88-map.msb001.pc128\tMachine Gun\tSC-88 / Native alpha\tSFX\t1\t2\t127",
    "roland.sc88.sc88-map.msb002.pc003\tEG+Rhodes 2\tSC-88 / Native alpha\tPiano\t2\t2\t2",
    "roland.sc88.sc88-map.msb002.pc031\tDazed Guitar\tSC-88 / Native alpha\tGuitar\t2\t2\t30",
    "roland.sc88.sc88-map.msb002.pc034\tJazz Bass\tSC-88 / Native alpha\tBass\t2\t2\t33",
    "roland.sc88.sc88-map.msb002.pc036\tFretless Bs3\tSC-88 / Native alpha\tBass\t2\t2\t35",
    "roland.sc88.sc88-map.msb002.pc040\tModular Bass\tSC-88 / Native alpha\tBass\t2\t2\t39",
    "roland.sc88.sc88-map.msb002.pc081\tHollow Mini\tSC-88 / Native alpha\tSynth Lead\t2\t2\t80",
    "roland.sc88.sc88-map.msb002.pc082\tPulse Saw\tSC-88 / Native alpha\tSynth Lead\t2\t2\t81",
    "roland.sc88.sc88-map.msb002.pc083\tPure PanLead\tSC-88 / Native alpha\tSynth Lead\t2\t2\t82",
    "roland.sc88.sc88-map.msb002.pc088\tFat & Perky\tSC-88 / Native alpha\tSynth Lead\t2\t2\t87",
    "roland.sc88.sc88-map.msb002.pc090\tHorn Pad\tSC-88 / Native alpha\tSynth Pad\t2\t2\t89",
    "roland.sc88.sc88-map.msb002.pc094\tPanner Pad\tSC-88 / Native alpha\tSynth Pad\t2\t2\t93",
    "roland.sc88.sc88-map.msb002.pc097\tAfrican wood\tSC-88 / Native alpha\tSynth SFX\t2\t2\t96",
    "roland.sc88.sc88-map.msb002.pc098\tPrologue\tSC-88 / Native alpha\tSynth SFX\t2\t2\t97",
    "roland.sc88.sc88-map.msb002.pc099\tSoft Crystal\tSC-88 / Native alpha\tSynth SFX\t2\t2\t98",
    "roland.sc88.sc88-map.msb002.pc100\tNylon Harp\tSC-88 / Native alpha\tSynth SFX\t2\t2\t99",
    "roland.sc88.sc88-map.msb002.pc102\t50's Sci-Fi\tSC-88 / Native alpha\tSynth SFX\t2\t2\t101",
    "roland.sc88.sc88-map.msb002.pc103\tEcho Pan\tSC-88 / Native alpha\tSynth SFX\t2\t2\t102",
    "roland.sc88.sc88-map.msb002.pc105\tDetune Sitar\tSC-88 / Native alpha\tEthnic\t2\t2\t104",
    "roland.sc88.sc88-map.msb002.pc121\tString Slap\tSC-88 / Native alpha\tSFX\t2\t2\t120",
    "roland.sc88.sc88-map.msb002.pc123\tThunder\tSC-88 / Native alpha\tSFX\t2\t2\t122",
    "roland.sc88.sc88-map.msb002.pc124\tHorse-Gallop\tSC-88 / Native alpha\tSFX\t2\t2\t123",
    "roland.sc88.sc88-map.msb002.pc125\tDoorCreaking\tSC-88 / Native alpha\tSFX\t2\t2\t124",
    "roland.sc88.sc88-map.msb002.pc126\tCar-Stop\tSC-88 / Native alpha\tSFX\t2\t2\t125",
    "roland.sc88.sc88-map.msb002.pc127\tScreaming\tSC-88 / Native alpha\tSFX\t2\t2\t126",
    "roland.sc88.sc88-map.msb002.pc128\tLasergun\tSC-88 / Native alpha\tSFX\t2\t2\t127",
    "roland.sc88.sc88-map.msb003.pc036\tFretless Bs4\tSC-88 / Native alpha\tBass\t3\t2\t35",
    "roland.sc88.sc88-map.msb003.pc040\tSeq Bass\tSC-88 / Native alpha\tBass\t3\t2\t39",
    "roland.sc88.sc88-map.msb003.pc081\tMellow FM\tSC-88 / Native alpha\tSynth Lead\t3\t2\t80",
    "roland.sc88.sc88-map.msb003.pc082\tFeline GR\tSC-88 / Native alpha\tSynth Lead\t3\t2\t81",
    "roland.sc88.sc88-map.msb003.pc090\tRotary Strng\tSC-88 / Native alpha\tSynth Pad\t3\t2\t89",
    "roland.sc88.sc88-map.msb003.pc099\tRound Glock\tSC-88 / Native alpha\tSynth SFX\t3\t2\t98",
    "roland.sc88.sc88-map.msb003.pc100\tHarpvox\tSC-88 / Native alpha\tSynth SFX\t3\t2\t99",
    "roland.sc88.sc88-map.msb003.pc103\tEcho Pan 2\tSC-88 / Native alpha\tSynth SFX\t3\t2\t102",
    "roland.sc88.sc88-map.msb003.pc121\tGt.CutNoise2\tSC-88 / Native alpha\tSFX\t3\t2\t120",
    "roland.sc88.sc88-map.msb003.pc123\tWind\tSC-88 / Native alpha\tSFX\t3\t2\t122",
    "roland.sc88.sc88-map.msb003.pc124\tBird 2\tSC-88 / Native alpha\tSFX\t3\t2\t123",
    "roland.sc88.sc88-map.msb003.pc125\tDoor\tSC-88 / Native alpha\tSFX\t3\t2\t124",
    "roland.sc88.sc88-map.msb003.pc126\tCar-Pass\tSC-88 / Native alpha\tSFX\t3\t2\t125",
    "roland.sc88.sc88-map.msb003.pc127\tPunch\tSC-88 / Native alpha\tSFX\t3\t2\t126",
    "roland.sc88.sc88-map.msb003.pc128\tExplosion\tSC-88 / Native alpha\tSFX\t3\t2\t127",
    "roland.sc88.sc88-map.msb004.pc036\tSyn Fretless\tSC-88 / Native alpha\tBass\t4\t2\t35",
    "roland.sc88.sc88-map.msb004.pc081\tCC Solo\tSC-88 / Native alpha\tSynth Lead\t4\t2\t80",
    "roland.sc88.sc88-map.msb004.pc082\tBig Lead\tSC-88 / Native alpha\tSynth Lead\t4\t2\t81",
    "roland.sc88.sc88-map.msb004.pc090\tSoft Pad\tSC-88 / Native alpha\tSynth Pad\t4\t2\t89",
    "roland.sc88.sc88-map.msb004.pc099\tLoud Glock\tSC-88 / Native alpha\tSynth SFX\t4\t2\t98",
    "roland.sc88.sc88-map.msb004.pc100\tHollowReleas\tSC-88 / Native alpha\tSynth SFX\t4\t2\t99",
    "roland.sc88.sc88-map.msb004.pc103\tBig Panner\tSC-88 / Native alpha\tSynth SFX\t4\t2\t102",
    "roland.sc88.sc88-map.msb004.pc121\tDist.CutNoiz\tSC-88 / Native alpha\tSFX\t4\t2\t120",
    "roland.sc88.sc88-map.msb004.pc123\tStream\tSC-88 / Native alpha\tSFX\t4\t2\t122",
    "roland.sc88.sc88-map.msb004.pc124\tKitty\tSC-88 / Native alpha\tSFX\t4\t2\t123",
    "roland.sc88.sc88-map.msb004.pc125\tScratch\tSC-88 / Native alpha\tSFX\t4\t2\t124",
    "roland.sc88.sc88-map.msb004.pc126\tCar-Crash\tSC-88 / Native alpha\tSFX\t4\t2\t125",
    "roland.sc88.sc88-map.msb004.pc127\tHeart Beat\tSC-88 / Native alpha\tSFX\t4\t2\t126",
    "roland.sc88.sc88-map.msb005.pc036\tMr.Smooth\tSC-88 / Native alpha\tBass\t5\t2\t35",
    "roland.sc88.sc88-map.msb005.pc081\tShmoog\tSC-88 / Native alpha\tSynth Lead\t5\t2\t80",
    "roland.sc88.sc88-map.msb005.pc082\tVelo Lead\tSC-88 / Native alpha\tSynth Lead\t5\t2\t81",
    "roland.sc88.sc88-map.msb005.pc099\tGlockenChime\tSC-88 / Native alpha\tSynth SFX\t5\t2\t98",
    "roland.sc88.sc88-map.msb005.pc100\tNylon+Rhodes\tSC-88 / Native alpha\tSynth SFX\t5\t2\t99",
    "roland.sc88.sc88-map.msb005.pc103\tReso Panner\tSC-88 / Native alpha\tSynth SFX\t5\t2\t102",
    "roland.sc88.sc88-map.msb005.pc121\tBass Slide\tSC-88 / Native alpha\tSFX\t5\t2\t120",
    "roland.sc88.sc88-map.msb005.pc123\tBubble\tSC-88 / Native alpha\tSFX\t5\t2\t122",
    "roland.sc88.sc88-map.msb005.pc124\tGrowl\tSC-88 / Native alpha\tSFX\t5\t2\t123",
    "roland.sc88.sc88-map.msb005.pc125\tWind Chimes\tSC-88 / Native alpha\tSFX\t5\t2\t124",
    "roland.sc88.sc88-map.msb005.pc126\tSiren\tSC-88 / Native alpha\tSFX\t5\t2\t125",
    "roland.sc88.sc88-map.msb005.pc127\tFootsteps\tSC-88 / Native alpha\tSFX\t5\t2\t126",
    "roland.sc88.sc88-map.msb006.pc081\tLM Square\tSC-88 / Native alpha\tSynth Lead\t6\t2\t80",
    "roland.sc88.sc88-map.msb006.pc082\tGR-300\tSC-88 / Native alpha\tSynth Lead\t6\t2\t81",
    "roland.sc88.sc88-map.msb006.pc099\tClear Bells\tSC-88 / Native alpha\tSynth SFX\t6\t2\t98",
    "roland.sc88.sc88-map.msb006.pc100\tAmbient Pad\tSC-88 / Native alpha\tSynth SFX\t6\t2\t99",
    "roland.sc88.sc88-map.msb006.pc103\tWater Piano\tSC-88 / Native alpha\tSynth SFX\t6\t2\t102",
    "roland.sc88.sc88-map.msb006.pc121\tPick Scrape\tSC-88 / Native alpha\tSFX\t6\t2\t120",
    "roland.sc88.sc88-map.msb006.pc126\tTrain\tSC-88 / Native alpha\tSFX\t6\t2\t125",
    "roland.sc88.sc88-map.msb006.pc127\tApplause 2\tSC-88 / Native alpha\tSFX\t6\t2\t126",
    "roland.sc88.sc88-map.msb007.pc082\tLA Saw\tSC-88 / Native alpha\tSynth Lead\t7\t2\t81",
    "roland.sc88.sc88-map.msb007.pc099\tChristmasBel\tSC-88 / Native alpha\tSynth SFX\t7\t2\t98",
    "roland.sc88.sc88-map.msb007.pc125\tScratch 2\tSC-88 / Native alpha\tSFX\t7\t2\t124",
    "roland.sc88.sc88-map.msb007.pc126\tJetplane\tSC-88 / Native alpha\tSFX\t7\t2\t125",
    "roland.sc88.sc88-map.msb008.pc001\tPiano 1w\tSC-88 / Native alpha\tPiano\t8\t2\t0",
    "roland.sc88.sc88-map.msb008.pc002\tPiano 2w\tSC-88 / Native alpha\tPiano\t8\t2\t1",
    "roland.sc88.sc88-map.msb008.pc003\tPiano 3w\tSC-88 / Native alpha\tPiano\t8\t2\t2",
    "roland.sc88.sc88-map.msb008.pc004\tOld Upright\tSC-88 / Native alpha\tPiano\t8\t2\t3",
    "roland.sc88.sc88-map.msb008.pc005\tSt.Soft EP\tSC-88 / Native alpha\tPiano\t8\t2\t4",
    "roland.sc88.sc88-map.msb008.pc006\tDetuned EP 2\tSC-88 / Native alpha\tPiano\t8\t2\t5",
    "roland.sc88.sc88-map.msb008.pc007\tCoupled Hps.\tSC-88 / Native alpha\tPiano\t8\t2\t6",
    "roland.sc88.sc88-map.msb008.pc012\tVib.w\tSC-88 / Native alpha\tChromatic Percussion\t8\t2\t11",
    "roland.sc88.sc88-map.msb008.pc013\tMarimba w\tSC-88 / Native alpha\tChromatic Percussion\t8\t2\t12",
    "roland.sc88.sc88-map.msb008.pc015\tChurch Bell\tSC-88 / Native alpha\tChromatic Percussion\t8\t2\t14",
    "roland.sc88.sc88-map.msb008.pc016\tCimbalom\tSC-88 / Native alpha\tChromatic Percussion\t8\t2\t15",
    "roland.sc88.sc88-map.msb008.pc017\tDetuned Or.1\tSC-88 / Native alpha\tOrgan\t8\t2\t16",
    "roland.sc88.sc88-map.msb008.pc018\tDetuned Or.2\tSC-88 / Native alpha\tOrgan\t8\t2\t17",
    "roland.sc88.sc88-map.msb008.pc019\tRotary Org.\tSC-88 / Native alpha\tOrgan\t8\t2\t18",
    "roland.sc88.sc88-map.msb008.pc020\tChurch Org.2\tSC-88 / Native alpha\tOrgan\t8\t2\t19",
    "roland.sc88.sc88-map.msb008.pc022\tAccordion It\tSC-88 / Native alpha\tOrgan\t8\t2\t21",
    "roland.sc88.sc88-map.msb008.pc025\tUkulele\tSC-88 / Native alpha\tGuitar\t8\t2\t24",
    "roland.sc88.sc88-map.msb008.pc026\t12-str.Gt\tSC-88 / Native alpha\tGuitar\t8\t2\t25",
    "roland.sc88.sc88-map.msb008.pc027\tPedal Steel\tSC-88 / Native alpha\tGuitar\t8\t2\t26",
    "roland.sc88.sc88-map.msb008.pc028\tChorus Gt.\tSC-88 / Native alpha\tGuitar\t8\t2\t27",
    "roland.sc88.sc88-map.msb008.pc029\tFunk Pop\tSC-88 / Native alpha\tGuitar\t8\t2\t28",
    "roland.sc88.sc88-map.msb008.pc031\tFeedback Gt.\tSC-88 / Native alpha\tGuitar\t8\t2\t30",
    "roland.sc88.sc88-map.msb008.pc032\tGt. Feedback\tSC-88 / Native alpha\tGuitar\t8\t2\t31",
    "roland.sc88.sc88-map.msb008.pc035\tMute PickBs.\tSC-88 / Native alpha\tBass\t8\t2\t34",
    "roland.sc88.sc88-map.msb008.pc037\tReso Slap\tSC-88 / Native alpha\tBass\t8\t2\t36",
    "roland.sc88.sc88-map.msb008.pc039\tAcid Bass\tSC-88 / Native alpha\tBass\t8\t2\t38",
    "roland.sc88.sc88-map.msb008.pc040\tBeef FM Bass\tSC-88 / Native alpha\tBass\t8\t2\t39",
    "roland.sc88.sc88-map.msb008.pc041\tSlow Violin\tSC-88 / Native alpha\tStrings / Orchestra\t8\t2\t40",
    "roland.sc88.sc88-map.msb008.pc045\tSlow Tremolo\tSC-88 / Native alpha\tStrings / Orchestra\t8\t2\t44",
    "roland.sc88.sc88-map.msb008.pc049\tOrchestra\tSC-88 / Native alpha\tEnsemble\t8\t2\t48",
    "roland.sc88.sc88-map.msb008.pc050\tLegato Str.\tSC-88 / Native alpha\tEnsemble\t8\t2\t49",
    "roland.sc88.sc88-map.msb008.pc051\tSyn.Strings3\tSC-88 / Native alpha\tEnsemble\t8\t2\t50",
    "roland.sc88.sc88-map.msb008.pc053\tSt.Choir\tSC-88 / Native alpha\tEnsemble\t8\t2\t52",
    "roland.sc88.sc88-map.msb008.pc055\tSyn.Voice\tSC-88 / Native alpha\tEnsemble\t8\t2\t54",
    "roland.sc88.sc88-map.msb008.pc056\tImpact Hit\tSC-88 / Native alpha\tEnsemble\t8\t2\t55",
    "roland.sc88.sc88-map.msb008.pc057\tFlugel Horn\tSC-88 / Native alpha\tBrass\t8\t2\t56",
    "roland.sc88.sc88-map.msb008.pc061\tFr.Horn Solo\tSC-88 / Native alpha\tBrass\t8\t2\t60",
    "roland.sc88.sc88-map.msb008.pc062\tBrass 2\tSC-88 / Native alpha\tBrass\t8\t2\t61",
    "roland.sc88.sc88-map.msb008.pc063\tSynth Brass3\tSC-88 / Native alpha\tBrass\t8\t2\t62",
    "roland.sc88.sc88-map.msb008.pc064\tSynth Brass4\tSC-88 / Native alpha\tBrass\t8\t2\t63",
    "roland.sc88.sc88-map.msb008.pc066\tHyper Alto\tSC-88 / Native alpha\tReed\t8\t2\t65",
    "roland.sc88.sc88-map.msb008.pc067\tBreathyTenor\tSC-88 / Native alpha\tReed\t8\t2\t66",
    "roland.sc88.sc88-map.msb008.pc072\tBs Clarinet\tSC-88 / Native alpha\tReed\t8\t2\t71",
    "roland.sc88.sc88-map.msb008.pc076\tKawala\tSC-88 / Native alpha\tPipe\t8\t2\t75",
    "roland.sc88.sc88-map.msb008.pc081\tSine Wave\tSC-88 / Native alpha\tSynth Lead\t8\t2\t80",
    "roland.sc88.sc88-map.msb008.pc082\tDoctor Solo\tSC-88 / Native alpha\tSynth Lead\t8\t2\t81",
    "roland.sc88.sc88-map.msb008.pc085\tDist.Lead\tSC-88 / Native alpha\tSynth Lead\t8\t2\t84",
    "roland.sc88.sc88-map.msb008.pc096\tConverge\tSC-88 / Native alpha\tSynth Pad\t8\t2\t95",
    "roland.sc88.sc88-map.msb008.pc097\tClavi Pad\tSC-88 / Native alpha\tSynth SFX\t8\t2\t96",
    "roland.sc88.sc88-map.msb008.pc098\tRave\tSC-88 / Native alpha\tSynth SFX\t8\t2\t97",
    "roland.sc88.sc88-map.msb008.pc099\tVibra Bells\tSC-88 / Native alpha\tSynth SFX\t8\t2\t98",
    "roland.sc88.sc88-map.msb008.pc105\tTambra\tSC-88 / Native alpha\tEthnic\t8\t2\t104",
    "roland.sc88.sc88-map.msb008.pc106\tRabab\tSC-88 / Native alpha\tEthnic\t8\t2\t105",
    "roland.sc88.sc88-map.msb008.pc108\tTaisho Koto\tSC-88 / Native alpha\tEthnic\t8\t2\t107",
    "roland.sc88.sc88-map.msb008.pc112\tPungi\tSC-88 / Native alpha\tEthnic\t8\t2\t111",
    "roland.sc88.sc88-map.msb008.pc113\tBonang\tSC-88 / Native alpha\tPercussive\t8\t2\t112",
    "roland.sc88.sc88-map.msb008.pc114\tAtarigane\tSC-88 / Native alpha\tPercussive\t8\t2\t113",
    "roland.sc88.sc88-map.msb008.pc116\tCastanets\tSC-88 / Native alpha\tPercussive\t8\t2\t115",
    "roland.sc88.sc88-map.msb008.pc117\tConcert BD\tSC-88 / Native alpha\tPercussive\t8\t2\t116",
    "roland.sc88.sc88-map.msb008.pc118\tMelo. Tom 2\tSC-88 / Native alpha\tPercussive\t8\t2\t117",
    "roland.sc88.sc88-map.msb008.pc119\t808 Tom\tSC-88 / Native alpha\tPercussive\t8\t2\t118",
    "roland.sc88.sc88-map.msb008.pc120\tRev.Snare 1\tSC-88 / Native alpha\tPercussive\t8\t2\t119",
    "roland.sc88.sc88-map.msb008.pc126\tStarship\tSC-88 / Native alpha\tSFX\t8\t2\t125",
    "roland.sc88.sc88-map.msb009.pc015\tCarillon\tSC-88 / Native alpha\tChromatic Percussion\t9\t2\t14",
    "roland.sc88.sc88-map.msb009.pc017\tOrgan 109\tSC-88 / Native alpha\tOrgan\t9\t2\t16",
    "roland.sc88.sc88-map.msb009.pc026\tNylon+Steel\tSC-88 / Native alpha\tGuitar\t9\t2\t25",
    "roland.sc88.sc88-map.msb009.pc031\tFeedback Gt2\tSC-88 / Native alpha\tGuitar\t9\t2\t30",
    "roland.sc88.sc88-map.msb009.pc039\tTB303 Bass\tSC-88 / Native alpha\tBass\t9\t2\t38",
    "roland.sc88.sc88-map.msb009.pc040\tX Wire Bass\tSC-88 / Native alpha\tBass\t9\t2\t39",
    "roland.sc88.sc88-map.msb009.pc045\tSuspense Str\tSC-88 / Native alpha\tStrings / Orchestra\t9\t2\t44",
    "roland.sc88.sc88-map.msb009.pc049\tOrchestra 2\tSC-88 / Native alpha\tEnsemble\t9\t2\t48",
    "roland.sc88.sc88-map.msb009.pc050\tWarm Strings\tSC-88 / Native alpha\tEnsemble\t9\t2\t49",
    "roland.sc88.sc88-map.msb009.pc053\tMello Choir\tSC-88 / Native alpha\tEnsemble\t9\t2\t52",
    "roland.sc88.sc88-map.msb009.pc056\tPhilly Hit\tSC-88 / Native alpha\tEnsemble\t9\t2\t55",
    "roland.sc88.sc88-map.msb009.pc063\tQuack Brass\tSC-88 / Native alpha\tBrass\t9\t2\t62",
    "roland.sc88.sc88-map.msb009.pc096\tShwimmer\tSC-88 / Native alpha\tSynth Pad\t9\t2\t95",
    "roland.sc88.sc88-map.msb009.pc099\tDigi Bells\tSC-88 / Native alpha\tSynth SFX\t9\t2\t98",
    "roland.sc88.sc88-map.msb009.pc113\tGender\tSC-88 / Native alpha\tPercussive\t9\t2\t112",
    "roland.sc88.sc88-map.msb009.pc118\tRock Tom\tSC-88 / Native alpha\tPercussive\t9\t2\t117",
    "roland.sc88.sc88-map.msb009.pc119\tElec Perc\tSC-88 / Native alpha\tPercussive\t9\t2\t118",
    "roland.sc88.sc88-map.msb009.pc120\tRev.Snare 2\tSC-88 / Native alpha\tPercussive\t9\t2\t119",
    "roland.sc88.sc88-map.msb009.pc126\tBurst Noise\tSC-88 / Native alpha\tSFX\t9\t2\t125",
    "roland.sc88.sc88-map.msb010.pc039\tTekno Bass\tSC-88 / Native alpha\tBass\t10\t2\t38",
    "roland.sc88.sc88-map.msb010.pc049\tTremolo Orch\tSC-88 / Native alpha\tEnsemble\t10\t2\t48",
    "roland.sc88.sc88-map.msb010.pc050\tSt.Slow Str.\tSC-88 / Native alpha\tEnsemble\t10\t2\t49",
    "roland.sc88.sc88-map.msb010.pc056\tDouble Hit\tSC-88 / Native alpha\tEnsemble\t10\t2\t55",
    "roland.sc88.sc88-map.msb010.pc096\tCelestial Pd\tSC-88 / Native alpha\tSynth Pad\t10\t2\t95",
    "roland.sc88.sc88-map.msb010.pc113\tGamelan Gong\tSC-88 / Native alpha\tPercussive\t10\t2\t112",
    "roland.sc88.sc88-map.msb011.pc049\tChoir Str.\tSC-88 / Native alpha\tEnsemble\t11\t2\t48",
    "roland.sc88.sc88-map.msb011.pc113\tSt.Gamelan\tSC-88 / Native alpha\tPercussive\t11\t2\t112",
    "roland.sc88.sc88-map.msb016.pc001\tPiano 1d\tSC-88 / Native alpha\tPiano\t16\t2\t0",
    "roland.sc88.sc88-map.msb016.pc005\tFM+SA EP\tSC-88 / Native alpha\tPiano\t16\t2\t4",
    "roland.sc88.sc88-map.msb016.pc006\tSt.FM EP\tSC-88 / Native alpha\tPiano\t16\t2\t5",
    "roland.sc88.sc88-map.msb016.pc007\tHarpsi.w\tSC-88 / Native alpha\tPiano\t16\t2\t6",
    "roland.sc88.sc88-map.msb016.pc013\tBarafon\tSC-88 / Native alpha\tChromatic Percussion\t16\t2\t12",
    "roland.sc88.sc88-map.msb016.pc017\t60's Organ 1\tSC-88 / Native alpha\tOrgan\t16\t2\t16",
    "roland.sc88.sc88-map.msb016.pc019\tRotary Org.S\tSC-88 / Native alpha\tOrgan\t16\t2\t18",
    "roland.sc88.sc88-map.msb016.pc020\tChurch Org.3\tSC-88 / Native alpha\tOrgan\t16\t2\t19",
    "roland.sc88.sc88-map.msb016.pc025\tNylon Gt.o\tSC-88 / Native alpha\tGuitar\t16\t2\t24",
    "roland.sc88.sc88-map.msb016.pc026\tMandolin\tSC-88 / Native alpha\tGuitar\t16\t2\t25",
    "roland.sc88.sc88-map.msb016.pc029\tFunk Gt.2\tSC-88 / Native alpha\tGuitar\t16\t2\t28",
    "roland.sc88.sc88-map.msb016.pc031\tPower Guitar\tSC-88 / Native alpha\tGuitar\t16\t2\t30",
    "roland.sc88.sc88-map.msb016.pc032\tAc.Gt.Harmnx\tSC-88 / Native alpha\tGuitar\t16\t2\t31",
    "roland.sc88.sc88-map.msb016.pc039\tReso SH Bass\tSC-88 / Native alpha\tBass\t16\t2\t38",
    "roland.sc88.sc88-map.msb016.pc040\tRubber Bass\tSC-88 / Native alpha\tBass\t16\t2\t39",
    "roland.sc88.sc88-map.msb016.pc049\tSt.Strings\tSC-88 / Native alpha\tEnsemble\t16\t2\t48",
    "roland.sc88.sc88-map.msb016.pc056\tLo Fi Rave\tSC-88 / Native alpha\tEnsemble\t16\t2\t55",
    "roland.sc88.sc88-map.msb016.pc061\tHorn Orch\tSC-88 / Native alpha\tBrass\t16\t2\t60",
    "roland.sc88.sc88-map.msb016.pc062\tBrass Fall\tSC-88 / Native alpha\tBrass\t16\t2\t61",
    "roland.sc88.sc88-map.msb016.pc063\tOctave Brass\tSC-88 / Native alpha\tBrass\t16\t2\t62",
    "roland.sc88.sc88-map.msb016.pc064\tVelo Brass 1\tSC-88 / Native alpha\tBrass\t16\t2\t63",
    "roland.sc88.sc88-map.msb016.pc082\tWaspy Synth\tSC-88 / Native alpha\tSynth Lead\t16\t2\t81",
    "roland.sc88.sc88-map.msb016.pc099\tChoral Bells\tSC-88 / Native alpha\tSynth SFX\t16\t2\t98",
    "roland.sc88.sc88-map.msb016.pc105\tTamboura\tSC-88 / Native alpha\tEthnic\t16\t2\t104",
    "roland.sc88.sc88-map.msb016.pc106\tGopichant\tSC-88 / Native alpha\tEthnic\t16\t2\t105",
    "roland.sc88.sc88-map.msb016.pc108\tKanoon\tSC-88 / Native alpha\tEthnic\t16\t2\t107",
    "roland.sc88.sc88-map.msb016.pc112\tHichiriki\tSC-88 / Native alpha\tEthnic\t16\t2\t111",
    "roland.sc88.sc88-map.msb016.pc113\tRAMA Cymbal\tSC-88 / Native alpha\tPercussive\t16\t2\t112",
    "roland.sc88.sc88-map.msb016.pc120\tRev.Kick 1\tSC-88 / Native alpha\tPercussive\t16\t2\t119",
    "roland.sc88.sc88-map.msb017.pc013\tBarafon 2\tSC-88 / Native alpha\tChromatic Percussion\t17\t2\t12",
    "roland.sc88.sc88-map.msb017.pc017\t60's Organ 2\tSC-88 / Native alpha\tOrgan\t17\t2\t16",
    "roland.sc88.sc88-map.msb017.pc031\tPower Gt.2\tSC-88 / Native alpha\tGuitar\t17\t2\t30",
    "roland.sc88.sc88-map.msb017.pc040\tSH101 Bass 1\tSC-88 / Native alpha\tBass\t17\t2\t39",
    "roland.sc88.sc88-map.msb017.pc064\tVelo Brass 2\tSC-88 / Native alpha\tBrass\t17\t2\t63",
    "roland.sc88.sc88-map.msb017.pc099\tAir Bells\tSC-88 / Native alpha\tSynth SFX\t17\t2\t98",
    "roland.sc88.sc88-map.msb017.pc120\tRev.ConBD\tSC-88 / Native alpha\tPercussive\t17\t2\t119",
    "roland.sc88.sc88-map.msb018.pc017\t60's Organ 3\tSC-88 / Native alpha\tOrgan\t18\t2\t16",
    "roland.sc88.sc88-map.msb018.pc031\t5th Dist.\tSC-88 / Native alpha\tGuitar\t18\t2\t30",
    "roland.sc88.sc88-map.msb018.pc040\tSH101 Bass 2\tSC-88 / Native alpha\tBass\t18\t2\t39",
    "roland.sc88.sc88-map.msb018.pc099\tBell Harp\tSC-88 / Native alpha\tSynth SFX\t18\t2\t98",
    "roland.sc88.sc88-map.msb019.pc040\tSmooth Bass\tSC-88 / Native alpha\tBass\t19\t2\t39",
    "roland.sc88.sc88-map.msb019.pc099\tGamelimba\tSC-88 / Native alpha\tSynth SFX\t19\t2\t98",
    "roland.sc88.sc88-map.msb024.pc005\t60's E.Piano\tSC-88 / Native alpha\tPiano\t24\t2\t4",
    "roland.sc88.sc88-map.msb024.pc006\tHard FM EP\tSC-88 / Native alpha\tPiano\t24\t2\t5",
    "roland.sc88.sc88-map.msb024.pc007\tHarpsi.o\tSC-88 / Native alpha\tPiano\t24\t2\t6",
    "roland.sc88.sc88-map.msb024.pc013\tLog drum\tSC-88 / Native alpha\tChromatic Percussion\t24\t2\t12",
    "roland.sc88.sc88-map.msb024.pc017\tCheese Organ\tSC-88 / Native alpha\tOrgan\t24\t2\t16",
    "roland.sc88.sc88-map.msb024.pc019\tRotary Org.F\tSC-88 / Native alpha\tOrgan\t24\t2\t18",
    "roland.sc88.sc88-map.msb024.pc020\tOrgan Flute\tSC-88 / Native alpha\tOrgan\t24\t2\t19",
    "roland.sc88.sc88-map.msb024.pc025\tVelo Harmnix\tSC-88 / Native alpha\tGuitar\t24\t2\t24",
    "roland.sc88.sc88-map.msb024.pc031\tRock Rhythm\tSC-88 / Native alpha\tGuitar\t24\t2\t30",
    "roland.sc88.sc88-map.msb024.pc049\tVelo Strings\tSC-88 / Native alpha\tEnsemble\t24\t2\t48",
    "roland.sc88.sc88-map.msb024.pc057\tBright Tp.\tSC-88 / Native alpha\tBrass\t24\t2\t56",
    "roland.sc88.sc88-map.msb024.pc106\tOud\tSC-88 / Native alpha\tEthnic\t24\t2\t105",
    "roland.sc88.sc88-map.msb024.pc120\tRev.Tom 1\tSC-88 / Native alpha\tPercussive\t24\t2\t119",
    "roland.sc88.sc88-map.msb025.pc005\tHard Rhodes\tSC-88 / Native alpha\tPiano\t25\t2\t4",
    "roland.sc88.sc88-map.msb025.pc031\tRock Rhythm2\tSC-88 / Native alpha\tGuitar\t25\t2\t30",
    "roland.sc88.sc88-map.msb025.pc057\tWarm Tp.\tSC-88 / Native alpha\tBrass\t25\t2\t56",
    "roland.sc88.sc88-map.msb025.pc120\tRev.Tom 2\tSC-88 / Native alpha\tPercussive\t25\t2\t119",
    "roland.sc88.sc88-map.msb026.pc005\tMellowRhodes\tSC-88 / Native alpha\tPiano\t26\t2\t4",
    "roland.sc88.sc88-map.msb032.pc017\tOrgan 4\tSC-88 / Native alpha\tOrgan\t32\t2\t16",
    "roland.sc88.sc88-map.msb032.pc018\tOrgan 5\tSC-88 / Native alpha\tOrgan\t32\t2\t17",
    "roland.sc88.sc88-map.msb032.pc020\tTrem.Flute\tSC-88 / Native alpha\tOrgan\t32\t2\t19",
    "roland.sc88.sc88-map.msb032.pc025\tNylon Gt.2\tSC-88 / Native alpha\tGuitar\t32\t2\t24",
    "roland.sc88.sc88-map.msb032.pc026\tSteel Gt.2\tSC-88 / Native alpha\tGuitar\t32\t2\t25",
    "roland.sc88.sc88-map.msb032.pc053\tChoir Aahs 2\tSC-88 / Native alpha\tEnsemble\t32\t2\t52",
    "roland.sc88.sc88-map.msb033.pc017\tEven Bar\tSC-88 / Native alpha\tOrgan\t33\t2\t16",
    "roland.sc88.sc88-map.msb040.pc017\tOrgan Bass\tSC-88 / Native alpha\tOrgan\t40\t2\t16",
    "roland.sc88.sc88-map.msb040.pc025\tLequint Gt.\tSC-88 / Native alpha\tGuitar\t40\t2\t24",
    "roland.scva.sc88pro-map.msb000.pc001\tPiano 1\tSCVA / SC-88Pro reference\tPiano\t0\t3\t0",
    "roland.scva.sc88pro-map.msb000.pc002\tPiano 2\tSCVA / SC-88Pro reference\tPiano\t0\t3\t1",
    "roland.scva.sc88pro-map.msb000.pc003\tPiano 3\tSCVA / SC-88Pro reference\tPiano\t0\t3\t2",
    "roland.scva.sc88pro-map.msb000.pc004\tHonky-tonk\tSCVA / SC-88Pro reference\tPiano\t0\t3\t3",
    "roland.scva.sc88pro-map.msb000.pc005\tE.Piano 1\tSCVA / SC-88Pro reference\tPiano\t0\t3\t4",
    "roland.scva.sc88pro-map.msb000.pc006\tE.Piano 2\tSCVA / SC-88Pro reference\tPiano\t0\t3\t5",
    "roland.scva.sc88pro-map.msb000.pc007\tHarpsichord\tSCVA / SC-88Pro reference\tPiano\t0\t3\t6",
    "roland.scva.sc88pro-map.msb000.pc008\tClav.\tSCVA / SC-88Pro reference\tPiano\t0\t3\t7",
    "roland.scva.sc88pro-map.msb000.pc009\tCelesta\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t8",
    "roland.scva.sc88pro-map.msb000.pc010\tGlockenspiel\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t9",
    "roland.scva.sc88pro-map.msb000.pc011\tMusic Box\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t10",
    "roland.scva.sc88pro-map.msb000.pc012\tVibraphone\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t11",
    "roland.scva.sc88pro-map.msb000.pc013\tMarimba\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t12",
    "roland.scva.sc88pro-map.msb000.pc014\tXylophone\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t13",
    "roland.scva.sc88pro-map.msb000.pc015\tTubular-bell\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t14",
    "roland.scva.sc88pro-map.msb000.pc016\tSantur\tSCVA / SC-88Pro reference\tChromatic Percussion\t0\t3\t15",
    "roland.scva.sc88pro-map.msb000.pc017\tOrgan 1\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t16",
    "roland.scva.sc88pro-map.msb000.pc018\tOrgan 2\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t17",
    "roland.scva.sc88pro-map.msb000.pc019\tOrgan 3\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t18",
    "roland.scva.sc88pro-map.msb000.pc020\tChurch Org.1\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t19",
    "roland.scva.sc88pro-map.msb000.pc021\tReed Organ\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t20",
    "roland.scva.sc88pro-map.msb000.pc022\tAccordion Fr\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t21",
    "roland.scva.sc88pro-map.msb000.pc023\tHarmonica\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t22",
    "roland.scva.sc88pro-map.msb000.pc024\tBandoneon\tSCVA / SC-88Pro reference\tOrgan\t0\t3\t23",
    "roland.scva.sc88pro-map.msb000.pc025\tNylon-str.Gt\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t24",
    "roland.scva.sc88pro-map.msb000.pc026\tSteel-str.Gt\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t25",
    "roland.scva.sc88pro-map.msb000.pc027\tJazz Gt.\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t26",
    "roland.scva.sc88pro-map.msb000.pc028\tClean Gt.\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t27",
    "roland.scva.sc88pro-map.msb000.pc029\tMuted Gt.\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t28",
    "roland.scva.sc88pro-map.msb000.pc030\tOverdriveGt\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t29",
    "roland.scva.sc88pro-map.msb000.pc031\tDistortionGt\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t30",
    "roland.scva.sc88pro-map.msb000.pc032\tGt.Harmonics\tSCVA / SC-88Pro reference\tGuitar\t0\t3\t31",
    "roland.scva.sc88pro-map.msb000.pc033\tAcoustic Bs.\tSCVA / SC-88Pro reference\tBass\t0\t3\t32",
    "roland.scva.sc88pro-map.msb000.pc034\tFingered Bs.\tSCVA / SC-88Pro reference\tBass\t0\t3\t33",
    "roland.scva.sc88pro-map.msb000.pc035\tPicked Bass\tSCVA / SC-88Pro reference\tBass\t0\t3\t34",
    "roland.scva.sc88pro-map.msb000.pc036\tFretless Bs.\tSCVA / SC-88Pro reference\tBass\t0\t3\t35",
    "roland.scva.sc88pro-map.msb000.pc037\tSlap Bass 1\tSCVA / SC-88Pro reference\tBass\t0\t3\t36",
    "roland.scva.sc88pro-map.msb000.pc038\tSlap Bass 2\tSCVA / SC-88Pro reference\tBass\t0\t3\t37",
    "roland.scva.sc88pro-map.msb000.pc039\tSynth Bass 1\tSCVA / SC-88Pro reference\tBass\t0\t3\t38",
    "roland.scva.sc88pro-map.msb000.pc040\tSynth Bass 2\tSCVA / SC-88Pro reference\tBass\t0\t3\t39",
    "roland.scva.sc88pro-map.msb000.pc041\tViolin\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t40",
    "roland.scva.sc88pro-map.msb000.pc042\tViola\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t41",
    "roland.scva.sc88pro-map.msb000.pc043\tCello\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t42",
    "roland.scva.sc88pro-map.msb000.pc044\tContrabass\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t43",
    "roland.scva.sc88pro-map.msb000.pc045\tTremolo Str\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t44",
    "roland.scva.sc88pro-map.msb000.pc046\tPizzicatoStr\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t45",
    "roland.scva.sc88pro-map.msb000.pc047\tHarp\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t46",
    "roland.scva.sc88pro-map.msb000.pc048\tTimpani\tSCVA / SC-88Pro reference\tStrings / Orchestra\t0\t3\t47",
    "roland.scva.sc88pro-map.msb000.pc049\tStrings\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t48",
    "roland.scva.sc88pro-map.msb000.pc050\tSlowStrings\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t49",
    "roland.scva.sc88pro-map.msb000.pc051\tSyn.Strings1\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t50",
    "roland.scva.sc88pro-map.msb000.pc052\tSyn.Strings2\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t51",
    "roland.scva.sc88pro-map.msb000.pc053\tChoir Aahs\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t52",
    "roland.scva.sc88pro-map.msb000.pc054\tVoice Oohs\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t53",
    "roland.scva.sc88pro-map.msb000.pc055\tSynVox\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t54",
    "roland.scva.sc88pro-map.msb000.pc056\tOrchestraHit\tSCVA / SC-88Pro reference\tEnsemble\t0\t3\t55",
    "roland.scva.sc88pro-map.msb000.pc057\tTrumpet\tSCVA / SC-88Pro reference\tBrass\t0\t3\t56",
    "roland.scva.sc88pro-map.msb000.pc058\tTrombone\tSCVA / SC-88Pro reference\tBrass\t0\t3\t57",
    "roland.scva.sc88pro-map.msb000.pc059\tTuba\tSCVA / SC-88Pro reference\tBrass\t0\t3\t58",
    "roland.scva.sc88pro-map.msb000.pc060\tMutedTrumpet\tSCVA / SC-88Pro reference\tBrass\t0\t3\t59",
    "roland.scva.sc88pro-map.msb000.pc061\tFrench Horns\tSCVA / SC-88Pro reference\tBrass\t0\t3\t60",
    "roland.scva.sc88pro-map.msb000.pc062\tBrass 1\tSCVA / SC-88Pro reference\tBrass\t0\t3\t61",
    "roland.scva.sc88pro-map.msb000.pc063\tSynthBrass1\tSCVA / SC-88Pro reference\tBrass\t0\t3\t62",
    "roland.scva.sc88pro-map.msb000.pc064\tSynthBrass 2\tSCVA / SC-88Pro reference\tBrass\t0\t3\t63",
    "roland.scva.sc88pro-map.msb000.pc065\tSoprano Sax\tSCVA / SC-88Pro reference\tReed\t0\t3\t64",
    "roland.scva.sc88pro-map.msb000.pc066\tAlto Sax\tSCVA / SC-88Pro reference\tReed\t0\t3\t65",
    "roland.scva.sc88pro-map.msb000.pc067\tTenor Sax\tSCVA / SC-88Pro reference\tReed\t0\t3\t66",
    "roland.scva.sc88pro-map.msb000.pc068\tBaritone Sax\tSCVA / SC-88Pro reference\tReed\t0\t3\t67",
    "roland.scva.sc88pro-map.msb000.pc069\tOboe\tSCVA / SC-88Pro reference\tReed\t0\t3\t68",
    "roland.scva.sc88pro-map.msb000.pc070\tEnglish Horn\tSCVA / SC-88Pro reference\tReed\t0\t3\t69",
    "roland.scva.sc88pro-map.msb000.pc071\tBassoon\tSCVA / SC-88Pro reference\tReed\t0\t3\t70",
    "roland.scva.sc88pro-map.msb000.pc072\tClarinet\tSCVA / SC-88Pro reference\tReed\t0\t3\t71",
    "roland.scva.sc88pro-map.msb000.pc073\tPiccolo\tSCVA / SC-88Pro reference\tPipe\t0\t3\t72",
    "roland.scva.sc88pro-map.msb000.pc074\tFlute\tSCVA / SC-88Pro reference\tPipe\t0\t3\t73",
    "roland.scva.sc88pro-map.msb000.pc075\tRecorder\tSCVA / SC-88Pro reference\tPipe\t0\t3\t74",
    "roland.scva.sc88pro-map.msb000.pc076\tPan Flute\tSCVA / SC-88Pro reference\tPipe\t0\t3\t75",
    "roland.scva.sc88pro-map.msb000.pc077\tBottle Blow\tSCVA / SC-88Pro reference\tPipe\t0\t3\t76",
    "roland.scva.sc88pro-map.msb000.pc078\tShakuhachi\tSCVA / SC-88Pro reference\tPipe\t0\t3\t77",
    "roland.scva.sc88pro-map.msb000.pc079\tWhistle\tSCVA / SC-88Pro reference\tPipe\t0\t3\t78",
    "roland.scva.sc88pro-map.msb000.pc080\tOcarina\tSCVA / SC-88Pro reference\tPipe\t0\t3\t79",
    "roland.scva.sc88pro-map.msb000.pc081\tSquare Wave\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t80",
    "roland.scva.sc88pro-map.msb000.pc082\tSaw Wave\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t81",
    "roland.scva.sc88pro-map.msb000.pc083\tSyn.Calliope\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t82",
    "roland.scva.sc88pro-map.msb000.pc084\tChiffer Lead\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t83",
    "roland.scva.sc88pro-map.msb000.pc085\tCharang\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t84",
    "roland.scva.sc88pro-map.msb000.pc086\tSolo Vox\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t85",
    "roland.scva.sc88pro-map.msb000.pc087\t5th Saw Wave\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t86",
    "roland.scva.sc88pro-map.msb000.pc088\tBass & Lead\tSCVA / SC-88Pro reference\tSynth Lead\t0\t3\t87",
    "roland.scva.sc88pro-map.msb000.pc089\tFantasia\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t88",
    "roland.scva.sc88pro-map.msb000.pc090\tWarm Pad\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t89",
    "roland.scva.sc88pro-map.msb000.pc091\tPolysynth\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t90",
    "roland.scva.sc88pro-map.msb000.pc092\tSpace Voice\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t91",
    "roland.scva.sc88pro-map.msb000.pc093\tBowed Glass\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t92",
    "roland.scva.sc88pro-map.msb000.pc094\tMetal Pad\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t93",
    "roland.scva.sc88pro-map.msb000.pc095\tHalo Pad\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t94",
    "roland.scva.sc88pro-map.msb000.pc096\tSweep Pad\tSCVA / SC-88Pro reference\tSynth Pad\t0\t3\t95",
    "roland.scva.sc88pro-map.msb000.pc097\tIce Rain\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t96",
    "roland.scva.sc88pro-map.msb000.pc098\tSoundtrack\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t97",
    "roland.scva.sc88pro-map.msb000.pc099\tCrystal\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t98",
    "roland.scva.sc88pro-map.msb000.pc100\tAtmosphere\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t99",
    "roland.scva.sc88pro-map.msb000.pc101\tBrightness\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t100",
    "roland.scva.sc88pro-map.msb000.pc102\tGoblin\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t101",
    "roland.scva.sc88pro-map.msb000.pc103\tEcho Drops\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t102",
    "roland.scva.sc88pro-map.msb000.pc104\tStar Theme\tSCVA / SC-88Pro reference\tSynth SFX\t0\t3\t103",
    "roland.scva.sc88pro-map.msb000.pc105\tSitar\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t104",
    "roland.scva.sc88pro-map.msb000.pc106\tBanjo\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t105",
    "roland.scva.sc88pro-map.msb000.pc107\tShamisen\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t106",
    "roland.scva.sc88pro-map.msb000.pc108\tKoto\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t107",
    "roland.scva.sc88pro-map.msb000.pc109\tKalimba\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t108",
    "roland.scva.sc88pro-map.msb000.pc110\tBagpipe\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t109",
    "roland.scva.sc88pro-map.msb000.pc111\tFiddle\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t110",
    "roland.scva.sc88pro-map.msb000.pc112\tShanai\tSCVA / SC-88Pro reference\tEthnic\t0\t3\t111",
    "roland.scva.sc88pro-map.msb000.pc113\tTinkle Bell\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t112",
    "roland.scva.sc88pro-map.msb000.pc114\tAgogo\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t113",
    "roland.scva.sc88pro-map.msb000.pc115\tSteel Drums\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t114",
    "roland.scva.sc88pro-map.msb000.pc116\tWoodblock\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t115",
    "roland.scva.sc88pro-map.msb000.pc117\tTaiko\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t116",
    "roland.scva.sc88pro-map.msb000.pc118\tMelo. Tom 1\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t117",
    "roland.scva.sc88pro-map.msb000.pc119\tSynth Drum\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t118",
    "roland.scva.sc88pro-map.msb000.pc120\tReverse Cym.\tSCVA / SC-88Pro reference\tPercussive\t0\t3\t119",
    "roland.scva.sc88pro-map.msb000.pc121\tGt.FretNoise\tSCVA / SC-88Pro reference\tSFX\t0\t3\t120",
    "roland.scva.sc88pro-map.msb000.pc122\tBreath Noise\tSCVA / SC-88Pro reference\tSFX\t0\t3\t121",
    "roland.scva.sc88pro-map.msb000.pc123\tSeashore\tSCVA / SC-88Pro reference\tSFX\t0\t3\t122",
    "roland.scva.sc88pro-map.msb000.pc124\tBird\tSCVA / SC-88Pro reference\tSFX\t0\t3\t123",
    "roland.scva.sc88pro-map.msb000.pc125\tTelephone 1\tSCVA / SC-88Pro reference\tSFX\t0\t3\t124",
    "roland.scva.sc88pro-map.msb000.pc126\tHelicopter\tSCVA / SC-88Pro reference\tSFX\t0\t3\t125",
    "roland.scva.sc88pro-map.msb000.pc127\tApplause\tSCVA / SC-88Pro reference\tSFX\t0\t3\t126",
    "roland.scva.sc88pro-map.msb000.pc128\tGun Shot\tSCVA / SC-88Pro reference\tSFX\t0\t3\t127",
    "roland.scva.sc88pro-map.msb001.pc003\tEG+Rhodes 1\tSCVA / SC-88Pro reference\tPiano\t1\t3\t2",
    "roland.scva.sc88pro-map.msb001.pc007\tHarpsichord2\tSCVA / SC-88Pro reference\tPiano\t1\t3\t6",
    "roland.scva.sc88pro-map.msb001.pc009\tPop Celesta\tSCVA / SC-88Pro reference\tChromatic Percussion\t1\t3\t8",
    "roland.scva.sc88pro-map.msb001.pc012\tPop Vibe.\tSCVA / SC-88Pro reference\tChromatic Percussion\t1\t3\t11",
    "roland.scva.sc88pro-map.msb001.pc016\tSantur 2\tSCVA / SC-88Pro reference\tChromatic Percussion\t1\t3\t15",
    "roland.scva.sc88pro-map.msb001.pc017\tOrgan 101\tSCVA / SC-88Pro reference\tOrgan\t1\t3\t16",
    "roland.scva.sc88pro-map.msb001.pc018\tJazz Organ\tSCVA / SC-88Pro reference\tOrgan\t1\t3\t17",
    "roland.scva.sc88pro-map.msb001.pc023\tHarmonica 2\tSCVA / SC-88Pro reference\tOrgan\t1\t3\t22",
    "roland.scva.sc88pro-map.msb001.pc027\tMellow Gt.\tSCVA / SC-88Pro reference\tGuitar\t1\t3\t26",
    "roland.scva.sc88pro-map.msb001.pc028\tClean Half\tSCVA / SC-88Pro reference\tGuitar\t1\t3\t27",
    "roland.scva.sc88pro-map.msb001.pc029\tMuted Dis.Gt\tSCVA / SC-88Pro reference\tGuitar\t1\t3\t28",
    "roland.scva.sc88pro-map.msb001.pc030\tOverdrive 2\tSCVA / SC-88Pro reference\tGuitar\t1\t3\t29",
    "roland.scva.sc88pro-map.msb001.pc031\tDist. Gt2\tSCVA / SC-88Pro reference\tGuitar\t1\t3\t30",
    "roland.scva.sc88pro-map.msb001.pc033\tRockabilly\tSCVA / SC-88Pro reference\tBass\t1\t3\t32",
    "roland.scva.sc88pro-map.msb001.pc034\tFingered Bs2\tSCVA / SC-88Pro reference\tBass\t1\t3\t33",
    "roland.scva.sc88pro-map.msb001.pc035\tPicked Bass2\tSCVA / SC-88Pro reference\tBass\t1\t3\t34",
    "roland.scva.sc88pro-map.msb001.pc036\tFretless Bs2\tSCVA / SC-88Pro reference\tBass\t1\t3\t35",
    "roland.scva.sc88pro-map.msb001.pc037\tSlap Pop\tSCVA / SC-88Pro reference\tBass\t1\t3\t36",
    "roland.scva.sc88pro-map.msb001.pc039\tSynthBass101\tSCVA / SC-88Pro reference\tBass\t1\t3\t38",
    "roland.scva.sc88pro-map.msb001.pc040\tSynthBass201\tSCVA / SC-88Pro reference\tBass\t1\t3\t39",
    "roland.scva.sc88pro-map.msb001.pc041\tViolin Atk\tSCVA / SC-88Pro reference\tStrings / Orchestra\t1\t3\t40",
    "roland.scva.sc88pro-map.msb001.pc042\tViola Atk.\tSCVA / SC-88Pro reference\tStrings / Orchestra\t1\t3\t41",
    "roland.scva.sc88pro-map.msb001.pc043\tCello Atk.\tSCVA / SC-88Pro reference\tStrings / Orchestra\t1\t3\t42",
    "roland.scva.sc88pro-map.msb001.pc046\tVcs&Cbs Pizz\tSCVA / SC-88Pro reference\tStrings / Orchestra\t1\t3\t45",
    "roland.scva.sc88pro-map.msb001.pc049\tBright Str\tSCVA / SC-88Pro reference\tEnsemble\t1\t3\t48",
    "roland.scva.sc88pro-map.msb001.pc050\tSlowStrings2\tSCVA / SC-88Pro reference\tEnsemble\t1\t3\t49",
    "roland.scva.sc88pro-map.msb001.pc051\tOB Strings\tSCVA / SC-88Pro reference\tEnsemble\t1\t3\t50",
    "roland.scva.sc88pro-map.msb001.pc052\tSyn.Strings5\tSCVA / SC-88Pro reference\tEnsemble\t1\t3\t51",
    "roland.scva.sc88pro-map.msb001.pc057\tTrumpet 2\tSCVA / SC-88Pro reference\tBrass\t1\t3\t56",
    "roland.scva.sc88pro-map.msb001.pc058\tTrombone 2\tSCVA / SC-88Pro reference\tBrass\t1\t3\t57",
    "roland.scva.sc88pro-map.msb001.pc059\tTuba 2\tSCVA / SC-88Pro reference\tBrass\t1\t3\t58",
    "roland.scva.sc88pro-map.msb001.pc061\tFr.Horn 2\tSCVA / SC-88Pro reference\tBrass\t1\t3\t60",
    "roland.scva.sc88pro-map.msb001.pc062\tBrass ff\tSCVA / SC-88Pro reference\tBrass\t1\t3\t61",
    "roland.scva.sc88pro-map.msb001.pc063\tJUNO Brass\tSCVA / SC-88Pro reference\tBrass\t1\t3\t62",
    "roland.scva.sc88pro-map.msb001.pc064\tSoft Brass\tSCVA / SC-88Pro reference\tBrass\t1\t3\t63",
    "roland.scva.sc88pro-map.msb001.pc067\tTenor Sax\tSCVA / SC-88Pro reference\tReed\t1\t3\t66",
    "roland.scva.sc88pro-map.msb001.pc068\tBari. Sax\tSCVA / SC-88Pro reference\tReed\t1\t3\t67",
    "roland.scva.sc88pro-map.msb001.pc073\tPiccolo\tSCVA / SC-88Pro reference\tPipe\t1\t3\t72",
    "roland.scva.sc88pro-map.msb001.pc074\tFlute 2\tSCVA / SC-88Pro reference\tPipe\t1\t3\t73",
    "roland.scva.sc88pro-map.msb001.pc078\tShakuhachi\tSCVA / SC-88Pro reference\tPipe\t1\t3\t77",
    "roland.scva.sc88pro-map.msb001.pc079\tWhistle 2\tSCVA / SC-88Pro reference\tPipe\t1\t3\t78",
    "roland.scva.sc88pro-map.msb001.pc081\tMG Square\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t80",
    "roland.scva.sc88pro-map.msb001.pc082\tOB2 Saw\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t81",
    "roland.scva.sc88pro-map.msb001.pc083\tVent Synth\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t82",
    "roland.scva.sc88pro-map.msb001.pc084\tTB Lead\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t83",
    "roland.scva.sc88pro-map.msb001.pc087\tBig Fives\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t86",
    "roland.scva.sc88pro-map.msb001.pc088\tBig & Raw\tSCVA / SC-88Pro reference\tSynth Lead\t1\t3\t87",
    "roland.scva.sc88pro-map.msb001.pc089\tFantasia 2\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t88",
    "roland.scva.sc88pro-map.msb001.pc090\tThick Matrix\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t89",
    "roland.scva.sc88pro-map.msb001.pc091\t80's PolySyn\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t90",
    "roland.scva.sc88pro-map.msb001.pc092\tHeaven II\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t91",
    "roland.scva.sc88pro-map.msb001.pc093\tSoftBellPad\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t92",
    "roland.scva.sc88pro-map.msb001.pc094\tTine Pad\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t93",
    "roland.scva.sc88pro-map.msb001.pc095\tVox Pad\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t94",
    "roland.scva.sc88pro-map.msb001.pc096\tPolar Pad\tSCVA / SC-88Pro reference\tSynth Pad\t1\t3\t95",
    "roland.scva.sc88pro-map.msb001.pc097\tHarmo Rain\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t96",
    "roland.scva.sc88pro-map.msb001.pc098\tAncestral\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t97",
    "roland.scva.sc88pro-map.msb001.pc099\tSyn Mallet\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t98",
    "roland.scva.sc88pro-map.msb001.pc100\tWarm Atmos\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t99",
    "roland.scva.sc88pro-map.msb001.pc101\tShining Star\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t100",
    "roland.scva.sc88pro-map.msb001.pc102\tGoblinson\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t101",
    "roland.scva.sc88pro-map.msb001.pc103\tEcho Bell\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t102",
    "roland.scva.sc88pro-map.msb001.pc104\tStar Theme 2\tSCVA / SC-88Pro reference\tSynth SFX\t1\t3\t103",
    "roland.scva.sc88pro-map.msb001.pc105\tSitar 2\tSCVA / SC-88Pro reference\tEthnic\t1\t3\t104",
    "roland.scva.sc88pro-map.msb001.pc106\tMuted Banjo\tSCVA / SC-88Pro reference\tEthnic\t1\t3\t105",
    "roland.scva.sc88pro-map.msb001.pc107\tTsugaru\tSCVA / SC-88Pro reference\tEthnic\t1\t3\t106",
    "roland.scva.sc88pro-map.msb001.pc108\tGu Zheng\tSCVA / SC-88Pro reference\tEthnic\t1\t3\t107",
    "roland.scva.sc88pro-map.msb001.pc112\tShanai 2\tSCVA / SC-88Pro reference\tEthnic\t1\t3\t111",
    "roland.scva.sc88pro-map.msb001.pc115\tIsland Mlt\tSCVA / SC-88Pro reference\tPercussive\t1\t3\t114",
    "roland.scva.sc88pro-map.msb001.pc117\tSmall Taiko\tSCVA / SC-88Pro reference\tPercussive\t1\t3\t116",
    "roland.scva.sc88pro-map.msb001.pc118\tReal Tom\tSCVA / SC-88Pro reference\tPercussive\t1\t3\t117",
    "roland.scva.sc88pro-map.msb001.pc120\tReverse Cym2\tSCVA / SC-88Pro reference\tPercussive\t1\t3\t119",
    "roland.scva.sc88pro-map.msb001.pc121\tGt.Cut Noise\tSCVA / SC-88Pro reference\tSFX\t1\t3\t120",
    "roland.scva.sc88pro-map.msb001.pc122\tFl.Key Click\tSCVA / SC-88Pro reference\tSFX\t1\t3\t121",
    "roland.scva.sc88pro-map.msb001.pc123\tRain\tSCVA / SC-88Pro reference\tSFX\t1\t3\t122",
    "roland.scva.sc88pro-map.msb001.pc124\tDog\tSCVA / SC-88Pro reference\tSFX\t1\t3\t123",
    "roland.scva.sc88pro-map.msb001.pc125\tTelephone 2\tSCVA / SC-88Pro reference\tSFX\t1\t3\t124",
    "roland.scva.sc88pro-map.msb001.pc126\tCar-Engine\tSCVA / SC-88Pro reference\tSFX\t1\t3\t125",
    "roland.scva.sc88pro-map.msb001.pc127\tLaughing\tSCVA / SC-88Pro reference\tSFX\t1\t3\t126",
    "roland.scva.sc88pro-map.msb001.pc128\tMachine Gun\tSCVA / SC-88Pro reference\tSFX\t1\t3\t127",
    "roland.scva.sc88pro-map.msb002.pc003\tEG+Rhodes 2\tSCVA / SC-88Pro reference\tPiano\t2\t3\t2",
    "roland.scva.sc88pro-map.msb002.pc018\tE.Organ 16+2\tSCVA / SC-88Pro reference\tOrgan\t2\t3\t17",
    "roland.scva.sc88pro-map.msb002.pc028\tOpen Hard 1\tSCVA / SC-88Pro reference\tGuitar\t2\t3\t27",
    "roland.scva.sc88pro-map.msb002.pc029\tTC Muted Gt.\tSCVA / SC-88Pro reference\tGuitar\t2\t3\t28",
    "roland.scva.sc88pro-map.msb002.pc030\tOverdrive 3\tSCVA / SC-88Pro reference\tGuitar\t2\t3\t29",
    "roland.scva.sc88pro-map.msb002.pc031\tDazed Guitar\tSCVA / SC-88Pro reference\tGuitar\t2\t3\t30",
    "roland.scva.sc88pro-map.msb002.pc034\tJazz Bass\tSCVA / SC-88Pro reference\tBass\t2\t3\t33",
    "roland.scva.sc88pro-map.msb002.pc035\tPicked Bass3\tSCVA / SC-88Pro reference\tBass\t2\t3\t34",
    "roland.scva.sc88pro-map.msb002.pc036\tFretless Bs3\tSCVA / SC-88Pro reference\tBass\t2\t3\t35",
    "roland.scva.sc88pro-map.msb002.pc039\tCS Bass\tSCVA / SC-88Pro reference\tBass\t2\t3\t38",
    "roland.scva.sc88pro-map.msb002.pc040\tModular Bass\tSCVA / SC-88Pro reference\tBass\t2\t3\t39",
    "roland.scva.sc88pro-map.msb002.pc046\tChamber Pizz\tSCVA / SC-88Pro reference\tStrings / Orchestra\t2\t3\t45",
    "roland.scva.sc88pro-map.msb002.pc049\tChamberStr\tSCVA / SC-88Pro reference\tEnsemble\t2\t3\t48",
    "roland.scva.sc88pro-map.msb002.pc051\tStackStrings\tSCVA / SC-88Pro reference\tEnsemble\t2\t3\t50",
    "roland.scva.sc88pro-map.msb002.pc052\tJUNO Strings\tSCVA / SC-88Pro reference\tEnsemble\t2\t3\t51",
    "roland.scva.sc88pro-map.msb002.pc057\tTrumpet\tSCVA / SC-88Pro reference\tBrass\t2\t3\t56",
    "roland.scva.sc88pro-map.msb002.pc058\tTwin bones\tSCVA / SC-88Pro reference\tBrass\t2\t3\t57",
    "roland.scva.sc88pro-map.msb002.pc061\tHorn + Orche\tSCVA / SC-88Pro reference\tBrass\t2\t3\t60",
    "roland.scva.sc88pro-map.msb002.pc062\tBones Sect.\tSCVA / SC-88Pro reference\tBrass\t2\t3\t61",
    "roland.scva.sc88pro-map.msb002.pc063\tStackBrass\tSCVA / SC-88Pro reference\tBrass\t2\t3\t62",
    "roland.scva.sc88pro-map.msb002.pc064\tWarm Brass\tSCVA / SC-88Pro reference\tBrass\t2\t3\t63",
    "roland.scva.sc88pro-map.msb002.pc074\tFlute Exp.\tSCVA / SC-88Pro reference\tPipe\t2\t3\t73",
    "roland.scva.sc88pro-map.msb002.pc081\tHollow Mini\tSCVA / SC-88Pro reference\tSynth Lead\t2\t3\t80",
    "roland.scva.sc88pro-map.msb002.pc082\tPulse Saw\tSCVA / SC-88Pro reference\tSynth Lead\t2\t3\t81",
    "roland.scva.sc88pro-map.msb002.pc083\tPure PanLead\tSCVA / SC-88Pro reference\tSynth Lead\t2\t3\t82",
    "roland.scva.sc88pro-map.msb002.pc087\t5th Lead\tSCVA / SC-88Pro reference\tSynth Lead\t2\t3\t86",
    "roland.scva.sc88pro-map.msb002.pc088\tFat & Perky\tSCVA / SC-88Pro reference\tSynth Lead\t2\t3\t87",
    "roland.scva.sc88pro-map.msb002.pc089\tNew Age Pad\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t88",
    "roland.scva.sc88pro-map.msb002.pc090\tHorn Pad\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t89",
    "roland.scva.sc88pro-map.msb002.pc091\tPolysynth 2\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t90",
    "roland.scva.sc88pro-map.msb002.pc092\tSC Heaven\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t91",
    "roland.scva.sc88pro-map.msb002.pc093\tJP8 Sqr Pad\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t92",
    "roland.scva.sc88pro-map.msb002.pc094\tPanner Pad\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t93",
    "roland.scva.sc88pro-map.msb002.pc095\tVox Sweep\tSCVA / SC-88Pro reference\tSynth Pad\t2\t3\t94",
    "roland.scva.sc88pro-map.msb002.pc097\tAfrican wood\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t96",
    "roland.scva.sc88pro-map.msb002.pc098\tPrologue\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t97",
    "roland.scva.sc88pro-map.msb002.pc099\tSoft Crystal\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t98",
    "roland.scva.sc88pro-map.msb002.pc100\tNylon Harp\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t99",
    "roland.scva.sc88pro-map.msb002.pc101\tOB Stab\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t100",
    "roland.scva.sc88pro-map.msb002.pc102\t50's Sci-Fi\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t101",
    "roland.scva.sc88pro-map.msb002.pc103\tEcho Pan\tSCVA / SC-88Pro reference\tSynth SFX\t2\t3\t102",
    "roland.scva.sc88pro-map.msb002.pc105\tDetune Sitar\tSCVA / SC-88Pro reference\tEthnic\t2\t3\t104",
    "roland.scva.sc88pro-map.msb002.pc120\tReverse Cym3\tSCVA / SC-88Pro reference\tPercussive\t2\t3\t119",
    "roland.scva.sc88pro-map.msb002.pc121\tString Slap\tSCVA / SC-88Pro reference\tSFX\t2\t3\t120",
    "roland.scva.sc88pro-map.msb002.pc123\tThunder\tSCVA / SC-88Pro reference\tSFX\t2\t3\t122",
    "roland.scva.sc88pro-map.msb002.pc124\tHorse-Gallop\tSCVA / SC-88Pro reference\tSFX\t2\t3\t123",
    "roland.scva.sc88pro-map.msb002.pc125\tDoorCreaking\tSCVA / SC-88Pro reference\tSFX\t2\t3\t124",
    "roland.scva.sc88pro-map.msb002.pc126\tCar-Stop\tSCVA / SC-88Pro reference\tSFX\t2\t3\t125",
    "roland.scva.sc88pro-map.msb002.pc127\tScreaming\tSCVA / SC-88Pro reference\tSFX\t2\t3\t126",
    "roland.scva.sc88pro-map.msb002.pc128\tLasergun\tSCVA / SC-88Pro reference\tSFX\t2\t3\t127",
    "roland.scva.sc88pro-map.msb003.pc028\tOpen Hard 2\tSCVA / SC-88Pro reference\tGuitar\t3\t3\t27",
    "roland.scva.sc88pro-map.msb003.pc030\tMore Drive\tSCVA / SC-88Pro reference\tGuitar\t3\t3\t29",
    "roland.scva.sc88pro-map.msb003.pc031\tDistortion\tSCVA / SC-88Pro reference\tGuitar\t3\t3\t30",
    "roland.scva.sc88pro-map.msb003.pc034\tJazz Bass 2\tSCVA / SC-88Pro reference\tBass\t3\t3\t33",
    "roland.scva.sc88pro-map.msb003.pc035\tPicked Bass4\tSCVA / SC-88Pro reference\tBass\t3\t3\t34",
    "roland.scva.sc88pro-map.msb003.pc036\tFretless Bs4\tSCVA / SC-88Pro reference\tBass\t3\t3\t35",
    "roland.scva.sc88pro-map.msb003.pc039\tJP-4 Bass\tSCVA / SC-88Pro reference\tBass\t3\t3\t38",
    "roland.scva.sc88pro-map.msb003.pc040\tSeq Bass\tSCVA / SC-88Pro reference\tBass\t3\t3\t39",
    "roland.scva.sc88pro-map.msb003.pc046\tSt.Pizzicato\tSCVA / SC-88Pro reference\tStrings / Orchestra\t3\t3\t45",
    "roland.scva.sc88pro-map.msb003.pc049\tCello sect.\tSCVA / SC-88Pro reference\tEnsemble\t3\t3\t48",
    "roland.scva.sc88pro-map.msb003.pc051\tJP Strings\tSCVA / SC-88Pro reference\tEnsemble\t3\t3\t50",
    "roland.scva.sc88pro-map.msb003.pc061\tWide FreHrns\tSCVA / SC-88Pro reference\tBrass\t3\t3\t60",
    "roland.scva.sc88pro-map.msb003.pc063\tSH-5 Brass\tSCVA / SC-88Pro reference\tBrass\t3\t3\t62",
    "roland.scva.sc88pro-map.msb003.pc074\tFlt Travelso\tSCVA / SC-88Pro reference\tPipe\t3\t3\t73",
    "roland.scva.sc88pro-map.msb003.pc081\tMellow FM\tSCVA / SC-88Pro reference\tSynth Lead\t3\t3\t80",
    "roland.scva.sc88pro-map.msb003.pc082\tFeline GR\tSCVA / SC-88Pro reference\tSynth Lead\t3\t3\t81",
    "roland.scva.sc88pro-map.msb003.pc087\t5th Ana.Clav\tSCVA / SC-88Pro reference\tSynth Lead\t3\t3\t86",
    "roland.scva.sc88pro-map.msb003.pc088\tJUNO Rave\tSCVA / SC-88Pro reference\tSynth Lead\t3\t3\t87",
    "roland.scva.sc88pro-map.msb003.pc089\tBell Heaven\tSCVA / SC-88Pro reference\tSynth Pad\t3\t3\t88",
    "roland.scva.sc88pro-map.msb003.pc090\tRotary Strng\tSCVA / SC-88Pro reference\tSynth Pad\t3\t3\t89",
    "roland.scva.sc88pro-map.msb003.pc091\tPoly King\tSCVA / SC-88Pro reference\tSynth Pad\t3\t3\t90",
    "roland.scva.sc88pro-map.msb003.pc093\t7thBelPad\tSCVA / SC-88Pro reference\tSynth Pad\t3\t3\t92",
    "roland.scva.sc88pro-map.msb003.pc097\tAnklung Pad\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t96",
    "roland.scva.sc88pro-map.msb003.pc098\tPrologue 2\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t97",
    "roland.scva.sc88pro-map.msb003.pc099\tRound Glock\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t98",
    "roland.scva.sc88pro-map.msb003.pc100\tHarpvox\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t99",
    "roland.scva.sc88pro-map.msb003.pc102\tAbduction\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t101",
    "roland.scva.sc88pro-map.msb003.pc103\tEcho Pan 2\tSCVA / SC-88Pro reference\tSynth SFX\t3\t3\t102",
    "roland.scva.sc88pro-map.msb003.pc105\tSitar 3\tSCVA / SC-88Pro reference\tEthnic\t3\t3\t104",
    "roland.scva.sc88pro-map.msb003.pc121\tGt.CutNoise2\tSCVA / SC-88Pro reference\tSFX\t3\t3\t120",
    "roland.scva.sc88pro-map.msb003.pc123\tWind\tSCVA / SC-88Pro reference\tSFX\t3\t3\t122",
    "roland.scva.sc88pro-map.msb003.pc124\tBird 2\tSCVA / SC-88Pro reference\tSFX\t3\t3\t123",
    "roland.scva.sc88pro-map.msb003.pc125\tDoor\tSCVA / SC-88Pro reference\tSFX\t3\t3\t124",
    "roland.scva.sc88pro-map.msb003.pc126\tCar-Pass\tSCVA / SC-88Pro reference\tSFX\t3\t3\t125",
    "roland.scva.sc88pro-map.msb003.pc127\tPunch\tSCVA / SC-88Pro reference\tSFX\t3\t3\t126",
    "roland.scva.sc88pro-map.msb003.pc128\tExplosion\tSCVA / SC-88Pro reference\tSFX\t3\t3\t127",
    "roland.scva.sc88pro-map.msb004.pc028\tJC Clean Gt.\tSCVA / SC-88Pro reference\tGuitar\t4\t3\t27",
    "roland.scva.sc88pro-map.msb004.pc031\tDist.Fast\tSCVA / SC-88Pro reference\tGuitar\t4\t3\t30",
    "roland.scva.sc88pro-map.msb004.pc034\tRock Bass\tSCVA / SC-88Pro reference\tBass\t4\t3\t33",
    "roland.scva.sc88pro-map.msb004.pc036\tSyn Fretless\tSCVA / SC-88Pro reference\tBass\t4\t3\t35",
    "roland.scva.sc88pro-map.msb004.pc039\tJP-8 Bass\tSCVA / SC-88Pro reference\tBass\t4\t3\t38",
    "roland.scva.sc88pro-map.msb004.pc040\tMG Bass\tSCVA / SC-88Pro reference\tBass\t4\t3\t39",
    "roland.scva.sc88pro-map.msb004.pc063\tMKS Brass\tSCVA / SC-88Pro reference\tBrass\t4\t3\t62",
    "roland.scva.sc88pro-map.msb004.pc081\tCC Solo\tSCVA / SC-88Pro reference\tSynth Lead\t4\t3\t80",
    "roland.scva.sc88pro-map.msb004.pc082\tBig Lead\tSCVA / SC-88Pro reference\tSynth Lead\t4\t3\t81",
    "roland.scva.sc88pro-map.msb004.pc088\tJP8 BsLead 1\tSCVA / SC-88Pro reference\tSynth Lead\t4\t3\t87",
    "roland.scva.sc88pro-map.msb004.pc090\tOB Soft Pad\tSCVA / SC-88Pro reference\tSynth Pad\t4\t3\t89",
    "roland.scva.sc88pro-map.msb004.pc097\tRattle Pad\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t96",
    "roland.scva.sc88pro-map.msb004.pc098\tHols Strings\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t97",
    "roland.scva.sc88pro-map.msb004.pc099\tLoud Glock\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t98",
    "roland.scva.sc88pro-map.msb004.pc100\tHollowReleas\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t99",
    "roland.scva.sc88pro-map.msb004.pc102\tAuhbient\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t101",
    "roland.scva.sc88pro-map.msb004.pc103\tBig Panner\tSCVA / SC-88Pro reference\tSynth SFX\t4\t3\t102",
    "roland.scva.sc88pro-map.msb004.pc121\tDist.CutNoiz\tSCVA / SC-88Pro reference\tSFX\t4\t3\t120",
    "roland.scva.sc88pro-map.msb004.pc123\tStream\tSCVA / SC-88Pro reference\tSFX\t4\t3\t122",
    "roland.scva.sc88pro-map.msb004.pc124\tKitty\tSCVA / SC-88Pro reference\tSFX\t4\t3\t123",
    "roland.scva.sc88pro-map.msb004.pc125\tScratch\tSCVA / SC-88Pro reference\tSFX\t4\t3\t124",
    "roland.scva.sc88pro-map.msb004.pc126\tCar-Crash\tSCVA / SC-88Pro reference\tSFX\t4\t3\t125",
    "roland.scva.sc88pro-map.msb004.pc127\tHeart Beat\tSCVA / SC-88Pro reference\tSFX\t4\t3\t126",
    "roland.scva.sc88pro-map.msb004.pc128\tEruption\tSCVA / SC-88Pro reference\tSFX\t4\t3\t127",
    "roland.scva.sc88pro-map.msb005.pc036\tMr.Smooth\tSCVA / SC-88Pro reference\tBass\t5\t3\t35",
    "roland.scva.sc88pro-map.msb005.pc039\tP5 Bass\tSCVA / SC-88Pro reference\tBass\t5\t3\t38",
    "roland.scva.sc88pro-map.msb005.pc040\tMg Oct Bass 1\tSCVA / SC-88Pro reference\tBass\t5\t3\t39",
    "roland.scva.sc88pro-map.msb005.pc081\tShmoog\tSCVA / SC-88Pro reference\tSynth Lead\t5\t3\t80",
    "roland.scva.sc88pro-map.msb005.pc082\tVelo Lead\tSCVA / SC-88Pro reference\tSynth Lead\t5\t3\t81",
    "roland.scva.sc88pro-map.msb005.pc088\tJP8 BsLead 2\tSCVA / SC-88Pro reference\tSynth Lead\t5\t3\t87",
    "roland.scva.sc88pro-map.msb005.pc099\tGlockenChime\tSCVA / SC-88Pro reference\tSynth SFX\t5\t3\t98",
    "roland.scva.sc88pro-map.msb005.pc100\tNylon+Rhodes\tSCVA / SC-88Pro reference\tSynth SFX\t5\t3\t99",
    "roland.scva.sc88pro-map.msb005.pc102\tLFO Pad\tSCVA / SC-88Pro reference\tSynth SFX\t5\t3\t101",
    "roland.scva.sc88pro-map.msb005.pc103\tReso Panner\tSCVA / SC-88Pro reference\tSynth SFX\t5\t3\t102",
    "roland.scva.sc88pro-map.msb005.pc121\tBass Slide\tSCVA / SC-88Pro reference\tSFX\t5\t3\t120",
    "roland.scva.sc88pro-map.msb005.pc123\tBubble\tSCVA / SC-88Pro reference\tSFX\t5\t3\t122",
    "roland.scva.sc88pro-map.msb005.pc124\tGrowl\tSCVA / SC-88Pro reference\tSFX\t5\t3\t123",
    "roland.scva.sc88pro-map.msb005.pc125\tWind Chimes\tSCVA / SC-88Pro reference\tSFX\t5\t3\t124",
    "roland.scva.sc88pro-map.msb005.pc126\tSiren\tSCVA / SC-88Pro reference\tSFX\t5\t3\t125",
    "roland.scva.sc88pro-map.msb005.pc127\tFootsteps\tSCVA / SC-88Pro reference\tSFX\t5\t3\t126",
    "roland.scva.sc88pro-map.msb005.pc128\tBig Shot\tSCVA / SC-88Pro reference\tSFX\t5\t3\t127",
    "roland.scva.sc88pro-map.msb006.pc039\tJPMG Bass\tSCVA / SC-88Pro reference\tBass\t6\t3\t38",
    "roland.scva.sc88pro-map.msb006.pc040\tMG Oct Bass2\tSCVA / SC-88Pro reference\tBass\t6\t3\t39",
    "roland.scva.sc88pro-map.msb006.pc081\tLM Square\tSCVA / SC-88Pro reference\tSynth Lead\t6\t3\t80",
    "roland.scva.sc88pro-map.msb006.pc082\tGR-300\tSCVA / SC-88Pro reference\tSynth Lead\t6\t3\t81",
    "roland.scva.sc88pro-map.msb006.pc088\tSH-5 Bs.Lead\tSCVA / SC-88Pro reference\tSynth Lead\t6\t3\t87",
    "roland.scva.sc88pro-map.msb006.pc099\tClear Bells\tSCVA / SC-88Pro reference\tSynth SFX\t6\t3\t98",
    "roland.scva.sc88pro-map.msb006.pc100\tAmbient Pad\tSCVA / SC-88Pro reference\tSynth SFX\t6\t3\t99",
    "roland.scva.sc88pro-map.msb006.pc102\tRandom Str\tSCVA / SC-88Pro reference\tSynth SFX\t6\t3\t101",
    "roland.scva.sc88pro-map.msb006.pc103\tWater Piano\tSCVA / SC-88Pro reference\tSynth SFX\t6\t3\t102",
    "roland.scva.sc88pro-map.msb006.pc121\tPick Scrape\tSCVA / SC-88Pro reference\tSFX\t6\t3\t120",
    "roland.scva.sc88pro-map.msb006.pc123\tWind 2\tSCVA / SC-88Pro reference\tSFX\t6\t3\t122",
    "roland.scva.sc88pro-map.msb006.pc126\tTrain\tSCVA / SC-88Pro reference\tSFX\t6\t3\t125",
    "roland.scva.sc88pro-map.msb006.pc127\tApplause 2\tSCVA / SC-88Pro reference\tSFX\t6\t3\t126",
    "roland.scva.sc88pro-map.msb007.pc040\tMG Blip Bs\tSCVA / SC-88Pro reference\tBass\t7\t3\t39",
    "roland.scva.sc88pro-map.msb007.pc082\tLA Saw\tSCVA / SC-88Pro reference\tSynth Lead\t7\t3\t81",
    "roland.scva.sc88pro-map.msb007.pc099\tChristmasBel\tSCVA / SC-88Pro reference\tSynth SFX\t7\t3\t98",
    "roland.scva.sc88pro-map.msb007.pc100\tInvisible\tSCVA / SC-88Pro reference\tSynth SFX\t7\t3\t99",
    "roland.scva.sc88pro-map.msb007.pc102\tRandom Pad\tSCVA / SC-88Pro reference\tSynth SFX\t7\t3\t101",
    "roland.scva.sc88pro-map.msb007.pc125\tScratch 2\tSCVA / SC-88Pro reference\tSFX\t7\t3\t124",
    "roland.scva.sc88pro-map.msb007.pc126\tJetplane\tSCVA / SC-88Pro reference\tSFX\t7\t3\t125",
    "roland.scva.sc88pro-map.msb007.pc127\tSmall Club\tSCVA / SC-88Pro reference\tSFX\t7\t3\t126",
    "roland.scva.sc88pro-map.msb008.pc001\tPiano 1w\tSCVA / SC-88Pro reference\tPiano\t8\t3\t0",
    "roland.scva.sc88pro-map.msb008.pc002\tPiano 2w\tSCVA / SC-88Pro reference\tPiano\t8\t3\t1",
    "roland.scva.sc88pro-map.msb008.pc003\tPiano 3w\tSCVA / SC-88Pro reference\tPiano\t8\t3\t2",
    "roland.scva.sc88pro-map.msb008.pc004\tHonky-tonk 2\tSCVA / SC-88Pro reference\tPiano\t8\t3\t3",
    "roland.scva.sc88pro-map.msb008.pc005\tSt.Soft EP\tSCVA / SC-88Pro reference\tPiano\t8\t3\t4",
    "roland.scva.sc88pro-map.msb008.pc006\tDetuned EP 2\tSCVA / SC-88Pro reference\tPiano\t8\t3\t5",
    "roland.scva.sc88pro-map.msb008.pc007\tCoupled Hps.\tSCVA / SC-88Pro reference\tPiano\t8\t3\t6",
    "roland.scva.sc88pro-map.msb008.pc008\tComp Clav.\tSCVA / SC-88Pro reference\tPiano\t8\t3\t7",
    "roland.scva.sc88pro-map.msb008.pc012\tVibraphone w\tSCVA / SC-88Pro reference\tChromatic Percussion\t8\t3\t11",
    "roland.scva.sc88pro-map.msb008.pc013\tMarimba w\tSCVA / SC-88Pro reference\tChromatic Percussion\t8\t3\t12",
    "roland.scva.sc88pro-map.msb008.pc015\tChurch Bell\tSCVA / SC-88Pro reference\tChromatic Percussion\t8\t3\t14",
    "roland.scva.sc88pro-map.msb008.pc016\tCimbalom\tSCVA / SC-88Pro reference\tChromatic Percussion\t8\t3\t15",
    "roland.scva.sc88pro-map.msb008.pc017\tTrem. Organ\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t16",
    "roland.scva.sc88pro-map.msb008.pc018\tChorus Or.2\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t17",
    "roland.scva.sc88pro-map.msb008.pc019\tRotary Org.\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t18",
    "roland.scva.sc88pro-map.msb008.pc020\tChurch Org.2\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t19",
    "roland.scva.sc88pro-map.msb008.pc021\tWind Organ\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t20",
    "roland.scva.sc88pro-map.msb008.pc022\tAccordion It\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t21",
    "roland.scva.sc88pro-map.msb008.pc024\tBandoneon 2\tSCVA / SC-88Pro reference\tOrgan\t8\t3\t23",
    "roland.scva.sc88pro-map.msb008.pc025\tUkulele\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t24",
    "roland.scva.sc88pro-map.msb008.pc026\t12-str.Gt\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t25",
    "roland.scva.sc88pro-map.msb008.pc027\tPedal Steel\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t26",
    "roland.scva.sc88pro-map.msb008.pc028\tChorus Gt.\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t27",
    "roland.scva.sc88pro-map.msb008.pc029\tFunk Pop\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t28",
    "roland.scva.sc88pro-map.msb008.pc030\tLP OverDrvGt\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t29",
    "roland.scva.sc88pro-map.msb008.pc031\tFeedback Gt.\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t30",
    "roland.scva.sc88pro-map.msb008.pc032\tGt. Feedback\tSCVA / SC-88Pro reference\tGuitar\t8\t3\t31",
    "roland.scva.sc88pro-map.msb008.pc033\tWild A.Bass\tSCVA / SC-88Pro reference\tBass\t8\t3\t32",
    "roland.scva.sc88pro-map.msb008.pc034\tChorusJazzBs\tSCVA / SC-88Pro reference\tBass\t8\t3\t33",
    "roland.scva.sc88pro-map.msb008.pc035\tMuted PickBs\tSCVA / SC-88Pro reference\tBass\t8\t3\t34",
    "roland.scva.sc88pro-map.msb008.pc036\tWood+FlessBs\tSCVA / SC-88Pro reference\tBass\t8\t3\t35",
    "roland.scva.sc88pro-map.msb008.pc037\tReso Slap\tSCVA / SC-88Pro reference\tBass\t8\t3\t36",
    "roland.scva.sc88pro-map.msb008.pc038\tFM Slap\tSCVA / SC-88Pro reference\tBass\t8\t3\t37",
    "roland.scva.sc88pro-map.msb008.pc039\tAcid Bass\tSCVA / SC-88Pro reference\tBass\t8\t3\t38",
    "roland.scva.sc88pro-map.msb008.pc040\tBeef FM Bass\tSCVA / SC-88Pro reference\tBass\t8\t3\t39",
    "roland.scva.sc88pro-map.msb008.pc041\tSlow Violin\tSCVA / SC-88Pro reference\tStrings / Orchestra\t8\t3\t40",
    "roland.scva.sc88pro-map.msb008.pc045\tSlow Tremolo\tSCVA / SC-88Pro reference\tStrings / Orchestra\t8\t3\t44",
    "roland.scva.sc88pro-map.msb008.pc046\tSolo Pizz.\tSCVA / SC-88Pro reference\tStrings / Orchestra\t8\t3\t45",
    "roland.scva.sc88pro-map.msb008.pc049\tOrchestra\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t48",
    "roland.scva.sc88pro-map.msb008.pc050\tLegato Str.\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t49",
    "roland.scva.sc88pro-map.msb008.pc051\tSyn.Strings3\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t50",
    "roland.scva.sc88pro-map.msb008.pc052\tAir Strings\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t51",
    "roland.scva.sc88pro-map.msb008.pc053\tSt.ChoirAahs\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t52",
    "roland.scva.sc88pro-map.msb008.pc054\tVoice Dahs\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t53",
    "roland.scva.sc88pro-map.msb008.pc055\tSyn.Voice\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t54",
    "roland.scva.sc88pro-map.msb008.pc056\tImpact Hit\tSCVA / SC-88Pro reference\tEnsemble\t8\t3\t55",
    "roland.scva.sc88pro-map.msb008.pc057\tFlugel Horn\tSCVA / SC-88Pro reference\tBrass\t8\t3\t56",
    "roland.scva.sc88pro-map.msb008.pc058\tBs. Trombone\tSCVA / SC-88Pro reference\tBrass\t8\t3\t57",
    "roland.scva.sc88pro-map.msb008.pc060\tMuted Horns\tSCVA / SC-88Pro reference\tBrass\t8\t3\t59",
    "roland.scva.sc88pro-map.msb008.pc061\tF.Hrn Slow\tSCVA / SC-88Pro reference\tBrass\t8\t3\t60",
    "roland.scva.sc88pro-map.msb008.pc062\tBrass 2\tSCVA / SC-88Pro reference\tBrass\t8\t3\t61",
    "roland.scva.sc88pro-map.msb008.pc063\tPro Brass\tSCVA / SC-88Pro reference\tBrass\t8\t3\t62",
    "roland.scva.sc88pro-map.msb008.pc064\tSynBrass sfz\tSCVA / SC-88Pro reference\tBrass\t8\t3\t63",
    "roland.scva.sc88pro-map.msb008.pc065\tSopranoExp.\tSCVA / SC-88Pro reference\tReed\t8\t3\t64",
    "roland.scva.sc88pro-map.msb008.pc066\tAltoSax Exp.\tSCVA / SC-88Pro reference\tReed\t8\t3\t65",
    "roland.scva.sc88pro-map.msb008.pc067\tBreathyTn.\tSCVA / SC-88Pro reference\tReed\t8\t3\t66",
    "roland.scva.sc88pro-map.msb008.pc069\tOboe Exp.\tSCVA / SC-88Pro reference\tReed\t8\t3\t68",
    "roland.scva.sc88pro-map.msb008.pc072\tBs Clarinet\tSCVA / SC-88Pro reference\tReed\t8\t3\t71",
    "roland.scva.sc88pro-map.msb008.pc073\tNay\tSCVA / SC-88Pro reference\tPipe\t8\t3\t72",
    "roland.scva.sc88pro-map.msb008.pc074\tFlute + Vln\tSCVA / SC-88Pro reference\tPipe\t8\t3\t73",
    "roland.scva.sc88pro-map.msb008.pc076\tKawala\tSCVA / SC-88Pro reference\tPipe\t8\t3\t75",
    "roland.scva.sc88pro-map.msb008.pc081\t2600 Sine\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t80",
    "roland.scva.sc88pro-map.msb008.pc082\tDoctor Solo\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t81",
    "roland.scva.sc88pro-map.msb008.pc084\tMad Lead\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t83",
    "roland.scva.sc88pro-map.msb008.pc085\tDist.Lead\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t84",
    "roland.scva.sc88pro-map.msb008.pc086\tVox Lead\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t85",
    "roland.scva.sc88pro-map.msb008.pc087\t4th Lead\tSCVA / SC-88Pro reference\tSynth Lead\t8\t3\t86",
    "roland.scva.sc88pro-map.msb008.pc090\tOctave Pad\tSCVA / SC-88Pro reference\tSynth Pad\t8\t3\t89",
    "roland.scva.sc88pro-map.msb008.pc091\tPower Stack\tSCVA / SC-88Pro reference\tSynth Pad\t8\t3\t90",
    "roland.scva.sc88pro-map.msb008.pc092\tCosmic Voice\tSCVA / SC-88Pro reference\tSynth Pad\t8\t3\t91",
    "roland.scva.sc88pro-map.msb008.pc095\tHorror Pad\tSCVA / SC-88Pro reference\tSynth Pad\t8\t3\t94",
    "roland.scva.sc88pro-map.msb008.pc096\tConverge\tSCVA / SC-88Pro reference\tSynth Pad\t8\t3\t95",
    "roland.scva.sc88pro-map.msb008.pc097\tClavi Pad\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t96",
    "roland.scva.sc88pro-map.msb008.pc098\tRave\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t97",
    "roland.scva.sc88pro-map.msb008.pc099\tVibra Bells\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t98",
    "roland.scva.sc88pro-map.msb008.pc100\tPulsey Key\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t99",
    "roland.scva.sc88pro-map.msb008.pc101\tOrg Bell\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t100",
    "roland.scva.sc88pro-map.msb008.pc102\tLowBirds Pad\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t101",
    "roland.scva.sc88pro-map.msb008.pc103\tPan Sequence\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t102",
    "roland.scva.sc88pro-map.msb008.pc104\tDream Pad\tSCVA / SC-88Pro reference\tSynth SFX\t8\t3\t103",
    "roland.scva.sc88pro-map.msb008.pc105\tTambra\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t104",
    "roland.scva.sc88pro-map.msb008.pc106\tRabab\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t105",
    "roland.scva.sc88pro-map.msb008.pc107\tSyn Shamisen\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t106",
    "roland.scva.sc88pro-map.msb008.pc108\tTaisho Koto\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t107",
    "roland.scva.sc88pro-map.msb008.pc109\tSanza\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t108",
    "roland.scva.sc88pro-map.msb008.pc110\tDidgeridoo\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t109",
    "roland.scva.sc88pro-map.msb008.pc111\tEr Hu\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t110",
    "roland.scva.sc88pro-map.msb008.pc112\tPungi\tSCVA / SC-88Pro reference\tEthnic\t8\t3\t111",
    "roland.scva.sc88pro-map.msb008.pc113\tBonang\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t112",
    "roland.scva.sc88pro-map.msb008.pc114\tAtarigane\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t113",
    "roland.scva.sc88pro-map.msb008.pc116\tCastanets\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t115",
    "roland.scva.sc88pro-map.msb008.pc117\tConcert BD\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t116",
    "roland.scva.sc88pro-map.msb008.pc118\tMelo. Tom 2\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t117",
    "roland.scva.sc88pro-map.msb008.pc119\t808 Tom\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t118",
    "roland.scva.sc88pro-map.msb008.pc120\tRev.Snare 1\tSCVA / SC-88Pro reference\tPercussive\t8\t3\t119",
    "roland.scva.sc88pro-map.msb008.pc121\tGt. FX Menu\tSCVA / SC-88Pro reference\tSFX\t8\t3\t120",
    "roland.scva.sc88pro-map.msb008.pc125\tScratchKey\tSCVA / SC-88Pro reference\tSFX\t8\t3\t124",
    "roland.scva.sc88pro-map.msb008.pc126\tStarship\tSCVA / SC-88Pro reference\tSFX\t8\t3\t125",
    "roland.scva.sc88pro-map.msb008.pc127\tApplauseWave\tSCVA / SC-88Pro reference\tSFX\t8\t3\t126",
    "roland.scva.sc88pro-map.msb009.pc005\tCho.E.Piano\tSCVA / SC-88Pro reference\tPiano\t9\t3\t4",
    "roland.scva.sc88pro-map.msb009.pc012\tVibraphones\tSCVA / SC-88Pro reference\tChromatic Percussion\t9\t3\t11",
    "roland.scva.sc88pro-map.msb009.pc015\tCarillon\tSCVA / SC-88Pro reference\tChromatic Percussion\t9\t3\t14",
    "roland.scva.sc88pro-map.msb009.pc017\tOrgan.o\tSCVA / SC-88Pro reference\tOrgan\t9\t3\t16",
    "roland.scva.sc88pro-map.msb009.pc018\tOctave Organ\tSCVA / SC-88Pro reference\tOrgan\t9\t3\t17",
    "roland.scva.sc88pro-map.msb009.pc022\tDist. Accord\tSCVA / SC-88Pro reference\tOrgan\t9\t3\t21",
    "roland.scva.sc88pro-map.msb009.pc026\tNylon+Steel\tSCVA / SC-88Pro reference\tGuitar\t9\t3\t25",
    "roland.scva.sc88pro-map.msb009.pc028\tJC Chorus Gt\tSCVA / SC-88Pro reference\tGuitar\t9\t3\t27",
    "roland.scva.sc88pro-map.msb009.pc030\tLP OverDrv\tSCVA / SC-88Pro reference\tGuitar\t9\t3\t29",
    "roland.scva.sc88pro-map.msb009.pc031\tFeedback Gt2\tSCVA / SC-88Pro reference\tGuitar\t9\t3\t30",
    "roland.scva.sc88pro-map.msb009.pc032\tGt.Feedback2\tSCVA / SC-88Pro reference\tGuitar\t9\t3\t31",
    "roland.scva.sc88pro-map.msb009.pc037\tUnison Slap\tSCVA / SC-88Pro reference\tBass\t9\t3\t36",
    "roland.scva.sc88pro-map.msb009.pc039\tTB303 Bass\tSCVA / SC-88Pro reference\tBass\t9\t3\t38",
    "roland.scva.sc88pro-map.msb009.pc040\tDly Bass\tSCVA / SC-88Pro reference\tBass\t9\t3\t39",
    "roland.scva.sc88pro-map.msb009.pc045\tSuspense Str\tSCVA / SC-88Pro reference\tStrings / Orchestra\t9\t3\t44",
    "roland.scva.sc88pro-map.msb009.pc049\tOrchestra 2\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t48",
    "roland.scva.sc88pro-map.msb009.pc050\tWarm Strings\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t49",
    "roland.scva.sc88pro-map.msb009.pc051\tSyn.Strings4\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t50",
    "roland.scva.sc88pro-map.msb009.pc053\tMelted Choir\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t52",
    "roland.scva.sc88pro-map.msb009.pc055\tSilent Night\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t54",
    "roland.scva.sc88pro-map.msb009.pc056\tPhilly Hit\tSCVA / SC-88Pro reference\tEnsemble\t9\t3\t55",
    "roland.scva.sc88pro-map.msb009.pc061\tDual Horns\tSCVA / SC-88Pro reference\tBrass\t9\t3\t60",
    "roland.scva.sc88pro-map.msb009.pc062\tBrass 3\tSCVA / SC-88Pro reference\tBrass\t9\t3\t61",
    "roland.scva.sc88pro-map.msb009.pc063\tP5 Brass\tSCVA / SC-88Pro reference\tBrass\t9\t3\t62",
    "roland.scva.sc88pro-map.msb009.pc064\tOB Brass\tSCVA / SC-88Pro reference\tBrass\t9\t3\t63",
    "roland.scva.sc88pro-map.msb009.pc066\tGrow Sax\tSCVA / SC-88Pro reference\tReed\t9\t3\t65",
    "roland.scva.sc88pro-map.msb009.pc067\tSt.Tenor Sax\tSCVA / SC-88Pro reference\tReed\t9\t3\t66",
    "roland.scva.sc88pro-map.msb009.pc073\tNay Tremolo\tSCVA / SC-88Pro reference\tPipe\t9\t3\t72",
    "roland.scva.sc88pro-map.msb009.pc081\tSine Lead\tSCVA / SC-88Pro reference\tSynth Lead\t9\t3\t80",
    "roland.scva.sc88pro-map.msb009.pc082\tFat Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t9\t3\t81",
    "roland.scva.sc88pro-map.msb009.pc085\tAcid Guitar1\tSCVA / SC-88Pro reference\tSynth Lead\t9\t3\t84",
    "roland.scva.sc88pro-map.msb009.pc086\tLFO Vox\tSCVA / SC-88Pro reference\tSynth Lead\t9\t3\t85",
    "roland.scva.sc88pro-map.msb009.pc090\tStack Pad\tSCVA / SC-88Pro reference\tSynth Pad\t9\t3\t89",
    "roland.scva.sc88pro-map.msb009.pc091\tOctave Stack\tSCVA / SC-88Pro reference\tSynth Pad\t9\t3\t90",
    "roland.scva.sc88pro-map.msb009.pc092\tAuh Vox\tSCVA / SC-88Pro reference\tSynth Pad\t9\t3\t91",
    "roland.scva.sc88pro-map.msb009.pc096\tShwimmer\tSCVA / SC-88Pro reference\tSynth Pad\t9\t3\t95",
    "roland.scva.sc88pro-map.msb009.pc099\tDigi Bells\tSCVA / SC-88Pro reference\tSynth SFX\t9\t3\t98",
    "roland.scva.sc88pro-map.msb009.pc100\tNoise Piano\tSCVA / SC-88Pro reference\tSynth SFX\t9\t3\t99",
    "roland.scva.sc88pro-map.msb009.pc102\tFalling Down\tSCVA / SC-88Pro reference\tSynth SFX\t9\t3\t101",
    "roland.scva.sc88pro-map.msb009.pc103\tAqua\tSCVA / SC-88Pro reference\tSynth SFX\t9\t3\t102",
    "roland.scva.sc88pro-map.msb009.pc104\tSilky Pad\tSCVA / SC-88Pro reference\tSynth SFX\t9\t3\t103",
    "roland.scva.sc88pro-map.msb009.pc106\tSan Xian\tSCVA / SC-88Pro reference\tEthnic\t9\t3\t105",
    "roland.scva.sc88pro-map.msb009.pc111\tGao Hu\tSCVA / SC-88Pro reference\tEthnic\t9\t3\t110",
    "roland.scva.sc88pro-map.msb009.pc113\tGender\tSCVA / SC-88Pro reference\tPercussive\t9\t3\t112",
    "roland.scva.sc88pro-map.msb009.pc118\tRock Tom\tSCVA / SC-88Pro reference\tPercussive\t9\t3\t117",
    "roland.scva.sc88pro-map.msb009.pc119\tElec Perc\tSCVA / SC-88Pro reference\tPercussive\t9\t3\t118",
    "roland.scva.sc88pro-map.msb009.pc120\tRev.Snare 2\tSCVA / SC-88Pro reference\tPercussive\t9\t3\t119",
    "roland.scva.sc88pro-map.msb009.pc121\tBartok Pizz.\tSCVA / SC-88Pro reference\tSFX\t9\t3\t120",
    "roland.scva.sc88pro-map.msb009.pc125\tTapeRewind\tSCVA / SC-88Pro reference\tSFX\t9\t3\t124",
    "roland.scva.sc88pro-map.msb009.pc126\tBurst Noise\tSCVA / SC-88Pro reference\tSFX\t9\t3\t125",
    "roland.scva.sc88pro-map.msb010.pc005\tSilentRhodes\tSCVA / SC-88Pro reference\tPiano\t10\t3\t4",
    "roland.scva.sc88pro-map.msb010.pc039\tTekno Bass\tSCVA / SC-88Pro reference\tBass\t10\t3\t38",
    "roland.scva.sc88pro-map.msb010.pc040\tX Wire Bass\tSCVA / SC-88Pro reference\tBass\t10\t3\t39",
    "roland.scva.sc88pro-map.msb010.pc049\tTremolo Orch\tSCVA / SC-88Pro reference\tEnsemble\t10\t3\t48",
    "roland.scva.sc88pro-map.msb010.pc050\tSt.Slow Str.\tSCVA / SC-88Pro reference\tEnsemble\t10\t3\t49",
    "roland.scva.sc88pro-map.msb010.pc053\tChurch Choir\tSCVA / SC-88Pro reference\tEnsemble\t10\t3\t52",
    "roland.scva.sc88pro-map.msb010.pc056\tDouble Hit\tSCVA / SC-88Pro reference\tEnsemble\t10\t3\t55",
    "roland.scva.sc88pro-map.msb010.pc062\tBrass sfz\tSCVA / SC-88Pro reference\tBrass\t10\t3\t61",
    "roland.scva.sc88pro-map.msb010.pc064\tReso Brass\tSCVA / SC-88Pro reference\tBrass\t10\t3\t63",
    "roland.scva.sc88pro-map.msb010.pc081\tKG Lead\tSCVA / SC-88Pro reference\tSynth Lead\t10\t3\t80",
    "roland.scva.sc88pro-map.msb010.pc085\tAcid Guitar2\tSCVA / SC-88Pro reference\tSynth Lead\t10\t3\t84",
    "roland.scva.sc88pro-map.msb010.pc091\tReso Stack\tSCVA / SC-88Pro reference\tSynth Pad\t10\t3\t90",
    "roland.scva.sc88pro-map.msb010.pc092\tAuhAuh\tSCVA / SC-88Pro reference\tSynth Pad\t10\t3\t91",
    "roland.scva.sc88pro-map.msb010.pc096\tCelestial Pd\tSCVA / SC-88Pro reference\tSynth Pad\t10\t3\t95",
    "roland.scva.sc88pro-map.msb010.pc099\tMusic Bell\tSCVA / SC-88Pro reference\tSynth SFX\t10\t3\t98",
    "roland.scva.sc88pro-map.msb010.pc102\tLFO RAVE\tSCVA / SC-88Pro reference\tSynth SFX\t10\t3\t101",
    "roland.scva.sc88pro-map.msb010.pc113\tGamelan Gong\tSCVA / SC-88Pro reference\tPercussive\t10\t3\t112",
    "roland.scva.sc88pro-map.msb010.pc119\tSine Perc.\tSCVA / SC-88Pro reference\tPercussive\t10\t3\t118",
    "roland.scva.sc88pro-map.msb010.pc121\tGuitar Slap\tSCVA / SC-88Pro reference\tSFX\t10\t3\t120",
    "roland.scva.sc88pro-map.msb010.pc125\tPhono Noise\tSCVA / SC-88Pro reference\tSFX\t10\t3\t124",
    "roland.scva.sc88pro-map.msb010.pc126\tCalculating\tSCVA / SC-88Pro reference\tSFX\t10\t3\t125",
    "roland.scva.sc88pro-map.msb011.pc039\tTB303 Bass 2\tSCVA / SC-88Pro reference\tBass\t11\t3\t38",
    "roland.scva.sc88pro-map.msb011.pc040\tWireStr Bss\tSCVA / SC-88Pro reference\tBass\t11\t3\t39",
    "roland.scva.sc88pro-map.msb011.pc049\tChoir Str.\tSCVA / SC-88Pro reference\tEnsemble\t11\t3\t48",
    "roland.scva.sc88pro-map.msb011.pc056\tPerc.Hit\tSCVA / SC-88Pro reference\tEnsemble\t11\t3\t55",
    "roland.scva.sc88pro-map.msb011.pc082\tD-50 Fat Saw\tSCVA / SC-88Pro reference\tSynth Lead\t11\t3\t81",
    "roland.scva.sc88pro-map.msb011.pc091\tTechno Stack\tSCVA / SC-88Pro reference\tSynth Pad\t11\t3\t90",
    "roland.scva.sc88pro-map.msb011.pc092\tVocorderman\tSCVA / SC-88Pro reference\tSynth Pad\t11\t3\t91",
    "roland.scva.sc88pro-map.msb011.pc096\tBag Sweep\tSCVA / SC-88Pro reference\tSynth Pad\t11\t3\t95",
    "roland.scva.sc88pro-map.msb011.pc099\tAnalog Bell\tSCVA / SC-88Pro reference\tSynth SFX\t11\t3\t98",
    "roland.scva.sc88pro-map.msb011.pc102\tLFO Horror\tSCVA / SC-88Pro reference\tSynth SFX\t11\t3\t101",
    "roland.scva.sc88pro-map.msb011.pc113\tSt.Gamelan\tSCVA / SC-88Pro reference\tPercussive\t11\t3\t112",
    "roland.scva.sc88pro-map.msb011.pc119\t606 Tom\tSCVA / SC-88Pro reference\tPercussive\t11\t3\t118",
    "roland.scva.sc88pro-map.msb011.pc121\tChord Stroke\tSCVA / SC-88Pro reference\tSFX\t11\t3\t120",
    "roland.scva.sc88pro-map.msb011.pc125\tMC-500 Beep\tSCVA / SC-88Pro reference\tSFX\t11\t3\t124",
    "roland.scva.sc88pro-map.msb011.pc126\tPerc. Bang\tSCVA / SC-88Pro reference\tSFX\t11\t3\t125",
    "roland.scva.sc88pro-map.msb012.pc039\tKicked TB303\tSCVA / SC-88Pro reference\tBass\t12\t3\t38",
    "roland.scva.sc88pro-map.msb012.pc040\tBlip Bass\tSCVA / SC-88Pro reference\tBass\t12\t3\t39",
    "roland.scva.sc88pro-map.msb012.pc049\tStrings+Horn\tSCVA / SC-88Pro reference\tEnsemble\t12\t3\t48",
    "roland.scva.sc88pro-map.msb012.pc056\tShock Wave\tSCVA / SC-88Pro reference\tEnsemble\t12\t3\t55",
    "roland.scva.sc88pro-map.msb012.pc102\tLFO Techno\tSCVA / SC-88Pro reference\tSynth SFX\t12\t3\t101",
    "roland.scva.sc88pro-map.msb012.pc113\tJang-Gu\tSCVA / SC-88Pro reference\tPercussive\t12\t3\t112",
    "roland.scva.sc88pro-map.msb012.pc119\t909 Tom\tSCVA / SC-88Pro reference\tPercussive\t12\t3\t118",
    "roland.scva.sc88pro-map.msb012.pc121\tBiwa Stroke\tSCVA / SC-88Pro reference\tSFX\t12\t3\t120",
    "roland.scva.sc88pro-map.msb013.pc039\tTB303 Saw Bs\tSCVA / SC-88Pro reference\tBass\t13\t3\t38",
    "roland.scva.sc88pro-map.msb013.pc040\tRubberBass 1\tSCVA / SC-88Pro reference\tBass\t13\t3\t39",
    "roland.scva.sc88pro-map.msb013.pc102\tAlternative\tSCVA / SC-88Pro reference\tSynth SFX\t13\t3\t101",
    "roland.scva.sc88pro-map.msb013.pc121\tBiwa Tremolo\tSCVA / SC-88Pro reference\tSFX\t13\t3\t120",
    "roland.scva.sc88pro-map.msb014.pc039\tRubber303 Bs\tSCVA / SC-88Pro reference\tBass\t14\t3\t38",
    "roland.scva.sc88pro-map.msb014.pc102\tUFO FX\tSCVA / SC-88Pro reference\tSynth SFX\t14\t3\t101",
    "roland.scva.sc88pro-map.msb015.pc039\tReso 303 Bs\tSCVA / SC-88Pro reference\tBass\t15\t3\t38",
    "roland.scva.sc88pro-map.msb015.pc102\tGargle Man\tSCVA / SC-88Pro reference\tSynth SFX\t15\t3\t101",
    "roland.scva.sc88pro-map.msb016.pc001\tEuropean Pf\tSCVA / SC-88Pro reference\tPiano\t16\t3\t0",
    "roland.scva.sc88pro-map.msb016.pc002\tDance Piano\tSCVA / SC-88Pro reference\tPiano\t16\t3\t1",
    "roland.scva.sc88pro-map.msb016.pc005\tFM+SA EP\tSCVA / SC-88Pro reference\tPiano\t16\t3\t4",
    "roland.scva.sc88pro-map.msb016.pc006\tSt.FM EP\tSCVA / SC-88Pro reference\tPiano\t16\t3\t5",
    "roland.scva.sc88pro-map.msb016.pc007\tHarpsi.w\tSCVA / SC-88Pro reference\tPiano\t16\t3\t6",
    "roland.scva.sc88pro-map.msb016.pc008\tReso Clav.\tSCVA / SC-88Pro reference\tPiano\t16\t3\t7",
    "roland.scva.sc88pro-map.msb016.pc013\tBarafon\tSCVA / SC-88Pro reference\tChromatic Percussion\t16\t3\t12",
    "roland.scva.sc88pro-map.msb016.pc016\tZither 1\tSCVA / SC-88Pro reference\tChromatic Percussion\t16\t3\t15",
    "roland.scva.sc88pro-map.msb016.pc017\t60's Organ 1\tSCVA / SC-88Pro reference\tOrgan\t16\t3\t16",
    "roland.scva.sc88pro-map.msb016.pc019\tRotary Org.S\tSCVA / SC-88Pro reference\tOrgan\t16\t3\t18",
    "roland.scva.sc88pro-map.msb016.pc020\tChurch Org.3\tSCVA / SC-88Pro reference\tOrgan\t16\t3\t19",
    "roland.scva.sc88pro-map.msb016.pc022\tCho. Accord\tSCVA / SC-88Pro reference\tOrgan\t16\t3\t21",
    "roland.scva.sc88pro-map.msb016.pc024\tBandoneon 3\tSCVA / SC-88Pro reference\tOrgan\t16\t3\t23",
    "roland.scva.sc88pro-map.msb016.pc025\tNylon Gt.o\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t24",
    "roland.scva.sc88pro-map.msb016.pc026\tMandolin\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t25",
    "roland.scva.sc88pro-map.msb016.pc028\tTC FrontPick\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t27",
    "roland.scva.sc88pro-map.msb016.pc029\tFunk Gt.2\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t28",
    "roland.scva.sc88pro-map.msb016.pc031\tPower Guitar\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t30",
    "roland.scva.sc88pro-map.msb016.pc032\tAc.Gt.Harmnx\tSCVA / SC-88Pro reference\tGuitar\t16\t3\t31",
    "roland.scva.sc88pro-map.msb016.pc033\tBass + OHH\tSCVA / SC-88Pro reference\tBass\t16\t3\t32",
    "roland.scva.sc88pro-map.msb016.pc034\tF.Bass/Harm.\tSCVA / SC-88Pro reference\tBass\t16\t3\t33",
    "roland.scva.sc88pro-map.msb016.pc035\tP.Bass/Harm.\tSCVA / SC-88Pro reference\tBass\t16\t3\t34",
    "roland.scva.sc88pro-map.msb016.pc039\tReso SH Bass\tSCVA / SC-88Pro reference\tBass\t16\t3\t38",
    "roland.scva.sc88pro-map.msb016.pc040\tRubberBass 2\tSCVA / SC-88Pro reference\tBass\t16\t3\t39",
    "roland.scva.sc88pro-map.msb016.pc046\tSolo Spic.\tSCVA / SC-88Pro reference\tStrings / Orchestra\t16\t3\t45",
    "roland.scva.sc88pro-map.msb016.pc047\tSynth Harp\tSCVA / SC-88Pro reference\tStrings / Orchestra\t16\t3\t46",
    "roland.scva.sc88pro-map.msb016.pc049\tSt. Strings\tSCVA / SC-88Pro reference\tEnsemble\t16\t3\t48",
    "roland.scva.sc88pro-map.msb016.pc051\tHigh Strings\tSCVA / SC-88Pro reference\tEnsemble\t16\t3\t50",
    "roland.scva.sc88pro-map.msb016.pc053\tChoir Hahs\tSCVA / SC-88Pro reference\tEnsemble\t16\t3\t52",
    "roland.scva.sc88pro-map.msb016.pc055\tVP330 Choir\tSCVA / SC-88Pro reference\tEnsemble\t16\t3\t54",
    "roland.scva.sc88pro-map.msb016.pc056\tLo Fi Rave\tSCVA / SC-88Pro reference\tEnsemble\t16\t3\t55",
    "roland.scva.sc88pro-map.msb016.pc057\t4th Trumpets\tSCVA / SC-88Pro reference\tBrass\t16\t3\t56",
    "roland.scva.sc88pro-map.msb016.pc061\tSynth Horn\tSCVA / SC-88Pro reference\tBrass\t16\t3\t60",
    "roland.scva.sc88pro-map.msb016.pc062\tBrass Fall\tSCVA / SC-88Pro reference\tBrass\t16\t3\t61",
    "roland.scva.sc88pro-map.msb016.pc063\tOct SynBrass\tSCVA / SC-88Pro reference\tBrass\t16\t3\t62",
    "roland.scva.sc88pro-map.msb016.pc064\tVelo Brass 1\tSCVA / SC-88Pro reference\tBrass\t16\t3\t63",
    "roland.scva.sc88pro-map.msb016.pc066\tAltoSax + Tp\tSCVA / SC-88Pro reference\tReed\t16\t3\t65",
    "roland.scva.sc88pro-map.msb016.pc069\tMulti Reed\tSCVA / SC-88Pro reference\tReed\t16\t3\t68",
    "roland.scva.sc88pro-map.msb016.pc072\tMulti Wind\tSCVA / SC-88Pro reference\tReed\t16\t3\t71",
    "roland.scva.sc88pro-map.msb016.pc073\tDi\tSCVA / SC-88Pro reference\tPipe\t16\t3\t72",
    "roland.scva.sc88pro-map.msb016.pc074\tTron Flute\tSCVA / SC-88Pro reference\tPipe\t16\t3\t73",
    "roland.scva.sc88pro-map.msb016.pc076\tZampona\tSCVA / SC-88Pro reference\tPipe\t16\t3\t75",
    "roland.scva.sc88pro-map.msb016.pc081\tP5 Square\tSCVA / SC-88Pro reference\tSynth Lead\t16\t3\t80",
    "roland.scva.sc88pro-map.msb016.pc082\tWaspy Synth\tSCVA / SC-88Pro reference\tSynth Lead\t16\t3\t81",
    "roland.scva.sc88pro-map.msb016.pc085\tP5 Sync Lead\tSCVA / SC-88Pro reference\tSynth Lead\t16\t3\t84",
    "roland.scva.sc88pro-map.msb016.pc099\tChoral Bells\tSCVA / SC-88Pro reference\tSynth SFX\t16\t3\t98",
    "roland.scva.sc88pro-map.msb016.pc102\tSweep FX\tSCVA / SC-88Pro reference\tSynth SFX\t16\t3\t101",
    "roland.scva.sc88pro-map.msb016.pc104\tNew Century\tSCVA / SC-88Pro reference\tSynth SFX\t16\t3\t103",
    "roland.scva.sc88pro-map.msb016.pc105\tTamboura\tSCVA / SC-88Pro reference\tEthnic\t16\t3\t104",
    "roland.scva.sc88pro-map.msb016.pc106\tGopichant\tSCVA / SC-88Pro reference\tEthnic\t16\t3\t105",
    "roland.scva.sc88pro-map.msb016.pc108\tKanoon\tSCVA / SC-88Pro reference\tEthnic\t16\t3\t107",
    "roland.scva.sc88pro-map.msb016.pc112\tHichiriki\tSCVA / SC-88Pro reference\tEthnic\t16\t3\t111",
    "roland.scva.sc88pro-map.msb016.pc113\tRAMA Cymbal\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t112",
    "roland.scva.sc88pro-map.msb016.pc114\tTambourine\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t113",
    "roland.scva.sc88pro-map.msb016.pc116\tAngklung\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t115",
    "roland.scva.sc88pro-map.msb016.pc117\tJungle BD\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t116",
    "roland.scva.sc88pro-map.msb016.pc118\tRash SD\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t117",
    "roland.scva.sc88pro-map.msb016.pc120\tRev.Kick 1\tSCVA / SC-88Pro reference\tPercussive\t16\t3\t119",
    "roland.scva.sc88pro-map.msb016.pc123\tPink Noise\tSCVA / SC-88Pro reference\tSFX\t16\t3\t122",
    "roland.scva.sc88pro-map.msb016.pc127\tVoice One\tSCVA / SC-88Pro reference\tSFX\t16\t3\t126",
    "roland.scva.sc88pro-map.msb017.pc005\tDist E.Piano\tSCVA / SC-88Pro reference\tPiano\t17\t3\t4",
    "roland.scva.sc88pro-map.msb017.pc013\tBarafon 2\tSCVA / SC-88Pro reference\tChromatic Percussion\t17\t3\t12",
    "roland.scva.sc88pro-map.msb017.pc016\tZither 2\tSCVA / SC-88Pro reference\tChromatic Percussion\t17\t3\t15",
    "roland.scva.sc88pro-map.msb017.pc017\t60's Organ 2\tSCVA / SC-88Pro reference\tOrgan\t17\t3\t16",
    "roland.scva.sc88pro-map.msb017.pc019\tRock Organ 1\tSCVA / SC-88Pro reference\tOrgan\t17\t3\t18",
    "roland.scva.sc88pro-map.msb017.pc026\tMandolin 2\tSCVA / SC-88Pro reference\tGuitar\t17\t3\t25",
    "roland.scva.sc88pro-map.msb017.pc028\tTC Rear Pick\tSCVA / SC-88Pro reference\tGuitar\t17\t3\t27",
    "roland.scva.sc88pro-map.msb017.pc031\tPower Gt.2\tSCVA / SC-88Pro reference\tGuitar\t17\t3\t30",
    "roland.scva.sc88pro-map.msb017.pc039\t303 Sqr Bs\tSCVA / SC-88Pro reference\tBass\t17\t3\t38",
    "roland.scva.sc88pro-map.msb017.pc040\tSH101 Bass 1\tSCVA / SC-88Pro reference\tBass\t17\t3\t39",
    "roland.scva.sc88pro-map.msb017.pc051\tHybrid Str.\tSCVA / SC-88Pro reference\tEnsemble\t17\t3\t50",
    "roland.scva.sc88pro-map.msb017.pc055\tVinyl Choir\tSCVA / SC-88Pro reference\tEnsemble\t17\t3\t54",
    "roland.scva.sc88pro-map.msb017.pc056\tTechno Hit\tSCVA / SC-88Pro reference\tEnsemble\t17\t3\t55",
    "roland.scva.sc88pro-map.msb017.pc062\tTrumpet Fall\tSCVA / SC-88Pro reference\tBrass\t17\t3\t61",
    "roland.scva.sc88pro-map.msb017.pc063\tHybrid Brass\tSCVA / SC-88Pro reference\tBrass\t17\t3\t62",
    "roland.scva.sc88pro-map.msb017.pc064\tTransbrass\tSCVA / SC-88Pro reference\tBrass\t17\t3\t63",
    "roland.scva.sc88pro-map.msb017.pc076\tZampona Atk\tSCVA / SC-88Pro reference\tPipe\t17\t3\t75",
    "roland.scva.sc88pro-map.msb017.pc081\tOB Square\tSCVA / SC-88Pro reference\tSynth Lead\t17\t3\t80",
    "roland.scva.sc88pro-map.msb017.pc082\tPM Lead\tSCVA / SC-88Pro reference\tSynth Lead\t17\t3\t81",
    "roland.scva.sc88pro-map.msb017.pc085\tFat Sync Lead\tSCVA / SC-88Pro reference\tSynth Lead\t17\t3\t84",
    "roland.scva.sc88pro-map.msb017.pc099\tAir Bells\tSCVA / SC-88Pro reference\tSynth SFX\t17\t3\t98",
    "roland.scva.sc88pro-map.msb017.pc104\t7th Atmos.\tSCVA / SC-88Pro reference\tSynth SFX\t17\t3\t103",
    "roland.scva.sc88pro-map.msb017.pc116\tAngkl Rhythm\tSCVA / SC-88Pro reference\tPercussive\t17\t3\t115",
    "roland.scva.sc88pro-map.msb017.pc117\tTechno BD\tSCVA / SC-88Pro reference\tPercussive\t17\t3\t116",
    "roland.scva.sc88pro-map.msb017.pc118\tHouse SD\tSCVA / SC-88Pro reference\tPercussive\t17\t3\t117",
    "roland.scva.sc88pro-map.msb017.pc120\tRev.ConBD\tSCVA / SC-88Pro reference\tPercussive\t17\t3\t119",
    "roland.scva.sc88pro-map.msb017.pc123\tWhite Noise\tSCVA / SC-88Pro reference\tSFX\t17\t3\t122",
    "roland.scva.sc88pro-map.msb017.pc127\tVoice Two\tSCVA / SC-88Pro reference\tSFX\t17\t3\t126",
    "roland.scva.sc88pro-map.msb018.pc017\t60's Organ 3\tSCVA / SC-88Pro reference\tOrgan\t18\t3\t16",
    "roland.scva.sc88pro-map.msb018.pc019\tRock Organ 2\tSCVA / SC-88Pro reference\tOrgan\t18\t3\t18",
    "roland.scva.sc88pro-map.msb018.pc026\tMandolinTrem\tSCVA / SC-88Pro reference\tGuitar\t18\t3\t25",
    "roland.scva.sc88pro-map.msb018.pc028\tTC Clean ff\tSCVA / SC-88Pro reference\tGuitar\t18\t3\t27",
    "roland.scva.sc88pro-map.msb018.pc031\t5th Dist.\tSCVA / SC-88Pro reference\tGuitar\t18\t3\t30",
    "roland.scva.sc88pro-map.msb018.pc039\tTB303 DistBs\tSCVA / SC-88Pro reference\tBass\t18\t3\t38",
    "roland.scva.sc88pro-map.msb018.pc040\tSH101 Bass 2\tSCVA / SC-88Pro reference\tBass\t18\t3\t39",
    "roland.scva.sc88pro-map.msb018.pc056\tDist.Hit\tSCVA / SC-88Pro reference\tEnsemble\t18\t3\t55",
    "roland.scva.sc88pro-map.msb018.pc081\tJP-8 Square\tSCVA / SC-88Pro reference\tSynth Lead\t18\t3\t80",
    "roland.scva.sc88pro-map.msb018.pc082\tCS Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t18\t3\t81",
    "roland.scva.sc88pro-map.msb018.pc085\tRock Lead\tSCVA / SC-88Pro reference\tSynth Lead\t18\t3\t84",
    "roland.scva.sc88pro-map.msb018.pc099\tBell Harp\tSCVA / SC-88Pro reference\tSynth SFX\t18\t3\t98",
    "roland.scva.sc88pro-map.msb018.pc104\tGalaxy Way\tSCVA / SC-88Pro reference\tSynth SFX\t18\t3\t103",
    "roland.scva.sc88pro-map.msb018.pc117\tBounce\tSCVA / SC-88Pro reference\tPercussive\t18\t3\t116",
    "roland.scva.sc88pro-map.msb018.pc118\tJungle SD\tSCVA / SC-88Pro reference\tPercussive\t18\t3\t117",
    "roland.scva.sc88pro-map.msb018.pc127\tVoice Three\tSCVA / SC-88Pro reference\tSFX\t18\t3\t126",
    "roland.scva.sc88pro-map.msb019.pc017\tFarf Organ\tSCVA / SC-88Pro reference\tOrgan\t19\t3\t16",
    "roland.scva.sc88pro-map.msb019.pc028\tTC Clean 2\tSCVA / SC-88Pro reference\tGuitar\t19\t3\t27",
    "roland.scva.sc88pro-map.msb019.pc040\tSmooth Bass\tSCVA / SC-88Pro reference\tBass\t19\t3\t39",
    "roland.scva.sc88pro-map.msb019.pc056\tBam Hit\tSCVA / SC-88Pro reference\tEnsemble\t19\t3\t55",
    "roland.scva.sc88pro-map.msb019.pc085\t5th DecaSync\tSCVA / SC-88Pro reference\tSynth Lead\t19\t3\t84",
    "roland.scva.sc88pro-map.msb019.pc099\tGamelimba\tSCVA / SC-88Pro reference\tSynth SFX\t19\t3\t98",
    "roland.scva.sc88pro-map.msb019.pc108\tKanoon+Choir\tSCVA / SC-88Pro reference\tEthnic\t19\t3\t107",
    "roland.scva.sc88pro-map.msb019.pc118\t909 SD\tSCVA / SC-88Pro reference\tPercussive\t19\t3\t117",
    "roland.scva.sc88pro-map.msb019.pc127\tVoice Tah\tSCVA / SC-88Pro reference\tSFX\t19\t3\t126",
    "roland.scva.sc88pro-map.msb020.pc040\tSH101 Bass 3\tSCVA / SC-88Pro reference\tBass\t20\t3\t39",
    "roland.scva.sc88pro-map.msb020.pc056\tBit Hit\tSCVA / SC-88Pro reference\tEnsemble\t20\t3\t55",
    "roland.scva.sc88pro-map.msb020.pc085\tDirty Sync\tSCVA / SC-88Pro reference\tSynth Lead\t20\t3\t84",
    "roland.scva.sc88pro-map.msb020.pc099\tJUNO Bell\tSCVA / SC-88Pro reference\tSynth SFX\t20\t3\t98",
    "roland.scva.sc88pro-map.msb020.pc127\tVoice Whey\tSCVA / SC-88Pro reference\tSFX\t20\t3\t126",
    "roland.scva.sc88pro-map.msb021.pc040\tSpike Bass\tSCVA / SC-88Pro reference\tBass\t21\t3\t39",
    "roland.scva.sc88pro-map.msb021.pc056\tBim Hit\tSCVA / SC-88Pro reference\tEnsemble\t21\t3\t55",
    "roland.scva.sc88pro-map.msb022.pc040\tHouse Bass\tSCVA / SC-88Pro reference\tBass\t22\t3\t39",
    "roland.scva.sc88pro-map.msb022.pc056\tTechnorg Hit\tSCVA / SC-88Pro reference\tEnsemble\t22\t3\t55",
    "roland.scva.sc88pro-map.msb023.pc040\tKG Bass\tSCVA / SC-88Pro reference\tBass\t23\t3\t39",
    "roland.scva.sc88pro-map.msb023.pc056\tRave Hit\tSCVA / SC-88Pro reference\tEnsemble\t23\t3\t55",
    "roland.scva.sc88pro-map.msb024.pc001\tPiano + Str.\tSCVA / SC-88Pro reference\tPiano\t24\t3\t0",
    "roland.scva.sc88pro-map.msb024.pc005\tWurly\tSCVA / SC-88Pro reference\tPiano\t24\t3\t4",
    "roland.scva.sc88pro-map.msb024.pc006\tHard FM EP\tSCVA / SC-88Pro reference\tPiano\t24\t3\t5",
    "roland.scva.sc88pro-map.msb024.pc007\tHarpsi.o\tSCVA / SC-88Pro reference\tPiano\t24\t3\t6",
    "roland.scva.sc88pro-map.msb024.pc008\tClav.o\tSCVA / SC-88Pro reference\tPiano\t24\t3\t7",
    "roland.scva.sc88pro-map.msb024.pc013\tLog drum\tSCVA / SC-88Pro reference\tChromatic Percussion\t24\t3\t12",
    "roland.scva.sc88pro-map.msb024.pc016\tDulcimer\tSCVA / SC-88Pro reference\tChromatic Percussion\t24\t3\t15",
    "roland.scva.sc88pro-map.msb024.pc017\tCheese Organ\tSCVA / SC-88Pro reference\tOrgan\t24\t3\t16",
    "roland.scva.sc88pro-map.msb024.pc019\tRotary Org.F\tSCVA / SC-88Pro reference\tOrgan\t24\t3\t18",
    "roland.scva.sc88pro-map.msb024.pc020\tOrgan Flute\tSCVA / SC-88Pro reference\tOrgan\t24\t3\t19",
    "roland.scva.sc88pro-map.msb024.pc022\tHard Accord\tSCVA / SC-88Pro reference\tOrgan\t24\t3\t21",
    "roland.scva.sc88pro-map.msb024.pc025\tVelo Harmnix\tSCVA / SC-88Pro reference\tGuitar\t24\t3\t24",
    "roland.scva.sc88pro-map.msb024.pc031\tRock Rhythm\tSCVA / SC-88Pro reference\tGuitar\t24\t3\t30",
    "roland.scva.sc88pro-map.msb024.pc032\tE.Bass Harm.\tSCVA / SC-88Pro reference\tGuitar\t24\t3\t31",
    "roland.scva.sc88pro-map.msb024.pc039\tArpeggio Bs\tSCVA / SC-88Pro reference\tBass\t24\t3\t38",
    "roland.scva.sc88pro-map.msb024.pc040\tSync Bass\tSCVA / SC-88Pro reference\tBass\t24\t3\t39",
    "roland.scva.sc88pro-map.msb024.pc049\tVelo Strings\tSCVA / SC-88Pro reference\tEnsemble\t24\t3\t48",
    "roland.scva.sc88pro-map.msb024.pc051\tTron Strings\tSCVA / SC-88Pro reference\tEnsemble\t24\t3\t50",
    "roland.scva.sc88pro-map.msb024.pc053\tChorus Lahs\tSCVA / SC-88Pro reference\tEnsemble\t24\t3\t52",
    "roland.scva.sc88pro-map.msb024.pc056\tStrings Hit\tSCVA / SC-88Pro reference\tEnsemble\t24\t3\t55",
    "roland.scva.sc88pro-map.msb024.pc057\tBright Tp.\tSCVA / SC-88Pro reference\tBrass\t24\t3\t56",
    "roland.scva.sc88pro-map.msb024.pc061\tF.Horn Rip\tSCVA / SC-88Pro reference\tBrass\t24\t3\t60",
    "roland.scva.sc88pro-map.msb024.pc062\tOctave Brass\tSCVA / SC-88Pro reference\tBrass\t24\t3\t61",
    "roland.scva.sc88pro-map.msb024.pc081\tPulse Lead\tSCVA / SC-88Pro reference\tSynth Lead\t24\t3\t80",
    "roland.scva.sc88pro-map.msb024.pc082\tMG Saw 1\tSCVA / SC-88Pro reference\tSynth Lead\t24\t3\t81",
    "roland.scva.sc88pro-map.msb024.pc085\tJUNO Sub Osc\tSCVA / SC-88Pro reference\tSynth Lead\t24\t3\t84",
    "roland.scva.sc88pro-map.msb024.pc106\tOud\tSCVA / SC-88Pro reference\tEthnic\t24\t3\t105",
    "roland.scva.sc88pro-map.msb024.pc108\tOct Harp\tSCVA / SC-88Pro reference\tEthnic\t24\t3\t107",
    "roland.scva.sc88pro-map.msb024.pc112\tMizmar\tSCVA / SC-88Pro reference\tEthnic\t24\t3\t111",
    "roland.scva.sc88pro-map.msb024.pc116\tFinger Snaps\tSCVA / SC-88Pro reference\tPercussive\t24\t3\t115",
    "roland.scva.sc88pro-map.msb024.pc120\tRev.Tom 1\tSCVA / SC-88Pro reference\tPercussive\t24\t3\t119",
    "roland.scva.sc88pro-map.msb025.pc005\tHard Rhodes\tSCVA / SC-88Pro reference\tPiano\t25\t3\t4",
    "roland.scva.sc88pro-map.msb025.pc017\tD-50 Organ\tSCVA / SC-88Pro reference\tOrgan\t25\t3\t16",
    "roland.scva.sc88pro-map.msb025.pc022\tSoft Accord\tSCVA / SC-88Pro reference\tOrgan\t25\t3\t21",
    "roland.scva.sc88pro-map.msb025.pc031\tRock Rhythm2\tSCVA / SC-88Pro reference\tGuitar\t25\t3\t30",
    "roland.scva.sc88pro-map.msb025.pc040\tMG 5th Bass\tSCVA / SC-88Pro reference\tBass\t25\t3\t39",
    "roland.scva.sc88pro-map.msb025.pc051\tNoiz Strings\tSCVA / SC-88Pro reference\tEnsemble\t25\t3\t50",
    "roland.scva.sc88pro-map.msb025.pc056\tStack Hit\tSCVA / SC-88Pro reference\tEnsemble\t25\t3\t55",
    "roland.scva.sc88pro-map.msb025.pc057\tWarm Tp.\tSCVA / SC-88Pro reference\tBrass\t25\t3\t56",
    "roland.scva.sc88pro-map.msb025.pc062\tBrass + Reed\tSCVA / SC-88Pro reference\tBrass\t25\t3\t61",
    "roland.scva.sc88pro-map.msb025.pc081\tJP8 PulseLd1\tSCVA / SC-88Pro reference\tSynth Lead\t25\t3\t80",
    "roland.scva.sc88pro-map.msb025.pc082\tMG Saw 2\tSCVA / SC-88Pro reference\tSynth Lead\t25\t3\t81",
    "roland.scva.sc88pro-map.msb025.pc120\tRev.Tom 2\tSCVA / SC-88Pro reference\tPercussive\t25\t3\t119",
    "roland.scva.sc88pro-map.msb026.pc005\tMellowRhodes\tSCVA / SC-88Pro reference\tPiano\t26\t3\t4",
    "roland.scva.sc88pro-map.msb026.pc017\tJUNO Organ\tSCVA / SC-88Pro reference\tOrgan\t26\t3\t16",
    "roland.scva.sc88pro-map.msb026.pc040\tRND Bass\tSCVA / SC-88Pro reference\tBass\t26\t3\t39",
    "roland.scva.sc88pro-map.msb026.pc081\tJP8 PulseLd2\tSCVA / SC-88Pro reference\tSynth Lead\t26\t3\t80",
    "roland.scva.sc88pro-map.msb026.pc082\tOB Saw 1\tSCVA / SC-88Pro reference\tSynth Lead\t26\t3\t81",
    "roland.scva.sc88pro-map.msb027.pc017\tHybrid Organ\tSCVA / SC-88Pro reference\tOrgan\t27\t3\t16",
    "roland.scva.sc88pro-map.msb027.pc040\tWowMG Bass\tSCVA / SC-88Pro reference\tBass\t27\t3\t39",
    "roland.scva.sc88pro-map.msb027.pc081\tMG Reso. Pls\tSCVA / SC-88Pro reference\tSynth Lead\t27\t3\t80",
    "roland.scva.sc88pro-map.msb027.pc082\tOB Saw 2\tSCVA / SC-88Pro reference\tSynth Lead\t27\t3\t81",
    "roland.scva.sc88pro-map.msb028.pc017\tVS Organ\tSCVA / SC-88Pro reference\tOrgan\t28\t3\t16",
    "roland.scva.sc88pro-map.msb028.pc040\tBubble Bass\tSCVA / SC-88Pro reference\tBass\t28\t3\t39",
    "roland.scva.sc88pro-map.msb028.pc082\tD-50 Saw\tSCVA / SC-88Pro reference\tSynth Lead\t28\t3\t81",
    "roland.scva.sc88pro-map.msb028.pc106\tOud+Strings\tSCVA / SC-88Pro reference\tEthnic\t28\t3\t105",
    "roland.scva.sc88pro-map.msb029.pc017\tDigi Church\tSCVA / SC-88Pro reference\tOrgan\t29\t3\t16",
    "roland.scva.sc88pro-map.msb029.pc082\tSH-101 Saw\tSCVA / SC-88Pro reference\tSynth Lead\t29\t3\t81",
    "roland.scva.sc88pro-map.msb030.pc082\tCS Saw\tSCVA / SC-88Pro reference\tSynth Lead\t30\t3\t81",
    "roland.scva.sc88pro-map.msb031.pc082\tMG Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t31\t3\t81",
    "roland.scva.sc88pro-map.msb032.pc007\tSynth Harpsi\tSCVA / SC-88Pro reference\tPiano\t32\t3\t6",
    "roland.scva.sc88pro-map.msb032.pc008\tAnalog Clav.\tSCVA / SC-88Pro reference\tPiano\t32\t3\t7",
    "roland.scva.sc88pro-map.msb032.pc017\t70's E.Organ\tSCVA / SC-88Pro reference\tOrgan\t32\t3\t16",
    "roland.scva.sc88pro-map.msb032.pc018\tPerc.Organ\tSCVA / SC-88Pro reference\tOrgan\t32\t3\t17",
    "roland.scva.sc88pro-map.msb032.pc020\tTrem.Flute\tSCVA / SC-88Pro reference\tOrgan\t32\t3\t19",
    "roland.scva.sc88pro-map.msb032.pc025\tNylon Gt 2\tSCVA / SC-88Pro reference\tGuitar\t32\t3\t24",
    "roland.scva.sc88pro-map.msb032.pc026\tSteel Gt.2\tSCVA / SC-88Pro reference\tGuitar\t32\t3\t25",
    "roland.scva.sc88pro-map.msb032.pc049\tOct Strings1\tSCVA / SC-88Pro reference\tEnsemble\t32\t3\t48",
    "roland.scva.sc88pro-map.msb032.pc053\tChorus Aahs\tSCVA / SC-88Pro reference\tEnsemble\t32\t3\t52",
    "roland.scva.sc88pro-map.msb032.pc057\tSyn. Trumpet\tSCVA / SC-88Pro reference\tBrass\t32\t3\t56",
    "roland.scva.sc88pro-map.msb032.pc082\tOB Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t32\t3\t81",
    "roland.scva.sc88pro-map.msb032.pc106\tPi Pa\tSCVA / SC-88Pro reference\tEthnic\t32\t3\t105",
    "roland.scva.sc88pro-map.msb032.pc112\tSuona 1\tSCVA / SC-88Pro reference\tEthnic\t32\t3\t111",
    "roland.scva.sc88pro-map.msb032.pc116\t909 HandClap\tSCVA / SC-88Pro reference\tPercussive\t32\t3\t115",
    "roland.scva.sc88pro-map.msb033.pc008\tJP8 Clav. 1\tSCVA / SC-88Pro reference\tPiano\t33\t3\t7",
    "roland.scva.sc88pro-map.msb033.pc017\tEven Bar\tSCVA / SC-88Pro reference\tOrgan\t33\t3\t16",
    "roland.scva.sc88pro-map.msb033.pc020\tTheater Org.\tSCVA / SC-88Pro reference\tOrgan\t33\t3\t19",
    "roland.scva.sc88pro-map.msb033.pc049\tOct Strings2\tSCVA / SC-88Pro reference\tEnsemble\t33\t3\t48",
    "roland.scva.sc88pro-map.msb033.pc053\tMale Aah+Str\tSCVA / SC-88Pro reference\tEnsemble\t33\t3\t52",
    "roland.scva.sc88pro-map.msb033.pc082\tP5 Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t33\t3\t81",
    "roland.scva.sc88pro-map.msb033.pc112\tSuona 2\tSCVA / SC-88Pro reference\tEthnic\t33\t3\t111",
    "roland.scva.sc88pro-map.msb034.pc082\tMG unison\tSCVA / SC-88Pro reference\tSynth Lead\t34\t3\t81",
    "roland.scva.sc88pro-map.msb035.pc008\tJP8 Clav. 2\tSCVA / SC-88Pro reference\tPiano\t35\t3\t7",
    "roland.scva.sc88pro-map.msb035.pc082\tOct Saw Lead\tSCVA / SC-88Pro reference\tSynth Lead\t35\t3\t81",
    "roland.scva.sc88pro-map.msb040.pc017\tOrgan Bass\tSCVA / SC-88Pro reference\tOrgan\t40\t3\t16",
    "roland.scva.sc88pro-map.msb040.pc025\tLequint Gt.\tSCVA / SC-88Pro reference\tGuitar\t40\t3\t24",
    "roland.scva.sc88pro-map.msb040.pc082\tSequenceSaw1\tSCVA / SC-88Pro reference\tSynth Lead\t40\t3\t81",
    "roland.scva.sc88pro-map.msb041.pc082\tSequenceSaw2\tSCVA / SC-88Pro reference\tSynth Lead\t41\t3\t81",
    "roland.scva.sc88pro-map.msb042.pc082\tReso Saw\tSCVA / SC-88Pro reference\tSynth Lead\t42\t3\t81",
    "roland.scva.sc88pro-map.msb043.pc082\tCheese Saw 1\tSCVA / SC-88Pro reference\tSynth Lead\t43\t3\t81",
    "roland.scva.sc88pro-map.msb044.pc082\tCheese Saw 2\tSCVA / SC-88Pro reference\tSynth Lead\t44\t3\t81",
    "roland.scva.sc88pro-map.msb045.pc082\tRhythmic Saw\tSCVA / SC-88Pro reference\tSynth Lead\t45\t3\t81",
    "roland.scva.sc88pro-map.msb048.pc017\t5th Organ\tSCVA / SC-88Pro reference\tOrgan\t48\t3\t16",
    "roland.scva.sc8820-map.msb000.pc001\tPiano 1\tSCVA / SC-8820 reference\tPiano\t0\t4\t0",
    "roland.scva.sc8820-map.msb000.pc002\tPiano 2\tSCVA / SC-8820 reference\tPiano\t0\t4\t1",
    "roland.scva.sc8820-map.msb000.pc003\tPiano 3\tSCVA / SC-8820 reference\tPiano\t0\t4\t2",
    "roland.scva.sc8820-map.msb000.pc004\tHonky-tonk\tSCVA / SC-8820 reference\tPiano\t0\t4\t3",
    "roland.scva.sc8820-map.msb000.pc005\tE.Piano 1\tSCVA / SC-8820 reference\tPiano\t0\t4\t4",
    "roland.scva.sc8820-map.msb000.pc006\tE.Piano 2\tSCVA / SC-8820 reference\tPiano\t0\t4\t5",
    "roland.scva.sc8820-map.msb000.pc007\tHarpsichord\tSCVA / SC-8820 reference\tPiano\t0\t4\t6",
    "roland.scva.sc8820-map.msb000.pc008\tClav.\tSCVA / SC-8820 reference\tPiano\t0\t4\t7",
    "roland.scva.sc8820-map.msb000.pc009\tCelesta\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t8",
    "roland.scva.sc8820-map.msb000.pc010\tGlockenspiel\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t9",
    "roland.scva.sc8820-map.msb000.pc011\tMusic Box\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t10",
    "roland.scva.sc8820-map.msb000.pc012\tVibraphone\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t11",
    "roland.scva.sc8820-map.msb000.pc013\tMarimba\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t12",
    "roland.scva.sc8820-map.msb000.pc014\tXylophone\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t13",
    "roland.scva.sc8820-map.msb000.pc015\tTubular-bell\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t14",
    "roland.scva.sc8820-map.msb000.pc016\tSantur\tSCVA / SC-8820 reference\tChromatic Percussion\t0\t4\t15",
    "roland.scva.sc8820-map.msb000.pc017\tOrgan 1\tSCVA / SC-8820 reference\tOrgan\t0\t4\t16",
    "roland.scva.sc8820-map.msb000.pc018\tOrgan 2\tSCVA / SC-8820 reference\tOrgan\t0\t4\t17",
    "roland.scva.sc8820-map.msb000.pc019\tOrgan 3\tSCVA / SC-8820 reference\tOrgan\t0\t4\t18",
    "roland.scva.sc8820-map.msb000.pc020\tChurch Org.1\tSCVA / SC-8820 reference\tOrgan\t0\t4\t19",
    "roland.scva.sc8820-map.msb000.pc021\tReed Organ\tSCVA / SC-8820 reference\tOrgan\t0\t4\t20",
    "roland.scva.sc8820-map.msb000.pc022\tAccordion Fr\tSCVA / SC-8820 reference\tOrgan\t0\t4\t21",
    "roland.scva.sc8820-map.msb000.pc023\tHarmonica\tSCVA / SC-8820 reference\tOrgan\t0\t4\t22",
    "roland.scva.sc8820-map.msb000.pc024\tBandoneon\tSCVA / SC-8820 reference\tOrgan\t0\t4\t23",
    "roland.scva.sc8820-map.msb000.pc025\tNylon-str.Gt\tSCVA / SC-8820 reference\tGuitar\t0\t4\t24",
    "roland.scva.sc8820-map.msb000.pc026\tSteel-str.Gt\tSCVA / SC-8820 reference\tGuitar\t0\t4\t25",
    "roland.scva.sc8820-map.msb000.pc027\tJazz Gt.\tSCVA / SC-8820 reference\tGuitar\t0\t4\t26",
    "roland.scva.sc8820-map.msb000.pc028\tClean Gt.\tSCVA / SC-8820 reference\tGuitar\t0\t4\t27",
    "roland.scva.sc8820-map.msb000.pc029\tMuted Gt.\tSCVA / SC-8820 reference\tGuitar\t0\t4\t28",
    "roland.scva.sc8820-map.msb000.pc030\tOverdrive Gt\tSCVA / SC-8820 reference\tGuitar\t0\t4\t29",
    "roland.scva.sc8820-map.msb000.pc031\tDistortionGt\tSCVA / SC-8820 reference\tGuitar\t0\t4\t30",
    "roland.scva.sc8820-map.msb000.pc032\tGt.Harmonics\tSCVA / SC-8820 reference\tGuitar\t0\t4\t31",
    "roland.scva.sc8820-map.msb000.pc033\tAcoustic Bs.\tSCVA / SC-8820 reference\tBass\t0\t4\t32",
    "roland.scva.sc8820-map.msb000.pc034\tFingered Bs.\tSCVA / SC-8820 reference\tBass\t0\t4\t33",
    "roland.scva.sc8820-map.msb000.pc035\tPicked Bass\tSCVA / SC-8820 reference\tBass\t0\t4\t34",
    "roland.scva.sc8820-map.msb000.pc036\tFretless Bs.\tSCVA / SC-8820 reference\tBass\t0\t4\t35",
    "roland.scva.sc8820-map.msb000.pc037\tSlap Bass 1\tSCVA / SC-8820 reference\tBass\t0\t4\t36",
    "roland.scva.sc8820-map.msb000.pc038\tSlap Bass 2\tSCVA / SC-8820 reference\tBass\t0\t4\t37",
    "roland.scva.sc8820-map.msb000.pc039\tSynth Bass 1\tSCVA / SC-8820 reference\tBass\t0\t4\t38",
    "roland.scva.sc8820-map.msb000.pc040\tSynth Bass 2\tSCVA / SC-8820 reference\tBass\t0\t4\t39",
    "roland.scva.sc8820-map.msb000.pc041\tViolin    :\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t40",
    "roland.scva.sc8820-map.msb000.pc042\tViola     :\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t41",
    "roland.scva.sc8820-map.msb000.pc043\tCello     :\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t42",
    "roland.scva.sc8820-map.msb000.pc044\tContrabass\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t43",
    "roland.scva.sc8820-map.msb000.pc045\tTremolo Str\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t44",
    "roland.scva.sc8820-map.msb000.pc046\tPizzicatoStr\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t45",
    "roland.scva.sc8820-map.msb000.pc047\tHarp\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t46",
    "roland.scva.sc8820-map.msb000.pc048\tTimpani\tSCVA / SC-8820 reference\tStrings / Orchestra\t0\t4\t47",
    "roland.scva.sc8820-map.msb000.pc049\tStrings   :\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t48",
    "roland.scva.sc8820-map.msb000.pc050\tSlow Strings\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t49",
    "roland.scva.sc8820-map.msb000.pc051\tSyn.Strings1\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t50",
    "roland.scva.sc8820-map.msb000.pc052\tSyn.Strings2\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t51",
    "roland.scva.sc8820-map.msb000.pc053\tChoir Aahs\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t52",
    "roland.scva.sc8820-map.msb000.pc054\tVoice Oohs\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t53",
    "roland.scva.sc8820-map.msb000.pc055\tSynVox\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t54",
    "roland.scva.sc8820-map.msb000.pc056\tOrchestraHit\tSCVA / SC-8820 reference\tEnsemble\t0\t4\t55",
    "roland.scva.sc8820-map.msb000.pc057\tTrumpet\tSCVA / SC-8820 reference\tBrass\t0\t4\t56",
    "roland.scva.sc8820-map.msb000.pc058\tTrombone\tSCVA / SC-8820 reference\tBrass\t0\t4\t57",
    "roland.scva.sc8820-map.msb000.pc059\tTuba\tSCVA / SC-8820 reference\tBrass\t0\t4\t58",
    "roland.scva.sc8820-map.msb000.pc060\tMutedTrumpet\tSCVA / SC-8820 reference\tBrass\t0\t4\t59",
    "roland.scva.sc8820-map.msb000.pc061\tFrench Horns\tSCVA / SC-8820 reference\tBrass\t0\t4\t60",
    "roland.scva.sc8820-map.msb000.pc062\tBrass 1\tSCVA / SC-8820 reference\tBrass\t0\t4\t61",
    "roland.scva.sc8820-map.msb000.pc063\tSynth Brass1\tSCVA / SC-8820 reference\tBrass\t0\t4\t62",
    "roland.scva.sc8820-map.msb000.pc064\tSynth Brass2\tSCVA / SC-8820 reference\tBrass\t0\t4\t63",
    "roland.scva.sc8820-map.msb000.pc065\tSoprano Sax\tSCVA / SC-8820 reference\tReed\t0\t4\t64",
    "roland.scva.sc8820-map.msb000.pc066\tAlto Sax\tSCVA / SC-8820 reference\tReed\t0\t4\t65",
    "roland.scva.sc8820-map.msb000.pc067\tTenor Sax\tSCVA / SC-8820 reference\tReed\t0\t4\t66",
    "roland.scva.sc8820-map.msb000.pc068\tBaritone Sax\tSCVA / SC-8820 reference\tReed\t0\t4\t67",
    "roland.scva.sc8820-map.msb000.pc069\tOboe\tSCVA / SC-8820 reference\tReed\t0\t4\t68",
    "roland.scva.sc8820-map.msb000.pc070\tEnglish Horn\tSCVA / SC-8820 reference\tReed\t0\t4\t69",
    "roland.scva.sc8820-map.msb000.pc071\tBassoon\tSCVA / SC-8820 reference\tReed\t0\t4\t70",
    "roland.scva.sc8820-map.msb000.pc072\tClarinet\tSCVA / SC-8820 reference\tReed\t0\t4\t71",
    "roland.scva.sc8820-map.msb000.pc073\tPiccolo\tSCVA / SC-8820 reference\tPipe\t0\t4\t72",
    "roland.scva.sc8820-map.msb000.pc074\tFlute\tSCVA / SC-8820 reference\tPipe\t0\t4\t73",
    "roland.scva.sc8820-map.msb000.pc075\tRecorder\tSCVA / SC-8820 reference\tPipe\t0\t4\t74",
    "roland.scva.sc8820-map.msb000.pc076\tPan Flute\tSCVA / SC-8820 reference\tPipe\t0\t4\t75",
    "roland.scva.sc8820-map.msb000.pc077\tBottle Blow\tSCVA / SC-8820 reference\tPipe\t0\t4\t76",
    "roland.scva.sc8820-map.msb000.pc078\tShakuhachi\tSCVA / SC-8820 reference\tPipe\t0\t4\t77",
    "roland.scva.sc8820-map.msb000.pc079\tWhistle\tSCVA / SC-8820 reference\tPipe\t0\t4\t78",
    "roland.scva.sc8820-map.msb000.pc080\tOcarina\tSCVA / SC-8820 reference\tPipe\t0\t4\t79",
    "roland.scva.sc8820-map.msb000.pc081\tSquare Wave\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t80",
    "roland.scva.sc8820-map.msb000.pc082\tSaw Wave\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t81",
    "roland.scva.sc8820-map.msb000.pc083\tSyn.Calliope\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t82",
    "roland.scva.sc8820-map.msb000.pc084\tChiffer Lead\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t83",
    "roland.scva.sc8820-map.msb000.pc085\tCharang\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t84",
    "roland.scva.sc8820-map.msb000.pc086\tSolo Vox\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t85",
    "roland.scva.sc8820-map.msb000.pc087\t5th Saw Wave\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t86",
    "roland.scva.sc8820-map.msb000.pc088\tBass & Lead\tSCVA / SC-8820 reference\tSynth Lead\t0\t4\t87",
    "roland.scva.sc8820-map.msb000.pc089\tFantasia\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t88",
    "roland.scva.sc8820-map.msb000.pc090\tWarm Pad\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t89",
    "roland.scva.sc8820-map.msb000.pc091\tPolysynth\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t90",
    "roland.scva.sc8820-map.msb000.pc092\tSpace Voice\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t91",
    "roland.scva.sc8820-map.msb000.pc093\tBowed Glass\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t92",
    "roland.scva.sc8820-map.msb000.pc094\tMetal Pad\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t93",
    "roland.scva.sc8820-map.msb000.pc095\tHalo Pad\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t94",
    "roland.scva.sc8820-map.msb000.pc096\tSweep Pad\tSCVA / SC-8820 reference\tSynth Pad\t0\t4\t95",
    "roland.scva.sc8820-map.msb000.pc097\tIce Rain\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t96",
    "roland.scva.sc8820-map.msb000.pc098\tSoundtrack\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t97",
    "roland.scva.sc8820-map.msb000.pc099\tCrystal\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t98",
    "roland.scva.sc8820-map.msb000.pc100\tAtmosphere\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t99",
    "roland.scva.sc8820-map.msb000.pc101\tBrightness\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t100",
    "roland.scva.sc8820-map.msb000.pc102\tGoblin\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t101",
    "roland.scva.sc8820-map.msb000.pc103\tEcho Drops\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t102",
    "roland.scva.sc8820-map.msb000.pc104\tStar Theme\tSCVA / SC-8820 reference\tSynth SFX\t0\t4\t103",
    "roland.scva.sc8820-map.msb000.pc105\tSitar\tSCVA / SC-8820 reference\tEthnic\t0\t4\t104",
    "roland.scva.sc8820-map.msb000.pc106\tBanjo\tSCVA / SC-8820 reference\tEthnic\t0\t4\t105",
    "roland.scva.sc8820-map.msb000.pc107\tShamisen\tSCVA / SC-8820 reference\tEthnic\t0\t4\t106",
    "roland.scva.sc8820-map.msb000.pc108\tKoto\tSCVA / SC-8820 reference\tEthnic\t0\t4\t107",
    "roland.scva.sc8820-map.msb000.pc109\tKalimba\tSCVA / SC-8820 reference\tEthnic\t0\t4\t108",
    "roland.scva.sc8820-map.msb000.pc110\tBagpipe\tSCVA / SC-8820 reference\tEthnic\t0\t4\t109",
    "roland.scva.sc8820-map.msb000.pc111\tFiddle\tSCVA / SC-8820 reference\tEthnic\t0\t4\t110",
    "roland.scva.sc8820-map.msb000.pc112\tShanai\tSCVA / SC-8820 reference\tEthnic\t0\t4\t111",
    "roland.scva.sc8820-map.msb000.pc113\tTinkle Bell\tSCVA / SC-8820 reference\tPercussive\t0\t4\t112",
    "roland.scva.sc8820-map.msb000.pc114\tAgogo\tSCVA / SC-8820 reference\tPercussive\t0\t4\t113",
    "roland.scva.sc8820-map.msb000.pc115\tSteel Drums\tSCVA / SC-8820 reference\tPercussive\t0\t4\t114",
    "roland.scva.sc8820-map.msb000.pc116\tWoodblock\tSCVA / SC-8820 reference\tPercussive\t0\t4\t115",
    "roland.scva.sc8820-map.msb000.pc117\tTaiko\tSCVA / SC-8820 reference\tPercussive\t0\t4\t116",
    "roland.scva.sc8820-map.msb000.pc118\tMelo. Tom 1\tSCVA / SC-8820 reference\tPercussive\t0\t4\t117",
    "roland.scva.sc8820-map.msb000.pc119\tSynth Drum\tSCVA / SC-8820 reference\tPercussive\t0\t4\t118",
    "roland.scva.sc8820-map.msb000.pc120\tReverse Cym.\tSCVA / SC-8820 reference\tPercussive\t0\t4\t119",
    "roland.scva.sc8820-map.msb000.pc121\tGt.FretNoise\tSCVA / SC-8820 reference\tSFX\t0\t4\t120",
    "roland.scva.sc8820-map.msb000.pc122\tBreath Noise\tSCVA / SC-8820 reference\tSFX\t0\t4\t121",
    "roland.scva.sc8820-map.msb000.pc123\tSeashore\tSCVA / SC-8820 reference\tSFX\t0\t4\t122",
    "roland.scva.sc8820-map.msb000.pc124\tBird\tSCVA / SC-8820 reference\tSFX\t0\t4\t123",
    "roland.scva.sc8820-map.msb000.pc125\tTelephone 1\tSCVA / SC-8820 reference\tSFX\t0\t4\t124",
    "roland.scva.sc8820-map.msb000.pc126\tHelicopter\tSCVA / SC-8820 reference\tSFX\t0\t4\t125",
    "roland.scva.sc8820-map.msb000.pc127\tApplause\tSCVA / SC-8820 reference\tSFX\t0\t4\t126",
    "roland.scva.sc8820-map.msb000.pc128\tGun Shot\tSCVA / SC-8820 reference\tSFX\t0\t4\t127",
    "roland.scva.sc8820-map.msb001.pc001\tUprightPiano\tSCVA / SC-8820 reference\tPiano\t1\t4\t0",
    "roland.scva.sc8820-map.msb001.pc002\tPop Piano\tSCVA / SC-8820 reference\tPiano\t1\t4\t1",
    "roland.scva.sc8820-map.msb001.pc003\tEG+Rhodes 1\tSCVA / SC-8820 reference\tPiano\t1\t4\t2",
    "roland.scva.sc8820-map.msb001.pc006\tE.Piano 3\tSCVA / SC-8820 reference\tPiano\t1\t4\t5",
    "roland.scva.sc8820-map.msb001.pc007\tHarpsichord2\tSCVA / SC-8820 reference\tPiano\t1\t4\t6",
    "roland.scva.sc8820-map.msb001.pc008\tClav. 2\tSCVA / SC-8820 reference\tPiano\t1\t4\t7",
    "roland.scva.sc8820-map.msb001.pc009\tPop Celesta\tSCVA / SC-8820 reference\tChromatic Percussion\t1\t4\t8",
    "roland.scva.sc8820-map.msb001.pc011\tMusic Box 2\tSCVA / SC-8820 reference\tChromatic Percussion\t1\t4\t10",
    "roland.scva.sc8820-map.msb001.pc012\tPop Vibe.\tSCVA / SC-8820 reference\tChromatic Percussion\t1\t4\t11",
    "roland.scva.sc8820-map.msb001.pc016\tSantur 2\tSCVA / SC-8820 reference\tChromatic Percussion\t1\t4\t15",
    "roland.scva.sc8820-map.msb001.pc017\tOrgan 101\tSCVA / SC-8820 reference\tOrgan\t1\t4\t16",
    "roland.scva.sc8820-map.msb001.pc018\tJazz Organ\tSCVA / SC-8820 reference\tOrgan\t1\t4\t17",
    "roland.scva.sc8820-map.msb001.pc023\tHarmonica 2\tSCVA / SC-8820 reference\tOrgan\t1\t4\t22",
    "roland.scva.sc8820-map.msb001.pc027\tMellow Gt.\tSCVA / SC-8820 reference\tGuitar\t1\t4\t26",
    "roland.scva.sc8820-map.msb001.pc028\tClean Half\tSCVA / SC-8820 reference\tGuitar\t1\t4\t27",
    "roland.scva.sc8820-map.msb001.pc029\tMuted Dis.Gt\tSCVA / SC-8820 reference\tGuitar\t1\t4\t28",
    "roland.scva.sc8820-map.msb001.pc030\tOverdrive 2\tSCVA / SC-8820 reference\tGuitar\t1\t4\t29",
    "roland.scva.sc8820-map.msb001.pc031\tDist. Gt2 :\tSCVA / SC-8820 reference\tGuitar\t1\t4\t30",
    "roland.scva.sc8820-map.msb001.pc033\tRockabilly\tSCVA / SC-8820 reference\tBass\t1\t4\t32",
    "roland.scva.sc8820-map.msb001.pc034\tFingered Bs2\tSCVA / SC-8820 reference\tBass\t1\t4\t33",
    "roland.scva.sc8820-map.msb001.pc035\tPicked Bass2\tSCVA / SC-8820 reference\tBass\t1\t4\t34",
    "roland.scva.sc8820-map.msb001.pc036\tFretless Bs2\tSCVA / SC-8820 reference\tBass\t1\t4\t35",
    "roland.scva.sc8820-map.msb001.pc037\tSlap Pop\tSCVA / SC-8820 reference\tBass\t1\t4\t36",
    "roland.scva.sc8820-map.msb001.pc038\tSlap Bass 3\tSCVA / SC-8820 reference\tBass\t1\t4\t37",
    "roland.scva.sc8820-map.msb001.pc039\tSynthBass101\tSCVA / SC-8820 reference\tBass\t1\t4\t38",
    "roland.scva.sc8820-map.msb001.pc040\tSynthBass201\tSCVA / SC-8820 reference\tBass\t1\t4\t39",
    "roland.scva.sc8820-map.msb001.pc041\tViolin Atk:\tSCVA / SC-8820 reference\tStrings / Orchestra\t1\t4\t40",
    "roland.scva.sc8820-map.msb001.pc042\tViola Atk.:\tSCVA / SC-8820 reference\tStrings / Orchestra\t1\t4\t41",
    "roland.scva.sc8820-map.msb001.pc043\tCello Atk.:\tSCVA / SC-8820 reference\tStrings / Orchestra\t1\t4\t42",
    "roland.scva.sc8820-map.msb001.pc046\tVcs&Cbs Pizz\tSCVA / SC-8820 reference\tStrings / Orchestra\t1\t4\t45",
    "roland.scva.sc8820-map.msb001.pc047\tHarp&Strings\tSCVA / SC-8820 reference\tStrings / Orchestra\t1\t4\t46",
    "roland.scva.sc8820-map.msb001.pc049\tBright Str:\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t48",
    "roland.scva.sc8820-map.msb001.pc050\tSlowStrings2\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t49",
    "roland.scva.sc8820-map.msb001.pc051\tOB Strings\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t50",
    "roland.scva.sc8820-map.msb001.pc052\tSyn.Strings5\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t51",
    "roland.scva.sc8820-map.msb001.pc054\tChorus Oohs\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t53",
    "roland.scva.sc8820-map.msb001.pc055\tSynVox 2\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t54",
    "roland.scva.sc8820-map.msb001.pc056\tBass Hit\tSCVA / SC-8820 reference\tEnsemble\t1\t4\t55",
    "roland.scva.sc8820-map.msb001.pc057\tTrumpet 2\tSCVA / SC-8820 reference\tBrass\t1\t4\t56",
    "roland.scva.sc8820-map.msb001.pc058\tTrombone 2\tSCVA / SC-8820 reference\tBrass\t1\t4\t57",
    "roland.scva.sc8820-map.msb001.pc059\tTuba 2\tSCVA / SC-8820 reference\tBrass\t1\t4\t58",
    "roland.scva.sc8820-map.msb001.pc060\tCup Mute Tp\tSCVA / SC-8820 reference\tBrass\t1\t4\t59",
    "roland.scva.sc8820-map.msb001.pc061\tFr.Horn 2\tSCVA / SC-8820 reference\tBrass\t1\t4\t60",
    "roland.scva.sc8820-map.msb001.pc062\tBrass ff\tSCVA / SC-8820 reference\tBrass\t1\t4\t61",
    "roland.scva.sc8820-map.msb001.pc063\tJUNO Brass\tSCVA / SC-8820 reference\tBrass\t1\t4\t62",
    "roland.scva.sc8820-map.msb001.pc064\tSoft Brass\tSCVA / SC-8820 reference\tBrass\t1\t4\t63",
    "roland.scva.sc8820-map.msb001.pc067\tTenor Sax :\tSCVA / SC-8820 reference\tReed\t1\t4\t66",
    "roland.scva.sc8820-map.msb001.pc068\tBari. Sax :\tSCVA / SC-8820 reference\tReed\t1\t4\t67",
    "roland.scva.sc8820-map.msb001.pc073\tPiccolo   :\tSCVA / SC-8820 reference\tPipe\t1\t4\t72",
    "roland.scva.sc8820-map.msb001.pc074\tFlute 2   :\tSCVA / SC-8820 reference\tPipe\t1\t4\t73",
    "roland.scva.sc8820-map.msb001.pc078\tShakuhachi:\tSCVA / SC-8820 reference\tPipe\t1\t4\t77",
    "roland.scva.sc8820-map.msb001.pc079\tWhistle 2\tSCVA / SC-8820 reference\tPipe\t1\t4\t78",
    "roland.scva.sc8820-map.msb001.pc081\tMG Square\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t80",
    "roland.scva.sc8820-map.msb001.pc082\tOB2 Saw\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t81",
    "roland.scva.sc8820-map.msb001.pc083\tVent Synth\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t82",
    "roland.scva.sc8820-map.msb001.pc084\tTB Lead\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t83",
    "roland.scva.sc8820-map.msb001.pc085\tWire Lead\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t84",
    "roland.scva.sc8820-map.msb001.pc086\tSolo Vox 2\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t85",
    "roland.scva.sc8820-map.msb001.pc087\tBig Fives\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t86",
    "roland.scva.sc8820-map.msb001.pc088\tBig & Raw\tSCVA / SC-8820 reference\tSynth Lead\t1\t4\t87",
    "roland.scva.sc8820-map.msb001.pc089\tFantasia 2\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t88",
    "roland.scva.sc8820-map.msb001.pc090\tThick Matrix\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t89",
    "roland.scva.sc8820-map.msb001.pc091\t80's PolySyn\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t90",
    "roland.scva.sc8820-map.msb001.pc092\tHeaven II\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t91",
    "roland.scva.sc8820-map.msb001.pc093\tSoftBellPad\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t92",
    "roland.scva.sc8820-map.msb001.pc094\tTine Pad\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t93",
    "roland.scva.sc8820-map.msb001.pc095\tVox Pad\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t94",
    "roland.scva.sc8820-map.msb001.pc096\tPolar Pad\tSCVA / SC-8820 reference\tSynth Pad\t1\t4\t95",
    "roland.scva.sc8820-map.msb001.pc097\tHarmo Rain\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t96",
    "roland.scva.sc8820-map.msb001.pc098\tAncestral\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t97",
    "roland.scva.sc8820-map.msb001.pc099\tSyn Mallet\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t98",
    "roland.scva.sc8820-map.msb001.pc100\tWarm Atmos\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t99",
    "roland.scva.sc8820-map.msb001.pc101\tShining Star\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t100",
    "roland.scva.sc8820-map.msb001.pc102\tGoblinson\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t101",
    "roland.scva.sc8820-map.msb001.pc103\tEcho Bell\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t102",
    "roland.scva.sc8820-map.msb001.pc104\tStar Theme 2\tSCVA / SC-8820 reference\tSynth SFX\t1\t4\t103",
    "roland.scva.sc8820-map.msb001.pc105\tSitar 2\tSCVA / SC-8820 reference\tEthnic\t1\t4\t104",
    "roland.scva.sc8820-map.msb001.pc106\tMuted Banjo\tSCVA / SC-8820 reference\tEthnic\t1\t4\t105",
    "roland.scva.sc8820-map.msb001.pc107\tTsugaru\tSCVA / SC-8820 reference\tEthnic\t1\t4\t106",
    "roland.scva.sc8820-map.msb001.pc108\tGu Zheng\tSCVA / SC-8820 reference\tEthnic\t1\t4\t107",
    "roland.scva.sc8820-map.msb001.pc112\tShanai 2\tSCVA / SC-8820 reference\tEthnic\t1\t4\t111",
    "roland.scva.sc8820-map.msb001.pc115\tIsland Mlt\tSCVA / SC-8820 reference\tPercussive\t1\t4\t114",
    "roland.scva.sc8820-map.msb001.pc117\tSmall Taiko\tSCVA / SC-8820 reference\tPercussive\t1\t4\t116",
    "roland.scva.sc8820-map.msb001.pc118\tReal Tom\tSCVA / SC-8820 reference\tPercussive\t1\t4\t117",
    "roland.scva.sc8820-map.msb001.pc120\tReverse Cym2\tSCVA / SC-8820 reference\tPercussive\t1\t4\t119",
    "roland.scva.sc8820-map.msb001.pc121\tGt.Cut Noise\tSCVA / SC-8820 reference\tSFX\t1\t4\t120",
    "roland.scva.sc8820-map.msb001.pc122\tFl.Key Click\tSCVA / SC-8820 reference\tSFX\t1\t4\t121",
    "roland.scva.sc8820-map.msb001.pc123\tRain\tSCVA / SC-8820 reference\tSFX\t1\t4\t122",
    "roland.scva.sc8820-map.msb001.pc124\tDog\tSCVA / SC-8820 reference\tSFX\t1\t4\t123",
    "roland.scva.sc8820-map.msb001.pc125\tTelephone 2\tSCVA / SC-8820 reference\tSFX\t1\t4\t124",
    "roland.scva.sc8820-map.msb001.pc126\tCar-Engine\tSCVA / SC-8820 reference\tSFX\t1\t4\t125",
    "roland.scva.sc8820-map.msb001.pc127\tLaughing\tSCVA / SC-8820 reference\tSFX\t1\t4\t126",
    "roland.scva.sc8820-map.msb001.pc128\tMachine Gun\tSCVA / SC-8820 reference\tSFX\t1\t4\t127",
    "roland.scva.sc8820-map.msb002.pc001\tMild Piano\tSCVA / SC-8820 reference\tPiano\t2\t4\t0",
    "roland.scva.sc8820-map.msb002.pc002\tRock Piano\tSCVA / SC-8820 reference\tPiano\t2\t4\t1",
    "roland.scva.sc8820-map.msb002.pc003\tEG+Rhodes 2\tSCVA / SC-8820 reference\tPiano\t2\t4\t2",
    "roland.scva.sc8820-map.msb002.pc007\tHarpsichord3\tSCVA / SC-8820 reference\tPiano\t2\t4\t6",
    "roland.scva.sc8820-map.msb002.pc008\tAtk Clav.1\tSCVA / SC-8820 reference\tPiano\t2\t4\t7",
    "roland.scva.sc8820-map.msb002.pc016\tSantur 3\tSCVA / SC-8820 reference\tChromatic Percussion\t2\t4\t15",
    "roland.scva.sc8820-map.msb002.pc017\tFul Organ 1\tSCVA / SC-8820 reference\tOrgan\t2\t4\t16",
    "roland.scva.sc8820-map.msb002.pc018\tE.Organ 16+2\tSCVA / SC-8820 reference\tOrgan\t2\t4\t17",
    "roland.scva.sc8820-map.msb002.pc028\tOpen Hard 1\tSCVA / SC-8820 reference\tGuitar\t2\t4\t27",
    "roland.scva.sc8820-map.msb002.pc029\tTC Muted Gt.\tSCVA / SC-8820 reference\tGuitar\t2\t4\t28",
    "roland.scva.sc8820-map.msb002.pc030\tOverdrive 3\tSCVA / SC-8820 reference\tGuitar\t2\t4\t29",
    "roland.scva.sc8820-map.msb002.pc031\tDazed Guitar\tSCVA / SC-8820 reference\tGuitar\t2\t4\t30",
    "roland.scva.sc8820-map.msb002.pc034\tJazz Bass\tSCVA / SC-8820 reference\tBass\t2\t4\t33",
    "roland.scva.sc8820-map.msb002.pc035\tPicked Bass3\tSCVA / SC-8820 reference\tBass\t2\t4\t34",
    "roland.scva.sc8820-map.msb002.pc036\tFretless Bs3\tSCVA / SC-8820 reference\tBass\t2\t4\t35",
    "roland.scva.sc8820-map.msb002.pc039\tCS Bass\tSCVA / SC-8820 reference\tBass\t2\t4\t38",
    "roland.scva.sc8820-map.msb002.pc040\tModular Bass\tSCVA / SC-8820 reference\tBass\t2\t4\t39",
    "roland.scva.sc8820-map.msb002.pc045\tTrem Str.St.\tSCVA / SC-8820 reference\tStrings / Orchestra\t2\t4\t44",
    "roland.scva.sc8820-map.msb002.pc046\tChamber Pizz\tSCVA / SC-8820 reference\tStrings / Orchestra\t2\t4\t45",
    "roland.scva.sc8820-map.msb002.pc047\tHarp St.\tSCVA / SC-8820 reference\tStrings / Orchestra\t2\t4\t46",
    "roland.scva.sc8820-map.msb002.pc049\tChamberStr:\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t48",
    "roland.scva.sc8820-map.msb002.pc050\tSlowStrings3\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t49",
    "roland.scva.sc8820-map.msb002.pc051\tStackStrings\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t50",
    "roland.scva.sc8820-map.msb002.pc052\tJUNO Strings\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t51",
    "roland.scva.sc8820-map.msb002.pc054\tVoice Oohs 2\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t53",
    "roland.scva.sc8820-map.msb002.pc055\tSynVox 3\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t54",
    "roland.scva.sc8820-map.msb002.pc056\t6th Hit\tSCVA / SC-8820 reference\tEnsemble\t2\t4\t55",
    "roland.scva.sc8820-map.msb002.pc057\tTrumpet   :\tSCVA / SC-8820 reference\tBrass\t2\t4\t56",
    "roland.scva.sc8820-map.msb002.pc058\tTwin bones\tSCVA / SC-8820 reference\tBrass\t2\t4\t57",
    "roland.scva.sc8820-map.msb002.pc060\tMuteTrumpet2\tSCVA / SC-8820 reference\tBrass\t2\t4\t59",
    "roland.scva.sc8820-map.msb002.pc061\tHorn + Orche\tSCVA / SC-8820 reference\tBrass\t2\t4\t60",
    "roland.scva.sc8820-map.msb002.pc062\tBones Sect.\tSCVA / SC-8820 reference\tBrass\t2\t4\t61",
    "roland.scva.sc8820-map.msb002.pc063\tStack Brass\tSCVA / SC-8820 reference\tBrass\t2\t4\t62",
    "roland.scva.sc8820-map.msb002.pc064\tWarm Brass\tSCVA / SC-8820 reference\tBrass\t2\t4\t63",
    "roland.scva.sc8820-map.msb002.pc074\tFlute Exp.\tSCVA / SC-8820 reference\tPipe\t2\t4\t73",
    "roland.scva.sc8820-map.msb002.pc081\tHollow Mini\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t80",
    "roland.scva.sc8820-map.msb002.pc082\tPulse Saw\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t81",
    "roland.scva.sc8820-map.msb002.pc083\tPure PanLead\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t82",
    "roland.scva.sc8820-map.msb002.pc084\tHybrid Lead\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t83",
    "roland.scva.sc8820-map.msb002.pc085\tFB.Charang\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t84",
    "roland.scva.sc8820-map.msb002.pc087\t5th Lead\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t86",
    "roland.scva.sc8820-map.msb002.pc088\tFat & Perky\tSCVA / SC-8820 reference\tSynth Lead\t2\t4\t87",
    "roland.scva.sc8820-map.msb002.pc089\tNew Age Pad\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t88",
    "roland.scva.sc8820-map.msb002.pc090\tHorn Pad\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t89",
    "roland.scva.sc8820-map.msb002.pc091\tPolysynth 2\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t90",
    "roland.scva.sc8820-map.msb002.pc092\tSC Heaven\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t91",
    "roland.scva.sc8820-map.msb002.pc093\tJP8 Sqr Pad\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t92",
    "roland.scva.sc8820-map.msb002.pc094\tPanner Pad\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t93",
    "roland.scva.sc8820-map.msb002.pc095\tVox Sweep\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t94",
    "roland.scva.sc8820-map.msb002.pc096\tAmbient BPF\tSCVA / SC-8820 reference\tSynth Pad\t2\t4\t95",
    "roland.scva.sc8820-map.msb002.pc097\tAfrican wood\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t96",
    "roland.scva.sc8820-map.msb002.pc098\tPrologue\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t97",
    "roland.scva.sc8820-map.msb002.pc099\tSoft Crystal\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t98",
    "roland.scva.sc8820-map.msb002.pc100\tNylon Harp\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t99",
    "roland.scva.sc8820-map.msb002.pc101\tOB Stab\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t100",
    "roland.scva.sc8820-map.msb002.pc102\t50's Sci-Fi\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t101",
    "roland.scva.sc8820-map.msb002.pc103\tEcho Pan\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t102",
    "roland.scva.sc8820-map.msb002.pc104\tStar Mind\tSCVA / SC-8820 reference\tSynth SFX\t2\t4\t103",
    "roland.scva.sc8820-map.msb002.pc105\tDetune Sitar\tSCVA / SC-8820 reference\tEthnic\t2\t4\t104",
    "roland.scva.sc8820-map.msb002.pc118\tReal Tom 2\tSCVA / SC-8820 reference\tPercussive\t2\t4\t117",
    "roland.scva.sc8820-map.msb002.pc120\tReverse Cym3\tSCVA / SC-8820 reference\tPercussive\t2\t4\t119",
    "roland.scva.sc8820-map.msb002.pc121\tString Slap\tSCVA / SC-8820 reference\tSFX\t2\t4\t120",
    "roland.scva.sc8820-map.msb002.pc122\tBrth Nz Menu\tSCVA / SC-8820 reference\tSFX\t2\t4\t121",
    "roland.scva.sc8820-map.msb002.pc123\tThunder\tSCVA / SC-8820 reference\tSFX\t2\t4\t122",
    "roland.scva.sc8820-map.msb002.pc124\tHorse-Gallop\tSCVA / SC-8820 reference\tSFX\t2\t4\t123",
    "roland.scva.sc8820-map.msb002.pc125\tDoorCreaking\tSCVA / SC-8820 reference\tSFX\t2\t4\t124",
    "roland.scva.sc8820-map.msb002.pc126\tCar-Stop\tSCVA / SC-8820 reference\tSFX\t2\t4\t125",
    "roland.scva.sc8820-map.msb002.pc127\tScreaming\tSCVA / SC-8820 reference\tSFX\t2\t4\t126",
    "roland.scva.sc8820-map.msb002.pc128\tLasergun\tSCVA / SC-8820 reference\tSFX\t2\t4\t127",
    "roland.scva.sc8820-map.msb003.pc008\tAtk Clav.2\tSCVA / SC-8820 reference\tPiano\t3\t4\t7",
    "roland.scva.sc8820-map.msb003.pc017\tFul Organ 2\tSCVA / SC-8820 reference\tOrgan\t3\t4\t16",
    "roland.scva.sc8820-map.msb003.pc018\tJazz Organ 2\tSCVA / SC-8820 reference\tOrgan\t3\t4\t17",
    "roland.scva.sc8820-map.msb003.pc028\tOpen Hard 2\tSCVA / SC-8820 reference\tGuitar\t3\t4\t27",
    "roland.scva.sc8820-map.msb003.pc030\tMore Drive\tSCVA / SC-8820 reference\tGuitar\t3\t4\t29",
    "roland.scva.sc8820-map.msb003.pc031\tDistortion:\tSCVA / SC-8820 reference\tGuitar\t3\t4\t30",
    "roland.scva.sc8820-map.msb003.pc034\tJazz Bass 2\tSCVA / SC-8820 reference\tBass\t3\t4\t33",
    "roland.scva.sc8820-map.msb003.pc035\tPicked Bass4\tSCVA / SC-8820 reference\tBass\t3\t4\t34",
    "roland.scva.sc8820-map.msb003.pc036\tFretless Bs4\tSCVA / SC-8820 reference\tBass\t3\t4\t35",
    "roland.scva.sc8820-map.msb003.pc039\tJP-4 Bass\tSCVA / SC-8820 reference\tBass\t3\t4\t38",
    "roland.scva.sc8820-map.msb003.pc040\tSeq Bass\tSCVA / SC-8820 reference\tBass\t3\t4\t39",
    "roland.scva.sc8820-map.msb003.pc046\tSt.Pizzicato\tSCVA / SC-8820 reference\tStrings / Orchestra\t3\t4\t45",
    "roland.scva.sc8820-map.msb003.pc049\tCello sect.\tSCVA / SC-8820 reference\tEnsemble\t3\t4\t48",
    "roland.scva.sc8820-map.msb003.pc051\tJP Strings\tSCVA / SC-8820 reference\tEnsemble\t3\t4\t50",
    "roland.scva.sc8820-map.msb003.pc052\tFilteredOrch\tSCVA / SC-8820 reference\tEnsemble\t3\t4\t51",
    "roland.scva.sc8820-map.msb003.pc054\tChorus Oohs2\tSCVA / SC-8820 reference\tEnsemble\t3\t4\t53",
    "roland.scva.sc8820-map.msb003.pc056\tEuro Hit\tSCVA / SC-8820 reference\tEnsemble\t3\t4\t55",
    "roland.scva.sc8820-map.msb003.pc057\tDark Trumpet\tSCVA / SC-8820 reference\tBrass\t3\t4\t56",
    "roland.scva.sc8820-map.msb003.pc058\tBones & Tuba\tSCVA / SC-8820 reference\tBrass\t3\t4\t57",
    "roland.scva.sc8820-map.msb003.pc060\tMuteTrumpet3\tSCVA / SC-8820 reference\tBrass\t3\t4\t59",
    "roland.scva.sc8820-map.msb003.pc061\tWide FreHrns\tSCVA / SC-8820 reference\tBrass\t3\t4\t60",
    "roland.scva.sc8820-map.msb003.pc062\tSt. Brass ff\tSCVA / SC-8820 reference\tBrass\t3\t4\t61",
    "roland.scva.sc8820-map.msb003.pc063\tSH-5 Brass\tSCVA / SC-8820 reference\tBrass\t3\t4\t62",
    "roland.scva.sc8820-map.msb003.pc064\tSynth Brass3\tSCVA / SC-8820 reference\tBrass\t3\t4\t63",
    "roland.scva.sc8820-map.msb003.pc074\tFlt Travelso\tSCVA / SC-8820 reference\tPipe\t3\t4\t73",
    "roland.scva.sc8820-map.msb003.pc081\tMellow FM\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t80",
    "roland.scva.sc8820-map.msb003.pc082\tFeline GR\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t81",
    "roland.scva.sc8820-map.msb003.pc084\tUnison SqrLd\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t83",
    "roland.scva.sc8820-map.msb003.pc085\tFat GR Lead\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t84",
    "roland.scva.sc8820-map.msb003.pc087\t5th Ana.Clav\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t86",
    "roland.scva.sc8820-map.msb003.pc088\tJUNO Rave\tSCVA / SC-8820 reference\tSynth Lead\t3\t4\t87",
    "roland.scva.sc8820-map.msb003.pc089\tBell Heaven\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t88",
    "roland.scva.sc8820-map.msb003.pc090\tRotary Strng\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t89",
    "roland.scva.sc8820-map.msb003.pc091\tPoly King\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t90",
    "roland.scva.sc8820-map.msb003.pc092\tItopia\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t91",
    "roland.scva.sc8820-map.msb003.pc093\t7thBelPad\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t92",
    "roland.scva.sc8820-map.msb003.pc094\tSteel Pad\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t93",
    "roland.scva.sc8820-map.msb003.pc096\tSync Pad\tSCVA / SC-8820 reference\tSynth Pad\t3\t4\t95",
    "roland.scva.sc8820-map.msb003.pc097\tAnklung Pad\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t96",
    "roland.scva.sc8820-map.msb003.pc098\tPrologue 2\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t97",
    "roland.scva.sc8820-map.msb003.pc099\tRound Glock\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t98",
    "roland.scva.sc8820-map.msb003.pc100\tHarpvox\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t99",
    "roland.scva.sc8820-map.msb003.pc101\tBrass Star\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t100",
    "roland.scva.sc8820-map.msb003.pc102\tAbduction\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t101",
    "roland.scva.sc8820-map.msb003.pc103\tEcho Pan 2\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t102",
    "roland.scva.sc8820-map.msb003.pc104\tStar Dust\tSCVA / SC-8820 reference\tSynth SFX\t3\t4\t103",
    "roland.scva.sc8820-map.msb003.pc105\tSitar 3\tSCVA / SC-8820 reference\tEthnic\t3\t4\t104",
    "roland.scva.sc8820-map.msb003.pc118\tJazz Tom\tSCVA / SC-8820 reference\tPercussive\t3\t4\t117",
    "roland.scva.sc8820-map.msb003.pc120\tReverse Cym4\tSCVA / SC-8820 reference\tPercussive\t3\t4\t119",
    "roland.scva.sc8820-map.msb003.pc121\tGt.CutNoise2\tSCVA / SC-8820 reference\tSFX\t3\t4\t120",
    "roland.scva.sc8820-map.msb003.pc122\tFl.Breath 1\tSCVA / SC-8820 reference\tSFX\t3\t4\t121",
    "roland.scva.sc8820-map.msb003.pc123\tWind\tSCVA / SC-8820 reference\tSFX\t3\t4\t122",
    "roland.scva.sc8820-map.msb003.pc124\tBird 2\tSCVA / SC-8820 reference\tSFX\t3\t4\t123",
    "roland.scva.sc8820-map.msb003.pc125\tDoor\tSCVA / SC-8820 reference\tSFX\t3\t4\t124",
    "roland.scva.sc8820-map.msb003.pc126\tCar-Pass\tSCVA / SC-8820 reference\tSFX\t3\t4\t125",
    "roland.scva.sc8820-map.msb003.pc127\tPunch\tSCVA / SC-8820 reference\tSFX\t3\t4\t126",
    "roland.scva.sc8820-map.msb003.pc128\tExplosion\tSCVA / SC-8820 reference\tSFX\t3\t4\t127",
    "roland.scva.sc8820-map.msb004.pc017\tFul Organ 3\tSCVA / SC-8820 reference\tOrgan\t4\t4\t16",
    "roland.scva.sc8820-map.msb004.pc018\tJazz Organ 3\tSCVA / SC-8820 reference\tOrgan\t4\t4\t17",
    "roland.scva.sc8820-map.msb004.pc028\tJC Clean Gt.\tSCVA / SC-8820 reference\tGuitar\t4\t4\t27",
    "roland.scva.sc8820-map.msb004.pc030\tGuitar Pinch\tSCVA / SC-8820 reference\tGuitar\t4\t4\t29",
    "roland.scva.sc8820-map.msb004.pc031\tDist.Fast :\tSCVA / SC-8820 reference\tGuitar\t4\t4\t30",
    "roland.scva.sc8820-map.msb004.pc034\tRock Bass\tSCVA / SC-8820 reference\tBass\t4\t4\t33",
    "roland.scva.sc8820-map.msb004.pc035\tDouble Pick\tSCVA / SC-8820 reference\tBass\t4\t4\t34",
    "roland.scva.sc8820-map.msb004.pc036\tSyn Fretless\tSCVA / SC-8820 reference\tBass\t4\t4\t35",
    "roland.scva.sc8820-map.msb004.pc039\tJP-8 Bass\tSCVA / SC-8820 reference\tBass\t4\t4\t38",
    "roland.scva.sc8820-map.msb004.pc040\tMG Bass\tSCVA / SC-8820 reference\tBass\t4\t4\t39",
    "roland.scva.sc8820-map.msb004.pc049\tBright Str.2\tSCVA / SC-8820 reference\tEnsemble\t4\t4\t48",
    "roland.scva.sc8820-map.msb004.pc051\tChorus Str.\tSCVA / SC-8820 reference\tEnsemble\t4\t4\t50",
    "roland.scva.sc8820-map.msb004.pc052\tJP Saw Str.\tSCVA / SC-8820 reference\tEnsemble\t4\t4\t51",
    "roland.scva.sc8820-map.msb004.pc054\tOohsCodeMaj7\tSCVA / SC-8820 reference\tEnsemble\t4\t4\t53",
    "roland.scva.sc8820-map.msb004.pc057\tTrumpet & Nz\tSCVA / SC-8820 reference\tBrass\t4\t4\t56",
    "roland.scva.sc8820-map.msb004.pc058\tBright Tb\tSCVA / SC-8820 reference\tBrass\t4\t4\t57",
    "roland.scva.sc8820-map.msb004.pc062\tQuad Brass1\tSCVA / SC-8820 reference\tBrass\t4\t4\t61",
    "roland.scva.sc8820-map.msb004.pc063\tMKS Brass\tSCVA / SC-8820 reference\tBrass\t4\t4\t62",
    "roland.scva.sc8820-map.msb004.pc064\tSync Brass\tSCVA / SC-8820 reference\tBrass\t4\t4\t63",
    "roland.scva.sc8820-map.msb004.pc081\tCC Solo\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t80",
    "roland.scva.sc8820-map.msb004.pc082\tBig Lead\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t81",
    "roland.scva.sc8820-map.msb004.pc084\tFatSolo Lead\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t83",
    "roland.scva.sc8820-map.msb004.pc085\tWindy GR Ld\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t84",
    "roland.scva.sc8820-map.msb004.pc087\t5th Pulse\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t86",
    "roland.scva.sc8820-map.msb004.pc088\tJP8 BsLead 1\tSCVA / SC-8820 reference\tSynth Lead\t4\t4\t87",
    "roland.scva.sc8820-map.msb004.pc089\tFantasia 3\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t88",
    "roland.scva.sc8820-map.msb004.pc090\tOB Soft Pad\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t89",
    "roland.scva.sc8820-map.msb004.pc091\tSuper Poly\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t90",
    "roland.scva.sc8820-map.msb004.pc092\tWater Space\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t91",
    "roland.scva.sc8820-map.msb004.pc093\tSteel Glass\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t92",
    "roland.scva.sc8820-map.msb004.pc094\tSpecial Rave\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t93",
    "roland.scva.sc8820-map.msb004.pc096\tWarriors\tSCVA / SC-8820 reference\tSynth Pad\t4\t4\t95",
    "roland.scva.sc8820-map.msb004.pc097\tRattle Pad\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t96",
    "roland.scva.sc8820-map.msb004.pc098\tHols Strings\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t97",
    "roland.scva.sc8820-map.msb004.pc099\tLoud Glock\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t98",
    "roland.scva.sc8820-map.msb004.pc100\tHollowReleas\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t99",
    "roland.scva.sc8820-map.msb004.pc101\tChoir Stab\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t100",
    "roland.scva.sc8820-map.msb004.pc102\tAuhbient\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t101",
    "roland.scva.sc8820-map.msb004.pc103\tBig Panner\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t102",
    "roland.scva.sc8820-map.msb004.pc104\tRep.Trance\tSCVA / SC-8820 reference\tSynth SFX\t4\t4\t103",
    "roland.scva.sc8820-map.msb004.pc105\tSitar/Drone\tSCVA / SC-8820 reference\tEthnic\t4\t4\t104",
    "roland.scva.sc8820-map.msb004.pc118\tBrush Tom\tSCVA / SC-8820 reference\tPercussive\t4\t4\t117",
    "roland.scva.sc8820-map.msb004.pc121\tDist.CutNoiz\tSCVA / SC-8820 reference\tSFX\t4\t4\t120",
    "roland.scva.sc8820-map.msb004.pc122\tFl.Breath 2\tSCVA / SC-8820 reference\tSFX\t4\t4\t121",
    "roland.scva.sc8820-map.msb004.pc123\tStream\tSCVA / SC-8820 reference\tSFX\t4\t4\t122",
    "roland.scva.sc8820-map.msb004.pc124\tKitty\tSCVA / SC-8820 reference\tSFX\t4\t4\t123",
    "roland.scva.sc8820-map.msb004.pc125\tScratch\tSCVA / SC-8820 reference\tSFX\t4\t4\t124",
    "roland.scva.sc8820-map.msb004.pc126\tCar-Crash\tSCVA / SC-8820 reference\tSFX\t4\t4\t125",
    "roland.scva.sc8820-map.msb004.pc127\tHeart Beat\tSCVA / SC-8820 reference\tSFX\t4\t4\t126",
    "roland.scva.sc8820-map.msb004.pc128\tEruption\tSCVA / SC-8820 reference\tSFX\t4\t4\t127",
    "roland.scva.sc8820-map.msb005.pc017\tFul Organ 4\tSCVA / SC-8820 reference\tOrgan\t5\t4\t16",
    "roland.scva.sc8820-map.msb005.pc018\tJazz Organ 4\tSCVA / SC-8820 reference\tOrgan\t5\t4\t17",
    "roland.scva.sc8820-map.msb005.pc028\tAtk CleanGt.\tSCVA / SC-8820 reference\tGuitar\t5\t4\t27",
    "roland.scva.sc8820-map.msb005.pc030\tAttack Drive\tSCVA / SC-8820 reference\tGuitar\t5\t4\t29",
    "roland.scva.sc8820-map.msb005.pc031\tAttack Dist\tSCVA / SC-8820 reference\tGuitar\t5\t4\t30",
    "roland.scva.sc8820-map.msb005.pc034\tHeart Bass\tSCVA / SC-8820 reference\tBass\t5\t4\t33",
    "roland.scva.sc8820-map.msb005.pc036\tMr.Smooth\tSCVA / SC-8820 reference\tBass\t5\t4\t35",
    "roland.scva.sc8820-map.msb005.pc039\tP5 Bass\tSCVA / SC-8820 reference\tBass\t5\t4\t38",
    "roland.scva.sc8820-map.msb005.pc040\tMg Oct Bass1\tSCVA / SC-8820 reference\tBass\t5\t4\t39",
    "roland.scva.sc8820-map.msb005.pc049\tBright Str.3\tSCVA / SC-8820 reference\tEnsemble\t5\t4\t48",
    "roland.scva.sc8820-map.msb005.pc052\tHybrid Str.2\tSCVA / SC-8820 reference\tEnsemble\t5\t4\t51",
    "roland.scva.sc8820-map.msb005.pc054\tOohsCodeSus4\tSCVA / SC-8820 reference\tEnsemble\t5\t4\t53",
    "roland.scva.sc8820-map.msb005.pc062\tQuad Brass2\tSCVA / SC-8820 reference\tBrass\t5\t4\t61",
    "roland.scva.sc8820-map.msb005.pc063\tJump Brass\tSCVA / SC-8820 reference\tBrass\t5\t4\t62",
    "roland.scva.sc8820-map.msb005.pc064\tFat SynBrass\tSCVA / SC-8820 reference\tBrass\t5\t4\t63",
    "roland.scva.sc8820-map.msb005.pc081\tShmoog\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t80",
    "roland.scva.sc8820-map.msb005.pc082\tVelo Lead\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t81",
    "roland.scva.sc8820-map.msb005.pc084\tForcefulLead\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t83",
    "roland.scva.sc8820-map.msb005.pc085\tMellow GR Ld\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t84",
    "roland.scva.sc8820-map.msb005.pc087\tJP 5th Saw\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t86",
    "roland.scva.sc8820-map.msb005.pc088\tJP8 BsLead 2\tSCVA / SC-8820 reference\tSynth Lead\t5\t4\t87",
    "roland.scva.sc8820-map.msb005.pc089\tFantasia 4\tSCVA / SC-8820 reference\tSynth Pad\t5\t4\t88",
    "roland.scva.sc8820-map.msb005.pc090\tSine Pad\tSCVA / SC-8820 reference\tSynth Pad\t5\t4\t89",
    "roland.scva.sc8820-map.msb005.pc092\tCold Space\tSCVA / SC-8820 reference\tSynth Pad\t5\t4\t91",
    "roland.scva.sc8820-map.msb005.pc093\tBottle Stack\tSCVA / SC-8820 reference\tSynth Pad\t5\t4\t92",
    "roland.scva.sc8820-map.msb005.pc094\tMetal Pad 2\tSCVA / SC-8820 reference\tSynth Pad\t5\t4\t93",
    "roland.scva.sc8820-map.msb005.pc097\tSaw Impulse\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t96",
    "roland.scva.sc8820-map.msb005.pc098\tHistoryWave\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t97",
    "roland.scva.sc8820-map.msb005.pc099\tGlockenChime\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t98",
    "roland.scva.sc8820-map.msb005.pc100\tNylon+Rhodes\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t99",
    "roland.scva.sc8820-map.msb005.pc101\tD-50 Retour\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t100",
    "roland.scva.sc8820-map.msb005.pc102\tLFO Pad\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t101",
    "roland.scva.sc8820-map.msb005.pc103\tReso Panner\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t102",
    "roland.scva.sc8820-map.msb005.pc104\tEtherality\tSCVA / SC-8820 reference\tSynth SFX\t5\t4\t103",
    "roland.scva.sc8820-map.msb005.pc105\tSitar 4\tSCVA / SC-8820 reference\tEthnic\t5\t4\t104",
    "roland.scva.sc8820-map.msb005.pc121\tBass Slide\tSCVA / SC-8820 reference\tSFX\t5\t4\t120",
    "roland.scva.sc8820-map.msb005.pc122\tFl.Breath 3\tSCVA / SC-8820 reference\tSFX\t5\t4\t121",
    "roland.scva.sc8820-map.msb005.pc123\tBubble\tSCVA / SC-8820 reference\tSFX\t5\t4\t122",
    "roland.scva.sc8820-map.msb005.pc124\tGrowl\tSCVA / SC-8820 reference\tSFX\t5\t4\t123",
    "roland.scva.sc8820-map.msb005.pc125\tWind Chimes\tSCVA / SC-8820 reference\tSFX\t5\t4\t124",
    "roland.scva.sc8820-map.msb005.pc126\tSiren\tSCVA / SC-8820 reference\tSFX\t5\t4\t125",
    "roland.scva.sc8820-map.msb005.pc127\tFootsteps\tSCVA / SC-8820 reference\tSFX\t5\t4\t126",
    "roland.scva.sc8820-map.msb005.pc128\tBig Shot\tSCVA / SC-8820 reference\tSFX\t5\t4\t127",
    "roland.scva.sc8820-map.msb006.pc017\tFul Organ 5\tSCVA / SC-8820 reference\tOrgan\t6\t4\t16",
    "roland.scva.sc8820-map.msb006.pc018\tJazz Organ 5\tSCVA / SC-8820 reference\tOrgan\t6\t4\t17",
    "roland.scva.sc8820-map.msb006.pc034\tAttackFinger\tSCVA / SC-8820 reference\tBass\t6\t4\t33",
    "roland.scva.sc8820-map.msb006.pc039\tJPMG Bass\tSCVA / SC-8820 reference\tBass\t6\t4\t38",
    "roland.scva.sc8820-map.msb006.pc040\tMG Oct Bass2\tSCVA / SC-8820 reference\tBass\t6\t4\t39",
    "roland.scva.sc8820-map.msb006.pc049\tQuad Strings\tSCVA / SC-8820 reference\tEnsemble\t6\t4\t48",
    "roland.scva.sc8820-map.msb006.pc052\tDistStrings\tSCVA / SC-8820 reference\tEnsemble\t6\t4\t51",
    "roland.scva.sc8820-map.msb006.pc054\tJazz Scat\tSCVA / SC-8820 reference\tEnsemble\t6\t4\t53",
    "roland.scva.sc8820-map.msb006.pc064\tDeepSynBrass\tSCVA / SC-8820 reference\tBrass\t6\t4\t63",
    "roland.scva.sc8820-map.msb006.pc081\tLM Square\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t80",
    "roland.scva.sc8820-map.msb006.pc082\tGR-300\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t81",
    "roland.scva.sc8820-map.msb006.pc084\tOct.UnisonLd\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t83",
    "roland.scva.sc8820-map.msb006.pc085\tGR & Pulse\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t84",
    "roland.scva.sc8820-map.msb006.pc087\tJP8000 5thFB\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t86",
    "roland.scva.sc8820-map.msb006.pc088\tSH-5 Bs.Lead\tSCVA / SC-8820 reference\tSynth Lead\t6\t4\t87",
    "roland.scva.sc8820-map.msb006.pc089\tAfter D !\tSCVA / SC-8820 reference\tSynth Pad\t6\t4\t88",
    "roland.scva.sc8820-map.msb006.pc090\tOB Soft Pad2\tSCVA / SC-8820 reference\tSynth Pad\t6\t4\t89",
    "roland.scva.sc8820-map.msb006.pc092\tNoise Peaker\tSCVA / SC-8820 reference\tSynth Pad\t6\t4\t91",
    "roland.scva.sc8820-map.msb006.pc097\tStrange Str.\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t96",
    "roland.scva.sc8820-map.msb006.pc099\tClear Bells\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t98",
    "roland.scva.sc8820-map.msb006.pc100\tAmbient Pad\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t99",
    "roland.scva.sc8820-map.msb006.pc101\tSouthernWind\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t100",
    "roland.scva.sc8820-map.msb006.pc102\tRandom Str\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t101",
    "roland.scva.sc8820-map.msb006.pc103\tWater Piano\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t102",
    "roland.scva.sc8820-map.msb006.pc104\tMystic Pad\tSCVA / SC-8820 reference\tSynth SFX\t6\t4\t103",
    "roland.scva.sc8820-map.msb006.pc121\tPick Scrape\tSCVA / SC-8820 reference\tSFX\t6\t4\t120",
    "roland.scva.sc8820-map.msb006.pc122\tVox Breath 1\tSCVA / SC-8820 reference\tSFX\t6\t4\t121",
    "roland.scva.sc8820-map.msb006.pc123\tWind 2\tSCVA / SC-8820 reference\tSFX\t6\t4\t122",
    "roland.scva.sc8820-map.msb006.pc124\tGrowl 2\tSCVA / SC-8820 reference\tSFX\t6\t4\t123",
    "roland.scva.sc8820-map.msb006.pc126\tTrain\tSCVA / SC-8820 reference\tSFX\t6\t4\t125",
    "roland.scva.sc8820-map.msb006.pc127\tApplause 2\tSCVA / SC-8820 reference\tSFX\t6\t4\t126",
    "roland.scva.sc8820-map.msb006.pc128\tExplosion 2\tSCVA / SC-8820 reference\tSFX\t6\t4\t127",
    "roland.scva.sc8820-map.msb007.pc017\tFul Organ 6\tSCVA / SC-8820 reference\tOrgan\t7\t4\t16",
    "roland.scva.sc8820-map.msb007.pc018\tJazz Organ 6\tSCVA / SC-8820 reference\tOrgan\t7\t4\t17",
    "roland.scva.sc8820-map.msb007.pc034\tFinger Slap\tSCVA / SC-8820 reference\tBass\t7\t4\t33",
    "roland.scva.sc8820-map.msb007.pc040\tMG Blip Bs:\tSCVA / SC-8820 reference\tBass\t7\t4\t39",
    "roland.scva.sc8820-map.msb007.pc049\tMild Strings\tSCVA / SC-8820 reference\tEnsemble\t7\t4\t48",
    "roland.scva.sc8820-map.msb007.pc052\tJUNOFullStr.\tSCVA / SC-8820 reference\tEnsemble\t7\t4\t51",
    "roland.scva.sc8820-map.msb007.pc081\tJP8000 TWM\tSCVA / SC-8820 reference\tSynth Lead\t7\t4\t80",
    "roland.scva.sc8820-map.msb007.pc082\tLA Saw\tSCVA / SC-8820 reference\tSynth Lead\t7\t4\t81",
    "roland.scva.sc8820-map.msb007.pc084\tUnison SawLd\tSCVA / SC-8820 reference\tSynth Lead\t7\t4\t83",
    "roland.scva.sc8820-map.msb007.pc088\tDelayed Lead\tSCVA / SC-8820 reference\tSynth Lead\t7\t4\t87",
    "roland.scva.sc8820-map.msb007.pc089\t260HarmPad\tSCVA / SC-8820 reference\tSynth Pad\t7\t4\t88",
    "roland.scva.sc8820-map.msb007.pc092\tBamboo Hit\tSCVA / SC-8820 reference\tSynth Pad\t7\t4\t91",
    "roland.scva.sc8820-map.msb007.pc097\tFastFWD Pad\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t96",
    "roland.scva.sc8820-map.msb007.pc099\tChristmasBel\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t98",
    "roland.scva.sc8820-map.msb007.pc100\tInvisible\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t99",
    "roland.scva.sc8820-map.msb007.pc101\tSymbolicBell\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t100",
    "roland.scva.sc8820-map.msb007.pc102\tRandom Pad\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t101",
    "roland.scva.sc8820-map.msb007.pc103\tEcho SynBass\tSCVA / SC-8820 reference\tSynth SFX\t7\t4\t102",
    "roland.scva.sc8820-map.msb007.pc122\tVox Breath 2\tSCVA / SC-8820 reference\tSFX\t7\t4\t121",
    "roland.scva.sc8820-map.msb007.pc123\tCricket\tSCVA / SC-8820 reference\tSFX\t7\t4\t122",
    "roland.scva.sc8820-map.msb007.pc124\tFancy Animal\tSCVA / SC-8820 reference\tSFX\t7\t4\t123",
    "roland.scva.sc8820-map.msb007.pc125\tScratch 2\tSCVA / SC-8820 reference\tSFX\t7\t4\t124",
    "roland.scva.sc8820-map.msb007.pc126\tJetplane\tSCVA / SC-8820 reference\tSFX\t7\t4\t125",
    "roland.scva.sc8820-map.msb007.pc127\tSmall Club\tSCVA / SC-8820 reference\tSFX\t7\t4\t126",
    "roland.scva.sc8820-map.msb008.pc001\tUpright P w\tSCVA / SC-8820 reference\tPiano\t8\t4\t0",
    "roland.scva.sc8820-map.msb008.pc002\tPop Piano w\tSCVA / SC-8820 reference\tPiano\t8\t4\t1",
    "roland.scva.sc8820-map.msb008.pc003\tPiano 3w\tSCVA / SC-8820 reference\tPiano\t8\t4\t2",
    "roland.scva.sc8820-map.msb008.pc004\tHonky-tonk 2\tSCVA / SC-8820 reference\tPiano\t8\t4\t3",
    "roland.scva.sc8820-map.msb008.pc005\tSt.Soft EP\tSCVA / SC-8820 reference\tPiano\t8\t4\t4",
    "roland.scva.sc8820-map.msb008.pc006\tDetuned EP 2\tSCVA / SC-8820 reference\tPiano\t8\t4\t5",
    "roland.scva.sc8820-map.msb008.pc007\tCoupled Hps.\tSCVA / SC-8820 reference\tPiano\t8\t4\t6",
    "roland.scva.sc8820-map.msb008.pc008\tComp Clav.\tSCVA / SC-8820 reference\tPiano\t8\t4\t7",
    "roland.scva.sc8820-map.msb008.pc011\tSt.Music Box\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t10",
    "roland.scva.sc8820-map.msb008.pc012\tVibraphone w\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t11",
    "roland.scva.sc8820-map.msb008.pc013\tMarimba w\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t12",
    "roland.scva.sc8820-map.msb008.pc014\tXylophone w\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t13",
    "roland.scva.sc8820-map.msb008.pc015\tChurch Bell\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t14",
    "roland.scva.sc8820-map.msb008.pc016\tCimbalom\tSCVA / SC-8820 reference\tChromatic Percussion\t8\t4\t15",
    "roland.scva.sc8820-map.msb008.pc017\tTrem. Organ\tSCVA / SC-8820 reference\tOrgan\t8\t4\t16",
    "roland.scva.sc8820-map.msb008.pc018\tChorus Or.2\tSCVA / SC-8820 reference\tOrgan\t8\t4\t17",
    "roland.scva.sc8820-map.msb008.pc019\tRotary Org.\tSCVA / SC-8820 reference\tOrgan\t8\t4\t18",
    "roland.scva.sc8820-map.msb008.pc020\tChurch Org.2\tSCVA / SC-8820 reference\tOrgan\t8\t4\t19",
    "roland.scva.sc8820-map.msb008.pc021\tWind Organ\tSCVA / SC-8820 reference\tOrgan\t8\t4\t20",
    "roland.scva.sc8820-map.msb008.pc022\tAccordion It\tSCVA / SC-8820 reference\tOrgan\t8\t4\t21",
    "roland.scva.sc8820-map.msb008.pc023\tB.Harp Basic\tSCVA / SC-8820 reference\tOrgan\t8\t4\t22",
    "roland.scva.sc8820-map.msb008.pc024\tBandoneon 2\tSCVA / SC-8820 reference\tOrgan\t8\t4\t23",
    "roland.scva.sc8820-map.msb008.pc025\tUkulele\tSCVA / SC-8820 reference\tGuitar\t8\t4\t24",
    "roland.scva.sc8820-map.msb008.pc026\t12-str.Gt\tSCVA / SC-8820 reference\tGuitar\t8\t4\t25",
    "roland.scva.sc8820-map.msb008.pc027\tPedal Steel\tSCVA / SC-8820 reference\tGuitar\t8\t4\t26",
    "roland.scva.sc8820-map.msb008.pc028\tChorus Gt.\tSCVA / SC-8820 reference\tGuitar\t8\t4\t27",
    "roland.scva.sc8820-map.msb008.pc029\tFunk Pop\tSCVA / SC-8820 reference\tGuitar\t8\t4\t28",
    "roland.scva.sc8820-map.msb008.pc030\tLP OverDrvGt\tSCVA / SC-8820 reference\tGuitar\t8\t4\t29",
    "roland.scva.sc8820-map.msb008.pc031\tFeedback Gt.\tSCVA / SC-8820 reference\tGuitar\t8\t4\t30",
    "roland.scva.sc8820-map.msb008.pc032\tGt. Feedback\tSCVA / SC-8820 reference\tGuitar\t8\t4\t31",
    "roland.scva.sc8820-map.msb008.pc033\tWild A.Bass\tSCVA / SC-8820 reference\tBass\t8\t4\t32",
    "roland.scva.sc8820-map.msb008.pc034\tChorusJazzBs\tSCVA / SC-8820 reference\tBass\t8\t4\t33",
    "roland.scva.sc8820-map.msb008.pc035\tMuted PickBs\tSCVA / SC-8820 reference\tBass\t8\t4\t34",
    "roland.scva.sc8820-map.msb008.pc036\tWood+FlessBs\tSCVA / SC-8820 reference\tBass\t8\t4\t35",
    "roland.scva.sc8820-map.msb008.pc037\tReso Slap\tSCVA / SC-8820 reference\tBass\t8\t4\t36",
    "roland.scva.sc8820-map.msb008.pc038\tFM Slap\tSCVA / SC-8820 reference\tBass\t8\t4\t37",
    "roland.scva.sc8820-map.msb008.pc039\tAcid Bass\tSCVA / SC-8820 reference\tBass\t8\t4\t38",
    "roland.scva.sc8820-map.msb008.pc040\tBeef FM Bass\tSCVA / SC-8820 reference\tBass\t8\t4\t39",
    "roland.scva.sc8820-map.msb008.pc041\tSlow Violin\tSCVA / SC-8820 reference\tStrings / Orchestra\t8\t4\t40",
    "roland.scva.sc8820-map.msb008.pc045\tSlow Tremolo\tSCVA / SC-8820 reference\tStrings / Orchestra\t8\t4\t44",
    "roland.scva.sc8820-map.msb008.pc046\tSolo Pizz.\tSCVA / SC-8820 reference\tStrings / Orchestra\t8\t4\t45",
    "roland.scva.sc8820-map.msb008.pc047\tUillean Harp\tSCVA / SC-8820 reference\tStrings / Orchestra\t8\t4\t46",
    "roland.scva.sc8820-map.msb008.pc049\tOrchestra\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t48",
    "roland.scva.sc8820-map.msb008.pc050\tLegato Str.\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t49",
    "roland.scva.sc8820-map.msb008.pc051\tSyn.Strings3\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t50",
    "roland.scva.sc8820-map.msb008.pc052\tAir Strings\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t51",
    "roland.scva.sc8820-map.msb008.pc053\tSt.ChoirAahs\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t52",
    "roland.scva.sc8820-map.msb008.pc054\tVoice Dahs\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t53",
    "roland.scva.sc8820-map.msb008.pc055\tSyn.Voice\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t54",
    "roland.scva.sc8820-map.msb008.pc056\tImpact Hit\tSCVA / SC-8820 reference\tEnsemble\t8\t4\t55",
    "roland.scva.sc8820-map.msb008.pc057\tFlugel Horn\tSCVA / SC-8820 reference\tBrass\t8\t4\t56",
    "roland.scva.sc8820-map.msb008.pc058\tBs. Trombone\tSCVA / SC-8820 reference\tBrass\t8\t4\t57",
    "roland.scva.sc8820-map.msb008.pc059\tTuba + Horn\tSCVA / SC-8820 reference\tBrass\t8\t4\t58",
    "roland.scva.sc8820-map.msb008.pc060\tMuted Horns\tSCVA / SC-8820 reference\tBrass\t8\t4\t59",
    "roland.scva.sc8820-map.msb008.pc061\tF.Hrn Slow:\tSCVA / SC-8820 reference\tBrass\t8\t4\t60",
    "roland.scva.sc8820-map.msb008.pc062\tBrass 2\tSCVA / SC-8820 reference\tBrass\t8\t4\t61",
    "roland.scva.sc8820-map.msb008.pc063\tPro Brass\tSCVA / SC-8820 reference\tBrass\t8\t4\t62",
    "roland.scva.sc8820-map.msb008.pc064\tSynBrass sfz\tSCVA / SC-8820 reference\tBrass\t8\t4\t63",
    "roland.scva.sc8820-map.msb008.pc065\tSoprano Exp.\tSCVA / SC-8820 reference\tReed\t8\t4\t64",
    "roland.scva.sc8820-map.msb008.pc066\tAltoSax Exp.\tSCVA / SC-8820 reference\tReed\t8\t4\t65",
    "roland.scva.sc8820-map.msb008.pc067\tBreathyTn.:\tSCVA / SC-8820 reference\tReed\t8\t4\t66",
    "roland.scva.sc8820-map.msb008.pc068\tBari & Tenor\tSCVA / SC-8820 reference\tReed\t8\t4\t67",
    "roland.scva.sc8820-map.msb008.pc069\tOboe Exp.\tSCVA / SC-8820 reference\tReed\t8\t4\t68",
    "roland.scva.sc8820-map.msb008.pc072\tBs Clarinet\tSCVA / SC-8820 reference\tReed\t8\t4\t71",
    "roland.scva.sc8820-map.msb008.pc073\tNay\tSCVA / SC-8820 reference\tPipe\t8\t4\t72",
    "roland.scva.sc8820-map.msb008.pc074\tFlute + Vln\tSCVA / SC-8820 reference\tPipe\t8\t4\t73",
    "roland.scva.sc8820-map.msb008.pc076\tKawala\tSCVA / SC-8820 reference\tPipe\t8\t4\t75",
    "roland.scva.sc8820-map.msb008.pc081\t2600 Sine\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t80",
    "roland.scva.sc8820-map.msb008.pc082\tDoctor Solo\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t81",
    "roland.scva.sc8820-map.msb008.pc083\tLM Pure Lead\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t82",
    "roland.scva.sc8820-map.msb008.pc084\tMad Lead\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t83",
    "roland.scva.sc8820-map.msb008.pc085\tDist.Lead\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t84",
    "roland.scva.sc8820-map.msb008.pc086\tVox Lead\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t85",
    "roland.scva.sc8820-map.msb008.pc087\t4th Lead\tSCVA / SC-8820 reference\tSynth Lead\t8\t4\t86",
    "roland.scva.sc8820-map.msb008.pc090\tOctave Pad\tSCVA / SC-8820 reference\tSynth Pad\t8\t4\t89",
    "roland.scva.sc8820-map.msb008.pc091\tPower Stack\tSCVA / SC-8820 reference\tSynth Pad\t8\t4\t90",
    "roland.scva.sc8820-map.msb008.pc092\tCosmic Voice\tSCVA / SC-8820 reference\tSynth Pad\t8\t4\t91",
    "roland.scva.sc8820-map.msb008.pc095\tHorror Pad\tSCVA / SC-8820 reference\tSynth Pad\t8\t4\t94",
    "roland.scva.sc8820-map.msb008.pc096\tConverge\tSCVA / SC-8820 reference\tSynth Pad\t8\t4\t95",
    "roland.scva.sc8820-map.msb008.pc097\tClavi Pad\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t96",
    "roland.scva.sc8820-map.msb008.pc098\tRave\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t97",
    "roland.scva.sc8820-map.msb008.pc099\tVibra Bells\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t98",
    "roland.scva.sc8820-map.msb008.pc100\tPulsey Key\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t99",
    "roland.scva.sc8820-map.msb008.pc101\tOrg Bell\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t100",
    "roland.scva.sc8820-map.msb008.pc102\tLowBirds Pad\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t101",
    "roland.scva.sc8820-map.msb008.pc103\tPan Sequence\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t102",
    "roland.scva.sc8820-map.msb008.pc104\tDream Pad\tSCVA / SC-8820 reference\tSynth SFX\t8\t4\t103",
    "roland.scva.sc8820-map.msb008.pc105\tTambra\tSCVA / SC-8820 reference\tEthnic\t8\t4\t104",
    "roland.scva.sc8820-map.msb008.pc106\tRabab\tSCVA / SC-8820 reference\tEthnic\t8\t4\t105",
    "roland.scva.sc8820-map.msb008.pc107\tSyn Shamisen\tSCVA / SC-8820 reference\tEthnic\t8\t4\t106",
    "roland.scva.sc8820-map.msb008.pc108\tTaisho Koto\tSCVA / SC-8820 reference\tEthnic\t8\t4\t107",
    "roland.scva.sc8820-map.msb008.pc109\tSanza\tSCVA / SC-8820 reference\tEthnic\t8\t4\t108",
    "roland.scva.sc8820-map.msb008.pc110\tDidgeridoo\tSCVA / SC-8820 reference\tEthnic\t8\t4\t109",
    "roland.scva.sc8820-map.msb008.pc111\tEr Hu\tSCVA / SC-8820 reference\tEthnic\t8\t4\t110",
    "roland.scva.sc8820-map.msb008.pc112\tPungi\tSCVA / SC-8820 reference\tEthnic\t8\t4\t111",
    "roland.scva.sc8820-map.msb008.pc113\tBonang\tSCVA / SC-8820 reference\tPercussive\t8\t4\t112",
    "roland.scva.sc8820-map.msb008.pc114\tAtarigane\tSCVA / SC-8820 reference\tPercussive\t8\t4\t113",
    "roland.scva.sc8820-map.msb008.pc116\tCastanets\tSCVA / SC-8820 reference\tPercussive\t8\t4\t115",
    "roland.scva.sc8820-map.msb008.pc117\tConcert BD\tSCVA / SC-8820 reference\tPercussive\t8\t4\t116",
    "roland.scva.sc8820-map.msb008.pc118\tMelo. Tom 2\tSCVA / SC-8820 reference\tPercussive\t8\t4\t117",
    "roland.scva.sc8820-map.msb008.pc119\t808 Tom\tSCVA / SC-8820 reference\tPercussive\t8\t4\t118",
    "roland.scva.sc8820-map.msb008.pc120\tRev.Snare 1\tSCVA / SC-8820 reference\tPercussive\t8\t4\t119",
    "roland.scva.sc8820-map.msb008.pc121\tGt. FX Menu\tSCVA / SC-8820 reference\tSFX\t8\t4\t120",
    "roland.scva.sc8820-map.msb008.pc122\tTrombone Nz\tSCVA / SC-8820 reference\tSFX\t8\t4\t121",
    "roland.scva.sc8820-map.msb008.pc124\tSeal\tSCVA / SC-8820 reference\tSFX\t8\t4\t123",
    "roland.scva.sc8820-map.msb008.pc125\tScratchKey\tSCVA / SC-8820 reference\tSFX\t8\t4\t124",
    "roland.scva.sc8820-map.msb008.pc126\tStarship\tSCVA / SC-8820 reference\tSFX\t8\t4\t125",
    "roland.scva.sc8820-map.msb008.pc127\tApplauseWave\tSCVA / SC-8820 reference\tSFX\t8\t4\t126",
    "roland.scva.sc8820-map.msb009.pc001\tMild Piano w\tSCVA / SC-8820 reference\tPiano\t9\t4\t0",
    "roland.scva.sc8820-map.msb009.pc002\tRock Piano w\tSCVA / SC-8820 reference\tPiano\t9\t4\t1",
    "roland.scva.sc8820-map.msb009.pc005\tCho. E.Piano\tSCVA / SC-8820 reference\tPiano\t9\t4\t4",
    "roland.scva.sc8820-map.msb009.pc006\tDetuned EP 3\tSCVA / SC-8820 reference\tPiano\t9\t4\t5",
    "roland.scva.sc8820-map.msb009.pc012\tVibraphones\tSCVA / SC-8820 reference\tChromatic Percussion\t9\t4\t11",
    "roland.scva.sc8820-map.msb009.pc015\tCarillon\tSCVA / SC-8820 reference\tChromatic Percussion\t9\t4\t14",
    "roland.scva.sc8820-map.msb009.pc017\tOrgan o\tSCVA / SC-8820 reference\tOrgan\t9\t4\t16",
    "roland.scva.sc8820-map.msb009.pc018\tOctave Organ\tSCVA / SC-8820 reference\tOrgan\t9\t4\t17",
    "roland.scva.sc8820-map.msb009.pc022\tDist. Accord\tSCVA / SC-8820 reference\tOrgan\t9\t4\t21",
    "roland.scva.sc8820-map.msb009.pc023\tB.Harp Suppl\tSCVA / SC-8820 reference\tOrgan\t9\t4\t22",
    "roland.scva.sc8820-map.msb009.pc026\tNylon+Steel\tSCVA / SC-8820 reference\tGuitar\t9\t4\t25",
    "roland.scva.sc8820-map.msb009.pc028\tJC Chorus Gt\tSCVA / SC-8820 reference\tGuitar\t9\t4\t27",
    "roland.scva.sc8820-map.msb009.pc030\tLP OverDrv:\tSCVA / SC-8820 reference\tGuitar\t9\t4\t29",
    "roland.scva.sc8820-map.msb009.pc031\tFeedback Gt2\tSCVA / SC-8820 reference\tGuitar\t9\t4\t30",
    "roland.scva.sc8820-map.msb009.pc032\tGt.Feedback2\tSCVA / SC-8820 reference\tGuitar\t9\t4\t31",
    "roland.scva.sc8820-map.msb009.pc033\tAtk A.Bass\tSCVA / SC-8820 reference\tBass\t9\t4\t32",
    "roland.scva.sc8820-map.msb009.pc037\tUnison Slap\tSCVA / SC-8820 reference\tBass\t9\t4\t36",
    "roland.scva.sc8820-map.msb009.pc039\tTB303 Bass\tSCVA / SC-8820 reference\tBass\t9\t4\t38",
    "roland.scva.sc8820-map.msb009.pc040\tDly Bass\tSCVA / SC-8820 reference\tBass\t9\t4\t39",
    "roland.scva.sc8820-map.msb009.pc045\tSuspense Str\tSCVA / SC-8820 reference\tStrings / Orchestra\t9\t4\t44",
    "roland.scva.sc8820-map.msb009.pc049\tOrchestra 2\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t48",
    "roland.scva.sc8820-map.msb009.pc050\tWarm Strings\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t49",
    "roland.scva.sc8820-map.msb009.pc051\tSyn.Strings4\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t50",
    "roland.scva.sc8820-map.msb009.pc052\tAtk Syn Str.\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t51",
    "roland.scva.sc8820-map.msb009.pc053\tMelted Choir\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t52",
    "roland.scva.sc8820-map.msb009.pc054\tJzVoice Dat\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t53",
    "roland.scva.sc8820-map.msb009.pc055\tSilent Night\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t54",
    "roland.scva.sc8820-map.msb009.pc056\tPhilly Hit\tSCVA / SC-8820 reference\tEnsemble\t9\t4\t55",
    "roland.scva.sc8820-map.msb009.pc061\tDual Horns\tSCVA / SC-8820 reference\tBrass\t9\t4\t60",
    "roland.scva.sc8820-map.msb009.pc062\tBrass 3\tSCVA / SC-8820 reference\tBrass\t9\t4\t61",
    "roland.scva.sc8820-map.msb009.pc063\tP5 Brass\tSCVA / SC-8820 reference\tBrass\t9\t4\t62",
    "roland.scva.sc8820-map.msb009.pc064\tOB Brass\tSCVA / SC-8820 reference\tBrass\t9\t4\t63",
    "roland.scva.sc8820-map.msb009.pc066\tGrow Sax\tSCVA / SC-8820 reference\tReed\t9\t4\t65",
    "roland.scva.sc8820-map.msb009.pc067\tSt.Tenor Sax\tSCVA / SC-8820 reference\tReed\t9\t4\t66",
    "roland.scva.sc8820-map.msb009.pc073\tNay Tremolo\tSCVA / SC-8820 reference\tPipe\t9\t4\t72",
    "roland.scva.sc8820-map.msb009.pc074\tPipe & Reed\tSCVA / SC-8820 reference\tPipe\t9\t4\t73",
    "roland.scva.sc8820-map.msb009.pc081\tSine Lead\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t80",
    "roland.scva.sc8820-map.msb009.pc082\tFat Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t81",
    "roland.scva.sc8820-map.msb009.pc083\tLM Blow Lead\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t82",
    "roland.scva.sc8820-map.msb009.pc084\tCrowdingLead\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t83",
    "roland.scva.sc8820-map.msb009.pc085\tAcid Guitar1\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t84",
    "roland.scva.sc8820-map.msb009.pc086\tLFO Vox\tSCVA / SC-8820 reference\tSynth Lead\t9\t4\t85",
    "roland.scva.sc8820-map.msb009.pc090\tStack Pad\tSCVA / SC-8820 reference\tSynth Pad\t9\t4\t89",
    "roland.scva.sc8820-map.msb009.pc091\tOctave Stack\tSCVA / SC-8820 reference\tSynth Pad\t9\t4\t90",
    "roland.scva.sc8820-map.msb009.pc092\tAuh Vox\tSCVA / SC-8820 reference\tSynth Pad\t9\t4\t91",
    "roland.scva.sc8820-map.msb009.pc095\tSynVox Pad\tSCVA / SC-8820 reference\tSynth Pad\t9\t4\t94",
    "roland.scva.sc8820-map.msb009.pc096\tShwimmer\tSCVA / SC-8820 reference\tSynth Pad\t9\t4\t95",
    "roland.scva.sc8820-map.msb009.pc097\tEP Pad\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t96",
    "roland.scva.sc8820-map.msb009.pc099\tDigi Bells\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t98",
    "roland.scva.sc8820-map.msb009.pc100\tNoise Piano\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t99",
    "roland.scva.sc8820-map.msb009.pc102\tFalling Down\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t101",
    "roland.scva.sc8820-map.msb009.pc103\tAqua\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t102",
    "roland.scva.sc8820-map.msb009.pc104\tSilky Pad\tSCVA / SC-8820 reference\tSynth SFX\t9\t4\t103",
    "roland.scva.sc8820-map.msb009.pc106\tSan Xian\tSCVA / SC-8820 reference\tEthnic\t9\t4\t105",
    "roland.scva.sc8820-map.msb009.pc109\tBodhran\tSCVA / SC-8820 reference\tEthnic\t9\t4\t108",
    "roland.scva.sc8820-map.msb009.pc110\tUillean Pipe\tSCVA / SC-8820 reference\tEthnic\t9\t4\t109",
    "roland.scva.sc8820-map.msb009.pc111\tGao Hu\tSCVA / SC-8820 reference\tEthnic\t9\t4\t110",
    "roland.scva.sc8820-map.msb009.pc113\tGender\tSCVA / SC-8820 reference\tPercussive\t9\t4\t112",
    "roland.scva.sc8820-map.msb009.pc117\tConcertBD Mt\tSCVA / SC-8820 reference\tPercussive\t9\t4\t116",
    "roland.scva.sc8820-map.msb009.pc118\tRock Tom\tSCVA / SC-8820 reference\tPercussive\t9\t4\t117",
    "roland.scva.sc8820-map.msb009.pc119\tElec Perc\tSCVA / SC-8820 reference\tPercussive\t9\t4\t118",
    "roland.scva.sc8820-map.msb009.pc120\tRev.Snare 2\tSCVA / SC-8820 reference\tPercussive\t9\t4\t119",
    "roland.scva.sc8820-map.msb009.pc121\tBartok Pizz.\tSCVA / SC-8820 reference\tSFX\t9\t4\t120",
    "roland.scva.sc8820-map.msb009.pc122\tTrumpet Nz\tSCVA / SC-8820 reference\tSFX\t9\t4\t121",
    "roland.scva.sc8820-map.msb009.pc125\tTapeRewind\tSCVA / SC-8820 reference\tSFX\t9\t4\t124",
    "roland.scva.sc8820-map.msb009.pc126\tBurst Noise\tSCVA / SC-8820 reference\tSFX\t9\t4\t125",
    "roland.scva.sc8820-map.msb009.pc127\tBabyLaughing\tSCVA / SC-8820 reference\tSFX\t9\t4\t126",
    "roland.scva.sc8820-map.msb010.pc005\tSilentRhodes\tSCVA / SC-8820 reference\tPiano\t10\t4\t4",
    "roland.scva.sc8820-map.msb010.pc006\tEP Legend\tSCVA / SC-8820 reference\tPiano\t10\t4\t5",
    "roland.scva.sc8820-map.msb010.pc015\tChurch Bell2\tSCVA / SC-8820 reference\tChromatic Percussion\t10\t4\t14",
    "roland.scva.sc8820-map.msb010.pc017\tFul Organ 7\tSCVA / SC-8820 reference\tOrgan\t10\t4\t16",
    "roland.scva.sc8820-map.msb010.pc026\tAtk Steel Gt\tSCVA / SC-8820 reference\tGuitar\t10\t4\t25",
    "roland.scva.sc8820-map.msb010.pc030\tLP Half Drv\tSCVA / SC-8820 reference\tGuitar\t10\t4\t29",
    "roland.scva.sc8820-map.msb010.pc039\tTekno Bass\tSCVA / SC-8820 reference\tBass\t10\t4\t38",
    "roland.scva.sc8820-map.msb010.pc040\tX Wire Bass\tSCVA / SC-8820 reference\tBass\t10\t4\t39",
    "roland.scva.sc8820-map.msb010.pc045\tSuspenseStr2\tSCVA / SC-8820 reference\tStrings / Orchestra\t10\t4\t44",
    "roland.scva.sc8820-map.msb010.pc049\tTremolo Orch\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t48",
    "roland.scva.sc8820-map.msb010.pc050\tSt.Slow Str.\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t49",
    "roland.scva.sc8820-map.msb010.pc051\tSyn.Strings6\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t50",
    "roland.scva.sc8820-map.msb010.pc052\tStraightStr.\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t51",
    "roland.scva.sc8820-map.msb010.pc053\tChurch Choir\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t52",
    "roland.scva.sc8820-map.msb010.pc054\tJzVoice Bap\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t53",
    "roland.scva.sc8820-map.msb010.pc055\tSyn.Voice 2\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t54",
    "roland.scva.sc8820-map.msb010.pc056\tDouble Hit\tSCVA / SC-8820 reference\tEnsemble\t10\t4\t55",
    "roland.scva.sc8820-map.msb010.pc062\tBrass sfz\tSCVA / SC-8820 reference\tBrass\t10\t4\t61",
    "roland.scva.sc8820-map.msb010.pc063\tOrchSynBrass\tSCVA / SC-8820 reference\tBrass\t10\t4\t62",
    "roland.scva.sc8820-map.msb010.pc064\tReso Brass\tSCVA / SC-8820 reference\tBrass\t10\t4\t63",
    "roland.scva.sc8820-map.msb010.pc081\tKG Lead\tSCVA / SC-8820 reference\tSynth Lead\t10\t4\t80",
    "roland.scva.sc8820-map.msb010.pc082\tJP8000 Saw\tSCVA / SC-8820 reference\tSynth Lead\t10\t4\t81",
    "roland.scva.sc8820-map.msb010.pc084\tDouble Sqr.\tSCVA / SC-8820 reference\tSynth Lead\t10\t4\t83",
    "roland.scva.sc8820-map.msb010.pc085\tAcid Guitar2\tSCVA / SC-8820 reference\tSynth Lead\t10\t4\t84",
    "roland.scva.sc8820-map.msb010.pc086\tVox Lead 2\tSCVA / SC-8820 reference\tSynth Lead\t10\t4\t85",
    "roland.scva.sc8820-map.msb010.pc090\tHuman Pad\tSCVA / SC-8820 reference\tSynth Pad\t10\t4\t89",
    "roland.scva.sc8820-map.msb010.pc091\tReso Stack\tSCVA / SC-8820 reference\tSynth Pad\t10\t4\t90",
    "roland.scva.sc8820-map.msb010.pc092\tAuhAuh\tSCVA / SC-8820 reference\tSynth Pad\t10\t4\t91",
    "roland.scva.sc8820-map.msb010.pc095\tSynVox Pad 2\tSCVA / SC-8820 reference\tSynth Pad\t10\t4\t94",
    "roland.scva.sc8820-map.msb010.pc096\tCelestial Pd\tSCVA / SC-8820 reference\tSynth Pad\t10\t4\t95",
    "roland.scva.sc8820-map.msb010.pc097\tTambra Pad\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t96",
    "roland.scva.sc8820-map.msb010.pc099\tMusic Bell\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t98",
    "roland.scva.sc8820-map.msb010.pc100\tHeaven Atmos\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t99",
    "roland.scva.sc8820-map.msb010.pc102\tLFO RAVE\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t101",
    "roland.scva.sc8820-map.msb010.pc103\tPanning Lead\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t102",
    "roland.scva.sc8820-map.msb010.pc104\tDream Pad 2\tSCVA / SC-8820 reference\tSynth SFX\t10\t4\t103",
    "roland.scva.sc8820-map.msb010.pc109\tBodhran Mute\tSCVA / SC-8820 reference\tEthnic\t10\t4\t108",
    "roland.scva.sc8820-map.msb010.pc110\tUillnPipe Nm\tSCVA / SC-8820 reference\tEthnic\t10\t4\t109",
    "roland.scva.sc8820-map.msb010.pc113\tGamelan Gong\tSCVA / SC-8820 reference\tPercussive\t10\t4\t112",
    "roland.scva.sc8820-map.msb010.pc119\tSine Perc.\tSCVA / SC-8820 reference\tPercussive\t10\t4\t118",
    "roland.scva.sc8820-map.msb010.pc121\tGuitar Slap\tSCVA / SC-8820 reference\tSFX\t10\t4\t120",
    "roland.scva.sc8820-map.msb010.pc125\tPhono Noise\tSCVA / SC-8820 reference\tSFX\t10\t4\t124",
    "roland.scva.sc8820-map.msb010.pc126\tCalculating\tSCVA / SC-8820 reference\tSFX\t10\t4\t125",
    "roland.scva.sc8820-map.msb011.pc017\tFul Organ 8\tSCVA / SC-8820 reference\tOrgan\t11\t4\t16",
    "roland.scva.sc8820-map.msb011.pc030\tLP Half Drv2\tSCVA / SC-8820 reference\tGuitar\t11\t4\t29",
    "roland.scva.sc8820-map.msb011.pc039\tTB303 Bass 2\tSCVA / SC-8820 reference\tBass\t11\t4\t38",
    "roland.scva.sc8820-map.msb011.pc040\tWireStr Bass\tSCVA / SC-8820 reference\tBass\t11\t4\t39",
    "roland.scva.sc8820-map.msb011.pc049\tChoir Str.\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t48",
    "roland.scva.sc8820-map.msb011.pc050\tSt.Slow Str2\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t49",
    "roland.scva.sc8820-map.msb011.pc051\tSyn.Strings7\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t50",
    "roland.scva.sc8820-map.msb011.pc053\tBoys Choir 1\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t52",
    "roland.scva.sc8820-map.msb011.pc054\tJzVoice Dow\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t53",
    "roland.scva.sc8820-map.msb011.pc056\tPerc. Hit\tSCVA / SC-8820 reference\tEnsemble\t11\t4\t55",
    "roland.scva.sc8820-map.msb011.pc064\tDistSqrBrass\tSCVA / SC-8820 reference\tBrass\t11\t4\t63",
    "roland.scva.sc8820-map.msb011.pc081\tTwin Sine\tSCVA / SC-8820 reference\tSynth Lead\t11\t4\t80",
    "roland.scva.sc8820-map.msb011.pc082\tD-50 Fat Saw\tSCVA / SC-8820 reference\tSynth Lead\t11\t4\t81",
    "roland.scva.sc8820-map.msb011.pc085\tDance Dst.Gt\tSCVA / SC-8820 reference\tSynth Lead\t11\t4\t84",
    "roland.scva.sc8820-map.msb011.pc090\tSync Brs.Pad\tSCVA / SC-8820 reference\tSynth Pad\t11\t4\t89",
    "roland.scva.sc8820-map.msb011.pc091\tTechno Stack\tSCVA / SC-8820 reference\tSynth Pad\t11\t4\t90",
    "roland.scva.sc8820-map.msb011.pc092\tVocorderman\tSCVA / SC-8820 reference\tSynth Pad\t11\t4\t91",
    "roland.scva.sc8820-map.msb011.pc095\tBreath&Rise\tSCVA / SC-8820 reference\tSynth Pad\t11\t4\t94",
    "roland.scva.sc8820-map.msb011.pc096\tBag Sweep\tSCVA / SC-8820 reference\tSynth Pad\t11\t4\t95",
    "roland.scva.sc8820-map.msb011.pc097\tCP Pad\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t96",
    "roland.scva.sc8820-map.msb011.pc099\tAnalog Bell\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t98",
    "roland.scva.sc8820-map.msb011.pc100\tTambra Atmos\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t99",
    "roland.scva.sc8820-map.msb011.pc102\tLFO Horror\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t101",
    "roland.scva.sc8820-map.msb011.pc103\tPanningBrass\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t102",
    "roland.scva.sc8820-map.msb011.pc104\tSilky Pad 2\tSCVA / SC-8820 reference\tSynth SFX\t11\t4\t103",
    "roland.scva.sc8820-map.msb011.pc110\tUillnPipe Or\tSCVA / SC-8820 reference\tEthnic\t11\t4\t109",
    "roland.scva.sc8820-map.msb011.pc113\tSt.Gamelan\tSCVA / SC-8820 reference\tPercussive\t11\t4\t112",
    "roland.scva.sc8820-map.msb011.pc119\t606 Tom\tSCVA / SC-8820 reference\tPercussive\t11\t4\t118",
    "roland.scva.sc8820-map.msb011.pc121\tChord Stroke\tSCVA / SC-8820 reference\tSFX\t11\t4\t120",
    "roland.scva.sc8820-map.msb011.pc125\tMC-500 Beep\tSCVA / SC-8820 reference\tSFX\t11\t4\t124",
    "roland.scva.sc8820-map.msb011.pc126\tPerc. Bang\tSCVA / SC-8820 reference\tSFX\t11\t4\t125",
    "roland.scva.sc8820-map.msb012.pc017\tFul Organ 9\tSCVA / SC-8820 reference\tOrgan\t12\t4\t16",
    "roland.scva.sc8820-map.msb012.pc030\tLP Chorus\tSCVA / SC-8820 reference\tGuitar\t12\t4\t29",
    "roland.scva.sc8820-map.msb012.pc039\tKicked TB303\tSCVA / SC-8820 reference\tBass\t12\t4\t38",
    "roland.scva.sc8820-map.msb012.pc040\tBlip Bass :\tSCVA / SC-8820 reference\tBass\t12\t4\t39",
    "roland.scva.sc8820-map.msb012.pc049\tStrings+Horn\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t48",
    "roland.scva.sc8820-map.msb012.pc050\tS.Str+Choir\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t49",
    "roland.scva.sc8820-map.msb012.pc051\tLoFi Strings\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t50",
    "roland.scva.sc8820-map.msb012.pc053\tBoys Choir 2\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t52",
    "roland.scva.sc8820-map.msb012.pc054\tJzVoice Thum\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t53",
    "roland.scva.sc8820-map.msb012.pc056\tShock Wave\tSCVA / SC-8820 reference\tEnsemble\t12\t4\t55",
    "roland.scva.sc8820-map.msb012.pc062\tBrass sfz 2\tSCVA / SC-8820 reference\tBrass\t12\t4\t61",
    "roland.scva.sc8820-map.msb012.pc064\tJP8000SawBrs\tSCVA / SC-8820 reference\tBrass\t12\t4\t63",
    "roland.scva.sc8820-map.msb012.pc082\tOB DoubleSaw\tSCVA / SC-8820 reference\tSynth Lead\t12\t4\t81",
    "roland.scva.sc8820-map.msb012.pc085\tDanceDst.Gt2\tSCVA / SC-8820 reference\tSynth Lead\t12\t4\t84",
    "roland.scva.sc8820-map.msb012.pc090\tOct.PWM Pad\tSCVA / SC-8820 reference\tSynth Pad\t12\t4\t89",
    "roland.scva.sc8820-map.msb012.pc091\tPulse Stack\tSCVA / SC-8820 reference\tSynth Pad\t12\t4\t90",
    "roland.scva.sc8820-map.msb012.pc092\tHoly Voices\tSCVA / SC-8820 reference\tSynth Pad\t12\t4\t91",
    "roland.scva.sc8820-map.msb012.pc095\tTears Voices\tSCVA / SC-8820 reference\tSynth Pad\t12\t4\t94",
    "roland.scva.sc8820-map.msb012.pc096\tSweep Pipe\tSCVA / SC-8820 reference\tSynth Pad\t12\t4\t95",
    "roland.scva.sc8820-map.msb012.pc099\tBlow Bell\tSCVA / SC-8820 reference\tSynth SFX\t12\t4\t98",
    "roland.scva.sc8820-map.msb012.pc102\tLFO Techno\tSCVA / SC-8820 reference\tSynth SFX\t12\t4\t101",
    "roland.scva.sc8820-map.msb012.pc113\tJang Gu\tSCVA / SC-8820 reference\tPercussive\t12\t4\t112",
    "roland.scva.sc8820-map.msb012.pc119\t909 Tom\tSCVA / SC-8820 reference\tPercussive\t12\t4\t118",
    "roland.scva.sc8820-map.msb012.pc121\tBiwa Stroke\tSCVA / SC-8820 reference\tSFX\t12\t4\t120",
    "roland.scva.sc8820-map.msb012.pc125\tScratch 3\tSCVA / SC-8820 reference\tSFX\t12\t4\t124",
    "roland.scva.sc8820-map.msb012.pc126\tBurner\tSCVA / SC-8820 reference\tSFX\t12\t4\t125",
    "roland.scva.sc8820-map.msb013.pc039\tTB303 Saw Bs\tSCVA / SC-8820 reference\tBass\t13\t4\t38",
    "roland.scva.sc8820-map.msb013.pc040\tRubberBass 1\tSCVA / SC-8820 reference\tBass\t13\t4\t39",
    "roland.scva.sc8820-map.msb013.pc049\tStr.+Flute\tSCVA / SC-8820 reference\tEnsemble\t13\t4\t48",
    "roland.scva.sc8820-map.msb013.pc050\tS.Str+Choir2\tSCVA / SC-8820 reference\tEnsemble\t13\t4\t49",
    "roland.scva.sc8820-map.msb013.pc053\tSt.BoysChoir\tSCVA / SC-8820 reference\tEnsemble\t13\t4\t52",
    "roland.scva.sc8820-map.msb013.pc056\tBounce Hit\tSCVA / SC-8820 reference\tEnsemble\t13\t4\t55",
    "roland.scva.sc8820-map.msb013.pc082\tJP DoubleSaw\tSCVA / SC-8820 reference\tSynth Lead\t13\t4\t81",
    "roland.scva.sc8820-map.msb013.pc090\tJP Soft Pad\tSCVA / SC-8820 reference\tSynth Pad\t13\t4\t89",
    "roland.scva.sc8820-map.msb013.pc091\tTwinOct.Rave\tSCVA / SC-8820 reference\tSynth Pad\t13\t4\t90",
    "roland.scva.sc8820-map.msb013.pc096\tSweep Stack\tSCVA / SC-8820 reference\tSynth Pad\t13\t4\t95",
    "roland.scva.sc8820-map.msb013.pc099\tHyper Bell\tSCVA / SC-8820 reference\tSynth SFX\t13\t4\t98",
    "roland.scva.sc8820-map.msb013.pc102\tAlternative\tSCVA / SC-8820 reference\tSynth SFX\t13\t4\t101",
    "roland.scva.sc8820-map.msb013.pc113\tJegogan\tSCVA / SC-8820 reference\tPercussive\t13\t4\t112",
    "roland.scva.sc8820-map.msb013.pc119\t606 Dist.Tom\tSCVA / SC-8820 reference\tPercussive\t13\t4\t118",
    "roland.scva.sc8820-map.msb013.pc121\tBiwa Tremolo\tSCVA / SC-8820 reference\tSFX\t13\t4\t120",
    "roland.scva.sc8820-map.msb013.pc125\tScratch 4\tSCVA / SC-8820 reference\tSFX\t13\t4\t124",
    "roland.scva.sc8820-map.msb013.pc126\tGlass & Glam\tSCVA / SC-8820 reference\tSFX\t13\t4\t125",
    "roland.scva.sc8820-map.msb014.pc039\tRubber303 Bs\tSCVA / SC-8820 reference\tBass\t14\t4\t38",
    "roland.scva.sc8820-map.msb014.pc040\tSyn Bell Bs\tSCVA / SC-8820 reference\tBass\t14\t4\t39",
    "roland.scva.sc8820-map.msb014.pc049\tChoir Str.2\tSCVA / SC-8820 reference\tEnsemble\t14\t4\t48",
    "roland.scva.sc8820-map.msb014.pc053\tRich Choir\tSCVA / SC-8820 reference\tEnsemble\t14\t4\t52",
    "roland.scva.sc8820-map.msb014.pc056\tDrill Hit\tSCVA / SC-8820 reference\tEnsemble\t14\t4\t55",
    "roland.scva.sc8820-map.msb014.pc062\tFatPop Brass\tSCVA / SC-8820 reference\tBrass\t14\t4\t61",
    "roland.scva.sc8820-map.msb014.pc082\tFatSawLead 2\tSCVA / SC-8820 reference\tSynth Lead\t14\t4\t81",
    "roland.scva.sc8820-map.msb014.pc091\tOct.Rave\tSCVA / SC-8820 reference\tSynth Pad\t14\t4\t90",
    "roland.scva.sc8820-map.msb014.pc096\tDeep Sweep\tSCVA / SC-8820 reference\tSynth Pad\t14\t4\t95",
    "roland.scva.sc8820-map.msb014.pc102\tUFO FX\tSCVA / SC-8820 reference\tSynth SFX\t14\t4\t101",
    "roland.scva.sc8820-map.msb014.pc113\tJublag\tSCVA / SC-8820 reference\tPercussive\t14\t4\t112",
    "roland.scva.sc8820-map.msb014.pc125\tScratch 5\tSCVA / SC-8820 reference\tSFX\t14\t4\t124",
    "roland.scva.sc8820-map.msb014.pc126\tIce Ring\tSCVA / SC-8820 reference\tSFX\t14\t4\t125",
    "roland.scva.sc8820-map.msb015.pc039\tReso 303 Bs\tSCVA / SC-8820 reference\tBass\t15\t4\t38",
    "roland.scva.sc8820-map.msb015.pc040\tOdd Bass\tSCVA / SC-8820 reference\tBass\t15\t4\t39",
    "roland.scva.sc8820-map.msb015.pc049\tChoir Str.3\tSCVA / SC-8820 reference\tEnsemble\t15\t4\t48",
    "roland.scva.sc8820-map.msb015.pc056\tThrill Hit\tSCVA / SC-8820 reference\tEnsemble\t15\t4\t55",
    "roland.scva.sc8820-map.msb015.pc082\tJP SuperSaw\tSCVA / SC-8820 reference\tSynth Lead\t15\t4\t81",
    "roland.scva.sc8820-map.msb015.pc091\tHappy Synth\tSCVA / SC-8820 reference\tSynth Pad\t15\t4\t90",
    "roland.scva.sc8820-map.msb015.pc096\tStray Pad\tSCVA / SC-8820 reference\tSynth Pad\t15\t4\t95",
    "roland.scva.sc8820-map.msb015.pc102\tGargle Man\tSCVA / SC-8820 reference\tSynth SFX\t15\t4\t101",
    "roland.scva.sc8820-map.msb015.pc113\tPemade\tSCVA / SC-8820 reference\tPercussive\t15\t4\t112",
    "roland.scva.sc8820-map.msb015.pc125\tScratch 6\tSCVA / SC-8820 reference\tSFX\t15\t4\t124",
    "roland.scva.sc8820-map.msb015.pc126\tOver Blow\tSCVA / SC-8820 reference\tSFX\t15\t4\t125",
    "roland.scva.sc8820-map.msb016.pc001\tEuropean Pf\tSCVA / SC-8820 reference\tPiano\t16\t4\t0",
    "roland.scva.sc8820-map.msb016.pc002\tDance Piano\tSCVA / SC-8820 reference\tPiano\t16\t4\t1",
    "roland.scva.sc8820-map.msb016.pc005\tFM+SA EP\tSCVA / SC-8820 reference\tPiano\t16\t4\t4",
    "roland.scva.sc8820-map.msb016.pc006\tSt.FM EP\tSCVA / SC-8820 reference\tPiano\t16\t4\t5",
    "roland.scva.sc8820-map.msb016.pc007\tHarpsi.w\tSCVA / SC-8820 reference\tPiano\t16\t4\t6",
    "roland.scva.sc8820-map.msb016.pc008\tReso Clav.\tSCVA / SC-8820 reference\tPiano\t16\t4\t7",
    "roland.scva.sc8820-map.msb016.pc013\tBarafon\tSCVA / SC-8820 reference\tChromatic Percussion\t16\t4\t12",
    "roland.scva.sc8820-map.msb016.pc015\tTubularbellw\tSCVA / SC-8820 reference\tChromatic Percussion\t16\t4\t14",
    "roland.scva.sc8820-map.msb016.pc016\tZither 1\tSCVA / SC-8820 reference\tChromatic Percussion\t16\t4\t15",
    "roland.scva.sc8820-map.msb016.pc017\t60's Organ 1\tSCVA / SC-8820 reference\tOrgan\t16\t4\t16",
    "roland.scva.sc8820-map.msb016.pc019\tRotary Org.S\tSCVA / SC-8820 reference\tOrgan\t16\t4\t18",
    "roland.scva.sc8820-map.msb016.pc020\tChurch Org.3\tSCVA / SC-8820 reference\tOrgan\t16\t4\t19",
    "roland.scva.sc8820-map.msb016.pc021\tPuff Organ\tSCVA / SC-8820 reference\tOrgan\t16\t4\t20",
    "roland.scva.sc8820-map.msb016.pc022\tCho. Accord\tSCVA / SC-8820 reference\tOrgan\t16\t4\t21",
    "roland.scva.sc8820-map.msb016.pc024\tBandoneon 3\tSCVA / SC-8820 reference\tOrgan\t16\t4\t23",
    "roland.scva.sc8820-map.msb016.pc025\tNylon Gt.o\tSCVA / SC-8820 reference\tGuitar\t16\t4\t24",
    "roland.scva.sc8820-map.msb016.pc026\tMandolin\tSCVA / SC-8820 reference\tGuitar\t16\t4\t25",
    "roland.scva.sc8820-map.msb016.pc028\tTC FrontPick\tSCVA / SC-8820 reference\tGuitar\t16\t4\t27",
    "roland.scva.sc8820-map.msb016.pc029\tFunk Gt.2\tSCVA / SC-8820 reference\tGuitar\t16\t4\t28",
    "roland.scva.sc8820-map.msb016.pc031\tPower Guitar\tSCVA / SC-8820 reference\tGuitar\t16\t4\t30",
    "roland.scva.sc8820-map.msb016.pc032\tAc.Gt.Harmnx\tSCVA / SC-8820 reference\tGuitar\t16\t4\t31",
    "roland.scva.sc8820-map.msb016.pc033\tBass + OHH\tSCVA / SC-8820 reference\tBass\t16\t4\t32",
    "roland.scva.sc8820-map.msb016.pc034\tF.Bass/Harm.\tSCVA / SC-8820 reference\tBass\t16\t4\t33",
    "roland.scva.sc8820-map.msb016.pc035\tP.Bass/Harm.\tSCVA / SC-8820 reference\tBass\t16\t4\t34",
    "roland.scva.sc8820-map.msb016.pc039\tReso SH Bass\tSCVA / SC-8820 reference\tBass\t16\t4\t38",
    "roland.scva.sc8820-map.msb016.pc040\tRubberBass 2\tSCVA / SC-8820 reference\tBass\t16\t4\t39",
    "roland.scva.sc8820-map.msb016.pc046\tSolo Spic.\tSCVA / SC-8820 reference\tStrings / Orchestra\t16\t4\t45",
    "roland.scva.sc8820-map.msb016.pc047\tSynth Harp\tSCVA / SC-8820 reference\tStrings / Orchestra\t16\t4\t46",
    "roland.scva.sc8820-map.msb016.pc049\tSt. Strings\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t48",
    "roland.scva.sc8820-map.msb016.pc051\tHigh Strings\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t50",
    "roland.scva.sc8820-map.msb016.pc053\tChoir Hahs\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t52",
    "roland.scva.sc8820-map.msb016.pc054\tVoiceLah Fem\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t53",
    "roland.scva.sc8820-map.msb016.pc055\tVP330 Choir\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t54",
    "roland.scva.sc8820-map.msb016.pc056\tLo Fi Rave\tSCVA / SC-8820 reference\tEnsemble\t16\t4\t55",
    "roland.scva.sc8820-map.msb016.pc057\t4th Trumpets\tSCVA / SC-8820 reference\tBrass\t16\t4\t56",
    "roland.scva.sc8820-map.msb016.pc058\tEuphonium\tSCVA / SC-8820 reference\tBrass\t16\t4\t57",
    "roland.scva.sc8820-map.msb016.pc061\tSynth Horn\tSCVA / SC-8820 reference\tBrass\t16\t4\t60",
    "roland.scva.sc8820-map.msb016.pc062\tBrass Fall\tSCVA / SC-8820 reference\tBrass\t16\t4\t61",
    "roland.scva.sc8820-map.msb016.pc063\tOct SynBrass\tSCVA / SC-8820 reference\tBrass\t16\t4\t62",
    "roland.scva.sc8820-map.msb016.pc064\tVelo Brass 1\tSCVA / SC-8820 reference\tBrass\t16\t4\t63",
    "roland.scva.sc8820-map.msb016.pc066\tAltoSax + Tp\tSCVA / SC-8820 reference\tReed\t16\t4\t65",
    "roland.scva.sc8820-map.msb016.pc069\tMulti Reed\tSCVA / SC-8820 reference\tReed\t16\t4\t68",
    "roland.scva.sc8820-map.msb016.pc072\tMulti Wind\tSCVA / SC-8820 reference\tReed\t16\t4\t71",
    "roland.scva.sc8820-map.msb016.pc073\tDi\tSCVA / SC-8820 reference\tPipe\t16\t4\t72",
    "roland.scva.sc8820-map.msb016.pc074\tTron Flute\tSCVA / SC-8820 reference\tPipe\t16\t4\t73",
    "roland.scva.sc8820-map.msb016.pc076\tZampona\tSCVA / SC-8820 reference\tPipe\t16\t4\t75",
    "roland.scva.sc8820-map.msb016.pc081\tP5 Square\tSCVA / SC-8820 reference\tSynth Lead\t16\t4\t80",
    "roland.scva.sc8820-map.msb016.pc082\tWaspy Synth\tSCVA / SC-8820 reference\tSynth Lead\t16\t4\t81",
    "roland.scva.sc8820-map.msb016.pc085\tP5 Sync Lead\tSCVA / SC-8820 reference\tSynth Lead\t16\t4\t84",
    "roland.scva.sc8820-map.msb016.pc091\tForwardSweep\tSCVA / SC-8820 reference\tSynth Pad\t16\t4\t90",
    "roland.scva.sc8820-map.msb016.pc099\tChoral Bells\tSCVA / SC-8820 reference\tSynth SFX\t16\t4\t98",
    "roland.scva.sc8820-map.msb016.pc102\tSweep FX\tSCVA / SC-8820 reference\tSynth SFX\t16\t4\t101",
    "roland.scva.sc8820-map.msb016.pc104\tNew Century\tSCVA / SC-8820 reference\tSynth SFX\t16\t4\t103",
    "roland.scva.sc8820-map.msb016.pc105\tTamboura\tSCVA / SC-8820 reference\tEthnic\t16\t4\t104",
    "roland.scva.sc8820-map.msb016.pc106\tGopichant\tSCVA / SC-8820 reference\tEthnic\t16\t4\t105",
    "roland.scva.sc8820-map.msb016.pc108\tKanoon\tSCVA / SC-8820 reference\tEthnic\t16\t4\t107",
    "roland.scva.sc8820-map.msb016.pc112\tHichiriki\tSCVA / SC-8820 reference\tEthnic\t16\t4\t111",
    "roland.scva.sc8820-map.msb016.pc113\tRAMA Cymbal\tSCVA / SC-8820 reference\tPercussive\t16\t4\t112",
    "roland.scva.sc8820-map.msb016.pc114\tTambourine\tSCVA / SC-8820 reference\tPercussive\t16\t4\t113",
    "roland.scva.sc8820-map.msb016.pc116\tAngklung\tSCVA / SC-8820 reference\tPercussive\t16\t4\t115",
    "roland.scva.sc8820-map.msb016.pc117\tJungle BD\tSCVA / SC-8820 reference\tPercussive\t16\t4\t116",
    "roland.scva.sc8820-map.msb016.pc118\tRash SD\tSCVA / SC-8820 reference\tPercussive\t16\t4\t117",
    "roland.scva.sc8820-map.msb016.pc120\tRev.Kick 1\tSCVA / SC-8820 reference\tPercussive\t16\t4\t119",
    "roland.scva.sc8820-map.msb016.pc121\tA.Bs.Nz Menu\tSCVA / SC-8820 reference\tSFX\t16\t4\t120",
    "roland.scva.sc8820-map.msb016.pc123\tPink Noise\tSCVA / SC-8820 reference\tSFX\t16\t4\t122",
    "roland.scva.sc8820-map.msb016.pc125\tScratch 7\tSCVA / SC-8820 reference\tSFX\t16\t4\t124",
    "roland.scva.sc8820-map.msb016.pc126\tCrack Bottle\tSCVA / SC-8820 reference\tSFX\t16\t4\t125",
    "roland.scva.sc8820-map.msb016.pc127\tVoice One\tSCVA / SC-8820 reference\tSFX\t16\t4\t126",
    "roland.scva.sc8820-map.msb017.pc005\tDist E.Piano\tSCVA / SC-8820 reference\tPiano\t17\t4\t4",
    "roland.scva.sc8820-map.msb017.pc008\tPhase Clav\tSCVA / SC-8820 reference\tPiano\t17\t4\t7",
    "roland.scva.sc8820-map.msb017.pc013\tBarafon 2\tSCVA / SC-8820 reference\tChromatic Percussion\t17\t4\t12",
    "roland.scva.sc8820-map.msb017.pc016\tZither 2\tSCVA / SC-8820 reference\tChromatic Percussion\t17\t4\t15",
    "roland.scva.sc8820-map.msb017.pc017\t60's Organ 2\tSCVA / SC-8820 reference\tOrgan\t17\t4\t16",
    "roland.scva.sc8820-map.msb017.pc019\tRock Organ 1\tSCVA / SC-8820 reference\tOrgan\t17\t4\t18",
    "roland.scva.sc8820-map.msb017.pc026\tMandolin 2\tSCVA / SC-8820 reference\tGuitar\t17\t4\t25",
    "roland.scva.sc8820-map.msb017.pc028\tTC Rear Pick\tSCVA / SC-8820 reference\tGuitar\t17\t4\t27",
    "roland.scva.sc8820-map.msb017.pc031\tPower Gt.2\tSCVA / SC-8820 reference\tGuitar\t17\t4\t30",
    "roland.scva.sc8820-map.msb017.pc039\tTB303 Sqr Bs\tSCVA / SC-8820 reference\tBass\t17\t4\t38",
    "roland.scva.sc8820-map.msb017.pc040\tSH101 Bass 1\tSCVA / SC-8820 reference\tBass\t17\t4\t39",
    "roland.scva.sc8820-map.msb017.pc046\tStringsSpic.\tSCVA / SC-8820 reference\tStrings / Orchestra\t17\t4\t45",
    "roland.scva.sc8820-map.msb017.pc049\tSt.Strings 2\tSCVA / SC-8820 reference\tEnsemble\t17\t4\t48",
    "roland.scva.sc8820-map.msb017.pc051\tHybrid Str.\tSCVA / SC-8820 reference\tEnsemble\t17\t4\t50",
    "roland.scva.sc8820-map.msb017.pc054\tChorusLahFem\tSCVA / SC-8820 reference\tEnsemble\t17\t4\t53",
    "roland.scva.sc8820-map.msb017.pc055\tVinyl Choir\tSCVA / SC-8820 reference\tEnsemble\t17\t4\t54",
    "roland.scva.sc8820-map.msb017.pc056\tTechno Hit\tSCVA / SC-8820 reference\tEnsemble\t17\t4\t55",
    "roland.scva.sc8820-map.msb017.pc062\tTrumpet Fall\tSCVA / SC-8820 reference\tBrass\t17\t4\t61",
    "roland.scva.sc8820-map.msb017.pc063\tHybrid Brass\tSCVA / SC-8820 reference\tBrass\t17\t4\t62",
    "roland.scva.sc8820-map.msb017.pc064\tTransbrass\tSCVA / SC-8820 reference\tBrass\t17\t4\t63",
    "roland.scva.sc8820-map.msb017.pc066\tSax Section\tSCVA / SC-8820 reference\tReed\t17\t4\t65",
    "roland.scva.sc8820-map.msb017.pc072\tQuad Wind\tSCVA / SC-8820 reference\tReed\t17\t4\t71",
    "roland.scva.sc8820-map.msb017.pc074\tIndian Flute\tSCVA / SC-8820 reference\tPipe\t17\t4\t73",
    "roland.scva.sc8820-map.msb017.pc076\tZampona Atk\tSCVA / SC-8820 reference\tPipe\t17\t4\t75",
    "roland.scva.sc8820-map.msb017.pc081\tOB Square\tSCVA / SC-8820 reference\tSynth Lead\t17\t4\t80",
    "roland.scva.sc8820-map.msb017.pc082\tPM Lead\tSCVA / SC-8820 reference\tSynth Lead\t17\t4\t81",
    "roland.scva.sc8820-map.msb017.pc085\tFat SyncLead\tSCVA / SC-8820 reference\tSynth Lead\t17\t4\t84",
    "roland.scva.sc8820-map.msb017.pc091\tReverseSweep\tSCVA / SC-8820 reference\tSynth Pad\t17\t4\t90",
    "roland.scva.sc8820-map.msb017.pc099\tAir Bells\tSCVA / SC-8820 reference\tSynth SFX\t17\t4\t98",
    "roland.scva.sc8820-map.msb017.pc102\tLM Has Come\tSCVA / SC-8820 reference\tSynth SFX\t17\t4\t101",
    "roland.scva.sc8820-map.msb017.pc104\t7th Atmos.\tSCVA / SC-8820 reference\tSynth SFX\t17\t4\t103",
    "roland.scva.sc8820-map.msb017.pc113\tKajar\tSCVA / SC-8820 reference\tPercussive\t17\t4\t112",
    "roland.scva.sc8820-map.msb017.pc116\tAngkl Rhythm\tSCVA / SC-8820 reference\tPercussive\t17\t4\t115",
    "roland.scva.sc8820-map.msb017.pc117\tTechno BD\tSCVA / SC-8820 reference\tPercussive\t17\t4\t116",
    "roland.scva.sc8820-map.msb017.pc118\tHouse SD\tSCVA / SC-8820 reference\tPercussive\t17\t4\t117",
    "roland.scva.sc8820-map.msb017.pc120\tRev.ConBD\tSCVA / SC-8820 reference\tPercussive\t17\t4\t119",
    "roland.scva.sc8820-map.msb017.pc121\tD.Gt.Nz Menu\tSCVA / SC-8820 reference\tSFX\t17\t4\t120",
    "roland.scva.sc8820-map.msb017.pc123\tWhite Noise\tSCVA / SC-8820 reference\tSFX\t17\t4\t122",
    "roland.scva.sc8820-map.msb017.pc126\tPour Bottle\tSCVA / SC-8820 reference\tSFX\t17\t4\t125",
    "roland.scva.sc8820-map.msb017.pc127\tVoice Two\tSCVA / SC-8820 reference\tSFX\t17\t4\t126",
    "roland.scva.sc8820-map.msb018.pc017\t60's Organ 3\tSCVA / SC-8820 reference\tOrgan\t18\t4\t16",
    "roland.scva.sc8820-map.msb018.pc019\tRock Organ 2\tSCVA / SC-8820 reference\tOrgan\t18\t4\t18",
    "roland.scva.sc8820-map.msb018.pc026\tMandolinTrem\tSCVA / SC-8820 reference\tGuitar\t18\t4\t25",
    "roland.scva.sc8820-map.msb018.pc028\tTC Clean ff\tSCVA / SC-8820 reference\tGuitar\t18\t4\t27",
    "roland.scva.sc8820-map.msb018.pc031\t5th Dist.\tSCVA / SC-8820 reference\tGuitar\t18\t4\t30",
    "roland.scva.sc8820-map.msb018.pc039\tTB303 DistBs\tSCVA / SC-8820 reference\tBass\t18\t4\t38",
    "roland.scva.sc8820-map.msb018.pc040\tSH101 Bass 2\tSCVA / SC-8820 reference\tBass\t18\t4\t39",
    "roland.scva.sc8820-map.msb018.pc049\tSt.Strings 3\tSCVA / SC-8820 reference\tEnsemble\t18\t4\t48",
    "roland.scva.sc8820-map.msb018.pc054\tVoiceLuh Fem\tSCVA / SC-8820 reference\tEnsemble\t18\t4\t53",
    "roland.scva.sc8820-map.msb018.pc055\tJX8P Vox\tSCVA / SC-8820 reference\tEnsemble\t18\t4\t54",
    "roland.scva.sc8820-map.msb018.pc056\tDist. Hit\tSCVA / SC-8820 reference\tEnsemble\t18\t4\t55",
    "roland.scva.sc8820-map.msb018.pc063\tOctSynBrass2\tSCVA / SC-8820 reference\tBrass\t18\t4\t62",
    "roland.scva.sc8820-map.msb018.pc081\tJP-8 Square\tSCVA / SC-8820 reference\tSynth Lead\t18\t4\t80",
    "roland.scva.sc8820-map.msb018.pc082\tCS Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t18\t4\t81",
    "roland.scva.sc8820-map.msb018.pc085\tRock Lead\tSCVA / SC-8820 reference\tSynth Lead\t18\t4\t84",
    "roland.scva.sc8820-map.msb018.pc099\tBell Harp\tSCVA / SC-8820 reference\tSynth SFX\t18\t4\t98",
    "roland.scva.sc8820-map.msb018.pc102\tFallinInsect\tSCVA / SC-8820 reference\tSynth SFX\t18\t4\t101",
    "roland.scva.sc8820-map.msb018.pc104\tGalaxy Way\tSCVA / SC-8820 reference\tSynth SFX\t18\t4\t103",
    "roland.scva.sc8820-map.msb018.pc113\tKelontuk\tSCVA / SC-8820 reference\tPercussive\t18\t4\t112",
    "roland.scva.sc8820-map.msb018.pc117\tBounce\tSCVA / SC-8820 reference\tPercussive\t18\t4\t116",
    "roland.scva.sc8820-map.msb018.pc118\tJungle SD\tSCVA / SC-8820 reference\tPercussive\t18\t4\t117",
    "roland.scva.sc8820-map.msb018.pc121\tE.Gt.NzMenu1\tSCVA / SC-8820 reference\tSFX\t18\t4\t120",
    "roland.scva.sc8820-map.msb018.pc126\tSoda\tSCVA / SC-8820 reference\tSFX\t18\t4\t125",
    "roland.scva.sc8820-map.msb018.pc127\tVoice Three\tSCVA / SC-8820 reference\tSFX\t18\t4\t126",
    "roland.scva.sc8820-map.msb019.pc017\tFarf Organ\tSCVA / SC-8820 reference\tOrgan\t19\t4\t16",
    "roland.scva.sc8820-map.msb019.pc028\tTC Clean 2:\tSCVA / SC-8820 reference\tGuitar\t19\t4\t27",
    "roland.scva.sc8820-map.msb019.pc039\tClavi Bass\tSCVA / SC-8820 reference\tBass\t19\t4\t38",
    "roland.scva.sc8820-map.msb019.pc040\tSmooth Bass\tSCVA / SC-8820 reference\tBass\t19\t4\t39",
    "roland.scva.sc8820-map.msb019.pc049\tOrchestra 3\tSCVA / SC-8820 reference\tEnsemble\t19\t4\t48",
    "roland.scva.sc8820-map.msb019.pc054\tChorusLuhFem\tSCVA / SC-8820 reference\tEnsemble\t19\t4\t53",
    "roland.scva.sc8820-map.msb019.pc055\tAnalog Voice\tSCVA / SC-8820 reference\tEnsemble\t19\t4\t54",
    "roland.scva.sc8820-map.msb019.pc056\tBam Hit\tSCVA / SC-8820 reference\tEnsemble\t19\t4\t55",
    "roland.scva.sc8820-map.msb019.pc063\tBPF Brass\tSCVA / SC-8820 reference\tBrass\t19\t4\t62",
    "roland.scva.sc8820-map.msb019.pc081\tDist Square\tSCVA / SC-8820 reference\tSynth Lead\t19\t4\t80",
    "roland.scva.sc8820-map.msb019.pc085\t5th DecaSync\tSCVA / SC-8820 reference\tSynth Lead\t19\t4\t84",
    "roland.scva.sc8820-map.msb019.pc099\tGamelimba\tSCVA / SC-8820 reference\tSynth SFX\t19\t4\t98",
    "roland.scva.sc8820-map.msb019.pc102\tLFO Oct.Rave\tSCVA / SC-8820 reference\tSynth SFX\t19\t4\t101",
    "roland.scva.sc8820-map.msb019.pc104\tRising OSC.\tSCVA / SC-8820 reference\tSynth SFX\t19\t4\t103",
    "roland.scva.sc8820-map.msb019.pc108\tKanoon+Choir\tSCVA / SC-8820 reference\tEthnic\t19\t4\t107",
    "roland.scva.sc8820-map.msb019.pc113\tKelontuk Mt\tSCVA / SC-8820 reference\tPercussive\t19\t4\t112",
    "roland.scva.sc8820-map.msb019.pc118\t909 SD\tSCVA / SC-8820 reference\tPercussive\t19\t4\t117",
    "roland.scva.sc8820-map.msb019.pc121\tE.Gt.NzMenu2\tSCVA / SC-8820 reference\tSFX\t19\t4\t120",
    "roland.scva.sc8820-map.msb019.pc126\tOpen CD Tray\tSCVA / SC-8820 reference\tSFX\t19\t4\t125",
    "roland.scva.sc8820-map.msb019.pc127\tVoice Tah\tSCVA / SC-8820 reference\tSFX\t19\t4\t126",
    "roland.scva.sc8820-map.msb020.pc028\tLP Rear Pick\tSCVA / SC-8820 reference\tGuitar\t20\t4\t27",
    "roland.scva.sc8820-map.msb020.pc039\tHammer\tSCVA / SC-8820 reference\tBass\t20\t4\t38",
    "roland.scva.sc8820-map.msb020.pc040\tSH101 Bass 3\tSCVA / SC-8820 reference\tBass\t20\t4\t39",
    "roland.scva.sc8820-map.msb020.pc049\tOrchestra 4\tSCVA / SC-8820 reference\tEnsemble\t20\t4\t48",
    "roland.scva.sc8820-map.msb020.pc054\tVoiceLan Fem\tSCVA / SC-8820 reference\tEnsemble\t20\t4\t53",
    "roland.scva.sc8820-map.msb020.pc056\tBit Hit\tSCVA / SC-8820 reference\tEnsemble\t20\t4\t55",
    "roland.scva.sc8820-map.msb020.pc081\t303SquarDst1\tSCVA / SC-8820 reference\tSynth Lead\t20\t4\t80",
    "roland.scva.sc8820-map.msb020.pc085\tDirty Sync\tSCVA / SC-8820 reference\tSynth Lead\t20\t4\t84",
    "roland.scva.sc8820-map.msb020.pc099\tJUNO Bell\tSCVA / SC-8820 reference\tSynth SFX\t20\t4\t98",
    "roland.scva.sc8820-map.msb020.pc102\tJust Before\tSCVA / SC-8820 reference\tSynth SFX\t20\t4\t101",
    "roland.scva.sc8820-map.msb020.pc113\tKelontuk Sid\tSCVA / SC-8820 reference\tPercussive\t20\t4\t112",
    "roland.scva.sc8820-map.msb020.pc121\tG.StrokeMenu\tSCVA / SC-8820 reference\tSFX\t20\t4\t120",
    "roland.scva.sc8820-map.msb020.pc126\tAudio Switch\tSCVA / SC-8820 reference\tSFX\t20\t4\t125",
    "roland.scva.sc8820-map.msb020.pc127\tVoice Whey\tSCVA / SC-8820 reference\tSFX\t20\t4\t126",
    "roland.scva.sc8820-map.msb021.pc028\tLP Rear 2\tSCVA / SC-8820 reference\tGuitar\t21\t4\t27",
    "roland.scva.sc8820-map.msb021.pc039\tJungle Bass\tSCVA / SC-8820 reference\tBass\t21\t4\t38",
    "roland.scva.sc8820-map.msb021.pc040\tSpike Bass\tSCVA / SC-8820 reference\tBass\t21\t4\t39",
    "roland.scva.sc8820-map.msb021.pc054\tChorusLanFem\tSCVA / SC-8820 reference\tEnsemble\t21\t4\t53",
    "roland.scva.sc8820-map.msb021.pc056\tBim Hit\tSCVA / SC-8820 reference\tEnsemble\t21\t4\t55",
    "roland.scva.sc8820-map.msb021.pc081\t303SquarDst2\tSCVA / SC-8820 reference\tSynth Lead\t21\t4\t80",
    "roland.scva.sc8820-map.msb021.pc085\tDualSyncLead\tSCVA / SC-8820 reference\tSynth Lead\t21\t4\t84",
    "roland.scva.sc8820-map.msb021.pc099\tJP Bell\tSCVA / SC-8820 reference\tSynth SFX\t21\t4\t98",
    "roland.scva.sc8820-map.msb021.pc102\tRND Fl.Chord\tSCVA / SC-8820 reference\tSynth SFX\t21\t4\t101",
    "roland.scva.sc8820-map.msb021.pc113\tKopyak Op\tSCVA / SC-8820 reference\tPercussive\t21\t4\t112",
    "roland.scva.sc8820-map.msb021.pc121\tGt.SlideMenu\tSCVA / SC-8820 reference\tSFX\t21\t4\t120",
    "roland.scva.sc8820-map.msb021.pc126\tKey Typing\tSCVA / SC-8820 reference\tSFX\t21\t4\t125",
    "roland.scva.sc8820-map.msb022.pc028\tLP RearAtack\tSCVA / SC-8820 reference\tGuitar\t22\t4\t27",
    "roland.scva.sc8820-map.msb022.pc039\tSquare Bass\tSCVA / SC-8820 reference\tBass\t22\t4\t38",
    "roland.scva.sc8820-map.msb022.pc040\tHouse Bass:\tSCVA / SC-8820 reference\tBass\t22\t4\t39",
    "roland.scva.sc8820-map.msb022.pc054\tVoiceAah Fem\tSCVA / SC-8820 reference\tEnsemble\t22\t4\t53",
    "roland.scva.sc8820-map.msb022.pc056\tTechnorg Hit\tSCVA / SC-8820 reference\tEnsemble\t22\t4\t55",
    "roland.scva.sc8820-map.msb022.pc081\t303 Mix Sqr\tSCVA / SC-8820 reference\tSynth Lead\t22\t4\t80",
    "roland.scva.sc8820-map.msb022.pc085\tLA Brass Ld\tSCVA / SC-8820 reference\tSynth Lead\t22\t4\t84",
    "roland.scva.sc8820-map.msb022.pc099\tPizz Bell\tSCVA / SC-8820 reference\tSynth SFX\t22\t4\t98",
    "roland.scva.sc8820-map.msb022.pc102\tRandomEnding\tSCVA / SC-8820 reference\tSynth SFX\t22\t4\t101",
    "roland.scva.sc8820-map.msb022.pc113\tKopyak Mt\tSCVA / SC-8820 reference\tPercussive\t22\t4\t112",
    "roland.scva.sc8820-map.msb022.pc121\tA.Bs.Mute Nz\tSCVA / SC-8820 reference\tSFX\t22\t4\t120",
    "roland.scva.sc8820-map.msb022.pc126\tSL 1\tSCVA / SC-8820 reference\tSFX\t22\t4\t125",
    "roland.scva.sc8820-map.msb022.pc127\tVoice Kikit\tSCVA / SC-8820 reference\tSFX\t22\t4\t126",
    "roland.scva.sc8820-map.msb023.pc028\tMid Tone GTR\tSCVA / SC-8820 reference\tGuitar\t23\t4\t27",
    "roland.scva.sc8820-map.msb023.pc039\tSquare Bass2\tSCVA / SC-8820 reference\tBass\t23\t4\t38",
    "roland.scva.sc8820-map.msb023.pc040\tKG Bass\tSCVA / SC-8820 reference\tBass\t23\t4\t39",
    "roland.scva.sc8820-map.msb023.pc054\tVoiceUuh Fem\tSCVA / SC-8820 reference\tEnsemble\t23\t4\t53",
    "roland.scva.sc8820-map.msb023.pc056\tRave Hit\tSCVA / SC-8820 reference\tEnsemble\t23\t4\t55",
    "roland.scva.sc8820-map.msb023.pc081\tDual Sqr&Saw\tSCVA / SC-8820 reference\tSynth Lead\t23\t4\t80",
    "roland.scva.sc8820-map.msb023.pc099\tBottom Bell\tSCVA / SC-8820 reference\tSynth SFX\t23\t4\t98",
    "roland.scva.sc8820-map.msb023.pc102\tRandom Sine\tSCVA / SC-8820 reference\tSynth SFX\t23\t4\t101",
    "roland.scva.sc8820-map.msb023.pc113\tCeng Ceng\tSCVA / SC-8820 reference\tPercussive\t23\t4\t112",
    "roland.scva.sc8820-map.msb023.pc121\tA.Bs.TouchNz\tSCVA / SC-8820 reference\tSFX\t23\t4\t120",
    "roland.scva.sc8820-map.msb023.pc126\tSL 2\tSCVA / SC-8820 reference\tSFX\t23\t4\t125",
    "roland.scva.sc8820-map.msb023.pc127\tVoice ComeOn\tSCVA / SC-8820 reference\tSFX\t23\t4\t126",
    "roland.scva.sc8820-map.msb024.pc001\tPiano + Str.\tSCVA / SC-8820 reference\tPiano\t24\t4\t0",
    "roland.scva.sc8820-map.msb024.pc005\tWurly\tSCVA / SC-8820 reference\tPiano\t24\t4\t4",
    "roland.scva.sc8820-map.msb024.pc006\tHard FM EP\tSCVA / SC-8820 reference\tPiano\t24\t4\t5",
    "roland.scva.sc8820-map.msb024.pc007\tHarpsi.o\tSCVA / SC-8820 reference\tPiano\t24\t4\t6",
    "roland.scva.sc8820-map.msb024.pc008\tClav.o\tSCVA / SC-8820 reference\tPiano\t24\t4\t7",
    "roland.scva.sc8820-map.msb024.pc013\tLog drum\tSCVA / SC-8820 reference\tChromatic Percussion\t24\t4\t12",
    "roland.scva.sc8820-map.msb024.pc016\tDulcimer\tSCVA / SC-8820 reference\tChromatic Percussion\t24\t4\t15",
    "roland.scva.sc8820-map.msb024.pc017\tCheese Organ\tSCVA / SC-8820 reference\tOrgan\t24\t4\t16",
    "roland.scva.sc8820-map.msb024.pc019\tRotary Org.F\tSCVA / SC-8820 reference\tOrgan\t24\t4\t18",
    "roland.scva.sc8820-map.msb024.pc020\tOrgan Flute\tSCVA / SC-8820 reference\tOrgan\t24\t4\t19",
    "roland.scva.sc8820-map.msb024.pc022\tHard Accord\tSCVA / SC-8820 reference\tOrgan\t24\t4\t21",
    "roland.scva.sc8820-map.msb024.pc025\tVelo Harmnix\tSCVA / SC-8820 reference\tGuitar\t24\t4\t24",
    "roland.scva.sc8820-map.msb024.pc028\tChung Ruan\tSCVA / SC-8820 reference\tGuitar\t24\t4\t27",
    "roland.scva.sc8820-map.msb024.pc029\tJazz Man\tSCVA / SC-8820 reference\tGuitar\t24\t4\t28",
    "roland.scva.sc8820-map.msb024.pc031\tRock Rhythm\tSCVA / SC-8820 reference\tGuitar\t24\t4\t30",
    "roland.scva.sc8820-map.msb024.pc032\tE.Bass Harm.\tSCVA / SC-8820 reference\tGuitar\t24\t4\t31",
    "roland.scva.sc8820-map.msb024.pc039\tArpeggio Bs\tSCVA / SC-8820 reference\tBass\t24\t4\t38",
    "roland.scva.sc8820-map.msb024.pc040\tSync Bass\tSCVA / SC-8820 reference\tBass\t24\t4\t39",
    "roland.scva.sc8820-map.msb024.pc047\tYang Qin\tSCVA / SC-8820 reference\tStrings / Orchestra\t24\t4\t46",
    "roland.scva.sc8820-map.msb024.pc049\tVelo Strings\tSCVA / SC-8820 reference\tEnsemble\t24\t4\t48",
    "roland.scva.sc8820-map.msb024.pc051\tTron Strings\tSCVA / SC-8820 reference\tEnsemble\t24\t4\t50",
    "roland.scva.sc8820-map.msb024.pc053\tChorus Lahs\tSCVA / SC-8820 reference\tEnsemble\t24\t4\t52",
    "roland.scva.sc8820-map.msb024.pc054\tFem Lah&Lan\tSCVA / SC-8820 reference\tEnsemble\t24\t4\t53",
    "roland.scva.sc8820-map.msb024.pc056\tStrings Hit\tSCVA / SC-8820 reference\tEnsemble\t24\t4\t55",
    "roland.scva.sc8820-map.msb024.pc057\tBright Tp.\tSCVA / SC-8820 reference\tBrass\t24\t4\t56",
    "roland.scva.sc8820-map.msb024.pc061\tF.Horn Rip\tSCVA / SC-8820 reference\tBrass\t24\t4\t60",
    "roland.scva.sc8820-map.msb024.pc062\tOctave Brass\tSCVA / SC-8820 reference\tBrass\t24\t4\t61",
    "roland.scva.sc8820-map.msb024.pc076\tTin Whistle\tSCVA / SC-8820 reference\tPipe\t24\t4\t75",
    "roland.scva.sc8820-map.msb024.pc081\tPulse Lead\tSCVA / SC-8820 reference\tSynth Lead\t24\t4\t80",
    "roland.scva.sc8820-map.msb024.pc082\tMG Saw 1\tSCVA / SC-8820 reference\tSynth Lead\t24\t4\t81",
    "roland.scva.sc8820-map.msb024.pc085\tJUNO Sub Osc\tSCVA / SC-8820 reference\tSynth Lead\t24\t4\t84",
    "roland.scva.sc8820-map.msb024.pc091\tMinor Rave\tSCVA / SC-8820 reference\tSynth Pad\t24\t4\t90",
    "roland.scva.sc8820-map.msb024.pc102\tEatingFilter\tSCVA / SC-8820 reference\tSynth SFX\t24\t4\t101",
    "roland.scva.sc8820-map.msb024.pc106\tOud\tSCVA / SC-8820 reference\tEthnic\t24\t4\t105",
    "roland.scva.sc8820-map.msb024.pc108\tOct Harp\tSCVA / SC-8820 reference\tEthnic\t24\t4\t107",
    "roland.scva.sc8820-map.msb024.pc112\tMizmar\tSCVA / SC-8820 reference\tEthnic\t24\t4\t111",
    "roland.scva.sc8820-map.msb024.pc113\tReyoung\tSCVA / SC-8820 reference\tPercussive\t24\t4\t112",
    "roland.scva.sc8820-map.msb024.pc116\tFinger Snaps\tSCVA / SC-8820 reference\tPercussive\t24\t4\t115",
    "roland.scva.sc8820-map.msb024.pc117\tKendangWadon\tSCVA / SC-8820 reference\tPercussive\t24\t4\t116",
    "roland.scva.sc8820-map.msb024.pc118\tJngl SD Roll\tSCVA / SC-8820 reference\tPercussive\t24\t4\t117",
    "roland.scva.sc8820-map.msb024.pc120\tRev.Tom 1\tSCVA / SC-8820 reference\tPercussive\t24\t4\t119",
    "roland.scva.sc8820-map.msb024.pc121\tA.Bs.AtackNz\tSCVA / SC-8820 reference\tSFX\t24\t4\t120",
    "roland.scva.sc8820-map.msb024.pc126\tCar Engine 2\tSCVA / SC-8820 reference\tSFX\t24\t4\t125",
    "roland.scva.sc8820-map.msb024.pc127\tVoice Aou\tSCVA / SC-8820 reference\tSFX\t24\t4\t126",
    "roland.scva.sc8820-map.msb025.pc001\tPiano + Str2\tSCVA / SC-8820 reference\tPiano\t25\t4\t0",
    "roland.scva.sc8820-map.msb025.pc005\tHard Rhodes\tSCVA / SC-8820 reference\tPiano\t25\t4\t4",
    "roland.scva.sc8820-map.msb025.pc017\tD-50 Organ\tSCVA / SC-8820 reference\tOrgan\t25\t4\t16",
    "roland.scva.sc8820-map.msb025.pc022\tSoft Accord\tSCVA / SC-8820 reference\tOrgan\t25\t4\t21",
    "roland.scva.sc8820-map.msb025.pc028\tChung Ruan 2\tSCVA / SC-8820 reference\tGuitar\t25\t4\t27",
    "roland.scva.sc8820-map.msb025.pc031\tRock Rhythm2\tSCVA / SC-8820 reference\tGuitar\t25\t4\t30",
    "roland.scva.sc8820-map.msb025.pc040\tMG 5th Bass\tSCVA / SC-8820 reference\tBass\t25\t4\t39",
    "roland.scva.sc8820-map.msb025.pc047\tYang Qin 2\tSCVA / SC-8820 reference\tStrings / Orchestra\t25\t4\t46",
    "roland.scva.sc8820-map.msb025.pc051\tNoiz Strings\tSCVA / SC-8820 reference\tEnsemble\t25\t4\t50",
    "roland.scva.sc8820-map.msb025.pc056\tStack Hit\tSCVA / SC-8820 reference\tEnsemble\t25\t4\t55",
    "roland.scva.sc8820-map.msb025.pc057\tWarm Tp.\tSCVA / SC-8820 reference\tBrass\t25\t4\t56",
    "roland.scva.sc8820-map.msb025.pc062\tBrass + Reed\tSCVA / SC-8820 reference\tBrass\t25\t4\t61",
    "roland.scva.sc8820-map.msb025.pc076\tTinWhtsle Nm\tSCVA / SC-8820 reference\tPipe\t25\t4\t75",
    "roland.scva.sc8820-map.msb025.pc081\tJP8 PulseLd1\tSCVA / SC-8820 reference\tSynth Lead\t25\t4\t80",
    "roland.scva.sc8820-map.msb025.pc082\tMG Saw 2\tSCVA / SC-8820 reference\tSynth Lead\t25\t4\t81",
    "roland.scva.sc8820-map.msb025.pc085\t2600 Sub Osc\tSCVA / SC-8820 reference\tSynth Lead\t25\t4\t84",
    "roland.scva.sc8820-map.msb025.pc102\tNoise&SawHit\tSCVA / SC-8820 reference\tSynth SFX\t25\t4\t101",
    "roland.scva.sc8820-map.msb025.pc113\tKempur\tSCVA / SC-8820 reference\tPercussive\t25\t4\t112",
    "roland.scva.sc8820-map.msb025.pc117\tBebarongan\tSCVA / SC-8820 reference\tPercussive\t25\t4\t116",
    "roland.scva.sc8820-map.msb025.pc120\tRev.Tom 2\tSCVA / SC-8820 reference\tPercussive\t25\t4\t119",
    "roland.scva.sc8820-map.msb025.pc121\tTC Up Nz\tSCVA / SC-8820 reference\tSFX\t25\t4\t120",
    "roland.scva.sc8820-map.msb025.pc126\tCar Horn\tSCVA / SC-8820 reference\tSFX\t25\t4\t125",
    "roland.scva.sc8820-map.msb025.pc127\tVoice Oou\tSCVA / SC-8820 reference\tSFX\t25\t4\t126",
    "roland.scva.sc8820-map.msb026.pc001\tPiano+Choir1\tSCVA / SC-8820 reference\tPiano\t26\t4\t0",
    "roland.scva.sc8820-map.msb026.pc005\tMellowRhodes\tSCVA / SC-8820 reference\tPiano\t26\t4\t4",
    "roland.scva.sc8820-map.msb026.pc017\tJUNO Organ\tSCVA / SC-8820 reference\tOrgan\t26\t4\t16",
    "roland.scva.sc8820-map.msb026.pc031\tDist Rtm GTR\tSCVA / SC-8820 reference\tGuitar\t26\t4\t30",
    "roland.scva.sc8820-map.msb026.pc040\tRND Bass\tSCVA / SC-8820 reference\tBass\t26\t4\t39",
    "roland.scva.sc8820-map.msb026.pc047\tSynthYangQin\tSCVA / SC-8820 reference\tStrings / Orchestra\t26\t4\t46",
    "roland.scva.sc8820-map.msb026.pc056\tIndustry Hit\tSCVA / SC-8820 reference\tEnsemble\t26\t4\t55",
    "roland.scva.sc8820-map.msb026.pc057\tWarm Tp.2\tSCVA / SC-8820 reference\tBrass\t26\t4\t56",
    "roland.scva.sc8820-map.msb026.pc062\tFat + Reed\tSCVA / SC-8820 reference\tBrass\t26\t4\t61",
    "roland.scva.sc8820-map.msb026.pc076\tTinWhtsle Or\tSCVA / SC-8820 reference\tPipe\t26\t4\t75",
    "roland.scva.sc8820-map.msb026.pc081\tJP8 PulseLd2\tSCVA / SC-8820 reference\tSynth Lead\t26\t4\t80",
    "roland.scva.sc8820-map.msb026.pc082\tOB Saw 1\tSCVA / SC-8820 reference\tSynth Lead\t26\t4\t81",
    "roland.scva.sc8820-map.msb026.pc085\tJP8000Fd Osc\tSCVA / SC-8820 reference\tSynth Lead\t26\t4\t84",
    "roland.scva.sc8820-map.msb026.pc102\tPour Magic\tSCVA / SC-8820 reference\tSynth SFX\t26\t4\t101",
    "roland.scva.sc8820-map.msb026.pc117\tPelegongan\tSCVA / SC-8820 reference\tPercussive\t26\t4\t116",
    "roland.scva.sc8820-map.msb026.pc120\tRev.Tom 3\tSCVA / SC-8820 reference\tPercussive\t26\t4\t119",
    "roland.scva.sc8820-map.msb026.pc121\tTC DownMt.Nz\tSCVA / SC-8820 reference\tSFX\t26\t4\t120",
    "roland.scva.sc8820-map.msb026.pc126\tBoeeeen\tSCVA / SC-8820 reference\tSFX\t26\t4\t125",
    "roland.scva.sc8820-map.msb026.pc127\tVoice Hie\tSCVA / SC-8820 reference\tSFX\t26\t4\t126",
    "roland.scva.sc8820-map.msb027.pc001\tPiano+Choir2\tSCVA / SC-8820 reference\tPiano\t27\t4\t0",
    "roland.scva.sc8820-map.msb027.pc017\tHybrid Organ\tSCVA / SC-8820 reference\tOrgan\t27\t4\t16",
    "roland.scva.sc8820-map.msb027.pc040\tWowMG Bass\tSCVA / SC-8820 reference\tBass\t27\t4\t39",
    "roland.scva.sc8820-map.msb027.pc056\tClap Hit\tSCVA / SC-8820 reference\tEnsemble\t27\t4\t55",
    "roland.scva.sc8820-map.msb027.pc057\tTwin Tp.\tSCVA / SC-8820 reference\tBrass\t27\t4\t56",
    "roland.scva.sc8820-map.msb027.pc081\tMG Reso. Pls\tSCVA / SC-8820 reference\tSynth Lead\t27\t4\t80",
    "roland.scva.sc8820-map.msb027.pc082\tOB Saw 2\tSCVA / SC-8820 reference\tSynth Lead\t27\t4\t81",
    "roland.scva.sc8820-map.msb027.pc102\tDancingDrill\tSCVA / SC-8820 reference\tSynth SFX\t27\t4\t101",
    "roland.scva.sc8820-map.msb027.pc117\tDholak 1\tSCVA / SC-8820 reference\tPercussive\t27\t4\t116",
    "roland.scva.sc8820-map.msb027.pc120\tRev.Tom 4\tSCVA / SC-8820 reference\tPercussive\t27\t4\t119",
    "roland.scva.sc8820-map.msb027.pc121\tTC UpMt.Nz\tSCVA / SC-8820 reference\tSFX\t27\t4\t120",
    "roland.scva.sc8820-map.msb027.pc126\tR.Crossing\tSCVA / SC-8820 reference\tSFX\t27\t4\t125",
    "roland.scva.sc8820-map.msb028.pc017\tVS Organ\tSCVA / SC-8820 reference\tOrgan\t28\t4\t16",
    "roland.scva.sc8820-map.msb028.pc040\tBubble Bass\tSCVA / SC-8820 reference\tBass\t28\t4\t39",
    "roland.scva.sc8820-map.msb028.pc081\tJP8 PulseLd3\tSCVA / SC-8820 reference\tSynth Lead\t28\t4\t80",
    "roland.scva.sc8820-map.msb028.pc082\tD-50 Saw\tSCVA / SC-8820 reference\tSynth Lead\t28\t4\t81",
    "roland.scva.sc8820-map.msb028.pc102\tDirty Stack\tSCVA / SC-8820 reference\tSynth SFX\t28\t4\t101",
    "roland.scva.sc8820-map.msb028.pc106\tOud+Strings\tSCVA / SC-8820 reference\tEthnic\t28\t4\t105",
    "roland.scva.sc8820-map.msb028.pc117\tDholak 2\tSCVA / SC-8820 reference\tPercussive\t28\t4\t116",
    "roland.scva.sc8820-map.msb028.pc121\tTC Down Nz\tSCVA / SC-8820 reference\tSFX\t28\t4\t120",
    "roland.scva.sc8820-map.msb028.pc126\tCompresser\tSCVA / SC-8820 reference\tSFX\t28\t4\t125",
    "roland.scva.sc8820-map.msb029.pc017\tDigi Church\tSCVA / SC-8820 reference\tOrgan\t29\t4\t16",
    "roland.scva.sc8820-map.msb029.pc040\tAttack Pulse\tSCVA / SC-8820 reference\tBass\t29\t4\t39",
    "roland.scva.sc8820-map.msb029.pc081\t260RingLead\tSCVA / SC-8820 reference\tSynth Lead\t29\t4\t80",
    "roland.scva.sc8820-map.msb029.pc082\tSH-101 Saw\tSCVA / SC-8820 reference\tSynth Lead\t29\t4\t81",
    "roland.scva.sc8820-map.msb029.pc102\tBig Blue\tSCVA / SC-8820 reference\tSynth SFX\t29\t4\t101",
    "roland.scva.sc8820-map.msb029.pc121\tDstGT.Up Nz\tSCVA / SC-8820 reference\tSFX\t29\t4\t120",
    "roland.scva.sc8820-map.msb029.pc126\tSword Boom!\tSCVA / SC-8820 reference\tSFX\t29\t4\t125",
    "roland.scva.sc8820-map.msb030.pc017\tJX-8P Organ\tSCVA / SC-8820 reference\tOrgan\t30\t4\t16",
    "roland.scva.sc8820-map.msb030.pc040\tSync Bass 2\tSCVA / SC-8820 reference\tBass\t30\t4\t39",
    "roland.scva.sc8820-map.msb030.pc081\t303DistLead\tSCVA / SC-8820 reference\tSynth Lead\t30\t4\t80",
    "roland.scva.sc8820-map.msb030.pc082\tCS Saw\tSCVA / SC-8820 reference\tSynth Lead\t30\t4\t81",
    "roland.scva.sc8820-map.msb030.pc102\tStatic Hit\tSCVA / SC-8820 reference\tSynth SFX\t30\t4\t101",
    "roland.scva.sc8820-map.msb030.pc121\tDstGT.DwnNz1\tSCVA / SC-8820 reference\tSFX\t30\t4\t120",
    "roland.scva.sc8820-map.msb030.pc126\tSword Cross\tSCVA / SC-8820 reference\tSFX\t30\t4\t125",
    "roland.scva.sc8820-map.msb031.pc017\tFM Organ\tSCVA / SC-8820 reference\tOrgan\t31\t4\t16",
    "roland.scva.sc8820-map.msb031.pc040\tPulse Mix Bs\tSCVA / SC-8820 reference\tBass\t31\t4\t39",
    "roland.scva.sc8820-map.msb031.pc081\tJP8000DistLd\tSCVA / SC-8820 reference\tSynth Lead\t31\t4\t80",
    "roland.scva.sc8820-map.msb031.pc082\tMG Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t31\t4\t81",
    "roland.scva.sc8820-map.msb031.pc102\tAtl.Mod.FX\tSCVA / SC-8820 reference\tSynth SFX\t31\t4\t101",
    "roland.scva.sc8820-map.msb031.pc121\tDstGT.DwnNz2\tSCVA / SC-8820 reference\tSFX\t31\t4\t120",
    "roland.scva.sc8820-map.msb031.pc126\tStab! 1\tSCVA / SC-8820 reference\tSFX\t31\t4\t125",
    "roland.scva.sc8820-map.msb032.pc006\tEP Phase\tSCVA / SC-8820 reference\tPiano\t32\t4\t5",
    "roland.scva.sc8820-map.msb032.pc007\tSynth Harpsi\tSCVA / SC-8820 reference\tPiano\t32\t4\t6",
    "roland.scva.sc8820-map.msb032.pc008\tAnalog Clav.\tSCVA / SC-8820 reference\tPiano\t32\t4\t7",
    "roland.scva.sc8820-map.msb032.pc017\t70's E.Organ\tSCVA / SC-8820 reference\tOrgan\t32\t4\t16",
    "roland.scva.sc8820-map.msb032.pc018\tPerc. Organ\tSCVA / SC-8820 reference\tOrgan\t32\t4\t17",
    "roland.scva.sc8820-map.msb032.pc020\tTrem.Flute\tSCVA / SC-8820 reference\tOrgan\t32\t4\t19",
    "roland.scva.sc8820-map.msb032.pc025\tNylon Gt.2\tSCVA / SC-8820 reference\tGuitar\t32\t4\t24",
    "roland.scva.sc8820-map.msb032.pc026\tSteel Gt.2\tSCVA / SC-8820 reference\tGuitar\t32\t4\t25",
    "roland.scva.sc8820-map.msb032.pc039\tHit&Saw Bass\tSCVA / SC-8820 reference\tBass\t32\t4\t38",
    "roland.scva.sc8820-map.msb032.pc040\tMG Dist Bass\tSCVA / SC-8820 reference\tBass\t32\t4\t39",
    "roland.scva.sc8820-map.msb032.pc049\tOct Strings1\tSCVA / SC-8820 reference\tEnsemble\t32\t4\t48",
    "roland.scva.sc8820-map.msb032.pc053\tChorus Aahs\tSCVA / SC-8820 reference\tEnsemble\t32\t4\t52",
    "roland.scva.sc8820-map.msb032.pc054\tVoiceWah Mal\tSCVA / SC-8820 reference\tEnsemble\t32\t4\t53",
    "roland.scva.sc8820-map.msb032.pc057\tSyn. Trumpet\tSCVA / SC-8820 reference\tBrass\t32\t4\t56",
    "roland.scva.sc8820-map.msb032.pc062\tOrch Brass\tSCVA / SC-8820 reference\tBrass\t32\t4\t61",
    "roland.scva.sc8820-map.msb032.pc081\tHipHop SinLd\tSCVA / SC-8820 reference\tSynth Lead\t32\t4\t80",
    "roland.scva.sc8820-map.msb032.pc082\tOB Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t32\t4\t81",
    "roland.scva.sc8820-map.msb032.pc102\tAcid Copter\tSCVA / SC-8820 reference\tSynth SFX\t32\t4\t101",
    "roland.scva.sc8820-map.msb032.pc106\tPi Pa\tSCVA / SC-8820 reference\tEthnic\t32\t4\t105",
    "roland.scva.sc8820-map.msb032.pc112\tSuona 1\tSCVA / SC-8820 reference\tEthnic\t32\t4\t111",
    "roland.scva.sc8820-map.msb032.pc113\tJngl Crash\tSCVA / SC-8820 reference\tPercussive\t32\t4\t112",
    "roland.scva.sc8820-map.msb032.pc116\t909 HandClap\tSCVA / SC-8820 reference\tPercussive\t32\t4\t115",
    "roland.scva.sc8820-map.msb032.pc117\tJngl BD Roll\tSCVA / SC-8820 reference\tPercussive\t32\t4\t116",
    "roland.scva.sc8820-map.msb032.pc121\tDstGT.MuteNz\tSCVA / SC-8820 reference\tSFX\t32\t4\t120",
    "roland.scva.sc8820-map.msb032.pc126\tStab! 2\tSCVA / SC-8820 reference\tSFX\t32\t4\t125",
    "roland.scva.sc8820-map.msb033.pc008\tJP8 Clav. 1\tSCVA / SC-8820 reference\tPiano\t33\t4\t7",
    "roland.scva.sc8820-map.msb033.pc017\tEven Bar\tSCVA / SC-8820 reference\tOrgan\t33\t4\t16",
    "roland.scva.sc8820-map.msb033.pc018\tPerc.Organ 2\tSCVA / SC-8820 reference\tOrgan\t33\t4\t17",
    "roland.scva.sc8820-map.msb033.pc020\tTheater Org.\tSCVA / SC-8820 reference\tOrgan\t33\t4\t19",
    "roland.scva.sc8820-map.msb033.pc026\tSteel + Body\tSCVA / SC-8820 reference\tGuitar\t33\t4\t25",
    "roland.scva.sc8820-map.msb033.pc039\tRing Bass\tSCVA / SC-8820 reference\tBass\t33\t4\t38",
    "roland.scva.sc8820-map.msb033.pc040\tSeq Bass 2\tSCVA / SC-8820 reference\tBass\t33\t4\t39",
    "roland.scva.sc8820-map.msb033.pc049\tOct Strings2\tSCVA / SC-8820 reference\tEnsemble\t33\t4\t48",
    "roland.scva.sc8820-map.msb033.pc053\tMale Aah+Str\tSCVA / SC-8820 reference\tEnsemble\t33\t4\t52",
    "roland.scva.sc8820-map.msb033.pc054\tChorusWahMal\tSCVA / SC-8820 reference\tEnsemble\t33\t4\t53",
    "roland.scva.sc8820-map.msb033.pc062\tOrch Brass 2\tSCVA / SC-8820 reference\tBrass\t33\t4\t61",
    "roland.scva.sc8820-map.msb033.pc081\tHipHop SqrLd\tSCVA / SC-8820 reference\tSynth Lead\t33\t4\t80",
    "roland.scva.sc8820-map.msb033.pc082\tP5 Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t33\t4\t81",
    "roland.scva.sc8820-map.msb033.pc112\tSuona 2\tSCVA / SC-8820 reference\tEthnic\t33\t4\t111",
    "roland.scva.sc8820-map.msb034.pc018\tPerc.Organ 3\tSCVA / SC-8820 reference\tOrgan\t34\t4\t17",
    "roland.scva.sc8820-map.msb034.pc039\tAtkSineBass\tSCVA / SC-8820 reference\tBass\t34\t4\t38",
    "roland.scva.sc8820-map.msb034.pc040\t3rd Bass\tSCVA / SC-8820 reference\tBass\t34\t4\t39",
    "roland.scva.sc8820-map.msb034.pc049\tContraBsSect\tSCVA / SC-8820 reference\tEnsemble\t34\t4\t48",
    "roland.scva.sc8820-map.msb034.pc054\tVoiceWoh Mal\tSCVA / SC-8820 reference\tEnsemble\t34\t4\t53",
    "roland.scva.sc8820-map.msb034.pc081\tHipHop PlsLd\tSCVA / SC-8820 reference\tSynth Lead\t34\t4\t80",
    "roland.scva.sc8820-map.msb034.pc082\tMG unison\tSCVA / SC-8820 reference\tSynth Lead\t34\t4\t81",
    "roland.scva.sc8820-map.msb034.pc121\tGt.StrokeNz5\tSCVA / SC-8820 reference\tSFX\t34\t4\t120",
    "roland.scva.sc8820-map.msb035.pc008\tJP8 Clav. 2\tSCVA / SC-8820 reference\tPiano\t35\t4\t7",
    "roland.scva.sc8820-map.msb035.pc018\tPerc.Organ 4\tSCVA / SC-8820 reference\tOrgan\t35\t4\t17",
    "roland.scva.sc8820-map.msb035.pc039\tOB sine Bass\tSCVA / SC-8820 reference\tBass\t35\t4\t38",
    "roland.scva.sc8820-map.msb035.pc040\tMG Oct Bass\tSCVA / SC-8820 reference\tBass\t35\t4\t39",
    "roland.scva.sc8820-map.msb035.pc054\tChorusWohMal\tSCVA / SC-8820 reference\tEnsemble\t35\t4\t53",
    "roland.scva.sc8820-map.msb035.pc062\tSt.FatPopBrs\tSCVA / SC-8820 reference\tBrass\t35\t4\t61",
    "roland.scva.sc8820-map.msb035.pc081\tFlux Pulse\tSCVA / SC-8820 reference\tSynth Lead\t35\t4\t80",
    "roland.scva.sc8820-map.msb035.pc082\tOct Saw Lead\tSCVA / SC-8820 reference\tSynth Lead\t35\t4\t81",
    "roland.scva.sc8820-map.msb035.pc121\tStlGt.SldNz1\tSCVA / SC-8820 reference\tSFX\t35\t4\t120",
    "roland.scva.sc8820-map.msb036.pc008\tSynRingClav.\tSCVA / SC-8820 reference\tPiano\t36\t4\t7",
    "roland.scva.sc8820-map.msb036.pc039\tAuxiliary Bs\tSCVA / SC-8820 reference\tBass\t36\t4\t38",
    "roland.scva.sc8820-map.msb036.pc040\tSlowEnvBass\tSCVA / SC-8820 reference\tBass\t36\t4\t39",
    "roland.scva.sc8820-map.msb036.pc054\tVoiceAah Mal\tSCVA / SC-8820 reference\tEnsemble\t36\t4\t53",
    "roland.scva.sc8820-map.msb036.pc062\tSt.Orch Brs\tSCVA / SC-8820 reference\tBrass\t36\t4\t61",
    "roland.scva.sc8820-map.msb036.pc082\tNatural Lead\tSCVA / SC-8820 reference\tSynth Lead\t36\t4\t81",
    "roland.scva.sc8820-map.msb036.pc121\tStlGt.SldNz2\tSCVA / SC-8820 reference\tSFX\t36\t4\t120",
    "roland.scva.sc8820-map.msb037.pc008\tSynDistClav.\tSCVA / SC-8820 reference\tPiano\t37\t4\t7",
    "roland.scva.sc8820-map.msb037.pc040\tMild Bass\tSCVA / SC-8820 reference\tBass\t37\t4\t39",
    "roland.scva.sc8820-map.msb037.pc054\tVoiceOoh Mal\tSCVA / SC-8820 reference\tEnsemble\t37\t4\t53",
    "roland.scva.sc8820-map.msb037.pc062\tSt.Orch Brs2\tSCVA / SC-8820 reference\tBrass\t37\t4\t61",
    "roland.scva.sc8820-map.msb037.pc121\tStlGt.SldNz3\tSCVA / SC-8820 reference\tSFX\t37\t4\t120",
    "roland.scva.sc8820-map.msb038.pc008\tJP8000 Clav.\tSCVA / SC-8820 reference\tPiano\t38\t4\t7",
    "roland.scva.sc8820-map.msb038.pc040\tDistEnvBass\tSCVA / SC-8820 reference\tBass\t38\t4\t39",
    "roland.scva.sc8820-map.msb038.pc062\tSt.Orch Brs3\tSCVA / SC-8820 reference\tBrass\t38\t4\t61",
    "roland.scva.sc8820-map.msb038.pc121\tStlGt.SldNz4\tSCVA / SC-8820 reference\tSFX\t38\t4\t120",
    "roland.scva.sc8820-map.msb039.pc008\tPulse Clav\tSCVA / SC-8820 reference\tPiano\t39\t4\t7",
    "roland.scva.sc8820-map.msb039.pc040\tMG LightBass\tSCVA / SC-8820 reference\tBass\t39\t4\t39",
    "roland.scva.sc8820-map.msb039.pc121\tGt.StrokeNz1\tSCVA / SC-8820 reference\tSFX\t39\t4\t120",
    "roland.scva.sc8820-map.msb040.pc017\tOrgan Bass\tSCVA / SC-8820 reference\tOrgan\t40\t4\t16",
    "roland.scva.sc8820-map.msb040.pc025\tLequint Gt.\tSCVA / SC-8820 reference\tGuitar\t40\t4\t24",
    "roland.scva.sc8820-map.msb040.pc039\t303SqDistBs\tSCVA / SC-8820 reference\tBass\t40\t4\t38",
    "roland.scva.sc8820-map.msb040.pc040\tDistSynBass\tSCVA / SC-8820 reference\tBass\t40\t4\t39",
    "roland.scva.sc8820-map.msb040.pc049\t60s Strings\tSCVA / SC-8820 reference\tEnsemble\t40\t4\t48",
    "roland.scva.sc8820-map.msb040.pc054\tHumming\tSCVA / SC-8820 reference\tEnsemble\t40\t4\t53",
    "roland.scva.sc8820-map.msb040.pc082\tSequenceSaw1\tSCVA / SC-8820 reference\tSynth Lead\t40\t4\t81",
    "roland.scva.sc8820-map.msb040.pc113\tCrash Menu\tSCVA / SC-8820 reference\tPercussive\t40\t4\t112",
    "roland.scva.sc8820-map.msb040.pc116\tHandClapMenu\tSCVA / SC-8820 reference\tPercussive\t40\t4\t115",
    "roland.scva.sc8820-map.msb040.pc117\tKick Menu 1\tSCVA / SC-8820 reference\tPercussive\t40\t4\t116",
    "roland.scva.sc8820-map.msb040.pc118\tSD Menu 1\tSCVA / SC-8820 reference\tPercussive\t40\t4\t117",
    "roland.scva.sc8820-map.msb040.pc120\tRev.SD Menu1\tSCVA / SC-8820 reference\tPercussive\t40\t4\t119",
    "roland.scva.sc8820-map.msb040.pc121\tGt.StrokeNz2\tSCVA / SC-8820 reference\tSFX\t40\t4\t120",
    "roland.scva.sc8820-map.msb041.pc039\t303SqDistBs2\tSCVA / SC-8820 reference\tBass\t41\t4\t38",
    "roland.scva.sc8820-map.msb041.pc040\tRise Bass\tSCVA / SC-8820 reference\tBass\t41\t4\t39",
    "roland.scva.sc8820-map.msb041.pc082\tSequenceSaw2\tSCVA / SC-8820 reference\tSynth Lead\t41\t4\t81",
    "roland.scva.sc8820-map.msb041.pc113\tRideCym Menu\tSCVA / SC-8820 reference\tPercussive\t41\t4\t112",
    "roland.scva.sc8820-map.msb041.pc117\tKick Menu 2\tSCVA / SC-8820 reference\tPercussive\t41\t4\t116",
    "roland.scva.sc8820-map.msb041.pc118\tSD Menu 2\tSCVA / SC-8820 reference\tPercussive\t41\t4\t117",
    "roland.scva.sc8820-map.msb041.pc120\tRev.SD Menu2\tSCVA / SC-8820 reference\tPercussive\t41\t4\t119",
    "roland.scva.sc8820-map.msb041.pc121\tGt.StrokeNz3\tSCVA / SC-8820 reference\tSFX\t41\t4\t120",
    "roland.scva.sc8820-map.msb042.pc039\t303SqDistBs3\tSCVA / SC-8820 reference\tBass\t42\t4\t38",
    "roland.scva.sc8820-map.msb042.pc040\tCyber Bass\tSCVA / SC-8820 reference\tBass\t42\t4\t39",
    "roland.scva.sc8820-map.msb042.pc082\tReso Saw\tSCVA / SC-8820 reference\tSynth Lead\t42\t4\t81",
    "roland.scva.sc8820-map.msb042.pc113\tRideBellMenu\tSCVA / SC-8820 reference\tPercussive\t42\t4\t112",
    "roland.scva.sc8820-map.msb042.pc117\tKick Menu 3\tSCVA / SC-8820 reference\tPercussive\t42\t4\t116",
    "roland.scva.sc8820-map.msb042.pc118\tSD Menu 3\tSCVA / SC-8820 reference\tPercussive\t42\t4\t117",
    "roland.scva.sc8820-map.msb042.pc120\tRev.SD Menu3\tSCVA / SC-8820 reference\tPercussive\t42\t4\t119",
    "roland.scva.sc8820-map.msb042.pc121\tGt.StrokeNz4\tSCVA / SC-8820 reference\tSFX\t42\t4\t120",
    "roland.scva.sc8820-map.msb043.pc039\t303Sqr.Rev\tSCVA / SC-8820 reference\tBass\t43\t4\t38",
    "roland.scva.sc8820-map.msb043.pc082\tCheese Saw 1\tSCVA / SC-8820 reference\tSynth Lead\t43\t4\t81",
    "roland.scva.sc8820-map.msb043.pc117\tKick Menu 4\tSCVA / SC-8820 reference\tPercussive\t43\t4\t116",
    "roland.scva.sc8820-map.msb043.pc118\tSD Menu 4\tSCVA / SC-8820 reference\tPercussive\t43\t4\t117",
    "roland.scva.sc8820-map.msb043.pc120\tRev.BD Menu1\tSCVA / SC-8820 reference\tPercussive\t43\t4\t119",
    "roland.scva.sc8820-map.msb044.pc039\tTeeBee\tSCVA / SC-8820 reference\tBass\t44\t4\t38",
    "roland.scva.sc8820-map.msb044.pc082\tCheese Saw 2\tSCVA / SC-8820 reference\tSynth Lead\t44\t4\t81",
    "roland.scva.sc8820-map.msb044.pc118\tSD Menu 5\tSCVA / SC-8820 reference\tPercussive\t44\t4\t117",
    "roland.scva.sc8820-map.msb044.pc120\tRev.BD Menu2\tSCVA / SC-8820 reference\tPercussive\t44\t4\t119",
    "roland.scva.sc8820-map.msb045.pc082\tRhythmic Saw\tSCVA / SC-8820 reference\tSynth Lead\t45\t4\t81",
    "roland.scva.sc8820-map.msb045.pc120\tRev.BD Menu3\tSCVA / SC-8820 reference\tPercussive\t45\t4\t119",
    "roland.scva.sc8820-map.msb046.pc082\tSequencedSaw\tSCVA / SC-8820 reference\tSynth Lead\t46\t4\t81",
    "roland.scva.sc8820-map.msb046.pc120\tRev.ClapMenu\tSCVA / SC-8820 reference\tPercussive\t46\t4\t119",
    "roland.scva.sc8820-map.msb047.pc082\tTechno Saw\tSCVA / SC-8820 reference\tSynth Lead\t47\t4\t81",
    "roland.scva.sc8820-map.msb048.pc017\t5th Organ\tSCVA / SC-8820 reference\tOrgan\t48\t4\t16",
    "roland.sc55.native-map.msb000.pc001\tPiano 1\tSC-55\tPiano\t0\t5\t0",
    "roland.sc55.native-map.msb000.pc002\tPiano 2\tSC-55\tPiano\t0\t5\t1",
    "roland.sc55.native-map.msb000.pc003\tPiano 3\tSC-55\tPiano\t0\t5\t2",
    "roland.sc55.native-map.msb000.pc004\tHonky-tonk\tSC-55\tPiano\t0\t5\t3",
    "roland.sc55.native-map.msb000.pc005\tE.Piano 1\tSC-55\tPiano\t0\t5\t4",
    "roland.sc55.native-map.msb000.pc006\tE.Piano 2\tSC-55\tPiano\t0\t5\t5",
    "roland.sc55.native-map.msb000.pc007\tHarpsichord\tSC-55\tPiano\t0\t5\t6",
    "roland.sc55.native-map.msb000.pc008\tClav.\tSC-55\tPiano\t0\t5\t7",
    "roland.sc55.native-map.msb000.pc009\tCelesta\tSC-55\tChromatic Percussion\t0\t5\t8",
    "roland.sc55.native-map.msb000.pc010\tGlockenspiel\tSC-55\tChromatic Percussion\t0\t5\t9",
    "roland.sc55.native-map.msb000.pc011\tMusic Box\tSC-55\tChromatic Percussion\t0\t5\t10",
    "roland.sc55.native-map.msb000.pc012\tVibraphone\tSC-55\tChromatic Percussion\t0\t5\t11",
    "roland.sc55.native-map.msb000.pc013\tMarimba\tSC-55\tChromatic Percussion\t0\t5\t12",
    "roland.sc55.native-map.msb000.pc014\tXylophone\tSC-55\tChromatic Percussion\t0\t5\t13",
    "roland.sc55.native-map.msb000.pc015\tTubular-bell\tSC-55\tChromatic Percussion\t0\t5\t14",
    "roland.sc55.native-map.msb000.pc016\tSantur\tSC-55\tChromatic Percussion\t0\t5\t15",
    "roland.sc55.native-map.msb000.pc017\tOrgan 1\tSC-55\tOrgan\t0\t5\t16",
    "roland.sc55.native-map.msb000.pc018\tOrgan 2\tSC-55\tOrgan\t0\t5\t17",
    "roland.sc55.native-map.msb000.pc019\tOrgan 3\tSC-55\tOrgan\t0\t5\t18",
    "roland.sc55.native-map.msb000.pc020\tChurch Org.1\tSC-55\tOrgan\t0\t5\t19",
    "roland.sc55.native-map.msb000.pc021\tReed Organ\tSC-55\tOrgan\t0\t5\t20",
    "roland.sc55.native-map.msb000.pc022\tAccordion Fr\tSC-55\tOrgan\t0\t5\t21",
    "roland.sc55.native-map.msb000.pc023\tHarmonica\tSC-55\tOrgan\t0\t5\t22",
    "roland.sc55.native-map.msb000.pc024\tBandneon\tSC-55\tOrgan\t0\t5\t23",
    "roland.sc55.native-map.msb000.pc025\tNylon-str.Gt\tSC-55\tGuitar\t0\t5\t24",
    "roland.sc55.native-map.msb000.pc026\tSteel-str.Gt\tSC-55\tGuitar\t0\t5\t25",
    "roland.sc55.native-map.msb000.pc027\tJazz Gt.\tSC-55\tGuitar\t0\t5\t26",
    "roland.sc55.native-map.msb000.pc028\tClean Gt.\tSC-55\tGuitar\t0\t5\t27",
    "roland.sc55.native-map.msb000.pc029\tMuted Gt.\tSC-55\tGuitar\t0\t5\t28",
    "roland.sc55.native-map.msb000.pc030\tOverdrive Gt\tSC-55\tGuitar\t0\t5\t29",
    "roland.sc55.native-map.msb000.pc031\tDistortionGt\tSC-55\tGuitar\t0\t5\t30",
    "roland.sc55.native-map.msb000.pc032\tGt.Harmonics\tSC-55\tGuitar\t0\t5\t31",
    "roland.sc55.native-map.msb000.pc033\tAcoustic Bs.\tSC-55\tBass\t0\t5\t32",
    "roland.sc55.native-map.msb000.pc034\tFingered Bs.\tSC-55\tBass\t0\t5\t33",
    "roland.sc55.native-map.msb000.pc035\tPicked Bs.\tSC-55\tBass\t0\t5\t34",
    "roland.sc55.native-map.msb000.pc036\tFretless Bs.\tSC-55\tBass\t0\t5\t35",
    "roland.sc55.native-map.msb000.pc037\tSlap Bass 1\tSC-55\tBass\t0\t5\t36",
    "roland.sc55.native-map.msb000.pc038\tSlap Bass 2\tSC-55\tBass\t0\t5\t37",
    "roland.sc55.native-map.msb000.pc039\tSynth Bass 1\tSC-55\tBass\t0\t5\t38",
    "roland.sc55.native-map.msb000.pc040\tSynth Bass 2\tSC-55\tBass\t0\t5\t39",
    "roland.sc55.native-map.msb000.pc041\tViolin\tSC-55\tStrings / Orchestra\t0\t5\t40",
    "roland.sc55.native-map.msb000.pc042\tViola\tSC-55\tStrings / Orchestra\t0\t5\t41",
    "roland.sc55.native-map.msb000.pc043\tCello\tSC-55\tStrings / Orchestra\t0\t5\t42",
    "roland.sc55.native-map.msb000.pc044\tContrabass\tSC-55\tStrings / Orchestra\t0\t5\t43",
    "roland.sc55.native-map.msb000.pc045\tTremolo Str\tSC-55\tStrings / Orchestra\t0\t5\t44",
    "roland.sc55.native-map.msb000.pc046\tPizzicatoStr\tSC-55\tStrings / Orchestra\t0\t5\t45",
    "roland.sc55.native-map.msb000.pc047\tHarp\tSC-55\tStrings / Orchestra\t0\t5\t46",
    "roland.sc55.native-map.msb000.pc048\tTimpani\tSC-55\tStrings / Orchestra\t0\t5\t47",
    "roland.sc55.native-map.msb000.pc049\tStrings\tSC-55\tEnsemble\t0\t5\t48",
    "roland.sc55.native-map.msb000.pc050\tSlow Strings\tSC-55\tEnsemble\t0\t5\t49",
    "roland.sc55.native-map.msb000.pc051\tSyn.Strings1\tSC-55\tEnsemble\t0\t5\t50",
    "roland.sc55.native-map.msb000.pc052\tSyn.Strings2\tSC-55\tEnsemble\t0\t5\t51",
    "roland.sc55.native-map.msb000.pc053\tChoir Aahs\tSC-55\tEnsemble\t0\t5\t52",
    "roland.sc55.native-map.msb000.pc054\tVoice Oohs\tSC-55\tEnsemble\t0\t5\t53",
    "roland.sc55.native-map.msb000.pc055\tSynVox\tSC-55\tEnsemble\t0\t5\t54",
    "roland.sc55.native-map.msb000.pc056\tOrchestraHit\tSC-55\tEnsemble\t0\t5\t55",
    "roland.sc55.native-map.msb000.pc057\tTrumpet\tSC-55\tBrass\t0\t5\t56",
    "roland.sc55.native-map.msb000.pc058\tTrombone\tSC-55\tBrass\t0\t5\t57",
    "roland.sc55.native-map.msb000.pc059\tTuba\tSC-55\tBrass\t0\t5\t58",
    "roland.sc55.native-map.msb000.pc060\tMutedTrumpet\tSC-55\tBrass\t0\t5\t59",
    "roland.sc55.native-map.msb000.pc061\tFrench Horn\tSC-55\tBrass\t0\t5\t60",
    "roland.sc55.native-map.msb000.pc062\tBrass 1\tSC-55\tBrass\t0\t5\t61",
    "roland.sc55.native-map.msb000.pc063\tSynth Brass1\tSC-55\tBrass\t0\t5\t62",
    "roland.sc55.native-map.msb000.pc064\tSynth Brass2\tSC-55\tBrass\t0\t5\t63",
    "roland.sc55.native-map.msb000.pc065\tSoprano Sax\tSC-55\tReed\t0\t5\t64",
    "roland.sc55.native-map.msb000.pc066\tAlto Sax\tSC-55\tReed\t0\t5\t65",
    "roland.sc55.native-map.msb000.pc067\tTenor Sax\tSC-55\tReed\t0\t5\t66",
    "roland.sc55.native-map.msb000.pc068\tBaritone Sax\tSC-55\tReed\t0\t5\t67",
    "roland.sc55.native-map.msb000.pc069\tOboe\tSC-55\tReed\t0\t5\t68",
    "roland.sc55.native-map.msb000.pc070\tEnglish Horn\tSC-55\tReed\t0\t5\t69",
    "roland.sc55.native-map.msb000.pc071\tBassoon\tSC-55\tReed\t0\t5\t70",
    "roland.sc55.native-map.msb000.pc072\tClarinet\tSC-55\tReed\t0\t5\t71",
    "roland.sc55.native-map.msb000.pc073\tPiccolo\tSC-55\tPipe\t0\t5\t72",
    "roland.sc55.native-map.msb000.pc074\tFlute\tSC-55\tPipe\t0\t5\t73",
    "roland.sc55.native-map.msb000.pc075\tRecorder\tSC-55\tPipe\t0\t5\t74",
    "roland.sc55.native-map.msb000.pc076\tPan Flute\tSC-55\tPipe\t0\t5\t75",
    "roland.sc55.native-map.msb000.pc077\tBottle Blow\tSC-55\tPipe\t0\t5\t76",
    "roland.sc55.native-map.msb000.pc078\tShakuhachi\tSC-55\tPipe\t0\t5\t77",
    "roland.sc55.native-map.msb000.pc079\tWhistle\tSC-55\tPipe\t0\t5\t78",
    "roland.sc55.native-map.msb000.pc080\tOcarina\tSC-55\tPipe\t0\t5\t79",
    "roland.sc55.native-map.msb000.pc081\tSquare Wave\tSC-55\tSynth Lead\t0\t5\t80",
    "roland.sc55.native-map.msb000.pc082\tSaw Wave\tSC-55\tSynth Lead\t0\t5\t81",
    "roland.sc55.native-map.msb000.pc083\tSyn.Calliope\tSC-55\tSynth Lead\t0\t5\t82",
    "roland.sc55.native-map.msb000.pc084\tChiffer Lead\tSC-55\tSynth Lead\t0\t5\t83",
    "roland.sc55.native-map.msb000.pc085\tCharang\tSC-55\tSynth Lead\t0\t5\t84",
    "roland.sc55.native-map.msb000.pc086\tSolo Vox\tSC-55\tSynth Lead\t0\t5\t85",
    "roland.sc55.native-map.msb000.pc087\t5th Saw Wave\tSC-55\tSynth Lead\t0\t5\t86",
    "roland.sc55.native-map.msb000.pc088\tBass & Lead\tSC-55\tSynth Lead\t0\t5\t87",
    "roland.sc55.native-map.msb000.pc089\tFantasia\tSC-55\tSynth Pad\t0\t5\t88",
    "roland.sc55.native-map.msb000.pc090\tWarm Pad\tSC-55\tSynth Pad\t0\t5\t89",
    "roland.sc55.native-map.msb000.pc091\tPolysynth\tSC-55\tSynth Pad\t0\t5\t90",
    "roland.sc55.native-map.msb000.pc092\tSpace Voice\tSC-55\tSynth Pad\t0\t5\t91",
    "roland.sc55.native-map.msb000.pc093\tBowed Glass\tSC-55\tSynth Pad\t0\t5\t92",
    "roland.sc55.native-map.msb000.pc094\tMetal Pad\tSC-55\tSynth Pad\t0\t5\t93",
    "roland.sc55.native-map.msb000.pc095\tHalo Pad\tSC-55\tSynth Pad\t0\t5\t94",
    "roland.sc55.native-map.msb000.pc096\tSweep Pad\tSC-55\tSynth Pad\t0\t5\t95",
    "roland.sc55.native-map.msb000.pc097\tIce Rain\tSC-55\tSynth SFX\t0\t5\t96",
    "roland.sc55.native-map.msb000.pc098\tSoundtrack\tSC-55\tSynth SFX\t0\t5\t97",
    "roland.sc55.native-map.msb000.pc099\tCrystal\tSC-55\tSynth SFX\t0\t5\t98",
    "roland.sc55.native-map.msb000.pc100\tAtmosphere\tSC-55\tSynth SFX\t0\t5\t99",
    "roland.sc55.native-map.msb000.pc101\tBrightness\tSC-55\tSynth SFX\t0\t5\t100",
    "roland.sc55.native-map.msb000.pc102\tGoblin\tSC-55\tSynth SFX\t0\t5\t101",
    "roland.sc55.native-map.msb000.pc103\tEcho Drops\tSC-55\tSynth SFX\t0\t5\t102",
    "roland.sc55.native-map.msb000.pc104\tStar Theme\tSC-55\tSynth SFX\t0\t5\t103",
    "roland.sc55.native-map.msb000.pc105\tSitar\tSC-55\tEthnic\t0\t5\t104",
    "roland.sc55.native-map.msb000.pc106\tBanjo\tSC-55\tEthnic\t0\t5\t105",
    "roland.sc55.native-map.msb000.pc107\tShamisen\tSC-55\tEthnic\t0\t5\t106",
    "roland.sc55.native-map.msb000.pc108\tKoto\tSC-55\tEthnic\t0\t5\t107",
    "roland.sc55.native-map.msb000.pc109\tKalimba\tSC-55\tEthnic\t0\t5\t108",
    "roland.sc55.native-map.msb000.pc110\tBag Pipe\tSC-55\tEthnic\t0\t5\t109",
    "roland.sc55.native-map.msb000.pc111\tFiddle\tSC-55\tEthnic\t0\t5\t110",
    "roland.sc55.native-map.msb000.pc112\tShannai\tSC-55\tEthnic\t0\t5\t111",
    "roland.sc55.native-map.msb000.pc113\tTinkle Bell\tSC-55\tPercussive\t0\t5\t112",
    "roland.sc55.native-map.msb000.pc114\tAgogo\tSC-55\tPercussive\t0\t5\t113",
    "roland.sc55.native-map.msb000.pc115\tSteel Drums\tSC-55\tPercussive\t0\t5\t114",
    "roland.sc55.native-map.msb000.pc116\tWoodblock\tSC-55\tPercussive\t0\t5\t115",
    "roland.sc55.native-map.msb000.pc117\tTaiko\tSC-55\tPercussive\t0\t5\t116",
    "roland.sc55.native-map.msb000.pc118\tMelo. Tom 1\tSC-55\tPercussive\t0\t5\t117",
    "roland.sc55.native-map.msb000.pc119\tSynth Drum\tSC-55\tPercussive\t0\t5\t118",
    "roland.sc55.native-map.msb000.pc120\tReverse Cym.\tSC-55\tPercussive\t0\t5\t119",
    "roland.sc55.native-map.msb000.pc121\tGt.FretNoise\tSC-55\tSFX\t0\t5\t120",
    "roland.sc55.native-map.msb000.pc122\tBreath Noise\tSC-55\tSFX\t0\t5\t121",
    "roland.sc55.native-map.msb000.pc123\tSeashore\tSC-55\tSFX\t0\t5\t122",
    "roland.sc55.native-map.msb000.pc124\tBird\tSC-55\tSFX\t0\t5\t123",
    "roland.sc55.native-map.msb000.pc125\tTelephone 1\tSC-55\tSFX\t0\t5\t124",
    "roland.sc55.native-map.msb000.pc126\tHelicopter\tSC-55\tSFX\t0\t5\t125",
    "roland.sc55.native-map.msb000.pc127\tApplause\tSC-55\tSFX\t0\t5\t126",
    "roland.sc55.native-map.msb000.pc128\tGun Shot\tSC-55\tSFX\t0\t5\t127",
    "roland.sc55.native-map.msb001.pc121\tGt.Cut Noise\tSC-55\tSFX\t1\t5\t120",
    "roland.sc55.native-map.msb001.pc122\tFl.Key Click\tSC-55\tSFX\t1\t5\t121",
    "roland.sc55.native-map.msb001.pc123\tRain\tSC-55\tSFX\t1\t5\t122",
    "roland.sc55.native-map.msb001.pc124\tDog\tSC-55\tSFX\t1\t5\t123",
    "roland.sc55.native-map.msb001.pc125\tTelephone 2\tSC-55\tSFX\t1\t5\t124",
    "roland.sc55.native-map.msb001.pc126\tCar-Engine\tSC-55\tSFX\t1\t5\t125",
    "roland.sc55.native-map.msb001.pc127\tLaughing\tSC-55\tSFX\t1\t5\t126",
    "roland.sc55.native-map.msb001.pc128\tMachine Gun\tSC-55\tSFX\t1\t5\t127",
    "roland.sc55.native-map.msb002.pc121\tString Slap\tSC-55\tSFX\t2\t5\t120",
    "roland.sc55.native-map.msb002.pc123\tThunder\tSC-55\tSFX\t2\t5\t122",
    "roland.sc55.native-map.msb002.pc124\tHorse-Gallop\tSC-55\tSFX\t2\t5\t123",
    "roland.sc55.native-map.msb002.pc125\tDoorCreaking\tSC-55\tSFX\t2\t5\t124",
    "roland.sc55.native-map.msb002.pc126\tCar-Stop\tSC-55\tSFX\t2\t5\t125",
    "roland.sc55.native-map.msb002.pc127\tScreaming\tSC-55\tSFX\t2\t5\t126",
    "roland.sc55.native-map.msb002.pc128\tLasergun\tSC-55\tSFX\t2\t5\t127",
    "roland.sc55.native-map.msb003.pc123\tWind\tSC-55\tSFX\t3\t5\t122",
    "roland.sc55.native-map.msb003.pc125\tDoor\tSC-55\tSFX\t3\t5\t124",
    "roland.sc55.native-map.msb003.pc126\tCar-Pass\tSC-55\tSFX\t3\t5\t125",
    "roland.sc55.native-map.msb003.pc127\tPunch\tSC-55\tSFX\t3\t5\t126",
    "roland.sc55.native-map.msb003.pc128\tExplosion\tSC-55\tSFX\t3\t5\t127",
    "roland.sc55.native-map.msb004.pc123\tStream\tSC-55\tSFX\t4\t5\t122",
    "roland.sc55.native-map.msb004.pc125\tScratch\tSC-55\tSFX\t4\t5\t124",
    "roland.sc55.native-map.msb004.pc126\tCar-Crash\tSC-55\tSFX\t4\t5\t125",
    "roland.sc55.native-map.msb004.pc127\tHeart Beat\tSC-55\tSFX\t4\t5\t126",
    "roland.sc55.native-map.msb005.pc123\tBubble\tSC-55\tSFX\t5\t5\t122",
    "roland.sc55.native-map.msb005.pc125\tWindchime\tSC-55\tSFX\t5\t5\t124",
    "roland.sc55.native-map.msb005.pc126\tSiren\tSC-55\tSFX\t5\t5\t125",
    "roland.sc55.native-map.msb005.pc127\tFootsteps\tSC-55\tSFX\t5\t5\t126",
    "roland.sc55.native-map.msb006.pc126\tTrain\tSC-55\tSFX\t6\t5\t125",
    "roland.sc55.native-map.msb007.pc126\tJetplane\tSC-55\tSFX\t7\t5\t125",
    "roland.sc55.native-map.msb008.pc005\tDetuned EP 1\tSC-55\tPiano\t8\t5\t4",
    "roland.sc55.native-map.msb008.pc006\tDetuned EP 2\tSC-55\tPiano\t8\t5\t5",
    "roland.sc55.native-map.msb008.pc007\tCoupled Hps.\tSC-55\tPiano\t8\t5\t6",
    "roland.sc55.native-map.msb008.pc015\tChurch Bell\tSC-55\tChromatic Percussion\t8\t5\t14",
    "roland.sc55.native-map.msb008.pc017\tDetuned Or.1\tSC-55\tOrgan\t8\t5\t16",
    "roland.sc55.native-map.msb008.pc018\tDetuned Or.2\tSC-55\tOrgan\t8\t5\t17",
    "roland.sc55.native-map.msb008.pc020\tChurch Org.2\tSC-55\tOrgan\t8\t5\t19",
    "roland.sc55.native-map.msb008.pc022\tAccordion It\tSC-55\tOrgan\t8\t5\t21",
    "roland.sc55.native-map.msb008.pc025\tUkulele\tSC-55\tGuitar\t8\t5\t24",
    "roland.sc55.native-map.msb008.pc026\t12-str.Gt\tSC-55\tGuitar\t8\t5\t25",
    "roland.sc55.native-map.msb008.pc027\tHawaiian Gt.\tSC-55\tGuitar\t8\t5\t26",
    "roland.sc55.native-map.msb008.pc028\tChorus Gt.\tSC-55\tGuitar\t8\t5\t27",
    "roland.sc55.native-map.msb008.pc029\tFunk Gt.\tSC-55\tGuitar\t8\t5\t28",
    "roland.sc55.native-map.msb008.pc031\tFeedback Gt.\tSC-55\tGuitar\t8\t5\t30",
    "roland.sc55.native-map.msb008.pc032\tGt. Feedback\tSC-55\tGuitar\t8\t5\t31",
    "roland.sc55.native-map.msb008.pc039\tSynth Bass 3\tSC-55\tBass\t8\t5\t38",
    "roland.sc55.native-map.msb008.pc040\tSynth Bass 4\tSC-55\tBass\t8\t5\t39",
    "roland.sc55.native-map.msb008.pc049\tOrchestra\tSC-55\tEnsemble\t8\t5\t48",
    "roland.sc55.native-map.msb008.pc051\tSyn.Strings3\tSC-55\tEnsemble\t8\t5\t50",
    "roland.sc55.native-map.msb008.pc062\tBrass 2\tSC-55\tBrass\t8\t5\t61",
    "roland.sc55.native-map.msb008.pc063\tSynth Brass3\tSC-55\tBrass\t8\t5\t62",
    "roland.sc55.native-map.msb008.pc064\tSynth Brass4\tSC-55\tBrass\t8\t5\t63",
    "roland.sc55.native-map.msb008.pc081\tSine Wave\tSC-55\tSynth Lead\t8\t5\t80",
    "roland.sc55.native-map.msb008.pc108\tTaisho Koto\tSC-55\tEthnic\t8\t5\t107",
    "roland.sc55.native-map.msb008.pc116\tCastanets\tSC-55\tPercussive\t8\t5\t115",
    "roland.sc55.native-map.msb008.pc117\tConcert BD\tSC-55\tPercussive\t8\t5\t116",
    "roland.sc55.native-map.msb008.pc118\tMelo. Tom 2\tSC-55\tPercussive\t8\t5\t117",
    "roland.sc55.native-map.msb008.pc119\t808 Tom\tSC-55\tPercussive\t8\t5\t118",
    "roland.sc55.native-map.msb008.pc126\tStarship\tSC-55\tSFX\t8\t5\t125",
    "roland.sc55.native-map.msb009.pc126\tBurst Noise\tSC-55\tSFX\t9\t5\t125",
    "roland.sc55.native-map.msb016.pc026\tMandolin\tSC-55\tGuitar\t16\t5\t25",
    "roland.sc55.native-map.msb127.pc001\tAcou Piano 1\tSC-55\tPiano\t127\t5\t0",
    "roland.sc55.native-map.msb127.pc002\tAcou Piano 2\tSC-55\tPiano\t127\t5\t1",
    "roland.sc55.native-map.msb127.pc003\tAcou Piano 3\tSC-55\tPiano\t127\t5\t2",
    "roland.sc55.native-map.msb127.pc004\tElec Piano 1\tSC-55\tPiano\t127\t5\t3",
    "roland.sc55.native-map.msb127.pc005\tElec Piano 2\tSC-55\tPiano\t127\t5\t4",
    "roland.sc55.native-map.msb127.pc006\tElec Piano 3\tSC-55\tPiano\t127\t5\t5",
    "roland.sc55.native-map.msb127.pc007\tElec Piano 4\tSC-55\tPiano\t127\t5\t6",
    "roland.sc55.native-map.msb127.pc008\tHonkytonk\tSC-55\tPiano\t127\t5\t7",
    "roland.sc55.native-map.msb127.pc009\tElec Org 1\tSC-55\tChromatic Percussion\t127\t5\t8",
    "roland.sc55.native-map.msb127.pc010\tElec Org 2\tSC-55\tChromatic Percussion\t127\t5\t9",
    "roland.sc55.native-map.msb127.pc011\tElec Org 3\tSC-55\tChromatic Percussion\t127\t5\t10",
    "roland.sc55.native-map.msb127.pc012\tElec Org 4\tSC-55\tChromatic Percussion\t127\t5\t11",
    "roland.sc55.native-map.msb127.pc013\tPipe Org 1\tSC-55\tChromatic Percussion\t127\t5\t12",
    "roland.sc55.native-map.msb127.pc014\tPipe Org 2\tSC-55\tChromatic Percussion\t127\t5\t13",
    "roland.sc55.native-map.msb127.pc015\tPipe Org 3\tSC-55\tChromatic Percussion\t127\t5\t14",
    "roland.sc55.native-map.msb127.pc016\tAccordion\tSC-55\tChromatic Percussion\t127\t5\t15",
    "roland.sc55.native-map.msb127.pc017\tHarpsi 1\tSC-55\tOrgan\t127\t5\t16",
    "roland.sc55.native-map.msb127.pc018\tHarpsi 2\tSC-55\tOrgan\t127\t5\t17",
    "roland.sc55.native-map.msb127.pc019\tHarpsi 3\tSC-55\tOrgan\t127\t5\t18",
    "roland.sc55.native-map.msb127.pc020\tClavi 1\tSC-55\tOrgan\t127\t5\t19",
    "roland.sc55.native-map.msb127.pc021\tClavi 2\tSC-55\tOrgan\t127\t5\t20",
    "roland.sc55.native-map.msb127.pc022\tClavi 3\tSC-55\tOrgan\t127\t5\t21",
    "roland.sc55.native-map.msb127.pc023\tCelesta 1\tSC-55\tOrgan\t127\t5\t22",
    "roland.sc55.native-map.msb127.pc024\tCelesta 2\tSC-55\tOrgan\t127\t5\t23",
    "roland.sc55.native-map.msb127.pc025\tSyn Brass 1\tSC-55\tGuitar\t127\t5\t24",
    "roland.sc55.native-map.msb127.pc026\tSyn Brass 2\tSC-55\tGuitar\t127\t5\t25",
    "roland.sc55.native-map.msb127.pc027\tSyn Brass 3\tSC-55\tGuitar\t127\t5\t26",
    "roland.sc55.native-map.msb127.pc028\tSyn Brass 4\tSC-55\tGuitar\t127\t5\t27",
    "roland.sc55.native-map.msb127.pc029\tSyn Bass 1\tSC-55\tGuitar\t127\t5\t28",
    "roland.sc55.native-map.msb127.pc030\tSyn Bass 2\tSC-55\tGuitar\t127\t5\t29",
    "roland.sc55.native-map.msb127.pc031\tSyn Bass 3\tSC-55\tGuitar\t127\t5\t30",
    "roland.sc55.native-map.msb127.pc032\tSyn Bass 4\tSC-55\tGuitar\t127\t5\t31",
    "roland.sc55.native-map.msb127.pc033\tFantasy\tSC-55\tBass\t127\t5\t32",
    "roland.sc55.native-map.msb127.pc034\tHarmo Pan\tSC-55\tBass\t127\t5\t33",
    "roland.sc55.native-map.msb127.pc035\tChorale\tSC-55\tBass\t127\t5\t34",
    "roland.sc55.native-map.msb127.pc036\tGlasses\tSC-55\tBass\t127\t5\t35",
    "roland.sc55.native-map.msb127.pc037\tSoundtrack\tSC-55\tBass\t127\t5\t36",
    "roland.sc55.native-map.msb127.pc038\tAtmosphere\tSC-55\tBass\t127\t5\t37",
    "roland.sc55.native-map.msb127.pc039\tWarm Bell\tSC-55\tBass\t127\t5\t38",
    "roland.sc55.native-map.msb127.pc040\tFunny Vox\tSC-55\tBass\t127\t5\t39",
    "roland.sc55.native-map.msb127.pc041\tEcho Bell\tSC-55\tStrings / Orchestra\t127\t5\t40",
    "roland.sc55.native-map.msb127.pc042\tIce Rain\tSC-55\tStrings / Orchestra\t127\t5\t41",
    "roland.sc55.native-map.msb127.pc043\tOboe 2001\tSC-55\tStrings / Orchestra\t127\t5\t42",
    "roland.sc55.native-map.msb127.pc044\tEcho Pan\tSC-55\tStrings / Orchestra\t127\t5\t43",
    "roland.sc55.native-map.msb127.pc045\tDoctor Solo\tSC-55\tStrings / Orchestra\t127\t5\t44",
    "roland.sc55.native-map.msb127.pc046\tSchool Daze\tSC-55\tStrings / Orchestra\t127\t5\t45",
    "roland.sc55.native-map.msb127.pc047\tBellsinger\tSC-55\tStrings / Orchestra\t127\t5\t46",
    "roland.sc55.native-map.msb127.pc048\tSquare Wave\tSC-55\tStrings / Orchestra\t127\t5\t47",
    "roland.sc55.native-map.msb127.pc049\tStr Sect 1\tSC-55\tEnsemble\t127\t5\t48",
    "roland.sc55.native-map.msb127.pc050\tStr Sect 2\tSC-55\tEnsemble\t127\t5\t49",
    "roland.sc55.native-map.msb127.pc051\tStr Sect 3\tSC-55\tEnsemble\t127\t5\t50",
    "roland.sc55.native-map.msb127.pc052\tPizzicato\tSC-55\tEnsemble\t127\t5\t51",
    "roland.sc55.native-map.msb127.pc053\tViolin 1\tSC-55\tEnsemble\t127\t5\t52",
    "roland.sc55.native-map.msb127.pc054\tViolin 2\tSC-55\tEnsemble\t127\t5\t53",
    "roland.sc55.native-map.msb127.pc055\tCello 1\tSC-55\tEnsemble\t127\t5\t54",
    "roland.sc55.native-map.msb127.pc056\tCello 2\tSC-55\tEnsemble\t127\t5\t55",
    "roland.sc55.native-map.msb127.pc057\tContrabass\tSC-55\tBrass\t127\t5\t56",
    "roland.sc55.native-map.msb127.pc058\tHarp 1\tSC-55\tBrass\t127\t5\t57",
    "roland.sc55.native-map.msb127.pc059\tHarp 2\tSC-55\tBrass\t127\t5\t58",
    "roland.sc55.native-map.msb127.pc060\tGuitar 1\tSC-55\tBrass\t127\t5\t59",
    "roland.sc55.native-map.msb127.pc061\tGuitar 2\tSC-55\tBrass\t127\t5\t60",
    "roland.sc55.native-map.msb127.pc062\tElec Gtr 1\tSC-55\tBrass\t127\t5\t61",
    "roland.sc55.native-map.msb127.pc063\tElec Gtr 2\tSC-55\tBrass\t127\t5\t62",
    "roland.sc55.native-map.msb127.pc064\tSitar\tSC-55\tBrass\t127\t5\t63",
    "roland.sc55.native-map.msb127.pc065\tAcou Bass 1\tSC-55\tReed\t127\t5\t64",
    "roland.sc55.native-map.msb127.pc066\tAcou Bass 2\tSC-55\tReed\t127\t5\t65",
    "roland.sc55.native-map.msb127.pc067\tElec Bass 1\tSC-55\tReed\t127\t5\t66",
    "roland.sc55.native-map.msb127.pc068\tElec Bass 2\tSC-55\tReed\t127\t5\t67",
    "roland.sc55.native-map.msb127.pc069\tSlap Bass 1\tSC-55\tReed\t127\t5\t68",
    "roland.sc55.native-map.msb127.pc070\tSlap Bass 2\tSC-55\tReed\t127\t5\t69",
    "roland.sc55.native-map.msb127.pc071\tFretless 1\tSC-55\tReed\t127\t5\t70",
    "roland.sc55.native-map.msb127.pc072\tFretless 2\tSC-55\tReed\t127\t5\t71",
    "roland.sc55.native-map.msb127.pc073\tFlute 1\tSC-55\tPipe\t127\t5\t72",
    "roland.sc55.native-map.msb127.pc074\tFlute 2\tSC-55\tPipe\t127\t5\t73",
    "roland.sc55.native-map.msb127.pc075\tPiccolo 1\tSC-55\tPipe\t127\t5\t74",
    "roland.sc55.native-map.msb127.pc076\tPiccolo 2\tSC-55\tPipe\t127\t5\t75",
    "roland.sc55.native-map.msb127.pc077\tRecorder\tSC-55\tPipe\t127\t5\t76",
    "roland.sc55.native-map.msb127.pc078\tPan Pipes\tSC-55\tPipe\t127\t5\t77",
    "roland.sc55.native-map.msb127.pc079\tSax 1\tSC-55\tPipe\t127\t5\t78",
    "roland.sc55.native-map.msb127.pc080\tSax 2\tSC-55\tPipe\t127\t5\t79",
    "roland.sc55.native-map.msb127.pc081\tSax 3\tSC-55\tSynth Lead\t127\t5\t80",
    "roland.sc55.native-map.msb127.pc082\tSax 4\tSC-55\tSynth Lead\t127\t5\t81",
    "roland.sc55.native-map.msb127.pc083\tClarinet 1\tSC-55\tSynth Lead\t127\t5\t82",
    "roland.sc55.native-map.msb127.pc084\tClarinet 2\tSC-55\tSynth Lead\t127\t5\t83",
    "roland.sc55.native-map.msb127.pc085\tOboe\tSC-55\tSynth Lead\t127\t5\t84",
    "roland.sc55.native-map.msb127.pc086\tEngl Horn\tSC-55\tSynth Lead\t127\t5\t85",
    "roland.sc55.native-map.msb127.pc087\tBassoon\tSC-55\tSynth Lead\t127\t5\t86",
    "roland.sc55.native-map.msb127.pc088\tHarmonica\tSC-55\tSynth Lead\t127\t5\t87",
    "roland.sc55.native-map.msb127.pc089\tTrumpet 1\tSC-55\tSynth Pad\t127\t5\t88",
    "roland.sc55.native-map.msb127.pc090\tTrumpet 2\tSC-55\tSynth Pad\t127\t5\t89",
    "roland.sc55.native-map.msb127.pc091\tTrombone 1\tSC-55\tSynth Pad\t127\t5\t90",
    "roland.sc55.native-map.msb127.pc092\tTrombone 2\tSC-55\tSynth Pad\t127\t5\t91",
    "roland.sc55.native-map.msb127.pc093\tFr Horn 1\tSC-55\tSynth Pad\t127\t5\t92",
    "roland.sc55.native-map.msb127.pc094\tFr Horn 2\tSC-55\tSynth Pad\t127\t5\t93",
    "roland.sc55.native-map.msb127.pc095\tTuba\tSC-55\tSynth Pad\t127\t5\t94",
    "roland.sc55.native-map.msb127.pc096\tBrs Sect 1\tSC-55\tSynth Pad\t127\t5\t95",
    "roland.sc55.native-map.msb127.pc097\tBrs Sect 2\tSC-55\tSynth SFX\t127\t5\t96",
    "roland.sc55.native-map.msb127.pc098\tVibe 1\tSC-55\tSynth SFX\t127\t5\t97",
    "roland.sc55.native-map.msb127.pc099\tVibe 2\tSC-55\tSynth SFX\t127\t5\t98",
    "roland.sc55.native-map.msb127.pc100\tSyn Mallet\tSC-55\tSynth SFX\t127\t5\t99",
    "roland.sc55.native-map.msb127.pc101\tWindbell\tSC-55\tSynth SFX\t127\t5\t100",
    "roland.sc55.native-map.msb127.pc102\tGlock\tSC-55\tSynth SFX\t127\t5\t101",
    "roland.sc55.native-map.msb127.pc103\tTube Bell\tSC-55\tSynth SFX\t127\t5\t102",
    "roland.sc55.native-map.msb127.pc104\tXylophone\tSC-55\tSynth SFX\t127\t5\t103",
    "roland.sc55.native-map.msb127.pc105\tMarimba\tSC-55\tEthnic\t127\t5\t104",
    "roland.sc55.native-map.msb127.pc106\tKoto\tSC-55\tEthnic\t127\t5\t105",
    "roland.sc55.native-map.msb127.pc107\tSho\tSC-55\tEthnic\t127\t5\t106",
    "roland.sc55.native-map.msb127.pc108\tShakuhachi\tSC-55\tEthnic\t127\t5\t107",
    "roland.sc55.native-map.msb127.pc109\tWhistle 1\tSC-55\tEthnic\t127\t5\t108",
    "roland.sc55.native-map.msb127.pc110\tWhistle 2\tSC-55\tEthnic\t127\t5\t109",
    "roland.sc55.native-map.msb127.pc111\tBottleblow\tSC-55\tEthnic\t127\t5\t110",
    "roland.sc55.native-map.msb127.pc112\tBreathpipe\tSC-55\tEthnic\t127\t5\t111",
    "roland.sc55.native-map.msb127.pc113\tTimpani\tSC-55\tPercussive\t127\t5\t112",
    "roland.sc55.native-map.msb127.pc114\tMelodic Tom\tSC-55\tPercussive\t127\t5\t113",
    "roland.sc55.native-map.msb127.pc115\tDeep Snare\tSC-55\tPercussive\t127\t5\t114",
    "roland.sc55.native-map.msb127.pc116\tElec Perc 1\tSC-55\tPercussive\t127\t5\t115",
    "roland.sc55.native-map.msb127.pc117\tElec Perc 2\tSC-55\tPercussive\t127\t5\t116",
    "roland.sc55.native-map.msb127.pc118\tTaiko\tSC-55\tPercussive\t127\t5\t117",
    "roland.sc55.native-map.msb127.pc119\tTaiko Rim\tSC-55\tPercussive\t127\t5\t118",
    "roland.sc55.native-map.msb127.pc120\tCymbal\tSC-55\tPercussive\t127\t5\t119",
    "roland.sc55.native-map.msb127.pc121\tCastanets\tSC-55\tSFX\t127\t5\t120",
    "roland.sc55.native-map.msb127.pc122\tTriangle\tSC-55\tSFX\t127\t5\t121",
    "roland.sc55.native-map.msb127.pc123\tOrche Hit\tSC-55\tSFX\t127\t5\t122",
    "roland.sc55.native-map.msb127.pc124\tTelephone\tSC-55\tSFX\t127\t5\t123",
    "roland.sc55.native-map.msb127.pc125\tBird Tweet\tSC-55\tSFX\t127\t5\t124",
    "roland.sc55.native-map.msb127.pc126\tOne Note Jam\tSC-55\tSFX\t127\t5\t125",
    "roland.sc55.native-map.msb127.pc127\tWater Bell\tSC-55\tSFX\t127\t5\t126",
    "roland.sc55.native-map.msb127.pc128\tJungle Tune\tSC-55\tSFX\t127\t5\t127",
    "roland.mt32.old-v107.pc001\tAcou Piano 1\tMT-32\tPiano\t0\t8\t0",
    "roland.mt32.old-v107.pc002\tAcou Piano 2\tMT-32\tPiano\t0\t8\t1",
    "roland.mt32.old-v107.pc003\tAcou Piano 3\tMT-32\tPiano\t0\t8\t2",
    "roland.mt32.old-v107.pc004\tElec Piano 1\tMT-32\tPiano\t0\t8\t3",
    "roland.mt32.old-v107.pc005\tElec Piano 2\tMT-32\tPiano\t0\t8\t4",
    "roland.mt32.old-v107.pc006\tElec Piano 3\tMT-32\tPiano\t0\t8\t5",
    "roland.mt32.old-v107.pc007\tElec Piano 4\tMT-32\tPiano\t0\t8\t6",
    "roland.mt32.old-v107.pc008\tHonkytonk\tMT-32\tPiano\t0\t8\t7",
    "roland.mt32.old-v107.pc009\tElec Org 1\tMT-32\tOrgan\t0\t8\t8",
    "roland.mt32.old-v107.pc010\tElec Org 2\tMT-32\tOrgan\t0\t8\t9",
    "roland.mt32.old-v107.pc011\tElec Org 3\tMT-32\tOrgan\t0\t8\t10",
    "roland.mt32.old-v107.pc012\tElec Org 4\tMT-32\tOrgan\t0\t8\t11",
    "roland.mt32.old-v107.pc013\tPipe Org 1\tMT-32\tOrgan\t0\t8\t12",
    "roland.mt32.old-v107.pc014\tPipe Org 2\tMT-32\tOrgan\t0\t8\t13",
    "roland.mt32.old-v107.pc015\tPipe Org 3\tMT-32\tOrgan\t0\t8\t14",
    "roland.mt32.old-v107.pc016\tAccordion\tMT-32\tOrgan\t0\t8\t15",
    "roland.mt32.old-v107.pc017\tHarpsi 1\tMT-32\tKeyboard\t0\t8\t16",
    "roland.mt32.old-v107.pc018\tHarpsi 2\tMT-32\tKeyboard\t0\t8\t17",
    "roland.mt32.old-v107.pc019\tHarpsi 3\tMT-32\tKeyboard\t0\t8\t18",
    "roland.mt32.old-v107.pc020\tClavi 1\tMT-32\tKeyboard\t0\t8\t19",
    "roland.mt32.old-v107.pc021\tClavi 2\tMT-32\tKeyboard\t0\t8\t20",
    "roland.mt32.old-v107.pc022\tClavi 3\tMT-32\tKeyboard\t0\t8\t21",
    "roland.mt32.old-v107.pc023\tCelesta 1\tMT-32\tKeyboard\t0\t8\t22",
    "roland.mt32.old-v107.pc024\tCelesta 2\tMT-32\tKeyboard\t0\t8\t23",
    "roland.mt32.old-v107.pc025\tSyn Brass 1\tMT-32\tSynth Brass\t0\t8\t24",
    "roland.mt32.old-v107.pc026\tSyn Brass 2\tMT-32\tSynth Brass\t0\t8\t25",
    "roland.mt32.old-v107.pc027\tSyn Brass 3\tMT-32\tSynth Brass\t0\t8\t26",
    "roland.mt32.old-v107.pc028\tSyn Brass 4\tMT-32\tSynth Brass\t0\t8\t27",
    "roland.mt32.old-v107.pc029\tSyn Bass 1\tMT-32\tSynth Bass\t0\t8\t28",
    "roland.mt32.old-v107.pc030\tSyn Bass 2\tMT-32\tSynth Bass\t0\t8\t29",
    "roland.mt32.old-v107.pc031\tSyn Bass 3\tMT-32\tSynth Bass\t0\t8\t30",
    "roland.mt32.old-v107.pc032\tSyn Bass 4\tMT-32\tSynth Bass\t0\t8\t31",
    "roland.mt32.old-v107.pc033\tFantasy\tMT-32\tSynth 1\t0\t8\t32",
    "roland.mt32.old-v107.pc034\tHarmo Pan\tMT-32\tSynth 1\t0\t8\t33",
    "roland.mt32.old-v107.pc035\tChorale\tMT-32\tSynth 1\t0\t8\t34",
    "roland.mt32.old-v107.pc036\tGlasses\tMT-32\tSynth 1\t0\t8\t35",
    "roland.mt32.old-v107.pc037\tSoundtrack\tMT-32\tSynth 1\t0\t8\t36",
    "roland.mt32.old-v107.pc038\tAtmosphere\tMT-32\tSynth 1\t0\t8\t37",
    "roland.mt32.old-v107.pc039\tWarm Bell\tMT-32\tSynth 1\t0\t8\t38",
    "roland.mt32.old-v107.pc040\tFunny Vox\tMT-32\tSynth 1\t0\t8\t39",
    "roland.mt32.old-v107.pc041\tEcho Bell\tMT-32\tSynth 2\t0\t8\t40",
    "roland.mt32.old-v107.pc042\tIce Rain\tMT-32\tSynth 2\t0\t8\t41",
    "roland.mt32.old-v107.pc043\tOboe 2001\tMT-32\tSynth 2\t0\t8\t42",
    "roland.mt32.old-v107.pc044\tEcho Pan\tMT-32\tSynth 2\t0\t8\t43",
    "roland.mt32.old-v107.pc045\tDoctor Solo\tMT-32\tSynth 2\t0\t8\t44",
    "roland.mt32.old-v107.pc046\tSchool Daze\tMT-32\tSynth 2\t0\t8\t45",
    "roland.mt32.old-v107.pc047\tBellsinger\tMT-32\tSynth 2\t0\t8\t46",
    "roland.mt32.old-v107.pc048\tSquare Wave\tMT-32\tSynth 2\t0\t8\t47",
    "roland.mt32.old-v107.pc049\tStr Sect 1\tMT-32\tStrings\t0\t8\t48",
    "roland.mt32.old-v107.pc050\tStr Sect 2\tMT-32\tStrings\t0\t8\t49",
    "roland.mt32.old-v107.pc051\tStr Sect 3\tMT-32\tStrings\t0\t8\t50",
    "roland.mt32.old-v107.pc052\tPizzicato\tMT-32\tStrings\t0\t8\t51",
    "roland.mt32.old-v107.pc053\tViolin 1\tMT-32\tStrings\t0\t8\t52",
    "roland.mt32.old-v107.pc054\tViolin 2\tMT-32\tStrings\t0\t8\t53",
    "roland.mt32.old-v107.pc055\tCello 1\tMT-32\tStrings\t0\t8\t54",
    "roland.mt32.old-v107.pc056\tCello 2\tMT-32\tStrings\t0\t8\t55",
    "roland.mt32.old-v107.pc057\tContrabass\tMT-32\tStrings\t0\t8\t56",
    "roland.mt32.old-v107.pc058\tHarp 1\tMT-32\tStrings\t0\t8\t57",
    "roland.mt32.old-v107.pc059\tHarp 2\tMT-32\tStrings\t0\t8\t58",
    "roland.mt32.old-v107.pc060\tGuitar 1\tMT-32\tGuitar\t0\t8\t59",
    "roland.mt32.old-v107.pc061\tGuitar 2\tMT-32\tGuitar\t0\t8\t60",
    "roland.mt32.old-v107.pc062\tElec Gtr 1\tMT-32\tGuitar\t0\t8\t61",
    "roland.mt32.old-v107.pc063\tElec Gtr 2\tMT-32\tGuitar\t0\t8\t62",
    "roland.mt32.old-v107.pc064\tSitar\tMT-32\tGuitar\t0\t8\t63",
    "roland.mt32.old-v107.pc065\tAcou Bass 1\tMT-32\tBass\t0\t8\t64",
    "roland.mt32.old-v107.pc066\tAcou Bass 2\tMT-32\tBass\t0\t8\t65",
    "roland.mt32.old-v107.pc067\tElec Bass 1\tMT-32\tBass\t0\t8\t66",
    "roland.mt32.old-v107.pc068\tElec Bass 2\tMT-32\tBass\t0\t8\t67",
    "roland.mt32.old-v107.pc069\tSlap Bass 1\tMT-32\tBass\t0\t8\t68",
    "roland.mt32.old-v107.pc070\tSlap Bass 2\tMT-32\tBass\t0\t8\t69",
    "roland.mt32.old-v107.pc071\tFretless 1\tMT-32\tBass\t0\t8\t70",
    "roland.mt32.old-v107.pc072\tFretless 2\tMT-32\tBass\t0\t8\t71",
    "roland.mt32.old-v107.pc073\tFlute 1\tMT-32\tWind 1\t0\t8\t72",
    "roland.mt32.old-v107.pc074\tFlute 2\tMT-32\tWind 1\t0\t8\t73",
    "roland.mt32.old-v107.pc075\tPiccolo 1\tMT-32\tWind 1\t0\t8\t74",
    "roland.mt32.old-v107.pc076\tPiccolo 2\tMT-32\tWind 1\t0\t8\t75",
    "roland.mt32.old-v107.pc077\tRecorder\tMT-32\tWind 1\t0\t8\t76",
    "roland.mt32.old-v107.pc078\tPan Pipes\tMT-32\tWind 1\t0\t8\t77",
    "roland.mt32.old-v107.pc079\tSax 1\tMT-32\tWind 2\t0\t8\t78",
    "roland.mt32.old-v107.pc080\tSax 2\tMT-32\tWind 2\t0\t8\t79",
    "roland.mt32.old-v107.pc081\tSax 3\tMT-32\tWind 2\t0\t8\t80",
    "roland.mt32.old-v107.pc082\tSax 4\tMT-32\tWind 2\t0\t8\t81",
    "roland.mt32.old-v107.pc083\tClarinet 1\tMT-32\tWind 2\t0\t8\t82",
    "roland.mt32.old-v107.pc084\tClarinet 2\tMT-32\tWind 2\t0\t8\t83",
    "roland.mt32.old-v107.pc085\tOboe\tMT-32\tWind 2\t0\t8\t84",
    "roland.mt32.old-v107.pc086\tEngl Horn\tMT-32\tWind 2\t0\t8\t85",
    "roland.mt32.old-v107.pc087\tBassoon\tMT-32\tWind 2\t0\t8\t86",
    "roland.mt32.old-v107.pc088\tHarmonica\tMT-32\tWind 2\t0\t8\t87",
    "roland.mt32.old-v107.pc089\tTrumpet 1\tMT-32\tBrass\t0\t8\t88",
    "roland.mt32.old-v107.pc090\tTrumpet 2\tMT-32\tBrass\t0\t8\t89",
    "roland.mt32.old-v107.pc091\tTrombone 1\tMT-32\tBrass\t0\t8\t90",
    "roland.mt32.old-v107.pc092\tTrombone 2\tMT-32\tBrass\t0\t8\t91",
    "roland.mt32.old-v107.pc093\tFr Horn 1\tMT-32\tBrass\t0\t8\t92",
    "roland.mt32.old-v107.pc094\tFr Horn 2\tMT-32\tBrass\t0\t8\t93",
    "roland.mt32.old-v107.pc095\tTuba\tMT-32\tBrass\t0\t8\t94",
    "roland.mt32.old-v107.pc096\tBrs Sect 1\tMT-32\tBrass\t0\t8\t95",
    "roland.mt32.old-v107.pc097\tBrs Sect 2\tMT-32\tBrass\t0\t8\t96",
    "roland.mt32.old-v107.pc098\tVibe 1\tMT-32\tMallet\t0\t8\t97",
    "roland.mt32.old-v107.pc099\tVibe 2\tMT-32\tMallet\t0\t8\t98",
    "roland.mt32.old-v107.pc100\tSyn Mallet\tMT-32\tMallet\t0\t8\t99",
    "roland.mt32.old-v107.pc101\tWindbell\tMT-32\tMallet\t0\t8\t100",
    "roland.mt32.old-v107.pc102\tGlock\tMT-32\tMallet\t0\t8\t101",
    "roland.mt32.old-v107.pc103\tTube Bell\tMT-32\tMallet\t0\t8\t102",
    "roland.mt32.old-v107.pc104\tXylophone\tMT-32\tMallet\t0\t8\t103",
    "roland.mt32.old-v107.pc105\tMarimba\tMT-32\tMallet\t0\t8\t104",
    "roland.mt32.old-v107.pc106\tKoto\tMT-32\tSpecial\t0\t8\t105",
    "roland.mt32.old-v107.pc107\tSho\tMT-32\tSpecial\t0\t8\t106",
    "roland.mt32.old-v107.pc108\tShakuhachi\tMT-32\tSpecial\t0\t8\t107",
    "roland.mt32.old-v107.pc109\tWhistle 1\tMT-32\tSpecial\t0\t8\t108",
    "roland.mt32.old-v107.pc110\tWhistle 2\tMT-32\tSpecial\t0\t8\t109",
    "roland.mt32.old-v107.pc111\tBottleblow\tMT-32\tSpecial\t0\t8\t110",
    "roland.mt32.old-v107.pc112\tBreathpipe\tMT-32\tSpecial\t0\t8\t111",
    "roland.mt32.old-v107.pc113\tTimpani\tMT-32\tPercussion\t0\t8\t112",
    "roland.mt32.old-v107.pc114\tMelodic Tom\tMT-32\tPercussion\t0\t8\t113",
    "roland.mt32.old-v107.pc115\tDeep Snare\tMT-32\tPercussion\t0\t8\t114",
    "roland.mt32.old-v107.pc116\tElec Perc 1\tMT-32\tPercussion\t0\t8\t115",
    "roland.mt32.old-v107.pc117\tElec Perc 2\tMT-32\tPercussion\t0\t8\t116",
    "roland.mt32.old-v107.pc118\tTaiko\tMT-32\tPercussion\t0\t8\t117",
    "roland.mt32.old-v107.pc119\tTaiko Rim\tMT-32\tPercussion\t0\t8\t118",
    "roland.mt32.old-v107.pc120\tCymbal\tMT-32\tPercussion\t0\t8\t119",
    "roland.mt32.old-v107.pc121\tCastanets\tMT-32\tPercussion\t0\t8\t120",
    "roland.mt32.old-v107.pc122\tTriangle\tMT-32\tPercussion\t0\t8\t121",
    "roland.mt32.old-v107.pc123\tOrche Hit\tMT-32\tEffects\t0\t8\t122",
    "roland.mt32.old-v107.pc124\tTelephone\tMT-32\tEffects\t0\t8\t123",
    "roland.mt32.old-v107.pc125\tBird Tweet\tMT-32\tEffects\t0\t8\t124",
    "roland.mt32.old-v107.pc126\tOne Note Jam\tMT-32\tEffects\t0\t8\t125",
    "roland.mt32.old-v107.pc127\tWater Bells\tMT-32\tEffects\t0\t8\t126",
    "roland.mt32.old-v107.pc128\tJungle Tune\tMT-32\tEffects\t0\t8\t127",
    "roland.vsc32.sc55.drums.pc001\tSTANDARD\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t0\tdrum-kit",
    "roland.vsc32.sc55.drums.pc009\tROOM\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t8\tdrum-kit",
    "roland.vsc32.sc55.drums.pc017\tPOWER\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t16\tdrum-kit",
    "roland.vsc32.sc55.drums.pc025\tELECTRONIC\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t24\tdrum-kit",
    "roland.vsc32.sc55.drums.pc026\tTR-808\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t25\tdrum-kit",
    "roland.vsc32.sc55.drums.pc033\tJAZZ\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t32\tdrum-kit",
    "roland.vsc32.sc55.drums.pc041\tBRUSH\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t40\tdrum-kit",
    "roland.vsc32.sc55.drums.pc049\tORCHESTRA\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t48\tdrum-kit",
    "roland.vsc32.sc55.drums.pc057\tSFX\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t56\tdrum-kit",
    "roland.vsc32.sc55.drums.pc128\tCM-64/32L\tVSC 3.2 / SC-55\tDrum Kit\t0\t2\t127\tdrum-kit",
    "roland.vsc32.sc88.drums.pc001\tSTANDARD1\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t0\tdrum-kit",
    "roland.vsc32.sc88.drums.pc002\tSTANDARD2\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t1\tdrum-kit",
    "roland.vsc32.sc88.drums.pc009\tROOM\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t8\tdrum-kit",
    "roland.vsc32.sc88.drums.pc017\tPOWER\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t16\tdrum-kit",
    "roland.vsc32.sc88.drums.pc025\tELECTRONIC\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t24\tdrum-kit",
    "roland.vsc32.sc88.drums.pc026\tTR-808/909\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t25\tdrum-kit",
    "roland.vsc32.sc88.drums.pc027\tDANCE\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t26\tdrum-kit",
    "roland.vsc32.sc88.drums.pc033\tJAZZ\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t32\tdrum-kit",
    "roland.vsc32.sc88.drums.pc041\tBRUSH\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t40\tdrum-kit",
    "roland.vsc32.sc88.drums.pc049\tORCHESTRA\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t48\tdrum-kit",
    "roland.vsc32.sc88.drums.pc050\tETHNIC\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t49\tdrum-kit",
    "roland.vsc32.sc88.drums.pc051\tKICK & SNARE\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t50\tdrum-kit",
    "roland.vsc32.sc88.drums.pc057\tSFX\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t56\tdrum-kit",
    "roland.vsc32.sc88.drums.pc058\tRHYTHM FX\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t57\tdrum-kit",
    "roland.vsc32.sc88.drums.pc128\tCM-64/32L\tVSC 3.2 / SC-88\tDrum Kit\t0\t3\t127\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc001\tSTANDARD1\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t0\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc002\tSTANDARD2\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t1\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc003\tSTANDARD3\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t2\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc009\tROOM\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t8\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc010\tHIP-HOP\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t9\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc011\tJUNGLE\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t10\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc012\tTECHNO\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t11\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc017\tPOWER\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t16\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc025\tELECTRONIC\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t24\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc026\tTR-808\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t25\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc027\tDANCE\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t26\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc028\tCR-78\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t27\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc029\tTR-606\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t28\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc030\tTR-707\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t29\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc031\tTR-909\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t30\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc033\tJAZZ\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t32\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc041\tBRUSH\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t40\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc049\tORCHESTRA\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t48\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc050\tETHNIC\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t49\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc051\tKICK & SNARE\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t50\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc053\tASIA\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t52\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc054\tCYMBAL&CLAPS\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t53\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc057\tSFX\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t56\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc058\tRHYTHM FX 1\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t57\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc059\tRHYTHM FX 2\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t58\tdrum-kit",
    "roland.vsc32.sc88pro.drums.pc128\tCM-64/32L\tVSC 3.2 / SC-88Pro\tDrum Kit\t0\t4\t127\tdrum-kit",
    "roland.sc55.native-map.drums.pc001\tSTANDARD\tSC-55\tDrum Kit\t0\t5\t0\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc009\tROOM\tSC-55\tDrum Kit\t0\t5\t8\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc017\tPOWER\tSC-55\tDrum Kit\t0\t5\t16\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc025\tELECTRONIC\tSC-55\tDrum Kit\t0\t5\t24\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc026\tTR-808\tSC-55\tDrum Kit\t0\t5\t25\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc033\tJAZZ\tSC-55\tDrum Kit\t0\t5\t32\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc041\tBRUSH\tSC-55\tDrum Kit\t0\t5\t40\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc049\tORCHESTRA\tSC-55\tDrum Kit\t0\t5\t48\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc057\tSFX\tSC-55\tDrum Kit\t0\t5\t56\tdrum-kit\t",
    "roland.sc55.native-map.drums.pc128\tCM-64/32L\tSC-55\tDrum Kit\t0\t5\t127\tdrum-kit\t",
    "roland.mt32.old-v107.drums.factory\tFactory Rhythm\tMT-32\tDrum Kit\t0\t8\t0\tdrum-kit\t",
    "roland.mt32.old-v107.rhythm.r01\tAcou BD\tMT-32\tMelodic Percussion\t3\t8\t0\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r02\tAcou SD\tMT-32\tMelodic Percussion\t3\t8\t1\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r03\tAcou HiTom\tMT-32\tMelodic Percussion\t3\t8\t2\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r04\tAcouMidTom\tMT-32\tMelodic Percussion\t3\t8\t3\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r05\tAcouLowTom\tMT-32\tMelodic Percussion\t3\t8\t4\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r06\tElec SD\tMT-32\tMelodic Percussion\t3\t8\t5\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r07\tClsd HiHat\tMT-32\tMelodic Percussion\t3\t8\t6\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r08\tOpenHiHat1\tMT-32\tMelodic Percussion\t3\t8\t7\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r09\tCrash Cym\tMT-32\tMelodic Percussion\t3\t8\t8\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r10\tRide Cym\tMT-32\tMelodic Percussion\t3\t8\t9\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r11\tRim Shot\tMT-32\tMelodic Percussion\t3\t8\t10\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r12\tHand Clap\tMT-32\tMelodic Percussion\t3\t8\t11\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r13\tCowbell\tMT-32\tMelodic Percussion\t3\t8\t12\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r14\tMt HiConga\tMT-32\tMelodic Percussion\t3\t8\t13\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r15\tHigh Conga\tMT-32\tMelodic Percussion\t3\t8\t14\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r16\tLow Conga\tMT-32\tMelodic Percussion\t3\t8\t15\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r17\tHi Timbale\tMT-32\tMelodic Percussion\t3\t8\t16\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r18\tLowTimbale\tMT-32\tMelodic Percussion\t3\t8\t17\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r19\tHigh Bongo\tMT-32\tMelodic Percussion\t3\t8\t18\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r20\tLow Bongo\tMT-32\tMelodic Percussion\t3\t8\t19\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r21\tHigh Agogo\tMT-32\tMelodic Percussion\t3\t8\t20\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r22\tLow Agogo\tMT-32\tMelodic Percussion\t3\t8\t21\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r23\tTambourine\tMT-32\tMelodic Percussion\t3\t8\t22\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r24\tClaves\tMT-32\tMelodic Percussion\t3\t8\t23\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r25\tMaracas\tMT-32\tMelodic Percussion\t3\t8\t24\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r26\tSmbaWhis L\tMT-32\tMelodic Percussion\t3\t8\t25\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r27\tSmbaWhis S\tMT-32\tMelodic Percussion\t3\t8\t26\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r28\tCabasa\tMT-32\tMelodic Percussion\t3\t8\t27\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r29\tQuijada\tMT-32\tMelodic Percussion\t3\t8\t28\tmelodic\t",
    "roland.mt32.old-v107.rhythm.r30\tOpenHiHat2\tMT-32\tMelodic Percussion\t3\t8\t29\tmelodic\t",
    "roland.sc55.native-rhythm.inst317\tHigh-Q\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t317",
    "roland.sc55.native-rhythm.inst318\tSlap\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t318",
    "roland.sc55.native-rhythm.inst319\tScratch Push\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t319",
    "roland.sc55.native-rhythm.inst320\tScratch Pull\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t320",
    "roland.sc55.native-rhythm.inst321\tSticks\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t321",
    "roland.sc55.native-rhythm.inst322\tSquare Click\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t322",
    "roland.sc55.native-rhythm.inst323\tMtrnm. Click\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t323",
    "roland.sc55.native-rhythm.inst324\tMtrnm. Bell\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t324",
    "roland.sc55.native-rhythm.inst325\tKick 2\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t325",
    "roland.sc55.native-rhythm.inst326\tKick 1\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t326",
    "roland.sc55.native-rhythm.inst327\tSide Stick\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t327",
    "roland.sc55.native-rhythm.inst328\tFat Snare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t328",
    "roland.sc55.native-rhythm.inst329\tHand Clap\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t329",
    "roland.sc55.native-rhythm.inst330\tTight Snare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t330",
    "roland.sc55.native-rhythm.inst331\tTom\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t331",
    "roland.sc55.native-rhythm.inst332\tClose Hi Hat\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t332",
    "roland.sc55.native-rhythm.inst333\tPedal Hi Hat\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t333",
    "roland.sc55.native-rhythm.inst334\tOpen Hi Hat\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t334",
    "roland.sc55.native-rhythm.inst335\tCrash Cymbal\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t335",
    "roland.sc55.native-rhythm.inst336\tRide Cymbal\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t336",
    "roland.sc55.native-rhythm.inst337\tChina Cymbal\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t337",
    "roland.sc55.native-rhythm.inst338\tRide Bell\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t338",
    "roland.sc55.native-rhythm.inst339\tTambourine\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t339",
    "roland.sc55.native-rhythm.inst340\tCowbell\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t340",
    "roland.sc55.native-rhythm.inst341\tVibraslap\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t341",
    "roland.sc55.native-rhythm.inst342\tHigh Bongo\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t342",
    "roland.sc55.native-rhythm.inst343\tLow Bongo\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t343",
    "roland.sc55.native-rhythm.inst344\tMute Conga\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t344",
    "roland.sc55.native-rhythm.inst345\tConga\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t345",
    "roland.sc55.native-rhythm.inst346\tTimbales\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t346",
    "roland.sc55.native-rhythm.inst347\tAgogo\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t347",
    "roland.sc55.native-rhythm.inst348\tCabasa\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t348",
    "roland.sc55.native-rhythm.inst349\tMaracas\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t349",
    "roland.sc55.native-rhythm.inst350\tShortWhistle\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t350",
    "roland.sc55.native-rhythm.inst351\tLong Whistle\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t351",
    "roland.sc55.native-rhythm.inst352\tShort Guiro\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t352",
    "roland.sc55.native-rhythm.inst353\tLong Guiro\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t353",
    "roland.sc55.native-rhythm.inst354\tClaves\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t354",
    "roland.sc55.native-rhythm.inst355\tWoodblock\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t355",
    "roland.sc55.native-rhythm.inst356\tMute Cuica\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t356",
    "roland.sc55.native-rhythm.inst357\tOpen Cuica\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t357",
    "roland.sc55.native-rhythm.inst358\tMute Triangl\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t358",
    "roland.sc55.native-rhythm.inst359\tOpen Triangl\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t359",
    "roland.sc55.native-rhythm.inst360\t808 Maracas\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t360",
    "roland.sc55.native-rhythm.inst361\tJingle Bell\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t361",
    "roland.sc55.native-rhythm.inst362\tBelltree\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t362",
    "roland.sc55.native-rhythm.inst363\tMute Surdo\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t363",
    "roland.sc55.native-rhythm.inst364\tOpen Surdo\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t364",
    "roland.sc55.native-rhythm.inst365\tMondo Kick\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t365",
    "roland.sc55.native-rhythm.inst366\tReverb Snare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t366",
    "roland.sc55.native-rhythm.inst367\tElec. Kick\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t367",
    "roland.sc55.native-rhythm.inst368\tElec. Snare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t368",
    "roland.sc55.native-rhythm.inst369\tReverse Cym.\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t369",
    "roland.sc55.native-rhythm.inst370\t808 Kick\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t370",
    "roland.sc55.native-rhythm.inst371\t808 Rimshot\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t371",
    "roland.sc55.native-rhythm.inst372\t808 Snare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t372",
    "roland.sc55.native-rhythm.inst373\t808 Hi Hat C\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t373",
    "roland.sc55.native-rhythm.inst374\t808 Hi Hat O\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t374",
    "roland.sc55.native-rhythm.inst375\t808 Crash\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t375",
    "roland.sc55.native-rhythm.inst376\t808 Cowbell\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t376",
    "roland.sc55.native-rhythm.inst377\t808 Conga\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t377",
    "roland.sc55.native-rhythm.inst378\t808 Claves\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t378",
    "roland.sc55.native-rhythm.inst379\tJazz Tom\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t379",
    "roland.sc55.native-rhythm.inst380\tBrush Tap\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t380",
    "roland.sc55.native-rhythm.inst381\tBrush Slap\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t381",
    "roland.sc55.native-rhythm.inst382\tBrash Swirl\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t382",
    "roland.sc55.native-rhythm.inst383\tConcertSnare\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t383",
    "roland.sc55.native-rhythm.inst384\tConcert Cym.\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t384",
    "roland.sc55.native-rhythm.inst385\tOpen Hi Hat2\tSC-55\tMelodic Percussion\t0\t5\t0\tmelodic\t385",
    "roland.scva.sc55.drums.pc001\tSTANDARD\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t0\tdrum-kit",
    "roland.scva.sc55.drums.pc009\tROOM\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t8\tdrum-kit",
    "roland.scva.sc55.drums.pc017\tPOWER\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t16\tdrum-kit",
    "roland.scva.sc55.drums.pc025\tELECTRONIC\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t24\tdrum-kit",
    "roland.scva.sc55.drums.pc026\tTR-808\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t25\tdrum-kit",
    "roland.scva.sc55.drums.pc033\tJAZZ\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t32\tdrum-kit",
    "roland.scva.sc55.drums.pc041\tBRUSH\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t40\tdrum-kit",
    "roland.scva.sc55.drums.pc049\tORCHESTRA\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t48\tdrum-kit",
    "roland.scva.sc55.drums.pc057\tSFX\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t56\tdrum-kit",
    "roland.scva.sc55.drums.pc128\tCM-64/32L\tSCVA / SC-55 reference\tDrum Kits\t1\t1\t127\tdrum-kit",
    "roland.scva.sc88.drums.pc001\tSTANDARD 1\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t0\tdrum-kit",
    "roland.scva.sc88.drums.pc002\tSTANDARD 2\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t1\tdrum-kit",
    "roland.scva.sc88.drums.pc009\tROOM\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t8\tdrum-kit",
    "roland.scva.sc88.drums.pc017\tPOWER\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t16\tdrum-kit",
    "roland.scva.sc88.drums.pc025\tELECTRONIC\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t24\tdrum-kit",
    "roland.scva.sc88.drums.pc026\tTR-808/909\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t25\tdrum-kit",
    "roland.scva.sc88.drums.pc027\tDANCE\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t26\tdrum-kit",
    "roland.scva.sc88.drums.pc033\tJAZZ\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t32\tdrum-kit",
    "roland.scva.sc88.drums.pc041\tBRUSH\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t40\tdrum-kit",
    "roland.scva.sc88.drums.pc049\tORCHESTRA\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t48\tdrum-kit",
    "roland.scva.sc88.drums.pc050\tETHNIC\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t49\tdrum-kit",
    "roland.scva.sc88.drums.pc051\tKICK&SNARE\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t50\tdrum-kit",
    "roland.scva.sc88.drums.pc057\tSFX\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t56\tdrum-kit",
    "roland.scva.sc88.drums.pc058\tRHYTHM FX\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t57\tdrum-kit",
    "roland.scva.sc88.drums.pc128\tCM-64/32L\tSCVA / SC-88 reference\tDrum Kits\t1\t2\t127\tdrum-kit",
    "roland.scva.sc88pro.drums.pc001\tSTANDARD 1\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t0\tdrum-kit",
    "roland.scva.sc88pro.drums.pc002\tSTANDARD 2\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t1\tdrum-kit",
    "roland.scva.sc88pro.drums.pc003\tSTANDARD 3\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t2\tdrum-kit",
    "roland.scva.sc88pro.drums.pc009\tROOM\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t8\tdrum-kit",
    "roland.scva.sc88pro.drums.pc010\tHIP HOP\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t9\tdrum-kit",
    "roland.scva.sc88pro.drums.pc011\tJUNGLE\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t10\tdrum-kit",
    "roland.scva.sc88pro.drums.pc012\tTECHNO\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t11\tdrum-kit",
    "roland.scva.sc88pro.drums.pc017\tPOWER\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t16\tdrum-kit",
    "roland.scva.sc88pro.drums.pc025\tELECTRONIC\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t24\tdrum-kit",
    "roland.scva.sc88pro.drums.pc026\tTR-808\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t25\tdrum-kit",
    "roland.scva.sc88pro.drums.pc027\tDANCE\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t26\tdrum-kit",
    "roland.scva.sc88pro.drums.pc028\tCR-78\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t27\tdrum-kit",
    "roland.scva.sc88pro.drums.pc029\tTR-606\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t28\tdrum-kit",
    "roland.scva.sc88pro.drums.pc030\tTR-707\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t29\tdrum-kit",
    "roland.scva.sc88pro.drums.pc031\tTR-909\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t30\tdrum-kit",
    "roland.scva.sc88pro.drums.pc033\tJAZZ\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t32\tdrum-kit",
    "roland.scva.sc88pro.drums.pc041\tBRUSH\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t40\tdrum-kit",
    "roland.scva.sc88pro.drums.pc049\tORCHESTRA\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t48\tdrum-kit",
    "roland.scva.sc88pro.drums.pc050\tETHNIC\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t49\tdrum-kit",
    "roland.scva.sc88pro.drums.pc051\tKICK & SNARE\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t50\tdrum-kit",
    "roland.scva.sc88pro.drums.pc053\tASIA\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t52\tdrum-kit",
    "roland.scva.sc88pro.drums.pc054\tCYMBAL&CLAPS\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t53\tdrum-kit",
    "roland.scva.sc88pro.drums.pc057\tSFX\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t56\tdrum-kit",
    "roland.scva.sc88pro.drums.pc058\tRHYTHM FX\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t57\tdrum-kit",
    "roland.scva.sc88pro.drums.pc059\tRHYTHM FX 2\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t58\tdrum-kit",
    "roland.scva.sc88pro.drums.pc128\tCM-64/32L\tSCVA / SC-88Pro reference\tDrum Kits\t1\t3\t127\tdrum-kit",
    "roland.scva.sc8820.drums.pc001\tSTANDARD 1\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t0\tdrum-kit",
    "roland.scva.sc8820.drums.pc002\tSTANDARD 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t1\tdrum-kit",
    "roland.scva.sc8820.drums.pc003\tSTANDARD L/R\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t2\tdrum-kit",
    "roland.scva.sc8820.drums.pc009\tROOM\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t8\tdrum-kit",
    "roland.scva.sc8820.drums.pc010\tHIP HOP\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t9\tdrum-kit",
    "roland.scva.sc8820.drums.pc011\tJUNGLE\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t10\tdrum-kit",
    "roland.scva.sc8820.drums.pc012\tTECHNO\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t11\tdrum-kit",
    "roland.scva.sc8820.drums.pc013\tROOM L/R\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t12\tdrum-kit",
    "roland.scva.sc8820.drums.pc014\tHOUSE\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t13\tdrum-kit",
    "roland.scva.sc8820.drums.pc017\tPOWER\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t16\tdrum-kit",
    "roland.scva.sc8820.drums.pc025\tELECTRONIC\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t24\tdrum-kit",
    "roland.scva.sc8820.drums.pc026\tTR-808\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t25\tdrum-kit",
    "roland.scva.sc8820.drums.pc027\tDANCE\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t26\tdrum-kit",
    "roland.scva.sc8820.drums.pc028\tCR-78\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t27\tdrum-kit",
    "roland.scva.sc8820.drums.pc029\tTR-606\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t28\tdrum-kit",
    "roland.scva.sc8820.drums.pc030\tTR-707\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t29\tdrum-kit",
    "roland.scva.sc8820.drums.pc031\tTR-909\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t30\tdrum-kit",
    "roland.scva.sc8820.drums.pc033\tJAZZ\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t32\tdrum-kit",
    "roland.scva.sc8820.drums.pc034\tJAZZ L/R\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t33\tdrum-kit",
    "roland.scva.sc8820.drums.pc041\tBRUSH\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t40\tdrum-kit",
    "roland.scva.sc8820.drums.pc042\tBRUSH 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t41\tdrum-kit",
    "roland.scva.sc8820.drums.pc043\tBRUSH 2 L/R\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t42\tdrum-kit",
    "roland.scva.sc8820.drums.pc049\tORCHESTRA\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t48\tdrum-kit",
    "roland.scva.sc8820.drums.pc050\tETHNIC\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t49\tdrum-kit",
    "roland.scva.sc8820.drums.pc051\tKICK & SNARE\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t50\tdrum-kit",
    "roland.scva.sc8820.drums.pc052\tKICK&SNARE 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t51\tdrum-kit",
    "roland.scva.sc8820.drums.pc053\tASIA\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t52\tdrum-kit",
    "roland.scva.sc8820.drums.pc054\tCYMBAL&CLAPS\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t53\tdrum-kit",
    "roland.scva.sc8820.drums.pc055\tGAMELAN 1\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t54\tdrum-kit",
    "roland.scva.sc8820.drums.pc056\tGAMELAN 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t55\tdrum-kit",
    "roland.scva.sc8820.drums.pc057\tSFX\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t56\tdrum-kit",
    "roland.scva.sc8820.drums.pc058\tRHYTHM FX\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t57\tdrum-kit",
    "roland.scva.sc8820.drums.pc059\tRHYTHM FX 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t58\tdrum-kit",
    "roland.scva.sc8820.drums.pc060\tRHYTHM FX 3\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t59\tdrum-kit",
    "roland.scva.sc8820.drums.pc061\tSFX 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t60\tdrum-kit",
    "roland.scva.sc8820.drums.pc062\tVOICE\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t61\tdrum-kit",
    "roland.scva.sc8820.drums.pc063\tCYM&CLAPS 2\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t62\tdrum-kit",
    "roland.scva.sc8820.drums.pc128\tCM-64/32L\tSCVA / SC-8820 reference\tDrum Kits\t1\t4\t127\tdrum-kit",
};
} }
