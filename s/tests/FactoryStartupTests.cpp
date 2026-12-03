#include "PluginProcessor.h"
#include "CanvasFullControlCodec.h"
#include "CanvasFullLibrary.h"
#include "DesignerRoster.h"
#include "GeneratedLibrary.h"
#include "PatchBrowserModel.h"
#include "PresetLibrary.h"
#include "VirtualGenerated.h"
#include "Vsc32ControlProjection.h"
#include "../dsp/candidates/warble-blue-streaming-20261104/PreparedPitchCore.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
void check(bool value,const std::string& message){if(!value)throw std::runtime_error(message);}
juce::MemoryBlock state(juce::AudioProcessor& p){juce::MemoryBlock b;p.getStateInformation(b);return b;}
std::unique_ptr<juce::XmlElement> component(const juce::MemoryBlock& b){
 auto xml=juce::AudioProcessor::getXmlFromBinary(b.getData(),int(b.getSize()));check(xml!=nullptr,"Missing state XML");
 if(xml->hasTagName("QNDProgram"))return xml;
 auto* part=xml->getChildByName("IComponent");check(part!=nullptr,"Missing VST3 component");
 juce::MemoryBlock inner;check(inner.fromBase64Encoding(part->getAllSubText()),"Invalid component base64");
 auto result=juce::AudioProcessor::getXmlFromBinary(inner.getData(),int(inner.getSize()));check(result!=nullptr,"Missing program component XML");return result;
}
juce::MemoryBlock binary(const juce::XmlElement& xml){juce::MemoryBlock b;juce::AudioProcessor::copyXmlToBinary(xml,b);return b;}
juce::MemoryBlock wrapped(const juce::XmlElement& xml){
 auto inner=binary(xml);juce::XmlElement root("VST3PluginState");root.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());return binary(root);
}
qnd::presets::Preset historicalProgram(const char* path, const std::vector<qnd::Patch>& patches)
{
    const auto file = juce::File(juce::String::fromUTF8(QND_TEST_PROGRAM_ROOT)).getChildFile(path);
    auto program = qnd::presets::parse(qnd::presets::readProgram(file));
    check(program && qnd::presets::resolves(*program, patches), std::string("Invalid historical program ") + path);
    const auto name = program->getStringAttribute("name");
    return {file.getFileName(), name, std::move(program)};
}
int exact(const qnd::Processor& p,const std::string& id){
 const auto& c=p.patches();auto it=std::find_if(c.begin(),c.end(),[&](const auto& v){return v.id==id&&v.available;});
 check(it!=c.end(),"Missing exact fixture: "+id);return int(it-c.begin());
}
void factory(const juce::XmlElement& xml){
 check(xml.getStringAttribute("name")=="Init","Factory program name changed");
 check(xml.getChildElement(0)->getStringAttribute("patchId")=="roland.sc55.native-map.msb000.pc001","Fresh instance lost qualified SC55 Piano 1");
 const auto& piano=*xml.getChildElement(0);
 check(piano.getIntAttribute("rack.tone.model")==2
       &&piano.getIntAttribute("rack.drive.model")==1
       &&piano.getIntAttribute("rack.echo.model")==1
       &&piano.getIntAttribute("rack.warble.model")==1
       &&piano.getIntAttribute("rack.octaver.model")==1,"Fresh piano has no starter rack");
 check(piano.getIntAttribute("rack.starterDeferred")==int(qnd::starterDeferredFamilies),
       "Fresh piano prepared deferred effects");
 for(int family=0;family<4;++family)
  check(piano.getDoubleAttribute("fx"+juce::String(family),-1)==0,"Fresh piano has a nonzero Amount");
 check(piano.getDoubleAttribute("fx.tapeWarble",-1)==0&&piano.getDoubleAttribute("fx.octaver",-1)==0,
       "Fresh piano has a nonzero pitch effect Amount");
 for(int i=1;i<8;++i)check(xml.getChildElement(i)->getStringAttribute("patchId").isEmpty(),"Factory loaded extra layer");
 check(xml.getChildElement(8)->getIntAttribute("type")==qnd::Processor::canvasDelay,"Factory has no genuine Canvas Delay");
 check(std::abs(xml.getChildElement(8)->getDoubleAttribute("amount")-.18)<1e-6,"Factory delay return changed");
 for(int i=9;i<12;++i)check(xml.getChildElement(i)->getIntAttribute("type")==qnd::Processor::off,"Factory has extra master effects");
 check(xml.getDoubleAttribute("masterGain")==qnd::Processor::masterGainDefaultDb
       && xml.getDoubleAttribute("masterAmpDb")==qnd::Processor::masterAmpDefaultDb,
       "Factory trim pair does not preserve unity headroom");
}
struct Audio{std::vector<float> samples;double energy=0;};
constexpr int firstNoteOffFrame = 12007;
Audio play(juce::AudioProcessor& p,bool notes,int frames=40000,
           std::initializer_list<std::pair<int,int>> phrase={{60,100},{67,79}},int block=256){
 Audio out;out.samples.reserve(size_t(frames)*2);
 for(int pos=0;pos<frames;){const int n=std::min(block,frames-pos);juce::AudioBuffer<float> b(2,n);b.clear();juce::MidiBuffer midi;
  auto at=[&](int time,const juce::MidiMessage& message){if(time>=pos&&time<pos+n)midi.addEvent(message,time-pos);};
  if(notes){
   int i=0;
   for(const auto& [key,velocity]:phrase){
    at(17+i*1000,juce::MidiMessage::noteOn(1,key,juce::uint8(velocity)));
    at(firstNoteOffFrame+i*4996,juce::MidiMessage::noteOff(1,key));
    ++i;
   }
   at(5003,juce::MidiMessage::controllerEvent(1,20,80));
  }
  p.processBlock(b,midi);for(int i=0;i<n;++i)for(int c=0;c<2;++c){const float v=b.getSample(c,i);check(std::isfinite(v)&&std::abs(v)<.891251f,"Unsafe startup/state audio");out.energy+=double(v)*v;out.samples.push_back(v);}pos+=n;
 }return out;
}
constexpr int setupPrerollFrames = 4096;

void checkPresetPreroll(juce::AudioProcessor& processor, const juce::String& name)
{
    // A wet Octaver can emit numerical residue before the first Note On.
    constexpr float maximumIdlePeak = 1.0e-9f; // -180 dBFS
    const auto idle = play(processor, false, setupPrerollFrames);
    check(std::all_of(idle.samples.begin(), idle.samples.end(), [](float sample) {
        return std::abs(sample) <= maximumIdlePeak;
    }), "Preset auto-played: " + name.toStdString());
}

Audio render(juce::AudioProcessor& p,const juce::MemoryBlock& b,bool before,bool notes,
             std::initializer_list<std::pair<int,int>> phrase={{60,100},{67,79}}){
 p.releaseResources();if(before)p.setStateInformation(b.getData(),int(b.getSize()));
 p.setRateAndBufferSizeDetails(48000,256);p.prepareToPlay(48000,256);
 if(!before)p.setStateInformation(b.getData(),int(b.getSize()));
 return play(p,notes,40000,phrase);
}
void direct(){
 qnd::Processor p;auto initial=state(p);factory(*component(initial));
 p.prepareToPlay(48000,256);check(play(p,false,4096).energy<1e-12,"Fresh instance auto-played audio");
 p.prepareToPlay(44100,128);factory(*component(state(p)));
 const auto wet=render(p,initial,true,true);auto dryXml=component(initial);dryXml->getChildElement(8)->setAttribute("type",0);
 const auto dry=render(p,binary(*dryXml),true,true);check(wet.energy>1e-7&&dry.energy>1e-7,"Factory piano silent");
 double delta=0;for(size_t i=0;i<wet.samples.size();++i){const double d=wet.samples[i]-dry.samples[i];delta+=d*d;}
 check(delta>1e-7,"Factory Canvas Delay has no audible-path return");
 qnd::Processor restored;restored.newProgram();restored.setStateInformation(initial.getData(),int(initial.getSize()));
 check(component(initial)->isEquivalentTo(component(state(restored)).get(),false),"Factory state did not round-trip");
 auto blank=component(initial);for(int i=0;i<8;++i)blank->getChildElement(i)->setAttribute("patchId","");
 for(int i=8;i<12;++i)blank->getChildElement(i)->setAttribute("type",0);
 blank->setAttribute("masterGain",0);
 blank->removeAttribute("masterTrimVersion");
 blank->removeAttribute("masterAmpDb");
 blank->removeAttribute("midi.cc."+juce::String(qnd::Processor::midiTargetMasterAmp()));
 for(int schema=1;schema<=5;++schema){
  restored.setStateInformation(initial.getData(),int(initial.getSize()));
  check(restored.layer(0).patch>=0,"Cannot seed the old-state test with the factory piano");
  blank->setAttribute("schema",schema);auto b=binary(*blank);restored.setStateInformation(b.getData(),int(b.getSize()));
  for(int i=0;i<8;++i)check(restored.layer(i).patch==-1,"Old blank state received factory piano");
  for(int i=0;i<4;++i)check(restored.masterEffect(i)==0,"Old blank state received factory delay");
  check(restored.masterAmp()==0.f,"Old blank state received the new AMP default");
  const auto preserved=state(restored);restored.prepareToPlay(48000,128);
  check(component(preserved)->isEquivalentTo(component(state(restored)).get(),false),"Prepare reapplied defaults to restored blank state");
 }
 restored.newProgram();check(restored.layer(0).patch==-1&&restored.masterEffect(0)==0,"New must remain blank");
 restored.assignPatch(0,exact(restored,"roland.vsc32.sc55.msb000.pc001"));restored.setMasterAmount(0,.27f);
 auto custom=component(state(restored));custom->setAttribute("midi.cc."+juce::String(qnd::Processor::midiTargetLayerPan(0)),20);
 custom->getChildElement(8)->setAttribute("type",qnd::Processor::psxRoom);
 const auto user=juce::File::getCurrentWorkingDirectory().getChildFile("factory-user-default.qndprogram");check(user.replaceWithText(custom->toString()),"Cannot write private user-default fixture");
 qnd::Processor userDefault;check(userDefault.loadProgram(user),"User default did not load");
 check(component(state(userDefault))->isEquivalentTo(custom.get(),false),"Factory overwrote user patch/effects/MIDI settings");
 const auto stable=state(userDefault);custom->setAttribute("schema",99);const auto invalid=binary(*custom);userDefault.setStateInformation(invalid.getData(),int(invalid.getSize()));
 check(component(stable)->isEquivalentTo(component(state(userDefault)).get(),false),"Malformed restore changed current state");
 std::cout<<"PASS constructor-only SC55 Piano 1 / Canvas Delay18%, silence, wet return, factory roundtrip, schemas1-5 blank, New blank, user defaults and atomic rejection\n";
}
void portableMedia(const juce::File& media)
{
    qnd::Processor processor;
    check(processor.activeMediaFolder() == juce::File{}, "Portable build selected media before setup");
    check(std::none_of(processor.patches().begin(), processor.patches().end(),
                       [](const auto& patch) { return patch.available; }),
          "Portable build admitted media before setup");
    processor.prepareToPlay(48000, 256);
    check(play(processor, true).energy == 0.0, "Portable build emitted audio before setup");

    check(processor.loadMediaFolder(media), "Explicit media selection failed");
    check(processor.activeMediaFolder() == media, "Explicit media selection did not become active");
    const auto& patches = processor.patches();
    const auto patch = std::find_if(patches.begin(), patches.end(), [](const auto& item) {
        return item.available;
    });
    check(patch != patches.end(), "Explicit media provided no playable sound");
    check(processor.assignPatch(0, int(std::distance(patches.begin(), patch))), "Cannot assign mounted sound");
    processor.prepareToPlay(48000, 256);
    check(play(processor, true).energy > 1e-7, "Explicitly mounted sound was silent");
    std::cout << "PASS portable startup is silent until explicit media selection\n";
}

Audio auditionFactory(juce::AudioProcessor& processor, const qnd::Patch& lead, const juce::String& name)
{
    if (lead.object == qnd::PatchObject::drumKit) {
        const auto program = component(state(processor));
        const auto transpose = program->getChildElement(0)->getIntAttribute("transpose");
        const auto inputKey = [transpose](int kitKey) { return std::clamp(kitKey - transpose, 0, 127); };
        return play(processor, true, 40000,
                    {{inputKey(36),127},{inputKey(38),111},{inputKey(42),98},{inputKey(46),85}});
    }
    if (lead.id.starts_with("yamaha.mu10."))
        return play(processor, true, 40000, {{60,110}});
    if (name.endsWith(" Bass"))
        return play(processor, true, 40000, {{36,127},{48,100}});
    return play(processor, true, 40000, {{48,127},{55,110},{60,105},{64,90}});
}

void factoryBank(const juce::File& media)
{
    using qnd::presets::Bank;
    qnd::Processor processor;
    if (media != juce::File{})
        check(processor.loadMediaFolder(media), "Cannot mount the private Factory media fixture");
    const auto& patches = processor.patches();
    const auto bank = qnd::presets::embeddedPrograms(Bank::factory, patches);
    const auto expectedNames = qnd::test::designerRoster();
    check(bank.size() == expectedNames.size()
          && std::equal(bank.begin(), bank.end(), expectedNames.begin(),
                        [](const auto& preset, const char* name) { return preset.name == name; }),
          "The complete library must expose the curated Designer roster");
    check(qnd::presets::embeddedPrograms(Bank::roadside, patches).size() == 10,
          "Factory additions changed the separate Roadside bank");

    juce::StringArray names, ids;
    for (const auto& preset : bank) {
        const auto& recipe = *preset.program;
        const auto name = preset.name.toStdString();
        check(!names.contains(preset.name) && !ids.contains(preset.id),
              "Duplicate Factory name or resource: " + name);
        names.add(preset.name);
        ids.add(preset.id);
        check(recipe.getStringAttribute("mediaFolder").isEmpty(),
              "Factory program contains a local media selection: " + name);

        const auto saved = binary(recipe);
        const auto generation = processor.programGeneration();
        processor.releaseResources();
        processor.setStateInformation(saved.getData(), int(saved.getSize()));
        check(processor.programGeneration() != generation && processor.programName() == preset.name,
              "Factory program did not restore: " + name);
        const auto actual = component(state(processor));
        const bool legacy = recipe.getIntAttribute("schema") == 1;
        check(actual->getNumChildElements() == 12 && recipe.getNumChildElements() == 12,
              "Factory program has an unexpected slot count: " + name);
        check(processor.masterAmp() == float(recipe.getDoubleAttribute("masterAmpDb"))
              && processor.masterGain() == float(recipe.getDoubleAttribute("masterGain") + (legacy ? 3 : 0)),
              "Factory master trim changed during restore: " + name);
        for (int i = 0; i < qnd::Processor::layerCount; ++i) {
            const auto* expected = recipe.getChildElement(i);
            const auto* restored = actual->getChildElement(i);
            const auto layer = processor.layer(i);
            const double gain = expected->getDoubleAttribute("gain");
            check(restored->getStringAttribute("patchId") == expected->getStringAttribute("patchId"),
                  "Factory program changed an exact patch ID: " + name);
            check(std::abs(layer.gain - (legacy && gain > -60 ? std::min(6.0, gain + 9.0) : gain)) < 1e-5
                  && std::abs(layer.pan - expected->getDoubleAttribute("pan")) < 1e-5
                  && layer.transpose == expected->getIntAttribute("transpose"),
                  "Factory layer settings changed during restore: " + name);
        }
        for (int i = 0; i < qnd::Processor::effectCount; ++i) {
            const auto* expected = recipe.getChildElement(qnd::Processor::layerCount + i);
            check(processor.masterEffect(i) == expected->getIntAttribute("type")
                  && std::abs(processor.masterAmount(i) - expected->getDoubleAttribute("amount")) < 1e-5,
                  "Factory effect changed during restore: " + name);
        }

        check(processor.layer(0).patch >= 0, "Factory program has no lead layer: " + name);
        const auto& lead = patches.at(size_t(processor.layer(0).patch));
        processor.prepareToPlay(48000, 256);
        checkPresetPreroll(processor, name);
        const auto audition = auditionFactory(processor, lead, preset.name);
        check(audition.energy > 1e-6, "Factory program was silent: " + name);
        const auto peak = std::max_element(audition.samples.begin(), audition.samples.end(),
            [](float a, float b) { return std::abs(a) < std::abs(b); });
        std::cout << "FACTORY " << name << " peak=" << std::abs(*peak)
                  << " energy=" << audition.energy << '\n';
    }

    const auto directory = juce::File::getCurrentWorkingDirectory()
        .getNonexistentChildFile("factory-bank-save", {}, false);
    check(directory.createDirectory().wasOk(), "Cannot create the isolated User preset directory");
    auto scan = [&](const auto& catalog) { return qnd::presets::userPrograms(catalog, {}, directory); };
    check(scan(patches).empty(), "User preset scan was not isolated");
    const auto file = directory.getChildFile("save-refresh.qndprogram");
    processor.setProgramName("Factory Save Check");
    check(processor.saveProgram(file), "User preset save failed");
    const auto initial = scan(patches);
    check(initial.size() == 1 && initial[0].id == file.getFullPathName()
          && initial[0].name == "Factory Save Check", "Saved User preset did not appear after refresh");
    processor.setProgramName("Factory Refresh Check");
    check(processor.saveProgram(file), "User preset update failed");
    const auto written = state(processor);
    processor.newProgram();
    const auto refreshed = scan(patches);
    check(refreshed.size() == 1 && refreshed[0].name == "Factory Refresh Check"
          && processor.loadProgram(file) && state(processor) == written, "User preset refresh or restore failed");

    auto missing = patches;
    missing.at(size_t(processor.layer(0).patch)).available = false;
    check(scan(missing).empty() && file.existsAsFile() && scan(patches).size() == 1,
          "Missing media did not filter and recover the saved program");
    check(qnd::presets::embeddedPrograms(Bank::factory, missing).size() < bank.size()
          && qnd::presets::embeddedPrograms(Bank::factory, patches).size() == bank.size(),
          "Factory program admission ignored exact missing media");
    const auto root = qnd::presets::userProgramFolder(directory);
    const auto pads = root.getChildFile("Pads"), warm = pads.getChildFile("Warm");
    check(qnd::presets::createUserProgramFolder(root, "Pads", directory).wasOk()
          && qnd::presets::createUserProgramFolder(pads, "Warm", directory).wasOk()
          && qnd::presets::userProgramFolders(directory) == std::vector<juce::File>{root, pads, warm},
          "Empty nested User folders were not indexed");
    check(qnd::presets::createUserProgramFolder(root, "Pads", directory).failed()
          && qnd::presets::createUserProgramFolder(root, "..", directory).failed()
          && qnd::presets::createUserProgramFolder(root, "NUL.txt", directory).failed()
          && qnd::presets::createUserProgramFolder(directory, "Outside", directory).failed(),
          "Invalid or out-of-library folder creation succeeded");
    const auto originalBytes = qnd::presets::readProgram(file);
    const auto copy = warm.getChildFile(file.getFileName());
    check(qnd::presets::copyUserProgramToFolder(file, warm, directory).wasOk()
          && qnd::presets::readProgram(copy) == originalBytes
          && qnd::presets::readProgram(file) == originalBytes && scan(patches).size() == 2,
          "Managed folder copy changed the source or was not indexed");
    check(qnd::presets::copyUserProgramToFolder(file, warm, directory).failed()
          && qnd::presets::readProgram(copy) == originalBytes
          && qnd::presets::copyUserProgramToFolder(file, directory, directory).failed(),
          "Copy overwrote an existing filename or wrote outside the User library");
    std::cout << "PASS Factory and Roadside banks, User save and recall, missing-media filtering, and nested User folders\n";
}
std::unique_ptr<juce::AudioPluginInstance> plugin(const juce::File& path,const char* version){
 juce::VST3PluginFormat format;juce::OwnedArray<juce::PluginDescription> descriptions;format.findAllTypesForFile(descriptions,path.getFullPathName());
 check(descriptions.size()==1&&descriptions[0]->version==version,"Wrong actual VST3 version");juce::String error;
 auto p=format.createInstanceFromDescription(*descriptions[0],48000,256,error);check(p!=nullptr,error.toStdString());return p;
}
#if JUCE_WINDOWS
void presetNavigationVst3(const juce::File& bundle, const juce::File& media)
{
    using qnd::presets::Bank;
    using qnd::presets::MidiAction;
    const auto version = std::string(JucePlugin_VersionString);
    qnd::Processor reference;
    check(reference.loadMediaFolder(media), "Preset navigation host fixture media is unavailable");
    const auto factoryPrograms = qnd::presets::embeddedPrograms(Bank::factory, reference.patches());
    check(factoryPrograms.size() >= 2, "Preset navigation host fixture is unavailable");
    const auto& firstName = factoryPrograms.front().name;
    auto program = *factoryPrograms.front().program;
    program.setAttribute("mediaFolder",media.getFullPathName());
    program.setAttribute("presetNavigationVersion",1);
    program.setAttribute("presetNavigationBank",int(Bank::factory));
    program.setAttribute("presetNavigationId",factoryPrograms.front().id);
    const auto ccNumber = [](MidiAction action) { return 80 + int(action); };
    for (const auto action : {MidiAction::previous, MidiAction::next, MidiAction::browsePreset, MidiAction::loadPreset})
        program.setAttribute("presetMidi." + juce::String(int(action)), ccNumber(action));
    auto instance = plugin(bundle, version.c_str());
    instance->prepareToPlay(48000, 256);
    const auto fixture = wrapped(program);
    instance->setStateInformation(fixture.getData(), int(fixture.getSize()));

    const auto send = [&](MidiAction action, int value) {
        juce::AudioBuffer<float> output(2, 64);
        output.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, ccNumber(action), value), 0);
        instance->processBlock(output, midi);
    };
    const auto hasPreset = [&](const juce::String& expected) {
        return component(state(*instance))->getStringAttribute("name") == expected;
    };
    const auto pump = [](int milliseconds) {
        const auto until = GetTickCount64() + ULONGLONG(milliseconds);
        do {
            MSG message {};
            while (GetTickCount64() < until && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            juce::Thread::sleep(1);
        } while (GetTickCount64() < until);
    };
    const auto awaitPreset = [&](const juce::String& expected) {
        for (int i = 0; i < 10 && !hasPreset(expected); ++i) pump(100);
        check(hasPreset(expected), "Actual VST3 did not load " + expected.toStdString()
              + ", current: " + component(state(*instance))->getStringAttribute("name").toStdString());
    };
    check(hasPreset(firstName), "Actual VST3 did not restore preset navigation state");
    send(MidiAction::previous,127);
    check(hasPreset(firstName), "Actual VST3 loaded a preset during the audio callback");
    awaitPreset(factoryPrograms.back().name);
    send(MidiAction::previous,127);
    pump(130);
    check(hasPreset(factoryPrograms.back().name), "A held CC retriggered preset selection in the VST3");
    send(MidiAction::previous,0);
    send(MidiAction::browsePreset,1);
    pump(130);
    check(hasPreset(factoryPrograms.back().name), "A browse turn changed the actual VST3 program");
    send(MidiAction::loadPreset,127);
    awaitPreset(firstName);
    const auto saved = state(*instance);
    instance->releaseResources();
    instance = plugin(bundle, version.c_str());
    instance->setStateInformation(saved.getData(), int(saved.getSize()));
    instance->prepareToPlay(48000, 256);
    send(MidiAction::next, 127);
    awaitPreset(factoryPrograms[1].name);
    check(play(*instance,true,12000).energy > 1.e-7, "Selected VST3 preset produced no audio");
    std::cout << "PASS actual VST3 preset MIDI, deferred in-callback dispatch, cold recall, and audible selected program\n";

    using qnd::midi::ControllerProfile;
    reference.newProgram();
    const int piano = exact(reference, "microsoft.gm98.msb000.pc001");
    check(reference.assignPatch(0,piano) && reference.assignPatch(1,piano), "MiniLab host fixture could not load");
    reference.setLayerGain(0,-27.f);
    reference.setLayerGain(1,-18.f);
    const auto controlFixture = [&](ControllerProfile profile) {
        reference.setMidiControllerProfile(profile, true);
        return wrapped(*component(state(reference)));
    };
    const auto sendVolume = [&](int cc, int value) {
        juce::AudioBuffer<float> output(2,64);
        output.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1,cc,value),0);
        instance->processBlock(output,midi);
    };
    const auto gain = [&](int layer) {
        return component(state(*instance))->getChildElement(layer)->getDoubleAttribute("gain");
    };
    for (const auto [profile, cc] : {std::pair{ControllerProfile::miniLabMkII,17},
                                     std::pair{ControllerProfile::miniLab3,82}}) {
        const auto fixture = controlFixture(profile);
        instance->setStateInformation(fixture.getData(),int(fixture.getSize()));
        sendVolume(cc,10);
        check(std::abs(gain(0) + 27.) < .001, "Actual VST3 stock Volume moved before pickup");
        sendVolume(cc,110);
        check(std::abs(gain(0) - (-60. + 66. * 110. / 127.)) < .001 && std::abs(gain(1) + 18.) < .001,
              "Actual VST3 stock Volume did not pick up on the selected layer only");
        const auto savedProfile = state(*instance);
        instance->releaseResources();
        instance = plugin(bundle, version.c_str());
        instance->prepareToPlay(48000,256);
        instance->setStateInformation(savedProfile.getData(),int(savedProfile.getSize()));
        sendVolume(cc,120);
        check(std::abs(gain(0) - (-60. + 66. * 110. / 127.)) < .001, "Actual VST3 profile retained the old pickup latch");
        sendVolume(cc,85);
        check(std::abs(gain(0) - (-60. + 66. * 85. / 127.)) < .001,
              "Actual VST3 did not recall the stock controller profile");
    }
    std::cout << "PASS actual VST3 MiniLab MkII and MiniLab 3 editing maps, pickup and host recall\n";
}
#endif
void portableVst3(const juce::File& bundle, const juce::File& media)
{
    const auto version = std::string(JucePlugin_VersionString);
    auto instance = plugin(bundle, version.c_str());
    juce::PluginDescription description;
    instance->fillInPluginDescription(description);
    check(description.name == QND_HOST_PLUGIN_NAME && description.manufacturerName == "Gehenna Audio"
              && description.isInstrument && instance->getTotalNumInputChannels() == 0
              && instance->getTotalNumOutputChannels() == 2 && instance->acceptsMidi(),
          "Wrong portable VST3 host identity");
    check(component(state(*instance))->getStringAttribute("mediaFolder").isEmpty(),
          "Portable VST3 selected media before setup");
    instance->prepareToPlay(48000, 256);
    check(play(*instance, true, 4096).energy == 0.0, "Portable VST3 emitted audio before setup");

    qnd::Processor reference;
    check(media.isDirectory() && reference.loadMediaFolder(media), "Cannot mount the private media fixture");
    using qnd::presets::Bank;
    const auto factoryPrograms = qnd::presets::embeddedPrograms(Bank::factory, reference.patches());
    const auto roadsidePrograms = qnd::presets::embeddedPrograms(Bank::roadside, reference.patches());
    check(factoryPrograms.size() == qnd::test::designerRoster().size() && roadsidePrograms.size() == 10,
          "The explicit media fixture did not resolve both embedded program banks");

    juce::MemoryBlock gorkyOboe;
    for (const auto& preset : factoryPrograms) {
        const auto name = preset.name.toStdString();
        const auto recipe = binary(*preset.program);
        reference.setStateInformation(recipe.getData(), int(recipe.getSize()));
        check(reference.programName() == preset.name && reference.layer(0).patch >= 0,
              "Cannot restore the reference recipe: " + name);
        const auto program = component(state(reference));
        const auto& lead = reference.patches().at(size_t(reference.layer(0).patch));

        instance->releaseResources();
        // Use the original recipe to exercise any required migration in the loaded plugin.
        juce::XmlElement input(*preset.program);
        input.setAttribute("mediaFolder", program->getStringAttribute("mediaFolder"));
        const auto originalHostState = wrapped(input);
        instance->setStateInformation(originalHostState.getData(), int(originalHostState.getSize()));
        check(component(state(*instance))->isEquivalentTo(program.get(), false),
              "Actual VST3 changed the exact preset state or trims: " + name);
        instance->prepareToPlay(48000, 256);
        checkPresetPreroll(*instance, name);
        const auto audio = auditionFactory(*instance, lead, preset.name);
        check(audio.energy > 1e-6, "Factory preset silent in actual VST3: " + name);
        std::cout << "PORTABLE VST3 " << name << " energy=" << audio.energy << '\n';
        if (preset.name == "Gorky Oboe")
            gorkyOboe = state(*instance);
    }

    check(!gorkyOboe.isEmpty(), "Designer bank lost the Gorky Oboe reopen fixture");
    instance->releaseResources();
    instance.reset();
    auto reopened = plugin(bundle, version.c_str());
    check(component(state(*reopened))->getStringAttribute("mediaFolder").isEmpty(),
          "Fresh VST3 inherited a media selection");
    reopened->setStateInformation(gorkyOboe.getData(), int(gorkyOboe.getSize()));
    check(component(state(*reopened))->isEquivalentTo(component(gorkyOboe).get(), false),
          "Cold reopen changed Gorky Oboe's state or media");
    reopened->prepareToPlay(48000, 256);
    check(play(*reopened, true, 40000, {{60,110}}).energy > 1e-6, "Cold-reopened Gorky Oboe was silent");
    reopened->releaseResources();
    std::cout << "PASS actual portable VST3, " << factoryPrograms.size()
              << " Designer programs at saved trims, 10 Roadside identities, and cold state reopen\n";
}

void staticRelinkVst3(const juce::File& baseline, const juce::File& candidate, const juce::File& media)
{
    check(baseline != candidate, "Static relink parity needs separate VST3 bundles");
    const auto version = std::string(JucePlugin_VersionString);
    qnd::Processor source;
    check(source.generatedMediaMode() && source.activeMediaFolder() == media,
          "Register the verified full library in an isolated profile before testing the relink");

    struct Fixture { const char* patchId; int note; };
    const Fixture fixtures[] {
        {"roland.sc55.native-map.msb000.pc001", 60},
        {"roland.mt32.old-v107.pc065", 48},
    };
    for (const auto& fixture : fixtures) {
        source.newProgram();
        check(source.assignPatch(0, exact(source, fixture.patchId)), "Cannot seed static relink program");
        source.setProgramName("Static archive relink check");
        source.setLayerGain(0, -9.f);
        source.setLayerPan(0, -.25f);
        const auto expected = component(state(source));
        const auto input = wrapped(*expected);

        for (const bool beforePrepare : {true, false}) {
            const auto scenario = std::string(fixture.patchId) + (beforePrepare ? " before prepare" : " after prepare");
            auto reference = plugin(baseline, version.c_str());
            auto replacement = plugin(candidate, version.c_str());
            const auto oldAudio = render(*reference, input, beforePrepare, true, {{fixture.note, 100}});
            const auto saved = state(*reference);
            check(component(saved)->isEquivalentTo(expected.get(), false),
                  "Reference VST3 changed the exact saved program: " + scenario);
            const auto newAudio = render(*replacement, saved, beforePrepare, true, {{fixture.note, 100}});
            check(component(state(*replacement))->isEquivalentTo(expected.get(), false),
                  "Relinked VST3 changed the exact saved program: " + scenario);
            check(newAudio.samples.size() == oldAudio.samples.size() && oldAudio.samples.size() == 80000,
                  "Static relink produced incomplete stereo PCM: " + scenario);

            double noteEnergy = 0, releaseEnergy = 0;
            for (size_t sample = 0; sample < oldAudio.samples.size(); ++sample) {
                const auto value = oldAudio.samples[sample];
                if (std::bit_cast<uint32_t>(value) != std::bit_cast<uint32_t>(newAudio.samples[sample]))
                    throw std::runtime_error("Static relink changed PCM at channel sample " + std::to_string(sample)
                                             + ": " + scenario);
                auto& energy = sample / 2 < firstNoteOffFrame ? noteEnergy : releaseEnergy;
                energy += double(value) * value;
            }
            check(noteEnergy > 1.e-8 && releaseEnergy > 1.e-10, "Static relink fixture lost note or release audio: " + scenario);
            reference->releaseResources();
            replacement->releaseResources();
            std::cout << "PASS static relink " << version << ' ' << scenario
                      << "; " << oldAudio.samples.size() << " bit-identical channel samples"
                      << "; note energy " << noteEnergy << "; release energy " << releaseEnergy << '\n';
        }
    }
}

std::unique_ptr<juce::XmlElement> combinedProgram(qnd::Processor& reference)
{
    reference.newProgram();
    reference.setProgramName("Combined library check");
    check(reference.assignPatch(0, exact(reference, "microsoft.gm98.msb000.pc001"))
              && reference.assignPatch(1, exact(reference, "roland.sc55.native-map.msb000.pc040")),
          "Cannot assign the mixed GM98 and SC-55 program");
    reference.setLayerPan(0, -.4f);
    reference.setLayerPan(1, .4f);
    reference.setPatchControl(1, 0, .2f);
    reference.setMasterEffect(0, qnd::Processor::canvasDelay);
    reference.setMasterAmount(0, .18f);
    return component(state(reference));
}

void setupOboeHostChecks(const juce::File& bundle, const std::string& version,
                         const juce::MemoryBlock& saved, const Audio& original)
{
    constexpr auto oboeId = "yamaha.mu10.experimental.msb000.pc068";
    auto expected = component(saved);
    check(expected->getStringAttribute("name") == "Steam Reed",
          "Saved Oboe fixture has the wrong program name");
    check(expected->getChildElement(0)->getStringAttribute("patchId") == oboeId,
          "Saved Steam Reed fixture has the wrong exact patch");
    check(!expected->hasAttribute("mediaFolder"), "Saved Steam Reed contains a media path");
    auto reopened = plugin(bundle, version.c_str());
    reopened->releaseResources();
    reopened->setStateInformation(saved.getData(), int(saved.getSize()));
    reopened->setRateAndBufferSizeDetails(48000, 256);
    reopened->prepareToPlay(48000, 256);
    // The original preset audition runs this same silence check before Note On.
    // The software-reference envelope clock advances during these frames.
    check(play(*reopened, false, setupPrerollFrames).energy == 0.0,
          "Cold extracted Steam Reed auto-played audio");
    const auto recalled = play(*reopened, true, 40000, {{60,110}});
    check(component(state(*reopened))->isEquivalentTo(expected.get(), false),
          "Cold extracted VST3 changed Steam Reed's program state");
    check(recalled.energy > 1e-6, "Cold extracted Steam Reed was silent");
    check(recalled.samples.size() == original.samples.size(),
          "Cold extracted Steam Reed changed the render length");
    const auto [priorSample, recalledSample] = std::mismatch(original.samples.begin(), original.samples.end(),
        recalled.samples.begin(), [](float a, float b) {
            return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
        });
    if (priorSample != original.samples.end()) {
        const auto sampleIndex = priorSample - original.samples.begin();
        std::cerr << "Cold Steam Reed audio mismatch at frame " << sampleIndex / 2
                  << " channel " << sampleIndex % 2
                  << ", expected bits 0x" << std::hex << std::bit_cast<uint32_t>(*priorSample)
                  << ", recalled bits 0x" << std::bit_cast<uint32_t>(*recalledSample) << std::dec
                  << ", original energy " << original.energy << ", recalled energy " << recalled.energy << '\n';
        check(false, "Cold extracted Steam Reed changed audio with the same render timeline");
    }

    // Use the same patch, level and voice law with the preset's delay disabled.
    // The loop period measures pitch even when the residual changes the timbre.
    for (int slot = 8; slot < 12; ++slot)
        expected->getChildElement(slot)->setAttribute("type", qnd::Processor::off);
    const auto dry = wrapped(*expected);
    constexpr int controlAt = 8192;
    constexpr int frames = 32768;
    const auto held = [&](const juce::MidiMessage& control) {
        reopened->releaseResources();
        reopened->setStateInformation(dry.getData(), int(dry.getSize()));
        reopened->setRateAndBufferSizeDetails(44100.0, 256);
        reopened->prepareToPlay(44100.0, 256);
        std::vector<float> left;
        left.reserve(frames);
        for (int pos = 0; pos < frames; pos += 256) {
            juce::AudioBuffer<float> buffer(2, 256);
            juce::MidiBuffer midi;
            buffer.clear();
            if (pos == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 68, juce::uint8(100)), 0);
            if (pos == controlAt) midi.addEvent(control, 0);
            reopened->processBlock(buffer, midi);
            const auto* samples = buffer.getReadPointer(0);
            check(std::all_of(samples, samples + 256, [](float value) {
                return std::isfinite(value) && std::abs(value) < .891251f;
            }), "Unsafe generated Oboe control output in actual VST3");
            left.insert(left.end(), samples, samples + 256);
        }
        return left;
    };
    constexpr double centrePeriod = 56.0 * 32768.0 / 0x4390;
    std::array<int, 5> periods{};
    size_t positionIndex = 0;
    for (const int position : {0, 4096, 8192, 12288, 16383}) {
        const auto audio = held(juce::MidiMessage::pitchWheel(1, position));
        const double predicted = centrePeriod / std::exp2((position - 8192.0) / (4096.0 * 12.0));
        const auto nearest = int(std::lround(predicted));
        double best = -1.0;
        int period = 0;
        for (int lag = nearest - 3; lag <= nearest + 3; ++lag) {
            double cross = 0.0, earlier = 0.0, later = 0.0;
            for (int frame = 12288; frame < 20480; ++frame) {
                const double a = audio[size_t(frame)];
                const double b = audio[size_t(frame + lag)];
                cross += a * b;
                earlier += a * a;
                later += b * b;
            }
            const auto similarity = earlier > 0.0 && later > 0.0
                ? cross / std::sqrt(earlier * later) : 0.0;
            if (similarity > best) {
                best = similarity;
                period = lag;
            }
        }
        if (best <= .8 || std::abs(period - predicted) >= 2.0
            || (positionIndex > 0 && period >= periods[positionIndex - 1])) {
            std::cerr << "Wheel " << position << ", predicted period " << predicted
                      << ", measured period " << period << ", correlation " << best << '\n';
            check(false, "Actual generated Oboe pitch did not follow the held-note wheel");
        }
        periods[positionIndex++] = period;
    }

    const auto normal = held(juce::MidiMessage::controllerEvent(1, 1, 0));
    const auto modulated = held(juce::MidiMessage::controllerEvent(1, 1, 127));
    check(std::equal(normal.begin(), normal.begin() + controlAt, modulated.begin()),
          "Actual generated Oboe changed output before held-note CC1");
    double modulationEnergy = 0.0;
    for (size_t frame = controlAt + 512; frame < normal.size(); ++frame) {
        const double delta = double(normal[frame]) - double(modulated[frame]);
        modulationEnergy += delta * delta;
    }
    check(modulationEnergy > 1e-6, "Actual generated Oboe lost its held-note CC1 response");
    reopened->releaseResources();
    std::cout << "PASS exact Steam Reed cold VST3 recall, held-note wheel periods";
    for (const auto period : periods) std::cout << ' ' << period;
    std::cout << " and CC1 difference energy " << modulationEnergy << '\n';
}

constexpr std::array<std::string_view, 5> laTonesPatchIds {
    "roland.mt32.old-v107.drums.factory",
    "roland.mt32.old-v107.pc001",
    "roland.mt32.old-v107.pc049",
    "roland.mt32.old-v107.pc052",
    "roland.mt32.old-v107.pc065"
};

Audio renderSetupPreset(const juce::File& bundle, const std::string& version,
                            const juce::MemoryBlock& saved, const qnd::Patch& lead,
                            const juce::String& name, bool activateFirst = false)
{
    auto instance = plugin(bundle, version.c_str());
    if (activateFirst)
        instance->prepareToPlay(48000, 256);
    instance->releaseResources();
    instance->setStateInformation(saved.getData(), int(saved.getSize()));
    instance->setRateAndBufferSizeDetails(48000, 256);
    instance->prepareToPlay(48000, 256);
    checkPresetPreroll(*instance, name);
    auto audio = auditionFactory(*instance, lead, name);
    instance->releaseResources();
    return audio;
}

bool identicalPcm(const Audio& first, const Audio& second)
{
    return std::ranges::equal(first.samples, second.samples, [](float a, float b) {
        return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
    });
}

void setupLaTonesHostChecks(const juce::File& bundle, const std::string& version,
                            qnd::Processor& reference, const juce::MemoryBlock& saved,
                            const Audio& original)
{
    check(!saved.isEmpty(), "Generated Factory bank did not offer Nightline Bass");
    const auto expected = component(saved);
    check(expected->getStringAttribute("name") == "Nightline Bass"
          && expected->getChildElement(0)->getStringAttribute("patchId") == "roland.mt32.old-v107.pc065"
          && !expected->hasAttribute("mediaFolder"),
          "Saved Nightline Bass lost its exact LA Tones patch or retained a media path");

    auto reopened = plugin(bundle, version.c_str());
    reopened->releaseResources();
    reopened->setStateInformation(saved.getData(), int(saved.getSize()));
    reopened->setRateAndBufferSizeDetails(48000, 256);
    reopened->prepareToPlay(48000, 256);
    check(play(*reopened, false, setupPrerollFrames).energy == 0.0, "Cold Nightline Bass auto-played");
    const auto& lead = reference.patches().at(size_t(exact(reference, "roland.mt32.old-v107.pc065")));
    const auto recalled = auditionFactory(*reopened, lead, "Nightline Bass");
    check(recalled.energy > 1e-6, "Cold Nightline Bass was silent in the actual VST3");
    check(component(state(*reopened))->isEquivalentTo(expected.get(), false),
          "Cold VST3 changed Nightline Bass's saved program state");
    check(identicalPcm(recalled, original),
          "Cold Nightline Bass changed PCM on the same render timeline");

    // Exercise every admitted address in isolation through the loaded VST3.
    size_t verified = 0;
    for (size_t index = 0; index < reference.patches().size(); ++index) {
        const auto& candidate = reference.patches()[index];
        if (!candidate.available || !candidate.id.starts_with("roland.mt32.old-v107."))
            continue;
        reference.newProgram();
        check(reference.assignPatch(0, int(index)), "Cannot assign the exact LA Tones patch: " + candidate.id);
        const auto program = component(state(reference));
        reopened->releaseResources();
        const auto input = wrapped(*program);
        reopened->setStateInformation(input.getData(), int(input.getSize()));
        reopened->setRateAndBufferSizeDetails(48000, 256);
        reopened->prepareToPlay(48000, 256);
        const auto audio = auditionFactory(*reopened, candidate, {});
        check(audio.energy > 1e-6 && component(state(*reopened))->isEquivalentTo(program.get(), false),
              "Actual VST3 did not play or preserve the isolated LA Tones patch: " + candidate.id);
        ++verified;
    }

    // Boost an otherwise dry stack of the same exact kit. The shared play
    // check enforces finite output with the existing delivered-sample ceiling.
    reference.newProgram();
    const auto kit = exact(reference, "roland.mt32.old-v107.drums.factory");
    for (int layer = 0; layer < qnd::Processor::layerCount; ++layer) {
        check(reference.assignPatch(layer, kit), "Cannot stack the LA Tones kit for output protection");
        reference.setLayerGain(layer, 6.f);
    }
    reference.setMasterAmp(qnd::Processor::masterAmpMaximumDb);
    reference.setMasterGain(qnd::Processor::masterGainMaximumDb);
    reference.setOutputLimiterThresholdDb(-2.f);
    reference.setOutputLimiterEnabled(true);
    const auto stress = component(state(reference));
    const auto input = wrapped(*stress);
    reopened->releaseResources();
    reopened->setStateInformation(input.getData(), int(input.getSize()));
    reopened->setRateAndBufferSizeDetails(48000, 256);
    reopened->prepareToPlay(48000, 256);
    check(play(*reopened, false, setupPrerollFrames).energy == 0.0, "LA Tones limiter fixture auto-played");
    const auto audio = play(*reopened, true, 40000, {{36,127},{38,127},{42,127},{46,127}});
    float samplePeak = 0.f;
    for (const auto sample : audio.samples) samplePeak = std::max(samplePeak, std::abs(sample));
    check(samplePeak > .25f && component(state(*reopened))->isEquivalentTo(stress.get(), false),
          "Boosted LA Tones output did not exercise the protection path at the saved settings");
    reopened->releaseResources();
    std::cout << "PASS actual VST3 all " << verified << " isolated LA Tones patches, bit-identical cold Nightline Bass"
              << " and boosted kit protection, sample peak " << samplePeak << '\n';
}

constexpr std::array<std::string_view, 6> canvasPatchIds {
    "roland.sc88.sc88-map.msb000.pc090", "roland.sc88.sc88-map.msb000.pc118",
    "roland.scva.sc88pro-map.msb000.pc034", "roland.scva.sc88pro-map.msb000.pc046",
    "roland.scva.sc8820-map.msb000.pc001", "roland.scva.sc8820-map.msb001.pc097"
};

void setupCanvasHostChecks(const juce::File& bundle, const std::string& version,
                           qnd::Processor& reference, const juce::MemoryBlock& recall,
                           const Audio& first)
{
    auto instance = plugin(bundle, version.c_str());
    check(!recall.isEmpty(), "Generated Factory bank did not offer Rain Assembly");
    instance->releaseResources();
    instance->setStateInformation(recall.getData(), int(recall.getSize()));
    instance->setRateAndBufferSizeDetails(48000, 256);
    instance->prepareToPlay(48000, 256);
    check(play(*instance, false, setupPrerollFrames).energy == 0.0, "Cold Rain Assembly auto-played");
    const auto expected = component(recall);
    const auto leadId = expected->getChildElement(0)->getStringAttribute("patchId").toStdString();
    const auto& lead = reference.patches().at(size_t(exact(reference, leadId)));
    const auto again = auditionFactory(*instance, lead, "Rain Assembly");
    const auto cold = renderSetupPreset(bundle, version, recall, lead, "Rain Assembly");
    check(identicalPcm(again, cold) && identicalPcm(first, cold)
          && component(state(*instance))->isEquivalentTo(expected.get(), false),
          "Cold VST3 reopen or predecessor changed Rain Assembly");
    for (const auto id : canvasPatchIds) {
        reference.newProgram();
        check(reference.assignPatch(0, exact(reference, std::string(id))), "Generated Canvas patch is missing");
        const auto source = component(state(reference));
        const auto signal = render(*instance, wrapped(*source), true, true, {{48,100},{60,111},{72,107}});
        check(signal.energy > 1e-6 && component(state(*instance))->isEquivalentTo(source.get(), false),
              "Generated Canvas patch failed exact VST3 recall: " + std::string(id));
    }
    instance->releaseResources();
    std::cout << "PASS six Studio Bank and 88 Series patches and bit-exact cold Rain Assembly recall\n";
}

constexpr std::array<std::string_view, 6> virtualPatchIds {
    "roland.vsc32.sc55.msb000.pc049", "roland.vsc32.sc55.msb000.pc053",
    "roland.vsc32.sc88.msb000.pc046", "roland.vsc32.sc88pro.msb000.pc005",
    "roland.vsc32.sc88pro.msb000.pc089", "roland.vsc32.sc88pro.msb000.pc090"
};

void setupVirtualHostChecks(const juce::File& bundle, const std::string& version,
                            qnd::Processor& reference, const juce::MemoryBlock& saved,
                            const Audio& original)
{
    check(!saved.isEmpty(), "Generated Factory bank did not offer Amber Keys");
    const auto expected = component(saved);
    const auto leadId = expected->getChildElement(0)->getStringAttribute("patchId").toStdString();
    check(leadId == "roland.vsc32.sc88pro.msb000.pc005", "Amber Keys lost its Virtual Bank layer");
    const auto& lead = reference.patches().at(size_t(exact(reference, leadId)));
    const auto cold = renderSetupPreset(bundle, version, saved, lead, "Amber Keys");
    check(identicalPcm(original, cold), "Cold Virtual Bank recall changed Amber Keys");

    auto instance = plugin(bundle, version.c_str());
    for (const auto id : virtualPatchIds) {
        reference.newProgram();
        check(reference.assignPatch(0, exact(reference, std::string(id))), "Generated Virtual Bank patch is missing");
        const auto preset = component(state(reference));
        const auto audible = render(*instance, wrapped(*preset), true, true, {{48,127},{60,113},{72,104}});
        check(audible.energy > 1e-6 && component(state(*instance))->isEquivalentTo(preset.get(), false),
              "Virtual Bank patch failed exact VST3 recall: " + std::string(id));
    }

    reference.newProgram();
    const auto hearingPatch = exact(reference, "roland.vsc32.sc55.msb000.pc049");
    for (int index = 0; index < qnd::Processor::layerCount; ++index) {
        check(reference.assignPatch(index, hearingPatch), "Cannot stack Virtual Bank strings for protection test");
        reference.setLayerGain(index, 6.f);
    }
    reference.setMasterAmp(qnd::Processor::masterAmpMaximumDb);
    reference.setMasterGain(qnd::Processor::masterGainMaximumDb);
    reference.setOutputLimiterThresholdDb(-2.f);
    reference.setOutputLimiterEnabled(true);
    const auto stress = render(*instance, wrapped(*component(state(reference))), true, true, {{48,127},{60,127},{72,127}});
    float peak = 0.f;
    for (float point : stress.samples) peak = std::max(peak, std::abs(point));
    check(peak > .25f, "Boosted Virtual Bank stack did not exercise the limiter");
    instance->releaseResources();
    std::cout << "PASS six Virtual Bank patches, bit-exact cold Amber Keys recall and boosted protection, peak "
              << peak << '\n';
}

constexpr size_t canvasV2PatchCount = 2543;
constexpr size_t virtualV2PatchCount = 1845;
constexpr auto canvasV2Kit = "roland.scva.sc8820.drums.pc001";
constexpr auto virtualV2Kit = "roland.vsc32.sc55.drums.pc001";
constexpr auto hotVirtualV2Tone = "roland.vsc32.sc88pro.msb020.pc085";
constexpr auto heldVirtualV2Tone = "roland.vsc32.sc88pro.msb010.pc005";
using PatchIds = std::set<std::string, std::less<>>;

PatchIds fullChildIds(const juce::File& cache, const char* folder, std::string_view metadataSha256,
                     size_t patchCount, const char* waves, size_t waveCount)
{
    const auto path = cache.getChildFile(folder).getChildFile("patch-metadata.json");
    juce::MemoryBlock bytes;
    check(path.getSize() > 0 && path.getSize() <= 2 * 1024 * 1024 && path.loadFileAsData(bytes)
              && juce::SHA256(bytes).toHexString() == juce::String::fromUTF8(metadataSha256.data(),
                                                                           int(metadataSha256.size())),
          std::string("Expected pinned full v2 patch metadata for ") + folder);
    const auto metadata = juce::JSON::parse(juce::String::fromUTF8(
        static_cast<const char*>(bytes.getData()), int(bytes.getSize())));
    const auto* patches = metadata["patches"].getArray();
    const auto* assets = metadata[waves].getArray();
    check(int(metadata["schema"]) == 1 && patches && size_t(patches->size()) == patchCount
              && assets && size_t(assets->size()) == waveCount,
          std::string("Unexpected full v2 patch or wave count for ") + folder);
    PatchIds result;
    for (const auto& patch : *patches) {
        auto id = patch["id"].toString().toStdString();
        check(!id.empty() && result.emplace(std::move(id)).second, "Duplicate or empty full v2 patch ID");
    }
    return result;
}

juce::MemoryBlock fullV2MixedProgram(qnd::Processor& reference)
{
    reference.newProgram();
    reference.setProgramName("Full banks recall");
    check(reference.assignPatch(0, exact(reference, canvasV2Kit))
              && reference.assignPatch(1, exact(reference, virtualV2Kit)),
          "Cannot assign both full v2 kits");
    return wrapped(*component(state(reference)));
}

const std::initializer_list<std::pair<int, int>> fullV2RecoveryPhrase{{36,110},{38,100},{73,105}};

void setupFullV2HostChecks(const juce::File& bundle, const std::string& version, qnd::Processor& reference)
{
    auto instance = plugin(bundle, version.c_str());
    // Individually audition known distinct kit routes without any other
    // layers or notes masking the selected key.
    struct Kit { const char* id; int first, second; };
    constexpr Kit kits[]{{canvasV2Kit, 36, 38}, {virtualV2Kit, 36, 73}};
    for (const auto& kit : kits) {
        reference.newProgram();
        const auto index = exact(reference, kit.id);
        check(reference.patches()[size_t(index)].object == qnd::PatchObject::drumKit
                  && reference.assignPatch(0, index), std::string("Cannot assign exact v2 kit: ") + kit.id);
        const auto program = component(state(reference));
        const auto saved = wrapped(*program);
        const auto first = render(*instance, saved, true, true, {{kit.first, 113}});
        const auto second = render(*instance, saved, true, true, {{kit.second, 113}});
        check(first.energy > 1e-6 && second.energy > 1e-6 && !identicalPcm(first, second)
                  && component(state(*instance))->isEquivalentTo(program.get(), false),
              std::string("VST3 did not play or preserve distinct v2 kit keys: ") + kit.id);
    }

    const auto mixed = fullV2MixedProgram(reference);
    const auto mixedProgram = component(mixed);
    const auto initial = render(*instance, mixed, true, true, fullV2RecoveryPhrase);
    const auto saved = state(*instance);
    check(initial.energy > 1e-6 && component(saved)->isEquivalentTo(mixedProgram.get(), false),
          "VST3 changed the mixed full-bank program");
    instance->releaseResources();
    instance.reset();
    auto reopened = plugin(bundle, version.c_str());
    const auto recalled = render(*reopened, saved, true, true, fullV2RecoveryPhrase);
    check(identicalPcm(initial, recalled) && component(state(*reopened))->isEquivalentTo(mixedProgram.get(), false),
          "Cold VST3 reopen changed the full v2 mixed program");

    reference.newProgram();
    check(reference.assignPatch(0, exact(reference, heldVirtualV2Tone)), "Cannot assign the held v2 tone");
    const auto heldProgram = component(state(reference));
    const auto held = wrapped(*heldProgram);
    const auto heldPass = [&](bool panic) {
        reopened->releaseResources();
        reopened->setStateInformation(held.getData(), int(held.getSize()));
        reopened->setRateAndBufferSizeDetails(48000, 127);
        reopened->prepareToPlay(48000, 127);
        const auto event = [&](const juce::MidiMessage& message) {
            juce::AudioBuffer<float> audio(2, 127);
            audio.clear();
            juce::MidiBuffer midi;
            midi.addEvent(message, 11);
            reopened->processBlock(audio, midi);
        };
        event(juce::MidiMessage::noteOn(1, 60, juce::uint8(113)));
        const auto before = play(*reopened, false, 4096, {}, 127);
        if (panic)
            event(juce::MidiMessage::allSoundOff(1));
        else
            play(*reopened, false, 127, {}, 127);
        play(*reopened, false, 4096, {}, 127);
        const auto after = play(*reopened, false, 4096, {}, 127);
        check(before.energy > 1e-6, "VST3 held v2 fixture did not sound before CC120");
        if (panic) {
            event(juce::MidiMessage::noteOn(1, 60, juce::uint8(113)));
            check(play(*reopened, false, 4096, {}, 127).energy > 1e-6
                      && component(state(*reopened))->isEquivalentTo(heldProgram.get(), false),
                  "VST3 CC120 prevented a new v2 note or changed saved state");
        }
        return after;
    };
    check(heldPass(false).energy > 1e-6 && heldPass(true).energy == 0.0,
          "VST3 CC120 did not silence the sustained v2 tone at a 127-frame host block size");

    // The pinned Virtual Bank tone reaches the highest fitted Residual
    // amplitude at key 127. The legacy render helper checks the complete
    // VST3 output against its delivered sample limit.
    reference.newProgram();
    const auto loud = exact(reference, hotVirtualV2Tone);
    for (int layer = 0; layer < qnd::Processor::layerCount; ++layer) {
        check(reference.assignPatch(layer, loud), "Cannot stack the exact hot Virtual Bank tone");
        reference.setLayerGain(layer, 6.f);
    }
    reference.setMasterAmp(qnd::Processor::masterAmpMaximumDb);
    reference.setMasterGain(qnd::Processor::masterGainMaximumDb);
    reference.setOutputLimiterThresholdDb(-2.f);
    reference.setOutputLimiterEnabled(true);
    const auto stress = render(*reopened, wrapped(*component(state(reference))), true, true, {{127, 127}});
    float peak = 0.f;
    for (const auto point : stress.samples) peak = std::max(peak, std::abs(point));
    check(peak > .25f, "Boosted full v2 VST3 did not exercise output protection");
    reopened->releaseResources();
    std::cout << "PASS full v2 isolated kit keys, cold mixed-bank VST3 recall, 127-frame CC120 recovery"
              << " and boosted output protection, peak "
              << peak << '\n';
}

enum class SetupBanks { gm98, sc55, oboe, laTones, canvas, full, fullV2 };

void setupVst3(const juce::File& bundle, const juce::File& cache, SetupBanks banks = SetupBanks::gm98)
{
    qnd::Processor reference;
    check(reference.generatedMediaMode() && !reference.generatedMediaRecovery()
          && reference.activeMediaFolder() == cache, "Setup registration did not load the selected cache");
    const auto& patches = reference.patches();
    constexpr auto oboeId = "yamaha.mu10.experimental.msb000.pc068";
    const bool fullV2 = banks == SetupBanks::fullV2;
    const bool full = banks == SetupBanks::full || fullV2;
    const bool canvas = banks == SetupBanks::canvas || full;
    const bool laTones = banks == SetupBanks::laTones || canvas;
    const bool oboe = banks == SetupBanks::oboe || laTones;
    const bool combined = laTones || banks == SetupBanks::sc55 || (oboe && std::ranges::any_of(patches, [](const auto& patch) {
        return patch.available && patch.id.starts_with("roland.sc55.");
    }));
    const auto canvasIds = fullV2 ? fullChildIds(cache, "canvas", qnd::canvas::fullCanvasMetadataSha256,
                                               canvasV2PatchCount, "canvasWaves", 3587) : PatchIds{};
    const auto virtualIds = fullV2 ? fullChildIds(cache, "virtual", qnd::virtual_bank::fullMetadataSha256(),
                                                virtualV2PatchCount, "vscWaves", 1001) : PatchIds{};
    const auto laMetadata = cache.getChildFile("mt32").getChildFile("patch-metadata.json");
    const bool fullLa = laTones && juce::SHA256(laMetadata).toHexString() == qnd::laTonesFullMetadataSha256;
    const auto laIds = fullLa ? fullChildIds(cache, "mt32", qnd::laTonesFullMetadataSha256,
        qnd::laTonesFullPatchCount, "mt32Waves", qnd::laTonesFullWaveCount) : PatchIds{};
    const auto patchCount = (combined ? 631 : 235) + (oboe ? 1 : 0)
                          + (laTones ? int(fullLa ? laIds.size() : laTonesPatchIds.size()) : 0)
                          + (canvas ? int(fullV2 ? canvasIds.size() : canvasPatchIds.size()) : 0)
                          + (full ? int(fullV2 ? virtualIds.size() : virtualPatchIds.size()) : 0);
    check(std::ranges::count_if(patches, [](const auto& patch) { return patch.available; }) == patchCount,
          "Setup cache did not admit " + std::to_string(patchCount) + " generated patches");
    if (combined || oboe) {
        for (const auto& patch : patches)
            check(patch.available == (patch.id.starts_with("microsoft.gm98.") ||
                                      (combined && patch.id.starts_with("roland.sc55.")) ||
                                      (oboe && patch.id == oboeId) ||
                                      (laTones && (fullLa ? laIds.contains(patch.id)
                                          : std::ranges::find(laTonesPatchIds, std::string_view{patch.id}) != laTonesPatchIds.end())) ||
                                      (canvas && (fullV2 ? canvasIds.contains(patch.id)
                                          : std::ranges::find(canvasPatchIds, std::string_view{patch.id}) != canvasPatchIds.end())) ||
                                      (full && (fullV2 ? virtualIds.contains(patch.id)
                                          : std::ranges::find(virtualPatchIds, std::string_view{patch.id}) != virtualPatchIds.end()))),
                  "Combined library changed availability for " + patch.id);
    }
    if (combined) {
        for (const auto* wave : {"wave-a.rom", "wave-b.rom", "wave-c.rom"})
            check(!cache.getChildFile("sc55").getChildFile(wave).existsAsFile(),
                  "Combined playback fixture contains an original wave ROM");
    }
    if (oboe) {
        for (const auto* file : {"xs289a0.ic07", "xr709a0.ic11"})
            check(!cache.getChildFile(file).exists()
                      && !cache.getChildFile("mu10").getChildFile(file).exists(),
                  "Generated Oboe playback fixture contains an original MU-10 ROM");
    }
    if (laTones) {
        check(!cache.getChildFile("pcm.rom").exists()
              && !cache.getChildFile("mt32").getChildFile("pcm.rom").exists(),
              "Generated LA Tones playback fixture contains an original PCM ROM");
    }
    if (canvas)
        for (const auto* file : {"SCCore.dll", "control.bin", "wave.bin"})
            check(!cache.getChildFile(file).exists() && !cache.getChildFile("canvas").getChildFile(file).exists(),
                  "Studio Bank or 88 Series playback fixture contains original owner media");
    if (full)
        for (const auto* file : {"vsc55.dat", "vsc88.dat", "vsc88pro.dat", "VSC.vxd"})
            check(!cache.getChildFile(file).exists() && !cache.getChildFile("virtual").getChildFile(file).exists(),
                  "Virtual Bank playback fixture contains original owner media");
    const auto version = std::string(JucePlugin_VersionString);
    auto instance = plugin(bundle, version.c_str());
    auto boot = component(state(*instance));
    const char* startup = combined ? "roland.sc55.native-map.msb000.pc001" : "microsoft.gm98.msb000.pc001";
    check(boot->getChildElement(0)->getStringAttribute("patchId") == startup
          && !boot->hasAttribute("mediaFolder"), "Extracted VST3 did not select the generated bank on first open");
    if (combined) factory(*boot);
    using qnd::presets::Bank;
    const auto factoryPrograms = qnd::presets::embeddedPrograms(Bank::factory, patches);
    const auto roadsidePrograms = qnd::presets::embeddedPrograms(Bank::roadside, patches);
    check(roadsidePrograms.size() == 10, "Unexpected generated Roadside preset coverage");
    if (full) {
        const auto names = qnd::test::designerRoster();
        check(factoryPrograms.size() == names.size()
              && std::equal(factoryPrograms.begin(), factoryPrograms.end(), names.begin(),
                         [](const auto& preset, const char* name) { return preset.name == name; }),
              "Unexpected Designer names in the generated six-bank library");
    }
    for (size_t i = 0; i < roadsidePrograms.size(); ++i) {
        const auto number = juce::String(int(i + 1)).paddedLeft('0', 2);
        check(roadsidePrograms[i].id == "roadside-bureau-" + number + ".qndprogram",
              "Unexpected Roadside identity in a generated library");
    }
    // Keep exact archived audio/recall fixtures available to the tests.
    // The test inputs are read from source and are not embedded in the bank.
    std::vector<qnd::presets::Preset> historical;
    if (oboe) historical.push_back(historicalProgram("factory/steam-reed.qndprogram", patches));
    if (laTones) historical.push_back(historicalProgram("factory/nightline-bass.qndprogram", patches));
    if (canvas) historical.push_back(historicalProgram("factory/rain-assembly.qndprogram", patches));
    if (full) historical.push_back(historicalProgram("amber-keys.qndprogram", patches));
    juce::MemoryBlock steamReed, nightlineBass, rainAssembly, amberKeys;
    Audio steamReedAudio, nightlineBassAudio, rainAssemblyAudio, amberKeysAudio;
    const std::array<const std::vector<qnd::presets::Preset>*, 3> programSets{
        &factoryPrograms, &roadsidePrograms, &historical
    };
    for (const auto* bank : programSets) {
        for (const auto& program : *bank) {
            const auto saved = wrapped(*program.program);
            const auto referenceState = binary(*program.program);
            reference.setStateInformation(referenceState.getData(), int(referenceState.getSize()));
            const auto& lead = patches.at(size_t(reference.layer(0).patch));
            instance->releaseResources();
            instance->setStateInformation(saved.getData(), int(saved.getSize()));
            check(component(state(*instance))->isEquivalentTo(component(state(reference)).get(), false),
                  "Extracted VST3 changed a generated preset");
            instance->setRateAndBufferSizeDetails(48000, 256);
            instance->prepareToPlay(48000, 256);
            checkPresetPreroll(*instance, program.name);
            auto audio = auditionFactory(*instance, lead, program.name);
            check(audio.energy > 1e-6,
                  "Extracted VST3 preset is silent: " + program.name.toStdString());
            if (laTones)
                std::cout << (full ? "VIRTUAL SETUP " : canvas ? "CANVAS SETUP " : "LA TONES SETUP ") << program.name
                          << " energy=" << audio.energy << '\n';
            if (oboe && program.name == "Steam Reed") {
                steamReed = state(*instance);
                steamReedAudio = std::move(audio);
            } else if (laTones && program.name == "Nightline Bass") {
                nightlineBass = state(*instance);
                nightlineBassAudio = std::move(audio);
            } else if (canvas && program.name == "Rain Assembly") {
                rainAssembly = state(*instance);
                rainAssemblyAudio = std::move(audio);
            } else if (full && program.name == "Amber Keys") {
                amberKeys = state(*instance);
                amberKeysAudio = std::move(audio);
            }
        }
    }
    const auto verifyOboe = [&] {
        check(!steamReed.isEmpty(), "Generated library did not play the saved Steam Reed fixture");
        setupOboeHostChecks(bundle, version, steamReed, steamReedAudio);
    };
    if (!combined) {
        instance->releaseResources();
        if (oboe) {
            instance.reset();
            verifyOboe();
        }
        std::cout << "PASS setup registration, " << patchCount
                  << " generated patches and " << (factoryPrograms.size() + roadsidePrograms.size() + historical.size())
                  << " audible presets in the extracted VST3\n";
        return;
    }

    // Test SC-55's native drum route as well as the generated GM98 kit in the Factory bank.
    reference.newProgram();
    check(reference.assignPatch(0, exact(reference, "roland.sc55.native-map.drums.pc001")),
          "Cannot assign the exact SC-55 Standard kit");
    const auto drum = component(state(reference));
    check(render(*instance, wrapped(*drum), true, true, {{36,127},{38,111},{42,98},{46,85}}).energy > 1e-6
              && component(state(*instance))->isEquivalentTo(drum.get(), false),
          "Extracted VST3 lost the SC-55 Standard kit");

    const auto mixed = combinedProgram(reference);
    for (int mute : {0, 1}) {
        juce::XmlElement isolated(*mixed);
        isolated.getChildElement(mute)->setAttribute("mute", "1");
        check(render(*instance, wrapped(isolated), true, true, {{60,100},{98,100}}).energy > 1e-6
                  && component(state(*instance))->isEquivalentTo(&isolated, false),
              "Extracted VST3 lost an isolated layer of the mixed program");
    }
    const auto initial = render(*instance, wrapped(*mixed), true, true, {{60,100},{98,100}});
    const auto saved = state(*instance);
    check(initial.energy > 1e-6 && component(saved)->isEquivalentTo(mixed.get(), false),
          "Extracted VST3 altered the mixed program, controls or effects");
    instance->releaseResources();
    instance.reset();
    auto reopened = plugin(bundle, version.c_str());
    const auto recalled = render(*reopened, saved, true, true, {{60,100},{98,100}});
    check(recalled.samples == initial.samples && component(state(*reopened))->isEquivalentTo(mixed.get(), false),
          "Cold VST3 reopen changed the mixed program");
    reopened->releaseResources();
    if (oboe) {
        reopened.reset();
        verifyOboe();
    }
    if (canvas) {
        const auto& lead = patches.at(size_t(exact(reference, "roland.mt32.old-v107.pc065")));
        auto cold = renderSetupPreset(bundle, version, nightlineBass, lead, "Nightline Bass");
        const auto active = renderSetupPreset(bundle, version, nightlineBass, lead, "Nightline Bass", true);
        // Releasing an active host queues Panic. Munt primes the converter
        // during reset, so compare active release and fresh startup separately.
        check(identicalPcm(nightlineBassAudio, active),
              "Nightline Bass output depends on the previous program after host release");
        std::cout << "PASS Nightline Bass active-release audio is independent of the predecessor\n";
        nightlineBassAudio = std::move(cold);
    }
    if (laTones)
        setupLaTonesHostChecks(bundle, version, reference, nightlineBass, nightlineBassAudio);
    if (canvas)
        setupCanvasHostChecks(bundle, version, reference, rainAssembly, rainAssemblyAudio);
    if (full)
        setupVirtualHostChecks(bundle, version, reference, amberKeys, amberKeysAudio);
    if (fullV2)
        setupFullV2HostChecks(bundle, version, reference);
    std::cout << "PASS combined setup registration, " << patchCount << " generated patches, "
              << (factoryPrograms.size() + roadsidePrograms.size()) << " audible presets, "
              << "exact SC-55 kit and cold mixed program reopen in the "
              << (laTones ? "built" : "extracted") << " VST3\n";
}

void warblerBufferVst3(const juce::File& bundle, const juce::File& cache)
{
    constexpr double rate = 44100.;
    constexpr std::array<int, 3> endpoints{12348, 44100, 88200};
    qnd::Processor reference;
    check(reference.generatedMediaMode() && !reference.generatedMediaRecovery()
          && reference.activeMediaFolder() == cache, "Expected registered generated Warbler fixture");
    const int patch = exact(reference, "microsoft.gm98.msb000.pc001");
    const auto version = std::string(JucePlugin_VersionString);
    auto wet = plugin(bundle, version.c_str());
    auto dry = plugin(bundle, version.c_str());
    struct Schedule { int maximum; std::vector<int> frames; };
    const Schedule schedules[]{{1,{1}}, {31,{1}}, {31,{31,1,7,17}}, {512,{512,1,31,127,3,256}}};
    struct Window { double signal = 0, difference = 0; float peak = 0; };
    for (const auto& schedule : schedules) {
        std::array<Window,3> baseline{};
        for (const int inputDb : {0,12}) {
            reference.newProgram();
            check(reference.assignPatch(0, patch), "Cannot assign the exact generated Piano 1");
            reference.setLayerGain(0, -18.f);
            const auto generation = reference.programGeneration();
            const auto identity = reference.layerIdentity(0);
            const auto set = [&](int control, float value) {
                check(reference.setLayerRackControlForProgram(generation, identity, control, value),
                      "Cannot set a Warbler probe control");
            };
            set(qnd::layerRackOffsets[4], 1.f);
            reference.setLayerEffect(0, 4, .63f);
            if (inputDb != 0) {
                set(qnd::layerRackOffsets[0], 1.f);
                set(qnd::layerRackOffsets[0] + 2, float(inputDb));
                reference.setLayerEffect(0, 0, 1.f);
            }
            auto program = component(state(reference));
            const auto start = [&](juce::AudioPluginInstance& instance) {
                const auto fixture = wrapped(*program);
                instance.releaseResources();
                instance.setStateInformation(fixture.getData(), int(fixture.getSize()));
                instance.setRateAndBufferSizeDetails(rate, schedule.maximum);
                instance.prepareToPlay(rate, schedule.maximum);
                check(component(state(instance))->isEquivalentTo(program.get(), false), "Warbler probe state changed in VST3");
            };
            start(*wet);
            reference.setLayerEffect(0, 4, 0.f);
            program = component(state(reference));
            start(*dry);
            const int latency = wet->getLatencySamples();
            check(latency == dry->getLatencySamples() && latency >= 1764 + schedule.maximum - 1,
                  "Warbler wet and dry paths do not have matching native latency");

            std::array<Window,3> stats{};
            int firstDifference = -1;
            juce::AudioBuffer<float> a(2,schedule.maximum), b(2,schedule.maximum);
            juce::MidiBuffer ma, mb;
            for (int position = 0, block = 0; position < endpoints.back(); ++block) {
                const int count = std::min(endpoints.back() - position, schedule.frames[size_t(block) % schedule.frames.size()]);
                a.setSize(2,count,false,false,true);
                b.setSize(2,count,false,false,true);
                a.clear(); b.clear(); ma.clear(); mb.clear();
                if (position == 0) {
                    ma.addEvent(juce::MidiMessage::pitchWheel(1,10000),0);
                    ma.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(85)),0);
                    mb = ma;
                }
                wet->processBlock(a,ma);
                dry->processBlock(b,mb);
                for (int frame = 0; frame < count; ++frame) {
                    const int absolute = position + frame;
                    auto& window = stats[absolute < endpoints[0] ? 0 : absolute < endpoints[1] ? 1 : 2];
                    for (int channel = 0; channel < 2; ++channel) {
                        const float x = a.getSample(channel,frame), y = b.getSample(channel,frame);
                        check(std::isfinite(x) && std::isfinite(y) && std::abs(x) < .892f && std::abs(y) < .892f,
                              "Warbler buffer probe emitted unsafe PCM");
                        window.signal += double(y) * y;
                        window.peak = std::max(window.peak,std::abs(y));
                        const double delta = double(x) - y;
                        window.difference += delta * delta;
                        if (delta != 0. && firstDifference < 0) firstDifference = absolute;
                    }
                }
                position += count;
            }
            check(stats[0].signal > 1.e-8, "Warbler comparison has no Piano 1 input");
            if (inputDb == 0) baseline = stats;
            const auto signalGain = 10. * std::log10(stats[0].signal / baseline[0].signal);
            if (inputDb != 0) check(std::abs(signalGain - inputDb) < .05, "Flat EQ did not apply the detector-level intervention");
            std::cout << "WARBLER capacity=" << schedule.maximum << " blocks=" << schedule.frames.size()
                      << " preGainDb=" << signalGain << " latency=" << latency << " firstDiff=" << firstDifference;
            for (size_t w = 0; w < stats.size(); ++w)
                std::cout << " endFrame=" << endpoints[w] << " dryEnergy=" << stats[w].signal
                          << " dryPeak=" << stats[w].peak << " wetDryDifference=" << stats[w].difference;
            std::cout << '\n';
        }
    }
    wet->releaseResources();
    dry->releaseResources();
    std::cout << "PASS Warbler buffer measurement, exact state, aligned latency, finite audio and level intervention\n";
}

void warblerDetector(const juce::File& cache)
{
    using namespace qnd::blue_candidate;
    constexpr auto rate = ReplayRate::hz44100;
    constexpr int frameCount = 88200;
    constexpr int firstWindowSourceFrames = 12348 - 1947;
    qnd::BackendLibrary library(std::filesystem::u8path(cache.getFullPathName().toStdString()));
    const auto& patches = library.patches();
    const auto patch = std::ranges::find_if(patches, [](const auto& p) {
        return p.id == "microsoft.gm98.msb000.pc001" && p.available;
    });
    check(patch != patches.end(), "Missing generated Piano 1 detector input");
    const auto event = [](uint8_t status, uint8_t first, uint8_t second) {
        gehenna::adel::RenderEvent e{};
        e.type = gehenna::adel::EventType::midi1;
        e.midi = {status,first,second};
        e.midiSize = 3;
        return e;
    };
    const std::array events{event(0xe0,0,64), event(0xb0,1,0), event(0xb0,64,0), event(0xb0,66,0),
                            event(0xe0,16,78), event(0x90,60,85)};
    const float trim = juce::Decibels::decibelsToGain(patch->trimDb);
    const float layerGain = juce::Decibels::decibelsToGain(-18.f);
    struct Counts {
        int published = 0, quiet = 0, rapid = 0, rejected = 0, accepted = 0;
        int firstPeriod = -1, periodFrames = 0, controlTicks = 0, correctionFrames = 0;
        double maxCorrection = 0.;
    };
    for (const int inputDb : {0,12}) {
        auto source = library.createEngine(size_t(patch - patches.begin()), rate, 32);
        check(source != nullptr, "Cannot create generated Piano 1 detector source");
        const float boost = juce::Decibels::decibelsToGain(float(inputDb));
        auto core = std::make_unique<PreparedPitchCore>(rate,90.f,90.f,int(qnd::mitfx::NativeBlockProfile::callbacks),1);
        const BlueClock clock(rate,true);
        std::array<std::unique_ptr<MappedPitchVoice>,2> voices;
        std::array<PeriodDetector,2> detectors{PeriodDetector(clock.detectorDelay(),rate), PeriodDetector(clock.detectorDelay(),rate)};
        for (auto& voice : voices) voice = std::make_unique<MappedPitchVoice>(rate,MappedPitchVoice::LowGrainClock::detector,true);
        for (int n = 0; n < clock.advance(); ++n)
            for (auto& detector : detectors) detector.tick(0.);

        std::array<Counts,2> stats{};
        std::uint32_t random = 1;
        bool quiet = true;
        double firstWindowDryEnergy = 0.;
        for (int frame = 0; frame < frameCount; ++frame) {
            std::array<float,2> pcm{};
            source->render({&pcm[0],1},{&pcm[1],1},frame == 0 ? std::span<const gehenna::adel::RenderEvent>(events)
                                                           : std::span<const gehenna::adel::RenderEvent>{});
            for (auto& sample : pcm) {
                sample = std::isfinite(sample) ? sample * trim * boost : 0.f;
                if (frame < firstWindowSourceFrames) {
                    const float dry = sample * layerGain;
                    firstWindowDryEnergy += double(dry) * dry;
                }
            }
            if (!core->beginBlock(1)) throw std::runtime_error("Reference Blue clock rejected a single sample");
            const auto expected = core->processSample(pcm[0],pcm[1]);
            // Mirror the native single-frame gate and conditioning solely to
            // observe the private detector publications, checking the wet bits.
            std::array<float,2> wet{};
            if (pcm[0] != 0.f || pcm[1] != 0.f || !quiet) {
                for (size_t lane = 0; lane < 2; ++lane) {
                    random = 214013u * random + 2531011u;
                    const double conditioned = double(pcm[lane]) + (int((random >> 16) & 32767) - 16384) * 1.e-16;
                    const auto publication = detectors[lane].tick(conditioned);
                    const auto voice = voices[lane]->tick(pcm[lane],conditioned);
                    wet[lane] = float(voice.wet);
                    auto& count = stats[lane];
                    if (publication.refreshed) {
                        ++count.published;
                        count.quiet += (publication.word & 1u) != 0;
                        count.rapid += (publication.word & 3u) == 2u;
                        count.rejected += (publication.word & 3u) == 0 && publication.period <= 0.;
                        count.accepted += publication.period > 0.;
                        check(publication.period == voice.period, "Period telemetry differs from the pinned voice");
                    }
                    if (voice.period > 0. && count.firstPeriod < 0) count.firstPeriod = frame;
                    count.periodFrames += voice.period > 0.;
                    count.controlTicks += voice.controlTick;
                    count.correctionFrames += voice.correction != 0.;
                    count.maxCorrection = std::max(count.maxCorrection,std::abs(voice.correction));
                }
                const float level = std::abs(wet[0]) + std::abs(wet[1]);
                quiet = level * .5f <= 1.e-6f;
            }
            for (size_t lane = 0; lane < 2; ++lane)
                if (std::bit_cast<uint32_t>(wet[lane]) != std::bit_cast<uint32_t>(expected[lane]))
                    throw std::runtime_error("Detector telemetry mirror differs from prepared Blue at frame " + std::to_string(frame));
        }
        std::cout << "DETECTOR preGainDb=" << inputDb << " firstWindowDryEnergy=" << firstWindowDryEnergy
                  << " exactWetSamples=" << frameCount * 2 << '\n';
        for (size_t lane = 0; lane < stats.size(); ++lane) {
            const auto& c = stats[lane];
            std::cout << "lane=" << lane << " publications=" << c.published << " quiet=" << c.quiet
                      << " rapid=" << c.rapid << " cleanWithoutPeriod=" << c.rejected << " accepted=" << c.accepted
                      << " firstValidFrame=" << c.firstPeriod << " validFrames=" << c.periodFrames
                      << " controlTicks=" << c.controlTicks << " correctionFrames=" << c.correctionFrames
                      << " maxAbsCorrectionCents=" << c.maxCorrection << '\n';
        }
    }
    std::cout << "PASS pre-rack detector telemetry matches the pinned Blue wet PCM\n";
}

void expectBrokenSetupVst3(const juce::File& bundle, const juce::File& broken,
                           const juce::MemoryBlock& saved, std::initializer_list<std::pair<int, int>> phrase)
{
    qnd::Processor selected;
    check(selected.activeMediaFolder() == broken && selected.generatedMediaRecovery(),
          "The isolated profile did not select the broken cache");
    const auto version = std::string(JucePlugin_VersionString);
    auto instance = plugin(bundle, version.c_str());
    const auto expected = component(saved);
    check(component(state(*instance))->getChildElement(0)->getStringAttribute("patchId").isEmpty(),
          "Failed combined boot substituted another library");
    for (bool before : {true, false}) {
        check(render(*instance, saved, before, true, phrase).energy == 0.0,
              "Broken combined library emitted VST3 output");
        check(component(state(*instance))->isEquivalentTo(expected.get(), false),
              "Broken combined library lost saved VST3 state");
    }
    instance->releaseResources();
}

void setupBrokenCombinedVst3(const juce::File& bundle, const juce::File& good, const juce::File& broken)
{
    check(good != broken && good.isDirectory() && broken.isDirectory(), "Expected separate rehearsal caches");
    qnd::Processor reference(std::filesystem::u8path(good.getFullPathName().toStdString()));
    check(reference.generatedMediaMode() && !reference.generatedMediaRecovery(), "Expected a valid mixed library");
    expectBrokenSetupVst3(bundle, broken, wrapped(*combinedProgram(reference)), {{60,100},{98,100}});
    std::cout << "PASS broken combined library keeps the extracted VST3 open, silent and stateful\n";
}

std::filesystem::path cachePath(const juce::File& file)
{
    return std::filesystem::u8path(file.getFullPathName().toStdString());
}

int64_t verifyFullV2CorruptionFixture(const juce::File& good, const juce::File& broken, std::string_view target)
{
    check(target == "canvas" || target == "virtual", "Expected 'canvas' or 'virtual' corruption target");
    check(good.isDirectory() && broken.isDirectory()
              && !std::filesystem::equivalent(cachePath(good), cachePath(broken)),
          "Expected separate rehearsal caches");
    const auto controls = target == "canvas" ? "canvas/canvas-full-controls.bin" : "virtual/virtual-controls.bin";
    const auto sizeLimit = target == "canvas" ? gehenna::adel::backends::maxCanvasFullControlBytes
                                              : qnd::vsc32::maxFullControlBytes;
    const auto original = good.getChildFile(controls);
    const auto changed = broken.getChildFile(controls);
    const auto size = original.getSize();
    check(size > 0 && uint64_t(size) <= sizeLimit && changed.getSize() == size
              && !std::filesystem::equivalent(cachePath(original), cachePath(changed)),
          "The selected v2 capsule needs a separate same-size copy");

    using Links = juce::File::FollowSymlinks;
    const auto goodFiles = good.findChildFiles(juce::File::findFiles, true, "*", Links::no);
    const auto brokenFiles = broken.findChildFiles(juce::File::findFiles, true, "*", Links::no);
    check(goodFiles.size() == brokenFiles.size(), "Rehearsal caches have different file inventories");
    for (const auto& file : goodFiles) {
        const auto relative = file.getRelativePathFrom(good).replaceCharacter('\\', '/');
        if (relative == controls) continue;
        const auto copy = broken.getChildFile(relative);
        check(copy.existsAsFile() && copy.getSize() == file.getSize()
                  && (std::filesystem::equivalent(cachePath(file), cachePath(copy))
                      || juce::SHA256(file) == juce::SHA256(copy)),
              "An unmodified rehearsal file differs: " + relative.toStdString());
    }

    juce::FileInputStream first(original), second(changed);
    check(first.openedOk() && second.openedOk(), "Cannot open the selected v2 capsule");
    std::array<unsigned char, 32 * 1024> a{}, b{};
    int64_t differingOffset = -1;
    for (int64_t offset = 0; offset < size;) {
        const auto length = int(std::min<int64_t>(size - offset, a.size()));
        check(first.read(a.data(), length) == length && second.read(b.data(), length) == length,
              "Cannot compare the complete v2 capsule");
        for (int i = 0; i < length; ++i) {
            if (a[size_t(i)] == b[size_t(i)]) continue;
            check(differingOffset < 0, "The selected v2 capsule must differ by exactly one byte");
            differingOffset = offset + i;
        }
        offset += length;
    }
    check(differingOffset >= 0, "The selected v2 capsule must differ by exactly one byte");
    return differingOffset;
}

struct FullV2RecoveryCase {
    juce::MemoryBlock saved;
    juce::String pcmSha256;
};

juce::String fullV2LedgerSha256(const juce::File& cache)
{
    const auto ledger = cache.getChildFile("sample-ledger.json");
    check(ledger.existsAsFile(), "Expected the full v2 sample ledger");
    return juce::SHA256(ledger).toHexString();
}

FullV2RecoveryCase loadFullV2RecoveryCase(const juce::File& receipt, const juce::File& cache)
{
    check(receipt.getSize() > 0 && receipt.getSize() <= 4 * 1024 * 1024,
          "Expected a bounded full v2 recovery receipt");
    const auto record = juce::JSON::parse(receipt);
    check(record.isObject() && int(record["schema"]) == 1
              && record["ledgerSha256"].toString() == fullV2LedgerSha256(cache),
          "Full v2 recovery receipt does not match the registered library");
    FullV2RecoveryCase result;
    result.pcmSha256 = record["pcmSha256"].toString();
    check(result.pcmSha256.length() == 64 && result.pcmSha256.containsOnly("0123456789abcdef")
              && result.saved.fromBase64Encoding(record["state"].toString()) && !result.saved.isEmpty()
              && juce::SHA256(result.saved).toHexString() == record["stateSha256"].toString(),
          "Invalid state or PCM identity in the full v2 recovery receipt");
    return result;
}

void setupFullV2RecoveryVst3(const juce::File& bundle, const juce::File& cache, const juce::File& receipt, bool capture)
{
    if (capture)
        check(!receipt.exists(), "Choose a new file for the full v2 recovery receipt");
    const auto expected = [&] {
        qnd::Processor reference;
        check(reference.generatedMediaMode() && !reference.generatedMediaRecovery()
                  && reference.activeMediaFolder() == cache, "Expected the registered good full v2 library");
        return fullV2MixedProgram(reference);
    }();
    const auto version = std::string(JucePlugin_VersionString);
    const auto recovery = capture ? FullV2RecoveryCase{expected, {}} : loadFullV2RecoveryCase(receipt, cache);
    const auto program = component(recovery.saved);
    check(program->isEquivalentTo(component(expected).get(), false), "Unexpected mixed program in full v2 recovery receipt");
    auto instance = plugin(bundle, version.c_str());
    const auto audio = render(*instance, recovery.saved, true, true, fullV2RecoveryPhrase);
    const auto saved = state(*instance);
    const auto pcmSha256 = juce::SHA256(audio.samples.data(), audio.samples.size() * sizeof(float)).toHexString();
    check(audio.energy > 1e-6 && component(saved)->isEquivalentTo(program.get(), false),
          "The installed VST3 did not restore both full v2 kits and play the recovery phrase");
    instance->releaseResources();
    if (capture) {
        auto record = juce::var(new juce::DynamicObject);
        auto* data = record.getDynamicObject();
        data->setProperty("schema", 1);
        data->setProperty("ledgerSha256", fullV2LedgerSha256(cache));
        data->setProperty("state", saved.toBase64Encoding());
        data->setProperty("stateSha256", juce::SHA256(saved).toHexString());
        data->setProperty("pcmSha256", pcmSha256);
        check(receipt.replaceWithText(juce::JSON::toString(record)), "Cannot save the full v2 recovery receipt");
        std::cout << "PASS captured audible full v2 recovery state " << juce::SHA256(saved).toHexString() << '\n';
    } else {
        check(pcmSha256 == recovery.pcmSha256, "Recovered full v2 VST3 PCM differs from the pre-corruption reference");
        std::cout << "PASS recovered full v2 VST3 state and exact PCM "
                  << juce::SHA256(recovery.saved).toHexString() << '\n';
    }
}

void setupBrokenFullV2Vst3(const juce::File& bundle, const juce::File& good, const juce::File& broken,
                          std::string_view target, const juce::File& receipt)
{
    const auto differingOffset = verifyFullV2CorruptionFixture(good, broken, target);
    fullChildIds(good, "canvas", qnd::canvas::fullCanvasMetadataSha256, canvasV2PatchCount, "canvasWaves", 3587);
    fullChildIds(good, "virtual", qnd::virtual_bank::fullMetadataSha256(), virtualV2PatchCount, "vscWaves", 1001);
    const auto expected = [&] {
        qnd::Processor reference(cachePath(good));
        check(reference.generatedMediaMode() && !reference.generatedMediaRecovery(), "Expected a valid full v2 library");
        return fullV2MixedProgram(reference);
    }();
    const auto saved = receipt == juce::File{} ? expected : loadFullV2RecoveryCase(receipt, good).saved;
    check(component(saved)->isEquivalentTo(component(expected).get(), false), "Unexpected full v2 saved program");
    expectBrokenSetupVst3(bundle, broken, saved, fullV2RecoveryPhrase);
    std::cout << "PASS broken " << target << " v2 controls at byte " << differingOffset
              << " keep the actual VST3 open, silent and stateful for "
              << juce::SHA256(saved).toHexString() << '\n';
}

void generatedVst3(const juce::File& bundle, const juce::File& media, const juce::File& oldMedia)
{
    check(media.getChildFile("fixture-receipt.json").existsAsFile(), "Expected isolated generated bank");
    const auto select = [&media](const char* name) {
        juce::MemoryBlock bytes;
        check(media.getChildFile(name).loadFileAsData(bytes)
                  && media.getChildFile("sample-ledger.json").replaceWithData(bytes.getData(), bytes.getSize()),
              "Cannot select test ledger");
    };
    const auto version = std::string(JucePlugin_VersionString);
    const auto open = [&] { return plugin(bundle, version.c_str()); };
    select("original-ledger.json");
    auto instance = open();
    auto boot = component(state(*instance));
    check(boot->getChildElement(0)->getStringAttribute("patchId") == "microsoft.gm98.msb000.pc001"
              && !boot->hasAttribute("mediaFolder"), "Cold VST3 did not select the installed generated bank");

    qnd::Processor builder;
    check(builder.generatedMediaMode() && !builder.generatedMediaRecovery(), "Invalid fixture registration");
    check(builder.assignPatch(0, exact(builder, "microsoft.gm98.msb000.pc056")), "Missing Orchestra Hit fixture");
    builder.setPatchControl(0, 0, .25f);
    builder.setMasterEffect(0, qnd::Processor::canvasDelay);
    builder.setMasterAmount(0, .6f);
    builder.setMasterEffect(1, qnd::Processor::fetCompressor);
    builder.setMasterAmount(1, .75f);
    const auto expected = component(state(builder));
    juce::XmlElement stale(*expected);
    stale.setAttribute("mediaFolder", oldMedia.getFullPathName());
    const auto saved = wrapped(stale);
    const auto verifyState = [&expected](juce::AudioProcessor& processor) {
        check(component(state(processor))->isEquivalentTo(expected.get(), false),
              "Generated VST3 changed saved patch, envelope or rack state");
    };
    const auto a = render(*instance, saved, true, true);
    check(a.energy > 1e-6, "First generated VST3 is silent");
    verifyState(*instance);
    select("replacement-ledger.json");
    check(render(*instance, saved, false, true).samples == a.samples,
          "Live generated VST3 reloaded the edited ledger");
    instance.reset();

    auto reopened = open();
    const auto b = render(*reopened, saved, true, true);
    check(b.energy > 1e-6 && a.samples != b.samples, "Cold VST3 did not use the replacement");
    verifyState(*reopened);
    reopened.reset();

    select("invalid-ledger.json");
    auto recovering = open();
    check(render(*recovering, saved, true, true).energy == 0.0, "Bad ledger produced VST3 output");
    verifyState(*recovering);
    check(media.getChildFile("sample-ledger.json").deleteFile(), "Cannot simulate missing test ledger");
    auto missing = open();
    check(render(*missing, saved, false, true).energy == 0.0, "Missing ledger produced VST3 output");
    verifyState(*missing);
    missing.reset();
    select("replacement-ledger.json");
    check(render(*recovering, saved, false, true).energy == 0.0, "Recovery reopened the ledger in place");
    recovering.reset();
    auto repaired = open();
    check(render(*repaired, saved, true, true).samples == b.samples, "Repaired VST3 did not recover the replacement");
    verifyState(*repaired);
    std::cout << "PASS actual generated GM98 VST3 startup, snapshot isolation, exact silent recovery and cold repair\n";
}

void actual(const juce::File& baseline,const juce::File& candidate,const juce::File& media={}){
 const auto version=std::string(JucePlugin_VersionString);
 auto old=plugin(baseline,"0.4.24"),now=plugin(candidate,version.c_str());
 qnd::Processor builder;
 if(media!=juce::File{}){
  auto cold=component(state(*now));
  check(cold->getStringAttribute("mediaFolder").isEmpty()&&cold->getChildElement(0)->getStringAttribute("patchId").isEmpty(),
        "Portable artifact selected media before setup");
  now->prepareToPlay(48000,256);check(play(*now,true,4096).energy==0.0,"Portable artifact emitted audio before setup");
  now->releaseResources();
  check(builder.loadMediaFolder(media),"Cannot mount private legacy alias fixture");
  // A portable runner starts with no factory patch. Mounting media retains
  // that blank program, so seed the fixture explicitly before VST3 restore.
  if(builder.layer(0).patch<0){
   check(builder.assignPatch(0,exact(builder,"roland.sc55.native-map.msb000.pc001")),"Cannot seed portable factory alias fixture");
   builder.setMasterEffect(0,qnd::Processor::canvasDelay);
   builder.setMasterAmount(0,.18f);
  }
  auto startup=component(state(builder));
  factory(*startup);
  auto configured=wrapped(*startup);now->setStateInformation(configured.getData(),int(configured.getSize()));
 }
 factory(*component(state(*now)));
 now->prepareToPlay(48000,256);check(play(*now,false,4096).energy<1e-12,"Fresh VST3 auto-played");
 const auto factoryState=state(*now);now->setStateInformation(factoryState.getData(),int(factoryState.getSize()));factory(*component(state(*now)));
 for(auto* previous:old->getParameters()) {
  const auto* id=dynamic_cast<const juce::HostedAudioProcessorParameter*>(previous);
  check(id!=nullptr,"Cannot identify earlier VST3 parameter");
  check(std::any_of(now->getParameters().begin(),now->getParameters().end(),[&](auto* candidate){
   const auto* current=dynamic_cast<const juce::HostedAudioProcessorParameter*>(candidate);
   return current&&current->getParameterID()==id->getParameterID()&&candidate->getName(128)==previous->getName(128);
  }),"Earlier VST3 parameter identity changed");
 }
 qnd::PatchBrowserModel browser(builder.patches());
 const char* ids[]={"roland.vsc32.sc55.msb000.pc001","roland.vsc32.sc88.msb000.pc001","roland.vsc32.sc88pro.msb000.pc001",
  "roland.scva.sc88pro-map.msb000.pc001","roland.scva.sc8820-map.msb000.pc001",
  "roland.scva.sc88pro-map.msb000.pc044","roland.scva.sc8820-map.msb000.pc044",
  "roland.scva.sc88pro-map.msb000.pc054","roland.scva.sc8820-map.msb000.pc054","roland.sc55.native-map.msb000.pc001"};
 int cases=0,hidden=0,oldPcmCases=0,correctedVscCases=0;
 for(const auto* id:ids){builder.newProgram();const int index=exact(builder,id);check(builder.assignPatch(0,index),"Alias fixture assignment failed");
  if(browser.canonicalIndexForExact(index)!=index)++hidden;
  if(cases%4==2){builder.setMasterEffect(0,qnd::Processor::canvasPanningDelay);builder.setMasterAmount(0,.07f);}
  auto xml=component(state(builder));xml->setAttribute("midi.cc."+juce::String(qnd::Processor::midiTargetLayerPan(0)),20);
  auto fixture=wrapped(*xml);old->setStateInformation(fixture.getData(),int(fixture.getSize()));auto actualOld=state(*old);
  auto expected=component(actualOld);check(expected->getChildElement(0)->getStringAttribute("patchId")==id,"Old VST3 fixture lost exact address");
  const bool correctedVsc=std::string_view(id).starts_with("roland.vsc32.");Audio correctedBeforePrepare;
  for(bool before:{true,false}){
   auto a=render(*old,actualOld,before,true),b=render(*now,actualOld,before,true);check(a.energy>1e-8&&b.energy>1e-8&&a.samples.size()==b.samples.size(),"Alias fixture silent/incomplete");
   if(correctedVsc){
    // Preserve exact old program identity, effects and MIDI bindings, not the
    // pre-v0.4.29 zero-derived LFO clocks/fades. Corrected audio must restore
    // bit-exactly whether that same old program is set before or after prepare.
    if(before)correctedBeforePrepare=b;
    else {check(correctedBeforePrepare.samples.size()==b.samples.size(),"Corrected VSC alias restoration length changed");for(size_t i=0;i<b.samples.size();++i)check(std::bit_cast<uint32_t>(correctedBeforePrepare.samples[i])==std::bit_cast<uint32_t>(b.samples[i]),std::string("Corrected VSC alias restoration changed: ")+id);}
    ++correctedVscCases;
   }else {for(size_t i=0;i<a.samples.size();++i)check(std::bit_cast<uint32_t>(a.samples[i])==std::bit_cast<uint32_t>(b.samples[i]),std::string("Alias playback changed: ")+id);++oldPcmCases;}
   const auto oldAfter=component(state(*old));auto after=component(state(*now));
   check(after->isEquivalentTo(oldAfter.get(),false),std::string("Alias patch/effect/MIDI state substituted: ")+id);
   check(after->getChildElement(0)->getStringAttribute("patchId")==id,"Compatibility row rewrote saved patch identity");
   for(int effect=8;effect<12;++effect)check(after->getChildElement(effect)->getIntAttribute("type")==expected->getChildElement(effect)->getIntAttribute("type"),"Factory delay leaked into an existing program");
   ++cases;
  }
 }
 check(cases==20&&oldPcmCases==14&&correctedVscCases==6&&hidden>0,"Actual old hidden-alias coverage missing");
 builder.newProgram();auto blank=wrapped(*component(state(builder)));for(bool before:{true,false}){
  auto silent=render(*now,blank,before,false);check(silent.energy<1e-12,"Old blank VST3 state received factory sound");
  auto xml=component(state(*now));check(xml->getChildElement(0)->getStringAttribute("patchId").isEmpty()&&xml->getChildElement(8)->getIntAttribute("type")==0,"Blank VST3 received factory delay");
 }
 std::cout<<"PASS actual VST3 factory startup/roundtrip: 20 old exact-alias/canonical state cases, 14 unchanged non-VSC PCM cases and6 corrected VSC before/after-prepare restoration cases; blank restoration, MIDI bindings and custom/off effects preserved; hiddenfixtures="<<hidden<<"\n";
}
void programEnvelope()
{
    using qnd::ProgramOutputEnvelope;
    constexpr int history = 3000;
    for (const double rate : {44100., 48000., 96000., 192000.}) {
        const int fade = ProgramOutputEnvelope::framesForRate(rate);
        const auto audition = [=](int block, int wait) {
            ProgramOutputEnvelope envelope;
            std::vector<float> left(history), right(history);
            for (int i = 0; i < history; ++i) {
                left[size_t(i)] = .7f * std::cos(float(i) * .1f);
                right[size_t(i)] = .6f * std::sin(float(i) * .06f);
            }
            const auto priorL = left.back(), priorR = right.back();
            envelope.process(left.data(), right.data(), history, 0, 0, fade);
            std::vector<float> output;
            for (int i = 0; i < wait + fade + 64;) {
                const bool ready = i >= wait;
                const int end = ready ? wait + fade + 64 : wait;
                const int frames = std::min(block, end - i);
                std::fill_n(left.data(), frames, ready ? -.8f : .999f);
                std::fill_n(right.data(), frames, ready ? .75f : -.999f);
                envelope.process(left.data(), right.data(), frames, 1, ready ? 1 : 0, fade);
                for (int s = 0; s < frames; ++s) {
                    if (i + s == 0) check(left[0] == priorL && right[0] == priorR,
                                           "Program handoff broke stereo sample continuity");
                    if (!ready && i + s >= fade - 1)
                        check(left[size_t(s)] == 0.f && right[size_t(s)] == 0.f,
                              "Outgoing runtime leaked after its fade");
                    if (i + s >= wait + fade - 1)
                        check(left[size_t(s)] == -.8f && right[size_t(s)] == .75f,
                              "Incoming audio remained attenuated after the handoff");
                    check(std::abs(left[size_t(s)]) <= .8f && std::abs(right[size_t(s)]) <= .75f,
                          "Program handoff increased the output peak");
                    output.push_back(left[size_t(s)]);
                    output.push_back(right[size_t(s)]);
                }
                i += frames;
            }
            envelope.reset();
            left[0] = .7f;
            right[0] = -.7f;
            envelope.process(left.data(), right.data(), 1, 2, 2, fade);
            check(left[0] == .7f && right[0] == -.7f, "Cold recall replayed stale audio");
            return output;
        };
        for (const int wait : {0, fade / 2, fade + 8})
            check(audition(127, wait) == audition(512, wait), "Program envelope depended on host block size");
    }

    ProgramOutputEnvelope envelope;
    float left = .725f, right = -.5f;
    envelope.process(&left, &right, 1, 0, 0, 288);
    for (uint64_t change = 1; change < 4; ++change) {
        left = -.9f;
        right = .9f;
        envelope.process(&left, &right, 1, change, change, 288);
        check(left == .725f && right == -.5f, "Rapid preset changes broke continuity");
    }
    std::cout << "PASS program envelope continuity, overlap, rapid changes, cold recall, and block partitions\n";
}
}
int run(int argc, const char* const* argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    try {
        const std::string_view mode = argc > 1 ? argv[1] : "";
        if (mode == "--program-envelope")
            programEnvelope();
        else if (argc == 4 && mode == "--vst3")
            actual(juce::File(argv[2]), juce::File(argv[3]));
        else if (argc == 5 && mode == "--portable-alias-vst3")
            actual(juce::File(argv[2]), juce::File(argv[3]), juce::File(argv[4]));
        else if (argc == 4 && mode == "--portable-vst3")
            portableVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])));
        else if (argc == 5 && mode == "--static-relink-vst3")
            staticRelinkVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])),
                             juce::File(juce::String::fromUTF8(argv[4])));
#if JUCE_WINDOWS
        else if (argc == 4 && mode == "--preset-navigation-vst3")
            presetNavigationVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])));
#endif
        else if (argc == 4 && mode == "--setup-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])));
        else if (argc == 4 && mode == "--setup-combined-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::sc55);
        else if (argc == 4 && mode == "--setup-oboe-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::oboe);
        else if (argc == 4 && mode == "--setup-la-tones-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::laTones);
        else if (argc == 4 && mode == "--setup-canvas-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::canvas);
        else if (argc == 4 && mode == "--setup-full-vst3")
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::full);
        else if (mode == "--setup-full-v2-vst3") {
            check(argc == 4, "Use --setup-full-v2-vst3 <bundle> <registered full v2 cache>");
            setupVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])), SetupBanks::fullV2);
        }
        else if (argc == 4 && mode == "--warbler-buffer-vst3")
            warblerBufferVst3(juce::File(juce::String::fromUTF8(argv[2])), juce::File(juce::String::fromUTF8(argv[3])));
        else if (argc == 3 && mode == "--warbler-detector")
            warblerDetector(juce::File(juce::String::fromUTF8(argv[2])));
        else if (argc == 5 && mode == "--setup-broken-combined-vst3")
            setupBrokenCombinedVst3(juce::File(juce::String::fromUTF8(argv[2])),
                                    juce::File(juce::String::fromUTF8(argv[3])),
                                    juce::File(juce::String::fromUTF8(argv[4])));
        else if (mode == "--setup-broken-full-v2-vst3") {
            check(argc == 6 || argc == 7, "Use --setup-broken-full-v2-vst3 <bundle> <good cache> <registered broken cache> <canvas|virtual> [recovery receipt]");
            setupBrokenFullV2Vst3(juce::File(juce::String::fromUTF8(argv[2])),
                                  juce::File(juce::String::fromUTF8(argv[3])),
                                  juce::File(juce::String::fromUTF8(argv[4])), argv[5],
                                  argc == 7 ? juce::File(juce::String::fromUTF8(argv[6])) : juce::File{});
        }
        else if (mode == "--setup-full-v2-recovery-baseline" || mode == "--setup-recovered-full-v2-vst3") {
            check(argc == 5, "Use the full v2 recovery command with <bundle> <registered good cache> <recovery receipt>");
            setupFullV2RecoveryVst3(juce::File(juce::String::fromUTF8(argv[2])),
                                    juce::File(juce::String::fromUTF8(argv[3])),
                                    juce::File(juce::String::fromUTF8(argv[4])),
                                    mode == "--setup-full-v2-recovery-baseline");
        }
        else if (argc == 5 && mode == "--generated-vst3")
            generatedVst3(juce::File(juce::String::fromUTF8(argv[2])),
                          juce::File(juce::String::fromUTF8(argv[3])),
                          juce::File(juce::String::fromUTF8(argv[4])));
        else if (argc == 3 && mode == "--portable-media")
            portableMedia(juce::File(juce::String::fromUTF8(argv[2])));
        else if ((argc == 2 || argc == 3) && mode == "--factory-bank")
            factoryBank(argc == 3 ? juce::File(juce::String::fromUTF8(argv[2])) : juce::File{});
        else
            direct();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> arguments;
    arguments.reserve(size_t(argc));
    for (int i = 0; i < argc; ++i) arguments.push_back(juce::String(argv[i]).toStdString());
    std::vector<const char*> utf8;
    utf8.reserve(arguments.size());
    for (const auto& argument : arguments) utf8.push_back(argument.c_str());
    return run(argc, utf8.data());
}
#else
int main(int argc, char** argv) { return run(argc, argv); }
#endif
