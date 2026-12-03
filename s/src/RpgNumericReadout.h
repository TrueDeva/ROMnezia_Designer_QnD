#pragma once
#include <juce_graphics/juce_graphics.h>

// Original glyph data is supplied privately at configure time, never in source.
#if __has_include("QndRpgNumericData.h")
 #include "QndRpgNumericData.h"
 #define QND_HAS_LOCAL_RPG_NUMERIC_DATA 1
#else
 #define QND_HAS_LOCAL_RPG_NUMERIC_DATA 0
#endif

namespace qnd {
class RpgNumericReadout {
public:
    static constexpr bool available() noexcept { return QND_HAS_LOCAL_RPG_NUMERIC_DATA != 0; }

    bool draw(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> bounds,
              int baseline, juce::Colour colour)
    {
#if QND_HAS_LOCAL_RPG_NUMERIC_DATA
        constexpr int scale = 3, capacity = 128;
        const auto normalized = text.replace(juce::String::charToString(0x2212), "-");
        if (normalized.isEmpty() || normalized.length() > 8) return false;
        if (normalized != cachedText || colour != cachedColour || !image.isValid()) {
            int cursor = 0, left = capacity, right = 0;
            for (auto c : normalized) {
                const auto* item = lookup(c);
                if (item == nullptr) return false;
                for (int y = 0; y < local_rpg::height; ++y)
                    for (int x = 0; x < item->width; ++x)
                        if ((item->rows[size_t(y)] & (1u << (item->width - 1 - x))) != 0) {
                            left = juce::jmin(left, cursor + x * scale);
                            right = juce::jmax(right, cursor + (x + 1) * scale);
                        }
                cursor += item->advance * scale;
            }
            if (left >= right || right > capacity) return false;
            if (!image.isValid()) image = juce::Image(juce::Image::ARGB, capacity, local_rpg::height * scale, true);
            image.clear(image.getBounds());
            juce::Graphics pixels(image);
            pixels.setColour(colour);
            cursor = 0;
            for (auto c : normalized) {
                const auto* item = lookup(c);
                for (int y = 0; y < local_rpg::height; ++y)
                    for (int x = 0; x < item->width; ++x)
                        if ((item->rows[size_t(y)] & (1u << (item->width - 1 - x))) != 0)
                            pixels.fillRect(cursor + x * scale, y * scale, scale, scale);
                cursor += item->advance * scale;
            }
            inkLeft = left;
            inkWidth = right - left;
            cachedText = normalized;
            cachedColour = colour;
        }
        if (inkWidth > bounds.getWidth()) return false;
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(bounds);
        g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
        g.drawImageAt(image, bounds.getX() + (bounds.getWidth() - inkWidth) / 2 - inkLeft,
                      bounds.getY() + baseline - local_rpg::baseline * scale);
        return true;
#else
        juce::ignoreUnused(g, text, bounds, baseline, colour);
        return false;
#endif
    }

private:
#if QND_HAS_LOCAL_RPG_NUMERIC_DATA
    static const local_rpg::Glyph* lookup(juce::juce_wchar c) noexcept
    {
        for (const auto& item : local_rpg::glyphs)
            if (c == static_cast<juce::juce_wchar>(item.character)) return &item;
        return nullptr;
    }
    juce::Image image;
    juce::String cachedText;
    juce::Colour cachedColour;
    int inkLeft = 0, inkWidth = 0;
#endif
};
} // namespace qnd
