// Offline original-DSP test oracle only. Never included by the authored core.
#include "PurpleRealtime.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <memory>
#include <cstdlib>
struct Oracle {
 HMODULE module=nullptr;
 std::unique_ptr<unsigned char[]> object,backing;
 romnezia::purple::MT mt;
 std::array<unsigned char,0x690> pristine{};
 std::array<unsigned char,0x698> controlImage{};
 unsigned long long frame=0;
 int sourceResetDraws=3;
 unsigned rateValue=48000;float liveSpeed=100,liveTolerance=50,liveMix=100;
 std::array<float,25> slots{};
 template<class T>T fn(unsigned rva) const noexcept { return reinterpret_cast<T>(reinterpret_cast<unsigned char*>(module)+rva); }
 void* dsp()const noexcept{return object.get()+0x68;}
 void* controls()const noexcept{return backing.get()+0x2a8;}
 void* storage()const noexcept{return object.get()+0x7f0;}
 void* candidate()const noexcept{return backing.get()+0x940;}
 bool prepare(float speed,float tolerance,unsigned seed,float mix=100.f,unsigned rate=48000) {
  romnezia::purple::FloatEnvironment env;
  object=std::make_unique<unsigned char[]>(0x200000);backing=std::make_unique<unsigned char[]>(0x200000);
  fn<void(*)(void*,void*)>(0x1000)(object.get(),backing.get());
  fn<void(*)(void*,void*,float)>(0x158e0)(backing.get()+0x20,controls(),static_cast<float>(rate));
  fn<void(*)(void*,void*,float)>(0x14db0)(dsp(),controls(),static_cast<float>(rate));
  fn<void(*)(void*,int)>(0x17a50)(object.get()+0x68+0x210,static_cast<int>(rate));
  fn<void(*)(void*,int)>(0x13db0)(candidate(),static_cast<int>(rate));
  // Original ParamCalc update is required: its Mix routing stores are outside
  // the individual Speed/Tolerance setters. Converted native slot units follow
  // retained public-to-native parameter observations (chromatic=7, formant=64).
  std::array<float,25> current{0,0,0,0,64,1,0,7,1,1,1,1,1,1,1,1,1,1,1,1,0,127,speed,tolerance,std::floor((mix/100.f)*126.f+.5f)};
  slots=current;rateValue=rate;liveSpeed=speed;liveTolerance=tolerance;liveMix=mix;
  std::array<float,25> previous{};previous.fill(-10000);
  std::array<int,25> integers{},priorIntegers{};priorIntegers.fill(-10000);
  for(unsigned n=0;n<25;++n)integers[n]=static_cast<int>(current[n]);
  fn<int(*)(void*,void*,int,const float*,const float*,const int*,const int*,int)>(0x1130)(object.get(),backing.get(),static_cast<int>(rate),previous.data(),current.data(),priorIntegers.data(),integers.data(),25);
  // Parameter arithmetic, without a plugin wrapper or any hardware/stream API.
  fn<void(*)(void*,float,int)>(0x19400)(backing.get()+0x2a8+0xac,speed,1);
  fn<void(*)(void*,float,int)>(0x9980)(backing.get()+0x2a8+0x278,tolerance,1);
  fn<void(*)(void*,void*,void*)>(0x17c50)(object.get()+0x278,backing.get()+0x354,dsp());
  std::memcpy(pristine.data(),candidate(),pristine.size());
  std::memcpy(controlImage.data(),controls(),controlImage.size());
  mt.reset(seed);std::srand(1);for(int n=0;n<82;++n)std::rand();frame=0;
  return true;
 }
 void process(const float* source,float* output,unsigned count) {
  romnezia::purple::FloatEnvironment env;
  if(frame==0){std::srand(1);for(int n=0;n<82;++n)std::rand();}
  for(unsigned n=0;n<count;++n) {
   const auto in=static_cast<float>(static_cast<double>(source?source[n]:0.f)+mt.next());
   float pair[]{in,0,in,0};
   const auto due=fn<int(*)(void*,void*,void*,float*)>(0x14e30)(dsp(),controls(),storage(),pair);
   if(due)fn<void(*)(void*,void*,void*,void*)>(0x14ee0)(dsp(),controls(),storage(),candidate());
   if(output){output[2*n]=pair[1];output[2*n+1]=pair[3];}
   ++frame;
  }
 }
 bool update(float speed,float tolerance,float mix) {
  romnezia::purple::FloatEnvironment env;
  if(!std::isfinite(speed)||!std::isfinite(tolerance)||!std::isfinite(mix)||speed<50||speed>100||tolerance<50||tolerance>100||mix<1||mix>100)return false;
  const auto index=std::floor((mix/100.f)*126.f+.5f);
  const bool sc=speed!=liveSpeed,tc=tolerance!=liveTolerance,dirty=sc||tc||index!=slots[24];
  liveSpeed=speed;liveTolerance=tolerance;liveMix=mix;
  if(!dirty)return true;
  const auto previous=slots;slots[22]=speed;slots[23]=tolerance;slots[24]=index;
  std::array<int,25> oldIntegers{},integers{};
  for(unsigned n=0;n<25;++n){oldIntegers[n]=static_cast<int>(previous[n]);integers[n]=static_cast<int>(slots[n]);}
  std::memcpy(controls(),controlImage.data(),controlImage.size());
  fn<int(*)(void*,void*,int,const float*,const float*,const int*,const int*,int)>(0x1130)(object.get(),backing.get(),static_cast<int>(rateValue),previous.data(),slots.data(),oldIntegers.data(),integers.data(),25);
  if(sc)fn<void(*)(void*,float,int)>(0x19400)(backing.get()+0x354,speed,1);
  if(tc)fn<void(*)(void*,float,int)>(0x9980)(backing.get()+0x520,tolerance,1);
  std::memcpy(controlImage.data(),controls(),controlImage.size());
  std::memcpy(candidate(),pristine.data(),pristine.size());
  fn<void(*)(void*,void*,void*)>(0x17c50)(object.get()+0x278,backing.get()+0x354,dsp());
  return true;
 }
 ~Oracle(){if(module)FreeLibrary(module);}
};
#define API extern "C" __declspec(dllexport)
API void* original_create(const wchar_t* path,float speed,float tolerance,unsigned seed) noexcept {
 try { auto value=std::make_unique<Oracle>();value->module=LoadLibraryW(path);if(!value->module)return nullptr;value->prepare(speed,tolerance,seed);return value.release(); }catch(...){return nullptr;}
}
API void original_destroy(void* p) noexcept {delete static_cast<Oracle*>(p);}
API void original_process(void* p,const float* input,float* output,unsigned count) noexcept {static_cast<Oracle*>(p)->process(input,output,count);}
API void original_diag(void* p,unsigned char* output) noexcept {std::memcpy(output,static_cast<Oracle*>(p)->dsp(),0x810);}

API void original_begin(void* p) noexcept { auto& o=*static_cast<Oracle*>(p);std::memcpy(o.candidate(),o.pristine.data(),o.pristine.size());std::memcpy(o.controls(),o.controlImage.data(),o.controlImage.size());o.fn<void(*)(void*,void*,void*)>(0x17c50)(o.object.get()+0x278,o.backing.get()+0x354,o.dsp());for(int n=1;n<o.sourceResetDraws;++n)std::rand(); }
API void original_controls(void* p,unsigned char* output) noexcept {std::memcpy(output,static_cast<Oracle*>(p)->controls(),0x400);}

API void original_parameter(void* p,int index,float value) noexcept {auto& o=*static_cast<Oracle*>(p);if(index==23||index==32)o.sourceResetDraws=value==126?5:3;romnezia::purple::FloatEnvironment env;o.fn<void(*)(void*,void*,void*,int,float)>(0x2f20)(o.backing.get()+0x8a0,o.backing.get()+0x20,o.controls(),index,value);o.fn<void(*)(void*,void*,void*)>(0x17c50)(o.object.get()+0x278,o.backing.get()+0x354,o.dsp());std::memcpy(o.controlImage.data(),o.controls(),o.controlImage.size());}

API void* original_create_mixed(const wchar_t* path,float speed,float tolerance,float mix,unsigned seed) noexcept {try {auto value=std::make_unique<Oracle>();value->module=LoadLibraryW(path);if(!value->module)return nullptr;value->prepare(speed,tolerance,seed,mix);return value.release();}catch(...){return nullptr;}}

API void* original_create_rate(const wchar_t* path,float speed,float tolerance,float mix,unsigned seed,unsigned rate) noexcept {
 try{auto value=std::make_unique<Oracle>();value->module=LoadLibraryW(path);if(!value->module)return nullptr;value->prepare(speed,tolerance,seed,mix,rate);return value.release();}catch(...){return nullptr;}
}
// Component test only: original candidate hold-cache receives an explicit Q16
// input. This is not an untouched full-audio reference or captured-state claim.
API int original_pitch(void* p,int q16) noexcept {
 auto& o=*static_cast<Oracle*>(p);romnezia::purple::FloatEnvironment env;
 std::memcpy(o.candidate(),o.pristine.data(),o.pristine.size());
 auto* state=static_cast<int*>(o.candidate());
 for(unsigned offset:{0x80u,0x84u,0x88u,0x8cu,0x198u,0x19cu})state[offset/4]=0;
 state[0x1a0/4]=q16;state[0x294/4]=1;
 std::memset(o.dsp(),0,8);
 o.fn<void(*)(void*,void*,void*,void*)>(0x13dc0)(o.object.get()+0x68+0x50,o.controls(),o.dsp(),o.candidate());
 int result;std::memcpy(&result,o.object.get()+0x68+0x14,4);return result;
}
API void original_config(void* p,unsigned char* filter,unsigned char* candidate) noexcept {
 auto& o=*static_cast<Oracle*>(p);std::memcpy(filter,o.backing.get()+0x2a8+0x1c,144);std::memcpy(candidate,o.pristine.data(),0x690);
}

API void original_process_stereo(void* p,const float* source,float* output,unsigned count) noexcept {
 auto& o=*static_cast<Oracle*>(p);romnezia::purple::FloatEnvironment env;
 if(o.frame==0){std::srand(1);for(int n=0;n<82;++n)std::rand();}
 for(unsigned n=0;n<count;++n){
  const auto noise=o.mt.next();
  const auto left=static_cast<float>(static_cast<double>(source?source[n*2]:0.f)+noise);
  const auto right=static_cast<float>(static_cast<double>(source?source[n*2+1]:0.f)+noise);
  float pair[]{left,0,right,0};
  const auto due=o.fn<int(*)(void*,void*,void*,float*)>(0x14e30)(o.dsp(),o.controls(),o.storage(),pair);
  if(due)o.fn<void(*)(void*,void*,void*,void*)>(0x14ee0)(o.dsp(),o.controls(),o.storage(),o.candidate());
  if(output){output[n*2]=pair[1];output[n*2+1]=pair[3];}++o.frame;
 }
}

API int original_update(void* p,float speed,float tolerance,float mix) noexcept {return static_cast<Oracle*>(p)->update(speed,tolerance,mix);}
