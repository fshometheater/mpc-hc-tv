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
#include "TvUpdate.h"
#include "TvLang.h"
#include "TvMenu.h"
#include "TvMode.h"
#include "UpdateChecker.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include "SettingsDefines.h"
#include "version_tv.h"
#include "rapidjson/include/rapidjson/document.h"
#include <bcrypt.h>
#include <thread>
#include <tuple>
#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")

namespace
{
    constexpr wchar_t kLatestUrl[] = L"https://api.github.com/repos/fshometheater/mpc-hc-tv/releases/latest";
    constexpr wchar_t kFilesUrl[] = L"https://github.com/fshometheater/mpc-hc-tv/releases/download/"; // only files from here are loaded
    constexpr wchar_t kFolderPrefix[] = L"MPC-HC TV update ";   // in the temporary folder, with a random end
    constexpr wchar_t kSetupMutex[] = L"mpchc_setup_mutex";     // the installer has this while it runs (SetupMutex)
    constexpr int kMaxAnswer = 4 * 1024 * 1024;
    constexpr LONGLONG kMaxFile = 300LL * 1024 * 1024;
    LPCTSTR kFoundKey = _T("UpdateFound");     // the newest version seen, so the mark is there at the next start too
    LPCTSTR kNoticedKey = _T("UpdateNoticed"); // the version the notice was shown for: once each
    LPCTSTR kSection = _T("TvMode");

    // Reads an address; data gets the answer piece by piece and says whether to go on. False: no complete answer.
    template <typename Data>
    bool Fetch(LPCWSTR url, LPCWSTR headers, Data data)
    {
        URL_COMPONENTS parts = { sizeof(parts) };
        wchar_t host[256] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = _countof(host);
        parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url, 0, 0, &parts)) {
            return false;
        }
        const CStringW path = CStringW(parts.lpszUrlPath, parts.dwUrlPathLength) + CStringW(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        const CStringW agent = CStringW(L"MPC-HC TV/") + MPC_TV_VERSION_STR;
        HINTERNET session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session) {
            return false;
        }
        WinHttpSetTimeouts(session, 8000, 8000, 15000, 15000);
        bool ok = false;
        const bool secure = _wcsnicmp(url, L"https://", 8) == 0; // (not nScheme: INTERNET_SCHEME_HTTPS is another number in wininet.h, which comes first here)
        HINTERNET connect = WinHttpConnect(session, host, parts.nPort, 0);
        HINTERNET req = connect ? WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        // (redirects as WinHTTP has them by default: followed, but never from https to http)
        if (req && WinHttpSendRequest(req, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                std::vector<BYTE> piece(64 * 1024);
                for (;;) {
                    DWORD read = 0;
                    if (!WinHttpReadData(req, piece.data(), static_cast<DWORD>(piece.size()), &read)) {
                        break;
                    }
                    if (read == 0) {
                        ok = true;
                        break;
                    }
                    if (!data(piece.data(), read)) {
                        break;
                    }
                }
            }
        }
        if (req) {
            WinHttpCloseHandle(req);
        }
        if (connect) {
            WinHttpCloseHandle(connect);
        }
        WinHttpCloseHandle(session);
        return ok;
    }

    CStringW Text(const rapidjson::Value& v, const char* name)
    {
        return v.IsObject() && v.HasMember(name) && v[name].IsString() ? CStringW(CA2W(v[name].GetString(), CP_UTF8)) : CStringW();
    }

    // "0.4.3" or "0.4.3.0"
    bool ParseVersion(const CStringW& text, ::Version& version)
    {
        if (text.IsEmpty() || text.GetLength() > 20 || text.SpanIncluding(L"0123456789.") != text) {
            return false;
        }
        version = {};
        return swscanf_s(text, L"%u.%u.%u.%u", &version.major, &version.minor, &version.patch, &version.revision) >= 3;
    }

    bool Less(const ::Version& a, const ::Version& b)
    {
        return std::tie(a.major, a.minor, a.patch, a.revision) < std::tie(b.major, b.minor, b.patch, b.revision);
    }

    // Newer than this player?
    bool IsNewer(const CStringW& text)
    {
        ::Version version = {};
        return ParseVersion(text, version) && Less(UpdateChecker::MPC_HC_VERSION, version);
    }

    // "**bold**, `code` and [a link](address)" without the marks
    CStringW Plain(CStringW s)
    {
        s.Remove(L'`');
        s.Replace(L"**", L"");
        for (int open = s.Find(L'['); open >= 0; open = s.Find(L'[', open + 1)) {
            const int mid = s.Find(L"](", open), end = mid > 0 ? s.Find(L')', mid) : -1;
            if (end > 0) {
                s = s.Left(open) + s.Mid(open + 1, mid - open - 1) + s.Mid(end + 1);
            }
        }
        s.Remove(L'*'); // *slanted*
        return s.Trim();
    }
}

CTvUpdate& CTvUpdate::Instance()
{
    static CTvUpdate instance;
    return instance;
}

// Checking ----------------------------------------------------------------------

void CTvUpdate::AtStart()
{
    ReadFound();
    RemoveOldDownloads(); // installed since, or never used
    m_noticeWaits = CTvMode::IsOn(TvOpt::UpdateNotice);
    if (UpdateChecker::IsAutoUpdateEnabled() && UpdateChecker::IsTimeToAutoUpdate()) {
        Check();
    } else {
        StartTimer(); // a version found before may still wait for its notice
    }
}

void CTvUpdate::Check()
{
    if (m_check) {
        return;
    }
    auto job = std::make_shared<Job>();
    m_check = job;
    m_state = State::Checking;
    m_revision++;
    std::thread([job] {
        job->ok = FetchRelease(job->release);
        job->done = true;
    }).detach();
    StartTimer();
}

bool CTvUpdate::FetchRelease(Release& release)
{
    CStringA json;
    return Fetch(kLatestUrl, L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n", [&](const BYTE* data, DWORD size) {
        json.Append(reinterpret_cast<const char*>(data), static_cast<int>(size));
        return json.GetLength() < kMaxAnswer;
    }) && ReadRelease(json, release);
}

// The parts of GitHub's answer that are used, each checked: the version from the tag ("2.8.7-tv-0.4.3"), the text, and this
// player's installer with its size and SHA-256. A release without a fitting file is still a new version, to be loaded by hand.
bool CTvUpdate::ReadRelease(const CStringA& json, Release& release)
{
    rapidjson::Document d;
    if (d.Parse(json.GetString()).HasParseError() || !d.IsObject()) {
        return false;
    }
    const CStringW tag = Text(d, "tag_name");
    const int at = tag.Find(L"-tv-");
    ::Version version = {};
    if (at < 0 || !ParseVersion(tag.Mid(at + 4), version)) {
        return false;
    }
    release.version = tag.Mid(at + 4);
    release.notes = Text(d, "body");
#ifdef _WIN64
    const CStringW end = L"-TV-" + release.version + L"-x64.exe";
#else
    const CStringW end = L"-TV-" + release.version + L"-x86.exe";
#endif
    if (!d.HasMember("assets") || !d["assets"].IsArray()) {
        return true;
    }
    for (const auto& a : d["assets"].GetArray()) {
        const CStringW name = Text(a, "name"), url = Text(a, "browser_download_url"), digest = Text(a, "digest");
        if (name.Right(end.GetLength()) != end || name.GetLength() > 100 ||
                name.SpanIncluding(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_") != name) {
            continue;
        }
        const LONGLONG size = a.HasMember("size") && a["size"].IsInt64() ? a["size"].GetInt64() : 0;
        const CStringA hash = CStringA(digest.Mid(7)).MakeLower();
        if (url != kFilesUrl + tag + L"/" + name || size <= 0 || size > kMaxFile || digest.Left(7) != L"sha256:" ||
                hash.GetLength() != 64 || hash.SpanIncluding("0123456789abcdef") != hash) {
            continue;
        }
        release.url = url;
        release.name = name;
        release.sha256 = hash;
        release.size = size;
        break;
    }
    return true;
}

// The newest version found (also in an earlier run) and whether it is skipped, kept: the bar asks with every frame
void CTvUpdate::ReadFound()
{
    const CStringW found = AfxGetApp()->GetProfileString(kSection, kFoundKey);
    m_found = IsNewer(found) ? found : CStringW();
    ::Version skipped = {}, version = {};
    m_skipped = ParseVersion(CStringW(AfxGetApp()->GetProfileString(IDS_R_SETTINGS, IDS_RS_UPDATER_IGNORE_VERSION)), skipped) &&
                ParseVersion(m_found, version) && !Less(skipped, version);
}

CStringW CTvUpdate::OwnVersion()
{
    return MPC_TV_VERSION_STR;
}

CStringW CTvUpdate::Newest() const
{
    if (!m_release.version.IsEmpty()) {
        return m_release.version;
    }
    ::Version version = {};
    const CStringW kept(AfxGetApp()->GetProfileString(kSection, kFoundKey));
    return ParseVersion(kept, version) ? kept : CStringW();
}

bool CTvUpdate::Waiting() const
{
    return AfxGetAppSettings().nUpdaterAutoCheck == 1 && !m_found.IsEmpty() && !m_skipped;
}

CStringW CTvUpdate::LastCheck() const
{
    BYTE* data = nullptr;
    UINT size = 0;
    CStringW text;
    if (AfxGetApp()->GetProfileBinary(IDS_R_SETTINGS, IDS_RS_UPDATER_LAST_CHECK, &data, &size) && size == sizeof(time_t)) {
        time_t at = 0;
        memcpy(&at, data, sizeof(at));
        tm local = {};
        wchar_t date[80] = {};
        if (localtime_s(&local, &at) == 0) {
            SYSTEMTIME st = {};
            st.wYear = static_cast<WORD>(local.tm_year + 1900);
            st.wMonth = static_cast<WORD>(local.tm_mon + 1);
            st.wDay = static_cast<WORD>(local.tm_mday);
            if (GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, date, _countof(date), nullptr)) {
                text = date;
            }
        }
    }
    delete[] data;
    return text;
}

std::vector<CTvUpdate::NoteLine> CTvUpdate::Notes() const
{
    std::vector<NoteLine> lines;
    bool in = m_release.notes.Find(L"## What's new") < 0; // else from there up to the next part (installer, downloads)
    int from = 0;
    while (from >= 0 && from < m_release.notes.GetLength() && lines.size() < 200) {
        CStringW s = m_release.notes.Tokenize(L"\r\n", from);
        const bool part = s.Left(3) == L"## ";
        if (part) {
            if (in && !lines.empty()) {
                break;
            }
            in = s.Find(L"What's new") >= 0;
            continue; // (the page's title says it)
        }
        if (!in || s.Left(1) == L"|" || s.Left(1) == L">" || s.Find(L"The full lists for earlier versions") == 0) {
            continue;
        }
        NoteLine line;
        line.heading = s.Left(1) == L"#";
        line.bullet = s.TrimLeft().Left(2) == L"- " || s.Left(2) == L"* ";
        line.text = Plain(line.heading ? s.TrimLeft(L"# ") : line.bullet ? s.Mid(2) : s);
        if (!line.text.IsEmpty()) {
            lines.push_back(line);
        }
    }
    return lines;
}

void CTvUpdate::Skip(bool on)
{
    ::Version version = {};
    if (on && !ParseVersion(Version(), version)) {
        return;
    }
    UpdateChecker::IgnoreLatestVersion(version); // 0.0.0.0 = none
    ReadFound();
    if (on) {
        CancelDownload();
        m_onExit = false;
    }
    m_revision++;
}

// Loading -----------------------------------------------------------------------

bool CTvUpdate::IsInstalled()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    PathRemoveFileSpecW(path);
    WIN32_FIND_DATAW found = {};
    HANDLE h = FindFirstFileW(CStringW(path) + L"\\unins*.exe", &found);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    FindClose(h);
    return true;
}

int CTvUpdate::Percent() const
{
    return m_loading && m_release.size > 0 ? static_cast<int>(std::clamp<LONGLONG>(m_loading->bytes * 100 / m_release.size, 0, 100)) : 0;
}

void CTvUpdate::Download()
{
    if (m_load == Load::Loading || m_load == Load::Ready || m_load == Load::Installing || !HasDetails() || !IsInstalled()) {
        return;
    }
    RemoveOldDownloads();
    auto job = std::make_shared<Job>();
    job->release = m_release;
    wchar_t temp[MAX_PATH] = {};
    GUID id = {};
    if (!GetTempPathW(MAX_PATH, temp) || FAILED(CoCreateGuid(&id))) {
        return;
    }
    CStringW folder;
    folder.Format(L"%s%s%08lx%04x%04x", temp, kFolderPrefix, id.Data1, id.Data2, id.Data3);
    if (!CreateDirectoryW(folder, nullptr)) {
        m_load = Load::Failed;
        m_revision++;
        return;
    }
    job->file = folder + L"\\" + m_release.name;
    m_loading = job;
    m_load = Load::Loading;
    m_percentSeen = -1;
    m_revision++;
    std::thread([job] {
        job->ok = LoadFile(*job);
        job->done = true;
    }).detach();
    StartTimer();
}

bool CTvUpdate::LoadFile(Job& job)
{
    HANDLE file = CreateFileW(job.file, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    bool ok = Fetch(job.release.url, L"Accept: application/octet-stream\r\n", [&](const BYTE* data, DWORD size) {
        DWORD written = 0;
        if (job.cancel || job.bytes + size > job.release.size || !WriteFile(file, data, size, &written, nullptr) || written != size) {
            return false;
        }
        job.bytes += size;
        return true;
    });
    ok = ok && !job.cancel && job.bytes == job.release.size && HashMatches(file, job.release.sha256);
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(job.file);
        RemoveDirectoryW(job.file.Left(job.file.ReverseFind(L'\\')));
    }
    return ok;
}

bool CTvUpdate::HashMatches(HANDLE file, const CStringA& sha256)
{
    LARGE_INTEGER start = {};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    BYTE digest[32] = {};
    bool ok = SetFilePointerEx(file, start, nullptr, FILE_BEGIN) &&
              BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
              BCRYPT_SUCCESS(BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0));
    std::vector<BYTE> piece(256 * 1024);
    for (DWORD read = 1; ok && read > 0;) {
        ok = ReadFile(file, piece.data(), static_cast<DWORD>(piece.size()), &read, nullptr) &&
             (read == 0 || BCRYPT_SUCCESS(BCryptHashData(hash, piece.data(), read, 0)));
    }
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0));
    if (hash) {
        BCryptDestroyHash(hash);
    }
    if (algorithm) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    CStringA text;
    for (const BYTE b : digest) {
        text.AppendFormat("%02x", b);
    }
    return ok && text == sha256;
}

void CTvUpdate::CancelDownload()
{
    if (m_loading) {
        m_loading->cancel = true; // the worker removes what it had
        m_loading.reset();
    }
    if (m_load == Load::Loading) {
        m_load = Load::None;
        m_revision++;
    }
}

// What earlier downloads left in the temporary folder: only folders with this name and only the one file in them
void CTvUpdate::RemoveOldDownloads() const
{
    wchar_t temp[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, temp)) {
        return;
    }
    WIN32_FIND_DATAW found = {};
    HANDLE h = FindFirstFileW(CStringW(temp) + kFolderPrefix + L"*", &found);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        const CStringW folder = CStringW(temp) + found.cFileName;
        WIN32_FIND_DATAW file = {};
        HANDLE f = FindFirstFileW(folder + L"\\MPC-HC-*.exe", &file);
        if (f != INVALID_HANDLE_VALUE) {
            DeleteFileW(folder + L"\\" + file.cFileName);
            FindClose(f);
        }
        RemoveDirectoryW(folder); // (stays if anything else is in it)
    } while (FindNextFileW(h, &found));
    FindClose(h);
}

// Installing --------------------------------------------------------------------

void CTvUpdate::SetOnExit(bool on)
{
    m_onExit = on;
    if (on) {
        Download();
    }
    m_revision++;
}

// The file is checked again right before, and held so that nothing can change it until the player is gone. The installer asks
// Windows for the administrator's rights itself; /TVUPDATE: it leaves every setting alone (distrib\mpc-hc_setup.iss).
HANDLE CTvUpdate::StartInstaller(bool restart, HANDLE& lock)
{
    lock = CreateFileW(m_file, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        lock = nullptr;
        return nullptr;
    }
    PROCESS_INFORMATION pi = {};
    if (HashMatches(lock, m_release.sha256)) {
        CStringW command;
        command.Format(L"\"%s\" /SILENT /SP- /SUPPRESSMSGBOXES /NORESTART /TVUPDATE=1 /TVRESTART=%d", m_file.GetString(), restart ? 1 : 0);
        STARTUPINFOW si = { sizeof(si) };
        if (CreateProcessW(m_file, command.GetBuffer(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            command.ReleaseBuffer();
            return pi.hProcess;
        }
        command.ReleaseBuffer();
    }
    CloseHandle(lock);
    lock = nullptr;
    return nullptr;
}

void CTvUpdate::Install()
{
    if (m_load != Load::Ready) {
        return;
    }
    m_installer = StartInstaller(true, m_installerLock);
    m_load = m_installer ? Load::Installing : Load::Failed;
    m_revision++;
    StartTimer();
}

void CTvUpdate::AtExit()
{
    // (not while Windows shuts down: nobody could answer its question, and the files would be left half replaced)
    if (m_onExit && m_load == Load::Ready && !IsSkipped() && !GetSystemMetrics(SM_SHUTTINGDOWN)) {
        HANDLE lock = nullptr;
        if (HANDLE process = StartInstaller(false, lock)) {
            CloseHandle(process); // (the lock goes with the player)
        }
    }
    if (m_loading) {
        m_loading->cancel = true;
    }
}

// What the workers finished, and what waits for its moment ----------------------

void CTvUpdate::StartTimer()
{
    if (!m_timer) {
        m_timer = SetTimer(nullptr, 0, 250, OnTimer);
    }
}

void CTvUpdate::Tick()
{
    if (m_check && m_check->done) {
        const auto job = std::move(m_check);
        m_check.reset();
        if (job->ok) {
            const time_t now = time(nullptr);
            AfxGetApp()->WriteProfileBinary(IDS_R_SETTINGS, IDS_RS_UPDATER_LAST_CHECK, (LPBYTE)&now, sizeof(now));
            if (job->release.version != m_release.version) { // what was loaded is another version
                CancelDownload();
                m_load = Load::None;
                m_file.Empty();
            }
            m_release = job->release;
            AfxGetApp()->WriteProfileString(kSection, kFoundKey, CString(m_release.version));
            ReadFound();
            m_state = Version().IsEmpty() ? State::Current : State::Available;
        } else {
            m_state = State::Failed;
        }
        m_revision++;
    }
    if (m_loading && m_loading->done) {
        m_file = m_loading->file;
        m_load = m_loading->ok ? Load::Ready : Load::Failed;
        m_loading.reset();
        m_revision++;
    } else if (m_loading && Percent() != m_percentSeen) {
        m_percentSeen = Percent();
        m_revision++;
    }
    if (m_installer) {
        // It runs with the administrator's rights once its mutex is there: the player makes room. Gone before that: refused.
        HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kSetupMutex);
        if (mutex || GetLastError() == ERROR_ACCESS_DENIED) {
            if (mutex) {
                CloseHandle(mutex);
            }
            CloseHandle(m_installer);
            m_installer = nullptr; // (its lock stays until the player is gone)
            m_onExit = false;
            CTvMenu::Instance().CloseForUpdate();
        } else if (WaitForSingleObject(m_installer, 0) == WAIT_OBJECT_0) {
            CloseHandle(m_installer);
            CloseHandle(m_installerLock);
            m_installer = m_installerLock = nullptr;
            m_load = Load::Ready; // still there for another try
            m_revision++;
            CTvMenu::Instance().UpdateRefused();
        }
    }
    if (m_noticeWaits && !m_check) {
        const CStringW version = Version();
        const int when = CTvMode::Get(TvOpt::UpdateNotice);
        if (!Waiting() || when == 0 || CStringW(AfxGetApp()->GetProfileString(kSection, kNoticedKey)) == version) {
            m_noticeWaits = false; // none, or it had its notice
        } else if (CTvMenu::Instance().ShowUpdateNotice(version, when == 2)) {
            AfxGetApp()->WriteProfileString(kSection, kNoticedKey, CString(version));
            m_noticeWaits = false;
        }
    }
    if (!m_check && !m_loading && !m_installer && !m_noticeWaits) {
        KillTimer(nullptr, m_timer);
        m_timer = 0;
    }
}
