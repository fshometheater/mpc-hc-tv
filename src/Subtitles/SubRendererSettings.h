#pragma once
#include <algorithm>
#include <atomic>
#include "OpenTypeLangTags.h"
#include "STSStyle.h"

class SubRendererSettings {
public:
    SubRendererSettings() {}
    virtual ~SubRendererSettings() {}

    STSStyle defaultStyle;
    bool overrideDefaultStyle = false;
    bool overrideAllStyles = false;
    bool sizeByWidth = false; // the player's own style is sized by the width of its area, not the height

    bool renderSSAUsingLibass = false;
    bool renderSRTUsingLibass = false;

    OpenTypeLang::HintStr openTypeLangHint = { 0 };
};

extern SubRendererSettings GetSubRendererSettings();

// The player's own style (TV Mode) by the shape of the area the lines are in, for scope films and films that change their shape: its size
// (%) and its distance from the top and bottom (288-line script pixels) in each of these shapes (CTvCurve). The first < 0: the style's own
// ones everywhere
constexpr double kSubtitleShapes[] = { 1.33, 1.43, 1.66, 1.78, 1.85, 2.00, 2.20, 2.39, 2.60, 2.76 };
constexpr int kSubtitleShapeCount = 10;
inline std::atomic<int> g_subtitleShapeSize[kSubtitleShapeCount] { -1 }, g_subtitleShapeMargin[kSubtitleShapeCount] { -1 };
// own: the style's own value, in units of 1 / unit of the set ones. Between the shapes it changes with the area's height, beyond the first
// and the last it stays. (Lines in the black bars of a whole screen have the screen as their area)
inline double SubtitleShapeValue(const std::atomic<int> (&values)[kSubtitleShapeCount], double own, double unit, double width, double height)
{
    if (width <= 0.0 || height <= 0.0 || values[0] < 0) {
        return own;
    }
    const double h = height / width;
    for (int i = 0; i < kSubtitleShapeCount; i++) {
        const double here = 1.0 / kSubtitleShapes[i];
        if (h >= here) {
            if (i == 0) {
                return values[0] * unit;
            }
            const double before = 1.0 / kSubtitleShapes[i - 1];
            return (values[i] + (values[i - 1] - values[i]) * (h - here) / (before - here)) * unit;
        }
    }
    return values[kSubtitleShapeCount - 1] * unit;
}
inline double SubtitleMarginFor(double margin, double unit, double width, double height)
{
    return SubtitleShapeValue(g_subtitleShapeMargin, margin, unit, width, height);
}
// What to multiply the font size by; percent: the style's own size (its font scale)
inline double SubtitleSizeFactor(double percent, double width, double height)
{
    return percent > 0.0 ? std::max(10.0, SubtitleShapeValue(g_subtitleShapeSize, percent, 1.0, width, height)) / percent : 1.0;
}

// An anamorphic lens (TV Mode's menu shape): the subtitles are laid out in a window this much wider than the screen and squeezed
// into it. What belongs to the picture grows with it; the player's own style keeps the size it has without a lens.
inline std::atomic<double> g_subtitleLens { 1.0 };
// The width the player's own style is sized by (sizeByWidth): its area's, but never more than the screen's own (a picture the lens
// widens past it, like a 2.39:1 film filling the screen, keeps the size it had letterboxed). The window's width includes the lens.
// Without a lens this is always the area's width.
inline double PlayerStyleWidth(double areaWidth, double windowWidth, double windowHeight)
{
    const double screen = windowWidth / g_subtitleLens;
    return areaWidth < screen ? areaWidth : (screen > windowHeight * 16.0 / 9.0 ? screen : (areaWidth < windowHeight * 16.0 / 9.0 ? areaWidth : windowHeight * 16.0 / 9.0));
}
