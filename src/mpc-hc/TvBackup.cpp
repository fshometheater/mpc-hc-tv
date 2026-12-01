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
#include "TvMadVrVersion.h"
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
        L"TV Mode's look, control bar, menus and behaviour",
        L"MPC-HC's keys and mouse, TV Mode's remote keys and arrow actions",
        L"All other MPC-HC options, filters and shaders in use (subtitle download logins are left out)",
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
        { L"Settings", L"D3D9RenderDevice" }, { L"Settings", L"FullScreenMonitorDevice" },
    };
    const LPCWSTR kProvidersSection = L"Settings";
    const LPCWSTR kProvidersValue = L"SubtitlesProviders"; // "<|name|user|password|enabled|0|>..."
    const ULONGLONG kMaxFileBytes = 64ull * 1024 * 1024;  // bigger files a madVR setting points to are left out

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

    // A file put back where it came from; left as it is when it's already there unchanged.
    // false: couldn't (no rights, or another file is there)
    bool PutFile(const CStringW& path, const std::vector<BYTE>& data, bool& unchanged)
    {
        unchanged = false;
        std::vector<BYTE> now;
        if (PathFileExistsW(path)) {
            if (ReadFileBytes(path, now, ~0ull) && now == data) {
                unchanged = true;
                return true;
            }
            return false; // don't overwrite something else
        }
        return WriteFileBytes(path, data);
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

    void CollectPart(int part, std::vector<Value>& out)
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

    std::vector<CStringW> ReadLines(const CStringW& path)
    {
        std::vector<CStringW> lines;
        std::vector<BYTE> data;
        if (!ReadFileBytes(path, data, 1024ull * 1024 * 1024)) {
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
    int written = 0, files = 0;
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
                written++;
                if (CComQIPtr<IMadVRSettings2> s2 = s) {
                    std::vector<std::pair<CStringW, CStringW>> refs;
                    for (LPCWSTR top : { L"rendering", L"processing", L"scalingParent", L"scaling", L"devices", L"settings", L"general" }) {
                        MadVrFiles(s2, top, 0, refs);
                    }
                    for (const auto& r : refs) {
                        std::vector<BYTE> data;
                        if (ReadFileBytes(r.second, data)) {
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
                if (ReadFileBytes(f.second, data)) {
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
        message = written ? L"Couldn't write the backup file" : L"Nothing to back up";
        return false;
    }
    message.Format(L"Saved %d part%s", written, written == 1 ? L"" : L"s");
    if (files) {
        message.AppendFormat(L" and %d file%s", files, files == 1 ? L"" : L"s");
    }
    message += L" to " + path.Mid(slash + 1);
    if (!skipped.IsEmpty()) {
        message += L" (not available: " + skipped + L")";
    }
    return true;
}

CTvBackup::Info CTvBackup::ReadInfo(const CStringW& path)
{
    Info info;
    info.path = path;
    info.name = path.Mid(path.ReverseFind(L'\\') + 1);
    const std::vector<CStringW> lines = ReadLines(path);
    if (lines.empty() || Fields(lines[0])[0] != kMagic) {
        return info;
    }
    info.valid = true;
    int current = -1;
    for (size_t i = 1; i < lines.size(); i++) {
        if (lines[i].IsEmpty()) {
            continue;
        }
        // values and files: only what part they're in matters here (no splitting of the big ones)
        if (IsValueLine(lines[i]) || lines[i].Left(5) == L"file|" || lines[i].Left(5) == L"blob|") {
            if (current >= 0) {
                info.has[current] = true;
            }
            continue;
        }
        const std::vector<CStringW> f = Fields(lines[i]);
        if (f.size() < 2) {
            continue;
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
    bool madVrDone = false, madVrFailed = false;
    CComQIPtr<IMadVRSettings> mvr;
    std::vector<std::pair<CStringW, CStringW>> madVrMoved; // setting -> where its file went instead
    int filesPut = 0, filesElsewhere = 0;
    CStringW shaderFallback;
    for (size_t i = 1; i < lines.size(); i++) {
        if (lines[i].IsEmpty()) {
            continue;
        }
        if (IsValueLine(lines[i])) {
            if (current >= 0 && IsStorePart(current) && parts[current]) {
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
            if (mvr && !rec.empty() && mvr->SettingsImport(rec.data(), static_cast<int>(rec.size()))) {
                madVrDone = true;
            } else {
                madVrFailed = true;
            }
        } else if (f[0] == L"file" && f.size() >= 5) {
            const std::vector<BYTE> data = Unbase64(f[4]);
            bool unchanged = false;
            if (f[1] == L"madvr" && current == MadVr && parts[MadVr] && madVrDone) {
                // back where madVR expects it; else into Documents\MPC-HC TV\madVR files, madVR pointed there
                if (PutFile(f[3], data, unchanged)) {
                    filesPut += unchanged ? 0 : 1;
                } else {
                    const CStringW name = f[3].Mid(f[3].ReverseFind(L'\\') + 1);
                    const CStringW alt = Unique(DocumentsSub(L"madVR files"), name);
                    if (WriteFileBytes(alt, data)) {
                        madVrMoved.emplace_back(f[2], alt);
                        filesElsewhere++;
                    }
                }
            } else if (f[1] == L"shaders" && current == ShaderFiles && parts[ShaderFiles]) {
                const CStringW name = f[3].Mid(f[3].ReverseFind(L'\\') + 1); // a plain file name only
                if (PutFile(ShaderDir(f[2]) + L"\\" + name, data, unchanged)) {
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
    for (const auto& m : madVrMoved) {
        if (mvr) {
            mvr->SettingsSetString(m.first, m.second);
        }
    }
    if (stagedParts > 0) {
        const CStringW folder = DefaultFolder() + L"\\.pending";
        SHCreateDirectoryExW(nullptr, folder, nullptr);
        const CStringW stagedPath = folder + L"\\restore.mpctv";
        if (!WriteLines(stagedPath, staged)) {
            message = L"Couldn't prepare the restore";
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
    if (madVrDone) {
        add(L"madVR restored");
    } else if (madVrFailed) {
        add(L"madVR couldn't be restored");
    }
    if (filesPut) {
        CStringW s;
        s.Format(L"%d file%s put back", filesPut, filesPut == 1 ? L"" : L"s");
        add(s);
    }
    if (filesElsewhere) {
        CStringW s;
        s.Format(L"%d file%s saved in Documents\\MPC-HC TV instead%s", filesElsewhere, filesElsewhere == 1 ? L"" : L"s",
                 shaderFallback.IsEmpty() ? L"" : L" (copy the shader files into the player's Shaders folder)");
        add(s);
    }
    if (stagedParts > 0) {
        CStringW s;
        s.Format(L"%d part%s restored when the player restarts", stagedParts, stagedParts == 1 ? L"" : L"s");
        add(s);
    }
    const bool any = madVrDone || stagedParts > 0 || filesPut > 0 || filesElsewhere > 0 ||
                     (parts[ShaderFiles] || parts[MadVr]); // files already in place count too
    message = m.IsEmpty() ? CStringW(any ? L"Already as in the backup" : L"Nothing selected to restore") : m;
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
        std::vector<std::pair<bool, Value>> devicesNow; // had it, its value
        if (keepDevices) {
            for (const auto& d : kDeviceValues) {
                Value v;
                const bool had = ReadOne(p, d.first, d.second, v);
                devicesNow.emplace_back(had, v);
            }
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
            } else if (f[0] == L"v" && f.size() >= 5 && current >= 0 && IsStorePart(current) && !f[1].IsEmpty()) {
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
        for (size_t d = 0; d < devicesNow.size(); d++) {
            if (devicesNow[d].first) {
                Put(devicesNow[d].second, false);
            } else {
                p.DeleteValue(kDeviceValues[d].first, kDeviceValues[d].second);
            }
        }
        p.Flush(true);
        if (auto& hist = AfxGetMyApp()->m_HistoryProfile) {
            hist->Flush(true);
        }
    }
    DeleteFileW(stagedPath);
}
