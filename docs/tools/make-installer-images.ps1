# Builds the installer's MPC-HC TV pictures from the README logo (docs/screenshots/logo-dark.png):
#   distrib\WizardImageFile-TV*.bmp       side panel of the first and last pages (164 x 314 at 100 %)
#   distrib\WizardSmallImageFile-TV*.bmp  top-right corner of the other pages (55 x 58 at 100 %)
# at 100, 150 and 200 % so they stay sharp on high-DPI screens. Run from the repository root:
#   powershell -File docs\tools\make-installer-images.ps1
# mpc-hc_setup.iss uses them unless it is built with /DNO_TV_BRANDING (then MPC-HC's own pictures).

Add-Type -AssemblyName System.Drawing
$root = Split-Path (Split-Path $PSScriptRoot)
$logo = [Drawing.Image]::FromFile((Join-Path $root 'docs\screenshots\logo-dark.png'))   # 874 x 232
$bg = [Drawing.Color]::FromArgb(22, 24, 29)   # the TV overlay's panel colour (Charcoal)

# Parts of the logo (x ranges measured on logo-dark.png): the TV icon, the "MPC-HC" text, the TV pill
$icon = New-Object Drawing.Rectangle 18, 18, 232, 200
$text = New-Object Drawing.Rectangle 296, 62, 404, 110
$pill = New-Object Drawing.Rectangle 722, 68, 134, 92

function New-Canvas([int]$w, [int]$h, [Drawing.Color]$fill) {
    $bm = New-Object Drawing.Bitmap $w, $h, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($bm); $g.Clear($fill)
    $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'; $g.SmoothingMode = 'AntiAlias'
    return @($bm, $g)
}
function Put($g, [Drawing.Rectangle]$src, [double]$cx, [double]$top, [double]$width) {
    $h = $src.Height * $width / $src.Width
    $left = [float]($cx - $width / 2)
    $dest = New-Object Drawing.RectangleF $left, ([float]$top), ([float]$width), ([float]$h)
    $g.DrawImage($logo, $dest, [Drawing.RectangleF]$src, [Drawing.GraphicsUnit]::Pixel)
    return $top + $h
}

foreach ($scale in 100, 150, 200) {
    $k = $scale / 100.0
    $suffix = $(if ($scale -eq 100) { '' } else { "-$scale" })
    # Side panel: icon, "MPC-HC", TV pill, stacked and centred in the upper part
    $w = [int][Math]::Round(164 * $k); $h = [int][Math]::Round(314 * $k)
    $c = New-Canvas $w $h $bg; $bm = $c[0]; $g = $c[1]
    $y = Put $g $icon ($w / 2) (64 * $k) (104 * $k)
    $y = Put $g $text ($w / 2) ($y + 26 * $k) (124 * $k)
    $null = Put $g $pill ($w / 2) ($y + 14 * $k) (50 * $k)
    $g.Dispose(); $bm.Save((Join-Path $root "distrib\WizardImageFile-TV$suffix.bmp"), [Drawing.Imaging.ImageFormat]::Bmp); $bm.Dispose()
    # Corner image: the TV icon on white (the wizard's header strip is white, like MPC-HC's own image)
    $w = [int][Math]::Round(55 * $k); $h = [int][Math]::Round(58 * $k)
    $c = New-Canvas $w $h ([Drawing.Color]::White); $bm = $c[0]; $g = $c[1]
    $null = Put $g $icon ($w / 2) (8 * $k) (46 * $k)
    $g.Dispose(); $bm.Save((Join-Path $root "distrib\WizardSmallImageFile-TV$suffix.bmp"), [Drawing.Imaging.ImageFormat]::Bmp); $bm.Dispose()
}
$logo.Dispose()
Get-ChildItem (Join-Path $root 'distrib') -Filter 'Wizard*-TV*.bmp' | ForEach-Object { $_.Name }
