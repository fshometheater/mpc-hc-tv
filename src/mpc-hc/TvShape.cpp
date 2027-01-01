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
#include "TvShape.h"
#include "TvRows.h"
#include "TvMenu.h"
#include "TvMode.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include "../SubPic/SubPicAllocatorPresenterImpl.h"
#include "../SubPic/SubtitlePicture.h"
#include "../Subtitles/SubRendererSettings.h"

UINT_PTR CTvShape::s_timer = 0;
double CTvShape::s_madVr = 1.0;
double CTvShape::s_menus = 1.0;
RECT CTvShape::s_mask = {};
bool CTvShape::s_inPicture = false;
bool CTvShape::s_menusArea = false;

namespace
{
    constexpr double kMin = 0.5, kMax = 2.0;

    TvOpt CustomOpt(int choice)
    {
        return static_cast<TvOpt>(static_cast<int>(TvOpt::ShapeCustom1) + std::clamp(choice - CTvShape::Custom1, 0, CTvShape::kCustomCount - 1));
    }
}

bool CTvShape::IsSet(int choice)
{
    return choice < Custom1 || CTvMode::Get(CustomOpt(choice)) != 100;
}

double CTvShape::FactorOf(int choice)
{
    switch (choice) {
        case Auto: return s_madVr;
        case Off: return 1.0;
        case Lens125: return 1.25;
        case Lens133: return 4.0 / 3.0;
        default: return std::clamp(CTvMode::Get(CustomOpt(choice)) / 100.0, kMin, kMax);
    }
}

double CTvShape::Factor()
{
    return FactorOf(CTvMode::Get(TvOpt::MenuShape));
}

double CTvShape::SubtitleFactor()
{
    return AfxGetAppSettings().bTvMode && CTvMode::IsOn(TvOpt::ShapeSubtitles) ? Factor() : 1.0;
}

CStringW CTvShape::FactorText(double factor)
{
    CStringW s;
    s.Format(L"%.2f", factor);
    return s;
}

int CTvShape::Next(int choice)
{
    for (int i = 1; i <= ChoiceCount; i++) {
        const int c = (choice + i) % ChoiceCount;
        if (IsSet(c)) {
            return c;
        }
    }
    return choice;
}

double CTvShape::ParseStretch(LPCWSTR text)
{
    CStringW s(text);
    s.Replace(L',', L'.');
    int slash = s.Find(L'/');
    if (slash < 0) {
        slash = s.Find(L':');
    }
    double v = _wtof(slash < 0 ? s : s.Left(slash));
    if (slash >= 0) {
        const double d = _wtof(s.Mid(slash + 1));
        v = d > 0.0 ? v / d : 0.0;
    }
    return v >= kMin && v <= kMax ? v : 0.0;
}

bool CTvShape::HasArea()
{
    return HasMask() || CTvMode::Get(TvOpt::MenuArea) == AreaPicture;
}

RECT CTvShape::OpenArea(const RECT& output)
{
    CMainFrame* pMainFrame = AfxGetMainFrame();
    const HWND video = pMainFrame && pMainFrame->m_pVideoWnd ? pMainFrame->m_pVideoWnd->GetSafeHwnd() : nullptr;
    // not from `output`: with "move OSD into active video area" madVR calls the picture the whole output
    CRect screen;
    if (!video || !GetClientRect(video, &screen) || screen.IsRectEmpty()) {
        return output;
    }
    CRect area(screen);
    // Nothing sensible left (borders for another resolution, a picture zoomed to a strip): better there than no menu
    auto stayIn = [&](const CRect& part) {
        CRect rest;
        if (rest.IntersectRect(area, part) && rest.Width() * 4 >= screen.Width() && rest.Height() * 4 >= screen.Height()) {
            area = rest;
        }
    };
    // madVR only masks in fullscreen, counted from the edges of the display (also while the player's own controls take a part)
    const bool masked = HasMask() && pMainFrame->IsFullScreenMode();
    MONITORINFO mi = { sizeof(mi) };
    if (masked && GetMonitorInfo(MonitorFromWindow(video, MONITOR_DEFAULTTONEAREST), &mi)) {
        CRect open(mi.rcMonitor);
        open.DeflateRect(&s_mask);
        MapWindowPoints(nullptr, video, reinterpret_cast<POINT*>(&open), 2);
        stayIn(open);
    }
    const int choice = CTvMode::Get(TvOpt::MenuArea);
    if (choice == AreaPicture || (choice == AreaAuto && masked && s_inPicture)) {
        if (CComPtr<ISubPicAllocatorPresenter> pCAP = pMainFrame->Graph().m_pCAP) {
            CRect window, picture;
            pCAP->GetPosition(&window, &picture);
            if (!picture.IsRectEmpty()) {
                stayIn(picture);
            }
        }
    }
    return area;
}
// madVR's lens setting and masking can change while a film plays (its settings window, a profile), and nothing tells the player: it is
// looked up twice a second
void CTvShape::OnMediaLoaded(CMainFrame* /*pMainFrame*/)
{
    if (!s_timer) {
        s_timer = ::SetTimer(nullptr, 0, 500, OnTimer);
    }
    OnTimer(nullptr, 0, 0, 0);
}

void CTvShape::OnCloseMedia()
{
    if (s_timer) {
        ::KillTimer(nullptr, s_timer);
        s_timer = 0;
    }
}

void CALLBACK CTvShape::OnTimer(HWND, UINT, UINT_PTR, DWORD)
{
    s_madVr = AfxGetAppSettings().bTvMode && CTvMode::Get(TvOpt::MenuShape) == Auto ? CTvMenu::Instance().MadVrLensFactor() : 1.0;
    s_inPicture = false;
    g_subtitleFindPicture = (g_subtitleShapeSize[0] >= 0 || g_subtitleShapeMargin[0] >= 0) && CTvMenu::Instance().MadVrMovesSubtitles();
    s_mask = AfxGetAppSettings().bTvMode ? CTvMenu::Instance().MadVrMask(s_inPicture) : RECT {};
    Apply();
}

void CTvShape::Apply()
{
    const double subs = SubtitleFactor();
    CSubPicAllocatorPresenterImpl::s_startLens = subs; // a renderer made later starts with it
    // the player's own style keeps its size (SubRendererSettings.h), unless it should grow with the picture
    g_subtitleLens = CTvMode::Get(TvOpt::ShapeSubtitleSize) == 1 ? 1.0 : subs;
    if (CMainFrame* pMainFrame = AfxGetMainFrame(); pMainFrame && pMainFrame->GetLoadState() == MLS::LOADED) {
        CComPtr<ISubPicAllocatorPresenter> pCAP = pMainFrame->Graph().m_pCAP;
        if (auto* impl = dynamic_cast<CSubPicAllocatorPresenterImpl*>(pCAP.p)) {
            if (impl->SetLens(subs)) {
                pMainFrame->RepaintVideo();
            }
        }
    }
    if (s_menus != Factor() || s_menusArea != HasArea()) {
        s_menus = Factor();
        s_menusArea = HasArea();
        CTvMenu::Instance().OnShapeChanged();
    }
}

// ---------------------------------------------------------------------------

CTvShapeOsd::~CTvShapeOsd()
{
    for (auto& kv : m_shown) {
        if (kv.second.first) {
            DeleteObject(kv.second.first);
        }
        if (kv.second.second) {
            DeleteObject(kv.second.second);
        }
    }
}

STDMETHODIMP CTvShapeOsd::QueryInterface(REFIID riid, void** ppv)
{
    if (!ppv) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == __uuidof(IMadVROsdServices)) {
        *ppv = static_cast<IMadVROsdServices*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CTvShapeOsd::Release()
{
    const LONG r = InterlockedDecrement(&m_ref);
    if (r == 0) {
        delete this;
    }
    return r;
}

// The picture (straight alpha) m_factor times narrower. Every pixel is the average of the part of the source it covers, with
// the exact place of the left edge, so pictures that belong together (a panel and its highlight) stay together.
HBITMAP CTvShapeOsd::Squeeze(HBITMAP source, int posX, int& outX) const
{
    DIBSECTION ds = {};
    if (GetObjectW(source, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits || ds.dsBm.bmBitsPixel != 32) {
        return nullptr;
    }
    const int srcW = ds.dsBm.bmWidth, h = ds.dsBm.bmHeight;
    outX = static_cast<int>(std::floor(posX / m_factor));
    const int w = std::max(1, static_cast<int>(std::ceil((posX + srcW) / m_factor)) - outX);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    BYTE* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!hbm || !bits) {
        return nullptr;
    }

    struct Taps {
        int first = 0, count = 0;
        float weight[5] = {};
        bool whole = false; // the source covers the pixel completely
    };
    std::vector<Taps> taps(w);
    const double width = std::max(m_factor, 1.0); // widening: between two pixels instead
    for (int x = 0; x < w; x++) {
        const double center = (outX + x + 0.5) * m_factor - posX;
        const double from = center - width / 2.0, to = center + width / 2.0;
        Taps& t = taps[x];
        t.first = std::max(0, static_cast<int>(std::floor(from)));
        const int last = std::min(srcW - 1, static_cast<int>(std::ceil(to)) - 1);
        double sum = 0.0;
        for (int s = t.first; s <= last && t.count < static_cast<int>(_countof(t.weight)); s++) {
            const double part = std::min(to, s + 1.0) - std::max(from, static_cast<double>(s));
            t.weight[t.count++] = static_cast<float>(part / width);
            sum += part / width;
        }
        t.whole = sum > 0.999;
    }

    GdiFlush();
    const BYTE* src = static_cast<const BYTE*>(ds.dsBm.bmBits);
    const int pitch = ds.dsBm.bmWidthBytes;
    TvForRows(0, h, static_cast<size_t>(w) * h, [&](int y) {
        const DWORD* in = reinterpret_cast<const DWORD*>(src + static_cast<size_t>(y) * pitch);
        DWORD* out = reinterpret_cast<DWORD*>(bits) + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; x++) {
            const Taps& t = taps[x];
            if (t.count == 0) {
                out[x] = 0;
                continue;
            }
            const DWORD* p = in + t.first;
            bool same = t.whole;
            for (int i = 1; i < t.count && same; i++) {
                same = p[i] == p[0];
            }
            if (same) { // most of a panel is one color
                out[x] = p[0];
                continue;
            }
            float a = 0.0f, r = 0.0f, g = 0.0f, b = 0.0f;
            for (int i = 0; i < t.count; i++) {
                const DWORD v = p[i];
                const float wa = t.weight[i] * (v >> 24);
                a += wa;
                r += wa * ((v >> 16) & 0xFF);
                g += wa * ((v >> 8) & 0xFF);
                b += wa * (v & 0xFF);
            }
            if (a < 0.5f) {
                out[x] = 0;
                continue;
            }
            auto to8 = [](float v) { return static_cast<DWORD>(std::min(255.0f, v + 0.5f)); };
            out[x] = (to8(a) << 24) | (to8(r / a) << 16) | (to8(g / a) << 8) | to8(b / a);
        }
    });
    return hbm;
}

STDMETHODIMP CTvShapeOsd::OsdSetBitmap(LPCSTR name, HBITMAP leftEye, HBITMAP rightEye, COLORREF colorKey, int posX, int posY,
                                       bool posRelativeToVideoRect, int zOrder, DWORD duration, DWORD flags,
                                       OSDMOUSECALLBACK callback, LPVOID callbackContext, LPVOID reserved)
{
    if (!name) {
        return E_INVALIDARG;
    }
    if (m_inArea) {
        flags |= BITMAP_MASKING_AWARE; // or madVR squeezes it into the open part a second time
    }
    if (m_factor == 1.0) { // only moved into the area
        return m_target->OsdSetBitmap(name, leftEye, rightEye, colorKey, posX + m_offset.x, posY + m_offset.y, posRelativeToVideoRect, zOrder,
                                      duration, flags, callback, callbackContext, reserved);
    }
    HBITMAP squeezed = nullptr;
    int x = 0;
    if (leftEye) {
        squeezed = Squeeze(leftEye, posX, x);
        if (!squeezed) {
            return E_INVALIDARG;
        }
    }
    const HRESULT hr = m_target->OsdSetBitmap(name, squeezed, rightEye, colorKey, x + m_offset.x, posY + m_offset.y, posRelativeToVideoRect,
                                              zOrder, duration, flags, callback, callbackContext, reserved);
    auto& kept = m_shown[name];
    if (kept.second) {
        DeleteObject(kept.second);
    }
    kept.second = kept.first;
    kept.first = squeezed;
    return hr;
}

STDMETHODIMP CTvShapeOsd::OsdGetVideoRects(RECT* fullOutputRect, RECT* activeVideoRect)
{
    const HRESULT hr = m_target->OsdGetVideoRects(fullOutputRect, activeVideoRect);
    if (SUCCEEDED(hr) && fullOutputRect) {
        const RECT open = m_inArea ? CTvShape::OpenArea(*fullOutputRect) : *fullOutputRect;
        m_offset = { open.left - fullOutputRect->left, open.top - fullOutputRect->top };
        *fullOutputRect = open;
    }
    if (SUCCEEDED(hr)) {
        for (RECT* r : { fullOutputRect, activeVideoRect }) {
            if (r) {
                r->left = std::lround(r->left * m_factor);
                r->right = std::lround(r->right * m_factor);
            }
        }
    }
    return hr;
}

STDMETHODIMP CTvShapeOsd::OsdSetRenderCallback(LPCSTR name, IOsdRenderCallback* callback, LPVOID reserved)
{
    return m_target->OsdSetRenderCallback(name, callback, reserved);
}

STDMETHODIMP CTvShapeOsd::OsdRedrawFrame()
{
    return m_target->OsdRedrawFrame();
}
