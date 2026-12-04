// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <stdexcept>

namespace fetstudy {
template<unsigned Capacity> struct StereoDelay {
    static_assert(Capacity>0&&(Capacity&(Capacity-1))==0);
    std::array<std::array<double,Capacity>,2> memory{};unsigned head{};
    std::array<double,2> step(std::array<double,2> input,unsigned delay) {
        if(delay>=Capacity)throw std::runtime_error("Delay capacity");
        std::array<double,2> output{};const unsigned read=(head+Capacity-delay)&(Capacity-1);
        for(unsigned ch=0;ch<2;++ch){memory[ch][head]=input[ch];output[ch]=memory[ch][read];}
        head=(head+1)&(Capacity-1);return output;
    }
};
struct BlendState {
    double weight=1.0;bool first=true;
    std::array<double,2> step(std::array<double,2> a,std::array<double,2> b,double target,double alpha=.0025) {
        if(first){weight=target;first=false;}
        weight+=(target-weight)*alpha;
        return {weight*a[0]+(1.0-weight)*b[0],weight*a[1]+(1.0-weight)*b[1]};
    }
};
}
