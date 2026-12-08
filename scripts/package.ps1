#requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Release",
    [ValidateSet("x64", "arm64")]
    [string]$Architecture = "x64",
    [switch]$SkipBuild,
    [switch]$Installer,
    [switch]$Sign,
    [switch]$Test,
    [string]$CertificateThumbprint = $env:UNFORGETTABLE_CERT_THUMBPRINT
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

function Find-SignTool {
    $kits = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\bin"
    if (-not (Test-Path $kits)) {
        return $null
    }
    $tools = Get-ChildItem $kits -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
        Sort-Object FullName -Descending
    if ($tools.Count -gt 0) {
        return $tools[0].FullName
    }
    return $null
}

function Find-InnoCompiler {
    $command = Get-Command iscc -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }
    $candidates = @(
        (Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6\ISCC.exe"),
        (Join-Path $env:ProgramFiles "Inno Setup 6\ISCC.exe"),
        (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe")
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) {
            return $candidate
        }
    }
    return $null
}

$cmakeText = Get-Content (Join-Path $root "CMakeLists.txt") -Raw
if ($cmakeText -notmatch 'project\s*\(\s*Unforgettable\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
    throw "The project version could not be read from CMakeLists.txt."
}
$version = $matches[1]

$preset = $Configuration.ToLowerInvariant()
if ($Architecture -eq "arm64") {
    $preset += "-arm64"
}
$buildDir = if ($Architecture -eq "arm64") {
    Join-Path $root "build\arm64\$preset"
} else {
    Join-Path $root "build\$preset"
}
$exe = Join-Path $buildDir "bin\Unforgettable.exe"

if (-not $SkipBuild) {
    $buildArguments = @(
        "-ExecutionPolicy", "Bypass",
        "-File", (Join-Path $root "scripts\build.ps1"),
        "-Configuration", $Configuration,
        "-Architecture", $Architecture
    )
    if ($Test) {
        $buildArguments += "-Test"
    }
    & powershell @buildArguments
    if ($LASTEXITCODE -ne 0) {
        throw "The build failed with exit code $LASTEXITCODE."
    }
}

if (-not (Test-Path $exe)) {
    throw "The application executable was not found at $exe. Build it first or omit -SkipBuild."
}

$distRoot = Join-Path $root "dist"
$packageName = "Unforgettable-$version-win-$Architecture"
$stage = Join-Path $distRoot $packageName
$portableZip = Join-Path $distRoot "$packageName-portable.zip"

if (Test-Path $stage) {
    Remove-Item $stage -Recurse -Force
}
New-Item $stage -ItemType Directory -Force | Out-Null

Copy-Item $exe (Join-Path $stage "Unforgettable.exe")
Copy-Item (Join-Path $root "README.md") $stage
Copy-Item (Join-Path $root "LICENSE") $stage
Copy-Item (Join-Path $root "THIRD_PARTY_NOTICES.md") $stage
Copy-Item (Join-Path $root "assets\fonts\OFL.txt") (Join-Path $stage "Manrope-OFL.txt")

$stagedExe = Join-Path $stage "Unforgettable.exe"
$signTool = $null
if ($Sign) {
    if (-not $CertificateThumbprint) {
        throw "Signing requires a certificate thumbprint in -CertificateThumbprint or UNFORGETTABLE_CERT_THUMBPRINT."
    }
    $signTool = Find-SignTool
    if (-not $signTool) {
        throw "signtool.exe was not found in the Windows SDK."
    }
    Write-Host "Signing the application..." -ForegroundColor Cyan
    & $signTool sign /sha1 $CertificateThumbprint /fd SHA256 `
        /tr "http://timestamp.digicert.com" /td SHA256 $stagedExe
    if ($LASTEXITCODE -ne 0) {
        throw "Signing the application failed with exit code $LASTEXITCODE."
    }
}

if (Test-Path $portableZip) {
    Remove-Item $portableZip -Force
}
Write-Host "Creating the portable archive..." -ForegroundColor Cyan
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $portableZip -CompressionLevel Optimal
Write-Host "Portable package: $portableZip"

if ($Installer) {
    $iscc = Find-InnoCompiler
    if (-not $iscc) {
        throw "Inno Setup 6 was not found. Install it or run without -Installer to produce only the portable archive."
    }

    $env:UNFORGETTABLE_VERSION = $version
    $env:UNFORGETTABLE_ARCH = $Architecture
    $env:UNFORGETTABLE_SOURCE_EXE = $stagedExe
    $env:UNFORGETTABLE_OUTPUT_DIR = $distRoot
    $env:UNFORGETTABLE_OUTPUT_BASE = "$packageName-setup"
    try {
        Write-Host "Compiling the installer..." -ForegroundColor Cyan
        & $iscc (Join-Path $root "packaging\unforgettable.iss")
        if ($LASTEXITCODE -ne 0) {
            throw "Inno Setup failed with exit code $LASTEXITCODE."
        }
    } finally {
        Remove-Item Env:UNFORGETTABLE_VERSION, Env:UNFORGETTABLE_ARCH, `
            Env:UNFORGETTABLE_SOURCE_EXE, Env:UNFORGETTABLE_OUTPUT_DIR, `
            Env:UNFORGETTABLE_OUTPUT_BASE -ErrorAction SilentlyContinue
    }

    $setup = Join-Path $distRoot "$packageName-setup.exe"
    if (-not (Test-Path $setup)) {
        throw "The installer was not produced at $setup."
    }
    if ($Sign) {
        Write-Host "Signing the installer..." -ForegroundColor Cyan
        & $signTool sign /sha1 $CertificateThumbprint /fd SHA256 `
            /tr "http://timestamp.digicert.com" /td SHA256 $setup
        if ($LASTEXITCODE -ne 0) {
            throw "Signing the installer failed with exit code $LASTEXITCODE."
        }
    }
    Write-Host "Installer: $setup"
}

Write-Host "Done." -ForegroundColor Green
