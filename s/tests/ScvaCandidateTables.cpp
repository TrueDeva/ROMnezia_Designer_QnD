#include "ScvaMapping.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace qnd {
// The complete owner-table reader is used by parked SCVA qualification.
ScvaFilterTables ScvaFilterTables::read(std::span<const std::byte> b) {
    if(b.size()!=27347456)throw std::runtime_error("SCVA filter image rejected");
    auto byte=[&](size_t p){if(p>=b.size())throw std::runtime_error("SCVA table bounds");return std::to_integer<uint32_t>(b[p]);};
    auto word=[&](size_t p){return byte(p)|(byte(p+1)<<8);};
    auto dword=[&](size_t p){return word(p)|(word(p+2)<<16);};
    const size_t pe=dword(0x3c),sections=pe+24+word(pe+20);
    auto offset=[&](size_t rva)->size_t {
        for(size_t i=0;i<word(pe+6);++i){size_t s=sections+i*40,va=dword(s+12),n=dword(s+16);
            if(rva>=va&&rva-va<n)return dword(s+20)+rva-va;}
        throw std::runtime_error("SCVA table RVA rejected");
    };
    auto load=[&](auto& a,size_t rva,int width,bool sign=false){size_t p=offset(rva);
        for(size_t i=0;i<a.size();++i){auto v=width==1?byte(p+i):width==2?word(p+i*2):dword(p+i*4);
            const int decoded=sign && width==2 && v>=0x8000U
                ? int(v)-0x10000 : int(v);
            a[i]=decoded;}};
    auto loadFloat=[&](auto& a,size_t rva){size_t p=offset(rva);
        for(size_t i=0;i<a.size();++i)a[i]=std::bit_cast<float>(dword(p+i*4));};
    ScvaFilterTables t;
    load(t.keyDepth,0x1a02a20,2,true);load(t.keyRate,0x1a03920,1);
    t.acceptedKeyRate.resize(32768);load(t.acceptedKeyRate,0x1a03920,1);
    load(t.tvfReleaseRateKey,0x1a03620,1);t.tvfReleaseRateKeyPresent=true;
    load(t.lfoSine,0x19a1740,1);load(t.lfoRates,0x19a2790,2);t.lfoRatesPresent=true;
    load(t.lfoPitchDepths,0x19a2690,2);load(t.lfoDelays,0x1a2590,2);
    load(t.lfoWaveMap,0x187ae0,1);load(t.lfoWavetable,0x1a17f0,2,true);
    auto tva=std::make_shared<ScvaTvaTables>();
    load(tva->rateKey,0x1a023a0,1);load(tva->releaseKey,0x1a020a0,1);
    load(tva->levelKey,0x1a026a0,1);load(tva->velocityCurve,0x19a2b00,1);
    load(tva->levelCurve,0x19a2a00,2);load(tva->amplitudeHigh,0x19a2ba0,2);
    load(tva->amplitudeLow,0x19a2da0,2);tva->levelTablesPresent=true;
    load(tva->shape,0x19a7a90,2);
    load(t.rates,0x19a2900,2);load(t.rateOut,0x19a3060,2);
    load(t.scale,0x19a28e8,1);load(t.shape,0x19a2890,1);
    load(t.depth,0x19a2f00,2);load(t.reso,0x19a2b88,2,true);
    load(t.warp,0x19a83d0,2);load(t.ceiling,0x19a7ed0,2);
    load(t.qLp,0x19a7cd0,2);load(t.qT6,0x19a7fd0,2);
    load(t.exp,0x1986420,4);load(t.types,0x1987b00,4);
    loadFloat(t.tvfStabilityLimit,0x1986860);
    t.tvfStabilityLimitPresent=true;
    load(t.tvfRampRate,0x19a7a00,2);
    load(t.tvfRampModeFlags,0x19ab678,4);
    load(t.rampDividerFlags,0x19a84d8,4);
    load(t.rampCounterMasks,0x1a03e00,1);
    std::array<float,1> rampZeroOutput{},rampOutputScale{};
    loadFloat(rampZeroOutput,0x1a04160);loadFloat(rampOutputScale,0x1a04178);
    t.rampZeroOutput=rampZeroOutput[0];t.rampOutputScale=rampOutputScale[0];
    t.tvfRampTablesPresent=true;
    if(t.exp[0]!=131072 || t.exp[256]!=262144 || t.ceiling[64]*4!=245760 || t.rateOut[128]!=256 ||
       t.lfoRates[127]!=13107 || t.lfoPitchDepths[6]!=60 || t.lfoWaveMap[0]!=0)
        throw std::runtime_error("SCVA filter table identity mismatch");
    if(tva->shape.front()!=0 || tva->shape.back()!=65535 ||
       !std::is_sorted(tva->shape.begin(),tva->shape.end()))
        throw std::runtime_error("SCVA TVA shape table identity mismatch");
    if(std::abs(t.tvfStabilityLimit.front()-1.998F)>1.e-5F ||
       std::abs(t.tvfStabilityLimit.back()-0.8281705F)>1.e-5F)
        throw std::runtime_error("SCVA TVF stability table identity mismatch");
    if(t.tvfRampRate!=std::array<int,11>{4095,2048,1024,682,512,409,341,292,256,227,204} ||
       t.tvfRampModeFlags!=std::array<int,4>{2,0,4,4} ||
       t.rampDividerFlags!=std::array<int,4>{0,8,16,24} ||
       t.rampCounterMasks!=std::array<int,4>{0,7,31,127} ||
       std::bit_cast<std::uint32_t>(t.rampZeroOutput)!=0x3727c5acU ||
       std::bit_cast<std::uint32_t>(t.rampOutputScale)!=0x38800000U)
        throw std::runtime_error("SCVA TVF control-ramp table identity mismatch");
    for(std::size_t key=0;key<128U;++key)
        if(t.tvfReleaseRateKey[key]!=t.keyRate[key])
            throw std::runtime_error("SCVA TVF Release row-0 table identity mismatch");
    for(std::size_t i=0;i<t.tvfStabilityLimit.size();++i)
        if(!std::isfinite(t.tvfStabilityLimit[i]) || t.tvfStabilityLimit[i]<=0.0F ||
           (i>0U && t.tvfStabilityLimit[i]>t.tvfStabilityLimit[i-1U]))
            throw std::runtime_error("SCVA TVF stability table ordering mismatch");
    t.tva=std::move(tva);
    return t;
}
} // namespace qnd
