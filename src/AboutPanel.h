#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace qnd {
class AboutPanel final : public juce::Component {
public:
    AboutPanel();
    ~AboutPanel() override;
    void setLibraryStatus(const juce::String&);
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    std::function<void()> onClose;
private:
    class Reader;
    void showReader(bool licensesSelected);
    void showInformation(int id);
    void showLicense(int id);
    juce::TextButton close {"Close"};
    juce::TextButton overview {"Overview & Credits"}, licenses {"Licenses & Notices"};
    juce::TextButton manualButton {"Open user manual"};
    std::unique_ptr<Reader> informationReader, licenseReader;
    juce::Image coin, portrait;
    juce::Rectangle<int> card;
    juce::String libraryStatus;
    int activeInformation = 1;
    int activeLicense = 3;
    bool readingLicense = false;
};
}
