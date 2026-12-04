// Included by SmokeTests.cpp to exercise the actual processor/editor path.
#include "PatchBrowserModel.h"
#include "DesignerEffects.h"
#include "EffectRackPresentation.h"
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace {
static_assert(qnd::Processor::midiTargetMasterGain() == 120);
static_assert(qnd::Processor::midiTargetMasterAmount(0) == 121);
static_assert(qnd::Processor::midiTargetMasterType(0) == 125);
static_assert(qnd::Processor::midiTargetLayerMute(0) == 129);
static_assert(qnd::Processor::midiTargetLayerSolo(0) == 137);
static_assert(qnd::Processor::midiTargetLayerVelocity(0) == 145);
static_assert(qnd::Processor::midiTargetLayerPolarity(0) == 153);
static_assert(qnd::Processor::midiTargetShimmerBase == 161);
static_assert(qnd::Processor::midiTargetLayerRackBase == 197);
static_assert(qnd::Processor::midiTargetMasterRackBase == 725);
static_assert(qnd::Processor::midiTargetLegacyCount == 761);
static_assert(qnd::Processor::midiTargetPreOctaverCount == 801 && qnd::Processor::midiTargetPreChorusReturnCount == 825 && qnd::Processor::midiTargetPreLimiterCount == 833 && qnd::Processor::midiTargetMasterAmp() == 834);
void pumpPerformanceWindow() {
#if JUCE_WINDOWS
    const auto until=juce::Time::getMillisecondCounter()+40;
    do {
        MSG message{};
        while(PeekMessage(&message,nullptr,0,0,PM_REMOVE)) {TranslateMessage(&message);DispatchMessage(&message);}
        juce::Thread::sleep(1);
    } while(juce::Time::getMillisecondCounter()<until);
#endif
}
juce::Component* performanceControl(juce::Component& parent,const juce::String& id) {
    return uiControl(parent,id);
}
juce::String performanceDetails(juce::Component& editor,const juce::String& buttonId="layer.selected.shape.details") {
    auto* button=dynamic_cast<juce::TextButton*>(performanceControl(editor,buttonId));
    require(button&&button->isEnabled()&&button->getWantsKeyboardFocus(),"Details action unavailable to keyboard users");
    button->onClick();
    auto* panel=performanceControl(editor,"details.panel");
    auto* body=dynamic_cast<juce::TextEditor*>(performanceControl(editor,"details.content"));
    auto* close=dynamic_cast<juce::TextButton*>(performanceControl(editor,"details.close"));
    require(panel&&panel->isVisible()&&body&&body->isReadOnly()&&close,"Read-only Details did not open");
    const auto result=body->getText();close->onClick();
    require(!panel->isVisible(),"Details Close failed");return result;
}
juce::MouseEvent performanceMouse(juce::Component& c,juce::Point<float> position,bool down=true,int modifiers=0) {
    const auto now=juce::Time::getCurrentTime();
    return {juce::Desktop::getInstance().getMainMouseSource(),position,
        juce::ModifierKeys((down?juce::ModifierKeys::leftButtonModifier:0)|modifiers),
        1,0,0,0,0,&c,&c,now,position,now,1,false};
}
Audio performanceRender(qnd::Processor& p,int blocks,const std::function<void(int,juce::MidiBuffer&)>& input={}) {
    Audio result;juce::AudioBuffer<float> audio(2,256);juce::MidiBuffer midi;
    for(int b=0;b<blocks;++b) {
        midi.clear();if(input) input(b,midi);p.processBlock(audio,midi);
        for(int i=0;i<256;++i) for(int ch=0;ch<2;++ch) {
            const auto v=audio.getSample(ch,i);require(std::isfinite(v),"Performance produced invalid audio");
            result.samples.push_back(v);result.energy+=double(v)*v;result.peak=std::max(result.peak,std::abs(v));
        }
    }
    require(result.peak<.891251f,"Performance bypassed output protection");return result;
}
int performanceNativePatch(const qnd::Processor& p,const std::string& prefix,int program) {
    for(size_t i=0;i<p.patches().size();++i) {
        const auto& candidate=p.patches()[i];
        if(candidate.available&&candidate.id.rfind(prefix,0)==0&&candidate.program==program
            &&candidate.object==qnd::PatchObject::melodic)return int(i);
    }
    return -1;
}
#include "SelectedLayerMidiTests.h"
int performanceTests(qnd::Processor& p) {
    Suite suite;
    const int patch=findPatch(p,"GM");require(patch>=0,"GM performance fixture missing");
    auto fresh=[&] {makeDry(p,patch);p.prepareToPlay(48000,256);p.panicFromUI();performanceRender(p,1);};
    suite.test("UI wheels match timed MIDI messages on held notes",[&] {
        auto take=[&](bool ui) {fresh();return performanceRender(p,100,[&](int b,juce::MidiBuffer& midi) {
            if(b==0) midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
            if(b==12 || b==31 || b==48) {
                const int pitch=b==12?12288:b==31?4096:8192,mod=b==12?100:0;
                if(ui) {p.setPitchWheel(pitch);p.setModWheel(mod);}
                else {midi.addEvent(juce::MidiMessage::pitchWheel(1,pitch),0);midi.addEvent(juce::MidiMessage::controllerEvent(1,1,mod),0);}
            }
            if(b==70) midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        });};
        const auto midi=take(false),ui=take(true);
        require(midi.energy>1.e-5 && difference(midi,ui)<1.e-14,"UI wheel audio differs from equivalent MIDI");
    });
    suite.test("Panic discards old UI input but admits a new gesture",[&] {
        fresh();p.keyboard.noteOn(1,60,.8f);p.setPitchWheel(0);p.setModWheel(100);p.panicFromUI();
        require(performanceRender(p,20).energy==0,"Pre-Panic note replayed");
        require(!p.keyboard.isNoteOnForChannels(0xffff,60) && p.pitchWheel()==8192 && p.modWheel()==0,"Panic left UI state behind");
        p.keyboard.noteOn(1,60,.8f);p.panicFromUI();p.keyboard.noteOn(1,64,.8f);
        require(performanceRender(p,20).energy>1.e-5,"Panic discarded a later gesture");p.panicFromUI();
    });
    suite.test("UI queue overflow fails silent and recovers",[&] {
        fresh();for(int i=0;i<600;++i) {p.keyboard.noteOn(1,60,.8f);p.keyboard.noteOff(1,60,0);}
        require(performanceRender(p,20).energy==0,"Overflow replayed a partial note sequence");
        p.keyboard.noteOn(1,64,.8f);require(performanceRender(p,20).energy>1.e-5,"Queue did not recover");p.panicFromUI();
    });
    suite.test("UI release preserves the same note held on hardware",[&] {
        auto take=[&](bool ui) {fresh();return performanceRender(p,70,[&](int b,juce::MidiBuffer& midi) {
            if(b==0) midi.addEvent(juce::MidiMessage::noteOn(3,60,juce::uint8(100)),0);
            if(ui && b==10)p.keyboard.noteOn(1,60,.8f);
            if(ui && b==20)p.keyboard.noteOff(1,60,0);
            if(b==50)midi.addEvent(juce::MidiMessage::noteOff(3,60),0);
        });};
        const auto expected=take(false),overlap=take(true);
        require(difference(expected,overlap)<1.e-14,"UI gesture retriggered or released a hardware-owned note");
        require(!p.externalNoteOn(60),"Hardware note display remained on after release");
    });
    suite.test("External display, zero-velocity off and controller reset",[&] {
        fresh();const auto before=state(p);
        p.setPitchWheel(99999);p.setModWheel(-100);performanceRender(p,1);
        require(p.pitchWheel()==16383 && p.modWheel()==0,"Wheel bounds not enforced");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
            midi.addEvent(juce::MidiMessage::noteOn(16,61,juce::uint8(100)),0);
            midi.addEvent(juce::MidiMessage::pitchWheel(16,10001),17);
            midi.addEvent(juce::MidiMessage::controllerEvent(16,1,73),29);
        });
        require(p.externalNoteOn(61) && !p.keyboard.isNoteOnForChannels(0xffff,61),"Hardware display fed UI input");
        require(p.pitchWheel()==10001 && p.modWheel()==73,"Hardware wheels not reflected");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
            midi.addEvent(juce::MidiMessage::noteOn(16,61,juce::uint8(0)),0);
            midi.addEvent(juce::MidiMessage::controllerEvent(16,121,0),1);
        });
        require(!p.externalNoteOn(61) && p.pitchWheel()==8192 && p.modWheel()==0,"MIDI reset/display incorrect");
        require(state(p)==before,"Transient performance input leaked into program state");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
            midi.addEvent(juce::MidiMessage::noteOn(3,60,juce::uint8(100)),0);
            midi.addEvent(juce::MidiMessage::controllerEvent(2,123,0),1);
        });
        require(!p.externalNoteOn(60),"Omni All Notes Off left a different input owner behind");
    });
    suite.test("Pedal monitors preserve independent UI and hardware ownership",[&] {
        fresh();
        const auto cc=[&](int controller,int value) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(16,controller,value),31);
            });
        };
        for(int controller:{64,66}) {
            const auto activity=p.performancePedalActivity(controller);
            cc(controller,40);require(p.performancePedalValue(controller)==40,"Pedal monitor rounded a hardware value");
            cc(controller,40);
            require(p.performancePedalActivity(controller)-activity==2,"Repeated identical pedal CC disappeared from activity monitor");
            p.setPerformancePedal(controller,true,true);performanceRender(p,1);
            require(p.performancePedalValue(controller)==127&&p.performancePedalLatched(controller),"UI pedal did not latch");
            cc(controller,0);
            require(p.performancePedalValue(controller)==127&&p.performancePedalLatched(controller),"Hardware pedal-up canceled a UI latch");
            cc(controller,91);p.setPerformancePedal(controller,false);performanceRender(p,1);
            require(p.performancePedalValue(controller)==91&&!p.performancePedalLatched(controller),"UI pedal-up canceled a hardware hold");
            p.setPerformancePedal(controller,true);performanceRender(p,1);cc(controller,33);
            require(p.performancePedalValue(controller)==127&&!p.performancePedalLatched(controller),"Momentary UI hold lost ownership");
            p.setPerformancePedal(controller,false);performanceRender(p,1);
            require(p.performancePedalValue(controller)==33,"UI release did not restore the latest hardware value");
            cc(controller,0);
        }
        const auto activity64=p.performancePedalActivity(64),activity66=p.performancePedalActivity(66);
        for(int invalid:{-1,1,65,67,128}) {
            p.setPerformancePedal(invalid,true,true);
            require(p.performancePedalValue(invalid)==0&&p.performancePedalActivity(invalid)==0
                &&!p.performancePedalLatched(invalid),"Unsupported performance CC has pedal state");
        }
        performanceRender(p,1);
        require(p.performancePedalValue(64)==0&&p.performancePedalValue(66)==0
            &&p.performancePedalActivity(64)==activity64&&p.performancePedalActivity(66)==activity66,
            "Unsupported UI controller changed the pedal queue");
    });
    suite.test("Native pedal routing matches MIDI and releases held voices",[&] {
        const int native=performanceNativePatch(p,"roland.sc55.",16);
        require(native>=0,"SC55 sustaining organ fixture missing");
        const auto windowEnergy=[](const Audio& audio,int first,int last) {
            double energy=0;for(size_t i=size_t(first)*512;i<size_t(last)*512;++i)energy+=double(audio.samples[i])*audio.samples[i];
            return energy;
        };
        for(int controller:{64,66}) {
            const auto take=[&](bool ui,bool release) {
                makeDry(p,native);p.prepareToPlay(48000,256);p.panicFromUI();performanceRender(p,1);
                return performanceRender(p,330,[&](int b,juce::MidiBuffer& midi) {
                    if(b==0)midi.addEvent(juce::MidiMessage::noteOn(3,60,juce::uint8(100)),0);
                    if(b==12||b==20||b==130) {
                        const bool down=b!=130||!release;
                        if(ui)p.setPerformancePedal(controller,down,true);
                        else midi.addEvent(juce::MidiMessage::controllerEvent(3,controller,down?127:0),0);
                    }
                    if(b==30)midi.addEvent(juce::MidiMessage::noteOff(3,60),0);
                });
            };
            const auto midi=take(false,true),ui=take(true,true),held=take(false,false);
            require(difference(midi,ui)<1.e-12,"UI pedal differs from native MIDI at the same note timing");
            require(windowEnergy(ui,80,90)>windowEnergy(ui,10,20)*.1,"UI pedal failed to defer native note release");
            require(windowEnergy(ui,300,320)<windowEnergy(held,300,320)*1.e-4,"UI pedal-up left a native voice held");
        }
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("Pedal reset and All Notes/Sound Off keep distinct meanings",[&] {
        fresh();
        const auto cc=[&](int controller,int value=0) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi){midi.addEvent(juce::MidiMessage::controllerEvent(2,controller,value),17);});
        };
        for(int controller:{64,66}){cc(controller,80);p.setPerformancePedal(controller,true,true);}
        performanceRender(p,1);
        for(int command:{120,123}) {
            cc(command);
            require(p.performancePedalValue(64)==127&&p.performancePedalValue(66)==127
                &&p.performancePedalLatched(64)&&p.performancePedalLatched(66),"All Notes/Sound Off erased live pedal ownership");
        }
        cc(121);
        require(p.performancePedalValue(64)==0&&p.performancePedalValue(66)==0
            &&!p.performancePedalLatched(64)&&!p.performancePedalLatched(66),"CC121 left a pedal owner or latch behind");
        p.setPerformancePedal(64,true,true);p.setPerformancePedal(66,true,true);performanceRender(p,1);
        p.panicFromUI();performanceRender(p,1);
        require(p.performancePedalValue(64)==0&&p.performancePedalValue(66)==0
            &&!p.performancePedalLatched(64)&&!p.performancePedalLatched(66),"Panic left a pedal owner or latch behind");
    });
    suite.test("Pedal queue preserves Panic ordering and overflow recovery",[&] {
        fresh();p.setPerformancePedal(64,true,true);p.setPerformancePedal(66,true,true);
        p.keyboard.noteOn(1,60,.8f);p.panicFromUI();
        require(performanceRender(p,10).energy==0&&p.performancePedalValue(64)==0&&p.performancePedalValue(66)==0,
            "Panic replayed an earlier queued note/pedal");
        p.setPerformancePedal(66,true,true);p.panicFromUI();p.setPerformancePedal(64,true,true);p.keyboard.noteOn(1,64,.8f);
        require(performanceRender(p,10).energy>1.e-5&&p.performancePedalValue(64)==127&&p.performancePedalLatched(64)
            &&p.performancePedalValue(66)==0,"Panic discarded a later pedal gesture");
        p.panicFromUI();performanceRender(p,1);
        for(int i=0;i<600;++i)p.setPerformancePedal(i%2?64:66,(i%4)<2,true);
        performanceRender(p,1);
        require(p.performancePedalValue(64)==0&&p.performancePedalValue(66)==0,"Overflow replayed partial pedal ownership");
        p.setPerformancePedal(66,true,true);performanceRender(p,1);
        require(p.performancePedalValue(66)==127&&p.performancePedalLatched(66),"Pedal queue did not recover from overflow");
        p.panicFromUI();performanceRender(p,1);
        p.setPerformancePedal(64,true,true);p.panicFromUI();
        p.setPerformancePedal(66,true,true);p.keyboard.noteOn(2,64,.8f);
        p.setPitchWheel(12288);p.setModWheel(73);
        juce::AudioBuffer<float> emptyAudio(2,0);juce::MidiBuffer emptyMidi;
        p.processBlock(emptyAudio,emptyMidi);
        require(performanceRender(p,10).energy>1.e-5&&p.performancePedalValue(64)==0
            &&p.performancePedalValue(66)==127&&p.performancePedalLatched(66)
            &&p.pitchWheel()==12288&&p.modWheel()==73&&p.keyboard.isNoteOn(2,64),
            "Zero-frame host callback discarded accepted post-Panic performance gestures");
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("Pedal state is transient while live ownership survives program changes",[&] {
        fresh();const auto original=state(p);
        p.setPerformancePedal(64,true,true);p.setPerformancePedal(66,true,true);performanceRender(p,1);
        require(state(p)==original,"Live pedal state leaked into program serialization");
        qnd::Processor restored;restored.setStateInformation(original.getData(),int(original.getSize()));
        require(restored.performancePedalValue(64)==0&&restored.performancePedalValue(66)==0
            &&!restored.performancePedalLatched(64)&&!restored.performancePedalLatched(66),"Fresh restoration resurrected a transient pedal");
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-pedal-transient.qndprogram");
        require(p.saveProgram(file),"Cannot save transient pedal fixture");
        p.newProgram();require(p.loadProgram(file),"Cannot load transient pedal fixture");
        p.prepareToPlay(48000,256);performanceRender(p,1);
        require(p.performancePedalValue(64)==127&&p.performancePedalValue(66)==127
            &&p.performancePedalLatched(64)&&p.performancePedalLatched(66),"Program change erased existing live pedal ownership");
        p.setStateInformation(original.getData(),int(original.getSize()));p.prepareToPlay(48000,256);performanceRender(p,1);
        require(p.performancePedalValue(64)==127&&p.performancePedalValue(66)==127,"Plugin-state restoration erased live pedals");
        require(file.deleteFile(),"Cannot remove transient pedal fixture");p.panicFromUI();performanceRender(p,1);
    });
    suite.test("UI pedal gestures do not teach their own MIDI mappings",[&] {
        fresh();const int target=qnd::Processor::midiTargetLayerGain(0);p.clearMidiLearn(target);
        require(p.beginMidiLearn(target),"Cannot arm pedal Learn separation fixture");
        p.setPerformancePedal(64,true,true);p.setPerformancePedal(66,true);performanceRender(p,1);
        require(p.midiLearnTarget()==target&&p.midiCCForTarget(target)==-1&&std::abs(p.layer(0).gain)<.001f,
            "UI performance pedal taught a sound-control mapping");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi){midi.addEvent(juce::MidiMessage::controllerEvent(1,64,127),0);});
        require(p.midiCCForTarget(target)==64&&std::abs(p.layer(0).gain-6.0f)<.001f,"Incoming hardware pedal no longer participates in MIDI Learn");
        p.clearMidiLearn(target);p.panicFromUI();performanceRender(p,1);
    });
    suite.test("MIDI learn covers numeric targets and persists",[&] {
        fresh();
        const auto cc=[&](int number,int value) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,number,juce::uint8(value)),0);
            });
        };
        const int gainTarget=qnd::Processor::midiTargetLayerGain(0);
        require(p.beginMidiLearn(gainTarget) && p.midiLearnTarget()==gainTarget,"Gain MIDI learn did not arm");
        cc(74,127);
        require(p.midiCCForTarget(gainTarget)==74 && std::abs(p.layer(0).gain-6.0f)<.001f,"Gain MIDI learn did not apply");
        const int amountTarget=qnd::Processor::midiTargetMasterAmount(2);
        require(p.beginMidiLearn(amountTarget),"Master amount MIDI learn did not arm");cc(71,64);
        require(p.midiCCForTarget(amountTarget)==71 && std::abs(p.masterAmount(2)-64.0f/127.0f)<.001f,"Master amount MIDI learn did not apply");
        const int panTarget=qnd::Processor::midiTargetLayerPan(0);
        require(p.beginMidiLearn(panTarget),"Pan MIDI learn did not arm");cc(16,0);
        require(p.midiCCForTarget(panTarget)==16 && std::abs(p.layer(0).pan+1.0f)<.001f,"Pan MIDI learn did not apply");
        const int typeTarget=qnd::Processor::midiTargetMasterType(1);
        require(p.beginMidiLearn(typeTarget),"Master type MIDI learn did not arm");cc(19,127);
        require(p.midiCCForTarget(typeTarget)==19 && p.masterEffect(1)==qnd::Processor::masterEffectMaximum,"Master type MIDI learn did not reach the appended preset list");
        const int muteTarget=qnd::Processor::midiTargetLayerMute(0);
        require(p.beginMidiLearn(muteTarget),"Mute MIDI learn did not arm");cc(22,127);
        require(p.midiCCForTarget(muteTarget)==22 && p.layer(0).mute,"Mute MIDI learn did not apply");
        const int soloTarget=qnd::Processor::midiTargetLayerSolo(0);
        require(p.beginMidiLearn(soloTarget),"Solo MIDI learn did not arm");cc(23,127);
        require(p.midiCCForTarget(soloTarget)==23 && p.layer(0).solo,"Solo MIDI learn did not apply");
        const int velocityTarget=qnd::Processor::midiTargetLayerVelocity(0);
        require(p.beginMidiLearn(velocityTarget),"Velocity curve MIDI learn did not arm");cc(24,0);
        require(p.midiCCForTarget(velocityTarget)==24 && p.layer(0).velocityCurve < -0.9f,"Velocity curve MIDI learn did not select Extra Soft");
        cc(24,127);
        require(p.layer(0).velocityCurve > 0.9f,"Velocity curve MIDI learn did not select Extra Hard");
        auto saved=state(p);qnd::Processor restored;restored.setStateInformation(saved.getData(),int(saved.getSize()));
        require(restored.midiCCForTarget(gainTarget)==74 && restored.midiCCForTarget(amountTarget)==71
            && restored.midiCCForTarget(panTarget)==16
            && restored.midiCCForTarget(velocityTarget)==24
            && restored.layer(0).velocityCurve > 0.9f,"MIDI learn assignments did not persist");
        static_assert(qnd::Processor::midiTargetOctaverBase==801
            &&qnd::Processor::midiTargetOriginalChorusReturnBase==825
            &&qnd::Processor::midiTargetPreLimiterCount==833&&qnd::Processor::midiTargetMasterAmp()==834);
        for(int target=0;target<qnd::Processor::midiTargetCount;++target) {
            bool expected=true;
            if(target<qnd::Processor::midiMasterTargetBase){const int local=target%qnd::Processor::midiLayerTargetCount;if(local>=3+qnd::Processor::effectCount)expected=qnd::patchControlEditable(p.patchControlProfile(target/qnd::Processor::midiLayerTargetCount),size_t(local-3-qnd::Processor::effectCount));}
            if(target>=qnd::Processor::midiTargetShimmerBase&&target<qnd::Processor::midiTargetLayerRackBase){
                const int slot=(target-qnd::Processor::midiTargetShimmerBase)/qnd::shimmerControlCount;
                const int control=(target-qnd::Processor::midiTargetShimmerBase)%qnd::shimmerControlCount;
                expected=p.masterEffect(slot)==qnd::Processor::boundedShimmer
                    &&(control!=qnd::shimmerPitch||p.masterShimmerControls(slot)[0]==1);
            }
            if(target>=qnd::Processor::midiTargetLayerRackBase&&target<qnd::Processor::midiTargetMasterRackBase){const int layer=(target-qnd::Processor::midiTargetLayerRackBase)/66,control=(target-qnd::Processor::midiTargetLayerRackBase)%66;const auto s=p.layerEffectsState(layer);expected=p.layer(layer).patch>=0&&qnd::layerRackControlEditable(s,qnd::layerRackFamily(control),control);}
            if(target>=qnd::Processor::midiTargetMasterRackBase&&target<qnd::Processor::midiTargetLegacyCount){const int slot=(target-qnd::Processor::midiTargetMasterRackBase)/9,control=(target-qnd::Processor::midiTargetMasterRackBase)%9;expected=control==0||(control==1?p.masterEffect(slot)==qnd::Processor::longHall:p.masterEffect(slot)==qnd::Processor::fetCompressor);}
            if(target>=qnd::Processor::midiTargetTapeWarbleBase&&target<qnd::Processor::midiTargetPreOctaverCount){
                const int layer=(target-qnd::Processor::midiTargetTapeWarbleBase)/qnd::Processor::tapeWarbleMidiControlCount;
                const int control=(target-qnd::Processor::midiTargetTapeWarbleBase)%qnd::Processor::tapeWarbleMidiControlCount;
                expected=p.layer(layer).patch>=0&&(control<=2||p.layerEffectsState(layer).model(4)!=0);
            }
            if(target>=qnd::Processor::midiTargetOctaverBase&&target<qnd::Processor::midiTargetPreChorusReturnCount){
                const int layer=(target-qnd::Processor::midiTargetOctaverBase)/qnd::Processor::octaverMidiControlCount;
                expected=p.layer(layer).patch>=0;
            }
            if(target>=qnd::Processor::midiTargetOriginalChorusReturnBase&&target<qnd::Processor::midiTargetPreLimiterCount){
                const int layer=target-qnd::Processor::midiTargetOriginalChorusReturnBase;
                expected=p.layer(layer).patch>=0&&p.layerEffectsState(layer).model(2)==0;
            }
            if(target==qnd::Processor::midiTargetLimiter())expected=true;
            const bool armed=p.beginMidiLearn(target);const auto targetInfo=" target="+std::to_string(target);
            require(armed==expected,"MIDI edit policy disagrees with profile"+targetInfo
                +" expected="+std::to_string(expected)+" actual="+std::to_string(armed));
            require(p.midiLearnTarget()==(expected?target:-1),"MIDI arm state disagrees with policy"+targetInfo);
            p.clearMidiLearn(target);
            require(p.midiLearnTarget()==-1 && p.midiCCForTarget(target)==-1,"MIDI target could not clear"+targetInfo);
        }
    });
    suite.test("MIDI Learn stays visible until assignment or Escape",[&] {
        fresh();
        const int target=qnd::Processor::midiTargetLayerGain(0);
        p.clearMidiLearn(target);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* notice=dynamic_cast<juce::Label*>(performanceControl(*editor,"program.status"));
        require(notice&&notice->isVisible(),"MIDI Learn has no visible information strip");
        const auto waitUntil=[](const auto& ready,double timeoutMs) {
            const double deadline=juce::Time::getMillisecondCounterHiRes()+timeoutMs;
            while(!ready()&&juce::Time::getMillisecondCounterHiRes()<deadline) {
                juce::Timer::callPendingTimersSynchronously();
                juce::Thread::sleep(8);
            }
            return ready();
        };
        const auto show=[&](const juce::String& expected) {
            require(waitUntil([&]{return notice->getText()==expected;},1000.),
                "Expected MIDI Learn notice '"+expected.toStdString()+"', got '"+notice->getText().toStdString()+"'");
        };
        const auto cc=[&](int number,int value) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,number,value),0);
            });
        };
        require(p.beginMidiLearn(target),"Cannot arm MIDI Learn for information strip fixture");
        show("MIDI Learn / move a CC");
        auto* gain=dynamic_cast<juce::Slider*>(performanceControl(*editor,"layer.1.gain"));
        require(gain&&gain->isEnabled(),"MIDI Learn priority fixture has no layer Volume control");
        gain->setValue(-12.0,juce::sendNotificationSync);
        require(std::abs(p.layer(0).gain+12.f)<.001f&&notice->getText()=="MIDI Learn / move a CC",
            "A local Volume adjustment displaced the armed MIDI Learn prompt");
        struct NoticeClock final : juce::Timer {
            void timerCallback() override { ++ticks; }
            int ticks=0;
        } clock;
        clock.startTimerHz(30);
        // The previous notice expired after 48 updates, one per four 30 Hz ticks.
        require(waitUntil([&] {
            require(notice->getText()=="MIDI Learn / move a CC"&&p.midiLearnTarget()==target,
                "Armed MIDI Learn notice or target expired");
            return clock.ticks>=200;
        },12000.),"Timed out dispatching MIDI Learn notice ticks");
        clock.stopTimer();

        cc(21,127);
        show("MIDI Learn / CC 21 assigned");
        require(p.midiLearnTarget()==-1&&p.midiCCForTarget(target)==21&&std::abs(p.layer(0).gain-6.f)<.001f,
            "Learned CC did not bind and apply");
        require(p.beginMidiLearn(target),"Cannot re-arm MIDI Learn for replacement");
        show("MIDI Learn / move a CC");
        require(editor->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),"Escape did not cancel armed MIDI Learn");
        show("MIDI Learn cancelled");
        cc(25,0);
        require(p.midiLearnTarget()==-1&&p.midiCCForTarget(target)==21&&std::abs(p.layer(0).gain-6.f)<.001f,
            "A different CC changed the existing mapping or gain after cancellation");
        cc(21,0);
        require(std::abs(p.layer(0).gain+60.f)<.001f,"Escape disabled the existing CC mapping");
        p.clearMidiLearn(target);
    });
    selectedLayerMidiTests(suite, p, patch);
    suite.test("Master Type CC laws migrate and retain their learned range",[&] {
        fresh();
        for(int slot=0;slot<4;++slot)p.clearMidiLearn(qnd::Processor::midiTargetMasterType(slot));
        const auto original=state(p);
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-master-type-law.qndprogram");
        const auto cc=[&](int slot,int value) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,80+slot,value),0);
            });
        };
        const auto checkType = [&](int slot, int value, int maximum, const char* message) {
            const int requested = int(std::lround(float(value) * float(maximum) / 127.f));
            const int expected = qnd::masterEffectAvailable(requested) ? requested : p.masterEffect(slot);
            cc(slot, value);
            require(p.masterEffect(slot) == expected, message);
        };
        for(int schema:{1,2,3,4,5}) {
            auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
            require(xml!=nullptr,"Master Type legacy fixture is not XML");
            xml->setAttribute("schema",schema);
            for(int slot=0;slot<4;++slot) {
                xml->setAttribute("midi.cc."+juce::String(qnd::Processor::midiTargetMasterType(slot)),80+slot);
                auto* effect=xml->getChildElement(8+slot);
                require(effect&&effect->hasTagName("MasterEffect"),"Master Type fixture lost its slot");
                // Old schemas cannot opt into new Type law. Schema 4 without
                // a stored law also defaults safely to the legacy range.
                if(schema<4)effect->setAttribute("midiTypeMaximum",13);
                else effect->removeAttribute("midiTypeMaximum");
            }
            juce::MemoryBlock fixture;juce::AudioProcessor::copyXmlToBinary(*xml,fixture);
            p.setStateInformation(fixture.getData(),int(fixture.getSize()));p.prepareToPlay(48000,256);
            for(int slot=0;slot<4;++slot)for(int value:{0,64,127}) {
                cc(slot,value);
                require(p.masterEffect(slot)==int(std::lround(float(value)*4.f/127.f)),
                        "Legacy Type controller silently changed its range in schema "+std::to_string(schema));
            }
            const auto retained=state(p);
            const auto retainedXml=juce::AudioProcessor::getXmlFromBinary(retained.getData(),int(retained.getSize()));
            require(retainedXml&&retainedXml->getIntAttribute("schema")==5,"Migrated Type law did not save schema 5");
            for(int slot=0;slot<4;++slot)
                require(retainedXml->getChildElement(8+slot)->getIntAttribute("midiTypeMaximum")==4,
                        "Saving an old Type assignment stretched its range");
            p.setStateInformation(retained.getData(),int(retained.getSize()));p.prepareToPlay(48000,256);
            require(p.saveProgram(file),"Cannot save a migrated Type law");
            p.newProgram();require(p.loadProgram(file),"Cannot load a migrated Type law");p.prepareToPlay(48000,256);
            for(int slot=0;slot<4;++slot) {
                cc(slot,64);require(p.masterEffect(slot)==2,"Type law roundtrip changed the legacy midpoint");
                require(p.beginMidiLearn(qnd::Processor::midiTargetMasterType(slot)),"Legacy Type assignment could not be re-learned");
                for(int value:{0,64,127})
                    checkType(slot,value,qnd::Processor::masterEffectMaximum,"Fresh Type assignment changed the complete range or selected an unavailable model");
            }
            const auto extended=state(p);
            const auto extendedXml=juce::AudioProcessor::getXmlFromBinary(extended.getData(),int(extended.getSize()));
            require(extendedXml!=nullptr,"Extended Type law is not XML");
            for(int slot=0;slot<4;++slot)
                require(extendedXml->getChildElement(8+slot)->getIntAttribute("midiTypeMaximum")==qnd::Processor::masterEffectMaximum,
                        "Fresh Type assignment did not store its exact maximum");
            p.setStateInformation(extended.getData(),int(extended.getSize()));p.prepareToPlay(48000,256);
            require(p.saveProgram(file),"Cannot save a fresh Type law");
            p.newProgram();require(p.loadProgram(file),"Cannot load a fresh Type law");p.prepareToPlay(48000,256);
            for(int slot=0;slot<4;++slot)
                checkType(slot,64,qnd::Processor::masterEffectMaximum,"Fresh Type law lost its midpoint after restoration");
        }
        // Persist the exact learned extent, including a previous intermediate
        // list length, rather than treating every non-legacy law as current.
        for(int maximum=5;maximum<qnd::Processor::boundedShimmer;++maximum) {
            auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
            require(xml!=nullptr,"Intermediate Type law fixture is not XML");
            xml->setAttribute("midi.cc."+juce::String(qnd::Processor::midiTargetMasterType(0)),80);
            xml->getChildElement(8)->setAttribute("midiTypeMaximum",maximum);
            juce::MemoryBlock fixture;juce::AudioProcessor::copyXmlToBinary(*xml,fixture);
            p.setStateInformation(fixture.getData(),int(fixture.getSize()));p.prepareToPlay(48000,256);
            for(int value:{0,64,127})
                checkType(0,value,maximum,"An exact prior Type extent changed or selected an unavailable model");
            const auto saved=state(p);const auto stored=juce::AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
            require(stored&&stored->getChildElement(8)->getIntAttribute("midiTypeMaximum")==maximum,
                    "Saving stretched an intermediate learned Type extent");
        }
        require(file.deleteFile(),"Cannot remove Type law roundtrip fixture");
        for(int slot=0;slot<4;++slot)p.clearMidiLearn(qnd::Processor::midiTargetMasterType(slot));
    });
    suite.test("Malformed Master Type laws reject transactionally",[&] {
        fresh();p.setProgramName("Preserved Type law");
        const auto original=state(p);
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-master-type-invalid.qndprogram");
        const std::array<juce::String,8> invalidValues{"3",juce::String(qnd::Processor::masterEffectMaximum+1),"6.5","nan","inf","22oops","","-1"};
        for(int slot=0;slot<4;++slot)for(const auto& invalid:invalidValues) {
            auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
            require(xml!=nullptr,"Type law rejection fixture is not XML");
            xml->setAttribute("name","Must not restore");xml->setAttribute("masterGain",20);
            xml->getChildElement(8+slot)->setAttribute("midiTypeMaximum",invalid);
            juce::MemoryBlock malformed;juce::AudioProcessor::copyXmlToBinary(*xml,malformed);
            p.setStateInformation(malformed.getData(),int(malformed.getSize()));
            require(state(p)==original,"Malformed Type law partially changed plugin state");
            require(file.replaceWithText(xml->toString()),"Cannot write malformed Type law fixture");
            require(!p.loadProgram(file)&&state(p)==original,"Malformed Type law changed a saved program");
        }
        require(file.deleteFile(),"Cannot remove Type law rejection fixture");
    });
    suite.test("Every Canvas/PSX/Lush effect and Amount survive plugin and program state",[&] {
        fresh();
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-canvas-roundtrip.qndprogram");
        for(int first=5;first<=qnd::Processor::masterEffectMaximum;++first) {
            for(int slot=0;slot<4;++slot) {
                const int type=5+(first-5+slot)%(qnd::Processor::masterEffectMaximum-4);
                const int previous=p.masterEffect(slot);
                p.setMasterEffect(slot,type);
                if(!qnd::masterEffectAvailable(type))
                    require(p.masterEffect(slot)==previous,"Unavailable model accepted interactive selection");
                p.setMasterAmount(slot,float(first-4)*float(slot+1)/(4.f*float(qnd::Processor::masterEffectMaximum-4)));
            }
            const auto modes=state(p);
            auto xml=juce::AudioProcessor::getXmlFromBinary(modes.getData(),int(modes.getSize()));
            require(xml!=nullptr,"Master model fixture is not XML");
            bool injected=false;
            for(int slot=0;slot<4;++slot) {
                const int type=5+(first-5+slot)%(qnd::Processor::masterEffectMaximum-4);
                if(!qnd::masterEffectAvailable(type)){
                    xml->getChildElement(8+slot)->setAttribute("type",type);
                    injected=true;
                }
            }
            if(injected){
                juce::MemoryBlock fixture;juce::AudioProcessor::copyXmlToBinary(*xml,fixture);
                p.setStateInformation(fixture.getData(),int(fixture.getSize()));
            }
            for(int slot=0;slot<4;++slot)
                require(p.masterEffect(slot)==5+(first-5+slot)%(qnd::Processor::masterEffectMaximum-4),
                        "Legacy Master model failed to restore its exact saved ID");
            const ProgramSnapshot expected(p);const auto saved=state(p);
            p.newProgram();p.setStateInformation(saved.getData(),int(saved.getSize()));expected.matches(p);
            require(state(p)==saved,"Canvas state changed through plugin restoration");
            require(p.saveProgram(file),"Cannot save Canvas program");
            p.newProgram();require(p.loadProgram(file),"Cannot restore Canvas program");expected.matches(p);
            require(state(p)==saved,"Canvas state changed through program-file restoration");
        }
        require(file.deleteFile(),"Cannot remove Canvas roundtrip fixture");
    });
    suite.test("PSX Echo tail reporting follows serial slots even with a muted return",[&] {
        fresh();require(p.getTailLengthSeconds()==531,"Native tail allowance changed");
        if(!qnd::masterEffectAvailable(qnd::Processor::psxEcho)){
            const auto dry=state(p);
            auto xml=juce::AudioProcessor::getXmlFromBinary(dry.getData(),int(dry.getSize()));
            require(xml!=nullptr,"Console Echo fixture is not XML");
            xml->getChildElement(8)->setAttribute("type",qnd::Processor::psxEcho);
            xml->getChildElement(9)->setAttribute("type",qnd::Processor::psxSpace);
            juce::MemoryBlock fixture;juce::AudioProcessor::copyXmlToBinary(*xml,fixture);
            p.setStateInformation(fixture.getData(),int(fixture.getSize()));
            require(p.masterEffect(0)==qnd::Processor::psxEcho&&p.masterEffect(1)==qnd::Processor::psxSpace,
                    "Uncompiled Console models failed to retain their identity");
            require(p.getTailLengthSeconds()==531,"Uncompiled Console models advertised a DSP tail");
            return;
        }
        p.setMasterEffect(0,qnd::Processor::psxEcho);p.setMasterAmount(0,0);
        require(p.getTailLengthSeconds()==1731,"Muted PSX Echo lost its long-tail allowance");
        p.setMasterEffect(1,qnd::Processor::psxEcho);p.setMasterEffect(2,qnd::Processor::psxSpace);
        require(p.getTailLengthSeconds()==2961,"Serial PSX tail allowances did not accumulate");
        p.setMasterEffect(0,qnd::Processor::off);p.setMasterEffect(1,qnd::Processor::off);
        require(p.getTailLengthSeconds()==561,"Off retained an obsolete PSX Echo tail allowance");
    });
    suite.test("AMP and Volume ranges and fresh MIDI Learn survive program restoration",[&] {
        fresh();
        const int volumeTarget=qnd::Processor::midiTargetMasterGain();
        const int ampTarget=qnd::Processor::midiTargetMasterAmp();
        p.clearMidiLearn(volumeTarget);
        p.clearMidiLearn(ampTarget);
        p.setMasterGain(999);
        require(p.masterGain()==20.f,"Preserved Master boost is not bounded at +20 dB");
        p.setMasterGain(-999);
        require(p.masterGain()==-132.f,"Master Volume floor is not bounded at -132 dB");
        p.setMasterAmp(-999);
        require(p.masterAmp()==0.f,"Master AMP lower bound is not unity");
        p.setMasterAmp(999);
        require(p.masterAmp()==48.f,"Master AMP upper bound is not +48 dB");
        p.newProgram();
        require(p.masterGain()==-24.f&&p.masterAmp()==24.f,"New did not initialise the Master trim pair");
        require(p.assignPatch(0,patch),"Cannot prepare Master trim fixture");
        p.prepareToPlay(48000,256);
        const auto cc=[](qnd::Processor& processor,int number,int value) {
            performanceRender(processor,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,number,value),0);
            });
        };
        require(p.beginMidiLearn(volumeTarget),"Master Volume MIDI Learn did not arm");
        cc(p,21,127);
        require(p.midiCCForTarget(volumeTarget)==21&&p.masterGain()==0.f&&p.masterAmp()==24.f,
                "Fresh Volume mapping does not stop at unity independently of AMP");
        cc(p,21,64);
        const float midpoint=-132.f+132.f*64.f/127.f;
        require(std::abs(p.masterGain()-midpoint)<.001f,"Fresh Volume mapping has the wrong midpoint");
        cc(p,21,0);
        require(p.masterGain()==-132.f,"Fresh Volume mapping lost mute");
        require(p.beginMidiLearn(ampTarget),"Master AMP MIDI Learn did not arm");
        cc(p,22,127);
        require(p.midiCCForTarget(ampTarget)==22&&p.masterAmp()==48.f&&p.masterGain()==-132.f,
                "AMP mapping does not reach +48 dB independently of Volume");
        cc(p,22,0);
        require(p.masterAmp()==0.f,"AMP mapping does not return to unity");
        cc(p,22,64);
        const auto learnedAmp=p.masterAmp();
        require(std::abs(learnedAmp-48.f*64.f/127.f)<.001f,"AMP mapping has the wrong midpoint");
        const auto saved=state(p);
        auto xml=juce::AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
        require(xml&&xml->getIntAttribute("masterTrimVersion")==1
                &&std::abs(xml->getDoubleAttribute("masterAmpDb")-learnedAmp)<.001,
                "Plugin state does not carry the Master trim extension");
        qnd::Processor restored;
        restored.setStateInformation(saved.getData(),int(saved.getSize()));
        require(restored.masterGain()==-132.f&&restored.masterAmp()==learnedAmp
                &&restored.midiCCForTarget(volumeTarget)==21&&restored.midiCCForTarget(ampTarget)==22,
                "Plugin state lost Master trims or their learned controllers");
        restored.prepareToPlay(48000,256);
        cc(restored,21,64);
        require(std::abs(restored.masterGain()-midpoint)<.001f,
                "Plugin restoration lost the fresh Volume mapping law");
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-master-trim.qndprogram");
        require(p.saveProgram(file),"Cannot save Master trim program");
        p.newProgram();
        require(p.loadProgram(file)&&p.masterGain()==-132.f&&p.masterAmp()==learnedAmp,
                "Program file lost the Master trims");
        p.prepareToPlay(48000,256);cc(p,22,127);cc(p,21,64);
        require(p.masterAmp()==48.f&&std::abs(p.masterGain()-midpoint)<.001f,
                "Program file restoration lost the fresh Master mapping laws");
        p.clearMidiLearn(volumeTarget);
        p.clearMidiLearn(ampTarget);
        require(file.deleteFile(),"Cannot remove Master trim fixture");
    });
    suite.test("Legacy Master MIDI laws retain their ranges until re-learning",[&] {
        fresh();
        const int target=qnd::Processor::midiTargetMasterGain();
        p.clearMidiLearn(target);
        p.clearMidiLearn(qnd::Processor::midiTargetMasterAmp());
        const auto original=state(p);
        auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
        require(xml!=nullptr,"Legacy Master fixture is not XML");
        xml->removeAttribute("masterGainMidiMaximum");
        xml->setAttribute("masterGain",0);
        xml->setAttribute("midi.cc."+juce::String(target),21);
        const auto cc=[&](int value) {
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,21,value),0);
            });
        };
        for(int schema:{1,2,3}) {
            xml->setAttribute("schema",schema);
            juce::MemoryBlock legacy;juce::AudioProcessor::copyXmlToBinary(*xml,legacy);
            p.setStateInformation(legacy.getData(),int(legacy.getSize()));p.prepareToPlay(48000,256);
            require(p.midiCCForTarget(target)==21&&p.masterAmp()==0.f,
                    "Legacy Master controller assignment or unity AMP was lost");
            cc(127);
            require(std::abs(p.masterGain()-6.0f)<.001f,"Legacy Master controller was silently made louder");
            cc(64);
            require(std::abs(p.masterGain()-(-60.0f+66.0f*64.0f/127.0f))<.001f,
                    "Legacy Master mid-controller gain changed");
            cc(0);
            require(std::abs(p.masterGain()+60.0f)<.001f,"Legacy Master attenuation changed");
            const auto retained=state(p);
            auto retainedXml=juce::AudioProcessor::getXmlFromBinary(retained.getData(),int(retained.getSize()));
            require(retainedXml&&retainedXml->getDoubleAttribute("masterGainMidiMaximum")==6.0,
                    "Saving legacy Master state did not retain its controller law");
            p.setStateInformation(retained.getData(),int(retained.getSize()));p.prepareToPlay(48000,256);cc(64);
            require(std::abs(p.masterGain()-(-60.0f+66.0f*64.0f/127.0f))<.001f,
                    "Roundtrip changed legacy Master controller gain");
        }
        xml->setAttribute("schema",5);
        xml->setAttribute("masterGain",20);
        xml->setAttribute("masterGainMidiMaximum",20);
        juce::MemoryBlock extended;
        juce::AudioProcessor::copyXmlToBinary(*xml,extended);
        p.setStateInformation(extended.getData(),int(extended.getSize()));p.prepareToPlay(48000,256);
        require(p.masterGain()==20.f&&p.masterAmp()==0.f,"Legacy +20 dB boost did not restore unchanged");
        cc(64);
        require(std::abs(p.masterGain()-(-60.f+80.f*64.f/127.f))<.001f,
                "Legacy extended Master range changed after restoration");
        require(p.beginMidiLearn(target),"Legacy Master could not be re-learned");cc(127);
        require(p.masterGain()==0.f,"Re-learning did not opt into unity-limited Volume");
        p.clearMidiLearn(target);
    });
    suite.test("Master trims preserve unity and mute exactly before LIM",[&] {
        const auto take=[&](float volume,float amp,bool limiterOn) {
            fresh();
            p.setLayerGain(0,-18.f);
            p.setMasterGain(volume);
            p.setMasterAmp(amp);
            p.setOutputLimiterEnabled(limiterOn);
            p.prepareToPlay(48000,256);
            return performanceRender(p,32,[](int block,juce::MidiBuffer& midi) {
                if(block==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
            });
        };
        for(const bool limiterOn:{false,true}) {
            const auto legacy=take(0.f,0.f,limiterOn);
            const auto paired=take(-24.f,24.f,limiterOn);
            require(legacy.energy>1.e-9&&difference(legacy,paired)<=legacy.energy*1.e-12,
                    "Compensated Master defaults changed the unity signal");
            require(take(-132.f,48.f,limiterOn).energy==0.0,
                    "AMP escaped Master mute");
            if (!limiterOn) {
                const auto boosted = take(-24.f,30.f,false);
                require(std::abs(boosted.energy / paired.energy - std::pow(10., .6)) < .0001
                        && p.limitingDb() == 0.f, "Bypassed LIM changed AMP gain");
            }
        }
        const auto low=take(-131.f,0.f,false);
        require(low.energy>0.0&&low.peak<1.e-6f,"Finite quiet-zone attenuation was muted or boosted");
        p.setMasterGain(0.f);
        auto recovered=performanceRender(p,32,[](int block,juce::MidiBuffer& midi) {
            if(block==0)midi.addEvent(juce::MidiMessage::noteOn(1,64,juce::uint8(100)),0);
        });
        require(recovered.energy>1.e-9,"Quiet-zone attenuation did not recover");
    });
    suite.test("Master AMP drives active LIM and live mute recovers",[&] {
        const auto chord = [](int block, juce::MidiBuffer& midi) {
            if (block == 0)
                for (const auto note : {48, 55, 60, 64, 67, 72, 76})
                    midi.addEvent(juce::MidiMessage::noteOn(1, note, juce::uint8(127)), 0);
        };
        const auto take = [&](float volume, float amp) {
            fresh();
            p.setMasterGain(volume);
            p.setMasterAmp(amp);
            p.prepareToPlay(48000, 256);
            return performanceRender(p, 60, chord);
        };
        const auto volumeBoost = take(20.f, 0.f);
        const auto ampBoost = take(0.f, 20.f);
        require(volumeBoost.energy > 1.e-5 && p.limitingDb() > .5f
                && difference(ampBoost, volumeBoost) == 0.0,
                "AMP did not match equivalent Volume gain through active LIM");
        p.setMasterGain(qnd::Processor::masterGainMinimumDb);
        // Let the trim transition and the existing lookahead/filter history settle.
        performanceRender(p, 128);
        require(performanceRender(p, 4).energy < 1.e-32 && p.limitingDb() < .01f
                && p.externalNoteOn(60), "Live mute leaked signal or stopped held voices");
        p.setMasterGain(qnd::Processor::masterGainDefaultDb);
        require(performanceRender(p, 40, [](int block, juce::MidiBuffer& midi) {
            if (block == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 62, juce::uint8(100)), 0);
        }).energy > 1.e-5, "Unmute did not recover output from a hot LIM state");
    });
    suite.test("Malformed Master controller laws reject without changing a program",[&] {
        fresh();p.setProgramName("Preserved Master law");
        const auto original=state(p);
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-master-law-invalid.qndprogram");
        for(const auto* invalid:{"7","19.5","21","-60","nan","inf","20oops",""}) {
            auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
            require(xml!=nullptr,"Master law rejection fixture is not XML");
            xml->setAttribute("name","Must not restore");xml->setAttribute("masterGain",20);
            xml->setAttribute("masterGainMidiMaximum",invalid);
            juce::MemoryBlock malformed;juce::AudioProcessor::copyXmlToBinary(*xml,malformed);
            p.setStateInformation(malformed.getData(),int(malformed.getSize()));
            require(state(p)==original,"Malformed Master law partially changed plugin state");
            require(file.replaceWithText(xml->toString()),"Cannot write invalid Master law fixture");
            require(!p.loadProgram(file)&&state(p)==original,"Malformed Master law changed a saved program");
        }
        for(const auto* invalid:{"-1","48.1","nan","inf","24oops",""}) {
            auto xml=juce::AudioProcessor::getXmlFromBinary(original.getData(),int(original.getSize()));
            require(xml!=nullptr,"Master AMP rejection fixture is not XML");
            xml->setAttribute("masterTrimVersion",1);
            xml->setAttribute("masterAmpDb",invalid);
            xml->setAttribute("name","Must not restore");
            require(file.replaceWithText(xml->toString()),"Cannot write invalid AMP fixture");
            require(!p.loadProgram(file)&&state(p)==original,"Malformed AMP changed a saved program");
        }
        require(file.deleteFile(),"Cannot remove Master law rejection fixture");
    });
    suite.test("Layer velocity curves are per-layer, stateful and source-safe",[&] {
        fresh();
        const auto original = performanceRender(p,80,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(40)),0);
            if(b==45)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        });
        fresh();p.setLayerVelocityCurve(0,-1.0f);
        const auto soft = performanceRender(p,80,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(40)),0);
            if(b==45)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        });
        fresh();p.setLayerVelocityCurve(0,1.0f);
        const auto hard = performanceRender(p,80,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(40)),0);
            if(b==45)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        });
        require(soft.energy>original.energy*1.5,"Soft velocity curve did not make low notes more useful");
        require(hard.energy<original.energy*.8,"Hard velocity curve did not reduce low-note energy");
        const auto saved=state(p);qnd::Processor restored;restored.setStateInformation(saved.getData(),int(saved.getSize()));
        require(std::abs(restored.layer(0).velocityCurve-1.0f)<.001f,"Velocity curve did not persist in program state");
        require(p.assignPatch(1,patch),"Could not prepare second velocity layer");
        p.setLayerVelocityCurve(1,-1.0f);p.moveLayer(1,0);
        require(p.layer(0).velocityCurve < -0.9f && p.layer(1).velocityCurve > 0.9f,"Moving layers lost independent velocity curves");
        int other=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&int(i)!=p.layer(0).patch){other=int(i);break;}
        require(other>=0&&p.assignPatch(0,other),"Could not prepare patch-change velocity reset");
        require(std::abs(p.layer(0).velocityCurve)<.001f,"Loading a different patch retained its velocity edit");
    });
    suite.test("New layers inherit current wheel positions",[&] {
        auto take=[&](bool resend) {fresh();p.setPitchWheel(12288);p.setModWheel(73);performanceRender(p,1);
            require(p.assignPatch(1,patch),"Cannot layer wheel fixture");
            return performanceRender(p,40,[&](int b,juce::MidiBuffer& midi) {
                if(b==0) {
                    if(resend) {p.setPitchWheel(12288);p.setModWheel(73);}
                    midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
                }
            });};
        const auto inherited=take(false),explicitlySet=take(true);
        require(difference(inherited,explicitlySet)<1.e-14,"Loading a layer lost wheel state");
    });
    suite.test("New and returning layers inherit a live Sustain before their first note",[&] {
        const int native=performanceNativePatch(p,"roland.sc55.",16);
        require(native>=0,"SC55 layer pedal fixture missing");
        for(bool returning:{false,true}) {
            const auto take=[&](bool resend) {
                makeDry(p,native);p.prepareToPlay(48000,256);p.panicFromUI();performanceRender(p,1);
                if(returning) {
                    require(p.assignPatch(1,native),"Cannot prepare returning pedal layer");
                    p.setLayerMute(1,true);performanceRender(p,1);
                }
                p.setPerformancePedal(64,true,true);performanceRender(p,1);
                if(returning)p.setLayerMute(1,false);
                else require(p.assignPatch(1,native),"Cannot add pedal inheritance layer");
                p.setLayerMute(0,true);
                return performanceRender(p,180,[&](int b,juce::MidiBuffer& midi) {
                    if(b==0) {
                        if(resend)p.setPerformancePedal(64,true,true);
                        midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
                    }
                    if(b==20)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
                    if(b==120)p.setPerformancePedal(64,false);
                });
            };
            const auto inherited=take(false),explicitlySet=take(true);
            require(inherited.energy>1.e-5&&difference(inherited,explicitlySet)<1.e-12,
                "Newly audible layer lost the current Sustain controller");
        }
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("Sostenuto inherited by an empty layer never captures later notes",[&] {
        const int native=performanceNativePatch(p,"roland.sc55.",16);
        require(native>=0,"SC55 empty Sostenuto fixture missing");
        const auto take=[&](bool pedal) {
            makeDry(p,native);p.prepareToPlay(48000,256);p.panicFromUI();performanceRender(p,1);
            if(pedal)p.setPerformancePedal(66,true,true);
            performanceRender(p,1);require(p.assignPatch(1,native),"Cannot prepare empty Sostenuto layer");
            p.setLayerMute(0,true);
            return performanceRender(p,240,[&](int b,juce::MidiBuffer& midi) {
                if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
                if(b==12&&pedal)p.setPerformancePedal(66,true,true);
                if(b==20)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
            });
        };
        const auto original=take(false),pedal=take(true);
        require(original.energy>1.e-5&&difference(original,pedal)<1.e-12,
            "Inherited or repeated Sostenuto-down captured a voice created after its onset");
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("Init naming, New and custom program restoration",[&] {
        qnd::Processor initial;
        require(initial.programName()=="Init","A fresh processor does not start with Init");
        fresh();
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* name=dynamic_cast<juce::TextEditor*>(performanceControl(*editor,"program.name"));
        auto* newProgram=dynamic_cast<juce::Button*>(performanceControl(*editor,"program.new"));
        require(name&&newProgram&&name->getText()=="Init","Default program field is not Init");
        require(name->getJustificationType()==juce::Justification::centred,"Program name is not centred horizontally and vertically");
        const auto custom=juce::String::fromUTF8("Archives · layered café");
        p.setProgramName(custom);
        const auto saved=state(p);
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("qnd-redesign-name.qndprogram");
        require(p.saveProgram(file),"Cannot save named redesign fixture");
        newProgram->onClick();
        require(p.programName()=="Init"&&name->getText()=="Init","New does not restore Init in processor and field");
        p.setStateInformation(saved.getData(),int(saved.getSize()));
        require(p.programName()==custom,"Plugin state lost a custom program name");
        p.newProgram();
        require(p.loadProgram(file)&&p.programName()==custom,"Program file lost a custom name");
        const auto refreshDeadline=juce::Time::getMillisecondCounter()+500;
        while(name->getText()!=custom&&juce::Time::getMillisecondCounter()<refreshDeadline)
            pumpPerformanceWindow();
        require(name->getText()==custom,"Program field did not show the restored custom name");
        require(file.deleteFile(),"Cannot remove named redesign fixture");
        p.setProgramName(" \t\r\n");
        require(p.programName()=="Init","An empty program name does not fall back to Init");
        auto emptyName=juce::AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize()));
        require(emptyName!=nullptr,"Named program state is not XML");
        emptyName->setAttribute("name"," ");
        juce::MemoryBlock emptyBytes;juce::AudioProcessor::copyXmlToBinary(*emptyName,emptyBytes);
        p.setStateInformation(emptyBytes.getData(),int(emptyBytes.getSize()));
        require(p.programName()=="Init","Restoring an empty stored name does not fall back to Init");
        emptyName->removeAttribute("name");
        juce::AudioProcessor::copyXmlToBinary(*emptyName,emptyBytes);
        p.setStateInformation(emptyBytes.getData(),int(emptyBytes.getSize()));
        require(p.programName()=="Init","A legacy program without a name does not fall back to Init");
    });
    suite.test("Primary browser preserves useful filtering and bank identity",[&] {
        fresh();std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* source=dynamic_cast<juce::ComboBox*>(performanceControl(*editor,"browser.source"));
        auto* family=dynamic_cast<juce::ComboBox*>(performanceControl(*editor,"browser.family"));
        auto* search=dynamic_cast<juce::TextEditor*>(performanceControl(*editor,"browser.search"));
        auto* browser=dynamic_cast<juce::ListBox*>(performanceControl(*editor,"browser.results"));
        require(source&&family&&search&&browser&&browser->getModel(),"Primary browser controls missing");
        require(performanceControl(*editor,"browser.bank")==nullptr,"Bank selector still occupies the primary browser");
        const auto& fixture=p.patches()[size_t(patch)];
        const auto selectText=[](juce::ComboBox& box,const juce::String& text) {
            for(int item=0;item<box.getNumItems();++item) if(box.getItemText(item)==text) {
                box.setSelectedId(box.getItemId(item),juce::sendNotificationSync);return true;
            }
            return false;
        };
        const qnd::PatchBrowserModel presentation(p.patches());
        const int normalCount=int(presentation.visiblePatchIndices({},{},{},false).size());
        require(browser->getModel()->getNumRows()==normalCount&&normalCount<int(p.patches().size()),"Unfiltered browser does not group verified compatibility addresses");
        const auto fixtureBank=presentation.bankForExact(patch);
        const auto fixtureBankName=presentation.bankDisplayNameForExact(patch);
        require(selectText(*source,juce::String(fixtureBankName)),"Bank facet lost its public label");
        const auto sourceCount=int(presentation.visiblePatchIndices(fixtureBank,{},{},false).size());
        require(browser->getModel()->getNumRows()==sourceCount&&sourceCount>0,"Source filtering lost catalog matches");
        require(selectText(*family,juce::String(fixture.category)),"Family facet lost its source-specific fixture");
        const auto familyCount=int(presentation.visiblePatchIndices(fixtureBank,fixture.category,{},false).size());
        require(browser->getModel()->getNumRows()==familyCount&&familyCount>0,"Family filtering lost catalog matches");
        search->setText("__no_qnd_patch_match__",true);pumpPerformanceWindow();
        require(browser->getModel()->getNumRows()==0,"Search did not exclude unrelated patches");
        search->setText(juce::String(fixture.bankLabel),true);pumpPerformanceWindow();
        require(browser->getModel()->getNumRows()>0,"Bank identity is no longer searchable");
        const auto hover=browser->getModel()->getTooltipForRow(0);
        require(hover.contains(juce::String(fixtureBankName))&&!hover.contains(juce::String(fixture.source))
                &&!hover.contains("Mapping:"),"Browser hover lost its public sound identity");
        browser->selectRow(0);
        const auto details=performanceDetails(*editor,"browser.details");
        require(details.contains(juce::String(fixture.source))&&details.contains(juce::String(fixture.bankLabel)),"Patch Details lost source or bank identity");
        search->setText({},true);pumpPerformanceWindow();
        source->setSelectedId(1,juce::sendNotificationSync);
        require(family->getSelectedId()==1&&browser->getModel()->getNumRows()==normalCount,"Resetting Bank did not restore the grouped browser");
        auto* object=dynamic_cast<juce::ComboBox*>(performanceControl(*editor,"browser.object"));
        require(object==nullptr,"Type selector still occupies the primary browser");
        require(selectText(*family,"Drum Kits"),"Missing Drum Kits family option");
        const auto kits=int(std::count_if(p.patches().begin(),p.patches().end(),[](const auto& candidate){return candidate.object==qnd::PatchObject::drumKit;}));
        require(kits==160 && browser->getModel()->getNumRows()==kits,"Drum Kits family mixed melodic objects");
        for(const auto& candidate:p.patches())
            require((candidate.category=="Drum Kits")== (candidate.object==qnd::PatchObject::drumKit),"Kit family lost explicit object identity");
        require(std::count_if(p.patches().begin(),p.patches().end(),[](const auto& candidate){return candidate.category=="Melodic Percussion"&&candidate.object==qnd::PatchObject::melodic;})==430,"Authored percussion families lost individual tones");
        require(std::none_of(p.patches().begin(),p.patches().end(),[](const auto& candidate){return candidate.category=="Percussive"||candidate.category=="Percussion";}),"Legacy percussion family bypasses the unified choice");
        editor->setSize(1340,940);pumpPerformanceWindow();
        saveSnapshot(*editor,juce::File::getCurrentWorkingDirectory().getChildFile("qnd-drum-family-1340.png"));
        require(selectText(*source,"Virtual Bank"),"Missing Virtual Bank");
        const int vscKits=int(presentation.visiblePatchIndices("VSC32","Drum Kits",{},false).size());
        require(selectText(*family,"Drum Kits") && browser->getModel()->getNumRows()==vscKits&&vscKits==51,"Bank/Family filtering lost exact native kits");
        require(selectText(*family,"Melodic Percussion"),"Missing Melodic Percussion family option");
        const auto percussion=int(presentation.visiblePatchIndices("VSC32","Melodic Percussion",{},false).size());
        require(percussion>0 && browser->getModel()->getNumRows()==percussion,"Melodic Percussion family includes kits or loses tones");
        saveSnapshot(*editor,juce::File::getCurrentWorkingDirectory().getChildFile("qnd-melodic-percussion-family-1340.png"));
        require(selectText(*family,"Chromatic Percussion"),"Chromatic Percussion lost its separate family");
        source->setSelectedId(1,juce::sendNotificationSync);
        require(family->getSelectedId()==1&&browser->getModel()->getNumRows()==normalCount,"Resetting Bank retained a percussion family restriction");
    });
    suite.test("Output VU follows delivered audio and remains transient",[&] {
        fresh();qnd::OutputMeter observed;observed.prepare(48000);
        const auto observe=[&](const Audio& actual) {
            std::vector<float> left,right;left.reserve(actual.samples.size()/2);right.reserve(actual.samples.size()/2);
            for(size_t sample=0;sample<actual.samples.size();sample+=2) {left.push_back(actual.samples[sample]);right.push_back(actual.samples[sample+1]);}
            observed.process(left,right);
            require(std::abs(p.outputVuDb()-observed.dbFS())<.0001f,"Processor VU differs from the delivered post-protection buffers");
        };
        observe(performanceRender(p,100));
        require(std::isfinite(p.outputVuDb())&&p.outputVuDb()<=-80,"VU shows signal during silence");
        const auto silentState=state(p);
        observe(performanceRender(p,180,[&](int b,juce::MidiBuffer& midi) {
            if(b==0) {midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);midi.addEvent(juce::MidiMessage::noteOn(1,67,juce::uint8(100)),0);}
        }));
        const auto playing=p.outputVuDb();
        require(std::isfinite(playing)&&playing>-80&&playing<0,"VU did not show safe delivered audio");
        require(state(p)==silentState,"Meter measurements leaked into program state");
        p.setMasterGain(-12);observe(performanceRender(p,220));
        require(p.outputVuDb()<playing-6,"VU does not follow delivered output gain");
        p.panicFromUI();observed.reset();observe(performanceRender(p,1));
        require(p.outputVuDb()<=-80,"Panic left a stale audible VU level");
        p.setStateInformation(silentState.getData(),int(silentState.getSize()));
        require(p.outputVuDb()<=-80,"Program restoration revived a saved meter reading");
        performanceRender(p,100,[&](int b,juce::MidiBuffer& midi){if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);});
        require(p.outputVuDb()>-80,"Restored program does not drive the meter");
        p.prepareToPlay(44100,256);
        require(p.outputVuDb()<=-80,"Preparing a new audio rate left a stale meter reading");
        performanceRender(p,100,[&](int b,juce::MidiBuffer& midi){if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);});
        require(p.outputVuDb()>-80,"Reprepared program does not drive the meter");
        p.panicFromUI();juce::AudioBuffer<float> empty(2,0);juce::MidiBuffer noEvents;p.processBlock(empty,noEvents);
        require(p.outputVuDb()<=-80,"Panic on a zero-sample callback left a stale reading");
        performanceRender(p,100,[&](int b,juce::MidiBuffer& midi){if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);});
        p.releaseResources();
        require(p.outputVuDb()<=-80,"Releasing resources left a stale meter reading");
    });
    suite.test("Limiter peak survives UI polling gaps and resets with audio lifecycle",[&] {
        const auto burst=[&] {
            fresh();p.setMasterGain(20);
            const auto before=state(p);
            performanceRender(p,60,[&](int b,juce::MidiBuffer& midi) {
                if(b==0)for(int note:{48,55,60,64,67,72,76})
                    midi.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8(127)),0);
            });
            require(p.limitingDb() > .5f,"Boosted chord did not exercise protection feedback");
            require(state(p)==before,"Playing or measuring protection leaked into program state");
        };
        burst();p.setMasterGain(-60);
        performanceRender(p,180,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)midi.addEvent(juce::MidiMessage::allNotesOff(1),0);
        });
        require(p.limitingDb()<.05f,"Quiet follow-up did not allow protection to recover");
        const float held=p.takeLimitingPeakDb();
        require(held > .5f,"Short limiting event disappeared before the GUI could read it");
        require(p.takeLimitingPeakDb()==0,"Reading the limiter peak did not consume it");
        const float heldSamplePeak=p.takeOutputPeak();
        require(heldSamplePeak>.1f&&heldSamplePeak<.891251f&&heldSamplePeak>p.outputPeak()*100,
                "Output sample peak disappeared before the GUI could read it");
        require(p.takeOutputPeak()==0,"Reading the output sample peak did not consume it");
        burst();const auto playingState=state(p);
        p.setStateInformation(playingState.getData(),int(playingState.getSize()));
        require(p.takeLimitingPeakDb()==0,"Program restoration revived transient gain reduction");
        require(p.takeOutputPeak()==0,"Program restoration revived a transient output peak");
        burst();p.prepareToPlay(44100,256);
        require(p.takeLimitingPeakDb()==0,"Preparing audio left a stale limiter peak");
        require(p.takeOutputPeak()==0,"Preparing audio left a stale output peak");
        burst();p.panicFromUI();
        require(p.takeLimitingPeakDb()==0,"Panic left a stale limiter peak");
        require(p.takeOutputPeak()==0,"Panic left a stale output peak");
        burst();p.releaseResources();
        require(p.takeLimitingPeakDb()==0,"Releasing resources left a stale limiter peak");
        require(p.takeOutputPeak()==0,"Releasing resources left a stale output peak");
    });
    suite.test("Console live GR recovers independently of retained event history",[&] {
        fresh();p.setMasterGain(20);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* reduction=dynamic_cast<juce::Label*>(performanceControl(*editor,"output.reduction"));
        auto* meter=performanceControl(*editor,"output.vu");
        require(reduction&&meter,"Master protection readout is missing");
        performanceRender(p,60,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)for(int note:{48,55,60,64,67,72,76})
                midi.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8(127)),0);
        });
        const auto activeDeadline=juce::Time::getMillisecondCounter()+500;
        while(float(meter->getProperties()["meter.gr.live"])<=.5f
            &&juce::Time::getMillisecondCounter()<activeDeadline)pumpPerformanceWindow();
        require(float(meter->getProperties()["meter.gr.live"])>.5f,"Console live GR did not follow active protection");
        saveSnapshot(*editor,juce::File::getCurrentWorkingDirectory().getChildFile("qnd-console-active.png"));
        const float activeGr=float(meter->getProperties()["meter.gr.live"]);
        const float activeLeft=float(meter->getProperties()["meter.left.average"]);
        const float activeRight=float(meter->getProperties()["meter.right.average"]);
        meter->mouseDown(performanceMouse(*meter,meter->getLocalBounds().toFloat().getCentre(),true));
        require(float(meter->getProperties()["meter.gr.live"])==activeGr
            &&float(meter->getProperties()["meter.left.average"])==activeLeft
            &&float(meter->getProperties()["meter.right.average"])==activeRight,
            "History reset erased live signal or attenuation readings");
        require(float(meter->getProperties()["meter.gr.maximum"])==0.f,"Active click did not reset history");
        performanceRender(p,1);
        p.setMasterGain(-60);
        performanceRender(p,180,[&](int b,juce::MidiBuffer& midi) {
            if(b==0)midi.addEvent(juce::MidiMessage::allNotesOff(1),0);
        });
        require(p.limitingDb()<.05f,"Readout fixture is still actively limiting");
        const auto deadline=juce::Time::getMillisecondCounter()+500;
        while((float(meter->getProperties()["meter.gr.maximum"])<=.5f
            ||reduction->getText().fromFirstOccurrenceOf("GR ",false,false).getFloatValue()>=.05f)
            &&juce::Time::getMillisecondCounter()<deadline) pumpPerformanceWindow();
        require(reduction->getText().contains("GR ")&&reduction->getText().contains("dB")
            &&reduction->getText().fromFirstOccurrenceOf("GR ",false,false).getFloatValue()<.05f
            &&float(meter->getProperties()["meter.gr.maximum"])>.5f,
            "Console either lost a short reduction or presented retained GR as live");
        auto* tooltip=dynamic_cast<juce::SettableTooltipClient*>(meter);
        require(tooltip,"Console hover is unavailable");
        const auto meterHover=tooltip->getTooltip();
        require(meterHover.length()<=180&&meterHover.contains("L/R")
            &&(meterHover.contains("GR")||meterHover.contains("gain reduction"))&&meterHover.containsIgnoreCase("reset")
            &&!meterHover.contains("Before protection peak")&&!meterHover.contains("maximum GR")&&!meterHover.contains("Not true peak"),
            "Console hover lost its compact signal/reset meaning or exposes engineering measurements");
        const auto meterDetails=performanceDetails(*editor);
        require(meterDetails.contains("Before protection peak")&&meterDetails.contains("maximum GR")&&meterDetails.contains("Not true peak"),
            "Console Details lost measurement meaning");
        require(meterDetails.fromFirstOccurrenceOf("Before protection peak: ",false,false).getFloatValue()>0.f,
            "Protection demand above full scale disappeared from Details");
        meter->mouseDown(performanceMouse(*meter,meter->getLocalBounds().toFloat().getCentre(),true));
        require(float(meter->getProperties()["meter.gr.maximum"])==0.f,"Click did not clear display history");
    });
    suite.test("Console L/R telemetry matches delivered samples and resets without state edits",[&] {
        for(float pan:{-1.f,1.f}) {
            fresh();p.setLayerPan(0,pan);p.takeConsoleLevels();
            const auto before=state(p);
            const auto audio=performanceRender(p,300,[&](int b,juce::MidiBuffer& midi) {
                if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(100)),0);
            });
            std::vector<float> left,right;
            for(size_t i=0;i<audio.samples.size();i+=2){left.push_back(audio.samples[i]);right.push_back(audio.samples[i+1]);}
            qnd::OutputMeter measured;measured.prepare(48000);measured.process(left,right);
            const auto readings=p.takeConsoleLevels();
            for(int c=0;c<2;++c) {
                require(std::abs(readings.averageDb[size_t(c)]-measured.channelDbFS(c,qnd::consoleSilenceDbFS))<.0001f,
                    "Console channel average differs from delivered audio");
                require(std::abs(readings.rmsDb[size_t(c)]-measured.channelRmsDbFS(c,qnd::consoleSilenceDbFS))<.0001f,
                    "Console channel RMS differs from delivered audio");
                require(std::abs(readings.samplePeak[size_t(c)]-measured.samplePeak(c))<.00001f,
                    "Console channel peak missed a delivered transient");
            }
            require(readings.averageDb[pan<0?0:1]>readings.averageDb[pan<0?1:0]+20.f,"Panned signal is not independently metered");
            require(readings.rmsDb[pan<0?0:1]>readings.rmsDb[pan<0?1:0]+20.f,"Panned signal RMS is not independently metered");
            require(state(p)==before,"Console readings changed serialized sound state");
            const auto consumed=p.takeConsoleLevels();
            require(consumed.samplePeak[0]==0.f&&consumed.samplePeak[1]==0.f&&consumed.preProtectionPeak==0.f,
                "GUI polling did not consume retained peaks");
            p.panicFromUI();const auto reset=p.takeConsoleLevels();
            require(reset.generation!=readings.generation&&reset.averageDb[0]==qnd::consoleSilenceDbFS&&reset.averageDb[1]==qnd::consoleSilenceDbFS
                &&reset.rmsDb[0]==qnd::consoleSilenceDbFS&&reset.rmsDb[1]==qnd::consoleSilenceDbFS
                &&reset.liveReductionDb==0.f&&reset.samplePeak[0]==0.f&&reset.samplePeak[1]==0.f,"Panic left console telemetry stale");
        }
    });
    suite.test("Performance pedals latch, monitor input and release only their UI owner",[&] {
        fresh();std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* sustain=dynamic_cast<juce::TextButton*>(performanceControl(*editor,"performance.sustain"));
        auto* sostenuto=dynamic_cast<juce::TextButton*>(performanceControl(*editor,"performance.sostenuto"));
        require(sustain&&sostenuto&&sustain->getButtonText()=="H1"&&sostenuto->getButtonText()=="SO","Compact pedal controls missing");
        const auto press=[&](juce::TextButton& button,bool shift=false) {
            static_cast<juce::Component&>(button).mouseDown(performanceMouse(button,button.getLocalBounds().toFloat().getCentre(),true,
                shift?juce::ModifierKeys::shiftModifier:0));performanceRender(p,1);
        };
        const auto release=[&](juce::TextButton& button) {
            static_cast<juce::Component&>(button).mouseUp(performanceMouse(button,button.getLocalBounds().toFloat().getCentre(),false));performanceRender(p,1);
        };
        for(const auto pair:{std::pair{sustain,64},std::pair{sostenuto,66}}) {
            auto& button=*pair.first;const int controller=pair.second;
            require(button.getDescription().contains("CC"+juce::String(controller))&&button.getTooltip().contains("Shift"),"Pedal accessible description or hover omits controller/latch gesture");
            press(button);require(p.performancePedalValue(controller)==127&&!p.performancePedalLatched(controller),"Pedal press did not begin a momentary hold");
            release(button);require(p.performancePedalValue(controller)==0,"Pedal mouse-up left a momentary hold");
            press(button,true);release(button);
            require(p.performancePedalValue(controller)==127&&p.performancePedalLatched(controller),"Shift pedal did not remain latched after mouse-up");
            press(button);release(button);
            require(p.performancePedalLatched(controller),"Ordinary click unexpectedly canceled a Shift latch");
            static_cast<juce::Component&>(button).focusLost(juce::Component::focusChangedDirectly);performanceRender(p,1);
            require(p.performancePedalLatched(controller),"Focus loss canceled a Shift latch");
            editor->setSize(1180,900);performanceRender(p,1);
            require(p.performancePedalLatched(controller),"Resizing canceled a Shift latch");
            press(button,true);release(button);
            require(p.performancePedalValue(controller)==0&&!p.performancePedalLatched(controller),"Second Shift pedal did not unlatch");
            press(button);static_cast<juce::Component&>(button).focusLost(juce::Component::focusChangedDirectly);performanceRender(p,1);
            require(p.performancePedalValue(controller)==0,"Canceled pointer gesture stranded a momentary hold");
            button.triggerClick();pumpPerformanceWindow();performanceRender(p,1);
            require(p.performancePedalValue(controller)==127&&p.performancePedalLatched(controller),"Accessibility Invoke did not engage a persistent pedal");
            button.triggerClick();pumpPerformanceWindow();performanceRender(p,1);
            require(p.performancePedalValue(controller)==0&&!p.performancePedalLatched(controller),"Second accessibility Invoke did not release its pedal");
            const auto activity=p.performancePedalActivity(controller);
            performanceRender(p,1,[&](int,juce::MidiBuffer& midi) {
                midi.addEvent(juce::MidiMessage::controllerEvent(1,controller,80),0);
                midi.addEvent(juce::MidiMessage::controllerEvent(1,controller,80),29);
            });
            const auto deadline=juce::Time::getMillisecondCounter()+500;
            while(int64_t(button.getProperties()["pedal.activity"])!=int64_t(p.performancePedalActivity(controller))
                &&juce::Time::getMillisecondCounter()<deadline)pumpPerformanceWindow();
            require(p.performancePedalActivity(controller)-activity==2&&button.getToggleState()
                &&bool(button.getProperties()["pedal.flash"]),"Repeated hardware CC did not update the active/flash monitor");
            require(!bool(button.getProperties()["pedal.latched"]),"Hardware input was misrepresented as a UI latch");
            press(button,true);release(button);
        }
        editor.reset();performanceRender(p,1);
        require(p.performancePedalValue(64)==80&&p.performancePedalValue(66)==80
            &&!p.performancePedalLatched(64)&&!p.performancePedalLatched(66),"Closing the editor canceled hardware pedals or retained UI latches");
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("Computer piano works from sound controls and excludes text/modal typing",[&] {
        fresh();juce::Component surface;
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        editor->setBounds(0,0,1340,940);surface.setBounds(40,160,1340,96);
        surface.addToDesktop(juce::ComponentPeer::windowIsTemporary);surface.setVisible(true);
        surface.addAndMakeVisible(*editor);surface.toFront(false);pumpPerformanceWindow();
        auto* peer=editor->getPeer();require(peer!=nullptr,"Computer-keyboard fixture has no native peer");
        auto* gain=dynamic_cast<juce::Slider*>(performanceControl(*editor,"layer.1.gain"));
        auto* program=dynamic_cast<juce::TextEditor*>(performanceControl(*editor,"program.name"));
        auto* search=dynamic_cast<juce::TextEditor*>(performanceControl(*editor,"browser.search"));
        require(gain&&program&&search,"Typing-focus controls missing");
        const juce::KeyPress noteKey('A',{},'a');
        gain->grabKeyboardFocus();
        require(gain->hasKeyboardFocus(true),"Cannot focus the actual sound control");
        require(peer->handleKeyPress(noteKey)&&p.keyboard.isNoteOn(2,72),
            "Mapped computer key cannot reach the piano after a sound-control click");
        require(performanceRender(p,8).energy>1.e-5,"Computer note from a sound control is silent");
        peer->handleKeyPress(noteKey);peer->handleKeyUpOrDown(false);
        require(!p.keyboard.isNoteOn(2,72),"Computer key-up left a note held");
        auto* compatibility=dynamic_cast<juce::TextButton*>(performanceControl(*editor,"browser.compatibility"));
        require(compatibility!=nullptr,"Compatibility pictogram missing");
        compatibility->grabKeyboardFocus();
        require(compatibility->hasKeyboardFocus(true)&&peer->handleKeyPress(noteKey)&&p.keyboard.isNoteOn(2,72),
            "Compatibility button focus interrupted computer piano notes");
        peer->handleKeyUpOrDown(false);
        require(!p.keyboard.isNoteOn(2,72),"Computer key-up from compatibility button left a note held");
        gain->grabKeyboardFocus();
        const auto oldGain=gain->getValue();
        require(peer->handleKeyPress(juce::KeyPress(juce::KeyPress::rightKey))&&gain->getValue()>oldGain,
            "Computer piano intercepted slider navigation");
        gain->setValue(oldGain,juce::sendNotificationSync);
        peer->handleKeyPress(juce::KeyPress('A',juce::ModifierKeys::ctrlModifier,'a'));
        require(!p.keyboard.isNoteOn(2,72),"Modified keyboard shortcut became a piano note");
        gain->showTextBox();
        std::function<juce::TextEditor*(juce::Component&)> inputEditor;
        inputEditor=[&](juce::Component& parent)->juce::TextEditor* {
            if(auto* input=dynamic_cast<juce::TextEditor*>(&parent))return input;
            for(int i=0;i<parent.getNumChildComponents();++i)if(auto* input=inputEditor(*parent.getChildComponent(i)))return input;
            return nullptr;
        };
        auto* valueEditor=inputEditor(*gain);
        require(valueEditor&&valueEditor->hasKeyboardFocus(true),"Slider value edit did not expose its real text input");
        peer->handleKeyPress(noteKey);
        require(!editor->keyPressed(noteKey)&&!p.keyboard.isNoteOn(2,72),"Slider value-entry key was also played as a note");
        gain->hideTextBox(true);
        const std::pair<const char*, const char*> masterEntries[] {
            {"output.gain.value", "-12"}, {"output.limiter.value", "-12"}, {"output.amp.value", "24"}
        };
        for (const auto& [id, value] : masterEntries) {
            auto* number = dynamic_cast<juce::Label*>(performanceControl(*editor, id));
            require(number, "Master numeric control is missing");
            for (const auto key : {juce::KeyPress::returnKey, juce::KeyPress::escapeKey}) {
                const auto click = performanceMouse(*number, number->getLocalBounds().toFloat().getCentre());
                number->mouseDown(click);
                static_cast<juce::Component&>(*number).mouseUp(click);
                auto* input = number->getCurrentTextEditor();
                require(input && input->hasKeyboardFocus(true), "Master value editor did not take keyboard focus");
                peer->handleKeyPress(noteKey);
                require(!p.keyboard.isNoteOn(2,72), "Master value editor played a computer note");
                input->setText(value, false);
                peer->handleKeyPress(juce::KeyPress(key));
                pumpPerformanceWindow();
                require(!number->isBeingEdited() && editor->hasKeyboardFocus(true)
                        && peer->handleKeyPress(noteKey) && p.keyboard.isNoteOn(2,72),
                        "Master value edit did not return focus to the computer piano");
                require(performanceRender(p,8).energy > 1.e-5, "Computer note after Master value edit is silent");
                peer->handleKeyUpOrDown(false);
                require(!p.keyboard.isNoteOn(2,72), "Master value edit left a computer note held");
            }
        }
        for(auto* field:{program,search}) {
            field->grabKeyboardFocus();require(field->hasKeyboardFocus(true),"Cannot focus a text field");
            const auto before=field->getText();field->moveCaretToEnd();
            require(peer->handleKeyPress(noteKey)&&field->getText()==before+"a","Ordinary text entry no longer works");
            require(!editor->keyPressed(noteKey)&&!p.keyboard.isNoteOn(2,72),"Text-entry key was also played as a note");
            field->setText(before,false);
        }
        gain->grabKeyboardFocus();require(peer->handleKeyPress(noteKey)&&p.keyboard.isNoteOn(2,72),"Piano did not resume after text focus");
        program->grabKeyboardFocus();editor->keyStateChanged(true);
        require(!p.keyboard.isNoteOn(2,72),"Moving into text entry retained a computer note");
        gain->grabKeyboardFocus();juce::Component modal;modal.setVisible(true);modal.enterModalState(false);
        peer->handleKeyPress(noteKey);
        require(!editor->keyPressed(noteKey)&&!p.keyboard.isNoteOn(2,72),"Modal-dialog typing reached the piano");
        modal.exitModalState(0);pumpPerformanceWindow();
        gain->grabKeyboardFocus();require(peer->handleKeyPress(noteKey),"Computer piano did not resume after modal dismissal");
        editor->setSize(1180,900);
        require(!p.keyboard.isNoteOn(2,72),"Resizing retained a computer note");
        // Mouse notes own channel 1 and computer typing owns channel 2. Both
        // release orders must leave the other UI owner sounding. The existing
        // pointer fixture below independently verifies actual piano hit tests.
        for(bool typingFirst:{false,true}) {
            p.panicFromUI();performanceRender(p,1);gain->grabKeyboardFocus();
            require(peer->handleKeyPress(noteKey),"Cannot start overlapping computer note");
            p.keyboard.noteOn(1,72,.8f);performanceRender(p,1);
            if(typingFirst) {
                peer->handleKeyUpOrDown(false);performanceRender(p,1);
                require(!p.keyboard.isNoteOn(2,72)&&p.keyboard.isNoteOn(1,72)
                    &&performanceRender(p,10).energy>1.e-5,"Computer release ended a mouse-owned note");
                p.keyboard.noteOff(1,72,0);
            } else {
                p.keyboard.noteOff(1,72,0);performanceRender(p,1);
                require(p.keyboard.isNoteOn(2,72)&&!p.keyboard.isNoteOn(1,72)
                    &&performanceRender(p,10).energy>1.e-5,"Mouse release ended a computer-owned note");
                peer->handleKeyUpOrDown(false);
            }
            performanceRender(p,1);require(!p.keyboard.isNoteOnForChannels(0xffff,72),"Overlapping UI owners left a held key");
        }
        gain->grabKeyboardFocus();require(peer->handleKeyPress(noteKey),"Cannot hold a close-ownership fixture");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi){midi.addEvent(juce::MidiMessage::noteOn(3,72,juce::uint8(100)),0);});
        editor.reset();performanceRender(p,1);
        require(!p.keyboard.isNoteOn(2,72)&&p.externalNoteOn(72),"Editor close released a hardware-owned computer-piano pitch");
        p.panicFromUI();performanceRender(p,1);
    });
    suite.test("MooD-X inspired geometry, wheel gestures and resize",[&] {
        fresh();std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* pitch=dynamic_cast<juce::Slider*>(performanceControl(*editor,"performance.pitch"));
        auto* mod=dynamic_cast<juce::Slider*>(performanceControl(*editor,"performance.mod"));
        auto* keys=dynamic_cast<juce::MidiKeyboardComponent*>(performanceControl(*editor,"performance.keyboard"));
        auto* panic=dynamic_cast<juce::Button*>(performanceControl(*editor,"performance.panic"));
        auto* sustain=dynamic_cast<juce::TextButton*>(performanceControl(*editor,"performance.sustain"));
        auto* sostenuto=dynamic_cast<juce::TextButton*>(performanceControl(*editor,"performance.sostenuto"));
        auto* meter=performanceControl(*editor,"output.vu");
        auto* level=dynamic_cast<juce::Label*>(performanceControl(*editor,"output.level"));
        auto* reduction=dynamic_cast<juce::Label*>(performanceControl(*editor,"output.reduction"));
        auto* masterPanel=performanceControl(*editor,"master.panel");
        auto* performancePanel=performanceControl(*editor,"performance.panel");
        auto* masterGain=dynamic_cast<juce::Slider*>(performanceControl(*editor,"master.gain"));
        auto* masterAmp=dynamic_cast<juce::Slider*>(performanceControl(*editor,"output.amp"));
        std::array<juce::Component*,4> masterSlots{};
        for(size_t i=0;i<masterSlots.size();++i)
            masterSlots[i]=performanceControl(*editor,"master.slot."+juce::String(int(i)+1));
        auto* program=dynamic_cast<juce::TextEditor*>(performanceControl(*editor,"program.name"));
        auto* previousProgram=performanceControl(*editor,"program.previous");
        auto* information=performanceControl(*editor,"program.status");
        auto* layers=performanceControl(*editor,"program.layers");
        auto* version=dynamic_cast<juce::Label*>(performanceControl(*editor,"product.version"));
        require(pitch&&mod&&keys&&panic&&sustain&&sostenuto&&meter&&level&&reduction&&masterPanel&&performancePanel
            &&masterGain&&masterAmp&&program&&previousProgram&&information&&layers
            &&std::all_of(masterSlots.begin(),masterSlots.end(),[](auto* c){return c!=nullptr;}),
            "Redesigned performance/Master controls missing");
        require(masterGain->getMinimum()==-132&&masterGain->getMaximum()==20,"Master Volume cannot represent mute or legacy boosts");
        require(masterGain->getTooltip().contains("MIDI Learn"),"Master gain lost its MIDI Learn entry point");
        require(masterAmp->getTooltip().contains("MIDI Learn"),"Master AMP lost its MIDI Learn entry point");
        require(version&&version->getText()=="QnD " QND_VERSION_LABEL,"QnD and checkpoint version are not one shared mark");
        require(panic->getTooltip().contains("MIDI Panic")
            &&panic->getName()=="MIDI Panic","Compact Panic lacks its full hover or accessible name");
        require(!performanceControl(*editor,"library.media"), "The keyboard still shows a separate library button");
        constexpr std::array headerIds{"program.new", "program.save", "program.load", "product.settings"};
        constexpr std::array headerNames{"New program", "Save program", "Load program", "Settings"};
        std::array<juce::TextButton*, headerIds.size()> headerButtons{};
        for (size_t i = 0; i < headerButtons.size(); ++i) {
            auto* button = dynamic_cast<juce::TextButton*>(performanceControl(*editor, headerIds[i]));
            require(button && button->isVisible() && bool(button->onClick) && button->getButtonText().isEmpty(),
                    "Missing header pictogram or action");
            require(button->getName() == headerNames[i] && button->getTitle() == headerNames[i]
                    && button->getTooltip().contains(headerNames[i]),
                    "Header pictogram needs an accessible name and hover cue");
            headerButtons[i] = button;
        }
        auto* layerGain=dynamic_cast<juce::Slider*>(performanceControl(*editor,"layer.1.gain"));
        require(layerGain && layerGain->getTooltip().contains("MIDI Learn"),"Numeric controls do not expose MIDI Learn");
        auto* velocity=dynamic_cast<juce::Button*>(performanceControl(*editor,"layer.1.velocityCurve"));
        require(velocity && bool(velocity->onClick) && velocity->getTooltip().contains("MIDI Learn"),"Velocity curve dropdown is missing or not MIDI-learnable");
        const std::array<juce::String,29> masterNames {"Off","Original Reverb","Duet Chorus","Phaser","Original Compressor",
            "Canvas Room 1","Canvas Room 2","Canvas Room 3","Canvas Hall 1","Canvas Hall 2","Canvas Plate",
            "Canvas Delay","Canvas Panning Delay","Canvas Moving Hall",
            "Console Room","Console Studio A","Console Studio B","Console Studio C","Console Hall","Console Space",
            "Console Echo","Console Delay","Console Pipe","Lush Hall","Easy Shimmer","GM Room","Drenched","Long Hall","FET Compressor"};
        static_assert(qnd::Processor::psxRoom==14 && qnd::Processor::psxPipe==22 && qnd::Processor::dmsynthWin98Default==25);
        for(size_t slot=0;slot<masterSlots.size();++slot) {
            auto* type=dynamic_cast<juce::ComboBox*>(performanceControl(*masterSlots[slot],"master.slot."+juce::String(int(slot)+1)+".type"));
            auto* amount=dynamic_cast<juce::Slider*>(performanceControl(*masterSlots[slot],"master.slot."+juce::String(int(slot)+1)+".amount"));
            auto* edit=dynamic_cast<juce::Button*>(performanceControl(*masterSlots[slot],"master.slot."+juce::String(int(slot)+1)+".edit"));
            auto* power=dynamic_cast<juce::Button*>(performanceControl(*masterSlots[slot],"master.slot."+juce::String(int(slot)+1)+".bypass"));
            require(type&&amount&&edit&&power,"Master rack lacks its family, single amount fader, bypass or Details action");
            const bool consoleAvailable=qnd::masterEffectAvailable(qnd::Processor::psxRoom);
            int item=0;
            for(size_t family=0;family<qnd::masterEffectFamilyNames.size();++family){
                if(!consoleAvailable&&family==size_t(qnd::MasterEffectFamily::psx))continue;
                require(type->getItemId(item)==int(family)+1&&type->getItemText(item)==qnd::masterEffectFamilyNames[family],
                        "Master family presentation changed");
                ++item;
            }
            require(type->getNumItems()==item,"Master effect chooser offered an unexpected family");
            require(type->getTooltip().contains("MIDI Learn")&&amount->getTooltip().contains("MIDI Learn"),
                    "Master preset controls lost their existing Learn entry points");
            if(!consoleAvailable&&slot==0){
                const auto before=state(p);
                auto xml=juce::AudioProcessor::getXmlFromBinary(before.getData(),int(before.getSize()));
                require(xml!=nullptr,"Saved Console UI fixture is not XML");
                auto* savedSlot=xml->getChildElement(8);
                savedSlot->setAttribute("type",qnd::Processor::psxEcho);
                savedSlot->setAttribute("amount",.37);
                juce::MemoryBlock fixture;juce::AudioProcessor::copyXmlToBinary(*xml,fixture);
                p.setStateInformation(fixture.getData(),int(fixture.getSize()));
                for(int tick=0;tick<4;++tick)pumpPerformanceWindow();
                require(masterSlots[slot]->getProperties()["slot.state"].toString()=="unavailable"&&type->getSelectedId()==0
                        &&int(type->getProperties()["effectType"])==qnd::Processor::psxEcho
                        &&type->isEnabled()&&!amount->isEnabled()&&!power->isEnabled()&&edit->isEnabled(),
                        "Restored Console model lost its unavailable card or replacement action");
                const auto restored=state(p);
                edit->onClick();
                auto* body=dynamic_cast<juce::Label*>(performanceControl(*editor,"effects.details.body"));
                auto* close=dynamic_cast<juce::Button*>(performanceControl(*editor,"master.shimmer.close"));
                require(body&&body->isVisible()&&body->getText().contains("Settings retained")
                        &&close&&state(p)==restored,"Opening unavailable Console Details changed or hid the retained model");
                close->onClick();
                type->setSelectedId(int(qnd::MasterEffectFamily::canvas)+1,juce::sendNotificationSync);
                require(p.masterEffect(0)==qnd::masterFamilyDefaultType(qnd::MasterEffectFamily::canvas)
                        &&std::abs(p.masterAmount(0)-.37f)<.001f,"Explicit Console replacement lost the saved Amount");
            }
            for(int effect=0;effect<=qnd::Processor::masterEffectMaximum;++effect) {
                if(!qnd::masterEffectAvailable(effect))continue;
                // The family ordinal is presentation only. Exercise every real
                // model through its Details picker, retaining the original IDs.
                p.setMasterEffect(int(slot),effect);
                for(int tick=0;tick<4;++tick)pumpPerformanceWindow(); // Rack refresh is throttled to every fourth 30 Hz tick.
                const auto family=qnd::masterFamilyForType(effect);
                require(type->getSelectedId()==int(family)+1&&int(type->getProperties()["effectType"])==effect,
                        "Master family changed the real effect identity");
                type->setSelectedId(int(family)+1,juce::sendNotificationSync);
                require(p.masterEffect(int(slot))==effect,"Selecting current family reset its preset");
                auto* floating=performanceControl(*editor,"master.shimmer.panel");
                require(!floating||!floating->isVisible(),"Selecting a master family opened its panel automatically");
                if(effect==qnd::Processor::off){
                    require(type->isEnabled()&&!edit->isEnabled()&&!power->isEnabled()&&!amount->isEnabled()&&!amount->isVisible(),
                        "Empty master slot exposes effect controls or blocks family selection");
                    require(type->getTooltip().contains("Add")&&!type->getTooltip().contains("parity"),
                        "Empty master slot lost its Add hint or exposes provenance");
                    type->setSelectedId(int(qnd::MasterEffectFamily::canvas)+1,juce::sendNotificationSync);
                    require(p.masterEffect(int(slot))==qnd::Processor::canvasHall1
                        &&std::abs(p.masterAmount(int(slot))-.12f)<.001f,
                        "An empty master slot did not start Canvas at Hall 1 / 12%");
                    continue; // A disabled Details callback is not a user gesture.
                }
                require(edit->isVisible()&&edit->isEnabled()&&amount->isVisible()&&amount->isEnabled()&&power->isEnabled(),
                    "Integrated master model lacks its available Details, Amount or bypass controls");edit->onClick();
                auto* model=dynamic_cast<juce::ComboBox*>(performanceControl(*editor,"effects.details.model"));
                auto* close=dynamic_cast<juce::Button*>(performanceControl(*editor,"master.shimmer.close"));
                require(model&&close&&model->getSelectedId()==effect+1&&model->getText()==masterNames[size_t(effect)],
                        "Details lost a display name or numeric model ID: slot="+std::to_string(slot+1)+" effect="+std::to_string(effect)
                        +" expectedId="+std::to_string(effect+1)+" actualId="+std::to_string(model?model->getSelectedId():-1)
                        +" expectedText='"+masterNames[size_t(effect)].toStdString()+"' actualText='"
                        +(model?model->getText().toStdString():std::string("<missing>"))+"' close="+std::to_string(close!=nullptr));
                require(model->getNumItems()==int(qnd::masterFamilyTypes(family).size()),"Details model list crosses family boundaries");
                auto* knob=dynamic_cast<juce::Slider*>(performanceControl(*editor,"effects.details.model.rotary"));
                floating=performanceControl(*editor,"master.shimmer.panel");
                auto* bypass=performanceControl(*editor,"effects.details.bypass");
                require(floating&&bypass&&knob&&knob->isVisible()&&!model->isVisible()&&knob->getInterval()==1.,
                        "Details model must use a visible detented rotary");
                const auto bounds=floating->getBounds(), origin=knob->getBounds(), bypassBounds=bypass->getBounds();
                const auto initialIndex=model->getSelectedItemIndex();
                const int alternate=qnd::masterFamilyDefaultType(family);
                knob->setValue(0,juce::sendNotificationSync);
                require(p.masterEffect(int(slot))==alternate,"Details model selection did not reach processor");
                require(floating->getBounds()==bounds&&knob->getBounds()==origin&&bypass->getBounds()==bypassBounds,
                        "Changing models moved the panel, selector or bypass");
                knob->setValue(initialIndex,juce::sendNotificationSync);
                require(p.masterEffect(int(slot))==effect,"Details model restoration changed identity");
                close->onClick();
                amount->setValue(42,juce::sendNotificationSync);
                require(p.masterEffect(int(slot))==effect&&std::abs(p.masterAmount(int(slot))-.42f)<.001f,
                        "Master model or its sole Amount fader did not update the processor");
                require(type->getTooltip().contains("Details")&&!type->getTooltip().contains("parity"),"Master effect hover contains provenance");
                if(effect==qnd::Processor::lushHall || effect==qnd::Processor::lushShimmer || effect==qnd::Processor::dmsynthWin98Default) {
                    const auto allDetails=performanceDetails(*editor);
                    const auto effectDetails=allDetails.fromFirstOccurrenceOf("MASTER SLOT "+juce::String(int(slot)+1)+"\n",false,false)
                        .upToFirstOccurrenceOf("\n\nMASTER SLOT",false,false).upToFirstOccurrenceOf("\n\nRecipe:",false,false);
                    require(amount->getTooltip().contains("preserves the effect tail"),"Master effect hover lost its return behavior");
                    if(effect==qnd::Processor::dmsynthWin98Default)
                        require(effectDetails.contains("GM Room")&&effectDetails.contains("22.05 kHz")&&effectDetails.contains("1 s")
                            &&effectDetails.contains("-10 dB")&&effectDetails.contains("wet return")
                            &&!effectDetails.contains("DMSynth"),"GM Room Details lost public identity, defaults or the wet return description");
                    else require(effectDetails.contains("Fixed decay")&&!effectDetails.contains("MooD-X"),"Lush Details lost fixed decay or inherited PSX provenance");
                }
            }
        }
        for(auto size:{std::pair{1180,900},std::pair{1340,940},std::pair{1900,1300}}) {
            editor->setSize(size.first,size.second);
            auto bounds=[&](juce::Component* c){return editor->getLocalArea(c,c->getLocalBounds());};
            auto* instrumentDetails=performanceControl(*editor,"layer.selected.shape.details");
            auto* lastLayer=performanceControl(*editor,"layer.8");
            require(instrumentDetails&&lastLayer&&editor->getLocalBounds().contains(bounds(instrumentDetails))
                &&bounds(lastLayer).getBottom()<=bounds(instrumentDetails).getY(),"Instrument Details clips into the rack");
            require(bounds(velocity).getY()==bounds(layerGain).getY()&&bounds(velocity).getHeight()==bounds(layerGain).getHeight(),"Inline velocity and volume cells are not aligned");
            require(bounds(pitch).getRight()<=bounds(mod).getX() && bounds(mod).getRight()<=bounds(keys).getX(),"Requested wheel/keyboard order is broken");
            for(auto* c:std::initializer_list<juce::Component*>{pitch,mod,keys,panic,sustain,sostenuto,meter,level,reduction,
                masterPanel,performancePanel,masterGain,masterAmp,program,previousProgram,information,layers})
                require(editor->getLocalBounds().contains(bounds(c)),"Performance control clipped");
            require(bounds(program).getX()==bounds(layers).getX()
                &&bounds(program).contains(bounds(previousProgram)),"Preset field or inset arrow is misaligned");
            require(program->getJustificationType()==juce::Justification::centred,"Resizing lost centred program text");
            auto* masterRail=performanceControl(*editor,"master.rail");
            require(masterRail!=nullptr,"Right-side master output rail is missing");
            const auto masterBounds=bounds(masterPanel),performanceBounds=bounds(performancePanel),railBounds=bounds(masterRail);
            require(editor->getLocalBounds().contains(railBounds)&&railBounds.getWidth()>=136
                &&masterBounds.getRight()<railBounds.getX()&&performanceBounds.getRight()<railBounds.getX(),
                "Master output rail overlaps the effects or performance area");
            for(auto* c:std::initializer_list<juce::Component*>{meter,level,reduction,masterGain,masterAmp})
                require(railBounds.contains(bounds(c)),"Master metering or gain escaped its output rail");
            const auto& geometry=meter->getProperties();
            const juce::Rectangle<int> localField{int(geometry["meter.field.x"]),int(geometry["meter.field.y"]),
                int(geometry["meter.field.width"]),int(geometry["meter.field.height"])};
            const auto field=editor->getLocalArea(meter,localField);
            require(!localField.isEmpty()&&field.getBottom()<=bounds(level).getY()
                &&field.getBottom()<=bounds(reduction).getY(),"Master readouts intrude into the signal field");
            require(!bounds(level).intersects(bounds(reduction)),"Peak and live GR readouts overlap");
            require(masterGain->getSliderStyle()==juce::Slider::LinearVertical
                &&bool(masterGain->getProperties()["qnd.masterSaddle"])
                &&field.intersects(bounds(masterGain)),"The real master fader does not overlay the stereo field");
            const auto previousMaster=masterGain->getValue();
            float unityY=0.f;
            for(double value:{-132.,-24.,0.,20.}){
                if(value>0.){
                    p.setMasterGain(float(value));
                    pumpPerformanceWindow();
                }else masterGain->setValue(value,juce::sendNotificationSync);
                // Paint the actual editor: validate the real sprite bounds and
                // JUCE travel rather than a second implementation of the layout.
                const auto painted=editor->createComponentSnapshot(editor->getLocalBounds());
                require(painted.isValid(),"Master output snapshot is empty");
                const auto& props=masterGain->getProperties();
                const juce::Rectangle<float> cap{float(props["fader.cap.x"]),float(props["fader.cap.y"]),
                    float(props["fader.cap.width"]),float(props["fader.cap.height"])};
                require(!cap.isEmpty()&&masterGain->getLocalBounds().toFloat().contains(cap),
                    "Master saddle is clipped at an endpoint or unity");
                require(std::abs(float(props["fader.centre.y"])-float(masterGain->getPositionOfValue(value)))<1.f,
                    "Rendered white index differs from native gain-slider position");
                const float indexY=float(bounds(masterGain).getY())+float(props["fader.centre.y"]);
                const auto gainFloor=editor->getLocalArea(meter,
                    juce::Rectangle<int>{0,int(geometry["meter.gain.floor.y"]),1,1}).getY();
                if(value==-132.)require(std::abs(indexY-float(gainFloor))<2.f,"Minimum gain misses its mute stop");
                if(value==-24.){
                    const float expected=float(field.getY())+(float(gainFloor)-float(field.getY()))*(30.f/84.f);
                    require(std::abs(indexY-expected)<2.f,"Default gain misses its -24 dB row");
                }
                if(value==0.) {
                    unityY=indexY;
                    require(std::abs(indexY-float(field.getY()))<2.f,"Unity does not reach the top stop");
                }
                if(value==20.)require(std::abs(indexY-unityY)<1.f,"Positive gain moves the saddle past the unity stop");
                require(std::abs(p.masterGain()-float(value))<.001f,"Vertical output fader changed the gain law");
            }
            masterGain->setValue(previousMaster,juce::sendNotificationSync);
            for(auto* slot:masterSlots) {
                require(masterBounds.contains(bounds(slot)),"Master insert escaped its panel");
                require(!railBounds.intersects(bounds(slot)),"Master output rail overlaps an effect insert");
            }
            std::array<juce::Rectangle<int>, headerIds.size()> headerAreas{};
            std::transform(headerButtons.begin(), headerButtons.end(), headerAreas.begin(), bounds);
            const auto first = headerAreas.front();
            int previousRight = first.getX();
            for (const auto& area : headerAreas) {
                require(area.getWidth() == 30 && area.getY() == first.getY() && area.getHeight() == first.getHeight()
                        && area.getX() >= previousRight && editor->getLocalBounds().contains(area),
                        "Header pictograms lost their compact width, order or alignment");
                previousRight = area.getRight();
            }
            require(bounds(sustain).getRight()<=bounds(sostenuto).getX()&&bounds(sostenuto).getRight()<=bounds(panic).getX()
                &&bounds(sustain).getY()==bounds(panic).getY()&&bounds(sostenuto).getY()==bounds(panic).getY(),
                "Pedal utilities are not ordered H1 / SO / Panic");
            for(auto* c:std::initializer_list<juce::Component*>{keys,pitch,mod,sustain,sostenuto,panic})
                require(performanceBounds.contains(bounds(c)),"Performance control escaped its panel");
            require(railBounds.getBottom()>=performanceBounds.getBottom()
                &&!railBounds.intersects(performanceBounds),"Master rail is not beside the full left performance strip");
            require(std::abs(bounds(meter).getBottom()-performanceBounds.getBottom())<=2,
                "Master enclosure does not align with the piano section");
            require(information->isVisible()&&bounds(information).getY()>=performanceBounds.getBottom()
                &&bounds(information).getRight()>=bounds(meter).getRight(),"Information strip does not sit below both columns");
            require(bounds(information).getBottom()>=editor->getHeight()-24
                &&bounds(keys).getBottom()>=performanceBounds.getBottom()-12,"Piano did not reclaim the bottom of the editor");
            for(auto* utility:std::initializer_list<juce::Component*>{sustain,sostenuto,panic}) {
                require(utility->getWidth()>=24&&utility->getWidth()<=44&&utility->getHeight()>=24,"Output utility is oversized or hard to click");
                require(!bounds(keys).intersects(bounds(utility))&&bounds(utility).getBottom()<=bounds(keys).getY(),"Pedal utility covers piano keys");
            }
            require(bounds(keys).getRight()>=performanceBounds.getRight()-12
                &&bounds(keys).getRight()<railBounds.getX(),"Piano does not fill the left strip or intrudes into the master rail");
            require(keys->getHeight()>=100 && keys->getKeyWidth()>=18,"Piano did not gain usable height");
            require(std::abs(keys->getRectangleForKey(keys->getRangeStart()).getX())<.01f,"First key clipped");
            require(std::abs(keys->getRectangleForKey(keys->getRangeEnd()).getRight()-keys->getWidth())<.01f,"Final key clipped");
            require(keys->getOctaveForMiddleC()==4,"Middle C naming incorrect");
            saveSnapshot(*editor,juce::File::getCurrentWorkingDirectory().getChildFile("qnd-performance-"+juce::String(size.first)+".png"));
        }
        masterGain->setValue(-8.5,juce::sendNotificationSync);
        require(std::abs(p.masterGain()+8.5f)<.001f,"Master slider did not apply -8.5 dB");
        masterGain->mouseDoubleClick(performanceMouse(*masterGain,masterGain->getLocalBounds().toFloat().getCentre()));
        require(std::abs(p.masterGain()+24.f)<.001f&&std::abs(masterGain->getValue()+24.)<.001,
                "Master double-click did not restore -24 dB");
        const auto centre=pitch->getLocalBounds().toFloat().getCentre();
        pitch->mouseDown(performanceMouse(*pitch,centre));pitch->setValue(12288,juce::sendNotificationSync);
        pitch->mouseUp(performanceMouse(*pitch,centre,false));
        require(p.pitchWheel()==8192 && pitch->getValue()==8192,"Pitch did not spring to centre");
        mod->setValue(87,juce::sendNotificationSync);mod->mouseUp(performanceMouse(*mod,centre,false));
        require(p.modWheel()==87,"Mod did not latch");
        mod->mouseDoubleClick(performanceMouse(*mod,centre));require(p.modWheel()==0,"Mod double click did not reset");
        p.keyboard.noteOn(1,60,.8f);panic->onClick();require(performanceRender(p,5).energy==0,"UI Panic did not stop queued note");
        // Hit testing uses Windows' real top-level window ownership. This small
        // temporary surface does not activate or move any user window.
        juce::Component surface;surface.setBounds(40,160,1200,96);surface.setAlwaysOnTop(true);
        surface.addToDesktop(juce::ComponentPeer::windowIsTemporary);surface.setVisible(true);
        surface.addAndMakeVisible(*keys);keys->setBounds(0,0,1016,80);surface.toFront(false);pumpPerformanceWindow();
        const auto c4=keys->getRectangleForKey(60).getBottomLeft()+juce::Point<float>(8,-8);
        const auto cs4=keys->getRectangleForKey(61).getCentre();
        keys->mouseDown(performanceMouse(*keys,cs4));
        if(!p.keyboard.isNoteOn(1,61)) std::cout<<"  Key hit diagnostic: contains="<<keys->reallyContains(cs4,false)
            <<" note="<<keys->getNoteAndVelocityAtPosition(cs4).note<<" bounds="<<keys->getBounds().toString()<<'\n';
        require(p.keyboard.isNoteOn(1,61) && !p.keyboard.isNoteOn(1,60),"Black key hit selected the wrong note");
        keys->mouseDrag(performanceMouse(*keys,c4));
        require(p.keyboard.isNoteOn(1,60) && !p.keyboard.isNoteOn(1,61),"Glissando left an old note held");
        keys->mouseUp(performanceMouse(*keys,c4,false));require(!p.keyboard.isNoteOn(1,60),"Mouse up did not release");
        performanceRender(p,1,[&](int,juce::MidiBuffer& midi){midi.addEvent(juce::MidiMessage::noteOn(1,64,juce::uint8(100)),0);});
        keys->mouseDown(performanceMouse(*keys,c4));keys->setSize(1026,80);
        require(!p.keyboard.isNoteOn(1,60) && p.externalNoteOn(64),"Resize lost input ownership");
        const auto e4=keys->getRectangleForKey(64).getBottomLeft()+juce::Point<float>(8,-8);
        keys->mouseDown(performanceMouse(*keys,e4));
        editor.reset();performanceRender(p,1);
        require(!p.keyboard.isNoteOn(1,64) && p.externalNoteOn(64),"Editor close released a hardware-owned note");
    });
    std::cout<<"RESULT Performance "<<suite.passed<<" passed, "<<suite.failed<<" failed\n";
    return suite.failed?1:0;
}
}
