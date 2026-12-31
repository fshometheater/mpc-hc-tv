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
// the scene. Their values are TvOpts, one for each point; here is what belongs together, what is in between, and the presets.
// (The popup that edits them: CTvMenu::RenderCurve)
enum class TvCurve { Size, Distance, Light };

class CTvCurve
{
public:
    // The row that opens the editor stands for the option of one of its points
    static bool IsRow(TvOpt opt) { return opt == TvOpt::SubSize240 || opt == TvOpt::SubMargin240 || opt == TvOpt::SubSceneDark; }
    static TvCurve OfRow(TvOpt opt) { return opt == TvOpt::SubSize240 ? TvCurve::Size : opt == TvOpt::SubMargin240 ? TvCurve::Distance : TvCurve::Light; }
    static LPCWSTR Name(TvCurve curve);

    static int Points(TvCurve curve) { return curve == TvCurve::Light ? 5 : 4; }
    static TvOpt Opt(TvCurve curve, int point);
    static double PointAt(TvCurve curve, int point); // the picture shape (width / height) or light (0 .. 1) it is for
    static CStringW AtText(TvCurve curve, double at); // "2.40:1", "5 %"
    static float X(TvCurve curve, double at);        // where that is on the axis, 0 .. 1 from the first to the last point
    static CStringW ValueText(TvCurve curve, int value);

    // The points' settings; -1 = not set, it follows the others. The first one of size and distance is the style's own, for 1.85:1
    static std::vector<int> Get(TvCurve curve);
    static void Put(TvCurve curve, const std::vector<int>& points); // (leaves the style's own one alone)
    static std::vector<int> Values(TvCurve curve, const std::vector<int>& points); // with what the ones that aren't set come to
    static int Value(TvCurve curve, int point) { return Values(curve, Get(curve))[point]; }
    static double ValueAt(TvCurve curve, double at);
    static int Step(TvCurve curve, int value, int dir); // the next value up or down
    static int Lowest(TvCurve curve);
    static int Highest(TvCurve curve);

    static int PresetCount(TvCurve curve);
    static LPCWSTR PresetName(TvCurve curve, int preset); // -1: "Custom"
    static std::vector<int> Preset(TvCurve curve, int preset); // its points, for the style's own size or distance as it is now
    static int CurrentPreset(TvCurve curve); // -1: none of them

    // The points last set by hand, kept to come back to from a preset; empty: none
    static std::vector<int> Custom(TvCurve curve);
    static void KeepCustom(TvCurve curve);   // the points as they are now, unless they are a preset's
    static void ForgetCustom();
};
