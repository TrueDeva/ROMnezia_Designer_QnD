// SPDX-License-Identifier: MIT
#pragma once
#include "FixedCompressor.h"
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace fetfixed {
// Host-chunk adapter for the native32-frame quantum. Events snap upward to the
// next quantum; equal-frame/equal-quantum events retain submission order. They
// are never coalesced: I/O Link updates are non-associative.
//
// The core's existing outer delayed block is known before the next input block
// is complete. Emitting it while collecting input avoids another32-frame delay.
// Null external input means silence; exact in-place main/output is supported.
// Partial buffer overlap is unsupported. Ownership and scheduling are single-threaded.
template<class Core>
class BasicStreamAdapter {
public:
    static constexpr std::size_t eventCapacity=128;
    explicit BasicStreamAdapter(const std::array<float,20>& values):core_(values){}
    bool prepare(fetstudy::LifecycleAction action,unsigned rate) noexcept {
        if(fill_!=0)return false;
        return core_.prepare(action,rate);
    }
    bool enqueue(std::uint64_t frame,const std::array<float,20>& values) noexcept {
        if(frame<cursor_||frame>std::numeric_limits<std::uint64_t>::max()-31||count_==eventCapacity)return false;
        for(float v:values)if(!std::isfinite(v)||v<0.f||v>1.f)return false;
        if(count_&&frame<events_[(head_+count_-1)%eventCapacity].frame)return false;
        events_[(head_+count_)%eventCapacity]={frame,(frame+31)&~std::uint64_t(31),values};++count_;return true;
    }
    bool process(const float* main,const float* external,float* output,std::size_t frames) noexcept {
        if(frames==0)return true;
        if(!core_.prepared()||!main||!output||frames>std::numeric_limits<std::size_t>::max()/2||frames>std::numeric_limits<std::uint64_t>::max()-cursor_)return false;
        // Validate before state/output mutation. No repair or hidden clipping.
        for(std::size_t i=0;i<frames*2;++i)
            if(!std::isfinite(main[i])||(external&&!std::isfinite(external[i])))return false;
        for(std::size_t i=0;i<frames;++i){
            if(fill_==0){
                while(count_&&events_[head_].target<=cursor_){
                    if(!core_.update(events_[head_].values))return false;
                    head_=(head_+1)%eventCapacity;--count_;
                }
                pending_=core_.pendingOutput();
            }
            // Read all input values before writing, permitting exact in-place use.
            const double ml=main[2*i],mr=main[2*i+1];
            const double el=external?external[2*i]:0.,er=external?external[2*i+1]:0.;
            main_[fill_]={ml,mr};external_[fill_]={el,er};
            output[2*i]=float(pending_[fill_][0]);output[2*i+1]=float(pending_[fill_][1]);
            ++cursor_;
            if(++fill_==32){core_.process(main_,external_);fill_=0;}
        }
        return true;
    }
    std::uint64_t framesProcessed() const noexcept{return cursor_;}
    std::size_t pendingEvents() const noexcept{return count_;}
    unsigned partialFrames() const noexcept{return fill_;}
    const Core& core() const noexcept{return core_;}
private:
    struct Event{std::uint64_t frame{},target{};std::array<float,20> values{};};
    Core core_;
    std::array<Event,eventCapacity> events_{};
    fetstudy::StereoBlock main_{},external_{},pending_{};
    std::uint64_t cursor_{};
    std::size_t head_{},count_{};
    unsigned fill_{};
};
using StreamAdapter=BasicStreamAdapter<Compressor>;
}
