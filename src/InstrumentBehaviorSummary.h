// Read-only UI evidence intake. These labels never enable an engine control.
// Reviewed player implementations, not universal patch-audio or hardware parity.
// References and boundaries: docs/instrument-midi-behavior-20261109.md.
#pragma once
#include "BackendLibrary.h"
#include <array>
#include <string>

namespace qnd {
enum class BehaviorStatus { unverified, implemented, toneDependent, notImplemented, bounded, dryBlocked, fixedLayer, qndHandled };
struct InstrumentBehaviorRow {
    const char* name;
    const char* midi;
    const char* result;
    BehaviorStatus status;
    std::string explanation;
};
inline std::array<InstrumentBehaviorRow,12> describeInstrumentBehavior(const Patch* patch){
    using S=BehaviorStatus;
    std::array<InstrumentBehaviorRow,12> rows{{
        {"Modulation","CC1","Not verified",S::unverified,"No patch-qualified response is claimed by this summary."},
        {"Sustain","CC64","Not verified",S::unverified,"The plug-in receives sustain; this row needs a reviewed player path."},
        {"Sostenuto","CC66","Not verified",S::unverified,"Receiving a pedal event does not prove the instrument holds notes."},
        {"Soft pedal","CC67","Not verified",S::unverified,"No verified soft-pedal response is recorded here."},
        {"Level / Pan / Expression","CC7/10/11","Not verified",S::unverified,"Native controller behavior is separate from layer gain/pan and MIDI Learn."},
        {"Portamento","CC5/65/84","Not verified",S::unverified,"Time, enable and source-note controller behavior requires its own player evidence."},
        {"Mono / Poly","CC126/127","Not verified",S::unverified,"Do not assume native voice modes from accepted MIDI messages."},
        {"Pitch wheel","Bend","Range not verified",S::unverified,"Pitch wheel is a separate MIDI message, not a CC. No current range is exposed here."},
        {"Pitch-range setup","RPN0","Not verified",S::unverified,"RPN0 uses CC101/100 with Data Entry CC6/38. Receiving them does not establish an implemented range change."},
        {"Native effect sends","CC91/93/94","DRY blocked",S::dryBlocked,"QnD's current adapters filter native reverb, chorus and variation sends. Use the effects rack."},
        {"Bank / Program","CC0/32 + PC","Fixed by layer",S::fixedLayer,"Incoming bank/program changes are blocked; the assigned patch keeps its identity."},
        {"Stop / Reset / Notes off","CC120/121/123","QnD handled",S::qndHandled,"QnD tracks stop/reset messages. CC121 resets pitch/modulation/pedals; it preserves envelope shaping. Final voice behavior remains engine-specific."}
    }};
    if(!patch)return rows;
    auto set=[&](int i,const char* result,S status,const char* why){rows[size_t(i)].result=result;rows[size_t(i)].status=status;rows[size_t(i)].explanation=why;};
    // Exact catalog route identifiers bind the implementation review; the
    // status describes that player path, not an audition of this individual tone.
    const auto& id=patch->id;
    if(id.starts_with("roland.vsc32.")){
        set(0,"Tone-dependent",S::toneDependent,"Native VSC implements CC1. Audible depth depends on tone data and controller receive gates; not every patch is an auditioned case. See vsc32-cc1-v0.4.29.md.");
        set(1,"Implemented",S::implemented,"Native VSC hold/release path, subject to tone/drum note-off receive gates.");
        set(2,"Implemented",S::implemented,"Native VSC captures already-held notes on the CC66 rising edge; repeated high values do not recapture later notes.");
        set(3,"Not implemented",S::notImplemented,"No CC67 consumer was found in the reviewed VSC MIDI reducer or realtime handler.");
        set(4,"Tone-dependent",S::toneDependent,"Native VSC consumes volume/expression and part pan. Drum voices may use per-key drum pan instead of part pan.");
        set(5,"Implemented",S::implemented,"Reviewed native VSC portamento time (5), enable (65) and source note (84) paths.");
        set(6,"Implemented",S::implemented,"Reviewed VSC mono/poly paths terminate existing voices when switching modes.");
        set(7,"Initial +/-2 st",S::implemented,"VSC initializes bend depth to 200 cents. RPN0 can change it. This label is the initial law, not a readback of the current sensitivity.");
        set(8,"Configurable",S::implemented,"The reviewed native VSC controller reducer implements RPN0 pitch sensitivity through CC101/100/6/38.");
    }else if(id.starts_with("microsoft.gm98.")){
        for(int i:{0,2,3,5,6,8})set(i,"Not implemented",S::notImplemented,"The reviewed stable GM98 player has no handler for this controller/mode. This does not describe historical DMSynth hardware/software behavior.");
        set(1,"Implemented",S::implemented,"The stable GM98 player implements sustain hold/release.");
        set(4,"Implemented",S::implemented,"The stable GM98 player implements CC7 volume, CC10 pan and CC11 expression.");
        set(7,"Fixed +/-2 st",S::implemented,"The reviewed stable GM98 player uses a fixed two-semitone bend ratio; RPN sensitivity is not implemented.");
    }else if(id.starts_with("yamaha.mu10.experimental.")){
        set(0,"Bounded / experimental",S::bounded,"Current Oboe uses the captured pitch-LFO register path and pinned MAME LFO recurrence; phase initialization and hardware parity remain unestablished.");
        set(1,"Hold and re-press",S::bounded,"Sustain holds notes released under the pedal. Pressing again during a tail slows its volume envelope.");
        set(4,"Implemented / experimental",S::bounded,"CC7 sets volume, CC11 sets expression, and CC10 moves held notes smoothly to the requested pan.");
        set(2,"Holds captured notes",S::bounded,"CC66 holds notes already down when the pedal crosses 64. Notes played afterward are unaffected.");
        set(3,"Softens new notes",S::bounded,"CC67 at 64 or above lowers the filter response for later notes while keeping their played volume velocity.");
        set(6,"Not implemented",S::notImplemented,"No handler is present in the reviewed experimental MU-10 Oboe player.");
        rows[5].midi="CC5/65";
        set(5,"Polyphonic glide",S::bounded,"CC65 enables glide from the previous note. CC5 sets its time. Turning CC65 off lets current glides finish.");
        set(7,"Initial +/-2 st",S::bounded,"Pitch bend defaults to two semitones. A bend-range change takes effect on the next wheel message.");
        set(8,"0–24 st / experimental",S::bounded,"MIDI RPN0 Data Entry MSB sets bend sensitivity in whole semitones. CC96 and CC97 step it by one semitone.");
    }
    return rows;
}
} // namespace qnd
