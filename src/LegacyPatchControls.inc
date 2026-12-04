// Local adapter metadata; no ROM bytes or infrastructure paths.
PatchControlProfile scProfile(ScBank& bank,EmuSC::Synth& synth,const Patch& patch) {
    PatchControlProfile result;
    result.sourceFingerprints={
        "SC55-v1.21/control:effc6132d68f7e300aaef915ccdd08aba93606c22d23e580daf9ea6617913af1",
        "SC55-v1.21/cpu:7e1bacd1d7c62ed66e465ba05597dcd60dfc13fc23de0287fdbce6cf906c6544",
        "SC55-v1.21/wave-a:5655509a531804f97ea2d7ef05b8fec20ebf46216b389a84c44169257a4d2007",
        "SC55-v1.21/wave-b:c655b159792d999b90df9e4fa782cf56411ba1eaa0bb3ac2bdaf09e1391006b1",
        "SC55-v1.21/wave-c:334b2d16be3c2362210fdbec1c866ad58badeb0f84fd9bf5d0ac599baf077cc2"};
    if(patch.object==PatchObject::drumKit) {
        for(auto& c:result.controls) {
            c.availability=ControlAvailability::notImplemented;
            c.reason="Per-key rhythm shaping is not implemented; original native envelopes remain active";
        }
        finalizeControlProfile(result,patch.id);return result;
    }
    const auto index=patch.nativeTone>=0 ? patch.nativeTone : bank.control->variation(patch.bankMsb)[patch.program];
    if(index==0xffff || index>=bank.control->numInstruments())return result;
    const auto& instrument=bank.control->instrument(index);
    std::array<unsigned,patchControlCount> eligible{};unsigned total=0;
    for(unsigned slot=0;slot<2;++slot) {
        const auto& p=instrument.partials[slot];
        if(!(instrument.partialsUsed&(1u<<slot)) || p.partialIndex==0xffff)continue;
        const bool filter=p.TVFType==0||p.TVFType==1;
        const bool envelope=filter&&p.TVFEnvDepth!=0;
        std::array<int,128> samples;
        for(int k=0;k<128;++k)samples[k]=synth.qnd_sample_for_key(index,slot,k);
        for(int low=0;low<128;) {
            if(samples[low]==0xffff){++low;continue;}
            int high=low;while(high<127&&samples[high+1]==samples[low])++high;
            total+=high-low+1;
            for(size_t c=0;c<patchControlCount;++c) {
                if((c>=3&&c<6&&!envelope)||(c>=6&&!filter))continue;
                ControlTarget target;target.partial=slot;target.keyLow=low;target.keyHigh=high;
                target.units="ROM codes; native GS offset is 64 + Amount x 50";
                target.origin="SC-55 v1.21 instrument "+std::to_string(index)+", sample "+std::to_string(samples[low]);
                switch(c) {
                    case 0: target.originalValues={double(p.TVAEnvT1),double(p.TVAEnvT2)};break;
                    case 1: target.originalValues={double(p.TVAEnvT3),double(p.TVAEnvT4)};break;
                    case 2: target.originalValues={double(p.TVAEnvT5)};break;
                    case 3: target.originalValues={double(p.TVFEnvT1),double(p.TVFEnvT2)};break;
                    case 4: target.originalValues={double(p.TVFEnvT3),double(p.TVFEnvT4)};break;
                    case 5: target.originalValues={double(p.TVFEnvT5)};break;
                    case 6: target.originalValues={double(p.TVFBaseFlt)};break;
                    case 7: target.originalValues={double(p.TVFResonance)};break;
                }
                eligible[c]+=high-low+1;result.controls[c].targets.push_back(std::move(target));
            }
            low=high+1;
        }
    }
    for(size_t c=0;c<patchControlCount;++c) {
        auto& info=result.controls[c];
        if(eligible[c]) {
            info.availability=eligible[c]<total?ControlAvailability::someTones:ControlAvailability::available;
            info.reason=c<6?"Native GS Attack / Decay / Release jointly controls TVA and active TVF envelopes":"Native GS filter parameter";
            info.mappingEvidence="docs/envelope-controls/evidence.md#sc55";
            info.behaviourEvidence="QnD.PatchControls/sc55";
            if(c>=3&&c<6)info.canonical=int(c)-3;
            if(c==6)info.maximum=0; // This pinned native TVF path only lowers the ROM cutoff.
        } else if(c>=3&&c<6&&eligible[6]) {
            info.availability=ControlAvailability::notUsed;info.reason="Active filters have zero envelope depth";
        } else info.reason="No verified active filter mapping for playable tones";
    }
    finalizeControlProfile(result,patch.id);return result;
}

bool mtPcm(const MT32Emu::TimbreParam& t,unsigned i) {
    constexpr unsigned structures[]{0,0,2,2,1,3,3,0,3,0,2,1,3};
    const auto structure=i<2?t.common.partialStructure12:t.common.partialStructure34;
    return structure<13 && (structures[structure]&((i&1)?1:2))!=0;
}
PatchControlProfile mtProfile(const MT32Emu::TimbreParam& timbre,const Patch& patch) {
    PatchControlProfile result;
    result.sourceFingerprints={
        "MT32-old-v1.07/control:a73a06c23ed38370e58a11fb1b86f7ea4c547061a60d7aa62bae446235fd2dff",
        "MT32-old-v1.07/pcm:d9164063f293410cf33f2f64cdcea6893b44723fe41938e07ec9aef58b406238"};
    if(patch.object==PatchObject::drumKit) {
        for(auto& c:result.controls) {
            c.availability=ControlAvailability::notImplemented;
            c.reason="Per-key rhythm shaping is not implemented; original native envelopes remain active";
        }
        finalizeControlProfile(result,patch.id);return result;
    }
    unsigned total=0;std::array<unsigned,patchControlCount> eligible{};
    for(unsigned slot=0;slot<4;++slot) {
        if(!(timbre.common.partialMute&(1u<<slot)))continue;
        ++total;const auto& p=timbre.partial[slot];
        const auto structure=slot<2?timbre.common.partialStructure12:timbre.common.partialStructure34;
        if(structure>=13)continue;
        for(size_t c=0;c<patchControlCount;++c) {
            if(c>=3&&(mtPcm(timbre,slot)||(c<6&&p.tvf.envDepth==0)))continue;
            auto& info=result.controls[c];ControlTarget target;target.partial=slot;
            target.units=c==7?"Native code 0..30; Amount adds up to 15":"Native code 0..100; Amount adds up to 50";
            target.origin="MT-32 v1.07 prepared timbre temporary memory";
            if(c<6) {
                const auto* time=c<3?p.tva.envTime:p.tvf.envTime;
                const auto stage=c%3;
                const unsigned begin=stage==0?0:stage==1?1:4,end=stage==0?1:stage==1?4:5;
                for(unsigned i=begin;i<end;++i)target.originalValues.push_back(time[i]);
            } else target.originalValues={double(c==6?p.tvf.cutoff:p.tvf.resonance)};
            info.targets.push_back(std::move(target));++eligible[c];
        }
    }
    for(size_t c=0;c<patchControlCount;++c) {
        auto& info=result.controls[c];
        if(eligible[c]) {
            info.availability=eligible[c]<total?ControlAvailability::someTones:ControlAvailability::available;
            info.reason=timbre.common.noSustain?"Native no-sustain mode is preserved":"Native LA parameter";
            if(c==7)info.reason="Native resonance also contributes to TVA level";
            info.mappingEvidence="docs/envelope-controls/evidence.md#mt32";
            info.behaviourEvidence="QnD.PatchControls/mt32";
        } else if(c>=3&&timbre.common.partialStructure12<13&&timbre.common.partialStructure34<13) {
            info.availability=ControlAvailability::notUsed;
            info.reason=c<6?"PCM tones or zero filter-envelope depth":"PCM tones do not use TVF";
        }
    }
    finalizeControlProfile(result,patch.id);return result;
}
