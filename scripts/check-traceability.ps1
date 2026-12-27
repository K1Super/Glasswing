# Design rule traceability guard (ASCII only).
# Rule GW-ACC-01/02: every GW-* rule from the design system must map to an
# acceptance item, an existing test or gate, and non-empty evidence. The matrix
# lives in scripts/baselines/traceability-matrix.txt. The rule snapshot in
# scripts/baselines/gw-rule-ids.txt keeps the gate runnable when docs/ is not
# present (the repository deliberately ignores docs/); when the design document
# is available the snapshot is re-generated in memory and must match.
# audit:docs/* targets are treated as local evidence: when docs/ is absent the
# gate reports a notice instead of failing, so a clean checkout can still run.
# Unverified rows are allowed only with an explicit reason marker.
# Exit code 1 when coverage is not 100% or a reference cannot be resolved.

[CmdletBinding()]
param(
    [string]$Root = '',
    [string]$Matrix = '',
    [string]$RuleIds = ''
)

$ErrorActionPreference = 'Stop'

if (-not $Root) {
    $Root = Split-Path -Parent $PSScriptRoot
}
if (-not $Matrix) {
    $Matrix = Join-Path $Root 'scripts/baselines/traceability-matrix.txt'
}
if (-not $RuleIds) {
    $RuleIds = Join-Path $Root 'scripts/baselines/gw-rule-ids.txt'
}

$violations = New-Object System.Collections.Generic.List[string]

$snapshot = New-Object System.Collections.Generic.List[string]
foreach ($line in Get-Content -LiteralPath $RuleIds) {
    $trimmed = $line.Trim()
    if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
    $snapshot.Add($trimmed)
}

$docPath = Join-Path $Root 'docs/design-system/glasswing-design-system.md'
if (Test-Path -LiteralPath $docPath) {
    $docText = Get-Content -LiteralPath $docPath -Raw -Encoding UTF8
    $docIds = New-Object System.Collections.Generic.List[string]
    foreach ($match in [regex]::Matches($docText, '\[(GW-[A-Z0-9]+-\d{2}[a-z]?)\]')) {
        $docIds.Add($match.Groups[1].Value)
    }
    $docUnique = $docIds | Sort-Object -Unique
    $snapshotSorted = $snapshot | Sort-Object -Unique
    $docDiff = Compare-Object -ReferenceObject $snapshotSorted -DifferenceObject $docUnique
    if ($null -ne $docDiff) {
        foreach ($entry in $docDiff) {
            $violations.Add("rule snapshot drift: $($entry.SideIndicator) $($entry.InputObject)")
        }
    }
}

$testsText = ''
$testsRoot = Join-Path $Root 'src/tests'
if (Test-Path -LiteralPath $testsRoot) {
    Get-ChildItem -LiteralPath $testsRoot -File -Filter *.cpp | ForEach-Object {
        $testsText += (Get-Content -LiteralPath $_.FullName -Raw -Encoding UTF8) + "`n"
    }
}

$ruleSet = New-Object 'System.Collections.Generic.HashSet[string]'
foreach ($rule in $snapshot) { [void]$ruleSet.Add($rule) }
$seen = New-Object 'System.Collections.Generic.HashSet[string]'
$rowsTotal = 0
$verified = 0
$unverified = 0
$docsAuditMissing = 0

foreach ($line in Get-Content -LiteralPath $Matrix -Encoding UTF8) {
    $trimmed = $line.Trim()
    if ($trimmed -eq '' -or $trimmed.StartsWith('#')) { continue }
    $parts = $trimmed -split '\|'
    if ($parts.Count -ne 5) {
        $violations.Add("matrix row does not have 5 columns: $trimmed")
        continue
    }
    $rule = $parts[0].Trim()
    $acceptance = $parts[1].Trim()
    $references = $parts[2].Trim()
    $evidence = $parts[3].Trim()
    $status = $parts[4].Trim()
    ++$rowsTotal
    if (-not $ruleSet.Contains($rule)) {
        $violations.Add("matrix rule is not in the rule snapshot: $rule")
    }
    if (-not $seen.Add($rule)) {
        $violations.Add("duplicate matrix rule: $rule")
    }
    if ($acceptance -eq '') {
        $violations.Add("missing acceptance item: $rule")
    }
    foreach ($acc in ($acceptance -split ';')) {
        $item = $acc.Trim()
        if ($item -notmatch '^ACC-[A-Z]-\d{2}$') {
            $violations.Add("invalid acceptance item: $rule -> $item")
        }
    }
    if ($evidence -eq '') {
        $violations.Add("missing evidence: $rule")
    }
    if ($status -eq '已验证') {
        ++$verified
    } elseif ($status -eq '未验证') {
        ++$unverified
        if ($evidence -notmatch '原因:') {
            $violations.Add("unverified row must state a reason: $rule")
        }
    } else {
        $violations.Add("invalid status: $rule -> $status")
    }
    if ($references -eq '') {
        $violations.Add("missing test reference: $rule")
        continue
    }
    foreach ($token in ($references -split ';')) {
        $reference = $token.Trim()
        if ($reference -eq '') {
            $violations.Add("empty test reference: $rule")
            continue
        }
        if ($reference -match '^gate:(.+)$') {
            $path = Join-Path $Root $Matches[1]
            if (-not (Test-Path -LiteralPath $path)) {
                $violations.Add("missing gate script: $rule -> $reference")
            }
            continue
        }
        if ($reference -match '^audit:(.+)$') {
            $audit_path = $Matches[1]
            $path = Join-Path $Root $audit_path
            if (-not (Test-Path -LiteralPath $path)) {
                if ($audit_path -like 'docs/*') {
                    # 设计文档目录被 .gitignore 忽略：干净检出没有 docs 时只登记提示，
                    # 不允许让本地证据缺失阻断矩阵本身的可重复校验
                    ++$docsAuditMissing
                } else {
                    $violations.Add("missing audit target: $rule -> $reference")
                }
            }
            continue
        }
        if ($reference -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') {
            $violations.Add("invalid test reference: $rule -> $reference")
            continue
        }
        if ($testsText -notmatch ("\b" + [regex]::Escape($reference) + "\s*\(")) {
            $violations.Add("test case not found: $rule -> $reference")
        }
    }
}

foreach ($rule in $snapshot) {
    if (-not $seen.Contains($rule)) {
        $violations.Add("uncovered rule: $rule")
    }
}

$coverage = 0
if ($snapshot.Count -gt 0) {
    $coverage = [math]::Round(100.0 * $seen.Count / $snapshot.Count, 1)
}
Write-Host ("traceability: rules=" + $snapshot.Count + " rows=" + $rowsTotal +
            " verified=" + $verified + " unverified=" + $unverified +
            " docsAuditMissing=" + $docsAuditMissing +
            " coverage=" + $coverage + "%")
if ($violations.Count -gt 0) {
    foreach ($item in $violations) { Write-Host ("traceability violation: " + $item) }
    exit 1
}
if ($coverage -lt 100.0) {
    Write-Host "traceability violation: coverage below 100%"
    exit 1
}
Write-Host "traceability check: OK"
exit 0
