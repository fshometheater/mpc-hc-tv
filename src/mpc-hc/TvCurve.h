/*
 * TV mode for MPC-HC (personal fork).
 *
 * This file is part of MPC-HC.
 *
 * MPC-HC is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * MPC-HC is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include "TvMode.h"
#include <vector>

// The subtitle options that are a curve and not one number: size and distance by the shape of the picture, brightness by the light of
// the scene. A curve is a preset or custom points (its TvOpt: the preset, -1 = custom), at any of its stops: the shapes and lights that
// can have one. In between it goes straight, before the first and after the last point it stays the same.
// (The popup that edits them: CTvMenu::RenderCurve)
enum class TvCurve { Size, Distance, Light };

class CTvCurve
{
public:
    static bool IsCurve(TvOpt opt) { return opt == TvOpt::SubSizeCurve || opt == TvOpt::SubMarginCurve || opt == TvOpt::SubSceneCurve; }
    static TvCurve Of(TvOpt opt) { return opt == TvOpt::SubSizeCurve ? TvCurve::Size : opt == TvOpt::SubMarginCurve ? TvCurve::Distance : TvCurve::Light; }
    static LPCWSTR Name(TvCurve curve);

    static int Stops(TvCurve curve);
    static double StopAt(TvCurve curve, int stop);   // the picture shape (width / height) or light (0 .. 1)
    static int NearestStop(TvCurve curve, double at);
    static float X(TvCurve curve, double at);        // where that is on the axis, 0 .. 1 from the first to the last stop, which are evenly spread
    static CStringW AtText(TvCurve curve, double at, bool number = false); // "2.39", "5 %"; number: "5"
    static CStringW ValueText(TvCurve curve, int value, bool number = false);

    // One value for each stop, -1 = no point there. Size and distance always have one at 1.85: the style's own
    static std::vector<int> Points(TvCurve curve);
    static std::vector<int> Values(TvCurve curve);   // ... with what the stops without one come to
    static double ValueAt(TvCurve curve, double at);
    static bool IsOwn(TvCurve curve, int stop);      // the style's own size or distance: can be changed, not removed
    static bool CanRemove(TvCurve curve, int stop);
    static void SetPoint(TvCurve curve, int stop, int value); // -1: removes it. The curve becomes the custom one (not with the style's own)
    static int Step(TvCurve curve, int value, int dir); // the next value up or down
    static int Lowest(TvCurve curve);
    static int Highest(TvCurve curve);

    static int PresetCount(TvCurve curve);
    static LPCWSTR PresetName(TvCurve curve, int preset); // -1: "Custom"
    static int Preset(TvCurve curve);
    static void SetPreset(TvCurve curve, int preset);
    static bool HasCustom(TvCurve curve);            // points were set by hand once; they stay while a preset is used
    static void ForgetCustom();
};
