# Builds tools/panel-host-test.cpp with the firmware's esp32-camera-stream/ctek_panel.cpp (MSVC, as
# test-charges.js does), and runs it: the CYD's picture of the LEDs (/panel.rgb565), made from a
# JPEG snapshot instead of a live frame.
#
#   pwsh tools/test-panel.ps1 SNAPSHOT.jpg LAYOUT.json CODES OUT.png [options for panel-host-test]
#
# LAYOUT.json: the ESP32's /layout when the snapshot was taken. CODES: /status's "leds" then.
# Options: --size 320x159, --green 90, --flat (not turned level), --zoom 2, --raw OUT.rgb565.
param(
    [Parameter(Mandatory, Position = 0)][string]$Snapshot,
    [Parameter(Mandatory, Position = 1)][string]$Layout,
    [Parameter(Mandatory, Position = 2)][string]$Codes,
    [Parameter(Mandatory, Position = 3)][string]$Out,
    [Parameter(ValueFromRemainingArguments)][string[]]$Rest
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$fw = Join-Path $root "esp32-camera-stream"
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath | Select-Object -First 1)
if (-not $vs) { throw "no Visual Studio C++ build tools found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"

$build = Join-Path ([IO.Path]::GetTempPath()) "ctek-panel-test"
New-Item -ItemType Directory -Force $build | Out-Null
$exe = Join-Path $build "panel-host-test.exe"
# _CRT_SECURE_NO_WARNINGS: MSVC alone calls sscanf unsafe.
$cmd = "@echo off`r`ncall `"$vcvars`" >nul 2>&1 && cl /nologo /EHsc /std:c++17 /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /I `"$fw`" " +
       "`"$root\tools\panel-host-test.cpp`" `"$fw\ctek_panel.cpp`" /Fe:`"$exe`" /Fo:`"$build\\`"`r`n"
Set-Content -Path (Join-Path $build "build.cmd") -Value $cmd -NoNewline
$log = & cmd.exe /c (Join-Path $build "build.cmd") 2>&1
if ($LASTEXITCODE) { $log; throw "the build failed" }
$log | Where-Object { $_ -match "warning|error" }

& $exe (Resolve-Path $Snapshot) (Resolve-Path $Layout) $Codes ([IO.Path]::GetFullPath($Out)) @Rest
if ($LASTEXITCODE) { throw "panel-host-test failed" }
