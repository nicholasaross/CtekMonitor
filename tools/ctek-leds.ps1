<#
.SYNOPSIS
  Read the CTEK MXS 5.0 charger's LEDs from the ESP32 camera's snapshots.

.DESCRIPTION
  Fetches a snapshot from the ESP32 (or reads image files), measures the brightness at each
  LED position in the layout file, and reports which LEDs are lit: the charging step (1-8),
  the charging program (motorcycle / car / AGM / RECOND lights), power and error.

  The MXS 5.0's step lights stay lit as each step completes, so the step is the highest lit
  step light. With -Frames above 1, a light that is on in some frames and off in others is
  reported as blinking.

  LED positions are camera pixels in ctek-mxs5-layout.json: they depend on where the camera
  sits in the box. If the camera moves, run with -Find on a snapshot to list the lit spots and
  update the layout, then check it with -Annotate.

  Windows PowerShell 7 (pwsh); uses .NET's image decoding, so needs nothing installed.

.EXAMPLE
  pwsh tools/ctek-leds.ps1                                  # one reading from the ESP32
.EXAMPLE
  pwsh tools/ctek-leds.ps1 -Watch -Every 60 -Log ctek.log   # print and log each change
.EXAMPLE
  pwsh tools/ctek-leds.ps1 -Image snap.jpg -Annotate leds.png   # check the layout
.EXAMPLE
  pwsh tools/ctek-leds.ps1 -Image snap.jpg -Find            # list bright spots
#>
param(
    [string[]] $Image,                                   # read these files instead of the camera
    [string] $Url = 'http://ctek-esp32:8000/snapshot.jpg',
    [string] $Layout = (Join-Path $PSScriptRoot 'ctek-mxs5-layout.json'),
    [int] $Frames = 1,                                   # frames per reading; 3+ detects blinking
    [double] $FrameGap = 0.7,                            # seconds between those frames
    [switch] $Watch,                                     # keep reading; print each change
    [int] $Every = 60,                                   # seconds between readings with -Watch
    [string] $Log,                                       # append every reading to this file
    [string] $Annotate,                                  # save the (first) image with LEDs marked
    [switch] $Find,                                      # list bright spots instead of reading
    [switch] $Json,                                      # print readings as JSON
    [int] $Retries = 6,                                  # snapshot attempts before giving up
    [int] $TimeoutSec = 15
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if (-not ('CtekLedVision' -as [type])) {
    $refs = @([System.Drawing.Bitmap], [System.Drawing.Rectangle], [System.Runtime.InteropServices.Marshal] |
        ForEach-Object { $_.Assembly.Location } | Select-Object -Unique) + 'System.Collections', 'System.Runtime'
    Add-Type -ReferencedAssemblies $refs -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public class CtekLedVision {
    public int Width, Height;
    public byte[] R, G, B;
    public double[] Luma;
    public double Background;   // median luma of the frame

    public CtekLedVision(Bitmap bmp) {
        Width = bmp.Width; Height = bmp.Height;
        var data = bmp.LockBits(new Rectangle(0, 0, Width, Height), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
        var buf = new byte[data.Stride * Height];
        Marshal.Copy(data.Scan0, buf, 0, buf.Length);
        bmp.UnlockBits(data);
        int n = Width * Height;
        R = new byte[n]; G = new byte[n]; B = new byte[n]; Luma = new double[n];
        for (int y = 0; y < Height; y++)
            for (int x = 0; x < Width; x++) {
                int i = y * data.Stride + x * 3, p = y * Width + x;
                B[p] = buf[i]; G[p] = buf[i + 1]; R[p] = buf[i + 2];
                Luma[p] = 0.299 * R[p] + 0.587 * G[p] + 0.114 * B[p];
            }
        var sorted = (double[])Luma.Clone();
        Array.Sort(sorted);
        Background = sorted[n / 2];
    }

    // Peak luma within radius r of (cx, cy), and the mean colour of the bright but unsaturated
    // pixels within r + 4 (an LED's core saturates white; its colour shows in the halo).
    // Returns peak, mean R, G, B of the halo (or -1s if there is none).
    public double[] Measure(int cx, int cy, int r) {
        double peak = 0;
        for (int y = cy - r; y <= cy + r; y++)
            for (int x = cx - r; x <= cx + r; x++) {
                if (x < 0 || y < 0 || x >= Width || y >= Height) continue;
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r) continue;
                peak = Math.Max(peak, Luma[y * Width + x]);
            }
        double sr = 0, sg = 0, sb = 0; int count = 0; int rh = r + 4;
        double floor = Background + 0.25 * (peak - Background);
        for (int y = cy - rh; y <= cy + rh; y++)
            for (int x = cx - rh; x <= cx + rh; x++) {
                if (x < 0 || y < 0 || x >= Width || y >= Height) continue;
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) > rh * rh) continue;
                int p = y * Width + x;
                if (Luma[p] < floor || R[p] >= 250 && G[p] >= 250 && B[p] >= 250) continue;
                sr += R[p]; sg += G[p]; sb += B[p]; count++;
            }
        if (count == 0) return new double[] { peak, -1, -1, -1 };
        return new double[] { peak, sr / count, sg / count, sb / count };
    }

    // Bright spots: local maxima (5x5) of luma at or above threshold, merged when within
    // 'merge' pixels. Returns x, y, peak for each spot, brightest first.
    public List<double[]> FindSpots(double threshold, int merge) {
        var spots = new List<double[]>();   // x sum, y sum, count, peak
        for (int y = 2; y < Height - 2; y++)
            for (int x = 2; x < Width - 2; x++) {
                double v = Luma[y * Width + x];
                if (v < threshold) continue;
                bool isMax = true;
                for (int dy = -2; dy <= 2 && isMax; dy++)
                    for (int dx = -2; dx <= 2; dx++)
                        if (Luma[(y + dy) * Width + x + dx] > v) { isMax = false; break; }
                if (!isMax) continue;
                bool merged = false;
                foreach (var s in spots) {
                    double mx = s[0] / s[2], my = s[1] / s[2];
                    if (Math.Abs(mx - x) <= merge && Math.Abs(my - y) <= merge) {
                        s[0] += x; s[1] += y; s[2] += 1; s[3] = Math.Max(s[3], v); merged = true; break;
                    }
                }
                if (!merged) spots.Add(new double[] { x, y, 1, v });
            }
        var result = new List<double[]>();
        foreach (var s in spots) result.Add(new double[] { Math.Round(s[0] / s[2]), Math.Round(s[1] / s[2]), s[3] });
        result.Sort((a, b) => b[2].CompareTo(a[2]));
        return result;
    }
}
'@
}

function Get-Snapshot {
    for ($attempt = 1; $attempt -le $Retries; $attempt++) {
        try {
            $resp = Invoke-WebRequest -Uri $Url -TimeoutSec $TimeoutSec -UseBasicParsing
            $bytes = $resp.Content
            $expected = [int]($resp.Headers['Content-Length'] | Select-Object -First 1)
            if ($expected -and $bytes.Length -ne $expected) { throw "short frame ($($bytes.Length) of $expected bytes)" }
            $ms = New-Object System.IO.MemoryStream (, $bytes)
            return New-Object System.Drawing.Bitmap $ms
        } catch {
            if ($attempt -eq $Retries) { throw "no snapshot from $Url after $Retries attempts: $($_.Exception.Message)" }
            Start-Sleep -Seconds ([Math]::Min(2 * $attempt, 8))
        }
    }
}

function Get-Frames {
    if ($Image) { return $Image | ForEach-Object { New-Object System.Drawing.Bitmap (Resolve-Path $_).Path } }
    $list = @()
    for ($i = 0; $i -lt $Frames; $i++) {
        if ($i -gt 0) { Start-Sleep -Seconds $FrameGap }
        $list += Get-Snapshot
    }
    return $list
}

$layoutData = Get-Content $Layout -Raw | ConvertFrom-Json
$stepNames = $layoutData.steps

function Read-Leds($bitmaps) {
    $visions = @($bitmaps | ForEach-Object { [CtekLedVision]::new($_) })
    $leds = [ordered]@{}
    foreach ($led in $layoutData.leds) {
        $on = 0; $peaks = @(); $colour = $null
        foreach ($v in $visions) {
            $m = $v.Measure([int]$led.x, [int]$led.y, [int]$layoutData.radius)
            $peaks += [Math]::Round($m[0])
            $lit = $m[0] -ge [Math]::Max($layoutData.minPeak, $v.Background + $layoutData.minAboveBackground)
            if ($lit) { $on++; if ($m[1] -ge 0) { $colour = '{0:N0},{1:N0},{2:N0}' -f $m[1], $m[2], $m[3] } }
        }
        $state = if ($on -eq 0) { 'off' } elseif ($on -eq $visions.Count) { 'on' } else { 'blinking' }
        $leds[$led.name] = [ordered]@{ state = $state; peak = ($peaks -join '/'); halo = $colour }
    }
    $lit = { param($n) $leds[$n].state -ne 'off' }
    $step = 0
    for ($s = 8; $s -ge 1; $s--) { if (& $lit "step$s") { $step = $s; break } }
    $modes = @('motorcycle', 'car', 'agm', 'recond') | Where-Object { & $lit $_ }
    [ordered]@{
        time   = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
        step   = $step
        stage  = if ($step) { $stepNames[$step - 1] } else { 'no step lit' }
        blinking = @($leds.Keys | Where-Object { $leds[$_].state -eq 'blinking' })
        mode   = if ($modes) { $modes -join '+' } else { 'none' }
        power  = $leds['power'].state
        error  = $leds['error'].state
        background = [Math]::Round(($visions | Measure-Object Background -Average).Average, 1)
        leds   = $leds
    }
}

function Format-Reading($r) {
    $blink = if ($r.blinking.Count) { "  blinking: $($r.blinking -join ',')" } else { '' }
    "{0}  step {1}/8 {2}  mode {3}  power {4}  error {5}{6}" -f $r.time, $r.step, $r.stage, $r.mode, $r.power, $r.error, $blink
}

function Save-Annotated($bitmap, $reading, $path) {
    $img = New-Object System.Drawing.Bitmap $bitmap
    $g = [System.Drawing.Graphics]::FromImage($img)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $font = New-Object System.Drawing.Font 'Segoe UI', 7
    $r = [int]$layoutData.radius + 3
    foreach ($led in $layoutData.leds) {
        $state = $reading.leds[$led.name].state
        $colour = switch ($state) { 'on' { 'Lime' } 'blinking' { 'Yellow' } default { 'Gray' } }
        $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::$colour), 1
        $g.DrawEllipse($pen, [int]$led.x - $r, [int]$led.y - $r, 2 * $r, 2 * $r)
        $label = $led.name -replace '^step', ''
        $g.DrawString($label, $font, (New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::$colour)), [int]$led.x - 6, [int]$led.y + $r + 1)
    }
    $g.DrawString((Format-Reading $reading), (New-Object System.Drawing.Font 'Segoe UI', 9), [System.Drawing.Brushes]::White, 4, 4)
    $img.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $img.Dispose()
}

if ($Find) {
    foreach ($bmp in (Get-Frames)) {
        $v = [CtekLedVision]::new($bmp)
        "background luma {0:N1}; bright spots (x, y, peak, halo colour):" -f $v.Background
        foreach ($s in $v.FindSpots([Math]::Max(40, $v.Background + 30), 4)) {
            $m = $v.Measure([int]$s[0], [int]$s[1], [int]$layoutData.radius)
            "  {0,3},{1,3}  peak {2,3:N0}  halo {3:N0},{4:N0},{5:N0}" -f $s[0], $s[1], $s[2], $m[1], $m[2], $m[3]
        }
        $bmp.Dispose()
    }
    return
}

$last = $null
do {
    try {
        $bitmaps = @(Get-Frames)
        $reading = Read-Leds $bitmaps
        if ($Annotate) { Save-Annotated $bitmaps[0] $reading $Annotate }
        $bitmaps | ForEach-Object { $_.Dispose() }
        $line = Format-Reading $reading
        $key = ($line -replace '^\S+ \S+  ', '')
        if ($Log) { ($reading | ConvertTo-Json -Depth 4 -Compress) | Add-Content -Path $Log }
        if (-not $Watch -or $key -ne $last) { if ($Json) { $reading | ConvertTo-Json -Depth 4 } else { $line } }
        $last = $key
    } catch {
        $msg = "{0}  no reading: {1}" -f (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'), $_.Exception.Message
        Write-Warning $msg
        if ($Log) { (@{ time = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'); error = $_.Exception.Message } | ConvertTo-Json -Compress) | Add-Content -Path $Log }
        if (-not $Watch) { exit 1 }
    }
    if ($Watch) { Start-Sleep -Seconds $Every }
} while ($Watch)
