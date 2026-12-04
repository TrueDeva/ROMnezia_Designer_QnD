// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
namespace fetstudy {
// Host readback and processor Output diverge after a linked Input edit.
// A block applies Input, then explicit Output, then I/O Link changes.
struct WrapperControls {
    std::array<float,20> host;float processorOutput;
    explicit WrapperControls(const std::array<float,20>& values):host(values),processorOutput(values[6]){}
    std::array<float,20> engine() const {
        auto values=host;values[0]=0;values[1]=host[0]>=.5f?0.f:(host[1]>=.5f?1.f:0.f);values[6]=processorOutput;return values;
    }
    void update(const std::array<float,20>& values) {
        if(values[2]!=host[2]&&host[7]>=.5f)processorOutput=std::clamp(processorOutput-(values[2]-host[2]),0.f,1.f);
        if(values[6]!=host[6])processorOutput=values[6];
        host=values;
    }
};
}
