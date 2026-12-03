// SPDX-License-Identifier: MIT
#pragma once
#include "PitchFixController.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qnd::mitfx::detail {
// Independent candidate-only front end. The audio compensation and shifter
// retain their own detector. Constants describe the observed neutral setup.
struct PitchCandidateHistory {
    struct Section {
        float b0{},b1{},b2{},a1{},a2{},x1{},x2{},y1{},y2{};
        float step(float x) noexcept {
            float y=x1*b1+x*b0;y=x2*b2+y;y=y1*a1+y;y=y2*a2+y;
            x2=x1;x1=x;y2=y1;y1=y;return y;
        }
        void setup(double sampleRate,float frequency,bool high) noexcept {
            const float q=.7071067690849304f;
            const float k=float(std::tan(3.141592653589793*double(frequency)/sampleRate));
            const float k2=k*k,den=1.f+k/q+k2;
            b0=(high?1.f:k2)/den;b1=(high?-2.f:2.f*k2)/den;b2=b0;
            a1=2.f*(1.f-k2)/den;a2=-(1.f-k/q+k2)/den;
        }
    };
    std::array<Section,5> sections{};
    Section guard{};
    double rate{48000};float decay{},envelope{},inputGain{4.f};
    int positive{},negative{},absolute{},gain{8192};
    unsigned firstHalf{},secondHalf{};
    bool phase{},started{};
    double rawPeriod{},selected{},proposal{};
    int stable{},weakMs{};std::uint32_t ageMs{};
    bool accepted{};
    struct Entry {double period{};std::uint32_t age{};bool coherent{true};};
    std::array<Entry,32> history{};
    std::size_t cursor{},count{};
    struct Result {int cents{};bool valid{};bool coherent{true};};
    void prepare(double sr) noexcept {
        *this={};rate=sr;
        for(int i=0;i<3;++i)sections[i].setup(sr,800.f,false);
        sections[3].setup(sr,56.f,true);guard.setup(sr,56.f,true);
        const float k=float(std::tan(3.141592653589793*100./sr));
        sections[4].b0=sections[4].b1=k/(1.f+k);sections[4].a1=(1.f-k)/(1.f+k);
        decay=float(std::pow(double(.9921875f),double(float(44100.f/float(sr)))));
    }
    void step(float input) noexcept {
        float x=std::clamp(input,-8.f,8.f)*32768.f;
        envelope=std::max(std::abs(x),envelope*.99951171875f);
        x*=inputGain;const float raw=x;
        for(auto& section:sections)x=section.step(x);
        const int v=int(x),h=int(guard.step(raw));
        positive=std::max(v,int(float(positive)*decay));negative=std::max(-v,int(float(negative)*decay));
        absolute=std::max(std::abs(h),int(float(absolute)*decay));
        if(absolute==0){firstHalf=secondHalf=0;started=false;phase=false;rawPeriod=0;return;}
        if(phase) {
            firstHalf=std::min(4095u,firstHalf+1);
            if(-v>=int(float(negative)*.75f))phase=false;
        } else {
            secondHalf=std::min(4095u,secondHalf+1);
            if(v>=int(float(positive)*.75f)) {
                if(started)rawPeriod=double(firstHalf+secondHalf);
                started=true;firstHalf=secondHalf=0;phase=true;
            }
        }
    }
    Result tick(bool voiced,double hz,int dt) noexcept {
        ageMs+=dt;
        const int peak=int(envelope);
        const int requested=std::max(8192,peak>=1024?33554432/peak:peak>255?32768:0);
        gain=PitchFixController::filter(requested,gain,PitchFixController::weight(.08f,dt));
        inputGain=float(gain)*.00048828125f;
        const bool usable=rawPeriod>=rate/1600.&&rawPeriod<=rate/65.&&absolute>0;
        if(usable) {
            if(proposal==0||std::abs(rawPeriod-proposal)>proposal*.0625){proposal=rawPeriod;stable=1;}
            else stable=std::min(15,stable+1);
            if(selected==0) {
                if(stable>=3)selected=rawPeriod;
            } else if(std::abs(rawPeriod-selected)>selected*.125) {
                // Compare single/double-period hypotheses while an octave
                // change is being qualified. Freezing a distorted transition
                // sample would bias the controller's retained acquisition.
                if(stable>=15)selected=rawPeriod;
                else if(std::abs(2.*rawPeriod-selected)<selected*.125)selected=2.*rawPeriod;
                else if(std::abs(.5*rawPeriod-selected)<selected*.125)selected=.5*rawPeriod;
            } else selected=rawPeriod;
            if(selected>0) {
                history[cursor]={selected,ageMs,std::abs(std::log2(selected/rawPeriod))<.25};cursor=(cursor+1)%history.size();count=std::min(count+1,history.size());
            }
        }
        const bool trusted=voiced&&hz>0.;
        if(!trusted){weakMs=std::min(1000,weakMs+dt);if(weakMs>=100){accepted=false;}}
        else weakMs=0;
        if(!count||(!trusted&&!accepted))return {};
        double period=0,total=0;std::size_t used=0;bool coherent=true;
        if(!accepted&&trusted) {
            // Reconstruct acquisition from a recent qualified observation,
            // rather than manufacturing a history full of the newest sample.
            const double reference=rate/hz;
            for(std::size_t n=0;n<count;++n) {
                const auto& entry=history[(cursor+history.size()-1-n)%history.size()];
                if(std::uint32_t(ageMs-entry.age)>20u)break;
                if(std::abs(std::log2(entry.period/reference))<.125)period=entry.period;
            }
            if(period==0)return {};
            accepted=true;
        } else {
            for(std::size_t n=0;n<count&&total<rate*.02;++n) {
                const auto& entry=history[(cursor+history.size()-1-n)%history.size()];
                total+=entry.period;coherent=coherent&&entry.coherent;++used;
            }
            period=total/double(used);
        }
        return {int(std::clamp(6900.+1200.*std::log2(rate/(period*440.)),0.,12700.)),accepted,coherent};
    }
};
}
