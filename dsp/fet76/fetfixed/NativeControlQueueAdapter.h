// SPDX-License-Identifier: MIT
#pragma once
#include "FixedCompressor.h"
#include <cstdint>
#include <limits>

namespace fetfixed {
// One normalized snapshot and explicit-notification mask per actual callback.
// Split callbacks at automation changes. Changed values imply notification;
// the mask also represents repeated values. BasicStreamAdapter separately
// retains its timestamped ceil-quantum contract.
//
// Independent control-retention model: ordered events accumulate until a native
// quantum completes; a bounded per-control history carries earlier events.
// Existing history entries keep their age when their value changes. Short
// callbacks age history per span, longer callbacks per completed quantum.
template<class Core>
class BasicNativeControlQueueAdapter {
    static constexpr std::size_t queueCapacity=1024;
    using Event=ControlNotification;
    struct History{unsigned index{};float value{};int offset{};std::uint64_t generation{};};
    Core core_;
    std::array<float,20> submitted_,applied_;
    StereoBlock main_{},external_{},pending_{};
    std::array<Event,queueCapacity> queue_{};
    std::array<History,20> history_{};
    std::size_t queueCount_{},historyCount_{};
    std::uint64_t cursor_{},generation_=1,marked_{};
    unsigned fill_{};

    bool append(unsigned index,float value) noexcept {
        // <=20 events per input frame plus20 carried events: <=660 per quantum.
        if(queueCount_==queueCapacity)return false;
        queue_[queueCount_++]={index,value};return true;
    }
    bool source(std::uint32_t mask,const std::array<float,20>& values,
                std::size_t position,std::size_t boundary) noexcept {
        if(position!=0&&position>=boundary)return true;
        for(unsigned i=0;i<20;++i)if(mask&(std::uint32_t(1)<<i))if(!append(i,values[i]))return false;
        return true;
    }
    void remember(std::uint32_t mask,const std::array<float,20>& values,
                  std::size_t position,std::size_t boundary,int offset) noexcept {
        if(position!=0&&position>=boundary)return;
        for(unsigned i=0;i<20;++i)if(mask&(std::uint32_t(1)<<i)){
            std::size_t at=0;while(at<historyCount_&&history_[at].index!=i)++at;
            if(at==historyCount_)history_[historyCount_++]={i,values[i],offset,generation_-1};
            else {history_[at].value=values[i];history_[at].offset=offset;}
        }
    }
    bool applyQueue() noexcept {
        if(!core_.notifyBatch(queue_.data(),queueCount_))return false;
        for(std::size_t i=0;i<queueCount_;++i)applied_[queue_[i].index]=queue_[i].value;
        queueCount_=0;return true;
    }
public:
    explicit BasicNativeControlQueueAdapter(const std::array<float,20>& values) noexcept
        :core_(values),submitted_(values),applied_(values){}
    bool prepare(fetstudy::LifecycleAction action,unsigned rate) noexcept {
        if(fill_!=0)return false;
        const bool setup=!core_.prepared()||action==fetstudy::LifecycleAction::releasePrepare||rate!=core_.requestedRate();
        if(!core_.prepare(action,rate))return false;
        if(setup){queueCount_=historyCount_=0;generation_=1;marked_=0;}
        return true;
    }
    bool process(const float* main,const float* external,float* output,std::size_t frames,
                 const std::array<float,20>& values,std::uint32_t notified=0) noexcept {
        if(frames==0)return true;
        if(!core_.prepared()||!main||!output||frames>std::numeric_limits<std::size_t>::max()/2
           ||frames>=std::numeric_limits<std::uint64_t>::max()-cursor_
           ||notified&~std::uint32_t(0xfffff))return false;
        for(float value:values)if(!std::isfinite(value)||value<0.f||value>1.f)return false;
        for(std::size_t i=0;i<frames*2;++i)
            if(!std::isfinite(main[i])||(external&&!std::isfinite(external[i])))return false;
        // Complete validation precedes all state/control/output mutation.
        for(unsigned i=0;i<20;++i)if(values[i]!=submitted_[i])notified|=std::uint32_t(1)<<i;
        submitted_=values;
        const bool shortCallback=frames<32;
        std::size_t position=0,lastSpan=32;unsigned completed=0;
        while(position<frames){
            if(marked_==generation_-1||historyCount_==0||history_[0].offset!=-1){
                if(completed==0){
                    const auto age=shortCallback?32/frames+1:2;
                    if(marked_<generation_&&age<generation_&&marked_<generation_-age)marked_=generation_-age;
                }
            }else{
                for(std::size_t i=0;i<historyCount_;++i){const auto& h=history_[i];
                    if(h.generation>marked_&&!(notified&(std::uint32_t(1)<<h.index)))if(!append(h.index,h.value))return false;
                }
                marked_=generation_-1;
            }
            if(shortCallback)++generation_;
            const auto remaining=frames-position;const unsigned needed=32-fill_;
            const bool partial=remaining<needed;
            if(partial){
                if(queueCount_==0||shortCallback)if(!source(notified,values,position,needed))return false;
            }else if(fill_==0||shortCallback){
                if(!source(notified,values,position,needed))return false;
            }
            const auto take=partial?remaining:needed;lastSpan=partial?remaining:32;
            if(fill_==0)pending_=core_.pendingOutput();
            for(std::size_t i=0;i<take;++i){
                const auto at=position+i;const unsigned q=fill_+unsigned(i);
                const double ml=main[2*at],mr=main[2*at+1];
                const double el=external?external[2*at]:0.,er=external?external[2*at+1]:0.;
                main_[q]={ml,mr};external_[q]={el,er};
                output[2*at]=float(pending_[q][0]);output[2*at+1]=float(pending_[q][1]);
            }
            fill_+=unsigned(take);position+=take;cursor_+=take;
            if(!partial){
                if(!applyQueue())return false;
                core_.process(main_,external_);fill_=0;++completed;
                if(!shortCallback)++generation_;
            }
            if(historyCount_){
                remember(notified,values,position-1,lastSpan-1,int(fill_)-1);
                for(std::size_t i=0;i<historyCount_;++i)history_[i].offset=int(fill_)-1;
            }
        }
        std::size_t retained=0;
        for(std::size_t i=0;i<historyCount_;++i)if(history_[i].generation>marked_)history_[retained++]=history_[i];
        historyCount_=retained;
        remember(notified,values,frames-1,lastSpan-1,int(fill_)-1);
        return true;
    }
    std::uint64_t framesProcessed()const noexcept{return cursor_;}
    unsigned partialFrames()const noexcept{return fill_;}
    const Core& core()const noexcept{return core_;}
};
}
