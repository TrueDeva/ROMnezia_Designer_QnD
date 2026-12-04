// SPDX-License-Identifier: MIT
#pragma once
#include "FixedCompressor.h"

namespace fetfixed {
// The native VST float callback flushes subnormal operands/results. Express
// that boundary policy explicitly; never modify the host's floating-point mode.
inline double pluginInputSample(double input) noexcept {
    const float value=static_cast<float>(input);
    return std::abs(value)<std::numeric_limits<float>::min()?std::copysign(0.0f,value):value;
}
inline StereoBlock pluginInput(StereoBlock block) noexcept {
    for(auto& frame:block)for(auto& value:frame)value=pluginInputSample(value);
    return block;
}
// Independently expressed piecewise quadratic, qualified against the installed
// Arturia 1.7.1.6566 VST3 float output. The numeric coefficients are measured
// facts; provenance and dry/bypass controls live in wrapper-output-map-20261113.
// This belongs outside the FET engine: Mix, Listen, Power and Bypass precede it.
inline double pluginOutputSample(double input) noexcept {
    const float value=static_cast<float>(input);
    const float magnitude=std::abs(value);
    if(magnitude!=0&&magnitude<std::numeric_limits<float>::min())return std::copysign(0.0f,value);
    constexpr float knee=2.5118863582611084f;
    constexpr float end=5.450257301330566f;
    constexpr float ceiling=3.981071710586548f;
    if(magnitude<=knee)return input;
    constexpr float quadratic=.17016233503818512f;
    constexpr float linear=1.8548568487167358f;
    constexpr float offset=1.073651671409607f;
    const float shaped=magnitude<end?(linear-quadratic*magnitude)*magnitude-offset:ceiling;
    return std::copysign(shaped,value);
}
inline StereoBlock pluginOutput(StereoBlock block) noexcept {
    for(auto& frame:block)for(auto& value:frame)value=pluginOutputSample(value);
    return block;
}

// Value-owned optional software-reference shell. The qualified engine and its
// pre-wrapper meters remain unchanged; use this entry point for full VST parity.
template<class Core=Compressor>
class BasicPluginCompressor {
    Core core_;
public:
    explicit BasicPluginCompressor(const std::array<float,20>& values) noexcept:core_(values){}
    bool prepare(fetstudy::LifecycleAction action,unsigned rate) noexcept{return core_.prepare(action,rate);}
    bool update(const std::array<float,20>& values) noexcept{return core_.update(values);}
    bool notify(const std::array<float,20>& values,std::uint32_t notified) noexcept{return core_.notify(values,notified);}
    bool notifyBatch(const ControlNotification* events,std::size_t count) noexcept{return core_.notifyBatch(events,count);}
    StereoBlock process(const StereoBlock& main,const StereoBlock& external) noexcept{return pluginOutput(core_.process(pluginInput(main),pluginInput(external)));}
    StereoBlock pendingOutput()const noexcept{return pluginOutput(core_.pendingOutput());}
    const std::array<double,7>& meters()const noexcept{return core_.meters();}
    unsigned effectiveRate()const noexcept{return core_.effectiveRate();}
    unsigned requestedRate()const noexcept{return core_.requestedRate();}
    bool outputEnabled()const noexcept{return core_.outputEnabled();}
    bool prepared()const noexcept{return core_.prepared();}
};
using PluginCompressor=BasicPluginCompressor<>;
static_assert(std::is_trivially_copyable_v<PluginCompressor>);
static_assert(sizeof(PluginCompressor)==sizeof(Compressor));
}
