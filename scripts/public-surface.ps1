# Public surface baseline tool (ASCII only).
# Contract:
#   - Scans src/**/*.h and src/**/*.hpp.
#   - Collects declarations in public/protected sections of classes and at file scope.
#   - Normalizes whitespace; one record per line: <file>|<scope>|<declaration>
#   - -Mode baseline writes the snapshot to -Baseline (freeze).
#   - -Mode check compares current surface with -Baseline, then filters the diff
#     through -Whitelist. Whitelist lines: <MODE>|<PHASE>|<SYMBOL>
#     MODE = MISSING | EXTRA, PHASE = 0..4 (0 = already effective).
#     A diff entry is accepted only when a whitelist line matches (substring)
#     and its PHASE is <= -Phase.
#   - Exit code 1 when non-whitelisted differences exist.

[CmdletBinding()]
param(
    [ValidateSet('baseline', 'check')]
    [string]$Mode = 'check',
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [string]$Baseline = '',
    [string]$Whitelist = '',
    [string]$Snapshot = '',
    [int]$Phase = 4
)

$ErrorActionPreference = 'Stop'

if (-not $Baseline) { $Baseline = Join-Path $Root 'scripts/baselines/public-surface-baseline.txt' }
if (-not $Whitelist) { $Whitelist = Join-Path $Root 'scripts/baselines/public-surface-whitelist.txt' }
if (-not $Snapshot) { $Snapshot = Join-Path $Root 'scripts/baselines/public-surface-snapshot.txt' }

function Normalize-Decl([string]$text) {
    $value = $text -replace '\s+', ' '
    $value = $value.Trim()
    return $value
}

function Get-Surface([string]$repoRoot) {
    $records = New-Object System.Collections.Generic.List[string]
    $srcRoot = Join-Path $repoRoot 'src'
    $files = Get-ChildItem -LiteralPath $srcRoot -Recurse -File -Include '*.h', '*.hpp'
    foreach ($file in $files) {
        $rel = [System.IO.Path]::GetRelativePath($repoRoot, $file.FullName).Replace('\', '/')
        $text = Get-Content -LiteralPath $file.FullName -Raw
        if ($null -eq $text) { continue }
        $text = [regex]::Replace($text, '(?s)/\*.*?\*/', "`n")
        $text = [regex]::Replace($text, '//[^\r\n]*', '')
        $lines = $text -split "`r?`n"
        $section = 'top'
        $classDepth = -1
        $braceDepth = 0
        $nsDepth = 0
        $skipDepth = 0
        $buffer = ''
        foreach ($rawLine in $lines) {
            $line = $rawLine.Trim()
            if ($line -eq '') { continue }
            if ($line.StartsWith('#')) { continue }

            if ($skipDepth -gt 0) {
                $opens = ([regex]::Matches($line, '\{')).Count
                $closes = ([regex]::Matches($line, '\}')).Count
                $skipDepth += $opens - $closes
                continue
            }

            if ($line -match '^namespace\b' -and $line -match '\{\s*$') {
                $nsDepth++
                $braceDepth++
                continue
            }
            if ($line -match '^\}\s*;?\s*$') {
                $braceDepth--
                if ($braceDepth -lt $nsDepth) { $nsDepth = $braceDepth }
                if ($classDepth -ge 0 -and $braceDepth -lt $classDepth) {
                    $classDepth = -1
                    $section = 'top'
                }
                continue
            }
            if ($line -match '^\};') {
                $braceDepth--
                if ($classDepth -ge 0 -and $braceDepth -lt $classDepth) {
                    $classDepth = -1
                    $section = 'top'
                }
                continue
            }

            if ($classDepth -lt 0 -and $line -match '^(class|struct)\s+\w+') {
                $head = $line -replace '\s*[:{].*$', ''
                # 前置声明（class X;）只登记类型名，不进入类体：
                # 否则解析器会把后续整份头文件都当成该类私有区，漏掉全部公开声明。
                $records.Add("$rel|top|" + (Normalize-Decl $head))
                if ($line -match ';\s*$') { continue }
                $section = if ($line -match '^class') { 'private' } else { 'public' }
                $classDepth = $braceDepth + 1
                $braceDepth++
                continue
            }
            if ($classDepth -lt 0 -and $line -match '^enum\s') {
                $head = $line -replace '\s*[:{].*$', ''
                $records.Add("$rel|top|" + (Normalize-Decl $head))
            }

            $inClassBody = $classDepth -ge 0 -and $braceDepth -eq $classDepth
            if ($inClassBody -and $line -match '^(public|protected|private)\s*:') {
                $section = $matches[1]
                continue
            }

            $collect = $false
            if ($inClassBody -and ($section -eq 'public' -or $section -eq 'protected')) {
                $collect = $true
            }
            elseif ($classDepth -lt 0 -and $braceDepth -eq $nsDepth) {
                $collect = $true
            }

            $buffer = if ($buffer -eq '') { $line } else { $buffer + ' ' + $line }
            if ($buffer -match ';\s*$') {
                if ($collect) {
                    $decl = Normalize-Decl $buffer
                    if ($decl.Length -gt 3) { $records.Add("$rel|$(if ($inClassBody) { $section } else { 'top' })|$decl") }
                }
                $buffer = ''
            }
            elseif ($buffer -match '\}\s*$' -and $buffer -match '\{') {
                $signature = $buffer -replace '\{.*$', ''
                if ($collect) {
                    $decl = Normalize-Decl $signature
                    if ($decl.Length -gt 3) { $records.Add("$rel|$(if ($inClassBody) { $section } else { 'top' })|$decl") }
                }
                $buffer = ''
            }
            elseif ($buffer -match '\{\s*$') {
                $signature = $buffer -replace '\{\s*$', ''
                if ($collect) {
                    $decl = Normalize-Decl $signature
                    if ($decl.Length -gt 3) { $records.Add("$rel|$(if ($inClassBody) { $section } else { 'top' })|$decl") }
                }
                $skipDepth = 1
                $buffer = ''
            }
            elseif ($buffer.Length -gt 400) {
                $buffer = ''
            }
        }
    }
    $unique = $records | Sort-Object -Unique
    return $unique
}

$current = Get-Surface $Root

if ($Mode -eq 'baseline') {
    Set-Content -LiteralPath $Baseline -Value $current -Encoding UTF8
    Write-Host ("baseline written: " + $Baseline + " (" + $current.Count + " records)")
    exit 0
}

if (-not (Test-Path -LiteralPath $Baseline)) {
    Write-Error ("baseline not found: " + $Baseline)
    exit 1
}

$baselineSet = New-Object 'System.Collections.Generic.HashSet[string]'
foreach ($line in (Get-Content -LiteralPath $Baseline)) { [void]$baselineSet.Add($line) }
$currentSet = New-Object 'System.Collections.Generic.HashSet[string]'
foreach ($line in $current) { [void]$currentSet.Add($line) }

Set-Content -LiteralPath $Snapshot -Value $current -Encoding UTF8

$missing = New-Object System.Collections.Generic.List[string]
$extra = New-Object System.Collections.Generic.List[string]
foreach ($item in $baselineSet) { if (-not $currentSet.Contains($item)) { $missing.Add($item) } }
foreach ($item in $currentSet) { if (-not $baselineSet.Contains($item)) { $extra.Add($item) } }

$allowed = New-Object System.Collections.Generic.List[string]
if (Test-Path -LiteralPath $Whitelist) {
    foreach ($line in (Get-Content -LiteralPath $Whitelist)) {
        $trimmed = $line.Trim()
        if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
        $parts = $trimmed -split '\|', 3
        if ($parts.Count -lt 3) { continue }
        $entryMode = $parts[0].Trim()
        $entryPhase = 0
        if (-not [int]::TryParse($parts[1].Trim(), [ref]$entryPhase)) { continue }
        $entrySymbol = $parts[2].Trim()
        if ($entryPhase -le $Phase) {
            $allowed.Add($entryMode + "|" + $entrySymbol)
        }
    }
}

function Test-Allowed([string]$mode, [string]$item) {
    foreach ($entry in $allowed) {
        $pieces = $entry.Split('|', 2)
        if ($pieces[0] -ne $mode) { continue }
        $symbol = $pieces[1]
        if ($symbol.StartsWith('file:')) {
            $prefix = $symbol.Substring(5)
            if ($item.StartsWith($prefix + '|')) { return $true }
            continue
        }
        if ($item.Contains($symbol)) { return $true }
    }
    return $false
}

$violations = New-Object System.Collections.Generic.List[string]
foreach ($item in $missing) {
    if (-not (Test-Allowed 'MISSING' $item)) { $violations.Add("MISSING " + $item) }
}
foreach ($item in $extra) {
    if (-not (Test-Allowed 'EXTRA' $item)) { $violations.Add("EXTRA " + $item) }
}

Write-Host ("surface records: baseline=" + $baselineSet.Count + " current=" + $currentSet.Count + " missing=" + $missing.Count + " extra=" + $extra.Count + " phase=" + $Phase)
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("surface violation: " + $item) }
    exit 1
}
Write-Host "surface check: OK"
exit 0
