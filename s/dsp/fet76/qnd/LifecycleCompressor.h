// SPDX-License-Identifier: MIT
#pragma once
#include "HostRatePolicy.h"
#include "RateCompressor.h"
#include "WrapperControls.h"
#include <memory>
namespace fetstudy {
enum class LifecycleAction {initial,reprepare,releasePrepare,reset,resetPrepare};
// Offline host-neutral state owner plus the explicitly identified JUCE caller protocol.
struct LifecycleCompressor {
    WrapperControls controls;HostRatePolicy policy;std::unique_ptr<RateCompressor> graph;
    StereoBlock delayed{};unsigned requestedRate=0;bool active=false;
    explicit LifecycleCompressor(const std::array<float,20>& values):controls(values){}
    void prepare(LifecycleAction action,unsigned requested,const std::array<double,16>& bank){
        if(action==LifecycleAction::initial&&active)throw std::runtime_error("Initial lifecycle action repeated");
        if(action!=LifecycleAction::initial&&!active)throw std::runtime_error("Initial lifecycle action required");
        if(action==LifecycleAction::reset){if(requested!=requestedRate)throw std::runtime_error("Reset rate mismatch");return;}
        const bool setup=action==LifecycleAction::releasePrepare||!active||requested!=requestedRate;
        if(setup){
            const auto transition=policy.prepare(requested);
            if(!graph||transition.engineUpdated)graph=std::make_unique<RateCompressor>(controls.engine(),policy.actualRate,&bank);
            delayed={};requestedRate=requested;active=true;
        }
    }
    StereoBlock process(const StereoBlock& main,const StereoBlock& external){
        if(!graph)throw std::runtime_error("Unprepared lifecycle graph");
        const auto current=graph->process(main,external);const auto result=policy.outputEnabled?delayed:StereoBlock{};delayed=current;return result;
    }
};
}
