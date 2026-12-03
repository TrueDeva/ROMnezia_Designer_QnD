#include "Env90ControlPath.h"
#include "chronosynth/dmsynth_env90_render_ramp.hpp"
#include "chronosynth/dmsynth_voice_release_policy.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>

namespace qnd {
namespace {
using namespace chronosynth::dmsynth;
namespace native=chronosynth::dmsynth::env90;
constexpr auto maxTime=std::uint64_t(std::numeric_limits<std::int64_t>::max());
std::int64_t add(std::int64_t a,std::int64_t b) noexcept {
    return std::bit_cast<std::int64_t>(std::bit_cast<std::uint64_t>(a)+std::bit_cast<std::uint64_t>(b));
}
std::int64_t sub(std::int64_t a,std::int64_t b) noexcept {
    return std::bit_cast<std::int64_t>(std::bit_cast<std::uint64_t>(a)-std::bit_cast<std::uint64_t>(b));
}
}
bool Env90ServiceClock::map(std::int64_t delta,std::uint32_t rate,std::int64_t& ticks) noexcept {
    if(rate==0) return false;
    const auto product=std::bit_cast<std::int64_t>(std::bit_cast<std::uint64_t>(delta)*10000U);
    ticks=std::bit_cast<std::int64_t>(std::bit_cast<std::uint64_t>(product/std::int64_t(rate))*1000U);
    return true;
}
std::int64_t Env90ServiceClock::correctOffset(std::int64_t offset,std::int64_t mapped,std::int64_t clock) noexcept {
    return sub(offset,sub(add(offset,mapped),clock)/100);
}

struct Env90ControlPath::State {
    struct Voice {
        std::uint32_t id{};
        std::uint8_t channel{},key{},profile{},velocity{};
        bool held{},pending{};
        std::uint64_t start{},releaseTime{maxTime},releaseDuration{},cursor{},interval{};
        std::uint16_t releaseLevel{};
        native::DmsynthEnv90RendererStateCandidate renderer{};
    };
    Env90TvaCore core;
    std::array<std::int32_t,1001> gains;
    std::array<Env90PreparedVoice,16> profiles{};
    unsigned profileCount{};
    std::array<Voice,maximumVoices> voices{};
    std::array<unsigned,maximumVoices> active{},free{};
    unsigned activeCount{},freeCount{maximumVoices};
    std::array<std::uint8_t,16> pedal{};
    std::array<Env90ControlSample,maximumRequestFrames> output{};
    unsigned outputFrames{},readCursor{},observations{};
    std::uint64_t time{};
    std::uint32_t nextId{1},rate{};
    explicit State(const Env90TvaCore::AttackCurve& c):core(c) {
        for(unsigned n=0;n<maximumVoices;++n) free[n]=maximumVoices-1-n;
    }
    Env90SourceVoice sourceIdentity(const Voice& v) const noexcept {
        return {v.id,profiles[v.profile].selectionKey,v.start,v.profile,v.channel,v.key,v.velocity};
    }
    void beginRelease(Voice& v,std::uint64_t requested,bool forced) noexcept {
        if(!forced && !v.held) return;
        const auto& p=profiles[v.profile];
        const auto selected=(!v.held&&!v.pending)?v.releaseTime:std::max(requested,v.start+1);
        Env90TvaResult atOff;
        (void)core.beforeRelease(p.attack,p.decay,p.sustain,selected-v.start,atOff);
        v.releaseTime=selected;
        v.releaseLevel=std::uint16_t(atOff.level);
        v.releaseDuration=(std::uint64_t(p.release)*v.releaseLevel)/1000;
        if(forced) v.releaseDuration=std::min(v.releaseDuration,std::uint64_t(rate/70));
        v.held=false;v.pending=false;
    }
    void releaseEvent(Voice& v,VoiceReleaseEvent event,std::uint64_t t) noexcept {
        if(!v.held && event!=VoiceReleaseEvent::forced_voice_reclaim) return;
        const auto decision=plan_voice_release_transition({v.pending},event,pedal[v.channel]!=0,rate);
        if(!decision) return; // Preflight fixes rate to the qualified profile.
        v.pending=decision->next_state.pending_release;
        if(decision->action==VoiceReleaseAction::begin_normal_release) beginRelease(v,t,false);
        if(decision->action==VoiceReleaseAction::begin_forced_release) beginRelease(v,t,true);
    }
    void event(const Env90NativeEvent& e) noexcept {
        auto kind=e.kind;
        if(kind==Env90EventKind::noteOn && e.value==0) kind=Env90EventKind::noteOff;
        if(kind==Env90EventKind::sustain) {
            pedal[e.channel]=e.value;
            if(e.value==0) for(unsigned n=0;n<activeCount;++n) {
                auto& v=voices[active[n]];
                if(v.channel==e.channel && v.pending) releaseEvent(v,VoiceReleaseEvent::sustain_pedal_released,e.sample);
            }
            return;
        }
        if(kind==Env90EventKind::noteOn) {
            const auto& p=profiles[e.profile];
            NoteOnRetriggerIncoming incoming{p.selectionKey,e.channel,e.key,p.keyGroup,1,p.selfNonexclusive,e.value};
            if(p.channelNoteOnNormalRelease) for(unsigned n=0;n<activeCount;++n) {
                auto& v=voices[active[n]];
                if(v.channel==e.channel) beginRelease(v,e.sample,false);
            }
            // Independent ordered traversals; neither predicate filters held.
            for(unsigned pass=0;pass<2;++pass) for(unsigned n=0;n<activeCount;++n) {
                auto& v=voices[active[n]]; const auto& old=profiles[v.profile];
                const auto match=plan_note_on_retrigger_release_passes(incoming,
                    {old.selectionKey,v.channel,v.key,old.keyGroup,1,100});
                if(pass==0?match.same_key_pass:match.key_group_pass) beginRelease(v,e.sample,true);
            }
            const auto slot=free[--freeCount];
            auto& v=voices[slot];v=Voice{};
            v.id=nextId++;v.channel=e.channel;v.key=e.key;v.profile=e.profile;v.velocity=e.value;v.held=true;
            v.start=e.sample;v.cursor=e.sample-1;v.interval=p.initialInterval;
            v.renderer={v.id,p.initialLeftInput,p.initialRightInput,0,p.initialLeftGain,p.initialRightGain,p.phaseStep};
            for(unsigned n=activeCount;n>0;--n) active[n]=active[n-1];
            active[0]=slot;++activeCount;
            return;
        }
        for(unsigned n=0;n<activeCount;++n) {
            auto& v=voices[active[n]];
            if(v.channel!=e.channel || !v.held) continue;
            if(kind==Env90EventKind::noteOff && v.key==e.key) releaseEvent(v,VoiceReleaseEvent::note_off,e.sample);
            if(kind==Env90EventKind::allNotesOff) releaseEvent(v,VoiceReleaseEvent::all_notes_off,e.sample);
            if(kind==Env90EventKind::allSoundOff) releaseEvent(v,VoiceReleaseEvent::all_sound_off,e.sample);
        }
    }
    bool renderVoice(Voice& v,std::uint64_t requestEnd,Env90PathCallbacks cb,
                     std::span<Env90SegmentObservation> trace,bool& alive) noexcept {
        const auto& p=profiles[v.profile];
        const auto identity=sourceIdentity(v);
        const auto persisted=std::bit_cast<std::int64_t>(v.cursor);
        auto start=std::max(time,v.start);
        if(persisted>=0) start=std::max(start,std::uint64_t(persisted));
        unsigned zeroUpdates=0;
        alive=true;
        if(start>=requestEnd) return true;
        while(start<requestEnd) {
            const auto oldInterval=v.interval;
            const auto end=start+std::min(v.interval,requestEnd-start);
            auto next=p.rendererInterval;
            if(persisted<std::int64_t(v.releaseTime) && v.releaseTime<requestEnd)
                next=std::min(next,std::uint64_t(std::int64_t(v.releaseTime)-persisted));
            Env90TvaResult envelope;
            const bool afterRelease=end>v.releaseTime;
            const bool ok=afterRelease?core.release(v.releaseLevel,v.releaseDuration,end-v.releaseTime,envelope):
                core.beforeRelease(p.attack,p.decay,p.sustain,end-v.start,envelope);
            if(!ok) return false;
            next=std::min(next,envelope.nextUpdateSamples);
            for(auto other:p.otherIntervals) next=std::min(next,other);
            std::int32_t attenuation;
            if(!core.attenuation(envelope.level,attenuation)) return false;
            const auto leftInput=p.leftLevel+attenuation,rightInput=p.rightLevel+attenuation;
            const auto left=core.gainTarget(leftInput,gains).value;
            const auto right=core.gainTarget(rightInput,gains).value;
            auto update=native::plan_env90_renderer_state_update_candidate(unsigned(end-start),v.renderer,
                leftInput,rightInput,0,left,right,p.phaseStep);
            using D=native::DmsynthEnv90RendererStateUpdateCandidate::Disposition;
            if(update.disposition==D::invalid_inputs) return false;
            bool rendererReturn=true;
            if(end>start) {
                auto ramp=*update.ramp_state;
                bool consumedAll=true;
                for(auto t=start;t<end;++t) {
                    // Scalar native mapping updates before the boundary sample.
                    (void)native::complete_scalar_env90_render_ramp_frame(ramp);
                    const auto source=cb.source(cb.context,identity,t,ramp.phase_step);
                    if(!source.available) {consumedAll=false;break;}
                    auto& out=output[std::size_t(t-time)];
                    out.weightedLeft+=std::int64_t(source.sample)*ramp.left_gain;
                    out.weightedRight+=std::int64_t(source.sample)*ramp.right_gain;
                }
                rendererReturn=cb.rendererResult(cb.context,identity,start,end);
                if(!consumedAll && rendererReturn) return false;
                if(consumedAll) native::finish_env90_render_ramp_block(ramp);
                const auto completed=native::complete_env90_renderer_state_update_candidate(update,ramp);
                if(!completed) return false;
                v.renderer=*completed;
            } else {
                if(++zeroUpdates>1 || next==0) return false;
                v.renderer=update.state_after_input_commit;
                rendererReturn=cb.rendererResult(cb.context,identity,start,end);
            }
            // Native condition is strict, and independent of whether PCM is 0.
            alive=!(afterRelease && attenuation< -8000) && rendererReturn;
            if(observations<trace.size()) trace[observations]={v.id,start,end,oldInterval,next,
                v.cursor,envelope.level,attenuation,left,right,alive};
            ++observations;
            v.interval=next;
            start=end;
            if(!alive) {v.releaseTime=end;break;}
        }
        // The persisted cursor changes only at the final native Render exit.
        if(start>=v.start) v.cursor=start;
        return true;
    }
};

Env90ControlPath::Env90ControlPath(const Env90TvaCore::AttackCurve& curve,
    std::span<const std::int32_t,1001> gains,std::span<const Env90PreparedVoice> profiles,std::uint32_t rate)
    :state_(std::make_unique<State>(curve)) {
    if(rate!=44100 || profiles.empty() || profiles.size()>16 ||
       std::any_of(gains.begin(),gains.end(),[](auto g){return g<0||g>4095;}))
        throw std::invalid_argument("Env90 control path requires the bounded 44.1k scalar profile and explicit gain words");
    for(const auto& p:profiles) {
        if(p.sustain>1000 || p.initialInterval>maxTime || p.rendererInterval==0 || p.rendererInterval>maxTime ||
           std::any_of(p.otherIntervals.begin(),p.otherIntervals.end(),[](auto n){return n==0||n>maxTime;}) ||
           p.leftLevel< -1000000 || p.leftLevel>1000000 || p.rightLevel< -1000000 || p.rightLevel>1000000 ||
           p.initialLeftInput< -1000000 || p.initialLeftInput>1000000 ||
           p.initialRightInput< -1000000 || p.initialRightInput>1000000 ||
           p.initialLeftGain<0 || p.initialLeftGain>4095 || p.initialRightGain<0 || p.initialRightGain>4095 ||
           p.phaseStep<0 || p.phaseStep>0x7fffff)
            throw std::invalid_argument("Unsupported Env90 prepared-voice domain");
    }
    state_->rate=rate;state_->profileCount=unsigned(profiles.size());
    std::copy(gains.begin(),gains.end(),state_->gains.begin());
    std::copy(profiles.begin(),profiles.end(),state_->profiles.begin());
}
Env90ControlPath::~Env90ControlPath()=default;
bool Env90ControlPath::beginNativeRequest(unsigned frames,std::span<const Env90NativeEvent> events,
    Env90PathCallbacks cb,std::span<Env90SegmentObservation> trace) noexcept {
    static_assert(sizeof(State)<=65536,"Review callback stack budget before enlarging the native path state");
    auto& s=*state_;
    if(!cb.source || !cb.rendererResult || frames==0 || frames>maximumRequestFrames || events.size()>256 ||
       s.readCursor!=s.outputFrames || frames>maxTime-s.time) return false;
    const auto end=s.time+frames;
    unsigned incoming=0;std::uint64_t prior=0;
    for(const auto& e:events) {
        if(e.channel>=16 || e.key>127 || e.value>127 || e.sample>=maxTime || e.sample>end || e.sample<prior ||
           e.kind<Env90EventKind::noteOn || e.kind>Env90EventKind::allSoundOff) return false;
        if(e.kind==Env90EventKind::noteOn && e.value!=0) {
            if(e.profile>=s.profileCount || e.sample>=maxTime-1) return false;
            ++incoming;
        }
        prior=e.sample;
    }
    // Unknown native overflow/steal policy is rejected, never silently invented.
    if(incoming>s.freeCount || incoming>std::numeric_limits<std::uint32_t>::max()-s.nextId) return false;
    auto trial=s; // Fixed bounded state, no heap or native pointer-store import.
    trial.observations=0;trial.readCursor=0;trial.outputFrames=frames;
    std::fill_n(trial.output.begin(),frames,Env90ControlSample{});
    for(const auto& e:events) trial.event(e);
    std::array<std::pair<Env90SourceVoice,std::uint64_t>,maximumVoices> retired{};unsigned retiredCount=0;
    for(unsigned n=0;n<trial.activeCount;) {
        const auto slot=trial.active[n];auto& voice=trial.voices[slot];bool alive;
        if(!trial.renderVoice(voice,end,cb,trace,alive)) return false;
        if(alive) {++n;continue;}
        retired[retiredCount++]={trial.sourceIdentity(voice),voice.releaseTime};
        trial.free[trial.freeCount++]=slot;
        for(unsigned i=n+1;i<trial.activeCount;++i) trial.active[i-1]=trial.active[i];
        --trial.activeCount;
    }
    trial.time=end;s=trial;
    if(cb.retired) for(unsigned n=0;n<retiredCount;++n) cb.retired(cb.context,retired[n].first,retired[n].second);
    return true;
}
unsigned Env90ControlPath::pull(std::span<Env90ControlSample> destination) noexcept {
    auto& s=*state_;const auto count=unsigned(std::min(destination.size(),std::size_t(s.outputFrames-s.readCursor)));
    std::copy_n(s.output.begin()+s.readCursor,count,destination.begin());s.readCursor+=count;return count;
}
void Env90ControlPath::reset(Env90PathCallbacks cb) noexcept {
    auto& s=*state_;
    if(cb.retired) for(unsigned n=0;n<s.activeCount;++n)
        cb.retired(cb.context,s.sourceIdentity(s.voices[s.active[n]]),s.time);
    s.activeCount=0;s.freeCount=maximumVoices;
    for(unsigned n=0;n<maximumVoices;++n) s.free[n]=maximumVoices-1-n;
    s.pedal.fill(0);s.output.fill({});s.outputFrames=s.readCursor=s.observations=0;s.time=0;
}
std::uint64_t Env90ControlPath::renderedNativeSamples() const noexcept {return state_->time;}
unsigned Env90ControlPath::activeVoices() const noexcept {return state_->activeCount;}
unsigned Env90ControlPath::traceCount() const noexcept {return state_->observations;}
unsigned Env90ControlPath::snapshot(std::span<Env90VoiceObservation> output) const noexcept {
    const auto& s=*state_;const auto count=unsigned(std::min(output.size(),std::size_t(s.activeCount)));
    for(unsigned n=0;n<count;++n) {
        const auto& v=s.voices[s.active[n]];
        output[n]={v.id,v.channel,v.key,true,v.held,v.pending,v.start,v.releaseTime,
            v.releaseDuration,v.cursor,v.interval,v.releaseLevel};
    }
    return count;
}
} // namespace qnd
