// SPDX-License-Identifier: MIT
#include "SpectralPitchCloud.h"
#include <algorithm>
#include <cmath>

namespace qnd::mitfx {
namespace {constexpr double pi=3.14159265358979323846,tau=2*pi;}
void SpectralPitchCloud::prepare(double rate) noexcept {
    divisor_=std::clamp<std::size_t>(std::size_t(std::ceil(rate/12000.)),1,16);tapCount_=32*divisor_+1;
    const double cutoff=.45/double(divisor_);double sum=0;
    for(std::size_t i=0;i<tapCount_;++i){
        const double x=double(i)-double(tapCount_-1)*.5;
        const double sinc=x==0?2*cutoff:std::sin(tau*cutoff*x)/(pi*x);
        const double w=.42-.5*std::cos(tau*double(i)/double(tapCount_-1))+.08*std::cos(2*tau*double(i)/double(tapCount_-1));
        fir_[i]=sinc*w;sum+=fir_[i];
    }
    for(std::size_t i=0;i<tapCount_;++i)fir_[i]/=sum;
    for(std::size_t i=0;i<fftSize;++i){
        window_[i]=std::sqrt(.5-.5*std::cos(tau*double(i)/double(fftSize)));
        std::size_t bits=i,reverse=0;for(int j=0;j<10;++j){reverse=(reverse<<1)|(bits&1);bits>>=1;}reversed_[i]=reverse;
    }
    for(std::size_t i=0;i<roots_.size();++i)roots_[i]={std::cos(-tau*double(i)/double(fftSize)),std::sin(-tau*double(i)/double(fftSize))};
    reset();
}
void SpectralPitchCloud::reset() noexcept {
    input_={};lastPhase_={};phase_={};output_={};decimator_={};interpolator_={};
    inputPosition_=outputPosition_=hopPosition_=decimatorPosition_=interpolatorPosition_=ratePhase_=0;
}
void SpectralPitchCloud::fft(bool inverse) noexcept {
    for(std::size_t i=0;i<fftSize;++i)if(reversed_[i]>i)std::swap(work_[i],work_[reversed_[i]]);
    for(std::size_t width=2;width<=fftSize;width*=2){const auto half=width/2,step=fftSize/width;
        for(std::size_t base=0;base<fftSize;base+=width)for(std::size_t j=0;j<half;++j){
            const auto w=inverse?std::conj(roots_[j*step]):roots_[j*step];const auto a=work_[base+j],b=work_[base+j+half]*w;
            work_[base+j]=a+b;work_[base+j+half]=a-b;
        }
    }
    if(inverse)for(auto& x:work_)x/=double(fftSize);
}
void SpectralPitchCloud::frame() noexcept {
    for(std::size_t i=0;i<fftSize;++i)work_[i]={input_[(inputPosition_+i)%fftSize]*window_[i],0};
    fft(false);magnitude_={};frequency_={};
    for(std::size_t k=1;k<fftSize/2;++k){
        const double phase=std::atan2(work_[k].imag(),work_[k].real()),mag=std::abs(work_[k]);
        const double expected=tau*double(k*hop)/double(fftSize);
        const double residual=std::remainder(phase-lastPhase_[k]-expected,tau);lastPhase_[k]=phase;
        analysisMagnitude_[k]=mag;analysisFrequency_[k]=double(k)+residual*double(fftSize)/(tau*double(hop));
    }
    // Lock neighboring leakage bins to their nearest spectral peak. Averaging
    // independently aliased bin frequencies during down-mapping causes slow
    // beating even for a steady pure tone. Magnitudes/energy remain unchanged.
    std::size_t peakCount=0;
    for(std::size_t k=1;k<fftSize/2;++k)if(analysisMagnitude_[k]>analysisMagnitude_[k-1]&&analysisMagnitude_[k]>=analysisMagnitude_[k+1])peaks_[peakCount++]=k;
    std::size_t region=0;
    for(std::size_t k=1;k<fftSize/2;++k){
        while(region+1<peakCount&&2*k>peaks_[region]+peaks_[region+1])++region;
        const double mag=analysisMagnitude_[k],frequency=analysisFrequency_[peakCount?peaks_[region]:k];
        const std::size_t up=2*k,down=k/2;
        if(up<fftSize/2){magnitude_[0][up]+=mag;frequency_[0][up]+=mag*frequency*2;}
        if(down>0){const double m=mag*.7071067811865475244;magnitude_[1][down]+=m;frequency_[1][down]+=m*frequency*.5;}
    }
    for(std::size_t direction=0;direction<2;++direction){
        work_.fill({0,0});
        for(std::size_t k=1;k<fftSize/2;++k){
            const double m=magnitude_[direction][k];
            const double frequency=m>1e-24?frequency_[direction][k]/m:double(k);
            phase_[direction][k]=std::remainder(phase_[direction][k]+tau*frequency*double(hop)/double(fftSize),tau);
            work_[k]={m*std::cos(phase_[direction][k]),m*std::sin(phase_[direction][k])};work_[fftSize-k]=std::conj(work_[k]);
        }
        fft(true);
        for(std::size_t i=0;i<fftSize;++i)output_[direction][(outputPosition_+i)%fftSize]+=.5*window_[i]*work_[i].real();
    }
}
std::array<double,2> SpectralPitchCloud::lowSample(double x) noexcept {
    std::array<double,2> result{output_[0][outputPosition_],output_[1][outputPosition_]};
    output_[0][outputPosition_]=output_[1][outputPosition_]=0;
    input_[inputPosition_]=x;if(++inputPosition_==fftSize)inputPosition_=0;
    if(++hopPosition_==hop){hopPosition_=0;frame();}
    if(++outputPosition_==fftSize)outputPosition_=0;return result;
}
std::array<double,2> SpectralPitchCloud::processSample(double x) noexcept {
    decimator_[decimatorPosition_]=x;if(++decimatorPosition_==tapCount_)decimatorPosition_=0;
    if(ratePhase_==0){
        double low=0;std::size_t j=decimatorPosition_;
        for(std::size_t k=0;k<tapCount_;++k){j=j?j-1:tapCount_-1;low+=fir_[k]*decimator_[j];}
        const auto y=lowSample(low);for(std::size_t d=0;d<2;++d)interpolator_[d][interpolatorPosition_]=y[d];
        if(++interpolatorPosition_==33)interpolatorPosition_=0;
    }
    std::array<double,2> result{};
    for(std::size_t d=0;d<2;++d){std::size_t j=interpolatorPosition_;
        for(std::size_t k=ratePhase_;k<tapCount_;k+=divisor_){j=j?j-1:32;result[d]+=double(divisor_)*fir_[k]*interpolator_[d][j];}
    }
    if(++ratePhase_==divisor_)ratePhase_=0;return result;
}
}
