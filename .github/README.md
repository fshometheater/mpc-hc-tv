<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="../docs/screenshots/logo-dark.png">
    <img src="../docs/screenshots/logo-light.png" alt="MPC-HC TV" width="440">
  </picture>
</p>

<p align="center">
  <b>MPC-HC with a remote-friendly TV Mode.</b><br>
  Arrows, OK and Back drive everything, drawn over madVR or any other renderer.
</p>

<p align="center">
  <a href="https://github.com/fshometheater/mpc-hc-tv/releases"><b>Download</b></a> ·
  <a href="#features">Features</a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="../BUILD.md">Building</a>
</p>

---

MPC-HC TV is a fork of [MPC-HC](https://github.com/clsid2/mpc-hc) (clsid2) 2.8.7 that adds a **TV Mode**:
a full-screen overlay for watching from the couch with a remote. Everything works with arrows, OK and
Back, and with the mouse too. Outside TV Mode it is the normal MPC-HC: its menus, keys, Options dialog
and web interface are unchanged.

> **Version 0.4.3.** TV Mode is still growing toward 1.0, so new versions may add settings or change
> how some pages work. Feedback and bug reports are welcome in the Issues.

> **madVR:** TV Mode's madVR pages were made and tested with **madVR 0.92.17 test build 210**
> (madshi's HDR measurement build):
> [announcement on AVS Forum](https://www.avsforum.com/posts/64465710/) ·
> [download (madVRhdrMeasure210.zip)](https://madshi.net/madVRhdrMeasure210.zip).
> The standard 0.92.17 release is recognised too: the pages show the settings of the build that's
> installed. Everything else in TV Mode works with any renderer.

<p align="center">
  <img src="../docs/screenshots/tv-mode.png" alt="MPC-HC TV's control bar over a film" width="100%">
  <br>
  <sub>Picture: <a href="https://studio.blender.org/films/singularity/"><i>Singularity</i></a> (Blender Studio, 2026), (CC) Blender Foundation | studio.blender.org, <a href="https://creativecommons.org/licenses/by/4.0/">CC BY 4.0</a>. Screenshots in this page show frames of it with TV Mode on top, scaled down.</sub>
</p>

## Features

### Control bar
- Seek line with chapter marks and the chapter name, elapsed time and length or time left, clock and
  "Ends at".
- Transport (previous, skip back, play / pause, skip forward, next), volume with a slider, then
  **Subtitles**, **Audio**, **Chapters**, **Video**, **Info**, **Settings**, **Fullscreen** and **Power**.
- Show, hide and reorder buttons and add separators, in the button editor or **right on the bar** (Control bar > Buttons > Edit the bar in place: pick, move, remove, and a **+** to add).
- **Smooth seeking**: a tap moves one step; holding glides the preview every frame and speeds up.
  The jump happens after a short pause, right away, or after OK (Back cancels). Jumps that happen at once
  (right away, the skip buttons) land on a nearby keyframe when MPC-HC's *Fast seek* is on (Options > Tweaks,
  on by default), so the picture shows sooner; chapter starts stay exact.
- Smooth playhead, chapter snapping and a chapter list.
- **Blu-ray playlists**: on a Blu-ray with more than one playlist, a disc button lists them with their lengths, for discs where
  the longest one (which the player opens) isn't the film.
- Choose what the bar opens on (play button, seek line or Settings), and whether moving the mouse shows it right away,
  only at the bottom of the screen, or not at all.
- **Move the control bar up** for screens whose lower edge is cut off or masked, with or without its background down to the
  bottom edge. Menus and cards stay above it.
- Seeking shows on the bar, on its seek line alone, or in a small time box, which can be placed anywhere on the picture (Settings > Seeking > *Position*).
- **Preview picture** (Settings > Seeking, off by default): a small picture of the film at the place you are seeking to, with the
  brightness and colors of the film on the screen. Its size and opacity are set in a live view, as well as its
  smoothness and whether the graphics card decodes it.

### Info card
- **When a film starts**, a card shows the title and the key facts (resolution, HDR format, frame rate, bit rate, sound) for
  a few seconds. For Jellyfin and Emby streams the title is the server's own: series, episode number and episode title.
- **While paused**, a second card shows the title, the time, the time left and when the film ends, instead of the control bar or
  above it. Back puts it away for the rest of the pause.
- **Up** shows the info card at any time, playing or paused; Up or Back puts it away. Left / Right seek and Down opens the
  control bar while a card is up.
- **Position and content** (Settings > Info card) opens a live view over the film: place each card, down to the pixel or by
  dragging it, and turn each of its parts on or off, a clock and the audio track's bit rate and sample rate included.

### Audio and subtitles
- Track lists with language, title, codec or format, channel layout and default / forced flags; the
  current track is marked and the list opens on it. Subtitles start with "Off" and say whether a track
  is embedded or an external file.
- The subtitle list works with MPC-HC's internal renderer, VSFilter and XySubFilter, and *Subtitle renderer* (Settings >
  Subtitles) switches between those that are installed and fit the video renderer.
- Audio and subtitle delay in the same lists (OK resets to 0).
- A subtitle options page (font, size, colour or a custom colour, opacity, outline up to 30, shadow, position, distance from the edges)
  with a sample line drawn like the real subtitles, with MPC-HC's own subtitle renderer or libass, and *Override styles* to apply it to styled
  subtitles (such as ASS) too. *Maximum texture resolution* sets how big subtitles are drawn (up to 4K),
  with a choice that matches the display.
- In 2.39:1 films subtitles work together with madVR's black bar detection: they can sit inside the picture, above the
  black bar, and are as big as in a 16:9 film.
- Plain text subtitles in XySubFilter can use the same style (*Use this style with XySubFilter*).
- MPC-HC's own automatic track selection by preferred language is untouched.

### Info
- Video and audio panels: badges (4K, HDR10, Dolby Vision, Atmos ...), source next to output, the
  display mode and HDR state, decoders, bitstreaming, and the HDMI signal on NVIDIA cards.
- With madVR in SDR, the output colour space is the one madVR sends (for example BT.2020 for a display set
  up as calibrated to BT.2020), not just what Windows reports for the desktop.
- Three levels: Basic, Extended and Nightmare (everything MediaInfo knows).
- Works for streams too: when a media server passes a web address instead of a file, the title and
  MediaInfo details are read from the stream.

<p align="center">
  <img src="../docs/screenshots/video-info.png" alt="Video info panel, Nightmare level" width="100%">
</p>

### Video, madVR and LAV
- **Video page**: video renderer, madVR settings, LAV Video, pixel shaders. After changing the
  renderer, "Restart playback to apply" reopens the file at the same place with the same tracks.
- **Lists of values**: OK (or a click) on a setting with several values, such as the renderer, a colour or a
  font, opens them as a list with the current one marked; Left / Right still step through them in place.
- **Sliders for ranges**: numbers with many steps (opacity, brightness, sizes, subtitle outline, shadow and
  distance, LAV's DRC level and delay) show a slider on their row, which the mouse can drag or click.
- **madVR panel**: nearly all of madVR's settings, in the same sections and order as its own window: *Devices* (calibration,
  display modes, color & gamma, HDR, screen config), *Processing* (deinterlacing, artifact removal, image enhancements, zoom
  control), *Scaling algorithms* (chroma upscaling, image upscaling and downscaling), *Rendering* (general settings, windowed and exclusive
  mode, stereo 3d, smooth motion, dithering, screenshots, trade quality for performance), *Configuration* (files & folders,
  keyboard shortcuts) and *Tools*. They are edited live, with a mini view so the picture stays visible. **Every change applies instantly**: there's no Apply button like in madVR's own
  settings window, the picture updates while you change a value. On / off options are switches (OK or a
  click flips them); options with an on / off and a value keep both on one row (the value dimmed while off).
  **Keys:** OK makes a setting active and Left / Right pick its part (mini-view icon, step size, value,
  switch); OK on the value changes it with Left / Right until **Back**, OK on the switch flips it, OK on the
  icon switches the mini view. On pages with two columns, Left / Right past a row's last part go on to the
  other column. Up / Down always go on to the next setting, where the same part stays picked (a value being changed stays so). A number's **Step** chip (hold to run through the sizes) picks how far each
  press moves it (auto, 1, 2, 5 ... 100; remembered per setting), and the option *Faster when holding
  Left / Right* (Appearance, off by default) speeds up a held key. A number being changed
  shows a **slider** along its row: drag or click it with the mouse, in steps of the Step chip; ordered
  lists of numbers (Punch, global desaturation, highlight saturation ...) get one too. A value with a list
  of names (HDR mode, contrast recovery, TM curve, smooth motion ...) changes with Left / Right right
  away, and **OK again lists all its values**. In the **mini view**, Up / Down run
  through all settings as one list, and the two settings above and below show for a moment, rolling
  along with each move.
- **madVR HDR page**: grouped like madVR's own (Tone mapping, Recovery, Clipping and output, Scene
  detection; Curve, Brightness adjustment speed, Dynamic, Sky, HSTM), with a **short help line** for the
  setting in focus. FALL highlight mod and Detail threshold are on / off switches with their value beside
  them.
- **madVR profiles**: make profile groups, copy, rename, delete and switch profiles, change one without putting it in use, and
  set shortcuts and command lines, with an on-screen keyboard for names. The madVR pages show the profile madVR has active.
- **madVR zoom control**: all of madVR's zoom settings, such as black bar detection, cropping, zooming bars away, shifting
  the picture and moving subtitles into it.
- **madVR screen config**: masked borders, lens memory, and the anamorphic lens with its stretch factor.
- **Menu shape** (Video page), for anamorphic lenses: the TV menus and the subtitles are squeezed so the lens shows them
  at their right shape. *Auto* follows madVR's lens setting; 1.25, 1.33 and four custom shapes, each with its own key.
- **Menu area** (Appearance): the bar, menus and cards stay in the part of the screen that madVR's masked borders leave open
  (*Auto* or *Whole screen*), or *Inside the picture*, never on the black bars.
- **Reset a madVR page**: the last row of a page puts it back to madVR's defaults (OK twice), with Undo until you leave the page.
- **madVR build detection**: the madVR pages recognise which madVR is installed (the 0.92.17 release or
  test build 210) and show that build's own settings; madVR panel > Tools > *madVR build* sets it by hand.
- **LAV pages**: bitstreaming, DRC, output formats, hardware decoding, RGB levels, deinterlacing.

<p align="center">
  <img src="../docs/screenshots/madvr-settings.png" alt="madVR settings" width="75%">
</p>
<p align="center">
  <img src="../docs/screenshots/madvr-hdr.png" alt="madVR HDR settings" width="100%">
</p>
<p align="center">
  <img src="../docs/screenshots/madvr-mini-view.png" alt="madVR mini view over the film" width="100%">
  <br>
  <sub>Mini view: one setting at a time over the picture. Up / Down change it and the picture follows instantly.</sub>
</p>
<p align="center">
  <img src="../docs/screenshots/video-page.png" alt="Video page" width="60%">
</p>

### Media servers (Jellyfin, Emby, Plex)
When an app starts the player with a **stream address** from a Jellyfin, Emby or Plex server:
- **Resume**: playback starts where the server says the item was stopped, right from the first frame.
- **Progress**: playing, the position, pause and stop are reported back, so the server's *Continue
  watching* and watched status stay right (played to the end = watched).
- **Tracks**: the audio and subtitle tracks chosen in the app are used when the address or the server
  knows them.
- **Next episode** (Jellyfin and Emby): near the end of an episode a card offers the next one (*Play now* / *Not now*), and it
  starts when this one ends. It comes with a last chapter of up to 2 minutes, or at a time you choose before the end, and stays up above
  the control bar. The Next button goes there too once there are no more chapters. Settings > Player changes it or turns it off.
  *Keep tracks for the next episode* (off by default) goes on with the same audio language and subtitles where the next one has them.
- **Access keys stay private**: an address's key or password is never kept in history, recent files,
  Windows' recent items or the saved playlist, and the window title, the OSD and the web interface show it
  as "hidden". The player talks only to the server in the address.
- TV options > Player > *Jellyfin / Emby / Plex streams* turns reporting and resuming off. Local files are
  not affected.

### Backup and restore
- Settings > **Backup and restore**: LAV Audio, LAV Video, LAV Splitter, madVR (all its settings and the
  files they point to, such as 3DLUTs), TV Mode, keys and remote, MPC-HC's settings and shader files, and
  optionally recent files / resume / window positions, in one file (`Documents\MPC-HC TV\Backups`, or a file
  you choose each time). The row shows when the backup was made.
- **Restore** lists the backups, lets you pick the parts, applies madVR at once and the rest after a
  restart (offered right there). Subtitle download logins, the web interface and the downloader stay this
  PC's; a backup from another PC can keep this PC's audio and display devices.
- A backup file is treated as untrusted: network locations, access keys, external filters that aren't on
  this PC and files aimed outside the backup folders are left out, and the result says so.

### TV options
- **Look**: accent colour (presets or custom), background colour, menu opacity and size, font, the logo with no file (MPC-HC, MPC-HC TV or black), animation speed (Off to Slowest).
- **Control bar**: when it shows (start, pause, mouse), what it opens on, what's on it, its size, height and opacity, the clock (Windows' format, 24-hour or 12-hour), Hold OK, skip distances.
- **Player**: **Resume the last file on start** (started on its own, with no file from a media server,
  Explorer or the command line, the player carries on with the last file if it was stopped part-way),
  the next episode, what Back does when nothing is open, and MPC-HC's own *remember file position*,
  *open in fullscreen*, *leave fullscreen at the end* and *after playback*, changed from the remote,
  and the media server switches (report playback, resume where the server says).
- **Seeking**: how it shows and where, step, hold speed-up, smooth scrubbing, chapter snapping, MPC-HC's jump distances.
- **Button / key mapping**: any key for any command, including holds (0.6 s, OK included) and the arrow
  keys, so a remote with few buttons goes a long way. Set, Set hold, Edit and Clear work from the
  remote itself; Edit shows a command's keys as tags so one can be removed and the others kept.
  *Add a shortcut* sets a key for a button of the control bar, such as Settings, madVR or the power menu.
- **About**: the MPC-HC TV and MPC-HC versions and build, where the settings are saved, LAV Filters, madVR
  and the renderer in use, Windows, the graphics card with its driver, and the display mode.
- Menus wrap around, scroll smoothly with the mouse wheel, and skip options that don't apply. When a page
  gains or loses rows, the panel eases to its new size.

<p align="center">
  <img src="../docs/screenshots/settings.png" alt="Settings" width="54.8%">
  <img src="../docs/screenshots/control-bar-options.png" alt="Control bar options" width="43.2%">
</p>

### Power menu
- Back with nothing open opens the **power menu**: Exit, Enter / Exit fullscreen, Restart player.
  (It can also be set to leave fullscreen or exit the player directly.)
- The **Power** button in the bar's corner opens it too.

<p align="center">
  <img src="../docs/screenshots/power-menu.png" alt="Power menu" width="55%">
</p>

### Drawing
- **Own window** (default): drawn over the video with any renderer (madVR, MPC Video Renderer, EVR),
  animated at the display's refresh rate.
- **Inside madVR**: drawn into madVR's own picture, which keeps working in HDR passthrough and
  exclusive fullscreen.
- **Menu brightness (HDR)** (Settings > Appearance): how bright the menus are while madVR sends HDR to the display, like Windows'
  own SDR brightness or 50 to 600 nits.

### Languages
- TV Mode is in the View menu in every language MPC-HC is translated into.
- All of TV Mode follows the player's interface language (View > Language), in every language MPC-HC
  ships. English uses American spelling; English (British) has the British one. The other languages are
  machine translated; corrections are welcome. The texts live in
  `distrib/tv-lang/` as `.po` files, one per language, and are installed next to MPC-HC's language files.
- Titles, track and chapter names and file names are shown as they are.

## Getting started

1. Download the installer or the portable zip from the
   [releases](https://github.com/fshometheater/mpc-hc-tv/releases) (64-bit or 32-bit).
2. The installer's **"Apply recommended TV settings"** (ticked by default) turns on TV Mode with the TV
   layout, fullscreen on open, the dark theme, the TV logo, the TV subtitle style, subtitles drawn at up to 4K and *Resume the last
   file on start*. It also turns on MPC-HC's *remember file position*; if a media server handles
   resume, untick the box or switch that option off afterwards.
   The installer can also set a 24-hour clock for TV Mode, and open your video files with MPC-HC TV: tick the box, then
   confirm it in the Windows settings the last page opens (Windows lets only you choose the default program). The **portable zip** asks the same question on its first
   start; it keeps its settings where an installed MPC-HC does, so answering Yes may change those.
   MPC-HC TV installs into its own folder, next to a plain MPC-HC if you have one; both use the same player settings.
   Versions up to 0.3.1 shared MPC-HC's folder and are moved to the new one: if another app starts the player, change the
   path there, or keep the old folder on the installer's folder page.
3. TV Mode stays on from then on. To switch it off or on: View > TV Mode, or View > Presets > **TV**
   (key 5) / **TV Minimal** (key 6, borderless).
4. Open the control bar with **Down** (or the key you set), move with the arrows, OK selects, Back goes
   back.
5. With no file loaded, a click on the player opens the last file from the recent files (a file picker
   if there is none).

> **Windows SmartScreen:** the installer and the player are not code-signed (neither is MPC-HC itself),
> so the first start may show "Windows protected your PC". Click **More info**, then **Run anyway**. Each
> release lists the SHA-256 of its files; to check a download, run `Get-FileHash <file>` in PowerShell
> and compare.

madVR is not included; install it the usual way and select it under Options > Playback > Output. For
the madVR pages, **madVR 0.92.17 test build 210**
([download](https://madshi.net/madVRhdrMeasure210.zip),
[announcement](https://www.avsforum.com/posts/64465710/)) or the 0.92.17 release; see the note at the top.

### Using it from a media server
An app that can start an external player with a file or a stream address can use `mpc-hc64.exe`; no extra arguments are needed.
How to set that up depends on the app. If the app can pass a start position, add `/start` followed by it in
milliseconds. MPC-HC's web interface (port 13579, `/variables.html`) works as before, so scripts that read
`position`, `duration` and `state` keep working.

With a Jellyfin, Emby or Plex **stream address**, the player resumes, reports progress and picks the app's
tracks by itself (see [Media servers](#media-servers-jellyfin-emby-plex)); a `/start` given by the app wins
over the server's position. If the media server handles resume, switch MPC-HC's own *remember file position*
off.

To open a file with the audio and subtitle tracks the server chose, add:

| Switch | Effect |
|---|---|
| `/audiotrack <n>` | the Nth audio track (1 = the first) |
| `/subtitletrack <n>` | the Nth subtitle track **inside the file**, in file order (subtitle files next to it are not counted) |
| `/subtitletrack off` | subtitles off |
| `/title "<text>"` | the title to show instead of the file name (for episodes, the series and number are added from a file name like S01E02) |

For example `mpc-hc64.exe "movie.mkv" /fullscreen /start 0 /audiotrack 2 /subtitletrack 4`. The track switches apply once
the file has opened, override the automatic language-based choice for that file only, and a number that
is out of range is ignored. They also work when the player is already running and receives the file.
As with choosing "Off" in the player, `off` turns MPC-HC's subtitles setting off until a track is chosen again.

### Updates
**Settings > Updates** checks for a new version, shows what's new in it, downloads its installer with a progress display, checks
the file against the SHA-256 GitHub gives for it, and installs it right away or when the player closes. Windows asks for
permission; the settings stay as they are. (A portable copy opens the download page instead.)

Everything automatic is off by default: checking at the start (every day, week, 2 weeks or month), and a small notice in the corner,
either only with no film open or also while one plays. A new version is then also marked on the Settings button until it is
installed or skipped. The installer has a box for all of it. The check asks GitHub for this repository's newest release and sends
nothing but the player's version (MPC-HC TV 0.4.3).

## Building

See [BUILD.md](../BUILD.md). In short: Visual Studio 2022 or 2026 with the v143 tools, the player
project only, and the LAV Filters, translations and MediaInfo from the official MPC-HC release of the
same version. Making release packages is in [docs/RELEASE.md](../docs/RELEASE.md).

Most TV code lives in the new `src/mpc-hc/Tv*.cpp` / `Tv*.h` files; changes to MPC-HC's own files are
small and marked `TV MODE`, so new MPC-HC releases merge in easily.

## Licence and credits

MPC-HC TV is based on [MPC-HC](https://github.com/clsid2/mpc-hc) by clsid2 and the MPC-HC team, and like
MPC-HC it is licensed under the **GPL-3.0** (see [COPYING.txt](../COPYING.txt)). The packages include
[LAV Filters](https://github.com/clsid2/LAVFilters), [MediaInfo](https://mediaarea.net/MediaInfo) and
[MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer) as shipped with MPC-HC.

Not affiliated with MPC-HC, madVR, LAV Filters, Emby, Jellyfin or Plex. The track lists follow the look and
behaviour of Emby's and Jellyfin's players; no code, icons or fonts were taken from them.

The film behind the screenshots of the control bar, the info panel and the madVR mini view is [*Singularity*](https://studio.blender.org/films/singularity/)
by Blender Studio (director Andy Goralczyk), (CC) Blender Foundation | studio.blender.org, licensed
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The screenshots show frames of it with this
player's overlay on top; they aren't endorsed by Blender. The Blender and Singularity logos are not
covered by that licence and are not used here.
