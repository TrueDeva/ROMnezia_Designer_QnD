#include "VscMapping.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <vector>

namespace qnd {
gehenna::adel::backends::Sc88PreparedDryWave prepareVscPcmWave(
    std::span<const std::byte,16> d,std::span<const std::byte> pcm) {
    using namespace gehenna::adel::backends;
    const auto byte=[&](size_t i){return std::to_integer<unsigned>(d[i]);};
    const auto start=byte(1)|(byte(2)<<8)|(byte(3)<<16);
    const auto length=byte(6)|(byte(7)<<8),loop=byte(8)|(byte(9)<<8),mode=byte(10);
    if(start>=pcm.size() || length>pcm.size()-start || length<2 ||
       (mode!=0 && mode!=2) || (mode==0 && (loop==0 || loop>=length)))
        throw std::runtime_error("VSC waveform bounds rejected");
    Sc88PreparedDryWave wave;
    const float gain=std::sqrt(float(byte(0))/127.f);
    wave.points.reserve(length);
    for(size_t p=0;p<length;++p)
        wave.points.push_back(float(static_cast<int8_t>(std::to_integer<uint8_t>(pcm[start+p])))/128.f*gain);
    wave.deltas.assign(length,0);
    wave.predictorScale=1.f;wave.rootKey=uint8_t(byte(11));wave.absolutePcm=true;
    // VSC.vxd 001ade2b..001ade63 sets start=length-loop-1, end=length-1.
    // 001b3291..001b32a0 wraps AT end; the last point is an interpolation guard.
    wave.playbackMode=mode==2?Sc88SamplePlaybackMode::oneShot:Sc88SamplePlaybackMode::forwardLoop;
    wave.loopStartPoint=mode==2?0:length-loop-1;wave.qndVscEnd=length-1;
    return wave;
}
VscNativeTables VscNativeTables::load(const std::filesystem::path& path) {
    std::ifstream stream(path,std::ios::binary|std::ios::ate);
    if(!stream || stream.tellg()!=974114)
        throw std::runtime_error("VSC needs the exact local VSC.vxd mapping tables");
    std::vector<unsigned char> b(974114);
    stream.seekg(0);
    if(!stream.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(b.size())) ||
       juce::SHA256(b.data(),b.size()).toHexString()!=
       "c3319959859469ada4718d1af6a03bdb5559ad006b728070ef8ac867908bc439")
        throw std::runtime_error("VSC needs the exact local VSC.vxd mapping tables (module is read as data only)");
    const auto u16=[&](size_t p)->uint16_t {if(p+2>b.size())throw std::runtime_error("VSC table bounds");return b[p]|(uint16_t(b[p+1])<<8);};
    const auto u32=[&](size_t p)->uint32_t {return u16(p)|(uint32_t(u16(p+2))<<16);};
    // Exact-image LE layout. Resolve source-list relocations directly, avoiding
    // the old lx-loader export's missing aliases. No module loading/execution.
    const auto h=u32(60),page=u32(h+0x28),pages=u32(h+0x14);
    if(h!=0xb8 || page!=512 || pages!=1719 || u32(h+0x80)!=0x16e00)
        throw std::runtime_error("VSC LE geometry rejected");
    const auto fp=h+u32(h+0x68),fr=h+u32(h+0x6c);
    std::map<uint32_t,uint32_t> targets;size_t sources=0;
    for(uint32_t p=0;p<pages;++p) {
        size_t k=fr+u32(fp+p*4),end=fr+u32(fp+(p+1)*4);
        if(end>b.size() || k>end)throw std::runtime_error("VSC fixup bounds");
        while(k<end) {
            const auto kind=b.at(k++),flags=b.at(k++);
            if((flags&15)!=0 || ((kind&15)!=7 && (kind&15)!=8))throw std::runtime_error("VSC fixup type");
            const bool list=(kind&32)!=0;
            const int count=list?b.at(k++):1;
            const auto source=list?0:static_cast<int16_t>(u16(k));if(!list)k+=2;
            const auto object=(flags&64)?u16(k):b.at(k);k+=(flags&64)?2:1;
            const auto offset=(flags&16)?u32(k):u16(k);k+=(flags&16)?4:2;
            if(object<1 || object>2)throw std::runtime_error("VSC fixup object");
            for(int i=0;i<count;++i) {
                const auto s=list?static_cast<int16_t>(u16(k)):source;if(list)k+=2;
                targets[0x100000+p*page+s]=object*0x100000+offset;++sources;
            }
        }
        if(k!=end)throw std::runtime_error("VSC fixup length");
    }
    if(sources!=17418)throw std::runtime_error("VSC fixup count");
    const auto fileOffset=[](uint32_t address)->size_t {
        if(address<0x100000 || address>=0x1d6b98)throw std::runtime_error("VSC table address");
        return address-0xe9200;
    };
    const auto f32=[&](uint32_t a){const auto value=std::bit_cast<float>(u32(fileOffset(a)));if(!std::isfinite(value))throw std::runtime_error("VSC nonfinite table");return value;};
    VscNativeTables result;
    for(size_t i=0;i<129;++i)result.cutoff[i]=f32(0x1a2d78+uint32_t(i)*4);
    for(size_t i=0;i<128;++i)result.velocityDepth[i]=f32(0x1a2f7c+uint32_t(i)*4);
    for(size_t curve=0;curve<5;++curve) {
        const auto a=targets.at(0x1a1eb0+uint32_t(curve)*4);
        for(size_t n=0;n<128;++n) {
            const auto value=b.at(fileOffset(a)+n);
            if(value>127)throw std::runtime_error("VSC velocity curve bounds");
            result.velocityCurves[curve][n]=value;
        }
    }
    for(size_t curve=0;curve<10;++curve) {
        const auto a=targets.at(0x1a387c+uint32_t(curve)*4);
        for(size_t n=0;n<128;++n)result.filterKeyCurves[curve][n]=u16(fileOffset(a)+n*2);
    }
    for(size_t curve=0;curve<4;++curve) {
        const auto a=targets.at(0x1a2c4c+uint32_t(curve)*4);
        for(size_t n=0;n<128;++n)result.pitchCurves[curve][n]=f32(a+uint32_t(n)*4);
    }
    return result;
}
VscFilterRecipe VscNativeTables::filterRecipe(std::span<const uint8_t,92> raw) const {
    if(raw[36]>=velocityCurves.size() || raw[40]>=filterKeyCurves.size())
        throw std::runtime_error("VSC filter curve selector rejected");
    VscFilterRecipe result;result.cutoffCurve=cutoff;result.baseHz=cutoff[raw[37]&127];
    for(size_t n=0;n<128;++n) {
        // FUN_001AF8CF: curve selection matters (several selectors alias).
        result.keyCents[n]=(int(filterKeyCurves[raw[40]][n])-16384)*.390625f*(int(raw[41])-64)*.1f;
        // FUN_001AFB96: depth is partial +0x3D, NOT +0x2C.
        result.velocityDepthCents[n]=std::clamp(
            (int(raw[61])-64)*velocityDepth[velocityCurves[raw[36]][n]]*.1f,-9600.f,9600.f);
    }
    return result;
}
gehenna::adel::backends::Sc88DryTvfParameters vscFilterParameters(
    const VscFilterRecipe& recipe,std::span<const uint8_t,92> raw,
    double rate,uint8_t note,uint8_t velocity) noexcept {
    using namespace gehenna::adel::backends;
    Sc88DryTvfParameters result;
    result.mode=raw[39]==0?Sc88DryTvfParameters::Mode::lowPass:
        raw[39]==1?Sc88DryTvfParameters::Mode::highPass:Sc88DryTvfParameters::Mode::bypass;
    // Full-rate native caps (FUN_001B21AD). Host rate is separate from the
    // 44.1 kHz VSC voice clock; low host rates still need a stable filter.
    const double cap=std::min(raw[39]==1?2000.:7000.,rate*.45);
    const auto hz=[&](double envelope){
        const double cents=std::clamp(recipe.keyCents[note]+envelope*recipe.velocityDepthCents[velocity],-9600.,9600.);
        return std::clamp(recipe.baseHz*std::exp2(cents/1200.),10.,cap);
    };
    result.initialCutoffHz=hz(0.);
    for(size_t i=0;i<5;++i) {
        result.stageCutoffHz[i]=hz((int(raw[45+i]&127)-64)/64.);
        // Existing alpha timing is retained; native cadence remains a separate
        // evidence gate, not claimed fixed by this target/units correction.
        result.stageSeconds[i]=sc88EnvelopeTimeSeconds(raw[50+i]);
    }
    result.resonanceQ=std::clamp(.707+std::abs(int(raw[38])-64)/16.,.5,8.);
    return result;
}
}
