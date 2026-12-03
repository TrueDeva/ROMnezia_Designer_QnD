#include "DebugReportPanel.h"
#include "Fonts.h"

namespace qnd {
namespace {
const juce::Colour gold(0xffe1bc8c), cream(0xfff5eee5), muted(0xffa8a7a1);
}
class DebugReportPanel::IssueButton final : public juce::Button {
public:
    explicit IssueButton(int i):Button(debugIssues[i].label),index(i) {
        setClickingTogglesState(true);setComponentID("debug.issue."+juce::String(debugIssues[i].id));
        setTooltip(debugIssues[i].description);setTitle(debugIssues[i].label);
    }
    void paintButton(juce::Graphics& g,bool over,bool down) override {
        const bool active=getToggleState();const auto r=getLocalBounds().toFloat().reduced(1);
        g.setColour(active?gold.withAlpha(.16f):juce::Colour(0xff141516));g.fillRoundedRectangle(r,5);
        g.setColour(active||hasKeyboardFocus(true)?gold:muted.withAlpha(over||down?.8f:.25f));g.drawRoundedRectangle(r,5,1);
        g.setColour(active?gold:cream);juce::Path icon;
        const float x=float(getWidth())/2-17,y=14;
        if(index==0) { // Equalizer-like pitch discrepancy.
            for(int i=0;i<5;++i){const float h=float((i*7+11)%22+5);g.fillRoundedRectangle(x+float(i)*7,y+27-h,3,h,1);}
            icon.startNewSubPath(x,y+8);icon.lineTo(x+33,y+8);
        } else if(index==1) {
            icon.startNewSubPath(x,y+17);icon.lineTo(x+5,y+17);icon.lineTo(x+9,y+3);
            icon.lineTo(x+17,y+3);icon.lineTo(x+22,y+30);icon.lineTo(x+29,y+30);icon.lineTo(x+34,y+17);
        } else if(index==2) {
            g.drawRect(x,y+2,34.f,27.f,1.4f);for(int i=1;i<5;++i)g.drawVerticalLine(int(x+float(i)*6.8f),y+2,y+29);
            for(int i:{1,2,4})g.fillRect(x+float(i)*6.8f-2,y+2,4.f,15.f);
        } else if(index==3) {
            icon.startNewSubPath(x,y+29);icon.lineTo(x+8,y+1);icon.lineTo(x+19,y+16);icon.lineTo(x+25,y+16);icon.lineTo(x+34,y+29);
        } else if(index==4) {
            for(int i=0;i<4;++i){const float h=26.f-float(i)*6;g.drawVerticalLine(int(x+float(i)*10),y+15-h*.5f,y+15+h*.5f);}
        } else if(index==6) { // Fader and direction arrows.
            g.drawVerticalLine(int(x+17),y+1,y+30);g.drawRect(x+10,y+12,14.f,6.f,1.5f);
            icon.startNewSubPath(x+3,y+28);icon.lineTo(x+3,y+3);icon.lineTo(x,y+7);
            icon.startNewSubPath(x+3,y+3);icon.lineTo(x+6,y+7);
            icon.startNewSubPath(x+31,y+2);icon.lineTo(x+31,y+28);icon.lineTo(x+28,y+24);
            icon.startNewSubPath(x+31,y+28);icon.lineTo(x+34,y+24);
        } else if(index==7) { // Upper spectrum falling away.
            for(int i=0;i<5;++i){const float h=26.f-float(i)*5;g.fillRect(x+float(i)*7,y+29-h,3.f,h);}
            icon.startNewSubPath(x+16,y+2);icon.lineTo(x+34,y+2);icon.lineTo(x+34,y+14);
        } else if(index==8) { // Separate unequal stereo rails.
            g.drawRect(x,y+4,34.f,6.f,1.f);g.fillRect(x+2,y+6,26.f,2.f);
            g.drawRect(x,y+20,34.f,6.f,1.f);g.fillRect(x+2,y+22,12.f,2.f);
        } else if(index==9) { // Interrupted waveform and a clock.
            icon.startNewSubPath(x,y+15);icon.lineTo(x+4,y+15);icon.lineTo(x+8,y+4);icon.lineTo(x+12,y+25);icon.lineTo(x+16,y+15);
            g.drawEllipse(x+20,y+13,14.f,14.f,1.3f);
            icon.startNewSubPath(x+27,y+16);icon.lineTo(x+27,y+21);icon.lineTo(x+31,y+21);
            icon.startNewSubPath(x+21,y+4);icon.lineTo(x+25,y+4);
        } else if(index==10) { // Saved settings with a return arrow.
            g.drawRect(x+3,y,27.f,23.f,1.4f);g.drawRect(x+9,y+1,14.f,8.f,1.f);
            icon.startNewSubPath(x+30,y+19);icon.lineTo(x+30,y+29);icon.lineTo(x+8,y+29);
            icon.lineTo(x+13,y+25);icon.startNewSubPath(x+8,y+29);icon.lineTo(x+13,y+33);
        } else {
            g.drawEllipse(x+3,y,28.f,28.f,1.5f);g.setFont(designFont(23,FontFace::uiStrong));
            g.drawText("?",int(x+3),int(y-1),28,28,juce::Justification::centred);
        }
        g.strokePath(icon,juce::PathStrokeType(1.5f));
        g.setFont(designFont(12,FontFace::uiStrong));
        g.drawFittedText(getName(),getLocalBounds().withTrimmedTop(49).reduced(3,2),juce::Justification::centred,2);
    }
private:int index;
};
DebugReportPanel::DebugReportPanel(DebugSnapshot captured):snapshot(std::move(captured)) {
    setComponentID("debug.panel");setName("Save debug state");setWantsKeyboardFocus(true);
    for(int i=0;i<debugIssueCount;++i){issues[size_t(i)]=std::make_unique<IssueButton>(i);addAndMakeVisible(*issues[size_t(i)]);}
    for(auto* component:std::initializer_list<juce::Component*>{&notes,&saveButton,&closeButton,&folderButton,&status})addAndMakeVisible(*component);
    notes.setComponentID("debug.notes");notes.setMultiLine(true,true);notes.setReturnKeyStartsNewLine(true);
    notes.setInputRestrictions(8000);notes.setFont(designFont(15,FontFace::ui));
    notes.setTextToShowWhenEmpty("What happened? Which notes or gestures reproduce it? (optional)",muted);
    notes.setEscapeAndReturnKeysConsumed(true);notes.onEscapeKey=[this]{if(!saving&&onClose)onClose();};
    saveButton.setComponentID("debug.save");closeButton.setComponentID("debug.close");folderButton.setComponentID("debug.folder");
    saveButton.onClick=[this]{save();};closeButton.onClick=[this]{if(!saving&&onClose)onClose();};
    folderButton.onClick=[this]{if(savedFolder.isDirectory())savedFolder.startAsProcess();};
    folderButton.setVisible(false);
    status.setComponentID("debug.status");status.setFont(designFont(13,FontFace::ui));
    status.setColour(juce::Label::textColourId,muted);status.setJustificationType(juce::Justification::centredLeft);
    status.setText("Local capture frozen. Choose any issues; notes are optional.",juce::dontSendNotification);
}
DebugReportPanel::~DebugReportPanel() {
    stopTimer();
    // A host may close/unload the editor during a write. Join off the audio
    // thread; no detached DLL code or queued UI callback can outlive this panel.
    if(writer.joinable())writer.join();
}
void DebugReportPanel::paint(juce::Graphics& g) {
    g.fillAll(juce::Colours::black.withAlpha(.65f));g.setColour(juce::Colour(0xff1c1d1e));
    g.fillRoundedRectangle(card.toFloat(),8);g.setColour(gold.withAlpha(.5f));g.drawRoundedRectangle(card.toFloat().reduced(.5f),8,1);
    g.setColour(cream);g.setFont(designFont(24,FontFace::heading));
    g.drawText("Save debug state",card.reduced(22).withHeight(33),juce::Justification::centredLeft);
    g.setColour(muted);g.setFont(designFont(13,FontFace::ui));
    g.drawText("Program + recent MIDI + output diagnostics. No audio or source media.",
        card.reduced(22).translated(0,39).withHeight(20),juce::Justification::centredLeft);
}
void DebugReportPanel::resized() {
    card=getLocalBounds().withSizeKeepingCentre(juce::jmin(650,getWidth()-30),juce::jmin(552,getHeight()-30));
    auto body=card.reduced(22);body.removeFromTop(72);
    const int width=(body.getWidth()-5*6)/6;
    for(int r=0,position=0;r<2;++r) {
        auto row=body.removeFromTop(84);const int count=r==0?6:5;
        row.removeFromLeft((row.getWidth()-(count*width+(count-1)*6))/2);
        for(int c=0;c<count;++c){issues[size_t(debugIssueDisplayOrder[size_t(position++)])]->setBounds(row.removeFromLeft(width));row.removeFromLeft(6);}
        if(r==0)body.removeFromTop(8);
    }
    body.removeFromTop(16);auto actions=body.removeFromBottom(33);
    saveButton.setBounds(actions.removeFromRight(110));actions.removeFromRight(8);closeButton.setBounds(actions.removeFromRight(84));
    folderButton.setBounds(actions.removeFromLeft(105));
    body.removeFromBottom(10);status.setBounds(body.removeFromBottom(42));body.removeFromBottom(8);notes.setBounds(body);
}
bool DebugReportPanel::keyPressed(const juce::KeyPress& key) {
    if(key==juce::KeyPress::escapeKey){if(!saving&&onClose)onClose();return true;}
    return false;
}
void DebugReportPanel::save() {
    if(saving)return;
    saving=true;saveButton.setEnabled(false);closeButton.setEnabled(false);
    unsigned mask=0;for(int i=0;i<debugIssueCount;++i)if(issues[size_t(i)]->getToggleState())mask|=1u<<i;
    const auto text=notes.getText();const auto frozen=snapshot;
    status.setText("Saving local report...",juce::dontSendNotification);
    if(writer.joinable())writer.join();
    writeComplete.store(false,std::memory_order_relaxed);
    try {
        writer=std::thread([this,frozen,mask,text]{
            try {writeResult=saveDebugReport(frozen,mask,text,defaultDebugReportFolder(),writtenFolder);}
            catch(const std::exception& e){writeResult=juce::Result::fail(juce::String(e.what()));}
            catch(...){writeResult=juce::Result::fail("Unexpected report write failure.");}
            writeComplete.store(true,std::memory_order_release);
        });
        startTimerHz(20);
    } catch(const std::exception& e) {
        saving=false;saveButton.setEnabled(true);closeButton.setEnabled(true);
        status.setText("Save failed: "+juce::String(e.what()),juce::dontSendNotification);
    }
}
void DebugReportPanel::timerCallback() {
    if(!writeComplete.load(std::memory_order_acquire))return;
    stopTimer();if(writer.joinable())writer.join();
    saving=false;closeButton.setEnabled(true);saveButton.setEnabled(true);
    if(writeResult.failed()){
        const auto error="Save failed: "+writeResult.getErrorMessage();
        status.setText(error,juce::dontSendNotification);status.setTooltip(error);return;
    }
    savedFolder=writtenFolder;status.setText("Saved locally / Open folder to inspect the report",juce::dontSendNotification);
    status.setTooltip(savedFolder.getFullPathName());
    folderButton.setVisible(true);closeButton.setButtonText("Close");saveButton.setButtonText("Save copy");
}
}
