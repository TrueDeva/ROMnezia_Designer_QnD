#include "WarbleNativeFrontEnd.h"
#define API extern "C" __declspec(dllexport)
API int rate_pitch(unsigned rate,int q16) noexcept {romnezia::purple::FloatEnvironment env;return romnezia::purple::warble::nativePitch(rate,q16);}
API void rate_config(unsigned rate,float* output,int* bounds) noexcept {
 romnezia::purple::FloatEnvironment env;romnezia::purple::Detector detector;romnezia::purple::warble::prepareNativeDetector(detector,rate);
 for(unsigned n=0;n<30;++n)output[n]=detector.coefficients[n];for(unsigned n=0;n<3;++n)output[30+n]=detector.smoothing[n];
 output[33]=0;output[34]=.75f;const unsigned lookback=rate*6/1000;std::memcpy(output+35,&lookback,4);
 romnezia::purple::Candidate candidate;romnezia::purple::warble::prepareNativeCandidate(candidate,rate);
 bounds[0]=candidate.get(0x280);bounds[1]=candidate.get(0x284);bounds[2]=candidate.get(0x290);
}
