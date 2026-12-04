// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace fetstudy {
// The shell's advertised range and the processor's accepted range differ.
// A failed child rate update preserves the previously active engine rate.
struct HostRatePolicy {
    float forwardedCache=44100;unsigned actualRate=44100;bool outputEnabled=true;
    struct Transition {bool processorAttempted,engineUpdated;};
    Transition prepare(double requested){
        if(!std::isfinite(requested)||requested<1||requested>768000)throw std::runtime_error("Host rate probe domain");
        const float host=float(requested);outputEnabled=host>=44100.f&&host<=384000.f;
        const float forwarded=std::clamp(host,44100.f,384000.f);const bool attempt=forwarded!=forwardedCache;
        const bool accepted=forwarded>0&&forwarded<=192000.f;
        if(attempt){if(accepted){actualRate=unsigned(forwarded);forwardedCache=forwarded;}else forwardedCache=0;}
        return {attempt,attempt&&accepted};
    }
};
}
