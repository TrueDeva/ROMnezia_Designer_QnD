// Local verification bridge only; the header has no ABI/runtime dependency.
#include "PurpleRealtime.h"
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
using romnezia::purple::Octaver;
API void* purple_create() noexcept { try { return new Octaver; } catch(...) { return nullptr; } }
API void purple_destroy(void* p) noexcept { delete static_cast<Octaver*>(p); }
API unsigned purple_object_bytes() noexcept { return sizeof(Octaver); }
API int purple_prepare(void* p,unsigned profile,unsigned seed,unsigned maxBlock) noexcept {
    return p&&static_cast<Octaver*>(p)->prepare(48000.,static_cast<romnezia::purple::Profile>(profile),seed,maxBlock);
}
API int purple_process(void* p,const float* input,float* output,unsigned frames) noexcept {
    if(!p) return 0;
    const auto environment=_mm_getcsr(); insideCallback=true;
    const auto result=static_cast<Octaver*>(p)->process(input,output,frames); insideCallback=false;
    return result&&environment==_mm_getcsr();
}
API void purple_diagnostics(void* p,romnezia::purple::Diagnostics* out) noexcept {
    if(p&&out) *out=static_cast<Octaver*>(p)->diagnostics();
}
API void purple_allocations(std::uint64_t* a,std::uint64_t* d) noexcept { *a=allocations; *d=deallocations; }
API unsigned purple_fp_get() noexcept { return _mm_getcsr(); }
API void purple_fp_set(unsigned value) noexcept { _mm_setcsr(value); }

// Exercise unsupported-domain rejection without exposing private product state.
API int purple_bad_prepare(void* p,double rate,unsigned profile) noexcept {
    return p&&static_cast<Octaver*>(p)->prepare(rate,static_cast<romnezia::purple::Profile>(profile),1);
}

// Bounded component probes for retained state comparison, outside product API.
API void* purple_candidate_create() noexcept {
    try { auto* p=new romnezia::purple::Candidate; p->reset(); return p; } catch(...) { return nullptr; }
}
API void purple_candidate_destroy(void* p) noexcept { delete static_cast<romnezia::purple::Candidate*>(p); }
API void purple_candidate_reset(void* p) noexcept { static_cast<romnezia::purple::Candidate*>(p)->reset(); }
API void purple_candidate_enqueue(void* p,int a,int b,int flag) noexcept {
    insideCallback=true; static_cast<romnezia::purple::Candidate*>(p)->enqueue(a,b,flag); insideCallback=false;
}
API int purple_candidate_value(void* p,int a,int b) noexcept {
    insideCallback=true; const auto v=static_cast<romnezia::purple::Candidate*>(p)->value(a,b); insideCallback=false; return v;
}
API void purple_candidate_copy(void* p,std::int32_t* output) noexcept {
    std::memcpy(output,static_cast<romnezia::purple::Candidate*>(p)->state.data(),0x690);
}
API void* purple_detector_create() noexcept {
    try { auto* p=new romnezia::purple::Detector; romnezia::purple::FloatEnvironment fp; p->prepare(); return p; } catch(...) { return nullptr; }
}
API void purple_detector_destroy(void* p) noexcept { delete static_cast<romnezia::purple::Detector*>(p); }
API void purple_detector_process(void* p,float raw,float gain,int draw) noexcept {
    insideCallback=true; romnezia::purple::FloatEnvironment fp;
    static_cast<romnezia::purple::Detector*>(p)->process(raw,gain,draw); insideCallback=false;
}
API void purple_detector_copy(void* p,float* history,std::int32_t* words,std::uint64_t* wide) noexcept {
    const auto& d=*static_cast<romnezia::purple::Detector*>(p);
    std::memcpy(history,d.history.data(),24*sizeof(float));
    const std::int32_t values[]{d.positive,d.negative,d.amplitude,d.polarity,d.crossings,d.previous,static_cast<int>(d.cursor),d.crossingHistory[d.cursor]};
    std::memcpy(words,values,sizeof values); wide[0]=d.intervals;wide[1]=d.pending;wide[2]=d.word;wide[3]=d.packed();
}
