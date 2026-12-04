"""Extend only the already-generated QnD sample engine and envelope sources."""
from pathlib import Path
def prepare(out):
    def edit(relative,operation):
        path=out/relative;text=path.read_text(encoding='utf-8');new=operation(text)
        if text!=new:path.write_text(new,encoding='utf-8')
    def replace(text,old,new,count=1):
        assert text.count(old)==count,('Shared control source drift',old[:100],text.count(old))
        return text.replace(old,new)
    header='include/gehenna/adel/backends/sc88_realtime.h'
    def engine_header(t):
        t=replace(t,'#pragma once','#pragma once\n#include "PatchControls.h"')
        t=replace(t,'class Sc88DryAlphaEngine final : public EngineInstance {','class Sc88DryAlphaEngine final : public EngineInstance, public qnd::PatchControlEngine {')
        t=replace(t,'  void reset() noexcept override;','''  void reset() noexcept override;
  qnd::PatchControlProfile patchControlProfile(int,int,int) const override;
  void setPatchShape(const qnd::PatchShape&) noexcept override;''')
        t=replace(t,'  struct Voice {','''  static bool qndFilterKnown(const Sc88DryAlphaPartial&) noexcept;
  static bool qndFilterEnvelope(const Sc88DryAlphaPartial&) noexcept;
  bool qndTvaReleaseKnown(const Sc88DryAlphaPartial&) const noexcept;
  qnd::PatchShape qndShape_{};
  struct Voice {
    double qndTvaRelease=0,qndTvfRelease=0;
    bool qndFilter=false,qndFilterEnv=false,qndVolumeRelease=false;''')
        return t
    edit(header,engine_header)
    def envelope_header(t):
        t=replace(t,'  void noteOff() noexcept;','  void noteOff() noexcept;\n  void qndSetRelease(double seconds) noexcept;',2)
        t=replace(t,'  std::uint64_t phaseFrame_{};','''  double qndPosition_=-1,qndStep_=0,qndTargetStep_=0;
  std::uint64_t phaseFrame_{};''',2)
        return t
    edit('include/gehenna/adel/backends/sc88_dry_articulation.h',envelope_header)
    def envelopes(t):
        t=replace(t,'  phase_ = phase;','  qndPosition_=-1;\n  phase_ = phase;',2)
        # Unedited voices retain the original integer sample progression.
        for name,scale in [('Sc88DryTva',4),('Sc88DryTvf',1)]:
            anchor=f'void {name}::noteOff() noexcept {{'
            method=f'''void {name}::qndSetRelease(double seconds) noexcept {{
  if(seconds==parameters_.stageSeconds[4])return;
  parameters_.stageSeconds[4]=seconds;
  if(phase_!=Phase::release||phaseFrames_==0)return;
  const double p=qndPosition_>=0?qndPosition_:std::min(1.0,double(phaseFrame_)/double(phaseFrames_));
  if(p>=1)return;
  const double remaining=std::max(sampleRate_*.005,(1-p)*seconds*{scale}.0*sampleRate_);
  if(qndPosition_<0)qndStep_=1.0/double(phaseFrames_);
  qndPosition_=p;qndTargetStep_=(1-p)/remaining;
}}

'''
            t=replace(t,anchor,method+anchor)
        t=replace(t,'    const auto position = std::min(','    auto position = std::min(',2)
        anchor='1.0, static_cast<double>(phaseFrame_) / static_cast<double>(phaseFrames_));'
        t=replace(t,anchor,anchor+'''
    if(phase_==Phase::release && qndPosition_>=0) {
      qndStep_+=(qndTargetStep_-qndStep_)*(1.0-std::exp(-1.0/(sampleRate_*.002)));
      qndPosition_=std::min(1.0,qndPosition_+qndStep_);position=qndPosition_;
    }''',2)
        t=replace(t,'if (phaseFrame_ >= phaseFrames_) advanceToNextPhase();','if (position >= 1.0) advanceToNextPhase();',2)
        t=replace(t,'coefficientCountdown_ == 0U || phaseFrame_ >= phaseFrames_','coefficientCountdown_ == 0U || position >= 1.0')
        return t
    edit('sc88_dry_articulation.cpp',envelopes)
    def engine(t):
        t=replace(t,'    const auto tva = partial.source','    auto tva = partial.source')
        t=replace(t,'    const auto tvf = partial.source','    auto tvf = partial.source')
        anchor='    if (!voice.tva.configure(sampleRate_, tva) ||'
        t=replace(t,anchor,'''    if(qndFilterKnown(partial) && (qndShape_.values[6]!=0 || qndShape_.values[7]!=0)) {
      const auto offset=[](int code,float amount,int low,int high){return std::clamp(code+int(std::lround(amount*50)),low,high);};
      if(partial.source==Sc88DryAlphaSource::vsc32) {
        auto raw=partial.vsc32Parameters;auto recipe=*partial.qndVscFilter;
        raw[37]=uint8_t(offset(raw[37]&127,qndShape_.values[6],0,127));
        raw[38]=uint8_t(offset(raw[38],qndShape_.values[7],0,127));
        recipe.baseHz=recipe.cutoffCurve[raw[37]];
        tvf=qnd::vscFilterParameters(recipe,raw,sampleRate_,data1,data2);
      } else if(partial.source==Sc88DryAlphaSource::sccoreReference) {
        auto raw=partial.sccoreParameters;
        raw[0x2f]=uint8_t(offset(raw[0x2f],qndShape_.values[6],0,127));
        raw[0x30]=uint8_t(offset(raw[0x30],qndShape_.values[7],4,127));
        tvf=qnd::scvaAcceptedFilterParameters(referenceTables_->qndScva,raw,sampleRate_,data1,data2);
      } else {
        auto raw=partial.forensics;
        raw.rawTvfBaseCutoff=uint8_t(offset(raw.rawTvfBaseCutoff,qndShape_.values[6],0,127));
        raw.rawTvfResonance=uint8_t(offset(raw.rawTvfResonance,qndShape_.values[7],8,127));
        tvf=provisionalSc88TvfParameters(raw,sampleRate_,data1);
      }
    }
    voice.qndTvaRelease=tva.stageSeconds[4];voice.qndTvfRelease=tvf.stageSeconds[4];
    voice.qndFilter=qndFilterKnown(partial);
    voice.qndFilterEnv=qndFilterEnvelope(partial);voice.qndVolumeRelease=qndTvaReleaseKnown(partial);
    for(size_t stage=0;stage<5;++stage) {
      const auto index=stage<2?0:stage<4?1:2;
      if(stage!=4 || voice.qndVolumeRelease)tva.stageSeconds[stage]=qnd::shapeTime(tva.stageSeconds[stage],qndShape_.values[index]);
      if(voice.qndFilterEnv)tvf.stageSeconds[stage]=qnd::shapeTime(tvf.stageSeconds[stage],qndShape_.values[index+3]);
    }
#if defined(QND_ENABLE_SCVA_TVF_ATTRIBUTION_BYPASS)
    // Qualification-only ablation: retain source-derived TVF parameters but
    // bypass QnD's approximate filter runtime for SCCore-backed SCVA voices.
    if(partial.source==Sc88DryAlphaSource::sccoreReference)
      tvf.mode=Sc88DryTvfParameters::Mode::bypass;
#endif
''' + anchor)
        t=replace(t,'} // namespace gehenna::adel::backends','#include "SharedPatchControls.inc"\n\n} // namespace gehenna::adel::backends')
        return t
    edit('sc88_realtime.cpp',engine)
