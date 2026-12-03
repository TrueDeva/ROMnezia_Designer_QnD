// SPDX-License-Identifier: MIT
// Independently authored time-domain detector, controller and stereo shifter.
// Mathematical Speed/Tolerance observations inform controls; no firmware code,
// DSP binary, proprietary state or third-party runtime is included.
#include "qnd/PitchWarble.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
float bounded(float x,float a,float b,float fallback) noexcept {
    return std::isfinite(x)?std::clamp(x,a,b):fallback;
}
double finiteInput(float x) noexcept { return std::isfinite(x)?double(x):0.; }
float audio(double x) noexcept {
    constexpr double limit=std::numeric_limits<float>::max();
    return float(std::clamp(x,-limit,limit));
}
double toward(double x,double target,double step) noexcept {
    return x+std::clamp(target-x,-step,step);
}
// Numeric model qualified against retained native candidate trajectories.
// Explicit unsigned multiplication defines the observed 32-bit Q16 wrap;
// division below defines arithmetic-floor behavior portably (also for negatives).
std::int32_t integerTrack(std::int32_t input,std::int32_t state,std::uint32_t weight) noexcept {
    const std::uint32_t bits=std::uint32_t(input-state)*weight;
    const std::int64_t product=bits<=0x7fffffffu?std::int64_t(bits):std::int64_t(bits)-0x100000000ll;
    const auto delta=product>=0?product/65536:-((-product+65535)/65536);
    return state+std::int32_t(delta);
}
std::uint32_t trackingWeight(float coefficient,int elapsed) noexcept {
    const float residual=1.f-coefficient;float power=residual;
    for(int i=1;i<elapsed;++i)power=power*residual;
    return std::uint32_t((1.-double(power))*65536.);
}
}
PitchWarbleParameters PitchWarble::sanitize(PitchWarbleParameters p) noexcept {
    p.speed=bounded(p.speed,50,100,100); p.tolerance=bounded(p.tolerance,50,100,50);
    p.mix=bounded(p.mix,1,100,100); return p;
}
bool PitchWarble::prepare(double rate) {
    if (!std::isfinite(rate)||rate<8000.||rate>192000.) return false;
    // Construct both buffers before changing a live configuration.
    const auto size=std::size_t(std::ceil(rate*.160))+8;
    std::array<std::vector<float>,2> next{std::vector<float>(size),std::vector<float>(size)};
    delay_.swap(next); rate_=rate; prepared_=true;
    decimation_=std::max(std::size_t(1),std::size_t(std::lround(rate/8000.)));
    analysisRate_=rate/double(decimation_);
    hop_=std::size_t(std::lround(.01*analysisRate_));
    window_=std::size_t(std::lround(.024*analysisRate_));
    maximumLag_=std::size_t(std::ceil(analysisRate_/65.));
    minimumLag_=std::max(std::size_t(2),std::size_t(std::floor(analysisRate_/1600.)));
    lowAlpha_=1.-std::exp(-2.*pi*1800./rate_); dcAlpha_=std::exp(-2.*pi*20./rate_);
    base_=std::size_t(std::lround(.008*rate_));centre_=std::size_t(std::lround(.024*rate_));
    fadeFrames_=std::size_t(std::lround(.02*rate_));
    grainHop_=std::max(std::size_t(1),std::size_t(std::lround(.01*rate_)));
    mechanismClock_.prepare(rate_);
    reset(); return true;
}
void PitchWarble::reset() noexcept {
    for (auto& d:delay_) std::fill(d.begin(),d.end(),0.f);
    analysis_={}; low_={}; dcIn_={}; dcOut_={}; difference_={};
    write_=analysisWrite_=analysisCount_=hopCount_=decimationCount_=0;
    detectedHz_=confidence_=correction_=desired_=0.; ratio_=1.;
    track1_=track2_=target_=ageMs_=lostMs_=0.; acquired_=false;
    previousCandidate_=trackDerivative_=trackPivot_=0;trackAccumulator_=0;trackerArmed_=false;
    enabled_=parameters_.enabled?1.:0.; mix_=parameters_.mix*.01;
    grains_[0]={double(centre_),0};grains_[1]={double(centre_),grainHop_};
    periodHistory_={};periodCursor_=0;periodAcquired_=false;
    edges_={};edgeFrame_=0;edgePeriods_={};compensationPeriods_={};edgeCursor_=edgeCount_=0;
    mechanismClock_.reset();mechanism_.reset();
    mechanism_.configure(parameters_.speed,parameters_.tolerance);
    mechanismCandidate_=0;mechanismCompensation_=mechanismOffset_=0.;mechanismValid_=false;
    for(auto& history:candidateHistory_)history.prepare(rate_);
    candidateChannel_=0;observationValid_=false;
    candidateSlots_={};candidateSlot_=0;resetModulation();
    compensationCoherent_=true;transitionActive_=false;transitionMs_=stableObservationMs_=observationCandidate_=0;
}
void PitchWarble::setParameters(const PitchWarbleParameters& p) noexcept {
    const auto next=sanitize(p);
    const bool wasLegacy=!verifiedMechanism();
    if (next.tolerance!=parameters_.tolerance) {
        transitionActive_=false;transitionMs_=stableObservationMs_=0;compensationCoherent_=true;
        // Tolerance changes restart intended-note acquisition, independently of
        // the raw period detector/history and phase-aligned audio shifter.
        acquired_=false;
        // Quantized correlation periods and crossing cycles have distinct
        // histories. Re-enter either mode from a fresh observation.
        const auto mode=[](float t){return t<80.f?0:t<90.f?1:2;};
        if(mode(next.tolerance)!=mode(parameters_.tolerance))edgeCount_=0;
        if((next.tolerance<80.f)!=(parameters_.tolerance<80.f)) {
            for(auto& history:candidateHistory_)history.prepare(rate_);
            candidateSlots_={};candidateSlot_=0;resetModulation();
        }
    }
    parameters_=next;
    mechanism_.configure(next.speed,next.tolerance);
    if(wasLegacy&&verifiedMechanism()) {
        mechanism_.target=int(std::lround(target_));mechanism_.quantizedInput=trackPivot_;
        mechanism_.previous=previousCandidate_;mechanism_.correction=int(std::lround(correction_));
        mechanism_.current=mechanism_.correction;
        mechanismValid_=false;
        // The candidate bank does not run in the exact legacy/default path.
        // Re-enter with a fresh acquisition epoch after a live default edit.
        for(auto& history:candidateHistory_)history.prepare(rate_);
        candidateSlots_={};candidateSlot_=0;resetModulation();
        observationValid_=false;compensationCoherent_=true;
    }
}
void PitchWarble::submitObservation(double cents,bool valid,double compensationCents) noexcept {
    if(!verifiedMechanism()){updateCorrection(cents,valid,compensationCents);return;}
    mechanismValid_=valid;
    observationValid_=valid;
    if(valid) {
        mechanismCandidate_=std::int32_t(std::clamp(std::floor(cents),0.,12700.));
        observationCandidate_=mechanismCandidate_;
        if(detectedHz_>0.)observeModulation(6900.+1200.*std::log2(detectedHz_/440.));
        mechanismCompensation_=compensationCents;
        // Compensation follows each accepted continuous detector observation;
        // note selection and its integer slew keep their independent clock.
        if(mechanism_.acquired&&(!transitionActive_||(compensationCoherent_&&
           std::abs(double(mechanism_.previous)-mechanismCompensation_)<600.))) {
            // The integer correction still refers to the last consumed
            // candidate until the next controller tick, not this new input.
            mechanismOffset_=double(mechanism_.previous)-mechanismCompensation_;
            correction_=std::clamp(double(mechanism_.correction)+mechanismOffset_,-2400.,2400.);
        }
        desired_=std::clamp(double(mechanism_.target)-mechanismCompensation_,-2400.,2400.);
        ratio_=std::pow(2.,correction_/1200.);
    } else {
        // Keep the accepted voiced/reacquisition and compensation-history split.
        periodAcquired_=false;edgeCount_=0;
    }
}
void PitchWarble::resetModulation() noexcept {
    modulationPitch_=modulationExtreme_=0.;modulationDirection_=fallingEvidenceMs_=0;
    modulationAge_=lastTurn_=previousTurn_=turnCount_=0;modulationActive_=returnTransition_=false;
    modulationSteps_={};modulationStepCursor_=0;modulationPrevious_=cyclePeak_=previousCyclePeak_=0;
}
void PitchWarble::observeModulation(double rawCents) noexcept {
    if(modulationPitch_==0.){modulationPitch_=modulationExtreme_=rawCents;return;}
    const double movement=rawCents-modulationPitch_;modulationPitch_=rawCents;
    if(movement<=-25.)fallingEvidenceMs_=100;
    else if(movement>=25.)fallingEvidenceMs_=0;
    if(std::abs(movement)>=80.) {
        modulationExtreme_=rawCents;modulationDirection_=0;turnCount_=lastTurn_=previousTurn_=0;modulationActive_=false;cyclePeak_=previousCyclePeak_=0;return;
    }
    if(modulationDirection_==0) {
        if(rawCents-modulationExtreme_>=6.){modulationDirection_=1;modulationExtreme_=rawCents;}
        else if(modulationExtreme_-rawCents>=6.){modulationDirection_=-1;modulationExtreme_=rawCents;}
        return;
    }
    const bool turn=modulationDirection_>0?modulationExtreme_-rawCents>=6.:rawCents-modulationExtreme_>=6.;
    if(turn) {
        modulationDirection_=-modulationDirection_;modulationExtreme_=rawCents;
        previousCyclePeak_=cyclePeak_;cyclePeak_=0;
        turnCount_=lastTurn_&&modulationAge_-lastTurn_<=500?std::min(2u,turnCount_+1):1;
        previousTurn_=lastTurn_;lastTurn_=modulationAge_;modulationActive_=turnCount_>=2;
    } else if((modulationDirection_>0&&rawCents>modulationExtreme_)||(modulationDirection_<0&&rawCents<modulationExtreme_))modulationExtreme_=rawCents;
}
// Align the cold acquisition input and bridge qualified transitions.
// Continuous estimation and the verified integer controller remain independent.
void PitchWarble::alignCandidate() noexcept {
    // Continuous-candidate mode retains its accepted acquisition history.
    if(parameters_.tolerance<80.f)return;
    modulationAge_+=mechanismClock_.elapsedMs;fallingEvidenceMs_=std::max(0,fallingEvidenceMs_-mechanismClock_.elapsedMs);
    if(lastTurn_&&modulationAge_-lastTurn_>500){modulationActive_=false;turnCount_=0;}
    detail::PitchCandidateHistory::Result candidate;
    for(unsigned c=0;c<2;++c) {
        const auto result=candidateHistory_[c].tick(observationValid_&&confidence_>=.90,detectedHz_,mechanismClock_.elapsedMs);
        if(c==candidateChannel_)candidate=result;
    }
    const auto& bank=candidateHistory_[candidateChannel_];
    const auto newest=candidate;
    const int increment=newest.valid&&modulationPrevious_?std::abs(newest.cents-modulationPrevious_):0;
    modulationPrevious_=newest.valid?newest.cents:0;cyclePeak_=std::max(cyclePeak_,increment);
    modulationSteps_[modulationStepCursor_]=increment;modulationStepCursor_=(modulationStepCursor_+1)%modulationSteps_.size();
    int recentTotal=0;for(int step:modulationSteps_)recentTotal+=step;
    const int recentMean=(recentTotal+int(modulationSteps_.size())-1)/int(modulationSteps_.size());
    const int recentPeak=*std::max_element(modulationSteps_.begin(),modulationSteps_.end());
    const int slewLimit=parameters_.speed==100.f?std::numeric_limits<int>::max():std::max(1,int(float(mechanismClock_.elapsedMs)*mechanism_.rate));
    // Retained short-period candidates carry two more controller slots of
    // history age once the 20 ms span exceeds eight observations.
    candidateSlots_[candidateSlot_]=candidate;candidateSlot_=(candidateSlot_+1)%candidateSlots_.size();
    if(bank.selected>0.&&8.*bank.selected<rate_*.02)candidate=candidateSlots_[candidateSlot_];
    const bool longHistory=bank.selected>0.&&3.*bank.selected<rate_*.02;
    const bool shortHistory=bank.selected>0.&&8.*bank.selected<rate_*.02;
    const bool fallingReturn=shortHistory&&slewLimit>=recentMean&&fallingEvidenceMs_>0&&observationValid_&&newest.coherent&&
        newest.cents<=observationCandidate_-50&&(newest.cents+50)/100!=(observationCandidate_+50)/100;
    const bool rapidMove=longHistory&&observationValid_&&std::abs(newest.cents-observationCandidate_)>=80;
    if(!transitionActive_&&mechanism_.acquired&&stableObservationMs_>=100&&candidate.valid&&(!newest.coherent||rapidMove||fallingReturn)) {
        transitionActive_=true;transitionMs_=0;returnTransition_=fallingReturn&&!rapidMove&&newest.coherent;
    }
    if(transitionActive_) {
        if(returnTransition_)candidate=candidateSlots_[(candidateSlot_+1)%candidateSlots_.size()];
        transitionMs_+=mechanismClock_.elapsedMs;
        if(candidate.valid&&transitionMs_<=250) {
            mechanismCandidate_=candidate.cents;mechanismValid_=true;
            compensationCoherent_=candidate.coherent&&std::abs(double(candidate.cents)-mechanismCompensation_)<600.;
            if(newest.coherent&&!rapidMove&&compensationCoherent_&&observationValid_&&std::abs(double(candidate.cents)-mechanismCompensation_)<15.&&
               std::abs(candidate.cents-observationCandidate_)<15) {
                transitionActive_=false;transitionMs_=0;stableObservationMs_=0;
            }
            return;
        }
        transitionActive_=false;transitionMs_=0;mechanismValid_=observationValid_;
    }
    stableObservationMs_=observationValid_&&mechanism_.acquired?std::min(1000,stableObservationMs_+mechanismClock_.elapsedMs):0;
    if(shortHistory&&slewLimit>=std::max({recentPeak,cyclePeak_,previousCyclePeak_})&&modulationActive_&&mechanism_.acquired&&observationValid_&&newest.valid&&newest.coherent) {
        // Fast periodic motion retains one slot; slower midpoint motion uses
        // the current period-span observation. Steady notes keep their path.
        const auto periodic=lastTurn_-previousTurn_<125?candidateSlots_[(candidateSlot_+1)%candidateSlots_.size()]:newest;
        if(periodic.valid&&std::abs(double(periodic.cents)-mechanismCompensation_)<150.) {
            mechanismCandidate_=periodic.cents;mechanismValid_=true;
        }
    }
    if(!mechanism_.acquired&&observationValid_) {
        const auto& history=candidateHistory_[candidateChannel_];
        // Accept the earlier edge observation only when both detectors
        // agree on the chromatic acquisition; an octave hypothesis must not
        // overwrite the accepted correlation/reacquisition path.
        if(candidate.valid) {
            if(std::abs(candidate.cents-mechanismCandidate_)<150&&
               (candidate.cents+50)/100==(mechanismCandidate_+50)/100)mechanismCandidate_=candidate.cents;
        } else if(history.rawPeriod>=rate_/1600.&&history.rawPeriod<=rate_/65.)mechanismValid_=false;
    }
    compensationCoherent_=true;
}
void PitchWarble::updateMechanism() noexcept {
    mechanism_.process(mechanismCandidate_,mechanismValid_,mechanismClock_.elapsedMs);
    if(mechanismValid_&&(!transitionActive_||compensationCoherent_))
        mechanismOffset_=double(mechanismCandidate_)-mechanismCompensation_;
    else if(mechanism_.lostMs>=100)mechanismOffset_=toward(mechanismOffset_,0.,mechanismClock_.elapsedMs);
    // Integer note selection and continuous audio compensation remain distinct,
    // retaining the accepted vibrato repair and the independent stereo shifter.
    correction_=std::clamp(double(mechanism_.correction)+mechanismOffset_,-2400.,2400.);
    desired_=std::clamp(double(mechanism_.target)-mechanismCompensation_,-2400.,2400.);
    target_=mechanism_.target;track1_=mechanism_.stage1;track2_=mechanism_.stage2;
    previousCandidate_=mechanism_.previous;trackDerivative_=mechanism_.derivative;
    trackPivot_=mechanism_.quantizedInput;trackAccumulator_=mechanism_.accumulator;
    trackerArmed_=mechanism_.adaptive;acquired_=mechanism_.acquired;lostMs_=mechanism_.lostMs;
    ratio_=std::pow(2.,correction_/1200.);
}
void PitchWarble::updateCorrection(double cents,bool valid) noexcept {
    updateCorrection(cents,valid,cents);
}
void PitchWarble::updateCorrection(double cents,bool valid,double compensationCents) noexcept {
    const double dt=1000.*double(hop_)/analysisRate_;
    if (!valid) {
        // Confidence loss ends a candidate run. Reacquisition starts from the
        // new period rather than blending across unrelated musical notes.
        periodAcquired_=false;edgeCount_=0;acquired_=false;
        lostMs_+=dt;
        if (lostMs_>=100.) { acquired_=false; desired_=0.; correction_=toward(correction_,0.,dt); }
    } else {
        lostMs_=0.;
        // Captured native candidates truncate the logarithmic cent conversion.
        // Keep the accepted lower-Tolerance branch, including default Flute.
        const auto candidate=std::int32_t(std::clamp(parameters_.tolerance>=80.f?std::floor(cents):std::round(cents),0.,12700.));
        if (!acquired_) {
            track1_=track2_=candidate;
            if(parameters_.tolerance<80.f) {
                target_=double(((candidate+50)/100)*100);
                target_=std::clamp(target_,0.,12700.);trackPivot_=candidate;
            }
            // Native reacquisition restarts the stages, retaining the selector
            // pivot/cache. Let the ordinary 25-cent guard below decide whether
            // to change the note, even when the nearest semitone has changed.
            // Native high-persistence acquisition retains the preceding pitch
            // when seeding the derivative. Clearing that jump erases the
            // signed-Q16 wrap states observed during the hardware hold.
            if(parameters_.tolerance>=90.f)trackDerivative_=(candidate-previousCandidate_)*100;
            else {previousCandidate_=candidate;trackDerivative_=0;}
            // Native validity-rising resets the stages and derivative, while
            // retaining the residual accumulator. Clearing it adds a new hold
            // delay after reacquisition. Keep the accepted legacy branch.
            if(parameters_.tolerance<80.f)trackAccumulator_=0;
            trackerArmed_=false;acquired_=true;ageMs_=0.;
        }
        const int elapsed=std::max(1,int(dt));
        const float t=parameters_.tolerance/100.f;
        const float base=parameters_.tolerance==100.f?0.f:float(std::pow(.5,double(float(float(t*t)*9.f))));
        float coefficient=base;
        if(trackerArmed_) {
            const float adaptive=float(std::min(1000,2*std::abs(candidate-std::int32_t(track1_))+25))/1000.f;
            coefficient=std::max(base,adaptive);
        }
        const auto weight=trackingWeight(coefficient,elapsed);
        trackDerivative_=integerTrack((candidate-previousCandidate_)*100,trackDerivative_,trackingWeight(.15f,elapsed));
        previousCandidate_=candidate;
        track1_=integerTrack(candidate,std::int32_t(track1_),weight);
        track2_=integerTrack(std::int32_t(track1_),std::int32_t(track2_),weight);
        const auto residual=candidate-std::int32_t(track2_);
        if((residual<0&&trackAccumulator_>0)||(residual>0&&trackAccumulator_<0))trackAccumulator_=0;
        if(std::abs(residual)>80)trackAccumulator_+=residual+(residual>0?80:-80);
        const auto movement=std::abs(trackDerivative_);
        if(movement<80&&trackAccumulator_!=0)trackAccumulator_+=(trackAccumulator_>0?1:-1)*(3200-30*movement);
        trackerArmed_=std::abs(trackAccumulator_)>40000;
        const auto processed=std::int32_t(track2_);
        if(std::abs(processed-trackPivot_)>=25) {
            target_=std::clamp(double(((processed+50)/100)*100),0.,12700.);trackPivot_=processed;
        }
        // Independent safety bound includes the observed native wide-step
        // requests; it is not a claim about the hardware's maximum audio range.
        desired_=std::clamp(target_-compensationCents,-2400.,2400.);
        if (parameters_.speed==100.f||ageMs_<50.||std::abs(desired_)<.001) correction_=desired_;
        else {
            const double r=.1*std::pow(2.,.425*(parameters_.speed/4.-1.));
            correction_=toward(correction_,desired_,std::max(1.,std::floor(dt*r)));
        }
        ageMs_+=dt;
    }
    // Always maintain current cache across live Speed edits (intentional).
    ratio_=std::pow(2.,correction_/1200.);
}
void PitchWarble::analyze() noexcept {
    const std::size_t needed=window_+maximumLag_+2;
    if (analysisCount_<needed) return;
    const auto sample=[this](unsigned c,std::size_t ago) noexcept {
        return double(analysis_[c][(analysisWrite_+analysisCapacity-1-ago)%analysisCapacity]);
    };
    double energies[2]{};
    for (unsigned c=0;c<2;++c) for (std::size_t i=0;i<window_;++i) {
        const double x=sample(c,i); energies[c]+=x*x;
    }
    const unsigned channel=energies[1]>energies[0]?1:0;
    candidateChannel_=channel;
    if (energies[channel]/double(window_)<1.e-10) {
        detectedHz_=confidence_=0.; submitObservation(0.,false,0.); return;
    }
    // Cumulative normalized difference; select the first convincing period,
    // avoiding the longer-period octave preference of a global correlation max.
    difference_[0]=1.; double sum=0.;
    for (std::size_t lag=1;lag<=maximumLag_;++lag) {
        double d=0.;
        for (std::size_t i=0;i<window_;++i) { const double v=sample(channel,i)-sample(channel,i+lag); d+=v*v; }
        sum+=d; difference_[lag]=sum>1.e-30?d*double(lag)/sum:1.;
    }
    std::size_t best=0;
    for (std::size_t lag=minimumLag_;lag<maximumLag_;++lag) {
        if (difference_[lag]<.18 && difference_[lag]<=difference_[lag-1] && difference_[lag]<difference_[lag+1]) { best=lag; break; }
    }
    // Crossing-cycle note selection must not carry a mixed-period transition into
    // its integer tracker. Native VST3 comparisons qualify a tighter voiced
    // gate here: accepting the brief 0.82--0.90-confidence octave transition
    // can leave the stages following the preceding note for hundreds of ms.
    // Use the existing validity-loss/reacquisition path, preserving its cached
    // selector and residual semantics. The accepted T80--89/default
    // detector, continuous compensation and phase-aligned shifter stay intact.
    if (!best || (parameters_.tolerance>=90.f && difference_[best]>.10)) {
        detectedHz_=confidence_=0.; submitObservation(0.,false,0.); return;
    }
    // Refine the *raw* difference minimum. Refining the cumulative-normalized
    // curve biases short periods sharp, even when its confidence is excellent.
    const auto raw=[&](std::size_t lag) noexcept {
        double d=0.;for(std::size_t i=0;i<window_;++i){const double v=sample(channel,i)-sample(channel,i+lag);d+=v*v;}return d;
    };
    const double a=raw(best-1),b=raw(best),c=raw(best+1);
    const double divisor=a-2.*b+c;
    const double offset=std::abs(divisor)>1.e-12?std::clamp(.5*(a-c)/divisor,-.5,.5):0.;
    detectedHz_=analysisRate_/(double(best)+offset); confidence_=1.-difference_[best];
    const double period=1./detectedHz_;
    if(!periodAcquired_){periodHistory_.fill(period);periodCursor_=0;periodAcquired_=true;}
    // Independent four-period-observation history, one analysis hop behind the
    // newest estimate. Retained Flute captures support slower effective pitch
    // correction than the raw detector; this is an empirical approximation,
    // not a recovered native detector. Raw F0 still aligns the audio grains.
    double averaged=0.;for(double value:periodHistory_)averaged+=value*.25;
    periodHistory_[periodCursor_]=period;periodCursor_=(periodCursor_+1)%periodHistory_.size();
    double compensation=averaged;
    if(parameters_.tolerance>=80.f) {
        const auto& edge=edges_[channel];
        const bool interpolated=parameters_.tolerance<90.f;
        const double observed=interpolated?std::round(period*rate_)/rate_:double(edge.period)/rate_;
        // Tolerance 80-89 uses sample-grid correlation periods; 90-100
        // retains crossing cycles and their single-cent variation. Neither is
        // a recovered DSP program. Correlation remains the voiced/period guard
        // and the shifter's period source.
        if((interpolated||(edge.started&&edgeFrame_-edge.last<maximumLag_*decimation_))&&
           observed>0.&&std::abs(std::log2(observed/period))<.125) {
            // Preserve the correlation observation's one-hop age. Changing
            // the averaging span must not advance the established 220 Hz step.
            const bool defer=interpolated&&edgeCount_!=0;
            if(!defer) {
                if(interpolated)compensationPeriods_[edgeCursor_]=period;
                edgePeriods_[edgeCursor_]=observed;edgeCursor_=(edgeCursor_+1)%edgePeriods_.size();
                edgeCount_=std::min(edgeCount_+1,edgePeriods_.size());
            }
            // A period-span window uses fewer observations on low notes.
            // Bound its storage/work; it is separate from the accepted default
            // four-observation history and the raw shifter period.
            double total=0.;std::size_t count=0;
            while(count<edgeCount_&&total<.02) {
                total+=edgePeriods_[(edgeCursor_+edgePeriods_.size()-1-count)%edgePeriods_.size()];++count;
            }
            averaged=total/double(count);
            if(interpolated&&edgeCount_>=4) {
                // Keep continuous periods separate from the sample-grid note
                // candidate. Retain the accepted four-observation minimum;
                // include further complete periods fitting within 20 ms. This
                // extends transient decay at short periods without quantizing
                // vibrato compensation or changing note-selection timing.
                double span=0.;std::size_t observations=0;
                while(observations<edgeCount_) {
                    const auto index=(edgeCursor_+compensationPeriods_.size()-1-observations)%compensationPeriods_.size();
                    const double value=compensationPeriods_[index];
                    if(observations>=4&&span+value>.02)break;
                    span+=value;++observations;
                }
                if(observations>4)compensation=span/double(observations);
            }
            if(defer) {
                if(interpolated)compensationPeriods_[edgeCursor_]=period;
                edgePeriods_[edgeCursor_]=observed;edgeCursor_=(edgeCursor_+1)%edgePeriods_.size();
                edgeCount_=std::min(edgeCount_+1,edgePeriods_.size());
            }
        } else edgeCount_=0;
    }
    const double candidateCents=6900.+1200.*std::log2(1./(averaged*440.));
    if(parameters_.tolerance>=80.f) {
        // Integer-cycle variation belongs to intended-note acquisition. Feeding
        // it into pitch compensation also changes vibrato depth/phase with the
        // period-span history. Preserve the accepted continuous compensation
        // estimate independently of the high-persistence candidate stream.
        submitObservation(candidateCents,true,6900.+1200.*std::log2(1./(compensation*440.)));
    } else submitObservation(candidateCents,true,candidateCents);
}
double PitchWarble::read(unsigned c,double delay) const noexcept {
    const double size=double(delay_[c].size()); double pos=double(write_)-delay;
    if (pos<0.) pos+=size;
    const auto i=std::size_t(pos); const double fraction=pos-double(i);
    return double(delay_[c][i])*(1.-fraction)+double(delay_[c][(i+1)%delay_[c].size()])*fraction;
}
std::array<float,2> PitchWarble::processSample(float left,float right) noexcept {
    if (!prepared_) return {left,right};
    const std::array<double,2> input{finiteInput(left),finiteInput(right)};
    if(verifiedMechanism()&&parameters_.tolerance>=80.f)for(unsigned c=0;c<2;++c)candidateHistory_[c].step(float(std::clamp(input[c],-8.,8.)));
    for (unsigned c=0;c<2;++c) {
        delay_[c][write_]=audio(input[c]);
        // Bounded detector amplitude keeps extreme finite audio out of products.
        double x=std::clamp(input[c],-8.,8.);
        const double high=x-dcIn_[c]+dcAlpha_*dcOut_[c]; dcIn_[c]=x; dcOut_[c]=high;
        x=high;
        for (auto& stage:low_[c]) { stage+=lowAlpha_*(x-stage); if(std::abs(stage)<1.e-24)stage=0.; x=stage; }
        // Observe both polarities at the actual audio sample rate, before
        // decimation. Crossing times are integral samples, not fitted offsets.
        auto& edge=edges_[c];const bool positive=x>0.;
        if(positive!=edge.positive) {
            if(edge.started) {
                const auto half=std::size_t(edgeFrame_-edge.last);
                edge.period=edge.half?edge.half+half:0;edge.half=half;
            }
            edge.last=edgeFrame_;edge.positive=positive;edge.started=true;
        }
        if (decimationCount_+1==decimation_) analysis_[c][analysisWrite_]=float(x);
    }
    ++edgeFrame_;
    if (++decimationCount_==decimation_) {
        decimationCount_=0; analysisWrite_=(analysisWrite_+1)%analysisCapacity;
        analysisCount_=std::min(analysisCapacity,analysisCount_+1);
        if (++hopCount_==hop_) { hopCount_=0; analyze(); }
    }
    if(mechanismClock_.advance()&&verifiedMechanism()){alignCandidate();updateMechanism();}
    const double step=1./double(fadeFrames_);
    enabled_=toward(enabled_,parameters_.enabled?1.:0.,step);
    mix_=toward(mix_,parameters_.mix*.01,step);
    // Overlapping 20 ms grains. Align each new read head to the active head by
    // whole input periods, rather than crossfading arbitrary waveform phases.
    // Both stereo channels share placement; no source-channel summing occurs.
    const double period=detectedHz_>0.?rate_/detectedHz_:0.;
    const double excursion=std::abs(1.-ratio_)*double(grainHop_);
    const double centre=std::max(double(centre_),double(base_)+excursion+.5*period);
    const double nominal=centre+(ratio_-1.)*double(grainHop_);
    for(unsigned g=0;g<2;++g)if(grains_[g].age>=2*grainHop_) {
        const double other=grains_[1-g].delay;
        const double placed=period>0.?other+std::round((nominal-other)/period)*period:nominal;
        grains_[g]={std::clamp(placed,2.+2.*excursion,double(delay_[0].size()-4)-2.*excursion),0};
    }
    // An abrupt large ratio change can otherwise drive a surviving head beyond
    // retained input before its window ends. Move it by whole periods when
    // possible, then enforce the finite source-history domain. This is an
    // independent safety policy for large transients, not native-shifter parity.
    for(auto& grain:grains_) {
        const double remaining=double(2*grainHop_-grain.age);
        const double minimum=2.+std::max(0.,ratio_-1.)*remaining;
        const double maximum=double(delay_[0].size()-4)-std::max(0.,1.-ratio_)*remaining;
        if(period>0.&&grain.delay<minimum)grain.delay+=std::ceil((minimum-grain.delay)/period)*period;
        if(period>0.&&grain.delay>maximum)grain.delay-=std::ceil((grain.delay-maximum)/period)*period;
        grain.delay=std::clamp(grain.delay,minimum,maximum);
    }
    const double weight=.5-.5*std::cos(pi*double(grains_[0].age)/double(grainHop_));
    std::array<float,2> output{};
    for (unsigned c=0;c<2;++c) {
        const double dry=read(c,double(centre_));
        const double wet=weight*read(c,grains_[0].delay)+(1.-weight)*read(c,grains_[1].delay);
        output[c]=enabled_==0.?audio(input[c]):audio(input[c]+enabled_*(dry+mix_*(wet-dry)-input[c]));
    }
    for(auto& grain:grains_){grain.delay+=1.-ratio_;++grain.age;}
    write_=(write_+1)%delay_[0].size(); return output;
}
void PitchWarble::process(float* left,float* right,std::size_t frames) noexcept {
    if (!left||!right||left==right) return;
    for(std::size_t i=0;i<frames;++i) { const auto y=processSample(left[i],right[i]); left[i]=y[0]; right[i]=y[1]; }
}
std::size_t PitchWarble::storageBytes() const noexcept {
    return sizeof(*this)+(delay_[0].capacity()+delay_[1].capacity())*sizeof(float);
}
}
