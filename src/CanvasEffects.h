// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qnd {
// Independent Designer DSP. SC-55 observations constrain control laws, not
// these delay geometries, damping filters or diffusion networks. No ROM or
// third-party device kernel is included. See docs/master-effects/implementation.md.
inline constexpr int canvasFirstType = 5, canvasLastType = 13;
inline constexpr int canvasEffectiveTime(int raw) noexcept {
    return std::min(95, (227 * std::clamp(raw, 0, 127)) / 256);
}
inline constexpr int canvasFeedbackTarget(int raw) noexcept {
    return std::min(191, 2 * std::clamp(raw, 0, 127));
}
inline float canvasCycleGain(int raw) noexcept {
    const int f = std::min(95, std::clamp(raw, 0, 127));
    if (f == 0) return 0;
    if (f == 95) return .7299373487622334f;
    // The measured fit covers 32..94. The low-range interpolation is a
    // Designer choice and is not used by the shipped presets.
    if (f < 32) return float(f) * (.007686540562686866f * 32 - .00020726659695887098f) / 32;
    return .007686540562686866f * float(f) - .00020726659695887098f;
}

class CanvasLine {
public:
    void prepare(std::size_t capacity) { data_.assign(std::max(std::size_t(8),capacity),0); stamps_.assign(data_.size(),0); reset(); }
    void reset() noexcept { position_=0; ++epoch_; }
    std::size_t preparedBytes() const noexcept { return data_.capacity()*sizeof(float)+stamps_.capacity()*sizeof(std::uint64_t); }
    float read(std::size_t delay) const noexcept {
        const auto index=(position_+data_.size()-std::clamp(delay,std::size_t(1),data_.size()-1))%data_.size();
        return stamps_[index]==epoch_?data_[index]:0.f;
    }
    float interpolated(float delay) const noexcept {
        delay=std::clamp(delay,1.f,float(data_.size()-2));
        const auto whole=std::size_t(delay);const float fraction=delay-float(whole);
        const auto a=read(whole),b=read(whole+1);return a+(b-a)*fraction;
    }
    void write(float value) noexcept {
        data_[position_]=value;stamps_[position_]=epoch_;
        if(++position_==data_.size())position_=0;
    }
private:
    std::vector<float> data_;
    // Logical clearing is constant-time on Panic/preset switches. A uint64
    // epoch cannot wrap during a practical product lifetime.
    std::vector<std::uint64_t> stamps_;
    std::size_t position_{};
    std::uint64_t epoch_{};
};

class CanvasDelay {
public:
    void prepare(double rate) { rate_=rate;line_.prepare(std::size_t(std::ceil(rate*.46))+8); }
    void reset() noexcept { line_.reset(); }
    std::size_t preparedBytes() const noexcept { return line_.preparedBytes(); }
    std::array<float,2> process(float input,int rawTime,int rawFeedback,bool panning) noexcept {
        const auto full=std::max(std::size_t(2),std::size_t(std::lround(rate_*.0035*std::clamp(rawTime,1,127))));
        const float cycle=line_.read(full);
        const std::array<float,2> wet=panning?std::array<float,2>{line_.read(full/2),cycle}:std::array<float,2>{cycle,cycle};
        line_.write(input+canvasCycleGain(rawFeedback)*cycle);
        return wet;
    }
private:
    double rate_{44100};
    CanvasLine line_;
};

struct CanvasPreset {
    const char* name;
    std::array<float,4> combMs;
    std::array<float,4> diffuserMs;
    float decaySeconds, dampingHz, diffusion, returnGain;
    int time, feedback;
};
// Geometry and decay constants below are deliberately authored presets, not
// measured SC-55 taps or hardware RT60. All return faders leave them unchanged.
inline constexpr std::array<CanvasPreset,9> canvasPresets {{
    {"Canvas Room 1",{17.3f,21.1f,25.7f,29.9f},{2.1f,1.3f,2.7f,1.7f},.55f,6500,.32f,.9f,48,0},
    {"Canvas Room 2",{23.9f,28.1f,33.7f,38.3f},{3.7f,1.9f,4.3f,2.3f},.9f,5200,.4f,1.2f,56,0},
    {"Canvas Room 3",{29.7f,37.1f,41.1f,43.7f},{5.3f,2.9f,6.1f,3.7f},1.35f,4200,.45f,1.6f,64,0},
    {"Canvas Hall 1",{37.7f,43.9f,53.3f,61.7f},{7.3f,2.9f,8.1f,3.7f},2.0f,5000,.5f,1.6f,64,0},
    {"Canvas Hall 2",{43.7f,53.3f,61.1f,71.9f},{9.7f,4.1f,11.3f,5.3f},3.1f,3800,.55f,2.3f,64,0},
    {"Canvas Plate",{19.3f,23.9f,29.7f,37.1f},{4.7f,1.7f,5.3f,2.3f},1.8f,9500,.65f,2.1f,64,0},
    {"Canvas Delay",{},{},0,0,0,.5f,64,64},
    {"Canvas Panning Delay",{},{},0,0,0,.5f,96,64},
    {"Canvas Moving Hall",{43.7f,53.3f,61.1f,71.9f},{9.7f,4.1f,11.3f,5.3f},3.1f,3800,.55f,2.f,64,0}
}};

class CanvasCore {
public:
    void prepare(double rate) {
        rate_=rate;delay_.prepare(rate);
        for(auto& line:comb_)line.prepare(std::size_t(std::ceil(rate*.08))+8);
        for(auto& line:diffusers_)line.prepare(std::size_t(std::ceil(rate*.015))+8);
        modulation_.prepare(std::size_t(std::ceil(rate*.025))+8);
        for(std::size_t p=0;p<canvasPresets.size();++p) {
            const auto& preset=canvasPresets[p];auto& c=configs_[p];
            const float timeScale=.5f+.5f*float(canvasEffectiveTime(preset.time))/56.f;
            for(std::size_t i=0;i<4;++i) {
                c.comb[i]=std::max(std::size_t(1),std::size_t(std::lround(preset.combMs[i]*rate*.001)));
                c.diffuser[i]=std::max(std::size_t(1),std::size_t(std::lround(preset.diffuserMs[i]*rate*.001)));
                c.feedback[i]=preset.decaySeconds>0?float(std::pow(10.,-3.*double(c.comb[i])/(rate*preset.decaySeconds*timeScale))):0;
                // DC gain is bounded per branch; fixed normalization avoids
                // note-dependent gain chasing or protection inside the network.
                c.excitation[i]=1.f-c.feedback[i];
            }
            c.damping=float(std::exp(-6.283185307179586*std::min(double(preset.dampingHz),rate*.45)/rate));
        }
        select(canvasFirstType);
    }
    void select(int type) noexcept { type_=std::clamp(type,canvasFirstType,canvasLastType);reset(); }
    std::size_t preparedBytes() const noexcept {
        std::size_t bytes=delay_.preparedBytes()+modulation_.preparedBytes();
        for(const auto& line:comb_)bytes+=line.preparedBytes();
        for(const auto& line:diffusers_)bytes+=line.preparedBytes();return bytes;
    }
    void reset() noexcept {
        for(auto& line:comb_)line.reset();for(auto& line:diffusers_)line.reset();
        delay_.reset();modulation_.reset();damping_.fill(0);phase_=0;
    }
    std::array<float,2> process(float left,float right) noexcept {
        const auto index=std::size_t(type_-canvasFirstType);const auto& p=canvasPresets[index];
        const float input=.5f*(left+right);
        if(type_==11 || type_==12) {
            auto wet=delay_.process(input,p.time,p.feedback,type_==12);
            for(auto& v:wet)v*=p.returnGain;return wet;
        }
        const auto& c=configs_[index];std::array<float,4> tap{};
        for(std::size_t i=0;i<4;++i) {
            tap[i]=comb_[i].read(c.comb[i]);
            damping_[i]=(1-c.damping)*tap[i]+c.damping*damping_[i];
            comb_[i].write(c.excitation[i]*input+c.feedback[i]*damping_[i]);
        }
        std::array<float,2> wet{.5f*(tap[0]+tap[1]-tap[2]+tap[3]),.5f*(tap[0]-tap[1]+tap[2]+tap[3])};
        for(std::size_t i=0;i<4;++i) {
            auto& value=wet[i/2];const auto d=diffusers_[i].read(c.diffuser[i]);
            const auto v=value+p.diffusion*d;value=d-p.diffusion*v;diffusers_[i].write(v);
        }
        if(type_==13) {
            const float mid=.5f*(wet[0]+wet[1]);
            const auto a=modulation_.interpolated(float(rate_)*(.012f+.0015f*float(std::sin(phase_))));
            const auto b=modulation_.interpolated(float(rate_)*(.012f+.0015f*float(std::sin(phase_+1.5707963267948966))));
            modulation_.write(mid);wet[0]=.55f*wet[0]+.45f*a;wet[1]=.55f*wet[1]+.45f*b;
            phase_+=6.283185307179586*.31/rate_;if(phase_>=6.283185307179586)phase_-=6.283185307179586;
        }
        for(auto& v:wet)v*=p.returnGain;return wet;
    }
private:
    struct Config {std::array<std::size_t,4> comb{},diffuser{};std::array<float,4> feedback{},excitation{};float damping{};};
    double rate_{44100},phase_{};
    int type_{canvasFirstType};
    std::array<Config,9> configs_;
    std::array<CanvasLine,4> comb_,diffusers_;
    CanvasDelay delay_;
    CanvasLine modulation_;
    std::array<float,4> damping_{};
};

// Two prepared banks allow smooth profile transitions with a bounded latest
// request. Never clear a bank that is still audible and never allocate here.
template<class Core, int FirstType, int LastType, bool (*available)(int) noexcept = nullptr>
class ReturnEffects {
public:
    void prepare(double rate) {
        for(auto& core:cores_)core.prepare(rate);
        fadeLength_=std::max(1,int(std::lround(rate*.05)));
        returnLength_=std::max(1,int(std::lround(rate*.02)));reset();
    }
    void reset() noexcept {
        for(auto& core:cores_)core.reset();active_=0;current_=incoming_=pending_=0;
        fading_=false;fadePosition_=0;amount_=target_=step_=0;returnRemaining_=0;
    }
    std::size_t preparedBytes() const noexcept { return sizeof(*this)+cores_[0].preparedBytes()+cores_[1].preparedBytes(); }
    void request(int type) noexcept {
        if constexpr (available != nullptr)
            if (!available(type)) type = 0;
        pending_=(type>=FirstType&&type<=LastType)?type:0;
        if(!fading_&&pending_!=current_)begin();
    }
    void process(float* left,float* right,int count,int type,float amount) noexcept {
        request(type);
        if(current_==0&&!fading_)return;
        amount=std::isfinite(amount)?std::clamp(amount,0.f,1.f):0;
        if(amount!=target_) {target_=amount;returnRemaining_=returnLength_;step_=(target_-amount_)/float(returnLength_);}
        for(int i=0;i<count;++i) {
            const auto a=current_?cores_[active_].process(left[i],right[i]):std::array<float,2>{};
            auto wet=a;
            if(fading_) {
                const auto b=incoming_?cores_[1-active_].process(left[i],right[i]):std::array<float,2>{};
                const float mix=float(++fadePosition_)/float(fadeLength_);
                wet={a[0]+(b[0]-a[0])*mix,a[1]+(b[1]-a[1])*mix};
                if(fadePosition_>=fadeLength_) {
                    active_=1-active_;current_=incoming_;fading_=false;
                    // Old state is discarded logically after it reaches zero.
                    cores_[1-active_].reset();if(pending_!=current_)begin();
                }
            }
            if(returnRemaining_>0) {amount_+=step_;if(--returnRemaining_==0)amount_=target_;}
            if(amount_!=0) {left[i]+=amount_*wet[0];right[i]+=amount_*wet[1];}
        }
    }
private:
    void begin() noexcept {
        incoming_=pending_;if(incoming_)cores_[1-active_].select(incoming_);
        fadePosition_=0;fading_=true;
    }
    std::array<Core,2> cores_;
    int active_{},current_{},incoming_{},pending_{},fadeLength_{1},fadePosition_{},returnLength_{1},returnRemaining_{};
    bool fading_{};
    float amount_{},target_{},step_{};
};
using CanvasEffects = ReturnEffects<CanvasCore, canvasFirstType, canvasLastType>;
}
