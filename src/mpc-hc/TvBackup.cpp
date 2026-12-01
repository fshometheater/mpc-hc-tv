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
#include "version_tv.h"
#include <mvrInterfaces.h>
#include <ShlObj.h>
#include <wincrypt.h>
#include <algorithm>
#include <functional>

#pragma comment(lib, "crypt32.lib")

// The backup file, UTF-8 text, one record per line, fields separated by "|" (in a field: "\\" = \,
// "\p" = |, "\r" / "\n" = line breaks):
//   MPC-HC TV backup|1
//   created|2026-11-30 15:04          player|MPC-HC TV 0.2.1      madvr|0.92.17 test build 210
//   store|registry                    (where the player kept its settings: registry or ini)
//   part|lav-audio                    (a part starts; its records follow)
//   v|<type>|<section>|<name>|<value> (a value of the player's store; type s string, d number, b binary in hex)
//   blob|<base64>                     (the madVR part: madVR's whole settings record)
namespace
{
    const LPCWSTR kMagic = L"MPC-HC TV backup";
    const LPCWSTR kPartKeys[] = { L"lav-audio", L"lav-video", L"madvr", L"tv", L"mpc-hc", L"mpc-hc-history" };
    const LPCWSTR kPartNames[] = { L"LAV Audio", L"LAV Video", L"madVR", L"TV Mode", L"MPC-HC settings",
                                   L"MPC-HC recent files, resume and window positions" };
    static_assert(_countof(kPartKeys) == CTvBackup::PartCount && _countof(kPartNames) == CTvBackup::PartCount, "one per part");

    const LPCWSTR kLavAudio = L"Internal Filters\\LAVAudio";
    const LPCWSTR kLavVideo = L"Internal Filters\\LAVVideo";
    const LPCWSTR kTvSection = L"TvMode";
    const LPCWSTR kPendingValue = L"BackupPendingRestore"; // TvMode: the staged restore, applied at the next start
    // MPC-HC's history part: these sections, and these values of Settings (never in the settings part)
    const LPCWSTR kHistorySections[] = { L"MediaHistory", L"PlaylistHistory", L"Recent File List", L"Recent Dub List", L"Dialogs", L"Toolbars" };
    const LPCWSTR kHistoryValues[] = { L"LastWindowRect", L"LastWindowType", L"LastFullScreen", L"LastUsedPage", L"LastOpenDir",
                                       L"LastQuickOpenPath", L"LastFileSaveCopyPath", L"LastFileOpenDirPath" };
    // the store's own bookkeeping: never backed up or replaced
    const LPCWSTR kSkipRoots[] = { L"Version" };
    // values MPC-HC writes as binary (in an ini they're text, so they're recognised by name)
    const LPCWSTR kBinaryNames[] = { L"LastWindowRect", L"SpeakerToChannelMapping", L"CycleDelta", L"TargetSyncOffset", L"ControlLimit",
                                     L"MediaType", L"Format", L"UpdaterLastCheck" };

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

    CStringW Hex(const BYTE* d, unsigned n)
    {
        CStringW o;
        for (unsigned i = 0; i < n; i++) {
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

    // All values under root (the section and its subsections) that want() accepts, with their types
    void Collect(CProfile& p, const CStringW& root, const std::function<bool(const CStringW&, const CStringW&)>& want, std::vector<Value>& out)
    {
        if (!IsRegistry(p)) {
            ProfileMap tree;
            p.ReadSectionTree(root, tree);
            for (const auto& sec : tree) {
                for (const auto& kv : sec.second) {
                    if (kv.first.IsEmpty() || !want(sec.first, kv.first)) {
                        continue;
                    }
                    Value v = { L's', sec.first, kv.first, kv.second };
                    if (InList(kv.first, kBinaryNames)) {
                        BYTE* d = nullptr;
                        unsigned n = 0;
                        if (p.ReadBinary(sec.first, kv.first, &d, n) && n) {
                            v.type = L'b';
                            v.value = Hex(d, n);
                        }
                        delete[] d;
                    }
                    out.push_back(v);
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
                if (name.IsEmpty() || !want(sec, name)) {
                    continue;
                }
                CStringW s;
                int i = 0;
                BYTE* d = nullptr;
                unsigned n = 0;
                if (p.ReadString(sec, name, s)) {
                    out.push_back({ L's', sec, name, s });
                } else if (p.ReadInt(sec, name, i)) {
                    CStringW t;
                    t.Format(L"%d", i);
                    out.push_back({ L'd', sec, name, t });
                } else if (p.ReadBinary(sec, name, &d, n)) {
                    out.push_back({ L'b', sec, name, Hex(d, n) });
                }
                delete[] d;
            }
            std::vector<CStringW> subs;
            p.EnumSectionNames(sec, subs);
            for (const CStringW& sub : subs) {
                pending.push_back(sec + L"\\" + sub);
            }
        }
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
            case CTvBackup::Tv:
                Collect(p, kTvSection, [](const CStringW&, const CStringW& name) { return name.CompareNoCase(kPendingValue) != 0; }, out);
                break;
            case CTvBackup::Mpc: {
                std::vector<CStringW> roots;
                p.EnumRootSectionNames(roots);
                for (const CStringW& root : roots) {
                    if (InList(root, kSkipRoots) || InList(root, kHistorySections) || root.CompareNoCase(kTvSection) == 0) {
                        continue;
                    }
                    Collect(p, root, [](const CStringW& sec, const CStringW& name) {
                        if (IsUnder(sec, kLavAudio) || IsUnder(sec, kLavVideo)) {
                            return false; // their own parts
                        }
                        return !(sec.CompareNoCase(L"Settings") == 0 && InList(name, kHistoryValues));
                    }, out);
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

    std::vector<CStringW> ReadLines(const CStringW& path)
    {
        std::vector<CStringW> lines;
        CFile f;
        if (!f.Open(path, CFile::modeRead | CFile::shareDenyWrite | CFile::typeBinary)) {
            return lines;
        }
        const ULONGLONG size = f.GetLength();
        if (size > 512ull * 1024 * 1024) {
            return lines;
        }
        std::vector<char> data(static_cast<size_t>(size));
        if (size && f.Read(data.data(), static_cast<UINT>(size)) != size) {
            return lines;
        }
        size_t start = (size >= 3 && static_cast<BYTE>(data[0]) == 0xEF && static_cast<BYTE>(data[1]) == 0xBB && static_cast<BYTE>(data[2]) == 0xBF) ? 3 : 0;
        for (size_t i = start; i <= data.size(); i++) {
            if (i == data.size() || data[i] == '\n') {
                size_t end = i;
                if (end > start && data[end - 1] == '\r') {
                    end--;
                }
                const int n = static_cast<int>(end - start);
                CStringW line;
                if (n > 0) {
                    const int wn = MultiByteToWideChar(CP_UTF8, 0, data.data() + start, n, nullptr, 0);
                    MultiByteToWideChar(CP_UTF8, 0, data.data() + start, n, line.GetBuffer(wn), wn);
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
        CFile f;
        if (!f.Open(path, CFile::modeCreate | CFile::modeWrite | CFile::typeBinary)) {
            return false;
        }
        try {
            for (const CStringW& l : lines) {
                const int n = WideCharToMultiByte(CP_UTF8, 0, l, l.GetLength(), nullptr, 0, nullptr, nullptr);
                std::vector<char> b(static_cast<size_t>(n) + 2);
                WideCharToMultiByte(CP_UTF8, 0, l, l.GetLength(), b.data(), n, nullptr, nullptr);
                b[n] = '\r';
                b[n + 1] = '\n';
                f.Write(b.data(), static_cast<UINT>(b.size()));
            }
            f.Close();
        } catch (CException* e) {
            e->Delete();
            return false;
        }
        return true;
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

    // Removes what a part covers from the store (so a restored part is exactly what was backed up)
    void ClearPart(int part)
    {
        CProfile& p = AfxGetProfile();
        switch (part) {
            case CTvBackup::LavAudio:
                p.DeleteSection(kLavAudio);
                break;
            case CTvBackup::LavVideo:
                p.DeleteSection(kLavVideo);
                break;
            case CTvBackup::Tv:
                p.DeleteSection(kTvSection);
                break;
            case CTvBackup::Mpc: {
                std::vector<CStringW> roots;
                p.EnumRootSectionNames(roots);
                for (const CStringW& root : roots) {
                    if (InList(root, kSkipRoots) || InList(root, kHistorySections) || root.CompareNoCase(kTvSection) == 0) {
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
                        if (!(root.CompareNoCase(L"Settings") == 0 && InList(n, kHistoryValues))) {
                            p.DeleteValue(root, n);
                        }
                    }
                    std::vector<CStringW> subs;
                    p.EnumSectionNames(root, subs);
                    for (const CStringW& sub : subs) {
                        const CStringW sec = root + L"\\" + sub;
                        if (!IsUnder(sec, kLavAudio) && !IsUnder(sec, kLavVideo)) {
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
}

LPCWSTR CTvBackup::PartName(int part)
{
    return kPartNames[std::clamp(part, 0, PartCount - 1)];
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
    };
    int written = 0;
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
            } else {
                skipped += skipped.IsEmpty() ? CStringW(PartName(part)) : CStringW(L", ") + PartName(part);
            }
            if (buf) {
                LocalFree(buf);
            }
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
    if (slash > 0) {
        SHCreateDirectoryExW(nullptr, path.Left(slash), nullptr);
    }
    if (!written || !WriteLines(path, lines)) {
        message = written ? L"Couldn't write the backup file" : L"Nothing to back up";
        return false;
    }
    message.Format(L"Saved %d part%s to %s", written, written == 1 ? L"" : L"s", path.Mid(slash + 1).GetString());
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
        // only the start of a line matters here: skip the values without splitting them
        if (lines[i][0] == L'v' && lines[i].GetLength() > 1 && lines[i][1] == L'|') {
            if (current >= 0) {
                info.has[current] = true;
            }
            continue;
        }
        const std::vector<CStringW> f = Fields(lines[i]);
        if (f[0] == L"created" && f.size() > 1) {
            info.created = f[1];
        } else if (f[0] == L"player" && f.size() > 1) {
            info.player = f[1];
        } else if (f[0] == L"madvr" && f.size() > 1) {
            info.madVr = f[1];
        } else if (f[0] == L"part" && f.size() > 1) {
            current = PartIndex(f[1]);
        } else if (f[0] == L"blob" && current == MadVr && f.size() > 1 && !f[1].IsEmpty()) {
            info.has[MadVr] = true;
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

bool CTvBackup::Import(const CStringW& path, const bool parts[PartCount], IUnknown* madVr, bool& needRestart, CStringW& message)
{
    needRestart = false;
    const std::vector<CStringW> lines = ReadLines(path);
    if (lines.empty() || Fields(lines[0])[0] != kMagic) {
        message = L"Not an MPC-HC TV backup";
        return false;
    }
    // madVR now (madVR saves it itself); the rest into a staged file for the next start
    std::vector<CStringW> staged = { lines[0] };
    int current = -1, stagedParts = 0;
    bool madVrDone = false, madVrFailed = false;
    for (size_t i = 1; i < lines.size(); i++) {
        if (lines[i].IsEmpty()) {
            continue;
        }
        const bool isValue = lines[i][0] == L'v' && lines[i].GetLength() > 1 && lines[i][1] == L'|';
        if (isValue) {
            if (current >= 0 && current != MadVr && parts[current]) {
                staged.push_back(lines[i]);
            }
            continue;
        }
        const std::vector<CStringW> f = Fields(lines[i]);
        if (f[0] == L"part" && f.size() > 1) {
            current = PartIndex(f[1]);
            if (current >= 0 && current != MadVr && parts[current]) {
                staged.push_back(lines[i]);
                stagedParts++;
            }
        } else if (f[0] == L"blob" && current == MadVr && parts[MadVr] && f.size() > 1) {
            std::vector<BYTE> rec = Unbase64(f[1]);
            CComQIPtr<IMadVRSettings> s = MadVrSettings(madVr);
            if (s && !rec.empty() && s->SettingsImport(rec.data(), static_cast<int>(rec.size()))) {
                madVrDone = true;
            } else {
                madVrFailed = true;
            }
        } else if (f[0] == L"store" || f[0] == L"created" || f[0] == L"player" || f[0] == L"madvr") {
            staged.push_back(lines[i]); // the header, for ApplyPending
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
    if (madVrDone) {
        m = L"madVR restored";
    } else if (madVrFailed) {
        m = L"madVR couldn't be restored";
    }
    if (stagedParts > 0) {
        m += m.IsEmpty() ? L"" : L"; ";
        m.AppendFormat(L"%d part%s restored when the player restarts", stagedParts, stagedParts == 1 ? L"" : L"s");
    }
    message = m.IsEmpty() ? CStringW(L"Nothing selected to restore") : m;
    return madVrDone || stagedParts > 0;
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
        bool fromIni = false;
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
                if (current >= 0 && current != MadVr) {
                    ClearPart(current);
                }
            } else if (f[0] == L"v" && f.size() >= 5 && current >= 0 && current != MadVr && !f[1].IsEmpty()) {
                Put({ f[1][0], f[2], f[3], f[4] }, fromIni);
            }
        }
        p.Flush(true);
        if (auto& hist = AfxGetMyApp()->m_HistoryProfile) {
            hist->Flush(true);
        }
    }
    DeleteFileW(stagedPath);
}
