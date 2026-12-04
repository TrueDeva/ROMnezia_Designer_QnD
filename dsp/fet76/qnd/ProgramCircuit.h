// SPDX-License-Identifier: MIT
#pragma once
#include "DynamicsControl.h"

namespace fetstudy {
struct ProgramCircuit {
    DetectorState state;
    unsigned servoClamps{},knee1Hits{},knee2Hits{},negativeSamples{};
    double step(double input,const DetectorParameters& p) {
        const double driven=input*p.inputScale+state.feedback;
        const double clamped=std::max(p.minimum,driven);if(clamped!=driven)++servoClamps;
        state.feedback=((driven-clamped)*p.feedbackScale-state.feedback)*p.feedbackAlpha+state.feedback;
        const double filtered=state.pre.step(clamped);if(filtered<0)++negativeSamples;
        double positive=std::max(filtered,0.0);if(positive>p.knee1)++knee1Hits;
        positive=DetectorState::limitPositive(positive,p.knee1,p.curve1);if(positive>p.knee2)++knee2Hits;
        positive=DetectorState::limitPositive(positive,p.knee2,p.curve2);
        const double nonlinear=positive+std::min(filtered,0.0);
        return state.post.step(state.middle.step(nonlinear))*p.outputScale;
    }
};
}
