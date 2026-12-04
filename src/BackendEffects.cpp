#include "BackendEffects.h"
#include "../dsp/candidates/warble-purple-20261103/OctaverFourRates.h"
#include "../dsp/candidates/warble-purple-20261103/WarblePurpleProfile.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace qnd {
// One control-thread producer owns all epoch storage. Only the serialized audio
// owner mutates a published profile. A hazard covers its complete rack call;
// retired profiles are reclaimed by the producer, never by the callback.
struct BackendEffects::PurpleRuntime {
    using Profile = romnezia::purple::warble::WarblePurpleProfile;
    using Parameters = romnezia::purple::warble::ProfileParameters;
    struct Epoch {
        Profile profile;
        std::uint64_t generation{};
    };
    std::vector<std::unique_ptr<Epoch>> owned;
    std::atomic<Epoch*> published{nullptr}, hazard{nullptr};
    std::atomic<std::uint64_t> requestedGeneration{1}, readyGeneration{0};
    std::atomic<bool> needed{false}, everPrepared{false}, retirementPending{false};
    std::atomic<float> requestedAmount{1.f};
    Epoch* audio{}; // Serialized audio-owner only, valid during the hazard lease.
    std::vector<std::array<float,2>> dry, wetPadding;
    unsigned intrinsicFrames{1152}, commonFrames{}, dryPosition{}, dryValid{}, fadeFrames{960}, recoveryWarmupFrames{};
    unsigned paddingPosition{},paddingValid{},freshFrames{};
    std::uint64_t audioGeneration{};
    double recoveryPresence{1.};

    void initialize(double rate,mitfx::NativeClockConfig clock) {
        // BackendEffects::prepare is serialized before runtime publication.
        published.store(nullptr,std::memory_order_seq_cst);
        hazard.store(nullptr,std::memory_order_seq_cst);
        owned.clear();audio=nullptr;
        requestedGeneration.store(1);readyGeneration.store(0);
        needed.store(false);everPrepared.store(false);retirementPending.store(false);
        requestedAmount.store(1.f);dryPosition=dryValid=0;recoveryPresence=1.;recoveryWarmupFrames=0;
        paddingPosition=paddingValid=freshFrames=0;audioGeneration=0;commonFrames=0;
        const auto bounded=std::clamp(rate,8000.,192000.);
        intrinsicFrames=static_cast<unsigned>(std::lround(bounded*.024));
        fadeFrames=std::max(1u,static_cast<unsigned>(std::lround(bounded*.020)));
        const auto capacity=std::max(1u,BackendEffects::maximumWarbleLatencyFrames(rate,clock)+1);
        dry.assign(capacity,{0.f,0.f});wetPadding.assign(capacity,{0.f,0.f});
    }
    void setCommonDelay(unsigned frames) noexcept {
        commonFrames=frames;
        if(recoveryPresence<1.)recoveryWarmupFrames=commonFrames>freshFrames?commonFrames-freshFrames:0;
    }
    void beginOutputRecovery() noexcept {
        recoveryPresence=0.;
        recoveryWarmupFrames=commonFrames>freshFrames?commonFrames-freshFrames:0;
    }
    void requestReset(bool clearDry=true,bool newEpoch=true) noexcept {
        if(clearDry)dryPosition=dryValid=0;
        paddingPosition=paddingValid=freshFrames=0;
        if(needed.load(std::memory_order_acquire)) {
            beginOutputRecovery();
            if(newEpoch)requestedGeneration.fetch_add(1,std::memory_order_acq_rel);
        }
    }
    bool pending() const noexcept {
        return retirementPending.load(std::memory_order_acquire)
            ||(needed.load(std::memory_order_acquire)
               &&readyGeneration.load(std::memory_order_acquire)!=requestedGeneration.load(std::memory_order_acquire));
    }
    void reclaim() noexcept {
        const auto* current=published.load(std::memory_order_seq_cst);
        const auto* inUse=hazard.load(std::memory_order_seq_cst);
        owned.erase(std::remove_if(owned.begin(),owned.end(),[&](const auto& epoch) {
            return epoch.get()!=current&&epoch.get()!=inUse;
        }),owned.end());
        retirementPending.store(owned.size()>1,std::memory_order_release);
    }
    bool prepare(double rate,const LayerEffectsState& state,
                 const std::array<float,layerRackFamilyCount>* amounts) noexcept {
        needed.store(true,std::memory_order_release);
        reclaim();
        const auto generation=requestedGeneration.load(std::memory_order_acquire);
        if(readyGeneration.load(std::memory_order_acquire)==generation)return true;
        try {
            const float amount=amounts?(*amounts)[4]:requestedAmount.load(std::memory_order_acquire);
            if(amounts)requestedAmount.store(amount,std::memory_order_release);
            const Parameters parameters{state.values[warbleSpeedControl],state.values[warbleToleranceControl],
                std::clamp(std::isfinite(amount)?amount*100.f:100.f,1.f,100.f),state.bypass(4)||amount<=0.f};
            auto next=std::make_unique<Epoch>();next->generation=generation;
            // The qualified two-second quiet history and all large clears run
            // here. Profile::reset is intentionally never used by the callback.
            if(!next->profile.prepare(rate,parameters,BackendEffects::purpleSeed,65536))return false;
            if(requestedGeneration.load(std::memory_order_acquire)!=generation)return false;
            auto* pointer=next.get();owned.push_back(std::move(next));
            published.store(pointer,std::memory_order_seq_cst);
            readyGeneration.store(generation,std::memory_order_release);
            everPrepared.store(true,std::memory_order_release);
            reclaim();return true;
        } catch(...) { return false; }
    }
    void beginAudio() noexcept {
        audio=nullptr;
        // A racing publication costs at most two probes. Aligned dry remains
        // valid if both lose; the callback never spins behind its producer.
        for(unsigned attempt=0;attempt<2;++attempt) {
            auto* next=published.load(std::memory_order_seq_cst);
            hazard.store(next,std::memory_order_seq_cst);
            if(next==published.load(std::memory_order_seq_cst)) {
                audio=next&&next->generation==requestedGeneration.load(std::memory_order_acquire)?next:nullptr;
                if(audio&&audioGeneration!=audio->generation) {
                    audioGeneration=audio->generation;
                    paddingPosition=paddingValid=freshFrames=0;
                    if(recoveryPresence<1.)recoveryWarmupFrames=commonFrames;
                }
                return;
            }
        }
        hazard.store(nullptr,std::memory_order_seq_cst);
    }
    void endAudio() noexcept {
        audio=nullptr;hazard.store(nullptr,std::memory_order_seq_cst);
    }
    void configure(const LayerEffectsState& state,float amount) noexcept {
        if(state.model(4)!=2)return;
        amount=std::isfinite(amount)?std::clamp(amount,0.f,1.f):0.f;
        requestedAmount.store(amount,std::memory_order_release);
        if(audio)audio->profile.setParameters({state.values[warbleSpeedControl],state.values[warbleToleranceControl],
            std::clamp(amount*100.f,1.f,100.f),state.bypass(4)||amount==0.f});
    }
    std::array<float,2> delayed(std::array<float,2> input) noexcept {
        std::array<float,2> delayed=commonFrames==0?input:std::array<float,2>{};
        const auto capacity=static_cast<unsigned>(dry.size());
        if(commonFrames!=0&&dryValid>=commonFrames)
            delayed=dry[(dryPosition+capacity-commonFrames)%capacity];
        for(int ch=0;ch<2;++ch)dry[dryPosition][size_t(ch)]=std::isfinite(input[size_t(ch)])?input[size_t(ch)]:0.f;
        if(++dryPosition==capacity)dryPosition=0;
        if(dryValid<capacity)++dryValid;
        return delayed;
    }
    bool paddingReady(unsigned frames) const noexcept {
        if(!audio||audio->generation!=requestedGeneration.load(std::memory_order_acquire))return true;
        const auto gap=frames>intrinsicFrames?frames-intrinsicFrames:0;
        return paddingValid>=gap&&freshFrames>=frames;
    }
    std::array<float,2> process(std::array<float,2> input,std::array<float,2> delayed,bool& audible) noexcept {
        if(!audio||audio->generation!=requestedGeneration.load(std::memory_order_acquire))return delayed;
        std::array<float,2> wet{};
        // Keep native snapshots and family processing sample-interleaved. The
        // frozen profile itself also processes its native core one frame at a
        // time; whole-app callback cost must be checked by integration gates.
        if(!audio->profile.processStereo(&input[0],&input[1],&wet[0],&wet[1],1))return delayed;
        const auto gap=commonFrames>intrinsicFrames?commonFrames-intrinsicFrames:0;
        const auto capacity=static_cast<unsigned>(wetPadding.size());
        auto padded=gap==0?wet:std::array<float,2>{};
        if(gap!=0&&paddingValid>=gap)padded=wetPadding[(paddingPosition+capacity-gap)%capacity];
        wetPadding[paddingPosition]=wet;
        if(++paddingPosition==capacity)paddingPosition=0;
        if(paddingValid<capacity)++paddingValid;
        if(freshFrames<capacity)++freshFrames;
        if(recoveryWarmupFrames>0) {
            --recoveryWarmupFrames;
            return delayed;
        }
        audible=true;
        if(recoveryPresence<1.) {
            recoveryPresence=std::min(1.,recoveryPresence+1./fadeFrames);
            for(int ch=0;ch<2;++ch)padded[size_t(ch)]=static_cast<float>(static_cast<double>(delayed[size_t(ch)])
                +recoveryPresence*(static_cast<double>(padded[size_t(ch)])-delayed[size_t(ch)]));
        }
        return padded;
    }
};

// The frozen Octaver has one mono path and no parameter/bypass adapter. The
// host owns two independent mono instances with the same explicit seed; this
// preserves stereo input without claiming native stereo equivalence. Each
// recipe has a separately prepared epoch. Its native Mix stays at126; only this
// host presence blends the complete native output against the common dry tap.
struct BackendEffects::OctaverRuntime {
    using FrozenCores = std::array<romnezia::purple::Octaver, 2>;
    using MultiRateCores = std::array<romnezia::purple::rates::OctaverFourRates, 2>;
    using Cores = std::variant<FrozenCores, MultiRateCores>;
    using Profile = romnezia::purple::Profile;
    struct Epoch {
        // Construct the selected cores in the heap-owned epoch. A conditional
        // over whole variants can put both large temporaries on the host stack.
        template<class Core>
        explicit Epoch(std::in_place_type_t<Core> core) : cores(core) {}
        Cores cores;
        std::vector<std::array<float,2>> padding;
        std::uint64_t generation{};
        unsigned position{},valid{},fresh{};
        double presence{};
        float target{};
        bool recovering{};
    };
    struct Slot {
        std::vector<std::unique_ptr<Epoch>> owned;
        std::atomic<Epoch*> published{nullptr},hazard{nullptr};
        std::atomic<std::uint64_t> requestedGeneration{1},readyGeneration{0};
        std::atomic<bool> needed{false},retirementPending{false};
        std::atomic<float> requestedAmount{1.f};
        Epoch* audio{}; // Audio owner only, within the rack-call hazard lease.

        void initialize() {
            published.store(nullptr,std::memory_order_seq_cst);
            hazard.store(nullptr,std::memory_order_seq_cst);
            owned.clear();audio=nullptr;
            requestedGeneration.store(1);readyGeneration.store(0);
            needed.store(false);retirementPending.store(false);requestedAmount.store(1.f);
        }
        void requestReset() noexcept {
            if(needed.load(std::memory_order_acquire))
                requestedGeneration.fetch_add(1,std::memory_order_acq_rel);
        }
        bool pending() const noexcept {
            return retirementPending.load(std::memory_order_acquire)
                ||(needed.load(std::memory_order_acquire)
                   &&readyGeneration.load(std::memory_order_acquire)!=requestedGeneration.load(std::memory_order_acquire));
        }
        void reclaim() noexcept {
            const auto* current=published.load(std::memory_order_seq_cst);
            const auto* inUse=hazard.load(std::memory_order_seq_cst);
            owned.erase(std::remove_if(owned.begin(),owned.end(),[&](const auto& epoch) {
                return epoch.get()!=current&&epoch.get()!=inUse;
            }),owned.end());
            retirementPending.store(owned.size()>1,std::memory_order_release);
        }
        bool prepare(double rate,unsigned recipe,unsigned capacity,float amount,bool bypass,bool cold) noexcept {
            needed.store(true,std::memory_order_release);
            reclaim();
            const auto generation=requestedGeneration.load(std::memory_order_acquire);
            if(readyGeneration.load(std::memory_order_acquire)==generation)return true;
            try {
                // Keep the original core for 48 kHz projects.
                auto next=rate==48000. ? std::make_unique<Epoch>(std::in_place_type<FrozenCores>)
                                      : std::make_unique<Epoch>(std::in_place_type<MultiRateCores>);
                next->generation=generation;
                next->padding.assign(capacity,{0.f,0.f});
                amount=std::isfinite(amount)?std::clamp(amount,0.f,1.f):0.f;
                requestedAmount.store(amount,std::memory_order_release);
                next->target=bypass?0.f:amount;
                next->presence=cold?next->target:0.;
                next->recovering=!cold;
                const auto profile = static_cast<Profile>(recipe);
                if (!std::visit([&](auto& cores) {
                        return std::all_of(cores.begin(), cores.end(), [&](auto& core) {
                            return core.prepare(rate, profile, BackendEffects::purpleSeed, 65536);
                        });
                    }, next->cores)) return false;
                if(requestedGeneration.load(std::memory_order_acquire)!=generation)return false;
                auto* pointer=next.get();owned.push_back(std::move(next));
                published.store(pointer,std::memory_order_seq_cst);
                readyGeneration.store(generation,std::memory_order_release);
                reclaim();return true;
            } catch(...) { return false; }
        }
        void beginAudio() noexcept {
            audio=nullptr;
            for(unsigned attempt=0;attempt<2;++attempt) {
                auto* next=published.load(std::memory_order_seq_cst);
                hazard.store(next,std::memory_order_seq_cst);
                if(next==published.load(std::memory_order_seq_cst)) {
                    audio=next&&next->generation==requestedGeneration.load(std::memory_order_acquire)?next:nullptr;
                    return;
                }
            }
            hazard.store(nullptr,std::memory_order_seq_cst);
        }
        void endAudio() noexcept { audio=nullptr;hazard.store(nullptr,std::memory_order_seq_cst); }
    };
    std::array<Slot,4> slots;
    unsigned capacity{1},commonFrames{},fadeFrames{960};
    double rate{48000.};
    static bool isModel(int model) noexcept { return model>=3&&model<=6; }
    void initialize(double sampleRate,mitfx::NativeClockConfig clock) {
        rate=sampleRate;commonFrames=0;
        capacity=std::max(1u,BackendEffects::maximumWarbleLatencyFrames(rate,clock)+1);
        fadeFrames=std::max(1u,static_cast<unsigned>(std::lround(std::clamp(rate,8000.,192000.)*.020)));
        for(auto& slot:slots)slot.initialize();
    }
    void setCommonDelay(unsigned frames) noexcept { commonFrames=frames; }
    void requestReset() noexcept { for(auto& slot:slots)slot.requestReset(); }
    void recoverModel(int model) noexcept {
        if(!isModel(model))return;
        auto& slot=slots[static_cast<unsigned>(model-3)];
        // Prepared mode keeps immutable epoch ownership from publication to
        // teardown. Recover the delayed tap without rebuilding on a switch.
        if(auto* epoch=slot.published.load(std::memory_order_acquire)) {
            epoch->position=epoch->valid=epoch->fresh=0;
            epoch->presence=0.;
            epoch->recovering=true;
        }
    }
    bool recipePrepared(int model) const noexcept {
        if(!isModel(model))return false;
        const auto& slot=slots[static_cast<unsigned>(model-3)];
        return slot.published.load(std::memory_order_acquire)!=nullptr
            &&slot.readyGeneration.load(std::memory_order_acquire)
                ==slot.requestedGeneration.load(std::memory_order_acquire);
    }
    void retireModel(int model) noexcept {
        if(isModel(model))slots[static_cast<unsigned>(model-3)].requestReset();
    }
    bool pending() const noexcept {
        for(const auto& slot:slots)if(slot.pending())return true;
        return false;
    }
    void prepare(const LayerEffectsState& state,const std::array<float,layerRackFamilyCount>* amounts,bool initial) noexcept {
        if(!BackendEffects::octaverSupportedAtRate(rate))return;
        const int selected=(state.model(5)==0?0:state.model(5)+2);
        for(unsigned recipe=0;recipe<slots.size();++recipe) {
            auto& slot=slots[recipe];const bool current=selected==static_cast<int>(recipe+3);
            if(!current&&!slot.pending())continue;
            const float amount=amounts?(*amounts)[5]:slot.requestedAmount.load(std::memory_order_acquire);
            // A failed optional preparation keeps the valid rack on common dry
            // and stays pending for the existing off-thread preparation poll.
            slot.prepare(rate,recipe,capacity,amount,state.bypass(5),initial&&current);
        }
    }
    void beginAudio() noexcept { for(auto& slot:slots)slot.beginAudio(); }
    void endAudio() noexcept { for(auto& slot:slots)slot.endAudio(); }
    void configure(const LayerEffectsState& state,float amount) noexcept {
        if(!isModel((state.model(5)==0?0:state.model(5)+2)))return;
        auto& slot=slots[static_cast<unsigned>((state.model(5)==0?0:state.model(5)+2)-3)];
        amount=std::isfinite(amount)?std::clamp(amount,0.f,1.f):0.f;
        slot.requestedAmount.store(amount,std::memory_order_release);
        if(slot.audio&&slot.audio->generation==slot.requestedGeneration.load(std::memory_order_acquire))
            slot.audio->target=state.bypass(5)?0.f:amount;
    }
    bool paddingReady(int model,unsigned frames) const noexcept {
        if(!isModel(model))return true;
        const auto& slot=slots[static_cast<unsigned>(model-3)];
        return !slot.audio||slot.audio->generation!=slot.requestedGeneration.load(std::memory_order_acquire)
            ||slot.audio->fresh>=frames;
    }
    std::array<float,2> process(int model,std::array<float,2> input,std::array<float,2> dry,bool& audible) noexcept {
        if(!isModel(model)||!BackendEffects::octaverSupportedAtRate(rate))return dry;
        auto& slot=slots[static_cast<unsigned>(model-3)];auto* epoch=slot.audio;
        if(!epoch||epoch->generation!=slot.requestedGeneration.load(std::memory_order_acquire))return dry;
        std::array<float,2> wet{};
        if (!std::visit([&](auto& cores) {
                return cores[0].process(&input[0], &wet[0], 1)
                    && cores[1].process(&input[1], &wet[1], 1);
            }, epoch->cores)) return dry;
        auto padded=commonFrames==0?wet:std::array<float,2>{};
        if(commonFrames!=0&&epoch->valid>=commonFrames)
            padded=epoch->padding[(epoch->position+capacity-commonFrames)%capacity];
        epoch->padding[epoch->position]=wet;
        if(++epoch->position==capacity)epoch->position=0;
        if(epoch->valid<capacity)++epoch->valid;
        if(epoch->fresh<capacity)++epoch->fresh;
        if(epoch->recovering) {
            // Keep populated outer dry until the newly prepared wet tap has
            // its whole common C history. No fresh/old zero-filled wet revival.
            if(epoch->fresh<=commonFrames)return dry;
            epoch->recovering=false;
        }
        const double target=epoch->target,step=1./fadeFrames;
        epoch->presence+=std::clamp(target-epoch->presence,-step,step);
        if(std::abs(target-epoch->presence)<1.e-12)epoch->presence=target;
        if(epoch->presence==0.)return dry;
        audible=true;
        if(epoch->presence==1.)return padded;
        for(unsigned channel=0;channel<2;++channel)
            padded[channel]=static_cast<float>(static_cast<double>(dry[channel])
                +epoch->presence*(static_cast<double>(padded[channel])-dry[channel]));
        return padded;
    }
};

BackendEffects::BackendEffects():purple_(std::make_unique<PurpleRuntime>()),octaver_(std::make_unique<OctaverRuntime>()) {}
BackendEffects::~BackendEffects() = default;

bool BackendEffects::purpleSupportedAtRate(double rate) noexcept {
    return std::isfinite(rate)&&rate>=8000.&&rate<=192000.&&std::floor(rate)==rate;
}
bool BackendEffects::octaverSupportedAtRate(double rate) noexcept {
    return rate == 44100. || rate == 48000. || rate == 88200. || rate == 96000.;
}
bool BackendEffects::rackPreparationPending() const noexcept { return purple_->pending()||octaver_->pending(); }
bool BackendEffects::octaverRecipePrepared(int model) const noexcept { return octaver_->recipePrepared(model+2); }

void BackendEffects::publishBlueTelemetry() noexcept {
    const bool callbackMode=nativeClock_.profile==mitfx::NativeBlockProfile::callbacks;
    const auto remaining=originalPacketOpened_&&originalScopeReady_&&callbackMode?tapeWarble_.nativeBlockRemaining():0;
    const unsigned flags=(callbackMode?1u:0u)|(originalScopeEligible_?2u:0u)
        |(originalScopeAccepted_?4u:0u)|(originalScopeActive_?8u:0u);
    blueTelemetrySequence_.fetch_add(1,std::memory_order_acq_rel);
    blueTelemetryFrames_.store(originalScopeFrames_,std::memory_order_relaxed);
    blueTelemetryRemaining_.store(remaining,std::memory_order_relaxed);
    blueTelemetryRejections_.store(originalRejections_,std::memory_order_relaxed);
    blueTelemetryAborts_.store(originalAborts_,std::memory_order_relaxed);
    blueTelemetryCapacity_.store(nativeClock_.maximumFrames,std::memory_order_relaxed);
    blueTelemetryFlags_.store(flags,std::memory_order_relaxed);
    blueTelemetrySequence_.fetch_add(1,std::memory_order_release);
}

BlueCallbackDiagnostics BackendEffects::blueCallbackDiagnostics() const noexcept {
    BlueCallbackDiagnostics result;
    // Bounded, race-free boundary snapshot; no inspection of mutable native DSP.
    for(unsigned attempt=0;attempt<3;++attempt) {
        const auto sequence=blueTelemetrySequence_.load(std::memory_order_acquire);
        const auto flags=blueTelemetryFlags_.load(std::memory_order_relaxed);
        result.callbackMode=(flags&1u)!=0;result.lastEligible=(flags&2u)!=0;
        result.lastAccepted=(flags&4u)!=0;result.scopeActive=(flags&8u)!=0;
        result.capacity=blueTelemetryCapacity_.load(std::memory_order_relaxed);
        result.lastOriginalFrames=blueTelemetryFrames_.load(std::memory_order_relaxed);
        result.remaining=blueTelemetryRemaining_.load(std::memory_order_relaxed);
        result.rejections=blueTelemetryRejections_.load(std::memory_order_relaxed);
        result.aborts=blueTelemetryAborts_.load(std::memory_order_relaxed);
        if(!(sequence&1u)&&sequence==blueTelemetrySequence_.load(std::memory_order_acquire))break;
    }
    return result;
}

bool BackendEffects::blueAvailableForScope() const noexcept {
    if(!tapeWarbleReady_.load(std::memory_order_acquire))return false;
    const bool callbackMode=nativeClock_.profile==mitfx::NativeBlockProfile::callbacks;
    if(!originalScopeActive_)return !callbackMode;
    return originalScopeEligible_&&originalScopeReady_&&originalScopeAccepted_&&!originalScopeAborted_
        &&(!callbackMode||originalPacketOpened_);
}

void BackendEffects::retireBlueWet() noexcept {
    if(tapeWarbleReady_.load(std::memory_order_acquire))tapeWarble_.reset();
    blueProcessedFrames_.store(0,std::memory_order_relaxed);
    blueInitialOracle_.store(false,std::memory_order_relaxed);
    blueRecoveryRequired_.store(true,std::memory_order_release);blueRecoveryPresence_=0.;
}

void BackendEffects::abortBlueScope(bool rejection,bool resetCore) noexcept {
    if(rejection)++originalRejections_;
    if(originalScopeActive_&&!originalScopeAborted_)++originalAborts_;
    originalScopeAborted_=true;originalScopeAccepted_=false;originalPacketOpened_=false;
    if(resetCore) {
        retireBlueWet();originalFallbackRendered_=true;publishBlueTelemetry();
    }
}

bool BackendEffects::beginOriginalCallback(std::size_t frames,bool eligible) noexcept {
    if(frames==0)return true; // Parameter flushes do not create native packets.
    if(originalScopeActive_) {abortBlueScope(true);return false;}
    originalScopeActive_=true;originalScopeEligible_=eligible;originalScopeFrames_=frames;
    originalScopeAccepted_=true;originalScopeAborted_=false;originalPacketOpened_=false;
    originalFallbackRendered_=false;missingDeclarationReported_=false;
    // A late first publication is deliberately ignored until the next entry.
    originalScopeReady_=eligible&&tapeWarbleReady_.load(std::memory_order_acquire);
    if(nativeClock_.profile==mitfx::NativeBlockProfile::callbacks) {
        if(frames>nativeClock_.maximumFrames||nativeClock_.maximumFrames==0||nativeClock_.maximumFrames>32768) {
            ++originalRejections_;originalScopeAccepted_=false;originalScopeAborted_=true;
            retireBlueWet();originalFallbackRendered_=true;
        } else if(originalScopeReady_) {
            originalPacketOpened_=tapeWarble_.beginNativeBlock(static_cast<int>(frames));
            if(!originalPacketOpened_) {
                ++originalRejections_;originalScopeAccepted_=false;originalScopeAborted_=true;
                retireBlueWet();originalFallbackRendered_=true;
            }
        }
    }
    publishBlueTelemetry();return originalScopeAccepted_;
}

bool BackendEffects::endOriginalCallback() noexcept {
    if(!originalScopeActive_)return false;
    if(originalScopeAccepted_&&!originalScopeAborted_&&originalPacketOpened_&&tapeWarble_.nativeBlockRemaining()!=0)
        abortBlueScope(false);
    const bool complete=originalScopeAccepted_&&!originalScopeAborted_;
    originalScopeActive_=false;publishBlueTelemetry();originalPacketOpened_=false;
    return complete;
}

void BackendEffects::prepare(double sampleRate,int,bool sc55Canvas,mitfx::NativeClockConfig clock) {
    sampleRate_=std::isfinite(sampleRate) && sampleRate>=8000 ? sampleRate : 44100.;
    nativeClock_=clock;
    originalScopeActive_=originalScopeEligible_=originalScopeAccepted_=originalScopeReady_=originalScopeAborted_=originalPacketOpened_=originalFallbackRendered_=missingDeclarationReported_=false;
    originalScopeFrames_=0;originalRejections_=originalAborts_=0;
    sc55Canvas_=sc55Canvas;
    echoReturnRampFrames_=std::max<std::size_t>(1,static_cast<std::size_t>(sampleRate_*.02));
    studioChorus_.prepare(sampleRate_);
    for(auto& channel:echo_) channel.assign(static_cast<std::size_t>(sampleRate_*.4)+8,0.f);
    rackDryCapacity_=static_cast<std::size_t>(maximumRackLatencyFrames(sampleRate_,nativeClock_))+2;
    for(auto& channel:rackDry_)channel.assign(rackDryCapacity_,0.f);
    if(sc55Canvas_) sc55Echo_.prepare(sampleRate_);
    driveReady_=driveCabinet_.prepare(sampleRate_);
    equalizerReady_=equalizer_.prepare(sampleRate_);
    fuzzReady_=fuzz_.prepare(sampleRate_);
    characterChorusReady_.store(false,std::memory_order_release);
    tempoEchoReady_.store(false,std::memory_order_release);
    tapeWarbleReady_.store(false,std::memory_order_release);
    blueProcessedFrames_.store(0,std::memory_order_relaxed);
    blueRecoveryRequired_.store(false,std::memory_order_relaxed);blueInitialOracle_.store(false,std::memory_order_relaxed);
    blueRecoveryPresence_=0.;
    purple_->initialize(sampleRate_,nativeClock_);
    octaver_->initialize(sampleRate_,nativeClock_);
    reset();
    publishBlueTelemetry();
}
void BackendEffects::setChorusPosition(double ppq,double bpm) noexcept {
    studioChorus_.setTempo(bpm);
    if(std::isfinite(ppq))studioChorus_.setPosition(ppq);
}

void BackendEffects::reset() {
    layerSignals_={};
    if(originalScopeActive_)abortBlueScope(false,false);
    purple_->requestReset(true,!keepPreparedModels_);
    if(keepPreparedModels_) {
        for(int model=3;model<=6;++model)octaver_->recoverModel(model);
    } else octaver_->requestReset();
    toneState_.fill(0.f);echoWrite_=0;
    studioChorus_.reset();
    for(auto& channel:echo_) std::fill(channel.begin(),channel.end(),0.f);
    if(sc55Canvas_) sc55Echo_.reset();
    driveCabinet_.reset();driveSelection_=0.f;
    equalizer_.reset();eqSelection_=eqAmount_=0.f;
    echoReturn_=echoReturnTarget_=echoReturnStep_=0.f;echoReturnRemaining_=0;
    originalChorusReturn_=originalChorusReturnTarget_=1.f;originalChorusReturnStep_=0;originalChorusReturnRemaining_=0;
    if(fuzzReady_)fuzz_.reset();
    if(characterChorusReady_.load(std::memory_order_acquire))characterChorus_.reset();
    if(tempoEchoReady_.load(std::memory_order_acquire))tempoEcho_.reset();
    if(tapeWarbleReady_.load(std::memory_order_acquire)) {
        const bool cold=!originalScopeActive_&&blueInitialOracle_.load(std::memory_order_acquire)&&blueProcessedFrames_.load(std::memory_order_relaxed)==0;
        tapeWarble_.reset();blueRecoveryRequired_.store(!cold,std::memory_order_release);
    }
    blueProcessedFrames_.store(0,std::memory_order_relaxed);
    blueRecoveryPresence_=0.;
    // Panic/mute/overflow clears audio, not the published routing. The next
    // block snaps its current immutable plan (including pending model edits)
    // before rendering, rather than auditioning Original for another 20 ms.
    rackResetPending_=true;rackGain_=1.f;rackFade_=0;
    drivePadding_={};for(auto& channel:rackDry_)std::fill(channel.begin(),channel.end(),0.f);
    drivePaddingWrite_=rackDryWrite_=rackDryValid_=rackDryDelay_=0;
    warbleDelay_=0;
    referenceDelays_={};referenceWeights_={1.,0.,0.,0.,0.,0.};referenceStartWeights_=referenceWeights_;
    referenceCount_=1;referenceTarget_=referenceFadePosition_=0;referenceFading_=false;
    if(originalScopeActive_) {originalFallbackRendered_=true;publishBlueTelemetry();}
}
void BackendEffects::process(std::span<float> left,std::span<float> right,const std::array<float,4>& input,
                            const mitfx::DriveCabinetParameters* driveCabinet,
                            const mitfx::EqualizerParameters* equalizer) noexcept {
    layerSignals_={};
    if(left.size()!=right.size() || echo_[0].empty()) return;
    std::array<float,4> amount{};
    for(std::size_t i=0;i<4;++i) amount[i]=std::isfinite(input[i]) ? std::clamp(input[i],0.f,1.f) : 0.f;
    studioChorus_.setMix(.5f*amount[2],.5f*amount[2]);
    constexpr float pi=3.14159265358979323846f;
    const float cutoff=18000.f*std::pow(600.f/18000.f,amount[0]);
    const float coefficient=1.f-std::exp(-2.f*pi*std::min(cutoff,static_cast<float>(sampleRate_*.45))/static_cast<float>(sampleRate_));
    const float drive=1.f+amount[1]*8.f;
    const float normalization=1.f/drive; // unity small-signal gain; colour, not a 9x volume jump
    if(driveCabinet) {
        auto parameters=mitfx::DriveCabinet::sanitize(*driveCabinet);
        parameters.mix*=amount[1]; // The existing slot Amount remains its wet control.
        driveCabinet_.setParameters(parameters);
    }
    const float driveSelectionTarget=driveCabinet ? 1.f : 0.f;
    const float driveSelectionStep=1.f/static_cast<float>(echoReturnRampFrames_);
    if(equalizer) {
        equalizer_.setParameters(*equalizer);
        if(eqSelection_==0.f)equalizer_.reset();
    }
    const float eqSelectionTarget=equalizer?1.f:0.f;
    if(sc55Canvas_ && amount[3]*.4f!=echoReturnTarget_) {
        echoReturnTarget_=amount[3]*.4f;
        echoReturnRemaining_=echoReturnRampFrames_;
        echoReturnStep_=(echoReturnTarget_-echoReturn_)/static_cast<float>(echoReturnRemaining_);
    }
    if(!left.empty())for(std::size_t family=0;family<amount.size();++family) {
        layerSignals_[family].active=amount[family]>0.f;
        if(layerSignals_[family].active)layerSignals_[family].model=0;
    }
    auto record=[&](std::size_t family,const std::array<float,2>& before,const std::array<float,2>& after) noexcept {
        auto& meter=layerSignals_[family];
        if(meter.active) {
            meter.observeInput(before[0],before[1]);
            meter.observeOutput(after[0],after[1]);
        }
    };
    for(std::size_t frame=0;frame<left.size();++frame) {
        std::array<float,2> signal{left[frame],right[frame]};
        const auto beforeTone=signal;
        auto eqTone=signal;
        if(equalizer||eqSelection_>0.f)eqTone=equalizer_.processSample(signal[0],signal[1]);
        eqSelection_+=std::clamp(eqSelectionTarget-eqSelection_,-driveSelectionStep,driveSelectionStep);
        eqAmount_+=std::clamp(amount[0]-eqAmount_,-driveSelectionStep,driveSelectionStep);
        for(std::size_t channel=0;channel<2;++channel) {
            float& value=signal[channel];
            toneState_[channel]+=coefficient*(value-toneState_[channel]);
            if(std::abs(toneState_[channel])<1.e-20f) toneState_[channel]=0.f;
            if(amount[0]>0) value+=(toneState_[channel]-value)*amount[0];
            if(eqSelection_>0.f) {
                const float advanced=eqAmount_==0.f?beforeTone[channel]:eqAmount_==1.f?eqTone[channel]:
                    beforeTone[channel]+(eqTone[channel]-beforeTone[channel])*eqAmount_;
                value=eqSelection_==1.f?advanced:value+(advanced-value)*eqSelection_;
            }
        }
        record(0,beforeTone,signal);
        const auto beforeDrive=signal;
        std::array<float,2> modern=signal;
        if(driveCabinet || driveSelection_>0.f) modern=driveCabinet_.processSample(signal[0],signal[1]);
        driveSelection_+=std::clamp(driveSelectionTarget-driveSelection_,-driveSelectionStep,driveSelectionStep);
        for(std::size_t channel=0;channel<2;++channel) {
            float& value=signal[channel];
            if(driveSelection_<1.f && amount[1]>0) value+=(std::tanh(value*drive)*normalization-value)*amount[1];
            if(driveSelection_>0.f) value+=(modern[channel]-value)*driveSelection_;
        }
        record(1,beforeDrive,signal);
        const auto beforeChorus=signal;
        signal=processStudioChorus(signal,1.f);
        record(2,beforeChorus,signal);
        if(sc55Canvas_) {
            // The verified 224 ms cycle / 112 ms stagger and Feedback 64
            // provide a Canvas-inspired Designer echo. The fader controls
            // only its linear return; muted returns keep the tank advancing.
            // This host-rate effect makes no native SC-55 audio-parity claim.
            const auto wet=sc55Echo_.process((signal[0]+signal[1])*.5f,64,64,true);
            if(echoReturnRemaining_>0) {
                echoReturn_+=echoReturnStep_;
                if(--echoReturnRemaining_==0) echoReturn_=echoReturnTarget_;
            }
            left[frame]=signal[0]+wet[0]*echoReturn_;
            right[frame]=signal[1]+wet[1]*echoReturn_;
        } else {
            // Preserve the established QnD echo for other source families.
            const auto eLeft=(echoWrite_+echo_[0].size()-static_cast<std::size_t>(sampleRate_*.29))%echo_[0].size();
            const auto eRight=(echoWrite_+echo_[1].size()-static_cast<std::size_t>(sampleRate_*.37))%echo_[1].size();
            const float wetLeft=echo_[0][eLeft],wetRight=echo_[1][eRight];
            echo_[0][echoWrite_]=amount[3]>0 ? signal[0]+wetRight*.32f : 0.f;
            echo_[1][echoWrite_]=amount[3]>0 ? signal[1]+wetLeft*.32f : 0.f;
            left[frame]=signal[0]+wetLeft*amount[3]*.4f;
            right[frame]=signal[1]+wetRight*amount[3]*.4f;
        }
        record(3,signal,{left[frame],right[frame]});
        echoWrite_=(echoWrite_+1)%echo_[0].size();
    }
}

bool BackendEffects::validRackState(const LayerEffectsState& state) noexcept {
    if(!validLayerRackOrder(state.order))return false;
    for(int i=0;i<layerRackControlCount;++i)
        if(!validRackValue(layerRackDescriptors[i],state.values[i]))return false;
    return true;
}

unsigned BackendEffects::maximumWarbleLatencyFrames(double rate,mitfx::NativeClockConfig clock) noexcept {
    if(!mitfx::TapeWarble2::nativeRateSupported(rate))return 0;
    // Blue owns its float32 processing-rate conversion and 40ms floor law.
    // Purple keeps its independent 24ms reference at the original host rate.
    return std::max(static_cast<unsigned>(std::lround(rate*.024)),
                    static_cast<unsigned>(mitfx::TapeWarble2::latencyFramesForRate(rate,clock)));
}
unsigned BackendEffects::maximumRackLatencyFrames(double rate,mitfx::NativeClockConfig clock) noexcept {
    return static_cast<unsigned>(mitfx::RussianFuzz::latencyFrames)+maximumWarbleLatencyFrames(rate,clock);
}
unsigned BackendEffects::warbleSlotLatencyFrames(const LayerEffectsState& state,double rate,mitfx::NativeClockConfig clock) noexcept {
    if(!mitfx::TapeWarble2::nativeRateSupported(rate))return 0;
    if(state.blueLatencyReserved||state.model(4)==1)return maximumWarbleLatencyFrames(rate,clock);
    return state.tapeWarbleLatencyReserved||state.model(4)==2?static_cast<unsigned>(std::lround(rate*.024)):0;
}
unsigned BackendEffects::rackLatencyFrames(const LayerEffectsState& state,double rate,mitfx::NativeClockConfig clock) noexcept {
    const bool fuzz=state.latencyReserved||state.model(1)==2;
    return (fuzz?static_cast<unsigned>(mitfx::RussianFuzz::latencyFrames):0u)+warbleSlotLatencyFrames(state,rate,clock);
}

bool BackendEffects::rackReady(const LayerEffectsState& state) const noexcept {
    if(!validRackState(state)||echo_[0].empty())return false;
    if(state.model(0)!=0&&!equalizerReady_)return false;
    if(state.model(1)==1&&!driveReady_)return false;
    if(state.model(1)==2&&!fuzzReady_)return false;
    if(state.model(2)!=0&&!characterChorusReady_.load(std::memory_order_acquire))return false;
    if(state.model(3)!=0&&!tempoEchoReady_.load(std::memory_order_acquire))return false;
    const bool warbleRate=mitfx::TapeWarble2::nativeRateSupported(sampleRate_);
    if(warbleRate&&(state.model(4)==1||state.blueLatencyReserved)&&!tapeWarbleReady_.load(std::memory_order_acquire))return false;
    // Once admitted, a pending callback reset remains a valid aligned-dry
    // route while its replacement epoch is prepared. It must not mute a layer.
    if(state.model(4)==2&&(!purpleSupportedAtRate(sampleRate_)||!purple_->everPrepared.load(std::memory_order_acquire)))return false;
    return true;
}

bool BackendEffects::prepareRack(const LayerEffectsState& state,
                                 const std::array<float,layerRackFamilyCount>* initialAmounts,
                                 const std::array<float,layerRackFamilyCount>* preparationAmounts) noexcept {
    if(!validRackState(state)||echo_[0].empty())return false;
    // One preparation worker serializes calls. Publication is release/acquire:
    // the callback cannot observe a partly constructed delay arena. Never call
    // prepare again on an arena the callback may already be draining.
    if(state.model(2)!=0&&!characterChorusReady_.load(std::memory_order_acquire)) {
        if(!characterChorus_.prepare(sampleRate_))return false;
        characterChorusReady_.store(true,std::memory_order_release);
    }
    if(state.model(3)!=0&&!tempoEchoReady_.load(std::memory_order_acquire)) {
        if(!tempoEcho_.prepare(sampleRate_))return false;
        tempoEchoReady_.store(true,std::memory_order_release);
    }
    const bool warbleRate=mitfx::TapeWarble2::nativeRateSupported(sampleRate_);
    if(warbleRate&&(state.model(4)==1||state.blueLatencyReserved)&&!tapeWarbleReady_.load(std::memory_order_acquire)) {
        if(!tapeWarble_.prepare(sampleRate_,nativeClock_))return false;
        blueProcessedFrames_.store(0,std::memory_order_relaxed);
        const bool cold=initialAmounts&&state.model(4)==1;
        blueInitialOracle_.store(cold,std::memory_order_relaxed);
        blueRecoveryRequired_.store(!cold,std::memory_order_release);
        tapeWarbleReady_.store(true,std::memory_order_release);
    }
    if(state.model(4)==2||purple_->pending()) {
        if(!purpleSupportedAtRate(sampleRate_)||!purple_->prepare(sampleRate_,state,initialAmounts?initialAmounts:preparationAmounts))return false;
    }
    // Octaver's unsupported/unavailable optional path remains a valid audible
    // dry route. Lazy preparation is serialized by the same control producer.
    octaver_->prepare(state,initialAmounts?initialAmounts:preparationAmounts,initialAmounts!=nullptr);
    if(!rackReady(state))return false;
    if(initialAmounts) {
        // This branch is serialized before the Runtime's first publication.
        // Later lazy preparation must omit initialAmounts and cannot reset or
        // alter an audible core or its routing-transition state.
        std::array<float,layerRackFamilyCount> amount{};
        for(std::size_t i=0;i<layerRackFamilyCount;++i)amount[i]=std::isfinite((*initialAmounts)[i])?
            std::clamp((*initialAmounts)[i],0.f,1.f):0.f;
        initializeRack(state,amount,0);
    }
    return true;
}

bool BackendEffects::prepareRack(const LayerEffectsState& state,const std::array<float,4>* initialAmounts) noexcept {
    if(!initialAmounts)return prepareRack(state,static_cast<const std::array<float,layerRackFamilyCount>*>(nullptr));
    const std::array<float,layerRackFamilyCount> expanded{(*initialAmounts)[0],(*initialAmounts)[1],(*initialAmounts)[2],(*initialAmounts)[3],0.f};
    return prepareRack(state,&expanded);
}

void BackendEffects::initializeRack(const LayerEffectsState& state,
                                    const std::array<float,layerRackFamilyCount>& amount,double hostBpm) noexcept {
    warbleSpeedWrites_=state.warbleSpeedWrites;
    warbleToleranceWrites_=state.warbleToleranceWrites;
    configureRack(state,amount,hostBpm);
    configureOriginalChorusReturn(state.values[originalChorusReturnControl],true);
    if(state.model(0)!=0)equalizer_.reset();
    if(state.model(1)==1)driveCabinet_.reset();
    if(state.model(1)==2)fuzz_.reset();
    if(state.model(2)!=0)characterChorus_.reset();
    if(state.model(3)!=0)tempoEcho_.reset();
    if(!originalScopeActive_&&tapeWarbleReady_.load(std::memory_order_acquire)&&(state.model(4)==1||state.blueLatencyReserved)) {
        tapeWarble_.reset();blueProcessedFrames_.store(0,std::memory_order_relaxed);
    }
    for(int family=0;family<layerRackFamilyCount;++family) {
        rackModels_[family]=state.model(family);
        rackBypassGain_[family]=state.bypass(family)?0.f:1.f;
    }
    rackOrder_=state.order;rackLatencyReserved_=rackLatencyFrames(state,sampleRate_,nativeClock_)!=0;
    fuzzLatencyReserved_=state.latencyReserved||state.model(1)==2;
    warbleDelay_=warbleSlotLatencyFrames(state,sampleRate_,nativeClock_);purple_->setCommonDelay(warbleDelay_);
    octaver_->setCommonDelay(state.legacyPitchTopology&&state.model(4)==0?warbleDelay_:0);
    setRackReferenceDelay(rackLatencyFrames(state,sampleRate_,nativeClock_),true);
    rackEngaged_=!state.original();rackToneAmount_=amount[0];rackGain_=1.f;rackFade_=0;
    rackActiveAmounts_=amount;rackResetPending_=false;
    drivePadding_={};for(auto& channel:rackDry_)std::fill(channel.begin(),channel.end(),0.f);
    drivePaddingWrite_=rackDryWrite_=rackDryValid_=0;
}

void BackendEffects::configureRack(const LayerEffectsState& state,
                                   const std::array<float,layerRackFamilyCount>& amount,double hostBpm) noexcept {
    const float mix=state.model(2)==0?.5f*amount[2]:0.f;
    studioChorus_.setMix(mix,mix);
    if(equalizerReady_) {
        auto p=rackEqualizer(state);p.enabled=p.enabled&&state.model(0)!=0;
        equalizer_.setParameters(p);
    }
    if(driveReady_) {
        auto p=rackDrive(state,amount[1]);p.enabled=p.enabled&&state.model(1)==1;
        driveCabinet_.setParameters(p);
    }
    if(fuzzReady_) {
        auto p=rackFuzz(state,amount[1]);p.enabled=p.enabled&&state.model(1)==2;
        fuzz_.setParameters(p);
    }
    if(characterChorusReady_.load(std::memory_order_acquire)) {
        auto p=rackChorus(state,amount[2]);p.enabled=p.enabled&&state.model(2)!=0;
        characterChorus_.setParameters(p);
    }
    if(tempoEchoReady_.load(std::memory_order_acquire)) {
        auto p=rackEcho(state,amount[3],hostBpm);p.enabled=p.enabled&&state.model(3)!=0;
        tempoEcho_.setParameters(p);
    }
    configureWarble(state,amount[4]);
    octaver_->configure(state,amount[5]);
    if(sc55Canvas_) {
        const float target=state.model(3)==0&&!state.bypass(3)?amount[3]*.4f:0.f;
        if(target!=echoReturnTarget_) {
            echoReturnTarget_=target;echoReturnRemaining_=echoReturnRampFrames_;
            echoReturnStep_=(target-echoReturn_)/static_cast<float>(echoReturnRemaining_);
        }
    }
}

void BackendEffects::configureWarble(const LayerEffectsState& state,float amount) noexcept {
    purple_->configure(state,amount);
    if(tapeWarbleReady_.load(std::memory_order_acquire)) {
        using mitfx::ParameterRevision;
        const auto revision=[](std::optional<std::uint32_t> incoming,
                               std::optional<std::uint32_t>& previous) noexcept {
            auto result=ParameterRevision::detectValueChange;
            if(incoming) {
                if(previous) {
                    const auto writes=*incoming-*previous;
                    if(writes!=0)result=(writes&1u)?ParameterRevision::toggle:ParameterRevision::unchanged;
                }
                previous=incoming;
            }
            return result;
        };
        const auto toleranceRevision=revision(state.warbleToleranceWrites,warbleToleranceWrites_);
        const auto speedRevision=revision(state.warbleSpeedWrites,warbleSpeedWrites_);
        tapeWarble_.setParameters(rackWarble(state,amount),toleranceRevision,speedRevision);
    }
}

bool BackendEffects::setRackReferenceDelay(unsigned delay,bool initial) noexcept {
    if(delay>=rackDryCapacity_)return false;
    if(initial) {
        referenceDelays_={delay,0,0,0,0,0};referenceWeights_={1.,0.,0.,0.,0.,0.};
        referenceStartWeights_=referenceWeights_;referenceCount_=1;referenceTarget_=0;
        referenceFadePosition_=0;referenceFading_=false;rackDryDelay_=delay;return true;
    }
    if(delay==rackDryDelay_)return true;
    unsigned target=0;
    while(target<referenceCount_&&referenceDelays_[target]!=delay)++target;
    if(target==referenceCount_) {
        if(referenceCount_==referenceDelays_.size())return false;
        referenceDelays_[referenceCount_++]=delay;
    }
    referenceStartWeights_=referenceWeights_;referenceTarget_=target;
    referenceFadePosition_=0;referenceFading_=true;rackDryDelay_=delay;
    return true;
}

std::array<float,2> BackendEffects::advanceRackReference(std::array<float,2> input) noexcept {
    // Hold the existing populated reference until the larger tap exists. No
    // control change fades toward zero-filled newly admitted storage.
    if(referenceFading_&&rackDryValid_>=referenceDelays_[referenceTarget_]) {
        const auto length=std::max<std::size_t>(1,echoReturnRampFrames_);
        if(referenceFadePosition_<length)++referenceFadePosition_;
        const double progress=static_cast<double>(referenceFadePosition_)/static_cast<double>(length);
        for(unsigned tap=0;tap<referenceCount_;++tap)
            referenceWeights_[tap]=referenceStartWeights_[tap]*(1.-progress)+(tap==referenceTarget_?progress:0.);
        if(referenceFadePosition_==length)referenceFading_=false;
    }
    const auto read=[&](unsigned delay) noexcept {
        if(delay==0)return input;
        std::array<float,2> result{};
        if(rackDryValid_>=delay) {
            const auto at=(rackDryWrite_+rackDryCapacity_-delay)%rackDryCapacity_;
            result={rackDry_[0][at],rackDry_[1][at]};
        }
        return result;
    };
    std::array<float,2> output{};
    std::array<double,2> mixed{};
    for(unsigned tap=0;tap<referenceCount_;++tap)if(referenceWeights_[tap]!=0.) {
        const auto value=read(referenceDelays_[tap]);
        if(referenceWeights_[tap]==1.) {output=value;break;}
        for(int ch=0;ch<2;++ch)mixed[size_t(ch)]+=referenceWeights_[tap]*static_cast<double>(value[size_t(ch)]);
    }
    bool exact=false;
    for(unsigned tap=0;tap<referenceCount_;++tap)exact=exact||referenceWeights_[tap]==1.;
    if(!exact)for(int ch=0;ch<2;++ch)output[size_t(ch)]=static_cast<float>(mixed[size_t(ch)]);
    for(int ch=0;ch<2;++ch)rackDry_[size_t(ch)][rackDryWrite_]=input[size_t(ch)];
    if(rackDryValid_<rackDryCapacity_)++rackDryValid_;
    if(++rackDryWrite_==rackDryCapacity_)rackDryWrite_=0;
    return output;
}

std::array<float,2> BackendEffects::processBlue(std::array<float,2> input) noexcept {
    if(!tapeWarbleReady_.load(std::memory_order_acquire))return input;
    const bool callbackMode=nativeClock_.profile==mitfx::NativeBlockProfile::callbacks;
    if(!blueAvailableForScope()) {
        if(callbackMode&&!originalScopeActive_&&!missingDeclarationReported_) {
            missingDeclarationReported_=true;abortBlueScope(true);
        } else if(originalScopeActive_&&!originalFallbackRendered_) {
            // Actual dry rendering during a skipped/late-ready scope must not
            // later reveal an old wet ring or the cold zero-filled wet prefix.
            retireBlueWet();originalFallbackRendered_=true;
        }
        return input;
    }
    std::array<float,2> result;
    if(callbackMode) {
        float left=input[0],right=input[1];
        if(!tapeWarble_.processNativeBlockPart(&left,&right,1)) {
            abortBlueScope(true);return input;
        }
        result={left,right};
    } else result=tapeWarble_.processSample(input[0],input[1]);
    blueInitialOracle_.store(false,std::memory_order_relaxed);
    const auto capacity=static_cast<unsigned>(mitfx::TapeWarble2::latencyFramesForRate(sampleRate_,nativeClock_))+1;
    const auto frames=blueProcessedFrames_.load(std::memory_order_relaxed);
    if(frames<capacity)blueProcessedFrames_.store(frames+1,std::memory_order_relaxed);
    return result;
}

std::array<float,2> BackendEffects::audibleBlue(std::array<float,2> wet,std::array<float,2> dry,bool& audible) noexcept {
    if(!blueAvailableForScope())return dry;
    if(!blueRecoveryRequired_.load(std::memory_order_acquire)){audible=true;return wet;}
    const auto nativeDelay=static_cast<unsigned>(mitfx::TapeWarble2::latencyFramesForRate(sampleRate_,nativeClock_));
    if(blueProcessedFrames_.load(std::memory_order_relaxed)<=nativeDelay)return dry;
    audible=true;
    blueRecoveryPresence_=std::min(1.,blueRecoveryPresence_+1./static_cast<double>(echoReturnRampFrames_));
    if(blueRecoveryPresence_==1.) {
        blueRecoveryRequired_.store(false,std::memory_order_release);return wet;
    }
    for(int ch=0;ch<2;++ch)wet[size_t(ch)]=static_cast<float>(static_cast<double>(dry[size_t(ch)])
        +blueRecoveryPresence_*(static_cast<double>(wet[size_t(ch)])-dry[size_t(ch)]));
    return wet;
}

std::array<float,2> BackendEffects::originalTone(std::array<float,2> signal,
                                                float coefficient,float amount) noexcept {
    for(std::size_t channel=0;channel<2;++channel) {
        auto& value=signal[channel];
        toneState_[channel]+=coefficient*(value-toneState_[channel]);
        if(std::abs(toneState_[channel])<1.e-20f)toneState_[channel]=0.f;
        if(amount>0)value+=(toneState_[channel]-value)*amount;
    }
    return signal;
}

void BackendEffects::configureOriginalChorusReturn(float db,bool initial) noexcept {
    const float target=db==0.f?1.f:std::pow(10.f,db*.05f);
    if(initial){originalChorusReturn_=originalChorusReturnTarget_=target;originalChorusReturnRemaining_=0;return;}
    if(target==originalChorusReturnTarget_)return;
    originalChorusReturnTarget_=target;originalChorusReturnRemaining_=echoReturnRampFrames_;
    originalChorusReturnStep_=(target-originalChorusReturn_)/float(originalChorusReturnRemaining_);
}
float BackendEffects::advanceOriginalChorusReturn() noexcept {
    if(originalChorusReturnRemaining_>0){originalChorusReturn_+=originalChorusReturnStep_;
        if(--originalChorusReturnRemaining_==0)originalChorusReturn_=originalChorusReturnTarget_;}
    return originalChorusReturn_;
}
std::array<float,2> BackendEffects::processStudioChorus(std::array<float,2> input,float presence) noexcept {
    const auto effected=studioChorus_.process(input[0],input[1],advanceOriginalChorusReturn());
    if(presence==0.f)return input;
    if(presence==1.f)return effected;
    for(int c=0;c<2;++c)input[c]+=(effected[c]-input[c])*presence;
    return input;
}

std::array<float,2> BackendEffects::originalEcho(std::array<float,2> signal,float amount) noexcept {
    if(sc55Canvas_) {
        const auto wet=sc55Echo_.process((signal[0]+signal[1])*.5f,64,64,true);
        if(echoReturnRemaining_>0) {
            echoReturn_+=echoReturnStep_;
            if(--echoReturnRemaining_==0)echoReturn_=echoReturnTarget_;
        }
        return {signal[0]+wet[0]*echoReturn_,signal[1]+wet[1]*echoReturn_};
    }
    const auto eLeft=(echoWrite_+echo_[0].size()-static_cast<std::size_t>(sampleRate_*.29))%echo_[0].size();
    const auto eRight=(echoWrite_+echo_[1].size()-static_cast<std::size_t>(sampleRate_*.37))%echo_[1].size();
    const float wetLeft=echo_[0][eLeft],wetRight=echo_[1][eRight];
    echo_[0][echoWrite_]=amount>0?signal[0]+wetRight*.32f:0.f;
    echo_[1][echoWrite_]=amount>0?signal[1]+wetLeft*.32f:0.f;
    return {signal[0]+wetLeft*amount*.4f,signal[1]+wetRight*amount*.4f};
}

bool BackendEffects::processRack(std::span<float> left,std::span<float> right,
                                  const std::array<float,layerRackFamilyCount>& input,
                                  const LayerEffectsState& state,double hostBpm,
                                  std::span<const WarbleParameterWrite> parameterWrites) noexcept {
    layerSignals_={};
    if(left.size()!=right.size()||!rackReady(state))return false;
    purple_->beginAudio();
    octaver_->beginAudio();
    struct PurpleLease {
        PurpleRuntime* runtime;
        ~PurpleLease() { runtime->endAudio(); }
    } purpleLease{purple_.get()};
    struct OctaverLease {
        OctaverRuntime* runtime;
        ~OctaverLease() { runtime->endAudio(); }
    } octaverLease{octaver_.get()};
    std::uint32_t lastWriteFrame=0;
    for(const auto& write:parameterWrites) {
        if(write.frame<lastWriteFrame||write.frame>=left.size()||
           (write.control!=warbleSpeedControl&&write.control!=warbleToleranceControl)||
           !validRackValue(layerRackDescriptors[write.control],write.value))return false;
        lastWriteFrame=write.frame;
    }
    auto active=state;
    auto applyParameterWrite=[&](const WarbleParameterWrite& write,float amount) noexcept {
        active.values[write.control]=write.value;
        active.warbleWrites(write.control)=write.writes;
        configureWarble(active,amount);
    };
    std::array<float,layerRackFamilyCount> amount{};
    for(std::size_t i=0;i<layerRackFamilyCount;++i)amount[i]=std::isfinite(input[i])?std::clamp(input[i],0.f,1.f):0.f;
    if(rackResetPending_)initializeRack(state,amount,hostBpm);
    configureOriginalChorusReturn(state.values[originalChorusReturnControl]);
    const auto totalLatency=rackLatencyFrames(state,sampleRate_,nativeClock_);
    const auto requestedWarbleDelay=warbleSlotLatencyFrames(state,sampleRate_,nativeClock_);
    const bool requestedFuzz=state.latencyReserved||state.model(1)==2;
    const bool reserve=totalLatency!=0;
    if(rackLatencyReserved_&&!reserve)return false; // Requires a new latency epoch/reset.
    if(fuzzLatencyReserved_&&!requestedFuzz)return false;
    if(requestedWarbleDelay<warbleDelay_)return false;
    studioChorus_.setTempo(hostBpm);
    if(!rackEngaged_&&state.original()) {
        // Deliberately keep the established loop (including its arithmetic
        // order and legacy two-pointer API) intact for Original programs.
        const std::array<float,4> legacyAmount{amount[0],amount[1],amount[2],amount[3]};
        for(std::size_t frame=0;frame<left.size();++frame)advanceRackReference({left[frame],right[frame]});
        process(left,right,legacyAmount);
        rackActiveAmounts_=amount;
        configureRack(state,amount,hostBpm);
        const bool chorusReady=characterChorusReady_.load(std::memory_order_acquire);
        const bool echoReady=tempoEchoReady_.load(std::memory_order_acquire);
        auto write=parameterWrites.begin();
        for(std::size_t frame=0;frame<left.size();++frame) {
            while(write!=parameterWrites.end()&&write->frame==frame)applyParameterWrite(*write++,amount[4]);
            const std::array<float,2> slotInput{left[frame],right[frame]};
            purple_->delayed(slotInput); // The original fast path has Warble last.
            processBlue(slotInput); // No-op until Blue is explicitly prewarmed.
            if(chorusReady)characterChorus_.processSample(0.f,0.f);
            if(echoReady)tempoEcho_.processSample(0.f,0.f);
        }
        return true;
    }
    if(!rackEngaged_) {rackEngaged_=true;rackToneAmount_=amount[0];}
    // Reserve latency immediately at the caller's prepared routing epoch;
    // switching Drive models cannot change this reservation mid-session.
    rackLatencyReserved_=reserve;
    fuzzLatencyReserved_=requestedFuzz;
    if(!setRackReferenceDelay(totalLatency))return false;
    bool changed=rackOrder_!=state.order||requestedWarbleDelay!=warbleDelay_||referenceFading_;
    for(int family=0;family<layerRackFamilyCount;++family) {
        const bool modelChanged=rackModels_[family]!=state.model(family);
        changed=changed||modelChanged;
        // New authored Amount belongs to the new model. Keep the outgoing
        // model at its previous Amount until it is inaudible at the dry commit.
        if(!modelChanged)rackActiveAmounts_[family]=amount[family];
    }
    if(changed&&rackFade_!=1)rackFade_=1;
    else if(!changed&&rackFade_==1)rackFade_=2;
    auto setActiveModels=[&]() noexcept {
        for(int family=0;family<layerRackFamilyCount;++family)active.values[layerRackOffsets[family]]=static_cast<float>(rackModels_[family]);
        active.order=rackOrder_;
    };
    setActiveModels();configureRack(active,rackActiveAmounts_,hostBpm);
    const bool chorusReady=characterChorusReady_.load(std::memory_order_acquire);
    const bool echoReady=tempoEchoReady_.load(std::memory_order_acquire);
    const bool warbleReady=tapeWarbleReady_.load(std::memory_order_acquire);
    constexpr float pi=3.14159265358979323846f;
    const float step=1.f/static_cast<float>(echoReturnRampFrames_);
    const auto toneCoefficient=[&]() noexcept {
        const float cutoff=18000.f*std::pow(600.f/18000.f,rackActiveAmounts_[0]);
        return 1.f-std::exp(-2.f*pi*std::min(cutoff,static_cast<float>(sampleRate_*.45))/static_cast<float>(sampleRate_));
    };
    float coefficient=toneCoefficient();
    auto parameterWrite=parameterWrites.begin();
    for(std::size_t frame=0;frame<left.size();++frame) {
        while(parameterWrite!=parameterWrites.end()&&parameterWrite->frame==frame)
            applyParameterWrite(*parameterWrite++,rackActiveAmounts_[4]);
        for(int family=0;family<layerRackFamilyCount;++family) {
            const float target=state.bypass(family)?0.f:1.f;
            rackBypassGain_[family]+=std::clamp(target-rackBypassGain_[family],-step,step);
        }
        rackToneAmount_+=std::clamp(rackActiveAmounts_[0]-rackToneAmount_,-step,step);
        std::array<float,2> signal{left[frame],right[frame]};
        const auto alignedDry=advanceRackReference(signal);
        for(const int family:rackOrder_) {
            const int model=rackModels_[family];
            const float originalAmount=rackActiveAmounts_[family]*rackBypassGain_[family];
            const auto beforeEffect=signal;
            bool audible=family<4;
            const bool meterActive=rackGain_>0.f&&originalAmount>0.f&&!state.bypass(family);
            std::uint32_t inputClamps{},feedbackClamps{};
            switch(family) {
            case 0:
                if(model==0)signal=originalTone(signal,coefficient,originalAmount);
                else {
                    const auto wet=equalizer_.processSample(signal[0],signal[1]);
                    for(int ch=0;ch<2;++ch)signal[ch]+= (wet[ch]-signal[ch])*rackToneAmount_;
                }
                break;
            case 1:
                if(model==0) {
                    const float drive=1.f+originalAmount*8.f,normalization=1.f/drive;
                    if(originalAmount>0)for(auto& value:signal)
                        value+=(std::tanh(value*drive)*normalization-value)*originalAmount;
                } else if(model==1)signal=driveCabinet_.processSample(signal[0],signal[1]);
                else signal=fuzz_.processSample(signal[0],signal[1]);
                if(fuzzLatencyReserved_) {
                    for(int ch=0;ch<2;++ch) {
                        const float delayed=drivePadding_[ch][drivePaddingWrite_];
                        drivePadding_[ch][drivePaddingWrite_]=model==2?0.f:signal[ch];
                        if(model!=2)signal[ch]=delayed;
                    }
                    drivePaddingWrite_=(drivePaddingWrite_+1)%mitfx::RussianFuzz::latencyFrames;
                }
                break;
            case 2:
                signal=model==0?processStudioChorus(signal,rackBypassGain_[2]):
                                 characterChorus_.processSample(signal[0],signal[1]);
                break;
            case 3:
                if(model==0)signal=originalEcho(signal,originalAmount);
                else {
                    const auto inputBefore=meterActive?tempoEcho_.inputGuardCount():0;
                    const auto feedbackBefore=meterActive?tempoEcho_.overloadCount():0;
                    signal=tempoEcho_.processSample(signal[0],signal[1]);
                    if(meterActive) {
                        inputClamps=static_cast<std::uint32_t>(tempoEcho_.inputGuardCount()-inputBefore);
                        feedbackClamps=static_cast<std::uint32_t>(tempoEcho_.overloadCount()-feedbackBefore);
                    }
                }
                break;
            case 4: {
                if(active.legacyPitchTopology&&rackModels_[5]!=0&&model==0)break;
                // One common input reference advances before either profile.
                // Hidden Blue keeps its canonical activity/RNG clock on real
                // input; its intrinsic delay is never applied to Purple/Off.
                const auto commonDry=purple_->delayed(signal);
                const auto blue=warbleReady?processBlue(signal):signal;
                if(model==2) {
                    signal=purple_->process(signal,commonDry,audible);
                } else if(model==1)signal=audibleBlue(blue,commonDry,audible);
                else signal=commonDry;
                break;
            }
            case 5:
                if(model!=0){
                    if(active.legacyPitchTopology&&rackModels_[4]==0){
                        const auto commonDry=purple_->delayed(signal);
                        if(warbleReady)processBlue(signal);
                        signal=octaver_->process(model+2,signal,commonDry,audible);
                    }else signal=octaver_->process(model+2,signal,signal,audible);
                }
                break;
            }
            if(meterActive&&audible) {
                auto& meter=layerSignals_[family];
                if(meter.model!=model)meter={};
                meter.active=true;
                meter.model=model;
                meter.observeInput(beforeEffect[0],beforeEffect[1]);
                meter.observeOutput(signal[0],signal[1]);
                if(family==3&&model!=0) {
                    meter.addOverload(EffectOverload::inputGuard,inputClamps);
                    meter.addOverload(EffectOverload::feedbackGuard,feedbackClamps);
                }
            }
        }
        // Delay histories advance exactly once, even while their model is
        // hidden. Fixed cores retire at the dry commit below instead.
        if(rackModels_[0]!=0)originalTone({0.f,0.f},coefficient,0.f);
        if(rackModels_[2]!=0)processStudioChorus({0.f,0.f},0.f);
        else if(chorusReady)characterChorus_.processSample(0.f,0.f);
        if(rackModels_[3]!=0)originalEcho({0.f,0.f},0.f);
        else if(echoReady)tempoEcho_.processSample(0.f,0.f);
        echoWrite_=(echoWrite_+1)%echo_[0].size();
        // Fade only the effect difference, around the same integer latency as
        // the active chain. Held dry notes continue through a routing change.
        for(int ch=0;ch<2;++ch)signal[ch]=rackGain_==1.f?signal[ch]:
            rackGain_==0.f?alignedDry[ch]:alignedDry[ch]+(signal[ch]-alignedDry[ch])*rackGain_;
        left[frame]=signal[0];right[frame]=signal[1];
        if(rackFade_==1) {
            rackGain_=std::max(0.f,rackGain_-step);
            const bool purpleTapReady=rackModels_[4]!=2||state.model(4)!=2||purple_->paddingReady(requestedWarbleDelay);
            const bool octaverTapReady=rackModels_[5]!=state.model(5)
                ||octaver_->paddingReady(rackModels_[5]==0?0:rackModels_[5]+2,state.legacyPitchTopology&&state.model(4)==0?requestedWarbleDelay:0);
            if(rackGain_==0.f&&!referenceFading_&&purpleTapReady&&octaverTapReady) {
                // These resets clear small fixed structs only. Retiring once
                // prevents hidden oversampling/IIR cost and stale return;
                // order-only edits and the shared EQ mode retain histories.
                if(rackModels_[0]!=0&&state.model(0)==0)equalizer_.reset();
                if(rackModels_[1]==1&&state.model(1)!=1)driveCabinet_.reset();
                if(rackModels_[1]==2&&state.model(1)!=2)fuzz_.reset();
                const auto oldWarbleModel=rackModels_[4];
                if(oldWarbleModel==2&&state.model(4)!=2)purple_->requestReset(false,!keepPreparedModels_);
                if(rackModels_[5]!=state.model(5)&&rackModels_[5]!=0) {
                    if(keepPreparedModels_)octaver_->recoverModel(rackModels_[5]+2);
                    else octaver_->retireModel(rackModels_[5]+2);
                }
                warbleDelay_=requestedWarbleDelay;purple_->setCommonDelay(warbleDelay_);
                octaver_->setCommonDelay(state.legacyPitchTopology&&state.model(4)==0?warbleDelay_:0);
                if(oldWarbleModel!=2&&state.model(4)==2)purple_->beginOutputRecovery();
                for(int family=0;family<layerRackFamilyCount;++family)rackModels_[family]=state.model(family);
                rackOrder_=state.order;rackActiveAmounts_=amount;setActiveModels();
                configureRack(active,rackActiveAmounts_,hostBpm);coefficient=toneCoefficient();
                rackFade_=2;
            }
        } else if(rackFade_==2) {
            rackGain_=std::min(1.f,rackGain_+step);
            if(rackGain_==1.f)rackFade_=0;
        }
    }
    return true;
}

bool BackendEffects::processRack(std::span<float> left,std::span<float> right,
                                 const std::array<float,4>& input,const LayerEffectsState& state,
                                 double hostBpm) noexcept {
    const std::array<float,layerRackFamilyCount> expanded{input[0],input[1],input[2],input[3],0.f};
    return processRack(left,right,expanded,state,hostBpm);
}
}
