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

#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

// TV Mode's options: the subtitles' brightness (%) in dark and in bright scenes. dark < 0: they don't follow the scene
inline std::atomic<int> g_subtitleSceneDark { -1 }, g_subtitleSceneBright { 100 };

// How much light the scene has, and from that how bright the subtitles are drawn. Works on a renderer's Direct3D 9 render target when the
// picture is finished on it and the subtitles are not. The picture is made small on the graphics card and read when the card is done with
// it, some frames later, so that the renderer never waits; only after a jump it does, once, or the first picture would have the old light.
class CSubtitleLight
{
    static constexpr int kW = 64, kH = 36, kMidW = 480, kMidH = 270; // in two steps: one from 4K would leave out most pixels
    static constexpr float kDark = 0.01f, kBright = 0.20f; // average light of the picture, 1 = all white, up to which a scene is dark and from which it is bright
    static constexpr float kFollow = 0.7f; // seconds a text on the screen takes for most of a change
    static constexpr float kCut = 0.10f; // pictures that differ this much on average are different scenes: no gliding then

    struct Copy {
        CComPtr<IDirect3DSurface9> small_, read;
        CComPtr<IDirect3DQuery9> done;
        bool pending = false, hdr = false;
        int age = 0;
    } m_copies[3];
    CComPtr<IDirect3DDevice9> m_device;
    CComPtr<IDirect3DSurface9> m_mid;
    D3DFORMAT m_format = D3DFMT_UNKNOWN;
    int m_next = 0;
    std::vector<float> m_cells; // signal level of the small picture, 0 .. 1 as in SDR; empty: not known
    float m_average = 0.0f; // light of the picture without its black bars
    CRect m_picture;
    int m_barX = 0, m_barY = 0; // cells at each side that are black bars in the video
    REFERENCE_TIME m_time = 0, m_drawnAt = 0;
    bool m_started = false, m_drawn = false, m_newScene = true;
    float m_share = 1.0f; // 0 = as in a dark scene, 1 = as in a bright one

    static float Half(WORD h)
    {
        const int e = (h >> 10) & 0x1F, m = h & 0x3FF;
        return (h & 0x8000) ? 0.0f : e ? std::ldexp(1.0f + m / 1024.0f, e - 15) : m / 16777216.0f;
    }

    // BT.2020 PQ as the signal level SDR has for the same light (100 cd/m2 and up = white)
    static float FromPq(float code)
    {
        const float p = std::pow(std::clamp(code, 0.0f, 1.0f), 1.0f / 78.84375f);
        const float nits = 10000.0f * std::pow(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
        return std::pow(std::min(nits / 100.0f, 1.0f), 1.0f / 2.4f);
    }

    static float Level(D3DFORMAT format, const BYTE* row, int x)
    {
        float r, g, b;
        if (format == D3DFMT_A2R10G10B10 || format == D3DFMT_A2B10G10R10) {
            const DWORD d = reinterpret_cast<const DWORD*>(row)[x];
            r = ((d >> 20) & 0x3FF) / 1023.0f, g = ((d >> 10) & 0x3FF) / 1023.0f, b = (d & 0x3FF) / 1023.0f;
            if (format == D3DFMT_A2B10G10R10) {
                std::swap(r, b);
            }
        } else if (format == D3DFMT_A16B16G16R16) {
            const WORD* p = reinterpret_cast<const WORD*>(row) + x * 4;
            r = p[0] / 65535.0f, g = p[1] / 65535.0f, b = p[2] / 65535.0f;
        } else if (format == D3DFMT_A16B16G16R16F) {
            const WORD* p = reinterpret_cast<const WORD*>(row) + x * 4;
            r = Half(p[0]), g = Half(p[1]), b = Half(p[2]);
        } else {
            const BYTE* p = row + x * 4;
            r = p[2] / 255.0f, g = p[1] / 255.0f, b = p[0] / 255.0f;
        }
        return std::clamp(0.2126f * r + 0.7152f * g + 0.0722f * b, 0.0f, 1.0f);
    }

    static float Light(float level) { return std::pow(level, 2.2f); }

    // Black bars that are part of the video are not the scene. Their edges show once the picture beside them is lit; until then, and in dark
    // scenes later, what was found last stays. Something in the bars: they are gone (films that change their shape)
    void FindBars(const std::vector<float>& cells)
    {
        const float black = cells[0];
        // the same black from one end to the other, or how much of it is lit; x: a column
        auto isBar = [&](bool x, int n) {
            for (int i = 0; i < (x ? kH : kW); i++) {
                if (std::fabs(cells[x ? i * kW + n : n * kW + i] - black) > 0.008f) {
                    return false;
                }
            }
            return true;
        };
        auto isLit = [&](bool x, int n) {
            int lit = 0;
            for (int i = 0; i < (x ? kH : kW); i++) {
                lit += cells[x ? i * kW + n : n * kW + i] > black + 0.04f;
            }
            return lit * 2 > (x ? kH : kW);
        };
        auto find = [&](bool x, int& bar) {
            const int size = x ? kW : kH, most = size * 3 / 8;
            int a = 0, b = 0;
            if (black < 0.07f) { // (16 of 255 where black is that)
                while (a < size && isBar(x, a)) {
                    a++;
                }
                while (b < size && isBar(x, size - 1 - b)) {
                    b++;
                }
            }
            const int both = std::min(a, b);
            if (both == 0) {
                bar = 0;
            } else if (std::max(a, b) <= most && std::abs(a - b) <= 1 && isLit(x, a + 1) && isLit(x, size - 2 - b)) {
                bar = std::max(a, b) + 1; // the cell at the edge has some of both
            } else if (both < bar - 2) {
                bar = both;
            }
        };
        find(false, m_barY);
        find(true, m_barX);
    }

    bool MakeSurfaces(D3DFORMAT format)
    {
        if (format == m_format) {
            return !!m_mid;
        }
        Release();
        m_format = format;
        if (format != D3DFMT_A8R8G8B8 && format != D3DFMT_X8R8G8B8 && format != D3DFMT_A2R10G10B10 && format != D3DFMT_A2B10G10R10 &&
                format != D3DFMT_A16B16G16R16 && format != D3DFMT_A16B16G16R16F) {
            return false;
        }
        for (Copy& c : m_copies) {
            if (FAILED(m_device->CreateRenderTarget(kW, kH, format, D3DMULTISAMPLE_NONE, 0, FALSE, &c.small_, nullptr)) ||
                    FAILED(m_device->CreateOffscreenPlainSurface(kW, kH, format, D3DPOOL_SYSTEMMEM, &c.read, nullptr))) {
                return false;
            }
            m_device->CreateQuery(D3DQUERYTYPE_EVENT, &c.done); // without it: read two frames later
        }
        return SUCCEEDED(m_device->CreateRenderTarget(kMidW, kMidH, format, D3DMULTISAMPLE_NONE, 0, FALSE, &m_mid, nullptr));
    }

    void Release()
    {
        for (Copy& c : m_copies) {
            c = Copy();
        }
        m_mid.Release();
        m_format = D3DFMT_UNKNOWN;
        m_cells.clear();
        m_started = m_drawn = false;
        m_newScene = true;
        m_barX = m_barY = 0;
    }

    void Take(Copy& c)
    {
        c.pending = false;
        D3DLOCKED_RECT lr;
        if (FAILED(c.read->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            return;
        }
        std::vector<float> cells(kW * kH);
        float changed = 0.0f;
        for (int y = 0; y < kH; y++) {
            const BYTE* row = static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
            for (int x = 0; x < kW; x++) {
                const float level = Level(m_format, row, x), v = c.hdr ? FromPq(level) : level;
                cells[y * kW + x] = v;
                changed += m_cells.empty() ? 0.0f : std::fabs(v - m_cells[y * kW + x]);
            }
        }
        c.read->UnlockRect();
        m_newScene = m_newScene || changed > kCut * kW * kH;
        m_cells.swap(cells);
        FindBars(m_cells);
        m_average = LightOf(m_barX, m_barY, kW - 1 - m_barX, kH - 1 - m_barY);
    }

    // The average light of these cells, both ends included
    float LightOf(int x0, int y0, int x1, int y1) const
    {
        float sum = 0.0f;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                sum += Light(m_cells[y * kW + x]);
            }
        }
        return x0 <= x1 && y0 <= y1 ? sum / ((x1 - x0 + 1) * (y1 - y0 + 1)) : 0.0f;
    }

    // The light behind this part of the screen, 0 where the picture isn't
    float Behind(const CRect& part) const
    {
        const CRect r = part & m_picture;
        if (r.IsRectEmpty()) {
            return 0.0f;
        }
        const int x0 = (r.left - m_picture.left) * kW / m_picture.Width(), x1 = (r.right - 1 - m_picture.left) * kW / m_picture.Width();
        const int y0 = (r.top - m_picture.top) * kH / m_picture.Height(), y1 = (r.bottom - 1 - m_picture.top) * kH / m_picture.Height();
        return LightOf(std::max(x0, m_barX), std::max(y0, m_barY), std::min(x1, kW - 1 - m_barX), std::min(y1, kH - 1 - m_barY));
    }

public:
    static bool On() { return g_subtitleSceneDark >= 0; }

    // nullptr: the device is about to go
    void SetDevice(IDirect3DDevice9* device)
    {
        if (m_device != device) {
            Release();
            m_device = device;
        }
    }

    // Looks at the finished picture of the frame that starts at this time. hdr: the render target has PQ
    void Measure(const CRect& picture, REFERENCE_TIME time, bool hdr)
    {
        if (!On() || !m_device) {
            if (m_mid) {
                Release();
            }
            return;
        }
        CComPtr<IDirect3DSurface9> target;
        D3DSURFACE_DESC desc = {};
        if (FAILED(m_device->GetRenderTarget(0, &target)) || !target || FAILED(target->GetDesc(&desc)) || !MakeSurfaces(desc.Format)) {
            return;
        }
        const CRect from = picture & CRect(0, 0, desc.Width, desc.Height);
        if (from.IsRectEmpty()) {
            return;
        }
        const bool jump = !m_started || time < m_time || time - m_time > 5000000;
        m_picture = from;
        m_time = time;
        m_started = true;
        for (int i = 0; i < 3; i++) { // the oldest first
            Copy& c = m_copies[(m_next + i) % 3];
            if (c.pending) {
                c.age++;
                if (jump) {
                    c.pending = false;
                } else if (c.done ? c.done->GetData(nullptr, 0, 0) == S_OK : c.age >= 2) {
                    Take(c);
                }
            }
        }
        Copy& c = m_copies[m_next];
        if (c.pending) {
            return; // the card is that far behind
        }
        if (FAILED(m_device->StretchRect(target, &from, m_mid, nullptr, D3DTEXF_LINEAR)) || FAILED(m_device->StretchRect(m_mid, nullptr, c.small_, nullptr, D3DTEXF_LINEAR)) ||
                FAILED(m_device->GetRenderTargetData(c.small_, c.read))) {
            return;
        }
        if (c.done) {
            c.done->Issue(D3DISSUE_END);
        }
        c.pending = true;
        c.hdr = hdr;
        c.age = 0;
        m_next = (m_next + 1) % 3;
        if (jump) {
            Take(c); // (locking it waits for the card)
            m_newScene = true;
        }
    }

    // What to multiply the subtitles' colors by, for a text at this place in the frame looked at last
    float Brightness(const CRect& text)
    {
        const int dark = g_subtitleSceneDark, bright = g_subtitleSceneBright;
        if (dark < 0 || m_cells.empty() || text.IsRectEmpty()) {
            return 1.0f;
        }
        // a text on something bright has to stand out from it, however dark the rest is
        const float light = std::clamp(std::max(m_average, Behind(text)), kDark, kBright);
        const auto eye = [](float v) { return std::pow(v, 1.0f / 2.2f); }; // even steps for the eye in between
        const float x = (eye(light) - eye(kDark)) / (eye(kBright) - eye(kDark)), share = x * x * (3.0f - 2.0f * x);
        const float seconds = (m_time - m_drawnAt) / 1e7f;
        if (m_newScene || !m_drawn || seconds < 0.0f || seconds > 0.3f) { // or no text was there just now
            m_share = share;
        } else {
            m_share += (share - m_share) * (1.0f - std::exp(-seconds / kFollow));
        }
        m_newScene = false;
        m_drawn = true;
        m_drawnAt = m_time;
        return (dark + (bright - dark) * m_share) / 100.0f;
    }
};
