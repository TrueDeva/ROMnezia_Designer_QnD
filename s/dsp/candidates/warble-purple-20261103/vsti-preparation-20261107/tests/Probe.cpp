// Local verification bridge only; the header has no ABI/runtime dependency.
#include "../include/WarblePurpleProfile.h"
#include "../include/OctaverFourRates.h"
#include <cstdlib>
#include <new>
#include <malloc.h>

namespace {
thread_local bool insideCallback=false;
thread_local std::uint64_t allocations=0,deallocations=0;
}
void* operator new(std::size_t n) { if(insideCallback) ++allocations; if(auto* p=std::malloc(n?n:1)) return p; throw std::bad_alloc(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if(insideCallback&&p) ++deallocations; std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p,std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p,std::size_t) noexcept { ::operator delete(p); }
void* operator new(std::size_t n,std::align_val_t alignment) { if(insideCallback) ++allocations; if(auto* p=_aligned_malloc(n?n:1,static_cast<std::size_t>(alignment))) return p; throw std::bad_alloc(); }
void* operator new[](std::size_t n,std::align_val_t a) { return ::operator new(n,a); }
void operator delete(void* p,std::align_val_t) noexcept { if(insideCallback&&p) ++deallocations; _aligned_free(p); }
void operator delete[](void* p,std::align_val_t a) noexcept { ::operator delete(p,a); }
void operator delete(void* p,std::size_t,std::align_val_t a) noexcept { ::operator delete(p,a); }
void operator delete[](void* p,std::size_t,std::align_val_t a) noexcept { ::operator delete(p,a); }

#define API extern "C" __declspec(dllexport)
using romnezia::purple::warble::WarblePurpleProfile;
API void* adapter_create() noexcept {try{return new WarblePurpleProfile;}catch(...){return nullptr;}}
API void adapter_destroy(void* p) noexcept {delete static_cast<WarblePurpleProfile*>(p);}
API int adapter_prepare(void* p,unsigned rate,float speed,float tolerance,float mix,int bypass,unsigned seed,unsigned block) noexcept {return p&&static_cast<WarblePurpleProfile*>(p)->prepare(rate,{speed,tolerance,mix,bypass!=0},seed,block);}
API int adapter_update(void* p,float speed,float tolerance,float mix,int bypass) noexcept {insideCallback=true;const auto result=static_cast<WarblePurpleProfile*>(p)->setParameters({speed,tolerance,mix,bypass!=0});insideCallback=false;return result;}
API int adapter_reset(void* p) noexcept {return p&&static_cast<WarblePurpleProfile*>(p)->reset();}
API int adapter_process(void* p,const float* l,const float* r,float* ol,float* orr,unsigned frames) noexcept {
 if(!p)return 0;const auto saved=_mm_getcsr();insideCallback=true;const auto result=static_cast<WarblePurpleProfile*>(p)->processStereo(l,r,ol,orr,frames);insideCallback=false;return result&&saved==_mm_getcsr();
}
API unsigned adapter_latency(void* p) noexcept {return static_cast<WarblePurpleProfile*>(p)->latencyFrames();}
API unsigned adapter_size() noexcept {return sizeof(WarblePurpleProfile);}
API double adapter_presence(void* p) noexcept {return static_cast<WarblePurpleProfile*>(p)->activePresence();}
API void adapter_stats(void* p,romnezia::purple::Diagnostics* out) noexcept {if(p&&out)*out=static_cast<WarblePurpleProfile*>(p)->diagnostics();}
API void adapter_allocations(std::uint64_t* a,std::uint64_t* d) noexcept {*a=allocations;*d=deallocations;}
API unsigned adapter_fp_get() noexcept {return _mm_getcsr();}
API void adapter_fp_set(unsigned value) noexcept {_mm_setcsr(value);}

using romnezia::purple::rates::OctaverFourRates;
API void* octave_create() noexcept {try{return new OctaverFourRates;}catch(...){return nullptr;}}
API void octave_destroy(void* p) noexcept {delete static_cast<OctaverFourRates*>(p);}
API int octave_prepare(void* p,unsigned rate,unsigned profile,unsigned seed,unsigned block) noexcept {return p&&static_cast<OctaverFourRates*>(p)->prepare(rate,static_cast<romnezia::purple::Profile>(profile),seed,block);}
API int octave_process(void* p,const float* in,float* out,unsigned frames) noexcept {if(!p)return 0;const auto saved=_mm_getcsr();insideCallback=true;const auto result=static_cast<OctaverFourRates*>(p)->process(in,out,frames);insideCallback=false;return result&&saved==_mm_getcsr();}
API void octave_stats(void* p,romnezia::purple::Diagnostics* out) noexcept {if(p&&out)*out=static_cast<OctaverFourRates*>(p)->diagnostics();}
API unsigned octave_size() noexcept {return sizeof(OctaverFourRates);}
API void octave_allocations(std::uint64_t* a,std::uint64_t* d) noexcept {*a=allocations;*d=deallocations;}
API unsigned octave_fp_get() noexcept {return _mm_getcsr();}
API void octave_fp_set(unsigned v) noexcept {_mm_setcsr(v);}
