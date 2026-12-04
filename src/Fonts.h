#pragma once
#include <juce_graphics/juce_graphics.h>
#include <QndFontData.h>
#include <array>

namespace qnd {
enum class FontFace { ui, uiStrong, heading, expressive, pixel, pixelStrong };

// Keep native typefaces within the same GUI lifetime as JUCE's own font cache.
struct BundledTypefaces : juce::DeletedAtShutdown {
    const std::array<juce::Typeface::Ptr, 6> faces = [] {
      std::array<juce::Typeface::Ptr, 6> loaded {{
        juce::Typeface::createSystemTypefaceFor(QndFontData::SourceSans3Regular_otf, QndFontData::SourceSans3Regular_otfSize),
        juce::Typeface::createSystemTypefaceFor(QndFontData::SourceSans3Semibold_otf, QndFontData::SourceSans3Semibold_otfSize),
        juce::Typeface::createSystemTypefaceFor(QndFontData::Cinzel_ttf, QndFontData::Cinzel_ttfSize),
        juce::Typeface::createSystemTypefaceFor(QndFontData::Fraunces_ttf, QndFontData::Fraunces_ttfSize),
        juce::Typeface::createSystemTypefaceFor(QndFontData::SilkscreenRegular_ttf, QndFontData::SilkscreenRegular_ttfSize),
        juce::Typeface::createSystemTypefaceFor(QndFontData::SilkscreenBold_ttf, QndFontData::SilkscreenBold_ttfSize)
      }};
      // Pin the variable-font designs; platform defaults can select a thin instance.
      const std::array heading {juce::FontVariableSetting("wght", 600.0f)};
      const std::array expressive {juce::FontVariableSetting("wght", 600.0f),
                                  juce::FontVariableSetting("opsz", 32.0f),
                                  juce::FontVariableSetting("SOFT", 40.0f),
                                  juce::FontVariableSetting("WONK", 1.0f)};
      if (loaded[2] != nullptr) loaded[2] = loaded[2]->cloneWithVariableSettings(heading);
      if (loaded[3] != nullptr) loaded[3] = loaded[3]->cloneWithVariableSettings(expressive);
      return loaded;
    }();
    ~BundledTypefaces() override { clearSingletonInstance(); }
    JUCE_DECLARE_SINGLETON_INLINE(BundledTypefaces, false)
};

inline juce::Typeface::Ptr bundledTypeface(FontFace face)
{
    return BundledTypefaces::getInstance()->faces[static_cast<size_t>(face)];
}

inline juce::Font designFont(float size, FontFace face = FontFace::ui)
{
    return juce::Font(juce::FontOptions(bundledTypeface(face)).withHeight(size));
}
}
