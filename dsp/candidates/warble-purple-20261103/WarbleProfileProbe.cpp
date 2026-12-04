#include "WarblePurpleNative.h"
#define API extern "C" __declspec(dllexport)
using romnezia::purple::warble::WarbleNative;
API void* warble_create() noexcept { try { return new WarbleNative; } catch(...) { return nullptr; } }
API void warble_destroy(void* p) noexcept { delete static_cast<WarbleNative*>(p); }
API int warble_prepare(void* p,float speed,float tolerance,unsigned seed) noexcept {
 return p&&static_cast<WarbleNative*>(p)->prepare(48000.,{speed,tolerance,100.f},seed,4096);
}
API int warble_process(void* p,const float* input,float* output,unsigned frames) noexcept {
 return p&&static_cast<WarbleNative*>(p)->process(input,output,frames);
}
API void warble_diagnostics(void* p,romnezia::purple::Diagnostics* out) noexcept {
 if(p&&out)*out=static_cast<WarbleNative*>(p)->diagnostics();
}

API int warble_prepare_mixed(void* p,float speed,float tolerance,float mix,unsigned seed) noexcept {return p&&static_cast<WarbleNative*>(p)->prepare(48000.,{speed,tolerance,mix},seed,4096);}

API int warble_prepare_rate(void* p,unsigned rate,float speed,float tolerance,float mix,unsigned seed) noexcept {return p&&static_cast<WarbleNative*>(p)->prepare(rate,{speed,tolerance,mix},seed,4096);}

API int warble_process_stereo(void* p,const float* left,const float* right,float* outLeft,float* outRight,unsigned frames) noexcept {return p&&static_cast<WarbleNative*>(p)->processStereo(left,right,outLeft,outRight,frames);}

API int warble_update(void* p,float speed,float tolerance,float mix) noexcept {return p&&static_cast<WarbleNative*>(p)->setSettings({speed,tolerance,mix});}
