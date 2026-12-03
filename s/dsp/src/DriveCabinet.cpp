// SPDX-License-Identifier: MIT
// Saturation polynomial adapted from Airwindows Drive, Copyright (c) 2016
// airwindows / Chris Johnson. See third_party/Airwindows-LICENSE.txt and README.
#include "qnd/DriveCabinet.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace qnd::mitfx {
namespace {
constexpr double pi = 3.14159265358979323846;
double clean(double x) noexcept { return std::abs(x) < 1.e-24 ? 0. : x; }
float bounded(float x, float low, float high, float fallback) noexcept {
    return std::isfinite(x) ? std::clamp(x, low, high) : fallback;
}
double db(double x) noexcept { return std::pow(10., x / 20.); }
float audioFloat(double x) noexcept {
    constexpr double limit = std::numeric_limits<float>::max();
    return static_cast<float>(std::clamp(x, -limit, limit));
}

// Airwindows' fixed d=.60 stage: (x - x^3*d^2)*(1+d), with a
// constant extension outside [-1,1]. Integrate the *clipped* transfer,
// including its outer regions, for first-order antiderivative antialiasing.
double shape(double x) noexcept {
    x = std::clamp(x, -1., 1.);
    return 1.6 * (x - .36 * x * x * x);
}
double primitive(double x) noexcept {
    const double a = std::abs(x);
    return a <= 1. ? .8 * a * a - .144 * a * a * a * a : 1.024 * a - .368;
}
double saturate(double x, double& previous) noexcept {
    const double delta = x - previous;
    const double result = std::abs(delta) < 1.e-7 * (1. + std::abs(x) + std::abs(previous))
        ? shape(.5 * (x + previous)) : (primitive(x) - primitive(previous)) / delta;
    previous = x;
    return result;
}

// Independently authored standard bilinear biquads, normalized a0=1.
enum class Filter { HighPass, LowPass, Bell, LowShelf, HighShelf };
std::array<double, 5> coefficients(Filter type, double rate, double frequency,
                                  double q, double gain = 0.) noexcept {
    const double w = 2. * pi * std::clamp(frequency, 5., rate * .45) / rate;
    const double cs = std::cos(w), sn = std::sin(w), alpha = sn / (2. * q);
    const double a = std::pow(10., gain / 40.);
    double b0{}, b1{}, b2{}, a0{}, a1{}, a2{};
    if (type == Filter::HighPass || type == Filter::LowPass) {
        const bool high = type == Filter::HighPass;
        b0 = (1. + (high ? cs : -cs)) * .5;
        b1 = (high ? -2. : 2.) * b0; b2 = b0;
        a0 = 1. + alpha; a1 = -2. * cs; a2 = 1. - alpha;
    } else if (type == Filter::Bell) {
        b0 = 1. + alpha * a; b1 = -2. * cs; b2 = 1. - alpha * a;
        a0 = 1. + alpha / a; a1 = -2. * cs; a2 = 1. - alpha / a;
    } else {
        // Shelf slope S=1, deliberately broad; q is unused for shelves.
        const double beta = std::sqrt(2. * a) * sn;
        if (type == Filter::LowShelf) {
            b0 = a * ((a + 1.) - (a - 1.) * cs + beta);
            b1 = 2. * a * ((a - 1.) - (a + 1.) * cs);
            b2 = a * ((a + 1.) - (a - 1.) * cs - beta);
            a0 = (a + 1.) + (a - 1.) * cs + beta;
            a1 = -2. * ((a - 1.) + (a + 1.) * cs);
            a2 = (a + 1.) + (a - 1.) * cs - beta;
        } else {
            b0 = a * ((a + 1.) + (a - 1.) * cs + beta);
            b1 = -2. * a * ((a - 1.) + (a + 1.) * cs);
            b2 = a * ((a + 1.) + (a - 1.) * cs - beta);
            a0 = (a + 1.) - (a - 1.) * cs + beta;
            a1 = 2. * ((a - 1.) - (a + 1.) * cs);
            a2 = (a + 1.) - (a - 1.) * cs - beta;
        }
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
}

DriveCabinetParameters DriveCabinet::sanitize(DriveCabinetParameters p) noexcept {
    p.gainDb = bounded(p.gainDb, 0.f, 36.f, 24.f);
    p.outputDb = bounded(p.outputDb, -36.f, 12.f, -12.f);
    p.bassDb = bounded(p.bassDb, -12.f, 12.f, 0.f);
    p.midDb = bounded(p.midDb, -12.f, 12.f, 0.f);
    p.trebleDb = bounded(p.trebleDb, -12.f, 12.f, 0.f);
    p.microphone = bounded(p.microphone, 0.f, 1.f, .5f);
    p.mix = bounded(p.mix, 0.f, 1.f, 0.f);
    if (p.cabinet < Cabinet::None || p.cabinet > Cabinet::Stack4x12) p.cabinet = Cabinet::None;
    return p;
}
bool DriveCabinet::prepare(double rate) noexcept {
    if (!std::isfinite(rate) || rate < 8000. || rate > 384000.) return false;
    sampleRate_ = rate;
    rampFrames_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(rate * .02)));
    preCoefficient_ = 1. - std::exp(-2. * pi * 35. / rate);
    dcCoefficient_ = std::exp(-2. * pi * 5. / rate);
    prepared_ = true;
    reset();
    return true;
}
void DriveCabinet::Ramp::set(double v, std::size_t frames) noexcept {
    if (v == target) return;
    target = v; remaining = frames; step = (target - value) / static_cast<double>(frames);
}
double DriveCabinet::Ramp::next() noexcept {
    if (remaining != 0) { value += step; if (--remaining == 0) value = target; }
    return value;
}
double DriveCabinet::Biquad::process(double x) noexcept {
    const double y = c[0] * x + z[0];
    z[0] = clean(c[1] * x - c[3] * y + z[1]);
    z[1] = clean(c[2] * x - c[4] * y);
    return y;
}
void DriveCabinet::Bank::clear() noexcept {
    for (auto& channel : filters) for (auto& filter : channel) filter.clear();
    preLow = {}; previous = {}; dcIn = {}; dcOut = {};
}
bool DriveCabinet::sameVoicing(const DriveCabinetParameters& a, const DriveCabinetParameters& b) noexcept {
    return a.driveEnabled == b.driveEnabled && a.cabinet == b.cabinet &&
        a.microphone == b.microphone && a.bassDb == b.bassDb && a.midDb == b.midDb && a.trebleDb == b.trebleDb;
}
void DriveCabinet::configure(Bank& bank, const DriveCabinetParameters& p) noexcept {
    bank.voicing = p;
    for (auto& channel : bank.filters) {
        for (auto& filter : channel) filter.c = {1., 0., 0., 0., 0.};
        channel[0].c = coefficients(Filter::LowShelf, sampleRate_, 180., .7, p.bassDb);
        channel[1].c = coefficients(Filter::Bell, sampleRate_, 750., .7, p.midDb);
        channel[2].c = coefficients(Filter::HighShelf, sampleRate_, 2600., .7, p.trebleDb);
        if (p.cabinet == Cabinet::None) continue;
        struct Voice { double hp, bodyHz, bodyDb, scoopDb, biteHz, biteDb, lp; };
        constexpr std::array<Voice, 3> voices{{
            {120., 165., 3., -2., 2200., 2., 4900.},
            {75., 115., 6., -4., 2600., 3., 4500.},
            {52., 90., 9., -6., 2000., 4., 4000.}
        }};
        const auto& v = voices[static_cast<unsigned>(p.cabinet) - 1];
        const double edge = p.microphone;
        channel[3].c = coefficients(Filter::HighPass, sampleRate_, v.hp, .707106781);
        channel[4].c = coefficients(Filter::Bell, sampleRate_, v.bodyHz, 1.1, v.bodyDb);
        channel[5].c = coefficients(Filter::Bell, sampleRate_, 550., .8, v.scoopDb);
        channel[6].c = coefficients(Filter::Bell, sampleRate_, v.biteHz, 1., v.biteDb - edge * 7.);
        channel[7].c = coefficients(Filter::LowPass, sampleRate_, v.lp * (1. - edge * .32), .541196100);
        channel[8].c = coefficients(Filter::LowPass, sampleRate_, v.lp * (1. - edge * .32), 1.306562965);
    }
}
void DriveCabinet::reset() noexcept {
    requested_ = sanitize(requested_);
    active_ = 0; transitionRemaining_ = 0;
    for (auto& bank : banks_) { bank.clear(); configure(bank, requested_); }
    gain_.snap(db(requested_.gainDb)); output_.snap(db(requested_.outputDb));
    wet_.snap(requested_.enabled ? requested_.mix : 0.);
}
void DriveCabinet::beginTransition() noexcept {
    if (sameVoicing(banks_[active_].voicing, requested_)) return;
    // Start the incoming network with zero history. Only its output is faded
    // in: retained transposed states must not be reused with unrelated poles.
    auto& incoming = banks_[1 - active_]; incoming.clear(); configure(incoming, requested_);
    transitionRemaining_ = rampFrames_;
}
void DriveCabinet::setParameters(const DriveCabinetParameters& input) noexcept {
    requested_ = sanitize(input);
    gain_.set(db(requested_.gainDb), rampFrames_);
    output_.set(db(requested_.outputDb), rampFrames_);
    wet_.set(requested_.enabled ? requested_.mix : 0., rampFrames_);
    if (prepared_ && transitionRemaining_ == 0) beginTransition();
}
std::array<double, 2> DriveCabinet::processBank(Bank& bank, double left, double right, double gain) noexcept {
    std::array<double, 2> values{left, right};
    for (unsigned channel = 0; channel < 2; ++channel) {
        double& x = values[channel];
        if (bank.voicing.driveEnabled) {
            bank.preLow[channel] = clean(bank.preLow[channel] + preCoefficient_ * (x - bank.preLow[channel]));
            x = saturate((x - bank.preLow[channel]) * gain, bank.previous[channel]);
            const double dc = clean(x - bank.dcIn[channel] + dcCoefficient_ * bank.dcOut[channel]);
            bank.dcIn[channel] = x; bank.dcOut[channel] = dc; x = dc;
        }
        for (unsigned i = 0; i < 3; ++i) x = bank.filters[channel][i].process(x);
        if (bank.voicing.cabinet != Cabinet::None)
            for (unsigned i = 3; i < 9; ++i) x = bank.filters[channel][i].process(x);
    }
    return values;
}
std::array<float, 2> DriveCabinet::processSample(float left, float right) noexcept {
    if (!prepared_) return {left, right};
    // Contain invalid upstream samples; valid dry samples remain untouched.
    const double l = std::isfinite(left) ? left : 0.;
    const double r = std::isfinite(right) ? right : 0.;
    const double gain = gain_.next(), output = output_.next(), wet = wet_.next();
    auto signal = processBank(banks_[active_], l, r, gain);
    if (transitionRemaining_ != 0) {
        const auto incoming = processBank(banks_[1 - active_], l, r, gain);
        const double blend = static_cast<double>(rampFrames_ - transitionRemaining_ + 1) / static_cast<double>(rampFrames_);
        for (unsigned c = 0; c < 2; ++c) signal[c] += (incoming[c] - signal[c]) * blend;
        if (--transitionRemaining_ == 0) { active_ = 1 - active_; beginTransition(); }
    }
    if (wet == 0.) return {static_cast<float>(l), static_cast<float>(r)};
    return {audioFloat(l + (signal[0] * output - l) * wet),
            audioFloat(r + (signal[1] * output - r) * wet)};
}
void DriveCabinet::process(float* left, float* right, std::size_t frames) noexcept {
    if (!left || !right || left == right) return;
    for (std::size_t i = 0; i < frames; ++i) {
        const auto y = processSample(left[i], right[i]); left[i] = y[0]; right[i] = y[1];
    }
}
}
