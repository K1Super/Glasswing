# Design token guard (ASCII only).
# Covers three token rules from the design system:
#   1. Literal scan: renderers must not build colors with D2D1::ColorF literals.
#      The token home (src/ui/core/theme) is exempt; other files are listed with
#      their allowed count in scripts/baselines/token-literal-whitelist.txt and
#      that count may only decrease.
#   2. Registry coverage: every VISIT(field) entry in the ThemeTokens field
#      registry must be referenced by the theme mapping/resolver source, and no
#      field may be registered twice.
#   3. Orphan view fields: every field of Palette/IslandPalette must be read by
#      at least one source file outside the token home.
#   4. Private durations: island/dock timer headers and the signal header must
#      alias the motion role table instead of defining numeric durations.
# -Mode baseline rewrites the literal whitelist; check mode is the default.
# Exit code 1 when a violation exists.

[CmdletBinding()]
param(
    [ValidateSet('baseline', 'check')]
    [string]$Mode = 'check',
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [string]$Whitelist = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Whitelist) {
    $Whitelist = Join-Path $Root 'scripts/baselines/token-literal-whitelist.txt'
}

$srcRoot = Join-Path $Root 'src'
$uiRoot = Join-Path $srcRoot 'ui'
$themeDir = Join-Path $uiRoot 'core/theme'
$themeHeader = Join-Path $themeDir 'theme.h'
$themeSource = Join-Path $themeDir 'theme.cpp'
$violations = New-Object System.Collections.Generic.List[string]

# 1. Literal scan: D2D1::ColorF counts per file.
$literalCounts = @{}
$files = Get-ChildItem -LiteralPath $uiRoot -Recurse -File | Where-Object {
    $_.Extension -in '.cpp', '.h', '.hpp', '.inl'
}
foreach ($file in $files) {
    $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
    if ($rel.StartsWith('src/ui/core/theme/')) { continue }
    $text = Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8
    if ($null -eq $text) { continue }
    $count = ([regex]::Matches($text, 'D2D1::ColorF')).Count
    if ($count -gt 0) { $literalCounts[$rel] = $count }
}

if ($Mode -eq 'baseline') {
    $total = 0
    foreach ($value in $literalCounts.Values) { $total += $value }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('# Token literal whitelist: D2D1::ColorF occurrences per file.')
    $lines.Add('# Format: total=<sum> plus <repo-relative path>=<count>; counts may only decrease.')
    $lines.Add('# Renderers must consume ThemeTokens instead of building literals.')
    $lines.Add("total=$total")
    foreach ($key in ($literalCounts.Keys | Sort-Object)) {
        $lines.Add("$key=$($literalCounts[$key])")
    }
    Set-Content -LiteralPath $Whitelist -Value $lines -Encoding UTF8
    Write-Host ("token baseline written: " + $Whitelist + " total=" + $total +
                " files=" + $literalCounts.Count)
    exit 0
}

$allowedTotal = -1
$allowedCounts = @{}
if (-not (Test-Path -LiteralPath $Whitelist)) {
    Write-Error ("token literal whitelist not found: " + $Whitelist)
    exit 1
}
foreach ($line in Get-Content -LiteralPath $Whitelist) {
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
        $allowedCounts[$key] = $value
    }
}

$allowedSum = 0
foreach ($value in $allowedCounts.Values) { $allowedSum += $value }
if ($allowedTotal -ne $allowedSum) {
    $violations.Add("token whitelist total mismatch: total=$allowedTotal sum=$allowedSum")
}

$currentTotal = 0
foreach ($rel in $literalCounts.Keys) {
    $currentTotal += $literalCounts[$rel]
    if (-not $allowedCounts.ContainsKey($rel)) {
        $violations.Add("color literal outside token home: $rel=$($literalCounts[$rel])")
        continue
    }
    if ($literalCounts[$rel] -gt $allowedCounts[$rel]) {
        $violations.Add("color literals increased: $rel $($allowedCounts[$rel]) -> $($literalCounts[$rel])")
    }
}
foreach ($rel in $allowedCounts.Keys) {
    if (-not $literalCounts.ContainsKey($rel)) {
        $violations.Add("stale token whitelist entry: $rel")
    }
}
if ($allowedTotal -ge 0 -and $currentTotal -gt $allowedTotal) {
    $violations.Add("color literal total increased: $allowedTotal -> $currentTotal")
}

# 2. Registry coverage: VISIT fields must be unique and consumed by the mapper.
$headerText = Get-Content -LiteralPath $themeHeader -Raw -Encoding UTF8
$fields = New-Object System.Collections.Generic.List[string]
foreach ($match in [regex]::Matches($headerText, 'VISIT\(([A-Za-z_][A-Za-z0-9_.]*)\)')) {
    $fields.Add($match.Groups[1].Value)
}
if ($fields.Count -eq 0) {
    $violations.Add("token registry is empty: no VISIT(field) entry found")
}
$seen = @{}
foreach ($field in $fields) {
    if ($seen.ContainsKey($field)) {
        $violations.Add("duplicate token registry field: $field")
    }
    $seen[$field] = $true
}
$sourceText = Get-Content -LiteralPath $themeSource -Raw -Encoding UTF8
foreach ($field in $fields) {
    $leaf = ($field -split '\.')[-1]
    if ($sourceText -notmatch ("\b" + [regex]::Escape($leaf) + "\b")) {
        $violations.Add("orphan token field (never mapped): $field")
    }
}

# 3. Orphan view fields: Palette/IslandPalette members must be read outside the token home.
$viewText = ''
$sourceFiles = Get-ChildItem -LiteralPath $srcRoot -Recurse -File | Where-Object {
    $_.Extension -in '.cpp', '.h' -and
    $_.FullName -notmatch '\\tests\\' -and
    $_.FullName -notmatch '\\ui\\core\\theme\\'
}
foreach ($file in $sourceFiles) {
    $viewText += (Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8) + "`n"
}
foreach ($structName in @('Palette', 'IslandPalette')) {
    $match = [regex]::Match($headerText, ('struct ' + $structName + ' \{(?s)(.*?)\n\};'))
    if (-not $match.Success) {
        $violations.Add("token view struct not found: $structName")
        continue
    }
    foreach ($line in ($match.Groups[1].Value -split "`n")) {
        $member = [regex]::Match($line,
            '^\s*(?:D2D1_COLOR_F|float|ChipTokens)\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:\{|=|;)')
        if (-not $member.Success) { continue }
        $name = $member.Groups[1].Value
        if ($viewText -notmatch ("\b" + [regex]::Escape($name) + "\b")) {
            $violations.Add("orphan view field (never read): $structName.$name")
        }
    }
}

# 4. Private duration literals: module timer headers must alias the role table.
$moduleHeaders = @(
    'src/ui/island/island_timers.h',
    'src/ui/taskbar/dock/dock_timers.h',
    'src/ui/island/island_signal.h'
)
foreach ($rel in $moduleHeaders) {
    $path = Join-Path $Root $rel
    if (-not (Test-Path -LiteralPath $path)) { continue }
    foreach ($line in Get-Content -LiteralPath $path) {
        if ($line -match '^\s*(?:inline\s+)?constexpr\s+float\s+k\w+(?:Seconds|Duration|Delay)\s*=\s*[0-9]') {
            $violations.Add("private duration literal: ${rel}: $($line.Trim())")
        }
    }
}

Write-Host ("tokens: theme fields=" + $fields.Count + " color literals=" + $currentTotal +
            " allowed=" + $allowedTotal)
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("token violation: " + $item) }
    exit 1
}
Write-Host "token check: OK"
exit 0
