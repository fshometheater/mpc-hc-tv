# madVR settings map (madVR 0.92.17 test build 210)

IDs as madVR 0.92.17 test build 210 reports them ([download](https://madshi.net/madVRhdrMeasure210.zip), [announcement](https://www.avsforum.com/posts/64465710/)); the standard 0.92.17 release may differ. To list them for another build, set `MPCHC_TV_MADVR_DUMP=<file>` and open the TV madVR panel.

Found with madVR's own settings enumeration (`IMadVRSettings2`, read-only tool) plus the definition
records in `mvrSettings64.dll` (`<type\id\label\help\default\range-or-list\...>`) and the dropdown item
lists in `madHcCtrl.exe` (Delphi form data: `TComboBox | <Name> | ... | Items.Strings | a | b | ...`).
Device settings are `devices\<device id>\<folder>\<id>`; the TV panel uses the device of the display the
video window is on (EDID match). Global settings use their full path.

Dropdowns that madVR stores as a number store the item index (0 = first item) unless noted.

## devices\<id>\hdr  (madVR page "hdr")
| UI (madVR) | id | type / values |
|---|---|---|
| let madVR decide / passthrough / tone map pixel shaders / 3DLUT | hdrMode | auto, passthrough, toneMapMath, toneMap3dlut |
| send HDR metadata to the display (passthrough) | sendHdrMetadata | bool |
| display peak luminance (nits) | hdrNits | 20..10000 |
| global desaturation | bakedInDesat | 0..20 = 0%..200% step 10 (5 = "50% (recommended)") |
| highlight saturation | highlightSat | 0..9 = -4, -3, -2, -1, balanced, +1 .. +5 |
| color tweaks for fire & explosions | hdrHueShift | 0 high strength, 1 balanced, 2 disabled |
| highlight recovery | hdrHighlightRecovery | 0..5 = disabled, low, medium, high, very high, are you nuts!? |
| highlight recovery strength | hdrHighlightRecoveryStrength | 0..100000 (100) |
| contrast recovery | hdrContrastRecovery | 0..16 = disabled, Manni's L80, Soulnight's Mirror, Neo-XP's Equalizer, Fer15's old Medium, Neo-XP's 1.0 High, Log Very Low, Log Very Low - Low, Log Low, Log Low - Medium, Log Medium, Log Medium - High, Log High, Log High - Very High, Log Very High, Log Very Very Low, Log Very Very Very Low |
| shadow recovery | hdrShadowRecovery | 0..6 = disabled, low, medium, high, very high, extreme, insane |
| dynamic clipping [x] / value | applyDynamicClipping / dynamicRangeRecoveryStrength | bool / 0..100 |
| clip at 4000 nits | clip4000 | bool |
| use "Stim" lum method | useStim | bool |
| output video in HDR format | hdrOutputHdr | bool |
| no scene change if APL is within [x] / percent / nits | noSceneChange / nscPercent / nscNits | bool / int / int |
| No scene cut if M2 < / Definite cut if M1 > / M1 thres / M2 thresh | M2Low2New / M1High / M1Thresh2New / M2Thresh2New | ints |
| adjust Scene cut detection for APL differences | adjSceneCutApl | bool |
| TM curve / punch | tmCurve / tmCurvePunch | 0..6 = pluto, mars, saturn, mercury, phoebe, ganymede, luna / 0..19 = "1".."20" |
| use custom TM curves | useCustomTmCurves | bool (curves themselves: customTmCurves, edited in madVR) |
| no diff, 20% dif, 50%, 100%, 200%, 400%, 800% | dif0speed2, dif20speed2, dif50speed2, dif100speed2, dif200speed2, dif400speed2, dif800speed2 | ints |
| flicker risk multiplier | flickerRiskMul | 1.. |
| dynamic target nits [x] / value | applyTargetNitsSelection / dynamicTuning | bool / 0..500 (verified) |
| don't add peak nits | dontAddPeakNits | bool |
| avgHighlights ceiling [x] / value | disableAvgH (inverted) / avgHFactor | bool / 150..400 = 1.50x..4.00x step 0.25 |
| no compr limit | noComprLimit | int |
| FALL highlight mod | fallHighlight | 0..10 = off, 90%, 80% .. 0% |
| detail threshold | fallDetail | 0..20 = off, 1..20 |
| sky strength / max width / sky hill height min / max | skyStrength / maxSkyWidth / minSky / maxSky | ints |
| limit HSTM [x] / min / max | limitContrastRecovery / limitContrastRecoveryMin / limitContrastRecoveryMax | bool / ints |
| no brightening / no darkening | hstmNoBrighten / hstmNoDarken | bool |
| flicker protection [x] / milliseconds | flickerProtect / flickerProtectMs | bool / int |
| do shadow recovery only if at least [x] / % of pixels / below nits | dynShadowBoost / dynShadowBoostPercent / dynShadowBoostNits | bool / ints |
| custom gamut [x] / primaries | customGamut / customGamutRx, Ry, Gx, Gy, Bx, By | bool / 0..1000000 = 0..1 (DCI-P3 by default) |

### Only in the 0.92.17 release
The release (madVR09217.zip, 2018-09-29) has none of the test build's dynamic tone mapping settings above
(dynamicTuning, HSTM, custom TM curves, sky, flicker, M1 / M2, scene change, ...) and these instead; the TV
panel shows whichever the installed madVR reports. `hdrHighlightRecovery` is 0..5 in both, called
"highlight recovery strength" (none / low / medium / high / very high / are you nuts!?) in the release.

| UI (madVR) | id | type / values |
|---|---|---|
| tone mapping curve | hdrToneMapCurve | 0 clipping, 1 BT.2390 (default), 2 arve custom curve |
| custom curve peak nits / diffuse white | hdrToneMapCustomCurveNits / hdrToneMapCustomCurveDiffuseWhite | 1..10000 (200 / 100) |
| custom curve data (loaded from a file; not in the TV panel) | hdrToneMapCustomCurveData | binary |
| measure each frame's peak luminance | hdrMeasureFrameNits | bool |
| desaturation | hdrDesatControl | 0 = 0%, 1..10 = 10..100% scaled to 10,000 nits (10 = v0.92.16, default), 11..20 = scaled to static metadata, 21..30 = scaled to measured peak |
| limit gamut to ... [x] / target gamut | hdrLimitGamutBool / hdrLimitGamutStr | bool (on) / string (DCI-P3; target not in the TV panel) |
| (trade quality) store custom pixel shader results in 16bit buffer instead of 32bit | rendering\tradeQuality\customShaders16f | bool |

## devices\<id>\calibration
calibrate (text: disable calibration controls for this display | this display is already calibrated |
calibrate this display by using yCMS | calibrate this display by using an external 3dlut file),
disableGpuGammaRamps (bool), displayPrimaries (BT.709 (HD) | BT.601 (SD) | PAL | BT.2020 (UHD) | DCI-P3 |
something else | Auto), displayGammaCurve (pure power curve | BT.709/601 curve | something else),
displayGammaValue (1.80 .. 2.80 step 0.05, as text), report2020 (bool), external3dlutFile* (paths).

## devices\<id>\properties
levels (TV Levels | PC Levels | Custom | Auto; Custom uses black/white 0..48 / 200..255),
displayBitdepth (0..10, 0 = auto), 3dFormat (none | auto | side-by-side | top-and-bottom |
line alternative | column alternative), swapEyes (bool), ipControlType / ipControlAddr, pauseLensMem /
resumeLensMem (bools).

## devices\<id>\displayModes
enableDisplayModeChanger ("switch to matching display mode..."), changeDisplayModeOnPlay,
restoreDisplayMode, restoreDisplayModeOnClose, slowdown, hackD3d (bools); the mode list ("list all
display modes madVR may switch to", e.g. `1080p23, 720p50, 1366x768p59, 1080i29`, OS refresh names)
is the binary `displayModesData` - format still unknown (empty on both devices so far).

## devices\<id>\colorGamma  (color & gamma)
brightness, contrast, saturation (-100..100), hue (-180..180), enableGammaProcessing (bool), currentGammaCurve (pure power curve |
BT.709/601 curve), currentGammaValue (1.80 .. 2.80 step 0.05, as text).

## processing\deinterlacing, processing\artifactRemoval
autoActivateDeinterlacing, ifInDoubtDeinterlace (bools), contentType (auto | film | video), scanPartialFrame (bool: only look at
the frame's center). debandActive, debandLevel / debandFadeLevel (0..2 = low, medium, high), deringActive, deringFull (dark halos
too), deblockLumaActive (the "reduce compression artifacts" switch), deblockChromaActive, deblockStrength (1..14), deblockQuality
(low | med | high | veryHigh), deblockWhenFree, denoiseLumaActive (the "reduce random noise" switch), denoiseChromaActive,
denoiseStrength (1..10).

## rendering\dithering
dontDither (bool, inverted: "None"), ditheringAlgo (random | ordered | errorDifMedNoise = Error Diffusion option 1 |
errorDifLowNoise = option 2), coloredDither, dynamicDither (bools).

## scalingParent\chromaUp, lumaUp, lumaDown  (chroma upscaling, image upscaling, image downscaling)
Algorithm and variant are one text. Cubic: Mitchell-Netravali, Catmull-Rom, Bicubic50 | 60 | 75 | 100 | 125 | 150, SoftCubic50 |
60 | 70 | 80 | 100. All three also have Bilinear, Lanczos3 | 4, Spline36 | 64, Jinc3.
- chromaUp: also Nearest Neighbor, SuperXbr25 .. 150, ReconSoft | Sharp | Placebo | SharpDenoise | PlaceboDenoise, BilateralOld |
  Soft | Sharp, NGUAntiAlias | NGUSoft | NGUStandard | NGUSharp + Low | Med | High | VeryHigh. chromaAntiRinging, superChromaRes
  (bools), superChromaResStrength (1..4).
- lumaUp: also Dxva, SuperXbr, NGUAntiAlias | NGUSoft | NGUStandard | NGUSharp (their quality is separate). lumaUpAntiRinging,
  lumaUpSigmoidal (bools). For NGU (`lumaUpNgu...`) and super-xbr (`lumaUpSuperXbr...`): DoubleActivate (auto | 2.0x | 1.5x | 1.2x |
  always | supersampling), QuadActivate (auto | 4.0x | 3.0x | 2.4x | always), UpscaleAlgo, DownscaleAlgo (the scaling left after
  doubling); NGU: LumaDoubleQuality, LumaQuadQuality (auto | disabled | 2xlow .. 4xveryHigh), ChromaQuality; super-xbr:
  DoubleAlgo, QuadAlgo (25 .. 150).
- lumaDown: also Nearest Neighbor, Dxva, SSIM1D25 .. 100, SSIM2D25 .. 100. lumaDownAntiRinging, lumaDownAntiRingingSoft ("strict"),
  lumaDownLinear, ssimAB (bools), ssimABStrength (25..150 %).

madVR's window greys what an algorithm doesn't use: anti-ringing and linear light for Nearest Neighbor, Bilinear and DXVA2 (chroma
also for Bilateral, Reconstruction and NGU), anti-bloating for all but SSIM. For NGU and super-xbr, image upscaling has no
anti-ringing or sigmoidal light at all. NGU's chroma quality needs luma doubling at high or very high. For NGU Anti-Alias the
window lists the quadrupling qualities as low .. very high (stored as 2xlow .. 2xveryHigh).

NNEDI3 and NEDI are still accepted, but madVR's window doesn't offer them any more; the TV panel shows them when set.

## rendering\basicRendering, windowedTweaks, exclusiveSettings  (general settings, windowed mode, exclusive mode)
basicRendering: delayPlaybackStart2, delaySeek (needs it), enableOverlay, enableExclusive, disableAero + disableAeroCfg (while media player
is in fullscreen mode | always; also while madVR is in exclusive mode | during exclusive - windowed mode switch, not offered by the
window), useD3d11, d3d11noDelay (needs it), separateDevice, dxvaDevice (bool), cpuQueueSize (4-32, default 16), gpuQueueSize (4-24, 8).
Not in madVR's window, so not in the panel: managedUpload, uploadInRenderThread, splitNv12ViaOpenCL, autoQueueSize.

| label | windowedTweaks | exclusiveSettings |
|---|---|---|
| show seek bar / delay switch to exclusive mode by 3 seconds | - | enableSeekbar / exclusiveDelay |
| present several frames in advance (inverted) | oldWindowedPath | oldExclusivePath |
| how many video frames ... in advance (1, 2, 3, 4, 6 ... 16; default 8) | preRenderFramesWindowed | preRenderFrames |
| number of backbuffers (1-8, default 3; only when not presenting in advance) | backbufferCount | backbufferCountExcl |
| flush after intermediate render steps / last render step / copy to backbuffer / D3D presentation | flushAfterRenderSteps, flushAfterLastStep, flushAfterBackbuffer, flushAfterPresent | the same + `Excl` |

Flush values: don't flush | flush | flush & wait (sleep) | flush & wait (loop). presentThread, avoidGlitches and overshootMaxLatency (old
exclusive path only) are not in the panel.

## rendering\3dSettings, rendering\screenshots
3dSettings (bool): 3d, play2dAction + play2dEnable (enable / disable), play3dAction + play3dEnable, restore3d.
screenshots: customScreenshotZoom + screenshotZoom (string: 100, encoded, 720, 1080, 2160, 50, 200, 300, 400, 800), screenshotHqScaling +
screenshotLumaUpAlgo (NguSharp, NguStandard, NguAa, each also with `Grain`), dontScreenshotOsd, -Calibration, -Subtitles,
-ArtifactRemoval, -Enhancements, -UpRefinements, -Shaders (bool).

## config\folders, config\keys  (files & folders, keyboard shortcuts)
folders: measurementFolder (string), ignoreMeasureFiles (bool); not in the 0.92.17 release.
keys: keysOnlyIfFocused (bool) and one string per action, empty = none. The 0.92.17 release has them at `keys\`, without `config\`.
A key is written as `Ctrl+Alt+Shift+` + its name: letters, digits, F1-F24, NumPad0-9, Back, Tab, Return, Esc, Space, PageUp, PageDown, End, Home,
Left, Up, Right, Down, Insert, Delete, Pause, Break, Print, Multiply, Add, Substract (madVR's spelling), Decimal, Divide, Volume..., Media...,
Browser..., Launch... A changed shortcut works at once. Device name and type can't be read or written from outside.

## Profiles
A page in a profile group is only found below its profile: `<parent>\ProfileRoot{lumaUp+lumaDown}\Profile2{lumaUp+lumaDown}\lumaUp\...`
(several pages in one group are joined with `+`). By name it is `<parent>\<group>\<profile>\lumaUp\...`, also for a profile that isn't
in use. A group's pages are all from one parent (processing, scalingParent, rendering, devices\<id>), and a page can be in one group
only. IMadVRSettings2 creates, copies, activates and deletes them. There is no call to rename one: the name is changed in the exported
record (SettingsExport / SettingsImport; "mcfg", then folders in folders, each with its size in front, then type, id and name with their
length in bytes), and read back. A copy under a new name would lose the shortcut, the command lines and the place in the list.
A profile has `keyActivateProfile`, `activateCmdline`, `deactivateCmdline`; a group `keyToggleProfiles`, `autoselectRules`. A group can only be removed with one
profile left, whose values the pages keep. A new group has no active profile until the next file or until one is activated. The
rules are the group's value `autoselectRules`.

## rendering\smoothMotion
smoothMotionEnabled (bool), smoothMotionMode (avoidJudder | almostAlways | always =
"only if there would be motion judder without it" / "... or if the display refresh rate is an exact
multiple of the movie frame rate" / "always").

## processing\enhancements  (image enhancements)
The same sharpeners as upscaling refinement, on the picture at its own size (before upscaling), named
without "upRef": sharpenEdges (+Strength 1..40, shown /10), crispenEdges (+Strength 1..40, +LL linear
light), thinEdges (+Strength 1..80), enhanceDetail (+Strength 1..40), lumaSharpen (+Strength 10..1000,
shown /100), adaptiveSharpen (+Strength 1..100 shown /10, +Linear), sharpenAB (+Strength 1..150 %),
sharpenAR. No soften edges, grain, SuperRes or "refine once" here.

## processing\zoomControl  (zoom control)
moveSubs (bool) + moveSubsUp (bool: into the active video area, else the bottom of the screen), noSmallScaling +Value (lines:
1, 2, 3, 5, 7, 10, 15, 25, 50), detectBars; all below only work while that one is on. cropBars, cropSmallBars, reduceBigBars
+Value (percent: 5, 10, 15, 20, 25, 30, 40, 50, 75, 100 = zoom the bars away), dontCropSubs +Value (seconds: 5, 15, 45, 180,
600, 1800, 5400, 0 = forever), shiftImage + shiftImageUp (bool: top, else bottom), cleanBarsBorders / cleanImageBorders +Value
(lines: 1, 2, 3, 4, 5, 7; one list in madVR's window, so only one of the two is on), arChange +Value and quickArChangeZoom
+Value (how much of the bars the zoom removes: 0, 25, 50, 75, 100 %), quickArChange, quickArChangeDelayValue (seconds: 2, 5, 15,
45; used while quickArChangeZoom is off), reportBars +Value (seconds: 0 = after every change, 2, 5, 15, 45).
## scalingParent\upRefine  (upscaling refinement)
refineOnce, upRefSharpenEdges (+Strength 1..40, shown /10), upRefCrispenEdges (+Strength 1..40, +LL
linear light), upRefThinEdges (+Strength 1..80), upRefEnhanceDetail (+Strength 1..40),
upRefSoftenEdges (+Strength 1..3), upRefAddGrain (+Strength 1..4), upRefLumaSharpen (+Strength
10..1000, shown /100), upRefAdaptiveSharpen (+Strength 1..100 shown /10, +Linear), upRefSharpenAB
(+Strength 1..150 %), upRefSharpenAR, superRes (+Strength 1..4, +Linear, +AB / ABStrength, +AR).
