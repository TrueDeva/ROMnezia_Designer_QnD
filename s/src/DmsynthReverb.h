// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qnd {
inline constexpr int dmsynthWin98Type=25;

// Independently implemented from the pinned numerical/dataflow evidence.
// Win98 defaults: 22050 Hz, input 0 dB, Mix -10 dB, 1000 ms, HF ratio .001.
// No DLL, source PCM, copied SDK implementation or runtime coefficient model.
// See docs/master-effects/dmsynth-win98.md for provenance and wrapper limits.
class DmsynthWords {
public:
    void prepare(std::size_t count) {data_.resize(count);epochs_.resize(count);reset();}
    void reset() noexcept {++epoch_;}
    std::int32_t read(std::size_t i) const noexcept {return epochs_[i]==epoch_?data_[i]:0;}
    void write(std::size_t i,std::int32_t v) noexcept {data_[i]=v;epochs_[i]=epoch_;}
    std::size_t bytes() const noexcept {return data_.capacity()*sizeof(std::int32_t)+epochs_.capacity()*sizeof(std::uint64_t);}
private:
    std::vector<std::int32_t> data_;
    std::vector<std::uint64_t> epochs_;
    std::uint64_t epoch_{};
};

class DmsynthNative {
public:
    using Word=std::int32_t;
    struct Frame {Word left,right;};
    static Word add(Word a,Word b) noexcept {return std::bit_cast<Word>(std::uint32_t(a)+std::uint32_t(b));}
    static Word sub(Word a,Word b) noexcept {return std::bit_cast<Word>(std::uint32_t(a)-std::uint32_t(b));}
    static Word multiply(Word a,Word b) noexcept {return std::bit_cast<Word>(std::uint32_t(a)*std::uint32_t(b));}
    static Word shift(Word v) noexcept {return Word(v>=0?std::int64_t(v)/32768:-((-std::int64_t(v)+32767)/32768));}
    static Word product(Word a,Word b) noexcept {return shift(multiply(a,b));}
    static Word nativeOutput(Word v) noexcept {return std::clamp(std::clamp(v,Word(-32768),Word(32767))*2,Word(-32767),Word(32767));}
    static Word direct(Word input) noexcept {return product(input,31086);}
    void prepare() {large_.prepare(0x4000);a_.prepare(0x800);b_.prepare(0x800);reset();}
    void reset() noexcept {large_.reset();a_.reset();b_.reset();i_=j_=0;}
    std::size_t preparedBytes() const noexcept {return large_.bytes()+a_.bytes()+b_.bytes();}
    Frame process(Word left,Word right) noexcept {
        const auto ia=(i_+2860)&0x3fff,ib=(i_+4504+1)&0x3fff;
        const auto id=(i_+3404+2)&0x3fff,ic=(i_+5356+3)&0x3fff;
        const auto su=(j_+554)&0x7ff,sv=(j_+658)&0x7ff;
        const Word ra=large_.read(ia),rb=large_.read(ib),rd=large_.read(id),rc=large_.read(ic);
        const Word u0=a_.read(su),u1=a_.read((su+1)&0x7ff),v0=b_.read(sv),v1=b_.read((sv+1)&0x7ff);
        const Word p=shift(add(multiply(rb,20252),multiply(u0,30044)));
        const Word d=shift(sub(multiply(u1,30044),multiply(ra,20252)));
        const Word q=shift(add(multiply(rc,20252),multiply(v0,29559)));
        const Word e=shift(sub(multiply(v1,29559),multiply(rd,20252)));
        a_.write(j_,add(ra,product(20252,d)));a_.write((j_+1)&0x7ff,sub(rb,product(20252,p)));
        b_.write(j_,add(rd,product(20252,e)));b_.write((j_+1)&0x7ff,sub(rc,product(20252,q)));
        large_.write(ia,p);large_.write(ib,d);large_.write(id,q);large_.write(ic,e);
        // Ordered writes use the next-frame tap (+4 dwords), including aliases.
        const Word x=product(left,7893),y=product(right,7893);
        const Word w0=add(shift(add(multiply(13096,p),multiply(13096,large_.read((i_+2860+4)&0x3fff)))),x);
        const Word w1=add(shift(add(multiply(11514,large_.read(ib)),multiply(11514,large_.read((i_+4504+5)&0x3fff)))),y);
        const Word w2=sub(shift(add(multiply(12550,q),multiply(12550,large_.read((i_+3404+6)&0x3fff)))),y);
        const Word w3=add(shift(add(multiply(10771,large_.read((i_+5356+7)&0x3fff)),multiply(10771,large_.read(ic)))),x);
        large_.write(i_,w0);large_.write((i_+1)&0x3fff,w1);large_.write((i_+2)&0x3fff,w2);large_.write((i_+3)&0x3fff,w3);
        i_=(i_-4)&0x3fff;j_=(j_-2)&0x7ff;
        return {add(q,p),add(d,e)};
    }
private:
    DmsynthWords large_,a_,b_;
    std::size_t i_{},j_{};
};

// Causal windowed-sinc rate bridge, exclusively on the effect send/return.
// Tables and storage are prepared off-thread. Fractional phase survives every
// callback; unity-rate processing bypasses both FIRs for native-core tests.
class DmsynthCore {
public:
    void prepare(double rate) {
        rate_=std::isfinite(rate)?std::clamp(rate,8000.,768000.):44100.;
        input_.prepare(rate_,22050.,1);output_.prepare(22050.,rate_,-1);
        native_.prepare();reset();
    }
    void select(int) noexcept {reset();}
    void reset() noexcept {native_.reset();input_.reset();output_.reset();phase_=0;updates_=0;}
    std::size_t preparedBytes() const noexcept {return native_.preparedBytes()+input_.bytes()+output_.bytes();}
    std::uint64_t updateCount() const noexcept {return updates_;}
    static std::int32_t quantize(double v) noexcept {
        // Native pre-helper mixer units: half-scale relative to final PCM16.
        if(!std::isfinite(v))return 0;
        return std::int32_t(std::clamp(v*16384.,-32768.,32767.));
    }
    std::array<float,2> process(float left,float right) noexcept {
        if(rate_==22050.)return tick(left,right);
        input_.push(left,right);phase_+=22050.;
        while(phase_>=rate_) {
            phase_-=rate_;const auto v=input_.read(phase_/22050.);
            const auto wet=tick(v[0],v[1]);output_.push(wet[0],wet[1]);
        }
        return output_.read(phase_/rate_);
    }
private:
    std::array<float,2> tick(double left,double right) noexcept {
        const auto v=native_.process(quantize(left),quantize(right));++updates_;
        // Return only, before native direct addition and output clipping.
        // This Designer routing is separate from full-native PCM equivalence.
        return {float(v.left)/16384.f,float(v.right)/16384.f};
    }
    class Fir {
    public:
        void prepare(double source,double destination,int direction) {
            taps_=int(std::ceil(64*std::max(1.,source/destination)));if(taps_%2)taps_++;
            std::size_t size=1;while(size<std::size_t(taps_+4))size*=2;mask_=size-1;
            for(auto& line:history_)line.resize(size);epochs_.resize(size);
            table_.resize(std::size_t(phases+1)*std::size_t(taps_));
            const double cutoff=.46*std::min(1.,destination/source),pi=3.14159265358979323846;
            for(int p=0;p<=phases;++p) {
                double sum=0;for(int t=0;t<taps_;++t) {
                    const double x=t-taps_*.5-direction*double(p)/phases,z=x/(taps_*.5);
                    const double window=std::abs(z)<=1?.42+.5*std::cos(pi*z)+.08*std::cos(2*pi*z):0;
                    const double h=(x==0?2*cutoff:std::sin(2*pi*cutoff*x)/(pi*x))*window;
                    table_[std::size_t(p*taps_+t)]=float(h);sum+=h;
                }
                for(int t=0;t<taps_;++t)table_[std::size_t(p*taps_+t)]/=float(sum);
            }reset();
        }
        void reset() noexcept {++epoch_;head_=0;}
        void push(float l,float r) noexcept {
            history_[0][head_]=std::isfinite(l)?l:0;history_[1][head_]=std::isfinite(r)?r:0;
            epochs_[head_]=epoch_;head_=(head_+1)&mask_;
        }
        std::array<float,2> read(double fraction) const noexcept {
            const double at=std::clamp(fraction,0.,1.)*phases;const int p=std::min(phases-1,int(at));
            const float blend=float(at-p);double l=0,r=0;
            for(int t=0;t<taps_;++t) {
                const auto index=(head_-1-std::size_t(t))&mask_;if(epochs_[index]!=epoch_)continue;
                const auto a=table_[std::size_t(p*taps_+t)],b=table_[std::size_t((p+1)*taps_+t)];
                const double h=a+(b-a)*blend;l+=history_[0][index]*h;r+=history_[1][index]*h;
            }return {float(l),float(r)};
        }
        std::size_t bytes() const noexcept {return (history_[0].capacity()+history_[1].capacity()+table_.capacity())*sizeof(float)+epochs_.capacity()*sizeof(std::uint64_t);}
    private:
        static constexpr int phases=128;
        int taps_{};std::size_t head_{},mask_{};std::uint64_t epoch_{};
        std::array<std::vector<float>,2> history_;std::vector<std::uint64_t> epochs_;std::vector<float> table_;
    };
    double rate_{44100},phase_{};
    std::uint64_t updates_{};
    DmsynthNative native_;Fir input_,output_;
};
}
