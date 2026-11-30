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
#include "TvLang.h"
#include "resource.h"
#include <memory>
#include <mutex>
#include <vector>

namespace
{
    // TV Mode's English text -> the MPC-HC string with the same meaning. Only entries whose MPC-HC
    // meaning fits every place TV Mode uses the word (checked against several translations).
    struct Entry {
        LPCWSTR english;
        UINT id;
    };
    const Entry kEntries[] = {
        { L"Aspect ratio", IDS_AG_ASPECT_RATIO },
        { L"Audio", IDS_INFOBAR_AUDIO },
        { L"Channels", IDS_ARS_CHANNELS },
        { L"Chapter %d", IDS_AG_CHAPTER },
        { L"Chapters", IDS_NAVIGATE_CHAPTERS },
        { L"Default", IDS_AG_DEFAULT },
        { L"Exit", IDS_AG_EXIT },
        { L"Forced", IDS_SUBRESYNC_CLN_FORCED },
        { L"Format", IDS_SUBDL_DLG_FORMAT_COL },
        { L"Frame rate", IDS_AG_FRAMERATE },
        { L"Language", IDS_SUBDL_DLG_LANGUAGE_COL },
        { L"Mute", ID_VOLUME_MUTE },
        { L"Next audio track", IDS_AG_NEXT_AUDIO },
        { L"Next subtitle track", IDS_AG_NEXT_SUBTITLE },
        { L"None", IDS_AG_NONE },
        { L"Off", IDS_REPLAYGAIN_MODE_OFF },
        { L"Pause", IDS_AG_PAUSE },
        { L"Paused", IDS_CONTROLS_PAUSED },
        { L"Play", IDS_AG_PLAY },
        { L"Playback", IDS_PPAGEADVANCED_GRP_PLAYBACK },
        { L"Resolution", IDS_DVB_CHANNEL_RESOLUTION },
        { L"Sample rate", IDS_ARS_SAMPLERATE },
        { L"Separator", IDS_SUBRESYNC_SEPARATOR },
        { L"Settings", IDS_FILTER_SETTINGS_CAPTION },
        { L"Stop", IDS_AG_STOP },
        { L"Subtitle delay +", IDS_MPLAYERC_105 },
        { L"Subtitle delay -", IDS_MPLAYERC_104 },
        { L"Subtitles", IDS_INFOBAR_SUBTITLES },
        { L"Title", IDS_INFOBAR_TITLE },
        { L"Video", IDS_INFOBAR_VIDEO },
        { L"Volume down", IDS_AG_VOLUME_DOWN },
        { L"Volume up", IDS_AG_VOLUME_UP },
    };

    // "&Chapters" -> "Chapters", "(&C)" (Japanese / Chinese style) and a trailing ":" or "..." removed
    CStringW Clean(CStringW s)
    {
        const int tab = s.Find(L'\t');
        if (tab >= 0) {
            s = s.Left(tab);
        }
        for (int i = s.Find(L"(&"); i >= 0 && i + 3 < s.GetLength() && s[i + 3] == L')'; i = s.Find(L"(&")) {
            const int from = (i > 0 && s[i - 1] == L' ') ? i - 1 : i;
            s.Delete(from, i + 4 - from);
        }
        s.Replace(L"&&", L"\x1");
        s.Remove(L'&');
        s.Replace(L"\x1", L"&");
        s.Trim();
        while (!s.IsEmpty()) {
            const wchar_t last = s[s.GetLength() - 1];
            if (last == L':' || last == L'\xFF1A' || last == L'\x2026') {
                s.Delete(s.GetLength() - 1);
            } else if (s.Right(3) == L"...") {
                s.Delete(s.GetLength() - 3, 3);
            } else {
                break;
            }
            s.TrimRight();
        }
        return s;
    }

    // The % placeholders in order ("%d", "%s"...), so a translation can't break a Format call
    CStringW Placeholders(const CStringW& s)
    {
        CStringW out;
        for (int i = 0; i < s.GetLength(); i++) {
            if (s[i] == L'%') {
                int j = i + 1;
                while (j < s.GetLength() && !iswalpha(s[j]) && s[j] != L'%') {
                    j++;
                }
                if (j < s.GetLength()) {
                    out += s.Mid(i, j - i + 1);
                }
                i = j;
            }
        }
        return out;
    }

    bool AllCapitals(LPCWSTR s)
    {
        bool letter = false;
        for (; *s; s++) {
            if (iswlower(*s)) {
                return false;
            }
            letter = letter || iswupper(*s);
        }
        return letter;
    }

    // One set of translations per loaded language; old sets are kept so pointers handed out stay valid.
    struct Set {
        HINSTANCE res = nullptr;
        std::vector<CStringW> text; // empty string = use the English
        std::vector<CStringW> caps; // the same in capitals
    };
    std::mutex g_lock;
    std::vector<std::unique_ptr<Set>> g_sets;

    const Set* Current(HINSTANCE res)
    {
        if (!g_sets.empty() && g_sets.back()->res == res) {
            return g_sets.back().get();
        }
        auto set = std::make_unique<Set>();
        set->res = res;
        set->text.resize(_countof(kEntries));
        set->caps.resize(_countof(kEntries));
        for (size_t i = 0; i < _countof(kEntries); i++) {
            const wchar_t* p = nullptr;
            const int n = ::LoadStringW(res, kEntries[i].id, reinterpret_cast<LPWSTR>(&p), 0);
            if (n <= 0 || !p) {
                continue;
            }
            const CStringW t = Clean(CStringW(p, n));
            if (t.IsEmpty() || t.CompareNoCase(kEntries[i].english) == 0 ||
                    Placeholders(t) != Placeholders(kEntries[i].english)) {
                continue; // not translated (or English), or its placeholders differ
            }
            set->text[i] = t;
            CStringW caps = t;
            ::CharUpperBuffW(caps.GetBuffer(), caps.GetLength());
            caps.ReleaseBuffer();
            set->caps[i] = caps;
        }
        g_sets.push_back(std::move(set));
        return g_sets.back().get();
    }
}

LPCWSTR TvText(LPCWSTR english)
{
    if (!english || !*english) {
        return english;
    }
    const HINSTANCE res = AfxGetResourceHandle();
    if (!res || res == AfxGetInstanceHandle()) {
        return english; // the player's own (English) resources
    }
    for (size_t i = 0; i < _countof(kEntries); i++) {
        if (_wcsicmp(kEntries[i].english, english) != 0) {
            continue;
        }
        std::lock_guard<std::mutex> lock(g_lock);
        const Set* set = Current(res);
        if (set->text[i].IsEmpty()) {
            return english;
        }
        return AllCapitals(english) ? set->caps[i].GetString() : set->text[i].GetString();
    }
    return english;
}
