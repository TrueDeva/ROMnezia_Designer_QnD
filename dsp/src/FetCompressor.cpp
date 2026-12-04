// SPDX-License-Identifier: MIT
#include "qnd/FetCompressor.h"
#include "../fet76/fetfixed/FidelityNativeHostAdapter.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace qnd::mitfx {
namespace {
float bound(float x,float lo,float hi,float fallback) noexcept {return std::isfinite(x)?std::clamp(x,lo,hi):fallback;}
std::array<float,20> controls(const FetCompressorParameters& p) noexcept {
    // QnD drive0..48 and trim-48..0 map to native normalized Input/Output.
    // Native ramps each span-24..+24 internally; their offsets cancel.
    // No I/O Link, external SC, matrix, Warp offset, Range limit or Listen.
    // Unexposed external gain[10] carries ONLY QnD's additional wet trim0..12.
    std::array<float,20> v{p.enabled?0.f:1.f,1,p.inputDb/48.f,
        (p.attack-1.f)/6.f,(p.release-1.f)/6.f,float(p.ratio)/4.f,
        (std::min(p.outputDb,0.f)+48.f)/48.f,0,p.mix,0,
        std::max(p.outputDb,0.f)/12.f,p.stereo==FetStereo::Linked?.5f:.25f,
        .5f,p.sidechainHz>0?1.f:0.f,0,.5f,.5f,1,0,0};
    if(p.sidechainHz>0) v[14]=std::max(std::nextafter(.1f,1.f),
        float(std::log(double(p.sidechainHz)/20.)/std::log(60.)/double(1.1111f)+double(.1f)));
    v[14]=std::min(v[14],1.f);return v;
}
// Keep the frozen native graph unchanged. QnD's positive Output range extends
// its wet output-ramp target before native Mix, Power and output clipping.
// At Output<=0 this is precisely the qualified FidelityGraph arithmetic.
struct QndGraph : fetfixed::FidelityGraph {
    // BasicCompressor exposes its graph's meter array. QnD uses the first two
    // lanes for channel reduction; reserve the final lane for cumulative rail
    // hits and leave the qualified native graph and its meters untouched.
    static constexpr std::size_t programRailMeter=6;
    std::array<double,7> meterValues{};

    void update(const std::array<float,20>& values) noexcept {
        fetfixed::FidelityGraph::update(values);
        if(values[10]>0.f) {
            const double extension=std::exp(double(values[10])*12.*.1151292546497023);
            for(auto& target:outGainTarget)target*=extension;
        }
    }
    void reset(double rate,const std::array<float,20>& values,const std::array<double,16>& bank) noexcept {
        fetfixed::FidelityGraph::reset(rate,values,bank);update(values);
        meterValues=fetfixed::FidelityGraph::meterValues;
    }
    fetfixed::StereoBlock process(const fetfixed::StereoBlock& main,const fetfixed::StereoBlock& external) noexcept {
        auto block=fetfixed::FidelityGraph::process(main,external);
        meterValues=fetfixed::FidelityGraph::meterValues;
        meterValues[programRailMeter]=static_cast<std::uint32_t>(program[0].servoClamps)
                                     +static_cast<std::uint32_t>(program[1].servoClamps);
        return block;
    }
};
using Engine=fetfixed::BasicCompressor<QndGraph,fetfixed::FidelityMainFilterCalibration>;
class Shell {
public:
    explicit Shell(const std::array<float,20>& values) noexcept:engine_(values){}
    bool prepare(fetstudy::LifecycleAction action,unsigned rate) noexcept {return engine_.prepare(action,rate);}
    bool prepared() const noexcept {return engine_.prepared();}
    unsigned requestedRate() const noexcept {return engine_.requestedRate();}
    bool notifyBatch(const fetfixed::ControlNotification* events,std::size_t count) noexcept {return engine_.notifyBatch(events,count);}
    const std::array<double,7>& meters() const noexcept {return engine_.meters();}
    FetOverload overloads() const noexcept {
        return {static_cast<std::uint32_t>(meters()[QndGraph::programRailMeter]),outputClamps_};
    }
    void process(const fetfixed::StereoBlock& main,const fetfixed::StereoBlock& external) noexcept {
        engine_.process(fetfixed::pluginInput(main),fetfixed::pluginInput(external));
    }

    fetfixed::StereoBlock pendingOutput() noexcept {
        // Match the exact end of the quadratic knee in the frozen wrapper.
        // The queue fetches each output quantum once for delivery.
        constexpr float hardCeilingStart=5.450257301330566f;
        auto block=engine_.pendingOutput();
        for(auto& frame:block)for(auto& value:frame) {
            const float magnitude=std::abs(static_cast<float>(value));
            outputClamps_+=!(magnitude<hardCeilingStart);
            value=fetfixed::pluginOutputSample(value);
        }
        return block;
    }
private:
    Engine engine_;
    std::uint32_t outputClamps_{};
};
using Host=fetfixed::BasicNativeControlQueueAdapter<Shell>;
}
struct FetCompressor::Impl {
    Host host;
    std::vector<float> interleaved;
    std::array<float,20> values;
    unsigned rate;
    bool initial=true;
    Impl(const FetCompressorParameters& p,unsigned r,std::size_t maximumBlock)
        :host(controls(p)),interleaved(2*maximumBlock),values(controls(p)),rate(r){}
};
FetCompressor::FetCompressor() noexcept=default;
FetCompressor::~FetCompressor()=default;
FetCompressorParameters FetCompressor::sanitize(FetCompressorParameters p) noexcept {
    p.inputDb=bound(p.inputDb,0,48,24);p.outputDb=bound(p.outputDb,-48,12,-24);
    p.attack=bound(p.attack,1,7,4);p.release=bound(p.release,1,7,4);p.mix=bound(p.mix,0,1,0);
    p.sidechainHz=bound(p.sidechainHz,0,1200,0);if(p.sidechainHz>0&&p.sidechainHz<20)p.sidechainHz=20;
    if(p.ratio<FetRatio::Four||p.ratio>FetRatio::All)p.ratio=FetRatio::Four;
    if(p.stereo!=FetStereo::Linked&&p.stereo!=FetStereo::Dual)p.stereo=FetStereo::Linked;
    return p;
}
bool FetCompressor::nativeRateSupported(double rate) noexcept {
    if(!std::isfinite(rate))return false;
    for(unsigned measured:{44100u,44101u,48000u,48001u,50000u,64000u,88200u,96000u,176400u,176401u,192000u})
        if(rate==double(measured))return true;
    return false;
}
std::size_t FetCompressor::latencySamples(double rate) noexcept {
    return nativeRateSupported(rate)?std::size_t(rate*.005)+32:0;
}
std::size_t FetCompressor::latencySamples() const noexcept {return impl_?latencySamples(impl_->rate):0;}
bool FetCompressor::prepare(double rate,std::size_t maximumBlock) noexcept {
    if(!nativeRateSupported(rate)||maximumBlock==0||maximumBlock>maximumBlockFrames)return false;
    try {
        auto next=std::make_unique<Impl>(parameters_,unsigned(rate),maximumBlock);
        if(!next->host.prepare(fetstudy::LifecycleAction::initial,unsigned(rate)))return false;
        impl_=std::move(next);displayed_={};reduction_=0;lastOverload_={};return true;
    }catch(...){return false;}
}
void FetCompressor::setParameters(const FetCompressorParameters& p) noexcept {
    parameters_=sanitize(p);if(impl_)impl_->values=controls(parameters_);
}
void FetCompressor::reset() noexcept {
    if(impl_){impl_->host=Host(impl_->values);impl_->host.prepare(fetstudy::LifecycleAction::initial,impl_->rate);impl_->initial=true;}
    displayed_={};reduction_=0;lastOverload_={};
}
bool FetCompressor::process(float* left,float* right,std::size_t frames) noexcept {
    lastOverload_={};
    if(frames==0)return true;
    if(!impl_||!left||!right||left==right||frames>impl_->interleaved.size()/2)return false;
    auto* io=impl_->interleaved.data();
    for(std::size_t i=0;i<frames;++i){io[2*i]=std::isfinite(left[i])?left[i]:0;io[2*i+1]=std::isfinite(right[i])?right[i]:0;}
    const auto before=impl_->host.core().overloads();
    if(!impl_->host.process(io,nullptr,io,frames,impl_->values,impl_->initial?0xfffffu:0u))return false;
    const auto after=impl_->host.core().overloads();
    lastOverload_={after.circuitClamps-before.circuitClamps,after.outputClamps-before.outputClamps};
    impl_->initial=false;
    for(std::size_t i=0;i<frames;++i){left[i]=io[2*i];right[i]=io[2*i+1];}
    if(impl_->host.framesProcessed()<32){displayed_={};reduction_=0;return true;}
    const auto& m=impl_->host.core().meters();
    for(unsigned ch=0;ch<2;++ch)displayed_[ch]=-20.*std::log10(std::clamp(m[ch],1.e-10,1.));
    reduction_=std::max(displayed_[0],displayed_[1]);return true;
}
std::array<float,2> FetCompressor::processSample(float left,float right) noexcept {
    if(!impl_)return {std::isfinite(left)?left:0,std::isfinite(right)?right:0};
    process(&left,&right,1);return {left,right};
}
}
