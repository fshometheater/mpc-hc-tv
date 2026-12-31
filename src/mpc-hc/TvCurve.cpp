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

#include "stdafx.h"
#include "TvCurve.h"
#include "../SubPic/SubtitleLight.h"
#include "../Subtitles/SubRendererSettings.h"
#include <algorithm>
#include <cmath>

// Keep this file ASCII-only: MSVC reads sources without a BOM in the ANSI code page.

namespace
{
    struct ShapePreset {
        LPCWSTR name;
        double at240; // share of the style's own size or distance at 2.40:1, the other points follow; 0: nothing set
    };
    // "With the height": the same share of the picture's height in every shape
    const ShapePreset kSizePresets[] = { { L"Same everywhere", 0.0 }, { L"Slightly smaller", 0.9 }, { L"With the height", 1.85 / 2.40 }, { L"Larger", 1.15 } };
    const ShapePreset kDistancePresets[] = { { L"Same everywhere", 0.0 }, { L"Slightly closer", 2.0 / 3.0 }, { L"Closer", 1.0 / 3.0 } };

    struct LightPreset {
        LPCWSTR name;
        int points[5];
    };
    const LightPreset kLightPresets[] = {
        { L"Gentle", { 80, -1, -1, -1, 100 } },
        { L"Standard", { 60, -1, -1, -1, 100 } },
        { L"Strong", { 40, -1, -1, -1, 100 } },
        { L"Bright sooner", { 60, 75, 90, 100, 100 } },
        { L"HDR passthrough", { 45, -1, -1, -1, 60 } }, // the percentage is of the PQ signal there: about 60 to 250 cd/m2
    };

    LPCTSTR CustomKey(TvCurve curve)
    {
        return curve == TvCurve::Size ? _T("SubSizeCustom") : curve == TvCurve::Distance ? _T("SubMarginCustom") : _T("SubSceneCustom");
    }

    const ShapePreset& ShapePresetOf(TvCurve curve, int preset)
    {
        return curve == TvCurve::Size ? kSizePresets[preset] : kDistancePresets[preset];
    }
}

LPCWSTR CTvCurve::Name(TvCurve curve)
{
    return curve == TvCurve::Size ? L"Size by picture shape" : curve == TvCurve::Distance ? L"Distance by picture shape" : L"Brightness by scene";
}

TvOpt CTvCurve::Opt(TvCurve curve, int point)
{
    static const TvOpt opts[][5] = {
        { TvOpt::SubSize, TvOpt::SubSize200, TvOpt::SubSize240, TvOpt::SubSize260 },
        { TvOpt::SubMargin, TvOpt::SubMargin200, TvOpt::SubMargin240, TvOpt::SubMargin260 },
        { TvOpt::SubSceneDark, TvOpt::SubScene2, TvOpt::SubScene5, TvOpt::SubScene10, TvOpt::SubSceneBright },
    };
    return opts[static_cast<int>(curve)][point];
}

double CTvCurve::PointAt(TvCurve curve, int point)
{
    return curve == TvCurve::Light ? kSubtitleLights[point] : kSubtitleShapes[point];
}

CStringW CTvCurve::AtText(TvCurve curve, double at)
{
    CStringW s;
    if (curve == TvCurve::Light) {
        s.Format(L"%d %%", static_cast<int>(std::lround(at * 100.0)));
    } else {
        s.Format(L"%.2f:1", at);
    }
    return s;
}

float CTvCurve::X(TvCurve curve, double at)
{
    // Even steps for the eye, or by the picture's height: what is between two points is on a straight line
    auto place = [&](double v) { return curve == TvCurve::Light ? static_cast<double>(SubtitleLightForEye(static_cast<float>(v))) : 1.0 / v; };
    const double first = place(PointAt(curve, 0)), last = place(PointAt(curve, Points(curve) - 1));
    return static_cast<float>(std::clamp((place(std::max(at, 0.0001)) - first) / (last - first), 0.0, 1.0));
}

CStringW CTvCurve::ValueText(TvCurve curve, int value)
{
    CStringW s;
    s.Format(curve == TvCurve::Distance ? L"%d" : L"%d %%", value);
    return s;
}

std::vector<int> CTvCurve::Get(TvCurve curve)
{
    std::vector<int> points;
    for (int i = 0; i < Points(curve); i++) {
        points.push_back(CTvMode::Get(Opt(curve, i)));
    }
    return points;
}

void CTvCurve::Put(TvCurve curve, const std::vector<int>& points)
{
    for (int i = curve == TvCurve::Light ? 0 : 1; i < Points(curve); i++) {
        CTvMode::Set(Opt(curve, i), points[i]);
    }
}

std::vector<int> CTvCurve::Values(TvCurve curve, const std::vector<int>& points)
{
    std::vector<int> values(points);
    if (curve == TvCurve::Light) {
        for (int i = 1; i < 4; i++) {
            if (points[i] < 0) { // slow at both ends
                const double x = X(curve, kSubtitleLights[i]);
                values[i] = static_cast<int>(std::lround(points[0] + (points[4] - points[0]) * x * x * (3.0 - 2.0 * x)));
            }
        }
    } else {
        const std::atomic<int> set[3] { points[1], points[2], points[3] };
        for (int i = 1; i < 4; i++) {
            values[i] = static_cast<int>(std::lround(SubtitleShapeValue(set, points[0], 1.0, kSubtitleShapes[i], 1.0)));
        }
    }
    return values;
}

double CTvCurve::ValueAt(TvCurve curve, double at)
{
    const std::vector<int> points = Get(curve);
    if (curve == TvCurve::Light) {
        return SubtitleBrightnessAt(Values(curve, points).data(), static_cast<float>(at));
    }
    const std::atomic<int> set[3] { points[1], points[2], points[3] };
    return SubtitleShapeValue(set, points[0], 1.0, at, 1.0);
}

int CTvCurve::Lowest(TvCurve curve)
{
    return curve == TvCurve::Size ? 50 : curve == TvCurve::Distance ? 0 : 10;
}

int CTvCurve::Highest(TvCurve curve)
{
    return curve == TvCurve::Size ? 250 : curve == TvCurve::Distance ? 150 : 100;
}

int CTvCurve::Step(TvCurve curve, int value, int dir)
{
    const int step = curve != TvCurve::Distance || value > 50 || (value == 50 && dir > 0) ? 5 : 1;
    const int next = dir > 0 ? (value / step + 1) * step : (value + step - 1) / step * step - step;
    return std::clamp(next, Lowest(curve), Highest(curve));
}

int CTvCurve::PresetCount(TvCurve curve)
{
    return static_cast<int>(curve == TvCurve::Size ? _countof(kSizePresets) : curve == TvCurve::Distance ? _countof(kDistancePresets) : _countof(kLightPresets));
}

LPCWSTR CTvCurve::PresetName(TvCurve curve, int preset)
{
    return preset < 0 ? L"Custom" : curve == TvCurve::Light ? kLightPresets[preset].name : ShapePresetOf(curve, preset).name;
}

std::vector<int> CTvCurve::Preset(TvCurve curve, int preset)
{
    if (curve == TvCurve::Light) {
        return std::vector<int>(std::begin(kLightPresets[preset].points), std::end(kLightPresets[preset].points));
    }
    const int own = CTvMode::Get(Opt(curve, 0));
    const double share = ShapePresetOf(curve, preset).at240;
    return { own, -1, share > 0.0 ? std::clamp(static_cast<int>(std::lround(own * share)), Lowest(curve), Highest(curve)) : -1, -1 };
}

std::vector<int> CTvCurve::Custom(TvCurve curve)
{
    std::vector<int> points;
    const CString text = CTvMode::GetText(CustomKey(curve));
    int pos = 0;
    for (CString part = text.Tokenize(_T(","), pos); pos >= 0; part = text.Tokenize(_T(","), pos)) {
        const int point = static_cast<int>(points.size()), value = _ttoi(part);
        const bool canFollow = curve != TvCurve::Light || (point > 0 && point < Points(curve) - 1);
        points.push_back(value < 0 && canFollow ? -1 : std::clamp(value, Lowest(curve), Highest(curve)));
    }
    return static_cast<int>(points.size()) == Points(curve) ? points : std::vector<int>();
}

void CTvCurve::KeepCustom(TvCurve curve)
{
    if (CurrentPreset(curve) >= 0) {
        return;
    }
    CString text;
    for (int v : Get(curve)) {
        text.AppendFormat(text.IsEmpty() ? _T("%d") : _T(",%d"), v);
    }
    CTvMode::SetText(CustomKey(curve), text);
}

void CTvCurve::ForgetCustom()
{
    for (TvCurve curve : { TvCurve::Size, TvCurve::Distance, TvCurve::Light }) {
        CTvMode::SetText(CustomKey(curve), _T(""));
    }
}

int CTvCurve::CurrentPreset(TvCurve curve)
{
    const std::vector<int> values = Values(curve, Get(curve));
    for (int i = 0; i < PresetCount(curve); i++) {
        if (Values(curve, Preset(curve, i)) == values) {
            return i;
        }
    }
    return -1;
}
