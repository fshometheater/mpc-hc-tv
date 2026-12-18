# Draws this build's program icon from the logo's TV emblem (see make-tv-logo.ps1): a filled screen in the
# logo's accent gradient, a light play triangle, the stand underneath. Run from anywhere:
#   powershell -File docs\tools\make-tv-icon.ps1
# Writes:
#   src\mpc-hc\res\icon-tv.ico                 program icon (exe, windows, taskbar, setup.exe), 16 to 256 px;
#                                              every size is drawn on its own pixel grid so small ones stay sharp
#   distrib\WizardSmallImageFile-TV*.bmp       installer's top-right corner (55 x 58 at 100, 150 and 200 %)

Add-Type -AssemblyName System.Drawing
$root = Split-Path (Split-Path $PSScriptRoot)

# The logo's colours (make-tv-logo.ps1)
$accent  = [Drawing.Color]::FromArgb(255, 0, 115, 154)
$accent2 = [Drawing.Color]::FromArgb(255, 0, 134, 180)
$light   = [Drawing.Color]::FromArgb(255, 236, 240, 248)

function New-RoundRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath
    $r = [Math]::Min($r, [Math]::Min($w, $h) / 2)
    if ($r -lt 0.5) { $p.AddRectangle((New-Object Drawing.RectangleF $x, $y, $w, $h)); return $p }
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

# The emblem in an s x s square at (ox, oy). Designed on a 256 grid; edges are rounded to whole pixels.
function Draw-Emblem([Drawing.Graphics]$g, [int]$s, [float]$ox = 0, [float]$oy = 0) {
    $k = $s / 256.0
    function Px([double]$v) { [Math]::Round($v * $k) }
    # screen 16..240 x 32..192, stand 88..168 x 208..224 (the group is centred vertically)
    $sx = Px 16; $sy = Px 32; $sw = (Px 240) - $sx; $sh = (Px 192) - $sy
    $tx = Px 88; $ty = [Math]::Max((Px 208), $sy + $sh + 1); $tw = (Px 168) - $tx
    $th = [Math]::Max(1, (Px 224) - (Px 208))
    if ($ty + $th -gt $s) { $ty = $s - $th }
    $grad = New-Object Drawing.Drawing2D.LinearGradientBrush(
        (New-Object Drawing.PointF(($ox + $sx), ($oy + $sy))),
        (New-Object Drawing.PointF(($ox + $sx + $sw), ($oy + $ty + $th))), $accent2, $accent)
    $screen = New-RoundRect ($ox + $sx) ($oy + $sy) $sw $sh ([Math]::Max(1.0, 30 * $k))
    $g.FillPath($grad, $screen)
    $stand = New-RoundRect ($ox + $tx) ($oy + $ty) $tw $th ($th / 2)
    $g.FillPath($grad, $stand)
    # play triangle, optically centred in the screen (its centroid a little left of the middle)
    $cx = $ox + $sx + $sw / 2 + 4 * $k; $cy = $oy + $sy + $sh / 2
    $hw = 30 * $k; $hh = 36 * $k
    $left = $cx - $hw; $right = $cx + $hw; $top = $cy - $hh; $bottom = $cy + $hh
    if ($s -le 48) {
        # small sizes: the upright edge and the tips on whole pixels, so the triangle stays crisp
        # (and at least half the screen's height, or a 16 px triangle is a few grey pixels)
        $triH = [Math]::Max([Math]::Round(2 * $hh), [Math]::Round($sh * 0.5))
        $triW = [Math]::Max(3, [Math]::Round($triH * 0.85))
        $top = [Math]::Round($cy - $triH / 2); $bottom = $top + $triH
        $left = [Math]::Round($cx - $triW / 2); $right = $left + $triW
        $cy = ($top + $bottom) / 2
    }
    $tri = New-Object Drawing.Drawing2D.GraphicsPath
    $tri.AddPolygon([Drawing.PointF[]]@(
        (New-Object Drawing.PointF($left, $top)),
        (New-Object Drawing.PointF($right, $cy)),
        (New-Object Drawing.PointF($left, $bottom))))
    $g.FillPath((New-Object Drawing.SolidBrush $light), $tri)
    $grad.Dispose(); $screen.Dispose(); $stand.Dispose(); $tri.Dispose()
}

function New-IconBitmap([int]$s) {
    $bm = New-Object Drawing.Bitmap $s, $s, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bm)
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([Drawing.Color]::Transparent)
    Draw-Emblem $g $s
    $g.Dispose()
    return $bm
}

# 32-bit DIB icon entry (straight alpha, plus the AND mask older code still reads)
function Get-DibBytes([Drawing.Bitmap]$bm) {
    $s = $bm.Width
    $ms = New-Object IO.MemoryStream
    $w = New-Object IO.BinaryWriter $ms
    $w.Write([int]40); $w.Write([int]$s); $w.Write([int]($s * 2)); $w.Write([int16]1); $w.Write([int16]32)
    $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0); $w.Write([int]0)
    for ($y = $s - 1; $y -ge 0; $y--) {
        for ($x = 0; $x -lt $s; $x++) {
            $c = $bm.GetPixel($x, $y)
            $w.Write([byte]$c.B); $w.Write([byte]$c.G); $w.Write([byte]$c.R); $w.Write([byte]$c.A)
        }
    }
    $rowBytes = [int]([Math]::Ceiling($s / 32.0) * 4)
    for ($y = $s - 1; $y -ge 0; $y--) {
        $row = New-Object byte[] $rowBytes
        for ($x = 0; $x -lt $s; $x++) {
            if ($bm.GetPixel($x, $y).A -eq 0) { $row[$x -shr 3] = $row[$x -shr 3] -bor (0x80 -shr ($x -band 7)) }
        }
        $w.Write($row)
    }
    $w.Flush()
    return $ms.ToArray()
}

# Icon file: small sizes as DIBs, 256 as PNG (as Windows' own icons do)
$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$images = foreach ($s in $sizes) {
    $bm = New-IconBitmap $s
    if ($s -ge 256) {
        $ms = New-Object IO.MemoryStream
        $bm.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
        , $ms.ToArray()
    } else {
        , (Get-DibBytes $bm)
    }
    $bm.Dispose()
}
$out = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter $out
$w.Write([int16]0); $w.Write([int16]1); $w.Write([int16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $b = [byte]($s -band 0xFF)   # 256 is written as 0
    $w.Write($b); $w.Write($b); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([int16]1); $w.Write([int16]32); $w.Write([int]$images[$i].Length); $w.Write([int]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $w.Write([byte[]]$img) }
$w.Flush()
$ico = Join-Path $root 'src\mpc-hc\res\icon-tv.ico'
[IO.File]::WriteAllBytes($ico, $out.ToArray())
"saved $ico"

# Installer corner: the icon on white (the wizard's header strip is white), drawn at the target size
foreach ($scale in 100, 150, 200) {
    $k = $scale / 100.0
    $suffix = $(if ($scale -eq 100) { '' } else { "-$scale" })
    $cw = [int][Math]::Round(55 * $k); $ch = [int][Math]::Round(58 * $k)
    $bm = New-Object Drawing.Bitmap $cw, $ch, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($bm)
    $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([Drawing.Color]::White)
    $s = [int][Math]::Round(48 * $k)
    Draw-Emblem $g $s ([Math]::Floor(($cw - $s) / 2)) ([Math]::Floor(($ch - $s) / 2))
    $g.Dispose()
    $dst = Join-Path $root "distrib\WizardSmallImageFile-TV$suffix.bmp"
    $bm.Save($dst, [Drawing.Imaging.ImageFormat]::Bmp); $bm.Dispose()
    "saved $dst"
}
