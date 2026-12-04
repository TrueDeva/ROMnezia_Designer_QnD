// SPDX-License-Identifier: MIT
#pragma once
#include "FixedGain.h"
#include "../qnd/LifecycleCompressor.h"
#include "../qnd/MainFilterCalibration.h"
#include <type_traits>

namespace fetfixed {
using fetstudy::StereoBlock;
struct ControlNotification {unsigned index{};float value{};};

// Value-owned graph: no allocation, owning pointers, callbacks, locks or I/O.
// Reference headers provide the independently authored scalar/filter equations;
// their dynamically owned graph classes are declarations only, never members.
struct Dynamics {
    std::array<fetstudy::DetectorState,2> detector;
    fetstudy::DetectorParameters detectorParameters;
    fetstudy::EnvelopeState envelope;
    fetstudy::EnvelopeCoefficients envelopeCoefficients;
    GainState gain;fetstudy::GainParameters gainParameters;
    std::array<double,2> previousGain{};bool linked{};
    void reset() noexcept {
        for(auto& f:detector){f.feedback=0.;f.pre.z1=f.pre.z2=0.;f.middle.z=0.;f.post.z1=f.post.z2=0.;}
        envelope={};gain.reset(gainParameters);previousGain.fill(1.0);
    }
    std::array<double,2> step(const std::array<double,2>& input) noexcept {
        std::array<double,2> target;
        for(unsigned ch=0;ch<2;++ch)target[ch]=detector[ch].step(input[ch],previousGain[ch],detectorParameters);
        if(linked)target[0]=target[1]=std::max(target[0],target[1]);
        envelope.step(target,envelopeCoefficients);gain.step(envelope.fast,envelope.slow,gainParameters);
        previousGain=gain.gain;return previousGain;
    }
};

struct LegacySidechainEq {
    static std::array<double,3> highpass(float panel,bool enabled,double rate) noexcept {return fetstudy::designSidechainHp(panel,enabled,rate);}
    static std::array<double,5> bell(double frequency,double q,double db,double rate) noexcept {return fetstudy::designEqBell(frequency,q,db,rate);}
    static std::array<double,3> lowpass(double frequency,double rate) noexcept {return fetstudy::designEqLowpass(frequency,rate);}
    static std::array<double,3> outputHighpass(double,const std::array<double,16>& bank) noexcept {return {bank[13],bank[14],bank[15]};}
};
template<class EqDesign=LegacySidechainEq>
struct BasicGraph {
    std::array<float,20> controls{};
    double sampleRate=48000;unsigned programLatency=240;
    Dynamics dynamics;
    std::array<fetstudy::ProgramCircuit,2> program;
    std::array<fetstudy::OutputCircuit,2> output;
    std::array<fetstudy::GainRampState,2> inputGain,outputGain;
    fetstudy::MatrixState inputMatrix,outputMatrix,listenMatrix,externalMatrix;
    fetstudy::StereoDelay<4096> detectorDelay;
    fetstudy::StereoDelay<1024> programDelay,dryDelay,listenDelay;
    fetstudy::BlendState mix,listen;
    fetstudy::ControlRouting routing{};
    std::array<double,13> outputParameters{};
    fetstudy::SidechainHp hp,lowpass;fetstudy::StereoEqBell bell;
    std::array<double,7> meterValues{};
    double minimumGain{},powerWeight=1.;bool powerFirst=true,dynamicsFirst=true;
    // Targets are pure functions of controls; cache them outside the sample loop.
    fetstudy::MatrixParameters inParameters{},outParameters{},monitorParameters{},externalParameters{};
    std::array<double,2> inGainTarget{},outGainTarget{};

    void update(const std::array<float,20>& values) noexcept {
        controls=values;routing=fetstudy::routeControl(controls[12],controls[11],sampleRate);
        const auto c=fetstudy::calibrateControl(controls[3],controls[4],controls[5],controls[11],sampleRate,routing.maximumWindow);
        dynamics.envelopeCoefficients=c.envelope;dynamics.gainParameters=c.gain;dynamics.detectorParameters=c.detector;dynamics.linked=routing.linked;
        minimumGain=fetstudy::rangeFloor(controls[18]);
        const bool enabled=controls[13]>=.5f;hp.target=EqDesign::highpass(controls[14],enabled,sampleRate);
        if(enabled){const double db=fetstudy::eqBellDecibels(controls[16]);bell.target=EqDesign::bell(fetstudy::eqBellFrequency(controls[15]),.5*std::exp(.1151292546497023*std::abs(db)),db,sampleRate);}
        else bell.target={1,0,0,0,0};
        lowpass.target=enabled&&controls[17]*1.1111f<1.0f?EqDesign::lowpass(fetstudy::eqLpFrequency(controls[17]),sampleRate):std::array<double,3>{1,0,0};
        inParameters=fetstudy::matrixParameters(0x10,controls[11],controls[10]);
        outParameters=fetstudy::matrixParameters(0x70,controls[11],controls[10]);
        monitorParameters=fetstudy::matrixParameters(0xd8,controls[11],controls[10]);
        externalParameters=fetstudy::matrixParameters(0x40,controls[11],controls[10]);
        for(unsigned ch=0;ch<2;++ch){
            inGainTarget[ch]=fetstudy::gainRampTarget(false,ch,controls[11],controls[2]);
            outGainTarget[ch]=fetstudy::gainRampTarget(true,ch,controls[11],controls[6]);
        }
    }
    void reset(double rate,const std::array<float,20>& values,const std::array<double,16>& bank) noexcept {
        *this=BasicGraph{};sampleRate=rate;programLatency=unsigned(rate*.005);
        const auto outputBank=EqDesign::outputHighpass(rate,bank);
        for(unsigned ch=0;ch<2;++ch){auto& d=dynamics.detector[ch];
            d.pre={bank[0],bank[1],bank[2],bank[3],bank[4],0,0};d.middle={bank[5],bank[6],bank[7],0};
            d.post={bank[8],bank[9],bank[10],bank[11],bank[12],0,0};program[ch].state=d;
            output[ch].highpass={outputBank[0],outputBank[1],outputBank[2],0};
        }
        outputParameters=fetstudy::outputCircuitParameters(rate);update(values);dynamics.reset();
    }
    StereoBlock processCore(const StereoBlock& input,const StereoBlock& external) noexcept {
        StereoBlock gained{},detected{},programmed{},sidechain{};
        for(unsigned i=0;i<32;++i){
            gained[i]=fetstudy::processMatrix(input[i],inputMatrix,inParameters);
            for(unsigned ch=0;ch<2;++ch)meterValues[2+ch]=std::max(meterValues[2+ch],std::abs(gained[i][ch]));
        }
        for(unsigned ch=0;ch<2;++ch){
            std::array<double,32> x{};for(unsigned i=0;i<32;++i)x[i]=gained[i][ch];
            const auto y=fetstudy::processGainRamp(x,inputGain[ch],inGainTarget[ch]);
            for(unsigned i=0;i<32;++i)gained[i][ch]=y[i];
        }
        for(unsigned i=0;i<32;++i){
            const auto ext=fetstudy::processMatrix(external[i],externalMatrix,externalParameters);
            const auto selected=controls[9]>=.5f?ext:gained[i];
            sidechain[i]=lowpass.step(bell.step(hp.step(selected)));
            auto sc=sidechain[i];if(routing.reversed)std::swap(sc[0],sc[1]);
            detected[i]=detectorDelay.step(sc,routing.delaySamples);
            const auto rawGain=dynamics.step(detected[i]);
            const auto gain=fetstudy::limitProgramGain(rawGain,minimumGain);
            for(unsigned ch=0;ch<2;++ch)meterValues[ch]=std::min(meterValues[ch],gain[ch]);
            const auto delayed=programDelay.step(gained[i],programLatency);
            for(unsigned ch=0;ch<2;++ch)programmed[i][ch]=program[ch].step(delayed[ch]*gain[ch],dynamics.detectorParameters);
        }
        for(unsigned ch=0;ch<2;++ch){
            std::array<double,32> x{};for(unsigned i=0;i<32;++i)x[i]=programmed[i][ch];
            const auto y=fetstudy::processGainRamp(x,outputGain[ch],outGainTarget[ch]);
            for(unsigned i=0;i<32;++i)programmed[i][ch]=output[ch].step(y[i],outputParameters);
        }
        StereoBlock result{};
        for(unsigned i=0;i<32;++i){
            const auto wet=fetstudy::processMatrix(programmed[i],outputMatrix,outParameters),dry=dryDelay.step(input[i],programLatency);
            const auto blended=mix.step(wet,dry,controls[8]);
            for(unsigned ch=0;ch<2;++ch)meterValues[4+ch]=std::max(meterValues[4+ch],std::abs(blended[ch]));
            const auto tap=fetstudy::processMatrix(sidechain[i],listenMatrix,monitorParameters),delayed=listenDelay.step(tap,programLatency);
            result[i]=listen.step(delayed,blended,controls[19]>=.5f?1.0:0.0);
        }
        return result;
    }
    StereoBlock process(const StereoBlock& input,const StereoBlock& external) noexcept {
        meterValues={1,1,0,0,0,0,0};
        const double target=controls[1]>.5f?1.:0.;
        if(powerFirst){powerWeight=target;powerFirst=false;}
        StereoBlock core{},dry{};const unsigned oldHead=dryDelay.head;
        const bool wet=target!=0||powerWeight>0;
        if(wet){
            if(dynamicsFirst){dynamics.reset();dynamicsFirst=false;}
            core=processCore(input,external);
            for(unsigned i=0;i<32;++i)for(unsigned ch=0;ch<2;++ch)dry[i][ch]=dryDelay.memory[ch][(oldHead+1024-programLatency+i)&1023];
        }else{
            for(unsigned i=0;i<32;++i){
                dry[i]=dryDelay.step(input[i],programLatency);
                for(unsigned ch=0;ch<2;++ch)meterValues[2+ch]=std::max(meterValues[2+ch],std::abs(dry[i][ch]));
            }
            meterValues[4]=meterValues[2];meterValues[5]=meterValues[3];
        }
        StereoBlock result{};
        for(unsigned i=0;i<32;++i){
            for(unsigned ch=0;ch<2;++ch)result[i][ch]=(1.0-powerWeight)*dry[i][ch]+powerWeight*core[i][ch];
            powerWeight+=(target-powerWeight)*.001;
        }
        if(powerWeight<.0001)powerWeight=0;
        meterValues[6]=double(1.f-std::min(float(meterValues[0]),float(meterValues[1])));
        return result;
    }
};

using Graph=BasicGraph<>;

struct MeasuredMainFilterCalibration {
    static const std::array<double,16>* find(unsigned rate) noexcept {
        switch(rate){
        case 44100:case 44101:case 48000:case 50000:case 88200:case 96000:case 176400:case 192000:
            return &fetstudy::calibratedMainFilterBank(rate);
        default:return nullptr;
        }
    }
};

// Own one instance per stream. All state is inline and copies are independent,
// but copying the large value is outside the per-block audio path. Valid prepare,
// update and process calls allocate/deallocate no memory and perform no I/O.
// Configuration must be finite normalized floats; samples must be finite and
// float32-representable. Event timing is at32-frame boundaries, as in the oracle.
template<class GraphType=Graph,class MainFilters=MeasuredMainFilterCalibration>
class BasicCompressor {
    fetstudy::WrapperControls controls_;
    fetstudy::HostRatePolicy policy_;
    GraphType graph_;
    StereoBlock delayed_{};
    unsigned requestedRate_{};bool active_{};
    static bool valid(const std::array<float,20>& v) noexcept {
        for(float x:v)if(!std::isfinite(x)||x<0||x>1)return false;
        return true;
    }
    static const std::array<double,16>* bank(unsigned rate) noexcept {
        return MainFilters::find(rate);
    }
public:
    explicit BasicCompressor(const std::array<float,20>& values) noexcept:controls_(values){}
    // Failure is transactional. Invalid constructor controls can be corrected by
    // a valid update before initial prepare. No exception object is constructed.
    bool prepare(fetstudy::LifecycleAction action,unsigned requested) noexcept {
        if(unsigned(action)>unsigned(fetstudy::LifecycleAction::resetPrepare)||requested<1||requested>768000||!valid(controls_.host))return false;
        if(action==fetstudy::LifecycleAction::initial?active_:!active_)return false;
        if(action==fetstudy::LifecycleAction::reset)return requested==requestedRate_;
        const bool setup=action==fetstudy::LifecycleAction::releasePrepare||!active_||requested!=requestedRate_;
        if(setup){
            auto next=policy_;const auto transition=next.prepare(requested);
            const auto* calibration=bank(next.actualRate);if(!calibration)return false;
            if(!active_||transition.engineUpdated)graph_.reset(next.actualRate,controls_.engine(),*calibration);
            policy_=next;delayed_={};requestedRate_=requested;active_=true;
        }
        return true;
    }
    bool update(const std::array<float,20>& values) noexcept {
        if(!valid(values))return false;
        // A rejected initial configuration has no valid linked-edit history.
        // Reinitialize it rather than subtracting a possibly NaN old Input.
        if(valid(controls_.host))controls_.update(values);
        else controls_=fetstudy::WrapperControls(values);
        if(active_)graph_.update(controls_.engine());return true;
    }
    // Explicit host notifications differ from changed-value snapshots: sending
    // Output again restores that value after linked Input compensation, even
    // when its normalized host value is unchanged. Preserve update() semantics.
    bool notify(const std::array<float,20>& values,std::uint32_t notified) noexcept {
        if(notified&~std::uint32_t(0xfffff))return false;
        if(!update(values))return false;
        if(notified&(std::uint32_t(1)<<6)){
            controls_.processorOutput=values[6];
            if(active_)graph_.update(controls_.engine());
        }
        return true;
    }
    // Preserve ordered linked edits, then calculate the final DSP targets once.
    // Target calculation has no audio/state step between these notifications.
    bool notifyBatch(const ControlNotification* events,std::size_t count) noexcept {
        if(count==0)return true;
        if(!events||count>1024||!valid(controls_.host))return false;
        for(std::size_t i=0;i<count;++i)
            if(events[i].index>=20||!std::isfinite(events[i].value)||events[i].value<0.f||events[i].value>1.f)return false;
        for(std::size_t i=0;i<count;++i){
            auto values=controls_.host;values[events[i].index]=events[i].value;
            controls_.update(values);
            if(events[i].index==6)controls_.processorOutput=events[i].value;
        }
        if(active_)graph_.update(controls_.engine());return true;
    }
    StereoBlock process(const StereoBlock& main,const StereoBlock& external) noexcept {
        if(!active_)return {};
        const auto current=graph_.process(main,external);const auto result=pendingOutput();delayed_=current;return result;
    }
    StereoBlock pendingOutput() const noexcept {return active_&&policy_.outputEnabled?delayed_:StereoBlock{};}
    const std::array<double,7>& meters() const noexcept {return graph_.meterValues;}
    unsigned effectiveRate() const noexcept {return policy_.actualRate;}
    bool outputEnabled() const noexcept {return active_&&policy_.outputEnabled;}
    bool prepared() const noexcept {return active_;}
    unsigned requestedRate() const noexcept {return requestedRate_;}
};
using Compressor=BasicCompressor<>;
static_assert(std::is_trivially_copyable_v<MaximumQueue>);
static_assert(std::is_trivially_copyable_v<Graph>);
static_assert(std::is_trivially_copyable_v<Compressor>);
}
