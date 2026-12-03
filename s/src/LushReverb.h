// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "CanvasEffects.h"

namespace qnd {
inline constexpr int lushFirstType=23, lushLastType=24;

// Independently authored Designer reverbs. Orthogonal feedback keeps energy
// bounded; motion and the octave cloud are feed-forward, outside that loop.
// Preset dimensions are design choices, not device/hardware measurements.
class LushCore {
public:
    void prepare(double rate) {
        rate_=rate;
        for(auto& line:predelay_)line.prepare(std::size_t(std::ceil(rate*.05))+8);
        for(auto& channel:diffusion_)for(auto& line:channel)line.prepare(std::size_t(std::ceil(rate*.026))+8);
        for(auto& line:feedback_)line.prepare(std::size_t(std::ceil(rate*.205))+8);
        for(auto& line:pitch_)line.prepare(std::size_t(std::ceil(rate*.150))+8);
        for(auto& channel:cloud_)for(auto& line:channel)line.prepare(std::size_t(std::ceil(rate*.032))+8);
        predelaySamples_=std::size_t(std::lround(rate*.038));
        constexpr float lengths[8]{91.7f,107.3f,121.1f,137.9f,151.3f,167.9f,181.7f,199.9f};
        constexpr float frequencies[8]{.13f,.17f,.19f,.23f,.29f,.31f,.37f,.41f};
        constexpr float inputMs[2][4]{{3.7f,7.9f,13.1f,19.3f},{4.3f,8.9f,14.9f,23.1f}};
        constexpr float cloudMs[2][2]{{17.3f,29.3f},{19.7f,31.1f}};
        for(std::size_t i=0;i<8;++i) {
            delays_[i]=std::size_t(std::lround(rate*lengths[i]*.001));
            const double angle=6.283185307179586*frequencies[i]/rate;
            rotationSin_[i]=std::sin(angle);rotationCos_[i]=std::cos(angle);
            for(int preset=0;preset<2;++preset) {
                const float g=float(std::pow(10.,-3.*double(delays_[i])/(rate*(preset?9.:7.2))));
                gains_[std::size_t(preset)][i]=g;
                excitation_[std::size_t(preset)][i]=.65f*std::sqrt(1.f-g*g);
            }
        }
        for(std::size_t c=0;c<2;++c) {
            for(std::size_t i=0;i<4;++i)inputDelays_[c][i]=std::size_t(std::lround(rate*inputMs[c][i]*.001));
            for(std::size_t i=0;i<2;++i)cloudDelays_[c][i]=std::size_t(std::lround(rate*cloudMs[c][i]*.001));
        }
        for(int preset=0;preset<2;++preset)dampingCoefficients_[std::size_t(preset)]=pole(preset?5500.:6800.);
        highpassCoefficient_=pole(110.);cloudHighpassCoefficient_=pole(220.);
        pitchLowpassCoefficient_=pole(std::min(3500.,rate*.15));
        for(std::size_t c=0;c<2;++c)pitchPhaseStep_[c]=1./(rate*pitchGrainSeconds_[c]);
        select(lushFirstType);
    }
    void select(int type) noexcept {preset_=std::clamp(type,lushFirstType,lushLastType)-lushFirstType;reset();}
    void reset() noexcept {
        for(auto& line:predelay_)line.reset();
        for(auto& channel:diffusion_)for(auto& line:channel)line.reset();
        for(auto& line:feedback_)line.reset();for(auto& line:pitch_)line.reset();
        for(auto& channel:cloud_)for(auto& line:channel)line.reset();
        damping_.fill(0);inputLow_.fill(0);cloudLow_.fill(0);
        for(auto& channel:pitchLow_)channel.fill(0);
        for(std::size_t i=0;i<8;++i) {
            const double phase=6.283185307179586*double(i)/8.;
            oscillatorSin_[i]=std::sin(phase);oscillatorCos_[i]=std::cos(phase);
        }
        pitchPhase_={0,.37};
    }
    std::size_t preparedBytes() const noexcept {
        std::size_t bytes=0;
        for(const auto& line:predelay_)bytes+=line.preparedBytes();
        for(const auto& channel:diffusion_)for(const auto& line:channel)bytes+=line.preparedBytes();
        for(const auto& line:feedback_)bytes+=line.preparedBytes();
        for(const auto& line:pitch_)bytes+=line.preparedBytes();
        for(const auto& channel:cloud_)for(const auto& line:channel)bytes+=line.preparedBytes();
        return bytes;
    }
    std::array<float,2> process(float left,float right) noexcept {
        constexpr float norm=.3535533905932738f;
        constexpr float leftSigns[8]{1,1,1,1,-1,-1,-1,-1};
        constexpr float rightSigns[8]{1,-1,1,-1,1,-1,1,-1};
        std::array<float,2> input{left,right};
        for(std::size_t c=0;c<2;++c) {
            // This high-pass belongs exclusively to the wet excitation path.
            inputLow_[c]=tiny(highpassCoefficient_*inputLow_[c]+(1-highpassCoefficient_)*input[c]);
            const float wetInput=input[c]-inputLow_[c];
            input[c]=predelay_[c].read(predelaySamples_);predelay_[c].write(wetInput);
            for(std::size_t i=0;i<4;++i)input[c]=allpass(diffusion_[c][i],input[c],inputDelays_[c][i],.62f);
        }
        std::array<float,8> mixed{};std::array<float,2> bed{};
        const auto p=std::size_t(preset_);const float damping=dampingCoefficients_[p];
        for(std::size_t i=0;i<8;++i) {
            const float delayed=feedback_[i].read(delays_[i]);
            damping_[i]=tiny(damping*damping_[i]+(1-damping)*delayed);
            mixed[i]=damping_[i]*gains_[p][i];
            // Output tap motion cannot change the fixed feedback recurrence.
            const float tap=feedback_[i].interpolated(float(delays_[i])-float(rate_*.008)+float(rate_*.00055*oscillatorSin_[i]));
            bed[0]+=norm*leftSigns[i]*tap;bed[1]+=norm*rightSigns[i]*tap;
            const double nextSin=oscillatorSin_[i]*rotationCos_[i]+oscillatorCos_[i]*rotationSin_[i];
            oscillatorCos_[i]=oscillatorCos_[i]*rotationCos_[i]-oscillatorSin_[i]*rotationSin_[i];oscillatorSin_[i]=nextSin;
        }
        for(std::size_t width=1;width<8;width*=2)for(std::size_t base=0;base<8;base+=2*width)
            for(std::size_t j=0;j<width;++j){const float a=mixed[base+j],b=mixed[base+j+width];mixed[base+j]=a+b;mixed[base+j+width]=a-b;}
        for(std::size_t i=0;i<8;++i)feedback_[i].write(tiny(norm*mixed[i]+norm*excitation_[p][i]*(leftSigns[i]*input[0]+rightSigns[i]*input[1])));
        if(preset_==0)return {.55f*bed[0],.55f*bed[1]};
        std::array<float,2> cloud{};
        for(std::size_t c=0;c<2;++c) {
            const double phase=pitchPhase_[c],secondPhase=phase<.5?phase+.5:phase-.5;
            const float window=float(std::sin(3.141592653589793*phase)),weight=window*window;
            float filtered=bed[c];
            // Four poles before doubling frequency reduce octave aliasing.
            for(auto& state:pitchLow_[c]){state=tiny(pitchLowpassCoefficient_*state+(1-pitchLowpassCoefficient_)*filtered);filtered=state;}
            pitch_[c].write(filtered);
            // Descending delay has derivative -1 sample/frame: read speed 2x.
            // Different stereo grain lengths prevent shared periodic nulls.
            cloud[c]=weight*pitch_[c].interpolated(float(rate_*(.010+pitchGrainSeconds_[c]*(1-phase))))
                +(1-weight)*pitch_[c].interpolated(float(rate_*(.010+pitchGrainSeconds_[c]*(1-secondPhase))));
            cloudLow_[c]=tiny(cloudHighpassCoefficient_*cloudLow_[c]+(1-cloudHighpassCoefficient_)*cloud[c]);cloud[c]-=cloudLow_[c];
            for(std::size_t i=0;i<2;++i)cloud[c]=allpass(cloud_[c][i],cloud[c],cloudDelays_[c][i],.55f);
            pitchPhase_[c]+=pitchPhaseStep_[c];if(pitchPhase_[c]>=1)pitchPhase_[c]-=1;
        }
        return {.55f*(.68f*bed[0]+.32f*cloud[0]),.55f*(.68f*bed[1]+.32f*cloud[1])};
    }
private:
    float pole(double hz) const noexcept {return float(std::exp(-6.283185307179586*std::min(hz,rate_*.45)/rate_));}
    static float tiny(float value) noexcept {return std::abs(value)<1.e-20f?0.f:value;}
    static float allpass(CanvasLine& line,float input,std::size_t delay,float coefficient) noexcept {
        const float out=line.read(delay)-coefficient*input;line.write(tiny(input+coefficient*out));return out;
    }
    double rate_{44100};
    static constexpr std::array<double,2> pitchGrainSeconds_{.110,.131};
    std::array<double,2> pitchPhase_{},pitchPhaseStep_{};
    int preset_{};std::size_t predelaySamples_{};
    std::array<CanvasLine,2> predelay_,pitch_;
    std::array<std::array<CanvasLine,4>,2> diffusion_;
    std::array<std::array<CanvasLine,2>,2> cloud_;
    std::array<CanvasLine,8> feedback_;
    std::array<std::size_t,8> delays_{};
    std::array<std::array<std::size_t,4>,2> inputDelays_{};
    std::array<std::array<std::size_t,2>,2> cloudDelays_{};
    std::array<std::array<float,8>,2> gains_{},excitation_{};
    std::array<float,8> damping_{};
    std::array<float,2> dampingCoefficients_{},inputLow_{},cloudLow_{};
    std::array<std::array<float,4>,2> pitchLow_{};
    float highpassCoefficient_{},cloudHighpassCoefficient_{},pitchLowpassCoefficient_{};
    std::array<double,8> oscillatorSin_{},oscillatorCos_{},rotationSin_{},rotationCos_{};
};
}
