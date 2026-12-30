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

#include <map>
#include <string>
#include <mvrInterfaces.h>

// Sits between the TV overlay and where it is drawn. While madVR sends HDR to the display it puts overlay bitmaps into that signal as
// they are, so ordinary colors would be read as PQ: white at 10,000 cd/m2, colors far too strong. Here they become what
// they are meant to be in that signal, with the white Windows gives to SDR windows on this display, or the one set for
// it (TvOpt::HdrMenuWhite). The own windows have Windows' white already: they are only made darker, where less is set.
// Otherwise the bitmaps go through untouched.
class CTvHdrOsd : public IMadVROsdServices
{
public:
    CTvHdrOsd(IMadVROsdServices* target, IMadVROsdServices* madVr, HWND hVideo);
    virtual ~CTvHdrOsd();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override;

    // IMadVROsdServices
    STDMETHODIMP OsdSetBitmap(LPCSTR name, HBITMAP leftEye, HBITMAP rightEye, COLORREF colorKey, int posX, int posY,
                              bool posRelativeToVideoRect, int zOrder, DWORD duration, DWORD flags,
                              OSDMOUSECALLBACK callback, LPVOID callbackContext, LPVOID reserved) override;
    STDMETHODIMP OsdGetVideoRects(RECT* fullOutputRect, RECT* activeVideoRect) override { return m_target->OsdGetVideoRects(fullOutputRect, activeVideoRect); }
    STDMETHODIMP OsdSetRenderCallback(LPCSTR name, IOsdRenderCallback* callback, LPVOID reserved) override { return m_target->OsdSetRenderCallback(name, callback, reserved); }
    STDMETHODIMP OsdRedrawFrame() override { return m_target->OsdRedrawFrame(); }

    IMadVROsdServices* Target() const { return m_target; }
    IMadVROsdServices* MadVr() const { return m_madVr; }

private:
    void Refresh();
    HBITMAP Convert(HBITMAP source) const;

    LONG m_ref = 1;
    CComPtr<IMadVROsdServices> m_target;
    CComPtr<IMadVROsdServices> m_madVr; // the target itself, or what is under the own windows
    const HWND m_hVideo;
    bool m_convert = false;   // madVR sends HDR now (and the own window has to be darker)
    ULONGLONG m_checkedAt = 0;
    int m_set = 0;            // the option as last seen
    float m_windowsWhite = 0.0f; // cd/m2
    ULONGLONG m_whiteAt = 0;
    float m_tableWhite = 0.0f; // what the table below is for: cd/m2, or the part of Windows' white (own windows)
    BYTE m_code[4096] = {};   // by the square root of the linear light, 1 = white
    // the last two pictures of every element: the one on screen must stay valid until the next one is taken
    std::map<std::string, std::pair<HBITMAP, HBITMAP>> m_shown;
};
