// SPDX-License-Identifier: MIT
// Independent period estimator and controller. Stereo grain placement adapts
// QnD's existing MIT PitchWarble shifter; the hardware-lane source is untouched.
#include <qnd/TapeWarble2.h>
#include "../candidates/warble-blue-streaming-20261104/PreparedPitchCore.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace qnd::mitfx {
namespace {
constexpr double pi=3.14159265358979323846;
double tiny(double x) noexcept {return std::abs(x)<1e-24?0:x;}
float bounded(float x,float lo,float hi,float fallback) noexcept {return std::isfinite(x)?std::clamp(x,lo,hi):fallback;}
double toward(double x,double goal,double step) noexcept {return x+std::clamp(goal-x,-step,step);}
float audio(double x) noexcept {return float(std::clamp(x,-double(std::numeric_limits<float>::max()),double(std::numeric_limits<float>::max())));}
}

// Native wet is buffered on its measured physical clock. The legacy path
// remains the explicit fallback outside the qualified Speed/Tolerance range.
struct TapeWarble2::MappedState {
    explicit MappedState(blue_candidate::ReplayRate rate, int blockFrames,int capacity) : core(rate,90,90,blockFrames,capacity) {}

    void setParameters(const TapeWarble2Parameters& parameters,
                       ToleranceRevision revision=ToleranceRevision::detectValueChange,
                       ParameterRevision speedRevision=ParameterRevision::detectValueChange) noexcept {
        inRange = parameters.speed >= 50 && parameters.tolerance >= 50;
        blend.fill(inRange ? 1.0 : 0.0);
        core.setParameters(parameters.speed, parameters.tolerance, revision, speedRevision);
    }

    void beginInput(float left, float right) noexcept { nativeWet = core.processSample(left, right); }
    void endInput() noexcept {}

    double wet(std::size_t channel, float, double legacy, double, double, double) noexcept {
        return inRange ? double(nativeWet[channel]) : legacy;
    }

    blue_candidate::PreparedPitchCore core;
    std::array<float, 2> nativeWet{};
    std::array<double, 2> blend{};
    bool inRange{};
};

TapeWarble2::TapeWarble2() noexcept = default;
TapeWarble2::~TapeWarble2() = default;
TapeWarble2::TapeWarble2(const TapeWarble2&) = default;
TapeWarble2& TapeWarble2::operator=(const TapeWarble2&) = default;
TapeWarble2::TapeWarble2(TapeWarble2&&) noexcept = default;
TapeWarble2& TapeWarble2::operator=(TapeWarble2&&) noexcept = default;

std::size_t TapeWarble2::storageBytes() const noexcept {
    std::size_t extra=0;for(const auto& state:mapped_)extra+=state.core.dynamicStorageBytes();
    return sizeof(*this) + history_.capacity() * sizeof(float) + mapped_.capacity() * sizeof(MappedState)+extra;
}

TapeWarble2Parameters TapeWarble2::sanitize(TapeWarble2Parameters p) noexcept {
    p.speed=bounded(p.speed,0,100,90);p.tolerance=bounded(p.tolerance,0,100,90);p.mix=bounded(p.mix,0,100,100);return p;
}
void TapeWarble2Controller::setParameters(float speed,float tolerance,ToleranceRevision revision,
                                         ParameterRevision speedRevision) noexcept {
    const double s=bounded(speed,0,100,90),t=bounded(tolerance,0,100,90);
    // Track and hold revisions have independent clocks.
    if(revision==ToleranceRevision::toggle||(revision==ToleranceRevision::detectValueChange&&t!=tolerance_))
        reseed_=!reseed_;
    if(speedRevision==ParameterRevision::toggle||
       (speedRevision==ParameterRevision::detectValueChange&&s!=speed_&&(s==0||s==100)))
        restartHold_=!restartHold_;
    speed_=s;tolerance_=t;tracking_=t==100?0:std::pow(0.5,(t*t)*0.00090000000000000008);
    settling_=detail::tapeWarbleSettling(s);
    hold_=s<=50?50:100-int(s);
}
void TapeWarble2Controller::reset() noexcept {track1_=track2_=correction_=smoothedCorrection_=previousPitch_=pitchVelocity_=relockEvidence_=0;age_=0;acquired_=false;provisional_=false;transition_=false;acquisitionTicks_=acquisitionCount_=0;acquisition_={};acquisitionTrack_=acquisitionMotion_=0;reseed_=restartHold_=false;setParameters(float(speed_),float(tolerance_));}
double TapeWarble2Controller::tick(double cents,bool valid,double confidence) noexcept {
    valid=valid&&std::isfinite(cents)&&cents>=0&&cents<=12700;
    if(!valid){
        // Independently authored validity boundary, informed by native traces.
        // Never apply the previous note's correction after a lost-lock gap.
        correction_=smoothedCorrection_=pitchVelocity_=relockEvidence_=0;age_=0;
        acquired_=provisional_=transition_=reseed_=restartHold_=false;
        acquisitionTicks_=acquisitionCount_=0;return 0;
    }
    if(!acquired_){
        // Start a new lock with the observed motion from the cleared pitch
        // history. Its decay keeps an unsettled onset from building relock
        // evidence as if it had already reached a steady pitch.
        previousPitch_=0;
        pitchVelocity_=100*(cents-previousPitch_);
        track1_=track2_=cents;
        age_=0;relockEvidence_=0;acquired_=true;transition_=false;
        provisional_=!std::isfinite(confidence)||confidence<.95;
        acquisitionTicks_=acquisitionCount_=0;acquisition_={};acquisitionTrack_=cents;acquisitionMotion_=0;
    }else if(reseed_){
        // Tolerance revises the pitch history independently of the correction hold.
        track1_=track2_=cents;
        pitchVelocity_=100*(cents-previousPitch_);
        provisional_=false;
    }
    reseed_=false;
    if(restartHold_){age_=0;restartHold_=false;}
    constexpr double relockError=80;
    const bool largeError=std::abs(cents-track2_)>relockError;
    if(largeError)transition_=true;
    const bool fastTracking=std::abs(relockEvidence_)>40000;
    const double a=fastTracking?std::max(tracking_,std::min(1.,.025+.002*std::abs(cents-track1_))):tracking_;
    track1_+=a*(cents-track1_);track2_+=a*(track1_-track2_);

    // A sustained error builds evidence in one direction. Slow input motion
    // strengthens existing evidence, while a reversal clears it.
    pitchVelocity_+=.15*(100*(cents-previousPitch_)-pitchVelocity_);
    previousPitch_=cents;
    const double residual=cents-track2_;
    if(residual*relockEvidence_<0)relockEvidence_=0;
    if(std::abs(residual)>relockError)relockEvidence_+=residual+std::copysign(relockError,residual);
    if(relockEvidence_!=0&&std::abs(pitchVelocity_)<relockError)
        relockEvidence_+=std::copysign(3200-30*std::abs(pitchVelocity_),relockEvidence_);
    // A weak initial estimate is provisional. Qualify it using distinct 5ms
    // observations, then repair only an adjacent-note acquisition dead zone.
    // Existing large-error reacquisition and established vibrato stay intact.
    if(provisional_){
        if(acquisitionTicks_%5==0){acquisitionMotion_=track2_-acquisitionTrack_;acquisitionTrack_=track2_;acquisition_[0]=acquisition_[1];acquisition_[1]=acquisition_[2];acquisition_[2]=cents;acquisitionCount_=std::min(3u,acquisitionCount_+1);}
        ++acquisitionTicks_;
        if(acquisitionCount_==3){
            const auto bounds=std::minmax_element(acquisition_.begin(),acquisition_.end());
            const double span=*bounds.second-*bounds.first;
            const bool reliable=(std::isfinite(confidence)&&confidence>=.95&&span<=20)||(acquisitionTicks_>=25&&span<=10);
            if(reliable){
                const auto note=[](double pitch){return std::floor(pitch*.01+.5);};
                // A small attack bias can straddle a midpoint too. Require a
                // settled history on the new side before reseeding that case.
                const bool stableNote=acquisitionTicks_>=25&&span<=10&&
                    note(*bounds.first)==note(cents)&&note(*bounds.second)==note(cents);
                if(!fastTracking&&!largeError&&std::abs(acquisitionMotion_)<=3&&
                   (std::abs(residual)>50||stableNote)&&note(track2_)!=note(cents))
                    track1_=track2_=cents;
                provisional_=std::floor(track2_*.01+.5)!=std::floor(cents*.01+.5);
            }
        }
    }
    // Do not pull newly detected audio back to the previous note while a
    // large change is being confirmed/relocked. Keep the existing tracker law;
    // temporarily relax only the correction return toward unity.
    if(transition_&&std::abs(cents-track2_)<20)transition_=false;
    const bool relocking=transition_;
    const double target=100*std::floor(track2_*.01+.5),delta=(relocking||provisional_)?0:target-cents;
    // A hold masks the output while leaving the settling accumulator intact.
    if(age_<hold_){++age_;correction_=0;return 0;}
    if(speed_==0){smoothedCorrection_=0;return correction_=0;} // Explicit independent Off behavior.
    if(speed_==100)return correction_=delta;
    smoothedCorrection_+=settling_*(delta-smoothedCorrection_);
    return correction_=smoothedCorrection_;
}
bool TapeWarble2::prepare(double rate,NativeBlockProfile profile) noexcept {return prepare(rate,NativeClockConfig::fixed(profile));}
bool TapeWarble2::prepare(double rate,NativeClockConfig config) noexcept {
    const auto profile=config.profile;
    const auto latency = latencyFramesForRate(rate,config);
    if(!latency)return false;
    nativeBlockProfile_=profile;nativeFrameLimit_=config.maximumFrames;
    prepared_=false;rate_=rate;capacity_=std::max(std::size_t(std::ceil(.128*rate))+8,latency+4);
    try{
        history_.resize(capacity_*2);
        mapped_.clear();
        if(nativeRateSupported(rate)) mapped_.emplace_back(blue_candidate::ReplayRate(rate),int(profile),int(config.maximumFrames));
        else std::vector<MappedState>().swap(mapped_);
    }catch(...){return false;}
    centre_=latency;grainHop_=std::max<std::size_t>(1,std::size_t(std::lround(.010*rate)));fadeFrames_=std::max<std::size_t>(1,std::size_t(std::ceil(.020*rate)));
    decimation_=std::max<std::size_t>(1,std::size_t(std::lround(rate/8000)));analysisRate_=rate/double(decimation_);
    hop_=std::max<std::size_t>(1,std::size_t(std::lround(.005*analysisRate_)));window_=std::size_t(std::lround(.032*analysisRate_));
    maximumLag_=std::size_t(std::ceil(analysisRate_/40));minimumLag_=std::max<std::size_t>(2,std::size_t(std::floor(analysisRate_/1800)));
    if(window_+maximumLag_+2>=analysisCapacity||maximumLag_+1>=difference_[0].size())return false;
    lowAlpha_=1-std::exp(-2*pi*2500/rate);hpPole_=std::exp(-2*pi*20/rate);ratioAlpha_=1-std::exp(-1/(.003*rate));
    for(std::size_t i=0;i<hann_.size();++i)hann_[i]=.5-.5*std::cos(2*pi*double(i)/1024);
    prepared_=true;reset();return true;
}
bool TapeWarble2::beginNativeBlock(int frames) noexcept {
    return prepared_ && nativeBlockProfile_==NativeBlockProfile::callbacks512 &&
        !mapped_.empty() && mapped_.front().core.beginBlock(frames);
}
std::size_t TapeWarble2::nativeBlockRemaining() const noexcept {
    return nativeBlockProfile_==NativeBlockProfile::callbacks512 && !mapped_.empty() ?
        std::size_t(mapped_.front().core.remainingFrames()) : 0;
}
bool TapeWarble2::processNativeBlockPart(float* left,float* right,std::size_t frames) noexcept {
    if (!prepared_ || nativeBlockProfile_!=NativeBlockProfile::callbacks512 ||
        frames>nativeBlockRemaining() || (frames && (!left || !right || left==right))) return false;
    process(left,right,frames);
    return true;
}
void TapeWarble2::reset() noexcept {
    if(!mapped_.empty()){
        mapped_.front().core.reset();
        mapped_.front().nativeWet={};mapped_.front().blend={};mapped_.front().inRange=false;
        mapped_.front().setParameters(requested_);
    }
    write_=valid_=analysisWrite_=analysisCount_=decimationCount_=hopCount_=0;analysis_={};low_={};hpIn_={};hpOut_={};difference_={};
    detectedHz_={};confidence_={};measuredCents_={};voiced_={};ratio_={1,1};targetRatio_={1,1};controlPhase_=1;
    for(auto& controller:controller_){controller.setParameters(requested_.speed,requested_.tolerance);controller.reset();}
    mix_=requested_.enabled?requested_.mix*.01:0;
    for(auto& channel:grains_){channel[0]={double(centre_),0};channel[1]={double(centre_),grainHop_};}
}
void TapeWarble2::setParameters(TapeWarble2Parameters p,ToleranceRevision revision,
                                ParameterRevision speedRevision) noexcept {
    requested_=sanitize(p);
    for(auto& controller:controller_)controller.setParameters(requested_.speed,requested_.tolerance,revision,speedRevision);
    if(!mapped_.empty())mapped_.front().setParameters(requested_,revision,speedRevision);
}
double TapeWarble2::analysisSample(std::size_t channel,std::size_t age) const noexcept {return analysis_[channel][(analysisWrite_+analysisCapacity-1-age)%analysisCapacity];}
void TapeWarble2::analyze() noexcept {
    if(analysisCount_<window_+maximumLag_+2)return;
    for(std::size_t channel=0;channel<2;++channel){
        double energy=0;for(std::size_t i=0;i<window_;++i){const double v=analysisSample(channel,i);energy+=v*v;}
        if(energy/double(window_)<1e-10){voiced_[channel]=false;confidence_[channel]=0;continue;}
        auto& difference=difference_[channel];difference[0]=1;double sum=0;
        for(std::size_t lag=1;lag<=maximumLag_;++lag){double d=0;
            for(std::size_t i=0;i<window_;++i){const double delta=analysisSample(channel,i)-analysisSample(channel,i+lag);d+=delta*delta;}
            sum+=d;difference[lag]=sum>1e-25?d*double(lag)/sum:1;
        }
        std::size_t best=0;for(std::size_t lag=minimumLag_;lag<maximumLag_;++lag)
            if(difference[lag]<.18&&difference[lag]<=difference[lag-1]&&difference[lag]<difference[lag+1]){best=lag;break;}
        if(!best){voiced_[channel]=false;confidence_[channel]=0;continue;}
        const auto raw=[&](std::size_t lag){double d=0;for(std::size_t i=0;i<window_;++i){const double v=analysisSample(channel,i)-analysisSample(channel,i+lag);d+=v*v;}return d;};
        const double a=raw(best-1),b=raw(best),c=raw(best+1),denominator=a-2*b+c;
        const double offset=std::abs(denominator)>1e-20?std::clamp(.5*(a-c)/denominator,-.5,.5):0;
        detectedHz_[channel]=analysisRate_/(double(best)+offset);confidence_[channel]=1-difference[best];measuredCents_[channel]=6900+1200*std::log2(detectedHz_[channel]/440);voiced_[channel]=true;
    }
}
double TapeWarble2::tap(std::size_t channel,double age) const noexcept {
    age=std::clamp(age,1.,double(capacity_-3));const auto whole=std::size_t(age);const double fraction=age-double(whole);
    const auto at=[&](std::size_t n){if(n>=valid_)return 0.;const auto index=write_>=n?write_-n:write_+capacity_-n;return double(history_[channel*capacity_+index]);};
    const double a=at(whole);return fraction==0 ? a : a+fraction*(at(whole+1)-a);
}
std::array<float,2> TapeWarble2::processSample(float left,float right) noexcept {
    if (prepared_ && nativeBlockProfile_==NativeBlockProfile::callbacks512 && !nativeBlockRemaining()) return {};
    const std::array<float,2> input{std::isfinite(left)?left:0,std::isfinite(right)?right:0};if(!prepared_)return input;
    if(!mapped_.empty())mapped_.front().beginInput(input[0],input[1]);
    for(std::size_t c=0;c<2;++c){history_[c*capacity_+write_]=input[c];double v=std::clamp(double(input[c]),-8.,8.);
        const double high=v-hpIn_[c]+hpPole_*hpOut_[c];hpIn_[c]=v;hpOut_[c]=tiny(high);v=high;
        for(auto& stage:low_[c]){stage=tiny(stage+lowAlpha_*(v-stage));v=stage;}
        if(decimationCount_+1==decimation_)analysis_[c][analysisWrite_]=float(v);
    }
    if(valid_<capacity_)++valid_;
    if(++decimationCount_==decimation_){decimationCount_=0;analysisWrite_=(analysisWrite_+1)%analysisCapacity;analysisCount_=std::min(analysisCapacity,analysisCount_+1);if(++hopCount_==hop_){hopCount_=0;analyze();}}
    if(controlPhase_>=1){controlPhase_-=1;for(std::size_t c=0;c<2;++c){const double correction=controller_[c].tick(measuredCents_[c],voiced_[c],confidence_[c]);targetRatio_[c]=std::exp2(std::clamp(correction,-1200.,1200.)/1200.);}}
    controlPhase_+=1000/rate_;
    mix_=toward(mix_,requested_.enabled?requested_.mix*.01:0,1./double(fadeFrames_));
    std::array<float,2> output{};
    for(std::size_t c=0;c<2;++c){
        ratio_[c]+=ratioAlpha_*(targetRatio_[c]-ratio_[c]);
        const double period=voiced_[c]?rate_/detectedHz_[c]:0,nominal=double(centre_)+(ratio_[c]-1)*double(grainHop_);
        auto& grains=grains_[c];
        for(std::size_t g=0;g<2;++g)if(grains[g].age>=2*grainHop_){const double other=grains[1-g].delay;grains[g]={period>0?other+std::round((nominal-other)/period)*period:nominal,0};}
        for(auto& grain:grains){const double remaining=double(2*grainHop_-grain.age),lo=2+std::max(0.,ratio_[c]-1)*remaining,hi=double(capacity_-4)-std::max(0.,1-ratio_[c])*remaining;
            if(period>0&&grain.delay<lo)grain.delay+=std::ceil((lo-grain.delay)/period)*period;
            if(period>0&&grain.delay>hi)grain.delay-=std::ceil((grain.delay-hi)/period)*period;
            grain.delay=std::clamp(grain.delay,lo,hi);
        }
        const double phase=double(grains[0].age)*512/double(grainHop_);const auto i=std::min<std::size_t>(1023,std::size_t(phase));const double weight=hann_[i]+(phase-double(i))*(hann_[i+1]-hann_[i]);
        const double dry=tap(c,double(centre_));
        const double legacy=weight*tap(c,grains[0].delay)+(1-weight)*tap(c,grains[1].delay);
        const double fundamental=voiced_[c]?detectedHz_[c]:0;
        const double wet=mapped_.empty()?legacy:mapped_.front().wet(c,input[c],legacy,fundamental,confidence_[c],controller_[c].trackedCents());
        const bool fullMappedWet = mix_ == 1 && !mapped_.empty() &&
            mapped_.front().blend[c] == 1;
        output[c] = mix_ == 0 ? float(dry) :
            (fullMappedWet ? audio(wet) : audio(dry + mix_ * (wet - dry)));
        for(auto& grain:grains){grain.delay+=1-ratio_[c];++grain.age;}
    }
    if(!mapped_.empty())mapped_.front().endInput();
    if(++write_==capacity_)write_=0;return output;
}
void TapeWarble2::process(float* left,float* right,std::size_t frames) noexcept {if(!left||!right||left==right || (nativeBlockProfile_==NativeBlockProfile::callbacks512 && frames>nativeBlockRemaining()))return;for(std::size_t i=0;i<frames;++i){const auto y=processSample(left[i],right[i]);left[i]=y[0];right[i]=y[1];}}
}
