// SPDX-License-Identifier: MIT
#pragma once
#include "FidelityEqDesign.h"
#include "FidelityHighpassDesign.h"
#include "FidelityBellDesign.h"
#include "FidelityMainCalibration.h"
#include "PluginOutput.h"
#include "StreamAdapter.h"

namespace fetfixed {
struct FidelitySidechainEq {
    static std::array<double,3> highpass(float panel,bool enabled,double rate) noexcept {
        return enabled&&panel>.1f?fidelityHighpass(fetstudy::sidechainHpFrequency(panel),rate):std::array<double,3>{1,0,0};
    }
    static std::array<double,5> bell(double frequency,double q,double db,double rate) noexcept {return fidelityBell(frequency,q,db,rate);}
    static std::array<double,3> lowpass(double frequency,double rate) noexcept {return fidelityLowpass(frequency,rate);}
    static std::array<double,3> outputHighpass(double rate,const std::array<double,16>&) noexcept {return fidelityHighpass(8.11728,rate);}
};
using FidelityGraph=BasicGraph<FidelitySidechainEq>;
using FidelityEngine=BasicCompressor<FidelityGraph,FidelityMainFilterCalibration>;
// Complete opt-in stereo float32 reference path: independent EQ equations,
// calibrated main filters, native float/subnormal/output clip boundaries,
// rate/lifecycle policy and the existing32-frame scheduling contract.
// Library calls preserve the host's FP mode; qualify strict nearest rounding.
using FidelityCompressor=BasicPluginCompressor<FidelityEngine>;
using FidelityStreamAdapter=BasicStreamAdapter<FidelityCompressor>;
static_assert(std::is_trivially_copyable_v<FidelityCompressor>);
static_assert(std::is_trivially_copyable_v<FidelityStreamAdapter>);
static_assert(sizeof(FidelityCompressor)==sizeof(PluginCompressor));
static_assert(sizeof(FidelityStreamAdapter)==sizeof(StreamAdapter));
}
