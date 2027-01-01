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

#include "SubtitleLight.h"

// TV Mode: the subtitles go by the picture's shape and madVR moves them into the picture. Then the black bars are looked for here too
inline std::atomic<bool> g_subtitleFindPicture { false };

// Where the picture is between black bars that are part of the video, in the very frame that is drawn: madVR takes many seconds to believe a
// new shape, so in films that change theirs the subtitles would stay where the old one was. Works on the finished picture like CSubtitleLight.
// While a subtitle shows, it waits for the card to finish the picture, if there is time for that; else the answer is used a frame or two later.
class CSubtitlePicture
{
    static constexpr int kAcross = 64, kDown = 36; // how many places along an edge are looked at
    static constexpr float kBlack = 0.035f, kLit = 0.05f; // signal level above black
    static constexpr int kClose = 4; // pixels: the same edge
    static constexpr int kBelieve = 12; // pictures that show a new shape at one side only (the other side is dark too)

    struct Copy {
        CComPtr<IDirect3DSurface9> rows, columns, readRows, readColumns;
        CComPtr<IDirect3DQuery9> done;
        bool pending = false;
    } m_copies[3];
    CComPtr<IDirect3DDevice9> m_device;
    D3DFORMAT m_format = D3DFMT_UNKNOWN;
    CRect m_whole; // the picture with its bars, on the render target
    int m_next = 0;
    REFERENCE_TIME m_time = 0;
    bool m_started = false;
    int m_noWait = 0, m_noWaitFor = 24; // pictures without waiting, after it took too long
    REFERENCE_TIME m_lateUntil = 0, m_lateFor = 0; // or after pictures were dropped: the card has no time to spare
    REFERENCE_TIME m_dropped[3] = {}; // when the last ones were; one alone says nothing

    struct Bars { // at the two sides of one direction
        int a = 0, b = 0; // their size in pixels
        int newShape = 0, times = 0;
        std::vector<int> seen; // sizes this film had
        bool known = false;
    } m_vertical, m_horizontal;

    bool MakeSurfaces(D3DFORMAT format, const CRect& whole)
    {
        if (format == m_format && whole == m_whole) {
            return !!m_copies[0].done;
        }
        Release();
        m_format = format;
        m_whole = whole;
        if (!CSubtitleLight::CanRead(format)) {
            return false;
        }
        for (Copy& c : m_copies) {
            if (FAILED(m_device->CreateRenderTarget(kAcross, whole.Height(), format, D3DMULTISAMPLE_NONE, 0, FALSE, &c.rows, nullptr)) ||
                    FAILED(m_device->CreateRenderTarget(whole.Width(), kDown, format, D3DMULTISAMPLE_NONE, 0, FALSE, &c.columns, nullptr)) ||
                    FAILED(m_device->CreateOffscreenPlainSurface(kAcross, whole.Height(), format, D3DPOOL_SYSTEMMEM, &c.readRows, nullptr)) ||
                    FAILED(m_device->CreateOffscreenPlainSurface(whole.Width(), kDown, format, D3DPOOL_SYSTEMMEM, &c.readColumns, nullptr)) ||
                    FAILED(m_device->CreateQuery(D3DQUERYTYPE_EVENT, &c.done))) {
                for (Copy& made : m_copies) {
                    made = Copy();
                }
                return false;
            }
        }
        return true;
    }

    void Release()
    {
        for (Copy& c : m_copies) {
            c = Copy();
        }
        m_format = D3DFMT_UNKNOWN;
        m_whole.SetRectEmpty();
        m_vertical = m_horizontal = Bars();
        m_started = false;
        m_noWait = 0;
        m_noWaitFor = 24;
        m_lateUntil = m_lateFor = 0;
        std::fill(std::begin(m_dropped), std::end(m_dropped), 0);
    }

    // How many lines from this side are black from one end to the other, and if the picture begins there with a straight edge
    template <typename At> static int Black(int lines, int places, float black, const At& at, bool& edge)
    {
        int n = 0;
        auto count = [&](int line, float level) {
            int lit = 0;
            for (int i = 0; i < places; i++) {
                lit += at(line, i) > level;
            }
            return lit;
        };
        while (n < lines && count(n, black + kBlack) == 0) {
            n++;
        }
        edge = false;
        for (int i = n; i < std::min(n + 4, lines) && n > 0 && !edge; i++) { // (scaling makes it a little soft)
            edge = count(i, black + kLit) * 4 >= places;
        }
        return n;
    }

    static void Decide(Bars& bars, int a, int b, bool edgeA, bool edgeB, int lines)
    {
        const int least = std::max(4, lines / 250);
        auto known = [&](int size) {
            return std::any_of(bars.seen.begin(), bars.seen.end(), [&](int s) { return std::abs(s - size) <= kClose; });
        };
        auto set = [&](int newA, int newB) {
            bars.known = true;
            bars.times = 0;
            if (std::abs(newA - bars.a) > kClose - 1 || std::abs(newB - bars.b) > kClose - 1) { // the same one otherwise: it must not tremble
                bars.a = newA;
                bars.b = newB;
            }
            if (const int size = std::min(newA, newB); !known(size) && bars.seen.size() < 16) {
                bars.seen.push_back(size);
            }
        };
        const int both = std::min(a, b);
        if (edgeA && edgeB && both >= least && std::abs(a - b) <= (known(both) ? kClose : 2)) { // (dark scenes have straight edges too)
            set(a, b);
            return;
        }
        const int now = std::min(bars.a, bars.b);
        if (now > 0 && ((edgeA && std::abs(a - bars.a) <= kClose) || (edgeB && std::abs(b - bars.b) <= kClose))) {
            bars.times = 0;
            return; // one side is where it was; in the other bar is something (a subtitle that is part of the video), or the scene is dark there
        }
        // One side only, and the other is as dark (a night sky): a shape the film had before, or one that stays
        const int one = edgeA && a <= b ? a : edgeB && b <= a ? b : 0;
        if (one >= least) {
            if (known(one) || (std::abs(one - bars.newShape) <= kClose && ++bars.times >= kBelieve)) {
                set(one, one);
                return;
            }
            if (std::abs(one - bars.newShape) > kClose) {
                bars.newShape = one;
                bars.times = 0;
            }
        }
        if (now > 0 && both < now - kClose) { // something is in the bars
            int next = 0; // the biggest shape of this film that has room for it
            for (int s : bars.seen) {
                next = s <= both + kClose ? std::max(next, s) : next;
            }
            set(next, next);
        } else if (both < least && !bars.known) {
            set(0, 0);
        }
    }

    void Take(Copy& c)
    {
        c.pending = false;
        D3DLOCKED_RECT lr;
        const int w = m_whole.Width(), h = m_whole.Height();
        float black = 1.0f;
        bool top = false, bottom = false, left = false, right = false; // a straight edge there
        int t, b, l, r;
        if (FAILED(c.readRows->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            return;
        }
        {
            auto row = [&](int y, int x) { return CSubtitleLight::Level(m_format, static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch, x); };
            for (int x = 0; x < kAcross; x++) {
                black = std::min({ black, row(0, x), row(h - 1, x) });
            }
            black = std::min(black, 0.07f); // (16 of 255 where black is that)
            t = Black(h, kAcross, black, row, top);
            b = t == h ? h : Black(h, kAcross, black, [&](int y, int x) { return row(h - 1 - y, x); }, bottom);
        }
        c.readRows->UnlockRect();
        if (t == h || FAILED(c.readColumns->LockRect(&lr, nullptr, D3DLOCK_READONLY))) { // all black: nothing to see
            return;
        }
        {
            auto column = [&](int x, int y) { return CSubtitleLight::Level(m_format, static_cast<const BYTE*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch, x); };
            l = Black(w, kDown, black, column, left);
            r = l == w ? w : Black(w, kDown, black, [&](int x, int y) { return column(w - 1 - x, y); }, right);
        }
        c.readColumns->UnlockRect();
        // Something in the middle of black (a logo, a title) or a strip isn't the shape of a film
        const bool upright = top && bottom && std::min(t, b) >= h / 250, across = left && right && std::min(l, r) >= w / 250;
        if (l == w || (upright && across) || w > (h - 2 * std::min(t, b)) * 2.9 || w - 2 * std::min(l, r) < h * 1.15) {
            return;
        }
        Decide(m_vertical, t, b, top, bottom, h);
        Decide(m_horizontal, l, r, left, right, w);
    }

    // Those that are done, the oldest first
    void TakeDone()
    {
        for (int i = 0; i < 3; i++) {
            Copy& c = m_copies[(m_next + i) % 3];
            if (c.pending && c.done->GetData(nullptr, 0, 0) == S_OK) {
                Take(c);
            }
        }
    }

public:
    // nullptr: the device is about to go
    void SetDevice(IDirect3DDevice9* device)
    {
        if (m_device != device) {
            Release();
            m_device = device;
        }
    }

    void Forget()
    {
        if (m_format != D3DFMT_UNKNOWN) {
            Release();
        }
    }

    // The part of `picture` between the bars, in the frame that starts at this time and takes that long; empty: not known.
    // wait: a subtitle shows, so it has to be right now
    CRect Find(const CRect& picture, REFERENCE_TIME time, REFERENCE_TIME length, bool wait)
    {
        if (!m_device) {
            Forget();
            return CRect();
        }
        CComPtr<IDirect3DSurface9> target;
        D3DSURFACE_DESC desc = {};
        if (FAILED(m_device->GetRenderTarget(0, &target)) || !target || FAILED(target->GetDesc(&desc))) {
            return CRect();
        }
        const CRect whole = picture & CRect(0, 0, desc.Width, desc.Height);
        if (whole.Width() < 64 || whole.Height() < 64 || !MakeSurfaces(desc.Format, whole)) {
            return CRect();
        }
        const bool jump = !m_started || time < m_time || time - m_time > 5000000;
        if (!jump && length > 0 && time - m_time > length * 3 / 2) {
            if (m_dropped[0] > 0 && time - m_dropped[0] < 20000000 && time >= m_lateUntil) {
                m_lateFor = std::clamp<REFERENCE_TIME>(m_lateFor * 2, 100000000, 3000000000); // 10 s, up to 5 min
                m_lateUntil = time + m_lateFor;
            }
            m_dropped[0] = m_dropped[1];
            m_dropped[1] = m_dropped[2];
            m_dropped[2] = time;
        }
        m_time = time;
        m_started = true;
        if (jump) {
            m_lateUntil = 0;
            std::fill(std::begin(m_dropped), std::end(m_dropped), 0);
            for (Copy& c : m_copies) {
                c.pending = false;
            }
            m_noWait = 0;
        }
        TakeDone();
        Copy& c = m_copies[m_next];
        if (!c.pending && SUCCEEDED(m_device->StretchRect(target, &whole, c.rows, nullptr, D3DTEXF_LINEAR)) && SUCCEEDED(m_device->StretchRect(target, &whole, c.columns, nullptr, D3DTEXF_LINEAR)) &&
                SUCCEEDED(m_device->GetRenderTargetData(c.rows, c.readRows)) && SUCCEEDED(m_device->GetRenderTargetData(c.columns, c.readColumns)) && SUCCEEDED(c.done->Issue(D3DISSUE_END))) {
            c.pending = true;
            m_next = (m_next + 1) % 3;
            if (m_noWait > 0) {
                m_noWait--;
            } else if (jump || (wait && time >= m_lateUntil)) {
                // at most this much of the time a frame has, or madVR would be late
                const ULONGLONG most = jump ? 100 : std::clamp<ULONGLONG>(length * 6 / 100000, 4, 30), from = GetTickCount64();
                HRESULT hr;
                while ((hr = c.done->GetData(nullptr, 0, D3DGETDATA_FLUSH)) == S_FALSE && GetTickCount64() - from < most) {
                    Sleep(1);
                }
                if (hr == S_OK) {
                    m_noWaitFor = 24;
                } else {
                    m_noWait = m_noWaitFor;
                    m_noWaitFor = std::min(m_noWaitFor * 2, 1500);
                }
                TakeDone();
            }
        }
        if (!m_vertical.known && !m_horizontal.known) {
            return CRect();
        }
        return CRect(whole.left + m_horizontal.a, whole.top + m_vertical.a, whole.right - m_horizontal.b, whole.bottom - m_vertical.b);
    }
};
