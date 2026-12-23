[CmdletBinding()]
param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root

$buildDir = Join-Path $root 'build'
$distDir = Join-Path $root 'dist'
$buildStarted = Get-Date

# Refuse to package while an instance is running (its files are locked).
$running = Get-Process -Name 'Glasswing' -ErrorAction SilentlyContinue
if ($running) {
    throw 'Glasswing is running. Exit the application before packaging.'
}

Write-Host "==> Cleaning outputs"
if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}
if (Test-Path -LiteralPath $distDir) {
    Remove-Item -LiteralPath $distDir -Recurse -Force
}
New-Item -ItemType Directory -Path $distDir | Out-Null

# Always configure: the layer gate runs at configure time and must see current sources.
Write-Host "==> Configuring"
& cmake -S . -B build -A x64
if ($LASTEXITCODE -ne 0) {
    throw "cmake configure failed with exit code $LASTEXITCODE"
}

Write-Host "==> Building Release"
& cmake --build build --config Release
if ($LASTEXITCODE -ne 0) {
    throw "build failed with exit code $LASTEXITCODE"
}

Write-Host "==> Running tests"
& ctest --test-dir build -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) {
    throw "tests failed with exit code $LASTEXITCODE"
}

Write-Host "==> Checking public surface"
& pwsh -NoProfile -File (Join-Path $root 'scripts\public-surface.ps1') -Mode check -Phase 4
if ($LASTEXITCODE -ne 0) {
    throw "public surface check failed with exit code $LASTEXITCODE"
}

Write-Host "==> Resolving version"
$cachePath = Join-Path $buildDir 'CMakeCache.txt'
$cacheText = Get-Content -LiteralPath $cachePath -Raw
if ($cacheText -notmatch '(?m)^CMAKE_PROJECT_VERSION:STATIC=(.+)$') {
    throw 'Cannot resolve the project version from CMakeCache.txt.'
}
$appVersion = $Matches[1].Trim()
if ($cacheText -notmatch '(?m)^CMAKE_GENERATOR_INSTANCE:INTERNAL=(.+)$') {
    throw 'Cannot resolve the Visual Studio instance from CMakeCache.txt.'
}
$vsInstance = $Matches[1].Trim()

function Normalize-Version([string]$value) {
    $value = $value.Trim()
    if ($value -match '^(\d+\.\d+\.\d+)\.0$') {
        return $Matches[1]
    }
    return $value
}

function Assert-ProductVersion([string]$path, [string]$expected, [string]$label) {
    $info = (Get-Item -LiteralPath $path).VersionInfo
    if ((Normalize-Version $info.FileVersion) -ne $expected) {
        throw "$label FileVersion '$($info.FileVersion)' does not match '$expected'."
    }
    if ((Normalize-Version $info.ProductVersion) -ne $expected) {
        throw "$label ProductVersion '$($info.ProductVersion)' does not match '$expected'."
    }
}

Write-Host "==> Verifying executable version"
$exePath = Join-Path $buildDir 'Release\Glasswing.exe'
if (-not (Test-Path -LiteralPath $exePath)) {
    throw 'Glasswing.exe not found after build.'
}
Assert-ProductVersion $exePath $appVersion 'Glasswing.exe'

Write-Host "==> Staging VC runtime"
$redistRoot = Join-Path $vsInstance 'VC\Redist\MSVC'
$crtDir = Get-ChildItem -LiteralPath $redistRoot -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending |
    ForEach-Object {
        Get-ChildItem -LiteralPath (Join-Path $_.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue
    } |
    Select-Object -First 1
if (-not $crtDir) {
    throw "VC runtime redistributables not found under $redistRoot."
}
$releaseDir = Join-Path $buildDir 'Release'
foreach ($dll in @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')) {
    $source = Join-Path $crtDir.FullName $dll
    if (-not (Test-Path -LiteralPath $source)) {
        throw "VC runtime $dll not found in $($crtDir.FullName)."
    }
    Copy-Item -LiteralPath $source -Destination (Join-Path $releaseDir $dll) -Force
}

$isccCandidates = @(
    $env:ISCC,
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno\ISCC.exe'),
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 7\ISCC.exe'),
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
    'C:\Program Files\Inno Setup 7\ISCC.exe',
    'C:\Program Files (x86)\Inno Setup 7\ISCC.exe',
    'C:\Program Files\Inno Setup 6\ISCC.exe',
    'C:\Program Files (x86)\Inno Setup 6\ISCC.exe'
)
$iscc = $isccCandidates | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $iscc) {
    throw 'Inno Setup compiler (ISCC.exe) not found. Install Inno Setup or set the ISCC environment variable.'
}

Write-Host "==> Compiling installer"
& $iscc "/DAppVersion=$appVersion" (Join-Path $root 'installer\Glasswing.iss')
if ($LASTEXITCODE -ne 0) {
    throw "ISCC failed with exit code $LASTEXITCODE"
}

$setup = Join-Path $distDir 'Glasswing-Setup.exe'
if (-not (Test-Path -LiteralPath $setup)) {
    throw 'Installer output not found.'
}
Write-Host "==> Verifying installer"
Assert-ProductVersion $setup $appVersion 'Glasswing-Setup.exe'
$setupItem = Get-Item -LiteralPath $setup
if ($setupItem.LastWriteTime -lt $buildStarted) {
    throw 'Installer timestamp is older than this build; stale artifact.'
}
$hash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash
$hashFile = Join-Path $distDir 'SHA256.txt'
Set-Content -LiteralPath $hashFile -Value ("$hash  Glasswing-Setup.exe") -Encoding ASCII

Write-Host ("Installer: " + $setupItem.FullName + " (" + [math]::Round($setupItem.Length / 1KB) + " KB)")
Write-Host ("Version: " + $appVersion)
Write-Host ("SHA256: " + $hash)
