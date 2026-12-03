qnd::PatchControlProfile Sc88DryAlphaEngine::qndScvaMelodicControlProfile(const Sc88DryAlphaPatch& patch) const {
  qnd::PatchControlProfile profile;
  profile.runtimeFidelity="Exact SCCore source mappings with independently witnessed Designer edits. Melodic TVA timing/curves and TVF topology/cadence retain their alpha implementation; original-engine audio parity remains unestablished.";
  unsigned all=0;
  std::array<unsigned,8> supported{},unused{};
  for(unsigned partial=0;partial<patch.partialCount;++partial) {
    const auto& p=patch.partials[partial];
    if(p.source!=Sc88DryAlphaSource::sccoreReference) {
      for(const auto& note:p.notes)if(note.valid() && note.waveIndex<qndWaveCount())++all;
      continue; // A foreign/fallback partial has no SCVA mapping evidence.
    }
    const auto& r=p.sccoreParameters;
    const int vlo=std::max(1,int(std::min(r[0x4f],r[0x51])));
    const int vhi=std::min(127,int(std::max(r[0x4f],r[0x51])));
    if(vlo>vhi)continue;
    for(unsigned key=0;key<128;) {
      const auto low=key;
      const auto& binding=p.notes[key++];
      if(!binding.valid() || binding.waveIndex>=qndWaveCount())continue;
      const auto* witness=qnd::scvaControlWitness(qnd::scvaMelodicControlKey(
          unsigned(patch.toneMap),patch.bankMsb,patch.program,partial,low));
      const auto mask=qnd::scvaControlMask(qnd::scvaMelodicControlKey(
          unsigned(patch.toneMap),patch.bankMsb,patch.program,partial,low),r);
      while(key<128 && p.notes[key].valid() && p.notes[key].waveIndex==binding.waveIndex &&
          p.notes[key].zoneLevel==binding.zoneLevel && (!witness || key<=witness->keyHigh) &&
          qnd::scvaControlMask(qnd::scvaMelodicControlKey(
          unsigned(patch.toneMap),patch.bankMsb,patch.program,partial,key),r)==mask)++key;
      const auto count=key-low;all+=count;
      for(unsigned c=0;c<8;++c) {
        if(qnd::scvaControlUnused(p.sccoreParameters,c))unused[c]+=count;
        const bool mapped=c<2?true:c==2?qndTvaReleaseKnown(p):
            c<6?qndFilterEnvelope(p)&&(c!=5 || r[0x47]==0):qndFilterKnown(p);
        if(!mapped || !(mask&(1U<<c)) || !witness)continue;
        supported[c]+=count;
        qnd::ControlTarget target;
        target.partial=partial;target.keyLow=int(low);target.keyHigh=int(key-1);
        target.velocityLow=vlo;target.velocityHigh=vhi;
        target.origin="Exact SCCore partial; independent response key "+std::to_string(witness->note)+
            " velocity "+std::to_string(witness->velocity)+" probe "+std::to_string(int(witness->probes[c]));
        if(c<6) {
          const auto stage=c%3,begin=stage==0?0U:stage==1?2U:4U,end=stage==2?5U:begin+2;
          for(unsigned i=begin;i<end;++i)target.originalValues.push_back(r[(c<3?0x5e:0x3f)+i]);
          target.units="Raw native time selectors; Designer Amount scales existing mapped time, 1/16..16x, cap 120 s; alpha runtime";
        } else {
          target.originalValues={double(r[c==6?0x2f:0x30])};
          target.units="Native filter code; Amount offsets up to 50 codes; resonance-dependent cutoff ceiling and native clamps remain coupled";
        }
        profile.controls[c].targets.push_back(std::move(target));
      }
    }
  }
  for(unsigned c=0;c<8;++c) {
    auto& info=profile.controls[c];
    if(supported[c]) {
      info.availability=supported[c]==all?qnd::ControlAvailability::available:qnd::ControlAvailability::someTones;
      info.mappingEvidence="docs/envelope-controls/scva-control-audit-v0.4.26.md";
      info.behaviourEvidence="QnD.ScvaControlFunctions";
      info.reason="Source mapping plus independent isolated-region response witness. Only qualified targets change; response depends on note, velocity and phase. Original-engine parity remains unestablished.";
    } else {
      info.availability=all && unused[c]==all?qnd::ControlAvailability::notUsed:qnd::ControlAvailability::notVerified;
      info.reason=info.availability==qnd::ControlAvailability::notUsed?
          "Source topology proves this edit inactive: explicit bypass, zero depth, neutral trajectory or flat Decay.":
          "No qualified source-mapped response witness for this prepared region. Nonzero TVF Release-key rows and unknown filter types remain unverified; bounded nonresponse does not prove universal inactivity.";
    }
  }
  return profile;
}
