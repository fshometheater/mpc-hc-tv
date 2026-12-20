#pragma once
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
