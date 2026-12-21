# Builds tools/upload-host-test.cpp with the firmware's esp32-camera-stream/ctek_upload.cpp (MSVC,
# as test-charges.js does) and runs it: CRC-32 and SHA-256 against published values, and the
# rules for updates sent in pieces.
#
#   pwsh tools/test-upload.ps1
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$fw = Join-Path $root "esp32-camera-stream"
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vs = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -property installationPath | Select-Object -First 1)
if (-not $vs) { throw "no Visual Studio C++ build tools found" }
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"

$build = Join-Path ([IO.Path]::GetTempPath()) "ctek-upload-test"
New-Item -ItemType Directory -Force $build | Out-Null
$exe = Join-Path $build "upload-host-test.exe"
$cmd = "@echo off`r`ncall `"$vcvars`" >nul 2>&1 && cl /nologo /EHsc /std:c++17 /W4 /O2 /D_CRT_SECURE_NO_WARNINGS " +
       "/I `"$fw`" `"$root\tools\upload-host-test.cpp`" `"$fw\ctek_upload.cpp`" /Fe:`"$exe`" /Fo:`"$build\\`"`r`n"
Set-Content -Path (Join-Path $build "build.cmd") -Value $cmd -NoNewline
$log = & cmd.exe /c (Join-Path $build "build.cmd") 2>&1
if ($LASTEXITCODE) { $log; throw "the build failed" }
$log | Where-Object { $_ -match "warning|error" }
& $exe
if ($LASTEXITCODE) { throw "upload-host-test failed" }
