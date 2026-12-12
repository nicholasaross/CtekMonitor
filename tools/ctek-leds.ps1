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
    [switch] $Discover,                                  # find the LED positions from the lit LEDs
    [switch] $SaveLayout,                                # with -Discover: write them to -Layout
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

// Finds the MXS 5.0's 14 LED positions in a picture from whichever LEDs are lit, by fitting a
// model of the front panel to the lit spots. The reference for the ESP32 firmware's version.
public class CtekLedDiscovery {
    public static readonly string[] Names = { "error", "power", "step1", "step2", "step3", "step4", "step5",
        "step6", "step7", "step8", "motorcycle", "car", "agm", "recond" };
    // LED centres on the panel, in the units of CTEK's product photo (step pitch ~27.4).
    public static readonly double[] MX = { 448, 448, 573, 600, 628, 655, 683, 710, 738, 765, 628, 656, 684, 711 };
    public static readonly double[] MY = { 434, 549, 443, 443, 443, 443, 443, 443, 443, 443, 563, 563, 563, 563 };
    public const double ModelPitch = (765.0 - 573.0) / 7.0;
    public const int Orange = 0, Green = 1, Red = 2, Unknown = -1;
    public const int DimStepLevel = 220;   // a step after a lit step reading this much counts as lit
    public const int MaxThreshold = 240;   // threshold ceiling, below step 7's 247-251
    public static readonly int[] MC = { Red, Green, Orange, Orange, Orange, Orange, Orange, Orange, Green, Green,
        Orange, Orange, Orange, Orange };

    public class Spot { public double X, Y; public int Area, Peak, Colour; public double GreenRatio; }

    public class Result {
        public bool Ok, Ambiguous;
        public string Message = "";
        public double[] X = new double[14], Y = new double[14];
        public int[] SpotFor = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };  // spot per LED, or -1
        public bool[] Lit = new bool[14];         // matched to a spot, or a step light too dim to make one
        public int DimLit;                        // how many of the latter
        public int[] Peaks = new int[14];
        public int[] RivalFor = new int[14];      // the best different placement's matches, for diagnosis
        public double RivalScore, BestScore;
        public int Matched, Threshold, Radius;
        public double Rms, PitchPx, RotationDeg;
        public List<Spot> Spots = new List<Spot>();
    }

    // Lit LED cores: connected pixels at or above satLevel. Colour from the halo around each.
    public static List<Spot> FindLitSpots(CtekLedVision v, int satLevel) {
        int w = v.Width, h = v.Height;
        var seen = new bool[w * h];
        var spots = new List<Spot>();
        var stack = new Stack<int>();
        for (int p0 = 0; p0 < w * h; p0++) {
            if (seen[p0] || v.Luma[p0] < satLevel) continue;
            double sx = 0, sy = 0; int area = 0; double peak = 0;
            stack.Push(p0); seen[p0] = true;
            while (stack.Count > 0) {
                int p = stack.Pop(); int x = p % w, y = p / w;
                sx += x; sy += y; area++; peak = Math.Max(peak, v.Luma[p]);
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        int q = yy * w + xx;
                        if (!seen[q] && v.Luma[q] >= satLevel) { seen[q] = true; stack.Push(q); }
                    }
            }
            if (area < 2 || area > 2500) continue;
            var s = new Spot { X = sx / area, Y = sy / area, Area = area, Peak = (int)peak, Colour = Unknown };
            double r0 = Math.Sqrt(area / Math.PI) + 1.5, r1 = r0 + 4;
            double sr = 0, sg = 0; int n = 0;
            for (int y = (int)(s.Y - r1); y <= (int)(s.Y + r1); y++)
                for (int x = (int)(s.X - r1); x <= (int)(s.X + r1); x++) {
                    if (x < 0 || y < 0 || x >= w || y >= h) continue;
                    double d = Math.Sqrt((x - s.X) * (x - s.X) + (y - s.Y) * (y - s.Y));
                    int q = y * w + x;
                    if (d < r0 || d > r1 || v.Luma[q] >= satLevel || v.Luma[q] < v.Background + 20) continue;
                    sr += v.R[q]; sg += v.G[q]; n++;
                }
            if (n >= 5 && sr > 0) {
                s.GreenRatio = sg / sr;
                s.Colour = s.GreenRatio >= 0.9 ? Green : s.GreenRatio >= 0.45 ? Orange : Red;
            }
            spots.Add(s);
        }
        // A lit LED can break into fragments (JPEG blocks, a soft focus): merge spots closer
        // together than their sizes allow for two separate LEDs. A fragment lies within one
        // diameter of the main piece's centre; two lit neighbours that don't touch are further
        // apart (as in the ESP32 firmware, where the "+ 3" gap alone merged neighbours).
        for (bool merged = true; merged; ) {
            merged = false;
            for (int i = 0; i < spots.Count && !merged; i++)
                for (int j = i + 1; j < spots.Count && !merged; j++) {
                    Spot a = spots[i], b = spots[j];
                    double ra = Math.Sqrt(a.Area / Math.PI), rb = Math.Sqrt(b.Area / Math.PI);
                    double d = Math.Sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y));
                    if (d >= ra + rb + 3 || d >= 2 * Math.Max(ra, rb)) continue;
                    int area = a.Area + b.Area;
                    a.X = (a.X * a.Area + b.X * b.Area) / area; a.Y = (a.Y * a.Area + b.Y * b.Area) / area;
                    if (b.Area > a.Area) { a.Colour = b.Colour; a.GreenRatio = b.GreenRatio; }
                    a.Area = area; a.Peak = Math.Max(a.Peak, b.Peak);
                    spots.RemoveAt(j); merged = true;
                }
        }
        spots.Sort((a, b) => b.Area.CompareTo(a.Area));
        if (spots.Count > 24) spots.RemoveRange(24, spots.Count - 24);
        return spots;
    }

    static bool ColourFits(int spot, int model) {
        if (spot == Unknown) return true;
        if (model == Green) return spot == Green;
        return spot != Green;   // orange and red look alike in a bloomed halo
    }

    // Assigns spots to projected model points within tol; returns matched count.
    static int Assign(List<Spot> spots, double[] px, double[] py, double tol, int[] spotFor, out double sq, out int colour) {
        var pairs = new List<double[]>();
        for (int k = 0; k < spots.Count; k++)
            for (int m = 0; m < 14; m++) {
                double dx = spots[k].X - px[m], dy = spots[k].Y - py[m], d = Math.Sqrt(dx * dx + dy * dy);
                if (d < tol) pairs.Add(new double[] { d, k, m });
            }
        pairs.Sort((a, b) => a[0].CompareTo(b[0]));
        for (int m = 0; m < 14; m++) spotFor[m] = -1;
        var used = new bool[spots.Count];
        int matched = 0; sq = 0; colour = 0;
        foreach (var p in pairs) {
            int k = (int)p[1], m = (int)p[2];
            if (used[k] || spotFor[m] >= 0) continue;
            used[k] = true; spotFor[m] = k; matched++; sq += p[0] * p[0];
            colour += ColourFits(spots[k].Colour, MC[m]) ? (spots[k].Colour == Unknown ? 0 : 1) : -2;
        }
        return matched;
    }

    // Steps light cumulatively: count lit steps whose previous step isn't lit.
    static int StepGaps(int[] spotFor) {
        int gaps = 0;
        for (int s = 3; s <= 9; s++) if (spotFor[s] >= 0 && spotFor[s - 1] < 0) gaps++;
        return gaps;
    }

    static double Score(int matched, int gaps, int colour) { return matched * 10 - gaps * 6 + colour; }

    public static Result Discover(CtekLedVision v, int satLevel, double minPitch, double maxPitch) {
        var r = new Result();
        r.Spots = FindLitSpots(v, satLevel);
        var spots = r.Spots;
        if (spots.Count < 2) { r.Message = "fewer than 2 lit LEDs found"; return r; }
        // Pass 1 finds the best placement; pass 2 finds the best that puts one of the LEDs it found
        // lit more than half a spacing elsewhere. If that scores as well, the picture doesn't pin
        // the panel down.
        double bestScore = double.MinValue, bestSq = 0, rivalScore = double.MinValue;
        double[] bestZ = null, bestPx = new double[14], bestPy = new double[14];
        var bestFor = new int[14];
        var px = new double[14]; var py = new double[14]; var spotFor = new int[14];
        for (int pass = 1; pass <= 2; pass++)
            for (int i = 0; i < spots.Count; i++)
                for (int j = 0; j < spots.Count; j++) {
                    if (i == j) continue;
                    double sdx = spots[j].X - spots[i].X, sdy = spots[j].Y - spots[i].Y;
                    for (int a = 0; a < 14; a++)
                        for (int b = 0; b < 14; b++) {
                            if (a == b) continue;
                            double mdx = MX[b] - MX[a], mdy = MY[b] - MY[a];
                            double den = mdx * mdx + mdy * mdy;
                            // z = (spot vector) / (model vector), as complex numbers: scale and rotation
                            double zr = (sdx * mdx + sdy * mdy) / den, zi = (sdy * mdx - sdx * mdy) / den;
                            double pitch = Math.Sqrt(zr * zr + zi * zi) * ModelPitch;
                            if (pitch < minPitch || pitch > maxPitch) continue;
                            for (int m = 0; m < 14; m++) {
                                double qx = MX[m] - MX[a], qy = MY[m] - MY[a];
                                px[m] = spots[i].X + zr * qx - zi * qy;
                                py[m] = spots[i].Y + zr * qy + zi * qx;
                            }
                            double sq; int colour;
                            int matched = Assign(spots, px, py, 0.33 * pitch, spotFor, out sq, out colour);
                            double score = Score(matched, StepGaps(spotFor), colour);
                            if (pass == 1) {
                                if (score > bestScore || score == bestScore && sq < bestSq) {
                                    bestScore = score; bestSq = sq; Array.Copy(spotFor, bestFor, 14);
                                    Array.Copy(px, bestPx, 14); Array.Copy(py, bestPy, 14);
                                    bestZ = new double[] { zr, zi, spots[i].X, spots[i].Y, MX[a], MY[a] };
                                }
                            } else if (score > rivalScore) {
                                double far = 0;
                                for (int m = 0; m < 14; m++)
                                    if (bestFor[m] >= 0)
                                        far = Math.Max(far, Math.Sqrt(Math.Pow(px[m] - bestPx[m], 2) + Math.Pow(py[m] - bestPy[m], 2)));
                                if (far > 0.5 * pitch) { rivalScore = score; Array.Copy(spotFor, r.RivalFor, 14); }
                            }
                        }
                }
        if (bestZ == null) { r.Message = "no fit with a plausible LED spacing"; return r; }
        Array.Copy(bestFor, r.SpotFor, 14);
        r.Matched = 0;
        for (int m = 0; m < 14; m++) if (r.SpotFor[m] >= 0) r.Matched++;
        r.Ambiguous = rivalScore >= bestScore;
        r.RivalScore = rivalScore; r.BestScore = bestScore;
        Refine(r, bestZ);
        r.PitchPx = Math.Sqrt(Math.Pow(r.X[9] - r.X[2], 2) + Math.Pow(r.Y[9] - r.Y[2], 2)) / 7;
        r.RotationDeg = Math.Atan2(r.Y[9] - r.Y[2], r.X[9] - r.X[2]) * 180 / Math.PI;
        // Brightness at every position. Step 7 is a yellow-green LED whose centre doesn't saturate
        // (247-251 on 2026-12-12, against 250-255 for the others), so it may make no spot. A step
        // light after a lit step that reads at least DimStepLevel (well above the ~165 an unlit step
        // beside a lit one glows) still counts as lit.
        r.Radius = Math.Max(2, Math.Min(6, (int)Math.Round(0.25 * r.PitchPx)));
        for (int m = 0; m < 14; m++) {
            r.Peaks[m] = (int)Math.Round(v.Measure((int)Math.Round(r.X[m]), (int)Math.Round(r.Y[m]), r.Radius)[0]);
            r.Lit[m] = r.SpotFor[m] >= 0;
        }
        for (int m = 3; m <= 9; m++)
            if (!r.Lit[m] && r.Lit[m - 1] && r.Peaks[m] >= DimStepLevel) { r.Lit[m] = true; r.DimLit++; }
        // Lit LEDs against unlit ones sets the threshold. Unlit LEDs' glow from lit neighbours
        // varies over time, so sit nearer the lit level, but no higher than MaxThreshold (unless
        // the glow needs it), so that step 7 reads lit even if it isn't lit in this picture.
        int minLit = 999, maxUnlit = 0;
        for (int m = 0; m < 14; m++) {
            int x = (int)Math.Round(r.X[m]), y = (int)Math.Round(r.Y[m]);
            bool inside = x >= 0 && y >= 0 && x < v.Width && y < v.Height;
            if (r.Lit[m]) minLit = Math.Min(minLit, r.Peaks[m]);
            else if (inside) maxUnlit = Math.Max(maxUnlit, r.Peaks[m]);
        }
        int ceiling = Math.Min(245, Math.Max(MaxThreshold, maxUnlit + 5));
        r.Threshold = minLit > maxUnlit + 10
            ? Math.Max(215, Math.Min(ceiling, (int)Math.Round(maxUnlit + 0.75 * (minLit - maxUnlit)))) : 235;
        if (r.Matched < 3) r.Message = "only " + r.Matched + " LEDs matched; need 3 or more";
        else if (r.Ambiguous) r.Message = "ambiguous: another placement fits equally well";
        else if (r.SpotFor[1] < 0) r.Message = "power LED not found; check the result";
        else { r.Ok = true; r.Message = "ok"; }
        if (minLit <= maxUnlit + 10) r.Message += "; lit and unlit brightness overlap, threshold left at 235";
        if (r.DimLit > 0) r.Message += "; a step light too dim for a spot counted as lit";
        return r;
    }

    // Least-squares fit of the matched spots: affine when they span two dimensions (6 or more
    // matches and not all in one row), otherwise the similarity transform found by the search.
    static void Refine(Result r, double[] z) {
        var mx = new List<double>(); var my = new List<double>(); var sx = new List<double>(); var sy = new List<double>();
        for (int m = 0; m < 14; m++) if (r.SpotFor[m] >= 0) {
            mx.Add(MX[m]); my.Add(MY[m]); sx.Add(r.Spots[r.SpotFor[m]].X); sy.Add(r.Spots[r.SpotFor[m]].Y);
        }
        int n = mx.Count;
        double minY = double.MaxValue, maxY = double.MinValue;
        foreach (var yv in my) { minY = Math.Min(minY, yv); maxY = Math.Max(maxY, yv); }
        double[] ax = null, ay = null;
        if (n >= 4 && maxY - minY > 0.5 * ModelPitch) {
            ax = SolveAffine(mx, my, sx); ay = SolveAffine(mx, my, sy);
            if (ax == null || ay == null) { ax = null; ay = null; }
        }
        double sq = 0;
        for (int m = 0; m < 14; m++) {
            if (ax != null) {
                r.X[m] = ax[0] * MX[m] + ax[1] * MY[m] + ax[2];
                r.Y[m] = ay[0] * MX[m] + ay[1] * MY[m] + ay[2];
            } else {
                double qx = MX[m] - z[4], qy = MY[m] - z[5];
                r.X[m] = z[2] + z[0] * qx - z[1] * qy;
                r.Y[m] = z[3] + z[0] * qy + z[1] * qx;
            }
            if (r.SpotFor[m] >= 0) {
                var s = r.Spots[r.SpotFor[m]];
                sq += Math.Pow(s.X - r.X[m], 2) + Math.Pow(s.Y - r.Y[m], 2);
            }
        }
        r.Rms = n > 0 ? Math.Sqrt(sq / n) : 0;
    }

    // Least squares for t = a*x + b*y + c.
    static double[] SolveAffine(List<double> x, List<double> y, List<double> t) {
        double[,] A = new double[3, 4];
        for (int i = 0; i < x.Count; i++) {
            double[] row = { x[i], y[i], 1 };
            for (int p = 0; p < 3; p++) {
                for (int q = 0; q < 3; q++) A[p, q] += row[p] * row[q];
                A[p, 3] += row[p] * t[i];
            }
        }
        for (int c = 0; c < 3; c++) {          // Gauss-Jordan with partial pivoting
            int piv = c;
            for (int rr = c + 1; rr < 3; rr++) if (Math.Abs(A[rr, c]) > Math.Abs(A[piv, c])) piv = rr;
            for (int k = 0; k < 4; k++) { double tmp = A[c, k]; A[c, k] = A[piv, k]; A[piv, k] = tmp; }
            if (Math.Abs(A[c, c]) < 1e-9) return null;
            for (int rr = 0; rr < 3; rr++) {
                if (rr == c) continue;
                double f = A[rr, c] / A[c, c];
                for (int k = c; k < 4; k++) A[rr, k] -= f * A[c, k];
            }
        }
        return new double[] { A[0, 3] / A[0, 0], A[1, 3] / A[1, 1], A[2, 3] / A[2, 2] };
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
        # Steps 7 and 8, the dimmer yellow-green lights, can have their own threshold (the ESP32's
        # dim_threshold, copied into the layout as minPeakDim).
        $minPeak = if (($led.name -in @('step7', 'step8')) -and $layoutData.minPeakDim) { $layoutData.minPeakDim } else { $layoutData.minPeak }
        foreach ($v in $visions) {
            $m = $v.Measure([int]$led.x, [int]$led.y, [int]$layoutData.radius)
            $peaks += [Math]::Round($m[0])
            $lit = $m[0] -ge [Math]::Max($minPeak, $v.Background + $layoutData.minAboveBackground)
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

if ($Discover) {
    $bmp = @(Get-Frames)[0]
    $v = [CtekLedVision]::new($bmp)
    $r = [CtekLedDiscovery]::Discover($v, 245, 5, 80)
    "{0}: {1} of 14 LEDs matched to {2} lit spots, fit error {3:N1} px, LED spacing {4:N1} px, rotation {5:N1} deg, threshold {6}, radius {7}" -f `
        $r.Message, $r.Matched, $r.Spots.Count, $r.Rms, $r.PitchPx, $r.RotationDeg, $r.Threshold, $r.Radius
    for ($m = 0; $m -lt 14; $m++) {
        $k = $r.SpotFor[$m]
        $spot = if ($k -ge 0) { $s = $r.Spots[$k]; "lit spot at {0:N1},{1:N1} (colour {2})" -f $s.X, $s.Y, @('orange', 'green', 'red')[[Math]::Max(0, $s.Colour)] }
                elseif ($r.Lit[$m]) { 'lit, too dim for a spot' } else { 'not lit' }
        "  {0,-10} {1,6:N1},{2,6:N1}  peak {3,3}  {4}" -f [CtekLedDiscovery]::Names[$m], $r.X[$m], $r.Y[$m], $r.Peaks[$m], $spot
    }
    $unused = for ($k = 0; $k -lt $r.Spots.Count; $k++) { if ($r.SpotFor -notcontains $k) { "{0:N0},{1:N0}" -f $r.Spots[$k].X, $r.Spots[$k].Y } }
    if ($unused) { "  lit spots not explained by the panel: $($unused -join '; ')" }
    if ($r.Matched -ge 3) {   # use the found positions for -Annotate; write them only with -SaveLayout
        $layoutData.radius = $r.Radius
        $layoutData.minPeak = $r.Threshold
        $layoutData.PSObject.Properties.Remove('minPeakDim')   # it belonged to the ESP32's tuned exposure
        $layoutData.description = "CTEK MXS 5.0 LED positions in the ESP32 camera's snapshot, found by ctek-leds.ps1 -Discover on $(Get-Date -Format 'yyyy-MM-dd HH:mm') from $($r.Matched) lit LEDs (fit error $([Math]::Round($r.Rms, 1)) px)."
        for ($m = 0; $m -lt 14; $m++) {
            $led = $layoutData.leds | Where-Object name -eq ([CtekLedDiscovery]::Names[$m])
            $led.x = [int][Math]::Round($r.X[$m]); $led.y = [int][Math]::Round($r.Y[$m])
        }
    }
    if ($SaveLayout) {
        if (-not $r.Ok) { throw "not saving the layout: $($r.Message)" }
        $layoutData | ConvertTo-Json -Depth 4 | Set-Content -Path $Layout -Encoding utf8NoBOM
        "saved to $Layout"
    }
    if ($Annotate) { Save-Annotated $bmp (Read-Leds @($bmp)) $Annotate }
    $bmp.Dispose()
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
