"""QnD native control adaptation. Called only on the local generated source map."""
def prepare(files, replace):
    replace('envelope.h', '#include <array>', '#include <array>\n#include <algorithm>\n#include <cmath>')
    replace('envelope.h', '  int _phaseDuration;', '  int64_t _phaseDuration;')
    replace('envelope.h', '  int _phaseLevel[6];', '''  qnd::PatchShape _qndShape = qndemu::current->shape;
  bool _qndRetime = false;
  double _qndStep = 0, _qndTargetStep = 0, _qndFinePosition = 0;
  int qndPhaseStep() {
    const double step=(8.0*65536)/std::max<int64_t>(1,_phaseDuration);
    if(step>=1) return int(step); // Keep every established integer step exact.
    _qndFinePosition+=step;
    const int whole=int(_qndFinePosition);_qndFinePosition-=whole;return whole;
  }
  int qndMacro(unsigned c) const { return 64 + int(std::lround(_qndShape.values[c] * 50)); }
  void qndSyncRelease(int original) {
    const auto next=qndemu::current->shape.values[2];
    if(next==_qndShape.values[2]) return;
    _qndShape.values[2]=next;
    if(_finished || _phase!=Phase::Release || _phasePosition>=0xffff) return;
    auto duration=static_cast<int64_t>(_LUT.envelopeTime[std::clamp(original+(qndMacro(2)-64)*2,0,127)]);
    duration=(duration*_timeKeyFlwT5)>>8;
    duration=(duration*_timeVelSensT3T5)>>8;
    if(!_qndRetime) _qndStep=(8.0*65536)/std::max<int64_t>(8,_phaseDuration);
    // Preserve native position, remainder, endpoints and control-block smoothing.
    _qndTargetStep=std::clamp((8.0*65536)/std::max<int64_t>(8,duration),1.0,double(0xffff-_phasePosition));
    _qndRetime=true;
  }
  int qndReleaseStep(int nativeStep) {
    if(!_qndRetime || _phase!=Phase::Release) return nativeStep;
    _qndStep+=(_qndTargetStep-_qndStep)*.5;
    return std::max(1,int(_qndStep));
  }
  int _phaseLevel[6];''')
    for stem, original in [('tva','_phaseDurationInit[5]'),('tvf','_phaseTime[5]')]:
        for param,c in [('TVFAEnvAttack',0),('TVFAEnvDecay',1),('TVFAEnvRelease',2)]:
            replace(stem+'.cc', '_settings->get_param(PatchParam::'+param+', _partId)', (f'(_instPartial.TVFEnvDepth ? qndMacro({c}) : 64)' if stem=='tvf' else f'qndMacro({c})'))
        replace(stem+'.cc', f'void {stem.upper()}::_iterate_phase(void)\n{{', f'void {stem.upper()}::_iterate_phase(void)\n{{\n  {'if(_instPartial.TVFEnvDepth) ' if stem=='tvf' else ''}qndSyncRelease({original});')
        replace(stem+'.cc', '_phaseStepSize = (8 << 16) / _phaseDuration;', '_phaseStepSize = qndReleaseStep(qndPhaseStep());')
        replace(stem+'.cc', 'std::clamp(_phaseDuration, 0, 127)', 'std::clamp<int64_t>(_phaseDuration, 0, 127)')
        # Edited very-short releases must still use the progress path.
        replace(stem+'.cc', '_phaseDuration <= 8)', '_phaseDuration <= 8 && !_qndRetime)')
        replace(stem+'.cc', f'void {stem.upper()}::_init_new_phase(enum Phase newPhase)\n{{', f'void {stem.upper()}::_init_new_phase(enum Phase newPhase)\n{{\n  _qndRetime=false; _qndFinePosition=0;\n  _qndShape.values[2]=qndemu::current->shape.values[2];')
    replace('pitch.cc', 'std::clamp(_phaseDuration, 0, 127)', 'std::clamp<int64_t>(_phaseDuration, 0, 127)')
    replace('tva.cc', 'if (_phaseDuration == 0)', 'if (_phaseDuration == 0 && !_qndRetime)')
    # Cutoff and resonance remain latched for the lifetime of a note too.
    for param,c in [('TVFCutoffFreq',6),('TVFResonance',7)]:
        replace('tvf.cc', '_settings->get_param(PatchParam::'+param+', _partId)', f'qndMacro({c})')
    replace('tvf.cc', 'void TVF::note_off()\n{', 'void TVF::note_off()\n{\n  if (!_svf) return;')
    # Query native key/sample selection before allocating voices, without running LFOs.
    replace('pitch.h', 'Settings *settings, int8_t partId);', 'Settings *settings, int8_t partId, bool qndProbe=false);')
    replace('pitch.cc', 'WaveGenerator *LFO2, Settings *settings, int8_t partId)', 'WaveGenerator *LFO2, Settings *settings, int8_t partId, bool qndProbe)')
    replace('pitch.cc', '  _init_envelope(velocity);', '  if(qndProbe) return;\n  _init_envelope(velocity);')
    replace('synth.h', '  void panic(void);', '  int qnd_sample_for_key(int instrument,int partial,int key,int part=0);\n  void panic(void);')
    replace('synth.cc', 'namespace EmuSC {', '''namespace EmuSC {
int Synth::qnd_sample_for_key(int instrument,int partial,int key,int part) {
  Pitch probe(_ctrlRom, uint16_t(instrument), partial, uint8_t(key), 100, nullptr, nullptr, _settings, int8_t(part), true);
  return probe.get_sample_id();
}
''')
