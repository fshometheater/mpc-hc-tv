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
#include "TvXyStyle.h"
#include "mplayerc.h"
#include "AppSettings.h"
#include "DSUtil.h"
#include "../Subtitles/STS.h"
#include "../Subtitles/SubRendererSettings.h"
#include <atlbase.h>
#include <mutex>

namespace
{
    LPCWSTR kFilterKey = L"Software\\Gabest\\XySubFilter\\Text";
    LPCWSTR kFilterValue = L"style2";
    LPCTSTR kSection = _T("TvMode");
    LPCTSTR kBefore = _T("XyStyleBefore"); // what the filter had: "=" and the style, or "-" for none

    std::mutex g_lock;
    CString g_loaded; // the player's style XySubFilter was loaded with ("" = its own)

    // (not through CTvMode: its remembered values belong to the main thread)
    bool IsOn()
    {
        return AfxGetApp()->GetProfileInt(kSection, _T("XyOwnStyle"), 0) != 0;
    }

    CString PlayerStyle()
    {
        CString style;
        style <<= AfxGetAppSettings().subtitlesDefStyle;
        return style;
    }

    bool ReadFilterStyle(CStringW& style)
    {
        CRegKey key;
        ULONG length = 0;
        if (key.Open(HKEY_CURRENT_USER, kFilterKey, KEY_READ) != ERROR_SUCCESS ||
                key.QueryStringValue(kFilterValue, nullptr, &length) != ERROR_SUCCESS || length == 0) {
            return false;
        }
        const LSTATUS status = key.QueryStringValue(kFilterValue, style.GetBuffer(length), &length);
        style.ReleaseBuffer();
        return status == ERROR_SUCCESS;
    }

    void WriteFilterStyle(const CStringW& style)
    {
        CRegKey key;
        if (key.Create(HKEY_CURRENT_USER, kFilterKey) == ERROR_SUCCESS) {
            key.SetStringValue(kFilterValue, style);
        }
    }

    // The film's size as it is shown (square pixels, its own number of lines), from the splitter or decoder that is in the graph already
    CSize VideoSize(IFilterGraph* pGraph)
    {
        CSize size(0, 0);
        BeginEnumFilters(pGraph, pEF, pBF) {
            BeginEnumPins(pBF, pEP, pPin) {
                PIN_DIRECTION dir;
                if (size.cx > 0 || FAILED(pPin->QueryDirection(&dir)) || dir != PINDIR_OUTPUT) {
                    continue;
                }
                BeginEnumMediaTypes(pPin, pEMT, pmt) {
                    int w = 0, h = 0, arx = 0, ary = 0;
                    if (size.cx == 0 && pmt->majortype == MEDIATYPE_Video && ExtractDim(pmt, w, h, arx, ary) && w > 0 && h != 0) {
                        size.SetSize(arx > 0 && ary > 0 ? MulDiv(abs(h), arx, ary) : w, abs(h));
                    }
                }
                EndEnumMediaTypes(pmt)
            }
            EndEnumPins;
        }
        EndEnumFilters;
        return size;
    }

    // What the internal renderer (CRenderedTextSubtitle::Init) and XySubFilter measure differently:
    // - Outline and shadow: pixels of the screen (of the subtitle texture, see CTvMenu's sample subtitle) / of the video.
    // - The text and its margins: 288 lines in a 16:9 picture as wide as the screen / 288 lines in the height of the video.
    void Convert(STSStyle& style, CSize video)
    {
        MONITORINFO mi = { sizeof(mi) };
        const CWnd* pMain = AfxGetApp()->m_pMainWnd;
        if (video.cx <= 0 || video.cy <= 0 ||
                !GetMonitorInfo(MonitorFromWindow(pMain ? pMain->m_hWnd : nullptr, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            return;
        }
        const auto& s = AfxGetAppSettings();
        const double w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        const double fit = std::min(w / video.cx, h / video.cy); // fullscreen
        double texture = 1.0;
        const auto& q = s.m_RenderersSettings.subPicQueueSettings;
        if (q.nMaxResX >= 384 && q.nMaxResY >= 288 && w * h > static_cast<double>(q.nMaxResX) * q.nMaxResY) {
            texture = q.nMaxResX == 2560 && w >= 3800 && w <= 4096 ? 2.0 : std::sqrt(w * h / (static_cast<double>(q.nMaxResX) * q.nMaxResY));
        }
        const double pixels = texture / fit;
        style.outlineWidthX *= pixels;
        style.outlineWidthY *= pixels;
        style.shadowDepthX *= pixels;
        style.shadowDepthY *= pixels;

        const bool onVideo = style.relativeTo == STSStyle::VIDEO;
        const double lines = s.bTvMode ? PlayerStyleWidth(onVideo ? video.cx * fit : w, w * g_subtitleLens, h) * 9.0 / 16.0 // as SubRendererSettings::sizeByWidth
                             : onVideo ? video.cy * fit : h;
        const double size = lines / (video.cy * fit);
        style.fontSize *= size;
        CRect& margin = style.marginRect;
        if (s.bTvMode && onVideo) {
            style.fontSize *= SubtitleSizeFactor(style.fontScaleX, video.cx, video.cy);
            margin.top = std::lround(SubtitleMarginFor(margin.top, 1.0, video.cx, video.cy));
            margin.bottom = std::lround(SubtitleMarginFor(margin.bottom, 1.0, video.cx, video.cy));
        }
        margin.SetRect(std::lround(margin.left * size), std::lround(margin.top * size), std::lround(margin.right * size), std::lround(margin.bottom * size));
    }
}
void CTvXyStyle::Switch(bool on)
{
    CWinApp* pApp = AfxGetApp();
    const CString before = pApp->GetProfileString(kSection, kBefore, _T(""));
    if (on) {
        if (before.IsEmpty()) {
            CStringW style;
            const bool had = ReadFilterStyle(style);
            pApp->WriteProfileString(kSection, kBefore, had ? CString(_T("=")) + style : CString(_T("-")));
        }
        return; // the style is written when the filter is loaded
    }
    if (before.IsEmpty()) {
        return;
    }
    if (before[0] == _T('=')) {
        WriteFilterStyle(before.Mid(1));
    } else {
        CRegKey key;
        if (key.Open(HKEY_CURRENT_USER, kFilterKey, KEY_WRITE) == ERROR_SUCCESS) {
            key.DeleteValue(kFilterValue);
        }
    }
    pApp->WriteProfileString(kSection, kBefore, _T(""));
}

void CTvXyStyle::BeforeLoad(IFilterGraph* pGraph)
{
    const bool on = IsOn();
    const CString style = on ? PlayerStyle() : CString();
    std::lock_guard<std::mutex> lock(g_lock);
    g_loaded = style;
    if (!on) {
        return;
    }
    STSStyle converted = AfxGetAppSettings().subtitlesDefStyle;
    Convert(converted, VideoSize(pGraph));
    CString text;
    text <<= converted;
    CStringW now;
    if (!ReadFilterStyle(now) || now != text) {
        WriteFilterStyle(text);
    }
}

bool CTvXyStyle::NeedsReopen()
{
    const CString style = IsOn() ? PlayerStyle() : CString();
    std::lock_guard<std::mutex> lock(g_lock);
    return style != g_loaded;
}
