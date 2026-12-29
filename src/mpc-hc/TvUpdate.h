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

#include <atomic>
#include <memory>
#include <vector>

// Settings > Updates: asks GitHub for this player's newest release, downloads its installer, checks it against the
// SHA-256 GitHub gives for the file, and hands over to it. Nothing is asked or loaded unless the user starts it or has
// switched the automatic check on (MPC-HC's own "check for updates" setting, off by default).
//
// Everything here runs on the player's main thread; the network and the file are a worker's, which only knows its job.
class CTvUpdate
{
public:
    enum class State { Idle, Checking, Current, Available, Failed };
    enum class Load { None, Loading, Ready, Failed, Installing };
    struct NoteLine {
        CStringW text;
        bool heading = false;
        bool bullet = false;
    };

    static CTvUpdate& Instance();

    void AtStart();                      // the player has started: the automatic check, when it is on and due
    void Check();                        // now
    State GetState() const { return m_state; }
    CStringW Version() const { return m_found; } // the newest version found, "" = none newer than this one
    static CStringW OwnVersion();        // this player's
    CStringW Newest() const;             // GitHub's as last heard, newer or not, also in an earlier run; "" = never
    bool Waiting() const;                // there is one, not skipped, and the check is on: the mark on the Settings button
    bool HasDetails() const { return !m_release.url.IsEmpty(); }
    LONGLONG Size() const { return m_release.size; }
    CStringW LastCheck() const;          // "" = never
    std::vector<NoteLine> Notes() const; // what's new, from the release's text

    bool IsSkipped() const { return m_skipped; }
    void Skip(bool on);

    static bool IsInstalled();           // by the installer (not a portable copy, which it can't update)
    void Download();
    void CancelDownload();
    Load GetLoad() const { return m_load; }
    int Percent() const;
    bool OnExit() const { return m_onExit; }
    void SetOnExit(bool on);             // install it when the player closes
    void Install();                      // now: the player closes once the installer has started
    void AtExit();                       // the player is closing

    int Revision() const { return m_revision; } // another number: something on the page changed

private:
    struct Release {
        CStringW version;
        CStringW notes;
        CStringW url;
        CStringW name;
        CStringA sha256;                 // 64 lower case hex digits
        LONGLONG size = 0;
    };
    struct Job {
        std::atomic<bool> done = false, ok = false, cancel = false;
        std::atomic<LONGLONG> bytes = 0;
        Release release;                 // checking: the answer. Loading: what to load
        CStringW file;
    };

    static bool ReadRelease(const CStringA& json, Release& release);
    static bool FetchRelease(Release& release);
    static bool LoadFile(Job& job);
    static bool HashMatches(HANDLE file, const CStringA& sha256);
    HANDLE StartInstaller(bool restart, HANDLE& lock); // the installer's process, nullptr = it didn't start
    void Tick();
    void ReadFound();
    void StartTimer();
    void RemoveOldDownloads() const;
    static void CALLBACK OnTimer(HWND, UINT, UINT_PTR, DWORD) { Instance().Tick(); }

    State m_state = State::Idle;
    Load m_load = Load::None;
    Release m_release;                   // the newest one, once asked for in this run
    CStringW m_file;                     // loaded and checked
    CStringW m_found;                    // see ReadFound
    bool m_skipped = false;
    std::shared_ptr<Job> m_check, m_loading;
    bool m_onExit = false;
    bool m_noticeWaits = false;
    HANDLE m_installer = nullptr, m_installerLock = nullptr;
    UINT_PTR m_timer = 0;
    int m_revision = 0;
    int m_percentSeen = -1;
};
