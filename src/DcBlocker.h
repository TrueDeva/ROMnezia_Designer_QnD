#pragma once
// Diagnostic comparison only. The dry product path does not insert this filter.
#include <cmath>
namespace qnd {
struct DcBlocker {
    float x[2]{},y[2]{},coefficient=0;
    void prepare(double rate) noexcept {coefficient=(float)std::exp(-2*3.14159265358979323846*20/rate);reset();}
    void reset() noexcept {x[0]=x[1]=y[0]=y[1]=0;}
    float tick(float input,int channel) noexcept {
        const float output=input-x[channel]+coefficient*y[channel];
        x[channel]=input;y[channel]=std::abs(output)<1.e-20f?0:output;return y[channel];
    }
};
}
