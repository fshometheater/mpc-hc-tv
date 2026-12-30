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
#include "TvHdrOsd.h"
#include "TvRows.h"
#include "TvMode.h"
#include <cmath>

// Keep this file ASCII-only (see TvMenu.cpp).

namespace
{
    constexpr float kUsualWhite = 203.0f; // where Windows has none for the display (it isn't in HDR for Windows): BT.2408

    // The brightness Windows gives to SDR windows on the display this window is on ("SDR content brightness")
    float WindowsSdrWhite(HWND hWnd)
    {
        MONITORINFOEXW monitor = {};
        monitor.cbSize = sizeof(monitor);
        UINT32 nPaths = 0, nModes = 0;
        if (!GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &monitor) ||
                GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &nPaths, &nModes) != ERROR_SUCCESS || !nPaths || !nModes) {
            return kUsualWhite;
        }
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(nPaths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nModes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &nPaths, paths.data(), &nModes, modes.data(), nullptr) != ERROR_SUCCESS) {
            return kUsualWhite;
        }
        for (UINT32 i = 0; i < nPaths; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header = { DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id };
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, monitor.szDevice) != 0) {
                continue;
            }
            // (as in newer SDKs: DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO, DISPLAYCONFIG_SDR_WHITE_LEVEL)
            struct { DISPLAYCONFIG_DEVICE_INFO_HEADER header; UINT32 value, encoding, bits; } color = {};
            color.header = { static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(9), sizeof(color), paths[i].targetInfo.adapterId, paths[i].targetInfo.id };
            struct { DISPLAYCONFIG_DEVICE_INFO_HEADER header; ULONG level; } white = {};
            white.header = { static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11), sizeof(white), paths[i].targetInfo.adapterId, paths[i].targetInfo.id };
            if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS && (color.value & 2) != 0 &&
                    DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.level >= 1000) {
                return std::min(500.0f, white.level * 80.0f / 1000.0f);
            }
            break;
        }
        return kUsualWhite;
    }

    float NitsToPq(float nits)
    {
        const float y = std::pow(std::clamp(nits / 10000.0f, 0.0f, 1.0f), 0.1593017578125f);
        return std::pow((0.8359375f + 18.8515625f * y) / (1.0f + 18.6875f * y), 78.84375f);
    }

    const float* SrgbToLinear()
    {
        static const std::vector<float> table = [] {
            std::vector<float> t(256);
            for (int i = 0; i < 256; i++) {
                const float v = i / 255.0f;
                t[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
            }
            return t;
        }();
        return table.data();
    }
}

CTvHdrOsd::CTvHdrOsd(IMadVROsdServices* target, IMadVROsdServices* madVr, HWND hVideo)
    : m_target(target)
    , m_madVr(madVr)
    , m_hVideo(hVideo)
{
}

CTvHdrOsd::~CTvHdrOsd()
{
    for (auto& kv : m_shown) {
        for (HBITMAP h : { kv.second.first, kv.second.second }) {
            if (h) {
                DeleteObject(h);
            }
        }
    }
}

STDMETHODIMP CTvHdrOsd::QueryInterface(REFIID riid, void** ppv)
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

STDMETHODIMP_(ULONG) CTvHdrOsd::Release()
{
    const LONG r = InterlockedDecrement(&m_ref);
    if (r == 0) {
        delete this;
    }
    return r;
}

void CTvHdrOsd::Refresh()
{
    const ULONGLONG now = GetTickCount64();
    const int set = CTvMode::Get(TvOpt::HdrMenuWhite);
    if (m_checkedAt && now - m_checkedAt < 200 && set == m_set) {
        return; // (it is drawn at every frame while something moves)
    }
    m_checkedAt = now;
    m_set = set;
    bool hdr = false;
    CComQIPtr<IMadVRInfo> info = m_madVr;
    m_convert = info && SUCCEEDED(info->GetBool("hdrOutput", &hdr)) && hdr;
    if (!m_convert) {
        return;
    }
    if (!m_whiteAt || now - m_whiteAt >= 5000) {
        m_whiteAt = now;
        m_windowsWhite = WindowsSdrWhite(m_hVideo);
    }
    float white = set > 0 ? static_cast<float>(set) : m_windowsWhite;
    const bool window = m_target != m_madVr;
    if (window) {
        white /= m_windowsWhite;
        m_convert = white < 0.99f;
    }
    if (m_convert && white != m_tableWhite) {
        m_tableWhite = white;
        for (int i = 0; i < static_cast<int>(_countof(m_code)); i++) {
            const float root = i / static_cast<float>(_countof(m_code) - 1), v = root * root * white;
            const float coded = !window ? NitsToPq(v) : v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
            m_code[i] = static_cast<BYTE>(coded * 255.0f + 0.5f);
        }
    }
}

// The same picture (straight alpha) in BT.2020 and PQ, for the own windows in sRGB as before
HBITMAP CTvHdrOsd::Convert(HBITMAP source) const
{
    DIBSECTION ds = {};
    if (GetObjectW(source, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits || ds.dsBm.bmBitsPixel != 32) {
        return nullptr;
    }
    const int w = ds.dsBm.bmWidth, h = ds.dsBm.bmHeight, pitch = ds.dsBm.bmWidthBytes;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // the overlay's pictures are all top-down (GetObject doesn't say)
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    BYTE* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!hbm || !bits) {
        return nullptr;
    }
    GdiFlush();
    const float* lin = SrgbToLinear();
    auto code = [this](float v) { return static_cast<DWORD>(m_code[static_cast<int>(std::sqrt(std::clamp(v, 0.0f, 1.0f)) * (_countof(m_code) - 1) + 0.5f)]); };
    const bool window = m_target != m_madVr;
    TvForRows(0, h, static_cast<size_t>(w) * h, [&](int y) {
        const DWORD* in = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ds.dsBm.bmBits) + static_cast<size_t>(y) * pitch);
        DWORD* out = reinterpret_cast<DWORD*>(bits + static_cast<size_t>(y) * pitch);
        DWORD last = 0, made = 0; // most of a menu is one color; nothing at all stays nothing
        for (int x = 0; x < w; x++) {
            if (in[x] != last) {
                last = in[x];
                const float r = lin[(last >> 16) & 0xFF], g = lin[(last >> 8) & 0xFF], b = lin[last & 0xFF];
                made = window ? (last & 0xFF000000) | code(r) << 16 | code(g) << 8 | code(b) :
                       (last & 0xFF000000) | code(0.6274f * r + 0.3293f * g + 0.0433f * b) << 16 |
                       code(0.0691f * r + 0.9195f * g + 0.0114f * b) << 8 | code(0.0164f * r + 0.0880f * g + 0.8956f * b);
            }
            out[x] = made;
        }
    });
    return hbm;
}

STDMETHODIMP CTvHdrOsd::OsdSetBitmap(LPCSTR name, HBITMAP leftEye, HBITMAP rightEye, COLORREF colorKey, int posX, int posY,
                                     bool posRelativeToVideoRect, int zOrder, DWORD duration, DWORD flags,
                                     OSDMOUSECALLBACK callback, LPVOID callbackContext, LPVOID reserved)
{
    if (!name) {
        return E_INVALIDARG;
    }
    HBITMAP converted = nullptr;
    if (leftEye) {
        Refresh();
        if (m_convert) {
            converted = Convert(leftEye);
        }
    }
    const HRESULT hr = m_target->OsdSetBitmap(name, converted ? converted : leftEye, rightEye, colorKey, posX, posY, posRelativeToVideoRect,
                                              zOrder, duration, flags, callback, callbackContext, reserved);
    const auto it = m_shown.find(name);
    if (converted || it != m_shown.end()) {
        auto& kept = it != m_shown.end() ? it->second : m_shown[name];
        if (kept.second) {
            DeleteObject(kept.second);
        }
        kept.second = kept.first;
        kept.first = converted;
    }
    return hr;
}
