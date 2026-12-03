// SPDX-License-Identifier: AGPL-3.0-only
// Included after the helpers in ShimmerControlTests.cpp.
namespace {
void backendRackSeamTests(){
    using S=qnd::LayerEffectsState;using A=std::array<float,4>;using A5=std::array<float,qnd::layerRackFamilyCount>;using Stereo=std::array<std::vector<float>,2>;
    constexpr double rate=48000.;const A zero{};
    auto wave=[](int count,float level){Stereo pcm{std::vector<float>(count),std::vector<float>(count)};for(int n=0;n<count;++n){pcm[0][n]=level*(1.f+.2f*std::sin(n*.13f));pcm[1][n]=-.6f*level*(1.f+.3f*std::cos(n*.08f));}return pcm;};
    auto model=[](int family,int value){S s;s.values[qnd::layerRackOffsets[family]]=float(value);s.latencyReserved=family==1&&value==2;return s;};
    auto render=[&](qnd::BackendEffects& fx,const S& s,const A& amounts,int count,float level){auto pcm=wave(count,level);check(fx.processRack(pcm[0],pcm[1],amounts,s),"Backend seam render");return pcm;};
    auto exact=[&](S s,int family,float amount,auto& core,auto parameters){
        A amounts{};amounts[family]=amount;qnd::BackendEffects fx;fx.prepare(rate,64);check(fx.prepareRack(s,&amounts),"Initial rack preparation");
        check(core.prepare(rate),"Reference core preparation");core.setParameters(parameters);core.reset();
        auto input=wave(family==3?32768:2048,.07f),actual=input;check(fx.processRack(actual[0],actual[1],amounts,s),"Initial rack render");
        for(size_t n=0;n<input[0].size();++n){auto expected=core.processSample(input[0][n],input[1][n]);
            if(family==0)for(int ch=0;ch<2;++ch)expected[ch]=input[ch][n]+(expected[ch]-input[ch][n])*amount;
            for(int ch=0;ch<2;++ch)check(actual[ch][n]==expected[ch],"Initial selected-core PCM");}};
    for(int mode:{1,2}){auto s=model(0,mode);qnd::mitfx::Equalizer core;exact(s,0,.63f,core,qnd::rackEqualizer(s));}
    {auto s=model(1,1);qnd::mitfx::DriveCabinet core;exact(s,1,1,core,qnd::rackDrive(s,1));}
    {auto s=model(1,2);qnd::mitfx::RussianFuzz core;exact(s,1,1,core,qnd::rackFuzz(s,1));}
    {auto s=model(2,1);qnd::mitfx::CharacterChorus core;exact(s,2,.75f,core,qnd::rackChorus(s,.75f));}
    {auto s=model(3,1);qnd::mitfx::TempoEcho core;exact(s,3,.35f,core,qnd::rackEcho(s,.35f));}
    {
        S s;s.values[qnd::layerRackOffsets[4]]=1;s.tapeWarbleLatencyReserved=true;s.blueLatencyReserved=true;const A5 amounts{0,0,0,0,1};
        qnd::BackendEffects fx;qnd::mitfx::TapeWarble2 core;fx.prepare(rate,64);
        check(fx.prepareRack(s,&amounts)&&core.prepare(rate),"Warble Blue preparation");
        const auto parameters=qnd::rackWarble(s,1);core.setParameters(parameters);core.reset();
        auto input=wave(4096,.07f),actual=input;check(fx.processRack(actual[0],actual[1],amounts,s),"Warble Blue rack render");
        check(qnd::BackendEffects::rackLatencyFrames(s,rate)==2175,"Warble Blue latency is not native 40 ms plus canonical buffering");
        for(size_t n=0;n<input[0].size();++n){const auto expected=core.processSample(input[0][n],input[1][n]);
            for(int ch=0;ch<2;++ch)check(actual[ch][n]==expected[ch],"Warble Blue rack differs from MIT core");}
    }
    {
        S s;s.values[qnd::layerRackOffsets[4]]=1;s.tapeWarbleLatencyReserved=true;s.blueLatencyReserved=true;A5 amounts{0,0,0,0,1};
        qnd::BackendEffects fx;qnd::mitfx::TapeWarble2 core;fx.prepare(rate,64);
        check(fx.prepareRack(s,&amounts)&&core.prepare(rate),"Warble automation preparation");
        auto parameters=qnd::rackWarble(s,amounts[4]);core.setParameters(parameters);core.reset();
        for(int block=0;block<5;++block){
            if(block==1){s.values[68]=50;s.values[69]=100;amounts[4]=.37f;}
            if(block==2){s.values[67]=1;amounts[4]=1.f;}
            if(block==3){s.values[67]=0;amounts[4]=0.f;}
            if(block==4){s.values[68]=100;s.values[69]=100;amounts[4]=1.f;}
            parameters=qnd::rackWarble(s,amounts[4]);core.setParameters(parameters);
            auto input=wave(64,.07f),actual=input;
            check(fx.processRack(actual[0],actual[1],amounts,s),"Warble automation block");
            for(size_t n=0;n<input[0].size();++n){const auto expected=core.processSample(input[0][n],input[1][n]);
                for(int ch=0;ch<2;++ch)check(actual[ch][n]==expected[ch],"Warble rack parameter automation diverged from the core");}
            check(qnd::BackendEffects::rackLatencyFrames(s,rate)==2175,"Warble automation changed its sticky latency");
        }
    }
    {
        S s=model(4,1);
        s.tapeWarbleLatencyReserved=true;s.blueLatencyReserved=true;
        s.warbleToleranceWrites=0;
        const A5 amounts{0,0,0,0,1};
        const auto parameters=qnd::rackWarble(s,1);
        qnd::BackendEffects fx;
        qnd::mitfx::TapeWarble2 core, fixed;
        fx.prepare(rate,64);
        check(fx.prepareRack(s,&amounts)&&core.prepare(rate)&&fixed.prepare(rate),"Tolerance write preparation");
        for(auto* effect:{&core,&fixed}){effect->setParameters(parameters);effect->reset();}
        double phase=0.5;
        auto tone=[&](int first,int count) {
            auto pcm=wave(count,0);
            for(int n=0;n<count;++n) {
                phase+=2*3.14159265358979323846/(first+n<45840?432:416);
                const float v=float(.22*std::sin(phase));
                pcm[0][n]=pcm[1][n]=v;
            }
            return pcm;
        };
        auto seed=tone(0,47232),actual=seed;
        check(fx.processRack(actual[0],actual[1],amounts,s),"Seed Tolerance write histories");
        for(size_t n=0;n<seed[0].size();++n){
            core.processSample(seed[0][n],seed[1][n]);fixed.processSample(seed[0][n],seed[1][n]);
        }
        s.warbleToleranceWrites=2;
        auto before=tone(47232,64),block=before;
        check(fx.processRack(block[0],block[1],amounts,s),"Even Tolerance write block");
        for(size_t n=0;n<before[0].size();++n) {
            const auto expected=core.processSample(before[0][n],before[1][n]);
            fixed.processSample(before[0][n],before[1][n]);
            check(block[0][n]==expected[0]&&block[1][n]==expected[1],"Even Tolerance writes reseeded");
        }
        s.warbleToleranceWrites=3;
        core.setParameters(parameters,qnd::mitfx::ToleranceRevision::toggle);
        auto input=tone(47296,4096);actual=input; // Observe beyond native40ms +255 output delay.
        check(fx.processRack(actual[0],actual[1],amounts,s),"Odd Tolerance write block");
        bool changed=false;
        for(size_t n=0;n<input[0].size();++n){
            const auto expected=core.processSample(input[0][n],input[1][n]);
            const auto untouched=fixed.processSample(input[0][n],input[1][n]);
            check(actual[0][n]==expected[0]&&actual[1][n]==expected[1],"Rack lost explicit equal Tolerance write");
            changed=changed||actual[0][n]!=untouched[0];
        }
        check(changed,"Tolerance fixture did not distinguish explicit writes from snapshots");
        phase=0.5;
        const auto timedInput=tone(0,51392);
        const auto timed=[&](std::size_t chunk,const std::array<std::uint32_t,2>& offsets){
            qnd::BackendEffects rack;
            rack.prepare(rate,int(chunk));
            auto state=s;
            state.warbleToleranceWrites=0;
            check(rack.prepareRack(state,&amounts),"Timed Tolerance write preparation");
            auto pcm=timedInput;
            std::uint32_t written=0;
            for(std::size_t first=0;first<pcm[0].size();first+=chunk){
                const auto count=std::min(chunk,pcm[0].size()-first);
                std::array<qnd::WarbleParameterWrite,2> events{};
                std::size_t size=0;
                while(written<offsets.size()&&offsets[written]<first+count){
                    const auto frame=offsets[written]-std::uint32_t(first);
                    events[size++]={frame,90,++written};
                }
                check(rack.processRack(std::span(pcm[0]).subspan(first,count),
                                       std::span(pcm[1]).subspan(first,count),amounts,state,0,
                                       std::span(events).first(size)),"Timed Tolerance write render");
                state.warbleToleranceWrites=written;
            }
            return pcm;
        };
        const auto whole=timed(timedInput[0].size(),{47232,47296});
        check(whole==timed(64,{47232,47296})&&whole==timed(117,{47232,47296}),
              "Tolerance write timing changed with host partition");
        check(whole!=timed(117,{47232,47232}),"Separated Tolerance writes were coalesced");

        qnd::mitfx::TapeWarble2 sampleClock;
        check(sampleClock.prepare(rate),"Sample clock reference preparation");
        sampleClock.setParameters(parameters);
        sampleClock.reset();
        for(std::size_t n=0;n<timedInput[0].size();++n) {
            if(n==47232||n==47296)
                sampleClock.setParameters(parameters,qnd::mitfx::ToleranceRevision::toggle);
            const auto expected=sampleClock.processSample(timedInput[0][n],timedInput[1][n]);
            check(whole[0][n]==expected[0]&&whole[1][n]==expected[1],"Tolerance event missed its sample");
        }
    }
    {
        constexpr int rate=48000,frames=32000,pulseFrame=24000;
        constexpr auto speedControl=qnd::warbleSpeedControl;
        const A5 amounts{0,0,0,0,1};
        std::array<std::vector<float>,2> input;
        for(int c=0;c<2;++c){
            input[c].resize(frames);
            for(int n=0;n<frames;++n)
                input[c][n]=float(.18*std::sin(.5+6.283185307179586*(111.11+c*1.30)*n/rate));
        }
        const auto pulse=[&](int chunk,int endpoints){
            qnd::LayerEffectsState state;
            state.values[qnd::layerRackOffsets[4]]=1;
            state.tapeWarbleLatencyReserved=true;state.blueLatencyReserved=true;
            state.warbleSpeedWrites=0;
            qnd::BackendEffects rack;
            rack.prepare(rate,chunk);
            check(rack.prepareRack(state,&amounts),"Timed Speed endpoint preparation");
            auto pcm=input;
            for(int first=0;first<frames;first+=chunk){
                const int count=std::min(chunk,frames-first);
                std::array<qnd::WarbleParameterWrite,3> events{};
                std::size_t size=0;
                if(endpoints&&first<=pulseFrame&&pulseFrame<first+count){
                    const auto offset=std::uint32_t(pulseFrame-first);
                    for(int n=1;n<=endpoints;++n)
                        events[size++]={offset,100,std::uint32_t(n),speedControl};
                    events[size++]={offset,90,std::uint32_t(endpoints),speedControl};
                }
                check(rack.processRack(std::span(pcm[0]).subspan(first,count),
                                       std::span(pcm[1]).subspan(first,count),amounts,state,0,
                                       std::span(events).first(size)),"Timed Speed endpoint render");
                if(size)state.warbleSpeedWrites=std::uint32_t(endpoints);
            }
            return pcm;
        };
        const auto fixed=pulse(117,0), restarted=pulse(frames,1);
        check(pulse(117,2)==fixed,"Two equal Speed endpoint writes did not cancel");
        check(restarted==pulse(117,1)&&restarted!=fixed,"Speed hold did not start at the sample offset");
        check(std::equal(fixed[0].begin(),fixed[0].begin()+pulseFrame,restarted[0].begin()),
              "Speed hold affected samples before the event");
    }
    {
        S s;s.values[31]=2;s.values[66]=1;s.latencyReserved=true;s.tapeWarbleLatencyReserved=true;s.blueLatencyReserved=true;
        const A5 amounts{};qnd::BackendEffects fx;fx.prepare(rate,64);check(fx.prepareRack(s,&amounts),"Serial Fuzz / Warble preparation");
        auto input=wave(2400,.08f),actual=input;check(fx.processRack(actual[0],actual[1],amounts,s),"Serial Fuzz / Warble render");
        check(qnd::BackendEffects::rackLatencyFrames(s,rate)==2193,"Serial fixed latency is not additive");
        for(int ch=0;ch<2;++ch)for(int n=0;n<2400;++n)
            check(actual[ch][n]==(n<2193?0.f:input[ch][n-2193]),"Serial Fuzz / Warble dry alignment");
    }
    for(int drive:{0,1,2}){auto s=model(1,drive);s.latencyReserved=true;s.values[32]=1;qnd::BackendEffects fx;fx.prepare(rate,64);check(fx.prepareRack(s,&zero),"Reserved branch preparation");
        auto input=wave(96,.08f),actual=input;check(fx.processRack(actual[0],actual[1],zero,s),"Reserved branch render");
        for(int ch=0;ch<2;++ch)for(int n=0;n<96;++n)check(actual[ch][n]==(n<18?0.f:input[ch][n-18]),"Reserved branch is not exactly 18 samples");}
    {S s;for(int f=0;f<4;++f)s.values[qnd::layerRackOffsets[f]]=f==1?2.f:1.f;s.order={3,2,0,1,4,5};s.latencyReserved=true;const A amounts{.63f,1,.75f,.35f};
        qnd::BackendEffects used,fresh;used.prepare(rate,64);fresh.prepare(rate,64);check(used.prepareRack(s,&amounts)&&fresh.prepareRack(s,&amounts),"Reset fixture preparation");
        render(used,s,amounts,32768,.08f);used.reset();check(render(used,s,amounts,2048,.06f)==render(fresh,s,amounts,2048,.06f),"Reset changed selected routing");}
    {S original;qnd::BackendEffects fx,control;for(auto* effect:{&fx,&control}){effect->prepare(rate,64);check(effect->prepareRack(original,&zero),"Early Amount fixture");render(*effect,original,zero,128,.08f);}
        auto fuzz=model(1,2);check(fx.prepareRack(fuzz)&&control.prepareRack(fuzz),"Lazy Fuzz preparation");const A incoming{0,1,0,0};auto actual=wave(128,.08f),expected=actual;
        check(fx.processRack(actual[0],actual[1],incoming,fuzz)&&control.processRack(expected[0],expected[1],zero,fuzz),"Fuzz transition");
        // The populated reference now crossfades old/new delay taps. Incoming
        // Amount must still leave the outgoing Original Drive unchanged.
        check(actual==expected,"Authored Amount reached outgoing Original Drive");}
    {auto original=model(1,0);original.latencyReserved=true;original.values[32]=1;auto fuzz=original;fuzz.values[31]=2;qnd::BackendEffects fx;fx.prepare(rate,64);
        check(fx.prepareRack(original,&zero)&&fx.prepareRack(fuzz),"Stale pad fixture");render(fx,original,zero,128,.2f);render(fx,fuzz,zero,2048,.2f);render(fx,fuzz,zero,128,0);
        for(const auto& channel:render(fx,original,zero,2048,0))for(float value:channel)check(value==0.f,"Fuzz deselection revived frozen padding");}
}
void effectsRackUiTests(P& p){
    p.newProgram();int patch=-1;for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")){patch=int(i);break;}
    check(patch>=0&&p.assignPatch(0,patch)&&p.assignPatch(1,patch),"UI rack fixture");p.prepareToPlay(48000,64);
    const auto generation=p.programGeneration(),token=p.layerIdentity(0),otherToken=p.layerIdentity(1);const auto untouched=p.layerEffectsState(1).values;
    std::unique_ptr<juce::AudioProcessorEditor> owner(p.createEditorIfNeeded());check(owner!=nullptr,"Rack editor");auto& editor=*owner;
    editor.setSize(1180,900);editor.addToDesktop(juce::ComponentPeer::windowIsTemporary);editor.setVisible(true);editor.grabKeyboardFocus();pump();
    auto component=[&](const char* id){auto* c=find(editor,id);check(c!=nullptr,id);return c;};
    auto button=[&](const char* id){auto* b=dynamic_cast<juce::Button*>(component(id));check(b!=nullptr,"Button type");return b;};
    auto slider=[&](const char* id){auto* s=dynamic_cast<juce::Slider*>(component(id));check(s!=nullptr,"Slider type");return s;};
    auto choose=[&](const char* id,int value){auto* c=dynamic_cast<juce::ComboBox*>(component(id));check(c!=nullptr,"Choice type");c->setSelectedId(value,juce::sendNotificationSync);};
    button("layer.selected.effect.1.details")->onClick();
    auto* panel=component("master.shimmer.panel");
    auto* eqModel=slider("effects.details.model.rotary");
    const auto panelBounds=panel->getBounds(), modelBounds=eqModel->getBounds();
    for(const int model:{0,1,2}){
        eqModel->setValue(model,juce::sendNotificationSync);
        check(eqModel->isVisible()&&p.layerEffectsState(0).model(0)==model
              &&panel->getBounds()==panelBounds&&eqModel->getBounds()==modelBounds,"EQ model dial moved or selected the wrong model");
    }
    const auto position=panel->getPosition();auto* eq=slider("effects.details.layer.tone.bell.0.gainDb");
    eq->setValue(5,juce::sendNotificationSync);check(p.layerEffectsState(0).model(0)==2&&p.layerEffectsState(0).values[21]==5,"Parametric EQ binding");
    auto* secondLayer=component("layer.2");secondLayer->mouseDown(clickAt(*secondLayer));pump();eq->setValue(6,juce::sendNotificationSync);
    check(p.layerEffectsState(0).values[21]==6&&p.layerEffectsState(1).values==untouched,"Selection redirected pinned EQ edits");
    auto* firstLayer=component("layer.1");firstLayer->mouseDown(clickAt(*firstLayer));pump();
    button("layer.selected.effect.1.bypass")->triggerClick();pump();check(p.layerEffectsState(0).bypass(0)&&button("effects.details.bypass")->getToggleState(),"Layer bypass mirror");
    button("effects.details.bypass")->triggerClick();pump();check(!p.layerEffectsState(0).bypass(0)&&!button("layer.selected.effect.1.bypass")->getToggleState(),"Details bypass mirror");
    auto* layerCard=component("layer.selected.effect.1.card");auto* layerDrop=dynamic_cast<juce::DragAndDropTarget*>(layerCard);check(layerDrop!=nullptr,"Layer drop interface");
    const auto prefix="qnd-layer-effect:"+juce::String(juce::int64(generation))+":";
    juce::DragAndDropTarget::SourceDetails layerSource(juce::var(prefix+juce::String(juce::int64(token))+":3"),component("layer.selected.effect.4.card"),{4,4});
    juce::DragAndDropTarget::SourceDetails wrongLayer(juce::var(prefix+juce::String(juce::int64(otherToken))+":3"),layerCard,{4,4});
    check(layerDrop->isInterestedInDragSource(layerSource)&&!layerDrop->isInterestedInDragSource(wrongLayer),"Layer drop token admission");
    auto& concrete=static_cast<qnd::Editor&>(editor);panel->grabKeyboardFocus();check(concrete.keyPressed(juce::KeyPress('a'))&&p.keyboard.isNoteOn(2,72),"Typing fixture");
    layerDrop->itemDragEnter(layerSource);layerDrop->itemDropped(layerSource);eq->setValue(4,juce::sendNotificationSync);
    check(p.layerEffectsState(0).order[0]==3&&p.layerIdentity(0)==token&&p.layerEffectsState(0).values[21]==4&&int(panel->getProperties()["targetLayer"])==0,"Layer drop lost logical target");
    check(panel->getPosition()==position,"Layer reorder moved the unchanged EQ face");
    check(p.keyboard.isNoteOn(2,72),"Layer reorder released typing note");concrete.keyStateChanged(false);pump();
    choose("master.slot.1.type",int(qnd::MasterEffectFamily::reverb)+1);button("master.slot.1.edit")->onClick();choose("effects.details.model",P::longHall+1);
    slider("effects.details.master.hall.length")->setValue(7.8,juce::sendNotificationSync);check(std::abs(p.masterEffectsState(0).values[1]-7.8f)<1e-5f,"Hall Length binding");
    choose("master.slot.2.type",int(qnd::MasterEffectFamily::compressor)+1);button("master.slot.2.edit")->onClick();choose("effects.details.model",P::fetCompressor+1);
    const auto fetPosition=panel->getPosition();
    check(panel->getX()>=12&&panel->getY()>=84&&panel->getRight()<=editor.getWidth()-12&&panel->getBottom()<=component("master.panel")->getY()-8,"Resized FET face escaped its working area");
    auto* detector=slider("effects.details.master.fet.sidechain");detector->setValue(120,juce::sendNotificationSync);check(p.masterEffectsState(1).values[7]==120&&p.masterEffectsState(0).values[7]==0,"FET detector slot isolation");
    check(detector->getTextFromValue(0)=="Off"&&detector->getTextFromValue(120).endsWith(" Hz")&&!detector->getTextFromValue(120).contains("Hz Hz"),"Detector display duplicated units");
    button("master.slot.2.bypass")->triggerClick();pump();check(p.masterEffectsState(1).bypass()&&button("effects.details.bypass")->getToggleState(),"Master bypass mirror");
    button("effects.details.bypass")->triggerClick();pump();check(!p.masterEffectsState(1).bypass()&&!button("master.slot.2.bypass")->getToggleState(),"Details Master bypass mirror");
    auto* masterCard=component("master.slot.1");auto* masterDrop=dynamic_cast<juce::DragAndDropTarget*>(masterCard);check(masterDrop!=nullptr,"Master drop interface");
    juce::DragAndDropTarget::SourceDetails masterSource(juce::var("qnd-master-effect:"+juce::String(juce::int64(generation))+":1"),component("master.slot.2"),{4,4});
    check(masterDrop->isInterestedInDragSource(masterSource)&&!masterDrop->isInterestedInDragSource(layerSource)&&!layerDrop->isInterestedInDragSource(masterSource),"Cross-section drop admitted");
    panel->grabKeyboardFocus();check(concrete.keyPressed(juce::KeyPress('a')),"Second typing fixture");masterDrop->itemDragEnter(masterSource);masterDrop->itemDropped(masterSource);detector->setValue(140,juce::sendNotificationSync);
    check(p.masterEffectsOrder()[0]==1&&int(panel->getProperties()["targetMasterSlot"])==1&&p.masterEffectsState(1).values[7]==140&&p.keyboard.isNoteOn(2,72),"Master drop lost target/note");
    check(panel->getPosition()==fetPosition,"Master reorder moved the unchanged FET face");
    check(p.layerEffectsState(1).values==untouched,"Retarget leaked edits to another layer");
    button("layer.selected.effect.5.details")->onClick();
    auto* warbleProfile=dynamic_cast<juce::ComboBox*>(component("effects.details.model"));
    check(warbleProfile&&warbleProfile->getItemText(1)=="Warble Blue","Tape Warble profile label");
    choose("effects.details.model",2);
    auto* warbleSpeed=slider("effects.details.layer.warble.speed");
    auto* warbleTolerance=slider("effects.details.layer.warble.tolerance");
    check(p.layerEffectsState(0).model(4)==1&&std::abs(p.layer(0).tapeWarbleAmount-1.f)<1e-6f
        &&warbleSpeed->getValue()==90&&warbleTolerance->getValue()==90
        &&slider("layer.selected.effect.5")->getValue()==100,"Warble Blue rack/details defaults");
    int replacement=-1;for(size_t i=0;i<p.patches().size();++i)
        if(int(i)!=patch&&p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")){replacement=int(i);break;}
    check(replacement>=0,"Warble replacement patch fixture");
    auto dropPatch=[&](int layer,int index){
        auto* target=dynamic_cast<juce::DragAndDropTarget*>(component(("layer."+juce::String(layer+1)).toRawUTF8()));
        check(target!=nullptr,"Patch drop target");
        juce::DragAndDropTarget::SourceDetails source(juce::var("qnd-patch:"+juce::String(index)),nullptr,{});
        check(target->isInterestedInDragSource(source),"Patch drop rejected");target->itemDropped(source);pump();
    };
    for(int profile:{1,2}){
        choose("effects.details.model",profile+1);
        slider("effects.details.layer.warble.speed")->setValue(78,juce::sendNotificationSync);
        slider("effects.details.layer.warble.tolerance")->setValue(83,juce::sendNotificationSync);
        slider("layer.selected.effect.5")->setValue(61,juce::sendNotificationSync);
        check(p.setLayerRackControlForProgram(p.programGeneration(),p.layerIdentity(0),qnd::layerRackOffsets[4]+1,1),"Warble bypass fixture");p.preparePendingEffects();pump();
        const auto kept=p.layerEffectsState(0);const auto oldToken=p.layerIdentity(0);const int latency=p.getLatencySamples();
        slider("effects.details.layer.warble.speed")->showTextBox();pump();
        const int next=p.layer(0).patch==patch?replacement:patch;dropPatch(0,next);
        check(p.layerIdentity(0)!=oldToken&&p.findLayerIdentity(oldToken)<0,"Patch replacement reused shaping target");
        check(bool(panel->getProperties()["targetActive"])&&int(panel->getProperties()["targetLayer"])==0,
              "Warble Details disappeared after explicit patch replacement");
        auto* speed=slider("effects.details.layer.warble.speed");auto* tolerance=slider("effects.details.layer.warble.tolerance");
        check(speed->isShowing()&&speed->isEnabled()&&tolerance->isShowing()&&tolerance->isEnabled()
            &&speed->getValue()==78&&tolerance->getValue()==83,"Warble controls were lost on patch replacement");
        check(p.layerEffectsState(0).values==kept.values&&p.layerEffectsState(0).order==kept.order
            &&std::abs(p.layer(0).tapeWarbleAmount-.61f)<1e-6f&&p.getLatencySamples()==latency,
              "Patch replacement changed rack state/Amount/PDC");
        check(p.layerEffectsState(1).values==untouched,"Patch replacement changed unrelated layer");
        const auto newToken=p.layerIdentity(0);dropPatch(0,next);check(p.layerIdentity(0)==newToken,"Same-patch load replaced Details target");
        secondLayer->mouseDown(clickAt(*secondLayer));pump();speed->setValue(79,juce::sendNotificationSync);
        check(p.layerEffectsState(0).values[qnd::warbleSpeedControl]==79&&p.layerEffectsState(1).values==untouched,
              "Rebound Warble edit followed selection instead of its rack");
        component("layer.1")->mouseDown(clickAt(*component("layer.1")));pump();
    }
    p.moveLayer(0,2);pump();check(int(panel->getProperties()["targetLayer"])==2,"Rebound Warble Details lost layer move");
    slider("effects.details.layer.warble.tolerance")->setValue(84,juce::sendNotificationSync);
    check(p.layerEffectsState(2).values[qnd::warbleToleranceControl]==84,"Rebound Warble edited wrong moved layer");
    p.clearLayer(2);pump();dropPatch(2,patch);
    check(!bool(panel->getProperties()["targetActive"]),"Cleared Warble Details silently rebound to a new rack");
    button("layer.selected.effect.5.details")->onClick();pump();const auto reload=state(p);p.setStateInformation(reload.getData(),int(reload.getSize()));pump();
    check(!bool(panel->getProperties()["targetActive"]),"Restored program silently rebound Warble Details");
    std::cout<<"PASS Blue/Purple explicit patch replacement keeps visible editable Details and preserves stale-target protection\n";
    concrete.keyStateChanged(false);{juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;for(int block=0;block<80;++block){midi.clear();p.processBlock(audio,midi);}}pump();
    snapshot(editor,"effects-rack-minimum");owner.reset();p.releaseResources();
    std::cout<<"PASS generic Details, bypass mirrors, logical drops and typing holds\n";
}
void effectsRackTests(P& p){
    backendRackSeamTests();
    static_assert(P::boundedShimmer==26&&P::longHall==27&&P::fetCompressor==28);
    static_assert(P::midiTargetLayerRack(0,0)==197&&P::midiTargetMasterRack(0,0)==725
        &&P::midiTargetLegacyCount==761&&P::midiTargetLayerWarble(0,0)==761
        &&P::midiTargetLayerWarble(7,4)==800&&P::midiTargetPreOctaverCount==801&&P::midiTargetPreChorusReturnCount==825&&P::midiTargetPreLimiterCount==833&&P::midiTargetMasterAmp()==834);
    qnd::LayerEffectsState original;
    for(int c=0;c<qnd::layerRackControlCount;++c)check(qnd::validRackValue(qnd::layerRackDescriptors[c],original.values[c]),"Invalid authored layer default");
    for(float x:{0.f,.25f,.75f,1.f})check(qnd::rackMidiValue(qnd::layerRackDescriptors[22],x)==qnd::mitfx::Equalizer::bellQFromNormalized(x),"Bell Q MIDI law");
    check(!qnd::validRackValue(qnd::masterRackDescriptors[7],10),"Detector HP gap admitted");
    // The legacy path must remain exact, including SC-55 echo and reset.
    for(bool sc55:{false,true}){
        qnd::BackendEffects legacy,rack;legacy.prepare(48000,64,sc55);rack.prepare(48000,64,sc55);
        check(rack.prepareRack(original),"Original rack prepare");
        for(int block=0;block<120;++block){
            std::array<float,64> a,b,c,d;for(int n=0;n<64;++n){a[n]=c[n]=float(.1*std::sin((block*64+n)*.071));b[n]=d[n]=-.6f*a[n];}
            const std::array<float,4> amounts{.32f,.41f,.58f,.37f};
            if(block==60){legacy.reset();rack.reset();}
            legacy.process(a,b,amounts);check(rack.processRack(c,d,amounts,original),"Original rack rejection");
            check(a==c&&b==d,"Original rack changed legacy PCM");
        }
    }
    p.newProgram();int patch=-1;
    for(size_t i=0;i<p.patches().size();++i)if(p.patches()[i].available&&p.patches()[i].id.starts_with("microsoft.gm98.")){patch=int(i);if(p.patches()[i].program==89)break;}
    check(patch>=0&&p.assignPatch(0,patch),"Effects musical fixture");p.setLayerGain(0,-18);p.prepareToPlay(48000,64);
    const auto legacy=xml(p);check(!legacy->hasAttribute("effectsRackVersion"),"Legacy program acquired rack extension");
    const int initialLatency=p.getLatencySamples();const auto generation=p.programGeneration(),token=p.layerIdentity(0);
    juce::AudioBuffer<float> audio(2,64);juce::MidiBuffer midi;
    auto render=[&](int blocks,bool note=false){double energy=0;for(int b=0;b<blocks;++b){midi.clear();if(note&&b==0)midi.addEvent(juce::MidiMessage::noteOn(1,60,juce::uint8(80)),7);
        p.processBlock(audio,midi);for(int ch=0;ch<2;++ch)for(int n=0;n<64;++n){const float x=audio.getSample(ch,n);check(std::isfinite(x)&&std::abs(x)<.892f,"Unsafe rack output");energy+=double(x)*x;}}return energy;};
    check(render(40,true)>1e-6,"Effects fixture silent");
    check(p.setLayerRackControlForProgram(generation,token,31,2),"Fuzz selection");p.preparePendingEffects();render(70);
    check(p.getLatencySamples()==initialLatency+18&&p.externalNoteOn(60),"Fuzz latency or note lifetime");
    check(p.setLayerRackControlForProgram(generation,token,32,1),"Fuzz bypass");render(40);
    check(p.getLatencySamples()==initialLatency+18,"Bypass changed Fuzz latency");
    check(p.setLayerRackControlForProgram(generation,token,31,0),"Original Drive selection");p.preparePendingEffects();render(70);
    check(p.getLatencySamples()==initialLatency+18,"Reservation changed on model deselection");
    for(int family:{0,2,3}){check(p.setLayerRackControlForProgram(generation,token,qnd::layerRackOffsets[family],1),"New layer model selection");p.preparePendingEffects();render(70);}
    check(p.masterEffectModelAvailable(P::longHall)&&p.masterEffectModelAvailable(P::fetCompressor),"Master model unavailable at 48k");
    p.setMasterEffect(0,P::longHall);p.setMasterEffect(1,P::fetCompressor);p.preparePendingEffects();render(100);
    check(p.getLatencySamples()==initialLatency+18+272,"Serial FET compensation");
    check(p.moveLayerEffectForProgram(generation,token,3,0)&&p.moveMasterEffectForProgram(generation,1,0),"Rack reordering");
    p.preparePendingEffects();render(100);check(p.externalNoteOn(60),"Rack edit erased held note");
    check(p.layerEffectsState(0).order[0]==3&&p.masterEffectsOrder()[0]==1,"Logical card order");
    check(p.setLayerRackControlForProgram(generation,token,54,1)&&std::abs(p.layer(0).effects[3]-.4f)<1e-6f,"Echo character full preset Amount");
    check(p.setLayerRackControlForProgram(generation,token,65,-9)&&p.setLayerRackControlForProgram(generation,token,54,2)
        &&p.layerEffectsState(0).values[65]==0,"Echo character Return reset");
    const auto saved=xml(p);check(saved->getIntAttribute("schema")==5&&saved->getIntAttribute("effectsRackVersion")==1&&saved->getNumChildElements()==12,"Rack state layout");
    for(int defect=0;defect<5;++defect){auto bad=std::make_unique<juce::XmlElement>(*saved);
        if(defect==0)bad->setAttribute("effectsRackVersion",2);
        if(defect==1)bad->getChildElement(0)->setAttribute("rack.order.1",bad->getChildElement(0)->getIntAttribute("rack.order.0"));
        if(defect==2)bad->getChildElement(0)->setAttribute("rack.echo.feedback","nan");
        if(defect==3)bad->getChildElement(9)->setAttribute("rack.fet.sidechain",10);
        if(defect==4)bad->getChildElement(9)->removeAttribute("rack.fet.attack");
        restore(p,*bad);check(xml(p)->isEquivalentTo(saved.get(),false),"Malformed rack state partially applied");}
    p.panicFromUI();render(10);check(audio.getMagnitude(0,64)==0,"Panic retained effect tail");
    restore(p,*saved);check(p.layerEffectsState(0).order[4]==4&&xml(p)->isEquivalentTo(saved.get(),false),"Four-family rack migration/roundtrip");
    check(!p.setLayerRackControlForProgram(generation,token,0,0),"Old target edited restored rack");
    restore(p,*legacy);check(p.layerEffectsState(0).original()&&p.masterEffectsOrder()==std::array<int,4>{0,1,2,3}
        &&p.getLatencySamples()==initialLatency,"Legacy migration retained new effect latency/state");
    // Learn preparation is control-thread work. Once admitted, model CCs must
    // work with no GUI timer/message pumping during an offline render.
    check(p.beginMidiLearn(P::midiTargetLayerRack(0,52)),"Echo model Learn prewarm");cc(p,70,127);render(70);
    check(p.layerEffectsState(0).model(3)==1,"Offline Echo model CC");
    check(p.beginMidiLearn(P::midiTargetMasterType(0)),"Master Type Learn prewarm");cc(p,71,127);render(120);
    check(p.masterEffect(0)==P::fetCompressor&&p.getLatencySamples()==initialLatency+272,"Offline prepared FET Type CC");
    const auto debug=p.captureDebugState().context;
    check(int(debug.getProperty("audio",{}).getProperty("audibleMasterEffects",{})[0])==P::fetCompressor,"Offline Type CC did not reach audible processing");
    p.clearMidiLearn(P::midiTargetLayerRack(0,52));p.clearMidiLearn(P::midiTargetMasterType(0));
    const auto warbleGeneration=p.programGeneration(),warbleToken=p.layerIdentity(0);
    const int preWarbleLatency=p.getLatencySamples();
    check(p.setLayerRackControlForProgram(warbleGeneration,warbleToken,qnd::layerRackOffsets[4],1),"Warble Blue profile selection");
    check(p.layer(0).tapeWarbleAmount==1.f&&p.layerEffectsState(0).values[68]==90.f&&p.layerEffectsState(0).values[69]==90.f,
        "Warble Blue first-selection defaults");
    p.preparePendingEffects();render(70);check(p.getLatencySamples()==preWarbleLatency+1983,"Warble Blue latency reservation");
    const auto writesBeforeEditor=p.layerEffectsState(0).warbleToleranceWrites.value();
    check(p.setLayerRackControlForProgram(warbleGeneration,warbleToken,qnd::warbleToleranceControl,90),
          "Explicit equal Tolerance edit");
    check(p.layerEffectsState(0).warbleToleranceWrites==writesBeforeEditor+1,"Editor dropped equal Tolerance write");
    const auto speedBeforeEditor=p.layerEffectsState(0).warbleSpeedWrites.value();
    for(float value:{100.f,100.f,90.f})
        check(p.setLayerRackControlForProgram(warbleGeneration,warbleToken,qnd::warbleSpeedControl,value),
              "Explicit Speed edit");
    check(p.layerEffectsState(0).warbleSpeedWrites==speedBeforeEditor+2,"Editor Speed endpoint parity");
    const auto warbleSaved=xml(p);check(warbleSaved->getIntAttribute("effectsRackVersion")==4
        &&warbleSaved->getChildElement(0)->getIntAttribute("rack.order.4")==4
        &&warbleSaved->getChildElement(0)->getDoubleAttribute("fx.tapeWarble")==1.0,"Warble Blue versioned state");
    check(p.setLayerRackControlForProgram(warbleGeneration,warbleToken,qnd::layerRackOffsets[4],0),"Warble Blue profile deselection");
    p.preparePendingEffects();render(70);check(p.getLatencySamples()==preWarbleLatency+1983,"Warble Blue sticky latency changed on deselection");
    restore(p,*warbleSaved);check(xml(p)->isEquivalentTo(warbleSaved.get(),false),"Warble Blue state roundtrip");
    constexpr int warbleMixTarget=P::midiTargetLayerWarble(0,0),warbleProfileTarget=P::midiTargetLayerWarble(0,1);
    constexpr int warbleSpeedTarget=P::midiTargetLayerWarble(0,3),warbleToleranceTarget=P::midiTargetLayerWarble(0,4);
    check(p.beginMidiLearn(warbleProfileTarget),"Warble Blue Profile Learn");cc(p,72,0);
    check(p.layerEffectsState(0).model(4)==0&&p.midiCCForTarget(warbleProfileTarget)==72,"Warble Blue Profile CC lower endpoint");
    cc(p,72,127);check(p.layerEffectsState(0).model(4)==2,"New Pitch Profile CC reaches Warble Purple");
    check(p.beginMidiLearn(warbleMixTarget),"Warble Blue Mix Learn");cc(p,73,127);
    check(p.layer(0).tapeWarbleAmount==1.f&&p.midiCCForTarget(warbleMixTarget)==73,"Warble Blue Mix CC upper endpoint");
    cc(p,73,0);check(std::abs(p.layer(0).tapeWarbleAmount-.01f)<1e-6f,"Warble Blue Mix CC lower endpoint");
    check(p.beginMidiLearn(warbleSpeedTarget),"Warble Blue Speed Learn");cc(p,74,0);
    check(p.layerEffectsState(0).values[68]==50.f,"Warble Blue Speed CC lower endpoint");cc(p,74,127);
    check(p.layerEffectsState(0).values[68]==100.f,"Warble Blue Speed CC upper endpoint");
    const auto speedBeforeRepeat=p.layerEffectsState(0).warbleSpeedWrites.value();
    cc(p,74,127);
    check(p.layerEffectsState(0).warbleSpeedWrites==speedBeforeRepeat+1,"Learned CC dropped equal Speed endpoint");
    check(p.beginMidiLearn(warbleToleranceTarget),"Warble Blue Tolerance Learn");cc(p,75,0);
    check(p.layerEffectsState(0).values[69]==50.f,"Warble Blue Tolerance CC lower endpoint");cc(p,75,127);
    check(p.layerEffectsState(0).values[69]==100.f,"Warble Blue Tolerance CC upper endpoint");
    const auto writesBeforeRepeat=p.layerEffectsState(0).warbleToleranceWrites.value();
    cc(p,75,127);
    check(p.layerEffectsState(0).warbleToleranceWrites==writesBeforeRepeat+1,"Learned CC dropped equal Tolerance write");
    const auto learnedWarble=xml(p);check(learnedWarble->getIntAttribute("effectsRackVersion")==4
        &&learnedWarble->getIntAttribute("midi.cc."+juce::String(warbleProfileTarget))==72
        &&learnedWarble->getIntAttribute("midi.cc."+juce::String(warbleToleranceTarget))==75,"Warble Blue MIDI mapping state");
    for(const int target:{warbleMixTarget,warbleProfileTarget,warbleSpeedTarget,warbleToleranceTarget})p.clearMidiLearn(target);
    std::cout<<"PASS effects rack defaults, Original PCM, state, routing, latency and lifecycle\n";
}
void effectsRackVst3Tests(const juce::File& bundle,bool purple=false,bool blueSticky=false,bool variable=false){
    P source;source.newProgram();int patch=-1;for(size_t i=0;i<source.patches().size();++i)if(source.patches()[i].available&&source.patches()[i].id=="microsoft.gm98.msb000.pc001"){patch=int(i);break;}
    check(patch>=0&&source.assignPatch(0,patch),"Actual rack VST3 fixture");source.setLayerGain(0,-18);
    P dryBaseline;dryBaseline.newProgram();check(dryBaseline.assignPatch(0,patch),"VST3 latency baseline patch");dryBaseline.setLayerGain(0,-18);
    const auto generation=source.programGeneration(),token=source.layerIdentity(0);
    if(blueSticky)check(source.setLayerRackControlForProgram(generation,token,66,1),"Actual VST3 Blue reservation before Purple");
    for(int f=0;f<5;++f)check(source.setLayerRackControlForProgram(generation,token,qnd::layerRackOffsets[f],f==1||f==4&&purple?2.f:1.f),"Actual VST3 rack model");
    constexpr int mixTarget=P::midiTargetLayerWarble(0,0),bypassTarget=P::midiTargetLayerWarble(0,2);
    constexpr int speedTarget=P::midiTargetLayerWarble(0,3),toleranceTarget=P::midiTargetLayerWarble(0,4);
    for(const auto [target,controller]:std::array<std::pair<int,int>,4>{{{mixTarget,73},{bypassTarget,76},{speedTarget,74},{toleranceTarget,75}}}){
        check(source.beginMidiLearn(target),"Actual VST3 Warble MIDI learn");cc(source,controller,127);
    }
    source.setMasterEffect(0,P::longHall);source.setMasterEffect(1,P::fetCompressor);
    check(source.moveLayerEffectForProgram(generation,token,3,0)&&source.moveMasterEffectForProgram(generation,1,0),"Actual VST3 order");
    const auto saved=state(source);juce::XmlElement wrapper("VST3PluginState");wrapper.createNewChildElement("IComponent")->addTextElement(saved.toBase64Encoding());
    juce::MemoryBlock hostState;juce::AudioProcessor::copyXmlToBinary(wrapper,hostState);
    juce::VST3PluginFormat format;juce::OwnedArray<juce::PluginDescription> descriptions;format.findAllTypesForFile(descriptions,bundle.getFullPathName());check(descriptions.size()==1,"Actual rack VST3 scan");
    juce::String error;auto instance=format.createInstanceFromDescription(*descriptions[0],48000,64,error);check(instance!=nullptr,"Actual rack VST3 creation");
    qnd::tests::ScopedVst3ProviderLifetime providerLifetime;
    for(double rate:{44100.,48000.,96000.,88200.,192000.,44113.25,170666.7}){
        // Purple qualification remains its established integer-rate scope.
        if(purple&&rate!=44100.&&rate!=48000.&&rate!=96000.&&rate!=192000.)continue;
        const int maximum=variable?512:64;
        dryBaseline.prepareToPlay(rate,maximum);
        const unsigned purpleDelay=rate==44100?1058u:rate==48000?1152u:rate==96000?2304u:4608u;
        const unsigned blueBase=rate==44100?1764u:rate==48000?1920u:rate==96000?3840u:rate==88200?3528u:rate==192000?7680u:rate==44113.25?1764u:6826u;
        const unsigned expectedWarble=purple&&!blueSticky?purpleDelay:blueBase+unsigned(maximum-1);
        const unsigned expectedRackLatency=expectedWarble+18; // Independent native-clock table plus Fuzz.
        const int expectedHostLatency=dryBaseline.getLatencySamples()+int(expectedRackLatency)+(rate==44113.25||rate==170666.7?0:int(rate*.005)+32); // FET is the later serial slot.
        source.setStateInformation(saved.getData(),int(saved.getSize()));instance->setStateInformation(hostState.getData(),int(hostState.getSize()));
        source.prepareToPlay(rate,maximum);instance->setRateAndBufferSizeDetails(rate,maximum);instance->prepareToPlay(rate,maximum);
        check(xml(*instance)->isEquivalentTo(xml(source).get(),false),"Actual rack VST3 state/order/parameters");
        check(source.getLatencySamples()==expectedHostLatency&&instance->getLatencySamples()==expectedHostLatency,"VST3 did not report independently expected rack/PDC latency");double energy=0;
        const int latency=source.getLatencySamples();
        for(int block=0;block<600;++block){const int frames=variable?std::array<int,6>{512,1,31,127,3,256}[size_t(block%6)]:64;
            juce::AudioBuffer<float> a(2,frames),b(2,frames);juce::MidiBuffer ma,mb;
            const auto event=[&](juce::MidiMessage message,int offset){ma.addEvent(message,std::min(offset,frames-1));};
            if(block==0)event(juce::MidiMessage::noteOn(1,60,juce::uint8(85)),9);if(block==120)event(juce::MidiMessage::noteOff(1,60),17);
            if(block==2)event(juce::MidiMessage::controllerEvent(1,74,0),11);
            if(block==3)event(juce::MidiMessage::controllerEvent(1,75,0),13);
            if(block==4)event(juce::MidiMessage::controllerEvent(1,73,0),15);
            if(block==5)event(juce::MidiMessage::controllerEvent(1,76,127),17);
            if(block==6)event(juce::MidiMessage::controllerEvent(1,76,0),19);
            if(block==7)event(juce::MidiMessage::controllerEvent(1,73,127),21);
            if(block==8)event(juce::MidiMessage::controllerEvent(1,74,127),23);
            if(block==9||block==70)event(juce::MidiMessage::controllerEvent(1,75,127),25);
            if(block==71){
                event(juce::MidiMessage::controllerEvent(1,75,127),4);
                event(juce::MidiMessage::controllerEvent(1,74,127),11);
                event(juce::MidiMessage::controllerEvent(1,74,127),12);
                event(juce::MidiMessage::controllerEvent(1,74,102),13);
                event(juce::MidiMessage::controllerEvent(1,75,127),42);
            }
            mb=ma;
            source.processBlock(a,ma);instance->processBlock(b,mb);
            for(int ch=0;ch<2;++ch)for(int n=0;n<frames;++n){const float x=a.getSample(ch,n),y=b.getSample(ch,n);check(x==y&&std::isfinite(y)&&std::abs(y)<.892f,"Actual rack VST3 differs from processor PCM");energy+=double(y)*y;}
            if(block==2||block==3||block==4||block==5||block==6||block==7||block==8||block==9){
                const auto productState=xml(source),vstState=xml(*instance);auto* productLayer=productState->getChildElement(0);auto* vstLayer=vstState->getChildElement(0);
                check(productLayer&&vstLayer&&productState->isEquivalentTo(vstState.get(),false),"VST3 MIDI automation state diverged");
                if(block==2)check(productLayer->getDoubleAttribute("rack.warble.speed")==50,"VST3 Speed CC lower endpoint");
                if(block==3)check(productLayer->getDoubleAttribute("rack.warble.tolerance")==50,"VST3 Tolerance CC lower endpoint");
                if(block==4)check(std::abs(productLayer->getDoubleAttribute("fx.tapeWarble")-.01)<1e-8,"VST3 Mix CC lower endpoint");
                if(block==5)check(productLayer->getDoubleAttribute("rack.warble.bypass")==1,"VST3 bypass CC on");
                if(block==6)check(productLayer->getDoubleAttribute("rack.warble.bypass")==0,"VST3 bypass CC off");
                if(block==7)check(productLayer->getDoubleAttribute("fx.tapeWarble")==1,"VST3 Mix CC upper endpoint");
                if(block==8)check(productLayer->getDoubleAttribute("rack.warble.speed")==100,"VST3 Speed CC upper endpoint");
                if(block==9)check(productLayer->getDoubleAttribute("rack.warble.tolerance")==100,"VST3 Tolerance CC upper endpoint");
            }
            check(source.getLatencySamples()==latency&&instance->getLatencySamples()==latency,"Warble MIDI automation changed host latency");}
        check(energy>1e-6,"Actual rack VST3 silent");source.releaseResources();instance->releaseResources();
    }
    std::cout<<"PASS actual rack VST3 restoration, capacity PDC and original-callback audio at established and general Blue rates\n";
}
}
