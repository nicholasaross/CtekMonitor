<#
.SYNOPSIS
  Log the CTEK charger's LED readings from the ESP32's live event feed.

.DESCRIPTION
  Connects to http://ctek-esp32:8000/events (Server-Sent Events). The ESP32 reads the LEDs itself
  and sends the current reading on connecting and then one message per change, so this uses a
  few hundred bytes per change instead of a snapshot per reading. Reconnects after dropouts;
  on reconnecting it also fetches /history so no change is missed. The ESP32 sends a keep-alive
  every 15 s, so 45 s with nothing counts as a dropout: a WiFi drop can leave the connection
  open but dead.

  Prints one line per change and appends each reading's JSON (plus the time it arrived) to
  -Log if given.

.EXAMPLE
  pwsh tools/ctek-events.ps1 -Log logs/ctek-events.log
#>
param(
    [string] $Target = 'ctek-esp32',
    [int] $Port = 8000,
    [string] $Log
)
$ErrorActionPreference = 'Stop'
$base = "http://${Target}:$Port"
$client = [System.Net.Http.HttpClient]::new()
$client.Timeout = [System.Threading.Timeout]::InfiniteTimeSpan
$lastSeq = -1
$lastUptime = 0
$stale = [TimeSpan]::FromSeconds(45)   # three keep-alives missed
$reader = $null

function Write-Reading($json, $source) {
    $r = $json | ConvertFrom-Json
    if ($source -eq 'event') {
        if ($r.uptime -lt $script:lastUptime) { $script:lastSeq = -1 }   # the ESP32 restarted: its count did too
        $script:lastUptime = $r.uptime
    }
    if ($r.seq -le $script:lastSeq -and $source -ne 'history') { return }
    $script:lastSeq = [Math]::Max($script:lastSeq, $r.seq)
    $when = if ($r.since -is [datetime]) { $r.since.ToString('s') } elseif ($r.since) { $r.since } else { (Get-Date).ToString('s') }
    "{0}  step {1}/8 {2}  mode {3}  power {4}  error {5}  leds {6}{7}" -f $when, $r.step, $r.stage, $r.mode,
        $r.power, $r.error, $r.leds, $(if ($source -eq 'history') { '  (from history)' } else { '' })
    if ($Log) {
        $line = $json.TrimEnd() -replace '}$', (',"received":"{0}","source":"{1}"}}' -f (Get-Date).ToString('o'), $source)
        Add-Content -Path $Log -Value $line
    }
}

for (;;) {
    try {
        if ($lastSeq -ge 0) {   # catch up on changes missed while disconnected
            $hist = (Invoke-WebRequest "$base/history" -TimeoutSec 30 -UseBasicParsing).Content | ConvertFrom-Json
            foreach ($c in $hist.changes) { if ($c.seq -gt $lastSeq) { Write-Reading ($c | ConvertTo-Json -Compress) 'history' } }
        }
        $connect = $client.GetStreamAsync("$base/events")
        if (-not $connect.Wait($stale)) { throw "no answer from $base/events in $($stale.TotalSeconds) s" }
        $reader = [System.IO.StreamReader]::new($connect.Result)
        "{0}  connected to $base/events" -f (Get-Date).ToString('s')
        for (;;) {
            $next = $reader.ReadLineAsync()
            if (-not $next.Wait($stale)) { throw "nothing for $($stale.TotalSeconds) s, not even a keep-alive" }
            if ($null -eq ($line = $next.Result)) { break }
            if ($line.StartsWith('data: ')) { Write-Reading $line.Substring(6) 'event' }
        }
        throw 'the feed closed'
    } catch {
        Write-Warning ("{0}  {1}; reconnecting in 10 s" -f (Get-Date).ToString('s'), $_.Exception.Message)
        if ($reader) { $reader.Dispose(); $reader = $null }   # drops the dead connection
        Start-Sleep -Seconds 10
    }
}
