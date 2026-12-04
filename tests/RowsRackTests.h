// SPDX-License-Identifier: AGPL-3.0-only
// Included by ShimmerControlTests.cpp: exercise the real editor and processor.
namespace {
void rowsRackTests(P& p){
    const auto font=qnd::designFont(13.f,qnd::FontFace::uiStrong);float widest=0;juce::String widestName;
    for(const auto& item:p.patches()){
        const float width=juce::GlyphArrangement::getStringWidth(font,juce::String(item.name));
        if(width>widest){widest=width;widestName=juce::String(item.name);}
    }
    check(widest<=124.f,"Catalog name exceeds the native JUCE name column");
    std::cout<<"Native JUCE catalog name audit: "<<p.patches().size()<<" names; widest "<<widestName<<" = "<<widest<<" px at 13px\n";
    p.newProgram();const int patch=octaverPatch(p);check(patch>=0,"Row patch fixture");
    check(p.assignPatch(0,patch)&&p.assignPatch(1,patch)&&p.assignPatch(2,patch),"Row assignments");
    for(const char* name:{"Factory Rhythm","CYMBAL&CLAPS","KendangWadon"}){
        const auto found=std::find_if(p.patches().begin(),p.patches().end(),[&](const auto& item){return item.available&&item.name==name;});
        if(found!=p.patches().end())check(p.assignPatch(2,int(found-p.patches().begin())),"Long-name assignment");
    }
    p.setLayerGain(0,-60);p.setLayerPan(0,-1);p.setLayerTranspose(0,-60);p.setLayerVelocityCurve(0,-1);
    p.setLayerGain(1,6);p.setLayerPan(1,1);p.setLayerTranspose(1,60);p.setLayerVelocityCurve(1,1);
    p.prepareToPlay(48000,128);
    std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());auto& editor=*owner;
    editor.addToDesktop(juce::ComponentPeer::windowIsTemporary);editor.setVisible(true);pump();
    auto component=[&](const juce::String& id){auto* result=find(editor,id);check(result!=nullptr,"Rows/rack UI component missing");return result;};
    auto slider=[&](const juce::String& id){auto* result=dynamic_cast<juce::Slider*>(component(id));check(result!=nullptr,"Rows/rack slider missing");return result;};
    auto* centrePan=slider("layer.3.pan");bool centreLabel=false;
    for(auto* child:centrePan->getChildren())if(auto* label=dynamic_cast<juce::Label*>(child))centreLabel=label->getText()=="C";
    check(centreLabel&&centrePan->getValueFromText("L37")==-37&&centrePan->getValueFromText("R37")==37,"Compact pan display or typed L/R values are incorrect");
    for(auto size:{std::pair{1180,900},std::pair{1340,940},std::pair{1900,1300}}){
        editor.setSize(size.first,size.second);pump();
        for(int layer=0;layer<3;++layer){
            const auto prefix="layer."+juce::String(layer+1);auto* row=component(prefix);
            juce::Rectangle<int> previous;
            for(const char* field:{"gain","pan","transpose","velocityCurve"}){
                auto* control=component(prefix+"."+field);const auto bounds=row->getLocalArea(control,control->getLocalBounds());
                check(control->isVisible()&&row->getLocalBounds().contains(bounds)&&bounds.getWidth()>=72&&bounds.getHeight()>=24,"Inline row control clipped or unusable");
                if(auto* parameter=dynamic_cast<juce::Slider*>(control))
                    for(auto* child:parameter->getChildren())if(auto* value=dynamic_cast<juce::Label*>(child)){
                        const auto font=value->getLookAndFeel().getLabelFont(*value);
                        const auto area=value->getLookAndFeel().getLabelBorderSize(*value).subtractedFrom(value->getLocalBounds());
                        check(area.getHeight()<2*font.getHeight()&&value->getMinimumHorizontalScale()>=.9f,
                            "Inline numeric value can wrap or become excessively condensed");
                        const auto textWidth=juce::GlyphArrangement::getStringWidth(font,value->getText());
                        check(float(area.getWidth())+.5f>=textWidth*value->getMinimumHorizontalScale(),
                            "Inline numeric value/units do not fit on one readable line");
                    }
                if(!previous.isEmpty())check(previous.getRight()<=bounds.getX()&&previous.getY()==bounds.getY()&&previous.getWidth()==bounds.getWidth(),"Parameter columns are not equal/aligned");previous=bounds;
            }
            for(const char* action:{"mute","solo","polarity","details","clear"}){
                auto* control=component(prefix+"."+action);check(row->getLocalBounds().contains(row->getLocalArea(control,control->getLocalBounds())),"Layer action clipped");
            }
        }
        check(!component("layer.8.gain")->isVisible()&&!component("layer.8.details")->isVisible(),"Empty drop row has parameter clutter");
        juce::Rectangle<int> previous;
        for(int family=0;family<qnd::layerRackFamilyCount;++family){
            const auto prefix="layer.selected.effect."+juce::String(family+1);
            auto* card=component(prefix+".card");auto* amount=slider(prefix);auto* edit=component(prefix+".details");auto* power=component(prefix+".bypass");
            const auto a=card->getLocalArea(amount,amount->getLocalBounds()),e=card->getLocalArea(edit,edit->getLocalBounds()),b=card->getLocalArea(power,power->getLocalBounds());
            check(amount->getSliderStyle()==juce::Slider::RotaryHorizontalVerticalDrag&&card->getLocalBounds().contains(a),"Layer Amount did not become a bounded rotary");
            check(card->getLocalBounds().contains(e)&&e.getBottom()<=a.getY()&&e.getWidth()>=20&&edit->isVisible(),"Edit pictogram is not an accessible header key");
            check(card->getLocalBounds().contains(b),"Bypass icon clipped");
            const auto bounds=editor.getLocalArea(card,card->getLocalBounds());if(!previous.isEmpty())check(!previous.intersects(bounds),"Effect cards overlap");previous=bounds;
        }
        snapshot(editor,"rows-rack-"+juce::String(size.first));
        if(size.first==1180){
            const auto image=editor.createComponentSnapshot(editor.getLocalBounds(),true,2.f);juce::PNGImageFormat png;
            auto file=juce::File::getCurrentWorkingDirectory().getChildFile("shimmer-control-ui/rows-rack-1180-2x.png");
            juce::MemoryOutputStream raster;
            check(png.writeImageToStream(image,raster)
                &&file.replaceWithData(raster.getData(),raster.getDataSize()),"2x raster UI snapshot");
        }
    }
    auto* gain=slider("layer.1.gain");gain->setValue(-12.3,juce::sendNotificationSync);
    auto* pan=slider("layer.1.pan");pan->setValue(37,juce::sendNotificationSync);
    auto* tune=slider("layer.1.transpose");
    check(tune->getMinimum()==-60&&tune->getMaximum()==60&&tune->getInterval()==1,
          "Layer transpose must span five octaves in both directions");
    tune->setValue(7,juce::sendNotificationSync);
    check(std::abs(p.layer(0).gain+12.3f)<1e-5f&&std::abs(p.layer(0).pan-.37f)<1e-5f&&p.layer(0).transpose==7,"Inline controls do not edit their own layer");
    check(p.layer(1).gain==6&&p.layer(1).pan==1&&p.layer(1).transpose==60,"Row edit leaked into another layer");
    const auto saved=xml(p);p.setLayerTranspose(1,0);restore(p,*saved);pump();
    check(std::abs(slider("layer.1.gain")->getValue()+12.3)<1e-5
        &&slider("layer.2.transpose")->getValue()==60,"Row did not follow restored program");
    auto* peer=editor.getPeer();gain->grabKeyboardFocus();check(peer&&peer->handleKeyPress(juce::KeyPress('A',{},'a'))&&p.keyboard.isNoteOn(2,72),"New row control swallowed computer-piano notes");
    peer->handleKeyUpOrDown(false);check(!p.keyboard.isNoteOn(2,72),"New row control lost note-off");
    owner.reset();p.releaseResources();
    std::cout<<"PASS loaded/empty row geometry, equal parameter columns, six rotary/header cards, independent edits, restore and typing lifecycle at three sizes\n";
}
void rowsRackLegacyVst3Tests(const juce::File& priorBundle,const juce::File& currentBundle){
    juce::VST3PluginFormat format;juce::OwnedArray<juce::PluginDescription> oldDescriptions,newDescriptions;
    format.findAllTypesForFile(oldDescriptions,priorBundle.getFullPathName());format.findAllTypesForFile(newDescriptions,currentBundle.getFullPathName());
    check(oldDescriptions.size()==1&&newDescriptions.size()==1,"Legacy/new VST3 scans");
    std::uint64_t compared=0;
    for(int model:{1,2,3,4,5,6})for(bool padding:{false,true})for(bool reorder:{false,true}){
        P seed;seed.newProgram();check(seed.assignPatch(0,octaverPatch(seed)),"Legacy VST3 patch");seed.setLayerGain(0,-18);seed.prepareToPlay(48000,128);
        check(seed.setLayerRackControlForProgram(seed.programGeneration(),seed.layerIdentity(0),66,2),"Legacy state seed");
        auto settings=xml(seed);settings->setAttribute("effectsRackVersion",model>=3?5:4);
        auto* layer=settings->getChildElement(0);layer->setAttribute("rack.warble.model",model);layer->setAttribute("fx.tapeWarble",.63);
        layer->setAttribute("rack.initialized",int((1u<<unsigned(12+model))|(padding?1u<<13:0u)));
        layer->setAttribute("rack.warbleLatencyReserved",padding||model<=2);layer->setAttribute("rack.blueLatencyReserved",padding||model==1);
        layer->setAttribute("fx0",.23);layer->setAttribute("fx1",.19);layer->setAttribute("fx2",.16);layer->setAttribute("fx3",.11);
        if(reorder){const std::array<int,5> order{3,2,4,0,1};for(int i=0;i<5;++i)layer->setAttribute("rack.order."+juce::String(i),order[i]);}
        for(int i=0;i<8;++i)settings->getChildElement(i)->setAttribute("warbleProfileMidiMaximum",model>=3?6:2);
        settings->setAttribute("midi.cc."+juce::String(P::midiTargetLayerWarble(0,0)),73);
        settings->setAttribute("midi.cc."+juce::String(P::midiTargetLayerWarble(0,2)),76);
        const bool combinedProfile=model>=3&&padding;
        if(combinedProfile)settings->setAttribute("midi.cc."+juce::String(P::midiTargetLayerWarble(0,1)),77);
        juce::MemoryBlock inner;juce::AudioProcessor::copyXmlToBinary(*settings,inner);juce::XmlElement wrapper("VST3PluginState");wrapper.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());
        juce::MemoryBlock saved;juce::AudioProcessor::copyXmlToBinary(wrapper,saved);
        juce::String error;auto old=format.createInstanceFromDescription(*oldDescriptions[0],48000,128,error),fresh=format.createInstanceFromDescription(*newDescriptions[0],48000,128,error);
        check(old&&fresh,"Legacy/new VST3 creation");
        qnd::tests::ScopedVst3ProviderLifetime providerLifetime;
        old->setStateInformation(saved.getData(),int(saved.getSize()));fresh->setStateInformation(saved.getData(),int(saved.getSize()));
        old->prepareToPlay(48000,128);fresh->prepareToPlay(48000,128);
        check(old->getLatencySamples()==fresh->getLatencySamples(),"Migration changed actual VST3 PDC");
        const auto actual=xml(*fresh);check(actual->getChildElement(0)->getIntAttribute(model>=3?"rack.octaver.model":"rack.warble.model")== (model>=3?model-2:model),"Actual VST3 did not restore legacy recipe");
        double energy=0;
        for(int block=0;block<220;++block){
            const int frames=std::array<int,5>{128,31,1,127,64}[block%5];juce::AudioBuffer<float>a(2,frames),b(2,frames);juce::MidiBuffer midi,other;
            if(block==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(85)),0);
            if(block==45||block==80||block==115)midi.addEvent(juce::MidiMessage::controllerEvent(1,73,block==45?31:block==80?0:127),frames-1);
            if(block==140||block==160)midi.addEvent(juce::MidiMessage::controllerEvent(1,76,block==140?127:0),0);
            if(block==190)midi.addEvent(juce::MidiMessage::noteOff(1,60),0);
            if(combinedProfile&&(block==25||block==65||block==95||block==105||block==175)){
                const int profile=block==25?2:block==65?6:block==95?0:block==105?3:1;
                midi.addEvent(juce::MidiMessage::controllerEvent(1,77,int(std::lround(profile*127.f/6.f))),0);
            }
            other=midi;old->processBlock(a,midi);fresh->processBlock(b,other);
            for(int ch=0;ch<2;++ch)for(int f=0;f<frames;++f){const float x=a.getSample(ch,f),y=b.getSample(ch,f);
                if(std::bit_cast<std::uint32_t>(x)!=std::bit_cast<std::uint32_t>(y))throw std::runtime_error("v0.4.40->v0.4.41 PCM mismatch model="+std::to_string(model)+" padding="+std::to_string(padding)+" reorder="+std::to_string(reorder)+" block="+std::to_string(block)+" frame="+std::to_string(f));
                energy+=double(x)*x;++compared;
            }
        }
        check(energy>1e-7,"Legacy/new VST3 comparison was silent");old->releaseResources();fresh->releaseResources();
    }
    std::cout<<"PASS actual v0.4.40/v0.4.41 VST3 legacy models, orders, padding, live Amount/bypass CC, PDC and "<<compared<<" bit-exact channel samples\n";
}
}
