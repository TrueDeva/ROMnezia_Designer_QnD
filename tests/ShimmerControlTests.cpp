// SPDX-License-Identifier: AGPL-3.0-only
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "DesignerEffects.h"
#include "EffectRackPresentation.h"
#include "Fonts.h"
#include "OutputProtection.h"
#include "StudioChorus.h"
#include "Vst3ProviderLifetime.h"
#include "NativeVst3Controls.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
using P=qnd::Processor;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
juce::MemoryBlock state(juce::AudioProcessor& p){juce::MemoryBlock b;p.getStateInformation(b);return b;}
std::unique_ptr<juce::XmlElement> xml(juce::AudioProcessor& p){
    const auto b=state(p);auto result=juce::AudioProcessor::getXmlFromBinary(b.getData(),int(b.getSize()));
    if(result&&result->hasTagName("VST3PluginState")){
        auto* component=result->getChildByName("IComponent");juce::MemoryBlock inner;
        check(component&&inner.fromBase64Encoding(component->getAllSubText()),"VST3 component XML");
        result=juce::AudioProcessor::getXmlFromBinary(inner.getData(),int(inner.getSize()));
    }
    return result;
}
void restore(juce::AudioProcessor& p,const juce::XmlElement& x){juce::MemoryBlock b;juce::AudioProcessor::copyXmlToBinary(x,b);p.setStateInformation(b.getData(),int(b.getSize()));}
juce::Component* find(juce::Component& p,const juce::String& id){if(p.getComponentID()==id)return &p;for(auto* c:p.getChildren())if(auto* r=find(*c,id))return r;return nullptr;}
juce::MouseEvent clickAt(juce::Component& c){
    const auto now=juce::Time::getCurrentTime();const juce::Point<float> point{4,4};
    return {juce::Desktop::getInstance().getMainMouseSource(),point,juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
        1,0,0,0,0,&c,&c,now,point,now,1,false};
}
void pump(){
#if JUCE_WINDOWS
    const auto until=juce::Time::getMillisecondCounter()+180;
    do{MSG m{};while(PeekMessage(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessage(&m);}juce::Thread::sleep(1);}while(juce::Time::getMillisecondCounter()<until);
#endif
}
void cc(P& p,int number,int value){juce::AudioBuffer<float> b(2,64);juce::MidiBuffer m;m.addEvent(juce::MidiMessage::controllerEvent(1,number,value),0);p.processBlock(b,m);}
void snapshot(juce::Component& editor,const juce::String& name){
    auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
    const auto image=editor.createComponentSnapshot(editor.getLocalBounds());juce::PNGImageFormat png;
    auto file=directory.getChildFile(name+".png");file.deleteFile();auto stream=file.createOutputStream();check(stream&&png.writeImageToStream(image,*stream),"UI snapshot");
}
void presentationAndTargets(P& p){
    std::array<int,P::masterEffectMaximum+1> occurrences{};
    for(int index=0;index<int(qnd::masterEffectFamilyNames.size());++index){
        const auto family=static_cast<qnd::MasterEffectFamily>(index);
        for(const int type:qnd::masterFamilyTypes(family)){
            check(type>=0&&type<=P::masterEffectMaximum,"Unintegrated model in family picker");
            ++occurrences[size_t(type)];
            check(qnd::masterFamilyForType(type)==family,"Family does not own model");
            check(qnd::masterFamilySelectionType(family,type)==type,"Family selection replaced its current preset");
        }
    }
    check(std::all_of(occurrences.begin(),occurrences.end(),[](int n){return n==1;}),"Legacy model lost or duplicated in families");
    check(!qnd::masterFamilyContains(qnd::MasterEffectFamily::off,27),"Unintegrated model admitted");
    p.newProgram();const auto original=xml(p);const auto generation=p.programGeneration();
    std::array<uint64_t,P::layerCount> identities{};
    for(int i=0;i<P::layerCount;++i){
        identities[size_t(i)]=p.layerIdentity(i);
        check(identities[size_t(i)]!=0&&p.findLayerIdentity(identities[size_t(i)])==i,"Invalid editor layer target");
        for(int j=0;j<i;++j)check(identities[size_t(i)]!=identities[size_t(j)],"Duplicate editor target");
    }
    check(p.layerIdentity(-1)==0&&p.findLayerIdentity(0)==-1,"Invalid layer target resolved");
    check(xml(p)->isEquivalentTo(original.get(),false),"Reading transient targets changed state");
    p.moveLayer(0,3);check(p.findLayerIdentity(identities[0])==3&&p.findLayerIdentity(identities[1])==0,"Details did not follow layer move");
    p.moveLayer(3,0);check(p.layerIdentity(0)==identities[0]&&p.programGeneration()==generation,"Move expired program target");
    p.clearLayer(0);check(p.findLayerIdentity(identities[0])<0&&p.layerIdentity(1)==identities[1],"Clear expired the wrong target");
    int first=-1,second=-1;
    for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){if(first<0)first=int(i);else{second=int(i);break;}}
    check(first>=0&&second>=0&&p.assignPatch(0,first),"Details replacement fixture");
    const auto assigned=p.layerIdentity(0);check(p.assignPatch(0,first)&&p.layerIdentity(0)==assigned,"Same-patch assignment lost target");
    check(p.assignPatch(0,second)&&p.findLayerIdentity(assigned)<0,"Different patch retained stale target");
    auto saved=xml(p);auto malformed=std::make_unique<juce::XmlElement>(*saved);malformed->setAttribute("schema",999);
    const auto before=p.layerIdentity(0);restore(p,*malformed);
    check(p.layerIdentity(0)==before&&p.programGeneration()==generation,"Rejected state expired Details");
    p.setMasterEffect(0,P::boundedShimmer);
    check(p.setMasterShimmerControlForProgram(generation,0,qnd::shimmerTone,.5f),"Current Details edit rejected");
    check(!p.setMasterShimmerControlForProgram(generation,0,qnd::shimmerPitch,.5f),"Inactive Bloom octave control accepted a stale edit");
    restore(p,*saved);check(p.programGeneration()==generation+1&&p.layerIdentity(0)!=before,"Restore retained stale targets");
    const auto restored=xml(p);
    check(!p.setMasterEffectForProgram(generation,0,P::boundedShimmer)
        &&!p.setMasterShimmerControlForProgram(generation,0,qnd::shimmerTone,1)
        &&!p.resetMasterShimmerCharacterForProgram(generation,0),"Stale Details callback edited restored program");
    check(xml(p)->isEquivalentTo(restored.get(),false),"Rejected Details callback changed saved state");
    const auto restoreGeneration=p.programGeneration();p.newProgram();
    check(p.programGeneration()==restoreGeneration+1&&!p.setMasterEffectForProgram(restoreGeneration,0,1),"Init kept stale master target");
    std::cout<<"PASS legacy family identity, transient targets and stale Details rejection\n";
}
void controls(P& p){
    static_assert(P::lushShimmer==24&&P::dmsynthWin98Default==25&&P::boundedShimmer==26);
    static_assert(P::midiTargetLayerPolarity(0)==153&&P::midiTargetShimmerBase==161&&P::midiTargetLayerRackBase==197&&P::midiTargetLegacyCount==761&&P::midiTargetPreOctaverCount==801&&P::midiTargetPreChorusReturnCount==825&&P::midiTargetPreLimiterCount==833&&P::midiTargetMasterAmp()==834);
    p.newProgram();p.setMasterEffect(0,P::boundedShimmer);
    check(p.masterAmount(0)==.4472136f,"New Shimmer Mix default");
    check(p.masterShimmerControls(0)==qnd::shimmerDefaults(),"New Shimmer defaults");
    for(int voice=0;voice<3;++voice){
        qnd::mitfx::BoundedShimmer accepted,adapted;
        auto original=accepted.forVoice(static_cast<qnd::mitfx::BoundedShimmerVoice>(voice));original.enabled=true;
        accepted.setParameters(original);adapted.setParameters(qnd::shimmerParameters(qnd::shimmerDefaults(voice),original.mix));
        check(accepted.prepare(48000)&&adapted.prepare(48000),"Default adapter prepare");
        for(int n=0;n<96000;++n){const float input=n<12000?float(.04*std::sin(n*.037)):0;
            check(accepted.processSample(input,-input)==adapted.processSample(input,-input),"Adapter changed accepted defaults");}
    }
    p.setMasterAmount(0,.31f);p.setMasterShimmerControl(0,qnd::shimmerReturn,5);
    p.setMasterShimmerControl(0,qnd::shimmerCharacter,1);
    auto values=p.masterShimmerControls(0);auto expected=qnd::shimmerDefaults(1);expected[qnd::shimmerReturn]=5;
    check(values==expected&&p.masterAmount(0)==.31f,"Character preserves Mix/Return");
    p.setMasterShimmerControl(0,qnd::shimmerTone,.8f);p.setMasterShimmerControl(0,qnd::shimmerLowCut,320);
    p.resetMasterShimmerCharacter(0);check(p.masterShimmerControls(0)==expected&&p.masterAmount(0)==.31f,"Character reset preserves balance");
    p.setMasterShimmerControl(0,qnd::shimmerTone,-.4f);p.setMasterShimmerControl(0,qnd::shimmerLowCut,250);
    auto saved=xml(p);check(saved&&saved->getIntAttribute("schema")==5&&saved->getIntAttribute("shimmerControlsVersion")==1,"Versioned controls missing");
    p.newProgram();restore(p,*saved);check(xml(p)->isEquivalentTo(saved.get(),false),"Shimmer state roundtrip");
    const auto before=xml(p);
    for(const auto& key:{"shimmer.tone","shimmer.lowCut","shimmer.character"}){
        auto bad=std::make_unique<juce::XmlElement>(*saved);bad->getChildElement(8)->setAttribute(key,"nan");restore(p,*bad);
        check(xml(p)->isEquivalentTo(before.get(),false),"Malformed controls changed state");
    }
    auto missing=std::make_unique<juce::XmlElement>(*saved);missing->getChildElement(8)->removeAttribute("shimmer.lowCut");restore(p,*missing);
    check(xml(p)->isEquivalentTo(before.get(),false),"Incomplete controls changed state");
    auto fractional=std::make_unique<juce::XmlElement>(*saved);fractional->getChildElement(8)->setAttribute("shimmer.character",.5);restore(p,*fractional);
    check(xml(p)->isEquivalentTo(before.get(),false),"Fractional Character accepted");
    auto legacy=std::make_unique<juce::XmlElement>(*saved);legacy->removeAttribute("shimmerControlsVersion");
    legacy->getChildElement(8)->setAttribute("type",P::lushShimmer);
    for(int i=0;i<4;++i)legacy->getChildElement(8+i)->setAttribute("midiTypeMaximum",25);
    legacy->getChildElement(8)->setAttribute("shimmer.tone","nan");restore(p,*legacy);
    check(p.masterEffect(0)==P::lushShimmer&&p.masterAmount(0)==.31f,"Legacy effect migration");
    check(p.masterShimmerControls(0)==qnd::shimmerDefaults(),"Legacy state imported new controls");
    p.setMasterEffect(0,P::boundedShimmer);p.setMasterShimmerControl(0,qnd::shimmerCharacter,1);p.prepareToPlay(48000,256);
    check(p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerTone)),"Tone MIDI learn");cc(p,74,127);
    check(p.masterShimmerControls(0)[qnd::shimmerTone]==1&&p.midiCCForTarget(P::midiTargetShimmer(0,qnd::shimmerTone))==74,"Tone CC application");
    check(p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerLowCut)),"Low Cut MIDI learn");cc(p,71,127);
    check(p.masterShimmerControls(0)[qnd::shimmerLowCut]==1000,"Low Cut CC endpoint");
    p.setMasterShimmerControl(0,qnd::shimmerCharacter,2);
    check(!p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerPitch)),"Inactive octave control learned");
    check(p.masterShimmerControls(0)[qnd::shimmerLowCut]==10,"Vast authored low cut");
    p.setMasterEffect(0,P::off);check(!p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerTone)),"Inactive slot control learned");
    p.setMasterEffect(0,P::boundedShimmer);
    check(p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerTone)),"Pending Tone learn");
    p.setMasterEffect(0,P::off);cc(p,72,127);
    check(p.midiCCForTarget(P::midiTargetShimmer(0,qnd::shimmerTone))==74,"Inactive pending learn changed mapping");
    p.setMasterEffect(0,P::boundedShimmer);p.setMasterShimmerControl(0,qnd::shimmerCharacter,1);
    for(int c=1;c<qnd::shimmerControlCount;++c){
        const int target=P::midiTargetShimmer(0,c);check(p.beginMidiLearn(target),"Panel control MIDI learn");cc(p,80+c,0);
        check(p.masterShimmerControls(0)[size_t(c)]==qnd::shimmerMinimum[size_t(c)],"Panel MIDI lower bound");
        cc(p,80+c,127);check(p.masterShimmerControls(0)[size_t(c)]==qnd::shimmerMaximum[size_t(c)],"Panel MIDI upper bound");
    }
    check(p.beginMidiLearn(P::midiTargetShimmer(0,qnd::shimmerCharacter)),"Character MIDI learn");cc(p,80,127);
    check(p.masterShimmerControls(0)[0]==2&&p.masterShimmerControls(0)[qnd::shimmerReturn]==12,"MIDI Character / Return preservation");
    p.clearMidiLearn(P::midiTargetShimmer(0,qnd::shimmerCharacter));
    for(int c=1;c<qnd::shimmerControlCount;++c)p.clearMidiLearn(P::midiTargetShimmer(0,c));
    std::cout<<"PASS control defaults, reset, state rejection/migration and MIDI\n";
}
void ui(P& p){
    p.newProgram();
    for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id=="roland.sc55.native-map.msb000.pc001"){
        check(p.assignPatch(0,int(i)),"UI piano fixture");break;
    }
    if(p.layer(0).patch<0)for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){check(p.assignPatch(0,int(i)),"UI available-patch fixture");break;}
    check(p.layer(0).patch>=0,"No available patch for Layer Details lifecycle test");
    p.setMasterEffect(0,P::boundedShimmer);p.setMasterShimmerControl(0,qnd::shimmerCharacter,1);
    auto editor=p.createEditorIfNeeded();check(editor!=nullptr,"Editor");
    std::unique_ptr<juce::AudioProcessorEditor> owner(editor);
    editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);editor->setVisible(true);editor->grabKeyboardFocus();pump();
    const auto unopened=xml(p);
    auto* edit=dynamic_cast<juce::Button*>(find(*editor,"master.slot.1.edit"));check(edit&&edit->isVisible(),"Shimmer pictogram action");edit->onClick();pump();
    auto* panel=find(*editor,"master.shimmer.panel");auto* keyboard=find(*editor,"performance.keyboard");auto* rack=find(*editor,"master.panel");
    check(panel&&panel->isVisible()&&keyboard&&rack,"Floating editor controls absent");
    check(!panel->isCurrentlyModal()&&!panel->getBounds().intersects(keyboard->getBounds())&&!panel->getBounds().intersects(rack->getBounds()),"Floating panel obstructs keyboard/rack");
    check(!find(*panel,"master.shimmer.mix"),"Duplicate Mix in panel");
    auto* otherLayer=find(*editor,"layer.4");check(otherLayer!=nullptr,"Layer selection fixture");otherLayer->mouseDown(clickAt(*otherLayer));pump();
    check(panel->isVisible()&&int(panel->getProperties()["targetMasterSlot"])==0,"Ordinary layer selection retargeted or closed Details");
    check(xml(p)->isEquivalentTo(unopened.get(),false),"Opening and inspecting Details changed program state");
    panel->setTopLeftPosition(panel->getPosition().translated(8,8));const auto placed=panel->getPosition();
    auto* tone=dynamic_cast<juce::Slider*>(find(*panel,"master.shimmer.tone"));auto* cut=dynamic_cast<juce::Slider*>(find(*panel,"master.shimmer.lowCut"));
    check(tone&&cut,"Filter controls missing");tone->setValue(75,juce::sendNotificationSync);cut->setValue(180,juce::sendNotificationSync);
    check(p.masterShimmerControls(0)[qnd::shimmerTone]==.5f&&p.masterShimmerControls(0)[qnd::shimmerLowCut]==180,"Panel filter edits");
    auto& concrete=static_cast<qnd::Editor&>(*editor);panel->grabKeyboardFocus();
    check(concrete.keyPressed(juce::KeyPress('a'))&&p.keyboard.isNoteOn(2,72),"Typing keyboard blocked by panel");
    p.keyboard.noteOn(1,60,.5f);tone->setValue(25,juce::sendNotificationSync);check(p.keyboard.isNoteOn(1,60),"Panel edit interrupted mouse notes");p.keyboard.noteOff(1,60,0);
    tone->showTextBox();check(dynamic_cast<juce::TextInputTarget*>(juce::Component::getCurrentlyFocusedComponent())!=nullptr,"Parameter text entry missing");
    check(!concrete.keyPressed(juce::KeyPress('w'))&&!p.keyboard.isNoteOn(2,73),"Parameter typing played a note");tone->hideTextBox(true);
    p.resetMasterShimmerCharacter(0);p.keyboard.noteOff(2,72,0);pump();
    panel->grabKeyboardFocus();snapshot(*editor,"shimmer-open");
    check(concrete.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey))&&!panel->isVisible(),"Escape did not close panel");
    const auto closed=xml(p);edit->onClick();pump();
    check(panel->getPosition()==placed&&xml(p)->isEquivalentTo(closed.get(),false),"Reopening Details reset position or state");
    concrete.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    p.setMasterEffect(1,P::boundedShimmer);p.revision.fetch_add(1);pump();
    auto* second=dynamic_cast<juce::Button*>(find(*editor,"master.slot.2.edit"));check(second&&second->isVisible(),"Second slot edit");second->onClick();pump();
    check(panel->getPosition()==placed,"Explicit retarget reset Details position");
    tone=dynamic_cast<juce::Slider*>(find(*editor,"master.shimmer.tone"));tone->setValue(100,juce::sendNotificationSync);
    check(p.masterShimmerControls(1)[qnd::shimmerTone]==1&&p.masterShimmerControls(0)[qnd::shimmerTone]!=1,"Wrong slot edited");
    p.setMasterEffect(1,P::lushShimmer);pump();
    check(panel->isVisible()&&panel->getPosition()==placed&&int(panel->getProperties()["targetMasterSlot"])==1,"Model change closed, moved or retargeted Details");
    auto* firstLayer=find(*editor,"layer.1");check(firstLayer!=nullptr,"First layer fixture");firstLayer->mouseDown(clickAt(*firstLayer));pump();
    auto* layerDetails=dynamic_cast<juce::Button*>(find(*editor,"layer.selected.effect.1.details"));
    check(layerDetails&&layerDetails->isEnabled(),"Layer Details unavailable");const auto beforeLayer=xml(p);layerDetails->onClick();pump();
    check(int(panel->getProperties()["targetLayer"])==0&&bool(panel->getProperties()["targetActive"])
        &&xml(p)->isEquivalentTo(beforeLayer.get(),false),"Layer Details changed state or pinned wrong target");
    p.moveLayer(0,2);pump();check(int(panel->getProperties()["targetLayer"])==2,"Layer Details did not follow move");
    p.clearLayer(2);pump();check(panel->isVisible()&&!bool(panel->getProperties()["targetActive"]),"Cleared layer redirected or closed Details");
    second->onClick();pump();const auto saved=xml(p);restore(p,*saved);pump();
    check(panel->isVisible()&&!bool(panel->getProperties()["targetActive"]),"Program restore silently retargeted Details");
    const auto afterRestore=xml(p);tone->setValue(10,juce::sendNotificationSync);
    check(xml(p)->isEquivalentTo(afterRestore.get(),false),"Expired Details wrote into restored program");
    editor->setSize(1180,900);pump();snapshot(*editor,"shimmer-minimum");
    std::cout<<"PASS nonmodal floating UI, slot isolation, playable keyboard and numeric focus\n";
}
void audio(P& p){
    p.newProgram();int patch=-1;
    for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")&&p.patches()[i].program==1){patch=int(i);break;}
    check(patch>=0&&p.assignPatch(0,patch),"Audio fixture");p.setLayerGain(0,-12);p.setMasterEffect(0,P::boundedShimmer);p.setMasterShimmerControl(0,qnd::shimmerCharacter,1);
    p.prepareToPlay(48000,256);juce::AudioBuffer<float> buffer(2,256);juce::MidiBuffer midi;double energy=0;
    for(int b=0;b<400;++b){midi.clear();if(b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(90)),0);if(b==100)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
        if(b==150){p.setMasterShimmerControl(0,qnd::shimmerTone,1);p.setMasterShimmerControl(0,qnd::shimmerLowCut,500);}
        p.processBlock(buffer,midi);for(int ch=0;ch<2;++ch)for(int n=0;n<256;++n){const float x=buffer.getSample(ch,n);check(std::isfinite(x)&&std::abs(x)<.892f,"Unsafe Shimmer output");energy+=double(x)*x;}}
    check(energy>1e-4,"Silent integration");p.panicFromUI();midi.clear();p.processBlock(buffer,midi);check(buffer.getMagnitude(0,256)==0,"Panic retained Shimmer tail");
    std::cout<<"PASS integrated audio, live filters, protection and Panic\n";
}
void vst3(const juce::File& bundle){
    P source;source.newProgram();source.setMasterEffect(0,P::boundedShimmer);source.setMasterAmount(0,.31f);source.setMasterShimmerControl(0,qnd::shimmerCharacter,1);source.setMasterShimmerControl(0,qnd::shimmerReturn,5);
    bool assigned=false;for(size_t i=0;i<source.patches().size();++i)if(source.patches()[i].available&&source.patches()[i].id=="microsoft.gm98.msb000.pc001"){
        assigned=source.assignPatch(0,int(i));break;
    }check(assigned,"Actual VST3 musical fixture");
    const auto inner=state(source);juce::XmlElement wrapper("VST3PluginState");wrapper.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());
    juce::MemoryBlock saved;juce::AudioProcessor::copyXmlToBinary(wrapper,saved);
    juce::VST3PluginFormat format;juce::OwnedArray<juce::PluginDescription> descriptions;format.findAllTypesForFile(descriptions,bundle.getFullPathName());check(descriptions.size()==1,"VST3 scan");
    juce::String error;auto instance=format.createInstanceFromDescription(*descriptions[0],48000,256,error);check(instance!=nullptr,"VST3 create");
    qnd::tests::ScopedVst3ProviderLifetime providerLifetime;
    instance->setStateInformation(saved.getData(),int(saved.getSize()));instance->prepareToPlay(48000,256);
    check(xml(*instance)->isEquivalentTo(xml(source).get(),false),"Actual VST3 control restoration");
    std::unique_ptr<juce::AudioProcessorEditor> editor(instance->createEditorIfNeeded());check(editor!=nullptr,"VST3 editor");
#if JUCE_WINDOWS
    // The DLL's component tree is behind HWNDComponent. Query actual control
    // bounds and address only this fixture's HWND; retain native gestures.
    const auto previousForeground=GetForegroundWindow();
    editor->setTopLeftPosition(40,40);editor->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    editor->setVisible(true);editor->setSize(1340,940);editor->toFront(true);pump();
    const auto outer=static_cast<HWND>(editor->getPeer()->getNativeHandle());
    struct Windows{HWND root{},plugin{};int depth=0;} windows{outer};
    EnumChildWindows(outer,[](HWND candidate,LPARAM context)->BOOL{
        auto& w=*reinterpret_cast<Windows*>(context);RECT bounds{},root{};GetClientRect(candidate,&bounds);GetClientRect(w.root,&root);
        if(!IsWindowVisible(candidate)||bounds.right<root.right/2||bounds.bottom<root.bottom/2)return TRUE;
        int depth=0;for(auto parent=candidate;parent&&parent!=w.root;parent=GetParent(parent))++depth;
        if(depth>w.depth){w.plugin=candidate;w.depth=depth;}return TRUE;
    },reinterpret_cast<LPARAM>(&windows));
    check(windows.plugin&&windows.depth>=2,"Native Shimmer VST3 HWND absent");
    const auto foregroundThread=previousForeground?GetWindowThreadProcessId(previousForeground,nullptr):0;
    const auto fixtureThread=GetCurrentThreadId();
    const bool attached=foregroundThread&&foregroundThread!=fixtureThread&&AttachThreadInput(fixtureThread,foregroundThread,TRUE)!=FALSE;
    SetWindowPos(outer,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
    SetForegroundWindow(outer);SetActiveWindow(outer);SetFocus(windows.plugin);pump();
    if(attached)AttachThreadInput(fixtureThread,foregroundThread,FALSE);
    check(GetForegroundWindow()==outer&&GetFocus()==windows.plugin,"Native Shimmer activation failed");
    RECT client{};check(GetClientRect(windows.plugin,&client)!=0,"Native Shimmer client");
    std::unique_ptr<juce::AudioProcessorEditor> layout(source.createEditorIfNeeded());layout->setSize(1340,940);
    const auto click=[&](POINT point){
        check(point.x>=0&&point.x<client.right&&point.y>=0&&point.y<client.bottom,"Native Shimmer click outside client");
        const auto at=MAKELPARAM(point.x,point.y);
        SendMessageW(windows.plugin,WM_MOUSEMOVE,0,at);SendMessageW(windows.plugin,WM_LBUTTONDOWN,MK_LBUTTON,at);
        SendMessageW(windows.plugin,WM_LBUTTONUP,0,at);pump();
    };
    auto* edit=dynamic_cast<juce::Button*>(find(*layout,"master.slot.1.edit"));check(edit&&edit->isVisible(),"Linked Shimmer edit action");
    const auto initial=qnd::tests::readOwnedNativeVst3Controls(outer,windows.plugin);
    std::vector<qnd::tests::NativeVst3ControlBounds> edits;
    for(const auto& control:initial.controls)if(control.controlType==UIA_ButtonControlTypeId&&control.enabled&&!control.offscreen
        &&qnd::tests::native_vst3_detail::contains(control.help,L"Open effect Details while keeping"))edits.push_back(control);
    if(edits.size()!=1)throw std::runtime_error("Native Shimmer slot edit not uniquely identified\n"+initial.describe());
    click(edits.front().clientPoint());edit->onClick();
    auto* tone=dynamic_cast<juce::Slider*>(find(*layout,"master.shimmer.tone"));check(tone&&tone->isVisible(),"Linked Shimmer Tone control");
    check(tone->getSliderStyle()==juce::Slider::RotaryHorizontalVerticalDrag&&std::abs(tone->getValue()-50)<.01,"Shimmer native rotary fixture changed");
    const auto opened=qnd::tests::readOwnedNativeVst3Controls(outer,windows.plugin);
    const auto knob=opened.slider(L"Tone",L"Darken or brighten the reverb");
    const auto start=knob.clientPoint(.5,double(tone->getHeight()-22)*.5/tone->getHeight());
    const double scale=double(knob.client.right-knob.client.left)/tone->getWidth();
    const int delta=int(std::lround(.3*tone->getMouseDragSensitivity()*scale));
    check(start.x+delta<client.right,"Native Shimmer drag outside client");
    std::cout<<opened.windows<<"Shimmer edit "<<edits.front().describe()<<'\n'<<"Shimmer Tone "<<knob.describe()
        <<" drag="<<start.x<<','<<start.y<<" -> "<<start.x+delta<<','<<start.y<<" scale="<<scale<<'\n';
    SendMessageW(windows.plugin,WM_MOUSEMOVE,0,MAKELPARAM(start.x,start.y));
    SendMessageW(windows.plugin,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(start.x,start.y));
    for(int step=1;step<=15;++step)SendMessageW(windows.plugin,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(start.x+delta*step/15,start.y));
    SendMessageW(windows.plugin,WM_LBUTTONUP,0,MAKELPARAM(start.x+delta,start.y));pump();
    const auto after=xml(*instance);const double actualTone=after->getChildElement(8)->getDoubleAttribute("shimmer.tone");
    if(std::abs(actualTone-.6)>=.04)throw std::runtime_error("Native VST3 panel Tone edit not saved: "+std::to_string(actualTone)+'\n'+opened.describe());
    editor->setVisible(false);editor->removeFromDesktop();layout.reset();
    if(previousForeground&&IsWindow(previousForeground))SetForegroundWindow(previousForeground);
#endif
    editor.reset();
    for(int voice=0;voice<3;++voice)for(double rate:{44100.,48000.,96000.}){
        source.setMasterShimmerControl(0,qnd::shimmerCharacter,float(voice));source.setMasterAmount(0,1);
        source.setMasterShimmerControl(0,qnd::shimmerLowCut,voice==0?30.f:voice==1?1000.f:200.f);
        source.setMasterShimmerControl(0,qnd::shimmerTone,voice==0?0.f:voice==1?1.f:-.5f);
        const auto settings=state(source);juce::XmlElement host("VST3PluginState");host.createNewChildElement("IComponent")->addTextElement(settings.toBase64Encoding());
        juce::MemoryBlock bytes;juce::AudioProcessor::copyXmlToBinary(host,bytes);
        source.releaseResources();instance->releaseResources();source.setStateInformation(settings.getData(),int(settings.getSize()));
        instance->setStateInformation(bytes.getData(),int(bytes.getSize()));
        source.prepareToPlay(rate,256);instance->setRateAndBufferSizeDetails(rate,256);instance->prepareToPlay(rate,256);
        double energy=0;
        for(int block=0;block<360;++block){juce::AudioBuffer<float> a(2,256),b(2,256);juce::MidiBuffer ma,mb;
            if(block==0)ma.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(90)),17);
            if(block==40)ma.addEvent(juce::MidiMessage::noteOff(1,60),73);mb=ma;
            source.processBlock(a,ma);instance->processBlock(b,mb);
            for(int ch=0;ch<2;++ch)for(int n=0;n<256;++n){const float x=a.getSample(ch,n),y=b.getSample(ch,n);
                check(std::isfinite(y)&&std::abs(y)<.892f&&x==y,"Actual Shimmer VST3 audio differs from processor");energy+=double(y)*y;}
        }check(energy>1e-5,"Actual Shimmer VST3 silent wet path");
    }
    instance->releaseResources();std::cout<<"PASS actual VST3 controls, floating editor, state and 3 voices x 3 rates exact wet audio\n";
}
}
#include "EffectsRackTests.h"
#include "EffectRouteAudibilityTests.h"
#include "OctaverProcessorTests.h"
#include "RowsRackTests.h"
#include "MaximizerTests.h"
#include "MeterTypographyStudy.h"
#include "UiReadabilityAudit.h"
#include "MasterFooterNewSeeds.h"
#include "MasterFooterSolutionStudy.h"
#include "MasterRpgReadoutStudy.h"
#include "InstrumentStripPreview.h"
#include "Study76Preview.h"
#include "LatencyReentryTests.h"
#include "IntegrationVst3Tests.h"
#include "DuetMasterTest.h"
#include "Vst3ReadoutReview.h"
#include "ProgramPresetPreview.h"
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int runNativeChecks(int argc,char** argv){try{std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;
    if(argc==2&&std::string(argv[1])=="--master-slot-states-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Master states preview patch unavailable");p.prepareToPlay(48000,64);
        const int types[]={P::canvasHall1,P::boundedShimmer,P::off,P::fetCompressor};const float amounts[]={.35f,.27f,.35f,.48f};
        for(int i=0;i<4;++i){p.setMasterEffect(i,types[i]);p.setMasterAmount(i,amounts[i]);}
        p.setMasterRackControlForProgram(p.programGeneration(),1,0,1);p.preparePendingEffects();const auto before=state(p);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        if(state(p)!=before)throw std::runtime_error("Master state presentation changed the program");
        auto component=[&](int slot,const char* suffix){auto* c=find(*owner,"master.slot."+juce::String(slot+1)+suffix);if(!c)throw std::runtime_error("Master state control missing");return c;};
        const char* expected[]={"active","bypassed","empty","active"};
        for(int i=0;i<4;++i){const bool empty=i==2;
            if(component(i,"")->getProperties()["slot.state"].toString()!=expected[i]||component(i,".amount")->isVisible()==empty||component(i,".bypass")->isEnabled()==empty||component(i,".edit")->isEnabled()==empty||!component(i,".type")->isEnabled())throw std::runtime_error("Master slot state/availability mismatch");}
        auto* bypass=dynamic_cast<juce::Button*>(component(1,".bypass"));
        bypass->setToggleState(false,juce::dontSendNotification);bypass->onClick();pump();
        if(p.masterEffectsState(1).bypass()||component(1,"")->getProperties()["slot.state"].toString()!="active")throw std::runtime_error("Bypass enable did not restore active face");
        bypass->setToggleState(true,juce::dontSendNotification);bypass->onClick();pump();
        auto* amount=dynamic_cast<juce::Slider*>(component(1,".amount"));amount->setValue(47,juce::sendNotificationSync);pump();
        if(!p.masterEffectsState(1).bypass()||std::abs(p.masterAmount(1)-.47f)>.0001f||std::abs(p.masterAmount(0)-.35f)>.0001f)throw std::runtime_error("Bypassed settings are not independently editable");
        amount->setValue(27,juce::sendNotificationSync);auto* active=dynamic_cast<juce::Slider*>(component(0,".amount"));active->setValue(0,juce::sendNotificationSync);pump();
        if(component(0,"")->getProperties()["slot.state"].toString()!="active")throw std::runtime_error("Zero Amount was mislabeled as bypass");active->setValue(35,juce::sendNotificationSync);pump();
        auto* rack=find(*owner,"master.panel");if(!rack)throw std::runtime_error("Master state panel missing");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
            const auto image=owner->createComponentSnapshot(rack->getBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(minimum?"master-slot-states-minimum.png":"master-slot-states-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Master state PNG failed");}
        snapshot(*owner,"master-slot-states-context");auto* family=dynamic_cast<juce::ComboBox*>(component(2,".type"));family->setSelectedId(int(qnd::MasterEffectFamily::reverb)+1,juce::sendNotificationSync);p.preparePendingEffects();pump();
        if(p.masterEffect(2)==P::off||component(2,"")->getProperties()["slot.state"].toString()!="active"||!component(2,".edit")->isEnabled())throw std::runtime_error("Empty slot no longer accepts a family");
        std::cout<<"Master slot states preview captured; editing, bypass, empty admission and unchanged initial state passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--limiter-bypass-check"){
        for(double rate:{44100.,48000.,96000.}){qnd::OutputProtection protection;protection.prepare(rate,257,false);const int latency=protection.latency();
            auto run=[&](bool enabled,int frames,float& previous,bool transition){int position=0;const int sizes[]={1,7,64,257,31,128};int block=0;
                while(position<frames){const int n=std::min(sizes[block++%6],frames-position);std::array<float,257> l{},r{};l.fill(2);r.fill(-1);protection.process(l.data(),r.data(),n,enabled);
                    for(int i=0;i<n;++i){if(!std::isfinite(l[size_t(i)])||!std::isfinite(r[size_t(i)])||std::abs(l[size_t(i)]+2*r[size_t(i)])>1e-5f)throw std::runtime_error("Limiter bypass finite/stereo-link failure");
                        if(transition&&std::abs(l[size_t(i)]-previous)>.02f)throw std::runtime_error("Limiter toggle introduced a discontinuity");previous=l[size_t(i)];}position+=n;}
            };
            float sample=0;run(false,int(rate*.1),sample,false);
            if(std::abs(sample-2)>1e-4f||std::abs(protection.liveReductionDb())>1e-5f)throw std::runtime_error("Settled bypass still limits");
            run(true,int(rate*.08),sample,true);if(sample>.8f||protection.liveReductionDb()<7.f)throw std::runtime_error("Limiter did not re-engage");
            run(false,int(rate*.08),sample,true);if(std::abs(sample-2)>1e-4f||std::abs(protection.liveReductionDb())>1e-5f||protection.latency()!=latency)throw std::runtime_error("Bypass return/latency failure");
            protection.reset();std::array<float,257> badL{},badR{};badL.fill(std::numeric_limits<float>::infinity());badR.fill(std::numeric_limits<float>::quiet_NaN());protection.process(badL.data(),badR.data(),257,false);
            for(int i=0;i<257;++i)if(!std::isfinite(badL[size_t(i)])||!std::isfinite(badR[size_t(i)]))throw std::runtime_error("Bypass lost nonfinite sanitization");
        }
        P p;p.newProgram();if(!p.outputLimiterEnabled())throw std::runtime_error("Init limiter default is Off");const auto old=state(p);p.setOutputLimiterEnabled(false);const auto bypassed=state(p);
        p.setOutputLimiterEnabled(true);p.setStateInformation(bypassed.getData(),int(bypassed.getSize()));if(p.outputLimiterEnabled())throw std::runtime_error("Limiter bypass did not restore");
        p.setStateInformation(old.getData(),int(old.getSize()));if(!p.outputLimiterEnabled())throw std::runtime_error("Older/default state did not enable limiter");
        auto invalid=xml(p);invalid->setAttribute("outputLimiterEnabled","invalid");p.setOutputLimiterEnabled(false);restore(p,*invalid);if(p.outputLimiterEnabled())throw std::runtime_error("Invalid limiter state was accepted");
        p.newProgram();if(!p.outputLimiterEnabled())throw std::runtime_error("Init did not restore limiter On");
        std::cout<<"PASS limiter bypass: 3 rates, variable small blocks, smooth toggles, stereo link, latency, nonfinite sanitation and state migration\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--limiter-reference-capture"||std::string(argv[1])=="--limiter-reference-check")){
        juce::String result;
        for(double rate:{44100.,48000.,96000.}){qnd::OutputProtection protection;protection.prepare(rate,257);juce::MemoryOutputStream pcm;int position=0,block=0;
            const int sizes[]={1,7,64,257,31,128};
            while(position<16000){const int count=std::min(sizes[block++%6],16000-position);std::array<float,257> l{},r{};
                for(int i=0;i<count;++i){const double t=double(position+i)/rate;const float amplitude=(position+i)%4000<2000?.2f:4.f;l[size_t(i)]=amplitude*float(std::sin(t*2*juce::MathConstants<double>::pi*647));r[size_t(i)]=amplitude*float(std::sin(t*2*juce::MathConstants<double>::pi*791));}
                if(std::string(argv[1])=="--limiter-reference-capture")protection.process(l.data(),r.data(),count);else protection.process(l.data(),r.data(),count,true);
                pcm.write(l.data(),size_t(count)*sizeof(float));pcm.write(r.data(),size_t(count)*sizeof(float));position+=count;}
            result+=juce::String(rate,0)+" "+juce::SHA256(pcm.getData(),pcm.getDataSize()).toHexString()+"\n";
        }
        auto file=juce::File::getCurrentWorkingDirectory().getChildFile("limiter-enabled-reference.txt");
        if(std::string(argv[1])=="--limiter-reference-capture"){if(!file.replaceWithText(result))throw std::runtime_error("Limiter baseline write failed");}
        else {const auto golden=juce::File::getCurrentWorkingDirectory().getChildFile("limiter-enabled-golden.txt");
            if(!golden.existsAsFile()||golden.loadFileAsString().replace("\r\n","\n").trim()!=result.trim()){std::cout<<result;throw std::runtime_error("Enabled limiter differs from original baseline");}}
        std::cout<<result<<"PASS limiter reference\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--master-layout-preview"||std::string(argv[1])=="--master-style-study"||std::string(argv[1])=="--concept-b-preview")){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Master layout preview patch unavailable");p.prepareToPlay(48000,64);
        const int types[]={P::canvasHall1,P::boundedShimmer,P::fetCompressor,P::psxHall};const float amounts[]={.35f,.27f,.48f,.2f};
        for(int i=0;i<4;++i){p.setMasterEffect(i,types[i]);p.setMasterAmount(i,amounts[i]);}p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        auto* gain=dynamic_cast<juce::Slider*>(find(*owner,"master.gain"));auto* meter=find(*owner,"output.vu");auto* rail=find(*owner,"master.rail");auto* rack=find(*owner,"master.panel");
        auto* value=dynamic_cast<juce::Label*>(find(*owner,"output.gain.value"));if(!gain||!meter||!rail||!rack||!value)throw std::runtime_error("Master footer controls missing");
        gain->showTextBox();if(!value->getCurrentTextEditor())throw std::runtime_error("Gain readout lost numeric entry");value->getCurrentTextEditor()->setText("-12.0 dB");gain->hideTextBox(false);pump();
        if(p.masterGain()!=-12)throw std::runtime_error("Gain footer entry did not reach existing parameter");
        juce::AudioBuffer<float> buffer(2,64);
        for(int block=0;block<240;++block){buffer.clear();juce::MidiBuffer midi;if(block==0)for(int key:{48,55,60,64,67,72,76})midi.addEvent(juce::MidiMessage::noteOn(1,key,juce::uint8(127)),0);p.processBlock(buffer,midi);}pump();
        if(float(meter->getProperties()["meter.left.average"])<=-80)throw std::runtime_error("Master live preview was silent");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        auto crop=[&](const char* name,juce::Rectangle<int> bounds){const auto image=owner->createComponentSnapshot(bounds,true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(juce::String(name)+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Master layout PNG failed");};
        if(std::string(argv[1])=="--master-style-study"){
            const auto unchanged=state(p);const char* names[]={"A  Continuous glass","B  Console ledger","C  Axial stack"};
            auto* peakReadout=dynamic_cast<juce::Label*>(find(*owner,"output.level"));auto* grReadout=dynamic_cast<juce::Label*>(find(*owner,"output.reduction"));check(peakReadout&&grReadout,"Study readings unavailable");
            const auto peakText=peakReadout->getText(),grText=grReadout->getText();
            const int panelWidth=rail->getWidth()*2;juce::Image board(juce::Image::RGB,(panelWidth+24)*3+24,300,true);{juce::Graphics g(board);g.fillAll(juce::Colour(0xff111617));g.setFont(qnd::designFont(14,qnd::FontFace::uiStrong));
            for(int style=0;style<3;++style){owner->getProperties().set("master.console.style",style);owner->resized();pump();
                check(state(p)==unchanged,"Visual style study changed program state");
                auto* limiter=find(*owner,"output.limiter");check(limiter&&limiter->getY()>=owner->getLocalArea(value,value->getLocalBounds()).getBottom(),"Limiter is not below volume");
                peakReadout->setText(peakText,juce::dontSendNotification);grReadout->setText(grText,juce::dontSendNotification); // Same captured readings for style comparison.
                const auto footer=owner->createComponentSnapshot(rail->getBounds().withY(rail->getBottom()-122).withHeight(122),true,2.f);
                g.setColour(juce::Colour(0xffe1bc8c));g.drawText(names[style],24+style*(panelWidth+24),10,panelWidth,25,juce::Justification::centred,false);
                g.drawImageAt(footer,24+style*(panelWidth+24),43);
                const auto name="master-style-"+juce::String(style);crop(name.toRawUTF8(),rail->getBounds());snapshot(*owner,name+"-context");
                for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
                    const int fieldY=rail->getY()+int(meter->getProperties()["meter.field.y"]),fieldH=int(meter->getProperties()["meter.field.height"]);
                    check(gain->getY()+int(gain->getProperties()["fader.travel.top"])==fieldY&&gain->getY()+int(gain->getProperties()["fader.travel.bottom"])==fieldY+fieldH,"Study fader and signal field separated");
                    check(!gain->getBounds().intersects(limiter->getBounds()),"Gain hit area overlaps limiter");
                }
            }}
            juce::PNGImageFormat png;juce::MemoryOutputStream bytes;check(png.writeImageToStream(board,bytes)&&directory.getChildFile("master-style-comparison.png").replaceWithData(bytes.getData(),bytes.getDataSize()),"Style comparison PNG failed");
            owner->getProperties().set("master.console.style",1);owner->resized();pump();
        }
        for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
            const auto fieldY=rail->getY()+int(meter->getProperties()["meter.field.y"]),fieldH=int(meter->getProperties()["meter.field.height"]);
            if(gain->getY()+int(gain->getProperties()["fader.travel.top"])!=fieldY||gain->getY()+int(gain->getProperties()["fader.travel.bottom"])!=fieldY+fieldH)throw std::runtime_error("Master layout changed fader travel against signal field");
            if(std::abs(gain->getY()+gain->getPositionOfValue(20)-fieldY)>1||std::abs(gain->getY()+gain->getPositionOfValue(-60)-fieldY-fieldH)>1)throw std::runtime_error("Actual fader endpoints lost alignment");
            crop(minimum?"master-layout-rail-minimum":"master-layout-rail",rail->getBounds());crop(minimum?"master-layout-rack-minimum":"master-layout-rack",rack->getBounds());
            snapshot(*owner,minimum?"master-layout-minimum":"master-layout-context");}
        gain->setValue(20,juce::sendNotificationSync);pump();crop("master-layout-fader-top",rail->getBounds());
        gain->setValue(-60,juce::sendNotificationSync);pump();crop("master-layout-fader-floor",rail->getBounds());
        if(p.masterGain()!=-60)throw std::runtime_error("Master floor changed");
        auto* limiter=dynamic_cast<juce::Slider*>(find(*owner,"output.limiter"));if(!limiter||limiter->getValue()!=0||limiter->getInterval()!=.1)throw std::runtime_error("Limiter rotary default/range mismatch");
        limiter->showTextBox();auto* thresholdValue=dynamic_cast<juce::Label*>(find(*owner,"output.limiter.value"));check(thresholdValue&&thresholdValue->getCurrentTextEditor(),"Limiter threshold numeric entry missing");
        thresholdValue->getCurrentTextEditor()->setText("-8.0 dBFS");limiter->hideTextBox(false);pump();
        check(p.outputLimiterEnabled()&&p.outputLimiterThresholdDb()==-8&&limiter->getValue()==6,"Limiter typed threshold not connected");
        check(limiter->snapValue(-.2,juce::Slider::notDragging)==0,"Limiter drag has a fractional Off/On limbo");
        limiter->setValue(-.2,juce::sendNotificationSync);check(limiter->getValue()==-1,"Limiter accessibility value has a fractional Off/On limbo");
        limiter->setValue(6,juce::sendNotificationSync);gain->setValue(12,juce::sendNotificationSync);limiter->setValue(-1,juce::sendNotificationSync);
        if(p.outputLimiterEnabled())throw std::runtime_error("Limiter rotary did not bypass");
        check(p.outputLimiterThresholdDb()==-8,"Off detent discarded the saved threshold");
        for(int i=0;i<64;++i){buffer.clear();juce::MidiBuffer midi;p.processBlock(buffer,midi);}pump();
        if(std::abs(float(meter->getProperties()["meter.gr.live"]))>.0001f)throw std::runtime_error("Bypassed GR display did not settle to zero");
        crop("master-limiter-bypassed-rail",rail->getBounds());snapshot(*owner,"master-limiter-bypassed");
        limiter->mouseDoubleClick(clickAt(*limiter));if(!p.outputLimiterEnabled()||limiter->getValue()!=0||p.outputLimiterThresholdDb()!=-2)throw std::runtime_error("Limiter double-click did not restore original threshold");
        limiter->keyPressed(juce::KeyPress(juce::KeyPress::leftKey));if(p.outputLimiterEnabled())throw std::runtime_error("Limiter left-key detent did not bypass");
        limiter->keyPressed(juce::KeyPress(juce::KeyPress::rightKey));if(!p.outputLimiterEnabled())throw std::runtime_error("Limiter right-key detent did not enable");
        if(std::string(argv[1])=="--concept-b-preview"){
            check(p.beginMidiLearn(P::midiTargetLimiter()),"Concept B knob MIDI target missing");cc(p,23,127);pump();check(limiter->getValue()==22,"Concept B knob did not follow learned CC");cc(p,23,0);pump();check(limiter->getValue()==-1,"Concept B knob did not follow CC Off");p.clearMidiLearn(P::midiTargetLimiter());
            limiter->setValue(22,juce::sendNotificationSync);gain->setValue(6,juce::sendNotificationSync);p.panic();
            for(int block=0;block<240;++block){buffer.clear();juce::MidiBuffer midi;if(block==0)for(int key:{48,55,60,64,67})midi.addEvent(juce::MidiMessage::noteOn(1,key,juce::uint8(100)),0);p.processBlock(buffer,midi);}pump();
            crop("concept-b-master-rail",rail->getBounds());crop("concept-b-ledger-controls",rail->getBounds().withY(rail->getBottom()-190).withHeight(190));crop("concept-b-engraved-controls",rail->getBounds().withY(rail->getBottom()-190).withHeight(190));crop("concept-b-coherent-type",rail->getBounds().withY(rail->getBottom()-190).withHeight(190));crop("concept-b-alignment",rail->getBounds().withY(rail->getBottom()-190).withHeight(190));snapshot(*owner,"concept-b-context");
            for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
                check(!gain->getBounds().intersects(limiter->getBounds()),"Concept B gain hit area overlaps threshold knob");
                check(rail->getBounds().contains(limiter->getBounds())&&rail->getBounds().contains(owner->getLocalArea(value,value->getLocalBounds())),"Concept B controls escaped rail");
                const auto gainValue=owner->getLocalArea(value,value->getLocalBounds());auto* pk=find(*owner,"output.level");auto* gr=find(*owner,"output.reduction");
                check(pk&&gr&&gainValue.getBottom()<=pk->getY()&&pk->getX()>=limiter->getRight()&&gr->getX()==pk->getX()&&pk->getBottom()<=gr->getY(),"Concept B original GAIN/limiter/PK/GR compartment structure lost");
                auto glyphWidth=[](float size,qnd::FontFace face,const juce::String& text){juce::GlyphArrangement glyphs;glyphs.addLineOfText(qnd::designFont(size,face),text,0,0);return glyphs.getBoundingBox(0,-1,true).getWidth();};
                check(glyphWidth(36,qnd::FontFace::uiStrong,"-18.6")<=pk->getWidth()-1&&glyphWidth(36,qnd::FontFace::uiStrong,"12.4")<=gr->getWidth()-1,"Engraved figures would clip at native size");
                check(glyphWidth(20,qnd::FontFace::heading,"PK")<=pk->getWidth()-36&&glyphWidth(20,qnd::FontFace::ui,"dBFS")<=36,"Engraved captions/units would clip");
                check(glyphWidth(20,qnd::FontFace::heading,"GAIN")+glyphWidth(24,qnd::FontFace::uiStrong,"-60.0")+glyphWidth(20,qnd::FontFace::ui,"dB")+7<=value->getWidth(),"Centred gain group would clip");
                check(std::abs(gainValue.getCentreX()-rail->getBounds().getCentreX())<=1&&gainValue.getCentreY()==rail->getBottom()-167,"GAIN group lost centred row/column");
                check(glyphWidth(24,qnd::FontFace::uiStrong,"-24.0")+glyphWidth(20,qnd::FontFace::ui,"dBFS")+5<=thresholdValue->getWidth(),"Amber threshold would clip");
                check(owner->getLocalArea(thresholdValue,thresholdValue->getLocalBounds()).getBottom()-3==gr->getY()+54,"Lower threshold/GR baselines separated");
                if(minimum){crop("concept-b-master-minimum",rail->getBounds());snapshot(*owner,"concept-b-context-minimum");}}
        }
        std::cout<<"Master Concept B preview captured; numeric gain/threshold, fader travel, Off detent/keys/reset, learned CC, disjoint controls and live GR passed\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--chorus-return-check"){
        constexpr int control=qnd::originalChorusReturnControl;
        using Audio=std::array<std::vector<float>,2>;
        auto input=[](int at,int count){Audio out{std::vector<float>(size_t(count)),std::vector<float>(size_t(count))};
            for(int i=0;i<count;++i){out[0][size_t(i)]=float(.13*std::sin((at+i)*.071)+.03*std::cos((at+i)*.017));out[1][size_t(i)]=-.6f*out[0][size_t(i)];}return out;};
        auto render=[&](int rate,bool reordered,float db,float amount,bool bypass=false){qnd::BackendEffects fx;qnd::LayerEffectsState s;s.values[control]=db;s.values[45]=bypass?1.f:0.f;
            if(reordered)s.order={2,0,1,3,4,5};std::array<float,qnd::layerRackFamilyCount> amounts{};amounts[2]=amount;fx.prepare(rate,257);check(fx.prepareRack(s,&amounts),"Return fixture preparation");
            auto pcm=input(0,8192);for(int at=0;at<8192;at+=257){const auto count=size_t(std::min(257,8192-at));
                check(fx.processRack(std::span(pcm[0]).subspan(size_t(at),count),std::span(pcm[1]).subspan(size_t(at),count),amounts,s),"Return fixture render");}return pcm;};
        // At 60% Amount each native Mix is .3, both wet weights are .6,
        // dry is unity, and stereo compensation acts on the complete sum.
        const float directGain=std::pow(1.2f,-.6f);
        for(int rate:{41000,44100,48000,96000})for(bool reordered:{false,true}){
            const auto dry=input(0,8192),base=render(rate,reordered,0,.6f);double wetEnergy=0;
            for(float db:{-18.f,12.f}){const float gain=std::pow(10.f,db*.05f);const auto changed=render(rate,reordered,db,.6f);
                for(int ch=0;ch<2;++ch)for(size_t n=0;n<dry[0].size();++n){const float direct=dry[size_t(ch)][n]*directGain;
                    const float wet=base[size_t(ch)][n]-direct;wetEnergy+=double(wet)*wet;
                    check(std::abs(changed[size_t(ch)][n]-(direct+wet*gain))<2.e-7f,"Return changed dry or wet gain law");}}
            check(wetEnergy>1.e-5,"Return test lacked audible wet signal");
            for(float db:{-18.f,0.f,12.f}){check(render(rate,reordered,db,0)==dry,"Zero Amount changed dry signal");check(render(rate,reordered,db,.6f,true)==dry,"Bypass retained wet audio");}
            qnd::BackendEffects fx;qnd::LayerEffectsState s;if(reordered)s.order={2,0,1,3,4,5};std::array<float,qnd::layerRackFamilyCount> amounts{};amounts[2]=.6f;
            fx.prepare(rate,257);check(fx.prepareRack(s,&amounts),"Live Return fixture preparation");
            float gain=1,target=1,step=0;int remaining=0;
            for(int at=0;at<8192;){if(at==2048||at==4096||at==6144){s.values[control]=at==2048?12.f:at==4096?-18.f:0.f;
                    target=std::pow(10.f,s.values[control]*.05f);remaining=int(rate*.02);step=(target-gain)/remaining;}
                const int next=at<2048?2048:at<4096?4096:at<6144?6144:8192,count=std::min((at%2)?7:257,next-at);auto pcm=input(at,count);
                check(fx.processRack(pcm[0],pcm[1],amounts,s),"Live Return render");
                for(int n=0;n<count;++n){if(remaining>0){gain+=step;if(--remaining==0)gain=target;}
                    for(int ch=0;ch<2;++ch){const size_t t=size_t(at+n);const float direct=dry[size_t(ch)][t]*directGain,wet=base[size_t(ch)][t]-direct;
                        check(std::isfinite(pcm[size_t(ch)][size_t(n)])&&std::abs(pcm[size_t(ch)][size_t(n)]-(direct+wet*gain))<2.e-7f,"Live Return ramp/history discontinuity");
                        if(at+n>=6144+int(rate*.02))check(pcm[size_t(ch)][size_t(n)]==base[size_t(ch)][t],"Return to 0 dB did not regain exact baseline");}}at+=count;}
            s.values[control]=-6;fx.reset();auto restarted=input(0,257);check(fx.processRack(restarted[0],restarted[1],amounts,s),"Return Panic/reset render");
            const auto fresh=render(rate,reordered,-6,.6f);for(int ch=0;ch<2;++ch)check(std::equal(restarted[size_t(ch)].begin(),restarted[size_t(ch)].end(),fresh[size_t(ch)].begin()),"Reset did not preserve saved Return");
        }
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        check(patch>=0&&p.assignPatch(0,patch)&&p.assignPatch(1,patch),"Return UI patches unavailable");p.prepareToPlay(48000,64);
        p.setLayerEffect(0,2,.6f);const auto old=xml(p);check(!old->hasAttribute("effectsRackVersion"),"Default Return added a state extension");
        const auto generation=p.programGeneration(),token=p.layerIdentity(0);check(p.setLayerRackControlForProgram(generation,token,control,-6),"Original Return rejected");
        const auto saved=xml(p);check(saved->getIntAttribute("effectsRackVersion")==7,"Original Return missing version7 extension");
        P restored;restore(restored,*saved);check(restored.layerEffectsState(0).values[control]==-6,"Original Return not restored");
        auto version6=std::make_unique<juce::XmlElement>(*saved);version6->setAttribute("effectsRackVersion",6);for(int i=0;i<P::layerCount;++i){version6->getChildElement(i)->removeAttribute("rack.chorus.originalReturnDb");version6->getChildElement(i)->setAttribute("rack.chorus.returnDb",9);}
        restore(restored,*version6);check(restored.layerEffectsState(0).values[control]==0&&restored.layerEffectsState(0).values[51]==9,"Version6 leaked hidden Geometry Return into Original");
        auto invalid=std::make_unique<juce::XmlElement>(*saved);invalid->getChildElement(0)->setAttribute("rack.chorus.originalReturnDb",13);const auto beforeBad=state(restored);restore(restored,*invalid);check(state(restored)==beforeBad,"Invalid Return partially restored state");
        for(int i=0;i<P::layerCount;++i){if(i>1)check(p.assignPatch(i,patch),"Return CC layer unavailable");check(p.beginMidiLearn(P::midiTargetOriginalChorusReturn(i)),"Appended Return CC address unavailable");cc(p,30+i,127);
            check(p.layerEffectsState(i).values[control]==12,"Appended Return CC routed to wrong layer");p.clearMidiLearn(P::midiTargetOriginalChorusReturn(i));}
        check(p.setLayerRackControlForProgram(p.programGeneration(),token,control,-6),"Return scope fixture failed");p.moveLayer(0,1);check(p.layerIdentity(1)==token&&p.layerEffectsState(1).values[control]==-6,"Layer move lost Return");p.moveLayer(1,0);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.3.details"));check(edit,"Original Chorus Details missing");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* fader=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.originalChorus.return"));auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        check(panel&&fader&&model&&fader->isVisible(),"Duet Chorus Return face missing");
        check(model->getTextFromValue(0)=="Duet Chorus","Layer chorus selector label changed");
        fader->setValue(4.2,juce::sendNotificationSync);pump();check(std::abs(p.layerEffectsState(0).values[control]-4.2f)<.0001f,"Return fader not connected");
        fader->showTextBox();juce::Label* value=nullptr;for(auto* c:fader->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))value=l;check(value&&value->getCurrentTextEditor(),"Return typing missing");value->getCurrentTextEditor()->setText("-7.3 dB");fader->hideTextBox(false);pump();check(std::abs(p.layerEffectsState(0).values[control]+7.3f)<.0001f,"Return typing not connected");
        model->setValue(1,juce::sendNotificationSync);p.preparePendingEffects();pump();check(p.setLayerRackControlForProgram(p.programGeneration(),token,51,8),"Geometry Return rejected");model->setValue(0,juce::sendNotificationSync);p.preparePendingEffects();pump();
        check(std::abs(fader->getValue()+7.3)<.001&&p.layerEffectsState(0).values[51]==8,"Original/Geometry Returns coupled");
        fader->mouseDoubleClick(clickAt(*fader));pump();check(p.layerEffectsState(0).values[control]==0,"Return double-click reset failed");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();juce::MemoryOutputStream bytes;juce::PNGImageFormat png;
        check(png.writeImageToStream(panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f),bytes)&&directory.getChildFile("duet-chorus-return-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()),"Return PNG failed");snapshot(*owner,"duet-chorus-return-context");owner->setSize(1180,900);pump();snapshot(*owner,"duet-chorus-return-minimum");
        std::cout<<"Duet Chorus Return: wet-only scaling, 20ms ramps, unity recovery, zero/bypass, reset, migration, validation, eight CC addresses, moving layers, independent Geometry, native edits and screenshot passed\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--chorus-return-reference-capture"||std::string(argv[1])=="--chorus-return-reference-check")){
        const auto file=juce::File::getCurrentWorkingDirectory().getChildFile("chorus-return-golden.txt");
        const auto historical=juce::StringArray::fromLines(file.loadFileAsString().trim());
        check(historical.size()==72,"Missing original chorus reference cases");
        juce::String result;
        int row=0;
        for(int rate:{44100,48000,96000})for(int kind:{0,1,2})for(bool sc55:{false,true})for(int block:{1,7,64,257}){
            qnd::LayerEffectsState s;s.values[51]=6; // Hidden Geometry Return must not colour Duet.
            if(kind==1)s.order={2,0,1,3,4,5};if(kind==2)s.values[44]=1;
            qnd::BackendEffects fx;fx.prepare(rate,257,sc55);std::array<float,qnd::layerRackFamilyCount> amounts{};amounts[2]=.6f;
            check(fx.prepareRack(s,&amounts),"Chorus reference preparation failed");juce::MemoryOutputStream pcm;
            qnd::StudioChorus duet;duet.prepare(rate);duet.setMix(.3f,.3f);
            for(int at=0;at<8192;at+=block){const int count=std::min(block,8192-at);std::vector<float> left(size_t(count),0.f),right(size_t(count),0.f);
                for(int i=0;i<count;++i){left[size_t(i)]=float(.13*std::sin((at+i)*.071)+.03*std::cos((at+i)*.017));right[size_t(i)]=-.6f*left[size_t(i)];}
                std::vector<std::array<float,2>> expected;
                if(kind!=2){
                    expected.reserve(size_t(count));
                    for(int i=0;i<count;++i)expected.push_back(duet.process(left[size_t(i)],right[size_t(i)]));
                }
                check(fx.processRack(left,right,amounts,s),"Chorus reference render failed");
                if(kind!=2)for(int i=0;i<count;++i)
                    check(left[size_t(i)]==expected[size_t(i)][0]&&right[size_t(i)]==expected[size_t(i)][1],
                          "Rack output differs from the Duet Chorus processor");
                pcm.write(left.data(),size_t(count)*sizeof(float));pcm.write(right.data(),size_t(count)*sizeof(float));}
            const auto key=juce::String(rate)+" "+juce::String(kind)+" "+juce::String(int(sc55))+" "+juce::String(block)+" ";
            const auto entry=key+juce::SHA256(pcm.getData(),pcm.getDataSize()).toHexString();
            check(historical[row].startsWith(key),"Original chorus reference case order changed");
            if(kind==2)check(historical[row]==entry,"Geometry Chorus waveform changed");
            else check(historical[row]!=entry,"Layer rack still rendered the historical chorus waveform");
            result+=entry+"\n";
            ++row;
        }
        if(std::string(argv[1])=="--chorus-return-reference-capture")
            check(file.getSiblingFile("duet-chorus-rack-capture.txt").replaceWithText(result),"Duet Chorus capture write failed");
        std::cout<<"48 Duet Chorus rack references and 24 Geometry Chorus historical hashes passed\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--lush-shimmer-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        check(patch>=0&&p.assignPatch(0,patch),"Lush preview patch unavailable");p.prepareToPlay(48000,64);
        p.setMasterEffect(0,P::boundedShimmer);p.setMasterShimmerControlForProgram(p.programGeneration(),0,qnd::shimmerMotion,.61f);
        const auto drenched=p.masterShimmerControls(0);p.setMasterEffect(0,P::lushShimmer);p.setMasterAmount(0,.35f);p.setMasterEffect(1,P::psxHall);p.preparePendingEffects();
        const auto other=p.masterEffectsState(1).values;const float otherAmount=p.masterAmount(1);const auto initial=state(p);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));check(edit,"Lush Details unavailable");
        const double start=juce::Time::getMillisecondCounterHiRes();edit->onClick();const double firstOpen=juce::Time::getMillisecondCounterHiRes()-start;pump();
        check(state(p)==initial,"Opening Lush Details changed program state");
        auto* panel=find(*owner,"master.shimmer.panel");auto* graph=find(*owner,"effects.details.lush.space");
        auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* amount=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.lush.return"));auto* rack=dynamic_cast<juce::Slider*>(find(*owner,"master.slot.1.amount"));
        auto* bypass=dynamic_cast<juce::Button*>(find(*owner,"effects.details.bypass"));auto* character=find(*owner,"master.shimmer.character.rotary");auto* reset=find(*owner,"master.shimmer.reset");
        check(panel&&graph&&model&&amount&&rack&&bypass&&character&&reset,"Lush console controls missing");
        auto checkFace=[&]{check(p.masterEffect(0)==P::lushShimmer&&graph->isVisible()&&amount->isVisible(),"Lush face not restored");
            check(!character->isVisible()&&!reset->isVisible()&&!find(*owner,"effects.details.body")->isVisible(),"Lush exposed inactive Drenched controls/prose");
            check(panel->getLocalBounds().contains(graph->getBounds())&&panel->getLocalBounds().contains(amount->getBounds()),"Lush controls clipped");};checkFace();
        auto* octave=dynamic_cast<juce::Label*>(find(*owner,"effects.details.lush.octave"));auto* predelay=dynamic_cast<juce::Label*>(find(*owner,"effects.details.lush.predelay"));
        check(octave&&octave->getText()=="+12 st"&&predelay&&predelay->getText()=="38 ms","Lush fixed readouts disagree with core");
        amount->setValue(47,juce::sendNotificationSync);pump();check(std::abs(p.masterAmount(0)-.47f)<.0001f&&rack->getValue()==47,"Lush Return did not reach rack");
        rack->setValue(27,juce::sendNotificationSync);pump();check(amount->getValue()==27,"Lush rack did not update Return");
        amount->showTextBox();juce::Label* value=nullptr;for(auto* c:amount->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))value=l;
        check(value&&value->getCurrentTextEditor(),"Lush Return numeric entry unavailable");value->getCurrentTextEditor()->setText("63%");amount->hideTextBox(false);pump();
        check(std::abs(p.masterAmount(0)-.63f)<.0001f,"Lush Return numeric entry failed");
        for(bool off:{true,false}){bypass->setToggleState(off,juce::dontSendNotification);bypass->onClick();pump();check(p.masterEffectsState(0).bypass()==off&&std::abs(p.masterAmount(0)-.63f)<.0001f,"Lush bypass changed Return");}
        for(int choice:{0,1}){model->setValue(choice,juce::sendNotificationSync);p.preparePendingEffects();pump();
            check(p.masterEffect(0)==(choice?P::lushShimmer:P::boundedShimmer)&&p.masterShimmerControls(0)==drenched,"Lush/Drenched switch altered hidden settings");
            check(character->isVisible()==!choice&&reset->isVisible()==!choice,"Lush/Drenched controls visibility mismatch");}checkFace();
        check(p.beginMidiLearn(P::midiTargetMasterAmount(0)),"Lush Return CC target unavailable");cc(p,21,127);pump();check(amount->getValue()==100&&rack->getValue()==100,"Lush existing CC did not update both views");
        check(p.masterEffectsState(1).values==other&&p.masterAmount(1)==otherAmount,"Lush controls crossed slots");
        amount->setValue(35,juce::sendNotificationSync);pump();auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        juce::MemoryOutputStream bytes;juce::PNGImageFormat png;check(png.writeImageToStream(panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f),bytes),"Lush PNG encode failed");
        check(directory.getChildFile("lush-shimmer-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()),"Lush PNG write failed");snapshot(*owner,"lush-shimmer-context");
        owner->setSize(1180,900);pump();check(owner->getLocalBounds().contains(panel->getBounds()),"Lush minimum-editor clipping");snapshot(*owner,"lush-shimmer-minimum");
        std::cout<<"Lush Shimmer preview captured; unchanged initial state, Return, typing, bypass, CC, fixed readouts, Drenched preservation and slot scope passed; first-open callback "<<firstOpen<<" ms (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--psx-reverb-preview"){
        if(!qnd::masterEffectAvailable(P::psxRoom)){
            std::cout<<"Console reverb preview requires a build with Console FX enabled\n";
            return 0;
        }
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        check(patch>=0&&p.assignPatch(0,patch),"PSX preview patch unavailable");p.prepareToPlay(48000,64);
        p.setMasterEffect(0,P::psxHall);p.setMasterAmount(0,.35f);p.setMasterEffect(1,P::psxHall);p.preparePendingEffects();
        const auto other=p.masterEffectsState(1).values;const float otherAmount=p.masterAmount(1);const auto initial=state(p);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));check(edit,"PSX Details unavailable");edit->onClick();pump();
        check(state(p)==initial,"Opening PSX Details changed program state");
        auto* panel=find(*owner,"master.shimmer.panel");auto* graph=find(*owner,"effects.details.psx.space");
        auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* amount=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.psx.return"));
        auto* rack=dynamic_cast<juce::Slider*>(find(*owner,"master.slot.1.amount"));
        auto* bypass=dynamic_cast<juce::Button*>(find(*owner,"effects.details.bypass"));
        check(panel&&graph&&model&&amount&&rack&&bypass,"PSX console controls missing");
        check(model->getInterval()==1&&amount->getSliderStyle()==juce::Slider::LinearVertical,"PSX rotary/fader gestures changed");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        auto capture=[&](juce::Component& component,const juce::String& name){juce::MemoryOutputStream bytes;juce::PNGImageFormat png;
            check(png.writeImageToStream(component.createComponentSnapshot(component.getLocalBounds(),true,2.f),bytes),"PSX PNG encode failed");
            check(directory.getChildFile(name+".png").replaceWithData(bytes.getData(),bytes.getDataSize()),"PSX PNG write failed");};
        std::vector<juce::MemoryBlock> responses;double slowest=0;
        const char* names[]={"Room","Studio A","Studio B","Studio C","Hall","Space","Echo","Delay","Pipe"};
        for(int choice=0;choice<9;++choice){const double start=juce::Time::getMillisecondCounterHiRes();model->setValue(choice,juce::sendNotificationSync);
            slowest=std::max(slowest,juce::Time::getMillisecondCounterHiRes()-start);p.preparePendingEffects();pump();
            check(p.masterEffect(0)==P::psxRoom+choice&&model->getTextFromValue(model->getValue())==names[choice],"PSX Model identity/readout mismatch");
            check(graph->isVisible()&&amount->isVisible()&&panel->getLocalBounds().contains(graph->getBounds())&&panel->getLocalBounds().contains(amount->getBounds()),"PSX layout clipping");
            juce::MemoryOutputStream bytes;juce::PNGImageFormat png;check(png.writeImageToStream(graph->createComponentSnapshot(graph->getLocalBounds()),bytes),"PSX graph encode failed");
            for(const auto& prior:responses)check(prior!=bytes.getMemoryBlock(),"PSX models produced identical response graphics");responses.push_back(bytes.getMemoryBlock());
            capture(*panel,"psx-reverb-"+juce::String(choice));}
        amount->setValue(47,juce::sendNotificationSync);pump();check(std::abs(p.masterAmount(0)-.47f)<.0001f&&rack->getValue()==47,"PSX Return did not reach rack");
        rack->setValue(27,juce::sendNotificationSync);pump();check(amount->getValue()==27,"PSX rack did not update Return");
        amount->showTextBox();juce::Label* value=nullptr;for(auto* c:amount->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))value=l;
        check(value&&value->getCurrentTextEditor(),"PSX Return numeric entry unavailable");value->getCurrentTextEditor()->setText("63%");amount->hideTextBox(false);pump();
        check(std::abs(p.masterAmount(0)-.63f)<.0001f,"PSX Return numeric entry failed");
        for(bool off:{true,false}){bypass->setToggleState(off,juce::dontSendNotification);bypass->onClick();pump();
            check(p.masterEffectsState(0).bypass()==off&&std::abs(p.masterAmount(0)-.63f)<.0001f,"PSX bypass changed Return");}
        check(p.beginMidiLearn(P::midiTargetMasterAmount(0)),"PSX Return CC target missing");cc(p,21,127);pump();
        check(amount->getValue()==100&&rack->getValue()==100,"PSX existing CC did not reach Return and rack");
        check(p.masterEffectsState(1).values==other&&p.masterAmount(1)==otherAmount,"PSX controls crossed slots");
        model->setValue(4,juce::sendNotificationSync);p.preparePendingEffects();amount->setValue(35,juce::sendNotificationSync);pump();capture(*panel,"psx-reverb-panel");snapshot(*owner,"psx-reverb-context");
        owner->setSize(1180,900);pump();check(owner->getLocalBounds().contains(panel->getBounds()),"PSX minimum-editor panel clipping");snapshot(*owner,"psx-reverb-minimum");
        std::cout<<"PSX console preview captured; nine distinct responses, Model, Return, typing, bypass, CC and slot scope passed; slowest model callback "<<slowest<<" ms (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--reverb-family-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Reverb preview patch unavailable");p.prepareToPlay(48000,64);
        p.setMasterEffect(0,P::longHall);p.setMasterEffect(1,P::lushHall);p.preparePendingEffects();
        const auto other=p.masterEffectsState(1).values;const auto otherAmount=p.masterAmount(1);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));if(!edit)throw std::runtime_error("Reverb Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* amount=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.reverb.amount"));auto* rack=dynamic_cast<juce::Slider*>(find(*owner,"master.slot.1.amount"));
        auto* bypass=dynamic_cast<juce::Button*>(find(*owner,"effects.details.bypass"));
        if(!panel||!model||!amount||!rack||!bypass)throw std::runtime_error("Reverb linked controls missing");
        const int types[]={P::longHall,P::reverb,P::lushHall,P::dmsynthWin98Default};
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(int choice:{1,2,3}){model->setValue(choice,juce::sendNotificationSync);p.preparePendingEffects();pump();
            if(p.masterEffect(0)!=types[choice]||!amount->isVisible())throw std::runtime_error("Reverb family/Amount visibility mismatch");
            amount->setValue(47,juce::sendNotificationSync);pump();
            if(std::abs(p.masterAmount(0)-.47f)>.0001f||rack->getValue()!=47)throw std::runtime_error("Details Amount did not update the rack");
            rack->setValue(27,juce::sendNotificationSync);pump();if(amount->getValue()!=27)throw std::runtime_error("Rack Amount did not update Details");
            amount->showTextBox();juce::Label* value=nullptr;for(auto* c:amount->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))value=l;
            if(!value||!value->getCurrentTextEditor())throw std::runtime_error("Reverb numeric entry unavailable");value->getCurrentTextEditor()->setText("63%");amount->hideTextBox(false);pump();
            if(std::abs(p.masterAmount(0)-.63f)>.0001f)throw std::runtime_error("Reverb numeric entry did not commit");
            for(bool off:{true,false}){bypass->setToggleState(off,juce::dontSendNotification);bypass->onClick();pump();
                if(p.masterEffectsState(0).bypass()!=off||std::abs(p.masterAmount(0)-.63f)>.0001f)throw std::runtime_error("Reverb bypass changed Amount");}
            if(p.masterEffectsState(1).values!=other||p.masterAmount(1)!=otherAmount)throw std::runtime_error("Reverb control crossed master slots");
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("reverb-family-"+juce::String(types[choice])+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Reverb PNG failed");
        }
        if(!p.beginMidiLearn(P::midiTargetMasterAmount(0)))throw std::runtime_error("Reverb Amount MIDI target unavailable");cc(p,21,127);pump();
        if(amount->getValue()!=100||rack->getValue()!=100)throw std::runtime_error("Reverb existing CC updates did not reach both views");
        snapshot(*owner,"reverb-family-context");owner->setSize(1180,900);pump();snapshot(*owner,"reverb-family-minimum");
        std::cout<<"Reverb family previews captured; linked Amount, typing, bypass, CC updates and slot scope passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--long-hall-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Long Hall preview patch unavailable");p.prepareToPlay(48000,64);
        p.setMasterEffect(0,P::longHall);p.setMasterEffect(1,P::longHall);p.preparePendingEffects();
        const auto other=p.masterEffectsState(1).values;const auto amount=p.masterAmount(0);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));if(!edit)throw std::runtime_error("Long Hall Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* length=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.master.hall.length"));
        if(!panel||!model||!length||!length->isVisible()||length->getSliderStyle()!=juce::Slider::RotaryHorizontalVerticalDrag)throw std::runtime_error("Long Hall console controls missing");
        for(double value:{1.,12.,6.2}){length->setValue(value,juce::sendNotificationSync);pump();
            if(std::abs(p.masterEffectsState(0).values[1]-float(value))>.0001f||p.masterEffectsState(1).values!=other||p.masterAmount(0)!=amount)throw std::runtime_error("Long Hall Length binding or slot scope failed");}
        const int types[]={P::longHall,P::reverb,P::lushHall,P::dmsynthWin98Default};
        for(int choice:{1,2,3,0}){model->setValue(choice,juce::sendNotificationSync);p.preparePendingEffects();pump();
            if(p.masterEffect(0)!=types[choice]||!model->isVisible())throw std::runtime_error("Reverb Model rotary cannot switch and return");}
        length=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.master.hall.length"));if(!length||!length->isVisible())throw std::runtime_error("Long Hall Length did not return");
        length->setValue(9,juce::sendNotificationSync);length->mouseDoubleClick(clickAt(*length));pump();
        if(std::abs(p.masterEffectsState(0).values[1]-6.2f)>.0001f)throw std::runtime_error("Long Hall default reset changed");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("long-hall-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Long Hall PNG failed");
        snapshot(*owner,"long-hall-context");owner->setSize(1180,900);pump();snapshot(*owner,"long-hall-minimum");
        std::cout<<"Long Hall console preview captured; Length, reset, family selector and slot scope passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--octaver-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch)||!p.assignPatch(1,patch))throw std::runtime_error("Octaver preview patch unavailable");p.prepareToPlay(48000,64);
        const auto generation=p.programGeneration(),token=p.layerIdentity(0);p.setLayerRackControlForProgram(generation,token,qnd::octaverModelControl,1);p.preparePendingEffects();
        const auto other=p.layerEffectsState(1).values;const auto speed=p.layerEffectsState(0).values[qnd::warbleSpeedControl],tolerance=p.layerEffectsState(0).values[qnd::warbleToleranceControl];
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.6.details"));if(!edit)throw std::runtime_error("Octaver Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* recipe=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* pitch=dynamic_cast<juce::Label*>(find(*owner,"effects.details.octaver.pitch"));auto* formant=dynamic_cast<juce::Label*>(find(*owner,"effects.details.octaver.formant"));
        if(!panel||!recipe||!recipe->isVisible()||!pitch||!formant||pitch->isEditable()||formant->isEditable())throw std::runtime_error("Octaver recipe/readouts missing or editable");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(int choice:{1,2,3,4,0,4}){
            recipe->setValue(choice,juce::sendNotificationSync);p.preparePendingEffects();pump();
            const auto expectedPitch=choice==0?juce::String::fromUTF8("—"):choice==1||choice==4?juce::String::fromUTF8("−12 st"):juce::String("+12 st");
            const auto expectedFormant=choice==0?juce::String::fromUTF8("—"):juce::String(choice>=3?"Raised":"Neutral");
            const auto s=p.layerEffectsState(0);
            if(s.model(5)!=choice||pitch->getText()!=expectedPitch||formant->getText()!=expectedFormant||s.values[qnd::warbleSpeedControl]!=speed||s.values[qnd::warbleToleranceControl]!=tolerance||p.layerEffectsState(1).values!=other)throw std::runtime_error("Octaver recipe/readout or preserved layer controls mismatch");
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("octaver-"+juce::String(choice)+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Octaver PNG failed");
        }
        snapshot(*owner,"octaver-context");owner->setSize(1180,900);pump();snapshot(*owner,"octaver-minimum");
        p.releaseResources();p.prepareToPlay(32000,64);pump();auto* status=dynamic_cast<juce::Label*>(find(*panel,"effects.details.status"));
        if(!status||!status->isVisible()||status->getText()!="Supports 44.1, 48, 88.2 and 96 kHz")throw std::runtime_error("Octaver unsupported-rate indication missing");
        recipe->setValue(1,juce::sendNotificationSync);pump();if(p.layerEffectsState(0).model(5)!=4||recipe->getValue()!=4)throw std::runtime_error("Octaver rotary bypassed rate admission");
        snapshot(*owner,"octaver-unavailable");recipe->setValue(0,juce::sendNotificationSync);pump();if(p.layerEffectsState(0).model(5)!=0)throw std::runtime_error("Unavailable Octaver cannot switch Off");
        std::cout<<"Octaver five-recipe preview captured; readouts, layer scope and rate gating passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--warbler-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch)||!p.assignPatch(1,patch))throw std::runtime_error("Warbler preview patch unavailable");p.prepareToPlay(48000,64);
        const auto generation=p.programGeneration(),token=p.layerIdentity(0);p.setLayerRackControlForProgram(generation,token,qnd::layerRackOffsets[4],1);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.5.details"));if(!edit)throw std::runtime_error("Warbler Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* profile=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));if(!panel||!profile||!profile->isVisible())throw std::runtime_error("Warbler profile rotary missing");
        const auto other=p.layerEffectsState(1).values;
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(int choice:{1,2,0,2}){
            profile->setValue(choice,juce::sendNotificationSync);p.preparePendingEffects();pump();
            auto* speed=dynamic_cast<juce::Slider*>(find(*panel,"effects.details.layer.warble.speed"));auto* tolerance=dynamic_cast<juce::Slider*>(find(*panel,"effects.details.layer.warble.tolerance"));
            if(p.layerEffectsState(0).model(4)!=choice||!speed||!tolerance||!speed->isVisible()||!tolerance->isVisible()||speed->isEnabled()!=(choice!=0)||tolerance->isEnabled()!=(choice!=0))throw std::runtime_error("Warbler profile/control gating mismatch");
            for(auto* control:{speed,tolerance})
                if(control->getMinimum()!=0||control->getMaximum()!=100||!control->getTextFromValue(100).endsWith("%"))
                    throw std::runtime_error("Warbler must display the full percent scale");
            if(choice){
                if(speed->getDoubleClickReturnValue()!=(choice==2?100:80)
                    ||tolerance->getDoubleClickReturnValue()!=(choice==2?0:80))
                    throw std::runtime_error("Warbler reset position changed the model default");
                speed->setValue(0,juce::sendNotificationSync);
                tolerance->setValue(100,juce::sendNotificationSync);
                const auto endpoints=p.layerEffectsState(0);
                if(endpoints.values[qnd::warbleSpeedControl]!=50||endpoints.values[qnd::warbleToleranceControl]!=100)
                    throw std::runtime_error("Warbler percent endpoints changed the DSP range");
                speed->setValue(speed->getValueFromText("62%"),juce::sendNotificationSync);
                tolerance->setValue(tolerance->getValueFromText("44%"),juce::sendNotificationSync);pump();
                const auto s=p.layerEffectsState(0);if(s.values[qnd::warbleSpeedControl]!=81||s.values[qnd::warbleToleranceControl]!=72||p.layerEffectsState(1).values!=other)throw std::runtime_error("Warbler knob binding or layer scope failed");}
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("warbler-"+juce::String(choice)+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Warbler PNG failed");
        }
        snapshot(*owner,"warbler-context");owner->setSize(1180,900);pump();snapshot(*owner,"warbler-minimum");
        std::cout<<"Warbler three-profile preview captured; knob binding and layer scope passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--row-value-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch)||!p.assignPatch(1,patch))throw std::runtime_error("Row preview patch unavailable");p.prepareToPlay(48000,64);p.setLayerGain(0,-24);
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        auto* slider=dynamic_cast<juce::Slider*>(find(*owner,"layer.1.gain"));juce::Label* value=nullptr;if(slider)for(auto* c:slider->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))value=l;
        if(!slider||!value)throw std::runtime_error("Row number field unavailable");
        const auto other=p.layer(1).gain;auto down=clickAt(*value);value->mouseDown(down);auto drag=down.withNewPosition(down.position+juce::Point<float>{30,0});value->mouseDrag(drag);static_cast<juce::Component*>(value)->mouseUp(drag);pump();
        if(p.layer(0).gain<=-24||p.layer(1).gain!=other||bool(slider->getProperties()["qnd.valueDrag"]))throw std::runtime_error("Number drag failed or crossed layer scope");
        static_cast<juce::Component*>(value)->mouseDoubleClick(down);auto* text=value->getCurrentTextEditor();if(!text)throw std::runtime_error("Number double-click did not open entry");text->setText("-18.0 dB");value->hideEditor(false);pump();
        if(std::abs(p.layer(0).gain+18)>.001f)throw std::runtime_error("Typed row value did not commit");
        for(const auto* id:{"layer.1.pan","layer.1.transpose"}){
            auto* target=dynamic_cast<juce::Slider*>(find(*owner,id));juce::Label* number=nullptr;
            if(target)for(auto* c:target->getChildren())if(auto* l=dynamic_cast<juce::Label*>(c))number=l;
            if(!number)throw std::runtime_error("Row parameter number missing");
            const auto before=target->getValue();auto start=clickAt(*number);number->mouseDown(start);auto move=start.withNewPosition(start.position+juce::Point<float>{30,0});number->mouseDrag(move);static_cast<juce::Component*>(number)->mouseUp(move);pump();
            if(target->getValue()<=before||bool(target->getProperties()["qnd.valueDrag"])||p.layer(1).pan!=0||p.layer(1).transpose!=0)throw std::runtime_error("Pan/transpose number drag failed or crossed layer scope");
            target->setValue(0,juce::sendNotificationSync);
        }
        value->mouseDown(down);value->mouseDrag(drag); // Capture actual active feedback, then release.
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        auto* row=find(*owner,"layer.1");const auto image=owner->createComponentSnapshot(row->getBounds().expanded(0,3),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("row-value-active.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Row PNG failed");static_cast<juce::Component*>(value)->mouseUp(drag);pump();snapshot(*owner,"row-value-context");
        std::cout<<"Row number drag and typed entry preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--instrument-details-preview"||std::string(argv[1])=="--instrument-behavior-preview")){
        const bool behavior=std::string(argv[1])=="--instrument-behavior-preview";
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Details preview patch unavailable");p.prepareToPlay(48000,64);
        if(behavior){if(!p.beginMidiLearn(P::midiTargetLayerGain(0)))throw std::runtime_error("Level Learn unavailable");cc(p,21,100);if(!p.beginMidiLearn(P::midiTargetLayerPan(0)))throw std::runtime_error("Pan Learn unavailable");cc(p,22,64);}
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        const auto before=state(p);const auto profile=p.patchControlProfile(0);
        auto button=[&](const juce::String& id){auto* b=dynamic_cast<juce::Button*>(find(*owner,id));if(!b)throw std::runtime_error("Details action unavailable");return b;};
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        auto capture=[&](const char* name){auto* panel=find(*owner,"details.panel");if(!panel)throw std::runtime_error("Details panel missing");
            const auto& props=panel->getProperties();juce::Rectangle<int> r{int(props["frame.x"]),int(props["frame.y"]),int(props["frame.width"]),int(props["frame.height"])};
            const auto image=panel->createComponentSnapshot(r,true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(juce::String(name)+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Details PNG write failed");};
        button("layer.selected.shape.details")->onClick();pump();auto* panel=find(*owner,"details.panel");auto* text=dynamic_cast<juce::TextEditor*>(find(*owner,"details.content"));
        if(!panel||!text||!text->isReadOnly()||text->isVisible()||!bool(panel->getProperties()["profileKnown"])||!text->getText().contains(juce::String(profile.recipeFingerprint)))throw std::runtime_error("Details collapsed profile or provenance mismatch");
        auto* source=dynamic_cast<juce::Label*>(find(*owner,"details.sound.0"));
        if(!source||source->getText()!=juce::String(qnd::patchBankDisplayName(p.patches()[size_t(patch)])))
            throw std::runtime_error("Details public bank label mismatch");
        if(behavior){auto* learn=dynamic_cast<juce::TextEditor*>(find(*owner,"details.learn"));auto* fx=dynamic_cast<juce::Label*>(find(*owner,"details.midi.result.9"));
            if(!learn||!learn->isReadOnly()||!learn->getText().contains("CC21 / Level")||!learn->getText().contains("CC22 / Pan")||!fx||fx->getText()!="DRY blocked")throw std::runtime_error("Native support and MIDI Learn were not separated");capture("instrument-behavior-panel");}
        capture("instrument-details-panel");snapshot(*owner,"instrument-details-context");
        owner->setSize(1180,900);pump();capture("instrument-details-minimum");
        auto* research=button("details.research.toggle");research->setToggleState(true,juce::dontSendNotification);research->onClick();pump();
        if(!text->isVisible()||!text->getText().contains("Recipe:"))throw std::runtime_error("Research disclosure lost evidence");capture("instrument-details-research");
        panel->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));pump();if(panel->isVisible())throw std::runtime_error("Details Escape did not close");
        button("browser.details")->onClick();pump();if(bool(panel->getProperties()["profileKnown"]))throw std::runtime_error("Library Details inferred a prepared profile");button("details.close")->onClick();pump();
        if(state(p)!=before)throw std::runtime_error("Read-only Details changed program state");
        if(behavior){int gm=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")&&p.patches()[i].object==qnd::PatchObject::melodic){gm=int(i);break;}
            if(gm>=0){if(!p.assignPatch(0,gm))throw std::runtime_error("GM98 comparison unavailable");p.preparePendingEffects();pump();const auto gmBefore=state(p);button("layer.selected.shape.details")->onClick();pump();
                auto* mod=dynamic_cast<juce::Label*>(find(*owner,"details.midi.result.0"));auto* bend=dynamic_cast<juce::Label*>(find(*owner,"details.midi.result.7"));
                if(!mod||mod->getText()!="Not implemented"||!bend||bend->getText()!="Fixed +/-2 st")throw std::runtime_error("GM98 current-player boundaries were lost");capture("instrument-behavior-gm98");button("details.close")->onClick();pump();if(state(p)!=gmBefore)throw std::runtime_error("GM98 Details changed state");}}
        std::cout<<"Structured instrument Details captured; collapsed/expanded, library and state checks passed (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--envelope-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch)||!p.assignPatch(1,patch))throw std::runtime_error("Envelope preview patch unavailable");
        p.prepareToPlay(48000,64);const auto profile=p.patchControlProfile(0);int control=-1;
        for(size_t i=0;i<qnd::patchControlCount;++i)if(qnd::patchControlEditable(profile,i)&&(profile.controls[i].canonical<0||profile.controls[i].canonical==int(i))){control=int(i);break;}
        if(control<0)throw std::runtime_error("Envelope preview has no editable canonical control");
        p.setPatchControl(0,control,.4f);p.setPatchControl(1,control,-.3f);p.setLayerEffect(0,1,.34f);p.setMasterEffect(0,P::canvasHall1);p.setMasterAmount(0,.25f);p.preparePendingEffects();
        if(std::abs(p.layer(0).shape.values[size_t(control)]-.4f)>.0001f)throw std::runtime_error("Envelope preview edit did not apply");
        const auto other=p.layer(1).shape.values;
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        auto* reset=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.shape.original"));
        if(!reset||!reset->isEnabled()||reset->getButtonText().isNotEmpty()||reset->getName()!="Reset envelopes to Original")throw std::runtime_error("Envelope reset pictogram or accessible name unavailable");reset->onClick();pump();
        for(float v:p.layer(0).shape.values)if(v!=0.f)throw std::runtime_error("Envelope reset did not restore Original");
        if(p.layer(1).shape.values!=other||std::abs(p.layer(0).effects[1]-.34f)>.0001f||p.masterEffect(0)!=P::canvasHall1||p.masterAmount(0)!=.25f)throw std::runtime_error("Envelope reset crossed its layer or effect scope");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
            auto* first=find(*owner,"layer.selected.shape.tva.attack.cell");auto* last=find(*owner,"layer.selected.shape.tvf.resonance.cell");if(!first||!last)throw std::runtime_error("Envelope cells unavailable");
            auto r=first->getBounds().getUnion(last->getBounds());r={r.getX()-17,reset->getY()-10,r.getWidth()+34,r.getBottom()+8-(reset->getY()-10)};
            const auto image=owner->createComponentSnapshot(r,true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(minimum?"envelope-minimum.png":"envelope-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Envelope PNG write failed");}
        snapshot(*owner,"envelope-context");std::cout<<"Envelope reset preview captured; selected-layer scope preserved (no test suite run)\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--master-rack-preview"||std::string(argv[1])=="--master-ornament-preview")){
        const bool ornament=std::string(argv[1])=="--master-ornament-preview";
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Master rack preview patch unavailable");
        p.prepareToPlay(48000,64);const int types[]={P::canvasHall1,P::boundedShimmer,P::fetCompressor,P::psxHall};
        const float amounts[]={.35f,.27f,.48f,.2f};for(int i=0;i<4;++i){p.setMasterEffect(i,types[i]);p.setMasterAmount(i,amounts[i]);}p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);pump();
        for(int slot=0;slot<4;++slot){auto* s=dynamic_cast<juce::Slider*>(find(*owner,"master.slot."+juce::String(slot+1)+".amount"));if(!s)throw std::runtime_error("Master Amount unavailable");
            s->setValue(61,juce::sendNotificationSync);if(std::abs(p.masterAmount(slot)-.61f)>.0001f)throw std::runtime_error("Master Amount binding mismatch");
            for(int other=0;other<4;++other)if(other!=slot&&std::abs(p.masterAmount(other)-amounts[other])>.0001f)throw std::runtime_error("Master Amount crossed slots");s->setValue(amounts[slot]*100.,juce::sendNotificationSync);}
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(bool minimum:{true,false}){owner->setSize(minimum?1180:1340,minimum?900:940);pump();
            if(ornament){auto* crest=dynamic_cast<juce::Button*>(find(*owner,"master.ornament"));auto* rail=find(*owner,"master.rail");
                if(!crest||!rail||!bool(crest->getProperties()["sourceLoaded"])
                    ||crest->getBottom()>=rail->getY()||int(crest->getProperties()["cacheBytes"])>200000)throw std::runtime_error("Master ornament source, bounds or cache budget mismatch");
                const auto area=crest->getLocalBounds();
                const auto centre=area.getCentre();
                if(!crest->getWantsKeyboardFocus()||!crest->onClick||crest->getTitle()!=juce::String::fromUTF8("About ROMn\xc3\xa9zia")
                    ||!crest->hitTest(centre.x,centre.y))throw std::runtime_error("Master seal cannot be activated from its center or the keyboard");
                for(auto point:{juce::Point<int>{2,2},juce::Point<int>{area.getRight()-3,2},
                    juce::Point<int>{2,area.getBottom()-3},juce::Point<int>{area.getRight()-3,area.getBottom()-3},
                    centre.translated(-45,0),centre.translated(45,0)})
                    if(!area.contains(point)||crest->hitTest(point.x,point.y))throw std::runtime_error("Master ornament corners and chevrons must remain passive");
                const int builds=crest->getProperties()["cacheBuilds"];pump();if(int(crest->getProperties()["cacheBuilds"])!=builds)throw std::runtime_error("Master ornament rebuilt while idle");
                auto bounds=juce::Rectangle<int>{crest->getX()-14,0,crest->getWidth()+28,rail->getY()+110};
                const auto image=owner->createComponentSnapshot(bounds,true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
                if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(minimum?"master-ornament-minimum.png":"master-ornament-close.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Master ornament PNG write failed");}
            auto* panel=find(*owner,"master.panel");if(!panel)throw std::runtime_error("Master panel unavailable");
            const auto image=owner->createComponentSnapshot(panel->getBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(minimum?"master-rack-minimum.png":"master-rack-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Master rack PNG write failed");}
        snapshot(*owner,ornament?"master-ornament-context":"master-rack-context");std::cout<<"Master rack/ornament preview captured at minimum and normal sizes (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--fet-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("FET preview patch unavailable");
        p.prepareToPlay(48000,64);p.setMasterEffect(0,P::fetCompressor);p.setMasterAmount(0,1.f);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));if(!edit)throw std::runtime_error("FET Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* meter=find(*owner,"effects.details.fet.meter");if(!panel||!meter)throw std::runtime_error("FET console face unavailable");
        auto slider=[&](const char* suffix){auto* s=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.master.fet."+juce::String(suffix)));if(!s)throw std::runtime_error("FET knob unavailable");return s;};
        for(int ratio:{0,2,3,4,1}){auto* key=dynamic_cast<juce::Button*>(find(*owner,"effects.details.fet.ratio."+juce::String(ratio)));if(!key)throw std::runtime_error("FET ratio key unavailable");key->onClick();pump();
            if(p.masterEffectsState(0).values[5]!=ratio||!key->getToggleState())throw std::runtime_error("FET ratio recall mismatch");}
        slider("input")->setValue(32,juce::sendNotificationSync);slider("output")->setValue(-24,juce::sendNotificationSync);
        slider("attack")->setValue(3,juce::sendNotificationSync);slider("release")->setValue(5,juce::sendNotificationSync);
        slider("sidechain")->setValue(120,juce::sendNotificationSync);slider("stereo")->setValue(1,juce::sendNotificationSync);pump();
        const auto controls=p.masterEffectsState(0);if(controls.values[2]!=32||controls.values[3]!=3||controls.values[4]!=5||controls.values[6]!=-24||controls.values[7]!=120||controls.values[8]!=1||p.masterEffectsState(1).values[7]!=0)throw std::runtime_error("FET controls or slot isolation mismatch");
        juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;
        for(int block=0;block<240;++block){audio.clear();midi.clear();if(!block)for(int note:{60,64,67})midi.addEvent(juce::MidiMessage::noteOn(1,note,juce::uint8(100)),0);p.processBlock(audio,midi);}pump();
        if(p.masterFetReduction(0)<=0||std::abs(float(meter->getProperties()["reductionDb"])-p.masterFetReduction(0))>.0001f
            ||std::abs(float(meter->getProperties()["leftDb"])-p.masterFetChannelReduction(0,0))>.0001f||std::abs(float(meter->getProperties()["rightDb"])-p.masterFetChannelReduction(0,1))>.0001f)throw std::runtime_error("FET meter does not display actual slot telemetry");
        snapshot(*owner,"fet-context");auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("fet-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("FET PNG write failed");
        std::cout<<"FET console preview captured with native slot GR "<<p.masterFetReduction(0)<<" dB (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--echo-preview"){
        struct EchoPreviewPlayHead final:juce::AudioPlayHead {juce::Optional<PositionInfo> getPosition()const override {PositionInfo p;p.setBpm(120.);return p;}} host;
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Echo preview patch unavailable");
        p.prepareToPlay(48000,64);p.setLayerRackControlForProgram(p.programGeneration(),p.layerIdentity(0),52,1);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.4.details"));if(!edit)throw std::runtime_error("Echo Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");if(!panel)throw std::runtime_error("Echo panel unavailable");
        auto slider=[&](const char* suffix){auto* s=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.layer.echo."+juce::String(suffix)));if(!s)throw std::runtime_error("Echo rotary unavailable");return s;};
        for(int voice:{0,2,1}){slider("character")->setValue(voice,juce::sendNotificationSync);pump();if(p.layerEffectsState(0).values[54]!=voice)throw std::runtime_error("Echo character did not reach native recall");}
        slider("manualBpm")->setValue(132,juce::sendNotificationSync);pump();
        for(int mode:{0,2,1}){slider("timeMode")->setValue(mode,juce::sendNotificationSync);pump();
            auto* free=find(*owner,"effects.details.layer.echo.freeTime.row");auto* tempo=find(*owner,"effects.details.layer.echo.manualBpm.row");auto* division=find(*owner,"effects.details.layer.echo.division.row");
            if(p.layerEffectsState(0).values[55]!=mode||p.layerEffectsState(0).values[57]!=132||!free||!tempo||!division||!free->isVisible()||!tempo->isVisible()
                ||free->isEnabled()!=(mode==0)||tempo->isEnabled()!=(mode!=0)||division->isEnabled()!=(mode!=0))throw std::runtime_error("Echo timing bank availability mismatch");
            if(mode==2){juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;audio.clear();p.setPlayHead(&host);p.processBlock(audio,midi);pump();
                auto timing=qnd::mitfx::TempoEcho::resolveTiming(qnd::rackEcho(p.layerEffectsState(0),1,p.effectsHostBpm()),48000.);
                if(!timing.usingHostTempo||timing.hostFallback||timing.bpm!=120.)throw std::runtime_error("Host clock did not reach native Echo resolver");
                p.setPlayHead(nullptr);audio.clear();p.processBlock(audio,midi);pump();
                timing=qnd::mitfx::TempoEcho::resolveTiming(qnd::rackEcho(p.layerEffectsState(0),1,p.effectsHostBpm()),48000.);
                if(!timing.hostFallback||timing.bpm!=132.)throw std::runtime_error("Missing host did not use saved Manual BPM");}
        }
        if(!p.beginMidiLearn(P::midiTargetLayerRack(0,55)))throw std::runtime_error("Echo Mode CC Learn unavailable");
        for(int value:{0,64,127,64}){cc(p,76,value);pump();const int mode=value==0?0:value==127?2:1;
            if(p.layerEffectsState(0).values[55]!=mode||slider("timeMode")->getValue()!=mode||p.midiCCForTarget(P::midiTargetLayerRack(0,55))!=76)throw std::runtime_error("Echo Mode CC did not select and display native detent");}
        slider("feedback")->setValue(47,juce::sendNotificationSync);slider("returnDb")->setValue(-2,juce::sendNotificationSync);pump();
        if(std::abs(p.layerEffectsState(0).values[60]-.47f)>.0001f||p.layerEffectsState(0).values[65]!=-2)throw std::runtime_error("Echo continuous controls did not reach native parameters");
        snapshot(*owner,"echo-context");auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("echo-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Echo PNG write failed");
        std::cout<<"Echo face preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--drive-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Drive preview patch unavailable");
        p.prepareToPlay(48000,64);p.setLayerRackControlForProgram(p.programGeneration(),p.layerIdentity(0),31,1);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.2.details"));if(!edit)throw std::runtime_error("Drive Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");
        auto* cabinet=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.layer.drive.drive.cabinet"));
        auto* mic=find(*owner,"effects.details.layer.drive.drive.mic.row");
        auto* stage=dynamic_cast<juce::Button*>(find(*owner,"effects.details.drive.stage"));
        if(!panel||!cabinet||!mic||!stage)throw std::runtime_error("Drive face controls unavailable");
        cabinet->setValue(0,juce::sendNotificationSync);pump();
        if(p.layerEffectsState(0).values[38]!=0||mic->isEnabled())throw std::runtime_error("Cabinet None did not preserve microphone availability rule");
        cabinet->setValue(2,juce::sendNotificationSync);pump();
        if(p.layerEffectsState(0).values[38]!=2||!mic->isEnabled())throw std::runtime_error("Cabinet rotary did not reach native model");
        for(bool bypass:{true,false}){stage->setToggleState(bypass,juce::dontSendNotification);stage->onClick();pump();
            if((p.layerEffectsState(0).values[33]<.5f)!=bypass)throw std::runtime_error("Saturation-stage bypass did not reach native control");}
        snapshot(*owner,"drive-context");auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("drive-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Drive PNG write failed");
        std::cout<<"Drive face preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--canvas-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Canvas preview patch unavailable");
        p.prepareToPlay(48000,64);p.setMasterEffect(0,P::canvasHall1);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));if(!edit)throw std::runtime_error("Canvas Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* recipe=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        auto* level=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.canvas.return"));if(!panel||!recipe||!level)throw std::runtime_error("Canvas controls unavailable");
        level->setValue(48,juce::sendNotificationSync);if(std::abs(p.masterAmount(0)-.48f)>.0001f)throw std::runtime_error("Canvas Return did not reach rack Amount");level->setValue(35,juce::sendNotificationSync);
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(int type:{P::canvasRoom1,P::canvasPlate,P::canvasHall1}){recipe->setValue(type-qnd::canvasFirstType,juce::sendNotificationSync);pump();
            if(p.masterEffect(0)!=type)throw std::runtime_error("Canvas recipe selector did not reach model");
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("canvas-"+juce::String(type)+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Canvas PNG write failed");}
        snapshot(*owner,"canvas-context");std::cout<<"Canvas response preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--geometry-preview"||std::string(argv[1])=="--geometry-original-preview")){
        const bool original=std::string(argv[1])=="--geometry-original-preview";
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Geometry preview patch unavailable");
        p.prepareToPlay(48000,64);p.setLayerRackControlForProgram(p.programGeneration(),p.layerIdentity(0),44,1);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.3.details"));if(!edit)throw std::runtime_error("Geometry Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");if(!panel)throw std::runtime_error("Geometry panel unavailable");
        if(original){auto* selector=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
            if(!selector)throw std::runtime_error("Original model selector unavailable");selector->setValue(0,juce::sendNotificationSync);p.preparePendingEffects();
            auto* amount=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.layer.chorus.amount"));
            if(!amount)throw std::runtime_error("Original chorus Amount unavailable");amount->setValue(60,juce::sendNotificationSync);
            if(std::abs(p.layer(0).effects[2]-.6f)>.0001f)throw std::runtime_error("Original chorus Amount did not reach rack parameter");}
        else for(int mode:{1,3,0,2}){auto* key=dynamic_cast<juce::Button*>(find(*owner,"effects.details.geometry.mode."+juce::String(mode)));
            if(!key)throw std::runtime_error("Geometry mode key unavailable");key->onClick();
            const auto s=p.layerEffectsState(0);if((mode==0&&!s.bypass(2))||(mode>0&&(s.bypass(2)||int(s.values[46])!=mode-1)))throw std::runtime_error("Geometry mode did not reach existing preset/bypass");}
        pump();const juce::String prefix=original?"geometry-original":"geometry";snapshot(*owner,prefix+"-context");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(prefix+"-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Geometry PNG write failed");
        std::cout<<"Geometry mode-key preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&std::string(argv[1])=="--drenched-preview"){
        P p;p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available){patch=int(i);break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Preview patch unavailable");
        p.prepareToPlay(48000,64);p.setMasterEffect(0,P::boundedShimmer);p.preparePendingEffects();
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"master.slot.1.edit"));if(!edit)throw std::runtime_error("Drenched Details unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");auto* character=dynamic_cast<juce::Slider*>(find(*owner,"master.shimmer.character.rotary"));
        auto* model=dynamic_cast<juce::Slider*>(find(*owner,"effects.details.model.rotary"));
        if(!panel||!character||!model)throw std::runtime_error("Drenched rotary selectors unavailable");
        model->setValue(1,juce::sendNotificationSync);if(p.masterEffect(0)!=P::lushShimmer||!model->isVisible())throw std::runtime_error("Model rotary cannot reach alternate model");
        model->setValue(0,juce::sendNotificationSync);if(p.masterEffect(0)!=P::boundedShimmer)throw std::runtime_error("Model rotary cannot return to Drenched");
        const char* names[]={"veil","halo","abyss"};
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        for(int voice:{0,2,1}){character->setValue(voice,juce::sendNotificationSync);pump();
            if(int(p.masterShimmerControls(0)[0])!=voice)throw std::runtime_error("Character rotary did not reach native character");
            const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
            if(!png.writeImageToStream(image,bytes)||!directory.getChildFile("drenched-"+juce::String(names[voice])+".png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Drenched preview write failed");}
        snapshot(*owner,"drenched-context");std::cout<<"Drenched three-character preview captured (no test suite run)\n";return 0;
    }
    if(argc==2&&(std::string(argv[1])=="--graphic-eq-preview"||std::string(argv[1])=="--parametric-eq-preview")){
        const bool parametric=std::string(argv[1])=="--parametric-eq-preview";
        P p;p.newProgram();int patch=-1;
        for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")){patch=int(i);if(p.patches()[i].program==0)break;}
        if(patch<0||!p.assignPatch(0,patch))throw std::runtime_error("Preview patch unavailable");
        p.prepareToPlay(48000,64);const auto generation=p.programGeneration(),token=p.layerIdentity(0);
        p.setLayerRackControlForProgram(generation,token,0,parametric?2:1);
        const float gains[]={0,-2,0,3,0,-1,1,0};
        for(int i=0;i<8;++i)p.setLayerRackControlForProgram(generation,token,3+i,gains[i]);
        if(parametric){for(const auto item:{std::pair<int,float>{11,1},{12,60},{15,1},{16,14000},{21,4},{25,-5},{29,3}})p.setLayerRackControlForProgram(generation,token,item.first,item.second);}
        std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());owner->setSize(1340,940);
        auto* edit=dynamic_cast<juce::Button*>(find(*owner,"layer.selected.effect.1.details"));
        if(!edit)throw std::runtime_error("Preview Details action unavailable");edit->onClick();pump();
        auto* panel=find(*owner,"master.shimmer.panel");if(!panel)throw std::runtime_error("Preview panel unavailable");
        if(parametric){
            auto* graph=find(*owner,"effects.details.eq.graph");if(!graph)throw std::runtime_error("EQ graph unavailable");
            // Exercise the real component's five drag paths, without running the test suite.
            const int frequencyIds[]={12,20,24,28,16};
            for(int b=0;b<5;++b){panel->createComponentSnapshot(panel->getLocalBounds());
                const juce::Point<float> at{float(graph->getProperties()["handle."+juce::String(b)+".x"]),float(graph->getProperties()["handle."+juce::String(b)+".y"])};
                const float before=p.layerEffectsState(0).values[size_t(frequencyIds[b])];auto down=clickAt(*graph).withNewPosition(at);
                graph->mouseDown(down);graph->mouseDrag(down.withNewPosition(at+juce::Point<float>{10,-5}));graph->mouseUp(down);
                if(p.layerEffectsState(0).values[size_t(frequencyIds[b])]<=before)throw std::runtime_error("EQ band drag did not reach its parameter");
            }
            check(p.assignPatch(1, patch), "EQ Learn second layer is unavailable");
            p.setLayerRackControlForProgram(generation, p.layerIdentity(1), 0, 2);
            const auto otherLayer = p.layerEffectsState(1).values;
            constexpr std::array enabledControls{11, 19, 23, 27, 15};
            for (size_t band = 0; band < enabledControls.size(); ++band) {
                auto* button = dynamic_cast<juce::ToggleButton*>(
                    find(*panel, "effects.details.eq.band." + juce::String(band) + ".enabled"));
                check(button && button->isVisible(), "EQ band toggle unavailable");
                const int control = enabledControls[band];
                const int target = P::midiTargetLayerRack(0, control);
                const int number = 80 + int(band);
                check(p.beginMidiLearn(target), "EQ band toggle Learn did not arm");
                for (const auto value : {0, 127}) {
                    cc(p, number, value);
                    pump();
                    const bool on = value != 0;
                    check(button->getToggleState() == on
                          && p.layerEffectsState(0).values[size_t(control)] == float(on)
                          && p.layerEffectsState(1).values == otherLayer,
                          "Learned CC did not toggle its EQ band independently");
                    check(button->getTooltip().contains("MIDI Learn: CC " + juce::String(number)),
                          "EQ band switch resolves to the wrong Learn target");
                }
            }
            auto restored = std::make_unique<P>();
            const auto saved = state(p);
            restored->setStateInformation(saved.getData(), int(saved.getSize()));
            restored->prepareToPlay(48000, 64);
            for (size_t band = 0; band < enabledControls.size(); ++band) {
                const int control = enabledControls[band];
                const int target = P::midiTargetLayerRack(0, control);
                const int number = 80 + int(band);
                check(restored->midiCCForTarget(target) == number, "EQ band Learn did not survive restore");
                cc(*restored, number, 0);
                check(restored->layerEffectsState(0).values[size_t(control)] == 0.f
                      && restored->layerEffectsState(1).values == otherLayer,
                      "Restored CC did not toggle its EQ band independently");
            }
            for(const auto item:{std::pair<const char*,int>{"effects.details.layer.tone.highPass.slope",14},{"effects.details.layer.tone.lowPass.slope",18}}){
                auto* slope=dynamic_cast<juce::Slider*>(find(*owner,item.first));if(!slope)throw std::runtime_error("Discrete slope knob unavailable");
                for(double value:{1.,0.}){slope->setValue(value,juce::sendNotificationSync);
                    if(p.layerEffectsState(0).values[size_t(item.second)]!=float(value))throw std::runtime_error("Slope knob did not reach native mode");}
            }
        }
        const juce::String prefix=parametric?"parametric-eq":"graphic-eq";
        snapshot(*owner,prefix+"-context");
        auto directory=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui");directory.createDirectory();
        const auto image=panel->createComponentSnapshot(panel->getLocalBounds(),true,2.f);juce::PNGImageFormat png;juce::MemoryOutputStream bytes;
        if(!png.writeImageToStream(image,bytes)||!directory.getChildFile(prefix+"-panel.png").replaceWithData(bytes.getData(),bytes.getDataSize()))throw std::runtime_error("Preview PNG write failed");
        std::cout << (parametric
            ? "PASS Parametric EQ preview, five band drags and five switches with MIDI Learn and recall"
            : "PASS Graphic EQ preview") << '\n';
        return 0;
    }
    if(argc==2&&std::string(argv[1])=="--rows-rack"){P p;rowsRackTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--octaver"){P p;octaverProcessorTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--callback-clock"){P p;callbackClockProcessorTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--purple-state"){P p;purpleStateTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--effect-focus"){P p;effectRouteFocusTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--effect-routes"){P p;effectRouteAudibilityTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--effects-rack"){P p;effectsRackTests(p);return 0;}
    if(argc==2&&std::string(argv[1])=="--effects-rack-ui"){P p;effectsRackUiTests(p);return 0;}
    P p;presentationAndTargets(p);controls(p);ui(p);audio(p);return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}}

#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
int runIsolatedVst3Checks(int argc,char** argv){try{
    std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;
    const juce::File bundle(juce::String::fromUTF8(argv[2]));
    if(std::string(argv[1])=="--rows-rack-vst3-compat")rowsRackLegacyVst3Tests(bundle,juce::File(juce::String::fromUTF8(argv[3])));
    else if(std::string(argv[1])=="--vst3-readout-review")qnd::tests::vst3ReadoutReview(bundle);
    else if(std::string(argv[1])=="--vst3-readout-layout")qnd::tests::vst3ReadoutReview(bundle,true);
    else if(std::string(argv[1])=="--octaver-vst3")octaverVst3Tests(bundle);
    else if(std::string(argv[1])=="--effects-rack-vst3"){effectsRackVst3Tests(bundle);effectsRackVst3Tests(bundle,true);effectsRackVst3Tests(bundle,true,true);effectsRackVst3Tests(bundle,false,false,true);effectsRackVst3Tests(bundle,true,false,true);effectsRackVst3Tests(bundle,true,true,true);}
    else vst3(bundle);
    juce::ignoreUnused(argc);return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}}

int main(int argc,char** argv){
    if(argc==2&&std::string(argv[1])=="--program-preset-preview")try{
        juce::ScopedJuceInitialiser_GUI gui;programPresetPreview();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--duet-master-check")try{
        juce::ScopedJuceInitialiser_GUI gui;duetMasterCheck();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    // Keep plug-in construction outside the legacy arithmetic dispatcher's
    // 466 KB stack frame; preserve the normal Windows 1 MB stack reservation.
    if((argc==4&&std::string(argv[1])=="--rows-rack-vst3-compat")
        ||(argc==3&&(std::string(argv[1])=="--octaver-vst3"||std::string(argv[1])=="--effects-rack-vst3"||std::string(argv[1])=="--vst3-readout-review"||std::string(argv[1])=="--vst3-readout-layout"||std::string(argv[1])=="--vst3")))return runIsolatedVst3Checks(argc,argv);
    if(argc==3&&std::string(argv[1])=="--integration-vst3")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;integrationVst3Checks(juce::File(juce::String::fromUTF8(argv[2])));return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--latency-reentry")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;latencyReentryChecks();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--instrument-strip-preview")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;instrumentStripPreview();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--study76-preview")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;study76Preview();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==3&&std::string(argv[1])=="--rpg-readout-study")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;masterRpgReadoutStudy(juce::File(juce::String::fromUTF8(argv[2])));return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--master-footer-new-seeds")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;masterFooterSolutionStudy(true);return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--master-footer-solution-study")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;masterFooterSolutionStudy();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--ui-readability-audit")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;uiReadabilityAudit();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    if(argc==2&&std::string(argv[1])=="--meter-typography-study")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;meterTypographyStudy();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    // Keep new isolated fixtures outside the historical dispatcher's large stack frame.
    if(argc==2&&std::string(argv[1])=="--maximizer-check")try{
        std::cout<<std::unitbuf;juce::ScopedJuceInitialiser_GUI gui;maximizerChecks();return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
    return runNativeChecks(argc,argv);
}
