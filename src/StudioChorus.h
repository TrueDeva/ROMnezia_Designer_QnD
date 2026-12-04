#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace qnd {

// Stereo float path of Duet Chorus. Each stage reads a different modulated
// delay from the same filtered input history. Only prepare allocates.
class StudioChorus {
    using Stereo = std::array<float, 2>;
    static constexpr double pi = std::numbers::pi_v<double>;
    static constexpr double spatial = pi * .046875;
    struct Ramp {
        float current = 0, endpoint = 0, latest = 0, step = 0;
        unsigned remaining = 0;
        void snap(float value) noexcept {
            latest = endpoint = current = value;
            remaining = 0;
        }
        void target(float value, float length) noexcept {
            latest = value;
            if (value == current) { remaining = 0; return; }
            if (remaining) return;
            endpoint = value;
            remaining = unsigned(std::ceil(length));
            step = (endpoint - current) / length;
        }
        float advance(float length) noexcept {
            if (remaining && --remaining == 0) {
                current = endpoint;
                if (latest != endpoint) target(latest, length);
            } else if (remaining) {
                current += step;
            }
            return current;
        }
    };
    struct Stage {
        unsigned delay = 0;
        float excursion = 0;
        double increment = 0, beats = 1;
        std::array<double, 2> phase {};
    };
public:
    void prepare(double rate) {
        rate_ = std::isfinite(rate) && rate >= 8000. && rate <= 768000. ? rate : 44100.;
        unsigned capacity = 2;
        while (capacity <= rate_ * double(100.f * .001f)) capacity *= 2;
        history_.assign(capacity, {});
        mask_ = capacity - 1;
        rampLength_ = float(rate_) * .1f;
        const auto pole = [this](float hz) {
            return float(std::exp(-1000. / (rate_ * double(159.15493774414062f / hz))));
        };
        hi_ = pole(12000); lo_ = pole(50);
        for (int i = 0; i < 2; ++i) {
            stages_[i].delay = unsigned(rate_ * double((i ? 18.f : 20.f) * .001f));
            stages_[i].excursion = float(stages_[i].delay) * (i ? 5.f : 10.f) * .01f;
        }
        bpm_ = 0;
        setTempo(120.);
        reset();
    }
    void reset() noexcept {
        std::fill(history_.begin(), history_.end(), Stereo{});
        write_ = mask_;
        first_ = second_ = {};
        for (auto& stage : stages_) stage.phase = {pi*.5, pi*.5 + spatial};
        lastPosition_ = -1;
        mix_ = {-1.f, -1.f};
        wet1_.snap(0); wet2_.snap(0); dry_.snap(1); gain_.snap(1);
    }
    void setTempo(double bpm) noexcept {
        if (!std::isfinite(bpm) || bpm <= 0. || bpm > 10000.) bpm = 120.;
        if (bpm == bpm_) return;
        bpm_ = bpm;
        for (int i = 0; i < 2; ++i) {
            const double hz = float((bpm * (1./60.)) * (i ? 2. : .25));
            stages_[i].increment = (2*pi/rate_) * hz;
            stages_[i].beats = (double(float(bpm))*(1./60.)) / hz;
        }
    }
    void setPosition(double ppq) noexcept {
        if (!std::isfinite(float(ppq))) return;
        ppq = std::max(0., double(float(ppq)));
        if (ppq == lastPosition_) return;
        lastPosition_ = ppq;
        for (auto& stage : stages_) {
            const double beat = ppq > stage.beats ? std::fmod(ppq,stage.beats) : ppq;
            const double angle = beat * (2*pi/stage.beats);
            stage.phase = {float(angle), float(angle+spatial)};
        }
    }
    void setMix(float mix1, float mix2) noexcept {
        const Stereo next {std::clamp(mix1,0.f,1.f),std::clamp(mix2,0.f,1.f)};
        if (next == mix_) return;
        const bool initial = mix_[0] < 0;
        if (initial) mix_ = next;
        for (int i = 0; i < 2; ++i) {
            if (!initial && mix_[i] == next[i]) continue;
            mix_[i] = next[i];
            const auto dry = [](float m) { return m <= .5f ? 1.f : 1.f-(((m-.5f)+m)-.5f); };
            const float w1 = std::min(1.f,2*mix_[0]), w2 = std::min(1.f,2*mix_[1]);
            const float q = w1+w2, square = q*q;
            const float g = q>1.f ? std::pow(q,-.6f) : 1.f-(square*square)*.2f;
            const auto assign = [&](Ramp& ramp, float value) {
                if (initial) ramp.snap(value);
                else ramp.target(value,rampLength_);
            };
            assign(wet1_,w1); assign(wet2_,w2);
            assign(dry_,(dry(mix_[0])+dry(mix_[1]))*.5f); assign(gain_,g);
            if (initial) break;
        }
    }
    Stereo process(float left, float right, float returnGain = 1.f) noexcept {
        const Stereo in {left,right};
        if (history_.empty()) return in;
        for (int c = 0; c < 2; ++c) {
            first_[c] = in[c] + hi_*(first_[c]-in[c]);
            second_[c] = first_[c] + lo_*(second_[c]-first_[c]);
            history_[write_][c] = first_[c]-second_[c];
        }
        const float w1 = wet1_.advance(rampLength_), w2 = wet2_.advance(rampLength_);
        const float direct = dry_.advance(rampLength_), gain = gain_.advance(rampLength_);
        if (w1 == 0.f && w2 == 0.f && direct == 1.f && gain == 1.f) {
            for (auto& stage : stages_)
                for (auto& angle : stage.phase) advancePhase(angle, stage.increment);
            write_ = (write_+1)&mask_;
            return in;
        }
        Stereo wet {};
        for (int i = 0; i < 2; ++i) {
            auto& stage = stages_[i];
            const unsigned head = (write_ - stage.delay) & mask_;
            for (int c = 0; c < 2; ++c) {
                const float raw = float(std::sin(stage.phase[c]));
                advancePhase(stage.phase[c], stage.increment);
                const float mod = -1.f + ((raw+1.f)*.5f)*2.f;
                const float pos = float(head) + stage.excursion*mod;
                const int index = int(pos);
                const float f = pos-float(index);
                const auto tap = [&](int n) { return history_[unsigned(index+n)&mask_][c]; };
                const float a=tap(-1), b=tap(0), d=tap(1), e=tap(2);
                const float p=(d-a)*.5f, q=((a-b*2.5f)+(d+d))-e*.5f;
                const float r=(b-d)*1.5f+(e-a)*.5f;
                const float sample=((r*f+q)*f+p)*f+b;
                wet[c] += sample*(i ? w2 : w1);
            }
        }
        write_ = (write_+1)&mask_;
        Stereo out;
        for (int c = 0; c < 2; ++c) {
            const float local = direct*in[c] + wet[c]*returnGain;
            out[c] = float((double(local) + .2*double(wet[1-c])*returnGain)*gain);
        }
        return out;
    }
private:
    static void advancePhase(double& phase, double increment) noexcept {
        phase += increment;
        if (phase >= 2*pi) phase -= 2*pi;
    }
    double rate_ = 44100., bpm_ = 0., lastPosition_ = -1.;
    unsigned mask_ = 0, write_ = 0;
    float rampLength_ = 4410.f;
    float hi_ = 0, lo_ = 0;
    Stereo first_{}, second_{}, mix_{-1.f,-1.f};
    Ramp wet1_,wet2_,dry_,gain_;
    std::array<Stage,2> stages_;
    std::vector<Stereo> history_;
};
}
