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
#include <mvrInterfaces.h>
#include <map>
#include <string>

class CMainFrame;

// Menu shape (Video > Menu shape): an anamorphic lens shows everything wider (or, as a vertical compression lens, lower)
// than it was drawn. madVR stretches the film for it, but not what the player draws. With a shape of 1.33 the TV menus and
// the subtitles are laid out for a screen 1.33 times as wide and squeezed into the real one, so the lens puts them right.
// Auto follows madVR's own lens setting (devices > display > screen config).
class CTvShape
{
public:
    // TvOpt::MenuShape
    enum Choice { Auto, Off, Lens125, Lens133, Custom1, Custom2, Custom3, Custom4, ChoiceCount };
    static constexpr int kCustomCount = 4;

    static double Factor();          // how much wider the menus are shown than drawn; 1 = as drawn
    static double SubtitleFactor();  // the same for the subtitles (1 when they don't follow the menus)
    static double FactorOf(int choice);
    static double MadVrFactor() { return s_madVr; } // madVR's stretch factor while its lens setting is on, else 1
    static CStringW FactorText(double factor);      // "1.33"
    static double ParseStretch(LPCWSTR text);       // madVR's text ("4 / 3", "1.25"); 0 = not understood
    static int Next(int choice);                    // the next shape in use (custom ones that aren't set are left out)
    static bool IsSet(int choice);

    static void OnMediaLoaded(CMainFrame* pMainFrame);
    static void OnCloseMedia();
    static void Apply();             // after a change: menus and subtitles take the shape over

private:
    static void CALLBACK OnTimer(HWND, UINT, UINT_PTR, DWORD);
    static UINT_PTR s_timer;
    static double s_madVr;
    static double s_menus; // what the menu was last drawn with
};

// Sits between the TV overlay and where it is drawn (madVR or the own windows): reports an output `factor` times as wide
// and squeezes the pictures and their places back into the real one.
class CTvShapeOsd : public IMadVROsdServices
{
public:
    CTvShapeOsd(IMadVROsdServices* target, double factor) : m_target(target), m_factor(factor) {}
    virtual ~CTvShapeOsd();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override;

    // IMadVROsdServices
    STDMETHODIMP OsdSetBitmap(LPCSTR name, HBITMAP leftEye, HBITMAP rightEye, COLORREF colorKey, int posX, int posY,
                              bool posRelativeToVideoRect, int zOrder, DWORD duration, DWORD flags,
                              OSDMOUSECALLBACK callback, LPVOID callbackContext, LPVOID reserved) override;
    STDMETHODIMP OsdGetVideoRects(RECT* fullOutputRect, RECT* activeVideoRect) override;
    STDMETHODIMP OsdSetRenderCallback(LPCSTR name, IOsdRenderCallback* callback, LPVOID reserved) override;
    STDMETHODIMP OsdRedrawFrame() override;

    IMadVROsdServices* Target() const { return m_target; }
    double Factor() const { return m_factor; }
    void SetFactor(double factor) { m_factor = factor; }

private:
    HBITMAP Squeeze(HBITMAP source, int posX, int& outX) const;

    LONG m_ref = 1;
    CComPtr<IMadVROsdServices> m_target;
    double m_factor;
    // the last two pictures of every element: the one on screen must stay valid until the next one is taken
    std::map<std::string, std::pair<HBITMAP, HBITMAP>> m_shown;
};
