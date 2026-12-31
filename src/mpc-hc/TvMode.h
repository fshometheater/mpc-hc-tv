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

class CMainFrame;
class CAppSettings;
class STSStyle;

// Options shown on the TV overlay's "TV options" page. Each has a fixed list of
// choices; Left/Right step through them.
enum class TvOpt {
    ShowOnStart,     // show the control bar when playback starts
    ShowOnPause,     // show the control bar when playback is paused
    ShowOnSeek,      // Left/Right during playback shows: 0 the control bar, 1 a small time box, 2 nothing
    ShowOnMouse,     // moving the mouse shows the control bar: 0 no, 1 anywhere, 2 only at the bottom, where the bar is
    StatsButton,     // show the madVR statistics button (Ctrl+J) on the bar
    VideoInfoButton, // show the video info button on the bar
    AudioInfoButton, // show the audio info button on the bar
    BarHideSec,      // hide the bar after this long without a key while playing
    MenuHideSec,     // close lists after this long without a key (0 = never)
    SkipBackSec,     // bar's skip-back button
    SkipFwdSec,      // bar's skip-forward button
    SeekStepSec,     // one Left/Right tap on the seek row
    HoldSpeedup,     // holding Left/Right seeks faster: Off, Slowest .. Fastest (Normal = original)
    SubDelayStepMs,  // subtitle delay step
    AudioDelayStepMs,// audio delay step
    XyOwnStyle,      // XySubFilter draws with the player's own subtitle style (CTvXyStyle)
    MenuTextPct,     // size of the lists
    BarSizePct,      // size of the control bar
    BarRaise,        // how far it is above the bottom edge, in % of the height
    BarFill,         // ... and its background goes on down to the edge
    SubOpacity,      // MPC-HC's default subtitle style: text opacity (read and written live)
    AccentColour,    // highlight colour of the TV overlay (named presets, or Custom = colour picker)
    AccentBrightness,// darker / lighter version of the accent colour
    FontFace,        // font of the TV overlay (fonts that ship with Windows)
    BackgroundOpacity, // opacity of panel and bar backgrounds
    AnimSpeed,       // Off / Fast / Normal / Slow for fades and the focus crossfade
    KeyHints,        // key hint line at the bottom of panels
    TimeDisplay,     // right of the seek line: duration or remaining time
    ShowClock,       // current time on the bar
    ShowEndsAt,      // "Ends at" on the bar
    SeekMode,        // Left/Right seeking: 0 preview, jump after a short pause; 1 jump on every press
    ButtonLabels,    // name of the focused / hovered bar button shown under it
    OverlayMode,     // 0 drawn inside madVR (falls back to 1 without madVR), 1 own windows (display-rate, any renderer)
    HdrMenuWhite,    // the menus' white in cd/m2 while madVR sends HDR to the display (CTvHdrOsd), 0 = as Windows has it
    MenuArea,        // CTvShape::Area: where the overlay goes: as madVR's messages, the whole screen, inside the picture
    SmoothPlayhead,  // the bar's playhead dot glides to the position (redraws the bar every frame while it moves)
    SmoothScrub,     // holding Left/Right glides the seek preview every frame (off: steps a few times a second)
    PauseScreen,     // seconds paused (without a key) before the pause screen shows; -1 = right away
    HoldOk,          // holding OK on the bar: 0 nothing, 1 opens Info, 2 opens Settings
    ChapterSnap,     // a Left/Right step that passes a chapter start within a few seconds stops on it
    PauseScreenOn,   // the pause screen on / off (PauseScreen = after how long)
    WrapAround,      // Up at the first row goes to the last (and Down at the last to the first)
    WrapWhileHeld,   // ... also while a key is held (off: a held key stops at the end)
    BarOpacity,      // control bar background opacity (separate from the panels' BackgroundOpacity)
    BackgroundColour,// panel / bar background: dark presets, last = Custom (picker)
    BarIconBrightness,// control bar icons that aren't selected: brightness %
    BarIconOpacity,  // ... and opacity % (the selected button stays full)
    BackAction,      // Back / Esc with no menu open: 0 the power menu, 1 leave fullscreen (MPC-HC's), 2 exit
    ResumeLast,      // started without a file: reopen the last one if it was stopped part-way (has a saved position)
    HoldSpeedupValues, // a held Up / Down on a madVR number changes it faster (2x, 5x, 10x the step); default off
    ClockFormat,     // times on the bar / pause screen: 0 Windows' format, 1 24-hour, 2 12-hour
    LogoChoice,      // the empty player's logo: 0 MPC-HC's, 1 MPC-HC TV, 2 black (nothing)
    MadVrBuild,      // which madVR the madVR pages are for: 0 auto (detected, see TvMadVrVersion), 1 release, 2 test build
    BackupAsk,       // Backup and restore: choose the file each time (file dialog) instead of Documents\MPC-HC TV\Backups
    ServerReport,    // a Jellyfin / Emby / Plex stream: tell the server what plays, where, and when it stops (see TvMediaServer)
    ServerResume,    // ... and start where the server says it was stopped
    NextPopup,       // a Jellyfin / Emby episode: offer the next one 0 never, 1 a fixed time before the end, 2 from the last chapter on
    NextPopupSec,    // ... the fixed time (also for 2 when the file has no fitting last chapter)
    NextAutoPlay,    // ... and start it at the end by itself, unless "Not now" was picked
    NextTracks,      // ... with the audio language and subtitles of this one, when it has them (also by the Next button)
    NextOverBar,     // ... and keep the pop-up above the control bar while that shows
    NextInApp,       // the player closes after another episode than the app started: the app opens that one's page
    StartInfoOn,     // the info card (title and key facts) when a file starts, on / off
    StartInfoSec,    // ... for this long
    CardStartPlace,  // ... where and how wide (CardPlace)
    CardPausePlace,  // the pause screen is the same card, with a place and width of its own
    CardTitle,       // what the card at the start shows: these fourteen
    CardTitleWrap,   // a long title goes on on a second line (off: cut off with ...)
    CardResolution,
    CardHdr,
    CardCodec,
    CardFps,
    CardChroma,
    CardBitrate,
    CardSound,
    CardAudioRate,   // the sound's bit rate and sample rate
    CardSampleRate,
    CardLanguage,
    CardColorful,    // its tags in color, as in the info panels (off: all plain)
    CardClock,       // the time of day at its top right
    PauseTitle,      // ... and the pause screen's card, in the same order (CTvMode::CardOpt)
    PauseTitleWrap,
    PauseResolution,
    PauseHdr,
    PauseCodec,
    PauseFps,
    PauseChroma,
    PauseBitrate,
    PauseSound,
    PauseAudioRate,
    PauseSampleRate,
    PauseLanguage,
    PauseColorful,
    PauseClock,
    BarOpensOn,      // what is selected when the control bar opens: 0 play, 1 the seek line, 2 Settings
    BarPausePlay,    // ... but Play when pausing opened it
    PauseCardBar,    // paused with the control bar open: the pause card above it (off: instead of it)
    PauseOneCard,    // paused, the info card replaces the pause card (off: both show)
    SeekCardPlace,   // where the small time box of ShowOnSeek is (CardPlace, its width isn't used)
    SeekThumb,       // a small picture of the film at the place while seeking (CTvThumbs)
    SeekThumbSize,   // ... its width in % of the screen's
    SeekThumbOpacity,
    SeekThumbSmooth, // ... how many pictures while the place moves (CTvThumbs::Effort)
    SeekThumbGpu,    // ... decoded by the graphics card
    // MPC-HC's own jump distances (Options > Tweaks), used by its small / medium / large jump
    // commands (assignable in Remote keys); read and written live, in ms
    JumpSmall,
    JumpMedium,
    JumpLarge,
    // MPC-HC's own default subtitle style (Options > Subtitles > Default Style), read and
    // written live; not stored in the TvMode section. SubOpacity above is one of them too.
    SubFont,         // font name (short list of installed fonts)
    SubSize,         // Scale x and y together, %
    SubColour,       // text colour presets
    SubBorderStyle,  // Outline / Opaque box
    SubOutlineWidth, // tenths of a pixel (script pixels)
    SubOutlineOpacity,
    SubShadowDepth,  // tenths
    SubShadowOpacity,
    SubMargin,       // distance from the top and bottom
    SubSideMargin,   // distance from the left and right
    SubRelativeTo,   // Window / Video / Auto
    // MPC-HC's own player settings, read and written live (TV options > Player); not stored in the
    // TvMode section, saved with MPC-HC's settings
    LaunchFullscreen,    // Options > Playback > Fullscreen: open files in fullscreen
    RememberFilePos,     // Options > Player > History: remember file position
    ExitFullscreenAtEnd, // Options > Playback > Fullscreen: leave fullscreen at the end
    AfterPlayback,       // Play > After playback (MPC-HC's AfterPlayback values)
    SubOverrideStyled,   // Play > Subtitles > Override all styles: subtitles with their own styles use the default style too
    SubTextureRes,       // Options > Subtitles: maximum texture resolution (index in its list of sizes)
    SubSize200,          // SubSize in pictures of 2.00:1, 2.40:1, 2.60:1 (g_subtitleShapeSize), -1 = not set
    SubSize240,
    SubSize260,
    SubMargin200,        // ... and SubMargin (g_subtitleShapeMargin)
    SubMargin240,
    SubMargin260,
    SubScene,            // the subtitles' brightness follows the scene (SubtitleLight.h)
    SubSceneDark,        // ... in dark scenes, %
    SubSceneBright,      // ... in bright ones
    // Video > Menu shape (TvShape)
    MenuShape,           // CTvShape::Choice: Auto (madVR's lens setting), Off, fixed shapes, custom ones
    ShapeCustom1,        // custom shapes in hundredths, 100 = not set
    ShapeCustom2,
    ShapeCustom3,
    ShapeCustom4,
    ShapeSubtitles,      // the subtitles take the menus' shape
    ShapeSubtitleSize,   // through the lens: 0 the player's style keeps its size (squeezed), 1 it grows with the wider picture
    ShapeMenuSize,       // through the lens: 0 the menus keep their size (squeezed), 1 they grow by the shape
    // Settings > Updates (TvUpdate). The first two are MPC-HC's own (Options > Miscellaneous), read and written live
    UpdateCheck,         // look for a new version by itself
    UpdateEvery,         // ... this often (days)
    UpdateNotice,        // ... and say so: 0 no, 1 with no film open, 2 also while one plays
    Count
};

// Where the info card is and how wide: six places, each wide (every text on one line) or narrow (texts go on below)
struct CardPlace {
    bool bottom;
    int column; // 0 left, 1 center, 2 right
    bool wide;
    static constexpr int kCount = 12;
    constexpr int Value() const { return (bottom ? 6 : 0) + column * 2 + (wide ? 1 : 0); }
    static constexpr CardPlace From(int v) { return { v >= 6, (v % 6) / 2, v % 2 == 1 }; }
};

// The cards that can be placed by hand, each with a place and an offset of its own
enum class TvCard { Start, Pause, Seek };
constexpr TvCard InfoCard(bool paused) { return paused ? TvCard::Pause : TvCard::Start; }

// True for the options above that change MPC-HC's subtitle style.
inline bool IsSubtitleStyleOpt(TvOpt opt)
{
    return opt == TvOpt::SubOpacity || (opt >= TvOpt::SubFont && opt <= TvOpt::SubRelativeTo);
}

// True for options that live in MPC-HC's own settings (not the TvMode section).
inline bool IsMpcSettingOpt(TvOpt opt)
{
    return IsSubtitleStyleOpt(opt) || opt == TvOpt::JumpSmall || opt == TvOpt::JumpMedium || opt == TvOpt::JumpLarge ||
           (opt >= TvOpt::LaunchFullscreen && opt <= TvOpt::SubOverrideStyled) || opt == TvOpt::LogoChoice ||
           opt == TvOpt::UpdateCheck || opt == TvOpt::UpdateEvery;
}

// Switching between TV Mode and Desktop Mode, and the TV options.
//
// TV Mode = the TV overlay (CTvMenu) takes the remote keys, and MPC-HC's own bars,
// caption/menu and playlist follow TV Mode's own layout (first time: like View >
// Presets > Minimal). Fullscreen stays the user's own choice. Each mode remembers its
// own layout: changes made in View while in TV Mode stay with TV Mode, and leaving TV
// Mode puts back the desktop layout.
//
// The mode is remembered between runs; /tv on the command line forces it on.
// Everything is stored in MPC-HC's normal settings store (registry or .ini) under
// its own "TvMode" section, so AppSettings' load/save code is untouched.
class CTvMode
{
public:
    static void OnMainFrameCreated(CMainFrame* pMainFrame); // end of CMainFrame::OnCreate
    static void OnCommand(CMainFrame* pMainFrame, UINT nID); // ID_TV_MODE, ID_TV_MODE_APPLY*
    static void OnUpdateCommand(CCmdUI* pCmdUI);             // check mark on View > TV Mode

    static bool IsOn();
    static void AddMissingMenuItems(CMenu* pMenu); // TV items a translated menu lacks (OnInitMenuPopup)
    static bool RecommendedPending();    // the installer's "Apply recommended TV settings" box was ticked
    static void AskRecommendedOnFirstPortableStart(); // zip copy, first start: the same question as a dialog
    static void ApplyRecommendedSettings(CAppSettings& s); // its player settings (while settings load)
    static void ApplyRecommended();      // ... and its layout, once the main window exists
    // View > Presets > TV: caption and menu, no toolbars; TV Minimal: borderless, no toolbars
    static void SetTvPresetLayout(bool minimal = false);
    // The last file of MPC-HC's recent files: OpenLastFile opens it (File > Recent files > the first one),
    // or offers File > Quick Open when there is none. Start-up: StartsWithoutMedia is asked before the
    // command line is handled, ResumeAtStart after it ("Open the last file on start").
    static bool OpenLastFile(CMainFrame* pMainFrame);
    static bool StartsWithoutMedia(const CAppSettings& s);
    static void ResumeAtStart(CMainFrame* pMainFrame);
    static void Enter(CMainFrame* pMainFrame, bool fromDesktop);
    static void Leave(CMainFrame* pMainFrame);

    // TV options
    static int Get(TvOpt opt);
    static bool IsOn(TvOpt opt) { return Get(opt) != 0; }
    static void Step(TvOpt opt, int dir);     // next / previous choice (wraps)
    static void Set(TvOpt opt, int value);    // one of its choices
    // The info card's part opt (CardTitle .. CardClock) for the start card, or the same one for the pause screen
    static TvOpt CardOpt(TvOpt opt, bool paused)
    {
        return paused ? static_cast<TvOpt>(static_cast<int>(opt) + static_cast<int>(TvOpt::PauseTitle) - static_cast<int>(TvOpt::CardTitle)) : opt;
    }
    // How far the card is moved from its place (right and down), in pixels of a 2160 lines high screen; 0 again at another place
    static POINT CardOffset(TvCard card);
    static void SetCardOffset(TvCard card, POINT offset);
    static TvOpt CardPlaceOpt(TvCard card) { return card == TvCard::Pause ? TvOpt::CardPausePlace : card == TvCard::Seek ? TvOpt::SeekCardPlace : TvOpt::CardStartPlace; }
    static bool IsCardPlace(TvOpt opt) { return opt == TvOpt::CardStartPlace || opt == TvOpt::CardPausePlace || opt == TvOpt::SeekCardPlace; }
    static TvCard CardOf(TvOpt placeOpt) { return placeOpt == TvOpt::CardPausePlace ? TvCard::Pause : placeOpt == TvOpt::SeekCardPlace ? TvCard::Seek : TvCard::Start; }
    static std::vector<std::pair<int, CStringW>> Choices(TvOpt opt); // what can be picked: value, text
    static int ChoiceCount(TvOpt opt);
    static bool IsRange(TvOpt opt);           // a number with many steps (sizes, opacity, outline ...): a slider
    static std::vector<int> ChoiceValues(TvOpt opt);
    static CStringW Label(TvOpt opt);
    static bool IsOnOff(TvOpt opt);           // a plain on / off option (drawn as a switch)
    static CStringW ValueText(TvOpt opt);
    static CStringW ValueTextFor(TvOpt opt, int value);       // as ValueText, for any of its values
    static std::vector<CStringW> AllValueTexts(TvOpt opt);    // every choice's text (widest-value layout)
    static void ResetOptions();      // TV options only; MPC-HC's subtitle style is left alone
    // Subtitle style page: the TV defaults written into a style (also used by MPC-HC's
    // settings loader when no subtitle style was saved yet), or into the live one.
    static void SubtitleStyleDefaults(STSStyle& style);
    static void ResetSubtitleStyle();
    static void UpdateSubtitleShapes(); // SubSize200 .. SubMargin260 for the subtitle renderers
    static void UpdateSubtitleScene(); // SubScene .. SubSceneBright for the video renderer
    static bool IsSubtitleScene(TvOpt opt) { return opt >= TvOpt::SubScene && opt <= TvOpt::SubSceneBright; }
    static bool IsSubtitleShape(TvOpt opt) { return opt >= TvOpt::SubSize200 && opt <= TvOpt::SubMargin260; }
    static double SubtitleShape(TvOpt opt); // the picture shape that option is for
    static int SubtitleShapeNow(TvOpt opt); // its size or distance there, set or not
    static int SubTextureForDisplay(HWND hWnd); // the SubTextureRes nearest to the width of the display hWnd is on

    static COLORREF Accent();        // from AccentColour (+ custom colour) and AccentBrightness
    static LPCWSTR Font();           // from FontFace

    // Custom accent colour (colour picker): hue 0-359, saturation and lightness 0-100
    static constexpr int kCustomAccent = 10; // AccentColour value meaning "Custom"
    static int CustomHue();
    static int CustomSat();
    static int CustomLight();
    static void SetCustom(int hue, int sat, int light); // also selects Custom as the accent
    static constexpr int kCustomBackground = 8; // BackgroundColour value meaning "Custom"
    static int BgHue();
    static int BgSat();
    static int BgLight();
    static void SetCustomBackground(int hue, int sat, int light); // also selects Custom as the background
    static COLORREF Background();             // panel / bar background colour
    // Custom subtitle text colour (picker): kept as hue / saturation / lightness so the hue survives greys;
    // SubColourFromStyle re-reads them from the subtitle style when it was changed elsewhere
    static void SubColourFromStyle();
    static int SubHue();
    static int SubSat();
    static int SubLight();
    static void SetSubColour(int hue, int sat, int light); // also sets the subtitle style's text colour
    static COLORREF Hsl(int hue, int sat, int light);

    // Animation speed factor: 0 = off, 0.5 = fast, 1 = normal, 2 = slow
    static float AnimScale();
    // Hold speed-up factor for seeking: 0 = off, 1 = normal (the original curve), > 1 faster
    static float HoldSpeed();

    // Small remembered values that aren't on the options page (e.g. the info panels' level).
    static int GetValue(LPCTSTR key, int def);
    static void SetValue(LPCTSTR key, int value);
    static CString GetText(LPCTSTR key);              // e.g. the bar layout; empty = not set
    static void SetText(LPCTSTR key, LPCTSTR value);

private:
    // Remembered View layouts (toolbars, caption/menu mode, playlist panel); members so
    // they can reach CMainFrame's protected parts through its friend declaration.
    static void SaveLayout(CMainFrame* pMainFrame, bool tvLayout);
    static void ApplyLayout(CMainFrame* pMainFrame, bool tvLayout);
};
