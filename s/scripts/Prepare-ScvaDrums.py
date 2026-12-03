"""Factory drum extension of the QnD-only shared SCVA sampler adaptation."""
def prepare(out):
    def edit(path,operation):
        p=out/path;old=p.read_text(encoding='utf-8');new=operation(old)
        if new!=old:p.write_text(new,encoding='utf-8')
    def replace(t,a,b,n=1):
        assert t.count(a)==n,('SCVA drum source drift',a[:90],t.count(a))
        return t.replace(a,b)
    def header(t):
        t=replace(t,'class Sc88DryAlphaEngine final', 'struct ScvaDrumKit;\nclass Sc88DryAlphaEngine final')
        t=replace(t,'  ~Sc88DryAlphaEngine() override;', '''  ~Sc88DryAlphaEngine() override;
  void setScvaDrumKit(const ScvaDrumKit* kit, std::span<const Sc88DryAlphaPatch> tones) noexcept;''')
        t=replace(t,'  struct Voice {','''  const ScvaDrumKit* qndDrumKit_{};
  std::span<const Sc88DryAlphaPatch> qndDrumTones_;
  qnd::PatchControlProfile qndDrumControlProfile(int,int,int) const;
  struct Voice {
    unsigned qndDrumControls{};
    float qndDrumGain=1;
    std::uint8_t qndPitchNote{},qndGroup{};''')
        return t
    edit('include/gehenna/adel/backends/sc88_realtime.h',header)
    def decoder(t):
        t=replace(t,'#include <algorithm>','#include "ScvaDrums.h"\n#include <algorithm>')
        # The builder deliberately shares the established SCVA PCM decoder,
        # rather than the new receipt's misnamed start/loop/end scalar fields.
        t=replace(t,'Sc88DryTvaParameters sccoreReferenceTvaParameters(', '#include "ScvaDrumPreparation.inc"\n\nSc88DryTvaParameters sccoreReferenceTvaParameters(')
        return t
    edit('sccore_reference.cpp',decoder)
    def runtime(t):
        t=replace(t,'#include "gehenna/adel/backends/sc88_realtime.h"','#include "gehenna/adel/backends/sc88_realtime.h"\n#include "ScvaDrums.h"')
        t=replace(t,'Sc88DryAlphaEngine::~Sc88DryAlphaEngine() = default;', '#include "ScvaDrumControls.inc"\n\nSc88DryAlphaEngine::~Sc88DryAlphaEngine() = default;')
        t=replace(t,'Sc88DryAlphaEngine::~Sc88DryAlphaEngine() = default;', '''Sc88DryAlphaEngine::~Sc88DryAlphaEngine() = default;
void Sc88DryAlphaEngine::setScvaDrumKit(const ScvaDrumKit* kit,
    std::span<const Sc88DryAlphaPatch> tones) noexcept {
  qndDrumKit_=kit;qndDrumTones_=tones;
}''')
        t=replace(t,'part, state_.global(0), voice.note, voice.partialPitchKeyFollowQ14);',
                    'part, state_.global(0), voice.qndPitchNote, voice.partialPitchKeyFollowQ14);')
        t=replace(t,'  if (noteOff) {\n    releaseNote(channel, data1);','''  if (noteOff) {
    if(qndDrumKit_ && (data1>=128 || (qndDrumKit_->keys[data1].receive&1)==0))return;
    releaseNote(channel, data1);''')
        start=t.index('  if (part.drumPart() ||')
        end=t.index('\n  const auto noteId = nextNoteId_++;',start)
        t=t[:start]+'''  const ScvaDrumKey* drum=nullptr;
  const Sc88DryAlphaPatch* patch=nullptr;
  if(data1>=128)return;
  if(qndDrumKit_) {
    if(channel!=9)return;
    drum=&qndDrumKit_->keys[data1];
    if((drum->receive&0x10)==0 || drum->tone>=qndDrumTones_.size())return;
    patch=&qndDrumTones_[drum->tone];
    // A rejected key must not choke a sounding voice. No group crosses an
    // instance/layer boundary. Native assign-group choke is immediate.
    if(drum->group)for(auto& voice:voices_)
      if(voice.active && voice.channel==channel && voice.qndGroup==drum->group)voice={};
  } else {
    if(part.drumPart() || (part.tone.resolvedMap!=GsToneMap::sc88 &&
       part.tone.resolvedMap!=GsToneMap::sc88Pro && part.tone.resolvedMap!=GsToneMap::sc8820))return;
    patch=findPatch(part.tone.resolvedMap,part.tone.bankMsb,part.tone.program);
    if(!patch)return;
  }
  const auto pitchNote=drum ? drum->pitch : data1;
  const auto toneNote=drum ? std::uint8_t{60} : data1;
''' +t[end:]
        t=replace(t,'const auto& binding = partial.notes[data1];','const auto& binding = partial.notes[pitchNote];')
        # Native kit timing is separate from the unchanged melodic alpha path.
        t=replace(t,'? sccoreReferenceTvaParameters(\n              partial, binding, *referenceTables_, data1, data2)',
                    '? (drum ? scvaDrumTvaParameters(partial,binding,*referenceTables_,pitchNote,data2)\n                  : sccoreReferenceTvaParameters(partial,binding,*referenceTables_,data1,data2))')
        t=t.replace('partial.sccoreParameters, sampleRate_, data1, data2)', 'partial.sccoreParameters, sampleRate_, toneNote, data2)')
        t=replace(t,'referenceTables_->qndScva,raw,sampleRate_,data1,data2)', 'referenceTables_->qndScva,raw,sampleRate_,toneNote,data2)')
        t=replace(t,'    if(qndFilterKnown(partial) &&', '''    voice.qndDrumControls=drum?qndScvaDrumControls(*drum,partial):0;
    if(qndFilterKnown(partial) &&''')
        t=replace(t,'voice.qndFilterEnv=qndFilterEnvelope(partial);voice.qndVolumeRelease=qndTvaReleaseKnown(partial);', '''voice.qndFilterEnv=qndFilterEnvelope(partial);
    voice.qndVolumeRelease=drum?bool(voice.qndDrumControls&(1u<<2)):qndTvaReleaseKnown(partial);''')
        t=replace(t,'if(voice.qndFilterEnv)tvf.stageSeconds[stage]', 'if(voice.qndFilterEnv && (!drum || (voice.qndDrumControls&(1u<<(index+3)))))tvf.stageSeconds[stage]')
        t=replace(t,'if(stage!=4 || voice.qndVolumeRelease)tva.stageSeconds[stage]', 'if((stage!=4 || voice.qndVolumeRelease) && (!drum || (voice.qndDrumControls&(1u<<index))))tva.stageSeconds[stage]')
        t=replace(t,'    if (!voice.tva.configure(sampleRate_, tva) ||', '''    if(drum && voice.qndVolumeRelease)tva.stageSeconds[4]=std::max(.004,tva.stageSeconds[4]);
    if (!voice.tva.configure(sampleRate_, tva) ||''')
        t=replace(t,'    voice.note = data1;', '    voice.note = data1;\n    voice.qndPitchNote=toneNote;')
        t=replace(t,'    voice.partialPan = partial.forensics.pan;', '''    voice.partialPan = drum ? std::int8_t(int(drum->pan)-64) : partial.forensics.pan;
    if(drum) {const auto gain=float(drum->level)/127.f;voice.qndDrumGain=gain*gain;voice.qndGroup=drum->group;}''')
        t=replace(t,'part, state_.global(0), data1, voice.partialPitchKeyFollowQ14);', 'part, state_.global(0), toneNote, voice.partialPitchKeyFollowQ14);')
        t=replace(t,'    auto sample = voice.tva.process(voice.tvf.process(voice.wave.renderNext()));', '    auto sample = voice.qndDrumGain * voice.tva.process(voice.tvf.process(voice.wave.renderNext()));')
        return t
    edit('sc88_realtime.cpp',runtime)
    def articulation_header(t):
        t=replace(t,'struct Sc88DryTvaParameters {','''struct Sc88DryTvaParameters {
  // Borrowed immutable native shape table; the prepared bank owns its lifetime.
  const int* qndScvaShape{};
  // Qualification-only: remove the legacy 4x Release stretch, keeping mapped time.
  bool qndScvaReleaseScaleOnly{};''')
        t=replace(t,'  void beginPhase(Phase phase, float target, double seconds) noexcept;','''  float qndProcessScva(float input) noexcept;
  long double qndCumulativeSeconds_{};
  double qndPhaseSeconds_{};
  void beginPhase(Phase phase, float target, double seconds) noexcept;''')
        return t
    edit('include/gehenna/adel/backends/sc88_dry_articulation.h',articulation_header)
    def articulation(t):
        t,separator,filter_source=t.partition('Sc88DryTvfParameters provisionalSc88TvfParameters(')
        assert separator, 'SCVA articulation boundary drift'
        t=replace(t,'  envelope_ = 0.0F;\n  beginPhase(Phase::attack1,','  envelope_ = 0.0F;\n  qndCumulativeSeconds_=0;\n  beginPhase(Phase::attack1,')
        t=replace(t,'(1-p)*seconds*4.0*sampleRate_', '(1-p)*seconds*((parameters_.qndScvaShape || parameters_.qndScvaReleaseScaleOnly)?1.0:4.0)*sampleRate_')
        t=replace(t,'const double p=qndPosition_>=0?qndPosition_:std::min(1.0,double(phaseFrame_)/double(phaseFrames_));',
                    'const double duration=parameters_.qndScvaShape?std::max(1.0,qndPhaseSeconds_*sampleRate_):double(phaseFrames_);\n  const double p=qndPosition_>=0?qndPosition_:std::min(1.0,double(phaseFrame_)/duration);')
        t=replace(t,'if(qndPosition_<0)qndStep_=1.0/double(phaseFrames_);', 'if(qndPosition_<0)qndStep_=1.0/duration;')
        anchor='''  if (phaseFrames_ == 0U) {'''
        t=replace(t,anchor,'''  if(parameters_.qndScvaShape) {
    qndPhaseSeconds_=seconds;
    if(phase==Phase::release)phaseFrames_=std::max<std::uint64_t>(1,static_cast<std::uint64_t>(seconds*sampleRate_));
    else {
      const auto before=static_cast<std::uint64_t>(qndCumulativeSeconds_*sampleRate_);
      qndCumulativeSeconds_+=seconds;
      phaseFrames_=static_cast<std::uint64_t>(qndCumulativeSeconds_*sampleRate_)-before;
    }
  }
''' +anchor)
        t=replace(t,'  case Phase::decay2:\n    phase_ = Phase::sustain;', '''  case Phase::decay2:
    if(parameters_.qndScvaShape && phaseTarget_==0.f) {reset();break;}
    phase_ = Phase::sustain;''')
        t=replace(t,'float Sc88DryTva::process(const float input) noexcept {', '''#include "ScvaDrumEnvelope.inc"

float Sc88DryTva::process(const float input) noexcept {
  if(parameters_.qndScvaShape)return qndProcessScva(input);''')
        return t+separator+filter_source
    edit('sc88_dry_articulation.cpp',articulation)
