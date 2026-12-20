# Builds tools/leds-host-test.cpp with the firmware's LED reader (esp32-camera-stream/ctek_leds.cpp)
# using MSVC, and runs it: how the reader reads made-up blinking lights. With -Compare it also
# builds git's copy of ctek_leds.cpp (or -Base REV's) and runs that first, to compare.
#
#   pwsh tools/test-leds.ps1 [-Compare] [-Base HEAD]
param(
    [switch]$Compare,
    [string]$Base = "HEAD"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$fw = Join-Path $root "esp32-camera-stream"
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath | Select-Object -First 1)
if (-not $vs) { throw "no Visual Studio C++ build tools found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
$build = Join-Path ([IO.Path]::GetTempPath()) "ctek-leds-test"

# Builds the test with one copy of the reader; tools/host stands in for the Arduino headers.
function Build-Test([string]$Name, [string]$Header, [string]$Source) {
    $dir = Join-Path $build $Name
    New-Item -ItemType Directory -Force $dir | Out-Null
    Copy-Item $Header (Join-Path $dir "ctek_leds.h")
    Copy-Item $Source (Join-Path $dir "ctek_leds.cpp")
    $exe = Join-Path $dir "leds-host-test.exe"
    # /wd4244 /wd4305: the firmware's float conversions, which its compiler doesn't warn about.
    $cmd = "@echo off`r`ncall `"$vcvars`" >nul 2>&1 && cl /nologo /EHsc /std:c++17 /W3 /O2 /wd4244 /wd4305 /I `"$dir`" " +
           "/I `"$root\tools\host`" `"$root\tools\leds-host-test.cpp`" `"$dir\ctek_leds.cpp`" " +
           "/Fe:`"$exe`" /Fo:`"$dir\\`"`r`n"
    Set-Content -Path (Join-Path $dir "build.cmd") -Value $cmd -NoNewline
    $log = & cmd.exe /c (Join-Path $dir "build.cmd") 2>&1
    if ($LASTEXITCODE) { $log; throw "the $Name build failed" }
    $log | Where-Object { $_ -match "warning|error" }
    return $exe
}

if ($Compare) {
    New-Item -ItemType Directory -Force $build | Out-Null
    $files = foreach ($f in "ctek_leds.h", "ctek_leds.cpp") {
        $path = Join-Path $build "base-$f"
        git -C $root show "${Base}:esp32-camera-stream/$f" | Set-Content -Path $path -Encoding utf8NoBOM
        if ($LASTEXITCODE) { throw "git has no $f at $Base" }
        $path
    }
    $exe = Build-Test "base" $files[0] $files[1]
    Write-Output "=== The reader as of $Base ==="
    & $exe
    Write-Output ""
    Write-Output "=== The reader in the working tree ==="
}
& (Build-Test "work" (Join-Path $fw "ctek_leds.h") (Join-Path $fw "ctek_leds.cpp"))
