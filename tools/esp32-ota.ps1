<#
.SYNOPSIS
  Build the ESP32 firmware and install it over WiFi (no USB cable), in pieces that survive a
  poor link, then wait to see the new firmware confirm itself or go back.

.DESCRIPTION
  1. Builds esp32-camera-stream with arduino-cli into esp32-camera-stream/build (ignored by git),
     after writing esp32-camera-stream/fw_version.h (also ignored) with the git commit, plus
     "-dirty" if the firmware folder has uncommitted changes. GET /version reports it.
  2. Asks the ESP32 which firmware it runs (/version). If it's on probation, waits until it
     isn't: ESP-IDF won't install over a firmware still being verified.
  3. Sends the image in the ESP32's pieces (16 KB), each a short request with its CRC-32
     (/update/begin, /update/piece). A piece that fails is sent again after a pause that grows
     (1, 2, 4 ... 30 s). If the ESP32 restarts and loses the pieces, it starts again. Then
     /update/commit: the ESP32 checks the whole image's SHA-256, writes it and restarts.
  4. Waits for the new firmware's /version: on probation, then "valid" once it has confirmed
     itself (WiFi, the LED reader and a request, after a minute). If it isn't healthy within
     ten minutes, it goes back to the previous firmware by itself, and this says so.

  Firmware older than 2026-12-20 has no /version and takes only the whole image in one request
  (POST /update): that's used for them, with a long timeout, since on 2026-12-20 such an upload
  from the box crept in over 14 minutes.

  The key is OTA_KEY in esp32-camera-stream/secrets.h, and is never printed. -Key overrides it,
  for tools/fake-esp32-update.py.

.EXAMPLE
  pwsh tools/esp32-ota.ps1
.EXAMPLE
  pwsh tools/esp32-ota.ps1 -NoBuild -Target 192.168.1.230
.EXAMPLE
  pwsh tools/esp32-ota.ps1 -TestRollback

  Builds a firmware that never confirms itself, to check that it goes back by itself (after two
  minutes).
#>
param(
    [string] $Target = 'ctek-esp32',
    [int] $Port = 8000,
    [switch] $NoBuild,
    [string] $Cli = 'C:\Users\nicho\arduino-cli\arduino-cli.exe',
    [int] $TimeoutMin = 60,          # for sending the pieces
    [int] $PauseMs = 200,            # between pieces, to leave the link some room
    [switch] $Legacy,                # send the whole image in one request, as for old firmware
    [int] $LegacyTimeoutSec = 1800,
    [int] $LimitKBps = 0,            # with -Legacy (or old firmware): send no faster than this
    [switch] $TestRollback,
    [switch] $Force,                 # install even if the ESP32 already runs this version
    [switch] $NoWait,                # don't wait for the new firmware to confirm itself
    [string] $Key = ''
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path $PSScriptRoot -Parent
$sketch = Join-Path $root 'esp32-camera-stream'
$build = Join-Path $sketch 'build'
$fqbn = 'esp32:esp32:esp32s3:FlashSize=8M,PSRAM=opi,PartitionScheme=default_8MB'
$versionFile = Join-Path $sketch 'fw_version.h'
$base = "http://${Target}:$Port"

if (-not $Key) {
    $secrets = Get-Content (Join-Path $sketch 'secrets.h') -Raw
    if ($secrets -notmatch '#define\s+OTA_KEY\s+"([^"]+)"') { throw 'No OTA_KEY in esp32-camera-stream/secrets.h' }
    $Key = $Matches[1]
}
$keyQuery = 'key=' + [Uri]::EscapeDataString($Key)
$script:shaRetried = $false

# To the console, not the output: functions here return values.
function Say([string] $text) { Write-Host ("{0}  {1}" -f (Get-Date -Format 'HH:mm:ss'), $text) }

# --- the build, and its version ---

if (-not $NoBuild) {
    $commit = (git -C $root rev-parse --short HEAD).Trim()
    $dirty = git -C $root status --porcelain -- esp32-camera-stream
    $version = if ($dirty) { "$commit-dirty" } else { $commit }
    if ($TestRollback) { $version += '-testrollback' }
    $header = "// Written by tools/esp32-ota.ps1; not in git.`n#define FW_VERSION `"$version`"`n"
    if ($TestRollback) { $header += "#define CTEK_TEST_ROLLBACK 1   // never confirms itself: tests going back`n" }
    if (-not (Test-Path $versionFile) -or (Get-Content $versionFile -Raw) -ne $header) {
        Set-Content -Path $versionFile -Value $header -NoNewline
    }
    Say "Building $version ..."
    & $Cli compile --fqbn $fqbn --build-path $build $sketch 2>&1 | Select-String 'Sketch uses|error' | ForEach-Object { "  " + $_.Line }
    if ($LASTEXITCODE -ne 0) { throw 'compile failed' }
} elseif ((Test-Path $versionFile) -and (Get-Content $versionFile -Raw) -match 'FW_VERSION "([^"]+)"') {
    $version = $Matches[1]
} else {
    $version = 'unknown'
}
$bin = Join-Path $build 'esp32-camera-stream.ino.bin'
if (-not (Test-Path $bin)) { throw "No firmware at $bin; build first" }
$image = [IO.File]::ReadAllBytes($bin)
$sha = (Get-FileHash $bin -Algorithm SHA256).Hash.ToLowerInvariant()

if (-not ('CtekCrc32' -as [type])) {
    Add-Type -TypeDefinition @'
public static class CtekCrc32 {
    static readonly uint[] Table = MakeTable();
    static uint[] MakeTable() {
        var t = new uint[256];
        for (uint n = 0; n < 256; n++) {
            uint c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }
    public static uint Compute(byte[] data, int offset, int count) {
        uint c = 0xFFFFFFFFu;
        for (int i = offset; i < offset + count; i++) c = Table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }
}
'@
}

# --- talking to the ESP32 ---

# One request; never throws. Code 0 means no reply. The URL (with the key) is never printed.
function Invoke-Esp([string] $Method, [string] $Path, [string] $Query = '', [byte[]] $Body = $null, [int] $TimeoutSec = 30) {
    $uri = "$base$Path" + $(if ($Query) { "?$Query" } else { '' })
    $r = [pscustomobject]@{ Code = 0; Json = $null; Text = ''; Error = '' }
    try {
        # TimeoutSec covers only the wait for the reply's head. OperationTimeoutSeconds covers silence
        # while reading its body: without it, a body lost as the ESP32 restarts is waited for forever
        # (20 Dec, 22:38: the commit's head arrived, its body never did, and this waited ten hours).
        $request = @{ Method = $Method; Uri = $uri; TimeoutSec = $TimeoutSec; OperationTimeoutSeconds = $TimeoutSec
                      SkipHttpErrorCheck = $true }
        if ($null -ne $Body) { $request.Body = $Body; $request.ContentType = 'application/octet-stream' }
        $resp = Invoke-WebRequest @request
        $r.Code = [int]$resp.StatusCode
        $r.Text = [string]$resp.Content
        if ($r.Text.TrimStart().StartsWith('{')) { try { $r.Json = $r.Text | ConvertFrom-Json } catch { } }
    } catch {
        $r.Error = $_.Exception.Message
    }
    return $r
}

# /version, or $null if the ESP32 doesn't answer; Code 404 means firmware too old to have it.
function Get-EspVersion([int] $Tries = 3) {
    for ($k = 1; $k -le $Tries; $k++) {
        $r = Invoke-Esp GET '/version' -TimeoutSec 15
        if ($r.Code -eq 200 -and $r.Json) { return $r.Json }
        if ($r.Code -eq 404) { return [pscustomobject]@{ version = $null; old = $true } }
        if ($k -lt $Tries) { Start-Sleep -Seconds 5 }
    }
    return $null
}

# "0-3,7,9-81" -> 0,1,2,3,7,9..81; a trailing "..." (cut short) is left for the next begin.
function ConvertFrom-Ranges([string] $Text) {
    $list = [Collections.Generic.List[int]]::new()
    foreach ($part in ($Text -split ',')) {
        if ($part -match '^(\d+)-(\d+)$') { $list.AddRange([int[]]([int]$Matches[1]..[int]$Matches[2])) }
        elseif ($part -match '^\d+$') { $list.Add([int]$part) }
    }
    return , $list.ToArray()   # the comma keeps an empty array an array
}

function Format-Rate([double] $bytes, [double] $secs) {
    if ($secs -le 0) { return '' }
    return '{0:N1} KB/s' -f ($bytes / 1KB / $secs)
}

# --- installing ---

function Install-Whole {
    $size = $image.Length
    Say "Sending all $([Math]::Round($size / 1KB)) KB in one request (old firmware), for up to $LegacyTimeoutSec s ..."
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
    $limit = if ($LimitKBps -gt 0) { @('--limit-rate', "${LimitKBps}k") } else { @() }
    $out = & $curl -sS -X POST --data-binary "@$bin" -H 'Content-Type: application/octet-stream' @limit `
        --max-time $LegacyTimeoutSec -w '\nHTTP %{http_code}, %{speed_upload} bytes/s' "$base/update?$keyQuery" 2>&1
    $text = ($out -join ' ').Trim()
    if ($LASTEXITCODE -eq 0 -and $text -match 'HTTP 200') {
        Say ("Sent in {0:N0} s: {1}" -f $sw.Elapsed.TotalSeconds, $text)
        return $true
    }
    # Windows may still be sending after curl gives up, and the ESP32 may yet get it all.
    Say ("No reply after {0:N0} s ({1}): the install may still complete; checking /version" -f $sw.Elapsed.TotalSeconds, $text)
    return $false
}

function Install-Pieces {
    $size = $image.Length
    $deadline = (Get-Date).AddMinutes($TimeoutMin)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $sent = 0L; $retries = 0; $restarts = 0; $failsInARow = 0
    $queue = $null; $pieceSize = 0; $pieces = 0
    $confirmed = 0   # pieces the ESP32 last said it had
    while ((Get-Date) -lt $deadline) {
        if ($null -eq $queue -or $queue.Count -eq 0) {
            # Start, or carry on: the ESP32 says which pieces it still wants.
            $r = Invoke-Esp POST '/update/begin' "$keyQuery&size=$size&sha256=$sha" -TimeoutSec 30
            if ($r.Code -ne 200 -or -not $r.Json) {
                if ($r.Code -eq 409) { Say "The ESP32 says: $($r.Json.error). Waiting ..."; Start-Sleep -Seconds 30; continue }
                if ($r.Code -ge 400 -and $r.Code -lt 500) { throw "begin refused ($($r.Code)): $($r.Text)" }
                $failsInARow++; $retries++   # no reply, or busy (503): try again
                Start-Sleep -Seconds ([Math]::Min(30, [Math]::Pow(2, [Math]::Min($failsInARow, 5))))
                continue
            }
            $failsInARow = 0
            $pieceSize = [int]$r.Json.piece; $pieces = [int]$r.Json.pieces
            if ([int]$r.Json.have -lt $confirmed) {
                $restarts++
                Say "The ESP32 has lost $($confirmed - [int]$r.Json.have) pieces (a restart?): sending them again"
            }
            $confirmed = [int]$r.Json.have
            $queue = [Collections.Generic.Queue[int]]::new([int[]](ConvertFrom-Ranges ([string]$r.Json.missing)))
            if ($queue.Count -eq 0) { break }   # all there
            if ($sent -eq 0) { Say "Sending $pieces pieces of $([Math]::Round($pieceSize / 1KB)) KB; $($r.Json.have) already there" }
        }
        $i = $queue.Peek()
        $off = $i * $pieceSize
        $len = [Math]::Min($pieceSize, $size - $off)
        $piece = [byte[]]::new($len)
        [Array]::Copy($image, $off, $piece, 0, $len)
        $crc = '{0:x8}' -f [CtekCrc32]::Compute($piece, 0, $len)
        $r = Invoke-Esp POST '/update/piece' "$keyQuery&i=$i&crc=$crc" -Body $piece -TimeoutSec 30
        if ($r.Code -eq 200) {
            [void]$queue.Dequeue()
            $sent += $len; $failsInARow = 0
            $have = [int]$r.Json.have
            $confirmed = $have
            if ($have % 10 -eq 0 -or $queue.Count -eq 0) {
                Say ("  {0}/{1} pieces; {2:N0} KB sent in {3:N0} s ({4}); {5} retries" -f $have, $pieces, ($sent / 1KB),
                     $sw.Elapsed.TotalSeconds, (Format-Rate $sent $sw.Elapsed.TotalSeconds), $retries)
            }
            if ($PauseMs -gt 0) { Start-Sleep -Milliseconds $PauseMs }
            continue
        }
        $retries++; $failsInARow++
        if ($r.Code -eq 409) { $queue = $null; continue }   # the ESP32 has no upload: begin again
        if ($r.Code -eq 400 -and $r.Json.result -notmatch 'CRC') { throw "piece $i refused: $($r.Text)" }
        $wait = [Math]::Min(30, [Math]::Pow(2, $failsInARow - 1))
        $why = if ($r.Code) { "HTTP $($r.Code)" } else { $r.Error }
        Say ("  piece {0} failed ({1}); again in {2} s" -f $i, $why, $wait)
        Start-Sleep -Seconds $wait
        if ($failsInARow % 4 -eq 0) { $queue = $null }   # after a few, ask the ESP32 where it's got to
    }
    if ((Get-Date) -ge $deadline) { throw "Not all pieces sent in $TimeoutMin minutes" }
    Say ("All pieces there: {0:N0} KB sent in {1:N0} s ({2}), {3} retries{4}" -f ($sent / 1KB), $sw.Elapsed.TotalSeconds,
         (Format-Rate $sent $sw.Elapsed.TotalSeconds), $retries,
         $(if ($restarts -eq 1) { ', started again once' } elseif ($restarts) { ", started again $restarts times" } else { '' }))

    for ($k = 1; $k -le 3; $k++) {
        $r = Invoke-Esp POST '/update/commit' $keyQuery -TimeoutSec 60
        if ($r.Code -eq 200) { Say "Committed: the ESP32 checked the SHA-256, wrote the firmware and is restarting"; return $true }
        if ($r.Code -eq 409 -and $r.Json.missing) { Say "Commit: pieces missing after all ($($r.Json.missing))"; return Install-Pieces }
        if ($r.Code -eq 409 -and "$($r.Json.error)" -match 'SHA-256' -and -not $script:shaRetried) {
            $script:shaRetried = $true   # the ESP32 has dropped the pieces: once more, from the start
            Say "Commit: $($r.Json.error). Sending it all again"
            return Install-Pieces
        }
        if ($r.Code -eq 409) { throw "Commit refused: $($r.Json.error)" }
        if ($r.Code -eq 500) { throw "Commit failed: $($r.Json.error)" }
        # No reply: it may have installed and restarted before answering. /version will tell.
        Say "Commit: no reply ($($r.Error)); checking /version"
        return $false
    }
}

# --- after the install ---

# $Since: when the install began, to tell a restart since then from an older one.
function Wait-NewFirmware([datetime] $Since) {
    Say "Waiting for the ESP32 to start the new firmware ..."
    $deadline = (Get-Date).AddMinutes(14)   # from now: a whole-image upload may itself take half an hour
    $seenPending = $false
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Seconds 10
        $v = Get-EspVersion -Tries 1
        if ($null -eq $v -or $v.old) { continue }   # restarting, or (for old firmware) not in yet
        $restartedSince = ((Get-Date) - $Since).TotalSeconds -gt [double]$v.uptime
        if ($v.version -eq $version -and $v.state -eq 'pending') {
            if (-not $seenPending) { Say "  running $version, on probation (up $($v.uptime) s)"; $seenPending = $true }
            continue
        }
        if ($v.version -eq $version) {
            Say "Done: $version is running and $($v.state) (from $($v.partition), up $($v.uptime) s)"
            return $true
        }
        if ($restartedSince -and $v.rolled_back) {
            Say "The new firmware went back: $($v.version) runs again ($($v.state), from $($v.partition)); $($v.rolled_back.partition) was taken back"
            return $false
        }
        if ($restartedSince -and -not $seenPending) {
            Say "The ESP32 restarted but runs $($v.version), not ${version}: the install didn't take"
            return $false
        }
    }
    Say "No sign of $version being confirmed within 14 minutes; check /version"
    return $false
}

# --- main ---

Say "Firmware $version, $([Math]::Round($image.Length / 1KB)) KB, SHA-256 $($sha.Substring(0, 16))..."
$running = Get-EspVersion
if ($null -eq $running) { throw "The ESP32 at $base doesn't answer" }
$whole = $Legacy -or $running.old
if ($running.old) {
    Say "The ESP32 runs firmware from before 2026-12-20 (no /version): sending the image whole"
} else {
    Say "The ESP32 runs $($running.version) ($($running.state), from $($running.partition), up $($running.uptime) s)"
    if ($running.version -eq $version -and $version -notmatch 'dirty|unknown' -and -not $Force) {
        Say "It already runs this version: nothing to do (-Force to install anyway)"
        return
    }
    $waitUntil = (Get-Date).AddMinutes(12)
    while ($running.probation -and (Get-Date) -lt $waitUntil) {
        Say "  it's on probation, which blocks installs: waiting ..."
        Start-Sleep -Seconds 20
        $running = Get-EspVersion
        if ($null -eq $running) { throw "The ESP32 stopped answering" }
    }
}
$started = Get-Date
$ok = if ($whole) { Install-Whole } else { Install-Pieces }
if ($NoWait) { if (-not $ok) { throw 'The install may not have completed' }; return }
$confirmed = Wait-NewFirmware $started
if ($TestRollback) {
    if ($confirmed) { throw 'The test-rollback firmware was confirmed: it should have gone back' }
    Say "As expected for -TestRollback, the firmware went back by itself (or never took)"
    return
}
if (-not $confirmed) { throw 'The new firmware is not running' }
