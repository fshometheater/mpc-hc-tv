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
// (%) and its distance from the top and bottom (288-line script pixels) at 2.00:1, 2.40:1 and 2.60:1. The style's own ones count up to
// 1.85:1. -1: not set (2.40: as the style's own; the others: on the line through those two)
constexpr double kSubtitleShapes[] = { 1.85, 2.00, 2.40, 2.60 };
inline std::atomic<int> g_subtitleShapeSize[3] { -1, -1, -1 }, g_subtitleShapeMargin[3] { -1, -1, -1 };
// own: the style's own value, in units of 1 / unit of the set ones. Between the shapes it changes with the area's height, wider than
// 2.60:1 it stays. (Lines in the black bars of a whole screen have the screen as their area)
inline double SubtitleShapeValue(const std::atomic<int> (&shapeSet)[3], double own, double unit, double width, double height)
{
    const int set[] = { shapeSet[0], shapeSet[1], shapeSet[2] };
    if (width <= 0.0 || height <= 0.0 || (set[0] < 0 && set[1] < 0 && set[2] < 0)) {
        return own;
    }
    double at[4] = { own, 0.0, set[1] < 0 ? own : set[1] * unit, 0.0 };
    const double share = (1.0 / kSubtitleShapes[0] - 1.0 / kSubtitleShapes[1]) / (1.0 / kSubtitleShapes[0] - 1.0 / kSubtitleShapes[2]);
    at[1] = set[0] < 0 ? at[0] + (at[2] - at[0]) * share : set[0] * unit;
    at[3] = set[2] < 0 ? std::max(0.0, at[2] + (at[2] - at[0]) * 0.2) : set[2] * unit;
    const double h = height / width;
    for (int i = 0; i < 4; i++) {
        const double here = 1.0 / kSubtitleShapes[i];
        if (h >= here) {
            if (i == 0) {
                return at[0];
            }
            const double before = 1.0 / kSubtitleShapes[i - 1];
            return at[i] + (at[i - 1] - at[i]) * (h - here) / (before - here);
        }
    }
    return at[3];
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
