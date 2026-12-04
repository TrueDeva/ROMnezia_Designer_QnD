#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace qnd {
enum class PatchControl : unsigned { tvaAttack, tvaDecay, tvaRelease,
    tvfAttack, tvfDecay, tvfRelease, cutoff, resonance, count };
inline constexpr size_t patchControlCount = static_cast<size_t>(PatchControl::count);
inline constexpr std::array<const char*,patchControlCount> patchControlIds{
    "tva.attack","tva.decay","tva.release","tvf.attack","tvf.decay","tvf.release","tvf.cutoff","tvf.resonance"};
inline constexpr std::array<const char*,patchControlCount> patchControlNames{
    "Attack","Decay","Release","Attack","Decay","Release","Cutoff","Resonance"};
struct PatchShape {
    std::array<float,patchControlCount> values{};
    float operator[](PatchControl id) const noexcept { return values[static_cast<size_t>(id)]; }
    bool operator==(const PatchShape&) const = default;
};
enum class ControlAvailability { available, someTones, notVerified, notImplemented, notUsed };
struct ControlTarget {
    unsigned partial{};
    int keyLow=0,keyHigh=127,velocityLow=1,velocityHigh=127;
    std::vector<double> originalValues;
    std::string units,origin;
};
struct PatchControlInfo {
    ControlAvailability availability=ControlAvailability::notVerified;
    // A linked control shares one stored value with this canonical index.
    int canonical=-1;
    float minimum=-1,maximum=1,original=0;
    std::string reason="No verified parameter mapping",mappingEvidence,behaviourEvidence;
    std::string editRestriction;
    std::vector<ControlTarget> targets;
    bool enabled() const noexcept { return availability==ControlAvailability::available || availability==ControlAvailability::someTones; }
};
struct PatchControlProfile {
    std::string patchId,recipeFingerprint,adapterFingerprint;
    std::vector<std::string> sourceFingerprints;
    std::string runtimeFidelity="Parameter mapping only; original-engine audio parity is not established.";
    std::array<PatchControlInfo,patchControlCount> controls;
};
// Release editing policy, separate from evidence and legacy rendering support.
// All members of a linked value share the same editing restrictions.
inline ControlAvailability patchControlEditAvailability(const PatchControlProfile& profile,size_t index) noexcept {
    if(index>=patchControlCount)return ControlAvailability::notVerified;
    const auto& selected=profile.controls[index];
    if(!selected.editRestriction.empty())return ControlAvailability::notVerified;
    if(selected.availability!=ControlAvailability::available)return selected.availability;
    const int canonical=selected.canonical>=0?selected.canonical:int(index);
    if(canonical<0||canonical>=int(patchControlCount))return ControlAvailability::notVerified;
    const auto& owner=profile.controls[size_t(canonical)];
    if(owner.availability!=ControlAvailability::available)return owner.availability;
    auto availability=ControlAvailability::available;
    for(size_t c=0;c<patchControlCount;++c) {
        const auto& peer=profile.controls[c];
        if((peer.canonical>=0?peer.canonical:int(c))!=canonical
            ||peer.availability==ControlAvailability::notUsed)continue;
        if(!peer.enabled() || !peer.editRestriction.empty())return ControlAvailability::notVerified;
        if(peer.availability==ControlAvailability::someTones)availability=ControlAvailability::someTones;
    }
    return availability;
}
inline bool patchControlEditable(const PatchControlProfile& profile,size_t index) noexcept {
    return patchControlEditAvailability(profile,index)==ControlAvailability::available;
}
void finalizeControlProfile(PatchControlProfile&,const std::string& patchId);
inline const char* availabilityLabel(ControlAvailability a) noexcept {
    switch(a) {
        case ControlAvailability::available:return "Available";
        case ControlAvailability::someTones:return "Some tones only";
        case ControlAvailability::notImplemented:return "Not implemented";
        case ControlAvailability::notUsed:return "Not used by this patch";
        default:return "Not verified";
    }
}
inline PatchShape permittedShape(const PatchShape& input,const PatchControlProfile& profile) noexcept {
    PatchShape out;
    for(size_t i=0;i<patchControlCount;++i) {
        const auto& c=profile.controls[i];
        if(!c.enabled())continue;
        const auto index=c.canonical>=0 ? static_cast<size_t>(c.canonical) : i;
        if(index>=patchControlCount)continue;
        const auto v=input.values[index];
        out.values[i]=std::isfinite(v)?std::clamp(v,c.minimum,c.maximum):0.f;
    }
    return out;
}
inline double shapeTime(double seconds,float amount) noexcept {
    if(amount==0)return seconds;
    // Offset permits a zero-time authored stage to acquire a positive time.
    return std::clamp((seconds+.001)*std::exp2(4.0*amount)-.001,0.0,120.0);
}
// QnD-only secondary interface for the generated research-engine variants.
// Profiles are prepared on the control thread; shape updates never allocate.
class PatchControlEngine {
public:
    virtual ~PatchControlEngine()=default;
    virtual PatchControlProfile patchControlProfile(int bankMsb,int bankLsb,int program) const=0;
    virtual void setPatchShape(const PatchShape&) noexcept=0;
};
}
