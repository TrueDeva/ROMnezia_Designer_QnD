// SPDX-License-Identifier: MIT
#pragma once
#include "ControlCalibration.h"
#include "ControlRouting.h"
#include "DetectorBellDesign.h"
#include "DetectorHighpassDesign.h"
#include "DetectorLowpassDesign.h"
#include "DynamicsReset.h"
#include "GainRamp.h"
#include "OutputCircuit.h"
#include "ProgramCircuit.h"
#include "SignalRoutes.h"
#include "StereoMatrix.h"
#include <functional>

namespace fetstudy {
using StereoBlock=std::array<std::array<double,2>,32>;
// Standalone experimental graph: fixed controls, internal source, EQ off, 48 kHz.
struct EqOffCompressor {
    std::array<float,20> controls;
    double sampleRate=48000;unsigned programLatency=240;
    DynamicsControl dynamics;
    std::array<ProgramCircuit,2> program;
    std::array<OutputCircuit,2> output;
    std::array<GainRampState,2> inputGain,outputGain;
    MatrixState inputMatrix,outputMatrix,listenMatrix;
    StereoDelay<4096> detectorDelay;
    StereoDelay<1024> programDelay,dryDelay,listenDelay;
    BlendState mix,listen;
    std::function<std::array<double,2>(std::array<double,2>)> sidechainTransform;
    std::function<std::array<double,2>(std::array<double,2>)> programGainTransform;
    std::function<void(std::array<double,2>)> mixedOutputObserver;
    ControlRouting routing;
    std::array<double,13> outputParameters;
    EqOffCompressor(const std::array<float,20>& values,bool calibratedFilters):controls(values) {
        if(controls[0]!=0||controls[1]!=1||controls[9]!=0||controls[13]!=0||controls[18]!=0)
            throw std::runtime_error("Unsupported bypass/power/external/EQ/range configuration");
        routing=routeControl(controls[12],controls[11],48000);
        const auto c=calibrateControl(controls[3],controls[4],controls[5],controls[11],48000,routing.maximumWindow);
        dynamics.envelopeCoefficients=c.envelope;dynamics.gainParameters=c.gain;dynamics.detectorParameters=c.detector;dynamics.linked=routing.linked;
        auto pre=designDetectorBell(48000),post=designDetectorHighpass(48000);auto middle=designDetectorLowpass(48000),last=designOutputHighpass(48000);
        // Measured 48 kHz calibration facts, pinned by the filter receipts; diagnostic comparison mode.
        if(calibratedFilters){
            pre={1.0181218459915025,-.9689361316020592,-.018261983696897084,-.9562447244989577,-.012831544808496248};
            middle={.8267546897480649,.10825929421411629,-.0649860160378187,0};
            post={.9997210417809752,-1.999441813504312,.9997207717233367,-1.999441618542232,.9994419332907774};
            last={.9994689197674481,-.9994689197674481,-.9989380148249322,0};
        }
        for(unsigned ch=0;ch<2;++ch){
            auto& d=dynamics.detector[ch];d.pre={pre[0],pre[1],pre[2],pre[3],pre[4],0,0};d.middle=middle;
            d.post={post[0],post[1],post[2],post[3],post[4],0,0};program[ch].state=d;output[ch].highpass=last;
        }
        resetDynamics(dynamics);outputParameters=outputCircuitParameters(48000);
    }
    StereoBlock process(const StereoBlock& input) {
        StereoBlock gained{},detected{},programmed{},sidechain{};
        const auto inMatrix=matrixParameters(0x10,controls[11],controls[10]);
        const auto outMatrix=matrixParameters(0x70,controls[11],controls[10]);
        const auto monMatrix=matrixParameters(0xd8,controls[11],controls[10]);
        for(unsigned i=0;i<32;++i)gained[i]=processMatrix(input[i],inputMatrix,inMatrix);
        for(unsigned ch=0;ch<2;++ch){
            std::array<double,32> x{};for(unsigned i=0;i<32;++i)x[i]=gained[i][ch];
            const auto y=processGainRamp(x,inputGain[ch],gainRampTarget(false,ch,controls[11],controls[2]));
            for(unsigned i=0;i<32;++i)gained[i][ch]=y[i];
        }
        for(unsigned i=0;i<32;++i){
            sidechain[i]=sidechainTransform?sidechainTransform(gained[i]):gained[i];
            auto sc=sidechain[i];if(routing.reversed)std::swap(sc[0],sc[1]);
            detected[i]=detectorDelay.step(sc,routing.delaySamples);
            const auto rawGain=dynamics.step(detected[i]);
            const auto gain=programGainTransform?programGainTransform(rawGain):rawGain;
            const auto delayed=programDelay.step(gained[i],programLatency);
            for(unsigned ch=0;ch<2;++ch)programmed[i][ch]=program[ch].step(delayed[ch]*gain[ch],dynamics.detectorParameters);
        }
        for(unsigned ch=0;ch<2;++ch){
            std::array<double,32> x{};for(unsigned i=0;i<32;++i)x[i]=programmed[i][ch];
            const auto y=processGainRamp(x,outputGain[ch],gainRampTarget(true,ch,controls[11],controls[6]));
            for(unsigned i=0;i<32;++i)programmed[i][ch]=output[ch].step(y[i],outputParameters);
        }
        StereoBlock result{};
        for(unsigned i=0;i<32;++i){
            const auto wet=processMatrix(programmed[i],outputMatrix,outMatrix),dry=dryDelay.step(input[i],programLatency);
            const auto blended=mix.step(wet,dry,controls[8]);
            if(mixedOutputObserver)mixedOutputObserver(blended);
            const auto tap=processMatrix(sidechain[i],listenMatrix,monMatrix),delayed=listenDelay.step(tap,programLatency);
            result[i]=listen.step(delayed,blended,controls[19]>=.5f?1.0:0.0);
        }
        return result;
    }
};
}
