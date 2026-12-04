#pragma once

#include <QndConsoleData.h>
#include <juce_graphics/juce_graphics.h>
#include <array>
#include <string_view>

namespace qnd::consoleFinish {

constexpr int emptyLayer = 0;
constexpr int slate = 9;
constexpr int master = 10;
constexpr int cornerMargin = 10;

constexpr int versionPlaqueWidth = 146;
constexpr int versionPlaqueHeight = 21;

enum class Face { library, layers, masterEffects, piano };
enum class Card { active, bypassed, empty };

// Native images may own Direct3D resources. Release them during the JUCE GUI
// shutdown, while the host is outside Windows' DLL detach/loader lock.
struct Artwork : juce::DeletedAtShutdown {
    juce::Image chassis = juce::ImageCache::getFromMemory(QndConsoleData::console_chassis_png,
                                                          QndConsoleData::console_chassis_pngSize);
    juce::Image panels = juce::ImageCache::getFromMemory(QndConsoleData::console_panels_png,
                                                         QndConsoleData::console_panels_pngSize);
    juce::Image layerPanels = juce::ImageCache::getFromMemory(QndConsoleData::console_layer_panels_png,
                                                              QndConsoleData::console_layer_panels_pngSize);
    juce::Image versionPlaque = juce::ImageCache::getFromMemory(QndConsoleData::console_version_plaque_png,
                                                               QndConsoleData::console_version_plaque_pngSize);
    std::array<juce::Image, master + 1> corners;

    Artwork()
    {
        const auto atlas = juce::ImageCache::getFromMemory(QndConsoleData::console_hot_elbows_png,
                                                            QndConsoleData::console_hot_elbows_pngSize);
        for (int i = 0; i <= master; ++i)
            corners[size_t(i)] = atlas.getClippedImage({138 * i, 0, 138, 144});
    }

    ~Artwork() override { clearSingletonInstance(); }
    JUCE_DECLARE_SINGLETON_INLINE(Artwork, false)
};

inline const Artwork& artwork()
{
    return *Artwork::getInstance();
}

inline void drawTile(juce::Graphics& g, const juce::Image& image,
                     juce::Rectangle<int> target, juce::Rectangle<int> source)
{
    juce::Graphics::ScopedSaveState state(g);
    g.setOpacity(1.f);
    g.drawImage(image, target.getX(), target.getY(), target.getWidth(), target.getHeight(),
                source.getX(), source.getY(), source.getWidth(), source.getHeight());
}

inline bool drawVersionPlaque(juce::Graphics& g, juce::Rectangle<float> bounds,
                              const juce::String& text)
{
    // The 4x Blender atlas starts with the seat, then two rows of eight tiles.
    constexpr std::string_view characters = "QnDvV0123456789.";
    constexpr int glyphRowTop = versionPlaqueHeight + 1;
    constexpr int pixelsPerUnit = 4, tileWidth = 12, tileHeight = 16, tilesPerRow = 8;
    constexpr float pitch = 1.78f;
    const auto& atlas = artwork().versionPlaque;
    if (atlas.getWidth() != pixelsPerUnit * versionPlaqueWidth
        || atlas.getHeight() != pixelsPerUnit * (glyphRowTop + 2 * tileHeight)
        || bounds.isEmpty() || text.isEmpty())
        return false;

    const auto advance = [](juce::juce_wchar character) {
        if (character == ' ') return 2.35f;
        if (character == '.') return 1.85f;
        return character == 'n' ? 5.f : 6.f;
    };
    float columns = 0.f;
    for (const auto character : text) {
        if (character != ' ' && (character >= 128
            || characters.find(static_cast<char>(character)) == std::string_view::npos))
            return false;
        columns += advance(character);
    }
    // The label ends in a digit. Its trailing column is only inter-glyph spacing.
    const float width = pitch * (columns - 1.f);
    if (width <= 0.f || bounds.getWidth() <= 14.f) return false;
    const float scale = juce::jmin(1.f, (bounds.getWidth() - 14.f) / width);
    float x = bounds.getCentreX() - .5f * width * scale;
    const float y = bounds.getCentreY() - .5f * tileHeight * scale;

    juce::Graphics::ScopedSaveState state(g);
    g.setOpacity(1.f);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    const auto seat = atlas.getClippedImage({0, 0, versionPlaqueWidth * pixelsPerUnit,
                                                 versionPlaqueHeight * pixelsPerUnit});
    g.drawImage(seat, bounds, juce::RectanglePlacement::stretchToFit);
    for (const auto character : text) {
        if (character != ' ') {
            const auto index = int(characters.find(static_cast<char>(character)));
            const auto glyph = atlas.getClippedImage({
                (index % tilesPerRow) * tileWidth * pixelsPerUnit,
                (glyphRowTop + (index / tilesPerRow) * tileHeight) * pixelsPerUnit,
                tileWidth * pixelsPerUnit, tileHeight * pixelsPerUnit});
            g.drawImage(glyph, {x - scale, y, tileWidth * scale, tileHeight * scale},
                        juce::RectanglePlacement::stretchToFit);
        }
        x += pitch * advance(character) * scale;
    }
    return true;
}

inline void drawChassis(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    const auto& image = artwork().chassis;
    if (image.isValid())
        drawTile(g, image, bounds, image.getBounds());
    else
        g.fillAll(juce::Colour(0xff141516));
}

inline void drawCorners(juce::Graphics& g, juce::Rectangle<int> bounds, int finish)
{
    if (bounds.isEmpty()) return;
    juce::Graphics::ScopedSaveState state(g);
    g.setOpacity(1.f);
    const auto& sprite = artwork().corners[size_t(finish)];
    constexpr float pixelsPerUnit = 3.f;
    for (bool lower : {false, true}) {
        const auto y = float(lower ? bounds.getBottom() : bounds.getY());
        const auto sy = (lower ? -1.f : 1.f) / pixelsPerUnit;
        for (bool right : {false, true}) {
            const auto x = float(right ? bounds.getRight() : bounds.getX());
            const auto sx = (right ? -1.f : 1.f) / pixelsPerUnit;
            g.drawImageTransformed(sprite, juce::AffineTransform::translation(
                -cornerMargin * pixelsPerUnit, -cornerMargin * pixelsPerUnit)
                .scaled(sx, sy).translated(x, y));
        }
    }
}

inline void drawSeam(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.setColour(juce::Colour(0xff18191a));
    g.drawRoundedRectangle(bounds.toFloat().expanded(.5f), 8.5f, 1.f);
}

inline void drawPanel(juce::Graphics& g, juce::Rectangle<int> bounds, Face face)
{
    // The fixed panels retain their authored light falloff as the editor resizes.
    static const std::array<juce::Rectangle<int>, 4> sources {{
        {20, 84, 320, 352}, {354, 84, 770, 352}, {579, 588, 545, 154}, {20, 750, 1104, 148}
    }};
    drawTile(g, artwork().panels, bounds, sources[size_t(face)]);
    drawSeam(g, bounds);
    drawCorners(g, bounds, face == Face::masterEffects ? master : slate);
}

inline void drawLayerPanel(juce::Graphics& g, juce::Rectangle<int> bounds, int finish, bool effects)
{
    const int row = finish * 154;
    const auto source = effects ? juce::Rectangle<int>{1104, row, 545, 154}
                                : juce::Rectangle<int>{0, row, 1104, 136};
    drawTile(g, artwork().layerPanels, bounds, source);
    drawSeam(g, bounds);
    drawCorners(g, bounds, finish);
}

inline void drawMasterCard(juce::Graphics& g, juce::Rectangle<int> bounds, Card state)
{
    drawTile(g, artwork().panels, bounds, {1140, 106 * int(state), 123, 106});
}

} // namespace qnd::consoleFinish
