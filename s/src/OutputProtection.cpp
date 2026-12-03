#include "OutputProtection.h"
#include <algorithm>
#include <cmath>
namespace qnd {
void OutputProtection::prepare(double rate,int maximumBlock,bool enabled,float thresholdDb) {
    oversampling_.initProcessing((size_t)maximumBlock);
    delay_=4*int(std::ceil(rate*.004)); // four ms; integral host-sample latency
    latency_=delay_/4+(int)std::lround(oversampling_.getLatencyInSamples());
    left_.resize((size_t)delay_+1);right_.resize(left_.size());
    maxValues_.resize(left_.size()+1);maxPositions_.resize(maxValues_.size());
    release_=std::exp(-1.f/float(rate*4*.090));
    attack_=std::exp(-1.f/float(rate*4*.0002));
    limitingPresence_.reset(rate*4,.020);targetEnabled_=enabled;
    boostDb_.reset(rate*4,.020);boostDb_.setCurrentAndTargetValue(-2.f-(std::isfinite(thresholdDb)?std::clamp(thresholdDb,-24.f,-2.f):-2.f));
    reset();
}
void OutputProtection::reset() noexcept {
    std::fill(left_.begin(),left_.end(),0);std::fill(right_.begin(),right_.end(),0);
    oversampling_.reset();read_=head_=tail_=0;position_=0;gain_=reduction_=liveReduction_=1;peak_=0;
    limitingPresence_.setCurrentAndTargetValue(targetEnabled_?1.f:0.f);
    boostDb_.setCurrentAndTargetValue(boostDb_.getTargetValue());
}
void OutputProtection::process(float* left,float* right,int count) noexcept {
    // Sanitize before the oversampling filters, whose history must never
    // receive NaN/Inf from a failing upstream renderer or effect.
    for(int i=0;i<count;++i) {
        if(!std::isfinite(left[i]))left[i]=0;
        if(!std::isfinite(right[i]))right[i]=0;
    }
    float* channels[]{left,right};
    juce::dsp::AudioBlock<float> block(channels,2,(size_t)count);
    auto up=oversampling_.processSamplesUp(block);
    auto* l=up.getChannelPointer(0);auto* r=up.getChannelPointer(1);
    const size_t queueSize=maxValues_.size();
    float minimumGain=1;
    constexpr float ceiling=0.7943282347f; // -2 dBFS at 4x, true-peak reserve
    for(size_t i=0;i<up.getNumSamples();++i,++position_) {
        float a=std::isfinite(l[i])?l[i]:0,b=std::isfinite(r[i])?r[i]:0;
        const float peak=std::max(std::abs(a),std::abs(b));
        while(head_!=tail_ && maxPositions_[head_]+(uint64_t)delay_<position_)
            head_=(head_+1)%queueSize;
        while(head_!=tail_) {
            const auto last=(tail_+queueSize-1)%queueSize;
            if(maxValues_[last]>peak)break;
            tail_=last;
        }
        maxValues_[tail_]=peak;maxPositions_[tail_]=position_;tail_=(tail_+1)%queueSize;
        const float desired=std::min(1.f,ceiling/std::max(1.e-15f,maxValues_[head_]));
        const float coefficient=desired<gain_?attack_:release_;
        gain_=desired+(gain_-desired)*coefficient;
        left_[read_]=a;right_[read_]=b;
        read_=(read_+1)%left_.size();
        a=left_[read_];b=right_[read_];
        // Last-resort gain bound for discontinuities/non-finite upstream input;
        // this scales both channels together, never clips either waveform.
        const float safe=std::min(gain_,ceiling/std::max(1.e-15f,std::max(std::abs(a),std::abs(b))));
        l[i]=a*safe;r[i]=b*safe;minimumGain=std::min(minimumGain,safe);
        liveReduction_=safe;
    }
    oversampling_.processSamplesDown(block);
    peak_=0;
    for(int i=0;i<count;++i)peak_=std::max({peak_,std::abs(left[i]),std::abs(right[i])});
    reduction_=minimumGain;
}
void OutputProtection::process(float* left,float* right,int count,bool enabled) noexcept {
    process(left,right,count,enabled,-2.f-boostDb_.getTargetValue());
}
void OutputProtection::process(float* left,float* right,int count,bool enabled,float thresholdDb) noexcept {
    targetEnabled_=enabled;limitingPresence_.setTargetValue(enabled?1.f:0.f);
    boostDb_.setTargetValue(-2.f-(std::isfinite(thresholdDb)?std::clamp(thresholdDb,-24.f,-2.f):-2.f));
    // Preserve the original processing loop for the normal settled-On path.
    if(!limitingPresence_.isSmoothing()&&limitingPresence_.getCurrentValue()==1.f&&!boostDb_.isSmoothing()&&boostDb_.getCurrentValue()==0.f) {
        process(left,right,count);return;
    }
    processWithBypass(left,right,count);
}
void OutputProtection::processWithBypass(float* left,float* right,int count) noexcept {
    // Sanitize before the oversampling filters, whose history must never
    // receive NaN/Inf from a failing upstream renderer or effect.
    for(int i=0;i<count;++i) {
        if(!std::isfinite(left[i]))left[i]=0;
        if(!std::isfinite(right[i]))right[i]=0;
    }
    float* channels[]{left,right};
    juce::dsp::AudioBlock<float> block(channels,2,(size_t)count);
    auto up=oversampling_.processSamplesUp(block);
    auto* l=up.getChannelPointer(0);auto* r=up.getChannelPointer(1);
    const size_t queueSize=maxValues_.size();
    float minimumGain=1;
    constexpr float ceiling=0.7943282347f; // -2 dBFS at 4x, true-peak reserve
    const float targetBoost=boostDb_.getTargetValue();
    const float steadyMakeup=targetBoost==0.f?1.f:std::pow(10.f,targetBoost*.05f);
    for(size_t i=0;i<up.getNumSamples();++i,++position_) {
        const float db=boostDb_.isSmoothing()?boostDb_.getNextValue():targetBoost;
        const float makeup=boostDb_.isSmoothing()?(db==0.f?1.f:std::pow(10.f,db*.05f)):steadyMakeup;
        const float threshold=ceiling/makeup;
        float a=std::isfinite(l[i])?l[i]:0,b=std::isfinite(r[i])?r[i]:0;
        const float peak=std::max(std::abs(a),std::abs(b));
        while(head_!=tail_ && maxPositions_[head_]+(uint64_t)delay_<position_)
            head_=(head_+1)%queueSize;
        while(head_!=tail_) {
            const auto last=(tail_+queueSize-1)%queueSize;
            if(maxValues_[last]>peak)break;
            tail_=last;
        }
        maxValues_[tail_]=peak;maxPositions_[tail_]=position_;tail_=(tail_+1)%queueSize;
        const float desired=std::min(1.f,threshold/std::max(1.e-15f,maxValues_[head_]));
        const float coefficient=desired<gain_?attack_:release_;
        gain_=desired+(gain_-desired)*coefficient;
        left_[read_]=a;right_[read_]=b;
        read_=(read_+1)%left_.size();
        a=left_[read_];b=right_[read_];
        // Last-resort gain bound for discontinuities/non-finite upstream input;
        // this scales both channels together, never clips either waveform.
        const float safe=std::min(gain_,threshold/std::max(1.e-15f,std::max(std::abs(a),std::abs(b))));
        // Keep the same filters, lookahead and detector history during bypass.
        // The settled enabled branch retains the original PCM arithmetic.
        const float presence=limitingPresence_.getNextValue();
        const float processed=makeup*safe;
        const float applied=presence>=1.f?processed:presence<=0.f?1.f:1.f+presence*(processed-1.f);
        const float unlimited=1.f+presence*(makeup-1.f);
        const float attenuation=presence>=1.f?safe:presence<=0.f?1.f:std::clamp(applied/unlimited,0.f,1.f);
        l[i]=a*applied;r[i]=b*applied;minimumGain=std::min(minimumGain,attenuation);
        liveReduction_=attenuation;
    }
    oversampling_.processSamplesDown(block);
    peak_=0;
    for(int i=0;i<count;++i)peak_=std::max({peak_,std::abs(left[i]),std::abs(right[i])});
    reduction_=minimumGain;
}
float OutputProtection::reductionDb() const noexcept {return -20.f*std::log10(std::max(1.e-9f,reduction_));}
float OutputProtection::liveReductionDb() const noexcept {return -20.f*std::log10(std::max(1.e-9f,liveReduction_));}
}
