#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "PresetLibrary.h"
#include "OutputProtection.h"
#include "OutputMeter.h"
#include "VelocityCurve.h"
#include "DesignerEffects.h"
#include "StudioChorus.h"
#include <PatchControlBuild.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <bit>
#include <limits>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace qnd {
static_assert(canvasFirstType==Processor::canvasRoom1 && canvasLastType==Processor::canvasMovingHall);
static_assert(psxFirstType==Processor::psxRoom && psxLastType==Processor::psxPipe);
static_assert(lushFirstType==Processor::lushHall && lushLastType==Processor::lushShimmer);
static_assert(dmsynthWin98Type==Processor::dmsynthWin98Default && Processor::boundedShimmer==26);
namespace {
juce::String programFileLockName(const juce::File& file)
{
    auto path = file.getFullPathName();
#if JUCE_WINDOWS || JUCE_MAC
    path = path.toLowerCase();
#endif
    return "QnDProgram-" + juce::SHA256(path.toRawUTF8(), path.getNumBytesAsUTF8()).toHexString();
}

juce::String programDigest(const juce::ValueTree& program)
{
    auto xml = program.createXml();
    xml->removeAttribute("mediaFolder");
    const auto content = xml->toString();
    return juce::SHA256(content.toRawUTF8(), content.getNumBytesAsUTF8()).toHexString();
}

bool isProgramDigest(const juce::String& digest)
{
    return digest.length() == 64 && digest.containsOnly("0123456789abcdef");
}

bool validLayer(int i) { return i >= 0 && i < Processor::layerCount; }
bool validEffect(int i) { return i >= 0 && i < Processor::effectCount; }
constexpr int learnTargetBits = 12;
constexpr int learnTargetMask = (1 << learnTargetBits) - 1;
// Target-local flags so existing bindings retain their five velocity detents.
constexpr int expandedFixedVelocityMidi = 1 << 8;
constexpr int expandedSelectedVelocityMidi = 1 << 10;
constexpr size_t velocityBindingIndex = size_t(midi::LayerControl::velocity);
constexpr midi::Binding decodeSelectedLayerBinding(int packed) noexcept {
    return midi::decode(packed & ~expandedSelectedVelocityMidi);
}
constexpr uint64_t controllerEnabled = 4u;
constexpr uint64_t controllerBits = 7u;
// Older sessions omitted controller metadata when the stock map was off.
constexpr auto legacyControllerProfile = midi::ControllerProfile::miniLabMkII;
constexpr uint64_t defaultControllerSettings = uint64_t(midi::ControllerProfile::miniLab3) | controllerEnabled;
static_assert(Processor::midiLearnTargetCount <= learnTargetMask);
constexpr int learnTarget(int spec) noexcept { return spec < 0 ? -1 : spec & learnTargetMask; }
constexpr bool presetEncoderTarget(int target) noexcept {
    return target == Processor::midiTargetPresetAction(presets::MidiAction::browseBank)
        || target == Processor::midiTargetPresetAction(presets::MidiAction::browsePreset);
}
float bounded(float v, float low, float high) { return std::isfinite(v) ? std::clamp(v, low, high) : low; }
Processor::LayerView withStarterRack(Processor::LayerView layer, int patch) {
    layer.patch = patch;
    layer.rack = {};
    layer.effects.fill(0.f);
    layer.tapeWarbleAmount = layer.octaverAmount = 0.f;
    layer.legacyPitchControls = false;
    initializeStarterRack(layer.rack);
    layer.rackInitialized = layerRackModelFlag(0, 1); // Both EQ models use the same initialization.
    for (int family : {0, 1, 3, 4, 5})
        layer.rackInitialized |= layerRackModelFlag(family, layer.rack.model(family));
    return layer;
}
mitfx::NativeClockConfig blueClockForHost(double rate,int maximum) noexcept {
    const bool native=mitfx::TapeWarble2::nativeRateSupported(rate);
    return native&&maximum>=1&&maximum<=32768?
        mitfx::NativeClockConfig::callbacks(unsigned(maximum)):mitfx::NativeClockConfig{};
}
struct MasterSlot {
    DesignerEffects canvas;
    mitfx::BoundedShimmer shimmer;
    juce::AudioBuffer<float> shimmerScratch;
    juce::SmoothedValue<float> shimmerPresence;
    bool shimmerPrepared=false,shimmerSelected=false;
    juce::Reverb space;
    StudioChorus chorus;
    double pendingChorusPosition=std::numeric_limits<double>::quiet_NaN();
    juce::dsp::Phaser<float> phaser;
    juce::dsp::Compressor<float> compressor;
    juce::SmoothedValue<float> makeup;
    int previous = -1;
    mitfx::LongHall hall;
    mitfx::FetCompressor fet;
    mitfx::Equalizer equalizer;
    juce::SmoothedValue<float> equalizerMix;
    bool equalizerPrepared=false,equalizerUsed=false;
    std::atomic<bool> hallPrepared{false};
    bool fetPrepared=false,fetUsed=false,hallUsed=false,legacyRetiredForModern=false;
    double sampleRate=44100;
    juce::AudioBuffer<float> bypassScratch;
    juce::SmoothedValue<float> bypassPresence;
    std::array<std::array<float,mitfx::FetCompressor::maximumLatencySamples>,2> reservedDry{};
    unsigned reservedPosition=0,fetLatency=0;
    juce::AudioBuffer<float> transitionScratch;
    std::array<std::array<float,mitfx::FetCompressor::maximumLatencySamples>,2> transitionDry{};
    unsigned transitionPosition=0,transitionFade=0;
    int audibleType=-1;
    float audibleAmount=.35f,transitionGain=1.f,transitionStep=1.f/960.f;
    bool resetPending=true;
    EffectSignal signal;
    bool prepareRack(int type,const MasterEffectsState& state,float amount,bool initial) {
        if(type==Processor::longHall&&!hallPrepared.load(std::memory_order_acquire)) {
            hall.setParameters(rackHall(state,amount));
            if(!hall.prepare(sampleRate))return false;
            hallPrepared.store(true,std::memory_order_release);
        }
        if(initial&&type==Processor::fetCompressor&&fetPrepared){fet.setParameters(rackFet(state,amount));fet.reset();}
        if(initial&&masterEqualizerMode(type)!=0&&equalizerPrepared){
            equalizer.setParameters(rackMasterEqualizer(state,type));
            equalizer.reset();
            equalizerMix.setCurrentAndTargetValue(amount);
        }
        if(initial){audibleType=type;audibleAmount=amount;transitionGain=1;transitionFade=0;resetPending=false;}
        return type!=Processor::fetCompressor||fetPrepared;
    }
    void prepare(double rate, int block,const mitfx::BoundedShimmerParameters& parameters,bool selected) {
        sampleRate=rate;fetPrepared=fet.prepare(rate,size_t(block));fetLatency=unsigned(mitfx::FetCompressor::latencySamples(rate));
        bypassScratch.setSize(2,block,false,true,false);bypassPresence.reset(rate,.02);bypassPresence.setCurrentAndTargetValue(1);
        transitionScratch.setSize(2,block,false,true,false);transitionStep=1.f/float(std::max(1.,std::round(rate*.02)));
        equalizerPrepared=equalizer.prepare(rate);
        equalizerMix.reset(rate,.02);
        canvas.prepare(rate);
        shimmer.setParameters(parameters);shimmerPrepared=shimmer.prepare(rate);
        shimmerScratch.setSize(2,block,false,true,false);
        shimmerPresence.reset(rate,.02);shimmerPresence.setCurrentAndTargetValue(selected&&shimmerPrepared?1.f:0.f);
        shimmerSelected=selected;
        juce::dsp::ProcessSpec spec { rate, (juce::uint32)block, 2 };
        space.setSampleRate(rate); chorus.prepare(rate); phaser.prepare(spec); compressor.prepare(spec);
        phaser.setRate(0.3f); phaser.setCentreFrequency(900); phaser.setFeedback(0.25f);
        compressor.setAttack(12); compressor.setRelease(120);
        makeup.reset(rate,.01);makeup.setCurrentAndTargetValue(1);
    }
    void resetLegacy() { space.reset(); chorus.reset(); phaser.reset(); compressor.reset(); }
    void reset() { resetLegacy(); canvas.reset();shimmer.reset();if(hallPrepared.load(std::memory_order_acquire))hall.resetRealtime();fet.reset();equalizer.reset();equalizerUsed=false;reservedDry={};transitionDry={};reservedPosition=transitionPosition=transitionFade=0;transitionGain=1;resetPending=true;shimmerPresence.setCurrentAndTargetValue(shimmerSelected&&shimmerPrepared?1.f:0.f);previous=-1; }
    void process(float* left,float* right,int count,int type,float amount,const mitfx::BoundedShimmerParameters& parameters,const MasterEffectsState& state) {
        signal={};
        for(int offset=0;offset<count;){
            int frames=count-offset;
            const bool modern=type!=audibleType&&(type>=Processor::longHall||audibleType>=Processor::longHall);
            if(!resetPending&&(modern||transitionFade!=0)){
                const float distance=modern?transitionGain:1.f-transitionGain;
                frames=std::min(frames,std::max(1,int(std::ceil(distance/transitionStep))));
            }
            processSlice(left+offset,right+offset,frames,type,amount,parameters,state);offset+=frames;
        }
    }
    void processSlice(float* left,float* right,int count,int type,float amount,const mitfx::BoundedShimmerParameters& parameters,const MasterEffectsState& state) {
        if(resetPending||audibleType<0){audibleType=type;audibleAmount=amount;transitionGain=1;transitionFade=0;resetPending=false;
            if(type==Processor::longHall){hall.setParameters(rackHall(state,amount));hall.resetRealtime();}
            if(type==Processor::fetCompressor){fet.setParameters(rackFet(state,amount));fet.reset();}
            if(masterEqualizerMode(type)!=0)equalizerUsed=false;
        }
        const bool modernChange=type!=audibleType&&(type>=Processor::longHall||audibleType>=Processor::longHall);
        if(modernChange&&transitionFade!=1)transitionFade=1;
        if(!modernChange&&transitionFade==1)transitionFade=2;
        if(!modernChange){audibleType=type;audibleAmount=amount;}
        auto* dryL=transitionScratch.getWritePointer(0);auto* dryR=transitionScratch.getWritePointer(1);
        for(int n=0;n<count;++n){if(state.latencyReserved&&fetLatency){dryL[n]=transitionDry[0][transitionPosition];dryR[n]=transitionDry[1][transitionPosition];transitionDry[0][transitionPosition]=left[n];transitionDry[1][transitionPosition]=right[n];if(++transitionPosition==fetLatency)transitionPosition=0;}else{dryL[n]=left[n];dryR[n]=right[n];}}
        auto activeParameters=parameters;activeParameters.mix=audibleAmount;
        EffectSignal slice;
        slice.active=audibleType==type&&type!=Processor::off&&!state.bypass()&&audibleAmount>0.f
            &&(type!=Processor::longHall||hallPrepared.load(std::memory_order_acquire))
            &&(type!=Processor::fetCompressor||fetPrepared)
            &&(type!=Processor::boundedShimmer||shimmerPrepared)
            &&(masterEqualizerMode(type)==0||equalizerPrepared);
        if(slice.active) {
            slice.model=audibleType;
            for(int n=0;n<count;++n)slice.observeInput(left[n],right[n]);
        }
        processCore(left,right,count,audibleType,audibleAmount,activeParameters,state,slice);
        bool commit=false;
        for(int n=0;n<count;++n){const float mix=transitionGain;if(mix!=1.f){left[n]=dryL[n]+mix*(left[n]-dryL[n]);right[n]=dryR[n]+mix*(right[n]-dryR[n]);}
            if(slice.active)slice.observeOutput(left[n],right[n]);
            if(transitionFade==1){transitionGain=std::max(0.f,transitionGain-transitionStep);if(transitionGain==0.f)commit=true;}
            else if(transitionFade==2){transitionGain=std::min(1.f,transitionGain+transitionStep);if(transitionGain==1.f)transitionFade=0;}}
        if(commit){audibleType=type;audibleAmount=amount;transitionFade=2;}
        signal.merge(slice);
    }
    void processCore(float* left,float* right,int count,int type,float amount,const mitfx::BoundedShimmerParameters& parameters,const MasterEffectsState& state,EffectSignal& slice) {
        if(type>=Processor::longHall&&!legacyRetiredForModern){
            resetLegacy();canvas.reset();shimmer.reset();shimmerSelected=false;shimmerPresence.setCurrentAndTargetValue(0);previous=-1;legacyRetiredForModern=true;
        }else if(type<Processor::longHall)legacyRetiredForModern=false;
        if(type==Processor::fetCompressor) {fetUsed=true;fet.setParameters(rackFet(state,amount));fet.process(left,right,size_t(count));
            if(slice.active) {
                const auto events=fet.lastOverload();
                slice.addOverload(EffectOverload::fetCircuit,events.circuitClamps);
                slice.addOverload(EffectOverload::fetOutput,events.outputClamps);
            }
            for(int n=0;n<count;++n){reservedDry[0][reservedPosition]=reservedDry[1][reservedPosition]=0;if(++reservedPosition==fetLatency)reservedPosition=0;}}
        else {
            if(type==Processor::longHall&&hallPrepared.load(std::memory_order_acquire)) {hallUsed=true;hall.setParameters(rackHall(state,amount));hall.process(left,right,size_t(count));}
            else if(masterEqualizerMode(type)!=0&&equalizerPrepared) {
                equalizer.setParameters(rackMasterEqualizer(state,type));
                if(!equalizerUsed){
                    equalizer.reset();
                    equalizerMix.setCurrentAndTargetValue(amount);
                    equalizerUsed=true;
                }
                equalizerMix.setTargetValue(amount);
                for(int n=0;n<count;++n){
                    const auto wet=equalizer.processSample(left[n],right[n]);
                    const auto mix=equalizerMix.getNextValue();
                    if(mix==1.f){left[n]=wet[0];right[n]=wet[1];}
                    else if(mix>0.f){left[n]+=(wet[0]-left[n])*mix;right[n]+=(wet[1]-right[n])*mix;}
                }
            }
            else {
                auto* dryL=bypassScratch.getWritePointer(0);auto* dryR=bypassScratch.getWritePointer(1);
                const bool fading=state.bypass()||bypassPresence.isSmoothing()||bypassPresence.getCurrentValue()!=1.f;
                if(fading){std::copy_n(left,count,dryL);std::copy_n(right,count,dryR);}
                bypassPresence.setTargetValue(state.bypass()?0.f:1.f);
                const bool monitorShimmer=slice.active&&type==Processor::boundedShimmer;
                const auto previousInput=monitorShimmer?shimmer.inputGuardCount():0u;
                const auto previousFeedback=monitorShimmer?shimmer.feedbackGuardCount():0u;
                processOriginal(left,right,count,type,amount,parameters);
                if(monitorShimmer) {
                    slice.addOverload(EffectOverload::inputGuard,uint32_t(shimmer.inputGuardCount()-previousInput));
                    slice.addOverload(EffectOverload::feedbackGuard,uint32_t(shimmer.feedbackGuardCount()-previousFeedback));
                }
                if(fading)for(int n=0;n<count;++n){const float g=bypassPresence.getNextValue();left[n]=dryL[n]+g*(left[n]-dryL[n]);right[n]=dryR[n]+g*(right[n]-dryR[n]);}
            }
            if(state.latencyReserved&&fetLatency)for(int n=0;n<count;++n){const float a=reservedDry[0][reservedPosition],b=reservedDry[1][reservedPosition];reservedDry[0][reservedPosition]=left[n];reservedDry[1][reservedPosition]=right[n];left[n]=a;right[n]=b;if(++reservedPosition==fetLatency)reservedPosition=0;}
        }
        if(type!=Processor::longHall&&hallUsed){hall.resetRealtime();hallUsed=false;}
        if(type!=Processor::fetCompressor&&fetUsed){fet.reset();fetUsed=false;}
        if(masterEqualizerMode(type)==0)equalizerUsed=false;
    }
    void processOriginal(float* left,float* right,int count,int type,float amount,const mitfx::BoundedShimmerParameters& parameters) {
        shimmerSelected=type==Processor::boundedShimmer;
        shimmerPresence.setTargetValue(shimmerSelected&&shimmerPrepared?1.f:0.f);
        if(!shimmerSelected&&shimmerPresence.getCurrentValue()==0&&!shimmerPresence.isSmoothing()){
            processLegacy(left,right,count,type,amount);return;
        }
        auto* l=shimmerScratch.getWritePointer(0);auto* r=shimmerScratch.getWritePointer(1);
        std::copy_n(left,count,l);std::copy_n(right,count,r);
        if(shimmerPrepared){shimmer.setParameters(parameters);shimmer.process(l,r,size_t(count));}
        // Both paths receive the original dry input. Never cascade outgoing
        // legacy reverb through the incoming Shimmer while the slot fades.
        processLegacy(left,right,count,shimmerSelected?Processor::off:type,amount);
        for(int n=0;n<count;++n){const float a=shimmerPresence.getNextValue();left[n]+=a*(l[n]-left[n]);right[n]+=a*(r[n]-right[n]);}
        if(!shimmerSelected&&!shimmerPresence.isSmoothing()&&shimmerPresence.getCurrentValue()==0)shimmer.reset();
    }
    void processLegacy(float* left, float* right, int count, int type, float amount) {
        if (type != previous) { resetLegacy(); previous = type; }
        canvas.process(left,right,count,type,amount);
        if(type>=canvasFirstType)return;
        if (type == Processor::chorus) {
            chorus.setPosition(pendingChorusPosition);
            pendingChorusPosition=std::numeric_limits<double>::quiet_NaN();
            chorus.setMix(amount*.5f,amount*.5f);
            for (int i=0; i<count; ++i) {
                const auto out = chorus.process(left[i],right[i]);
                left[i] = out[0]; right[i] = out[1];
            }
            return;
        }
        if (type == Processor::off || amount == 0) return;
        float* channels[] {left,right};
        juce::dsp::AudioBlock<float> block(channels, 2, (size_t)count);
        juce::dsp::ProcessContextReplacing<float> context(block);
        switch (type) {
            case Processor::reverb: {
                juce::Reverb::Parameters p;
                p.roomSize = 0.25f + amount * 0.65f; p.damping = 0.5f;
                p.wetLevel = amount * 0.4f; p.dryLevel = 1.0f - amount * 0.2f; p.width = 1;
                space.setParameters(p); space.processStereo(left,right,count); break;
            }
            case Processor::phaser: phaser.setDepth(amount * 0.8f); phaser.setMix(amount * 0.65f); phaser.process(context); break;
            case Processor::compressor: {
                const float threshold=-6.f-amount*30.f,ratio=1.f+amount*7.f;
                compressor.setThreshold(threshold);compressor.setRatio(ratio);compressor.process(context);
                // Restore the expected loss at the -18 dB reference level.
                makeup.setTargetValue(juce::Decibels::decibelsToGain(std::max(0.f,-18.f-threshold)*(1.f-1.f/ratio)));
                for(int i=0;i<count;++i){const auto gain=makeup.getNextValue();left[i]*=gain;right[i]*=gain;}
                break;
            }
            default: break;
        }
    }
};
struct EffectsRouting {
    bool bypassedFallback=false;
    bool modelAutomationPrepared=false;
    std::array<LayerEffectsState,Processor::layerCount> layers;
    std::array<int,4> masterTypes{};
    std::array<bool,4> masterReserved{};
    std::array<int,4> masterOrder{0,1,2,3};
    std::array<unsigned,Processor::layerCount> alignment{};
    std::array<std::array<bool,layerRackFamilyCount>,Processor::layerCount> layerUnavailable{};
    unsigned totalLatency=0;
};
}

struct Processor::Runtime {
    uint32_t effectSignalId=0;
    uint64_t programAudioEpoch=0, preparationEpoch=0;
    int programFadeFrames=0;
    bool modelAutomationPrepared=false;
    uint32_t hostStateEpoch=0;
    bool mediaRecovery=false;
    struct Alignment {
        std::vector<float> left,right;
        unsigned frames=0,position=0,valid=0,from=0,to=0;
        float blend=1,step=1;
        void prepare(unsigned capacity,double rate) {
            left.assign(size_t(capacity)+1,0);right.assign(size_t(capacity)+1,0);
            step=1.f/float(std::max(1.,std::round(rate*.02)));frames=position=valid=from=to=0;blend=1;
        }
        bool accepts(unsigned delay) const noexcept {return delay<left.size();}
        bool setDelay(unsigned delay,bool initial=false) noexcept {
            if(!accepts(delay))return false;
            frames=delay;
            if(initial){from=to=delay;blend=1;}
            else if(blend==1&&to!=delay){from=to;to=delay;blend=0;}
            // During a transition, coalesce a newer target until the current
            // crossfade completes. Retargeting never drops an audible tap.
            return true;
        }
        void reset() noexcept {position=valid=0;from=to=frames;blend=1;}
        void process(float* l,float* r,int count) noexcept {
            const auto capacity=unsigned(left.size());
            for(int n=0;n<count;++n){
                const float inL=l[n],inR=r[n];
                const auto read=[&](const auto& history,unsigned delay,float input){
                    return delay==0?input:valid<delay?0.f:history[(position+capacity-delay)%capacity];
                };
                const float oldL=read(left,from,inL),oldR=read(right,from,inR);
                const float newL=read(left,to,inL),newR=read(right,to,inR);
                l[n]=blend==1?newL:oldL+blend*(newL-oldL);r[n]=blend==1?newR:oldR+blend*(newR-oldR);
                left[position]=inL;right[position]=inR;
                if(valid<capacity-1)++valid;if(++position==capacity)position=0;
                if(blend<1){blend=std::min(1.f,blend+step);}
                else if(to!=frames){from=to;to=frames;blend=0;}
            }
        }
    };
    std::array<std::unique_ptr<LayerEngine>,layerCount> engines;
    std::array<uint64_t,layerCount> layerIdentities {};
    std::array<Alignment,layerCount> alignment;
    std::array<BackendEffects,layerCount> effects;
    std::array<MasterSlot,effectCount> master;
    std::vector<std::unique_ptr<EffectsRouting>> routes; // Control-thread ownership/reclamation only.
    std::atomic<EffectsRouting*> routePublished{nullptr},routeActive{nullptr},routeHazard{nullptr};
    juce::SmoothedValue<float> routePresence;
    juce::AudioBuffer<float> masterDryScratch;
    std::array<std::array<float,4*mitfx::FetCompressor::maximumLatencySamples>,2> masterDryDelay{};
    unsigned masterDryFrames=0,masterDryPosition=0,masterDryValid=0;
    std::array<std::array<float,layerRackFamilyCount>,layerCount> audibleLayerAmounts{};
    std::array<float,4> audibleMasterAmounts{};
    std::array<unsigned,layerCount> backendLatencies{};
    OutputProtection protection;
    OutputMeter meter;
    std::array<float,layerCount> trims {};
    std::array<std::array<std::atomic<float>,patchControlCount>,layerCount> shapes{};
    juce::AudioBuffer<float> scratch;
    std::array<gehenna::adel::RenderEvent,2048> events {};
    std::array<gehenna::adel::RenderEvent,2048> inputEvents {};
    std::array<std::array<WarbleParameterWrite,2048>,layerCount> warbleWrites{};
    std::array<std::array<std::optional<std::uint64_t>,2>,layerCount> warbleBefore{};
    std::array<std::size_t,layerCount> warbleWriteCounts{};
    bool warbleWriteOverflow=false;
    std::array<juce::SmoothedValue<float>,layerCount> leftGain, rightGain;
    std::array<juce::SmoothedValue<float>,layerCount> polaritySign;
    std::array<bool,layerCount> wasAudible {};
    std::array<bool,layerCount> controllersReady {};
    std::array<std::atomic<bool>,layerCount> hostTransposeUsed {};
    std::array<std::array<int16_t,128>,layerCount> noteTargets{};
    juce::SmoothedValue<float> outputGain;
    juce::SmoothedValue<float> layerCompensation;
    int capacity = 512;
    int hostMaximumBlock = 0;
    mitfx::NativeClockConfig blueClockConfig {};
    void reset() {
        for (int i=0; i<layerCount; ++i) { if (engines[i]) engines[i]->reset(); effects[i].reset(); alignment[i].reset(); }
        for (auto& fx : master) fx.reset();
        masterDryPosition=masterDryValid=0;
        protection.reset();
        meter.reset();
        controllersReady.fill(false);
        for(auto& notes:noteTargets)notes.fill(-1);
        for(auto& polarity:polaritySign)polarity.setCurrentAndTargetValue(polarity.getTargetValue());
    }
};
#include "HostParameterBridge.inl"

namespace {
juce::File librarySelectionFile()
{
    return defaultDebugReportFolder().getSiblingFile("generated-media-root.txt");
}

// Share Setup's profile lock, including its byte range on Windows.
class LibrarySelectionLock {
public:
    explicit LibrarySelectionLock(const juce::File& file)
    {
#if JUCE_WINDOWS
        handle = CreateFileW(file.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        OVERLAPPED firstByte {};
        acquired = handle != INVALID_HANDLE_VALUE
            && LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &firstByte);
#else
        handle = ::open(file.getFullPathName().toRawUTF8(), O_RDWR | O_CREAT, 0666);
        acquired = handle >= 0 && ::flock(handle, LOCK_EX | LOCK_NB) == 0;
#endif
    }

    ~LibrarySelectionLock()
    {
#if JUCE_WINDOWS
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
#else
        if (handle >= 0) ::close(handle);
#endif
    }

    LibrarySelectionLock(const LibrarySelectionLock&) = delete;
    LibrarySelectionLock& operator=(const LibrarySelectionLock&) = delete;
    bool acquired = false;

private:
#if JUCE_WINDOWS
    HANDLE handle = INVALID_HANDLE_VALUE;
#else
    int handle = -1;
#endif
};

std::optional<std::filesystem::path> installedGeneratedRoot()
{
    const auto registration = librarySelectionFile();
    if (!registration.exists() && !registration.isSymbolicLink())
        return std::nullopt;
    const auto root = registration.loadFileAsString().trim();
    if (!juce::File::isAbsolutePath(root))
        return std::filesystem::path{};
    return std::filesystem::u8path(root.toStdString());
}
}

Processor::Processor() : Processor(installedGeneratedRoot()) {}

struct Processor::PresetState {
    struct Request {
        presets::MidiAction action {};
        int delta = 0;
        uint64_t epoch = 0;
    };
    presets::Navigator navigator;
    juce::String savedProgramDigest, savedFileDigest;
    std::array<std::atomic<int>,presetActionCount> mappings {};
    std::array<int,presetActionCount> observedCCs {}; // Audio thread only.
    std::array<uint16_t,presetActionCount> pressed {}; // Audio thread only.
    std::atomic<uint32_t> restoredMappingRevision {0};
    uint32_t observedMappingRevision = 0;
    std::array<Request,64> requests {};
    juce::AbstractFifo queue {int(requests.size())};
    std::atomic<uint64_t> epoch {0};
};
struct Processor::SelectedLayerMidiState {
    static constexpr size_t count = size_t(midi::LayerControl::count);
    struct Control {
        int binding = -1;
        midi::Pickup pickup;
    };
    std::array<std::atomic<int>,count> bindings {};
    std::array<Control,count> audioControls {};
    // Low three bits identify the slot. The sequence re-arms pickup even
    // when the player leaves a layer and returns before the next CC.
    std::atomic<uint64_t> selection {0};
    uint64_t observedSelection = 0;
    uint64_t observedIdentity = 0;
    std::atomic<uint64_t> controllerSettings {defaultControllerSettings};
    uint64_t observedControllerSettings = defaultControllerSettings;
    std::atomic<int> feedback {-1};
};

Processor::Processor(std::optional<std::filesystem::path> generatedRoot)
    : juce::AudioProcessor(BusesProperties().withOutput("Output",juce::AudioChannelSet::stereo(),true)),
      library_(std::move(generatedRoot)),
      presets_(std::make_unique<PresetState>()),
      selectedLayerMidi_(std::make_unique<SelectedLayerMidiState>()) {
    for(int i=0;i<layerCount;++i)storeLayer(i,LayerView{});
    for(auto& identity:layerIdentities_)identity.store(nextLayerIdentity_++);
    for (int i=0; i<effectCount; ++i) {
        masterTypes_[i].store(off);masterAmounts_[i].store(0.35f);
        const auto values=shimmerDefaults();for(int c=0;c<shimmerControlCount;++c)masterShimmer_[i][c].store(values[size_t(c)]);
        for(int c=0;c<masterRackControlCount;++c)masterRack_[i][c].store(masterRackDescriptors[c].defaultValue);
    }
    for (auto& mapping : midiMappings_) mapping.store(-1, std::memory_order_relaxed);
    for (auto& mapping : presets_->mappings) mapping.store(-1, std::memory_order_relaxed);
    for (auto& binding : selectedLayerMidi_->bindings) binding.store(-1, std::memory_order_relaxed);
    presets_->observedCCs.fill(-1);
    keyboard.addListener(this);
    const auto& catalog = library_.patches();
    // Factory sound is constructor-only. A restored program (including a saved
    // blank program) replaces all layers and effects; prepare, media reload and
    // New never reapply this choice. Select exact existing piano identities.
    static constexpr const char* pianos[] {
        "roland.sc55.native-map.msb000.pc001",
        "roland.scva.sc8820-map.msb000.pc001",
        "microsoft.gm98.msb000.pc001",
        "roland.vsc32.sc88pro.msb000.pc001",
        "roland.sc88.sc88-map.msb000.pc001",
        "roland.mt32.old-v107.pc001"
    };
    for (const auto* id:pianos) {
        const auto found=std::find_if(catalog.begin(),catalog.end(),[id](const Patch& patch) {
            return patch.available && patch.id==id;
        });
        if(found==catalog.end())continue;
        storeLayer(0, withStarterRack({}, int(found-catalog.begin())));
        masterTypes_[0].store(canvasDelay);
        masterAmounts_[0].store(.18f);
        break;
    }
    rebuildLocked();
    checkpointProgram();
    notifyPublishedLatency();
    hostParameters_=host::registerParameters(*this,this,
        [](void* owner,host::Target target) noexcept {return static_cast<Processor*>(owner)->readHostParameter(target);},
        [](void* owner,host::Target target,float value) noexcept {static_cast<Processor*>(owner)->enqueueHostParameter(target,value);});
    startTimerHz(30);
}
Processor::~Processor()
{
    stopTimer();
    if (libraryWorker_.valid()) libraryWorker_.wait();
    keyboard.removeListener(this);
    published_.store(nullptr);
}
void Processor::prepareToPlay(double rate, int maximum) {
    std::unique_lock lock(controlMutex_);
    rate_ = std::isfinite(rate) && rate >= 8000 ? rate : 44100;
    effectsRate_.store(rate_);
    hostMaximumBlock_=maximum;
    blueClockConfig_=blueClockForHost(rate_,maximum);
    maxBlock_ = std::clamp(maximum, 32, 32768);
    debugRate_.store(rate_); debugMaximumBlock_.store(maxBlock_);
    debugEpoch_.fetch_add(1); debugPrepared_.store(true);
    rebuildLocked();
    // The fresh runtime already has empty voice and effects histories.
    // Keep the queued performance cleanup and any explicit Panic request.
    panic_.fetch_and(~unsigned(resetAudioOnRelease), std::memory_order_acq_rel);
    outputVuDb_.store(OutputMeter::silenceDbFS,std::memory_order_relaxed);
    outputPeak_.store(0,std::memory_order_relaxed);
    lock.unlock();
    notifyPublishedLatency();
}
void Processor::releaseResources() {
    debugPrepared_.store(false);
    modelAutomationTransportPlaying_.store(false,std::memory_order_release);
    presets_->epoch.fetch_add(1, std::memory_order_release);
    requestPanic(resetAudioOnRelease);
    outputVuDb_.store(OutputMeter::silenceDbFS,std::memory_order_relaxed);
    outputPeak_.store(0,std::memory_order_relaxed);
    limitingDb_.store(0,std::memory_order_relaxed);
    limitingPeakDb_.store(0,std::memory_order_relaxed);
    outputPeakHold_.store(0,std::memory_order_relaxed);
    resetConsoleLevels();
}
bool Processor::isBusesLayoutSupported(const BusesLayout& layout) const {
    return layout.getMainInputChannelSet().isDisabled() && layout.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}
double Processor::getTailLengthSeconds() const {
    double tail=531.0;
    // Keep a stable upper bound before any armed parameter selects a model.
    if(modelAutomationPreparationReady())return tail+effectCount*1200.0+704.0;
    // Keep the existing native-voice allowance. New serial networks need
    // additional settling even with their return muted (the state continues).
    for(const auto& type:masterTypes_) {
        const int value=type.load(std::memory_order_relaxed);
        if(!masterEffectAvailable(value))continue;
        // PSX Echo was window-limited in MooD-X; reserve a conservative
        // decay allowance instead of treating its measured window as RT60.
        if(value==psxEcho)tail+=1200.0;
        else if(value==boundedShimmer)tail+=240.0;
        else if(value==longHall)tail+=60.0;
        else if(value>=canvasFirstType&&value<=dmsynthWin98Default)tail+=30.0;
    }
    double layerTail=0;
    for(int i=0;i<layerCount;++i) {
        const auto rack=layerEffectsState(i);
        if(rack.model(3)==1&&!rack.deferred(3))layerTail=std::max(layerTail,704.0);
    }
    tail+=layerTail;
    return tail;
}
std::uint64_t Processor::LayerControl::setWarbleParameter(int control,float value,bool advanceRevision) noexcept {
    auto& parameter=control==warbleSpeedControl?warbleSpeed:warbleTolerance;
    auto previous=parameter.load(std::memory_order_relaxed);
    std::uint64_t next;
    do {
        const auto count=std::uint32_t(previous>>32)+std::uint32_t(advanceRevision);
        next=(std::uint64_t(count)<<32)|std::bit_cast<std::uint32_t>(value);
    } while(!parameter.compare_exchange_weak(previous,next,std::memory_order_relaxed));
    return previous;
}
LayerEffectsState Processor::layerEffectsState(int i) const noexcept {
    LayerEffectsState s;if(!validLayer(i))return s;
    s.starterDeferred=layers_[i].starterDeferred.load(std::memory_order_acquire);
    for(int c=0;c<warbleSpeedControl;++c)s.values[c]=layers_[i].rack[c].load(std::memory_order_relaxed);
    for(int c=octaverModelControl;c<layerRackControlCount;++c)s.values[c]=layers_[i].rack[c].load(std::memory_order_relaxed);
    const auto speed=layers_[i].warbleSpeed.load(std::memory_order_relaxed);
    s.values[warbleSpeedControl]=std::bit_cast<float>(std::uint32_t(speed));
    s.warbleSpeedWrites=std::uint32_t(speed>>32);
    const auto tolerance=layers_[i].warbleTolerance.load(std::memory_order_relaxed);
    s.values[warbleToleranceControl]=std::bit_cast<float>(std::uint32_t(tolerance));
    s.warbleToleranceWrites=std::uint32_t(tolerance>>32);
    s.legacyPitchTopology=layers_[i].legacyPitchControls.load(std::memory_order_relaxed);
    s.order=unpackLayerRackOrder(layers_[i].rackOrder.load());s.latencyReserved=layers_[i].latencyReserved.load();
    s.tapeWarbleLatencyReserved=layers_[i].tapeWarbleLatencyReserved.load();s.blueLatencyReserved=layers_[i].blueLatencyReserved.load();return s;
}
MasterEffectsState Processor::masterEffectsState(int i) const noexcept {
    MasterEffectsState s;if(!validEffect(i))return s;
    for(int c=0;c<masterRackControlCount;++c)s.values[c]=masterRack_[i][c].load(std::memory_order_relaxed);
    s.latencyReserved=masterLatencyReserved_[i].load();return s;
}
std::array<int,4> Processor::masterEffectsOrder() const noexcept {return unpackRackOrder(masterOrder_.load());}
bool Processor::layerEffectModelAvailable(int family,int model) const noexcept {
    if(family<0||family>=layerRackFamilyCount||model<0||model>int(layerRackDescriptors[layerRackOffsets[family]].maximum))return false;
    if(family==5&&model!=0)return BackendEffects::octaverSupportedAtRate(effectsRate_.load());
    if(family==4&&model==2)return BackendEffects::purpleSupportedAtRate(effectsRate_.load());
    if(family==4&&model==1)return mitfx::TapeWarble2::nativeRateSupported(effectsRate_.load());
    const double maximum=family==0||(family==1&&model==1)?384000.:192000.;
    return model==0||(effectsRate_.load()>=8000&&effectsRate_.load()<=maximum);
}
bool Processor::masterEffectModelAvailable(int type) const noexcept {
    if(!masterEffectAvailable(type))return false;
    if(type==fetCompressor)return mitfx::FetCompressor::nativeRateSupported(effectsRate_.load());
    const double maximum=masterEqualizerMode(type)!=0?384000.:192000.;
    return type>=off&&type<=masterEffectMaximum&&(type<boundedShimmer||(effectsRate_.load()>=8000&&effectsRate_.load()<=maximum));
}
void Processor::setLayerRackControl(int layer,int control,float value,Runtime* runtime,int frame) noexcept {
    if(!validLayer(layer)||control<0||control>=layerRackControlCount||!validRackValue(layerRackDescriptors[control],value))return;
    const int family=layerRackFamily(control),offset=layerRackOffsets[family];
    auto s=layerEffectsState(layer);
    const bool deferred=s.deferred(family);
    if(control==offset){
        if(!layerEffectModelAvailable(family,int(value)))return;
        if(int(value)!=0){
            const unsigned flag=layerRackModelFlag(family,int(value));
            if(!(layers_[layer].rackInitialized.fetch_or(flag)&flag)){
                const float amount=family==2?.75f:family==3?.35f:1.f;
                if(family==4){if(!deferred)layers_[layer].tapeWarbleAmount.store(amount);
                    if(int(value)<=2){layers_[layer].setWarbleParameter(warbleSpeedControl,int(value)==2?100.f:90.f,false);
                    layers_[layer].setWarbleParameter(warbleToleranceControl,int(value)==2?50.f:90.f,false);}}
                else if(family==5){if(!deferred)layers_[layer].octaverAmount.store(amount);}
                else if(family!=0&&!deferred)layers_[layer].effects[family].store(amount); // EQ keeps the existing independent Tone Amount.
                if(family==0)layers_[layer].rackInitialized.fetch_or(6);
            }
        }
        if(family==1&&int(value)==2)layers_[layer].latencyReserved.store(true);
        if(!deferred&&family==4&&int(value)>0&&int(value)<=2)layers_[layer].tapeWarbleLatencyReserved.store(true);
        if(!deferred&&family==4&&int(value)==1)layers_[layer].blueLatencyReserved.store(true);
        layers_[layer].rack[control].store(value);
        if(deferred&&value==0.f){
            if(family==4&&midiCCForTarget(midiTargetLayerWarble(layer,1))>=0){
                layers_[layer].tapeWarbleLatencyReserved.store(true);
                layers_[layer].blueLatencyReserved.store(true);
            }
            layers_[layer].starterDeferred.fetch_and(~(1u<<family),std::memory_order_release);
        }
        effectsDirty_.store(true,std::memory_order_release);
    }else if(control==46||control==54){
        if(!layerRackControlEditable(s,family,control))return;
        if(control==46){applyChorusCharacter(s,int(value));layers_[layer].effects[2].store(.75f);}
        else {
            const float amount=applyEchoCharacter(s,int(value));
            if(!deferred)layers_[layer].effects[3].store(amount);
        }
        const int begin=control==46?46:54,end=control==46?52:66;
        for(int c=begin;c<end;++c)layers_[layer].rack[c].store(s.values[c]);
    }else {
        if(!layerRackControlEditable(s,family,control))return;
        if(control==warbleSpeedControl||control==warbleToleranceControl) {
            const bool advanceRevision=control==warbleToleranceControl||value==100;
            const auto previous=layers_[layer].setWarbleParameter(control,value,advanceRevision);
            if(runtime) {
                auto& count=runtime->warbleWriteCounts[layer];
                auto& writes=runtime->warbleWrites[layer];
                auto& before=runtime->warbleBefore[layer][control-warbleSpeedControl];
                if(!before)before=previous;
                if(count<writes.size())
                    writes[count++]={std::uint32_t(frame),value,std::uint32_t(previous>>32)+std::uint32_t(advanceRevision),control};
                else runtime->warbleWriteOverflow=true;
            }
        } else {
            layers_[layer].rack[control].store(value);
            if (deferred && control==offset+1 && value==0.f) {
                const auto& l=layers_[layer];
                requestDeferredActivation(layer,family,family==5?l.octaverAmount.load():
                    family==4?l.tapeWarbleAmount.load():l.effects[3].load());
            }
        }
    }
    ++revision;
}
void Processor::requestDeferredActivation(int layer,int family,float amount) noexcept {
    if(amount<=0.f||family<3)return;
    const auto& l=layers_[layer];
    const int offset=layerRackOffsets[family];
    if ((l.starterDeferred.load(std::memory_order_acquire)&(1u<<family))
        &&l.rack[offset+1].load()==0.f&&layerEffectModelAvailable(family,int(l.rack[offset].load())))
        effectsDirty_.store(true,std::memory_order_release);
}

void Processor::writeLayerEffectAmount(int layer,int family,float amount,bool allowAutoActivation) noexcept {
    auto& l=layers_[layer];
    if (allowAutoActivation && family >= 4 && amount > 0.f && l.canSelectPitchDefault(family)) {
        // Publish the park flag before the model so this write is safe from MIDI.
        // Preparation and the first audible transition stay on the existing route.
        l.starterDeferred.fetch_or(1u << family, std::memory_order_release);
        if (family == 4) {
            l.setWarbleParameter(warbleSpeedControl, starterBlueControl, false);
            l.setWarbleParameter(warbleToleranceControl, starterBlueControl, false);
        }
        l.rackInitialized.fetch_or(layerRackModelFlag(family, 1));
        l.rack[layerRackOffsets[size_t(family)]].store(1.f);
    }
    if(family==5)l.octaverAmount.store(amount);
    else if(family==4)l.tapeWarbleAmount.store(amount);
    else l.effects[family].store(amount);
    requestDeferredActivation(layer,family,amount);
}
void Processor::setMasterRackControl(int slot,int control,float value) noexcept {
    if(!validEffect(slot)||control<0||control>=masterRackControlCount
        ||!validRackValue(masterRackDescriptors[control],value)
        ||!masterRackControlVisible(masterEffect(slot),control))return;
    masterRack_[slot][control].store(value);++revision;
}
bool Processor::setLayerRackControlForProgram(uint64_t generation,uint64_t token,int control,float value) {
    std::lock_guard lock(controlMutex_);const int layer=findLayerIdentity(token);
    if(generation!=programGeneration()||layer<0||layers_[layer].patch.load()<0||control<0||control>=layerRackControlCount
        ||!validRackValue(layerRackDescriptors[control],value))return false;
    const auto s=layerEffectsState(layer);const int family=layerRackFamily(control);
    if(!layerRackControlEditable(s,family,control)||(control==layerRackOffsets[family]&&!layerEffectModelAvailable(family,int(value))))return false;
    setLayerRackControl(layer,control,value);return true;
}
bool Processor::setMasterRackControlForProgram(uint64_t generation,int slot,int control,float value) {
    std::lock_guard lock(controlMutex_);
    if(generation!=programGeneration()||!validEffect(slot)||control<0||control>=masterRackControlCount
        ||!validRackValue(masterRackDescriptors[control],value)
        ||!masterRackControlVisible(masterEffect(slot),control))return false;
    setMasterRackControl(slot,control,value);return true;
}
namespace {
std::array<int,4> moveRackCard(std::array<int,4> order,int card,int target) {
    const auto from=std::find(order.begin(),order.end(),card),to=std::find(order.begin(),order.end(),target);
    if(from<to)std::rotate(from,from+1,to+1);else if(from>to)std::rotate(to,from,from+1);return order;
}
std::array<int,layerRackFamilyCount> moveLayerRackCard(std::array<int,layerRackFamilyCount> order,int card,int target) {
    const auto from=std::find(order.begin(),order.end(),card),to=std::find(order.begin(),order.end(),target);
    if(from<to)std::rotate(from,from+1,to+1);else if(from>to)std::rotate(to,from,from+1);return order;
}
}
bool Processor::moveLayerEffectForProgram(uint64_t generation,uint64_t token,int card,int target) {
    std::lock_guard lock(controlMutex_);const int layer=findLayerIdentity(token);
    if(generation!=programGeneration()||layer<0||layers_[layer].patch.load()<0||!juce::isPositiveAndBelow(card,layerRackFamilyCount)||!juce::isPositiveAndBelow(target,layerRackFamilyCount))return false;
    layers_[layer].rackOrder.store(packLayerRackOrder(moveLayerRackCard(layerEffectsState(layer).order,card,target)));
    effectsDirty_.store(true,std::memory_order_release);++revision;return true;
}
bool Processor::moveMasterEffectForProgram(uint64_t generation,int card,int target) {
    std::lock_guard lock(controlMutex_);
    if(generation!=programGeneration()||!validEffect(card)||!validEffect(target))return false;
    masterOrder_.store(packRackOrder(moveRackCard(masterEffectsOrder(),card,target)));effectsDirty_.store(true,std::memory_order_release);++revision;return true;
}
void Processor::preparePendingEffects() {
    std::unique_lock lock(controlMutex_);
    if (current_ && current_->mediaRecovery) {
        effectsDirty_.store(false);
        effectsApplying_.store(false);
        return;
    }
    if(current_)for(const auto& effect:current_->effects)if(effect.rackPreparationPending())effectsDirty_.store(true,std::memory_order_release);
    if(effectsDirty_.exchange(false,std::memory_order_acq_rel)&&current_)try{prepareEffectsLocked(*current_);}catch(...){effectsDirty_.store(true);}
    lock.unlock();
    notifyPublishedLatency();
}
void Processor::notifyPublishedLatency() {
    // Hosts may synchronously release/prepare or restore a different program
    // here. Never retain a Runtime pointer or hold a QnD lock across that call.
    if(latencyNotificationActive_.test_and_set(std::memory_order_acquire))return;
    try {
        for(int attempt=0;attempt<8;++attempt){
            const int wanted=publishedLatency_.load(std::memory_order_acquire);
            if(getLatencySamples()!=wanted)setLatencySamples(wanted);
            if(publishedLatency_.load(std::memory_order_acquire)!=wanted)continue;
            latencyNotificationActive_.clear(std::memory_order_release);
            // Close the final-publication race. A concurrent notifier either
            // owns the drain now, or this caller reacquires and reads anew.
            if(publishedLatency_.load(std::memory_order_acquire)==wanted
                ||latencyNotificationActive_.test_and_set(std::memory_order_acquire))return;
        }
        // A host which repeatedly changes graphs cannot recurse forever.
        // The regular control timer drains any remaining published target.
        latencyNotificationActive_.clear(std::memory_order_release);
    } catch(...) {
        latencyNotificationActive_.clear(std::memory_order_release);
        throw;
    }
}
void Processor::setModelAutomationPreparationEnabled(bool enabled) {
    std::unique_lock lock(controlMutex_);
    if(!canChangeModelAutomationPreparation()
        ||(enabled==modelAutomationPreparationEnabled()&&(!enabled||modelAutomationPreparationReady())))return;
    modelAutomationPreparationEnabled_.store(enabled,std::memory_order_release);
    rebuildLocked();
    lock.unlock();
    notifyPublishedLatency();
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));
}

bool Processor::prepareModelAutomationResources(Runtime& rt) {
    for(int index=0;index<layerCount;++index) {
        if(!rt.engines[index])continue;
        auto dry=layerEffectsState(index);
        dry.starterDeferred=0;
        for(const int offset:layerRackOffsets)dry.values[offset]=0.f;
        const auto loaded=layer(index);
        const std::array<float,layerRackFamilyCount> amounts{loaded.effects[0],loaded.effects[1],loaded.effects[2],
            loaded.effects[3],loaded.tapeWarbleAmount,loaded.octaverAmount};
        for(int family=0;family<layerRackFamilyCount;++family) {
            const int offset=layerRackOffsets[family];
            for(int model=1;model<=int(layerRackDescriptors[offset].maximum);++model) {
                if(!layerEffectModelAvailable(family,model))continue;
                auto candidate=dry;
                candidate.values[offset]=float(model);
                if(!rt.effects[index].prepareRack(candidate,nullptr,&amounts))return false;
                if(family==5&&!rt.effects[index].octaverRecipePrepared(model))return false;
            }
        }
    }
    for(int slot=0;slot<effectCount;++slot) {
        auto& effect=rt.master[slot];
        if(masterEffectModelAvailable(fetCompressor)&&!effect.fetPrepared)return false;
        if(masterEffectModelAvailable(boundedShimmer)&&!effect.shimmerPrepared)return false;
        if(masterEffectModelAvailable(longHall)&&!effect.prepareRack(longHall,masterEffectsState(slot),.45f,false))
            return false;
    }
    for(auto& effect:rt.effects)effect.keepPreparedModels(true);
    return true;
}

void Processor::prepareEffectsLocked(Runtime& rt,bool initial) {
    if(initial&&modelAutomationPreparationEnabled()&&!rt.mediaRecovery)
        rt.modelAutomationPrepared=prepareModelAutomationResources(rt);
    const bool armed=rt.modelAutomationPrepared;
    auto plan=std::make_unique<EffectsRouting>();unsigned maximum=0;
    plan->modelAutomationPrepared=armed;
    std::array<unsigned,layerCount> activations{};
    for(int i=0;i<layerCount;++i){
        auto s=layerEffectsState(i);
        std::array<float,layerRackFamilyCount> amounts;for(int e=0;e<4;++e)amounts[e]=layers_[i].effects[e].load();amounts[4]=layers_[i].tapeWarbleAmount.load();amounts[5]=layers_[i].octaverAmount.load();
        for(int f=0;f<layerRackFamilyCount;++f) {
            const bool available=layerEffectModelAvailable(f,s.model(f));
            if(s.deferred(f)) {
                if(armed||!available||s.model(f)==0||!rt.engines[i]||amounts[f]<=0.f||s.bypass(f)) {
                    amounts[f]=0.f;
                    continue;
                }
                activations[i]|=1u<<f;
                s.starterDeferred&=~(1u<<f);
                if(f==4){
                    s.tapeWarbleLatencyReserved=true;
                    s.blueLatencyReserved=s.blueLatencyReserved||s.model(f)==1
                        ||midiCCForTarget(midiTargetLayerWarble(i,1))>=0;
                }
            } else if(!available) {
                s.values[layerRackOffsets[f]]=0;
                s.values[layerRackOffsets[f]+1]=1;
                plan->layerUnavailable[i][f]=true;
            }
        }
        s.hideDeferredModels();
        if(armed&&rt.engines[i]) {
            s.latencyReserved|=layerEffectModelAvailable(1,2);
            s.blueLatencyReserved|=layerEffectModelAvailable(4,1);
            s.tapeWarbleLatencyReserved|=s.blueLatencyReserved||layerEffectModelAvailable(4,2);
        }
        if(!rt.effects[i].prepareRack(s,initial?&amounts:nullptr,&amounts)){effectsDirty_.store(true);return;}
        for(int f=0;f<layerRackFamilyCount;++f){const int target=f==5?midiTargetLayerOctaver(i,1):f==4?midiTargetLayerWarble(i,1):midiTargetLayerRack(i,layerRackOffsets[f]);
            if(s.deferred(f))continue;
            const int legacyMapping=midiMappings_[midiTargetLayerWarble(i,1)].load();
            const bool legacyOctaver=f==5&&legacyMapping>=0&&(legacyMapping>>8)==6;
            if(midiCCForTarget(target)>=0||effectsPrewarmTarget_==target||legacyOctaver)for(int m=1;m<=int(layerRackDescriptors[layerRackOffsets[f]].maximum);++m){
                if(!layerEffectModelAvailable(f,m))continue;auto candidate=s;candidate.values[layerRackOffsets[f]]=float(m);
                if(f==4&&m<=2&&!(layers_[i].rackInitialized.load()&(1u<<unsigned(12+m)))){candidate.values[warbleSpeedControl]=m==2?100.f:90.f;candidate.values[warbleToleranceControl]=m==2?50.f:90.f;}
                if(!rt.effects[i].prepareRack(candidate,nullptr,&amounts)){effectsDirty_.store(true);return;}}}
        plan->layers[i]=s;
        if(rt.engines[i])maximum=std::max(maximum,rt.backendLatencies[i]+BackendEffects::rackLatencyFrames(s,effectsRate_.load(),rt.blueClockConfig));
    }
    unsigned serial=0;
    for(int e=0;e<4;++e){
        int type=masterEffect(e);auto state=masterEffectsState(e);
        if(!masterEffectModelAvailable(type))type=off;
        if(!rt.master[e].prepareRack(type,state,masterAmount(e),initial)){effectsDirty_.store(true);return;}
        const int mapping=midiMappings_[size_t(midiTargetMasterType(e))].load();
        if((mapping>=0&&(mapping>>8)>boundedShimmer)||effectsPrewarmTarget_==midiTargetMasterType(e)){
            if(masterEffectModelAvailable(longHall)&&!rt.master[e].prepareRack(longHall,state,.45f,false)){effectsDirty_.store(true);return;}}
        plan->masterTypes[e]=type;
        plan->masterReserved[e]=state.latencyReserved||(armed&&masterEffectModelAvailable(fetCompressor));
        serial+=plan->masterReserved[e]?unsigned(mitfx::FetCompressor::latencySamples(effectsRate_.load())):0;
    }
    for(int i=0;i<layerCount;++i)if(rt.engines[i])plan->alignment[i]=maximum-rt.backendLatencies[i]-BackendEffects::rackLatencyFrames(plan->layers[i],effectsRate_.load(),rt.blueClockConfig);
    for(int i=0;i<layerCount;++i)if(!rt.alignment[i].accepts(plan->alignment[i])){effectsDirty_.store(true);return;}
    plan->masterOrder=masterEffectsOrder();plan->totalLatency=maximum+serial+unsigned(rt.protection.latency());
    auto* next=plan.get();rt.routes.push_back(std::move(plan));
    for(int i=0;i<layerCount;++i){
        if(!activations[i])continue;
        if(activations[i]&(1u<<4)){
            layers_[i].tapeWarbleLatencyReserved.store(next->layers[i].tapeWarbleLatencyReserved);
            layers_[i].blueLatencyReserved.store(next->layers[i].blueLatencyReserved);
        }
        layers_[i].starterDeferred.fetch_and(~activations[i],std::memory_order_release);
    }
    effectsApplying_.store(rt.routeActive.load()!=nullptr);
    rt.routePublished.store(next);
    if(!rt.routeActive.load()){
        for(int i=0;i<layerCount;++i)rt.alignment[i].setDelay(next->alignment[i],true);
        rt.routeActive.store(next);
    }
    const auto* active=rt.routeActive.load();const auto* inUse=rt.routeHazard.load();
    std::erase_if(rt.routes,[&](const auto& p){return p.get()!=next&&p.get()!=active&&p.get()!=inUse;});
    if(&rt==current_.get()) {
        publishedLatency_.store(int(next->totalLatency),std::memory_order_release);
        modelAutomationPreparationReady_.store(next->modelAutomationPrepared,std::memory_order_release);
    }
    ++revision;
}
void Processor::rebuildLocked() {
    const auto hostEpoch=hostStateEpoch_.fetch_add(1,std::memory_order_acq_rel)+1u;
    for(auto& command:hostPerformanceCommands_)command.store(0,std::memory_order_relaxed);
    for(int i=0;i<layerCount;++i)if(layers_[i].rack[31].load()==2.f||midiCCForTarget(midiTargetLayerRack(i,31))>=0)layers_[i].latencyReserved.store(true);
    for(int i=0;i<layerCount;++i){
        if(layers_[i].starterDeferred.load()&(1u<<4))continue;
        const bool mapped=midiCCForTarget(midiTargetLayerWarble(i,1))>=0;
        if((layers_[i].rack[layerRackOffsets[4]].load()>0.f&&layers_[i].rack[layerRackOffsets[4]].load()<=2.f)||mapped)layers_[i].tapeWarbleLatencyReserved.store(true);
        if(layers_[i].rack[layerRackOffsets[4]].load()==1.f||mapped)layers_[i].blueLatencyReserved.store(true);
    }
    for(int e=0;e<4;++e){const int mapping=midiMappings_[size_t(midiTargetMasterType(e))].load();if(masterEffect(e)==fetCompressor||(mapping>=0&&(mapping>>8)>=fetCompressor))masterLatencyReserved_[e].store(true);}
    limitingDb_.store(0,std::memory_order_relaxed);
    limitingPeakDb_.store(0,std::memory_order_relaxed);
    outputPeakHold_.store(0,std::memory_order_relaxed);
    resetConsoleLevels();
    auto next = std::make_unique<Runtime>();
    next->hostStateEpoch=hostEpoch;
    next->programAudioEpoch=programAudioEpoch_.load();
    next->preparationEpoch=debugEpoch_.load();
    next->programFadeFrames=ProgramOutputEnvelope::framesForRate(rate_);
    for(auto& notes:next->noteTargets)notes.fill(-1);
    next->mediaRecovery = generatedMediaRecovery();
    if (next->mediaRecovery) {
        outputVuDb_.store(OutputMeter::silenceDbFS,std::memory_order_relaxed);
        outputPeak_.store(0,std::memory_order_relaxed);
        for (int i=0; i<effectCount; ++i) {
            masterFetReduction_[i].store(0,std::memory_order_relaxed);
            masterAudibleTypes_[i].store(off,std::memory_order_relaxed);
            for (auto& channel : masterFetChannelReduction_[i])
                channel.store(0,std::memory_order_relaxed);
        }
    }
    next->capacity = maxBlock_;
    next->hostMaximumBlock=hostMaximumBlock_;next->blueClockConfig=blueClockConfig_;
    next->scratch.setSize(2,maxBlock_);
    next->masterDryScratch.setSize(2,maxBlock_);
    next->protection.prepare(rate_,maxBlock_,outputLimiterEnabled(),outputLimiterThresholdDb());
    next->meter.prepare(rate_);
    next->layerCompensation.reset(rate_,0.025);
    next->layerCompensation.setCurrentAndTargetValue(1);
    next->outputGain.reset(rate_,0.01);
    next->routePresence.reset(rate_,.02);next->routePresence.setCurrentAndTargetValue(1.f);
    next->outputGain.setCurrentAndTargetValue(masterOutputGain());
    for (int i=0; i<layerCount; ++i) {
        const auto index = layers_[i].patch.load();
        next->layerIdentities[size_t(i)] = layerIdentity(i);
        if (index >= 0 && index < (int)library_.patches().size())
            next->engines[i] = library_.createEngine((size_t)index,rate_,(uint32_t)maxBlock_);
        next->trims[i]=index>=0 && index<(int)patches().size()?juce::Decibels::decibelsToGain(patches()[(size_t)index].trimDb):1.f;
        PatchShape shaping;
        for(size_t c=0;c<patchControlCount;++c) shaping.values[c]=layers_[i].shape[c].load();
        if (next->engines[i])
            shaping=permittedShape(shaping,next->engines[i]->patchControlProfile());
        else if (!library_.generatedMode())
            shaping=PatchShape{};
        for(size_t c=0;c<patchControlCount;++c) {
            layers_[i].shape[c].store(shaping.values[c]);
            next->shapes[i][c].store(shaping.values[c]);
        }
        if(next->engines[i])next->engines[i]->setPatchShape(shaping);
        next->effects[i].prepare(rate_,maxBlock_,index>=0&&index<int(patches().size())
            &&patches()[size_t(index)].id.starts_with("roland.sc55."),next->blueClockConfig);
        const auto gain=juce::Decibels::decibelsToGain(layers_[i].gain.load());
        for(int e=0;e<4;++e)next->audibleLayerAmounts[i][e]=layers_[i].effects[e].load();
        next->audibleLayerAmounts[i][4]=layers_[i].tapeWarbleAmount.load();next->audibleLayerAmounts[i][5]=layers_[i].octaverAmount.load();
        const auto pan=layers_[i].pan.load();
        next->leftGain[i].reset(rate_,0.01);next->rightGain[i].reset(rate_,0.01);
        next->leftGain[i].setCurrentAndTargetValue(gain*std::sqrt(1.0f-std::max(0.0f,pan)));
        next->rightGain[i].setCurrentAndTargetValue(gain*std::sqrt(1.0f+std::min(0.0f,pan)));
        next->polaritySign[i].reset(rate_,0.01);
        next->polaritySign[i].setCurrentAndTargetValue(layers_[i].polarityInverted.load()?-1.f:1.f);
    }
    for(int i=0;i<effectCount;++i)next->master[i].prepare(rate_,maxBlock_,shimmerParameters(masterShimmerControls(i),masterAmount(i)),masterEffect(i)==boundedShimmer);
    for(int e=0;e<4;++e)next->audibleMasterAmounts[e]=masterAmount(e);
    unsigned backendLatency=0;
    for(const auto& engine:next->engines)
        if(engine)backendLatency=std::max(backendLatency,engine->latencySamples());
    for(int i=0;i<layerCount;++i){
        next->backendLatencies[i]=next->engines[i]?next->engines[i]->latencySamples():0;
        next->alignment[i].prepare(backendLatency+BackendEffects::maximumRackLatencyFrames(rate_,next->blueClockConfig),rate_);
    }
    effectsDirty_.store(false);prepareEffectsLocked(*next,true);
    if(!next->routeActive.load()){
        // Failed preparation never publishes a requested/unprepared graph. A
        // bypassed baseline is explicit while the control timer can retry.
        auto fallback=std::make_unique<EffectsRouting>();
        fallback->bypassedFallback=true;
        for(int i=0;i<layerCount;++i){next->effects[i].reset();for(int f=0;f<layerRackFamilyCount;++f){fallback->layers[i].values[layerRackOffsets[f]+1]=1;fallback->layerUnavailable[i][f]=true;}
            fallback->alignment[i]=next->engines[i]?backendLatency-next->backendLatencies[i]:0;next->alignment[i].setDelay(fallback->alignment[i],true);}
        for(auto& fx:next->master){fx.shimmerSelected=false;fx.reset();}
        fallback->totalLatency=backendLatency+unsigned(next->protection.latency());
        auto* safe=fallback.get();next->routes.push_back(std::move(fallback));next->routePublished.store(safe);next->routeActive.store(safe);
        effectsDirty_.store(true);
    }
    next->layerCompensation.setCurrentAndTargetValue(mixCompensation(*next));
    if (current_) retired_.push_back(std::move(current_));
    current_ = std::move(next);
    current_->effectSignalId=effectSignalRuntime_.fetch_add(1,std::memory_order_release)+1u;
    published_.store(current_.get());
    hostReadbackPending_.store(true,std::memory_order_release);
    publishedLatency_.store(int(current_->routePublished.load()->totalLatency),std::memory_order_release);
    modelAutomationPreparationReady_.store(current_->routePublished.load()->modelAutomationPrepared,std::memory_order_release);
    const auto* inUse = hazard_.load();
    std::erase_if(retired_,[inUse](const auto& item) { return item.get()!=inUse; });
    ++revision;
}
bool Processor::enqueueKeyboard(unsigned message) noexcept {
    const auto write = keyboardWrite_.load(std::memory_order_relaxed);
    if (write-keyboardRead_.load(std::memory_order_acquire) >= keyboardQueue_.size()) { debugQueueDrops_.fetch_add(1,std::memory_order_relaxed);panic(); return false; }
    keyboardQueue_[write%keyboardQueue_.size()] = message;
    keyboardWrite_.store(write+1,std::memory_order_release);
    return true;
}
void Processor::handleNoteOn(juce::MidiKeyboardState*, int channel, int note, float velocity) {
    enqueueKeyboard(0x90u | unsigned(std::clamp(channel,1,16)-1) | ((unsigned)note<<8u)
        | ((unsigned)std::clamp((int)(velocity*127),1,127)<<16u));
}
void Processor::handleNoteOff(juce::MidiKeyboardState*, int channel, int note, float) {
    enqueueKeyboard(0x80u | unsigned(std::clamp(channel,1,16)-1) | ((unsigned)note<<8u));
}

void Processor::panic() noexcept {
    requestPanic(resetAudioOnPanic);
}
void Processor::requestPanic(unsigned resetFlags) noexcept {
    limitingDb_.store(0,std::memory_order_relaxed);
    limitingPeakDb_.store(0,std::memory_order_relaxed);
    outputPeakHold_.store(0,std::memory_order_relaxed);
    resetConsoleLevels();
    // Monotonic queue positions let Panic discard old gestures without replaying
    // already-consumed notes or throwing away a new gesture after the click.
    panicThrough_.store(keyboardWrite_.load(std::memory_order_acquire),std::memory_order_release);
    panic_.fetch_or(resetPerformanceState | resetFlags,std::memory_order_release);
}
void Processor::resetConsoleLevels() noexcept {
    for(auto& average:outputAverageDb_)average.store(consoleSilenceDbFS,std::memory_order_relaxed);
    for(auto& rms:outputRmsDb_)rms.store(consoleSilenceDbFS,std::memory_order_relaxed);
    for(auto& peak:outputChannelPeakHold_)peak.store(0.f,std::memory_order_relaxed);
    preProtectionPeakHold_.store(0.f,std::memory_order_relaxed);
    liveReductionDb_.store(0.f,std::memory_order_relaxed);
    consoleGeneration_.fetch_add(1,std::memory_order_release);
}
Processor::ConsoleLevels Processor::takeConsoleLevels() noexcept {
    ConsoleLevels levels;
    for(size_t i=0;i<2;++i) {
        levels.averageDb[i]=outputAverageDb_[i].load(std::memory_order_relaxed);
        levels.rmsDb[i]=outputRmsDb_[i].load(std::memory_order_relaxed);
        levels.samplePeak[i]=outputChannelPeakHold_[i].exchange(0.f,std::memory_order_relaxed);
    }
    levels.preProtectionPeak=preProtectionPeakHold_.exchange(0.f,std::memory_order_relaxed);
    levels.liveReductionDb=liveReductionDb_.load(std::memory_order_relaxed);
    levels.maximumReductionDb=takeLimitingPeakDb();
    levels.generation=consoleGeneration_.load(std::memory_order_acquire);
    return levels;
}
void Processor::panicFromUI() {
    keyboard.allNotesOff(0);
    displayedPitch_.store(8192,std::memory_order_relaxed);
    displayedMod_.store(0,std::memory_order_relaxed);
    for(size_t i=0;i<displayedPedals_.size();++i) {
        displayedPedals_[i].store(0,std::memory_order_relaxed);
        pedalRequests_[i].fetch_and(~uint64_t(1),std::memory_order_relaxed);
    }
    panic();
}
void Processor::setPitchWheel(int value) noexcept {
    value=std::clamp(value,0,16383);
    displayedPitch_.store(value,std::memory_order_relaxed);
    enqueueKeyboard(0xe0u | (unsigned(value&127)<<8u) | (unsigned(value>>7)<<16u));
}
void Processor::setModWheel(int value) noexcept {
    value=std::clamp(value,0,127);
    displayedMod_.store(value,std::memory_order_relaxed);
    enqueueKeyboard(0xb0u | (1u<<8u) | (unsigned(value)<<16u));
}
void Processor::setPerformancePedal(int controller,bool down,bool latched) noexcept {
    const int index=pedalIndex(controller);if(index<0)return;
    const auto sequence=keyboardWrite_.load(std::memory_order_relaxed)+1;
    auto& request=pedalRequests_[size_t(index)];
    request.store((sequence<<1u)|uint64_t(down&&latched),std::memory_order_release);
    if(!enqueueKeyboard(uiPedalFlag | 0xb0u | (unsigned(controller)<<8u) | (down?127u<<16u:0u)))
        request.fetch_and(~uint64_t(1),std::memory_order_relaxed);
}
void Processor::releasePerformancePedals() noexcept {
    setPerformancePedal(64,false);setPerformancePedal(66,false);
}
int Processor::performancePedalValue(int controller) const noexcept {
    const int index=pedalIndex(controller);
    return index<0?0:displayedPedals_[size_t(index)].load(std::memory_order_relaxed);
}
uint32_t Processor::performancePedalActivity(int controller) const noexcept {
    const int index=pedalIndex(controller);
    return index<0?0:pedalActivity_[size_t(index)].load(std::memory_order_relaxed);
}
bool Processor::performancePedalLatched(int controller) const noexcept {
    const int index=pedalIndex(controller);
    return index>=0&&(pedalRequests_[size_t(index)].load(std::memory_order_acquire)&1u)!=0;
}
int Processor::selectedLayerMidiTargetFor(int target) noexcept {
    using Control = midi::LayerControl;
    if (target >= 0 && target < midiMasterTargetBase) {
        const int local = target % midiLayerTargetCount;
        if (local < 3) return midiTargetSelectedLayerBase + local;
        if (local < 3 + effectCount) return midiTargetSelectedLayerControl(Control::tone) + local - 3;
        return midiTargetSelectedLayerControl(Control::tvaAttack) + local - 3 - effectCount;
    }
    if (target >= midiTargetLayerVelocityBase && target < midiTargetLayerPolarityBase)
        return midiTargetSelectedLayerControl(Control::velocity);
    if (target >= midiTargetTapeWarbleBase && target < midiTargetPreOctaverCount
        && (target - midiTargetTapeWarbleBase) % tapeWarbleMidiControlCount == 0)
        return midiTargetSelectedLayerControl(Control::warbler);
    if (target >= midiTargetOctaverBase && target < midiTargetPreChorusReturnCount
        && (target - midiTargetOctaverBase) % octaverMidiControlCount == 0)
        return midiTargetSelectedLayerControl(Control::octaver);
    return -1;
}
void Processor::setMidiSelectedLayer(int layer) noexcept {
    if (!validLayer(layer)) return;
    auto& selection = selectedLayerMidi_->selection;
    auto value = selection.load(std::memory_order_relaxed);
    while (int(value & 7u) != layer) {
        const auto next = ((value & ~uint64_t(7)) + 8u) | uint64_t(layer);
        if (!selection.compare_exchange_weak(value, next, std::memory_order_release, std::memory_order_relaxed)) continue;
        selectedLayerMidi_->feedback.store(-1, std::memory_order_relaxed);
        break;
    }
}
int Processor::midiSelectedLayer() const noexcept {
    return int(selectedLayerMidi_->selection.load(std::memory_order_acquire) & 7u);
}
midi::ControllerProfile Processor::midiControllerProfile() const noexcept {
    return static_cast<midi::ControllerProfile>(selectedLayerMidi_->controllerSettings.load(std::memory_order_acquire) & 3u);
}
bool Processor::midiControllerProfileEnabled() const noexcept {
    return (selectedLayerMidi_->controllerSettings.load(std::memory_order_acquire) & controllerEnabled) != 0;
}
void Processor::setMidiControllerProfile(midi::ControllerProfile profile, bool enabled) noexcept {
    if (profile != midi::ControllerProfile::miniLabMkII && profile != midi::ControllerProfile::miniLab3) return;
    const auto config = uint64_t(profile) | (enabled ? controllerEnabled : 0u);
    auto& settings = selectedLayerMidi_->controllerSettings;
    auto prior = settings.load(std::memory_order_relaxed);
    while ((prior & controllerBits) != config) {
        const auto next = ((prior & ~controllerBits) + controllerBits + 1u) | config;
        if (!settings.compare_exchange_weak(prior, next, std::memory_order_release, std::memory_order_relaxed)) continue;
        selectedLayerMidi_->feedback.store(-1, std::memory_order_relaxed);
        midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
        break;
    }
}
std::optional<midi::LayerFeedback> Processor::takeSelectedLayerMidiFeedback() noexcept {
    const int status = selectedLayerMidi_->feedback.exchange(-1, std::memory_order_acquire);
    if (status < 0 || ((status >> 1) & 7) != midiSelectedLayer()) return {};
    return midi::LayerFeedback {static_cast<midi::LayerControl>(status >> 4), (status >> 1) & 7, (status & 1) != 0};
}
int Processor::midiLearnTarget() const noexcept {
    return learnTarget(midiLearnTarget_.load(std::memory_order_relaxed));
}
bool Processor::beginMidiLearn(int target) noexcept {
    return beginMidiLearn(target, presetEncoderTarget(target) ? midi::Encoding::relative2 : midi::Encoding::absolute,
                          target >= midiTargetSelectedLayerBase && !isMasterEqMidiTarget(target) ? midi::Takeover::pickup : midi::Takeover::jump);
}
bool Processor::beginMidiLearn(int target, midi::Encoding encoding, midi::Takeover takeover) noexcept {
    if (target < 0 || target >= midiLearnTargetCount) return false;
    const int binding = midi::encode({0, encoding, takeover});
    if (binding < 0 || (encoding != midi::Encoding::absolute && takeover == midi::Takeover::pickup)) return false;
    if (presetEncoderTarget(target)) {
        if (encoding == midi::Encoding::absolute) return false;
    } else if ((target < midiTargetSelectedLayerBase || isMasterEqMidiTarget(target))
               && (encoding != midi::Encoding::absolute || takeover != midi::Takeover::jump)) return false;
    if(!editableShimmerMidiTarget(target))return false;
    std::unique_lock lock(controlMutex_);
    if(!current_||!editableMidiTarget(target,*current_))return false;
    if(target>=midiTargetMasterTypeBase&&target<midiTargetLayerMuteBase){masterLatencyReserved_[target-midiTargetMasterTypeBase].store(true);effectsDirty_.store(true,std::memory_order_release);}
    if(target>=midiTargetLayerRackBase&&target<midiTargetMasterRackBase&&(target-midiTargetLayerRackBase)%layerRackMidiControlCount==31){layers_[(target-midiTargetLayerRackBase)/layerRackMidiControlCount].latencyReserved.store(true);effectsDirty_.store(true,std::memory_order_release);}
    if(target>=midiTargetTapeWarbleBase&&target<midiTargetPreOctaverCount&&(target-midiTargetTapeWarbleBase)%tapeWarbleMidiControlCount==1){
        auto& layer=layers_[(target-midiTargetTapeWarbleBase)/tapeWarbleMidiControlCount];
        if(!(layer.starterDeferred.load()&(1u<<4))){
            layer.tapeWarbleLatencyReserved.store(true);
            layer.blueLatencyReserved.store(true);
        }
        effectsDirty_.store(true,std::memory_order_release);
    }
    midiLearnTarget_.store(-1, std::memory_order_release);
    // Prepare every model reachable from a new structural mapping BEFORE it
    // can accept a CC. No message pumping is needed for admitted audio switches.
    const bool structural=target>=midiTargetMasterTypeBase&&target<midiTargetLayerMuteBase
        ||target>=midiTargetLayerRackBase&&target<midiTargetMasterRackBase
            &&((target-midiTargetLayerRackBase)%layerRackMidiControlCount==0||(target-midiTargetLayerRackBase)%layerRackMidiControlCount==31
               ||(target-midiTargetLayerRackBase)%layerRackMidiControlCount==44||(target-midiTargetLayerRackBase)%layerRackMidiControlCount==52)
        ||target>=midiTargetTapeWarbleBase&&target<midiTargetPreOctaverCount&&(target-midiTargetTapeWarbleBase)%tapeWarbleMidiControlCount==1
        ||target>=midiTargetOctaverBase&&target<midiTargetPreChorusReturnCount&&(target-midiTargetOctaverBase)%octaverMidiControlCount==1;
    if(structural){effectsPrewarmTarget_=target;effectsDirty_.store(false);try{prepareEffectsLocked(*current_);}catch(...){effectsDirty_.store(true);}effectsPrewarmTarget_=-1;if(effectsDirty_.load())return false;}
    learnedMidiAssignment_.store(-1, std::memory_order_relaxed);
    midiLearnTarget_.store(target | ((binding >> 7) << learnTargetBits), std::memory_order_release);
    midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
    lock.unlock();
    try {notifyPublishedLatency();}
    catch(...) {
        // Learning is a noexcept UI operation. Keep the already published
        // reservation, but never leave a failed host callback armed to learn.
        midiLearnTarget_.store(-1,std::memory_order_release);
        midiMappingRevision_.fetch_add(1,std::memory_order_relaxed);
        return false;
    }
    return true;
}
bool Processor::cancelMidiLearn() noexcept {
    if (midiLearnTarget_.exchange(-1, std::memory_order_acq_rel) < 0) return false;
    learnedMidiAssignment_.store(-1, std::memory_order_relaxed);
    midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
    return true;
}
int Processor::takeLearnedMidiCC() noexcept {
    // Discard completions for assignments that were cleared or replaced before display.
    const int assignment = learnedMidiAssignment_.exchange(-1, std::memory_order_acquire);
    if (assignment < 0) return -1;
    const int cc = assignment & 127;
    return midiCCForTarget(assignment >> 7) == cc ? cc : -1;
}
void Processor::clearMidiLearn(int target) noexcept {
    if (target < 0 || target >= midiLearnTargetCount) return;
    if (isFixedMidiTarget(target)) {
        midiMappings_[size_t(target)].store(-1, std::memory_order_release);
    } else if (target < midiTargetSelectedLayerBase) {
        presets_->mappings[size_t(target - midiTargetCount)].store(-1, std::memory_order_release);
    } else {
        selectedLayerMidi_->bindings[size_t(target - midiTargetSelectedLayerBase)].store(-1, std::memory_order_release);
        selectedLayerMidi_->feedback.store(-1, std::memory_order_relaxed);
    }
    auto pending = midiLearnTarget_.load(std::memory_order_relaxed);
    if (learnTarget(pending) == target)
        midiLearnTarget_.compare_exchange_strong(pending, -1, std::memory_order_acq_rel);
    midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
}
int Processor::midiCCForTarget(int target) const noexcept {
    return midiBindingForTarget(target).cc;
}
midi::Binding Processor::midiBindingForTarget(int target) const noexcept {
    if (target < 0 || target >= midiLearnTargetCount) return {};
    if (target >= midiTargetSelectedLayerBase && !isMasterEqMidiTarget(target))
        return decodeSelectedLayerBinding(selectedLayerMidi_->bindings[size_t(target - midiTargetSelectedLayerBase)].load(std::memory_order_acquire));
    if (target >= midiTargetCount && !isMasterEqMidiTarget(target))
        return midi::decode(presets_->mappings[size_t(target - midiTargetCount)].load(std::memory_order_acquire));
    const int mapping=midiMappings_[size_t(target)].load(std::memory_order_acquire);
    return {mapping >= 0 ? mapping & 127 : -1};
}
bool Processor::editableShimmerMidiTarget(int target) const noexcept {
    if(isMasterEqMidiTarget(target))return editableRackMidiTarget(target);
    if (target >= midiTargetCount && target < midiTargetMasterEqBase) return true;
    if(target<midiTargetShimmerBase)return true;
    if(target>=midiTargetLayerRackBase)return editableRackMidiTarget(target);
    const int slot=(target-midiTargetShimmerBase)/shimmerControlCount,control=(target-midiTargetShimmerBase)%shimmerControlCount;
    return masterEffect(slot)==boundedShimmer&&(control!=shimmerPitch||int(masterShimmer_[slot][shimmerCharacter].load())==1);
}
bool Processor::editableRackMidiTarget(int target) const noexcept {
    if(target==midiTargetLimiter()||target==midiTargetMasterAmp())return true;
    if(target>=midiTargetLayerRackBase&&target<midiTargetMasterRackBase){
        const int layer=(target-midiTargetLayerRackBase)/layerRackMidiControlCount,control=(target-midiTargetLayerRackBase)%layerRackMidiControlCount;
        const auto s=layerEffectsState(layer);return layers_[layer].patch.load()>=0&&layerRackControlEditable(s,layerRackFamily(control),control);
    }
    if(isMasterEqMidiTarget(target)){
        const int relative=target-midiTargetMasterEqBase,control=relative%masterEqMidiStride;
        return control==0||masterRackControlVisible(masterEffect(relative/masterEqMidiStride),masterEqOutputControl+control-1);
    }
    if(target>=midiTargetMasterRackBase&&target<midiTargetLegacyCount){
        const int relative=target-midiTargetMasterRackBase;
        return masterRackControlVisible(masterEffect(relative/legacyMasterRackControlCount),relative%legacyMasterRackControlCount);
    }
    if(target>=midiTargetTapeWarbleBase&&target<midiTargetPreOctaverCount){
        const int layer=(target-midiTargetTapeWarbleBase)/tapeWarbleMidiControlCount;
        const int control=(target-midiTargetTapeWarbleBase)%tapeWarbleMidiControlCount;
        if(!validLayer(layer))return false;
        const auto s=layerEffectsState(layer);
        const int rackControl=layerRackOffsets[4]+(control==0?0:control-1);
        return layers_[layer].patch.load()>=0&&(control==0||layerRackControlEditable(s,4,rackControl));
    }
    if(target>=midiTargetOriginalChorusReturnBase&&target<midiTargetPreLimiterCount){
        const int layer=target-midiTargetOriginalChorusReturnBase;return layers_[layer].patch.load()>=0&&layerEffectsState(layer).model(2)==0;
    }
    if(target>=midiTargetOctaverBase&&target<midiTargetPreChorusReturnCount){
        const int layer=(target-midiTargetOctaverBase)/octaverMidiControlCount;
        const int control=(target-midiTargetOctaverBase)%octaverMidiControlCount;
        const auto state=layerEffectsState(layer);
        return layers_[layer].patch.load()>=0&&(control==0||layerRackControlEditable(state,5,octaverModelControl+control-1));
    }
    return target>=0&&target<midiTargetLayerRackBase;
}
bool Processor::editableMidiTarget(int target,const Runtime& rt) noexcept {
    if(target<0||target>=midiLearnTargetCount)return false;
    if(target<midiMasterTargetBase) {
        const int local=target%midiLayerTargetCount,layer=target/midiLayerTargetCount;
        if(local>=3+effectCount) {
            return rt.engines[size_t(layer)] && patchControlEditable(
                rt.engines[size_t(layer)]->patchControlProfile(),size_t(local-3-effectCount));
        }
    }
    return true;
}
bool Processor::applyPresetMidi(unsigned message, int learnedTarget) noexcept {
    using Action = presets::MidiAction;
    const auto mappingRevision = presets_->restoredMappingRevision.load(std::memory_order_acquire);
    if (mappingRevision != presets_->observedMappingRevision) {
        presets_->observedMappingRevision = mappingRevision;
        presets_->pressed.fill(0);
    }
    const int cc = int((message >> 8) & 127u);
    const int value = int((message >> 16) & 127u);
    const auto channel = uint16_t(1u << (message & 15u));
    const auto epoch = presets_->epoch.load(std::memory_order_acquire);
    bool consumed = false;
    for (size_t index = 0; index < presetActionCount; ++index) {
        const int packed = presets_->mappings[index].load(std::memory_order_acquire);
        if (presets_->observedCCs[index] != packed) {
            presets_->observedCCs[index] = packed;
            presets_->pressed[index] = 0;
        }
        const auto binding = midi::decode(packed);
        if (binding.cc != cc) continue;
        consumed = true;
        const auto action = static_cast<Action>(index);
        int delta = 0;
        if (action == Action::browseBank || action == Action::browsePreset) {
            delta = midi::relativeDelta(binding.encoding, value);
        } else {
            const bool wasPressed = (presets_->pressed[index] & channel) != 0;
            presets_->pressed[index] = value >= 64 ? uint16_t(presets_->pressed[index] | channel)
                                                   : uint16_t(presets_->pressed[index] & ~channel);
            if (value >= 64 && !wasPressed) delta = 1;
        }
        if (delta == 0 || (learnedTarget >= midiTargetCount && !isMasterEqMidiTarget(learnedTarget))) continue;
        const auto slot = presets_->queue.write(1);
        if (slot.blockSize1 != 0) presets_->requests[size_t(slot.startIndex1)] = {action, delta, epoch};
    }
    return consumed;
}
bool Processor::applyLayerMidiValue(int layer, int local, float amount, Runtime& rt) noexcept {
    auto& state = layers_[size_t(layer)];
    if (local == 0) state.gain.store(-60.f + amount * 66.f, std::memory_order_relaxed);
    else if (local == 1) state.pan.store(amount * 2.f - 1.f, std::memory_order_relaxed);
    else if (local == 2) {
        const int semitones = int(std::lround(amount * (2.f * layerTransposeLimit) - layerTransposeLimit));
        state.transpose.store(std::clamp(semitones, -layerTransposeLimit, layerTransposeLimit), std::memory_order_relaxed);
    }
    else if (local < 3 + effectCount) writeLayerEffectAmount(layer,local-3,amount);
    else return writePatchShape(rt,layer,size_t(local-3-effectCount),amount,true);
    return true;
}
bool Processor::applySelectedLayerMidi(unsigned message, Runtime& rt, bool learning) noexcept {
    using Control = midi::LayerControl;
    auto& midiState = *selectedLayerMidi_;
    const auto selection = midiState.selection.load(std::memory_order_acquire);
    const auto controller = midiState.controllerSettings.load(std::memory_order_acquire);
    const int layer = int(selection & 7u);
    const auto index = size_t(layer);
    const auto identity = layerIdentity(layer);
    if (selection != midiState.observedSelection || identity != midiState.observedIdentity
        || controller != midiState.observedControllerSettings) {
        midiState.observedSelection = selection;
        midiState.observedIdentity = identity;
        midiState.observedControllerSettings = controller;
        for (auto& item : midiState.audioControls) item.pickup.reset();
    }
    const auto* engine = rt.engines[index].get();
    auto& state = layers_[index];
    const int cc = int((message >> 8) & 127u);
    const int value = int((message >> 16) & 127u);
    const bool explicitCC = std::any_of(midiState.bindings.begin(), midiState.bindings.end(), [cc](const auto& binding) {
        return decodeSelectedLayerBinding(binding.load(std::memory_order_acquire)).cc == cc;
    });
    const auto profile = (controller & controllerEnabled) != 0 && !explicitCC
        ? static_cast<midi::ControllerProfile>(controller & 3u) : midi::ControllerProfile::off;
    bool consumed = false;
    for (size_t i = 0; i < midiState.bindings.size(); ++i) {
        const auto control = static_cast<Control>(i);
        int packed = midiState.bindings[i].load(std::memory_order_acquire);
        if (packed < 0 && midi::defaultControllerCC(profile, control) == cc) {
            int fixedTarget;
            if (control <= Control::tune) fixedTarget = midiTargetLayerGain(layer) + int(control);
            else if (control == Control::velocity) fixedTarget = midiTargetLayerVelocity(layer);
            else if (control < Control::tone) fixedTarget = midiTargetLayerShape(layer, int(control) - int(Control::tvaAttack));
            else if (control < Control::warbler) fixedTarget = midiTargetLayerEffect(layer, int(control) - int(Control::tone));
            else if (control == Control::warbler) fixedTarget = midiTargetLayerWarble(layer, 0);
            else fixedTarget = midiTargetLayerOctaver(layer, 0);
            if (midiCCForTarget(fixedTarget) < 0)
                packed = midi::encode({cc, midi::Encoding::absolute, midi::Takeover::pickup});
        }
        const auto binding = decodeSelectedLayerBinding(packed);
        if (binding.cc != cc) continue;
        consumed = true;
        auto& input = midiState.audioControls[i];
        if (input.binding != packed) {
            input.binding = packed;
            input.pickup.reset();
        }
        if (learning || engine == nullptr || rt.layerIdentities[index] != identity) continue;

        int local = int(i);
        float normalized = 0.f;
        float relativeStep = 1.f / 127.f;
        const bool expandedVelocity = control == Control::velocity && (packed & expandedSelectedVelocityMidi) != 0;
        if (control == Control::gain) normalized = (state.gain.load() + 60.f) / 66.f;
        else if (control == Control::pan) normalized = (state.pan.load() + 1.f) * .5f;
        else if (control == Control::tune) {
            normalized = float(state.transpose.load() + layerTransposeLimit) / (2.f * layerTransposeLimit);
            relativeStep = 1.f / (2.f * layerTransposeLimit);
        } else if (control == Control::velocity) {
            const float response = state.velocityCurve.load();
            normalized = expandedVelocity ? normalizedVelocityResponse(response)
                : isSpecialVelocityResponse(response) ? .5f : normalizedVelocityResponse(response);
            relativeStep = expandedVelocity ? 1.f / float(velocityResponseSteps) : .25f;
        } else if (control < Control::tone) {
            const int shape = int(control) - int(Control::tvaAttack);
            const auto& profile = engine->patchControlProfile();
            if (!patchControlEditable(profile, size_t(shape))) continue;
            const auto& param = profile.controls[size_t(shape)];
            if (param.maximum <= param.minimum) continue;
            normalized = (state.shape[size_t(shape)].load() - param.minimum) / (param.maximum - param.minimum);
            local = 3 + effectCount + shape;
        } else if (control < Control::warbler) {
            const int effect = int(control) - int(Control::tone);
            normalized = state.effects[size_t(effect)].load();
            local = 3 + effect;
        } else if (control == Control::warbler)
            normalized = state.canSelectPitchDefault(4) ? 0.f : (state.tapeWarbleAmount.load() - .01f) / .99f;
        else normalized = state.canSelectPitchDefault(5) ? 0.f : state.octaverAmount.load();

        normalized = std::clamp(normalized, 0.f, 1.f);
        float next = float(value) / 127.f;
        const bool waiting = binding.takeover == midi::Takeover::pickup && !input.pickup.accepts(value, normalized);
        if (binding.encoding != midi::Encoding::absolute) {
            const int delta = midi::relativeDelta(binding.encoding, value);
            if (delta == 0) continue;
            next = std::clamp(normalized + float(delta) * relativeStep, 0.f, 1.f);
        }
        midiState.feedback.store((int(i) << 4) | (layer << 1) | int(waiting), std::memory_order_release);
        if (waiting) continue;
        if (control == Control::velocity)
            state.velocityCurve.store(expandedVelocity ? velocityResponseFromNormalized(next)
                : velocityCurveAmountForPreset(int(std::lround(next * 4.f)) + 1));
        else if (control == Control::warbler)
            writeLayerEffectAmount(layer,4,next==0.f&&state.warbleStartsAtZero()?0.f:.01f+next*.99f);
        else if (control == Control::octaver) writeLayerEffectAmount(layer,5,next);
        else applyLayerMidiValue(layer, local, next, rt);
        revision.fetch_add(1, std::memory_order_relaxed);
    }
    return consumed;
}
bool Processor::applyMappedMidi(unsigned message, Runtime& rt,int frame, bool fromKeyboard) noexcept {
    if ((message & 0xf0u) != 0xb0u) return false;
    const int cc = int((message >> 8u) & 127u);
    const float amount = float((message >> 16u) & 127u) / 127.0f;
    int spec = -1;
    if (!fromKeyboard) spec = midiLearnTarget_.exchange(-1, std::memory_order_acq_rel);
    else {
        auto candidate = midiLearnTarget_.load(std::memory_order_acquire);
        if (candidate >= 0 && isFixedMidiTarget(learnTarget(candidate))
            && midiLearnTarget_.compare_exchange_strong(candidate, -1, std::memory_order_acq_rel)) spec = candidate;
    }
    const int pending = learnTarget(spec);
    if (pending >= midiTargetCount && pending < midiTargetMasterEqBase) {
        const int packed = cc | ((spec >> learnTargetBits) << 7);
        if (pending < midiTargetSelectedLayerBase)
            presets_->mappings[size_t(pending - midiTargetCount)].store(packed, std::memory_order_release);
        else {
            const auto target = size_t(pending - midiTargetSelectedLayerBase);
            selectedLayerMidi_->bindings[target].store(packed | (target == velocityBindingIndex ? expandedSelectedVelocityMidi : 0),
                                                       std::memory_order_release);
            selectedLayerMidi_->audioControls[target].pickup.reset();
        }
        midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
        learnedMidiAssignment_.store((pending << 7) | cc, std::memory_order_release);
    } else if (isFixedMidiTarget(pending) && editableMidiTarget(pending,rt)&&editableShimmerMidiTarget(pending)) {
        const bool typeTarget=pending>=midiTargetMasterTypeBase&&pending<midiTargetLayerMuteBase;
        midiMappings_[size_t(pending)].store(cc | (pending==midiTargetMasterGain()?masterMidiVolumeFlag:
            typeTarget?(fetCompressor<<8):
            pending>=midiTargetLayerVelocityBase&&pending<midiTargetLayerPolarityBase?expandedFixedVelocityMidi:
            pending>=midiTargetOctaverBase&&pending<midiTargetPreChorusReturnCount&&(pending-midiTargetOctaverBase)%octaverMidiControlCount==1?(4<<8):
            pending>=midiTargetTapeWarbleBase&&pending<midiTargetPreOctaverCount&&(pending-midiTargetTapeWarbleBase)%tapeWarbleMidiControlCount==1?(2<<8):0), std::memory_order_release);
        midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
        learnedMidiAssignment_.store((pending << 7) | cc, std::memory_order_release);
    }
    bool fixed = false;
    for (int target = 0; target < midiLearnTargetCount; ++target) {
        if(target==midiTargetCount)target=midiTargetMasterEqBase;
        const int mapping=midiMappings_[size_t(target)].load(std::memory_order_acquire);
        if (mapping<0 || (mapping&127)!=cc) continue;
        fixed = true;
        if (target < midiMasterTargetBase) {
            const int layer = target / midiLayerTargetCount;
            const int local = target % midiLayerTargetCount;
            if (!validLayer(layer) || !applyLayerMidiValue(layer, local, amount, rt)) continue;
        } else if (target == midiTargetMasterGain()) {
            const bool volumeLaw=(mapping&masterMidiVolumeFlag)!=0;
            const float minimum=volumeLaw?masterGainMinimumDb:legacyMasterGainMinimumDb;
            const float maximum=volumeLaw?0.f:(mapping&masterMidiExtendedFlag)?masterGainMaximumDb:6.f;
            updateMasterTrim(minimum + amount * (maximum-minimum), false);
        } else if (target == midiTargetMasterAmp()) {
            updateMasterTrim(amount * masterAmpMaximumDb, true);
        } else if (target >= midiMasterTargetBase && target < midiTargetMasterTypeBase) {
            const int slot = target - midiMasterTargetBase - 1;
            if (validEffect(slot)) masterAmounts_[size_t(slot)].store(amount, std::memory_order_relaxed);
        } else if (target >= midiTargetMasterTypeBase && target < midiTargetLayerMuteBase) {
            const int slot = target - midiTargetMasterTypeBase;
            const int maximum=std::clamp(mapping>>8,4,int(fetCompressor));
            if (validEffect(slot)) setMasterEffect(slot,std::clamp(int(std::lround(amount * float(maximum))), 0, maximum));
        } else if (target >= midiTargetLayerMuteBase && target < midiTargetLayerSoloBase) {
            const int layer = target - midiTargetLayerMuteBase;
            if (validLayer(layer)) layers_[size_t(layer)].mute.store(amount >= 0.5f, std::memory_order_relaxed);
        } else if (target >= midiTargetLayerSoloBase && target < midiTargetLayerVelocityBase) {
            const int layer = target - midiTargetLayerSoloBase;
            if (validLayer(layer)) layers_[size_t(layer)].solo.store(amount >= 0.5f, std::memory_order_relaxed);
        } else if (target >= midiTargetLayerVelocityBase && target < midiTargetLayerPolarityBase) {
            const int layer = target - midiTargetLayerVelocityBase;
            if (validLayer(layer)) {
                const auto response = (mapping & expandedFixedVelocityMidi) != 0 ? velocityResponseFromNormalized(amount)
                    : velocityCurveAmountForPreset(int(std::lround(amount * 4.f)) + 1);
                layers_[size_t(layer)].velocityCurve.store(response, std::memory_order_relaxed);
            }
        } else if (target >= midiTargetLayerPolarityBase && target < midiTargetShimmerBase) {
            const int layer=target-midiTargetLayerPolarityBase;
            if(validLayer(layer))layers_[size_t(layer)].polarityInverted.store(amount>=0.5f,std::memory_order_relaxed);
        } else if(target>=midiTargetShimmerBase&&target<midiTargetLayerRackBase) {
            const int slot=(target-midiTargetShimmerBase)/shimmerControlCount;
            const int control=(target-midiTargetShimmerBase)%shimmerControlCount;
            if(masterEffect(slot)==boundedShimmer&&(control!=shimmerPitch||int(masterShimmer_[slot][shimmerCharacter].load())==1))
                setMasterShimmerControl(slot,control,shimmerMidiValue(control,amount));
        } else if(target>=midiTargetLayerRackBase&&target<midiTargetMasterRackBase&&editableRackMidiTarget(target)){
            const int layer=(target-midiTargetLayerRackBase)/layerRackMidiControlCount,control=(target-midiTargetLayerRackBase)%layerRackMidiControlCount;
            setLayerRackControl(layer,control,rackMidiValue(layerRackDescriptors[control],amount));
        } else if(target>=midiTargetMasterRackBase&&target<midiTargetLegacyCount&&editableRackMidiTarget(target)){
            const int relative=target-midiTargetMasterRackBase;
            const int slot=relative/legacyMasterRackControlCount,control=relative%legacyMasterRackControlCount;
            setMasterRackControl(slot,control,rackMidiValue(masterRackDescriptors[control],amount));
        } else if(target>=midiTargetTapeWarbleBase&&target<midiTargetPreOctaverCount&&editableRackMidiTarget(target)){
            const int layer=(target-midiTargetTapeWarbleBase)/tapeWarbleMidiControlCount;
            const int control=(target-midiTargetTapeWarbleBase)%tapeWarbleMidiControlCount;
            const bool legacyOctaver=layerEffectsState(layer).model(5)!=0;
            if(control==0){
                if(legacyOctaver&&(mapping&legacyPitchMidiFlag))writeLayerEffectAmount(layer,5,amount);
                else writeLayerEffectAmount(layer,4,amount==0.f&&layers_[layer].warbleStartsAtZero()
                    ?0.f:(1.f+99.f*amount)*.01f);
            }else if(control==1&&(mapping>>8)==6){
                const int profile=int(std::round(amount*6.f));
                const auto previous=layerEffectsState(layer);
                const float sharedAmount=legacyOctaver?layers_[layer].octaverAmount.load():layers_[layer].tapeWarbleAmount.load();
                const float sharedBypass=previous.bypass(legacyOctaver?5:4)?1.f:0.f;
                layers_[layer].octaverAmount.store(sharedAmount);layers_[layer].tapeWarbleAmount.store(sharedAmount);
                setLayerRackControl(layer,67,sharedBypass,&rt,frame);setLayerRackControl(layer,octaverBypassControl,sharedBypass,&rt,frame);
                setLayerRackControl(layer,octaverModelControl,profile>=3?float(profile-2):0.f,&rt,frame);
                setLayerRackControl(layer,66,profile<=2?float(profile):0.f,&rt,frame);
                const float selectedAmount=profile>=3?layers_[layer].octaverAmount.load():layers_[layer].tapeWarbleAmount.load();
                layers_[layer].octaverAmount.store(selectedAmount);layers_[layer].tapeWarbleAmount.store(selectedAmount);
            }else if(control==2&&legacyOctaver&&(mapping&legacyPitchMidiFlag))setLayerRackControl(layer,octaverBypassControl,rackMidiValue(layerRackDescriptors[67],amount),&rt,frame);
            else {
                const int rackControl=layerRackOffsets[4]+control-1;
                const float value=control==1?std::round(amount*float(std::max(1,mapping>>8))):rackMidiValue(layerRackDescriptors[size_t(rackControl)],amount);
                setLayerRackControl(layer,rackControl,value,&rt,frame);
            }
        } else if(target==midiTargetLimiter()){
            const int value=int((message>>16u)&127u);
            if(value==0)setOutputLimiterEnabled(false);
            else {setOutputLimiterThresholdDb(-2.f-22.f*(float(value)-1.f)/126.f);setOutputLimiterEnabled(true);}
        } else if(target>=midiTargetOriginalChorusReturnBase&&target<midiTargetPreLimiterCount&&editableRackMidiTarget(target)){
            setLayerRackControl(target-midiTargetOriginalChorusReturnBase,originalChorusReturnControl,rackMidiValue(layerRackDescriptors[originalChorusReturnControl],amount));
        } else if(target>=midiTargetOctaverBase&&target<midiTargetPreChorusReturnCount&&editableRackMidiTarget(target)){
            const int layer=(target-midiTargetOctaverBase)/octaverMidiControlCount;
            const int control=(target-midiTargetOctaverBase)%octaverMidiControlCount;
            if(control==0)writeLayerEffectAmount(layer,5,amount);
            else setLayerRackControl(layer,octaverModelControl+control-1,rackMidiValue(layerRackDescriptors[octaverModelControl+control-1],amount),&rt,frame);
        } else if(isMasterEqMidiTarget(target)&&editableRackMidiTarget(target)){
            const int relative=target-midiTargetMasterEqBase;
            const int slot=relative/masterEqMidiStride,control=relative%masterEqMidiStride;
            if(control==0){
                const int type=masterEqTypeForMode(int(std::lround(2.f*amount)));
                if(type!=off||masterEqualizerMode(masterEffect(slot))!=0)setMasterEffect(slot,type);
            }else{
                const int parameter=masterEqOutputControl+control-1;
                setMasterRackControl(slot,parameter,rackMidiValue(masterRackDescriptors[parameter],amount));
            }
        }
        revision.fetch_add(1, std::memory_order_relaxed);
    }
    if (fromKeyboard) return false;
    if (applyPresetMidi(message, pending)) return true;
    return !fixed && applySelectedLayerMidi(message, rt, pending >= midiTargetCount && !isMasterEqMidiTarget(pending));
}
void Processor::resetPerformance() noexcept {
    uiNotes_.fill(false);
    for(auto& note:externalNotes_) note.store(0,std::memory_order_relaxed);
    activePitch_=8192;activeMod_=0;
    displayedPitch_.store(activePitch_,std::memory_order_relaxed);
    displayedMod_.store(activeMod_,std::memory_order_relaxed);
    resetPedals();
}
void Processor::resetPedals() noexcept {
    externalPedals_.fill(0);activePedals_.fill(0);uiPedals_.fill(false);hostPedals_.fill(false);
    const auto through=std::max(keyboardRead_.load(std::memory_order_acquire),
        panicThrough_.load(std::memory_order_acquire));
    for(size_t i=0;i<activePedals_.size();++i) {
        displayedPedals_[i].store(0,std::memory_order_relaxed);
        auto& request=pedalRequests_[i];
        auto snapshot=request.load(std::memory_order_acquire);
        if((snapshot>>1u)<=through && (snapshot&1u)!=0)
            request.compare_exchange_strong(snapshot,snapshot&~uint64_t(1),std::memory_order_acq_rel);
    }
}
bool Processor::trackPerformance(unsigned& message,bool fromKeyboard) noexcept {
    const auto kind=message&0xf0u,data1=(message>>8u)&127u,data2=(message>>16u)&127u;
    const auto channelBit=1u<<(message&15u);
    if(kind==0x90 || kind==0x80) {
        const bool down=kind==0x90 && data2!=0;
        auto& external=externalNotes_[data1];
        if(fromKeyboard) {
            const auto held=uiNotes_[data1];
            uiNotes_[data1]=down?held|channelBit:held&~channelBit;
            if(external.load(std::memory_order_relaxed)!=0) return false;
            if(down && held!=0 && (held&channelBit)==0) return false;
            if(!down && (held&~channelBit)!=0) return false;
        } else {
            const auto held=external.load(std::memory_order_relaxed);
            external.store(down?held|channelBit:held&~channelBit,std::memory_order_relaxed);
            if(!down && (uiNotes_[data1] || (held&~channelBit)!=0)) return false;
        }
    } else if(kind==0xe0) {
        activePitch_=int(data1|(data2<<7u));
        displayedPitch_.store(activePitch_,std::memory_order_relaxed);
    } else if(kind==0xb0) {
        const int pedal=pedalIndex(int(data1));
        if(pedal>=0) {
            const auto i=size_t(pedal);
            if((message&hostPedalFlag)!=0) {
                hostPedals_[i]=data2>=64;
            } else if(fromKeyboard&&(message&uiPedalFlag)!=0) {
                uiPedals_[i]=data2>=64;
            } else externalPedals_[i]=int(data2);
            activePedals_[i]=uiPedals_[i]||hostPedals_[i]?127:externalPedals_[i];
            displayedPedals_[i].store(activePedals_[i],std::memory_order_relaxed);
            pedalActivity_[i].fetch_add(1,std::memory_order_relaxed);
            // Send the merged effective value, retaining the source event's
            // timing. Repeated CC66 high must not recapture newer notes.
            message=(message&0xffffu)|(unsigned(activePedals_[i])<<16u);
        }
        if(data1==1) {activeMod_=int(data2);displayedMod_.store(activeMod_,std::memory_order_relaxed);}
        if(data1==121) {
            activePitch_=8192;activeMod_=0;
            displayedPitch_.store(activePitch_,std::memory_order_relaxed);
            displayedMod_.store(activeMod_,std::memory_order_relaxed);
            resetPedals();
        }
        if(data1==120 || data1==123) {
            // Input channels are intentionally collapsed for the layered
            // instrument, so these controllers stop every input owner too.
            for(auto& note:externalNotes_) note.store(0,std::memory_order_relaxed);
            uiNotes_.fill(false);
        }
    }
    return true;
}

float Processor::mixCompensation(const Runtime& rt) const noexcept {
    const bool anySolo=std::any_of(layers_.begin(),layers_.end(),[](const auto& l){return l.solo.load();});
    std::array<float,layerCount> weights{};
    float power=0;
    for(int i=0;i<layerCount;++i) {
        if(!rt.engines[i] || layers_[i].mute.load() || (anySolo&&!layers_[i].solo.load()))continue;
        const float weight=std::min(1.f,juce::Decibels::decibelsToGain(layers_[i].gain.load()));
        int group=i;
        for(int j=0;j<i;++j)
            if(layers_[i].patch.load()==layers_[j].patch.load() && layers_[i].transpose.load()==layers_[j].transpose.load())
                {group=j;break;}
        weights[group]+=weight;
    }
    for(auto weight:weights)power+=weight*weight;
    return 1.f/std::sqrt(std::max(1.f,power));
}
void Processor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const bool hostGuard=!hostCallbackActive_.test_and_set(std::memory_order_acquire);
    struct HostCallbackGuard {
        std::atomic_flag& flag;
        bool owns;
        ~HostCallbackGuard(){if(owns)flag.clear(std::memory_order_release);}
    } hostLease{hostCallbackActive_,hostGuard};
    lastHostCallbackMs_.store(juce::Time::getMillisecondCounter(),std::memory_order_relaxed);
    audio.clear();
    Runtime* rt;
    do { rt=published_.load(); hazard_.store(rt); } while (rt!=published_.load());
    if (rt && rt->mediaRecovery) {
        programOutput_.reset();
        keyboardRead_.store(keyboardWrite_.load(std::memory_order_acquire),std::memory_order_release);
        hazard_.store(nullptr);
        midi.clear();
        return;
    }
    if (!rt || audio.getNumChannels()<2) {
        programOutput_.reset();
        outputVuDb_.store(OutputMeter::silenceDbFS,std::memory_order_relaxed);
        outputPeak_.store(0,std::memory_order_relaxed);
        limitingDb_.store(0,std::memory_order_relaxed);
        limitingPeakDb_.store(0,std::memory_order_relaxed);
        outputPeakHold_.store(0,std::memory_order_relaxed);
        resetConsoleLevels();
        hazard_.store(nullptr); midi.clear(); return;
    }
    if (programOutputPreparation_ != rt->preparationEpoch) {
        programOutputPreparation_ = rt->preparationEpoch;
        programOutput_.reset();
    }
    const auto pending = panic_.exchange(0, std::memory_order_acq_rel);
    if (pending) {
        debugMidi_->push({debugFrame_,debugEpoch_.load(),0,0,0,4,1,std::bit_cast<uint64_t>(debugRate_.load())});
        if (pending & (resetAudioOnPanic | resetAudioOnRelease)) {
            rt->reset();
            programOutput_.reset();
        }
        resetPerformance();
        outputVuDb_.store(OutputMeter::silenceDbFS,std::memory_order_relaxed);
        outputPeak_.store(0,std::memory_order_relaxed);
        limitingDb_.store(0,std::memory_order_relaxed);
        limitingPeakDb_.store(0,std::memory_order_relaxed);
        outputPeakHold_.store(0,std::memory_order_relaxed);
        resetConsoleLevels();
        keyboardRead_.store(std::max(keyboardRead_.load(std::memory_order_relaxed),
            panicThrough_.load(std::memory_order_acquire)),std::memory_order_release);
    }
    // Hosts may issue zero-frame callbacks around state/layout changes. Consume
    // Panic, but leave later UI gestures queued for a block that can deliver them.
    if(hostGuard)drainHostParameterWrites(*rt);
    if(audio.getNumSamples()==0) {hazard_.store(nullptr);midi.clear();return;}
    std::array<std::array<EffectSignal,layerRackFamilyCount>,layerCount> layerSignals{};
    std::array<EffectSignal,effectCount> masterSignals{};
    EffectsRouting* pendingRoute=nullptr;
    do {pendingRoute=rt->routePublished.load();rt->routeHazard.store(pendingRoute);}while(pendingRoute!=rt->routePublished.load());
    auto* route=rt->routeActive.load();
    if(pendingRoute&&pendingRoute!=route){
        bool masterChange=!route||pendingRoute->masterOrder!=route->masterOrder||pendingRoute->masterReserved!=route->masterReserved;
        if(!masterChange||(rt->routePresence.getCurrentValue()==0.f&&!rt->routePresence.isSmoothing())){
            route=pendingRoute;rt->routeActive.store(route);
            for(int i=0;i<layerCount;++i)rt->alignment[i].setDelay(route->alignment[i]);
            rt->routePresence.setTargetValue(1.f);
        }else rt->routePresence.setTargetValue(0.f);
    }
    effectsApplying_.store(pendingRoute!=route,std::memory_order_release);
    double bpm=0;
    double ppq=std::numeric_limits<double>::quiet_NaN();
    bool transportPlaying=false;
    if(auto* playhead=getPlayHead())if(const auto position=playhead->getPosition()){
        if(const auto tempo=position->getBpm())bpm=*tempo;
        if(const auto beat=position->getPpqPosition())ppq=*beat;
        transportPlaying=position->getIsPlaying();
    }
    modelAutomationTransportPlaying_.store(transportPlaying,std::memory_order_release);
    for(auto& effect:rt->effects)effect.setChorusPosition(ppq,bpm);
    for(auto& slot:rt->master){slot.chorus.setTempo(bpm);slot.pendingChorusPosition=ppq;}
    effectsHostBpm_.store(bpm);
    std::array<unsigned,512> keys {};
    size_t keyCount=0;
    auto read = keyboardRead_.load(std::memory_order_relaxed);
    const auto write = keyboardWrite_.load(std::memory_order_acquire);
    while (read!=write && keyCount<keys.size()) { keys[keyCount++]=keyboardQueue_[read%keyboardQueue_.size()]; ++read; }
    keyboardRead_.store(read,std::memory_order_release);
    const bool anySolo=std::any_of(layers_.begin(),layers_.end(),[](const auto& l){return l.solo.load();});
    // Preserve the ORIGINAL host call across every scratch/MIDI subdivision.
    // Missing/late/aborted Blue epochs keep the common aligned dry path.
    const auto originalFrames=std::size_t(audio.getNumSamples());
    for(int i=0;i<layerCount;++i){
        const bool eligible=rt->engines[i]&&!layers_[i].mute.load()&&(!anySolo||layers_[i].solo.load());
        rt->effects[i].beginOriginalCallback(originalFrames,eligible);
    }
    // Equal-power compensation for independent layers; identical patch/tuning
    // groups use coherent (linear) summation. Quiet layers consume less headroom.
    rt->layerCompensation.setTargetValue(mixCompensation(*rt));
    float blockReduction=0,blockPeak=0,blockPrePeak=0;
    for (int start=0; start<audio.getNumSamples(); start+=rt->capacity) {
        const int count=std::min(rt->capacity,audio.getNumSamples()-start);
        auto* outL=audio.getWritePointer(0,start); auto* outR=audio.getWritePointer(1,start);
        // Merge input ownership once, before fan-out to layers. Hardware/host
        // display uses atomics, never the locking JUCE keyboard listener path.
        int initialPitch=activePitch_,initialMod=activeMod_;
        auto initialPedals=activePedals_;
        size_t inputCount=0;
        bool inputOverflow=false;
        rt->warbleWriteCounts.fill(0);
        rt->warbleBefore={};
        rt->warbleWriteOverflow=false;
        auto input=[&](int offset,unsigned message,int length,bool fromKeyboard) {
            const auto raw=message;
            auto trace=[&](uint64_t disposition) noexcept {
                debugMidi_->push({debugFrame_+uint64_t(start+offset),debugEpoch_.load(),raw,message,
                    uint64_t(length),disposition,uint64_t(fromKeyboard),std::bit_cast<uint64_t>(debugRate_.load())});
            };
            const auto kind=message&0xf0u,data1=(message>>8)&127u;
            if((message&hostPerformanceFlag)==0&&(kind==0xb0||kind==0xe0))
                hostReadbackPending_.store(true,std::memory_order_release);
            // A UI pedal click is a performance gesture, not an incoming
            // controller move for MIDI Learn. Host/hardware CCs remain learnable.
            if ((message & (uiPedalFlag|hostPerformanceFlag)) == 0 && applyMappedMidi(message, *rt, offset, fromKeyboard)) { trace(1); return; }
            if(kind==0xc0 || kind>=0xf0 || (kind==0xb0 && (data1==0 || data1==32))) {trace(1);return;}
            if(!trackPerformance(message,fromKeyboard)) {trace(2);return;}
            if(inputCount>=rt->inputEvents.size()-4) {inputOverflow=true;trace(3);return;}
            trace(0);
            auto& e=rt->inputEvents[inputCount++];e={};
            e.sampleOffset=uint32_t(offset);e.type=gehenna::adel::EventType::midi1;
            e.midi={uint8_t(kind),uint8_t(data1),uint8_t((message>>16)&127u)};e.midiSize=uint8_t(length);
        };
        if(start==0) {
            for(auto& command:hostPerformanceCommands_)
                if(const auto value=command.exchange(0,std::memory_order_acq_rel))input(0,value,3,false);
            for(size_t k=0;k<keyCount;++k) input(0,keys[k],3,true);
        }
        for(const auto metadata:midi) {
            if(metadata.samplePosition<start || metadata.samplePosition>=start+count) continue;
            if(metadata.numBytes<1 || metadata.numBytes>3) {debugLongMidi_.fetch_add(1,std::memory_order_relaxed);continue;}
            const auto* data=metadata.data;
            input(metadata.samplePosition-start,unsigned(data[0]) | (metadata.numBytes>1?unsigned(data[1])<<8u:0)
                | (metadata.numBytes>2?unsigned(data[2])<<16u:0),metadata.numBytes,false);
        }
        if(inputOverflow||rt->warbleWriteOverflow) {
            rt->reset();resetPerformance();panic();inputCount=0;
            rt->warbleWriteCounts.fill(0);
            initialPitch=8192;initialMod=0;initialPedals.fill(0);
        }
        for (int i=0;i<layerCount;++i) {
            auto& engine=rt->engines[i];
            const float polarity=layers_[i].polarityInverted.load(std::memory_order_relaxed)?-1.f:1.f;
            rt->polaritySign[i].setTargetValue(polarity);
            const bool audible=engine && !layers_[i].mute.load() && (!anySolo || layers_[i].solo.load());
            if (!audible) {
                if (rt->wasAudible[i] && engine) { engine->reset(); rt->effects[i].reset(); rt->alignment[i].reset();rt->noteTargets[i].fill(-1); }
                rt->wasAudible[i]=false;rt->controllersReady[i]=false;
                rt->leftGain[i].setCurrentAndTargetValue(0);rt->rightGain[i].setCurrentAndTargetValue(0);
                rt->polaritySign[i].setCurrentAndTargetValue(polarity);continue;
            }
            rt->wasAudible[i]=true;
            size_t eventCount=0;
            const int transpose=layers_[i].transpose.load();
            bool overflow=false;
            auto& targets=rt->noteTargets[i];
            const bool pairTransposedNotes=rt->hostTransposeUsed[i].load(std::memory_order_relaxed);
            auto appendEvent=[&](int offset,unsigned kind,unsigned data1,unsigned data2,int length) {
                if (eventCount>=rt->events.size()) { overflow=true; return; }
                auto& e=rt->events[eventCount++];e={};
                e.sampleOffset=(uint32_t)offset; e.type=gehenna::adel::EventType::midi1;
                e.midi={(uint8_t)kind,(uint8_t)data1,(uint8_t)data2}; e.midiSize=(uint8_t)length;
            };
            auto append=[&](int offset,unsigned status,unsigned data1,unsigned data2,int length) {
                const auto kind=status&0xf0u;
                if (kind==0xc0 || kind==0xf0 || (kind==0xb0 && (data1==0 || data1==32))) return;
                if(kind==0xb0&&(data1==120||data1==123))targets.fill(-1);
                if (kind==0x80 || kind==0x90 || kind==0xa0) {
                    const bool attack=kind==0x90&&data2!=0;
                    const bool release=kind==0x80||(kind==0x90&&data2==0);
                    auto& recorded=targets[data1];
                    int note=int(data1)+transpose;
                    if(attack) {
                        if(pairTransposedNotes&&recorded>=0&&recorded!=note) {
                            const auto previous=std::exchange(recorded,int16_t(-1));
                            if(std::find(targets.begin(),targets.end(),previous)==targets.end())
                                appendEvent(offset,0x80u,unsigned(previous),0,3);
                        }
                        recorded=note>=0&&note<=127?int16_t(note):int16_t(-2);
                    } else if(release) {
                        const auto previous=std::exchange(recorded,int16_t(-1));
                        if(pairTransposedNotes) {
                            if(previous<0||std::find(targets.begin(),targets.end(),previous)!=targets.end())return;
                            note=previous;
                        }
                    } else if(pairTransposedNotes&&recorded!=-1)note=recorded;
                    if(note<0||note>127)return;
                    data1=unsigned(note);
                }
                if (kind == 0x90 && data2 != 0)
                    data2 = applyVelocityCurve(static_cast<std::uint8_t>(data2),
                                               layers_[i].velocityCurve.load(std::memory_order_relaxed));
                appendEvent(offset,kind,data1,data2,length);
            };
            if(!rt->controllersReady[i]) {
                append(0,0xe0,unsigned(initialPitch&127),unsigned(initialPitch>>7),3);
                append(0,0xb0,1,unsigned(initialMod),3);
                append(0,0xb0,64,unsigned(initialPedals[0]),3);
                append(0,0xb0,66,unsigned(initialPedals[1]),3);
                rt->controllersReady[i]=true;
            }
            for(size_t k=0;k<inputCount;++k) {
                const auto& e=rt->inputEvents[k];
                append(int(e.sampleOffset),e.midi[0],e.midi[1],e.midi[2],e.midiSize);
            }
            if (overflow) {
                engine->reset();rt->effects[i].reset();rt->controllersReady[i]=false;targets.fill(-1);eventCount=0;
            }
            PatchShape shaping;
            for(size_t c=0;c<patchControlCount;++c)shaping.values[c]=rt->shapes[i][c].load(std::memory_order_relaxed);
            engine->setPatchShape(shaping);
            auto* left=rt->scratch.getWritePointer(0); auto* right=rt->scratch.getWritePointer(1);
            std::span<float> leftSpan(left,(size_t)count),rightSpan(right,(size_t)count);
            engine->render(leftSpan,rightSpan,std::span(rt->events).first(eventCount));
            rt->alignment[i].process(left,right,count);
            // Fixed reference trims precede all FX. Never chase live note
            // loudness: velocity, envelopes, rests and releases stay intact.
            for(int s=0;s<count;++s) {
                left[s]=(std::isfinite(left[s])?left[s]:0)*rt->trims[i];
                right[s]=(std::isfinite(right[s])?right[s]:0)*rt->trims[i];
            }
            std::array<float,layerRackFamilyCount> amounts; for(int e=0;e<4;++e) amounts[e]=layers_[i].effects[e].load();
            amounts[4]=layers_[i].tapeWarbleAmount.load();amounts[5]=layers_[i].octaverAmount.load();
            auto rack=layerEffectsState(i);
            const auto parameterWrites=std::span(rt->warbleWrites[i]).first(route?rt->warbleWriteCounts[i]:0);
            if(!parameterWrites.empty()) {
                // Start each edited control at the value preceding its first
                // queued event. The atomics already hold the final values.
                for(int control=warbleSpeedControl;control<=warbleToleranceControl;++control) {
                    if(const auto before=rt->warbleBefore[i][control-warbleSpeedControl]) {
                        rack.values[control]=std::bit_cast<float>(std::uint32_t(*before));
                        rack.warbleWrites(control)=std::uint32_t(*before>>32);
                    }
                }
            }
            if(!route){rack=LayerEffectsState{};for(int f=0;f<layerRackFamilyCount;++f){rack.values[layerRackOffsets[f]+1]=1;amounts[f]=0;}}
            if(route){
                if(route->modelAutomationPrepared) {
                    unsigned activate=0;
                    for(int f=0;f<layerRackFamilyCount;++f) {
                        const int model=rack.model(f);
                        if(!layerEffectModelAvailable(f,model)) {
                            const int offset=layerRackOffsets[f];
                            rack.values[offset]=0.f;
                            rack.values[offset+1]=1.f;
                            amounts[f]=0.f;
                        } else if(rack.deferred(f)&&model!=0&&amounts[f]>0.f&&!rack.bypass(f))
                            activate|=1u<<f;
                    }
                    if(activate!=0) {
                        rack.starterDeferred&=~activate;
                        const auto index=size_t(i);
                        if(rt->layerIdentities[index]==layerIdentity(i)) {
                            if(activate&(1u<<4)) {
                                layers_[i].tapeWarbleLatencyReserved.store(true);
                                if(rack.model(4)==1)layers_[i].blueLatencyReserved.store(true);
                            }
                            layers_[i].starterDeferred.fetch_and(~activate,std::memory_order_release);
                        }
                    }
                } else rack.starterDeferred|=route->layers[i].starterDeferred;
                if(rack.starterDeferred){
                    rack.hideDeferredModels();
                    for(int f=3;f<layerRackFamilyCount;++f)if(rack.deferred(f))amounts[f]=0.f;
                }
                const bool admitted=!route->bypassedFallback&&rt->effects[i].rackReady(rack)
                    &&(rack.model(1)!=2||route->layers[i].latencyReserved)
                    &&(rack.model(4)==0||route->layers[i].tapeWarbleLatencyReserved)
                    &&(rack.model(4)!=1||route->layers[i].blueLatencyReserved);
                for(int f=0;f<layerRackFamilyCount;++f){if(!admitted&&rack.model(f)!=route->layers[i].model(f))amounts[f]=rt->audibleLayerAmounts[i][f];else rt->audibleLayerAmounts[i][f]=amounts[f];
                    if(!admitted)rack.values[layerRackOffsets[f]]=route->layers[i].values[layerRackOffsets[f]];
                    if(!route->modelAutomationPrepared&&route->layerUnavailable[i][f]){rack.values[layerRackOffsets[f]+1]=1;amounts[f]=0;}}
                rack.order=route->layers[i].order;rack.latencyReserved=route->layers[i].latencyReserved;
                rack.tapeWarbleLatencyReserved=route->layers[i].tapeWarbleLatencyReserved;
                rack.blueLatencyReserved=route->layers[i].blueLatencyReserved;}
            rt->effects[i].processRack(leftSpan,rightSpan,amounts,rack,bpm,parameterWrites);
            for(int f=0;f<layerRackFamilyCount;++f)
                layerSignals[i][f].merge(rt->effects[i].layerSignals()[f]);
            const auto gain=juce::Decibels::decibelsToGain(layers_[i].gain.load());
            const auto pan=layers_[i].pan.load();
            const float targetL=gain*std::sqrt(1.0f-std::max(0.0f,pan));
            const float targetR=gain*std::sqrt(1.0f+std::min(0.0f,pan));
            rt->leftGain[i].setTargetValue(targetL);rt->rightGain[i].setTargetValue(targetR);
            // Retain the exact legacy expression without a per-sample sign multiply for Normal.
            if(!rt->polaritySign[i].isSmoothing()&&rt->polaritySign[i].getCurrentValue()==1.f) {
                for(int s=0;s<count;++s) {
                    outL[s]+=left[s]*rt->leftGain[i].getNextValue();
                    outR[s]+=right[s]*rt->rightGain[i].getNextValue();
                }
            } else for (int s=0;s<count;++s) {
                const auto sign=rt->polaritySign[i].getNextValue();
                outL[s]+=(left[s]*rt->leftGain[i].getNextValue())*sign;
                outR[s]+=(right[s]*rt->rightGain[i].getNextValue())*sign;
            }
        }
        for(int s=0;s<count;++s) {const auto gain=rt->layerCompensation.getNextValue();outL[s]*=gain;outR[s]*=gain;}
        unsigned masterDelay=0;if(route)for(const bool reserved:route->masterReserved)masterDelay+=reserved?unsigned(mitfx::FetCompressor::latencySamples(effectsRate_.load())):0;
        if(masterDelay!=rt->masterDryFrames){rt->masterDryFrames=masterDelay;rt->masterDryPosition=rt->masterDryValid=0;}
        auto* dryMasterL=rt->masterDryScratch.getWritePointer(0);auto* dryMasterR=rt->masterDryScratch.getWritePointer(1);
        for(int n=0;n<count;++n){
            if(masterDelay==0){dryMasterL[n]=outL[n];dryMasterR[n]=outR[n];}
            else {const auto pos=rt->masterDryPosition;dryMasterL[n]=rt->masterDryValid<masterDelay?0.f:rt->masterDryDelay[0][pos];dryMasterR[n]=rt->masterDryValid<masterDelay?0.f:rt->masterDryDelay[1][pos];
                rt->masterDryDelay[0][pos]=outL[n];rt->masterDryDelay[1][pos]=outR[n];if(rt->masterDryValid<masterDelay)++rt->masterDryValid;if(++rt->masterDryPosition==masterDelay)rt->masterDryPosition=0;}
        }
        const auto order=route?route->masterOrder:std::array<int,4>{0,1,2,3};
        for(const int e:order){auto amount=masterAmount(e);auto state=masterEffectsState(e);int type=masterEffect(e);
            if(!route||!masterEffectAvailable(type))type=off;
            if(route){state.latencyReserved=route->masterReserved[e];
                const bool ready=masterEffectModelAvailable(type)&&(type!=longHall||rt->master[e].hallPrepared.load(std::memory_order_acquire))&&(type!=fetCompressor||(rt->master[e].fetPrepared&&state.latencyReserved));
                if(!ready)type=rt->master[e].audibleType>=0?rt->master[e].audibleType:route->masterTypes[e];
                if(route->bypassedFallback)type=off;}
            if(route&&type!=masterEffect(e))amount=rt->audibleMasterAmounts[e];else rt->audibleMasterAmounts[e]=amount;
            rt->master[e].process(outL,outR,count,type,amount,shimmerParameters(masterShimmerControls(e),amount),state);
            masterSignals[e].merge(rt->master[e].signal);
            masterAudibleTypes_[e].store(rt->master[e].audibleType,std::memory_order_relaxed);
            masterFetReduction_[e].store(type==fetCompressor?float(rt->master[e].fet.gainReductionDb()):0.f,std::memory_order_relaxed);
            for(int ch=0;ch<2;++ch)masterFetChannelReduction_[e][ch].store(type==fetCompressor?float(rt->master[e].fet.channelReductionDb()[ch]):0.f,std::memory_order_relaxed);
        }
        for(int n=0;n<count;++n){const float wet=rt->routePresence.getNextValue();if(wet!=1.f){outL[n]=dryMasterL[n]+wet*(outL[n]-dryMasterL[n]);outR[n]=dryMasterR[n]+wet*(outR[n]-dryMasterR[n]);}}
        const float target=masterOutputGain();
        rt->outputGain.setTargetValue(target);
        float chunkPrePeak=0;
        for(int s=0;s<count;++s) {
            const auto gain=rt->outputGain.getNextValue();
            outL[s]=std::isfinite(outL[s]) ? outL[s]*gain : 0;
            outR[s]=std::isfinite(outR[s]) ? outR[s]*gain : 0;
            chunkPrePeak=std::max({chunkPrePeak,std::abs(outL[s]),std::abs(outR[s])});
        }
        rt->protection.process(outL,outR,count,outputLimiterEnabled(),outputLimiterThresholdDb());
        // A control-thread commit can change the live controls while this
        // runtime is still rendering. Only emit its PCM if its epoch matches.
        const auto requested=programAudioEpoch_.load();
        programOutput_.process(outL,outR,count,requested,rt->programAudioEpoch,rt->programFadeFrames);
        rt->meter.process(std::span<const float>(outL,size_t(count)),std::span<const float>(outR,size_t(count)));
        outputVuDb_.store(rt->meter.dbFS(),std::memory_order_relaxed);
        for(size_t channel=0;channel<2;++channel) {
            outputAverageDb_[channel].store(rt->meter.channelDbFS(int(channel), consoleSilenceDbFS),std::memory_order_relaxed);
            outputRmsDb_[channel].store(rt->meter.channelRmsDbFS(int(channel), consoleSilenceDbFS),std::memory_order_relaxed);
            const auto peak=rt->meter.samplePeak(int(channel));
            blockPeak=std::max(blockPeak,peak);
            auto previous=outputChannelPeakHold_[channel].load(std::memory_order_relaxed);
            while(previous<peak && !outputChannelPeakHold_[channel].compare_exchange_weak(previous,peak,std::memory_order_relaxed)) {}
        }
        if (requested == rt->programAudioEpoch) {
            blockPrePeak=std::max(blockPrePeak,chunkPrePeak);
            liveReductionDb_.store(rt->protection.liveReductionDb(),std::memory_order_relaxed);
            blockReduction=std::max(blockReduction,rt->protection.reductionDb());
        } else liveReductionDb_.store(0.f,std::memory_order_relaxed);
    }
    limitingDb_.store(blockReduction,std::memory_order_relaxed);
    auto previousPre=preProtectionPeakHold_.load(std::memory_order_relaxed);
    while(previousPre<blockPrePeak && !preProtectionPeakHold_.compare_exchange_weak(previousPre,blockPrePeak,std::memory_order_relaxed)) {}
    outputPeak_.store(blockPeak,std::memory_order_relaxed);
    auto displayedPeak=outputPeakHold_.load(std::memory_order_relaxed);
    while(displayedPeak<blockPeak
        && !outputPeakHold_.compare_exchange_weak(displayedPeak,blockPeak,std::memory_order_relaxed)) {}
    auto displayedReduction=limitingPeakDb_.load(std::memory_order_relaxed);
    while(displayedReduction<blockReduction
        && !limitingPeakDb_.compare_exchange_weak(displayedReduction,blockReduction,std::memory_order_relaxed)) {}
    debugAudio_->push({debugFrame_,debugEpoch_.load(),uint64_t(audio.getNumSamples()),
        std::bit_cast<uint32_t>(blockPrePeak),std::bit_cast<uint32_t>(blockPeak),
        std::bit_cast<uint32_t>(liveReductionDb_.load()),std::bit_cast<uint32_t>(blockReduction),
        std::bit_cast<uint64_t>(debugRate_.load())});
    debugFrame_+=uint64_t(audio.getNumSamples());
    // Each normal epoch must consume the complete original declaration.
    // Backend closes/recovers rejected or interrupted epochs without inventing
    // an extra native call for their remainder.
    for(auto& effect:rt->effects)effect.endOriginalCallback();
    const auto callback=++effectSignalCallback_;
    const bool resetSignals=(pending&(resetAudioOnPanic|resetAudioOnRelease))!=0;
    for(int layer=0;layer<layerCount;++layer)
        for(int family=0;family<layerRackFamilyCount;++family)
            layerSignalMeters_[layer][family].publish(layerSignals[layer][family],rt->effectSignalId,callback,debugFrame_,resetSignals);
    for(int slot=0;slot<effectCount;++slot)
        masterSignalMeters_[slot].publish(masterSignals[slot],rt->effectSignalId,callback,debugFrame_,resetSignals);
    rt->routeHazard.store(nullptr);
    hazard_.store(nullptr);
    midi.clear();
}
void Processor::EffectSignalMeter::publish(const EffectSignal& signal,uint32_t runtime,uint32_t callback,uint64_t frame,bool reset) noexcept {
    const auto nextModel=signal.active?signal.model:-1;
    const auto previousModel=model.load(std::memory_order_relaxed);
    const bool changed=reset||nextModel!=previousModel||runtime!=runtimeId.load(std::memory_order_relaxed);
    if(nextModel<0&&!changed)return;

    sequence.fetch_add(1,std::memory_order_acq_rel);
    if(changed) {
        generation.store(callback,std::memory_order_relaxed);
        overloadSerial.store(0,std::memory_order_relaxed);
        overload.store(EffectOverload{},std::memory_order_relaxed);
        overloadEndFrame.store(0,std::memory_order_relaxed);
        runtimeId.store(runtime,std::memory_order_relaxed);
        model.store(nextModel,std::memory_order_relaxed);
    }
    if(signal.overloadCount!=0) {
        overloadSerial.store(overloadSerial.load(std::memory_order_relaxed)+signal.overloadCount,std::memory_order_relaxed);
        overload.store(signal.overload,std::memory_order_relaxed);
        overloadEndFrame.store(frame,std::memory_order_relaxed);
    }
    inputPeak.store(signal.inputPeak,std::memory_order_relaxed);
    outputPeak.store(signal.outputPeak,std::memory_order_relaxed);
    callbackSerial.store(callback,std::memory_order_relaxed);
    callbackEndFrame.store(frame,std::memory_order_relaxed);
    sequence.fetch_add(1,std::memory_order_release);
}
EffectSignalSnapshot Processor::EffectSignalMeter::read(uint32_t runtime,double sampleRate) const noexcept {
    for(int attempt=0;attempt<3;++attempt) {
        const auto before=sequence.load(std::memory_order_acquire);
        if(before&1u)continue;
        const auto publishedRuntime=runtimeId.load(std::memory_order_relaxed);
        EffectSignalSnapshot result;
        result.model=model.load(std::memory_order_relaxed);
        result.active=result.model>=0;
        result.generation=generation.load(std::memory_order_relaxed);
        result.callbackSerial=callbackSerial.load(std::memory_order_relaxed);
        result.overloadSerial=overloadSerial.load(std::memory_order_relaxed);
        result.overload=overload.load(std::memory_order_relaxed);
        result.inputPeak=inputPeak.load(std::memory_order_relaxed);
        result.outputPeak=outputPeak.load(std::memory_order_relaxed);
        const auto frame=callbackEndFrame.load(std::memory_order_relaxed);
        const auto eventFrame=overloadEndFrame.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if(before!=sequence.load(std::memory_order_relaxed))continue;
        if(runtime!=publishedRuntime)return {};
        if(eventFrame!=0)result.overloadAgeSeconds=float(double(frame-eventFrame)/sampleRate);
        return result;
    }
    EffectSignalSnapshot unavailable;
    unavailable.valid=false;
    return unavailable;
}
EffectSignalSnapshot Processor::effectSignalForLayer(int layer,int family) const noexcept {
    if(!validLayer(layer)||!juce::isPositiveAndBelow(family,layerRackFamilyCount)
        ||!debugPrepared_.load(std::memory_order_relaxed))return {};
    const auto& controls=layers_[layer];
    const auto offset=layerRackOffsets[family];
    if(controls.patch.load()<0||controls.rack[offset+1].load()!=0.f)return {};
    const auto result=layerSignalMeters_[layer][family].read(effectSignalRuntime_.load(std::memory_order_acquire),effectsRate_.load());
    if(result.valid&&int(controls.rack[offset].load())!=result.model)return {};
    return result;
}
EffectSignalSnapshot Processor::effectSignalForMaster(int slot) const noexcept {
    if(!validEffect(slot)||!debugPrepared_.load(std::memory_order_relaxed))return {};
    if(masterRack_[slot][0].load()!=0.f||masterAmount(slot)<=0.f)return {};
    const auto result=masterSignalMeters_[slot].read(effectSignalRuntime_.load(std::memory_order_acquire),effectsRate_.load());
    if(result.valid&&masterEffect(slot)!=result.model)return {};
    return result;
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
juce::String Processor::libraryStatus() const { std::lock_guard lock(controlMutex_); return library_.status(); }
bool Processor::loadMediaFolder(const juce::File& folder) {
    std::unique_lock lock(controlMutex_);
    if (library_.generatedMode()) return false;
    const auto ok=library_.load(std::filesystem::path(folder.getFullPathName().toWideCharPointer()));
    presets_->navigator.invalidate();
    presets_->epoch.fetch_add(1, std::memory_order_release);
    rebuildLocked();lock.unlock();notifyPublishedLatency();return ok;
}
bool Processor::libraryWorkInProgress() const
{
    return libraryWorker_.valid()
        && libraryWorker_.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

juce::Result Processor::selectPreparedLibrary(const juce::File& folder, std::atomic<int>* progress)
{
    if (progress != nullptr) progress->store(0, std::memory_order_relaxed);
    const auto path = folder.getFullPathName();
    if (!folder.isDirectory() || folder.getFileName().containsIgnoreCase(".incoming-")
        || path != path.trim() || path.containsAnyOf("\r\n"))
        return juce::Result::fail("Choose an existing prepared sound library.");

    const auto registration = librarySelectionFile();
    const auto profile = registration.getParentDirectory();
    if (profile.createDirectory().failed())
        return juce::Result::fail("QnD could not open its library settings folder.");
    const LibrarySelectionLock lock(profile.getChildFile(".qnd-setup.lock"));
    if (!lock.acquired)
        return juce::Result::fail("QnD could not lock its library settings. Close Setup and try again.");

    const auto problem = BackendLibrary::preparedSelectionProblem(std::filesystem::u8path(path.toStdString()), progress);
    if (!problem.empty()) return juce::Result::fail(juce::String::fromUTF8(problem.c_str()));
    if (!registration.isSymbolicLink() && registration.loadFileAsString().trim() == path) {
        if (progress != nullptr) progress->store(100, std::memory_order_relaxed);
        return juce::Result::ok();
    }

    juce::TemporaryFile staged(registration, juce::TemporaryFile::useHiddenFile);
    const auto stagedFile = staged.getFile();
    {
        const auto content = path + "\n";
        auto output = stagedFile.createOutputStream();
        if (output == nullptr || !output->write(content.toRawUTF8(), content.getNumBytesAsUTF8()))
            return juce::Result::fail("QnD could not save the library selection.");
        output->flush();
        if (output->getStatus().failed()) return juce::Result::fail("QnD could not save the library selection.");
    }
#if JUCE_WINDOWS
    if (MoveFileExW(stagedFile.getFullPathName().toWideCharPointer(), registration.getFullPathName().toWideCharPointer(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0)
        return juce::Result::fail("QnD could not save the library selection.");
#else
    std::error_code error;
    std::filesystem::rename(std::filesystem::u8path(stagedFile.getFullPathName().toStdString()),
                            std::filesystem::u8path(registration.getFullPathName().toStdString()), error);
    if (error) return juce::Result::fail("QnD could not save the library selection.");
#endif
    if (progress != nullptr) progress->store(100, std::memory_order_relaxed);
    return juce::Result::ok();
}
juce::File Processor::activeMediaFolder() const {
    std::lock_guard lock(controlMutex_);
    const auto folder = juce::String(library_.mediaFolder());
    return folder.isEmpty() ? juce::File{} : juce::File(folder);
}
Processor::LayerView Processor::layer(int i) const {
    LayerView v; if(!validLayer(i)) return v;
    const auto& l=layers_[i]; v.patch=l.patch.load(); v.gain=l.gain.load(); v.pan=l.pan.load();
    v.velocityCurve=l.velocityCurve.load(); v.transpose=l.transpose.load();v.tapeWarbleAmount=l.tapeWarbleAmount.load();v.octaverAmount=l.octaverAmount.load();v.legacyPitchControls=l.legacyPitchControls.load();
    v.mute=l.mute.load(); v.solo=l.solo.load();v.polarityInverted=l.polarityInverted.load(); for(int e=0;e<4;++e) v.effects[e]=l.effects[e].load();
    for(size_t c=0;c<patchControlCount;++c)v.shape.values[c]=l.shape[c].load();v.rack=layerEffectsState(i);v.rackInitialized=l.rackInitialized.load();return v;
}
uint64_t Processor::layerIdentity(int i) const noexcept {
    return validLayer(i)?layerIdentities_[size_t(i)].load(std::memory_order_acquire):0;
}
int Processor::findLayerIdentity(uint64_t identity) const noexcept {
    if(identity==0)return -1;
    for(int i=0;i<layerCount;++i)if(layerIdentity(i)==identity)return i;
    return -1;
}
void Processor::storeLayer(int i,const LayerView& v) {
    auto& l=layers_[i]; l.patch.store(v.patch); l.gain.store(v.gain); l.pan.store(v.pan);
    l.velocityCurve.store(boundedVelocityResponse(v.velocityCurve)); l.transpose.store(v.transpose);l.tapeWarbleAmount.store(bounded(v.tapeWarbleAmount,0,1));l.octaverAmount.store(bounded(v.octaverAmount,0,1));l.legacyPitchControls.store(v.legacyPitchControls);
    l.mute.store(v.mute); l.solo.store(v.solo);l.polarityInverted.store(v.polarityInverted); for(int e=0;e<4;++e) l.effects[e].store(v.effects[e]);
    for(size_t c=0;c<patchControlCount;++c)l.shape[c].store(v.shape.values[c]);
    for(int c=0;c<warbleSpeedControl;++c)l.rack[c].store(v.rack.values[c]);
    for(int c=octaverModelControl;c<layerRackControlCount;++c)l.rack[c].store(v.rack.values[c]);
    l.setWarbleParameter(warbleSpeedControl,v.rack.values[warbleSpeedControl],false);
    l.setWarbleParameter(warbleToleranceControl,v.rack.values[warbleToleranceControl],false);
    l.rackOrder.store(packLayerRackOrder(v.rack.order));l.latencyReserved.store(v.rack.latencyReserved);
    l.tapeWarbleLatencyReserved.store(v.rack.tapeWarbleLatencyReserved);l.blueLatencyReserved.store(v.rack.blueLatencyReserved);l.rackInitialized.store(v.rackInitialized);
    l.starterDeferred.store(v.rack.starterDeferred,std::memory_order_release);
}
bool Processor::assignPatch(int slot,int patch) {
    std::unique_lock lock(controlMutex_);
    if(!validLayer(slot)||patch<0||patch>=(int)patches().size()||!patches()[(size_t)patch].available) return false;
    const int previous=layers_[slot].patch.load();
    if(previous<0)storeLayer(slot,withStarterRack(layer(slot),patch));
    if(previous!=patch) {
        layerIdentities_[size_t(slot)].store(nextLayerIdentity_++,std::memory_order_release);
        for(auto& value:layers_[slot].shape)value.store(0);
        layers_[slot].velocityCurve.store(0);
    }
    layers_[slot].patch.store(patch);rebuildLocked();lock.unlock();notifyPublishedLatency();return true;
}
void Processor::clearLayer(int i) { if(validLayer(i)) { {std::lock_guard lock(controlMutex_);storeLayer(i,LayerView{});layerIdentities_[size_t(i)].store(nextLayerIdentity_++,std::memory_order_release);rebuildLocked();}notifyPublishedLatency(); } }
void Processor::moveLayer(int from,int to) {
    if(!validLayer(from)||!validLayer(to)||from==to) return;
    std::unique_lock lock(controlMutex_); const auto moving=layer(from);const auto identity=layerIdentity(from);
    if(from<to) for(int i=from;i<to;++i) {storeLayer(i,layer(i+1));layerIdentities_[size_t(i)].store(layerIdentity(i+1),std::memory_order_release);}
    else for(int i=from;i>to;--i) {storeLayer(i,layer(i-1));layerIdentities_[size_t(i)].store(layerIdentity(i-1),std::memory_order_release);}
    storeLayer(to,moving);layerIdentities_[size_t(to)].store(identity,std::memory_order_release); rebuildLocked();
    lock.unlock();notifyPublishedLatency();
}
void Processor::setLayerGain(int i,float v) { if(validLayer(i)){layers_[i].gain.store(bounded(v,-60,6));++revision;} }
void Processor::setLayerPan(int i,float v) { if(validLayer(i)){layers_[i].pan.store(bounded(v,-1,1));++revision;} }
void Processor::setLayerTranspose(int i,int v) { if(validLayer(i)){layers_[i].transpose.store(std::clamp(v,-layerTransposeLimit,layerTransposeLimit));panic();++revision;} }
void Processor::setLayerVelocityCurve(int i,float v) {
    if(validLayer(i)){layers_[i].velocityCurve.store(boundedVelocityResponse(v));++revision;}
}
void Processor::setLayerMute(int i,bool v) { if(validLayer(i)){layers_[i].mute.store(v);++revision;} }
void Processor::setLayerSolo(int i,bool v) { if(validLayer(i)){layers_[i].solo.store(v);++revision;} }
void Processor::setLayerPolarity(int i,bool inverted) { if(validLayer(i)){layers_[i].polarityInverted.store(inverted,std::memory_order_relaxed);++revision;} }
void Processor::setLayerEffect(int i,int e,float v) {
    if(!validLayer(i)||e<0||e>=layerRackFamilyCount)return;
    writeLayerEffectAmount(i,e,bounded(v,0,1));
    ++revision;
}
PatchControlProfile Processor::patchControlProfile(int i) const {
    std::lock_guard lock(controlMutex_);
    if(validLayer(i)&&current_&&current_->engines[i])return current_->engines[i]->patchControlProfile();
    return {};
}
void Processor::setPatchControl(int i,int control,float value) {
    if(!validLayer(i)||control<0||control>=int(patchControlCount)||!std::isfinite(value))return;
    std::lock_guard lock(controlMutex_);
    if(current_&&writePatchShape(*current_,i,size_t(control),value,false))++revision;
}
void Processor::resetPatchControls(int i) {
    if(!validLayer(i))return;
    std::lock_guard lock(controlMutex_);for(auto& value:layers_[i].shape)value.store(0);
    if(current_)for(auto& value:current_->shapes[i])value.store(0);++revision;
}
void Processor::setMasterEffect(int i,int v) {
    if(!validEffect(i))return;v=std::clamp(v,0,masterEffectMaximum);
    if(!masterEffectModelAvailable(v))return;
    const int previous=masterTypes_[i].load();
    if(v==boundedShimmer&&!shimmerInitialized_[i].exchange(true))masterAmounts_[i].store(.4472136f);
    if(v==longHall||v==fetCompressor){const unsigned flag=v==longHall?1u:2u;if(!(masterRackInitialized_[i].fetch_or(flag)&flag))masterAmounts_[i].store(v==longHall?.45f:1.f);}
    if(masterEqualizerMode(v)!=0&&!(masterRackInitialized_[i].fetch_or(masterEqInitialized)&masterEqInitialized))
        masterAmounts_[i].store(1.f);
    if(v==fetCompressor)masterLatencyReserved_[i].store(true);
    masterTypes_[i].store(v);++revision;
    if(v>boundedShimmer||previous>boundedShimmer)effectsDirty_.store(true,std::memory_order_release);
}
int Processor::masterEffect(int i) const { return validEffect(i)?masterTypes_[i].load():0; }
void Processor::setMasterAmount(int i,float v) { if(validEffect(i)){masterAmounts_[i].store(bounded(v,0,1));++revision;} }
float Processor::masterAmount(int i) const { return validEffect(i)?masterAmounts_[i].load():0; }
std::array<float,shimmerControlCount> Processor::masterShimmerControls(int i) const noexcept {
    auto values=shimmerDefaults();if(validEffect(i))for(int c=0;c<shimmerControlCount;++c)values[size_t(c)]=masterShimmer_[i][c].load(std::memory_order_relaxed);
    return values;
}
void Processor::setMasterShimmerControl(int i,int control,float value) noexcept {
    if(!validEffect(i)||control<0||control>=shimmerControlCount||!std::isfinite(value))return;
    value=std::clamp(value,shimmerMinimum[size_t(control)],shimmerMaximum[size_t(control)]);
    if(control==shimmerCharacter){
        const int voice=std::clamp(int(std::lround(value)),0,2);
        if(voice==int(masterShimmer_[i][shimmerCharacter].load()))return;
        const auto values=shimmerDefaults(voice);
        for(int c=1;c<shimmerControlCount;++c)if(c!=shimmerReturn)masterShimmer_[i][c].store(values[size_t(c)],std::memory_order_relaxed);
        masterShimmer_[i][0].store(float(voice),std::memory_order_release);
    }else masterShimmer_[i][control].store(value,std::memory_order_relaxed);
    ++revision;
}
void Processor::resetMasterShimmerCharacter(int i) noexcept {
    if(!validEffect(i))return;
    const auto values=shimmerDefaults(int(masterShimmer_[i][shimmerCharacter].load()));
    for(int c=1;c<shimmerControlCount;++c)if(c!=shimmerReturn)masterShimmer_[i][c].store(values[size_t(c)],std::memory_order_relaxed);
    ++revision;
}
bool Processor::setMasterEffectForProgram(uint64_t generation,int slot,int type) {
    std::lock_guard lock(controlMutex_);
    if(generation!=programGeneration()||!validEffect(slot)||type<off||type>masterEffectMaximum||!masterEffectModelAvailable(type))return false;
    setMasterEffect(slot,type);return true;
}
bool Processor::setMasterShimmerControlForProgram(uint64_t generation,int slot,int control,float value) {
    std::lock_guard lock(controlMutex_);
    if(generation!=programGeneration()||!validEffect(slot)||masterEffect(slot)!=boundedShimmer
        ||control<0||control>=shimmerControlCount||!std::isfinite(value))return false;
    if(control==shimmerPitch&&int(masterShimmer_[slot][shimmerCharacter].load())!=1)return false;
    setMasterShimmerControl(slot,control,value);return true;
}
bool Processor::resetMasterShimmerCharacterForProgram(uint64_t generation,int slot) {
    std::lock_guard lock(controlMutex_);
    if(generation!=programGeneration()||!validEffect(slot)||masterEffect(slot)!=boundedShimmer)return false;
    resetMasterShimmerCharacter(slot);return true;
}
void Processor::updateMasterTrim(float value, bool amp) noexcept {
    constexpr uint64_t wordMask=0xffffffffull;
    const unsigned shift=amp?32u:0u;
    const uint64_t mask=wordMask<<shift;
    const uint64_t bits=uint64_t(std::bit_cast<uint32_t>(value))<<shift;
    auto previous=masterTrim_.load(std::memory_order_relaxed);
    while (!masterTrim_.compare_exchange_weak(previous,(previous&~mask)|bits,
                                               std::memory_order_relaxed)) {}
}
void Processor::setMasterGain(float v) {
    updateMasterTrim(bounded(v,masterGainMinimumDb,masterGainMaximumDb),false);
    ++revision;
}
float Processor::masterGain() const {
    return std::bit_cast<float>(uint32_t(masterTrim_.load(std::memory_order_relaxed)));
}
void Processor::setMasterAmp(float v) {
    updateMasterTrim(bounded(v,0.f,masterAmpMaximumDb),true);
    ++revision;
}
float Processor::masterAmp() const {
    return std::bit_cast<float>(uint32_t(masterTrim_.load(std::memory_order_relaxed)>>32));
}
float Processor::masterOutputGain() const noexcept {
    const auto trim=masterTrim_.load(std::memory_order_relaxed);
    const auto volume=std::bit_cast<float>(uint32_t(trim));
    const auto amp=std::bit_cast<float>(uint32_t(trim>>32));
    return volume<=masterGainMinimumDb?0.f:juce::Decibels::decibelsToGain(volume+amp,-180.f);
}
void Processor::setOutputLimiterEnabled(bool enabled) {outputLimiterEnabled_.store(enabled,std::memory_order_relaxed);++revision;}
void Processor::setOutputLimiterThresholdDb(float value) {
    if(!std::isfinite(value)||value< -24.f||value> -2.f)return;
    outputLimiterThresholdDb_.store(value,std::memory_order_relaxed);++revision;
}
float Processor::masterGainMidiMaximumDb() const noexcept {
    const int mapping=midiMappings_[size_t(midiTargetMasterGain())].load(std::memory_order_acquire);
    if(mapping<0 || (mapping&masterMidiVolumeFlag)) return 0.f;
    return (mapping&masterMidiExtendedFlag)?masterGainMaximumDb:6.f;
}
juce::String Processor::programName() const { std::lock_guard lock(controlMutex_); return name_; }
juce::String Processor::programPlayingNote() const
{
    std::lock_guard lock(controlMutex_);
    const auto& navigator = presets_->navigator;
    if (programPlayingNote_.isNotEmpty() || navigator.activeBank() == presets::Bank::user)
        return programPlayingNote_;
    return presets::builtInPlayingNote(navigator.activeId());
}
void Processor::setProgramName(const juce::String& name) { std::lock_guard lock(controlMutex_); name_=name.trim().substring(0,128); if(name_.isEmpty())name_="Init"; ++revision; }
const juce::String Processor::getProgramName(int) { return programName(); }
void Processor::changeProgramName(int,const juce::String& name) { setProgramName(name); }
void Processor::newProgram() {
    std::unique_lock lock(controlMutex_); name_="Init";
    programAudioEpoch_.fetch_add(1);
    programPlayingNote_.clear();
    for(int i=0;i<layerCount;++i) {storeLayer(i,LayerView{});layerIdentities_[size_t(i)].store(nextLayerIdentity_++,std::memory_order_release);}
    for(int i=0;i<4;++i) {
        masterTypes_[i].store(off);masterAmounts_[i].store(0.35f);shimmerInitialized_[i].store(false);
        const auto values=shimmerDefaults();for(int c=0;c<shimmerControlCount;++c)masterShimmer_[i][c].store(values[size_t(c)]);
        for(int c=0;c<masterRackControlCount;++c)masterRack_[i][c].store(masterRackDescriptors[c].defaultValue);
        masterLatencyReserved_[i].store(false);masterRackInitialized_[i].store(0);
    }
    masterOrder_.store(228);
    midiLearnTarget_.store(-1, std::memory_order_release);
    learnedMidiAssignment_.store(-1, std::memory_order_relaxed);
    masterTrim_.store(packMasterTrim(masterGainDefaultDb,masterAmpDefaultDb),std::memory_order_relaxed);
    outputLimiterEnabled_.store(true,std::memory_order_relaxed);outputLimiterThresholdDb_.store(-2.f,std::memory_order_relaxed); rebuildLocked();
    presets_->navigator.resetActive();
    checkpointProgram();
    presets_->epoch.fetch_add(1, std::memory_order_release);
    programGeneration_.fetch_add(1,std::memory_order_release);
    lock.unlock();notifyPublishedLatency();
}
juce::ValueTree Processor::stateTree() const {
    juce::ValueTree root("QNDProgram"); root.setProperty("schema",5,nullptr);
    // Keep legacy-only programs byte-compatible at the XML property level.
    // Add the extension only when its controls or MIDI extent are in use.
    bool hasShimmer=false,hasWarbleRack=false,hasOctaverRack=false,hasOriginalChorusReturn=false,hasDeferred=false,hasMasterEq=false;
    bool hasRack=masterEffectsOrder()!=std::array<int,4>{0,1,2,3};
    for(int i=0;i<layerCount;++i){const auto s=layerEffectsState(i);const LayerEffectsState original;
        hasDeferred=hasDeferred||s.starterDeferred!=0;
        hasOriginalChorusReturn=hasOriginalChorusReturn||s.values[originalChorusReturnControl]!=0.f||midiCCForTarget(midiTargetOriginalChorusReturn(i))>=0;
        const auto v=layer(i);
        const int profileMapping=midiMappings_[size_t(midiTargetLayerWarble(i,1))].load();
        hasOctaverRack=hasOctaverRack||s.model(5)!=0||s.bypass(5)||s.order[5]!=5||v.octaverAmount!=0.f||v.legacyPitchControls||(v.rackInitialized&~32767u)!=0||(profileMapping>=0&&(profileMapping>>8)==6);
        for(const int control:{0,2}){const int mapping=midiMappings_[midiTargetLayerWarble(i,control)].load();hasOctaverRack=hasOctaverRack||(mapping>=0&&(mapping&legacyPitchMidiFlag)!=0);}
        hasRack=hasRack||s.values!=original.values||s.order!=original.order||s.latencyReserved||s.tapeWarbleLatencyReserved||s.blueLatencyReserved||layers_[i].rackInitialized.load()!=0||v.tapeWarbleAmount!=0.f;
        hasWarbleRack=hasWarbleRack||s.model(4)!=0||s.values[67]!=0.f||s.values[68]!=90.f||s.values[69]!=90.f
            ||s.order[4]!=4||s.tapeWarbleLatencyReserved||s.blueLatencyReserved||v.tapeWarbleAmount!=0.f||(layers_[i].rackInitialized.load()&~4095u)!=0;}
    for(int i=0;i<effectCount;++i){
        const auto s=masterEffectsState(i);
        const MasterEffectsState original;
        const auto flags=masterRackInitialized_[i].load();
        const int type=masterEffect(i);
        hasRack=hasRack||type>boundedShimmer||s.values!=original.values||s.latencyReserved||flags!=0;
        hasMasterEq=hasMasterEq||masterEqualizerMode(type)!=0||(flags&masterEqInitialized)!=0
            ||!std::equal(s.values.begin()+masterEqOutputControl,s.values.end(),original.values.begin()+masterEqOutputControl);
    }
    for(int target=midiTargetMasterEqBase;target<midiLearnTargetCount;++target)
        hasMasterEq=hasMasterEq||midiCCForTarget(target)>=0;
    hasRack=hasRack||hasMasterEq;
    if(hasMasterEq)root.setProperty("masterEqVersion",1,nullptr);
    for(int i=midiTargetLayerRackBase;i<midiTargetLegacyCount;++i)hasRack=hasRack||midiCCForTarget(i)>=0;
    for(int i=midiTargetTapeWarbleBase;i<midiTargetPreLimiterCount;++i){const bool mapped=midiCCForTarget(i)>=0;hasRack=hasRack||mapped;hasWarbleRack=hasWarbleRack||mapped;}
    for(int i=midiTargetOctaverBase;i<midiTargetPreChorusReturnCount;++i)hasOctaverRack=hasOctaverRack||midiCCForTarget(i)>=0;
    hasOriginalChorusReturn=hasOriginalChorusReturn||hasDeferred;
    hasOctaverRack=hasOctaverRack||hasOriginalChorusReturn;
    hasRack=hasRack||hasOctaverRack;hasWarbleRack=hasWarbleRack||hasOctaverRack;
    if(hasRack){root.setProperty("effectsRackVersion",hasDeferred?8:hasOriginalChorusReturn?7:hasOctaverRack?6:hasWarbleRack?4:1,nullptr);const auto order=masterEffectsOrder();for(int i=0;i<4;++i)root.setProperty("effects.masterOrder."+juce::String(i),order[i],nullptr);}
    for(int i=0;i<effectCount;++i){
        const int mapping=midiMappings_[size_t(midiTargetMasterType(i))].load(std::memory_order_acquire);
        hasShimmer=hasShimmer||shimmerInitialized_[i].load()||masterEffect(i)==boundedShimmer
            ||masterShimmerControls(i)!=shimmerDefaults()||(mapping>=0&&(mapping>>8)>dmsynthWin98Default);
    }
    for(int i=midiTargetShimmerBase;i<midiTargetLayerRackBase;++i)hasShimmer=hasShimmer||midiCCForTarget(i)>=0;
    if(hasShimmer)root.setProperty("shimmerControlsVersion",1,nullptr);
    const auto trim=masterTrim_.load(std::memory_order_relaxed);
    const float volume=std::bit_cast<float>(uint32_t(trim));
    const float amp=std::bit_cast<float>(uint32_t(trim>>32));
    const int masterMapping=midiMappings_[size_t(midiTargetMasterGain())].load(std::memory_order_acquire);
    const auto ampMapping=midiCCForTarget(midiTargetMasterAmp());
    const bool volumeLaw=masterMapping>=0 && (masterMapping&masterMidiVolumeFlag)!=0;
    if(amp!=0.f || volume<legacyMasterGainMinimumDb || volumeLaw || ampMapping>=0) {
        root.setProperty("masterTrimVersion",1,nullptr);
        root.setProperty("masterAmpDb",amp,nullptr);
        if(ampMapping>=0) root.setProperty("midi.cc."+juce::String(midiTargetMasterAmp()),ampMapping,nullptr);
    }
    root.setProperty("name",name_,nullptr);root.setProperty("masterGain",volume,nullptr);
    if(!outputLimiterEnabled())root.setProperty("outputLimiterEnabled",false,nullptr);
    const bool hasLimiter=outputLimiterThresholdDb()!=-2.f||midiCCForTarget(midiTargetLimiter())>=0;
    if(hasLimiter){root.setProperty("limiterControlsVersion",1,nullptr);root.setProperty("outputLimiterThresholdDb",outputLimiterThresholdDb(),nullptr);}
    root.setProperty("masterGainMidiMaximum",volumeLaw?0.f:
        (masterMapping<0 || (masterMapping&masterMidiExtendedFlag))?masterGainMaximumDb:6.f,nullptr);
    std::array<int,effectCount> typeMappings{};
    for (int i = 0; i < effectCount; ++i)typeMappings[size_t(i)]=midiMappings_[size_t(midiTargetMasterType(i))].load(std::memory_order_acquire);
    const int serializedMidiCount=hasLimiter?midiTargetPreAmpCount:hasRack?(hasOriginalChorusReturn?midiTargetPreLimiterCount:hasOctaverRack?midiTargetPreChorusReturnCount:hasWarbleRack?midiTargetPreOctaverCount:midiTargetLegacyCount):hasShimmer?midiTargetLayerRackBase:midiTargetShimmerBase;
    for (int i = 0; i < serializedMidiCount; ++i) {
        const int cc=i==midiTargetMasterGain() ? (masterMapping<0?-1:masterMapping&127) : midiCCForTarget(i);
        const int mapping=i>=midiTargetMasterTypeBase&&i<midiTargetLayerMuteBase?typeMappings[size_t(i-midiTargetMasterTypeBase)]:-1;
        root.setProperty("midi.cc." + juce::String(i),i>=midiTargetMasterTypeBase&&i<midiTargetLayerMuteBase?(mapping<0?-1:mapping&127):cc,nullptr);
    }
    if(hasMasterEq)for(int target=midiTargetMasterEqBase;target<midiLearnTargetCount;++target)
        if(const int cc=midiCCForTarget(target);cc>=0)root.setProperty("midi.cc."+juce::String(target),cc,nullptr);
    if (!library_.generatedMode())
        root.setProperty("mediaFolder",juce::String(library_.mediaFolder()),nullptr);
    for(int i=0;i<layerCount;++i) {
        const auto v=layer(i);juce::ValueTree n("Layer");
        n.setProperty("patchId",v.patch>=0&&v.patch<(int)patches().size()?juce::String(patches()[(size_t)v.patch].id):juce::String(),nullptr);
        n.setProperty("gain",v.gain,nullptr);n.setProperty("pan",v.pan,nullptr);
        const bool namedResponse = isSpecialVelocityResponse(v.velocityCurve);
        n.setProperty("velocityCurve",namedResponse ? 0.f : v.velocityCurve,nullptr);
        if(namedResponse)n.setProperty("velocityResponse",int(v.velocityCurve),nullptr);
        const int velocityMapping = midiMappings_[size_t(midiTargetLayerVelocity(i))].load(std::memory_order_acquire);
        if(velocityMapping >= 0 && (velocityMapping & expandedFixedVelocityMidi) != 0)
            n.setProperty("velocityMidiExpanded",1,nullptr);
        n.setProperty("transpose",v.transpose,nullptr);
        n.setProperty("mute",v.mute,nullptr);n.setProperty("solo",v.solo,nullptr);
        n.setProperty("polarityInverted",v.polarityInverted,nullptr);
        for(int e=0;e<4;++e)n.setProperty("fx"+juce::String(e),v.effects[e],nullptr);
        if(hasWarbleRack)n.setProperty("fx.tapeWarble",v.tapeWarbleAmount,nullptr);
        if(hasWarbleRack){const int mapping=midiMappings_[size_t(midiTargetLayerWarble(i,1))].load();n.setProperty("warbleProfileMidiMaximum",mapping<0?2:std::max(1,mapping>>8),nullptr);}
        for(size_t c=0;c<patchControlCount;++c)n.setProperty(patchControlIds[c],v.shape.values[c],nullptr);
        if(hasRack){
            if(hasOctaverRack){
                n.setProperty("fx.octaver",v.octaverAmount,nullptr);n.setProperty("rack.legacyPitchControls",v.legacyPitchControls,nullptr);n.setProperty("octaverRecipeMidiMaximum",4,nullptr);
                for(const int control:{0,2}){const int mapping=midiMappings_[midiTargetLayerWarble(i,control)].load();
                    n.setProperty(control==0?"warbleAmountMidiLegacyPitch":"warbleBypassMidiLegacyPitch",mapping>=0&&(mapping&legacyPitchMidiFlag)!=0,nullptr);}
            }
            const int controls=hasOriginalChorusReturn?layerRackControlCount:hasOctaverRack?72:hasWarbleRack?70:layerRackMidiControlCount;
            const int families=hasOctaverRack?layerRackFamilyCount:hasWarbleRack?5:4;
            for(int c=0;c<controls;++c)n.setProperty("rack."+juce::String(layerRackDescriptors[c].id),v.rack.values[c],nullptr);
            for(int e=0;e<families;++e)n.setProperty("rack.order."+juce::String(e),v.rack.order[e],nullptr);
            n.setProperty("rack.latencyReserved",v.rack.latencyReserved,nullptr);
            if(hasWarbleRack){n.setProperty("rack.warbleLatencyReserved",v.rack.tapeWarbleLatencyReserved,nullptr);n.setProperty("rack.blueLatencyReserved",v.rack.blueLatencyReserved,nullptr);}
            n.setProperty("rack.initialized",int(v.rackInitialized),nullptr);
            if(hasDeferred)n.setProperty("rack.starterDeferred",int(v.rack.starterDeferred),nullptr);
        }
        root.addChild(n,-1,nullptr);
    }
    for(int i=0;i<4;++i) {
        juce::ValueTree n("MasterEffect");n.setProperty("type",masterEffect(i),nullptr);n.setProperty("amount",masterAmount(i),nullptr);
        const auto mapping=typeMappings[size_t(i)];n.setProperty("midiTypeMaximum",mapping<0?dmsynthWin98Default:std::clamp(mapping>>8,4,int(fetCompressor)),nullptr);
        if(hasShimmer){
            n.setProperty("shimmerInitialized",shimmerInitialized_[i].load(),nullptr);
            const auto values=masterShimmerControls(i);
            for(int c=0;c<shimmerControlCount;++c)n.setProperty("shimmer."+juce::String(shimmerControlIds[size_t(c)]),values[size_t(c)],nullptr);
        }
        if(hasRack){const auto s=masterEffectsState(i);for(int c=0;c<(hasMasterEq?masterRackControlCount:legacyMasterRackControlCount);++c)
                n.setProperty("rack."+juce::String(masterRackDescriptors[c].id),s.values[c],nullptr);
            n.setProperty("rack.latencyReserved",s.latencyReserved,nullptr);n.setProperty("rack.initialized",int(masterRackInitialized_[i].load()),nullptr);}
        root.addChild(n,-1,nullptr);
    }
    if (programPlayingNote_.isNotEmpty()) root.setProperty("usageNote", programPlayingNote_, nullptr);
    return root;
}
bool Processor::restoreTree(const juce::ValueTree& tree, bool seedBuiltInRack) {
    const int schema=(int)tree["schema"];
    if(!tree.hasType("QNDProgram")||(schema<1||schema>5)||tree.getNumChildren()!=12) return false;
    std::array<LayerView,layerCount> next;
    std::array<int,4> types;std::array<float,4> amounts;
    std::array<std::array<float,shimmerControlCount>,4> shimmerValues;
    for(auto& values:shimmerValues)values=shimmerDefaults();
    std::array<bool,4> initialized{};
    std::array<MasterEffectsState,4> nextRack;
    std::array<unsigned,4> nextRackInitialized{};
    std::array<int,4> nextMasterOrder{0,1,2,3};
    auto numeric=[](const juce::ValueTree& n,const juce::Identifier& key,float lo,float hi,float& out) {
        if(!n.hasProperty(key))return false;
        const auto value=n[key];
        if (value.isString()) {
            const auto text=value.toString().trim().toStdString();char* end=nullptr;
            out=std::strtof(text.c_str(),&end);
            if(text.empty()||end!=text.c_str()+text.size())return false;
        } else {
            if(!(value.isInt()||value.isInt64()||value.isDouble()))return false;
            out=(float)value;
        }
        return std::isfinite(out)&&out>=lo&&out<=hi;
    };
    float output;
    bool hasShimmer=false;
    bool hasRack=false;int rackVersion=0;
    if(schema>=5&&tree.hasProperty("effectsRackVersion")){
        float version;if(!numeric(tree,"effectsRackVersion",1,8,version)||std::floor(version)!=version)return false;
        rackVersion=int(version);hasRack=true;
        for(int i=0;i<4;++i){float v;if(!numeric(tree,"effects.masterOrder."+juce::String(i),0,3,v)||std::floor(v)!=v)return false;nextMasterOrder[i]=int(v);}
        if(!validRackOrder(nextMasterOrder))return false;
    }
    const bool hasMasterEq=tree.hasProperty("masterEqVersion");
    if(hasMasterEq){
        float version;
        if(!hasRack||!numeric(tree,"masterEqVersion",1,1,version))return false;
    }
    const auto boolean=[](const juce::ValueTree& n,const char* key,bool& out){
        if(!n.hasProperty(key))return false;const auto v=n[key];
        if(v.isBool()){out=bool(v);return true;}
        if(v.toString()=="0"||v.toString()=="1"){out=v.toString()=="1";return true;}return false;
    };
    if(schema>=5&&tree.hasProperty("shimmerControlsVersion")){
        float version;if(!numeric(tree,"shimmerControlsVersion",1,1,version))return false;hasShimmer=true;
    }
    const bool hasTrim=tree.hasProperty("masterTrimVersion");
    const auto ampMidiKey=juce::Identifier("midi.cc."+juce::String(midiTargetMasterAmp()));
    float amp=0.f;
    if(hasTrim){
        float version;
        if(schema<5 || !numeric(tree,"masterTrimVersion",1,1,version)
           || !numeric(tree,"masterAmpDb",0,masterAmpMaximumDb,amp)) return false;
    } else if(tree.hasProperty("masterAmpDb") || tree.hasProperty(ampMidiKey)) return false;
    if(!numeric(tree,"masterGain",hasTrim?masterGainMinimumDb:legacyMasterGainMinimumDb,
                schema>=3?masterGainMaximumDb:6.f,output))return false;
    bool limiterEnabled=true;
    if(tree.hasProperty("outputLimiterEnabled")&&!boolean(tree,"outputLimiterEnabled",limiterEnabled))return false;
    bool hasLimiter=false;float limiterThreshold=-2.f;
    if(tree.hasProperty("limiterControlsVersion")){float version;
        if(schema<5||!numeric(tree,"limiterControlsVersion",1,1,version)||!numeric(tree,"outputLimiterThresholdDb",-24.f,-2.f,limiterThreshold))return false;
        hasLimiter=true;
    }else if(tree.hasProperty("outputLimiterThresholdDb"))return false;
    std::array<int,midiLearnTargetCount> nextMidi{};
    nextMidi.fill(-1);
    const int readableMidiCount=hasLimiter?midiTargetPreAmpCount:hasRack?(rackVersion>=7?midiTargetPreLimiterCount:rackVersion>=6?midiTargetPreChorusReturnCount:rackVersion>=2?midiTargetPreOctaverCount:midiTargetLegacyCount):hasShimmer?midiTargetLayerRackBase:schema>=5?midiTargetShimmerBase:midiTargetLayerPolarityBase;
    for (int i = 0; i < readableMidiCount; ++i) {
        const auto key = juce::Identifier("midi.cc." + juce::String(i));
        if (!tree.hasProperty(key)) continue;
        const int cc = int(tree[key]);
        if (cc >= 0 && cc <= 127) nextMidi[size_t(i)] = cc;
    }
    if(hasMasterEq)for(int target=midiTargetMasterEqBase;target<midiLearnTargetCount;++target){
        const auto key="midi.cc."+juce::String(target);
        if(!tree.hasProperty(key))continue;
        float cc;
        if(!numeric(tree,key,0,127,cc)||std::floor(cc)!=cc)return false;
        nextMidi[size_t(target)]=int(cc);
    }
    if(tree.hasProperty(ampMidiKey)){
        float cc;
        if(!numeric(tree,ampMidiKey,0,127,cc) || std::floor(cc)!=cc) return false;
        nextMidi[size_t(midiTargetMasterAmp())]=int(cc);
    }
    float midiMaximum=6.f;
    if(schema>=3 && tree.hasProperty("masterGainMidiMaximum")) {
        if(!numeric(tree,"masterGainMidiMaximum",hasTrim?0.f:6.f,masterGainMaximumDb,midiMaximum)
            || (midiMaximum!=0.f && midiMaximum!=6.f && midiMaximum!=masterGainMaximumDb))return false;
    }
    if(nextMidi[size_t(midiTargetMasterGain())]>=0) {
        if(midiMaximum==0.f) nextMidi[size_t(midiTargetMasterGain())]|=masterMidiVolumeFlag;
        if(midiMaximum==masterGainMaximumDb) nextMidi[size_t(midiTargetMasterGain())]|=masterMidiExtendedFlag;
    }
    if(schema==1 && output>-60)output=std::min(6.f,output+3.f);
    for(int i=0;i<layerCount;++i) {
        const auto n=tree.getChild(i);if(!n.hasType("Layer"))return false;
        auto& v=next[i];const auto id=n["patchId"].toString().toStdString();
        if(!id.empty()) {
            const auto found=std::find_if(patches().begin(),patches().end(),[&id](const auto& p){return p.id==id;});
            if(found==patches().end())return false;v.patch=(int)std::distance(patches().begin(),found);
        }
        float transpose;
        if(!numeric(n,"gain",-60,6,v.gain)||!numeric(n,"pan",-1,1,v.pan)||!numeric(n,"transpose",-layerTransposeLimit,layerTransposeLimit,transpose)||std::floor(transpose)!=transpose)return false;
        v.transpose=(int)transpose;v.mute=(bool)n["mute"];v.solo=(bool)n["solo"];
        if(schema>=5) {
            if(!n.hasProperty("polarityInverted"))return false;
            const auto flag=n["polarityInverted"];
            if(flag.isBool())v.polarityInverted=bool(flag);
            else if(flag.isInt()||flag.isInt64()) {
                const auto value=juce::int64(flag);
                if(value!=0&&value!=1)return false;
                v.polarityInverted=value==1;
            } else if(flag.isString()) {
                const auto value=flag.toString();
                if(value!="0"&&value!="1")return false;
                v.polarityInverted=value=="1";
            } else return false;
        }
        // Schema 1/2 and pre-velocity schema-3 programs default to Original.
        if(schema>=3 && n.hasProperty("velocityCurve")
            && !numeric(n,"velocityCurve",-1,1,v.velocityCurve)) return false;
        if(schema>=5 && n.hasProperty("velocityResponse")
            && (!numeric(n,"velocityResponse",velocityForte,velocityFixed127,v.velocityCurve)
                || !isSpecialVelocityResponse(v.velocityCurve))) return false;
        if(schema>=5 && n.hasProperty("velocityMidiExpanded")) {
            float flags;
            auto& mapping = nextMidi[size_t(midiTargetLayerVelocity(i))];
            if(!numeric(n,"velocityMidiExpanded",1.f,1.f,flags))return false;
            if(mapping>=0)mapping |= expandedFixedVelocityMidi;
        }
        if(schema==1 && v.gain>-60)v.gain=std::min(6.f,v.gain+9.f);
        for(int e=0;e<4;++e)if(!numeric(n,"fx"+juce::String(e),0,1,v.effects[e]))return false;
        if(hasRack&&rackVersion>=2&&!numeric(n,"fx.tapeWarble",0,1,v.tapeWarbleAmount))return false;
        if(schema>=3)for(size_t c=0;c<patchControlCount;++c)
            if(!numeric(n,patchControlIds[c],-1,1,v.shape.values[c]))return false;
        if(hasRack){
            if(rackVersion<6&&(n.hasProperty("rack.octaver.model")||n.hasProperty("fx.octaver")||n.hasProperty("rack.order.5")))return false;
            if(rackVersion<7&&n.hasProperty("rack.chorus.originalReturnDb"))return false;
            const int controls=rackVersion>=7?layerRackControlCount:rackVersion>=6?72:rackVersion>=2?70:layerRackMidiControlCount;
            for(int c=0;c<controls;++c){
                auto descriptor=layerRackDescriptors[c];
                // Version5 stored four Octaver recipes in the old Pitch selector.
                if(c==66&&rackVersion==5)descriptor.maximum=6;
                if(!numeric(n,"rack."+juce::String(descriptor.id),descriptor.minimum,descriptor.maximum,v.rack.values[c])||!validRackValue(descriptor,v.rack.values[c]))return false;
            }
            if(rackVersion>=8){
                float mask;
                if(!numeric(n,"rack.starterDeferred",0,starterDeferredFamilies,mask)||std::floor(mask)!=mask
                    ||(unsigned(mask)&~starterDeferredFamilies))return false;
                v.rack.starterDeferred=unsigned(mask);
                for(int family=3;family<layerRackFamilyCount;++family)
                    if(v.rack.deferred(family)&&v.rack.model(family)==0)return false;
            }
            if(rackVersion>=6){
                for(int e=0;e<layerRackFamilyCount;++e){float k;if(!numeric(n,"rack.order."+juce::String(e),0,5,k)||std::floor(k)!=k)return false;v.rack.order[e]=int(k);}
                if(!numeric(n,"fx.octaver",0,1,v.octaverAmount)||!boolean(n,"rack.legacyPitchControls",v.legacyPitchControls))return false;
            }else if(rackVersion>=2){
                std::array<int,5> old{};
                for(int e=0;e<5;++e){float k;if(!numeric(n,"rack.order."+juce::String(e),0,4,k)||std::floor(k)!=k)return false;old[e]=int(k);}
                auto sorted=old;std::sort(sorted.begin(),sorted.end());if(sorted!=std::array<int,5>{0,1,2,3,4})return false;
                v.rack.order=appendOctaverRackOrder(old);
            }else{
                std::array<int,4> legacyOrder{};
                for(int e=0;e<4;++e){float k;if(!numeric(n,"rack.order."+juce::String(e),0,3,k)||std::floor(k)!=k)return false;legacyOrder[e]=int(k);}
                if(!validRackOrder(legacyOrder))return false;v.rack.order=appendWarbleRackOrder(legacyOrder);
            }
            const std::array<int,4> oldOrder{v.rack.order[0],v.rack.order[1],v.rack.order[2],v.rack.order[3]};
            const bool orderValid=rackVersion>=2?validLayerRackOrder(v.rack.order):validRackOrder(oldOrder);
            float flag;if(!orderValid||!boolean(n,"rack.latencyReserved",v.rack.latencyReserved)
                ||!numeric(n,"rack.initialized",0,rackVersion>=6?8388607:rackVersion>=5?524287:rackVersion>=3?32767:rackVersion>=2?16383:4095,flag)||std::floor(flag)!=flag)return false;v.rackInitialized=unsigned(flag);
            if(rackVersion>=2&&!boolean(n,"rack.warbleLatencyReserved",v.rack.tapeWarbleLatencyReserved))return false;
            if((v.rack.model(1)==2||nextMidi[size_t(midiTargetLayerRack(i,31))]>=0)&&!v.rack.latencyReserved)return false;
            if(rackVersion<3&&v.rack.model(4)>1)return false;
            if(rackVersion<5&&v.rack.model(4)>2)return false;
            if(rackVersion>=2&&!v.rack.deferred(4)&&((v.rack.model(4)>0&&v.rack.model(4)<=2)||nextMidi[size_t(midiTargetLayerWarble(i,1))]>=0)&&!v.rack.tapeWarbleLatencyReserved)return false;
            for(int f=0;f<4;++f)if(v.rack.model(f)>0)v.rackInitialized|=1u<<unsigned(f*3+v.rack.model(f));
            if(v.rack.model(0)>0)v.rackInitialized|=6;
            if(rackVersion>=2&&v.rack.model(4)>0)v.rackInitialized|=1u<<unsigned(12+v.rack.model(4));
            float maximum=1;
            if(rackVersion>=3&&(!numeric(n,"warbleProfileMidiMaximum",1,rackVersion>=5?6:2,maximum)||std::floor(maximum)!=maximum))return false;
            if(maximum!=1&&maximum!=2&&maximum!=6)return false;
            auto& mapping=nextMidi[size_t(midiTargetLayerWarble(i,1))];if(mapping>=0)mapping|=int(maximum)<<8;
            if(rackVersion>=6){
                float octaverMaximum;if(!numeric(n,"octaverRecipeMidiMaximum",4,4,octaverMaximum))return false;
                auto& octaverMapping=nextMidi[size_t(midiTargetLayerOctaver(i,1))];if(octaverMapping>=0)octaverMapping|=4<<8;
                for(const int control:{0,2}){bool oldLaw=false;
                    if(!boolean(n,control==0?"warbleAmountMidiLegacyPitch":"warbleBypassMidiLegacyPitch",oldLaw))return false;
                    auto& controlMapping=nextMidi[midiTargetLayerWarble(i,control)];
                    if(oldLaw){if(controlMapping<0)return false;controlMapping|=legacyPitchMidiFlag;}
                }
            }
            if(rackVersion>=4){
                if(!boolean(n,"rack.blueLatencyReserved",v.rack.blueLatencyReserved))return false;
                if(v.rack.blueLatencyReserved&&!v.rack.tapeWarbleLatencyReserved)return false;
                if(!v.rack.deferred(4)&&(v.rack.model(4)==1||mapping>=0)&&!v.rack.blueLatencyReserved)return false;
            }else if(rackVersion>=2&&v.rack.tapeWarbleLatencyReserved){
                const bool blueEvidence=rackVersion==2||v.rack.model(4)==1||(v.rackInitialized&(1u<<13))!=0||mapping>=0;
                const bool purpleEvidence=v.rack.model(4)==2||(v.rackInitialized&(1u<<14))!=0;
                v.rack.blueLatencyReserved=blueEvidence||!purpleEvidence; // Ambiguous old Off/armed-Learn stays conservative.
            }
            if(rackVersion<6){
                const int legacyModel=v.rack.model(4);
                v.legacyPitchControls=isOctaverPitchModel(legacyModel)||maximum==6;
                if(v.legacyPitchControls)for(const int control:{0,2}){
                    auto& controlMapping=nextMidi[midiTargetLayerWarble(i,control)];if(controlMapping>=0)controlMapping|=legacyPitchMidiFlag;
                }
                // Keep the former Octaver -> common-C order exactly, including
                // cold preparation and non-default rack positions.
                if(v.legacyPitchControls){
                    std::array<int,6> migrated{};int out=0;
                    for(int e=0;e<5;++e){const int family=v.rack.order[e];if(family==4)migrated[out++]=5;migrated[out++]=family;}
                    v.rack.order=migrated;
                }
                const unsigned oldFlags=(v.rackInitialized>>15)&15u;
                v.rackInitialized=(v.rackInitialized&32767u)|(oldFlags<<19);
                if(isOctaverPitchModel(legacyModel)){
                    v.rack.values[octaverModelControl]=float(legacyModel-2);
                    v.rack.values[octaverBypassControl]=v.rack.values[67];v.rack.values[66]=0;v.rack.values[67]=0;
                    v.octaverAmount=v.tapeWarbleAmount;
                    v.rackInitialized|=layerRackModelFlag(5,legacyModel-2);
                }
            }
        }
    }
    for(int i=0;i<4;++i) {
        const auto n=tree.getChild(8+i);float type;
        const int allowedMaximum=hasMasterEq?masterEffectMaximum:hasRack?fetCompressor:hasShimmer?boundedShimmer:dmsynthWin98Default;
        if(!n.hasType("MasterEffect")||!numeric(n,"type",0,schema>=4?allowedMaximum:4,type)||std::floor(type)!=type||!numeric(n,"amount",0,1,amounts[i]))return false;
        types[i]=(int)type;
        float maximum=4;
        if(schema>=4&&n.hasProperty("midiTypeMaximum")&&(!numeric(n,"midiTypeMaximum",4,float(std::min(allowedMaximum,int(fetCompressor))),maximum)||std::floor(maximum)!=maximum))return false;
        if(types[i]==boundedShimmer&&!hasShimmer)return false;
        if(hasShimmer){
            for(int c=0;c<shimmerControlCount;++c)if(!numeric(n,"shimmer."+juce::String(shimmerControlIds[size_t(c)]),shimmerMinimum[size_t(c)],shimmerMaximum[size_t(c)],shimmerValues[i][size_t(c)]))return false;
            if(std::floor(shimmerValues[i][0])!=shimmerValues[i][0]||!n.hasProperty("shimmerInitialized"))return false;
            const auto flag=n["shimmerInitialized"];
            if(flag.isBool())initialized[i]=bool(flag);
            else if(flag.isInt()||flag.isInt64()||flag.isString()){
                const auto text=flag.toString();if(text!="0"&&text!="1")return false;initialized[i]=text=="1";
            }else return false;
            if(types[i]==boundedShimmer&&!initialized[i])return false;
        }
        const auto target=size_t(midiTargetMasterType(i));if(nextMidi[target]>=0)nextMidi[target]|=int(maximum)<<8;
        if(hasRack){
            auto& s=nextRack[i];
            for(int c=0;c<(hasMasterEq?masterRackControlCount:legacyMasterRackControlCount);++c){
                const auto& d=masterRackDescriptors[c];
                if(!numeric(n,"rack."+juce::String(d.id),d.minimum,d.maximum,s.values[c])||!validRackValue(d,s.values[c]))return false;
            }
            float flags;
            if(!boolean(n,"rack.latencyReserved",s.latencyReserved)||!numeric(n,"rack.initialized",0,hasMasterEq?7:3,flags)||std::floor(flags)!=flags)return false;
            nextRackInitialized[i]=unsigned(flags);
            if((types[i]==fetCompressor||(nextMidi[target]>=0&&int(maximum)>=fetCompressor))&&!s.latencyReserved)return false;
            if(types[i]==longHall||types[i]==fetCompressor)nextRackInitialized[i]|=types[i]==longHall?1u:2u;
            if(masterEqualizerMode(types[i])!=0)nextRackInitialized[i]|=masterEqInitialized;
        }
    }
    // Validation is complete. Mark the outgoing runtime before changing
    // anything it can still read, including the shared program controls.
    programAudioEpoch_.fetch_add(1);
    const auto folder=tree["mediaFolder"].toString();
    if(!library_.generatedMode()&&folder.isNotEmpty()&&folder!=juce::String(library_.mediaFolder())) {
        library_.load(std::filesystem::path(folder.toWideCharPointer()));
        presets_->navigator.invalidate();
    }
    name_=tree["name"].toString().trim().substring(0,128);if(name_.isEmpty())name_="Init";
    programPlayingNote_ = presets::normalizePlayingNote(tree["usageNote"].toString());
    for(int i=0;i<8;++i){
        auto& layer = next[i];
        if (seedBuiltInRack && !hasRack && layer.patch >= 0 && layer.effects == std::array<float, effectCount>{}
            && layer.tapeWarbleAmount == 0.f && layer.octaverAmount == 0.f)
            layer = withStarterRack(layer, layer.patch);
        storeLayer(i,layer);layerIdentities_[size_t(i)].store(nextLayerIdentity_++,std::memory_order_release);
    }
    for(int i=0;i<4;++i){
        masterTypes_[i].store(types[i]);masterAmounts_[i].store(amounts[i]);shimmerInitialized_[i].store(initialized[i]);
        for(int c=0;c<shimmerControlCount;++c)masterShimmer_[i][c].store(shimmerValues[i][size_t(c)]);
        for(int c=0;c<masterRackControlCount;++c)masterRack_[i][c].store(nextRack[i].values[c]);
        masterLatencyReserved_[i].store(nextRack[i].latencyReserved);masterRackInitialized_[i].store(nextRackInitialized[i]);
    }
    masterOrder_.store(packRackOrder(nextMasterOrder));
    for (int i = 0; i < midiLearnTargetCount; ++i)
        midiMappings_[size_t(i)].store(nextMidi[size_t(i)], std::memory_order_release);
    midiLearnTarget_.store(-1, std::memory_order_release);
    learnedMidiAssignment_.store(-1, std::memory_order_relaxed);
    midiMappingRevision_.fetch_add(1, std::memory_order_relaxed);
    masterTrim_.store(packMasterTrim(output,amp),std::memory_order_relaxed);
    outputLimiterEnabled_.store(limiterEnabled,std::memory_order_relaxed);outputLimiterThresholdDb_.store(limiterThreshold,std::memory_order_relaxed);rebuildLocked();
    programGeneration_.fetch_add(1,std::memory_order_release);return true;
}
void Processor::getProgramStateInformation(juce::MemoryBlock& destination) const {
    std::lock_guard lock(controlMutex_);
    copyXmlToBinary(*stateTree().createXml(), destination);
}
void Processor::checkpointProgram(const juce::String& fileDigest)
{
    presets_->savedProgramDigest = programDigest(stateTree());
    presets_->savedFileDigest = fileDigest;
}

bool Processor::isProgramDirty() const
{
    std::lock_guard lock(controlMutex_);
    return programDigest(stateTree()) != presets_->savedProgramDigest;
}

void Processor::getStateInformation(juce::MemoryBlock& destination) {
    serviceStoppedHostWrites(true);
    std::lock_guard lock(controlMutex_);
    auto tree = stateTree();
    if(modelAutomationPreparationEnabled())tree.setProperty("prepareModelAutomation",1,nullptr);
    const auto& activeId = presets_->navigator.activeId();
    bool hasNavigation = activeId.isNotEmpty();
    for (size_t index = 0; index < presetActionCount; ++index) {
        const auto binding = midi::decode(presets_->mappings[index].load(std::memory_order_acquire));
        if (binding.cc < 0) continue;
        hasNavigation = true;
        const auto key = juce::String(int(index));
        tree.setProperty("presetMidi." + key, binding.cc, nullptr);
        if (presetEncoderTarget(midiTargetCount + int(index)) && binding.encoding != midi::Encoding::relative2)
            tree.setProperty("presetMidiEncoding." + key, int(binding.encoding), nullptr);
    }
    if (hasNavigation) {
        tree.setProperty("presetNavigationVersion", 1, nullptr);
        const auto bank = presets_->navigator.activeBank();
        const bool designerBank = bank == presets::Bank::designer;
        // Older builds recognize these same presets under Factory.
        tree.setProperty("presetNavigationBank", int(designerBank ? presets::Bank::factory : bank), nullptr);
        if (designerBank && (activeId.isEmpty() || presets::isDesignerProgram(activeId)))
            tree.setProperty("presetNavigationDesigner", 1, nullptr);
        tree.setProperty("presetNavigationId", activeId, nullptr);
    }
    if (presets_->navigator.activeBank() == presets::Bank::user && activeId.isNotEmpty()
        && presets_->savedFileDigest.isNotEmpty()) {
        tree.setProperty("programSaveVersion", 1, nullptr);
        tree.setProperty("programSaveFileDigest", presets_->savedFileDigest, nullptr);
        tree.setProperty("programSaveBaselineDigest", presets_->savedProgramDigest, nullptr);
    }
    bool hasSelectedLayerMidi = false;
    for (size_t index = 0; index < SelectedLayerMidiState::count; ++index) {
        const int packed = selectedLayerMidi_->bindings[index].load(std::memory_order_acquire);
        const auto binding = decodeSelectedLayerBinding(packed);
        if (binding.cc < 0) continue;
        hasSelectedLayerMidi = true;
        const auto key = "selectedLayerMidi." + juce::String(int(index));
        tree.setProperty(key + ".cc", binding.cc, nullptr);
        tree.setProperty(key + ".encoding", int(binding.encoding), nullptr);
        tree.setProperty(key + ".takeover", int(binding.takeover), nullptr);
        if (index == velocityBindingIndex && (packed & expandedSelectedVelocityMidi) != 0)
            tree.setProperty(key + ".expanded", 1, nullptr);
    }
    if (hasSelectedLayerMidi) tree.setProperty("selectedLayerMidiVersion", 1, nullptr);
    const auto controller = selectedLayerMidi_->controllerSettings.load(std::memory_order_acquire) & controllerBits;
    if (controller != uint64_t(legacyControllerProfile)) {
        tree.setProperty("controllerProfile", int(controller & 3u), nullptr);
        tree.setProperty("controllerProfileEnabled", int((controller & controllerEnabled) != 0), nullptr);
    }
    copyXmlToBinary(*tree.createXml(), destination);
}
void Processor::setStateInformation(const void* data,int size) {
    if(!data||size<=0||size>4*1024*1024)return;
    const auto xml=getXmlFromBinary(data,size);if(!xml)return;
    const auto tree = juce::ValueTree::fromXml(*xml);
    const auto readInt = [&tree](const juce::String& key, int minimum, int maximum) {
        const auto text = tree.getProperty(key).toString().trim();
        const int value = text.getIntValue();
        return text == juce::String(value) && value >= minimum && value <= maximum ? value : -1;
    };
    const bool hasNavigation = tree.hasProperty("presetNavigationVersion");
    auto bank = presets::defaultBank;
    juce::String id;
    if (hasNavigation) {
        const int bankValue = readInt("presetNavigationBank", 0, int(presets::Bank::user));
        if (readInt("presetNavigationVersion", 1, 1) != 1 || bankValue < 0) return;
        bank = static_cast<presets::Bank>(bankValue);
        id = tree.getProperty("presetNavigationId").toString();
        if (id.length() > 4096 || (bank == presets::Bank::user && id.isNotEmpty()
                                 && !juce::File::isAbsolutePath(id))) return;
        bank = presets::canonicalBank(bank);
    }
    std::array<int,presetActionCount> mappings;
    mappings.fill(-1);
    if (hasNavigation) {
        for (size_t index = 0; index < presetActionCount; ++index) {
            const auto key = juce::String(int(index));
            if (!tree.hasProperty("presetMidi." + key)) continue;
            const int cc = readInt("presetMidi." + key, 0, 127);
            if (cc < 0) return;
            const bool browse = presetEncoderTarget(midiTargetCount + int(index));
            auto encoding = browse ? midi::Encoding::relative2 : midi::Encoding::absolute;
            if (tree.hasProperty("presetMidiEncoding." + key)) {
                const int mode = readInt("presetMidiEncoding." + key, 1, 3);
                if (!browse || mode < 0) return;
                encoding = static_cast<midi::Encoding>(mode);
            }
            mappings[index] = midi::encode({cc, encoding, midi::Takeover::jump});
        }
    }
    std::array<int,SelectedLayerMidiState::count> selectedBindings;
    selectedBindings.fill(-1);
    if (tree.hasProperty("selectedLayerMidiVersion")) {
        if (readInt("selectedLayerMidiVersion", 1, 1) != 1) return;
        for (size_t index = 0; index < selectedBindings.size(); ++index) {
            const auto key = "selectedLayerMidi." + juce::String(int(index));
            if (!tree.hasProperty(key + ".cc")) continue;
            const int cc = readInt(key + ".cc", 0, 127);
            const int encoding = readInt(key + ".encoding", 0, 3);
            const int takeover = readInt(key + ".takeover", 0, 1);
            if (cc < 0 || encoding < 0 || takeover < 0 || (encoding != 0 && takeover != 0)) return;
            selectedBindings[index] = midi::encode({cc, static_cast<midi::Encoding>(encoding),
                                                    static_cast<midi::Takeover>(takeover)});
            if (index == velocityBindingIndex && tree.hasProperty(key + ".expanded")) {
                if (readInt(key + ".expanded", 1, 1) != 1) return;
                selectedBindings[index] |= expandedSelectedVelocityMidi;
            }
        }
    }
    auto controller = legacyControllerProfile;
    bool controllerActive = false;
    if (tree.hasProperty("controllerProfile") || tree.hasProperty("controllerProfileEnabled")) {
        const int type = readInt("controllerProfile", int(midi::ControllerProfile::miniLabMkII), int(midi::ControllerProfile::miniLab3));
        const int enabled = readInt("controllerProfileEnabled", 0, 1);
        if (type < 0 || enabled < 0) return;
        controller = static_cast<midi::ControllerProfile>(type);
        controllerActive = enabled != 0;
    }
    const int prepareModels=tree.hasProperty("prepareModelAutomation")?readInt("prepareModelAutomation",0,1):0;
    if(prepareModels<0)return;
    {
        std::lock_guard lock(controlMutex_);
        const bool previous=modelAutomationPreparationEnabled_.exchange(prepareModels!=0,std::memory_order_acq_rel);
        if (!restoreTree(tree)) {
            modelAutomationPreparationEnabled_.store(previous,std::memory_order_release);
            return;
        }
        for (size_t index = 0; index < presetActionCount; ++index)
            presets_->mappings[index].store(mappings[index], std::memory_order_release);
        for (size_t index = 0; index < selectedBindings.size(); ++index)
            selectedLayerMidi_->bindings[index].store(selectedBindings[index], std::memory_order_release);
        setMidiControllerProfile(controller, controllerActive);
        selectedLayerMidi_->feedback.store(-1, std::memory_order_relaxed);
        presets_->restoredMappingRevision.fetch_add(1, std::memory_order_release);
        presets_->epoch.fetch_add(1, std::memory_order_release);
        if (bank == presets::Bank::user && id.isNotEmpty()) presets_->navigator.userProgram(juce::File(id));
        else presets_->navigator.loaded(bank, id);
        checkpointProgram();
        const auto fileDigest = tree["programSaveFileDigest"].toString();
        const auto baseline = tree["programSaveBaselineDigest"].toString();
        if (bank == presets::Bank::user && id.isNotEmpty() && readInt("programSaveVersion", 1, 1) == 1
            && isProgramDigest(fileDigest) && isProgramDigest(baseline)) {
            presets_->savedFileDigest = fileDigest;
            presets_->savedProgramDigest = baseline;
        }
    }
    notifyPublishedLatency();
}
bool Processor::saveProgram(const juce::File& file) {
    std::lock_guard lock(controlMutex_);const auto xml=stateTree().createXml();
    return xml && file.replaceWithText(xml->toString());
}
bool Processor::loadProgram(const juce::File& file, bool asUserPreset) {
    const auto bytes = presets::readProgram(file);
    const auto xml = presets::parse(bytes);
    if (!xml) return false;
    std::unique_lock lock(controlMutex_);const bool restored=restoreTree(juce::ValueTree::fromXml(*xml));
    if (restored) {
        if (asUserPreset) presets_->navigator.userProgram(file);
        else presets_->navigator.resetActive();
        checkpointProgram(asUserPreset ? presets::fileDigest(bytes) : juce::String{});
        presets_->epoch.fetch_add(1, std::memory_order_release);
    }
    lock.unlock();notifyPublishedLatency();return restored;
}

Processor::ProgramSaveResult Processor::saveCurrentUserPreset(std::optional<juce::String> playingNote,
                                                              std::optional<uint64_t> expectedGeneration)
{
    std::lock_guard lock(controlMutex_);
    if (expectedGeneration && programGeneration() != *expectedGeneration)
        return ProgramSaveResult::programChanged;
    const auto& navigator = presets_->navigator;
    if (navigator.activeBank() != presets::Bank::user || navigator.activeId().isEmpty()
        || presets_->savedFileDigest.isEmpty())
        return ProgramSaveResult::needsNewFile;
    const auto note = playingNote ? presets::normalizePlayingNote(*playingNote) : programPlayingNote_;
    return writeUserPresetLocked(juce::File(navigator.activeId()), name_, note, true);
}

Processor::ProgramSaveResult Processor::saveUserPresetAs(const juce::File& file, const juce::String& name,
                                                       uint64_t expectedGeneration, std::optional<juce::String> playingNote)
{
    std::lock_guard lock(controlMutex_);
    if (programGeneration() != expectedGeneration) return ProgramSaveResult::programChanged;
    const auto note = playingNote ? presets::normalizePlayingNote(*playingNote) : programPlayingNote_;
    return writeUserPresetLocked(file, name.trim().substring(0, 128), note, false);
}

namespace {
bool publishStagedProgram(const juce::File& staged, const juce::File& destination, bool replaceExisting)
{
#if JUCE_WINDOWS
    return MoveFileExW(staged.getFullPathName().toWideCharPointer(), destination.getFullPathName().toWideCharPointer(),
                       MOVEFILE_WRITE_THROUGH | (replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0)) != FALSE;
#else
    const auto source = staged.getFullPathName();
    const auto target = destination.getFullPathName();
    // A hard link publishes a new file without replacing a raced destination.
    return (replaceExisting ? ::rename(source.toRawUTF8(), target.toRawUTF8())
                            : ::link(source.toRawUTF8(), target.toRawUTF8())) == 0;
#endif
}

bool validUserProgramFolderName(const juce::String& name)
{
    if (name.isEmpty() || name.length() > 80 || name.startsWithChar('.') || name.endsWithChar('.')
        || name.containsAnyOf("<>:\"/\\|?*") || juce::File::createLegalFileName(name) != name)
        return false;
    for (const auto character : name)
        if (character < 32) return false;
    const auto stem = name.upToFirstOccurrenceOf(".", false, false).trimEnd().toUpperCase();
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return false;
    return !(stem.length() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT"))
             && juce::String::fromUTF8("0123456789\xc2\xb9\xc2\xb2\xc2\xb3").containsChar(stem[3]));
}
}

juce::Result presets::createUserProgramFolder(const juce::File& parent, const juce::String& folderName,
                                               const juce::File& docs)
{
    const auto name = folderName.trim();
    if (!validUserProgramFolderName(name)) return juce::Result::fail("Enter a valid folder name.");
    const auto root = userProgramFolder(docs);
    if (!isManagedUserProgramFolder(parent, docs) || (parent != root && !parent.isDirectory()))
        return juce::Result::fail("Choose a folder in the User preset library.");
    const auto folder = parent.getChildFile(name);
    if (folder.exists() || folder.isSymbolicLink())
        return juce::Result::fail("That name is already in this folder.");
    if (folder.createDirectory().failed())
        return juce::Result::fail("Could not create the folder.");
    return juce::Result::ok();
}

juce::Result presets::copyUserProgramToFolder(const juce::File& source, const juce::File& destinationFolder,
                                              const juce::File& docs)
{
    if (!isManagedUserProgramFolder(destinationFolder, docs))
        return juce::Result::fail("Choose a folder in the User preset library.");
    const auto bytes = readProgram(source);
    const auto program = parse(bytes);
    if (!source.hasFileExtension("qndprogram") || !program || !program->hasTagName("QNDProgram"))
        return juce::Result::fail("The source preset could not be read.");
    const auto destination = destinationFolder.getChildFile(source.getFileName());
    const auto exists = [&] { return destination.exists() || destination.isSymbolicLink(); };
    if (exists()) return juce::Result::fail("A preset with that filename is already in this folder.");
    if (!destinationFolder.isDirectory() && (destinationFolder != userProgramFolder(docs)
        || destinationFolder.createDirectory().failed()))
        return juce::Result::fail("Could not open the destination folder.");
    const juce::TemporaryFile staging(destination, destination.getSiblingFile(".qnd-" + juce::Uuid().toString() + ".tmp"));
    const auto& staged = staging.getFile();
    {
        auto output = staged.createOutputStream();
        if (!output || !output->write(bytes.getData(), bytes.getSize()))
            return juce::Result::fail("Could not write the copy.");
        output->flush();
        if (output->getStatus().failed()) return juce::Result::fail("Could not write the copy.");
    }
    if (!isManagedUserProgramFolder(destinationFolder, docs))
        return juce::Result::fail("The destination folder changed.");
    if (publishStagedProgram(staged, destination, false)) return juce::Result::ok();
    return juce::Result::fail(exists() ? "A preset with that filename is already in this folder."
                                     : "Could not copy the preset.");
}

Processor::ProgramSaveResult Processor::writeUserPresetLocked(const juce::File& file, const juce::String& name,
                                                            const juce::String& playingNote, bool update)
{
    using Result = ProgramSaveResult;
    if (name.isEmpty() || file == juce::File() || !file.hasFileExtension("qndprogram")
        || !file.getParentDirectory().isDirectory())
        return update ? Result::fileChanged : Result::failed;

    // Serialise verification and replacement for QnD instances sharing this file.
    juce::InterProcessLock fileLock(programFileLockName(file));
    if (!fileLock.enter(150)) return Result::failed;
    const auto validDestination = [&] {
        const auto parent = file.getParentDirectory();
        const auto root = presets::userProgramFolder();
        if (file.isSymbolicLink() || ((parent == root || parent.isAChildOf(root))
            && !presets::isManagedUserProgramFolder(parent))) return false;
        return update ? presets::fileDigest(presets::readProgram(file)) == presets_->savedFileDigest
                      : !file.exists();
    };
    const auto conflict = update ? Result::fileChanged : Result::alreadyExists;
    if (!validDestination()) return conflict;

    auto tree = stateTree();
    tree.setProperty("name", name, nullptr);
    if (playingNote.isEmpty()) tree.removeProperty("usageNote", nullptr);
    else tree.setProperty("usageNote", playingNote, nullptr);
    const auto content = tree.createXml()->toString();
    const auto size = content.getNumBytesAsUTF8();
    if (size > presets::programLimit) return Result::failed;
    const juce::TemporaryFile staging(file, file.getSiblingFile(".qnd-" + juce::Uuid().toString() + ".tmp"));
    const auto staged = staging.getFile();
    {
        auto output = staged.createOutputStream();
        if (!output || !output->write(content.toRawUTF8(), size)) return Result::failed;
        output->flush();
        if (output->getStatus().failed()) return Result::failed;
    }
    if (!validDestination()) return conflict;
    if (!publishStagedProgram(staged, file, update))
        return validDestination() ? Result::failed : conflict;

    name_ = name;
    programPlayingNote_ = playingNote;
    presets_->savedProgramDigest = programDigest(tree);
    presets_->savedFileDigest = juce::SHA256(content.toRawUTF8(), size).toHexString();
    presets_->navigator.userProgram(file);
    presets_->epoch.fetch_add(1, std::memory_order_release);
    ++revision;
    return Result::saved;
}

#if JUCE_WINDOWS && defined(QND_PRESET_AUTHORING)
juce::Result Processor::excludeDesignerPreset(const juce::String& id)
{
    std::lock_guard lock(controlMutex_);
    if (presets_->navigator.find(presets::Bank::designer, id) == nullptr)
        return juce::Result::fail("Select a Designer preset to delete.");
    const auto file = presets::designerPresetExclusionFile();
    juce::InterProcessLock fileLock(programFileLockName(file));
    if (!fileLock.enter(150))
        return juce::Result::fail("The Designer exclusion list is busy. Try again.");
    if (file.isSymbolicLink())
        return juce::Result::fail("Could not open the Designer exclusion list.");
    auto ids = presets::designerPresetExclusions(file);
    ids.addIfNotAlreadyThere(id);
    ids.sort(false);
    if (!file.replaceWithText(ids.joinIntoString("\n") + "\n", false, false, "\n"))
        return juce::Result::fail("Could not save the Designer exclusion list.");
    presets_->navigator.scan(patches());
    return juce::Result::ok();
}
#endif

void Processor::scanPresetsLocked() {
    if (!presets_->navigator.scanned()) presets_->navigator.scan(patches());
}
void Processor::openPresetBrowser() {
    std::lock_guard lock(controlMutex_);
    presets_->navigator.scan(patches());
    presets_->navigator.open();
}
std::optional<presets::BrowserView> Processor::presetBrowserView(uint64_t observed) const {
    std::lock_guard lock(controlMutex_);
    if (observed != 0 && presets_->navigator.revision() == observed) return {};
    return presets_->navigator.view();
}
void Processor::selectPresetBank(presets::Bank bank) {
    std::lock_guard lock(controlMutex_);
    scanPresetsLocked();
    presets_->navigator.chooseBank(bank);
}
void Processor::highlightPreset(int row) {
    std::lock_guard lock(controlMutex_);
    presets_->navigator.highlight(row);
}
presets::LoadResult Processor::loadPresetLocked(presets::Bank bank, const presets::Preset* preset) {
    using Result = presets::LoadResult;
    if (preset == nullptr) return Result::empty;
    auto program = std::make_unique<juce::XmlElement>(*preset->program);
    juce::String fileDigest;
    if (bank == presets::Bank::user) {
        const auto bytes = presets::readProgram(juce::File(preset->id));
        program = presets::parse(bytes);
        if (!program) return Result::invalid;
        fileDigest = presets::fileDigest(bytes);
    }
    if (!presets::resolves(*program, patches())) return Result::unavailable;
    program->removeAttribute("mediaFolder");
    // Migrated programs already contain the authored sound, including
    // intentionally dry layers saved without an effects rack extension.
    const bool seedBuiltInRack = bank != presets::Bank::user && !presets::isDesignerProgram(preset->id);
    if (!restoreTree(juce::ValueTree::fromXml(*program), seedBuiltInRack)) return Result::invalid;
    presets_->navigator.loaded(bank, preset->id);
    checkpointProgram(fileDigest);
    return Result::loaded;
}
presets::LoadResult Processor::loadPreset(presets::Bank bank, const juce::String& id) {
    std::unique_lock lock(controlMutex_);
    scanPresetsLocked();
    const auto result = loadPresetLocked(bank, presets_->navigator.find(bank, id));
    if (result == presets::LoadResult::loaded) presets_->epoch.fetch_add(1, std::memory_order_release);
    lock.unlock();
    if (result == presets::LoadResult::loaded) notifyPublishedLatency();
    return result;
}
presets::LoadResult Processor::stepPreset(int direction) {
    std::unique_lock lock(controlMutex_);
    scanPresetsLocked();
    const auto result = loadPresetLocked(presets_->navigator.activeBank(), presets_->navigator.step(direction));
    if (result == presets::LoadResult::loaded) presets_->epoch.fetch_add(1, std::memory_order_release);
    lock.unlock();
    if (result == presets::LoadResult::loaded) notifyPublishedLatency();
    return result;
}
void Processor::processPresetMidi() {
    // Relocating samples and rebuilding engines belong to the control thread.
    // Keep the timer responsive even if a source floods the navigation CCs.
    const int ready = juce::jmin(8, presets_->queue.getNumReady());
    if (ready == 0) return;
    using Action = presets::MidiAction;
    using Result = presets::LoadResult;
    bool loaded = false;
    const auto process = [&](const auto& request) {
        if (request.epoch != presets_->epoch.load(std::memory_order_acquire)) return;
        scanPresetsLocked();
        switch (request.action) {
            case Action::previous:
            case Action::next:
                loaded |= loadPresetLocked(presets_->navigator.activeBank(),
                    presets_->navigator.step(request.action == Action::next ? 1 : -1)) == Result::loaded;
                break;
            case Action::browseBank: presets_->navigator.moveBank(request.delta); break;
            case Action::selectBank: presets_->navigator.confirmBank(); break;
            case Action::browsePreset: presets_->navigator.movePreset(request.delta); break;
            case Action::loadPreset:
                loaded |= loadPresetLocked(presets_->navigator.browseBank(), presets_->navigator.highlightedPreset()) == Result::loaded;
                break;
            case Action::count: break;
        }
    };
    {
        const auto items = presets_->queue.read(ready);
        std::lock_guard lock(controlMutex_);
        for (int i = 0; i < items.blockSize1; ++i) process(presets_->requests[size_t(items.startIndex1 + i)]);
        for (int i = 0; i < items.blockSize2; ++i) process(presets_->requests[size_t(items.startIndex2 + i)]);
    }
    if (loaded) notifyPublishedLatency();
}

DebugSnapshot Processor::captureDebugState() const {
    std::lock_guard lock(controlMutex_);
    DebugSnapshot out;
    auto program=stateTree(); program.removeProperty("mediaFolder",nullptr);
    const auto captured=juce::Time::getCurrentTime();
    // Copy bounded histories before formatting potentially large drum profiles.
    const auto midi=debugMidi_->snapshot();const auto blocks=debugAudio_->snapshot();
    out.programXml=program.createXml()->toString();
    auto object=[] {return juce::var(new juce::DynamicObject());};
    auto report=object();auto* root=report.getDynamicObject();
    root->setProperty("reportSchema",1);
    root->setProperty("productVersion",QND_VERSION_LABEL);
    root->setProperty("controlBuildFingerprint",patchControlBuildFingerprint);
    root->setProperty("capturedAt",captured.toISO8601(true));
    root->setProperty("programSha256",juce::SHA256(out.programXml.toRawUTF8(),size_t(out.programXml.getNumBytesAsUTF8())).toHexString());
    root->setProperty("operatingSystem",juce::SystemStats::getOperatingSystemName());
    root->setProperty("host",juce::PluginHostType().getHostDescription());
    root->setProperty("wrapperType",int(wrapperType));
    root->setProperty("libraryStatus",juce::String(library_.status()));
    root->setProperty("snapshotLimits","Settings and atomic telemetry observed while audio continues; not sample-atomic. No audio, source media, voice or effect memory. MIDI is bounded input history, not a replay.");
    auto audio=object();auto* a=audio.getDynamicObject();
    a->setProperty("prepared",debugPrepared_.load());a->setProperty("sampleRate",debugRate_.load());
    a->setProperty("preparedMaximumBlock",debugMaximumBlock_.load());a->setProperty("latencySamples",getLatencySamples());
    if(current_){
        a->setProperty("hostDeclaredMaximumBlock",current_->hostMaximumBlock);
        a->setProperty("blueClockCapacity",int(current_->blueClockConfig.maximumFrames));
        const bool callbacks=current_->blueClockConfig.profile==mitfx::NativeBlockProfile::callbacks;
        a->setProperty("blueClockProfile",callbacks?"original-callback":"fixed256-fallback");
        a->setProperty("blueNativeRateSupported",mitfx::TapeWarble2::nativeRateSupported(rate_));
        a->setProperty("blueProcessingRate",mitfx::TapeWarble2::nativeProcessingRate(rate_));
        if(!callbacks)a->setProperty("blueClockFallbackReason",mitfx::TapeWarble2::nativeRateSupported(rate_)?"unverified-host-capacity":"unsupported-native-rate");
    }
    a->setProperty("prepareEpoch",juce::int64(debugEpoch_.load()));
    a->setProperty("effectsPreparationPending",effectsPreparationPending());
    juce::Array<juce::var> audibleEffects;for(const auto& type:masterAudibleTypes_)audibleEffects.add(type.load());a->setProperty("audibleMasterEffects",audibleEffects);
    a->setProperty("outputPeakLinear",outputPeak_.load());a->setProperty("outputAverageDbFS",outputVuDb_.load());
    a->setProperty("outputLimiterEnabled",outputLimiterEnabled());
    a->setProperty("outputLimiterThresholdDb",outputLimiterThresholdDb());
    a->setProperty("outputLimiterCompensationDb",-2.f-outputLimiterThresholdDb());
    a->setProperty("liveReductionDb",liveReductionDb_.load());a->setProperty("lastBlockMaximumReductionDb",limitingDb_.load());
    juce::Array<juce::var> averages;for(const auto& value:outputAverageDb_)averages.add(value.load());
    a->setProperty("channelAverageDbFS",averages);root->setProperty("audio",audio);
    const auto effectSignals=[&](EffectSignalSnapshot signal,int slot) {
        auto item=object();
        auto* properties=item.getDynamicObject();
        properties->setProperty("slot",slot+1);
        properties->setProperty("model",signal.model);
        properties->setProperty("available",signal.valid);
        properties->setProperty("active",signal.active);
        properties->setProperty("inputPeakLinear",signal.inputPeak);
        properties->setProperty("outputPeakLinear",signal.outputPeak);
        properties->setProperty("overloadEventsSinceActivation",juce::int64(signal.overloadSerial));
        juce::Array<juce::var> stages;
        if(hasOverload(signal.overload,EffectOverload::inputGuard))stages.add("input guard");
        if(hasOverload(signal.overload,EffectOverload::feedbackGuard))stages.add("feedback guard");
        if(hasOverload(signal.overload,EffectOverload::fetCircuit))stages.add("FET circuit rail");
        if(hasOverload(signal.overload,EffectOverload::fetOutput))stages.add("FET output ceiling");
        properties->setProperty("lastOverloadStages",stages);
        return item;
    };
    juce::Array<juce::var> masterSignals;
    for(int slot=0;slot<effectCount;++slot)
        masterSignals.add(effectSignals(effectSignalForMaster(slot),slot));
    root->setProperty("masterEffectSignals",masterSignals);
    auto performance=object();auto* perf=performance.getDynamicObject();
    perf->setProperty("pitchWheel",pitchWheel());perf->setProperty("modWheel",modWheel());
    perf->setProperty("sustain",performancePedalValue(64));perf->setProperty("sostenuto",performancePedalValue(66));
    perf->setProperty("sustainUiLatched",performancePedalLatched(64));perf->setProperty("sostenutoUiLatched",performancePedalLatched(66));
    juce::Array<juce::var> held;for(int note=0;note<128;++note)if(externalNoteOn(note))held.add(note);
    perf->setProperty("heldExternalNotes",held);
    // UI keyboard state is owned by the message thread. Its live state is added
    // by the editor before it relinquishes focus, rather than read cross-thread.
    perf->setProperty("uiQueueDrops",juce::int64(debugQueueDrops_.load()));
    perf->setProperty("uiQueueRead",juce::int64(keyboardRead_.load()));
    perf->setProperty("uiQueueWrite",juce::int64(keyboardWrite_.load()));
    perf->setProperty("panicPending",panic_.load()!=0);
    perf->setProperty("omittedLongMidi",juce::int64(debugLongMidi_.load()));
    perf->setProperty("midiLearnTarget",midiLearnTarget());root->setProperty("performance",performance);
    juce::Array<juce::var> profiles;
    for(int slot=0;slot<layerCount;++slot) {
        auto item=object();auto* p=item.getDynamicObject();p->setProperty("slot",slot+1);
        juce::Array<juce::var> rackSignals;
        for(int family=0;family<layerRackFamilyCount;++family)
            rackSignals.add(effectSignals(effectSignalForLayer(slot,family),family));
        p->setProperty("effectSignals",rackSignals);
        if(current_){
            const auto d=current_->effects[slot].blueCallbackDiagnostics();auto clock=object();auto* c=clock.getDynamicObject();
            c->setProperty("callbackMode",d.callbackMode);c->setProperty("capacity",int(d.capacity));
            c->setProperty("lastOriginalFrames",juce::int64(d.lastOriginalFrames));c->setProperty("remaining",juce::int64(d.remaining));
            c->setProperty("scopeActive",d.scopeActive);c->setProperty("lastEligible",d.lastEligible);c->setProperty("lastAccepted",d.lastAccepted);
            c->setProperty("rejections",juce::int64(d.rejections));c->setProperty("aborts",juce::int64(d.aborts));p->setProperty("blueClock",clock);
        }
        const auto index=layers_[slot].patch.load();
        if(index>=0&&index<int(patches().size())) {
            const auto& patch=patches()[size_t(index)];
            p->setProperty("patchId",juce::String(patch.id));p->setProperty("name",juce::String(patch.name));
            p->setProperty("source",juce::String(patch.source));p->setProperty("family",juce::String(patch.category));
            p->setProperty("bankMsb",patch.bankMsb);p->setProperty("bankLsb",patch.bankLsb);p->setProperty("program",patch.program);
            p->setProperty("nativeTone",patch.nativeTone);p->setProperty("patchObject",patchObjectLabel(patch.object));
            p->setProperty("available",bool(patch.available));p->setProperty("availabilityReason",juce::String(patch.availabilityReason));
            p->setProperty("trimDb",patch.trimDb);
        }
        if(current_&&current_->engines[slot]) {
            const auto& profile=current_->engines[slot]->patchControlProfile();
            p->setProperty("profilePatchId",juce::String(profile.patchId));
            p->setProperty("recipeFingerprint",juce::String(profile.recipeFingerprint));
            p->setProperty("adapterFingerprint",juce::String(profile.adapterFingerprint));
            p->setProperty("runtimeFidelity",juce::String(profile.runtimeFidelity));
            juce::Array<juce::var> sources;for(const auto& hash:profile.sourceFingerprints)sources.add(juce::String(hash));
            p->setProperty("sourceFingerprints",sources);juce::Array<juce::var> controls;
            for(size_t i=0;i<patchControlCount;++i) {
                const auto& control=profile.controls[i];auto node=object();auto* c=node.getDynamicObject();
                c->setProperty("id",patchControlIds[i]);c->setProperty("availability",availabilityLabel(control.availability));
                c->setProperty("editAvailability",availabilityLabel(patchControlEditAvailability(profile,i)));
                c->setProperty("editRestriction",juce::String(control.editRestriction));
                c->setProperty("canonical",control.canonical);c->setProperty("minimum",control.minimum);
                c->setProperty("maximum",control.maximum);c->setProperty("original",control.original);
                c->setProperty("reason",juce::String(control.reason));c->setProperty("mappingEvidence",juce::String(control.mappingEvidence));
                c->setProperty("behaviourEvidence",juce::String(control.behaviourEvidence));
                juce::Array<juce::var> targets;
                for(const auto& target:control.targets) {
                    auto data=object();auto* t=data.getDynamicObject();t->setProperty("partial",int(target.partial));
                    t->setProperty("keyLow",target.keyLow);t->setProperty("keyHigh",target.keyHigh);
                    t->setProperty("velocityLow",target.velocityLow);t->setProperty("velocityHigh",target.velocityHigh);
                    t->setProperty("origin",juce::String(target.origin));t->setProperty("units",juce::String(target.units));
                    juce::Array<juce::var> originals;for(const auto value:target.originalValues)originals.add(value);
                    t->setProperty("originalValues",originals);targets.add(data);
                }
                c->setProperty("targets",targets);controls.add(node);
            }
            p->setProperty("controls",controls);
        }
        profiles.add(item);
    }
    root->setProperty("layers",profiles);
    juce::Array<juce::var> events;
    const char* dispositions[]{"forwarded-before-layer-transform","filtered-by-design","suppressed-by-note-ownership","input-overflow","panic"};
    for(const auto& entry:midi.entries) {
        const auto& w=entry.words;auto event=object();auto* e=event.getDynamicObject();
        e->setProperty("sequence",juce::int64(entry.sequence));e->setProperty("frame",juce::int64(w[0]));
        e->setProperty("epoch",juce::int64(w[1]));e->setProperty("rawPackedMidi",juce::int64(w[2]&0xffffffu));
        e->setProperty("effectivePackedMidi",juce::int64(w[3]&0xffffffu));e->setProperty("bytes",int(w[4]));
        e->setProperty("disposition",dispositions[std::min(uint64_t(4),w[5])]);
        e->setProperty("source",w[5]==4?"processor":w[6]?"UI":"host-or-hardware");e->setProperty("sampleRate",std::bit_cast<double>(w[7]));events.add(event);
    }
    root->setProperty("midiEvents",events);root->setProperty("midiEventsTotal",juce::int64(midi.total));
    root->setProperty("midiEventsOmitted",juce::int64(midi.total-midi.entries.size()));
    root->setProperty("midiEventsSkippedDuringSnapshot",juce::int64(midi.skipped));
    juce::Array<juce::var> history;
    for(const auto& entry:blocks.entries) {
        const auto& w=entry.words;auto block=object();auto* b=block.getDynamicObject();
        b->setProperty("sequence",juce::int64(entry.sequence));b->setProperty("frame",juce::int64(w[0]));
        b->setProperty("epoch",juce::int64(w[1]));b->setProperty("frames",int(w[2]));
        b->setProperty("preProtectionPeakLinear",std::bit_cast<float>(uint32_t(w[3])));
        b->setProperty("outputPeakLinear",std::bit_cast<float>(uint32_t(w[4])));
        b->setProperty("liveReductionDb",std::bit_cast<float>(uint32_t(w[5])));
        b->setProperty("maximumReductionDb",std::bit_cast<float>(uint32_t(w[6])));
        b->setProperty("sampleRate",std::bit_cast<double>(w[7]));history.add(block);
    }
    root->setProperty("audioBlocks",history);root->setProperty("audioBlocksTotal",juce::int64(blocks.total));
    root->setProperty("audioBlocksOmitted",juce::int64(blocks.total-blocks.entries.size()));
    root->setProperty("audioBlocksSkippedDuringSnapshot",juce::int64(blocks.skipped));
    out.context=report;return out;
}
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new qnd::Processor(); }
