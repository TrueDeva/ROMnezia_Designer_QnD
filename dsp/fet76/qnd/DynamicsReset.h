// SPDX-License-Identifier: MIT
#pragma once
#include "DynamicsControl.h"

namespace fetstudy {
inline void resetDynamics(DynamicsControl& d) {
    for (auto& f:d.detector) {
        f.feedback=0.0;f.pre.z1=f.pre.z2=0.0;f.middle.z=0.0;f.post.z1=f.post.z2=0.0;
    }
    d.envelope=EnvelopeState{};
    d.gain=GainState{};
    d.gain.weight=d.gainParameters.weight;
    d.gain.knee.fill(d.gainParameters.knee);
    d.gain.offset.fill(d.gainParameters.offset);
    d.previousGain.fill(1.0);
}
}
