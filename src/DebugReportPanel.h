#pragma once
#include "DebugReport.h"
#include <thread>

namespace qnd {
class DebugReportPanel final : public juce::Component, private juce::Timer {
public:
    explicit DebugReportPanel(DebugSnapshot);
    ~DebugReportPanel() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    std::function<void()> onClose;
private:
    class IssueButton;
    void save();
    void timerCallback() override;
    DebugSnapshot snapshot;
    std::array<std::unique_ptr<IssueButton>, debugIssueCount> issues;
    juce::TextEditor notes;
    juce::TextButton saveButton {"Save report"}, closeButton {"Cancel"}, folderButton {"Open folder"};
    juce::Label status;
    juce::Rectangle<int> card;
    juce::File savedFolder;
    bool saving = false;
    std::thread writer;
    std::atomic<bool> writeComplete {false};
    juce::Result writeResult = juce::Result::ok();
    juce::File writtenFolder;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DebugReportPanel)
};
}
