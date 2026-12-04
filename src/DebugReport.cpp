#include "DebugReport.h"

namespace qnd {
juce::Array<juce::var> selectedDebugIssues(unsigned mask) {
    juce::Array<juce::var> issues;
    mask &= (1u << debugIssueCount) - 1u;
    if(mask == 0) mask = 1u << debugOtherIssue;
    for(int i=0;i<debugIssueCount;++i)if(mask & (1u<<i))issues.add(debugIssues[i].id);
    return issues;
}
juce::File defaultDebugReportFolder() {
#if JUCE_WINDOWS
    // Documents may be redirected into OneDrive. Diagnostics stay in the
    // explicitly local application-data directory instead of a synced library.
    const auto local=juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA",{});
    const auto base=local.isNotEmpty()&&juce::File::isAbsolutePath(local)?juce::File(local)
        :juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("AppData/Local");
#else
    const auto base=juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#endif
    return base.getChildFile("Gehenna2035/ROMneziaDesignerQnD/Debug reports");
}
juce::Result saveDebugReport(const DebugSnapshot& snapshot, unsigned mask, const juce::String& notes,
                             const juce::File& parent, juce::File& savedFolder) {
    savedFolder = {};
    if(snapshot.programXml.isEmpty() || !snapshot.context.isObject())
        return juce::Result::fail("No debug snapshot was captured.");
    if(notes.length() > 8000) return juce::Result::fail("Notes exceed 8000 characters.");
    if(auto result = parent.createDirectory(); result.failed()) return result;
    const auto name = "QnD-debug-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S")
        + "-" + juce::Uuid().toString().substring(0, 8);
    const auto destination = parent.getChildFile(name);
    const auto staging = parent.getChildFile(name + ".incomplete");
    if(auto result = staging.createDirectory(); result.failed()) return result;
    // Clone so repeated saves never change the original frozen snapshot.
    auto report = snapshot.context.clone(); auto* object = report.getDynamicObject();
    object->setProperty("savedAt", juce::Time::getCurrentTime().toISO8601(true));
    const auto issues=selectedDebugIssues(mask);
    object->setProperty("issues", issues); object->setProperty("notes", notes);
    const juce::String instructions =
        "ROMnezia QnD local debug report\n\n"
        "report.json contains the opening-time context, selected issues and your notes.\n"
        "program.qndprogram restores settings using your existing local media.\n"
        "The media-folder path is omitted; no samples, ROMs or audio recording are included.\n"
        "MIDI is a bounded recent input trace, not a complete performance or replay file.\n"
        "Audio history is block-level peak/protection telemetry, not captured audio.\n"
        "Live voice, envelope, oscillator, random, delay and reverb memory is not restorable.\n"
        "Settings and atomic telemetry are best-effort observations while audio continues;\n"
        "they are not a sample-atomic engine dump. Trace frame positions count processed\n"
        "frames over this instance's lifetime; prepare epochs identify rate changes.\n"
        "The UI may release held computer-keyboard notes AFTER the opening snapshot.\n"
        "Reports remain on this computer. Review notes and program names before sharing.\n";
    const auto program=staging.getChildFile("program.qndprogram");
    if(!program.replaceWithText(snapshot.programXml))
        return juce::Result::fail("Could not write " + program.getFullPathName());
    object->setProperty("programSha256",juce::SHA256(program).toHexString());
    if(!staging.getChildFile("report.json").replaceWithText(juce::JSON::toString(report))
        || !staging.getChildFile("README.txt").replaceWithText(instructions))
        return juce::Result::fail("Could not finish writing " + staging.getFullPathName());
    if(destination.exists() || !staging.moveFileTo(destination))
        return juce::Result::fail("Could not finalize " + staging.getFullPathName());
    savedFolder = destination;
    return juce::Result::ok();
}
}
