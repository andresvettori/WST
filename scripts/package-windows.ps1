<#
.SYNOPSIS
  Stages a WST release build and produces the portable ZIP and (when Inno Setup is available) the installer.

.DESCRIPTION
  Used by the GitHub Actions pipeline (.github/workflows/build.yml); it can be run by hand after a release build:
    pwsh scripts\package-windows.ps1 -BuildDir build\windows-msvc-release -Version 0.1.0
  Output (in -OutDir, default dist): WST\ (the staged folder), WST-<version>-arm64-portable.zip and, with Inno Setup,
  WST-<version>-arm64-setup.exe. Inno Setup is not needed for the ZIP: pass -NoInstaller, or leave -Iscc empty and have no
  ISCC.exe in the usual places.
#>
param(
    [string]$BuildDir = 'build\ci-release',
    [string]$OutDir = 'dist',
    [string]$Version = '',
    [string]$Iscc = '',
    [switch]$NoInstaller
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root

if (-not $Version) {
    $m = Select-String -Path 'CMakeLists.txt' -Pattern 'project\(WST VERSION ([0-9.]+)' | Select-Object -First 1
    $Version = if ($m) { $m.Matches[0].Groups[1].Value } else { '0.0.0' }
}
$bin = Join-Path $BuildDir 'bin'
if (-not (Test-Path (Join-Path $bin 'worker.exe'))) { throw "No release build in $bin (worker.exe missing)" }

$out = Join-Path $root $OutDir
$stage = Join-Path $out 'WST'
if (Test-Path $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null

# Programs and the tools that ship with them (the phase tests and developer-only tools stay out).
$programs = 'worker', 'stexec', 'wst-tray', 'wst_mkdisk', 'wst_fatimg', 'wst_midi_probe', 'wst_frame_dump'
foreach ($p in $programs) {
    $f = Join-Path $bin "$p.exe"
    if (-not (Test-Path $f)) { throw "$f is missing" }
    Copy-Item $f $stage
}
# Libraries next to the programs (SDL2, libslirp and what they need).
Get-ChildItem $bin -Filter *.dll | Copy-Item -Destination $stage
Copy-Item (Join-Path $bin 'ui') (Join-Path $stage 'ui') -Recurse

# The Visual C++ runtime, application-local, so nothing has to be installed first.
$crtDir = $null
if ($env:VCToolsRedistDir) { $crtDir = Join-Path $env:VCToolsRedistDir 'arm64\Microsoft.VC143.CRT' }
if (-not $crtDir -or -not (Test-Path $crtDir)) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath 2>$null
    if ($vs) { $crtDir = (Get-ChildItem (Join-Path $vs 'VC\Redist\MSVC') -Directory | Where-Object { $_.Name -match '^[0-9]' } | Sort-Object Name -Descending | Select-Object -First 1 | ForEach-Object { Join-Path $_.FullName 'arm64\Microsoft.VC143.CRT' }) }
}
if (-not $crtDir -or -not (Test-Path $crtDir)) { throw 'Visual C++ ARM64 runtime folder not found (run from a Visual Studio developer prompt)' }
Get-ChildItem $crtDir -Filter *.dll | Where-Object { $_.Name -match '^(vcruntime|msvcp|concrt)' } | Copy-Item -Destination $stage

# EmuTOS images (GPL-2.0-or-later): the default ROMs the programs look for in roms\.
$romsOut = Join-Path $stage 'roms'
$haveRoms = $false
foreach ($d in 'emutos-192k-1.4', 'emutos-256k-1.4', 'emutos-512k-1.4') {
    $src = Join-Path $root "roms\$d"
    if (-not (Test-Path $src)) { continue }
    $haveRoms = $true
    $dst = Join-Path $romsOut $d
    New-Item -ItemType Directory -Force $dst | Out-Null
    Copy-Item (Join-Path $src '*.img') $dst
    foreach ($f in 'readme.txt') { if (Test-Path (Join-Path $src $f)) { Copy-Item (Join-Path $src $f) $dst } }
    if (Test-Path (Join-Path $src 'doc')) { Copy-Item (Join-Path $src 'doc') (Join-Path $dst 'doc') -Recurse }
}
if ($haveRoms) {
    Set-Content -Path (Join-Path $romsOut 'EMUTOS-NOTICE.txt') -Encoding utf8 -Value @'
The folders in here contain EmuTOS 1.4, an open-source operating system for Atari ST/STE/TT computers.
EmuTOS is free software under the GNU General Public License, version 2 or (at your option) any later version
(see doc\license.txt in each folder). Its source code and project page: https://emutos.sourceforge.io/
These images are unmodified copies of the official release.
'@
} else {
    Write-Warning 'roms\emutos-* not found: the package has no default ROM (users must set machine.rom)'
}

# Documents.
foreach ($f in 'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md') { Copy-Item $f $stage }
New-Item -ItemType Directory -Force (Join-Path $stage 'docs') | Out-Null
Copy-Item 'docs\*.md' (Join-Path $stage 'docs')

# Portable ZIP.
$zip = Join-Path $out "WST-$Version-arm64-portable.zip"
if (Test-Path $zip) { Remove-Item -LiteralPath $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal
Write-Host "Portable package: $zip"

# Installer (Inno Setup).
if (-not $NoInstaller) {
    if (-not $Iscc) {
        foreach ($c in "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe", "${env:LOCALAPPDATA}\Programs\Inno Setup 6\ISCC.exe") {
            if (Test-Path $c) { $Iscc = $c; break }
        }
    }
    if (-not $Iscc -or -not (Test-Path $Iscc)) {
        Write-Warning 'ISCC.exe (Inno Setup) not found: installer skipped. The pipeline installs it; pass -Iscc <path> to build it by hand.'
    } else {
        & $Iscc "/DAppVersion=$Version" "/DSourceDir=$stage" "/DOutDir=$out" (Join-Path $root 'installer\wst.iss')
        if ($LASTEXITCODE -ne 0) { throw "ISCC failed ($LASTEXITCODE)" }
        Write-Host "Installer: $(Join-Path $out "WST-$Version-arm64-setup.exe")"
    }
}
