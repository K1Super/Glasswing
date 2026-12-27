# Hot-path allocation guard (ASCII only).
# Rule GW-PERF-03: render paths must not add per-frame heap allocation points.
# The scan covers render/composition sources plus island, dock, preview and
# overlay draw sources. Every explicit heap allocation point (new, make_unique,
# make_shared) is counted per file; scripts/baselines/allocation-allowlist.txt
# records the current counts and may only decrease. A new allocation point or a
# new hot-path file with allocations fails the gate.
# -Mode baseline rewrites the allowlist; check mode is the default.
# Exit code 1 when a violation exists.

[CmdletBinding()]
param(
    [ValidateSet('baseline', 'check')]
    [string]$Mode = 'check',
    [string]$Root = '',
    [string]$Allowlist = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Root) {
    $Root = Split-Path -Parent $PSScriptRoot
}
if (-not $Allowlist) {
    $Allowlist = Join-Path $Root 'scripts/baselines/allocation-allowlist.txt'
}

$hotFiles = New-Object System.Collections.Generic.List[string]
$hotDirs = @(
    'src/ui/core/render',
    'src/ui/core/composition'
)
foreach ($dir in $hotDirs) {
    $path = Join-Path $Root $dir
    if (-not (Test-Path -LiteralPath $path)) { continue }
    Get-ChildItem -LiteralPath $path -File -Filter *.cpp | ForEach-Object {
        $hotFiles.Add($_.FullName)
    }
}
$hotPatterns = @(
    @('src/ui/island', '*renderer*.cpp'),
    @('src/ui/island', '*marquee*.cpp'),
    @('src/ui/taskbar/dock', '*renderer*.cpp'),
    @('src/ui/taskbar/preview', '*draw*.cpp'),
    @('src/ui/overlay', 'menu_window.cpp'),
    @('src/ui/overlay', 'tooltip_window.cpp')
)
foreach ($entry in $hotPatterns) {
    $path = Join-Path $Root $entry[0]
    if (-not (Test-Path -LiteralPath $path)) { continue }
    Get-ChildItem -LiteralPath $path -File -Filter $entry[1] | ForEach-Object {
        $hotFiles.Add($_.FullName)
    }
}

$pattern = '(?<![\w.])new\s+[A-Za-z_:]|std::make_unique\s*<|std::make_shared\s*<'
$counts = @{}
foreach ($file in $hotFiles) {
    $rel = [System.IO.Path]::GetRelativePath($Root, $file).Replace('\', '/')
    $text = Get-Content -LiteralPath $file -Raw -Encoding UTF8
    if ($null -eq $text) { continue }
    $count = ([regex]::Matches($text, $pattern)).Count
    if ($count -gt 0) {
        $counts[$rel] = $count
    }
}

if ($Mode -eq 'baseline') {
    $total = 0
    foreach ($value in $counts.Values) { $total += $value }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('# Hot-path allocation allowlist: new/make_unique/make_shared per file.')
    $lines.Add('# Format: total=<sum> plus <repo-relative path>=<count>; counts may only decrease.')
    $lines.Add('# Adding a render-path allocation point requires an architecture review.')
    $lines.Add("total=$total")
    foreach ($key in ($counts.Keys | Sort-Object)) {
        $lines.Add("$key=$($counts[$key])")
    }
    Set-Content -LiteralPath $Allowlist -Value $lines -Encoding UTF8
    Write-Host ("allocation baseline written: " + $Allowlist + " total=" + $total +
                " files=" + $counts.Count)
    exit 0
}

$violations = New-Object System.Collections.Generic.List[string]
if (-not (Test-Path -LiteralPath $Allowlist)) {
    Write-Error ("allocation allowlist not found: " + $Allowlist)
    exit 1
}
$allowedTotal = -1
$allowed = @{}
foreach ($line in Get-Content -LiteralPath $Allowlist) {
    $trimmed = $line.Trim()
    if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
    $parts = $trimmed -split '=', 2
    if ($parts.Count -ne 2) { continue }
    $key = $parts[0].Trim()
    $value = 0
    if (-not [int]::TryParse($parts[1].Trim(), [ref]$value)) { continue }
    if ($key -eq 'total') {
        $allowedTotal = $value
    } else {
        $allowed[$key] = $value
    }
}

$allowedSum = 0
foreach ($value in $allowed.Values) { $allowedSum += $value }
if ($allowedTotal -ne $allowedSum) {
    $violations.Add("allocation allowlist total mismatch: total=$allowedTotal sum=$allowedSum")
}

$currentTotal = 0
foreach ($rel in $counts.Keys) {
    $currentTotal += $counts[$rel]
    if (-not $allowed.ContainsKey($rel)) {
        $violations.Add("allocation point outside allowlist: $rel=$($counts[$rel])")
        continue
    }
    if ($counts[$rel] -gt $allowed[$rel]) {
        $violations.Add("allocation points increased: $rel $($allowed[$rel]) -> $($counts[$rel])")
    }
}
foreach ($rel in $allowed.Keys) {
    if (-not $counts.ContainsKey($rel)) {
        $violations.Add("stale allocation allowlist entry: $rel")
    }
}
if ($allowedTotal -ge 0 -and $currentTotal -gt $allowedTotal) {
    $violations.Add("allocation total increased: $allowedTotal -> $currentTotal")
}

Write-Host ("allocations: hot files=" + $hotFiles.Count + " points=" + $currentTotal +
            " allowed=" + $allowedTotal)
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("allocation violation: " + $item) }
    exit 1
}
Write-Host "allocation check: OK"
exit 0
