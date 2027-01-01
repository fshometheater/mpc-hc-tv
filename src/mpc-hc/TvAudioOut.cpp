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
#include "TvAudioOut.h"
#include "TvLang.h"
#include "FGFilterLAV.h"
#include "FGManager.h"
#include "mplayerc.h"
#include "../thirdparty/MpcAudioRenderer/IMpcAudioRenderer.h"
#include "../thirdparty/MpcAudioRenderer/AudioDevice.h"
#include "LAVFilters/src/include/LAVAudioSettings.h"
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>

CComPtr<IMpcAudioRendererFilter> CTvAudioOut::s_own;
std::vector<std::pair<CStringW, CStringW>> CTvAudioOut::s_devices;
CStringW CTvAudioOut::s_other;

namespace
{
    const LPCWSTR kDot = L"  \x00B7  ";

    // The renderer hands out its own format, which its thread can replace at that very moment
    bool CopyFormat(const WAVEFORMATEX* from, WAVEFORMATEXTENSIBLE& to)
    {
        __try {
            if (!from) {
                return false;
            }
            memcpy(&to, from, sizeof(WAVEFORMATEX));
            if (to.Format.wFormatTag == WAVE_FORMAT_EXTENSIBLE && to.Format.cbSize >= 22) {
                memcpy(&to, from, sizeof(WAVEFORMATEXTENSIBLE));
            }
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    DWORD MaskOf(const WAVEFORMATEX* f)
    {
        return f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22 ? reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->dwChannelMask
               : f->nChannels == 6 || f->nChannels == 8 ? SPEAKER_LOW_FREQUENCY : 0;
    }

    // "5.1 . 48 kHz"
    CStringW FormatText(const WAVEFORMATEX* f)
    {
        if (!f || f->nChannels == 0 || f->nChannels > 32 || f->nSamplesPerSec == 0) {
            return L"";
        }
        const int lfe = (MaskOf(f) & SPEAKER_LOW_FREQUENCY) ? 1 : 0;
        CStringW s;
        s.Format(L"%d.%d%s%g kHz", f->nChannels - lfe, lfe, kDot, f->nSamplesPerSec / 1000.0);
        return s;
    }

    LPCWSTR BitstreamText(BITSTREAM_MODE mode)
    {
        switch (mode) {
            case BITSTREAM_AC3: return L"Dolby Digital";
            case BITSTREAM_EAC3: return L"Dolby Digital Plus";
            case BITSTREAM_TRUEHD: return L"Dolby TrueHD";
            case BITSTREAM_DTS: return L"DTS";
            case BITSTREAM_DTSHD: return L"DTS-HD";
            default: return L"";
        }
    }

    // What Windows mixes to on this device (its speaker setup)
    CStringW WindowsFormat(const CStringW& deviceId)
    {
        CComPtr<IMMDeviceEnumerator> devices;
        CComPtr<IMMDevice> device;
        CComPtr<IAudioClient> client;
        WAVEFORMATEX* mix = nullptr;
        CStringW s;
        if (SUCCEEDED(devices.CoCreateInstance(__uuidof(MMDeviceEnumerator))) &&
                SUCCEEDED(deviceId.IsEmpty() ? devices->GetDefaultAudioEndpoint(eRender, eConsole, &device) : devices->GetDevice(deviceId, &device)) &&
                SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) && SUCCEEDED(client->GetMixFormat(&mix)) && mix) {
            s = FormatText(mix);
            CoTaskMemFree(mix);
        }
        return s;
    }

    bool Mixes(IBaseFilter* lavAudio)
    {
        if (CComQIPtr<ILAVAudioSettings> lav = lavAudio) {
            return !!lav->GetMixingEnabled();
        }
        CFGFilterLAVAudio::Settings s;
        s.LoadSettings();
        return !!s.bMixingEnabled;
    }
}

CComPtr<IMpcAudioRendererFilter> CTvAudioOut::InGraph(IFilterGraph* graph)
{
    CComPtr<IEnumFilters> filters;
    if (graph && SUCCEEDED(graph->EnumFilters(&filters))) {
        for (CComPtr<IBaseFilter> f; filters->Next(1, &f, nullptr) == S_OK; f.Release()) {
            if (CComQIPtr<IMpcAudioRendererFilter> p = f) {
                return CComPtr<IMpcAudioRendererFilter>(p);
            }
        }
    }
    return nullptr;
}

CComPtr<IMpcAudioRendererFilter> CTvAudioOut::Target(IFilterGraph* graph)
{
    if (CComPtr<IMpcAudioRendererFilter> p = InGraph(graph)) {
        Forget(); // it had the settings from before
        return p;
    }
    if (!s_own) {
        HRESULT hr = S_OK;
        if (CUnknown* made = CFGManager::GetMpcAudioRendererInstance(nullptr, &hr)) {
            CComPtr<IUnknown> unknown(reinterpret_cast<IUnknown*>(static_cast<INonDelegatingUnknown*>(made)));
            if (SUCCEEDED(hr)) {
                unknown->QueryInterface(IID_PPV_ARGS(&s_own));
            }
        }
    }
    return s_own;
}

void CTvAudioOut::Forget()
{
    s_own.Release();
}

CStringW CTvAudioOut::Name(const CStringW& displayName)
{
    if (displayName.IsEmpty()) {
        return TvText(L"System default");
    }
    if (displayName == AUDRNDT_INTERNAL) {
        return AUDRNDT_SANEAR;
    }
    // a device of Windows: "@device:cm:{...}\Name"
    const int slash = displayName.ReverseFind(L'\\');
    return displayName.Left(1) == L"@" && slash >= 0 ? displayName.Mid(slash + 1) : displayName;
}

std::vector<CStringW> CTvAudioOut::Renderers()
{
    std::vector<CStringW> names = { Name(L""), Name(AUDRNDT_MPC), Name(AUDRNDT_INTERNAL) };
    if (Renderer() == 3) {
        s_other = AfxGetAppSettings().strAudioRendererDisplayName;
    }
    if (!s_other.IsEmpty()) {
        names.push_back(Name(s_other));
    }
    return names;
}

int CTvAudioOut::Renderer()
{
    const CStringW set = AfxGetAppSettings().strAudioRendererDisplayName;
    return set.IsEmpty() ? 0 : set == AUDRNDT_MPC ? 1 : set == AUDRNDT_INTERNAL ? 2 : 3;
}

void CTvAudioOut::SetRenderer(int index)
{
    if (index < 0 || index > 3 || index == Renderer()) {
        return;
    }
    Renderers(); // (keeps the one picked in the Options)
    auto& s = AfxGetAppSettings();
    const LPCWSTR names[] = { L"", AUDRNDT_MPC, AUDRNDT_INTERNAL, s_other };
    s.strAudioRendererDisplayName = names[index];
    s.SaveSettings();
}

bool CTvAudioOut::IsMpc()
{
    return Renderer() == 1;
}

bool CTvAudioOut::IsAsFilm(IMpcAudioRendererFilter* p, IBaseFilter* lavAudio)
{
    return p && IsMpc() && p->GetWasapiMode() == MODE_WASAPI_EXCLUSIVE && p->GetBitExactOutput() && !p->GetSystemLayoutChannels() && !Mixes(lavAudio);
}

void CTvAudioOut::SetAsFilm(IMpcAudioRendererFilter* p, IBaseFilter* lavAudio, bool on)
{
    if (!p) {
        return;
    }
    if (on) {
        if (!IsMpc()) {
            SetRenderer(1);
        }
        p->SetBitExactOutput(TRUE);
        if (CComQIPtr<ILAVAudioSettings> lav = lavAudio) {
            lav->SetMixingEnabled(FALSE); // (saved by the caller)
        } else if (Mixes(nullptr)) {
            CFGFilterLAVAudio::Settings s;
            s.LoadSettings();
            s.bMixingEnabled = FALSE;
            s.SaveSettings();
        }
    }
    p->SetSystemLayoutChannels(on ? FALSE : TRUE);
    p->SetWasapiMode(on ? MODE_WASAPI_EXCLUSIVE : MODE_WASAPI_SHARED);
    p->Apply();
}

std::vector<CStringW> CTvAudioOut::Devices()
{
    AudioDevices::deviceList_t list;
    AudioDevices::GetActiveAudioDevices(nullptr, &list, nullptr, FALSE);
    s_devices.assign(1, { TvText(L"Windows' default"), L"" });
    std::vector<CStringW> names = { s_devices[0].first };
    for (const auto& d : list) {
        s_devices.push_back({ CStringW(d.deviceName), CStringW(d.deviceId) });
        names.push_back(CStringW(d.deviceName));
    }
    return names;
}

int CTvAudioOut::Device(IMpcAudioRendererFilter* p)
{
    CString id, name;
    p->GetDeviceId(id, name);
    if (s_devices.empty()) {
        Devices();
    }
    for (size_t i = 0; i < s_devices.size(); i++) {
        if (s_devices[i].second == CStringW(id)) {
            return static_cast<int>(i);
        }
    }
    return 0; // it is gone: the default one is used
}

void CTvAudioOut::SetDevice(IMpcAudioRendererFilter* p, int index)
{
    if (index >= 0 && index < static_cast<int>(s_devices.size())) {
        p->SetDeviceId(CString(s_devices[index].second), CString(index ? s_devices[index].first : CStringW()));
    }
}

CTvAudioOut::Now CTvAudioOut::Playing(IFilterGraph* graph)
{
    Now now;
    const auto p = InGraph(graph);
    if (!p) {
        return now;
    }
    const UINT mode = p->GetMode();
    if (mode == MODE_WASAPI_EXCLUSIVE_BITSTREAM) {
        const CStringW name = BitstreamText(p->GetBitstreamMode());
        now.film = name;
        now.sent = name.IsEmpty() ? CStringW(TvText(L"Bitstream")) : CStringW(TvText(L"Bitstream")) + kDot + name;
    } else {
        WAVEFORMATEX* in = nullptr, *out = nullptr;
        p->GetStatus(&in, &out);
        WAVEFORMATEXTENSIBLE film = {}, sent = {};
        now.film = CopyFormat(in, film) ? FormatText(&film.Format) : CStringW();
        now.sent = CopyFormat(out, sent) ? FormatText(&sent.Format) : CStringW();
        if (!now.sent.IsEmpty()) {
            now.sent += CStringW(kDot) + TvText(mode == MODE_WASAPI_EXCLUSIVE ? L"straight to the device" : L"through Windows");
        }
    }
    now.windows = WindowsFormat(CStringW(p->GetCurrentDeviceId()));
    return now;
}

CStringW CTvAudioOut::Summary(IFilterGraph* graph, IBaseFilter* lavAudio)
{
    if (!IsMpc()) {
        return Name(AfxGetAppSettings().strAudioRendererDisplayName);
    }
    const auto p = Target(graph);
    return IsAsFilm(p, lavAudio) ? CStringW(TvText(L"As the film has it")) : Name(AUDRNDT_MPC);
}
