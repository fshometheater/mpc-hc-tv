# TV Mode's translations: distrib\tv-lang\mpc-hc-tv.pot holds every English text of TV Mode, and
# mpc-hc-tv.<language>.po one file per MPC-HC language (the same codes as Lang\mpcresources.<language>.dll).
#
#   powershell -File docs\tools\tv-lang.ps1            brings every .po in line with the template: texts new in
#                                                      the template are added untranslated, texts no longer in
#                                                      it are dropped, the order follows the template
#   powershell -File docs\tools\tv-lang.ps1 -Check     only reports, per language, how many texts are translated,
#                                                      and every translation the player would ignore because its
#                                                      % conversions (%d, %s ...) differ from the English (texts
#                                                      marked "#, c-format": the player fills in a number or text)
#   powershell -File docs\tools\tv-lang.ps1 -New xx    adds an empty mpc-hc-tv.xx.po for a new language
#
# The player reads Lang\mpc-hc-tv.<language>.po next to its own language file; anything untranslated shows in
# English. Entries marked "#, fuzzy" are kept for a translator to look at but not used.

param(
    [switch]$Check,
    [string]$New
)
$ErrorActionPreference = 'Stop'
$root = Split-Path (Split-Path $PSScriptRoot)
$dir = Join-Path $root 'distrib\tv-lang'
$pot = Join-Path $dir 'mpc-hc-tv.pot'
$utf8 = New-Object Text.UTF8Encoding $false

function Read-Po([string]$path) {
    # -> ordered list of entries: @{ id; str; fuzzy; comments (translator lines "# ..."), extracted ("#. ...") }
    $entries = New-Object System.Collections.Generic.List[object]
    $cur = $null; $field = $null
    $comments = @(); $extracted = @(); $fuzzy = $false; $cformat = $false
    $flush = {
        if ($null -ne $cur) { $entries.Add($cur) }
    }
    $unq = {
        param([string]$s)
        $s = $s.Trim()
        if ($s.Length -lt 2) { return '' }
        $s = $s.Substring(1, $s.Length - 2)
        $sb = New-Object Text.StringBuilder
        for ($i = 0; $i -lt $s.Length; $i++) {
            $c = $s[$i]
            if ($c -eq '\' -and $i + 1 -lt $s.Length) {
                $i++; $n = $s[$i]
                switch -CaseSensitive ($n) { 'n' { [void]$sb.Append("`n") } 't' { [void]$sb.Append("`t") } 'r' { [void]$sb.Append("`r") } default { [void]$sb.Append($n) } }
            } else { [void]$sb.Append($c) }
        }
        return $sb.ToString()
    }
    foreach ($line in [IO.File]::ReadAllLines($path, $utf8)) {
        $t = $line.Trim()
        if ($t -eq '') { & $flush; $cur = $null; $field = $null; continue }
        if ($t.StartsWith('#,')) { if ($t -match 'fuzzy') { $fuzzy = $true }; if ($t -match 'c-format') { $cformat = $true }; continue }
        if ($t.StartsWith('#.')) { $extracted += $t.Substring(2).Trim(); continue }
        if ($t.StartsWith('#')) { if (-not $t.StartsWith('#:') -and -not $t.StartsWith('#~')) { $comments += $t }; continue }
        if ($t.StartsWith('msgid ')) {
            & $flush
            $cur = [pscustomobject]@{ id = (& $unq $t.Substring(6)); str = ''; fuzzy = $fuzzy; cformat = $cformat; comments = $comments; extracted = $extracted }
            $comments = @(); $extracted = @(); $fuzzy = $false; $cformat = $false; $field = 'id'; continue
        }
        if ($t.StartsWith('msgstr ')) { $cur.str = (& $unq $t.Substring(7)); $field = 'str'; continue }
        if ($t.StartsWith('"') -and $cur) { if ($field -eq 'id') { $cur.id += (& $unq $t) } else { $cur.str += (& $unq $t) } }
    }
    & $flush
    return $entries
}

function Quote([string]$s) {
    return '"' + $s.Replace('\', '\\').Replace('"', '\"').Replace("`n", '\n').Replace("`t", '\t').Replace("`r", '\r') + '"'
}

function Conversions([string]$s) {
    $out = @()
    foreach ($m in [regex]::Matches($s, '%(%|[-+ #0-9.*hlLI]*[A-Za-z])')) {
        if ($m.Value -ne '%%') { $out += $m.Value }
    }
    return ($out -join '|')
}

function Write-Po([string]$path, [string]$lang, $template, $old) {
    $byId = New-Object Collections.Hashtable ([StringComparer]::Ordinal) # "DISPLAY" and "Display" are two texts
    foreach ($e in $old) { if ($e.id -ne '') { $byId[$e.id] = $e } }
    $header = $old | Where-Object { $_.id -eq '' } | Select-Object -First 1
    $sb = New-Object Text.StringBuilder
    if ($header) {
        foreach ($c in $header.comments) { [void]$sb.Append("$c`r`n") }
        [void]$sb.Append("msgid `"`"`r`nmsgstr `"`"`r`n")
        foreach ($l in ($header.str -split "`n")) { if ($l -ne '') { [void]$sb.Append((Quote "$l`n") + "`r`n") } }
    } else {
        [void]$sb.Append("# MPC-HC TV: TV Mode's texts`r`n# This file is distributed under the same license as the MPC-HC package.`r`n")
        [void]$sb.Append("msgid `"`"`r`nmsgstr `"`"`r`n")
        [void]$sb.Append((Quote "Project-Id-Version: MPC-HC TV`n") + "`r`n")
        [void]$sb.Append((Quote "Language: $lang`n") + "`r`n")
        [void]$sb.Append((Quote "MIME-Version: 1.0`n") + "`r`n")
        [void]$sb.Append((Quote "Content-Type: text/plain; charset=UTF-8`n") + "`r`n")
        [void]$sb.Append((Quote "Content-Transfer-Encoding: 8bit`n") + "`r`n")
    }
    foreach ($t in $template) {
        if ($t.id -eq '') { continue }
        $e = $byId[$t.id]
        [void]$sb.Append("`r`n")
        foreach ($x in $t.extracted) { [void]$sb.Append("#. $x`r`n") }
        if ($e) { foreach ($c in $e.comments) { [void]$sb.Append("$c`r`n") } }
        $flags = @()
        if ($e -and $e.fuzzy) { $flags += 'fuzzy' }
        if ($t.cformat) { $flags += 'c-format' }
        if ($flags) { [void]$sb.Append('#, ' + ($flags -join ', ') + "`r`n") }
        [void]$sb.Append('msgid ' + (Quote $t.id) + "`r`n")
        [void]$sb.Append('msgstr ' + (Quote $(if ($e) { $e.str } else { '' })) + "`r`n")
    }
    [IO.File]::WriteAllText($path, $sb.ToString(), $utf8)
}

$template = Read-Po $pot
$ids = @($template | Where-Object { $_.id -ne '' })
if ($New) {
    if ($New -notmatch '^[A-Za-z]{2,3}(_[A-Za-z]{2})?$') { throw "language code like de or pt_BR expected: $New" }
    $path = Join-Path $dir "mpc-hc-tv.$New.po"
    if (Test-Path -LiteralPath $path) { throw "already there: $path" }
    Write-Po $path $New $template @()
    "added $path ($($ids.Count) texts)"
    return
}
$bad = 0
foreach ($f in Get-ChildItem -LiteralPath $dir -Filter 'mpc-hc-tv.*.po' | Sort-Object Name) {
    $lang = $f.Name -replace '^mpc-hc-tv\.|\.po$', ''
    $old = Read-Po $f.FullName
    $byId = New-Object Collections.Hashtable ([StringComparer]::Ordinal) # "DISPLAY" and "Display" are two texts
    foreach ($e in $old) { if ($e.id -ne '') { $byId[$e.id] = $e } }
    $done = 0
    foreach ($t in $ids) {
        $e = $byId[$t.id]
        if (-not $e -or $e.str -eq '') { continue }
        if ($t.cformat -and (Conversions $e.str) -ne (Conversions $t.id)) {
            $bad++
            "  ${lang}: % conversions differ, ignored by the player: $(Quote $t.id) -> $(Quote $e.str)"
            continue
        }
        if (-not $e.fuzzy) { $done++ }
    }
    $gone = @($old | Where-Object { $_.id -ne '' -and -not ($ids.id -ccontains $_.id) }).Count
    '{0,-6} {1,5} of {2} translated{3}' -f $lang, $done, $ids.Count, $(if ($gone) { ", $gone no longer used" } else { '' })
    if (-not $Check) { Write-Po $f.FullName $lang $template $old }
}
if ($Check -and $bad) { exit 1 }
