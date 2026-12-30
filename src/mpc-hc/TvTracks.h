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

#include <vector>

class CMainFrame;

// One audio or subtitle track as shown in the TV lists.
struct TvTrack {
    int index = -1;         // index for CMainFrame::SetAudioTrackIdx / SetSubtitleTrackIdx
    CStringW title;         // e.g. "Japanese - TrueHD 7.1 - Default"
    CStringW detail;        // raw stream name from the splitter/file, shown dimmed (may be empty)
    bool isCurrent = false;
    bool external = false;  // subtitles: a separate subtitle file, not a track inside the media file
    bool isVirtual = false; // subtitles: the splitter's "No subtitles" / "Forced Subtitles (auto)" entries
    LCID lcid = 0;          // its language, 0 = not given
    CStringW name;          // the stream's own name, cleaned
    CStringW format;        // "TrueHD 7.1", "SRT" ...
    bool forced = false;
};

// Read-only view of the player's audio and subtitle tracks, built the same way as
// CMainFrame::SetupAudioSubMenu / SetupSubtitlesSubMenu so the indexes match.
// Selection goes through the player's own setters, so its automatic track
// selection rules (preferred languages) are untouched.
class CTvTracks
{
public:
    // Returns false when audio tracks can't be listed (e.g. DVD, nothing loaded).
    static bool GetAudio(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks);
    static void SelectAudio(CMainFrame* pMainFrame, int index);

    // With VSFilter / XySubFilter: the splitter's subtitle streams, as in the player's Subtitles menu, then
    // the subtitle files the filter loaded.
    // Returns false when subtitles can't be switched (nothing loaded, or no renderer that shows them).
    // subtitlesOn is false when subtitles are turned off (the "Off" row is current).
    static bool GetSubtitles(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks, bool& subtitlesOn);
    static void SelectSubtitle(CMainFrame* pMainFrame, int index); // -1 = off

    // Subtitle delay in ms; false when the renderer doesn't support it.
    static bool GetSubtitleDelay(CMainFrame* pMainFrame, int& delayMs);
    static void ChangeSubtitleDelay(CMainFrame* pMainFrame, int deltaMs);

    // Audio delay in ms (MPC-HC's audio switcher, same as its own audio delay keys).
    static bool GetAudioDelay(CMainFrame* pMainFrame, int& delayMs);
    static void ChangeAudioDelay(CMainFrame* pMainFrame, int deltaMs);

    // Short text for the main list, e.g. "Japanese - TrueHD 7.1" or "Off".
    static CStringW CurrentAudioSummary(CMainFrame* pMainFrame);
    static CStringW CurrentSubtitleSummary(CMainFrame* pMainFrame);

    // Launch switches, so a media server can pass the tracks it chose:
    //   /audiotrack <n>      the Nth audio track (1-based, audio tracks only)
    //   /subtitletrack <n>   the Nth subtitle track inside the file (1-based, file order; subtitle
    //                        files next to it and the splitter's virtual entries are not counted)
    //   /subtitletrack off   subtitles off
    // An out-of-range number or an unknown value is ignored. Applied once, after the file has opened,
    // so they win over the automatic (preferred language) selection for that file only.
    static bool ParseLaunchSwitch(const CString& name, const CString& value); // false: not one of these
    static void ClearLaunchSwitches();
    static void ApplyLaunchSwitches(CMainFrame* pMainFrame);
    static bool LaunchSwitchesGiven(); // the file now playing was opened with one of them
    // The same choice from elsewhere (a media server's chosen tracks): audio / subtitle as the switches
    // count them, 0 = leave as it is, subtitle -1 = off
    static void SelectNth(CMainFrame* pMainFrame, int audio, int subtitle);
    // Remembers the tracks playing now for the file opened next, if that is this one ("" forgets them): the same
    // language and kind of track there, or subtitles off. What has no match is left to the player's own rules.
    static void KeepFor(CMainFrame* pMainFrame, const CStringW& file);

private:
    static bool HasSubtitleFilter(CMainFrame* pMainFrame); // VSFilter / XySubFilter draw the subtitles
    static int FilterFileCount(CMainFrame* pMainFrame);    // subtitle files that filter has loaded itself
    static void GetFilterSubtitles(CMainFrame* pMainFrame, std::vector<TvTrack>& tracks, bool& subtitlesOn);
    static void SelectFilterSubtitle(CMainFrame* pMainFrame, int index); // -1 = off
    static bool ApplyKept(CMainFrame* pMainFrame);
};
