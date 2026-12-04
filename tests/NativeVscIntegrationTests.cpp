#include "PluginProcessor.h"
#include "NativeVscControlEvidence.h"
#include "qnd_vsc32_native/adel/backends/vsc32_backend.h"
#include "qnd_vsc32_native/adel/backends/vsc32_realtime.h"
#include "qnd_vsc32_native/adel/backends/vsc32_reference_backend.h"
#include "qnd_vsc32_native/adel/backends/vsc32_reference_realtime.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>
#include <cstring>
#include <limits>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace na = qnd_vsc32_native::adel;
namespace nb = qnd_vsc32_native::adel::backends;
using Event = gehenna::adel::RenderEvent;
using Audio = std::vector<float>;
void check(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }
Event midi(unsigned frame, int status, int a, int b = 0) {
    Event e{}; e.sampleOffset=frame; e.type=gehenna::adel::EventType::midi1;
    e.midi={uint8_t(status),uint8_t(a),uint8_t(b)};
    e.midiSize=((status&0xf0)==0xc0 || (status&0xf0)==0xd0)?2:3;
    return e;
}
std::vector<std::byte> read(const std::filesystem::path& p) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);
    check(bool(f),"Missing owner input: "+p.string());
    const auto n=f.tellg(); check(n>0,"Empty owner input");
    std::vector<std::byte> b(static_cast<size_t>(n)); f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(b.size()));
    check(bool(f),"Owner read failed"); return b;
}
struct Owner {
    std::array<std::vector<std::byte>,3> dat;
    std::vector<std::byte> driver;
    std::array<na::RomImageView,3> images;
    Owner() {
        const auto folder=std::filesystem::u8path(QND_DEFAULT_MEDIA_DIR);
        const std::array names{"vsc55.dat","vsc88.dat","vsc88pro.dat"};
        for(size_t i=0;i<3;++i) {
            dat[i]=read(folder/names[i]);
            images[i]={names[i],na::RomRole::wave,dat[i],na::EvidenceClass::softwareReference};
        }
        auto p=folder/"VSC.vxd";
        if(!std::filesystem::is_regular_file(p)) p=std::filesystem::u8path(QND_DEFAULT_VSC_MODULE);
        driver=read(p);
    }
};
struct Reference {
    std::unique_ptr<na::Backend> backend;
    std::unique_ptr<na::PreparedModel> model;
    Reference(const Owner& o,nb::Vsc32Profile profile) {
        nb::Vsc32PreparationOptions options;
        options.defaultProfile=profile; options.ownerDriverImage=o.driver;
        backend=nb::createVsc32ReferenceBackend(options);
        auto prepared=backend->prepare(o.images);
        check(bool(prepared),"Native preparation: "+prepared.error);
        model=std::move(prepared.model);
    }
};
size_t find(const qnd::BackendLibrary& lib,const char* prefix,int bank,int pc) {
    for(size_t i=0;i<lib.patches().size();++i) {
        const auto& p=lib.patches()[i];
        if(p.available && p.id.starts_with(prefix) && p.bankMsb==bank && p.program==pc) return i;
    }
    throw std::runtime_error("Missing integration fixture: "+std::string(prefix)+"/"+std::to_string(bank)+"/"+std::to_string(pc));
}
template<class Render>
Audio take(const std::vector<Event>& timeline,int frames,const std::vector<int>& chunks,
           Render render,const std::function<void(int)>& before={}) {
    Audio result; result.reserve(size_t(frames)*2); size_t next=0,block=0;
    for(int pos=0;pos<frames;) {
        const int n=std::min(frames-pos,chunks[block++%chunks.size()]);
        if(before) before(pos);
        std::vector<float> l(n),r(n); std::vector<Event> events;
        while(next<timeline.size() && timeline[next].sampleOffset<unsigned(pos+n)) {
            auto e=timeline[next++]; check(e.sampleOffset>=unsigned(pos),"Unsorted timeline");
            e.sampleOffset-=unsigned(pos); events.push_back(e);
        }
        render(l,r,events);
        for(int i=0;i<n;++i) {
            check(std::isfinite(l[i]) && std::isfinite(r[i]),"Nonfinite integration audio");
            result.push_back(l[i]); result.push_back(r[i]);
        }
        pos+=n;
    }
    return result;
}
Audio layerAudio(qnd::LayerEngine& e,const std::vector<Event>& events,int frames,
                 const std::vector<int>& chunks,const std::function<void(int)>& before={}) {
    return take(events,frames,chunks,[&](auto& l,auto& r,auto& input){e.render(l,r,input);},before);
}
Audio nativeAudio(Reference& ref,const qnd::Patch& patch,const std::vector<Event>& input,
                  int frames,const std::vector<int>& chunks,size_t* peakVoices=nullptr) {
    auto made=ref.backend->createInstance(*ref.model,44100.,1024);
    check(bool(made),"Native instance: "+made.error);
    auto& engine=*made.instance;
    // Same explicit dry panel settings as the production layer. Native default
    // effects are not a fair reference for the Designer's dry instrument.
    std::array<std::array<uint8_t,11>,3> dry{};
    constexpr std::array<uint8_t,3> addresses{0x33,0x3a,0x58};
    std::array<na::RenderEvent,3> dryEvents{};
    for(size_t i=0;i<3;++i) {
        dry[i]={0xf0,0x41,0x10,0x42,0x12,0x40,1,addresses[i],0,
            uint8_t((128-((0x40+1+addresses[i])&127))&127),0xf7};
        dryEvents[i]={0,na::EventType::sysex,{},0,dry[i]};
    }
    check(engine.render({{},{},dryEvents})==na::RenderStatus::ok,"Reference dry settings rejected");
    std::vector<Event> events{midi(0,0xb0,0,patch.bankMsb),midi(0,0xc0,patch.program),
        midi(0,0xb0,91,0),midi(0,0xb0,93,0),midi(0,0xb0,94,0)};
    events.insert(events.end(),input.begin(),input.end());
    if(patch.object==qnd::PatchObject::drumKit)
        for(auto& event:events)event.midi[0]=uint8_t((event.midi[0]&0xf0)|9U);
    return take(events,frames,chunks,[&](auto& l,auto& r,auto& current){
        std::vector<na::RenderEvent> native;
        for(const auto& e:current) native.push_back({e.sampleOffset,na::EventType::midi1,e.midi,e.midiSize,{}});
        check(engine.render({l,r,native})==na::RenderStatus::ok,"Native render failed");
        if(peakVoices) *peakVoices=std::max(*peakVoices,dynamic_cast<nb::Vsc32ReferenceEngine&>(engine).activeVoiceCount());
    });
}
double error(const Audio& a,const Audio& b,size_t stop=SIZE_MAX) {
    check(a.size()==b.size(),"Different audio lengths"); double peak=0;
    for(size_t i=0;i<std::min(a.size(),stop);++i) peak=std::max(peak,std::abs(double(a[i])-b[i]));
    return peak;
}
double energy(const Audio& a,size_t begin=0) {
    double sum=0; for(size_t i=begin;i<a.size();++i)sum+=double(a[i])*a[i]; return sum;
}
Audio processorAudio(qnd::Processor& p) {
    p.prepareToPlay(48000,256); Audio result;
    for(int block=0;block<160;++block) {
        juce::AudioBuffer<float> buffer(2,256);buffer.clear();juce::MidiBuffer events;
        if(block==0)events.addEvent(juce::MidiMessage::noteOn(1,60,uint8_t(100)),17);
        if(block==100)events.addEvent(juce::MidiMessage::noteOff(1,60),0);
        p.processBlock(buffer,events);
        for(int s=0;s<256;++s)for(int channel=0;channel<2;++channel)
            result.push_back(buffer.getSample(channel,s));
    }
    return result;
}
void dryProcessor(qnd::Processor& p,int index) {
    p.newProgram();for(int i=0;i<qnd::Processor::layerCount;++i)p.clearLayer(i);
    check(p.assignPatch(0,index),"Cannot assign MIDI Learn fixture");
    for(int i=0;i<qnd::Processor::effectCount;++i) {
        p.setLayerEffect(0,i,0);p.setMasterEffect(i,qnd::Processor::off);p.setMasterAmount(i,0);
    }
    p.setMasterAmp(0.f);p.setMasterGain(0);p.setLayerGain(0,0);p.setLayerPan(0,0);
}
int catalogCheck(const Owner& owner,const qnd::BackendLibrary& lib) {
    const std::array prefixes{"roland.vsc32.sc55.","roland.vsc32.sc88.","roland.vsc32.sc88pro."};
    const std::array profiles{nb::Vsc32Profile::sc55,nb::Vsc32Profile::sc88,nb::Vsc32Profile::sc88pro};
    size_t coordinates=0,placements=0;
    for(size_t profile=0;profile<3;++profile) {
        Reference ref(owner,profiles[profile]);
        const auto decoded=nb::decodeVsc32Container(profiles[profile],owner.dat[profile]);
        check(bool(decoded),"Profile audit owner container rejected");
        const auto topology=nb::decodeVsc32DefinitionTopology(decoded->definition,decoded->pcm.size());
        check(bool(topology),"Profile audit topology rejected");
        for(size_t index=0;index<lib.patches().size();++index) {
            const auto& patch=lib.patches()[index];
            if(!patch.available || patch.object!=qnd::PatchObject::melodic || !patch.id.starts_with(prefixes[profile]))continue;
            auto layer=lib.createEngine(index,44100.,1024);check(bool(layer),"Catalog native layer missing");
            const auto tone=topology->variationToneIndices[patch.bankMsb*128+patch.program];
            const auto& controls=layer->patchControlProfile();
            for(unsigned control=0;control<7;++control) {
                const auto& info=controls.controls[control];
                if(!info.enabled())continue;
                check(info.behaviourEvidence=="QnD.VscControlFunctions","Enabled control lacks independent witness suite");
                for(const auto& target:info.targets)
                    check((qnd::nativeVscControlMask(unsigned(profile),tone,target.partial)&(1U<<control))!=0,
                          "Profile admits an unqualified partial");
            }
            for(int key:{0,60,96})for(int velocity:{1,64,127}) {
                layer->reset();
                const std::vector<Event> phrase{midi(17,0x90,key,velocity)};
                const auto expected=nativeAudio(ref,patch,phrase,1024,{1,7,63,128,509,1024});
                const auto actual=layerAudio(*layer,phrase,1024,{1,7,63,128,509,1024});
                check(error(expected,actual)==0,"Catalog Original/native PCM mismatch: "+patch.id+
                    " key="+std::to_string(key)+" velocity="+std::to_string(velocity));
                ++placements;
            }
            if(++coordinates%250==0)std::cout<<"Catalog native PCM coordinates "<<coordinates<<'\n';
        }
    }
    check(coordinates==1794 && placements==16146,"Unexpected VSC catalog comparison coverage");
    std::cout<<"PASS untouched native/catalog PCM: "<<coordinates<<" coordinates, "<<placements
        <<" key/velocity placements, max error=0 (not original Roland PCM parity)\n";
    return 0;
}
int drumCheck(const Owner& owner,const qnd::BackendLibrary& lib) {
    const std::array prefixes{"roland.vsc32.sc55.","roland.vsc32.sc88.","roland.vsc32.sc88pro."};
    const std::array profiles{nb::Vsc32Profile::sc55,nb::Vsc32Profile::sc88,nb::Vsc32Profile::sc88pro};
    const std::array<size_t,3> counts{10,15,26};
    size_t total=0,placements=0;
    for(size_t profile=0;profile<3;++profile) {
        Reference ref(owner,profiles[profile]);size_t count=0;
        const auto container=nb::decodeVsc32Container(profiles[profile],owner.dat[profile]);
        check(bool(container),"Drum catalog owner container rejected");
        const auto topology=nb::decodeVsc32DefinitionTopology(container->definition,container->pcm.size());
        check(bool(topology),"Drum catalog owner topology rejected");
        for(size_t index=0;index<lib.patches().size();++index) {
            const auto& patch=lib.patches()[index];
            if(patch.object!=qnd::PatchObject::drumKit || !patch.id.starts_with(prefixes[profile]))continue;
            check(patch.available,"Owner kit unavailable: "+patch.id);
            const auto kit=topology->drumProgramKitIndices[patch.program];
            check(kit<topology->drumKits.size(),"Wrong owner kit program");
            auto name=std::string_view(topology->drumKits[kit].name);
            while(!name.empty() && name.back()==' ')name.remove_suffix(1);
            check(name==patch.name,"Wrong owner kit name");
            auto layer=lib.createEngine(index,44100.,1024);check(bool(layer),"Drum layer missing");
            for(const auto& control:layer->patchControlProfile().controls)
                check(!control.enabled(),"Unevidenced kit shaping control enabled");
            double sum=0;
            // Every key includes absent entries and each kit's receive-on,
            // remapped play note, pitch/zone, pan and level data.
            for(int key=0;key<128;++key) {
                layer->reset();
                const std::vector<Event> phrase{midi(17,0x90,key,100),midi(333,0x80,key)};
                const auto expected=nativeAudio(ref,patch,phrase,1024,{1,7,63,128,509});
                const auto actual=layerAudio(*layer,phrase,1024,{1,7,63,128,509});
                check(error(expected,actual)==0,"Drum per-key native PCM mismatch: "+patch.id+" key="+std::to_string(key));
                sum+=energy(actual);++placements;
            }
            check(sum>1.e-12,"Kit rendered no audible keys");
            const std::vector<Event> phrase{midi(0,0x90,46,127),midi(7,0x90,36,1),midi(19,0xb0,64,127),
                midi(129,0x90,42,100),midi(257,0x80,46),midi(300,0x90,38,64),midi(401,0x90,38,110),
                midi(500,0x90,38,0),midi(601,0xb0,121,0),midi(711,0x90,36,127),
                midi(800,0xb0,123,0),midi(901,0xb0,120,0)};
            layer->reset();const auto expected=nativeAudio(ref,patch,phrase,2048,{512});
            const auto actual=layerAudio(*layer,phrase,2048,{1,7,63,128,509});
            check(error(expected,actual)==0,"Kit retrigger/choke/pedal/reset split-block mismatch: "+patch.id);
            layer->reset();auto locked=phrase;locked.insert(locked.begin(),midi(0,0xc0,127));
            locked.insert(locked.begin(),midi(0,0xb0,0,99));
            check(error(expected,layerAudio(*layer,locked,2048,{512}))==0,"Incoming MIDI replaced fixed kit identity");
            ++count;++total;
        }
        check(count==counts[profile],"Native kit catalog coverage drifted");
    }
    std::cout<<"PASS "<<total<<" owner kits / "<<placements<<" per-key PCM comparisons, lifecycle and fixed kit identity\n";
    return 0;
}
Audio productCc1Audio(juce::AudioProcessor& processor,qnd::Processor* ui,double rate) {
    processor.releaseResources();processor.setRateAndBufferSizeDetails(rate,512);processor.prepareToPlay(rate,512);
    const std::vector<Event> timeline{midi(0,0xb0,121,0),midi(17,0x90,60,100),
        midi(8192,0xb0,1,64),midi(16384,0xb0,1,127),midi(20480,0xb0,66,127),
        midi(24576,0x80,60),midi(28672,0xb0,1,64),midi(32768,0xb0,66,0),
        midi(36864,0x90,60,100),midi(40960,0xb0,64,127),midi(45056,0x80,60),
        midi(49152,0xb0,1,127),midi(53248,0xb0,64,0),
        midi(57344,0xb0,1,0),midi(65536,0xb0,121,0),midi(73728,0x90,67,100),midi(81920,0xb0,1,127)};
    Audio result;result.reserve(size_t(rate*4));size_t next=0;
    for(int pos=0;pos<int(rate*2);pos+=512) {
        const int count=std::min(512,int(rate*2)-pos);juce::AudioBuffer<float> audio(2,count);audio.clear();juce::MidiBuffer events;
        while(next<timeline.size()&&timeline[next].sampleOffset<unsigned(pos+count)) {
            const auto& event=timeline[next++];
            if(ui&&(event.midi[0]&0xf0)==0xb0&&event.midi[1]==1) {
                check(event.sampleOffset==unsigned(pos),"UI CC1 fixture is not on a callback boundary");ui->setModWheel(event.midi[2]);
            } else events.addEvent(juce::MidiMessage(event.midi.data(),event.midiSize,0.),int(event.sampleOffset)-pos);
        }
        processor.processBlock(audio,events);
        for(int s=0;s<count;++s)for(int c=0;c<2;++c) {
            const auto sample=audio.getSample(c,s);check(std::isfinite(sample)&&std::abs(sample)<.891251f,"CC1 bypassed product output safety");result.push_back(sample);
        }
    }
    processor.releaseResources();return result;
}
int cc1ProductCheck(const qnd::BackendLibrary& lib,const char* artifact=nullptr,bool scva=false) {
    struct Fixture {const char* prefix;int bank,program;};
    const std::vector<Fixture> fixtures=scva
        ? std::vector<Fixture>{{"roland.scva.sc88pro-map.",0,0},{"roland.scva.sc88pro-map.",33,7}}
        : std::vector<Fixture>{{"roland.vsc32.sc55.",0,0},{"roland.vsc32.sc88.",0,0},{"roland.vsc32.sc88pro.",0,0}};
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    juce::VST3PluginFormat format;
    if(artifact) {
        juce::OwnedArray<juce::PluginDescription> descriptions;format.findAllTypesForFile(descriptions,juce::String::fromUTF8(artifact));
        check(descriptions.size()==1&&descriptions[0]->version==JucePlugin_VersionString,"CC1 loaded the wrong VST3 checkpoint");
        juce::String problem;plugin=format.createInstanceFromDescription(*descriptions[0],48000,512,problem);
        check(bool(plugin),"CC1 VST3 creation failed: "+problem.toStdString());
    }
    for(unsigned profile=0;profile<fixtures.size();++profile) {
        const auto& fixture=fixtures[profile];
        const auto index=int(find(lib,fixture.prefix,fixture.bank,fixture.program));
        for(double rate:{44100.,48000.,96000.}) {
            const int frames=int(rate*2);
            const std::vector<Event> events{midi(17,0x90,60,100),midi(499,0xb0,1,64),midi(500,0xb0,1,127),midi(501,0xb0,1,0),
                midi(8191,0xb0,1,64),midi(16387,0xb0,1,127),midi(24579,0xb0,64,127),
                midi(32771,0x80,60),midi(40963,0xb0,1,64),midi(49153,0xb0,64,0),midi(57347,0xb0,121,0)};
            auto layer=lib.createEngine(index,rate,1024);check(bool(layer),"Missing product CC1 layer");
            const auto regular=layerAudio(*layer,events,frames,{512});layer->reset();
            check(layerAudio(*layer,events,frames,{1,7,127,499,500,501,1024})==regular,"VSC product CC1 differs across host partitions");
            auto zeroWheelEvents=events;
            for(auto& event:zeroWheelEvents)if((event.midi[0]&0xf0)==0xb0&&event.midi[1]==1)event.midi[2]=0;
            layer->reset();const auto neutral=layerAudio(*layer,zeroWheelEvents,frames,{512});
            check(error(regular,neutral)>1.e-7,"VSC product CC1 comparison is inaudible/vacuous");
            qnd::Processor reference;dryProcessor(reference,index);
            juce::MemoryBlock saved;reference.getStateInformation(saved);
            const auto midiAudio=productCc1Audio(reference,nullptr,rate);
            juce::MemoryBlock after;reference.getStateInformation(after);check(saved==after,"Transient CC1 changed product program state");
            if(plugin) {
                juce::XmlElement wrapper("VST3PluginState");wrapper.createNewChildElement("IComponent")->addTextElement(saved.toBase64Encoding());
                juce::MemoryBlock hostState;juce::AudioProcessor::copyXmlToBinary(wrapper,hostState);
                plugin->setStateInformation(hostState.getData(),int(hostState.getSize()));
                const auto actual=productCc1Audio(*plugin,nullptr,rate);
                check(error(midiAudio,actual)<1.e-7,"Actual VST3 CC1 differs from the product reference");
                plugin->setStateInformation(hostState.getData(),int(hostState.getSize()));
                check(error(actual,productCc1Audio(*plugin,nullptr,rate))==0,"Actual VST3 CC1 restoration is not deterministic");
            } else {
                reference.setStateInformation(saved.getData(),int(saved.getSize()));
                check(error(midiAudio,productCc1Audio(reference,&reference,rate))==0,"UI Mod Wheel differs from identical VSC host CC1");
                const auto inherited=[&](int resend){
                    qnd::Processor p;dryProcessor(p,index);p.prepareToPlay(rate,512);p.setModWheel(127);
                    const auto empty=[&]{juce::AudioBuffer<float> a(2,512);a.clear();juce::MidiBuffer m;p.processBlock(a,m);return a.getMagnitude(0,512);};
                    empty();p.setLayerMute(0,true);empty();p.setLayerMute(0,false);
                    check(p.assignPatch(1,index),"Cannot assign inherited CC1 layer");
                    Audio audio;
                    for(int block=0;block<96;++block){
                        juce::AudioBuffer<float> a(2,512);a.clear();juce::MidiBuffer m;
                        if(block==0){if(resend>=0)m.addEvent(juce::MidiMessage::controllerEvent(1,1,resend),0);m.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),17);}
                        p.processBlock(a,m);for(int s=0;s<512;++s)for(int c=0;c<2;++c)audio.push_back(a.getSample(c,s));
                    }
                    p.panicFromUI();check(empty()==0&&p.modWheel()==0,"Product Panic did not clear VSC wheel/audio state");p.releaseResources();return audio;
                };
                const auto held=inherited(-1);check(error(held,inherited(127))==0,"New/unmuted layer lost VSC CC1 inheritance");
                check(error(held,inherited(0))>1.e-7,"VSC inheritance test does not discriminate wheel position");
            }
            std::cout<<"PASS "<<(plugin?"actual VST3":"product/UI/inheritance")<<" CC1 profile="<<profile<<" rate="<<rate<<'\n';
        }
    }
    return 0;
}
int main(int argc,char** argv) {
    juce::ScopedJuceInitialiser_GUI gui; std::cout<<std::unitbuf;
    try {
        Owner owner; qnd::BackendLibrary lib;
        if(argc==2 && std::string(argv[1])=="--catalog")return catalogCheck(owner,lib);
        if(argc==2 && std::string(argv[1])=="--drums")return drumCheck(owner,lib);
        if(argc==2 && std::string(argv[1])=="--cc1")return cc1ProductCheck(lib);
        if(argc==3 && std::string(argv[1])=="--cc1-vst3")return cc1ProductCheck(lib,argv[2]);
        if(argc==2 && std::string(argv[1])=="--scva-cc1")return cc1ProductCheck(lib,nullptr,true);
        if(argc==3 && std::string(argv[1])=="--scva-cc1-vst3")return cc1ProductCheck(lib,argv[2],true);
        const std::array prefixes{"roland.vsc32.sc55.","roland.vsc32.sc88.","roland.vsc32.sc88pro."};
        const std::array profiles{nb::Vsc32Profile::sc55,nb::Vsc32Profile::sc88,nb::Vsc32Profile::sc88pro};
        const std::vector<int> regular{512},split{1,7,63,128,509,1024};
        for(size_t profile=0;profile<3;++profile) {
            Reference ref(owner,profiles[profile]);
            std::vector<std::array<int,5>> fixtures{{0,48,60,100,-1},{8,4,60,100,-1}};
            if(profile==0)fixtures.push_back({16,4,0,1,1});
            else {fixtures.push_back({1,26,60,100,1});fixtures.push_back({24,48,60,100,1});}
            for(const auto& f:fixtures) {
                const auto index=find(lib,prefixes[profile],f[0],f[1]);
                const auto& patch=lib.patches()[index];
                const std::vector<Event> phrase{midi(17,0x90,f[2],f[3]),midi(4099,0x80,f[2])};
                auto layer=lib.createEngine(index,44100.,1024); check(layer!=nullptr,"Native QnD layer unavailable");
                layer->setPatchShape({}); size_t peak=0;
                const auto expected=nativeAudio(ref,patch,phrase,16384,split,&peak);
                const auto actual=layerAudio(*layer,phrase,16384,split);
                check(error(expected,actual)==0.,"Original differs from untouched native: "+patch.id);
                if(f[4]>=0)check(peak==size_t(f[4]),"Corrected native partial fixture changed: "+patch.id);
                if(f[3]==100)check(energy(actual)>1.e-12,"Audible control fixture is silent");
                std::cout<<"PASS direct untouched native Original "<<patch.id<<" voices="<<peak<<'\n';
            }
            const auto index=find(lib,prefixes[profile],8,4);
            const auto& patch=lib.patches()[index];
            const std::vector<Event> control{midi(17,0x90,60,100),midi(1003,0xb0,7,80),
                midi(1501,0xb0,121,0),midi(2501,0x80,60),midi(3003,0x90,67,100),midi(6501,0x80,67)};
            auto locked=control;
            locked.insert(locked.begin()+2,{midi(1201,0xbf,0,0),midi(1201,0xbf,32,4),midi(1201,0xcf,115)});
            auto layer=lib.createEngine(index,44100.,1024); check(layer!=nullptr,"Locked layer unavailable");
            check(error(nativeAudio(ref,patch,control,16384,split),layerAudio(*layer,locked,16384,split))==0.,
                "PC/BankLSB/CC121 broke fixed identity");
            std::cout<<"PASS fixed identity/CC121 "<<prefixes[profile]<<'\n';
            for(double rate:{48000.,96000.}) {
                auto a=lib.createEngine(index,rate,1024),b=lib.createEngine(index,rate,1024);
                check(a&&b,"Host-rate bridge unavailable");
                const int total=int(rate*.5);
                const std::vector<Event> phrase{midi(17,0x90,60,100),midi(unsigned(rate*.25)+3,0x80,60)};
                const auto baseline=layerAudio(*a,phrase,total,regular);
                const auto sliced=layerAudio(*b,phrase,total,split);
                check(energy(baseline)>1.e-12,"Host-rate layer silent");
                check(error(baseline,sliced)<1.e-6,"Resampling depends on host partition");
                b->reset();check(error(sliced,layerAudio(*b,phrase,total,split))==0.,"Reset changed profile/resampler continuation");
                auto isolated=lib.createEngine(index,rate,1024),interleaved=lib.createEngine(index,rate,1024);
                auto busy=lib.createEngine(find(lib,prefixes[(profile+1)%3],0,48),rate,1024);
                check(isolated&&interleaved&&busy,"Isolation engines unavailable");
                const auto alone=layerAudio(*isolated,phrase,total,regular);
                const auto mixed=layerAudio(*interleaved,phrase,total,regular,[&](int pos){
                    busy->reset();qnd::PatchShape shape;shape.values[0]=pos%2?.7f:-.7f;busy->setPatchShape(shape);
                    std::array<float,32> l{},r{};std::array<Event,2> e{midi(0,0xe0,0,96),midi(1,0x90,72,90)};
                    busy->render(l,r,e);
                });
                check(error(alone,mixed)==0.,"Another profile changed this layer");
                std::cout<<"PASS split/reset/profile isolation "<<prefixes[profile]<<rate<<'\n';
            }
            const auto strings=find(lib,prefixes[profile],0,48);
            auto original=lib.createEngine(strings,44100.,1024);check(original!=nullptr,"Controls fixture unavailable");
            const auto& controls=original->patchControlProfile();
            check(controls.controls[0].enabled() && controls.controls[2].enabled(),
                  "Qualified native TVA Attack/Release disabled");
            check(!controls.controls[7].enabled(),"Native VSC must not advertise guessed resonance");
            const std::vector<Event> held{midi(17,0x90,60,100),midi(80*256,0x80,60)};
            auto tail=[&](bool change){auto e=lib.createEngine(strings,44100.,1024);qnd::PatchShape shape;
                shape.values[2]=shape.values[5]=1;e->setPatchShape(shape);
                return layerAudio(*e,held,240*256,{256},[&](int pos){if(change&&pos==110*256){shape.values[2]=shape.values[5]=-1;e->setPatchShape(shape);}});};
            const auto longTail=tail(false),shortTail=tail(true);
            check(error(longTail,shortTail,110*256*2)==0.,"Release edit changed pre-edit audio");
            check(energy(longTail,140*256*2)>1.e-10,"Live-release comparison fixture has no tail");
            check(energy(shortTail,140*256*2)<energy(longTail,140*256*2)*.5,"Native live release did not shorten tail");
            std::cout<<"PASS expected TVA controls/live Release "<<prefixes[profile]<<'\n';
            qnd::Processor learned,baseline,restored;
            dryProcessor(learned,int(strings));dryProcessor(baseline,int(strings));
            const int target=qnd::Processor::midiTargetLayerShape(0,0);
            check(learned.beginMidiLearn(target),"Native shape Learn unavailable");
            learned.prepareToPlay(48000,256);
            for(int value:{64,0}) {
                juce::AudioBuffer<float> buffer(2,256);buffer.clear();juce::MidiBuffer cc;
                cc.addEvent(juce::MidiMessage::controllerEvent(1,74,value),0);learned.processBlock(buffer,cc);
            }
            check(learned.midiCCForTarget(target)==74 && learned.layer(0).shape.values[0]==-1,
                  "Learned CC did not reach native TVA shape");
            juce::MemoryBlock state;learned.getStateInformation(state);
            restored.setStateInformation(state.getData(),int(state.getSize()));
            check(restored.midiCCForTarget(target)==74 && restored.layer(0).shape.values[0]==-1,
                  "Native shaping/Learn state lost");
            const auto changed=processorAudio(learned),plain=processorAudio(baseline);
            check(error(changed,plain)>1.e-6,"Learned native TVA edit had no audio response");
            check(error(changed,processorAudio(restored))==0,"Restored native learned shape changed audio");
            std::cout<<"PASS native VSC MIDI Learn shape/audio/state "<<prefixes[profile]<<'\n';
        }
        // Opaque extension snapshots reject malformed state atomically.
        nb::Vsc32PreparationOptions options;options.ownerDriverImage=owner.driver;
        auto backend=nb::createVsc32Backend(options);auto model=backend->prepare(owner.images);
        check(bool(model),"Snapshot preparation failed");
        auto made=backend->createInstance(*model.model,44100.,1024);check(bool(made),"Snapshot instance failed");
        auto& shaped=dynamic_cast<nb::Vsc32DryEngine&>(*made.instance);
        const std::array<float,8> shape{.125f,-.25f,.375f,-.5f,.625f,-.75f,.875f,0.f};
        shaped.setDesignerShape(shape);
        std::vector<std::byte> saved(shaped.stateSize()),after(saved.size());
        check(shaped.serializeState(saved)==na::StateStatus::ok,"Snapshot serialization failed");
        auto invalid=saved;const auto bytes=std::as_bytes(std::span(shape));
        const auto match=std::search(invalid.begin(),invalid.end(),bytes.begin(),bytes.end());
        check(match!=invalid.end(),"Designer shape missing from native snapshot");
        const float nan=std::numeric_limits<float>::quiet_NaN();
        std::memcpy(&*match,&nan,sizeof(nan));
        // Make the live controller/voice state differ from the corrupted
        // snapshot, so a reject after partial restore cannot pass vacuously.
        std::array<float,512> left{},right{};
        std::array<na::RenderEvent,2> control{{
            {0,na::EventType::midi1,{0xb0,7,40},3,{}},
            {1,na::EventType::midi1,{0x90,60,100},3,{}}}};
        check(shaped.render({left,right,control})==na::RenderStatus::ok,"State precondition render failed");
        std::vector<std::byte> beforeAttempt(saved.size());
        check(shaped.serializeState(beforeAttempt)==na::StateStatus::ok && beforeAttempt!=saved,
            "Atomic rejection test lacks different live state");
        auto withdrawn=saved;const std::uint16_t priorEligibilityVersion=0x8013U;
        std::memcpy(withdrawn.data()+4,&priorEligibilityVersion,sizeof(priorEligibilityVersion));
        check(shaped.deserializeState(withdrawn)==na::StateStatus::incompatibleState,
              "Prior unqualified opaque voice state admitted");
        check(shaped.serializeState(after)==na::StateStatus::ok && beforeAttempt==after,
              "Rejected prior capability snapshot mutated the engine");
        check(shaped.deserializeState(invalid)==na::StateStatus::incompatibleState,"Malformed shape admitted");
        check(shaped.serializeState(after)==na::StateStatus::ok && beforeAttempt==after,"Rejected snapshot partly mutated engine");
        check(shaped.deserializeState(saved)==na::StateStatus::ok,"Valid extension snapshot rejected");
        std::cout<<"PASS native snapshot shape roundtrip/atomic corruption rejection\n";
        std::cout<<"PASS native VSC production integration (not original-engine PCM parity)\n"; return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
