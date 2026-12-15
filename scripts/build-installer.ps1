[CmdletBinding()]
param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root

$buildDir = Join-Path $root 'build'
if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}
if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'CMakeCache.txt'))) {
    & cmake -S . -B build -A x64
    if ($LASTEXITCODE -ne 0) {
        throw "cmake configure failed with exit code $LASTEXITCODE"
    }
}

Write-Host "==> Building Release"
& cmake --build build --config Release
if ($LASTEXITCODE -ne 0) {
    throw "build failed with exit code $LASTEXITCODE"
}

Write-Host "==> Running unit tests"
& ctest --test-dir build -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) {
    throw "tests failed with exit code $LASTEXITCODE"
}

Write-Host "==> Staging VC runtime"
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

$setup = Join-Path $root 'dist\Glasswing-Setup.exe'
if (-not (Test-Path -LiteralPath $setup)) {
    throw 'Installer output not found.'
}
$item = Get-Item -LiteralPath $setup
Write-Host ("Installer: " + $item.FullName + " (" + [math]::Round($item.Length / 1KB) + " KB)")
