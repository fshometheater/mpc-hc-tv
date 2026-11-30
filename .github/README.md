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

MPC-HC TV is a fork of [MPC-HC](https://github.com/clsid2/mpc-hc) (clsid2) 2.8.5 that adds a **TV Mode**:
a full-screen overlay for watching from the couch with a remote. Everything works with arrows, OK and
Back, and with the mouse too. Outside TV Mode it is the normal MPC-HC: its menus, keys, Options dialog
and web interface are unchanged.

> **Development build.** This is an early version (0.2.1). Settings and behaviour may still change
> between builds. Feedback and bug reports are welcome in the Issues.

> **madVR:** TV Mode's madVR pages were made and tested with **madVR 0.92.17 test build 210**
> (madshi's HDR measurement build):
> [announcement on AVS Forum](https://www.avsforum.com/posts/64465710/) ·
> [download (madVRhdrMeasure210.zip)](https://madshi.net/madVRhdrMeasure210.zip).
> The standard 0.92.17 release may store some settings differently, so not every madVR option may show
> or work with it. Everything else in TV Mode works with any renderer.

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
- Smooth playhead, chapter snapping, a chapter list, and a pause screen with the title and times.

### Audio and subtitles
- Track lists with language, title, codec or format, channel layout and default / forced flags; the
  current track is marked and the list opens on it. Subtitles start with "Off" and say whether a track
  is embedded or an external file.
- Audio and subtitle delay in the same lists (OK resets to 0).
- A subtitle style page (font, size, colour, opacity, outline, shadow, position).
- MPC-HC's own automatic track selection by preferred language is untouched.

### Info
- Video and audio panels: badges (4K, HDR10, Dolby Vision, Atmos ...), source next to output, the
  display mode and HDR state, decoders, bitstreaming, and the HDMI signal on NVIDIA cards.
- Three levels: Basic, Extended and Nightmare (everything MediaInfo knows).
- Works for streams too: when a media server passes a web address instead of a file, the title and
  MediaInfo details are read from the stream.

<p align="center">
  <img src="../docs/screenshots/video-info.png" alt="Video info panel, Nightmare level" width="100%">
</p>

### Video, madVR and LAV
- **Video page**: video renderer, madVR settings, LAV Video, pixel shaders. After changing the
  renderer, "Restart playback to apply" reopens the file at the same place with the same tracks.
- **madVR panel**: picture (HDR, scaling refinement, smooth motion, trade quality for performance),
  display (calibration, display modes, frame rate matching) and tools, edited live with a mini view so
  the picture stays visible. **Every change applies instantly**: there's no Apply button like in madVR's own
  settings window, the picture updates while you change a value. On / off options are switches (OK or a
  click flips them); options with an on / off and a value keep both on one row (the value dimmed while off).
  **Keys:** OK makes a setting active and Left / Right pick its part (mini-view icon, step size, value,
  switch); OK on the value changes it with Left / Right, OK on the switch flips it, OK on the icon switches
  the mini view. Up / Down always go on to the next setting. A number's **Step** chip (hold to run through the sizes) picks how far each
  press moves it (auto, 1, 2, 5 ... 100; remembered per setting), and the option *Faster when holding
  Left / Right* (Appearance, off by default) speeds up a held key. In the **mini view**, Up / Down run
  through all settings as one list, and the two settings above and below show for a moment, rolling
  along with each move.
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

### TV options
- **Look**: accent colour (presets or custom), background colour, menu and bar opacity, icon
  brightness, menu and bar size, font, the logo with no file (MPC-HC, MPC-HC TV or black), animation speed (Off to Slowest).
- **Control bar**: when it shows (start, pause, mouse), what's on it, the clock (Windows' format, 24-hour or 12-hour), Hold OK, skip distances.
- **Player**: **Resume the last file on start** (started on its own, with no file from a media server,
  Explorer or the command line, the player carries on with the last file if it was stopped part-way),
  the pause screen, what Back does when nothing is open, and MPC-HC's own *remember file position*,
  *open in fullscreen*, *leave fullscreen at the end* and *after playback*, changed from the remote.
- **Seeking**: step, hold speed-up, smooth scrubbing, chapter snapping, MPC-HC's jump distances.
- **Button / key mapping**: any key for any command, including holds (0.6 s, OK included) and the arrow
  keys, so a remote with few buttons goes a long way. Set, Set hold, Edit and Clear work from the
  remote itself; Edit shows a command's keys as tags so one can be removed and the others kept.
- Menus wrap around, scroll smoothly with the mouse wheel, and skip options that don't apply.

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

### Languages
- TV Mode is in the View menu in every language MPC-HC is translated into.
- The main words (bar buttons, list and page titles, Off, Exit, the Info labels, the key names) use
  MPC-HC's own translations. The rest of TV Mode is in English for now. Translations are welcome.

## Getting started

1. Download the installer or the portable zip from the
   [releases](https://github.com/fshometheater/mpc-hc-tv/releases) (64-bit or 32-bit).
2. The installer's **"Apply recommended TV settings"** (ticked by default) turns on TV Mode with the TV
   layout, fullscreen on open, the dark theme, the TV logo, the TV subtitle style and *Resume the last
   file on start*. It also turns on MPC-HC's *remember file position*; if a media server handles
   resume, untick the box or switch that option off afterwards.
   The installer can also set a 24-hour clock for TV Mode. The **portable zip** asks the same question on its first
   start; it keeps its settings where an installed MPC-HC does, so answering Yes may change those.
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
the madVR pages use **madVR 0.92.17 test build 210**
([download](https://madshi.net/madVRhdrMeasure210.zip),
[announcement](https://www.avsforum.com/posts/64465710/)); see the note at the top.

### Using it from a media server
In a media server app that can launch an external player, such as Emby Theater, set the external player to
`mpc-hc64.exe`; no extra arguments are needed. Plex's and Jellyfin's own apps don't launch external players by
default (third-party add-ons can). MPC-HC's web interface (port 13579, `/variables.html`) works as before, so scripts that read
`position`, `duration` and `state` keep working.

To open a file with the audio and subtitle tracks the server chose, add:

| Switch | Effect |
|---|---|
| `/audiotrack <n>` | the Nth audio track (1 = the first) |
| `/subtitletrack <n>` | the Nth subtitle track **inside the file**, in file order (subtitle files next to it are not counted) |
| `/subtitletrack off` | subtitles off |

For example `mpc-hc64.exe "movie.mkv" /fullscreen /start 0 /audiotrack 2 /subtitletrack 4`. They apply once
the file has opened, override the automatic language-based choice for that file only, and a number that
is out of range is ignored. They also work when the player is already running and receives the file.
As with choosing "Off" in the player, `off` turns MPC-HC's subtitles setting off until a track is chosen again.

### Updates
Update checks are off by default; the installer has an option, and Options > Miscellaneous changes it
later. The player compares its own version (MPC-HC TV 0.2.1) with this repository.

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

Not affiliated with MPC-HC, madVR, LAV Filters, Emby or Jellyfin. The track lists follow the look and
behaviour of Emby's and Jellyfin's players; no code, icons or fonts were taken from them.

The film behind the screenshots of the control bar, the info panel and the madVR mini view is [*Singularity*](https://studio.blender.org/films/singularity/)
by Blender Studio (director Andy Goralczyk), (CC) Blender Foundation | studio.blender.org, licensed
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The screenshots show frames of it with this
player's overlay on top; they aren't endorsed by Blender. The Blender and Singularity logos are not
covered by that licence and are not used here.
