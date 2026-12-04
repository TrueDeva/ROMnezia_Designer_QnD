#include "LegacyBackends.h"
#include "GeneratedLibrary.h"
#include "EmuscRealtime.h"
#include <synth.h>
#include <mt32emu/mt32emu.h>
#include "qnd-munt/src/Structures.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace qnd {
namespace {
std::vector<uint8_t> checkedFile(const std::filesystem::path& path,const char* hash) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if(!input)throw std::runtime_error("Missing "+path.filename().string());
    auto size=input.tellg();
    if(size<=0||size>4*1024*1024)throw std::runtime_error("Owner media size rejected");
    std::vector<uint8_t> bytes((size_t)size);input.seekg(0);
    if(!input.read(reinterpret_cast<char*>(bytes.data()),size) ||
       juce::SHA256(bytes.data(),bytes.size()).toHexString()!=hash)
        throw std::runtime_error("Owner hash rejected: "+path.filename().string());
    return bytes;
}
struct ScBank {
    static constexpr std::array names{"control.rom", "cpu.rom", "wave-a.rom", "wave-b.rom", "wave-c.rom"};
    static constexpr std::array hashes{
        "effc6132d68f7e300aaef915ccdd08aba93606c22d23e580daf9ea6617913af1",
        "7e1bacd1d7c62ed66e465ba05597dcd60dfc13fc23de0287fdbce6cf906c6544",
        "5655509a531804f97ea2d7ef05b8fec20ebf46216b389a84c44169257a4d2007",
        "c655b159792d999b90df9e4fa782cf56411ba1eaa0bb3ac2bdaf09e1391006b1",
        "334b2d16be3c2362210fdbec1c866ad58badeb0f84fd9bf5d0ac599baf077cc2"};
    std::unique_ptr<EmuSC::ControlRom> control;
    std::unique_ptr<EmuSC::WaveRom> wave;
    explicit ScBank(const std::filesystem::path& dir) {
        for(size_t i=2;i<names.size();++i)checkedFile(dir/names[i],hashes[i]);
        loadControl(dir);
        wave=std::make_unique<EmuSC::WaveRom>(std::vector<std::filesystem::path>{
            dir/names[2],dir/names[3],dir/names[4]},*control);
        // Move upstream's bounds repair off audio before sharing immutable data.
        repairLoopBounds();
    }
    ScBank(const std::filesystem::path& dir, const GeneratedLibrary& library) {
        loadControl(dir);
        repairLoopBounds();
        std::vector<std::vector<float>> forward;
        forward.reserve(size_t(control->numSampleSets()));
        for (int index = 0; index < control->numSampleSets(); ++index) {
            const auto id = "sc55-wave-" + juce::String(index).paddedLeft('0', 4);
            const auto asset = std::ranges::find(library.assets, id, &GeneratedLibrary::Asset::id);
            if (asset == library.assets.end() || asset->sampleRate != 32000. || asset->pcm.getNumChannels() != 1
                || asset->pcm.getNumSamples() != int(control->sample(index).sampleLen) + 1)
                throw std::runtime_error("Missing or incompatible generated SC-55 asset: " + id.toStdString());
            const auto* begin = asset->pcm.getReadPointer(0);
            forward.emplace_back(begin, begin + asset->pcm.getNumSamples());
        }
        wave = std::make_unique<EmuSC::WaveRom>(std::move(forward), *control);
    }
    void loadControl(const std::filesystem::path& dir) {
        const auto verifiedStream = [&](size_t index) {
            const auto bytes = checkedFile(dir / names[index], hashes[index]);
            return std::istringstream(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        };
        auto program = verifiedStream(0);
        auto cpu = verifiedStream(1);
        control = std::make_unique<EmuSC::ControlRom>(program, cpu);
    }
    void repairLoopBounds() {
        for(int i=0;i<control->numSampleSets();++i) {
            auto& s=control->sample(i);s.loopLen=std::min(s.loopLen,s.sampleLen);
        }
    }
};
bool scSupports(const ScBank& bank, const Patch& patch) {
    if (!patch.id.starts_with("roland.sc55.")) return false;
    if (patch.nativeTone >= 0) {
        if (patch.object != PatchObject::melodic || patch.nativeTone >= bank.control->numInstruments()
            || patch.name != bank.control->instrument(patch.nativeTone).name) return false;
        for (const auto& kit : bank.control->get_drumsets_ref())
            if (std::find(std::begin(kit.preset), std::end(kit.preset), patch.nativeTone) != std::end(kit.preset)) return true;
        return false;
    }
    if (patch.program < 0 || patch.program > 127 || patch.bankMsb < 0 || patch.bankMsb > 127) return false;
    if (patch.object == PatchObject::drumKit) {
        const auto& lut = bank.control->get_drum_sets_LUT();
        if (lut[size_t(patch.program)] == 0xff) return false;
        const auto index = std::count_if(lut.begin(), lut.begin() + patch.program, [](auto n) { return n != 0xff; });
        const auto& kits = bank.control->get_drumsets_ref();
        return size_t(index) < kits.size() && kits[size_t(index)].name == patch.name;
    }
    return bank.control->variation(patch.bankMsb)[patch.program] != 0xffff;
}
struct MtWaveSpec { uint16_t id; int frames; };
// Old v1.07 PCM dependencies of the four factory melodic addresses and the full rhythm map.
constexpr std::array<MtWaveSpec, 28> mtGeneratedWaves{{
    {20, 4096}, {38, 4096}, {41, 4096}, {43, 2048}, {44, 4096}, {45, 4096},
    {54, 4096}, {55, 4096}, {56, 4096}, {57, 16384}, {58, 4096}, {59, 8192},
    {60, 4096}, {61, 8192}, {62, 16384}, {63, 2048}, {64, 2048}, {65, 2048},
    {66, 8192}, {67, 2048}, {68, 2048}, {69, 2048}, {70, 4096}, {71, 2048},
    {72, 8192}, {73, 2048}, {82, 2048}, {83, 2048},
}};
struct MtBank {
    static constexpr auto controlHash = "a73a06c23ed38370e58a11fb1b86f7ea4c547061a60d7aa62bae446235fd2dff";
    static constexpr auto pcmHash = "d9164063f293410cf33f2f64cdcea6893b44723fe41938e07ec9aef58b406238";
    using RomImage = std::unique_ptr<const MT32Emu::ROMImage, decltype(&MT32Emu::ROMImage::freeROMImage)>;

    std::vector<uint8_t> control, pcm;
    MT32Emu::ArrayFile controlFile, pcmFile;
    RomImage controlImage, pcmImage;
    std::vector<std::vector<float>> generatedSamples;
    std::vector<MT32Emu::QndPcmWave> generatedPcm;
    std::unordered_set<std::string> generatedPatchIds;
    std::array<std::string, 30> rhythmNames;

    explicit MtBank(const std::filesystem::path& dir)
        : control(checkedFile(dir / "control.rom", controlHash)),
          pcm(checkedFile(dir / "pcm.rom", pcmHash)),
          controlFile(control.data(), control.size()),
          pcmFile(pcm.data(), pcm.size()),
          controlImage(MT32Emu::ROMImage::makeROMImage(&controlFile), &MT32Emu::ROMImage::freeROMImage),
          pcmImage(MT32Emu::ROMImage::makeROMImage(&pcmFile), &MT32Emu::ROMImage::freeROMImage) {
        if (!controlImage || !pcmImage)
            throw std::runtime_error("Munt ROM identity rejected");
        readRhythmNames();
    }

    MtBank(const std::filesystem::path& dir, const GeneratedLibrary& library)
        : control(checkedFile(dir / "control.rom", controlHash)),
          controlFile(control.data(), control.size()),
          pcmFile(nullptr, 0),
          controlImage(MT32Emu::ROMImage::makeROMImage(&controlFile), &MT32Emu::ROMImage::freeROMImage),
          pcmImage(nullptr, &MT32Emu::ROMImage::freeROMImage) {
        if (!controlImage)
            throw std::runtime_error("Munt control ROM identity rejected");
        const bool complete = library.assets.size() == laTonesFullWaveCount;
        if (!complete && library.assets.size() != mtGeneratedWaves.size())
            throw std::runtime_error("Unexpected generated LA Tones wave roster");
        for (const auto& patch : library.patches)
            generatedPatchIds.insert(patch.id);
        generatedSamples.reserve(library.assets.size());
        generatedPcm.reserve(library.assets.size());
        for (size_t i = 0; i < library.assets.size(); ++i) {
            const auto [waveId, frames] = complete ? waveSpec(uint16_t(i)) : mtGeneratedWaves[i];
            const auto id = "mt32-wave-" + juce::String(waveId).paddedLeft('0', 4);
            const auto asset = std::ranges::find(library.assets, id, &GeneratedLibrary::Asset::id);
            if (asset == library.assets.end() || asset->sampleRate != 32000.
                || asset->pcm.getNumChannels() != 1 || asset->pcm.getNumSamples() != frames)
                throw std::runtime_error("Missing or incompatible generated LA Tones asset: " + id.toStdString());
            const auto* samples = asset->pcm.getReadPointer(0);
            const auto& owned = generatedSamples.emplace_back(samples, samples + frames);
            generatedPcm.push_back({waveId, owned.data(), uint32_t(frames)});
        }
        // Munt validates the full table and borrows immutable backing storage
        // from this bank. Each layer holds the bank until its Synth is destroyed.
        readRhythmNames();
    }

    MtWaveSpec waveSpec(uint16_t id) const {
        // Exact old v1.07 control ROM. Each entry stores position, size/loop and tune.
        const auto flags = control[0x3000 + 4 * size_t(id) + 1];
        return {id, 2048 << ((flags & 0x70) >> 4)};
    }

    bool generated() const noexcept { return !pcmImage; }

    bool open(MT32Emu::Synth& synth, MT32Emu::AnalogOutputMode mode) const {
        if (generated())
            return synth.qndOpenGenerated(*controlImage, generatedPcm.data(),
                                          unsigned(generatedPcm.size()), 32, mode);
        return synth.open(*controlImage, *pcmImage, 32, mode);
    }

    void readRhythmNames() {
        MT32Emu::Synth probe;
        probe.selectRendererType(MT32Emu::RendererType_FLOAT);
        if (!open(probe, MT32Emu::AnalogOutputMode_COARSE))
            throw std::runtime_error("Munt rhythm inventory rejected");
        for (unsigned i = 0; i < rhythmNames.size(); ++i) {
            char name[11]{};
            if (!probe.getSoundName(name, 3, uint8_t(i)))
                throw std::runtime_error("Munt rhythm timbre rejected");
            rhythmNames[i] = name;
            while (!rhythmNames[i].empty() && rhythmNames[i].back() == ' ')
                rhythmNames[i].pop_back();
        }
    }
};
#include "LegacyPatchControls.inc"

bool allowed(const gehenna::adel::RenderEvent& e) {
    if(e.type!=gehenna::adel::EventType::midi1 || e.midiSize<1)return false;
    const auto kind=e.midi[0]&0xf0;
    return kind!=0xc0 && kind!=0xf0 &&
        !(kind==0xb0 && (e.midi[1]==0 || e.midi[1]==32 || e.midi[1]==91 || e.midi[1]==93 || e.midi[1]==94));
}
class ScLayer final:public LayerEngine {
    std::shared_ptr<ScBank> bank_;
    qndemu::Arena arena_;
    std::unique_ptr<EmuSC::Synth> synth_;
    uint8_t program_,bankNumber_,channel_;
    PatchControlProfile profile_;
    void configure() {
        synth_->set_param(EmuSC::SystemParam::Volume,(uint8_t)100);
        for(int i=0;i<16;++i) {
            synth_->set_param(EmuSC::PatchParam::ReverbSendLevel,(uint8_t)0,(int8_t)i);
            synth_->set_param(EmuSC::PatchParam::ChorusSendLevel,(uint8_t)0,(int8_t)i);
            synth_->set_param(EmuSC::PatchParam::RxNoteMessage,(uint8_t)(i==channel_),(int8_t)i);
        }
        synth_->set_part_instrument(channel_,program_,bankNumber_);
        synth_->midi_input(0xb0|channel_,7,100);synth_->midi_input(0xb0|channel_,11,127);
    }
public:
    ScLayer(std::shared_ptr<ScBank> bank,const Patch& p,double rate):bank_(std::move(bank)),program_((uint8_t)p.program),bankNumber_((uint8_t)p.bankMsb),channel_(p.object==PatchObject::drumKit?9:0) {
        arena_.instrumentOverride=p.nativeTone;
        qndemu::Scope scope(arena_);
        synth_=std::make_unique<EmuSC::Synth>(*bank_->control,*bank_->wave);
        synth_->set_audio_format((uint32_t)rate,2);configure();
        profile_=scProfile(*bank_,*synth_,p);
    }
    const PatchControlProfile& patchControlProfile() const noexcept override { return profile_; }
    void setPatchShape(const PatchShape& shape) noexcept override { arena_.shape=permittedShape(shape,profile_); }
    ~ScLayer() override {qndemu::Scope scope(arena_);synth_.reset();}
    void reset() noexcept override {
        qndemu::Scope scope(arena_);
        synth_->panic();synth_->reset(EmuSC::Synth::SoundMap::GS,true);
        synth_->qnd_clear_buffer();arena_.random=0x55a123u;
        arena_.portaBase.fill(0);arena_.portaIndex=-1;arena_.portaTarget=0;
        configure();
    }
    void render(std::span<float> l,std::span<float> r,std::span<const gehenna::adel::RenderEvent> events) noexcept override {
        qndemu::Scope scope(arena_);size_t event=0;
        for(size_t i=0;i<l.size();++i) {
            while(event<events.size() && events[event].sampleOffset<=i) {
                const auto& e=events[event++];
                if(allowed(e)) {
                    synth_->midi_input((e.midi[0]&0xf0)|channel_,e.midi[1],e.midi[2]);
                    if((e.midi[0]&0xf0)==0xb0 && e.midi[1]==121)configure();
                }
            }
            synth_->get_next_frame(l[i],r[i]);
        }
    }
};
struct QuietReport:MT32Emu::ReportHandler {
    void printDebug(const char*,va_list) override {}
    void showLCDMessage(const char*) override {}
};
class MtLayer final:public LayerEngine {
    std::shared_ptr<MtBank> bank_;
    QuietReport report_;
    MT32Emu::Synth synth_{&report_};
    std::unique_ptr<MT32Emu::SampleRateConverter> converter_;
    std::vector<float> scratch_;
    uint8_t program_,channel_,timbreGroup_;
    uint64_t outputFrames_ = 0;
    uint32_t synthOrigin_ = 0;
    PatchControlProfile profile_;
    MT32Emu::TimbreParam original_{};
    PatchShape shape_{},queuedShape_{};
    std::array<uint8_t,256> pendingTimbre_{};
    bool pendingShape_=false;
    void queueShape() noexcept {
        if(!pendingShape_)return;
        const auto frame=static_cast<uint64_t>(std::llround(converter_->convertOutputToSynthTimestamp(double(outputFrames_))));
        if(synth_.playSysex(pendingTimbre_.data(),unsigned(pendingTimbre_.size()),synthOrigin_+uint32_t(frame))){pendingShape_=false;queuedShape_=shape_;}
    }
    void prepareShape() noexcept {
        if(shape_==queuedShape_){pendingShape_=false;return;}
        auto timbre=original_;
        for(unsigned i=0;i<4;++i) {
            if(!(timbre.common.partialMute&(1u<<i)))continue;
            auto& p=timbre.partial[i];
            const auto adjust=[](uint8_t code,float amount,int scale,int ceiling) {
                return uint8_t(std::clamp(int(code)+int(std::lround(amount*scale)),0,ceiling));
            };
            for(unsigned stage=0;stage<5;++stage) {
                unsigned c=stage==0?0:stage<4?1:2;
                p.tva.envTime[stage]=adjust(p.tva.envTime[stage],shape_.values[c],50,100);
                if(!mtPcm(timbre,i)&&p.tvf.envDepth!=0)p.tvf.envTime[stage]=adjust(p.tvf.envTime[stage],shape_.values[c+3],50,100);
            }
            if(!mtPcm(timbre,i)) {
                p.tvf.cutoff=adjust(p.tvf.cutoff,shape_.values[6],50,100);
                p.tvf.resonance=adjust(p.tvf.resonance,shape_.values[7],15,30);
            }
        }
        static_assert(sizeof(timbre)==246);
        constexpr uint8_t header[]{0xf0,0x41,0x10,0x16,0x12,0x04,0x00,0x00};
        std::copy(std::begin(header),std::end(header),pendingTimbre_.begin());
        std::memcpy(pendingTimbre_.data()+8,&timbre,sizeof(timbre));
        unsigned sum=0;for(unsigned i=5;i<254;++i)sum+=pendingTimbre_[i];
        pendingTimbre_[254]=uint8_t((-sum)&127);pendingTimbre_[255]=0xf7;pendingShape_=true;
    }
    void configure() {
        synth_.setReverbEnabled(false);synth_.setReverbOverridden(true);
        if(channel_!=9) {
            synth_.playMsgNow(0xc1u | (uint32_t(program_)<<8));
            if(timbreGroup_==3) {
                // Native Patch Temporary, part 1: select Rhythm timbre group.
                uint8_t message[]{0xf0,0x41,0x10,0x16,0x12,0x03,0,0,3,program_,0,0xf7};
                message[10]=uint8_t((128-((6+program_)&127))&127);
                synth_.playSysexNow(message,sizeof(message));
            }
        }
        synth_.playMsgNow((0xb0u|channel_) | (7u<<8) | (100u<<16));
        synth_.playMsgNow((0xb0u|channel_) | (11u<<8) | (127u<<16));
    }
public:
    MtLayer(std::shared_ptr<MtBank> bank,const Patch& p,double rate,uint32_t block):bank_(std::move(bank)),scratch_(std::max(block,256u)*2),program_((uint8_t)p.program),channel_(p.object==PatchObject::drumKit?9:1),timbreGroup_(uint8_t(p.bankMsb)) {
        synth_.selectRendererType(MT32Emu::RendererType_FLOAT);
        if(!bank_->open(synth_, MT32Emu::SampleRateConverter::getBestAnalogOutputMode(rate)))
            throw std::runtime_error("Munt could not open MT-32 v1.07");
        synth_.preallocateReverbMemory(true);
        synth_.setMIDIDelayMode(MT32Emu::MIDIDelayMode_IMMEDIATE);
        // Queue storage is prepared off audio. The renderer retries note-ons
        // after native TVA abort ramps; playMsgNow would lose those notes.
        synth_.setMIDIEventQueueSize(4096);
        synth_.configureMIDIEventQueueSysexStorage(4096*256+1);
        synth_.setOutputGain(1.f);
        converter_=std::make_unique<MT32Emu::SampleRateConverter>(synth_,rate,MT32Emu::SamplerateConversionQuality_BEST);
        configure();
        synth_.readMemory(0x10000u,sizeof(original_),reinterpret_cast<MT32Emu::Bit8u*>(&original_));
        profile_=mtProfile(original_,p);
    }
    const PatchControlProfile& patchControlProfile() const noexcept override { return profile_; }
    void setPatchShape(const PatchShape& value) noexcept override {
        const auto permitted=permittedShape(value,profile_);
        if(permitted==shape_)return;
        shape_=permitted;prepareShape();
    }
    void reset() noexcept override {
        // Native reset deactivates voices and restores RAM in-place. Reverb
        // storage was preallocated at prepare; no reopen/delete/new on audio.
        // Munt's reset does not clear pending MIDI. Flush first, then erase the
        // resulting voices, so queued retriggers cannot revive after panic.
        synth_.flushMIDIQueue();
        constexpr uint8_t resetMessage[]{0xf0,0x41,0x10,0x16,0x12,0x7f,0,0,1,0xf7};
        synth_.playSysexNow(resetMessage,sizeof(resetMessage));configure();
        // Flush the short resampler history after a panic, without reallocating.
        for(int i=0;i<4;++i)converter_->getOutputSamples(scratch_.data(),256);
        outputFrames_=0;
        synthOrigin_=synth_.getInternalRenderedSampleCount();
        pendingShape_=false;queuedShape_={};if(shape_!=PatchShape{})prepareShape();
    }
    void render(std::span<float> l,std::span<float> r,std::span<const gehenna::adel::RenderEvent> events) noexcept override {
        if(l.size()!=r.size())return;
        queueShape();
        // Enqueue the whole block before rendering: the converter can fetch
        // native samples ahead of the requested output position. Use one
        // absolute output timeline, not its prefetched clock at each callback.
        for(const auto& e:events) {
            if(allowed(e) && e.sampleOffset<l.size()) {
                const auto nativeFrame=static_cast<uint64_t>(std::llround(
                    converter_->convertOutputToSynthTimestamp(double(outputFrames_+e.sampleOffset))));
                const auto timestamp=synthOrigin_+static_cast<uint32_t>(nativeFrame);
                if(!synth_.playMsg((e.midi[0]&0xf0u)|channel_|(uint32_t(e.midi[1])<<8)|(uint32_t(e.midi[2])<<16),timestamp)) {
                    reset();std::fill(l.begin(),l.end(),0.f);std::fill(r.begin(),r.end(),0.f);return;
                }
            }
        }
        // Native CC121 preserves the patch and volume. Sending another program
        // change here would force even physically held TVA/TVF envelopes off.
        for(size_t pos=0;pos<l.size();) {
            const auto count=std::min(l.size()-pos,scratch_.size()/2);
            converter_->getOutputSamples(scratch_.data(),static_cast<unsigned>(count));
            for(size_t i=0;i<count;++i) {l[pos+i]=scratch_[2*i];r[pos+i]=scratch_[2*i+1];}
            pos+=count;
        }
        outputFrames_+=l.size();
    }
};
}
struct LegacyBanks::Impl {
    std::shared_ptr<ScBank> sc;
    std::shared_ptr<MtBank> mt;
    std::string errors;
};
LegacyBanks::LegacyBanks(const std::filesystem::path& folder) {
    auto scDir = folder / "SC-55/v1.21";
    auto mtDir = folder / "Roland-LA/MT-32/old-v1.07";
#ifdef QND_DEFAULT_SC55_DIR
    if (!std::filesystem::exists(scDir / "control.rom"))
        scDir = QND_DEFAULT_SC55_DIR;
#endif
#ifdef QND_DEFAULT_ASSET_DIR
    if (!std::filesystem::exists(mtDir / "control.rom"))
        mtDir = std::filesystem::path(QND_DEFAULT_ASSET_DIR) / "Roland-LA/MT-32/old-v1.07";
#endif
    std::string key=scDir.string()+"|"+mtDir.string();
    for(const auto& dir:{scDir,mtDir}) for(const auto* name:{"control.rom","cpu.rom","pcm.rom","wave-a.rom","wave-b.rom","wave-c.rom"}) {
        std::error_code ec;const auto time=std::filesystem::last_write_time(dir/name,ec);
        key+="|"+std::to_string(ec?0:time.time_since_epoch().count());
    }
    static std::mutex cacheMutex;static std::weak_ptr<Impl> cache;static std::string cacheKey;
    std::lock_guard lock(cacheMutex);
    if(cacheKey==key)impl_=cache.lock();
    if(impl_)return;
    impl_=std::make_shared<Impl>();
    try {impl_->sc=std::make_shared<ScBank>(scDir);}catch(const std::exception& e){impl_->errors="SC-55: "+std::string(e.what());}
    catch(const std::string& e){impl_->errors="SC-55: "+e;}
    try {impl_->mt=std::make_shared<MtBank>(mtDir);}catch(const std::exception& e){impl_->errors+=" MT-32: "+std::string(e.what());}
    cache=impl_;cacheKey=key;
}
LegacyBanks::~LegacyBanks()=default;
LegacyBanks::LegacyBanks(const std::filesystem::path& controls, const GeneratedLibrary& library)
    : LegacyBanks(controls, &library, {}, nullptr) {}
LegacyBanks::LegacyBanks(const std::filesystem::path& sc55Directory, const GeneratedLibrary* sc55,
                         const std::filesystem::path& mt32Directory, const GeneratedLibrary* mt32)
    : impl_(std::make_shared<Impl>()) {
    if (sc55)
        impl_->sc = std::make_shared<ScBank>(sc55Directory, *sc55);
    if (mt32)
        impl_->mt = std::make_shared<MtBank>(mt32Directory, *mt32);
}
std::string LegacyBanks::status() const{return impl_->errors;}
bool LegacyBanks::supports(const Patch& p) const {
    if(p.id.starts_with("roland.mt32.")&&impl_->mt) {
        if (impl_->mt->generated() && (p.bankLsb != 8 || !impl_->mt->generatedPatchIds.contains(p.id)))
            return false;
        if(p.object==PatchObject::drumKit)return p.id=="roland.mt32.old-v107.drums.factory";
        if(p.bankMsb==3)return p.program>=0&&p.program<30&&p.name==impl_->mt->rhythmNames[size_t(p.program)];
        return p.bankMsb==0&&p.program>=0&&p.program<128;
    }
    return impl_->sc && scSupports(*impl_->sc, p);
}

void writeMt32CacheProjection(std::ostream& stream, const std::filesystem::path& media, bool complete) {
    const MtBank bank(media);
    MT32Emu::Synth probe;
    probe.selectRendererType(MT32Emu::RendererType_FLOAT);
    if (!bank.open(probe, MT32Emu::AnalogOutputMode_COARSE))
        throw std::runtime_error("Could not open owner LA Tones media for projection");
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    const auto littleEndianWord = [&](uint32_t value) {
        const std::array bytes{uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
        stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    stream.write(complete ? "QNLA3202" : "QNLA3201", 8);
    const auto count = complete ? size_t(laTonesFullWaveCount) : mtGeneratedWaves.size();
    littleEndianWord(uint32_t(count));
    std::vector<float> pcm;
    for (size_t i = 0; i < count; ++i) {
        const auto [waveId, frames] = complete ? bank.waveSpec(uint16_t(i)) : mtGeneratedWaves[i];
        pcm.resize(size_t(frames));
        if (!probe.qndCopyDecodedWave(waveId, pcm.data(), uint32_t(frames)))
            throw std::runtime_error("Could not decode owner LA Tones wave " + std::to_string(waveId));
        littleEndianWord(waveId);
        littleEndianWord(uint32_t(frames));
        if constexpr (std::endian::native == std::endian::little) {
            stream.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(pcm.size() * sizeof(float)));
        } else {
            for (const float sample : pcm)
                littleEndianWord(std::bit_cast<uint32_t>(sample));
        }
    }
    if (!stream)
        throw std::runtime_error("Could not complete the LA Tones projection stream");
}

void writeSc55CacheProjection(std::ostream& stream, const std::filesystem::path& media,
                              std::span<const Patch> catalog) {
    ScBank bank(media);
    auto& control = *bank.control;
    auto arena = std::make_unique<qndemu::Arena>();
    qndemu::Scope scope(*arena);
    EmuSC::Synth probe(control, *bank.wave);
    probe.set_audio_format(32000, 2);
    static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);
    const auto integer = [&](uint32_t value) {
        stream.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    struct Route { int instrument{-1}, sample{-1}; };
    struct Region { int low, high, partial; Route route; };

    stream.write("QNSC5501", 8);
    integer(uint32_t(control.numSampleSets()));
    for (int id = 0; id < control.numSampleSets(); ++id) {
        const auto& sample = control.sample(id);
        const auto& decoded = bank.wave->samples(uint16_t(id)).samplesF;
        const size_t frames = size_t(sample.sampleLen) + 1;
        if (decoded.size() < frames || sample.loopMode > 2 || sample.rootKey > 127)
            throw std::runtime_error("Unexpected SC-55 source sample geometry");
        integer(uint32_t(frames));
        integer(sample.loopMode);
        integer(sample.loopLen);
        integer(sample.rootKey);
        integer(sample.pitchInit);
        integer(sample.pitchSust);
        stream.write(reinterpret_cast<const char*>(decoded.data()), std::streamsize(frames * sizeof(float)));
    }

    integer(uint32_t(std::count_if(catalog.begin(), catalog.end(), [&](const auto& p) { return scSupports(bank, p); })));
    for (const auto& patch : catalog) {
        if (!scSupports(bank, patch)) continue;
        const bool drum = patch.object == PatchObject::drumKit;
        const int part = drum ? 9 : 0;
        if (drum) probe.set_part_instrument(uint8_t(part), uint8_t(patch.program), uint8_t(patch.bankMsb));
        const auto* kit = drum ? &control.drumSet(probe.get_param(EmuSC::PatchParam::ToneNumber, int8_t(part))) : nullptr;
        const auto instrumentAt = [&](int key) {
            if (kit != nullptr) return int(kit->preset[key]);
            return patch.nativeTone >= 0 ? patch.nativeTone : int(control.variation(patch.bankMsb)[patch.program]);
        };
        std::vector<Region> regions;
        for (unsigned partial = 0; partial < 2; ++partial) {
            std::array<Route, 128> routes{};
            for (int key = 0; key < 128; ++key) {
                const int index = instrumentAt(key);
                if (index == 0xffff) continue;
                if (index < 0 || index >= control.numInstruments())
                    throw std::runtime_error("SC-55 instrument route is out of range");
                const auto& instrument = control.instrument(index);
                if (!(instrument.partialsUsed & (1u << partial))
                    || instrument.partials[partial].partialIndex == 0xffff) continue;
                const int sample = probe.qnd_sample_for_key(index, int(partial), key, part);
                if (sample == 0xffff) continue;
                if (sample < 0 || sample >= control.numSampleSets())
                    throw std::runtime_error("SC-55 key route contains an invalid sample");
                routes[size_t(key)] = {index, sample};
            }
            for (int low = 0; low < 128;) {
                const auto route = routes[size_t(low)];
                int high = low;
                while (high < 127 && routes[size_t(high + 1)].instrument == route.instrument
                                  && routes[size_t(high + 1)].sample == route.sample) ++high;
                if (route.sample >= 0) regions.push_back({low, high, int(partial), route});
                low = high + 1;
            }
        }
        if (regions.empty()) throw std::runtime_error("Missing SC-55 sample routes: " + patch.id);
        integer(uint32_t(patch.id.size()));
        stream.write(patch.id.data(), std::streamsize(patch.id.size()));
        integer(uint32_t(regions.size()));
        for (const auto& region : regions) {
            integer(uint32_t(region.low));
            integer(uint32_t(region.high));
            integer(uint32_t(region.partial));
            integer(uint32_t(region.route.instrument));
            integer(uint32_t(region.route.sample));
        }
    }
    if (!stream) throw std::runtime_error("Could not complete the SC-55 projection stream");
}
std::unique_ptr<LayerEngine> LegacyBanks::create(const Patch& p,double rate,uint32_t block) const {
    if(!supports(p))return {};
    if(p.id.starts_with("roland.mt32."))return std::make_unique<MtLayer>(impl_->mt,p,rate,block);
    return std::make_unique<ScLayer>(impl_->sc,p,rate);
}
}
