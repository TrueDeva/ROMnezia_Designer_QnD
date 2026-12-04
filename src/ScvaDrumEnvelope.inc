// Build-local opt-in for SCVA factory kits. The legacy melodic alpha path
// keeps its existing law. Native gain-domain interpolation and bit-7 shape
// mapping: TabulaSonora-spec ac212, scvx_engine.py/_seg_curve (180083a70).
// Copyright (c) 2026 Kevin López Brante, BSD-3-Clause; retained notice in
// docs/licenses/TabulaSonora-spec-BSD-3-Clause.txt. Audio parity is bounded.
float Sc88DryTva::qndProcessScva(float input) noexcept {
  if(phase_==Phase::idle)return 0.f;
  if(phase_==Phase::sustain)return input*envelope_*parameters_.levelGain;
  const int stage=phase_==Phase::release?4:int(phase_)-1;
  double position=qndPhaseSeconds_>0?std::min(1.,double(phaseFrame_)/(qndPhaseSeconds_*sampleRate_)):1.;
  if(phase_==Phase::release && qndPosition_>=0) {
    qndStep_+=(qndTargetStep_-qndStep_)*(1.-std::exp(-1./(sampleRate_*.002)));
    position=qndPosition_;qndPosition_=std::min(1.,qndPosition_+qndStep_);
  }
  if(parameters_.stageExponential[size_t(stage)]) {
    const int phase=int(position*65535.),index=phase>>8;
    const double fraction=double(phase&255)/256.;
    const auto* shape=parameters_.qndScvaShape;
    const double a=shape[std::clamp(255-index,0,255)],b=shape[std::clamp(254-index,0,255)];
    envelope_=phaseTarget_+(phaseStart_-phaseTarget_)*float((a+(b-a)*fraction)/65535.);
  } else envelope_=std::lerp(phaseStart_,phaseTarget_,float(position));
  const float output=input*envelope_*parameters_.levelGain;
  ++phaseFrame_;
  const bool done=qndPosition_>=0?qndPosition_>=1.:phaseFrame_>=phaseFrames_;
  if(done) {envelope_=phaseTarget_;advanceToNextPhase();}
  return output;
}
