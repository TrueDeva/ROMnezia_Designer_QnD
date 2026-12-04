#include "AboutPanel.h"
#include "Fonts.h"
#include "RpgNumericReadout.h"
#include "UserManual.h"
#include <QndBrandData.h>
#ifndef QND_ENABLE_HISTORICAL_GLYPH_ARTWORK
#define QND_ENABLE_HISTORICAL_GLYPH_ARTWORK 1
#endif
#ifndef QND_ENABLE_SUPPLIED_COIN_ARTWORK
#define QND_ENABLE_SUPPLIED_COIN_ARTWORK 1
#endif
#include <QndFaderData.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace qnd {
namespace {
const juce::Colour cream(0xfff5eee5), gold(0xffe1bc8c), secondary(0xffc5b6a5);
const juce::Colour charcoal(0xff1c1d1e), paper(0xff141617), trim(0xff504638);

enum class NoticeGroup { application, libraries, effectsAndArtwork, typefaces };
enum class NoticeBundle { brand, fader, font };

struct Notice {
    int id;
    NoticeGroup group;
    const char* name;
    const char* license;
    const char* credit;
    const char* resource;
    NoticeBundle bundle = NoticeBundle::brand;
};

constexpr Notice notices[] {
    {3, NoticeGroup::application, "ROMnézia Designer QnD", "AGPL-3.0-only",
        "Firmware, sample data and original synth modules are external and retain their own terms.", "LICENSE"},
    {4, NoticeGroup::libraries, "JUCE", "Included license", "Application framework", "JUCELICENSE_md"},
    {9, NoticeGroup::libraries, "Tabula Sonora specification", "BSD-3-Clause",
        "Tabula Sonora contributors · Studio Bank parameter equations", "TabulaSonoraspecBSD3Clause_txt"},
    {5, NoticeGroup::libraries, "EmuSC / libEmuSC", "LGPL-2.1-or-later", "Håkon Skjelten and contributors", "EMUSCCOPYING_LESSER"},
    {6, NoticeGroup::libraries, "EmuSC GPL companion", "GPL license", "Companion notice for EmuSC", "EMUSCCOPYING"},
    {7, NoticeGroup::libraries, "Munt / mt32emu", "LGPL-2.1-or-later", "Munt contributors · LA Tones playback", "MUNTCOPYING_LESSER_txt"},
    {8, NoticeGroup::libraries, "Munt GPL companion", "GPL license", "Companion notice for Munt", "MUNTCOPYING_txt"},
    {20, NoticeGroup::libraries, "Munt SHA-1", "Included notice", "SHA-1 implementation by Micael Hildenborg", "MuntSHA1Notice_txt"},
    {19, NoticeGroup::libraries, "Steinberg VST3 SDK", "MIT", "Plug-in format support", "SteinbergVST3SDKMIT_txt"},
    {21, NoticeGroup::libraries, "Third-party libraries", "Multiple licenses", "Airwindows and other bundled dependencies", "ThirdPartyLibraryNotices_txt"},
    {18, NoticeGroup::effectsAndArtwork, "Authored effects", "MIT", "Independent effects DSP", "QnDAuthoredEffectsMIT_txt"},
#if QND_ENABLE_MOODX_PSX
    {17, NoticeGroup::effectsAndArtwork, "Console reverb", "Provenance notice", "MooD-X PSX software model", "MooDXPSX_txt"},
#endif
    {16, NoticeGroup::effectsAndArtwork, "Fader artwork", "AGPL-3.0-only", "Saddle, Console and Master artwork", "NOTICE_txt", NoticeBundle::fader},
    {10, NoticeGroup::typefaces, "Source Sans 3", "OFL-1.1", "Interface typography", "sourcesansOFL_txt", NoticeBundle::font},
    {11, NoticeGroup::typefaces, "Cinzel", "OFL-1.1", "Section headings", "cinzelOFL_txt", NoticeBundle::font},
    {12, NoticeGroup::typefaces, "Fraunces", "OFL-1.1", "ROMnézia wordmark", "frauncesOFL_txt", NoticeBundle::font},
    {13, NoticeGroup::typefaces, "Silkscreen", "OFL-1.1", "QnD badge and layer numbers", "silkscreenOFL_txt", NoticeBundle::font}
};

constexpr const char* licenseGroups[] {"Application", "Libraries and references", "Effects and artwork", "Typefaces"};
constexpr const char* topicGroups[] {"Overview", "Credits"};

struct Topic {
    int id, group;
    const char* name;
    const char* label;
    const char* heading;
    const char* description;
};

constexpr Topic topics[] {
    {1, 0, "Story", "The world behind QnD", "Gehenna 2035", "The story behind ROMnézia Designer QnD."},
    {15, 0, "Engine status & output", "Library and playback", "Engine status & output", "Library readiness, meters and performance controls."},
    {22, 0, "Research", "Reference systems", "Reference systems", "The historical systems studied for QnD."},
    {2, 1, "Instrument and artwork", "Creation and design", "Instrument and artwork", "The people behind QnD."},
    {23, 1, "Playback, effects and tools", "Engines and DSP", "Playback, effects and tools", "Engines, effects and frameworks used by QnD."},
    {24, 1, "Typography", "Typefaces and influences", "Typography", "The letterforms used across the instrument."},
};

juce::String originalNotice(const Notice& notice)
{
    int size = 0;
    const char* data = nullptr;
    switch (notice.bundle) {
    case NoticeBundle::brand: data = QndBrandData::getNamedResource(notice.resource, size); break;
    case NoticeBundle::fader: data = QndFaderData::getNamedResource(notice.resource, size); break;
    case NoticeBundle::font: data = QndFontData::getNamedResource(notice.resource, size); break;
    }
    return data != nullptr ? juce::String::fromUTF8(data, size) : juce::String("Notice unavailable.");
}

enum class BlockStyle { paragraph, heading, section, edition, clause, nested, credit, quote, rule };

struct NoticeBlock {
    BlockStyle style;
    juce::String text;
    juce::String prefix;
    juce::StringArray emphasis {};
};

juce::String visibleMarkdown(const juce::String& text)
{
    // The formatted view gives link labels a natural reading order. The original
    // view and clipboard keep the complete Markdown, including link destinations.
    juce::String result;
    int start = 0;
    for (;;) {
        const auto label = text.indexOfChar(start, '[');
        if (label < 0) break;
        const auto closeLabel = text.indexOfChar(label + 1, ']');
        if (closeLabel < 0) break;
        if (text[closeLabel + 1] != '(') {
            result += text.substring(start, closeLabel + 1);
            start = closeLabel + 1;
            continue;
        }
        const auto closeUrl = text.indexOfChar(closeLabel + 2, ')');
        if (closeUrl < 0) break;
        result += text.substring(start, label) + text.substring(label + 1, closeLabel);
        start = closeUrl + 1;
    }
    return result + text.substring(start);
}

bool isSectionName(const juce::String& line)
{
    constexpr const char* headings[] {
        "Preamble", "Terms and Conditions", "End of Terms and Conditions", "No Warranty",
        "How to Apply These Terms to Your New Programs", "How to Apply These Terms to Your New Libraries",
        "Definitions", "Permission & Conditions", "Termination", "Disclaimer",
        "MIT License", "BSD 3-Clause License"
    };
    return (line.startsWith("GNU ") && line.endsWith(" LICENSE"))
        || line.startsWith("SIL OPEN FONT LICENSE")
        || std::any_of(std::begin(headings), std::end(headings),
                       [&](const char* heading) { return line.equalsIgnoreCase(heading); });
}

bool isRule(const juce::String& line)
{
    return line.length() >= 5 && (line.containsOnly("=") || line.containsOnly("-"));
}

std::vector<NoticeBlock> formatNotice(const juce::String& source, int id)
{
    juce::StringArray lines;
    lines.addLines(source.replaceCharacter('\f', '\n'));
    const bool markdown = id == 4;
    std::vector<NoticeBlock> blocks;
    std::optional<NoticeBlock> pending;
    const auto flush = [&] {
        if (!pending) return;
        if (markdown) pending->text = visibleMarkdown(pending->text);
        blocks.push_back(std::move(*pending));
        pending.reset();
    };
    const auto start = [&](BlockStyle style, const juce::String& text, const juce::String& prefix = {}) {
        flush();
        pending = NoticeBlock {style, text, prefix};
    };

    for (int i = 0; i < lines.size(); ++i) {
        const auto& rawLine = lines[i];
        const auto line = rawLine.trim();
        if (line.isEmpty()) {
            flush();
            continue;
        }

        const int tokenEnd = line.indexOfAnyOf(" \t");
        const auto token = tokenEnd < 0 ? juce::String() : line.substring(0, tokenEnd);
        const auto suffix = token.getLastCharacter();
        const bool numbered = (suffix == '.' || suffix == ')') && token.length() > 1
            && token.dropLastCharacters(1).containsOnly("0123456789");
        const bool lettered = token.length() == 2 && suffix == ')' && token[0] >= 'a' && token[0] <= 'z';
        const bool agplHeading = id == 3 && numbered && rawLine.startsWith("  ") && !rawLine.startsWith("   ")
            && (i == 0 || lines[i - 1].trim().isEmpty()) && lines[i + 1].trim().isEmpty();

        if (markdown && (line.startsWith("## ") || line.startsWith("# "))) {
            const bool subsection = line.startsWith("## ");
            start(subsection ? BlockStyle::section : BlockStyle::heading, line.substring(subsection ? 3 : 2));
            flush();
        } else if (agplHeading || isSectionName(line) || (id == 21 && !isRule(line) && lines[i + 1].trim().containsOnly("=")
                    && lines[i + 1].trim().length() >= 5)) {
            if (id == 21 && lines[i + 1].trim().containsOnly("=") && lines[i + 1].trim().length() >= 5)
                ++i;
            start(agplHeading ? BlockStyle::section : BlockStyle::heading, line);
            flush();
        } else if (line.startsWith("Version ") || line.startsWith("Copyright ") || line.startsWith("51 Franklin Street")) {
            start(line.startsWith("Version ") ? BlockStyle::edition : BlockStyle::paragraph, line);
            flush();
        } else if (isRule(line)) {
            start(BlockStyle::rule, {});
            flush();
        } else if (markdown && line.startsWith("- ")) {
            start(BlockStyle::clause, line.substring(2), juce::String::fromUTF8("•"));
        } else if (!markdown && (lettered || (numbered && id != 3))) {
            start(lettered ? BlockStyle::nested : BlockStyle::clause, line.substring(tokenEnd).trimStart(), token);
        } else if (pending) {
            pending->text += " " + line;
        } else {
            start(BlockStyle::paragraph, line);
        }
    }
    flush();
    return blocks;
}

class NoticeBlockView final : public juce::Component {
public:
    explicit NoticeBlockView(const NoticeBlock& block)
        : style(block.style), text(block.text), prefix(block.prefix), emphasis(block.emphasis),
          font(designFont(block.style == BlockStyle::heading ? 18.0f : block.style == BlockStyle::section ? 16.5f
                          : block.style == BlockStyle::edition ? 14.0f : 16.0f,
                          block.style == BlockStyle::heading || block.style == BlockStyle::section
                              ? FontFace::uiStrong : FontFace::ui))
    {
        setTitle(style == BlockStyle::credit ? prefix + ". " + text
                                           : prefix.isEmpty() ? text : prefix + " " + text);
        if (style == BlockStyle::rule) setAccessible(false);
        setInterceptsMouseClicks(false, false);
    }

    int heightForWidth(int width)
    {
        if (style == BlockStyle::rule) return 1;
        indent = style == BlockStyle::quote ? 14 : (style == BlockStyle::nested ? 12 : 0);
        if (prefix.isNotEmpty() && style != BlockStyle::credit) indent += 28;
        juce::AttributedString paragraph;
        paragraph.setWordWrap(juce::AttributedString::WordWrap::byWord);
        paragraph.setLineSpacing(4.0f);
        if (style == BlockStyle::credit) {
            paragraph.append(prefix, designFont(16.0f, FontFace::uiStrong), cream);
            paragraph.append(juce::String::fromUTF8("  ·  "), font, secondary);
        }
        const auto textColour = style == BlockStyle::edition ? secondary : cream;
        int offset = 0;
        for (const auto& phrase : emphasis) {
            const auto start = text.indexOf(offset, phrase);
            if (start < 0) continue;
            paragraph.append(text.substring(offset, start), font, textColour);
            paragraph.append(phrase, designFont(font.getHeight(), FontFace::uiStrong), textColour);
            offset = start + phrase.length();
        }
        paragraph.append(text.substring(offset), font, textColour);
        layout.createLayout(paragraph, float(juce::jmax(1, width - indent)));
        const int textHeight = juce::jmax(juce::roundToInt(font.getHeight()), int(std::ceil(layout.getHeight())));
        return textHeight + (style == BlockStyle::quote ? 2 * quotePadding : 0);
    }

    void paint(juce::Graphics& g) override
    {
        if (style == BlockStyle::rule) {
            g.setColour(trim);
            g.fillRect(getLocalBounds());
            return;
        }
        auto textArea = getLocalBounds().withTrimmedLeft(indent);
        if (style == BlockStyle::quote) {
            g.setColour(gold);
            g.fillRect(0, quotePadding, 2, getHeight() - 2 * quotePadding);
            textArea = textArea.reduced(0, quotePadding);
        }
        if (prefix.isNotEmpty() && style != BlockStyle::credit) {
            g.setColour(cream);
            g.setFont(designFont(16.0f, FontFace::uiStrong));
            g.drawText(prefix, indent - 28, 0, 27, 21, juce::Justification::topLeft);
        }
        layout.draw(g, textArea.toFloat());
    }

    BlockStyle getStyle() const noexcept { return style; }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::staticText);
    }

private:
    BlockStyle style;
    juce::String text, prefix;
    juce::StringArray emphasis;
    juce::Font font;
    juce::TextLayout layout;
    static constexpr int quotePadding = 5;
    int indent = 0;
};

class NoticeLabel final : public juce::Label {
public:
    NoticeLabel(float size, FontFace face, juce::Colour colour)
    {
        setFont(designFont(size, face));
        setColour(juce::Label::textColourId, colour);
    }
    void paint(juce::Graphics& g) override
    {
        g.setFont(getFont());
        g.setColour(findColour(juce::Label::textColourId));
        g.drawFittedText(getText(), getLocalBounds(), juce::Justification::centredLeft, 2, 1.0f);
    }
};

class ReaderRow final : public juce::TextButton {
public:
    ReaderRow(const juce::String& prefix, int rowId, int rowGroup, const char* name, const char* description)
        : juce::TextButton(juce::String::fromUTF8(name)), id(rowId), group(rowGroup),
          descriptor(juce::String::fromUTF8(description))
    {
        setComponentID(prefix + juce::String(id));
        setTitle(getButtonText());
        setDescription(descriptor);
        setClickingTogglesState(false);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        auto area = getLocalBounds().reduced(1);
        const bool selected = getToggleState();
        if (selected || highlighted || down) {
            g.setColour(selected ? juce::Colour(0xff382f24) : juce::Colour(0xff282827));
            g.fillRoundedRectangle(area.toFloat(), 4.0f);
            if (selected) {
                g.setColour(gold);
                g.fillRoundedRectangle(juce::Rectangle<float>(float(area.getX()), float(area.getY()), 3.0f, float(area.getHeight())), 1.0f);
            }
        }
        if (hasKeyboardFocus(false)) {
            g.setColour(gold);
            g.drawRoundedRectangle(area.toFloat(), 4.0f, 1.0f);
        }
        area = area.reduced(8, 3);
        g.setFont(designFont(15.0f, FontFace::uiStrong));
        g.setColour(cream);
        g.drawFittedText(getButtonText(), area.removeFromTop(19), juce::Justification::centredLeft, 1, 1.0f);
        g.setFont(designFont(12.0f));
        g.setColour(secondary);
        g.drawFittedText(descriptor, area, juce::Justification::centredLeft, 1, 1.0f);
    }

    void focusGained(FocusChangeType cause) override
    {
        juce::TextButton::focusGained(cause);
        if (reveal) reveal(*this);
    }

    const int id, group;
    const juce::String descriptor;
    std::function<void(const ReaderRow&)> reveal;
};

}

class FormattedAboutBody final : public juce::Component {
public:
    FormattedAboutBody(const juce::String& id, const juce::String& title)
    {
        setComponentID(id);
        setTitle(title);
    }

    void setBlocks(const std::vector<NoticeBlock>& content, int maximumColumnWidth)
    {
        columnWidth = maximumColumnWidth;
        blocks.clear();
        for (const auto& block : content) {
            blocks.push_back(std::make_unique<NoticeBlockView>(block));
            addAndMakeVisible(*blocks.back());
        }
        previousWidth = -1;
    }

    void fit(int width)
    {
        if (width <= 0 || width == previousWidth) return;
        previousWidth = width;
        const int column = juce::jmax(1, juce::jmin(columnWidth, width - 10));
        int y = 10;
        BlockStyle previous = BlockStyle::paragraph;
        for (const auto& block : blocks) {
            const auto style = block->getStyle();
            if (style == BlockStyle::edition && previous == BlockStyle::heading) y -= 5;
            if (style == BlockStyle::section) y += 4;
            const int height = block->heightForWidth(column);
            block->setBounds(0, y, column, height);
            y += height + (style == BlockStyle::credit ? 3 : 10);
            if (style == BlockStyle::heading || style == BlockStyle::section) y -= 4;
            previous = style;
        }
        setSize(width, y);
    }

private:
    std::vector<std::unique_ptr<NoticeBlockView>> blocks;
    int columnWidth = 600;
    int previousWidth = -1;
};

class AboutPanel::Reader final : public juce::Component {
public:
    Reader(bool showLicenses, const std::function<void(int)>& selectEntry)
        : licenses(showLicenses), prefix(licenses ? "about.license." : "about.information."),
          documentBody(prefix + "body", licenses ? "Full license text" : "About topic text")
    {
        setComponentID(prefix + "reader");
        setTitle(licenses ? "Licenses & Notices" : "Overview & Credits");
        index.setComponentID(prefix + "index");
        index.setTitle(licenses ? "License documents" : "About topics");
        document.setComponentID(prefix + "document");
        document.setTitle(licenses ? "Formatted license document" : "Formatted about document");
        document.setWantsKeyboardFocus(true);
        heading.setComponentID(prefix + "heading");
        allNotices.setComponentID(prefix + "all");
        allNotices.setButtonText(licenses ? "All notices" : "All topics");
        copy.setComponentID(prefix + "copy");
        originalView.setComponentID(prefix + "view-original");
        original.setComponentID(prefix + "original");
        original.setTitle("Original license text");
        original.setFont(designFont(15.0f));
        original.setMultiLine(true, true);
        original.setReadOnly(true);
        original.setCaretVisible(false);
        original.setScrollbarsShown(true);
        original.setIndents(5, 8);
        original.setBorder(juce::BorderSize<int>(0));
        original.setColour(juce::TextEditor::backgroundColourId, paper);
        original.setColour(juce::TextEditor::outlineColourId, paper);
        original.setColour(juce::TextEditor::focusedOutlineColourId, gold);
        original.setColour(juce::TextEditor::textColourId, cream);
        for (auto* viewport : {&index, &document}) {
            viewport->setScrollBarsShown(true, false);
            viewport->setScrollBarThickness(10);
            viewport->getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, secondary);
            addAndMakeVisible(*viewport);
        }
        index.setViewedComponent(&indexContent, false);
        document.setViewedComponent(&documentBody, false);
        document.setSingleStepSizes(22, 22);

        const size_t groupCount = licenses ? std::size(licenseGroups) : std::size(topicGroups);
        for (size_t i = 0; i < groupCount; ++i) {
            auto& group = groups[i];
            group.setText(licenses ? licenseGroups[i] : topicGroups[i], juce::dontSendNotification);
            indexContent.addAndMakeVisible(group);
        }
        const auto addRow = [&](int id, int group, const char* name, const char* descriptor) {
            auto row = std::make_unique<ReaderRow>(prefix, id, group, name, descriptor);
            row->reveal = [this](const ReaderRow& button) { reveal(button); };
            row->onClick = [this, selectEntry, id] {
                selectEntry(id);
                if (allNotices.isShowing()) allNotices.grabKeyboardFocus();
            };
            indexContent.addAndMakeVisible(*row);
            rows.push_back(std::move(row));
        };
        if (licenses) {
            for (const auto& notice : notices)
                addRow(notice.id, int(notice.group), notice.name, notice.license);
        } else {
            for (const auto& topic : topics)
                addRow(topic.id, topic.group, topic.name, topic.label);
        }
        for (auto* c : std::array<juce::Component*, 8>{&licenseName, &heading, &credit, &allNotices,
                                                     &copy, &originalView, &copied, &original})
            addChildComponent(*c);
        allNotices.onClick = [this] {
            showIndex = true;
            resized();
            if (auto* selected = selectedRow(); selected != nullptr && selected->isShowing())
                selected->grabKeyboardFocus();
        };
        copy.onClick = [this] {
            juce::SystemClipboard::copyTextToClipboard(source);
            copied.setText("Copied", juce::dontSendNotification);
        };
        originalView.onClick = [this] {
            showOriginal = !showOriginal;
            originalView.setButtonText(showOriginal ? "Formatted text" : "Original text");
            if (showOriginal) {
                original.setText(source, false);
                original.moveCaretToTop(false);
            }
            resized();
        };
    }

    void openNotice(int id)
    {
        if (selected != id) {
            const auto* notice = std::find_if(std::begin(notices), std::end(notices),
                                              [id](const Notice& item) { return item.id == id; });
            jassert(notice != std::end(notices));
            if (notice == std::end(notices)) return;
            source = originalNotice(*notice);
            auto description = juce::String::fromUTF8(notice->credit);
            if (notice->group == NoticeGroup::typefaces && RpgNumericReadout::available())
                description += ". PK numerals use local RM2000 artwork with redistribution pending.";
            setDocument(id, notice->license, juce::String::fromUTF8(notice->name), description,
                        formatNotice(source, id));
        }
        showDocument();
    }

    void openTopic(const Topic& topic, const std::vector<NoticeBlock>& blocks, juce::Image artwork)
    {
        portrait = std::move(artwork);
        setDocument(topic.id, topicGroups[topic.group], juce::String::fromUTF8(topic.heading),
                    juce::String::fromUTF8(topic.description), blocks, topic.id == 1 ? 520 : 600);
        showDocument();
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(paper);
        g.fillRect(getLocalBounds());
        if (index.isVisible()) {
            g.setColour(charcoal);
            g.fillRect(index.getBounds());
            if (!isCompact()) {
                g.setColour(trim);
                g.drawVerticalLine(index.getRight() - 1, 0.0f, float(getHeight()));
            }
        }
        g.setColour(trim);
        if (document.isVisible() || original.isVisible())
            g.drawHorizontalLine(document.getY(), float(document.getX()), float(document.getRight()));
        g.drawHorizontalLine(0, 0.0f, float(getWidth()));
        if (heading.isVisible() && portrait.isValid())
            g.drawImageWithin(portrait, portraitArea.getX(), portraitArea.getY(), portraitArea.getWidth(),
                              portraitArea.getHeight(), juce::RectanglePlacement::centred);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        if (area.isEmpty()) return;
        const bool compact = isCompact();
        const bool indexVisible = !compact || showIndex;
        const bool textVisible = !compact || !showIndex;
        index.setVisible(indexVisible);
        if (indexVisible) {
            index.setBounds(compact ? area : area.removeFromLeft(222));
            fitIndex();
        }
        document.setVisible(textVisible && !showOriginal);
        original.setVisible(textVisible && showOriginal);
        allNotices.setVisible(textVisible && compact);
        for (auto* c : std::array<juce::Component*, 3>{&licenseName, &heading, &credit})
            c->setVisible(textVisible);
        for (auto* c : std::array<juce::Component*, 3>{&copy, &originalView, &copied})
            c->setVisible(textVisible && licenses);
        if (!textVisible) {
            repaint();
            return;
        }

        area.reduce(18, 14);
        if (compact) {
            allNotices.setBounds(area.removeFromTop(28).removeFromLeft(102));
            area.removeFromTop(9);
        }
        const int imageInset = portrait.isValid() && area.getWidth() >= 410 ? 74 : 0;
        portraitArea = imageInset > 0 ? area.withX(area.getRight() - 62).withWidth(62).withHeight(62)
                                      : juce::Rectangle<int>{};
        licenseName.setBounds(area.removeFromTop(19).withTrimmedRight(imageInset));
        const int titleHeight = juce::GlyphArrangement::getStringWidth(heading.getFont(), heading.getText())
            > area.getWidth() - imageInset ? 62 : 38;
        heading.setBounds(area.removeFromTop(titleHeight).withTrimmedRight(imageInset));
        const int creditHeight = juce::GlyphArrangement::getStringWidth(credit.getFont(), credit.getText())
            > area.getWidth() - imageInset ? 36 : 22;
        credit.setBounds(area.removeFromTop(creditHeight).withTrimmedRight(imageInset));
        area.removeFromTop(10);
        if (licenses) {
            auto actions = area.removeFromBottom(33);
            area.removeFromBottom(9);
            copy.setBounds(actions.removeFromLeft(85));
            actions.removeFromLeft(7);
            originalView.setBounds(actions.removeFromLeft(115));
            actions.removeFromLeft(10);
            copied.setBounds(actions);
        }
        document.setBounds(area);
        original.setBounds(area);
        documentBody.fit(document.getWidth() - document.getScrollBarThickness());
        repaint();
    }

private:
    void setDocument(int id, const juce::String& category, const juce::String& title,
                     const juce::String& description, const std::vector<NoticeBlock>& blocks,
                     int maximumColumnWidth = 600)
    {
        selected = id;
        documentBody.setBlocks(blocks, maximumColumnWidth);
        licenseName.setText(category, juce::dontSendNotification);
        heading.setText(title, juce::dontSendNotification);
        credit.setText(description, juce::dontSendNotification);
        for (const auto& row : rows)
            row->setToggleState(row->id == id, juce::dontSendNotification);
    }

    void showDocument()
    {
        showOriginal = showIndex = false;
        originalView.setButtonText("Original text");
        copied.setText({}, juce::dontSendNotification);
        resized();
        document.setViewPosition(0, 0);
        if (auto* row = selectedRow()) reveal(*row);
    }

    bool isCompact() const noexcept { return getWidth() < 650; }

    ReaderRow* selectedRow() const
    {
        const auto row = std::find_if(rows.begin(), rows.end(), [this](const auto& item) {
            return item->id == selected;
        });
        return row != rows.end() ? row->get() : nullptr;
    }

    void reveal(const ReaderRow& row)
    {
        const auto top = index.getViewPositionY();
        const auto height = index.getMaximumVisibleHeight();
        if (row.getY() < top)
            index.setViewPosition(0, row.getY());
        else if (row.getBottom() > top + height)
            index.setViewPosition(0, row.getBottom() - height);
    }

    void fitIndex()
    {
        const int width = index.getWidth() - index.getScrollBarThickness();
        int y = 12;
        int previous = -1;
        for (const auto& row : rows) {
            const int group = row->group;
            if (group != previous) {
                if (previous >= 0) y += 10;
                groups[size_t(group)].setBounds(14, y, width - 24, 20);
                y += 23;
                previous = group;
            }
            row->setBounds(7, y, width - 12, 41);
            y += 42;
        }
        indexContent.setSize(width, y + 7);
    }

    const bool licenses;
    const juce::String prefix;
    juce::Component indexContent;
    FormattedAboutBody documentBody;
    juce::Viewport index, document;
    std::array<NoticeLabel, 4> groups {{
        {13.0f, FontFace::uiStrong, secondary}, {13.0f, FontFace::uiStrong, secondary},
        {13.0f, FontFace::uiStrong, secondary}, {13.0f, FontFace::uiStrong, secondary}
    }};
    std::vector<std::unique_ptr<ReaderRow>> rows;
    NoticeLabel licenseName {14.0f, FontFace::uiStrong, gold};
    NoticeLabel heading {32.0f, FontFace::expressive, cream};
    NoticeLabel credit {16.0f, FontFace::ui, secondary};
    NoticeLabel copied {13.0f, FontFace::ui, secondary};
    juce::TextButton allNotices {"All notices"}, copy {"Copy text"}, originalView {"Original text"};
    juce::TextEditor original;
    juce::String source;
    juce::Image portrait;
    juce::Rectangle<int> portraitArea;
    int selected = 0;
    bool showOriginal = false;
    bool showIndex = false;
};

AboutPanel::AboutPanel()
{
    setComponentID("about.panel");
    setTitle("About ROMnezia Designer QnD");
    setWantsKeyboardFocus(true);
#if QND_ENABLE_SUPPLIED_COIN_ARTWORK
    coin = juce::ImageCache::getFromMemory(QndBrandData::gehennacoin_png, QndBrandData::gehennacoin_pngSize);
    portrait = juce::ImageCache::getFromMemory(QndBrandData::creatorcoin_png, QndBrandData::creatorcoin_pngSize);
#endif
    addAndMakeVisible(close);
    close.setComponentID("about.close");
    close.onClick = [this] { if (onClose) onClose(); };
    for (auto* navigation : {&overview, &licenses}) {
        addAndMakeVisible(*navigation);
        navigation->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff382f24));
        navigation->setColour(juce::TextButton::textColourOnId, gold);
    }
    overview.setComponentID("about.overview");
    overview.onClick = [this] { showInformation(activeInformation); };
    licenses.setComponentID("about.licenses");
    licenses.onClick = [this] { showLicense(activeLicense); };
#if QND_HAS_USER_MANUAL
    addChildComponent(manualButton);
    manualButton.setComponentID("about.manual.open");
    manualButton.onClick = [this] {
        const auto pdf = cacheUserManual();
        if (pdf.existsAsFile() && pdf.startAsProcess()) return;
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
            "Could not open the user manual",
            pdf.existsAsFile() ? "Set a default PDF viewer and try again."
                               : "QnD could not write the PDF to your temporary folder.",
            "OK", this);
    };
#endif
    informationReader = std::make_unique<Reader>(false, [this](int id) { showInformation(id); });
    addChildComponent(*informationReader);
    licenseReader = std::make_unique<Reader>(true, [this](int id) { showLicense(id); });
    addChildComponent(*licenseReader);
    showInformation(1);
}

AboutPanel::~AboutPanel() = default;

void AboutPanel::setLibraryStatus(const juce::String& status)
{
    if (libraryStatus == status) return;
    libraryStatus = status;
    if (!readingLicense && activeInformation == 15) showInformation(15);
}

void AboutPanel::showReader(bool licensesSelected)
{
    readingLicense = licensesSelected;
    overview.setToggleState(!licensesSelected, juce::dontSendNotification);
    licenses.setToggleState(licensesSelected, juce::dontSendNotification);
    informationReader->setVisible(!licensesSelected);
    licenseReader->setVisible(licensesSelected);
#if QND_HAS_USER_MANUAL
    manualButton.setVisible(true);
#endif
    resized();
    repaint();
}

void AboutPanel::showLicense(int id)
{
    activeLicense = id;
    showReader(true);
    licenseReader->openNotice(id);
}

void AboutPanel::showInformation(int id)
{
    const auto* topic = std::find_if(std::begin(topics), std::end(topics),
                                     [id](const Topic& item) { return item.id == id; });
    if (topic == std::end(topics)) return;
    activeInformation = id;
    showReader(false);

    std::vector<NoticeBlock> content;
    const auto section = [&](const char* title) {
        content.push_back({BlockStyle::heading, juce::String::fromUTF8(title), {}});
    };
    const auto paragraph = [&](juce::String text, juce::StringArray emphasis = {}) {
        content.push_back({BlockStyle::paragraph, std::move(text), {}, std::move(emphasis)});
    };
    const auto credit = [&](const char* name, const char* contribution) {
        content.push_back({BlockStyle::credit, juce::String::fromUTF8(contribution), juce::String::fromUTF8(name)});
    };
    switch (activeInformation) {
    case 1:
        paragraph(juce::String::fromUTF8(
            "I’m Gergely Szalay. I build instruments and tell stories. Gehenna 2035 is the story I tell "
            "through the things I make. Gehenna Audio is the name I release my instruments under, and "
            "it has a place in that world too."), {"Gehenna 2035", "Gehenna Audio"});
        paragraph(juce::String::fromUTF8(
            "ROMnézia began with a question about how the MIDI in my favourite old games was supposed "
            "to sound. In Gehenna 2035, the instrument gets a second life."));
        content.push_back({BlockStyle::heading,
            "When do you stop hearing a piano? "
            "What do you hear in its place?\n"
            "At what point does it become an instrument of its own?", {}});
        content.push_back({BlockStyle::quote, juce::String::fromUTF8(
            "“Everybody sees whatever they want to see, whenever they are ready to see it.”"), {}});
        paragraph(juce::String::fromUTF8(
            "That’s a nod to confirmation bias, a bit of satire, and part of how I work."));
        paragraph(juce::String::fromUTF8(
            "QnD’s playback engine tries to behave like the machines I studied. With Audio-Warhol, you generate the "
            "starting noise and choose how much of the original sound to leave out during fitting.\n"
            "I think of it as chiptuning a sample. You can play the approximation or listen to the "
            "difference between it and the original."), {"Audio-Warhol"});
        break;
    case 2:
        credit("Gergely Szalay", "Storyteller, instrument designer and developer. Created QnD, its interface, effects and Designer presets, and supplied the brand artwork.");
        credit("Gehenna Audio", "Product vendor.");
        credit("OpenAI Codex", "Assisted with research, development and testing.");
        break;
    case 23:
        credit("ADEL", "The common playback interface for QnD’s tone engines.");
        credit("Håkon Skjelten and the EmuSC contributors", "libEmuSC, adapted for 55 Series playback.");
        credit("Munt contributors", "The mt32emu engine behind LA Tones playback.");
        credit("Tabula Sonora contributors", "The reference equations QnD adapts for Studio Bank.");
        credit("Chris Johnson / Airwindows", "The saturation stage adapted for Drive Cabinet.");
        credit("Olivier Galibert / MAME", "SWP00 arithmetic adapted for Experimental Oboe.");
#if QND_ENABLE_MOODX_PSX
        credit("MooD-X PSX", "The software model behind the optional Console reverb.");
#endif
        credit("JUCE contributors", "The audio and interface framework.");
        credit("Steinberg", "The SDK that lets QnD run as a VST3 instrument.");
        break;
    case 24:
        paragraph(juce::String::fromUTF8(
            "The é in ROMnézia and the bitmap typography of RPG Maker shaped the instrument's visual identity."));
        credit("Source Sans 3 / Adobe", "Interface text.");
        credit("Cinzel Project Authors", "Section headings.");
        credit("Fraunces Project Authors", "The ROMnézia wordmark.");
        credit("Silkscreen Project Authors", "The QnD badge and layer numbers.");
        credit("RPG Maker bitmap typography", "Inspiration for QnD’s pixel lettering.");
        break;
    case 22:
        paragraph(juce::String::fromUTF8(
            "ROMnézia QnD is an independent project and is not affiliated with, sponsored by, or endorsed by "
            "Roland Corporation, Microsoft Corporation, or Yamaha Corporation."));
        paragraph("Roland, Microsoft, Yamaha and referenced product names are trademarks of their respective owners. "
                  "Product names are used solely to identify the systems studied or emulated.");
        break;
    case 15:
        section("Play and layer");
        paragraph("Build programs with up to eight sounds, six effects per layer and four shared Master effects. "
                  "Browse the Factory and Roadside Bureau banks to get started.");
        section("Sound library");
        paragraph(libraryStatus);
        paragraph("Programs reopen with their exact sounds. Open Details to check which envelope and MIDI controls a sound supports. "
                  "Experimental Oboe Details shows the key range for the active library and its MIDI controls.");
        section("Master meter");
        paragraph("The Master rails show delivered left and right output. PK shows held sample peaks. RMS shows average level, "
                  "and GR shows limiter gain reduction. Click the meter to clear peak history.");
        section("Gain and limiter");
        paragraph("AMP and Volume set the level before the limiter. Init opens at AMP +24 dB and Volume -24 dB. "
                  "Adjust LIM to set its threshold or switch it off. Saved programs retain their settings.");
        section("Playback controls");
        paragraph("Use the folder icon to open the sound library. MIDI Panic stops notes and clears effect tails.");
        break;
    default: break;
    }
    const bool showPortrait = id == 1 || id == 2;
    informationReader->openTopic(*topic, content, showPortrait ? portrait : juce::Image{});
}

bool AboutPanel::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) {
        if (onClose) onClose();
        return true;
    }
    return false;
}

void AboutPanel::resized()
{
    auto available = getLocalBounds().reduced(12);
    card = available.withSizeKeepingCentre(juce::jmin(820, available.getWidth()), juce::jmin(640, available.getHeight()));
    const bool narrow = card.getWidth() < 650;
    const int headerHeight = narrow ? 116 : 80;
    auto navigation = card.reduced(18, 0).withTrimmedTop(narrow ? 72 : 23).withHeight(32);
    const int closeWidth = juce::jmin(90, navigation.getWidth() / 4);
    close.setBounds(navigation.removeFromRight(closeWidth));
    navigation.removeFromRight(6);
    const int tabWidth = juce::jlimit(0, 146, (navigation.getWidth() - 6) / 2);
    licenses.setBounds(navigation.removeFromRight(tabWidth));
    navigation.removeFromRight(6);
    overview.setBounds(navigation.removeFromRight(tabWidth));

    auto content = card.reduced(1, 0).withTrimmedTop(headerHeight).withTrimmedBottom(12);
#if QND_HAS_USER_MANUAL
    auto actions = content.removeFromTop(31).reduced(21, 0);
    manualButton.setBounds(actions.removeFromRight(juce::jmin(134, actions.getWidth())));
    content.removeFromTop(10);
#endif
    (readingLicense ? licenseReader : informationReader)->setBounds(content);
}

void AboutPanel::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::black.withAlpha(0.72f));
    g.setColour(charcoal);
    g.fillRoundedRectangle(card.toFloat(), 14.0f);
    g.setColour(gold);
    g.drawRoundedRectangle(card.toFloat().reduced(0.5f), 14.0f, 1.0f);
    const bool narrow = card.getWidth() < 650;
    int x = card.getX() + 18;
#if QND_ENABLE_SUPPLIED_COIN_ARTWORK
    {
        const juce::Graphics::ScopedSaveState clip(g);
        juce::Path disc;
        disc.addEllipse(float(x), float(card.getY() + 14), 46.0f, 46.0f);
        g.reduceClipRegion(disc);
        g.drawImageWithin(coin, x, card.getY() + 14, 46, 46, juce::RectanglePlacement::centred);
    }
    x += 57;
#endif
    const int right = narrow ? card.getRight() - 18 : overview.getX() - 12;
    g.setColour(cream);
    g.setFont(designFont(29.0f, FontFace::expressive));
    g.drawFittedText(juce::String::fromUTF8("ROMnézia"), {x, card.getY() + 12, right - x, 30},
                     juce::Justification::centredLeft, 1);
    g.setColour(secondary);
    g.setFont(designFont(14.0f));
    g.drawFittedText("Designer QnD  /  " QND_VERSION_LABEL, {x, card.getY() + 42, right - x, 17},
                     juce::Justification::centredLeft, 1);
    if (juce::StringRef(JucePlugin_VersionString) == juce::StringRef("1.0.1")) {
        g.setFont(designFont(11.0f));
        g.drawFittedText("4 December 2026", {x, card.getY() + 59, right - x, 13},
                         juce::Justification::centredLeft, 1);
    }
}
}
