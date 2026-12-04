// SPDX-License-Identifier: AGPL-3.0-only
// Included after Processor::Runtime so host writes can reuse the live rack.

host::Parameter* Processor::hostParameterFor(int id) const noexcept {
    using C=host::Control;
    const auto at=[this](C control,int slot=0,int index=0) {
        const auto offset=host::parameterIndex({control,slot,index});
        return offset<hostParameters_.size()?hostParameters_[offset]:nullptr;
    };
    if(id<0)return nullptr;
    if(id<midiMasterTargetBase) {
        const int layer=id/midiLayerTargetCount, control=id%midiLayerTargetCount;
        if(control==0)return at(C::layerGain,layer);
        if(control==1)return at(C::layerPan,layer);
        if(control==2)return at(C::layerTranspose,layer);
        if(control<3+effectCount)return at(C::layerAmount,layer,control-3);
        return at(C::layerShape,layer,control-3-effectCount);
    }
    if(id==midiTargetMasterGain())return at(C::outputGain);
    if(id<midiTargetMasterTypeBase)return at(C::masterAmount,id-midiTargetMasterGain()-1);
    if(id<midiTargetLayerMuteBase)return at(C::masterType,id-midiTargetMasterTypeBase);
    if(id<midiTargetLayerSoloBase)return at(C::layerMute,id-midiTargetLayerMuteBase);
    if(id<midiTargetLayerVelocityBase)return at(C::layerSolo,id-midiTargetLayerSoloBase);
    if(id<midiTargetLayerPolarityBase)return at(C::layerVelocity,id-midiTargetLayerVelocityBase);
    if(id<midiTargetShimmerBase)return at(C::layerPolarity,id-midiTargetLayerPolarityBase);
    if(id<midiTargetLayerRackBase) {
        const int relative=id-midiTargetShimmerBase;
        return at(C::masterShimmer,relative/shimmerControlCount,relative%shimmerControlCount);
    }
    if(id<midiTargetMasterRackBase) {
        const int relative=id-midiTargetLayerRackBase;
        return at(C::layerRack,relative/layerRackMidiControlCount,relative%layerRackMidiControlCount);
    }
    if(id<midiTargetLegacyCount) {
        const int relative=id-midiTargetMasterRackBase;
        return at(C::masterRack,relative/legacyMasterRackControlCount,relative%legacyMasterRackControlCount);
    }
    if(id<midiTargetPreOctaverCount) {
        const int relative=id-midiTargetTapeWarbleBase;
        const int layer=relative/tapeWarbleMidiControlCount, control=relative%tapeWarbleMidiControlCount;
        return control==0?at(C::layerAmount,layer,4):at(C::layerRack,layer,layerRackOffsets[4]+control-1);
    }
    if(id<midiTargetPreChorusReturnCount) {
        const int relative=id-midiTargetOctaverBase;
        const int layer=relative/octaverMidiControlCount,control=relative%octaverMidiControlCount;
        return control==0?at(C::layerAmount,layer,5):at(C::layerRack,layer,octaverModelControl+control-1);
    }
    if(id<midiTargetPreLimiterCount)return at(C::layerRack,id-midiTargetOriginalChorusReturnBase,originalChorusReturnControl);
    if(isMasterEqMidiTarget(id)) {
        const int relative=id-midiTargetMasterEqBase,slot=relative/masterEqMidiStride,control=relative%masterEqMidiStride;
        return control==0?at(C::masterEqModel,slot):at(C::masterEqControl,slot,masterEqOutputControl+control-1);
    }
    switch(id) {
        case midiTargetLimiter():return at(C::limiterThreshold);
        case midiTargetMasterAmp():return at(C::outputAmp);
        case hostTargetLimiterEnabled:return at(C::limiterEnabled);
        case hostTargetPitchBend:return at(C::pitchBend);
        case hostTargetModWheel:return at(C::modWheel);
        case hostTargetSustain:return at(C::sustain);
        case hostTargetSostenuto:return at(C::sostenuto);
        default:return nullptr;
    }
}

void Processor::beginHostParameterGesture(int id) {
    if(auto* parameter=hostParameterFor(id))parameter->beginChangeGesture();
}

void Processor::endHostParameterGesture(int id) {
    if(auto* parameter=hostParameterFor(id))parameter->endChangeGesture();
}

void Processor::notifyHostParameterChanged(int id) {
    if(auto* parameter=hostParameterFor(id))parameter->notifyHostValue();
}

void Processor::notifyHostParameterChanged(int id,float normalized) {
    if(auto* parameter=hostParameterFor(id))parameter->sendValueChangedMessageToListeners(normalized);
}

void Processor::notifyHostParameterEdit(int id) {
    beginHostParameterGesture(id);
    notifyHostParameterChanged(id);
    endHostParameterGesture(id);
}

void Processor::notifyHostParameterEdit(int id,float normalized) {
    beginHostParameterGesture(id);
    notifyHostParameterChanged(id,normalized);
    endHostParameterGesture(id);
}

float Processor::readHostParameter(host::Target target) const noexcept {
    using C=host::Control;
    const auto [control,slot,index]=target;
    const auto& layer=layers_[slot]; // Scalar targets use slot zero.
    switch(control) {
        case C::layerGain:return layer.gain.load();
        case C::layerPan:return layer.pan.load();
        case C::layerTranspose:return float(layer.transpose.load());
        case C::layerVelocity:return layer.velocityCurve.load();
        case C::layerMute:return float(layer.mute.load());
        case C::layerSolo:return float(layer.solo.load());
        case C::layerPolarity:return float(layer.polarityInverted.load());
        case C::layerShape:return layer.shape[index].load();
        case C::layerAmount:
            if(index==4)return layer.tapeWarbleAmount.load();
            if(index==5)return layer.octaverAmount.load();
            return layer.effects[index].load();
        case C::layerRack:
            if(index==warbleSpeedControl)return std::bit_cast<float>(std::uint32_t(layer.warbleSpeed.load()));
            if(index==warbleToleranceControl)return std::bit_cast<float>(std::uint32_t(layer.warbleTolerance.load()));
            return layer.rack[index].load();
        case C::masterType:return float(masterEqualizerMode(masterEffect(slot))!=0?off:masterEffect(slot));
        case C::masterEqModel:return float(masterEqualizerMode(masterEffect(slot)));
        case C::masterEqControl:return masterRack_[slot][index].load();
        case C::masterAmount:return masterAmount(slot);
        case C::masterRack:return masterRack_[slot][index].load();
        case C::masterShimmer:return masterShimmer_[slot][index].load();
        case C::outputGain:return masterGain();
        case C::outputAmp:return masterAmp();
        case C::limiterEnabled:return float(outputLimiterEnabled());
        case C::limiterThreshold:return outputLimiterThresholdDb();
        case C::pitchBend:return float(pitchWheel());
        case C::modWheel:return float(modWheel());
        case C::sustain:
        case C::sostenuto: {
            const unsigned pedal=control==C::sustain?0u:1u;
            if(const auto queued=hostPerformanceCommands_[pedal+2u].load())return float(((queued>>16)&127u)>=64u);
            return float(performancePedalValue(pedal==0?64:66)>=64);
        }
    }
    return 0.f;
}

void Processor::enqueueHostParameter(host::Target target,float value) noexcept {
    const auto index=host::parameterIndex(target);
    if(index>=host::parameterCount||!std::isfinite(value))return;
    const auto state=hostStateEpoch_.load(std::memory_order_acquire);
    hostPending_[index].store((uint64_t(state)<<32u)|std::bit_cast<uint32_t>(value),std::memory_order_release);
    hostWritePending_.store(true,std::memory_order_release);
}

bool Processor::writePatchShape(Runtime& rt,int layer,size_t control,float value,bool normalized) noexcept {
    const auto& engine=rt.engines[layer];
    if(!engine)return false;
    const auto& profile=engine->patchControlProfile();
    if(!patchControlEditable(profile,control))return false;
    const auto& selected=profile.controls[control];
    const int canonical=selected.canonical>=0?selected.canonical:int(control);
    value=normalized?selected.minimum+value*(selected.maximum-selected.minimum)
        :std::clamp(value,selected.minimum,selected.maximum);
    for(size_t c=0;c<patchControlCount;++c) {
        const auto& info=profile.controls[c];
        if(info.enabled()&&(info.canonical>=0?info.canonical:int(c))==canonical) {
            layers_[layer].shape[c].store(value,std::memory_order_relaxed);
            rt.shapes[layer][c].store(value,std::memory_order_relaxed);
        }
    }
    return true;
}

void Processor::applyHostParameter(Runtime& rt,host::Target target,float value,bool allowAutoActivation) noexcept {
    using C=host::Control;
    const auto [control,slot,index]=target;
    const auto layerModel=[&](int family) {return int(layers_[slot].rack[layerRackOffsets[family]].load());};
    const auto masterAdmitted=[&] {
        const int type=masterEffect(slot);
        return type!=off&&masterEffectModelAvailable(type);
    };
    switch(control) {
        case C::layerGain:setLayerGain(slot,value);break;
        case C::layerPan:setLayerPan(slot,value);break;
        case C::layerTranspose:
            rt.hostTransposeUsed[slot].store(true,std::memory_order_relaxed);
            layers_[slot].transpose.store(int(std::lround(value)),std::memory_order_relaxed);
            ++revision;
            break;
        case C::layerVelocity:setLayerVelocityCurve(slot,value);break;
        case C::layerMute:setLayerMute(slot,value>=.5f);break;
        case C::layerSolo:setLayerSolo(slot,value>=.5f);break;
        case C::layerPolarity:setLayerPolarity(slot,value>=.5f);break;
        case C::layerShape:if(writePatchShape(rt,slot,size_t(index),value,false))++revision;break;
        case C::layerAmount:
            if(rt.engines[slot]&&layerEffectModelAvailable(index,layerModel(index))){
                writeLayerEffectAmount(slot,index,value,allowAutoActivation);++revision;
            }
            break;
        case C::layerRack: {
            const int family=layerRackFamily(index);
            if(!rt.engines[slot])break;
            if(index>layerRackOffsets[family]+1&&!layerEffectModelAvailable(family,layerModel(family)))break;
            if(index==57&&layers_[slot].rack[55].load()==0.f)break; // BPM is inactive in Free mode.
            setLayerRackControl(slot,index,value);
            break;
        }
        case C::masterType:setMasterEffect(slot,int(value));break;
        case C::masterEqModel: {
            const int type=masterEqTypeForMode(int(value));
            if(type!=off||masterEqualizerMode(masterEffect(slot))!=0)setMasterEffect(slot,type);
            break;
        }
        case C::masterEqControl:if(masterAdmitted())setMasterRackControl(slot,index,value);break;
        case C::masterAmount:if(masterAdmitted())setMasterAmount(slot,value);break;
        case C::masterRack:if(masterAdmitted())setMasterRackControl(slot,index,value);break;
        case C::masterShimmer:
            if(masterEffect(slot)==boundedShimmer&&masterAdmitted()&&(index!=shimmerPitch
                ||int(masterShimmer_[slot][shimmerCharacter].load())==1))
                setMasterShimmerControl(slot,index,value);
            break;
        case C::outputGain:setMasterGain(value);break;
        case C::outputAmp:setMasterAmp(value);break;
        case C::limiterEnabled:setOutputLimiterEnabled(value>=.5f);break;
        case C::limiterThreshold:setOutputLimiterThresholdDb(value);break;
        case C::pitchBend: {
            const unsigned bend=unsigned(value);
            displayedPitch_.store(int(bend),std::memory_order_relaxed);
            hostPerformanceCommands_[0].store(hostPerformanceFlag|0xe0u|((bend&127u)<<8u)|((bend>>7u)<<16u));
            break;
        }
        case C::modWheel:
            displayedMod_.store(int(value),std::memory_order_relaxed);
            hostPerformanceCommands_[1].store(hostPerformanceFlag|0xb0u|(1u<<8u)|(unsigned(value)<<16u));
            break;
        case C::sustain:
        case C::sostenuto: {
            const unsigned pedal=control==C::sustain?0u:1u;
            const unsigned number=pedal==0?64u:66u;
            hostPerformanceCommands_[2u+pedal].store(hostPerformanceFlag|hostPedalFlag|0xb0u|(number<<8u)
                |(value>=.5f?127u<<16u:0u));
            break;
        }
    }
}

namespace {
int hostWritePhase(host::Target target) noexcept {
    using C=host::Control;
    if(target.control==C::masterType||target.control==C::masterEqModel)return 0;
    if(target.control==C::masterShimmer&&target.index==shimmerCharacter)return 1;
    if(target.control==C::layerRack) {
        const int id=target.index;
        if(id==layerRackOffsets[layerRackFamily(id)])return 0;
        if(id==46||id==54)return 1; // Geometry and Echo character recipes write companion settings.
        if(layerRackDescriptors[id].discrete())return 2;
    }
    return 3;
}
}

void Processor::drainHostParameterWrites(Runtime& rt) noexcept {
    if(rt.hostStateEpoch!=hostStateEpoch_.load(std::memory_order_acquire)
        ||!hostWritePending_.exchange(false,std::memory_order_acq_rel))return;

    using C=host::Control;
    std::array<uint64_t,host::parameterCount> writes{};
    std::array<std::array<bool,layerRackFamilyCount>,layerCount> explicitOff{};
    for(size_t i=0;i<writes.size();++i) {
        auto value=hostPending_[i].load(std::memory_order_acquire);
        if(value==0)continue;
        if(rt.hostStateEpoch!=hostStateEpoch_.load(std::memory_order_acquire)
            ||!hostPending_[i].compare_exchange_strong(value,0,std::memory_order_acq_rel)) {
            hostWritePending_.store(true,std::memory_order_release);
            continue;
        }
        if(uint32_t(value>>32u)==rt.hostStateEpoch)writes[i]=value;
    }
    for(int phase=0;phase<4;++phase) {
        for(size_t i=0;i<writes.size();++i) {
            if(writes[i]==0)continue;
            if(rt.hostStateEpoch!=hostStateEpoch_.load(std::memory_order_acquire))return;
            const auto target=hostParameters_[i]->target();
            if(hostWritePhase(target)!=phase)continue;
            const float value=std::bit_cast<float>(uint32_t(writes[i]));
            if(target.control==C::layerRack) {
                const int family=layerRackFamily(target.index), first=layerRackOffsets[family];
                if ((target.index==first&&layerEffectModelOff(family,int(value)))
                    ||(target.index==first+1&&value>=.5f))
                    explicitOff[target.slot][family]=true;
            }
            const bool activate=target.control!=C::layerAmount||!explicitOff[target.slot][target.index];
            applyHostParameter(rt,target,value,activate);
            if(phase<3)hostReadbackPending_.store(true,std::memory_order_release);
        }
    }
}

void Processor::flushHostParameters() noexcept {
    if(!hostWritePending_.load(std::memory_order_acquire)
        ||hostCallbackActive_.test_and_set(std::memory_order_acquire))return;
    Runtime* rt;
    do {rt=published_.load();hazard_.store(rt);}while(rt!=published_.load());
    if(rt)drainHostParameterWrites(*rt);
    hazard_.store(nullptr);
    hostCallbackActive_.clear(std::memory_order_release);
}

void Processor::refreshHostParameterReadback() {
    if(hostReadbackPending_.exchange(false,std::memory_order_acq_rel)&&wrapperType==wrapperType_VST3)
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));
}

bool isQndHostParameter(const juce::AudioProcessorParameter& parameter) noexcept {
    return dynamic_cast<const host::Parameter*>(&parameter)!=nullptr;
}

void flushQndHostParameters(juce::AudioProcessor& processor) noexcept {
    static_cast<Processor&>(processor).flushHostParameters();
}

void Processor::serviceStoppedHostWrites(bool snapshot) {
    if(!hostWritePending_.load(std::memory_order_acquire))return;
    std::lock_guard lock(controlMutex_);
    const auto grace=uint32_t(std::max(250.0,2000.0*maxBlock_/rate_));
    if(!snapshot&&lastHostCallbackMs_.load(std::memory_order_relaxed)!=0
        &&juce::Time::getMillisecondCounter()-lastHostCallbackMs_.load(std::memory_order_relaxed)<grace)return;
    if(hostCallbackActive_.test_and_set(std::memory_order_acquire))return;
    if(current_)drainHostParameterWrites(*current_);
    hostCallbackActive_.clear(std::memory_order_release);
}
