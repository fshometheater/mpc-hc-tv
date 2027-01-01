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
#include "TvMenu.h"
#include "TvTracks.h"
#include "TvMode.h"
#include "TvAbout.h"
#include "TvLang.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include "resource.h"
#include "PPageAccelTbl.h" // key names, same as Options > Keys
#include "FGFilterLAV.h"
#include "TvOsdWindow.h"
#include "TvRows.h"
#include "TvProbe.h"
#include "TvScopes.h"
#include "TvMadVrVersion.h"
#include "TvPrivacy.h"
#include "TvXyStyle.h"
#include "TvMediaServer.h"
#include "TvUpdate.h"
#include "../SubPic/SubPicAllocatorPresenterImpl.h"
#include "../SubPic/SubtitleLight.h"
#include "../Subtitles/SubRendererSettings.h"
#include "LAVFilters/src/include/LAVVideoSettings.h"
#include "LAVFilters/src/include/LAVAudioSettings.h"
#include <functional>
#include <map>
#include <memory>
#include <moreuuids.h>
#include <windowsx.h>

// Keep this file ASCII-only: MSVC reads sources without a BOM in the ANSI code page.
// Symbols are built from code points instead of being typed in string literals.

namespace
{
    constexpr char kOsdName[] = "MPC-HC.TvMenu";
    constexpr char kPreviewOsdName[] = "MPC-HC.TvBarPreview";
    constexpr char kSubPreviewOsdName[] = "MPC-HC.TvSubtitlePreview";
    constexpr char kShapeTestOsdName[] = "MPC-HC.TvShapeTest";
    constexpr char kMessageOsdName[] = "MPC-HC.TvMessage";
constexpr char kStartInfoOsdName[] = "MPC-HC.TvStartInfo";
constexpr char kNextBarOsdName[] = "MPC-HC.TvNextOverBar";
    constexpr char kCardHintOsdName[] = "MPC-HC.TvCardHint";
constexpr char kCardSampleOsdName[] = "MPC-HC.TvCardSample";
constexpr char kCardOldOsdName[] = "MPC-HC.TvCardOld";
constexpr char kThumbOsdName[] = "MPC-HC.TvSeekPicture";
    constexpr int kZOrder = 1000;            // above madVR's own OSD elements
    // Background opacity (straight alpha), from the "Background opacity" TV option; set in Render().
    BYTE kPanelAlpha = 235;
    BYTE kBarAlpha = 215;
    // Panel / bar background (TV option "Background color"); refreshed at the start of every Render().
    COLORREF kPanelColor = RGB(20, 22, 28);
    constexpr int kMaxVisibleRows = 8;
    constexpr UINT kApplyDelayMs = 700;      // pause after Left/Right before a track really switches
    constexpr UINT kTickMs = 20;             // timer while something is visible (also drives the focus glide)
    // Animation timings, scaled by the "Animations" TV option (Off = instant); set in Render().
    ULONGLONG kFocusFadeMs = 150;            // focus highlight crossfade
    float kFadeInStep = 0.34f;               // per tick: ~120 ms to fully visible
    float kFadeOutStep = 0.25f;              // per tick: ~160 ms to gone
    float kMorphStep = 0.12f;                // per tick: mini view glide, ~170 ms
    float kScrollSpring = 20.0f;             // mouse scrolling spring (rad/s): most of the way in ~0.2 s at Normal
    float g_scrollFadeMs = 180.0f;           // scrollbar fade

    void RefreshLookOptions()
    {
        const float scale = CTvMode::AnimScale();
        kFocusFadeMs = static_cast<ULONGLONG>(150 * scale);
        kFadeInStep = scale > 0.0f ? 0.34f / scale : 1.0f;
        kFadeOutStep = scale > 0.0f ? 0.25f / scale : 1.0f;
        kMorphStep = scale > 0.0f ? 0.12f / scale : 1.0f;
        kScrollSpring = scale > 0.0f ? 20.0f / scale : 1000.0f;
        g_scrollFadeMs = 180.0f * scale;
        const int opacity = CTvMode::Get(TvOpt::BackgroundOpacity); // 90 % = the original look
        kPanelAlpha = static_cast<BYTE>(std::min(255, opacity * 255 / 100 + 5));
        // The control bar has its own opacity option; its 90 % = the bar's original look (215, a little
        // more see-through than the panels at 90 %), and 100 % is solid
        const int pb = std::min(255, CTvMode::Get(TvOpt::BarOpacity) * 255 / 100 + 5);
        kBarAlpha = static_cast<BYTE>(std::max(pb * 215 / 235, 255 - (255 - pb) * 2));
    }

    // Per-pixel alpha: "Background opacity" is for the panel background only. A pixel of the panel
    // colour gets bgA; anything drawn on it (text, highlight, icons, lines) is solid (fullA), with
    // anti-aliased edges in between by how far the pixel is from the background colour.
    inline DWORD WithAlpha(DWORD px, BYTE bgA, BYTE fullA)
    {
        if (bgA >= fullA) {
            return (px & 0x00FFFFFF) | (static_cast<DWORD>(bgA) << 24);
        }
        const int b = static_cast<int>(px & 0xFF), g = static_cast<int>((px >> 8) & 0xFF), r = static_cast<int>((px >> 16) & 0xFF);
        const int d = std::max({ std::abs(r - GetRValue(kPanelColor)), std::abs(g - GetGValue(kPanelColor)), std::abs(b - GetBValue(kPanelColor)) });
        const int k = std::min(d * 6, 256);
        const DWORD a = static_cast<DWORD>(bgA + (((fullA - bgA) * k) >> 8));
        return (px & 0x00FFFFFF) | (a << 24);
    }
    constexpr ULONGLONG kSeekApplyMs = 800;      // jump this long after the last Left/Right
    constexpr ULONGLONG kScrubThrottleMs = 140;  // held key: about 7 steps per second
    constexpr ULONGLONG kBarRefreshMs = 500;     // time / play state refresh
    constexpr REFERENCE_TIME kSecond = 10000000;

    // Accent colour and font follow the TV options; refreshed at the start of every Render().
    COLORREF kFocusColor = RGB(52, 120, 246);
    LPCWSTR g_fontFace = L"Segoe UI";
    const COLORREF kTextColor = RGB(240, 240, 240);
    const COLORREF kDimTextColor = RGB(160, 165, 175);
    const COLORREF kFocusDimTextColor = RGB(215, 225, 245);
    const COLORREF kTrackColor = RGB(90, 94, 104);

    const wchar_t kTriLeft[] = { 0x25C0, 0 };   // black left-pointing triangle
    const wchar_t kTriRight[] = { 0x25B6, 0 };  // black right-pointing triangle
    const wchar_t kTriUp[] = { 0x25B2, 0 };
    const wchar_t kTriDown[] = { 0x25BC, 0 };
    const wchar_t kArrowUpDown[] = { 0x2191, 0x2193, 0 };
    const wchar_t kCheck[] = { 0x2713, 0 };
    const wchar_t kChevron[] = { 0x203A, 0 };   // single right-pointing angle quotation mark
    const wchar_t kDotSep[] = { 0x00B7, 0 };    // middle dot
    const wchar_t kDegree[] = { 0x00B0, 0 };    // degree sign

    // Icons from Windows' own "Segoe MDL2 Assets" font
    // Render timing (only while the perf log is on): time since the previous mark, per stage
    bool g_perfOn = false;
    LARGE_INTEGER g_perfLast = {};
    LARGE_INTEGER g_perfKey = {};  // first key since the last render
    double g_perfBuildMs = 0.0;    // row / info building since the last render
    std::vector<std::pair<const char*, double>> g_perfMarks;
    // One line in the perf log for a step that doesn't draw (re-present, crossfade, old picture)
    struct PerfStep {
        const char* name;
        LARGE_INTEGER t0 = {};
        explicit PerfStep(const char* n) : name(n) {
            if (g_perfOn) {
                QueryPerformanceCounter(&t0);
            }
        }
        ~PerfStep() {
            if (!g_perfOn) {
                return;
            }
            LARGE_INTEGER t1, f;
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&f);
            wchar_t path[MAX_PATH];
            GetTempPathW(MAX_PATH, path);
            wcscat_s(path, L"mpc-hc-tv-perf.log");
            FILE* fp = nullptr;
            if (_wfopen_s(&fp, path, L"a") == 0 && fp) {
                fprintf(fp, "%llu step=%s ms=%.2f\n", GetTickCount64(), name, (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
                fclose(fp);
            }
        }
    };
    // Every TV Mode seek goes through here (perf log: how long MPC-HC's SeekTo held the UI thread)
    void TvSeek(CMainFrame* pMF, REFERENCE_TIME rt, bool osd = true)
    {
        PerfStep ps("seek");
        pMF->SeekTo(rt, osd);
    }

    // MPC-HC's "Fast seek (on keyframe)" (Options > Tweaks, on by default) for jumps that seek at once
    // (seeking "Right away", the skip buttons), with the limits of MPC-HC's own jump keys: the nearest
    // keyframe within 30 % of the jump (at most 10 s); with "allow inaccurate fast seek" up to 20 s on
    // in the jump's direction or half the jump back. The decoder then shows the picture at once
    // instead of decoding up from the keyframe before. Files under a minute, Shift held: exact.
    REFERENCE_TIME FastSeekTarget(CMainFrame* pMF, REFERENCE_TIME target, REFERENCE_TIME jump)
    {
        const CAppSettings& s = AfxGetAppSettings();
        if (!s.bFastSeek || jump == 0 || pMF->GetDur() < 600000000LL || GetKeyState(VK_SHIFT) < 0) {
            return target;
        }
        REFERENCE_TIME fwd, back;
        if (s.bAllowInaccurateFastseek) {
            fwd = jump > 0 ? 200000000LL : -jump / 2;
            back = jump > 0 ? jump / 2 : 200000000LL;
        } else {
            fwd = back = std::min<REFERENCE_TIME>(100000000LL, std::abs(jump) * 3 / 10);
        }
        const REFERENCE_TIME key = pMF->GetClosestKeyFrame(target, fwd, back);
        if (g_perfOn) {
            wchar_t path[MAX_PATH];
            GetTempPathW(MAX_PATH, path);
            wcscat_s(path, L"mpc-hc-tv-perf.log");
            FILE* fp = nullptr;
            if (_wfopen_s(&fp, path, L"a") == 0 && fp) {
                fprintf(fp, "%llu fastseek target=%.3f key=%.3f\n", GetTickCount64(), target / 1e7, key / 1e7);
                fclose(fp);
            }
        }
        return key;
    }

    void PerfMark(const char* name)
    {
        if (!g_perfOn) {
            return;
        }
        LARGE_INTEGER t, f;
        QueryPerformanceCounter(&t);
        QueryPerformanceFrequency(&f);
        g_perfMarks.push_back({ name, (t.QuadPart - g_perfLast.QuadPart) * 1000.0 / f.QuadPart });
        g_perfLast = t;
    }

    const int kHitTriDown = 10, kHitTriUp = 11; // madVR edit chip: mouse areas of its triangles
    const int kHitSwitchBase = 1000;            // madVR on / off + value row's switch: 1000 + row index
    const int kHitValueBase = 2000;             // madVR row's value while the row isn't active: 2000 + row index
    const wchar_t kIconRemove[] = { 0x2715, 0 }; // multiplication x: remove this tag
    const wchar_t kIconMini[] = { 0xE73F, 0 };   // BackToWindow: shrink the list to the mini view
    const wchar_t kIconExpand[] = { 0xE740, 0 }; // FullScreen: back to the full list
    const wchar_t kIconPrev[] = { 0xE892, 0 };
    const wchar_t kIconNext[] = { 0xE893, 0 };
    const wchar_t kIconPlay[] = { 0xE768, 0 };
    const wchar_t kIconPause[] = { 0xE769, 0 };
    const wchar_t kIconCC[] = { 0xEC42, 0 };     // speech bubble with lines (subtitles)
    const wchar_t kIconAudio[] = { 0xE7F5, 0 }; // "speakers": a tower speaker with a tweeter and a woofer
    const wchar_t kIconVideo[] = { 0xE8B2, 0 }; // "movies" (film frame): the Video options button
    const wchar_t kIconSettings[] = { 0xE713, 0 };
    const wchar_t kIconFullscreen[] = { 0xE740, 0 }; // "full screen" (four corners out)
    const wchar_t kIconWindowed[] = { 0xE73F, 0 };   // "back to window" (four corners in)
    const wchar_t kIconPower[] = { 0xE7E8, 0 };      // "power button": the power menu
    const wchar_t kIconSkipRing[] = { 0xE72C, 0 }; // round clockwise arrow ("refresh"); mirrored for back
    const wchar_t kIconMute[] = { 0xE74F, 0 };   // "mute"
    const wchar_t kIconVol1[] = { 0xE993, 0 };   // "volume 1" .. "volume 3"
    const wchar_t kIconVol2[] = { 0xE994, 0 };
    const wchar_t kIconVol3[] = { 0xE995, 0 };
    const wchar_t kIconStats[] = { 0xE9D9, 0 };  // "diagnostic"
    const wchar_t kIconShaders[] = { 0xE790, 0 }; // palette (MPC-HC pixel shaders)
    const wchar_t kIconVideoInfo[] = { 0xE7F4, 0 }; // monitor, with an "i" badge (see RenderBar)
    const wchar_t kIconAudioInfo[] = { 0xEC4F, 0 }; // single note, with an "i" badge
    const wchar_t kIconInfoBadge[] = { 0xE946, 0 }; // "info" (circled i)
    const wchar_t kIconChapters[] = { 0xE8FD, 0 };  // "bulleted list"
    const wchar_t kIconDisc[] = { 0xE958, 0 };      // a disc (Blu-ray playlists)
    const wchar_t kMidDot[] = { 0x00B7, 0 };        // separator in one-line texts
    const wchar_t kIconForward[] = { 0xE72A, 0 };   // arrow right (info panels: source -> output)

    // The renderers offered on the Video page (MPC-HC's ids), in this order
    const int kRenderers[] = { VIDRNDT_DS_MADVR, VIDRNDT_DS_MPCVR, VIDRNDT_DS_EVR_CUSTOM, VIDRNDT_DS_SYNC };

    CStringW RendererName(int id)
    {
        switch (id) {
            case VIDRNDT_DS_MADVR: return L"madVR";
            case VIDRNDT_DS_MPCVR: return L"MPC Video Renderer";
            case VIDRNDT_DS_EVR_CUSTOM: return L"EVR (custom presenter)";
            case VIDRNDT_DS_SYNC: return L"Sync Renderer";
            default: return L"Other (Options > Output)";
        }
    }

    // The subtitle renderers that can be used here (installed, and working with the video renderer), as in
    // Options > Playback > Output, plus the one set now
    std::vector<int> SubRenderers()
    {
        using SR = CAppSettings::SubtitleRenderer;
        const auto& s = AfxGetAppSettings();
        std::vector<int> list;
        for (SR r : { SR::INTERNAL, SR::VS_FILTER, SR::XY_SUB_FILTER, SR::NONE }) {
            if (r == s.GetSubtitleRenderer() ||
                    (CAppSettings::IsSubtitleRendererSupported(r, s.iDSVideoRendererType) && CAppSettings::IsSubtitleRendererRegistered(r))) {
                list.push_back(static_cast<int>(r));
            }
        }
        return list;
    }

    CStringW SubRendererName(int id)
    {
        switch (static_cast<CAppSettings::SubtitleRenderer>(id)) {
            case CAppSettings::SubtitleRenderer::INTERNAL: return TvText(L"Internal");
            case CAppSettings::SubtitleRenderer::VS_FILTER: return L"VSFilter";
            case CAppSettings::SubtitleRenderer::XY_SUB_FILTER: return L"XySubFilter";
            default: return TvText(L"None");
        }
    }

    void SetSubRenderer(int id)
    {
        auto& s = AfxGetAppSettings();
        s.SetSubtitleRenderer(static_cast<CAppSettings::SubtitleRenderer>(id));
        s.SaveSettings();
    }

    // Remembered info panel levels
    LPCTSTR kVideoInfoLevelKey = _T("VideoInfoLevel");
    LPCTSTR kAudioInfoLevelKey = _T("AudioInfoLevel");

    // A 32-bit top-down DIB section with a GDI memory DC selected into it.
    class CDibCanvas
    {
    public:
        CDibCanvas(int w, int h) : m_w(w), m_h(h) {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h; // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            m_hbm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&m_bits), nullptr, 0);
            m_hdc = CreateCompatibleDC(nullptr);
            if (m_hbm && m_hdc) {
                m_hbmOld = static_cast<HBITMAP>(SelectObject(m_hdc, m_hbm));
            }
        }
        ~CDibCanvas() {
            if (m_hdc) {
                if (m_hbmOld) {
                    SelectObject(m_hdc, m_hbmOld);
                }
                DeleteDC(m_hdc);
            }
            if (m_hbm) {
                DeleteObject(m_hbm);
            }
        }
        bool IsValid() const { return m_hbm && m_hdc && m_bits; }
        int Width() const { return m_w; }
        int Height() const { return m_h; }
        HDC DC() const { return m_hdc; }
        BYTE* Bits() const { return m_bits; } // B G R A, top-down

        // Anti-aliased filled circle, blended straight into the pixels (GDI's Ellipse has
        // jagged edges). Draw it before any GDI text that should appear on top of it.
        void FillCircleAA(float cx, float cy, float radius, COLORREF c) {
            GdiFlush(); // make pending GDI drawing land before we touch the pixels
            const int x0 = std::max(0, static_cast<int>(cx - radius - 1));
            const int x1 = std::min(m_w - 1, static_cast<int>(cx + radius + 1));
            const int y0 = std::max(0, static_cast<int>(cy - radius - 1));
            const int y1 = std::min(m_h - 1, static_cast<int>(cy + radius + 1));
            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
                    const float coverage = std::clamp(radius + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                    if (coverage <= 0.0f) {
                        continue;
                    }
                    BYTE* px = m_bits + (static_cast<size_t>(y) * m_w + x) * 4; // B G R A
                    px[0] = static_cast<BYTE>(px[0] + (GetBValue(c) - px[0]) * coverage + 0.5f);
                    px[1] = static_cast<BYTE>(px[1] + (GetGValue(c) - px[1]) * coverage + 0.5f);
                    px[2] = static_cast<BYTE>(px[2] + (GetRValue(c) - px[2]) * coverage + 0.5f);
                }
            }
        }

        // Anti-aliased line with round ends, `radius` to either side
        void LineAA(float ax, float ay, float bx, float by, float radius, COLORREF c) {
            GdiFlush();
            const int x0 = std::max(0, static_cast<int>(std::min(ax, bx) - radius - 1)), x1 = std::min(m_w - 1, static_cast<int>(std::max(ax, bx) + radius + 1));
            const int y0 = std::max(0, static_cast<int>(std::min(ay, by) - radius - 1)), y1 = std::min(m_h - 1, static_cast<int>(std::max(ay, by) + radius + 1));
            const float ex = bx - ax, ey = by - ay, len2 = std::max(1e-6f, ex * ex + ey * ey);
            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const float px = x + 0.5f - ax, py = y + 0.5f - ay;
                    const float t = std::clamp((px * ex + py * ey) / len2, 0.0f, 1.0f);
                    const float dx = px - t * ex, dy = py - t * ey;
                    const float coverage = std::clamp(radius + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                    if (coverage > 0.0f) {
                        BYTE* p = m_bits + (static_cast<size_t>(y) * m_w + x) * 4;
                        p[0] = static_cast<BYTE>(p[0] + (GetBValue(c) - p[0]) * coverage + 0.5f);
                        p[1] = static_cast<BYTE>(p[1] + (GetGValue(c) - p[1]) * coverage + 0.5f);
                        p[2] = static_cast<BYTE>(p[2] + (GetRValue(c) - p[2]) * coverage + 0.5f);
                    }
                }
            }
        }

        // Anti-aliased convex polygon with rounded corners: the polygon is shrunk by `radius`,
        // then every pixel within `radius` of it is covered (exact distance, so corners come
        // out round). Points in any winding order.
        // `inset` shrinks the whole shape a little more (e.g. half the gap between pieces).
        void FillRoundPolyAA(std::vector<std::pair<float, float>> poly, float radius, COLORREF c, float inset = 0.0f) {
            const size_t n = poly.size();
            if (n < 3) {
                return;
            }
            GdiFlush();
            float gx = 0.0f, gy = 0.0f;
            for (const auto& p : poly) {
                gx += p.first / n;
                gy += p.second / n;
            }
            // inward unit normals and line offsets (inside: nx*x + ny*y >= d)
            auto lines = [&](const std::vector<std::pair<float, float>>& pts, std::vector<float>& nx, std::vector<float>& ny, std::vector<float>& d) {
                nx.assign(n, 0.0f), ny.assign(n, 0.0f), d.assign(n, 0.0f);
                for (size_t i = 0; i < n; i++) {
                    const auto& a = pts[i];
                    const auto& b = pts[(i + 1) % n];
                    float ex = b.first - a.first, ey = b.second - a.second;
                    const float len = std::max(1e-6f, std::sqrt(ex * ex + ey * ey));
                    float x = -ey / len, y = ex / len;
                    if (x * (gx - a.first) + y * (gy - a.second) < 0.0f) {
                        x = -x, y = -y;
                    }
                    nx[i] = x, ny[i] = y, d[i] = x * a.first + y * a.second;
                }
            };
            std::vector<float> nx, ny, d;
            lines(poly, nx, ny, d);
            // shrink: move each edge inwards by `radius`, new corners where neighbouring edges meet
            std::vector<std::pair<float, float>> inner(n);
            for (size_t i = 0; i < n; i++) {
                const size_t j = (i + n - 1) % n; // edge before corner i
                const float d1 = d[j] + radius + inset, d2 = d[i] + radius + inset;
                const float det = nx[j] * ny[i] - ny[j] * nx[i];
                if (std::fabs(det) < 1e-6f) {
                    inner[i] = poly[i];
                } else {
                    inner[i] = { (d1 * ny[i] - ny[j] * d2) / det, (nx[j] * d2 - d1 * nx[i]) / det };
                }
            }
            lines(inner, nx, ny, d);
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            for (const auto& p : poly) {
                minX = std::min(minX, p.first), maxX = std::max(maxX, p.first);
                minY = std::min(minY, p.second), maxY = std::max(maxY, p.second);
            }
            const int x0 = std::max(0, static_cast<int>(minX) - 1), x1 = std::min(m_w - 1, static_cast<int>(maxX) + 1);
            const int y0 = std::max(0, static_cast<int>(minY) - 1), y1 = std::min(m_h - 1, static_cast<int>(maxY) + 1);
            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const float px = x + 0.5f, py = y + 0.5f;
                    bool inside = true;
                    for (size_t i = 0; i < n && inside; i++) {
                        inside = nx[i] * px + ny[i] * py >= d[i];
                    }
                    float dist = 0.0f; // distance to the shrunk polygon (0 inside)
                    if (!inside) {
                        dist = 1e9f;
                        for (size_t i = 0; i < n; i++) {
                            const auto& a = inner[i];
                            const auto& b = inner[(i + 1) % n];
                            const float ex = b.first - a.first, ey = b.second - a.second;
                            const float len2 = std::max(1e-9f, ex * ex + ey * ey);
                            const float t = std::clamp(((px - a.first) * ex + (py - a.second) * ey) / len2, 0.0f, 1.0f);
                            const float dx = px - (a.first + t * ex), dy = py - (a.second + t * ey);
                            dist = std::min(dist, std::sqrt(dx * dx + dy * dy));
                        }
                    }
                    const float coverage = std::clamp(radius + 0.5f - dist, 0.0f, 1.0f);
                    if (coverage <= 0.0f) {
                        continue;
                    }
                    BYTE* p = m_bits + (static_cast<size_t>(y) * m_w + x) * 4;
                    p[0] = static_cast<BYTE>(p[0] + (GetBValue(c) - p[0]) * coverage + 0.5f);
                    p[1] = static_cast<BYTE>(p[1] + (GetGValue(c) - p[1]) * coverage + 0.5f);
                    p[2] = static_cast<BYTE>(p[2] + (GetRValue(c) - p[2]) * coverage + 0.5f);
                }
            }
        }

        // GDI output leaves the alpha byte undefined, so alpha is set afterwards for the
        // whole bitmap: `alpha` inside a rounded rectangle (radius 0 = plain), 0 outside.
        // full: alpha of what's drawn on the background (text etc.); 0 = the same as `alpha`
        void ApplyRoundedAlpha(int radius, BYTE alpha, BYTE full = 0) {
            GdiFlush();
            // Only the corner squares need the (anti-aliased) coverage; everything else just gets
            // `alpha`, written in a tight loop (this runs for the whole 4K-wide bar on every frame).
            const int r = std::max(0, std::min(radius, std::min(m_w, m_h) / 2));
            if (full < alpha) {
                full = alpha;
            }
            for (int y = 0; y < m_h; y++) {
                BYTE* row = m_bits + static_cast<size_t>(y) * m_w * 4;
                const bool cornerRow = (r > 0) && (y < r || y >= m_h - r);
                const int x0 = cornerRow ? r : 0;
                const int x1 = cornerRow ? m_w - r : m_w;
                DWORD* px32 = reinterpret_cast<DWORD*>(row);
                for (int x = x0; x < x1; x++) {
                    px32[x] = WithAlpha(px32[x], alpha, full);
                }
                if (alpha == 0) {
                    for (int x = x0; x < x1; x++) {
                        row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 0;
                    }
                }
                if (cornerRow) {
                    for (int x = 0; x < m_w; x = (x == r - 1) ? m_w - r : x + 1) {
                        BYTE* px = row + x * 4;
                        px[3] = static_cast<BYTE>(alpha * RoundedCoverage(x, y, r) + 0.5f);
                        if (px[3] == 0) {
                            px[0] = px[1] = px[2] = 0;
                        }
                    }
                }
            }
        }

        // Moves the finished picture down (dy > 0) or up (dy < 0) inside the bitmap; what moves
        // out is cut off, the uncovered rows become transparent. For the show / hide slide of
        // elements at the screen edges, whose bitmap itself can't move past the edge.
        void ShiftRows(int dy) {
            if (dy == 0 || !m_bits) {
                return;
            }
            GdiFlush();
            const size_t stride = static_cast<size_t>(m_w) * 4;
            const int n = std::min(std::abs(dy), m_h);
            if (dy > 0) {
                memmove(m_bits + n * stride, m_bits, (m_h - n) * stride);
                memset(m_bits, 0, n * stride);
            } else {
                memmove(m_bits, m_bits + n * stride, (m_h - n) * stride);
                memset(m_bits + (m_h - n) * stride, 0, n * stride);
            }
        }

        // Hands the bitmap over to the caller (who must DeleteObject it).
        HBITMAP Detach() {
            if (m_hdc && m_hbmOld) {
                SelectObject(m_hdc, m_hbmOld);
                m_hbmOld = nullptr;
            }
            HBITMAP hbm = m_hbm;
            m_hbm = nullptr;
            return hbm;
        }

    private:
        // 0..1: how much of pixel (x, y) lies inside the rounded rectangle; partial on the
        // curved corner edges so they're anti-aliased.
        float RoundedCoverage(int x, int y, int r) const {
            if (r <= 0) {
                return 1.0f;
            }
            const bool cornerX = x < r || x >= m_w - r;
            const bool cornerY = y < r || y >= m_h - r;
            if (!cornerX || !cornerY) {
                return 1.0f; // straight edges and the inside
            }
            // Distance from the corner circle's centre (pixel centres at +0.5)
            const float cx = x < r ? static_cast<float>(r) : static_cast<float>(m_w - r);
            const float cy = y < r ? static_cast<float>(r) : static_cast<float>(m_h - r);
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            return std::clamp(r + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
        }

        int m_w, m_h;
        HBITMAP m_hbm = nullptr;
        HBITMAP m_hbmOld = nullptr;
        HDC m_hdc = nullptr;
        BYTE* m_bits = nullptr;
    };

    // ---- Presenting -------------------------------------------------------------------------
    // Pages draw into content canvases that are kept between frames (no new 4K bitmap per frame;
    // a fade step re-uses the drawing). Presenting copies the content into one of two output
    // bitmaps per OSD element (used in turn, madVR may still read the last one), setting the
    // alpha (fade, rounded corners) on the way, and hands it to madVR.
    enum OsdElem { ElemMenu = 0, ElemPreview, ElemOld, ElemFocus0, ElemFocus1, ElemCount };
    const char* const kElemNames[ElemCount] = { kOsdName, kPreviewOsdName, "MPC-HC.TvMenuOld", "MPC-HC.TvMenuFocus0",
                                                "MPC-HC.TvMenuFocus1" };
    enum ContentSlot { SlotPanel = 0, SlotBar, SlotPreview, SlotInfo, SlotOld, SlotXfade, SlotCount };
    std::unique_ptr<CDibCanvas> g_content[SlotCount];
    ULONGLONG g_contentDrawn[SlotCount] = {}; // counts the drawings, so that a kept composition of an earlier one is known as such

    CDibCanvas& Content(int slot, int w, int h)
    {
        auto& c = g_content[slot];
        g_contentDrawn[slot]++; // asked for only to draw on it
        if (!c || !c->IsValid() || c->Width() != w || c->Height() != h) {
            c = std::make_unique<CDibCanvas>(w, h);
        }
        return *c;
    }

    struct OutBuf {
        HBITMAP hbm[2] = {};
        BYTE* bits[2] = {};
        int w = 0, h = 0, next = 0;
        // What each of the two holds (Present), so that a frame of the focus crossfade only makes the rows that change
        struct Made {
            ULONGLONG drawn = 0; // 0: nothing known
            int slot = -1, radius = 0;
            BYTE alpha = 0, full = 0;
            int blended = 0; // so many of its rows are in between the crossfade's two pictures:
            RECT rows[3] = {};
            bool Same(const Made& m) const { return drawn && drawn == m.drawn && slot == m.slot && radius == m.radius && alpha == m.alpha && full == m.full; }
        } made[2];
    };
    OutBuf g_out[ElemCount];

    void FreeOut(int e)
    {
        for (auto& b : g_out[e].hbm) {
            if (b) {
                DeleteObject(b);
            }
            b = nullptr;
        }
        g_out[e] = OutBuf();
    }

    // The next of the element's two output bitmaps (made / remade at this size)
    HBITMAP NextOut(int e, int w, int h, BYTE*& bits)
    {
        OutBuf& o = g_out[e];
        if (o.w != w || o.h != h) {
            FreeOut(e);
            for (int i = 0; i < 2; i++) {
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
                bi.bmiHeader.biWidth = w;
                bi.bmiHeader.biHeight = -h; // top-down
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                o.hbm[i] = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&o.bits[i]), nullptr, 0);
            }
            o.w = w;
            o.h = h;
        }
        const int i = o.next;
        o.next ^= 1;
        bits = o.bits[i];
        return o.hbm[i];
    }

    // 0..1 inside a w x h rounded rectangle of radius r (anti-aliased corners)
    float CornerCoverage(int x, int y, int w, int h, int r)
    {
        if (r <= 0 || (x >= r && x < w - r) || (y >= r && y < h - r)) {
            return 1.0f;
        }
        const float cx = x < r ? static_cast<float>(r) : static_cast<float>(w - r);
        const float cy = y < r ? static_cast<float>(r) : static_cast<float>(h - r);
        const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
        return std::clamp(r + 0.5f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
    }

    // Areas of a drawing that are only a mix of the panel colour and one colour drawn on it (the bar's
    // focus circles, which fade in and out): there the opacity follows the mix exactly, as a see-through
    // layer would. WithAlpha's guess by colour distance turns a faint or edge pixel almost solid, which
    // showed as a dark disc with hard edges while a circle faded. Kept per content slot, refilled with
    // each drawing.
    struct LinearArea {
        RECT r;
        COLORREF content;
    };
    std::vector<LinearArea> g_linear[SlotCount];

    // px as a mix of kPanelColor (opacity bgA) and `content` (fullA): its alpha and colour as that layer
    // would give them. False when px isn't such a mix (an icon or text on it): WithAlpha decides then.
    bool MixAlpha(DWORD px, COLORREF content, BYTE bgA, BYTE fullA, DWORD& out)
    {
        const int v[3] = { static_cast<int>(px & 0xFF), static_cast<int>((px >> 8) & 0xFF), static_cast<int>((px >> 16) & 0xFF) };
        const int p[3] = { GetBValue(kPanelColor), GetGValue(kPanelColor), GetRValue(kPanelColor) };
        const int c[3] = { GetBValue(content), GetGValue(content), GetRValue(content) };
        int num = 0, den = 0;
        for (int i = 0; i < 3; i++) {
            num += (v[i] - p[i]) * (c[i] - p[i]);
            den += (c[i] - p[i]) * (c[i] - p[i]);
        }
        if (den < 64) {
            return false; // content too close to the panel colour to tell
        }
        const float f = std::clamp(static_cast<float>(num) / den, 0.0f, 1.0f);
        for (int i = 0; i < 3; i++) {
            if (std::abs(v[i] - (p[i] + f * (c[i] - p[i]))) > 10.0f) {
                return false;
            }
        }
        const float a = bgA + f * (fullA - bgA);
        if (a < 0.5f) {
            out = 0;
            return true;
        }
        DWORD rgb = 0;
        for (int i = 0; i < 3; i++) {
            const float ch = ((1.0f - f) * bgA * p[i] + f * fullA * c[i]) / a;
            rgb |= static_cast<DWORD>(std::clamp(static_cast<int>(ch + 0.5f), 0, 255)) << (8 * i);
        }
        out = rgb | (static_cast<DWORD>(a + 0.5f) << 24);
        return true;
    }

    // dst (w x h) = src rect (sx, sy, w, h) with straight alpha `alpha` (0 outside the rounded
    // rectangle of the whole w x h picture), moved down by dy rows (up if negative; uncovered rows
    // are transparent), and `holes` (picture coordinates) left transparent.
    // full: alpha of what's drawn on the panel background (see WithAlpha); 0 = the same as `alpha`
    void Compose(const BYTE* src, int srcW, int sx, int sy, int w, int h, BYTE* dst, int radius, BYTE alpha, int dy,
                 const RECT* holes = nullptr, int holeCount = 0, BYTE full = 0, const std::vector<LinearArea>* linear = nullptr,
                 const RECT* only = nullptr, int onlyCount = 0) // only: just the rows of these, the others stay as they are
    {
        const int r = std::max(0, std::min(radius, std::min(w, h) / 2));
        if (full < alpha) {
            full = alpha;
        }
        auto row = [&](int y) {
            if (only && std::none_of(only, only + onlyCount, [y](const RECT& o) { return y >= o.top && y < o.bottom; })) {
                return;
            }
            DWORD* out = reinterpret_cast<DWORD*>(dst + static_cast<size_t>(y) * w * 4);
            const int py = y - dy; // row of the picture shown here
            if (py < 0 || py >= h || full == 0) {
                memset(out, 0, static_cast<size_t>(w) * 4);
                return;
            }
            const DWORD* in = reinterpret_cast<const DWORD*>(src + (static_cast<size_t>(sy + py) * srcW + sx) * 4);
            // mostly long runs of the same background pixel: reuse the last result (GDI leaves the
            // alpha byte undefined, so only the colour is compared)
            DWORD lastIn = ~in[0] & 0x00FFFFFF, lastOut = 0;
            for (int x = 0; x < w; x++) {
                const DWORD v = in[x] & 0x00FFFFFF;
                if (v != lastIn) {
                    lastIn = v;
                    lastOut = WithAlpha(v, alpha, full);
                }
                out[x] = lastOut;
            }
            if (linear) {
                for (const LinearArea& la : *linear) {
                    if (sy + py < la.r.top || sy + py >= la.r.bottom) {
                        continue;
                    }
                    const int lx0 = std::clamp(static_cast<int>(la.r.left) - sx, 0, w), lx1 = std::clamp(static_cast<int>(la.r.right) - sx, 0, w);
                    for (int x = lx0; x < lx1; x++) {
                        DWORD v;
                        if (MixAlpha(in[x] & 0x00FFFFFF, la.content, alpha, full, v)) {
                            out[x] = v;
                        }
                    }
                }
            }
            if (r > 0 && (py < r || py >= h - r)) {
                for (int x = 0; x < w; x = (x == r - 1) ? std::max(r, w - r) : x + 1) {
                    const float cov = CornerCoverage(x, py, w, h, r);
                    const BYTE ca = static_cast<BYTE>((out[x] >> 24) * cov + 0.5f);
                    out[x] = ca ? ((in[x] & 0x00FFFFFF) | (static_cast<DWORD>(ca) << 24)) : 0;
                }
            }
            for (int k = 0; k < holeCount; k++) {
                const RECT& hr = holes[k];
                if (py >= hr.top && py < hr.bottom) {
                    const int x0 = std::clamp(static_cast<int>(hr.left), 0, w), x1 = std::clamp(static_cast<int>(hr.right), 0, w);
                    if (x1 > x0) {
                        memset(out + x0, 0, static_cast<size_t>(x1 - x0) * 4);
                    }
                }
            }
        };
        TvForRows(0, h, only ? 0 : static_cast<size_t>(w) * h, row);
    }

    // In a whole w x h output picture: rectangle r = picture a -> picture b by t, alpha `alpha`
    void BlendInto(const BYTE* a, const BYTE* b, int w, int h, const RECT& r, float t, BYTE* dst, BYTE alpha, BYTE full = 0)
    {
        const int x0 = std::clamp(static_cast<int>(r.left), 0, w), x1 = std::clamp(static_cast<int>(r.right), 0, w);
        const int y0 = std::clamp(static_cast<int>(r.top), 0, h), y1 = std::clamp(static_cast<int>(r.bottom), 0, h);
        const int ti = std::clamp(static_cast<int>(t * 256.0f + 0.5f), 0, 256);
        if (full < alpha) {
            full = alpha;
        }
        TvForRows(y0, y1, static_cast<size_t>(std::max(0, x1 - x0)) * std::max(0, y1 - y0), [&](int y) {
            const size_t row = static_cast<size_t>(y) * w;
            const BYTE* pa = a + (row + x0) * 4;
            const BYTE* pb = b + (row + x0) * 4;
            DWORD* out = reinterpret_cast<DWORD*>(dst) + row;
            DWORD lastA = 0xFF000000, lastB = 0xFF000000; // (no pixel is that once its fourth byte is off)
            for (int x = x0; x < x1; x++, pa += 4, pb += 4) {
                if (!full) {
                    out[x] = 0;
                    continue;
                }
                const DWORD ca = *reinterpret_cast<const DWORD*>(pa) & 0x00FFFFFF, cb = *reinterpret_cast<const DWORD*>(pb) & 0x00FFFFFF;
                if (ca == lastA && cb == lastB) { // mostly long runs of the same two colors
                    out[x] = out[x - 1];
                    continue;
                }
                lastA = ca;
                lastB = cb;
                // each picture with its own opacity, then blended as see-through layers (premultiplied):
                // a fading highlight thins out instead of turning into a solid dark box
                const DWORD va = WithAlpha(ca, alpha, full);
                const DWORD vb = WithAlpha(cb, alpha, full);
                const int aa = static_cast<int>(va >> 24), ab = static_cast<int>(vb >> 24);
                const int a = aa + (((ab - aa) * ti) >> 8);
                if (a <= 0) {
                    out[x] = 0;
                    continue;
                }
                DWORD rgb = 0;
                for (int i = 0; i < 3; i++) {
                    const int pm = static_cast<int>((va >> (8 * i)) & 0xFF) * aa * (256 - ti) + static_cast<int>((vb >> (8 * i)) & 0xFF) * ab * ti;
                    rgb |= static_cast<DWORD>(std::min(255, (pm + a * 128) / (a * 256))) << (8 * i);
                }
                out[x] = rgb | (static_cast<DWORD>(a) << 24);
            }
        });
    }

    // Copy of a picture (used to keep the old state during a transition)
    void CopyCanvas(const CDibCanvas& from, CDibCanvas& to)
    {
        GdiFlush();
        memcpy(to.Bits(), from.Bits(), static_cast<size_t>(from.Width()) * from.Height() * 4);
    }

    // TV options submenus (display order only; each option keeps its own settings key).
    // TvOpt::Count stands for the "Subtitle options" row. New groups (e.g. remote keys) go here.
    struct OptionSection {
        LPCWSTR heading;
        std::vector<TvOpt> opts;
        bool barButtons = false; // followed by the bar's buttons (show / hide, order)
        bool keys = false;       // followed by the remote key assignments
        LPCWSTR icon = L"";      // Segoe MDL2 glyph for its row on the Settings page
        std::vector<std::pair<size_t, LPCWSTR>> groups = {}; // sub-heading before opts[index]
    };

    // Remote keys submenu: actions whose key can be set by pressing it. Positive ids are
    // MPC-HC commands (stored in MPC-HC's own key table, same as Options > Keys); the
    // negative ones are TV-only extra keys for Back / OK.
    constexpr int kExtraBackKey = -1;
    constexpr int kExtraOkKey = -2;
    constexpr int kBarKey = -3; // TV-only: shows the control bar during playback (default Down)
    // Arrow keys during playback (Button / key mapping > Arrow keys): TV actions; a positive value is
    // an MPC-HC command. kArrowDefault = not set (see CTvMenu::ArrowAction).
    constexpr int kArrowDefault = -1000;
    constexpr int kActNothing = -100, kActPass = -101, kActSeekBack = -102, kActSeekFwd = -103, kActShowBar = -104,
                  kActSubtitles = -105, kActAudio = -106, kActChapters = -107, kActInfo = -108, kActSettings = -109;
    struct KeyAction {
        int id;
        LPCWSTR name;
    };
    // Grouped: an entry with id 0 is a heading. All ids are MPC-HC commands in its key table (or the
    // TV-only extra keys), so a key set here is the same as one set in Options > Keys.
    const KeyAction kKeyActions[] = {
        { 0, L"TV menu" },
        { kBarKey, L"Show the control bar" },
        { ID_TV_AUDIO, L"Audio list" },
        { ID_TV_SUBTITLES, L"Subtitles list" },
        { ID_TV_INFOCARD, L"Show the info card" },
        { ID_TV_PAUSECARD, L"Show the pause card" },
        { kExtraBackKey, L"Back (extra key)" },
        { kExtraOkKey, L"OK (extra key)" },
        { ID_TV_MODE, L"TV Mode on / off" },
        // the bar's other buttons: only listed with a key set (IsBarShortcut), added with "Add a shortcut"
        { ID_TV_BAR_SETTINGS, L"Settings" },
        { ID_TV_BAR_MADVR, L"madVR" },
        { ID_TV_BAR_VIDEO, L"Video" },
        { ID_TV_BAR_CHAPTERS, L"Chapters" },
        { ID_TV_BAR_PLAYLISTS, L"Blu-ray playlists" },
        { ID_TV_BAR_VIDEOINFO, L"Info" },
        { ID_TV_BAR_AUDIOINFO, L"Audio info" },
        { ID_TV_BAR_SHADERS, L"Shaders" },
        { ID_TV_BAR_SKIPBACK, L"Skip back" },
        { ID_TV_BAR_SKIPFORWARD, L"Skip forward" },
        { ID_TV_BAR_POWER, L"Power menu" },
        { 0, L"Playback" },
        { ID_PLAY_PLAYPAUSE, L"Play / pause" },
        { ID_PLAY_PLAY, L"Play" },
        { ID_PLAY_PAUSE, L"Pause" },
        { ID_PLAY_STOP, L"Stop" },
        { ID_NAVIGATE_SKIPFORWARD, L"Next chapter / file" },
        { ID_NAVIGATE_SKIPBACK, L"Previous chapter / file" },
        { ID_PLAY_FRAMESTEP, L"Next frame" },
        { ID_PLAY_FRAMESTEP_BACK, L"Previous frame" },
        { ID_PLAY_INCRATE, L"Faster" },
        { ID_PLAY_DECRATE, L"Slower" },
        { ID_PLAY_RESETRATE, L"Normal speed" },
        { ID_PLAY_REPEAT_AB, L"A-B repeat" },
        // MPC-HC's jumps; their distances are in TV options > Seeking (= Options > Tweaks)
        { 0, L"Jumps" },
        { ID_PLAY_SEEKFORWARDSMALL, L"Small jump forward" },
        { ID_PLAY_SEEKBACKWARDSMALL, L"Small jump back" },
        { ID_PLAY_SEEKFORWARDMED, L"Medium jump forward" },
        { ID_PLAY_SEEKBACKWARDMED, L"Medium jump back" },
        { ID_PLAY_SEEKFORWARDLARGE, L"Big jump forward" },
        { ID_PLAY_SEEKBACKWARDLARGE, L"Big jump back" },
        { 0, L"Audio" },
        { ID_VOLUME_UP, L"Volume up" },
        { ID_VOLUME_DOWN, L"Volume down" },
        { ID_VOLUME_MUTE, L"Mute" },
        { ID_STREAM_AUDIO_NEXT, L"Next audio track" },
        { ID_STREAM_AUDIO_PREV, L"Previous audio track" },
        { 0, L"Subtitles" },
        { ID_STREAM_SUB_ONOFF, L"Subtitles on / off" },
        { ID_STREAM_SUB_NEXT, L"Next subtitle track" },
        { ID_STREAM_SUB_PREV, L"Previous subtitle track" },
        { ID_SUB_DELAY_UP, L"Subtitle delay +" },
        { ID_SUB_DELAY_DOWN, L"Subtitle delay -" },
        { 0, L"Picture" },
        { ID_VIEW_FULLSCREEN, L"Fullscreen" },
        { ID_ASPECTRATIO_NEXT, L"Next aspect ratio" },
        { ID_VIEW_VF_NORMAL, L"Zoom: normal" },
        { ID_VIEW_VF_FROMINSIDE, L"Zoom: touch window from inside" },
        { ID_VIEW_VF_FROMOUTSIDE, L"Zoom: touch window from outside" },
        { 0, L"Player" },
        { ID_VIEW_OSD_DISPLAY_TIME, L"Show the time (MPC-HC message)" },
        { ID_VIEW_OSD_SHOW_FILENAME, L"Show the file name (MPC-HC message)" },
        { ID_FILE_CLOSE_AND_RESTORE, L"Close the file" },
        { ID_FILE_EXIT, L"Exit the player" },
        { 0, L"Menu shape" }, // Video > Menu shape (anamorphic lenses)
        { ID_TV_SHAPE_NEXT, L"Next shape" },
        { ID_TV_SHAPE_AUTO, L"Auto" },
        { ID_TV_SHAPE_OFF, L"Off" },
        { ID_TV_SHAPE_125, L"1.25" },
        { ID_TV_SHAPE_133, L"1.33" },
        { ID_TV_SHAPE_CUSTOM1, L"Custom 1" },
        { ID_TV_SHAPE_CUSTOM2, L"Custom 2" },
        { ID_TV_SHAPE_CUSTOM3, L"Custom 3" },
        { ID_TV_SHAPE_CUSTOM4, L"Custom 4" },
    };
    bool IsBarShortcut(int action) { return action >= ID_TV_BAR_SETTINGS && action <= ID_TV_BAR_PLAYLISTS; }
    LPCTSTR kExtraBackKeyName = _T("ExtraBackKey");
    LPCTSTR kExtraOkKeyName = _T("ExtraOkKey");
    LPCTSTR kBarKeyName = _T("BarKey");
    LPCTSTR kBarKeyTakenName = _T("BarKeyTaken"); // the arrow that was the bar's until another action took it
    const UINT kArrowKeys[4] = { VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN }; // ArrowAction slots / 2

    // Readable name of a plain virtual key (for the TV-only extra keys)
    CStringW VirtualKeyName(UINT vk)
    {
        if (vk == 0) {
            return L"Not set";
        }
        if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) { // Windows' name for these is that of a letter with the same scan code
            static const LPCWSTR names[] = { // as MPC-HC's Keys page has them
                L"Browser Back", L"Browser Forward", L"Browser Refresh", L"Browser Stop", L"Browser Search", L"Browser Favorites", L"Browser Home",
                L"Volume Mute", L"Volume Down", L"Volume Up", L"Media Next Track", L"Media Prev Track", L"Media Stop", L"Media Play/Pause",
                L"Launch Mail", L"Launch Media Select", L"Launch App1", L"Launch App2"
            };
            static_assert(_countof(names) == VK_LAUNCH_APP2 - VK_BROWSER_BACK + 1, "one name per key");
            return names[vk - VK_BROWSER_BACK];
        }
        UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        switch (vk) { // extended keys need the extended bit for the right name
            case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT:
            case VK_END: case VK_HOME: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
                scan |= 0x100;
                break;
        }
        wchar_t name[64] = {};
        if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, _countof(name)) > 0) {
            return name;
        }
        CStringW s;
        s.Format(TvFmt(L"Key 0x%02X"), vk);
        return s;
    }
    const OptionSection kOptionSections[] = {
        // how everything looks (colours, font, motion, where the overlay is drawn) and how menus look and behave
        { L"Appearance", { TvOpt::AccentColour, TvOpt::AccentBrightness, TvOpt::FontFace, TvOpt::BackgroundColour, TvOpt::BackgroundOpacity, TvOpt::LogoChoice,
                           TvOpt::MenuTextPct, TvOpt::MenuArea, TvOpt::KeyHints, TvOpt::MenuHideSec, TvOpt::WrapAround, TvOpt::WrapWhileHeld, TvOpt::HoldSpeedupValues,
                           TvOpt::AnimSpeed, TvOpt::SmoothPlayhead, TvOpt::OverlayMode, TvOpt::HdrMenuWhite },
          false, false, L"\xE790", { { 0, L"Look" }, { 6, L"Menus" }, { 13, L"Motion and drawing" } } },
        // everything about the bar: when it shows, what's on it, how it looks and where it is, then its buttons (show / hide, order)
        { L"Control bar", { TvOpt::ShowOnStart, TvOpt::ShowOnPause, TvOpt::PauseCardBar, TvOpt::ShowOnMouse, TvOpt::BarHideSec, TvOpt::BarOpensOn, TvOpt::BarPausePlay,
                            TvOpt::TimeDisplay, TvOpt::ShowClock, TvOpt::ClockFormat, TvOpt::ShowEndsAt, TvOpt::ButtonLabels,
                            TvOpt::BarSizePct, TvOpt::BarRaise, TvOpt::BarFill, TvOpt::BarOpacity, TvOpt::BarIconBrightness, TvOpt::BarIconOpacity,
                            TvOpt::HoldOk, TvOpt::SkipBackSec, TvOpt::SkipFwdSec },
          true, false, L"\xE768", { { 0, L"When it shows" }, { 7, L"What's on it" }, { 12, L"Look" }, { 18, L"Button actions" } } },
        // the player around the bar: starting, pausing, the end of a file, Back; partly MPC-HC's own settings
        { L"Player", { TvOpt::ResumeLast, TvOpt::RememberFilePos, TvOpt::LaunchFullscreen,
                       TvOpt::ExitFullscreenAtEnd, TvOpt::AfterPlayback, TvOpt::BackAction, TvOpt::ServerReport, TvOpt::ServerResume,
                       TvOpt::NextPopup, TvOpt::NextPopupSec, TvOpt::NextAutoPlay, TvOpt::NextTracks, TvOpt::NextOverBar, TvOpt::NextInApp },
          false, false, L"\xE714", { { 0, L"Starting" }, { 3, L"At the end of a file" }, { 5, L"Keys" },
                                     { 6, L"Jellyfin / Emby / Plex streams" } } },
        // the card with the title and key facts: when a file starts, and as the pause screen; where it is and what it shows are
        // set on the card itself (OpenCardPlace), for each of the two
        { L"Info card", { TvOpt::StartInfoOn, TvOpt::StartInfoSec, TvOpt::CardStartPlace, TvOpt::PauseScreenOn, TvOpt::PauseScreen, TvOpt::CardPausePlace, TvOpt::PauseOneCard },
          false, false, L"\xE946", { { 0, L"When a file starts" }, { 3, L"While paused" } } },
        { L"Seeking", { TvOpt::ShowOnSeek, TvOpt::SeekCardPlace, TvOpt::SeekThumb, TvOpt::SeekMode, TvOpt::SeekStepSec, TvOpt::HoldSpeedup, TvOpt::SmoothScrub,
                        TvOpt::ChapterSnap,
                        TvOpt::JumpSmall, TvOpt::JumpMedium, TvOpt::JumpLarge },
          false, false, L"\xE916", { { 0, L"Left / Right" }, { 8, L"Jump distances (keys)" } } },
        { L"Audio and subtitles", { TvOpt::Count, TvOpt::AudioDelayStepMs, TvOpt::SubDelayStepMs }, false, false, L"\xEC42" }, // the bar's subtitle icon
        { L"Preview picture", { TvOpt::SeekThumb, TvOpt::SeekThumbSize, TvOpt::SeekThumbOpacity, TvOpt::SeekThumbSmooth, TvOpt::SeekThumbGpu } }, // opened from Seeking, shows it live
        { L"Button / key mapping", {}, false, true, L"\xE765" },
    };
    // Pause screen delay in ms; 0 = switched off, 1 = right away
    int PauseScreenMs()
    {
        const int seconds = CTvMode::Get(TvOpt::PauseScreen);
        return !CTvMode::IsOn(TvOpt::PauseScreenOn) ? 0 : seconds < 0 ? 1 : seconds * 1000;
    }

    // One line under the TV options list explaining the focused option
    LPCWSTR OptionHelp(TvOpt opt)
    {
        switch (opt) {
            case TvOpt::AccentColour: return L"Color of the highlight, the seek line and the focus circle";
            case TvOpt::AccentBrightness: return L"Darker or lighter version of the accent color";
            case TvOpt::FontFace: return L"Font of all TV menus, the bar and the info panels";
            case TvOpt::BackgroundOpacity: return L"How much of the picture shows through the menus (text stays solid)";
            case TvOpt::BarOpacity: return L"How much of the picture shows through the control bar (text stays solid)";
            case TvOpt::BackgroundColour: return L"Color behind the menus and the bar; Custom uses the color below";
            case TvOpt::BarIconBrightness: return L"Dims the bar's icons; the selected button stays bright (shown below)";
            case TvOpt::BarIconOpacity: return L"Makes the bar's icons see-through; the selected button stays solid (shown below)";
            case TvOpt::MenuTextPct: return L"Size of the menus and lists";
            case TvOpt::BarSizePct: return L"Size of the control bar (shown below while this is selected)";
            case TvOpt::BarRaise: return L"How far the bar is above the bottom edge, in % of the height; menus and cards stay above it";
            case TvOpt::BarFill: return L"With the bar moved up: its background goes on down to the bottom edge";
            case TvOpt::MenuArea: return L"For screen masking. Auto: where madVR puts its own messages. Inside the picture: never on black bars";
            case TvOpt::KeyHints: return L"The line of key hints at the bottom of the menus";
            case TvOpt::MenuHideSec: return L"Close a menu on its own after this long without a key";
            case TvOpt::WrapAround: return L"Up on the first row goes to the last, Down on the last to the first";
            case TvOpt::WrapWhileHeld: return L"Also while a key is held: the list keeps going round instead of stopping at the end";
            case TvOpt::HoldSpeedupValues: return L"Holding Left / Right on a madVR value changes it faster the longer it's held";
            case TvOpt::ClockFormat: return L"Clock, \"Ends at\" and the pause screen: Windows' own format, 24-hour or 12-hour";
            case TvOpt::LogoChoice: return L"What the player shows with no file: MPC-HC's logo, the MPC-HC TV logo, or nothing (black)";
            case TvOpt::MadVrBuild: return L"Which madVR the madVR pages are for; Auto recognizes it from madVR's file";
            case TvOpt::BackupAsk: return L"Off: backups go to Documents\\MPC-HC TV\\Backups and restore lists them. On: a file window each time";
            case TvOpt::AnimSpeed: return L"Fades, slides and glides; Off makes every change instant";
            case TvOpt::SmoothPlayhead: return L"The playhead dot glides to its new place; off for slower PCs";
            case TvOpt::OverlayMode: return L"Own window works with any renderer; inside madVR for HDR passthrough";
            case TvOpt::HdrMenuWhite:
                return CTvMode::Get(TvOpt::OverlayMode) == 1 ? L"White in the menus with HDR passthrough. As Windows: its SDR content brightness, also the most an own window can have"
                                                             : L"White in the menus with HDR passthrough. As Windows: its SDR content brightness";
            case TvOpt::ShowOnStart: return L"Show the bar when a file starts playing";
            case TvOpt::ShowOnPause:
                return PauseScreenMs() == 1 && !CTvMode::IsOn(TvOpt::PauseCardBar) ? L"The pause card shows right away instead of the bar; with the option below both show"
                                                                                  : L"Show the bar while paused";
            case TvOpt::PauseCardBar: return L"On: paused, the bar stays with the pause card above it. Off: the pause card takes its place";
            case TvOpt::PauseScreenOn: return L"The card with the time and end time added, after a while paused";
            case TvOpt::CardStartPlace:
            case TvOpt::CardPausePlace: return L"Shows the card on the picture: change where it is and what it shows, live";
            case TvOpt::SeekCardPlace: return L"Shows the time on the picture: change where it is, live";
            case TvOpt::SeekThumb: return CTvMode::Get(TvOpt::SeekMode) == 1 ? L"Jumping right away, the film itself is there: only shown for the mouse on the seek line"
                                                                             : L"A small picture of the film at that place; the file is opened a second time for it";
            case TvOpt::SeekThumbSize: return L"Its width, in % of the screen";
            case TvOpt::SeekThumbOpacity: return L"Below 100 % the film shows through the picture";
            case TvOpt::SeekThumbSmooth: return L"How often the picture changes while seeking; more often takes more processor time";
            case TvOpt::SeekThumbGpu: return L"Graphics card: less processor time, but a lot of its memory while seeking (given back right after)";
            case TvOpt::PauseOneCard: return L"Up while paused: on, the info card replaces the pause card; off, both show";
            case TvOpt::PauseScreen: return L"How long paused (without a key) before the card shows";
            case TvOpt::ShowOnMouse: return L"Right away: any mouse move shows the bar. At the bottom: only where the bar is";
            case TvOpt::BarHideSec: return L"Hide the bar after this long without a key while playing";
            case TvOpt::BarOpensOn: return L"What is selected when the bar opens";
            case TvOpt::BarPausePlay: return L"On: when pausing opens the bar, Play is selected, so OK plays on. Off: as set above";
            case TvOpt::TimeDisplay: return L"Right of the seek line: the length, or the time left";
            case TvOpt::ShowClock: return L"The current time on the bar";
            case TvOpt::ShowEndsAt: return L"When the file will end, on the bar";
            case TvOpt::ButtonLabels: return L"The name of the selected button, under it";
            case TvOpt::HoldOk: return L"Holding OK on the bar opens a page; a short OK acts when let go";
            case TvOpt::BackAction: return L"What Back / Esc does when no menu or bar is showing";
            case TvOpt::ResumeLast: return L"Started without a file: carry on with the last one if it was stopped part-way";
            case TvOpt::UpdateCheck: return L"Asks GitHub when the player starts. A new version is marked on the Settings button";
            case TvOpt::UpdateEvery: return L"How long after the last check it asks again";
            case TvOpt::UpdateNotice: return L"A small note in the corner for a few seconds, once for each new version";
            case TvOpt::RememberFilePos: return L"MPC-HC carries on where a file was stopped (off if a media server handles resume)";
            case TvOpt::ServerReport: return L"Playing a Jellyfin / Emby / Plex stream: the server shows it as playing and keeps the position";
            case TvOpt::ServerResume: return L"Playing a Jellyfin / Emby / Plex stream: start where it was stopped last time";
            case TvOpt::StartInfoOn: return L"A card with the title, resolution, HDR and sound at the start";
            case TvOpt::StartInfoSec: return L"How long the card stays";
            case TvOpt::NextPopup: return L"Jellyfin / Emby: when the next episode is offered; Last chapter: as it begins. Off also stops it starting by itself";
            case TvOpt::NextPopupSec: return L"For the fixed time, and for files without a last chapter of up to 2 minutes";
            case TvOpt::NextOverBar: return L"The next episode pop-up stays while the control bar shows; off: it comes back once the bar hides";
            case TvOpt::NextInApp: return L"Emby / Jellyfin: when the player closes after another episode, the app opens that episode's page";
            case TvOpt::NextAutoPlay: return L"The next episode starts when this one ends, unless you pick Not now; off: it waits for your choice";
            case TvOpt::NextTracks: return L"The next episode starts with this one's audio language and subtitles (or none), if it has them";
            case TvOpt::LaunchFullscreen: return L"Files open in fullscreen";
            case TvOpt::ExitFullscreenAtEnd: return L"Back to the window when a file has played to the end";
            case TvOpt::AfterPlayback: return L"What happens when a file has played to the end";
            case TvOpt::SkipBackSec: return L"How far the skip back button goes";
            case TvOpt::SkipFwdSec: return L"How far the skip forward button goes";
            case TvOpt::ShowOnSeek: return L"What Left / Right show while seeking during playback";
            case TvOpt::SeekMode: return L"Jump once you stop pressing, on every press, or only when you press OK (Back cancels)";
            case TvOpt::SeekStepSec: return L"How far one Left / Right press moves";
            case TvOpt::HoldSpeedup: return L"Holding Left / Right moves faster the longer it's held";
            case TvOpt::SmoothScrub: return L"Holding Left / Right glides the preview; off for slower PCs";
            case TvOpt::ChapterSnap: return L"A press landing within 5 s of the next chapter stops on it";
            case TvOpt::JumpSmall: case TvOpt::JumpMedium: case TvOpt::JumpLarge:
                return L"MPC-HC's own jumps, for keys set in Button / key mapping";
            case TvOpt::AudioDelayStepMs: return L"How much one Left / Right press changes the audio delay";
            case TvOpt::SubDelayStepMs: return L"How much one Left / Right press changes the subtitle delay";
            case TvOpt::SubFont: return L"Font of the subtitles";
            case TvOpt::SubSize: return L"Size of the subtitles";
            case TvOpt::SubColour: return L"Color of the subtitle text";
            case TvOpt::SubOpacity: return L"How solid the subtitle text is";
            case TvOpt::SubBorderStyle: return L"An outline around the letters, or a box behind them";
            case TvOpt::SubOutlineWidth: return L"Thickness of the outline (or the box's padding)";
            case TvOpt::SubOutlineOpacity: return L"How solid the outline or box is";
            case TvOpt::SubShadowDepth: return L"Distance of the shadow; 0 = no shadow";
            case TvOpt::SubShadowOpacity: return L"How solid the shadow is";
            case TvOpt::SubMargin: return L"Distance of the subtitles from the top and bottom";
            case TvOpt::SubSizeCurve: return L"Another size in wide or narrow pictures, for subtitles inside the picture (madVR: Move subtitles)";
            case TvOpt::SubMarginCurve: return L"Another distance from the top and bottom in wide or narrow pictures, for subtitles inside the picture (madVR: Move subtitles)";
            case TvOpt::SubScene: return L"Darker subtitles in dark scenes, brighter ones in bright scenes. Needs madVR and MPC-HC's own subtitles";
            case TvOpt::SubSceneCurve: return L"How bright the subtitles are in dark, medium and bright scenes";
            case TvOpt::SubSideMargin: return L"Distance of the subtitles from the left and right. A bigger distance breaks long lines sooner";
            case TvOpt::SubRelativeTo: return L"Place subtitles in the window or on the picture";
            case TvOpt::SubOverrideStyled: return L"Subtitles that bring their own fonts and colors use this style instead (signs lose their look)";
            case TvOpt::SubTextureRes: return L"Subtitles are drawn up to this size, then stretched to the display. Higher is sharper, lower is faster";
            case TvOpt::MenuShape: return L"For anamorphic lenses: how much wider the lens makes the picture. Auto follows madVR's lens setting";
            case TvOpt::ShapeSubtitles: return L"Gives the subtitles the same shape as the menus";
            case TvOpt::ShapeSubtitleSize: case TvOpt::ShapeMenuSize:
                return L"Squeeze width: as big as without the lens. Extend height: as much bigger as the lens makes the picture";
            case TvOpt::ShapeCustom1: case TvOpt::ShapeCustom2: case TvOpt::ShapeCustom3: case TvOpt::ShapeCustom4:
                return L"Your own shape: above 1 when the menus look too wide, below 1 when they look too narrow";
            default: return L"";
        }
    }

    // MPC-HC's own default subtitle style, cut down (Options > Subtitles > Default Style)
    const OptionSection kSubStyleSections[] = {
        { L"Text", { TvOpt::SubFont, TvOpt::SubSize, TvOpt::SubColour, TvOpt::SubOpacity } },
        { L"Border", { TvOpt::SubBorderStyle, TvOpt::SubOutlineWidth, TvOpt::SubOutlineOpacity,
                       TvOpt::SubShadowDepth, TvOpt::SubShadowOpacity } },
        { L"Position", { TvOpt::SubMargin, TvOpt::SubSideMargin, TvOpt::SubRelativeTo } },
        { L"By picture shape", { TvOpt::SubSizeCurve, TvOpt::SubMarginCurve } },
        { L"Brightness by scene", { TvOpt::SubScene, TvOpt::SubSceneCurve } },
        { L"Styled subtitles", { TvOpt::SubOverrideStyled } },
        { L"Resolution", { TvOpt::SubTextureRes } },
    };

    // Video > Menu shape
    const TvOpt kUpdateOptions[] = { TvOpt::UpdateCheck, TvOpt::UpdateEvery, TvOpt::UpdateNotice }; // Settings > Updates > Automatic

    // A new version waits: an arrow down onto a line, on a disc (the Settings button and the Updates row)
    void DrawUpdateMark(CDibCanvas& canvas, float cx, float cy, float r, COLORREF disc, COLORREF ink) {
        GdiFlush();
        canvas.FillCircleAA(cx, cy, r, disc);
        const float stem = r * 0.13f, head = r * 0.40f, top = cy - r * 0.58f, neck = cy + r * 0.02f, tip = cy + r * 0.34f, line = cy + r * 0.52f;
        canvas.FillRoundPolyAA({ { cx - stem, top }, { cx + stem, top }, { cx + stem, neck + r * 0.05f }, { cx - stem, neck + r * 0.05f } }, stem * 0.5f, ink);
        canvas.FillRoundPolyAA({ { cx - head, neck - r * 0.04f }, { cx + head, neck - r * 0.04f }, { cx, tip } }, r * 0.05f, ink);
        canvas.FillRoundPolyAA({ { cx - head, line - stem * 0.8f }, { cx + head, line - stem * 0.8f }, { cx + head, line + stem * 0.8f }, { cx - head, line + stem * 0.8f } }, stem * 0.5f, ink);
    }

    const OptionSection kShapeSections[] = {
        { L"Menu shape", { TvOpt::MenuShape, TvOpt::ShapeSubtitles, TvOpt::ShapeSubtitleSize, TvOpt::ShapeMenuSize } },
        { L"Custom shapes", { TvOpt::ShapeCustom1, TvOpt::ShapeCustom2, TvOpt::ShapeCustom3, TvOpt::ShapeCustom4 } },
    };
    constexpr size_t kKeysSection = _countof(kOptionSections) - 1; // Button / key mapping
    constexpr size_t kThumbSection = _countof(kOptionSections) - 2; // Seeking > Preview picture: not in the list of sections

    std::map<CStringW, HFONT>* g_fontCache = nullptr;
    size_t g_fontCacheSize = 0;
    HFONT MakeFont(int height, int weight, LPCWSTR face = nullptr) {
        if (!face) {
            face = g_fontFace; // the "Font" TV option (icons pass their own font)
            // With Segoe UI / Segoe UI Light, bold text uses the real "Segoe UI Semibold" face at
            // normal weight: asking GDI for a heavier weight on top of it (or on the Light face)
            // makes Windows thicken the strokes artificially, which looks smudgy.
            if (weight >= FW_SEMIBOLD && (_wcsicmp(face, L"Segoe UI Light") == 0 || _wcsicmp(face, L"Segoe UI") == 0)) {
                face = L"Segoe UI Semibold";
                weight = FW_NORMAL;
            }
        }
        // Fonts are kept and reused (every frame asks for the same few); ReleaseFont does nothing.
        // The cache is emptied when it grows (sizes change with the output / options), between frames.
        static std::map<CStringW, HFONT> cache;
        CStringW key;
        key.Format(L"%d|%d|%s", height, weight, face);
        if (auto it = cache.find(key); it != cache.end()) {
            return it->second;
        }
        HFONT f = CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
        cache[key] = f;
        g_fontCacheSize = cache.size();
        g_fontCache = &cache;
        return f;
    }
    void ReleaseFont(HFONT) {} // owned by MakeFont's cache
    // Called at the start of a frame (no font is selected into a DC then)
    void TrimFontCache()
    {
        if (g_fontCache && g_fontCache->size() > 96) {
            for (auto& kv : *g_fontCache) {
                DeleteObject(kv.second);
            }
            g_fontCache->clear();
        }
    }

    // a -> b by f (0..1)
    COLORREF Mix(COLORREF a, COLORREF b, float f) {
        auto ch = [f](int x, int y) { return static_cast<BYTE>(x + (y - x) * f + 0.5f); };
        return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
    }

    void FillSolid(HDC hdc, const RECT& r, COLORREF c) {
        HBRUSH br = CreateSolidBrush(c);
        FillRect(hdc, &r, br);
        DeleteObject(br);
    }

    // TV Mode's own English text is drawn (and measured) in the interface language (TvText). Text from the
    // file or the PC (titles, track and chapter names, file names) is drawn as it is, inside a RawText scope.
    thread_local bool t_rawText = false;
    struct RawText {
        bool old;
        explicit RawText(bool on) : old(t_rawText) { t_rawText = on || old; }
        ~RawText() { t_rawText = old; }
        RawText(const RawText&) = delete;
        RawText& operator=(const RawText&) = delete;
    };
    LPCWSTR TvShown(LPCWSTR text) { return t_rawText ? text : TvText(text); }

    // Text with Hebrew or Arabic letters is read right to left, so mixed text ("(LAV)", a time, a key name)
    // lands on the correct side of the words around it.
    UINT RtlReading(LPCWSTR text) {
        for (; *text; ++text) {
            const wchar_t c = *text;
            if ((c >= 0x0590 && c <= 0x08FF) || (c >= 0xFB1D && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFF)) {
                return DT_RTLREADING;
            }
        }
        return 0;
    }

    void DrawLine(HDC hdc, HFONT font, COLORREF color, LPCWSTR text, RECT r, UINT align) {
        SelectObject(hdc, font);
        SetTextColor(hdc, color);
        LPCWSTR shown = TvShown(text);
        DrawTextW(hdc, shown, -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | RtlReading(shown));
    }

    // A short text under a 2x2 transform `m` (slanted / flattened letters), with the centre of its ink
    // box at (cx, cy) to a quarter pixel: drawn at 4x into a small bitmap, averaged down, blended into
    // `bits` (w x h, B G R A) in `color`. GDI alone can only place text on whole pixels, which shows on
    // letters a few pixels tall. The coverage is kept per `key` + quarter-pixel position.
    void DrawTextCentredAA(BYTE* bits, int w, int h, HFONT font, LPCWSTR text, const float m[4], const RECT& r, float cx, float cy,
                           COLORREF color, const CStringW& key)
    {
        struct Mask {
            int x0 = 0, y0 = 0, size = 0; // relative to floor(cx), floor(cy)
            std::vector<BYTE> a;
        };
        static std::map<CStringW, Mask> cache;
        if (cache.size() > 96) {
            cache.clear();
        }
        const float fx = std::floor(cx), fy = std::floor(cy);
        const int qx = static_cast<int>((cx - fx) * 4.0f + 0.5f), qy = static_cast<int>((cy - fy) * 4.0f + 0.5f);
        CStringW k;
        k.Format(L"%s|%d|%d", key.GetString(), qx, qy);
        auto it = cache.find(k);
        if (it == cache.end()) {
            Mask mk;
            const int D = 2 * std::max<int>(r.right - r.left, r.bottom - r.top) + 4; // device pixels around the letter
            const int S = D * 4;
            BITMAPINFO bi = {};
            bi.bmiHeader = { sizeof(BITMAPINFOHEADER), S, -S, 1, 32, BI_RGB };
            BYTE* src = nullptr;
            HDC mdc = CreateCompatibleDC(nullptr);
            HBITMAP hbm = mdc ? CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&src), nullptr, 0) : nullptr;
            if (hbm && src) {
                HGDIOBJ oldBm = SelectObject(mdc, hbm);
                SetBkMode(mdc, TRANSPARENT);
                SetGraphicsMode(mdc, GM_ADVANCED);
                // 1) the letter upright (4x): the centre of its ink box in its own coordinates. Centring that
                // point, slanted with the letter, is centring it on the face's plane (a slanted letter's upright
                // screen box is uneven for shapes like "V", so its middle isn't the letter's)
                memset(src, 0, static_cast<size_t>(S) * S * 4);
                const XFORM up = { 4.0f, 0.0f, 0.0f, 4.0f, S / 2.0f, S / 2.0f };
                SetWorldTransform(mdc, &up);
                DrawLine(mdc, font, RGB(255, 255, 255), text, r, DT_CENTER);
                GdiFlush();
                int x0 = S, x1 = -1, y0 = S, y1 = -1;
                for (int y = 0; y < S; y++) {
                    for (int x = 0; x < S; x++) {
                        if (src[(static_cast<size_t>(y) * S + x) * 4 + 1] > 96) {
                            x0 = std::min(x0, x);
                            x1 = std::max(x1, x);
                            y0 = std::min(y0, y);
                            y1 = std::max(y1, y);
                        }
                    }
                }
                // 2) the letter as it shows (slanted / flattened, 4x), origin in the middle of the bitmap
                memset(src, 0, static_cast<size_t>(S) * S * 4);
                const XFORM t = { 4.0f * m[0], 4.0f * m[1], 4.0f * m[2], 4.0f * m[3], S / 2.0f, S / 2.0f };
                SetWorldTransform(mdc, &t);
                DrawLine(mdc, font, RGB(255, 255, 255), text, r, DT_CENTER);
                GdiFlush();
                if (x1 >= x0) {
                    // where the letter's own centre lands (4x pixels), then the shift that puts it on (cx, cy):
                    // the device area starts D/2 left / up of floor(c)
                    const float lx = ((x0 + x1 + 1) / 2.0f - S / 2.0f) / 4.0f, ly = ((y0 + y1 + 1) / 2.0f - S / 2.0f) / 4.0f;
                    const int ux = static_cast<int>(std::lround(S / 2.0f + 4.0f * (m[0] * lx + m[2] * ly)));
                    const int uy = static_cast<int>(std::lround(S / 2.0f + 4.0f * (m[1] * lx + m[3] * ly)));
                    const int sx = (D / 2) * 4 + qx - ux, sy = (D / 2) * 4 + qy - uy;
                    mk.x0 = -D / 2;
                    mk.y0 = -D / 2;
                    mk.size = D;
                    mk.a.assign(static_cast<size_t>(D) * D, 0);
                    for (int y = 0; y < D; y++) {
                        for (int x = 0; x < D; x++) {
                            int sum = 0;
                            for (int j = 0; j < 4; j++) {
                                const int yy = y * 4 + j - sy;
                                if (yy < 0 || yy >= S) {
                                    continue;
                                }
                                for (int i = 0; i < 4; i++) {
                                    const int xx = x * 4 + i - sx;
                                    if (xx >= 0 && xx < S) {
                                        sum += src[(static_cast<size_t>(yy) * S + xx) * 4 + 1];
                                    }
                                }
                            }
                            mk.a[static_cast<size_t>(y) * D + x] = static_cast<BYTE>(sum / 16);
                        }
                    }
                }
                SelectObject(mdc, oldBm);
            }
            if (hbm) {
                DeleteObject(hbm);
            }
            if (mdc) {
                DeleteDC(mdc);
            }
            it = cache.emplace(k, std::move(mk)).first;
        }
        const Mask& mk = it->second;
        GdiFlush();
        const int bx = static_cast<int>(fx) + mk.x0, by = static_cast<int>(fy) + mk.y0;
        for (int y = 0; y < mk.size; y++) {
            const int py = by + y;
            if (py < 0 || py >= h) {
                continue;
            }
            for (int x = 0; x < mk.size; x++) {
                const int px = bx + x;
                const int a = mk.a[static_cast<size_t>(y) * mk.size + x];
                if (a == 0 || px < 0 || px >= w) {
                    continue;
                }
                BYTE* p = bits + (static_cast<size_t>(py) * w + px) * 4;
                p[0] = static_cast<BYTE>(p[0] + ((GetBValue(color) - p[0]) * a) / 255);
                p[1] = static_cast<BYTE>(p[1] + ((GetGValue(color) - p[1]) * a) / 255);
                p[2] = static_cast<BYTE>(p[2] + ((GetRValue(color) - p[2]) * a) / 255);
            }
        }
    }

    // Where DrawLine(font, text, r, DT_CENTER) under the world transform `xf` (or none) actually puts ink:
    // the centre of its ink box, relative to the transform's origin (device pixels). Measured by drawing
    // it once into a small offscreen bitmap (font metrics don't match what shows for slanted or scaled
    // letters, or for icon glyphs that aren't centred in their box); kept per `key`.
    bool InkCentre(HFONT font, LPCWSTR text, const XFORM* xf, const RECT& r, const CStringW& key, float& ox, float& oy, UINT align = DT_CENTER)
    {
        static std::map<CStringW, std::pair<float, float>> cache;
        if (cache.size() > 64) {
            cache.clear();
        }
        const auto it = cache.find(key);
        if (it != cache.end()) {
            ox = it->second.first;
            oy = it->second.second;
            return true;
        }
        const int S = std::max<int>(16, 3 * std::max<int>(r.right - r.left, r.bottom - r.top));
        BITMAPINFO bi = {};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), S, -S, 1, 32, BI_RGB };
        BYTE* bits = nullptr;
        HDC mdc = CreateCompatibleDC(nullptr);
        HBITMAP hbm = mdc ? CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0) : nullptr;
        bool ok = false;
        if (hbm && bits) {
            HGDIOBJ oldBm = SelectObject(mdc, hbm);
            memset(bits, 0, static_cast<size_t>(S) * S * 4);
            SetBkMode(mdc, TRANSPARENT);
            SetGraphicsMode(mdc, GM_ADVANCED);
            XFORM t = xf ? *xf : XFORM { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
            t.eDx = S / 2.0f;
            t.eDy = S / 2.0f;
            SetWorldTransform(mdc, &t);
            DrawLine(mdc, font, RGB(255, 255, 255), text, r, align);
            GdiFlush();
            int x0 = S, x1 = -1, y0 = S, y1 = -1;
            for (int y = 0; y < S; y++) {
                const BYTE* row = bits + static_cast<size_t>(y) * S * 4;
                for (int x = 0; x < S; x++) {
                    if (row[x * 4 + 1] > 96) { // green: the ink (anti-aliased edges count from about a third)
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
                }
            }
            if (x1 >= x0) {
                ox = (x0 + x1 + 1) / 2.0f - S / 2.0f;
                oy = (y0 + y1 + 1) / 2.0f - S / 2.0f;
                cache[key] = { ox, oy };
                ok = true;
            }
            SelectObject(mdc, oldBm);
        }
        if (hbm) {
            DeleteObject(hbm);
        }
        if (mdc) {
            DeleteDC(mdc);
        }
        return ok;
    }

    // A font's full line height (ascent + descent), so nothing below the baseline is clipped
    int FontHeight(HDC hdc, HFONT font) {
        SelectObject(hdc, font);
        TEXTMETRICW tm = {};
        GetTextMetricsW(hdc, &tm);
        return tm.tmHeight;
    }

    int TextWidth(HDC hdc, HFONT font, LPCWSTR text) {
        // Measured the same way DrawLine draws: DrawText substitutes a fallback font for
        // characters the chosen font lacks (e.g. the arrows), GetTextExtentPoint32 doesn't,
        // so it measured too short and DrawText cut the end off with "...".
        SelectObject(hdc, font);
        RECT r = { 0, 0, 0, 0 };
        LPCWSTR shown = TvShown(text);
        DrawTextW(hdc, shown, -1, &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX | RtlReading(shown));
        return r.right - r.left;
    }

    // madVR's full output rect (in the video window's client area); OSD positions are relative to it.
    RECT GetOutputRect(IMadVROsdServices* pOsd) {
        RECT full = {}, video = {};
        if (pOsd && SUCCEEDED(pOsd->OsdGetVideoRects(&full, &video)) && full.right > full.left && full.bottom > full.top) {
            return full;
        }
        return { 0, 0, 1920, 1080 };
    }

    void GetOutputSize(IMadVROsdServices* pOsd, int& w, int& h) {
        const RECT full = GetOutputRect(pOsd);
        w = full.right - full.left;
        h = full.bottom - full.top;
    }

    CStringW FormatTime(REFERENCE_TIME rt) {
        long long s = std::max<long long>(0, rt / kSecond);
        CStringW str;
        if (s >= 3600) {
            str.Format(L"%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
        } else {
            str.Format(L"%lld:%02lld", s / 60, s % 60);
        }
        return str;
    }

    // A time of day as the TV option "Clock" says: Windows' own time format, or always 24-hour ("21:48") /
    // 12-hour ("9:48 PM")
    CStringW ClockTime(const SYSTEMTIME& st, bool seconds = false) {
        wchar_t buf[64] = {};
        const int clock = CTvMode::Get(TvOpt::ClockFormat);
        const DWORD flags = clock == 0 && !seconds ? TIME_NOSECONDS : 0;
        LPCWSTR format = clock == 1 ? (seconds ? L"HH':'mm':'ss" : L"HH':'mm") : clock == 2 ? (seconds ? L"h':'mm':'ss tt" : L"h':'mm tt") : nullptr;
        if (!GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, flags, &st, format, buf, _countof(buf))) {
            return L"";
        }
        return buf;
    }

    // Now, as minutes of the day
    int MinuteNow() {
        SYSTEMTIME st = {};
        GetLocalTime(&st);
        return st.wHour * 60 + st.wMinute;
    }

    // When a backup was made ("2026-11-30 21:48" as stored in it), with its time in the "Clock" format
    CStringW BackupWhen(const CStringW& created) {
        SYSTEMTIME st = {};
        if (swscanf_s(created, L"%hu-%hu-%hu %hu:%hu", &st.wYear, &st.wMonth, &st.wDay, &st.wHour, &st.wMinute) != 5) {
            return created;
        }
        const CStringW time = ClockTime(st);
        return time.IsEmpty() ? created : created.Left(created.Find(L' ')) + L" " + time;
    }

    // "Ends at 21:48" in the user's time format
    CStringW EndsAt(REFERENCE_TIME remaining) {
        FILETIME ftNow;
        GetSystemTimeAsFileTime(&ftNow);
        ULARGE_INTEGER t;
        t.LowPart = ftNow.dwLowDateTime;
        t.HighPart = ftNow.dwHighDateTime;
        t.QuadPart += static_cast<ULONGLONG>(std::max<REFERENCE_TIME>(0, remaining)); // both in 100 ns units
        FILETIME ftEnd = { t.LowPart, t.HighPart }, ftLocal;
        SYSTEMTIME st;
        if (!FileTimeToLocalFileTime(&ftEnd, &ftLocal) || !FileTimeToSystemTime(&ftLocal, &st)) {
            return L"";
        }
        const CStringW time = ClockTime(st);
        CStringW s;
        if (!time.IsEmpty()) {
            s.Format(TvFmt(L"Ends at %s"), time.GetString());
        }
        return s;
    }

    // Scale factor from a TvOpt percentage option
    float Scale(TvOpt opt) {
        float v = CTvMode::Get(opt) / 100.0f;
        // Menu shape > Menus: Extend height: the menus grow by the shape, so the lens shows them that much bigger
        if ((opt == TvOpt::MenuTextPct || opt == TvOpt::BarSizePct) && CTvMode::Get(TvOpt::ShapeMenuSize) == 1) {
            v *= static_cast<float>(CTvShape::Factor());
        }
        return v;
    }

    CStringW DelayText(CMainFrame* pMainFrame, bool audio = false) {
        int delay = 0;
        if (!(audio ? CTvTracks::GetAudioDelay(pMainFrame, delay) : CTvTracks::GetSubtitleDelay(pMainFrame, delay))) {
            return L"Not available";
        }
        CStringW s;
        s.Format(L"%s  %+d ms  %s", kTriLeft, delay, kTriRight);
        return s;
    }

    CStringW AudioTitle(CMainFrame* pMainFrame, int index) {
        std::vector<TvTrack> tracks;
        if (CTvTracks::GetAudio(pMainFrame, tracks)) {
            for (const auto& t : tracks) {
                if (t.index == index) {
                    return t.title;
                }
            }
        }
        return L"";
    }

    CStringW SubtitleTitle(CMainFrame* pMainFrame, int index) {
        if (index < 0) {
            return L"Off";
        }
        std::vector<TvTrack> tracks;
        bool on = false;
        if (CTvTracks::GetSubtitles(pMainFrame, tracks, on)) {
            for (const auto& t : tracks) {
                if (t.index == index) {
                    return t.title;
                }
            }
        }
        return L"";
    }

    // Index of the playing audio track, or -1.
    int CurrentAudioIndex(CMainFrame* pMainFrame) {
        std::vector<TvTrack> tracks;
        if (CTvTracks::GetAudio(pMainFrame, tracks)) {
            for (const auto& t : tracks) {
                if (t.isCurrent) {
                    return t.index;
                }
            }
        }
        return -1;
    }

    // Index of the shown subtitle track, -1 when off.
    int CurrentSubtitleIndex(CMainFrame* pMainFrame) {
        std::vector<TvTrack> tracks;
        bool on = false;
        if (CTvTracks::GetSubtitles(pMainFrame, tracks, on) && on) {
            for (const auto& t : tracks) {
                if (t.isCurrent) {
                    return t.index;
                }
            }
        }
        return -1;
    }
}

float CTvMenu::FocusFade::Progress(int target, bool& running, int& prevOut)
{
    const ULONGLONG now = GetTickCount64();
    prevOut = -1;
    if (!valid) {
        cur = target;
        prev = -1;
        start = 0;
        valid = true;
    } else if (target != cur) {
        prev = cur; // a move during a fade simply restarts it from the last focus
        cur = target;
        start = now;
    }
    if (start == 0) {
        return 1.0f;
    }
    const float t = kFocusFadeMs ? std::min(1.0f, static_cast<float>(now - start) / kFocusFadeMs) : 1.0f;
    if (t >= 1.0f) {
        start = 0;
        prev = -1;
        return 1.0f;
    }
    running = true;
    prevOut = prev;
    return t;
}

LPCWSTR CTvMenu::BarButtonName(BarButton b)
{
    switch (b) {
        case BarButton::Prev: return L"Previous";
        case BarButton::Back10: return L"Skip back";
        case BarButton::PlayPause: return L"Play / pause";
        case BarButton::Fwd30: return L"Skip forward";
        case BarButton::Next: return L"Next";
        case BarButton::Stats: return L"madVR";
        case BarButton::VideoInfo: return L"Info";
        case BarButton::AudioInfo: return L"Audio info";
        case BarButton::Subtitles: return TvText(L"Subtitles");
        case BarButton::Audio: return TvText(L"Audio");
        case BarButton::Video: return TvText(L"Video");
        case BarButton::Settings: return TvText(L"Settings");
        case BarButton::Volume: return L"Volume";
        case BarButton::Shaders: return L"Shaders";
        case BarButton::Separator: return TvText(L"Separator");
        case BarButton::Chapters: return TvText(L"Chapters");
        case BarButton::Playlists: return TvText(L"Blu-ray playlists");
        case BarButton::Fullscreen: return L"Fullscreen";
        case BarButton::Power: return L"Power menu";
        default: return L"";
    }
}

int CTvMenu::BarButtonCommand(BarButton b)
{
    switch (b) {
        case BarButton::Settings: return ID_TV_BAR_SETTINGS;
        case BarButton::Stats: return ID_TV_BAR_MADVR;
        case BarButton::Video: return ID_TV_BAR_VIDEO;
        case BarButton::Chapters: return ID_TV_BAR_CHAPTERS;
        case BarButton::Playlists: return ID_TV_BAR_PLAYLISTS;
        case BarButton::VideoInfo: return ID_TV_BAR_VIDEOINFO;
        case BarButton::AudioInfo: return ID_TV_BAR_AUDIOINFO;
        case BarButton::Shaders: return ID_TV_BAR_SHADERS;
        case BarButton::Back10: return ID_TV_BAR_SKIPBACK;
        case BarButton::Fwd30: return ID_TV_BAR_SKIPFORWARD;
        case BarButton::Power: return ID_TV_BAR_POWER;
        default: return 0;
    }
}

bool CTvMenu::CanAddShortcut(BarButton b)
{
    const int command = BarButtonCommand(b);
    return command != 0 && KeyBindings(command).empty(); // with a key it has a row already
}

// Stored as "id:on,id:on,..." (BarButton values). Missing buttons are added in their default
// place; until the layout is first changed, the older on/off options decide the info buttons.
std::vector<CTvMenu::BarItem> CTvMenu::BarLayout()
{
    std::vector<BarItem> items;
    bool seen[static_cast<int>(BarButton::Count)] = {};
    const CString stored = CTvMode::GetText(_T("BarButtons"));
    int start = 0;
    while (!stored.IsEmpty()) {
        const CString token = stored.Tokenize(_T(","), start);
        if (start < 0) {
            break;
        }
        int id = -1, on = 1;
        if (_stscanf_s(token, _T("%d:%d"), &id, &on) >= 1 && id >= 0 && id < static_cast<int>(BarButton::Count) &&
            (!seen[id] || id == static_cast<int>(BarButton::Separator))) { // separators: any number
            const BarButton b = static_cast<BarButton>(id);
            seen[id] = true;
            items.push_back({ b, on != 0 || !CanHide(b) });
        }
    }
    const BarItem defaults[] = {
        { BarButton::Prev, true }, { BarButton::Back10, true }, { BarButton::PlayPause, true }, { BarButton::Fwd30, true },
        { BarButton::Next, true },
        // Right side, default order: Volume | Subtitles, Audio | Chapters, Blu-ray playlists, Video | Info,
        // (madVR, shaders), Settings | Fullscreen, Power (the power menu, bottom right corner)
        { BarButton::Volume, true }, { BarButton::Subtitles, true }, { BarButton::Audio, true },
        { BarButton::Chapters, true }, // only drawn while the file has chapters
        { BarButton::Playlists, true }, // only drawn for a Blu-ray with more than one
        { BarButton::Video, true },
        { BarButton::VideoInfo, CTvMode::IsOn(TvOpt::VideoInfoButton) },
        { BarButton::AudioInfo, CTvMode::IsOn(TvOpt::AudioInfoButton) },
        { BarButton::Stats, CTvMode::IsOn(TvOpt::StatsButton) },
        { BarButton::Shaders, false },
        { BarButton::Settings, true },
        { BarButton::Fullscreen, true },
        { BarButton::Power, true },
    };
    for (size_t k = 0; k < _countof(defaults); k++) {
        const BarItem& d = defaults[k];
        if (!seen[static_cast<int>(d.id)]) {
            // a new button goes right after its neighbour in the default order (e.g. Video after
            // Audio); without one, after the last item of the same side
            auto pos = items.end();
            if (IsLeftButton(d.id)) {
                pos = std::find_if(items.begin(), items.end(), [](const BarItem& it) { return !IsLeftButton(it.id); });
            }
            if (k > 0) {
                const BarButton before = defaults[k - 1].id;
                auto it = std::find_if(items.begin(), items.end(), [before](const BarItem& x) { return x.id == before; });
                if (it != items.end() && IsLeftButton(before) == IsLeftButton(d.id)) {
                    pos = it + 1;
                }
            }
            items.insert(pos, d);
        }
    }
    // Left (transport) buttons first, each side in its own order
    std::stable_partition(items.begin(), items.end(), [](const BarItem& it) { return IsLeftButton(it.id); });
    // Video info and Audio info are one "Info" button now (OK switches inside): no Audio info button
    items.erase(std::remove_if(items.begin(), items.end(), [](const BarItem& it) { return it.id == BarButton::AudioInfo; }), items.end());
    // Separators: until the buttons are first edited, one between each kind of button on the right
    // (volume | subtitles, audio | chapters, video | info, madVR, shaders, settings | fullscreen, power)
    if (CTvMode::GetText(_T("BarSeparatorsSet")).IsEmpty() &&
        std::none_of(items.begin(), items.end(), [](const BarItem& it) { return it.id == BarButton::Separator; })) {
        auto groupOf = [](BarButton b) {
            switch (b) {
                case BarButton::Stats: case BarButton::Shaders: case BarButton::VideoInfo: case BarButton::AudioInfo:
                case BarButton::Settings: return 1;
                case BarButton::Subtitles: case BarButton::Audio: return 2;
                case BarButton::Video: case BarButton::Chapters: case BarButton::Playlists: return 5;
                case BarButton::Fullscreen: case BarButton::Power: return 3;
                default: return 4; // volume
            }
        };
        for (size_t i = 1; i < items.size(); i++) {
            const BarItem& a = items[i - 1];
            const BarItem& b = items[i];
            if (!IsLeftButton(a.id) && !IsLeftButton(b.id) && groupOf(a.id) != groupOf(b.id)) {
                items.insert(items.begin() + i, { BarButton::Separator, true });
                i++;
            }
        }
    }
    // The madVR button follows the renderer (shown while madVR is MPC-HC's renderer) until it is
    // switched on or off by hand in Bar buttons; from then on that choice stays.
    if (CTvMode::GetText(_T("MadVrButtonSet")).IsEmpty()) {
        for (auto& it : items) {
            if (it.id == BarButton::Stats) {
                it.on = IsMadVrRenderer();
            }
        }
    }
    return items;
}

void CTvMenu::SaveBarLayout(const std::vector<BarItem>& items)
{
    CString s;
    for (const BarItem& it : items) {
        if (!s.IsEmpty()) {
            s += _T(",");
        }
        s.AppendFormat(_T("%d:%d"), static_cast<int>(it.id), it.on ? 1 : 0);
    }
    CTvMode::SetText(_T("BarButtons"), s);
    CTvMode::SetText(_T("BarSeparatorsSet"), _T("1")); // separators are now the ones stored above
}

// madVR panel ---------------------------------------------------------------
// madVR keeps display-related settings (e.g. the HDR mode) per display *device*. The device to
// change is the one madVR is using right now (shown bold in madVR's settings): the monitor the
// video window is on, matched by its EDID (madVR stores each device's EDID; Windows keeps the
// 128-byte base block, which carries maker, model and serial), falling back to the device name.
// Setting IDs come from madVR's own settings enumeration (IMadVRSettings2) on 0.92.17; madVR
// says the short IDs never change. Left/Right steps through `values` only.
namespace
{
    struct MadVrChoice {
        LPCWSTR value; // madVR's stored text, or a family of them: "NGU*~NGUAntiAliasLow" = all of them, then the one to start with
        LPCWSTR name;  // shown in the panel
        LPCWSTR help = nullptr; // help line while this value is set (instead of the setting's)
        LPCWSTR group = nullptr; // a heading above it in the list of values
    };
    // Choice: text value; List: int value with names; Int: number; Bool: on/off; Heading: section title
    enum class MvKind { Choice, List, Int, Bool, Heading, Key, Folder }; // Key: a keyboard shortcut, Folder: a folder's path (both text in madVR)
    // madVR submenus (MadVrSettingDef::sub)
    enum MvSub { MvRoot = 0, MvHdr, MvCalibration, MvProperties, MvSmoothMotion, MvUpRefine, MvModes, MvTradeQuality, MvEnhance, MvZoom, MvScreen,
                 MvDeint, MvArtifacts, MvChroma, MvLumaUp, MvLumaDown, MvDither, MvColorGamma,
                 MvGeneral, MvWindowed, MvExclusive, MvStereo, MvScreenshots, MvFiles, MvKeys, MvSubCount };
    struct MadVrSettingDef {
        MvKind kind = MvKind::Heading;
        int sub = MvRoot;
        bool device = true;               // path below the display's device folder, else a full path
        LPCWSTR id = L"";
        LPCWSTR label = L"";
        std::vector<MadVrChoice> values;  // Choice: Left/Right switch between these
        std::vector<MadVrChoice> others;  // Choice: other valid values, only shown, never set from here
        std::vector<int> listValues;      // List: stored values ...
        std::vector<CStringW> listNames;  // ... and their names
        int minV = 0, maxV = 0;           // Int: range
        int step = 1, bigFrom = INT_MAX, bigStep = 1; // Int: step (bigStep from bigFrom up)
        bool wide = false;                // Int: madVR allows far more than what is normally used (see Wide)
        int div = 1, decimals = 0;        // Int: shown as value / div with this many decimals
        bool whole = false;               // ... a whole number without them ("16", "16.25")
        LPCWSTR unit = L"";
        LPCWSTR zeroText = nullptr;       // Int: shown instead of 0 (e.g. "auto")
        bool invert = false;              // Bool: the checkbox means the stored value is false
        LPCWSTR showIfId = nullptr;       // shown only when that setting (same submenu, itself shown) ...
        LPCWSTR showIfValue = nullptr;    // ... has this raw value ("true", "toneMapMath", "5") ...
        bool showIfNot = false;           // ... or, with this, anything else
        MadVrSettingDef If(LPCWSTR id_, LPCWSTR value, bool notEqual = false) const
        {
            MadVrSettingDef d = *this;
            d.showIfId = id_;
            d.showIfValue = value;
            d.showIfNot = notEqual;
            return d;
        }
        bool hideOff = false;             // hidden, not faded, while the on / off it depends on is off
        MadVrSettingDef Hide() const
        {
            MadVrSettingDef d = *this;
            d.hideOff = true;
            return d;
        }
        bool fade = false;                // faded, not hidden, while the choice it depends on doesn't use it (greyed in madVR's window)
        LPCWSTR fadeFor = nullptr;        // ... only with these values of that choice; hidden with others
        MadVrSettingDef Fade(LPCWSTR only = nullptr) const
        {
            MadVrSettingDef d = *this;
            d.fade = true;
            d.fadeFor = only;
            return d;
        }
        int col = 0;                      // two-column submenus: 0 left, 1 right
        bool paired = false;              // shown inside the on/off row just above it (OK on/off,
                                          // Left / Right change this value while it's on)
        LPCWSTR help = nullptr;           // one short line under the list while it's focused
        bool slider = false;              // List: an ordered list (numbers): a slider while its value is picked
        bool zeroOff = false;             // madVR has no on / off of its own: the number 0 is "off". The Bool reads
                                          // value != 0; off writes 0, on writes the last value back (MadVrLastOn)
        bool boolList = false;            // List: madVR stores a bool; shown as its two names (values 1 and 0)
        LPCWSTR normal = nullptr;         // Key, Folder: madVR's own default
        LPCWSTR excludes = nullptr;       // Bool: madVR's window offers one or the other: on switches that one off (full path)
        // Steps of 100 from 1000 up, and most of the slider for the small values
        MadVrSettingDef Wide() const
        {
            MadVrSettingDef d = *this;
            d.wide = true;
            d.bigFrom = 1000;
            d.bigStep = 100;
            return d;
        }
        MadVrSettingDef Whole() const
        {
            MadVrSettingDef d = *this;
            d.whole = true;
            return d;
        }
        MadVrSettingDef Col(int c) const
        {
            MadVrSettingDef d = *this;
            d.col = c;
            return d;
        }
        MadVrSettingDef Paired() const
        {
            MadVrSettingDef d = *this;
            d.paired = true;
            return d;
        }
        MadVrSettingDef Help(LPCWSTR text) const
        {
            MadVrSettingDef d = *this;
            d.help = text;
            return d;
        }
        MadVrSettingDef Slider() const
        {
            MadVrSettingDef d = *this;
            d.slider = true;
            return d;
        }
        MadVrSettingDef ZeroOff() const
        {
            MadVrSettingDef d = *this;
            d.zeroOff = true;
            return d;
        }
        MadVrSettingDef BoolList() const
        {
            MadVrSettingDef d = *this;
            d.boolList = true;
            return d;
        }
        MadVrSettingDef Excludes(LPCWSTR id_) const
        {
            MadVrSettingDef d = *this;
            d.excludes = id_;
            return d;
        }
    };
    // Does madVR's stored text match? `pattern`: a text, "Lanczos*" (starts with), or several joined with '|'
    bool MvMatches(const CStringW& raw, const CStringW& pattern)
    {
        int pos = 0;
        for (CStringW p = pattern.Tokenize(L"|", pos); pos >= 0; p = pattern.Tokenize(L"|", pos)) {
            const int star = p.GetLength() - 1;
            if (p[star] == L'*' ? raw.Left(star).CompareNoCase(p.Left(star)) == 0 : raw.CompareNoCase(p) == 0) {
                return true;
            }
        }
        return false;
    }
    bool MvIsValue(const CStringW& raw, LPCWSTR value)
    {
        const LPCWSTR family = wcschr(value, L'~');
        return family ? MvMatches(raw, CStringW(value, static_cast<int>(family - value))) : raw.CompareNoCase(value) == 0;
    }
    MadVrSettingDef MvHead(int sub, LPCWSTR label)
    {
        MadVrSettingDef d;
        d.sub = sub;
        d.label = label;
        return d;
    }
    MadVrSettingDef MvChoice(int sub, LPCWSTR id, LPCWSTR label, std::vector<MadVrChoice> values,
                             std::vector<MadVrChoice> others = {}, bool device = true)
    {
        MadVrSettingDef d;
        d.kind = MvKind::Choice;
        d.sub = sub;
        d.device = device;
        d.id = id;
        d.label = label;
        d.values = std::move(values);
        d.others = std::move(others);
        return d;
    }
    MadVrSettingDef MvList(int sub, LPCWSTR id, LPCWSTR label, std::vector<int> values, std::vector<CStringW> names, bool device = true)
    {
        MadVrSettingDef d;
        d.kind = MvKind::List;
        d.sub = sub;
        d.device = device;
        d.id = id;
        d.label = label;
        d.listValues = std::move(values);
        d.listNames = std::move(names);
        return d;
    }
    // List with values 0..n-1 named by `names`
    MadVrSettingDef MvIndex(int sub, LPCWSTR id, LPCWSTR label, std::vector<CStringW> names, bool device = true)
    {
        std::vector<int> v;
        for (int i = 0; i < static_cast<int>(names.size()); i++) {
            v.push_back(i);
        }
        return MvList(sub, id, label, std::move(v), std::move(names), device);
    }
    MadVrSettingDef MvInt(int sub, LPCWSTR id, LPCWSTR label, int minV, int maxV, int step, LPCWSTR unit = L"", bool device = true)
    {
        MadVrSettingDef d;
        d.kind = MvKind::Int;
        d.sub = sub;
        d.device = device;
        d.id = id;
        d.label = label;
        d.minV = minV;
        d.maxV = maxV;
        d.step = step;
        d.unit = unit;
        return d;
    }
    // Int shown as value / div (e.g. madVR's 10 shown as "1.0")
    MadVrSettingDef MvDec(int sub, LPCWSTR id, LPCWSTR label, int minV, int maxV, int step, int div, int decimals, bool device = true)
    {
        MadVrSettingDef d = MvInt(sub, id, label, minV, maxV, step, L"", device);
        d.div = div;
        d.decimals = decimals;
        return d;
    }
    MadVrSettingDef MvBool(int sub, LPCWSTR id, LPCWSTR label, bool device = true, bool invert = false)
    {
        MadVrSettingDef d;
        d.kind = MvKind::Bool;
        d.sub = sub;
        d.device = device;
        d.id = id;
        d.label = label;
        d.invert = invert;
        return d;
    }
    MadVrSettingDef MvText(MvKind kind, int sub, LPCWSTR id, LPCWSTR label, LPCWSTR normal)
    {
        MadVrSettingDef d;
        d.kind = kind;
        d.sub = sub;
        d.device = false;
        d.id = id;
        d.label = label;
        d.normal = normal;
        return d;
    }
    // the gamma values madVR's window offers (up to 2.80 is accepted, and shown when set)
    std::vector<MadVrChoice> MvGammaValues()
    {
        std::vector<MadVrChoice> v;
        for (LPCWSTR g : { L"1.80", L"1.85", L"1.90", L"1.95", L"2.00", L"2.05", L"2.10", L"2.15", L"2.20", L"2.25", L"2.30", L"2.35",
                           L"2.40", L"2.45", L"2.50", L"2.55", L"2.60" }) {
            v.push_back({ g, g });
        }
        return v;
    }
    std::vector<CStringW> Names(std::initializer_list<LPCWSTR> list)
    {
        std::vector<CStringW> v;
        for (LPCWSTR s : list) {
            v.push_back(s);
        }
        return v;
    }

    // The madVR panel, in madVR's own page order (see docs/madvr-settings-map.md for every ID).
    const std::vector<MadVrSettingDef>& MadVrDefs()
    {
        static std::vector<MadVrSettingDef> defs;
        if (!defs.empty()) {
            return defs;
        }
        auto add = [&](MadVrSettingDef d) { defs.push_back(std::move(d)); };
        const wchar_t* tm = L"passthrough"; // tone mapping rows: shown unless HDR is passthrough
        auto pct = [](int from, int to, int step, LPCWSTR suffix0) {
            std::vector<CStringW> v;
            for (int i = from; i <= to; i += step) {
                CStringW s;
                s.Format(L"%d%%", i);
                if (i == 50 && suffix0) {
                    s += suffix0;
                }
                v.push_back(s);
            }
            return v;
        };

        // --- display modes, above the list of modes; what only matters while switching is on is greyed, as in madVR
        const LPCWSTR switching = L"displayModes\\enableDisplayModeChanger";
        add(MvBool(MvModes, switching, L"Switch to matching display mode")
                .Help(L"Frame matching: the display's refresh rate follows the film"));
        add(MvList(MvModes, L"displayModes\\changeDisplayModeOnPlay", L"Switch to matching display mode", { 1, 0 },
                   Names({ L"when playback starts", L"when media player goes fullscreen" }))
                .Paired().BoolList());
        add(MvBool(MvModes, L"displayModes\\restoreDisplayMode", L"Restore original display mode").If(switching, L"true").Help(L"Goes back to the mode from before playback"));
        add(MvList(MvModes, L"displayModes\\restoreDisplayModeOnClose", L"Restore original display mode", { 1, 0 },
                   Names({ L"when media player is closed", L"when media player leaves fullscreen" }))
                .Paired().BoolList());
        add(MvBool(MvModes, L"displayModes\\slowdown", L"Treat 25p movies as 24p").If(switching, L"true").Help(L"Requires Reclock or VideoClock"));
        add(MvBool(MvModes, L"displayModes\\hackD3d", L"Hack Direct3D to make 24.000Hz and 60.000Hz work")
                .Help(L"Direct3D can't tell them from 23.976Hz and 59.94Hz on its own"));

        // --- HDR, grouped like madVR's own "hdr" page: left column = mode, tone mapping, recovery, clipping and
        // output, scene detection; right column = curve, brightness adjustment speed, dynamic, sky, HSTM. 3DLUT tone
        // mapping is left out. An on/off with a number is one row (the number is Paired()). Help: one
        // short line each, shown under the list (from madshi's notes on these options and madVR's own layout).
        const auto tmOn = [&](MadVrSettingDef d) { return d.If(L"hdr\\hdrMode", tm, true); };
        add(MvChoice(MvHdr, L"hdr\\hdrMode", L"HDR",
                     { { L"auto", L"let madVR decide" }, { L"passthrough", L"passthrough HDR to display" },
                       { L"toneMapMath", L"tone map HDR using pixel shaders" } },
                     { { L"toneMap3dlut", L"tone map HDR using external 3DLUT" } })
                .Help(L"Tone map HDR for this display, or pass it to the display untouched"));
        add(MvBool(MvHdr, L"hdr\\sendHdrMetadata", L"Send HDR metadata to the display").If(L"hdr\\hdrMode", tm)
                .Help(L"Passthrough: also send the film's HDR metadata to the display"));
        add(tmOn(MvHead(MvHdr, L"Tone mapping")));
        {
            MadVrSettingDef d = MvInt(MvHdr, L"hdr\\hdrNits", L"Display peak luminance", 20, 10000, 5, L" nits");
            d.bigFrom = 1000;
            d.bigStep = 100;
            add(tmOn(d).Help(L"Your display's real peak brightness: the main tone mapping setting"));
        }
        // the 0.92.17 release's own tone mapping options (its test builds replaced them; each page shows only
        // what the installed madVR reports, so these show with the release and the newer ones with test builds)
        // (item lists from the release's own settings dialog, madHcCtrl.exe)
        add(tmOn(MvIndex(MvHdr, L"hdr\\hdrToneMapCurve", L"Tone mapping curve", Names({ L"clipping", L"BT.2390", L"Arve custom curve" })))
                .Help(L"How highlights above the display's peak are compressed"));
        add(MvInt(MvHdr, L"hdr\\hdrToneMapCustomCurveNits", L"Custom curve peak nits", 1, 10000, 10, L" nits").If(L"hdr\\hdrToneMapCurve", L"2")
                .Help(L"The peak brightness the custom curve is made for"));
        add(MvInt(MvHdr, L"hdr\\hdrToneMapCustomCurveDiffuseWhite", L"Custom curve diffuse white", 1, 10000, 10, L" nits")
                .If(L"hdr\\hdrToneMapCurve", L"2").Help(L"Brightness of diffuse white for the custom curve"));
        add(tmOn(MvBool(MvHdr, L"hdr\\hdrMeasureFrameNits", L"Measure each frame's peak luminance"))
                .Help(L"Measures each frame's brightness, so tone mapping follows the picture"));
        {
            std::vector<CStringW> desat = { L"0%" };
            for (LPCWSTR scale : { L"10,000 nits", L"static metadata", L"measured peak" }) {
                for (int p = 10; p <= 100; p += 10) {
                    CStringW s;
                    s.Format(L"%d%% scaled to %s%s", p, scale, (p == 100 && wcscmp(scale, L"10,000 nits") == 0) ? L" (v0.92.16)" : L"");
                    desat.push_back(s);
                }
            }
            add(tmOn(MvIndex(MvHdr, L"hdr\\hdrDesatControl", L"Desaturation", std::move(desat)))
                    .Help(L"How much very bright colors lose saturation to keep their brightness"));
        }
        add(tmOn(MvIndex(MvHdr, L"hdr\\bakedInDesat", L"Global desaturation", pct(0, 200, 10, L" (recommended)"))).Slider()
                .Help(L"How much the whole picture is desaturated in tone mapping; madVR recommends 50 %"));
        add(tmOn(MvIndex(MvHdr, L"hdr\\highlightSat", L"Highlight saturation",
                         Names({ L"-4", L"-3", L"-2", L"-1", L"balanced", L"+1", L"+2", L"+3", L"+4", L"+5" }))).Slider()
                .Help(L"Color in bright highlights: higher keeps more; +5 turns the gamut roll-off off"));
        add(tmOn(MvIndex(MvHdr, L"hdr\\hdrHueShift", L"Color tweaks for fire & explosions",
                         Names({ L"high strength", L"balanced", L"disabled" })))
                .Help(L"Shifts bright red / orange toward yellow, so fire and explosions don't turn too red"));
        add(tmOn(MvHead(MvHdr, L"Gamut")));
        add(tmOn(MvBool(MvHdr, L"hdr\\hdrLimitGamutBool", L"Limit gamut")).Help(L"Keeps colors inside what the display can show"));
        add(tmOn(MvBool(MvHdr, L"hdr\\customGamut", L"Custom gamut")).Help(L"Tone maps for this gamut: the display's own primaries"));
        {
            const std::pair<LPCWSTR, LPCWSTR> primaries[] = {
                { L"hdr\\customGamutRx", L"Red x" }, { L"hdr\\customGamutRy", L"Red y" }, { L"hdr\\customGamutGx", L"Green x" },
                { L"hdr\\customGamutGy", L"Green y" }, { L"hdr\\customGamutBx", L"Blue x" }, { L"hdr\\customGamutBy", L"Blue y" },
            };
            for (const auto& p : primaries) {
                add(MvDec(MvHdr, p.first, p.second, 0, 1000000, 1000, 1000000, 4).If(L"hdr\\customGamut", L"true").Hide()
                        .Help(L"CIE 1931 x / y of this color, as measured on the display"));
            }
        }
        add(tmOn(MvHead(MvHdr, L"Recovery")));
        // the release calls it "highlight recovery strength" (none ... are you nuts!?), test build 210 "highlight
        // recovery filter"; the same six levels in both
        add(tmOn(MvIndex(MvHdr, L"hdr\\hdrHighlightRecovery", L"Highlight recovery",
                         Names({ L"disabled", L"low", L"medium", L"high", L"very high", L"are you nuts!?" })))
                .Help(L"Brings back fine detail in bright areas that tone mapping flattens"));
        add(tmOn(MvInt(MvHdr, L"hdr\\hdrHighlightRecoveryStrength", L"Highlight recovery strength", 0, 99999, 5).Wide())
                .Help(L"How much of that detail comes back; lower it if it looks artificial"));
        add(tmOn(MvIndex(MvHdr, L"hdr\\hdrContrastRecovery", L"Contrast recovery",
                         Names({ L"disabled", L"Manni's L80", L"Soulnight's Mirror", L"Neo-XP's Equalizer", L"Fer15's old Medium",
                                 L"Neo-XP's 1.0 High", L"Log Very Low", L"Log Very Low - Low", L"Log Low", L"Log Low - Medium",
                                 L"Log Medium", L"Log Medium - High", L"Log High", L"Log High - Very High", L"Log Very High",
                                 L"Log Very Very Low", L"Log Very Very Very Low" })))
                .Help(L"HSTM: restores local contrast and shadow detail lost to tone mapping (presets)"));
        add(tmOn(MvIndex(MvHdr, L"hdr\\hdrShadowRecovery", L"Shadow recovery",
                         Names({ L"disabled", L"low", L"medium", L"high", L"very high", L"extreme", L"insane" })))
                .Help(L"Lifts shadow detail that dynamic tone mapping darkens"));
        add(tmOn(MvBool(MvHdr, L"hdr\\dynShadowBoost", L"Do shadow recovery only if at least"))
                .Help(L"Full shadow recovery only when at least this share of the pixels is darker than below"));
        add(MvInt(MvHdr, L"hdr\\dynShadowBoostPercent", L"percent", 0, 10000, 1, L" %").Wide().Paired());
        add(MvInt(MvHdr, L"hdr\\dynShadowBoostNits", L"... of the pixels are below", 0, 10000, 1, L" nits").Wide().If(L"hdr\\dynShadowBoost", L"true")
                .Help(L"How dark those pixels must be"));
        add(tmOn(MvHead(MvHdr, L"Clipping and output")));
        add(tmOn(MvBool(MvHdr, L"hdr\\applyDynamicClipping", L"Dynamic clipping"))
                .Help(L"Clips a tiny share of a scene's brightest pixels, so less has to be compressed; the value is its strength"));
        add(MvInt(MvHdr, L"hdr\\dynamicRangeRecoveryStrength", L"Dynamic clipping value", 0, 100, 5).Paired());
        add(tmOn(MvBool(MvHdr, L"hdr\\clip4000", L"Clip at 4000 nits"))
                .Help(L"Clips everything above 4000 nits (or above the mastering display's peak if that is higher)"));
        add(tmOn(MvBool(MvHdr, L"hdr\\useStim", L"Use \"Stim\" lum method"))
                .Help(L"Another way to judge each pixel's brightness: saturated colors are compressed less"));
        add(tmOn(MvBool(MvHdr, L"hdr\\hdrOutputHdr", L"Output video in HDR format"))
                .Help(L"Sends the tone mapped picture as HDR instead of SDR, for HDR displays"));
        add(tmOn(MvHead(MvHdr, L"Scene detection")));
        add(tmOn(MvBool(MvHdr, L"hdr\\noSceneChange", L"No scene change if APL is within"))
                .Help(L"Not a new scene when the average brightness stays this close (percent or nits)"));
        add(MvInt(MvHdr, L"hdr\\nscPercent", L"percent", 0, 99999, 1, L" %").Wide().Paired());
        add(MvInt(MvHdr, L"hdr\\nscNits", L"... or nits", 0, 99999, 1, L" nits").Wide().If(L"hdr\\noSceneChange", L"true")
                .Help(L"The same as a brightness difference in nits"));
        add(tmOn(MvInt(MvHdr, L"hdr\\M2Low2New", L"No scene cut if M2 <", 0, 99999, 1).Wide())
                .Help(L"Below this, never a scene cut (scene change measure 2)"));
        add(tmOn(MvInt(MvHdr, L"hdr\\M1High", L"Definite cut if M1 >", 0, 99999, 5).Wide())
                .Help(L"Above this, always a scene cut (scene change measure 1)"));
        add(tmOn(MvInt(MvHdr, L"hdr\\M1Thresh2New", L"M1 threshold", 0, 99999, 1).Wide())
                .Help(L"In between, measure 1 is weighed against this (x10: 32 means 3.2)"));
        add(tmOn(MvInt(MvHdr, L"hdr\\M2Thresh2New", L"M2 threshold", 0, 99999, 1).Wide())
                .Help(L"In between, measure 2 is weighed against this (x10: 32 means 3.2)"));
        add(tmOn(MvBool(MvHdr, L"hdr\\adjSceneCutApl", L"Adjust scene cut detection for APL differences"))
                .Help(L"Lets differences in average brightness count when finding scene cuts"));
        // right column
        add(tmOn(MvHead(MvHdr, L"Curve")).Col(1));
        add(tmOn(MvIndex(MvHdr, L"hdr\\tmCurve", L"TM Curve",
                         Names({ L"pluto", L"mars", L"saturn", L"mercury", L"phoebe", L"ganymede", L"luna" }))).Col(1)
                .Help(L"Shape of the tone mapping curve: each one compresses highlights differently"));
        {
            std::vector<CStringW> punch;
            for (int i = 1; i <= 20; i++) {
                CStringW s;
                s.Format(L"%d", i);
                punch.push_back(s);
            }
            add(tmOn(MvIndex(MvHdr, L"hdr\\tmCurvePunch", L"Punch", punch)).Slider().Col(1)
                    .Help(L"Steepness of the curve: higher = punchier, with more contrast"));
        }
        add(tmOn(MvBool(MvHdr, L"hdr\\useCustomTmCurves", L"Use custom TM curves")).Col(1)
                .Help(L"Uses the curves made in madVR's custom curve editor instead"));
        add(tmOn(MvHead(MvHdr, L"Brightness adjustment speed")).Col(1));
        const LPCWSTR speedIds[] = { L"hdr\\dif0speed2", L"hdr\\dif20speed2", L"hdr\\dif50speed2", L"hdr\\dif100speed2",
                                     L"hdr\\dif200speed2", L"hdr\\dif400speed2", L"hdr\\dif800speed2" };
        const LPCWSTR speedNames[] = { L"No difference", L"20% difference", L"50% difference", L"100% difference",
                                       L"200% difference", L"400% difference", L"800% difference" };
        for (int i = 0; i < 7; i++) {
            add(tmOn(MvInt(MvHdr, speedIds[i], speedNames[i], 0, 10000, 5).Wide()).Col(1)
                    .Help(i == 0 ? L"Adaptation speed when the target nits barely change"
                                 : L"Adaptation speed when the target nits change by about this much"));
        }
        add(tmOn(MvInt(MvHdr, L"hdr\\flickerRiskMul", L"Flicker risk multiplier", 1, 10000, 1).Wide()).Col(1)
                .Help(L"How visible madVR rates a quick brightness change: higher = calmer, slower changes"));
        add(tmOn(MvHead(MvHdr, L"Dynamic")).Col(1));
        add(tmOn(MvBool(MvHdr, L"hdr\\applyTargetNitsSelection", L"Dynamic target nits")).Col(1)
                .Help(L"Picks the target nits per scene; higher = more highlight contrast but a darker picture, lower = brighter"));
        add(MvInt(MvHdr, L"hdr\\dynamicTuning", L"Dynamic target nits value", 0, 500, 5).Paired().Col(1));
        add(tmOn(MvBool(MvHdr, L"hdr\\dontAddPeakNits", L"Don't add peak nits")).Col(1)
                .Help(L"Leaves the scene's peak out of the dynamic target (a little brighter)"));
        add(tmOn(MvBool(MvHdr, L"hdr\\disableAvgH", L"avgHighlights ceiling", true, true)).Col(1)
                .Help(L"Limits the dynamic target; starting point: display peak luminance / dynamic target nits (120 / 40 = 3.00x)"));
        {
            std::vector<int> v;
            std::vector<CStringW> n;
            for (int i = 150; i <= 400; i += 25) {
                v.push_back(i);
                CStringW s;
                s.Format(L"%d.%02dx", i / 100, i % 100);
                n.push_back(s);
            }
            add(MvList(MvHdr, L"hdr\\avgHFactor", L"avgHighlights ceiling value", v, n).Paired().Slider().Col(1));
        }
        add(tmOn(MvInt(MvHdr, L"hdr\\noComprLimit", L"No compression limit", 0, 10000, 5).Wide()).Col(1)
                .Help(L"Brightness below this is never compressed"));
        {
            // madVR stores each as one number, 0 = off: a switch (ours) and the value (1 = 90 % ... 10 = 0 %; 1 ... 20)
            std::vector<int> fallV;
            std::vector<CStringW> fallN;
            for (int i = 1; i <= 10; i++) {
                CStringW s;
                s.Format(L"%d%%", 100 - i * 10);
                fallV.push_back(i);
                fallN.push_back(s);
            }
            add(tmOn(MvBool(MvHdr, L"hdr\\fallHighlight", L"FALL highlight mod")).ZeroOff().Col(1)
                    .Help(L"Brighter, steadier scenes with bright skies (experimental)"));
            add(MvList(MvHdr, L"hdr\\fallHighlight", L"FALL highlight mod value", fallV, fallN).Paired().ZeroOff().Slider().Col(1));
            std::vector<int> detailV;
            std::vector<CStringW> detailN;
            for (int i = 1; i <= 20; i++) {
                CStringW s;
                s.Format(L"%d", i);
                detailV.push_back(i);
                detailN.push_back(s);
            }
            add(tmOn(MvBool(MvHdr, L"hdr\\fallDetail", L"Detail threshold")).ZeroOff().Col(1)
                    .Help(L"Counts detailed pixels more than flat ones such as skies (experimental)"));
            add(MvList(MvHdr, L"hdr\\fallDetail", L"Detail threshold value", detailV, detailN).Paired().ZeroOff().Slider().Col(1));
        }
        add(tmOn(MvHead(MvHdr, L"Sky")).Col(1));
        add(tmOn(MvInt(MvHdr, L"hdr\\skyStrength", L"Sky strength", 0, 10000, 1).Wide()).Col(1)
                .Help(L"Sky detection: big bright skies darken the scene less; 0 = off"));
        add(tmOn(MvInt(MvHdr, L"hdr\\maxSkyWidth", L"Sky max width", 0, 10000, 1).Wide()).Col(1)
                .Help(L"How wide a bright area can be to count as sky (higher = stronger)"));
        add(tmOn(MvInt(MvHdr, L"hdr\\minSky", L"Sky hill height min", 0, 10000, 1).Wide()).Col(1)
                .Help(L"Brightness hills lower than this aren't touched (15 = 1.5x)"));
        add(tmOn(MvInt(MvHdr, L"hdr\\maxSky", L"Sky hill height max", 0, 10000, 1).Wide()).Col(1)
                .Help(L"Hills between min and max are partly removed (30 = 3.0x)"));
        add(tmOn(MvHead(MvHdr, L"HSTM")).Col(1));
        add(tmOn(MvBool(MvHdr, L"hdr\\limitContrastRecovery", L"Limit HSTM (min)")).Col(1)
                .Help(L"Keeps contrast recovery (HSTM) within a range"));
        add(MvInt(MvHdr, L"hdr\\limitContrastRecoveryMin", L"Limit HSTM min", 0, 10000, 5).Wide().Paired().Col(1));
        add(MvInt(MvHdr, L"hdr\\limitContrastRecoveryMax", L"Limit HSTM max", 0, 10000, 5).Wide().If(L"hdr\\limitContrastRecovery", L"true").Col(1)
                .Help(L"The top of that range"));
        add(tmOn(MvBool(MvHdr, L"hdr\\hstmNoBrighten", L"No brightening")).Col(1)
                .Help(L"Undoes overall brightening by HSTM (can cost shadow detail)"));
        add(tmOn(MvBool(MvHdr, L"hdr\\hstmNoDarken", L"No darkening")).Col(1)
                .Help(L"Undoes overall darkening by HSTM"));
        add(tmOn(MvBool(MvHdr, L"hdr\\flickerProtect", L"Flicker protection")).Col(1)
                .Help(L"Smooths contrast recovery (HSTM) over this time, against flicker"));
        add(MvInt(MvHdr, L"hdr\\flickerProtectMs", L"Flicker protection time", 20, 10000, 50, L" ms").Wide().Paired().Col(1));
        // --- Calibration
        add(MvChoice(MvCalibration, L"calibration\\calibrate", L"Calibration",
                     { { L"disable calibration controls for this display", L"disable calibration controls for this display" },
                       { L"this display is already calibrated", L"this display is already calibrated" } },
                     { { L"calibrate this display by using yCMS", L"calibrate this display by using yCMS" },
                       { L"calibrate this display by using an external 3dlut file", L"calibrate this display by using external 3DLUT files" } })
                .Help(L"Tells madVR what the display is set to, so the colors come out right"));
        add(MvBool(MvCalibration, L"calibration\\disableGpuGammaRamps", L"Disable GPU gamma ramps").Help(L"Ignores calibration curves loaded into the graphics card, e.g. by Windows"));
        add(MvChoice(MvCalibration, L"calibration\\displayPrimaries", L"Primaries / gamut",
                     { { L"BT.709 (HD)", L"BT.709" }, { L"BT.601 (SD)", L"SMPTE C" }, { L"PAL", L"EBU/PAL" }, { L"BT.2020 (UHD)", L"BT.2020" }, { L"DCI-P3", L"DCI-P3" } },
                     { { L"something else", L"something else" }, { L"Auto", L"Auto" } }).If(L"calibration\\calibrate", L"this display is already calibrated")
                .Help(L"The primaries / gamut the display is calibrated to; madVR converts the video to it"));
        add(MvChoice(MvCalibration, L"calibration\\displayGammaCurve", L"Transfer function / gamma",
                     { { L"pure power curve", L"pure power curve" }, { L"BT.709/601 curve", L"BT.709/601 curve" } },
                     { { L"something else", L"something else" } }).If(L"calibration\\calibrate", L"this display is already calibrated")
                .Help(L"The transfer function / gamma the display is calibrated to"));
        add(MvChoice(MvCalibration, L"calibration\\displayGammaValue", L"Gamma value", MvGammaValues())
                .If(L"calibration\\calibrate", L"this display is already calibrated").Help(L"The gamma the display is calibrated to"));
        add(MvBool(MvCalibration, L"calibration\\report2020", L"Report BT.2020 to display (Nvidia only)")
                .If(L"calibration\\calibrate", L"this display is already calibrated|calibrate this display by using an external 3dlut file")
                .Help(L"The display then switches to BT.2020 by itself, if it can"));
        // --- Properties
        add(MvChoice(MvProperties, L"properties\\levels", L"RGB output levels",
                     { { L"TV Levels", L"TV levels (16-235)" }, { L"PC Levels", L"PC levels (0-255)" }, { L"Custom", L"custom levels" } },
                     { { L"Auto", L"Auto" } })
                .Help(L"What the display expects. Wrong: black looks gray, or dark detail disappears"));
        // quarters of a level (10 bit); madVR's window keeps the older "black" and "white" in step (MvKeepOldLevel)
        add(MvDec(MvProperties, L"properties\\black10", L"Black", 0, 192, 4, 4, 2).Whole().If(L"properties\\levels", L"Custom").Help(L"The level the display shows as black: 0 for PC levels, 16 for TV levels"));
        add(MvDec(MvProperties, L"properties\\white10", L"White", 200, 1020, 4, 4, 2).Whole().If(L"properties\\levels", L"Custom").Help(L"The level the display shows as white: 255 for PC levels, 235 for TV levels"));
        add(MvList(MvProperties, L"properties\\displayBitdepth", L"Native display bitdepth", { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0 },
                   Names({ L"1 bit", L"2 bit", L"3 bit", L"4 bit", L"5 bit", L"6 bit", L"7 bit", L"8 bit", L"9 bit", L"10 bit (or higher)", L"auto" }))
                .Help(L"The bits per color the display's panel really has; auto is right for most"));
        add(MvChoice(MvProperties, L"properties\\3dFormat", L"3D format",
                     { { L"none", L"none" }, { L"auto", L"auto" }, { L"side-by-side", L"side-by-side" },
                       { L"top-and-bottom", L"top-and-bottom" }, { L"line alternative", L"line alternative" },
                       { L"column alternative", L"column alternative" } }).Help(L"How 3D video is sent to this display"));
        add(MvBool(MvProperties, L"properties\\swapEyes", L"Swap left / right eye").Help(L"If the depth of 3D video looks inside out"));
        add(MvHead(MvProperties, L"IP control"));
        add(MvBool(MvProperties, L"properties\\pauseLensMem", L"Pause playback when activating a lens memory").Help(L"So nothing is missed while the lens moves"));
        add(MvBool(MvProperties, L"properties\\resumeLensMem", L"Resume playback when lens memory activation is complete")
                .If(L"properties\\pauseLensMem", L"true").Help(L"Off: playback stays paused until you press play"));
        // --- Smooth motion (global)
        add(MvBool(MvSmoothMotion, L"rendering\\smoothMotion\\smoothMotionEnabled", L"Smooth motion", false)
                .Help(L"Smooth motion frame rate conversion: blends frames when the refresh rate doesn't fit the film"));
        add(MvChoice(MvSmoothMotion, L"rendering\\smoothMotion\\smoothMotionMode", L"Use it",
                     { { L"avoidJudder", L"only if there would be motion judder without it" },
                       { L"almostAlways", L"... or if the display refresh rate is an exact multiple of the movie frame rate" },
                       { L"always", L"always" } }, {}, false)
                .Paired());

        // --- Upscaling refinement (global, active profile)
        const LPCWSTR up = L"scalingParent\\upRefine\\";
        auto U = [&](LPCWSTR leaf) {
            static std::vector<CStringW> keep; // stable storage for the joined paths (never reallocates)
            if (keep.capacity() < 64) {
                keep.reserve(64);
            }
            keep.push_back(CStringW(up) + leaf);
            return keep.back().GetString();
        };
        add(MvBool(MvUpRefine, U(L"upRefSharpenEdges"), L"Sharpen edges", false).Help(L"Makes edges sharper"));
        add(MvDec(MvUpRefine, U(L"upRefSharpenEdgesStrength"), L"Sharpen edges strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefCrispenEdges"), L"Crispen edges", false).Help(L"Makes edges crisper; also brings out film grain"));
        add(MvDec(MvUpRefine, U(L"upRefCrispenEdgesStrength"), L"Crispen edges strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefCrispenEdgesLL"), L"Crispen edges in linear light", false).If(U(L"upRefCrispenEdges"), L"true").Help(L"Evens out how strongly bright and dark edges are sharpened"));
        add(MvBool(MvUpRefine, U(L"upRefThinEdges"), L"Thin edges", false).Help(L"Makes lines thinner, e.g. for Anime or enlarged video"));
        add(MvDec(MvUpRefine, U(L"upRefThinEdgesStrength"), L"Thin edges strength", 1, 80, 1, 10, 1, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefEnhanceDetail"), L"Enhance detail", false).Help(L"Brings out fine texture"));
        add(MvDec(MvUpRefine, U(L"upRefEnhanceDetailStrength"), L"Enhance detail strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefSoftenEdges"), L"Soften edges", false).Help(L"Softens edges that look too hard after upscaling"));
        add(MvInt(MvUpRefine, U(L"upRefSoftenEdgesStrength"), L"Soften edges strength", 1, 3, 1, L"", false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefAddGrain"), L"Add grain", false).Help(L"Adds fine film grain, so upscaled video looks less smooth"));
        add(MvInt(MvUpRefine, U(L"upRefAddGrainStrength"), L"Add grain strength", 1, 4, 1, L"", false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefLumaSharpen"), L"LumaSharpen", false).Help(L"A simple, fast sharpening filter"));
        add(MvDec(MvUpRefine, U(L"upRefLumaSharpenStrength"), L"LumaSharpen strength", 10, 1000, 5, 100, 2, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefAdaptiveSharpen"), L"AdaptiveSharpen", false).Help(L"Sharpens soft parts more than parts that are already sharp"));
        add(MvDec(MvUpRefine, U(L"upRefAdaptiveSharpenStrength"), L"AdaptiveSharpen strength", 1, 100, 1, 10, 1, false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefAdaptiveSharpenLinear"), L"AdaptiveSharpen in linear light", false).If(U(L"upRefAdaptiveSharpen"), L"true").Help(L"Evens out how strongly bright and dark edges are sharpened"));
        add(MvBool(MvUpRefine, U(L"upRefSharpenAB"), L"Activate anti-bloating filter", false).Help(L"Keeps sharpened lines and edges from getting thicker"));
        add(MvInt(MvUpRefine, U(L"upRefSharpenABStrength"), L"Anti-bloating strength", 25, 150, 25, L" %", false).Paired());
        add(MvBool(MvUpRefine, U(L"upRefSharpenAR"), L"Activate anti-ringing filter", false).Help(L"Removes the halos sharpening leaves around edges"));
        add(MvBool(MvUpRefine, U(L"superRes"), L"SuperRes", false).Help(L"Refines the upscaled picture so it matches the original more closely"));
        add(MvInt(MvUpRefine, U(L"superResStrength"), L"SuperRes strength", 1, 4, 1, L"", false).Paired());
        add(MvBool(MvUpRefine, U(L"superResLinear"), L"SuperRes in linear light", false).If(U(L"superRes"), L"true").Help(L"Evens out how strongly bright and dark edges are sharpened"));
        add(MvBool(MvUpRefine, U(L"superResAB"), L"SuperRes anti-bloating", false).If(U(L"superRes"), L"true").Help(L"Keeps sharpened lines and edges from getting thicker"));
        add(MvInt(MvUpRefine, U(L"superResABStrength"), L"SuperRes anti-bloating strength", 25, 150, 25, L" %", false).Paired());
        add(MvBool(MvUpRefine, U(L"superResAR"), L"SuperRes anti-ringing", false).If(U(L"superRes"), L"true").Help(L"Removes the halos sharpening leaves around edges"));
        add(MvBool(MvUpRefine, U(L"refineOnce"), L"Refine the image only once after upscaling is complete", false).Help(L"Off: refine the image after every ~2x upscaling step (better, but slower)"));

        // --- Image enhancements (global, active profile): the same sharpeners as upscaling refinement,
        // applied to the picture at its own size (before upscaling); madVR's names without "upRef"
        const LPCWSTR en = L"processing\\enhancements\\";
        auto E = [&](LPCWSTR leaf) {
            static std::vector<CStringW> keep; // stable storage for the joined paths (never reallocates)
            if (keep.capacity() < 32) {
                keep.reserve(32);
            }
            keep.push_back(CStringW(en) + leaf);
            return keep.back().GetString();
        };
        add(MvBool(MvEnhance, E(L"sharpenEdges"), L"Sharpen edges", false).Help(L"Makes edges sharper"));
        add(MvDec(MvEnhance, E(L"sharpenEdgesStrength"), L"Sharpen edges strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvEnhance, E(L"crispenEdges"), L"Crispen edges", false).Help(L"Makes edges crisper; also brings out film grain"));
        add(MvDec(MvEnhance, E(L"crispenEdgesStrength"), L"Crispen edges strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvEnhance, E(L"crispenEdgesLL"), L"Crispen edges in linear light", false).If(E(L"crispenEdges"), L"true").Help(L"Evens out how strongly bright and dark edges are sharpened"));
        add(MvBool(MvEnhance, E(L"thinEdges"), L"Thin edges", false).Help(L"Makes lines thinner, e.g. for Anime or enlarged video"));
        add(MvDec(MvEnhance, E(L"thinEdgesStrength"), L"Thin edges strength", 1, 80, 1, 10, 1, false).Paired());
        add(MvBool(MvEnhance, E(L"enhanceDetail"), L"Enhance detail", false).Help(L"Brings out fine texture"));
        add(MvDec(MvEnhance, E(L"enhanceDetailStrength"), L"Enhance detail strength", 1, 40, 1, 10, 1, false).Paired());
        add(MvBool(MvEnhance, E(L"lumaSharpen"), L"LumaSharpen", false).Help(L"A simple, fast sharpening filter"));
        add(MvDec(MvEnhance, E(L"lumaSharpenStrength"), L"LumaSharpen strength", 10, 1000, 5, 100, 2, false).Paired());
        add(MvBool(MvEnhance, E(L"adaptiveSharpen"), L"AdaptiveSharpen", false).Help(L"Sharpens soft parts more than parts that are already sharp"));
        add(MvDec(MvEnhance, E(L"adaptiveSharpenStrength"), L"AdaptiveSharpen strength", 1, 100, 1, 10, 1, false).Paired());
        add(MvBool(MvEnhance, E(L"adaptiveSharpenLinear"), L"AdaptiveSharpen in linear light", false).If(E(L"adaptiveSharpen"), L"true").Help(L"Evens out how strongly bright and dark edges are sharpened"));
        add(MvBool(MvEnhance, E(L"sharpenAB"), L"Activate anti-bloating filter", false).Help(L"Keeps sharpened lines and edges from getting thicker"));
        add(MvInt(MvEnhance, E(L"sharpenABStrength"), L"Anti-bloating strength", 25, 150, 25, L" %", false).Paired());
        add(MvBool(MvEnhance, E(L"sharpenAR"), L"Activate anti-ringing filter", false).Help(L"Removes the halos sharpening leaves around edges"));

        // --- Screen config (per display; madVR's own window shows it for projectors only)
        {
            const LPCWSTR mask = L"screenConfig\\mask";
            add(MvBool(MvScreen, mask, L"Define visible screen area by cropping masked borders")
                    .Help(L"For a screen with masking: the picture stays inside the part that is left open"));
            add(MvInt(MvScreen, L"screenConfig\\maskLeft", L"Left", 0, 8192, 1, L" px").If(mask, L"true").Help(L"How much of the picture the mask covers on this side"));
            add(MvInt(MvScreen, L"screenConfig\\maskTop", L"Top", 0, 8192, 1, L" px").If(mask, L"true").Help(L"How much of the picture the mask covers on this side"));
            add(MvInt(MvScreen, L"screenConfig\\maskRight", L"Right", 0, 8192, 1, L" px").If(mask, L"true").Help(L"How much of the picture the mask covers on this side"));
            add(MvInt(MvScreen, L"screenConfig\\maskBottom", L"Bottom", 0, 8192, 1, L" px").If(mask, L"true").Help(L"How much of the picture the mask covers on this side"));
            add(MvBool(MvScreen, L"screenConfig\\moveOsd", L"Move OSD into active video area").If(mask, L"true").Help(L"madVR's own messages, e.g. its statistics"));
            add(MvHead(MvScreen, L"Lens"));
            add(MvBool(MvScreen, L"screenConfig\\setLensMem", L"Activate lens memory number")
                    .Help(L"Needs a projector madVR can control (madVR's window > properties)"));
            add(MvIndex(MvScreen, L"screenConfig\\lensMemNum", L"Activate lens memory number", Names({ L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8", L"9", L"10" })).Paired());
            add(MvBool(MvScreen, L"screenConfig\\anamorphLens", L"Anamorphic lens")
                    .Help(L"Stretches the film for the lens. The TV menus and subtitles follow it (Video > Menu shape)"));
            static const LPCWSTR factors[] = { L"1.20", L"1.21", L"1.22", L"1.23", L"1.24", L"1.25", L"1.26", L"1.27", L"1.28", L"1.29", L"1.30", L"1.31", L"1.32",
                                               L"4 / 3", L"1.34", L"1.35", L"1.36", L"1.37", L"1.38", L"1.39", L"1.40", L"1.45", L"1.50" };
            std::vector<MadVrChoice> stretch;
            for (LPCWSTR f : factors) {
                stretch.push_back({ f, wcscmp(f, L"4 / 3") == 0 ? L"1.33 (4 / 3)" : f });
            }
            add(MvChoice(MvScreen, L"screenConfig\\anamorphStretch", L"Stretch factor", stretch, { { L"5 / 4", L"1.25 (5 / 4)" } })
                    .If(L"screenConfig\\anamorphLens", L"true").Help(L"How much the lens widens the picture"));
        }

        // --- Color & gamma (per display). The labels on all pages are madVR's own (first letter capital)
        for (const auto& c : { std::make_pair(L"colorGamma\\brightness", L"Brightness"), std::make_pair(L"colorGamma\\contrast", L"Contrast"),
                               std::make_pair(L"colorGamma\\saturation", L"Saturation") }) {
            add(MvInt(MvColorGamma, c.first, c.second, -100, 100, 1).Help(L"0 = unchanged. Usually better set on the display itself"));
        }
        add(MvInt(MvColorGamma, L"colorGamma\\hue", L"Hue", -180, 180, 1).Help(L"0 = unchanged. Usually better set on the display itself"));
        add(MvBool(MvColorGamma, L"colorGamma\\enableGammaProcessing", L"Enable gamma processing")
                .Help(L"Changes the picture to the display gamma / transfer function picked below"));
        add(MvChoice(MvColorGamma, L"colorGamma\\currentGammaCurve", L"Desired display gamma / transfer function",
                     { { L"pure power curve", L"pure power curve" }, { L"BT.709/601 curve", L"BT.709/601 curve" } })
                .If(L"colorGamma\\enableGammaProcessing", L"true").Help(L"The shape of the curve from dark to bright; pure power curve is the usual one"));
        add(MvChoice(MvColorGamma, L"colorGamma\\currentGammaValue", L"Gamma value", MvGammaValues())
                .If(L"colorGamma\\enableGammaProcessing", L"true").Help(L"Higher = darker midtones; 2.20 is common, 2.40 for a dark room"));

        // --- Deinterlacing, artifact removal, dithering (global, active profile): what madVR's own pages show
        {
            const LPCWSTR deint = L"processing\\deinterlacing\\autoActivateDeinterlacing", type = L"processing\\deinterlacing\\contentType";
            add(MvBool(MvDeint, deint, L"Automatically activate deinterlacing when needed", false)
                    .Help(L"For interlaced video, such as TV recordings and DVDs"));
            add(MvList(MvDeint, L"processing\\deinterlacing\\ifInDoubtDeinterlace", L"If in doubt", { 1, 0 },
                       Names({ L"activate deinterlacing", L"deactivate deinterlacing" }), false)
                    .BoolList().If(deint, L"true").Help(L"When madVR can't tell whether the video is interlaced"));
            add(MvChoice(MvDeint, type, L"Source type",
                         { { L"auto", L"automatic source type detection", L"madVR looks at the video to tell film from video" },
                           { L"film", L"force film mode", L"For movies and series stored as interlaced video: gets the original frames back" },
                           { L"video", L"force video mode", L"For real interlaced video, such as sports and live TV" } }, {}, false));
            add(MvBool(MvDeint, L"processing\\deinterlacing\\scanPartialFrame", L"Only look at pixels in the frame center", false)
                    .If(type, L"auto").Fade().Help(L"Good for broadcasts, bad for Anime"));

            const auto levels = Names({ L"low", L"medium", L"high" });
            const LPCWSTR deband = L"processing\\artifactRemoval\\debandActive", dering = L"processing\\artifactRemoval\\deringActive",
                          deblock = L"processing\\artifactRemoval\\deblockLumaActive", denoise = L"processing\\artifactRemoval\\denoiseLumaActive";
            add(MvBool(MvArtifacts, deband, L"Reduce banding artifacts", false).Help(L"Smooths visible steps in skies and other soft gradients"));
            add(MvIndex(MvArtifacts, L"processing\\artifactRemoval\\debandLevel", L"Default debanding strength", levels, false).If(deband, L"true")
                    .Help(L"Higher removes more banding, but also more fine detail"));
            add(MvIndex(MvArtifacts, L"processing\\artifactRemoval\\debandFadeLevel", L"Strength during fade in/out", levels, false).If(deband, L"true")
                    .Help(L"Fades show banding the most, so they have their own strength"));
            add(MvBool(MvArtifacts, dering, L"Reduce ringing artifacts", false).Help(L"Removes halos around edges that are part of the video; not recommended for Anime"));
            add(MvBool(MvArtifacts, L"processing\\artifactRemoval\\deringFull", L"Reduce dark halos around bright edges, too", false).If(dering, L"true").Help(L"Not recommended for Anime"));
            add(MvBool(MvArtifacts, deblock, L"Reduce compression artifacts", false).Help(L"Removes blocks and smearing of strongly compressed video; needs a fast graphics card"));
            add(MvInt(MvArtifacts, L"processing\\artifactRemoval\\deblockStrength", L"Reduce compression artifacts", 1, 14, 1, L"", false).Paired());
            add(MvChoice(MvArtifacts, L"processing\\artifactRemoval\\deblockQuality", L"Quality",
                         { { L"low", L"low" }, { L"med", L"medium" }, { L"high", L"high" }, { L"veryHigh", L"very high" } }, {}, false)
                    .If(deblock, L"true").Help(L"Higher looks better and takes more GPU power"));
            add(MvBool(MvArtifacts, L"processing\\artifactRemoval\\deblockChromaActive", L"Process chroma channels, too", false).If(deblock, L"true")
                    .Help(L"Chroma = the color part of the picture"));
            add(MvBool(MvArtifacts, L"processing\\artifactRemoval\\deblockWhenFree", L"Activate only if it comes for free (as part of NGU sharp)", false).If(deblock, L"true")
                    .Help(L"Only while NGU Sharp enlarges the picture anyway"));
            add(MvBool(MvArtifacts, denoise, L"Reduce random noise", false).Help(L"Removes noise and film grain; high values also cost fine detail"));
            add(MvInt(MvArtifacts, L"processing\\artifactRemoval\\denoiseStrength", L"Reduce random noise", 1, 10, 1, L"", false).Paired());
            add(MvBool(MvArtifacts, L"processing\\artifactRemoval\\denoiseChromaActive", L"Process chroma channels, too", false).If(denoise, L"true")
                    .Help(L"Chroma = the color part of the picture"));

            const LPCWSTR dither = L"rendering\\dithering\\dontDither";
            add(MvBool(MvDither, dither, L"Dithering", false, true).Help(L"Off = madVR's \"None\": simple rounding, not recommended"));
            add(MvChoice(MvDither, L"rendering\\dithering\\ditheringAlgo", L"Dithering",
                         { { L"random", L"Random Dithering", L"Noisy, fast, no dither patterns" },
                           { L"ordered", L"Ordered Dithering", L"Fast alternative to Error Diffusion" },
                           { L"errorDifMedNoise", L"Error Diffusion - option 1", L"Mid noise level, no dither patterns (requires DX11 GPU)" },
                           { L"errorDifLowNoise", L"Error Diffusion - option 2", L"Low noise level, mild dither patterns (requires DX11 GPU)" } }, {}, false)
                    .Paired());
            add(MvHead(MvDither, L"Options"));
            add(MvBool(MvDither, L"rendering\\dithering\\coloredDither", L"Use colored noise", false).If(dither, L"false")
                    .Help(L"Lowers luma noise, increases chroma noise"));
            add(MvBool(MvDither, L"rendering\\dithering\\dynamicDither", L"Change dither for every frame", false).If(dither, L"false")
                    .Help(L"Hides dither patterns, but subjectively increases noise"));
        }

        // --- Scaling (global, active profile). madVR stores algorithm and variant as one text ("NGUSoftHigh"): two rows here, like
        // the radio buttons and the list below them on madVR's own pages. What doesn't apply to an algorithm is faded where madVR greys
        // it. Algorithms its window no longer offers (NNEDI3 ...) are shown when set, but not offered.
        {
            // family, name, help, help of the variant row, the variants
            struct Family { LPCWSTR value, name, help, variantHelp; std::vector<MadVrChoice> variants; };
            const LPCWSTR gpuHelp = L"Higher looks better and takes more GPU power";
            const auto cubic = [](LPCWSTR value) {
                std::vector<MadVrChoice> v = { { L"Mitchell-Netravali", L"Mitchell-Netravali" }, { L"Bicubic50|Catmull-Rom~Bicubic50", L"Bicubic50 / Catmull-Rom" } };
                for (LPCWSTR c : { L"Bicubic60", L"Bicubic75", L"Bicubic100", L"Bicubic125", L"Bicubic150", L"SoftCubic50", L"SoftCubic60", L"SoftCubic70",
                                   L"SoftCubic80", L"SoftCubic100" }) {
                    v.push_back({ c, c });
                }
                return Family { value, L"Cubic", L"Sharp or soft, depending on the variant below", L"Bicubic: higher is sharper, with more ringing. SoftCubic: higher is softer", v };
            };
            const LPCWSTR tapsHelp = L"4 taps is sharper, with more ringing";
            const Family lanczos = { L"Lanczos*~Lanczos3", L"Lanczos", L"Sharp, but can leave halos around edges (ringing)", tapsHelp,
                                     { { L"Lanczos3", L"3 taps" }, { L"Lanczos4", L"4 taps" } } };
            const Family spline = { L"Spline*~Spline36", L"Spline", L"Like Lanczos: a little softer, with less ringing", tapsHelp,
                                    { { L"Spline36", L"3 taps" }, { L"Spline64", L"4 taps" } } };
            const Family nearest = { L"Nearest Neighbor", L"Nearest Neighbor", L"Not recommended: blocky edges", nullptr, {} };
            const Family bilinear = { L"Bilinear", L"Bilinear", L"The fastest, but soft and with jagged edges", nullptr, {} };
            const Family dxva = { L"Dxva", L"DXVA2", L"Done by the graphics card's video logic; the quality depends on its driver", nullptr, {} };
            const Family jinc = { L"Jinc3", L"Jinc", L"Smooth edges and diagonal lines, a little softer than Lanczos", nullptr, {} };
            const auto addScaler = [&](int sub, LPCWSTR id, const std::vector<Family>& families, const std::map<LPCWSTR, LPCWSTR>& groups) {
                std::vector<MadVrChoice> list;
                for (const Family& f : families) {
                    const auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return wcscmp(g.first, f.name) == 0; });
                    list.push_back({ f.value, f.name, f.help, group == groups.end() ? nullptr : group->second });
                }
                add(MvChoice(sub, id, L"Algorithm", list, {}, false));
                static std::vector<CStringW> keep; // the families' patterns: must outlive the defs (never reallocates)
                keep.reserve(64);
                for (const Family& f : families) {
                    if (!f.variants.empty()) {
                        keep.push_back(CStringW(f.value, static_cast<int>(wcschr(f.value, L'~') - f.value)));
                        add(MvChoice(sub, id, L"Variant", f.variants, {}, false).If(id, keep.back()).Help(f.variantHelp));
                    }
                }
            };
            const LPCWSTR cubic60 = L"Mitchell-Netravali|Catmull-Rom|Bicubic*|SoftCubic*~Bicubic60";
            const LPCWSTR cubic150 = L"Mitchell-Netravali|Catmull-Rom|Bicubic*|SoftCubic*~Bicubic150";
            // where the filters work: madVR greys them for the other algorithms
            const LPCWSTR shaderScalers = L"Mitchell-Netravali|Catmull-Rom|Bicubic*|SoftCubic*|Lanczos*|Spline*|Jinc*|SSIM*";
            const LPCWSTR antiRinging = L"Activate anti-ringing filter", arHelp = L"Removes the halos sharp scaling leaves around edges";
            const LPCWSTR xbrHelp = L"Sharp, clean edges with few artifacts", fromLumaHelp = L"Rebuilds the color edges from the sharper brightness part of the picture";

            const LPCWSTR byTexture = L"Processing done by GPU texture units", byVideo = L"Processing done by GPU video logic",
                          byShader = L"Processing done by custom pixel shader code";
            const LPCWSTR chroma = L"scalingParent\\chromaUp\\chromaUp";
            addScaler(MvChroma, chroma, {
                nearest, bilinear, cubic(cubic60), lanczos, spline, jinc,
                { L"Bilateral*~BilateralSoft", L"Bilateral", fromLumaHelp, nullptr, { { L"BilateralOld", L"old" }, { L"BilateralSoft", L"soft" }, { L"BilateralSharp", L"sharp" } } },
                { L"Recon*~ReconSoft", L"Reconstruction", fromLumaHelp, nullptr, { { L"ReconSoft", L"soft" }, { L"ReconSharp", L"sharp" }, { L"ReconPlacebo", L"placebo" },
                                                                                   { L"ReconSharpDenoise", L"sharp AR" }, { L"ReconPlaceboDenoise", L"placebo AR" } } },
                { L"SuperXbr*~SuperXbr100", L"super-xbr", xbrHelp, L"Higher is sharper",
                  { { L"SuperXbr25", L"sharpness: 25" }, { L"SuperXbr50", L"sharpness: 50" }, { L"SuperXbr75", L"sharpness: 75" }, { L"SuperXbr100", L"sharpness: 100" },
                    { L"SuperXbr125", L"sharpness: 125" }, { L"SuperXbr150", L"sharpness: 150" } } },
                { L"NGU*~NGUAntiAliasLow", L"NGU", L"madVR's best scaling: clean and sharp, but takes the most GPU power", gpuHelp,
                  { { L"NGUAntiAliasLow", L"Anti-Alias, low quality" }, { L"NGUAntiAliasMed", L"Anti-Alias, medium quality" },
                    { L"NGUAntiAliasHigh", L"Anti-Alias, high quality" }, { L"NGUAntiAliasVeryHigh", L"Anti-Alias, very high quality" },
                    { L"NGUSoftLow", L"Soft, low quality" }, { L"NGUSoftMed", L"Soft, medium quality" },
                    { L"NGUSoftHigh", L"Soft, high quality" }, { L"NGUSoftVeryHigh", L"Soft, very high quality" },
                    { L"NGUStandardLow", L"Standard, low quality" }, { L"NGUStandardMed", L"Standard, medium quality" },
                    { L"NGUStandardHigh", L"Standard, high quality" }, { L"NGUStandardVeryHigh", L"Standard, very high quality" },
                    { L"NGUSharpLow", L"Sharp, low quality" }, { L"NGUSharpMed", L"Sharp, medium quality" },
                    { L"NGUSharpHigh", L"Sharp, high quality" }, { L"NGUSharpVeryHigh", L"Sharp, very high quality" } } },
            }, { { L"Nearest Neighbor", byTexture }, { L"Cubic", byShader } });
            add(MvBool(MvChroma, L"scalingParent\\chromaUp\\chromaAntiRinging", antiRinging, false).If(chroma, L"Mitchell-Netravali|Catmull-Rom|Bicubic*|SoftCubic*|Lanczos*|Spline*|Jinc*|SuperXbr*").Fade().Help(arHelp));
            add(MvBool(MvChroma, L"scalingParent\\chromaUp\\superChromaRes", L"Activate SuperRes filter", false)
                    .Help(L"Sharpens the color edges to match the brightness part of the picture"));
            add(MvInt(MvChroma, L"scalingParent\\chromaUp\\superChromaResStrength", L"Activate SuperRes filter", 1, 4, 1, L"", false).Paired());

            const LPCWSTR up2 = L"scalingParent\\lumaUp\\lumaUp";
            const LPCWSTR doubled = L"NGU*|SuperXbr"; // these double / quadruple the picture; the others scale straight to the size
            addScaler(MvLumaUp, up2, {
                bilinear, dxva, cubic(cubic60), lanczos, spline, jinc,
                { L"SuperXbr", L"super-xbr", xbrHelp },
                { L"NGUAntiAlias", L"NGU Anti-Alias", L"Clean, natural lines; hides jagged edges of the source" },
                { L"NGUSoft", L"NGU Soft", L"The softest NGU: for video with visible artifacts" },
                { L"NGUStandard", L"NGU Standard", L"Between NGU Soft and NGU Sharp: sharp, but not artificial" },
                { L"NGUSharp", L"NGU Sharp", L"The sharpest: for good, clean video" },
            }, { { L"Bilinear", L"Upscaling" }, { L"super-xbr", L"Doubling" } });
            add(MvBool(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpAntiRinging", antiRinging, false).If(up2, shaderScalers).Fade(L"Bilinear|Dxva").Help(arHelp));
            add(MvBool(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSigmoidal", L"Scale in sigmoidal light", false).If(up2, shaderScalers).Fade(L"Bilinear|Dxva")
                    .Help(L"Less ringing at very bright and very dark edges"));
            const std::vector<MadVrChoice> whenDouble = { { L"auto", L"let madVR decide" }, { L"2.0x", L"only if scaling factor is 2.0x (or bigger)" },
                                                          { L"1.5x", L"only if scaling factor is 1.5x (or bigger)" }, { L"1.2x", L"only if scaling factor is 1.2x (or bigger)" },
                                                          { L"always", L"only if any upscaling is needed" }, { L"supersampling", L"always - supersampling" } };
            const std::vector<MadVrChoice> whenQuad = { { L"auto", L"let madVR decide" }, { L"4.0x", L"only if scaling factor is 4.0x (or bigger)" },
                                                        { L"3.0x", L"only if scaling factor is 3.0x (or bigger)" }, { L"2.4x", L"only if scaling factor is 2.4x (or bigger)" },
                                                        { L"always", L"only if any upscaling is needed" } };
            const std::vector<MadVrChoice> thenUp = { { L"auto", L"let madVR decide" }, { L"Bilinear", L"Bilinear" }, { L"Bicubic60", L"Bicubic60" }, { L"Bicubic60AR", L"Bicubic60 AR" },
                                                      { L"Lanczos3AR", L"Lanczos3 AR" }, { L"JincAR", L"Jinc AR" } };
            const std::vector<MadVrChoice> thenDown = { { L"auto", L"let madVR decide" }, { L"settings", L"use \"image downscaling\" settings" }, { L"Bilinear", L"Bilinear" },
                                                        { L"Bicubic60", L"Bicubic60" }, { L"Bicubic60AR", L"Bicubic60 AR" }, { L"Bicubic60ARLL", L"Bicubic60 AR Linear Light" },
                                                        { L"Bicubic150AR", L"Bicubic150 AR" }, { L"Bicubic150ARLL", L"Bicubic150 AR Linear Light" }, { L"Lanczos3AR", L"Lanczos3 AR" },
                                                        { L"Lanczos3ARLL", L"Lanczos3 AR Linear Light" }, { L"SSIM", L"SSIM 1D100 AR" }, { L"SSIMLL", L"SSIM 1D100 AR Linear Light" } };
            const LPCWSTR upHelp = L"If the doubled picture is still too small for the screen. AR = with anti-ringing filter";
            const LPCWSTR downHelp = L"If the doubled picture is too big for the screen. AR = with anti-ringing filter";
            const LPCWSTR doubleHelp = L"Doubles the width and height of the picture. 2.0x: e.g. 1080p on a 4K display";
            const LPCWSTR quadHelp = L"Four times the width and height. 4.0x: e.g. 540p on a 4K display";
            const LPCWSTR ngu = L"NGU*", nguAA = L"NGUAntiAlias", nguOther = L"NGUSoft|NGUStandard|NGUSharp", sx = L"SuperXbr";
            const LPCWSTR nguQuad = L"scalingParent\\lumaUp\\lumaUpNguLumaQuadQuality", nguDouble = L"scalingParent\\lumaUp\\lumaUpNguLumaDoubleQuality";
            const auto on = [&](LPCWSTR algorithm, MadVrSettingDef d) { return d.If(up2, algorithm); };
            add(on(doubled, MvHead(MvLumaUp, L"Algorithm quality")));
            add(on(ngu, MvChoice(MvLumaUp, nguDouble, L"Luma doubling",
                                 { { L"low", L"low" }, { L"med", L"medium" }, { L"high", L"high" }, { L"veryHigh", L"very high" } }, {}, false).Help(gpuHelp)));
            const LPCWSTR lumaQuadHelp = L"For small video on a big screen, e.g. SD on a 4K display";
            add(on(nguAA, MvChoice(MvLumaUp, nguQuad, L"Luma quadrupling",
                                   { { L"auto", L"let madVR decide" }, { L"disabled", L"disabled" }, { L"2xlow", L"low" }, { L"2xmed", L"medium" }, { L"2xhigh", L"high" },
                                     { L"2xveryHigh", L"very high" } },
                                   { { L"4xlow", L"low" }, { L"4xmed", L"medium" }, { L"4xhigh", L"high" }, { L"4xveryHigh", L"very high" } }, false).Help(lumaQuadHelp)));
            add(on(nguOther, MvChoice(MvLumaUp, nguQuad, L"Luma quadrupling",
                                      { { L"auto", L"let madVR decide" }, { L"disabled", L"disabled" }, { L"2xlow", L"double again -> low" }, { L"2xmed", L"double again -> medium" },
                                        { L"2xhigh", L"double again -> high" }, { L"2xveryHigh", L"double again -> very high" }, { L"4xlow", L"direct quadruple -> low" },
                                        { L"4xmed", L"direct quadruple -> medium" }, { L"4xhigh", L"direct quadruple -> high" }, { L"4xveryHigh", L"direct quadruple -> very high" } },
                                      {}, false).Help(lumaQuadHelp)));
            add(MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpNguChromaQuality", L"Chroma",
                         { { L"auto", L"let madVR decide" }, { L"normal", L"normal" }, { L"high", L"high" }, { L"veryHigh", L"very high" } }, {}, false)
                    .If(nguDouble, L"high|veryHigh").Fade().Help(L"For the color part of the picture; needs luma doubling at high or very high"));
            std::vector<MadVrChoice> xbr = { { L"25", L"sharpness: 25" }, { L"50", L"sharpness: 50" }, { L"75", L"sharpness: 75" }, { L"100", L"sharpness: 100" },
                                             { L"125", L"sharpness: 125" }, { L"150", L"sharpness: 150" } };
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrDoubleAlgo", L"Luma doubling", xbr, {}, false).Help(L"Higher is sharper")));
            xbr.insert(xbr.begin(), { { L"auto", L"let madVR decide" }, { L"disabled", L"disabled" } });
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrQuadAlgo", L"Luma quadrupling", xbr, {}, false).Help(lumaQuadHelp)));
            add(on(doubled, MvHead(MvLumaUp, L"Activate doubling / quadrupling")));
            add(on(ngu, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpNguDoubleActivate", L"Doubling", whenDouble, {}, false).Help(doubleHelp)));
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrDoubleActivate", L"Doubling", whenDouble, {}, false).Help(doubleHelp)));
            add(on(ngu, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpNguQuadActivate", L"Quadrupling", whenQuad, {}, false).Help(quadHelp)));
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrQuadActivate", L"Quadrupling", whenQuad, {}, false).Help(quadHelp)));
            add(on(doubled, MvHead(MvLumaUp, L"If any (more) scaling needs to be done")));
            add(on(ngu, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpNguUpscaleAlgo", L"Upscaling algo", thenUp, {}, false).Help(upHelp)));
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrUpscaleAlgo", L"Upscaling algo", thenUp, {}, false).Help(upHelp)));
            add(on(ngu, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpNguDownscaleAlgo", L"Downscaling algo", thenDown, {}, false).Help(downHelp)));
            add(on(sx, MvChoice(MvLumaUp, L"scalingParent\\lumaUp\\lumaUpSuperXbrDownscaleAlgo", L"Downscaling algo", thenDown, {}, false).Help(downHelp)));

            const LPCWSTR down = L"scalingParent\\lumaDown\\lumaDown";
            addScaler(MvLumaDown, down, {
                nearest, bilinear, dxva, cubic(cubic150), lanczos, spline, jinc,
                { L"SSIM*~SSIM1D100", L"SSIM", L"Keeps the most detail and sharpness of the bigger picture", L"Higher is sharper; 2D is slower than 1D",
                  { { L"SSIM1D25", L"1D - strength: 25%" }, { L"SSIM1D50", L"1D - strength: 50%" }, { L"SSIM1D75", L"1D - strength: 75%" }, { L"SSIM1D100", L"1D - strength: 100%" },
                    { L"SSIM2D25", L"2D - strength: 25%" }, { L"SSIM2D50", L"2D - strength: 50%" }, { L"SSIM2D75", L"2D - strength: 75%" }, { L"SSIM2D100", L"2D - strength: 100%" } } },
            }, { { L"Nearest Neighbor", byTexture }, { L"DXVA2", byVideo }, { L"Cubic", byShader } });
            add(MvBool(MvLumaDown, L"scalingParent\\lumaDown\\lumaDownLinear", L"Scale in linear light", false).If(down, shaderScalers).Fade()
                    .Help(L"Keeps the brightness of fine detail right, but can add ringing"));
            add(MvBool(MvLumaDown, L"scalingParent\\lumaDown\\lumaDownAntiRinging", antiRinging, false).If(down, shaderScalers).Fade().Help(arHelp));
            add(MvList(MvLumaDown, L"scalingParent\\lumaDown\\lumaDownAntiRingingSoft", antiRinging, { 0, 1 }, Names({ L"relaxed", L"strict (soft)" }), false)
                    .Paired().BoolList());
            add(MvBool(MvLumaDown, L"scalingParent\\lumaDown\\ssimAB", L"Activate anti-bloating filter", false).If(down, L"SSIM*").Fade()
                    .Help(L"For SSIM: keeps lines and edges from getting thicker"));
            add(MvInt(MvLumaDown, L"scalingParent\\lumaDown\\ssimABStrength", L"Activate anti-bloating filter", 25, 150, 25, L"%", false).Paired());
        }
        // --- Zoom control (global, active profile): everything on madVR's own page. Its lists of sentences are numbers
        // here (the help line says what they mean); all but the first two only work while black bars are detected
        {
            auto numbers = [](std::initializer_list<int> list, LPCWSTR unit) {
                std::vector<CStringW> v;
                for (int i : list) {
                    CStringW s;
                    s.Format(L"%d%s", i, unit);
                    v.push_back(s);
                }
                return v;
            };
            const LPCWSTR bars = L"processing\\zoomControl\\detectBars";
            const auto detected = [&](MadVrSettingDef d) { return d.If(bars, L"true"); };
            add(MvBool(MvZoom, L"processing\\zoomControl\\noSmallScaling", L"Disable scaling if image size changes by only", false)
                    .Help(L"Doesn't scale the picture when its size would change by this many lines or less"));
            add(MvList(MvZoom, L"processing\\zoomControl\\noSmallScalingValue", L"Disable scaling if image size changes by only",
                       { 1, 2, 3, 5, 7, 10, 15, 25, 50 }, Names({ L"1 line", L"2 lines", L"3 lines", L"5 lines", L"7 lines", L"10 lines", L"15 lines", L"25 lines", L"50 lines" }), false)
                    .Paired().Slider());
            add(MvBool(MvZoom, L"processing\\zoomControl\\moveSubs", L"Move subtitles", false)
                    .Help(L"Where madVR puts subtitles that can be moved"));
            add(MvList(MvZoom, L"processing\\zoomControl\\moveSubsUp", L"Move subtitles", { 0, 1 },
                       Names({ L"to bottom of the screen/window", L"into active video area" }), false)
                    .Paired().BoolList());
            add(MvHead(MvZoom, L"Black bars"));
            add(MvBool(MvZoom, bars, L"Automatically detect hard coded black bars", false)
                    .Help(L"Finds black bars that are part of the video; needs a copy-back or software decoder"));
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\arChange", L"If black bars change pick one zoom factor", false))
                    .Help(L"0 % = doesn't lose any image content; else reduces black bar size by this much; 100 % = doesn't show any black bars"));
            add(MvList(MvZoom, L"processing\\zoomControl\\arChangeValue", L"If black bars change pick one zoom factor", { 0, 25, 50, 75, 100 },
                       numbers({ 0, 25, 50, 75, 100 }, L" %"), false)
                    .Paired().Slider());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\quickArChange", L"If black bars change quickly back and forth", false))
                    .Help(L"If the bars change back and forth quickly: one common zoom, or fewer changes"));
            add(MvList(MvZoom, L"processing\\zoomControl\\quickArChangeDelayValue", L"Don't switch more often than once every", { 2, 5, 15, 45 },
                       numbers({ 2, 5, 15, 45 }, L" s"), false)
                    .If(L"processing\\zoomControl\\quickArChangeZoom", L"false").Slider().Help(L"For quick changes: the zoom stays the same for at least this long"));
            add(MvBool(MvZoom, L"processing\\zoomControl\\quickArChangeZoom", L"Pick one common zoom factor", false)
                    .If(L"processing\\zoomControl\\quickArChange", L"true")
                    .Help(L"0 % = doesn't lose any image content; else reduces black bar size by this much; 100 % = doesn't show any black bars"));
            add(MvList(MvZoom, L"processing\\zoomControl\\quickArChangeZoomValue", L"Pick one common zoom factor", { 0, 25, 50, 75, 100 },
                       numbers({ 0, 25, 50, 75, 100 }, L" %"), false)
                    .Paired().Slider());
            std::vector<CStringW> reports = numbers({ 2, 5, 15, 45 }, L" s");
            reports.insert(reports.begin(), L"after every change");
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\reportBars", L"Notify media player about cropped black bars", false))
                    .Help(L"How often madVR tells the player; else no more than once in this time"));
            add(MvList(MvZoom, L"processing\\zoomControl\\reportBarsValue", L"Notify media player about cropped black bars", { 0, 2, 5, 15, 45 },
                       reports, false)
                    .Paired().Slider());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\shiftImage", L"Always shift the image", false)).Help(L"Moves the picture to one edge, so both bars become one"));
            add(MvList(MvZoom, L"processing\\zoomControl\\shiftImageUp", L"Always shift the image", { 1, 0 },
                       Names({ L"to the top of the screen", L"to the bottom of the screen" }), false)
                    .Paired().BoolList());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\dontCropSubs", L"Keep bars visible if they contain subtitles", false))
                    .Help(L"How long bars stay after a subtitle that is part of the video was seen in them"));
            {
                std::vector<CStringW> times = numbers({ 5, 15, 45 }, L" s");
                for (const CStringW& s : numbers({ 3, 10, 30, 90 }, L" min")) {
                    times.push_back(s);
                }
                times.push_back(L"forever");
                add(MvList(MvZoom, L"processing\\zoomControl\\dontCropSubsValue", L"Keep bars visible if they contain subtitles",
                           { 5, 15, 45, 180, 600, 1800, 5400, 0 }, times, false)
                        .Paired());
            }
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\cleanBarsBorders", L"Cleanup black bar borders by cropping", false))
                    .Excludes(L"processing\\zoomControl\\cleanImageBorders")
                    .Help(L"Crops this many lines of the picture where it meets a black bar"));
            add(MvList(MvZoom, L"processing\\zoomControl\\cleanBarsBordersValue", L"Cleanup black bar borders by cropping",
                       { 1, 2, 3, 4, 5, 7 }, Names({ L"1 line", L"2 lines", L"3 lines", L"4 lines", L"5 lines", L"7 lines" }), false)
                    .Paired().Slider());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\cleanImageBorders", L"Cleanup all 4 image borders by cropping", false))
                    .Excludes(L"processing\\zoomControl\\cleanBarsBorders")
                    .Help(L"Crops this many lines on all 4 sides of the picture"));
            add(MvList(MvZoom, L"processing\\zoomControl\\cleanImageBordersValue", L"Cleanup all 4 image borders by cropping",
                       { 1, 2, 3, 4, 5, 7 }, Names({ L"1 line", L"2 lines", L"3 lines", L"4 lines", L"5 lines", L"7 lines" }), false)
                    .Paired().Slider());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\reduceBigBars", L"If there are big black bars, reduce bar size by", false))
                    .Help(L"Zooms in until the bars are this much smaller; 100 % = zoom the bars away completely"));
            add(MvList(MvZoom, L"processing\\zoomControl\\reduceBigBarsValue", L"If there are big black bars, reduce bar size by",
                       { 5, 10, 15, 20, 25, 30, 40, 50, 75, 100 }, numbers({ 5, 10, 15, 20, 25, 30, 40, 50, 75, 100 }, L" %"), false)
                    .Paired().Slider());
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\cropSmallBars", L"Zoom small black bars away", false)).Help(L"Enlarges the picture a little when only thin bars are left"));
            add(detected(MvBool(MvZoom, L"processing\\zoomControl\\cropBars", L"Crop black bars", false)).Help(L"Leaves detected bars out, so subtitles and zoom go by the real picture"));
        }

        // --- trade quality for performance (rendering\tradeQuality, global): madVR's own page and order;
        // its hidden copyback / 3dlut options are left out like on madVR's page
        const auto T = [](LPCWSTR id) { return CStringW(L"rendering\\tradeQuality\\") + id; };
        static std::vector<CStringW> tq; // ids must outlive the defs (LPCWSTR)
        const std::pair<LPCWSTR, LPCWSTR> tradeOptions[] = {
            { nullptr, L"These may give a performance advantage for a small loss in quality" },
            { L"fastSubtitles", L"Optimize subtitle quality for performance instead of quality" },
            { L"dxvaChromaWhenDecode", L"Use DXVA chroma upscaling when doing native DXVA decoding" },
            { L"dxvaChromaWhenDeint", L"Use DXVA chroma upscaling when doing DXVA deinterlacing" },
            { L"gammaDithering", L"Don't use linear light for dithering" },
            { L"noGradientAngles", L"Don't analyze gradient angles for debanding" },
            { L"dontRerenderFades", L"Don't rerender frames when fade in/out is detected" },
            { L"downscalePath", L"Scale chroma separately, if it saves performance" },
            { L"dumbToneMapping", L"Compromise on HDR tone & gamut mapping accuracy" },
            { L"fastRepair", L"Compromise on HDR luminance channel quality" },
            { L"staticHdr", L"Don't measure HDR frame peak luminance" },
            { L"mayLoseBtb", L"Lose BTB and WTW if it improves performance" },
            { L"gammaBlending", L"Don't use linear light for smooth motion frame blending" },
            { L"10bitChroma", L"Use 10bit chroma buffer instead of 16bit" },
            { L"10bitLuma", L"Use 10bit image buffer instead of 16bit" },
            { L"customShadersTv", L"Run custom pixel shaders in video levels instead of PC levels" },
            { L"customShaders16f", L"Store custom pixel shader results in 16bit buffer instead of 32bit" }, // release 0.92.17 only
            { nullptr, L"These should not be used, but you're the boss" },
            { L"halfDxvaDeintFramerate", L"Use half frame rate for DXVA deinterlacing" },
            { L"dxvaTrustMatrix", L"Trust DXVA color & levels conversion" },
        };
        tq.reserve(_countof(tradeOptions));
        bool risky = false; // below the second heading
        for (const auto& o : tradeOptions) {
            if (!o.first) {
                risky = !tq.empty();
                add(MvHead(MvTradeQuality, o.second));
                continue;
            }
            tq.push_back(T(o.first));
            add(MvBool(MvTradeQuality, tq.back().GetString(), o.second, false)
                    .Help(risky ? L"Can visibly hurt the picture" : L"On = faster, for a small loss in quality"));
        }

        // --- general settings (rendering\basicRendering); what madVR's window doesn't show is left out here too
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\delayPlaybackStart2", L"Delay playback start until render queue is full", false)
                .Help(L"Waits a moment at the start, so the first frames don't stutter"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\delaySeek", L"Delay playback start after seeking, too", false)
                .If(L"rendering\\basicRendering\\delayPlaybackStart2", L"true").Help(L"Waits the same way after every jump"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\enableOverlay", L"Enable windowed overlay (Windows 7 and newer)", false)
                .Help(L"Shows the video in a hardware overlay instead of on the desktop"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\enableExclusive", L"Enable automatic fullscreen exclusive mode", false)
                .Help(L"In fullscreen, madVR takes over the whole screen instead of drawing in a window"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\disableAero", L"Disable desktop composition (Vista and Windows 7)", false)
                .Help(L"Only does something on Windows Vista and 7"));
        add(MvChoice(MvGeneral, L"rendering\\basicRendering\\disableAeroCfg", L"Disable desktop composition (Vista and Windows 7)",
                     { { L"while media player is in fullscreen mode", L"only in fullscreen mode" }, { L"always", L"always" } },
                     { { L"during exclusive - windowed mode switch", L"during exclusive - windowed mode switch" },
                       { L"while madVR is in exclusive mode", L"while madVR is in exclusive mode" } }, false)
                .Paired());
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\useD3d11", L"Use Direct3D 11 for presentation (Windows 7 and newer)", false)
                .Help(L"Needed for 10bit output"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\d3d11noDelay", L"Present a frame for every VSync", false)
                .If(L"rendering\\basicRendering\\useD3d11", L"true").Help(L"Sends the display a frame at every refresh, also when the picture stays the same"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\separateDevice", L"Use a separate device for presentation (Vista and newer)", false)
                .Help(L"Can help or hurt, depending on the graphics card; if in doubt, leave it off"));
        add(MvBool(MvGeneral, L"rendering\\basicRendering\\dxvaDevice", L"Use a separate device for DXVA processing (Vista and newer)", false)
                .Help(L"Can help or hurt, depending on the graphics card; if in doubt, leave it off"));
        add(MvInt(MvGeneral, L"rendering\\basicRendering\\cpuQueueSize", L"CPU queue size", 4, 32, 1, L"", false)
                .Help(L"Decoded frames kept ready; more needs more memory"));
        add(MvInt(MvGeneral, L"rendering\\basicRendering\\gpuQueueSize", L"GPU queue size", 4, 24, 1, L"", false)
                .Help(L"Frames kept ready on the graphics card; more needs more video memory"));

        // --- windowed mode, exclusive mode (rendering\windowedTweaks, rendering\exclusiveSettings): the same rows, exclusive with a few more.
        // "present several frames in advance" is the opposite of madVR's stored "use old ... path"
        const struct { int sub; LPCWSTR old, ahead, buffers, flush[4]; } presents[] = {
            { MvWindowed, L"rendering\\windowedTweaks\\oldWindowedPath", L"rendering\\windowedTweaks\\preRenderFramesWindowed", L"rendering\\windowedTweaks\\backbufferCount",
              { L"rendering\\windowedTweaks\\flushAfterRenderSteps", L"rendering\\windowedTweaks\\flushAfterLastStep",
                L"rendering\\windowedTweaks\\flushAfterBackbuffer", L"rendering\\windowedTweaks\\flushAfterPresent" } },
            { MvExclusive, L"rendering\\exclusiveSettings\\oldExclusivePath", L"rendering\\exclusiveSettings\\preRenderFrames", L"rendering\\exclusiveSettings\\backbufferCountExcl",
              { L"rendering\\exclusiveSettings\\flushAfterRenderStepsExcl", L"rendering\\exclusiveSettings\\flushAfterLastStepExcl",
                L"rendering\\exclusiveSettings\\flushAfterBackbufferExcl", L"rendering\\exclusiveSettings\\flushAfterPresentExcl" } },
        };
        for (const auto& p : presents) {
            if (p.sub == MvExclusive) {
                add(MvBool(MvExclusive, L"rendering\\exclusiveSettings\\enableSeekbar", L"Show seek bar", false)
                        .Help(L"madVR's own seek bar at the bottom of the screen, for the mouse"));
                add(MvBool(MvExclusive, L"rendering\\exclusiveSettings\\exclusiveDelay", L"Delay switch to exclusive mode by 3 seconds", false)
                        .Help(L"Waits after going fullscreen before madVR takes over the screen"));
            }
            add(MvBool(p.sub, p.old, L"Present several frames in advance", false, true)
                    .Help(L"Frames are handed over early, so a short delay isn't seen"));
            add(MvList(p.sub, p.ahead, L"How many video frames shall be presented in advance", { 1, 2, 3, 4, 6, 8, 10, 12, 14, 16 },
                       Names({ L"1", L"2", L"3", L"4", L"6", L"8", L"10", L"12", L"14", L"16" }), false)
                    .Slider().If(p.old, L"false").Hide().Help(L"More: safer against dropped frames. Fewer: try it if playback has glitches"));
            add(MvList(p.sub, p.buffers, L"Number of backbuffers", { 1, 2, 3, 4, 5, 6, 7, 8 }, Names({ L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8" }), false)
                    .Slider().If(p.old, L"true").Hide().Help(L"More: safer against dropped frames. Fewer: try it if playback has glitches"));
            add(MvHead(p.sub, L"When and how shall the GPU be flushed"));
            const LPCWSTR when[] = { L"... after intermediate render steps", L"... after last render step", L"... after copy to backbuffer", L"... after D3D presentation" };
            for (int i = 0; i < 4; i++) {
                add(MvChoice(p.sub, p.flush[i], when[i],
                             { { L"don't flush", L"don't flush" }, { L"flush", L"flush" }, { L"flush & wait (sleep)", L"flush & wait (sleep)" },
                               { L"flush & wait (loop)", L"flush & wait (loop)" } }, {}, false)
                        .Help(L"When the graphics card has to finish its work; if in doubt, keep madVR's default"));
            }
        }

        // --- stereo 3d (rendering\3dSettings)
        add(MvBool(MvStereo, L"rendering\\3dSettings\\3d", L"Enable stereo 3d playback", false).Help(L"Off = 3D films play in 2D"));
        add(MvBool(MvStereo, L"rendering\\3dSettings\\play2dAction", L"When playing 2d content: os stereo 3d support for all displays", false)
                .Help(L"Switches Windows' own stereo 3D setting when a 2D film starts"));
        add(MvList(MvStereo, L"rendering\\3dSettings\\play2dEnable", L"When playing 2d content: os stereo 3d support for all displays", { 1, 0 },
                   Names({ L"enable", L"disable" }), false)
                .Paired().BoolList());
        add(MvBool(MvStereo, L"rendering\\3dSettings\\play3dAction", L"When playing 3d content: os stereo 3d support for all displays", false)
                .Help(L"Switches Windows' own stereo 3D setting when a 3D film starts"));
        add(MvList(MvStereo, L"rendering\\3dSettings\\play3dEnable", L"When playing 3d content: os stereo 3d support for all displays", { 1, 0 },
                   Names({ L"enable", L"disable" }), false)
                .Paired().BoolList());
        add(MvBool(MvStereo, L"rendering\\3dSettings\\restore3d", L"Restore os stereo 3d settings when media player is closed", false)
                .Help(L"Only matters with one of the two settings above on"));

        // --- screenshots (rendering\screenshots)
        add(MvBool(MvScreenshots, L"rendering\\screenshots\\customScreenshotZoom", L"Create screenshots with a custom zoom factor", false)
                .Help(L"Off = as big as the video is on the screen"));
        add(MvChoice(MvScreenshots, L"rendering\\screenshots\\screenshotZoom", L"Create screenshots with a custom zoom factor",
                     { { L"100", L"100% view" }, { L"encoded", L"encoded video size" }, { L"720", L"720p" }, { L"1080", L"1080p" }, { L"2160", L"2160p" },
                       { L"50", L"50% view" }, { L"200", L"200% view" }, { L"300", L"300% view" }, { L"400", L"400% view" }, { L"800", L"800% view" } }, {}, false)
                .Paired());
        add(MvBool(MvScreenshots, L"rendering\\screenshots\\screenshotHqScaling", L"Use high quality scaling algos - image upscaling", false)
                .Help(L"Screenshots have time: a better algorithm than for playback"));
        add(MvChoice(MvScreenshots, L"rendering\\screenshots\\screenshotLumaUpAlgo", L"Use high quality scaling algos - image upscaling",
                     { { L"NguSharp", L"NGU Sharp" }, { L"NguStandard", L"NGU Standard" }, { L"NguAa", L"NGU Anti-Alias" },
                       { L"NguSharpGrain", L"NGU Sharp with some added grain" }, { L"NguStandardGrain", L"NGU Standard with some added grain" },
                       { L"NguAaGrain", L"NGU Anti-Alias with some added grain" } }, {}, false)
                .Paired());
        for (const auto& o : { std::make_pair(L"rendering\\screenshots\\dontScreenshotOsd", L"Don't draw OSD"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotCalibration", L"Don't perform color & gamma processing, calibration etc"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotSubtitles", L"Don't draw subtitles"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotArtifactRemoval", L"Don't perform artifact removal processing"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotEnhancements", L"Don't perform image enhancement processing"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotUpRefinements", L"Don't perform upscaling refinement processing"),
                               std::make_pair(L"rendering\\screenshots\\dontScreenshotShaders", L"Don't execute custom shaders") }) {
            add(MvBool(MvScreenshots, o.first, o.second, false).Help(L"On = left out of screenshots; playback isn't changed"));
        }

        // --- files & folders (config\folders)
        add(MvText(MvKind::Folder, MvFiles, L"config\\folders\\measurementFolder", L"Central measurement file folder", L"")
                .Help(L"One folder for madVR's measurement files, instead of next to each video"));
        add(MvBool(MvFiles, L"config\\folders\\ignoreMeasureFiles", L"Ignore all measurement files", false)
                .Help(L"Plays as if no video had been measured"));

        // --- keyboard shortcuts (config\keys), in madVR's order; the headings are ours, to find one of the many
        add(MvBool(MvKeys, L"config\\keys\\keysOnlyIfFocused", L"Use only if media player has keyboard focus", false)
                .Help(L"Off = the shortcuts also work while another program is in front"));
        const struct { LPCWSTR id, label, normal; } shortcuts[] = {
            { nullptr, L"General", nullptr },
            { L"config\\keys\\keyFreezeReport", L"Create freeze report", L"Ctrl+Alt+Shift+Break" },
            { L"config\\keys\\keySettings", L"Open settings dialog", L"Ctrl+S" },
            { L"config\\keys\\keyDebugOsd", L"Debug OSD - toggle on/off", L"Ctrl+J" },
            { L"config\\keys\\keyResetStats", L"Debug OSD - reset statistics", L"Ctrl+R" },
            { L"config\\keys\\keySeekbarToggle", L"Seekbar - toggle", L"" },
            { L"config\\keys\\keySeekbarShow", L"Seekbar - show for 5 seconds", L"" },
            { nullptr, L"Source", nullptr },
            { L"config\\keys\\keyOutputLevels", L"Output levels - toggle", L"Ctrl+Alt+Shift+Y" },
            { L"config\\keys\\keySourceLevels", L"Source levels - toggle", L"Ctrl+Alt+Shift+I" },
            { L"config\\keys\\keySourceBlackInc", L"Source black level - increase", L"" },
            { L"config\\keys\\keySourceBlackDec", L"Source black level - decrease", L"" },
            { L"config\\keys\\keySourceWhiteInc", L"Source white level - increase", L"" },
            { L"config\\keys\\keySourceWhiteDec", L"Source white level - decrease", L"" },
            { L"config\\keys\\keySourceBrightnessInc", L"Source brightness - increase", L"" },
            { L"config\\keys\\keySourceBrightnessDec", L"Source brightness - decrease", L"" },
            { L"config\\keys\\keySourceContrastInc", L"Source contrast - increase", L"" },
            { L"config\\keys\\keySourceContrastDec", L"Source contrast - decrease", L"" },
            { L"config\\keys\\keySourceSaturationInc", L"Source saturation - increase", L"" },
            { L"config\\keys\\keySourceSaturationDec", L"Source saturation - decrease", L"" },
            { L"config\\keys\\keySourceHueInc", L"Source hue - increase", L"" },
            { L"config\\keys\\keySourceHueDec", L"Source hue - decrease", L"" },
            { L"config\\keys\\keySourceColorControlReset", L"Source color control - reset", L"" },
            { L"config\\keys\\keyMatrix", L"Source decoding matrix - toggle", L"Ctrl+Alt+Shift+M" },
            { L"config\\keys\\keyPrimaries", L"Source primaries - toggle", L"Ctrl+Alt+Shift+P" },
            { L"config\\keys\\keyPrimariesEbu", L"Source primaries - set to \"EBU/PAL\"", L"" },
            { L"config\\keys\\keyPrimaries709", L"Source primaries - set to \"BT.709\"", L"" },
            { L"config\\keys\\keyPrimariesSmpteC", L"Source primaries - set to \"SMPTE C\"", L"" },
            { L"config\\keys\\keyPrimaries2020", L"Source primaries - set to \"BT.2020\"", L"" },
            { L"config\\keys\\keyPrimariesDci", L"Source primaries - set to \"DCI-P3\"", L"" },
            { nullptr, L"Processing", nullptr },
            { L"config\\keys\\keyDeint", L"Deinterlacing - toggle", L"Ctrl+Alt+Shift+D" },
            { L"config\\keys\\keyDeintFieldOrder", L"Deinterlacing field order - toggle", L"Ctrl+Alt+Shift+F" },
            { L"config\\keys\\keyDeintContentType", L"Deinterlacing content type - toggle", L"Ctrl+Alt+Shift+T" },
            { L"config\\keys\\keyDeintContentTypeFilm", L"Deinterlacing content type - set to \"film\"", L"" },
            { L"config\\keys\\keyDeintContentTypeVideo", L"Deinterlacing content type - set to \"video\"", L"" },
            { L"config\\keys\\keyDeintContentTypeAuto", L"Deinterlacing content type - set to \"auto detect\"", L"" },
            { L"config\\keys\\keyDeband", L"Debanding - toggle strength", L"" },
            { L"config\\keys\\keyDebandOnOff", L"Debanding - toggle on/off", L"" },
            { L"config\\keys\\keyDebandCustom", L"Debanding custom settings - toggle", L"" },
            { L"config\\keys\\keyDering", L"Deringing - toggle", L"" },
            { L"config\\keys\\keyDeblock", L"Deblocking - toggle", L"" },
            { L"config\\keys\\keyDeblockStrengthInc", L"Deblocking strength - increase", L"" },
            { L"config\\keys\\keyDeblockStrengthDec", L"Deblocking strength - decrease", L"" },
            { L"config\\keys\\keyDenoise", L"Denoising - toggle", L"" },
            { L"config\\keys\\keyDenoiseStrengthInc", L"Denoising strength - increase", L"" },
            { L"config\\keys\\keyDenoiseStrengthDec", L"Denoising strength - decrease", L"" },
            { nullptr, L"Color & gamma", nullptr },
            { L"config\\keys\\keyDesiredGammaCurve", L"Desired display gamma curve - toggle", L"" },
            { L"config\\keys\\keyDesiredGammaValueInc", L"Desired display gamma value - increase", L"" },
            { L"config\\keys\\keyDesiredGammaValueDec", L"Desired display gamma value - decrease", L"" },
            { nullptr, L"Rendering", nullptr },
            { L"config\\keys\\keyFseEnable", L"Automatic fullscreen exclusive mode - enable", L"" },
            { L"config\\keys\\keyFseDisable", L"Automatic fullscreen exclusive mode - disable", L"" },
            { L"config\\keys\\keyFseDisable10", L"Automatic fullscreen exclusive mode - disable for 10 seconds", L"" },
            { L"config\\keys\\keyEnableSmoothMotion", L"Enable smooth motion frame rate conversion", L"" },
            { L"config\\keys\\keyDisableSmoothMotion", L"Disable smooth motion frame rate conversion", L"" },
            { nullptr, L"Chroma upscaling", nullptr },
            { L"config\\keys\\keyChromaAlgo", L"Chroma upscaling algorithm - toggle", L"" },
            { L"config\\keys\\keyChromaAlgoNearest", L"Chroma upscaling algorithm - set to \"Nearest Neighbor\"", L"" },
            { L"config\\keys\\keyChromaAlgoBilinear", L"Chroma upscaling algorithm - set to \"Bilinear\"", L"" },
            { L"config\\keys\\keyChromaAlgoCubic", L"Chroma upscaling algorithm - set to \"Cubic\"", L"" },
            { L"config\\keys\\keyChromaAlgoLanczos", L"Chroma upscaling algorithm - set to \"Lanczos\"", L"" },
            { L"config\\keys\\keyChromaAlgoSpline", L"Chroma upscaling algorithm - set to \"Spline\"", L"" },
            { L"config\\keys\\keyChromaAlgoJinc", L"Chroma upscaling algorithm - set to \"Jinc\"", L"" },
            { L"config\\keys\\keyChromaAlgoNGU", L"Chroma upscaling algorithm - set to \"NGU\"", L"" },
            { L"config\\keys\\keyChromaAlgoParamInc", L"Chroma upscaling algorithm parameter - increase", L"" },
            { L"config\\keys\\keyChromaAlgoParamDec", L"Chroma upscaling algorithm parameter - decrease", L"" },
            { L"config\\keys\\keyChromaAntiRing", L"Chroma upscaling anti-ringing filter - toggle on/off", L"" },
            { nullptr, L"Image upscaling", nullptr },
            { L"config\\keys\\keyImageUpAlgo", L"Image upscaling algorithm - toggle", L"" },
            { L"config\\keys\\keyImageUpAlgoNearest", L"Image upscaling algorithm - set to \"Nearest Neighbor\"", L"" },
            { L"config\\keys\\keyImageUpAlgoBilinear", L"Image upscaling algorithm - set to \"Bilinear\"", L"" },
            { L"config\\keys\\keyImageUpAlgoDxva", L"Image upscaling algorithm - set to \"DXVA2\"", L"" },
            { L"config\\keys\\keyImageUpAlgoCubic", L"Image upscaling algorithm - set to \"Cubic\"", L"" },
            { L"config\\keys\\keyImageUpAlgoLanczos", L"Image upscaling algorithm - set to \"Lanczos\"", L"" },
            { L"config\\keys\\keyImageUpAlgoSpline", L"Image upscaling algorithm - set to \"Spline\"", L"" },
            { L"config\\keys\\keyImageUpAlgoJinc", L"Image upscaling algorithm - set to \"Jinc\"", L"" },
            { L"config\\keys\\keyImageUpAlgoParamInc", L"Image upscaling algorithm parameter - increase", L"" },
            { L"config\\keys\\keyImageUpAlgoParamDec", L"Image upscaling algorithm parameter - decrease", L"" },
            { L"config\\keys\\keyImageUpAntiRing", L"Image upscaling anti-ringing filter - toggle on/off", L"" },
            { L"config\\keys\\keyImageUpSigmoidal", L"Image upscaling in sigmoidal light - toggle on/off", L"" },
            { nullptr, L"Image downscaling", nullptr },
            { L"config\\keys\\keyImageDownAlgo", L"Image downscaling algorithm - toggle", L"" },
            { L"config\\keys\\keyImageDownAlgoNearest", L"Image downscaling algorithm - set to \"Nearest Neighbor\"", L"" },
            { L"config\\keys\\keyImageDownAlgoBilinear", L"Image downscaling algorithm - set to \"Bilinear\"", L"" },
            { L"config\\keys\\keyImageDownAlgoDxva", L"Image downscaling algorithm - set to \"DXVA2\"", L"" },
            { L"config\\keys\\keyImageDownAlgoCubic", L"Image downscaling algorithm - set to \"Cubic\"", L"" },
            { L"config\\keys\\keyImageDownAlgoLanczos", L"Image downscaling algorithm - set to \"Lanczos\"", L"" },
            { L"config\\keys\\keyImageDownAlgoSpline", L"Image downscaling algorithm - set to \"Spline\"", L"" },
            { L"config\\keys\\keyImageDownAlgoParamInc", L"Image downscaling algorithm parameter - increase", L"" },
            { L"config\\keys\\keyImageDownAlgoParamDec", L"Image downscaling algorithm parameter - decrease", L"" },
            { L"config\\keys\\keyImageDownAntiRing", L"Image downscaling anti-ringing filter - toggle on/off", L"" },
            { L"config\\keys\\keyImageDownLinear", L"Image downscaling in linear light - toggle on/off", L"" },
            { nullptr, L"Display", nullptr },
            { L"config\\keys\\keyDisplayModeChanger", L"Display mode switcher - toggle on/off", L"" },
            { L"config\\keys\\keyDisplayBitdepth", L"Display bitdepth - toggle", L"" },
            { L"config\\keys\\keyDithering", L"Dithering - toggle on/off", L"" },
            { nullptr, L"Other", nullptr },
            { L"config\\keys\\keyRotateRight", L"Rotate video 90\x00B0 in clockwise direction", L"Ctrl+Alt+Shift+Right" },
            { L"config\\keys\\keyRotateLeft", L"Rotate video 90\x00B0 in counterclockwise direction", L"Ctrl+Alt+Shift+Left" },
            { L"config\\keys\\key3dlut", L"3dlut - toggle on/off", L"Ctrl+Shift+3" },
            { L"config\\keys\\key3dlutSplitScreen", L"3dlut split screen - toggle on/off", L"Ctrl+Alt+Shift+3" },
            { L"config\\keys\\keyRawScreenshot", L"Take raw screenshot", L"Ctrl+Alt+Shift+Print" },
        };
        for (const auto& k : shortcuts) {
            add(k.id ? MvText(MvKind::Key, MvKeys, k.id, k.label, k.normal) : MvHead(MvKeys, k.label));
        }
        return defs;
    }

    // The text to store for a picked value. For a family: unchanged if madVR's value is in it, else the one it starts with.
    CStringW MvWriteValue(const CStringW& raw, LPCWSTR value)
    {
        const LPCWSTR family = wcschr(value, L'~');
        return !family ? CStringW(value) : MvIsValue(raw, value) ? raw : CStringW(family + 1);
    }

    // madVR's own default of each setting on the pages above (stored form), nullptr if unknown. As a madVR
    // without any settings reports them; the same in the 0.92.17 release and test build 210.
    LPCWSTR MadVrDefault(LPCWSTR id)
    {
        static const std::map<std::wstring, LPCWSTR> defaults = {
            { L"screenConfig\\mask", L"false" }, { L"screenConfig\\maskLeft", L"0" }, { L"screenConfig\\maskTop", L"0" },
            { L"screenConfig\\maskRight", L"0" }, { L"screenConfig\\maskBottom", L"0" }, { L"screenConfig\\moveOsd", L"false" },
            { L"screenConfig\\anamorphLens", L"false" }, { L"screenConfig\\anamorphStretch", L"4 / 3" },
            { L"screenConfig\\setLensMem", L"false" }, { L"screenConfig\\lensMemNum", L"0" },
            { L"hdr\\hdrMode", L"auto" }, { L"hdr\\sendHdrMetadata", L"true" }, { L"hdr\\hdrNits", L"200" },
            { L"hdr\\hdrToneMapCurve", L"1" }, { L"hdr\\hdrToneMapCustomCurveNits", L"200" },
            { L"hdr\\hdrToneMapCustomCurveDiffuseWhite", L"100" }, { L"hdr\\hdrMeasureFrameNits", L"false" },
            { L"hdr\\hdrDesatControl", L"10" }, { L"hdr\\hdrLimitGamutBool", L"true" }, { L"hdr\\bakedInDesat", L"5" },
            { L"hdr\\highlightSat", L"4" }, { L"hdr\\hdrHueShift", L"1" }, { L"hdr\\hdrHighlightRecovery", L"0" },
            { L"hdr\\hdrHighlightRecoveryStrength", L"100" }, { L"hdr\\hdrContrastRecovery", L"6" },
            { L"hdr\\hdrShadowRecovery", L"1" }, { L"hdr\\applyDynamicClipping", L"false" },
            { L"hdr\\dynamicRangeRecoveryStrength", L"100" }, { L"hdr\\clip4000", L"false" }, { L"hdr\\useStim", L"false" },
            { L"hdr\\hdrOutputHdr", L"false" }, { L"hdr\\noSceneChange", L"false" }, { L"hdr\\nscPercent", L"20" },
            { L"hdr\\nscNits", L"5" }, { L"hdr\\M2Low2New", L"10" }, { L"hdr\\M1High", L"750" },
            { L"hdr\\M1Thresh2New", L"102" }, { L"hdr\\M2Thresh2New", L"72" }, { L"hdr\\adjSceneCutApl", L"false" },
            { L"hdr\\limitContrastRecovery", L"true" }, { L"hdr\\limitContrastRecoveryMin", L"0" },
            { L"hdr\\limitContrastRecoveryMax", L"100" }, { L"hdr\\hstmNoBrighten", L"true" }, { L"hdr\\hstmNoDarken", L"true" },
            { L"hdr\\flickerProtect", L"false" }, { L"hdr\\flickerProtectMs", L"500" }, { L"hdr\\dynShadowBoost", L"true" },
            { L"hdr\\dynShadowBoostPercent", L"10" }, { L"hdr\\dynShadowBoostNits", L"1" }, { L"hdr\\tmCurve", L"0" },
            { L"hdr\\tmCurvePunch", L"0" }, { L"hdr\\useCustomTmCurves", L"false" }, { L"hdr\\dif0speed2", L"0" },
            { L"hdr\\dif20speed2", L"20" }, { L"hdr\\dif50speed2", L"50" }, { L"hdr\\dif100speed2", L"100" },
            { L"hdr\\dif200speed2", L"200" }, { L"hdr\\dif400speed2", L"400" }, { L"hdr\\dif800speed2", L"800" },
            { L"hdr\\flickerRiskMul", L"1" }, { L"hdr\\applyTargetNitsSelection", L"true" }, { L"hdr\\dynamicTuning", L"50" },
            { L"hdr\\dontAddPeakNits", L"false" }, { L"hdr\\disableAvgH", L"false" }, { L"hdr\\avgHFactor", L"200" },
            { L"hdr\\noComprLimit", L"100" }, { L"hdr\\fallHighlight", L"0" }, { L"hdr\\fallDetail", L"0" },
            { L"hdr\\skyStrength", L"0" }, { L"hdr\\maxSkyWidth", L"20" }, { L"hdr\\minSky", L"15" }, { L"hdr\\maxSky", L"30" },
            { L"calibration\\calibrate", L"disable calibration controls for this display" },
            { L"calibration\\disableGpuGammaRamps", L"false" }, { L"calibration\\displayPrimaries", L"BT.709 (HD)" },
            { L"calibration\\displayGammaCurve", L"pure power curve" }, { L"calibration\\displayGammaValue", L"2.20" },
            { L"calibration\\report2020", L"false" }, { L"properties\\levels", L"PC Levels" }, { L"properties\\black10", L"0" },
            { L"properties\\white10", L"1020" }, { L"properties\\displayBitdepth", L"0" }, { L"properties\\3dFormat", L"auto" },
            { L"properties\\swapEyes", L"false" }, { L"scalingParent\\upRefine\\upRefSharpenEdges", L"false" },
            { L"scalingParent\\upRefine\\upRefSharpenEdgesStrength", L"10" },
            { L"scalingParent\\upRefine\\upRefCrispenEdges", L"false" },
            { L"scalingParent\\upRefine\\upRefCrispenEdgesStrength", L"10" },
            { L"scalingParent\\upRefine\\upRefCrispenEdgesLL", L"false" },
            { L"scalingParent\\upRefine\\upRefThinEdges", L"false" },
            { L"scalingParent\\upRefine\\upRefThinEdgesStrength", L"10" },
            { L"scalingParent\\upRefine\\upRefEnhanceDetail", L"false" },
            { L"scalingParent\\upRefine\\upRefEnhanceDetailStrength", L"10" },
            { L"scalingParent\\upRefine\\upRefLumaSharpen", L"false" },
            { L"scalingParent\\upRefine\\upRefLumaSharpenStrength", L"65" },
            { L"scalingParent\\upRefine\\upRefAdaptiveSharpen", L"false" },
            { L"scalingParent\\upRefine\\upRefAdaptiveSharpenStrength", L"5" },
            { L"scalingParent\\upRefine\\upRefAdaptiveSharpenLinear", L"true" },
            { L"scalingParent\\upRefine\\upRefSharpenAB", L"false" },
            { L"scalingParent\\upRefine\\upRefSharpenABStrength", L"100" },
            { L"scalingParent\\upRefine\\upRefSharpenAR", L"true" }, { L"scalingParent\\upRefine\\upRefSoftenEdges", L"false" },
            { L"scalingParent\\upRefine\\upRefSoftenEdgesStrength", L"2" },
            { L"scalingParent\\upRefine\\upRefAddGrain", L"false" }, { L"scalingParent\\upRefine\\upRefAddGrainStrength", L"2" },
            { L"scalingParent\\upRefine\\superRes", L"false" }, { L"scalingParent\\upRefine\\superResStrength", L"3" },
            { L"scalingParent\\upRefine\\superResLinear", L"false" }, { L"scalingParent\\upRefine\\superResAB", L"false" },
            { L"scalingParent\\upRefine\\superResABStrength", L"100" }, { L"scalingParent\\upRefine\\superResAR", L"false" },
            { L"scalingParent\\upRefine\\refineOnce", L"false" }, { L"processing\\enhancements\\sharpenEdges", L"false" },
            { L"processing\\enhancements\\sharpenEdgesStrength", L"10" },
            { L"processing\\enhancements\\crispenEdges", L"false" },
            { L"processing\\enhancements\\crispenEdgesStrength", L"10" },
            { L"processing\\enhancements\\crispenEdgesLL", L"false" }, { L"processing\\enhancements\\thinEdges", L"false" },
            { L"processing\\enhancements\\thinEdgesStrength", L"10" }, { L"processing\\enhancements\\enhanceDetail", L"false" },
            { L"processing\\enhancements\\enhanceDetailStrength", L"10" },
            { L"processing\\enhancements\\lumaSharpen", L"false" }, { L"processing\\enhancements\\lumaSharpenStrength", L"65" },
            { L"processing\\enhancements\\adaptiveSharpen", L"false" },
            { L"processing\\enhancements\\adaptiveSharpenStrength", L"5" },
            { L"processing\\enhancements\\adaptiveSharpenLinear", L"true" }, { L"processing\\enhancements\\sharpenAB", L"true" },
            { L"processing\\enhancements\\sharpenABStrength", L"100" }, { L"processing\\enhancements\\sharpenAR", L"true" },
            { L"processing\\zoomControl\\moveSubs", L"true" }, { L"processing\\zoomControl\\moveSubsUp", L"0" },
            { L"processing\\zoomControl\\noSmallScaling", L"true" }, { L"processing\\zoomControl\\noSmallScalingValue", L"2" },
            { L"processing\\zoomControl\\detectBars", L"false" }, { L"processing\\zoomControl\\cropBars", L"false" },
            { L"processing\\zoomControl\\cropSmallBars", L"false" }, { L"processing\\zoomControl\\reduceBigBars", L"false" },
            { L"processing\\zoomControl\\reduceBigBarsValue", L"25" }, { L"processing\\zoomControl\\dontCropSubs", L"false" },
            { L"processing\\zoomControl\\dontCropSubsValue", L"0" }, { L"processing\\zoomControl\\shiftImage", L"false" },
            { L"processing\\zoomControl\\shiftImageUp", L"1" }, { L"processing\\zoomControl\\cleanBarsBorders", L"false" },
            { L"processing\\zoomControl\\cleanBarsBordersValue", L"1" }, { L"processing\\zoomControl\\cleanImageBorders", L"false" },
            { L"processing\\zoomControl\\cleanImageBordersValue", L"1" }, { L"processing\\zoomControl\\arChange", L"false" },
            { L"processing\\zoomControl\\arChangeValue", L"0" }, { L"processing\\zoomControl\\quickArChange", L"false" },
            { L"processing\\zoomControl\\quickArChangeZoom", L"false" }, { L"processing\\zoomControl\\quickArChangeZoomValue", L"0" },
            { L"processing\\zoomControl\\quickArChangeDelayValue", L"2" }, { L"processing\\zoomControl\\reportBars", L"false" },
            { L"processing\\zoomControl\\reportBarsValue", L"2" },
            { L"rendering\\basicRendering\\delayPlaybackStart2", L"false" }, { L"rendering\\basicRendering\\delaySeek", L"false" },
            { L"rendering\\basicRendering\\enableOverlay", L"false" }, { L"rendering\\basicRendering\\enableExclusive", L"false" },
            { L"rendering\\basicRendering\\disableAero", L"false" },
            { L"rendering\\basicRendering\\disableAeroCfg", L"while media player is in fullscreen mode" },
            { L"rendering\\basicRendering\\useD3d11", L"true" }, { L"rendering\\basicRendering\\d3d11noDelay", L"true" },
            { L"rendering\\basicRendering\\separateDevice", L"false" }, { L"rendering\\basicRendering\\dxvaDevice", L"false" },
            { L"rendering\\basicRendering\\cpuQueueSize", L"16" }, { L"rendering\\basicRendering\\gpuQueueSize", L"8" },
            { L"rendering\\windowedTweaks\\oldWindowedPath", L"false" }, { L"rendering\\windowedTweaks\\preRenderFramesWindowed", L"8" },
            { L"rendering\\windowedTweaks\\backbufferCount", L"3" }, { L"rendering\\windowedTweaks\\flushAfterRenderSteps", L"flush" },
            { L"rendering\\windowedTweaks\\flushAfterLastStep", L"flush & wait (sleep)" },
            { L"rendering\\windowedTweaks\\flushAfterBackbuffer", L"don't flush" }, { L"rendering\\windowedTweaks\\flushAfterPresent", L"don't flush" },
            { L"rendering\\exclusiveSettings\\enableSeekbar", L"true" }, { L"rendering\\exclusiveSettings\\exclusiveDelay", L"true" },
            { L"rendering\\exclusiveSettings\\oldExclusivePath", L"false" }, { L"rendering\\exclusiveSettings\\preRenderFrames", L"8" },
            { L"rendering\\exclusiveSettings\\backbufferCountExcl", L"3" }, { L"rendering\\exclusiveSettings\\flushAfterRenderStepsExcl", L"flush" },
            { L"rendering\\exclusiveSettings\\flushAfterLastStepExcl", L"flush & wait (sleep)" },
            { L"rendering\\exclusiveSettings\\flushAfterBackbufferExcl", L"don't flush" }, { L"rendering\\exclusiveSettings\\flushAfterPresentExcl", L"don't flush" },
            { L"rendering\\3dSettings\\3d", L"true" }, { L"rendering\\3dSettings\\play2dAction", L"false" }, { L"rendering\\3dSettings\\play2dEnable", L"0" },
            { L"rendering\\3dSettings\\play3dAction", L"false" }, { L"rendering\\3dSettings\\play3dEnable", L"1" }, { L"rendering\\3dSettings\\restore3d", L"false" },
            { L"rendering\\screenshots\\customScreenshotZoom", L"false" }, { L"rendering\\screenshots\\screenshotZoom", L"100" },
            { L"rendering\\screenshots\\screenshotHqScaling", L"true" }, { L"rendering\\screenshots\\screenshotLumaUpAlgo", L"NguStandardGrain" },
            { L"rendering\\screenshots\\dontScreenshotOsd", L"true" }, { L"rendering\\screenshots\\dontScreenshotCalibration", L"true" },
            { L"rendering\\screenshots\\dontScreenshotSubtitles", L"false" }, { L"rendering\\screenshots\\dontScreenshotArtifactRemoval", L"false" },
            { L"rendering\\screenshots\\dontScreenshotEnhancements", L"false" }, { L"rendering\\screenshots\\dontScreenshotUpRefinements", L"false" },
            { L"rendering\\screenshots\\dontScreenshotShaders", L"false" },
            { L"displayModes\\enableDisplayModeChanger", L"true" },
            { L"config\\folders\\ignoreMeasureFiles", L"false" }, { L"config\\keys\\keysOnlyIfFocused", L"true" },
            { L"rendering\\tradeQuality\\fastSubtitles", L"true" },
            { L"rendering\\tradeQuality\\dxvaChromaWhenDecode", L"true" },
            { L"rendering\\tradeQuality\\dxvaChromaWhenDeint", L"true" },
            { L"rendering\\tradeQuality\\gammaDithering", L"true" }, { L"rendering\\tradeQuality\\noGradientAngles", L"true" },
            { L"rendering\\tradeQuality\\dontRerenderFades", L"true" }, { L"rendering\\tradeQuality\\downscalePath", L"true" },
            { L"rendering\\tradeQuality\\dumbToneMapping", L"true" }, { L"rendering\\tradeQuality\\fastRepair", L"true" },
            { L"rendering\\tradeQuality\\staticHdr", L"false" }, { L"rendering\\tradeQuality\\mayLoseBtb", L"false" },
            { L"rendering\\tradeQuality\\gammaBlending", L"false" }, { L"rendering\\tradeQuality\\10bitChroma", L"false" },
            { L"rendering\\tradeQuality\\10bitLuma", L"false" }, { L"rendering\\tradeQuality\\customShadersTv", L"false" },
            { L"rendering\\tradeQuality\\customShaders16f", L"true" },
            { L"rendering\\tradeQuality\\halfDxvaDeintFramerate", L"false" },
            { L"rendering\\tradeQuality\\dxvaTrustMatrix", L"false" },
            { L"displayModes\\changeDisplayModeOnPlay", L"1" },
            { L"displayModes\\restoreDisplayMode", L"true" },
            { L"displayModes\\restoreDisplayModeOnClose", L"1" },
            { L"displayModes\\slowdown", L"false" },
            { L"displayModes\\hackD3d", L"false" },
            { L"properties\\pauseLensMem", L"false" },
            { L"properties\\resumeLensMem", L"false" },
            { L"hdr\\customGamut", L"false" },
            { L"hdr\\customGamutRx", L"680000" },
            { L"hdr\\customGamutRy", L"320000" },
            { L"hdr\\customGamutGx", L"265000" },
            { L"hdr\\customGamutGy", L"690000" },
            { L"hdr\\customGamutBx", L"150000" },
            { L"hdr\\customGamutBy", L"60000" },
            { L"colorGamma\\brightness", L"0" },
            { L"colorGamma\\contrast", L"0" },
            { L"colorGamma\\currentGammaCurve", L"pure power curve" },
            { L"colorGamma\\currentGammaValue", L"2.20" },
            { L"colorGamma\\enableGammaProcessing", L"false" },
            { L"colorGamma\\hue", L"0" },
            { L"colorGamma\\saturation", L"0" },
            { L"processing\\artifactRemoval\\debandActive", L"false" },
            { L"processing\\artifactRemoval\\debandFadeLevel", L"2" },
            { L"processing\\artifactRemoval\\debandLevel", L"0" },
            { L"processing\\artifactRemoval\\deblockChromaActive", L"false" },
            { L"processing\\artifactRemoval\\deblockLumaActive", L"false" },
            { L"processing\\artifactRemoval\\deblockQuality", L"med" },
            { L"processing\\artifactRemoval\\deblockStrength", L"1" },
            { L"processing\\artifactRemoval\\deblockWhenFree", L"false" },
            { L"processing\\artifactRemoval\\denoiseChromaActive", L"false" },
            { L"processing\\artifactRemoval\\denoiseLumaActive", L"false" },
            { L"processing\\artifactRemoval\\denoiseStrength", L"1" },
            { L"processing\\artifactRemoval\\deringActive", L"false" },
            { L"processing\\artifactRemoval\\deringFull", L"false" },
            { L"processing\\deinterlacing\\autoActivateDeinterlacing", L"true" },
            { L"processing\\deinterlacing\\contentType", L"auto" },
            { L"processing\\deinterlacing\\ifInDoubtDeinterlace", L"0" },
            { L"processing\\deinterlacing\\scanPartialFrame", L"true" },
            { L"rendering\\dithering\\coloredDither", L"true" },
            { L"rendering\\dithering\\ditheringAlgo", L"ordered" },
            { L"rendering\\dithering\\dontDither", L"false" },
            { L"rendering\\dithering\\dynamicDither", L"true" },
            { L"scalingParent\\chromaUp\\chromaAntiRinging", L"false" },
            { L"scalingParent\\chromaUp\\chromaUp", L"Bicubic60" },
            { L"scalingParent\\chromaUp\\superChromaRes", L"false" },
            { L"scalingParent\\chromaUp\\superChromaResStrength", L"3" },
            { L"scalingParent\\lumaDown\\lumaDown", L"Bicubic150" },
            { L"scalingParent\\lumaDown\\lumaDownAntiRinging", L"false" },
            { L"scalingParent\\lumaDown\\lumaDownAntiRingingSoft", L"0" },
            { L"scalingParent\\lumaDown\\lumaDownLinear", L"false" },
            { L"scalingParent\\lumaDown\\ssimAB", L"false" },
            { L"scalingParent\\lumaDown\\ssimABStrength", L"100" },
            { L"scalingParent\\lumaUp\\lumaUp", L"Lanczos3" },
            { L"scalingParent\\lumaUp\\lumaUpAntiRinging", L"false" },
            { L"scalingParent\\lumaUp\\lumaUpNguChromaQuality", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpNguDoubleActivate", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpNguDownscaleAlgo", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpNguLumaDoubleQuality", L"med" },
            { L"scalingParent\\lumaUp\\lumaUpNguLumaQuadQuality", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpNguQuadActivate", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpNguUpscaleAlgo", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpSigmoidal", L"false" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrDoubleActivate", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrDoubleAlgo", L"100" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrDownscaleAlgo", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrQuadActivate", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrQuadAlgo", L"auto" },
            { L"scalingParent\\lumaUp\\lumaUpSuperXbrUpscaleAlgo", L"auto" },
        };
        const auto it = defaults.find(id);
        return it != defaults.end() ? it->second : nullptr;
    }

    // A madVR setting's path with the active profile in it. A page in a profile group (madVR's "create profile group") only answers
    // to paths that name a profile: devices\<id>\ProfileRoot{screenConfig}\Profile2{screenConfig}\screenConfig\anamorphLens, not
    // devices\<id>\screenConfig\anamorphLens. Each folder of the path that isn't there is looked for in a profile group listing it,
    // and the profile madVR has active now is put in. `profile` gets that profile's name (the last one, if several).
    // `edit`: the group and profile whose values a page shows instead of the active profile's (the Profiles page)
    struct MadVrEditProfile { CStringW group /* its folder and name */, profile; };
    int g_madVrFolders = 0; // counts up when groups or profiles were changed here: what is kept below is out of date
    CStringW MadVrResolve(IUnknown* madVr, const CStringW& path, CStringW* profile = nullptr, const MadVrEditProfile* edit = nullptr)
    {
        CComQIPtr<IMadVRSettings2> s(madVr);
        if (!s || path.Find(L'\\') < 0) {
            return path;
        }
        struct Folder { CStringW id, name, type; };
        // the folders of a path, kept for a moment: a page asks for many settings in a row
        static std::map<CStringW, std::pair<ULONGLONG, std::vector<Folder>>> cache;
        static int kept = 0;
        if (kept != g_madVrFolders) {
            kept = g_madVrFolders;
            cache.clear();
        }
        const ULONGLONG now = GetTickCount64();
        auto folders = [&](const CStringW& at) -> const std::vector<Folder>& {
            auto& entry = cache[at];
            if (entry.first == 0 || now - entry.first > 2000) {
                entry.second.clear();
                for (int i = 0;; i++) {
                    wchar_t id[256], name[256], type[64];
                    int a = _countof(id), b = _countof(name), c = _countof(type);
                    if (!s->SettingsEnumFolders(at, i, id, name, type, &a, &b, &c)) {
                        break;
                    }
                    entry.second.push_back({ id, name, type });
                }
                entry.first = now;
            }
            return entry.second;
        };
        std::vector<CStringW> parts;
        int pos = 0;
        for (CStringW part = path.Tokenize(L"\\", pos); pos >= 0; part = path.Tokenize(L"\\", pos)) {
            parts.push_back(part);
        }
        if (parts.size() > 2 && parts[0] == L"config" && folders(parts[0]).empty()) {
            parts.erase(parts.begin()); // the 0.92.17 release: keys\... instead of the test builds' config\keys\...
        }
        CStringW at = parts[0];
        for (size_t i = 1; i + 1 < parts.size(); i++) {
            const auto& here = folders(at);
            const bool plain = std::any_of(here.begin(), here.end(), [&](const Folder& f) { return f.id.CompareNoCase(parts[i]) == 0; });
            if (!plain) {
                for (const Folder& group : here) {
                    // "ProfileRoot{screenConfig}", "ProfileRoot{lumaUp+lumaDown}": the pages the group holds
                    const int open = group.id.Find(L'{'), close = group.id.ReverseFind(L'}');
                    if (group.type.CompareNoCase(L"profileRoot") != 0 || open < 0 || close < open) {
                        continue;
                    }
                    const CStringW pages = L"+" + group.id.Mid(open + 1, close - open - 1) + L"+";
                    if (pages.Find(L"+" + parts[i] + L"+") < 0) {
                        continue;
                    }
                    const auto& profiles = folders(at + L"\\" + group.id);
                    const Folder* use = nullptr;
                    CStringW asked; // perf log: what madVR said about each profile
                    for (const Folder& p : profiles) {
                        const bool edited = edit && edit->group == at + L"\\" + group.name;
                        const BOOL active = p.type.CompareNoCase(L"profile") == 0 &&
                                            (edited ? p.name == edit->profile : !!s->SettingsIsProfileActive(at + L"\\" + group.name, p.name));
                        asked += p.name + (active ? L"=active " : L"=no ");
                        if (active && !use) {
                            use = &p;
                        }
                    }
                    if (g_perfOn) {
                        static CStringW last;
                        const CStringW line = at + L"\\" + group.name + L": " + asked + L"auto=" + (s->SettingsIsProfileAutoselected(at + L"\\" + group.name) ? L"1" : L"0");
                        if (line != last) {
                            last = line;
                            wchar_t logPath[MAX_PATH];
                            GetTempPathW(MAX_PATH, logPath);
                            wcscat_s(logPath, L"mpc-hc-tv-perf.log");
                            FILE* fp = nullptr;
                            if (_wfopen_s(&fp, logPath, L"a") == 0 && fp) {
                                fprintf(fp, "%llu madVR profile %s\n", GetTickCount64(), CW2A(line, CP_UTF8).m_psz);
                                fclose(fp);
                            }
                        }
                    }
                    if (!use && !profiles.empty()) {
                        use = &profiles.front(); // none reported active: the first
                    }
                    if (use) {
                        at += L"\\" + group.id + L"\\" + use->id;
                        if (profile) {
                            *profile = use->name;
                        }
                    }
                    break;
                }
            }
            at += L"\\" + parts[i];
        }
        return at + L"\\" + parts.back();
    }

    // How many of madVR's "trade quality for performance" options are on (-1: unknown)
    int MadVrTradeQualityCount(IUnknown* madVr)
    {
        CComQIPtr<IMadVRSettings> s(madVr);
        if (!s) {
            return -1;
        }
        int on = 0;
        for (const auto& d : MadVrDefs()) {
            BOOL b = FALSE;
            if (d.sub == MvTradeQuality && d.kind == MvKind::Bool && s->SettingsGetBoolean(MadVrResolve(madVr, d.id), &b) && b) {
                on++;
            }
        }
        return on;
    }

    // The folder of madVR's settings a page belongs to ("scalingParent", "lumaUp"); per-display pages: under the display's own
    // folder ("", "hdr"). From the page's first setting.
    bool MadVrSubFolder(int sub, CStringW& at, CStringW& page)
    {
        for (const auto& d : MadVrDefs()) {
            if (d.sub == sub && d.kind != MvKind::Heading) {
                int pos = 0;
                const CStringW id(d.id);
                at = d.device ? CStringW() : id.Tokenize(L"\\", pos);
                page = id.Tokenize(L"\\", pos);
                return true;
            }
        }
        return false;
    }

    LPCWSTR MadVrSubHelp(int sub)
    {
        switch (sub) {
            case MvHdr: return L"How HDR video is shown: tone mapping, or passed to the display";
            case MvCalibration: return L"What the display is calibrated to, so the colors come out right";
            case MvProperties: return L"What the display is: levels, bitdepth, 3D, projector control";
            case MvSmoothMotion: return L"Blends frames when the refresh rate doesn't fit the film";
            case MvUpRefine: return L"Sharpens the picture after it was enlarged";
            case MvEnhance: return L"Sharpens the picture at its original size, before scaling";
            case MvZoom: return L"Black bars: detect, crop or zoom them away";
            case MvScreen: return L"Masked screens, anamorphic lenses and lens memories";
            case MvDeint: return L"For interlaced video, such as TV recordings and DVDs";
            case MvArtifacts: return L"Repairs flaws of the video: banding, ringing, compression, noise";
            case MvChroma: return L"How the color part, stored at a lower resolution, is enlarged";
            case MvLumaUp: return L"How the picture is enlarged when it is smaller than the screen";
            case MvLumaDown: return L"How the picture is made smaller when it is bigger than the screen";
            case MvDither: return L"Hides rounding errors, so gradients stay smooth";
            case MvColorGamma: return L"Brightness, contrast, saturation, hue and gamma for this display";
            case MvModes: return L"Whether the display's refresh rate follows the film, and which modes madVR may use";
            case MvTradeQuality: return L"Saves GPU power where it is hardest to see";
            case MvGeneral: return L"How madVR draws on the screen, and how many frames it keeps ready";
            case MvWindowed: return L"Used in a window, and in fullscreen while exclusive mode is off";
            case MvExclusive: return L"Used in fullscreen when automatic exclusive mode is on (General settings)";
            case MvStereo: return L"3D films, and Windows' own stereo 3D setting";
            case MvScreenshots: return L"What screenshots taken with madVR look like";
            case MvFiles: return L"madVR's measurement files, made for HDR tone mapping";
            case MvKeys: return L"Keys for madVR's own actions";
            default: return L"";
        }
    }

    LPCWSTR MadVrSubTitle(int sub)
    {
        switch (sub) {
            case MvHdr: return L"madVR  HDR";
            case MvCalibration: return L"madVR  Calibration";
            case MvProperties: return L"madVR  Properties";
            case MvSmoothMotion: return L"madVR  Smooth motion";
            case MvUpRefine: return L"madVR  Upscaling refinement";
            case MvEnhance: return L"madVR  Image enhancements";
            case MvZoom: return L"madVR  Zoom control";
            case MvScreen: return L"madVR  Screen config";
            case MvDeint: return L"madVR  Deinterlacing";
            case MvArtifacts: return L"madVR  Artifact removal";
            case MvChroma: return L"madVR  Chroma upscaling";
            case MvLumaUp: return L"madVR  Image upscaling";
            case MvLumaDown: return L"madVR  Image downscaling";
            case MvDither: return L"madVR  Dithering";
            case MvColorGamma: return L"madVR  Color & gamma";
            case MvModes: return L"madVR  Display modes";
            case MvTradeQuality: return L"madVR  Trade quality for performance";
            case MvGeneral: return L"madVR  General settings";
            case MvWindowed: return L"madVR  Windowed mode";
            case MvExclusive: return L"madVR  Exclusive mode";
            case MvStereo: return L"madVR  Stereo 3d";
            case MvScreenshots: return L"madVR  Screenshots";
            case MvFiles: return L"madVR  Files & folders";
            case MvKeys: return L"madVR  Keyboard shortcuts";
            default: return L"madVR settings";
        }
    }
    // EDID (base block) and friendly name of the monitor showing `hWnd`
    bool MonitorEdidForWindow(HWND hWnd, std::vector<BYTE>& edid, CStringW& friendlyName)
    {
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            return false;
        }
        UINT32 nPaths = 0, nModes = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &nPaths, &nModes) != ERROR_SUCCESS) {
            return false;
        }
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(nPaths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nModes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &nPaths, paths.data(), &nModes, modes.data(), nullptr) != ERROR_SUCCESS) {
            return false;
        }
        for (UINT32 i = 0; i < nPaths; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
            src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            src.header.size = sizeof(src);
            src.header.adapterId = paths[i].sourceInfo.adapterId;
            src.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS || _wcsicmp(src.viewGdiDeviceName, mi.szDevice) != 0) {
                continue;
            }
            DISPLAYCONFIG_TARGET_DEVICE_NAME tgt = {};
            tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            tgt.header.size = sizeof(tgt);
            tgt.header.adapterId = paths[i].targetInfo.adapterId;
            tgt.header.id = paths[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS) {
                continue;
            }
            friendlyName = tgt.monitorFriendlyDeviceName;
            // "\\?\DISPLAY#ACR0730#5&546ba11&0&UID4352#{guid}" -> Enum\DISPLAY\ACR0730\5&546ba11&0&UID4352
            CStringW devPath = tgt.monitorDevicePath;
            int pos = 0;
            CStringW part, hwid, inst;
            for (int n = 0; !(part = devPath.Tokenize(L"#", pos)).IsEmpty(); n++) {
                if (n == 1) {
                    hwid = part;
                } else if (n == 2) {
                    inst = part;
                }
            }
            if (hwid.IsEmpty() || inst.IsEmpty()) {
                return !friendlyName.IsEmpty();
            }
            CStringW key;
            key.Format(L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY\\%s\\%s\\Device Parameters", hwid.GetString(), inst.GetString());
            BYTE buf[1024];
            DWORD size = sizeof(buf);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"EDID", RRF_RT_REG_BINARY, nullptr, buf, &size) == ERROR_SUCCESS && size >= 128) {
                edid.assign(buf, buf + size);
            }
            return true;
        }
        return false;
    }
}

// Debug aid: with MPCHC_TV_MADVR_DUMP=<file>, the madVR panel writes madVR's whole settings tree
// (folders and values: path, id, name, type, current value) to that file once. Read only.
namespace
{
    void DumpMadVrFolder(IMadVRSettings2* s, const CStringW& path, FILE* f, int depth)
    {
        if (depth > 8) {
            return;
        }
        for (int i = 0;; i++) {
            wchar_t id[256], name[512], type[64];
            int a = _countof(id), b = _countof(name), c = _countof(type);
            if (!s->SettingsEnumValues(path, i, id, name, type, &a, &b, &c)) {
                break;
            }
            const CStringW full = path.IsEmpty() ? CStringW(id) : path + L"\\" + id;
            CStringW value;
            BOOL bv = FALSE;
            int iv = 0;
            wchar_t sv[1024] = {};
            int svLen = _countof(sv);
            if (_wcsicmp(type, L"boolean") == 0 && s->SettingsGetBoolean(full, &bv)) {
                value = bv ? L"true" : L"false";
            } else if (_wcsicmp(type, L"integer") == 0 && s->SettingsGetInteger(full, &iv)) {
                value.Format(L"%d", iv);
            } else if (s->SettingsGetString(full, sv, &svLen)) {
                value = sv;
            }
            fwprintf(f, L"V | %s | %s | %s | %s\n", full.GetString(), name, type, value.GetString());
        }
        for (int i = 0;; i++) {
            wchar_t id[256], name[512], type[64];
            int a = _countof(id), b = _countof(name), c = _countof(type);
            if (!s->SettingsEnumFolders(path, i, id, name, type, &a, &b, &c)) {
                break;
            }
            const CStringW full = path.IsEmpty() ? CStringW(id) : path + L"\\" + id;
            fwprintf(f, L"F | %s | %s | %s\n", full.GetString(), name, type);
            DumpMadVrFolder(s, full, f, depth + 1);
        }
    }
}

static void MaybeDumpMadVrSettings(IUnknown* madVr)
{
    static bool done = false;
    wchar_t file[MAX_PATH] = {};
    if (done || !madVr || GetEnvironmentVariableW(L"MPCHC_TV_MADVR_DUMP", file, MAX_PATH) == 0) {
        return;
    }
    CComQIPtr<IMadVRSettings2> s(madVr);
    FILE* f = nullptr;
    if (s && _wfopen_s(&f, file, L"w, ccs=UTF-8") == 0 && f) {
        // the root's name isn't documented: try the usual ways, then the known top folders
        for (LPCWSTR root : { L"", L"\\" }) {
            fwprintf(f, L"# root \"%s\"\n", root);
            DumpMadVrFolder(s, root, f, 0);
        }
        for (LPCWSTR top : { L"rendering", L"processing", L"scalingParent", L"scaling", L"devices", L"settings", L"general" }) {
            fwprintf(f, L"# folder %s\n", top);
            DumpMadVrFolder(s, top, f, 0);
        }
        fclose(f);
        done = true;
    }
}

// madVR's folder for the display device in use ("devices\<id>"), empty if not found.
CStringW CTvMenu::MadVrActiveDevice(CStringW* deviceName)
{
    MaybeDumpMadVrSettings(m_pMadVr);
    CComQIPtr<IMadVRSettings2> s(m_pMadVr); // same madVR filter object
    if (!s || !m_pMainFrame || !m_pMainFrame->m_pVideoWnd) {
        return L"";
    }
    std::vector<BYTE> edid;
    CStringW friendly;
    MonitorEdidForWindow(m_pMainFrame->m_pVideoWnd->m_hWnd, edid, friendly);

    // Only a single, unambiguous match counts (e.g. two identical monitors with no serial in
    // their EDID would both match): otherwise nothing is changed and the reason is shown.
    CStringW byEdid, byEdidLabel, byName, byNameLabel;
    int edidMatches = 0, nameMatches = 0;
    for (int i = 0;; i++) {
        wchar_t id[128], name[256], type[64];
        int idLen = _countof(id), nameLen = _countof(name), typeLen = _countof(type);
        if (!s->SettingsEnumFolders(L"devices", i, id, name, type, &idLen, &nameLen, &typeLen)) {
            break;
        }
        CStringW dev;
        dev.Format(L"devices\\%s", id);
        // the device's identification folder (type "id") holds its EDID
        for (int j = 0; !edid.empty(); j++) {
            wchar_t sid[128], sname[256], stype[64];
            int a = _countof(sid), b = _countof(sname), c = _countof(stype);
            if (!s->SettingsEnumFolders(dev, j, sid, sname, stype, &a, &b, &c)) {
                break;
            }
            if (_wcsicmp(stype, L"id") != 0) {
                continue;
            }
            LPVOID bin = nullptr;
            int size = 0;
            const CStringW path = dev + L"\\" + sid + L"\\edid";
            if (s->SettingsGetBinary(path, &bin, &size) && bin) {
                // as much as both have (at least the 128-byte base block: maker, model, serial)
                const size_t n = std::min(static_cast<size_t>(std::max(size, 0)), edid.size());
                const bool match = n >= 128 && memcmp(bin, edid.data(), n) == 0;
                LocalFree(bin);
                if (match) {
                    if (edidMatches++ == 0) {
                        byEdid = dev;
                        byEdidLabel = name;
                    }
                    break;
                }
            }
        }
        if (!friendly.IsEmpty() && friendly.CompareNoCase(name) == 0) {
            if (nameMatches++ == 0) {
                byName = dev;
                byNameLabel = name;
            }
        }
    }
    m_strMadVrProblem.Empty();
    if (edidMatches == 1) {
        if (deviceName) {
            *deviceName = byEdidLabel;
        }
        return byEdid;
    }
    if (edidMatches > 1) {
        m_strMadVrProblem = L"Several madVR devices match this display";
    } else if (nameMatches == 1) {
        if (deviceName) {
            *deviceName = byNameLabel; // no EDID match (e.g. none readable): the same name
        }
        return byName;
    } else {
        m_strMadVrProblem = edid.empty() ? L"Can't read this display's EDID" : L"This display isn't in madVR's devices yet";
    }
    return L"";
}

// madVR's devices (displays it knows): device folder path ("devices\\<id>") and its name
std::vector<std::pair<CStringW, CStringW>> CTvMenu::MadVrDeviceList()
{
    std::vector<std::pair<CStringW, CStringW>> list;
    CComQIPtr<IMadVRSettings2> s(m_pMadVr);
    if (!s) {
        return list;
    }
    for (int i = 0;; i++) {
        wchar_t id[128], name[256], type[64];
        int idLen = _countof(id), nameLen = _countof(name), typeLen = _countof(type);
        if (!s->SettingsEnumFolders(L"devices", i, id, name, type, &idLen, &nameLen, &typeLen)) {
            break;
        }
        CStringW dev;
        dev.Format(L"devices\\%s", id);
        list.emplace_back(dev, name);
    }
    return list;
}

// Short HDR state for the Video page / madVR panel ("Tone map (pixel shaders)", "Let madVR decide", ...)
CStringW CTvMenu::MadVrHdrSummary()
{
    if (!m_pMadVr) {
        return L"";
    }
    if (m_strMadVrDevice.IsEmpty()) {
        m_strMadVrDevice = MadVrActiveDevice(&m_strMadVrDeviceName);
        m_strMadVrDeviceActive = m_strMadVrDevice;
    }
    if (m_strMadVrDevice.IsEmpty()) {
        return L"";
    }
    const auto& defs = MadVrDefs();
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        if (defs[i].kind != MvKind::Heading && defs[i].id && wcscmp(defs[i].id, L"hdr\\hdrMode") == 0) {
            const CStringW v = MadVrValueText(i);
            return v == L"Not available" ? CStringW() : v;
        }
    }
    return L"";
}

// The gamut madVR sends SDR video in, for the display in use (Info panel): its Calibration page's primaries
// when "this display is already calibrated" ("BT.2020", "DCI-P3" ...), BT.709 when calibration controls are off
// (what madVR assumes then), "" when not known (no madVR, the display not found, yCMS / 3DLUT, "something else")
CStringW CTvMenu::MadVrSdrGamut()
{
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s) {
        return L"";
    }
    static CStringW device;
    static ULONGLONG foundAt = 0;
    const ULONGLONG now = GetTickCount64();
    if (device.IsEmpty() || now - foundAt > 5000) { // the Info panel asks once a second; the display rarely changes
        device = MadVrActiveDevice(nullptr);
        foundAt = now;
    }
    if (device.IsEmpty()) {
        return L"";
    }
    wchar_t buf[256] = L"";
    int len = _countof(buf);
    if (!s->SettingsGetString(MadVrResolve(m_pMadVr, device + L"\\calibration\\calibrate"), buf, &len)) {
        return L"";
    }
    if (_wcsicmp(buf, L"disable calibration controls for this display") == 0) {
        return L"BT.709";
    }
    if (_wcsicmp(buf, L"this display is already calibrated") != 0) {
        return L""; // yCMS / an external 3DLUT: the gamut is in there
    }
    buf[0] = 0;
    len = _countof(buf);
    if (!s->SettingsGetString(MadVrResolve(m_pMadVr, device + L"\\calibration\\displayPrimaries"), buf, &len)) {
        return L"";
    }
    CStringW primaries(buf);
    const int paren = primaries.Find(L" (");
    if (paren > 0) {
        primaries = primaries.Left(paren); // "BT.2020 (UHD)" -> "BT.2020"
    }
    return (primaries.CompareNoCase(L"something else") == 0 || primaries.CompareNoCase(L"Auto") == 0) ? CStringW() : primaries;
}

// Full madVR path of a setting: below the display's device folder, or as given
CStringW CTvMenu::MadVrPath(int index)
{
    const MadVrSettingDef& d = MadVrDefs()[index];
    return MadVrEditPath(d.device ? m_strMadVrDevice + L"\\" + d.id : CStringW(d.id));
}

// The path of a setting on the madVR pages: in the active profile, or the one opened from the Profiles page
CStringW CTvMenu::MadVrEditPath(const CStringW& path, CStringW* profile)
{
    const MadVrEditProfile edit = { m_strEditGroup, m_strEditProfile };
    return MadVrResolve(m_pMadVr, path, profile, m_strEditGroup.IsEmpty() ? nullptr : &edit);
}

// Raw value as text (Choice: madVR's text; List / Int: the number; Bool: "true" / "false")
bool CTvMenu::MadVrGet(int index, CStringW& value)
{
    const auto& defs = MadVrDefs();
    if (index < 0 || index >= static_cast<int>(defs.size())) {
        return false;
    }
    const MadVrSettingDef& d = defs[index];
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s || d.kind == MvKind::Heading || (d.device && m_strMadVrDevice.IsEmpty())) {
        return false;
    }
    const CStringW path = MadVrPath(index);
    switch (d.kind) {
        case MvKind::Choice:
        case MvKind::Key:
        case MvKind::Folder: {
            wchar_t buf[512] = L"";
            int len = _countof(buf);
            if (!s->SettingsGetString(path, buf, &len)) {
                return false;
            }
            value = buf;
            return true;
        }
        case MvKind::List:
        case MvKind::Int: {
            if (d.boolList) {
                BOOL on = FALSE;
                if (!s->SettingsGetBoolean(path, &on)) {
                    return false;
                }
                value = on ? L"1" : L"0";
                return true;
            }
            int v = 0;
            if (!s->SettingsGetInteger(path, &v)) {
                return false;
            }
            value.Format(L"%d", v);
            return true;
        }
        case MvKind::Bool: {
            if (d.zeroOff) {
                int v = 0; // a number where 0 means off
                if (!s->SettingsGetInteger(path, &v)) {
                    return false;
                }
                value = v != 0 ? L"true" : L"false";
                return true;
            }
            BOOL b = FALSE;
            if (!s->SettingsGetBoolean(path, &b)) {
                return false;
            }
            value = b ? L"true" : L"false";
            return true;
        }
        default:
            return false;
    }
}

// ZeroOff settings: the value to write back when switched on again (the last one before off; else the
// list's first value). Stored as TvMode text "MadVrLastOn" = "id=value|id=value".
int CTvMenu::MadVrLastOn(int index)
{
    const auto& defs = MadVrDefs();
    const MadVrSettingDef& d = defs[std::clamp(index, 0, MadVrSettingCount() - 1)];
    int fallback = 1;
    for (const MadVrSettingDef& o : defs) {
        if (o.kind == MvKind::List && o.zeroOff && wcscmp(o.id, d.id) == 0 && !o.listValues.empty()) {
            fallback = o.listValues.front();
        }
    }
    const CStringW id = d.id;
    const CStringW all = CTvMode::GetText(_T("MadVrLastOn"));
    int pos = 0;
    for (CStringW tok = all.Tokenize(L"|", pos); pos >= 0; tok = all.Tokenize(L"|", pos)) {
        const int eq = tok.ReverseFind(L'=');
        if (eq > 0 && tok.Left(eq) == id && _wtoi(tok.Mid(eq + 1)) != 0) {
            return _wtoi(tok.Mid(eq + 1));
        }
    }
    return fallback;
}

void CTvMenu::SetMadVrLastOn(int index, int value)
{
    const CStringW id = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)].id;
    const CStringW all = CTvMode::GetText(_T("MadVrLastOn"));
    CStringW out;
    int pos = 0;
    for (CStringW tok = all.Tokenize(L"|", pos); pos >= 0; tok = all.Tokenize(L"|", pos)) {
        const int eq = tok.ReverseFind(L'=');
        if (eq > 0 && tok.Left(eq) != id) {
            out += (out.IsEmpty() ? L"" : L"|") + tok;
        }
    }
    CStringW item;
    item.Format(L"%s=%d", id.GetString(), value);
    out += (out.IsEmpty() ? L"" : L"|") + item;
    CTvMode::SetText(_T("MadVrLastOn"), out);
}

// Shown now: always, or when the setting it depends on (same submenu, itself shown) matches
bool CTvMenu::MadVrVisible(int index)
{
    const auto& defs = MadVrDefs();
    if (index < 0 || index >= static_cast<int>(defs.size())) {
        return false;
    }
    const MadVrSettingDef& d = defs[index];
    if (d.device && m_strMadVrDevice.IsEmpty()) {
        return false; // the display in use wasn't identified
    }
    if (!d.showIfId) {
        return d.kind == MvKind::Heading || [&] { CStringW v; return MadVrGet(index, v); }(); // hide what madVR doesn't have
    }
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        if (i != index && defs[i].sub == d.sub && defs[i].kind != MvKind::Heading && wcscmp(defs[i].id, d.showIfId) == 0) {
            CStringW v;
            if (!MadVrVisible(i) || !MadVrGet(i, v)) {
                return false;
            }
            const bool equal = MvMatches(v, d.showIfValue);
            return d.showIfNot ? !equal : equal;
        }
    }
    return false;
}

// 0 hidden, 1 shown, 2 shown faded: like MadVrVisible, but a setting that only applies while an
// on / off setting is on (or off) stays in the list, faded, instead of disappearing. Settings that
// depend on a choice (e.g. tone mapping values while HDR is passthrough) are still hidden.
int CTvMenu::MadVrShowState(int index)
{
    const auto& defs = MadVrDefs();
    if (index < 0 || index >= static_cast<int>(defs.size())) {
        return 0;
    }
    const MadVrSettingDef& d = defs[index];
    if (!d.showIfId) {
        return MadVrVisible(index) ? 1 : 0;
    }
    if (d.device && m_strMadVrDevice.IsEmpty()) {
        return 0;
    }
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        if (i != index && defs[i].sub == d.sub && defs[i].kind != MvKind::Heading && wcscmp(defs[i].id, d.showIfId) == 0) {
            const int parent = MadVrShowState(i);
            CStringW v, own;
            if (parent == 0 || !MadVrGet(i, v) || (d.kind != MvKind::Heading && !MadVrGet(index, own))) {
                return 0; // madVR doesn't have it
            }
            const bool equal = MvMatches(v, d.showIfValue);
            if (d.showIfNot ? !equal : equal) {
                return parent;
            }
            return (defs[i].kind == MvKind::Bool || (d.fade && (!d.fadeFor || MvMatches(v, d.fadeFor)))) && !d.hideOff ? 2 : 0;
        }
    }
    return 0;
}

int CTvMenu::MadVrSettingCount()
{
    return static_cast<int>(MadVrDefs().size());
}

// What the setting does, or (a choice) what the value set now means; the value of an on / off + value row counts too
CStringW CTvMenu::MadVrHelp(int index)
{
    const auto& defs = MadVrDefs();
    index = std::clamp(index, 0, MadVrSettingCount() - 1);
    const bool pair = defs[index].kind == MvKind::Bool && index + 1 < MadVrSettingCount() && defs[index + 1].paired;
    CStringW on, raw;
    const MadVrSettingDef& d = defs[pair && MadVrGet(index, on) && (on == L"true") != defs[index].invert ? index + 1 : index];
    if (d.kind == MvKind::Choice && MadVrGet(static_cast<int>(&d - defs.data()), raw)) {
        for (const MadVrChoice& c : d.values) {
            if (c.help && MvIsValue(raw, c.value)) {
                return c.help;
            }
        }
    }
    return defs[index].help ? defs[index].help : L"";
}

CStringW CTvMenu::MadVrLabel(int index)
{
    return MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)].label;
}

static CStringW MvNumber(const MadVrSettingDef& d, int v)
{
    CStringW s;
    if (d.div > 1 && !(d.whole && v % d.div == 0)) {
        s.Format(L"%.*f", d.decimals, static_cast<double>(v) / d.div);
    } else {
        s.Format(L"%d", v / d.div);
    }
    return s;
}

// Every text a setting's value can show (formatted like MadVrValueText): both ends of a number range,
// every name of a list or choice. While editing, the value chip is as wide as the widest of these, so
// its arrows stay put while the value changes.
static std::vector<CStringW> MadVrAllValueTexts(const MadVrSettingDef& d)
{
    std::vector<CStringW> out;
    auto number = [&](int v) {
        if (v == 0 && d.zeroText) {
            return CStringW(d.zeroText);
        }
        return MvNumber(d, v) + d.unit;
    };
    switch (d.kind) {
        case MvKind::Bool:
            out = { L"On", L"Off" };
            break;
        case MvKind::Int:
            // the longest numbers are at the ends of the range (and "-" for negative ones); 0 for zeroText
            out = { number(d.minV), number(d.maxV), number(0) };
            if (d.whole) {
                out.push_back(number(d.maxV - 1)); // with decimals
            }
            break;
        case MvKind::List:
            out.assign(d.listNames.begin(), d.listNames.end());
            break;
        case MvKind::Choice:
            for (const MadVrChoice& c : d.values) {
                out.push_back(c.name);
            }
            break;
        default:
            break;
    }
    return out;
}

CStringW CTvMenu::MadVrValueText(int index)
{
    const MadVrSettingDef& d = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)];
    CStringW cur;
    if (!MadVrGet(index, cur)) {
        return L"Not available";
    }
    switch (d.kind) {
        case MvKind::Bool:
            return (cur == L"true") != d.invert ? L"On" : L"Off";
        case MvKind::Int: {
            const int v = _wtoi(cur);
            if (v == 0 && d.zeroText) {
                return d.zeroText;
            }
            return MvNumber(d, v) + d.unit;
        }
        case MvKind::List: {
            const int v = (d.zeroOff && _wtoi(cur) == 0) ? MadVrLastOn(index) : _wtoi(cur); // off: what on brings back
            for (size_t i = 0; i < d.listValues.size() && i < d.listNames.size(); i++) {
                if (d.listValues[i] == v) {
                    return d.listNames[i];
                }
            }
            return cur;
        }
        case MvKind::Choice:
            for (const auto* list : { &d.values, &d.others }) {
                for (const MadVrChoice& c : *list) {
                    if (MvIsValue(cur, c.value)) {
                        return c.name;
                    }
                }
            }
            return cur;
        case MvKind::Key:
            return cur.IsEmpty() ? CStringW(L"Not set") : cur;
        case MvKind::Folder:
            return cur.IsEmpty() ? CStringW(L"None") : cur;
        default:
            return L"";
    }
}

int CTvMenu::MadVrStepFor(int index)
{
    // "id=step|id=step" (setting ids contain backslashes, never '|' or '=')
    const CStringW id = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)].id;
    const CStringW all = CTvMode::GetText(_T("MadVrSteps"));
    int pos = 0;
    for (CStringW tok = all.Tokenize(L"|", pos); pos >= 0; tok = all.Tokenize(L"|", pos)) {
        const int eq = tok.ReverseFind(L'=');
        if (eq > 0 && tok.Left(eq) == id) {
            return std::clamp(_wtoi(tok.Mid(eq + 1)), 0, 100);
        }
    }
    return 0;
}

void CTvMenu::SetMadVrStepFor(int index, int step)
{
    const CStringW id = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)].id;
    const CStringW all = CTvMode::GetText(_T("MadVrSteps"));
    CStringW out;
    int pos = 0;
    for (CStringW tok = all.Tokenize(L"|", pos); pos >= 0; tok = all.Tokenize(L"|", pos)) {
        const int eq = tok.ReverseFind(L'=');
        if (eq > 0 && tok.Left(eq) != id) {
            out += (out.IsEmpty() ? L"" : L"|") + tok;
        }
    }
    if (step > 0) {
        CStringW item;
        item.Format(L"%s=%d", id.GetString(), step);
        out += (out.IsEmpty() ? L"" : L"|") + item;
    }
    CTvMode::SetText(_T("MadVrSteps"), out);
}

// The step chip's text: "Step auto", or the step in the setting's own units ("Step 5", "Step 0.1")
CStringW CTvMenu::MadVrStepText(int index, int step)
{
    if (step <= 0) {
        return L"Step auto";
    }
    const MadVrSettingDef& d = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)];
    CStringW s;
    if (d.div > 1 && !(d.whole && step % d.div == 0)) {
        s.Format(TvFmt(L"Step %.*f"), d.decimals, static_cast<double>(step) / d.div);
    } else {
        s.Format(TvFmt(L"Step %d"), step / d.div);
    }
    return s;
}

// madVR has the custom black and white levels twice: in quarters ("black10"), which it uses, and rounded ("black")
static void MvKeepOldLevel(IMadVRSettings* s, const CStringW& written, int value)
{
    if (written.Right(8) == L"\\black10" || written.Right(8) == L"\\white10") {
        const CStringW path = written.Left(written.GetLength() - 2);
        s->SettingsSetInteger(path, (value + 2) / 4);
    }
}

void CTvMenu::StepMadVrSetting(int index, int dir, int multiplier)
{
    const MadVrSettingDef& d = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)];
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    CStringW cur;
    if (!s || !MadVrGet(index, cur)) {
        return; // only when the setting (and for device settings the display in use) was found
    }
    // madVR applies changes right away (and saves them, like its own settings window)
    const CStringW path = MadVrPath(index);
    switch (d.kind) {
        case MvKind::Choice: {
            const int n = static_cast<int>(d.values.size());
            if (n == 0) {
                return;
            }
            int pos = -1;
            for (int i = 0; i < n; i++) {
                if (MvIsValue(cur, d.values[i].value)) {
                    pos = i;
                }
            }
            pos = (pos < 0) ? (dir > 0 ? 0 : n - 1) : (pos + dir + n) % n;
            s->SettingsSetString(path, MvWriteValue(cur, d.values[pos].value));
            break;
        }
        case MvKind::List: {
            const int n = static_cast<int>(d.listValues.size());
            if (n == 0) {
                return;
            }
            const int v = _wtoi(cur);
            int pos = -1;
            for (int i = 0; i < n; i++) {
                if (d.listValues[i] == v) {
                    pos = i;
                }
            }
            if (pos < 0) { // a value madVR's window set that isn't on our list: nearest in that direction
                pos = dir > 0 ? 0 : n - 1;
                for (int i = 0; i < n; i++) {
                    if (dir > 0 && d.listValues[i] > v) { pos = i; break; }
                    if (dir < 0 && d.listValues[i] < v) { pos = i; }
                }
            } else {
                pos = std::clamp(pos + dir, 0, n - 1); // lists stop at the ends
            }
            if (d.boolList) {
                s->SettingsSetBoolean(path, d.listValues[pos] != 0);
                break;
            }
            s->SettingsSetInteger(path, d.listValues[pos]);
            break;
        }
        case MvKind::Int: {
            const int v = _wtoi(cur);
            const int picked = MadVrStepFor(index); // the "Step" part: 0 = madVR's own steps
            int next;
            if (picked > 0) {
                next = v + dir * picked * std::max(1, multiplier);
            } else {
                const int step = (dir > 0 ? v >= d.bigFrom : v > d.bigFrom) ? d.bigStep : d.step;
                next = v + dir * step * std::max(1, multiplier);
                if (d.wide && step == d.bigStep) { // on whole hundreds, also coming from the largest value
                    next = dir > 0 ? next / step * step : (next + step - 1) / step * step;
                }
                if (dir < 0 && v > d.bigFrom && next < d.bigFrom) {
                    next = d.bigFrom; // land on the boundary when coming down
                }
            }
            // a value outside our range (set in madVR's window) is kept until moved towards the range
            next = std::clamp(next, std::min(d.minV, v), std::max(d.maxV, v));
            s->SettingsSetInteger(path, next);
            MvKeepOldLevel(s, path, next);
            break;
        }
        case MvKind::Bool:
            if (d.zeroOff) {
                // off writes 0 (keeping the value to come back to), on writes that value back
                int now = 0;
                const auto& defs = MadVrDefs();
                for (int j = 0; j < static_cast<int>(defs.size()); j++) { // the number itself, read as its value row
                    CStringW raw;
                    if (defs[j].kind == MvKind::List && defs[j].zeroOff && wcscmp(defs[j].id, d.id) == 0 && MadVrGet(j, raw)) {
                        now = _wtoi(raw);
                    }
                }
                if (now != 0) {
                    SetMadVrLastOn(index, now);
                }
                const int to = now != 0 ? 0 : MadVrLastOn(index);
                s->SettingsSetInteger(path, to);
                break;
            }
            s->SettingsSetBoolean(path, cur == L"true" ? FALSE : TRUE);
            if (d.excludes && cur != L"true") {
                const CStringW path = MadVrEditPath(d.excludes);
                s->SettingsSetBoolean(path, false);
            }
            break;
        default:
            break;
    }
}
namespace
{
    // madVR's name for a mode: "2160p23" for 16:9 sizes, else "1366x768p59" (its own examples)
    CStringW MadVrModeName(int w, int h, int hz, bool interlaced)
    {
        CStringW s;
        if (w * 9 == h * 16) {
            s.Format(L"%d%c%d", h, interlaced ? L'i' : L'p', hz);
        } else {
            s.Format(L"%dx%d%c%d", w, h, interlaced ? L'i' : L'p', hz);
        }
        return s;
    }
}

// "Switch to matching display mode" is on
bool CTvMenu::MadVrSwitchesModes()
{
    const auto& defs = MadVrDefs();
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        CStringW v;
        if (defs[i].sub == MvModes && defs[i].kind == MvKind::Bool && MadVrGet(i, v)) {
            return v == L"true"; // the page's first setting
        }
    }
    return true;
}

CStringW CTvMenu::MadVrModesInMadVr()
{
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s || m_strMadVrDevice.IsEmpty()) {
        return L"";
    }
    LPVOID bin = nullptr;
    int size = 0;
    CStringW text;
    if (s->SettingsGetBinary(MadVrEditPath(m_strMadVrDevice + L"\\displayModes\\displayModesData"), &bin, &size) && bin) {
        const INT32* v = static_cast<const INT32*>(bin);
        for (int i = 0; i + 3 < size / 4; i += 4) {
            if (!text.IsEmpty()) {
                text += L", ";
            }
            text += MadVrModeName(v[i], v[i + 1], v[i + 2], v[i + 3] != 0);
        }
        LocalFree(bin);
    }
    return text;
}

// The same list in madVR's stored form: 16 bytes per mode (int32 width, height, refresh, interlaced)
std::vector<BYTE> CTvMenu::MadVrModesAvailableData()
{
    std::vector<BYTE> data;
    if (!m_pMainFrame || !m_pMainFrame->m_pVideoWnd) {
        return data;
    }
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    DEVMODEW cur = {};
    cur.dmSize = sizeof(cur);
    if (!GetMonitorInfoW(MonitorFromWindow(m_pMainFrame->m_pVideoWnd->m_hWnd, MONITOR_DEFAULTTONEAREST), &mi) ||
        !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &cur)) {
        return data;
    }
    for (int hz : MadVrRatesAt(mi.szDevice, cur)) {
        const INT32 rec[4] = { static_cast<INT32>(cur.dmPelsWidth), static_cast<INT32>(cur.dmPelsHeight), hz, 0 };
        data.insert(data.end(), reinterpret_cast<const BYTE*>(rec), reinterpret_cast<const BYTE*>(rec) + sizeof(rec));
    }
    return data;
}

// Writes madVR's display mode list for the active device. madVR has no binary setter and ignores
// text for this value, so: export madVR's settings record, replace just this one value in it (and
// fix the sizes of the folders around it), import it, and check the result. If anything other than
// this value differs afterwards, the original record is imported again.
// Record layout (checked against madVR 0.92.17's settings.bin): every item is int32 size + body;
// body = type, id, name, help (each int32 length + bytes); folders/devices contain their children.
// A binary item continues with int32 0, int32 (21 + data size), int32 0, int32 1, int32 data size,
// the data, then 9 more bytes.
bool CTvMenu::MadVrWriteDisplayModes(IMadVRSettings* s, const std::vector<BYTE>& data)
{
    if (!s || m_strMadVrDevice.IsEmpty()) { // empty data = no modes (madVR then never switches)
        return false;
    }
    const CStringA device(m_strMadVrDevice.Mid(m_strMadVrDevice.ReverseFind(L'\\') + 1));
    LPVOID buf = nullptr;
    int size = 0;
    if (!s->SettingsExport(&buf, &size) || !buf) {
        return false;
    }
    std::vector<BYTE> orig(static_cast<BYTE*>(buf), static_cast<BYTE*>(buf) + size);
    LocalFree(buf);

    auto i32 = [&](size_t o) -> INT32 { return o + 4 <= orig.size() ? *reinterpret_cast<const INT32*>(&orig[o]) : -1; };
    auto str = [&](size_t o) -> CStringA { // int32 length + ASCII at o
        const INT32 n = i32(o);
        return (n > 0 && n < 64 && o + 4 + n <= orig.size()) ? CStringA(reinterpret_cast<const char*>(&orig[o + 4]), n) : CStringA();
    };
    struct Item { size_t o, end; CStringA type, id; };
    std::vector<Item> items;
    for (size_t o = 16; o + 12 < orig.size(); o++) {
        const CStringA type = str(o + 4);
        if (type != "string" && type != "boolean" && type != "integer" && type != "folder" && type != "binary" && type != "device") {
            continue;
        }
        const INT32 len = i32(o);
        if (len <= 0 || o + 4 + len > orig.size()) {
            continue;
        }
        items.push_back({ o, o + 4 + len, type, str(o + 8 + type.GetLength()) });
    }
    // the device folder, then its displayModesData item
    const Item* dev = nullptr;
    for (const auto& it : items) {
        if (it.type == "device" && it.id == device) {
            dev = dev ? nullptr : &it; // must be unique
            if (!dev) {
                return false;
            }
        }
    }
    const Item* bin = nullptr;
    for (const auto& it : items) {
        if (dev && it.type == "binary" && it.id == "displayModesData" && it.o > dev->o && it.end <= dev->end) {
            if (bin) {
                return false;
            }
            bin = &it;
        }
    }
    if (!bin) {
        return false;
    }
    size_t p = bin->o + 4;
    for (int f = 0; f < 4; f++) { // type, id, name, help
        const INT32 n = i32(p);
        if (n < 0 || p + 4 + n > bin->end) {
            return false;
        }
        p += 4 + n;
    }
    const size_t posBlock = p + 4, posSize = p + 16, posData = p + 20;
    const INT32 oldSize = i32(posSize);
    if (i32(p) != 0 || oldSize < 0 || i32(posBlock) != 21 + oldSize || i32(p + 8) != 0 || i32(p + 12) != 1 ||
        posData + oldSize + 9 != bin->end) {
        return false; // not the layout this was written for: leave madVR alone
    }
    const INT32 delta = static_cast<INT32>(data.size()) - oldSize;
    std::vector<BYTE> next(orig);
    auto put = [&](size_t o, INT32 v) { *reinterpret_cast<INT32*>(&next[o]) = v; };
    for (const auto& it : items) { // the item itself and every folder around it
        if (it.o <= bin->o && it.end >= bin->end) {
            put(it.o, i32(it.o) + delta);
        }
    }
    put(posBlock, 21 + static_cast<INT32>(data.size()));
    put(posSize, static_cast<INT32>(data.size()));
    next.erase(next.begin() + posData, next.begin() + posData + oldSize);
    next.insert(next.begin() + posData, data.begin(), data.end());

    if (!s->SettingsImport(next.data(), static_cast<int>(next.size()))) {
        return false;
    }
    // Check: the record madVR now has must equal what was handed in (the header's revision aside)
    bool same = false;
    if (s->SettingsExport(&buf, &size) && buf) {
        same = size == static_cast<int>(next.size()) && size > 16 &&
               memcmp(static_cast<BYTE*>(buf) + 16, next.data() + 16, size - 16) == 0;
        LocalFree(buf);
    }
    if (!same) {
        s->SettingsImport(orig.data(), static_cast<int>(orig.size()));
    }
    return same;
}

// ---------------------------------------------------------------------------
// LAV Audio / LAV Video pages. Every setting goes through LAV's settings interface; an option
// the running LAV doesn't have is left out (its Get fails), so other LAV versions are safe.
namespace
{
    enum class LvKind { Heading, Bool, Choice, Int };
    struct LavDef {
        int page = 0;          // 0 audio, 1 video
        LvKind kind = LvKind::Heading;
        LPCWSTR label = L"";
        int col = 0;
        std::vector<LPCWSTR> names; // Choice
        int minV = 0, maxV = 0, step = 1;
        LPCWSTR unit = L"";
        int fadeUnless = -1;   // faded while that setting is 0 (off / "None")
        std::function<bool(IUnknown*, int&)> get;
        std::function<void(IUnknown*, int)> set;
    };

    template <class I>
    LavDef LvDef(int page, LvKind kind, LPCWSTR label, int col, std::function<bool(I*, int&)> g, std::function<void(I*, int)> s)
    {
        LavDef d;
        d.page = page;
        d.kind = kind;
        d.label = label;
        d.col = col;
        d.get = [g](IUnknown* u, int& v) { CComQIPtr<I> p(u); return p && g(p, v); };
        d.set = [s](IUnknown* u, int v) { CComQIPtr<I> p(u); if (p) { s(p, v); } };
        return d;
    }

    const std::vector<LavDef>& LavDefs()
    {
        static std::vector<LavDef> defs;
        if (!defs.empty()) {
            return defs;
        }
        using A = ILAVAudioSettings;
        using V = ILAVVideoSettings;
        auto head = [&](int page, LPCWSTR label, int col) {
            LavDef d;
            d.page = page;
            d.label = label;
            d.col = col;
            defs.push_back(d);
            return static_cast<int>(defs.size()) - 1;
        };
        auto add = [&](LavDef d) {
            defs.push_back(d);
            return static_cast<int>(defs.size()) - 1;
        };
        // Audio: like LAV Audio's settings page (left: bitstreaming, DRC, options; right: delay, output formats)
        auto aBit = [&](LPCWSTR label, LAVBitstreamCodec c) {
            return add(LvDef<A>(0, LvKind::Bool, label, 0, [c](A* p, int& v) { v = p->GetBitstreamConfig(c) ? 1 : 0; return true; },
                                [c](A* p, int v) { p->SetBitstreamConfig(c, v != 0); }));
        };
        auto aBool = [&](LPCWSTR label, int col, BOOL(STDMETHODCALLTYPE A::*g)(), HRESULT(STDMETHODCALLTYPE A::*s)(BOOL)) {
            return add(LvDef<A>(0, LvKind::Bool, label, col, [g](A* p, int& v) { v = (p->*g)() ? 1 : 0; return true; },
                                [s](A* p, int v) { (p->*s)(v != 0); }));
        };
        auto aFmt = [&](LPCWSTR label, LAVAudioSampleFormat f) {
            return add(LvDef<A>(0, LvKind::Bool, label, 1, [f](A* p, int& v) { v = p->GetSampleFormat(f) ? 1 : 0; return true; },
                                [f](A* p, int v) { p->SetSampleFormat(f, v != 0); }));
        };
        head(0, L"Bitstreaming (S/PDIF, HDMI)", 0);
        aBit(L"Dolby Digital (AC-3)", Bitstream_AC3);
        aBit(L"Dolby Digital Plus (E-AC3)", Bitstream_EAC3);
        aBit(L"Dolby TrueHD", Bitstream_TRUEHD);
        const int dts = aBit(L"DTS", Bitstream_DTS);
        defs[aBit(L"DTS-HD", Bitstream_DTSHD)].fadeUnless = dts;
        aBool(L"Fallback to PCM if not supported", 0, &A::GetBitstreamingFallback, &A::SetBitstreamingFallback);
        head(0, L"Dynamic range compression", 0);
        const int drc = add(LvDef<A>(0, LvKind::Bool, L"DRC (AC-3, E-AC3)", 0,
                                     [](A* p, int& v) { BOOL on = FALSE; int lvl = 0; v = SUCCEEDED(p->GetDRC(&on, &lvl)) && on ? 1 : 0; return true; },
                                     [](A* p, int v) { BOOL on = FALSE; int lvl = 100; p->GetDRC(&on, &lvl); p->SetDRC(v != 0, lvl); }));
        {
            LavDef d = LvDef<A>(0, LvKind::Int, L"DRC level", 0,
                                [](A* p, int& v) { BOOL on = FALSE; return SUCCEEDED(p->GetDRC(&on, &v)); },
                                [](A* p, int v) { BOOL on = FALSE; int lvl = 0; p->GetDRC(&on, &lvl); p->SetDRC(on, v); });
            d.minV = 0, d.maxV = 100, d.step = 5, d.unit = L" %", d.fadeUnless = drc;
            add(d);
        }
        head(0, L"Options", 0);
        aBool(L"Auto A/V sync correction", 0, &A::GetAutoAVSync, &A::SetAutoAVSync);
        aBool(L"Standard channel layouts", 0, &A::GetOutputStandardLayout, &A::SetOutputStandardLayout);
        aBool(L"Expand mono to stereo", 0, &A::GetExpandMono, &A::SetExpandMono);
        aBool(L"Expand 6.1 to 7.1", 0, &A::GetExpand61, &A::SetExpand61);
        aBool(L"Legacy 5.1 layout", 0, &A::GetOutput51LegacyLayout, &A::SetOutput51LegacyLayout);
        head(0, L"Audio delay", 1);
        const int delay = add(LvDef<A>(0, LvKind::Bool, L"Audio delay", 1,
                                       [](A* p, int& v) { BOOL on = FALSE; int ms = 0; v = SUCCEEDED(p->GetAudioDelay(&on, &ms)) && on ? 1 : 0; return true; },
                                       [](A* p, int v) { BOOL on = FALSE; int ms = 0; p->GetAudioDelay(&on, &ms); p->SetAudioDelay(v != 0, ms); }));
        {
            LavDef d = LvDef<A>(0, LvKind::Int, L"Delay", 1,
                                [](A* p, int& v) { BOOL on = FALSE; return SUCCEEDED(p->GetAudioDelay(&on, &v)); },
                                [](A* p, int v) { BOOL on = FALSE; int ms = 0; p->GetAudioDelay(&on, &ms); p->SetAudioDelay(on, v); });
            d.minV = -2000, d.maxV = 2000, d.step = 10, d.unit = L" ms", d.fadeUnless = delay;
            add(d);
        }
        head(0, L"Output formats", 1);
        aFmt(L"16-bit integer", SampleFormat_16);
        aFmt(L"24-bit integer", SampleFormat_24);
        aFmt(L"32-bit integer", SampleFormat_32);
        aFmt(L"8-bit integer", SampleFormat_U8);
        aFmt(L"32-bit floating point", SampleFormat_FP32);
        aBool(L"Dithering for 16-bit output", 1, &A::GetSampleConvertDithering, &A::SetSampleConvertDithering);

        // Video: the options that matter from the couch (left: hardware decoding; right: output, deinterlacing)
        head(1, L"Hardware decoding", 0);
        int hw = 0;
        {
            LavDef d = LvDef<V>(1, LvKind::Choice, L"Hardware decoder", 0,
                                [](V* p, int& v) { v = static_cast<int>(p->GetHWAccel()); return true; },
                                [](V* p, int v) { p->SetHWAccel(static_cast<LAVHWAccel>(v)); });
            d.names = { L"None", L"NVIDIA CUVID", L"Intel QuickSync", L"DXVA2 (copy-back)", L"DXVA2 (native)", L"D3D11" };
            hw = add(d);
        }
        auto vRes = [&](LPCWSTR label, DWORD flag) {
            defs[add(LvDef<V>(1, LvKind::Bool, label, 0, [flag](V* p, int& v) { v = (p->GetHWAccelResolutionFlags() & flag) ? 1 : 0; return true; },
                              [flag](V* p, int v) {
                                  const DWORD f = p->GetHWAccelResolutionFlags();
                                  p->SetHWAccelResolutionFlags(v ? (f | flag) : (f & ~flag));
                              }))].fadeUnless = hw;
        };
        auto vCodec = [&](LPCWSTR label, LAVVideoHWCodec c) {
            defs[add(LvDef<V>(1, LvKind::Bool, label, 0, [c](V* p, int& v) { v = p->GetHWAccelCodec(c) ? 1 : 0; return true; },
                              [c](V* p, int v) { p->SetHWAccelCodec(c, v != 0); }))].fadeUnless = hw;
        };
        head(1, L"Use hardware for", 0);
        vRes(L"SD", LAVHWResFlag_SD);
        vRes(L"HD (up to 1080p)", LAVHWResFlag_HD);
        vRes(L"UHD (4K)", LAVHWResFlag_UHD);
        vCodec(L"H.264", HWCodec_H264);
        vCodec(L"HEVC", HWCodec_HEVC);
        vCodec(L"AV1", HWCodec_AV1);
        vCodec(L"VP9", HWCodec_VP9);
        vCodec(L"VC-1", HWCodec_VC1);
        vCodec(L"MPEG-2", HWCodec_MPEG2);
        vCodec(L"MPEG-4", HWCodec_MPEG4);
        head(1, L"Output", 1);
        {
            LavDef d = LvDef<V>(1, LvKind::Choice, L"RGB output levels", 1,
                                [](V* p, int& v) { v = static_cast<int>(p->GetRGBOutputRange()); return true; },
                                [](V* p, int v) { p->SetRGBOutputRange(static_cast<DWORD>(v)); });
            d.names = { L"Auto (same as input)", L"Limited (16-235)", L"Full (0-255)" };
            add(d);
        }
        {
            LavDef d = LvDef<V>(1, LvKind::Choice, L"Dithering", 1,
                                [](V* p, int& v) { v = static_cast<int>(p->GetDitherMode()); return true; },
                                [](V* p, int v) { p->SetDitherMode(static_cast<LAVDitherMode>(v)); });
            d.names = { L"Ordered", L"Random" };
            add(d);
        }
        head(1, L"Deinterlacing", 1);
        {
            LavDef d = LvDef<V>(1, LvKind::Choice, L"Deinterlacing mode", 1,
                                [](V* p, int& v) { v = static_cast<int>(p->GetDeinterlacingMode()); return true; },
                                [](V* p, int v) { p->SetDeinterlacingMode(static_cast<LAVDeintMode>(v)); });
            d.names = { L"Auto", L"Aggressive", L"Force", L"Disabled" };
            add(d);
        }
        return defs;
    }
}

CComPtr<IBaseFilter> CTvMenu::LavFilter(bool video)
{
    CComPtr<IBaseFilter> found;
    if (!m_pMainFrame || !m_pMainFrame->m_graph.m_pGB) {
        return found;
    }
    CComPtr<IEnumFilters> pEnum;
    if (FAILED(m_pMainFrame->m_graph.m_pGB->EnumFilters(&pEnum))) {
        return found;
    }
    for (CComPtr<IBaseFilter> pBF; pEnum->Next(1, &pBF, nullptr) == S_OK; pBF.Release()) {
        if (video ? !!CComQIPtr<ILAVVideoSettings>(pBF) : !!CComQIPtr<ILAVAudioSettings>(pBF)) {
            found = pBF;
            break;
        }
    }
    return found;
}

// The hardware decoder (LAVHWAccel) the file is really decoded with, -1 for software. LAV's CheckHWAccelSupport
// says "in use" for whatever is selected while any hardware decoder runs, so the decoder's name decides.
static int LavActiveHw(IBaseFilter* pBF)
{
    CComQIPtr<ILAVVideoStatus> p(pBF);
    const LPCWSTR name = p ? p->GetActiveDecoderName() : nullptr;
    if (!name) {
        return -1;
    }
    auto starts = [name](LPCWSTR s) { return wcsncmp(name, s, wcslen(s)) == 0; };
    return starts(L"cuvid") ? HWAccel_CUDA : starts(L"quicksync") ? HWAccel_QuickSync : starts(L"dxva2n") ? HWAccel_DXVA2Native
           : starts(L"dxva2") ? HWAccel_DXVA2CopyBack : starts(L"d3d11") ? HWAccel_D3D11 : -1;
}

// MPC-HC's own LAV keeps its settings in MPC-HC's settings (it runs LAV in "runtime config"
// mode), so save them the way Options > Internal Filters does. A separately installed LAV
// saves its own settings when they're set.
void CTvMenu::LavSave(bool video)
{
    CComPtr<IBaseFilter> pBF = LavFilter(video);
    if (!pBF || !CFGFilterLAV::IsInternalInstance(pBF)) {
        return;
    }
    if (video) {
        CFGFilterLAVVideo::Settings s;
        if (s.GetSettings(CComQIPtr<ILAVVideoSettings>(pBF))) {
            s.SaveSettings();
        }
    } else {
        CFGFilterLAVAudio::Settings s;
        if (s.GetSettings(CComQIPtr<ILAVAudioSettings>(pBF))) {
            s.SaveSettings();
        }
    }
}

void CTvMenu::LavStep(int defIndex, int dir)
{
    const auto& defs = LavDefs();
    if (defIndex < 0 || defIndex >= static_cast<int>(defs.size())) {
        return;
    }
    const LavDef& d = defs[defIndex];
    CComPtr<IBaseFilter> pBF = LavFilter(d.page == 1);
    int v = 0;
    if (!pBF || !d.get(pBF, v)) {
        return;
    }
    if (d.kind == LvKind::Bool) {
        v = v ? 0 : 1;
    } else if (d.kind == LvKind::Choice) {
        const int n = static_cast<int>(d.names.size());
        v = ((v + dir) % n + n) % n;
    } else if (d.kind == LvKind::Int) {
        v = std::clamp(v + dir * d.step, d.minV, d.maxV);
    }
    LavSet(defIndex, v);
    BuildRows();
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::LavSetting && m_rows[i].data == defIndex) {
            m_nFocus = i;
        }
    }
    m_rowFade.valid = false;
    Render();
}

void CTvMenu::LavSet(int defIndex, int value)
{
    const LavDef& d = LavDefs()[defIndex];
    if (CComPtr<IBaseFilter> pBF = LavFilter(d.page == 1)) {
        d.set(pBF, value);
        LavSave(d.page == 1);
    }
}

// Short value for the Settings page rows
CStringW CTvMenu::LavSummary(bool video)
{
    CComPtr<IBaseFilter> pBF = LavFilter(video);
    if (!pBF) {
        return L"not in use";
    }
    if (video) {
        CComQIPtr<ILAVVideoSettings> p(pBF);
        const int hw = static_cast<int>(p->GetHWAccel());
        const LPCWSTR names[] = { L"Software", L"NVIDIA CUVID", L"QuickSync", L"DXVA2 copy-back", L"DXVA2 native", L"D3D11" };
        const DWORD r = p->GetRGBOutputRange();
        CStringW s = (hw >= 0 && hw < static_cast<int>(_countof(names))) ? names[hw] : L"?";
        if (r == 1 || r == 2) {
            s += CStringW(L"  ") + kDotSep + L"  " + (r == 1 ? L"Limited" : L"Full range");
        }
        return s;
    }
    CComQIPtr<ILAVAudioSettings> p(pBF);
    const struct { LAVBitstreamCodec c; LPCWSTR n; } bs[] = {
        { Bitstream_TRUEHD, L"TrueHD" }, { Bitstream_DTSHD, L"DTS-HD" }, { Bitstream_DTS, L"DTS" }, { Bitstream_EAC3, L"E-AC3" }, { Bitstream_AC3, L"AC-3" },
    };
    CStringW s;
    for (const auto& b : bs) {
        if (p->GetBitstreamConfig(b.c)) {
            s += s.IsEmpty() ? L"Bitstream " : L", ";
            s += b.n;
        }
    }
    return s.IsEmpty() ? CStringW(L"Decoding everything") : s;
}

// LAV's own settings window (mouse): the running filter's pages, saved as MPC-HC does; without
// playback, MPC-HC's stand-alone LAV settings window.
void CTvMenu::LavWindow(bool video)
{
    CComPtr<IBaseFilter> pBF = LavFilter(video);
    CMainFrame* pMF = m_pMainFrame;
    ForceClose();
    if (pBF) {
        pMF->FilterSettings(CComPtr<IUnknown>(pBF), pMF);
    } else if (video) {
        CFGFilterLAVVideo::ShowPropertyPages(pMF);
    } else {
        CFGFilterLAVAudio::ShowPropertyPages(pMF);
    }
}

// madVR's list for the active display
std::vector<std::array<INT32, 4>> CTvMenu::MadVrModesList()
{
    std::vector<std::array<INT32, 4>> list;
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    LPVOID bin = nullptr;
    int size = 0;
    if (s && !m_strMadVrDevice.IsEmpty() &&
        s->SettingsGetBinary(MadVrEditPath(m_strMadVrDevice + L"\\displayModes\\displayModesData"), &bin, &size) && bin) {
        const INT32* v = static_cast<const INT32*>(bin);
        for (int i = 0; i + 3 < size / 4; i += 4) {
            list.push_back({ v[i], v[i + 1], v[i + 2], v[i + 3] });
        }
        LocalFree(bin);
    }
    return list;
}

// Writes the list (sorted: biggest resolution first, then by refresh rate)
bool CTvMenu::MadVrSetModes(std::vector<std::array<INT32, 4>> list)
{
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
        return a[1] != b[1] ? a[1] > b[1] : a[0] != b[0] ? a[0] > b[0] : a[2] != b[2] ? a[2] < b[2] : a[3] < b[3];
    });
    std::vector<BYTE> data;
    for (const auto& m : list) {
        data.insert(data.end(), reinterpret_cast<const BYTE*>(m.data()), reinterpret_cast<const BYTE*>(m.data()) + 16);
    }
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    return MadVrWriteDisplayModes(s, data);
}

// What an "Add ..." button adds: the refresh rates Windows offers for this display at that resolution
std::vector<std::array<INT32, 4>> CTvMenu::MadVrModesFor(int action)
{
    std::vector<std::array<INT32, 4>> list;
    if (!m_pMainFrame || !m_pMainFrame->m_pVideoWnd) {
        return list;
    }
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    DEVMODEW cur = {};
    cur.dmSize = sizeof(cur);
    if (!GetMonitorInfoW(MonitorFromWindow(m_pMainFrame->m_pVideoWnd->m_hWnd, MONITOR_DEFAULTTONEAREST), &mi) ||
        !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &cur)) {
        return list;
    }
    if (action == MvActionAddCurrentMode) {
        list.push_back({ static_cast<INT32>(cur.dmPelsWidth), static_cast<INT32>(cur.dmPelsHeight), static_cast<INT32>(cur.dmDisplayFrequency),
                         (cur.dmDisplayFlags & DM_INTERLACED) ? 1 : 0 });
        return list;
    }
    DEVMODEW at = cur;
    switch (action) {
        case MvActionAdd2160: at.dmPelsWidth = 3840; at.dmPelsHeight = 2160; break;
        case MvActionAdd1440: at.dmPelsWidth = 2560; at.dmPelsHeight = 1440; break;
        case MvActionAdd1080: at.dmPelsWidth = 1920; at.dmPelsHeight = 1080; break;
        case MvActionAddCurrentRes: break;
        default: return list;
    }
    for (int hz : MadVrRatesAt(mi.szDevice, at)) {
        list.push_back({ static_cast<INT32>(at.dmPelsWidth), static_cast<INT32>(at.dmPelsHeight), hz, 0 });
    }
    return list;
}

CStringW CTvMenu::MadVrModesAvailable()
{
    if (!m_pMainFrame || !m_pMainFrame->m_pVideoWnd) {
        return L"";
    }
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(m_pMainFrame->m_pVideoWnd->m_hWnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        return L"";
    }
    DEVMODEW cur = {};
    cur.dmSize = sizeof(cur);
    if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &cur)) {
        return L"";
    }
    CStringW text;
    for (int hz : MadVrRatesAt(mi.szDevice, cur)) {
        if (!text.IsEmpty()) {
            text += L", ";
        }
        text += MadVrModeName(cur.dmPelsWidth, cur.dmPelsHeight, hz, false);
    }
    return text;
}

// Every refresh rate the driver offers (from the display's EDID) at the current resolution
std::vector<int> CTvMenu::MadVrRatesAt(LPCWSTR device, const DEVMODEW& cur)
{
    // Every refresh rate the driver offers (from the display's EDID) at the current resolution
    std::vector<int> rates;
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(device, i, &dm); i++) {
        if (dm.dmPelsWidth == cur.dmPelsWidth && dm.dmPelsHeight == cur.dmPelsHeight && !(dm.dmDisplayFlags & DM_INTERLACED) &&
            dm.dmDisplayFrequency > 1 && std::find(rates.begin(), rates.end(), static_cast<int>(dm.dmDisplayFrequency)) == rates.end()) {
            rates.push_back(static_cast<int>(dm.dmDisplayFrequency));
        }
    }
    std::sort(rates.begin(), rates.end());
    return rates;
}

// After a madVR change: rebuild (rows can appear or go, e.g. tone mapping options) and keep the
// focus on the same setting, scrolled into view.
void CTvMenu::RebuildKeepingMadVrFocus(int defIndex)
{
    BuildRows();
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::MadVrSetting && m_rows[i].data == defIndex) {
            m_nFocus = i;
            break;
        }
    }
    m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    if (!m_rows.empty()) {
        const int line = m_rows[m_nFocus].line;
        if (line < m_nScroll) {
            m_nScroll = line;
        } else if (line >= m_nScroll + MaxRows()) {
            m_nScroll = line - MaxRows() + 1;
        }
        m_nScroll = std::clamp(m_nScroll, 0, std::max(0, LineCount() - MaxRows()));
    }
    m_rowFade.valid = false; // same row, no crossfade
    Render();
}

// madVR rows: arrows navigate (Up / Down within a column, Left / Right to the other column). OK makes
// a row active; Left / Right then pick its part (value, the switch of an on / off + value row, step size,
// mini-view icon). OK on the value or step size changes it with Left / Right (OK or Back stops); OK on
// the switch flips it; OK on the icon shrinks the list to a strip at the top (just this row) so the
// picture can be seen changing, OK on it again brings the list back. Up / Down always go on to the next
// setting; in the mini view through all settings as one list. Back steps out.
namespace
{
    enum MvPart { MvPartToggle = 0, MvPartValue = 1, MvPartMini = 2, MvPartStep = 3 };
    // Step sizes the "Step" part cycles through (madVR's raw units; 0 = madVR's own steps)
    const int kMadVrSteps[] = { 0, 1, 2, 5, 10, 20, 25, 50, 100 };
}

std::vector<int> CTvMenu::MadVrParts(int row) const
{
    std::vector<int> parts;
    if (row < 0 || row >= static_cast<int>(m_rows.size()) || m_rows[row].kind != RowKind::MadVrSetting) {
        return parts;
    }
    const Row& r = m_rows[row];
    if (r.faded) {
        return parts; // only applies while an on / off above is on: can't be edited
    }
    // In the order they're drawn, left to right: mini-view icon, step size, value, the switch of an on /
    // off + value row. What only shows while the row is active (icon, step size) sits on the left, so
    // the value and the switch stay where they are when the row becomes active or is turned on.
    const bool paired = r.data2 >= 0 && !r.prefix.IsEmpty();
    const bool hasValue = !r.value.IsEmpty() && !(r.data2 >= 0 && r.prefix != L"On"); // a paired value only while on
    if (m_nMadVrSub != MvRoot) {
        parts.push_back(MvPartMini);
    }
    if (hasValue) {
        // numbers: the step size the value changes by (Left / Right on it cycle the step sizes)
        const int valueIndex = r.data2 >= 0 ? r.data2 : r.data;
        if (MadVrDefs()[std::clamp(valueIndex, 0, MadVrSettingCount() - 1)].kind == MvKind::Int) {
            parts.push_back(MvPartStep);
        }
        parts.push_back(MvPartValue);
    }
    if (paired) {
        parts.push_back(MvPartToggle); // OK on it flips the on / off
    }
    return parts;
}

// The part a row starts on when it becomes active (or falls back to): its switch, else its value
int CTvMenu::DefaultMadVrPart(const std::vector<int>& parts)
{
    for (int want : { static_cast<int>(MvPartToggle), static_cast<int>(MvPartValue) }) {
        if (std::find(parts.begin(), parts.end(), want) != parts.end()) {
            return want;
        }
    }
    return parts.empty() ? -1 : parts.back();
}

void CTvMenu::StartMadVrEdit()
{
    const auto parts = MadVrParts(m_nFocus);
    if (parts.empty()) {
        return;
    }
    m_nMadVrPart = DefaultMadVrPart(parts);
    m_bMadVrAdjust = false; // active; OK on the value starts changing it
    if (m_nMadVrPart == MvPartValue && !m_bMadVrCompact && MadVrHasList(m_rows[m_nFocus].data2 >= 0 ? m_rows[m_nFocus].data2 : m_rows[m_nFocus].data)) {
        m_bMadVrAdjust = true; // a list of names: changing at once (arrows); OK then opens the whole list
    }
    m_nCarouselShow = 0;
    m_rowFade.valid = false;
    Render();
}

// Up / Down went on to another row: a picked value, step size or mini-view icon stays picked there, and
// a value or step size stays being changed if it was. A row without one (a plain switch, an on / off + value that's off) is only
// highlighted, so nothing is flipped by accident; the next row with a value takes it up again. On a
// value without a step size the value stands in for it; the next row that has one is back on the step.
void CTvMenu::CarryMadVrPart()
{
    if (m_page != Page::MadVR) {
        return;
    }
    if (m_nMadVrPart >= 0) {
        if (m_nMadVrCarry != MvPartStep || m_nMadVrPart != MvPartValue) { // else: the value only stands in for the step size
            m_nMadVrCarry = (m_nMadVrPart != MvPartToggle) ? m_nMadVrPart : -1;
        }
        m_bMadVrCarryAdjust = m_bMadVrAdjust;
        m_rowFade.valid = false; // the chips show the move (PartPick / RowActive), the highlight itself doesn't fade
    }
    m_nMadVrPart = -1;
    m_bMadVrAdjust = false;
    if (m_nMadVrCarry < 0 || m_rows[m_nFocus].kind != RowKind::MadVrSetting || m_rows[m_nFocus].toggle >= 0) {
        return;
    }
    const auto parts = MadVrParts(m_nFocus);
    for (int want : { m_nMadVrCarry, static_cast<int>(MvPartValue) }) { // no step size there: its value
        if (std::find(parts.begin(), parts.end(), want) != parts.end()) {
            m_nMadVrPart = want;
            m_bMadVrAdjust = m_bMadVrCarryAdjust;
            m_rowFade.valid = false;
            return;
        }
    }
}

// An on / off + value row (e.g. "Sharpen edges  0.6  [switch]"): OK (while editing) or a click on the
// switch flips the on / off. Turned off, editing ends (nothing left to change); the switch slides.
void CTvMenu::ToggleMadVrOnOff()
{
    if (m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size())) {
        return;
    }
    const Row r = m_rows[m_nFocus]; // copy: rebuilt below
    if (r.kind != RowKind::MadVrSetting || r.data2 < 0 || r.faded) {
        return;
    }
    m_nToggleAnimKey = ToggleKey(r);
    m_nToggleAnimStart = GetTickCount64();
    StepMadVrSetting(r.data, +1);
    RebuildKeepingMadVrFocus(r.data); // shows what madVR now reports
    if (m_nMadVrPart >= 0) {
        // the row stays active; a part that went away with the value (turned off) falls back to the switch
        const auto parts = MadVrParts(m_nFocus);
        if (std::find(parts.begin(), parts.end(), m_nMadVrPart) == parts.end()) {
            const bool hasToggle = std::find(parts.begin(), parts.end(), MvPartToggle) != parts.end();
            m_nMadVrPart = hasToggle ? MvPartToggle : DefaultMadVrPart(parts);
            m_bMadVrAdjust = false;
            Render();
        }
    }
}

void CTvMenu::EndMadVrEdit()
{
    m_nMadVrPart = -1;
    m_bMadVrAdjust = false;
    m_rowFade.valid = false;
    SetMadVrCompact(false); // draws (with the glide back when the strip was up)
}

// Left / Right while changing the picked part (or the wheel, the mouse's triangles): +1 right / up, -1 left / down
void CTvMenu::MadVrEditStep(int dir, bool held)
{
    if (m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size())) {
        return;
    }
    m_nCarouselShow = 0; // mini view: the neighbours fold away while a value changes
    const Row r = m_rows[m_nFocus]; // copy: rebuilt below
    const int valueIndex = r.data2 >= 0 ? r.data2 : r.data;
    if (m_nMadVrPart == MvPartToggle) {
        StepMadVrSetting(r.data, +1); // on <-> off
    } else if (m_nMadVrPart == MvPartValue) {
        // Hold speed-up (TV option, off by default): a held key moves by 2x, 5x, then 10x the step
        const ULONGLONG now = GetTickCount64();
        if (!held) {
            m_nMadVrHoldStart = now;
        }
        int mult = 1;
        if (held && CTvMode::IsOn(TvOpt::HoldSpeedupValues)) {
            const ULONGLONG ms = now - m_nMadVrHoldStart;
            mult = ms >= 3000 ? 10 : ms >= 1500 ? 5 : ms >= 600 ? 2 : 1;
        }
        StepMadVrSetting(valueIndex, dir, mult);
    } else if (m_nMadVrPart == MvPartStep) {
        // cycle the step sizes (no wrap: Right = bigger, Left = smaller)
        // held: on through the sizes, one every 200 ms (the remote's own repeat is much faster)
        const ULONGLONG now = GetTickCount64();
        if (held && now - m_nMadVrStepAt < 200) {
            return;
        }
        m_nMadVrStepAt = now;
        const int n = static_cast<int>(_countof(kMadVrSteps));
        const int cur = MadVrStepFor(valueIndex);
        int pos = 0;
        for (int i = 0; i < n; i++) {
            if (kMadVrSteps[i] == cur) {
                pos = i;
            }
        }
        pos = std::clamp(pos + dir, 0, n - 1);
        SetMadVrStepFor(valueIndex, kMadVrSteps[pos]);
        Render();
        return;
    } else {
        return; // the mini-view icon: OK switches the view
    }
    RebuildKeepingMadVrFocus(r.data); // shows what madVR now reports; rows may appear / go
    const auto parts = MadVrParts(m_nFocus);
    if (!parts.empty() && std::find(parts.begin(), parts.end(), m_nMadVrPart) == parts.end()) {
        m_nMadVrPart = DefaultMadVrPart(parts);
        Render();
    }
}

// madVR chips: when the picked part changes (another part, another row, a row picked fresh or left) the old
// chip and its room shrink away while the new one grows, width-wise. How long that takes:
ULONGLONG CTvMenu::PartAnimMs()
{
    return kFocusFadeMs / 3; // ~50 ms at Normal; 0 with Animations Off
}

// 0..1 into the current change, eased; 1 when nothing is changing
float CTvMenu::PartEase() const
{
    const ULONGLONG ms = PartAnimMs();
    if (m_nPartAnimStart == 0 || ms == 0) {
        return 1.0f;
    }
    const float t = std::min(1.0f, static_cast<float>(GetTickCount64() - m_nPartAnimStart) / ms);
    return t * t * (3.0f - 2.0f * t);
}

// How picked `part` of row `row` is: the new one grows 0 -> 1, the old one shrinks 1 -> 0
float CTvMenu::PartPick(int row, int part) const
{
    const float e = PartEase();
    if (row == m_nPartAnimRow && part == m_nPartAnimCur && part >= 0) {
        return e;
    }
    if (row == m_nPartAnimPrevRow && part == m_nPartAnimPrev && part >= 0) {
        return 1.0f - e;
    }
    return 0.0f;
}

// How active row `row` is (its step size and mini-view icon show while active): grows when it becomes the
// active row, shrinks when it stops being it, stays while another part of it is picked
float CTvMenu::RowActive(int row) const
{
    const bool cur = row == m_nPartAnimRow && m_nPartAnimCur >= 0;
    const bool prev = row == m_nPartAnimPrevRow && m_nPartAnimPrev >= 0;
    const float e = PartEase();
    return cur ? (prev ? 1.0f : e) : prev ? 1.0f - e : 0.0f;
}

bool CTvMenu::PartAnimating() const
{
    return m_page == Page::MadVR && m_nPartAnimStart != 0 && GetTickCount64() - m_nPartAnimStart < PartAnimMs() + 20;
}

int CTvMenu::SliderIndex() const
{
    if (m_page != Page::MadVR || m_nMadVrPart < 0 || m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size())) {
        return -1;
    }
    const auto parts = MadVrParts(m_nFocus);
    const Row& r = m_rows[m_nFocus];
    const int valueIndex = r.data2 >= 0 ? r.data2 : r.data;
    const bool orderedList = MadVrDefs()[std::clamp(valueIndex, 0, MadVrSettingCount() - 1)].slider &&
                             std::find(parts.begin(), parts.end(), MvPartValue) != parts.end();
    if (!orderedList && std::find(parts.begin(), parts.end(), MvPartStep) == parts.end()) { // numbers (they have a step size) and ordered lists
        return -1;
    }
    return valueIndex;
}

// madVR settings whose value OK lists: names (3 or more) without a slider
bool CTvMenu::MadVrHasList(int index)
{
    const MadVrSettingDef& d = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)];
    return (d.kind == MvKind::List && !d.slider && d.listValues.size() >= 3) || (d.kind == MvKind::Choice && d.values.size() >= 3);
}

bool CTvMenu::IsRangeRow(const Row& row)
{
    if (row.faded || row.toggle >= 0) {
        return false;
    }
    if (row.kind == RowKind::Option) {
        return CTvMode::IsRange(static_cast<TvOpt>(row.data));
    }
    return row.kind == RowKind::LavSetting && LavDefs()[row.data].kind == LvKind::Int;
}

int CTvMenu::SliderKey() const
{
    if (m_page == Page::MadVR) {
        return SliderIndex();
    }
    if (m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size()) || !IsRangeRow(m_rows[m_nFocus])) {
        return -1;
    }
    const Row& r = m_rows[m_nFocus];
    return (r.kind == RowKind::Option ? kSliderOpt : kSliderLav) + r.data;
}

float CTvMenu::SliderPosFor(int key)
{
    if (key >= kSliderLav) {
        const LavDef& d = LavDefs()[key - kSliderLav];
        int v = 0;
        CComPtr<IBaseFilter> pBF = LavFilter(d.page == 1);
        if (!pBF || !d.get(pBF, v)) {
            return 0.0f;
        }
        return std::clamp((v - d.minV) / static_cast<float>(std::max(1, d.maxV - d.minV)), 0.0f, 1.0f);
    }
    if (key >= kSliderOpt) {
        // by position in the option's list (some lists aren't evenly spaced); a value set elsewhere lies between two
        const auto vals = CTvMode::ChoiceValues(static_cast<TvOpt>(key - kSliderOpt));
        const int n = static_cast<int>(vals.size()), cur = CTvMode::Get(static_cast<TvOpt>(key - kSliderOpt));
        if (n < 2) {
            return 0.0f;
        }
        float idx = cur <= vals.front() ? 0.0f : static_cast<float>(n - 1);
        for (int i = 0; i + 1 < n; i++) {
            if (cur >= vals[i] && cur <= vals[i + 1]) {
                idx = i + (vals[i + 1] > vals[i] ? (cur - vals[i]) / static_cast<float>(vals[i + 1] - vals[i]) : 0.0f);
                break;
            }
        }
        return idx / (n - 1);
    }
    CStringW cur;
    return MadVrGet(key, cur) ? SliderPos(key, _wtoi(cur)) : 0.0f;
}

bool CTvMenu::SliderSetFrom(int key, float pos)
{
    pos = std::clamp(pos, 0.0f, 1.0f);
    if (key >= kSliderLav) {
        const int def = key - kSliderLav;
        const LavDef& d = LavDefs()[def];
        int cur = 0;
        CComPtr<IBaseFilter> pBF = LavFilter(d.page == 1);
        if (!pBF || !d.get(pBF, cur)) {
            return false;
        }
        const int step = std::max(1, d.step);
        const int v = std::clamp(static_cast<int>(std::lround((d.minV + pos * (d.maxV - d.minV)) / step)) * step, d.minV, d.maxV);
        if (v == cur) {
            return false;
        }
        LavSet(def, v);
        BuildRows();
        for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
            if (m_rows[i].kind == RowKind::LavSetting && m_rows[i].data == def) {
                m_nFocus = i;
            }
        }
        return true;
    }
    if (key >= kSliderOpt) {
        const TvOpt opt = static_cast<TvOpt>(key - kSliderOpt);
        const auto vals = CTvMode::ChoiceValues(opt);
        if (vals.size() < 2) {
            return false;
        }
        const int v = vals[static_cast<size_t>(std::lround(pos * (vals.size() - 1)))];
        if (v == CTvMode::Get(opt)) {
            return false;
        }
        CTvMode::Set(opt, v);
        BuildRows(); // same rows: the focus stays
        return true;
    }
    const int value = SliderValue(key, pos);
    CStringW cur;
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s || !MadVrGet(key, cur) || _wtoi(cur) == value) {
        return false;
    }
    s->SettingsSetInteger(MadVrPath(key), value); // applied right away, as Left / Right
    MvKeepOldLevel(s, MadVrPath(key), value);
    RebuildKeepingMadVrFocus(m_rows[m_nFocus].data);
    return true;
}

// Very wide ranges (nits up to 10000) give the low end more room: that's where the values in use are
static float SliderCurve(const MadVrSettingDef& d)
{
    return d.wide ? 3.0f : d.maxV - d.minV >= 2000 ? 2.0f : 1.0f;
}

float CTvMenu::SliderPos(int index, int value)
{
    const MadVrSettingDef& d = MadVrDefs()[index];
    if (d.kind == MvKind::List) {
        // an ordered list: by place in the list (a value not on it: the nearest)
        const int n = static_cast<int>(d.listValues.size());
        if (n < 2) {
            return 0.0f;
        }
        int best = 0;
        for (int i = 1; i < n; i++) {
            if (std::abs(d.listValues[i] - value) < std::abs(d.listValues[best] - value)) {
                best = i;
            }
        }
        return best / static_cast<float>(n - 1);
    }
    const float f = std::clamp((value - d.minV) / static_cast<float>(std::max(1, d.maxV - d.minV)), 0.0f, 1.0f);
    return std::pow(f, 1.0f / SliderCurve(d));
}

int CTvMenu::SliderValue(int index, float pos)
{
    const MadVrSettingDef& d = MadVrDefs()[index];
    pos = std::clamp(pos, 0.0f, 1.0f);
    if (d.kind == MvKind::List) {
        const int n = static_cast<int>(d.listValues.size());
        return n == 0 ? 0 : d.listValues[std::clamp(static_cast<int>(std::lround(pos * (n - 1))), 0, n - 1)];
    }
    if (pos <= 0.0f || pos >= 1.0f) {
        return pos <= 0.0f ? d.minV : d.maxV; // the ends are reachable whatever the step
    }
    const float v = d.minV + std::pow(pos, SliderCurve(d)) * (d.maxV - d.minV);
    const int picked = MadVrStepFor(index);
    const int step = std::max(1, picked > 0 ? picked : v >= d.bigFrom ? d.bigStep : d.step);
    return std::clamp(static_cast<int>(std::lround(v / step)) * step, d.minV, d.maxV);
}

// Over the bar (below the row's value and icons, so a click meant for those never lands on it)
bool CTvMenu::HitSlider(POINT pt) const
{
    const RECT& s = m_hitSlider;
    const int room = (s.bottom - s.top) / 2; // past the ends
    return s.bottom > s.top && pt.x >= s.left - room && pt.x <= s.right + room && pt.y >= s.top && pt.y < s.bottom;
}

void CTvMenu::DragSlider(int x, bool force)
{
    const int index = m_nDragSlider;
    if (index < 0 || index != SliderKey() || m_nDragX1 <= m_nDragX0) {
        m_nDragSlider = -1; // the row changed meanwhile (a key)
        m_bDragSliderPending = false;
        return;
    }
    m_nDragSliderX = x;
    const ULONGLONG now = GetTickCount64();
    // A madVR value is written at most 10 times a second while dragging (each write makes madVR apply and
    // save its settings, whatever it does with them); TV options and LAV numbers 30 times. The knob follows
    // the mouse in between (DrawSlider), drawn at most ~30 times a second; the release writes the exact value.
    const ULONGLONG writeMs = index < kSliderOpt ? 100 : 33;
    if (!force && now - m_nDragSliderAt < writeMs) {
        m_bDragSliderPending = true; // the tick catches up
        if (now - m_nLastRender >= 33) {
            Render();
        }
        return;
    }
    m_bDragSliderPending = false;
    if (SliderSetFrom(index, (x - m_nDragX0) / static_cast<float>(m_nDragX1 - m_nDragX0))) {
        m_nDragSliderAt = now;
        if (index >= kSliderOpt) {
            ScrollFocusIntoView(); // the bar's height changes how long the list can be
            Render(); // madVR rows draw from RebuildKeepingMadVrFocus
        }
    }
}

void CTvMenu::DrawSlider(const RECT& row, COLORREF rowBg, int pad, int panelX, int panelY)
{
    const int index = SliderKey();
    if (index < 0) {
        m_nSliderShown = -1;
        return;
    }
    // Dragging it: the knob sits under the mouse (no easing, so no extra frames); otherwise it eases to the value
    const bool dragged = m_nDragSlider == index && m_nDragX1 > m_nDragX0;
    const float target = dragged ? std::clamp((m_nDragSliderX - m_nDragX0) / static_cast<float>(m_nDragX1 - m_nDragX0), 0.0f, 1.0f)
                                 : SliderPosFor(index);
    if (dragged && index == m_nSliderShown) {
        m_fSliderPos = target;
    }
    const float anim = CTvMode::AnimScale();
    const ULONGLONG now = GetTickCount64();
    if (index != m_nSliderShown) { // another setting: its bar fades in, the knob in place
        m_nSliderShown = index;
        m_fSliderPos = target;
        m_fSliderShow = m_fSliderHot = 0.0f;
        m_bSliderMoving = false;
    }
    const float ms = m_bSliderMoving ? static_cast<float>(std::min<ULONGLONG>(now - m_nSliderStepAt, 50)) : 0.0f;
    const float step = anim <= 0.0f ? 1.0f : 1.0f - std::exp(-ms / (40.0f * anim));
    m_nSliderStepAt = now;
    m_bSliderMoving = false;
    auto ease = [&](float& v, float to, float close) {
        v += (to - v) * step;
        if (std::abs(to - v) < close) {
            v = to;
        } else {
            m_bSliderMoving = true;
        }
    };
    ease(m_fSliderPos, target, 0.0005f);
    ease(m_fSliderShow, 1.0f, 0.01f);
    ease(m_fSliderHot, (m_bSliderHover || m_nDragSlider >= 0) ? 1.0f : 0.0f, 0.01f);
    if (m_bSliderMoving) {
        m_bDirty = true; // next frame
    }

    CDibCanvas& canvas = *g_content[SlotPanel]; // what RenderPanel draws on
    const float h = static_cast<float>(row.bottom - row.top);
    const float x0 = static_cast<float>(row.left + pad), x1 = static_cast<float>(row.right - pad);
    const float cy = row.bottom + SliderDrop(row.bottom - row.top) * m_fSliderShow - h * 0.1f, x = x0 + (x1 - x0) * m_fSliderPos;
    const float half = std::max(1.0f, h * (0.032f + 0.012f * m_fSliderHot));
    auto bar = [&](float l, float r, COLORREF c) {
        if (r - l > 0.5f) {
            canvas.FillRoundPolyAA({ { l, cy - half }, { r, cy - half }, { r, cy + half }, { l, cy + half } }, half, Mix(rowBg, c, m_fSliderShow));
        }
    };
    bar(x0, x1, Mix(rowBg, kTextColor, 0.28f));
    bar(x0, x, kTextColor);
    canvas.FillCircleAA(x, cy, h * (0.095f + 0.045f * m_fSliderHot), Mix(rowBg, kTextColor, m_fSliderShow));
    const float hiBottom = row.bottom + SliderDrop(row.bottom - row.top) * m_fSliderShow; // the highlight's bottom edge
    m_hitSlider = { panelX + static_cast<LONG>(x0), panelY + static_cast<LONG>(row.bottom - h * 0.12f), panelX + static_cast<LONG>(x1),
                    panelY + static_cast<LONG>(std::lround(std::max(hiBottom, cy + half) + 3.0f)) }; // a little past the edge
}

// Left / Right in a two-column page: the nearest row of the other column
void CTvMenu::MoveColumn(int dir, bool render)
{
    if (!m_bTwoColumns || m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size())) {
        return;
    }
    const int col = m_rows[m_nFocus].col + dir;
    const int line = m_rows[m_nFocus].line;
    int best = -1;
    int bestD = INT_MAX;
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].col == col && !IsSkipped(m_rows[i]) && std::abs(m_rows[i].line - line) < bestD) {
            bestD = std::abs(m_rows[i].line - line);
            best = i;
        }
    }
    if (best < 0) {
        return;
    }
    m_nFocus = best;
    const int l = m_rows[best].line;
    const int oldScroll = m_nScroll;
    if (l < m_nScroll) {
        m_nScroll = l;
    } else if (l >= m_nScroll + MaxRows()) {
        m_nScroll = l - MaxRows() + 1;
    }
    if (m_nScroll != oldScroll) {
        ShowScrollbar();
    }
    if (render) {
        Render();
    }
}

// Mini view: the settings as one list - down the left column, then the right one (headings and
// settings that don't apply now left out). The setting before / after `row`, or -1.
int CTvMenu::CompactNeighbour(int row, int dir) const
{
    std::vector<int> order;
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::MadVrSetting && (!IsSkipped(m_rows[i]) || i == row)) {
            order.push_back(i);
        }
    }
    std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
        return m_rows[a].col != m_rows[b].col ? m_rows[a].col < m_rows[b].col : m_rows[a].line < m_rows[b].line;
    });
    const auto it = std::find(order.begin(), order.end(), row);
    if (it == order.end()) {
        return -1;
    }
    const int pos = static_cast<int>(it - order.begin()) + dir; // dir: how many settings on (+) / back (-)
    return (pos >= 0 && pos < static_cast<int>(order.size())) ? order[pos] : -1;
}

// Mini view Up / Down: the next setting of the one list; the neighbours show for a moment
void CTvMenu::MoveCompact(int dir)
{
    const int next = CompactNeighbour(m_nFocus, dir);
    if (next >= 0) {
        m_nFocus = next;
        CarryMadVrPart();
        ScrollFocusIntoView(); // where it is when the full list comes back
        if (m_fCarousel > 0.0f && CTvMode::AnimScale() > 0.0f) {
            // roll: everything starts one place back and eases to rest (only while the others show)
            m_fCarouselSlide = std::clamp(m_fCarouselSlide + static_cast<float>(dir > 0 ? 1 : -1), -1.0f, 1.0f);
        }
    }
    m_nCarouselShow = GetTickCount64();
    m_rowFade.valid = false;
    Render();
}

bool CTvMenu::CarouselWanted(ULONGLONG now) const
{
    return m_bMadVrCompact && m_page == Page::MadVR && m_nCarouselShow != 0 &&
           now - m_nCarouselShow < 2000;
}

// Mouse on a madVR row: a click on another row starts editing it; on the edited row, a click on
// a part picks it, the small down / up triangles of the picked part change it, the icon switches
// the mini view, anywhere else ends editing.
bool CTvMenu::MadVrClick(int row, POINT pt)
{
    if (m_page == Page::MadVR && row >= 0 && row < static_cast<int>(m_rows.size()) && m_rows[row].kind == RowKind::MadVrModeTags) {
        // Tags: click picks one, a second click shows the x, a click on a tag with the x removes it
        for (const auto& ht : m_hitTags) {
            if (PtInRect(&ht.first, pt)) {
                if (m_nFocus == row && ht.second == m_nModeTag) {
                    if (m_bModeTagArmed) {
                        HandleModeTagKey(VK_RETURN, false); // removes it
                    } else {
                        m_bModeTagArmed = true;
                        Render();
                    }
                } else {
                    m_nFocus = row;
                    m_nModeTag = ht.second;
                    m_bModeTagArmed = false;
                    m_rowFade.valid = false;
                    Render();
                }
                return true;
            }
        }
        return true; // between tags: nothing
    }
    if (m_page != Page::MadVR || row < 0 || row >= static_cast<int>(m_rows.size()) || m_rows[row].kind != RowKind::MadVrSetting) {
        return false;
    }
    m_nMadVrCarry = -1;
    m_nCarouselShow = 0;
    // a value that is a list of names (MadVrHasList): a click makes the row active on it, a click on it then opens the list, as OK does
    auto listOf = [this](int r) {
        if (m_bMadVrCompact || r < 0 || r >= static_cast<int>(m_rows.size())) {
            return false;
        }
        return MadVrHasList(m_rows[r].data2 >= 0 ? m_rows[r].data2 : m_rows[r].data);
    };
    for (const auto& hp : m_hitMadVrParts) {
        // the switch of an on / off + value row: a click flips it (focused, editing or not)
        if (hp.second >= kHitSwitchBase && hp.second < kHitValueBase && PtInRect(&hp.first, pt)) {
            m_nFocus = hp.second - kHitSwitchBase;
            ToggleMadVrOnOff();
            return true;
        }
        // the value of a row that isn't active: make it active on the value and start changing it at once
        if (hp.second >= kHitValueBase && PtInRect(&hp.first, pt)) {
            m_nFocus = hp.second - kHitValueBase;
            m_nMadVrPart = MvPartValue;
            if (listOf(m_nFocus)) {
                m_bMadVrAdjust = true; // a list of names: this click starts changing it (arrows), the next one lists
                m_rowFade.valid = false;
                Render();
                return true;
            }
            m_bMadVrAdjust = true;
            m_rowFade.valid = false;
            Render();
            return true;
        }
    }
    if (m_rows[row].toggle >= 0) {
        // a plain on / off (a switch): a click anywhere on the row flips it, as OK does
        if (!m_rows[row].faded) {
            m_nFocus = row;
            Activate();
        }
        return true;
    }
    if (row != m_nFocus || m_nMadVrPart < 0) {
        m_nFocus = row;
        StartMadVrEdit();
        return true;
    }
    for (const auto& hp : m_hitMadVrParts) {
        if (PtInRect(&hp.first, pt)) {
            if (hp.second == kHitTriDown || hp.second == kHitTriUp) {
                MadVrEditStep(hp.second == kHitTriUp ? 1 : -1); // the triangles (listed first)
            } else if (hp.second == MvPartMini) {
                m_nMadVrPart = hp.second;
                SetMadVrCompact(!m_bMadVrCompact);
            } else if (hp.second != m_nMadVrPart) {
                const auto parts = MadVrParts(row);
                if (std::find(parts.begin(), parts.end(), hp.second) == parts.end()) {
                    return true; // faded (needs the on / off on): can't be picked
                }
                m_nMadVrPart = hp.second; // the value or step size itself: picks it and starts changing it
                m_bMadVrAdjust = (hp.second == MvPartValue || hp.second == MvPartStep); // (a list of names: the next click lists)
                Render();
            } else if (hp.second == MvPartValue && listOf(row) && m_bMadVrAdjust) {
                OpenChoices(m_rows[row]); // a list of names being changed: a click on it again opens the whole list
            } else if (hp.second == MvPartValue && listOf(row)) {
                m_bMadVrAdjust = true; // picked but not changing: start changing it (arrows)
                Render();
            } else if ((hp.second == MvPartValue || hp.second == MvPartStep) && !m_bMadVrAdjust) {
                m_bMadVrAdjust = true; // the picked value again: start changing it (while changing, a click does nothing)
                Render();
            }
            return true;
        }
    }
    if (m_bMadVrCompact) {
        // mini view: only its icon (or Back) goes to the full list; a click elsewhere on the strip just stops
        // changing the setting, as the first Back does
        m_nMadVrPart = -1;
        m_bMadVrAdjust = false;
        m_rowFade.valid = false;
        Render();
        return true;
    }
    EndMadVrEdit();
    return true;
}

bool CTvMenu::NothingToPickAbove(int row) const
{
    return std::none_of(m_rows.begin(), m_rows.begin() + row, [&](const Row& r) { return !IsSkipped(r) && r.col == m_rows[row].col; });
}

void CTvMenu::ScrollFocusIntoView()
{
    if (m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size())) {
        return;
    }
    const int l = m_rows[m_nFocus].line;
    const int oldScroll = m_nScroll;
    if (l < MaxRows() && NothingToPickAbove(m_nFocus)) {
        m_nScroll = 0; // with the headings and notes above it
    } else if (l < m_nScroll) {
        m_nScroll = l;
    } else if (l >= m_nScroll + MaxRows()) {
        m_nScroll = l - MaxRows() + 1;
    }
    if (m_nScroll != oldScroll) {
        ShowScrollbar();
    }
}

// Display modes tags: Left / Right pick a mode (across lines), Up / Down move between lines (and
// out to the buttons), OK shows an x on the tag, OK again removes it, Back hides the x again.
bool CTvMenu::HandleModeTagKey(UINT vk, bool isRepeat)
{
    const Row r = m_rows[m_nFocus];
    const int total = static_cast<int>(m_madVrModes.size());
    auto focusTag = [&](int tag) {
        m_nModeTag = std::clamp(tag, 0, std::max(0, total - 1));
        for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
            if (m_rows[i].kind == RowKind::MadVrModeTags && m_nModeTag >= m_rows[i].data && m_nModeTag < m_rows[i].data + m_rows[i].data2) {
                m_nFocus = i;
            }
        }
        ScrollFocusIntoView();
    };
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT: {
            const int t = std::clamp(m_nModeTag + (vk == VK_RIGHT ? 1 : -1), 0, std::max(0, total - 1));
            if (t != m_nModeTag || m_bModeTagArmed) {
                m_bModeTagArmed = false;
                focusTag(t);
                m_rowFade.valid = false;
                Render();
            }
            return true;
        }
        case VK_UP:
        case VK_DOWN: {
            const int col = std::clamp(m_nModeTag - r.data, 0, std::max(0, r.data2 - 1));
            m_bModeTagArmed = false;
            Move(vk == VK_DOWN ? 1 : -1);
            if (m_rows[m_nFocus].kind == RowKind::MadVrModeTags) {
                m_nModeTag = std::min(m_rows[m_nFocus].data + col, m_rows[m_nFocus].data + m_rows[m_nFocus].data2 - 1);
                Render();
            }
            return true;
        }
        case VK_RETURN:
            if (!isRepeat && m_nModeTag < total) {
                if (!m_bModeTagArmed) {
                    m_bModeTagArmed = true; // the x shows; OK again removes
                    Render();
                } else {
                    auto list = m_madVrModes;
                    list.erase(list.begin() + m_nModeTag);
                    m_bModeTagArmed = false;
                    if (!MadVrSetModes(list)) {
                        m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"madVR didn't take the change - nothing was removed"), 3000);
                    }
                    BuildRows();
                    if (m_madVrModes.empty()) {
                        m_nFocus = 0;
                        ScrollFocusIntoView();
                    } else {
                        focusTag(std::min(m_nModeTag, static_cast<int>(m_madVrModes.size()) - 1));
                    }
                    m_rowFade.valid = false;
                    Render();
                }
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (m_bModeTagArmed) {
                if (!isRepeat) {
                    m_bModeTagArmed = false;
                    Render();
                }
                return true;
            }
            return false; // back out of the submenu as usual
        default:
            return false;
    }
}

bool CTvMenu::HandleMadVrKey(UINT vk, bool isRepeat)
{
    if (m_rows.empty()) {
        return false;
    }
    if (m_rows[m_nFocus].kind == RowKind::MadVrModeTags) {
        return HandleModeTagKey(vk, isRepeat);
    }
    if (m_nMadVrSub == MvModes && m_nMadVrPart < 0 && (vk == VK_DOWN || vk == VK_UP)) {
        // from the buttons into the tags: start on the line's first tag
        Move(vk == VK_DOWN ? 1 : -1);
        if (m_rows[m_nFocus].kind == RowKind::MadVrModeTags) {
            m_nModeTag = m_rows[m_nFocus].data;
            m_bModeTagArmed = false;
            Render();
        }
        return true;
    }
    // A setting row: OK makes it active (Left / Right then pick its part: value, switch, step size,
    // mini-view icon); OK on the value or step size changes it with Left / Right, OK on the switch flips
    // it, OK on the icon switches the view. Up / Down always go on to the next setting; a picked value
    // stays picked there (CarryMadVrPart) until another part is picked or changing it ends.
    const bool active = m_nMadVrPart >= 0 && m_rows[m_nFocus].kind == RowKind::MadVrSetting;
    if (vk != VK_UP && vk != VK_DOWN) {
        if (!(active && m_bMadVrAdjust && (vk == VK_LEFT || vk == VK_RIGHT))) {
            m_nMadVrCarry = -1;
        }
        if (active) {
            m_nCarouselShow = 0;
        }
    }
    if (!active) {
        m_nMadVrPart = -1;
        m_bMadVrAdjust = false;
        if (m_bMadVrCompact) {
            if (vk == VK_UP || vk == VK_DOWN) {
                MoveCompact(vk == VK_DOWN ? 1 : -1); // one list, whatever the columns
                return true;
            }
            if (vk == VK_LEFT || vk == VK_RIGHT) {
                return true; // no columns in the mini view
            }
            return false;
        }
        if (vk == VK_LEFT || vk == VK_RIGHT) {
            if (MadVrBySection() && m_rows[m_nFocus].kind != RowKind::Option && m_rows[m_nFocus].kind != RowKind::MadVrDevice) {
                MoveSection(vk == VK_RIGHT ? 1 : -1); // a long list: on to the next part
                return true;
            }
            const RowKind k = m_rows[m_nFocus].kind;
            if (!m_bTwoColumns && (k == RowKind::Option || k == RowKind::MadVrDevice)) {
                return false; // a value of its own (madVR build, display): Left / Right change it as usual
            }
            MoveColumn(vk == VK_RIGHT ? 1 : -1);
            return true;
        }
        return false; // Up / Down move, OK opens / activates, Back as usual
    }
    const auto parts = MadVrParts(m_nFocus);
    const int idx = static_cast<int>(std::find(parts.begin(), parts.end(), m_nMadVrPart) - parts.begin());
    const bool adjusting = MadVrAdjusting() && (m_nMadVrPart == MvPartValue || m_nMadVrPart == MvPartStep);
    switch (vk) {
        case VK_UP:
        case VK_DOWN:
            // always on to the next setting (CarryMadVrPart: what stays picked there)
            if (m_bMadVrCompact) {
                MoveCompact(vk == VK_DOWN ? 1 : -1);
                return true;
            }
            return false; // the list moves as usual
        case VK_LEFT:
        case VK_RIGHT: {
            if (adjusting) {
                MadVrEditStep(vk == VK_RIGHT ? 1 : -1, isRepeat);
                return true;
            }
            const int dir = vk == VK_RIGHT ? 1 : -1;
            if ((idx + dir < 0 || idx + dir >= static_cast<int>(parts.size())) && m_bTwoColumns && !m_bMadVrCompact) {
                // past the last part on that side: on to the other column's row on the same line, still active,
                // entering on its nearest part (from the left its leftmost, from the right its rightmost); a row
                // with nothing to pick (a plain switch) is only highlighted, as with Up / Down
                const int before = m_nFocus;
                MoveColumn(dir, false); // drawn once below, with the new row's part
                if (m_nFocus != before) {
                    const auto there = MadVrParts(m_nFocus);
                    m_nMadVrPart = there.empty() ? -1 : (dir > 0 ? there.front() : there.back());
                    m_bMadVrAdjust = false;
                    m_nMadVrCarry = -1;
                    m_rowFade.valid = false;
                }
                Render();
                return true;
            }
            const int next = std::clamp(idx + dir, 0, static_cast<int>(parts.size()) - 1);
            if (next < static_cast<int>(parts.size()) && parts[next] != m_nMadVrPart) {
                m_nMadVrPart = parts[next];
                Render();
            }
            return true;
        }
        case VK_RETURN:
            if (!isRepeat) {
                if (m_nMadVrPart == MvPartToggle) {
                    ToggleMadVrOnOff();
                } else if (m_nMadVrPart == MvPartMini) {
                    SetMadVrCompact(!m_bMadVrCompact); // mini view on / off
                } else if (m_nMadVrPart == MvPartValue && !m_bMadVrCompact &&
                           MadVrHasList(m_rows[m_nFocus].data2 >= 0 ? m_rows[m_nFocus].data2 : m_rows[m_nFocus].data)) {
                    OpenChoices(m_rows[m_nFocus]); // a list of names (3 or more, no slider): all of them to pick from
                } else if (!m_bMadVrAdjust) {
                    m_bMadVrAdjust = true; // start changing the value (step size); while changing, OK does nothing: Back stops
                    Render();
                }
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat && adjusting) {
                m_bMadVrAdjust = false; // stop changing it; the row stays active
                Render();
                return true;
            }
            if (!isRepeat) {
                if (m_bMadVrCompact) {
                    // mini view: first Back stops editing but stays small, so Up / Down roll
                    // through the settings (OK edits again); the next Back returns to the list
                    m_nMadVrPart = -1;
                    m_rowFade.valid = false;
                    Render();
                } else {
                    EndMadVrEdit();
                }
            }
            return true;
        default:
            return false;
    }
}

std::vector<std::pair<int, CStringW>> CTvMenu::MadVrChangedFromDefault(int sub)
{
    std::vector<std::pair<int, CStringW>> out;
    const auto& defs = MadVrDefs();
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        const bool ourSwitch = defs[i].kind == MvKind::Bool && defs[i].zeroOff; // the same number as its value row
        const LPCWSTR def = (defs[i].sub == sub && defs[i].kind != MvKind::Heading && !ourSwitch) ? (defs[i].normal ? defs[i].normal : MadVrDefault(defs[i].id)) : nullptr;
        CStringW cur;
        const bool seen = std::any_of(out.begin(), out.end(), [&](const auto& o) { return wcscmp(defs[o.first].id, defs[i].id) == 0; }); // algorithm + variant
        if (def && !seen && MadVrGet(i, cur) && cur.CompareNoCase(def) != 0) { // also those hidden right now; not what this madVR doesn't have
            out.push_back({ i, def });
        }
    }
    return out;
}

void CTvMenu::MadVrSetRaw(int index, const CStringW& raw)
{
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s) {
        return;
    }
    const CStringW path = MadVrPath(index);
    switch (MadVrDefs()[index].kind) {
        case MvKind::Bool: s->SettingsSetBoolean(path, raw == L"true" ? TRUE : FALSE); break;
        case MvKind::Int:
        case MvKind::List:
            if (MadVrDefs()[index].boolList) {
                s->SettingsSetBoolean(path, _wtoi(raw) != 0);
                break;
            }
            s->SettingsSetInteger(path, _wtoi(raw));
            MvKeepOldLevel(s, path, _wtoi(raw));
            break;
        case MvKind::Choice:
        case MvKind::Key:
        case MvKind::Folder: s->SettingsSetString(path, raw); break;
        default: break;
    }
}

// The reset row: OK asks (how many settings would change), OK again resets, then OK undoes it
void CTvMenu::MadVrResetPage()
{
    if (!m_madVrUndo.empty()) {
        for (const auto& u : m_madVrUndo) {
            MadVrSetRaw(u.first, u.second);
        }
        m_madVrUndo.clear();
        m_bResetArmed = false;
        m_strMadVrReset = L"The previous values are back";
    } else {
        const auto changes = MadVrChangedFromDefault(m_nMadVrSub);
        if (changes.empty()) {
            m_bResetArmed = false;
            m_strMadVrReset = L"Already at madVR's defaults";
        } else if (!m_bResetArmed) {
            m_bResetArmed = true;
            m_strMadVrReset.Format(changes.size() == 1 ? TvFmt(L"Press OK again to reset %d setting") : TvFmt(L"Press OK again to reset %d settings"), static_cast<int>(changes.size()));
        } else {
            m_bResetArmed = false;
            for (const auto& c : changes) {
                CStringW before;
                if (MadVrGet(c.first, before)) {
                    m_madVrUndo.push_back({ c.first, before });
                    MadVrSetRaw(c.first, c.second);
                }
            }
            m_strMadVrReset = L"Reset done: OK to undo";
        }
    }
    BuildRows();
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) { // rows may have appeared or gone
        if (m_rows[i].kind == RowKind::MadVrReset) {
            m_nFocus = i;
        }
    }
    ScrollFocusIntoView();
    m_rowFade.valid = false;
    Render();
}

// madVR panel buttons
void CTvMenu::MadVrAction(int action)
{
    if (action >= MvActionAdd2160 && action <= MvActionClearModes) {
        // Display modes submenu: add a set of modes (no duplicates) or clear the list
        auto list = MadVrModesList();
        const size_t before = list.size();
        if (action == MvActionClearModes) {
            list.clear();
        } else {
            const auto add = MadVrModesFor(action);
            if (add.empty()) {
                return; // nothing this display offers there
            }
            for (const auto& m : add) {
                if (std::find(list.begin(), list.end(), m) == list.end()) {
                    list.push_back(m);
                }
            }
        }
        if (list.size() == before && action != MvActionClearModes) {
            m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"Already in madVR's list"), 2000);
            return;
        }
        const bool ok = MadVrSetModes(list);
        CStringW msg;
        if (ok) {
            msg.Format(TvFmt(L"madVR display modes: %d"), static_cast<int>(list.size()));
        } else {
            msg = TvText(L"madVR didn't take the list - nothing was changed");
        }
        m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, msg, 3000);
        const int focus = m_nFocus;
        BuildRows();
        m_nFocus = std::clamp(focus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
        Render();
        return;
    }
    if (action == MvActionFillModes) {
        // Hand madVR the list as text, the way its own window does, then read back what it stored.
        // Nothing else is touched; if madVR doesn't accept text for this value, the list stays as it was.
        CComQIPtr<IMadVRSettings> s(m_pMadVr);
        const CStringW want = MadVrModesAvailable();
        if (!s || m_strMadVrDevice.IsEmpty() || want.IsEmpty()) {
            return;
        }
        const bool ok = MadVrWriteDisplayModes(s, MadVrModesAvailableData());
        const CStringW got = MadVrModesInMadVr();
        CStringW msg;
        if (ok && got == want) {
            msg.Format(TvFmt(L"madVR display modes set: %s"), got.GetString());
        } else {
            msg = TvText(L"madVR didn't take the list - set it in madVR's window");
        }
        m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, msg, 4000);
        BuildRows();
        Render();
        return;
    }
    if (action == MvActionSettingsWindow) {
        // madVR's own settings window (madHcCtrl.exe next to the madVR filter this player loaded),
        // for the mouse; the overlay steps aside.
        HMODULE mod = GetModuleHandleW(L"madVR64.ax");
        if (!mod) {
            mod = GetModuleHandleW(L"madVR.ax");
        }
        wchar_t path[MAX_PATH] = L"";
        if (!mod || !GetModuleFileNameW(mod, path, MAX_PATH)) {
            m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"madVR's folder wasn't found"), 3000);
            return;
        }
        CStringW dir(path);
        dir = dir.Left(dir.ReverseFind(L'\\'));
        const CStringW exe = dir + L"\\madHcCtrl.exe";
        ForceClose();
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe, L"editLocalSettings", dir, SW_SHOWNORMAL)) <= 32) {
            m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"madVR's settings window couldn't be opened"), 3000);
        }
    }
}

// madVR's own key for its statistics ("Debug OSD"), empty when it has none
CStringW CTvMenu::MadVrStatsKey()
{
    const auto& defs = MadVrDefs();
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        CStringW key;
        if (defs[i].kind == MvKind::Key && wcscmp(defs[i].id, L"config\\keys\\keyDebugOsd") == 0 && MadVrGet(i, key)) {
            return key;
        }
    }
    return L"Ctrl+J";
}

void CTvMenu::ToggleMadVrStats()
{
    // Exactly like pressing the shortcut on the keyboard (Ctrl+J, or what is set in madVR): madVR toggles its statistics.
    // (The TV key hook ignores Ctrl combinations, so this reaches MPC-HC / madVR as usual.)
    const CStringW key = MadVrStatsKey();
    bool ctrl = false, alt = false, shift = false;
    UINT vk = 0;
    for (int mods = 0; mods < 8 && !vk; mods++) {
        ctrl = (mods & 1) != 0, alt = (mods & 2) != 0, shift = (mods & 4) != 0;
        for (UINT k = 1; k < 255 && !vk; k++) {
            if (!key.IsEmpty() && MadVrKeyName(k, ctrl, alt, shift).CompareNoCase(key) == 0) {
                vk = k;
            }
        }
    }
    if (!vk) {
        if (m_pMainFrame) {
            m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"madVR has no key for its statistics (Keyboard shortcuts > Debug OSD)"), 4000);
        }
        return;
    }
    std::vector<INPUT> in;
    const auto press = [&](UINT k, bool up) {
        INPUT i = {};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = static_cast<WORD>(k);
        i.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        in.push_back(i);
    };
    const std::pair<bool, UINT> modifiers[] = { { ctrl, VK_CONTROL }, { alt, VK_MENU }, { shift, VK_SHIFT } };
    for (const auto& k : modifiers) {
        if (k.first) {
            press(k.second, false);
        }
    }
    press(vk, false);
    press(vk, true);
    for (int i = _countof(modifiers) - 1; i >= 0; i--) {
        if (modifiers[i].first) {
            press(modifiers[i].second, true);
        }
    }
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

bool CTvMenu::HaveShaders()
{
    const auto& preset = AfxGetAppSettings().m_Shaders.GetCurrentPreset();
    return !preset.GetPreResize().empty() || !preset.GetPostResize().empty();
}

// MPC-HC's pixel shaders are in use (pre- or post-resize switch on, and the preset has some)
bool CTvMenu::ShadersOn(CMainFrame* pMainFrame)
{
    if (!pMainFrame) {
        return false;
    }
    const auto& preset = AfxGetAppSettings().m_Shaders.GetCurrentPreset();
    return (pMainFrame->m_shaders.m_bToggleShader && !preset.GetPreResize().empty()) ||
           (pMainFrame->m_shaders.m_bToggleShaderScreenSpace && !preset.GetPostResize().empty());
}

std::vector<CTvMenu::BarButton> CTvMenu::VisibleButtons()
{
    std::vector<BarButton> v;
    const bool hasChapters = !Instance().GetChapters().empty();
    for (const BarItem& it : BarLayout()) {
        if (it.on && it.id != BarButton::Separator && // separators aren't buttons
            (it.id != BarButton::Chapters || hasChapters) && // Chapters, Blu-ray playlists: only while there are some
            (it.id != BarButton::Playlists || Instance().HasPlaylists())) {
            v.push_back(it.id);
        }
    }
    return v;
}

std::vector<CTvMenu::Chapter> CTvMenu::GetChapters() const
{
    std::vector<Chapter> chapters;
    if (!m_pMainFrame || !m_pMainFrame->m_pCB) {
        return chapters;
    }
    const DWORD n = m_pMainFrame->m_pCB->ChapGetCount();
    for (DWORD i = 0; i < n; i++) {
        REFERENCE_TIME rt = 0;
        CComBSTR name;
        if (SUCCEEDED(m_pMainFrame->m_pCB->ChapGet(i, &rt, &name))) {
            chapters.push_back({ rt, CStringW(name) });
        }
    }
    std::sort(chapters.begin(), chapters.end(), [](const Chapter& a, const Chapter& b) { return a.rt < b.rt; });
    return chapters;
}

UINT CTvMenu::ExtraKey(bool back)
{
    return static_cast<UINT>(CTvMode::GetValue(back ? kExtraBackKeyName : kExtraOkKeyName, 0));
}

// The key that shows the control bar during playback (TV-only, a single key; 0 = none)
UINT CTvMenu::BarKey()
{
    return static_cast<UINT>(CTvMode::GetValue(kBarKeyName, VK_DOWN));
}

// No way to bring up the bar from the keyboard or on its own: then MPC-HC's right-click menu
// gets a "Show control bar" item (see PrepareContextMenu)
bool CTvMenu::NeedsBarFallback()
{
    return BarKey() == 0 && CPPageAccelTbl::MakeAccelShortcutLabel(ID_TV_MENU).IsEmpty() &&
           !CTvMode::IsOn(TvOpt::ShowOnStart) && !CTvMode::IsOn(TvOpt::ShowOnPause) && CTvMode::Get(TvOpt::ShowOnSeek) != 0;
}

void CTvMenu::PrepareContextMenu(CMainFrame* pMainFrame, CMenu* pMenu)
{
    if (!pMenu) {
        return;
    }
    CMPCThemeMenu* themed = DYNAMIC_DOWNCAST(CMPCThemeMenu, pMenu);
    auto del = [&](UINT item, UINT flags) { themed ? themed->DeleteMenu(item, flags) : pMenu->DeleteMenu(item, flags); };
    // Take off what was added last time (the item, then its separator, now at the top)
    if (pMenu->GetMenuState(ID_TV_MENU, MF_BYCOMMAND) != static_cast<UINT>(-1)) {
        del(ID_TV_MENU, MF_BYCOMMAND);
        if (pMenu->GetMenuItemCount() > 0 && (pMenu->GetMenuState(0, MF_BYPOSITION) & MF_SEPARATOR)) {
            del(0, MF_BYPOSITION);
        }
    }
    // Always offered in TV Mode with a file loaded (a mouse way to the bar, also
    // when no key brings it up)
    if (!AfxGetAppSettings().bTvMode || pMainFrame->GetLoadState() != MLS::LOADED) {
        return;
    }
    pMenu->InsertMenu(0, MF_BYPOSITION | MF_STRING, ID_TV_MENU, _T("Show control bar"));
    pMenu->InsertMenu(1, MF_BYPOSITION | MF_SEPARATOR);
    if (themed) {
        themed->fulfillThemeReqsItem(0);
        themed->fulfillThemeReqsItem(1);
    }
}

CStringW CTvMenu::KeyText(int actionId)
{
    // its MPC-HC key (or TV-only key), the arrows set for it, and the keys held for it ("Space, Right, hold Red")
    CStringW keys;
    for (const KeyBinding& b : KeyBindings(actionId)) {
        keys += keys.IsEmpty() ? b.label : (CStringW(L", ") + b.label);
    }
    return keys.IsEmpty() ? CStringW(L"Not set") : keys;
}

// What a hold of this action runs: an MPC-HC command itself; "Show the control bar" the TV menu
// command (it toggles the bar); the extra Back / OK keys can't have one
int CTvMenu::HoldCommand(int action)
{
    return action > 0 ? action : action == kBarKey ? ID_TV_MENU : 0;
}

std::vector<CTvMenu::KeyBinding> CTvMenu::KeyBindings(int action)
{
    std::vector<KeyBinding> v;
    if (action == kBarKey || action == kExtraBackKey || action == kExtraOkKey) {
        const UINT k = action == kBarKey ? BarKey() : ExtraKey(action == kExtraBackKey);
        if (k) {
            v.push_back({ 0, k, -1, VirtualKeyName(k) });
        }
    } else if (action > 0) {
        const CStringW mk = CStringW(CPPageAccelTbl::MakeAccelShortcutLabel(static_cast<UINT>(action)));
        if (!mk.IsEmpty()) {
            v.push_back({ 0, 0, -1, mk });
        }
        static const LPCWSTR kArrowNames[4] = { L"Left", L"Right", L"Up", L"Down" };
        for (int a = 0; a < 4; a++) {
            if (ArrowAction(a * 2) == action) {
                v.push_back({ 1, 0, a * 2, kArrowNames[a] });
            }
        }
        if (action == ID_TV_INFOCARD && CardOnUp() && ArrowAction(4) == kActPass && BarKey() != VK_UP) {
            v.push_back({ 3, 0, -1, CardOnUp(true) ? TvText(L"Up") : TvText(L"Up (paused)") });
        }
    }
    if (const int hold = HoldCommand(action)) {
        for (const auto& kv : HoldMap()) {
            if (kv.second == hold) {
                CStringW hold;
                hold.Format(TvFmt(L"Hold %s"), VirtualKeyName(kv.first).GetString());
                v.push_back({ 2, kv.first, -1, hold });
            }
        }
    }
    return v;
}

// An arrow an action no longer has: the control bar gets it back if it was the bar's before (and the bar has no key since)
void CTvMenu::GiveBarKeyBack(UINT vk)
{
    if (BarKey() == 0 && static_cast<UINT>(CTvMode::GetValue(kBarKeyTakenName, 0)) == vk) {
        CTvMode::SetValue(kBarKeyName, static_cast<int>(vk));
        CTvMode::SetValue(kBarKeyTakenName, 0);
    }
}

// Takes one key off an action (Button / key mapping > Edit)
void CTvMenu::RemoveBinding(int action, const KeyBinding& b)
{
    if (b.type == 0) {
        AssignKey(action, 0, 0); // its MPC-HC key, or the TV-only key
    } else if (b.type == 1) {
        SetArrowAction(b.slot, kArrowDefault); // the arrow goes back to its normal job
        GiveBarKeyBack(kArrowKeys[b.slot / 2]);
    } else if (b.type == 3) {
        CTvMode::SetValue(_T("CardOnUp"), 0);
        GiveBarKeyBack(VK_UP);
    } else {
        auto m = HoldMap();
        m.erase(b.vk);
        SaveHoldMap(m);
    }
}

std::vector<int> CTvMenu::KeyChoices(int action)
{
    std::vector<int> c = { kChoiceSet };
    if (HoldCommand(action)) {
        c.push_back(kChoiceHold);
    }
    if (KeyBindings(action).size() > 1) {
        c.push_back(kChoiceEdit); // several keys: take off just one
    }
    if (action == ID_TV_INFOCARD && CardOnUp() && ArrowAction(4) == kActPass && BarKey() != VK_UP) {
        c.push_back(CardOnUp(true) ? kChoicePaused : kChoiceAlways); // Up: only while paused, or while playing too
    }
    c.push_back(kChoiceClear);
    return c;
}

// Sets (vk != 0) or clears the key of an action. MPC-HC commands go into MPC-HC's own key
// table, exactly as Options > Keys does it (the same key is taken off any other command),
// and are saved right away. One key, one action across both: a TV-only key (bar, extra Back /
// OK) takes that plain key off any MPC-HC command (except the arrows, which TV Mode handles
// first anyway and Desktop Mode keeps), and an MPC-HC command's plain key clears a TV-only key.
void CTvMenu::AssignKey(int actionId, UINT vk, BYTE fVirt)
{
    const int tvIds[] = { kBarKey, kExtraBackKey, kExtraOkKey };
    const LPCTSTR tvNames[] = { kBarKeyName, kExtraBackKeyName, kExtraOkKeyName };
    const bool tvKey = (actionId == kExtraBackKey || actionId == kExtraOkKey || actionId == kBarKey);
    const bool plain = (fVirt & (FCONTROL | FSHIFT | FALT)) == 0;
    if (vk && plain) {
        for (int k = 0; k < 3; k++) { // the other TV-only keys
            if (tvIds[k] != actionId && static_cast<UINT>(CTvMode::GetValue(tvNames[k], tvIds[k] == kBarKey ? VK_DOWN : 0)) == vk) {
                CTvMode::SetValue(tvNames[k], 0);
            }
        }
    }
    if (tvKey) {
        if (actionId == kBarKey) {
            CTvMode::SetValue(kBarKeyTakenName, 0); // set or cleared on purpose
        }
        CTvMode::SetValue(actionId == kBarKey ? kBarKeyName : actionId == kExtraBackKey ? kExtraBackKeyName : kExtraOkKeyName,
                          static_cast<int>(vk));
        if (!vk || vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT) {
            return; // nothing to take off MPC-HC's commands
        }
    }
    CAppSettings& s = AfxGetAppSettings();
    for (POSITION pos = s.wmcmds.GetHeadPosition(); pos;) {
        wmcmd& wc = s.wmcmds.GetNext(pos);
        if (!tvKey && wc.cmd == static_cast<WORD>(actionId)) {
            wc.key = static_cast<WORD>(vk);
            wc.fVirt = vk ? fVirt : static_cast<BYTE>(FVIRTKEY | FNOINVERT);
        } else if (vk && wc.key == vk && (tvKey ? (wc.fVirt & (FCONTROL | FSHIFT | FALT)) == 0
                                                : (wc.fVirt & ~FNOINVERT) == (fVirt & ~FNOINVERT))) {
            wc.key = 0; // one key, one command
        }
    }
    // Rebuild the accelerator table (as CPPageAccelTbl::OnApply)
    if (s.hAccel) {
        DestroyAcceleratorTable(s.hAccel);
    }
    CAtlArray<ACCEL> accel;
    accel.SetCount(ACCEL_LIST_SIZE);
    int count = 0;
    for (POSITION pos = s.wmcmds.GetHeadPosition(); pos && count < ACCEL_LIST_SIZE;) {
        const ACCEL a = s.wmcmds.GetNext(pos);
        if (a.key > 0) {
            accel[count++] = a;
        }
    }
    s.hAccel = CreateAcceleratorTable(accel.GetData(), count);
    if (CMainFrame* pMainFrame = AfxGetMainFrame()) {
        pMainFrame->m_hAccelTable = s.hAccel;
    }
    s.SaveSettings();
}

// Remote keys submenu, waiting for a key: the next key press is assigned to the action.
// Back cancels, Delete clears; arrows and OK stay with the menus.
bool CTvMenu::HandleKeyCapture(const MSG* pMsg)
{
    if (m_nListenKey < 0 || (pMsg->message != WM_KEYDOWN && pMsg->message != WM_SYSKEYDOWN)) {
        return false;
    }
    if (pMsg->lParam & (1 << 30)) {
        return true; // the repeats of the OK that started this (or of a key already refused): not a new press
    }
    const UINT vk = static_cast<UINT>(pMsg->wParam);
    switch (vk) {
        case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_LSHIFT: case VK_RSHIFT: case VK_LCONTROL:
        case VK_RCONTROL: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN: case VK_CAPITAL:
            return true; // modifiers alone: wait for the real key
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool plain = !ctrl && !shift && !alt;
    const int listened = std::clamp(m_nListenKey, 0, static_cast<int>(_countof(kKeyActions)) - 1);
    const int action = kKeyActions[listened].id;
    const bool extra = (action == kExtraBackKey || action == kExtraOkKey || action == kBarKey);

    const bool arrow = (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT);
    if (plain && (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK || (action != kExtraBackKey && ExtraKey(true) && vk == ExtraKey(true)))) {
        m_nListenKey = -1; // cancel (also with the remote's own Back: taken for this action, there would be none left)
        m_bListenHold = false;
    } else if (plain && vk == VK_DELETE) {
        ClearAction(action); // a keyboard's shortcut for "Clear"
        m_nListenKey = -1;
        m_bListenHold = false;
    } else if (plain && vk == VK_RETURN && !m_bListenHold) {
        m_strKeyMessage = L"OK is used by the menus";
        BuildRows();
        Render();
        return true;
    } else if (m_bListenHold) {
        // A hold: any single key, arrows and OK too (acts only while the bar and menus are hidden; a
        // short press keeps the key's normal job, e.g. OK play / pause)
        const int hold = HoldCommand(action);
        if (!plain || !hold) {
            m_strKeyMessage = L"Use a single key (no Ctrl / Shift / Alt)";
            BuildRows();
            Render();
            return true;
        }
        // Only holds change here: this action's old hold goes, and another action holding this key
        // loses it (one hold per key, one per action). Short presses (keys, arrows) stay as they are.
        auto m = HoldMap();
        for (auto it = m.begin(); it != m.end();) {
            it = (it->second == hold) ? m.erase(it) : std::next(it);
        }
        m[vk] = hold;
        SaveHoldMap(m);
        m_nListenKey = -1;
        m_bListenHold = false;
    } else if (plain && arrow && action > 0) {
        // An arrow for this action: used while no bar or menu is shown (the bar key, if it was this
        // arrow, gives way: one key, one action)
        if (action == ID_TV_INFOCARD && vk == VK_UP && !CardOnUp()) {
            CTvMode::SetValue(_T("CardOnUp"), 2); // first back to its default
            SetArrowAction(4, kArrowDefault);
        } else {
            SetArrowAction(ArrowIndex(vk) * 2, action);
        }
        if (BarKey() == vk) {
            CTvMode::SetValue(kBarKeyName, 0);
            CTvMode::SetValue(kBarKeyTakenName, static_cast<int>(vk)); // back to the bar when this action lets go of it
        }
        m_nListenKey = -1;
    } else if (plain && action == kBarKey && (vk == VK_UP || vk == VK_DOWN)) {
        AssignKey(action, vk, 0); // the bar key may be Up or Down (Left / Right seek, OK plays / pauses)
        m_nListenKey = -1;
    } else if (plain && arrow) {
        m_strKeyMessage = L"Arrows are used by the menus here";
        BuildRows();
        Render();
        return true;
    } else if (extra && !plain) {
        m_strKeyMessage = L"Use a single key (no Ctrl / Shift / Alt)";
        BuildRows();
        Render();
        return true;
    } else {
        BYTE fVirt = FVIRTKEY | FNOINVERT;
        fVirt |= ctrl ? FCONTROL : 0;
        fVirt |= shift ? FSHIFT : 0;
        fVirt |= alt ? FALT : 0;
        AssignKey(action, vk, fVirt);
        m_nListenKey = -1;
    }
    m_strKeyMessage.Empty();
    m_nLastInput = GetTickCount64();
    if (m_nKeyNew >= 0 && KeyBindings(action).empty()) { // just being added, cancelled: its choices again
        BuildRows();
        OpenKeyChoices(m_nKeyNew);
        Render();
        return true;
    }
    m_nKeyNew = -1;
    BuildRows();
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) { // another button may have lost its key, and its row with it
        if (m_rows[i].kind == RowKind::KeyRow && m_rows[i].data == listened) {
            m_nFocus = i;
        }
    }
    m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    ScrollFocusIntoView();
    Render();
    return true;
}

// The help line of a madVR keyboard shortcut: whether MPC-HC does something with the same key too
CStringW CTvMenu::MadVrKeyHelp(int index)
{
    CStringW key;
    MadVrGet(index, key);
    return MadVrKeyUse(key, index);
}

// `index`: the madVR shortcut it is for; -1 = a profile's, which can clash with those
CStringW CTvMenu::MadVrKeyUse(const CStringW& key, int index)
{
    CStringW help(L"OK: set or clear the key");
    if (!key.IsEmpty()) {
        const auto& defs = MadVrDefs();
        for (int i = 0; index < 0 && i < static_cast<int>(defs.size()); i++) {
            CStringW other;
            if (defs[i].kind == MvKind::Key && MadVrGet(i, other) && other.CompareNoCase(key) == 0) {
                help.Format(TvFmt(L"madVR uses this key too, for: %s"), TvText(MadVrLabel(i)));
                return help;
            }
        }
        const CAppSettings& s = AfxGetAppSettings();
        for (POSITION pos = s.wmcmds.GetHeadPosition(); pos;) {
            const wmcmd& wc = s.wmcmds.GetNext(pos);
            if (wc.key && key.CompareNoCase(MadVrKeyName(wc.key, (wc.fVirt & FCONTROL) != 0, (wc.fVirt & FALT) != 0, (wc.fVirt & FSHIFT) != 0)) == 0) {
                help.Format(TvFmt(L"MPC-HC uses this key too, for: %s"), CStringW(wc.GetName()).GetString());
                break;
            }
        }
    }
    return help;
}

// A key as madVR writes it in its settings ("Ctrl+Alt+Shift+Print"), empty for keys it has no name for
CStringW CTvMenu::MadVrKeyName(UINT vk, bool ctrl, bool alt, bool shift)
{
    static const std::map<UINT, LPCWSTR> names = { // its own spelling
        { VK_CANCEL, L"Break" }, { VK_BACK, L"Back" }, { VK_TAB, L"Tab" }, { VK_CLEAR, L"Clear" }, { VK_RETURN, L"Return" }, { VK_PAUSE, L"Pause" },
        { VK_ESCAPE, L"Esc" }, { VK_SPACE, L"Space" }, { VK_PRIOR, L"PageUp" }, { VK_NEXT, L"PageDown" }, { VK_END, L"End" }, { VK_HOME, L"Home" },
        { VK_LEFT, L"Left" }, { VK_UP, L"Up" }, { VK_RIGHT, L"Right" }, { VK_DOWN, L"Down" }, { VK_INSERT, L"Insert" }, { VK_DELETE, L"Delete" },
        { VK_HELP, L"Help" }, { VK_APPS, L"Apps" }, { VK_MULTIPLY, L"Multiply" }, { VK_ADD, L"Add" }, { VK_SUBTRACT, L"Substract" },
        { VK_DECIMAL, L"Decimal" }, { VK_DIVIDE, L"Divide" }, { VK_BROWSER_BACK, L"BrowserBack" }, { VK_BROWSER_FORWARD, L"BrowserForward" },
        { VK_BROWSER_REFRESH, L"BrowserRefresh" }, { VK_BROWSER_STOP, L"BrowserStop" }, { VK_BROWSER_SEARCH, L"BrowserSearch" },
        { VK_BROWSER_FAVORITES, L"BrowserFavorites" }, { VK_BROWSER_HOME, L"BrowserHome" }, { VK_VOLUME_MUTE, L"VolumeMute" },
        { VK_VOLUME_DOWN, L"VolumeDown" }, { VK_VOLUME_UP, L"VolumeUp" }, { VK_MEDIA_NEXT_TRACK, L"MediaNextTrack" },
        { VK_MEDIA_PREV_TRACK, L"MediaPrevTrack" }, { VK_MEDIA_STOP, L"MediaStop" }, { VK_MEDIA_PLAY_PAUSE, L"MediaPlayPause" },
        { VK_LAUNCH_MAIL, L"LaunchMail" }, { VK_LAUNCH_MEDIA_SELECT, L"LaunchMediaSelect" }, { VK_LAUNCH_APP1, L"LaunchApp1" }, { VK_LAUNCH_APP2, L"LaunchApp2" },
        { VK_PLAY, L"Play" }, { VK_ZOOM, L"Zoom" },
    };
    CStringW key;
    const auto it = names.find(vk);
    if (it != names.end()) {
        key = it->second;
    } else if ((vk >= L'0' && vk <= L'9') || (vk >= L'A' && vk <= L'Z')) {
        key = CStringW(static_cast<wchar_t>(vk));
    } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        key.Format(L"NumPad%d", static_cast<int>(vk - VK_NUMPAD0));
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        key.Format(L"F%d", static_cast<int>(vk - VK_F1 + 1));
    } else {
        return L"";
    }
    return CStringW(ctrl ? L"Ctrl+" : L"") + (alt ? L"Alt+" : L"") + (shift ? L"Shift+" : L"") + key;
}

// madVR's keyboard shortcuts page, waiting for a key: the next one pressed becomes the shortcut. Back cancels, OK or Delete clears;
// the arrows stay with the menus (all of these are free with Ctrl / Alt / Shift).
bool CTvMenu::HandleMadVrKeyCapture(const MSG* pMsg)
{
    if (pMsg->message != WM_KEYDOWN && pMsg->message != WM_SYSKEYDOWN) {
        return false;
    }
    if (pMsg->lParam & (1 << 30)) {
        return true; // a repeat: not a new press
    }
    const UINT vk = static_cast<UINT>(pMsg->wParam);
    switch (vk) {
        case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_LSHIFT: case VK_RSHIFT: case VK_LCONTROL:
        case VK_RCONTROL: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN: case VK_CAPITAL:
            return true; // modifiers alone: wait for the real key
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0, alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool plain = !ctrl && !shift && !alt;
    const auto& defs = MadVrDefs();
    const int index = std::clamp(m_nMadVrListen, 0, MadVrSettingCount() - 1);
    m_nLastInput = GetTickCount64();
    m_strKeyMessage.Empty();
    const bool ofProfile = !m_strListenId.IsEmpty(); // a profile's or a group's shortcut on the Profiles page
    const auto set = [&](const CStringW& key) {
        if (!ofProfile) {
            MadVrSetRaw(index, key);
        } else if (!CTvMadVrProfiles::SetText(m_pMadVr, m_profileGroup, m_strListenId == L"keyToggleProfiles" ? CStringW() : m_strProfile, m_strListenId, key)) {
            ProfileFailed();
        }
    };
    if (plain && (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK || (ExtraKey(true) && vk == ExtraKey(true)))) {
        m_nMadVrListen = -1; // cancel
    } else if (plain && (vk == VK_DELETE || vk == VK_RETURN || (ExtraKey(false) && vk == ExtraKey(false)))) {
        set(L"");
        m_nMadVrListen = -1;
    } else if (plain && (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT)) {
        m_strKeyMessage = L"Arrows are used by the menus here";
    } else {
        const CStringW key = MadVrKeyName(vk, ctrl, alt, shift);
        if (key.IsEmpty()) {
            m_strKeyMessage = L"madVR can't use this key";
        } else {
            if (ofProfile) { // one key, one profile of the group
                for (const auto& p : m_profileGroup.profiles) {
                    if (p.key.CompareNoCase(key) == 0) {
                        CTvMadVrProfiles::SetText(m_pMadVr, m_profileGroup, p.name, L"keyActivateProfile", L"");
                    }
                }
                if (m_profileGroup.key.CompareNoCase(key) == 0) {
                    CTvMadVrProfiles::SetText(m_pMadVr, m_profileGroup, L"", L"keyToggleProfiles", L"");
                }
            }
            for (int i = 0; !ofProfile && i < static_cast<int>(defs.size()); i++) { // one key, one action
                CStringW now;
                if (i != index && defs[i].kind == MvKind::Key && MadVrGet(i, now) && now.CompareNoCase(key) == 0) {
                    MadVrSetRaw(i, L"");
                }
            }
            set(key);
            m_nMadVrListen = -1;
        }
    }
    if (m_nMadVrListen < 0) {
        m_strListenId.Empty();
    }
    BuildRows();
    m_rowFade.valid = false;
    Render();
    return true;
}

// madVR's files & folders page: the folder window (keyboard and mouse), or no folder
void CTvMenu::PickMadVrFolder(int index, bool clear)
{
    CStringW now;
    if (!MadVrGet(index, now)) {
        return;
    }
    if (clear) {
        MadVrSetRaw(index, L"");
        return;
    }
    CFolderPickerDialog dlg(now, 0, m_pMainFrame);
    if (dlg.DoModal() == IDOK) {
        MadVrSetRaw(index, CStringW(dlg.GetPathName()));
    }
    m_nLastInput = GetTickCount64();
}

// madVR's long lists in one column: the panel itself and the keyboard shortcuts
bool CTvMenu::MadVrBySection() const
{
    return m_page == Page::MadVR && (m_nMadVrSub == MvRoot || m_nMadVrSub == MvKeys) && !m_bTwoColumns && !m_bMadVrCompact;
}

// Left / Right there: to the first row of the next / previous part
void CTvMenu::MoveSection(int dir)
{
    int rows = 0, best = 0; // selectable rows passed on the way, and where the part begins
    bool found = false;
    for (int i = m_nFocus + dir; i >= 0 && i < static_cast<int>(m_rows.size()); i += dir) {
        if (IsSkipped(m_rows[i])) {
            continue;
        }
        rows++;
        int above = i - 1;
        while (above >= 0 && m_rows[above].kind != RowKind::Heading && IsSkipped(m_rows[above])) {
            above--; // a line only shown at the top of a part, e.g. the display in use
        }
        if (above < 0 || m_rows[above].kind == RowKind::Heading) {
            best = rows;
            found = true;
            break;
        }
    }
    if (found) {
        Move(best * dir, false);
    }
}

void CTvMenu::SetVolumeFromX(int x)
{
    if (!m_pMainFrame || m_hitVolumeX1 <= m_hitVolumeX0) {
        return;
    }
    const int v = std::clamp((x - m_hitVolumeX0) * 100 / (m_hitVolumeX1 - m_hitVolumeX0), 0, 100);
    if (m_pMainFrame->IsMuted() && v > 0) {
        m_pMainFrame->SendMessage(WM_COMMAND, ID_VOLUME_MUTE); // dragging the level unmutes
    }
    m_pMainFrame->m_wndToolBar.m_volctrl.SetPosInternal(v); // MPC-HC's own volume (saved, API, OSD)
    m_nLastBarRender = 0; // redraw with the new level on the next tick
    m_bDirty = true;
}

CTvMenu& CTvMenu::Instance()
{
    static CTvMenu instance;
    return instance;
}

CTvMenu::~CTvMenu()
{
    // m_pOsd is normally released in OnCloseMedia; at static destruction time
    // madVR may already be gone, so only free our own GDI objects here.
    m_pOsd.Detach();
    m_pRawOsd.Detach();
    m_pHdrOsd.Detach();
    m_pShapeOsd.Detach();
    m_pSubShapeOsd.Detach();
    if (m_hbmPreview) {
        DeleteObject(m_hbmPreview);
    }
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
}

// ---------------------------------------------------------------------------
// Input

bool CTvMenu::PreTranslateMessage(CMainFrame* pMainFrame, const MSG* pMsg)
{
    if (!AfxGetAppSettings().bTvMode) {
        return false;
    }
    if (pMsg->message >= WM_MOUSEFIRST && pMsg->message <= WM_MOUSELAST) {
        return IsTargetWindow(pMainFrame, pMsg->hwnd) && HandleMouse(pMainFrame, pMsg);
    }
    if (pMsg->message == WM_HOTKEY) {
        return pMsg->hwnd == pMainFrame->m_hWnd && HandleHotKey(pMainFrame, pMsg);
    }
    if (m_bOpen && m_nListenKey >= 0 && IsTargetWindow(pMainFrame, pMsg->hwnd) && HandleKeyCapture(pMsg)) {
        return true; // Remote keys submenu: this key press is being assigned
    }
    if (m_bOpen && m_nMadVrListen >= 0 && IsTargetWindow(pMainFrame, pMsg->hwnd) && HandleMadVrKeyCapture(pMsg)) {
        return true; // the same on madVR's keyboard shortcuts page
    }
    if (IsTyping() && IsTargetWindow(pMainFrame, pMsg->hwnd) && HandleTypingInput(pMsg)) {
        return true; // a letter of the name or command line being typed
    }
    // After Back held down closed the menu: the rest of that key's repeats (until it's released)
    // must not reach MPC-HC, where Esc would leave fullscreen
    if (m_bSwallowBack) {
        const UINT k = static_cast<UINT>(pMsg->wParam);
        const bool backKey = k == VK_ESCAPE || k == VK_BACK || k == VK_BROWSER_BACK || (ExtraKey(true) && k == ExtraKey(true));
        if (backKey && pMsg->message == WM_KEYUP) {
            m_bSwallowBack = false;
            return true;
        }
        if (backKey && pMsg->message == WM_KEYDOWN && (pMsg->lParam & (1 << 30))) {
            return true;
        }
        if (pMsg->message == WM_KEYDOWN) {
            m_bSwallowBack = false; // another key: back to normal
        }
    }
    if (pMsg->message == WM_KEYUP && m_nGlideDir != 0) {
        m_nGlideDir = 0; // the held seek key was let go: the preview stops right there
    }
    if (pMsg->message == WM_KEYUP && m_bOkPending) {
        const UINT k = static_cast<UINT>(pMsg->wParam);
        if (k == VK_RETURN || (ExtraKey(false) && k == ExtraKey(false))) {
            ReleaseOk(); // a short OK on the bar: its normal action now
        }
    }
    if (pMsg->message == WM_KEYUP && m_nArrowPendingVk && static_cast<UINT>(pMsg->wParam) == m_nArrowPendingVk) {
        ReleaseArrow(); // an arrow with a hold action let go: its tap action now (if it wasn't held)
        return true;
    }
    if (pMsg->message == WM_KEYDOWN && m_bOpen && m_nArrowPendingVk && static_cast<UINT>(pMsg->wParam) == m_nArrowPendingVk &&
        (pMsg->lParam & (1 << 30)) && (m_page != Page::Pause || m_bArrowHoldDone)) { // (over the pause card it may still become a hold)
        m_nArrowLastKey = GetTickCount64();
        return true; // the rest of a hold that opened a menu: not moving around in it
    }
    if (pMsg->message != WM_KEYDOWN) {
        return false;
    }
    // Leave shortcuts with modifiers (Ctrl+..., Shift+...) to MPC-HC; Alt arrives as WM_SYSKEYDOWN.
    if ((GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_SHIFT) & 0x8000)) {
        return false;
    }
    if (!IsTargetWindow(pMainFrame, pMsg->hwnd)) {
        return false;
    }
    UINT vk = static_cast<UINT>(pMsg->wParam);
    const bool isRepeat = (pMsg->lParam & (1 << 30)) != 0; // key was already down: auto-repeat
    // Remote keys: extra keys for Back / OK act like Esc / Enter
    if (const UINT extraBack = ExtraKey(true); extraBack && vk == extraBack) {
        vk = VK_ESCAPE;
    } else if (const UINT extraOk = ExtraKey(false); extraOk && vk == extraOk) {
        vk = VK_RETURN;
    }

    // Back while the info card shows over the film: puts that away, nothing more
    if (!m_bOpen && (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK) && m_bStartInfoShown && !m_nStartInfoEndAt) {
        m_bStartInfoHeld = false;
        m_nStartInfoEndAt = GetTickCount64(); // fades out
        m_bSwallowBack = true;
        return true;
    }

    // Back with nothing open: instead of MPC-HC leaving fullscreen, a small menu with Exit, Enter / Exit
    // fullscreen and Restart player (with or without a file). The rest of that key press is swallowed.
    // TV option "Back with nothing open": 0 the power menu, 1 leave fullscreen, 2 exit the player.
    if (!m_bOpen && (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK)) {
        const int backAction = CTvMode::Get(TvOpt::BackAction);
        if (backAction == 1) {
            if (!pMainFrame->IsFullScreenMode()) {
                return false; // windowed: the key keeps its MPC-HC meaning
            }
            if (!isRepeat) {
                pMainFrame->PostMessage(WM_COMMAND, ID_VIEW_FULLSCREEN);
            }
            return true;
        }
        if (backAction == 2) {
            if (!isRepeat) {
                pMainFrame->PostMessage(WM_COMMAND, ID_FILE_EXIT);
            }
            return true;
        }
        if (!isRepeat && Open(pMainFrame, Page::Quit, Page::None)) {
            m_bSwallowBack = true;
        }
        return true;
    }

    if (!m_bOpen && pMainFrame->GetLoadState() != MLS::LOADED) {
        return false;
    }
    if (!m_bOpen || m_page == Page::Pause) { // the pause and info cards count as nothing shown
        NoteInput(); // a key with nothing shown (e.g. seeking): the pause screen waits again
        // A key with a hold action (Button / key mapping): a press waits; let go = what the key does
        // normally (ReleaseArrow), held 0.6 s = the hold action (the rest of that hold does nothing)
        if (vk != VK_ESCAPE && vk != VK_BACK && vk != VK_BROWSER_BACK) {
            const UINT raw = static_cast<UINT>(pMsg->wParam); // the key itself (its key-up ends the wait)
            if (const int hold = HoldFor(raw)) {
                m_pMainFrame = pMainFrame;
                const ULONGLONG now = GetTickCount64();
                if (isRepeat && m_nArrowPendingVk != raw) {
                    return true; // held since before (in a menu that is gone now): not a press of its own
                }
                if (!isRepeat) {
                    m_nArrowPendingVk = raw;
                    m_nArrowDownAt = now;
                    m_bArrowHoldDone = false;
                } else if (!m_bArrowHoldDone && now - m_nArrowDownAt >= 600) {
                    m_bArrowHoldDone = true;
                    pMainFrame->PostMessage(WM_COMMAND, static_cast<UINT>(hold));
                }
                m_nArrowLastKey = now;
                ArmArrowTimer();
                return true;
            }
        }
    }
    if (!m_bOpen) {
        // The control bar key (Button / key mapping; default Down). Another key set there gives
        // Down back its normal MPC-HC meaning.
        if (const UINT barKey = BarKey(); barKey && vk == barKey) {
            if (!Open(pMainFrame, Page::Bar, Page::None)) {
                return false; // the key keeps its normal meaning
            }
            return true;
        }
        switch (vk) {
            case VK_RETURN:
                // OK toggles play/pause. Pausing brings up the bar through OnPaused, like
                // every other way of pausing (mouse click, media key, toolbar).
                if (!isRepeat) {
                    pMainFrame->PostMessage(WM_COMMAND, ID_PLAY_PLAYPAUSE);
                }
                return true;
            case VK_LEFT:
            case VK_RIGHT:
            case VK_UP:
            case VK_DOWN: {
                // Arrows with no menu open: a command set for the arrow in Button / key mapping, else
                // Left / Right seek and Up / Down do what MPC-HC has on them (holds: see above)
                m_pMainFrame = pMainFrame;
                return RunArrowAction(ArrowAction(ArrowIndex(vk) * 2), vk, isRepeat, false);
            }
            default:
                return false;
        }
    }
    if (m_page == Page::Pause) {
        return HandleKeyDown(vk, isRepeat); // (counts as nothing shown)
    }
    // Delete is "Move to Recycle Bin" in MPC-HC: never for the film behind a menu
    return HandleKeyDown(vk, isRepeat) || IsRecycleKey(vk);
}

// The key (without Ctrl, Shift, Alt) of MPC-HC's "Move to Recycle Bin": Delete, or another one set in its options
bool CTvMenu::IsRecycleKey(UINT vk)
{
    const auto& cmds = AfxGetAppSettings().wmcmds;
    for (POSITION pos = cmds.GetHeadPosition(); pos;) {
        const wmcmd& wc = cmds.GetNext(pos);
        if (wc.cmd == ID_FILE_RECYCLE) {
            return wc.key == vk && (wc.fVirt & (FCONTROL | FSHIFT | FALT)) == 0;
        }
    }
    return false;
}

UINT CTvMenu::AppCommandOf(UINT vk)
{
    switch (vk) {
        case VK_MEDIA_PLAY_PAUSE: return APPCOMMAND_MEDIA_PLAY_PAUSE;
        case VK_MEDIA_STOP: return APPCOMMAND_MEDIA_STOP;
        case VK_MEDIA_NEXT_TRACK: return APPCOMMAND_MEDIA_NEXTTRACK;
        case VK_MEDIA_PREV_TRACK: return APPCOMMAND_MEDIA_PREVIOUSTRACK;
        case VK_VOLUME_DOWN: return APPCOMMAND_VOLUME_DOWN;
        case VK_VOLUME_UP: return APPCOMMAND_VOLUME_UP;
        case VK_VOLUME_MUTE: return APPCOMMAND_VOLUME_MUTE;
        case VK_LAUNCH_MEDIA_SELECT: return APPCOMMAND_LAUNCH_MEDIA_SELECT;
        case VK_LAUNCH_MAIL: return APPCOMMAND_LAUNCH_MAIL;
        case VK_LAUNCH_APP1: return APPCOMMAND_LAUNCH_APP1;
        case VK_LAUNCH_APP2: return APPCOMMAND_LAUNCH_APP2;
        case VK_BROWSER_BACK: return APPCOMMAND_BROWSER_BACKWARD;
        case VK_BROWSER_FORWARD: return APPCOMMAND_BROWSER_FORWARD;
        case VK_BROWSER_REFRESH: return APPCOMMAND_BROWSER_REFRESH;
        case VK_BROWSER_STOP: return APPCOMMAND_BROWSER_STOP;
        case VK_BROWSER_SEARCH: return APPCOMMAND_BROWSER_SEARCH;
        case VK_BROWSER_FAVORITES: return APPCOMMAND_BROWSER_FAVORITES;
        case VK_BROWSER_HOME: return APPCOMMAND_BROWSER_HOME;
        default: return 0;
    }
}

// A media key: Windows sends WM_HOTKEY instead of a key press, and nothing when it is let go. One that TV Mode has a
// use for (a hold, a key set in Button / key mapping, or it is being set right now) goes on as a key press, with its
// repeats and its release read from the keyboard. False = MPC-HC's own command for it, as without TV Mode.
bool CTvMenu::HandleHotKey(CMainFrame* pMainFrame, const MSG* pMsg)
{
    const UINT vk = HIWORD(pMsg->lParam);
    if (m_nHotKey) {
        return vk == m_nHotKey; // the keyboard's repeats: the timer makes them
    }
    if (GetForegroundWindow() != pMainFrame->m_hWnd) {
        return false; // pressed for another program
    }
    UINT command = 0; // a plain key of an MPC-HC command, set by hand
    for (POSITION pos = AfxGetAppSettings().wmcmds.GetHeadPosition(); pos && !command;) {
        const wmcmd& wc = AfxGetAppSettings().wmcmds.GetNext(pos);
        if (wc.key == vk && (wc.fVirt & (FCONTROL | FSHIFT | FALT)) == 0) {
            command = wc.cmd;
        }
    }
    const bool listening = m_bOpen && (m_nListenKey >= 0 || m_nMadVrListen >= 0);
    if (!listening && !command && !HoldFor(vk) && vk != ExtraKey(true) && vk != ExtraKey(false) && vk != BarKey()) {
        return false;
    }
    m_nHotKey = vk;
    m_nHotKeyDownAt = GetTickCount64();
    const MSG down = { pMsg->hwnd, WM_KEYDOWN, vk, 1 };
    if (!PreTranslateMessage(pMainFrame, &down)) {
        if (!command) {
            m_nHotKey = 0;
            return false;
        }
        pMainFrame->PostMessage(WM_COMMAND, command);
    }
    m_pMainFrame = pMainFrame;
    m_nHotKeyTimer = SetTimer(nullptr, 0, 40, &CTvMenu::OnHotKeyTimer);
    return true;
}

void CALLBACK CTvMenu::OnHotKeyTimer(HWND /*hWnd*/, UINT /*msg*/, UINT_PTR id, DWORD /*time*/)
{
    CTvMenu& m = Instance();
    const UINT vk = m.m_nHotKey;
    const bool down = vk && m.m_pMainFrame && (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000);
    if (!down) {
        KillTimer(nullptr, id);
        m.m_nHotKey = 0;
        m.m_nHotKeyTimer = 0;
    }
    if (vk && m.m_pMainFrame && (!down || GetTickCount64() - m.m_nHotKeyDownAt >= 400)) {
        const MSG msg = { m.m_pMainFrame->m_hWnd, static_cast<UINT>(down ? WM_KEYDOWN : WM_KEYUP), vk, down ? 0x40000001 : static_cast<LPARAM>(0xC0000001) };
        m.PreTranslateMessage(m.m_pMainFrame, &msg);
    }
}

// Arrow keys during playback --------------------------------------------------
// Eight actions (Left, Right, Up, Down; each tap and hold), set in Button / key mapping. Stored as
// TvMode "ArrowAction0".."7"; not stored = the default (Left / Right seek, Up MPC-HC's own key,
// Down the same unless it's the control bar key, which is checked first; holds do nothing).

int CTvMenu::ArrowIndex(UINT vk)
{
    return vk == VK_LEFT ? 0 : vk == VK_RIGHT ? 1 : vk == VK_UP ? 2 : 3;
}

// MPC-HC's six jump commands: the only actions an arrow key can be given (Button / key mapping > Jumps)
bool CTvMenu::IsJumpCommand(int id)
{
    return id == ID_PLAY_SEEKFORWARDSMALL || id == ID_PLAY_SEEKBACKWARDSMALL || id == ID_PLAY_SEEKFORWARDMED ||
           id == ID_PLAY_SEEKBACKWARDMED || id == ID_PLAY_SEEKFORWARDLARGE || id == ID_PLAY_SEEKBACKWARDLARGE;
}

int CTvMenu::ArrowAction(int slot)
{
    // Taps only (holds are in HoldKeys), and only a command set from a Button / key mapping row; the
    // older TV-only actions of the removed "Arrows during playback" rows fall back to the default
    CString name;
    name.Format(_T("ArrowAction%d"), slot);
    const int v = CTvMode::GetValue(name, kArrowDefault);
    if (slot % 2 == 0 && v > 0) {
        return v;
    }
    switch (slot) {
        case 0: return kActSeekBack;
        case 2: return kActSeekFwd;
        case 4: case 6: return kActPass;
        default: return kActNothing;
    }
}

void CTvMenu::SetArrowAction(int slot, int action)
{
    CString name;
    name.Format(_T("ArrowAction%d"), slot);
    CTvMode::SetValue(name, action);
}

// What an arrow can do: TV pages and seeking first, then every command in the key list
std::vector<int> CTvMenu::ArrowChoices(bool hold)
{
    std::vector<int> v = { kActNothing };
    if (!hold) {
        v.push_back(kActPass);
    }
    for (int a : { kActSeekBack, kActSeekFwd, kActShowBar, kActSubtitles, kActAudio, kActChapters, kActInfo, kActSettings }) {
        v.push_back(a);
    }
    for (const KeyAction& k : kKeyActions) {
        if (k.id > 0 && k.id != ID_TV_MENU && k.id != ID_TV_AUDIO && k.id != ID_TV_SUBTITLES &&
                k.id != ID_TV_BAR_CHAPTERS && k.id != ID_TV_BAR_VIDEOINFO && k.id != ID_TV_BAR_SETTINGS) { // (those are above)
            v.push_back(k.id);
        }
    }
    return v;
}

CStringW CTvMenu::ArrowActionName(int action)
{
    switch (action) {
        case kActNothing: return L"Nothing";
        case kActPass: return L"MPC-HC's own key";
        case kActSeekBack: return L"Seek back";
        case kActSeekFwd: return L"Seek forward";
        case kActShowBar: return L"Show the control bar";
        case kActSubtitles: return L"Subtitles list";
        case kActAudio: return L"Audio list";
        case kActChapters: return L"Chapters list";
        case kActInfo: return L"Info";
        case kActSettings: return TvText(L"Settings");
        default:
            for (const KeyAction& k : kKeyActions) {
                if (k.id == action) {
                    return TvText(k.name);
                }
            }
            return L"?";
    }
}

// Runs an arrow's action. deferred: the key press itself already went (a tap / hold decided later),
// so "MPC-HC's own key" runs MPC-HC's command for that key here. False = let MPC-HC have the key.
bool CTvMenu::RunArrowAction(int action, UINT vk, bool isRepeat, bool deferred)
{
    CMainFrame* pMF = m_pMainFrame;
    if (!pMF) {
        return false;
    }
    switch (action) {
        case kActNothing:
            return true;
        case kActPass:
            if (vk == VK_UP && UpShowsCard()) { // the info card, also when both cards are off
                if (!isRepeat) {
                    ToggleCard(pMF, false);
                }
                return true;
            }
            if (!deferred) {
                return false;
            }
            for (POSITION pos = AfxGetAppSettings().wmcmds.GetHeadPosition(); pos;) {
                const wmcmd& wc = AfxGetAppSettings().wmcmds.GetNext(pos);
                if (wc.key == vk && (wc.fVirt & (FCONTROL | FSHIFT | FALT)) == 0) {
                    pMF->PostMessage(WM_COMMAND, wc.cmd);
                    return true;
                }
            }
            if (const UINT app = AppCommandOf(vk)) { // a media, volume or browser key: MPC-HC's command for it, or what Windows does with it
                bool found = false;
                for (POSITION pos = AfxGetAppSettings().wmcmds.GetHeadPosition(); pos;) {
                    const wmcmd& wc = AfxGetAppSettings().wmcmds.GetNext(pos);
                    if (wc.appcmd == app) {
                        pMF->PostMessage(WM_COMMAND, wc.cmd);
                        found = true;
                    }
                }
                if (!found && !(vk >= VK_VOLUME_MUTE && vk <= VK_VOLUME_UP)) { // (Windows changes its volume by itself, whoever takes the key)
                    ::DefWindowProc(pMF->m_hWnd, WM_APPCOMMAND, reinterpret_cast<WPARAM>(pMF->m_hWnd), MAKELPARAM(0, FAPPCOMMAND_KEY | app));
                }
            }
            return true;
        case kActSeekBack:
        case kActSeekFwd: {
            // shown on the bar's seek row, in a small time box, or (Nothing) without anything on
            // screen, jumping right away
            const int dir = action == kActSeekFwd ? 1 : -1;
            const int display = CTvMode::Get(TvOpt::ShowOnSeek); // 0 bar, 1 time box, 2 nothing, 3 the bar's seek line only
            if (display == 2) {
                Scrub(dir, isRepeat); // instant (see InstantSeek)
                return true;
            }
            if (m_bOpen && m_page == Page::Pause) { // from the pause or info card
                m_rtPreview = -1;
                ShowPage(display == 0 ? Page::Bar : Page::MiniSeek, 0);
                ArmPauseTimer(PauseScreenMs()); // the pause card comes back afterwards
            }
            if (m_bOpen || Open(pMF, display == 0 ? Page::Bar : Page::MiniSeek, Page::None)) {
                m_nBarRow = 0;
                Scrub(dir, isRepeat);
                return true;
            }
            return false;
        }
        case kActShowBar:
            if (!isRepeat && !m_bOpen) {
                Open(pMF, Page::Bar, Page::None);
            }
            return true;
        case kActSubtitles:
        case kActAudio:
            if (!isRepeat) {
                OnCommand(pMF, action == kActAudio ? ID_TV_AUDIO : ID_TV_SUBTITLES);
            }
            return true;
        case kActChapters:
        case kActInfo:
        case kActSettings:
            // opened from the bar, so Back returns to it
            if (!isRepeat && (m_bOpen || Open(pMF, Page::Bar, Page::None))) {
                PressBarButton(action == kActChapters ? BarButton::Chapters : action == kActInfo ? BarButton::VideoInfo : BarButton::Settings);
            }
            return true;
        default:
            if (action > 0) {
                pMF->PostMessage(WM_COMMAND, static_cast<UINT>(action)); // an MPC-HC command
            }
            return true;
    }
}

// The key-up of a waiting arrow: its tap action (unless the hold action already ran)
void CTvMenu::ReleaseArrow()
{
    if (!m_nArrowPendingVk) {
        return;
    }
    UINT vk = m_nArrowPendingVk;
    if (ExtraKey(false) && vk == ExtraKey(false)) {
        vk = VK_RETURN; // the extra OK key acts as OK
    }
    const bool held = m_bArrowHoldDone;
    m_nArrowPendingVk = 0;
    m_bArrowHoldDone = false;
    if (m_nArrowTimer) {
        KillTimer(nullptr, m_nArrowTimer);
        m_nArrowTimer = 0;
    }
    if (!held && m_pMainFrame && m_pMainFrame->GetLoadState() == MLS::LOADED) {
        // let go before it counted as held: what a plain press of this key does (the same order as in PreTranslateMessage)
        if (m_bOpen) {
            if (!HandleKeyDown(vk, false)) { // over the pause card, or something opened meanwhile
                RunArrowAction(kActPass, vk, false, true);
            }
        } else if (BarKey() == vk) {
            Open(m_pMainFrame, Page::Bar, Page::None); // first: it may be Down or Up
        } else if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN) {
            RunArrowAction(ArrowAction(ArrowIndex(vk) * 2), vk, false, true);
        } else if (vk == VK_RETURN) {
            m_pMainFrame->PostMessage(WM_COMMAND, ID_PLAY_PLAYPAUSE);
        } else {
            RunArrowAction(kActPass, vk, false, true); // MPC-HC's own command on that key
        }
    }
}

// Button / key mapping, a row's choices are showing: Left / Right pick Set / Set as hold / Clear
// (TV-only keys: Set / Clear), OK does it, Back puts the choices away, Up / Down move on
bool CTvMenu::HandleKeyEditKey(UINT vk, bool isRepeat)
{
    const int row = m_nKeyEditRow;
    if (row < 0 || row >= static_cast<int>(m_rows.size()) || m_rows[row].kind != RowKind::KeyRow) {
        m_nKeyEditRow = -1;
        return false;
    }
    const int ki = m_rows[row].data;
    const int action = kKeyActions[std::clamp(ki, 0, static_cast<int>(_countof(kKeyActions)) - 1)].id;

    if (m_nKeyTag >= 0) {
        // Edit: the action's keys as tags; Left / Right pick one, OK takes it off, Back back to the choices
        const auto keys = KeyBindings(action);
        const int n = static_cast<int>(keys.size());
        switch (vk) {
            case VK_LEFT:
            case VK_RIGHT:
                if (n > 0) {
                    m_nKeyTag = (m_nKeyTag + (vk == VK_RIGHT ? 1 : -1) + n) % n;
                    Render();
                }
                return true;
            case VK_RETURN:
                if (!isRepeat && m_nKeyTag < n) {
                    RemoveBinding(action, keys[m_nKeyTag]);
                    const int left = static_cast<int>(KeyBindings(action).size());
                    if (left == 0) {
                        m_nKeyTag = -1;
                        m_nKeyEditRow = -1; // nothing left to edit
                    } else {
                        m_nKeyTag = std::min(m_nKeyTag, left - 1);
                    }
                    BuildRows();
                    Render();
                }
                return true;
            case VK_ESCAPE:
            case VK_BACK:
            case VK_BROWSER_BACK:
                if (!isRepeat) {
                    m_nKeyTag = -1;
                    m_nKeyEditPart = std::clamp(m_nKeyEditPart, 0, static_cast<int>(KeyChoices(action).size()) - 1);
                    Render();
                }
                return true;
            case VK_UP:
            case VK_DOWN:
                m_nKeyTag = -1;
                m_nKeyEditRow = -1;
                return false; // and move on as usual
            default:
                return true;
        }
    }

    const auto choices = KeyChoices(action);
    const int parts = static_cast<int>(choices.size());
    m_nKeyEditPart = std::clamp(m_nKeyEditPart, 0, parts - 1);
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
            m_nKeyEditPart = (m_nKeyEditPart + (vk == VK_RIGHT ? 1 : -1) + parts) % parts;
            Render();
            return true;
        case VK_RETURN:
            if (!isRepeat) {
                const int choice = choices[m_nKeyEditPart];
                if (choice == kChoicePaused || choice == kChoiceAlways) {
                    CTvMode::SetValue(_T("CardOnUp"), choice == kChoicePaused ? 1 : 2); // the row stays open
                    BuildRows();
                    Render();
                    return true;
                }
                if (choice == kChoiceEdit) {
                    m_nKeyTag = 0; // the keys as tags, the row stays open
                    Render();
                    return true;
                }
                m_nKeyEditRow = -1;
                if (choice == kChoiceClear) {
                    ClearAction(action);
                    if (DropNewKeyRow()) {
                        Render();
                        return true;
                    }
                } else {
                    m_nListenKey = ki; // the next key pressed is taken (HandleKeyCapture)
                    m_bListenHold = (choice == kChoiceHold);
                }
                m_strKeyMessage.Empty();
                BuildRows();
                Render();
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                m_nKeyEditRow = -1;
                DropNewKeyRow();
                Render();
            }
            return true;
        case VK_UP:
        case VK_DOWN:
            m_nKeyEditRow = -1;
            if (DropNewKeyRow()) {
                Render();
                return true;
            }
            return false; // and move on as usual
        default:
            return true;
    }
}

// Button / key mapping: the choices of this action's row (Set, Set hold, Edit, Clear)
void CTvMenu::OpenKeyChoices(int keyAction)
{
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::KeyRow && m_rows[i].data == keyAction) {
            m_nFocus = m_nKeyEditRow = i;
            m_nKeyEditPart = 0;
            m_nKeyTag = -1;
        }
    }
}

// A button just picked in "Add a shortcut" that got no key: its row goes, back to "Add a shortcut"
bool CTvMenu::DropNewKeyRow()
{
    const int added = m_nKeyNew;
    m_nKeyNew = -1;
    if (added < 0 || !KeyBindings(kKeyActions[added].id).empty()) {
        return false;
    }
    m_nKeyEditRow = -1;
    BuildRows();
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::KeyAdd) {
            m_nFocus = i;
        }
    }
    ScrollFocusIntoView();
    m_rowFade.valid = false;
    return true;
}

// Holds: "set as a hold" in Button / key mapping. Any plain key; stored as TvMode "HoldKeys" =
// "vk:command,vk:command" (one action per key). They act only while no bar or menu is shown.
std::map<UINT, int> CTvMenu::HoldMap()
{
    std::map<UINT, int> m;
    const CString s = CTvMode::GetText(_T("HoldKeys"));
    int pos = 0;
    for (CString tok = s.Tokenize(_T(","), pos); pos >= 0; tok = s.Tokenize(_T(","), pos)) {
        UINT vk = 0;
        int action = 0;
        if (_stscanf_s(tok, _T("%u:%d"), &vk, &action) == 2 && vk && action > 0) {
            m[vk] = action;
        }
    }
    return m;
}

void CTvMenu::SaveHoldMap(const std::map<UINT, int>& m)
{
    CString s;
    for (const auto& kv : m) {
        s.AppendFormat(_T("%s%u:%d"), s.IsEmpty() ? _T("") : _T(","), kv.first, kv.second);
    }
    CTvMode::SetText(_T("HoldKeys"), s);
}

int CTvMenu::HoldFor(UINT vk)
{
    const auto m = HoldMap();
    const auto it = m.find(vk);
    return it == m.end() ? 0 : it->second;
}

// Takes every key off an action: its MPC-HC key (or the TV-only key), arrows and holds
void CTvMenu::ClearAction(int action)
{
    AssignKey(action, 0, 0);
    if (action > 0) {
        for (int a = 0; a < 4; a++) {
            if (ArrowAction(a * 2) == action) {
                SetArrowAction(a * 2, kArrowDefault); // the arrow goes back to its normal job
                GiveBarKeyBack(kArrowKeys[a]);
            }
        }
        if (action == ID_TV_INFOCARD) {
            CTvMode::SetValue(_T("CardOnUp"), 0);
            GiveBarKeyBack(VK_UP);
        }
    }
    if (const int hold = HoldCommand(action)) {
        auto m = HoldMap();
        for (auto it = m.begin(); it != m.end();) {
            it = (it->second == hold) ? m.erase(it) : std::next(it);
        }
        SaveHoldMap(m);
    }
}

// No repeat or key-up for a second (the key-up went elsewhere): count it as let go
void CTvMenu::ArmArrowTimer()
{
    if (m_nArrowTimer) {
        KillTimer(nullptr, m_nArrowTimer);
    }
    m_nArrowTimer = SetTimer(nullptr, 0, 1100, &CTvMenu::OnArrowTimer);
}

void CALLBACK CTvMenu::OnArrowTimer(HWND /*hWnd*/, UINT /*msg*/, UINT_PTR /*id*/, DWORD /*time*/)
{
    CTvMenu& m = Instance();
    if (m.m_nArrowTimer) {
        KillTimer(nullptr, m.m_nArrowTimer);
        m.m_nArrowTimer = 0;
    }
    if (m.m_nArrowPendingVk && GetTickCount64() - m.m_nArrowLastKey >= 1000) {
        m.ReleaseArrow();
    }
}

void CTvMenu::OnCommand(CMainFrame* pMainFrame, UINT nID)
{
    if (!AfxGetAppSettings().bTvMode) {
        return;
    }
    if (pMainFrame->GetLoadState() != MLS::LOADED) {
        if (nID == ID_TV_BAR_POWER && pMainFrame->GetLoadState() == MLS::CLOSED) { // without a file: the power menu only, as with Back
            if (!m_bOpen) {
                Open(pMainFrame, Page::Quit, Page::None);
            } else if (m_page == Page::Quit) {
                Close();
            }
        }
        return;
    }
    m_nLastInput = GetTickCount64();
    if (m_bOpen && m_page == Page::NextUp && m_nextState == NextState::Ended && nID != ID_TV_MENU) {
        return; // the episode is over and the next one about to start: only the pop-up's own keys
    }
    if (m_bBarEdit && nID != ID_TV_MENU) {
        m_bBarEdit = m_bBarEditCarry = false; // another page instead of editing the bar: the bar is the usual one afterwards
    }
    switch (nID) {
        case ID_TV_MENU:
            if (m_bOpen && m_page == Page::NextUp) {
                HandleNextKey(VK_DOWN, false); // the bar instead of the pop-up
            } else if (m_bOpen) {
                FinishSeek();
                Close();
            } else {
                Open(pMainFrame, Page::Bar, Page::None);
            }
            break;
        case ID_TV_INFOCARD:
        case ID_TV_PAUSECARD:
            ToggleCard(pMainFrame, nID == ID_TV_PAUSECARD);
            break;
        case ID_TV_BAR_SHADERS:
            m_pMainFrame = pMainFrame;
            PressBarButton(BarButton::Shaders);
            break;
        case ID_TV_BAR_SKIPBACK:
        case ID_TV_BAR_SKIPFORWARD:
            m_pMainFrame = pMainFrame;
            PressBarButton(nID == ID_TV_BAR_SKIPBACK ? BarButton::Back10 : BarButton::Fwd30);
            break;
        case ID_TV_AUDIO:
        case ID_TV_SUBTITLES:
        case ID_TV_BAR_SETTINGS:
        case ID_TV_BAR_MADVR:
        case ID_TV_BAR_VIDEO:
        case ID_TV_BAR_CHAPTERS:
        case ID_TV_BAR_PLAYLISTS:
        case ID_TV_BAR_VIDEOINFO:
        case ID_TV_BAR_AUDIOINFO:
        case ID_TV_BAR_POWER: {
            const Page page = nID == ID_TV_AUDIO ? Page::Audio : nID == ID_TV_SUBTITLES ? Page::Subtitles : nID == ID_TV_BAR_SETTINGS ? Page::Main
                              : nID == ID_TV_BAR_MADVR ? Page::MadVR : nID == ID_TV_BAR_VIDEO ? Page::Video : nID == ID_TV_BAR_CHAPTERS ? Page::Chapters : nID == ID_TV_BAR_PLAYLISTS ? Page::Playlists
                              : nID == ID_TV_BAR_VIDEOINFO ? Page::VideoInfo : nID == ID_TV_BAR_AUDIOINFO ? Page::AudioInfo : Page::Quit;
            const int row = page == Page::MadVR ? 1 : page == Page::Audio || page == Page::Subtitles || page == Page::Chapters || page == Page::Playlists ? -1 : 0; // as from the bar
            if (m_bOpen && m_page == page) {
                Close(); // same key again closes, like a toggle
            } else if (m_bOpen) {
                ApplyPending();
                FinishSeek();
                // Back goes where it went from the page this replaces (a list) or to Settings (its pages)
                const Page from = m_page;
                const Page back = m_crumbs.empty() ? m_parent : m_crumbs.front().parent;
                if (page == Page::MadVR) {
                    m_nMadVrSub = MvRoot;
                    m_strEditGroup.Empty();
                }
                OpenChild(page, row);
                m_crumbs.clear();
                if (from == Page::OptionsSection || ((from == Page::SubStyle || from == Page::SubTexture || from == Page::Curve) && m_subStyleReturn != Page::Subtitles) || from == Page::Choices || from == Page::ColourPicker ||
                    from == Page::Backup || from == Page::BackupFiles || from == Page::BackupRestore || from == Page::About ||
                    from == Page::Updates || from == Page::UpdateNotes) {
                    m_parent = Page::Main;
                } else if (from != Page::Bar && from != Page::Main) {
                    m_parent = from == Page::BarAdd ? Page::Bar : back;
                }
            } else {
                if (page == Page::MadVR) {
                    m_nMadVrSub = MvRoot;
                    m_strEditGroup.Empty();
                }
                if (Open(pMainFrame, page, Page::None) && row > 0) {
                    ShowPage(page, row);
                }
            }
            break;
        }
    }
}

void CTvMenu::OnPaused(CMainFrame* pMainFrame)
{
    if (!AfxGetAppSettings().bTvMode) {
        return;
    }
    m_pMainFrame = pMainFrame;
    m_nLastInput = m_nPausedAt = GetTickCount64(); // the pause screen counts from here
    m_bBarByPause = false;
    m_bPauseCardAway = false;
    if (pMainFrame->m_bPausedForAutochangeMonitorMode) {
        return; // only while the display changes its mode: it plays on by itself
    }
    if (PauseScreenMs() == 1 && !m_bOpen && !(CTvMode::IsOn(TvOpt::PauseCardBar) && CTvMode::IsOn(TvOpt::ShowOnPause))) {
        ShowPauseCard(); // right away; an open bar stays until it is closed or its time is up
        return;
    }
    if (!m_bOpen && CTvMode::IsOn(TvOpt::ShowOnPause)) {
        if (Open(pMainFrame, Page::Bar, Page::None) && CTvMode::IsOn(TvOpt::BarPausePlay) && CTvMode::Get(TvOpt::BarOpensOn) != 0) { // stays up while paused
            m_nBarRow = 1;
            m_barButton = BarButton::PlayPause; // paused with OK: OK again plays on
            m_buttonFade.valid = false;
            Render();
        }
        m_nPausedAt = m_nLastInput; // (no key yet: the pause screen's own time counts)
        m_bBarByPause = true;
    }
    ArmPauseTimer(PauseScreenMs());
}

// Pause screen ---------------------------------------------------------------
// After "Pause screen after" seconds paused without a key (TV options > Control bar), a card with
// the title, the time and when it would end replaces the bar. Not over other menus (it waits).

void CTvMenu::ArmPauseTimer(int ms)
{
    if (m_nPauseTimer) {
        KillTimer(nullptr, m_nPauseTimer);
        m_nPauseTimer = 0;
    }
    m_bCardNow = false;
    if (ms > 0) {
        m_nPauseTimer = SetTimer(nullptr, 0, static_cast<UINT>(ms), &CTvMenu::OnPauseTimer);
    }
}

void CALLBACK CTvMenu::OnPauseTimer(HWND /*hWnd*/, UINT /*msg*/, UINT_PTR /*id*/, DWORD /*time*/)
{
    Instance().CheckPauseScreen();
}

void CTvMenu::CheckPauseScreen()
{
    const bool atOnce = m_bCardNow;
    ArmPauseTimer(0); // one shot; armed again below if it has to wait
    CMainFrame* pMF = m_pMainFrame;
    const int delay = PauseScreenMs();
    if (!AfxGetAppSettings().bTvMode || !pMF || delay <= 0 || m_bPauseCardAway || pMF->GetLoadState() != MLS::LOADED ||
        pMF->GetMediaState() != State_Paused || (m_bOpen && m_page == Page::Pause && (m_bPauseTime || CTvMode::IsOn(TvOpt::PauseOneCard)))) {
        return;
    }
    // after a key at least 3 s: the bar stays usable, and a card put away doesn't come straight back
    // (a bar that was open already or is being used: as long as it stays while playing)
    const bool over = PauseCardOverBar(); // joins the bar instead of replacing it: at its own time
    if (over && m_bBarCard) {
        return;
    }
    const bool bar = !over && m_bOpen && m_page == Page::Bar && !(m_bBarByPause && m_nLastInput <= m_nPausedAt);
    const ULONGLONG need = bar ? std::max(delay, CTvMode::Get(TvOpt::BarHideSec) * 1000) : !over && m_nLastInput > m_nPausedAt ? std::max(delay, 3000) : delay;
    const ULONGLONG idle = GetTickCount64() - m_nLastInput;
    if ((bar || !atOnce) && idle + 50 < need) {
        ArmPauseTimer(static_cast<int>(need - idle)); // a key in the meantime: wait the rest
        return;
    }
    if (m_bOpen && m_page == Page::Pause) { // the info card is up: it stays, as the second card
        m_fFade = 0.0f;
        ShowPauseCard();
        HoldInfoCard(true);
        StepStartInfo();
        return;
    }
    if ((m_bOpen && m_page != Page::Bar) || m_bDragSeek || m_rtPreview >= 0 || m_nMovingItem >= 0 || (over && m_bBarEdit)) {
        ArmPauseTimer(static_cast<int>(std::max<ULONGLONG>(need, 1000))); // another menu is open: don't cover it
        return;
    }
    if (over) {
        ShowCardOverBar(false);
        return;
    }
    ShowPauseCard();
}

bool CTvMenu::PauseCardOverBar() const
{
    return m_bOpen && m_page == Page::Bar && CTvMode::IsOn(TvOpt::PauseCardBar) && PauseScreenMs() > 0 && IsPaused();
}

void CTvMenu::ShowCardOverBar(bool atOnce)
{
    if (m_nStartInfoTimer && !m_bStartInfoHeld && !m_bStartInfoTime) {
        ArmPauseTimer(300); // the card of the start is still there: after it
        return;
    }
    BeginStartInfo(m_pMainFrame, 1, true, true);
    m_bBarCard = m_bStartInfoHeld = m_nStartInfoTimer != 0;
    m_bStartInfoAtOnce = atOnce;
    if (atOnce) {
        m_moveStartInfo = m_movePause; // from where it is
    }
    if (m_bBarCard) {
        StepStartInfo();
    }
}

void CTvMenu::ShowPauseCard(bool withTime)
{
    m_bPauseTime = withTime;
    if (withTime) {
        m_bPauseCardAway = false;
    }
    if (m_bOpen && m_page == Page::Pause) {
        m_movePause = {};
        Render(); // the other of the two cards
        return;
    }
    // the same card above the bar: it goes on as this one and moves to its place
    m_bCardMoves = withTime && m_bBarCard && m_hbmStartInfo && m_bStartInfoTime && m_fStartInfoFade > 0.5f && m_moveStartInfo.valid;
    if (m_bCardMoves) {
        m_movePause = m_moveStartInfo;
    }
    GetCursorPos(&m_ptPauseMouse); // the mouse has to move from here (screen) to bring the bar back
    CTvInfo::Prepare(m_pMainFrame); // the file's title tag (read in the background; the card updates)
    if (m_bOpen) {
        ShowPage(Page::Pause, 0);
    } else {
        Open(m_pMainFrame, Page::Pause, Page::None);
    }
    m_bCardMoves = false;
}

void CTvMenu::PickOnBar()
{
    const int on = CTvMode::Get(TvOpt::BarOpensOn);
    m_nBarRow = on == 1 ? 0 : 1;
    m_barButton = BarButton::PlayPause;
    if (on == 2) {
        const auto visible = VisibleButtons();
        if (std::find(visible.begin(), visible.end(), BarButton::Settings) != visible.end()) {
            m_barButton = BarButton::Settings;
        }
    }
    m_buttonFade.valid = false; // selected from the start
}

void CTvMenu::SelectOnBar()
{
    PickOnBar();
    Render();
}

void CTvMenu::NoteInput()
{
    const ULONGLONG now = GetTickCount64();
    if (now - m_nLastInput > 100) { // (one key can come through here twice)
        m_nInputBefore = m_nLastInput;
    }
    m_nLastInput = now;
}

void CTvMenu::HoldInfoCard(bool atOnce)
{
    BeginStartInfo(m_pMainFrame, 1, true, false);
    m_bStartInfoHeld = m_nStartInfoTimer != 0;
    m_bStartInfoAtOnce = atOnce;
}

void CTvMenu::ShowInfoWhilePaused()
{
    if (!CTvMode::IsOn(TvOpt::PauseOneCard) && m_bBarCard && m_bStartInfoHeld) { // the pause card was above the bar: it stays, in its own place
        ShowPauseCard();
    }
    if (!CTvMode::IsOn(TvOpt::PauseOneCard) && m_bOpen && m_page == Page::Pause && m_bPauseTime) {
        HoldInfoCard(false);
        return;
    }
    ShowPauseCard(false);
    if (!CTvMode::IsOn(TvOpt::PauseOneCard) && PauseScreenMs() > 0) {
        m_nLastInput = m_nInputBefore; // the pause card comes when it would have come anyway, see CheckPauseScreen
        ArmPauseTimer(50);
    }
}

bool CTvMenu::MouseShowsBar(CMainFrame* pMainFrame)
{
    const int mode = CTvMode::Get(TvOpt::ShowOnMouse);
    if (mode != 2) {
        return mode != 0;
    }
    if (!pMainFrame->m_pVideoWnd || !::IsWindow(pMainFrame->m_pVideoWnd->m_hWnd)) {
        return false;
    }
    m_pMainFrame = pMainFrame; // (for the bar's height)
    POINT pt = {};
    RECT client = {};
    GetCursorPos(&pt);
    ::ScreenToClient(pMainFrame->m_pVideoWnd->m_hWnd, &pt);
    ::GetClientRect(pMainFrame->m_pVideoWnd->m_hWnd, &client);
    const RECT out = m_pOsd ? GetOutputRect(m_pOsd) : client;
    return PtInRect(&client, pt) && pt.y >= out.bottom - BarHeightAt(out.bottom - out.top);
}

bool CTvMenu::CardOnUp(bool playingToo)
{
    const int mode = CTvMode::GetValue(_T("CardOnUp"), 2); // 0 taken off, 1 only while paused, 2 while playing too
    return playingToo ? mode == 2 : mode != 0;
}

bool CTvMenu::UpShowsCard()
{
    return IsPaused() ? CardOnUp() : CardOnUp(true) && IsPlaying() && !m_pMainFrame->m_fAudioOnly; // (no card for music: the volume, as ever)
}

bool CTvMenu::IsPaused() const
{
    return m_pMainFrame && m_pMainFrame->GetLoadState() == MLS::LOADED && m_pMainFrame->GetMediaState() == State_Paused;
}

void CTvMenu::ToggleCard(CMainFrame* pMainFrame, bool withTime)
{
    m_pMainFrame = pMainFrame;
    NoteInput();
    if (m_bOpen && m_page == Page::Pause && m_bPauseTime == withTime) {
        m_bPauseCardAway |= withTime;
        Close();
        ArmPauseTimer(PauseScreenMs());
    } else if (m_nStartInfoTimer && m_bStartInfoTime == withTime) {
        m_bPauseCardAway |= m_bBarCard;
        if (m_bStartInfoHeld && m_bStartInfoShown) {
            m_bStartInfoHeld = false;
            m_nStartInfoEndAt = m_nLastInput; // fades out
        } else {
            EndStartInfo();
        }
    } else if (m_bOpen && m_page == Page::Pause) {
        if (withTime) {
            ShowPauseCard();
            if (!CTvMode::IsOn(TvOpt::PauseOneCard)) {
                ShowInfoWhilePaused(); // the info card was there: it stays
            }
        } else {
            ShowInfoWhilePaused();
        }
    } else if (m_bOpen && m_page != Page::Bar && m_page != Page::MiniSeek) {
        return; // a menu is open: not over it
    } else if (IsPaused()) {
        FinishSeek();
        if (withTime) {
            ShowPauseCard();
        } else {
            ShowInfoWhilePaused();
        }
    } else if (IsPlaying()) {
        BeginStartInfo(pMainFrame, CTvMode::Get(TvOpt::StartInfoSec), true, withTime);
    }
}

void CTvMenu::OnOpening(LPCWSTR path)
{
    CTvInfo::OnOpening(path);
    // The info card's facts, read while the player opens the file. Not for any web address (some work only once), but for a
    // media server's stream, which is read right after anyway.
    if (AfxGetAppSettings().bTvMode && CTvMode::IsOn(TvOpt::StartInfoOn) && (!PathIsURLW(path) || CTvMediaServer::Instance().Waiting())) {
        CTvInfo::Prepare(path);
    }
}

void CTvMenu::OnMediaLoaded(CMainFrame* pMainFrame)
{
    CTvProbe::Start(pMainFrame->m_graph.m_pGB); // scopes measurement probe: only with MPCHC_TV_PROBE=1
    CTvMediaServer::Instance().OnMediaLoaded(pMainFrame); // a Jellyfin / Emby stream: resume and report (any mode)
    m_nLoadedRenderer = AfxGetAppSettings().iDSVideoRendererType; // what this file plays with (Video page)
    m_nLoadedSubRenderer = static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer());
    WatchVsFilterHdr(true);
    m_bMadVrLooked = false;
    m_nextState = NextState::None;
    m_nNextWantedUntil = 0;
    m_rtNextRefused = m_rtNextNotBefore = 0;
    m_nNextOfferedAt = 0;
    FindDiscPlaylists(pMainFrame);
    CTvShape::OnMediaLoaded(pMainFrame); // an anamorphic lens: the subtitles' shape too, so from the start
    if (AfxGetAppSettings().bTvMode) {
        pMainFrame->m_wndView.HideCursorNow(); // no arrow left in the middle of the picture at the start
        m_nMouseQuietUntil = GetTickCount64() + 1500;
        BeginStartInfo(pMainFrame, CTvMode::IsOn(TvOpt::StartInfoOn) ? CTvMode::Get(TvOpt::StartInfoSec) : 0);
    }
    if (AfxGetAppSettings().bTvMode && !m_bOpen && CTvMode::IsOn(TvOpt::ShowOnStart)) {
        Open(pMainFrame, Page::Bar, Page::None); // hides on its own once playing
    }
}

void CTvMenu::OnCloseMedia()
{
    // Must run before the graph (and with it madVR) is torn down.
    // A track chosen with Left/Right but not applied yet belongs to the old file: drop it,
    // and so is a seek preview.
    CTvProbe::Stop();
    CTvScopes::Stop();
    CTvMediaServer::Instance().OnCloseMedia(); // where it stopped, while the position can still be read
    m_nLoadedRenderer = -1;
    m_nLoadedSubRenderer = -1;
    WatchVsFilterHdr(false);
    CancelApplyTimer();
    ArmPauseTimer(0);
    m_bOkPending = false;
    m_nPendingAudio = kNoPending;
    m_nPendingSubtitle = kNoPending;
    m_rtPreview = -1;
    m_rtInstantTarget = -1;
    CTvShape::OnCloseMedia();
    RemoveNow();
    CTvThumbs::Instance().Close(2000); // the file can be moved or deleted now
    HideMessage();
    EndStartInfo();
    EndNextOverBar();
    m_pOsd.Release();
    m_pShapeOsd.Release();
    m_pThumbShapeOsd.Release();
    m_pSubShapeOsd.Release();
    m_pRawOsd.Release();
    m_pHdrOsd.Release();
    m_pMadVr.Release();
    m_bMadVrLooked = false;
}

bool CTvMenu::HandleKeyDown(UINT vk, bool isRepeat)
{
    NoteInput();
    if (g_perfOn) {
        if (g_perfKey.QuadPart == 0) {
            QueryPerformanceCounter(&g_perfKey); // perf log: key -> next finished render
        }
        wchar_t path[MAX_PATH];
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"mpc-hc-tv-perf.log");
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, path, L"a") == 0 && fp) {
            fprintf(fp, "%llu key vk=%u page=%d repeat=%d barRow=%d button=%d\n", GetTickCount64(), vk, static_cast<int>(m_page),
                    isRepeat ? 1 : 0, m_nBarRow, static_cast<int>(m_barButton));
            fclose(fp);
        }
    }
    // Pause screen: OK plays, Back hides it, Down (the control bar key) brings up the bar; Left / Right and Up do what
    // they do with nothing shown (seek; Up changes between the two cards); other keys go to MPC-HC
    // (a play key resumes, which closes it). Put away with Back it stays away until the next pause, or until the bar was open.
    if (m_page == Page::Pause) {
        if (vk == VK_RETURN || vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK) {
            if (!isRepeat) {
                m_bPauseCardAway |= vk != VK_RETURN && (m_bPauseTime || CTvMode::IsOn(TvOpt::PauseOneCard)); // (the info card alone: the pause card still comes)
                Close();
                if (vk == VK_RETURN) {
                    m_pMainFrame->PostMessage(WM_COMMAND, ID_PLAY_PLAYPAUSE);
                }
                ArmPauseTimer(PauseScreenMs());
            }
            return true;
        }
        const bool barKey = BarKey() && vk == BarKey();
        if (!barKey && vk == VK_UP && CardOnUp() && ArrowAction(4) == kActPass) {
            if (isRepeat) {
                return true;
            }
            if (CTvMode::IsOn(TvOpt::PauseOneCard) && (m_bPauseTime || PauseScreenMs() > 0)) {
                ShowPauseCard(!m_bPauseTime); // from one card to the other
            } else {
                ToggleCard(m_pMainFrame, false); // shows or hides the info card; the pause card stays
            }
            return true;
        }
        if (!barKey && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || (vk == VK_DOWN && ArrowAction(6) != kActPass))) {
            return RunArrowAction(ArrowAction(ArrowIndex(vk) * 2), vk, isRepeat, false);
        }
        if (barKey || vk == VK_DOWN) {
            ShowPage(Page::Bar, 0);
            SelectOnBar();
            ArmPauseTimer(PauseScreenMs());
            return true;
        }
        return false;
    }
    if (m_page == Page::NextUp) {
        return HandleNextKey(vk, isRepeat);
    }
    if (m_page == Page::CardPlace) {
        return HandleCardPlaceKey(vk, isRepeat);
    }
    // The control bar key (when it isn't an arrow or OK) never reaches MPC-HC while a menu is open
    // (its repeats after opening the bar would run MPC-HC's command on that key); pressed again on
    // the bar it hides the bar
    if (const UINT barKey = BarKey(); barKey && vk == barKey && vk != VK_UP && vk != VK_DOWN && vk != VK_LEFT &&
                                      vk != VK_RIGHT && vk != VK_RETURN && vk != VK_ESCAPE && vk != VK_BACK) {
        if (!isRepeat && m_page == Page::Bar) {
            FinishSeek();
            Close();
        }
        return true;
    }
    // Back held down (the key repeats): close everything, from any depth
    if (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK) {
        const ULONGLONG now = GetTickCount64();
        if (!isRepeat) {
            m_nBackDownAt = now;
        } else if (m_nBackDownAt && now - m_nBackDownAt >= 600) {
            m_nBackDownAt = 0;
            m_crumbs.clear();
            m_bSwallowBack = true; // the key is still down: keep its repeats away from MPC-HC
            Close();
            return true;
        }
    }
    if (m_page == Page::Bar) {
        return m_bBarEdit ? HandleBarEditKey(vk, isRepeat) : HandleBarKey(vk, isRepeat);
    }
    if (m_page == Page::MiniSeek) {
        return HandleMiniSeekKey(vk, isRepeat);
    }
    if (m_page == Page::ColourPicker) {
        return HandlePickerKey(vk, isRepeat);
    }
    if (m_page == Page::Curve) {
        return HandleCurveKey(vk, isRepeat);
    }
    if (m_page == Page::Scopes) {
        // Scopes: OK goes on to the next tab (Video), Back as from the info panels
        if (vk == VK_RETURN) {
            if (!isRepeat) {
                SwitchInfoKind();
            }
            return true;
        }
        if (vk == VK_ESCAPE || vk == VK_BACK || vk == VK_BROWSER_BACK) {
            if (!isRepeat) {
                Back();
            }
            return true;
        }
        return vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT; // nothing to move
    }
    if (IsInfoPage(m_page)) {
        switch (vk) {
            case VK_UP:
            case VK_DOWN:
                Move(vk == VK_DOWN ? 1 : -1); // scrolls
                return true;
            case VK_LEFT:
            case VK_RIGHT:
                // Basic -> Extended -> Nightmare (wraps)
                SetInfoLevel((InfoLevel() + (vk == VK_LEFT ? -1 : 1) + CTvInfo::kLevels) % CTvInfo::kLevels);
                m_nInfoScroll = 0;
                BuildInfo();
                Render();
                return true;
            case VK_RETURN:
                if (!isRepeat) {
                    SwitchInfoKind(); // OK: video <-> audio
                }
                return true;
            case VK_ESCAPE:
            case VK_BACK:
            case VK_BROWSER_BACK:
                if (!isRepeat) {
                    Back();
                }
                return true;
            default:
                return false;
        }
    }
    if (m_nKeyEditRow >= 0 && m_page == Page::OptionsSection && HandleKeyEditKey(vk, isRepeat)) {
        return true;
    }
    if (m_page == Page::MadVR && HandleMadVrKey(vk, isRepeat)) {
        return true;
    }
    if (IsTyping() && HandleTypingKey(vk, isRepeat)) {
        return true;
    }
    const bool moving = (m_nMovingItem >= 0); // Bar buttons submenu: a button is picked up
    switch (vk) {
        case VK_UP:
            if (moving) {
                MoveBarItem(-1);
            } else {
                Move(-1, !isRepeat || CTvMode::IsOn(TvOpt::WrapWhileHeld)); // the top may wrap to the bottom (options)
            }
            return true;
        case VK_DOWN:
            if (moving) {
                MoveBarItem(+1);
            } else {
                Move(+1, !isRepeat || CTvMode::IsOn(TvOpt::WrapWhileHeld));
            }
            return true;
        case VK_LEFT:
        case VK_RIGHT:
            // a value to change, else (two columns, e.g. Button / key mapping) the other column
            if (!AdjustRow(vk == VK_RIGHT ? 1 : -1) && m_bTwoColumns) {
                MoveColumn(vk == VK_RIGHT ? 1 : -1);
            }
            return true; // never seek while a list is open
        case VK_RETURN:
            if (!isRepeat) {
                Activate();
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                if (moving) {
                    m_nMovingItem = -1; // put the button down where it is
                    BuildRows();
                    Render();
                } else {
                    Back();
                }
            }
            return true;
        default:
            return false; // play/pause, media keys etc. keep working
    }
}

bool CTvMenu::HandleBarKey(UINT vk, bool isRepeat)
{
    if (m_nNextBarHover >= 0) { // the keys are used: nothing stays lit under the mouse on the card above
        m_nNextBarHover = -1;
        GetCursorPos(&m_ptNextMouse);
        UpdateNextOverBar();
    }
    switch (vk) {
        case VK_UP:
            if (m_nBarRow == 1 && m_barButton == BarButton::Volume) {
                m_pMainFrame->SendMessage(WM_COMMAND, ID_VOLUME_UP); // on the volume control: louder
                m_nLastBarRender = 0;
                Render();
            } else if (m_nBarRow == 1) {
                m_nBarRow = 0;
                Render();
            } else if (!isRepeat && m_bNextBar) {
                FinishSeek();
                ShowNext(m_pMainFrame); // on to the next episode card above
            } else if (!isRepeat) {
                FinishSeek();
                if (ArrowAction(4) == kActPass && UpShowsCard()) {
                    if (IsPaused()) {
                        ShowInfoWhilePaused(); // Up goes on to the info card
                    } else {
                        Close();
                        ToggleCard(m_pMainFrame, false);
                    }
                } else {
                    Close(); // Up from the seek row hides the bar
                }
            }
            return true;
        case VK_DOWN:
            if (m_nBarRow == 1 && m_barButton == BarButton::Volume) {
                m_pMainFrame->SendMessage(WM_COMMAND, ID_VOLUME_DOWN); // quieter
                m_nLastBarRender = 0;
                Render();
                return true;
            }
            if (m_nBarRow == 0) {
                m_nBarRow = 1;
                Render();
            }
            return true;
        case VK_LEFT:
        case VK_RIGHT: {
            const int dir = (vk == VK_RIGHT) ? 1 : -1;
            if (m_nBarRow == 0) {
                Scrub(dir, isRepeat);
            } else {
                // Step through the buttons actually shown (the stats button is optional).
                const auto visible = VisibleButtons();
                auto it = std::find(visible.begin(), visible.end(), m_barButton);
                int i = (it == visible.end()) ? 2 : static_cast<int>(it - visible.begin());
                i = std::clamp(i + dir, 0, static_cast<int>(visible.size()) - 1);
                m_barButton = visible[i];
                Render();
            }
            return true;
        }
        case VK_RETURN:
            if (CTvMode::Get(TvOpt::HoldOk) == 0) {
                if (!isRepeat) {
                    BarOk();
                }
                return true;
            }
            // "Hold OK on the bar": a short press acts when OK is let go (ReleaseOk); held for 0.6 s
            // it opens Info or Settings instead, and the rest of that hold does nothing
            m_nOkLastKey = GetTickCount64();
            if (!isRepeat) {
                m_bOkPending = true;
                m_nOkDownAt = GetTickCount64();
            } else if (m_bOkPending && GetTickCount64() - m_nOkDownAt >= 600) {
                m_bOkPending = false;
                PressBarButton(CTvMode::Get(TvOpt::HoldOk) == 2 ? BarButton::Settings : BarButton::VideoInfo);
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                if (m_rtPreview >= 0) {
                    CancelSeek();
                } else {
                    Close();
                }
            }
            return true;
        default:
            return false;
    }
}

bool CTvMenu::HandleMiniSeekKey(UINT vk, bool isRepeat)
{
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
            Scrub(vk == VK_RIGHT ? 1 : -1, isRepeat);
            return true;
        case VK_RETURN:
            if (!isRepeat) {
                ApplySeek(); // jump now
                Close();
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                CancelSeek();
                Close();
            }
            return true;
        case VK_DOWN:
            // Down brings up the full bar, keeping the preview on its seek row.
            m_page = Page::Bar;
            m_nBarRow = 0;
            Render();
            return true;
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// Mouse

bool CTvMenu::ToOutput(const MSG* pMsg, POINT& pt) const
{
    if (!m_pMainFrame || !m_pMainFrame->m_pVideoWnd || !::IsWindow(m_pMainFrame->m_pVideoWnd->m_hWnd)) {
        return false;
    }
    pt = { GET_X_LPARAM(pMsg->lParam), GET_Y_LPARAM(pMsg->lParam) };
    if (pMsg->message != WM_MOUSEWHEEL && pMsg->message != WM_MOUSEHWHEEL) {
        ::ClientToScreen(pMsg->hwnd, &pt); // wheel messages already carry screen coordinates
    }
    ::ScreenToClient(m_pMainFrame->m_pVideoWnd->m_hWnd, &pt);
    pt.x = std::lround((pt.x + 0.5) * m_fShape - 0.5); // a menu shape draws on an output that much wider
    pt.x -= m_outRect.left; // OSD positions are relative to madVR's output rect
    pt.y -= m_outRect.top;
    return true;
}

int CTvMenu::HitRow(POINT pt) const
{
    if (m_hitRowsVisible <= 0) {
        return -1;
    }
    for (int i = 0; i < static_cast<int>(m_hitRowRect.size()) && i < static_cast<int>(m_rows.size()); i++) {
        if (!IsSkipped(m_rows[i]) && PtInRect(&m_hitRowRect[i], pt)) {
            return i;
        }
    }
    return -1;
}

// Which value arrow of `row` the mouse is on: 0 none, else (row + 1) * 2 + (0 left, 1 right).
int CTvMenu::RowArrowAt(int row, POINT pt) const
{
    if (row < 0 || row >= static_cast<int>(m_hitValueLeft.size()) || row >= static_cast<int>(m_hitValueRightRow.size()) ||
        m_hitArrowW <= 0) {
        return 0;
    }
    const int valueLeft = m_hitValueLeft[row];
    const int valueRight = m_hitValueRightRow[row];
    if (valueLeft < 0) {
        return 0;
    }
    if (pt.x >= valueLeft - m_hitArrowW / 2 && pt.x < valueLeft + m_hitArrowW) {
        return (row + 1) * 2;
    }
    if (pt.x >= valueRight - m_hitArrowW && pt.x < valueRight + m_hitArrowW / 2) {
        return (row + 1) * 2 + 1;
    }
    return 0;
}

bool CTvMenu::HitButton(POINT pt, BarButton& button) const
{
    for (const auto& b : m_hitButtons) {
        const int dx = pt.x - b.center.x, dy = pt.y - b.center.y;
        if (dx * dx + dy * dy <= m_hitButtonR * m_hitButtonR) {
            button = b.id;
            return true;
        }
    }
    return false;
}

bool CTvMenu::HitSeek(POINT pt) const
{
    return m_hitSeekX1 > m_hitSeekX0 && pt.x >= m_hitSeekX0 - m_hitSeekHalfH && pt.x <= m_hitSeekX1 + m_hitSeekHalfH &&
           std::abs(pt.y - m_hitSeekCy) <= m_hitSeekHalfH;
}

REFERENCE_TIME CTvMenu::TimeAtX(int x) const
{
    const REFERENCE_TIME dur = m_pMainFrame ? m_pMainFrame->GetDur() : 0;
    if (dur <= 0 || m_hitSeekX1 <= m_hitSeekX0) {
        return -1;
    }
    const double f = std::clamp((x - m_hitSeekX0) / static_cast<double>(m_hitSeekX1 - m_hitSeekX0), 0.0, 1.0);
    return static_cast<REFERENCE_TIME>(dur * f);
}

void CTvMenu::RequestRender()
{
    // Mouse moves arrive far faster than redraws are useful; the tick picks up the rest.
    if (GetTickCount64() - m_nLastRender >= 33) {
        Render();
    } else {
        m_bDirty = true;
    }
}

bool CTvMenu::HandleMouse(CMainFrame* pMainFrame, const MSG* pMsg)
{
    const UINT msg = pMsg->message;

    // Pause screen: the mouse brings up the bar instead (a click also shows it, nothing else). Where moving it doesn't show the
    // bar (option), the card stays and a click does what it does with nothing shown
    if (m_bOpen && m_page == Page::Pause && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && !MouseShowsBar(pMainFrame)) {
        return false;
    }
    if (m_bOpen && m_page == Page::Pause && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN)) {
        POINT pt = {};
        GetCursorPos(&pt); // screen coordinates, like m_ptPauseMouse
        if (msg == WM_LBUTTONDOWN || abs(pt.x - m_ptPauseMouse.x) + abs(pt.y - m_ptPauseMouse.y) > 8) {
            m_nLastInput = GetTickCount64();
            PickOnBar();
            ShowPage(Page::Bar, 0);
            ArmPauseTimer(PauseScreenMs());
            if (msg == WM_LBUTTONDOWN) {
                m_bSwallowLUp = true;
                return true;
            }
        }
    }

    // The same card above the control bar: its buttons; a click elsewhere on it does nothing
    if (m_bNextBar && m_bOpen && m_page == Page::Bar && !m_bDragSeek && !m_bDragVolume &&
        (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK)) {
        POINT pt = {};
        const bool on = ToOutput(pMsg, pt) && PtInRect(&m_rcNextBar, pt);
        const int hit = !on ? -1 : PtInRect(&m_hitNext[0], pt) ? 0 : PtInRect(&m_hitNext[1], pt) ? 1 : -1;
        if (msg == WM_MOUSEMOVE) {
            POINT at = {};
            GetCursorPos(&at);
            // (not a pointer that only rests there: it would look like a second selection)
            if (hit != m_nNextBarHover && (hit < 0 || abs(at.x - m_ptNextMouse.x) + abs(at.y - m_ptNextMouse.y) > 3)) {
                m_ptNextMouse = at;
                m_nNextBarHover = hit;
                UpdateNextOverBar();
            }
        } else if (on) {
            m_nLastInput = GetTickCount64();
            m_bSwallowLUp = true;
            if (hit == 0) {
                PlayNext(pMainFrame, true);
            } else if (hit == 1) {
                RefuseNext(); // the bar stays
                UpdateNextOverBar();
            }
            return true;
        }
    }

    // Next episode pop-up: its two buttons (right-click = Not now); elsewhere the mouse works on the film as usual
    if (m_bOpen && m_page == Page::NextUp && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MOUSEWHEEL)) {
        POINT pt = {};
        const int hit = !ToOutput(pMsg, pt) ? -1 : PtInRect(&m_hitNext[0], pt) ? 0 : PtInRect(&m_hitNext[1], pt) ? 1 : -1;
        if (msg == WM_MOUSEMOVE) { // (Windows sends moves for a still pointer too)
            POINT at = {};
            GetCursorPos(&at);
            if (abs(at.x - m_ptNextMouse.x) + abs(at.y - m_ptNextMouse.y) <= 3) {
                return false;
            }
            m_ptNextMouse = at;
        }
        if (msg == WM_MOUSEMOVE && hit >= 0 && hit != m_nNextFocus) {
            m_nNextFocus = hit;
            RequestRender();
        } else if (msg == WM_RBUTTONDOWN) {
            m_bSwallowRUp = true;
            DismissNext();
            return true;
        } else if (msg == WM_LBUTTONDOWN && hit >= 0) {
            m_bSwallowLUp = true;
            if (hit == 0) {
                PlayNext(pMainFrame, true);
            } else {
                DismissNext();
            }
            return true;
        }
        return false;
    }

    // Placing the info card: the card can be dragged, a click elsewhere moves it to that part of the picture; the panel's rows
    // work like a menu's (a click on the left / right half of a value changes it); right-click = Back
    if (m_bOpen && m_page == Page::CardPlace && (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK ||
                                                 msg == WM_MOUSEWHEEL || msg == WM_MOUSEMOVE)) { // (a quick second click comes as a double-click)
        POINT pt = {};
        const int outW = m_outRect.right - m_outRect.left, outH = m_outRect.bottom - m_outRect.top;
        if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) {
            m_bSwallowRUp = true;
            Back();
            return true;
        }
        if (msg == WM_MOUSEWHEEL) { // one notch can come up to three times (see the lists' wheel below)
            static ULONGLONG wheelAt = 0;
            static WPARAM wheelKeys = 0;
            static LPARAM wheelPos = 0;
            const ULONGLONG now = GetTickCount64();
            if (now - wheelAt >= 30 || wheelKeys != pMsg->wParam || wheelPos != pMsg->lParam) {
                SetCardField(NextCardField(GET_WHEEL_DELTA_WPARAM(pMsg->wParam) > 0 ? -1 : 1, false));
            }
            wheelAt = now;
            wheelKeys = pMsg->wParam;
            wheelPos = pMsg->lParam;
            return true;
        }
        if (!ToOutput(pMsg, pt) || outW <= 0 || outH <= 0) {
            return true;
        }
        int field = -1;
        for (int i = 0; i < CardFields; i++) {
            field = PtInRect(&m_cardFieldRect[i], pt) ? i : field;
        }
        if (msg == WM_MOUSEMOVE) {
            m_bCardDrag = m_bCardDrag && (pMsg->wParam & MK_LBUTTON);
            if (m_bCardDrag) {
                SetCardMoved({ m_cardDragFrom.x + MulDiv(pt.x - m_ptCardDrag.x, 2160, outH), m_cardDragFrom.y + MulDiv(pt.y - m_ptCardDrag.y, 2160, outH) });
                m_nLastInput = GetTickCount64();
                RequestRender();
            } else {
                POINT at = {};
                GetCursorPos(&at);
                if (abs(at.x - m_ptCardMouse.x) + abs(at.y - m_ptCardMouse.y) > 3) { // (Windows sends moves for a still pointer too)
                    m_ptCardMouse = at;
                    if (field >= 0) {
                        SetCardField(field);
                    }
                }
            }
            return false;
        }
        m_bSwallowLUp = true;
        if (field >= 0) {
            SetCardField(field);
            if (field >= CardParts) {
                HandleCardPlaceKey(VK_RETURN, false);
            } else if (pt.x >= m_nCardValueX) {
                HandleCardPlaceKey(pt.x < (m_nCardValueX + m_cardFieldRect[field].right) / 2 ? VK_LEFT : VK_RIGHT, false);
            }
        } else if (PtInRect(&m_cardPanelRect, pt)) {
            return true; // its title or key hints
        } else if (PtInRect(&m_elemRect, pt)) {
            m_bCardDrag = true;
            m_ptCardDrag = pt;
            m_cardDragFrom = CTvMode::CardOffset(m_card);
        } else {
            CardPlace place = CardPlace::From(CTvMode::Get(CTvMode::CardPlaceOpt(m_card)));
            place.bottom = pt.y * 2 >= outH;
            place.column = std::clamp(static_cast<int>(pt.x * 3 / outW), 0, 2);
            MoveCard(place.Value());
        }
        return true;
    }

    // No file loaded: a click on the empty player (the logo) opens the last file from MPC-HC's recent
    // files (as File > Recent files > the first one); with no history, a file to open (File > Quick Open)
    if (!m_bOpen && msg == WM_LBUTTONDOWN && pMainFrame->GetLoadState() == MLS::CLOSED) {
        HWND hView = pMainFrame->m_wndView.m_hWnd;
        if (hView && (pMsg->hwnd == hView || ::IsChild(hView, pMsg->hwnd))) {
            m_bSwallowLUp = true;
            CTvMode::OpenLastFile(pMainFrame);
            return true;
        }
    }

    // The button-up that belongs to a press we handled must not reach MPC-HC either
    // (its click-to-pause and context menu act on button-up).
    if (msg == WM_LBUTTONUP) {
        if (m_bSliderCapture) { // also when a key ended the drag meanwhile
            m_bSliderCapture = false;
            if (::GetCapture() == pMsg->hwnd) {
                ::ReleaseCapture();
            }
        }
        if (m_nDragSlider >= 0) {
            if (m_bDragSliderPending) {
                DragSlider(m_nDragSliderX, true);
            }
            m_nDragSlider = -1;
            m_bSwallowLUp = false;
            OnShapeChanged(); // a custom shape waits until it is let go: the slider would move away from the mouse
            RequestRender();
            return true;
        }
        if (m_nDragPicker >= 0) {
            m_nDragPicker = -1;
            m_bSwallowLUp = false;
            return true;
        }
        if (m_bDragScroll) {
            m_bDragScroll = false;
            m_bSwallowLUp = false;
            return true;
        }
        if (m_bDragVolume) {
            m_bDragVolume = false;
            m_bSwallowLUp = false;
            return true;
        }
        if (m_bDragSeek) {
            m_bDragSeek = false;
            if (::GetCapture() == pMsg->hwnd) {
                ::ReleaseCapture();
            }
            EndDragSeek(); // final, exact position (and playing again if the drag paused it)
            m_bSwallowLUp = false;
            return true;
        }
        if (m_bSwallowLUp) {
            m_bSwallowLUp = false;
            return true;
        }
        return false;
    }
    if (msg == WM_RBUTTONUP) {
        if (m_bSwallowRUp) {
            m_bSwallowRUp = false;
            return true;
        }
        return false;
    }

    if (msg == WM_MOUSEMOVE) {
        POINT screen = { GET_X_LPARAM(pMsg->lParam), GET_Y_LPARAM(pMsg->lParam) };
        ::ClientToScreen(pMsg->hwnd, &screen);
        // where it is from now on, not a move: the first one, one right after a file started, or one made by another display mode
        const SIZE desktop = { GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN) };
        const bool firstMove = m_lastMouseScreen.x == LONG_MIN || (!m_bOpen && GetTickCount64() < m_nMouseQuietUntil) ||
                               desktop.cx != m_mouseScreen.cx || desktop.cy != m_mouseScreen.cy;
        m_mouseScreen = desktop;
        const bool moved = !firstMove && (std::abs(screen.x - m_lastMouseScreen.x) > 8 || std::abs(screen.y - m_lastMouseScreen.y) > 8);
        if (firstMove || moved) {
            m_lastMouseScreen = screen;
        }
        if (!m_bOpen) {
            // A real move (not jitter, not the cursor re-appearing) shows the bar, like Jellyfin.
            if (moved && pMainFrame->GetLoadState() == MLS::LOADED && MouseShowsBar(pMainFrame)) {
                Open(pMainFrame, Page::Bar, Page::None);
            }
            return false;
        }
        if (!moved && !m_bDragSeek && !m_bDragScroll && m_nDragPicker < 0 && m_nDragSlider < 0) {
            return false;
        }
        m_nLastInput = GetTickCount64();

        POINT pt;
        if (!ToOutput(pMsg, pt)) {
            return false;
        }
        if (m_bDragScroll) {
            ScrollToY(pt.y, true); // dragging the scrollbar thumb
            return false;
        }
        if (m_bDragVolume) {
            SetVolumeFromX(pt.x); // dragging the volume level
            return false;
        }
        if (m_nDragPicker >= 0) {
            if (m_page == Page::Curve) {
                DragCurvePoint(pt.y);
            } else {
                PickerSetFromX(m_nDragPicker, pt.x); // dragging along a colour bar
            }
            return false;
        }
        if (m_nDragSlider >= 0) {
            DragSlider(pt.x, false); // dragging a madVR number's slider
            return false;
        }
        if (m_page == Page::ColourPicker) {
            for (int i = 0; i < 3; i++) {
                if (PtInRect(&m_hitPickerBar[i], pt) && m_nFocus != i) {
                    m_nFocus = i;
                    RequestRender();
                }
            }
            return false;
        }
        if (m_page == Page::Bar) {
            BarButton b;
            const REFERENCE_TIME oldHover = m_rtHover;
            m_rtHover = -1;
            if (m_bDragSeek) {
                // Dragging: the video follows (live seeks, throttled), anywhere on screen
                const REFERENCE_TIME t = TimeAtX(std::clamp<int>(pt.x, m_hitSeekX0, m_hitSeekX1));
                if (t >= 0) {
                    m_rtPreview = t;
                    DragSeekNow(false);
                }
                RequestRender();
            } else if (HitButton(pt, b)) {
                if (m_nBarRow != 1 || m_barButton != b) {
                    m_nBarRow = 1;
                    m_barButton = b;
                    RequestRender();
                }
            } else if (HitSeek(pt)) {
                m_nBarRow = 0;
                m_rtHover = TimeAtX(pt.x);
                RequestRender();
            }
            if (oldHover >= 0 && m_rtHover < 0) {
                RequestRender(); // hover bubble gone
            }
        } else if (m_page != Page::MiniSeek) {
            // Near the right edge of the window: show the scrollbar (lists / info pages).
            const int outW = m_outRect.right - m_outRect.left;
            // ...or near the right edge of the panel itself (the scrollbar sits there).
            const int trackW = m_hitScrollTrack.right - m_hitScrollTrack.left;
            const bool nearBar = !IsRectEmpty(&m_hitScrollTrack) && pt.x >= m_hitScrollTrack.left - trackW * 2 &&
                                 pt.y >= m_elemRect.top && pt.y < m_elemRect.bottom;
            const bool edge = (outW > 0 && pt.x >= outW * 95 / 100) || nearBar;
            bool redraw = (edge != m_bMouseRightEdge);
            m_bMouseRightEdge = edge;
            if (IsInfoPage(m_page)) {
                int hover = 0; // level pill under the mouse (1-based)
                for (int l = 0; l < CTvInfo::kLevels; l++) {
                    if (PtInRect(&m_hitLevelPill[l], pt)) {
                        hover = l + 1;
                    }
                }
                redraw = redraw || (hover != m_nArrowHover);
                m_nArrowHover = hover;
            } else {
                const int row = HitRow(pt);
                for (const auto& k : m_hitTypeKeys) { // the keyboard: the key under the mouse
                    if (IsTyping() && row >= 0 && PtInRect(&k.first, pt) && (row != m_nFocus || k.second % 100 != m_nTypeCol)) {
                        m_nTypeCol = k.second % 100;
                        redraw = true;
                    }
                }
                if (row >= 0 && row != m_nFocus && m_nMovingItem < 0 && m_nMadVrPart < 0 && !(SliderKey() >= 0 && HitSlider(pt))) { // not while a bar button is picked up / a madVR row is edited
                    m_nFocus = row;
                    m_nMadVrCarry = -1;
                    redraw = true;
                }
                int hover = RowArrowAt(row, pt);
                if (m_page == Page::MadVR && MadVrAdjusting()) {
                    for (const auto& hp : m_hitMadVrParts) { // the arrows of the value being changed
                        if ((hp.second == kHitTriDown || hp.second == kHitTriUp) && PtInRect(&hp.first, pt)) {
                            hover = (m_nFocus + 1) * 2 + (hp.second == kHitTriUp ? 1 : 0);
                            break;
                        }
                    }
                }
                const bool overSlider = SliderKey() >= 0 && HitSlider(pt);
                if (overSlider) {
                    hover = 0;
                }
                if (overSlider != m_bSliderHover) {
                    m_bSliderHover = overSlider;
                    redraw = true;
                }
                if (hover != m_nRowArrowHover) {
                    m_nRowArrowHover = hover;
                    redraw = true;
                }
            }
            if (redraw) {
                RequestRender();
            }
        }
        return false; // MPC-HC still sees moves (cursor show / hide)
    }

    if (!m_bOpen) {
        return false; // closed: clicks, right-click menu, wheel volume all stay MPC-HC's
    }

    POINT pt;
    if (!ToOutput(pMsg, pt)) {
        return false;
    }
    const bool inside = PtInRect(&m_elemRect, pt) != FALSE;
    m_nLastInput = GetTickCount64();

    switch (msg) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            // On the (visible) scrollbar: jump to that spot and keep following the mouse.
            if (!IsRectEmpty(&m_hitScrollTrack) && m_fScroll > 0.3f && PtInRect(&m_hitScrollTrack, pt)) {
                m_bDragScroll = true;
                ScrollToY(pt.y);
                m_bSwallowLUp = true;
                return true;
            }
            if (SeekOnly() && inside) { // a click on the seek line: the whole bar, which can be dragged on
                m_page = Page::Bar;
                m_nBarRow = 0;
            }
            if (m_page == Page::Bar) {
                if (!inside) {
                    return false; // clicking the video still pauses / double-click fullscreen
                }
                BarButton b;
                if (!IsRectEmpty(&m_hitVolume) && PtInRect(&m_hitVolume, pt)) {
                    // Volume slider: click / drag sets the level
                    m_nBarRow = 1;
                    m_barButton = BarButton::Volume;
                    m_bDragVolume = true;
                    SetVolumeFromX(pt.x);
                } else if (HitButton(pt, b)) {
                    m_nBarRow = 1;
                    m_barButton = b;
                    PressBarButton(b);
                } else if (HitSeek(pt)) {
                    // Click or drag on the seek row: jumps right away and follows the drag
                    // (the mouse is captured, so the drag can leave the bar or the window).
                    m_nBarRow = 0;
                    m_bDragSeek = true;
                    m_rtDragSought = -1;
                    ::SetCapture(pMsg->hwnd);
                    const REFERENCE_TIME t = TimeAtX(pt.x);
                    if (t >= 0) {
                        m_rtPreview = t;
                        DragSeekNow(true);
                    }
                    Render();
                }
                m_bSwallowLUp = true;
                return true; // the bar's background doesn't pause either
            }
            if (m_page == Page::MiniSeek) {
                if (!inside) {
                    return false;
                }
                m_bSwallowLUp = true;
                return true;
            }
            // Colour picker: click / drag on a bar sets that value; outside the panel = Back.
            if (m_page == Page::ColourPicker) {
                if (inside) {
                    for (int i = 0; i < 3; i++) {
                        if (PtInRect(&m_hitPickerBar[i], pt)) {
                            m_nFocus = i;
                            m_nDragPicker = i;
                            PickerSetFromX(i, pt.x);
                        }
                    }
                } else {
                    Back();
                }
                m_bSwallowLUp = true;
                return true;
            }
            // A curve: outside the panel = Back
            if (m_page == Page::Curve) {
                if (inside) {
                    ClickCurve(pt, false);
                } else {
                    Back();
                }
                m_bSwallowLUp = true;
                return true;
            }
            // Scopes: a click on a tab switches, a click outside the panel = Back
            if (m_page == Page::Scopes) {
                if (inside) {
                    for (int k = 0; k < 2; k++) {
                        if (PtInRect(&m_hitInfoTab[k], pt)) {
                            ShowInfoTab(k);
                        }
                    }
                } else {
                    Back();
                }
                m_bSwallowLUp = true;
                return true;
            }
            // Info panels: the level arrows switch level; a click below the panel = Back.
            if (IsInfoPage(m_page)) {
                if (inside) {
                    const int curTab = (m_page == Page::AudioInfo) ? 1 : 0;
                    bool switched = false;
                    for (int k = 0; k < InfoTabCount() && !switched; k++) {
                        if (k != curTab && PtInRect(&m_hitInfoTab[k], pt)) {
                            ShowInfoTab(k); // another tab: video / audio / scopes
                            switched = true;
                        }
                    }
                    if (switched) {
                        m_bSwallowLUp = true;
                        return true;
                    }
                    int level = -1;
                    for (int l = 0; l < CTvInfo::kLevels; l++) {
                        if (PtInRect(&m_hitLevelPill[l], pt)) {
                            level = l;
                        }
                    }
                    if (level >= 0 && level != InfoLevel()) {
                        SetInfoLevel(level);
                        m_nInfoScroll = 0;
                        BuildInfo();
                        Render();
                    }
                } else {
                    Back();
                }
                m_bSwallowLUp = true;
                return true;
            }
            // Lists: click a row = select it, click outside = Back. On a row with "< value >",
            // the left / right arrow areas step the value back / forward like Left / Right.
            if (inside && SliderKey() >= 0 && HitSlider(pt)) {
                // a slider (madVR number, TV option, LAV number): goes there and follows the drag (captured, as the seek row)
                if (m_page == Page::MadVR) {
                    m_nMadVrPart = MvPartValue;
                    m_bMadVrAdjust = true;
                    m_nMadVrCarry = -1;
                    m_nCarouselShow = 0;
                }
                m_nDragSlider = SliderKey();
                m_nDragX0 = m_hitSlider.left;
                m_nDragX1 = m_hitSlider.right;
                m_bSliderCapture = true;
                ::SetCapture(pMsg->hwnd);
                DragSlider(pt.x, true);
                Render();
            } else if (inside) {
                const int row = HitRow(pt);
                if (IsTyping()) {
                    for (const auto& k : m_hitTypeKeys) {
                        if (PtInRect(&k.first, pt)) {
                            PickTypeKey(k.second / 100, k.second % 100);
                            PressTypeKey();
                            break;
                        }
                    }
                } else if (row >= 0 && MadVrClick(row, pt)) {
                    // madVR row: handled (start editing / pick a part / mini view)
                } else if (row >= 0) {
                    m_nFocus = row;
                    const int hit = RowArrowAt(row, pt);
                    const int dir = hit == 0 ? 0 : (hit % 2 == 0 ? -1 : +1);
                    if (dir == 0 || !AdjustRow(dir)) {
                        Activate();
                    }
                }
            } else if (!(m_page == Page::MadVR && m_bMadVrCompact)) { // the mini view stays up while watching (its icon leaves it)
                Back();
            }
            m_bSwallowLUp = true;
            return true;
        }
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            // Right-click on the video next to the bar: MPC-HC's context menu, as usual.
            if ((m_page == Page::Bar || m_page == Page::MiniSeek) && !inside) {
                return false;
            }
            // On the bar or anywhere while a list is open: Back.
            if (m_page == Page::Curve && inside && ClickCurve(pt, true)) {
                // (a point of the curve: removed)
            } else if (m_page == Page::Bar && m_rtPreview >= 0) {
                CancelSeek();
            } else {
                Back();
            }
            m_bSwallowRUp = true;
            return true;
        case WM_MOUSEWHEEL: {
            // One wheel notch reaches us up to three times: MPC-HC's wheel hook (CMouseWheelHook) walks it
            // through PreTranslateMessage for the window under the cursor and for the main window, then the
            // queued message itself arrives; the copies can carry a new message time. So a notch the menu
            // acted on is swallowed when the same message (delta, keys, position) comes again within 30 ms.
            // Notches the menu leaves alone (over the bar: volume) still go on to MPC-HC every time.
            static ULONGLONG handledAt = 0;
            static LPARAM handledPos = 0;
            static WPARAM handledWParam = 0;
            const ULONGLONG nowWheel = GetTickCount64();
            if (pMsg->lParam == handledPos && pMsg->wParam == handledWParam && nowWheel - handledAt < 30) {
                return true;
            }
            if (!(m_page != Page::Bar && m_page != Page::MiniSeek) && !(m_page == Page::MadVR && m_nMadVrPart >= 0)) {
                return false; // over the bar the wheel keeps its MPC-HC meaning (volume)
            }
            handledAt = nowWheel;
            handledPos = pMsg->lParam;
            handledWParam = pMsg->wParam;
        }
            // An active madVR setting: the wheel changes its value (or step size) only right over it. Anywhere
            // else it moves through the list, and a value that comes under the mouse that way isn't changed.
            if (m_page == Page::MadVR && m_nMadVrPart >= 0) {
                int over = -1;
                for (const auto& hp : m_hitMadVrParts) {
                    if (PtInRect(&hp.first, pt)) {
                        over = (hp.second == kHitTriDown || hp.second == kHitTriUp) ? m_nMadVrPart : hp.second;
                        break;
                    }
                }
                if ((over == MvPartValue || over == MvPartStep) && GetTickCount64() - m_nWheelMovedAt > 400) {
                    if (over != m_nMadVrPart) {
                        m_nMadVrCarry = -1;
                    }
                    m_nMadVrPart = over;
                    m_bMadVrAdjust = true;
                    MadVrEditStep(GET_WHEEL_DELTA_WPARAM(pMsg->wParam) > 0 ? 1 : -1);
                    return true;
                }
            }
            m_nWheelMovedAt = GetTickCount64();
            if (m_page == Page::Curve) {
                if (m_bCurvePoints) {
                    HandleCurveKey(GET_WHEEL_DELTA_WPARAM(pMsg->wParam) > 0 ? VK_UP : VK_DOWN, false);
                }
                return true;
            }
            if (m_page == Page::MadVR && m_bMadVrCompact) {
                // mini view: the wheel runs through the settings like Up / Down (an active row stops being
                // active), also right after the mini view was opened from its icon
                m_nMadVrPart = -1;
                m_nMadVrCarry = -1;
                m_bMadVrAdjust = false;
                MoveCompact(GET_WHEEL_DELTA_WPARAM(pMsg->wParam) > 0 ? -1 : 1);
                return true;
            }
            if (m_page != Page::Bar && m_page != Page::MiniSeek) {
                const int dir = GET_WHEEL_DELTA_WPARAM(pMsg->wParam) > 0 ? -1 : 1;
                if (IsInfoPage(m_page)) {
                    Move(dir * 3); // info panels scroll by line
                } else {
                    // lists: the wheel scrolls the page, 2 lines per notch (finer wheels in proportion), gliding
                    ScrollBy(-GET_WHEEL_DELTA_WPARAM(pMsg->wParam) / static_cast<float>(WHEEL_DELTA) * 2.0f);
                }
                return true;
            }
            return false; // over the bar the wheel keeps its MPC-HC meaning (volume)
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// Pages

bool CTvMenu::Open(CMainFrame* pMainFrame, Page page, Page parent)
{
    m_pMainFrame = pMainFrame;
    if (!ChooseOverlay()) {
        TRACE(_T("TV menu: no video window to draw on\n"));
        return false;
    }
    m_bOpen = true;
    m_parent = parent;
    m_mainParent = parent;
    m_nMainFocus = 0;
    m_rtPreview = -1;
    m_nLastInput = GetTickCount64();
    m_fFadeTarget = 1.0f; // m_fFade keeps its value if a fade-out was still running
    if (page == Page::Bar) {
        PickOnBar();
    }
    ShowPage(page, page == Page::Main ? 0 : -1);
    StartTick();
    return true;
}

void CTvMenu::Close()
{
    if (!m_bOpen) {
        return;
    }
    m_bOpen = false;
    CTvScopes::Stop(); // nothing to measure for once the menu is closing
    m_bBarEdit = false; // editing the bar in place ends with the menu
    m_bBarEditCarry = false;
    m_bMadVrCompact = false;
    m_nMadVrPart = -1;
    m_bMadVrAdjust = false;
    m_nCarouselShow = 0;
    m_fCarousel = 0.0f;
    m_fCarouselSlide = 0.0f;
    m_crumbs.clear();
    ApplyPending(); // a track picked with Left/Right counts as chosen
    m_rtPreview = -1;
    // Keys go back to the player at once; the panel fades out (state kept for drawing).
    m_fFadeTarget = 0.0f;
    if (m_fFade <= 0.0f) {
        RemoveNow();
    } else {
        StartTick();
    }
    if (m_page != Page::Pause && (PauseScreenMs() == 1 || (m_bBarCard && m_bStartInfoHeld)) && IsPaused()) { // (a pause card above the bar stays)
        ArmPauseTimer(1); // "Right away": nothing else is open now. By a timer: whatever closed it may play on or open something
        m_bCardNow = true;
    }
}

void CTvMenu::ForceClose()
{
    if (m_bOpen) {
        Close(); // applies a pending Left/Right track choice
    }
    RemoveNow();
}

void CTvMenu::RemoveNow()
{
    PickerLeave();
    StopTick();
    m_bOpen = false;
    if ((m_bDragSeek || m_bSliderCapture) && m_pMainFrame && m_pMainFrame->m_pVideoWnd && ::GetCapture() == m_pMainFrame->m_pVideoWnd->m_hWnd) {
        ::ReleaseCapture(); // closed in the middle of a seek drag
    }
    m_bDragSeek = false;
    m_nDragSlider = -1;
    m_bSliderCapture = false;
    m_bPausedForDrag = false;
    m_rtHover = -1;
    m_nArrowHover = 0;
    m_bDragScroll = false;
    m_bDragVolume = false;
    m_fPreviewFade = m_fPreviewTarget = 0.0f;
    m_nMovingItem = -1;
    m_nListenKey = -1;
    m_nMadVrListen = -1;
    m_bListenHold = false;
    m_nKeyEditRow = -1;
    m_nKeyTag = -1;
    m_bScrollGlide = false;
    m_nDragPicker = -1;
    m_bMouseRightEdge = false;
    m_fScroll = 0.0f;
    m_nScrollShownAt = 0;
    m_info.clear();
    m_hitButtons.clear();
    m_hitRowsVisible = 0;
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_elemRect = {};
    m_page = Page::None;
    m_rows.clear();
    m_fFade = 0.0f;
    m_fFadeTarget = 0.0f;
    EndThumb();
    m_bThumbWarm = false;
    RemoveOsd();
}

void CTvMenu::ShowPage(Page page, int focusRow)
{
    const bool fromPauseCard = m_bOpen && m_page == Page::Pause && m_bPauseTime && m_fFade > 0.5f; // (not one put away before)
    if (m_page == Page::ColourPicker && page != Page::ColourPicker) {
        PickerLeave();
    }
    m_bResetArmed = false; // a Reset that was asking doesn't carry over to another page
    m_madVrUndo.clear();
    m_strMadVrReset.Empty();
    m_bProfileDelete = false;
    if (page != Page::Choices && (page != Page::MadVR || m_nMadVrSub == MvRoot)) {
        m_strEditGroup.Empty(); // the madVR pages show the active profiles again
        m_strEditProfile.Empty();
    }
    if (m_bOpen && (page != m_page || m_bForceTransition) && CTvMode::AnimScale() > 0.0f) {
        StartOldFrame();                   // the page on screen fades out and drifts away...
        m_fFade = std::min(m_fFade, 0.2f); // ...while the new one fades / slides in
    }
    m_nOldSince = 0;
    if (m_bCardMoves) {
        m_fFade = 1.0f; // the pause card was there already, above the bar: only the bar fades
        m_nOldSince = GetTickCount64();
    } else if (page == Page::Pause) {
        m_movePause = {};
    }
    m_bForceTransition = false;
    CancelXfade();
    m_fMorph = 1.0f;
    m_bMadVrCompact = false;
    m_nMadVrPart = -1;
    m_nMadVrCarry = -1;
    m_bMadVrAdjust = false;
    m_nCarouselShow = 0;
    m_fCarousel = 0.0f;
    m_fCarouselSlide = 0.0f;
    m_bModeTagArmed = false;
    m_bTagsReady = false;
    m_nDragSlider = -1;
    m_bSliderHover = false;
    m_page = page;
    if (m_bMessageLow) {
        PlaceMessage(); // clear of this page
    } else if (m_bMessageCorner && page != Page::Bar && page != Page::MiniSeek) {
        HideMessage(); // a menu: not on top of it
    }
    m_bUpdateArmed = false;
    if (m_bNextBar) {
        UpdateNextOverBar(); // the bar went: so does the card above it
    }
    if (page != Page::Scopes) {
        CTvScopes::Stop(); // the scopes only measure while their page is open
    }
    // A new page starts with the highlight in place; only moves within a page crossfade.
    m_rowFade.valid = false;
    m_buttonFade.valid = false;
    m_rowArrowFade.valid = false;
    m_nRowArrowHover = 0;
    m_nMovingItem = -1;
    m_nListenKey = -1;
    m_nKeyNew = -1;
    m_nMadVrListen = -1;
    m_strListenId.Empty();
    m_bListenHold = false;
    m_nKeyEditRow = -1;
    m_nKeyTag = -1;
    m_bScrollGlide = false;
    if (page == Page::Bar || page == Page::MiniSeek || page == Page::NextUp) {
        m_rows.clear();
        if (m_bPauseCardAway && page == Page::Bar) { // with the bar, or after it, the pause card comes again
            m_bPauseCardAway = false;
            ArmPauseTimer(PauseScreenMs());
        }
        const bool cardToo = PauseCardOverBar() && !m_bBarEdit;
        if (cardToo && fromPauseCard) {
            ShowCardOverBar(true); // it stays, and moves above the bar (before that is drawn in its place)
        }
        Render();
        if (cardToo && !fromPauseCard) {
            ArmPauseTimer(PauseScreenMs());
        }
        return;
    }
    if (page == Page::ColourPicker) {
        m_rows.clear();
        m_nFocus = std::clamp(focusRow, 0, 2);
        m_fScroll = 0.0f; // no scrollbar here that could fade out
        Render();
        return;
    }
    if (page == Page::Curve) {
        m_rows.clear();
        m_nFocus = std::clamp(focusRow, 0, CTvCurve::Stops(m_curve) - 1);
        m_fScroll = 0.0f; // no scrollbar here that could fade out
        Render();
        return;
    }
    // Scopes measure only while their page is open
    if (page == Page::Scopes) {
        m_rows.clear();
        CTvInfo::Prepare(m_pMainFrame); // the file's HDR metadata
        CTvScopes::Start(m_pMadVr);
        m_nScopesVersion = 0;
        Render();
        return;
    }
    if (IsInfoPage(page)) {
        m_rows.clear();
        m_nInfoScroll = 0;
        CTvInfo::Prepare(m_pMainFrame); // MediaInfo reads the file in the background
        BuildInfo();
        Render();
        return;
    }
    if (!OnSubStylePage()) {
        HideFilterSubtitles(false); // the list of subtitles says which one shows
    }
    BuildRows();
    if (focusRow < 0) {
        // Track lists open on the current track, like Emby / Jellyfin.
        focusRow = 0;
        for (size_t i = 0; i < m_rows.size(); i++) {
            if (m_rows[i].checked) {
                focusRow = static_cast<int>(i);
                break;
            }
        }
    }
    m_nFocus = std::clamp(focusRow, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    // never start on a section heading or a faded setting: the next usable row, else the one before
    {
        int f = m_nFocus;
        while (f < static_cast<int>(m_rows.size()) && IsSkipped(m_rows[f])) {
            f++;
        }
        if (f >= static_cast<int>(m_rows.size())) {
            f = m_nFocus;
            while (f > 0 && IsSkipped(m_rows[f])) {
                f--;
            }
        }
        m_nFocus = std::clamp(f, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    }
    m_nScroll = std::max(0, (m_rows.empty() ? 0 : m_rows[m_nFocus].line) - MaxRows() + 1);
    Render();
}

void CTvMenu::OpenChild(Page page, int focusRow)
{
    if (page == Page::Main) {
        m_mainParent = m_page;
    } else {
        if (m_page == Page::Main) {
            m_nMainFocus = m_nFocus;
        }
        if ((page == Page::Lav || page == Page::MadVR || page == Page::MenuShape) && (m_page == Page::Audio || m_page == Page::Video)) {
            m_crumbs.push_back({ m_page, m_nFocus, m_parent }); // Back returns into Audio / Video
        }
        m_parent = m_page;
    }
    m_nLastInput = GetTickCount64();
    ShowPage(page, focusRow);
}

void CTvMenu::Back()
{
    if (m_page == Page::SubStyle && m_nLoadedSubRenderer == static_cast<int>(CAppSettings::SubtitleRenderer::XY_SUB_FILTER) &&
            m_nLoadedSubRenderer == static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer()) && CTvXyStyle::NeedsReopen()) {
        ShowMessage(TvText(L"XySubFilter shows the new style when the file is opened again"), 4000, true);
    }
    if (m_bMadVrCompact) {
        // the small live-adjust strip: back to the full madVR list, same row
        SetMadVrCompact(false);
        return;
    }
    if (!m_crumbs.empty() && (m_page == Page::Lav || m_page == Page::MenuShape || (m_page == Page::MadVR && m_nMadVrSub == MvRoot))) {
        const Crumb c = m_crumbs.back();
        m_crumbs.pop_back();
        ShowPage(c.page, c.focus);
        m_parent = c.parent;
        return;
    }
    switch (m_page) {
        case Page::Choices:
            ShowPage(m_choicePage, m_nChoiceFocus); // to the setting the list was for
            if (m_page == Page::MadVR && m_nFocus < static_cast<int>(m_rows.size()) && m_rows[m_nFocus].kind == RowKind::MadVrSetting) {
                RebuildKeepingMadVrFocus(m_rows[m_nFocus].data); // what madVR now reports (rows may appear / go)
                const auto parts = MadVrParts(m_nFocus);
                if (std::find(parts.begin(), parts.end(), MvPartValue) != parts.end()) {
                    m_nMadVrPart = MvPartValue; // still being changed (arrows), as before the list
                    m_bMadVrAdjust = true;
                    Render();
                }
            }
            break;
        case Page::BarAdd:
            ShowPage(Page::Bar, 0); // nothing added: back to editing the bar
            break;
        case Page::ColourPicker:
            // back into the Look submenu, or the subtitle style page
            ShowPage(m_nPickerTarget == 2 ? Page::SubStyle : Page::OptionsSection, m_nOptionsFocus);
            break;
        case Page::Curve:
            ShowPage(Page::SubStyle, m_nOptionsFocus);
            break;
        case Page::OptionsSection:
            if (m_bKeysFromShape) {
                m_bKeysFromShape = false;
                ShowPage(Page::MenuShape, m_nShapeFocus);
                break;
            }
            if (m_nSection == static_cast<int>(kThumbSection)) {
                m_nSection = m_nThumbFrom;
                m_bForceTransition = true;
                ShowPage(Page::OptionsSection, m_nThumbRow);
                break;
            }
            ShowPage(Page::Main, m_nSectionFocus); // the sections are on the Settings page
            break;
        case Page::Backup:
        case Page::About:
        case Page::Updates:
            ShowPage(Page::Main, m_nMainFocus);
            break;
        case Page::UpdateNotes:
            ShowPage(Page::Updates, 0);
            for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
                if (m_rows[i].kind == RowKind::UpdateRow && m_rows[i].data == UpdNotes) {
                    m_nFocus = i;
                }
            }
            ScrollFocusIntoView();
            m_rowFade.valid = false;
            Render();
            break;
        case Page::CardPlace:
            ShowPage(Page::OptionsSection, m_nCardRow);
            break;
        case Page::KeyAdd:
            ShowPage(Page::OptionsSection, m_nKeyAddRow);
            break;
        case Page::BackupFiles:
            ShowPage(Page::Backup, 0);
            break;
        case Page::BackupRestore:
            ShowPage(m_backupRestoreParent, 0);
            break;
        case Page::SubTexture:
            ShowPage(Page::SubStyle, m_nSubTextureReturnFocus);
            break;
        case Page::SubStyle:
            ShowPage(m_subStyleReturn == Page::None ? Page::Main : m_subStyleReturn, m_nSubStyleReturnFocus);
            break;
        case Page::Main:
            if (m_mainParent == Page::Bar) {
                ShowPage(Page::Bar, 0);
            } else {
                Close();
            }
            break;
        case Page::Profiles:
            BackFromProfiles();
            break;
        case Page::MadVR:
            if (m_nMadVrSub != MvRoot && !m_strEditGroup.IsEmpty()) {
                m_nMadVrSub = MvRoot; // a page of a profile: back to that profile
                ShowProfiles(ProfileView::Profile, m_nProfileFocus[static_cast<int>(ProfileView::Profile)]);
                break;
            }
            if (m_nMadVrSub != MvRoot) {
                m_nMadVrSub = MvRoot; // a madVR submenu: back to the panel, on the row it came from
                m_bForceTransition = true; // same page type, new content: transition anyway
                ShowPage(Page::MadVR, m_nMadVrSubFocus);
                break;
            }
            [[fallthrough]];
        case Page::Audio:
        case Page::Subtitles:
        case Page::Options:
        case Page::Lav:
        case Page::Video:
        case Page::Advanced:
        case Page::Chapters:
        case Page::Playlists:
        case Page::VideoInfo:
        case Page::AudioInfo:
        case Page::Scopes:
        case Page::Quit: // from the bar's power button: back to the bar; from Back with nothing open: closes
            if (m_parent == Page::Main) {
                ShowPage(Page::Main, m_nMainFocus);
            } else if (m_parent == Page::Bar) {
                ShowPage(Page::Bar, 0);
            } else {
                Close(); // a list opened straight from its own key closes again
            }
            break;
        default:
            Close();
            break;
    }
}

void CTvMenu::BuildRows()
{
    LARGE_INTEGER b0 = {};
    if (g_perfOn) {
        QueryPerformanceCounter(&b0);
    }
    BuildRowsContent();
    if (g_perfOn) {
        LARGE_INTEGER b1, f;
        QueryPerformanceCounter(&b1);
        QueryPerformanceFrequency(&f);
        g_perfBuildMs += (b1.QuadPart - b0.QuadPart) * 1000.0 / f.QuadPart;
    }
    // Notes are only read: the highlight passes over them (OK on one would act as Back), unless the
    // page has nothing else
    if (std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) { return r.kind != RowKind::Info && !IsSkipped(r); })) {
        for (Row& r : m_rows) {
            r.skip = r.skip || r.kind == RowKind::Info;
        }
    }
    // Layout lines: one column = the row index; two columns = the line within its column
    // (Up / Down still walk the rows in order: down the left column, then the right one).
    m_bTwoColumns = std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) { return r.col == 1; });
    int lines[2] = { 0, 0 };
    for (Row& r : m_rows) {
        const int c = m_bTwoColumns ? std::clamp(r.col, 0, 1) : 0;
        r.col = c;
        r.line = lines[c]++;
    }
    m_nFocus = std::min(m_nFocus, std::max(0, static_cast<int>(m_rows.size()) - 1)); // a list can get shorter under the highlight
}

int CTvMenu::LineCount() const
{
    int n = 0;
    for (const Row& r : m_rows) {
        n = std::max(n, r.line + 1);
    }
    return n;
}

void CTvMenu::BuildRowsContent()
{
    m_rows.clear();
    CMainFrame* pMF = m_pMainFrame;

    switch (m_page) {
        case Page::Main: {
            // Setup only: what's playing now (tracks, delays, info) lives on the bar's own pages
            Row video;
            video.kind = RowKind::OpenVideo; // renderer, madVR, LAV Video, shaders
            video.text = TvText(L"Video");
            video.icon = L"\xE8B2"; // film frame with a play arrow (RenderPanel), like the bar's Video button
            video.value = RendererName(AfxGetAppSettings().iDSVideoRendererType);
            m_rows.push_back(video);

            Row audio;
            audio.kind = RowKind::OpenLav; // LAV Audio: bitstreaming, DRC, delay, output formats
            audio.data = 0;
            audio.text = TvText(L"Audio");
            audio.icon = L"\xE7F5"; // tower speaker, like the bar's Audio button
            audio.value = LavSummary(false);
            m_rows.push_back(audio);

            Row subtitles;
            subtitles.kind = RowKind::OpenSubStyle; // style, position, renderer
            subtitles.text = TvText(L"Subtitles");
            subtitles.icon = L"\xEC42"; // the bar's subtitle icon
            subtitles.value = SubRendererName(static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer()));
            m_rows.push_back(subtitles);

            // The TV options' sections right here (no separate TV options page), then Reset
            Row hTv;
            hTv.kind = RowKind::Heading;
            hTv.text = L"TV options";
            m_rows.push_back(hTv);
            for (size_t si = 0; si < _countof(kOptionSections); si++) {
                if (si == kThumbSection) {
                    continue;
                }
                Row r;
                r.kind = RowKind::OpenSection;
                r.text = kOptionSections[si].heading;
                r.icon = kOptionSections[si].icon;
                r.data = static_cast<int>(si);
                m_rows.push_back(r);
            }
            Row reset;
            reset.icon = L"\xE72C";
            reset.kind = RowKind::ResetOptions;
            reset.text = m_bResetArmed ? L"Press OK again to reset all TV options" : L"Reset TV options to defaults";
            m_rows.push_back(reset);

            Row updates;
            updates.kind = RowKind::OpenUpdates;
            updates.text = L"Updates";
            updates.icon = L"\xE753"; // a cloud, with the mark on it when a new version waits
            if (CTvUpdate::Instance().Waiting()) {
                updates.value = CTvUpdate::Instance().Version();
            }
            m_rows.push_back(updates);

            Row about;
            about.kind = RowKind::OpenAbout;
            about.text = L"About";
            about.icon = L"\xE946"; // info
            m_rows.push_back(about);

            Row hMore;
            hMore.kind = RowKind::Heading;
            hMore.text = L"Other options";
            m_rows.push_back(hMore);
            Row advanced;
            advanced.kind = RowKind::OpenAdvanced;
            advanced.text = L"Advanced (mouse)";
            advanced.icon = L"\xE713";
            m_rows.push_back(advanced);

            Row backup;
            backup.kind = RowKind::OpenBackup;
            backup.text = L"Backup and restore";
            backup.icon = L"\xE8F1"; // library / archive
            m_rows.push_back(backup);

            Row desktop;
            desktop.kind = RowKind::DesktopMode;
            desktop.text = L"Switch to Desktop Mode";
            desktop.icon = L"\xE7F4";
            m_rows.push_back(desktop);

            Row exitRow;
            exitRow.kind = RowKind::ExitPlayer;
            exitRow.text = TvText(L"Exit");
            exitRow.icon = L"\xE7E8"; // power button
            m_rows.push_back(exitRow);
            break;
        }
        case Page::Quit: {
            // Back with nothing open (instead of leaving fullscreen): exit, fullscreen, restart
            Row exitRow;
            exitRow.kind = RowKind::ExitPlayer;
            exitRow.text = TvText(L"Exit");
            exitRow.icon = L"\xE7E8"; // power button
            m_rows.push_back(exitRow);
            const bool fs = pMF && pMF->IsFullScreenMode();
            Row fsRow;
            fsRow.kind = RowKind::ToggleFullscreen;
            fsRow.text = fs ? L"Exit fullscreen" : L"Enter fullscreen";
            fsRow.icon = fs ? L"\xE73F" : L"\xE740";
            m_rows.push_back(fsRow);
            Row restart;
            restart.kind = RowKind::RestartPlayer;
            restart.text = L"Restart player";
            restart.icon = L"\xE72C"; // refresh
            m_rows.push_back(restart);
            break;
        }
        case Page::Chapters: {
            // One row per chapter: its name and start time; the one playing now is marked (and the
            // list opens on it)
            const auto chapters = GetChapters();
            const REFERENCE_TIME pos = pMF->GetPos();
            int current = -1;
            for (int i = 0; i < static_cast<int>(chapters.size()); i++) {
                if (chapters[i].rt <= pos) {
                    current = i;
                }
            }
            for (int i = 0; i < static_cast<int>(chapters.size()); i++) {
                Row r;
                r.kind = RowKind::ChapterRow;
                r.data = i;
                r.text = chapters[i].name;
                if (r.text.IsEmpty()) {
                    r.text.Format(TvFmt(L"Chapter %d"), i + 1);
                }
                r.value = FormatTime(chapters[i].rt);
                r.checked = (i == current);
                m_rows.push_back(r);
            }
            if (chapters.empty()) {
                Row none;
                none.text = L"This file has no chapters";
                m_rows.push_back(none);
            }
            break;
        }
        case Page::Playlists: {
            // One row per playlist of the disc, the longest first: its file name and length; the one playing now is
            // marked (and the list opens on it)
            const CStringW playing = PathFindFileNameW(pMF->lastOpenFile);
            if (HasPlaylists()) {
                int i = 0;
                for (const auto& item : pMF->m_disc.m_MPLSPlaylist) {
                    Row r;
                    r.kind = RowKind::PlaylistRow;
                    r.data = i++;
                    r.text = PathFindFileNameW(item.m_strFileName);
                    r.value = FormatTime(item.Duration());
                    r.checked = r.text.CompareNoCase(playing) == 0;
                    m_rows.push_back(r);
                }
            } else {
                Row none;
                none.text = L"No other Blu-ray playlists";
                m_rows.push_back(none);
            }
            break;
        }
        case Page::Choices: {
            for (int i = 0; i < static_cast<int>(m_choices.size()); i++) {
                if (i < static_cast<int>(m_choiceGroups.size()) && !m_choiceGroups[i].IsEmpty()) {
                    Row group;
                    group.kind = RowKind::Heading;
                    group.text = m_choiceGroups[i];
                    m_rows.push_back(group);
                }
                Row r;
                r.kind = RowKind::ChoiceItem;
                r.data = i;
                r.text = m_choices[i];
                r.checked = (i == m_nChoiceCurrent);
                r.help = i < static_cast<int>(m_choiceHelp.size()) ? m_choiceHelp[i] : CStringW();
                m_rows.push_back(r);
            }
            break;
        }
        case Page::BarAdd: {
            // The bar's "+" (editing the bar in place): every hidden button, then a separator
            for (const BarItem& it : BarLayout()) {
                if (!it.on && it.id != BarButton::Separator) {
                    Row r;
                    r.kind = RowKind::BarAddItem;
                    r.data = static_cast<int>(it.id);
                    r.text = BarButtonName(it.id);
                    m_rows.push_back(r);
                }
            }
            Row sep;
            sep.kind = RowKind::BarAddItem;
            sep.data = static_cast<int>(BarButton::Separator);
            sep.text = TvText(L"Separator");
            m_rows.push_back(sep);
            break;
        }
        case Page::KeyAdd: {
            // Button / key mapping > Add a shortcut: the bar's buttons that have no row there, in its order, also the hidden ones
            for (const BarItem& it : BarLayout()) {
                if (CanAddShortcut(it.id)) {
                    Row r;
                    r.kind = RowKind::KeyAddItem;
                    r.data = static_cast<int>(it.id);
                    r.text = BarButtonName(it.id);
                    m_rows.push_back(r);
                }
            }
            break;
        }
        case Page::SubTexture: {
            Row match;
            match.kind = RowKind::SubTextureSize;
            match.data = CTvMode::SubTextureForDisplay(pMF->GetSafeHwnd());
            match.text = L"Match the display";
            match.value = CTvMode::ValueTextFor(TvOpt::SubTextureRes, match.data);
            match.help = L"OK sets the size nearest to this display's width";
            m_rows.push_back(match);
            Row h;
            h.kind = RowKind::Heading;
            h.text = L"Resolution";
            m_rows.push_back(h);
            const int current = CTvMode::Get(TvOpt::SubTextureRes);
            const auto sizes = CTvMode::Choices(TvOpt::SubTextureRes);
            for (auto it = sizes.rbegin(); it != sizes.rend(); ++it) { // the largest first
                Row r;
                r.kind = RowKind::SubTextureSize;
                r.data = it->first;
                r.text = it->second;
                r.checked = it->first == current;
                r.help = OptionHelp(TvOpt::SubTextureRes);
                m_rows.push_back(r);
            }
            break;
        }
        case Page::About: {
            // Only read: every row is a note, so the highlight walks them (and scrolls) and OK acts as Back
            std::vector<TvAboutLine> about;
            CTvAbout::Build(pMF, RendererName(AfxGetAppSettings().iDSVideoRendererType), about);
            for (const TvAboutLine& a : about) {
                Row r;
                r.kind = a.value.IsEmpty() ? RowKind::Heading : RowKind::Info;
                r.text = a.text;
                r.value = a.own ? CStringW(TvText(a.value)) : a.value;
                m_rows.push_back(r);
            }
            break;
        }
        case Page::Updates:
            BuildUpdateRows();
            break;
        case Page::UpdateNotes:
            BuildUpdateNotes();
            break;
        case Page::Backup:
        case Page::BackupRestore: {
            // Backup and restore: the parts as switches (greyed when there's nothing of it: not set up yet,
            // or not in the backup), then what to do
            const bool restore = (m_page == Page::BackupRestore);
            auto heading = [&](LPCWSTR text) {
                Row h;
                h.kind = RowKind::Heading;
                h.text = text;
                m_rows.push_back(h);
            };
            auto info = [&](LPCWSTR text, const CStringW& value) {
                Row r;
                r.kind = RowKind::Info;
                r.text = text;
                r.value = value;
                r.skip = true; // shown; the focus passes over it
                m_rows.push_back(r);
            };
            if (restore) {
                info(L"Backup", m_backupInfo.name);
                if (!m_backupInfo.created.IsEmpty()) {
                    CStringW made = BackupWhen(m_backupInfo.created);
                    if (!m_backupInfo.player.IsEmpty()) {
                        made.Format(TvFmt(L"%s with %s"), CStringW(made).GetString(), m_backupInfo.player.GetString());
                    }
                    info(L"Made", made);
                }
                if (m_backupInfo.otherPc) {
                    info(L"Made on another PC", CStringW());
                }
                if (m_backupInfo.has[CTvBackup::MadVr] && !m_backupInfo.madVr.IsEmpty()) {
                    const TvMadVrBuild& now = CTvMadVrVersion::Detect();
                    CStringW inBackup = m_backupInfo.madVr;
                    if (now.found && now.name.CompareNoCase(m_backupInfo.madVr) != 0) {
                        inBackup.Format(TvFmt(L"%s (installed: %s)"), m_backupInfo.madVr.GetString(), now.name.GetString());
                    }
                    info(L"madVR in the backup", inBackup);
                }
                heading(L"Restore");
            } else {
                heading(L"Back up");
            }
            for (int part = 0; part < CTvBackup::PartCount; part++) {
                const bool avail = restore ? m_backupInfo.has[part] : m_backupAvail[part];
                const bool on = avail && (restore ? m_restoreSel[part] : m_backupSel[part]);
                Row r;
                r.kind = RowKind::BackupPart;
                r.data = part;
                r.text = CTvBackup::PartName(part);
                r.toggle = on ? 1 : 0;
                r.faded = !avail;
                r.help = CTvBackup::PartNote(part);
                if (!avail) {
                    // backing up: a settings part with nothing stored is still at its defaults; the others say why
                    r.value = restore ? L"Not in this backup"
                              : part == CTvBackup::MadVr ? L"madVR not found"
                              : part == CTvBackup::ShaderFiles ? L"No shader files"
                              : part == CTvBackup::MpcHistory ? L"Nothing saved yet"
                              : L"Defaults, nothing to back up";
                    r.toggle = -1;
                }
                m_rows.push_back(r);
            }
            if (restore && m_backupInfo.otherPc) {
                // made on another PC: its devices may not exist here
                Row keep;
                keep.kind = RowKind::BackupKeepDevices;
                keep.text = L"Keep this PC's audio and display devices";
                keep.toggle = m_bBackupKeepDevices ? 1 : 0;
                keep.help = L"This backup is from another PC: its audio output and display devices may not be here. "
                            L"madVR's display settings belong to its displays";
                m_rows.push_back(keep);
            }
            // The outcome (a restore's result, a restore waiting for the restart) and "Restart the player now"
            // go right above the action, where the focus is, not at the end of the page
            auto outcome = [&]() {
                if (!m_strBackupMsg.IsEmpty()) {
                    info(m_strBackupMsg, CStringW());
                }
                if (m_bBackupNeedRestart) {
                    Row restart;
                    restart.kind = RowKind::RestartPlayer;
                    restart.text = L"Restart the player now to finish";
                    restart.icon = L"\xE72C"; // refresh
                    m_rows.push_back(restart);
                }
            };
            if (restore) {
                outcome();
                Row go;
                go.kind = RowKind::BackupRestoreNow;
                go.text = m_bResetArmed ? L"Press OK again to restore" : L"Restore selected items";
                go.icon = L"\xE777"; // restore
                go.help = L"madVR and files at once; the rest when the player restarts";
                m_rows.push_back(go);
            } else {
                outcome();
                Row now;
                now.kind = RowKind::BackupNow;
                now.text = L"Back up selected items";
                now.icon = L"\xE74E"; // save
                now.help = L"Saves one backup file with the selected items";
                if (!m_strBackupDone.IsEmpty() && m_nBackupDoneAt != 0 && GetTickCount64() - m_nBackupDoneAt < 5000) {
                    now.value = m_strBackupDone; // fades in and out (see BackupDoneAlpha)
                    now.help = m_strBackupDoneHelp;
                }
                m_rows.push_back(now);
                heading(L"Restore");
                Row open;
                open.kind = RowKind::BackupOpenList;
                open.text = L"Restore from a backup";
                open.icon = L"\xE777";
                open.help = L"Pick a backup, then which of its parts to restore";
                m_rows.push_back(open);
                heading(L"Options");
                Row ask;
                ask.kind = RowKind::Option;
                ask.data = static_cast<int>(TvOpt::BackupAsk);
                ask.text = CTvMode::Label(TvOpt::BackupAsk);
                ask.toggle = CTvMode::IsOn(TvOpt::BackupAsk) ? 1 : 0;
                ask.value.Format(L"%s  %s  %s", kTriLeft, CTvMode::ValueText(TvOpt::BackupAsk).GetString(), kTriRight);
                ask.help = OptionHelp(TvOpt::BackupAsk);
                m_rows.push_back(ask);
                if (!CTvMode::IsOn(TvOpt::BackupAsk)) {
                    info(L"Folder", CTvBackup::DefaultFolder());
                }
            }
            break;
        }
        case Page::BackupFiles: {
            if (m_backupList.empty()) {
                Row none;
                none.kind = RowKind::Info;
                none.text.Format(TvFmt(L"No backups in %s"), CTvBackup::DefaultFolder().GetString());
                m_rows.push_back(none);
                break;
            }
            for (int i = 0; i < static_cast<int>(m_backupList.size()); i++) {
                const CTvBackup::Info& b = m_backupList[i];
                Row r;
                r.kind = RowKind::BackupFile;
                r.data = i;
                r.text = b.created.IsEmpty() ? b.name : BackupWhen(b.created);
                int n = 0;
                for (bool h : b.has) {
                    n += h ? 1 : 0;
                }
                r.value.Format(n == 1 ? TvFmt(L"%d part") : TvFmt(L"%d parts"), n);
                if (b.has[CTvBackup::MadVr] && !b.madVr.IsEmpty()) {
                    r.value += L" \x00B7 madVR " + b.madVr;
                }
                m_rows.push_back(r);
            }
            break;
        }
        case Page::Advanced: {
            // The full dialogs, for the mouse; the overlay steps aside while they're open
            Row options;
            options.kind = RowKind::MpcOptions;
            options.text = L"MPC-HC options";
            m_rows.push_back(options);
            if (m_pMadVr) {
                Row mv;
                mv.kind = RowKind::MadVrAction;
                mv.data = MvActionSettingsWindow;
                mv.text = L"madVR settings window";
                m_rows.push_back(mv);
            }
            for (int v = 0; v < 2; v++) {
                Row lav;
                lav.kind = RowKind::LavAction;
                lav.data = v;
                lav.text = v ? L"LAV Video settings window" : L"LAV Audio settings window";
                m_rows.push_back(lav);
            }
            break;
        }
        case Page::Audio: {
            // Decoder and delay first: Up from the first track reaches them (Left/Right adjust the delay)
            Row lav;
            lav.kind = RowKind::OpenLav;
            lav.data = 0;
            lav.text = L"Audio decoder (LAV)";
            lav.value = LavSummary(false);
            m_rows.push_back(lav);

            Row delay;
            delay.kind = RowKind::AudioDelay;
            delay.text = L"Audio delay";
            delay.value = DelayText(pMF, true);
            m_rows.push_back(delay);

            std::vector<TvTrack> tracks;
            if (CTvTracks::GetAudio(pMF, tracks)) {
                for (const auto& t : tracks) {
                    Row r;
                    r.kind = RowKind::AudioTrack;
                    r.text = t.title;
                    r.detail = t.detail;
                    r.checked = t.isCurrent;
                    r.data = t.index;
                    m_rows.push_back(r);
                }
            } else {
                Row r;
                r.text = L"No audio tracks to choose from";
                m_rows.push_back(r);
            }
            break;
        }
        case Page::Subtitles: {
            std::vector<TvTrack> tracks;
            bool on = false;
            const bool haveList = CTvTracks::GetSubtitles(pMF, tracks, on);
            const auto& s = AfxGetAppSettings();
            const auto subRenderer = s.GetSubtitleRenderer();
            const bool none = subRenderer == CAppSettings::SubtitleRenderer::NONE;
            if (tracks.empty() && !pMF->m_subs.m_pDVS && (none || !CAppSettings::IsSubtitleRendererRegistered(subRenderer))) {
                // Nothing draws subtitles: say so, and offer the internal renderer where it works
                Row note;
                note.text = L"No subtitles are shown";
                note.detail = none ? L"The subtitle renderer is set to None" : L"The chosen subtitle renderer isn't installed";
                m_rows.push_back(note);
                if (CAppSettings::IsSubtitleRendererSupported(CAppSettings::SubtitleRenderer::INTERNAL, s.iDSVideoRendererType)) {
                    Row use;
                    use.kind = RowKind::OwnSubRenderer;
                    use.text = L"Use the internal subtitle renderer";
                    if (pMF->GetLoadState() == MLS::LOADED) {
                        use.detail = L"Reopens this file at the same place with the new renderer";
                    }
                    m_rows.push_back(use);
                }
            } else if (haveList) {
                Row style;
                style.kind = RowKind::OpenSubStyle;
                style.text = L"Subtitle options";
                m_rows.push_back(style);

                // Delay above "Off": Up from Off reaches it (Left/Right adjust)
                Row delay;
                delay.kind = RowKind::SubtitleDelay;
                delay.text = L"Subtitle delay";
                delay.value = DelayText(pMF);
                m_rows.push_back(delay);

                Row off;
                off.kind = RowKind::SubtitleOff;
                off.text = TvText(L"Off");
                off.checked = !on || std::none_of(tracks.begin(), tracks.end(), [](const TvTrack& t) { return t.isCurrent; });
                m_rows.push_back(off);
                for (const auto& t : tracks) {
                    Row r;
                    r.kind = RowKind::SubtitleTrack;
                    r.text = t.title;
                    r.detail = t.detail;
                    r.checked = t.isCurrent;
                    r.data = t.index;
                    m_rows.push_back(r);
                }
            } else {
                Row r;
                r.text = L"Subtitles can't be switched here";
                r.detail = L"Needs MPC-HC's own subtitle renderer (Output = madVR)";
                m_rows.push_back(r);
            }
            break;
        }
        case Page::MadVR: {
            // The display madVR is using right now (its bold device); settings only when found
            if (m_nMadVrSub == MvRoot || m_strMadVrDevice.IsEmpty()) {
                m_strMadVrDevice = MadVrActiveDevice(&m_strMadVrDeviceName);
                m_strMadVrDeviceActive = m_strMadVrDevice;
                // another display picked on the panel (several connected): its settings instead
                if (!m_strMadVrDeviceOverride.IsEmpty()) {
                    for (const auto& d : MadVrDeviceList()) {
                        if (d.first == m_strMadVrDeviceOverride) {
                            m_strMadVrDevice = d.first;
                            m_strMadVrDeviceName = d.second;
                        }
                    }
                }
            }
            auto addSettings = [&](int sub) {
                const auto& defs = MadVrDefs();
                for (int i = 0; i < static_cast<int>(defs.size()); i++) {
                    const int state = (defs[i].sub == sub && !defs[i].paired) ? MadVrShowState(i) : 0;
                    if (state == 0) {
                        continue; // e.g. tone mapping settings while HDR is passthrough
                    }
                    Row r;
                    r.faded = (state == 2); // only applies while an on / off above is on
                    r.col = defs[i].col;
                    if (defs[i].kind == MvKind::Heading) {
                        r.kind = RowKind::Heading;
                        r.text = defs[i].label;
                    } else if (defs[i].kind == MvKind::Key || defs[i].kind == MvKind::Folder) {
                        const bool key = defs[i].kind == MvKind::Key;
                        r.kind = RowKind::MadVrText;
                        r.text = MadVrLabel(i);
                        r.data = i;
                        r.value = MadVrValueText(i);
                        r.faded = false;
                        r.help = key ? MadVrKeyHelp(i) : MadVrHelp(i);
                        if (key && i == m_nMadVrListen) {
                            CStringW set;
                            MadVrGet(i, set);
                            r.value = !m_strKeyMessage.IsEmpty() ? m_strKeyMessage : set.IsEmpty() ? CStringW(L"Press a key...") : CStringW(L"Press a key, OK clears it...");
                        }
                        m_rows.push_back(r);
                        CStringW folder;
                        if (!key && MadVrGet(i, folder) && !folder.IsEmpty()) {
                            Row none;
                            none.kind = RowKind::MadVrText;
                            none.text = L"Clear the folder";
                            none.data = i;
                            none.data2 = 1;
                            none.help = L"Measurement files are next to each video again";
                            m_rows.push_back(none);
                        }
                        continue;
                    } else {
                        r.kind = RowKind::MadVrSetting;
                        r.text = MadVrLabel(i);
                        r.data = i;
                        r.help = MadVrHelp(i);
                        const bool pair = (i + 1 < static_cast<int>(defs.size()) && defs[i + 1].paired && defs[i].kind == MvKind::Bool);
                        // prefix = the on / off part, value = the value part (empty while off)
                        if (pair) {
                            r.data2 = i + 1;
                            r.prefix = MadVrValueText(i) == L"On" ? L"On" : L"Off";
                            r.value = MadVrValueText(i + 1); // shown faded while off
                        } else if (defs[i].kind == MvKind::Bool) {
                            r.prefix = MadVrValueText(i);
                            r.toggle = r.prefix == L"On" ? 1 : 0; // a plain on / off: drawn as a switch, OK flips it
                        } else {
                            r.value = MadVrValueText(i);
                        }
                    }
                    m_rows.push_back(r);
                }
            };
            if (m_nMadVrSub == MvModes) {
                addSettings(MvModes);
                Row space;
                space.kind = RowKind::Heading;
                m_rows.push_back(space);
                // Add buttons (each shows what it would add), then madVR's list as tags
                struct AddDef { int action; LPCWSTR label; };
                const AddDef adds[] = {
                    { MvActionAdd2160, L"Add 2160p (4K) modes" }, { MvActionAdd1440, L"Add 1440p modes" },
                    { MvActionAdd1080, L"Add 1080p modes" }, { MvActionAddCurrentRes, L"Add current resolution" },
                    { MvActionAddCurrentMode, L"Add current mode only" },
                };
                for (const auto& a : adds) {
                    Row r;
                    r.kind = RowKind::MadVrAction;
                    r.text = a.label;
                    r.data = a.action;
                    for (const auto& m : MadVrModesFor(a.action)) {
                        if (!r.value.IsEmpty()) {
                            r.value += L", ";
                        }
                        r.value += MadVrModeName(m[0], m[1], m[2], m[3] != 0);
                    }
                    if (r.value.IsEmpty()) {
                        r.value = L"not offered by this display";
                        r.faded = true;
                    }
                    m_rows.push_back(r);
                }
                Row clear;
                clear.kind = RowKind::MadVrAction;
                clear.text = L"Clear list";
                clear.data = MvActionClearModes;
                m_rows.push_back(clear);
                m_madVrModes = MadVrModesList();
                Row head;
                head.kind = RowKind::Heading;
                head.text.Format(m_madVrModes.empty() ? TvFmt(L"In madVR: %d modes (no switching)") : m_madVrModes.size() == 1 ? TvFmt(L"In madVR: %d mode")
                                 : TvFmt(L"In madVR: %d modes"), static_cast<int>(m_madVrModes.size()));
                m_rows.push_back(head);
                const int perLine = kTagsPerLine;
                for (int k = 0; k < static_cast<int>(m_madVrModes.size()); k += perLine) {
                    Row t;
                    t.kind = RowKind::MadVrModeTags;
                    t.data = k;
                    t.data2 = std::min(perLine, static_cast<int>(m_madVrModes.size()) - k);
                    m_rows.push_back(t);
                }
                m_nModeTag = std::clamp(m_nModeTag, 0, std::max(0, static_cast<int>(m_madVrModes.size()) - 1));
                break;
            }
            if (m_nMadVrSub != MvRoot) {
                addSettings(m_nMadVrSub);
                // at the very end (two columns: of the right one)
                const int col = m_rows.empty() ? 0 : m_rows.back().col;
                Row space;
                space.kind = RowKind::Heading;
                space.col = col;
                m_rows.push_back(space);
                Row reset;
                reset.kind = RowKind::MadVrReset;
                reset.text = !m_strMadVrReset.IsEmpty() ? m_strMadVrReset : CStringW(L"Reset this page to madVR's defaults");
                reset.col = col;
                m_rows.push_back(reset);
                break;
            }
            // The panel: madVR's own sections and pages in its order: Devices (the display in use = madVR's bold
            // device, and its settings), Processing, Scaling algorithms, Rendering; then Tools
            auto addSub = [&](int sub, LPCWSTR text) {
                Row r;
                r.kind = RowKind::MadVrOpenSub;
                r.text = text;
                r.data = sub;
                r.help = MadVrSubHelp(sub);
                m_rows.push_back(r);
            };
            auto heading = [&](LPCWSTR text) {
                Row h;
                h.kind = RowKind::Heading;
                h.text = text;
                m_rows.push_back(h);
            };
            heading(L"Devices");
            // The display in use; with more than one display connected, Left / Right pick which
            // madVR device the settings below are for. With one it's just shown (not selectable).
            Row display;
            display.kind = RowKind::Info;
            display.text = L"Display in use";
            display.value = !m_strMadVrDevice.IsEmpty() ? m_strMadVrDeviceName
                            : !m_strMadVrProblem.IsEmpty() ? m_strMadVrProblem : CStringW(L"madVR settings not available");
            if (GetSystemMetrics(SM_CMONITORS) > 1 && MadVrDeviceList().size() > 1) {
                display.kind = RowKind::MadVrDevice;
                display.text = L"Display";
                CStringW name = display.value;
                if (!m_strMadVrDeviceOverride.IsEmpty() && m_strMadVrDevice != m_strMadVrDeviceActive) {
                    name += TvText(L" (not in use)");
                }
                display.value.Format(L"%s  %s  %s", kTriLeft, name.GetString(), kTriRight);
            } else {
                display.skip = true;
            }
            m_rows.push_back(display);
            if (!m_strMadVrDevice.IsEmpty()) {
                addSub(MvProperties, L"Properties");
                addSub(MvCalibration, L"Calibration");
                addSub(MvModes, L"Display modes");
                const CStringW modes = MadVrModesInMadVr();
                m_rows.back().value = !MadVrSwitchesModes() ? CStringW(L"Off") : modes.IsEmpty() ? CStringW(L"none (no switching)") : modes;
                addSub(MvColorGamma, L"Color & gamma");
                addSub(MvHdr, L"HDR");
                m_rows.back().value = MadVrHdrSummary();
                addSub(MvScreen, L"Screen config");
                m_rows.back().value = L"For projectors";
            }
            if (CComQIPtr<IMadVRSettings>(m_pMadVr)) {
                heading(L"Processing");
                addSub(MvDeint, L"Deinterlacing");
                addSub(MvArtifacts, L"Artifact removal");
                addSub(MvEnhance, L"Image enhancements");
                addSub(MvZoom, L"Zoom control");
                heading(L"Scaling algorithms");
                for (const auto& p : { std::make_pair(MvChroma, L"Chroma upscaling"), std::make_pair(MvLumaDown, L"Image downscaling"), std::make_pair(MvLumaUp, L"Image upscaling") }) {
                    addSub(p.first, p.second);
                    const auto& defs = MadVrDefs(); // the algorithm in use: the page's first row
                    const auto first = std::find_if(defs.begin(), defs.end(), [&](const MadVrSettingDef& d) { return d.sub == p.first; });
                    m_rows.back().value = MadVrValueText(static_cast<int>(first - defs.begin()));
                }
                addSub(MvUpRefine, L"Upscaling refinement");
                heading(L"Rendering");
                addSub(MvGeneral, L"General settings");
                addSub(MvWindowed, L"Windowed mode");
                addSub(MvExclusive, L"Exclusive mode");
                addSub(MvStereo, L"Stereo 3d");
                addSettings(MvSmoothMotion); // one on / off + mode row: right here, no submenu
                addSub(MvDither, L"Dithering");
                addSub(MvScreenshots, L"Screenshots");
                addSub(MvTradeQuality, L"Trade quality for performance");
                const int tradeOn = MadVrTradeQualityCount(m_pMadVr);
                m_rows.back().value = tradeOn < 0 ? CStringW() : tradeOn == 0 ? CStringW(L"None") : [tradeOn] {
                    CStringW v;
                    v.Format(TvFmt(L"%d on"), tradeOn);
                    return v;
                }();
                const auto has = [&](int sub) { // some madVR versions don't have these
                    const auto& defs = MadVrDefs();
                    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
                        CStringW v;
                        if (defs[i].sub == sub && MadVrGet(i, v)) {
                            return true;
                        }
                    }
                    return false;
                };
                const bool files = has(MvFiles), keys = has(MvKeys);
                if (files || keys) {
                    heading(L"Configuration");
                }
                if (files) {
                    addSub(MvFiles, L"Files & folders");
                }
                if (keys) {
                    addSub(MvKeys, L"Keyboard shortcuts");
                }
            }
            heading(L"Tools");
            if (CComQIPtr<IMadVRSettings2>(m_pMadVr)) {
                Row profiles;
                profiles.kind = RowKind::OpenProfiles;
                profiles.text = L"Profiles";
                const int groups = static_cast<int>(MadVrProfileGroups().size());
                profiles.value = groups == 0 ? CStringW(L"None") : [groups] {
                    CStringW v;
                    v.Format(groups == 1 ? TvFmt(L"%d group") : TvFmt(L"%d groups"), groups);
                    return v;
                }();
                profiles.help = L"Several sets of values for the same madVR pages, picked by rules or by hand";
                m_rows.push_back(profiles);
            }
            Row stats;
            stats.kind = RowKind::MadVrStats;
            stats.text = L"Statistics (Ctrl+J)";
            if (const CStringW key = MadVrStatsKey(); key.CompareNoCase(L"Ctrl+J") != 0) { // changed in madVR
                stats.text = L"Statistics";
                stats.value = key.IsEmpty() ? CStringW(L"No key set") : key;
            }
            stats.help = L"madVR's own statistics over the picture: what it is doing right now";
            m_rows.push_back(stats);
            Row window;
            window.kind = RowKind::MadVrAction;
            window.text = L"madVR settings window (mouse)";
            window.data = MvActionSettingsWindow;
            window.help = L"All of madVR's settings, in its own window";
            m_rows.push_back(window);
            // which madVR this is (detected from its file; Left / Right override it if that's wrong)
            Row build;
            build.kind = RowKind::Option;
            build.data = static_cast<int>(TvOpt::MadVrBuild);
            build.text = CTvMode::Label(TvOpt::MadVrBuild);
            build.value.Format(L"%s  %s  %s", kTriLeft, CTvMode::ValueText(TvOpt::MadVrBuild).GetString(), kTriRight);
            m_rows.push_back(build);
            break;
        }
        case Page::Profiles:
            BuildProfileRows();
            break;
        case Page::Video: {
            // Quick video options: renderer, madVR, LAV Video, shaders
            const auto& s = AfxGetAppSettings();
            Row renderer;
            renderer.kind = RowKind::VideoRenderer;
            renderer.text = L"Video renderer";
            renderer.value.Format(L"%s  %s  %s", kTriLeft, RendererName(s.iDSVideoRendererType).GetString(), kTriRight);
            m_rows.push_back(renderer);
            // Another renderer than the one this file plays with: say so, and offer to reopen the file
            // (same place, same tracks) so it takes effect now
            const bool rendererPending = m_nLoadedRenderer >= 0 && s.iDSVideoRendererType != m_nLoadedRenderer;
            if (rendererPending) {
                Row reopen;
                reopen.kind = RowKind::ReopenToApply;
                reopen.text = L"Restart playback to apply";
                reopen.icon = L"\xE72C"; // refresh
                reopen.help = L"Reopens this file at the same place with the new renderer";
                m_rows.push_back(reopen);
                Row note;
                note.kind = RowKind::Info;
                note.text.Format(TvFmt(L"Now playing with %s"), RendererName(m_nLoadedRenderer).GetString());
                m_rows.push_back(note);
            } else if (!IsMadVrRenderer()) {
                Row note;
                note.kind = RowKind::Info;
                note.text = L"Renderer changes apply from the next file";
                m_rows.push_back(note);
            } else {
                Row madvr;
                madvr.kind = RowKind::OpenMadVr;
                madvr.text = L"madVR settings";
                madvr.value = MadVrHdrSummary(); // e.g. "Tone map (pixel shaders)"
                m_rows.push_back(madvr);
            }
            Row lav;
            lav.kind = RowKind::OpenLav;
            lav.data = 1;
            lav.text = L"Video decoder (LAV)";
            lav.value = LavSummary(true);
            m_rows.push_back(lav);
            Row shaders;
            shaders.kind = RowKind::ShadersRow;
            shaders.text = L"Pixel shaders";
            if (HaveShaders()) {
                shaders.toggle = ShadersOn(pMF) ? 1 : 0;
            } else { // nothing to switch on: say so (shown only)
                shaders.value = L"None chosen (Play > Shaders)";
                shaders.faded = true;
            }
            m_rows.push_back(shaders);
            if (shaders.toggle == 1 && pMF->m_shaders.m_bTvShadersFailed) {
                Row note;
                note.kind = RowKind::Info;
                note.text.Format(TvFmt(L"%s didn't accept these shaders"), RendererName(m_nLoadedRenderer >= 0 ? m_nLoadedRenderer : s.iDSVideoRendererType).GetString());
                note.skip = true;
                m_rows.push_back(note);
            }
            Row shape;
            shape.kind = RowKind::OpenShape;
            shape.text = L"Menu shape";
            shape.value = CTvMode::ValueText(TvOpt::MenuShape);
            m_rows.push_back(shape);
            break;
        }
        case Page::Lav: {
            // LAV Audio / Video: two columns like LAV's own page; options this LAV doesn't have
            // are left out, and headings only appear above something
            const bool video = (m_nLavPage == 1);
            CComPtr<IBaseFilter> pBF = LavFilter(video);
            if (!pBF) {
                Row info;
                info.kind = RowKind::Info;
                info.text = video ? L"LAV Video isn't playing anything" : L"LAV Audio isn't playing anything";
                info.value = L"start a file to change these";
                m_rows.push_back(info);
            } else {
                const auto& defs = LavDefs();
                Row pendingHead;
                bool havePending = false;
                for (int i = 0; i < static_cast<int>(defs.size()); i++) {
                    const LavDef& d = defs[i];
                    if (d.page != m_nLavPage) {
                        continue;
                    }
                    if (d.kind == LvKind::Heading) {
                        pendingHead = Row();
                        pendingHead.kind = RowKind::Heading;
                        pendingHead.text = d.label;
                        pendingHead.col = d.col;
                        havePending = true;
                        continue;
                    }
                    int v = 0;
                    if (!d.get(pBF, v)) {
                        continue; // this LAV doesn't have it
                    }
                    if (havePending) {
                        m_rows.push_back(pendingHead);
                        havePending = false;
                    }
                    Row r;
                    r.kind = RowKind::LavSetting;
                    r.data = i;
                    r.col = d.col;
                    r.text = d.label;
                    CStringW text;
                    if (d.kind == LvKind::Bool) {
                        text = v ? L"On" : L"Off";
                    } else if (d.kind == LvKind::Choice) {
                        text = (v >= 0 && v < static_cast<int>(d.names.size())) ? CStringW(TvText(d.names[v])) : CStringW(L"?");
                        if (video && wcscmp(d.label, L"Hardware decoder") == 0 && v > 0) {
                            const DWORD support = CComQIPtr<ILAVVideoSettings>(pBF)->CheckHWAccelSupport(static_cast<LAVHWAccel>(v));
                            text += TvText(support == 0 ? L" (not available)" : LavActiveHw(pBF) == v ? L" (in use)" : L"");
                        }
                    } else {
                        text.Format(L"%d%s", v, d.unit);
                    }
                    int dep = 0;
                    r.faded = d.fadeUnless >= 0 && defs[d.fadeUnless].get(pBF, dep) && dep == 0;
                    if (d.kind == LvKind::Bool) {
                        r.toggle = v ? 1 : 0; // drawn as a switch
                    }
                    r.value.Format(L"%s  %s  %s", kTriLeft, text.GetString(), kTriRight); // arrows hidden while faded
                    m_rows.push_back(r);
                }
                Row note;
                note.kind = RowKind::Info;
                note.col = 1;
                note.text = L"Some changes apply from the next file";
                m_rows.push_back(note);
            }
            Row window;
            window.kind = RowKind::LavAction;
            window.col = pBF ? 1 : 0;
            window.data = m_nLavPage;
            window.text = video ? L"LAV Video settings window (mouse)" : L"LAV Audio settings window (mouse)";
            m_rows.push_back(window);
            break;
        }
        case Page::Options: {
            // TV options: one row per section (submenu), then Reset
            for (size_t si = 0; si < _countof(kOptionSections); si++) {
                if (si == kThumbSection) {
                    continue;
                }
                Row r;
                r.kind = RowKind::OpenSection;
                r.text = kOptionSections[si].heading;
                r.data = static_cast<int>(si);
                m_rows.push_back(r);
            }
            Row hReset;
            hReset.kind = RowKind::Heading;
            m_rows.push_back(hReset); // empty heading = a little space before Reset
            Row reset;
            reset.kind = RowKind::ResetOptions;
            reset.text = L"Reset TV options to defaults";
            m_rows.push_back(reset);
            break;
        }
        case Page::OptionsSection:
        case Page::MenuShape:
        case Page::SubStyle: {
            // An options submenu (no headings), or the subtitle style page (sections with headings).
            // TvOpt::Count = the "Subtitle options" row.
            const bool subStyle = (m_page == Page::SubStyle), shapePage = (m_page == Page::MenuShape);
            const OptionSection* sections = subStyle ? kSubStyleSections : shapePage ? kShapeSections : &kOptionSections[std::clamp(m_nSection, 0, static_cast<int>(_countof(kOptionSections)) - 1)];
            const size_t sectionCount = subStyle ? _countof(kSubStyleSections) : shapePage ? _countof(kShapeSections) : 1;
            for (size_t si = 0; si < sectionCount; si++) {
                const OptionSection& s = sections[si];
                if (subStyle || (shapePage && si > 0)) { // (the page's title says the first one)
                    Row h;
                    h.kind = RowKind::Heading;
                    h.text = s.heading;
                    m_rows.push_back(h);
                }
                for (size_t oi = 0; oi < s.opts.size(); oi++) {
                    const TvOpt opt = s.opts[oi];
                    for (const auto& g : s.groups) { // sub-headings inside a long section
                        if (g.first == oi) {
                            Row h;
                            h.kind = RowKind::Heading;
                            h.text = g.second;
                            m_rows.push_back(h);
                        }
                    }
                    if (opt == TvOpt::Count) {
                        Row style;
                        style.kind = RowKind::OpenSubStyle;
                        style.text = L"Subtitle options";
                        style.help = L"Font, size, color, border and position of the subtitles";
                        m_rows.push_back(style);
                        continue;
                    }
                    if (opt == TvOpt::SeekThumb && !OnThumbPage()) {
                        Row thumb;
                        thumb.kind = RowKind::OpenSection;
                        thumb.data = static_cast<int>(kThumbSection);
                        thumb.text = kOptionSections[kThumbSection].heading;
                        thumb.value = CTvMode::ValueText(opt) + L"   " + kMidDot + L"   " + TvText(L"OK to set");
                        thumb.help = OptionHelp(opt);
                        m_rows.push_back(thumb);
                        continue;
                    }
                    if (opt == TvOpt::SubTextureRes) {
                        Row texture;
                        texture.kind = RowKind::OpenSubTexture;
                        texture.text = CTvMode::Label(opt);
                        texture.value = CTvMode::ValueText(opt);
                        texture.help = OptionHelp(opt);
                        m_rows.push_back(texture);
                        continue;
                    }
                    if (CTvCurve::IsCurve(opt)) {
                        const TvCurve curve = CTvCurve::Of(opt);
                        Row edit;
                        edit.kind = RowKind::OpenCurve;
                        edit.data = static_cast<int>(curve);
                        edit.text = CTvMode::Label(opt);
                        edit.value = CStringW(TvText(CTvCurve::PresetName(curve, CTvCurve::Preset(curve)))) + L"   " + kMidDot + L"   " + TvText(L"OK to set");
                        edit.help = OptionHelp(opt);
                        edit.faded = curve == TvCurve::Light && !CTvMode::IsOn(TvOpt::SubScene);
                        m_rows.push_back(edit);
                        continue;
                    }
                    Row r;
                    r.kind = RowKind::Option;
                    r.text = CTvMode::Label(opt);
                    CStringW value = CTvMode::ValueText(opt);
                    if (CTvMode::IsCardPlace(opt)) {
                        if (const CStringW moved = CardOffsetText(CTvMode::CardOf(opt), m_lastOutput.cy); !moved.IsEmpty()) {
                            value.Replace(TvText(L" (default)"), L"");
                            value += moved;
                        }
                    }
                    r.value.Format(L"%s  %s  %s", kTriLeft, value.GetString(), kTriRight);
                    if (CTvMode::IsCardPlace(opt)) {
                        r.value = value + L"   " + kMidDot + L"   " + TvText(L"OK to set"); // a page of its own
                    }
                    r.data = static_cast<int>(opt);
                    r.help = OptionHelp(opt);
                    if (CTvMode::IsOnOff(opt)) {
                        r.toggle = CTvMode::Get(opt) != 0 ? 1 : 0; // drawn as a switch
                    }
                    if (opt == TvOpt::SeekMode && CTvMode::Get(TvOpt::ShowOnSeek) == 2) {
                        // With nothing shown while seeking it always jumps right away (InstantSeek):
                        // nothing to choose, so a fixed, dimmed line without arrows.
                        r.kind = RowKind::Info;
                        r.value = L"Right away (nothing is shown)";
                    }
                    // Only matters while another option is on: faded, no arrows, can't be changed
                    if ((opt == TvOpt::SubShadowOpacity && CTvMode::Get(TvOpt::SubShadowDepth) == 0) ||
                        (opt == TvOpt::SubOutlineOpacity && CTvMode::Get(TvOpt::SubOutlineWidth) == 0 &&
                         CTvMode::Get(TvOpt::SubBorderStyle) == 0) ||
                        (opt == TvOpt::SmoothPlayhead && CTvMode::AnimScale() <= 0.0f) || // Animations Off: no glide
                        (opt == TvOpt::SmoothScrub && InstantSeek()) ||                   // jumps at once: no preview
                        (opt == TvOpt::SeekCardPlace && CTvMode::Get(TvOpt::ShowOnSeek) != 1) ||          // only the time box has a place
                        ((opt == TvOpt::SeekThumbSize || opt == TvOpt::SeekThumbOpacity || opt == TvOpt::SeekThumbSmooth || opt == TvOpt::SeekThumbGpu) && !CTvMode::IsOn(TvOpt::SeekThumb)) ||
                        (opt == TvOpt::StartInfoSec && !CTvMode::IsOn(TvOpt::StartInfoOn)) ||
                        ((opt == TvOpt::PauseScreen || opt == TvOpt::PauseCardBar) && !CTvMode::IsOn(TvOpt::PauseScreenOn)) || // pause screen off (its key still shows it)
                        (opt == TvOpt::ResumeLast && !CTvMode::IsOn(TvOpt::RememberFilePos)) || // no positions kept
                        (opt == TvOpt::BarPausePlay && (CTvMode::Get(TvOpt::BarOpensOn) == 0 || !CTvMode::IsOn(TvOpt::ShowOnPause))) || // Play anyway, or no bar
                        ((opt == TvOpt::NextAutoPlay || opt == TvOpt::NextPopupSec || opt == TvOpt::NextOverBar) && !CTvMode::IsOn(TvOpt::NextPopup)) || // no pop-up: nothing starts
                        (opt == TvOpt::WrapWhileHeld &&!CTvMode::IsOn(TvOpt::WrapAround)) ||   // no wrapping at all
                        (opt == TvOpt::BarFill && CTvMode::Get(TvOpt::BarRaise) == 0) || // at the bottom: nothing below it
                        (opt == TvOpt::ShapeSubtitleSize && !CTvMode::IsOn(TvOpt::ShapeSubtitles))) { // the subtitles keep their shape
                        r.faded = true;
                    }
                    m_rows.push_back(r);
                    if (opt == TvOpt::AccentColour || opt == TvOpt::BackgroundColour || opt == TvOpt::SubColour) {
                        Row picker;
                        picker.kind = RowKind::OpenPicker;
                        picker.data = opt == TvOpt::SubColour ? 2 : opt == TvOpt::BackgroundColour ? 1 : 0; // what the picker edits
                        picker.text = opt == TvOpt::SubColour ? L"Custom text color" : opt == TvOpt::BackgroundColour ? L"Custom background color" : L"Custom color";
                        m_rows.push_back(picker);
                    }
                }
                if (s.barButtons) {
                    // The bar's buttons in their order: Left/Right show / hide, OK picks one up
                    // to move it with Up/Down (within its side of the bar), OK again puts it down.
                    Row h;
                    h.kind = RowKind::Heading;
                    h.text = L"Buttons";
                    m_rows.push_back(h);
                    Row edit;
                    edit.kind = RowKind::BarEditStart;
                    edit.text = L"Edit the bar in place";
                    edit.icon = L"";
                    m_rows.push_back(edit);
                    const auto layout = BarLayout();
                    for (size_t bi = 0; bi < layout.size(); bi++) {
                        const BarItem& it = layout[bi];
                        Row r;
                        r.kind = RowKind::BarItemRow;
                        r.data = static_cast<int>(bi);
                        r.text = BarButtonName(it.id);
                        r.data2 = it.id == BarButton::Separator ? 1 : 0; // drawn as a line (RenderPanel)
                        if (m_nMovingItem == static_cast<int>(bi)) {
                            r.text = CStringW(kArrowUpDown) + L"  " + r.text;
                            r.value = L"Moving: Up / Down, OK to drop";
                        } else if (it.id == BarButton::Separator) {
                            r.value.Format(TvFmt(L"%s  remove  %s"), kTriLeft, kTriRight);
                        } else if (!CanHide(it.id)) {
                            r.value = L"Always shown";
                        } else {
                            r.value.Format(L"%s  %s  %s", kTriLeft, it.on ? L"Shown" : L"Hidden", kTriRight);
                        }
                        r.checked = false;
                        m_rows.push_back(r);
                    }
                    Row add;
                    add.kind = RowKind::AddSeparator;
                    add.text = L"Add a separator";
                    m_rows.push_back(add);
                }
                if (s.keys) {
                    // Two columns: the first three groups (TV menu, Playback, Jumps) on the left, the rest
                    // on the right; Up / Down stay in a column, Left / Right change it
                    int group = -1;
                    for (size_t ki = 0; ki < _countof(kKeyActions); ki++) {
                        if (IsBarShortcut(kKeyActions[ki].id) && m_nKeyNew != static_cast<int>(ki) && KeyBindings(kKeyActions[ki].id).empty()) {
                            continue; // not added
                        }
                        if (kKeyActions[ki].id == 0) { // group heading
                            const auto layout = BarLayout();
                            if (group == 0 && std::any_of(layout.begin(), layout.end(), [](const BarItem& it) { return CanAddShortcut(it.id); })) { // the end of "TV menu"
                                Row add;
                                add.kind = RowKind::KeyAdd;
                                add.text = CStringW(L"+  ") + TvText(L"Add a shortcut");
                                add.help = L"Pick one of the bar's buttons, then press the key that opens it";
                                m_rows.push_back(add);
                            }
                            group++;
                            Row h;
                            h.kind = RowKind::Heading;
                            h.text = TvText(kKeyActions[ki].name);
                            h.col = group >= 3 ? 1 : 0;
                            m_rows.push_back(h);
                            continue;
                        }
                        Row r;
                        r.col = group >= 3 ? 1 : 0;
                        r.kind = RowKind::KeyRow;
                        r.data = static_cast<int>(ki);
                        r.text = TvText(kKeyActions[ki].name);
                        if (m_nListenKey == static_cast<int>(ki)) {
                            r.value = !m_strKeyMessage.IsEmpty() ? m_strKeyMessage
                                      : m_bListenHold ? CStringW(L"Press the key to hold...") : CStringW(L"Press a key...");
                        } else {
                            r.value = KeyText(kKeyActions[ki].id);
                        }
                        r.help = HoldCommand(kKeyActions[ki].id) == 0
                                 ? L"OK: set a key, edit the keys or clear"
                                 : L"OK: set a key, set a hold (0.6 s), edit the keys or clear. Arrows and holds work only while the bar and menus are hidden";
                        m_rows.push_back(r);
                    }
                }
            }
            if (shapePage) {
                Row space;
                space.kind = RowKind::Heading;
                m_rows.push_back(space);
                Row keys;
                keys.kind = RowKind::OpenShapeKeys;
                keys.text = L"Keys";
                keys.help = L"Set a key for each shape, or one that steps through them";
                m_rows.push_back(keys);
                Row reset;
                reset.kind = RowKind::ResetShape;
                reset.text = m_bResetArmed ? L"Press OK again to reset the menu shape" : L"Reset to defaults";
                m_rows.push_back(reset);
            }
            if (subStyle) {
                // Which filter draws the subtitles; a change takes effect when the file is opened again
                const int subRenderer = static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer());
                Row hRenderer;
                hRenderer.kind = RowKind::Heading;
                hRenderer.text = L"Renderer";
                m_rows.push_back(hRenderer);
                Row renderer;
                renderer.kind = RowKind::SubRenderer;
                renderer.text = L"Subtitle renderer";
                renderer.value.Format(L"%s  %s  %s", kTriLeft, SubRendererName(subRenderer).GetString(), kTriRight);
                renderer.help = subRenderer == static_cast<int>(CAppSettings::SubtitleRenderer::VS_FILTER)
                                ? L"VSFilter draws into the video: HDR films lose their colors, and low resolutions get soft subtitles"
                                : subRenderer == static_cast<int>(CAppSettings::SubtitleRenderer::XY_SUB_FILTER)
                                ? L"XySubFilter has a style of its own; the switch below gives it this one"
                                : L"The subtitle style only applies to the internal renderer";
                m_rows.push_back(renderer);
                const bool xy = subRenderer == static_cast<int>(CAppSettings::SubtitleRenderer::XY_SUB_FILTER);
                if (xy) {
                    Row own;
                    own.kind = RowKind::Option;
                    own.data = static_cast<int>(TvOpt::XyOwnStyle);
                    own.text = CTvMode::Label(TvOpt::XyOwnStyle);
                    own.value.Format(L"%s  %s  %s", kTriLeft, CTvMode::ValueText(TvOpt::XyOwnStyle).GetString(), kTriRight);
                    own.toggle = CTvMode::IsOn(TvOpt::XyOwnStyle) ? 1 : 0;
                    own.help = L"For text subtitles without a style of their own; off puts XySubFilter's own style back";
                    m_rows.push_back(own);
                }
                if (m_nLoadedSubRenderer >= 0 && (subRenderer != m_nLoadedSubRenderer || (xy && CTvXyStyle::NeedsReopen()))) {
                    Row reopen;
                    reopen.kind = RowKind::ReopenToApply;
                    reopen.text = L"Restart playback to apply";
                    reopen.icon = L"\xE72C"; // refresh
                    reopen.help = L"Reopens this file at the same place with the new renderer";
                    m_rows.push_back(reopen);
                }
                Row hReset;
                hReset.kind = RowKind::Heading;
                m_rows.push_back(hReset); // a little space before Reset
                Row reset;
                reset.kind = RowKind::ResetSubStyle;
                reset.text = m_bResetArmed ? L"Press OK again to reset the subtitle style" : L"Reset subtitle style to defaults";
                m_rows.push_back(reset);
            }
            break;
        }
        default:
            break;
    }
}

void CTvMenu::Move(int delta, bool mayWrap)
{
    if (IsInfoPage(m_page)) {
        // Info panels have no selection: Up/Down (and the wheel) turn pages of the detail columns.
        const int page = std::clamp(m_nInfoScroll + delta, 0, std::max(0, m_nInfoPages - 1));
        if (page != m_nInfoScroll) {
            m_nInfoScroll = page;
            ShowScrollbar();
            Render();
        }
        return;
    }
    if (m_rows.empty()) {
        return;
    }
    if (m_bResetArmed || m_bProfileDelete || m_bUpdateArmed || (m_madVrUndo.empty() && !m_strMadVrReset.IsEmpty())) {
        m_bUpdateArmed = false; // the same for "Install now"
        m_bResetArmed = false; // moved away from a Reset row that was asking: nothing is reset
        m_bProfileDelete = false; // the same for deleting a profile or group
        m_strMadVrReset.Empty(); // (a finished madVR reset keeps its Undo)
        BuildRows();
    }
    // Clamp at the ends instead of wrapping, like TV apps do. Section headings are skipped.
    const int last = static_cast<int>(m_rows.size()) - 1;
    const int step = delta > 0 ? 1 : -1;
    int focus = m_nFocus;
    for (int n = 0; n < std::abs(delta); n++) {
        int next = focus + step;
        while (next >= 0 && next <= last && IsSkipped(m_rows[next])) { // headings, faded settings
            next += step;
        }
        if (next < 0 || next > last) {
            break;
        }
        if (m_bTwoColumns && (m_page == Page::MadVR || m_page == Page::OptionsSection) && m_rows[next].col != m_rows[focus].col) {
            break; // two columns: Up / Down stay in the column, Left / Right change it
        }
        focus = next;
    }
    const int oldScroll = m_nScroll;
    if (focus == m_nFocus) {
        // At the top: still scroll up to show a heading above the first row
        if (step < 0 && m_nScroll > 0) {
            m_nScroll = 0;
            ShowScrollbar();
            Render();
            return;
        }
        // "Wrap around at the ends": a fresh press at the last row goes to the first, and back.
        // Two columns read as one list: the end of the left column goes on at the top of the right
        // one, the end of the right one back to the top of the left (and the same upwards).
        if (!mayWrap || std::abs(delta) != 1 || !CTvMode::IsOn(TvOpt::WrapAround)) {
            return;
        }
        int target = -1;
        if (m_bTwoColumns && (m_page == Page::MadVR || m_page == Page::OptionsSection)) {
            std::vector<int> order; // selectable rows, column by column, top to bottom
            for (int i = 0; i <= last; i++) {
                if (!IsSkipped(m_rows[i])) {
                    order.push_back(i);
                }
            }
            std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
                return m_rows[a].col != m_rows[b].col ? m_rows[a].col < m_rows[b].col : m_rows[a].line < m_rows[b].line;
            });
            const int n = static_cast<int>(order.size());
            const int p = static_cast<int>(std::find(order.begin(), order.end(), m_nFocus) - order.begin());
            if (n > 0 && p < n) {
                target = order[((p + step) % n + n) % n];
            }
        } else {
            for (int k = 0; k <= last; k++) {
                const int i = step > 0 ? k : last - k;
                if (!IsSkipped(m_rows[i])) {
                    target = i;
                    break;
                }
            }
        }
        if (target < 0 || target == m_nFocus) {
            return;
        }
        focus = target;
    }
    m_nFocus = focus;
    CarryMadVrPart(); // madVR pages: a value being changed stays so on the next row
    // Keep the focused line (and a heading directly above it) in view; scrolling is by line,
    // which is the row index for one column and the line within its column for two
    const int line = m_rows[m_nFocus].line;
    const bool headingAbove = m_nFocus > 0 && m_rows[m_nFocus - 1].kind == RowKind::Heading && m_rows[m_nFocus - 1].col == m_rows[m_nFocus].col;
    // The first row the highlight can reach: everything above it too (headings, notes, faded rows can't be selected)
    const int topWanted = line < MaxRows() && NothingToPickAbove(m_nFocus) ? 0 : headingAbove ? m_rows[m_nFocus - 1].line : line;
    if (topWanted < m_nScroll) {
        m_nScroll = topWanted;
    } else if (line >= m_nScroll + MaxRows()) {
        m_nScroll = line - MaxRows() + 1;
    }
    // The last row the highlight can reach: show the notes under it too (they can't be selected)
    if (step > 0 && std::none_of(m_rows.begin() + m_nFocus + 1, m_rows.end(), [&](const Row& r) { return !IsSkipped(r) && r.col == m_rows[m_nFocus].col; })) {
        int end = 0;
        for (const Row& r : m_rows) {
            if (r.col == m_rows[m_nFocus].col) {
                end = std::max(end, r.line + 1);
            }
        }
        m_nScroll = std::max(m_nScroll, std::min(line, end - MaxRows()));
    }
    if (m_nScroll != oldScroll) {
        ShowScrollbar(); // the list scrolled
    }
    Render();
}

bool CTvMenu::AdjustRow(int dir)
{
    if (m_rows.empty()) {
        return false;
    }
    const RowKind kind = m_rows[m_nFocus].kind;
    if (m_rows[m_nFocus].faded && IsSettingRow(kind)) {
        return true; // faded: only applies while another setting is on, so it can't be changed
    }
    if (IsCardPlaceRow(m_rows[m_nFocus])) {
        return true; // set on its own page (OK), where the card shows
    }
    if (m_rows[m_nFocus].toggle >= 0) {
        m_nToggleAnimKey = ToggleKey(m_rows[m_nFocus]); // the switch slides to its new side
        m_nToggleAnimStart = GetTickCount64();
    }
    if (kind == RowKind::UpdateRow) {
        if (m_rows[m_nFocus].toggle >= 0) {
            DoUpdateAction(m_rows[m_nFocus].data);
        }
    } else if (kind == RowKind::SubtitleDelay) {
        CTvTracks::ChangeSubtitleDelay(m_pMainFrame, dir * CTvMode::Get(TvOpt::SubDelayStepMs));
        m_rows[m_nFocus].value = DelayText(m_pMainFrame);
        Render();
    } else if (kind == RowKind::AudioDelay) {
        CTvTracks::ChangeAudioDelay(m_pMainFrame, dir * CTvMode::Get(TvOpt::AudioDelayStepMs));
        m_rows[m_nFocus].value = DelayText(m_pMainFrame, true);
        Render();
    } else if (kind == RowKind::Option) {
        CTvMode::Step(static_cast<TvOpt>(m_rows[m_nFocus].data), dir);
        if (m_rows[m_nFocus].data == static_cast<int>(TvOpt::OverlayMode)) {
            SwitchOverlay(); // takes effect right away
        }
        BuildRows();
        ScrollFocusIntoView(); // the bar's height changes how long the list can be
        Render();
    } else if (kind == RowKind::BackupKeepDevices) {
        m_bBackupKeepDevices = !m_bBackupKeepDevices;
        m_bResetArmed = false;
        BuildRows();
        Render();
    } else if (kind == RowKind::BackupPart) {
        const int part = std::clamp(m_rows[m_nFocus].data, 0, CTvBackup::PartCount - 1);
        bool* sel = m_page == Page::BackupRestore ? m_restoreSel : m_backupSel;
        sel[part] = !sel[part];
        m_bResetArmed = false; // a restore that was asking asks again for the new choice
        BuildRows();
        Render();
    } else if (kind == RowKind::OpenAudio || kind == RowKind::OpenSubtitles) {
        CycleTrack(kind, dir);
    } else if (kind == RowKind::LavSetting) {
        LavStep(m_rows[m_nFocus].data, dir);
    } else if (kind == RowKind::VideoRenderer) {
        // MPC-HC's renderer setting (Options > Playback > Output); used from the next file
        auto& s = AfxGetAppSettings();
        const int n = static_cast<int>(_countof(kRenderers));
        int i = static_cast<int>(std::find(kRenderers, kRenderers + n, s.iDSVideoRendererType) - kRenderers);
        i = (i >= n) ? 0 : ((i + dir) % n + n) % n;
        s.iDSVideoRendererType = kRenderers[i];
        s.SaveSettings();
        BuildRows();
        Render();
    } else if (kind == RowKind::SubRenderer) {
        const auto list = SubRenderers();
        const int n = static_cast<int>(list.size());
        const int i = static_cast<int>(std::find(list.begin(), list.end(), static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer())) - list.begin());
        SetSubRenderer(list[((i + dir) % n + n) % n]);
        BuildRows();
        Render();
    } else if (kind == RowKind::ShadersRow) {
        ToggleShaders(m_pMainFrame);
        BuildRows();
        Render();
    } else if (kind == RowKind::ArrowRow) {
        // the next / previous action in the list
        const int slot = m_rows[m_nFocus].data;
        const auto choices = ArrowChoices(slot % 2 == 1);
        const int n = static_cast<int>(choices.size());
        auto it = std::find(choices.begin(), choices.end(), ArrowAction(slot));
        int i = it == choices.end() ? 0 : static_cast<int>(it - choices.begin());
        i = ((i + dir) % n + n) % n;
        SetArrowAction(slot, choices[i]);
        BuildRows();
        Render();
    } else if (kind == RowKind::MadVrDevice) {
        // the next / previous madVR device; back at the one in use = no override
        const auto list = MadVrDeviceList();
        if (list.size() > 1) {
            int i = 0;
            for (int k = 0; k < static_cast<int>(list.size()); k++) {
                if (list[k].first == m_strMadVrDevice) {
                    i = k;
                }
            }
            const int n = static_cast<int>(list.size());
            i = ((i + dir) % n + n) % n;
            m_strMadVrDeviceOverride = (list[i].first == m_strMadVrDeviceActive) ? CStringW() : list[i].first;
            const int focus = m_nFocus;
            BuildRows();
            m_nFocus = std::clamp(focus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            m_rowFade.valid = false;
            Render();
        }
    } else if (kind == RowKind::MadVrSetting) {
        const Row r = m_rows[m_nFocus];
        if (r.data2 >= 0) {
            // on/off with its number: Left / Right change the number, only while it's on
            if (r.prefix == L"On") {
                StepMadVrSetting(r.data2, dir);
            }
        } else {
            StepMadVrSetting(r.data, dir);
        }
        RebuildKeepingMadVrFocus(r.data); // shows what madVR now reports; rows may appear / go
    } else if (kind == RowKind::BarItemRow) {
        auto layout = BarLayout();
        const int i = m_rows[m_nFocus].data;
        if (m_nMovingItem >= 0 || i < 0 || i >= static_cast<int>(layout.size()) || !CanHide(layout[i].id)) {
            return true; // nothing to switch (or a button is being moved)
        }
        if (layout[i].id == BarButton::Separator) {
            // Left / Right on a separator removes it
            layout.erase(layout.begin() + i);
            SaveBarLayout(layout);
            BuildRows();
            m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            m_rowFade.valid = false;
            Render();
            return true;
        }
        layout[i].on = !layout[i].on;
        if (layout[i].id == BarButton::Stats) {
            CTvMode::SetText(_T("MadVrButtonSet"), _T("1")); // chosen by hand: no longer follows the renderer
        }
        SaveBarLayout(layout);
        BuildRows();
        Render();
    } else {
        return false;
    }
    return true;
}

// Bar buttons submenu: moves the picked-up button one place up / down within its side.
// Editing the bar in place ---------------------------------------------------
// What the bar shows while editing, left to right, as indices into BarLayout(): every shown button
// (Chapters too, even for files without chapters) and every separator. The "+" follows the last one.
std::vector<int> CTvMenu::BarEditItems()
{
    std::vector<int> out;
    const auto layout = BarLayout();
    for (int i = 0; i < static_cast<int>(layout.size()); i++) {
        if (layout[i].on || layout[i].id == BarButton::Separator) {
            out.push_back(i);
        }
    }
    return out;
}

void CTvMenu::StartBarEdit()
{
    m_bBarEdit = true;
    m_bBarEditCarry = false;
    m_nBarEditSel = 0;
    m_nBarRow = 1;
    m_crumbs.clear();
    ShowPage(Page::Bar, 0);
}

// Back from editing: to Control bar options, on the "Edit the bar in place" row
void CTvMenu::EndBarEdit()
{
    m_bBarEdit = false;
    m_bBarEditCarry = false;
    ShowPage(Page::OptionsSection, 0);
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::BarEditStart) {
            m_nFocus = i;
            ScrollFocusIntoView();
            Render();
            break;
        }
    }
}

bool CTvMenu::HandleBarEditKey(UINT vk, bool isRepeat)
{
    auto layout = BarLayout();
    const auto items = BarEditItems();
    const int n = static_cast<int>(items.size());
    m_nBarEditSel = std::clamp(m_nBarEditSel, 0, n); // n = the "+"
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT: {
            const int dir = vk == VK_RIGHT ? 1 : -1;
            if (m_bBarEditCarry && m_nBarEditSel < n) {
                // move the picked item one place within its side (never past the "+")
                const int to = m_nBarEditSel + dir;
                if (to < 0 || to >= n) {
                    return true;
                }
                const int a = items[m_nBarEditSel], b = items[to];
                if (IsLeftButton(layout[a].id) != IsLeftButton(layout[b].id)) {
                    return true; // the end of its side of the bar
                }
                std::swap(layout[a], layout[b]);
                SaveBarLayout(layout);
                m_nBarEditSel = to;
            } else {
                m_nBarEditSel = std::clamp(m_nBarEditSel + dir, 0, n);
            }
            Render();
            return true;
        }
        case VK_RETURN:
            if (isRepeat) {
                return true;
            }
            if (m_nBarEditSel == n) {
                m_bBarEditCarry = false;
                OpenChild(Page::BarAdd, 0); // the "+": hidden buttons and a separator
            } else {
                m_bBarEditCarry = !m_bBarEditCarry; // pick up / put down
                Render();
            }
            return true;
        case VK_DOWN:
            // remove: a separator goes, a button is hidden (Play / Pause and Settings always stay)
            if (!isRepeat && !m_bBarEditCarry && m_nBarEditSel < n) {
                const int li = items[m_nBarEditSel];
                if (layout[li].id == BarButton::Separator) {
                    layout.erase(layout.begin() + li);
                } else if (CanHide(layout[li].id)) {
                    layout[li].on = false;
                } else {
                    return true;
                }
                SaveBarLayout(layout);
                m_nBarEditSel = std::min(m_nBarEditSel, static_cast<int>(BarEditItems().size()));
                Render();
            }
            return true;
        case VK_UP:
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                if (m_bBarEditCarry) {
                    m_bBarEditCarry = false; // put it down where it is
                    Render();
                } else {
                    EndBarEdit();
                }
            }
            return true;
        default:
            return true; // nothing else acts while editing
    }
}

void CTvMenu::MoveBarItem(int dir)
{
    auto layout = BarLayout();
    const int i = m_nMovingItem;
    const int j = i + dir;
    if (i < 0 || j < 0 || i >= static_cast<int>(layout.size()) || j >= static_cast<int>(layout.size()) ||
        IsLeftButton(layout[i].id) != IsLeftButton(layout[j].id)) {
        return; // end of its side of the bar
    }
    std::swap(layout[i], layout[j]);
    SaveBarLayout(layout);
    m_nMovingItem = j;
    m_nFocus += dir; // rows follow the layout order
    BuildRows();
    const int oldScroll = m_nScroll;
    if (m_nFocus < m_nScroll) {
        m_nScroll = m_nFocus;
    } else if (m_nFocus >= m_nScroll + MaxRows()) {
        m_nScroll = m_nFocus - MaxRows() + 1;
    }
    if (m_nScroll != oldScroll) {
        ShowScrollbar();
    }
    m_rowFade.valid = false; // the highlight moves with the button, no crossfade
    Render();
}

// The position of the info card or the time box: OK opens the page that sets it
bool CTvMenu::IsCardPlaceRow(const Row& row)
{
    return row.kind == RowKind::Option && CTvMode::IsCardPlace(static_cast<TvOpt>(row.data));
}

// A row with a value to choose (not a switch): Left / Right or a click on its arrows step it, OK lists the values
bool CTvMenu::IsChoiceRow(const Row& row)
{
    return row.toggle < 0 && (row.kind == RowKind::Option || row.kind == RowKind::VideoRenderer || row.kind == RowKind::SubRenderer || row.kind == RowKind::MadVrDevice ||
                              row.kind == RowKind::ArrowRow || row.kind == RowKind::LavSetting);
}

// Values that are plain numbers with very many steps (outline width, LAV's delay) have no list: Left / Right only
bool CTvMenu::HasChoiceList(const Row& row)
{
    if (!IsChoiceRow(row)) {
        return false;
    }
    switch (row.kind) {
        case RowKind::Option: {
            const int n = CTvMode::ChoiceCount(static_cast<TvOpt>(row.data));
            if (IsCardPlaceRow(row)) {
                return false; // OK opens the live view instead (Activate)
            }
            return n > 1 && n <= 40 && !CTvMode::IsRange(static_cast<TvOpt>(row.data));
        }
        case RowKind::LavSetting:
            return LavDefs()[row.data].kind == LvKind::Choice;
        case RowKind::VideoRenderer:
        case RowKind::SubRenderer:
        case RowKind::MadVrDevice:
            return true;
        default:
            return false;
    }
}

// ---- Profiles page: madVR's profile groups (TvMadVrProfiles). Groups > a group > a profile > its madVR pages; changes to a
// profile's pages don't need it to be the active one.

namespace
{
    // the madVR pages a group can hold, by folder in madVR's order
    const int kProfileSubs[] = { MvDeint, MvArtifacts, MvEnhance, MvZoom, MvChroma, MvLumaDown, MvLumaUp, MvUpRefine,
                                 MvGeneral, MvWindowed, MvExclusive, MvStereo, MvSmoothMotion, MvDither, MvScreenshots, MvTradeQuality,
                                 MvProperties, MvCalibration, MvModes, MvColorGamma, MvHdr, MvScreen };

    // madVR's sections in its order: a profile group holds pages of one of them
    const struct { LPCWSTR at, name; } kProfileSections[] = {
        { L"", L"Devices" }, { L"processing", L"Processing" }, { L"scalingParent", L"Scaling algorithms" }, { L"rendering", L"Rendering" },
    };

    // a page of that section which isn't in a group yet
    bool ProfileSubFree(int sub, int section, const std::vector<CTvMadVrProfiles::Group>& groups)
    {
        CStringW at, page;
        return MadVrSubFolder(sub, at, page) && at == kProfileSections[section].at &&
               std::none_of(groups.begin(), groups.end(), [&](const auto& one) { return one.Has(page); });
    }

    LPCWSTR MadVrSubName(int sub)
    {
        return MadVrSubTitle(sub) + wcslen(L"madVR  ");
    }

    // our page for one of madVR's page folders; MvRoot: none (only in madVR's own window)
    int MadVrSubOf(const CStringW& page)
    {
        for (int sub : kProfileSubs) {
            CStringW at, folder;
            if (MadVrSubFolder(sub, at, folder) && folder.CompareNoCase(page) == 0) {
                return sub;
            }
        }
        return MvRoot;
    }

    CStringW ProfilePageNames(const std::vector<CStringW>& pages, LPCWSTR separator)
    {
        CStringW out;
        for (const CStringW& p : pages) {
            const int sub = MadVrSubOf(p);
            out += (out.IsEmpty() ? CStringW() : CStringW(separator)) + (sub == MvRoot ? p : CStringW(TvText(MadVrSubName(sub))));
        }
        return out;
    }
}

// ---- Typing a name or a command line with a remote: lines of keys, the arrows pick one and OK types it. A real keyboard can be
// used at any time.

namespace
{
    const int kTypeActions = 5; // the last line: Shift, Space ... Done
    const int kMaxName = 60, kMaxCommand = 1000;
    const LPCWSTR kNotInNames = L"\\\"{}|"; // they would break madVR's paths and rules
}

std::vector<CStringW> CTvMenu::TypeLine(int line) const
{
    if (line == kTypeActions) {
        std::vector<CStringW> keys = { TvText(L"Shift"), TvText(L"Space"), TvText(L"Delete"), TvText(L"Clear") };
        if (!TypingName()) {
            keys.push_back(TvText(L"Browse"));
        }
        keys.push_back(TvText(L"Done"));
        return keys;
    }
    CStringW signs = line == 0 ? L"1234567890" : line == 1 ? L"qwertyuiop" : line == 2 ? L"asdfghjkl-" : line == 3 ? L"zxcvbnm._,"
                     : TypingName() ? (m_bTypeUpper ? L"?*%$~;/^[]" : L"()&+:!#@='")
                                    : (m_bTypeUpper ? L"+*?!@#;~[]" : L"\\/:\"'()&%=");
    if (m_bTypeUpper && line >= 1 && line <= 3) {
        signs.MakeUpper();
    }
    std::vector<CStringW> keys;
    for (int i = 0; i < signs.GetLength(); i++) {
        keys.push_back(CStringW(signs[i]));
    }
    return keys;
}

CStringW CTvMenu::TypeProblem() const
{
    if (!TypingName()) {
        return L""; // an empty command line: nothing is run
    }
    CStringW name = m_strTyped;
    name.Trim();
    if (name.IsEmpty()) {
        return L"A name is needed";
    }
    if (m_typeFor == TypeFor::GroupName) {
        for (const auto& g : m_profileGroups) {
            if (g.at == m_profileGroup.at && g.name != m_profileGroup.name && g.name.CompareNoCase(name) == 0) {
                return L"Another profile group has this name";
            }
        }
    } else if (m_profilePages.empty()) { // not for a new group: that has no profiles yet
        for (const auto& p : m_profileGroup.profiles) {
            if (!(m_typeFor == TypeFor::ProfileName && p.name == m_strProfile) && p.name.CompareNoCase(name) == 0) {
                return L"Another profile has this name";
            }
        }
    }
    return L"";
}

void CTvMenu::StartTyping(TypeFor what, const CStringW& text)
{
    m_typeFor = what;
    m_strTyped = text;
    m_bTypeUpper = m_bTypeUpperOnce = TypingName() && text.IsEmpty();
    m_nTypeCol = 0;
    ShowProfiles(ProfileView::Typing, 2); // on the letters
}

void CTvMenu::AddTyped(const CStringW& text)
{
    for (int i = 0; i < text.GetLength() && m_strTyped.GetLength() < (TypingName() ? kMaxName : kMaxCommand); i++) {
        const wchar_t c = text[i];
        if (c >= L' ' && c != 0x7F && !(TypingName() && wcschr(kNotInNames, c))) {
            m_strTyped += c;
        }
    }
    if (m_bTypeUpperOnce) {
        m_bTypeUpper = m_bTypeUpperOnce = false;
    }
}

void CTvMenu::PickTypeKey(int line, int key)
{
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::TypeKeys && m_rows[i].data == line) {
            m_nFocus = i;
            m_nTypeCol = std::clamp(key, 0, std::max(0, static_cast<int>(TypeLine(line).size()) - 1));
        }
    }
}

void CTvMenu::PressTypeKey()
{
    if (m_nFocus < 0 || m_nFocus >= static_cast<int>(m_rows.size()) || m_rows[m_nFocus].kind != RowKind::TypeKeys) {
        return;
    }
    const int line = m_rows[m_nFocus].data;
    const auto keys = TypeLine(line);
    m_nTypeCol = std::clamp(m_nTypeCol, 0, std::max(0, static_cast<int>(keys.size()) - 1));
    if (line != kTypeActions) {
        AddTyped(keys[m_nTypeCol]);
    } else if (m_nTypeCol == static_cast<int>(keys.size()) - 1) {
        if (TypeProblem().IsEmpty()) {
            TypingDone();
        }
        return;
    } else {
        switch (m_nTypeCol) {
            case 0:
                m_bTypeUpper = !m_bTypeUpper;
                m_bTypeUpperOnce = false;
                break;
            case 1:
                m_strTyped += m_strTyped.GetLength() < (TypingName() ? kMaxName : kMaxCommand) ? L" " : L"";
                break;
            case 2:
                m_strTyped.Truncate(std::max(0, m_strTyped.GetLength() - 1));
                break;
            case 3:
                m_strTyped.Empty();
                break;
            default:
                BrowseCommand();
                break;
        }
    }
    BuildRows();
    m_rowFade.valid = false;
    Render();
}

bool CTvMenu::HandleTypingKey(UINT vk, bool isRepeat)
{
    if (vk == VK_RETURN) { // held on Delete or Space: repeats
        const bool repeats = m_nFocus < static_cast<int>(m_rows.size()) && m_rows[m_nFocus].data == kTypeActions && (m_nTypeCol == 1 || m_nTypeCol == 2);
        if (!isRepeat || repeats) {
            PressTypeKey();
        }
        return true;
    }
    if (vk != VK_LEFT && vk != VK_RIGHT && vk != VK_UP && vk != VK_DOWN) {
        return false;
    }
    int line = m_nFocus < static_cast<int>(m_rows.size()) ? std::max(0, m_rows[m_nFocus].data) : 0;
    const int n = static_cast<int>(TypeLine(line).size());
    if (vk == VK_LEFT || vk == VK_RIGHT) {
        PickTypeKey(line, (m_nTypeCol + (vk == VK_RIGHT ? 1 : -1) + n) % n);
    } else {
        line = (line + (vk == VK_DOWN ? 1 : -1) + kTypeActions + 1) % (kTypeActions + 1);
        const int to = static_cast<int>(TypeLine(line).size());
        PickTypeKey(line, (m_nTypeCol * 2 + 1) * to / (n * 2)); // the key above / below it, also where the keys are wider
    }
    m_rowFade.valid = false;
    Render();
    return true;
}

// A real keyboard: letters go into the text, Backspace takes the last one away, Ctrl+V pastes. After that OK / Enter is Done.
bool CTvMenu::HandleTypingInput(const MSG* pMsg)
{
    if (pMsg->message != WM_KEYDOWN) {
        return false;
    }
    const UINT vk = static_cast<UINT>(pMsg->wParam);
    if ((ExtraKey(true) && vk == ExtraKey(true)) || (ExtraKey(false) && vk == ExtraKey(false))) {
        return false;
    }
    switch (vk) {
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_RETURN: case VK_ESCAPE: case VK_BROWSER_BACK:
            return false; // the menu's own keys
        case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_CAPITAL:
            return true;
    }
    m_nLastInput = GetTickCount64();
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    if (vk == VK_BACK || vk == VK_DELETE) {
        if (m_strTyped.IsEmpty()) {
            return vk != VK_BACK || (pMsg->lParam & (1 << 30)) != 0; // a remote's Back with nothing typed: leave
        }
        m_strTyped.Truncate(m_strTyped.GetLength() - 1);
    } else if (ctrl && !alt) {
        if (vk != L'V' || !::OpenClipboard(m_pMainFrame->m_hWnd)) {
            return true;
        }
        CStringW text;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                text = CStringW(p, static_cast<int>(wcsnlen(p, std::min<size_t>(kMaxCommand, GlobalSize(h) / sizeof(wchar_t)))));
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        AddTyped(text);
    } else if (LOWORD(pMsg->wParam) == VK_PACKET) { // a letter sent by a program, e.g. a phone used as the remote
        AddTyped(CStringW(static_cast<wchar_t>(HIWORD(pMsg->wParam))));
    } else {
        BYTE state[256] = {};
        GetKeyboardState(state);
        wchar_t typed[8] = {};
        const int n = ToUnicode(vk, (pMsg->lParam >> 16) & 0xFF, state, typed, _countof(typed), 4); // 4: accents waiting for a letter stay
        if (n <= 0 || typed[0] < L' ') {
            return false; // volume, play ... keep working
        }
        AddTyped(CStringW(typed, n));
    }
    PickTypeKey(kTypeActions, 99); // Done
    BuildRows();
    m_rowFade.valid = false;
    Render();
    return true;
}

void CTvMenu::BrowseCommand()
{
    CFileDialog dlg(TRUE, nullptr, nullptr, OFN_FILEMUSTEXIST | OFN_HIDEREADONLY,
                    CString(TvText(L"Programs")) + _T(" (*.exe;*.bat;*.cmd)|*.exe;*.bat;*.cmd|") + TvText(L"All files") + _T(" (*.*)|*.*||"), m_pMainFrame);
    // its own last folder, first Program Files: not where the last video was, and the player's Open window keeps its folder
    CComPtr<IFileOpenDialog> shell;
    shell.Attach(dlg.GetIFileOpenDialog());
    if (shell) {
        static const GUID kPrograms = { 0x6d1c2f0a, 0x3b7e, 0x4c55, { 0x9a, 0x41, 0x5e, 0x0b, 0x7d, 0x92, 0xc3, 0x18 } };
        shell->SetClientGuid(kPrograms);
        CComPtr<IShellItem> programs;
        if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&programs)))) {
            shell->SetDefaultFolder(programs);
        }
    }
    if (dlg.DoModal() == IDOK) {
        m_strTyped = CStringW(dlg.GetPathName());
        if (m_strTyped.Find(L' ') >= 0) {
            m_strTyped = L'"' + m_strTyped + L'"';
        }
        PickTypeKey(kTypeActions, 99);
    }
    m_nLastInput = GetTickCount64();
}

void CTvMenu::TypingDone()
{
    CStringW text = m_strTyped;
    text.Trim();
    switch (m_typeFor) {
        case TypeFor::NewName:
            MakeProfile(text);
            break;
        case TypeFor::ProfileName:
            RenameProfile(text);
            break;
        case TypeFor::GroupName:
            if (CTvMadVrProfiles::Rename(m_pMadVr, m_profileGroup, L"", text)) {
                m_profileGroup.name = text;
                g_madVrFolders++;
            } else {
                ProfileFailed();
            }
            ShowProfiles(ProfileView::Group, m_nProfileFocus[static_cast<int>(ProfileView::Group)]);
            break;
        default:
            if (!CTvMadVrProfiles::SetText(m_pMadVr, m_profileGroup, m_strProfile, m_typeFor == TypeFor::RunOn ? L"activateCmdline" : L"deactivateCmdline", text)) {
                ProfileFailed();
            }
            ShowProfiles(ProfileView::Profile, m_nProfileFocus[static_cast<int>(ProfileView::Profile)]);
            break;
    }
}

void CTvMenu::RenameProfile(const CStringW& name)
{
    if (CTvMadVrProfiles::Rename(m_pMadVr, m_profileGroup, m_strProfile, name)) {
        m_strProfile = name;
        g_madVrFolders++;
    } else {
        ProfileFailed();
    }
    ShowProfiles(ProfileView::Profile, m_nProfileFocus[static_cast<int>(ProfileView::Profile)]);
}

void CTvMenu::ProfileFailed()
{
    m_pMainFrame->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"madVR didn't take the change - nothing was changed"), 4000);
}

std::vector<CTvMadVrProfiles::Group> CTvMenu::MadVrProfileGroups()
{
    std::vector<CTvMadVrProfiles::Group> out;
    for (const CStringW& at : { CStringW(L"processing"), CStringW(L"scalingParent"), CStringW(L"rendering"), m_strMadVrDevice }) {
        const auto groups = CTvMadVrProfiles::Groups(m_pMadVr, at);
        out.insert(out.end(), groups.begin(), groups.end());
    }
    return out;
}

// where a section's groups are in madVR's settings; the first one is the display in use (empty: none)
CStringW CTvMenu::ProfileSection(int section) const
{
    return section == 0 ? m_strMadVrDevice : CStringW(kProfileSections[section].at);
}

void CTvMenu::ShowProfiles(ProfileView view, int focus)
{
    m_profileView = view;
    m_bForceTransition = true; // same page type, new content: transition anyway
    ShowPage(Page::Profiles, focus);
}

void CTvMenu::BuildProfileRows()
{
    auto add = [this](int action, const CStringW& text, int data2 = -1) -> Row& {
        Row r;
        r.kind = RowKind::ProfileRow;
        r.data = action;
        r.data2 = data2;
        r.text = text;
        m_rows.push_back(r);
        return m_rows.back();
    };
    auto heading = [this](const CStringW& text) {
        Row h;
        h.kind = RowKind::Heading;
        h.text = text;
        m_rows.push_back(h);
    };
    auto addKey = [&](int action, LPCWSTR label, LPCWSTR id, const CStringW& key) { // a shortcut; OK waits for the next key pressed
        Row& r = add(action, label);
        const bool waits = m_nMadVrListen >= 0 && m_strListenId == id;
        r.value = !waits ? (key.IsEmpty() ? CStringW(L"None") : key) : !m_strKeyMessage.IsEmpty() ? m_strKeyMessage
                  : key.IsEmpty() ? CStringW(L"Press a key...") : CStringW(L"Press a key, OK clears it...");
        r.help = MadVrKeyUse(key);
    };
    if (m_profileView == ProfileView::Group || m_profileView == ProfileView::Profile) {
        CTvMadVrProfiles::Group now; // as madVR has it now
        if (CTvMadVrProfiles::Find(m_pMadVr, m_profileGroup.at, m_profileGroup.name, now)) {
            m_profileGroup = now;
        }
    }
    const auto& g = m_profileGroup;
    const auto active = g.Active();
    switch (m_profileView) {
        case ProfileView::Groups: {
            // as in madVR's window: its sections, each with its groups and a button to create one
            m_profileGroups = MadVrProfileGroups();
            const auto& groups = m_profileGroups;
            for (int section = 0; section < static_cast<int>(_countof(kProfileSections)); section++) {
                const CStringW at = ProfileSection(section);
                if (at.IsEmpty()) {
                    continue; // no display known to madVR
                }
                heading(section == 0 ? m_strMadVrDeviceName : CStringW(kProfileSections[section].name));
                for (int i = 0; i < static_cast<int>(groups.size()); i++) {
                    if (groups[i].at == at) {
                        Row& r = add(ProfOpenGroup, groups[i].name, i);
                        const auto use = groups[i].Active();
                        r.value = use ? use->name : CStringW();
                        r.help = ProfilePageNames(groups[i].pages, L", ");
                    }
                }
                if (std::any_of(std::begin(kProfileSubs), std::end(kProfileSubs), [&](int sub) { return ProfileSubFree(sub, section, groups); })) {
                    add(ProfNewGroup, L"Create profile group", section).help = L"Pick the madVR pages that should have several sets of values";
                }
            }
            break;
        }
        case ProfileView::Group: {
            for (int i = 0; i < static_cast<int>(g.profiles.size()); i++) {
                Row& r = add(ProfOpenProfile, g.profiles[i].name, i);
                r.checked = g.profiles[i].active;
                r.value = g.profiles[i].key; // its shortcut
                r.help = r.checked ? L"Active now. OK: its settings, duplicate or delete it" : L"OK: activate it, its settings, duplicate or delete it";
            }
            add(ProfNew, L"Add profile").help = L"Starts as a copy of the active profile";
            if (!g.rules.IsEmpty()) {
                Row& r = add(ProfAutomatic, L"Auto select the profile");
                r.toggle = g.automatic ? 1 : 0;
                r.help = L"By the rules below; activating a profile yourself turns it off";
                heading(L"Profile auto select rules (change them in madVR's window)");
                int pos = 0;
                for (CStringW line = g.rules.Tokenize(L"\r\n", pos); pos >= 0; line = g.rules.Tokenize(L"\r\n", pos)) {
                    Row text;
                    text.kind = RowKind::Info;
                    text.skip = true;
                    text.text = line;
                    text.text.Replace(L"\t", L"  ");
                    m_rows.push_back(text);
                }
            }
            heading(L"Pages in this group");
            Row pages;
            pages.kind = RowKind::Info;
            pages.skip = true;
            pages.text = ProfilePageNames(g.pages, L", ");
            m_rows.push_back(pages);
            heading(L"");
            Row& name = add(ProfGroupName, L"Profile group name");
            name.value = g.name;
            name.help = L"OK: another name";
            addKey(ProfGroupKey, L"Keyboard shortcut to toggle profiles", L"keyToggleProfiles", g.key);
            Row& r = add(ProfDeleteGroup, m_bProfileDelete ? L"Press OK again to delete the group and its profiles" : L"Delete profile group");
            r.help = L"The pages keep the settings of the active profile";
            break;
        }
        case ProfileView::Profile: {
            const bool inUse = active && active->name == m_strProfile;
            Row& use = add(ProfUse, inUse ? L"Active now" : L"Activate this profile");
            use.checked = false;
            use.faded = inUse && !(g.automatic && !g.rules.IsEmpty());
            use.help = !g.rules.IsEmpty() ? L"Instead of what the rules select, until auto select is turned on again" : L"madVR changes to it right away";
            if (inUse && !use.faded) {
                use.text = L"Keep this profile active";
            }
            heading(L"Its settings");
            for (const CStringW& p : g.pages) {
                const int sub = MadVrSubOf(p);
                if (sub != MvRoot) {
                    add(ProfPage, MadVrSubName(sub), sub).help = inUse ? L"Changes show right away" : L"Changes show when this profile is active";
                } else {
                    Row other;
                    other.kind = RowKind::Info;
                    other.skip = true;
                    other.text = p;
                    other.value = L"in madVR's window";
                    m_rows.push_back(other);
                }
            }
            heading(L"Profile");
            const auto self = std::find_if(g.profiles.begin(), g.profiles.end(), [this](const auto& p) { return p.name == m_strProfile; });
            if (self != g.profiles.end()) {
                Row& name = add(ProfRename, L"Profile name");
                name.value = self->name;
                name.help = L"OK: another name; the rules of this group follow";
                addKey(ProfKey, L"Keyboard shortcut to activate this profile", L"keyActivateProfile", self->key);
                const auto addCommand = [&](int action, LPCWSTR label, const CStringW& command, LPCWSTR what) {
                    Row& r = add(action, label);
                    r.value = command.IsEmpty() ? CStringW(L"None") : command.GetLength() > 36 ? command.Left(35) + L"\x2026" : command;
                    r.help = command.IsEmpty() ? CStringW(what) : command;
                };
                addCommand(ProfRunOn, L"Command line when activated", self->onActivate, L"Command line to execute when this profile is activated");
                addCommand(ProfRunOff, L"Command line when deactivated", self->onDeactivate, L"Command line to execute when this profile is deactivated");
            }
            add(ProfNew, L"Duplicate profile").help = L"Starts as a copy of this profile";
            if (g.profiles.size() > 1) {
                Row& r = add(ProfDelete, m_bProfileDelete ? L"Press OK again to delete this profile" : L"Delete profile");
                r.help = g.rules.Find(L'"' + m_strProfile + L'"') >= 0 ? L"The rules of this group use it: change them in madVR's window" : L"Its settings are lost";
            }
            break;
        }
        case ProfileView::NewGroup: {
            const auto groups = MadVrProfileGroups();
            heading(m_nProfileSection == 0 ? m_strMadVrDeviceName : CStringW(kProfileSections[m_nProfileSection].name)); // a group's pages are all from one section
            for (int sub : kProfileSubs) {
                if (!ProfileSubFree(sub, m_nProfileSection, groups)) {
                    continue;
                }
                Row& r = add(ProfPagePick, MadVrSubName(sub), sub);
                r.toggle = std::find(m_profilePages.begin(), m_profilePages.end(), sub) != m_profilePages.end() ? 1 : 0;
                r.help = MadVrSubHelp(sub);
            }
            heading(L"");
            Row& r = add(ProfPagesDone, L"Create profile group");
            r.faded = m_profilePages.empty();
            r.help = L"Next: a name for its first profile, which gets the settings as they are now";
            break;
        }
        case ProfileView::Typing: {
            CStringW help = TypeProblem();
            if (help.IsEmpty()) {
                help = TypingName() ? L"A real keyboard can be used too" : L"A program and its options. Browse picks the program; a real keyboard can be used too";
            }
            for (int line = -1; line <= kTypeActions; line++) {
                Row r;
                r.kind = RowKind::TypeKeys;
                r.data = line;
                r.skip = line < 0;
                r.help = help;
                if (line < 0) {
                    r.text = m_strTyped;
                } else {
                    for (const auto& k : TypeLine(line)) {
                        r.text += k;
                    }
                }
                m_rows.push_back(r);
            }
            break;
        }
        case ProfileView::Name:
            add(ProfTypeName, L"Type a name");
            for (int i = 0; i < static_cast<int>(m_profileNames.size()); i++) {
                add(ProfName, m_profileNames[i], i);
            }
            break;
    }
}

void CTvMenu::BackFromProfiles()
{
    const auto focus = [this](ProfileView v) { return m_nProfileFocus[static_cast<int>(v)]; };
    switch (m_profileView) {
        case ProfileView::Group:
        case ProfileView::NewGroup:
            ShowProfiles(ProfileView::Groups, focus(ProfileView::Groups));
            break;
        case ProfileView::Profile:
            ShowProfiles(ProfileView::Group, focus(ProfileView::Group));
            break;
        case ProfileView::Typing: // to the names offered, or the row it was asked from
            if (m_typeFor == TypeFor::NewName || m_typeFor == TypeFor::ProfileName) {
                ShowProfiles(ProfileView::Name, 0);
            } else {
                const ProfileView to = m_typeFor == TypeFor::GroupName ? ProfileView::Group : ProfileView::Profile;
                ShowProfiles(to, focus(to));
            }
            break;
        case ProfileView::Name: // to where it was asked for: a new group, a group or a profile
            if (!m_profilePages.empty()) {
                ShowProfiles(ProfileView::NewGroup, focus(ProfileView::NewGroup));
            } else if (m_profileNameFrom == ProfileView::Profile) {
                ShowProfiles(ProfileView::Profile, focus(ProfileView::Profile));
            } else {
                ShowProfiles(ProfileView::Group, focus(ProfileView::Group));
            }
            break;
        default:
            m_nMadVrSub = MvRoot;
            ShowPage(Page::MadVR, m_nProfilesFocus);
            break;
    }
}

// A new profile (a copy of the one opened), or the first one of a new group
void CTvMenu::MakeProfile(const CStringW& name)
{
    if (m_profilePages.empty()) {
        if (!CTvMadVrProfiles::Copy(m_pMadVr, m_profileGroup, m_strProfile, name)) {
            ProfileFailed();
            BackFromProfiles();
            return;
        }
        m_strProfile = name; // straight to the new profile, to change its settings
        g_madVrFolders++;
        m_nProfileFocus[static_cast<int>(ProfileView::Group)] = static_cast<int>(m_profileGroup.profiles.size());
        ShowProfiles(ProfileView::Profile, 0);
        return;
    }
    CTvMadVrProfiles::Group made;
    std::vector<CStringW> pages;
    CStringW page;
    for (int sub : kProfileSubs) { // in madVR's order
        if (std::find(m_profilePages.begin(), m_profilePages.end(), sub) != m_profilePages.end()) {
            MadVrSubFolder(sub, made.at, page);
            pages.push_back(page);
        }
    }
    if (made.at.IsEmpty()) {
        made.at = m_strMadVrDevice;
    }
    // named after its pages; pages can only be in one group, but its name must be new
    const auto groups = MadVrProfileGroups();
    const CStringW base = pages.size() > 3 ? ProfilePageNames({ pages.begin(), pages.begin() + 3 }, L" + ") + L" ..." : ProfilePageNames(pages, L" + ");
    made.name = base;
    for (int n = 2; std::any_of(groups.begin(), groups.end(), [&](const auto& one) { return one.name.CompareNoCase(made.name) == 0; }); n++) {
        made.name.Format(L"%s %d", base.GetString(), n);
    }
    if (!CTvMadVrProfiles::Create(m_pMadVr, made.at, pages, made.name, name)) {
        ProfileFailed();
        BackFromProfiles();
        return;
    }
    CTvMadVrProfiles::Use(m_pMadVr, made, name); // madVR has none in use until the next file
    g_madVrFolders++;
    m_profilePages.clear();
    m_profileGroup = made;
    m_nProfileFocus[static_cast<int>(ProfileView::Groups)] = 0;
    ShowProfiles(ProfileView::Group, 0);
}

void CTvMenu::ActivateProfileRow(const Row& row)
{
    if (row.faded) {
        return;
    }
    const ProfileView from = m_profileView;
    const int here = m_nFocus;
    m_nProfileFocus[static_cast<int>(from)] = here;
    const bool asked = m_bProfileDelete;
    m_bProfileDelete = false;
    const auto failed = [this] { ProfileFailed(); };
    const auto rebuild = [this, here] {
        g_madVrFolders++;
        BuildRows();
        m_nFocus = std::clamp(here, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
        ScrollFocusIntoView();
        m_rowFade.valid = false;
        Render();
    };
    // the names offered for a new profile: common ones and "Profile N", without those the group has
    const auto askName = [&](const std::vector<CTvMadVrProfiles::Profile>& taken) {
        m_profileNames.clear();
        const auto offer = [&](const CStringW& name) {
            if (std::none_of(taken.begin(), taken.end(), [&](const auto& p) { return p.name.CompareNoCase(name) == 0; })) {
                m_profileNames.push_back(name);
                return true;
            }
            return false;
        };
        for (int n = 1;; n++) {
            CStringW name;
            name.Format(TvFmt(L"Profile %d"), n);
            if (offer(name)) {
                break;
            }
        }
        for (LPCWSTR name : { L"SD", L"HD", L"UHD", L"SDR", L"HDR", L"24 fps", L"60 fps", L"Movies", L"TV series", L"Sports", L"Anime", L"Scope", L"Day", L"Night",
                              L"Best quality", L"Fast" }) {
            offer(TvText(name));
        }
        m_profileNameFrom = from;
        m_bProfileRename = row.data == ProfRename;
        ShowProfiles(ProfileView::Name, 0);
    };
    const auto listen = [&](LPCWSTR id) { // the next key pressed is taken (HandleMadVrKeyCapture)
        m_strListenId = id;
        m_nMadVrListen = 0;
        m_strKeyMessage.Empty();
        rebuild();
    };
    switch (row.data) {
        case ProfOpenGroup:
            if (row.data2 >= 0 && row.data2 < static_cast<int>(m_profileGroups.size())) {
                m_profileGroup = m_profileGroups[row.data2];
                const auto& all = m_profileGroup.profiles; // on the profile in use
                const auto it = std::find_if(all.begin(), all.end(), [](const auto& p) { return p.active; });
                ShowProfiles(ProfileView::Group, it == all.end() ? 0 : static_cast<int>(it - all.begin()));
            }
            break;
        case ProfNewGroup:
            m_profilePages.clear();
            m_nProfileSection = std::clamp(row.data2, 0, static_cast<int>(_countof(kProfileSections)) - 1);
            ShowProfiles(ProfileView::NewGroup, 0);
            break;
        case ProfPagePick: {
            const auto it = std::find(m_profilePages.begin(), m_profilePages.end(), row.data2);
            if (it != m_profilePages.end()) {
                m_profilePages.erase(it);
            } else {
                m_profilePages.push_back(row.data2);
            }
            rebuild();
            break;
        }
        case ProfPagesDone:
            askName({});
            break;
        case ProfOpenProfile:
            if (row.data2 >= 0 && row.data2 < static_cast<int>(m_profileGroup.profiles.size())) {
                m_strProfile = m_profileGroup.profiles[row.data2].name;
                ShowProfiles(ProfileView::Profile, 0);
            }
            break;
        case ProfNew:
            m_profilePages.clear();
            if (from == ProfileView::Group) { // from the group's page: a copy of the profile in use
                const auto use = m_profileGroup.Active();
                m_strProfile = use ? use->name : m_profileGroup.profiles.empty() ? CStringW() : m_profileGroup.profiles.front().name;
            }
            askName(m_profileGroup.profiles);
            break;
        case ProfName: {
            if (row.data2 < 0 || row.data2 >= static_cast<int>(m_profileNames.size())) {
                break;
            }
            const CStringW name = m_profileNames[row.data2];
            if (m_bProfileRename) {
                RenameProfile(name);
            } else {
                MakeProfile(name);
            }
            break;
        }
        case ProfTypeName:
            StartTyping(m_bProfileRename ? TypeFor::ProfileName : TypeFor::NewName, m_bProfileRename ? m_strProfile : CStringW());
            break;
        case ProfRename:
            m_profilePages.clear();
            askName(m_profileGroup.profiles);
            break;
        case ProfGroupName:
            StartTyping(TypeFor::GroupName, m_profileGroup.name);
            break;
        case ProfKey:
            listen(L"keyActivateProfile");
            break;
        case ProfGroupKey:
            listen(L"keyToggleProfiles");
            break;
        case ProfRunOn:
        case ProfRunOff:
            for (const auto& p : m_profileGroup.profiles) {
                if (p.name == m_strProfile) {
                    StartTyping(row.data == ProfRunOn ? TypeFor::RunOn : TypeFor::RunOff, CStringW(row.data == ProfRunOn ? p.onActivate : p.onDeactivate));
                    break;
                }
            }
            break;
        case ProfUse:
            if (!CTvMadVrProfiles::Use(m_pMadVr, m_profileGroup, m_strProfile)) {
                failed();
            }
            rebuild();
            break;
        case ProfAutomatic: {
            const auto use = m_profileGroup.Active();
            if (!(m_profileGroup.automatic ? use && CTvMadVrProfiles::Use(m_pMadVr, m_profileGroup, use->name) : CTvMadVrProfiles::Automatic(m_pMadVr, m_profileGroup))) {
                failed();
            }
            rebuild();
            break;
        }
        case ProfPage:
            m_strEditGroup = m_profileGroup.Path();
            m_strEditProfile = m_strProfile;
            m_nMadVrSub = row.data2;
            m_bForceTransition = true;
            ShowPage(Page::MadVR, 0);
            break;
        case ProfDelete:
            if (!asked) {
                m_bProfileDelete = true;
                rebuild();
                break;
            }
            if (!CTvMadVrProfiles::Delete(m_pMadVr, m_profileGroup, m_strProfile)) {
                failed();
                rebuild();
                break;
            }
            g_madVrFolders++;
            ShowProfiles(ProfileView::Group, 0);
            break;
        case ProfDeleteGroup: {
            if (!asked) {
                m_bProfileDelete = true;
                rebuild();
                break;
            }
            const auto use = m_profileGroup.Active();
            const CStringW keep = use ? use->name : m_profileGroup.profiles.empty() ? CStringW() : m_profileGroup.profiles.front().name;
            const bool ok = CTvMadVrProfiles::DeleteGroup(m_pMadVr, m_profileGroup, keep);
            g_madVrFolders++;
            if (!ok) {
                failed();
                rebuild();
                break;
            }
            ShowProfiles(ProfileView::Groups, 0);
            break;
        }
        default:
            break;
    }
}
void CTvMenu::OpenChoices(const Row& row)
{
    m_choices.clear();
    m_choiceValues.clear();
    m_choiceHelp.clear();
    m_choiceGroups.clear();
    int current = -1; // the value now
    auto add = [this](int value, const CStringW& text) {
        m_choiceValues.push_back(value);
        m_choices.push_back(text);
    };
    if (row.kind == RowKind::Option) {
        const TvOpt opt = static_cast<TvOpt>(row.data);
        current = CTvMode::Get(opt);
        for (const auto& c : CTvMode::Choices(opt)) {
            add(c.first, c.second);
        }
    } else if (row.kind == RowKind::LavSetting) {
        const LavDef& d = LavDefs()[row.data];
        CComPtr<IBaseFilter> pBF = LavFilter(d.page == 1);
        if (!pBF || !d.get(pBF, current)) {
            return;
        }
        const int active = wcscmp(d.label, L"Hardware decoder") == 0 ? LavActiveHw(pBF) : -1;
        for (int i = 0; i < static_cast<int>(d.names.size()); i++) {
            add(i, CStringW(TvText(d.names[i])) + (i == active ? TvText(L" (in use)") : L""));
        }
    } else if (row.kind == RowKind::VideoRenderer) {
        current = AfxGetAppSettings().iDSVideoRendererType;
        for (int id : kRenderers) {
            add(id, RendererName(id));
        }
    } else if (row.kind == RowKind::SubRenderer) {
        current = static_cast<int>(AfxGetAppSettings().GetSubtitleRenderer());
        for (int id : SubRenderers()) {
            add(id, SubRendererName(id));
        }
    } else if (row.kind == RowKind::MadVrDevice) {
        const auto list = MadVrDeviceList();
        for (int i = 0; i < static_cast<int>(list.size()); i++) {
            if (list[i].first == m_strMadVrDevice) {
                current = i;
            }
            add(i, list[i].second + (list[i].first == m_strMadVrDeviceActive ? TvText(L" (in use)") : L""));
        }
    } else if (row.kind == RowKind::MadVrSetting) {
        // a madVR list: its names (List: the stored values; Choice: by place in the list)
        const int index = row.data2 >= 0 ? row.data2 : row.data;
        const MadVrSettingDef& d = MadVrDefs()[std::clamp(index, 0, MadVrSettingCount() - 1)];
        CStringW raw;
        if (!MadVrGet(index, raw)) {
            return;
        }
        m_nChoiceMadVr = index;
        if (d.kind == MvKind::List) {
            current = _wtoi(raw);
            for (size_t i = 0; i < d.listValues.size() && i < d.listNames.size(); i++) {
                add(d.listValues[i], d.listNames[i]);
            }
        } else if (d.kind == MvKind::Choice) {
            for (int i = 0; i < static_cast<int>(d.values.size()); i++) {
                if (MvIsValue(raw, d.values[i].value)) {
                    current = i;
                }
                add(i, d.values[i].name);
                m_choiceHelp.push_back(d.values[i].help ? d.values[i].help : L"");
                m_choiceGroups.push_back(d.values[i].group ? d.values[i].group : L"");
            }
            if (std::none_of(m_choiceHelp.begin(), m_choiceHelp.end(), [](const CStringW& t) { return !t.IsEmpty(); })) {
                m_choiceHelp.clear();
            }
        }
    }
    if (m_choices.empty()) {
        return;
    }
    const auto it = std::find(m_choiceValues.begin(), m_choiceValues.end(), current);
    m_nChoiceCurrent = it == m_choiceValues.end() ? -1 : static_cast<int>(it - m_choiceValues.begin());
    m_choiceRow = row;
    m_choicePage = m_page;
    m_nChoiceFocus = m_nFocus;
    ShowPage(Page::Choices, -1); // opens on the current value
}

void CTvMenu::PickChoice(int index)
{
    if (index >= 0 && index < static_cast<int>(m_choiceValues.size()) && index != m_nChoiceCurrent) {
        const int value = m_choiceValues[index];
        if (m_choiceRow.kind == RowKind::Option) {
            const TvOpt opt = static_cast<TvOpt>(m_choiceRow.data);
            CTvMode::Set(opt, value);
            if (opt == TvOpt::OverlayMode) {
                SwitchOverlay(); // takes effect right away
            }
        } else if (m_choiceRow.kind == RowKind::LavSetting) {
            LavSet(m_choiceRow.data, value);
        } else if (m_choiceRow.kind == RowKind::VideoRenderer) {
            auto& s = AfxGetAppSettings();
            s.iDSVideoRendererType = value;
            s.SaveSettings();
        } else if (m_choiceRow.kind == RowKind::SubRenderer) {
            SetSubRenderer(value);
        } else if (m_choiceRow.kind == RowKind::MadVrDevice) {
            const auto list = MadVrDeviceList();
            if (value < static_cast<int>(list.size())) {
                m_strMadVrDeviceOverride = (list[value].first == m_strMadVrDeviceActive) ? CStringW() : list[value].first;
            }
        } else if (m_choiceRow.kind == RowKind::MadVrSetting && m_nChoiceMadVr >= 0) {
            // applied right away, as Left / Right do
            const MadVrSettingDef& d = MadVrDefs()[std::clamp(m_nChoiceMadVr, 0, MadVrSettingCount() - 1)];
            CComQIPtr<IMadVRSettings> s(m_pMadVr);
            const CStringW path = MadVrPath(m_nChoiceMadVr);
            if (s && d.kind == MvKind::Choice && value >= 0 && value < static_cast<int>(d.values.size())) {
                CStringW cur;
                MadVrGet(m_nChoiceMadVr, cur);
                s->SettingsSetString(path, MvWriteValue(cur, d.values[value].value));
            } else if (s && d.kind == MvKind::List) {
                if (d.boolList) {
                    s->SettingsSetBoolean(path, value != 0);
                } else {
                    s->SettingsSetInteger(path, value);
                }
            }
        }
    }
    Back();
}

void CTvMenu::Activate()
{
    if (m_rows.empty()) {
        return;
    }
    const Row row = m_rows[m_nFocus]; // copy: the handlers below rebuild m_rows
    if (row.faded && IsSettingRow(row.kind)) {
        return; // faded: only applies while another setting is on, so it can't be changed
    }
    if (IsCardPlaceRow(row)) {
        OpenCardPlace(CTvMode::CardOf(static_cast<TvOpt>(row.data)));
        return;
    }
    if (IsChoiceRow(row)) {
        // OK or a click on the row never changes the value by itself: it opens the list of values
        if (HasChoiceList(row)) {
            OpenChoices(row);
        } else {
            Render();
        }
        return;
    }
    if (row.toggle >= 0) {
        m_nToggleAnimKey = ToggleKey(row); // the switch slides to its new side
        m_nToggleAnimStart = GetTickCount64();
    }
    switch (row.kind) {
        case RowKind::OpenAudio:
            ApplyPending(); // the full list then shows the track picked with Left/Right as current
            OpenChild(Page::Audio, -1);
            break;
        case RowKind::OpenSubtitles:
            ApplyPending();
            OpenChild(Page::Subtitles, -1);
            break;
        case RowKind::SubtitleDelay:
        case RowKind::AudioDelay: {
            // Left/Right change it; OK puts it back to 0
            const bool audio = (row.kind == RowKind::AudioDelay);
            int ms = 0;
            if ((audio ? CTvTracks::GetAudioDelay(m_pMainFrame, ms) : CTvTracks::GetSubtitleDelay(m_pMainFrame, ms)) && ms != 0) {
                audio ? CTvTracks::ChangeAudioDelay(m_pMainFrame, -ms) : CTvTracks::ChangeSubtitleDelay(m_pMainFrame, -ms);
                m_rows[m_nFocus].value = DelayText(m_pMainFrame, audio);
                Render();
            }
            break;
        }
        case RowKind::OpenOptions:
            OpenChild(Page::Options, 0);
            break;
        case RowKind::OpenLav:
            m_nLavPage = row.data;
            OpenChild(Page::Lav, 1); // row 0 is a heading
            break;
        case RowKind::OpenMadVr:
            m_nMadVrSub = MvRoot;
            OpenChild(Page::MadVR, 1); // row 0 = which display
            break;
        case RowKind::VideoRenderer:
        case RowKind::SubRenderer:
        case RowKind::MadVrDevice:
        case RowKind::ArrowRow:
            break; // handled above (IsChoiceRow)
        case RowKind::ChoiceItem:
            PickChoice(row.data);
            break;
        case RowKind::ShadersRow:
            AdjustRow(+1); // on / off
            break;
        case RowKind::LavSetting:
            LavStep(row.data, +1); // OK flips an on / off
            break;
        case RowKind::LavAction:
            LavWindow(row.data == 1);
            break;
        case RowKind::MadVrSetting:
            if (row.toggle >= 0) {
                StepMadVrSetting(row.data, +1); // a plain on / off: OK flips it (the switch slides)
                RebuildKeepingMadVrFocus(row.data);
            } else if (row.data2 >= 0 && row.prefix != L"On") {
                ToggleMadVrOnOff(); // an on / off + value that's off: OK turns it on ...
                StartMadVrEdit();   // ... and the row is active, on the switch (Left picks the value)
            } else {
                StartMadVrEdit(); // OK makes the row active: Left / Right pick a part, OK on it changes / flips it
            }
            break;
        case RowKind::MadVrReset:
            MadVrResetPage();
            break;
        case RowKind::MadVrText:
            if (MadVrDefs()[std::clamp(row.data, 0, MadVrSettingCount() - 1)].kind == MvKind::Key) {
                m_nMadVrListen = row.data; // the next key pressed is taken (HandleMadVrKeyCapture)
                m_strKeyMessage.Empty();
            } else {
                PickMadVrFolder(row.data, row.data2 == 1);
            }
            BuildRows();
            m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            m_rowFade.valid = false;
            Render();
            break;
        case RowKind::MadVrStats:
            ToggleMadVrStats(); // the menu stays open
            break;
        case RowKind::MadVrOpenSub:
            m_nMadVrSubFocus = m_nFocus;
            m_nMadVrSub = row.data;
            m_bForceTransition = true; // same page type, new content: transition anyway
            ShowPage(Page::MadVR, 0);
            break;
        case RowKind::OpenProfiles:
            m_nProfilesFocus = m_nFocus;
            ShowProfiles(ProfileView::Groups, 0);
            break;
        case RowKind::ProfileRow:
            ActivateProfileRow(row);
            break;
        case RowKind::MadVrAction:
            MadVrAction(row.data);
            break;
        case RowKind::KeyRow:
            // OK shows the row's choices: Set / Set hold / Edit / Clear (Left / Right pick, OK does it;
            // see HandleKeyEditKey). No Delete key needed on a remote.
            if (row.data != m_nKeyNew) {
                DropNewKeyRow(); // (another row by mouse, with one just being added)
            }
            m_strKeyMessage.Empty();
            m_rowFade.valid = false;
            BuildRows();
            OpenKeyChoices(row.data);
            Render();
            break;
        case RowKind::BarItemRow:
            // OK picks the button up (then Up / Down move it), OK again puts it down
            m_nMovingItem = (m_nMovingItem >= 0) ? -1 : row.data;
            BuildRows();
            Render();
            break;
        case RowKind::OpenSection:
            if (row.data == static_cast<int>(kThumbSection)) {
                m_nThumbRow = m_nFocus;
                m_nThumbFrom = m_nSection;
                m_bForceTransition = true; // same page type, new content
            } else {
                m_nSectionFocus = m_nFocus;
            }
            m_bKeysFromShape = false;
            m_nSection = row.data;
            ShowPage(Page::OptionsSection, 0);
            break;
        case RowKind::OpenSubStyle:
            m_subStyleReturn = m_page;
            m_nSubStyleReturnFocus = m_nFocus;
            ShowPage(Page::SubStyle, 0);
            break;
        case RowKind::OpenPicker:
            m_nOptionsFocus = m_nFocus;
            // Opening the picker makes the custom colour the accent / background (from the current values)
            // (shown at once; Back without changing anything puts the colour from before back, see PickerLeave)
            m_nPickerTarget = std::clamp(row.data, 0, 2);
            m_nPickerOld = m_nPickerTarget == 0 ? CTvMode::Get(TvOpt::AccentColour) : m_nPickerTarget == 1 ? CTvMode::Get(TvOpt::BackgroundColour) : -1;
            if (m_nPickerTarget == 2) {
                CTvMode::SubColourFromStyle(); // starts at the subtitles' current colour; changes it only when adjusted
            } else if (m_nPickerTarget == 1) {
                CTvMode::SetCustomBackground(CTvMode::BgHue(), CTvMode::BgSat(), CTvMode::BgLight());
            } else {
                CTvMode::SetCustom(CTvMode::CustomHue(), CTvMode::CustomSat(), CTvMode::CustomLight());
            }
            ShowPage(Page::ColourPicker, 0);
            break;
        case RowKind::Option:
            CTvMode::Step(static_cast<TvOpt>(row.data), +1); // OK flips an on / off
            if (row.data == static_cast<int>(TvOpt::OverlayMode)) {
                SwitchOverlay();
            }
            BuildRows();
            Render();
            break;
        case RowKind::OpenShape:
            OpenChild(Page::MenuShape, 0);
            break;
        case RowKind::OpenShapeKeys: {
            m_nShapeFocus = m_nFocus;
            m_bKeysFromShape = true;
            m_nSection = static_cast<int>(kKeysSection);
            ShowPage(Page::OptionsSection, 0);
            for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
                if (m_rows[i].kind == RowKind::KeyRow && kKeyActions[m_rows[i].data].id == ID_TV_SHAPE_NEXT) {
                    m_nFocus = i;
                }
            }
            ScrollFocusIntoView();
            m_rowFade.valid = false;
            Render();
            break;
        }
        case RowKind::OpenCurve:
            if (!row.faded) {
                OpenCurve(static_cast<TvCurve>(row.data));
            }
            break;
        case RowKind::OpenSubTexture:
            m_nSubTextureReturnFocus = m_nFocus;
            ShowPage(Page::SubTexture, -1);
            break;
        case RowKind::SubTextureSize: { // used right away; the page stays open, with the sample subtitle
            CTvMode::Set(TvOpt::SubTextureRes, row.data);
            const int keep = m_nFocus;
            BuildRows();
            m_nFocus = std::clamp(keep, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            Render();
            break;
        }
        case RowKind::ResetShape:
        case RowKind::ResetSubStyle:
        case RowKind::ResetOptions:
            // Two presses: the first asks (the row says so), the second resets; moving away cancels
            if (!m_bResetArmed) {
                m_bResetArmed = true;
            } else {
                m_bResetArmed = false;
                if (row.kind == RowKind::ResetOptions) {
                    CTvMode::ResetOptions();
                } else if (row.kind == RowKind::ResetShape) {
                    for (TvOpt opt : { TvOpt::ShapeCustom1, TvOpt::ShapeCustom2, TvOpt::ShapeCustom3, TvOpt::ShapeCustom4 }) {
                        CTvMode::Set(opt, 100);
                    }
                    CTvMode::Set(TvOpt::ShapeSubtitles, 1);
                    CTvMode::Set(TvOpt::ShapeSubtitleSize, 0);
                    CTvMode::Set(TvOpt::ShapeMenuSize, 0);
                    CTvMode::Set(TvOpt::MenuShape, CTvShape::Auto);
                } else {
                    CTvMode::ResetSubtitleStyle();
                }
            }
            BuildRows();
            Render();
            break;
        case RowKind::OpenVideo:
            OpenChild(Page::Video, 0);
            break;
        case RowKind::AddSeparator: {
            // A new separator at the end of the bar's right side, picked up right away so Up / Down
            // place it and OK drops it
            auto layout = BarLayout();
            layout.push_back({ BarButton::Separator, true });
            SaveBarLayout(layout);
            const int added = static_cast<int>(layout.size()) - 1;
            m_nMovingItem = added;
            BuildRows();
            for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
                if (m_rows[i].kind == RowKind::BarItemRow && m_rows[i].data == added) {
                    m_nFocus = i;
                }
            }
            ScrollFocusIntoView();
            m_rowFade.valid = false;
            Render();
            break;
        }
        case RowKind::BarEditStart:
            StartBarEdit();
            break;
        case RowKind::KeyAdd:
            DropNewKeyRow(); // (by mouse, with another one just being added)
            m_nKeyAddRow = m_nFocus;
            ShowPage(Page::KeyAdd, 0);
            break;
        case RowKind::KeyAddItem: {
            // back to the list of keys, on this button's new row with its choices open (without a key in the end it goes again)
            const int command = BarButtonCommand(static_cast<BarButton>(row.data));
            ShowPage(Page::OptionsSection, m_nKeyAddRow);
            for (int ki = 0; ki < static_cast<int>(_countof(kKeyActions)); ki++) {
                if (kKeyActions[ki].id == command) {
                    m_nKeyNew = ki;
                }
            }
            m_strKeyMessage.Empty();
            BuildRows();
            OpenKeyChoices(m_nKeyNew);
            ScrollFocusIntoView();
            m_rowFade.valid = false;
            Render();
            break;
        }
        case RowKind::BarAddItem: {
            // From the bar's "+": show the button (or add a separator) at the end of its side, then
            // back to editing the bar with it selected
            auto layout = BarLayout();
            const BarButton id = static_cast<BarButton>(row.data);
            BarItem item = { id, true };
            if (id != BarButton::Separator) {
                layout.erase(std::remove_if(layout.begin(), layout.end(), [id](const BarItem& it) { return it.id == id; }), layout.end());
            }
            auto pos = layout.end();
            if (IsLeftButton(id)) {
                pos = std::find_if(layout.begin(), layout.end(), [](const BarItem& it) { return !IsLeftButton(it.id); });
            }
            const int at = static_cast<int>(pos - layout.begin());
            layout.insert(pos, item);
            SaveBarLayout(layout);
            const auto items = BarEditItems();
            m_nBarEditSel = static_cast<int>(std::find(items.begin(), items.end(), at) - items.begin());
            m_bBarEditCarry = false;
            ShowPage(Page::Bar, 0);
            break;
        }
        case RowKind::OpenAdvanced:
            OpenChild(Page::Advanced, 0);
            break;
        case RowKind::OpenBackup:
            OpenBackupPage();
            break;
        case RowKind::OpenAbout:
            OpenChild(Page::About, 0);
            break;
        case RowKind::OpenUpdates:
            OpenChild(Page::Updates, 0);
            if (CTvUpdate::Instance().Waiting() && !CTvUpdate::Instance().HasDetails()) {
                CTvUpdate::Instance().Check(); // found in an earlier run: its size and text again
            }
            break;
        case RowKind::UpdateRow:
            if (row.toggle >= 0) {
                m_nToggleAnimKey = ToggleKey(row); // the switch slides to its new side
                m_nToggleAnimStart = GetTickCount64();
            }
            DoUpdateAction(row.data);
            break;
        case RowKind::BackupPart:
        case RowKind::BackupKeepDevices:
            AdjustRow(+1); // OK switches it like Left / Right
            break;
        case RowKind::BackupNow:
            BackupExport();
            break;
        case RowKind::BackupOpenList:
            BackupOpenRestoreList();
            break;
        case RowKind::BackupFile:
            if (row.data >= 0 && row.data < static_cast<int>(m_backupList.size())) {
                BackupOpenFile(m_backupList[row.data].path);
            }
            break;
        case RowKind::BackupRestoreNow:
            BackupRestore();
            break;
        case RowKind::MpcOptions:
            // The overlay steps aside; MPC-HC's own dialog is used with the mouse.
            ForceClose();
            m_pMainFrame->PostMessage(WM_COMMAND, ID_VIEW_OPTIONS);
            break;
        case RowKind::DesktopMode:
            CTvMode::Leave(m_pMainFrame); // closes the overlay and restores the desktop layout
            break;
        case RowKind::ExitPlayer: {
            CMainFrame* pMF = m_pMainFrame;
            ForceClose();
            if (pMF) {
                pMF->PostMessage(WM_COMMAND, ID_FILE_EXIT); // as File > Exit
            }
            break;
        }
        case RowKind::ToggleFullscreen: {
            // The menu stays open: switch now (as View > Full Screen), then the row says the new state
            if (m_pMainFrame) {
                m_pMainFrame->SendMessage(WM_COMMAND, ID_VIEW_FULLSCREEN);
            }
            const int keep = m_nFocus;
            BuildRows();
            m_nFocus = std::clamp(keep, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            m_rowFade.valid = false; // same row, no crossfade
            m_lastOutput = {};       // the picture changed size: lay the panel out again
            Render();
            break;
        }
        case RowKind::RestartPlayer:
            RestartPlayer();
            break;
        case RowKind::ReopenToApply:
            ReopenAtSamePlace();
            break;
        case RowKind::OwnSubRenderer:
            SetSubRenderer(static_cast<int>(CAppSettings::SubtitleRenderer::INTERNAL));
            if (m_pMainFrame && m_pMainFrame->GetLoadState() == MLS::LOADED) {
                ReopenAtSamePlace();
            } else {
                Close(); // no file: the next one uses it
            }
            break;
        case RowKind::Close:
            Close();
            break;
        case RowKind::AudioTrack:
            Close();
            CTvTracks::SelectAudio(m_pMainFrame, row.data);
            break;
        case RowKind::SubtitleOff:
            Close();
            CTvTracks::SelectSubtitle(m_pMainFrame, -1);
            break;
        case RowKind::SubtitleTrack:
            Close();
            CTvTracks::SelectSubtitle(m_pMainFrame, row.data);
            break;
        case RowKind::ChapterRow: {
            const auto chapters = GetChapters();
            if (row.data >= 0 && row.data < static_cast<int>(chapters.size())) {
                Close();
                RememberJump(chapters[row.data].rt);
                TvSeek(m_pMainFrame, chapters[row.data].rt);
            }
            break;
        }
        case RowKind::PlaylistRow: {
            const int playlist = row.data;
            const bool playing = row.checked;
            Close();
            if (!playing && playlist < static_cast<int>(m_pMainFrame->m_disc.m_MPLSPlaylist.size())) {
                m_pMainFrame->OnNavigateJumpTo(ID_NAVIGATE_JUMPTO_SUBITEM_START + playlist); // as from Navigate > Blu-ray playlists
            }
            break;
        }
        case RowKind::Info:
            Back();
            break;
    }
}

// ---------------------------------------------------------------------------
// Control bar actions

// Would the bar look different now: the playhead half a pixel on, or playing / paused changed since it was drawn?
bool CTvMenu::BarMoved()
{
    const REFERENCE_TIME dur = m_pMainFrame->GetDur();
    return IsPlaying() != m_bBarDrawnPlaying ||
           std::abs(static_cast<double>(m_pMainFrame->GetPos() - m_rtBarDrawn)) * (m_outRect.right - m_outRect.left) >= dur * 0.5;
}

bool CTvMenu::IsPlaying()
{
    return m_pMainFrame && m_pMainFrame->GetMediaState() == State_Running;
}

void CTvMenu::PressBarButton(BarButton button)
{
    if (m_bBarEdit) {
        return; // editing the bar in place: the buttons don't act (a click shouldn't play / pause)
    }
    FinishSeek();
    CMainFrame* pMF = m_pMainFrame;
    switch (button) {
        case BarButton::Prev:
            m_rtInstantTarget = -1;
            pMF->PostMessage(WM_COMMAND, ID_NAVIGATE_SKIPBACK);  // previous chapter / file
            break;
        case BarButton::Next:
            m_rtInstantTarget = -1;
            pMF->PostMessage(WM_COMMAND, ID_NAVIGATE_SKIPFORWARD); // next chapter / file
            break;
        case BarButton::Back10: {
            const REFERENCE_TIME pos = JumpBase();
            const REFERENCE_TIME target = std::max<REFERENCE_TIME>(0, pos - CTvMode::Get(TvOpt::SkipBackSec) * kSecond);
            RememberJump(target);
            TvSeek(pMF, FastSeekTarget(pMF, target, target - pos));
            break;
        }
        case BarButton::Fwd30: {
            const REFERENCE_TIME dur = pMF->GetDur();
            const REFERENCE_TIME pos = JumpBase();
            REFERENCE_TIME target = pos + CTvMode::Get(TvOpt::SkipFwdSec) * kSecond;
            if (dur > 0) {
                target = std::min(target, dur);
            }
            RememberJump(target);
            TvSeek(pMF, FastSeekTarget(pMF, target, target - pos));
            break;
        }
        case BarButton::PlayPause:
            pMF->PostMessage(WM_COMMAND, ID_PLAY_PLAYPAUSE);
            break;
        case BarButton::Volume:
            pMF->SendMessage(WM_COMMAND, ID_VOLUME_MUTE); // OK on the volume control: mute / unmute
            break;
        case BarButton::Shaders:
            ToggleShaders(pMF);
            break;
        case BarButton::Video:
            OpenChild(Page::Video, 0);
            return;
        case BarButton::Stats:
            m_nMadVrSub = MvRoot;
            OpenChild(Page::MadVR, 1); // madVR panel (row 0 = which display)
            return;
        case BarButton::VideoInfo:
            OpenChild(Page::VideoInfo, 0);
            return;
        case BarButton::AudioInfo:
            OpenChild(Page::AudioInfo, 0);
            return;
        case BarButton::Subtitles:
            OpenChild(Page::Subtitles, -1);
            return;
        case BarButton::Audio:
            OpenChild(Page::Audio, -1);
            return;
        case BarButton::Chapters:
            OpenChild(Page::Chapters, -1); // opens on the current chapter
            return;
        case BarButton::Playlists:
            OpenChild(Page::Playlists, -1);
            return;
        case BarButton::Settings:
            OpenChild(Page::Main, 0);
            return;
        case BarButton::Fullscreen:
            pMF->PostMessage(WM_COMMAND, ID_VIEW_FULLSCREEN); // the bar stays; its icon follows the state
            break;
        case BarButton::Power:
            OpenChild(Page::Quit, 0); // the power menu (exit, fullscreen, restart); Back returns to the bar
            return;
        default:
            return;
    }
    m_nLastBarRender = 0; // redraw on the next tick (play state, position)
    if (m_bOpen) { // (a key can do it with nothing shown)
        Render();
    }
}

// A new renderer takes effect when the file is opened again: reopen it at the same place, with the same
// audio / subtitle tracks and A-B repeat (as MPC-HC's own reload after a long pause)
void CTvMenu::ReopenAtSamePlace()
{
    CMainFrame* pMF = m_pMainFrame;
    if (!pMF || pMF->GetLoadState() != MLS::LOADED) {
        return;
    }
    pMF->m_reloadFilename = pMF->lastOpenFile;
    pMF->m_rtReloadPos = pMF->m_wndSeekBar.HasDuration() ? pMF->m_wndSeekBar.GetPos() : 0;
    pMF->reloadABRepeat = pMF->abRepeat;
    pMF->m_iReloadAudioIdx = pMF->GetCurrentAudioTrackIdx();
    pMF->m_iReloadSubIdx = pMF->m_subs.GetCurrentSubtitleTrackIdx();
    ForceClose();
    pMF->OnFileReopen();
}

bool CTvMenu::IsMadVrRenderer()
{
    return AfxGetAppSettings().iDSVideoRendererType == VIDRNDT_DS_MADVR;
}

// MPC-HC's own two shader switches (Play > Shaders): any on -> both off; all off -> on for the
// kinds the current shader preset has. MPC-HC shows its usual message for each.
void CTvMenu::ToggleShaders(CMainFrame* pMF)
{
    const auto& preset = AfxGetAppSettings().m_Shaders.GetCurrentPreset();
    const bool hasPre = !preset.GetPreResize().empty();
    const bool hasPost = !preset.GetPostResize().empty();
    if (ShadersOn(pMF)) {
        if (pMF->m_shaders.m_bToggleShader) {
            pMF->SendMessage(WM_COMMAND, ID_PRESIZE_SHADERS_TOGGLE);
        }
        if (pMF->m_shaders.m_bToggleShaderScreenSpace) {
            pMF->SendMessage(WM_COMMAND, ID_POSTSIZE_SHADERS_TOGGLE);
        }
    } else if (!hasPre && !hasPost) {
        pMF->m_OSD.DisplayMessage(OSD_TOPLEFT, TvText(L"No shaders in the current shader preset (Play > Shaders)"), 3000);
    } else {
        if (hasPre && !pMF->m_shaders.m_bToggleShader) {
            pMF->SendMessage(WM_COMMAND, ID_PRESIZE_SHADERS_TOGGLE);
        }
        if (hasPost && !pMF->m_shaders.m_bToggleShaderScreenSpace) {
            pMF->SendMessage(WM_COMMAND, ID_POSTSIZE_SHADERS_TOGGLE);
        }
    }
}

void CTvMenu::Scrub(int dir, bool isRepeat)
{
    CMainFrame* pMF = m_pMainFrame;
    const REFERENCE_TIME dur = pMF->GetDur();
    if (dur <= 0) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    // A new press, or a held key we haven't seen start (e.g. it opened the bar), starts the hold clock.
    const bool newHold = !isRepeat || now - m_nLastScrub > 1000;
    if (newHold) {
        m_nScrubHoldStart = now;
    }
    if (isRepeat && !InstantSeek() && CTvMode::IsOn(TvOpt::SmoothScrub)) {
        // Held key with the preview: it glides (StepGlide moves it a little every frame, speeding
        // up smoothly) instead of jumping a few times a second. The repeats only keep it going.
        if (m_rtPreview < 0) {
            m_rtPreview = JumpBase();
        }
        if (m_nGlideDir != dir) {
            m_nGlideDir = dir;
            m_nGlideTick = now;
        }
        m_nGlideKey = now;
        m_nLastScrub = now;
        return;
    }
    m_nGlideDir = 0;
    if (!newHold && now - m_nLastScrub < kScrubThrottleMs) {
        return; // the remote's key repeat is much faster than we want to step
    }
    m_nLastScrub = now;

    // Tap = the seek step (default 10 s). Holding speeds up, if enabled: x3 after 0.5 s,
    // x6 after 2 s, x18 after 4 s (10 s -> 30 s -> 1 min -> 3 min).
    const int tapSec = CTvMode::Get(TvOpt::SeekStepSec);
    const ULONGLONG held = isRepeat ? now - m_nScrubHoldStart : 0;
    // "Seeking speed-up when holding": Normal = the original curve; faster levels reach the
    // big steps sooner (times divided), slower levels later. Off = always the tap step.
    const float speed = CTvMode::HoldSpeed();
    const float t = static_cast<float>(held) * speed;
    const int factor = speed <= 0.0f ? 1 : t < 500 ? 1 : t < 2000 ? 3 : t < 4000 ? 6 : 18;
    const int stepSec = tapSec * factor;

    if (InstantSeek()) {
        // "Jump when seeking: Right away": every step seeks at once. Quick presses build on the
        // last target, since the reported position can lag just after a jump.
        const REFERENCE_TIME base = JumpBase();
        const REFERENCE_TIME raw = std::clamp<REFERENCE_TIME>(base + dir * stepSec * kSecond, 0, dur);
        RememberJump(SnapToChapter(base, raw, dir));
        m_rtPreview = -1;
        // the next quick press builds on the step's own target; the seek itself may land on a nearby
        // keyframe (fast seek), a chapter start stays exact
        TvSeek(pMF, m_rtInstantTarget == raw ? FastSeekTarget(pMF, raw, raw - base) : m_rtInstantTarget);
        m_nDotWatchUntil = now + 1500;
        m_nLastBarRender = 0;
        if (m_bOpen) {
            Render();
        }
        return;
    }
    const REFERENCE_TIME base = (m_rtPreview >= 0) ? m_rtPreview : JumpBase();
    m_rtPreview = SnapToChapter(base, std::clamp<REFERENCE_TIME>(base + dir * stepSec * kSecond, 0, dur), dir);
    Render();
}

// "Seeking stops at chapters": a step that lands within a few seconds of a chapter start (one
// ahead of where it started, in its direction) lands on it instead. Not for held-key glides.
REFERENCE_TIME CTvMenu::SnapToChapter(REFERENCE_TIME from, REFERENCE_TIME target, int dir) const
{
    if (!CTvMode::IsOn(TvOpt::ChapterSnap)) {
        return target;
    }
    constexpr REFERENCE_TIME kWindow = 5 * kSecond;
    REFERENCE_TIME best = target, bestDist = kWindow + 1;
    for (const Chapter& c : GetChapters()) {
        const REFERENCE_TIME d = c.rt > target ? c.rt - target : target - c.rt;
        if (c.rt > 0 && dir * (c.rt - from) > 0 && d <= kWindow && d < bestDist) {
            best = c.rt;
            bestDist = d;
        }
    }
    return best;
}

// Held Left / Right with the preview: moves it by the time since the last frame. The speed is the
// old stepping's average (one seek step per kScrubThrottleMs), and the hold speed-up (x3, x6, x18)
// ramps up around the old switch points instead of jumping (times scaled by the speed-up option). Stops when the key is let go (WM_KEYUP), or if its repeats stop.
bool CTvMenu::StepGlide()
{
    if (m_nGlideDir == 0) {
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    const REFERENCE_TIME dur = m_pMainFrame->GetDur();
    if (m_rtPreview < 0 || dur <= 0 || now - m_nGlideKey > 600) {
        m_nGlideDir = 0;
        return false;
    }
    const ULONGLONG ms = std::min<ULONGLONG>(now - m_nGlideTick, 100);
    m_nGlideTick = now;
    const float speed = CTvMode::HoldSpeed();
    float factor = 1.0f;
    if (speed > 0.0f) {
        const float t = static_cast<float>(now - m_nScrubHoldStart) * speed;
        // (time held in ms, speed): short ramps around where the old steps switched (0.5, 2, 4 s)
        static const float kCurve[][2] = { { 300, 1 }, { 700, 3 }, { 1800, 3 }, { 2400, 6 }, { 3600, 6 }, { 4800, 18 } };
        factor = kCurve[_countof(kCurve) - 1][1];
        for (size_t k = 0; k < _countof(kCurve); k++) {
            if (t < kCurve[k][0]) {
                factor = k == 0 ? kCurve[0][1]
                                : kCurve[k - 1][1] + (kCurve[k][1] - kCurve[k - 1][1]) * (t - kCurve[k - 1][0]) / (kCurve[k][0] - kCurve[k - 1][0]);
                break;
            }
        }
    }
    const double perMs = CTvMode::Get(TvOpt::SeekStepSec) * static_cast<double>(kSecond) * factor / kScrubThrottleMs;
    m_rtPreview = std::clamp<REFERENCE_TIME>(m_rtPreview + static_cast<REFERENCE_TIME>(m_nGlideDir * perMs * ms), 0, dur);
    m_nLastInput = now; // not idle while gliding: the jump waits until it stops
    Render();
    return true;
}

// OK on the bar: apply a seek preview, play / pause on the seek row, or press the focused button
void CTvMenu::BarOk()
{
    if (m_nBarRow == 0) {
        if (m_rtPreview >= 0) {
            ApplySeek(); // jump now instead of waiting
        } else {
            PressBarButton(BarButton::PlayPause);
        }
    } else {
        PressBarButton(m_barButton);
    }
}

// OK let go before it counted as held: the normal OK (if the bar is still what it was pressed on)
void CTvMenu::ReleaseOk()
{
    if (!m_bOkPending) {
        return;
    }
    m_bOkPending = false;
    if (m_bOpen && m_page == Page::Bar) {
        m_nLastInput = GetTickCount64();
        BarOk();
    }
}

bool CTvMenu::InstantSeek() const
{
    // With nothing shown while seeking there's no preview to look at, so it always jumps at once.
    return CTvMode::Get(TvOpt::SeekMode) == 1 || CTvMode::Get(TvOpt::ShowOnSeek) == 2;
}

// "Jump when seeking: After OK": the preview stays until OK (Back cancels). Not with nothing shown
// while seeking (there is no preview then).
bool CTvMenu::SeekWaitsForOk() const
{
    return CTvMode::Get(TvOpt::SeekMode) == 2 && CTvMode::Get(TvOpt::ShowOnSeek) != 2;
}

// Where the next jump starts from. Just after a jump the reported position can still be the old one
// (a slow seek, or one MPC-HC has queued), so quick presses build on the last target instead.
REFERENCE_TIME CTvMenu::JumpBase() const
{
    if (m_rtInstantTarget >= 0 && GetTickCount64() - m_nInstantAt < 1500) {
        return m_rtInstantTarget;
    }
    return m_pMainFrame->GetPos();
}

void CTvMenu::RememberJump(REFERENCE_TIME target)
{
    m_rtInstantTarget = target;
    m_nInstantAt = GetTickCount64();
}

// Leaving the seek row for something else with a preview still waiting: jump now, so it can't happen
// later on another page or after coming back. "After OK" without OK: no jump.
void CTvMenu::FinishSeek()
{
    if (m_rtPreview < 0 || m_bDragSeek) {
        return;
    }
    if (SeekWaitsForOk()) {
        m_rtPreview = -1;
    } else {
        ApplySeek();
    }
}

void CTvMenu::ApplySeek()
{
    if (m_rtPreview < 0) {
        return;
    }
    const REFERENCE_TIME target = m_rtPreview;
    m_rtPreview = -1;
    RememberJump(target);
    TvSeek(m_pMainFrame, target);
    m_nDotWatchUntil = GetTickCount64() + 1500; // the playhead glides there once it's reported
    m_nLastBarRender = 0;
    Render();
}

// Mouse drag on the seek row: seek to the dragged position now, at most every kDragSeekMs
// (each seek makes the decoder start again, so faster would only make it stutter).
void CTvMenu::DragSeekNow(bool force)
{
    // Like MPC-HC's own seek bar (CPlayerSeekBar): with its "fast seek" option, files of a minute
    // or more seek to the nearest key frame while dragging (Shift = exact), which shows a picture
    // almost at once; with "pause while dragging the seek bar", playback pauses during the drag.
    // The exact position follows on release (EndDragSeek).
    constexpr ULONGLONG kDragSeekMs = 100;
    const ULONGLONG now = GetTickCount64();
    if (m_rtPreview < 0 || (!force && now - m_nLastDragSeek < kDragSeekMs)) {
        return;
    }
    const CAppSettings& s = AfxGetAppSettings();
    REFERENCE_TIME target = m_rtPreview;
    const REFERENCE_TIME dur = m_pMainFrame->GetDur();
    if (dur >= 600000000LL && s.bFastSeek && GetKeyState(VK_SHIFT) >= 0) {
        const REFERENCE_TIME maxDiff = s.bAllowInaccurateFastseek ? 200000000LL : std::min<REFERENCE_TIME>(100000000LL, dur / 30);
        target = m_pMainFrame->GetClosestKeyFrame(target, maxDiff, maxDiff);
    }
    if (target == m_rtDragSought) {
        return; // same key frame as last time
    }
    if (m_rtDragSought < 0 && s.bPauseWhileDraggingSeekbar && m_pMainFrame->GetMediaState() == State_Running) {
        m_pMainFrame->MediaControlPause();
        m_bPausedForDrag = true;
    }
    m_nLastDragSeek = now;
    m_rtDragSought = target;
    TvSeek(m_pMainFrame, target, false); // no MPC-HC OSD message for every step
    m_nDotWatchUntil = now + 1500;        // the playhead glides after each live seek
}

// End of a mouse drag on the seek row: exact position, then playing again if the drag paused it
void CTvMenu::EndDragSeek()
{
    m_bDragSeek = false;
    ApplySeek();
    if (m_bPausedForDrag) {
        m_bPausedForDrag = false;
        m_pMainFrame->MediaControlRun();
    }
}

void CTvMenu::CancelSeek()
{
    m_rtPreview = -1;
    Render();
}

// ---------------------------------------------------------------------------
// Left/Right on the Playback list

void CTvMenu::CycleTrack(RowKind kind, int dir)
{
    // The sequence to step through: audio tracks, or Off followed by the subtitle tracks.
    std::vector<int> seq;
    int base = -1;
    if (kind == RowKind::OpenAudio) {
        std::vector<TvTrack> tracks;
        if (!CTvTracks::GetAudio(m_pMainFrame, tracks)) {
            return;
        }
        for (const auto& t : tracks) {
            seq.push_back(t.index);
        }
        base = (m_nPendingAudio != kNoPending) ? m_nPendingAudio : CurrentAudioIndex(m_pMainFrame);
    } else {
        std::vector<TvTrack> tracks;
        bool on = false;
        if (!CTvTracks::GetSubtitles(m_pMainFrame, tracks, on)) {
            return;
        }
        seq.push_back(-1);
        for (const auto& t : tracks) {
            seq.push_back(t.index);
        }
        base = (m_nPendingSubtitle != kNoPending) ? m_nPendingSubtitle : CurrentSubtitleIndex(m_pMainFrame);
    }
    if (seq.size() < 2) {
        return; // nothing to switch between
    }

    auto it = std::find(seq.begin(), seq.end(), base);
    const int n = static_cast<int>(seq.size());
    int pos = (it == seq.end()) ? 0 : static_cast<int>(it - seq.begin());
    pos = (pos + dir + n) % n; // wraps around, so one direction reaches every track

    if (kind == RowKind::OpenAudio) {
        m_nPendingAudio = seq[pos];
    } else {
        m_nPendingSubtitle = seq[pos];
    }

    BuildRows(); // main list: values now show the pending choice
    Render();

    // Switch only once the user stops pressing, so stepping past tracks doesn't make audio stutter.
    CancelApplyTimer();
    m_nApplyTimer = SetTimer(nullptr, 0, kApplyDelayMs, &CTvMenu::OnApplyTimer);
}

void CTvMenu::ApplyPending()
{
    CancelApplyTimer();
    if (!m_pMainFrame) {
        return;
    }
    if (m_nPendingAudio != kNoPending) {
        const int index = m_nPendingAudio;
        m_nPendingAudio = kNoPending;
        if (index != CurrentAudioIndex(m_pMainFrame)) {
            CTvTracks::SelectAudio(m_pMainFrame, index);
        }
    }
    if (m_nPendingSubtitle != kNoPending) {
        const int index = m_nPendingSubtitle;
        m_nPendingSubtitle = kNoPending;
        if (index != CurrentSubtitleIndex(m_pMainFrame)) {
            CTvTracks::SelectSubtitle(m_pMainFrame, index);
        }
    }
    if (m_bOpen && m_page == Page::Main) {
        BuildRows();
        Render();
    }
}

void CTvMenu::CancelApplyTimer()
{
    if (m_nApplyTimer) {
        KillTimer(nullptr, m_nApplyTimer);
        m_nApplyTimer = 0;
    }
}

void CALLBACK CTvMenu::OnApplyTimer(HWND /*hWnd*/, UINT /*msg*/, UINT_PTR /*id*/, DWORD /*time*/)
{
    // Thread timer: runs on the UI thread from the main message loop.
    Instance().ApplyPending();
}

// ---------------------------------------------------------------------------
// Timer

void CTvMenu::StartTick()
{
    if (!m_nTickTimer) {
        // Own-window overlay: Windows shows every update at the display rate, so tick faster
        // (animation steps scale with the real time between ticks, see OnTick)
        m_nTickTimer = SetTimer(nullptr, 0, m_bWindowOsd ? USER_TIMER_MINIMUM : kTickMs, &CTvMenu::OnTickTimer);
        m_nLastTick = GetTickCount64();
    }
}

void CTvMenu::StopTick()
{
    if (m_nTickTimer) {
        KillTimer(nullptr, m_nTickTimer);
        m_nTickTimer = 0;
    }
}

void CALLBACK CTvMenu::OnTickTimer(HWND /*hWnd*/, UINT /*msg*/, UINT_PTR /*id*/, DWORD /*time*/)
{
    Instance().OnTick();
}

void CTvMenu::OnTick()
{
    // Steps are defined per 20 ms; scale them by the real time since the last tick, so animations
    // take the same time whatever the tick rate (faster with the own-window overlay).
    const ULONGLONG tickNow = GetTickCount64();
    const float dt = std::clamp(static_cast<float>(tickNow - m_nLastTick) / kTickMs, 0.2f, 3.0f);
    m_nLastTick = tickNow;
    const float fadeIn = std::min(1.0f, kFadeInStep * dt), fadeOut = std::min(1.0f, kFadeOutStep * dt);
    const float morphStep = std::min(1.0f, kMorphStep * dt);
    // Own-window overlay: follow the video window when it moves (the windows are placed on screen)
    if (m_bWindowOsd && m_bOpen && m_pMainFrame && m_pMainFrame->m_pVideoWnd) {
        POINT o = { 0, 0 };
        ClientToScreen(m_pMainFrame->m_pVideoWnd->m_hWnd, &o);
        if (o.x != m_lastOrigin.x || o.y != m_lastOrigin.y) {
            const bool first = m_lastOrigin.x == LONG_MIN;
            m_lastOrigin = o;
            if (!first) {
                m_bDirty = true;
            }
        }
    }
    // Bar preview under TV options: its own fade in / out. Stepped first, so whichever presenting
    // happens this tick shows its current state (it used to stop half-way when its last steps fell on
    // ticks where the page's own fade was presenting).
    bool previewChanged = false;
    if (m_fPreviewFade != m_fPreviewTarget && m_pOsd) {
        m_fPreviewFade = (m_fPreviewTarget > m_fPreviewFade) ? std::min(m_fPreviewTarget, m_fPreviewFade + fadeIn)
                                                             : std::max(m_fPreviewTarget, m_fPreviewFade - fadeOut);
        previewChanged = true;
    }
    // Fade towards the target opacity.
    bool rendered = false;
    if (m_fFade != m_fFadeTarget) {
        if (m_fFadeTarget > m_fFade) {
            m_fFade = std::min(m_fFadeTarget, m_fFade + fadeIn);
        } else {
            m_fFade = std::max(m_fFadeTarget, m_fFade - fadeOut);
        }
        if (m_fFade <= 0.0f && !m_bOpen) {
            RemoveNow(); // fade-out finished
            return;
        }
        if (!RepresentMenu()) { // only the fade changed: no need to draw again
            Render();
        }
        rendered = true;
    }
    // Mini view glide (applied at the next presenting; the fade step above may already have shown it)
    if (m_fMorph < 1.0f) {
        m_fMorph = std::min(1.0f, m_fMorph + morphStep);
        if (!rendered) {
            if (!RepresentMenu()) {
                Render();
            }
            rendered = true;
        }
    }
    // Wheel scroll glide: eases towards the new scroll position
    if (m_bScrollGlide) {
        // Once the wheel / scrollbar has been left alone a moment, settle on a whole line
        if (!m_bDragScroll && tickNow - m_nScrollInputAt > 120) {
            m_fScrollTarget = static_cast<float>(m_nScroll);
        }
        // Critically damped spring: eases in and out like a browser's smooth scrolling, and
        // notches that come quickly carry the motion on instead of restarting it
        const float w = kScrollSpring;
        const float maxScroll = static_cast<float>(std::max(0, LineCount() - MaxRows()));
        const float secs = dt * kTickMs / 1000.0f;
        for (int k = 0; k < 8; k++) { // small steps: stable at the fastest Animations setting too
            const float h = secs / 8.0f;
            const float a = w * w * (m_fScrollTarget - m_fScrollShown) - 2.0f * w * m_fScrollVel;
            m_fScrollVel += a * h;
            m_fScrollShown = std::clamp(m_fScrollShown + m_fScrollVel * h, 0.0f, maxScroll);
        }
        if (!m_bDragScroll && m_fScrollTarget == static_cast<float>(m_nScroll) &&
            std::abs(m_fScrollTarget - m_fScrollShown) < 0.01f && std::abs(m_fScrollVel) < 0.1f) {
            m_fScrollShown = m_fScrollTarget;
            m_fScrollVel = 0.0f;
            m_bScrollGlide = false;
        }
        if (!rendered) {
            Render();
            rendered = true;
        }
    }
    // The previous page / state fading out under the new one
    if (m_fOld > 0.0f) {
        StepOldFrame();
    }

    if (m_pOsd && (m_fCardSample != m_fCardSampleTarget || (m_hbmCardSample && m_nCardSampleY != m_nCardSampleTo))) {
        m_fCardSample = m_fCardSampleTarget > m_fCardSample ? std::min(m_fCardSampleTarget, m_fCardSample + fadeIn) : std::max(m_fCardSampleTarget, m_fCardSample - fadeOut);
        UpdateCardSample();
    }
    if (previewChanged && m_pOsd) {
        const Shown p = m_shown[ElemPreview];
        if (!p.valid || m_fPreviewFade <= 0.0f || !g_content[p.slot]) {
            UpdateBarPreview(); // first appearance (draws it), or faded out (removes it)
        } else if (!rendered) {
            Present(ElemPreview, p.slot, p.x, p.y, p.radius, p.alpha, p.slideMode, p.slideDist); // same drawing, new fade
        } // else: already presented with the new value by the page's fade step above
    }

    UpdateThumb(); // its fade, or a picture that has come
    if (!m_bOpen) {
        return;
    }
    if (m_nDragSlider >= 0 && m_bDragSliderPending) {
        DragSlider(m_nDragSliderX, false);
    }
    // The scrollbar's timed display (~0.9 s after a scroll) just ended: one redraw starts its fade-out
    if (m_fScroll > 0.0f && !m_bMouseRightEdge && m_nScrollShownAt != 0 && tickNow - m_nScrollShownAt >= 900) {
        m_bDirty = true;
    }
    // Mini view neighbours: their 2 s are up (or the row became active): one redraw starts the fold
    if (m_fCarousel > 0.0f && !CarouselWanted(tickNow)) {
        m_bDirty = true;
    }
    // "Backed up at ...": redrawn while it fades in or out, once more when it's gone
    if (m_nBackupDoneAt != 0 && m_page == Page::Backup) {
        const float a = BackupDoneAlpha(tickNow);
        if (a <= 0.0f && tickNow - m_nBackupDoneAt > 1000) {
            m_nBackupDoneAt = 0;
            m_strBackupDone.Empty();
            const int keep = m_nFocus;
            BuildRows(); // the row's own help line again
            m_nFocus = std::clamp(keep, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            m_rowFade.valid = false;
            m_bDirty = true;
        } else if (a > 0.0f && a < 1.0f) {
            m_bDirty = true;
        }
    }
    if (m_bDirty && !rendered) {
        Render(); // a throttled mouse redraw
        rendered = true;
    }
    if (m_xf.active && !rendered) {
        StepXfade(); // focus crossfade: only the two rows' overlays
        rendered = true;
    }
    if (!rendered && PartAnimating()) {
        Render(); // madVR: a part's chip gliding to another part
        rendered = true;
    }
    // Bar preview showing a selected button: Play and Settings take turns
    if (PreviewShowsSelection() && tickNow / 1600 != m_nDemoPhase) {
        m_nDemoPhase = tickNow / 1600;
        UpdateBarPreview();
    }
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG idle = now - m_nLastInput;

    // OK on the bar waiting to see if it's held, but neither a repeat nor its key-up has come for a
    // second (e.g. the key-up went to another window): act as a short press
    if (m_bOkPending && now - m_nOkLastKey > 1000) {
        ReleaseOk();
        rendered = true;
    }
    if ((m_page == Page::Bar || m_page == Page::MiniSeek) && !rendered && StepGlide()) {
        rendered = true; // held Left / Right: the preview moved this frame
    }
    if (m_page == Page::Bar) {
        // Mouse drag held still: catch up with the last position the throttle skipped
        if (m_bDragSeek) {
            DragSeekNow(false);
        }
        // Jump once the user stops pressing Left/Right (a mouse drag jumps on button-up), unless
        // "Jump when seeking" is "After OK" (then OK jumps, Back cancels)
        if (m_rtPreview >= 0 && idle >= kSeekApplyMs && !m_bDragSeek && !SeekWaitsForOk()) {
            ApplySeek();
            rendered = true;
        }
        // Hide while playing after a while; a paused bar stays up.
        const ULONGLONG barHideMs = static_cast<ULONGLONG>(CTvMode::Get(TvOpt::BarHideSec)) * 1000;
        if (m_rtPreview < 0 && idle > barHideMs && IsPlaying() && !m_bBarEdit) {
            Close();
            return;
        }
        // Every frame while the playhead dot glides, and for a moment after a key / seek (the new
        // position can take a little while to be reported); otherwise twice a second.
        const bool dotWatch = CTvMode::IsOn(TvOpt::SmoothPlayhead) && CTvMode::AnimScale() > 0.0f &&
                              (now - m_nLastInput < 1000 || now < m_nDotWatchUntil) && BarMoved();
        if (!rendered && (m_bDotMoving || dotWatch || now - m_nLastBarRender >= kBarRefreshMs)) {
            Render(); // time, play/pause icon, playhead
            rendered = true;
        }
    } else if (m_page == Page::Pause) {
        if (IsPlaying()) {
            Close(); // playing again (any way): the pause screen goes
            return;
        }
        if (!rendered && (m_movePause.since != 0 || now - m_nLastRender >= (m_bCardComplete ? 5000u : 500u) || CardClockMoved(m_bPauseTime))) {
            Render(); // "Ends at" moves on while paused; the facts may still be on their way
        }
    } else if (m_page == Page::NextUp) {
        CMainFrame* pMF = m_pMainFrame;
        const int left = NextSecondsLeft();
        if (m_nextState == NextState::Ended) {
            if (IsPlaying()) {
                m_nextState = NextState::None; // played again from somewhere: the pop-up comes back near the end
                Close();
                return;
            }
            if (left == 0) {
                PlayNext(pMF, true);
                return;
            }
        } else if (pMF->GetPos() < NextFrom(pMF) - 2 * kSecond) {
            Close(); // moved back into the episode
            return;
        }
        if (!rendered && left != m_nNextDrawn) {
            Render(); // the countdown
            rendered = true;
        }
    } else if (m_page == Page::CardPlace) {
        if (!rendered && (m_bCardMoving || now - m_nLastRender >= 500)) {
            Render(); // gliding, or the time going on
            rendered = true;
        }
    } else if (m_page == Page::Curve) {
        if (!rendered && now - m_nLastRender >= 100 && CurveNowPlace() != m_nCurveNow) {
            Render(); // another scene, or another shape
            rendered = true;
        }
    } else if (m_page == Page::MiniSeek) {
        // The small indicator only lives as long as the seek preview (with instant seeking:
        // until the keys have been quiet for a moment).
        if (m_rtPreview >= 0 && idle >= kSeekApplyMs && !SeekWaitsForOk()) {
            ApplySeek();
        }
        const bool line = SeekOnly(); // stays a little longer: the playhead glides to the new place
        if (m_rtPreview < 0 && idle >= kSeekApplyMs + (line ? 1200 : 0)) {
            Close();
            return;
        }
        if (line && !rendered && (m_bDotMoving || now < m_nDotWatchUntil || now - m_nLastBarRender >= kBarRefreshMs)) { // as the bar
            Render();
            rendered = true;
        }
    } else if (m_page == Page::Scopes) {
        // New measurements arrive every couple of frames: redraw up to ~6 times a second
        if (!rendered && CTvScopes::Version() != m_nScopesVersion && now - m_nLastRender >= 160) {
            Render();
            rendered = true;
        }
    } else if (IsInfoPage(m_page)) {
        // Info panels stay until Back (they're for reading). Refresh once a second: the
        // MediaInfo result arrives, and display / decoder details are live.
        if (now - m_nLastInfoBuild >= 1000) {
            BuildInfo();
            if (InfoSignature() != m_strInfoSig) { // only when something changed
                Render();
                rendered = true;
            }
        }
    } else {
        const int menuHideSec = CTvMode::Get(TvOpt::MenuHideSec); // 0 = never
        // TV options and the colour picker never close by themselves (you're busy adjusting).
        const bool settingsPage = (IsBandPage(m_page) && m_page != Page::Main && m_page != Page::Chapters && m_page != Page::Playlists) || m_page == Page::ColourPicker || m_page == Page::SubStyle || m_page == Page::SubTexture || m_page == Page::MenuShape;
        if (!settingsPage && menuHideSec > 0 && idle > static_cast<ULONGLONG>(menuHideSec) * 1000) {
            Close();
            return;
        }
        if (m_page == Page::Updates && !rendered && CTvUpdate::Instance().Revision() != m_nUpdateSeen) {
            // an answer, or the download went on: the highlight stays on its row
            const Row was = m_nFocus < static_cast<int>(m_rows.size()) ? m_rows[m_nFocus] : Row();
            BuildRows();
            for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
                if (m_rows[i].kind == was.kind && m_rows[i].data == was.data) {
                    m_nFocus = i;
                }
            }
            m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
            ScrollFocusIntoView();
            m_rowFade.valid = false;
            Render();
            rendered = true;
        }
    }

    // Follow window / fullscreen size changes, so the panel stays placed and scaled.
    if (!rendered) {
        const RECT out = GetOutputRect(m_pOsd);
        if (out.right - out.left != m_lastOutput.cx || out.bottom - out.top != m_lastOutput.cy ||
                (m_bShapeArea && (out.left != m_outRect.left || out.top != m_outRect.top))) { // the menus' area moved
            Render();
        }
    }
}

// ---------------------------------------------------------------------------
// Drawing

void CTvMenu::RemoveOsd()
{
    HideCardHint();
    if (m_pOsd) {
        m_pOsd->OsdSetBitmap(kOsdName, nullptr);
        m_pOsd->OsdSetBitmap(kPreviewOsdName, nullptr);
        m_pOsd->OsdSetBitmap(kSubPreviewOsdName, nullptr);
        m_pOsd->OsdSetBitmap(kShapeTestOsdName, nullptr);
    }
    m_bShapeTestShown = false;
    if (m_hbmShapeTest) {
        DeleteObject(m_hbmShapeTest);
        m_hbmShapeTest = nullptr;
    }
    if (m_hbmPreview) {
        DeleteObject(m_hbmPreview);
        m_hbmPreview = nullptr;
    }
    m_fCardSample = m_fCardSampleTarget = 0.0f;
    UpdateCardSample(); // removes it
    if (m_hbmSubPreview) {
        DeleteObject(m_hbmSubPreview);
        m_hbmSubPreview = nullptr;
    }
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
        m_hbmMenu = nullptr;
    }
    // Presented pictures, overlays and kept drawings
    for (int e = 0; e < ElemCount; e++) {
        if (m_pOsd && e != ElemMenu && e != ElemPreview) {
            m_pOsd->OsdSetBitmap(kElemNames[e], nullptr);
        }
        FreeOut(e);
        m_shown[e].valid = false;
    }
    for (auto& c : g_content) {
        c.reset();
    }
    m_xf = Xfade();
    m_fOld = 0.0f;
    m_fMorph = 1.0f;
    m_morphFromRow = INT_MIN;
    HideFilterSubtitles(false);
    m_lastPanelPage = Page::None;
}

// Hands a kept drawing to madVR: alpha for the current fade (rounded corners), the show / hide
// slide, the mini-view glide, and transparent holes where focus overlays sit.
void CTvMenu::Present(int elem, int slot, int x, int y, int radius, BYTE alpha, int slideMode, int slideDist)
{
    CDibCanvas* c = g_content[slot].get();
    if (!c || !c->IsValid() || !m_pOsd) {
        return;
    }
    GdiFlush();
    const float fade = std::clamp(m_fFade, 0.0f, 1.0f) * (elem == ElemPreview ? std::clamp(m_fPreviewFade, 0.0f, 1.0f) : 1.0f);
    int yPos = y, dy = 0;
    switch (slideMode) {
        case 1: yPos += SlideOffset(slideDist) + MorphOffset(); break;
        case 2: dy = SlideOffset(slideDist); break;
        case 3: dy = -SlideOffset(slideDist); break;
        case 4: {
            const float pf = std::clamp(m_fPreviewFade, 0.0f, 1.0f);
            dy = static_cast<int>((1.0f - pf) * (1.0f - pf) * (1.0f - pf) * slideDist + 0.5f); // rises from the edge
            break;
        }
        default: break;
    }
    const int w = c->Width(), h = c->Height();
    BYTE* bits = nullptr;
    HBITMAP hbm = NextOut(elem, w, h, bits);
    if (!hbm || !bits) {
        return;
    }
    const BYTE outAlpha = static_cast<BYTE>(alpha * fade + 0.5f);   // the background
    const BYTE outFull = static_cast<BYTE>(255 * fade + 0.5f);      // text etc. on it (solid)
    // Focus crossfade: the two rows blend from the kept "before" picture to the new drawing, inside
    // this same picture (one element, so madVR always shows a complete page).
    CDibCanvas* was = g_content[SlotXfade].get();
    const bool blend = elem == ElemMenu && slot == SlotPanel && m_xf.active && was && was->Width() == w && was->Height() == h && dy == 0;
    // This bitmap may hold the same drawing already, apart from the crossfade's rows: only those then
    OutBuf::Made& made = g_out[elem].made[bits == g_out[elem].bits[0] ? 0 : 1];
    OutBuf::Made now { dy == 0 ? g_contentDrawn[slot] : 0, slot, radius, outAlpha, outFull, blend ? m_xf.count : 0 };
    std::copy_n(m_xf.rect, _countof(now.rows), now.rows);
    const bool same = now.Same(made);
    if (!same || made.blended || blend) {
        const OutBuf::Made& rows = made.blended ? made : now;
        Compose(c->Bits(), w, 0, 0, w, h, bits, radius, outAlpha, dy, nullptr, 0, outFull, g_linear[slot].empty() ? nullptr : &g_linear[slot],
                same ? rows.rows : nullptr, rows.blended);
    }
    made = now;
    if (blend) {
        const ULONGLONG ms = GetTickCount64() - m_xf.start;
        const float t = kFocusFadeMs ? std::min(1.0f, static_cast<float>(ms) / kFocusFadeMs) : 1.0f;
        const float e = 1.0f - (1.0f - t) * (1.0f - t); // ease-out
        for (int i = 0; i < m_xf.count; i++) {
            const RECT& r = m_xf.rect[i];
            BlendInto(was->Bits(), c->Bits(), w, h, r, e, bits, outAlpha, outFull);
        }
    }
    // Debug only: MPCHC_TV_DUMP=<folder> saves each element's latest picture as <folder>\elem<N>.bmp
    // (as drawn, before opacity), since the overlay can't be screenshotted
    wchar_t dumpDir[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"MPCHC_TV_DUMP", dumpDir, MAX_PATH) > 0) {
        CStringW file;
        file.Format(L"%s\\elem%d.bmp", dumpDir, elem);
        BITMAPINFOHEADER bih = { sizeof(bih), w, -h, 1, 32, BI_RGB };
        const DWORD size = static_cast<DWORD>(w) * h * 4;
        BITMAPFILEHEADER bfh = { 0x4D42, sizeof(bfh) + sizeof(bih) + size, 0, 0, sizeof(bfh) + sizeof(bih) };
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, file, L"wb") == 0 && fp) {
            fwrite(&bfh, sizeof(bfh), 1, fp);
            fwrite(&bih, sizeof(bih), 1, fp);
            fwrite(c->Bits(), size, 1, fp);
            fclose(fp);
        }
    }
    PerfMark("alpha");
    const int z = elem == ElemPreview ? kZOrder - 1 : elem == ElemOld ? kZOrder - 2 : elem >= ElemFocus0 ? kZOrder + 1 : kZOrder;
    m_pOsd->OsdSetBitmap(kElemNames[elem], hbm, nullptr, 0, x, yPos, false, z, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    PerfMark("osd");
    Shown& s = m_shown[elem];
    s.valid = true;
    s.page = m_page;
    s.slot = slot;
    s.x = x, s.y = y, s.w = w, s.h = h, s.radius = radius, s.alpha = alpha;
    s.slideMode = slideMode, s.slideDist = slideDist, s.drawnY = yPos, s.drawnDy = dy;
    // a bitmap from the older drawing path (colour picker, mini seek) isn't shown any more
    HBITMAP& legacy = elem == ElemPreview ? m_hbmPreview : m_hbmMenu;
    if ((elem == ElemMenu || elem == ElemPreview) && legacy) {
        DeleteObject(legacy);
        legacy = nullptr;
    }
}

void CTvMenu::HideElement(int elem)
{
    if (m_pOsd) {
        m_pOsd->OsdSetBitmap(kElemNames[elem], nullptr);
    }
    m_shown[elem].valid = false;
}

// A fade / glide step: the same drawing, presented again. False when it has to be drawn.
bool CTvMenu::RepresentMenu()
{
    const Shown s = m_shown[ElemMenu];
    if (!m_pOsd || !s.valid || s.page != m_page || m_bDirty || !g_content[s.slot]) {
        return false;
    }
    int w = 0, h = 0;
    GetOutputSize(m_pOsd, w, h);
    if (w != m_lastOutput.cx || h != m_lastOutput.cy) {
        return false;
    }
    PerfStep perf("represent");
    Present(ElemMenu, s.slot, s.x, s.y, s.radius, s.alpha, s.slideMode, s.slideDist);
    const Shown p = m_shown[ElemPreview];
    if (p.valid && g_content[p.slot]) {
        Present(ElemPreview, p.slot, p.x, p.y, p.radius, p.alpha, p.slideMode, p.slideDist);
    }
    // the sample subtitle fades with the page too (it was left at the opacity it had when the page was drawn,
    // often part-way into the fade-in)
    if (m_hbmSubPreview && std::fabs(std::clamp(m_fFade, 0.0f, 1.0f) - m_subCacheFade) >= 0.002f) {
        SendSubtitlePreview(std::clamp(m_fFade, 0.0f, 1.0f));
    }
    if (m_bShapeTestShown) {
        RenderShapeTest();
    }
    if (m_hbmCardSample) {
        UpdateCardSample(); // fades with the page
    }
    return true;
}

void CTvMenu::CancelXfade()
{
    m_xf = Xfade();
}

// Focus crossfade step: the rows blend from the old look (kept copy) to the new drawing.
void CTvMenu::StepXfade()
{
    if (!m_xf.active) {
        return;
    }
    PerfStep perf("xfade");
    const Shown s = m_shown[ElemMenu];
    const ULONGLONG ms = GetTickCount64() - m_xf.start;
    const float t = kFocusFadeMs ? std::min(1.0f, static_cast<float>(ms) / kFocusFadeMs) : 1.0f;
    if (t >= 1.0f || !s.valid || s.slot != SlotPanel) {
        m_xf.active = false; // done: the plain new picture
    }
    if (s.valid && s.slot == SlotPanel) {
        Present(ElemMenu, s.slot, s.x, s.y, s.radius, s.alpha, s.slideMode, s.slideDist); // blends while active
    }
}

// The picture on screen becomes the "old" one: it fades out (and drifts a little) under the new.
void CTvMenu::StartOldFrame()
{
    const Shown s = m_shown[ElemMenu];
    if (CTvMode::AnimScale() <= 0.0f || !m_pOsd || !s.valid || !g_content[s.slot] || m_fFade <= 0.05f) {
        return;
    }
    CDibCanvas* c = g_content[s.slot].get();
    CDibCanvas& old = Content(SlotOld, c->Width(), c->Height());
    if (!old.IsValid()) {
        return;
    }
    CopyCanvas(*c, old);
    CancelXfade();
    m_oldShown = s;
    m_oldShown.slot = SlotOld;
    m_fOldStart = m_fOld = std::clamp(m_fFade, 0.0f, 1.0f);
    m_oldDy = 0;
    PresentOld(); // in place, as it was, until the new page starts fading in
}

// The old picture's opacity follows the new page's fade so that, where they overlap, together
// they always make exactly the normal panel opacity (no see-through dip halfway): with the new
// page at alpha A*f on top, the old one needs A*(1-f)/(1-A*f). It's gone when the new one is in.
void CTvMenu::StepOldFrame()
{
    if (m_fOld <= 0.0f) {
        return;
    }
    const float f = std::clamp(m_fFade, 0.0f, 1.0f);
    const float a = m_oldShown.alpha / 255.0f;
    const float ownMs = 160.0f * CTvMode::AnimScale(); // as a closing menu (kFadeOutStep)
    const float k = m_nOldSince ? (ownMs <= 0.0f ? 0.0f : std::max(0.0f, 1.0f - (GetTickCount64() - m_nOldSince) / ownMs))
                    : (f >= 1.0f || m_fFadeTarget <= 0.0f) ? 0.0f : (1.0f - f) / std::max(0.05f, 1.0f - a * f);
    m_fOld = std::min(m_fOld, k * m_fOldStart); // never comes back up
    if (m_fOld <= 0.01f) {
        m_fOld = 0.0f;
        HideElement(ElemOld);
        return;
    }
    PresentOld();
}

void CTvMenu::PresentOld()
{
    PerfStep perf("old");
    CDibCanvas* c = g_content[SlotOld].get();
    if (!c || !m_pOsd) {
        m_fOld = 0.0f;
        return;
    }
    GdiFlush();
    const Shown& s = m_oldShown;
    const float p = 1.0f - m_fOld / std::max(0.01f, m_fOldStart); // 0 -> 1
    const float e = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
    // Drifts the way it came in (bar down, info up, panels down a little), or to its row (mini view)
    const int drift = m_oldDy != 0 ? static_cast<int>(e * m_oldDy)
                                   : static_cast<int>(e * s.slideDist * (s.slideMode == 3 ? -1.0f : 1.0f));
    int y = s.drawnY, dy = s.drawnDy;
    if (s.slideMode == 2 || s.slideMode == 3) {
        dy += drift; // pinned to a screen edge: moves inside its bitmap
    } else {
        y += drift;
    }
    BYTE* bits = nullptr;
    HBITMAP hbm = NextOut(ElemOld, c->Width(), c->Height(), bits);
    if (!hbm || !bits) {
        return;
    }
    Compose(c->Bits(), c->Width(), 0, 0, c->Width(), c->Height(), bits, s.radius, static_cast<BYTE>(s.alpha * m_fOld + 0.5f), dy,
            nullptr, 0, static_cast<BYTE>((s.alpha ? 255 : 0) * m_fOld + 0.5f)); // text solid, background see-through
    m_pOsd->OsdSetBitmap(kElemNames[ElemOld], hbm, nullptr, 0, s.x, y, false, kZOrder - 2, 0, BITMAP_USER_INTERFACE, nullptr,
                         nullptr, nullptr);
    m_shown[ElemOld].valid = true;
}

// madVR mini view on / off: the full list fades out while the focused row glides up into the
// strip at the top; back to the list, the strip glides down to its row while the list fades in.
void CTvMenu::SetMadVrCompact(bool on)
{
    if (m_bMadVrCompact == on) {
        Render();
        return;
    }
    const bool anim = CTvMode::AnimScale() > 0.0f && m_shown[ElemMenu].valid && m_fFade > 0.05f;
    const int rowTop = (m_nFocus >= 0 && m_nFocus < static_cast<int>(m_hitRowRect.size())) ? m_hitRowRect[m_nFocus].top : INT_MIN;
    if (anim) {
        StartOldFrame();
        m_fFade = std::min(m_fFade, 0.3f);
    }
    m_bMadVrCompact = on;
    m_nCarouselShow = 0; // the neighbours only after an Up / Down in the mini view
    m_fCarousel = 0.0f;
    m_fCarouselSlide = 0.0f;
    m_rowFade.valid = false;
    if (anim && on && rowTop != INT_MIN) {
        m_morphFromRow = rowTop; // RenderPanel turns this into the glide distance
    }
    Render();
    if (anim && !on && m_fOld > 0.0f && m_nFocus >= 0 && m_nFocus < static_cast<int>(m_hitRowRect.size())) {
        // the strip (old picture) glides down to where its row now is in the list
        m_oldDy = m_hitRowRect[m_nFocus].top - (m_oldShown.y + m_oldShown.radius);
    }
}

CStringW CTvMenu::InfoSignature() const
{
    CStringW s = m_strInfoFile;
    for (const auto& l : m_info) {
        s += L'\x1f' + l.name + L'\x1e' + l.value;
    }
    for (const auto& c : m_chips1) {
        s += L'\x1d' + c.label + L'\x1e' + c.value;
    }
    for (const auto& c : m_chips2) {
        s += L'\x1c' + c.label + L'\x1e' + c.value;
    }
    for (const auto& b : m_badges) {
        s += L'\x1b' + b.text;
    }
    return s;
}

void CTvMenu::Render()
{
    if (!m_pOsd) {
        return;
    }
    // More keys already waiting (a held / fast remote key): handle them first and draw once after,
    // instead of drawing every in-between state (which made navigation lag behind the keys).
    MSG pending;
    if (m_bOpen && PeekMessageW(&pending, nullptr, WM_KEYDOWN, WM_KEYDOWN, PM_NOREMOVE)) {
        m_bDirty = true; // the tick draws it once the keys are handled
        return;
    }
    // Optional timing log (TvMode registry value "PerfLog" = 1, or environment MPCHC_TV_PERF=1):
    // %TEMP%\mpc-hc-tv-perf.log, one line per render with the stages marked by PerfMark
    static const bool perfLog = CTvMode::GetValue(_T("PerfLog"), 0) != 0 || GetEnvironmentVariableW(L"MPCHC_TV_PERF", nullptr, 0) > 0;
    LARGE_INTEGER t0 = {};
    g_perfOn = perfLog;
    g_perfMarks.clear();
    if (perfLog) {
        QueryPerformanceCounter(&t0);
        g_perfLast = t0;
    }
    struct PerfLogLine {
        bool on;
        LARGE_INTEGER t0;
        Page page;
        float fade;
        ~PerfLogLine() {
            if (!on) {
                return;
            }
            LARGE_INTEGER t1, f;
            QueryPerformanceCounter(&t1);
            QueryPerformanceFrequency(&f);
            wchar_t path[MAX_PATH];
            GetTempPathW(MAX_PATH, path);
            wcscat_s(path, L"mpc-hc-tv-perf.log");
            FILE* fp = nullptr;
            if (_wfopen_s(&fp, path, L"a") == 0 && fp) {
                fprintf(fp, "%llu page=%d fade=%.2f scroll=%.3f ms=%.2f", GetTickCount64(), static_cast<int>(page), fade,
                        Instance().m_fScrollShown, (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
                for (const auto& m : g_perfMarks) {
                    fprintf(fp, " %s=%.2f", m.first, m.second);
                }
                fprintf(fp, " build=%.2f", g_perfBuildMs);
                if (g_perfKey.QuadPart) {
                    fprintf(fp, " sinceKey=%.2f", (t1.QuadPart - g_perfKey.QuadPart) * 1000.0 / f.QuadPart);
                }
                fprintf(fp, "\n");
                fclose(fp);
            }
            g_perfKey.QuadPart = 0;
            g_perfBuildMs = 0.0;
        }
    } perfLine { perfLog, t0, m_page, m_fFade };
    m_nLastRender = GetTickCount64();
    m_bDirty = false;
    TrimFontCache();
    kFocusColor = CTvMode::Accent();
    kPanelColor = CTvMode::Background();
    g_fontFace = CTvMode::Font();
    RefreshLookOptions();
    m_hitScrollTrack = {}; // set again by whichever page draws a scrollbar
    m_nScrollMax = 0;
    if (m_page != Page::CardPlace) {
        HideCardHint();
    }
    if (m_page == Page::Bar) {
        RenderBar();
    } else if (m_page == Page::MiniSeek) {
        RenderMiniSeek();
    } else if (m_page == Page::Pause) {
        RenderPauseScreen();
    } else if (m_page == Page::NextUp) {
        RenderNext();
    } else if (m_page == Page::CardPlace) {
        RenderCardPlace();
    } else if (IsInfoPage(m_page)) {
        RenderInfo();
    } else if (m_page == Page::Scopes) {
        RenderScopes();
    } else if (m_page == Page::ColourPicker) {
        RenderPicker();
    } else if (m_page == Page::Curve) {
        RenderCurve();
    } else if (!m_rows.empty()) {
        RenderPanel();
    }
    UpdateBarPreview();
    UpdateThumb();
}

// Pages with a help line under the list (what the focused row does): TV options, backup, and madVR pages whose
// settings have one
bool CTvMenu::PageHasHelp() const
{
    if (m_page == Page::OptionsSection || m_page == Page::SubStyle || m_page == Page::SubTexture || m_page == Page::MenuShape || m_page == Page::Backup || m_page == Page::BackupRestore || m_page == Page::Updates) {
        return true;
    }
    return (m_page == Page::MadVR || m_page == Page::Profiles || m_page == Page::Choices) && std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) { return !r.help.IsEmpty(); });
}

int CTvMenu::MaxRows() const
{
    if (!IsBandPage(m_page) && m_page != Page::SubStyle && m_page != Page::SubTexture && m_page != Page::MenuShape) {
        return kMaxVisibleRows;
    }
    // Settings pages (TV options, madVR, LAV): as tall as the band from 5 % below the top to 2 % above
    // the control bar (same row size as RenderPanel uses). Subtitle options: at most the top ~62 %, so
    // the sample subtitle near the bottom stays clear.
    const RECT r = GetOutputRect(m_pOsd);
    const int outH = r.bottom - r.top;
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int pad = unit / 3;
    const int hintH = CTvMode::IsOn(TvOpt::KeyHints) ? unit * 7 / 10 : 0;
    const int helpH = PageHasHelp() ? unit * 8 / 10 : 0; // as RenderPanel
    int bandTop = 0, bandBottom = 0;
    SettingsBand(outH, bandTop, bandBottom);
    const int avail = OnSubStylePage() ? outH * 62 / 100 : bandBottom - bandTop;
    return std::max(2, (avail - 2 * pad - unit - hintH - helpH) / unit);
}

// Control bar height at this output height (same formula as RenderBar), with the room left below it
int CTvMenu::BarHeightAt(int outH) const
{
    return BarOwnHeight(outH) + BarRaiseAt(outH);
}

bool CTvMenu::HasChapters() const
{
    return m_pMainFrame && m_pMainFrame->m_pCB && m_pMainFrame->m_pCB->ChapGetCount() > 0 && m_pMainFrame->GetDur() > 0;
}

bool CTvMenu::HasPlaylists() const
{
    if (!m_pMainFrame || m_pMainFrame->GetLoadState() != MLS::LOADED || m_pMainFrame->GetPlaybackMode() != PM_FILE ||
            m_pMainFrame->m_disc.m_MPLSPlaylist.size() < 2) {
        return false;
    }
    const LPCWSTR ext = PathFindExtensionW(m_pMainFrame->lastOpenFile); // (the list can also come from a disc added to the playlist)
    return _wcsicmp(ext, L".mpls") == 0 || _wcsicmp(ext, L".bdmv") == 0;
}

// A Blu-ray playlist opened by itself (.mpls), not through its disc or folder: the player has no list of the others then
void CTvMenu::FindDiscPlaylists(CMainFrame* pMainFrame)
{
    if (!AfxGetAppSettings().bTvMode || pMainFrame->GetPlaybackMode() != PM_FILE || !pMainFrame->m_disc.m_MPLSPlaylist.empty()) {
        return;
    }
    CStringW path = pMainFrame->lastOpenFile;
    path.Replace(L'/', L'\\');
    const LPCWSTR folder = StrStrIW(path, L"\\BDMV\\PLAYLIST\\");
    if (!folder || _wcsicmp(PathFindExtensionW(path), L".mpls") != 0) {
        return;
    }
    CHdmvClipInfo clipInfo;
    CString mainFile;
    CHdmvClipInfo::HdmvPlaylist mainPlaylist;
    clipInfo.FindMainMovie(path.Left(static_cast<int>(folder - path.GetString()) + 1), mainFile, mainPlaylist, pMainFrame->m_disc.m_MPLSPlaylist);
}

// The player opens the disc again for that, which starts its longest playlist
bool CTvMenu::KeepsDiscPlaylist(CMainFrame* pMainFrame)
{
    if (!AfxGetAppSettings().bTvMode || pMainFrame->m_disc.m_MPLSPlaylist.size() < 2) {
        return false;
    }
    const CStringW file = pMainFrame->m_wndPlaylistBar.GetCurFileName();
    return _wcsicmp(PathFindExtensionW(file), L".mpls") == 0 && PathFileExistsW(file);
}

int CTvMenu::BarUnit(int outH) const
{
    const int wanted = std::max(14, static_cast<int>(outH / 22.0f * 0.7f * Scale(TvOpt::BarSizePct)));
    if (!m_pOsd) {
        return wanted;
    }
    // the buttons' widths as RenderBar has them, in units, and a gap between the left and the right ones
    const RECT out = GetOutputRect(m_pOsd);
    const float outW = static_cast<float>(out.right - out.left);
    float units = m_bBarEdit ? 2.7f : 1.0f; // (editing: the "+")
    for (const BarItem& it : BarLayout()) {
        if (it.on && (it.id != BarButton::Chapters || m_bBarEdit || HasChapters()) &&
                (it.id != BarButton::Playlists || m_bBarEdit || HasPlaylists())) {
            units += it.id == BarButton::Separator ? 0.6f : it.id == BarButton::Volume ? 7.0f : 1.7f;
        }
    }
    return std::max(14, std::min(wanted, static_cast<int>(std::min(outW * 0.95f / units, outW / (units + 2.0f)))));
}

int CTvMenu::BarOwnHeight(int outH) const
{
    const int unit = BarUnit(outH);
    const bool hasChapters = HasChapters();
    const int chapterRowH = hasChapters ? unit * 8 / 10 : 0;
    const int labelRowH = CTvMode::IsOn(TvOpt::ButtonLabels) ? unit * 55 / 100 : 0;
    return unit * 4 + chapterRowH + labelRowH;
}

int CTvMenu::BarRaiseAt(int outH) const
{
    // a settings page of four rows stays above it (sizes as RenderPanel's)
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int room = outH - BarOwnHeight(outH) - outH * 7 / 100 - unit * 72 / 10;
    return std::clamp(outH * CTvMode::Get(TvOpt::BarRaise) / 100, 0, std::max(0, room));
}

// Where settings pages may sit: from 5 % below the top to 2 % above the control bar (the bar preview
// under TV options appears there)
void CTvMenu::SettingsBand(int outH, int& top, int& bottom) const
{
    top = outH * 5 / 100;
    bottom = std::max(top, outH - BarHeightAt(outH) - outH * 2 / 100);
}

// Display mode tags: brings m_tagAnims in line with madVR's list (new, removed, moved to another line) and
// moves their fades on by the time since the last frame. Where they stand on the line is eased while drawing.
void CTvMenu::StepModeTags()
{
    const float anim = CTvMode::AnimScale();
    const bool snap = !m_bTagsReady || anim <= 0.0f;
    const ULONGLONG now = GetTickCount64();
    // nothing moved until now: this frame still shows the old state, the next ones move
    const float ms = m_bTagsMoving ? static_cast<float>(std::min<ULONGLONG>(now - m_nTagStepAt, 50)) : 0.0f;
    m_nTagStepAt = now;
    m_fTagStep = snap ? 1.0f : 1.0f - std::exp(-ms / (55.0f * anim));
    m_bTagsMoving = false;

    const int total = static_cast<int>(m_madVrModes.size());
    const int pickedLine = (m_nFocus >= 0 && m_nFocus < static_cast<int>(m_rows.size()) && m_rows[m_nFocus].kind == RowKind::MadVrModeTags)
                           ? m_rows[m_nFocus].data / kTagsPerLine : -1;
    std::vector<TagAnim> old;
    old.swap(m_tagAnims);
    std::vector<TagAnim> going;
    int added = 0;
    for (int t = 0; t < total; t++) {
        TagAnim a;
        const auto it = std::find_if(old.begin(), old.end(), [&](const TagAnim& o) { return !o.gone && o.mode == m_madVrModes[t]; });
        const int line = t / kTagsPerLine;
        if (it != old.end()) {
            a = *it;
            old.erase(it);
            if (a.line != line) {
                TagAnim leaving = a; // fades out where it was
                leaving.gone = true;
                leaving.wait = 0.0f;
                going.push_back(leaving);
                a.show = 0.0f;
                a.wait = 90.0f * anim; // the others make room first
                a.placed = false;
            }
        } else {
            a.mode = m_madVrModes[t];
            a.wait = std::min(added++, 20) * 18.0f * anim;
        }
        a.line = line;
        m_tagAnims.push_back(a);
    }
    int removed = 0;
    for (TagAnim& o : old) {
        if (!o.gone) {
            o.gone = true;
            o.wait = std::min(removed++, 20) * 18.0f * anim;
        }
        going.push_back(o);
    }
    if (!snap) {
        m_tagAnims.insert(m_tagAnims.end(), going.begin(), going.end());
    }

    auto ease = [&](float& v, float target) {
        v += (target - v) * m_fTagStep;
        if (std::abs(target - v) < 0.01f) {
            v = target;
        } else {
            m_bTagsMoving = true;
        }
    };
    for (int k = 0; k < static_cast<int>(m_tagAnims.size()); k++) {
        TagAnim& a = m_tagAnims[k];
        const float target = a.gone ? 0.0f : 1.0f;
        if (snap) {
            a.show = target;
            a.wait = 0.0f;
        } else if (a.wait > 0.0f) {
            a.wait = std::max(0.0f, a.wait - ms);
            m_bTagsMoving = true;
        } else if (a.show != target) {
            const float step = ms / (170.0f * anim);
            a.show = a.gone ? std::max(0.0f, a.show - step) : std::min(1.0f, a.show + step);
            m_bTagsMoving = true;
        }
        if (!a.gone) { // a removed tag keeps its colours while it goes
            const bool picked = a.line == pickedLine && k == m_nModeTag;
            ease(a.pick, picked ? 1.0f : 0.0f);
            ease(a.arm, picked && m_bModeTagArmed ? 1.0f : 0.0f);
        }
    }
    m_tagAnims.erase(std::remove_if(m_tagAnims.begin(), m_tagAnims.end(), [](const TagAnim& a) { return a.gone && a.show <= 0.0f; }), m_tagAnims.end());
}

void CTvMenu::RenderPanel()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    // Settings and TV options: label + value rows, no check column
    const bool isMain = (m_page == Page::Main || m_page == Page::Options || m_page == Page::OptionsSection || m_page == Page::SubStyle || m_page == Page::MenuShape ||
                         m_page == Page::MadVR || m_page == Page::Lav || m_page == Page::Video || m_page == Page::Advanced ||
                         m_page == Page::Quit || m_page == Page::Backup || m_page == Page::BackupFiles || m_page == Page::BackupRestore ||
                         m_page == Page::About || m_page == Page::Updates || m_page == Page::UpdateNotes || (m_page == Page::Profiles && m_profileView != ProfileView::Group));
    const int count = static_cast<int>(m_rows.size());
    // madVR live-adjust strip: just the focused row, small, at the top of the picture
    const bool compact = m_bMadVrCompact && m_page == Page::MadVR && m_nFocus >= 0 && m_nFocus < count;
    const int lineCount = LineCount();      // = count for one column
    // A wheel scroll glides: the list is drawn between lines (first line + offPx pixels up)
    if (!m_bScrollGlide || compact) {
        m_bScrollGlide = false;
        m_fScrollShown = m_fScrollTarget = static_cast<float>(m_nScroll);
        m_fScrollVel = 0.0f;
    } else if (!m_bDragScroll && m_nScroll != static_cast<int>(std::lround(m_fScrollTarget))) {
        m_fScrollTarget = static_cast<float>(m_nScroll); // the keys moved the list meanwhile: glide there
    }
    const int first = compact ? m_rows[m_nFocus].line : static_cast<int>(std::floor(m_fScrollShown)); // first line shown
    const int visible = compact ? 1 : std::min(lineCount, MaxRows());
    const int cols = (m_bTwoColumns && !compact) ? 2 : 1;
    m_hitFirstRow = first;
    const bool anyDetail = std::any_of(m_rows.begin(), m_rows.end(), [](const Row& r) { return !r.detail.IsEmpty(); });

    // Sizes scale with the output height so the lists read from the couch at 1080p and 2160p,
    // times the "Menu size" option (100 % = half the original size, the chosen default look).
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int rowH = anyDetail ? unit * 13 / 10 : unit;
    const int fontH = unit * 52 / 100;
    const int detailH = unit * 34 / 100;
    const int pad = unit / 3;
    const int offPx = compact ? 0 : static_cast<int>(std::lround((m_fScrollShown - first) * rowH));
    const int titleH = compact ? 0 : unit;
    const bool showHints = CTvMode::IsOn(TvOpt::KeyHints);
    const int hintH = showHints ? unit * 7 / 10 : 0;
    const int checkW = isMain ? 0 : unit * 7 / 10;
    // TV options: wider, so values like "Seeking speed-up when holding ... Normal (default)" fit
    // (two columns, like madVR's HDR page: nearly the full width)
    const int widthPct = compact ? 50 : cols == 2 ? 112 : m_page == Page::Quit ? 30
                         : (m_page == Page::OptionsSection || m_page == Page::MadVR || m_page == Page::Backup || m_page == Page::BackupFiles ||
                            m_page == Page::BackupRestore || m_page == Page::About || m_page == Page::Profiles || m_page == Page::Updates || m_page == Page::UpdateNotes) ? 58 : (m_page == Page::Options) ? 44 : (m_page == Page::SubStyle || m_page == Page::SubTexture || m_page == Page::MenuShape ? 42 : (isMain ? 44 : 50));
    int panelW = std::min(outW - unit, std::max(unit * 12, outW * widthPct / 100 * CTvMode::Get(TvOpt::MenuTextPct) / 120));
    if (!compact && cols == 1 && (m_page == Page::OptionsSection || m_page == Page::SubStyle || m_page == Page::Lav || m_page == Page::MadVR ||
                                  m_page == Page::Choices || m_page == Page::About || m_page == Page::Profiles || m_page == Page::Updates)) {
        // Long labels and values (some languages) widen the page so nothing is cut, up to 80 % of the picture:
        // the widest label plus the widest value each option can take. Measured once per page, size and language.
        static intptr_t s_key[5] = {};
        static int s_need = 0;
        const intptr_t which = ((m_page == Page::Choices || m_page == Page::Profiles) && !m_rows.empty())
                               ? static_cast<intptr_t>(std::hash<std::wstring>()([this] {
                                     std::wstring all;
                                     for (const Row& r : m_rows) {
                                         all += std::wstring(r.text) + L'\x1' + (m_page == Page::Profiles ? std::wstring(r.value) : std::wstring()) + L'\x1';
                                     }
                                     return all;
                                 }()))
                               : static_cast<intptr_t>(m_nSection * 1000 + m_nMadVrSub);
        const intptr_t key[5] = { static_cast<intptr_t>(m_page), which, fontH, static_cast<intptr_t>(m_rows.size()),
                                  reinterpret_cast<intptr_t>(AfxGetResourceHandle()) };
        if (!std::equal(std::begin(key), std::end(key), std::begin(s_key))) {
            std::copy(std::begin(key), std::end(key), std::begin(s_key));
            s_need = 0;
            if (HDC mdc = CreateCompatibleDC(nullptr)) {
                HFONT fRow = MakeFont(fontH, FW_NORMAL);
                const int extraW = TextWidth(mdc, fRow, kTriLeft) * 2 + TextWidth(mdc, fRow, L"      ") + TextWidth(mdc, fRow, L" (default)");
                for (const Row& rr : m_rows) {
                    int valueW = 0;
                    if (rr.kind == RowKind::Option && rr.toggle < 0) {
                        for (const CStringW& t : CTvMode::AllValueTexts(static_cast<TvOpt>(rr.data))) {
                            valueW = std::max(valueW, TextWidth(mdc, fRow, t));
                        }
                        valueW += extraW;
                    } else if (rr.kind == RowKind::Info && !rr.value.IsEmpty()) {
                        valueW = TextWidth(mdc, fRow, rr.value) + pad * 2;
                    } else if (rr.kind == RowKind::MadVrSetting) {
                        const int defIndex = std::clamp(rr.data2 >= 0 ? rr.data2 : rr.data, 0, MadVrSettingCount() - 1);
                        for (const CStringW& t : MadVrAllValueTexts(MadVrDefs()[defIndex])) {
                            valueW = std::max(valueW, TextWidth(mdc, fRow, t));
                        }
                        valueW += extraW + (rr.data2 >= 0 || rr.toggle >= 0 ? fontH * 2 : 0);
                    } else if (rr.kind == RowKind::MadVrText) { // also room for what is said while a key is waited for
                        valueW = std::max(TextWidth(mdc, fRow, rr.value), TextWidth(mdc, fRow, TvShown(L"Press a key, OK clears it..."))) + pad * 2;
                    } else if (m_page == Page::Choices && !rr.text.IsEmpty()) {
                        valueW = pad * 2; // a list of values: each row is one value
                    } else if (rr.kind == RowKind::TypeKeys) {
                        continue; // the keys share the width there is
                    } else if (rr.kind == RowKind::ProfileRow && (rr.data == ProfKey || rr.data == ProfGroupKey)) { // as the shortcuts page
                        valueW = std::max(TextWidth(mdc, fRow, rr.value), TextWidth(mdc, fRow, TvShown(L"Press a key, OK clears it..."))) + pad * 2;
                    } else if ((m_page == Page::MadVR || m_page == Page::Profiles) && !rr.value.IsEmpty()) {
                        valueW = TextWidth(mdc, fRow, rr.value) + extraW; // e.g. the display modes in use
                    } else {
                        continue;
                    }
                    s_need = std::max(s_need, TextWidth(mdc, fRow, rr.text) + valueW);
                }
                ReleaseFont(fRow);
                DeleteDC(mdc);
            }
        }
        if (s_need > 0) {
            panelW = std::clamp(s_need + pad * 8 + checkW, panelW, std::max(panelW, outW * 80 / 100));
        }
    }
    if (compact) {
        // madVR mini view: as wide as the widest setting of this submenu needs (label, the widest value
        // it can show with its edit arrows, its switch, the mini-view icon) plus some room, so the bar
        // neither covers more picture than needed nor changes width while moving between settings.
        // Between 28 % of the picture and the old fixed width.
        HDC mdc = CreateCompatibleDC(nullptr);
        if (mdc) {
            HFONT fRow = MakeFont(fontH, FW_NORMAL), fHint = MakeFont(fontH * 6 / 10, FW_NORMAL);
            HFONT fIcon = MakeFont(fontH, FW_NORMAL, L"Segoe MDL2 Assets");
            const int chipPad = pad / 2, triGap = pad / 3;
            const int triW = TextWidth(mdc, fHint, kTriUp);
            const int iconW = TextWidth(mdc, fIcon, kIconMini) + chipPad * 2 + pad;
            const int switchW = static_cast<int>(fontH * 0.95f * 1.8f) + pad;
            int need = 0;
            for (const Row& rr : m_rows) {
                if (rr.kind != RowKind::MadVrSetting) {
                    continue;
                }
                int valueW = 0;
                const int defIndex = rr.data2 >= 0 ? rr.data2 : rr.data;
                for (const CStringW& t : MadVrAllValueTexts(MadVrDefs()[std::clamp(defIndex, 0, MadVrSettingCount() - 1)])) {
                    valueW = std::max(valueW, TextWidth(mdc, fRow, t));
                }
                valueW += 2 * (triW + triGap) + chipPad * 2;
                if (MadVrDefs()[std::clamp(defIndex, 0, MadVrSettingCount() - 1)].kind == MvKind::Int) {
                    int stepW = 0; // numbers also show the step size while editing
                    for (int st : kMadVrSteps) {
                        stepW = std::max(stepW, TextWidth(mdc, fRow, MadVrStepText(defIndex, st)));
                    }
                    valueW += stepW + 2 * (triW + triGap) + chipPad * 2 + pad;
                }
                const int rowW = TextWidth(mdc, fRow, rr.text) + pad * 3 + valueW + (rr.data2 >= 0 || rr.toggle >= 0 ? switchW : 0) + iconW;
                need = std::max(need, rowW);
            }
            DeleteDC(mdc);
            if (need > 0) {
                panelW = std::clamp(need + pad * 4 + unit, outW * 28 / 100, panelW);
            }
        }
    }
    // Mini view after an Up / Down: the settings above and below show for a moment (dimmed, smaller),
    // the strip growing to fit them; they fold away after 2 s or when the row is made active. Eased,
    // as fast as the Animations option (Off: at once); redraws only while it moves.
    // Two each side, the outer ones smaller and fainter; after a move they all roll one place, the
    // strip's row with them (m_fCarouselSlide eases back to 0).
    int carH = 0, focusDy = 0;
    float carE = 0.0f, carSlide = 0.0f;
    const int carH1 = rowH * 78 / 100, carH2 = rowH * 60 / 100;
    // slots -3 .. 3 (0 = the strip's row): top relative to that row's top, height, how strongly drawn
    const float carTop[7] = { -static_cast<float>(carH1 + 2 * carH2), -static_cast<float>(carH1 + carH2), -static_cast<float>(carH1), 0.0f,
                              static_cast<float>(rowH), static_cast<float>(rowH + carH1), static_cast<float>(rowH + carH1 + carH2) };
    const float carHt[7] = { static_cast<float>(carH2), static_cast<float>(carH2), static_cast<float>(carH1), static_cast<float>(rowH),
                             static_cast<float>(carH1), static_cast<float>(carH2), static_cast<float>(carH2) };
    const float carAlpha[7] = { 0.0f, 0.34f, 0.62f, 0.85f, 0.62f, 0.34f, 0.0f };
    auto carAt = [](const float* t, float f) {
        f = std::clamp(f, -3.0f, 3.0f) + 3.0f;
        const int k = std::min(5, static_cast<int>(f));
        return t[k] + (t[k + 1] - t[k]) * (f - k);
    };
    if (compact) {
        const ULONGLONG now = GetTickCount64();
        const float target = CarouselWanted(now) ? 1.0f : 0.0f;
        const float anim = CTvMode::AnimScale();
        if (anim <= 0.0f) {
            m_fCarousel = target;
        } else if (m_fCarousel != target) {
            const float ms = static_cast<float>(std::min<ULONGLONG>(now - m_nCarouselStepAt, 50)); // no jump after idle
            const float step = ms / (200.0f * anim);
            m_fCarousel = target > m_fCarousel ? std::min(target, m_fCarousel + step) : std::max(target, m_fCarousel - step);
            if (m_fCarousel != target) {
                m_bDirty = true; // next frame
            }
        }
        // the roll after a move: eases out (exponentially) back to rest
        if (m_fCarouselSlide != 0.0f) {
            const float ms = static_cast<float>(std::min<ULONGLONG>(now - m_nCarouselStepAt, 50));
            m_fCarouselSlide = anim <= 0.0f ? 0.0f : m_fCarouselSlide * std::exp(-ms / (55.0f * anim));
            if (std::abs(m_fCarouselSlide) < 0.01f) {
                m_fCarouselSlide = 0.0f;
            } else {
                m_bDirty = true; // next frame
            }
        }
        m_nCarouselStepAt = now;
        carE = m_fCarousel * m_fCarousel * (3.0f - 2.0f * m_fCarousel); // smoothstep
        if (carE > 0.0f) {
            carH = static_cast<int>(std::lround(carE * (carH1 + carH2)));
            carSlide = m_fCarouselSlide;
            focusDy = static_cast<int>(std::lround(carE * carAt(carTop, carSlide)));
        }
    }
    // a madVR number being changed: its highlight reaches a little into the gap below, with the slider in it
    const int sliderIndex = SliderKey();
    const int sliderExt = (sliderIndex >= 0 && sliderIndex == m_nSliderShown) ? static_cast<int>(std::lround(SliderDrop(rowH) * m_fSliderShow)) : 0;
    int listH = visible * rowH + 2 * carH + (compact ? sliderExt : 0);
    // Display modes: the tags (StepModeTags), and the list's height easing to the number of lines. It
    // shrinks once the removed tags on the lines that go are gone.
    const bool modeTags = m_page == Page::MadVR && m_nMadVrSub == MvModes;
    int tagLine0 = 0; // the first tag line: right below the last heading
    if (modeTags) {
        StepModeTags();
        for (const Row& rr : m_rows) {
            if (rr.kind == RowKind::Heading) {
                tagLine0 = rr.line + 1;
            }
        }
        int lines = visible;
        for (const TagAnim& a : m_tagAnims) {
            lines = std::max(lines, std::min(tagLine0 + a.line + 1 - first, MaxRows()));
        }
        const float target = static_cast<float>(lines * rowH);
        if (!m_bTagsReady || m_nTagFontH != fontH) {
            m_fTagListH = target;
            for (TagAnim& a : m_tagAnims) {
                a.placed = false;
            }
        }
        m_fTagListH += (target - m_fTagListH) * m_fTagStep;
        if (std::abs(target - m_fTagListH) < 1.0f) {
            m_fTagListH = target;
        } else {
            m_bTagsMoving = true;
        }
        listH = static_cast<int>(std::lround(m_fTagListH));
        m_nTagFontH = fontH;
        m_bTagsReady = true;
    }
    // TV options pages: one line explaining the focused option, between the list and the key hints
    const bool hasHelp = PageHasHelp() && !compact;
    const int helpH = hasHelp ? unit * 8 / 10 : 0;
    // Same page, new size (rows appear or go, e.g. madVR's HDR mode switched; wider values): the panel eases to its
    // new height and width (~150 ms at Normal speed) instead of jumping; another page, the mini view or Animations
    // Off: at once. Rows not in the growing list yet are covered by the footer band below (as while gliding).
    {
        const bool samePage = m_page == m_easePage && PageKey() == m_nEaseSub && !compact && IsBandPage(m_page) && !modeTags;
        const float anim = CTvMode::AnimScale();
        const ULONGLONG nowEase = GetTickCount64();
        if (!samePage || anim <= 0.0f || m_fShownListH < 0.0f) {
            m_fShownListH = static_cast<float>(listH);
            m_fShownPanelW = static_cast<float>(panelW);
            m_bPanelEasing = false;
        } else {
            // a resize starting after the panel stood still: one frame's step, not the whole idle time's
            const float ms = m_bPanelEasing ? static_cast<float>(std::min<ULONGLONG>(nowEase - m_nPanelEaseAt, 50)) : 16.0f;
            const float step = 1.0f - std::exp(-ms / (30.0f * anim));
            auto ease = [&](float& v, int to) {
                v += (to - v) * step;
                if (std::abs(to - v) < 1.0f) {
                    v = static_cast<float>(to);
                } else {
                    m_bDirty = true; // next frame
                }
            };
            m_bPanelEasing = false;
            ease(m_fShownListH, listH);
            ease(m_fShownPanelW, panelW);
            m_bPanelEasing = m_fShownListH != static_cast<float>(listH) || m_fShownPanelW != static_cast<float>(panelW);
        }
        m_nPanelEaseAt = nowEase;
        m_easePage = m_page;
        m_nEaseSub = PageKey();
        listH = static_cast<int>(std::lround(m_fShownListH));
        panelW = static_cast<int>(std::lround(m_fShownPanelW));
    }
    const int panelH = pad + titleH + listH + helpH + hintH + pad;
    // the help and hint lines change with the focus: they crossfade along with the two rows
    // (kept inside the rounded corners: blending the full width would paint them square)
    const RECT rFooter = { pad, pad + titleH + listH, panelW - pad, panelH - pad };

    // Hit areas for the mouse (output coordinates)
    const int panelX = (outW - panelW) / 2;
    // Subtitle options sits near the top, out of the way of the sample subtitle at the bottom
    // Settings pages: centred in the band between 5 % from the top and 2 % above the control bar
    const bool settingsBand = IsBandPage(m_page);
    int bandTop = 0, bandBottom = outH;
    if (settingsBand) {
        SettingsBand(outH, bandTop, bandBottom);
    }
    const int panelY = OnSubStylePage() || OnThumbPage() ? outH * 4 / 100 // (room for what is shown below)
                       : compact                  ? outH * 3 / 100
                       : settingsBand             ? bandTop + std::max(0, (bandBottom - bandTop - panelH) / 2)
                                                  : (outH - panelH) / 2;
    m_elemRect = { panelX, panelY, panelX + panelW, panelY + panelH };
    m_hitRowsTop = panelY + pad + titleH;
    m_hitRowH = rowH;
    m_hitRowsLeft = panelX + pad;
    m_hitRowsRight = panelX + panelW - pad;
    m_hitRowsVisible = visible;
    m_hitRowRect.assign(count, RECT {});
    m_hitValueLeft.assign(count, -1);
    m_hitValueRightRow.assign(count, -1);
    m_hitArrowW = 0;
    // Where a row sits (panel coordinates); empty when its line is scrolled out of view
    const int colGap = pad * 2;
    const int colW = (panelW - pad * 2 - colGap * (cols - 1)) / cols;
    auto rowRect = [&](int i) -> RECT {
        const Row& rr = m_rows[i];
        const int v = rr.line - first;
        if (v < 0 || v >= visible + (offPx > 0 ? 1 : 0) || (compact && i != m_nFocus)) {
            return RECT {};
        }
        const int x = pad + (compact ? 0 : rr.col) * (colW + colGap);
        const int y = pad + titleH + carH + v * rowH - offPx + (compact && i == m_nFocus ? focusDy : 0); // carH: mini view neighbours above
        return { x, y, x + colW, y + rowH };
    };
    const int listTop = pad + titleH, listBottom = pad + titleH + listH;
    for (int i = 0; i < count; i++) {
        const RECT rr = rowRect(i);
        if (!IsRectEmpty(&rr)) {
            // mouse: only the part inside the list area (a gliding row may stick out)
            m_hitRowRect[i] = { panelX + rr.left, panelY + std::max<int>(rr.top, listTop), panelX + rr.right,
                                panelY + std::min<int>(rr.bottom, listBottom) };
            if (m_hitRowRect[i].bottom <= m_hitRowRect[i].top) {
                m_hitRowRect[i] = RECT {};
            }
        }
    }
    m_hitButtons.clear();
    m_hitSeekX1 = m_hitSeekX0 = 0;

    PerfMark("layout");
    // Focus crossfade: when the focus moved on the same picture (same page, scroll, size), keep
    // a copy of the picture before the move; the page is then drawn once with the new highlight
    // and the two rows blend in small overlays (StepXfade) instead of redrawing the whole page.
    bool fadeRunning = false;
    int fadePrev = -1;
    m_rowFade.Progress(m_nFocus, fadeRunning, fadePrev);
    const bool samePicture = g_content[SlotPanel] && g_content[SlotPanel]->Width() == panelW &&
                             g_content[SlotPanel]->Height() == panelH && m_lastPanelPage == m_page && m_lastPanelScroll == m_nScroll && offPx == 0 && !m_bScrollGlide &&
                             m_lastPanelSub == m_nMadVrSub && m_lastPanelRows == count && m_lastPanelCompact == compact;
    if (fadeRunning && fadePrev >= 0 && m_rowFade.start != m_xf.start) {
        CancelXfade();
        const RECT ra = rowRect(fadePrev), rb = rowRect(m_nFocus);
        if (samePicture && !IsRectEmpty(&ra) && !IsRectEmpty(&rb) && m_fFade >= 1.0f) {
            CDibCanvas& keep = Content(SlotXfade, panelW, panelH);
            if (keep.IsValid()) {
                CopyCanvas(*g_content[SlotPanel], keep);
                m_xf.active = true;
                m_xf.start = m_rowFade.start;
                // one overlay when the rows touch in the same column, else one each
                if (ra.left == rb.left && (ra.bottom == rb.top || rb.bottom == ra.top)) {
                    m_xf.count = 1;
                    m_xf.rect[0] = { ra.left, std::min(ra.top, rb.top), ra.right, std::max(ra.bottom, rb.bottom) };
                } else {
                    m_xf.count = 2;
                    m_xf.rect[0] = ra;
                    m_xf.rect[1] = rb;
                }
                if (helpH > 0 || hintH > 0) {
                    m_xf.rect[m_xf.count++] = rFooter;
                }
            }
        }
    } else if (m_xf.active && !samePicture) {
        CancelXfade();
    }
    // madVR: the picked part changed (another part, another row, a row picked fresh or left): its chip's width
    // animates (PartPick / RowActive, drawn every tick until done). A new submenu starts without one.
    if (m_page == Page::MadVR) {
        const int curRow = m_nMadVrPart >= 0 ? m_nFocus : -1;
        const int curPart = m_nMadVrPart >= 0 ? m_nMadVrPart : -1;
        const ULONGLONG nowPart = GetTickCount64();
        if (m_nMadVrSub != m_nPartAnimSub) {
            m_nPartAnimPrev = m_nPartAnimPrevRow = -1;
            m_nPartAnimStart = 0;
        } else if (curRow != m_nPartAnimRow || curPart != m_nPartAnimCur) {
            m_nPartAnimPrevRow = m_nPartAnimRow;
            m_nPartAnimPrev = m_nPartAnimCur;
            m_nPartAnimStart = PartAnimMs() > 0 ? nowPart : 0;
        } else if (m_nPartAnimStart != 0 && nowPart - m_nPartAnimStart >= PartAnimMs()) {
            m_nPartAnimPrev = m_nPartAnimPrevRow = -1;
            m_nPartAnimStart = 0;
        }
        m_nPartAnimRow = curRow;
        m_nPartAnimCur = curPart;
        m_nPartAnimSub = m_nMadVrSub;
    } else {
        m_nPartAnimPrev = m_nPartAnimPrevRow = m_nPartAnimCur = m_nPartAnimRow = m_nPartAnimSub = -1;
        m_nPartAnimStart = 0;
    }
    m_lastPanelPage = m_page;
    m_lastPanelScroll = m_nScroll;
    m_lastPanelSub = m_nMadVrSub;
    m_lastPanelRows = count;
    m_lastPanelCompact = compact;
    // Mini view on: the strip glides up from where its row was in the list
    if (m_morphFromRow != INT_MIN) {
        m_morphDy = compact ? m_morphFromRow - (panelY + pad) : 0;
        m_fMorph = m_morphDy != 0 ? 0.0f : 1.0f;
        m_morphFromRow = INT_MIN;
    }

    CDibCanvas& canvas = Content(SlotPanel, panelW, panelH);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);

    RECT all = { 0, 0, panelW, panelH };
    FillSolid(hdc, all, kPanelColor);

    HFONT fontTitle = MakeFont(fontH, FW_SEMIBOLD);
    HFONT fontRow = MakeFont(fontH, FW_NORMAL);
    HFONT fontDetail = MakeFont(detailH, FW_NORMAL);
    HFONT fontHint = MakeFont(fontH * 6 / 10, FW_NORMAL);
    HFONT fontMdl = MakeFont(fontH, FW_NORMAL, L"Segoe MDL2 Assets");
    HGDIOBJ oldFont = SelectObject(hdc, fontTitle);
    m_hitMadVrParts.clear();
    m_hitTags.clear();
    m_hitSlider = {};
    if (SliderKey() < 0) {
        m_nSliderShown = -1; // no slider now: the next one fades in
    }

    // Title, with a marker when rows are hidden above
    LPCWSTR title = m_page == Page::Choices ? static_cast<LPCWSTR>(m_choiceRow.text)
                    : TvText(m_page == Page::Main ? L"Settings"
                    : m_page == Page::Options ? L"TV options"
                    : m_page == Page::OptionsSection ? kOptionSections[std::clamp(m_nSection, 0, static_cast<int>(_countof(kOptionSections)) - 1)].heading
                    : m_page == Page::SubStyle ? L"Subtitle options"
                    : m_page == Page::SubTexture ? L"Maximum texture resolution"
                    : m_page == Page::MenuShape ? L"Menu shape"
                    : m_page == Page::MadVR ? MadVrSubTitle(m_nMadVrSub)
                    : m_page == Page::Profiles ? (m_profileView == ProfileView::NewGroup ? L"Create profile group: which pages?" : m_profileView == ProfileView::Name ? (m_bProfileRename ? L"Profile name" : L"Name of the new profile")
                                                  : m_profileView != ProfileView::Typing ? L"madVR  Profiles"
                                                  : m_typeFor == TypeFor::NewName ? L"Name of the new profile"
                                                  : m_typeFor == TypeFor::ProfileName ? L"Profile name"
                                                  : m_typeFor == TypeFor::GroupName ? L"Profile group name"
                                                  : m_typeFor == TypeFor::RunOn ? L"Command line to execute when this profile is activated"
                                                                                : L"Command line to execute when this profile is deactivated")
                    : m_page == Page::Lav ? (m_nLavPage == 1 ? L"LAV Video decoder" : L"LAV Audio decoder")
                    : m_page == Page::Video ? L"Video"
                    : m_page == Page::Advanced ? L"Advanced (mouse)"
                    : m_page == Page::Backup ? L"Backup and restore"
                    : m_page == Page::About ? L"About"
                    : m_page == Page::Updates ? L"Updates"
                    : m_page == Page::UpdateNotes ? L"What's new"
                    : m_page == Page::BackupFiles ? L"Restore from a backup"
                    : m_page == Page::BackupRestore ? L"Restore"
                    : m_page == Page::Chapters ? L"Chapters"
                    : m_page == Page::Playlists ? L"Blu-ray playlists"
                    : m_page == Page::Quit ? L"Power menu"
                    : m_page == Page::BarAdd ? L"Add to the bar"
                    : m_page == Page::KeyAdd ? L"Add a shortcut"
                    : m_page == Page::Audio ? L"Audio" : L"Subtitles");
    RECT rTitle = { pad * 2, pad, panelW - pad * 2, pad + titleH };
    CStringW shown = TvShown(title);
    if (!compact) {
        if (m_page == Page::Profiles && (m_profileView == ProfileView::Group || m_profileView == ProfileView::Profile)) {
            shown = m_profileGroup.name;
            if (m_profileView == ProfileView::Profile) {
                shown += L"  " + CStringW(kMidDot) + L"  " + m_strProfile;
            }
        }
        if (m_page == Page::MadVR && m_nMadVrSub != MvRoot) {
            // a page in a madVR profile group: the profile these values belong to (madVR's active one)
            CStringW profile;
            for (int i = 0; i < MadVrSettingCount() && profile.IsEmpty(); i++) {
                const MadVrSettingDef& d = MadVrDefs()[i];
                if (d.sub == m_nMadVrSub && d.kind != MvKind::Heading && (!d.device || !m_strMadVrDevice.IsEmpty())) {
                    MadVrEditPath(d.device ? m_strMadVrDevice + L"\\" + d.id : CStringW(d.id), &profile);
                }
            }
            if (!profile.IsEmpty()) {
                shown += L"  " + CStringW(kMidDot) + L"  " + profile;
            }
        }
        RawText raw(true);
        DrawLine(hdc, fontTitle, kDimTextColor, shown, rTitle, DT_LEFT);
    }
    if (m_nScroll > 0 && !compact) {
        DrawLine(hdc, fontHint, kDimTextColor, kTriUp, rTitle, DT_RIGHT);
    }

    // Focus highlight (the move itself crossfades in overlays, see above)
    {
        auto highlight = [&](int row, float amount) {
            if (row >= 0 && row < count && m_rows[row].kind != RowKind::MadVrModeTags && m_rows[row].kind != RowKind::TypeKeys) { // tags and keys light up on their own
                RECT rHi = rowRect(row);
                if (!IsRectEmpty(&rHi)) {
                    rHi.bottom += row == m_nFocus ? sliderExt : 0;
                    // rounded corners (anti-aliased)
                    const float l = static_cast<float>(rHi.left), t = static_cast<float>(rHi.top);
                    const float rr = static_cast<float>(rHi.right), b = static_cast<float>(rHi.bottom);
                    canvas.FillRoundPolyAA({ { l, t }, { rr, t }, { rr, b }, { l, b } }, std::min(rowH * 0.22f, pad * 0.9f),
                                           Mix(kPanelColor, kFocusColor, amount));
                }
            }
        };
        highlight(m_nFocus, 1.0f);
    }

    // Value arrows under the mouse: crossfade like the focus highlight
    int arrowPrev = 0;
    float arrowT = 1.0f;
    {
        bool running = false;
        arrowT = m_rowArrowFade.Progress(m_nRowArrowHover, running, arrowPrev);
        if (running) {
            m_bDirty = true;
        }
    }

    // An on / off switch (a pill with a knob, right + filled = on) whose right end is at xr; returns
    // its left end. Just flipped (animKey), the knob slides over and the colours blend.
    auto drawSwitch = [&](float xr, float cy, bool on, bool focused, bool faded, int animKey) -> float {
        const float h = fontH * 0.95f, w = h * 1.8f, xl = xr - w;
        const COLORREF rowBg = focused ? kFocusColor : kPanelColor;
        float amount = on ? 1.0f : 0.0f; // 0 = off look, 1 = on look
        if (m_nToggleAnimKey == animKey && CTvMode::AnimScale() > 0.0f) {
            const float t = std::clamp(static_cast<float>(GetTickCount64() - m_nToggleAnimStart) / (160.0f * CTvMode::AnimScale()), 0.0f, 1.0f);
            const float e = 1.0f - (1.0f - t) * (1.0f - t); // ease out
            amount = on ? e : 1.0f - e;
            if (t < 1.0f) {
                m_bDirty = true; // next frame
            } else {
                m_nToggleAnimKey = -1;
            }
        }
        const COLORREF trackOn = focused ? kTextColor : kFocusColor, trackOff = Mix(rowBg, kTextColor, focused ? 0.3f : 0.22f);
        const COLORREF knobOn = focused ? kFocusColor : kTextColor, knobOff = Mix(kTextColor, rowBg, 0.1f);
        COLORREF track = Mix(trackOff, trackOn, amount);
        COLORREF knob = Mix(knobOff, knobOn, amount);
        if (faded) {
            track = Mix(track, rowBg, 0.6f);
            knob = Mix(knob, rowBg, 0.6f);
        }
        canvas.FillCircleAA(xl + h / 2, cy, h / 2, track);
        canvas.FillCircleAA(xr - h / 2, cy, h / 2, track);
        RECT rMid = { static_cast<LONG>(xl + h / 2), static_cast<LONG>(cy - h / 2 + 0.5f), static_cast<LONG>(xr - h / 2),
                      static_cast<LONG>(cy + h / 2 + 0.5f) };
        FillSolid(hdc, rMid, track);
        canvas.FillCircleAA(xl + h / 2 + (w - h) * amount, cy, h / 2 - std::max(2.0f, h * 0.12f), knob);
        return xl;
    };

    // Rows
    m_hitTypeKeys.clear();
    for (int i = 0; i < count; i++) {
        const RECT r = rowRect(i);
        if (IsRectEmpty(&r)) {
            continue; // scrolled out of view
        }
        const Row& row = m_rows[i];
        const bool focused = (i == m_nFocus);
        const RawText raw(row.kind == RowKind::AudioTrack || row.kind == RowKind::SubtitleTrack || row.kind == RowKind::ChapterRow || row.kind == RowKind::PlaylistRow ||
                          row.kind == RowKind::BackupFile);

        if (row.kind == RowKind::Heading) {
            // Section heading: accent-coloured, sitting low in its row, with a thin rule after it
            if (!row.text.IsEmpty()) {
                RECT rHead = { r.left + pad / 2, r.top + rowH / 4, r.right - pad, r.bottom };
                DrawLine(hdc, fontHint, Mix(kDimTextColor, kFocusColor, 0.6f), row.text, rHead, DT_LEFT);
                const int lineX = rHead.left + TextWidth(hdc, fontHint, row.text) + pad;
                const int lineY = (rHead.top + rHead.bottom) / 2;
                if (lineX < rHead.right) {
                    RECT rLine = { lineX, lineY, rHead.right, lineY + std::max(1, unit / 40) };
                    FillSolid(hdc, rLine, Mix(kPanelColor, kDimTextColor, 0.3f));
                }
            }
            continue;
        }

        if (row.kind == RowKind::BarItemRow && row.data2 == 1) {
            // A bar separator in the buttons list: drawn as what it is, a line, between the name
            // ("Separator", dim) and its value ("< remove >", or "Moving ...")
            const COLORREF dim = focused ? kFocusDimTextColor : kDimTextColor;
            const int textLeft = r.left + pad;
            RECT rName = { textLeft, r.top, r.right - pad, r.bottom };
            DrawLine(hdc, fontRow, dim, row.text, rName, DT_LEFT);
            const int nameW = TextWidth(hdc, fontRow, row.text);
            const int valueW = TextWidth(hdc, fontRow, row.value);
            RECT rValue = { r.right - pad - valueW, r.top, r.right - pad, r.bottom };
            DrawLine(hdc, fontRow, dim, row.value, rValue, DT_RIGHT);
            const int x0 = textLeft + nameW + pad, x1 = rValue.left - pad;
            if (x1 > x0) {
                const int lineH = std::max(2, unit / 24);
                const int cy = (r.top + r.bottom) / 2;
                RECT rLine = { x0, cy - lineH / 2, x1, cy - lineH / 2 + lineH };
                FillSolid(hdc, rLine, focused ? Mix(kFocusColor, kTextColor, 0.6f) : Mix(kPanelColor, kTextColor, 0.35f));
            }
            continue;
        }

        if (row.kind == RowKind::MadVrModeTags) {
            continue; // drawn below, all lines together
        }

        if (row.kind == RowKind::TypeKeys) {
            const RawText typed(row.data < 0 || row.data < kTypeActions);
            const auto box = [&](const RECT& b, COLORREF fill) {
                const float l = static_cast<float>(b.left), t = static_cast<float>(b.top), rr = static_cast<float>(b.right), bt = static_cast<float>(b.bottom);
                canvas.FillRoundPolyAA({ { l, t }, { rr, t }, { rr, bt }, { l, bt } }, rowH * 0.16f, fill);
            };
            const int gap = std::max(2, rowH / 14);
            if (row.data < 0) { // the text so far with a caret; of a long one the end
                const RECT b = { r.left + gap, r.top + gap, r.right - gap, r.bottom - gap };
                box(b, Mix(kPanelColor, kTextColor, 0.10f));
                CStringW shown = m_strTyped + L"\x258F";
                while (shown.GetLength() > 2 && TextWidth(hdc, fontRow, L"\x2026" + shown) > b.right - b.left - pad * 2) {
                    shown.Delete(0);
                }
                if (shown.GetLength() < m_strTyped.GetLength() + 1) {
                    shown = L"\x2026" + shown;
                }
                RECT rText = { b.left + pad, b.top, b.right - pad, b.bottom };
                DrawLine(hdc, fontRow, kTextColor, shown, rText, DT_LEFT);
                continue;
            }
            const auto keys = TypeLine(row.data);
            const bool usable = TypeProblem().IsEmpty();
            for (int k = 0; k < static_cast<int>(keys.size()); k++) {
                const int n = static_cast<int>(keys.size());
                const RECT b = { r.left + (r.right - r.left) * k / n + gap, r.top + gap, r.left + (r.right - r.left) * (k + 1) / n - gap, r.bottom - gap };
                const bool picked = focused && k == m_nTypeCol, on = row.data == kTypeActions && k == 0 && m_bTypeUpper;
                box(b, picked ? kFocusColor : Mix(kPanelColor, on ? kFocusColor : kTextColor, on ? 0.45f : 0.10f));
                const bool off = row.data == kTypeActions && k == n - 1 && !usable;
                DrawLine(hdc, fontRow, off ? Mix(kTextColor, picked ? kFocusColor : kPanelColor, 0.6f) : kTextColor, keys[k], b, DT_CENTER);
                m_hitTypeKeys.push_back({ RECT { panelX + b.left, panelY + b.top, panelX + b.right, panelY + b.bottom }, row.data * 100 + k });
            }
            continue;
        }

        if (m_page == Page::MadVR && row.kind == RowKind::MadVrSetting && row.toggle < 0) { // plain on / off: the switch below
            // Label on the left; on the right the row's parts: on / off, value, and while editing
            // the mini-view icon. The picked part (editing) sits on a see-through rounded chip with
            // small down / up triangles either side. Rows (or values) that only apply while some
            // option is on are shown faded back while it's off.
            const bool editing = focused && m_nMadVrPart >= 0;
            const auto pickable = MadVrParts(i);
            auto parts = pickable;
            if (row.data2 >= 0 && !row.prefix.IsEmpty() && row.prefix != L"On" && !row.value.IsEmpty() && !row.faded) {
                parts.insert(parts.end() - 1, MvPartValue); // off: its value still shows left of the switch, faded back (not pickable)
            }
            const COLORREF rowBg = focused ? kFocusColor : kPanelColor;
            auto fadeBack = [&](COLORREF c, bool faded) { return faded ? Mix(c, rowBg, 0.75f) : c; };
            // how active the row is (0..1): its step size and mini-view icon open / close width-wise with it
            const float active = RowActive(i);
            int x = r.right - pad;
            const int chipPad = pad / 2;
            const int triGap = pad * 3 / 4; // room between the arrows and the value
            // An on / off + value row: its on / off is a switch between the value and the mini-view
            // icon ("0.6  [switch]"); OK while editing or a click flips it
            const bool paired = row.data2 >= 0 && !row.prefix.IsEmpty();
            bool switchDrawn = !paired;
            auto drawRowSwitch = [&]() {
                const float cy = (r.top + r.bottom) / 2.0f;
                const float h = fontH * 0.95f;
                if (const float pick = PartPick(i, MvPartToggle); pick > 0.0f) {
                    // the picked part: the same see-through chip as a picked value, behind the switch (fades with the pick)
                    const float l = x - h * 1.8f - chipPad, rgt = static_cast<float>(x + chipPad);
                    const float t = static_cast<float>(r.top + rowH / 8), b = static_cast<float>(r.bottom - rowH / 8 + 1);
                    canvas.FillRoundPolyAA({ { l, t }, { rgt, t }, { rgt, b }, { l, b } }, (b - t) * 0.35f, Mix(rowBg, Mix(rowBg, kPanelColor, 0.3f), pick));
                }
                const float xl = drawSwitch(static_cast<float>(x), cy, row.prefix == L"On", focused, row.faded, ToggleKey(row));
                m_hitMadVrParts.push_back({ RECT { panelX + static_cast<LONG>(xl) - pad / 2, panelY + static_cast<LONG>(cy - h),
                                                   panelX + x + pad / 2, panelY + static_cast<LONG>(cy + h) }, kHitSwitchBase + i });
                x = static_cast<int>(xl) - pad;
                switchDrawn = true;
            };
            for (int k = static_cast<int>(parts.size()) - 1; k >= 0; k--) {
                const int part = parts[k];
                const bool extra = (part == MvPartMini || part == MvPartStep);
                if (extra && active <= 0.0f) {
                    continue; // the step size and the mini-view icon only while the row is active (or opening / closing)
                }
                const float open = extra ? active : 1.0f; // their width while the row opens / closes
                if (!switchDrawn && part != MvPartMini && part != MvPartStep) {
                    drawRowSwitch(); // rightmost: the value, step size and mini-view icon to its left
                }
                if (part == MvPartToggle) {
                    continue; // the switch itself (drawn just above)
                }
                const bool icon = (part == MvPartMini);
                const int valueIndex = row.data2 >= 0 ? row.data2 : row.data;
                HFONT f = icon ? fontMdl : fontRow;
                const CStringW s = icon                 ? CStringW(m_bMadVrCompact ? kIconExpand : kIconMini)
                                   : part == MvPartStep ? MadVrStepText(valueIndex, MadVrStepFor(valueIndex))
                                   : part == 0          ? row.prefix
                                                        : row.value;
                // How picked this part is (0..1): 1 for the picked part; when another part / row is picked, or the
                // row is picked fresh or left, the old one goes 1 -> 0 and the new one 0 -> 1 (PartPick): the chip
                // and its room widen / narrow
                const float pick = PartPick(i, part);
                const bool picked = pick > 0.0f;
                // picked: room for the Left / Right arrows (drawn while it's being changed, OK on it), as wide as the
                // widest value, so nothing moves when changing starts or the value changes
                const bool reserve = picked && !icon;
                const bool arrows = reserve && part == m_nMadVrPart && pick >= 1.0f && MadVrAdjusting();
                const bool faded = row.faded || (part == 1 && row.data2 >= 0 && row.prefix != L"On");
                const int triW = reserve ? TextWidth(hdc, fontHint, kTriLeft) : 0;
                const int plainW = TextWidth(hdc, f, s);
                int textW = plainW;
                if (reserve) {
                    // as wide as the widest value this setting can show (the value is centred)
                    if (part == MvPartStep) {
                        for (int st : kMadVrSteps) {
                            textW = std::max(textW, TextWidth(hdc, f, MadVrStepText(valueIndex, st)));
                        }
                    } else {
                        const int defIndex = (part == MvPartValue && row.data2 >= 0) ? row.data2 : row.data;
                        for (const CStringW& t : MadVrAllValueTexts(MadVrDefs()[std::clamp(defIndex, 0, MadVrSettingCount() - 1)])) {
                            textW = std::max(textW, TextWidth(hdc, f, t));
                        }
                    }
                }
                const int fullW = textW + (reserve ? 2 * (triW + triGap) : 0);
                const int w = static_cast<int>(std::lround(plainW * open + (fullW - plainW) * pick)); // widens as it's picked
                const int sidePad = static_cast<int>(std::lround(chipPad * open));
                RECT rc = { x - w - sidePad * 2, r.top + rowH / 8, x, r.bottom - rowH / 8 };
                if (picked) {
                    // 70 % see-through panel colour over the highlight, rounded (anti-aliased); fades in / out with the pick
                    const float rad = (rc.bottom - rc.top) * 0.35f;
                    canvas.FillRoundPolyAA({ { static_cast<float>(rc.left), static_cast<float>(rc.top) },
                                             { static_cast<float>(rc.right + 1), static_cast<float>(rc.top) },
                                             { static_cast<float>(rc.right + 1), static_cast<float>(rc.bottom + 1) },
                                             { static_cast<float>(rc.left), static_cast<float>(rc.bottom + 1) } },
                                           rad, Mix(rowBg, Mix(rowBg, kPanelColor, 0.3f), pick));
                }
                // opening / closing: the text fades faster than the room it gets, and isn't drawn while nearly shut (no overlap)
                const COLORREF c = Mix(rowBg, fadeBack(Mix(focused ? kFocusDimTextColor : kDimTextColor, kTextColor, pick), faded), open * open);
                const bool drawText = open >= 0.35f;
                if (reserve) {
                    const int inset = chipPad + static_cast<int>(std::lround((triW + triGap) * pick));
                    RECT rDown = { rc.left + chipPad, rc.top, rc.left + chipPad + triW, rc.bottom };
                    RECT rUp = { rc.right - chipPad - triW, rc.top, rc.right - chipPad, rc.bottom };
                    RECT rText = { rc.left + inset, rc.top, rc.right - inset, rc.bottom };
                    if (rText.right - rText.left < plainW + 2) { // mid-glide rounding: never cut the text short
                        const int mid = (rText.left + rText.right) / 2;
                        rText.left = mid - (plainW + 2) / 2 - 1;
                        rText.right = rText.left + plainW + 4;
                    }
                    if (drawText) {
                        DrawLine(hdc, f, c, s, rText, DT_CENTER);
                    }
                    if (arrows) {
                        // under the mouse its end of the chip lights up (fades in and out)
                        auto light = [&](int id, float l, float rgt) {
                            const float amount = id == m_nRowArrowHover ? arrowT : id == arrowPrev ? 1.0f - arrowT : 0.0f;
                            if (amount > 0.0f) {
                                const float top = rc.top + 3.0f, bot = rc.bottom - 2.0f;
                                canvas.FillRoundPolyAA({ { l, top }, { rgt, top }, { rgt, bot }, { l, bot } }, (bot - top) * 0.3f,
                                                       Mix(Mix(rowBg, kPanelColor, 0.3f), kTextColor, 0.3f * amount));
                            }
                        };
                        light((i + 1) * 2, rc.left + 3.0f, rText.left - triGap / 3.0f);
                        light((i + 1) * 2 + 1, rText.right + triGap / 3.0f, rc.right - 2.0f);
                        DrawLine(hdc, fontHint, c, kTriLeft, rDown, DT_CENTER);
                        DrawLine(hdc, fontHint, c, kTriRight, rUp, DT_CENTER);
                        // mouse: the triangles change the value (a bit wider than drawn), tested first
                        m_hitMadVrParts.insert(m_hitMadVrParts.begin(),
                                               { { RECT { panelX + rc.left, panelY + rc.top, panelX + rText.left, panelY + rc.bottom }, kHitTriDown },
                                                 { RECT { panelX + rText.right, panelY + rc.top, panelX + rc.right, panelY + rc.bottom }, kHitTriUp } });
                    }
                } else {
                    RECT rText = rc;
                    if (rText.right - rText.left < plainW + 2) { // opening / closing: the text fades, it isn't cut
                        const int mid = (rText.left + rText.right) / 2;
                        rText.left = mid - (plainW + 2) / 2 - 1;
                        rText.right = rText.left + plainW + 4;
                    }
                    if (drawText) {
                        DrawLine(hdc, f, c, s, rText, DT_CENTER);
                    }
                }
                if (editing && std::find(pickable.begin(), pickable.end(), part) != pickable.end()) {
                    m_hitMadVrParts.push_back({ RECT { panelX + rc.left, panelY + rc.top, panelX + rc.right, panelY + rc.bottom }, part });
                } else if (!editing && part == MvPartValue && std::find(pickable.begin(), pickable.end(), part) != pickable.end()) {
                    // mouse: a click on the value of a row that isn't active goes straight to changing it
                    m_hitMadVrParts.push_back({ RECT { panelX + rc.left, panelY + rc.top, panelX + rc.right, panelY + rc.bottom }, kHitValueBase + i });
                }
                x = rc.left - static_cast<int>(std::lround(pad * open));
            }
            if (!switchDrawn) {
                drawRowSwitch(); // off (no value shown): just the switch
            }
            RECT rLabel = { r.left + pad, r.top, std::max<int>(r.left + pad, x - pad), r.bottom };
            DrawLine(hdc, fontRow, fadeBack(kTextColor, row.faded), row.text, rLabel, DT_LEFT);
            if (editing) {
                DrawSlider(r, rowBg, pad, panelX, panelY);
            }
            continue;
        }

        RECT rCheck = { r.left + pad / 2, r.top, r.left + pad / 2 + checkW, r.bottom };
        if (row.checked) {
            DrawLine(hdc, fontRow, kTextColor, kCheck, rCheck, DT_CENTER);
        }

        int textLeft = r.left + pad + checkW;
        COLORREF textColor = (row.kind == RowKind::Info && !focused) ? kDimTextColor : kTextColor;
        if (row.faded) {
            textColor = Mix(textColor, focused ? kFocusColor : kPanelColor, 0.6f); // only matters while another option is on
        }
        if (!row.icon.IsEmpty()) {
            // Settings page: an icon in front of the text
            const int iconW = unit * 9 / 10;
            RECT rIcon = { textLeft, r.top, textLeft + iconW, r.bottom };
            DrawLine(hdc, fontMdl, textColor, row.icon, rIcon, DT_LEFT);
            if (row.kind == RowKind::OpenVideo) {
                // the film frame with a small play arrow in its middle (as on the bar's Video button)
                float ox = 0.0f, oy = 0.0f;
                const RECT r0 = { 0, -rowH / 2, iconW, rowH - rowH / 2 };
                CStringW key;
                key.Format(L"filmrow|%d|%d", fontH, rowH);
                if (InkCentre(fontMdl, row.icon, nullptr, r0, key, ox, oy, DT_LEFT)) {
                    const float px = rIcon.left + ox, py = r.top + rowH / 2 + oy, s = fontH * 0.122f;
                    canvas.FillRoundPolyAA({ { px - s * 0.577f, py - s }, { px + s * 1.155f, py }, { px - s * 0.577f, py + s } }, s * 0.12f, textColor);
                }
            }
            if (row.kind == RowKind::OpenUpdates && !row.value.IsEmpty()) {
                DrawUpdateMark(canvas, textLeft + fontH * 1.02f, r.top + rowH / 2 + fontH * 0.30f, fontH * 0.34f, focused ? kTextColor : kFocusColor, focused ? kFocusColor : kTextColor);
            }
            textLeft += iconW;
        }
        if (row.kind == RowKind::KeyRow && i == m_nKeyEditRow) {
            // Button / key mapping: the row's choices as pills at the right, the picked one solid, with
            // the keys it has now (dimmed) in between. Edit: the keys themselves as tags instead.
            const int action = kKeyActions[std::clamp(row.data, 0, static_cast<int>(_countof(kKeyActions)) - 1)].id;
            const bool tags = m_nKeyTag >= 0;
            std::vector<CStringW> names;
            if (tags) {
                for (const auto& b : KeyBindings(action)) {
                    names.push_back(b.label);
                }
            } else {
                for (const int c : KeyChoices(action)) {
                    names.push_back(c == kChoiceSet ? L"Set" : c == kChoiceHold ? L"Set hold" : c == kChoiceEdit ? L"Edit"
                                    : c == kChoicePaused ? L"Only paused" : c == kChoiceAlways ? L"Also playing" : L"Clear");
                }
            }
            const int pickedIdx = tags ? m_nKeyTag : m_nKeyEditPart;
            const int pillH = fontH * 13 / 10, gapX = pad / 2, padX = pad;
            const float cy = (r.top + r.bottom) / 2.0f;
            int x = r.right - pad;
            int pillLeft = x;
            for (int k = static_cast<int>(names.size()) - 1; k >= 0; k--) {
                if (tags && k == pickedIdx) {
                    names[k] += L"  \x00D7"; // OK takes this one off
                }
                const int w = TextWidth(hdc, fontRow, names[k]) + padX * 2;
                const RECT rp = { x - w, static_cast<LONG>(cy - pillH / 2.0f), x, static_cast<LONG>(cy + pillH / 2.0f) };
                const bool picked = (k == pickedIdx);
                // the picked one as a chip like the madVR values (panel colour over the highlight);
                // Edit: the keys in white, the picked one on a red chip (OK takes it off)
                const COLORREF rowBg = focused ? kFocusColor : kPanelColor;
                const COLORREF kRemoveColor = RGB(196, 48, 52);
                if (picked) {
                    const COLORREF fill = tags ? Mix(rowBg, kRemoveColor, 0.85f) : Mix(rowBg, kPanelColor, 0.3f);
                    canvas.FillRoundPolyAA({ { static_cast<float>(rp.left), static_cast<float>(rp.top) }, { static_cast<float>(rp.right), static_cast<float>(rp.top) },
                                             { static_cast<float>(rp.right), static_cast<float>(rp.bottom) }, { static_cast<float>(rp.left), static_cast<float>(rp.bottom) } },
                                           pillH * 0.35f, fill);
                }
                const COLORREF ink = (picked || tags) ? kTextColor : (focused ? kFocusDimTextColor : kDimTextColor);
                DrawLine(hdc, fontRow, ink, names[k], rp, DT_CENTER);
                pillLeft = rp.left;
                x = rp.left - gapX;
            }
            const int labelW = TextWidth(hdc, fontRow, row.text);
            if (!tags) {
                RECT rKeys = { std::min<LONG>(textLeft + labelW + pad * 2, pillLeft - pad), r.top, pillLeft - pad, r.bottom };
                const CStringW keys = KeyText(action);
                if (TextWidth(hdc, fontRow, keys) <= rKeys.right - rKeys.left) { // (left out when long choices take the room)
                    DrawLine(hdc, fontRow, Mix(textColor, focused ? kFocusColor : kPanelColor, 0.45f), keys, rKeys, DT_RIGHT);
                }
            }
            RECT rLabel = { textLeft, r.top, pillLeft - pad, r.bottom };
            DrawLine(hdc, fontRow, textColor, row.text, rLabel, DT_LEFT);
            continue;
        }
        if (row.toggle >= 0 && row.detail.IsEmpty()) {
            // On / off as a switch at the right: a pill with a knob (right + filled = on). OK, Left or
            // Right flips it; the mouse anywhere on the row too.
            // its right end lines up with the other values' text: TV options keep room for their right
            // arrow; madVR rows have no arrows, their values end at the row's padding
            const int arrowRoom = (m_page == Page::MadVR) ? 0 : TextWidth(hdc, fontRow, kTriRight) + TextWidth(hdc, fontRow, L"  ");
            const float xl = drawSwitch(static_cast<float>(r.right - pad - arrowRoom), (r.top + r.bottom) / 2.0f, row.toggle == 1,
                                        focused, row.faded, ToggleKey(row));
            RECT rLabel = { textLeft, r.top, static_cast<LONG>(xl) - pad * 2, r.bottom };
            DrawLine(hdc, fontRow, textColor, row.text, rLabel, DT_LEFT);
            continue;
        }
        if (row.detail.IsEmpty()) {
            RECT rText = { textLeft, r.top, r.right - pad, r.bottom };
            CStringW text = TvShown(row.text); // in the interface language before the chevron is added
            if (IsCardPlaceRow(row) ||
                row.kind == RowKind::OpenAudio || row.kind == RowKind::OpenSubtitles || row.kind == RowKind::OpenOptions ||
                row.kind == RowKind::OpenPicker || row.kind == RowKind::OpenSubStyle || row.kind == RowKind::OpenSubTexture || row.kind == RowKind::OpenCurve || row.kind == RowKind::OpenSection ||
                row.kind == RowKind::OpenShape || row.kind == RowKind::OpenShapeKeys ||
                row.kind == RowKind::MadVrOpenSub || row.kind == RowKind::OpenLav || row.kind == RowKind::OpenMadVr ||
                row.kind == RowKind::OpenVideo || row.kind == RowKind::OpenAdvanced || row.kind == RowKind::OpenBackup ||
                row.kind == RowKind::OpenAbout || row.kind == RowKind::OpenProfiles || row.kind == RowKind::OpenUpdates ||
                (row.kind == RowKind::UpdateRow && row.data == UpdNotes) ||
                (row.kind == RowKind::ProfileRow && (row.data == ProfOpenGroup || row.data == ProfNewGroup || row.data == ProfOpenProfile || row.data == ProfNew ||
                                                     row.data == ProfPage || row.data == ProfPagesDone || row.data == ProfTypeName || row.data == ProfRename ||
                                                     row.data == ProfRunOn || row.data == ProfRunOff || row.data == ProfGroupName)) ||
                (row.kind == RowKind::BackupOpenList && !CTvMode::IsOn(TvOpt::BackupAsk))) {
                text += L"  ";
                text += kChevron;
            }
            if (!row.value.IsEmpty()) {
                // Value right-aligned, label on the left. The value is placed first and the label
                // gets all the remaining room, so "..." only appears when something really doesn't fit.
                CStringW value = row.value;
                if (row.kind == RowKind::OpenAudio || row.kind == RowKind::OpenSubtitles) {
                    // Left/Right change this value in place (arrows shown on the focused row only)
                    value = CStringW(kTriLeft) + L"  " + value + L"  " + kTriRight;
                }
                const int avail = rText.right - textLeft;
                const int prefixW = row.prefix.IsEmpty() ? 0 : TextWidth(hdc, fontRow, row.prefix) + pad * 2;
                // TV options: room for the widest choice, so the left arrow stays put while Left / Right
                // step through the values (the value stays right-aligned next to the right arrow)
                int widestMid = 0;
                if (row.kind == RowKind::Option) {
                    for (const CStringW& t : CTvMode::AllValueTexts(static_cast<TvOpt>(row.data))) {
                        widestMid = std::max(widestMid, TextWidth(hdc, fontRow, L"  " + t + L"  "));
                    }
                }
                const int arrowsW = widestMid ? 2 * TextWidth(hdc, fontRow, kTriRight) : 0;
                const int valueW = std::max(TextWidth(hdc, fontRow, value), widestMid + arrowsW) + pad / 2 + prefixW;
                const int labelW = TextWidth(hdc, fontRow, text) + pad;
                // Both fit: the value keeps its width. Otherwise (e.g. a long track name as the value)
                // the label keeps up to 55 % and the value is shortened instead.
                const int valueLeft = (labelW + pad * 2 + valueW <= avail)
                                      ? static_cast<int>(rText.right) - valueW
                                      : textLeft + std::min(labelW, avail * 55 / 100) + pad * 2;
                RECT rLabel = { textLeft, r.top, valueLeft - pad * 2, r.bottom };
                RECT rValue = { valueLeft, r.top, rText.right, r.bottom };
                m_hitArrowW = TextWidth(hdc, fontRow, CStringW(kTriLeft) + L"  ") + pad;
                DrawLine(hdc, fontRow, textColor, text, rLabel, DT_LEFT);
                // Faded (needs another setting on): the value greyed like the label
                COLORREF valueColor = row.faded ? Mix(kDimTextColor, kPanelColor, 0.6f)
                                      : focused ? kFocusDimTextColor : kDimTextColor;
                if (row.kind == RowKind::BackupNow) {
                    // "Backed up at ...": fades in and out over the row's own background
                    valueColor = Mix(kTextColor, focused ? kFocusColor : kPanelColor,
                                     1.0f - BackupDoneAlpha(GetTickCount64()));
                }
                const int len = value.GetLength();
                if (len >= 2 && value[0] == kTriLeft[0] && value[len - 1] == kTriRight[0]) {
                    // "<  value  >": the arrows are drawn on their own so they can light up under
                    // the mouse (fading to the accent colour, like the info panels' arrows; on the
                    // highlighted row, where the accent is the background, to the panel colour).
                    const COLORREF hoverColor = focused ? kPanelColor : kFocusColor;
                    auto amountFor = [&](int id) {
                        return id == m_nRowArrowHover ? arrowT : (id == arrowPrev ? 1.0f - arrowT : 0.0f);
                    };
                    const CStringW mid = value.Mid(1, len - 2); // keeps the spaces next to the arrows
                    const int triW = TextWidth(hdc, fontRow, kTriRight);
                    RECT rRight = { rValue.right - triW, r.top, rValue.right, r.bottom };
                    RECT rMid = { rValue.left + triW, r.top, rRight.left, r.bottom };
                    const int midW = std::min<int>(std::max(TextWidth(hdc, fontRow, mid), widestMid), rMid.right - rMid.left);
                    RECT rLeft = { rMid.right - midW - triW, r.top, rMid.right - midW, r.bottom };
                    // Mouse: the arrows at both ends of the value are click areas (not while faded)
                    if (!row.faded) {
                        m_hitValueLeft[i] = panelX + rLeft.left;
                        m_hitValueRightRow[i] = panelX + rRight.right;
                    }
                    if (!row.prefix.IsEmpty()) { // e.g. "On" of an on/off with its number
                        RECT rPrefix = { rLabel.right, r.top, rLeft.left - pad, r.bottom };
                        DrawLine(hdc, fontRow, valueColor, row.prefix, rPrefix, DT_RIGHT);
                    }
                    // The arrows only on the focused row (it crossfades with the highlight); elsewhere,
                    // and while faded, they keep their room so values never shift
                    const bool arrows = focused && !row.faded;
                    if (arrows) {
                        DrawLine(hdc, fontRow, Mix(valueColor, hoverColor, amountFor((i + 1) * 2)), kTriLeft, rLeft, DT_LEFT);
                    }
                    DrawLine(hdc, fontRow, valueColor, mid, rMid, DT_RIGHT);
                    if (arrows) {
                        DrawLine(hdc, fontRow, Mix(valueColor, hoverColor, amountFor((i + 1) * 2 + 1)), kTriRight, rRight, DT_LEFT);
                    }
                } else {
                    DrawLine(hdc, fontRow, valueColor, value, rValue, DT_RIGHT);
                }
            } else {
                DrawLine(hdc, fontRow, textColor, text, rText, DT_LEFT);
            }
        } else {
            // Two lines: track title, then the original stream name. Each line gets its font's full
            // height (ascent + descent) and the pair is centred in the row: fixed shares of the row
            // used to be shorter than the font, which cut off the bottom of g, p, y.
            const int h1 = FontHeight(hdc, fontRow), h2 = FontHeight(hdc, fontDetail);
            const int top = r.top + std::max(0, (rowH - h1 - h2) / 2);
            RECT rText = { textLeft, top, r.right - pad, top + h1 };
            RECT rDetail = { textLeft, top + h1, r.right - pad, top + h1 + h2 };
            DrawLine(hdc, fontRow, textColor, row.text, rText, DT_LEFT);
            DrawLine(hdc, fontDetail, focused ? kFocusDimTextColor : kDimTextColor, row.detail, rDetail, DT_LEFT);
        }
        if (focused && m_page != Page::MadVR && IsRangeRow(row)) {
            DrawSlider(r, kFocusColor, pad, panelX, panelY);
        }
    }

    if (modeTags) {
        // Display-mode tags: the picked one in the accent colour; red with an x when OK would remove it.
        // Those on their way out first, so the others slide in over them.
        const int tagH = rowH * 3 / 4;
        const int xW = TextWidth(hdc, fontHint, kIconRemove) + pad / 2;
        const int live = static_cast<int>(m_madVrModes.size());
        const int lineLeft = pad + pad / 2, lineRight = pad + colW;
        auto drawTag = [&](const TagAnim& a, int t, float x) {
            const int y = listTop + (tagLine0 + a.line - first) * rowH - offPx;
            if (y + rowH <= listTop || y >= listBottom) {
                return;
            }
            const CStringW s = MadVrModeName(a.mode[0], a.mode[1], a.mode[2], a.mode[3] != 0);
            const int textW = TextWidth(hdc, fontRow, s);
            const int left = static_cast<int>(std::lround(x)), top = y + (rowH - tagH) / 2;
            const RECT rc = { left, top, left + textW + pad * 2 + static_cast<int>(std::lround(xW * a.arm)), top + tagH };
            if (rc.right > lineRight) {
                return;
            }
            if (t >= 0) {
                m_hitTags.push_back({ RECT { panelX + rc.left, panelY + rc.top, panelX + rc.right, panelY + rc.bottom }, t });
            }
            const float show = a.show * a.show * (3.0f - 2.0f * a.show); // smoothstep
            if (show <= 0.0f) {
                return;
            }
            const COLORREF bg = Mix(Mix(Mix(kPanelColor, kTextColor, 0.12f), kFocusColor, a.pick), RGB(176, 58, 58), a.arm);
            const float in = (1.0f - show) * tagH * 0.2f; // a little smaller while it comes or goes
            const float l = rc.left + in, tp = rc.top + in, r = rc.right + 1 - in, b = rc.bottom + 1 - in;
            canvas.FillRoundPolyAA({ { l, tp }, { r, tp }, { r, b }, { l, b } }, (b - tp) * 7 / 20.0f, Mix(kPanelColor, bg, show));
            RECT rText = { rc.left + pad, rc.top, rc.left + pad + textW, rc.bottom };
            DrawLine(hdc, fontRow, Mix(kPanelColor, Mix(kDimTextColor, kTextColor, a.pick), show), s, rText, DT_LEFT);
            if (a.arm > 0.5f) { // once the tag has grown enough to hold it
                RECT rX = { rText.right + pad / 2, rc.top, rText.right + xW, rc.bottom };
                DrawLine(hdc, fontHint, Mix(kPanelColor, Mix(bg, kTextColor, (a.arm - 0.5f) * 2.0f), show), kIconRemove, rX, DT_CENTER);
            }
        };
        for (int k = live; k < static_cast<int>(m_tagAnims.size()); k++) {
            drawTag(m_tagAnims[k], -1, lineLeft + m_tagAnims[k].x);
        }
        int line = -1;
        float x = 0.0f, grown = 0.0f; // place on the line; room taken by an x before it
        std::vector<float> at;
        for (int k = 0; k < live && k < static_cast<int>(m_tagAnims.size()); k++) {
            TagAnim& a = m_tagAnims[k];
            if (a.line != line) {
                line = a.line;
                x = grown = 0.0f;
            }
            if (!a.placed) {
                a.x = x;
                a.placed = true;
            }
            a.x += (x - a.x) * m_fTagStep;
            if (std::abs(x - a.x) < 0.5f) {
                a.x = x;
            } else {
                m_bTagsMoving = true;
            }
            at.push_back(lineLeft + a.x + grown);
            x += TextWidth(hdc, fontRow, MadVrModeName(a.mode[0], a.mode[1], a.mode[2], a.mode[3] != 0)) + pad * 2 + pad / 2;
            grown += xW * a.arm;
        }
        for (const bool full : { false, true }) { // those still appearing go under their neighbours
            for (int k = 0; k < static_cast<int>(at.size()); k++) {
                if ((m_tagAnims[k].show >= 1.0f) == full) {
                    drawTag(m_tagAnims[k], k, at[k]);
                }
            }
        }
        if (m_bTagsMoving) {
            m_bDirty = true; // next frame
        }
    }

    // Gliding: rows half out of the list area are covered again by the title and footer bands
    if (offPx > 0 || listH < visible * rowH) { // a gliding list, display mode tags easing, the panel growing
        RECT rTop = { 0, 0, panelW, listTop };
        RECT rBottom = { 0, listBottom, panelW, panelH };
        FillSolid(hdc, rTop, kPanelColor);
        FillSolid(hdc, rBottom, kPanelColor);
        {
            RawText raw(true);
            DrawLine(hdc, fontTitle, kDimTextColor, shown, rTitle, DT_LEFT);
        }
        if (m_nScroll > 0) {
            DrawLine(hdc, fontHint, kDimTextColor, kTriUp, rTitle, DT_RIGHT);
        }
    }

    // Pop-up scrollbar for long lists (inside the panel's right padding)
    if (lineCount > visible && !compact) {
        const int w = std::max(4, pad / 2);
        const int x = panelW - pad / 2 - w / 2 - 1;
        const int top = pad + titleH;
        const int h = std::min(visible * rowH, listH);
        const int thumbH = std::max(w * 3, h * visible / lineCount);
        // Mouse control (output coordinates), wider than the bar so it's easy to grab
        m_hitScrollTrack = { panelX + x - pad, panelY + top, panelX + panelW, panelY + top + h };
        m_hitScrollTop = panelY + top;
        m_hitScrollH = h;
        m_hitScrollThumbH = thumbH;
        m_nScrollMax = lineCount - visible;
        const float amount = ScrollbarAmount();
        if (amount > 0.0f) {
            const int thumbY = top + static_cast<int>((h - thumbH) * m_fScrollShown / std::max(1, lineCount - visible));
            RECT rTrack = { x, top, x + w, top + h };
            RECT rThumb = { x, thumbY, x + w, thumbY + thumbH };
            FillSolid(hdc, rTrack, Mix(kPanelColor, kTextColor, 0.12f * amount));
            FillSolid(hdc, rThumb, Mix(kPanelColor, kFocusColor, amount));
        }
    }

    // Mini view neighbours (see carousel above): label and value, smaller and dimmed, sliding out from
    // behind the strip's row; clipped to the list area so they never cover the hint line
    if (carE > 0.0f) {
        const int saved = SaveDC(hdc);
        IntersectClipRect(hdc, 0, listTop, panelW, listBottom);
        {
            // behind the strip's row (they slide out from under it)
            const RECT rf = rowRect(m_nFocus);
            if (!IsRectEmpty(&rf)) {
                ExcludeClipRect(hdc, rf.left, rf.top, rf.right, rf.bottom);
            }
        }
        const int y0 = listTop + carH; // the strip's row at rest
        for (int k = -3; k <= 3; k++) {
            const float f = k + carSlide;
            if (k == 0 || std::abs(f) >= 3.0f) {
                continue;
            }
            const int idx = CompactNeighbour(m_nFocus, k);
            if (idx < 0) {
                continue;
            }
            const float a = carAt(carAlpha, f) * carE;
            // the size of the slot it's rolling to: fixed while it moves (only its place and
            // brightness ease), so the text never steps through font sizes
            const float h = carHt[k + 3];
            if (a <= 0.01f) {
                continue;
            }
            // at their full spacing: the growing strip uncovers them (clipped above), nothing squeezes
            const int top = y0 + static_cast<int>(std::lround(carAt(carTop, f)));
            // smaller further out ("further away"): text size and inset follow the height
            HFONT fontCar = MakeFont(std::max(1, static_cast<int>(std::lround(fontH * 0.82f * h / carH1))), FW_NORMAL);
            const Row& nr = m_rows[idx];
            const bool paired = nr.data2 >= 0 && !nr.prefix.IsEmpty();
            const CStringW v = paired ? (nr.prefix == L"On" ? nr.value : CStringW(L"Off")) : nr.toggle >= 0 ? nr.prefix : nr.value;
            // lined up with the strip's row: label where its label starts, value ending where its parts end
            // (the row sits pad in from the panel, its text another pad), whatever the neighbour's size
            const int inset = pad * 2;
            RECT rr = { inset, top, panelW - inset, top + static_cast<int>(std::lround(h)) };
            const int valueW = TextWidth(hdc, fontCar, v);
            RECT rv = { std::max<int>(rr.left, rr.right - valueW), rr.top, rr.right, rr.bottom };
            RECT rl = { rr.left, rr.top, std::max<int>(rr.left, rv.left - pad), rr.bottom };
            DrawLine(hdc, fontCar, Mix(kPanelColor, kTextColor, a), nr.text, rl, DT_LEFT);
            DrawLine(hdc, fontCar, Mix(kPanelColor, kDimTextColor, std::min(1.0f, a * 1.3f)), v, rv, DT_RIGHT);
            ReleaseFont(fontCar);
        }
        RestoreDC(hdc, saved);
    }

    // Key hint, with a marker when rows are hidden below
    CStringW hint;
    const bool madVrRow = m_page == Page::MadVR && m_nFocus < count && m_rows[m_nFocus].kind == RowKind::MadVrSetting;
    const bool tagRow = m_page == Page::MadVR && m_nFocus < count && m_rows[m_nFocus].kind == RowKind::MadVrModeTags;
    if (tagRow && m_bModeTagArmed) {
        hint = L"OK remove this mode   Back keep it";
    } else if (tagRow) {
        hint.Format(TvFmt(L"%s%s pick   %s move   OK remove...   Back return"), kTriLeft, kTriRight, kArrowUpDown);
    } else if (madVrRow && MadVrAdjusting()) {
        if (m_nMadVrPart == MvPartValue && !m_bMadVrCompact && MadVrHasList(m_rows[m_nFocus].data2 >= 0 ? m_rows[m_nFocus].data2 : m_rows[m_nFocus].data)) {
            hint.Format(TvFmt(L"%s%s change   OK list   %s next setting   Back done"), kTriLeft, kTriRight, kArrowUpDown);
        } else {
            hint.Format(TvFmt(L"%s%s %s   %s next setting   Back done"), kTriLeft, kTriRight,
                        TvText(m_nMadVrPart == MvPartStep ? L"step size" : L"change"), kArrowUpDown);
        }
    } else if (madVrRow && m_nMadVrPart >= 0) {
        hint.Format(TvFmt(L"OK %s   %s%s pick   %s next setting   Back done"),
                    TvText(m_nMadVrPart == MvPartToggle ? L"on / off" : m_nMadVrPart == MvPartMini ? (m_bMadVrCompact ? L"full list" : L"mini view")
                           : (m_nMadVrPart == MvPartValue && !m_bMadVrCompact && MadVrHasList(m_rows[m_nFocus].data2 >= 0 ? m_rows[m_nFocus].data2 : m_rows[m_nFocus].data)) ? L"list"
                                                                                                                                                      : L"change"),
                    kTriLeft, kTriRight, kArrowUpDown);
    } else if (compact) {
        hint.Format(TvFmt(L"%s next setting   OK %s   Back full list"), kArrowUpDown,
                    TvText(m_rows[m_nFocus].toggle >= 0 ? L"on / off" : L"select"));
    } else if (m_nFocus < count && IsCardPlaceRow(m_rows[m_nFocus])) {
        hint.Format(TvFmt(L"%s move   OK %s   Back return"), kArrowUpDown, TvText(L"set"));
    } else if (m_nFocus < count && IsChoiceRow(m_rows[m_nFocus]) && m_nListenKey < 0 && m_nKeyEditRow < 0 && m_nMovingItem < 0) {
        hint.Format(HasChoiceList(m_rows[m_nFocus]) ? TvFmt(L"%s move   %s%s change   OK list   Back return") : TvFmt(L"%s move   %s%s change   Back return"),
                    kArrowUpDown, kTriLeft, kTriRight);
    } else if (IsTyping()) {
        hint.Format(TvFmt(L"%s%s%s pick   OK type   Back cancel"), kArrowUpDown, kTriLeft, kTriRight);
    } else if (m_nMadVrListen >= 0) {
        hint = L"Press the key to use   Back cancel";
    } else if (MadVrBySection() && m_nFocus < count) {
        hint.Format(TvFmt(L"%s move   %s%s next part   OK %s   Back return"), kArrowUpDown, kTriLeft, kTriRight,
                    TvText(m_rows[m_nFocus].toggle >= 0 ? L"on / off" : L"select"));
    } else if (m_page == Page::MadVR && m_nFocus < count) {
        LPCWSTR what = TvText(madVrRow && m_rows[m_nFocus].toggle >= 0 ? L"on / off" : L"select");
        if (m_bTwoColumns) {
            hint.Format(TvFmt(L"%s move   %s%s column   OK %s   Back return"), kArrowUpDown, kTriLeft, kTriRight, what);
        } else {
            hint.Format(TvFmt(L"%s move   OK %s   Back return"), kArrowUpDown, what);
        }
    } else if (m_page == Page::Main) {
        hint.Format(TvFmt(L"%s move   %s%s change   OK open   Back return"), kArrowUpDown, kTriLeft, kTriRight);
    } else if (m_page == Page::About || m_page == Page::UpdateNotes) {
        hint.Format(TvFmt(L"%s move   Back return"), kArrowUpDown);
    } else if (m_nListenKey >= 0) {
        hint = L"Press the key to use   Back cancel";
    } else if (m_nKeyEditRow >= 0 && m_nKeyTag >= 0) {
        hint.Format(TvFmt(L"%s%s pick   OK remove   Back done"), kTriLeft, kTriRight);
    } else if (m_nKeyEditRow >= 0) {
        hint.Format(TvFmt(L"%s%s choose   OK do it   Back cancel"), kTriLeft, kTriRight);
    } else if (m_nFocus < count && m_rows[m_nFocus].kind == RowKind::KeyRow) {
        hint.Format(TvFmt(L"%s move   OK choices   Back return"), kArrowUpDown);
    } else if (m_nFocus < count && m_rows[m_nFocus].kind == RowKind::KeyAdd) {
        hint.Format(TvFmt(L"%s move   OK %s   Back return"), kArrowUpDown, TvText(L"select"));
    } else if (m_nMovingItem >= 0) {
        hint.Format(TvFmt(L"%s move button   OK drop"), kArrowUpDown);
    } else if (m_nFocus < count && m_rows[m_nFocus].kind == RowKind::BarItemRow) {
        hint.Format(TvFmt(L"%s move   %s%s show / hide   OK pick up to reorder   Back return"), kArrowUpDown, kTriLeft, kTriRight);
    } else if (m_nFocus < count && m_rows[m_nFocus].kind == RowKind::MadVrSetting && m_rows[m_nFocus].data2 >= 0) {
        hint.Format(TvFmt(L"%s move   OK on / off   %s%s value   Back return"), kArrowUpDown, kTriLeft, kTriRight);
    } else if (m_page == Page::OptionsSection || m_page == Page::SubStyle || (m_page == Page::MadVR && m_nMadVrSub != MvRoot) ||
               (m_page == Page::Updates && m_nFocus < count && m_rows[m_nFocus].kind == RowKind::Option) ||
               (m_page == Page::Lav && m_nFocus < count && m_rows[m_nFocus].kind == RowKind::LavSetting)) {
        hint.Format(TvFmt(L"%s move   %s%s change   Back return"), kArrowUpDown, kTriLeft, kTriRight);
    } else {
        hint.Format(TvFmt(L"%s move   OK %s   Back return"), kArrowUpDown,
                    TvText(m_nFocus < count && m_rows[m_nFocus].toggle >= 0 ? L"on / off" : L"select"));
    }
    if (helpH > 0 && m_nFocus >= 0 && m_nFocus < count) {
        // What the focused option does (TV options pages)
        const Row& fr = m_rows[m_nFocus];
        CStringW help = fr.help;
        if (help.IsEmpty()) {
            switch (fr.kind) {
                case RowKind::OpenPicker: help = fr.data == 2 ? L"Pick your own subtitle color" : fr.data == 1 ? L"Pick your own background color" : L"Pick your own accent color"; break;
                case RowKind::BarItemRow: help = L"Left / Right show or hide it; OK picks it up to move it"; break;
                case RowKind::AddSeparator: help = L"Adds a divider line to the bar; place it with Up / Down"; break;
                case RowKind::BarEditStart: help = L"Shows the bar: pick, move, remove and add buttons right on it"; break;
                case RowKind::BarAddItem: help = L"Adds it at the end of its side of the bar"; break;
                case RowKind::KeyRow: help = L"OK, then press the key to use; Delete clears it"; break;
                case RowKind::ResetSubStyle: help = L"Back to this build's subtitle look"; break;
                default: break;
            }
        }
        RECT rHelp = { pad * 2, pad + titleH + listH, panelW - pad * 2, pad + titleH + listH + helpH };
        // a help line too long for the panel (long languages) is drawn smaller, down to about 2/3, before it is cut
        int helpFontH = fontH * 72 / 100;
        HFONT fontHelp = MakeFont(helpFontH, FW_NORMAL);
        for (int step = 0; step < 4 && !help.IsEmpty() && TextWidth(hdc, fontHelp, help) > rHelp.right - rHelp.left; step++) {
            ReleaseFont(fontHelp);
            helpFontH = helpFontH * 90 / 100;
            fontHelp = MakeFont(helpFontH, FW_NORMAL);
        }
        DrawLine(hdc, fontHelp, Mix(kTextColor, kPanelColor, 0.25f), help, rHelp, DT_LEFT);
        ReleaseFont(fontHelp);
    }
    RECT rHint = { pad * 2, pad + titleH + listH + helpH, panelW - pad * 2, panelH - pad };
    if (showHints) {
        DrawLine(hdc, fontHint, kDimTextColor, hint, rHint, DT_LEFT);
        if (m_nScroll + visible < lineCount && !compact) {
            DrawLine(hdc, fontHint, kDimTextColor, kTriDown, rHint, DT_RIGHT);
        }
    }

    SelectObject(hdc, oldFont);
    ReleaseFont(fontTitle);
    ReleaseFont(fontRow);
    ReleaseFont(fontDetail);
    ReleaseFont(fontHint);
    ReleaseFont(fontMdl);

    // The whole panel (text included) shares one alpha, so fading just scales it. Show / hide:
    // rises a little into place while it fades in (sinks while fading out).
    PerfMark("draw");
    Present(ElemMenu, SlotPanel, panelX, panelY, pad, kPanelAlpha, 1, outH * 2 / 100); // with the crossfade's rows blended
}

void CTvMenu::RenderBar(bool preview)
{
    // preview: the bar shown under the TV options list while "Control bar size" is focused.
    // Drawn into its own OSD element, without focus, and without touching the mouse hit
    // areas or focus-fade state that belong to the visible page.
    CMainFrame* pMF = m_pMainFrame;
    const RECT outRect = GetOutputRect(m_pOsd);
    const int outW = outRect.right - outRect.left;
    const int outH = outRect.bottom - outRect.top;
    if (!preview) {
        m_outRect = outRect;
        m_lastOutput = { outW, outH };
        m_nLastBarRender = GetTickCount64();
    }

    const REFERENCE_TIME pos = pMF->GetPos();
    const REFERENCE_TIME dur = pMF->GetDur();
    const bool playing = IsPlaying();
    if (!preview) {
        m_rtBarDrawn = pos;
        m_bBarDrawnPlaying = playing;
    }
    // The preview under "Button name under the selected button" and the icon options shows a selected
    // button, Play and Settings in turn (both are always on the bar), with its name if that's on
    const bool demoFocus = preview && PreviewShowsSelection();
    const bool seekOnly = !preview && SeekOnly(); // ends below the seek row
    const int barRow = preview ? (demoFocus ? 1 : -1) : seekOnly ? 0 : m_nBarRow; // -1: nothing focused
    const BarButton focusedButton = demoFocus ? ((GetTickCount64() / 1600) % 2 ? BarButton::Settings : BarButton::PlayPause)
                                              : m_barButton;

    // The preview marks what the focused option is about: a text on an accent rectangle, a button on its circle
    const Row* optRow = preview && m_bOpen ? PreviewRow() : nullptr;
    const TvOpt about = optRow && optRow->kind == RowKind::Option ? static_cast<TvOpt>(optRow->data) : TvOpt::Count;

    // Layout: bubble space, seek row, button row. Everything scales with the output height,
    // times the "Control bar size" option (100 % = 70 % of the original size, the chosen default look).
    const int unit = BarUnit(outH);
    const int pad = unit / 2;
    // Chapters: marks on the seek line, and the chapter name in a small line under it (the bar
    // only grows by that line when the file has chapters).
    const std::vector<Chapter> chapters = GetChapters();
    const bool hasChapters = !chapters.empty() && dur > 0;
    const int chapterRowH = hasChapters ? unit * 8 / 10 : 0; // starts below the (focused) playhead dot
    // Bottom padding for the selected button's name (TV option), shown under the button; always while
    // editing the bar in place (the line says what the keys do)
    const bool editing = m_bBarEdit && !preview;
    const int labelRowH = (CTvMode::IsOn(TvOpt::ButtonLabels) || editing) ? unit * 55 / 100 : 0;
    // Only the seek row: the line in the middle, as much room below it (a chapter's name goes there) as above it.
    const int barH = seekOnly ? unit * 3 : unit * 4 + chapterRowH + labelRowH; // was 5: less empty space above the seek row
    const int bubbleCy = unit * 6 / 10;        // time bubble, only shown while seeking / hovering
    const int seekCy = unit * 3 / 2;
    const int buttonCy = barH - labelRowH - unit * 6 / 5;
    const int margin = std::max(pad * 2, outW / 40);
    const int barY = std::max(0, outH - barH - BarRaiseAt(outH));
    const int drawH = CTvMode::IsOn(TvOpt::BarFill) ? outH - barY : barH; // with the area below it (option)
    std::vector<ButtonHit> hitButtons;
    if (!preview) {
        m_elemRect = { 0, barY, outW, barY + drawH };
        m_hitRowsVisible = 0;
    }

    PerfMark("layout");
    CDibCanvas& canvas = Content(preview ? SlotPreview : SlotBar, outW, drawH);
    if (!canvas.IsValid()) {
        return;
    }
    // focus circles / pills: see-through exactly by their mix with the panel (LinearArea)
    auto& linear = g_linear[preview ? SlotPreview : SlotBar];
    linear.clear();
    auto markLinear = [&](float cx, float cy, float rx, float ry, COLORREF col) {
        linear.push_back({ RECT { static_cast<LONG>(cx - rx) - 2, static_cast<LONG>(cy - ry) - 2, static_cast<LONG>(cx + rx) + 3,
                                  static_cast<LONG>(cy + ry) + 3 }, col });
    };
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, outW, drawH };
    FillSolid(hdc, all, kPanelColor);

    HFONT fontTime = MakeFont(unit * 6 / 10, FW_NORMAL);
    HFONT fontIcon = MakeFont(unit * 9 / 10, FW_NORMAL, L"Segoe MDL2 Assets");
    HFONT fontBubble = MakeFont(unit * 6 / 10, FW_SEMIBOLD);
    HGDIOBJ oldFont = SelectObject(hdc, fontTime);

    // --- Seek row: current time, track, duration
    const bool seekFocused = (barRow == 0);
    const CStringW posText = FormatTime(pos);
    // Right of the seek line: duration, or the time left ("-0:42:10"), per the TV option
    const bool remaining = CTvMode::Get(TvOpt::TimeDisplay) == 1;
    const CStringW durText = dur <= 0 ? CStringW(L"--:--") : remaining ? L"-" + FormatTime(dur - pos) : FormatTime(dur);
    // Both labels get a fixed width: the longest time this file can show, with every digit as the
    // widest digit of the font. Otherwise the seek line's ends moved whenever the text got wider or
    // narrower (e.g. 9:59 -> 10:00), which made dragging feel jumpy.
    int digitW = 0;
    for (wchar_t c = L'0'; c <= L'9'; c++) {
        const wchar_t s[2] = { c, 0 };
        digitW = std::max(digitW, TextWidth(hdc, fontTime, s));
    }
    auto widest = [&](const CStringW& sample) {
        int w = 0;
        for (int i = 0; i < sample.GetLength(); i++) {
            const wchar_t c = sample[i];
            const wchar_t s[2] = { c, 0 };
            w += (c >= L'0' && c <= L'9') ? digitW : TextWidth(hdc, fontTime, s);
        }
        return w;
    };
    const CStringW longest = dur > 0 ? FormatTime(dur) : CStringW(L"00:00");
    const int posW = std::max(widest(longest), TextWidth(hdc, fontTime, posText));
    const int durW = std::max(widest(remaining && dur > 0 ? L"-" + longest : longest), TextWidth(hdc, fontTime, durText));
    RECT rPos = { margin, seekCy - unit / 2, margin + posW, seekCy + unit / 2 };
    RECT rDur = { outW - margin - durW, seekCy - unit / 2, outW - margin, seekCy + unit / 2 };
    DrawLine(hdc, fontTime, kTextColor, posText, rPos, DT_LEFT);
    auto markText = [&](const RECT& r) { // the accent rectangle behind a text
        const float l = r.left - unit * 0.3f, e = r.right + unit * 0.3f, cy = (r.top + r.bottom) / 2.0f, hh = unit * 0.45f;
        canvas.FillRoundPolyAA({ { l, cy - hh }, { e, cy - hh }, { e, cy + hh }, { l, cy + hh } }, unit * 0.32f, kFocusColor);
        markLinear((l + e) / 2.0f, cy, (e - l) / 2.0f, hh, kFocusColor);
    };
    if (about == TvOpt::TimeDisplay) {
        markText(rDur);
    }
    DrawLine(hdc, fontTime, kTextColor, durText, rDur, DT_RIGHT);

    const int x0 = rPos.right + unit;
    const int x1 = rDur.left - unit;
    const int thick = std::max(2, seekFocused ? unit / 6 : unit / 10);
    if (!preview) {
        m_hitSeekX0 = x0;
        m_hitSeekX1 = x1;
        m_hitSeekCy = barY + seekCy;
        m_hitSeekHalfH = unit / 2;
    }
    auto xFor = [&](REFERENCE_TIME rt) {
        if (dur <= 0 || x1 <= x0) {
            return x0;
        }
        return x0 + static_cast<int>((x1 - x0) * (static_cast<double>(std::clamp<REFERENCE_TIME>(rt, 0, dur)) / dur));
    };
    RECT rTrack = { x0, seekCy - thick / 2, x1, seekCy - thick / 2 + thick };
    FillSolid(hdc, rTrack, kTrackColor);
    // The playhead dot (and the filled line) glide to the playing position instead of jumping,
    // e.g. when a seek lands: eased by the time since the last drawing, snapped when within half a
    // pixel. While it's still moving, OnTick draws the bar every frame (m_bDotMoving).
    REFERENCE_TIME dotPos = pos;
    if (!preview) {
        const ULONGLONG nowDot = GetTickCount64();
        const float anim = CTvMode::AnimScale();
        const double pxPerRt = (dur > 0 && x1 > x0) ? static_cast<double>(x1 - x0) / dur : 0.0;
        if (m_rtDot < 0 || anim <= 0.0f || !CTvMode::IsOn(TvOpt::SmoothPlayhead) || pxPerRt <= 0.0 || dur != m_rtDotDur || nowDot - m_nDotTick > 1000) {
            m_rtDot = pos; // first drawing, no animations, other file, or the bar was away
        } else {
            const double dtMs = static_cast<double>(std::min<ULONGLONG>(nowDot - m_nDotTick, 50));
            const double k = 1.0 - std::exp(-dtMs / (90.0 * anim));
            m_rtDot += static_cast<REFERENCE_TIME>((pos - m_rtDot) * k);
            if (std::abs(static_cast<double>(pos - m_rtDot)) * pxPerRt < 0.5) {
                m_rtDot = pos;
            }
        }
        m_nDotTick = nowDot;
        m_rtDotDur = dur;
        m_bDotMoving = (m_rtDot != pos);
        dotPos = m_rtDot;
    }
    const int xPos = xFor(dotPos);
    RECT rFill = { x0, rTrack.top, xPos, rTrack.bottom };
    FillSolid(hdc, rFill, kFocusColor);
    if (hasChapters) {
        // Chapter starts: small gaps cut into the line, so it reads as segments
        const int gap = std::max(2, unit / 12);
        for (const Chapter& c : chapters) {
            if (c.rt > 0 && c.rt < dur) {
                const int xc = xFor(c.rt);
                RECT rGap = { xc - gap / 2, rTrack.top - 1, xc - gap / 2 + gap, rTrack.bottom + 1 };
                FillSolid(hdc, rGap, kPanelColor);
            }
        }
    }
    // the dot at its exact (sub-pixel) place, so a slow glide doesn't step pixel by pixel
    const float xDot = (dur > 0 && x1 > x0)
                       ? x0 + static_cast<float>((x1 - x0) * (static_cast<double>(std::clamp<REFERENCE_TIME>(dotPos, 0, dur)) / dur))
                       : static_cast<float>(xPos);
    canvas.FillCircleAA(xDot, static_cast<float>(seekCy),
                        seekFocused ? unit * 0.4f : unit * 0.25f, seekFocused ? kTextColor : kFocusColor);

    // Seek preview (marker + "target (+offset)"), or the time under the mouse when hovering.
    // The time is plain text above the track, no box behind it.
    const REFERENCE_TIME bubbleTime = preview ? -1 : (m_rtPreview >= 0) ? m_rtPreview : m_rtHover;
    if (bubbleTime >= 0) {
        const int xb = xFor(bubbleTime);
        m_nThumbX = xb;
        {
            // Seek target / mouse hover: a short white pill across the track (60 % of the old
            // line's height, rounded ends)
            const int pw = std::max(4, unit / 7) / 2 * 2; // even width, so it centres on xb
            const int hh = unit * 3 / 10;                  // half height
            RECT rMid = { xb - pw / 2, seekCy - hh + pw / 2, xb + pw / 2, seekCy + hh - pw / 2 };
            FillSolid(hdc, rMid, kTextColor);
            canvas.FillCircleAA(static_cast<float>(xb), static_cast<float>(rMid.top), pw / 2.0f, kTextColor);
            canvas.FillCircleAA(static_cast<float>(xb), static_cast<float>(rMid.bottom), pw / 2.0f, kTextColor);
        }

        CStringW bubble = FormatTime(bubbleTime);
        if (m_rtPreview >= 0) {
            const REFERENCE_TIME delta = m_rtPreview - pos;
            bubble.AppendFormat(L"  (%s%s)", delta < 0 ? L"-" : L"+", FormatTime(delta < 0 ? -delta : delta).GetString());
        }
        const int bw = TextWidth(hdc, fontBubble, bubble) + unit;
        int bx = std::clamp(xb - bw / 2, margin, outW - margin - bw);
        RECT rBubble = { bx, bubbleCy - unit * 4 / 10, bx + bw, bubbleCy + unit * 4 / 10 };
        DrawLine(hdc, fontBubble, kTextColor, bubble, rBubble, DT_CENTER);
    }

    // Chapter name under the line: the chapter at the seek / hover target (bright), otherwise
    // the current chapter (dim), centred under that spot.
    if (hasChapters) {
        const REFERENCE_TIME at = bubbleTime >= 0 ? bubbleTime : pos;
        const Chapter* cur = nullptr;
        for (const Chapter& c : chapters) {
            if (c.rt <= at) {
                cur = &c;
            }
        }
        if (cur && !cur->name.IsEmpty()) {
            const RawText raw(true); // the chapter's own name
            // A little smaller than the times, starting below the focused playhead dot (radius 0.4)
            HFONT fontChapter = MakeFont(unit * 504 / 1000, FW_NORMAL); // 5 % up from 0.48
            const int nameW = std::min(TextWidth(hdc, fontChapter, cur->name) + unit, (x1 - x0));
            const int xc = xFor(at);
            const int nx = std::clamp(xc - nameW / 2, x0, std::max(x0, x1 - nameW));
            RECT rName = { nx, seekCy + unit * 45 / 100, nx + nameW, seekCy + unit * 45 / 100 + chapterRowH };
            DrawLine(hdc, fontChapter, bubbleTime >= 0 ? kTextColor : kDimTextColor, cur->name, rName, DT_CENTER);
            ReleaseFont(fontChapter);
        }
    }

    if (seekOnly) {
        SelectObject(hdc, oldFont);
        ReleaseFont(fontTime);
        ReleaseFont(fontIcon);
        ReleaseFont(fontBubble);
        Present(ElemMenu, SlotBar, 0, barY, 0, kBarAlpha, 2, outH * 3 / 100);
        m_hitButtons.clear();
        return;
    }

    // --- Button row
    struct Btn { BarButton id; LPCWSTR icon; int li = -1; }; // li: index in BarLayout(); -2 = the editing "+"
    // The font has "10 s back" / "30 s forward" icons; other skip values get a plain
    // arrow with the seconds drawn inside.
    const int skipBack = CTvMode::Get(TvOpt::SkipBackSec);
    const int skipFwd = CTvMode::Get(TvOpt::SkipFwdSec);
    // Buttons and their order come from the "Bar buttons" submenu.
    const bool muted = pMF->IsMuted();
    const int volume = pMF->GetVolume();
    auto iconFor = [&](BarButton b) -> LPCWSTR {
        switch (b) {
            case BarButton::Prev: return kIconPrev;
            case BarButton::Back10: return kIconSkipRing; // drawn mirrored, seconds inside
            case BarButton::PlayPause: return playing ? kIconPause : kIconPlay;
            case BarButton::Fwd30: return kIconSkipRing;
            case BarButton::Next: return kIconNext;
            case BarButton::Stats: return kIconStats;
            case BarButton::VideoInfo: return kIconInfoBadge; // one Info button (video / audio inside)
            case BarButton::AudioInfo: return kIconAudioInfo;
            case BarButton::Subtitles: return kIconCC;
            case BarButton::Audio: return kIconAudio;
            case BarButton::Video: return kIconVideo;
            case BarButton::Chapters: return kIconChapters;
            case BarButton::Playlists: return kIconDisc;
            case BarButton::Settings: return kIconSettings;
            case BarButton::Fullscreen: return pMF->IsFullScreenMode() ? kIconWindowed : kIconFullscreen;
            case BarButton::Power: return kIconPower;
            case BarButton::Shaders: return kIconShaders;
            case BarButton::Volume: return muted || volume <= 0 ? kIconMute : volume < 34 ? kIconVol1 : volume < 67 ? kIconVol2 : kIconVol3;
            default: return L"";
        }
    };
    std::vector<Btn> left, right;
    const auto barLayout = BarLayout();
    for (int li = 0; li < static_cast<int>(barLayout.size()); li++) {
        const BarItem& it = barLayout[li];
        // Chapters, Blu-ray playlists: only for files that have them (always while editing, so they can be placed)
        if (it.on && (it.id != BarButton::Chapters || hasChapters || editing) && (it.id != BarButton::Playlists || HasPlaylists() || editing)) {
            (IsLeftButton(it.id) ? left : right).push_back({ it.id, iconFor(it.id), li });
        }
    }
    // Editing in place: the selected item (index in BarLayout(), -2 = the "+")
    int editSelLi = -3;
    if (editing) {
        const auto items = BarEditItems();
        editSelLi = (m_nBarEditSel >= 0 && m_nBarEditSel < static_cast<int>(items.size())) ? items[m_nBarEditSel] : -2;
    }
    // The preview under the Buttons list: the focused row's button (or separator) marked the same way
    // (lighter while it's picked up); a hidden button isn't on the bar, so nothing is marked
    int listSelLi = -3;
    if (preview && m_page == Page::OptionsSection && m_nFocus >= 0 && m_nFocus < static_cast<int>(m_rows.size()) &&
        m_rows[m_nFocus].kind == RowKind::BarItemRow) {
        listSelLi = m_rows[m_nFocus].data;
    }
    if (about == TvOpt::SkipBackSec || about == TvOpt::SkipFwdSec) {
        const BarButton id = about == TvOpt::SkipBackSec ? BarButton::Back10 : BarButton::Fwd30;
        for (int li = 0; li < static_cast<int>(barLayout.size()); li++) {
            if (barLayout[li].on && barLayout[li].id == id) {
                listSelLi = li;
            }
        }
    }
    const COLORREF selColor = (editing ? m_bBarEditCarry : m_nMovingItem >= 0) ? Mix(kFocusColor, kTextColor, 0.35f) : kFocusColor;
    HFONT fontSkipNum = MakeFont(unit * 32 / 100, FW_SEMIBOLD);
    HFONT fontBadge = MakeFont(unit * 17 / 10 * 30 / 100, FW_NORMAL, L"Segoe MDL2 Assets");

    const int cell = unit * 17 / 10;
    if (!preview) {
        m_hitButtonR = cell / 2;
    }
    // Volume: mute button, then a level slider and the number
    const int volSliderW = unit * 3;
    const int volTextW = TextWidth(hdc, fontTime, L"100") + unit / 3;
    const int volExtra = unit / 3 + volSliderW + unit / 3 + volTextW;
    auto widthOf = [&](const Btn& b) { return b.id == BarButton::Volume ? cell + volExtra : cell; };

    // Place all buttons first, so the focus circle can be drawn underneath the icons.
    std::vector<std::pair<Btn, int>> placed; // button, centre x of its icon
    int cx = margin;
    for (const auto& b : left) {
        placed.push_back({ b, cx + cell / 2 });
        cx += widthOf(b);
    }
    const int endsAtX = cx;
    // Right side: thin separators (with a little extra room) where the layout has them (TV options >
    // Control bar > Buttons; by default between the kinds of buttons). Every one is shown, also two in
    // a row; only ones at the very start or end of the right side are left out.
    if (!editing) { // while editing every separator shows, so it can be selected
        std::vector<Btn> kept;
        for (size_t i = 0; i < right.size(); i++) {
            if (right[i].id == BarButton::Separator && kept.empty()) {
                continue;
            }
            kept.push_back(right[i]);
        }
        while (!kept.empty() && kept.back().id == BarButton::Separator) {
            kept.pop_back();
        }
        right = std::move(kept);
    } else {
        right.push_back({ BarButton::Count, L"\xE710", -2 }); // the "+" (Segoe MDL2 "Add")
    }
    const int sepGap = unit * 6 / 10;
    int rightW = 0;
    for (const auto& b : right) {
        rightW += b.id == BarButton::Separator ? sepGap : widthOf(b);
    }
    std::vector<std::pair<int, int>> separators; // x of each separator line, its layout index
    const int rightX = outW - margin - rightW; // where the right side begins
    cx = rightX;
    for (const auto& b : right) {
        if (b.id == BarButton::Separator) {
            separators.push_back({ cx + sepGap / 2, b.li });
            cx += sepGap;
            continue;
        }
        placed.push_back({ b, cx + cell / 2 });
        cx += widthOf(b);
    }
    int editLabelX = -1; // editing: where the selected item is (for its line of key hints)
    for (const auto& sp : separators) {
        const int sx = sp.first;
        if ((editing && sp.second == editSelLi) || sp.second == listSelLi) {
            // the selected separator: an accent pill around its line (lighter while picked up)
            const float hw = unit * 0.22f, hh = unit * 0.55f;
            canvas.FillRoundPolyAA({ { sx - hw, buttonCy - hh }, { sx + hw, buttonCy - hh }, { sx + hw, buttonCy + hh }, { sx - hw, buttonCy + hh } },
                                   hw, selColor);
            markLinear(static_cast<float>(sx), static_cast<float>(buttonCy), hw, hh, selColor);
            editLabelX = sx;
        }
        const int lineW = std::max(1, unit / 20);
        RECT rSep = { sx - lineW / 2, buttonCy - unit * 4 / 10, sx - lineW / 2 + lineW, buttonCy + unit * 4 / 10 };
        FillSolid(hdc, rSep, kTrackColor);
    }
    if (!preview) {
        m_hitVolume = {};
        m_hitVolumeX0 = m_hitVolumeX1 = 0;
    }

    if (!preview && m_nBarRow != m_nLastBarRowDrawn) {
        m_buttonFade.valid = false; // coming from the seek row: the circle appears at once
        m_nLastBarRowDrawn = m_nBarRow;
    }
    float btnFadeT = 1.0f; // focus circle crossfade: how far in, and the button fading out (-1 none)
    int btnFadePrev = -1;
    if (editing) {
        // Editing in place: the selected button on the accent circle (lighter while picked up)
        for (const auto& p : placed) {
            if (p.first.li == editSelLi) {
                canvas.FillCircleAA(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f, selColor);
                markLinear(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f, cell * 0.45f, selColor);
                editLabelX = p.second;
            }
        }
    } else if (listSelLi != -3) {
        for (const auto& p : placed) {
            if (p.first.li == listSelLi) {
                canvas.FillCircleAA(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f, selColor);
                markLinear(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f, cell * 0.45f, selColor);
            }
        }
    } else if (barRow == 1) {
        // Crossfade the focus circle from the previous button to the new one (the preview's demo
        // selection just shows the circle: the crossfade state belongs to the real bar)
        bool running = false;
        int prev = -1;
        const float t = demoFocus ? 1.0f : m_buttonFade.Progress(static_cast<int>(m_barButton), running, prev);
        if (running) {
            m_bDirty = true;
        }
        btnFadeT = t; // the name under the button crossfades with it
        btnFadePrev = prev;
        for (const auto& p : placed) {
            const int id = static_cast<int>(p.first.id);
            const float amount = (id == static_cast<int>(focusedButton)) ? t : (id == prev ? 1.0f - t : 0.0f);
            if (amount > 0.0f) {
                canvas.FillCircleAA(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f,
                                    Mix(kPanelColor, kFocusColor, amount));
                // a faded circle is a mix of panel and accent: its opacity follows that mix
                markLinear(static_cast<float>(p.second), static_cast<float>(buttonCy), cell * 0.45f, cell * 0.45f, kFocusColor);
            }
        }
    }

    // TV options "Control bar icon brightness / opacity": the icons of the buttons that aren't selected
    // (the selected one stays full, on its accent circle)
    const float iconBright = CTvMode::Get(TvOpt::BarIconBrightness) / 100.0f;
    const float iconOpacity = CTvMode::Get(TvOpt::BarIconOpacity) / 100.0f;
    const COLORREF iconColor = Mix(kPanelColor, RGB(static_cast<BYTE>(GetRValue(kTextColor) * iconBright), static_cast<BYTE>(GetGValue(kTextColor) * iconBright),
                                                    static_cast<BYTE>(GetBValue(kTextColor) * iconBright)),
                                   iconOpacity);
    const COLORREF fullTextColor = kTextColor;
    const bool updateWaits = CTvUpdate::Instance().Waiting();
    auto drawButton = [&](const Btn& b, int cx) {
        // everything below draws the icon in kTextColor: this local one is the icon colour for it
        const bool selected = editing ? (b.li == editSelLi) : listSelLi != -3 ? (b.li == listSelLi) : (barRow == 1 && b.id == focusedButton);
        const COLORREF kTextColor = selected ? fullTextColor : iconColor;
        hitButtons.push_back({ b.id, { cx, barY + buttonCy } });
        RECT r = { cx - cell / 2, buttonCy - cell / 2, cx + cell / 2, buttonCy + cell / 2 };
        if (b.id == BarButton::Back10 || b.id == BarButton::Fwd30) {
            // Skip buttons: a round arrow (clockwise = forward, mirrored = back) with the seconds
            // centred inside, the same for every skip length.
            if (b.id == BarButton::Back10) {
                const int oldMode = SetGraphicsMode(hdc, GM_ADVANCED);
                XFORM mirror = { -1.0f, 0.0f, 0.0f, 1.0f, static_cast<float>(cx * 2), 0.0f };
                SetWorldTransform(hdc, &mirror);
                DrawLine(hdc, fontIcon, kTextColor, b.icon, r, DT_CENTER);
                ModifyWorldTransform(hdc, nullptr, MWT_IDENTITY);
                SetGraphicsMode(hdc, oldMode);
            } else {
                DrawLine(hdc, fontIcon, kTextColor, b.icon, r, DT_CENTER);
            }
            CStringW num;
            num.Format(L"%d", b.id == BarButton::Back10 ? skipBack : skipFwd);
            DrawLine(hdc, fontSkipNum, kTextColor, num, r, DT_CENTER);
        } else if (b.id == BarButton::AudioInfo) {
            // Two glyphs: video / a note, with a small "i" badge in the lower right corner, set on
            // a disc of whatever is behind it (bar or focus circle) so it cuts cleanly into the icon.
            const float bx = cx + cell * 0.21f, by = buttonCy + cell * 0.17f, br = cell * 0.15f;
            GdiFlush();
            const int sx = std::clamp(static_cast<int>(bx), 0, outW - 1), sy = std::clamp(static_cast<int>(by), 0, barH - 1);
            const BYTE* px = canvas.Bits() + (static_cast<size_t>(sy) * outW + sx) * 4;
            const COLORREF behind = RGB(px[2], px[1], px[0]);
            DrawLine(hdc, fontIcon, kTextColor, b.icon, r, DT_CENTER);
            canvas.FillCircleAA(bx, by, br * 1.25f, behind);
            RECT rBadge = { static_cast<LONG>(bx - br * 2), static_cast<LONG>(by - br * 2), static_cast<LONG>(bx + br * 2),
                            static_cast<LONG>(by + br * 2) };
            DrawLine(hdc, fontBadge, kTextColor, kIconInfoBadge, rBadge, DT_CENTER);
        } else if (b.id == BarButton::Settings && updateWaits) {
            // a new version waits: its mark on the lower right corner, cut cleanly into the icon as the badge above
            const float bx = cx + cell * 0.19f, by = buttonCy + cell * 0.17f, br = cell * 0.16f; // (the cut-out stays inside the focus circle)
            GdiFlush();
            const int sx = std::clamp(static_cast<int>(bx), 0, outW - 1), sy = std::clamp(static_cast<int>(by), 0, barH - 1);
            const BYTE* px = canvas.Bits() + (static_cast<size_t>(sy) * outW + sx) * 4;
            const COLORREF behind = RGB(px[2], px[1], px[0]);
            DrawLine(hdc, fontIcon, kTextColor, b.icon, r, DT_CENTER);
            GdiFlush();
            canvas.FillCircleAA(bx, by, br * 1.22f, behind);
            DrawUpdateMark(canvas, bx, by, br, selected ? fullTextColor : kFocusColor, selected ? kFocusColor : fullTextColor);
        } else if (b.id == BarButton::Stats) {
            // madVR: our own mark, a cube (a pointy-top hexagon in three faces with thin gaps), with
            // "m" on the top face and "V", "R" on the two lower faces, each letter centred in its face
            // and cut out in the colour behind the mark (the bar, or the focus circle).
            GdiFlush();
            const int sy = std::clamp(buttonCy, 0, barH - 1), sx = std::clamp(cx, 0, outW - 1);
            const BYTE* px = canvas.Bits() + (static_cast<size_t>(sy) * outW + sx) * 4;
            const COLORREF behind = RGB(px[2], px[1], px[0]);
            using P = std::pair<float, float>;
            const float r = cell * 0.36f, fcx = static_cast<float>(cx), fcy = static_cast<float>(buttonCy);
            P V[6];
            for (int i = 0; i < 6; i++) {
                const double a = M_PI / 180.0 * (60 * i - 90);
                V[i] = { fcx + static_cast<float>(r * cos(a)), fcy + static_cast<float>(r * sin(a)) };
            }
            const P C = { fcx, fcy };
            const std::vector<P> faces[3] = { { V[5], V[0], V[1], C }, { V[5], C, V[3], V[4] }, { C, V[1], V[2], V[3] } };
            const LPCWSTR letters[3] = { L"m", L"V", L"R" };
            HFONT fontFace = MakeFont(static_cast<int>(cell * 0.21f), FW_BOLD);
            // drawn as outlines, like the other icons: each face as before (rounded, with the thin gaps),
            // then the same face a stroke smaller in the colour behind it; the letters in the icon colour
            const float stroke = cell * 0.04f, faceRad = cell * 0.035f, faceGap = cell * 0.012f;
            for (int f = 0; f < 3; f++) {
                canvas.FillRoundPolyAA(faces[f], faceRad, kTextColor, faceGap);
                // (at least ~1 px of rounding: with none, the routine only half-covers the inside)
                canvas.FillRoundPolyAA(faces[f], std::max(1.0f, faceRad - stroke), behind, faceGap + stroke);
            }
            // Each letter lies on its face's plane: slanted along the two sides; on the top it stays
            // upright and is only flattened (seen from above at an angle), so it still reads as "m"
            // (x axis, then the letter's "down" axis, as GDI world transforms).
            const float axes[3][4] = { { 1.1f, 0.0f, 0.0f, 0.62f }, { 0.866f, 0.5f, 0.0f, 1.0f }, { 0.866f, -0.5f, 0.0f, 1.0f } };
            for (int f = 0; f < 3; f++) {
                float mx = 0.0f, my = 0.0f;
                for (const auto& q : faces[f]) {
                    mx += q.first / 4.0f;
                    my += q.second / 4.0f;
                }
                // what the letter actually draws (slanted / flattened as on screen) centred on its face to a
                // quarter pixel: its character box isn't centred on it, and GDI only places whole pixels
                const LONG half = static_cast<LONG>(cell / 4);
                const RECT rl = { -half, -half, half, half };
                CStringW key;
                key.Format(L"cube|%s|%d", letters[f], cell);
                DrawTextCentredAA(canvas.Bits(), outW, barH, fontFace, letters[f], axes[f], rl, mx, my, kTextColor, key);
            }
            ReleaseFont(fontFace);
        } else if (b.id == BarButton::Video) {
            // The film frame with a small play arrow in its middle: the arrow's centre of mass on the
            // centre of the frame as drawn (the glyph isn't centred in its character box)
            DrawLine(hdc, fontIcon, kTextColor, b.icon, r, DT_CENTER);
            float ox = 0.0f, oy = 0.0f;
            const RECT r0 = { -cell / 2, -cell / 2, cell / 2, cell / 2 };
            CStringW key;
            key.Format(L"film|%d", cell);
            InkCentre(fontIcon, b.icon, nullptr, r0, key, ox, oy);
            const float px = cx + ox, py = buttonCy + oy, s = unit * 0.11f; // s: half the arrow's height
            canvas.FillRoundPolyAA({ { px - s * 0.577f, py - s }, { px + s * 1.155f, py }, { px - s * 0.577f, py + s } }, s * 0.12f, kTextColor);
        } else if (b.id == BarButton::VideoInfo) {
            // The info glyph's drawing isn't centred in its character box: centre its ink instead
            RECT rc = r;
            HGDIOBJ old = SelectObject(hdc, fontIcon);
            GLYPHMETRICS gm = {};
            const MAT2 identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
            TEXTMETRICW tm = {};
            GetTextMetricsW(hdc, &tm);
            if (GetGlyphOutlineW(hdc, b.icon[0], GGO_METRICS, &gm, 0, nullptr, &identity) != GDI_ERROR) {
                const int inkCx = gm.gmptGlyphOrigin.x + static_cast<int>(gm.gmBlackBoxX) / 2; // from the pen position
                const int inkCy = tm.tmAscent - gm.gmptGlyphOrigin.y + static_cast<int>(gm.gmBlackBoxY) / 2; // from the cell top
                OffsetRect(&rc, gm.gmCellIncX / 2 - inkCx, tm.tmHeight / 2 - inkCy);
            }
            SelectObject(hdc, old);
            DrawLine(hdc, fontIcon, kTextColor, b.icon, rc, DT_CENTER);
        } else {
            // Shaders: dimmed while off
            const bool dim = (b.id == BarButton::Shaders && !ShadersOn(pMF));
            DrawLine(hdc, fontIcon, dim ? kDimTextColor : kTextColor, b.icon, r, DT_CENTER);
        }
        if (b.id == BarButton::Volume) {
            // Level slider (dimmed while muted) and the number
            const int sx0 = cx + cell / 2 + unit / 3;
            const int sx1 = sx0 + volSliderW;
            const int th = std::max(2, unit / 10);
            RECT rT = { sx0, buttonCy - th / 2, sx1, buttonCy - th / 2 + th };
            FillSolid(hdc, rT, kTrackColor);
            const int sxv = sx0 + (sx1 - sx0) * std::clamp(volume, 0, 100) / 100;
            RECT rV = { sx0, rT.top, sxv, rT.bottom };
            FillSolid(hdc, rV, muted ? kDimTextColor : kFocusColor);
            canvas.FillCircleAA(static_cast<float>(sxv), static_cast<float>(buttonCy), unit * 0.18f, muted ? kDimTextColor : kTextColor);
            CStringW num;
            num.Format(L"%d", muted ? 0 : volume);
            RECT rNum = { sx1 + unit / 3, buttonCy - unit / 2, sx1 + unit / 3 + volTextW, buttonCy + unit / 2 };
            DrawLine(hdc, fontTime, muted ? kDimTextColor : kTextColor, num, rNum, DT_LEFT);
            if (!preview) {
                // generous hit area around the slider (output coordinates)
                m_hitVolume = { sx0 - unit / 4, barY + buttonCy - unit / 2, sx1 + unit / 4, barY + buttonCy + unit / 2 };
                m_hitVolumeX0 = sx0;
                m_hitVolumeX1 = sx1;
            }
        }
    };
    for (const auto& p : placed) {
        drawButton(p.first, p.second);
    }
    // Name of the selected / hovered button, under it
    if ((!preview || demoFocus) && labelRowH > 0) {
        CStringW label;
        int labelX = 0;
        auto nameOf = [&](BarButton id) -> CStringW {
            CStringW s;
            switch (id) {
                case BarButton::Back10: s.Format(TvFmt(L"Back %d s"), skipBack); break;
                case BarButton::Fwd30: s.Format(TvFmt(L"Forward %d s"), skipFwd); break;
                case BarButton::PlayPause: s = TvText(playing ? L"Pause" : L"Play"); break;
                case BarButton::Volume: s = muted ? L"Volume (muted)" : L"Volume"; break;
                case BarButton::Stats: s = L"madVR"; break;
                case BarButton::Shaders: s = ShadersOn(pMF) ? L"Shaders: on" : L"Shaders: off"; break;
                default: s = BarButtonName(id); break;
            }
            return s;
        };
        CStringW prevLabel; // the name fading out with the previous button's circle
        int prevX = 0;
        if (editing) {
            // Editing in place: what's selected and what the keys do
            labelX = editLabelX;
            if (editSelLi == -2) {
                label = L"Add a button or separator   OK open   Back done";
            } else if (editSelLi >= 0 && editSelLi < static_cast<int>(barLayout.size())) {
                const BarButton id = barLayout[editSelLi].id;
                const CStringW name = BarButtonName(id);
                if (m_bBarEditCarry) {
                    label.Format(TvFmt(L"%s   %s%s move   OK put down"), name.GetString(), kTriLeft, kTriRight);
                } else if (id == BarButton::Separator || CanHide(id)) {
                    label.Format(TvFmt(L"%s   OK move   %s remove   Back done"), name.GetString(), kTriDown);
                } else {
                    label.Format(TvFmt(L"%s   OK move   Back done"), name.GetString()); // always shown
                }
            }
        } else if (barRow == 1) {
            for (const auto& p : placed) {
                if (p.first.id == focusedButton) {
                    labelX = p.second;
                    label = nameOf(focusedButton);
                } else if (btnFadeT < 1.0f && static_cast<int>(p.first.id) == btnFadePrev) {
                    prevX = p.second;
                    prevLabel = nameOf(p.first.id);
                }
            }
        }
        // In the bar's bottom padding, right under the button. While the focus circle crossfades, the
        // old name fades out and the new one in with it (same timing; Animations Off: at once). Drawn as
        // a mix with the panel, marked so it stays see-through while faint (LinearArea).
        HFONT fontLabel = MakeFont(unit * 40 / 100, FW_NORMAL);
        auto drawLabel = [&](const CStringW& s, int x, float amount) {
            if (s.IsEmpty() || amount <= 0.0f) {
                return;
            }
            const int halfW = TextWidth(hdc, fontLabel, s) / 2 + unit / 4;
            const int lx = std::clamp(x, margin / 2 + halfW, outW - margin / 2 - halfW);
            RECT rLabel = { lx - halfW, buttonCy + cell / 2 - unit / 10, lx + halfW, buttonCy + cell / 2 - unit / 10 + labelRowH };
            if (amount >= 1.0f) {
                DrawLine(hdc, fontLabel, kTextColor, s, rLabel, DT_CENTER);
                return;
            }
            DrawLine(hdc, fontLabel, Mix(kPanelColor, kTextColor, amount), s, rLabel, DT_CENTER);
            linear.push_back({ rLabel, kTextColor });
        };
        drawLabel(prevLabel, prevX, 1.0f - btnFadeT);
        drawLabel(label, labelX, editing ? 1.0f : btnFadeT);
        ReleaseFont(fontLabel);
    }
    // Clock and "Ends at", each optional: "21:12  .  Ends at 23:15"
    {
        CStringW info, clock, ends;
        // the "Clock" row is about how the time looks: the preview shows it there even when it's off
        if (CTvMode::IsOn(TvOpt::ShowClock) || about == TvOpt::ClockFormat) {
            SYSTEMTIME st = {};
            GetLocalTime(&st);
            clock = info = ClockTime(st);
        }
        if (dur > 0 && CTvMode::IsOn(TvOpt::ShowEndsAt)) {
            if (!info.IsEmpty()) {
                info += L"   ";
                info += kDotSep;
                info += L"   ";
            }
            ends = EndsAt(dur - pos);
            info += ends;
        }
        // a clear gap after the last playback button; no room for all of it (a large bar): one of them, or neither
        RECT rEnds = { endsAtX + unit * 7 / 10, buttonCy - unit / 2, rightX - unit / 2, buttonCy + unit / 2 };
        for (const CStringW& shorter : { ends, clock, CStringW() }) {
            if (TextWidth(hdc, fontTime, info) <= rEnds.right - rEnds.left) {
                break;
            }
            info = shorter;
        }
        // what the focused option is about: the clock, "Ends at", or both ("Clock" is the format of both)
        const CStringW part = about == TvOpt::ShowClock ? clock : about == TvOpt::ShowEndsAt ? ends : about == TvOpt::ClockFormat ? info : CStringW();
        if (!part.IsEmpty() && info.Find(part) >= 0) {
            // the clock is written first: at the left, or at the right in right-to-left languages
            const int w = TextWidth(hdc, fontTime, info), partW = TextWidth(hdc, fontTime, part);
            const bool atLeft = part == info || (part == clock) != (RtlReading(info) != 0);
            RECT rPart = rEnds;
            rPart.left += atLeft ? 0 : w - partW;
            rPart.right = rPart.left + partW;
            markText(rPart);
            GdiFlush();
            SaveDC(hdc);
            ExcludeClipRect(hdc, rPart.left, rPart.top, rPart.right, rPart.bottom);
            DrawLine(hdc, fontTime, kDimTextColor, info, rEnds, DT_LEFT);
            RestoreDC(hdc, -1);
            SaveDC(hdc);
            IntersectClipRect(hdc, rPart.left, rPart.top, rPart.right, rPart.bottom);
            DrawLine(hdc, fontTime, kTextColor, info, rEnds, DT_LEFT);
            RestoreDC(hdc, -1);
        } else if (!info.IsEmpty()) {
            DrawLine(hdc, fontTime, kDimTextColor, info, rEnds, DT_LEFT);
        }
    }

    SelectObject(hdc, oldFont);
    ReleaseFont(fontTime);
    ReleaseFont(fontIcon);
    ReleaseFont(fontBubble);
    ReleaseFont(fontSkipNum);
    ReleaseFont(fontBadge);

    // The bar rises from the bottom edge as it fades in. The preview (under TV options, its own
    // element just below the list) fades with its own fade and slides up from the screen edge.
    PerfMark("draw");
    if (preview) {
        Present(ElemPreview, SlotPreview, 0, barY, 0, kBarAlpha, 4, drawH);
    } else {
        Present(ElemMenu, SlotBar, 0, barY, 0, kBarAlpha, 2, outH * 3 / 100);
    }
    if (!preview) {
        m_hitButtons = std::move(hitButtons);
    }
}

const CTvMenu::Row* CTvMenu::PreviewRow() const
{
    if (m_page == Page::Choices) {
        return m_choicePage == Page::OptionsSection ? &m_choiceRow : nullptr;
    }
    return (m_page == Page::OptionsSection && m_nFocus >= 0 && m_nFocus < static_cast<int>(m_rows.size())) ? &m_rows[m_nFocus] : nullptr;
}

// The focused TV option is about how a selected bar button looks: the preview shows one selected
bool CTvMenu::PreviewShowsSelection() const
{
    const Row* row = PreviewRow();
    if (!m_bOpen || !row || row->kind != RowKind::Option) {
        return false;
    }
    const int opt = row->data;
    return opt == static_cast<int>(TvOpt::ButtonLabels) || opt == static_cast<int>(TvOpt::BarIconBrightness) ||
           opt == static_cast<int>(TvOpt::BarIconOpacity);
}

void CTvMenu::UpdateBarPreview()
{
    // While an option that changes the bottom bar is focused (or the colour picker is open),
    // the bar is shown under the list so each step is visible; likewise a sample subtitle for
    // "Subtitle opacity". Removed as soon as the focus moves on or the page closes.
    const Row* row = PreviewRow();
    const int opt = (row && row->kind == RowKind::Option) ? row->data : -1;
    static const TvOpt barOptions[] = {
        TvOpt::BarSizePct, TvOpt::BarRaise, TvOpt::BarFill, TvOpt::BackgroundOpacity, TvOpt::BarOpacity, TvOpt::BackgroundColour, TvOpt::AccentColour,
        TvOpt::AccentBrightness, TvOpt::FontFace,
        TvOpt::TimeDisplay, TvOpt::ShowClock, TvOpt::ClockFormat, TvOpt::ShowEndsAt, TvOpt::StatsButton, TvOpt::VideoInfoButton,
        TvOpt::AudioInfoButton, TvOpt::SkipBackSec, TvOpt::SkipFwdSec, TvOpt::ButtonLabels, TvOpt::BarIconBrightness,
        TvOpt::BarIconOpacity,
    };
    const bool subPicker = m_page == Page::ColourPicker && m_nPickerTarget == 2; // subtitle colour: the sample subtitle shows
    bool wantBar = (opt == static_cast<int>(TvOpt::PauseCardBar) && CTvMode::IsOn(TvOpt::PauseCardBar)) || // off: the card takes the bar's place
                   (m_page == Page::ColourPicker && !subPicker) || (row &&(row->kind == RowKind::OpenPicker || row->kind == RowKind::BarItemRow));
    for (TvOpt o : barOptions) {
        wantBar = wantBar || opt == static_cast<int>(o);
    }
    wantBar = (wantBar || (OnThumbPage() && ThumbPageHasRoom())) && m_bOpen;
    const bool wantSub = m_bOpen && (OnSubStylePage() || subPicker || m_page == Page::Curve); // sample subtitle for the whole page

    // Fades in when wanted and out when not (OnTick steps m_fPreviewFade towards the target)
    m_fPreviewTarget = wantBar ? 1.0f : 0.0f;
    if (CTvMode::AnimScale() <= 0.0f) {
        m_fPreviewFade = m_fPreviewTarget; // animations off
    }
    if (wantBar && m_bScrollGlide && m_fPreviewFade >= 1.0f && m_shown[ElemPreview].valid) {
        // the list is gliding and the bar under it hasn't changed: keep the frames light
    } else if (wantBar || m_fPreviewFade > 0.0f) {
        RenderBar(true);
    } else if (m_hbmPreview || m_shown[ElemPreview].valid) {
        HideElement(ElemPreview);
        if (m_hbmPreview) {
            DeleteObject(m_hbmPreview);
            m_hbmPreview = nullptr;
        }
    }
    m_fCardSampleTarget = m_bOpen && opt == static_cast<int>(TvOpt::PauseCardBar) && CTvMode::IsOn(TvOpt::PauseScreenOn) ? 1.0f : 0.0f;
    if (CTvMode::AnimScale() <= 0.0f) {
        m_fCardSample = m_fCardSampleTarget;
    }
    UpdateCardSample();
    RenderShapeTest();
    if (wantSub) {
        HideFilterSubtitles(true);
        RenderSubtitlePreview();
    } else if (m_hbmSubPreview) {
        HideFilterSubtitles(false);
        if (m_pRawOsd) {
            m_pRawOsd->OsdSetBitmap(kSubPreviewOsdName, nullptr);
        }
        DeleteObject(m_hbmSubPreview);
        m_hbmSubPreview = nullptr;
    }
}

// The pause card as it comes with the option as it is: above the bar, or in its own place without the bar. Beside the
// list when that covers its place, there smaller if it has to be.
void CTvMenu::UpdateCardSample()
{
    const float fade = std::clamp(m_fFade, 0.0f, 1.0f) * m_fCardSample;
    if (!m_pOsd || fade <= 0.0f) {
        if (m_hbmCardSample) {
            if (m_pOsd) {
                m_pOsd->OsdSetBitmap(kCardSampleOsdName, nullptr);
            }
            DeleteObject(m_hbmCardSample);
            m_hbmCardSample = nullptr;
        }
        m_nCardSampleTo = INT_MIN; // comes at its place the next time
        return;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    const int above = CTvMode::IsOn(TvOpt::PauseCardBar) ? BarHeightAt(outH) : 0;
    ReadCard(m_pMainFrame, true);
    m_fCardDetail = 1.0f;
    SIZE box = {};
    int pad = 0;
    HBITMAP hbm = DrawCard(outW, outH, true, fade, box, pad);
    POINT at = CardAt(TvCard::Pause, outW, outH, box, pad, above);
    const RECT& list = m_elemRect;
    if (hbm && at.x < list.right + pad && at.x + box.cx + pad > list.left && at.y < list.bottom + pad && at.y + box.cy + pad > list.top) {
        const bool right = at.x + box.cx / 2 > outW / 2;
        const int room = (right ? outW - list.right : list.left) - pad * 2;
        if (room < box.cx) {
            const float f = std::max(0.4f, room / static_cast<float>(box.cx));
            DeleteObject(hbm);
            int padSmall = 0;
            hbm = DrawCard(static_cast<int>(outW * f), static_cast<int>(outH * f), true, fade, box, padSmall);
            at.y = CardAt(TvCard::Pause, outW, outH, box, pad, above).y;
        }
        at.x = right ? outW - pad - box.cx : pad;
    }
    if (!hbm) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (m_nCardSampleTo != at.y) { // the option (or the size) changed: on from where it is
        m_nCardSampleFrom = m_nCardSampleTo == INT_MIN ? static_cast<int>(at.y) : m_nCardSampleY;
        m_nCardSampleTo = at.y;
        m_nCardSampleAt = now;
    }
    const float ms = 260.0f * CTvMode::AnimScale(), left = ms > 0.0f ? 1.0f - std::clamp((now - m_nCardSampleAt) / ms, 0.0f, 1.0f) : 0.0f;
    m_nCardSampleY = m_nCardSampleTo + static_cast<int>(std::lround((m_nCardSampleFrom - m_nCardSampleTo) * left * left * left));
    m_pOsd->OsdSetBitmap(kCardSampleOsdName, hbm, nullptr, 0, at.x, m_nCardSampleY, false, kZOrder - 3, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmCardSample) {
        DeleteObject(m_hbmCardSample);
    }
    m_hbmCardSample = hbm;
}

void CTvMenu::HideFilterSubtitles(bool hide)
{
    if (hide == m_bFilterSubsHidden || !m_pMainFrame) {
        return;
    }
    const auto& pDVS = m_pMainFrame->m_subs.m_pDVS;
    if (hide) {
        bool hidden = false;
        if (!pDVS || FAILED(pDVS->get_HideSubtitles(&hidden)) || hidden) {
            return; // the internal renderer, or switched off anyway
        }
    }
    if (pDVS) {
        pDVS->put_HideSubtitles(hide);
    }
    m_bFilterSubsHidden = hide;
}

void CTvMenu::RenderSubtitlePreview()
{
    // A sample line in MPC-HC's default subtitle style, at the chosen opacity. Drawn as two GDI
    // coverage masks (text, outline) composed with each part's own colour and opacity.
    const STSStyle& st = AfxGetAppSettings().subtitlesDefStyle;
    // Sized and placed like MPC-HC's subtitle renderer (RTS) does for a text subtitle in this style:
    // relative to the picture ("Video") or to the whole output ("Window"; "Auto" is the window for
    // text subtitles), with the style's sizes in 288-line script pixels of that area, taken from its width.
    // madVR knows where the picture is in either drawing mode (TV Mode's own windows only know the whole
    // window); without madVR the picture is taken as the whole output
    RECT full = {}, video = {};
    CComQIPtr<IMadVROsdServices> madVrOsd(m_pMadVr);
    bool haveRects = madVrOsd && SUCCEEDED(madVrOsd->OsdGetVideoRects(&full, &video)) && full.right > full.left && full.bottom > full.top;
    if (!haveRects) {
        haveRects = m_pRawOsd && SUCCEEDED(m_pRawOsd->OsdGetVideoRects(&full, &video)) && full.right > full.left && full.bottom > full.top;
    }
    // Masked with "move OSD into active video area" madVR calls the picture the whole output; the subtitles still go by
    // the window
    CRect screen;
    if (CTvShape::HasArea() && m_pMainFrame && m_pMainFrame->m_pVideoWnd && ::GetClientRect(m_pMainFrame->m_pVideoWnd->GetSafeHwnd(), &screen) && !screen.IsRectEmpty()) {
        full = screen;
        haveRects = true;
    }
    // Through a lens the subtitles are laid out for a window that much wider (CSubPicAllocatorPresenterImpl::SetLens): so
    // is the sample, and SubtitleOsd squeezes it
    const double lens = CTvShape::SubtitleFactor();
    auto wide = [lens](RECT r) {
        r.left = std::lround(r.left * lens);
        r.right = std::lround(r.right * lens);
        return r;
    };
    full = wide(full);
    video = wide(video);
    const RECT outRect = haveRects ? full : wide(GetOutputRect(m_pRawOsd));
    const int outW = outRect.right - outRect.left;
    const int outH = outRect.bottom - outRect.top;
    m_subCacheOrigin = { outRect.left, outRect.top };
    // The renderer's own two areas, when there are any: with madVR's "move subtitles into active video area" the window
    // is only that part of the output too
    CRect window(outRect), picture(outRect);
    if (haveRects && video.right > video.left && video.bottom > video.top) {
        picture = video;
    }
    if (CMainFrame* pMainFrame = AfxGetMainFrame()) {
        CComPtr<ISubPicAllocatorPresenter> pCAP = pMainFrame->Graph().m_pCAP;
        CRect w, v;
        if (pCAP) {
            pCAP->GetPosition(&w, &v);
            w = wide(w);
            v = wide(v);
        }
        if (!w.IsRectEmpty() && !v.IsRectEmpty() && (!haveRects || w.left >= full.left && w.top >= full.top && w.right <= full.right && w.bottom <= full.bottom)) {
            window = w;
            picture = v;
        }
    }
    CRect target(window);
    if (st.relativeTo == STSStyle::VIDEO && !target.IntersectRect(picture, window)) {
        target = window;
    }
    const int subW = window.Width(), subH = window.Height(); // what the subtitle texture covers
    const int targetW = target.Width();
    // By the picture's shape; at a stop of its curve by that one, whatever the film's is
    double shapeW = targetW, shapeH = target.Height();
    m_fSubShape = shapeH > 0.0 ? shapeW / shapeH : 0.0;
    if (m_page == Page::Curve && m_bCurvePoints && m_curve != TvCurve::Light) {
        shapeW = CTvCurve::StopAt(m_curve, m_nFocus);
        shapeH = 1.0;
    }
    const int marginLines = std::lround(SubtitleMarginFor(st.marginRect.bottom, 1.0, shapeW, shapeH));
    const double sizeFactor = SubtitleSizeFactor(st.fontScaleX, shapeW, shapeH);
    // As bright as in bright scenes; with the curve open as in this one, or as at the stop that is selected
    int percent = 100;
    if (CTvMode::IsOn(TvOpt::SubScene)) {
        const bool curve = m_page == Page::Curve && m_curve == TvCurve::Light;
        const double light = curve && m_bCurvePoints ? CTvCurve::StopAt(m_curve, m_nFocus) : curve && CurveNow() >= 0.0 ? CurveNow() : 1.0;
        percent = static_cast<int>(std::lround(CTvCurve::ValueAt(TvCurve::Light, light)));
    }

    // Rebuilt only when the style or the output size changes; otherwise the cached picture is
    // reused and only re-sent when the fade changed (this runs on every Render, i.e. every
    // animation tick and mouse move, and drawing it from scratch is expensive at 4K).
    const float fade = std::clamp(m_fFade, 0.0f, 1.0f);
    CStringW key;
    const auto& texture = AfxGetAppSettings().m_RenderersSettings.subPicQueueSettings;
    key.Format(L"%.4f|%.4f|%dx%d|%dx%d|%dx%d|%ld,%ld,%ld,%ld|%s|%g|%g|%d|%d|%d|%g|%g|%g|%g|%06x|%06x|%06x|%02x%02x%02x|%d|%.4f", lens, g_subtitleLens.load(), outW, outH, subW, subH, texture.nMaxResX, texture.nMaxResY, target.left,
               target.top, target.right, target.bottom, CStringW(st.fontName).GetString(), st.fontSize, st.fontScaleY, st.fontWeight,
               st.fItalic, st.borderStyle, st.outlineWidthX, st.outlineWidthY, st.shadowDepthX, st.shadowDepthY, st.colors[0],
               st.colors[2], st.colors[3], st.alpha[0], st.alpha[2], st.alpha[3], marginLines, sizeFactor);
    if (key == m_subCacheKey && !m_subCache.empty()) {
        if (m_hbmSubPreview && std::fabs(fade - m_subCacheFade) < 0.002f && percent == m_nSubPercent) {
            return; // nothing changed on screen
        }
        m_nSubPercent = percent;
        SendSubtitlePreview(fade);
        return;
    }

    // 288 script lines in a 16:9 picture as wide as the area (SubRendererSettings::sizeByWidth), as the renderers do
    const float scale = static_cast<float>(PlayerStyleWidth(targetW, subW, subH) * 9.0 / 16.0 / 288.0);
    // RTS makes its font with a positive height (the whole character cell, CreateFont's convention),
    // so the same here: a negative height (the letters alone) came out about a third bigger
    const int fontPx = std::max(12, static_cast<int>(st.fontSize * sizeFactor * scale * st.fontScaleY / 100.0 + 0.5));
    // Outline and shadow are NOT scaled with the area: for text subtitles and the player's own style RTS takes
    // their widths in screen pixels (no ScaledBorderAndShadow). A width under one pixel is drawn one pixel wide
    // at a share of its opacity, which is how a thinner edge looks.
    // Those are pixels of the subtitle texture, though: when the output is bigger than the maximum texture size
    // (Options > Subtitles), subtitles are drawn smaller and stretched, the same way the renderer sizes it.
    double texScale = 1.0;
    {
        const auto& q = AfxGetAppSettings().m_RenderersSettings.subPicQueueSettings;
        if (q.nMaxResX >= 384 && q.nMaxResY >= 288 && static_cast<double>(subW) * subH > static_cast<double>(q.nMaxResX) * q.nMaxResY * std::max(lens, 1.0)) {
            const double realW = subW / lens;
            if (q.nMaxResX == 2560 && realW >= 3800 && realW <= 4096) {
                texScale = 2.0;
            } else {
                texScale = std::sqrt(static_cast<double>(subW) * subH / (static_cast<double>(q.nMaxResX) * q.nMaxResY * std::max(lens, 1.0)));
            }
        }
    }
    const double outlineW = std::max(st.outlineWidthX, st.outlineWidthY) * texScale;
    const int outline = outlineW > 0.0 ? std::max(1, static_cast<int>(outlineW + 0.5)) : 0;
    const float outlineShare = outlineW > 0.0 && outlineW < 1.0 ? static_cast<float>(outlineW) : 1.0f;
    const int shadow = static_cast<int>(std::max(st.shadowDepthX, st.shadowDepthY) * texScale + 0.5);
    const int marginPx = static_cast<int>(marginLines * scale + 0.5);
    const bool box = (st.borderStyle == 1); // opaque box instead of an outline
    LPCWSTR text = L"This is how your subtitles look";

    // Drawn at kSS times the size and averaged down, as RTS draws its glyphs far bigger and scales them
    // down: at the real size Windows' hinting snaps stems to whole pixels, which looked bolder and narrower
    constexpr int kSS = 4;
    HFONT font = CreateFontW(fontPx * kSS, 0, 0, 0, st.fontWeight, st.fItalic, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, CStringW(st.fontName));
    SIZE szBig = {};
    {
        HDC hdcScreen = GetDC(nullptr);
        HGDIOBJ old = SelectObject(hdcScreen, font);
        GetTextExtentPoint32W(hdcScreen, text, static_cast<int>(wcslen(text)), &szBig);
        SelectObject(hdcScreen, old);
        ReleaseDC(nullptr, hdcScreen);
    }
    const SIZE sz = { (szBig.cx + kSS - 1) / kSS, (szBig.cy + kSS - 1) / kSS }; // at the real size
    const int boxPad = outline; // RTS's opaque box is the text's character cell grown by the outline width
    const int padX = boxPad * 2 + fontPx / 4, padY = boxPad * 2 + fontPx / 8;
    const int w = std::min(outW, static_cast<int>(sz.cx) + padX * 2 + shadow);
    const int h = static_cast<int>(sz.cy) + padY * 2 + shadow;
    const int wBig = w * kSS, hBig = h * kSS;

    CDibCanvas textMask(wBig, hBig), outlineMask(wBig, hBig), shadowMask(wBig, hBig);
    if (!textMask.IsValid() || !outlineMask.IsValid() || !shadowMask.IsValid()) {
        DeleteObject(font); // made with CreateFontW here, not cached
        return;
    }
    // Coverage masks (at kSS times the size): the text alone, or text + outline (or the box), optionally
    // offset (shadow)
    auto drawMask = [&](CDibCanvas& c, bool withBorder, int off) {
        HDC hdc = c.DC();
        RECT all = { 0, 0, wBig, hBig };
        FillSolid(hdc, all, RGB(0, 0, 0));
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        HGDIOBJ old = SelectObject(hdc, font);
        const int x = (padX + off) * kSS, y = (padY + off) * kSS;
        if (withBorder && box) {
            RECT rb = { x - boxPad * kSS, y - boxPad * kSS, x + static_cast<int>(szBig.cx) + boxPad * kSS,
                        y + static_cast<int>(szBig.cy) + boxPad * kSS };
            FillSolid(hdc, rb, RGB(255, 255, 255));
        } else if (withBorder && outline > 0) {
            // Text outline in one go: the glyph outlines as a path, filled and stroked with a
            // round pen twice the outline width (instead of hundreds of offset text draws).
            BeginPath(hdc);
            TextOutW(hdc, x, y, text, static_cast<int>(wcslen(text)));
            EndPath(hdc);
            LOGBRUSH lb = { BS_SOLID, RGB(255, 255, 255), 0 };
            HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, outline * 2 * kSS, &lb, 0, nullptr);
            HBRUSH brush = CreateSolidBrush(RGB(255, 255, 255));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, brush);
            StrokeAndFillPath(hdc);
            SelectObject(hdc, oldPen);
            SelectObject(hdc, oldBrush);
            DeleteObject(pen);
            DeleteObject(brush);
            TextOutW(hdc, x, y, text, static_cast<int>(wcslen(text))); // anti-aliased glyph edges inside
        } else {
            TextOutW(hdc, x, y, text, static_cast<int>(wcslen(text)));
        }
        SelectObject(hdc, old);
        GdiFlush();
    };
    drawMask(textMask, false, 0);
    drawMask(outlineMask, true, 0);
    drawMask(shadowMask, true, shadow);
    DeleteObject(font); // made with CreateFontW here, not cached

    // Compose: text over outline over shadow, each with its own colour and opacity (alpha 0 = opaque).
    const COLORREF tc = st.colors[0], oc = st.colors[2], sc = st.colors[3];
    const float ta = (255 - st.alpha[0]) / 255.0f, oa = (255 - st.alpha[2]) / 255.0f * (box ? 1.0f : outlineShare);
    const float sa = shadow > 0 ? (255 - st.alpha[3]) / 255.0f : 0.0f;
    const BYTE* pt = textMask.Bits();
    const BYTE* po = outlineMask.Bits();
    const BYTE* ps = shadowMask.Bits();
    m_subCache.assign(static_cast<size_t>(w) * h * 4, 0);
    BYTE* pd = m_subCache.data();
    // each pixel's coverage: the average of its kSS x kSS samples
    auto cover = [&](const BYTE* mask, int px, int py) {
        int sum = 0;
        for (int sy = 0; sy < kSS; sy++) {
            const BYTE* row = mask + (static_cast<size_t>(py * kSS + sy) * wBig + static_cast<size_t>(px) * kSS) * 4;
            for (int sx = 0; sx < kSS; sx++) {
                sum += row[sx * 4];
            }
        }
        return sum / (255.0f * kSS * kSS);
    };
    // Like RTS: the shadow (the whole text + outline shape), then the outline over it, then the text over that.
    // Unless the text is fully opaque, RTS leaves the outline out where the text is (border minus body), so
    // see-through text shows the picture behind it, not the outline colour.
    const bool outlineUnderText = box || st.alpha[0] == 0;
    for (int i = 0; i < w * h; i++) {
        const int px = i % w, py = i / w;
        const float ct = cover(pt, px, py);
        const float t = ct * ta;
        const float o = (outlineUnderText ? cover(po, px, py) : std::max(0.0f, cover(po, px, py) - ct)) * oa;
        const float s = sa > 0.0f ? cover(ps, px, py) * sa : 0.0f;
        // "over" compositing, premultiplied colour
        float a = s, r = GetRValue(sc) * s, g = GetGValue(sc) * s, b = GetBValue(sc) * s;
        r = GetRValue(oc) * o + r * (1.0f - o); g = GetGValue(oc) * o + g * (1.0f - o); b = GetBValue(oc) * o + b * (1.0f - o);
        a = o + a * (1.0f - o);
        r = GetRValue(tc) * t + r * (1.0f - t); g = GetGValue(tc) * t + g * (1.0f - t); b = GetBValue(tc) * t + b * (1.0f - t);
        a = t + a * (1.0f - t);
        if (a <= 0.0f) {
            continue;
        }
        pd[i * 4 + 0] = static_cast<BYTE>(std::min(255.0f, b / a + 0.5f));
        pd[i * 4 + 1] = static_cast<BYTE>(std::min(255.0f, g / a + 0.5f));
        pd[i * 4 + 2] = static_cast<BYTE>(std::min(255.0f, r / a + 0.5f));
        pd[i * 4 + 3] = static_cast<BYTE>(std::min(255.0f, a * 255.0f + 0.5f));
    }
    m_subCacheKey = key;
    m_nSubPercent = percent;
    m_subCacheW = w;
    m_subCacheH = h;
    // Centred on the area, with its bottom at the chosen distance from the area's bottom (like a
    // bottom-aligned subtitle; with "Video" that's the picture's bottom edge, above any black bars)
    const int areaLeft = target.left - outRect.left, areaBottom = target.bottom - outRect.top;
    m_subCacheX = std::clamp(areaLeft + (targetW - w) / 2, 0, std::max(0, outW - w));
    // RTS puts the bottom of the text's character cell at the margin (the outline or box reaches past it)
    m_subCacheY = std::clamp(areaBottom - marginPx - (padY + static_cast<int>(sz.cy)), 0, std::max(0, outH - h));
    SendSubtitlePreview(fade);
}

// Sends the cached sample subtitle to madVR at the given fade, as bright as it is to be.
void CTvMenu::SendSubtitlePreview(float fade)
{
    IMadVROsdServices* osd = SubtitleOsd();
    if (m_subCache.empty() || !osd) {
        return;
    }
    CDibCanvas out(m_subCacheW, m_subCacheH);
    if (!out.IsValid()) {
        return;
    }
    GdiFlush();
    BYTE* pd = out.Bits();
    const BYTE* ps = m_subCache.data();
    const size_t n = static_cast<size_t>(m_subCacheW) * m_subCacheH;
    BYTE bright[256];
    for (int i = 0; i < 256; i++) {
        bright[i] = static_cast<BYTE>((i * m_nSubPercent + 50) / 100);
    }
    for (size_t i = 0; i < n; i++) {
        pd[i * 4 + 0] = bright[ps[i * 4 + 0]];
        pd[i * 4 + 1] = bright[ps[i * 4 + 1]];
        pd[i * 4 + 2] = bright[ps[i * 4 + 2]];
        pd[i * 4 + 3] = static_cast<BYTE>(ps[i * 4 + 3] * fade + 0.5f);
    }
    HBITMAP hbm = out.Detach();
    // laid out from m_subCacheOrigin, drawn from where the output starts for osd (the same, unless masked)
    RECT from = {}, video = {};
    POINT at = { m_subCacheX, m_subCacheY };
    if (SUCCEEDED(osd->OsdGetVideoRects(&from, &video))) {
        at.x += m_subCacheOrigin.x - from.left;
        at.y += m_subCacheOrigin.y - from.top;
    }
    osd->OsdSetBitmap(kSubPreviewOsdName, hbm, nullptr, 0, at.x, at.y, false, kZOrder - 1, 0,
                         BITMAP_USER_INTERFACE | BITMAP_MASKING_AWARE /* placed like the real subtitles */, nullptr, nullptr, nullptr);
    if (m_hbmSubPreview) {
        DeleteObject(m_hbmSubPreview);
    }
    m_hbmSubPreview = hbm;
    m_subCacheFade = fade;
}

void CTvMenu::ScrollToY(int y, bool follow)
{
    if (m_nScrollMax <= 0 || m_hitScrollH <= m_hitScrollThumbH) {
        return;
    }
    // The thumb's centre follows the mouse.
    const float f = std::clamp((y - m_hitScrollTop - m_hitScrollThumbH / 2.0f) / static_cast<float>(m_hitScrollH - m_hitScrollThumbH), 0.0f, 1.0f);
    const int pos = static_cast<int>(f * m_nScrollMax + 0.5f);
    ShowScrollbar(); // stay visible while in use
    if (IsInfoPage(m_page)) {
        if (pos != m_nInfoScroll) {
            m_nInfoScroll = pos;
            RequestRender();
        }
        return;
    }
    SetScrollTarget(f * m_nScrollMax, follow); // smooth, not line by line; settles on a line when let go
}

void CTvMenu::KeepFocusInView()
{
    if (m_rows.empty()) {
        return;
    }
    const int col = m_rows[m_nFocus].col;
    const int wantLine = std::clamp(m_rows[m_nFocus].line, m_nScroll, m_nScroll + MaxRows() - 1);
    int best = m_nFocus, bestDist = INT_MAX;
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        const Row& r = m_rows[i];
        if (r.col == col && !IsSkipped(r) && r.line >= m_nScroll && r.line < m_nScroll + MaxRows() &&
            std::abs(r.line - wantLine) < bestDist) {
            best = i;
            bestDist = std::abs(r.line - wantLine);
        }
    }
    m_nFocus = best;
}

void CTvMenu::SetScrollTarget(float target, bool follow)
{
    const float maxScroll = static_cast<float>(std::max(0, LineCount() - MaxRows()));
    if (!m_bScrollGlide) { // start from where the list is now
        m_fScrollShown = m_fScrollTarget = static_cast<float>(m_nScroll);
        m_fScrollVel = 0.0f;
    }
    m_fScrollTarget = std::clamp(target, 0.0f, maxScroll);
    m_nScroll = std::clamp(static_cast<int>(std::lround(m_fScrollTarget)), 0, static_cast<int>(maxScroll));
    m_nScrollInputAt = GetTickCount64();
    if (CTvMode::AnimScale() <= 0.0f) { // Animations Off: whole lines, no glide
        m_bScrollGlide = false;
        m_fScrollShown = m_fScrollTarget = static_cast<float>(m_nScroll);
    } else {
        m_bScrollGlide = true;
        if (follow) { // dragging the thumb: the list follows the mouse exactly
            m_fScrollShown = m_fScrollTarget;
            m_fScrollVel = 0.0f;
        }
    }
    ShowScrollbar();
    const int oldFocus = m_nFocus;
    KeepFocusInView(); // only moves when the highlighted row scrolled out of view
    if (m_nFocus != oldFocus) {
        m_nMadVrPart = -1; // a madVR setting being changed scrolled away: done with it
        m_bMadVrAdjust = false;
        m_nMadVrCarry = -1;
        m_rowFade.valid = false; // no crossfade from a row that is no longer there
    }
    StartTick();
    Render();
}

void CTvMenu::ScrollBy(float lines)
{
    // From where the list is heading, so quick notches add up
    const float from = m_bScrollGlide ? m_fScrollTarget : static_cast<float>(m_nScroll);
    const float maxScroll = static_cast<float>(std::max(0, LineCount() - MaxRows()));
    const float to = std::clamp(from + lines, 0.0f, maxScroll);
    if (std::abs(to - from) < 0.001f) {
        return; // already at that end, or everything fits: the highlight stays where it is
    }
    SetScrollTarget(to, false);
}

float CTvMenu::ScrollbarAmount()
{
    // Visible while the mouse is near the right edge, or for ~0.9 s after a scroll;
    // fades in / out over ~0.18 s.
    const ULONGLONG now = GetTickCount64();
    const bool timed = m_nScrollShownAt != 0 && now - m_nScrollShownAt < 900;
    const float target = (m_bMouseRightEdge || timed) ? 1.0f : 0.0f;
    const ULONGLONG dt = m_nScrollAnimLast ? now - m_nScrollAnimLast : 1000;
    m_nScrollAnimLast = now;
    const float step = g_scrollFadeMs > 0.0f ? dt / g_scrollFadeMs : 1.0f;
    m_fScroll += std::clamp(target - m_fScroll, -step, step);
    // Keep redrawing only while it fades. While the timed display counts down nothing changes, so
    // nothing is redrawn (that used to redraw the whole page every tick for 0.9 s after each scroll,
    // ~100 times a second with the own-window overlay): OnTick wakes the fade-out when the time is up.
    if (m_fScroll != target) {
        m_bDirty = true;
    }
    return m_fScroll;
}

int CTvMenu::InfoLevel() const
{
    const LPCTSTR key = (m_page == Page::AudioInfo) ? kAudioInfoLevelKey : kVideoInfoLevelKey;
    return std::clamp(CTvMode::GetValue(key, 0), 0, CTvInfo::kLevels - 1);
}

void CTvMenu::SetInfoLevel(int level)
{
    const LPCTSTR key = (m_page == Page::AudioInfo) ? kAudioInfoLevelKey : kVideoInfoLevelKey;
    CTvMode::SetValue(key, level);
}

void CTvMenu::BuildInfo()
{
    m_nLastInfoBuild = GetTickCount64();
    LARGE_INTEGER b0 = {};
    if (g_perfOn) {
        QueryPerformanceCounter(&b0);
    }
    struct BuildTimer {
        LARGE_INTEGER b0;
        ~BuildTimer() {
            if (g_perfOn) {
                LARGE_INTEGER b1, f;
                QueryPerformanceCounter(&b1);
                QueryPerformanceFrequency(&f);
                g_perfBuildMs += (b1.QuadPart - b0.QuadPart) * 1000.0 / f.QuadPart;
            }
        }
    } buildTimer { b0 };
    const auto kind = (m_page == Page::AudioInfo) ? CTvInfo::Kind::Audio : CTvInfo::Kind::Video;
    CTvInfo::BuildChips(m_pMainFrame, kind, m_chips1, m_chips2);
    CTvInfo::BuildBadges(m_pMainFrame, kind, m_badges);
    m_strInfoFile = CTvInfo::FileLine(m_pMainFrame);
    CTvInfo::Build(m_pMainFrame, kind, InfoLevel(), m_info);
    // the page is clamped when drawing (the page count depends on the layout)
}

void CTvMenu::RenderInfo()
{
    // Kodi-style: a band pinned to the top, full width.
    //   title ...................................... < Level >
    //   [LABEL  value] [LABEL  value] ...              (key facts of the stream)
    //   [LABEL  value] [LABEL  value] ...              (output / decoding)
    //   detail lines in 2-3 columns (Extended / Nightmare), paged with Up/Down
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    // Larger than the lists: 100 % "Menu size" = output height / 24.
    const int u = std::max(18, static_cast<int>(outH / 24.0f * Scale(TvOpt::MenuTextPct)));
    const int pad = u / 2;
    const int margin = std::max(pad * 2, outW / 40);
    const int titleH = u * 11 / 10;
    const int chipH = u * 16 / 10;
    const int lineH = u * 68 / 100;
    const bool showHints = CTvMode::IsOn(TvOpt::KeyHints);
    const int hintH = showHints ? u * 6 / 10 : 0;
    const int cols = outW >= 1600 ? 3 : 2;
    const int colGap = u;
    const int colW = (outW - 2 * margin - (cols - 1) * colGap) / cols;

    // Header (icon, title, file line, level pills), badge line, then the Source -> Output cards
    const int subH = m_strInfoFile.IsEmpty() ? 0 : u * 55 / 100;
    const int badgeH = u * 64 / 100;
    const int cardLineH = u * 62 / 100;
    const int cardHeadH = u * 52 / 100;
    const int cardRows = static_cast<int>(std::max(m_chips1.size(), m_chips2.size()));
    const int cardH = cardRows > 0 ? pad / 2 + cardHeadH + cardRows * cardLineH + pad / 2 : 0;
    const int headH = pad + titleH + subH + (m_badges.empty() ? pad / 3 : pad / 2 + badgeH + pad * 2 / 3) + (cardH > 0 ? cardH + pad : 0);
    (void)chipH;
    // as tall as the content needs, up to the full height of the picture
    const int maxBodyH = std::max(lineH * 3, outH - headH - hintH - pad * 2);
    const int linesPerCol = std::max(1, maxBodyH / lineH);

    // Flow all lines into balanced columns (a section header never ends a column; it moves to
    // the next one), then scroll all columns together, one line at a time.
    // m_nInfoPages = number of scroll positions, m_nInfoScroll = first line shown.
    const int n = static_cast<int>(m_info.size());
    std::vector<std::vector<int>> columns(cols);
    {
        const int target = (n + cols - 1) / cols;
        int i = 0;
        for (int c = 0; c < cols && i < n; c++) {
            const bool last = (c == cols - 1);
            while (i < n && (last || static_cast<int>(columns[c].size()) < target)) {
                if (!last && m_info[i].header && static_cast<int>(columns[c].size()) >= target - 1 && !columns[c].empty()) {
                    break;
                }
                columns[c].push_back(i++);
            }
        }
    }
    size_t usedRows = 0;
    for (const auto& c : columns) {
        usedRows = std::max(usedRows, c.size());
    }
    const int visibleLines = std::min(static_cast<int>(usedRows), linesPerCol);
    m_nInfoPages = std::max(1, static_cast<int>(usedRows) - visibleLines + 1);
    m_nInfoScroll = std::clamp(m_nInfoScroll, 0, m_nInfoPages - 1);
    const int bodyH = visibleLines * lineH;
    const int panelH = headH + (bodyH > 0 ? bodyH + pad : 0) + hintH + pad;

    m_elemRect = { 0, 0, outW, panelH };
    m_hitRowsVisible = 0;
    m_hitButtons.clear();
    m_hitSeekX1 = m_hitSeekX0 = 0;

    PerfMark("layout");
    CDibCanvas& canvas = Content(SlotInfo, outW, panelH);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, outW, panelH };
    FillSolid(hdc, all, kPanelColor);

    HFONT fontTitle = MakeFont(u * 66 / 100, FW_SEMIBOLD);
    HFONT fontChipLabel = MakeFont(u * 30 / 100, FW_SEMIBOLD);
    HFONT fontChipValue = MakeFont(u * 56 / 100, FW_SEMIBOLD);
    HFONT fontLine = MakeFont(u * 42 / 100, FW_NORMAL);
    HFONT fontHeader = MakeFont(u * 42 / 100, FW_SEMIBOLD);
    HFONT fontHint = MakeFont(u * 32 / 100, FW_NORMAL);
    HGDIOBJ oldFont = SelectObject(hdc, fontTitle);

    // Cards, badges and level pills: anti-aliased (GDI's RoundRect has jagged corners). `radius` is the
    // corner's diameter, as RoundRect took it.
    auto fillRound = [&](const RECT& rc, COLORREF c, int radius) {
        const float l = static_cast<float>(rc.left), t = static_cast<float>(rc.top);
        const float r = static_cast<float>(rc.right + 1), b = static_cast<float>(rc.bottom + 1);
        canvas.FillRoundPolyAA({ { l, t }, { r, t }, { r, b }, { l, b } }, radius / 2.0f, c);
    };
    // "COLOR SPACE" -> "Color space"
    // Windows' case mapping, so translated labels' accented letters change case too (the CRT's only does A-Z)
    auto sentence = [](CStringW s) {
        if (!s.IsEmpty()) {
            const int n = s.GetLength();
            LPWSTR p = s.GetBuffer();
            ::CharLowerBuffW(p, n);
            ::CharUpperBuffW(p, 1);
            s.ReleaseBuffer(n);
        }
        return s;
    };
    const COLORREF kGold = RGB(224, 176, 62), kGoldText = RGB(51, 36, 6);
    const COLORREF cardColor = Mix(kPanelColor, kTextColor, 0.07f);
    const COLORREF pillTrack = Mix(kPanelColor, kTextColor, 0.10f);
    HFONT fontIcon = MakeFont(u * 70 / 100, FW_NORMAL, L"Segoe MDL2 Assets");
    HFONT fontSub = MakeFont(u * 36 / 100, FW_NORMAL);
    HFONT fontBadge = MakeFont(u * 34 / 100, FW_SEMIBOLD);
    HFONT fontPill = MakeFont(u * 36 / 100, FW_SEMIBOLD);

    // --- Header: icon, title and file line; the level switch as pills on the right
    const bool isAudio = (m_page == Page::AudioInfo);
    const int iconW = u;
    RECT rIcon = { margin, pad, margin + iconW, pad + titleH };
    DrawLine(hdc, fontIcon, kFocusColor, isAudio ? kIconAudioInfo : kIconVideoInfo, rIcon, DT_LEFT);
    const int textX = margin + iconW + pad / 2;
    {
        // Pills: as wide as each name, inside a rounded track; the current level filled with the
        // accent colour, the one under the mouse fading towards it.
        const int pillH = u * 70 / 100;
        const int pillPadX = pad;
        int trackW = pad / 4;
        int widths[CTvInfo::kLevels];
        for (int l = 0; l < CTvInfo::kLevels; l++) {
            widths[l] = TextWidth(hdc, fontPill, CTvInfo::LevelName(l)) + pillPadX * 2;
            trackW += widths[l];
        }
        trackW += pad / 4;
        const int trackTop = pad + (titleH - pillH) / 2 - pad / 8;
        RECT rTrack = { outW - margin - trackW, trackTop - pad / 8, outW - margin, trackTop + pillH + pad / 8 };
        fillRound(rTrack, pillTrack, rTrack.bottom - rTrack.top);
        bool running = false;
        int prev = 0;
        const float t = m_arrowFade.Progress(m_nArrowHover, running, prev);
        if (running) {
            m_bDirty = true;
        }
        int x = rTrack.left + pad / 4;
        for (int l = 0; l < CTvInfo::kLevels; l++) {
            RECT rPill = { x, trackTop, x + widths[l], trackTop + pillH };
            const bool cur = (l == InfoLevel());
            const float hover = (l + 1 == m_nArrowHover) ? t : (l + 1 == prev ? 1.0f - t : 0.0f);
            if (cur) {
                fillRound(rPill, kFocusColor, pillH);
            } else if (hover > 0.0f) {
                fillRound(rPill, Mix(pillTrack, kFocusColor, 0.35f * hover), pillH);
            }
            DrawLine(hdc, fontPill, cur ? kTextColor : Mix(kDimTextColor, kTextColor, hover), CTvInfo::LevelName(l), rPill, DT_CENTER);
            m_hitLevelPill[l] = rPill; // the panel sits at 0,0
            x += widths[l];
        }
        // Title as two tabs, "Video" and "Audio" (OK or a click switches): the current one bright
        // with an accent line under it, the other dim
        {
            int tx = textX;
            const LPCWSTR names[3] = { TvText(L"Video"), TvText(L"Audio"), L"Scopes" };
            for (int k = 0; k < InfoTabCount(); k++) {
                const bool cur = (k == 1) == isAudio && k != 2;
                const int w = TextWidth(hdc, fontTitle, names[k]);
                RECT rTab = { tx, pad, tx + w, pad + titleH };
                DrawLine(hdc, fontTitle, cur ? kTextColor : kDimTextColor, names[k], rTab, DT_LEFT);
                if (cur) {
                    const int lineH = std::max(2, u / 16);
                    RECT rLine = { tx, pad + titleH - lineH - pad / 6, tx + w, pad + titleH - pad / 6 };
                    fillRound(rLine, kFocusColor, lineH);
                }
                m_hitInfoTab[k] = { tx - pad / 2, pad, tx + w + pad / 2, pad + titleH };
                tx += w + pad * 2;
            }
        }
        if (subH > 0) {
            RECT rSub = { textX, pad + titleH - pad / 4, rTrack.left - pad, pad + titleH + subH - pad / 4 };
            const RawText raw(true); // the file's name
            DrawLine(hdc, fontSub, kDimTextColor, m_strInfoFile, rSub, DT_LEFT);
        }
    }
    int y = pad + titleH + subH;

    // --- Badges: the headline facts as pills (accent = size / channels, gold = HDR, object audio, lossless)
    if (!m_badges.empty()) {
        y += pad / 2;
        int x = textX;
        for (const auto& b : m_badges) {
            const int w = TextWidth(hdc, fontBadge, b.text) + pad * 3 / 2;
            if (x + w > outW - margin) {
                break;
            }
            RECT rb = { x, y, x + w, y + badgeH };
            const COLORREF bg = b.tone == 1 ? kFocusColor : b.tone == 2 ? kGold : pillTrack;
            const COLORREF fg = b.tone == 2 ? kGoldText : kTextColor;
            fillRound(rb, bg, badgeH);
            DrawLine(hdc, fontBadge, fg, b.text, rb, DT_CENTER);
            x += w + pad / 3;
        }
        y += badgeH + pad * 2 / 3;
    } else {
        y += pad / 3;
    }

    // --- Source -> Output cards
    if (cardH > 0) {
        const bool two = !m_chips1.empty() && !m_chips2.empty();
        const int arrowW = two ? u : 0;
        const int cardW = two ? (outW - 2 * margin - arrowW) / 2 : outW - 2 * margin;
        auto drawCard = [&](int x, LPCWSTR heading, const std::vector<TvInfoChip>& rows) {
            RECT rc = { x, y, x + cardW, y + cardH };
            fillRound(rc, cardColor, pad);
            RECT rHead = { x + pad, y + pad / 2, x + cardW - pad, y + pad / 2 + cardHeadH };
            DrawLine(hdc, fontChipLabel, kFocusColor, heading, rHead, DT_LEFT);
            int labelW = 0;
            for (const auto& c : rows) {
                labelW = std::max(labelW, TextWidth(hdc, fontLine, sentence(c.label)));
            }
            labelW = std::min(labelW, cardW * 40 / 100);
            for (int i = 0; i < static_cast<int>(rows.size()); i++) {
                const int top = rHead.bottom + i * cardLineH;
                RECT rl = { x + pad, top, x + pad + labelW, top + cardLineH };
                RECT rv = { rl.right + pad, top, x + cardW - pad, top + cardLineH };
                DrawLine(hdc, fontLine, kDimTextColor, sentence(rows[i].label), rl, DT_LEFT);
                DrawLine(hdc, fontLine, kTextColor, rows[i].value, rv, DT_LEFT);
            }
        };
        if (!m_chips1.empty()) {
            drawCard(margin, isAudio ? L"TRACK" : L"SOURCE", m_chips1);
        }
        if (!m_chips2.empty()) {
            if (two) {
                RECT rArrow = { margin + cardW, y, margin + cardW + arrowW, y + cardH };
                DrawLine(hdc, fontIcon, kFocusColor, kIconForward, rArrow, DT_CENTER);
            }
            drawCard(two ? margin + cardW + arrowW : margin, isAudio ? L"PLAYBACK" : L"OUTPUT", m_chips2);
        }
        y += cardH + pad;
    }
    ReleaseFont(fontIcon);
    ReleaseFont(fontSub);
    ReleaseFont(fontBadge);
    ReleaseFont(fontPill);

    // --- Detail lines in columns
    if (bodyH > 0) {
        const int bodyTop = y;
        RECT rRule = { margin, bodyTop - pad / 2, outW - margin, bodyTop - pad / 2 + std::max(1, u / 40) };
        FillSolid(hdc, rRule, Mix(kPanelColor, kTextColor, 0.14f)); // thin divider under the cards
        // MediaInfo's complete listing: its values are the file's own text (titles, names), drawn as they are
        std::vector<char> rawValue(m_info.size(), 0);
        {
            bool complete = false;
            for (size_t k = 0; k < m_info.size(); k++) {
                if (m_info[k].header) {
                    complete = m_info[k].name == TvText(L"Video (MediaInfo, complete)") ||
                               m_info[k].name == TvText(L"Audio (MediaInfo, complete)") ||
                               m_info[k].name == TvText(L"General (MediaInfo, complete)");
                } else {
                    rawValue[k] = complete;
                }
            }
        }
        for (int c = 0; c < static_cast<int>(columns.size()); c++) {
            const int x = margin + c * (colW + colGap);
            const int end = std::min(static_cast<int>(columns[c].size()), m_nInfoScroll + visibleLines);
            // name column as wide as this column's longest name (28 to 46 % of the column), the rest for values
            int widestName = 0;
            for (int r = m_nInfoScroll; r < end; r++) {
                const TvInfoLine& line = m_info[columns[c][r]];
                if (!line.header) {
                    widestName = std::max(widestName, TextWidth(hdc, fontLine, line.name));
                }
            }
            const int nameW = std::clamp(widestName + pad, colW * 28 / 100, colW * 46 / 100);
            for (int r = m_nInfoScroll; r < end; r++) {
                const TvInfoLine& line = m_info[columns[c][r]];
                const int top = bodyTop + (r - m_nInfoScroll) * lineH;
                if (line.header) {
                    // section heading: small accent capitals sitting low, a faint rule after it
                    CStringW head = line.name;
                    head.MakeUpper();
                    RECT rh = { x, top + lineH / 5, x + colW, top + lineH };
                    DrawLine(hdc, fontChipLabel, kFocusColor, head, rh, DT_LEFT);
                    const int lx = x + TextWidth(hdc, fontChipLabel, head) + pad / 2;
                    const int ly = (rh.top + rh.bottom) / 2;
                    if (lx < x + colW) {
                        RECT rl = { lx, ly, x + colW, ly + std::max(1, u / 48) };
                        FillSolid(hdc, rl, Mix(kPanelColor, kTextColor, 0.12f));
                    }
                } else {
                    RECT rName = { x + pad / 2, top, x + nameW, top + lineH };
                    RECT rValue = { x + nameW + pad / 2, top, x + colW, top + lineH };
                    // a name still too long for its column (long languages): smaller, down to about 3/4, before it is cut
                    HFONT fontName = fontLine;
                    for (int step = 1; step <= 3 && TextWidth(hdc, fontName, line.name) > rName.right - rName.left; step++) {
                        fontName = MakeFont(u * 42 / 100 * (100 - step * 9) / 100, FW_NORMAL);
                    }
                    DrawLine(hdc, fontName, kDimTextColor, line.name, rName, DT_LEFT);
                    const RawText raw(rawValue[columns[c][r]] != 0);
                    DrawLine(hdc, fontLine, kTextColor, line.value, rValue, DT_LEFT);
                }
            }
        }
        if (m_nInfoPages > 1) {
            // Pop-up scrollbar at the right edge: one thumb step per line.
            const int w = std::max(4, u / 7);
            const int x = outW - margin / 2 - w;
            const int thumbH = std::max(w * 3, bodyH * visibleLines / static_cast<int>(usedRows));
            m_hitScrollTrack = { x - margin / 2, bodyTop, outW, bodyTop + bodyH }; // panel is at 0,0
            m_hitScrollTop = bodyTop;
            m_hitScrollH = bodyH;
            m_hitScrollThumbH = thumbH;
            m_nScrollMax = m_nInfoPages - 1;
            const float amount = ScrollbarAmount();
            if (amount > 0.0f) {
                const int thumbY = bodyTop + (bodyH - thumbH) * m_nInfoScroll / (m_nInfoPages - 1);
                RECT rTrack = { x, bodyTop, x + w, bodyTop + bodyH };
                RECT rThumb = { x, thumbY, x + w, thumbY + thumbH };
                FillSolid(hdc, rTrack, Mix(kPanelColor, kTextColor, 0.12f * amount));
                FillSolid(hdc, rThumb, Mix(kPanelColor, kFocusColor, amount));
            }
        }
        y = bodyTop + bodyH + pad;
    }

    // --- Hint
    CStringW hint;
    if (m_nInfoPages > 1) {
        hint.Format(TvFmt(L"%s scroll   %s%s level   OK %s   Back return"), kArrowUpDown, kTriLeft, kTriRight, TvText(isAudio ? L"video" : L"audio"));
    } else {
        hint.Format(TvFmt(L"%s%s level   OK %s   Back return"), kTriLeft, kTriRight, TvText(isAudio ? L"video" : L"audio"));
    }
    RECT rHint = { margin, y, outW - margin, y + hintH };
    if (showHints) {
        DrawLine(hdc, fontHint, kDimTextColor, hint, rHint, DT_LEFT);
    }

    SelectObject(hdc, oldFont);
    ReleaseFont(fontTitle);
    ReleaseFont(fontChipLabel);
    ReleaseFont(fontChipValue);
    ReleaseFont(fontLine);
    ReleaseFont(fontHeader);
    ReleaseFont(fontHint);

    PerfMark("draw");
    Present(ElemMenu, SlotInfo, 0, 0, 0, kPanelAlpha, 3, outH * 2 / 100); // drops in from the top edge
    m_strInfoSig = InfoSignature();
}

// The picker edits the custom accent (target 0) or the custom background colour (target 1)
void CTvMenu::PickerGet(int& h, int& s, int& l) const
{
    if (m_nPickerTarget == 2) {
        h = CTvMode::SubHue(), s = CTvMode::SubSat(), l = CTvMode::SubLight();
    } else if (m_nPickerTarget == 1) {
        h = CTvMode::BgHue(), s = CTvMode::BgSat(), l = CTvMode::BgLight();
    } else {
        h = CTvMode::CustomHue(), s = CTvMode::CustomSat(), l = CTvMode::CustomLight();
    }
}

// Leaving the picker with nothing changed in it (and not with OK): back to the colour from before
void CTvMenu::PickerLeave()
{
    if (m_nPickerOld >= 0) {
        CTvMode::Set(m_nPickerTarget == 1 ? TvOpt::BackgroundColour : TvOpt::AccentColour, m_nPickerOld);
        m_nPickerOld = -1;
    }
}

void CTvMenu::PickerSet(int h, int s, int l)
{
    m_nPickerOld = -1;
    if (m_nPickerTarget == 2) {
        CTvMode::SetSubColour(h, s, l);
    } else if (m_nPickerTarget == 1) {
        CTvMode::SetCustomBackground(h, s, l);
    } else {
        CTvMode::SetCustom(h, s, l);
    }
}

void CTvMenu::PickerAdjust(int row, int delta)
{
    int h = 0, s = 0, l = 0;
    PickerGet(h, s, l);
    if (row == 0) {
        h = (h + delta + 360) % 360; // hue wraps around
    } else if (row == 1) {
        s = std::clamp(s + delta, 0, 100);
    } else {
        l = std::clamp(l + delta, 0, 100);
    }
    PickerSet(h, s, l);
    Render(); // the whole overlay picks up the new colour at once
}

void CTvMenu::PickerSetFromX(int row, int x)
{
    const RECT& r = m_hitPickerBar[row];
    if (r.right <= r.left) {
        return;
    }
    const float f = std::clamp((x - r.left) / static_cast<float>(r.right - r.left - 1), 0.0f, 1.0f);
    int h = 0, s = 0, l = 0;
    PickerGet(h, s, l);
    if (row == 0) {
        h = std::min(359, static_cast<int>(f * 360.0f));
    } else if (row == 1) {
        s = static_cast<int>(f * 100.0f + 0.5f);
    } else {
        l = static_cast<int>(f * 100.0f + 0.5f);
    }
    PickerSet(h, s, l);
    RequestRender();
}

bool CTvMenu::HandlePickerKey(UINT vk, bool isRepeat)
{
    switch (vk) {
        case VK_UP:
        case VK_DOWN: {
            const int row = std::clamp(m_nFocus + (vk == VK_DOWN ? 1 : -1), 0, 2);
            if (row != m_nFocus) {
                m_nFocus = row;
                Render();
            }
            return true;
        }
        case VK_LEFT:
        case VK_RIGHT: {
            // Small steps on a tap, bigger once the key has been held for a moment.
            const ULONGLONG now = GetTickCount64();
            if (!isRepeat) {
                m_nPickerHoldStart = now;
            }
            const bool fast = isRepeat && now - m_nPickerHoldStart > 600;
            const int step = (m_nFocus == 0) ? (fast ? 15 : 5) : (fast ? 5 : 2);
            PickerAdjust(m_nFocus, vk == VK_RIGHT ? step : -step);
            return true;
        }
        case VK_RETURN:
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                if (vk == VK_RETURN) {
                    m_nPickerOld = -1; // OK: this colour it is
                }
                Back(); // values are saved as they change
            }
            return true;
        default:
            return false;
    }
}

// Info > Scopes: what madVR receives and what it shows, measured live (CTvScopes, only while open).
// Top: waveform of the displayed picture | measured tone curve (input nits -> output nits).
// Bottom: the last 60 s of frame peak / average, input and output | numbers and file metadata.
void CTvMenu::RenderScopes()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    TvScopeData d;
    CTvScopes::Get(d);
    m_nScopesVersion = d.version;
    const int displayNits = std::max(1, MadVrDisplayNits() > 0 ? MadVrDisplayNits() : 100);
    CStringW hdrFormat, maxCll, maxFall, mastering;
    CTvInfo::HdrMetadata(m_pMainFrame, hdrFormat, maxCll, maxFall, mastering);

    // Output code -> nits: PQ output is absolute; SDR output is relative to the display's peak
    // (madVR's tone mapping target), gamma 2.2
    auto outNits = [&](float code) {
        return d.outputKind ? CTvScopes::PqToNits(code) : displayNits * std::pow(std::clamp(code, 0.0f, 1.0f), 2.2f);
    };
    auto fmtNits = [](float n) {
        CStringW s;
        s.Format(n < 1.0f ? L"%.2f nits" : n < 100.0f ? L"%.1f nits" : L"%.0f nits", n);
        return s;
    };

    const int u = std::max(18, static_cast<int>(outH / 24.0f * Scale(TvOpt::MenuTextPct)));
    const int pad = u / 2;
    const int margin = std::max(pad * 2, outW / 40);
    const int titleH = u * 11 / 10;
    const int subH = u * 55 / 100;
    const bool showHints = CTvMode::IsOn(TvOpt::KeyHints);
    const int hintH = showHints ? u * 6 / 10 : 0;
    const int headH = pad + titleH + subH + pad / 2;
    const int panelH = std::min(outH, std::max(u * 12, outH * 64 / 100));
    const int bodyTop = headH, bodyH = panelH - headH - hintH - pad;
    const int gap = u / 2;
    const int leftW = (outW - 2 * margin - gap) * 56 / 100, rightW = outW - 2 * margin - gap - leftW;
    const int rowAH = (bodyH - gap) * 58 / 100, rowBH = bodyH - gap - rowAH;
    const RECT boxWave = { margin, bodyTop, margin + leftW, bodyTop + rowAH };
    const RECT boxCurve = { margin + leftW + gap, bodyTop, outW - margin, bodyTop + rowAH };
    const RECT boxHist = { margin, bodyTop + rowAH + gap, margin + leftW, bodyTop + bodyH };
    const RECT boxStats = { margin + leftW + gap, bodyTop + rowAH + gap, outW - margin, bodyTop + bodyH };
    (void)rightW;
    (void)rowBH;

    m_elemRect = { 0, 0, outW, panelH };
    m_hitRowsVisible = 0;
    m_hitButtons.clear();
    m_hitSeekX1 = m_hitSeekX0 = 0;

    CDibCanvas& canvas = Content(SlotInfo, outW, panelH);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, outW, panelH };
    FillSolid(hdc, all, kPanelColor);
    HFONT fontTitle = MakeFont(u * 66 / 100, FW_SEMIBOLD);
    HFONT fontSub = MakeFont(u * 38 / 100, FW_NORMAL);
    HFONT fontBox = MakeFont(u * 36 / 100, FW_SEMIBOLD);
    HFONT fontAxis = MakeFont(u * 28 / 100, FW_NORMAL);
    HFONT fontLine = MakeFont(u * 38 / 100, FW_NORMAL);
    HFONT fontHint = MakeFont(u * 32 / 100, FW_NORMAL);
    HGDIOBJ oldFont = SelectObject(hdc, fontTitle);
    const COLORREF boxBg = Mix(kPanelColor, kTextColor, 0.045f);
    const COLORREF gridColor = Mix(kPanelColor, kTextColor, 0.16f);
    const int lineW = std::max(2, u / 22);

    auto polyline = [&](const std::vector<POINT>& pts, COLORREF c, int w) {
        if (pts.size() < 2) {
            return;
        }
        HPEN pen = CreatePen(PS_SOLID, w, c);
        HGDIOBJ old = SelectObject(hdc, pen);
        Polyline(hdc, pts.data(), static_cast<int>(pts.size()));
        SelectObject(hdc, old);
        DeleteObject(pen);
    };
    auto hline = [&](int x0, int x1, int y, COLORREF c) {
        RECT r = { x0, y, x1, y + std::max(1, u / 40) };
        FillSolid(hdc, r, c);
    };
    auto vline = [&](int x, int y0, int y1, COLORREF c) {
        RECT r = { x, y0, x + std::max(1, u / 40), y1 };
        FillSolid(hdc, r, c);
    };
    // a box with its caption; returns the graph area inside (room for axis labels on the left)
    auto box = [&](const RECT& b, LPCWSTR caption, int labelW) {
        FillSolid(hdc, const_cast<RECT&>(b), boxBg);
        RECT rc = { b.left + pad / 2, b.top + pad / 4, b.right - pad / 2, b.top + pad / 4 + u * 55 / 100 };
        DrawLine(hdc, fontBox, kDimTextColor, caption, rc, DT_LEFT);
        return RECT { b.left + labelW, rc.bottom + pad / 4, b.right - pad / 2, b.bottom - pad / 2 };
    };
    // log10 nits axis, 0.1 .. 10000
    auto logPos = [](float nits, int a, int b) {
        const float f = (std::log10(std::max(nits, 0.1f)) + 1.0f) / 5.0f;
        return a + static_cast<int>((b - a) * std::clamp(f, 0.0f, 1.0f));
    };
    const float kNitsMarks[] = { 0.1f, 1.0f, 10.0f, 100.0f, 1000.0f, 10000.0f };
    auto nitsLabel = [](float n) {
        CStringW s;
        s.Format(n < 1.0f ? L"%.1f" : L"%.0f", n);
        return s;
    };

    // --- Header: tabs (Video, Audio, Scopes) and what is being measured
    {
        int tx = margin;
        const LPCWSTR names[3] = { TvText(L"Video"), TvText(L"Audio"), L"Scopes" };
        for (int k = 0; k < 3; k++) {
            const bool cur = (k == 2);
            const int w = TextWidth(hdc, fontTitle, names[k]);
            RECT rTab = { tx, pad, tx + w, pad + titleH };
            DrawLine(hdc, fontTitle, cur ? kTextColor : kDimTextColor, names[k], rTab, DT_LEFT);
            if (cur) {
                RECT rLine = { tx, pad + titleH - std::max(2, u / 16) - pad / 6, tx + w, pad + titleH - pad / 6 };
                FillSolid(hdc, rLine, kFocusColor);
            }
            m_hitInfoTab[k] = { tx - pad / 2, pad, tx + w + pad / 2, pad + titleH };
            tx += w + pad * 2;
        }
        CStringW mode;
        if (!m_pMadVr) {
            mode = L"Scopes need madVR as the video renderer";
        } else if (!d.problem.IsEmpty()) {
            mode = d.problem;
        } else if (!d.haveOutput && !d.haveInput) {
            mode = L"Measuring...";
        } else if (d.outputKind == 1 || d.hdrOutput) {
            mode.Format(L"madVR sends HDR (PQ) to the display  %s  %d-bit output", kDotSep, d.outputBits);
        } else if (d.outputKind == 2) {
            mode.Format(L"madVR output: linear float (scRGB)");
        } else {
            mode.Format(L"madVR tone maps to SDR  %s  display peak %d nits  %s  %d-bit output", kDotSep, displayNits, kDotSep, d.outputBits);
        }
        RECT rSub = { margin, pad + titleH, outW - margin, pad + titleH + subH };
        DrawLine(hdc, fontSub, kDimTextColor, mode, rSub, DT_LEFT);
    }

    // --- Waveform of the displayed picture
    {
        const int labelW = u * 17 / 10;
        const RECT g = box(boxWave, L"Waveform  (the picture as displayed)", labelW);
        const int gw = g.right - g.left, gh = g.bottom - g.top;
        // grid: PQ output by nits, SDR output by % of the signal (with the display's nits for 100 %)
        struct Mark { float code; CStringW label; };
        std::vector<Mark> marks;
        if (d.outputKind) {
            for (float n : kNitsMarks) {
                marks.push_back({ CTvScopes::NitsToPq(n), nitsLabel(n) });
            }
        } else {
            for (int p = 0; p <= 100; p += 25) {
                CStringW s;
                if (p == 100) {
                    s.Format(L"%d nits", displayNits); // 100 % of the signal = the display's peak
                } else {
                    s.Format(L"%d%%", p);
                }
                marks.push_back({ p / 100.0f, s });
            }
        }
        for (const auto& m : marks) {
            const int y = g.bottom - 1 - static_cast<int>(m.code * (gh - 1));
            hline(g.left, g.right, y, gridColor);
            RECT rl = { boxWave.left + pad / 4, y - u / 4, g.left - pad / 4, y + u / 4 };
            DrawLine(hdc, fontAxis, kDimTextColor, m.label, rl, DT_RIGHT);
        }
        if (d.haveOutput && gw > 0 && gh > 0 && !d.wave.empty()) {
            GdiFlush();
            BYTE* bits = canvas.Bits();
            const float scale = std::log(1.0f + std::max(1.0f, d.waveSamplesPerCol / static_cast<float>(TvScopeData::kLevels) * 6.0f));
            const COLORREF hot = Mix(kFocusColor, kTextColor, 0.45f);
            // one colour per waveform cell (192 x 128), then each screen row copies its cells' colours
            // (a log and a colour mix per cell instead of per pixel)
            std::vector<DWORD> cell(static_cast<size_t>(TvScopeData::kCols) * TvScopeData::kLevels, 0);
            for (size_t i = 0; i < cell.size(); i++) {
                const int n = d.wave[i];
                if (n > 0) {
                    const float a = std::min(1.0f, 0.25f + std::log(1.0f + n) / scale);
                    const COLORREF c = a < 0.85f ? Mix(boxBg, hot, a / 0.85f) : Mix(hot, kTextColor, (a - 0.85f) / 0.15f);
                    cell[i] = 0xFF000000u | (static_cast<DWORD>(GetRValue(c)) << 16) | (static_cast<DWORD>(GetGValue(c)) << 8) | GetBValue(c);
                }
            }
            std::vector<int> colOf(gw);
            for (int x = 0; x < gw; x++) {
                colOf[x] = std::clamp(x * TvScopeData::kCols / gw, 0, TvScopeData::kCols - 1) * TvScopeData::kLevels;
            }
            for (int y = 0; y < gh; y++) {
                const int level = std::clamp((gh - 1 - y) * TvScopeData::kLevels / gh, 0, TvScopeData::kLevels - 1);
                DWORD* row = reinterpret_cast<DWORD*>(bits + (static_cast<size_t>(g.top + y) * outW + g.left) * 4);
                for (int x = 0; x < gw; x++) {
                    const DWORD c = cell[colOf[x] + level];
                    if (c) {
                        row[x] = c;
                    }
                }
            }
        }
        PerfMark("waveform");
    }

    // --- Measured tone curve: input nits -> output nits (log / log; the diagonal = unchanged)
    {
        const int labelW = u * 13 / 10;
        const RECT g = box(boxCurve, L"Tone curve  (input -> output, measured)", labelW);
        const RECT plot = { g.left, g.top, g.right, g.bottom - u * 45 / 100 }; // room for the x labels
        for (float n : kNitsMarks) {
            const int x = logPos(n, plot.left, plot.right - 1);
            const int y = plot.bottom - 1 - (logPos(n, 0, plot.bottom - plot.top - 1));
            vline(x, plot.top, plot.bottom, gridColor);
            hline(plot.left, plot.right, y, gridColor);
            RECT rx = { x - u, plot.bottom, x + u, g.bottom };
            DrawLine(hdc, fontAxis, kDimTextColor, nitsLabel(n), rx, DT_CENTER);
            RECT ry = { boxCurve.left + pad / 4, y - u / 4, plot.left - pad / 4, y + u / 4 };
            DrawLine(hdc, fontAxis, kDimTextColor, nitsLabel(n), ry, DT_RIGHT);
        }
        auto px = [&](float nits) { return logPos(nits, plot.left, plot.right - 1); };
        auto py = [&](float nits) { return plot.bottom - 1 - logPos(nits, 0, plot.bottom - plot.top - 1); };
        polyline({ { px(0.1f), py(0.1f) }, { px(10000.0f), py(10000.0f) } }, Mix(boxBg, kDimTextColor, 0.5f), std::max(1, lineW / 2));
        if (!d.outputKind) { // the display's peak (SDR output)
            hline(plot.left, plot.right, py(static_cast<float>(displayNits)), Mix(boxBg, kFocusColor, 0.6f));
        }
        if (d.haveCurve) {
            std::vector<POINT> pts;
            for (int b = 0; b < TvScopeData::kCurveBins; b++) {
                const float inN = CTvScopes::CurveBinNits(b);
                if (d.curveOut[b] >= 0.0f && inN >= 0.1f) {
                    pts.push_back({ px(inN), py(std::max(0.1f, outNits(d.curveOut[b]))) });
                }
            }
            polyline(pts, kFocusColor, lineW);
            for (const auto& p : pts) {
                canvas.FillCircleAA(static_cast<float>(p.x), static_cast<float>(p.y), lineW * 1.2f, kTextColor);
            }
            if (d.haveInput) { // this frame's peak
                vline(px(d.inPeakNits), plot.top, plot.bottom, Mix(boxBg, kTextColor, 0.5f));
            }
        } else {
            const LPCWSTR why = !m_pMadVr ? L"" : (d.hdrOutput ? L"HDR passthrough: madVR doesn't tone map"
                                                               : d.haveInput ? L"SDR video: nothing is tone mapped" : L"Measuring...");
            RECT rm = plot;
            DrawLine(hdc, fontLine, kDimTextColor, why, rm, DT_CENTER);
        }
    }

    // --- History: the last 60 s of frame peak and average, input and output
    {
        const int labelW = u * 13 / 10;
        const RECT g = box(boxHist, L"Last 60 s  (frame peak / average)", labelW);
        // legend in the caption line, right-aligned
        struct Leg { LPCWSTR name; COLORREF c; };
        const Leg legs[4] = { { L"input peak", kTextColor }, { L"input avg", kDimTextColor },
                              { L"output peak", kFocusColor }, { L"output avg", Mix(kFocusColor, kDimTextColor, 0.5f) } };
        int lx = boxHist.right - pad / 2;
        for (int k = 3; k >= 0; k--) {
            const int w = TextWidth(hdc, fontAxis, legs[k].name);
            RECT rl = { lx - w, boxHist.top + pad / 4, lx, boxHist.top + pad / 4 + u * 55 / 100 };
            DrawLine(hdc, fontAxis, legs[k].c, legs[k].name, rl, DT_RIGHT);
            RECT sw = { lx - w - u / 2, (rl.top + rl.bottom) / 2 - lineW, lx - w - u / 6, (rl.top + rl.bottom) / 2 + lineW };
            FillSolid(hdc, sw, legs[k].c);
            lx -= w + u;
        }
        for (float n : kNitsMarks) {
            const int y = g.bottom - 1 - logPos(n, 0, g.bottom - g.top - 1);
            hline(g.left, g.right, y, gridColor);
            RECT ry = { boxHist.left + pad / 4, y - u / 4, g.left - pad / 4, y + u / 4 };
            DrawLine(hdc, fontAxis, kDimTextColor, nitsLabel(n), ry, DT_RIGHT);
        }
        if (!d.history.empty()) {
            const ULONGLONG now = d.history.back().t;
            auto hx = [&](ULONGLONG t) { return g.right - 1 - static_cast<int>((g.right - g.left - 1) * std::min<ULONGLONG>(60000, now - t) / 60000); };
            auto hy = [&](float nits) { return g.bottom - 1 - logPos(nits, 0, g.bottom - g.top - 1); };
            std::vector<POINT> a, b, c, e;
            for (const auto& h : d.history) {
                const int x = hx(h.t);
                a.push_back({ x, hy(h.inPeak) });
                b.push_back({ x, hy(h.inAvg) });
                if (h.outPeak > 0.0f) { // no output measured yet at the very start
                    c.push_back({ x, hy(outNits(h.outPeak)) });
                    e.push_back({ x, hy(outNits(h.outAvg)) });
                }
            }
            polyline(b, kDimTextColor, lineW);
            polyline(e, legs[3].c, lineW);
            polyline(a, kTextColor, lineW);
            polyline(c, kFocusColor, lineW);
        }
    }

    // --- Numbers
    {
        const RECT g = box(boxStats, L"Now", 0);
        const int rowH = u * 54 / 100;
        int y = g.top;
        auto row = [&](LPCWSTR label, const CStringW& value) {
            if (y + rowH > boxStats.bottom - pad / 4) {
                return;
            }
            RECT rl = { boxStats.left + pad / 2, y, boxStats.left + (boxStats.right - boxStats.left) * 48 / 100, y + rowH };
            RECT rv = { rl.right, y, boxStats.right - pad / 2, y + rowH };
            DrawLine(hdc, fontLine, kDimTextColor, label, rl, DT_LEFT);
            DrawLine(hdc, fontLine, kTextColor, value, rv, DT_RIGHT);
            y += rowH;
        };
        auto outText = [&](float code) {
            CStringW s = fmtNits(outNits(code));
            if (!d.outputKind) {
                CStringW pc;
                pc.Format(L"  (%.0f%%)", code * 100.0f);
                s += pc;
            }
            return s;
        };
        row(L"Input peak", d.haveInput ? fmtNits(d.inPeakNits) : CStringW(L"..."));
        row(L"Input average", d.haveInput ? fmtNits(d.inAvgNits) : CStringW(L"..."));
        row(L"Output peak", d.haveOutput ? outText(d.outPeakCode) : CStringW(L"..."));
        row(L"Output average", d.haveOutput ? outText(d.outAvgCode) : CStringW(L"..."));
        row(L"Brightest input so far", d.haveInput ? fmtNits(d.inMaxSeenNits) : CStringW(L"..."));
        row(L"File MaxCLL / MaxFALL", (maxCll.IsEmpty() && maxFall.IsEmpty()) ? CStringW(L"not in the file")
                                                                                : (maxCll.IsEmpty() ? CStringW(L"?") : maxCll) + L" / " + (maxFall.IsEmpty() ? CStringW(L"?") : maxFall));
        row(L"Mastering display", mastering.IsEmpty() ? CStringW(L"not in the file") : mastering);
        if (!hdrFormat.IsEmpty()) {
            row(L"HDR format", hdrFormat);
        }
        CStringW frames;
        frames.Format(L"%d drawn  %s  %d dropped", d.framesDrawn, kDotSep, d.framesDropped);
        row(L"madVR frames", frames);
    }

    if (showHints) {
        RECT rHint = { margin, panelH - hintH - pad / 2, outW - margin, panelH - pad / 2 };
        DrawLine(hdc, fontHint, kDimTextColor, L"OK  next tab   Back  return   (measuring only while this page is open)", rHint, DT_LEFT);
    }

    SelectObject(hdc, oldFont);
    ReleaseFont(fontTitle);
    ReleaseFont(fontSub);
    ReleaseFont(fontBox);
    ReleaseFont(fontAxis);
    ReleaseFont(fontLine);
    ReleaseFont(fontHint);
    PerfMark("draw");
    Present(ElemMenu, SlotInfo, 0, 0, 0, kPanelAlpha, 3, outH * 2 / 100); // drops in from the top edge
}

void CTvMenu::RenderPicker()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    int hue = 0, sat = 0, light = 0;
    PickerGet(hue, sat, light);

    // Same scale as the lists ("Menu size")
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int pad = unit / 3;
    const int titleH = unit;
    const int rowH = unit * 16 / 10;           // label line + bar
    const int barH = std::max(8, unit * 30 / 100);
    const bool showHints = CTvMode::IsOn(TvOpt::KeyHints);
    const int hintH = showHints ? unit * 7 / 10 : 0;
    const int panelW = std::min(outW - unit, std::max(unit * 14, outW * 40 / 100 * CTvMode::Get(TvOpt::MenuTextPct) / 100));
    const int panelH = pad + titleH + 3 * rowH + hintH + pad;
    const int panelX = (outW - panelW) / 2;
    // above the bar, which shows below it for the TV Mode colors
    const int panelY = m_nPickerTarget == 2 ? (outH - panelH) / 2 : std::max(0, std::min((outH - panelH) / 2, outH - BarHeightAt(outH) - outH * 2 / 100 - panelH));
    m_elemRect = { panelX, panelY, panelX + panelW, panelY + panelH };
    m_hitRowsVisible = 0;
    m_hitButtons.clear();
    m_hitSeekX1 = m_hitSeekX0 = 0;

    CDibCanvas canvas(panelW, panelH);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, panelW, panelH };
    FillSolid(hdc, all, kPanelColor);

    HFONT fontTitle = MakeFont(unit * 52 / 100, FW_SEMIBOLD);
    HFONT fontRow = MakeFont(unit * 44 / 100, FW_NORMAL);
    HFONT fontHint = MakeFont(unit * 31 / 100, FW_NORMAL);
    HGDIOBJ oldFont = SelectObject(hdc, fontTitle);

    // Title, with a preview swatch and the hex value on the right
    const COLORREF chosen = CTvMode::Hsl(hue, sat, light);
    RECT rTitle = { pad * 2, pad, panelW - pad * 2, pad + titleH };
    DrawLine(hdc, fontTitle, kDimTextColor, m_nPickerTarget == 2 ? L"Custom subtitle color" : m_nPickerTarget == 1 ? L"Custom background color" : L"Custom accent color", rTitle, DT_LEFT);
    const int swatchW = unit * 2;
    RECT rSwatch = { rTitle.right - swatchW, rTitle.top + pad / 2, rTitle.right, rTitle.bottom - pad / 2 };
    // a thin outline, so a colour close to the panel's own can be seen
    FillSolid(hdc, rSwatch, kDimTextColor);
    RECT rInner = rSwatch;
    const int edge = std::max(1, unit / 40);
    InflateRect(&rInner, -edge, -edge);
    FillSolid(hdc, rInner, chosen);
    CStringW hex;
    hex.Format(L"#%02X%02X%02X", GetRValue(chosen), GetGValue(chosen), GetBValue(chosen));
    RECT rHex = { rTitle.left, rTitle.top, rSwatch.left - pad, rTitle.bottom };
    DrawLine(hdc, fontRow, kTextColor, hex, rHex, DT_RIGHT);

    // Three rows: label + value, then the gradient bar with a marker
    struct PickerRow { LPCWSTR name; int value; int max; };
    const PickerRow rows[3] = {
        { L"Hue", hue, 359 },
        { L"Saturation", sat, 100 },
        { L"Lightness", light, 100 },
    };
    for (int i = 0; i < 3; i++) {
        const int top = pad + titleH + i * rowH;
        const bool focused = (i == m_nFocus);
        if (focused) {
            RECT rf = { pad, top, panelW - pad, top + rowH };
            FillSolid(hdc, rf, Mix(kPanelColor, kTextColor, 0.07f));
            RECT edge = { pad, top, pad + std::max(3, unit / 12), top + rowH };
            FillSolid(hdc, edge, kFocusColor);
        }
        RECT rLabel = { pad * 2, top, panelW - pad * 2, top + rowH * 50 / 100 };
        DrawLine(hdc, fontRow, focused ? kTextColor : kDimTextColor, rows[i].name, rLabel, DT_LEFT);
        CStringW v;
        v.Format(L"%d", rows[i].value);
        v += (i == 0) ? CStringW(kDegree) : CStringW(L" %");
        DrawLine(hdc, fontRow, focused ? kTextColor : kDimTextColor, v, rLabel, DT_RIGHT);

        // Gradient
        const int bx0 = pad * 2, bx1 = panelW - pad * 2;
        const int by = top + rowH * 58 / 100;
        for (int x = bx0; x < bx1; x++) {
            const float f = (x - bx0) / static_cast<float>(bx1 - bx0 - 1);
            COLORREF c;
            if (i == 0) {
                c = CTvMode::Hsl(static_cast<int>(f * 359), sat, light);
            } else if (i == 1) {
                c = CTvMode::Hsl(hue, static_cast<int>(f * 100), light);
            } else {
                c = CTvMode::Hsl(hue, sat, static_cast<int>(f * 100));
            }
            RECT col = { x, by, x + 1, by + barH };
            FillSolid(hdc, col, c);
        }
        // Marker: white line with a dark edge so it shows on any colour
        const int mx = bx0 + (bx1 - bx0 - 1) * rows[i].value / rows[i].max;
        RECT outer = { mx - 3, by - 3, mx + 4, by + barH + 3 };
        RECT inner = { mx - 1, by - 3, mx + 2, by + barH + 3 };
        FillSolid(hdc, outer, RGB(20, 20, 20));
        FillSolid(hdc, inner, RGB(255, 255, 255));
        // Mouse: a taller hit area than the bar itself
        m_hitPickerBar[i] = { panelX + bx0, panelY + top + rowH * 45 / 100, panelX + bx1, panelY + top + rowH };
    }

    if (showHints) {
        CStringW hint;
        hint.Format(TvFmt(L"%s choose   %s%s adjust   Back done"), kArrowUpDown, kTriLeft, kTriRight);
        RECT rHint = { pad * 2, pad + titleH + 3 * rowH, panelW - pad * 2, panelH - pad };
        DrawLine(hdc, fontHint, kDimTextColor, hint, rHint, DT_LEFT);
    }

    SelectObject(hdc, oldFont);
    ReleaseFont(fontTitle);
    ReleaseFont(fontRow);
    ReleaseFont(fontHint);

    const float fade = std::clamp(m_fFade, 0.0f, 1.0f);
    canvas.ApplyRoundedAlpha(pad, static_cast<BYTE>(kPanelAlpha * fade + 0.5f), static_cast<BYTE>(255 * fade + 0.5f));

    HBITMAP hbm = canvas.Detach();
    m_pOsd->OsdSetBitmap(kOsdName, hbm, nullptr, 0, panelX, panelY + SlideOffset(outH * 2 / 100), false, kZOrder, 0,
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
    m_hbmMenu = hbm;
    m_shown[ElemMenu].valid = false; // drawn the older way (no kept drawing)
}

// --- A curve of the subtitle options (CTvCurve), over the film. Two levels: the presets (Left / Right, used at once), and with Down or OK
// the curve's own points, at any of its stops: Left / Right go along it, Up / Down change the value there, OK adds a point or removes it.
// The sample subtitle shows the selected stop, a line on the curve the film as it is now
void CTvMenu::OpenCurve(TvCurve curve)
{
    m_curve = curve;
    m_bCurvePoints = false;
    m_nOptionsFocus = m_nFocus;
    const double now = CurveNow();
    ShowPage(Page::Curve, CTvCurve::NearestStop(curve, now >= 0.0 ? now : curve == TvCurve::Light ? 0.0 : 1.85));
}

double CTvMenu::CurveNow() const
{
    return m_curve == TvCurve::Light ? static_cast<double>(g_subtitleSceneLight) : m_fSubShape > 0.0 ? m_fSubShape : -1.0;
}

int CTvMenu::CurveNowPlace() const
{
    const double now = CurveNow();
    return now < 0.0 ? -1 : static_cast<int>(std::lround(CTvCurve::X(m_curve, now) * 200.0f)) * 1000 + static_cast<int>(std::lround(now * 100.0));
}

void CTvMenu::SetCurvePoint(int stop, int value)
{
    if (value != CTvCurve::Values(m_curve)[stop]) {
        CTvCurve::SetPoint(m_curve, stop, value);
    }
}

// Adds a point where there is none, on the curve; removes the one that is there
void CTvMenu::ToggleCurvePoint(int stop)
{
    if (CTvCurve::Points(m_curve)[stop] < 0) {
        CTvCurve::SetPoint(m_curve, stop, CTvCurve::Values(m_curve)[stop]);
    } else if (CTvCurve::CanRemove(m_curve, stop)) {
        CTvCurve::SetPoint(m_curve, stop, -1);
    }
    Render();
}

void CTvMenu::NextCurvePreset(int dir)
{
    const int count = CTvCurve::PresetCount(m_curve), last = count - (CTvCurve::HasCustom(m_curve) ? 0 : 1); // the custom one is the last
    const int current = CTvCurve::Preset(m_curve);
    const int next = std::clamp((current < 0 ? count : current) + dir, 0, last);
    if (next != (current < 0 ? count : current)) {
        CTvCurve::SetPreset(m_curve, next == count ? -1 : next);
        Render();
    }
}

void CTvMenu::DragCurvePoint(int y)
{
    if (m_nCurveBottom <= m_nCurveTop) {
        return;
    }
    const double value = m_nCurveLow + (m_nCurveBottom - y) * static_cast<double>(m_nCurveHigh - m_nCurveLow) / (m_nCurveBottom - m_nCurveTop);
    const int step = m_curve == TvCurve::Distance ? 1 : 5;
    SetCurvePoint(m_nFocus, std::clamp(static_cast<int>(std::lround(value / step)) * step, std::max(m_nCurveLow, CTvCurve::Lowest(m_curve)), std::min(m_nCurveHigh, CTvCurve::Highest(m_curve))));
    RequestRender();
}

// A click on a preset uses it; on the curve the nearest stop is selected and its value follows the mouse. right: removes the point there
bool CTvMenu::ClickCurve(POINT pt, bool right)
{
    const auto preset = std::find_if(m_hitCurvePresets.begin(), m_hitCurvePresets.end(), [&](const auto& hit) { return PtInRect(&hit.first, pt); });
    if (preset != m_hitCurvePresets.end()) {
        if (!right) {
            m_bCurvePoints = false;
            CTvCurve::SetPreset(m_curve, preset->second);
            Render();
        }
        return !right;
    }
    const int height = m_nCurveBottom - m_nCurveTop;
    if (m_hitCurvePoints.size() < 2 || pt.y < m_nCurveTop - height / 4 || pt.y > m_nCurveBottom + height / 8) {
        return false;
    }
    const auto nearest = std::min_element(m_hitCurvePoints.begin(), m_hitCurvePoints.end(), [&](const POINT& a, const POINT& b) { return std::abs(a.x - pt.x) < std::abs(b.x - pt.x); });
    const int stop = static_cast<int>(nearest - m_hitCurvePoints.begin());
    if (right) {
        const int reach = (m_hitCurvePoints[1].x - m_hitCurvePoints[0].x) * 2 / 3;
        if (std::abs(nearest->x - pt.x) > reach || std::abs(nearest->y - pt.y) > reach || !CTvCurve::CanRemove(m_curve, stop)) {
            return false;
        }
        m_nFocus = stop;
        ToggleCurvePoint(stop);
        return true;
    }
    m_bCurvePoints = true;
    m_nFocus = stop;
    m_nDragPicker = stop;
    DragCurvePoint(pt.y);
    return true;
}

bool CTvMenu::HandleCurveKey(UINT vk, bool isRepeat)
{
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT: {
            const int dir = vk == VK_RIGHT ? 1 : -1;
            if (!m_bCurvePoints) {
                NextCurvePreset(dir);
                return true;
            }
            const int stop = std::clamp(m_nFocus + dir, 0, CTvCurve::Stops(m_curve) - 1);
            if (stop != m_nFocus) {
                m_nFocus = stop;
                Render();
            }
            return true;
        }
        case VK_UP:
        case VK_DOWN:
            if (m_bCurvePoints) {
                SetCurvePoint(m_nFocus, CTvCurve::Step(m_curve, CTvCurve::Values(m_curve)[m_nFocus], vk == VK_UP ? 1 : -1));
                Render();
            } else if (vk == VK_DOWN && !isRepeat) {
                m_bCurvePoints = true;
                Render();
            }
            return true;
        case VK_RETURN:
            if (!isRepeat) {
                if (m_bCurvePoints) {
                    ToggleCurvePoint(m_nFocus);
                } else {
                    m_bCurvePoints = true;
                    Render();
                }
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                if (m_bCurvePoints) {
                    m_bCurvePoints = false; // to the presets
                    Render();
                } else {
                    Back(); // values are saved as they change
                }
            }
            return true;
        default:
            return false;
    }
}

void CTvMenu::RenderCurve()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    // Same scale as the lists ("Menu size")
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int pad = unit / 3;
    const bool showHints = CTvMode::IsOn(TvOpt::KeyHints);
    const int panelW = std::min(outW - unit, std::max(unit * 21, outW * 48 / 100 * CTvMode::Get(TvOpt::MenuTextPct) / 100));
    HFONT fontTitle = MakeFont(unit * 52 / 100, FW_SEMIBOLD);
    HFONT fontRow = MakeFont(unit * 44 / 100, FW_NORMAL);
    HFONT fontPoint = MakeFont(unit * 44 / 100, FW_SEMIBOLD);
    HFONT fontSmall = MakeFont(unit * 36 / 100, FW_NORMAL);
    HFONT fontHint = MakeFont(unit * 31 / 100, FW_NORMAL);

    // The presets, in as many lines as they need
    const int current = CTvCurve::Preset(m_curve), count = CTvCurve::PresetCount(m_curve);
    std::vector<std::pair<RECT, int>> presets;
    const int chipH = unit * 74 / 100, chipGap = unit * 16 / 100;
    int chipLines = 1, axisW = 0;
    {
        HDC hdcScreen = GetDC(nullptr);
        HGDIOBJ old = SelectObject(hdcScreen, fontSmall);
        int x = pad * 2, y = pad + unit;
        const int all = count + (CTvCurve::HasCustom(m_curve) ? 1 : 0);
        for (int i = 0; i < all; i++) {
            const int preset = i < count ? i : -1;
            const int w = TextWidth(hdcScreen, fontSmall, CTvCurve::PresetName(m_curve, preset)) + unit * 60 / 100;
            if (x > pad * 2 && x + w > panelW - pad * 2) {
                x = pad * 2;
                y += chipH + chipGap;
                chipLines++;
            }
            presets.push_back({ { x, y, std::min(x + w, panelW - pad * 2), y + chipH }, preset });
            x += w + chipGap;
        }
        axisW = TextWidth(hdcScreen, fontSmall, CTvCurve::ValueText(m_curve, 100)) + unit * 20 / 100;
        SelectObject(hdcScreen, old);
        ReleaseDC(nullptr, hdcScreen);
    }
    const int graphTop = pad + unit + chipLines * (chipH + chipGap) + pad / 2;
    const int namesH = unit * 60 / 100, captionH = unit * 64 / 100, hintH = showHints ? unit * 7 / 10 : 0;
    const int rest = graphTop + namesH + captionH + hintH + pad;
    const int graphH = std::clamp(outH * 62 / 100 - rest, unit * 5 / 2, unit * 5); // the sample subtitle stays clear
    const int panelH = rest + graphH;
    const int panelX = (outW - panelW) / 2;
    const int panelY = outH * 4 / 100;
    m_elemRect = { panelX, panelY, panelX + panelW, panelY + panelH };
    m_hitRowsVisible = 0;
    m_hitButtons.clear();
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_hitCurvePresets.clear();
    m_hitCurvePoints.clear();

    CDibCanvas& canvas = Content(SlotInfo, panelW, panelH);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, panelW, panelH };
    FillSolid(hdc, all, kPanelColor);
    HGDIOBJ oldFont = SelectObject(hdc, fontTitle);

    // The values it reaches from top to bottom; stays as it is while a point is dragged
    const std::vector<int> points = CTvCurve::Points(m_curve), values = CTvCurve::Values(m_curve);
    if (m_nDragPicker < 0) {
        const int highest = *std::max_element(values.begin(), values.end());
        m_nCurveLow = m_curve == TvCurve::Size ? 50 : 0;
        m_nCurveHigh = m_curve == TvCurve::Size ? std::clamp((highest + 49) / 50 * 50, 150, 250) : m_curve == TvCurve::Light ? 100 : highest <= 30 ? 30 : highest <= 60 ? 60 : highest <= 100 ? 100 : 150;
    }
    const RECT rGraph = { pad * 2 + axisW, graphTop, panelW - pad * 2, graphTop + graphH };
    const int plotTop = rGraph.top + unit * 70 / 100, plotBottom = rGraph.bottom - unit * 25 / 100; // (room for the values above the points)
    const float left = rGraph.left + unit * 0.7f, right = rGraph.right - unit * 0.7f;
    const int n = static_cast<int>(values.size());
    std::vector<float> xs(n), ys(n);
    auto yOf = [&](double value) { return plotBottom - static_cast<float>((value - m_nCurveLow) / (m_nCurveHigh - m_nCurveLow)) * (plotBottom - plotTop); };
    for (int i = 0; i < n; i++) {
        xs[i] = left + (right - left) * i / (n - 1);
        ys[i] = yOf(values[i]);
        m_hitCurvePoints.push_back({ panelX + static_cast<int>(xs[i]), panelY + static_cast<int>(ys[i]) });
    }
    m_nCurveTop = panelY + plotTop;
    m_nCurveBottom = panelY + plotBottom;
    FillSolid(hdc, rGraph, Mix(kPanelColor, kTextColor, 0.05f));
    const int hair = std::max(1, unit / 40);
    for (int k = 0; k <= 2; k++) {
        const int y = static_cast<int>(yOf(m_nCurveLow + (m_nCurveHigh - m_nCurveLow) * k / 2.0));
        RECT line = { rGraph.left, y, rGraph.right, y + hair };
        FillSolid(hdc, line, Mix(kPanelColor, kTextColor, 0.16f));
    }
    // The film as it is now
    const double now = CurveNow();
    m_nCurveNow = CurveNowPlace();
    if (now >= 0.0) {
        const int x = static_cast<int>(left + (right - left) * CTvCurve::X(m_curve, now));
        RECT line = { x - hair, rGraph.top, x + hair, rGraph.bottom };
        FillSolid(hdc, line, Mix(kPanelColor, kTextColor, 0.45f));
    }
    // The curve: on beyond its ends, where it stays the same. Its points; a small dot at the stops without one
    const int selected = m_bCurvePoints ? std::clamp(m_nFocus, 0, n - 1) : -1;
    const float thick = std::max(1.5f, unit * 0.045f);
    canvas.LineAA(rGraph.left + thick, ys[0], xs[0], ys[0], thick, kFocusColor);
    for (int i = 1; i < n; i++) {
        canvas.LineAA(xs[i - 1], ys[i - 1], xs[i], ys[i], thick, kFocusColor);
    }
    canvas.LineAA(xs[n - 1], ys[n - 1], rGraph.right - thick, ys[n - 1], thick, kFocusColor);
    for (int i = 0; i < n; i++) {
        const float r = unit * (i == selected ? 0.2f : points[i] >= 0 ? 0.14f : 0.065f);
        if (i == selected) {
            canvas.FillCircleAA(xs[i], ys[i], r * 1.45f, kFocusColor);
        }
        canvas.FillCircleAA(xs[i], ys[i], r, kTextColor);
        if (i == selected && points[i] < 0) {
            canvas.FillCircleAA(xs[i], ys[i], r * 0.65f, kPanelColor);
        }
    }
    for (const auto& p : presets) {
        const float l = static_cast<float>(p.first.left), t = static_cast<float>(p.first.top), r = static_cast<float>(p.first.right), b = static_cast<float>(p.first.bottom);
        // the preset in use; brighter while the arrows are on them
        const COLORREF back = p.second != current ? Mix(kPanelColor, kTextColor, 0.12f) : m_bCurvePoints ? Mix(kPanelColor, kFocusColor, 0.45f) : kFocusColor;
        canvas.FillRoundPolyAA({ { l, t }, { r, t }, { r, b }, { l, b } }, (b - t) / 2.0f, back);
        RECT hit = p.first;
        OffsetRect(&hit, panelX, panelY);
        m_hitCurvePresets.push_back({ hit, p.second });
    }

    // Texts
    const wchar_t arrow[] = { L' ', L' ', 0x2192, L' ', L' ', 0 };
    RECT rTitle = { pad * 2, pad, panelW - pad * 2, pad + unit };
    DrawLine(hdc, fontTitle, kDimTextColor, CTvCurve::Name(m_curve), rTitle, DT_LEFT);
    if (selected >= 0) {
        DrawLine(hdc, fontRow, kTextColor, CTvCurve::AtText(m_curve, CTvCurve::StopAt(m_curve, selected)) + arrow + CTvCurve::ValueText(m_curve, values[selected]), rTitle, DT_RIGHT);
    }
    for (const auto& p : presets) {
        DrawLine(hdc, fontSmall, kTextColor, CTvCurve::PresetName(m_curve, p.second), p.first, DT_CENTER);
    }
    for (int k = 0; k <= 2; k++) {
        const int value = m_nCurveLow + (m_nCurveHigh - m_nCurveLow) * k / 2, y = static_cast<int>(yOf(value));
        RECT r = { 0, y - unit / 2, rGraph.left - unit * 15 / 100, y + unit / 2 };
        DrawLine(hdc, fontSmall, kDimTextColor, CTvCurve::ValueText(m_curve, value), r, DT_RIGHT);
    }
    for (int i = 0; i < n; i++) {
        const bool chosen = i == selected;
        const int x = static_cast<int>(xs[i]), y = static_cast<int>(ys[i]);
        if (chosen || points[i] >= 0) {
            RECT rValue = { x - unit, y - unit * 85 / 100, x + unit, y - unit * 30 / 100 };
            DrawLine(hdc, chosen ? fontPoint : fontSmall, chosen ? kTextColor : kDimTextColor, CTvCurve::ValueText(m_curve, values[i], true), rValue, DT_CENTER);
        }
        RECT rName = { x - unit, rGraph.bottom, x + unit, rGraph.bottom + namesH };
        DrawLine(hdc, chosen ? fontPoint : fontSmall, chosen || points[i] >= 0 ? kTextColor : kDimTextColor, CTvCurve::AtText(m_curve, CTvCurve::StopAt(m_curve, i), true), rName, DT_CENTER);
    }
    RECT rCaption = { pad * 2, rGraph.bottom + namesH, panelW - pad * 2, rGraph.bottom + namesH + captionH };
    if (now >= 0.0) {
        CStringW s;
        s.Format(TvFmt(L"Now %s"), CTvCurve::AtText(m_curve, now).GetString());
        s += arrow + CTvCurve::ValueText(m_curve, static_cast<int>(std::lround(CTvCurve::ValueAt(m_curve, now))));
        const RawText raw(true);
        DrawLine(hdc, fontSmall, kTextColor, s, rCaption, DT_RIGHT);
        rCaption.right -= TextWidth(hdc, fontSmall, s) + unit / 2;
    }
    DrawLine(hdc, fontSmall, kDimTextColor, m_curve == TvCurve::Light ? L"Average light of the picture (APL), %" : L"Shape of the picture", rCaption, DT_LEFT);
    if (showHints) {
        CStringW hint;
        if (selected < 0) {
            hint.Format(TvFmt(L"%s%s preset   OK change the points   Back done"), kTriLeft, kTriRight);
        } else if (points[selected] < 0 || CTvCurve::CanRemove(m_curve, selected)) {
            hint.Format(TvFmt(L"%s%s along the curve   %s change   OK %s   Back presets"), kTriLeft, kTriRight, kArrowUpDown,
                        TvText(points[selected] < 0 ? L"add a point" : L"remove the point"));
        } else {
            hint.Format(TvFmt(L"%s%s along the curve   %s change   Back presets"), kTriLeft, kTriRight, kArrowUpDown);
        }
        RECT rHint = { pad * 2, panelH - pad - hintH, panelW - pad * 2, panelH - pad };
        DrawLine(hdc, fontHint, kDimTextColor, hint, rHint, DT_LEFT);
    }

    SelectObject(hdc, oldFont);
    for (HFONT font : { fontTitle, fontRow, fontPoint, fontSmall, fontHint }) {
        ReleaseFont(font);
    }
    PerfMark("draw");
    Present(ElemMenu, SlotInfo, panelX, panelY, pad, kPanelAlpha, 1, outH * 2 / 100);
}

void CTvMenu::RenderPauseScreen()
{
    // The pause card (the info card with the time added), or with its key / Up the one of the start; each where its options say
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };
    ReadCard(m_pMainFrame, m_bPauseTime);
    if (!m_bPauseTime && m_cardBadges.empty() && m_strCardLine.IsEmpty() && !CardClockOn(false)) {
        m_bCardTitle = true; // all of it is off, but it was asked for
    }
    const bool top = !CardPlace::From(CTvMode::Get(m_bPauseTime ? TvOpt::CardPausePlace : TvOpt::CardStartPlace)).bottom;
    SIZE box = {};
    int pad = 0;
    HBITMAP hbm = DrawCard(outW, outH, m_bPauseTime, std::clamp(m_fFade, 0.0f, 1.0f), box, pad);
    if (!hbm) {
        return;
    }
    const POINT at = m_movePause.Step(CardAt(InfoCard(m_bPauseTime), outW, outH, box, pad));
    const int boxX = at.x, boxY = at.y;
    m_elemRect = { boxX, boxY, boxX + box.cx, boxY + box.cy };
    m_hitButtons.clear();
    m_hitRowsVisible = 0;
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_pOsd->OsdSetBitmap(kOsdName, hbm, nullptr, 0, boxX, boxY + (top ? 0 : std::min(pad * 2, SlideOffset(outH * 2 / 100))), false, kZOrder, 0,
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
    m_hbmMenu = hbm;
    m_shown[ElemMenu].valid = false; // drawn the older way (no kept drawing)
    if (m_bCardMoves) {
        EndStartInfo(); // the one above the bar, now that this one is in its place
    }
}

POINT CTvMenu::CardMove::Step(POINT target)
{
    const ULONGLONG now = GetTickCount64();
    const float ms = 260.0f * CTvMode::AnimScale();
    if (!valid || ms <= 0.0f) {
        since = 0;
    } else if (std::abs(target.y - to.y) > 2 || std::abs(target.x - to.x) > 100) {
        from = at;
        since = now;
    } // (else still or nearly the same place: its texts have another width)
    valid = true;
    to = at = target;
    if (since) {
        const float t = (now - since) / ms;
        if (t >= 1.0f) {
            since = 0;
        } else {
            const float left = 1.0f - t * t * (3.0f - 2.0f * t); // starts and ends gently
            at.x += static_cast<LONG>(std::lround((from.x - target.x) * left));
            at.y += static_cast<LONG>(std::lround((from.y - target.y) * left));
        }
    }
    return at;
}

// Next episode --------------------------------------------------------------
// Near the end of an episode played from a Jellyfin / Emby server: a card at the lower right with the next one and
// "Play now" / "Not now". Left alone, the next one starts when this one ends (TV options > Player). An episode that ends
// without the card having been up for ten seconds (a jump to the end, another menu open) waits with it for the rest of them.

namespace
{
    constexpr int kNextAfterEndSec = 10;
}

bool CTvMenu::NextAvailable(CMainFrame* pMainFrame, bool byItself)
{
    const CAppSettings& s = AfxGetAppSettings();
    if (!s.bTvMode || !pMainFrame || pMainFrame->GetLoadState() != MLS::LOADED || pMainFrame->m_wndPlaylistBar.GetCount() > 1) {
        return false; // the user's own playlist goes first
    }
    // something else was asked for once after this file (standby, shut down, do nothing ...). "Close" and "next file" only say
    // what comes after the last one; "repeat" leaves the choice, see NextSecondsLeft
    if (byItself && (s.nCLSwitches & CLSW_AFTERPLAYBACK_MASK & ~(CLSW_CLOSE | CLSW_PLAYNEXT))) {
        return false;
    }
    return CTvMediaServer::Instance().GetNext(m_next);
}

int CTvMenu::NextSecondsLeft()
{
    const CAppSettings& s = AfxGetAppSettings();
    if (!CTvMode::IsOn(TvOpt::NextAutoPlay) || (s.fLoopForever && !(s.nCLSwitches & CLSW_AFTERPLAYBACK_MASK))) {
        return -1; // (repeat: the file starts again unless the next one is picked; with "/close" and the like it doesn't repeat)
    }
    if (m_nextState == NextState::Ended) {
        return std::max(0, kNextAfterEndSec - static_cast<int>((GetTickCount64() - m_nNextEndedAt) / 1000));
    }
    const REFERENCE_TIME left = m_pMainFrame->GetDur() - m_pMainFrame->GetPos();
    return static_cast<int>((std::max<REFERENCE_TIME>(0, left) + kSecond - 1) / kSecond);
}

bool CTvMenu::ShowNext(CMainFrame* pMainFrame)
{
    m_nNextFocus = 0;
    m_nNextShownAt = GetTickCount64();
    GetCursorPos(&m_ptNextMouse);
    if (!m_nNextOfferedAt) {
        m_nNextOfferedAt = m_nNextShownAt;
    }
    if (!m_bOpen) {
        return Open(pMainFrame, Page::NextUp, Page::None);
    }
    ApplyPending();
    m_rtPreview = -1;
    m_bBarEdit = m_bBarEditCarry = false;
    m_crumbs.clear();
    m_parent = m_mainParent = Page::None;
    ShowPage(Page::NextUp, 0);
    return true;
}

// Where the next episode is offered: the start of the last chapter (the credits, usually) or a fixed time before the end.
// A last chapter that is long (part of the story), or a mark right at the end, isn't one to go by.
REFERENCE_TIME CTvMenu::NextFrom(CMainFrame* pMainFrame)
{
    const REFERENCE_TIME dur = pMainFrame->GetDur();
    if (CTvMode::Get(TvOpt::NextPopup) == 2) {
        m_pMainFrame = pMainFrame;
        const std::vector<Chapter> chapters = GetChapters();
        for (size_t i = chapters.size(); i-- > 1;) {
            const REFERENCE_TIME left = dur - chapters[i].rt;
            if (left < 10 * kSecond) {
                continue; // only marks the end
            }
            if (left <= 2 * 60 * kSecond && left <= dur / 2) {
                return chapters[i].rt;
            }
            break;
        }
    }
    return dur - CTvMode::Get(TvOpt::NextPopupSec) * kSecond;
}

void CTvMenu::OnServerTick(CMainFrame* pMainFrame)
{
    UpdateNextOverBar();
    if (m_nNextWantedUntil && pMainFrame) {
        if (NextAvailable(pMainFrame, false)) {
            m_nNextWantedUntil = 0;
            PlayNext(pMainFrame, false);
            return;
        }
        if (GetTickCount64() > m_nNextWantedUntil || !CTvMediaServer::Instance().NextPending()) {
            m_nNextWantedUntil = 0;
        }
    }
    if (!AfxGetAppSettings().bTvMode || !pMainFrame || !CTvMode::IsOn(TvOpt::NextPopup)) {
        return;
    }
    const REFERENCE_TIME pos = pMainFrame->GetPos(), dur = pMainFrame->GetDur(), from = NextFrom(pMainFrame);
    if (dur <= 0 || from < dur / 3) {
        return; // too short for it (or no length)
    }
    if (m_nextState == NextState::Dismissed && pos < from - 5 * kSecond) {
        m_nextState = NextState::None; // moved back into the episode: ask again at the end
        m_rtNextNotBefore = 0;
    } else if (m_nextState == NextState::Dismissed && pos < m_rtNextRefused - 5 * kSecond) {
        m_nextState = NextState::None; // back a little: not at once, but when it gets there again
        m_rtNextNotBefore = std::min(m_rtNextRefused, dur - 10 * kSecond);
    } else if (pos < from - 5 * kSecond) {
        m_rtNextNotBefore = 0;
    }
    if (pos < from - 5 * kSecond) {
        m_nNextOfferedAt = 0;
    }
    if (m_nextState == NextState::None && !m_bOpen && pos >= std::max(from, m_rtNextNotBefore) && pMainFrame->GetMediaState() == State_Running &&
            NextAvailable(pMainFrame, true)) {
        ShowNext(pMainFrame);
    }
}

bool CTvMenu::OnPlaybackEnded(CMainFrame* pMainFrame)
{
    if (m_nextState == NextState::Dismissed || !CTvMode::IsOn(TvOpt::NextPopup) || m_bDragSeek || !NextAvailable(pMainFrame, true)) {
        return false;
    }
    if (m_nextState == NextState::Ended) {
        return true; // already waiting
    }
    // it was up long enough to say no; after a jump close to the end it stays for the rest of the ten seconds
    const ULONGLONG now = GetTickCount64();
    const bool showing = m_bOpen && (m_page == Page::NextUp || (m_page == Page::Bar && m_bNextBar));
    if (showing && CTvMode::IsOn(TvOpt::NextAutoPlay) && now - m_nNextOfferedAt >= kNextAfterEndSec * 1000) {
        PlayNext(pMainFrame, true);
        return true;
    }
    m_nextState = NextState::Ended;
    m_nNextEndedAt = showing ? m_nNextOfferedAt : now;
    if (!(m_bOpen && m_page == Page::NextUp) && !ShowNext(pMainFrame)) {
        m_nextState = NextState::Dismissed; // nothing to draw on
        return false;
    }
    // stay on the last picture meanwhile, as MPC-HC does with nothing set for the end
    pMainFrame->m_fEndOfStream = true;
    pMainFrame->m_OSD.EnableShowMessage(false);
    pMainFrame->SendMessage(WM_COMMAND, ID_PLAY_PAUSE);
    pMainFrame->m_OSD.EnableShowMessage();
    return true;
}

bool CTvMenu::OnSkipToNext(CMainFrame* pMainFrame)
{
    if (!NextAvailable(pMainFrame, false)) {
        if (pMainFrame && pMainFrame->GetLoadState() == MLS::LOADED && pMainFrame->m_wndPlaylistBar.GetCount() <= 1 &&
                CTvMediaServer::Instance().NextPending()) { // instead of starting this one again
            CTvMediaServer::Instance().AskNextNow();
            m_nNextWantedUntil = GetTickCount64() + 20000;
            return true;
        }
        return false;
    }
    PlayNext(pMainFrame, false); // the server decides from the position whether this one counts as watched
    return true;
}

void CTvMenu::PlayNext(CMainFrame* pMainFrame, bool finished)
{
    const CTvMediaServer::Next next = m_next;
    if (!next.valid || !pMainFrame) {
        return;
    }
    if (finished) {
        CTvMediaServer::Instance().MarkFinished();
    }
    m_nextState = NextState::Dismissed; // nothing more to ask for this file
    Close();
    CStringW label = next.series; // its name in the playlist (and the window title, if MPC-HC shows titles there)
    for (const CStringW& part : { next.number, next.title }) {
        if (!part.IsEmpty()) {
            label += label.IsEmpty() ? part : L" - " + part;
        }
    }
    CTvMediaServer::Instance().StartsNext(next.url);
    CTvTracks::KeepFor(pMainFrame, CTvMode::IsOn(TvOpt::NextTracks) ? next.url : CStringW());
    std::list<CString> files;
    files.push_back(CString(next.url));
    pMainFrame->m_wndPlaylistBar.Open(files, false, nullptr, CString(label));
    pMainFrame->PostMessage(WM_MPC_OPENCURPLAYLIST, 0, 0);
}

void CTvMenu::RefuseNext()
{
    m_rtNextRefused = m_nextState == NextState::Ended ? m_pMainFrame->GetDur() : m_pMainFrame->GetPos();
    m_nextState = NextState::Dismissed;
}

void CTvMenu::DismissNext()
{
    const bool ended = m_nextState == NextState::Ended;
    RefuseNext();
    Close();
    if (ended) {
        m_pMainFrame->DoAfterPlaybackEvent(); // what would have happened at the end
    }
}

bool CTvMenu::HandleNextKey(UINT vk, bool isRepeat)
{
    switch (vk) {
        case VK_RETURN:
            // an OK meant for the film, pressed just as the card came up, doesn't count
            if (!isRepeat && GetTickCount64() - m_nNextShownAt > 500) {
                if (m_nNextFocus == 0) {
                    PlayNext(m_pMainFrame, true);
                } else {
                    DismissNext();
                }
            }
            return true;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                DismissNext();
            }
            return true;
        case VK_LEFT:
        case VK_RIGHT:
            m_nNextFocus = vk == VK_LEFT ? 0 : 1;
            Render();
            return true;
        case VK_UP:
        case VK_DOWN:
            if (!isRepeat && m_nextState != NextState::Ended) {
                // the bar, on the seek line right below the card; Down goes on to the button nearest to where it was
                const int x = (m_hitNext[m_nNextFocus].left + m_hitNext[m_nNextFocus].right) / 2;
                ShowPage(Page::Bar, 0);
                m_nBarRow = 0;
                m_barButton = BarButton::PlayPause;
                int nearest = INT_MAX;
                for (const auto& b : m_hitButtons) {
                    if (abs(b.center.x - x) < nearest) {
                        nearest = abs(b.center.x - x);
                        m_barButton = b.id;
                    }
                }
                m_buttonFade.valid = false;
                Render();
            }
            return true;
        default:
            return false;
    }
}

void CTvMenu::RenderNext()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };
    m_nNextDrawn = NextSecondsLeft();
    SIZE box = {};
    RECT buttons[2];
    HBITMAP hbm = DrawNext(outW, outH, m_nNextFocus, std::clamp(m_fFade, 0.0f, 1.0f), box, buttons);
    if (!hbm) {
        return;
    }
    const int unit = std::max(12, static_cast<int>(outH / 22.0f * 0.55f * Scale(TvOpt::MenuTextPct)));
    const int boxX = outW - box.cx - std::max(unit / 2 * 2, outW / 24);
    const int boxY = outH - box.cy - outH * 8 / 100;
    m_elemRect = { boxX, boxY, boxX + box.cx, boxY + box.cy };
    for (int i = 0; i < 2; i++) {
        m_hitNext[i] = buttons[i];
        OffsetRect(&m_hitNext[i], boxX, boxY);
    }
    m_hitButtons.clear();
    m_hitRowsVisible = 0;
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_pOsd->OsdSetBitmap(kOsdName, hbm, nullptr, 0, boxX, boxY + std::min(unit, SlideOffset(outH * 2 / 100)), false, kZOrder, 0,
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
    m_hbmMenu = hbm;
    m_shown[ElemMenu].valid = false; // drawn the older way (no kept drawing)
}

bool CTvMenu::NextOverBar()
{
    CMainFrame* pMF = m_pMainFrame;
    // also while the bar fades out: the pop-up proper takes over then
    if (!pMF || !CTvMode::IsOn(TvOpt::NextPopup) || !CTvMode::IsOn(TvOpt::NextOverBar) || m_nextState != NextState::None ||
        m_page != Page::Bar || m_bBarEdit || !(m_bOpen || m_fFade > 0.0f) || !m_pOsd || pMF->GetLoadState() != MLS::LOADED) {
        return false;
    }
    const REFERENCE_TIME dur = pMF->GetDur(), from = NextFrom(pMF);
    return dur > 0 && from >= dur / 3 && pMF->GetPos() >= std::max(from, m_rtNextNotBefore) && NextAvailable(pMF, true);
}

void CTvMenu::UpdateNextOverBar()
{
    const bool show = NextOverBar();
    if (!show && !m_bNextBar && !m_hbmNextBar) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (show != m_bNextBar) {
        m_bNextBar = show;
        m_nNextBarAt = now;
        m_nNextBarHover = -1;
        GetCursorPos(&m_ptNextMouse);
        if (show && !m_nNextOfferedAt) {
            m_nNextOfferedAt = now;
        }
        if (!m_nNextBarTimer) {
            m_nNextBarTimer = SetTimer(nullptr, 0, 16, OnNextBarTimer);
        }
    }
    const float ms = (show ? 120.0f : 160.0f) * CTvMode::AnimScale(); // as the menus
    const float step = ms <= 0.0f ? 1.0f : (now - m_nNextBarAt + 1) / ms;
    m_nNextBarAt = now;
    const float fade = std::clamp(m_fNextBar + (show ? step : -step), 0.0f, 1.0f);
    if (!show && fade <= 0.0f) {
        EndNextOverBar();
        return;
    }
    if (show && fade >= 1.0f && m_nNextBarTimer) {
        KillTimer(nullptr, m_nNextBarTimer); // the ticks are enough for the seconds
        m_nNextBarTimer = 0;
    }
    if (!m_pOsd) {
        EndNextOverBar();
        return;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    const int left = show ? NextSecondsLeft() : m_nNextBarLeft;
    if (m_hbmNextBar && fade == m_fNextBar && left == m_nNextBarLeft && m_nNextBarHover == m_nNextBarHoverDrawn && outW == m_nextBarOut.cx && outH == m_nextBarOut.cy) {
        return;
    }
    m_fNextBar = fade;
    m_nNextBarLeft = left;
    m_nNextBarHoverDrawn = m_nNextBarHover;
    m_nextBarOut = { outW, outH };
    kFocusColor = CTvMode::Accent();
    kPanelColor = CTvMode::Background();
    g_fontFace = CTvMode::Font();
    const int drawn = m_nNextDrawn;
    m_nNextDrawn = left;
    SIZE box = {};
    RECT buttons[2];
    HBITMAP hbm = DrawNext(outW, outH, m_nNextBarHover, fade, box, buttons);
    m_nNextDrawn = drawn;
    if (!hbm) {
        return;
    }
    const int x = outW - box.cx - std::max(16, outW / 24), y = std::max(0, static_cast<int>(outH - BarHeightAt(outH) - outH * 2 / 100 - box.cy));
    m_rcNextBar = { x, y, x + box.cx, y + box.cy };
    if (m_page == Page::Bar) {
        for (int i = 0; i < 2; i++) {
            m_hitNext[i] = buttons[i];
            OffsetRect(&m_hitNext[i], x, y);
        }
    }
    m_pOsd->OsdSetBitmap(kNextBarOsdName, hbm, nullptr, 0, x, y, false, kZOrder - 3, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmNextBar) {
        DeleteObject(m_hbmNextBar);
    }
    m_hbmNextBar = hbm;
}

bool CTvMenu::OnThumbPage() const
{
    return (m_page == Page::OptionsSection || (m_page == Page::Choices && m_choicePage == Page::OptionsSection)) && m_nSection == static_cast<int>(kThumbSection);
}

bool CTvMenu::ThumbPageHasRoom() const
{
    const int outW = m_outRect.right - m_outRect.left, outH = m_outRect.bottom - m_outRect.top;
    const int h = outW * CTvMode::Get(TvOpt::SeekThumbSize) / 100 * 9 / 16; // (about: most films are wider)
    return !CTvMode::IsOn(TvOpt::SeekThumb) || outH - BarHeightAt(outH) - outH / 90 - h > m_elemRect.bottom;
}

// The picture at the seek target: asked for as the target moves, drawn when it has come (the last one stays until then)
void CTvMenu::UpdateThumb()
{
    CMainFrame* pMF = m_pMainFrame;
    const bool live = OnThumbPage(), bar = m_page == Page::Bar || live || SeekOnly();
    const bool can = m_bOpen && m_pOsd && pMF && (bar || m_page == Page::MiniSeek) && !m_bBarEdit && CTvMode::IsOn(TvOpt::SeekThumb) &&
                     pMF->GetLoadState() == MLS::LOADED && pMF->GetPlaybackMode() == PM_FILE && !pMF->m_fAudioOnly && pMF->GetDur() > 0;
    if (!live) {
        m_rtThumbLive = -1;
    } else if (can && m_rtThumbLive < 0) {
        m_rtThumbLive = pMF->GetPos(); // the picture stays the same one while its options are changed
    }
    const REFERENCE_TIME at = !can ? -1 : live ? m_rtThumbLive : m_rtPreview >= 0 ? m_rtPreview : bar ? m_rtHover : -1;
    const ULONGLONG now = GetTickCount64();
    const RECT outNow = can ? GetOutputRect(m_pOsd) : RECT {};
    if (can && (at >= 0 ? at != m_rtThumb || outNow.right - outNow.left != m_nThumbOutW : !m_bThumbWarm)) {
        const RECT& out = outNow;
        m_nThumbOutW = out.right - out.left;
        const CStringW path = pMF->lastOpenFile;
        m_bThumbWarm = true; // the bar came up: the file is opened now, so that the first picture is there at once
        const CTvThumbs::Effort effort = { CTvMode::Get(TvOpt::SeekThumbSmooth), CTvMode::Get(TvOpt::SeekThumbGpu) != 0 };
        if (CTvThumbs::CanShow(path) && (at >= 0 || !effort.gpu)) { // (the graphics card: nothing before a picture is really wanted)
            m_rtThumb = at;
            CTvThumbs::Display display;
            if (CComQIPtr<IMadVRInfo> info = m_pMadVr) {
                display.pq = SUCCEEDED(info->GetBool("hdrOutput", &display.pq)) && display.pq;
            }
            display.madVr = m_pMadVr;
            display.gamut = MadVrSdrGamut();
            CTvThumbs::Instance().Want(path, at >= 0 ? at : pMF->GetPos(), (out.right - out.left) * (live ? 30 : CTvMode::Get(TvOpt::SeekThumbSize)) / 100, // (live: the largest, drawn smaller)
                                       (360 + pMF->m_geometry.m_iDefRotation) % 360, display, effort);
        }
    }
    if (at < 0) {
        m_rtThumb = -1;
    }
    std::shared_ptr<const CTvThumbs::Picture> picture = m_rtThumb >= 0 ? CTvThumbs::Instance().Get(at) : nullptr;
    const bool show = picture != nullptr;
    if (!show) {
        m_rcThumb = {};
    }
    if (!show && !m_hbmThumb) {
        m_nThumbAt = now;
        return;
    }
    const float ms = (show ? 120.0f : 160.0f) * CTvMode::AnimScale(); // as the menus
    const float step = ms <= 0.0f ? 1.0f : std::min<ULONGLONG>(now - m_nThumbAt, 100) / ms;
    m_nThumbAt = now;
    m_fThumb = std::clamp(m_fThumb + (show ? step : -step), 0.0f, m_bOpen ? 1.0f : std::max(0.0f, m_fFade)); // closing: not longer than the menu
    if ((!show && m_fThumb <= 0.0f) || !m_pOsd) {
        EndThumb();
        return;
    }
    if (show) {
        const RECT out = GetOutputRect(m_pOsd);
        const int outW = out.right - out.left, outH = out.bottom - out.top;
        const int gap = outH / 90; // the room to the bar or the time box
        const int w = !live ? picture->w : std::max(8, outW * CTvMode::Get(TvOpt::SeekThumbSize) / 100);
        const int h = !live ? picture->h : std::max(8, MulDiv(w, picture->h, picture->w)), margin = std::max(gap, outW / 40);
        const int centre = live ? outW / 2 : bar ? m_nThumbX : (m_elemRect.left + m_elemRect.right) / 2;
        m_thumbSize = { w, h };
        m_ptThumb.x = std::clamp(centre - w / 2, margin, std::max(margin, outW - margin - w));
        // (its own page without room above the bar, with that moved up: at the bottom, and no bar)
        m_ptThumb.y = (!live ? m_elemRect.top : ThumbPageHasRoom() ? outH - BarHeightAt(outH) : outH - gap) - gap - h;
        if (m_ptThumb.y < 0) { // a time box at the top: below it
            m_ptThumb.y = bar ? 0 : m_elemRect.bottom + gap;
        }
        if (bar && m_bNextBar && m_ptThumb.x + w + gap > m_rcNextBar.left && m_ptThumb.y + h > m_rcNextBar.top) {
            m_ptThumb.x = std::max(margin, static_cast<int>(m_rcNextBar.left) - gap - w); // beside the next episode card (the mouse can use its buttons)
        }
        m_rcThumb = { m_ptThumb.x, m_ptThumb.y, m_ptThumb.x + w, m_ptThumb.y + h }; // (the pause card makes room itself)
    }
    const int opacity = CTvMode::Get(TvOpt::SeekThumbOpacity);
    const bool redraw = !m_hbmThumb || m_fThumb != m_fThumbDrawn || opacity != m_nThumbOpacity ||
                        (show && (picture != m_thumb || m_thumbSize.cx != m_thumbDrawn.cx || m_thumbSize.cy != m_thumbDrawn.cy));
    if (!redraw && m_ptThumb.x == m_ptThumbShown.x && m_ptThumb.y == m_ptThumbShown.y) {
        return;
    }
    HBITMAP old = nullptr;
    if (redraw) {
        if (show) {
            m_thumb = std::move(picture);
        }
        CDibCanvas canvas(m_thumbSize.cx, m_thumbSize.cy);
        if (!canvas.IsValid()) {
            return;
        }
        if (m_thumbSize.cx == m_thumb->w && m_thumbSize.cy == m_thumb->h) {
            memcpy(canvas.Bits(), m_thumb->px.data(), m_thumb->px.size() * sizeof(DWORD));
        } else {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = m_thumb->w;
            bi.bmiHeader.biHeight = -m_thumb->h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            SetStretchBltMode(canvas.DC(), HALFTONE);
            SetBrushOrgEx(canvas.DC(), 0, 0, nullptr);
            StretchDIBits(canvas.DC(), 0, 0, m_thumbSize.cx, m_thumbSize.cy, 0, 0, m_thumb->w, m_thumb->h, m_thumb->px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        }
        // the corners of the info and pause card (DrawCard)
        const int radius = std::max(12, static_cast<int>(m_lastOutput.cy / 22.0f * 0.55f * Scale(TvOpt::MenuTextPct))) / 2;
        canvas.ApplyRoundedAlpha(radius, static_cast<BYTE>(255 * m_fThumb * opacity / 100 + 0.5f));
        old = m_hbmThumb;
        m_hbmThumb = canvas.Detach();
        m_fThumbDrawn = m_fThumb;
        m_nThumbOpacity = opacity;
        m_thumbDrawn = m_thumbSize;
    }
    m_ptThumbShown = m_ptThumb;
    const CComPtr<IMadVROsdServices> osd = ThumbOsd(m_thumb->pq);
    if (m_pThumbOsd && m_pThumbOsd != osd) {
        m_pThumbOsd->OsdSetBitmap(kThumbOsdName, nullptr);
    }
    m_pThumbOsd = osd;
    osd->OsdSetBitmap(kThumbOsdName, m_hbmThumb, nullptr, 0, m_ptThumb.x, m_ptThumb.y, false, kZOrder - 4, 0, // under the cards: they move off it
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (old) {
        DeleteObject(old);
    }
}

CComPtr<IMadVROsdServices> CTvMenu::ThumbOsd(bool hdrSignal)
{
    if (!hdrSignal || !m_pMadVr) {
        return m_pOsd;
    }
    if (m_fShape == 1.0 && !m_bShapeArea) {
        return m_pMadVr;
    }
    if (!m_pThumbShapeOsd || m_pThumbShapeOsd->Target() != m_pMadVr) { // as ChooseOverlay does for the menus
        m_pThumbShapeOsd.Attach(new CTvShapeOsd(m_pMadVr, m_fShape, true));
    }
    m_pThumbShapeOsd->SetFactor(m_fShape);
    return CComPtr<IMadVROsdServices>(m_pThumbShapeOsd.p);
}

bool CTvMenu::ThumbMeetsCard() const
{
    RECT card = m_rcStartInfo, both;
    InflateRect(&card, m_nStartInfoPad, m_nStartInfoPad);
    return !IsRectEmpty(&m_rcStartInfo) && !IsRectEmpty(&m_rcThumb) && IntersectRect(&both, &card, &m_rcThumb);
}

void CTvMenu::EndThumb()
{
    if (m_hbmThumb) {
        if (m_pThumbOsd) {
            m_pThumbOsd->OsdSetBitmap(kThumbOsdName, nullptr);
        }
        DeleteObject(m_hbmThumb);
        m_hbmThumb = nullptr;
    }
    m_thumb.reset();
    m_pThumbOsd.Release();
    m_rcThumb = {};
    m_fThumb = 0.0f;
    m_fThumbDrawn = -1.0f;
    m_rtThumb = -1;
}

void CTvMenu::EndNextOverBar()
{
    if (m_nNextBarTimer) {
        KillTimer(nullptr, m_nNextBarTimer);
        m_nNextBarTimer = 0;
    }
    if (m_hbmNextBar) {
        if (m_pRawOsd) {
            m_pRawOsd->OsdSetBitmap(kNextBarOsdName, nullptr);
        }
        DeleteObject(m_hbmNextBar);
        m_hbmNextBar = nullptr;
    }
    m_bNextBar = false;
    m_fNextBar = 0.0f;
    m_nNextBarLeft = m_nNextBarHover = m_nNextBarHoverDrawn = -1;
    m_nextBarOut = {};
    m_rcNextBar = {};
}

HBITMAP CTvMenu::DrawNext(int outW, int outH, int focus, float fade, SIZE& size, RECT (&rButton)[2])
{
    CStringW title = m_next.number;
    if (!m_next.title.IsEmpty()) {
        title += title.IsEmpty() ? m_next.title : CStringW(L"   ") + kMidDot + L"   " + m_next.title;
    }
    CStringW startsIn;
    if (m_nNextDrawn >= 0) {
        startsIn.Format(TvFmt(L"Starts in %s"), FormatTime(m_nNextDrawn * kSecond).GetString());
    }
    const LPCWSTR names[2] = { L"Play now", L"Not now" };

    // Sized like the pause screen's card
    const int unit = std::max(12, static_cast<int>(outH / 22.0f * 0.55f * Scale(TvOpt::MenuTextPct)));
    const int pad = unit / 2;
    HFONT fontLabel = MakeFont(unit * 55 / 100, FW_SEMIBOLD);
    HFONT fontTitle = MakeFont(unit * 11 / 10, FW_NORMAL);
    HFONT fontSmall = MakeFont(unit * 65 / 100, FW_NORMAL);
    HFONT fontButton = MakeFont(unit * 70 / 100, FW_NORMAL);
    int titleW = 0, seriesW = 0, headW = 0, buttonW = 0;
    {
        HDC hdcScreen = GetDC(nullptr);
        for (LPCWSTR name : names) {
            buttonW = std::max(buttonW, TextWidth(hdcScreen, fontButton, name));
        }
        headW = TextWidth(hdcScreen, fontLabel, L"NEXT EPISODE") + unit * 2;
        const RawText raw(true); // the server's titles, and texts already in the interface language
        titleW = TextWidth(hdcScreen, fontTitle, title);
        seriesW = TextWidth(hdcScreen, fontSmall, m_next.series);
        // the heading and the countdown share a line
        headW += m_nNextDrawn < 0 ? 0 : TextWidth(hdcScreen, fontSmall, startsIn) + unit;
        SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
        ReleaseDC(nullptr, hdcScreen);
    }
    buttonW += unit * 2;
    const int side = pad * 5 / 2, gap = pad;
    const int maxW = outW * 45 / 100;
    const int boxW = std::max(std::min(std::max({ titleW, seriesW, outW * 24 / 100 }) + side * 2, maxW),
                              std::min(std::max(buttonW * 2 + gap, headW) + side * 2, outW - pad * 4));
    const int headH = unit * 9 / 10, titleH = unit * 3 / 2, seriesH = m_next.series.IsEmpty() ? 0 : unit, buttonH = unit * 3 / 2;
    const int boxH = pad * 2 + headH + titleH + seriesH + pad + buttonH + pad * 2;

    CDibCanvas canvas(boxW, boxH);
    if (!canvas.IsValid()) {
        return nullptr;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    const RECT all = { 0, 0, boxW, boxH };
    FillSolid(hdc, all, kPanelColor);
    const int x0 = side, x1 = boxW - side;
    const int buttonsY = boxH - pad * 2 - buttonH;
    for (int i = 0; i < 2; i++) { // shapes first: GDI text goes on top
        const int left = x0 + i * (buttonW + gap);
        rButton[i] = { left, buttonsY, left + buttonW, buttonsY + buttonH };
        const float l = static_cast<float>(left), t = static_cast<float>(buttonsY), r = l + buttonW, b = t + buttonH;
        canvas.FillRoundPolyAA({ { l, t }, { r, t }, { r, b }, { l, b } }, buttonH / 5.0f, i == focus ? kFocusColor : Mix(kPanelColor, kTextColor, 0.14f));
    }
    int y = pad * 2;
    const RECT rHead = { x0, y, x1, y + headH };
    DrawLine(hdc, fontLabel, kFocusColor, L"NEXT EPISODE", rHead, DT_LEFT);
    for (int i = 0; i < 2; i++) {
        DrawLine(hdc, fontButton, kTextColor, names[i], rButton[i], DT_CENTER);
    }
    {
        const RawText raw(true);
        DrawLine(hdc, fontSmall, kDimTextColor, startsIn, rHead, DT_RIGHT);
        y += headH;
        DrawLine(hdc, fontTitle, kTextColor, title, { x0, y, x1, y + titleH }, DT_LEFT);
        y += titleH;
        if (seriesH > 0) {
            DrawLine(hdc, fontSmall, kDimTextColor, m_next.series, { x0, y, x1, y + seriesH }, DT_LEFT);
        }
    }

    canvas.ApplyRoundedAlpha(pad, static_cast<BYTE>(kPanelAlpha * fade + 0.5f), static_cast<BYTE>(255 * fade + 0.5f));
    size = { boxW, boxH };
    return canvas.Detach();
}
bool CTvMenu::SeekOnly() const
{
    return m_page == Page::MiniSeek && CTvMode::Get(TvOpt::ShowOnSeek) == 3;
}

void CTvMenu::RenderMiniSeek()
{
    if (SeekOnly()) {
        RenderBar();
        return;
    }
    CMainFrame* pMF = m_pMainFrame;
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left;
    const int outH = m_outRect.bottom - m_outRect.top;
    m_lastOutput = { outW, outH };

    const REFERENCE_TIME pos = pMF->GetPos();
    const REFERENCE_TIME target = (m_rtPreview >= 0) ? m_rtPreview
                                  : (m_rtInstantTarget >= 0 && GetTickCount64() - m_nInstantAt < 1500) ? m_rtInstantTarget : pos;
    SIZE box = {};
    int unit = 0;
    HBITMAP hbm = DrawSeekCard(outH, target, target - pos, std::clamp(m_fFade, 0.0f, 1.0f), box, unit);
    if (!hbm) {
        return;
    }
    const POINT at = CardAt(TvCard::Seek, outW, outH, box, unit);
    const bool bottom = CardPlace::From(CTvMode::Get(TvOpt::SeekCardPlace)).bottom;
    m_elemRect = { at.x, at.y, at.x + box.cx, at.y + box.cy };
    m_hitButtons.clear();
    m_hitRowsVisible = 0;
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_pOsd->OsdSetBitmap(kOsdName, hbm, nullptr, 0, at.x, at.y + (bottom ? std::min(unit, SlideOffset(outH * 2 / 100)) : 0), false, kZOrder, 0,
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
    m_hbmMenu = hbm;
    m_shown[ElemMenu].valid = false; // drawn the older way (no kept drawing)
}

// A small rounded box: "1:02:30 / 2:03:57   +0:30" and a thin progress line.
HBITMAP CTvMenu::DrawSeekCard(int outH, REFERENCE_TIME target, REFERENCE_TIME delta, float fade, SIZE& size, int& unit)
{
    const REFERENCE_TIME dur = m_pMainFrame->GetDur();
    // Follows "Menu size" (120 % = the original size of this box).
    unit = std::max(12, static_cast<int>(outH / 22.0f * Scale(TvOpt::MenuTextPct) * 100.0f / 120.0f));
    const int pad = unit / 2;
    HFONT fontTime = MakeFont(unit * 7 / 10, FW_SEMIBOLD);
    HFONT fontDelta = MakeFont(unit * 6 / 10, FW_NORMAL);

    CStringW timeText = FormatTime(target);
    if (dur > 0) {
        timeText += L" / " + FormatTime(dur);
    }
    CStringW deltaText;
    deltaText.Format(L"%s%s", delta < 0 ? L"-" : L"+", FormatTime(delta < 0 ? -delta : delta).GetString());

    // Measure with a screen DC, then size the box.
    int timeW = 0, deltaW = 0;
    {
        HDC hdcScreen = GetDC(nullptr);
        timeW = TextWidth(hdcScreen, fontTime, timeText);
        deltaW = TextWidth(hdcScreen, fontDelta, deltaText);
        SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
        ReleaseDC(nullptr, hdcScreen);
    }
    const int boxW = pad * 3 + timeW + unit + deltaW;
    const int boxH = unit * 2;

    CDibCanvas canvas(boxW, boxH);
    if (!canvas.IsValid()) {
        ReleaseFont(fontTime);
        ReleaseFont(fontDelta);
        return nullptr;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    RECT all = { 0, 0, boxW, boxH };
    FillSolid(hdc, all, kPanelColor);

    const int textCy = boxH * 42 / 100;
    RECT rTime = { pad * 3 / 2, textCy - unit / 2, pad * 3 / 2 + timeW, textCy + unit / 2 };
    DrawLine(hdc, fontTime, kTextColor, timeText, rTime, DT_LEFT);
    RECT rDelta = { boxW - pad * 3 / 2 - deltaW, textCy - unit / 2, boxW - pad * 3 / 2, textCy + unit / 2 };
    DrawLine(hdc, fontDelta, kFocusDimTextColor, deltaText, rDelta, DT_RIGHT);

    if (dur > 0) {
        const int lineY = boxH - pad - unit / 10;
        const int x0 = pad * 3 / 2, x1 = boxW - pad * 3 / 2;
        RECT rTrack = { x0, lineY, x1, lineY + std::max(2, unit / 10) };
        FillSolid(hdc, rTrack, kTrackColor);
        RECT rFill = rTrack;
        rFill.right = x0 + static_cast<int>((x1 - x0) * (static_cast<double>(std::clamp<REFERENCE_TIME>(target, 0, dur)) / dur));
        FillSolid(hdc, rFill, kFocusColor);
    }

    ReleaseFont(fontTime);
    ReleaseFont(fontDelta);

    canvas.ApplyRoundedAlpha(pad, static_cast<BYTE>(kPanelAlpha * fade + 0.5f), static_cast<BYTE>(255 * fade + 0.5f));
    size = { boxW, boxH };
    return canvas.Detach();
}

// ---------------------------------------------------------------------------
// Helpers

// Info: one panel with Video / Audio / Scopes tabs (OK steps through them, or click a tab; Scopes only
// with madVR); the way back stays the same
void CTvMenu::SwitchInfoKind()
{
    const int cur = m_page == Page::AudioInfo ? 1 : m_page == Page::Scopes ? 2 : 0;
    ShowInfoTab((cur + 1) % InfoTabCount());
}

// Settings > Backup and restore: the parts on as last chosen (first time: all but MPC-HC's history), and
// which of them there is anything of to back up
void CTvMenu::OpenBackupPage()
{
    if (!m_bBackupInit) {
        for (int part = 0; part < CTvBackup::PartCount; part++) {
            m_backupSel[part] = CTvBackup::PartDefault(part);
        }
        m_bBackupInit = true;
    }
    for (int part = 0; part < CTvBackup::PartCount; part++) {
        m_backupAvail[part] = CTvBackup::Available(part, m_pMadVr);
    }
    m_strBackupMsg.Empty();
    m_bBackupNeedRestart = CTvBackup::HasPending();
    if (m_bBackupNeedRestart) {
        m_strBackupMsg = L"A restore is waiting for the player to restart";
    }
    OpenChild(Page::Backup, 0);
}

// Back up selected items: into the backups folder, or where the file window says
void CTvMenu::BackupExport()
{
    CStringW path;
    if (CTvMode::IsOn(TvOpt::BackupAsk)) {
        CFileDialog dlg(FALSE, L"mpctv", CTvBackup::NewFileName(), OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY,
                        L"MPC-HC TV backups (*.mpctv)|*.mpctv|All files (*.*)|*.*||", m_pMainFrame);
        const CStringW folder = CTvBackup::DefaultFolder();
        SHCreateDirectoryExW(nullptr, folder, nullptr);
        dlg.m_ofn.lpstrInitialDir = folder;
        if (dlg.DoModal() != IDOK) {
            Render();
            return;
        }
        path = dlg.GetPathName();
    } else {
        path = CTvBackup::DefaultFolder() + L"\\" + CTvBackup::NewFileName();
    }
    bool parts[CTvBackup::PartCount];
    for (int part = 0; part < CTvBackup::PartCount; part++) {
        parts[part] = m_backupSel[part] && m_backupAvail[part];
    }
    CStringW result;
    const bool ok = CTvBackup::Export(path, parts, m_pMadVr, result);
    // the outcome on the Back up row itself (where the focus is) for a few seconds: when, to the second, and
    // which backup of this run it was; the full result ("Saved 6 parts ... to <file>") as its help line
    SYSTEMTIME st;
    GetLocalTime(&st);
    if (ok) {
        m_nBackupsThisRun++;
        m_strBackupDone.Format(TvFmt(L"Backed up at %s"), ClockTime(st, true).GetString());
        if (m_nBackupsThisRun > 1) {
            m_strBackupDone.AppendFormat(L"  \x00B7  #%d", m_nBackupsThisRun);
        }
    } else {
        m_strBackupDone = L"Not backed up";
    }
    m_strBackupDoneHelp = result;
    m_nBackupDoneAt = GetTickCount64();
    const int keep = m_nFocus;
    BuildRows();
    m_nFocus = std::clamp(keep, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    m_rowFade.valid = false;
    Render();
}

// "Backed up at ...": in, 5 s on screen, out (the fades follow the Animations option; Off = no fade)
float CTvMenu::BackupDoneAlpha(ULONGLONG now) const
{
    constexpr float kShowMs = 5000.0f;
    if (m_nBackupDoneAt == 0) {
        return 0.0f;
    }
    const float t = static_cast<float>(now - m_nBackupDoneAt);
    if (t >= kShowMs) {
        return 0.0f;
    }
    const float scale = CTvMode::AnimScale();
    const float in = scale > 0.0f ? std::min(1.0f, t / (250.0f * scale)) : 1.0f;
    const float out = scale > 0.0f ? std::min(1.0f, (kShowMs - t) / (700.0f * scale)) : 1.0f;
    const float a = std::clamp(std::min(in, out), 0.0f, 1.0f);
    return a * a * (3.0f - 2.0f * a); // smooth start and end
}

// Restore: the backups in the folder (newest first), or a file window
void CTvMenu::BackupOpenRestoreList()
{
    if (CTvMode::IsOn(TvOpt::BackupAsk)) {
        CFileDialog dlg(TRUE, L"mpctv", nullptr, OFN_FILEMUSTEXIST | OFN_HIDEREADONLY,
                        L"MPC-HC TV backups (*.mpctv)|*.mpctv|All files (*.*)|*.*||", m_pMainFrame);
        const CStringW folder = CTvBackup::DefaultFolder();
        dlg.m_ofn.lpstrInitialDir = folder;
        if (dlg.DoModal() == IDOK) {
            m_backupRestoreParent = Page::Backup;
            BackupOpenFile(dlg.GetPathName());
        } else {
            Render();
        }
        return;
    }
    m_backupList = CTvBackup::List(CTvBackup::DefaultFolder());
    OpenChild(Page::BackupFiles, 0);
}

// One backup: what's in it, its parts on (all it has but MPC-HC's history)
void CTvMenu::BackupOpenFile(const CStringW& path)
{
    m_backupInfo = CTvBackup::ReadInfo(path);
    if (!m_backupInfo.valid) {
        m_strBackupMsg.Format(TvFmt(L"Not an MPC-HC TV backup: %s"), m_backupInfo.name.GetString());
        BuildRows();
        Render();
        return;
    }
    if (m_page == Page::BackupFiles) {
        m_backupRestoreParent = Page::BackupFiles;
    }
    for (int part = 0; part < CTvBackup::PartCount; part++) {
        m_restoreSel[part] = m_backupInfo.has[part] && CTvBackup::PartDefault(part);
    }
    m_bBackupKeepDevices = m_backupInfo.otherPc; // from another PC: keep this one's devices unless switched off
    m_strBackupMsg.Empty();
    m_bBackupNeedRestart = false;
    OpenChild(Page::BackupRestore, 0);
}

// Restore selected items (the first OK asks, the second restores): madVR at once, the rest when
// the player restarts
void CTvMenu::BackupRestore()
{
    if (!m_bResetArmed) {
        m_bResetArmed = true;
        BuildRows();
        Render();
        return;
    }
    m_bResetArmed = false;
    bool parts[CTvBackup::PartCount];
    for (int part = 0; part < CTvBackup::PartCount; part++) {
        parts[part] = m_restoreSel[part] && m_backupInfo.has[part];
    }
    bool needRestart = false;
    CTvBackup::Import(m_backupInfo.path, parts, m_backupInfo.otherPc && m_bBackupKeepDevices, m_pMadVr, needRestart, m_strBackupMsg);
    m_bBackupNeedRestart = needRestart || CTvBackup::HasPending();
    const int keep = m_nFocus;
    BuildRows();
    // the result is right above the Restore row now; the focus goes to "Restart the player now" when it's
    // needed (the result line itself isn't a stop), else stays on Restore
    m_nFocus = std::clamp(keep, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    for (int i = 0; i < static_cast<int>(m_rows.size()); i++) {
        if (m_rows[i].kind == RowKind::RestartPlayer || (!m_bBackupNeedRestart && m_rows[i].kind == RowKind::BackupRestoreNow)) {
            m_nFocus = i;
            break;
        }
    }
    m_rowFade.valid = false;
    if (!m_rows.empty()) {
        // in view: the focused row and the result line above it
        const int line = m_rows[m_nFocus].line;
        const int top = (m_nFocus > 0 && m_rows[m_nFocus - 1].kind == RowKind::Info) ? m_rows[m_nFocus - 1].line : line;
        if (top < m_nScroll) {
            m_nScroll = top;
        } else if (line >= m_nScroll + MaxRows()) {
            m_nScroll = line - MaxRows() + 1;
        }
        m_nScroll = std::clamp(m_nScroll, 0, std::max(0, LineCount() - MaxRows()));
    }
    Render();
}

// Quit page > Restart player: start the player again with the current file at the current place (and
// fullscreen if it is now), then exit this one. The new one is started 2 s later by a hidden cmd, so this
// one has let go of the web interface port and the single-instance check by then.
void CTvMenu::RestartPlayer()
{
    CMainFrame* pMF = m_pMainFrame;
    if (!pMF) {
        return;
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    CStringW args;
    // the file goes through cmd inside quotes: a quote character in it would end them early and let the
    // rest run as a command, so a web address gets it encoded (%22) and a name that can't be made safe
    // is left out (the player then just starts again)
    const CStringW file = CTvPrivacy::ForQuotedCommandLine(CStringW(pMF->lastOpenFile));
    if (pMF->GetLoadState() == MLS::LOADED && !file.IsEmpty()) {
        const REFERENCE_TIME pos = pMF->m_wndSeekBar.HasDuration() ? pMF->m_wndSeekBar.GetPos() : 0;
        args.Format(L"\"%s\" /start %lld", file.GetString(), pos / 10000);
    }
    if (pMF->IsFullScreenMode()) {
        args += L" /fullscreen";
    }
    // The player and its arguments reach cmd through an environment variable: cmd expands it once and
    // doesn't look into the result again, so a % in a file name or web address stays as it is (and an &
    // stays inside its quotes).
    CStringW start;
    start.Format(L"\"%s\" %s", exe, args.GetString());
    SetEnvironmentVariableW(L"MPCHC_TV_RESTART", start); // inherited by cmd; this player exits right after
    CStringW cmd = L"cmd.exe /d /c ping -n 3 127.0.0.1 >nul & start \"\" %MPCHC_TV_RESTART%";
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd.GetBuffer(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    cmd.ReleaseBuffer();
    SetEnvironmentVariableW(L"MPCHC_TV_RESTART", nullptr);
    CTvUpdate::Instance().SetOnExit(false); // the player is right back: not now
    ForceClose();
    pMF->PostMessage(WM_COMMAND, ID_FILE_EXIT);
}

void CTvMenu::ShowInfoTab(int tab)
{
    const Page parent = m_parent;
    ShowPage(tab == 1 ? Page::AudioInfo : (TV_SCOPES && tab == 2 && m_pMadVr) ? Page::Scopes : Page::VideoInfo, 0);
    m_parent = parent;
}

int CTvMenu::MadVrDisplayNits()
{
    const auto& defs = MadVrDefs();
    if (m_strMadVrDevice.IsEmpty() && m_pMadVr) {
        m_strMadVrDevice = MadVrActiveDevice(&m_strMadVrDeviceName);
        m_strMadVrDeviceActive = m_strMadVrDevice;
    }
    for (int i = 0; i < static_cast<int>(defs.size()); i++) {
        if (defs[i].kind != MvKind::Heading && defs[i].id && wcscmp(defs[i].id, L"hdr\\hdrNits") == 0) {
            CStringW v;
            return MadVrGet(i, v) ? _wtoi(v) : 0;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Menu shape (anamorphic lenses, see TvShape)

IMadVROsdServices* CTvMenu::SubtitleOsd()
{
    const double lens = CTvShape::SubtitleFactor();
    if (!m_pRawOsd || lens == 1.0) {
        return m_pRawOsd;
    }
    if (!m_pSubShapeOsd || m_pSubShapeOsd->Target() != m_pRawOsd) {
        m_pSubShapeOsd.Attach(new CTvShapeOsd(m_pRawOsd, lens));
    }
    m_pSubShapeOsd->SetFactor(lens);
    return m_pSubShapeOsd;
}

CComQIPtr<IMadVRSettings> CTvMenu::MadVrScreenConfig(CStringW& used)
{
    CMainFrame* pMF = AfxGetMainFrame();
    if (!pMF || pMF->GetLoadState() != MLS::LOADED || !pMF->m_pVideoWnd) {
        return nullptr;
    }
    if (!m_pMadVr && !m_bMadVrLooked) {
        m_bMadVrLooked = true;
        m_pMainFrame = pMF;
        m_pMadVr = FindMadVrOsd(pMF);
    }
    CComQIPtr<IMadVRSettings> s(m_pMadVr);
    if (!s) {
        return nullptr;
    }
    // the display rarely changes: looked up again only on another monitor (or while it isn't known)
    static CStringW device;
    static HMONITOR deviceMonitor = nullptr;
    static ULONGLONG lookedAt = 0;
    const HMONITOR monitor = MonitorFromWindow(pMF->m_pVideoWnd->m_hWnd, MONITOR_DEFAULTTONEAREST);
    const ULONGLONG now = GetTickCount64();
    if (monitor != deviceMonitor || (device.IsEmpty() && now - lookedAt > 5000)) {
        const CStringW problem = m_strMadVrProblem; // what the madVR panel shows isn't this function's business
        device = MadVrActiveDevice(nullptr);
        m_strMadVrProblem = problem;
        deviceMonitor = monitor;
        lookedAt = now;
    }
    used = device;
    return device.IsEmpty() ? nullptr : s;
}

bool CTvMenu::MadVrMovesSubtitles()
{
    CStringW device;
    MadVrScreenConfig(device); // (looks for madVR; the display doesn't matter here)
    CMainFrame* pMF = AfxGetMainFrame();
    const CComQIPtr<IMadVRSettings> s(pMF && pMF->GetLoadState() == MLS::LOADED ? m_pMadVr.p : nullptr);
    const auto isOn = [&](LPCWSTR path) {
        BOOL on = FALSE;
        return s->SettingsGetBoolean(MadVrResolve(m_pMadVr, path), &on) && on;
    };
    return s && isOn(L"processing\\zoomControl\\detectBars") && isOn(L"processing\\zoomControl\\moveSubs") &&
           isOn(L"processing\\zoomControl\\moveSubsUp"); // (else to the bottom of the screen)
}

RECT CTvMenu::MadVrMask(bool& inPicture)
{
    RECT mask = {};
    CStringW device;
    const auto s = MadVrScreenConfig(device);
    if (!s) {
        return mask;
    }
    BOOL on = FALSE;
    if (!s->SettingsGetBoolean(MadVrResolve(m_pMadVr, device + L"\\screenConfig\\mask"), &on) || !on) {
        return mask;
    }
    on = FALSE;
    inPicture = s->SettingsGetBoolean(MadVrResolve(m_pMadVr, device + L"\\screenConfig\\moveOsd"), &on) && on;
    const std::pair<LPCWSTR, LONG*> sides[] = { { L"\\screenConfig\\maskLeft", &mask.left }, { L"\\screenConfig\\maskTop", &mask.top },
                                                { L"\\screenConfig\\maskRight", &mask.right }, { L"\\screenConfig\\maskBottom", &mask.bottom } };
    for (const auto& side : sides) {
        int v = 0;
        if (s->SettingsGetInteger(MadVrResolve(m_pMadVr, device + side.first), &v)) {
            *side.second = std::max(0, v);
        }
    }
    return mask;
}

double CTvMenu::MadVrLensFactor()
{
    CMainFrame* pMF = AfxGetMainFrame();
    CStringW device;
    const auto s = MadVrScreenConfig(device);
    if (!s) {
        return 1.0;
    }
    BOOL on = FALSE;
    if (!s->SettingsGetBoolean(MadVrResolve(m_pMadVr, device + L"\\screenConfig\\anamorphLens"), &on) || !on) {
        return 1.0;
    }
    wchar_t buf[128] = L"";
    int len = _countof(buf);
    if (!s->SettingsGetString(MadVrResolve(m_pMadVr, device + L"\\screenConfig\\anamorphStretch"), buf, &len)) {
        return 1.0;
    }
    const double factor = CTvShape::ParseStretch(buf);
    if (factor <= 0.0) {
        return 1.0;
    }
    // Only while madVR really stretches the film: the shape it has on screen against its own
    CComPtr<ISubPicAllocatorPresenter> pCAP = pMF->m_graph.m_pCAP;
    if (auto* impl = dynamic_cast<CSubPicAllocatorPresenterImpl*>(pCAP.p)) {
        const CRect shown = impl->GetPictureRect();
        const CSize film = impl->GetVideoSize(true);
        if (shown.Width() > 0 && shown.Height() > 0 && film.cx > 0 && film.cy > 0) {
            const double stretched = static_cast<double>(film.cx) * shown.Height() / (static_cast<double>(film.cy) * shown.Width());
            if (std::fabs(factor - 1.0) > 0.04 && std::fabs(stretched - 1.0) < 0.02) {
                return 1.0;
            }
        }
    }
    return factor;
}

void CTvMenu::OnShapeChanged()
{
    if (m_nDragSlider >= 0 || !m_bOpen || (m_fShape == CTvShape::Factor() && m_bShapeArea == CTvShape::HasArea())) {
        return; // dragging: when it is let go; closed: Open takes it over
    }
    if (ChooseOverlay()) {
        m_lastOutput = {};
        m_subCacheKey.Empty();
        CancelXfade();
        m_rowFade.valid = false;
        m_buttonFade.valid = false;
        Render();
    }
}

void CTvMenu::OnShapeCommand(CMainFrame* pMainFrame, UINT nID)
{
    if (!AfxGetAppSettings().bTvMode) {
        return;
    }
    const int now = CTvMode::Get(TvOpt::MenuShape);
    const int shape = nID == ID_TV_SHAPE_NEXT ? CTvShape::Next(now) : static_cast<int>(nID - ID_TV_SHAPE_AUTO);
    CTvMode::Set(TvOpt::MenuShape, std::clamp(shape, 0, CTvShape::ChoiceCount - 1));
    if (m_bOpen) {
        if (!m_rows.empty()) {
            BuildRows(); // the Video and Menu shape pages show it
        }
        Render();
    }
    if (pMainFrame->GetLoadState() == MLS::LOADED) {
        m_pMainFrame = pMainFrame;
        CStringW value = CTvMode::ValueText(TvOpt::MenuShape);
        value.Replace(TvText(L" (default)"), L"");
        ShowMessage(CStringW(TvText(L"Menu shape")) + L":  " + value);
    }
}

// Updates --------------------------------------------------------------------------
// Settings > Updates: check, what was found and what to do with it, and the automatic check (TvUpdate does the work)

void CTvMenu::BuildUpdateRows()
{
    CTvUpdate& up = CTvUpdate::Instance();
    m_nUpdateSeen = up.Revision();
    auto action = [this](UpdateAction what, LPCWSTR text, LPCWSTR help, const CStringW& value = L"") {
        Row r;
        r.kind = RowKind::UpdateRow;
        r.data = what;
        r.text = text;
        r.help = help;
        r.value = value;
        m_rows.push_back(r);
    };
    auto heading = [this](const CStringW& text) {
        Row h;
        h.kind = RowKind::Heading;
        h.text = text;
        m_rows.push_back(h);
    };
    // both versions, to compare: only read
    auto info = [this](LPCWSTR text, const CStringW& value) {
        Row r;
        r.kind = RowKind::Info;
        r.text = text;
        r.value = value;
        m_rows.push_back(r);
    };
    const CStringW newest = up.Newest();
    info(L"Your version", CTvUpdate::OwnVersion());
    info(L"Newest version on GitHub", !newest.IsEmpty() ? newest : CStringW(TvText(up.GetState() == CTvUpdate::State::Failed ? L"Unknown" : L"Not checked yet")));
    const CStringW found = up.Version();
    CStringW state, help = TvText(L"Asks GitHub for the newest version. It only sends the version of this player");
    if (!found.IsEmpty()) {
        state.Format(TvFmt(L"MPC-HC TV %s is available"), found.GetString());
    }
    switch (up.GetState()) {
        case CTvUpdate::State::Checking: state = TvText(L"Checking..."); break;
        case CTvUpdate::State::Current: state = TvText(L"This is the newest version"); break;
        case CTvUpdate::State::Failed: state = TvText(L"No answer from GitHub"); break;
        default: break;
    }
    if (const CStringW last = up.LastCheck(); !last.IsEmpty()) {
        CStringW when;
        when.Format(TvFmt(L"Last checked: %s"), last.GetString());
        help = when + L"   " + kMidDot + L"   " + help;
    }
    action(UpdCheck, L"Check for updates", help, state);

    if (!found.IsEmpty()) {
        heading(L"New version");
        CStringW size;
        if (up.HasDetails()) {
            size.Format(L"%.1f MB", up.Size() / 1048576.0);
        }
        if (!CTvUpdate::IsInstalled()) {
            action(UpdPage, L"Open the download page", L"This is a portable copy: load the new zip there and unpack it over this one");
        } else {
            switch (up.GetLoad()) {
                case CTvUpdate::Load::Loading:
                    state.Format(L"%d %%", up.Percent());
                    action(UpdDownload, L"Downloading", L"OK stops it. You can leave this page, it goes on", state);
                    break;
                case CTvUpdate::Load::Ready:
                    action(UpdDownload, m_bUpdateArmed ? L"Press OK again: the player closes and the update starts" : L"Install now",
                           L"Downloaded and checked. Windows asks for permission, then the player starts again; your settings stay");
                    break;
                case CTvUpdate::Load::Installing:
                    action(UpdDownload, L"Waiting for Windows' permission...", L"Say yes to Windows' question on the screen");
                    break;
                default:
                    action(UpdDownload, L"Download", L"Loads the installer from GitHub and checks it. Nothing is installed yet",
                           up.GetLoad() == CTvUpdate::Load::Failed ? CStringW(TvText(L"The download failed")) : size);
                    break;
            }
            action(UpdOnExit, L"Install when the player closes", L"Downloads it now, and starts the installer once you close the player");
            m_rows.back().toggle = up.OnExit() ? 1 : 0;
        }
        if (up.HasDetails()) {
            action(UpdNotes, L"What's new", L"The changes in this version (in English)");
        }
        action(UpdSkip, L"Skip this version", L"No mark and no notice until there is a newer one");
        m_rows.back().toggle = up.IsSkipped() ? 1 : 0;
    }

    heading(L"Automatic");
    for (const TvOpt opt : kUpdateOptions) {
        Row r;
        r.kind = RowKind::Option;
        r.text = CTvMode::Label(opt);
        r.value.Format(L"%s  %s  %s", kTriLeft, CTvMode::ValueText(opt).GetString(), kTriRight);
        r.data = static_cast<int>(opt);
        r.help = OptionHelp(opt);
        if (CTvMode::IsOnOff(opt)) {
            r.toggle = CTvMode::Get(opt) != 0 ? 1 : 0;
        }
        r.faded = opt != TvOpt::UpdateCheck && !CTvMode::IsOn(TvOpt::UpdateCheck);
        m_rows.push_back(r);
    }
}

// The release's text, broken to the page's width (as RenderPanel has it); only read, like About
void CTvMenu::BuildUpdateNotes()
{
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct))), pad = unit / 3;
    const int width = std::min(outW - unit, std::max(unit * 12, outW * 58 / 100 * CTvMode::Get(TvOpt::MenuTextPct) / 120)) - pad * 5;
    HFONT font = MakeFont(unit * 52 / 100, FW_NORMAL);
    HDC hdc = CreateCompatibleDC(nullptr);
    const RawText raw(true);
    auto add = [this](const CStringW& text, bool heading) {
        Row r;
        r.kind = heading ? RowKind::Heading : RowKind::Info;
        r.text = text;
        m_rows.push_back(r);
    };
    for (const CTvUpdate::NoteLine& note : CTvUpdate::Instance().Notes()) {
        if (note.heading) {
            add(note.text, true);
            continue;
        }
        const CStringW first = note.bullet ? L"\x2022  " : L"", next = note.bullet ? L"    " : L"";
        CStringW line = first;
        int from = 0;
        for (CStringW word = note.text.Tokenize(L" ", from); !word.IsEmpty(); word = note.text.Tokenize(L" ", from)) {
            const CStringW longer = line == first || line == next ? line + word : line + L" " + word;
            if (line != first && line != next && TextWidth(hdc, font, longer) > width) {
                add(line, false);
                line = next + word;
            } else {
                line = longer;
            }
        }
        add(line, false);
    }
    SelectObject(hdc, GetStockObject(SYSTEM_FONT));
    DeleteDC(hdc);
    ReleaseFont(font);
    if (m_rows.empty()) {
        add(TvText(L"Nothing to show"), false);
    }
}

void CTvMenu::DoUpdateAction(int action)
{
    CTvUpdate& up = CTvUpdate::Instance();
    const bool armed = m_bUpdateArmed;
    m_bUpdateArmed = false;
    switch (action) {
        case UpdCheck:
            up.Check();
            break;
        case UpdDownload:
            if (up.GetLoad() == CTvUpdate::Load::Loading) {
                up.CancelDownload();
            } else if (up.GetLoad() == CTvUpdate::Load::Ready) {
                if (armed) {
                    up.Install();
                } else {
                    m_bUpdateArmed = true;
                }
            } else if (up.HasDetails()) {
                up.Download();
            } else {
                up.Check(); // found in an earlier run: where it is has to be asked first
            }
            break;
        case UpdOnExit:
            up.SetOnExit(!up.OnExit());
            break;
        case UpdNotes:
            ShowPage(Page::UpdateNotes, 0);
            m_parent = Page::Main;
            return;
        case UpdSkip:
            up.Skip(!up.IsSkipped());
            break;
        case UpdPage:
            ShellExecuteW(nullptr, L"open", DOWNLOAD_URL, nullptr, nullptr, SW_SHOWNORMAL);
            break;
    }
    BuildRows();
    m_nFocus = std::clamp(m_nFocus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
    ScrollFocusIntoView();
    Render();
}

bool CTvMenu::ShowUpdateNotice(const CStringW& version, bool whilePlaying)
{
    CMainFrame* pMF = AfxGetMainFrame();
    if (!pMF || !AfxGetAppSettings().bTvMode) {
        return false;
    }
    // Only in peace: with a film playing, or without one, for a few seconds (not between two files), nothing else showing
    const int state = static_cast<int>(pMF->GetLoadState());
    const bool quiet = !m_bOpen && !m_nStartInfoTimer && !m_hbmMessage;
    if (state != m_nNoticeState || !quiet) {
        m_nNoticeState = state;
        m_nNoticeSince = GetTickCount64();
        return false;
    }
    const bool film = pMF->GetLoadState() == MLS::LOADED;
    if (GetTickCount64() - m_nNoticeSince < 3000 || (film ? !whilePlaying : pMF->GetLoadState() != MLS::CLOSED)) {
        return false;
    }
    m_pMainFrame = pMF;
    CStringW text;
    text.Format(TvFmt(L"MPC-HC TV %s is available"), version.GetString());
    ShowMessage(text + L"   " + kMidDot + L"   " + TvText(L"Settings") + L" > " + TvText(L"Updates"), 8000, false, L"\xE896");
    return m_hbmMessage != nullptr;
}

void CTvMenu::CloseForUpdate()
{
    CMainFrame* pMF = AfxGetMainFrame();
    ForceClose();
    if (pMF) {
        pMF->PostMessage(WM_COMMAND, ID_FILE_EXIT);
    }
}

void CTvMenu::UpdateRefused()
{
    if (CMainFrame* pMF = AfxGetMainFrame()) {
        m_pMainFrame = pMF;
        ShowMessage(TvText(L"The update was not installed"), 5000);
    }
}

void CTvMenu::ShowMessage(const CStringW& text, int ms, bool low, LPCWSTR icon)
{
    if (!ChooseOverlay() || !m_pOsd) {
        return;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    kPanelColor = CTvMode::Background();
    g_fontFace = CTvMode::Font();
    int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    HFONT font = MakeFont(unit * 52 / 100, FW_NORMAL);
    RawText raw(true); // already in the interface language
    int textW = 0;
    for (int tries = 0; tries < 2; tries++) {
        HDC hdcScreen = GetDC(nullptr);
        textW = TextWidth(hdcScreen, font, text);
        SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
        ReleaseDC(nullptr, hdcScreen);
        if (textW + unit * 2 <= outW * 96 / 100) {
            break;
        }
        unit = std::max(8, static_cast<int>(static_cast<LONGLONG>(unit) * outW * 94 / 100 / (textW + unit * 2))); // a long text with large menus: smaller
        font = MakeFont(unit * 52 / 100, FW_NORMAL);
    }
    const int iconW = icon ? unit : 0;
    const int w = std::min(textW + unit * 2 + iconW, outW), h = unit * 14 / 10;
    CDibCanvas canvas(w, h);
    if (!canvas.IsValid()) {
        return;
    }
    RECT all = { 0, 0, w, h };
    SetBkMode(canvas.DC(), TRANSPARENT);
    FillSolid(canvas.DC(), all, kPanelColor);
    HGDIOBJ old = SelectObject(canvas.DC(), font);
    RECT rText = { unit / 2 + iconW, 0, w - unit / 2, h };
    DrawLine(canvas.DC(), font, kTextColor, text, rText, DT_CENTER);
    if (icon) {
        RECT rIcon = { unit * 7 / 10, 0, unit * 7 / 10 + iconW, h };
        DrawLine(canvas.DC(), MakeFont(unit * 66 / 100, FW_NORMAL, L"Segoe MDL2 Assets"), CTvMode::Accent(), icon, rIcon, DT_LEFT);
    }
    SelectObject(canvas.DC(), old);
    canvas.ApplyRoundedAlpha(unit / 3, kPanelAlpha, 255);
    HBITMAP hbm = canvas.Detach();
    const HBITMAP before = m_hbmMessage;
    m_hbmMessage = hbm;
    m_messageSize = { w, h };
    m_bMessageLow = low;
    m_bMessageCorner = icon != nullptr;
    PlaceMessage();
    if (before) {
        DeleteObject(before);
    }
    if (m_nMessageTimer) {
        KillTimer(nullptr, m_nMessageTimer);
    }
    m_nMessageTimer = SetTimer(nullptr, 0, ms, OnMessageTimer);
}

// At the top, or low: above where the bar is, and below the menus (at the bottom edge) while one is open
void CTvMenu::PlaceMessage()
{
    if (!m_hbmMessage || !m_pOsd) {
        return;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top, h = m_messageSize.cy;
    const bool menu = m_bOpen && m_page != Page::Bar && m_page != Page::MiniSeek && m_page != Page::Pause && m_page != Page::NextUp;
    const int y = !m_bMessageLow ? outH * 4 / 100 : menu ? outH - h - outH * 2 / 100 : std::min(outH * 70 / 100, outH - BarHeightAt(outH) - outH * 2 / 100 - h);
    const int x = m_bMessageCorner ? std::max(0, static_cast<int>(outW - m_messageSize.cx) - outW * 2 / 100) : (outW - m_messageSize.cx) / 2;
    m_pOsd->OsdSetBitmap(kMessageOsdName, m_hbmMessage, nullptr, 0, x, std::max(0, y), false, kZOrder + 2, 0,
                         BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
}

// VSFilter sits between the decoder and the video renderer, and the HDR information doesn't get past it: the film looks grey.
// Say so once per file, as soon as it is known what the file is (read in the background).
void CTvMenu::WatchVsFilterHdr(bool start)
{
    if (m_nVsHdrTimer) {
        KillTimer(nullptr, m_nVsHdrTimer);
        m_nVsHdrTimer = 0;
    }
    if (start && AfxGetAppSettings().bTvMode && m_nLoadedSubRenderer == static_cast<int>(CAppSettings::SubtitleRenderer::VS_FILTER)) {
        m_nVsHdrSince = GetTickCount64();
        m_nVsHdrTimer = SetTimer(nullptr, 0, 300, OnVsHdrTimer);
    }
}

void CTvMenu::CheckVsFilterHdr()
{
    CMainFrame* pMF = AfxGetMainFrame();
    if (!pMF || pMF->GetLoadState() != MLS::LOADED || GetTickCount64() - m_nVsHdrSince > 30000) {
        WatchVsFilterHdr(false);
        return;
    }
    m_pMainFrame = pMF;
    CTvInfo::Prepare(pMF);
    if (!CTvInfo::IsReady(pMF) || (m_bOpen && m_page != Page::Bar)) {
        return; // not known yet, or a menu is in the way
    }
    WatchVsFilterHdr(false);
    if (CTvInfo::IsHdr(pMF) && (FindFilter(CLSID_VSFilter, pMF->m_graph.m_pGB) || FindFilter(CLSID_VSFilter2, pMF->m_graph.m_pGB))) {
        ShowMessage(TvText(L"VSFilter can't show HDR colors: use Internal or XySubFilter (Settings > Subtitles)"), 8000, true);
    }
}

void CTvMenu::HideMessage()
{
    if (m_nMessageTimer) {
        KillTimer(nullptr, m_nMessageTimer);
        m_nMessageTimer = 0;
    }
    if (m_hbmMessage) {
        if (m_pRawOsd) {
            m_pRawOsd->OsdSetBitmap(kMessageOsdName, nullptr);
        }
        DeleteObject(m_hbmMessage);
        m_hbmMessage = nullptr;
    }
}

// Info card ----------------------------------------------------------------------
// The title (the server's, for a Jellyfin / Emby stream), the key facts as pills, and a line with the resolution, bit rate
// and sound format. When a file starts it waits for the facts (read in the background), and gives way to a menu. The pause
// screen is the same card with the time added (RenderPauseScreen). Each has a key, playing or paused.

void CTvMenu::BeginStartInfo(CMainFrame* pMainFrame, int seconds, bool byKey, bool withTime)
{
    EndStartInfo();
    if (seconds <= 0 || pMainFrame->m_fAudioOnly) {
        return;
    }
    m_nStartInfoStay = seconds * 1000;
    m_nStartInfoEndAt = 0;
    m_bStartInfoByKey = byKey;
    m_bStartInfoTime = withTime;
    m_pMainFrame = pMainFrame;
    CTvInfo::Prepare(pMainFrame);
    m_nStartInfoSince = GetTickCount64();
    m_nStartInfoTimer = SetTimer(nullptr, 0, 30, OnStartInfoTimer);
}

void CTvMenu::EndStartInfo()
{
    if (m_nStartInfoTimer) {
        KillTimer(nullptr, m_nStartInfoTimer);
        m_nStartInfoTimer = 0;
    }
    if (m_hbmStartInfo) {
        if (m_pRawOsd) {
            m_pRawOsd->OsdSetBitmap(kStartInfoOsdName, nullptr);
            m_rcStartInfo = {};
        }
        DeleteObject(m_hbmStartInfo);
        m_hbmStartInfo = nullptr;
    }
    m_bStartInfoShown = false;
    m_bStartInfoHeld = false;
    m_bBarCard = false;
    m_bStartInfoAtOnce = false;
    m_nStartInfoEndAt = 0;
    m_bCardTitleNew = false;
    m_fCardDetail = 1.0f;
    m_fStartInfoFade = 0.0f;
    m_moveStartInfo = {};
    m_startInfoOut = {};
}

int CTvMenu::StartInfoOver() const
{
    return !m_bOpen ? 0 : m_page == Page::Bar ? (m_bNextBar ? 3 : 1) : m_page == Page::Pause || m_page == Page::MiniSeek ? 2 : 0;
}

void CTvMenu::StepStartInfo()
{
    CMainFrame* pMF = m_pMainFrame;
    if (!pMF || !AfxGetAppSettings().bTvMode || pMF->GetLoadState() != MLS::LOADED) {
        EndStartInfo();
        return;
    }
    if (m_bBarCard && m_bStartInfoHeld && m_bCardNow && !m_bOpen && IsPaused()) {
        return; // the bar has just closed: the pause screen takes this card over in a moment (CheckPauseScreen)
    }
    const ULONGLONG now = GetTickCount64();
    const bool withPause = m_page == Page::Pause && m_bPauseTime && !CTvMode::IsOn(TvOpt::PauseOneCard); // both cards show
    const bool menuOpen = m_bOpen && m_page != Page::Bar && m_page != Page::MiniSeek && !withPause;
    if (m_bStartInfoHeld && !(m_bBarCard ? PauseCardOverBar() : m_bOpen && withPause && IsPaused())) { // the pause card or the bar went: so does this one
        m_bStartInfoHeld = false;
        m_nStartInfoEndAt = now;
        if (!m_bStartInfoShown) {
            EndStartInfo();
            return;
        }
    }
    if (!m_bStartInfoShown) {
        // Complete, with the facts (usually read before the first picture) and a server's title. Asked for with a key it doesn't
        // wait that long: the title then, and the facts fade in.
        const bool facts = CTvInfo::IsReady(pMF), late = now - m_nStartInfoSince >= (m_bStartInfoByKey ? 2000 : 10000);
        const bool title = CTvMode::IsOn(CTvMode::CardOpt(TvOpt::CardTitle, m_bStartInfoTime));
        if (!late && (CTvMediaServer::Instance().Waiting() || (!facts && !m_bStartInfoTime))) {
            return;
        }
        if (menuOpen || (!facts && !m_bStartInfoTime && !(m_bStartInfoByKey && title))) {
            EndStartInfo(); // something else is being looked at, or too late for it
            return;
        }
        ReadCard(pMF, m_bStartInfoTime);
        m_nStartInfoFactsAt = facts ? 1 : 0; // (known from the start: no fade of their own)
        if (facts && !m_bStartInfoTime && !m_bCardTitle && m_cardBadges.empty() && m_strCardLine.IsEmpty() && !CardClockOn(false)) {
            if (!m_bStartInfoByKey) {
                EndStartInfo(); // all of it is off
                return;
            }
            m_bCardTitle = true;
        }
        if (!m_bOpen && !ChooseOverlay()) { // with the bar open it is chosen already
            EndStartInfo();
            return;
        }
        m_bStartInfoShown = true;
        m_nStartInfoSince = now;
        KillTimer(nullptr, m_nStartInfoTimer);
        m_nStartInfoTimer = SetTimer(nullptr, 0, 16, OnStartInfoTimer);
    }
    const float inMs = 120.0f * CTvMode::AnimScale(), outMs = 160.0f * CTvMode::AnimScale(); // as the menus (kFadeInStep, kFadeOutStep)
    bool newFacts = false;
    if (!m_nStartInfoFactsAt && CTvInfo::IsReady(pMF)) {
        const CStringW title = m_strCardTitle;
        ReadCard(pMF, m_bStartInfoTime);
        m_bCardTitleNew = title != m_strCardTitle; // the file's title tag instead of its name
        m_nStartInfoFactsAt = now;
        newFacts = true;
    }
    // the whole time from when all of it is there (at most 10 s later)
    const ULONGLONG factsWait = !m_nStartInfoFactsAt ? now - m_nStartInfoSince : m_nStartInfoFactsAt > m_nStartInfoSince ? m_nStartInfoFactsAt - m_nStartInfoSince : 0;
    const float shown = static_cast<float>(now - m_nStartInfoSince);
    const float stay = m_bStartInfoHeld ? shown + 60000.0f : m_nStartInfoEndAt ? static_cast<float>(m_nStartInfoEndAt - m_nStartInfoSince)
                                                                               : static_cast<float>(m_nStartInfoStay + std::min<ULONGLONG>(factsWait, 10000));
    const float detail = !m_nStartInfoFactsAt ? 0.0f : m_nStartInfoFactsAt == 1 || inMs <= 0.0f ? 1.0f : std::clamp((now - m_nStartInfoFactsAt) / inMs, 0.0f, 1.0f);
    if (menuOpen || shown >= stay + outMs) {
        EndStartInfo();
        return;
    }
    const float fade = inMs <= 0.0f ? 1.0f : std::clamp(std::min(m_bStartInfoAtOnce ? 1.0f : (shown + 16.0f) / inMs, (stay + outMs - shown) / outMs), 0.0f, 1.0f);
    int w = 0, h = 0;
    if (m_pOsd) {
        GetOutputSize(m_pOsd, w, h);
    }
    if (newFacts || detail != m_fCardDetail || fade != m_fStartInfoFade || (m_bStartInfoTime && now - m_nStartInfoDrawn >= 500) || CardClockMoved(m_bStartInfoTime) || w != m_startInfoOut.cx || h != m_startInfoOut.cy || m_nStartInfoOver != StartInfoOver() || m_moveStartInfo.since != 0 || ThumbMeetsCard() != m_bCardOverThumb) {
        m_fCardDetail = detail;
        if (!RenderStartInfo(fade)) {
            EndStartInfo();
        }
    }
}

bool CTvMenu::RenderStartInfo(float fade)
{
    if (!m_pOsd) {
        return false;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    m_startInfoOut = { outW, outH };
    m_fStartInfoFade = fade;
    kFocusColor = CTvMode::Accent();
    kPanelColor = CTvMode::Background();
    g_fontFace = CTvMode::Font();
    SIZE box = {};
    int pad = 0;
    m_nStartInfoDrawn = GetTickCount64();
    m_nStartInfoOver = StartInfoOver();
    ReadCard(m_pMainFrame, m_bStartInfoTime); // the pause card, also while it fades out, reads its own into the same place
    if (m_bStartInfoByKey && !m_bStartInfoTime && m_cardBadges.empty() && m_strCardLine.IsEmpty() && !CardClockOn(false)) {
        m_bCardTitle = true;
    }
    HBITMAP hbm = DrawCard(outW, outH, m_bStartInfoTime, fade, box, pad, m_bBarCard);
    if (!hbm) {
        return false;
    }
    POINT at = CardAt(InfoCard(m_bStartInfoTime), outW, outH, box, pad, m_nStartInfoOver == 1 || m_nStartInfoOver == 3 ? BarHeightAt(outH) : 0);
    if (m_nStartInfoOver == 2) { // clear of the pause card or the time box: above or below it, whichever is nearer and fits, else beside it
        const RECT& other = m_elemRect;
        const int w = box.cx, h = box.cy;
        if (at.x < other.right + pad && at.x + w + pad > other.left && at.y < other.bottom + pad && at.y + h + pad > other.top) {
            const POINT places[] = { { at.x, other.top - pad - h }, { at.x, other.bottom + pad }, { other.right + pad, at.y }, { other.left - pad - w, at.y } };
            int best = -1;
            for (int i = 0; i < 4; i++) {
                const POINT& p = places[i];
                if (p.x >= 0 && p.y >= 0 && p.x + w <= outW && p.y + h <= outH &&
                    (best < 0 || (i == 1 && std::abs(p.y - at.y) < std::abs(places[best].y - at.y)))) {
                    best = i;
                }
            }
            if (best >= 0) {
                at = places[best];
            }
        }
    }
    if (m_nStartInfoOver == 3 && !IsRectEmpty(&m_rcNextBar)) { // clear of the next episode card above the bar: above or left of it
        const RECT& next = m_rcNextBar;
        if (at.x < next.right + pad && at.x + box.cx + pad > next.left && at.y < next.bottom + pad && at.y + box.cy + pad > next.top) {
            if (next.top - pad - box.cy >= 0) {
                at.y = next.top - pad - box.cy;
            } else {
                at.x = std::max<LONG>(0, next.left - pad - box.cx);
            }
        }
    }
    // the preview picture has its place above the bar: the card goes above that
    m_rcStartInfo = { at.x, at.y, at.x + box.cx, at.y + box.cy };
    m_nStartInfoPad = pad;
    m_bCardOverThumb = ThumbMeetsCard();
    if (m_bCardOverThumb) {
        if (m_rcThumb.top - pad - box.cy >= 0) {
            at.y = m_rcThumb.top - pad - box.cy;
        } else if (m_rcThumb.right + pad + box.cx <= outW) { // no room above it (the bar moved up): beside it
            at.x = m_rcThumb.right + pad;
        } else {
            at.x = std::max<LONG>(0, m_rcThumb.left - pad - box.cx);
        }
    }
    at = m_moveStartInfo.Step(at);
    m_pOsd->OsdSetBitmap(kStartInfoOsdName, hbm, nullptr, 0, at.x, at.y, false, kZOrder - 3, 0, BITMAP_USER_INTERFACE,
                         nullptr, nullptr, nullptr);
    if (m_hbmStartInfo) {
        DeleteObject(m_hbmStartInfo);
    }
    m_hbmStartInfo = hbm;
    return true;
}

void CTvMenu::ReadCard(CMainFrame* pMainFrame, bool paused)
{
    m_bCardTitle = CTvMode::IsOn(CTvMode::CardOpt(TvOpt::CardTitle, paused));
    m_bCardTitleWrap = CTvMode::IsOn(CTvMode::CardOpt(TvOpt::CardTitleWrap, paused));
    m_bCardComplete = CTvInfo::IsReady(pMainFrame) && !CTvMediaServer::Instance().Waiting();
    m_strCardTitle = CTvInfo::MediaTitle(pMainFrame);
    m_strCardSeries.Empty();
    m_strCardEpisode.Empty();
    CTvMediaServer::Next playing;
    if (CTvMediaServer::Instance().GetPlaying(playing) && !playing.series.IsEmpty()) {
        m_strCardSeries = playing.series;
        m_strCardEpisode = playing.number.IsEmpty() ? playing.title : playing.number + L" " + kMidDot + L" " + playing.title;
    }
    CTvInfo::BuildCard(pMainFrame, paused, m_cardBadges, m_strCardLine);
    auto anyOn = [paused](std::initializer_list<TvOpt> opts) {
        return std::any_of(opts.begin(), opts.end(), [paused](TvOpt opt) { return CTvMode::IsOn(CTvMode::CardOpt(opt, paused)); });
    };
    const bool known = CTvInfo::IsReady(pMainFrame);
    m_bCardRowTags = !known && anyOn({ TvOpt::CardResolution, TvOpt::CardHdr, TvOpt::CardCodec, TvOpt::CardFps, TvOpt::CardSound, TvOpt::CardLanguage });
    m_bCardRowLine = !known && anyOn({ TvOpt::CardChroma, TvOpt::CardBitrate, TvOpt::CardAudioRate, TvOpt::CardSampleRate });
}

POINT CTvMenu::CardBase(TvCard card, int outW, int outH, SIZE box, int pad)
{
    const CardPlace place = CardPlace::From(CTvMode::Get(CTvMode::CardPlaceOpt(card)));
    const int margin = std::max(pad * 2, outW / 24);
    const int x = place.column == 0 ? margin : place.column == 1 ? static_cast<int>(outW - box.cx) / 2 : static_cast<int>(outW - box.cx) - margin;
    const int y = !place.bottom ? outH * 5 / 100 : static_cast<int>(outH - box.cy) - (card == TvCard::Seek ? pad * 2 : outH * 8 / 100);
    return { std::max(0, x), std::max(0, y) };
}

POINT CTvMenu::CardAt(TvCard card, int outW, int outH, SIZE box, int pad, int above)
{
    const POINT base = CardBase(card, outW, outH, box, pad), moved = CTvMode::CardOffset(card);
    const int right = std::max(0, static_cast<int>(outW - box.cx)), bottom = std::max(0, static_cast<int>(outH - box.cy));
    const int lowest = above > 0 ? std::max(0, bottom - above - outH * 2 / 100) : bottom; // over the bar
    return { std::clamp(static_cast<int>(base.x) + MulDiv(moved.x, outH, 2160), 0, right), std::clamp(static_cast<int>(base.y) + MulDiv(moved.y, outH, 2160), 0, lowest) };
}

CStringW CTvMenu::CardOffsetText(TvCard card, int outH)
{
    const POINT moved = CTvMode::CardOffset(card);
    CStringW all;
    auto add = [&](int value, LPCWSTR less, LPCWSTR more) {
        const int pixels = MulDiv(value, outH > 0 ? outH : 2160, 2160);
        if (pixels != 0) {
            all.AppendFormat(L"  %s %d px", pixels < 0 ? less : more, std::abs(pixels));
        }
    };
    add(moved.x, kTriLeft, kTriRight);
    add(moved.y, kTriUp, kTriDown);
    return all;
}

bool CTvMenu::CardClockOn(bool paused)
{
    return CTvMode::IsOn(CTvMode::CardOpt(TvOpt::CardClock, paused));
}

bool CTvMenu::CardClockMoved(bool paused) const
{
    const int drawn = m_nCardMinute[paused ? 1 : 0];
    return drawn >= 0 && drawn != MinuteNow();
}

HBITMAP CTvMenu::DrawCard(int outW, int outH, bool paused, float fade, SIZE& size, int& pad, bool withLabel)
{
    // Sized next to the menus (follows "Menu size"): the title a little larger than a list row
    const CardPlace place = CardPlace::From(CTvMode::Get(paused ? TvOpt::CardPausePlace : TvOpt::CardStartPlace));
    const bool centred = place.column == 1, narrow = !place.wide;
    const int unit = std::max(12, static_cast<int>(outH / 22.0f * 0.55f * Scale(TvOpt::MenuTextPct)));
    pad = unit / 2;
    HFONT fontLabel = MakeFont(unit * 55 / 100, FW_SEMIBOLD);
    HFONT fontTitle = MakeFont(unit * 11 / 10, FW_NORMAL);
    HFONT fontBadge = MakeFont(unit * 60 / 100, FW_SEMIBOLD);
    HFONT fontLine = MakeFont(unit * 65 / 100, FW_NORMAL);
    const REFERENCE_TIME pos = paused ? m_pMainFrame->GetPos() : 0, dur = paused ? m_pMainFrame->GetDur() : 0;
    const CStringW dot = CStringW(L"   ") + kMidDot + L"   "; // between the parts of a line
    CStringW timeLine; // "0:42:10 / 2:01:33 . -1:19:23 . Ends at 21:45"
    if (paused) {
        timeLine = FormatTime(pos);
        if (dur > 0) {
            timeLine += L" / " + FormatTime(dur) + dot + L"-" + FormatTime(dur - pos);
            const CStringW ends = EndsAt(dur - pos);
            if (!ends.IsEmpty()) {
                timeLine += dot + ends;
            }
        }
    }
    const CStringW label = paused && withLabel ? TvText(L"PAUSED") : L"";
    CStringW clock;
    if (CardClockOn(paused)) {
        SYSTEMTIME st = {};
        GetLocalTime(&st);
        clock = ClockTime(st);
    }
    m_nCardMinute[paused ? 1 : 0] = clock.IsEmpty() ? -1 : MinuteNow();

    const RawText raw(true); // titles, formats and values, and texts already in the interface language
    const int badgeGap = pad / 2, side = narrow ? pad * 2 : pad * 5 / 2;
    // narrow: about as wide as a list, but never too narrow for its own texts (large menus, a small window)
    const int maxW = narrow ? std::min(std::max(outW * 30 / 100, unit * 16), outW * 80 / 100) - side * 2 : outW * 80 / 100 - side * 2;
    CStringW title = m_bCardTitle ? m_strCardTitle : CStringW(), series; // the series on a line of its own when the whole title is too long: the episode stays readable
    std::vector<CStringW> titles, facts, times;
    std::vector<std::vector<std::pair<size_t, int>>> badgeRows; // which pill, how wide
    std::vector<int> badgeRowW;
    int textW = 0, clockW = 0;
    bool clockBeside = false; // on the first line's right end, else on a line of its own above it
    {
        HDC hdcScreen = GetDC(nullptr);
        // A text on as many lines as it needs, broken between its parts; what is left goes on the last one (cut off there)
        auto wrap = [&](HFONT font, const CStringW& text, const CStringW& between, int maxLines) {
            std::vector<CStringW> lines;
            if (text.IsEmpty()) {
                return lines;
            }
            int from = 0;
            CStringW now;
            while (from <= text.GetLength()) {
                int to = text.Find(between, from);
                if (to < 0) {
                    to = text.GetLength();
                }
                const CStringW part = text.Mid(from, to - from);
                const CStringW longer = now.IsEmpty() ? part : now + between + part;
                if (!now.IsEmpty() && static_cast<int>(lines.size()) + 1 < maxLines && TextWidth(hdcScreen, font, longer) > maxW) {
                    lines.push_back(now);
                    now = part;
                } else {
                    now = longer;
                }
                from = to + between.GetLength();
            }
            lines.push_back(now);
            for (const CStringW& l : lines) {
                textW = std::max(textW, TextWidth(hdcScreen, font, l));
            }
            return lines;
        };
        if (m_bCardTitle && !m_strCardSeries.IsEmpty() && TextWidth(hdcScreen, fontTitle, title) > maxW) {
            title = m_strCardEpisode;
            series = m_strCardSeries;
            textW = TextWidth(hdcScreen, fontLine, series);
        }
        if (!title.IsEmpty()) {
            titles.push_back(title);
            if (m_bCardTitleWrap && TextWidth(hdcScreen, fontTitle, title) > maxW) {
                // as much as fits, up to the last break (a file name has dots instead of spaces); the rest on the second line
                int fits = 1, over = title.GetLength();
                while (over - fits > 1) {
                    const int half = (fits + over) / 2;
                    (TextWidth(hdcScreen, fontTitle, title.Left(half)) <= maxW ? fits : over) = half;
                }
                int cut = fits;
                while (cut > 0 && wcschr(L" ._-", title[cut - 1]) == nullptr) {
                    cut--;
                }
                cut = cut > fits / 3 ? cut : fits;
                titles = { title.Left(cut).TrimRight(), title.Mid(cut).TrimLeft() };
            }
            for (const CStringW& l : titles) {
                textW = std::max(textW, TextWidth(hdcScreen, fontTitle, l));
            }
        }
        if (!clock.IsEmpty()) {
            clockW = TextWidth(hdcScreen, fontLine, clock);
            const int firstW = !label.IsEmpty() ? TextWidth(hdcScreen, fontLabel, label) : !series.IsEmpty() ? TextWidth(hdcScreen, fontLine, series)
                                                : !titles.empty() ? TextWidth(hdcScreen, fontTitle, titles[0]) : 0;
            const int both = firstW + (unit + clockW) * (centred ? 2 : 1); // centered: as much room on the left
            clockBeside = both <= maxW && (!label.IsEmpty() || !series.IsEmpty() || m_bCardTitle);
            textW = std::max(textW, clockBeside ? both : clockW);
        }
        facts = wrap(fontLine, m_strCardLine, CStringW(L" ") + kMidDot + L" ", narrow ? 3 : 1); // (its own separator, see CTvInfo::BuildCard)
        times = wrap(fontLine, timeLine, dot, narrow ? 3 : 1);
        for (size_t i = 0; i < m_cardBadges.size(); i++) {
            const int w = TextWidth(hdcScreen, fontBadge, m_cardBadges[i].text) + unit;
            if (badgeRows.empty() || badgeRowW.back() + badgeGap + w > maxW) {
                if (badgeRows.size() >= (narrow ? 4u : 2u) || w > maxW) {
                    break;
                }
                badgeRows.emplace_back();
                badgeRowW.push_back(-badgeGap);
            }
            badgeRows.back().push_back({ i, w });
            badgeRowW.back() += badgeGap + w;
            textW = std::max(textW, badgeRowW.back());
        }
        SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
        ReleaseDC(nullptr, hdcScreen);
    }
    const int boxW = std::clamp(textW, std::min(outW * (narrow ? 20 : 34) / 100, maxW), maxW) + side * 2; // (wide also with short texts)
    const int labelH = label.IsEmpty() ? 0 : unit * 8 / 10, seriesH = series.IsEmpty() ? 0 : unit, titleH = unit * 3 / 2, badgeH = unit, lineH = unit, trackH = std::max(2, unit / 10);
    const int titleNextH = titleH; // a title's second line
    const int titlesH = !m_bCardTitle ? 0 : titles.empty() ? titleH : titleH + static_cast<int>(titles.size() - 1) * titleNextH;
    const int badgeLines = badgeRows.empty() && m_bCardRowTags ? 1 : static_cast<int>(badgeRows.size()), factLines = facts.empty() && m_bCardRowLine ? 1 : static_cast<int>(facts.size());
    const int badgesH = badgeLines == 0 ? 0 : pad / 2 + badgeLines * (badgeH + badgeGap) - badgeGap;
    const int factsH = factLines == 0 ? 0 : pad / 2 + factLines * lineH;
    auto detail = [this](COLORREF c) { return Mix(kPanelColor, c, m_fCardDetail); }; // the facts fade in
    const int timesH = times.empty() ? 0 : pad / 2 + static_cast<int>(times.size()) * lineH;
    const int clockH = clock.IsEmpty() || clockBeside ? 0 : unit; // its own line
    const int boxH = pad * 3 / 2 + clockH + labelH + seriesH + titlesH + badgesH + factsH + timesH + (dur > 0 ? pad / 2 + trackH : 0) + pad * 3 / 2;
    CDibCanvas canvas(boxW, boxH);
    if (!canvas.IsValid()) {
        return nullptr;
    }
    size = { boxW, boxH };
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    FillSolid(hdc, { 0, 0, boxW, boxH }, kPanelColor);
    HGDIOBJ old = SelectObject(hdc, fontTitle);
    const UINT align = centred ? DT_CENTER : DT_LEFT;
    const int badgesY = pad * 3 / 2 + clockH + labelH + seriesH + titlesH + pad / 2;
    // each pill's place; the shapes first: GDI text goes on top
    auto pills = [&](auto&& draw) {
        for (size_t row = 0; row < badgeRows.size(); row++) {
            int x = centred ? (boxW - badgeRowW[row]) / 2 : side;
            const int y = badgesY + static_cast<int>(row) * (badgeH + badgeGap);
            for (const auto& pill : badgeRows[row]) {
                draw(m_cardBadges[pill.first], RECT { x, y, x + pill.second, y + badgeH });
                x += pill.second + badgeGap;
            }
        }
    };
    pills([&](const TvInfoBadge& b, const RECT& at) {
        const float l = static_cast<float>(at.left), t = static_cast<float>(at.top), r = static_cast<float>(at.right), e = static_cast<float>(at.bottom);
        canvas.FillRoundPolyAA({ { l, t }, { r, t }, { r, e }, { l, e } }, badgeH / 2.0f,
                               detail(b.tone == 1 ? kFocusColor : b.tone == 2 ? RGB(224, 176, 62) : Mix(kPanelColor, kTextColor, 0.14f))); // as the info panel's
    });
    int y = pad * 3 / 2;
    auto line = [&](HFONT font, COLORREF colour, const CStringW& text, int height) {
        DrawLine(hdc, font, colour, text, { side, y, boxW - side, y + height }, align);
        y += height;
    };
    if (clockBeside) {
        const int firstH = labelH > 0 ? labelH : seriesH > 0 ? seriesH : titleH;
        DrawLine(hdc, fontLine, kDimTextColor, clock, { boxW - side - clockW, y, boxW - side, y + firstH }, DT_RIGHT);
    } else if (clockH > 0) {
        DrawLine(hdc, fontLine, kDimTextColor, clock, { side, y, boxW - side, y + clockH }, centred ? DT_CENTER : DT_RIGHT);
        y += clockH;
    }
    if (labelH > 0) {
        line(fontLabel, kFocusColor, label, labelH);
    }
    if (seriesH > 0) {
        line(fontLine, kDimTextColor, series, seriesH);
    }
    for (size_t i = 0; i < titles.size(); i++) {
        line(fontTitle, m_bCardTitleNew ? detail(kTextColor) : kTextColor, titles[i], i == 0 ? titleH : titleNextH);
    }
    pills([&](const TvInfoBadge& b, const RECT& at) {
        DrawLine(hdc, fontBadge, detail(b.tone == 2 ? RGB(51, 36, 6) : kTextColor), b.text, at, DT_CENTER);
    });
    y = pad * 3 / 2 + clockH + labelH + seriesH + titlesH + badgesH;
    if (!facts.empty()) {
        y += pad / 2;
        for (const CStringW& l : facts) {
            line(fontLine, detail(kDimTextColor), l, lineH);
        }
    } else {
        y += factsH;
    }
    if (!times.empty()) {
        y += pad / 2;
        for (const CStringW& l : times) {
            line(fontLine, kDimTextColor, l, lineH);
        }
    }
    if (dur > 0) {
        y += pad / 2;
        RECT rTrack = { side, y, boxW - side, y + trackH };
        FillSolid(hdc, rTrack, kTrackColor);
        rTrack.right = side + static_cast<int>((boxW - side * 2) * (static_cast<double>(std::clamp<REFERENCE_TIME>(pos, 0, dur)) / dur));
        FillSolid(hdc, rTrack, kFocusColor);
    }
    SelectObject(hdc, old);
    canvas.ApplyRoundedAlpha(pad, static_cast<BYTE>(kPanelAlpha * fade + 0.5f), static_cast<BYTE>(255 * fade + 0.5f));
    return canvas.Detach();
}

// The info card's position ----------------------------------------------------------

// A copy of a finished picture with its opacity times mount
static HBITMAP FadedCopy(HBITMAP hbm, float amount)
{
    DIBSECTION dib = {};
    if (!hbm || GetObject(hbm, sizeof(dib), &dib) != sizeof(dib) || !dib.dsBm.bmBits || dib.dsBm.bmBitsPixel != 32) {
        return nullptr;
    }
    CDibCanvas copy(dib.dsBm.bmWidth, dib.dsBm.bmHeight);
    if (!copy.IsValid()) {
        return nullptr;
    }
    const size_t count = static_cast<size_t>(dib.dsBm.bmWidth) * dib.dsBm.bmHeight;
    memcpy(copy.Bits(), dib.dsBm.bmBits, count * 4);
    if (amount < 1.0f) {
        BYTE* px = copy.Bits();
        for (size_t i = 0; i < count; i++) { // (colours aren't multiplied by the opacity)
            px[i * 4 + 3] = static_cast<BYTE>(px[i * 4 + 3] * amount + 0.5f);
        }
    }
    return copy.Detach();
}

void CTvMenu::OpenCardPlace(TvCard card)
{
    EndStartInfo();
    CTvInfo::Prepare(m_pMainFrame);
    m_card = card;
    m_nCardRow = m_nFocus;
    m_fCardX = -1.0f; // starts at its place
    m_nCardField = CardVertical;
    m_nCardFieldFrom = m_nCardChanged = -1;
    m_fPanelX = -1.0f;
    m_fCardScroll = 0.0f;
    m_bCardDrag = m_bCardPlaced = false;
    DropOldCard();
    GetCursorPos(&m_ptCardMouse);
    ShowPage(Page::CardPlace, 0);
}

// The row above (-1) or below (1) the chosen one; at the ends round to the other, or stay
int CTvMenu::NextCardField(int dir, bool wrap) const
{
    for (int i = m_nCardField + dir; wrap || (i >= 0 && i < CardFields); i += dir) {
        i = (i + CardFields) % CardFields;
        if (CardHasField(i)) {
            return i;
        }
    }
    return m_nCardField;
}

void CTvMenu::SetCardField(int field)
{
    m_nLastInput = GetTickCount64();
    if (field != m_nCardField) {
        m_nCardFieldFrom = m_nCardField;
        m_nCardField = field;
        m_nCardFieldAt = m_nLastInput;
        Render();
    }
}

void CTvMenu::DropOldCard()
{
    if (m_hbmCardOldShown && m_pOsd) {
        m_pOsd->OsdSetBitmap(kCardOldOsdName, nullptr);
    }
    for (HBITMAP* hbm : { &m_hbmCardOld, &m_hbmCardOldShown }) {
        if (*hbm) {
            DeleteObject(*hbm);
            *hbm = nullptr;
        }
    }
}

void CTvMenu::KeepOldCard()
{
    DropOldCard();
    if (CTvMode::AnimScale() > 0.0f && m_hbmMenu && m_fCardX >= 0.0f) {
        m_hbmCardOld = FadedCopy(m_hbmMenu, 1.0f);
        m_ptCardOld = { m_elemRect.left, m_elemRect.top };
        m_nCardOldAt = GetTickCount64();
    }
}

bool CTvMenu::CardPartFaded(int field) const
{
    return CardPartOpt(field) == CTvMode::CardOpt(TvOpt::CardTitleWrap, m_card == TvCard::Pause) && !CTvMode::IsOn(CTvMode::CardOpt(TvOpt::CardTitle, m_card == TvCard::Pause));
}

void CTvMenu::SetCardPart(int field, bool on)
{
    const TvOpt opt = CardPartOpt(field);
    if (on == CTvMode::IsOn(opt) || CardPartFaded(field)) {
        return;
    }
    KeepOldCard();
    CTvMode::Set(opt, on ? 1 : 0);
    m_fCardX = -1.0f; // another size: at its place at once, fading over
    m_nCardChanged = field;
    m_nCardChangedAt = m_nLastInput = GetTickCount64();
    Render();
}

void CTvMenu::MoveCard(int value)
{
    const TvOpt opt = CTvMode::CardPlaceOpt(m_card);
    const CardPlace from = CardPlace::From(CTvMode::Get(opt)), to = CardPlace::From(value);
    if (from.Value() == to.Value()) {
        return;
    }
    KeepOldCard();
    if (from.wide != to.wide) {
        m_fCardX = -1.0f; // another size: at its place at once, fading over
    } else {
        m_bCardPlaced = true;
    }
    m_nCardChanged = from.wide != to.wide ? CardWidth : from.bottom != to.bottom ? CardVertical : CardHorizontal;
    m_nCardChangedAt = GetTickCount64();
    CTvMode::Set(opt, value);
    m_nLastInput = GetTickCount64();
    m_nCardMovedAt = GetTickCount64();
    Render();
}

TvOpt CTvMenu::CardPartOpt(int field) const
{
    return CTvMode::CardOpt(static_cast<TvOpt>(static_cast<int>(TvOpt::CardTitle) + field - CardParts), m_card == TvCard::Pause);
}

bool CTvMenu::HandleCardPlaceKey(UINT vk, bool isRepeat)
{
    static_assert(static_cast<int>(TvOpt::CardClock) - static_cast<int>(TvOpt::CardTitle) + 1 == CardFields - CardParts, "a row for each part of the card");
    if (m_nCardField >= CardParts && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_RETURN)) { // a switch
        if (!isRepeat) { // each of the three flips it, as in the menus
            SetCardPart(m_nCardField, !CTvMode::IsOn(CardPartOpt(m_nCardField)));
        }
        return true;
    }
    CardPlace place = CardPlace::From(CTvMode::Get(CTvMode::CardPlaceOpt(m_card)));
    const int before = place.Value();
    switch (vk) {
        case VK_UP:
        case VK_DOWN:
            SetCardField(NextCardField(vk == VK_UP ? -1 : 1, !isRepeat));
            return true;
        case VK_LEFT:
        case VK_RIGHT: {
            const int dir = vk == VK_LEFT ? -1 : 1;
            switch (m_nCardField) { // the choices go round, as in the menus
                case CardVertical: place.bottom = isRepeat ? place.bottom : !place.bottom; break;
                case CardHorizontal: place.column = isRepeat ? place.column : (place.column + dir + 3) % 3; break;
                case CardWidth: place.wide = isRepeat ? place.wide : !place.wide; break;
                case CardMoveX: NudgeCard(dir, 0, isRepeat); return true;
                default: NudgeCard(0, dir, isRepeat); return true; // Right = down
            }
            break;
        }
        case VK_RETURN: // the next choice, as in the menus
            if (!isRepeat) {
                switch (m_nCardField) {
                    case CardVertical: place.bottom = !place.bottom; break;
                    case CardHorizontal: place.column = (place.column + 1) % 3; break;
                    case CardWidth: place.wide = !place.wide; break;
                }
            }
            break;
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK:
            if (!isRepeat) {
                Back();
            }
            return true;
        default:
            return false;
    }
    if (place.Value() != before) {
        MoveCard(place.Value());
    }
    return true;
}

void CTvMenu::NudgeCard(int dx, int dy, bool isRepeat)
{
    m_nCardHeld = isRepeat ? m_nCardHeld + 1 : 0;
    const int step = 2 * (m_nCardHeld < 6 ? 1 : m_nCardHeld < 18 ? 4 : m_nCardHeld < 36 ? 10 : 20); // 2 = a pixel at 1080p
    POINT moved = CTvMode::CardOffset(m_card);
    moved.x += dx * step;
    moved.y += dy * step;
    SetCardMoved(moved);
    m_nLastInput = m_nCardMovedAt = GetTickCount64();
    Render();
}

void CTvMenu::SetCardMoved(POINT moved)
{
    const int outW = m_outRect.right - m_outRect.left, outH = m_outRect.bottom - m_outRect.top;
    if (outW <= 0 || outH <= 0) {
        return;
    }
    const SIZE box = { m_elemRect.right - m_elemRect.left, m_elemRect.bottom - m_elemRect.top };
    const POINT base = CardBase(m_card, outW, outH, box, m_nCardPad);
    auto keep = [outH](LONG value, int from, int room) {
        const int at = from + MulDiv(value, outH, 2160), inside = std::clamp(at, 0, std::max(0, room));
        return at == inside ? value : static_cast<LONG>(MulDiv(inside - from, 2160, outH));
    };
    CTvMode::SetCardOffset(m_card, { keep(moved.x, base.x, outW - box.cx), keep(moved.y, base.y, outH - box.cy) });
}

void CTvMenu::HideCardHint()
{
    if (m_bCardHint && m_pOsd) {
        m_pOsd->OsdSetBitmap(kCardHintOsdName, nullptr);
    }
    m_bCardHint = false;
    DropOldCard();
    if (m_hbmCardHint) {
        DeleteObject(m_hbmCardHint);
        m_hbmCardHint = nullptr;
    }
}

void CTvMenu::RenderCardPlace()
{
    m_outRect = GetOutputRect(m_pOsd);
    const int outW = m_outRect.right - m_outRect.left, outH = m_outRect.bottom - m_outRect.top;
    if (m_lastOutput.cx != outW || m_lastOutput.cy != outH) {
        m_fCardX = -1.0f; // another size: no glide across it
    }
    m_lastOutput = { outW, outH };
    const bool seek = m_card == TvCard::Seek, paused = m_card == TvCard::Pause;
    if (!seek) {
        ReadCard(m_pMainFrame, paused);
    }
    auto draw = [&](float opacity, SIZE& size, int& padding) {
        if (!seek) {
            return DrawCard(outW, outH, paused, opacity, size, padding);
        }
        // as after one press of Right
        const REFERENCE_TIME pos = m_pMainFrame->GetPos(), dur = m_pMainFrame->GetDur();
        const REFERENCE_TIME target = std::max(pos, std::min(pos + CTvMode::Get(TvOpt::SeekStepSec) * kSecond, dur));
        return DrawSeekCard(outH, target, target - pos, opacity, size, padding);
    };
    if (m_card == TvCard::Start && !m_bCardTitle && m_cardBadges.empty() && m_strCardLine.IsEmpty() && !CardClockOn(false)) {
        m_bCardTitle = true; // all of it is off: say so, this card doesn't come then
        m_strCardTitle = TvText(L"Nothing to show");
        m_strCardSeries.Empty();
    }
    const float fade = std::clamp(m_fFade, 0.0f, 1.0f);
    const ULONGLONG now = GetTickCount64();
    const float anim = CTvMode::AnimScale();
    bool moving = false;
    // how far a change made at since is, 0 .. 1, eased out
    auto progress = [&](ULONGLONG since, float ms) {
        const float t = anim > 0.0f ? std::clamp(static_cast<float>(now - since) / (ms * anim), 0.0f, 1.0f) : 1.0f;
        moving = moving || t < 1.0f;
        return 1.0f - (1.0f - t) * (1.0f - t);
    };
    // Its size first: it says where the card and the panel go
    SIZE box = {};
    int pad = 0;
    float over = m_hbmCardOld ? progress(m_nCardOldAt, 180.0f) : 1.0f; // the old card fading out, this one in
    HBITMAP hbm = draw(fade * std::min(1.0f, over * 2.0f), box, pad);
    if (!hbm) {
        return;
    }
    m_nCardPad = pad;
    const POINT to = CardAt(m_card, outW, outH, box, pad);
    const float glide = anim > 0.0f ? 1.0f - std::exp(-static_cast<float>(std::clamp<ULONGLONG>(now - m_nCardMovedAt, 1, 50)) / (70.0f * anim)) : 1.0f;
    m_nCardMovedAt = now;
    // Goes on to where it should be, the last pixel at once
    auto follow = [&](float& at, float target) {
        at += (target - at) * glide;
        if (std::fabs(target - at) < 1.0f) {
            at = target;
        } else {
            moving = true;
        }
    };

    // The panel with the settings: in the middle, or moved out of the card's way; where there is less room than it needs, the rows scroll
    int rowOf[CardFields + 1] = {}; // the rows before each one (the time box doesn't have all of them)
    for (int i = 0; i < CardFields; i++) {
        rowOf[i + 1] = rowOf[i] + (CardHasField(i) ? 1 : 0);
    }
    const int rowCount = rowOf[CardFields];
    const int unit = std::clamp(static_cast<int>(outH / 13.0f * 0.42f * Scale(TvOpt::MenuTextPct)), 14, std::max(14, outH * 85 / 100 / (CardFields + 2)));
    const int gap = unit / 3;
    HFONT fontHead = MakeFont(unit * 45 / 100, FW_SEMIBOLD);
    HFONT fontRow = MakeFont(unit * 55 / 100, FW_NORMAL);
    HFONT fontKeys = MakeFont(unit * 34 / 100, FW_NORMAL);
    const CardPlace place = CardPlace::From(CTvMode::Get(CTvMode::CardPlaceOpt(m_card)));
    const POINT moved = CTvMode::CardOffset(m_card);
    auto pixels = [outH](int value, LPCWSTR less, LPCWSTR more) {
        const int n = MulDiv(value, outH, 2160);
        CStringW s;
        s.Format(n == 0 ? L"%d px" : TvFmt(n < 0 ? less : more), std::abs(n));
        return s;
    };
    CStringW keys;
    keys.Format(TvFmt(L"%s choose   %s%s adjust   Back done"), kArrowUpDown, kTriLeft, kTriRight);
    const CStringW head = TvText(seek ? L"Seeking" : L"Info card") + CStringW(L"   ") + kMidDot + L"   " +
                          TvText(seek ? L"Time only" : paused ? L"While paused" : L"When a file starts");
    const CStringW labels[CardFields] = { TvText(L"Vertical"), TvText(L"Horizontal"), TvText(L"Width"), TvText(L"Move left / right"), TvText(L"Move up / down"),
                                          TvText(CTvMode::Label(CardPartOpt(CardParts))), TvText(CTvMode::Label(CardPartOpt(CardParts + 1))), TvText(CTvMode::Label(CardPartOpt(CardParts + 2))),
                                          TvText(CTvMode::Label(CardPartOpt(CardParts + 3))), TvText(CTvMode::Label(CardPartOpt(CardParts + 4))), TvText(CTvMode::Label(CardPartOpt(CardParts + 5))),
                                          TvText(CTvMode::Label(CardPartOpt(CardParts + 6))), TvText(CTvMode::Label(CardPartOpt(CardParts + 7))), TvText(CTvMode::Label(CardPartOpt(CardParts + 8))),
                                          TvText(CTvMode::Label(CardPartOpt(CardParts + 9))), TvText(CTvMode::Label(CardPartOpt(CardParts + 10))), TvText(CTvMode::Label(CardPartOpt(CardParts + 11))),
                                          TvText(CTvMode::Label(CardPartOpt(CardParts + 12))), TvText(CTvMode::Label(CardPartOpt(CardParts + 13))) };
    const CStringW values[CardFields] = {
        TvText(place.bottom ? L"Bottom" : L"Top"),
        TvText(place.column == 0 ? L"Left" : place.column == 1 ? L"Center" : L"Right"),
        TvText(place.wide ? L"Wide" : L"Narrow"),
        pixels(moved.x, L"%d px left", L"%d px right"),
        pixels(moved.y, L"%d px up", L"%d px down"),
    };
    const CStringW widest[] = { TvText(L"Bottom"), TvText(L"Top"), TvText(L"Left"), TvText(L"Center"), TvText(L"Right"), TvText(L"Wide"), TvText(L"Narrow"),
                                pixels(-8888, L"%d px left", L"%d px right"), pixels(8888, L"%d px left", L"%d px right"),
                                pixels(-8888, L"%d px up", L"%d px down"), pixels(8888, L"%d px up", L"%d px down") };
    const RawText raw(true);
    HDC hdcScreen = GetDC(nullptr);
    int labelW = 0, valueW = 0;
    for (const CStringW& s : labels) {
        labelW = std::max(labelW, TextWidth(hdcScreen, fontRow, s));
    }
    for (const CStringW& s : widest) { // the panel keeps its width
        valueW = std::max(valueW, TextWidth(hdcScreen, fontRow, s));
    }
    const int arrowW = TextWidth(hdcScreen, fontRow, kTriRight) + gap;
    const int textW = std::max({ labelW + gap * 3 + valueW + arrowW * 2, TextWidth(hdcScreen, fontHead, head), TextWidth(hdcScreen, fontKeys, keys) });
    SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
    ReleaseDC(nullptr, hdcScreen);
    const int headH = unit * 9 / 10, keysH = unit * 7 / 10, margin = gap * 2 / 3, ruleH = seek ? 0 : gap; // the rule: between the place and the parts
    const int w = std::min(textW + (gap + margin) * 2, outW * 90 / 100), rowsH = unit * rowCount + ruleH, frameH = margin * 2 + headH + keysH, fullH = frameH + rowsH;
    const RECT card = { to.x - gap, to.y - gap, to.x + box.cx + gap, to.y + box.cy + gap }; // kept clear
    int side = 0, panelX = (outW - w) / 2, panelY = (outH - fullH) / 2, h = fullH;
    if (card.left < panelX + w && card.right > panelX && card.top < panelY + h && card.bottom > panelY) {
        const int above = card.top - gap, below = outH - gap - card.bottom;
        // the side it is on, unless the other one has clearly more room
        side = m_fPanelX >= 0.0f && m_nPanelSide == 1 && std::min(above, fullH) * 13 / 10 >= std::min(below, fullH) ? 1
               : m_fPanelX >= 0.0f && m_nPanelSide == 2 && std::min(below, fullH) * 13 / 10 >= std::min(above, fullH) ? 2
               : above > below ? 1 : 2;
        h = std::min(fullH, side == 1 ? above : below);
        panelY = side == 1 ? card.top - h : card.bottom;
        if (h < frameH + unit * 3) { // hardly any room above and below: beside it
            const bool left = card.left >= outW - card.right;
            side = 3;
            h = fullH;
            panelX = left ? std::max(gap, static_cast<int>(card.left) - w) : std::min(outW - gap - w, static_cast<int>(card.right));
            panelY = (outH - h) / 2;
        }
    }
    // The card glides to its place, and the panel out of its way; where they would cross they fade over instead
    if (m_bCardPlaced && m_fCardX >= 0.0f && m_fPanelX >= 0.0f) {
        const RECT path = { std::min(static_cast<LONG>(m_fCardX), to.x), std::min(static_cast<LONG>(m_fCardY), to.y),
                            std::max(static_cast<LONG>(m_fCardX), to.x) + box.cx, std::max(static_cast<LONG>(m_fCardY), to.y) + box.cy };
        const RECT goal = { panelX, panelY, panelX + w, panelY + h };
        RECT both;
        if (IntersectRect(&both, &path, &m_cardPanelRect) || IntersectRect(&both, &path, &goal)) {
            m_fCardX = -1.0f;
        }
    }
    if (m_bCardPlaced && m_fCardX >= 0.0f && m_hbmCardOld) { // it glides: nothing to fade
        DropOldCard();
        over = 1.0f;
        DeleteObject(hbm);
        hbm = draw(fade, box, pad);
        if (!hbm) {
            return;
        }
    }
    m_bCardPlaced = false;
    if (m_fCardX < 0.0f) {
        m_fCardX = static_cast<float>(to.x);
        m_fCardY = static_cast<float>(to.y);
    } else {
        follow(m_fCardX, static_cast<float>(to.x));
        follow(m_fCardY, static_cast<float>(to.y));
    }
    if (m_fPanelX < 0.0f || (side != m_nPanelSide && side != 0 && m_nPanelSide != 0) || (side == 3) != (m_nPanelSide == 3)) {
        if (m_fPanelX >= 0.0f) {
            m_nPanelJumpAt = now; // to the other side of the card
        }
        m_fPanelX = static_cast<float>(panelX);
        m_fPanelY = static_cast<float>(panelY);
        m_fPanelH = static_cast<float>(h);
    } else {
        follow(m_fPanelX, static_cast<float>(panelX));
        // both edges, so that it keeps clear of the card on the way
        float bottom = m_fPanelY + m_fPanelH;
        follow(m_fPanelY, static_cast<float>(panelY));
        follow(bottom, static_cast<float>(panelY + h));
        m_fPanelH = bottom - m_fPanelY;
    }
    m_nPanelSide = side;
    panelX = std::lround(m_fPanelX);
    panelY = std::lround(m_fPanelY);
    h = std::max(frameH + unit, static_cast<int>(std::lround(m_fPanelH)));
    m_cardPanelRect = { panelX, panelY, panelX + w, panelY + h };

    const int x = std::lround(m_fCardX), y = std::lround(m_fCardY);
    m_elemRect = { x, y, x + box.cx, y + box.cy };
    m_hitButtons.clear();
    m_hitRowsVisible = 0;
    m_hitSeekX1 = m_hitSeekX0 = 0;
    m_pOsd->OsdSetBitmap(kOsdName, hbm, nullptr, 0, x, y, false, kZOrder, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmMenu) {
        DeleteObject(m_hbmMenu);
    }
    m_hbmMenu = hbm;
    m_shown[ElemMenu].valid = false; // drawn the older way (no kept drawing)
    if (m_hbmCardOld && over < 1.0f) {
        if (HBITMAP faded = FadedCopy(m_hbmCardOld, 1.0f - over)) {
            m_pOsd->OsdSetBitmap(kCardOldOsdName, faded, nullptr, 0, m_ptCardOld.x, m_ptCardOld.y, false, kZOrder - 2, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
            if (m_hbmCardOldShown) {
                DeleteObject(m_hbmCardOldShown);
            }
            m_hbmCardOldShown = faded;
        }
    } else {
        DropOldCard();
    }

    CDibCanvas canvas(w, h);
    if (!canvas.IsValid()) {
        return;
    }
    HDC hdc = canvas.DC();
    SetBkMode(hdc, TRANSPARENT);
    FillSolid(hdc, { 0, 0, w, h }, kPanelColor);
    HGDIOBJ old = SelectObject(hdc, fontHead);
    const int rowsY = margin + headH, valueX = w - margin - gap - valueW - arrowW * 2;
    const int viewH = h - frameH, viewEnd = rowsY + viewH;
    auto rowTop = [&](int i) { return unit * rowOf[i] + (i >= CardParts ? ruleH : 0); }; // in the whole list
    {
        // the chosen row in sight, with half of its neighbours
        const float most = static_cast<float>(std::max(0, rowsH - viewH));
        float scroll = m_fCardScroll;
        scroll = std::max(scroll, static_cast<float>(rowTop(m_nCardField) + unit + unit / 2 - viewH));
        scroll = std::min(scroll, static_cast<float>(rowTop(m_nCardField) - unit / 2));
        follow(m_fCardScroll, std::clamp(scroll, 0.0f, most));
        m_fCardScroll = std::clamp(m_fCardScroll, 0.0f, most);
    }
    const int scrolled = std::lround(m_fCardScroll);
    auto rowY = [&](int i) { return rowsY + rowTop(i) - scrolled; };
    auto shown = [&](int i) { return CardHasField(i) && rowY(i) + unit > rowsY && rowY(i) < viewEnd; };
    const float focusT = m_nCardFieldFrom >= 0 ? progress(m_nCardFieldAt, 150.0f) : 1.0f, changeT = m_nCardChanged >= 0 ? progress(m_nCardChangedAt, 160.0f) : 1.0f;
    auto focusOf = [&](int i) { return i == m_nCardField ? focusT : i == m_nCardFieldFrom ? 1.0f - focusT : 0.0f; };
    {
        // the highlight and the switches first: GDI text goes on top
        const float sw = unit * 0.52f, right = static_cast<float>(w - margin - gap), left = right - sw * 1.8f; // as the menus' switches
        for (int i = 0; i < CardFields; i++) {
            if (!shown(i)) {
                continue;
            }
            const float f = focusOf(i);
            const COLORREF back = Mix(kPanelColor, kFocusColor, f);
            if (f > 0.0f) {
                const float l = static_cast<float>(margin), t = static_cast<float>(rowY(i)), r = static_cast<float>(w - margin), b = t + unit;
                canvas.FillRoundPolyAA({ { l, t }, { r, t }, { r, b }, { l, b } }, unit * 0.22f, back);
            }
            if (i < CardParts) {
                continue;
            }
            const bool on = CTvMode::IsOn(CardPartOpt(i));
            const float amount = i != m_nCardChanged ? (on ? 1.0f : 0.0f) : on ? changeT : 1.0f - changeT;
            COLORREF track = Mix(Mix(back, kTextColor, 0.22f + 0.08f * f), Mix(kFocusColor, kTextColor, f), amount);
            COLORREF knob = Mix(Mix(kTextColor, back, 0.1f), Mix(kTextColor, kFocusColor, f), amount);
            if (CardPartFaded(i)) {
                track = Mix(track, back, 0.6f);
                knob = Mix(knob, back, 0.6f);
            }
            const float cy = rowY(i) + unit / 2.0f;
            canvas.FillCircleAA(left + sw / 2, cy, sw / 2, track);
            canvas.FillCircleAA(right - sw / 2, cy, sw / 2, track);
            FillSolid(hdc, { static_cast<LONG>(left + sw / 2), static_cast<LONG>(cy - sw / 2 + 0.5f), static_cast<LONG>(right - sw / 2), static_cast<LONG>(cy + sw / 2 + 0.5f) }, track);
            canvas.FillCircleAA(left + sw / 2 + (right - left - sw) * amount, cy, sw / 2 - std::max(2.0f, sw * 0.12f), knob);
        }
    }
    if (!seek) {
        const int ruleY = rowsY + unit * CardParts + ruleH / 2 - scrolled;
        FillSolid(hdc, { margin + gap, ruleY, w - margin - gap, ruleY + std::max(1, unit / 40) }, Mix(kPanelColor, kTextColor, 0.14f));
    }
    for (int i = 0; i < CardFields; i++) {
        m_cardFieldRect[i] = {};
        if (!shown(i)) {
            continue;
        }
        const RECT r = { margin, rowY(i), w - margin, rowY(i) + unit };
        const RECT value = { valueX, r.top, r.right - gap, r.bottom };
        const float f = focusOf(i);
        const COLORREF back = Mix(kPanelColor, kFocusColor, f), ink = Mix(kDimTextColor, kFocusDimTextColor, f);
        m_cardFieldRect[i] = { panelX + r.left, panelY + std::max<LONG>(r.top, rowsY), panelX + r.right, panelY + std::min<LONG>(r.bottom, viewEnd) };
        DrawLine(hdc, fontRow, i >= CardParts && CardPartFaded(i) ? Mix(kTextColor, back, 0.6f) : kTextColor, labels[i], { r.left + gap, r.top, i >= CardParts ? w - margin - gap - unit : valueX - gap, r.bottom }, DT_LEFT);
        if (i >= CardParts) {
            continue; // its switch is drawn already
        }
        DrawLine(hdc, fontRow, ink, kTriLeft, value, DT_LEFT);
        DrawLine(hdc, fontRow, Mix(back, Mix(kDimTextColor, kTextColor, f), i == m_nCardChanged ? changeT : 1.0f), values[i], value, DT_CENTER);
        DrawLine(hdc, fontRow, ink, kTriRight, value, DT_RIGHT);
    }
    m_nCardValueX = panelX + valueX;
    // the title and the key hints over what scrolled under them
    FillSolid(hdc, { 0, 0, w, rowsY }, kPanelColor);
    FillSolid(hdc, { 0, viewEnd, w, h }, kPanelColor);
    DrawLine(hdc, fontHead, kTextColor, head, { margin + gap, margin, w - margin - gap, rowsY }, DT_LEFT);
    DrawLine(hdc, fontKeys, kDimTextColor, keys, { margin + gap, h - margin - keysH, w - margin - gap, h - margin }, DT_LEFT);
    if (rowsH > viewH) {
        const int barW = std::max(3, margin / 2), barX = w - margin + (margin - barW) / 2, thumbH = std::max(barW * 3, viewH * viewH / rowsH);
        const int thumbY = rowsY + static_cast<int>((viewH - thumbH) * m_fCardScroll / (rowsH - viewH));
        FillSolid(hdc, { barX, rowsY, barX + barW, viewEnd }, Mix(kPanelColor, kTextColor, 0.12f));
        FillSolid(hdc, { barX, thumbY, barX + barW, thumbY + thumbH }, kFocusColor);
    }
    const float panelFade = fade * (m_nPanelJumpAt ? progress(m_nPanelJumpAt, 180.0f) : 1.0f);
    m_bCardMoving = moving;
    SelectObject(hdc, old);
    canvas.ApplyRoundedAlpha(gap, static_cast<BYTE>(kPanelAlpha * panelFade + 0.5f), static_cast<BYTE>(255 * panelFade + 0.5f));
    HBITMAP hint = canvas.Detach();
    m_pOsd->OsdSetBitmap(kCardHintOsdName, hint, nullptr, 0, panelX, panelY, false, kZOrder - 1, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmCardHint) {
        DeleteObject(m_hbmCardHint);
    }
    m_hbmCardHint = hint;
    m_bCardHint = true;
}
// Beside the Menu shape page: a ring and a square to judge the shape by
void CTvMenu::RenderShapeTest()
{
    if (!m_pOsd) {
        return;
    }
    if (!m_bOpen || !OnShapePage()) {
        if (m_bShapeTestShown) {
            m_pOsd->OsdSetBitmap(kShapeTestOsdName, nullptr);
            m_bShapeTestShown = false;
            if (m_hbmShapeTest) {
                DeleteObject(m_hbmShapeTest);
                m_hbmShapeTest = nullptr;
            }
        }
        return;
    }
    const RECT out = GetOutputRect(m_pOsd);
    const int outW = out.right - out.left, outH = out.bottom - out.top;
    const int unit = std::max(16, static_cast<int>(outH / 13.0f * 0.5f * Scale(TvOpt::MenuTextPct)));
    const int size = unit * 3, pad = unit / 2, line = std::max(2, unit / 12);
    LPCWSTR caption = L"Right when this is a circle and a square";
    HFONT font = MakeFont(unit * 34 / 100, FW_NORMAL);
    int textW = 0;
    {
        HDC hdcScreen = GetDC(nullptr);
        textW = TextWidth(hdcScreen, font, caption);
        SelectObject(hdcScreen, GetStockObject(SYSTEM_FONT));
        ReleaseDC(nullptr, hdcScreen);
    }
    const int w = std::max(size * 2 + pad * 3, textW + pad * 2), h = size + pad * 2 + unit * 6 / 10;
    CDibCanvas canvas(w, h);
    if (!canvas.IsValid()) {
        return;
    }
    RECT all = { 0, 0, w, h };
    SetBkMode(canvas.DC(), TRANSPARENT);
    FillSolid(canvas.DC(), all, kPanelColor);
    const int left = (w - size * 2 - pad) / 2;
    const float r = size / 2.0f;
    canvas.FillCircleAA(left + r, pad + r, r, kTextColor);
    canvas.FillCircleAA(left + r, pad + r, r - line, kPanelColor);
    RECT square = { left + size + pad, pad, left + size * 2 + pad, pad + size };
    FillSolid(canvas.DC(), square, kTextColor);
    InflateRect(&square, -line, -line);
    FillSolid(canvas.DC(), square, kPanelColor);
    HGDIOBJ old = SelectObject(canvas.DC(), font);
    RECT rText = { pad / 2, pad + size, w - pad / 2, h };
    DrawLine(canvas.DC(), font, kDimTextColor, caption, rText, DT_CENTER);
    SelectObject(canvas.DC(), old);
    const float fade = std::clamp(m_fFade, 0.0f, 1.0f);
    canvas.ApplyRoundedAlpha(unit / 3, static_cast<BYTE>(kPanelAlpha * fade + 0.5f), static_cast<BYTE>(255 * fade + 0.5f));
    // right of the list, level with it; without room there, in the corner
    int x = m_elemRect.right + unit, y = m_elemRect.top;
    if (x + w > outW - unit / 2) {
        x = unit / 2;
        y = outH - h - unit / 2;
    }
    HBITMAP hbm = canvas.Detach();
    m_pOsd->OsdSetBitmap(kShapeTestOsdName, hbm, nullptr, 0, x, y, false, kZOrder, 0, BITMAP_USER_INTERFACE, nullptr, nullptr, nullptr);
    if (m_hbmShapeTest) {
        DeleteObject(m_hbmShapeTest);
    }
    m_hbmShapeTest = hbm;
    m_bShapeTestShown = true;
}

// The TV option changed while the menu is up: clear everything from the old place, draw in the new
void CTvMenu::SwitchOverlay()
{
    const float fade = m_fFade;
    RemoveOsd();
    ChooseOverlay();
    m_fFade = fade;
    m_lastOutput = {};
    if (m_nTickTimer) {
        StopTick(); // the tick rate depends on where it's drawn
        StartTick();
    }
}

// The overlay is drawn inside madVR (TV option "Draw the TV overlay": Inside madVR, the default)
// or in our own windows over the video (Own window, or whenever madVR isn't the renderer).
bool CTvMenu::ChooseOverlay()
{
    m_pMadVr = FindMadVrOsd(m_pMainFrame);
    // (environment MPCHC_TV_OVERLAY_WINDOW=1 forces the window, for testing without changing settings)
    const bool wantWindow = CTvMode::Get(TvOpt::OverlayMode) == 1 || !m_pMadVr ||
                            GetEnvironmentVariableW(L"MPCHC_TV_OVERLAY_WINDOW", nullptr, 0) > 0;
    HWND video = (m_pMainFrame && m_pMainFrame->m_pVideoWnd) ? m_pMainFrame->m_pVideoWnd->m_hWnd : nullptr;
    if (!video && m_pMainFrame && m_pMainFrame->GetLoadState() != MLS::LOADED) {
        video = m_pMainFrame->m_wndView.m_hWnd; // no file (the logo): the power menu draws over the empty player
    }
    if (wantWindow) {
        if (!video) {
            return false;
        }
        if (!m_pWinOsd || m_hWinOsdVideo != video) {
            m_pWinOsd.Attach(new CTvOsdWindow(video)); // starts with one reference
            m_hWinOsdVideo = video;
        }
        if (m_pMadVr) { // (it can only be made darker than Windows' SDR brightness)
            if (!m_pHdrOsd || m_pHdrOsd->Target() != m_pWinOsd || m_pHdrOsd->MadVr() != m_pMadVr) {
                m_pHdrOsd.Attach(new CTvHdrOsd(m_pWinOsd, m_pMadVr, video));
            }
            m_pRawOsd = m_pHdrOsd;
        } else {
            m_pRawOsd = m_pWinOsd;
        }
    } else {
        if (m_pMadVr && (!m_pHdrOsd || m_pHdrOsd->Target() != m_pMadVr)) {
            m_pHdrOsd.Attach(new CTvHdrOsd(m_pMadVr, m_pMadVr, video)); // starts with one reference
        }
        m_pRawOsd = m_pHdrOsd;
    }
    m_fShape = CTvShape::Factor();
    m_bShapeArea = CTvShape::HasArea();
    if (!m_pRawOsd || (m_fShape == 1.0 && !m_bShapeArea)) {
        m_fShape = 1.0;
        m_pOsd = m_pRawOsd;
    } else {
        if (!m_pShapeOsd || m_pShapeOsd->Target() != m_pRawOsd) {
            m_pShapeOsd.Attach(new CTvShapeOsd(m_pRawOsd, m_fShape, true));
        }
        m_pShapeOsd->SetFactor(m_fShape);
        m_pOsd = m_pShapeOsd.p;
    }
    m_bWindowOsd = wantWindow;
    m_lastOrigin = { LONG_MIN, LONG_MIN };
    return m_pOsd != nullptr;
}

CComPtr<IMadVROsdServices> CTvMenu::FindMadVrOsd(CMainFrame* pMainFrame)
{
    // Look for the madVR filter itself instead of going through m_pCAP: that also works
    // when madVR is added as an External Filter (no MPC-HC allocator presenter, m_pCAP == nullptr).
    CComPtr<IEnumFilters> pEnum;
    if (!pMainFrame->m_graph.m_pGB || FAILED(pMainFrame->m_graph.m_pGB->EnumFilters(&pEnum))) {
        return nullptr;
    }
    for (CComPtr<IBaseFilter> pBF; pEnum->Next(1, &pBF, nullptr) == S_OK; pBF.Release()) {
        CComQIPtr<IMadVROsdServices> pOsd = pBF;
        if (pOsd) {
            return CComPtr<IMadVROsdServices>(pOsd);
        }
    }
    return nullptr;
}

bool CTvMenu::IsTargetWindow(CMainFrame* pMainFrame, HWND hWnd)
{
    // Only keys aimed at the player itself (main frame or video area), not e.g. the playlist panel.
    if (hWnd == pMainFrame->m_hWnd) {
        return true;
    }
    HWND hView = pMainFrame->m_wndView.m_hWnd;
    return hView && (hWnd == hView || ::IsChild(hView, hWnd));
}
