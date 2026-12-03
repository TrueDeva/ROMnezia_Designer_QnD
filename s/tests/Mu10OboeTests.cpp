#include "BackendLibrary.h"
#include "Mu10OboeControls.h"
#include "PluginProcessor.h"
#include "PresetLibrary.h"
#include "mu10_experimental_backend.h"
#include "mu10_experimental_pitch.h"
#include "mu10_experimental_envelope.h"
#include "mu10_experimental_filter.h"
#include "reference/mu10/OboeTva.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(_WIN32)
#include <malloc.h>
#endif

// App-side admission of the bounded MAME software-reference Oboe. These
// integration/lifecycle checks do not assert native SWP00 or hardware parity.
namespace callbackHeap {
inline thread_local bool active=false;
inline thread_local std::size_t allocations=0,deallocations=0;
}
void* operator new(std::size_t n) {
    if(callbackHeap::active)++callbackHeap::allocations;
    if(auto* p=std::malloc(n?n:1))return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {return ::operator new(n);}
void operator delete(void* p) noexcept {
    if(p&&callbackHeap::active)++callbackHeap::deallocations;
    std::free(p);
}
void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete(void* p,std::size_t) noexcept {::operator delete(p);}
void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}
void* operator new(std::size_t n,std::align_val_t alignment) {
    if(callbackHeap::active)++callbackHeap::allocations;
    void* p=nullptr;
#if defined(_WIN32)
    p=_aligned_malloc(n?n:1,std::size_t(alignment));
#else
    if(posix_memalign(&p,std::size_t(alignment),n?n:1)!=0)p=nullptr;
#endif
    if(p)return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n,std::align_val_t a) {return ::operator new(n,a);}
void operator delete(void* p,std::align_val_t) noexcept {
    if(p&&callbackHeap::active)++callbackHeap::deallocations;
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void* p,std::align_val_t a) noexcept {::operator delete(p,a);}
void operator delete(void* p,std::size_t,std::align_val_t a) noexcept {::operator delete(p,a);}
void operator delete[](void* p,std::size_t,std::align_val_t a) noexcept {::operator delete(p,a);}

namespace {
using Event=gehenna::adel::RenderEvent;
constexpr char patchIdentity[]="yamaha.mu10.experimental.msb000.pc068";
std::size_t checks=0;
void require(bool condition,const char* why) {
    ++checks;
    if(!condition)throw std::runtime_error(why);
}
void testRetainedSoftwareReferenceTva() {
    // These schedules and checksums come from retained MAME state traces.
    // This checks the bundled C11 core, not the complete audible voice path.
    const auto nativeMode=[](mu10_experimental_envelope_mode mode)->std::uint32_t {
        return mode==MU10_EXPERIMENTAL_ENVELOPE_ATTACK?0U:
            mode==MU10_EXPERIMENTAL_ENVELOPE_DECAY?2U:3U;
    };
    std::uint32_t totalRows=0;
    for(const auto& capture:mu10_tva_reference::cases) {
        const bool upper=capture.key>=87U;
        mu10_experimental_envelope_state state{};
        require(mu10_experimental_envelope_init(&state,upper?0xe0U:0x7fU,
                upper?0xffU:0U,0x22U,0U)==MU10_EXPERIMENTAL_ENVELOPE_OK,
            "Retained Oboe TVA initialization failed");
        std::uint64_t digest=14695981039346656037ULL;
        for(auto counter=capture.first;counter<=capture.terminal;++counter) {
            if(counter==capture.decayUpdate) {
                // Low-bit firmware refresh updates registers without
                // restarting the already-DONE envelope's mode or level.
                state.decay_speed=0x1aU;state.decay_level=0x08U;
            }
            if(counter==capture.noteOff)
                mu10_experimental_envelope_note_off(&state,upper?0xd0U:0xccU,0xffU);
            if(counter==capture.service)state.decay_speed=upper?0x50U:0x4cU;
            const auto modeBefore=nativeMode(state.mode);
            const auto levelBefore=state.level;
            const auto output=mu10_experimental_envelope_step(&state,counter&31U);
            const auto active=std::uint32_t(mu10_experimental_envelope_active(&state));
            const std::array<std::uint32_t,11> words{{counter,modeBefore,levelBefore,
                state.attack_speed,state.attack_level,state.decay_speed,state.decay_level,
                output,nativeMode(state.mode),state.level,active}};
            for(const auto word:words)for(unsigned shift=0;shift<32U;shift+=8U) {
                digest^=(word>>shift)&255U;
                digest*=1099511628211ULL;
            }
            require(active==std::uint32_t(counter!=capture.terminal),
                "Retained Oboe TVA retired at a different sample");
            if(!upper&&modeBefore==0U)
                require(output==0U,"Timed Oboe attack returned its counter as attenuation");
        }
        require(capture.rows==capture.terminal-capture.first+1U&&digest==capture.digest,
            "Bundled Oboe TVA differs from the retained software-reference state stream");
        totalRows+=capture.rows;
    }
    require(totalRows==213854U,"Incomplete four-case Oboe TVA regression");
    for(const auto [velocity,expected]:std::array<std::array<std::uint8_t,2>,3>{{
            {{1U,0xd6U}},{{64U,0x34U}},{{127U,0x16U}}}}) {
        std::uint8_t lower{},upper{};
        require(mu10_experimental_oboe_glo(velocity,0,&lower)==MU10_EXPERIMENTAL_ENVELOPE_OK&&
                mu10_experimental_oboe_glo(velocity,4,&upper)==MU10_EXPERIMENTAL_ENVELOPE_OK&&
                lower==expected&&upper==expected+4U,
            "Oboe GLO register curve lost the separately observed key-zone offset");
    }
}
void testZonePitchVectorStartsEmpty() {
    romnezia::mu10::experimental::PianoPcmZone zone;
    require(zone.pitchStepsQ15.empty(),
        "A new pitch zone must not include an implicit seed that shifts per-key steps");
    zone.pitchStepsQ15.reserve(2);
    zone.pitchStepsQ15.push_back(mu10_mame_swp00_pitch_step_q15(0xf598U));
    zone.pitchStepsQ15.push_back(mu10_mame_swp00_pitch_step_q15(0xf5edU));
    require(zone.pitchStepsQ15.size()==2&&zone.pitchStepsQ15[0]==0x2cc0U&&
            zone.pitchStepsQ15[1]==0x2f68U,
        "The first appended key-62 pitch step must occupy lookup index zero");
}
void testSettledOboePitchWord() {
    require(mu10_mame_swp00_pitch_step_q15(0xf5f8U)==0x2fc0U,
        "Key 62 must use the settled MAME-reference pitch write, not the initial row word");
    require(mu10_mame_swp00_pitch_step_q15(0x0439U)==0x4390U,
        "Key 68 must use the settled recurring MAME-reference pitch write");
}
void testSoftwareReferencePitchStep() {
    constexpr std::array<std::uint16_t,10> words{
        0x2483U,0x24c8U,0x2511U,0x255eU,0x25b0U,
        0x2606U,0x2662U,0x26c3U,0x272aU,0x2797U};
    constexpr std::array<std::uint32_t,10> expected{
        0x120c0U,0x13200U,0x14440U,0x15780U,0x16c00U,
        0x18180U,0x19880U,0x1b0c0U,0x1ca80U,0x1e5c0U};
    for(std::size_t i=0;i<words.size();++i) {
        const auto step=mu10_mame_swp00_pitch_step_q15(words[i]);
        require(step==expected[i],
            "SWP00 software-reference step lost a high-key whole-sample increment");
        require(step>0xffffU,"High-key SWP00 increment was narrowed to 16 bits");
        if(i>0)require(step>expected[i-1],"High-key pitch steps are not strictly increasing");
    }
    require(mu10_mame_swp00_pitch_step_q15(0xd797U)==0x0f2eU,
        "Key 36 must use the settled MAME-reference pitch write");
    constexpr std::array<std::uint16_t,11> upperWords{
        0x3405U,0x26cfU,0x2737U,0x27a5U,0x340cU,0x344aU,
        0x348bU,0x34d1U,0x351aU,0x3568U,0x35baU};
    constexpr std::array<std::uint32_t,11> upperSteps{
        0x20280U,0x1b3c0U,0x1cdc0U,0x1e940U,0x20600U,0x22500U,
        0x24580U,0x26880U,0x28d00U,0x2b400U,0x2dd00U};
    for(std::size_t i=0;i<upperWords.size();++i)
        require(mu10_mame_swp00_pitch_step_q15(upperWords[i])==upperSteps[i],
            "Upper-key captured pitch word differs from its full-width MAME step");
    constexpr std::array<std::uint16_t,24> lowerWords{
        0xb71cU,0xb789U,0xb7fbU,0xc43aU,0xc47bU,0xc4bfU,0xc507U,0xc554U,
        0xc5a5U,0xc5fbU,0xc656U,0xc6b6U,0xc71cU,0xc789U,0xc7fbU,0xd43aU,
        0xd47bU,0xd4bfU,0xd507U,0xd554U,0xd5a5U,0xd5fbU,0xd656U,0xd6b6U};
    constexpr std::array<std::uint32_t,24> lowerSteps{
        0x038eU,0x03c4U,0x03fdU,0x043aU,0x047bU,0x04bfU,0x0507U,0x0554U,
        0x05a5U,0x05fbU,0x0656U,0x06b6U,0x071cU,0x0789U,0x07fbU,0x0874U,
        0x08f6U,0x097eU,0x0a0eU,0x0aa8U,0x0b4aU,0x0bf6U,0x0cacU,0x0d6cU};
    for(std::size_t i=0;i<lowerWords.size();++i)
        require(mu10_mame_swp00_pitch_step_q15(lowerWords[i])==lowerSteps[i],
            "Lower-key captured pitch word differs from its MAME step");
}
Event midi(unsigned frame,unsigned status,unsigned a,unsigned b=0) {
    Event e{};e.sampleOffset=frame;e.type=gehenna::adel::EventType::midi1;
    e.midi={std::uint8_t(status),std::uint8_t(a),std::uint8_t(b)};
    e.midiSize=std::uint8_t((status&0xf0U)==0xc0U?2:3);
    return e;
}
struct Audio {
    std::vector<float> left,right;
    explicit Audio(std::size_t n):left(n),right(n){}
    bool operator==(const Audio& b) const {return left==b.left&&right==b.right;}
};
double energy(const Audio& audio,std::size_t begin=0,std::size_t end=SIZE_MAX) {
    double value=0;
    for(auto n=begin;n<std::min(end,audio.left.size());++n)
        value+=double(audio.left[n])*audio.left[n]+double(audio.right[n])*audio.right[n];
    return value;
}
double difference(const Audio& a,const Audio& b,std::size_t begin=0,std::size_t end=SIZE_MAX) {
    require(a.left.size()==b.left.size(),"Comparison length differs");
    double value=0;
    for(auto n=begin;n<std::min(end,a.left.size());++n)
        value=std::max({value,std::abs(double(a.left[n])-b.left[n]),
            std::abs(double(a.right[n])-b.right[n])});
    return value;
}
Audio renderProcessorNote(const juce::File& mediaFolder,int patchIndex,int sourceKey,int transpose) {
    qnd::Processor processor;
    require(processor.loadMediaFolder(mediaFolder),"QnD processor could not load exact owner media");
    for(int layer=0;layer<qnd::Processor::layerCount;++layer)processor.clearLayer(layer);
    for(int effect=0;effect<qnd::Processor::effectCount;++effect) {
        processor.setMasterEffect(effect,qnd::Processor::off);
        processor.setMasterAmount(effect,0.f);
    }
    require(processor.assignPatch(0,patchIndex),"QnD processor could not assign experimental Oboe");
    processor.setLayerGain(0,0.f);
    processor.setLayerPan(0,0.f);
    processor.setLayerTranspose(0,transpose);
    processor.setLayerMute(0,false);
    processor.setLayerSolo(0,false);
    processor.setMasterAmp(0.f);
    processor.setMasterGain(0.f);
    for(int effect=0;effect<qnd::Processor::effectCount;++effect)
        processor.setLayerEffect(0,effect,0.f);
    processor.prepareToPlay(44100.,512);

    constexpr int totalFrames=8192,noteOffFrame=4096;
    Audio output(totalFrames);
    for(int position=0;position<totalFrames;position+=512) {
        juce::AudioBuffer<float> buffer(2,512);
        juce::MidiBuffer midiBuffer;
        if(position==0)midiBuffer.addEvent(juce::MidiMessage::noteOn(1,sourceKey,juce::uint8(100)),0);
        if(position<=noteOffFrame&&noteOffFrame<position+512)
            midiBuffer.addEvent(juce::MidiMessage::noteOff(1,sourceKey),noteOffFrame-position);
        processor.processBlock(buffer,midiBuffer);
        for(int frame=0;frame<512;++frame) {
            const auto outFrame=std::size_t(position+frame);
            output.left[outFrame]=buffer.getSample(0,frame);
            output.right[outFrame]=buffer.getSample(1,frame);
        }
    }
    return output;
}
void testApplicationTranspose(const juce::File& mediaFolder) {
    qnd::Processor catalog;
    require(catalog.loadMediaFolder(mediaFolder),"QnD processor catalog media did not load");
    std::size_t patchIndex=catalog.patches().size(),matches=0;
    for(std::size_t i=0;i<catalog.patches().size();++i)
        if(catalog.patches()[i].id==patchIdentity){patchIndex=i;++matches;}
    require(matches==1&&catalog.patches()[patchIndex].available,
        "QnD processor did not expose exactly one playable experimental Oboe");
    const auto transposed=renderProcessorNote(mediaFolder,int(patchIndex),60,-24);
    const auto direct=renderProcessorNote(mediaFolder,int(patchIndex),36,0);
    require(energy(transposed)>0.&&energy(direct)>0.,"Transposed application-path comparison is silent");
    require(transposed==direct,
        "MIDI 60 at layer transpose -24 differs from direct MIDI 36 through QnD Oboe");
}
Audio take(qnd::LayerEngine& engine,std::span<const Event> timeline,
    std::size_t frames,std::span<const unsigned> partitions) {
    Audio audio(frames);
    std::array<Event,96> events{};
    std::size_t position=0,next=0,partition=0;
    while(position<frames) {
        const auto count=std::min<std::size_t>(partitions[partition++%partitions.size()],frames-position);
        std::size_t eventCount=0;
        while(next<timeline.size()&&timeline[next].sampleOffset<position+count) {
            require(timeline[next].sampleOffset>=position,"Unsorted timeline");
            require(eventCount<events.size(),"Fixture event budget exceeded");
            events[eventCount]=timeline[next++];
            events[eventCount++].sampleOffset-=std::uint32_t(position);
        }
        callbackHeap::active=true;
        engine.render(std::span(audio.left).subspan(position,count),
            std::span(audio.right).subspan(position,count),std::span(events).first(eventCount));
        callbackHeap::active=false;
        position+=count;
    }
    for(std::size_t i=0;i<frames;++i)
        require(std::isfinite(audio.left[i])&&std::isfinite(audio.right[i]),"Nonfinite MU-10 output");
    return audio;
}
void writeD4ReferenceWav(const std::filesystem::path& path,
    qnd::BackendLibrary& library,std::size_t index) {
    constexpr std::uint32_t sampleRate=44100U,frames=220500U;
    auto layer=library.createEngine(index,sampleRate,512U);
    require(bool(layer),"D4 diagnostic could not create the Oboe layer");
    const std::array events{midi(0U,0x90U,62U,80U)};
    constexpr std::array<unsigned,1> partitions{512U};
    const auto audio=take(*layer,events,frames,partitions);
    std::ofstream file(path,std::ios::binary|std::ios::trunc);
    require(bool(file),"Could not create D4 diagnostic WAV");
    const auto put16=[&](std::uint16_t v){file.put(char(v&0xffU));file.put(char((v>>8U)&0xffU));};
    const auto put32=[&](std::uint32_t v){put16(std::uint16_t(v&0xffffU));put16(std::uint16_t(v>>16U));};
    constexpr std::uint32_t dataBytes=frames*2U*2U;
    file.write("RIFF",4);put32(36U+dataBytes);file.write("WAVEfmt ",8);
    put32(16U);put16(1U);put16(2U);put32(sampleRate);put32(sampleRate*4U);
    put16(4U);put16(16U);file.write("data",4);put32(dataBytes);
    const auto putSample=[&](float sample) {
        const auto pcm=std::int16_t(std::lrint(std::clamp(sample,-1.0f,1.0f)*32767.0f));
        put16(std::uint16_t(pcm));
    };
    for(std::uint32_t i=0;i<frames;++i) {
        putSample(audio.left[i]);putSample(audio.right[i]);
    }
    require(bool(file),"Failed while writing D4 diagnostic WAV");
}
void writeOboeKeyReferenceWav(const std::filesystem::path& path,
    qnd::BackendLibrary& library,std::size_t index,int key) {
    constexpr std::uint32_t sampleRate=44100U,frames=661500U,noteOffFrame=88200U;
    auto layer=library.createEngine(index,sampleRate,512U);
    require(bool(layer),"Key diagnostic could not create the Oboe layer");
    const std::array events{midi(0U,0x90U,std::uint8_t(key),80U),
        midi(noteOffFrame,0x80U,std::uint8_t(key),0U)};
    constexpr std::array<unsigned,1> partitions{512U};
    const auto audio=take(*layer,events,frames,partitions);
    std::ofstream file(path,std::ios::binary|std::ios::trunc);
    require(bool(file),"Could not create key diagnostic WAV");
    const auto put16=[&](std::uint16_t v){file.put(char(v&0xffU));file.put(char((v>>8U)&0xffU));};
    const auto put32=[&](std::uint32_t v){put16(std::uint16_t(v&0xffffU));put16(std::uint16_t(v>>16U));};
    constexpr std::uint32_t dataBytes=frames*2U*2U;
    file.write("RIFF",4);put32(36U+dataBytes);file.write("WAVEfmt ",8);
    put32(16U);put16(1U);put16(2U);put32(sampleRate);put32(sampleRate*4U);
    put16(4U);put16(16U);file.write("data",4);put32(dataBytes);
    const auto putSample=[&](float sample) {
        const auto pcm=std::int16_t(std::lrint(std::clamp(sample,-1.0f,1.0f)*32767.0f));
        put16(std::uint16_t(pcm));
    };
    for(std::uint32_t i=0;i<frames;++i) {
        putSample(audio.left[i]);putSample(audio.right[i]);
    }
    require(bool(file),"Failed while writing key diagnostic WAV");
}
constexpr std::array<unsigned,1> uniform{512};
constexpr std::array<unsigned,7> varied{1,7,32,63,127,257,512};
std::unique_ptr<qnd::LayerEngine> make(qnd::BackendLibrary& library,std::size_t index,double rate=44100.) {
    auto result=library.createEngine(index,rate,512);
    require(bool(result),"App factory did not create the Oboe layer");
    return result;
}
void guardedReset(qnd::LayerEngine& engine) {
    callbackHeap::active=true;engine.reset();callbackHeap::active=false;
}
unsigned positiveCrossings(const Audio& audio,std::size_t begin,std::size_t end) {
    unsigned result=0;
    for(auto i=begin+1;i<end;++i)
        if(audio.left[i-1]<=0.f&&audio.left[i]>0.f)++result;
    return result;
}
bool oboeControlAvailable(qnd::PatchControl id) {
    return id==qnd::PatchControl::tvaAttack||id==qnd::PatchControl::tvaRelease
        ||id==qnd::PatchControl::cutoff||id==qnd::PatchControl::resonance;
}

void testProfileAndCoverage(qnd::BackendLibrary& library,std::size_t index,bool generated,bool fullRange) {
    const auto& patch=library.patches()[index];
    require(patch.id==patchIdentity&&patch.name=="Oboe"&&patch.program==68&&
        patch.bankMsb==0&&patch.bankLsb==0&&patch.object==qnd::PatchObject::melodic,
        "Experimental patch identity/coordinate changed");
    auto layer=make(library,index);
    const auto& profile=layer->patchControlProfile();
    require(profile.patchId==patchIdentity,"Profile lost exact experimental identity");
    if(!generated)
        require(!profile.sourceFingerprints.empty(),"Profile has no prepared source identity");
    require(profile.runtimeFidelity.find("not native")!=std::string::npos,
        "Profile lost its software-reference fidelity boundary");
    const auto range = fullRange ? "keys 0–127 (128 keys)" : "keys 12–107 (96 keys)";
    require(profile.runtimeFidelity.find(range)!=std::string::npos,
        "Profile key-range description does not match the admitted Oboe map");
    for(std::size_t control=0;control<qnd::patchControlCount;++control) {
        const auto id=static_cast<qnd::PatchControl>(control);
        const bool available=oboeControlAvailable(id);
        require(profile.controls[control].enabled()==available
            &&qnd::patchControlEditable(profile,control)==available,
            "MU-10 profile does not match the reviewed shaping controls");
    }
    const unsigned first = fullRange ? 0U : 12U, last = fullRange ? 127U : 107U;
    for(unsigned key=first;key<=last;++key) {
        guardedReset(*layer);
        const std::array events{midi(0,0x90,key,100)};
        const bool audible=energy(take(*layer,events,2048,uniform))>0.;
        if(!audible) std::cerr<<"Silent Oboe key: "<<key<<'\n';
        require(audible,"Admitted Oboe key is silent");
    }
    if (!fullRange)
        for(unsigned key:{11U,108U}) {
            guardedReset(*layer);
            const std::array events{midi(0,0x90,key,127)};
            require(energy(take(*layer,events,2048,varied))==0.,"Out-of-range key substituted another sound");
        }
    for(unsigned key:{12U,24U,35U,36U,61U,62U,69U,70U,75U,76U,86U,87U,96U,97U,98U,107U}) {
        for(unsigned velocity:{1U,32U,100U,101U,127U}) {
            guardedReset(*layer);
            const std::array events{midi(0,0x90,key,velocity)};
            require(energy(take(*layer,events,2048,varied))>0.,"Oboe velocity/zone boundary is silent");
        }
    }
    auto original=make(library,index),edited=make(library,index);
    qnd::PatchShape shape;
    for(std::size_t control=0;control<qnd::patchControlCount;++control)
        if(!oboeControlAvailable(static_cast<qnd::PatchControl>(control)))shape.values[control]=1.f;
    callbackHeap::active=true;edited->setPatchShape(shape);callbackHeap::active=false;
    const std::array note{midi(0,0x90,68,100)};
    require(take(*original,note,8192,varied)==take(*edited,note,8192,varied),
        "Unsupported shaping changed Original audio");
}

void testOboeFullRange(qnd::BackendLibrary& library, std::size_t index) {
    using qnd::mu10::oboeEdgePitchWord;
    using qnd::mu10::oboeGloOffset;
    require(oboeEdgePitchWord(0)==0xa797U && oboeEdgePitchWord(108)==0x3611U
            && oboeEdgePitchWord(111)==0x3737U && oboeEdgePitchWord(112)==0x3546U
            && oboeEdgePitchWord(127)==0x4646U && oboeGloOffset(112)==14,
        "Full-range Oboe lost its captured row-boundary controls");
    for (double rate : {44100.,48000.,96000.}) {
        auto layer=make(library,index,rate);
        for (unsigned key : {0U,11U,12U,107U,108U,111U,112U,127U}) {
            for (unsigned velocity : {1U,80U,127U}) {
                guardedReset(*layer);
                const auto noteOff=unsigned(rate*.10);
                const std::array events{midi(0,0x90,key,velocity),midi(noteOff,0x80,key)};
                const auto audio=take(*layer,events,noteOff+unsigned(rate*.6),varied);
                require(energy(audio,0,noteOff)>0. && energy(audio,noteOff+unsigned(rate*.5))==0.,
                    "Full-range Oboe key did not play and release");
            }
        }
    }
}
void testLifecycle(qnd::BackendLibrary& library,std::size_t index,double rate) {
    const unsigned quarter=unsigned(rate/4),half=unsigned(rate/2),one=unsigned(rate);
    const std::size_t total=std::size_t(one)*3;
    const std::array heldEvents{midi(0,0x90,68,100)};
    const std::array offEvents{midi(0,0x90,68,100),midi(quarter,0x80,68)};
    const std::array zeroEvents{midi(0,0x90,68,100),midi(quarter,0x90,68,0)};
    auto heldLayer=make(library,index,rate),offLayer=make(library,index,rate),zeroLayer=make(library,index,rate);
    const auto held=take(*heldLayer,heldEvents,total,varied);
    const auto released=take(*offLayer,offEvents,total,uniform);
    require(energy(held,one*2)>0.,"Held Oboe note disappeared");
    require(energy(released,one*2)==0.,"Oboe note-off did not complete within bounded tail");
    require(released==take(*zeroLayer,zeroEvents,total,varied),"Velocity-zero differs from Note Off");
    const std::array sustainEvents{midi(0,0xb0,64,127),midi(0,0x90,68,100),
        midi(quarter,0x80,68),midi(one,0xb0,64,0)};
    auto sustainLayer=make(library,index,rate);
    const auto sustained=take(*sustainLayer,sustainEvents,total,varied);
    require(difference(held,sustained,half,one)==0.,"Sustain did not hold the released key");
    require(energy(sustained,one*2)==0.,"Pedal-up did not finish the deferred tail");
    const std::array resetEvents{midi(0,0xb0,64,127),midi(0,0x90,68,100),
        midi(quarter,0x80,68),midi(one,0xb0,121,0)};
    auto resetLayer=make(library,index,rate);
    require(take(*resetLayer,resetEvents,total,varied)==sustained,
        "CC121 failed to release deferred Oboe notes while restoring patch identity");
    const std::array retriggers{midi(0,0x90,68,100),midi(quarter,0x80,68),
        midi(quarter+17,0x90,68,80),midi(half,0x80,68)};
    auto retriggerLayer=make(library,index,rate);
    const auto retriggered=take(*retriggerLayer,retriggers,total,varied);
    require(energy(retriggered,quarter+17,half)>0.,"Released-key retrigger failed");
    require(energy(retriggered,one*2)==0.,"Retrigger left a stuck note");
    std::vector<Event> chord;
    for(unsigned n=0;n<32;++n)chord.push_back(midi(n*3,0x90,36+n,80+n%48));
    for(unsigned n=0;n<32;++n)chord.push_back(midi(quarter+n,0x80,36+n));
    auto chordLayer=make(library,index,rate);
    const auto chordAudio=take(*chordLayer,chord,total,varied);
    require(energy(chordAudio,0,quarter)>0.,"32-note Oboe chord is silent");
    require(energy(chordAudio,one*2)==0.,"32-note chord left sounding tails");
    const std::array panicEvents{midi(0,0xb0,64,127),midi(0,0x90,60,127),
        midi(1,0x90,68,127),midi(quarter,0xb0,120,0)};
    auto panicLayer=make(library,index,rate);
    const auto panic=take(*panicLayer,panicEvents,one,varied);
    require(energy(panic,0,quarter)>0.&&energy(panic,quarter)==0.,"All Sound Off failed under sustain");
    guardedReset(*panicLayer);
    require(energy(take(*panicLayer,{},512,varied))==0.,"Hard reset revived an Oboe voice");
}
void testWheelAndIsolation(qnd::BackendLibrary& library,std::size_t index) {
    const std::array timeline{midi(0,0x90,68,100),midi(4096,0xe0,127,127),
        midi(11264,0xe0,0,64)};
    auto changed=make(library,index);
    const auto bent=take(*changed,timeline,16384,varied);
    const unsigned baseCrossings=positiveCrossings(bent,1024,4096);
    const unsigned upCrossings=positiveCrossings(bent,6144,9216);
    const unsigned centerCrossings=positiveCrossings(bent,13312,16384);
    require(baseCrossings>0&&upCrossings>baseCrossings+1,"Held-note wheel-up did not raise playback rate");
    require(std::abs(int(centerCrossings)-int(baseCrossings))<=2,"Held-note wheel center did not restore playback rate");
    const std::array resetTimeline{midi(0,0x90,68,100),midi(4096,0xe0,127,127),
        midi(11264,0xb0,121,0)};
    auto reset=make(library,index);
    require(take(*reset,resetTimeline,16384,uniform)==bent,"CC121 did not recenter an active wheel");
    const std::array resetModulation{midi(0,0x90,68,100),midi(4096,0xb0,1,127),
        midi(11264,0xb0,121,0)};
    const std::array clearModulation{midi(0,0x90,68,100),midi(4096,0xb0,1,127),
        midi(11264,0xb0,1,0)};
    guardedReset(*reset);
    auto explicitClear=make(library,index);
    require(take(*reset,resetModulation,16384,varied)==take(*explicitClear,clearModulation,16384,uniform),
        "CC121 left Oboe modulation running");
    const std::array baselineTimeline{midi(0,0x90,68,100)};
    auto baseline=make(library,index),independent=make(library,index);
    const auto untouched=take(*baseline,baselineTimeline,16384,uniform);
    require(difference(untouched,bent,0,4096)==0.&&difference(untouched,bent,6144,9216)>0.,
        "Wheel altered the pre-event prefix or produced no response");
    // The modified sibling remains alive while the independent layer renders.
    require(take(*independent,baselineTimeline,16384,varied)==untouched,
        "Wheel/controller state leaked between layers");
    guardedReset(*changed);
    require(take(*changed,baselineTimeline,16384,varied)==untouched,
        "Reset did not restore deterministic Original playback");
}
void testRepedal(qnd::BackendLibrary& library,std::size_t index,double rate) {
    const unsigned off=unsigned(rate/4),press=off+unsigned(rate*.05);
    const unsigned lift=press+unsigned(rate*.25),retired=unsigned(rate);
    const auto render=[&](std::span<const Event> events,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index,rate);
        return take(*layer,events,retired*2,blocks);
    };
    const std::array normal{midi(0,0x90,72,80),midi(off,0x80,72)};
    const auto baseline=render(normal);
    for(unsigned velocity:{64U,127U}) {
        const std::array releaseVelocity{normal[0],midi(off,0x80,72,velocity)};
        require(render(releaseVelocity)==baseline,"Note Off velocity changed the Oboe release");
    }
    const std::array below{normal[0],normal[1],midi(press,0xb0,64,63)};
    const std::array threshold{normal[0],normal[1],midi(press,0xb0,64,64)};
    const std::array full{normal[0],normal[1],midi(press,0xb0,64,127)};
    const auto repedalled=render(threshold);
    require(render(below)==baseline,"CC64 = 63 changed the Oboe release");
    require(render(full,uniform)==repedalled,
        "CC64 = 64 and 127 differ, or re-pedal depends on block partition");
    require(difference(repedalled,baseline,0,press+1)==0.,
        "Re-pedal changed the prefix or restarted the release");
    require(energy(repedalled,press,lift)>energy(baseline,press,lift),
        "Re-pedal did not slow the running Oboe release");
    const std::array lifted{threshold[0],threshold[1],threshold[2],midi(lift,0xb0,64,0)};
    const std::array reset{threshold[0],threshold[1],threshold[2],midi(lift,0xb0,121,0)};
    const auto liftedAudio=render(lifted);
    require(difference(liftedAudio,repedalled,0,lift+1)==0.
            &&energy(liftedAudio,lift,retired)<energy(repedalled,lift,retired)
            &&energy(liftedAudio,retired)==0.,
        "Second lift failed to restore the normal release rate in place");
    require(render(reset)==liftedAudio,"CC121 did not clear the re-pedalled tail");

    const std::array deferred{midi(0,0xb0,64,127),normal[0],
        midi(off/2,0x80,72),midi(off,0xb0,64,0),threshold[2]};
    require(render(deferred)==repedalled,"Re-pedal differs after deferred release");
    const std::array late{normal[0],normal[1],midi(retired,0xb0,64,127)};
    require(energy(baseline,retired)==0.&&render(late)==baseline,
        "Re-pedal revived a retired Oboe voice");
}

void testOboeBendRange(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned edit=4096,overlap=6144,repeat=8192,reset=12288,reapply=16384;
    const auto held=midi(0,0x90,69,80),wheel=midi(2048,0xe0,1,112);
    const auto second=midi(overlap,0x90,70,80);
    const auto selectMsb=midi(edit,0xb0,101,0),selectLsb=midi(edit,0xb0,100,0);
    const auto range12=midi(edit,0xb0,6,12),cents=midi(edit,0xb0,38,50);
    const auto repeated=midi(repeat,0xe0,1,112);
    const auto render=[&](std::span<const Event> events) {
        auto layer=make(library,index);
        return take(*layer,events,20480,varied);
    };
    const std::array baseline{held,wheel,second,repeated};
    const std::array edited{held,wheel,selectMsb,selectLsb,range12,cents,second,repeated};
    const auto original=render(baseline),changed=render(edited);
    require(difference(changed,original,0,repeat)==0.,
        "Range selection or cents changed held pitch or the next Note On before Pitch Bend");
    require(difference(changed,original,repeat+512,reset)>0.,
        "Repeating the same Pitch Bend did not apply the new range");

    const std::array zero{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,0),
        second,repeated};
    const std::array center{held,wheel,second,midi(repeat,0xe0,0,64)};
    require(render(zero)==render(center),"Zero bend sensitivity does not center the applied bend");
    const std::array null{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,101,127),
        midi(edit,0xb0,100,127),range12,second,repeated};
    const std::array nrpn{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,99,1),
        range12,second,repeated};
    require(render(null)==original&&render(nrpn)==original,
        "RPN Null or NRPN selection left Oboe bend range writable");

    const std::array controllerReset{held,wheel,selectMsb,selectLsb,range12,second,repeated,
        midi(reset,0xb0,121,0),midi(reset+1,0xb0,6,0),midi(reapply,0xe0,1,112)};
    const std::array explicitCenter{held,wheel,selectMsb,selectLsb,range12,second,repeated,
        midi(reset,0xe0,0,64),midi(reapply,0xe0,1,112)};
    require(render(controllerReset)==render(explicitCenter),
        "CC121 did not center bend, clear RPN selection and preserve the configured range");
    const std::array fixed{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,2),second,repeated};
    require(render(fixed)==original,"Selecting two semitones changed the existing Oboe wheel law");
    const std::array range24{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,24),second,repeated};
    const std::array aboveLimit{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,127),second,repeated};
    require(render(range24)==render(aboveLimit),"RPN0 did not clamp the bend range to 24 semitones");
    const std::array increment{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,11),
        midi(edit,0xb0,96,127),second,repeated};
    const std::array decrement{held,wheel,selectMsb,selectLsb,midi(edit,0xb0,6,13),
        midi(edit,0xb0,97,0),second,repeated};
    const std::array direct12{held,wheel,selectMsb,selectLsb,range12,second,repeated};
    const auto twelve=render(direct12);
    require(render(increment)==twelve&&render(decrement)==twelve,
        "RPN0 increment/decrement did not set the range for the next Pitch Bend");
}

void testSostenuto(qnd::BackendLibrary& library,std::size_t index,double rate) {
    const auto frames=unsigned(rate*2.);
    const auto render=[&](std::span<const Event> events,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index,rate);
        return take(*layer,events,frames,blocks);
    };
    const auto note=midi(0,0x90,72,80),second=midi(4096,0x90,74,80);
    const auto off=midi(8192,0x80,72),secondOff=midi(8192,0x80,74);
    const auto capture=midi(2048,0xb0,66,64),lift=midi(16384,0xb0,66,0);
    const auto delayedOff=midi(lift.sampleOffset,0x80,72);
    const std::array reference{note,second,secondOff,delayedOff};
    const auto held=render(reference,uniform);
    const std::array captured{note,capture,second,midi(6144,0xb0,66,127),
        off,secondOff,lift};
    require(render(captured)==held,"CC66 missed its captured note or also held a later note");

    const std::array noPedal{note,off};
    const auto released=render(noPedal);
    const std::array below{note,midi(capture.sampleOffset,0xb0,66,63),off,lift};
    const std::array before{midi(0,0xb0,66,127),note,off,lift};
    require(render(below)==released&&render(before)==released,
        "CC66 captured a later note or used the wrong pedal threshold");
    const std::array sustainOnly{midi(0,0xb0,64,127),note,off,midi(12288,0xb0,64,0)};
    const std::array alreadyHeld{sustainOnly[0],note,off,midi(10240,0xb0,66,127),
        sustainOnly[3],lift};
    require(render(alreadyHeld)==render(sustainOnly),
        "CC66 captured a key already released under sustain");

    const std::array lateSustain{note,capture,off,midi(12288,0xb0,64,127),lift};
    const std::array soloDelayed{note,delayedOff};
    require(render(lateSustain)==render(soloDelayed),
        "Late sustain took ownership of a key held only by sostenuto");

    const auto sustain=midi(0,0xb0,64,127),notesOff=midi(8192,0xb0,123,0);
    const auto sustainUp=midi(12288,0xb0,64,0),earlySostenutoUp=midi(12288,0xb0,66,0);
    const std::array sustainFirst{sustain,note,capture,second,notesOff,sustainUp,lift};
    const std::array sostenutoFirst{sustain,note,capture,second,notesOff,earlySostenutoUp,
        midi(lift.sampleOffset,0xb0,64,0)};
    const std::array staggeredRelease{note,second,midi(sustainUp.sampleOffset,0x80,74),delayedOff};
    const std::array simultaneousRelease{note,second,delayedOff,midi(lift.sampleOffset,0x80,74)};
    require(render(sustainFirst)==render(staggeredRelease)
            &&render(sostenutoFirst)==render(simultaneousRelease),
        "CC123 stranded a voice or ignored one of its pedal holds");

    const std::array resetBoth{sustain,note,capture,second,off,
        midi(lift.sampleOffset,0xb0,121,0),midi(24576,0x80,74)};
    const std::array resetReference{note,second,delayedOff,midi(24576,0x80,74)};
    require(render(resetBoth)==render(resetReference),
        "CC121 left a pedal hold or released a key that was still physically down");
    const std::array immediateStop{note,capture,off,midi(12288,0xb0,120,0),lift};
    require(energy(render(immediateStop),12288)==0.,
        "All Sound Off left a sostenuto voice active");
}

void testOboeShaping(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned edit=4096,second=8192,off=12288,tail=off+2205,frames=49152;
    const auto render=[&](std::span<const Event> events,qnd::PatchShape shape={}) {
        auto layer=make(library,index);
        callbackHeap::active=true;layer->setPatchShape(shape);callbackHeap::active=false;
        return take(*layer,events,frames,varied);
    };
    for(unsigned key:{86U,87U}) {
        const auto note=midi(0,0x90,key,80),noteOff=midi(off,0x80,key);
        const auto secondNote=midi(second,0x90,key-1,80);
        const std::array neutral{note,noteOff};
        const std::array slowAttack{midi(0,0xb0,73,127),note,noteOff};
        const auto normal=render(neutral),slowOnset=render(slowAttack);
        require(energy(slowOnset,0,512)<energy(normal,0,512)
                &&difference(slowOnset,normal,0,second)>0.,
            "Slow Oboe Attack did not change the onset for this descriptor");

        qnd::PatchShape attackShape;
        attackShape.values[static_cast<std::size_t>(qnd::PatchControl::tvaAttack)]=1.f;
        require(render(neutral,attackShape)==slowOnset,"TVA Attack differs from MIDI CC73");
        const std::array lateAttack{note,midi(edit,0xb0,73,127),secondNote,noteOff};
        const std::array nextAttack{note,midi(second,0xb0,73,127),secondNote,noteOff};
        const std::array noAttack{note,secondNote,noteOff};
        const auto late=render(lateAttack),bothOriginal=render(noAttack);
        require(late==render(nextAttack)&&difference(late,bothOriginal,0,second)==0.
                &&difference(late,bothOriginal,second,off)>0.,
            "TVA Attack edited a current voice or failed to take effect at the next Note On");

        qnd::PatchShape releaseShape;
        releaseShape.values[static_cast<std::size_t>(qnd::PatchControl::tvaRelease)]=1.f;
        const std::array slowRelease{note,midi(edit,0xb0,72,127),noteOff};
        const std::array releaseNrpn{note,midi(edit,0xb0,99,1),midi(edit,0xb0,98,102),
            midi(edit,0xb0,6,127),noteOff};
        const auto slowTail=render(slowRelease);
        require(render(neutral,releaseShape)==slowTail&&render(releaseNrpn)==slowTail,
            "TVA Release, CC72 and Release Time NRPN produced different held note releases");
        require(difference(slowTail,normal,0,off)==0.
                &&energy(slowTail,tail)>energy(normal,tail),
            "TVA Release did not lengthen this descriptor's tail");
        const std::array liveRelease{note,noteOff,midi(tail,0xb0,72,127)};
        const auto retargeted=render(liveRelease);
        require(difference(retargeted,normal,0,tail+1)==0.
                &&energy(retargeted,tail)>energy(normal,tail),
            "Active Release Time edit did not retarget the running tail in place");

        const auto pedal=midi(tail,0xb0,64,64),lift=midi(tail+4096,0xb0,64,0);
        const std::array repedal{note,noteOff,pedal,lift};
        const std::array gatedEdit{note,noteOff,pedal,midi(tail+1024,0xb0,72,127),lift};
        const auto afterLift=render(gatedEdit),unmodified=render(repedal);
        require(difference(afterLift,unmodified,0,lift.sampleOffset+1)==0.
                &&energy(afterLift,lift.sampleOffset)>energy(unmodified,lift.sampleOffset),
            "Sustain did not gate the Release edit until the second pedal lift");
    }
}

void testOboeEnvelopeRegisters() {
    using qnd::mu10::oboeAttack;
    using qnd::mu10::oboeRelease;
    require(oboeAttack(false,64).speed==0x7f&&oboeAttack(false,64).level==0
            &&oboeAttack(true,64).speed==0xe0&&oboeAttack(true,64).level==0xff,
        "Original Oboe Attack registers differ at the descriptor boundary");
    for(bool upper:{false,true}) {
        const auto fast=oboeAttack(upper,0),slow=oboeAttack(upper,127);
        const auto original=std::uint8_t(upper?0xd0:0xcc);
        require(fast.speed==0x7f&&fast.level==0&&slow.speed==0x82&&slow.level==0xff,
            "Oboe Attack limits differ from the captured pairs");
        require(oboeRelease(original,0)==0x6e&&oboeRelease(original,64)==(original&0x7f)
                &&oboeRelease(original,127)==0x18,
            "Oboe Release limits differ from the captured pairs");
        for(unsigned value=1;value<=127;++value) {
            const auto v=std::uint8_t(value),previous=std::uint8_t(value-1);
            require((oboeAttack(upper,v).speed&0x7f)<=(oboeAttack(upper,previous).speed&0x7f)
                    &&oboeRelease(original,v)<=oboeRelease(original,previous),
                "A slower Oboe envelope setting raised its rate");
        }
    }
}

void testOboeFilterRegisters() {
    using qnd::mu10::oboeFilterWord;
    using qnd::mu10::oboeFilterResonance;
    using qnd::mu10::oboeCutoffStepDue;
    // Key 72, velocity 80, including the observed resonance threshold.
    require(oboeFilterWord(0x066a,false,67,71)==0x1e9a
            &&oboeFilterWord(0x066a,false,67,72)==0x269a
            &&oboeFilterWord(0x066a,false,127,71)==0x1fc0
            &&oboeFilterWord(0x066a,false,127,72)==0x27ff,
        "Oboe cutoff draft or CC71 cap order differs from the XG trace");
    require(oboeFilterWord(0x066a,false,64,64)==0x066a
            &&oboeFilterWord(0x0600,true,64,64)==0x2600
            &&oboeFilterWord(0x0600,true,64,56)==0x0600
            &&oboeFilterWord(0x0600,true,64,71)==0x2600
            &&oboeFilterResonance(0x066a)==0xc0&&oboeFilterResonance(0x2600)==0x80,
        "Original and edited resonance do not follow the two descriptor bases");
    require(oboeFilterWord(0x064a,false,32,64)==0x044a
            &&oboeFilterWord(0x064a,false,86,64)==0x07aa
            &&oboeFilterWord(0x0100,false,0,64)==1,
        "Oboe cutoff did not follow the XG curve and clamp");
    struct Ramp { std::uint32_t clock; unsigned distance; unsigned frames; };
    const std::array xgRamps{Ramp{570116,512,3637},Ramp{591683,864,6142},Ramp{613709,352,2500}};
    for(const auto& ramp:xgRamps) {
        unsigned distance=ramp.distance,frames=0;
        for(;distance!=0&&frames<=ramp.frames;++frames)
            if(oboeCutoffStepDue(ramp.clock+frames,true))--distance;
        require(distance==0&&frames==ramp.frames,
            "Active cutoff slew disagrees with a retained XG SWP00 trace");
    }
    unsigned settledSteps=0;
    for(unsigned frame=0;frame<1024;++frame)
        settledSteps+=oboeCutoffStepDue(frame,false);
    require(settledSteps==10,"Resonance-only cutoff cap did not use the normal 0x22 phase");
}

void testOboeFactoryFilterRegisters() {
    using qnd::mu10::OboeFilterRelease;
    using qnd::mu10::oboeFilterHeldLevel;
    using qnd::mu10::oboeFilterWord;
    for(unsigned velocity=1;velocity<=127;++velocity) {
        const auto midiVelocity=static_cast<std::uint8_t>(velocity);
        mu10_experimental_filter_state neutral{};
        require(mu10_experimental_filter_init_oboe(&neutral,midiVelocity,0)
                    ==MU10_EXPERIMENTAL_FILTER_OK
                &&0x043a+oboeFilterHeldLevel(midiVelocity)/4==(neutral.k&0x07ff),
            "Factory filter held level differs from the original velocity-to-cutoff table");
    }

    OboeFilterRelease release;
    require(!release.running()&&release.cutoffOffset()==0,
        "A new voice started with a filter release offset");
    release.start(80);
    constexpr std::array lower{0x0669,0x0669,0x0668,0x0668,0x0667,0x0667};
    constexpr std::array upper{0x25ff,0x25ff,0x25fe,0x25fe,0x25fd,0x25fd};
    for(std::size_t service=0;service<lower.size();++service) {
        const auto wait=service==0?354U:458U;
        const auto previous=release.cutoffOffset();
        bool movedEarly=false;
        for(unsigned tick=1;tick<wait;++tick)
            movedEarly|=release.advance();
        require(!movedEarly&&release.cutoffOffset()==previous,
            "Factory filter cutoff changed before its next service");
        const bool changed=release.advance();
        const auto offset=release.cutoffOffset();
        require(changed==(offset!=previous)
                &&oboeFilterWord(0x066a,false,64,64,offset)==lower[service]
                &&oboeFilterWord(0x0600,true,64,64,offset)==upper[service],
            "Factory release disagrees with a retained Oboe cutoff word");
    }
    // The full trajectory stays clamped at zero even if a long TVA tail
    // continues. This does not retire the amplitude envelope.
    constexpr unsigned bound=458U*(2240U/2U);
    for(unsigned tick=0;tick<bound&&release.running();++tick) release.advance();
    require(!release.running()&&release.cutoffOffset()==-560&&!release.advance(),
        "Factory filter did not settle at the neutral release target");
}

void testOboeSoftPedal(qnd::BackendLibrary& library,std::size_t index) {
    using qnd::mu10::oboeFilterVelocity;
    mu10_experimental_filter_state neutral{},soft{};
    require(oboeFilterVelocity(1,true)==1&&oboeFilterVelocity(32,true)==1
            &&oboeFilterVelocity(33,true)==1&&oboeFilterVelocity(127,true)==95
            &&oboeFilterVelocity(75,false)==75
            &&mu10_experimental_filter_init_oboe(&neutral,75,0)==MU10_EXPERIMENTAL_FILTER_OK
            &&mu10_experimental_filter_init_oboe(&soft,oboeFilterVelocity(75,true),0)
                ==MU10_EXPERIMENTAL_FILTER_OK
            &&neutral.k==0x0e5a&&soft.k==0x0e2a&&neutral.q==soft.q,
        "CC67 does not reproduce the traced filter-velocity shift");
    constexpr unsigned edit=4096,off=8192,next=22050,frames=32768;
    const auto render=[&](std::span<const Event> e,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index);
        return take(*layer,e,frames,blocks);
    };
    for(unsigned key:{72U,87U}) {
        const auto note=midi(0,0x90,key,75),noteOff=midi(off,0x80,key);
        const auto down=midi(0,0xb0,67,64),later=midi(next,0x90,key,75);
        const std::array original{note,noteOff,later};
        const std::array below{midi(0,0xb0,67,63),note,noteOff,later};
        const std::array softened{down,note,noteOff,later};
        const auto plain=render(original),dark=render(softened);
        require(render(below)==plain&&render(softened,uniform)==dark
                &&difference(plain,dark,1024,off)>1.e-6,
            "CC67 threshold or filter response is wrong");
        const std::array latePress{note,midi(edit,0xb0,67,127),noteOff,later};
        const auto changed=render(latePress);
        require(difference(changed,plain,0,next)==0.
                &&difference(changed,plain,next+512)>1.e-6,
            "Pressing CC67 retuned a current note or did not reach the next Note On");
        const std::array reset{down,note,midi(edit,0xb0,121,0),noteOff,later};
        const std::array lift{down,note,midi(edit,0xb0,67,0),noteOff,later};
        const auto lifted=render(lift);
        require(render(reset)==lifted&&difference(lifted,dark,0,next)==0.
                &&difference(lifted,plain,next)==0.,
            "The soft-pedal release anchor changed, or CC121 left the pedal down");
    }
}

void testOboeFactoryFilterRelease(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned noteOff=8192,lift=noteOff+12288,frames=49152;
    const auto normal=[&](unsigned cutoff,bool repedal) {
        std::vector events{midi(0,0xb0,72,127),midi(0,0xb0,74,cutoff),midi(0,0x90,72,80),
            midi(noteOff,0x80,72)};
        if(repedal) events.push_back(midi(noteOff+2048,0xb0,64,127));
        auto layer=make(library,index);
        return take(*layer,events,frames,varied);
    };
    // CC74=86 and 87 both hit the same held cutoff cap. The lower raw
    // draft emerges from the cap earlier as the factory release progresses.
    const auto lower=normal(86,false),higher=normal(87,false);
    require(difference(lower,higher,0,noteOff+9400)==0.
            &&difference(lower,higher,noteOff+10000)>1.e-6,
        "Factory release did not lower the live cutoff draft through the cap");
    // CC72=127 is already slower than the re-pedal limit, so these two
    // arms have the same TVA. Any difference here comes from the filter.
    require(normal(86,true)==lower,"Re-pressing sustain changed the factory filter release");
    const auto sustained=[&](unsigned cutoff) {
        const std::array events{midi(0,0xb0,72,127),midi(0,0xb0,74,cutoff),midi(0,0xb0,64,127),
            midi(0,0x90,72,80),midi(noteOff,0x80,72),midi(lift,0xb0,64,0)};
        auto layer=make(library,index);
        return take(*layer,events,frames,uniform);
    };
    const auto heldLow=sustained(86),heldHigh=sustained(87);
    require(difference(heldLow,heldHigh,0,lift+9400)==0.
            &&difference(heldLow,heldHigh,lift+10000)>1.e-6,
        "Factory filter release started before sustain actually released the voice");
}

void testOboeRepeatedNoteRelease(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned key=64, secondOn=44100, firstOff=88200, secondOff=132300, frames=176400;
    const auto first=midi(0,0x90,key,80),second=midi(secondOn,0x90,key,96);
    const auto oneOff=midi(firstOff,0x80,key,64),twoOff=midi(secondOff,0x80,key,64);
    const std::array overlap{first,second,oneOff,twoOff};
    const std::array velocityZero{first,second,midi(firstOff,0x90,key,0),twoOff};
    const std::array laterOnly{second,twoOff};
    const std::array allOff{first,second,midi(firstOff,0xb0,123,0)};
    const auto render=[&](std::span<const Event> e,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index,44100.);
        return take(*layer,e,frames,blocks);
    };
    const auto polyphony=render(overlap),laterVoice=render(laterOnly);
    require(render(overlap,uniform)==polyphony && render(velocityZero)==polyphony,
        "Repeated Oboe release changed with block subdivision or Note Off encoding");
    const auto held=firstOff+20000;
    require(energy(polyphony,held,secondOff)>1.e-6
            && difference(polyphony,laterVoice,held)<1.e-6
            && energy(polyphony,secondOff+20000)<1.e-12,
        "Overlapping Oboe strikes did not release oldest-first, one voice per Note Off");
    require(energy(render(allOff),held)<1.e-12,
        "CC123 did not release both overlapping Oboe voices");
}

void testOboeFilter(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned edit=4096,reverse=4608,resonanceAt=8192,off=16384,
        tail=off+2205,frames=24576;
    for(double rate:{44100.,48000.,96000.}) {
        const auto key=rate==96000.?87U:86U;
        const auto note=midi(0,0x90,key,80),noteOff=midi(off,0x80,key);
        const std::array original{note,noteOff};
        const std::array cutoff{note,midi(edit,0xb0,74,32),noteOff};
        const std::array reverseCutoff{note,cutoff[1],midi(reverse,0xb0,74,86),noteOff};
        const std::array live{note,cutoff[1],reverseCutoff[2],midi(resonanceAt,0xb0,71,100),
            noteOff,midi(tail,0xb0,74,0)};
        const auto render=[&](std::span<const Event> e,std::span<const unsigned> blocks=varied) {
            auto layer=make(library,index,rate);
            return take(*layer,e,frames,blocks);
        };
        const auto plain=render(original),dark=render(cutoff),reversed=render(reverseCutoff);
        const auto edited=render(live);
        require(difference(plain,dark,0,edit+1)==0.
                &&difference(plain,dark,edit+512,off)>1.e-6,
            "Cutoff did not slew from the held note's current filter coefficient");
        require(difference(dark,reversed,0,reverse+1)==0.
                &&difference(dark,reversed,reverse+512,off)>1.e-6,
            "Cutoff retargeting restarted or ignored the running ramp");
        require(difference(reversed,edited,0,resonanceAt)==0.
                &&difference(reversed,edited,resonanceAt,resonanceAt+32)>1.e-6,
            "Resonance did not update a held note promptly");
        const std::array noTailEdit{live[0],live[1],live[2],live[3],noteOff};
        const auto uneditedTail=render(noTailEdit);
        require(difference(uneditedTail,edited,0,tail+1)==0.
                &&difference(uneditedTail,edited,tail+128)>0.,
            "A release-time cutoff edit restarted or ignored the active tail");
        require(render(live,uniform)==edited,"Oboe filter timing changed with block partition");
    }

    const auto note=midi(0,0x90,72,80);
    const std::array before{note};
    const std::array direct{note,midi(edit,0xb0,74,0),midi(edit,0xb0,71,127)};
    const std::array nrpn{note,midi(edit,0xb0,99,1),midi(edit,0xb0,98,32),
        midi(edit,0xb0,6,0),midi(edit,0xb0,98,33),midi(edit,0xb0,6,127)};
    auto directLayer=make(library,index),nrpnLayer=make(library,index),panelLayer=make(library,index);
    const auto expected=take(*directLayer,direct,frames,varied);
    require(take(*nrpnLayer,nrpn,frames,varied)==expected,
        "Oboe cutoff and resonance NRPNs differ from ordinary CCs");
    const auto prefix=take(*panelLayer,before,edit,varied);
    qnd::PatchShape shape;
    shape.values[static_cast<std::size_t>(qnd::PatchControl::cutoff)]=-1.f;
    shape.values[static_cast<std::size_t>(qnd::PatchControl::resonance)]=1.f;
    callbackHeap::active=true;panelLayer->setPatchShape(shape);callbackHeap::active=false;
    const auto adjusted=take(*panelLayer,{},frames-edit,varied);
    for(const auto sides:{std::array{&expected.left,&prefix.left,&adjusted.left},
                          std::array{&expected.right,&prefix.right,&adjusted.right}})
        require(std::equal(sides[1]->begin(),sides[1]->end(),sides[0]->begin())
                &&std::equal(sides[2]->begin(),sides[2]->end(),sides[0]->begin()+edit),
            "Live panel edits did not match Oboe MIDI cutoff and resonance edits");
}

void testOboePan(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned left=4096,right=left+4800,frames=right+4800;
    const auto note=midi(0,0x90,86,80);
    const auto render=[&](std::span<const Event> events,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index);
        return take(*layer,events,frames,blocks);
    };
    const std::array centered{note};
    const std::array midBucket{midi(0,0xb0,10,57),note};
    const auto baseline=render(centered);
    require(render(midBucket)==baseline,"Centered Oboe CC10 bucket changed Original audio");
    const std::array live{note,midi(left,0xb0,10,0),midi(right,0xb0,10,127)};
    const std::array liveOne{note,midi(left,0xb0,10,1),midi(right,0xb0,10,127)};
    const auto panned=render(live);
    require(render(liveOne,uniform)==panned,
        "CC10 = 0 and 1 differ, or pan slew depends on callback partition");
    require(difference(panned,baseline,0,left+1)==0.
            &&difference(panned,baseline,left+1,left+1024)>0.,
        "Live CC10 failed to move from the current attenuation after the first frame");
    require(panned.right[left+4096]==0.f
            &&std::all_of(panned.right.begin()+left+4096,panned.right.begin()+right+1,
                          [](float sample){return sample==0.f;})
            &&std::all_of(panned.left.begin()+right+4096,panned.left.end(),
                          [](float sample){return sample==0.f;})
            &&energy(panned,left+4096,right)>0.&&energy(panned,right+4096)>0.,
        "CC10 endpoints failed to mute the opposite side after the modeled slew");
    const std::array startedLeft{midi(0,0xb0,10,0),note};
    const auto prePanned=render(startedLeft);
    require(energy(prePanned)>0.
            &&std::all_of(prePanned.right.begin(),prePanned.right.end(),
                          [](float sample){return sample==0.f;}),
        "Note On failed to inherit the current Oboe pan");
}

void testPartitionAndRates(qnd::BackendLibrary& library,std::size_t index) {
    const std::array timeline{midi(0,0xb0,64,127),midi(17,0x90,36,100),
        midi(127,0x90,68,101),midi(511,0xe0,0,0),midi(999,0x90,96,127),
        midi(2001,0xb0,11,99),midi(4000,0x80,36),midi(5003,0xe0,0,64),
        midi(6107,0x80,68),midi(8129,0x90,96,0),midi(10003,0xb0,64,0)};
    for(double rate:{44100.,48000.,96000.}) {
        auto a=make(library,index,rate),b=make(library,index,rate);
        const auto regular=take(*a,timeline,32768,uniform);
        require(energy(regular)>0.,"Rate-adapted Oboe produced no signal");
        require(regular==take(*b,timeline,32768,varied),"Host block partition changed Oboe playback");
        testLifecycle(library,index,rate);
        testRepedal(library,index,rate);
        testSostenuto(library,index,rate);
    }
}

double periodicSimilarity(const Audio& audio,std::size_t first,std::size_t last,
                          std::size_t lag) {
    double cross=0.0, earlier=0.0, later=0.0;
    for(auto i=first;i<last;++i) {
        const double a=audio.left[i], b=audio.left[i+lag];
        cross+=a*b;
        earlier+=a*a;
        later+=b*b;
    }
    return earlier>0.0&&later>0.0 ? cross/std::sqrt(earlier*later) : 0.0;
}

void testOboePortamentoTimer() {
    using qnd::mu10::OboePortamento;
    using qnd::mu10::oboePortamentoStepQ8;
    require(oboePortamentoStepQ8(23)==114*256&&oboePortamentoStepQ8(24)==90*256
            &&oboePortamentoStepQ8(25)==86*256+64
            &&oboePortamentoStepQ8(64)==20*256&&oboePortamentoStepQ8(127)==32,
        "Portamento timer advances differ from the captured MU-10 table");
    for(unsigned time=2;time<=127;++time)
        require(oboePortamentoStepQ8(std::uint8_t(time))>0
                &&oboePortamentoStepQ8(std::uint8_t(time))
                    <=oboePortamentoStepQ8(std::uint8_t(time-1)),
            "The MU-10 time table contains an invalid advance");
    const auto visit=[](OboePortamento& glide,unsigned time,unsigned ticks) {
        const auto midiTime=static_cast<std::uint8_t>(time);
        for(unsigned tick=1;tick<ticks;++tick)
            require(!glide.advance(midiTime),"Portamento changed before the scheduled visit");
        return glide.advance(midiTime);
    };
    OboePortamento rising,falling;
    rising.start(72,84,25);
    falling.start(84,72,25);
    require(rising.pitchUnits()==-1200&&falling.pitchUnits()==1200,
        "New glides did not start at the remembered key");
    require(visit(rising,25,76)&&rising.pitchUnits()==-1114
            &&visit(falling,25,76)&&falling.pitchUnits()==1113,
        "Signed fractional carry differs for rising and falling portamento");
    for(int count=2;count<=14;++count) {
        require(visit(rising,25,450)&&visit(falling,25,450),
            "Portamento failed to advance on a timer visit");
        require((rising.pitchUnits()==0)==(count==14)&&(falling.pitchUnits()==0)==(count==14),
            "Time 25 did not take 14 visits to reach the destination");
    }

    rising.start(72,84,64);
    for(int count=1;count<=6;++count)
        require(visit(rising,64,count==1?76:450),"Time 64 did not advance");
    require(rising.pitchUnits()==-1080&&visit(rising,0,450)&&rising.pitchUnits()==0,
        "Live CC5 zero did not finish the running glide at its next visit");
    falling.start(84,72,127);
    require(visit(falling,127,76)&&falling.pitchUnits()==1199,
        "Time 127 lost the descending fractional carry");
    rising.start(72,84,127);
    require(!visit(rising,127,76)&&rising.pitchUnits()==-1200,
        "Time 127 lost the rising fractional hold");
    for(int count=2;count<8;++count) require(!visit(rising,127,450),"Time 127 moved too soon");
    require(visit(rising,127,450)&&rising.pitchUnits()==-1199,
        "Time 127 failed to accumulate eight fractional visits");
    rising.start(72,84,0);
    falling.start(72,72,64);
    require(rising.pitchUnits()==0&&!rising.advance(64)
            &&falling.pitchUnits()==0&&!falling.advance(64),
        "Time zero or an identical source key started a glide");
}

void testOboePortamentoRememberedKey(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned target=44100,frames=target+12288;
    const auto render=[&](unsigned previous,unsigned enabled,unsigned time) {
        const std::array events{midi(0,0x90,previous,80),midi(4096,0x80,previous),
            midi(target,0xb0,5,time),midi(target,0xb0,65,enabled),midi(target,0x90,68,80)};
        auto layer=make(library,index);
        return take(*layer,events,frames,varied);
    };
    const auto rising=render(62,64,127),falling=render(74,64,127);
    const auto standard=render(62,63,127);
    require(energy(rising,35000,target)==0.&&energy(falling,35000,target)==0.,
        "The remembered-key fixture had a sounding predecessor at the new Note On");
    require(render(62,127,127)==rising&&render(62,64,0)==standard,
        "CC65 disagreed at 64 and 127, or CC5 zero armed a new glide");
    constexpr double center=56.0*32768.0/0x4390;
    const auto matchesPeriod=[&](const Audio& audio,unsigned start,double period) {
        const auto estimated=std::size_t(std::lround(period));
        double best=-1.;
        for(auto lag=estimated-1;lag<=estimated+1;++lag)
            best=std::max(best,periodicSimilarity(audio,start+4096,start+8192,lag));
        return best>.8;
    };
    require(matchesPeriod(rising,target,center*std::exp2(.5))
            &&matchesPeriod(falling,target,center*std::exp2(-.5))
            &&matchesPeriod(standard,target,center),
        "Portamento did not take the remembered key in both directions or changed the destination loop");
    auto coldLayer=make(library,index);
    const std::array cold{midi(0,0xb0,5,127),midi(0,0xb0,65,64),midi(0,0x90,68,80)};
    require(matchesPeriod(take(*coldLayer,cold,12288,varied),0,center*std::exp2(8./12.)),
        "The first glide after reset did not start from MIDI key 60");
}

void testOboeLivePortamento(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned second=4096,edit=8192,third=16384,frames=32768;
    const auto first=midi(0,0x90,62,80),time=midi(second,0xb0,5,127);
    const auto enabled=midi(second,0xb0,65,127),destination=midi(second,0x90,68,80);
    const auto stop=midi(second,0xb0,120,0),next=midi(third,0x90,74,80);
    const auto render=[&](std::span<const Event> e,std::span<const unsigned> blocks=varied) {
        auto layer=make(library,index);
        return take(*layer,e,frames,blocks);
    };
    const std::array firstOnly{first};
    const std::array single{first,time,enabled,stop,destination};
    const std::array overlap{first,time,enabled,destination};
    const auto sourceAudio=render(firstOnly),solo=render(single),poly=render(overlap);
    require(energy(solo,second+4096)>0.&&energy(sourceAudio,second+4096)>0.,
        "The polyphonic overlap fixture was silent");
    for(unsigned frame=second+4096;frame<third;++frame)
        require(std::abs(poly.left[frame]-(solo.left[frame]+sourceAudio.left[frame]))<1.e-7f,
            "Gliding in polyphonic mode lost or retuned the preceding voice");
    require(render(single,uniform)==solo,"Portamento depends on host block partition");

    const std::array keep{first,time,enabled,stop,destination,next};
    const std::array disable{first,time,enabled,stop,destination,midi(edit,0xb0,65,0),next};
    const auto kept=render(keep),disabled=render(disable);
    require(difference(kept,disabled,0,third)==0.&&difference(kept,disabled,third+512)>1.e-6,
        "CC65 off changed a running glide or failed to disarm the next note");
    const auto rearm=midi(third,0xb0,65,64);
    const std::array resetThenRearm{first,time,enabled,stop,destination,midi(edit,0xb0,121,0),rearm,next};
    const std::array offThenRearm{first,time,enabled,stop,destination,midi(edit,0xb0,65,0),rearm,next};
    require(render(resetThenRearm)==render(offThenRearm)&&render(offThenRearm)==kept,
        "CC121 changed a running glide or erased the remembered key or time");

    const std::array end{first,time,enabled,stop,destination,midi(edit,0xb0,5,0)};
    const std::array accelerate{first,time,enabled,stop,destination,midi(edit,0xb0,5,25)};
    const auto ended=render(end),accelerated=render(accelerate);
    constexpr unsigned nextVisit=second+75+9*450;
    require(difference(ended,solo,0,nextVisit+1)==0.
            &&difference(accelerated,solo,0,nextVisit+1)==0.
            &&difference(ended,solo,nextVisit+1)>1.e-6
            &&difference(accelerated,solo,nextVisit+1)>1.e-6,
        "A live CC5 edit failed to take effect at the next visit");
    constexpr std::size_t center=106;
    require(periodicSimilarity(ended,12288,16384,center)>.8,
        "A Time 0 edit did not settle on the destination pitch");
    for(double rate:{48000.,96000.}) {
        auto normalLayer=make(library,index,rate),endedLayer=make(library,index,rate);
        auto partitionedLayer=make(library,index,rate);
        const auto changing=take(*endedLayer,end,frames,varied);
        const auto normal=take(*normalLayer,single,frames,varied);
        require(difference(changing,normal,0,edit)==0.
                &&difference(changing,normal,edit+1024)>1.e-6
                &&take(*partitionedLayer,end,frames,uniform)==changing,
            "Live CC5 was lost or became block-dependent at a different host rate");
    }
}

void testOboeBendZone(qnd::BackendLibrary& library,std::size_t index) {
    constexpr unsigned bendFrame=4096,frames=16384;
    const auto note=midi(0,0x90,86,80);
    const std::array unbent{note};
    const std::array live{note,midi(bendFrame,0xe0,127,127)};
    const std::array preBent{midi(0,0xe0,127,127),note};
    const std::array adjacent{midi(0,0x90,87,80)};
    const auto render=[&](std::span<const Event> events) {
        auto layer=make(library,index);
        return take(*layer,events,frames,varied);
    };
    const auto baseline=render(unbent),bent=render(live),startedBent=render(preBent);
    require(difference(baseline,bent,0,bendFrame+1)==0.,
        "Held Oboe bend jumped the playback cursor or changed the note onset");
    // Key 86 uses the 28-point loop, even when bent above key 87.
    constexpr double period=28.0*32768.0/0x5f80;
    const auto bentPeriod=std::size_t(std::lround(period/std::exp2(2.0/12.0)));
    for(const auto* audio:{&bent,&startedBent})
        require(periodicSimilarity(*audio,8192,14336,bentPeriod)>.8,
            "Bending across 86/87 lost key 86's selected sample loop");
    require(difference(render(adjacent),startedBent,0,4096)>0.,
        "A fresh key 87 did not select a distinct Oboe onset");
}

void testGeneratedWheel(qnd::BackendLibrary& library,std::size_t index) {
    auto voice=make(library,index);
    std::size_t priorPeriod=0;
    constexpr double centerPeriod=56.0*32768.0/0x4390;
    for(unsigned position:{0U,4096U,8192U,12288U,16383U}) {
        guardedReset(*voice);
        const std::array events{midi(0,0x90,68,100),
            midi(4096,0xe0,position&127U,position>>7)};
        const auto audio=take(*voice,events,16384,varied);
        // Key 68 has a 56-point loop and a settled step of 0x4390 Q15.
        // Test the loop's period to avoid relying on the timbre's zero crossings.
        const double semitones=(double(position)-8192.0)/4096.0;
        const double predicted=centerPeriod/std::exp2(semitones/12.0);
        const auto nearest=std::size_t(std::lround(predicted));
        double similarity=-1.0;
        std::size_t period=0;
        for(auto lag=nearest-3;lag<=nearest+3;++lag) {
            const double current=periodicSimilarity(audio,8192,14336,lag);
            if(current>similarity) {
                similarity=current;
                period=lag;
            }
        }
        require(similarity>.8&&std::abs(double(period)-predicted)<2.0,
            "Held Oboe did not follow the expected pitch-wheel interval");
        require(priorPeriod==0||period<priorPeriod,
            "Held Oboe pitch did not rise across intermediate wheel positions");
        priorPeriod=period;
    }
}

Audio take(qnd::Processor& processor,std::span<const Event> timeline,
           std::size_t frames) {
    Audio audio(frames);
    std::size_t position=0,next=0;
    while(position<frames) {
        const auto count=std::min<std::size_t>(512,frames-position);
        juce::AudioBuffer<float> buffer(2,int(count));
        buffer.clear();
        juce::MidiBuffer input;
        while(next<timeline.size()&&timeline[next].sampleOffset<position+count) {
            const auto& event=timeline[next++];
            require(event.sampleOffset>=position,"Unsorted processor timeline");
            input.addEvent(event.midi.data(),int(event.midiSize),
                int(event.sampleOffset-position));
        }
        processor.processBlock(buffer,input);
        std::copy_n(buffer.getReadPointer(0),count,audio.left.data()+position);
        std::copy_n(buffer.getReadPointer(1),count,audio.right.data()+position);
        position+=count;
    }
    for(std::size_t i=0;i<frames;++i)
        require(std::isfinite(audio.left[i])&&std::isfinite(audio.right[i]),
            "Nonfinite generated Oboe processor output");
    return audio;
}

void testGeneratedProcessor(const std::filesystem::path& root,std::size_t index,
                            const std::filesystem::path& broken) {
    qnd::Processor processor(root);
    if(!processor.generatedMediaMode()||processor.generatedMediaRecovery())
        throw std::runtime_error("Generated Oboe processor is in recovery: "+
            processor.libraryStatus().toStdString());
    require(processor.patches().at(index).available,"Processor hid the generated Oboe");
    const auto factory=qnd::presets::embeddedPrograms(qnd::presets::Bank::factory,
        processor.patches());
    const auto roadside=qnd::presets::embeddedPrograms(qnd::presets::Bank::roadside,
        processor.patches());
    require(roadside.size()==10,"Generated Oboe changed the expected Roadside roster");
    const auto oboePreset=std::find_if(factory.begin(),factory.end(),[](const auto& preset) {
        return preset.name=="Gorky Oboe";
    });
    require(oboePreset!=factory.end(),"Generated Oboe did not admit Gorky Oboe");
    juce::MemoryBlock preset;
    juce::AudioProcessor::copyXmlToBinary(*oboePreset->program,preset);
    processor.setStateInformation(preset.getData(),int(preset.getSize()));
    require(processor.getProgramName(0)=="Gorky Oboe"&&processor.layer(0).patch==int(index),
        "Gorky Oboe did not restore the exact generated patch");
    const auto profile=processor.patchControlProfile(0);
    const auto attack=static_cast<int>(qnd::PatchControl::tvaAttack);
    const auto release=static_cast<int>(qnd::PatchControl::tvaRelease);
    for(int control=0;control<int(qnd::patchControlCount);++control)
        require(qnd::patchControlEditable(profile,control)
            ==oboeControlAvailable(static_cast<qnd::PatchControl>(control)),
            "Processor exposed the wrong Oboe TVA/TVF edits");

    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    const auto state=juce::AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
    require(state&&!state->hasAttribute("mediaFolder"),
        "Generated Oboe persisted a workstation media path");
    qnd::Processor restored(root);
    restored.setStateInformation(saved.getData(),int(saved.getSize()));
    require(restored.getProgramName(0)=="Gorky Oboe"&&restored.layer(0).patch==int(index),
        "Saved program did not reopen with the generated patch");
    processor.prepareToPlay(44100.,512);
    restored.prepareToPlay(44100.,512);
    const std::array phrase{midi(0,0x90,68,100),midi(8192,0x80,68)};
    const auto audio=take(processor,phrase,24000);
    require(energy(audio)>0.0&&audio==take(restored,phrase,24000),
        "Saved generated Oboe program did not reproduce its Gorky Oboe render");

    for(auto* instance:{&processor,&restored}) {
        instance->releaseResources();
        instance->setLayerTranspose(0,0);
        for(int slot=0;slot<qnd::Processor::effectCount;++slot)
            instance->setMasterEffect(slot,qnd::Processor::off);
        instance->prepareToPlay(44100.,512);
    }
    // Use dry, concert-pitch copies for controller comparisons. The
    // shipping preset above is recalled with its full authored setup.
    juce::MemoryBlock performanceState;
    processor.getStateInformation(performanceState);
    constexpr unsigned modulationFrame=8192;
    const std::array plain{midi(0,0x90,68,100)};
    const std::array cc1{midi(0,0x90,68,100),midi(modulationFrame,0xb0,1,127)};
    const auto unchanged=take(processor,plain,32768);
    const auto modulated=take(restored,cc1,32768);
    require(difference(unchanged,modulated,0,modulationFrame)==0.0
        &&difference(unchanged,modulated,modulationFrame+512)>1.e-6,
        "Generated Oboe lost the held-note CC1 response or changed its pre-event audio");

    for(auto* instance:{&processor,&restored}) {
        instance->releaseResources();
        instance->prepareToPlay(44100.,512);
    }
    constexpr unsigned wheelAt=12288,noteOff=16384,pedalAt=noteOff+2205;
    const auto reset=midi(0,0xb0,121,0),note=midi(0,0x90,72,80);
    const auto wheel=midi(wheelAt,0xe0,1,112),off=midi(noteOff,0x80,72);
    const std::array dryPerformance{reset,note,wheel,off,midi(pedalAt,0xb0,64,63)};
    const std::array editedPerformance{reset,note,midi(8192,0xb0,101,0),
        midi(8192,0xb0,100,0),midi(8192,0xb0,6,12),wheel,off,midi(pedalAt,0xb0,64,64)};
    const auto dry=take(processor,dryPerformance,32768);
    const auto edited=take(restored,editedPerformance,32768);
    require(difference(dry,edited,0,wheelAt)==0.
            &&difference(dry,edited,wheelAt+512,noteOff)>1.e-6
            &&energy(edited,27000)>10.*energy(dry,27000),
        "QnD processor did not route bend sensitivity and sustain re-press into Gorky Oboe");

    processor.setStateInformation(performanceState.getData(),int(performanceState.getSize()));
    processor.setPatchControl(0,attack,1.f);
    processor.setPatchControl(0,release,1.f);
    juce::MemoryBlock shapedState;
    processor.getStateInformation(shapedState);
    restored.setStateInformation(shapedState.getData(),int(shapedState.getSize()));
    for(auto* instance:{&processor,&restored}) {
        instance->releaseResources();
        instance->prepareToPlay(44100.,512);
    }
    const std::array shapedPhrase{reset,midi(0,0x90,86,80),midi(noteOff,0x80,86)};
    const auto shaped=take(processor,shapedPhrase,32768);
    require(energy(shaped)>0.&&shaped==take(restored,shapedPhrase,32768),
        "Gorky Oboe did not recall its shaped TVA settings");
    restored.setStateInformation(performanceState.getData(),int(performanceState.getSize()));
    restored.releaseResources();
    restored.prepareToPlay(44100.,512);
    const auto original=take(restored,shapedPhrase,32768);
    require(energy(shaped,0,512)<energy(original,0,512),
        "Saved Oboe Attack shape did not reach the processor renderer");

    const auto cutoff=static_cast<int>(qnd::PatchControl::cutoff);
    const auto resonance=static_cast<int>(qnd::PatchControl::resonance);
    processor.setStateInformation(performanceState.getData(),int(performanceState.getSize()));
    processor.setPatchControl(0,cutoff,-1.f);
    processor.setPatchControl(0,resonance,1.f);
    juce::MemoryBlock filteredState;
    processor.getStateInformation(filteredState);
    restored.setStateInformation(filteredState.getData(),int(filteredState.getSize()));
    require(restored.layer(0).shape[qnd::PatchControl::cutoff]==-1.f
            &&restored.layer(0).shape[qnd::PatchControl::resonance]==1.f,
        "Gorky Oboe did not recall its TVF settings");
    for(auto* instance:{&processor,&restored}) {
        instance->releaseResources();
        instance->prepareToPlay(44100.,512);
    }
    const auto filtered=take(processor,shapedPhrase,32768);
    require(energy(filtered)>0.&&filtered==take(restored,shapedPhrase,32768)
            &&difference(original,filtered,1024,noteOff)>1.e-6,
        "Saved Oboe TVF settings did not reach the renderer");

    restored.setStateInformation(performanceState.getData(),int(performanceState.getSize()));
    restored.setMidiControllerProfile(qnd::midi::ControllerProfile::off,false);
    restored.releaseResources();
    restored.prepareToPlay(44100.,512);
    const std::array filterMidi{reset,midi(0,0xb0,74,0),midi(0,0xb0,71,127),
        shapedPhrase[1],shapedPhrase[2]};
    require(take(restored,filterMidi,32768)==filtered,
        "Unmapped CC74 and CC71 did not reach the QnD Oboe renderer");

    for(auto* instance:{&processor,&restored}) {
        instance->setStateInformation(performanceState.getData(),int(performanceState.getSize()));
        instance->setMidiControllerProfile(qnd::midi::ControllerProfile::off,false);
        instance->releaseResources();
        instance->prepareToPlay(44100.,512);
    }
    constexpr unsigned destinationAt=8192;
    const auto source=midi(0,0x90,72,80),destination=midi(destinationAt,0x90,84,80);
    const std::array withoutGlide{reset,source,destination};
    const std::array withGlide{reset,source,midi(destinationAt,0xb0,5,64),
        midi(destinationAt,0xb0,65,127),destination};
    const auto without=take(processor,withoutGlide,32768);
    const auto with=take(restored,withGlide,32768);
    require(difference(without,with,0,destinationAt)==0.
            &&difference(without,with,destinationAt+512)>1.e-6,
        "QnD failed to route CC5 and CC65 into the generated Gorky Oboe voice");

    if(!broken.empty()) {
        auto recoveryOwner=std::make_unique<qnd::Processor>(broken);
        auto& recovery=*recoveryOwner;
        require(recovery.generatedMediaRecovery()
            &&recovery.libraryStatus().contains("qualified Oboe map"),
            "A changed Oboe control file bypassed the native pin");
        recovery.setStateInformation(saved.getData(),int(saved.getSize()));
        require(recovery.getProgramName(0)=="Gorky Oboe"&&recovery.layer(0).patch==int(index),
            "MU-10 recovery lost the saved Oboe program");
        recovery.prepareToPlay(44100.,512);
        require(energy(take(recovery,phrase,24000))==0.0,
            "A broken Oboe bank exposed partial playback");
        const auto meter=recovery.takeConsoleLevels();
        require(meter.samplePeak==std::array{0.f,0.f}&&meter.liveReductionDb==0.f
            &&meter.rmsDb==std::array{qnd::consoleSilenceDbFS,qnd::consoleSilenceDbFS},
            "A broken Oboe bank published meter data");
        std::cout<<"PASS changed Oboe controls left the generated program open, silent and stateful\n";
    }
}

void testGeneratedOboe(const std::filesystem::path& root, bool fullRange,
                       const std::filesystem::path& broken={}) {
    require(std::filesystem::is_directory(root/"mu10"),"Missing generated Oboe bank");
    for(const auto* name:{"xs289a0.ic07","xr709a0.ic11"})
        require(!std::filesystem::exists(root/name)&&!std::filesystem::exists(root/"mu10"/name),
            "Generated Oboe fixture contains original MU-10 ROMs");
    qnd::BackendLibrary library(root);
    if(!library.generatedMediaReady())
        throw std::runtime_error("Generated Oboe library did not load: "+library.status());
    const auto& patches=library.patches();
    require(std::count_if(patches.begin(),patches.end(),[](const auto& patch) {
        return patch.available;
    })==632,"Combined generated library did not expose 632 playable patches");
    const auto oboe=std::find_if(patches.begin(),patches.end(),[](const auto& patch) {
        return patch.id==patchIdentity&&patch.available;
    });
    require(oboe!=patches.end(),"Generated library did not admit the exact Oboe patch");
    const auto index=std::size_t(oboe-patches.begin());
    callbackHeap::allocations=callbackHeap::deallocations=0;
    testProfileAndCoverage(library,index,true,fullRange);
    if (fullRange) testOboeFullRange(library,index);
    testGeneratedWheel(library,index);
    testOboePortamentoRememberedKey(library,index);
    testOboeLivePortamento(library,index);
    testOboeBendRange(library,index);
    testOboeBendZone(library,index);
    testOboePan(library,index);
    testOboeShaping(library,index);
    testOboeFilter(library,index);
    testOboeFactoryFilterRelease(library,index);
    testOboeSoftPedal(library,index);
    testOboeRepeatedNoteRelease(library,index);
    testPartitionAndRates(library,index);
    require(callbackHeap::allocations==0&&callbackHeap::deallocations==0,
        "Generated Oboe event/render/reset/shape path touched the heap");
    testGeneratedProcessor(root,index,broken);
    std::cout<<"MU-10 generated Oboe admission PASS: "<<checks
        <<" checks, 632 playable patches, "<<(fullRange?128:96)<<" Oboe keys, wheel and CC1, lifecycle,"
        <<" no original MU-10 ROMs, and Gorky Oboe save/restore.\n";
}
}

int main(int argc,char** argv) {
    try {
        testZonePitchVectorStartsEmpty();
        testSettledOboePitchWord();
        testSoftwareReferencePitchStep();
        testRetainedSoftwareReferenceTva();
        testOboeEnvelopeRegisters();
        testOboeFilterRegisters();
        testOboeFactoryFilterRegisters();
        testOboePortamentoTimer();
        if((argc==3||argc==4)&&(std::string_view(argv[1])=="--generated-oboe"
                ||std::string_view(argv[1])=="--generated-oboe-v2")) {
            testGeneratedOboe(std::filesystem::u8path(argv[2]), std::string_view(argv[1])=="--generated-oboe-v2",
                argc==4?std::filesystem::u8path(argv[3]):std::filesystem::path{});
            return 0;
        }
        require(argc==2||(argc==4&&std::string(argv[2])=="--write-d4-wav")||
            (argc==5&&std::string(argv[2])=="--write-key-wav"),
            "usage: QndMu10OboeTests <external owner-media folder> [--write-d4-wav <output.wav> | --write-key-wav <midi-key> <output.wav>] or --generated-oboe[-v2] <combined cache root>");
        qnd::BackendLibrary library;
        require(library.load(std::filesystem::u8path(argv[1])),
            "Owner media did not load through QnD");
        std::size_t index=library.patches().size(),matches=0;
        for(std::size_t n=0;n<library.patches().size();++n) {
            if(library.patches()[n].id==patchIdentity){index=n;++matches;}
        }
        require(matches==1,"Expected exactly one experimental Oboe catalog entry");
        if(!library.patches()[index].available)
            throw std::runtime_error("Experimental Oboe unavailable: "+library.patches()[index].availabilityReason+
                "; media load status: "+library.status());
        callbackHeap::allocations=callbackHeap::deallocations=0;
        testProfileAndCoverage(library,index,false,true);
        testOboeFullRange(library,index);
        testWheelAndIsolation(library,index);
        testOboePortamentoRememberedKey(library,index);
        testOboeLivePortamento(library,index);
        testOboeBendRange(library,index);
        testOboeBendZone(library,index);
        testOboePan(library,index);
        testOboeShaping(library,index);
        testOboeFilter(library,index);
        testOboeFactoryFilterRelease(library,index);
        testOboeSoftPedal(library,index);
        testOboeRepeatedNoteRelease(library,index);
        testPartitionAndRates(library,index);
        testApplicationTranspose(juce::File(juce::String::fromUTF8(argv[1])));
        if(argc==4)writeD4ReferenceWav(std::filesystem::u8path(argv[3]),library,index);
        if(argc==5)writeOboeKeyReferenceWav(std::filesystem::u8path(argv[4]),library,index,
            std::stoi(argv[3]));
        require(callbackHeap::allocations==0&&callbackHeap::deallocations==0,
            "Prepared Oboe event/render/reset/shape path touched the heap");
        std::cout<<"MU-10 experimental Oboe app admission PASS: "<<checks
            <<" checks, 128 keys, velocity/zone boundaries, wheel, lifecycle, three rates, partition/isolation, application transpose, zero callback heap activity.\n";
        return 0;
    } catch(const std::exception& error) {
        callbackHeap::active=false;
        std::cerr<<"MU-10 experimental Oboe admission FAIL: "<<error.what()<<'\n';
        return 1;
    }
}
