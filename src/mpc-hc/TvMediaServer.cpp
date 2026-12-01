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
#include "TvMediaServer.h"
#include "TvMode.h"
#include "TvPrivacy.h"
#include "MainFrm.h"
#include <atomic>
#include "version_tv.h"
#include "rapidjson/include/rapidjson/document.h"
#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")

// The server's API (the same for Jellyfin and Emby; the key goes in both servers' headers):
//   GET  {base}/Users/Me                         -> Id (Jellyfin); else
//   GET  {base}/Sessions?DeviceId=<the address's> -> [0].UserId
//   GET  {base}/Users/{user}/Items/{item}         -> UserData.PlaybackPositionTicks, RunTimeTicks
//        (or {base}/Items/{item}?userId={user} on newer Jellyfin)
//   POST {base}/Sessions/Playing, /Sessions/Playing/Progress, /Sessions/Playing/Stopped
// Positions are in "ticks" of 100 ns, the same unit as DirectShow's REFERENCE_TIME.
namespace
{
    // TvMode "ServerLog"=1 (no menu entry): what the player asks the server and what it answers, in
    // %TEMP%\mpc-hc-tv-server.log; paths and answer codes only, never the key or the server's address
    std::atomic<bool> g_log = false;
    std::mutex g_logMx;

    void Log(const CStringW& line)
    {
        if (!g_log) {
            return;
        }
        wchar_t temp[MAX_PATH];
        if (!GetTempPathW(MAX_PATH, temp)) {
            return;
        }
        SYSTEMTIME t;
        GetLocalTime(&t);
        CStringW l;
        l.Format(L"%02u:%02u:%02u.%03u %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line.GetString());
        const CStringA utf8(CW2A(l, CP_UTF8));
        std::lock_guard<std::mutex> lock(g_logMx);
        CFile f;
        if (f.Open(CStringW(temp) + L"mpc-hc-tv-server.log", CFile::modeCreate | CFile::modeNoTruncate | CFile::modeWrite | CFile::shareDenyNone)) {
            f.SeekToEnd();
            f.Write(utf8.GetString(), utf8.GetLength());
        }
    }

    // An address for the log: path and query only (no server address), secrets hidden
    CStringW ForLog(LPCWSTR url)
    {
        CStringW u = CTvPrivacy::Redact(url);
        const int scheme = u.Find(L"://");
        if (scheme > 0) {
            const int path = u.Find(L'/', scheme + 3);
            u = path > 0 ? u.Mid(path) : CStringW(L"/");
        }
        return u;
    }

    const DWORD kTimeoutMs = 4000;
    const ULONGLONG kProgressEveryMs = 10000;
    const REFERENCE_TIME kSecond = 10000000;

    CStringW UrlDecode(const CStringW& s)
    {
        CStringA bytes;
        for (int i = 0; i < s.GetLength(); i++) {
            const wchar_t c = s[i];
            if (c == L'%' && i + 2 < s.GetLength() && iswxdigit(s[i + 1]) && iswxdigit(s[i + 2])) {
                bytes += static_cast<char>(wcstoul(s.Mid(i + 1, 2), nullptr, 16));
                i += 2;
            } else if (c == L'+') {
                bytes += ' ';
            } else if (c < 0x80) {
                bytes += static_cast<char>(c);
            } else {
                bytes += CStringA(CW2A(CStringW(c), CP_UTF8));
            }
        }
        return CStringW(CA2W(bytes, CP_UTF8));
    }

    // Ids and keys are letters, digits, "-" and "_" (anything else isn't sent: no header or JSON tricks)
    bool IsSafeToken(const CStringW& s, int minLen, int maxLen)
    {
        if (s.GetLength() < minLen || s.GetLength() > maxLen) {
            return false;
        }
        for (int i = 0; i < s.GetLength(); i++) {
            if (!(iswascii(s[i]) && (iswalnum(s[i]) || s[i] == L'-' || s[i] == L'_'))) {
                return false;
            }
        }
        return true;
    }

    // The path in front of "/Videos/": "" or plain folder names ("/emby", "/media/jellyfin")
    bool IsSafeBase(const CStringW& base)
    {
        if (base.GetLength() > 128 || base.Find(L"..") >= 0) {
            return false;
        }
        for (int i = 0; i < base.GetLength(); i++) {
            const wchar_t c = base[i];
            if (!(iswascii(c) && (iswalnum(c) || c == L'-' || c == L'_' || c == L'/' || c == L'.'))) {
                return false;
            }
        }
        return true;
    }

    CStringW NewSessionId()
    {
        GUID g;
        CoCreateGuid(&g);
        CStringW s;
        s.Format(L"%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
                 g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return s;
    }

    // One request to the stream's own server. status 0 = no answer.
    DWORD Request(const CTvMediaServer::Stream& st, LPCWSTR verb, const CStringW& path, const CStringA& body, CStringA* response)
    {
        DWORD status = 0;
        const CStringW agent = CStringW(L"MPC-HC TV/") + MPC_TV_VERSION_STR;
        HINTERNET session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session) {
            return 0;
        }
        WinHttpSetTimeouts(session, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
        HINTERNET connect = WinHttpConnect(session, st.host, st.port, 0);
        HINTERNET req = connect ? WinHttpOpenRequest(connect, verb, st.base + path, nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, st.secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        if (req) {
            // the key goes to this server only: never on to another place by a redirect
            DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
            CStringW headers;
            headers.Format(L"X-Emby-Token: %s\r\nAuthorization: MediaBrowser Token=\"%s\"\r\nAccept: application/json\r\n",
                           st.key.GetString(), st.key.GetString());
            if (!body.IsEmpty()) {
                headers += L"Content-Type: application/json\r\n";
            }
            if (WinHttpSendRequest(req, headers, static_cast<DWORD>(-1L), body.IsEmpty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.GetString(),
                                   body.GetLength(), body.GetLength(), 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD size = sizeof(status);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                    &size, WINHTTP_NO_HEADER_INDEX);
                if (response) {
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(req, &avail) && avail && response->GetLength() < 4 * 1024 * 1024) {
                        CStringA chunk;
                        DWORD read = 0;
                        if (!WinHttpReadData(req, chunk.GetBuffer(avail), avail, &read)) {
                            chunk.ReleaseBuffer(0);
                            break;
                        }
                        chunk.ReleaseBuffer(read);
                        *response += chunk;
                    }
                }
            }
            WinHttpCloseHandle(req);
        }
        const DWORD error = status ? 0 : GetLastError();
        if (connect) {
            WinHttpCloseHandle(connect);
        }
        WinHttpCloseHandle(session);
        if (g_log) {
            CStringW l;
            l.Format(L"%s %s -> %lu (%d bytes)", verb, (st.base + path).GetString(), status, response ? response->GetLength() : 0);
            if (!status) {
                l.AppendFormat(L" error %lu", error);
            }
            Log(l);
        }
        return status;
    }

    bool Ok(DWORD status)
    {
        return status >= 200 && status < 300;
    }

    bool Refused(DWORD status)
    {
        return status == 401 || status == 403;
    }

    CStringW JsonString(const rapidjson::Value& v, const char* name)
    {
        if (v.IsObject() && v.HasMember(name) && v[name].IsString()) {
            return CStringW(CA2W(v[name].GetString(), CP_UTF8));
        }
        return L"";
    }

    LONGLONG JsonInt64(const rapidjson::Value& v, const char* name)
    {
        if (v.IsObject() && v.HasMember(name) && v[name].IsNumber()) {
            return v[name].IsInt64() ? v[name].GetInt64() : static_cast<LONGLONG>(v[name].GetDouble());
        }
        return 0;
    }
}

CTvMediaServer& CTvMediaServer::Instance()
{
    static CTvMediaServer instance;
    return instance;
}

CTvMediaServer::~CTvMediaServer()
{
    {
        std::lock_guard<std::mutex> lock(m_mx);
        m_quit = true;
        m_jobs.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.detach(); // the process is ending; a request in flight must not hold it up
    }
}

CTvMediaServer::Stream CTvMediaServer::Parse(LPCWSTR url)
{
    Stream st;
    if (!url || (_wcsnicmp(url, L"http://", 7) != 0 && _wcsnicmp(url, L"https://", 8) != 0)) {
        return st;
    }
    URL_COMPONENTS uc = { sizeof(uc) };
    uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url, 0, 0, &uc) || !uc.lpszHostName || !uc.dwHostNameLength) {
        return st;
    }
    st.secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    st.host = CStringW(uc.lpszHostName, uc.dwHostNameLength);
    st.port = uc.nPort;
    const CStringW path = uc.lpszUrlPath ? CStringW(uc.lpszUrlPath, uc.dwUrlPathLength) : CStringW();
    const CStringW query = uc.lpszExtraInfo ? CStringW(uc.lpszExtraInfo, uc.dwExtraInfoLength) : CStringW();

    // .../Videos/<item>/stream[.ext] (also Audio/<item>/stream, /universal, and HLS master / main.m3u8)
    CStringW lower = path;
    lower.MakeLower();
    int at = -1, skip = 0;
    for (LPCWSTR kind : { L"/videos/", L"/audio/" }) {
        const int p = lower.Find(kind);
        if (p >= 0 && (at < 0 || p < at)) {
            at = p;
            skip = static_cast<int>(wcslen(kind));
        }
    }
    if (at < 0) {
        return st;
    }
    const int idEnd = path.Find(L'/', at + skip);
    if (idEnd < 0) {
        return st;
    }
    st.base = path.Left(at);
    st.itemId = path.Mid(at + skip, idEnd - at - skip);
    CStringW leaf = lower.Mid(idEnd + 1);
    if (!(leaf.Left(6) == L"stream" || leaf == L"master.m3u8" || leaf == L"main.m3u8" || leaf.Left(9) == L"universal")) {
        return st;
    }
    // query: the key, the media source and the play session
    int pos = 0;
    CStringW q = query.Mid(query.Left(1) == L"?" ? 1 : 0);
    CStringW pair = q.Tokenize(L"&", pos);
    while (pos >= 0) {
        const int eq = pair.Find(L'=');
        if (eq > 0) {
            CStringW name = UrlDecode(pair.Left(eq));
            const CStringW value = UrlDecode(pair.Mid(eq + 1));
            name.MakeLower();
            if (name == L"api_key" || name == L"apikey" || name == L"x-emby-token" || name == L"x-mediabrowser-token") {
                st.key = value;
            } else if (name == L"mediasourceid") {
                st.mediaSourceId = value;
            } else if (name == L"playsessionid") {
                st.playSessionId = value;
            } else if (name == L"deviceid") {
                st.deviceId = value;
            }
        }
        pair = q.Tokenize(L"&", pos);
    }
    // item ids: Jellyfin's are 32 hex digits, Emby's short numbers
    if (!IsSafeToken(st.itemId, 1, 64) || !IsSafeToken(st.key, 16, 128) || !IsSafeBase(st.base)) {
        Log(CStringW(L"not used: ") + (!IsSafeToken(st.itemId, 1, 64) ? L"item id" : !IsSafeBase(st.base) ? L"path" :
            st.key.IsEmpty() ? L"no key in the address" : L"key") + L" not as expected");
        return st;
    }
    if (!IsSafeToken(st.mediaSourceId, 1, 64)) {
        st.mediaSourceId = st.itemId;
    }
    if (!IsSafeToken(st.playSessionId, 1, 64)) {
        st.playSessionId = NewSessionId();
    }
    if (!IsSafeToken(st.deviceId, 1, 128)) {
        st.deviceId.Empty();
    }
    st.valid = true;
    return st;
}

void CTvMediaServer::Post(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(m_mx);
    if (m_quit) {
        return;
    }
    m_jobs.push_back(std::move(job));
    if (!m_thread.joinable()) {
        m_thread = std::thread([this] {
            for (;;) {
                std::function<void()> next;
                {
                    std::unique_lock<std::mutex> lock(m_mx);
                    m_busy = false;
                    m_cv.notify_all();
                    m_cv.wait(lock, [this] { return m_quit || !m_jobs.empty(); });
                    if (m_jobs.empty()) {
                        return;
                    }
                    next = std::move(m_jobs.front());
                    m_jobs.pop_front();
                    m_busy = true;
                }
                next();
            }
        });
    }
    m_cv.notify_all();
}

void CTvMediaServer::Report(LPCWSTR what, REFERENCE_TIME pos, bool paused, LPCWSTR eventName)
{
    const Stream st = m_stream;
    const int generation = m_generation;
    CStringA body;
    body.Format("{\"ItemId\":\"%S\",\"MediaSourceId\":\"%S\",\"PlaySessionId\":\"%S\",\"PositionTicks\":%lld,\"IsPaused\":%s,"
                "\"CanSeek\":true,\"PlayMethod\":\"DirectStream\"%s%S%s}",
                st.itemId.GetString(), st.mediaSourceId.GetString(), st.playSessionId.GetString(), std::max<REFERENCE_TIME>(0, pos),
                paused ? "true" : "false", eventName ? ",\"EventName\":\"" : "", eventName ? eventName : L"", eventName ? "\"" : "");
    const CStringW path = what;
    Post([this, st, path, body, generation] {
        {
            std::lock_guard<std::mutex> lock(m_mx);
            if (m_lookup.generation == generation && m_lookup.refused) {
                return;
            }
        }
        const DWORD status = Request(st, L"POST", path, body, nullptr);
        if (Refused(status)) {
            std::lock_guard<std::mutex> lock(m_mx);
            if (m_lookup.generation == generation) {
                m_lookup.refused = true;
            }
        }
    });
}

void CTvMediaServer::OnMediaLoaded(CMainFrame* pMainFrame)
{
    if (m_active) {
        Stop(); // a new file without a close in between
    }
    m_pMainFrame = pMainFrame;
    g_log = CTvMode::GetValue(_T("ServerLog"), 0) != 0;
    const bool report = CTvMode::IsOn(TvOpt::ServerReport);
    const bool resume = CTvMode::IsOn(TvOpt::ServerResume);
    if (!pMainFrame || (!report && !resume)) {
        return;
    }
    m_stream = Parse(CStringW(pMainFrame->lastOpenFile));
    if (!m_stream.valid) {
        return;
    }
    m_active = true;
    m_generation++;
    m_lastPos = pMainFrame->GetPos(); // the resume point when playback started there
    m_lastPaused = false;
    m_nearEnd = false;
    m_resumeChecked = !resume;
    m_lastSent = m_lastTick = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(m_mx);
        m_lookup = Lookup();
        m_lookup.generation = m_generation;
    }
    if (report) {
        Report(L"/Sessions/Playing", pMainFrame->GetPos(), false); // already the resume point, usually
    }
    if (resume) {
        // usually the position was asked for while the file opened, and playback already started there
        bool started = false, asked = false;
        {
            std::lock_guard<std::mutex> lock(m_mx);
            if (m_early.url == CStringW(pMainFrame->lastOpenFile) && m_early.done) {
                started = m_early.used;
                asked = true;
                m_lookup = m_early.found;
                m_lookup.generation = m_generation;
            }
        }
        m_resumeChecked = started;
        if (!asked) {
            const Stream st = m_stream;
            const int generation = m_generation;
            Post([this, st, generation] {
                Lookup found = LookUp(st);
                found.generation = generation;
                std::lock_guard<std::mutex> lock(m_mx);
                if (m_lookup.generation == generation) {
                    found.refused |= m_lookup.refused;
                    m_lookup = found;
                }
            });
        }
    }
    if (!m_timer) {
        m_timer = ::SetTimer(nullptr, 0, 250, TimerProc);
    }
}

CTvMediaServer::Lookup CTvMediaServer::LookUp(const Stream& st)
{
    Lookup found;
    CStringA resp;
    CStringW user;
    DWORD status = Request(st, L"GET", L"/Users/Me", "", &resp);
    rapidjson::Document d;
    if (Ok(status) && !d.Parse(resp.GetString()).HasParseError()) {
        user = JsonString(d, "Id");
    }
    if (user.IsEmpty() && !st.deviceId.IsEmpty() && !Refused(status)) {
        resp.Empty();
        status = Request(st, L"GET", L"/Sessions?DeviceId=" + st.deviceId, "", &resp);
        if (Ok(status) && !d.Parse(resp.GetString()).HasParseError() && d.IsArray() && d.Size() > 0) {
            user = JsonString(d[0], "UserId");
        }
    }
    found.refused = Refused(status);
    if (IsSafeToken(user, 8, 64)) {
        resp.Empty();
        status = Request(st, L"GET", L"/Users/" + user + L"/Items/" + st.itemId, "", &resp);
        if (!Ok(status) && !Refused(status)) {
            resp.Empty();
            status = Request(st, L"GET", L"/Items/" + st.itemId + L"?userId=" + user, "", &resp);
        }
        if (Ok(status) && !d.Parse(resp.GetString()).HasParseError() && d.IsObject()) {
            found.runTimeTicks = JsonInt64(d, "RunTimeTicks");
            if (d.HasMember("UserData")) {
                found.resumeTicks = JsonInt64(d["UserData"], "PlaybackPositionTicks");
            }
        }
    }
    found.done = true;
    if (g_log) {
        CStringW l;
        l.Format(L"lookup: user %s, resume %lld s, length %lld s%s", user.IsEmpty() ? L"NOT FOUND" : L"found",
                 found.resumeTicks / 10000000, found.runTimeTicks / 10000000, found.refused ? L", key refused" : L"");
        Log(l);
    }
    return found;
}

// Where to start from what the server said: not the first 30 s, not the last 5 %
REFERENCE_TIME CTvMediaServer::ResumeAt(const Lookup& found, REFERENCE_TIME duration)
{
    const LONGLONG runTime = found.runTimeTicks > 0 ? found.runTimeTicks : duration;
    if (found.resumeTicks > 30 * kSecond && (runTime <= 0 || found.resumeTicks < runTime / 20 * 19) &&
            (duration <= 0 || found.resumeTicks < duration)) {
        return found.resumeTicks;
    }
    return 0;
}

void CTvMediaServer::Prefetch(LPCWSTR url)
{
    g_log = CTvMode::GetValue(_T("ServerLog"), 0) != 0;
    if (g_log && url && (_wcsnicmp(url, L"http://", 7) == 0 || _wcsnicmp(url, L"https://", 8) == 0)) {
        Log(L"open " + ForLog(url));
    }
    if (!CTvMode::IsOn(TvOpt::ServerResume)) {
        return;
    }
    const Stream st = Parse(url);
    if (!st.valid) {
        return;
    }
    if (g_log) {
        Log(CStringW(L"stream: item ") + st.itemId + L", base \"" + st.base + L"\", device id " + (st.deviceId.IsEmpty() ? L"no" : L"yes") +
            L", media source " + (st.mediaSourceId == st.itemId ? L"= item" : L"own"));
    }
    int id;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        m_early = Early();
        m_early.url = url;
        m_early.id = id = ++m_earlyIds;
        m_early.started = GetTickCount64();
    }
    Post([this, st, id] {
        const Lookup found = LookUp(st);
        std::lock_guard<std::mutex> lock(m_mx);
        if (m_early.id == id) {
            m_early.found = found;
            m_early.done = true;
            m_cv.notify_all();
        }
    });
}

REFERENCE_TIME CTvMediaServer::StartPosition(LPCWSTR url, REFERENCE_TIME duration)
{
    std::unique_lock<std::mutex> lock(m_mx);
    if (!url || m_early.url.IsEmpty() || m_early.url != url) {
        return 0;
    }
    // the stream itself took a while to open; give the server up to 3 s from the start of the open
    const ULONGLONG waited = GetTickCount64() - m_early.started;
    if (!m_early.done && waited < 3000) {
        m_cv.wait_for(lock, std::chrono::milliseconds(3000 - waited), [this] { return m_early.done; });
    }
    if (!m_early.done) {
        return 0; // too slow: the player moves there itself once the answer is in
    }
    m_early.used = true;
    const REFERENCE_TIME at = ResumeAt(m_early.found, duration);
    if (g_log) {
        CStringW l;
        l.Format(L"starts at %lld s (answer after %llu ms)", at / kSecond, GetTickCount64() - m_early.started);
        Log(l);
    }
    return at;
}

void CALLBACK CTvMediaServer::TimerProc(HWND, UINT, UINT_PTR, DWORD)
{
    Instance().OnTimer();
}

void CTvMediaServer::OnTimer()
{
    if (!m_active || !m_pMainFrame || m_pMainFrame->GetLoadState() != MLS::LOADED) {
        return;
    }
    Lookup lookup;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        lookup = m_lookup;
    }
    if (lookup.refused) {
        Stop(); // the server doesn't take this key: nothing more to send
        return;
    }
    const OAFilterState state = m_pMainFrame->GetMediaState();
    const REFERENCE_TIME pos = m_pMainFrame->GetPos(), dur = m_pMainFrame->GetDur();
    const bool paused = state == State_Paused;
    const ULONGLONG now = GetTickCount64();

    // start where the server says it was stopped, unless something else already moved (a /start time)
    if (!m_resumeChecked && lookup.done) {
        m_resumeChecked = true;
        const REFERENCE_TIME at = ResumeAt(lookup, dur);
        if (at > 0 && pos < 15 * kSecond) {
            Log(L"late answer: moved to the resume point");
            m_pMainFrame->SeekTo(at);
            m_lastPos = lookup.resumeTicks;
            m_lastTick = now;
            if (CTvMode::IsOn(TvOpt::ServerReport)) {
                Report(L"/Sessions/Playing/Progress", lookup.resumeTicks, paused, L"timeupdate");
                m_lastSent = now;
            }
            return;
        }
    }

    if (state != State_Stopped) {
        m_nearEnd = dur > 0 && pos >= dur - 10 * kSecond; // stays set when playback stops at the end
    }
    if (CTvMode::IsOn(TvOpt::ServerReport) && state != State_Stopped) {
        const REFERENCE_TIME expected = m_lastPos + (m_lastPaused ? 0 : static_cast<REFERENCE_TIME>(now - m_lastTick) * 10000);
        const bool jumped = _abs64(pos - expected) > 10 * kSecond;
        if (paused != m_lastPaused || jumped || now - m_lastSent >= kProgressEveryMs) {
            Report(L"/Sessions/Playing/Progress", pos, paused,
                   paused != m_lastPaused ? (paused ? L"pause" : L"unpause") : L"timeupdate");
            m_lastSent = now;
        }
    }
    m_lastPos = pos;
    m_lastPaused = paused;
    m_lastTick = now;
}

void CTvMediaServer::Stop()
{
    if (!m_active) {
        return;
    }
    m_active = false;
    if (CTvMode::IsOn(TvOpt::ServerReport)) {
        REFERENCE_TIME pos = m_lastPos;
        REFERENCE_TIME dur = 0;
        if (m_pMainFrame && m_pMainFrame->GetLoadState() == MLS::LOADED) {
            dur = m_pMainFrame->GetDur();
            if (m_pMainFrame->GetMediaState() != State_Stopped) {
                pos = m_pMainFrame->GetPos();
            }
        }
        if (m_nearEnd && dur > 0) {
            pos = dur; // played to the end (MPC-HC may already be back at the start): watched
        }
        Report(L"/Sessions/Playing/Stopped", pos, false);
    }
}

void CTvMediaServer::OnCloseMedia()
{
    Stop();
    if (m_timer) {
        ::KillTimer(nullptr, m_timer);
        m_timer = 0;
    }
}

void CTvMediaServer::Shutdown()
{
    OnCloseMedia();
    // let the last report go out, but don't hold the player's exit up for long
    std::unique_lock<std::mutex> lock(m_mx);
    m_cv.wait_for(lock, std::chrono::milliseconds(kTimeoutMs + 1000), [this] { return m_jobs.empty() && !m_busy; });
}
