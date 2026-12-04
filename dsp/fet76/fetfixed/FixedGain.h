// SPDX-License-Identifier: MIT
#pragma once
#include "../qnd/GainControl.h"
#include <cstdint>

namespace fetfixed {
// Fixed monotonic candidate queue, with newest-wins tie semantics. Expiration
// is applied at every current window size: a later expansion cannot restore an
// observation already removed by a smaller window.
struct MaximumQueue {
    struct Candidate { double value{};std::uint64_t tick{}; };
    static constexpr unsigned capacity=1024;
    std::array<Candidate,capacity> candidates{};
    unsigned head{},size{};std::uint64_t tick{};
    void clear() noexcept {head=size=0;tick=0;}
    double push(double value,unsigned window) noexcept {
        while(size&&tick-candidates[head].tick>=window){head=(head+1)&(capacity-1);--size;}
        while(size){
            const unsigned back=(head+size-1)&(capacity-1);
            // >= keeps the new representation of equal values, including +/-0.
            if(!(value>=candidates[back].value))break;
            --size;
        }
        candidates[(head+size)&(capacity-1)]={value,tick++};++size;
        return candidates[head].value;
    }
};

struct GainState {
    double weight{};
    std::array<double,2> knee{},offset{},shaped{},gain{};
    std::array<MaximumQueue,2> history;
    void reset(const fetstudy::GainParameters& p) noexcept {
        weight=p.weight;knee.fill(p.knee);offset.fill(p.offset);shaped={};gain={};
        for(auto& q:history)q.clear();
    }
    void step(const std::array<double,2>& fast,const std::array<double,2>& slow,
              const fetstudy::GainParameters& p) noexcept {
        weight+=(p.weight-weight)*p.weightAlpha;
        for(unsigned ch=0;ch<2;++ch){
            knee[ch]+=(p.knee-knee[ch])*p.shapeAlpha;
            offset[ch]+=(p.offset-offset[ch])*p.shapeAlpha;
            const double control=fast[ch]*weight+slow[ch]+(1.0-offset[ch])*knee[ch];
            const double positive=std::max(control,0.0);
            shaped[ch]=control<knee[ch]+knee[ch]
                       ?(positive*positive*p.quadratic)/knee[ch]
                       :control-knee[ch];
            gain[ch]=std::exp(-history[ch].push(shaped[ch],p.window));
        }
    }
};
}
