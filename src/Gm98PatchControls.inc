  qnd::PatchControlProfile patchControlProfile(int msb,int lsb,int program) const override {
    qnd::PatchControlProfile profile;
    profile.sourceFingerprints={std::string(gm16Hash),std::string(dmsynthHash),
      "2ba680dcb39ce20e8d054435481fec3942de26ff5f7a7e11a3a59fe1b34a64be",
      "4b8ef0578050964c3544b92c8066e98483a55e8f369a772b4c8a2522b21ee0c7",
      "f1ed7db6cdbe930f653c925f1d0850308a425eb8b887800899ea7d7dee302ec3",
      "2700edca65524fce32ccb39a15960da18f3e66e64eaaea75858fe82536282de8",
      "77cf261ef04de28a15405e826da82fb614bc3d5cbe95c4eb98b2bc8da6d62de0"};
    profile.runtimeFidelity="QnD uses a continuous EG1 approximation; omitted Attack/Decay/Sustain follow pinned DX6.1 compiler defaults. The omitted Release fallback remains unqualified. QnD does not apply GM98 TVA velocity-to-Attack or key-to-Decay routes. Selected native probes do not establish profile-wide route applicability, safe edit bounds, stage coupling, or broad Release lifecycle/completion. Native table quantization, segment scheduling and original Win98 PCM parity remain unqualified.";
    for(size_t c=3;c<qnd::patchControlCount;++c) {
      profile.controls[c].availability=qnd::ControlAvailability::notImplemented;
      profile.controls[c].reason="Pinned GM16 has no filter articulation; Win98 TVF behaviour is not verified or implemented";
      profile.controls[c].mappingEvidence="docs/envelope-controls/gm98-intake-2026-10-17.md#tvf-boundary";
    }
    Channel channel;channel.bankMsb=static_cast<uint8_t>(msb);channel.bankLsb=lsb==6||lsb==7?0:static_cast<uint8_t>(lsb);
    channel.percussion=lsb==7;channel.program=static_cast<uint8_t>(program);
    const auto* instrument=findInstrument(channel);if(!instrument)return profile;
    for(size_t c=0;c<3;++c) {
      auto& info=profile.controls[c];unsigned total=0,unused=0;
      for(size_t r=0;r<instrument->regions.size();++r) {
        const auto& region=instrument->regions[r];if(region.velocityHigh<1)continue;++total;
        const auto has=[c](const Envelope& e){return c==0?e.attackSet:c==1?e.decaySet:e.releaseSet;};
        const auto value=[c](const Envelope& e){return c==0?e.attackSeconds:c==1?e.decaySeconds:e.releaseSeconds;};
        const auto sustain=region.envelope.sustainSet?region.envelope.sustain:instrument->envelope.sustain;
        // A full native sustain has no decay excursion, regardless of its time.
        // The loader's full-sustain default is qualified independently of the
        // presence of an explicit DLS Decay/Sustain connection.
        if(c==1 && sustain>=1.0F) {++unused;continue;}
        const bool regionValue=has(region.envelope);
        if(!regionValue && !has(instrument->envelope))continue;
        qnd::ControlTarget target;target.partial=static_cast<unsigned>(r);
        target.keyLow=region.keyLow;target.keyHigh=region.keyHigh;
        target.velocityLow=std::max(1,int(region.velocityLow));target.velocityHigh=region.velocityHigh;
        target.originalValues={value(regionValue?region.envelope:instrument->envelope)};target.units="seconds";
        target.origin=regionValue?"DLS region articulation":"Inherited DLS instrument articulation";
        info.targets.push_back(std::move(target));
      }
      if(!info.targets.empty()) {
        info.availability=info.targets.size()==total?qnd::ControlAvailability::available:qnd::ControlAvailability::someTones;
        info.reason=info.targets.size()==total?"Verified DLS envelope parameter":"Only verified regions using this envelope stage are edited";
        info.mappingEvidence="docs/envelope-controls/evidence.md#gm98";
        info.behaviourEvidence="QnD.PatchControls/gm98";
      } else if(total && unused==total) {
        info.availability=qnd::ControlAvailability::notUsed;
        info.reason="Full native sustain leaves no decay excursion";
        info.mappingEvidence="docs/envelope-controls/gm98-defaults-2026-10-18.md#control-profiles";
      } else info.reason="No evidenced editable parameter; original-loader defaults do not enable controls";
    }
    return profile;
  }
  void setPatchShape(const qnd::PatchShape& value) noexcept override {
    if(qndShape_==value)return;
    qndShape_=value;
    for(auto& voice:voices_) {
      if(!voice.active||!voice.qndReleaseVerified)continue;
      const auto duration=static_cast<float>(qnd::shapeTime(voice.qndReleaseBase,value[qnd::PatchControl::tvaRelease]));
      if(duration==voice.releaseSeconds)continue;
      voice.releaseSeconds=duration;
      if(voice.stage==EnvelopeStage::release && voice.qndReleaseStart>0) {
        voice.qndReleaseTarget=qnd::gm98::volumeLiveReleaseStep(
          voice.qndEnvelopeLevel,duration,sampleRate_);
      }
    }
  }
