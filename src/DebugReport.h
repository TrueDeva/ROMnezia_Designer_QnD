#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_cryptography/juce_cryptography.h>
#include <array>

namespace qnd {
struct DebugSnapshot {
    juce::String programXml;
    juce::var context;
};
struct DebugIssue { const char* id; const char* label; const char* description; };
inline constexpr DebugIssue debugIssues[] {
    {"pitch", "Pitch / tuning", "Wrong notes, detune, pitch wheel or register problems"},
    {"distortion", "Distortion", "Persistent crunch, clipping or master-output distortion"},
    {"keys", "Note behaviour", "Missing, stuck, retriggered notes or pedal problems"},
    {"envelope", "TVA / TVF", "Unexpected attack, release, filter or envelope behaviour"},
    {"effects", "Effects / tails", "Reverb, delay, effects or unusually long tails"},
    {"other", "Other", "Anything else worth investigating"},
    {"level", "Level", "Unexpectedly weak or strong output, or jumps between patches and layers"},
    {"tone", "Tone / HF", "Missing brightness, body or part of a composite sound; select Pitch too if tuning changes"},
    {"stereo", "Stereo", "Unexpected left/right imbalance, a missing side or cancellation while layering"},
    {"glitch", "Glitch / timing", "Isolated clicks, dropouts, delayed notes or uneven response; use Distortion for persistent crunch"},
    {"recall", "Recall", "Saved, restored or replaced patch, layer, effect or control settings behave differently"}
};
inline constexpr int debugIssueCount = int(std::size(debugIssues));
inline constexpr int debugOtherIssue = 5; // Stable report identity; never derive from display order.
inline constexpr std::array<int,debugIssueCount> debugIssueDisplayOrder {0,1,2,3,4,6,7,8,9,10,5};
juce::Array<juce::var> selectedDebugIssues(unsigned issueMask);
// Does not read or change the processor: this writes the frozen opening snapshot.
juce::Result saveDebugReport(const DebugSnapshot&, unsigned issueMask, const juce::String& notes,
                             const juce::File& parent, juce::File& savedFolder);
juce::File defaultDebugReportFolder();
}
