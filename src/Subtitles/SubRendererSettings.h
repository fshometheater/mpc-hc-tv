#pragma once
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
