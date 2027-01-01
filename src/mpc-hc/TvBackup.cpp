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
#include "TvBackup.h"
#include "TvLang.h"
#include "TvMadVrVersion.h"
#include "TvPrivacy.h"
#include "mplayerc.h"
#include "Profile.h"
#include "Shaders.h"
#include "version_tv.h"
#include <mvrInterfaces.h>
#include <ShlObj.h>
#include <Shlwapi.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

// The backup file, UTF-8 text, one record per line, fields separated by "|" (in a field: "\\" = \,
// "\p" = |, "\r" / "\n" = line breaks):
//   MPC-HC TV backup|1
//   created|2026-11-30 15:04   player|MPC-HC TV 0.2.1   madvr|0.92.17 test build 210
//   store|registry             (where the player kept its settings: registry or ini)
//   machine|<16 hex>           (a hash of Windows' machine id: tells a backup from another PC)
//   part|lav-audio             (a part starts; its records follow)
//   v|<type>|<section>|<name>|<value>  (a value of the player's store; type s text, d number, b binary in hex)
//   blob|<base64>              (madVR: its whole settings record)
//   file|madvr|<setting>|<path>|<base64>       (a file a madVR setting points to)
//   file|shaders|<Shaders or Shaders11>|<name>|<base64>  (a shader file)
namespace
{
    const LPCWSTR kMagic = L"MPC-HC TV backup";
    const LPCWSTR kPartKeys[] = { L"lav-audio", L"lav-video", L"lav-splitter", L"madvr", L"tv", L"keys", L"mpc-hc", L"shader-files",
                                  L"mpc-hc-history" };
    const LPCWSTR kPartNames[] = { L"LAV Audio", L"LAV Video", L"LAV Splitter", L"madVR", L"TV Mode", L"Keys and remote",
                                   L"MPC-HC settings", L"MPC-HC shader files", L"MPC-HC recent files, resume and window positions" };
    const LPCWSTR kPartNotes[] = {
        L"LAV Audio decoder settings",
        L"LAV Video decoder settings (hardware decoding, output formats)",
        L"Preferred audio and subtitle languages, which subtitles are picked",
        L"All madVR settings (every display and profile) and the files they use (3DLUTs, calibration files)",
        L"TV Mode's look, control bar, menus and behavior",
        L"MPC-HC's keys and mouse, TV Mode's remote keys and arrow actions",
        L"All other MPC-HC options, filters and shaders in use (subtitle download logins, the web interface and the downloader stay this PC's)",
        L"The shader files in the player's Shaders folders",
        L"Recent files, resume positions, window and panel positions",
    };
    static_assert(_countof(kPartKeys) == CTvBackup::PartCount && _countof(kPartNames) == CTvBackup::PartCount &&
                  _countof(kPartNotes) == CTvBackup::PartCount, "one per part");

    const LPCWSTR kLavAudio = L"Internal Filters\\LAVAudio";
    const LPCWSTR kLavVideo = L"Internal Filters\\LAVVideo";
    const LPCWSTR kLavSplitter = L"Internal Filters\\LAVSplitter";
    const LPCWSTR kTvSection = L"TvMode";
    const LPCWSTR kPendingValue = L"BackupPendingRestore"; // TvMode: the staged restore, applied at the next start
    // keys and remote: these sections, and these TvMode values (ArrowAction0..7 too)
    const LPCWSTR kKeySections[] = { L"Commands2", L"Mouse" };
    const LPCWSTR kTvKeyValues[] = { L"ExtraBackKey", L"ExtraOkKey", L"BarKey", L"HoldKeys" };
    // MPC-HC's history part: these sections, and these values of Settings (never in the settings part)
    const LPCWSTR kHistorySections[] = { L"MediaHistory", L"PlaylistHistory", L"Recent File List", L"Recent Dub List", L"Dialogs", L"Toolbars" };
    const LPCWSTR kHistoryValues[] = { L"LastWindowRect", L"LastWindowType", L"LastFullScreen", L"LastUsedPage", L"LastOpenDir",
                                       L"LastQuickOpenPath", L"LastFileSaveCopyPath", L"LastFileOpenDirPath" };
    // the store's own bookkeeping: never backed up or replaced
    const LPCWSTR kSkipRoots[] = { L"Version" };
    // values MPC-HC writes as binary (in an ini they're text, so they're recognised by name)
    const LPCWSTR kBinaryNames[] = { L"LastWindowRect", L"SpeakerToChannelMapping", L"CycleDelta", L"TargetSyncOffset", L"ControlLimit",
                                     L"MediaType", L"Format", L"UpdaterLastCheck" };
    // this PC's audio and display devices (kept on request when restoring a backup from another PC)
    const std::pair<LPCWSTR, LPCWSTR> kDeviceValues[] = {
        { L"Settings", L"AudioRendererType" }, { L"Internal Filters\\Audio Renderer", L"DeviceId" },
        { L"Filters\\MPC Audio Renderer", L"SoundDeviceId" }, { L"Filters\\MPC Audio Renderer", L"SoundDeviceName" },
        { L"Settings", L"D3D9RenderDevice" }, { L"Settings", L"FullScreenMonitorDevice" },
    };
    // always this PC's, never taken from a backup: the web interface (it opens the player to the network)
    // and the downloader the player runs for web addresses (a program it starts)
    const std::pair<LPCWSTR, LPCWSTR> kKeepValues[] = {
        { L"Settings", L"EnableWebServer" }, { L"Settings", L"WebServerPort" }, { L"Settings", L"WebServerLocalhostOnly" },
        { L"Settings", L"WebRoot" }, { L"Settings", L"WebServerCGI" }, { L"Settings", L"WebDefIndex" },
        { L"Settings", L"WebServerPrintDebugIfo" }, { L"Settings", L"YDLExePath" }, { L"Settings", L"YDLCommandLine" },
    };
    const LPCWSTR kExternalFilters = L"Filters"; // Filters\x64\0000 ...: "Path" is a filter file the player loads
    const LPCWSTR kProvidersSection = L"Settings";
    const LPCWSTR kProvidersValue = L"SubtitlesProviders"; // "<|name|user|password|enabled|0|>..."
    const ULONGLONG kMaxFileBytes = 64ull * 1024 * 1024;  // bigger files a madVR setting points to are left out
    const ULONGLONG kMaxBackupBytes = 256ull * 1024 * 1024; // bigger backup files aren't read
    // the kinds of file a madVR setting may point to that a restore writes (3DLUTs, calibration and
    // measurement files, colour profiles)
    const LPCWSTR kMadVrFileTypes[] = { L".3dlut", L".3dl", L".cube", L".cal", L".ti3", L".icc", L".icm", L".txt", L".csv" };

    const CLSID kClsidMadVr = { 0xE1A8B82A, 0x32CE, 0x4B0D, { 0xBE, 0x0D, 0xAA, 0x68, 0xC7, 0x72, 0xE4, 0x23 } };

    struct Value {
        wchar_t type; // s, d, b
        CStringW section, name, value;
    };

    template <size_t N>
    bool InList(const CStringW& s, const LPCWSTR (&list)[N])
    {
        for (LPCWSTR l : list) {
            if (s.CompareNoCase(l) == 0) {
                return true;
            }
        }
        return false;
    }

    bool IsUnder(const CStringW& section, LPCWSTR root)
    {
        const int n = static_cast<int>(wcslen(root));
        return section.CompareNoCase(root) == 0 || (section.GetLength() > n && _wcsnicmp(section, root, n) == 0 && section[n] == L'\\');
    }

    bool IsTvKey(const CStringW& name)
    {
        return InList(name, kTvKeyValues) || _wcsnicmp(name, L"ArrowAction", 11) == 0;
    }

    bool IsStorePart(int part)
    {
        return part != CTvBackup::MadVr && part != CTvBackup::ShaderFiles;
    }

    bool IsKept(const CStringW& sec, const CStringW& name)
    {
        for (const auto& k : kKeepValues) {
            if (sec.CompareNoCase(k.first) == 0 && name.CompareNoCase(k.second) == 0) {
                return true;
            }
        }
        return false;
    }

    // A plain file name from a backup: no folders, no characters Windows doesn't allow in a name, not a
    // device name; empty when nothing usable is left
    CStringW SafeFileName(const CStringW& from)
    {
        const CStringW name = from.Mid(std::max(from.ReverseFind(L'\\'), from.ReverseFind(L'/')) + 1);
        CStringW out;
        for (int i = 0; i < name.GetLength() && out.GetLength() < 120; i++) {
            const wchar_t c = name[i];
            if (c >= 0x20 && c != 0x7F && !wcschr(L"<>:\"/\\|?*", c)) {
                out += c;
            }
        }
        out.Trim(L" ");
        out.TrimRight(L". ");
        CStringW stem = out.SpanExcluding(L".");
        stem.TrimRight(L" ");
        stem.MakeUpper();
        const bool device = stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL" ||
                            (stem.GetLength() == 4 && (stem.Left(3) == L"COM" || stem.Left(3) == L"LPT") && iswdigit(stem[3]));
        return device ? CStringW() : out;
    }

    template <size_t N>
    bool HasType(const CStringW& name, const LPCWSTR (&types)[N])
    {
        return InList(CStringW(PathFindExtensionW(name)), types);
    }

    // A full path on a local drive ("C:\..."), not on another computer
    bool IsLocalFullPath(const CStringW& path)
    {
        return path.GetLength() > 3 && iswalpha(path[0]) && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/') &&
               !CTvPrivacy::IsNetworkPath(path);
    }

    // A value naming a place on another computer (also inside a list such as "subtitles;\\server\subs")
    bool HasNetworkPath(const CStringW& value)
    {
        int pos = 0;
        CStringW piece = value.Tokenize(L";|,\r\n\t", pos);
        while (pos >= 0) {
            piece.Trim(L" \"'<>");
            if (CTvPrivacy::IsNetworkPath(piece)) {
                return true;
            }
            piece = value.Tokenize(L";|,\r\n\t", pos);
        }
        return false;
    }

    // An external filter's file the player may load: an existing .ax / .dll on a local drive
    bool IsLocalFilterFile(const CStringW& path)
    {
        static const LPCWSTR types[] = { L".ax", L".dll" };
        return IsLocalFullPath(path) && HasType(path, types) && PathFileExistsW(path) && !PathIsDirectoryW(path);
    }

    CStringW Esc(const CStringW& s)
    {
        CStringW o;
        for (int i = 0; i < s.GetLength(); i++) {
            switch (s[i]) {
                case L'\\': o += L"\\\\"; break;
                case L'|': o += L"\\p"; break;
                case L'\r': o += L"\\r"; break;
                case L'\n': o += L"\\n"; break;
                default: o += s[i];
            }
        }
        return o;
    }

    CStringW Unesc(const CStringW& s)
    {
        CStringW o;
        for (int i = 0; i < s.GetLength(); i++) {
            if (s[i] == L'\\' && i + 1 < s.GetLength()) {
                const wchar_t c = s[++i];
                o += c == L'p' ? L'|' : c == L'r' ? L'\r' : c == L'n' ? L'\n' : c;
            } else {
                o += s[i];
            }
        }
        return o;
    }

    std::vector<CStringW> Fields(const CStringW& line)
    {
        std::vector<CStringW> f;
        int start = 0;
        for (int i = 0; i <= line.GetLength(); i++) {
            if (i == line.GetLength() || line[i] == L'|') {
                f.push_back(Unesc(line.Mid(start, i - start)));
                start = i + 1;
            }
        }
        return f;
    }

    CStringW Rec(std::initializer_list<CStringW> fields)
    {
        CStringW l;
        bool first = true;
        for (const CStringW& f : fields) {
            if (!first) {
                l += L'|';
            }
            first = false;
            l += Esc(f);
        }
        return l;
    }

    CStringW Hex(const BYTE* d, size_t n)
    {
        CStringW o;
        for (size_t i = 0; i < n; i++) {
            o.AppendFormat(L"%02X", d[i]);
        }
        return o;
    }

    std::vector<BYTE> Unhex(const CStringW& s)
    {
        std::vector<BYTE> o;
        for (int i = 0; i + 1 < s.GetLength(); i += 2) {
            o.push_back(static_cast<BYTE>(wcstoul(s.Mid(i, 2), nullptr, 16)));
        }
        return o;
    }

    CStringW Base64(const BYTE* d, DWORD n)
    {
        DWORD chars = 0;
        CryptBinaryToStringW(d, n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars);
        CStringW o;
        if (chars && CryptBinaryToStringW(d, n, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, o.GetBuffer(chars), &chars)) {
            o.ReleaseBuffer(chars);
        } else {
            o.ReleaseBuffer(0);
        }
        return o;
    }

    std::vector<BYTE> Unbase64(const CStringW& s)
    {
        DWORD n = 0;
        std::vector<BYTE> o;
        if (CryptStringToBinaryW(s, s.GetLength(), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr) && n) {
            o.resize(n);
            if (!CryptStringToBinaryW(s, s.GetLength(), CRYPT_STRING_BASE64, o.data(), &n, nullptr, nullptr)) {
                o.clear();
            }
        }
        return o;
    }

    bool ReadFileBytes(const CStringW& path, std::vector<BYTE>& data, ULONGLONG maxBytes = kMaxFileBytes)
    {
        CFile f;
        if (!f.Open(path, CFile::modeRead | CFile::shareDenyWrite | CFile::typeBinary)) {
            return false;
        }
        const ULONGLONG size = f.GetLength();
        if (size > maxBytes) {
            return false;
        }
        data.resize(static_cast<size_t>(size));
        return !size || f.Read(data.data(), static_cast<UINT>(size)) == size;
    }

    bool WriteFileBytes(const CStringW& path, const std::vector<BYTE>& data)
    {
        const int slash = path.ReverseFind(L'\\');
        if (slash > 0) {
            SHCreateDirectoryExW(nullptr, path.Left(slash), nullptr);
        }
        CFile f;
        if (!f.Open(path, CFile::modeCreate | CFile::modeWrite | CFile::typeBinary)) {
            return false;
        }
        try {
            if (!data.empty()) {
                f.Write(data.data(), static_cast<UINT>(data.size()));
            }
            f.Close();
        } catch (CException* e) {
            e->Delete();
            return false;
        }
        return true;
    }

    // The file at path (a local one) has exactly this content
    bool SameFile(const CStringW& path, const std::vector<BYTE>& data)
    {
        std::vector<BYTE> now;
        return IsLocalFullPath(path) && PathFileExistsW(path) && ReadFileBytes(path, now, data.size()) && now == data;
    }

    // A file put into folder under name; left as it is when it's already there unchanged, never written
    // over another file. false: couldn't (no rights, or another file is there)
    bool PutFile(const CStringW& folder, const CStringW& name, const std::vector<BYTE>& data, bool& unchanged)
    {
        const CStringW path = folder + L"\\" + name;
        unchanged = SameFile(path, data);
        if (unchanged) {
            return true;
        }
        return !PathFileExistsW(path) && WriteFileBytes(path, data);
    }

    CStringW Sha256Short(const BYTE* d, ULONG n)
    {
        CStringW out;
        BCRYPT_ALG_HANDLE alg = nullptr;
        BYTE digest[32];
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
            if (BCRYPT_SUCCESS(BCryptHash(alg, nullptr, 0, const_cast<BYTE*>(d), n, digest, sizeof(digest)))) {
                out = Hex(digest, 8);
            }
            BCryptCloseAlgorithmProvider(alg, 0);
        }
        return out;
    }

    // Tells PCs apart without naming them: a short hash of Windows' machine id
    CStringW MachineId()
    {
        wchar_t guid[64] = {};
        DWORD bytes = sizeof(guid);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                         nullptr, guid, &bytes) != ERROR_SUCCESS) {
            return L"";
        }
        CStringW salted = CStringW(L"MPC-HC TV backup|") + guid;
        return Sha256Short(reinterpret_cast<const BYTE*>(salted.GetString()), static_cast<ULONG>(salted.GetLength() * sizeof(wchar_t)));
    }

    // "<|name|user|password|enabled|0|>..." -> name -> its fields
    std::map<CStringW, std::vector<CStringW>> ParseProviders(const CStringW& s)
    {
        std::map<CStringW, std::vector<CStringW>> out;
        int pos = 0;
        while ((pos = s.Find(L"<|", pos)) >= 0) {
            const int end = s.Find(L"|>", pos + 2);
            if (end < 0) {
                break;
            }
            std::vector<CStringW> f;
            const CStringW body = s.Mid(pos + 2, end - pos - 2);
            int start = 0;
            for (int i = 0; i <= body.GetLength(); i++) {
                if (i == body.GetLength() || body[i] == L'|') {
                    f.push_back(body.Mid(start, i - start));
                    start = i + 1;
                }
            }
            if (!f.empty()) {
                out[f[0]] = f;
            }
            pos = end + 2;
        }
        return out;
    }

    // The providers with their logins blanked (fromCurrent: filled in from this PC's, by provider)
    CStringW ProvidersWithLogins(const CStringW& s, const std::map<CStringW, std::vector<CStringW>>* fromCurrent)
    {
        CStringW out;
        int pos = 0;
        while ((pos = s.Find(L"<|", pos)) >= 0) {
            const int end = s.Find(L"|>", pos + 2);
            if (end < 0) {
                break;
            }
            std::vector<CStringW> f = ParseProviders(s.Mid(pos, end + 2 - pos)).begin()->second;
            while (f.size() < 3) {
                f.push_back(L"");
            }
            f[1].Empty();
            f[2].Empty();
            if (fromCurrent) {
                const auto it = fromCurrent->find(f[0]);
                if (it != fromCurrent->end() && it->second.size() >= 3) {
                    f[1] = it->second[1];
                    f[2] = it->second[2];
                }
            }
            out += L"<|";
            for (size_t i = 0; i < f.size(); i++) {
                out += f[i] + L"|";
            }
            out += L">";
            pos = end + 2;
        }
        return out;
    }

    bool IsRegistry(CProfile& p)
    {
        return p.GetSettingsLocation() == SETS_REGISTRY;
    }

    // The store a section lives in (portable mode keeps MediaHistory in a file of its own)
    CProfile& StoreFor(const CStringW& section)
    {
        auto& hist = AfxGetMyApp()->m_HistoryProfile;
        return (hist && IsUnder(section, L"MediaHistory")) ? *hist : AfxGetProfile();
    }

    bool ReadOne(CProfile& p, const CStringW& sec, const CStringW& name, Value& v)
    {
        v = { L's', sec, name, L"" };
        if (!p.HasEntry(sec, name)) {
            return false;
        }
        if (!IsRegistry(p)) {
            if (!p.ReadString(sec, name, v.value)) {
                return false;
            }
            if (InList(name, kBinaryNames)) {
                BYTE* d = nullptr;
                unsigned n = 0;
                if (p.ReadBinary(sec, name, &d, n) && n) {
                    v.type = L'b';
                    v.value = Hex(d, n);
                }
                delete[] d;
            }
            return true;
        }
        int i = 0;
        BYTE* d = nullptr;
        unsigned n = 0;
        bool ok = true;
        if (p.ReadString(sec, name, v.value)) {
        } else if (p.ReadInt(sec, name, i)) {
            v.type = L'd';
            v.value.Format(L"%d", i);
        } else if (p.ReadBinary(sec, name, &d, n)) {
            v.type = L'b';
            v.value = Hex(d, n);
        } else {
            ok = false;
        }
        delete[] d;
        return ok;
    }

    // All values under root (the section and its subsections) that want() accepts, with their types
    void Collect(CProfile& p, const CStringW& root, const std::function<bool(const CStringW&, const CStringW&)>& want, std::vector<Value>& out)
    {
        if (!IsRegistry(p)) {
            ProfileMap tree;
            p.ReadSectionTree(root, tree);
            for (const auto& sec : tree) {
                for (const auto& kv : sec.second) {
                    Value v;
                    if (!kv.first.IsEmpty() && want(sec.first, kv.first) && ReadOne(p, sec.first, kv.first, v)) {
                        out.push_back(v);
                    }
                }
            }
            return;
        }
        std::vector<CStringW> pending = { root };
        while (!pending.empty()) {
            const CStringW sec = pending.back();
            pending.pop_back();
            std::vector<CStringW> names;
            p.EnumValueNames(sec, names);
            for (const CStringW& name : names) {
                Value v;
                if (!name.IsEmpty() && want(sec, name) && ReadOne(p, sec, name, v)) {
                    out.push_back(v);
                }
            }
            std::vector<CStringW> subs;
            p.EnumSectionNames(sec, subs);
            for (const CStringW& sub : subs) {
                pending.push_back(sec + L"\\" + sub);
            }
        }
    }

    bool InMpcPart(const CStringW& sec, const CStringW& name)
    {
        if (IsUnder(sec, kLavAudio) || IsUnder(sec, kLavVideo) || IsUnder(sec, kLavSplitter)) {
            return false; // their own parts
        }
        return !(sec.CompareNoCase(L"Settings") == 0 && InList(name, kHistoryValues));
    }

    bool MpcRoot(const CStringW& root)
    {
        return !(InList(root, kSkipRoots) || InList(root, kHistorySections) || InList(root, kKeySections) || root.CompareNoCase(kTvSection) == 0);
    }

    void CollectPartAll(int part, std::vector<Value>& out);

    // A value a part covers (the same split as CollectPart's); the staged restore's own value is in none
    bool BelongsToPart(int part, const CStringW& sec, const CStringW& name)
    {
        if (sec.CompareNoCase(kTvSection) == 0 && name.CompareNoCase(kPendingValue) == 0) {
            return false;
        }
        switch (part) {
            case CTvBackup::LavAudio:
                return IsUnder(sec, kLavAudio);
            case CTvBackup::LavVideo:
                return IsUnder(sec, kLavVideo);
            case CTvBackup::LavSplitter:
                return IsUnder(sec, kLavSplitter);
            case CTvBackup::Tv:
                return IsUnder(sec, kTvSection) && !IsTvKey(name);
            case CTvBackup::Keys:
                for (LPCWSTR s : kKeySections) {
                    if (IsUnder(sec, s)) {
                        return true;
                    }
                }
                return sec.CompareNoCase(kTvSection) == 0 && IsTvKey(name);
            case CTvBackup::Mpc:
                return MpcRoot(sec.SpanExcluding(L"\\")) && InMpcPart(sec, name);
            case CTvBackup::MpcHistory:
                for (LPCWSTR s : kHistorySections) {
                    if (IsUnder(sec, s)) {
                        return true;
                    }
                }
                return sec.CompareNoCase(L"Settings") == 0 && InList(name, kHistoryValues);
        }
        return false;
    }

    void CollectPart(int part, std::vector<Value>& out)
    {
        CollectPartAll(part, out);
        // never in a backup: this PC's web interface and downloader, and anything with an access key or
        // password in it
        out.erase(std::remove_if(out.begin(), out.end(), [](const Value& v) {
            return IsKept(v.section, v.name) || CTvPrivacy::HasSecret(v.value);
        }), out.end());
    }

    void CollectPartAll(int part, std::vector<Value>& out)
    {
        CProfile& p = AfxGetProfile();
        const auto all = [](const CStringW&, const CStringW&) { return true; };
        switch (part) {
            case CTvBackup::LavAudio:
                Collect(p, kLavAudio, all, out);
                break;
            case CTvBackup::LavVideo:
                Collect(p, kLavVideo, all, out);
                break;
            case CTvBackup::LavSplitter:
                Collect(p, kLavSplitter, all, out);
                break;
            case CTvBackup::Tv:
                Collect(p, kTvSection, [](const CStringW&, const CStringW& name) {
                    return name.CompareNoCase(kPendingValue) != 0 && !IsTvKey(name);
                }, out);
                break;
            case CTvBackup::Keys:
                for (LPCWSTR sec : kKeySections) {
                    Collect(p, sec, all, out);
                }
                Collect(p, kTvSection, [](const CStringW& sec, const CStringW& name) {
                    return sec.CompareNoCase(kTvSection) == 0 && IsTvKey(name);
                }, out);
                break;
            case CTvBackup::Mpc: {
                std::vector<CStringW> roots;
                p.EnumRootSectionNames(roots);
                for (const CStringW& root : roots) {
                    if (MpcRoot(root)) {
                        Collect(p, root, InMpcPart, out);
                    }
                }
                for (Value& v : out) {
                    if (v.section.CompareNoCase(kProvidersSection) == 0 && v.name.CompareNoCase(kProvidersValue) == 0) {
                        v.value = ProvidersWithLogins(v.value, nullptr); // no logins in a backup
                    }
                }
                break;
            }
            case CTvBackup::MpcHistory:
                for (LPCWSTR sec : kHistorySections) {
                    Collect(StoreFor(sec), sec, all, out);
                }
                Collect(p, L"Settings", [](const CStringW& sec, const CStringW& name) {
                    return sec.CompareNoCase(L"Settings") == 0 && InList(name, kHistoryValues);
                }, out);
                break;
        }
    }

    // The shader files: (Shaders or Shaders11, file name) -> full path
    std::vector<std::pair<std::pair<CStringW, CStringW>, CStringW>> ShaderFileList()
    {
        std::vector<std::pair<std::pair<CStringW, CStringW>, CStringW>> out;
        const std::pair<LPCWSTR, CStringW> dirs[] = { { L"Shaders", ShaderList::GetShadersDir() }, { L"Shaders11", ShaderList::GetShadersDir11() } };
        for (const auto& d : dirs) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(d.second + L"\\*", &fd);
            if (h == INVALID_HANDLE_VALUE) {
                continue;
            }
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    out.push_back({ { d.first, fd.cFileName }, d.second + L"\\" + fd.cFileName });
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        return out;
    }

    CStringW ShaderDir(const CStringW& area)
    {
        return area.CompareNoCase(L"Shaders11") == 0 ? ShaderList::GetShadersDir11() : ShaderList::GetShadersDir();
    }

    // madVR's settings interface: the one in the playing graph, else a madVR made just for this
    CComQIPtr<IMadVRSettings> MadVrSettings(IUnknown* madVr)
    {
        CComQIPtr<IMadVRSettings> s(madVr);
        if (!s) {
            CComPtr<IUnknown> made;
            if (SUCCEEDED(made.CoCreateInstance(kClsidMadVr, nullptr, CLSCTX_INPROC_SERVER))) {
                s = made;
            }
        }
        return s;
    }

    // madVR's text settings that point to an existing file (3DLUTs, calibration / measurement files):
    // setting path -> file
    void MadVrFiles(IMadVRSettings2* s, const CStringW& path, int depth, std::vector<std::pair<CStringW, CStringW>>& out)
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
            if (_wcsicmp(type, L"string") != 0) {
                continue;
            }
            const CStringW full = path.IsEmpty() ? CStringW(id) : path + L"\\" + id;
            wchar_t value[MAX_PATH * 2] = {};
            int len = _countof(value);
            if (s->SettingsGetString(full, value, &len) && value[0] && !PathIsRelativeW(value) && PathFileExistsW(value) && !PathIsDirectoryW(value)) {
                out.emplace_back(full, value);
            }
        }
        for (int i = 0;; i++) {
            wchar_t id[256], name[512], type[64];
            int a = _countof(id), b = _countof(name), c = _countof(type);
            if (!s->SettingsEnumFolders(path, i, id, name, type, &a, &b, &c)) {
                break;
            }
            MadVrFiles(s, path.IsEmpty() ? CStringW(id) : path + L"\\" + id, depth + 1, out);
        }
    }

    const LPCWSTR kMadVrTops[] = { L"rendering", L"processing", L"scalingParent", L"scaling", L"devices", L"settings", L"general", L"config", L"folders", L"keys" };

    // All of madVR's text settings: setting path -> value
    void MadVrStrings(IMadVRSettings2* s, const CStringW& path, int depth, std::map<CStringW, CStringW>& out)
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
            if (_wcsicmp(type, L"string") == 0) {
                const CStringW full = path + L"\\" + id;
                wchar_t value[MAX_PATH * 2] = {};
                int len = _countof(value);
                if (s->SettingsGetString(full, value, &len)) {
                    out[full] = value;
                }
            }
        }
        for (int i = 0;; i++) {
            wchar_t id[256], name[512], type[64];
            int a = _countof(id), b = _countof(name), c = _countof(type);
            if (!s->SettingsEnumFolders(path, i, id, name, type, &a, &b, &c)) {
                break;
            }
            MadVrStrings(s, path + L"\\" + id, depth + 1, out);
        }
    }

    std::map<CStringW, CStringW> MadVrStrings(IMadVRSettings* s)
    {
        std::map<CStringW, CStringW> out;
        if (CComQIPtr<IMadVRSettings2> s2 = s) {
            for (LPCWSTR top : kMadVrTops) {
                MadVrStrings(s2, top, 0, out);
            }
        }
        return out;
    }

    std::vector<CStringW> ReadLines(const CStringW& path)
    {
        std::vector<CStringW> lines;
        std::vector<BYTE> data;
        if (!ReadFileBytes(path, data, kMaxBackupBytes)) {
            return lines;
        }
        size_t start = (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) ? 3 : 0;
        for (size_t i = start; i <= data.size(); i++) {
            if (i == data.size() || data[i] == '\n') {
                size_t end = i;
                if (end > start && data[end - 1] == '\r') {
                    end--;
                }
                const int n = static_cast<int>(end - start);
                CStringW line;
                if (n > 0) {
                    const char* p = reinterpret_cast<const char*>(data.data()) + start;
                    const int wn = MultiByteToWideChar(CP_UTF8, 0, p, n, nullptr, 0);
                    MultiByteToWideChar(CP_UTF8, 0, p, n, line.GetBuffer(wn), wn);
                    line.ReleaseBuffer(wn);
                }
                lines.push_back(line);
                start = i + 1;
            }
        }
        return lines;
    }

    bool WriteLines(const CStringW& path, const std::vector<CStringW>& lines)
    {
        std::vector<BYTE> out;
        for (const CStringW& l : lines) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, l, l.GetLength(), nullptr, 0, nullptr, nullptr);
            const size_t at = out.size();
            out.resize(at + n + 2);
            WideCharToMultiByte(CP_UTF8, 0, l, l.GetLength(), reinterpret_cast<char*>(out.data() + at), n, nullptr, nullptr);
            out[at + n] = '\r';
            out[at + n + 1] = '\n';
        }
        return WriteFileBytes(path, out);
    }

    int PartIndex(const CStringW& key)
    {
        for (int i = 0; i < CTvBackup::PartCount; i++) {
            if (key.CompareNoCase(kPartKeys[i]) == 0) {
                return i;
            }
        }
        return -1;
    }

    bool IsValueLine(const CStringW& l)
    {
        return l.GetLength() > 1 && l[0] == L'v' && l[1] == L'|';
    }

    // Removes what a part covers from the store (so a restored part is exactly what was backed up)
    void ClearPart(int part)
    {
        CProfile& p = AfxGetProfile();
        auto clearTvValues = [&](bool keys) {
            std::vector<CStringW> names;
            p.EnumValueNames(kTvSection, names);
            for (const CStringW& n : names) {
                if (IsTvKey(n) == keys && n.CompareNoCase(kPendingValue) != 0) {
                    p.DeleteValue(kTvSection, n);
                }
            }
        };
        switch (part) {
            case CTvBackup::LavAudio:
                p.DeleteSection(kLavAudio);
                break;
            case CTvBackup::LavVideo:
                p.DeleteSection(kLavVideo);
                break;
            case CTvBackup::LavSplitter:
                p.DeleteSection(kLavSplitter);
                break;
            case CTvBackup::Tv:
                clearTvValues(false);
                break;
            case CTvBackup::Keys:
                for (LPCWSTR sec : kKeySections) {
                    p.DeleteSection(sec);
                }
                clearTvValues(true);
                break;
            case CTvBackup::Mpc: {
                std::vector<CStringW> roots;
                p.EnumRootSectionNames(roots);
                for (const CStringW& root : roots) {
                    if (!MpcRoot(root)) {
                        continue;
                    }
                    if (root.CompareNoCase(L"Internal Filters") != 0 && root.CompareNoCase(L"Settings") != 0) {
                        p.DeleteSection(root);
                        continue;
                    }
                    // these two share their section with other parts: only what belongs to this one
                    std::vector<CStringW> names;
                    p.EnumValueNames(root, names);
                    for (const CStringW& n : names) {
                        if (InMpcPart(root, n)) {
                            p.DeleteValue(root, n);
                        }
                    }
                    std::vector<CStringW> subs;
                    p.EnumSectionNames(root, subs);
                    for (const CStringW& sub : subs) {
                        const CStringW sec = root + L"\\" + sub;
                        if (InMpcPart(sec, L"")) {
                            p.DeleteSection(sec);
                        }
                    }
                }
                break;
            }
            case CTvBackup::MpcHistory:
                for (LPCWSTR sec : kHistorySections) {
                    StoreFor(sec).DeleteSection(sec);
                }
                for (LPCWSTR n : kHistoryValues) {
                    p.DeleteValue(L"Settings", n);
                }
                break;
        }
    }

    void Put(const Value& v, bool fromIni)
    {
        CProfile& p = StoreFor(v.section);
        if (v.type == L'd') {
            p.WriteInt(v.section, v.name, _wtoi(v.value));
        } else if (v.type == L'b') {
            const std::vector<BYTE> b = Unhex(v.value);
            if (!b.empty()) {
                p.WriteBinary(v.section, v.name, b.data(), static_cast<unsigned>(b.size()));
            }
        } else {
            // from an ini everything is text: whole numbers go into the registry as numbers, as MPC-HC's
            // own move between ini and registry does (CProfile::WriteSectionTree)
            wchar_t* end = nullptr;
            const long number = wcstol(v.value, &end, 10);
            if (fromIni && IsRegistry(p) && !v.value.IsEmpty() && end && *end == L'\0') {
                p.WriteInt(v.section, v.name, static_cast<int>(number));
            } else {
                p.WriteString(v.section, v.name, v.value);
            }
        }
    }

    CStringW Unique(const CStringW& folder, const CStringW& name)
    {
        CStringW path = folder + L"\\" + name;
        const int dot = name.ReverseFind(L'.');
        for (int i = 2; PathFileExistsW(path) && i < 1000; i++) {
            CStringW n;
            n.Format(L"%s (%d)%s", (dot > 0 ? name.Left(dot) : name).GetString(), i, (dot > 0 ? name.Mid(dot) : CStringW()).GetString());
            path = folder + L"\\" + n;
        }
        return path;
    }

    CStringW DocumentsSub(LPCWSTR sub)
    {
        const CStringW backups = CTvBackup::DefaultFolder();
        const int slash = backups.ReverseFind(L'\\');
        return slash > 0 ? backups.Left(slash) + L"\\" + sub : CStringW();
    }

    // Where a restore waits for the next start
    CStringW StagedPath()
    {
        return CTvBackup::DefaultFolder() + L"\\.pending\\restore.mpctv";
    }
}

LPCWSTR CTvBackup::PartName(int part)
{
    return kPartNames[std::clamp(part, 0, PartCount - 1)];
}

LPCWSTR CTvBackup::PartNote(int part)
{
    return kPartNotes[std::clamp(part, 0, PartCount - 1)];
}

bool CTvBackup::PartDefault(int part)
{
    return part != MpcHistory;
}

CStringW CTvBackup::DefaultFolder()
{
    CStringW folder;
    PWSTR docs = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) {
        folder = docs;
    }
    CoTaskMemFree(docs);
    if (folder.IsEmpty()) {
        return L"";
    }
    return folder + L"\\MPC-HC TV\\Backups";
}

CStringW CTvBackup::NewFileName()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    CStringW n;
    n.Format(L"MPC-HC TV backup %04u-%02u-%02u %02u%02u%02u.mpctv", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return n;
}

bool CTvBackup::Available(int part, IUnknown* madVr)
{
    if (part == MadVr) {
        return madVr || CTvMadVrVersion::Detect().found;
    }
    if (part == ShaderFiles) {
        return !ShaderFileList().empty();
    }
    std::vector<Value> v;
    CollectPart(part, v);
    return !v.empty();
}

bool CTvBackup::Export(const CStringW& path, const bool parts[PartCount], IUnknown* madVr, CStringW& message)
{
    AfxGetAppSettings().SaveSettings(); // what's in memory now, into the store first
    SYSTEMTIME st;
    GetLocalTime(&st);
    CStringW created;
    created.Format(L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    const TvMadVrBuild& mvb = CTvMadVrVersion::Detect();
    std::vector<CStringW> lines = {
        Rec({ kMagic, L"1" }),
        Rec({ L"created", created }),
        Rec({ L"player", CStringW(L"MPC-HC TV ") + MPC_TV_VERSION_STR }),
        Rec({ L"madvr", mvb.found ? mvb.name : CStringW() }),
        Rec({ L"store", IsRegistry(AfxGetProfile()) ? L"registry" : L"ini" }),
        Rec({ L"machine", MachineId() }),
    };
    int written = 0, files = 0, tooBig = 0;
    // the backup stays within what restoring reads (kMaxBackupBytes, with room for the settings): files that
    // would take it past are left out, and the message says so
    ULONGLONG total = 0;
    auto fits = [&](size_t bytes) {
        const ULONGLONG b64 = (static_cast<ULONGLONG>(bytes) + 2) / 3 * 4 + 1024;
        if (total + b64 > kMaxBackupBytes - 8 * 1024 * 1024) {
            tooBig++;
            return false;
        }
        total += b64;
        return true;
    };
    CStringW skipped;
    for (int part = 0; part < PartCount; part++) {
        if (!parts[part]) {
            continue;
        }
        if (part == MadVr) {
            CComQIPtr<IMadVRSettings> s = MadVrSettings(madVr);
            LPVOID buf = nullptr;
            int size = 0;
            if (s && s->SettingsExport(&buf, &size) && buf && size > 0) {
                lines.push_back(Rec({ L"part", kPartKeys[part] }));
                lines.push_back(Rec({ L"blob", Base64(static_cast<const BYTE*>(buf), static_cast<DWORD>(size)) }));
                total += (static_cast<ULONGLONG>(size) + 2) / 3 * 4; // madVR's record counts towards the limit
                written++;
                if (CComQIPtr<IMadVRSettings2> s2 = s) {
                    std::vector<std::pair<CStringW, CStringW>> refs;
                    for (LPCWSTR top : kMadVrTops) {
                        MadVrFiles(s2, top, 0, refs);
                    }
                    for (const auto& r : refs) {
                        std::vector<BYTE> data;
                        if (ReadFileBytes(r.second, data) && fits(data.size())) {
                            lines.push_back(Rec({ L"file", L"madvr", r.first, r.second, Base64(data.data(), static_cast<DWORD>(data.size())) }));
                            files++;
                        }
                    }
                }
            } else {
                skipped += skipped.IsEmpty() ? CStringW(PartName(part)) : CStringW(L", ") + PartName(part);
            }
            if (buf) {
                LocalFree(buf);
            }
            continue;
        }
        if (part == ShaderFiles) {
            const auto list = ShaderFileList();
            lines.push_back(Rec({ L"part", kPartKeys[part] }));
            for (const auto& f : list) {
                std::vector<BYTE> data;
                if (ReadFileBytes(f.second, data) && fits(data.size())) {
                    lines.push_back(Rec({ L"file", L"shaders", f.first.first, f.first.second, Base64(data.data(), static_cast<DWORD>(data.size())) }));
                    files++;
                }
            }
            written++;
            continue;
        }
        std::vector<Value> values;
        CollectPart(part, values);
        lines.push_back(Rec({ L"part", kPartKeys[part] }));
        for (const Value& v : values) {
            lines.push_back(Rec({ L"v", CStringW(v.type), v.section, v.name, v.value }));
        }
        written++;
    }
    const int slash = path.ReverseFind(L'\\');
    if (!written || !WriteLines(path, lines)) {
        message = TvText(written ? L"Couldn't write the backup file" : L"Nothing to back up");
        return false;
    }
    // "Saved to <file>; 6 parts; 3 files": one piece per fact, each translated whole
    auto add = [&message](LPCWSTR one, LPCWSTR many, int n) {
        CStringW s;
        s.Format(TvFmt(n == 1 ? one : many), n);
        message += L"; " + s;
    };
    message.Format(TvFmt(L"Saved to %s"), path.Mid(slash + 1).GetString());
    add(L"%d part", L"%d parts", written);
    if (files) {
        add(L"%d file", L"%d files", files);
    }
    if (tooBig) {
        add(L"%d file left out (too big for one backup)", L"%d files left out (too big for one backup)", tooBig);
    }
    if (!skipped.IsEmpty()) {
        CStringW s;
        s.Format(TvFmt(L"not available: %s"), skipped.GetString());
        message += L"; " + s;
    }
    return true;
}

CTvBackup::Info CTvBackup::ReadInfo(const CStringW& path)
{
    Info info;
    info.path = path;
    info.name = path.Mid(path.ReverseFind(L'\\') + 1);
    // Only the header and which parts have something: the file is streamed, and values / files / madVR's
    // record (most of a big backup) are passed over without being kept or converted
    CFile file;
    if (!file.Open(path, CFile::modeRead | CFile::shareDenyWrite | CFile::typeBinary) || file.GetLength() > kMaxBackupBytes) {
        return info;
    }
    bool first = true, skipping = false;
    int current = -1;
    std::string line;
    auto handle = [&](std::string raw) {
        if (!raw.empty() && raw.back() == '\r') {
            raw.pop_back();
        }
        if (first && raw.size() >= 3 && static_cast<BYTE>(raw[0]) == 0xEF && static_cast<BYTE>(raw[1]) == 0xBB && static_cast<BYTE>(raw[2]) == 0xBF) {
            raw.erase(0, 3);
        }
        const CStringW l(CA2W(raw.c_str(), CP_UTF8));
        if (first) {
            first = false;
            info.valid = !l.IsEmpty() && Fields(l)[0] == kMagic;
            return;
        }
        const std::vector<CStringW> f = Fields(l);
        if (f.size() < 2) {
            return;
        }
        if (f[0] == L"created") {
            info.created = f[1];
        } else if (f[0] == L"player") {
            info.player = f[1];
        } else if (f[0] == L"madvr") {
            info.madVr = f[1];
        } else if (f[0] == L"machine") {
            const CStringW here = MachineId();
            info.otherPc = !f[1].IsEmpty() && !here.IsEmpty() && f[1].CompareNoCase(here) != 0;
        } else if (f[0] == L"part") {
            current = PartIndex(f[1]);
        }
    };
    std::vector<char> buf(1 << 20);
    try {
        for (UINT n; (n = file.Read(buf.data(), static_cast<UINT>(buf.size()))) > 0;) {
            for (UINT i = 0; i < n; i++) {
                const char c = buf[i];
                if (c == '\n') {
                    if (!skipping) {
                        handle(line);
                        if (!info.valid) {
                            return info; // not a backup: no need to read on
                        }
                    }
                    skipping = false;
                    line.clear();
                    continue;
                }
                if (skipping) {
                    continue;
                }
                line.push_back(c);
                // a value, a file or madVR's record: only the part it's in counts here
                if (!first && ((line.size() == 2 && line == "v|") || (line.size() == 5 && (line == "file|" || line == "blob|")))) {
                    if (current >= 0) {
                        info.has[current] = true;
                    }
                    skipping = true;
                    line.clear();
                } else if (line.size() > 64 * 1024) {
                    skipping = true; // header lines are short
                    line.clear();
                }
            }
        }
    } catch (CException* e) {
        e->Delete();
        info.valid = false;
        return info;
    }
    if (!skipping && !line.empty()) {
        handle(line);
    }
    return info;
}

std::vector<CTvBackup::Info> CTvBackup::List(const CStringW& folder)
{
    std::vector<std::pair<ULONGLONG, Info>> found;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(folder + L"\\*.mpctv", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                Info info = ReadInfo(folder + L"\\" + fd.cFileName);
                if (info.valid) {
                    found.emplace_back((static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime, info);
                }
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Info> out;
    for (auto& f : found) {
        out.push_back(std::move(f.second));
    }
    return out;
}

bool CTvBackup::Import(const CStringW& path, const bool parts[PartCount], bool keepDevices, IUnknown* madVr, bool& needRestart,
                       CStringW& message)
{
    needRestart = false;
    const std::vector<CStringW> lines = ReadLines(path);
    if (lines.empty() || Fields(lines[0])[0] != kMagic) {
        message = L"Not an MPC-HC TV backup";
        return false;
    }
    // madVR and files now; the store parts into a staged file for the next start
    std::vector<CStringW> staged = { lines[0] };
    if (keepDevices) {
        staged.push_back(Rec({ L"keepdevices", L"1" }));
    }
    int current = -1, stagedParts = 0;
    // external filters whose file isn't an existing local .ax / .dll: left out whole (the player would load it)
    std::set<CStringW> badFilters;
    for (size_t i = 1; i < lines.size(); i++) {
        if (IsValueLine(lines[i])) {
            const std::vector<CStringW> f = Fields(lines[i]);
            if (current == Mpc && f.size() >= 5 && IsUnder(f[2], kExternalFilters) && f[3].CompareNoCase(L"Path") == 0 &&
                    !f[4].IsEmpty() && !IsLocalFilterFile(f[4])) {
                badFilters.insert(CStringW(f[2]).MakeLower());
            }
        } else if (lines[i].Left(5) == L"part|") {
            const std::vector<CStringW> f = Fields(lines[i]);
            current = f.size() > 1 ? PartIndex(f[1]) : -1;
        }
    }
    current = -1;
    int valuesLeftOut = 0;
    // A value restored as it is: one of its part's, not this PC's own, and no network location or access
    // key that this PC doesn't already have there (a backup is a file that may have come from anywhere)
    auto restoreValue = [&](int part, const std::vector<CStringW>& f) {
        if (f.size() < 5 || f[1].IsEmpty() || IsKept(f[2], f[3])) {
            return false;
        }
        if (!BelongsToPart(part, f[2], f[3]) || badFilters.count(CStringW(f[2]).MakeLower())) {
            valuesLeftOut++;
            return false;
        }
        const bool secret = CTvPrivacy::HasSecret(f[4]);
        const bool network = part != MpcHistory && !IsUnder(f[2], L"Favorites") && HasNetworkPath(f[4]);
        if (secret || network) {
            Value now;
            if (!ReadOne(StoreFor(f[2]), f[2], f[3], now) || now.value != f[4]) {
                valuesLeftOut++;
                return false;
            }
        }
        return true;
    };
    bool madVrDone = false, madVrFailed = false;
    CComQIPtr<IMadVRSettings> mvr;
    std::map<CStringW, CStringW> madVrBefore;
    std::vector<std::pair<CStringW, CStringW>> madVrMoved; // setting -> where its file went instead
    int filesPut = 0, filesElsewhere = 0, filesLeftOut = 0;
    CStringW shaderFallback;
    for (size_t i = 1; i < lines.size(); i++) {
        if (lines[i].IsEmpty()) {
            continue;
        }
        if (IsValueLine(lines[i])) {
            if (current >= 0 && IsStorePart(current) && parts[current] && restoreValue(current, Fields(lines[i]))) {
                staged.push_back(lines[i]);
            }
            continue;
        }
        const std::vector<CStringW> f = Fields(lines[i]);
        if (f[0] == L"part" && f.size() > 1) {
            current = PartIndex(f[1]);
            if (current >= 0 && IsStorePart(current) && parts[current]) {
                staged.push_back(lines[i]);
                stagedParts++;
            }
        } else if (f[0] == L"blob" && current == MadVr && parts[MadVr] && f.size() > 1) {
            std::vector<BYTE> rec = Unbase64(f[1]);
            mvr = MadVrSettings(madVr);
            if (mvr) {
                madVrBefore = MadVrStrings(mvr);
            }
            if (mvr && !rec.empty() && mvr->SettingsImport(rec.data(), static_cast<int>(rec.size()))) {
                madVrDone = true;
                // settings that now point to another computer (and didn't before) go back to what they were
                for (const auto& now : MadVrStrings(mvr)) {
                    const auto before = madVrBefore.find(now.first);
                    const CStringW old = before != madVrBefore.end() ? before->second : CStringW();
                    if (now.second != old && HasNetworkPath(now.second)) {
                        mvr->SettingsSetString(now.first, old);
                        valuesLeftOut++;
                    }
                }
            } else {
                madVrFailed = true;
            }
        } else if (f[0] == L"file" && f.size() >= 5) {
            const std::vector<BYTE> data = Unbase64(f[4]);
            bool unchanged = false;
            if (f[1] == L"madvr" && current == MadVr && parts[MadVr] && madVrDone) {
                // the file madVR expects, if it's already there unchanged; else into Documents\MPC-HC TV\madVR
                // files (never a place the backup names), madVR pointed there
                const CStringW name = SafeFileName(f[3]);
                if (name.IsEmpty() || !HasType(name, kMadVrFileTypes) || data.empty()) {
                    filesLeftOut++;
                } else if (!SameFile(f[3], data)) {
                    const CStringW folder = DocumentsSub(L"madVR files");
                    CStringW alt = folder + L"\\" + name;
                    if (!SameFile(alt, data)) {
                        alt = Unique(folder, name);
                        if (!WriteFileBytes(alt, data)) {
                            filesLeftOut++;
                            continue;
                        }
                        filesElsewhere++;
                    }
                    madVrMoved.emplace_back(f[2], alt);
                }
            } else if (f[1] == L"shaders" && current == ShaderFiles && parts[ShaderFiles]) {
                static const LPCWSTR shaderTypes[] = { L".hlsl" };
                const CStringW name = SafeFileName(f[3]);
                if (name.IsEmpty() || !HasType(name, shaderTypes) || (f[2] != L"Shaders" && f[2] != L"Shaders11")) {
                    filesLeftOut++;
                } else if (PutFile(ShaderDir(f[2]), name, data, unchanged)) {
                    filesPut += unchanged ? 0 : 1;
                } else {
                    shaderFallback = DocumentsSub(L"Shader files") + L"\\" + f[2];
                    if (WriteFileBytes(Unique(shaderFallback, name), data)) {
                        filesElsewhere++;
                    }
                }
            }
        } else if (f[0] == L"store" || f[0] == L"created" || f[0] == L"player" || f[0] == L"madvr" || f[0] == L"machine") {
            staged.push_back(lines[i]); // the header, for ApplyPending
        }
    }
    if (mvr && !madVrMoved.empty()) {
        const auto settings = MadVrStrings(mvr);
        for (const auto& m : madVrMoved) {
            if (settings.count(m.first)) { // only an existing text setting of madVR's
                mvr->SettingsSetString(m.first, m.second);
            }
        }
    }
    if (stagedParts > 0) {
        const CStringW stagedPath = StagedPath();
        SHCreateDirectoryExW(nullptr, stagedPath.Left(stagedPath.ReverseFind(L'\\')), nullptr);
        if (!WriteLines(stagedPath, staged)) {
            message = TvText(L"Couldn't prepare the restore");
            return false;
        }
        AfxGetProfile().WriteString(kTvSection, kPendingValue, stagedPath);
        AfxGetProfile().Flush(true);
        needRestart = true;
    }
    CStringW m;
    auto add = [&m](const CStringW& s) {
        m += m.IsEmpty() ? s : L"; " + s;
    };
    auto addCount = [&add](LPCWSTR one, LPCWSTR many, int n) {
        CStringW s;
        s.Format(TvFmt(n == 1 ? one : many), n);
        add(s);
    };
    if (madVrDone) {
        add(TvText(L"madVR restored"));
    } else if (madVrFailed) {
        add(TvText(L"madVR couldn't be restored"));
    }
    if (filesPut) {
        addCount(L"%d file put back", L"%d files put back", filesPut);
    }
    if (filesElsewhere) {
        addCount(L"%d file saved in Documents\\MPC-HC TV instead", L"%d files saved in Documents\\MPC-HC TV instead", filesElsewhere);
        if (!shaderFallback.IsEmpty()) {
            add(TvText(L"copy the shader files into the player's Shaders folder"));
        }
    }
    if (stagedParts > 0) {
        addCount(L"%d part restored when the player restarts", L"%d parts restored when the player restarts", stagedParts);
    }
    // network locations, access keys, filters that aren't on this PC, unexpected files
    if (valuesLeftOut) {
        addCount(L"%d setting left out for safety", L"%d settings left out for safety", valuesLeftOut);
    }
    if (filesLeftOut) {
        addCount(L"%d file left out for safety", L"%d files left out for safety", filesLeftOut);
    }
    const bool any = madVrDone || stagedParts > 0 || filesPut > 0 || filesElsewhere > 0 ||
                     (parts[ShaderFiles] || parts[MadVr]); // files already in place count too
    message = m.IsEmpty() ? CStringW(TvText(any ? L"Already as in the backup" : L"Nothing selected to restore")) : m;
    return any;
}

bool CTvBackup::HasPending()
{
    CStringW staged;
    return AfxGetProfile().ReadString(kTvSection, kPendingValue, staged) && !staged.IsEmpty();
}

void CTvBackup::ApplyPending()
{
    CProfile& p = AfxGetProfile();
    CStringW stagedPath;
    if (!p.ReadString(kTvSection, kPendingValue, stagedPath) || stagedPath.IsEmpty()) {
        return;
    }
    p.DeleteValue(kTvSection, kPendingValue);
    if (stagedPath.CompareNoCase(StagedPath()) != 0) {
        return; // only the player's own staged file
    }
    const std::vector<CStringW> lines = ReadLines(stagedPath);
    if (!lines.empty() && Fields(lines[0])[0] == kMagic) {
        // what stays this PC's: its subtitle download logins, and (when asked) its audio and display devices
        Value providersNow;
        const bool haveProviders = ReadOne(p, kProvidersSection, kProvidersValue, providersNow);
        bool keepDevices = false;
        for (const CStringW& l : lines) {
            if (l == Rec({ L"keepdevices", L"1" })) {
                keepDevices = true;
            }
        }
        // this PC's values that a restore never changes (web interface, downloader), and its devices when asked
        std::vector<std::pair<LPCWSTR, LPCWSTR>> keep(std::begin(kKeepValues), std::end(kKeepValues));
        if (keepDevices) {
            keep.insert(keep.end(), std::begin(kDeviceValues), std::end(kDeviceValues));
        }
        std::vector<std::pair<bool, Value>> keptNow; // had it, its value
        for (const auto& k : keep) {
            Value v;
            const bool had = ReadOne(p, k.first, k.second, v);
            keptNow.emplace_back(had, v);
        }
        bool fromIni = false, mpcRestored = false;
        int current = -1;
        for (size_t i = 1; i < lines.size(); i++) {
            if (lines[i].IsEmpty()) {
                continue;
            }
            const std::vector<CStringW> f = Fields(lines[i]);
            if (f[0] == L"store" && f.size() > 1) {
                fromIni = f[1].CompareNoCase(L"ini") == 0;
            } else if (f[0] == L"part" && f.size() > 1) {
                current = PartIndex(f[1]);
                if (current >= 0 && IsStorePart(current)) {
                    ClearPart(current);
                    mpcRestored |= (current == Mpc);
                }
            } else if (f[0] == L"v" && f.size() >= 5 && current >= 0 && IsStorePart(current) && !f[1].IsEmpty() &&
                       BelongsToPart(current, f[2], f[3])) {
                Put({ f[1][0], f[2], f[3], f[4] }, fromIni);
            }
        }
        if (mpcRestored) {
            Value restored;
            if (ReadOne(p, kProvidersSection, kProvidersValue, restored)) {
                const auto current = haveProviders ? ParseProviders(providersNow.value) : std::map<CStringW, std::vector<CStringW>>();
                p.WriteString(kProvidersSection, kProvidersValue, ProvidersWithLogins(restored.value, &current));
            }
        }
        for (size_t k = 0; k < keptNow.size(); k++) {
            if (keptNow[k].first) {
                Put(keptNow[k].second, false);
            } else {
                p.DeleteValue(keep[k].first, keep[k].second);
            }
        }
        p.Flush(true);
        if (auto& hist = AfxGetMyApp()->m_HistoryProfile) {
            hist->Flush(true);
        }
    }
    DeleteFileW(stagedPath);
}
