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

#include <mvrInterfaces.h>
#include <vector>
#include <array>
#include "TvInfo.h"
#include "TvBackup.h"
#include "TvMadVrProfiles.h"
#include "TvShape.h"
#include "TvCurve.h"
#include "TvHdrOsd.h"
#include "TvMediaServer.h"
#include "TvMode.h"
#include "TvThumbs.h"

// Info > Scopes (waveform, tone curve; TvScopes.cpp) is held back from tv-mode for now: 0 = no Scopes
// tab and nothing measured. Work on it continues on the feature/tv-scopes branch, where this is 1.
#ifndef TV_SCOPES
#define TV_SCOPES 0
#endif

class CMainFrame;

// Remote-navigable TV overlay drawn over madVR through madVR's own bitmap OSD
// (IMadVROsdServices::OsdSetBitmap), so no window is put on top of the video and
// keyboard focus never leaves the main frame. Inert unless started with /tv.
//
// Control bar (bottom of the screen), opened with Down, Enter (play/pause) or
// Left/Right (starts seeking):
//   seek row:    current time ---o--------- duration
//   button row:  |<  -10  >/||  +30  >|   Ends at 21:48        CC  audio  settings
// Up/Down switch rows (Up from the seek row hides the bar), Left/Right move between
// buttons or move a seek preview (tap 10 s, held keys go faster; the jump happens
// 0.8 s after the last press or at once with Enter, Back cancels it). Enter presses
// a button. The bar hides after 5 s while playing and stays up while paused.
//
// Lists (centered panel): "Settings" (gear button: Audio >, Subtitles >, Subtitle delay,
// TV options >, MPC-HC options, Desktop mode, Close), the Audio / Subtitles track lists
// and "TV options" (CTvMode's TvOpt list: when to show the controls, hide delays, skip
// and seek steps, delay step, sizes). Back goes up one level, back to
// the bar when opened from it. Selecting a track applies it at once and closes.
// On the Playback list, Left/Right on Audio / Subtitles step through tracks in place
// (applied after a short pause, or at once when the list closes or opens fully).
//
// Panels fade in/out, lists close after 10 s without a key, and everything follows
// output size changes. Commands bindable in Options > Player > Keys: "TV Mode: Menu"
// (toggles the bar), "TV Mode: Audio List", "TV Mode: Subtitle List".
class CTvMenu
{
public:
    static CTvMenu& Instance();
    CStringW MadVrSdrGamut();            // Info panel: the gamut madVR sends SDR in for this display ("BT.2020"), "" if unknown

    // Hooks called from CMainFrame (marked "// TV MODE" there).
    bool PreTranslateMessage(CMainFrame* pMainFrame, const MSG* pMsg);
    void OnCloseMedia();
    void OnOpening(LPCWSTR path);                // a file starts opening
    void OnPaused(CMainFrame* pMainFrame);      // end of CMainFrame::OnPlayPause (any way of pausing)
    void OnMediaLoaded(CMainFrame* pMainFrame); // end of CMainFrame::OnFilePostOpenmedia
    // CTvUpdate: a new version is out. False: not a good moment yet (it asks again)
    bool ShowUpdateNotice(const CStringW& version, bool whilePlaying);
    void CloseForUpdate();  // its installer runs: the player makes room
    void UpdateRefused();   // ... or didn't get Windows' permission
    // The next episode of a Jellyfin / Emby series (CTvMediaServer::GetNext): a pop-up near the end, started at the end
    void OnServerTick(CMainFrame* pMainFrame);    // a few times a second while a server's stream plays: time for the pop-up?
    bool OnPlaybackEnded(CMainFrame* pMainFrame); // start of CMainFrame::DoAfterPlaybackEvent; true = taken care of
    bool OnSkipToNext(CMainFrame* pMainFrame);    // "next" with no chapter left; true = the next episode opens
    // ID_TV_MENU (toggle bar), ID_TV_AUDIO, ID_TV_SUBTITLES: bindable in Options > Player > Keys.
    void OnCommand(CMainFrame* pMainFrame, UINT nID);

    void OnShapeCommand(CMainFrame* pMainFrame, UINT nID); // ID_TV_SHAPE_*: a menu shape, or the next one
    void OnShapeChanged();               // CTvShape: draw with the new shape
    double MadVrLensFactor();            // madVR's lens stretch for the display in use, 1 = no lens (or not madVR)
    bool MadVrMovesSubtitles();          // into the picture, between black bars it finds
    RECT MadVrMask(bool& inPicture);     // the borders madVR keeps free (all 0 = none), and if its messages go inside the picture

    bool IsOpen() const { return m_bOpen; }
    void ForceClose(); // leaving TV Mode: close at once, no fade
    static bool KeepsDiscPlaylist(CMainFrame* pMainFrame); // opening the file again: stay on this Blu-ray playlist

private:
    CTvMenu() = default;
    ~CTvMenu();
    CTvMenu(const CTvMenu&) = delete;
    CTvMenu& operator=(const CTvMenu&) = delete;

    // MiniSeek: Left/Right seeking with only a small time indicator ("Show controls when seeking" off)
    // VideoInfo / AudioInfo: read-only info panels (Basic / Extended / Nightmare, Left/Right)
    // ColourPicker: custom accent colour (Hue / Saturation / Lightness bars, remote and mouse)
    enum class Page { None, Bar, MiniSeek, Main, Audio, Subtitles, Options, VideoInfo, AudioInfo, ColourPicker, SubStyle, OptionsSection,
                      MadVR, Lav, Video, Advanced, Chapters, Pause, Scopes,
                      NextUp = 100, // near the end of a media server's episode: play the next one? (a number of its own)
                      CardPlace = 101, // Info card > position: the card itself, moved with the arrows
                      Curve = 102,     // Subtitle options: a curve and its presets over the film (CTvCurve)
                      Quit = Scopes + 1, // Quit: Back with nothing open (exit, fullscreen, restart)
                      BarAdd,   // editing the bar in place: the "+" list (hidden buttons, a separator)
                      Backup, BackupFiles, BackupRestore, // Settings > Backup and restore (TvBackup)
                      Choices,  // OK on a setting with several values: the list of them
                      About,    // Settings > About: versions and the PC (TvAbout)
                      SubTexture, // Subtitle style > Maximum texture resolution: its sizes
                      MenuShape, // Video > Menu shape: for anamorphic lenses (TvShape)
                      Profiles, // madVR panel > Profiles: madVR's profile groups (TvMadVrProfiles)
                      KeyAdd,   // Button / key mapping > Add a shortcut: the bar's buttons
                      Playlists, // the playlists of the Blu-ray that's playing
                      Updates,  // Settings > Updates (TvUpdate)
                      UpdateNotes }; // ... what's new in the version found
    // Settings-type pages: may be as tall as the band between 5 % from the top and the control bar
    static bool IsBandPage(Page p) {
        return p == Page::Main || p == Page::Options || p == Page::OptionsSection || p == Page::MadVR || p == Page::Lav ||
               p == Page::Chapters || p == Page::Playlists ||
               p == Page::Video || p == Page::Advanced || p == Page::Backup || p == Page::BackupFiles || p == Page::BackupRestore ||
               p == Page::Choices || p == Page::About || p == Page::Profiles || p == Page::Updates || p == Page::UpdateNotes;
    }
    static bool IsInfoPage(Page p) { return p == Page::VideoInfo || p == Page::AudioInfo; }

    enum class RowKind {
        OpenAudio,
        OpenSubtitles,
        SubtitleDelay,
        AudioDelay,
        OpenOptions,   // "TV options >" page
        OpenPicker,    // "Custom color >" (colour picker page)
        Option,        // one TvOpt (data), Left/Right or Enter step through its choices
        ResetOptions,  // all TV options back to defaults
        MpcOptions,    // MPC-HC's own Options dialog (mouse)
        DesktopMode,   // leave TV Mode
        ExitPlayer,    // close MPC-HC (File > Exit)
        ToggleFullscreen, // enter / leave fullscreen (View > Full Screen)
        RestartPlayer, // close MPC-HC and start it again with the same file at the same place
        ReopenToApply, // Video page: reopen the file so a new renderer is used
        OwnSubRenderer, // Subtitles list, nothing draws subtitles: use the internal renderer, reopen the file
        SubRenderer,    // Subtitle options: the subtitle renderer (Options > Playback > Output)
        Close,
        AudioTrack,
        SubtitleOff,
        SubtitleTrack,
        Info, // not selectable content, e.g. "No audio tracks"
        Heading, // section title on the TV options page; never focused
        OpenSubStyle, // "Subtitle options" page (from the Subtitles list and TV options)
        ResetSubStyle, // subtitle style back to this build's defaults
        OpenSection,   // TV options: open one submenu (data = section index)
        BarItemRow,    // Bar buttons submenu: one bar button (data = index in BarLayout())
        KeyRow,        // Remote keys submenu: one action (data = index in the action list)
        MadVrSetting,  // madVR panel: a madVR setting changed with Left/Right (data = index in the list)
        MadVrStats,    // madVR panel: statistics on / off (Ctrl+J)
        MadVrOpenSub,  // madVR panel: open a submenu (data = submenu)
        MadVrAction,   // madVR panel: a button (data = MadVrActionId)
        MadVrReset,    // madVR submenus: this page back to madVR's defaults (OK twice), then undo
        MadVrModeTags, // madVR display modes: one line of mode tags (data = first mode, data2 = count)
        OpenLav,       // Settings: LAV Audio (data 0) / LAV Video (data 1) page
        LavSetting,    // LAV page: one setting (data = index in the LAV table), Left/Right change it, OK flips an on / off
        LavAction,     // LAV page: open LAV's own settings window (data 0 audio, 1 video)
        OpenMadVr,     // Settings / Video: the madVR panel
        VideoRenderer, // Video: MPC-HC's video renderer (Left/Right; applies from the next file)
        ShadersRow,    // Video: MPC-HC's pixel shaders on / off
        OpenVideo,     // Settings: the Video page
        OpenAdvanced,  // Settings: the full dialogs (mouse)
        AddSeparator,  // Control bar > Buttons: add a separator (then placed with Up / Down)
        MadVrDevice,   // madVR panel, several displays: which madVR device the settings are for (Left/Right)
        ChapterRow,    // Chapters list: one chapter (data = index in GetChapters()), OK jumps there
        ArrowRow,      // Button / key mapping: an arrow's tap / hold action during playback (data = slot 0-7)
        BarEditStart,  // Control bar > Buttons: edit the buttons on the bar itself
        BarAddItem,    // the bar's "+" list: add this button (data = BarButton) or a separator
        OpenBackup,    // Settings: Backup and restore
        BackupPart,    // Backup / Restore page: one part on / off (data = CTvBackup::Part)
        BackupNow,     // Backup page: back up the selected items
        BackupOpenList,// Backup page: restore from a backup (the list, or a file dialog)
        BackupFile,    // backups list: one file (data = index in m_backupList)
        BackupRestoreNow, // Restore page: restore the selected items (OK twice)
        ChoiceItem,    // Choices list: one value (data = index in m_choices), OK picks it
        BackupKeepDevices, // Restore page, backup from another PC: keep this PC's audio and display devices (on / off)
        OpenAbout,     // Settings: About
        OpenSubTexture,  // Subtitle options: the maximum texture resolution page
        SubTextureSize,  // ... one of its sizes, or the one nearest to the display's width (data = the SubTextureRes value)
        OpenShape,       // Video: the Menu shape page
        OpenShapeKeys,   // Menu shape: its keys in Button / key mapping
        ResetShape,      // Menu shape: back to the defaults
        OpenProfiles,    // madVR panel: the Profiles page
        TypeKeys,        // Profiles page, typing a text: a line of the keyboard (data = the line, -1 = the text so far)
        ProfileRow,      // Profiles page (data = ProfileAction, data2 = the group, profile, page or name it is for)
        MadVrText,       // madVR panel: a keyboard shortcut or a folder (data = index in the list; data2 1 = clear the folder), OK sets it
        KeyAdd,          // Button / key mapping: "Add a shortcut", the list of the bar's buttons
        KeyAddItem,      // ... one of them (data = BarButton), OK asks for its key
        PlaylistRow,     // Blu-ray playlists: one of them (data = index in CDiscController::m_MPLSPlaylist), OK plays it
        OpenUpdates,     // Settings: Updates
        UpdateRow,       // Updates page (data = UpdateAction)
        OpenCurve,       // Subtitle options, a curve: size or distance by picture shape, brightness by scene (data = TvCurve)
    };
    // Rows whose value is changed in place; while faded (they need another setting on) they can't be
    static bool IsSettingRow(RowKind k) {
        return k == RowKind::Option || k == RowKind::LavSetting || k == RowKind::MadVrSetting || k == RowKind::BackupPart ||
               k == RowKind::BackupKeepDevices;
    }

    struct Row {
        RowKind kind = RowKind::Info;
        CStringW text;     // main text
        CStringW value;    // right-aligned value (main list)
        CStringW detail;   // smaller second line (track lists)
        bool checked = false;
        int data = -1;     // track index
        int data2 = -1;    // madVR on/off row: the value shown and adjusted next to it
        CStringW prefix;   // drawn just left of the "< value >" (e.g. "On")
        bool faded = false; // madVR: only applies while an on / off option is on; drawn faded
        bool skip = false;  // shown, but the focus passes over it (e.g. the only display)
        int toggle = -1;    // an on / off value drawn as a switch: 1 on, 0 off (-1: plain value)
        CStringW icon;      // Segoe MDL2 glyph left of the text (Settings page)
        CStringW help;      // one line explaining it, under the list while it's focused (TV options)
        int col = 0;       // two-column pages: 0 left, 1 right
        int line = 0;      // line within its column (set by BuildRows; = row index for one column)
    };
    // Rows the focus (keys and mouse) passes over: headings, and settings that are faded because
    // they need another setting on
    static bool IsSkipped(const Row& r) { return r.kind == RowKind::Heading || r.faded || r.skip; }
    // A switch row's identity across rebuilds (its kind and data), for the slide when it flips
    static int ToggleKey(const Row& r) { return static_cast<int>(r.kind) * 100000 + r.data + (r.kind == RowKind::ProfileRow ? (r.data2 + 1) * 100 : 0); }
    int m_nToggleAnimKey = -1;
    ULONGLONG m_nToggleAnimStart = 0;
    bool m_bTwoColumns = false;  // current page is laid out in two columns

    // Stats = madVR's statistics (presses Ctrl+J). Volume = mute button + level slider.
    // Values are stored in the "BarButtons" setting: only append new ones.
    // Shaders = MPC-HC's pixel shaders on / off (Play > Shaders), off by default.
    enum class BarButton { Prev, Back10, PlayPause, Fwd30, Next, Stats, VideoInfo, AudioInfo, Subtitles, Audio, Settings, Volume,
                           Shaders, Video, Separator, Chapters, Fullscreen, Power, Playlists, Count }; // Separator: a divider in the bar (any number)
    int m_nLoadedRenderer = -1; // the renderer the current file was opened with (-1: no file)
    int m_nLoadedSubRenderer = -1; // its subtitle renderer
    static bool ShadersOn(CMainFrame* pMainFrame);
    static void ToggleShaders(CMainFrame* pMainFrame);
    static bool HaveShaders(); // MPC-HC's current shader preset has any
    // Back from a page opened inside Audio / Video (LAV, madVR): to that page, which then keeps
    // its own way back (bar or Settings)
    struct Crumb { Page page; int focus; Page parent; };
    std::vector<Crumb> m_crumbs;
    static bool IsMadVrRenderer();
    // madVR panel (the madVR bar button): live madVR settings through IMadVRSettings
    CStringW MadVrActiveDevice(CStringW* deviceName);  // "devices\<id>" of the display in use, "" if unknown
    CStringW m_strMadVrDevice;                        // found when the madVR panel opens
    CStringW m_strMadVrDeviceName;
    bool m_bResetArmed = false;        // a Reset row was pressed once: the next OK resets
    CStringW m_strMadVrDeviceActive;   // the device of the display in use (m_strMadVrDevice may be another one)
    CStringW m_strMadVrDeviceOverride; // another display picked on the madVR panel ("" = the one in use)
    std::vector<std::pair<CStringW, CStringW>> MadVrDeviceList(); // madVR's devices: path, name
    CStringW MadVrHdrSummary();        // HDR mode as shown in the HDR submenu ("" if unknown)
    CStringW m_strMadVrProblem;                       // why no device was chosen (shown in the panel)
    bool MadVrGet(int index, CStringW& value);
    CStringW MadVrPath(int index);
    CStringW MadVrEditPath(const CStringW& path, CStringW* profile = nullptr);
    // Profiles page (madVR's profile groups): the groups, one group, one profile, making a group, picking a name
    enum class ProfileView { Groups, Group, Profile, NewGroup, Name, Typing };
    enum ProfileAction { ProfOpenGroup, ProfNewGroup, ProfOpenProfile, ProfAutomatic, ProfNew, ProfDeleteGroup, ProfUse, ProfPage, ProfDelete,
                         ProfPagePick, ProfPagesDone, ProfName, ProfTypeName, ProfRename, ProfKey, ProfRunOn, ProfRunOff, ProfGroupName, ProfGroupKey };
    ProfileView m_profileView = ProfileView::Groups;
    ProfileView m_profileNameFrom = ProfileView::Group; // the view a name was asked from
    int m_nProfilesFocus = 0;                        // its row on the madVR panel
    int m_nProfileFocus[6] = {};                     // per view: the row to come back to
    bool m_bProfileRename = false;                   // the names offered are for the profile opened, not for a new one
    CStringW m_strListenId;                          // the shortcut waiting for a key: "keyActivateProfile", "keyToggleProfiles"
    // Typing a text with the arrows and OK (a real keyboard works too): names and command lines
    enum class TypeFor { NewName, ProfileName, GroupName, RunOn, RunOff };
    TypeFor m_typeFor = TypeFor::NewName;
    CStringW m_strTyped;
    bool m_bTypeUpper = false, m_bTypeUpperOnce = false; // capitals and more signs; only for the next letter
    int m_nTypeCol = 0;                              // the key picked in the focused line
    std::vector<std::pair<RECT, int>> m_hitTypeKeys; // on screen: line * 100 + key
    bool IsTyping() const { return m_bOpen && m_page == Page::Profiles && m_profileView == ProfileView::Typing; }
    bool TypingName() const { return m_typeFor != TypeFor::RunOn && m_typeFor != TypeFor::RunOff; }
    std::vector<CStringW> TypeLine(int line) const;
    CStringW TypeProblem() const;                    // why the text can't be used ("" = it can)
    void StartTyping(TypeFor what, const CStringW& text);
    void AddTyped(const CStringW& text);
    void PressTypeKey();
    void PickTypeKey(int line, int key);
    bool HandleTypingKey(UINT vk, bool isRepeat);
    bool HandleTypingInput(const MSG* pMsg);
    void BrowseCommand();
    void TypingDone();
    void MakeProfile(const CStringW& name);
    void RenameProfile(const CStringW& name);
    void ProfileFailed();
    std::vector<CTvMadVrProfiles::Group> m_profileGroups;
    CTvMadVrProfiles::Group m_profileGroup;          // the one opened
    CStringW m_strProfile;                           // the profile opened, or copied from
    int m_nProfileSection = 0;                       // a new group: the section of madVR's window it is for
    CStringW ProfileSection(int section) const;
    std::vector<int> m_profilePages;                 // a new group: the madVR pages picked (MvSub)
    std::vector<CStringW> m_profileNames;            // the names offered
    bool m_bProfileDelete = false;                   // Delete was pressed once: the next OK deletes
    CStringW m_strEditGroup, m_strEditProfile;       // the profile the madVR pages show and change now; "" = the active ones
    std::vector<CTvMadVrProfiles::Group> MadVrProfileGroups();
    void BuildProfileRows();
    void ShowProfiles(ProfileView view, int focus);
    void ActivateProfileRow(const Row& row);
    void BackFromProfiles();
    int PageKey() const { return m_page == Page::Profiles ? 100 + static_cast<int>(m_profileView) : m_nMadVrSub; } // pages of one type told apart
    int m_nMadVrSub = 0;        // madVR panel submenu (0 = the panel itself)
    int m_nMadVrSubFocus = 0;   // row to return to in the panel
    // Backup and restore (TvBackup): which parts are on for a backup / a restore, what each has, the
    // backups found, the one being restored, and the last result
    bool m_backupSel[CTvBackup::PartCount] = {};
    bool m_backupAvail[CTvBackup::PartCount] = {};
    bool m_restoreSel[CTvBackup::PartCount] = {};
    bool m_bBackupInit = false;
    std::vector<CTvBackup::Info> m_backupList;
    CTvBackup::Info m_backupInfo;
    CStringW m_strBackupMsg;
    bool m_bBackupNeedRestart = false;
    // "Backed up at ..." on the Back up row for a few seconds after a backup (fades in and out), and the
    // full result as that row's help line
    CStringW m_strBackupDone, m_strBackupDoneHelp;
    ULONGLONG m_nBackupDoneAt = 0;
    int m_nBackupsThisRun = 0;
    float BackupDoneAlpha(ULONGLONG now) const; // 0 hidden .. 1 fully shown
    bool m_bBackupKeepDevices = false; // restore from another PC: this PC's audio and display devices stay
    Page m_backupRestoreParent = Page::BackupFiles;
    void OpenBackupPage();
    void BackupExport();
    void BackupOpenRestoreList();
    void BackupOpenFile(const CStringW& path);
    void BackupRestore();
    // LAV Audio / Video pages: settings changed through LAV's own interface on the running
    // filter, then saved the way MPC-HC's Options save them
    int m_nLavPage = 0; // 0 audio, 1 video
    CComPtr<IBaseFilter> LavFilter(bool video);
    void LavStep(int defIndex, int dir);
    void LavSet(int defIndex, int value);
    void LavSave(bool video);
    CStringW LavSummary(bool video);
    void LavWindow(bool video);
    bool m_bMadVrCompact = false; // live-adjust strip: only the focused madVR row, at the top
    int m_nMadVrPart = -1;        // a madVR row is active: its picked part (MvPart), -1 = none
    bool m_bMadVrAdjust = false;  // ... and that part (value or step size) is being changed with Left / Right
    bool MadVrAdjusting() const { return m_bMadVrAdjust && m_nMadVrPart >= 0; }
    int m_nMadVrCarry = -1;           // the part Up / Down take along to the next rows, -1 = none
    bool m_bMadVrCarryAdjust = false; // ... and whether it was being changed
    void CarryMadVrPart();
    // Mini view: Up / Down run through the settings as one list (left column, then the right one), and
    // the settings above and below show for a moment (dimmed, smaller), then fold away
    void MoveCompact(int dir);
    int CompactNeighbour(int row, int dir) const;
    ULONGLONG m_nCarouselShow = 0;   // last Up / Down in the mini view
    ULONGLONG m_nCarouselStepAt = 0; // last animation step
    float m_fCarousel = 0.0f;        // 0 = folded away, 1 = fully shown
    float m_fCarouselSlide = 0.0f;   // the roll after a move: +1 = everything still one place lower, eases to 0
    bool CarouselWanted(ULONGLONG now) const;
    std::vector<std::pair<RECT, int>> m_hitMadVrParts; // mouse: parts of the edited row
    std::vector<int> MadVrParts(int row) const;
    static int DefaultMadVrPart(const std::vector<int>& parts);
    void StartMadVrEdit();
    void ToggleMadVrOnOff();   // the focused madVR on / off + value row: flips the on / off (OK, a click)
    void EndMadVrEdit();
    void MadVrEditStep(int dir, bool held = false);
    // Step size picked for a madVR number while editing (the "Step" part): 0 = madVR's own steps.
    // Remembered per setting (TvMode text "MadVrSteps").
    static int MadVrStepFor(int index);
    static void SetMadVrStepFor(int index, int step);
    static int MadVrLastOn(int index);   // ZeroOff settings (0 = off): the value switching on writes back
    static void SetMadVrLastOn(int index, int value);
    static CStringW MadVrStepText(int index, int step);
    ULONGLONG m_nMadVrHoldStart = 0; // a held Left / Right on a madVR value: since when (hold speed-up)
    ULONGLONG m_nMadVrStepAt = 0;    // ... on the step size: when it last moved (held: one size every 200 ms)
    void MoveColumn(int dir, bool render = true);
    bool HandleMadVrKey(UINT vk, bool isRepeat);
    bool MadVrClick(int row, POINT pt);
    enum MadVrActionId { MvActionSettingsWindow = 0, MvActionFillModes,
                         MvActionAdd2160, MvActionAdd1440, MvActionAdd1080, MvActionAddCurrentRes, MvActionAddCurrentMode,
                         MvActionClearModes };
    // Display modes submenu: madVR's list as tags (Left / Right pick, OK shows an x, OK again removes)
    std::vector<std::array<INT32, 4>> m_madVrModes; // width, height, refresh, interlaced (as madVR stores them)
    int m_nModeTag = 0;
    bool m_bModeTagArmed = false;
    std::vector<std::pair<RECT, int>> m_hitTags;
    // How the tags are drawn right now: they ease towards m_madVrModes / the picked tag. A removed tag
    // stays (gone) until it has faded out; one that changes line fades out there and in at its new place.
    static constexpr int kTagsPerLine = 6;
    struct TagAnim {
        std::array<INT32, 4> mode = {};
        int line = 0;
        float x = 0.0f;        // from the left end of its line
        bool placed = false;   // x is valid (else it starts right at its place)
        float show = 0.0f;     // 0 hidden .. 1 fully there
        float pick = 0.0f;     // highlight
        float arm = 0.0f;      // red, with the x (OK removes it)
        float wait = 0.0f;     // ms before it starts to appear / go (many at once follow each other)
        bool gone = false;
    };
    std::vector<TagAnim> m_tagAnims; // the live ones in m_madVrModes' order, then those fading out
    bool m_bTagsReady = false;       // false: the page just opened, everything in place at once
    bool m_bTagsMoving = false;
    ULONGLONG m_nTagStepAt = 0;
    float m_fTagStep = 1.0f;         // this frame's easing step (0..1)
    // the panel easing to a new size on the same page (RenderPanel)
    float m_fShownListH = -1.0f, m_fShownPanelW = -1.0f;
    ULONGLONG m_nPanelEaseAt = 0;
    bool m_bPanelEasing = false;
    Page m_easePage = Page::None;
    int m_nEaseSub = -1;
    float m_fTagListH = 0.0f;        // the list's height follows the number of lines
    int m_nTagFontH = 0;
    void StepModeTags();

    std::vector<std::array<INT32, 4>> MadVrModesList();
    bool MadVrSetModes(std::vector<std::array<INT32, 4>> list);
    std::vector<std::array<INT32, 4>> MadVrModesFor(int action);
    bool HandleModeTagKey(UINT vk, bool isRepeat);
    bool NothingToPickAbove(int row) const; // in its column: only headings, notes, faded settings
    void ScrollFocusIntoView();
    // Display mode list (devices\<id>\displayModes\displayModesData: 16 bytes per mode = int32
    // width, height, refresh (Windows' rounded value, e.g. 23 for 23.976), interlaced)
    CStringW MadVrModesInMadVr();   // what madVR has now, as madVR's text ("2160p23, 2160p24")
    CStringW MadVrModesAvailable(); // all refresh rates Windows offers at the current resolution
    std::vector<BYTE> MadVrModesAvailableData(); // the same, in madVR's stored form
    static std::vector<int> MadVrRatesAt(LPCWSTR device, const DEVMODEW& cur);
    bool MadVrWriteDisplayModes(IMadVRSettings* s, const std::vector<BYTE>& data);
    void MadVrAction(int action);
    void RebuildKeepingMadVrFocus(int defIndex);
    bool MadVrVisible(int index);   // shown now (e.g. tone mapping values only while tone mapping)
    int MadVrShowState(int index);  // 0 hidden, 1 shown, 2 shown faded (its on / off is off)
    static int MadVrSettingCount();
    static CStringW MadVrLabel(int index);
    CStringW MadVrHelp(int index);
    CStringW MadVrValueText(int index);
    void StepMadVrSetting(int index, int dir, int multiplier = 1);
    // "Reset this page": every setting of the submenu to madVR's default; the values before it are kept for
    // Undo until the page is left
    std::vector<std::pair<int, CStringW>> MadVrChangedFromDefault(int sub); // setting, its default
    void MadVrSetRaw(int index, const CStringW& raw);
    void MadVrResetPage();
    std::vector<std::pair<int, CStringW>> m_madVrUndo; // setting, value before the reset
    CStringW m_strMadVrReset;                          // the row's text once it was pressed
    void ToggleMadVrStats();
    CStringW MadVrStatsKey();
    // The slider along the bottom of an active madVR number: where its value is in the range. Dragging or
    // clicking it goes to that spot, in steps of the picked step size.
    int SliderIndex() const;             // the focused madVR row's setting if it shows a slider, else -1
    // Any slider: a madVR setting (its index), a TV option (kSliderOpt + TvOpt) or a LAV number (kSliderLav + its
    // index); -1 = the focused row has none. TV options and LAV show it whenever the row is focused.
    static constexpr int kSliderOpt = 100000, kSliderLav = 200000;
    int SliderKey() const;
    float SliderPosFor(int key);
    bool SliderSetFrom(int key, float pos); // true: the value changed
    static bool IsRangeRow(const Row& row);
    int m_nDragX0 = 0, m_nDragX1 = 0;    // the bar's ends when the drag started (the panel may change size meanwhile)
    static float SliderPos(int index, int value);     // 0..1 along the bar
    static int SliderValue(int index, float pos);     // the (stepped) value there
    void DrawSlider(const RECT& row, COLORREF rowBg, int pad, int panelX, int panelY);
    static int SliderDrop(int rowH) { return rowH / 6; } // how far the row's highlight reaches down for it
    bool HitSlider(POINT pt) const;
    void DragSlider(int x, bool force);  // sets the value under the mouse, at most ~30 times a second
    RECT m_hitSlider = {};               // the bar (x) and where it can be grabbed (y), output coordinates; empty = none
    int m_nSliderShown = -1;             // the setting the bar was last drawn for
    float m_fSliderPos = 0.0f;           // where the knob is drawn: glides to the value
    float m_fSliderShow = 0.0f;          // fades in
    float m_fSliderHot = 0.0f;           // knob grows under the mouse
    bool m_bSliderMoving = false, m_bSliderHover = false;
    ULONGLONG m_nSliderStepAt = 0;
    ULONGLONG m_nWheelMovedAt = 0;       // last wheel notch that moved through a list
    int m_nDragSlider = -1;              // setting being dragged, -1 = none
    bool m_bSliderCapture = false;       // the mouse is captured for it (until the button is let go)
    int m_nDragSliderX = 0;
    ULONGLONG m_nDragSliderAt = 0;       // last value set
    bool m_bDragSliderPending = false;   // the mouse went on since
    static std::vector<BarButton> VisibleButtons(); // left to right

    // Bar layout ("Bar buttons" submenu): order and on/off per button. Transport buttons
    // (Prev .. Next) sit on the left, the rest on the right; each side keeps its own order.
    struct BarItem {
        BarButton id;
        bool on;
    };
    static std::vector<BarItem> BarLayout();
    static void SaveBarLayout(const std::vector<BarItem>& items);
    static bool IsLeftButton(BarButton b) { return b <= BarButton::Next; }
    static bool CanHide(BarButton b) { return b != BarButton::PlayPause && b != BarButton::Settings; }
    static LPCWSTR BarButtonName(BarButton b);
    static int BarButtonCommand(BarButton b); // for a key: the command of a button without a row of its own in Button / key mapping (else 0)
    static bool CanAddShortcut(BarButton b);
    // Remote keys submenu: waiting for a key press for this action (-1 = not listening)
    int m_nMadVrListen = -1; // madVR's keyboard shortcuts page: the setting waiting for a key
    bool HandleMadVrKeyCapture(const MSG* pMsg);
    static CStringW MadVrKeyName(UINT vk, bool ctrl, bool alt, bool shift);
    CStringW MadVrKeyHelp(int index);
    CStringW MadVrKeyUse(const CStringW& key, int index = -1);
    void PickMadVrFolder(int index, bool clear);
    void MoveSection(int dir);
    bool MadVrBySection() const;
    bool MadVrSwitchesModes();
    int m_nListenKey = -1;
    CStringW m_strKeyMessage;    // shown in the listening row (e.g. "used by the menus")
    bool HandleKeyCapture(const MSG* pMsg); // true = the key was taken by the listening row
    static CStringW KeyText(int actionId);  // current key of an action, "Not set" if none
    static void AssignKey(int actionId, UINT vk, BYTE fVirt); // vk 0 = clear
    static UINT ExtraKey(bool back);        // TV-only extra Back / OK key (0 = none)
    static UINT BarKey();                   // TV-only key that shows the control bar (default Down; 0 = none)
    static void GiveBarKeyBack(UINT vk);    // an arrow that is free again
    // Arrow keys during playback (no menu open): tap / hold actions, slots 0-7 = Left, Left hold,
    // Right, Right hold, Up, Up hold, Down, Down hold
    static int ArrowIndex(UINT vk);
    static bool IsJumpCommand(int id);      // MPC-HC's six jumps
    static std::map<UINT, int> HoldMap();   // key -> command held 0.6 s (TvMode "HoldKeys")
    static void SaveHoldMap(const std::map<UINT, int>& m);
    static int HoldFor(UINT vk);            // the hold command of a key, 0 = none
    static void ClearAction(int action);    // every key off an action (MPC-HC key, arrows, holds)
    // Every key of an action, for its row's text and the Edit tags: its MPC-HC key (or TV-only key),
    // the arrows set for it, the keys held for it
    struct KeyBinding {
        int type = 0;   // 0 the key (MPC-HC's or the TV-only one), 1 an arrow, 2 a hold
        UINT vk = 0;    // hold: the key held
        int slot = -1;  // arrow: its ArrowAction slot
        CStringW label; // "Space", "Right", "hold Red"
    };
    static std::vector<KeyBinding> KeyBindings(int action);
    static void RemoveBinding(int action, const KeyBinding& b);
    static int HoldCommand(int action);     // what a hold of this action runs (0 = it can't have one)
    enum KeyChoice { kChoiceSet = 0, kChoiceHold, kChoiceEdit, kChoicePaused, kChoiceAlways, kChoiceClear };
    static std::vector<int> KeyChoices(int action); // the row's choices: Set, Set hold, Edit (2+ keys), Clear
    int m_nKeyNew = -1;                     // Add a shortcut: the action being added (index in kKeyActions), its row shows without a key
    void OpenKeyChoices(int keyAction);
    bool DropNewKeyRow();
    int m_nKeyEditRow = -1;                 // Button / key mapping: row showing its choices
    int m_nKeyAddRow = 0;                   // "Add a shortcut" is this row, for Back
    int m_nKeyEditPart = 0;                // the chosen one (index into KeyChoices)
    int m_nKeyTag = -1;                     // Edit: the picked key tag (-1 = not editing the keys)
    bool m_bListenHold = false;             // the key being waited for becomes a hold
    bool HandleKeyEditKey(UINT vk, bool isRepeat);
    static int ArrowAction(int slot);
    static void SetArrowAction(int slot, int action);
    static std::vector<int> ArrowChoices(bool hold);
    static CStringW ArrowActionName(int action);
    bool RunArrowAction(int action, UINT vk, bool isRepeat, bool deferred);
    void ReleaseArrow();
    void ArmArrowTimer();
    static void CALLBACK OnArrowTimer(HWND hWnd, UINT msg, UINT_PTR id, DWORD time);
    UINT m_nArrowPendingVk = 0;             // an arrow with a hold action, waiting for key-up / hold
    ULONGLONG m_nArrowDownAt = 0, m_nArrowLastKey = 0;
    bool m_bArrowHoldDone = false;
    UINT_PTR m_nArrowTimer = 0;
    // Media keys come as Windows' hotkeys (MPC-HC's "global media keys"), not as key presses
    bool HandleHotKey(CMainFrame* pMainFrame, const MSG* pMsg);
    static void CALLBACK OnHotKeyTimer(HWND hWnd, UINT msg, UINT_PTR id, DWORD time);
    static UINT AppCommandOf(UINT vk);
    UINT m_nHotKey = 0;                     // the one that is down now, 0 = none
    ULONGLONG m_nHotKeyDownAt = 0;
    UINT_PTR m_nHotKeyTimer = 0;
    static bool NeedsBarFallback();         // no key / automatic way to bring up the bar
public:
    // MPC-HC's right-click menu, just before it opens: "Show control bar" at the top while
    // NeedsBarFallback() (TV Mode, file loaded); removed again otherwise
    void PrepareContextMenu(CMainFrame* pMainFrame, CMenu* pMenu);
private:
    int m_nMovingItem = -1;      // Bar buttons submenu: layout index being moved with Up/Down (-1 = none)
    void MoveBarItem(int dir);
    // Editing the bar in place (Control bar > Buttons > "Edit the bar in place"): Left / Right select a
    // button or separator (or the "+" at the end), OK picks it up / puts it down (Left / Right move it
    // within its side), Down removes it, OK on "+" adds one, Back is done.
    bool m_bBarEdit = false;
    int m_nBarEditSel = 0;       // position in BarEditItems(); == its size: the "+"
    bool m_bBarEditCarry = false;
    static std::vector<int> BarEditItems(); // layout indices shown while editing, left to right
    void StartBarEdit();
    void EndBarEdit();
    bool HandleBarEditKey(UINT vk, bool isRepeat);

    // Volume on the bar
    RECT m_hitVolume = {};       // slider (output coordinates)
    int m_hitVolumeX0 = 0, m_hitVolumeX1 = 0;
    bool m_bDragVolume = false;
    void SetVolumeFromX(int x);

    // Chapters of the current file (for the seek line), refreshed while the bar is drawn
    struct Chapter {
        REFERENCE_TIME rt;
        CStringW name;
    };
    std::vector<Chapter> GetChapters() const;

    // Mouse: hover moves the focus, clicks press / select, drag on the seek row seeks,
    // wheel scrolls lists, right-click or a click outside a list = Back. Clicks on the
    // overlay never reach MPC-HC (no click-to-pause through the bar).
    bool HandleMouse(CMainFrame* pMainFrame, const MSG* pMsg);
    bool ToOutput(const MSG* pMsg, POINT& pt) const; // message position -> output (OSD) coordinates
    int HitRow(POINT pt) const;                       // list row under pt, -1 = none
    bool HitButton(POINT pt, BarButton& button) const;
    bool HitSeek(POINT pt) const;
    REFERENCE_TIME TimeAtX(int x) const;
    void RequestRender();                             // Render, at most ~30 times a second

    bool HandleKeyDown(UINT vk, bool isRepeat);
    static bool IsRecycleKey(UINT vk);
    bool HandleBarKey(UINT vk, bool isRepeat);
    bool HandleMiniSeekKey(UINT vk, bool isRepeat);
    bool Open(CMainFrame* pMainFrame, Page page, Page parent);
    void Close();
    void RemoveNow(); // no fade: file closing etc.
    void ShowPage(Page page, int focusRow);
    void OpenChild(Page page, int focusRow); // from the current page, Back returns to it
    void BuildRows();          // builds the page's rows, then their column / line layout
    void BuildRowsContent();
    int LineCount() const;     // lines of the tallest column
    int MaxRows() const;   // rows shown at once: 8, or about 80 % of the screen height for TV options
    bool PageHasHelp() const;           // a help line under the list (TV options, backup, madVR pages with help)
    void Move(int delta, bool mayWrap = false); // mayWrap: a fresh Up / Down press (WrapAround option)
    void Activate();
    static bool IsChoiceRow(const Row& row);
    static bool IsCardPlaceRow(const Row& row);
    // OK / a click on a choice row: the list of its values (Choices page). Picking one or Back returns to the row.
    static bool HasChoiceList(const Row& row);
    void OpenChoices(const Row& row);
    void PickChoice(int index);
    Row m_choiceRow;                     // the setting being chosen
    Page m_choicePage = Page::None;      // ... its page and row
    int m_nChoiceFocus = 0;
    std::vector<CStringW> m_choices;
    std::vector<int> m_choiceValues;     // what each one stands for (option / LAV value, renderer, device index)
    std::vector<CStringW> m_choiceHelp;  // a help line for each, or empty
    std::vector<CStringW> m_choiceGroups; // ... and a heading above some of them, or empty
    int m_nChoiceCurrent = -1;
    int m_nChoiceMadVr = -1;             // a madVR setting's list: its index
    static bool MadVrHasList(int index); // OK on the value lists its names (3 or more, no slider)
    bool OnSubStylePage() const { return m_page == Page::SubStyle || m_page == Page::SubTexture || OnShapePage() || (m_page == Page::Choices && m_choicePage == Page::SubStyle); }
    bool OnShapePage() const { return m_page == Page::MenuShape || (m_page == Page::Choices && m_choicePage == Page::MenuShape); }
    const Row* PreviewRow() const;       // the TV option being changed (its row, or the one its list is for), if any
    void Back();
    void Render();
    void RenderPanel();
    void RenderBar(bool preview = false);
    void RenderInfo();
    void RenderPicker();
    bool HandlePickerKey(UINT vk, bool isRepeat);
    void PickerAdjust(int row, int delta);  // row 0 hue, 1 saturation, 2 lightness
    int m_nPickerOld = -1;                  // the colour choice before the picker opened; -1 = keep the custom one
    void PickerLeave();
    int m_nPickerTarget = 0;                // what the picker edits: 0 custom accent, 1 custom background, 2 subtitle text
    void PickerGet(int& h, int& s, int& l) const;
    void PickerSet(int h, int s, int l);
    void PickerSetFromX(int row, int x);     // mouse on a bar
    void OpenCurve(TvCurve curve);
    void RenderCurve();
    bool HandleCurveKey(UINT vk, bool isRepeat);
    void SetCurvePoint(int stop, int value);
    void ToggleCurvePoint(int stop);
    bool ClickCurve(POINT pt, bool right);   // false: nothing there
    void NextCurvePreset(int dir);
    void DragCurvePoint(int y);              // the selected one, to the mouse
    double CurveNow() const;                 // the picture shape or light of what is on the screen; < 0: not known
    int CurveNowPlace() const;               // ... as a number that changes when the drawing would
    TvCurve m_curve = TvCurve::Size;
    bool m_bCurvePoints = false;             // the arrows are on the curve (m_nFocus: the stop), not on the presets
    std::vector<std::pair<RECT, int>> m_hitCurvePresets; // output coordinates, as all of these
    std::vector<POINT> m_hitCurvePoints;     // each stop
    int m_nCurveTop = 0, m_nCurveBottom = 0; // where the highest and the lowest value on the drawing are
    int m_nCurveLow = 0, m_nCurveHigh = 1;   // ... and which these are
    int m_nCurveNow = -1;                    // CurveNowPlace as drawn
    double m_fSubShape = 0.0;                // the shape of the area the sample subtitle is in
    void BuildInfo();        // (re)reads the info lines for the current info page and level
    int InfoLevel() const;   // remembered per panel
    void SetInfoLevel(int level);
    void UpdateBarPreview(); // bar / sample subtitle shown while a related TV option is focused
    void RenderSubtitlePreview();
    void SendSubtitlePreview(float fade);
    // Sample subtitle cache (straight-alpha BGRA pixels), rebuilt only when the style changes
    std::vector<BYTE> m_subCache;
    int m_nSubPercent = 100;             // how bright it is sent (Brightness by scene), %
    CStringW m_subCacheKey;
    int m_subCacheW = 0, m_subCacheH = 0, m_subCacheX = 0, m_subCacheY = 0;
    POINT m_subCacheOrigin = {}; // X and Y count from here in the video window
    float m_subCacheFade = -1.0f;
    void RenderMiniSeek();
    bool SeekOnly() const;               // it is the bar's seek line without the buttons (ShowOnSeek), not the time box
    HBITMAP DrawSeekCard(int outH, REFERENCE_TIME target, REFERENCE_TIME delta, float fade, SIZE& size, int& unit);
    void RemoveOsd();

    // Control bar
    void PressBarButton(BarButton button);
    void Scrub(int dir, bool isRepeat);
    void ApplySeek();
    void FinishSeek();
    REFERENCE_TIME JumpBase() const;
    void RememberJump(REFERENCE_TIME target);
    bool StepGlide();                    // held Left / Right: move the preview by this frame's time
    void ArmPauseTimer(int ms);          // pause screen check in ms (0 = stop)
    static void CALLBACK OnPauseTimer(HWND hWnd, UINT msg, UINT_PTR id, DWORD time);
    void CheckPauseScreen();             // paused and quiet long enough: show the pause screen
    void ShowPauseCard(bool withTime = true); // now, whatever the option says; withTime: the pause card, else the one of the start
    void PickOnBar();                    // what is selected when the bar opens (BarOpensOn)
    void SelectOnBar();                  // ... on the bar that shows already
    void ShowInfoWhilePaused();          // the info card, next to the pause card if that is up, or instead of it (PauseOneCard)
    void HoldInfoCard(bool atOnce);      // ... as the second card
    void NoteInput();                    // a key: m_nLastInput, with the one before kept
    ULONGLONG m_nInputBefore = 0;        // calling the info card doesn't put off the pause card
    bool PauseCardOverBar() const;       // paused, the bar open: the pause card belongs above it (option)
    void ShowCardOverBar(bool atOnce);   // ... there it is, on the start card's layer
    bool m_bBarCard = false;             // that layer has it
    bool m_bPauseCardAway = false;       // put away with Back or its key: not again in this pause, unless the bar is opened
    bool m_bStartInfoAtOnce = false;     // no fade in: it was up already, on the other layer
    // A card whose place changes while it shows (the bar comes or goes) glides there
    struct CardMove {
        bool valid = false;              // it was drawn before: at
        POINT at = {}, from = {}, to = {};
        ULONGLONG since = 0;             // when it started moving, 0 = it is in its place
        POINT Step(POINT target);        // where to draw it now
    };
    CardMove m_moveStartInfo, m_movePause; // the card on its own layer, the pause screen's
    bool m_bCardMoves = false;           // the pause card goes over from the one layer to the other: no fade, the same place
    ULONGLONG m_nOldSince = 0;           // the previous page fades out by itself since then (the new one is there at once)
    bool m_bCardNow = false;             // the last menu was closed while paused: the pause screen without the wait after a key
    bool MouseShowsBar(CMainFrame* pMainFrame); // where the mouse is, moving it shows the bar (ShowOnMouse)
    ULONGLONG m_nMouseQuietUntil = 0;    // a file just started: the pointer still settling doesn't show the bar
    SIZE m_mouseScreen = {};             // the desktop's size at the last mouse move: another display mode moves the pointer by itself
    void ToggleCard(CMainFrame* pMainFrame, bool withTime); // the "Show the info card" / "Show the pause card" keys; playing: for a moment
    bool m_bPauseTime = true;            // Page::Pause shows the pause card (else the one of the start)
    static bool CardOnUp(bool playingToo = false); // Up shows the info card (Button / key mapping): while paused / while playing too
    bool UpShowsCard();                  // ... now
    bool IsPaused() const;
    void RenderPauseScreen();
    UINT_PTR m_nPauseTimer = 0;
    ULONGLONG m_nPausedAt = 0;
    bool m_bBarByPause = false;          // pausing brought up the bar
    POINT m_ptPauseMouse = {};           // cursor (screen) when the pause screen came up
    enum class NextState { None, Dismissed, Ended }; // Dismissed: not again for this file; Ended: it played to the end, waiting
    NextState m_nextState = NextState::None;
    REFERENCE_TIME m_rtNextRefused = 0;  // where "Not now" was picked; going back from there asks again when it is reached
    REFERENCE_TIME m_rtNextNotBefore = 0;
    void RefuseNext();
    ULONGLONG m_nNextWantedUntil = 0;    // "next" was pressed before the server said what that is: opens when it does
    CTvMediaServer::Next m_next;         // what the pop-up offers
    int m_nNextFocus = 0;                // 0 Play now, 1 Not now
    POINT m_ptNextMouse = {};            // the pointer (screen) when it came up or last moved: one resting on a button doesn't choose it
    RECT m_hitNext[2] = {};              // its buttons (output coordinates)
    ULONGLONG m_nNextShownAt = 0, m_nNextEndedAt = 0;
    ULONGLONG m_nNextOfferedAt = 0;      // when it first came up near this end (the bar may have replaced it since)
    int m_nNextDrawn = -1;               // seconds left as last drawn
    bool NextAvailable(CMainFrame* pMainFrame, bool byItself);
    REFERENCE_TIME NextFrom(CMainFrame* pMainFrame); // from where on it is offered
    int NextSecondsLeft();               // until it starts by itself, -1 = it doesn't
    bool ShowNext(CMainFrame* pMainFrame);
    void PlayNext(CMainFrame* pMainFrame, bool finished);
    void DismissNext();
    bool HandleNextKey(UINT vk, bool isRepeat);
    void RenderNext();
    HBITMAP DrawNext(int outW, int outH, int focus, float fade, SIZE& size, RECT (&buttons)[2]); // the card; focus -1: no button
    // The same card above the control bar while that shows (NextOverBar): the keys stay with the bar, the mouse can use its buttons
    bool NextOverBar();                  // now?
    void UpdateNextOverBar();
    void EndNextOverBar();
    static void CALLBACK OnNextBarTimer(HWND, UINT, UINT_PTR, DWORD) { Instance().UpdateNextOverBar(); }
    bool m_bNextBar = false;             // it shows (or fades in)
    float m_fNextBar = 0.0f;
    ULONGLONG m_nNextBarAt = 0;          // the last step of its fade
    UINT_PTR m_nNextBarTimer = 0;        // only while it fades
    int m_nNextBarLeft = -1, m_nNextBarHover = -1, m_nNextBarHoverDrawn = -1;
    SIZE m_nextBarOut = {};
    RECT m_rcNextBar = {};
    HBITMAP m_hbmNextBar = nullptr;
    // The picture of the film at the seek target (option), above the bar or next to the time box: its own OSD element
    void UpdateThumb();
    bool OnThumbPage() const;            // its options (Seeking > Preview picture): it shows there, live
    int m_nThumbRow = 0, m_nThumbFrom = 0; // where that page was opened: the row and the section
    REFERENCE_TIME m_rtThumbLive = -1;   // the place it shows there
    int m_nThumbOpacity = 0;             // as drawn
    int m_nThumbOutW = 0;                // the output's width it was asked for
    bool ThumbPageHasRoom() const;       // the picture fits between that page and the bar
    SIZE m_thumbSize = {}, m_thumbDrawn = {};
    void EndThumb();
    std::shared_ptr<const CTvThumbs::Picture> m_thumb; // what is drawn
    HBITMAP m_hbmThumb = nullptr;
    // Where it is drawn: with the menus, but always in madVR while that sends HDR to the display. There the film and the
    // picture are the same signal; a window of ours is limited to Windows' SDR brightness
    CComPtr<IMadVROsdServices> ThumbOsd(bool hdrSignal);
    CComPtr<IMadVROsdServices> m_pThumbOsd; // the one it was drawn in
    CComPtr<CTvShapeOsd> m_pThumbShapeOsd;
    RECT m_rcStartInfo = {};             // the place of the info / pause card, without the picture
    float m_fThumb = 0.0f;               // its fade
    float m_fThumbDrawn = -1.0f;
    ULONGLONG m_nThumbAt = 0;            // the last step of its fade
    REFERENCE_TIME m_rtThumb = -1;       // the place asked for last
    POINT m_ptThumb = {};                // its lower edge's centre
    POINT m_ptThumbShown = {};
    RECT m_rcThumb = {};                 // where it is, while it is wanted: the pause card goes above it
    bool ThumbMeetsCard() const;         // it is under or over the card's place
    bool m_bCardOverThumb = false;       // the card was drawn above it
    int m_nStartInfoPad = 0;             // the room around the card
    int m_nThumbX = 0;                   // the seek target on the bar
    bool m_bThumbWarm = false;           // the file was opened for it when the bar came up
    void BarOk();                        // OK on the bar (seek row / focused button)
    void ReleaseOk();                    // OK let go: the press that was waiting to see if it's a hold
    bool m_bOkPending = false;           // OK pressed on the bar, not yet let go or held long enough
    ULONGLONG m_nOkDownAt = 0;
    ULONGLONG m_nOkLastKey = 0;          // last OK key-down (first or repeat) while pending
    REFERENCE_TIME SnapToChapter(REFERENCE_TIME from, REFERENCE_TIME target, int dir) const; // ChapterSnap
    void CancelSeek();
    bool IsPlaying();
    bool BarMoved();

    // Left/Right on the Playback list's Audio / Subtitles rows
    static constexpr int kNoPending = INT_MIN;
    void CycleTrack(RowKind kind, int dir);
    bool AdjustRow(int dir); // Left/Right (or a click on a row's arrows); false = row has no value to change
    int RowArrowAt(int row, POINT pt) const; // mouse over a row's value arrows (see m_nRowArrowHover)
    void ApplyPending();
    void CancelApplyTimer();
    static void CALLBACK OnApplyTimer(HWND hWnd, UINT msg, UINT_PTR id, DWORD time);

    // One timer while something is visible: fade steps, auto-hide, seek apply, bar
    // time refresh, following output size changes.
    void StartTick();
    void StopTick();
    void OnTick();
    static void CALLBACK OnTickTimer(HWND hWnd, UINT msg, UINT_PTR id, DWORD time);

    static CComPtr<IMadVROsdServices> FindMadVrOsd(CMainFrame* pMainFrame);
    static bool IsTargetWindow(CMainFrame* pMainFrame, HWND hWnd);

    bool m_bOpen = false;
    Page m_page = Page::None;
    Page m_parent = Page::None;     // where Back goes from a track list (None = close)
    Page m_mainParent = Page::None; // where Back goes from the Playback list
    int m_nFocus = 0;
    int m_nMainFocus = 0;       // focus to restore when coming back to the Settings list
    int m_nScroll = 0;          // first visible row
    float m_fScrollShown = 0.0f;  // where the list is drawn, in lines (springs towards m_fScrollTarget)
    float m_fScrollTarget = 0.0f; // where the mouse wants it (fractional while the wheel / scrollbar is in use)
    float m_fScrollVel = 0.0f;    // lines per second
    ULONGLONG m_nScrollInputAt = 0;
    bool m_bScrollGlide = false;  // mouse scrolling is moving the list (m_fScrollShown is in charge)
    void SetScrollTarget(float target, bool follow);
    std::vector<Row> m_rows;
    CMainFrame* m_pMainFrame = nullptr;
    CComPtr<IMadVROsdServices> m_pOsd;   // where the overlay is drawn: m_pRawOsd, or through a menu shape (m_pShapeOsd)
    CComPtr<IMadVROsdServices> m_pRawOsd; // madVR, or our own windows
    CComPtr<CTvHdrOsd> m_pHdrOsd;        // in front of madVR: right colors and brightness while it sends HDR
    CComPtr<CTvShapeOsd> m_pShapeOsd, m_pSubShapeOsd; // the squeeze for the menus, and the one for the sample subtitle
    double m_fShape = 1.0;               // the shape m_pOsd draws with
    bool m_bShapeArea = false;           // and if it stays in CTvShape::OpenArea
    CComQIPtr<IMadVRSettings> MadVrScreenConfig(CStringW& device); // madVR and the display in use, null = not there
    IMadVROsdServices* SubtitleOsd();    // where the sample subtitle goes: with the subtitles' shape
    bool m_bMadVrLooked = false;         // MadVrLensFactor: madVR was looked for in this file's graph
    void RenderShapeTest();              // Menu shape page: a circle and a square
    bool m_bShapeTestShown = false;
    HBITMAP m_hbmShapeTest = nullptr;
    void ShowMessage(const CStringW& text, int ms = 1800, bool low = false, LPCWSTR icon = nullptr); // a short message at the top (low: above the bar; with an icon: in the upper right corner), without opening the menu
    bool m_bMessageCorner = false;
    // Settings > Updates
    enum UpdateAction { UpdCheck, UpdDownload, UpdOnExit, UpdNotes, UpdSkip, UpdPage };
    void BuildUpdateRows();
    void BuildUpdateNotes();
    void DoUpdateAction(int action);
    int m_nUpdateSeen = 0;               // CTvUpdate::Revision() the page was built with
    bool m_bUpdateArmed = false;         // "Install now" was pressed once: the next OK installs
    int m_nNoticeState = -1;             // the notice waits until the player has been like this (MLS) for a few seconds, since:
    ULONGLONG m_nNoticeSince = 0;
    void WatchVsFilterHdr(bool start);   // an HDR film played with VSFilter: a message about its colors
    void CheckVsFilterHdr();
    static void CALLBACK OnVsHdrTimer(HWND, UINT, UINT_PTR, DWORD) { Instance().CheckVsFilterHdr(); }
    UINT_PTR m_nVsHdrTimer = 0;
    ULONGLONG m_nVsHdrSince = 0;
    void HideMessage();
    void PlaceMessage();
    static void CALLBACK OnMessageTimer(HWND, UINT, UINT_PTR, DWORD) { Instance().HideMessage(); }
    // Video info when a file starts: a card at the top, on its own (it takes no keys; the bar can show at the same time)
    void BeginStartInfo(CMainFrame* pMainFrame, int seconds, bool byKey = false, bool withTime = false); // 0 = not at all; withTime: the pause card
    void EndStartInfo();
    void StepStartInfo();
    bool RenderStartInfo(float fade);
    // The info card itself, for both: title, pills and small line; paused: also "PAUSED", the time and the seek line
    void ReadCard(CMainFrame* pMainFrame, bool paused);
    HBITMAP DrawCard(int outW, int outH, bool paused, float fade, SIZE& size, int& pad, bool label = true);
    static POINT CardBase(TvCard card, int outW, int outH, SIZE box, int pad); // its place
    static POINT CardAt(TvCard card, int outW, int outH, SIZE box, int pad, int above = 0); // ... and moved from there; above: height kept free at the bottom (the bar)
    static CStringW CardOffsetText(TvCard card, int outH); // "  ^ 12 px"
    // Its position: the card with this film's facts, live, and a panel with the settings; the mouse can drag the card. Back is done
    // (the time box of seeking too: only its place, no width or parts)
    void OpenCardPlace(TvCard card);
    void RenderCardPlace();
    bool HandleCardPlaceKey(UINT vk, bool isRepeat);
    void MoveCard(int value);
    void NudgeCard(int dx, int dy, bool isRepeat); // by a pixel, faster while held
    void SetCardMoved(POINT moved);      // kept inside the picture
    enum CardField { CardVertical, CardHorizontal, CardWidth, CardMoveX, CardMoveY, CardParts, CardFields = CardParts + 14 }; // the panel's rows; from CardParts: what the card shows
    TvOpt CardPartOpt(int field) const;  // ... the option of such a row
    int m_nCardField = CardVertical;
    void SetCardField(int field);
    bool CardHasField(int field) const { return m_card != TvCard::Seek || (field < CardParts && field != CardWidth); }
    int NextCardField(int dir, bool wrap) const;
    bool CardPartFaded(int field) const; // only matters while another one is on
    void SetCardPart(int field, bool on);
    void KeepOldCard();                  // before a change: the card as it is fades out while the new one fades in
    void DropOldCard();
    int m_nCardFieldFrom = -1;           // the highlight goes from this row to m_nCardField since:
    ULONGLONG m_nCardFieldAt = 0;
    int m_nCardChanged = -1;             // the row whose switch slides or value fades in, since:
    ULONGLONG m_nCardChangedAt = 0;
    HBITMAP m_hbmCardOld = nullptr, m_hbmCardOldShown = nullptr;
    POINT m_ptCardOld = {};
    ULONGLONG m_nCardOldAt = 0;
    bool m_bCardPlaced = false;          // sent to another place: glides there, or fades over when the panel is in the way
    RECT m_cardPanelRect = {};           // as last drawn (output coordinates)
    float m_fPanelX = -1.0f, m_fPanelY = 0.0f, m_fPanelH = 0.0f; // gliding, as the card (-1: not shown yet)
    int m_nPanelSide = 0;                // 0 the middle, 1 above the card, 2 below it, 3 beside it
    ULONGLONG m_nPanelJumpAt = 0;        // came up on another side: fades in
    float m_fCardScroll = 0.0f;          // the panel's rows, when they don't all fit
    RECT m_cardFieldRect[CardFields] = {}; // for the mouse (output coordinates)
    int m_nCardValueX = 0;               // where the values begin
    bool m_bCardDrag = false;
    POINT m_ptCardMouse = {};            // the pointer (screen) when it last chose a row: the panel moving under it doesn't count
    POINT m_ptCardDrag = {}, m_cardDragFrom = {}; // the mouse and the card's offset when it began
    int m_nCardHeld = 0;                 // repeats of the key held down
    int m_nCardPad = 0;                  // as last drawn
    void HideCardHint();
    TvCard m_card = TvCard::Start;       // the one being placed
    int m_nCardRow = 0;                  // the option's row, for Back
    float m_fCardX = -1.0f, m_fCardY = 0.0f; // where it is now, gliding to its place (-1: not shown yet)
    ULONGLONG m_nCardMovedAt = 0;        // the last step of that
    bool m_bCardMoving = false;
    bool m_bCardHint = false;            // the box with the keys is on screen
    HBITMAP m_hbmCardHint = nullptr;
    static void CALLBACK OnStartInfoTimer(HWND, UINT, UINT_PTR, DWORD) { Instance().StepStartInfo(); }
    UINT_PTR m_nStartInfoTimer = 0;
    ULONGLONG m_nStartInfoSince = 0;     // waiting for the facts / shown since
    bool m_bStartInfoShown = false;
    int m_nStartInfoStay = 0;            // this long, ms
    bool m_bStartInfoByKey = false;      // shown with a key while playing
    bool m_bStartInfoTime = false;       // ... the pause card, with the time going on
    ULONGLONG m_nStartInfoDrawn = 0;
    ULONGLONG m_nStartInfoFactsAt = 0;   // when the facts were there (0 not yet, 1 from the start)
    int m_nStartInfoOver = 0;            // drawn with: 0 nothing else, 1 the bar (above it), 2 the pause card or the time box (clear of it), 3 the bar and the next episode card (clear of both)
    int StartInfoOver() const;
    bool m_bStartInfoHeld = false;       // stays with the pause card, until that goes
    ULONGLONG m_nStartInfoEndAt = 0;     // fades out from here on
    float m_fStartInfoFade = 0.0f;       // as last drawn
    SIZE m_startInfoOut = {};
    CStringW m_strCardTitle, m_strCardLine;
    CStringW m_strCardSeries, m_strCardEpisode; // an episode's title in two parts, for when the whole doesn't fit on a line
    std::vector<TvInfoBadge> m_cardBadges;
    bool m_bCardTitle = true;            // the title is on
    static bool CardClockOn(bool paused);
    int m_nCardMinute[2] = { -1, -1 };   // the minute its clock was last drawn with, for the start card and the pause card (-1: no clock)
    bool CardClockMoved(bool paused) const;
    bool m_bCardTitleNew = false;        // it changed with the facts: fades in with them
    float m_fCardDetail = 1.0f;          // how far the facts have faded in (the card at the start comes before them)
    bool m_bCardRowTags = false, m_bCardRowLine = false; // not known yet, but on: their rows are kept free
    bool m_bCardTitleWrap = false;       // ... and may take a second line
    bool m_bCardComplete = false;        // all of it was known when last read
    HBITMAP m_hbmStartInfo = nullptr;
    UINT_PTR m_nMessageTimer = 0;
    HBITMAP m_hbmMessage = nullptr;
    SIZE m_messageSize = {};
    bool m_bMessageLow = false;
    CComPtr<IMadVROsdServices> m_pMadVr; // the madVR filter when it's the renderer (its settings, info)
    CComPtr<IMadVROsdServices> m_pWinOsd; // the own-window overlay (TvOsdWindow), made when first needed
    HWND m_hWinOsdVideo = nullptr;
    bool m_bWindowOsd = false;
    POINT m_lastOrigin = { LONG_MIN, LONG_MIN }; // own windows: follow the video window when it moves
    ULONGLONG m_nLastTick = 0;           // animation steps scale with the real time between ticks
    ULONGLONG m_nBackDownAt = 0;         // Back pressed (held down = close everything)
    bool m_bSwallowBack = false;         // ...then its remaining repeats are eaten until it's released
    bool ChooseOverlay();                // picks m_pOsd from the TV option and what's playing
    int BarHeightAt(int outH) const;     // from the control bar's top (as RenderBar draws it) down to the bottom edge
    int BarRaiseAt(int outH) const;      // ... how much of that is below it (TvOpt::BarRaise, as far as a menu still fits above)
    int BarUnit(int outH) const;         // what the bar's sizes are made of (TvOpt::BarSizePct, as far as its buttons fit side by side)
    int BarOwnHeight(int outH) const;    // the bar without the room below it
    bool HasChapters() const;
    bool HasPlaylists() const;           // a Blu-ray with more than one playlist is playing
    static void FindDiscPlaylists(CMainFrame* pMainFrame);
    void SettingsBand(int outH, int& top, int& bottom) const; // where settings pages may sit
    void SwitchOverlay();
    void SwitchInfoKind();               // info panel: video <-> audio
    RECT m_hitInfoTab[3] = {};           // info panel tabs (mouse): 0 video, 1 audio, 2 scopes (madVR only)
    void ShowInfoTab(int tab);           // Video / Audio / Scopes, keeping the way back
    void RestartPlayer();                // Quit page: a new player with this file and position, then exit
    void ReopenAtSamePlace();            // a new renderer: the file again, same position and tracks
    int InfoTabCount() const { return (TV_SCOPES && m_pMadVr) ? 3 : 2; }
    void RenderScopes();                 // Info > Scopes: waveform, tone curve, history, stats (madVR)
    unsigned m_nScopesVersion = 0;       // last measurement drawn
    int MadVrDisplayNits();              // madVR's "display peak luminance" (tone mapping target), 0 if unknown
    HBITMAP m_hbmMenu = nullptr;
    HBITMAP m_hbmPreview = nullptr;  // control bar preview
    HBITMAP m_hbmSubPreview = nullptr; // sample subtitle (subtitle opacity)
    void HideFilterSubtitles(bool hide); // VSFilter's / XySubFilter's own, while the sample shows
    bool m_bFilterSubsHidden = false;

    // Info panels (pinned to the top, full width): chip rows, then detail lines in columns, paged
    std::vector<TvInfoLine> m_info;
    std::vector<TvInfoChip> m_chips1, m_chips2; // source card, output card
    std::vector<TvInfoBadge> m_badges;
    CStringW m_strInfoFile;
    RECT m_hitLevelPill[3] = {};     // the level switch: click a level
    int m_nInfoScroll = 0;           // current page
    int m_nInfoPages = 1;            // from the last render
    int m_nInfoVisible = 0;          // unused for paging, kept for clamping
    ULONGLONG m_nLastInfoBuild = 0;
    RECT m_hitLevelPrev = {}, m_hitLevelNext = {}; // clickable level arrows

    // Colour picker (focus row = m_nFocus: 0 hue, 1 saturation, 2 lightness)
    RECT m_hitPickerBar[3] = {};     // gradient bars, output coordinates
    int m_nDragPicker = -1;          // bar being dragged with the mouse
    ULONGLONG m_nPickerHoldStart = 0;
    int m_nOptionsFocus = 0;         // TV options submenu row to return to (from the colour picker)
    int m_nSection = 0;              // TV options submenu being shown (OptionsSection page)
    int m_nSectionFocus = 0;         // TV options row to return to from a submenu
    Page m_subStyleReturn = Page::None; // Subtitle options page: where Back goes (Subtitles or Options)
    int m_nSubStyleReturnFocus = 0;
    int m_nSubTextureReturnFocus = 0; // its row there
    bool m_bKeysFromShape = false;    // Button / key mapping was opened from the Menu shape page: Back returns there
    int m_nShapeFocus = 0;            // ... to this row
    int m_nArrowHover = 0;           // mouse over: 0 none, 1 previous, 2 next

    // Pop-up scrollbar (lists / info pages with more than fits): shown for a moment after a
    // scroll, and while the mouse is near the right edge of the window; fades in and out.
    ULONGLONG m_nScrollShownAt = 0;
    bool m_bMouseRightEdge = false;
    float m_fScroll = 0.0f;          // current scrollbar opacity
    ULONGLONG m_nScrollAnimLast = 0;
    void ShowScrollbar() { m_nScrollShownAt = GetTickCount64(); }
    float ScrollbarAmount();         // 0..1 opacity, keeps redrawing while it animates

    // The scrollbar is also a mouse control: click the track to jump, drag the thumb.
    RECT m_hitScrollTrack = {};      // generous hit area (output coordinates), empty = no scrollbar
    int m_hitScrollTop = 0, m_hitScrollH = 0, m_hitScrollThumbH = 0;
    int m_nScrollMax = 0;            // highest scroll position (list offset or info page)
    bool m_bDragScroll = false;
    void ScrollToY(int y, bool follow = false); // maps a mouse y on the track to a scroll position (follow: dragging)
    void ScrollBy(float lines);      // mouse wheel on a list: scrolls the page, the highlight stays in view
    void KeepFocusInView();          // after scrolling: the nearest selectable row of the focus's column in view

    int m_nPendingAudio = kNoPending;    // audio track index chosen with Left/Right, not applied yet
    int m_nPendingSubtitle = kNoPending; // subtitle index (-1 = off) chosen with Left/Right
    UINT_PTR m_nApplyTimer = 0;

    // Control bar state
    int m_nBarRow = 1;                   // 0 = seek row, 1 = buttons
    BarButton m_barButton = BarButton::PlayPause;
    REFERENCE_TIME m_rtPreview = -1;     // seek preview target, -1 = none
    REFERENCE_TIME m_rtDragSought = -1;  // mouse drag: last position actually sought
    ULONGLONG m_nLastDragSeek = 0;
    void DragSeekNow(bool force);        // mouse drag: live seek (throttled, key frames like MPC-HC's bar)
    void EndDragSeek();                  // mouse drag released: exact seek, resume if paused for it
    bool m_bPausedForDrag = false;       // MPC-HC's "pause while dragging the seek bar"
    REFERENCE_TIME m_rtInstantTarget = -1; // last jump's target (positions lag a moment, see JumpBase)
    ULONGLONG m_nInstantAt = 0;
    bool InstantSeek() const;            // TV options: jump at once instead of preview + pause
    bool SeekWaitsForOk() const;         // TV options: the seek preview waits for OK
    bool PreviewShowsSelection() const;  // bar preview shows a selected button (button name / icon options)
    ULONGLONG m_nDemoPhase = 0;          // which button that preview shows (changes every 1.6 s)
    ULONGLONG m_nScrubHoldStart = 0;     // when the held Left/Right key went down
    ULONGLONG m_nLastScrub = 0;          // last preview step (held keys are throttled)
    REFERENCE_TIME m_rtDot = -1;         // where the bar's playhead dot is drawn (glides to the position)
    REFERENCE_TIME m_rtDotDur = 0;       // the duration it was drawn for (another file: no glide)
    ULONGLONG m_nDotTick = 0;            // when the dot was last drawn
    ULONGLONG m_nDotWatchUntil = 0;      // after a seek: draw the bar every frame until then
    bool m_bDotMoving = false;           // the dot hasn't reached the position yet
    REFERENCE_TIME m_rtBarDrawn = 0;     // the position and state the bar shows (BarMoved)
    bool m_bBarDrawnPlaying = false;
    int m_nGlideDir = 0;                 // held Left / Right gliding the preview: -1 / +1, 0 not
    ULONGLONG m_nGlideTick = 0;          // when the glide last moved
    ULONGLONG m_nGlideKey = 0;           // last key repeat of the glide
    ULONGLONG m_nLastBarRender = 0;

    // Where things were drawn (output coordinates), for mouse hit-testing
    RECT m_outRect = {};           // madVR's full output rect in the video window's client area
    RECT m_elemRect = {};          // the drawn panel / bar
    int m_hitRowsTop = 0, m_hitRowH = 0, m_hitRowsLeft = 0, m_hitRowsRight = 0, m_hitRowsVisible = 0;
    int m_hitFirstRow = 0;           // row index drawn at the top (m_nScroll, or the focus when collapsed)
    // Per row (index into m_rows), output coordinates; empty / -1 when not on screen
    std::vector<RECT> m_hitRowRect;     // the row
    std::vector<int> m_hitValueLeft;    // left arrow of its "< value >" (-1 = no arrows)
    std::vector<int> m_hitValueRightRow; // right end of its value
    int m_hitArrowW = 0;                // width of one arrow click area
    int m_hitSeekX0 = 0, m_hitSeekX1 = 0, m_hitSeekCy = 0, m_hitSeekHalfH = 0;
    struct ButtonHit { BarButton id; POINT center; };
    std::vector<ButtonHit> m_hitButtons;
    int m_hitButtonR = 0;

    // Mouse state
    POINT m_lastMouseScreen = { LONG_MIN, LONG_MIN };
    bool m_bDragSeek = false;
    bool m_bSwallowLUp = false;
    bool m_bSwallowRUp = false;
    REFERENCE_TIME m_rtHover = -1; // seek row hover time, -1 = none
    ULONGLONG m_nLastRender = 0;
    bool m_bDirty = false;

    // Focus crossfade: when the focus moves, the old highlight fades out while the new one
    // fades in (~0.15 s). Nothing travels, so it stays smooth at 24 fps video frame rates.
    // Detected at draw time, so every way of moving the focus (remote, mouse) is covered.
    struct FocusFade {
        int prev = -1, cur = -1;      // row index / button id
        ULONGLONG start = 0;
        bool valid = false;           // false = show the next focus at once
        // Returns how far the new highlight has faded in (0..1); prevOut = the fading-out one or -1.
        float Progress(int target, bool& running, int& prevOut);
    };
    FocusFade m_rowFade;              // list rows
    FocusFade m_buttonFade;           // bar buttons
    FocusFade m_arrowFade;            // info level arrows (mouse hover)
    FocusFade m_rowArrowFade;         // value arrows on list rows (mouse hover)
    int m_nRowArrowHover = 0;         // 0 none, else (row + 1) * 2 + (0 left, 1 right)
    int m_nLastBarRowDrawn = -1;

    float m_fFade = 0.0f;          // current opacity factor 0..1
    float m_fPreviewFade = 0.0f;   // bar preview under TV options: its own fade 0..1
    float m_fPreviewTarget = 0.0f;
    // Sample of the pause card, shown while "Show the pause card above the bar" is focused
    void UpdateCardSample();
    HBITMAP m_hbmCardSample = nullptr;
    float m_fCardSample = 0.0f, m_fCardSampleTarget = 0.0f; // its own fade 0..1
    int m_nCardSampleFrom = 0, m_nCardSampleTo = INT_MIN, m_nCardSampleY = 0; // it glides when the option changes
    ULONGLONG m_nCardSampleAt = 0;
    // Show / hide motion: pixels still to travel for the current fade (eased; 0 when fully shown)
    int SlideOffset(int distance) const {
        const float f = m_fFade < 0.0f ? 0.0f : (m_fFade > 1.0f ? 1.0f : m_fFade);
        const float rest = (1.0f - f) * (1.0f - f) * (1.0f - f); // ease-out
        return static_cast<int>(rest * distance + 0.5f);
    }
    float m_fFadeTarget = 0.0f;    // 1 while open, 0 while fading out

    // Presenting (TvMenu.cpp: Present): what each OSD element shows, so fade / morph steps can
    // show it again without drawing (elements: 0 menu, 1 bar preview, 2 old picture, 3-4 focus)
    struct Shown {
        bool valid = false;
        Page page = Page::None;
        int slot = 0, x = 0, y = 0, w = 0, h = 0, radius = 0;
        BYTE alpha = 0;            // full-opacity alpha (before the fade)
        int slideMode = 0;         // 0 none, 1 panel (moves down), 2 bar (rises), 3 info (drops), 4 bar preview
        int slideDist = 0;
        int drawnY = 0, drawnDy = 0;
    };
    Shown m_shown[5];
    void Present(int elem, int slot, int x, int y, int radius, BYTE alpha, int slideMode, int slideDist);
    bool RepresentMenu();          // a fade / morph step without drawing; false = draw instead
    void HideElement(int elem);
    // Focus crossfade: the page is drawn once with the new highlight; the old and new looks of
    // the two rows are blended in small overlays (instead of redrawing the page every tick)
    struct Xfade { bool active = false; int count = 0; RECT rect[3] = {}; ULONGLONG start = 0; }; // two rows + the help / hint lines
    Xfade m_xf;
    void StepXfade();
    void CancelXfade();
    Page m_lastPanelPage = Page::None;
    int m_lastPanelScroll = -1, m_lastPanelSub = -1, m_lastPanelRows = -1;
    bool m_lastPanelCompact = false;
    // madVR chips: the picked part last drawn (row, part) and the one before while its chip shrinks away
    int m_nPartAnimRow = -1, m_nPartAnimCur = -1, m_nPartAnimPrevRow = -1, m_nPartAnimPrev = -1, m_nPartAnimSub = -1;
    ULONGLONG m_nPartAnimStart = 0; // 0 = nothing changing
    static ULONGLONG PartAnimMs();
    float PartEase() const;
    float PartPick(int row, int part) const;
    float RowActive(int row) const;
    bool PartAnimating() const;
    // Transitions: the previous picture fades out (and drifts) while the new one comes in
    Shown m_oldShown;
    float m_fOld = 0.0f, m_fOldStart = 1.0f;
    int m_oldDy = 0;               // mini view: the strip glides back to its row
    float m_fMorph = 1.0f;         // mini view: the strip glides up from its row (0 -> 1)
    int m_morphDy = 0;
    int m_morphFromRow = INT_MIN;
    bool m_bForceTransition = false; // same page, new content (madVR submenus)
    int MorphOffset() const {
        const float f = m_fMorph < 0.0f ? 0.0f : (m_fMorph > 1.0f ? 1.0f : m_fMorph);
        return static_cast<int>((1.0f - f) * (1.0f - f) * (1.0f - f) * m_morphDy);
    }
    void StartOldFrame();
    void StepOldFrame();
    void PresentOld();
    void SetMadVrCompact(bool on);
    CStringW m_strInfoSig;         // info panel: redraw only when this changes
    CStringW InfoSignature() const;
    ULONGLONG m_nLastInput = 0;    // GetTickCount64 of the last key handled
    SIZE m_lastOutput = {};        // output size used for the last render
    UINT_PTR m_nTickTimer = 0;
};
