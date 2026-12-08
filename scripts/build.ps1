#requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Release",
    [ValidateSet("x64", "arm64")]
    [string]$Architecture = "x64",
    [switch]$Test,
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

$component = if ($Architecture -eq "arm64") {
    "Microsoft.VisualStudio.Component.VC.Tools.ARM64"
} else {
    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "Visual Studio Build Tools were not found. Install the 'Desktop development with C++' workload."
}

$vsPath = & $vswhere -latest -products * -requires $component -property installationPath
if (-not $vsPath) {
    throw "No Visual Studio installation with the MSVC $Architecture toolchain was found."
}

$vcvarsName = if ($Architecture -eq "arm64") {
    if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") { "vcvarsarm64.bat" } else { "vcvarsamd64_arm64.bat" }
} else {
    "vcvars64.bat"
}
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\$vcvarsName"
if (-not (Test-Path $vcvars)) {
    throw "$vcvarsName was not found at $vcvars"
}

# Import the MSVC environment into this PowerShell process.
cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
    }
}

$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if (-not $cmake) {
    $candidate = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (Test-Path $candidate) {
        $env:PATH = (Split-Path $candidate) + ";" + $env:PATH
        $cmake = Get-Command cmake
    }
}
if (-not $cmake) {
    throw "CMake was not found. Install CMake 3.25+ or the Visual Studio CMake tools."
}

$ninja = Get-Command ninja -ErrorAction SilentlyContinue
if (-not $ninja) {
    $candidate = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
    if (Test-Path (Join-Path $candidate "ninja.exe")) {
        $env:PATH = $candidate + ";" + $env:PATH
    }
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    throw "Ninja was not found. Install Ninja or the Visual Studio CMake tools."
}

$preset = $Configuration.ToLowerInvariant()
if ($Architecture -eq "arm64") {
    $preset += "-arm64"
}
$buildDir = if ($Architecture -eq "arm64") {
    Join-Path $root "build\arm64\$preset"
} else {
    Join-Path $root "build\$preset"
}
$label = if ($Architecture -eq "arm64") { "$Configuration ARM64" } else { $Configuration }

if ($Test -and $Architecture -eq "arm64" -and $env:PROCESSOR_ARCHITECTURE -ne "ARM64") {
    Write-Warning "ARM64 tests require an ARM64 host. Building only."
    $Test = $false
}

if ($Clean) {
    if (Test-Path $buildDir) {
        Remove-Item -Recurse -Force $buildDir
    }
}

Write-Host "Configuring Unforgettable ($label)..." -ForegroundColor Cyan
& cmake --preset $preset
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Building Unforgettable ($label)..." -ForegroundColor Cyan
& cmake --build --preset $preset
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    Write-Host "Running tests..." -ForegroundColor Cyan
    & ctest --preset $preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Done." -ForegroundColor Green
