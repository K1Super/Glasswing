# i18n literal guard (ASCII only).
# Rule: user-visible copy must come from the single string table at
# src/base/i18n/strings.cpp. This gate counts string literals containing CJK
# characters in production sources (src/tests and the table itself are excluded).
# Developer-facing sinks are not user copy: literals inside Log::* calls and
# static_assert messages are skipped.
# Baseline file: a "total=<n>" line plus <repo-relative path>=<count> lines.
# Counts may only decrease: a new file, a higher per-file count or a higher total
# fails. Rewrite the baseline only when a migration batch lowers counts.
# Exit code 1 when a violation exists.

[CmdletBinding()]
param(
    [ValidateSet('baseline', 'check')]
    [string]$Mode = 'check',
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [string]$Baseline = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Baseline) { $Baseline = Join-Path $Root 'scripts/baselines/i18n-literal-baseline.txt' }

$srcRoot = Join-Path $Root 'src'
$tableFile = 'src/base/i18n/strings.cpp'

function Test-CjkCodePoint([int]$code) {
    return (($code -ge 0x2E80 -and $code -le 0x9FFF) -or
            ($code -ge 0xF900 -and $code -le 0xFAFF) -or
            ($code -ge 0x3000 -and $code -le 0x303F) -or
            ($code -ge 0xFF00 -and $code -le 0xFFEF))
}

# Developer-facing sinks are not user copy: a literal whose enclosing statement
# (text since the previous ';', '{' or '}') mentions Log:: or static_assert is skipped.
function Get-CjkLiteralCount([string]$text) {
    $count = 0
    $length = $text.Length
    $index = 0
    $state = 0   # 0=code 1=line comment 2=block comment 3=string literal
    $hasCjk = $false
    $literalStart = 0
    $statementEnds = [char[]]@(';', '{', '}')
    while ($index -lt $length) {
        $ch = $text[$index]
        if ($state -eq 0) {
            if ($ch -ceq '/' -and $index + 1 -lt $length -and $text[$index + 1] -ceq '/') {
                $state = 1
                $index += 2
                continue
            }
            if ($ch -ceq '/' -and $index + 1 -lt $length -and $text[$index + 1] -ceq '*') {
                $state = 2
                $index += 2
                continue
            }
            if ($ch -ceq '"') {
                $state = 3
                $hasCjk = $false
                $literalStart = $index
                $index += 1
                continue
            }
            if ($ch -ceq "'") {
                # Character literals never carry user-visible copy: skip to the
                # closing quote on the same line, tolerating escaped characters.
                $cursor = $index + 1
                while ($cursor -lt $length -and $text[$cursor] -cne "'" -and
                       $text[$cursor] -cne "`n") {
                    if ($text[$cursor] -ceq '\') { $cursor += 1 }
                    $cursor += 1
                }
                if ($cursor -lt $length -and $text[$cursor] -ceq "'") {
                    $index = $cursor + 1
                } else {
                    $index += 1
                }
                continue
            }
            $index += 1
            continue
        }
        if ($state -eq 1) {
            if ($ch -ceq "`n") { $state = 0 }
            $index += 1
            continue
        }
        if ($state -eq 2) {
            if ($ch -ceq '*' -and $index + 1 -lt $length -and $text[$index + 1] -ceq '/') {
                $state = 0
                $index += 2
                continue
            }
            $index += 1
            continue
        }
        if ($ch -ceq '\') {
            $index += 2
            continue
        }
        if ($ch -ceq '"') {
            if ($hasCjk) {
                $statementStart = $text.LastIndexOfAny($statementEnds, $literalStart)
                $prefix = $text.Substring($statementStart + 1,
                                           $literalStart - $statementStart - 1)
                if ($prefix -notmatch '(Log::|static_assert)') { $count += 1 }
            }
            $state = 0
            $index += 1
            continue
        }
        if (Test-CjkCodePoint ([int]$ch)) { $hasCjk = $true }
        $index += 1
    }
    return $count
}

$files = Get-ChildItem -LiteralPath $srcRoot -Recurse -File | Where-Object {
    $_.Extension -in '.cpp', '.h', '.hpp', '.inl'
}
$counts = @{}
foreach ($file in $files) {
    $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
    if ($rel.StartsWith('src/tests/') -or $rel -eq $tableFile) { continue }
    $text = Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8
    if ($null -eq $text) { continue }
    if ($text -notmatch '[\u2E80-\u9FFF\uF900-\uFAFF\u3000-\u303F\uFF00-\uFFEF]') { continue }
    $count = Get-CjkLiteralCount $text
    if ($count -gt 0) { $counts[$rel] = $count }
}

if ($Mode -eq 'baseline') {
    $total = 0
    foreach ($value in $counts.Values) { $total += $value }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('# i18n literal baseline: production string literals containing CJK characters.')
    $lines.Add('# Format: total=<sum> plus <repo-relative path>=<count>; counts may only decrease.')
    $lines.Add('# Rewrite with -Mode baseline only when a migration batch lowers counts.')
    $lines.Add("total=$total")
    foreach ($key in ($counts.Keys | Sort-Object)) { $lines.Add("$key=$($counts[$key])") }
    Set-Content -LiteralPath $Baseline -Value $lines -Encoding UTF8
    Write-Host ("i18n baseline written: " + $Baseline + " total=" + $total +
                " files=" + $counts.Count)
    exit 0
}

if (-not (Test-Path -LiteralPath $Baseline)) {
    Write-Error ("i18n baseline not found: " + $Baseline)
    exit 1
}

$baselineTotal = -1
$baselineCounts = @{}
foreach ($line in Get-Content -LiteralPath $Baseline) {
    $trimmed = $line.Trim()
    if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
    $parts = $trimmed -split '=', 2
    if ($parts.Count -ne 2) { continue }
    $key = $parts[0].Trim()
    $value = 0
    if (-not [int]::TryParse($parts[1].Trim(), [ref]$value)) { continue }
    if ($key -eq 'total') {
        $baselineTotal = $value
    } else {
        $baselineCounts[$key] = $value
    }
}

$baselineSum = 0
foreach ($value in $baselineCounts.Values) { $baselineSum += $value }
$violations = New-Object System.Collections.Generic.List[string]
if ($baselineTotal -ne $baselineSum) {
    $violations.Add("baseline total mismatch: total=$baselineTotal sum=$baselineSum")
}

$currentTotal = 0
foreach ($rel in $counts.Keys) {
    $currentTotal += $counts[$rel]
    if (-not $baselineCounts.ContainsKey($rel)) {
        $violations.Add("new CJK literal file: $rel=$($counts[$rel])")
        continue
    }
    if ($counts[$rel] -gt $baselineCounts[$rel]) {
        $violations.Add("CJK literals increased: $rel $($baselineCounts[$rel]) -> $($counts[$rel])")
    }
}
foreach ($rel in $baselineCounts.Keys) {
    if (-not $counts.ContainsKey($rel)) {
        $violations.Add("stale baseline entry: $rel")
    }
}
if ($baselineTotal -ge 0 -and $currentTotal -gt $baselineTotal) {
    $violations.Add("CJK literal total increased: $baselineTotal -> $currentTotal")
}

Write-Host ("i18n literals: files=" + $counts.Count + " total=" + $currentTotal +
            " baseline=" + $baselineTotal)
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("i18n violation: " + $item) }
    exit 1
}
Write-Host "i18n check: OK"
exit 0
