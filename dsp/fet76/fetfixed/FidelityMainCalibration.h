// SPDX-License-Identifier: MIT
#pragma once
#include "FixedCompressor.h"

namespace fetfixed {
// Additional rate-specific measured numeric facts; no native code included.
// Source receipt SHA256: c2b2272a7713ca1b90720662b4303c39c2d6e9579bf5dd521e6052fdf286a402
inline constexpr std::array<double,16> fidelityMain48001{
    0x1.04a39fcb494d1p+0, -0x1.f01916262e31cp-1, -0x1.2b20ed1de9c8cp-6, -0x1.e9999ef584167p-1, -0x1.a44fc0c1b3dc8p-7, 0x1.a74bbc5781d8bp-1, 0x1.bb6d695bab8adp-4, -0x1.0a34b3e845afbp-4, 0x1.ffdb6b619109cp-1, -0x1.ffdb6b6190cf3p+0, 0x1.ffdb6b619094ap-1, -0x1.ffdb681c3eaa6p+0, 0x1.ffb6dac80bde4p-1, 0x1.ffba64468b02ap-1, -0x1.ffba64468b02ap-1, -0x1.ff74ce6ec0d48p-1
};
inline constexpr std::array<double,16> fidelityMain64000{
    0x1.0418edb276828p+0, -0x1.0cdeb42664071p+0, 0x1.c91e90cec6c27p-5, -0x1.0a4441a828a28p+0, 0x1.f8edf7562a805p-5, 0x1.7fcf379e4c2ebp-1, 0x1.92102440d58a4p-4, -0x1.37bb0f66647f9p-3, 0x1.ffe49684a7143p-1, -0x1.ffe49046447bfp+0, 0x1.ffe48a07e1e3cp-1, -0x1.ffe48e6f38d75p+0, 0x1.ffc922cf5d3e9p-1, 0x1.ffcbc9b4760e1p-1, -0x1.ffcbc9b4760e1p-1, -0x1.ff9796b80205fp-1
};
inline constexpr std::array<double,16> fidelityMain176401{
    0x1.02101e9369f5bp+0, -0x1.6d47deb6b13e6p+0, 0x1.b1c105b1883c1p-2, -0x1.6c8f84451c03dp+0, 0x1.b7201638db28cp-2, 0x1.b1db674e9278bp-2, 0x1.a59e789a5ba91p-5, -0x1.0cb864cf11091p-1, 0x1.fff60f70b5b3ap-1, -0x1.fff60ba4e16c6p+0, 0x1.fff607d90d253p-1, -0x1.fff60b66de3eep+0, 0x1.ffec1795f68d4p-1, 0x1.ffed0dbab753cp-1, -0x1.ffed0dbab753cp-1, -0x1.ffda1be4f6945p-1
};
struct FidelityMainFilterCalibration {
    static const std::array<double,16>* find(unsigned rate) noexcept {
        if(const auto* original=MeasuredMainFilterCalibration::find(rate))return original;
        switch(rate){
        case 48001:return &fidelityMain48001;
        case 64000:return &fidelityMain64000;
        case 176401:return &fidelityMain176401;
        default:return nullptr;
        }
    }
};
}
