// SPDX-License-Identifier: MIT
#pragma once
#include "CoupledEnvelope.h"
#include "GainControl.h"

namespace fetstudy {
struct BiquadState {
    double b0{}, b1{}, b2{}, a1{}, a2{}, z1{}, z2{};
    double step(double input) noexcept {
        const double output = input * b0 + z1;
        z1 = (input * b1 + z2) - output * a1;
        z2 = input * b2 - output * a2;
        return output;
    }
};
struct OnePoleState {
    double b0{}, b1{}, a1{}, z{};
    double step(double input) noexcept {
        const double output = b0 * input + z;
        z = input * b1 - output * a1;
        return output;
    }
};
struct DetectorParameters {
    double inputScale{}, outputScale{}, feedbackScale{}, feedbackAlpha{}, minimum{};
    double knee1{}, curve1{}, knee2{}, curve2{}, sensitivity{}, bias{}, negativeScale{};
};
struct DetectorState {
    double feedback{};
    BiquadState pre, post;
    OnePoleState middle;
    static double limitPositive(double input, double knee, double curve) noexcept {
        const double excess = std::max(input, knee) - knee;
        return excess / (excess * curve + 1.0) + std::min(input, knee);
    }
    double step(double input, double previousGain, const DetectorParameters& p) noexcept {
        const double driven = previousGain * input * p.inputScale + feedback;
        const double clamped = std::max(p.minimum, driven);
        feedback = ((driven - clamped) * p.feedbackScale - feedback) * p.feedbackAlpha + feedback;
        const double filtered = pre.step(clamped);
        double positive = limitPositive(std::max(filtered, 0.0), p.knee1, p.curve1);
        positive = limitPositive(positive, p.knee2, p.curve2);
        const double nonlinear = positive + std::min(filtered, 0.0);
        const double shaped = post.step(middle.step(nonlinear));
        const double target = (shaped * p.outputScale + p.bias) * p.sensitivity;
        return std::max(target, target * p.negativeScale);
    }
};
struct DynamicsControl {
    std::array<DetectorState, 2> detector;
    DetectorParameters detectorParameters;
    EnvelopeState envelope;
    EnvelopeCoefficients envelopeCoefficients;
    GainState gain;
    GainParameters gainParameters;
    std::array<double, 2> previousGain{};
    bool linked{};
    std::array<double, 2> step(const std::array<double, 2>& input) {
        std::array<double, 2> target;
        for (unsigned ch = 0; ch < 2; ++ch)
            target[ch] = detector[ch].step(input[ch], previousGain[ch], detectorParameters);
        if (linked)target[0] = target[1] = std::max(target[0], target[1]);
        envelope.step(target, envelopeCoefficients);
        gain.step(envelope.fast, envelope.slow, gainParameters);
        previousGain = gain.gain;
        return previousGain;
    }
};
}
