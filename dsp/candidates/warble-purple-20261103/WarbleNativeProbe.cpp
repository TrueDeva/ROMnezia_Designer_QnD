// Local test bridge; public Warble profile/core consumes authored headers only.
#include "WarbleNativeControl.h"
#define API extern "C" __declspec(dllexport)
API int warble_selector(std::int32_t* state,const std::int32_t* config,const std::int32_t* input,std::int32_t* target) noexcept {
    romnezia::purple::FloatEnvironment fp;romnezia::purple::warble::Selector selector;
    std::memcpy(selector.state.data(),state,112);const auto valid=selector.step(config,input,target);
    if(valid) std::memcpy(state,selector.state.data(),112);return valid;
}
API int warble_slew(std::int32_t* state,int desired,unsigned elapsed,int revision,float rate,int immediate,int acquireMs) noexcept {
    romnezia::purple::FloatEnvironment fp;romnezia::purple::warble::Slew slew;
    std::memcpy(slew.state.data(),state,16);const auto value=slew.step(desired,elapsed,revision,rate,immediate,acquireMs);
    std::memcpy(state,slew.state.data(),16);return value;
}
API float warble_alpha(float tolerance) noexcept { romnezia::purple::FloatEnvironment fp;return romnezia::purple::warble::toleranceAlpha(tolerance); }
API float warble_rate(float speed) noexcept { romnezia::purple::FloatEnvironment fp;return romnezia::purple::warble::speedRate(speed); }

API unsigned warble_weight(float alpha,unsigned elapsed) noexcept { romnezia::purple::FloatEnvironment fp;return romnezia::purple::warble::filterWeight(alpha,elapsed); }
