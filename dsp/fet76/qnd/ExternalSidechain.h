// SPDX-License-Identifier: MIT
#pragma once
#include "SidechainEq.h"
namespace fetstudy {
// Both input buses carry original, untrimmed stereo samples.
struct ExternalSidechainCompressor:FullEqCompressor {
    MatrixState externalMatrix;StereoBlock externalInput{};unsigned externalFrame=0;
    static std::array<float,20> internal(std::array<float,20> values){values[9]=0;return values;}
    ExternalSidechainCompressor(const std::array<float,20>& values,bool calibrated):FullEqCompressor(internal(values),calibrated){
        controls=values;
        sidechainTransform=[this](auto main){
            if(externalFrame>=32)throw std::runtime_error("External block exhausted");
            const auto external=processMatrix(externalInput[externalFrame++],externalMatrix,matrixParameters(0x40,controls[11],controls[10]));
            const auto selected=controls[9]>=.5f?external:main;
            return lowpass.step(bell.step(hp.step(selected)));
        };
    }
    void update(const std::array<float,20>& values){FullEqCompressor::update(internal(values));controls=values;}
    StereoBlock process(const StereoBlock& main,const StereoBlock& external){
        externalInput=external;externalFrame=0;return FullEqCompressor::process(main);
    }
};
}
