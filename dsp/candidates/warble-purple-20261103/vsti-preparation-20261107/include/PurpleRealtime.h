#pragma once
// Authored Octaver Purple DSP. No vendor runtime, framework or file dependency.
// Build with strict IEEE float semantics (/fp:strict; no fast math or FMA).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <xmmintrin.h>

namespace romnezia::purple {
inline float f(double v) noexcept { return static_cast<float>(v); }
inline float add(float a, float b) noexcept { return a + b; }
inline float sub(float a, float b) noexcept { return a - b; }
inline float mul(float a, float b) noexcept { return a * b; }
inline std::int32_t signedWord(std::uint32_t x) noexcept {
    std::int32_t result; std::memcpy(&result, &x, sizeof result); return result;
}
inline std::int32_t truncFloat(float x) noexcept {
    return _mm_cvtt_ss2si(_mm_set_ss(x));
}
inline std::int32_t wrappedProduct(std::int32_t a, std::int32_t b) noexcept {
    return signedWord(static_cast<std::uint32_t>(a) * static_cast<std::uint32_t>(b));
}
struct FloatEnvironment final {
    unsigned saved = _mm_getcsr();
    FloatEnvironment() noexcept { _mm_setcsr((saved & ~0xe040u) | 0x1f80u); }
    ~FloatEnvironment() noexcept { _mm_setcsr(saved); }
    FloatEnvironment(const FloatEnvironment&) = delete;
};

struct MT final {
    std::array<std::uint32_t, 624> words{};
    unsigned index = 624;
    void reset(std::uint32_t seed) noexcept {
        words[0] = seed; index = 624;
        for (unsigned i = 1; i < 624; ++i)
            words[i] = 1812433253u * (words[i-1] ^ (words[i-1] >> 30)) + i;
    }
    double next() noexcept {
        if (index == 624) {
            for (unsigned i = 0; i < 624; ++i) {
                auto z = (words[i] & 0x80000000u) | (words[(i+1)%624] & 0x7fffffffu);
                words[i] = words[(i+397)%624] ^ (z >> 1) ^ ((z & 1) ? 0x9908b0dfu : 0);
            }
            index = 0;
        }
        auto v = words[index++]; v ^= v >> 11; v ^= (v << 7) & 0x9d2c5680u;
        v ^= (v << 15) & 0xefc60000u; v ^= v >> 18;
        return (static_cast<double>(v) - 2147483647.5) * 4.6566128741615946e-21;
    }
};
struct CRT final {
    std::uint32_t state = 1;
    void reset() noexcept { state = 1; for (unsigned n=0;n<82;++n) next(); }
    int next() noexcept { state = state * 214013u + 2531011u; return (state >> 16) & 32767; }
};

struct Detector final {
    std::array<float,30> coefficients{};
    std::array<float,3> smoothing{};
    std::array<float,24> history{};
    std::array<std::int32_t,2048> crossingHistory{};
    std::int32_t positive=0, negative=0, amplitude=0, polarity=0, crossings=0, previous=0;
    unsigned cursor=0;
    std::uint64_t intervals=0, pending=0, word=1;
    float peak=0;
    void prepare() noexcept {
        *this = Detector{};
        const auto q = f(1 / std::sqrt(2.0));
        auto biquad = [q](double hz, bool high) noexcept {
            const auto k=f(std::tan(hz*3.141592653589793/48000.0));
            const auto ratio=k/q, square=mul(k,k), den=add(add(ratio,1),square);
            const auto b0=high?1.f:square, b1=high?-2.f:mul(add(k,k),k);
            const auto a1=add(sub(1,square),sub(1,square));
            const auto a2=-add(sub(1,ratio),square);
            return std::array<float,5>{b0/den,b1/den,b0/den,a1/den,a2/den};
        };
        const auto lp=biquad(450,false), hp=biquad(140,true);
        for(unsigned s=0;s<6;++s) {
            const auto& c=s<3?lp:hp;
            for(unsigned k=0;k<5;++k) coefficients[s*5+k]=c[k];
        }
        const auto k=f(std::tan(100*3.141592653589793/48000.0)), den=add(k,1);
        const std::array<float,5> one{k/den,k/den,0,sub(1,k)/den,0};
        for(unsigned j=0;j<5;++j) coefficients[20+j]=one[j];
        const auto exponent=f(44100.f/48000.f);
        smoothing={f(std::pow(.998291015625,exponent)),f(std::pow(.998291015625,exponent)),f(std::pow(.9921875,exponent))};
    }
    void process(float raw,float gain,int randomValue) noexcept {
        const auto scaled=mul(raw,32768);
        peak=std::max(std::abs(scaled),mul(peak,.99951171875f));
        const auto effective=mul(scaled,f(static_cast<double>(gain)+(randomValue-16384)*1e-16));
        auto x=effective; std::int32_t serial=0;
        for(unsigned s=0;s<6;++s) {
            if(s==5) { serial=truncFloat(x); x=effective; }
            const auto at=s*4, ci=s*5;
            const auto a=history[at], b=history[at+1], z=history[at+2], w=history[at+3];
            auto y=add(mul(coefficients[ci+1],a),mul(coefficients[ci],x));
            y=add(mul(coefficients[ci+2],b),y); y=add(mul(coefficients[ci+3],z),y);
            y=add(mul(coefficients[ci+4],w),y);
            history[at]=x; history[at+1]=a; history[at+2]=y; history[at+3]=z; x=y;
        }
        const auto parallel=truncFloat(x);
        positive=std::max(truncFloat(mul(f(positive),smoothing[0])),serial);
        negative=std::max(truncFloat(mul(f(negative),smoothing[1])),signedWord(0u-static_cast<std::uint32_t>(serial)));
        const auto absParallel=parallel<0?signedWord(0u-static_cast<std::uint32_t>(parallel)):parallel;
        amplitude=std::max(absParallel,truncFloat(mul(f(amplitude),smoothing[2])));
        word=(word+4)&0x3ffc;
        if(wrappedProduct(previous,parallel)<=0 && (previous|parallel)!=0) crossings=(crossings+1)&4095;
        previous=parallel; cursor=(cursor-1)&2047; crossingHistory[cursor]=crossings;
        if(amplitude<=0) { intervals=pending=0; polarity=0; word|=1; }
        else if(polarity) {
            pending+=0x4000;
            if(signedWord(0u-static_cast<std::uint32_t>(serial))>=truncFloat(mul(f(negative),.75f))) polarity=0;
        } else {
            pending+=0x4000000;
            if(serial>=truncFloat(mul(f(positive),.75f))) { intervals=pending; pending=0; polarity=1; }
        }
        word|=intervals;
    }
    std::uint64_t packed() const noexcept {
        const auto delta=(crossingHistory[cursor]-crossingHistory[(cursor+crossings)&2047])&0xffc;
        return word | (delta>=0x4c?2:0);
    }
};

// Fixed-size state words preserve the independently verified candidate layout.
struct Candidate final {
    std::array<std::int32_t,0x690/4> state{};
    int get(unsigned at) const noexcept { return state[at/4]; }
    void put(unsigned at,int v) noexcept { state[at/4]=v; }
    void reset() noexcept {
        state.fill(0);
        for(unsigned at=0;at<0x80;at+=4) put(at,-1);
        for(unsigned at=0x98;at<0x198;at+=4) put(at,-1);
        for(unsigned at=0x1b4;at<0x1f4;at+=4) put(at,-1);
        put(0x1a0,-1); put(0x280,48); put(0x284,960); put(0x290,960); put(0x294,1);
        constexpr int configuration[]{0,3,5,3,3,4};
        for(unsigned i=0;i<6;++i) put(0x2a8+i*4,configuration[i]);
    }
    void enqueue(int first,int second,int flag) noexcept {
        const auto index=static_cast<unsigned>(get(0x80));
        put(index*4,signedWord((static_cast<std::uint32_t>(first)&65535u)|((static_cast<std::uint32_t>(second)&65535u)<<16)));
        put(0x80,(index+1)&31); put(0x88,flag);
    }
    int inRange(int v) const noexcept { return v>get(0x284)||v<get(0x280)?-4:v; }
    int choose(int first,int second,int previous) noexcept {
        const auto slot=get(0x274), prior=(slot-1)&7;
        put(0x274,(slot+1)&7); put(0x1b4+slot*4,first); put(0x1d4+slot*4,second);
        if(first<0) { for(auto base:{0x1f4,0x214,0x234,0x254}) put(base+slot*4,0); return first; }
        const auto a=first+second, b=second+get(0x1b4+prior*4), c=a+get(0x1f4+prior*4), d=b+get(0x214+prior*4);
        const int values[]{a,b,c,d}; const unsigned bases[]{0x1f4,0x214,0x234,0x254};
        const unsigned scratch[]{0x610,0x630,0x650,0x670};
        for(unsigned j=0;j<4;++j) { put(bases[j]+slot*4,values[j]); for(unsigned k=0;k<8;++k) put(scratch[j]+k*4,get(bases[j]+k*4)); }
        auto hist=[this,slot](unsigned base,int lag) noexcept { return get(base+((slot-lag)&7)*4); };
        const auto pa=hist(0x610,1), pb=hist(0x630,1), stable=get(0x2b8)&31, doubled=get(0x2bc)&31;
        if(previous<0) {
            auto value=-1, mode=0;
            if(std::abs(a-pa)<(pa>>stable)&&std::abs(pa-hist(0x610,2))<(hist(0x610,2)>>stable)) value=a;
            else if(std::abs(b-pb)<(pb>>stable)&&std::abs(pb-hist(0x630,2))<(hist(0x630,2)>>stable)) { value=b; mode=1; }
            else if(std::abs(hist(0x610,3)-pa)<((hist(0x610,2)+pa)>>doubled)&&std::abs(hist(0x610,2)-a)<((pa+a)>>doubled)) value=pa+a;
            else if(std::abs(hist(0x630,3)-pb)<((hist(0x630,2)+pb)>>doubled)&&std::abs(hist(0x630,2)-b)<((pb+b)>>doubled)) { value=pb+b; mode=1; }
            put(0x278,0); if(value==-1) return -1;
            put(0x1b0,mode); put(0x27c,0); return inRange(value);
        }
        const auto mature=get(0x1ac), mode=get(0x1b0);
        const auto threshold=static_cast<std::uint32_t>(previous)>>(get(0x2ac)&31);
        const int differences[]{std::abs(a-previous),std::abs(b-previous),std::abs(c-previous),std::abs(d-previous)};
        if(mature<=5) {
            if(static_cast<unsigned>(differences[mode?1:0])<threshold) {
                put(0x27c,0); put(0x1b0,mode?1:0); put(0x278,0);
                const auto chosen=mode?b:a; return chosen>=0?inRange(chosen):chosen;
            }
            auto value=-1, selectedMode=0;
            if(std::abs(a-pa)<(pa>>stable)) value=a;
            else if(std::abs(b-pb)<(pb>>stable)) { value=b; selectedMode=1; }
            else if(static_cast<unsigned>(std::abs(pa+a-previous))<(static_cast<unsigned>(previous)>>doubled)) value=pa+a;
            else if(static_cast<unsigned>(std::abs(pb+b-previous))<(static_cast<unsigned>(previous)>>doubled)) { value=pb+b; selectedMode=1; }
            put(0x278,0);
            if(value>=0) { put(0x1b0,selectedMode); put(0x27c,0); return inRange(value); }
            return value;
        }
        auto selected=-1; bool haveSelected=false;
        for(unsigned j=0;j<2;++j) {
            const auto which=mode?1-static_cast<int>(j):static_cast<int>(j);
            if(static_cast<unsigned>(differences[which])<threshold) { selected=values[which]; haveSelected=true; put(0x1b0,which); put(0x27c,0); break; }
        }
        if(!haveSelected) for(unsigned j=0;j<2;++j) {
            const auto which=mode?3-static_cast<int>(j):2+static_cast<int>(j);
            if(static_cast<unsigned>(differences[which])<threshold) {
                const auto direct=which==2?a:b, last=which==2?pa:pb; auto value=values[which], count=0;
                if(std::abs(direct-last)<(last>>(get(0x2b0)&31))) { const auto old=get(0x27c); count=old+1; if(old>=11) value=direct; }
                put(0x27c,count); put(0x1b0,which-2); selected=value; haveSelected=true; break;
            }
        }
        if(haveSelected) {
            if(selected>=0&&mature>=41&&static_cast<unsigned>(std::abs(selected-previous))>(static_cast<unsigned>(previous)>>1)) selected=previous;
            if(selected>=get(0x280)&&selected<=get(0x284)) { put(0x278,0); return selected; }
        }
        const auto old=get(0x278); put(0x278,old+1); return get(0x1a4)>50||old>=3?-1:0;
    }
    int value(int gate0=0,int gate1=0) noexcept {
        put(0x288,gate0); put(0x28c,gate1);
        if(gate0||gate1) {
            const auto result=gate0?-2:-3, cursor=get(0x198);
            if(get(0x98+((cursor-1)&63)*4)>=0) { put(0x98+cursor*4,result); put(0x198,(cursor+1)&63); }
            put(0x84,get(0x80)); put(0x1a0,result);
        } else for(unsigned n=0;n<32;++n) {
            const auto at=get(0x84); if(at==get(0x80)) break;
            put(0x84,(at+1)&31);
            const auto previous=get(0x98+((get(0x198)-1)&63)*4);
            const auto pair=static_cast<std::uint32_t>(get(at*4));
            const auto first=static_cast<int>(static_cast<std::int16_t>(pair&65535)), second=static_cast<int>(static_cast<std::int16_t>(pair>>16));
            const auto selected=choose(first,second,previous);
            if(selected&&(previous&selected)>=0) { const auto cursor=get(0x198); put(0x98+cursor*4,selected); put(0x198,(cursor+1)&63); }
        }
        const auto cursor=get(0x198);
        if(cursor==get(0x19c)) { const auto result=get(0x1a0); return get(0x294)?result:std::min(result,0); }
        put(0x19c,cursor); auto result=get(0x98+((cursor-1)&63)*4);
        if(result<0) { put(0x1a8,0); put(0x1ac,0); }
        else {
            const auto mature=std::min(get(0x1ac)+get(0x1a8),200); put(0x1ac,mature);
            if(!get(0x1a8)) { put(0x1a8,1); put(0x1ac,0); }
            auto count=1;
            if(mature>=2) for(int lag=2;lag<=16;++lag) {
                if(result>=get(0x290)) break; const auto past=get(0x98+((cursor-lag)&63)*4);
                if(past<0) break; result+=past; ++count;
            }
            result=wrappedProduct(result,65536/count+((count==9||count==10||count==11)?1:0));
        }
        put(0x1a0,result); return result;
    }
};

enum class Profile : unsigned { Menace, Scream, Destroy, BeyondRecognition };
struct Diagnostics final {
    std::uint64_t frames=0, candidateCalls=0, invalidInputs=0;
    std::int64_t firstPositive=-1;
    std::int32_t lastCandidate=-1;
    std::array<std::int32_t,4> target{};
    std::int32_t filtered=0,crossings=0;
    float gain=1, readerFader=0;
};
class Octaver final {
public:
    // Off-audio-thread preparation, including exact fresh reference warmup.
    // Fixed 48kHz mono core; one instance per independently owned mono stream.
    bool prepare(double rate,Profile profile,std::uint32_t seed,unsigned maximumBlock=4096) noexcept;
    // Allocation/lock/I/O-free and block-partition independent. In-place allowed.
    // nullptr input means silence; output must be valid for nonzero frame count.
    bool process(const float* input,float* output,unsigned frames) noexcept;
    const Diagnostics& diagnostics() const noexcept { return stats; }
private:
    struct Head { float position=0,increment=0,phase=0,windowStep=0; };
    Detector detector;
    Candidate candidate;
    MT mt;
    CRT crt;
    std::array<float,65536> audioRing{};
    std::array<float,1537> windowTable{};
    std::array<Head,4> heads{};
    std::array<int,4> target{},latched{};
    Diagnostics stats{};
    bool ready=false,active=false;
    unsigned maximumBlock=0,headIndex=0;
    int coarse=0,formant=0,gainQ11=0,quantInput=0,quantTarget=0,applied=0,smoothed=0,status=0;
    bool quantValid=false;
    float gain=1,envelope=0,period=0,maxPeriod=0,x=0,y=0,cursor=0;
    int stride=256,windowStep=2333;
    float fader=0,readerGain=0,mixAlpha=0,dry=1,wet=0,pendingWet=0,pendingDry=0;
    std::uint64_t absolute=0,sourceFrame=0;
    int ratio(int periodQ0,int cents) const noexcept;
    int pitchQ11(int cents) const noexcept { return truncFloat(mul(2048,f(std::pow(2.0,-cents/1200.0)))); }
    void controller() noexcept;
    void gate(std::int64_t frame,const std::array<int,4>& q) noexcept;
    void advanceHeads() noexcept;
    float sumHeads() const noexcept;
    float feed(float sample) noexcept;
    float sample(float input) noexcept;
};

inline int Octaver::ratio(int periodQ0,int cents) const noexcept {
    const auto p=mul(f(periodQ0),.0625f), pitch=f(std::pow(2.,-cents/1200.));
    const auto formantRatio=formant?4.f:1.f;
    const auto cap=std::min(mul(sub(mul(p,pitch),1),4),add(p,p)/formantRatio);
    return cap<=0?0:truncFloat(393216.f/cap);
}
inline void Octaver::controller() noexcept {
    const auto word=detector.packed();
    auto signed12=[](std::uint64_t v) noexcept { const auto k=static_cast<int>(v&4095); return (k&2048)?k-4096:k; };
    candidate.enqueue(signed12(word>>26),signed12(word>>14),word&1);
    const auto q16=candidate.value(); stats.lastCandidate=q16; ++stats.candidateCalls;
    if(q16>0) {
        const auto next=std::min(mul(f(q16),1.f/65536),maxPeriod);
        period=period<next?std::min(add(period,120),next):period>next?std::max(sub(period,120),next):period;
    }
    target[0]=truncFloat(mul(period,16));
    if(q16<=0) return;
    if(!active) { active=true; stats.firstPositive=static_cast<std::int64_t>(sourceFrame); }
    const auto pitch=static_cast<int>(6900.+1200.*std::log2(48000./(q16/65536.)/440.));
    const auto selector=pitch+coarse*100;
    if(!quantValid||(std::abs(selector-quantTarget)>=50&&std::abs(selector-quantInput)>=25)) {
        quantInput=selector; quantTarget=static_cast<int>(std::floor((selector+50)/100.))*100;
    }
    quantValid=true; const auto raw=quantTarget-coarse*100-pitch;
    if(raw==0) applied=smoothed=0;
    else {
        smoothed=smoothed<raw?std::min(smoothed+1,raw):smoothed>raw?std::max(smoothed-1,raw):smoothed;
        applied=applied<smoothed?std::min(applied+1,smoothed):applied>smoothed?std::max(applied-1,smoothed):applied;
    }
    const auto cents=coarse*100+applied;
    target[1]=pitchQ11(cents); target[2]=formant?1024:256; target[3]=ratio(target[0],cents);
}
inline void Octaver::gate(std::int64_t frame,const std::array<int,4>& q) noexcept {
    const auto x0=x, entryY=y; auto x7=x0;
    if(x0>=0&&x0>=entryY) { x7=sub(x0,mul(f(q[0]),.0625f)); cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+29504)&65535)),x0); latched=q; stride=q[2]; windowStep=q[3]; }
    auto y0=entryY; const auto eligible=entryY>=0||status==0;
    if(entryY>=0) { status=0; y0=add(y0,mul(mul(f(latched[1]),f(latched[0])),-1.f/32768)); }
    auto& selected=heads[headIndex];
    if(eligible&&selected.phase>=-30) { selected={cursor,f(stride/256.),-1536,f(windowStep/256.)}; headIndex=(headIndex+1)&3; status=-1536; }
    // Delayed x branch occurs after the read/head advancement in sample().
    x=x7; y=y0;
}
inline void Octaver::advanceHeads() noexcept {
    for(auto& h:heads) if(h.phase<0) { h.position=add(h.position,h.increment); if(h.position>=65536) h.position=sub(h.position,65536); h.phase=add(h.phase,h.windowStep); }
}
inline float Octaver::sumHeads() const noexcept {
    float total=0;
    for(const auto& h:heads) if(h.phase<0) {
        const auto at=truncFloat(h.position); const auto index=(static_cast<unsigned>(at)+35072)&65535;
        const auto a=audioRing[index], b=audioRing[(index+1)&65535];
        const auto value=add(a,mul(sub(h.position,f(at)),sub(b,a)));
        const auto wp=add(h.phase,1536);
        const auto wi=truncFloat(wp);
        const auto wa=windowTable[static_cast<unsigned>(wi)], wb=windowTable[static_cast<unsigned>(wi)+1];
        const auto weight=add(wa,mul(sub(wp,f(wi)),sub(wb,wa)));
        total=add(total,mul(value,weight));
    }
    return total;
}
inline float Octaver::feed(float input) noexcept {
    if(absolute>=290&&(absolute-290)%289==0) {
        if(absolute>=96000) controller();
        const auto peak=truncFloat(envelope); const auto wanted=peak<=255?0:peak<1024?8192:std::min(8192,33554432/peak);
        gainQ11+=static_cast<int>((static_cast<std::int64_t>(wanted-gainQ11)*25797)>>16); gain=f(gainQ11/2048.); crt.next();
    }
    const auto r1=crt.next(),r2=crt.next(),r3=crt.next();
    const auto direct=f(static_cast<double>(input)+mt.next());
    const auto raw=f(static_cast<double>(direct)+((r1-16384)+(r2-16384))*.5e-16);
    audioRing[static_cast<unsigned>(absolute-96000)&65535]=raw;
    detector.process(raw,gain,r3);
    envelope=std::max(std::abs(mul(input,32768)),mul(envelope,.9995513558387756f));
    ++absolute; return direct;
}
inline bool Octaver::prepare(double rate,Profile profile,std::uint32_t seed,unsigned block) noexcept {
    ready=false;
    if(rate!=48000.||static_cast<unsigned>(profile)>3||block==0||block>65536) return false;
    FloatEnvironment environment;
    detector.prepare(); candidate.reset(); mt.reset(seed); crt.reset(); audioRing.fill(0); heads.fill({}); stats={};
    maximumBlock=block; headIndex=0; coarse=(profile==Profile::Menace||profile==Profile::BeyondRecognition)?-12:12;
    formant=(profile==Profile::Destroy||profile==Profile::BeyondRecognition)?62:0;
    active=quantValid=false; gainQ11=quantInput=quantTarget=applied=smoothed=status=0;
    gain=1; envelope=x=y=cursor=fader=wet=pendingWet=pendingDry=0; dry=1; absolute=sourceFrame=0;
    period=mul(mul(f(std::pow(2.,1.75)),1603.6363525390625f),1.f/64);
    maxPeriod=mul(f(std::pow(2.,1.75)),f(48000.f/27.5f));
    const auto q0=truncFloat(mul(period,16)); target={q0,pitchQ11(coarse*100),formant?1024:256,ratio(q0,coarse*100)};
    latched={q0,2048,256,2333}; stride=256; windowStep=2333;
    const auto angle=f(2*3.141592653589793);
    // Native/reference cos receives a double whose argument was rounded to
    // float first. std::cos(float) selects cosf and changes output by one ULP.
    for(unsigned i=0;i<1536;++i) windowTable[i]=f(std::cos(static_cast<double>(f(mul(f(i),angle)/1536)))*(-.5)+.5);
    windowTable[1536]=0;
    mixAlpha=f(1-std::exp(-1000/(static_cast<double>(7.728600025177002f)*48000.)));
    const auto gainAlpha=sub(1,f(std::exp((-1./48000.)/.01))); readerGain=0;
    for(unsigned n=0;n<96000;++n) readerGain=add(readerGain,mul(sub(1,readerGain),gainAlpha));
    const std::array<int,4> neutral{q0,2048,256,2333};
    for(std::int64_t frame=-96000;frame<0;++frame) {
        feed(0); const auto oldX=x, oldY=y; gate(frame,neutral); advanceHeads();
        if(oldX<oldY&&x>=0) { cursor=sub(f(static_cast<unsigned>((static_cast<std::uint64_t>(frame)+29504)&65535)),x); x=sub(x,mul(f(q0),.0625f)); }
        x=add(x,1); y=add(y,1);
    }
    candidate.reset(); for(int i=0;i<(formant?5:3);++i) crt.next();
    ready=true; stats.target=target; return true;
}
inline float Octaver::sample(float input) noexcept {
    if(!std::isfinite(input)) { input=0; ++stats.invalidInputs; }
    const auto direct=feed(input); if(active) fader=std::min(1.f,add(fader,1.f/1920));
    const auto oldX=x, oldY=y;
    const std::array<int,4> neutral{1348,2048,256,2333};
    gate(static_cast<std::int64_t>(sourceFrame),sourceFrame==0?neutral:target);
    const auto delayed=mul(audioRing[static_cast<unsigned>(sourceFrame-960)&65535],0);
    const auto reader=add(mul(sub(sumHeads(),delayed),fader),delayed);
    advanceHeads();
    if(oldX<oldY&&x>=0) { cursor=sub(f(static_cast<unsigned>((sourceFrame+29504)&65535)),x); x=sub(x,mul(f(target[0]),.0625f)); latched=target; stride=target[2]; windowStep=target[3]; }
    x=add(x,1); y=add(y,1);
    if(sourceFrame==0) latched=target;
    const auto wetTarget=pendingWet,dryTarget=pendingDry;
    if(sourceFrame>=237&&(sourceFrame-237)%289==0) { pendingWet=truncFloat(envelope)>255?1.f:0.f; pendingDry=1-pendingWet; }
    const auto dn=add(dry,mul(sub(dryTarget,dry),mixAlpha)),wn=add(wet,mul(sub(wetTarget,wet),mixAlpha));
    dry=dn==dry?dryTarget:dn; wet=wn==wet?wetTarget:wn;
    const auto output=add(mul(direct,dry),mul(mul(reader,readerGain),wet));
    ++sourceFrame; stats.frames=sourceFrame; stats.target=target; stats.gain=gain; stats.readerFader=fader;
    stats.filtered=detector.previous; stats.crossings=detector.crossings;
    return output;
}
inline bool Octaver::process(const float* input,float* output,unsigned frames) noexcept {
    if(!ready||frames>maximumBlock||(frames&&!output)) return false;
    FloatEnvironment environment;
    for(unsigned n=0;n<frames;++n) { const auto value=input?input[n]:0.f; output[n]=sample(value); }
    return true;
}
} // namespace romnezia::purple
