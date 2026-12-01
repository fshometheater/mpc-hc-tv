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
#include "TvPrivacy.h"
#include "mplayerc.h"
#include "Playlist.h"
#include <list>

namespace
{
    // Query parameters that carry an account's key (compared without case; also when percent-encoded
    // with the usual "-" / "_" spellings). "key" alone is too common a word to count.
    const LPCWSTR kSecretParams[] = {
        L"api_key", L"apikey", L"x-plex-token", L"x-emby-token", L"x-mediabrowser-token", L"x-emby-authorization",
        L"access_token", L"accesstoken", L"auth_token", L"authtoken", L"token", L"password", L"passwd", L"pwd",
        L"session_token", L"sessiontoken",
    };
    const LPCWSTR kHidden = L"hidden";

    bool IsSecretName(CStringW name)
    {
        name.Trim();
        if (name.Find(L'%') >= 0) {
            name.Replace(L"%2D", L"-");
            name.Replace(L"%2d", L"-");
            name.Replace(L"%5F", L"_");
            name.Replace(L"%5f", L"_");
        }
        for (LPCWSTR s : kSecretParams) {
            if (name.CompareNoCase(s) == 0) {
                return true;
            }
        }
        return false;
    }

    // Where the address part starts ("scheme://"), or -1 when the text isn't a web address
    int SchemeEnd(const CStringW& t)
    {
        const int p = t.Find(L"://");
        if (p <= 0) {
            return -1;
        }
        for (int i = 0; i < p; i++) {
            const wchar_t c = t[i];
            if (!(iswalnum(c) || c == L'+' || c == L'-' || c == L'.')) {
                return -1;
            }
        }
        return p + 3;
    }

    // Walks the secrets of a web address: fn(start, length) for each value to hide
    template <typename Fn>
    void ForEachSecret(const CStringW& t, Fn fn)
    {
        const int hostStart = SchemeEnd(t);
        if (hostStart < 0) {
            return;
        }
        // user:password@ before the host
        int hostEnd = hostStart;
        while (hostEnd < t.GetLength() && t[hostEnd] != L'/' && t[hostEnd] != L'?' && t[hostEnd] != L'#') {
            hostEnd++;
        }
        const int at = t.Mid(hostStart, hostEnd - hostStart).ReverseFind(L'@');
        if (at >= 0) {
            const int colon = t.Mid(hostStart, at).Find(L':');
            if (colon >= 0 && at - colon - 1 > 0) {
                fn(hostStart + colon + 1, at - colon - 1); // the password of user:password@
            }
        }
        // name=value pairs after "?" (and in a "#" fragment, where some players carry them too)
        int q = t.Find(L'?', hostEnd);
        const int hash = t.Find(L'#', hostEnd);
        if (q < 0) {
            q = hash;
        }
        if (q < 0) {
            return;
        }
        int i = q + 1;
        while (i <= t.GetLength()) {
            int end = i;
            while (end < t.GetLength() && t[end] != L'&' && t[end] != L';' && t[end] != L'#') {
                end++;
            }
            const int eq = t.Mid(i, end - i).Find(L'=');
            if (eq > 0 && IsSecretName(t.Mid(i, eq)) && end - (i + eq + 1) > 0) {
                fn(i + eq + 1, end - (i + eq + 1));
            }
            i = end + 1;
        }
    }
}

bool CTvPrivacy::HasSecret(LPCWSTR text)
{
    if (!text || !*text) {
        return false;
    }
    bool found = false;
    ForEachSecret(CStringW(text), [&found](int, int) { found = true; });
    return found;
}

CStringW CTvPrivacy::Redact(LPCWSTR text)
{
    CStringW t(text ? text : L"");
    std::list<std::pair<int, int>> spans;
    ForEachSecret(t, [&spans](int start, int len) { spans.emplace_front(start, len); }); // last first
    for (const auto& s : spans) {
        t = t.Left(s.first) + kHidden + t.Mid(s.first + s.second);
    }
    return t;
}

bool CTvPrivacy::IsNetworkPath(LPCWSTR text)
{
    if (!text) {
        return false;
    }
    CStringW t(text);
    t.Trim();
    if (t.GetLength() < 2) {
        return false;
    }
    if (_wcsnicmp(t, L"\\\\?\\UNC\\", 8) == 0 || _wcsnicmp(t, L"//?/UNC/", 8) == 0) {
        return true;
    }
    if ((t[0] == L'\\' || t[0] == L'/') && (t[1] == L'\\' || t[1] == L'/')) {
        // \\server\share (but not \\?\C:\ or \\.\ device paths, which are local)
        return !(t.GetLength() > 3 && (t[2] == L'?' || t[2] == L'.') && (t[3] == L'\\' || t[3] == L'/') &&
                 _wcsnicmp(t.Mid(4), L"UNC", 3) != 0);
    }
    if (_wcsnicmp(t, L"file:", 5) == 0) {
        // file:///C:/x and file:C:/x are local; file://server/share/x is not
        CStringW rest = t.Mid(5);
        rest.TrimLeft(L"/\\");
        return !(rest.GetLength() >= 2 && iswalpha(rest[0]) && rest[1] == L':');
    }
    if (iswalpha(t[0]) && t[1] == L':') {
        const wchar_t root[] = { t[0], L':', L'\\', 0 };
        return GetDriveTypeW(root) == DRIVE_REMOTE;
    }
    return false;
}

CStringW CTvPrivacy::ForQuotedCommandLine(LPCWSTR text)
{
    CStringW out;
    const CStringW t(text ? text : L"");
    const bool web = SchemeEnd(t) > 0;
    for (int i = 0; i < t.GetLength(); i++) {
        const wchar_t c = t[i];
        if (c < 0x20 || c == 0x7F) {
            continue; // line breaks and other control characters never belong in a name
        }
        if (c == L'"') {
            if (!web) {
                return L""; // a file name can't have one: something is wrong, leave it out
            }
            out += L"%22";
            continue;
        }
        out += c;
    }
    return out;
}

bool CTvPrivacy::PlaylistItemHasSecret(const CPlaylistItem& pli)
{
    if (HasSecret(pli.m_label) || HasSecret(pli.m_ydlSourceURL)) {
        return true;
    }
    for (POSITION p = pli.m_fns.GetHeadPosition(); p;) {
        if (HasSecret(pli.m_fns.GetNext(p))) {
            return true;
        }
    }
    for (POSITION p = pli.m_subs.GetHeadPosition(); p;) {
        if (HasSecret(pli.m_subs.GetNext(p))) {
            return true;
        }
    }
    return false;
}

void CTvPrivacy::PurgeStoredSecrets()
{
    auto& s = AfxGetAppSettings();
    // MPC-HC's history (recent files with their positions and tracks)
    s.MRU.ReadMediaHistory();
    std::list<CStringW> hashes;
    for (int i = 0; i < s.MRU.GetSize(); i++) {
        RecentFileEntry& r = s.MRU[i];
        bool secret = HasSecret(r.cue) || HasSecret(r.title);
        for (POSITION p = r.fns.GetHeadPosition(); p && !secret;) {
            secret = HasSecret(r.fns.GetNext(p));
        }
        for (POSITION p = r.subs.GetHeadPosition(); p && !secret;) {
            secret = HasSecret(r.subs.GetNext(p));
        }
        if (secret) {
            hashes.push_back(r.hash);
        }
    }
    if (!hashes.empty()) {
        s.MRU.RemoveEntries(hashes);
    }
    // the recent dubbing (audio) files
    bool changed = false;
    for (int i = s.MRUDub.GetSize() - 1; i >= 0; i--) {
        if (HasSecret(s.MRUDub[i])) {
            s.MRUDub.Remove(i);
            changed = true;
        }
    }
    if (changed) {
        s.MRUDub.WriteList();
    }
}
