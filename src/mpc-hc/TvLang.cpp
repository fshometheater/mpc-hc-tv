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
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
    // TV Mode's English text -> the MPC-HC string with the same meaning. Used when the language's
    // TV file has no translation for it. Only entries whose MPC-HC meaning fits every place TV Mode
    // uses the word (checked against several translations).
    struct Entry {
        LPCWSTR english;
        UINT id;
    };
    const Entry kEntries[] = {
        { L"Aspect ratio", IDS_AG_ASPECT_RATIO },
        { L"Audio", IDS_INFOBAR_AUDIO },
        { L"Blu-ray playlists", IDS_NAVIGATE_BD_PLAYLISTS },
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
    std::wstring Clean(CStringW s)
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
        return std::wstring(s.GetString());
    }

    // The printf conversions of a format string, in order ("%d|%.1f|%s"); "%%" is plain text
    std::wstring Conversions(const std::wstring& s)
    {
        std::wstring out;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] != L'%') {
                continue;
            }
            size_t j = i + 1;
            if (j < s.size() && s[j] == L'%') {
                i = j;
                continue;
            }
            while (j < s.size() && wcschr(L"-+ #0123456789.*hlLI", s[j])) {
                j++;
            }
            out += s.substr(i, (j < s.size() ? j + 1 : j) - i);
            out += L'|';
            i = j;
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

    std::wstring Upper(std::wstring s)
    {
        if (!s.empty()) {
            ::CharUpperBuffW(&s[0], static_cast<DWORD>(s.size()));
        }
        return s;
    }

    // ---- .po file (UTF-8): msgid "English" / msgstr "translation"; entries with a msgctxt, a plural or
    // the "fuzzy" flag are skipped
    std::wstring Unquote(const std::wstring& line, size_t from)
    {
        std::wstring out;
        const size_t q = line.find(L'"', from);
        if (q == std::wstring::npos) {
            return out;
        }
        for (size_t i = q + 1; i < line.size(); i++) {
            wchar_t c = line[i];
            if (c == L'"') {
                break;
            }
            if (c == L'\\' && i + 1 < line.size()) {
                c = line[++i];
                switch (c) {
                    case L'n': c = L'\n'; break;
                    case L't': c = L'\t'; break;
                    case L'r': c = L'\r'; break;
                    default: break; // \" \\ and anything else: the character itself
                }
            }
            out += c;
        }
        return out;
    }

    void ParsePo(const std::wstring& text, std::unordered_map<std::wstring, std::wstring>& out)
    {
        std::wstring id, str, ctx;
        bool fuzzy = false, plural = false, nextFuzzy = false;
        std::wstring* cur = nullptr;
        auto flush = [&]() {
            if (!id.empty() && !str.empty() && ctx.empty() && !fuzzy && !plural && id.size() < 4096 && str.size() < 4096) {
                out[id] = str;
            }
            id.clear();
            str.clear();
            ctx.clear();
            fuzzy = plural = false;
            cur = nullptr;
        };
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t end = text.find(L'\n', pos);
            if (end == std::wstring::npos) {
                end = text.size();
            }
            std::wstring line = text.substr(pos, end - pos);
            pos = end + 1;
            while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) {
                line.pop_back();
            }
            size_t s = line.find_first_not_of(L" \t");
            if (s == std::wstring::npos) {
                flush();
                continue;
            }
            if (line[s] == L'#') {
                if (line.compare(s, 2, L"#,") == 0 && line.find(L"fuzzy", s) != std::wstring::npos) {
                    if (cur && cur != &ctx) {
                        flush();
                    }
                    nextFuzzy = true;
                }
                continue;
            }
            if (line.compare(s, 8, L"msgctxt ") == 0) {
                flush();
                fuzzy = nextFuzzy;
                nextFuzzy = false;
                ctx = Unquote(line, s + 7);
                ctx += L'\x1'; // a context, even an empty one, keeps the entry out
                cur = &ctx;
            } else if (line.compare(s, 13, L"msgid_plural ") == 0) {
                plural = true;
                cur = nullptr;
            } else if (line.compare(s, 6, L"msgid ") == 0) {
                if (cur != &ctx) {
                    flush();
                    fuzzy = nextFuzzy;
                    nextFuzzy = false;
                }
                id = Unquote(line, s + 5);
                cur = &id;
            } else if (line.compare(s, 7, L"msgstr ") == 0) {
                str = Unquote(line, s + 6);
                cur = &str;
            } else if (line.compare(s, 7, L"msgstr[") == 0) {
                plural = true;
                cur = nullptr;
            } else if (line[s] == L'"' && cur) {
                *cur += Unquote(line, s);
            }
            if (pos > text.size()) {
                break;
            }
        }
        flush();
    }

    // Lang\mpcresources.de.dll -> Lang\mpc-hc-tv.de.po
    std::wstring PoPath(HINSTANCE res)
    {
        wchar_t path[MAX_PATH] = {};
        const DWORD n = ::GetModuleFileNameW(res, path, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) {
            return {};
        }
        std::wstring p(path, n);
        const size_t slash = p.find_last_of(L"\\/");
        std::wstring name = slash == std::wstring::npos ? p : p.substr(slash + 1);
        const std::wstring prefix = L"mpcresources.";
        if (name.size() <= prefix.size() + 4 || _wcsnicmp(name.c_str(), prefix.c_str(), prefix.size()) != 0 ||
                _wcsicmp(name.c_str() + name.size() - 4, L".dll") != 0) {
            return {};
        }
        const std::wstring code = name.substr(prefix.size(), name.size() - prefix.size() - 4);
        for (wchar_t c : code) {
            if (!iswalnum(c) && c != L'_' && c != L'-') {
                return {};
            }
        }
        return (slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1)) + L"mpc-hc-tv." + code + L".po";
    }

    bool ReadPo(const std::wstring& path, std::unordered_map<std::wstring, std::wstring>& out)
    {
        if (path.empty()) {
            return false;
        }
        HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return false;
        }
        LARGE_INTEGER size = {};
        std::string bytes;
        bool ok = ::GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < 8 * 1024 * 1024;
        if (ok) {
            bytes.resize(static_cast<size_t>(size.QuadPart));
            DWORD got = 0;
            ok = ::ReadFile(h, &bytes[0], static_cast<DWORD>(bytes.size()), &got, nullptr) && got == bytes.size();
        }
        ::CloseHandle(h);
        if (!ok) {
            return false;
        }
        size_t skip = (bytes.size() >= 3 && bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) ? 3 : 0;
        const int len = ::MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, static_cast<int>(bytes.size() - skip), nullptr, 0);
        if (len <= 0) {
            return false;
        }
        std::wstring text(static_cast<size_t>(len), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, static_cast<int>(bytes.size() - skip), &text[0], len);
        ParsePo(text, out);
        return true;
    }

    // One set of translations per loaded language; old sets are kept so pointers handed out stay valid.
    struct Set {
        HINSTANCE res = nullptr;
        std::unordered_map<std::wstring, std::wstring> text; // English -> translation
        std::unordered_map<std::wstring, std::wstring> caps; // the same, both in capitals
        std::unordered_map<std::wstring, std::wstring> padded; // "  On  " -> "  Ein  ", made when first asked for
    };
    std::mutex g_lock;
    std::vector<std::unique_ptr<Set>> g_sets;

    Set* Current(HINSTANCE res)
    {
        for (auto it = g_sets.rbegin(); it != g_sets.rend(); ++it) {
            if ((*it)->res == res) {
                return it->get();
            }
        }
        auto set = std::make_unique<Set>();
        set->res = res;
        ReadPo(PoPath(res), set->text);
        for (const Entry& e : kEntries) {
            if (set->text.count(e.english)) {
                continue; // the TV file has its own
            }
            const wchar_t* p = nullptr;
            const int n = ::LoadStringW(res, e.id, reinterpret_cast<LPWSTR>(&p), 0);
            if (n <= 0 || !p) {
                continue;
            }
            const std::wstring t = Clean(CStringW(p, n));
            if (t.empty() || _wcsicmp(t.c_str(), e.english) == 0 || Conversions(t) != Conversions(e.english)) {
                continue; // not translated (or English), or its placeholders differ
            }
            set->text[e.english] = t;
        }
        for (const auto& kv : set->text) {
            set->caps.emplace(Upper(kv.first), Upper(kv.second));
        }
        g_sets.push_back(std::move(set));
        return g_sets.back().get();
    }

    // "  On  ", "◀  On  ▶" (a value between its spaces or arrows), " (default)": the text inside translated
    template <class Find>
    bool Padded(const std::wstring& key, Find& find, std::wstring& out)
    {
        const wchar_t* pad = L" \x25C0\x25B6";
        const size_t a = key.find_first_not_of(pad), b = key.find_last_not_of(pad);
        if (a == std::wstring::npos) {
            return false;
        }
        const std::wstring* core = find(key.substr(a, b - a + 1));
        if (!core) {
            return false;
        }
        out = key.substr(0, a) + *core + key.substr(b + 1);
        return true;
    }

    // A text made of known pieces: as Padded, or pieces between middle dots ("SDR · 8-bit · Full").
    // True if at least one piece has a translation.
    template <class Find>
    bool Composed(const std::wstring& key, Find& find, std::wstring& out)
    {
        if (key.find(L'\x00B7') == std::wstring::npos) {
            return Padded(key, find, out);
        }
        bool any = false;
        out.clear();
        for (size_t start = 0;;) {
            const size_t dot = key.find(L'\x00B7', start);
            const std::wstring piece = key.substr(start, dot == std::wstring::npos ? std::wstring::npos : dot - start);
            std::wstring t;
            if (Padded(piece, find, t)) {
                any = true;
                out += t;
            } else {
                out += piece;
            }
            if (dot == std::wstring::npos) {
                break;
            }
            out += L'\x00B7';
            start = dot + 1;
        }
        return any;
    }

    LPCWSTR Lookup(LPCWSTR english, bool format)
    {
        if (!english || !*english) {
            return english;
        }
        const HINSTANCE res = AfxGetResourceHandle();
        if (!res || res == AfxGetInstanceHandle()) {
            return english; // the player's own (English) resources
        }
        std::lock_guard<std::mutex> lock(g_lock);
        Set* set = Current(res);
        if (set->text.empty()) {
            return english;
        }
        const std::wstring key(english);
        auto find = [set](const std::wstring& k) -> const std::wstring* {
            auto it = set->text.find(k);
            if (it != set->text.end()) {
                return &it->second;
            }
            if (AllCapitals(k.c_str())) {
                auto c = set->caps.find(k);
                if (c != set->caps.end()) {
                    return &c->second;
                }
            }
            return nullptr;
        };
        const std::wstring* found = find(key);
        if (!found && !format) {
            auto p = set->padded.find(key);
            if (p == set->padded.end()) {
                std::wstring out;
                if (!Composed(key, find, out) || set->padded.size() > 20000) {
                    return english;
                }
                p = set->padded.emplace(key, out).first;
            }
            found = &p->second;
        }
        if (!found) {
            return english;
        }
        if (format && Conversions(*found) != Conversions(key)) {
            return english;
        }
        return found->c_str();
    }
}

LPCWSTR TvText(LPCWSTR english)
{
    return Lookup(english, false);
}

LPCWSTR TvFmt(LPCWSTR englishFormat)
{
    return Lookup(englishFormat, true);
}
