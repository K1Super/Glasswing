# Layout metrics guard (ASCII only).
# Rule: layout constexprs (kWidth/kHeight/kRadius/kGap/kPad/...) may only be
# declared under src/ui/core/metrics. Legacy files are listed one per line in
# scripts/baselines/metrics-whitelist.txt and must be removed as they migrate.
# Also rejects a second "namespace metric" declaration outside the metrics home.
# Exit code 1 when a violation exists.

[CmdletBinding()]
param(
    [string]$Root = (Split-Path -Parent $PSScriptRoot),
    [string]$Whitelist = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Whitelist) { $Whitelist = Join-Path $Root 'scripts/baselines/metrics-whitelist.txt' }

$uiRoot = Join-Path $Root 'src/ui'
$metricsHome = 'src/ui/core/metrics/'
$layoutPattern = 'constexpr\s+(?:float|int|double)\s+(k\w*(?:Width|Height|Radius|Gap|Pad|Margin|Inset|Size|Offset|Dip|Px|Top|Left|Bottom|Right|Center|Brand|Indicator|Bounce|Line|Cell|Icon))'
$namespacePattern = 'namespace\s+(?:gw::)?metric\b'

$allowed = New-Object 'System.Collections.Generic.HashSet[string]'
if (Test-Path -LiteralPath $Whitelist) {
    foreach ($line in Get-Content -LiteralPath $Whitelist) {
        $trimmed = $line.Trim()
        if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
        [void]$allowed.Add($trimmed.Replace('\', '/'))
    }
}

$violations = New-Object System.Collections.Generic.List[string]
$files = Get-ChildItem -LiteralPath $uiRoot -Recurse -File | Where-Object {
    $_.Extension -in '.h', '.hpp', '.cpp'
}
foreach ($file in $files) {
    $rel = [System.IO.Path]::GetRelativePath($Root, $file.FullName).Replace('\', '/')
    $inMetrics = $rel.StartsWith($metricsHome)
    $whitelisted = $allowed.Contains($rel)
    $lines = Get-Content -LiteralPath $file.FullName
    for ($index = 0; $index -lt $lines.Count; ++$index) {
        $line = $lines[$index]
        if ($line -match $layoutPattern) {
            if (-not $inMetrics -and -not $whitelisted) {
                $violations.Add("layout metric outside metrics home: ${rel}:$($index + 1): $($Matches[1])")
            }
        }
        if ($line -match $namespacePattern -and -not $inMetrics) {
            $violations.Add("duplicate metric namespace: ${rel}:$($index + 1)")
        }
    }
}

Write-Host ("metrics check: whitelisted files=" + $allowed.Count + " scanned=" + $files.Count)
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("metrics violation: " + $item) }
    exit 1
}
Write-Host "metrics check: OK"
exit 0
