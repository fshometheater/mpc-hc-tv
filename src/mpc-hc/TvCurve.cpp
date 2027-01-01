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
    constexpr double kOwnShape = 1.85; // the picture shape the style's own size and distance are for

    struct PresetPoint {
        int stop;     // StopId
        double value; // brightness: %; size and distance: share of the style's own
    };
    struct CurvePreset {
        LPCWSTR name;
        std::vector<PresetPoint> points;
    };

    const std::vector<CurvePreset>& Presets(TvCurve curve)
    {
        static const std::vector<CurvePreset> size = {
            { L"Same everywhere", {} },
            { L"Slightly smaller", { { 239, 0.9 } } },
            { L"With the height", { { 133, kOwnShape / 1.33 }, { 276, kOwnShape / 2.76 } } }, // the same share of the picture's height in every shape
            { L"Larger", { { 239, 1.15 } } },
        };
        static const std::vector<CurvePreset> distance = {
            { L"Same everywhere", {} },
            { L"Slightly closer", { { 239, 2.0 / 3.0 } } },
            { L"Closer", { { 239, 1.0 / 3.0 }, { 260, 0.2 } } },
        };
        static const std::vector<CurvePreset> light = {
            { L"Gentle", { { 1, 80 }, { 5, 85 }, { 10, 90 }, { 20, 100 } } },
            { L"Standard", { { 1, 60 }, { 5, 70 }, { 10, 85 }, { 20, 100 } } },
            { L"Strong", { { 1, 40 }, { 5, 55 }, { 10, 80 }, { 20, 100 } } },
            { L"Bright sooner", { { 1, 60 }, { 5, 90 }, { 10, 100 } } },
            { L"HDR passthrough", { { 1, 45 }, { 5, 50 }, { 10, 55 }, { 20, 60 } } }, // the percentage is of the PQ signal there: about 60 to 250 cd/m2
        };
        return curve == TvCurve::Size ? size : curve == TvCurve::Distance ? distance : light;
    }

    TvOpt Opt(TvCurve curve)
    {
        return curve == TvCurve::Size ? TvOpt::SubSizeCurve : curve == TvCurve::Distance ? TvOpt::SubMarginCurve : TvOpt::SubSceneCurve;
    }

    LPCTSTR PointsKey(TvCurve curve)
    {
        return curve == TvCurve::Size ? _T("SubSizePoints") : curve == TvCurve::Distance ? _T("SubMarginPoints") : _T("SubScenePoints");
    }

    // What a stop is called in the settings: 239 for 2.39:1, 5 for 5 %
    int StopId(TvCurve curve, int stop)
    {
        return static_cast<int>(std::lround(CTvCurve::StopAt(curve, stop) * 100.0));
    }

    int StopOf(TvCurve curve, int id)
    {
        for (int i = 0; i < CTvCurve::Stops(curve); i++) {
            if (StopId(curve, i) == id) {
                return i;
            }
        }
        return -1;
    }

    // What is on straight lines: the light for the eye, and the picture's height
    double Place(TvCurve curve, double at)
    {
        return curve == TvCurve::Light ? static_cast<double>(SubtitleLightForEye(static_cast<float>(at))) : 1.0 / std::max(at, 0.01);
    }

    // The points set by hand: "133:120,239:80"
    std::vector<int> CustomPoints(TvCurve curve)
    {
        std::vector<int> points(CTvCurve::Stops(curve), -1);
        const CString text = CTvMode::GetText(PointsKey(curve));
        int pos = 0;
        for (CString part = text.Tokenize(_T(","), pos); pos >= 0; part = text.Tokenize(_T(","), pos)) {
            const int colon = part.Find(_T(':')), stop = colon > 0 ? StopOf(curve, _ttoi(part.Left(colon))) : -1;
            if (stop >= 0) {
                points[stop] = std::clamp(_ttoi(part.Mid(colon + 1)), CTvCurve::Lowest(curve), CTvCurve::Highest(curve));
            }
        }
        return points;
    }

    bool Empty(const std::vector<int>& points)
    {
        return std::all_of(points.begin(), points.end(), [](int v) { return v < 0; });
    }
}

LPCWSTR CTvCurve::Name(TvCurve curve)
{
    return curve == TvCurve::Size ? L"Size by picture shape" : curve == TvCurve::Distance ? L"Distance by picture shape" : L"Brightness by scene";
}

int CTvCurve::Stops(TvCurve curve)
{
    return curve == TvCurve::Light ? kSubtitleLightCount : kSubtitleShapeCount;
}

double CTvCurve::StopAt(TvCurve curve, int stop)
{
    stop = std::clamp(stop, 0, Stops(curve) - 1);
    return curve == TvCurve::Light ? kSubtitleLights[stop] : kSubtitleShapes[stop];
}

int CTvCurve::NearestStop(TvCurve curve, double at)
{
    return static_cast<int>(std::lround(X(curve, at) * (Stops(curve) - 1)));
}

float CTvCurve::X(TvCurve curve, double at)
{
    const int last = Stops(curve) - 1;
    if (at <= StopAt(curve, 0)) {
        return 0.0f;
    }
    for (int i = 1; i <= last; i++) {
        if (at <= StopAt(curve, i)) {
            const double from = Place(curve, StopAt(curve, i - 1)), to = Place(curve, StopAt(curve, i));
            return static_cast<float>((i - 1 + (Place(curve, at) - from) / (to - from)) / last);
        }
    }
    return 1.0f;
}

CStringW CTvCurve::AtText(TvCurve curve, double at, bool number)
{
    CStringW s;
    if (curve == TvCurve::Light) {
        s.Format(number ? L"%d" : L"%d %%", static_cast<int>(std::lround(at * 100.0)));
    } else {
        s.Format(L"%.2f", at);
    }
    return s;
}

CStringW CTvCurve::ValueText(TvCurve curve, int value, bool number)
{
    CStringW s;
    s.Format(curve == TvCurve::Distance || number ? L"%d" : L"%d %%", value);
    return s;
}

std::vector<int> CTvCurve::Points(TvCurve curve)
{
    std::vector<int> points;
    const int preset = Preset(curve), own = curve == TvCurve::Light ? 0 : CTvMode::Get(curve == TvCurve::Size ? TvOpt::SubSize : TvOpt::SubMargin);
    if (preset < 0) {
        points = CustomPoints(curve);
    } else {
        points.assign(Stops(curve), -1);
        for (const PresetPoint& p : Presets(curve)[preset].points) {
            const double value = curve == TvCurve::Light ? p.value : own * p.value;
            points[StopOf(curve, p.stop)] = std::clamp(static_cast<int>(std::lround(value)), Lowest(curve), Highest(curve));
        }
    }
    for (int i = 0; i < Stops(curve); i++) {
        if (IsOwn(curve, i)) {
            points[i] = own;
        }
    }
    return points;
}

std::vector<int> CTvCurve::Values(TvCurve curve)
{
    const std::vector<int> points = Points(curve);
    std::vector<int> values(points);
    const int count = Stops(curve);
    for (int i = 0; i < count; i++) {
        if (points[i] >= 0) {
            continue;
        }
        int before = i, after = i;
        while (before >= 0 && points[before] < 0) {
            before--;
        }
        while (after < count && points[after] < 0) {
            after++;
        }
        if (before >= 0 && after < count) {
            const double from = Place(curve, StopAt(curve, before)), to = Place(curve, StopAt(curve, after));
            values[i] = static_cast<int>(std::lround(points[before] + (points[after] - points[before]) * (Place(curve, StopAt(curve, i)) - from) / (to - from)));
        } else {
            values[i] = before >= 0 ? points[before] : after < count ? points[after] : 100;
        }
    }
    return values;
}

double CTvCurve::ValueAt(TvCurve curve, double at)
{
    const std::vector<int> values = Values(curve);
    const float x = X(curve, at) * (Stops(curve) - 1); // (between two stops both the axis and the curve are straight in Place)
    const int i = std::min(static_cast<int>(x), Stops(curve) - 2);
    return values[i] + (values[i + 1] - values[i]) * static_cast<double>(x - i);
}

bool CTvCurve::IsOwn(TvCurve curve, int stop)
{
    return curve != TvCurve::Light && StopAt(curve, stop) == kOwnShape;
}

bool CTvCurve::CanRemove(TvCurve curve, int stop)
{
    const std::vector<int> points = Points(curve);
    return !IsOwn(curve, stop) && points[stop] >= 0 && std::count_if(points.begin(), points.end(), [](int v) { return v >= 0; }) > 1;
}

void CTvCurve::SetPoint(TvCurve curve, int stop, int value)
{
    if (IsOwn(curve, stop)) {
        if (value >= 0) {
            CTvMode::Set(curve == TvCurve::Size ? TvOpt::SubSize : TvOpt::SubMargin, value);
        }
        return;
    }
    std::vector<int> points = Points(curve);
    points[stop] = value;
    CString text;
    for (int i = 0; i < Stops(curve); i++) {
        if (points[i] >= 0 && !IsOwn(curve, i)) {
            text.AppendFormat(text.IsEmpty() ? _T("%d:%d") : _T(",%d:%d"), StopId(curve, i), points[i]);
        }
    }
    CTvMode::SetText(PointsKey(curve), text);
    CTvMode::Set(Opt(curve), text.IsEmpty() ? 0 : -1);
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
    return static_cast<int>(Presets(curve).size());
}

LPCWSTR CTvCurve::PresetName(TvCurve curve, int preset)
{
    return preset < 0 ? L"Custom" : Presets(curve)[preset].name;
}

int CTvCurve::Preset(TvCurve curve)
{
    const int preset = CTvMode::Get(Opt(curve));
    return preset >= PresetCount(curve) || (preset < 0 && !HasCustom(curve)) ? 0 : preset;
}

void CTvCurve::SetPreset(TvCurve curve, int preset)
{
    CTvMode::Set(Opt(curve), preset);
}

bool CTvCurve::HasCustom(TvCurve curve)
{
    return !Empty(CustomPoints(curve));
}

void CTvCurve::ForgetCustom()
{
    for (TvCurve curve : { TvCurve::Size, TvCurve::Distance, TvCurve::Light }) {
        CTvMode::SetText(PointsKey(curve), _T(""));
    }
}
