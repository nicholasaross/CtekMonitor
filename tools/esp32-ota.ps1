<#
.SYNOPSIS
  Build the ESP32 firmware and install it over WiFi (no USB cable).

.DESCRIPTION
  Compiles esp32-camera-stream with arduino-cli into esp32-camera-stream/build (ignored by git),
  then POSTs the .bin to http://ctek-esp32:8000/update with the key from
  esp32-camera-stream/secrets.h (OTA_KEY). The ESP32 restarts into the new firmware; its LED
  layout and settings in flash are kept.

  Needs firmware that already has /update, so the first install of that firmware is by USB
  (see the README). The key is never printed.

.EXAMPLE
  pwsh tools/esp32-ota.ps1
.EXAMPLE
  pwsh tools/esp32-ota.ps1 -NoBuild -Target 192.168.1.229
.EXAMPLE
  pwsh tools/esp32-ota.ps1 -NoBuild -LimitKBps 24

  -LimitKBps sends no faster than that, with Windows' curl.exe. On 2026-12-20, in Absorption,
  an unpaced upload stopped the box's link dead: pings were lost from 5 s after it began, and
  the image hadn't arrived after 9 minutes.
#>
param(
    [string] $Target = 'ctek-esp32',
    [int] $Port = 8000,
    [switch] $NoBuild,
    [string] $Cli = 'C:\Users\nicho\arduino-cli\arduino-cli.exe',
    [int] $TimeoutSec = 300,
    [int] $LimitKBps = 0
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$sketch = Join-Path $root 'esp32-camera-stream'
$build = Join-Path $sketch 'build'
$fqbn = 'esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=default_8MB'

$secrets = Get-Content (Join-Path $sketch 'secrets.h') -Raw
if ($secrets -notmatch '#define\s+OTA_KEY\s+"([^"]+)"') { throw 'No OTA_KEY in esp32-camera-stream/secrets.h' }
$key = $Matches[1]

if (-not $NoBuild) {
    & $Cli compile --fqbn $fqbn --build-path $build $sketch 2>&1 | Select-String 'Sketch uses|error' | ForEach-Object { $_.Line }
    if ($LASTEXITCODE -ne 0) { throw 'compile failed' }
}
$bin = Join-Path $build 'esp32-camera-stream.ino.bin'
if (-not (Test-Path $bin)) { throw "No firmware at $bin; build first" }
$size = (Get-Item $bin).Length
"Sending $([Math]::Round($size / 1KB)) KB to http://${Target}:$Port/update ..."
$sw = [Diagnostics.Stopwatch]::StartNew()
if ($LimitKBps -gt 0) {
    "  at most $LimitKBps KB/s, about $([Math]::Ceiling($size / 1KB / $LimitKBps)) s"
    $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
    $out = & $curl -sS -X POST --data-binary "@$bin" -H 'Content-Type: application/octet-stream' `
        --limit-rate "${LimitKBps}k" --max-time $TimeoutSec -w '\nHTTP %{http_code}, %{speed_upload} bytes/s' `
        "http://${Target}:$Port/update?key=$key" 2>&1
    $ok = $LASTEXITCODE -eq 0 -and ($out -join "`n") -match 'HTTP 200'
    $text = ($out -join ' ').Trim()
    if (-not $ok) { throw "Update failed after $([Math]::Round($sw.Elapsed.TotalSeconds)) s: $text" }
    "{0} ({1:N0} s)" -f $text, $sw.Elapsed.TotalSeconds
    "The ESP32 is restarting; it should answer again in about 10 s."
    return
}
try {
    $resp = Invoke-WebRequest -Method Post -Uri "http://${Target}:$Port/update?key=$key" -InFile $bin `
        -ContentType 'application/octet-stream' -TimeoutSec $TimeoutSec -UseBasicParsing
    "{0} ({1:N0} s)" -f $resp.Content.Trim(), $sw.Elapsed.TotalSeconds
} catch {
    $body = $_.ErrorDetails.Message
    throw "Update failed after $([Math]::Round($sw.Elapsed.TotalSeconds)) s: $($_.Exception.Message) $body"
}
"The ESP32 is restarting; it should answer again in about 10 s."
