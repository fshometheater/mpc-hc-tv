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
#include "TvTracks.h"
#include "TvMenu.h"
#include "MainFrm.h"
#include "mplayerc.h"
#include <atomic>
#include "version_tv.h"
#include "rapidjson/include/rapidjson/document.h"
#include <winhttp.h>

#pragma comment(lib, "winhttp.lib")

// Plex (address /library/parts/<part>/<n>/file.ext?X-Plex-Token=...; token in X-Plex-Token, plus this player's id):
//   GET  /library/sections, /library/sections/{key}/all?type=1|4  -> the item with this part: ratingKey, viewOffset, duration (ms)
//   GET  /:/timeline?ratingKey=..&key=/library/metadata/..&state=playing|paused|stopped&time=ms&duration=ms
//   GET  /:/scrobble?key={ratingKey}&identifier=com.plexapp.plugins.library   (played to the end: watched)
// Jellyfin / Emby (the same API; the key goes in both servers' headers):
//   GET  {base}/Users/Me                         -> Id (Jellyfin); else
//   GET  {base}/Sessions?DeviceId=<the address's> -> [0].UserId
//   GET  {base}/Users/{user}/Items/{item}         -> UserData.PlaybackPositionTicks, RunTimeTicks
//        (or {base}/Items/{item}?userId={user} on newer Jellyfin)
//   GET  {base}/Shows/{series}/Episodes           -> the episodes in order, for the one after this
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
    const DWORD kNextTimeoutMs = 15000; // the list of a series' episodes: asked for beside the reports, so it may take longer
    // Plex lookup: at most this many movie / show libraries are looked through, each listing at most this big
    // (a big library's full list is tens of MB; a server answering with more is not a library)
    const size_t kMaxSections = 32;
    const int kMaxListing = 64 * 1024 * 1024;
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

    // Text for an address (UTF-8, everything but letters and digits as %XX)
    CStringW UrlEncode(const CStringW& s)
    {
        CStringW out;
        const CStringA utf8(CW2A(s, CP_UTF8));
        for (int i = 0; i < utf8.GetLength(); i++) {
            const unsigned char c = static_cast<unsigned char>(utf8[i]);
            if (c < 0x80 && isalnum(c)) {
                out += static_cast<wchar_t>(c);
            } else {
                out.AppendFormat(L"%%%02X", c);
            }
        }
        return out;
    }

    // The stream address and the log switch for "/tvshowitem": handed over in the new process' environment, as a command
    // line (with the key in it) can be read by others
    constexpr wchar_t kShowItemUrl[] = L"MPCHC_TV_SHOWITEM_URL";
    constexpr wchar_t kShowItemLog[] = L"MPCHC_TV_SHOWITEM_LOG";
    constexpr wchar_t kShowItemSwitch[] = L"/tvshowitem";

    // One request to the stream's own server. status 0 = no answer.
    DWORD Request(const CTvMediaServer::Stream& st, LPCWSTR verb, const CStringW& path, const CStringA& body, CStringA* response,
                  int maxBytes = 4 * 1024 * 1024, DWORD timeoutMs = kTimeoutMs)
    {
        DWORD status = 0, error = 0;
        const CStringW agent = CStringW(L"MPC-HC TV/") + MPC_TV_VERSION_STR;
        HINTERNET session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session) {
            return 0;
        }
        WinHttpSetTimeouts(session, kTimeoutMs, kTimeoutMs, timeoutMs, timeoutMs);
        HINTERNET connect = WinHttpConnect(session, st.host, st.port, 0);
        HINTERNET req = connect ? WinHttpOpenRequest(connect, verb, st.base + path, nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, st.secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        if (req) {
            // the key goes to this server only: never on to another place by a redirect
            DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
            CStringW headers;
            if (st.plex) {
                headers.Format(L"X-Plex-Token: %s\r\nX-Plex-Client-Identifier: %s\r\nX-Plex-Product: MPC-HC TV\r\nX-Plex-Version: %s\r\n"
                               L"X-Plex-Platform: Windows\r\nX-Plex-Device-Name: MPC-HC TV\r\nAccept: application/json\r\n",
                               st.key.GetString(), st.clientId.GetString(), CStringW(MPC_TV_VERSION_STR).GetString());
            } else {
                headers.Format(L"X-Emby-Token: %s\r\nAuthorization: MediaBrowser Token=\"%s\"\r\nAccept: application/json\r\n",
                               st.key.GetString(), st.key.GetString());
            }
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
                    while (WinHttpQueryDataAvailable(req, &avail) && avail && response->GetLength() < maxBytes) {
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
            } else {
                error = GetLastError(); // why it failed, before closing anything resets it
            }
            WinHttpCloseHandle(req);
        } else {
            error = GetLastError();
        }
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

    // A whole number from the server's answer, kept to 0 .. 10^14 (positions and lengths: about three years
    // in 100 ns ticks, more than a century in ms), so nothing that follows can overflow on odd values
    LONGLONG JsonInt64(const rapidjson::Value& v, const char* name)
    {
        constexpr LONGLONG kMax = 100000000000000LL;
        double d = 0.0;
        if (v.IsObject() && v.HasMember(name) && v[name].IsNumber()) {
            if (v[name].IsInt64()) {
                return std::clamp<LONGLONG>(v[name].GetInt64(), 0, kMax);
            }
            d = v[name].GetDouble();
        } else if (v.IsObject() && v.HasMember(name) && v[name].IsString()) {
            d = atof(v[name].GetString());
        }
        return (d > 0.0 && d < static_cast<double>(kMax)) ? static_cast<LONGLONG>(d) : (d >= static_cast<double>(kMax) ? kMax : 0);
    }

    // A number or text field as text (Plex sends ids sometimes as one, sometimes as the other)
    CStringW JsonId(const rapidjson::Value& v, const char* name)
    {
        if (v.IsObject() && v.HasMember(name)) {
            if (v[name].IsString()) {
                return CStringW(CA2W(v[name].GetString(), CP_UTF8));
            }
            if (v[name].IsInt64()) {
                CStringW s;
                s.Format(L"%lld", v[name].GetInt64());
                return s;
            }
        }
        return L"";
    }

    const rapidjson::Value* JsonArray(const rapidjson::Value& v, const char* name)
    {
        return v.IsObject() && v.HasMember(name) && v[name].IsArray() ? &v[name] : nullptr;
    }

    // A plain number of up to 20 digits (Plex ids, library keys), else empty
    CStringW Digits(const CStringW& s)
    {
        if (s.GetLength() > 20) {
            return L"";
        }
        for (int i = 0; i < s.GetLength(); i++) {
            if (!iswdigit(s[i])) {
                return L"";
            }
        }
        return s;
    }
}

CTvMediaServer& CTvMediaServer::Instance()
{
    // Made once and never destroyed: a request still on its way when the player exits (a slow or
    // unreachable server) must not find its mutex and queue gone; the process ending stops the worker.
    static CTvMediaServer* instance = new CTvMediaServer();
    return *instance;
}

CTvMediaServer::~CTvMediaServer() = default; // never runs (see Instance)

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
    st.secure = _wcsnicmp(url, L"https://", 8) == 0; // (not nScheme: INTERNET_SCHEME_HTTPS is another number in wininet.h, which comes first here)
    st.host = CStringW(uc.lpszHostName, uc.dwHostNameLength);
    st.port = uc.nPort;
    const CStringW path = uc.lpszUrlPath ? CStringW(uc.lpszUrlPath, uc.dwUrlPathLength) : CStringW();
    const CStringW query = uc.lpszExtraInfo ? CStringW(uc.lpszExtraInfo, uc.dwExtraInfoLength) : CStringW();
    st.url = url;
    CStringW lower = path;
    lower.MakeLower();

    // Plex: .../library/parts/<part>/<n>/file.ext?X-Plex-Token=...
    const int partAt = lower.Find(L"/library/parts/");
    if (partAt >= 0) {
        const int idStart = partAt + 15;
        const int idEnd = path.Find(L'/', idStart);
        st.partId = Digits(idEnd > idStart ? path.Mid(idStart, idEnd - idStart) : path.Mid(idStart));
        st.base = path.Left(partAt);
        int pos = 0;
        const CStringW q = query.Mid(query.Left(1) == L"?" ? 1 : 0);
        CStringW pair = q.Tokenize(L"&", pos);
        while (pos >= 0) {
            const int eq = pair.Find(L'=');
            if (eq > 0) {
                CStringW name = UrlDecode(pair.Left(eq));
                name.MakeLower();
                if (name == L"x-plex-token") {
                    st.key = UrlDecode(pair.Mid(eq + 1));
                }
            }
            pair = q.Tokenize(L"&", pos);
        }
        if (st.partId.IsEmpty() || st.partId.GetLength() > 20 || !IsSafeToken(st.key, 8, 128) || !IsSafeBase(st.base)) {
            Log(CStringW(L"not used: ") + (st.partId.IsEmpty() ? L"part" : !IsSafeBase(st.base) ? L"path" :
                st.key.IsEmpty() ? L"no token in the address" : L"token") + L" not as expected");
            return st;
        }
        st.plex = true;
        st.itemId = st.partId;
        st.valid = true;
        return st;
    }

    // Jellyfin / Emby: .../Videos/<item>/stream[.ext] (also Audio/<item>/stream, /universal, and HLS master / main.m3u8)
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
    // stream[.ext] (apps such as Plezy), original[.ext] (Emby Theater's external player)
    if (!(leaf.Left(6) == L"stream" || leaf.Left(8) == L"original" || leaf == L"master.m3u8" || leaf == L"main.m3u8" ||
          leaf.Left(9) == L"universal")) {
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
            } else if (name == L"audiostreamindex" && !Digits(value).IsEmpty() && value.GetLength() < 5) {
                st.audioIndex = _wtoi(value);
            } else if (name == L"subtitlestreamindex" && value.GetLength() < 5 && (value == L"-1" || !Digits(value).IsEmpty())) {
                st.subtitleIndex = _wtoi(value);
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

CTvMediaServer::Stream CTvMediaServer::ParseHere(LPCWSTR url)
{
    Stream st = Parse(url);
    if (st.valid && st.plex) {
        if (m_clientId.IsEmpty()) {
            // this player's own id for Plex, kept so the server sees the same player each time
            m_clientId = CTvMode::GetText(_T("ServerClientId"));
            if (!IsSafeToken(m_clientId, 16, 64)) {
                m_clientId = L"mpc-hc-tv-" + NewSessionId();
                CTvMode::SetText(_T("ServerClientId"), m_clientId);
            }
        }
        st.clientId = m_clientId;
    }
    return st;
}

void CTvMediaServer::Report(Rep what, REFERENCE_TIME pos, bool paused, LPCWSTR eventName, bool watched)
{
    const Stream st = m_stream;
    const int generation = m_generation;
    pos = std::max<REFERENCE_TIME>(0, pos);
    if (st.plex) {
        // Plex: the timeline of the item the part belongs to (known once the lookup is in), in ms
        const REFERENCE_TIME dur = m_pMainFrame ? m_pMainFrame->GetDur() : 0;
        const LPCWSTR state = what == Rep::Stop ? L"stopped" : paused ? L"paused" : L"playing";
        Post([this, st, generation, pos, dur, state, watched] {
            CStringW ratingKey;
            LONGLONG runTime = 0;
            {
                std::lock_guard<std::mutex> lock(m_mx);
                if (m_lookup.generation == generation && m_lookup.refused) {
                    return;
                }
                if (m_lookup.generation == generation && m_lookup.done) {
                    ratingKey = m_lookup.ratingKey;
                    runTime = m_lookup.runTimeTicks;
                }
                if (ratingKey.IsEmpty() && m_early.url == st.url && m_early.done) {
                    ratingKey = m_early.found.ratingKey;
                    runTime = m_early.found.runTimeTicks;
                }
            }
            if (ratingKey.IsEmpty()) {
                return; // the part's item wasn't found: nothing to report to
            }
            const LONGLONG durMs = (runTime > 0 ? runTime : dur) / 10000;
            CStringW path;
            path.Format(L"/:/timeline?ratingKey=%s&key=%%2Flibrary%%2Fmetadata%%2F%s&state=%s&time=%lld&duration=%lld"
                        L"&identifier=com.plexapp.plugins.library", ratingKey.GetString(), ratingKey.GetString(), state, pos / 10000, durMs);
            DWORD status = Request(st, L"GET", path, "", nullptr);
            if (watched && Ok(status)) {
                status = Request(st, L"GET", L"/:/scrobble?identifier=com.plexapp.plugins.library&key=" + ratingKey, "", nullptr);
            }
            if (Refused(status)) {
                std::lock_guard<std::mutex> lock(m_mx);
                if (m_lookup.generation == generation) {
                    m_lookup.refused = true;
                }
            }
        });
        return;
    }
    const CStringW path = what == Rep::Start ? L"/Sessions/Playing" : what == Rep::Progress ? L"/Sessions/Playing/Progress"
                                                                                             : L"/Sessions/Playing/Stopped";
    CStringA body;
    body.Format("{\"ItemId\":\"%S\",\"MediaSourceId\":\"%S\",\"PlaySessionId\":\"%S\",\"PositionTicks\":%lld,\"IsPaused\":%s,"
                "\"CanSeek\":true,\"PlayMethod\":\"DirectStream\"%s%S%s}",
                st.itemId.GetString(), st.mediaSourceId.GetString(), st.playSessionId.GetString(), pos,
                paused ? "true" : "false", eventName ? ",\"EventName\":\"" : "", eventName ? eventName : L"", eventName ? "\"" : "");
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
    m_stream = ParseHere(CStringW(pMainFrame->lastOpenFile));
    if (!m_stream.valid) {
        return;
    }
    if (m_ownNext.IsEmpty() || m_stream.url != m_ownNext) {
        m_appItem = m_stream.itemId; // opened from outside: the page the app is on
    }
    m_ownNext.Empty();
    m_lastStream = m_stream;
    m_active = true;
    m_nNextAskAt = 0;
    m_nNextTries = 0;
    m_bFinished = false;
    m_tracksDone = !resume;
    m_nLoadedAt = GetTickCount64();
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
        m_bNextAnswered = m_bNextBusy = false;
    }
    // the lookup goes first: Plex reports need the item it finds
    if (resume || m_stream.plex || WantsNext(m_stream)) {
        // usually it was asked for while the file opened (and playback already started at the resume point);
        // still on its way, it's picked up by the timer
        bool started = false, asked = false;
        {
            std::lock_guard<std::mutex> lock(m_mx);
            if (m_early.url == m_stream.url) {
                asked = true;
                if (m_early.done) {
                    started = m_early.used;
                    m_lookup = m_early.found;
                    m_lookup.generation = m_generation;
                }
            }
        }
        m_resumeChecked = started || !resume;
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
    {
        Lookup now;
        {
            std::lock_guard<std::mutex> lock(m_mx);
            now = m_lookup;
        }
        if (now.done) {
            ApplyTracks(now); // the app's audio / subtitle choice, before much has played
        }
    }
    if (report) {
        Report(Rep::Start, pMainFrame->GetPos(), false); // already the resume point, usually
    }
    if (!m_timer) {
        m_timer = ::SetTimer(nullptr, 0, 250, TimerProc);
    }
}

// Plex: the address names a file part; resume and watched belong to the movie / episode that has it. Plex
// has no call for "the item of this part", so the libraries' movies and episodes are listed (asking Plex to
// filter by the part, which it may or may not do) and the one with this part is picked; the listing already
// has its saved position (viewOffset, ms) and length (duration, ms).
CTvMediaServer::Lookup CTvMediaServer::LookUpPlex(const Stream& st)
{
    Lookup found;
    CStringA resp;
    rapidjson::Document d;
    DWORD status = Request(st, L"GET", L"/library/sections", "", &resp);
    found.refused = Refused(status);
    std::vector<std::pair<CStringW, int>> sections; // key, type to list (1 movies, 4 episodes)
    if (Ok(status) && !d.Parse(resp.GetString()).HasParseError() && d.IsObject() && d.HasMember("MediaContainer")) {
        if (const rapidjson::Value* dirs = JsonArray(d["MediaContainer"], "Directory")) {
            for (const auto& dir : dirs->GetArray()) {
                const CStringW type = JsonString(dir, "type");
                const CStringW key = Digits(JsonId(dir, "key"));
                if (!key.IsEmpty() && (type == L"movie" || type == L"show")) {
                    if (sections.size() < kMaxSections) {
                        sections.emplace_back(key, type == L"movie" ? 1 : 4);
                    }
                }
            }
        }
    }
    for (const auto& sec : sections) {
        if (!found.ratingKey.IsEmpty()) {
            break;
        }
        CStringW path;
        path.Format(L"/library/sections/%s/all?type=%d&part.id=%s&includeGuids=0", sec.first.GetString(), sec.second, st.partId.GetString());
        resp.Empty();
        status = Request(st, L"GET", path, "", &resp, kMaxListing);
        if (!Ok(status) && !Refused(status)) { // no such filter here: the whole list
            path.Format(L"/library/sections/%s/all?type=%d&includeGuids=0", sec.first.GetString(), sec.second);
            resp.Empty();
            status = Request(st, L"GET", path, "", &resp, kMaxListing);
        }
        if (!Ok(status) || d.Parse(resp.GetString()).HasParseError() || !d.IsObject() || !d.HasMember("MediaContainer")) {
            continue;
        }
        const rapidjson::Value* items = JsonArray(d["MediaContainer"], "Metadata");
        for (rapidjson::SizeType i = 0; items && i < items->Size() && found.ratingKey.IsEmpty(); i++) {
            const rapidjson::Value& item = (*items)[i];
            const rapidjson::Value* media = JsonArray(item, "Media");
            for (rapidjson::SizeType m = 0; media && m < media->Size() && found.ratingKey.IsEmpty(); m++) {
                const rapidjson::Value* parts = JsonArray((*media)[m], "Part");
                for (rapidjson::SizeType p = 0; parts && p < parts->Size(); p++) {
                    if (JsonId((*parts)[p], "id") == st.partId) {
                        found.ratingKey = Digits(JsonId(item, "ratingKey"));
                        found.resumeTicks = JsonInt64(item, "viewOffset") * 10000;
                        found.runTimeTicks = JsonInt64(item, "duration") * 10000;
                        break;
                    }
                }
            }
        }
    }
    found.done = true;
    if (g_log) {
        CStringW l;
        l.Format(L"lookup: %u libraries, item %s, resume %lld s, length %lld s%s", static_cast<unsigned>(sections.size()),
                 found.ratingKey.IsEmpty() ? L"NOT FOUND" : found.ratingKey.GetString(), found.resumeTicks / 10000000,
                 found.runTimeTicks / 10000000, found.refused ? L", token refused" : L"");
        Log(l);
    }
    return found;
}

CTvMediaServer::Lookup CTvMediaServer::LookUp(const Stream& st)
{
    if (st.plex) {
        return LookUpPlex(st);
    }
    Lookup found;
    CStringA resp;
    CStringW user;
    DWORD status = Request(st, L"GET", L"/Users/Me", "", &resp);
    rapidjson::Document d;
    if (Ok(status) && !d.Parse(resp.GetString()).HasParseError()) {
        user = JsonString(d, "Id");
    }
    // the app's session (its device id is in the address): who is playing (Emby has no /Users/Me), and the
    // audio / subtitle tracks the app chose, when the address doesn't name them (Emby Theater reports them)
    int audioIndex = st.audioIndex, subtitleIndex = st.subtitleIndex;
    if (!st.deviceId.IsEmpty() && !Refused(status) && (user.IsEmpty() || audioIndex == -2 || subtitleIndex == -2)) {
        resp.Empty();
        const DWORD sessionStatus = Request(st, L"GET", L"/Sessions?DeviceId=" + st.deviceId, "", &resp);
        if (user.IsEmpty()) {
            status = sessionStatus;
        }
        if (Ok(sessionStatus) && !d.Parse(resp.GetString()).HasParseError() && d.IsArray() && d.Size() > 0) {
            const rapidjson::Value* session = &d[0];
            for (rapidjson::SizeType i = 0; i < d.Size(); i++) { // the one playing this item, if several
                if (d[i].IsObject() && d[i].HasMember("NowPlayingItem") && JsonId(d[i]["NowPlayingItem"], "Id") == st.itemId) {
                    session = &d[i];
                    break;
                }
            }
            if (user.IsEmpty()) {
                user = JsonString(*session, "UserId");
            }
            const bool playingThis = session->HasMember("NowPlayingItem") && JsonId((*session)["NowPlayingItem"], "Id") == st.itemId;
            if (playingThis && session->HasMember("PlayState") && (*session)["PlayState"].IsObject()) {
                const rapidjson::Value& ps = (*session)["PlayState"];
                if (audioIndex == -2 && ps.HasMember("AudioStreamIndex") && ps["AudioStreamIndex"].IsInt()) {
                    audioIndex = ps["AudioStreamIndex"].GetInt();
                }
                if (subtitleIndex == -2 && ps.HasMember("SubtitleStreamIndex") && ps["SubtitleStreamIndex"].IsInt()) {
                    subtitleIndex = ps["SubtitleStreamIndex"].GetInt();
                }
            }
            if (g_log) {
                CStringW l;
                l.Format(L"session: %u found, playing this item %s, chosen audio %d, subtitle %d (-2 = none given)",
                         d.Size(), playingThis ? L"yes" : L"no", audioIndex, subtitleIndex);
                Log(l);
            }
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
            found.user = user;
            found.series = JsonString(d, "SeriesName");
            found.title = JsonString(d, "Name");
            if (const LONGLONG episode = JsonInt64(d, "IndexNumber"); episode > 0 && JsonString(d, "Type") == L"Episode") {
                found.number.Format(L"S%lld E%lld", JsonInt64(d, "ParentIndexNumber"), episode);
            } else if (const LONGLONG year = JsonInt64(d, "ProductionYear"); year > 0 && JsonString(d, "Type") == L"Movie") {
                found.title.AppendFormat(L" (%lld)", year);
            }
            const CStringW series = JsonId(d, "SeriesId");
            if (JsonString(d, "Type") == L"Episode" && IsSafeToken(series, 1, 64)) {
                found.seriesId = series;
            }
            if (d.HasMember("UserData")) {
                found.resumeTicks = JsonInt64(d["UserData"], "PlaybackPositionTicks");
            }
            // the server numbers all streams of the file together; the player counts audio tracks, and
            // subtitle tracks inside the file, each from 1 (as /audiotrack and /subtitletrack do)
            const rapidjson::Value* sources = JsonArray(d, "MediaSources");
            const rapidjson::Value* source = sources && sources->Size() > 0 ? &(*sources)[0] : nullptr;
            for (rapidjson::SizeType i = 0; sources && i < sources->Size(); i++) {
                if (JsonId((*sources)[i], "Id") == st.mediaSourceId) {
                    source = &(*sources)[i];
                }
            }
            const rapidjson::Value* streams = source ? JsonArray(*source, "MediaStreams") : nullptr;
            int audioN = 0, subN = 0;
            bool externalSub = false;
            for (rapidjson::SizeType i = 0; streams && i < streams->Size(); i++) {
                const rapidjson::Value& s = (*streams)[i];
                const CStringW type = JsonString(s, "Type");
                const int index = static_cast<int>(JsonInt64(s, "Index"));
                const bool external = s.HasMember("IsExternal") && s["IsExternal"].IsBool() && s["IsExternal"].GetBool();
                if (type == L"Audio") {
                    audioN++;
                    if (index == audioIndex) {
                        found.audioNth = audioN;
                    }
                } else if (type == L"Subtitle") {
                    if (!external) {
                        subN++;
                    }
                    if (index == subtitleIndex) {
                        found.subtitleNth = external ? 0 : subN;
                        externalSub = external;
                    }
                }
            }
            if (subtitleIndex == -1) {
                found.subtitleNth = -1; // chosen: no subtitles
            }
            if (g_log && (audioIndex != -2 || subtitleIndex != -2)) {
                CStringW l;
                l.Format(L"tracks: audio %d of %d, subtitle %d of %d inside the file%s", found.audioNth, audioN, found.subtitleNth, subN,
                         externalSub ? L" (the chosen subtitle is a separate file: left to the player's own choice)" : L"");
                Log(l);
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

bool CTvMediaServer::WantsNext(const Stream& st)
{
    return !st.plex && AfxGetAppSettings().bTvMode;
}

// The address of another item, like the one the app gave: same server, path, key and device; its own media
// source and play session. The app's other parameters (tracks, limits) belong to its item and are left out.
CStringW CTvMediaServer::StreamUrl(const Stream& like, const CStringW& item, const CStringW& source, CStringW container)
{
    const int scheme = like.url.Find(L"://");
    const int pathAt = scheme > 0 ? like.url.Find(L'/', scheme + 3) : -1;
    if (pathAt < 0) {
        return L"";
    }
    const int queryAt = like.url.Find(L'?', pathAt);
    const CStringW path = queryAt > 0 ? like.url.Mid(pathAt, queryAt - pathAt) : like.url.Mid(pathAt);
    const int itemAt = path.Find(L"/" + like.itemId + L"/");
    if (itemAt < 0) {
        return L"";
    }
    const CStringW leaf = path.Mid(itemAt + like.itemId.GetLength() + 2);
    const bool original = leaf.Left(8).CompareNoCase(L"original") == 0;
    // "mkv"; Jellyfin may list several names for one kind ("mov,mp4,m4a,...")
    container.MakeLower();
    if ((L"," + container + L",").Find(L",mp4,") >= 0) {
        container = L"mp4";
    }
    const int comma = container.Find(L',');
    if (comma >= 0) {
        container = container.Left(comma);
    }
    if (!IsSafeToken(container, 2, 8)) {
        container = original ? L"mkv" : L"";
    }
    CStringW url = like.url.Left(pathAt) + path.Left(itemAt + 1) + item + (original ? L"/original" : L"/stream");
    if (!container.IsEmpty()) {
        url += L"." + container;
    }
    url += L"?MediaSourceId=" + source + L"&PlaySessionId=" + NewSessionId();
    if (!original) {
        url += L"&Static=true"; // the file as it is
    }
    int pos = 0;
    const CStringW query = queryAt > 0 ? like.url.Mid(queryAt + 1) : CStringW();
    CStringW pair = query.Tokenize(L"&", pos);
    while (pos >= 0) {
        const int eq = pair.Find(L'=');
        CStringW name = eq > 0 ? UrlDecode(pair.Left(eq)) : CStringW();
        name.MakeLower();
        if (name == L"api_key" || name == L"apikey" || name == L"x-emby-token" || name == L"x-mediabrowser-token" || name == L"deviceid") {
            url += L"&" + pair;
        }
        pair = query.Tokenize(L"&", pos);
    }
    return url;
}

// The next episode of the series that has a file. Specials (season 0) only follow specials.
// answered: the server said what follows, or that nothing does; else it is worth asking again.
CTvMediaServer::Next CTvMediaServer::LookUpNext(const Stream& st, const CStringW& user, const CStringW& seriesId, bool& answered)
{
    Next next;
    answered = false;
    rapidjson::Document d;
    CStringW id;
    const CStringW list = L"/Shows/" + seriesId + L"/Episodes?UserId=" + user;
    // from this episode on; a server that doesn't know StartItemId answers with other episodes: then the whole list
    for (int attempt = 0; attempt < 2; attempt++) {
        CStringA resp;
        const CStringW path = attempt == 0 ? list + L"&StartItemId=" + st.itemId + L"&Limit=30" : list;
        const DWORD status = Request(st, L"GET", path, "", &resp, kMaxListing, kNextTimeoutMs);
        if (Refused(status)) {
            answered = true;
            return next;
        }
        if (!Ok(status) || d.Parse(resp.GetString()).HasParseError()) {
            answered = false;
            continue;
        }
        answered = true;
        const rapidjson::Value* items = JsonArray(d, "Items");
        bool here = false, special = false;
        for (rapidjson::SizeType i = 0; items && i < items->Size() && id.IsEmpty(); i++) {
            const rapidjson::Value& item = (*items)[i];
            const bool season0 = item.IsObject() && item.HasMember("ParentIndexNumber") && JsonInt64(item, "ParentIndexNumber") == 0;
            if (!here) {
                here = JsonId(item, "Id").CompareNoCase(st.itemId) == 0;
                special = season0;
            } else if (JsonString(item, "LocationType") != L"Virtual" && (special || !season0) && // Virtual: known, but no file
                       IsSafeToken(JsonId(item, "Id"), 1, 64) && JsonId(item, "Id").CompareNoCase(st.itemId) != 0) {
                id = JsonId(item, "Id");
            }
        }
        if (here) {
            break; // found this one: what follows it (or nothing) is the answer
        }
    }
    if (!id.IsEmpty()) {
        CStringA resp;
        DWORD status = Request(st, L"GET", L"/Users/" + user + L"/Items/" + id, "", &resp, 4 * 1024 * 1024, kNextTimeoutMs);
        if (!Ok(status) && !Refused(status)) {
            resp.Empty();
            status = Request(st, L"GET", L"/Items/" + id + L"?userId=" + user, "", &resp, 4 * 1024 * 1024, kNextTimeoutMs);
        }
        answered = Ok(status) || Refused(status);
        if (Ok(status) && !d.Parse(resp.GetString()).HasParseError() && d.IsObject()) {
            const rapidjson::Value* sources = JsonArray(d, "MediaSources");
            const rapidjson::Value* source = sources && sources->Size() > 0 ? &(*sources)[0] : nullptr;
            CStringW sourceId = source ? JsonId(*source, "Id") : CStringW();
            if (!IsSafeToken(sourceId, 1, 64)) {
                sourceId = id;
            }
            next.url = StreamUrl(st, id, sourceId, source ? JsonString(*source, "Container") : CStringW());
            next.series = JsonString(d, "SeriesName");
            next.title = JsonString(d, "Name");
            const LONGLONG season = JsonInt64(d, "ParentIndexNumber"), episode = JsonInt64(d, "IndexNumber");
            if (episode > 0) {
                next.number.Format(L"S%lld E%lld", season, episode);
            }
            next.valid = Parse(next.url).valid;
        }
    }
    if (g_log) {
        Log(next.valid ? L"next episode: item " + id + L" " + next.number : CStringW(answered ? L"next episode: none" : L"next episode: no answer"));
    }
    return next;
}

bool CTvMediaServer::GetNext(Next& next)
{
    if (!m_active) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mx);
    if (m_nNextGeneration != m_generation || !m_next.valid) {
        return false;
    }
    next = m_next;
    return true;
}

// Asks what follows, beside the reports: a slow answer holds nothing up. If the first lookup got no answer (no title either), that
// goes first.
void CTvMediaServer::AskNext(const Lookup& lookup)
{
    const ULONGLONG now = GetTickCount64();
    if (now < m_nNextAskAt) {
        return;
    }
    const Stream st = m_stream;
    const int generation = m_generation;
    {
        std::lock_guard<std::mutex> lock(m_mx);
        if (m_bNextAnswered || m_bNextBusy) {
            return;
        }
        if (lookup.seriesId.IsEmpty() && !lookup.title.IsEmpty()) {
            m_bNextAnswered = true; // not an episode
            return;
        }
        m_bNextBusy = true;
    }
    m_nNextTries++;
    m_nNextAskAt = now + std::min(60000, 5000 * m_nNextTries);
    std::thread([this, st, generation, lookup] { // (this object stays until the process ends)
        Lookup known = lookup;
        if (known.seriesId.IsEmpty()) {
            known = LookUp(st);
        }
        Next next;
        bool answered = !known.title.IsEmpty() && known.seriesId.IsEmpty(); // not an episode
        if (!known.seriesId.IsEmpty()) {
            next = LookUpNext(st, known.user, known.seriesId, answered);
        }
        std::lock_guard<std::mutex> lock(m_mx);
        if (m_lookup.generation != generation) {
            return; // another file by now
        }
        if (m_lookup.title.IsEmpty() && !known.title.IsEmpty()) {
            known.generation = generation;
            known.refused |= m_lookup.refused;
            m_lookup = known;
        }
        m_bNextBusy = false;
        m_bNextAnswered = answered;
        m_next = next;
        m_nNextGeneration = generation;
    }).detach();
}

bool CTvMediaServer::NextPending()
{
    if (!m_active || !WantsNext(m_stream)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mx);
    return !m_bNextAnswered && !m_lookup.refused;
}

void CTvMediaServer::AskNextNow()
{
    m_nNextAskAt = 0;
}

void CTvMediaServer::StartsNext(LPCWSTR url)
{
    m_ownNext = url;
}

bool CTvMediaServer::GetPlaying(Next& playing)
{
    std::lock_guard<std::mutex> lock(m_mx);
    if (!m_active) {
        return false;
    }
    const Lookup& found = !m_lookup.done && m_early.done && m_early.url == m_stream.url ? m_early.found : m_lookup;
    playing = Next();
    playing.series = found.series;
    playing.title = found.title;
    playing.number = found.number;
    return found.done && !found.title.IsEmpty();
}

bool CTvMediaServer::Waiting()
{
    std::lock_guard<std::mutex> lock(m_mx);
    return m_active && !m_stream.plex && !m_lookup.done && !(m_early.done && m_early.url == m_stream.url);
}

void CTvMediaServer::ShowInAppOnceClosed()
{
    if (!m_lastStream.valid || m_lastStream.plex || m_lastStream.deviceId.IsEmpty() || m_lastStream.itemId == m_appItem ||
            !CTvMode::IsOn(TvOpt::NextInApp)) {
        return;
    }
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) {
        return;
    }
    CStringW command;
    command.Format(L"\"%s\" %s %lu", exe, kShowItemSwitch, GetCurrentProcessId());
    SetEnvironmentVariableW(kShowItemUrl, m_lastStream.url);
    SetEnvironmentVariableW(kShowItemLog, g_log ? L"1" : nullptr);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    // no inherited handles: the app would wait for this one too
    if (CreateProcessW(exe, command.GetBuffer(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    command.ReleaseBuffer();
    SetEnvironmentVariableW(kShowItemUrl, nullptr);
    SetEnvironmentVariableW(kShowItemLog, nullptr);
}

bool CTvMediaServer::RunShowItem()
{
    if (__argc != 3 || _wcsicmp(__wargv[1], kShowItemSwitch) != 0) {
        return false;
    }
    CStringW url;
    const DWORD size = GetEnvironmentVariableW(kShowItemUrl, nullptr, 0);
    if (size > 1 && size < 8192) {
        GetEnvironmentVariableW(kShowItemUrl, url.GetBuffer(size), size);
        url.ReleaseBuffer();
    }
    SetEnvironmentVariableW(kShowItemUrl, nullptr);
    g_log = GetEnvironmentVariableW(kShowItemLog, nullptr, 0) > 0;
    const Stream st = Parse(url);
    if (!st.valid || st.plex || st.deviceId.IsEmpty()) {
        return true;
    }
    if (HANDLE player = OpenProcess(SYNCHRONIZE, FALSE, wcstoul(__wargv[2], nullptr, 10))) {
        const bool closed = WaitForSingleObject(player, 30000) == WAIT_OBJECT_0;
        CloseHandle(player);
        if (!closed) {
            return true;
        }
    }
    Sleep(2000); // the app notices that its player has closed, and comes back to its page
    CStringA resp;
    rapidjson::Document d;
    if (!Ok(Request(st, L"GET", L"/Sessions?DeviceId=" + st.deviceId, "", &resp)) || d.Parse(resp.GetString()).HasParseError() || !d.IsArray()) {
        return true;
    }
    CStringW session, user;
    for (rapidjson::SizeType i = 0; i < d.Size(); i++) {
        if (JsonString(d[i], "DeviceId") != st.deviceId || !IsSafeToken(JsonString(d[i], "Id"), 1, 64)) {
            continue;
        }
        const bool controlled = d[i].HasMember("SupportsRemoteControl") && d[i]["SupportsRemoteControl"].IsBool() && d[i]["SupportsRemoteControl"].GetBool();
        if (controlled || session.IsEmpty()) {
            session = JsonString(d[i], "Id");
            user = JsonString(d[i], "UserId");
        }
        if (controlled) {
            break;
        }
    }
    if (session.IsEmpty()) {
        Log(L"show in the app: its session wasn't found");
        return true;
    }
    CStringW name = L"Episode";
    resp.Empty();
    if (IsSafeToken(user, 8, 64) && Ok(Request(st, L"GET", L"/Users/" + user + L"/Items/" + st.itemId, "", &resp)) &&
            !d.Parse(resp.GetString()).HasParseError() && !JsonString(d, "Name").IsEmpty()) {
        name = JsonString(d, "Name");
    }
    Request(st, L"POST", L"/Sessions/" + session + L"/Viewing?ItemType=Episode&ItemId=" + st.itemId + L"&ItemName=" + UrlEncode(name), "", nullptr);
    return true;
}

void CTvMediaServer::MarkFinished()
{
    m_bFinished = m_active;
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
    const bool resume = CTvMode::IsOn(TvOpt::ServerResume);
    if (!resume && !CTvMode::IsOn(TvOpt::ServerReport)) {
        return;
    }
    const Stream st = ParseHere(url);
    if (!st.valid || (!resume && !st.plex && !WantsNext(st))) { // reporting alone needs no lookup, except for Plex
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
        m_early.url = st.url;
        m_early.resume = resume;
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
    if (!url || m_early.url.IsEmpty() || m_early.url != url || !m_early.resume) {
        return 0;
    }
    // the stream itself took a while to open; give the server up to 3 s from the start of the open (on the
    // window's own thread, where the remote would stop responding, 1 s: a later answer still moves playback)
    const bool uiThread = AfxGetApp() && GetCurrentThreadId() == AfxGetApp()->m_nThreadID;
    const ULONGLONG limit = uiThread ? 1000 : 3000;
    const ULONGLONG waited = GetTickCount64() - m_early.started;
    if (!m_early.done && waited < limit) {
        m_cv.wait_for(lock, std::chrono::milliseconds(limit - waited), [this] { return m_early.done; });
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

// Once per file: the audio / subtitle tracks the app chose, unless the command line already named them
// (/audiotrack, /subtitletrack win) or the app chose nothing
void CTvMediaServer::ApplyTracks(const Lookup& lookup)
{
    if (m_tracksDone) {
        return;
    }
    m_tracksDone = true;
    if (CTvTracks::LaunchSwitchesGiven() || (lookup.audioNth == 0 && lookup.subtitleNth == 0) || !m_pMainFrame) {
        return;
    }
    // a late answer doesn't undo a track the user may have picked by now
    if (GetTickCount64() - m_nLoadedAt > 5000) {
        Log(L"the app's tracks came too late: left as they are");
        return;
    }
    CTvTracks::SelectNth(m_pMainFrame, lookup.audioNth, lookup.subtitleNth);
    if (g_log) {
        CStringW l;
        l.Format(L"applied the app's tracks: audio %d, subtitle %d", lookup.audioNth, lookup.subtitleNth);
        Log(l);
    }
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
        if (!m_lookup.done && m_early.url == m_stream.url && m_early.done) {
            // the lookup started while the file opened came in after it had opened
            const bool refused = m_lookup.refused;
            m_lookup = m_early.found;
            m_lookup.generation = m_generation;
            m_lookup.refused |= refused;
        }
        lookup = m_lookup;
    }
    if (lookup.refused) {
        Stop(); // the server doesn't take this key: nothing more to send
        return;
    }
    if (!m_tracksDone && lookup.done) {
        ApplyTracks(lookup);
    }
    if (lookup.done && WantsNext(m_stream)) {
        AskNext(lookup); // until it is answered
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
                Report(Rep::Progress, lookup.resumeTicks, paused, L"timeupdate");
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
            Report(Rep::Progress, pos, paused,
                   paused != m_lastPaused ? (paused ? L"pause" : L"unpause") : L"timeupdate");
            m_lastSent = now;
        }
    }
    m_lastPos = pos;
    m_lastPaused = paused;
    m_lastTick = now;
    CTvMenu::Instance().OnServerTick(m_pMainFrame); // last: it may close this file for the next episode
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
        const bool finished = m_nearEnd || m_bFinished;
        if (finished && dur > 0) {
            pos = dur; // played to the end (MPC-HC may already be back at the start): watched
        }
        Report(Rep::Stop, pos, false, nullptr, finished && dur > 0);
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
    ShowInAppOnceClosed();
    {
        std::lock_guard<std::mutex> lock(m_mx);
        m_quit = true; // nothing new from here on; what's queued (the last report) still goes out
    }
    // let the last report go out, but don't hold the player's exit up for long
    std::unique_lock<std::mutex> lock(m_mx);
    m_cv.wait_for(lock, std::chrono::milliseconds(kTimeoutMs + 1000), [this] { return m_jobs.empty() && !m_busy; });
}
