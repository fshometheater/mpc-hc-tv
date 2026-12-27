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

#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

class CMainFrame;

// Playing a Jellyfin / Emby stream address (".../Videos/<item>/stream?...&api_key=..."), as apps such as
// Plezy hand to an external player: the player tells the server what plays, where, when it's paused and
// when it stops (so "Continue watching" and "watched" stay right), and starts where the server says the
// item was stopped. Uses only that address's server and key, sent nowhere else (no redirects followed,
// certificates checked); the key is never logged or stored. Off with TV options > Player.
class CTvMediaServer
{
public:
    static CTvMediaServer& Instance();

    // A stream address of a Jellyfin / Emby server, split up
    struct Stream {
        bool valid = false;
        bool secure = false;
        bool plex = false;      // a Plex file part: /library/parts/<part>/<n>/file.ext?X-Plex-Token=...
        CStringW url;
        CStringW host;
        WORD port = 0;
        CStringW base;          // the path before "/Videos/" or "/library/parts/" ("" or e.g. "/emby", "/jellyfin")
        CStringW itemId, mediaSourceId, playSessionId, deviceId, key;
        int audioIndex = -2, subtitleIndex = -2; // tracks chosen in the app, if the address names them (-2 = not)
        CStringW partId;        // Plex: the file part (the item it belongs to is looked up)
        CStringW clientId;      // Plex: this player's id, sent with every request
    };
    static Stream Parse(LPCWSTR url);

    // A file starts opening: a stream's resume position is asked for now, while the stream opens
    void Prefetch(LPCWSTR url);
    // Where the file should start, while it opens (any thread; waits a little for the server's answer
    // when it isn't in yet); 0 = from the start / not a stream
    REFERENCE_TIME StartPosition(LPCWSTR url, REFERENCE_TIME duration);
    void OnMediaLoaded(CMainFrame* pMainFrame); // a file has opened
    void OnCloseMedia();                        // it's closing (the graph is still there)

    // Jellyfin / Emby: the episode after the one playing, looked up while it plays (UI thread)
    struct Next {
        bool valid = false;
        CStringW url;           // its stream address, made from the one playing (same server, key and device)
        CStringW series, title;
        CStringW number;        // "S2 E5", "" if the server doesn't number it
    };
    bool GetNext(Next& next);   // false: none (a film, the last episode, not such a stream, no answer yet)
    bool NextPending();           // an episode, and the server hasn't said yet what follows (slow or no answer): it is asked again
    void AskNextNow();            // ... at once
    void StartsNext(LPCWSTR url); // the player itself opens this one next (not the app)
    // What plays, as the server calls it (UI thread). False: not known (yet: see Waiting)
    bool GetPlaying(Next& playing);
    bool Waiting();             // the server was asked and hasn't answered yet
    // "/tvshowitem <process>": a second, windowless start of the player that waits for the first to close and then has
    // the app open the page of the last episode (an app ignores that while it thinks its player still runs)
    static bool RunShowItem();
    void MarkFinished();        // the file playing counts as played to the end, also when it's closed during the credits
    void Shutdown();                            // the player is closing: last reports out (a few seconds at most)

private:
    CTvMediaServer() = default;
    ~CTvMediaServer();

    static void CALLBACK TimerProc(HWND, UINT, UINT_PTR, DWORD);
    void OnTimer();
    void ShowInAppOnceClosed();
    Stream m_lastStream;        // the last one opened
    CStringW m_appItem;         // the item the app started the player with
    CStringW m_ownNext;         // see StartsNext
    void Post(std::function<void()> job);
    enum class Rep { Start, Progress, Stop };
    void Report(Rep what, REFERENCE_TIME pos, bool paused, LPCWSTR eventName = nullptr, bool watched = false);
    void Stop();
    Stream ParseHere(LPCWSTR url); // Parse, with this player's Plex id
    CStringW m_clientId;

    // UI thread
    CMainFrame* m_pMainFrame = nullptr;
    Stream m_stream;
    bool m_active = false;
    UINT_PTR m_timer = 0;
    REFERENCE_TIME m_lastPos = 0;
    bool m_lastPaused = false;
    bool m_nearEnd = false;
    bool m_resumeChecked = false;
    ULONGLONG m_lastSent = 0, m_lastTick = 0;
    int m_generation = 0;

    // shared with the worker
    std::mutex m_mx;
    std::condition_variable m_cv;
    std::deque<std::function<void()>> m_jobs;
    std::thread m_thread;
    bool m_quit = false;
    bool m_busy = false;
    struct Lookup {
        int generation = -1;
        bool done = false;
        bool refused = false;   // the server didn't accept the key: no more reports for this file
        LONGLONG resumeTicks = 0, runTimeTicks = 0;
        CStringW ratingKey;     // Plex: the item the file part belongs to
        CStringW series, title, number; // Jellyfin / Emby: as in Next
        CStringW user, seriesId; // Jellyfin / Emby: who is playing; the series when the item is an episode
        int audioNth = 0, subtitleNth = 0; // the app's chosen tracks, counted as CTvTracks::SelectNth does
    } m_lookup;
    bool m_tracksDone = false;
    ULONGLONG m_nLoadedAt = 0; // when the file opened (the app's tracks only apply in its first seconds)
    void ApplyTracks(const Lookup& lookup);
    struct Early {
        CStringW url;
        int id = 0;
        ULONGLONG started = 0;
        bool done = false, used = false, resume = false;
        Lookup found;
    } m_early;
    static Lookup LookUpPlex(const Stream& st);
    int m_earlyIds = 0;
    static Lookup LookUp(const Stream& st);
    static bool WantsNext(const Stream& st); // TV Mode, not Plex: the lookup is needed for the next episode too
    static Next LookUpNext(const Stream& st, const CStringW& user, const CStringW& seriesId, bool& answered);
    void AskNext(const Lookup& lookup);
    static CStringW StreamUrl(const Stream& like, const CStringW& item, const CStringW& source, CStringW container);
    Next m_next;                // shared with the worker, for m_nNextGeneration
    int m_nNextGeneration = -1;
    bool m_bNextAnswered = false, m_bNextBusy = false; // shared with the worker, for m_lookup.generation
    ULONGLONG m_nNextAskAt = 0; // UI thread: not before
    int m_nNextTries = 0;       // UI thread
    bool m_bFinished = false;   // UI thread, see MarkFinished
    static REFERENCE_TIME ResumeAt(const Lookup& found, REFERENCE_TIME duration);
};
