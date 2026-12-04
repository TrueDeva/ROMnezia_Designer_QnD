#pragma once

#include "../assets/controls/study76-master/Study76Glyphs.h"
#include "../assets/controls/study76-master/Study76StaticArt.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>

namespace qnd::study76 {
inline constexpr int style = 3;
inline constexpr float floorDb = -132.f;
inline constexpr int extraRows = 36;
inline constexpr int rows = 49 + extraRows;
inline constexpr int capHeight = 38;
inline constexpr float sourceWidth = 618.f, sourceHeight = 2021.f;
inline constexpr float extensionPixels = 766.f;
inline constexpr float ampFooterPixels = 122.f;
inline constexpr float extendedHeight = sourceHeight + extensionPixels + ampFooterPixels;
inline constexpr float ampOffset = ampFooterPixels / sourceHeight;
inline constexpr float originalBottomY = (art::outputLeftBottom.y1 + art::outputLeftBottom.y2) * .5f;
inline constexpr float sourceRowPitch = art::sourceRowPitch;
inline constexpr float topRowY = originalBottomY - 48.f * sourceRowPitch;
inline constexpr float footerStartY = originalBottomY + .5f * sourceRowPitch;
inline const juce::Colour blue {0xff45ccff}, mint {0xffcaf9ef}, amber {0xffffa13d};

inline juce::Rectangle<int> fittedFace(juce::Rectangle<int> available)
{
    const float scale = std::min(float(available.getWidth()) / sourceWidth,
                                 float(available.getHeight()) / extendedHeight);
    return available.withSizeKeepingCentre(juce::roundToInt(sourceWidth * scale),
                                           juce::roundToInt(extendedHeight * scale))
                    .withY(available.getY());
}

// The face is uniformly scaled. The original header and gain stop keep their
// positions. Only the original footer moves below the new guide groups.
class FaceGeometry {
public:
    explicit FaceGeometry(juce::Rectangle<float> bounds) : face(bounds) {}
    float y(float source) const
    {
        return railY(source) + (source >= footerStartY ? extension() : 0.f);
    }
    float railY(float source) const
    {
        return face.getY() + source * face.getHeight() * sourceHeight / extendedHeight;
    }
    float extension() const { return face.getHeight() * extensionPixels / extendedHeight; }
    float rowY(int row) const { return railY(topRowY + float(rows - 1 - row) * sourceRowPitch); }
    juce::Rectangle<float> region(float x1, float y1, float x2, float y2) const
    {
        return {face.getX() + x1 * face.getWidth(), y(y1), (x2 - x1) * face.getWidth(), y(y2) - y(y1)};
    }
    juce::Rectangle<float> stroke(float x1, float x2, float y1, float y2) const
    {
        return {face.getX() + x1 * face.getWidth(), railY(y1), (x2 - x1) * face.getWidth(), railY(y2) - railY(y1)};
    }

private:
    juce::Rectangle<float> face;
};

inline bool active(const juce::Component& control)
{
    return bool(control.getProperties()["qnd.study76"]);
}

inline std::optional<double> parseNumber(juce::String text)
{
    text = text.trim();
    if (text.endsWithIgnoreCase("dbfs")) text = text.dropLastCharacters(4).trimEnd();
    else if (text.endsWithIgnoreCase("db")) text = text.dropLastCharacters(2).trimEnd();
    if (text.startsWithChar('+')) text = text.substring(1);
    const auto* begin = text.toRawUTF8();
    const auto* end = begin + text.getNumBytesAsUTF8();
    double result = 0.0;
    const auto parsed = std::from_chars(begin, end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(result)) return {};
    return result;
}

inline int wheelDirection(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (event.mods.isAnyMouseButtonDown() || wheel.deltaY == 0.0f || wheel.isInertial) return 0;
    return wheel.deltaY > 0.0f ? 1 : -1;
}

inline constexpr float rowDb(int row)
{
    if (row <= 18 + extraRows) return floorDb + 2.0f * float(row);
    if (row <= 36 + extraRows) return -24.0f + float(row - 18 - extraRows);
    return -6.0f + 0.5f * float(row - 36 - extraRows);
}

inline int nearestRow(float db)
{
    int row = 0;
    while (row + 1 < rows && db >= (rowDb(row) + rowDb(row + 1)) * 0.5f) ++row;
    return row;
}

inline double volumeProportion(double db) noexcept
{
    const auto down = -juce::jlimit(double(floorDb), 0.0, db);
    const auto row = down <= 6.0 ? down * 2.0 : down <= 24.0 ? down + 6.0 : 30.0 + (down - 24.0) * .5;
    return 1.0 - row / double(rows - 1);
}

inline double volumeAtProportion(double position) noexcept
{
    const auto row = (1.0 - juce::jlimit(0.0, 1.0, position)) * double(rows - 1);
    return -(row <= 12.0 ? row * .5 : row <= 30.0 ? row - 6.0 : 24.0 + (row - 30.0) * 2.0);
}

// Numeric fields share the projected header and footer geometry of the plate.
inline juce::AffineTransform projectGlyphs(juce::Rectangle<float> rail, float anchorY)
{
    const float heightAtNativeAspect = rail.getHeight() * sourceHeight / extendedHeight;
    return juce::AffineTransform::scale(rail.getWidth(), heightAtNativeAspect)
        .translated(rail.getX(), FaceGeometry(rail).y(anchorY) - anchorY * heightAtNativeAspect);
}

inline void paintGlyph(juce::Graphics& g, glyphs::Shape shape, const juce::AffineTransform& transform,
                       juce::Colour colour, bool lit, float glow = 1.f)
{
    if (shape.count == 0) return;
    juce::Path path;
    for (size_t contourIndex = shape.first; contourIndex < size_t(shape.first) + shape.count; ++contourIndex) {
        const auto contour = glyphs::contours[contourIndex];
        if (contour.count < 3) continue;
        // Each source polygon is a solid luminous element. Orient the
        // contours alike so intersecting elements in a plus sign remain lit.
        float area = 0.f;
        for (size_t edge = 0; edge < contour.count; ++edge) {
            const auto a = glyphs::points[contour.first + edge];
            const auto b = glyphs::points[contour.first + (edge + 1) % contour.count];
            area += a.x * b.y - b.x * a.y;
        }
        const auto origin = glyphs::points[contour.first];
        path.startNewSubPath(origin.x, origin.y);
        for (size_t edge = 1; edge < contour.count; ++edge) {
            const auto point = glyphs::points[contour.first + (area > 0.f ? edge : contour.count - edge)];
            path.lineTo(point.x, point.y);
        }
        path.closeSubPath();
    }
    if (lit && glow > 0.f) {
        g.setColour(colour.withMultipliedAlpha(.13f * glow));
        g.strokePath(path, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved), transform);
    }
    g.setColour(colour.withMultipliedAlpha(lit ? 1.f : .045f));
    g.fillPath(path, transform);
}

inline void number(juce::Graphics& g, const glyphs::Role& role, juce::Rectangle<float> rail,
                   std::optional<double> value, juce::Colour colour, float glow = 1.f)
{
    constexpr std::array<unsigned, 10> masks {0x3f, 0x06, 0x5b, 0x4f, 0x66,
                                               0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    const auto transform = projectGlyphs(rail, role.anchorY);
    const int magnitude = value.has_value() ? juce::roundToInt(juce::jlimit(0.0, 99.9, std::abs(*value)) * 10.0) : 0;
    const std::array<unsigned, 3> lit {
        value.has_value() && magnitude >= 100 ? masks[size_t(magnitude / 100)] : 0u,
        value.has_value() ? masks[size_t(magnitude / 10 % 10)] : 0x40u,
        value.has_value() ? masks[size_t(magnitude % 10)] : 0x40u
    };
    for (size_t slot = 0; slot < role.digits.size(); ++slot)
        for (size_t segment = 0; segment < role.digits[slot].size(); ++segment)
            paintGlyph(g, role.digits[slot][segment], transform, colour, (lit[slot] & (1u << segment)) != 0, glow);
    paintGlyph(g, role.decimal, transform, colour, value.has_value(), glow);
    const bool negative = value.has_value() && magnitude > 0 && *value < 0.0;
    const bool positive = value.has_value() && magnitude > 0 && *value > 0.0 && role.plus.count > 0;
    paintGlyph(g, role.minus, transform, colour, negative, glow);
    paintGlyph(g, role.plus, transform, colour, positive, glow);
}

inline void idleNumber(juce::Graphics& g, const glyphs::Role& role, juce::Rectangle<float> rail,
                       juce::Colour colour)
{
    number(g, role, rail, std::nullopt, colour.withMultipliedAlpha(.4f), 0.f);
}
}
