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
#include "TvAbout.h"
#include "TvMadVrVersion.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include "FGFilterLAV.h"
#include "VersionInfo.h"
#include "version_tv.h"

namespace
{
    CStringW RegText(HKEY root, LPCWSTR key, LPCWSTR name)
    {
        wchar_t buf[256] = {};
        DWORD size = sizeof(buf) - sizeof(wchar_t);
        if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &size) != ERROR_SUCCESS) {
            return L"";
        }
        return buf;
    }

    // "Windows 10 Pro 22H2 (19045)", from what Windows says about itself
    CStringW WindowsVersion()
    {
        LPCWSTR key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
        CStringW name = RegText(HKEY_LOCAL_MACHINE, key, L"ProductName");
        const CStringW build = RegText(HKEY_LOCAL_MACHINE, key, L"CurrentBuildNumber");
        const CStringW release = RegText(HKEY_LOCAL_MACHINE, key, L"DisplayVersion");
        if (_wtoi(build) >= 22000) {
            name.Replace(L"Windows 10", L"Windows 11"); // ProductName still says 10 there
        }
        if (!release.IsEmpty()) {
            name += L" " + release;
        }
        if (!build.IsEmpty()) {
            name += L" (" + build + L")";
        }
        return name;
    }

    // The graphics card driving the player's monitor with its driver's version, and that monitor's mode
    void Graphics(HWND hWnd, CStringW& card, CStringW& display)
    {
        MONITORINFOEXW mi = {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            return;
        }
        DISPLAY_DEVICEW dd = {};
        dd.cb = sizeof(dd);
        for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
            if (_wcsicmp(dd.DeviceName, mi.szDevice) != 0) {
                continue;
            }
            card = dd.DeviceString;
            CStringW key = dd.DeviceKey;
            const CStringW machine = L"\\Registry\\Machine\\";
            if (key.Left(machine.GetLength()).CompareNoCase(machine) == 0) {
                CStringW driver = RegText(HKEY_LOCAL_MACHINE, key.Mid(machine.GetLength()), L"DriverVersion");
                if (card.Find(L"NVIDIA") >= 0) { // "32.0.15.7688" is the driver NVIDIA calls 576.88
                    CStringW digits = driver;
                    digits.Remove(L'.');
                    if (digits.GetLength() >= 5) {
                        digits = digits.Right(5);
                        driver = digits.Left(3) + L"." + digits.Right(2);
                    }
                }
                if (!driver.IsEmpty()) {
                    card += L" (" + driver + L")";
                }
            }
            break;
        }
        DEVMODEW dm = {};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            display.Format(L"%lu x %lu @ %lu Hz", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency);
        }
    }
}

void CTvAbout::Build(CMainFrame* pMainFrame, const CStringW& renderer, std::vector<TvAboutLine>& lines)
{
    lines.clear();
    auto add = [&](LPCWSTR text, const CStringW& value, bool own = false) {
        if (!value.IsEmpty()) { // not installed, or not known: no row
            lines.push_back({ text, value, own });
        }
    };

    lines.push_back({ L"Player", L"" });
    add(L"MPC-HC TV", CStringW(MPC_TV_VERSION_STR) + (VersionInfo::Is64Bit() ? L" (64-bit)" : L" (32-bit)"));
    CStringW base;
    base.Format(L"%u.%u.%u", VersionInfo::GetMajorNumber(), VersionInfo::GetMinorNumber(), VersionInfo::GetPatchNumber());
    add(L"MPC-HC", base);
    add(L"Build", CStringW(VersionInfo::GetFullVersionString()));
    add(L"Built on", CStringW(VersionInfo::GetBuildDateString()));
    if (AfxGetMyApp()->IsIniValid()) {
        add(L"Settings saved in", CStringW(PathFindFileNameW(CStringW(AfxGetMyApp()->GetIniPath()))));
    } else {
        add(L"Settings saved in", L"Windows registry", true);
    }
    add(L"Website", L"github.com/fshometheater/mpc-hc-tv");
    add(L"License", L"GNU GPL v3");

    lines.push_back({ L"Components", L"" });
#ifndef MPCHC_LITE
    add(L"LAV Filters", CStringW(CFGFilterLAV::GetVersion()));
#endif
    if (CTvMadVrVersion::Detect().found) {
        add(L"madVR", CTvMadVrVersion::Summary());
    }
    add(L"Video renderer", renderer);

    lines.push_back({ L"System", L"" });
    add(L"Windows", WindowsVersion());
    CStringW card, display;
    Graphics(pMainFrame->GetSafeHwnd(), card, display);
    add(L"Graphics card", card);
    add(L"Display", display);
}
