// QnD-local adaptation only. Native parameter equations and notices reside in
// ScvaMapping.cpp / ScvaDrumPreparation.inc. No source records are modified.
// This predicate is shared by profile preparation and note admission.
static unsigned qndScvaDrumControls(const ScvaDrumKey& key,
    const Sc88DryAlphaPartial& p) noexcept {
  if(p.source!=Sc88DryAlphaSource::sccoreReference || !(key.receive&0x10))return 0;
  const auto& r=p.sccoreParameters;
  unsigned mask=1; // Attack can delay any subsequent nonzero native stage.
  if(r[0x5c]!=r[0x5b] || r[0x5d]!=r[0x5c])mask|=1u<<1;
  if(key.receive&1)mask|=1u<<2;
  const unsigned type=r[0x31];
  if(type<=6 && type!=3 && type!=5) {
    mask|=(1u<<6)|(1u<<7);
    if(r[0x38] || r[0x39]) {
      const bool main=r[0x3a]!=64 || r[0x3b]!=64 || r[0x3c]!=64 || r[0x3d]!=64;
      if(main)mask|=1u<<3;
      if(r[0x3c]!=r[0x3b] || r[0x3d]!=r[0x3c])mask|=1u<<4;
      // Only row zero of the separate native TVF release-key table is
      // evidenced as identical to the exported main-rate table.
      if((key.receive&1) && r[0x47]==0 && (main || r[0x3e]!=64))mask|=1u<<5;
    }
  }
  return mask;
}
qnd::PatchControlProfile Sc88DryAlphaEngine::qndDrumControlProfile(int msb,int lsb,int program) const {
  qnd::PatchControlProfile profile;
  if(!qndDrumKit_ || !referenceTables_ || !referenceTables_->qndScva.tva ||
     msb!=1 || lsb!=qndDrumKit_->map || program!=qndDrumKit_->program)return profile;
  unsigned all=0;std::array<unsigned,8> eligible{},unused{};
  for(int key=0;key<128;++key) {
    const auto& k=qndDrumKit_->keys[key];
    if(!(k.receive&0x10) || !k.level || k.tone>=qndDrumTones_.size())continue;
    const auto& tone=qndDrumTones_[k.tone];
    for(unsigned partial=0;partial<tone.partialCount;++partial) {
      const auto& p=tone.partials[partial];const auto& r=p.sccoreParameters;
      const auto& binding=p.notes[k.pitch];
      const int lo=std::max(1,int(std::min(r[0x4f],r[0x51])));
      const int hi=std::min(127,int(std::max(r[0x4f],r[0x51])));
      if(p.source!=Sc88DryAlphaSource::sccoreReference || !binding.valid() || binding.waveIndex>=qndWaveCount() || lo>hi)continue;
      ++all;
      const auto* witness=qnd::scvaControlWitness(qnd::scvaKitControlKey(qndDrumKit_->record,partial,unsigned(key)));
      const auto mask=qndScvaDrumControls(k,p)&qnd::scvaControlMask(qnd::scvaKitControlKey(qndDrumKit_->record,partial,unsigned(key)),r);
      for(unsigned c=0;c<8;++c)if(qnd::scvaControlUnused(r,c,!(k.receive&1)))++unused[c];
      for(size_t c=0;c<8;++c)if(mask&(1u<<c)) {
        ++eligible[c];qnd::ControlTarget t;t.partial=partial;t.keyLow=t.keyHigh=key;
        t.velocityLow=lo;t.velocityHigh=hi;
        t.origin="SCCore 1.1.6 factory kit record "+std::to_string(qndDrumKit_->record)+
          "; tone record "+std::to_string(k.sourceTone)+"; partial "+std::to_string(partial)+
          "; trigger key "+std::to_string(key)+"; TVA rate key "+std::to_string(k.pitch)+
          "; static TVA/TVF key 60; receive flags "+std::to_string(k.receive)+
          "; independent response key "+std::to_string(witness->note)+" velocity "+std::to_string(witness->velocity)+
          " probe "+std::to_string(int(witness->probes[c]));
        if(c<6) {
          const int stage=int(c%3),begin=stage==0?0:stage==1?2:4,end=stage==2?5:begin+2;
          for(int i=begin;i<end;++i)t.originalValues.push_back(r[(c<3?0x5e:0x3f)+i]);
          t.units=c<3?"Native TVA time codes with shape bit 7 retained; Amount scales mapped seconds, 1/16..16x, 120 s cap; short-release floor 4 ms":
            "Native TVF time codes; Amount scales mapped seconds, 1/16..16x, 120 s cap; alpha filter trajectory, release-key row zero only";
        } else {
          t.originalValues={double(r[c==6?0x2f:0x30])};
          t.units=c==6?"Cutoff code 0..127; Amount offsets up to 50 codes; native resonance ceiling applies":
            "Resonance code 4..127; Amount offsets up to 50 codes; native cutoff ceiling follows resonance";
        }
        profile.controls[c].targets.push_back(std::move(t));
      }
    }
  }
  for(size_t c=0;c<8;++c) {
    auto& info=profile.controls[c];
    if(eligible[c]) {
      info.availability=eligible[c]<all?qnd::ControlAvailability::someTones:qnd::ControlAvailability::available;
      info.reason="Source mapping plus independent isolated-key/partial response witness. Only qualified targets change; native receive, bypass and depth gates remain. Response depends on velocity and phase; original-engine parity is unestablished.";
      info.mappingEvidence="docs/envelope-controls/scva-control-audit-v0.4.26.md";
      info.behaviourEvidence="QnD.ScvaControlFunctions";
    } else {
      info.availability=all && unused[c]==all?qnd::ControlAvailability::notUsed:qnd::ControlAvailability::notVerified;
      info.reason=info.availability==qnd::ControlAvailability::notUsed?
        "Source topology proves this edit inactive: ignored Note Off, explicit bypass, zero depth, neutral trajectory or flat Decay.":
        "No source-mapped independent response witness for these key/partial targets. Nonzero TVF Release-key rows and unknown filters stay unverified; bounded nonresponse is not universal inactivity.";
    }
  }
  return profile;
}
