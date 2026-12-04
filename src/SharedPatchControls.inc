bool Sc88DryAlphaEngine::qndFilterKnown(const Sc88DryAlphaPartial& p) noexcept {
  if(p.source==Sc88DryAlphaSource::vsc32)return p.qndVscFilter && p.vsc32Parameters[39]<=1;
  if(p.source==Sc88DryAlphaSource::sccoreReference) {
    const auto type=p.sccoreParameters[0x31];return type<=6 && type!=3 && type!=5;
  }
  return p.forensics.rawTvfType==0 || p.forensics.rawTvfType==8;
}
bool Sc88DryAlphaEngine::qndFilterEnvelope(const Sc88DryAlphaPartial& p) noexcept {
  if(!qndFilterKnown(p))return false;
  if(p.source==Sc88DryAlphaSource::vsc32)return p.vsc32Parameters[61]!=64;
  if(p.source==Sc88DryAlphaSource::sccoreReference)return p.sccoreParameters[0x38]!=0||p.sccoreParameters[0x39]!=0;
  return p.forensics.rawTvfEnvelopeDepth!=0;
}
bool Sc88DryAlphaEngine::qndTvaReleaseKnown(const Sc88DryAlphaPartial& p) const noexcept {
  return p.source!=Sc88DryAlphaSource::sccoreReference ||
    (referenceTables_ && referenceTables_->rateCurve[p.sccoreParameters[0x62]&127]>=4);
}
#include "ScvaMelodicControls.inc"
qnd::PatchControlProfile Sc88DryAlphaEngine::patchControlProfile(int msb,int lsb,int program) const {
  qnd::PatchControlProfile profile;
  if(qndDrumKit_)return qndDrumControlProfile(msb,lsb,program);
  const auto found=std::find_if(patches_.begin(),patches_.end(),[&](const auto& p){
    return int(p.toneMap)==lsb && p.bankMsb==msb && p.program==program;
  });
  if(found==patches_.end())return profile; // Never claim fallback-coordinate evidence.
  if(std::any_of(found->partials.begin(),found->partials.begin()+found->partialCount,
      [](const auto& p){return p.source==Sc88DryAlphaSource::sccoreReference;}))
    return qndScvaMelodicControlProfile(*found);
  unsigned allBindings=0;std::array<unsigned,qnd::patchControlCount> eligible{};bool unknownFilter=false,unknownRelease=false;
  for(unsigned index=0;index<found->partialCount;++index) {
    const auto& p=found->partials[index];
    const bool filter=qndFilterKnown(p);
    const bool bypass=p.source==Sc88DryAlphaSource::sccoreReference && p.sccoreParameters[0x31]==3;
    const bool envelope=qndFilterEnvelope(p),release=qndTvaReleaseKnown(p);
    const bool scva=p.source==Sc88DryAlphaSource::sccoreReference;
    const int vlo=scva?std::max(1,int(std::min(p.sccoreParameters[0x4f],p.sccoreParameters[0x51]))):1;
    const int vhi=scva?std::min(127,int(std::max(p.sccoreParameters[0x4f],p.sccoreParameters[0x51]))):127;
    if(vlo>vhi)continue;
    for(int low=0;low<128;) {
      if(!p.notes[low].valid()||p.notes[low].waveIndex>=qndWaveCount()){++low;continue;}
      int high=low;while(high<127&&p.notes[high+1].valid()&&p.notes[high+1].waveIndex==p.notes[low].waveIndex&&p.notes[high+1].zoneLevel==p.notes[low].zoneLevel)++high;
      allBindings+=high-low+1;
      if(!filter&&!bypass)unknownFilter=true;
      if(!release)unknownRelease=true;
      for(size_t c=0;c<qnd::patchControlCount;++c) {
        if((c==2&&!release)||(c>=3&&c<6&&!envelope)||(c>=6&&!filter))continue;
        eligible[c]+=high-low+1;
        qnd::ControlTarget target;target.partial=index;target.keyLow=low;target.keyHigh=high;target.velocityLow=vlo;target.velocityHigh=vhi;
        target.units=c<6?"Source time codes; Amount scales mapped stage time (1/16..16x, cap 120 s)":"Native filter code; Amount offsets by up to 50 within supported code bounds";
        const bool volume=c<3;const auto stage=volume?c:c-3;
        if(c<6) {
          const int begin=stage==0?0:stage==1?2:4,end=stage==2?5:begin+2;
          for(int i=begin;i<end;++i) {
            if(p.source==Sc88DryAlphaSource::vsc32)target.originalValues.push_back(p.vsc32Parameters[(volume?78:50)+i]);
            else if(p.source==Sc88DryAlphaSource::sccoreReference)target.originalValues.push_back(p.sccoreParameters[(volume?0x5e:0x3f)+i]);
            else target.originalValues.push_back(volume?p.forensics.rawTvaEnvelopeTimes[i]:p.forensics.rawTvfEnvelopeTimes[i]);
          }
        } else if(p.source==Sc88DryAlphaSource::vsc32)target.originalValues={double(p.vsc32Parameters[c==6?37:38])};
        else if(p.source==Sc88DryAlphaSource::sccoreReference)target.originalValues={double(p.sccoreParameters[c==6?0x2f:0x30])};
        else target.originalValues={double(c==6?p.forensics.rawTvfBaseCutoff:p.forensics.rawTvfResonance)};
        target.origin=p.source==Sc88DryAlphaSource::vsc32?"Exact VSC partial record":
          p.source==Sc88DryAlphaSource::sccoreReference?"Exact SCCore partial record":"Exact SC-88 partial record";
        profile.controls[c].targets.push_back(std::move(target));
      }
      low=high+1;
    }
  }
  for(size_t c=0;c<qnd::patchControlCount;++c) {
    auto& info=profile.controls[c];
    if(info.targets.empty()) {
      info.availability=c>=3&&!unknownFilter&&allBindings>0?qnd::ControlAvailability::notUsed:qnd::ControlAvailability::notVerified;
      info.reason=info.availability==qnd::ControlAvailability::notUsed?"Source bypasses TVF or has zero envelope depth":c==2&&unknownRelease?"Native release selects an unverified renderer minimum":"No verified mapping for playable targets";
    } else {
      info.availability=eligible[c]<allBindings?qnd::ControlAvailability::someTones:qnd::ControlAvailability::available;
      info.reason=eligible[c]<allBindings?"Only verified filtered tones are adjusted":"Verified source parameter; dry runtime remains alpha";
      info.mappingEvidence="docs/envelope-controls/evidence.md#shared-sample-engines";
      info.behaviourEvidence="QnD.PatchControls/shared";
    }
  }
  return profile;
}
void Sc88DryAlphaEngine::setPatchShape(const qnd::PatchShape& shape) noexcept {
  if(shape==qndShape_)return;
  qndShape_=shape;
  for(auto& v:voices_)if(v.active) {
    if(v.qndVolumeRelease) {
      const auto seconds=qnd::shapeTime(v.qndTvaRelease,shape[qnd::PatchControl::tvaRelease]);
      v.tva.qndSetRelease(qndDrumKit_?std::max(.004,seconds):seconds);
    }
    if(v.qndFilterEnv && (v.qndScvaControls&(1u<<5)) && (!qndDrumKit_ || (v.qndDrumControls&(1u<<5))))v.tvf.qndSetRelease(qnd::shapeTime(v.qndTvfRelease,shape[qnd::PatchControl::tvfRelease]));
  }
}
