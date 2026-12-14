# Music/effects balance from line-in recordings, and ONE card mixer voice
# value (04h) for every program (2026-12-13).
#
#   .\levels.ps1                     # every <prog>-music.wav + <prog>-sfx.wav pair here
#   .\levels.ps1 -Dir D:\caps -Voice 0xAA
#
# Record each program twice with audiocap.exe, at one fixed Windows Line In
# level: music only (run_test.ps1 -Program X -NoSfx) and effects only
# (-MusicVol 0), as <prog>-music.wav and <prog>-sfx.wav.  Doom, Duke3D, ROTT.
#
# Per file: the K-weighted loudness (ITU-R BS.1770 pre-filter, 48 kHz) of the
# active part: 400 ms blocks above -60 dBFS, then the BS.1770 relative gate
# (blocks within 10 dB of the ungated mean).  Plain RMS of the loudest third of
# 1 s windows and the peak are shown too.
#
# The recommendation: the card's mixer 04h scales only the effects (PCM); FM
# (26h) is at FFh already and the games' music is at its maximum, so the
# effects are the only thing that moves.  v4.1.1 firmware (sbdsp.cpp): a 04h
# nibble n becomes the 5-bit index (n<<1)|(n>>3) into a -1.5 dB table, so one
# nibble step (88h, 99h, AAh ...) is 3.0 dB.  The value picked makes the worst
# |effects - music| across the programs smallest (ties: nearest the current).
# Only equal-nibble values (both channels the same) are considered.
param(
    [string]$Dir = (Split-Path -Parent $MyInvocation.MyCommand.Path),
    [int]$Voice = 0xAA,     # the 04h value the recordings were made with
    [switch]$Quiet,
    # What-if: game-side level changes not yet recorded, in dB per program, e.g.
    #   -MusicGain "duke=+2.1,rott=+2.1"  -SfxGain "doom=+5.5"
    # (a guess for each game's own volume step; the table then also shows the
    # best single 04h value with these applied).
    [string]$MusicGain = "",
    [string]$SfxGain = ""
)
$ErrorActionPreference = "Stop"

Add-Type -Language CSharp -TypeDefinition @"
using System; using System.IO; using System.Collections.Generic;
public static class LevelsWav {
    // returns { kGated dBFS, rmsLoudestThird dBFS, peak dBFS, activeSeconds, totalSeconds }
    public static double[] Measure(string path) {
        byte[] b = File.ReadAllBytes(path);
        int pos = 12, ch = 0, rate = 0, bits = 0, dataOff = -1, dataLen = 0;
        while (pos + 8 <= b.Length) {
            string id = System.Text.Encoding.ASCII.GetString(b, pos, 4);
            int len = BitConverter.ToInt32(b, pos + 4);
            if (id == "fmt ") { ch = BitConverter.ToInt16(b, pos + 10); rate = BitConverter.ToInt32(b, pos + 12); bits = BitConverter.ToInt16(b, pos + 22); }
            if (id == "data") { dataOff = pos + 8; dataLen = Math.Min(len, b.Length - dataOff); break; }
            pos += 8 + len + (len & 1);
        }
        if (dataOff < 0 || bits != 16 || ch < 1) throw new Exception(path + ": not a 16-bit PCM wav");
        if (rate != 48000) throw new Exception(path + ": " + rate + " Hz; the K filter here is for 48000 Hz (audiocap's rate)");
        int n = dataLen / (2 * ch);
        double[] m = new double[n];
        for (int i = 0; i < n; i++) {
            double s = 0; for (int c = 0; c < ch; c++) s += BitConverter.ToInt16(b, dataOff + 2 * (i * ch + c));
            m[i] = s / ch / 32768.0;
        }
        // BS.1770 K-weighting, 48 kHz coefficients
        double[] k = Biquad(Biquad(m, 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585),
                            1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621);
        double peak = 0; foreach (double v in m) peak = Math.Max(peak, Math.Abs(v));
        // 400 ms blocks, 75% overlap
        int blk = rate * 4 / 10, hop = blk / 4;
        List<double> zs = new List<double>();
        for (int s = 0; s + blk <= n; s += hop) { double z = 0; for (int i = s; i < s + blk; i++) z += k[i] * k[i]; zs.Add(z / blk); }
        double absGate = Math.Pow(10, -60 / 10.0);
        List<double> act = zs.FindAll(z => z > absGate);
        double kg = double.NegativeInfinity;
        if (act.Count > 0) {
            double mean = 0; foreach (double z in act) mean += z; mean /= act.Count;
            double rel = mean * Math.Pow(10, -10 / 10.0);
            double sum = 0; int cnt = 0; foreach (double z in act) if (z > rel) { sum += z; cnt++; }
            kg = 10 * Math.Log10(sum / cnt);
        }
        // plain RMS, 1 s windows above -50 dBFS, median of the loudest third
        List<double> secs = new List<double>();
        for (int s = 0; s + rate <= n; s += rate) { double z = 0; for (int i = s; i < s + rate; i++) z += m[i] * m[i]; double d = 10 * Math.Log10(z / rate + 1e-20); if (d > -50) secs.Add(d); }
        secs.Sort();
        double third = double.NegativeInfinity;
        if (secs.Count > 0) { int t = Math.Max(1, secs.Count / 3); List<double> top = secs.GetRange(secs.Count - t, t); third = top[top.Count / 2]; }
        return new double[] { kg, third, 20 * Math.Log10(peak + 1e-20), secs.Count, (double)n / rate };
    }
    static double[] Biquad(double[] x, double b0, double b1, double b2, double a1, double a2) {
        double[] y = new double[x.Length]; double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (int i = 0; i < x.Length; i++) { double o = b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x[i]; y2 = y1; y1 = o; y[i] = o; }
        return y;
    }
}
"@

$pairs = @()
foreach ($mf in @(Get-ChildItem -Path $Dir -Filter "*-music.wav" | Sort-Object Name)) {
    $prog = $mf.Name -replace '-music\.wav$', ''
    $sf = Join-Path $Dir "$prog-sfx.wav"
    if (-not (Test-Path $sf)) { "skipped $($mf.Name): no $prog-sfx.wav"; continue }
    $pairs += [pscustomobject]@{ Prog = $prog; Music = $mf.FullName; Sfx = $sf }
}
if (-not $pairs) { "No <prog>-music.wav + <prog>-sfx.wav pairs in $Dir."; exit 1 }

$nib = $Voice -band 0x0F
if (($Voice -shr 4) -ne $nib) { "-Voice $('{0:X2}' -f $Voice): both nibbles must be the same here."; exit 2 }
function NibDb([int]$n) { 3.0 * $n }   # (n<<1)|(n>>3) steps of 1.5 dB: 2 table steps a nibble (15 -> 31 is +1.5 more; ignored)

"Recordings in $Dir (made at mixer 04h = $('{0:X2}' -f $Voice)h); K = BS.1770 K-weighted gated loudness"
""
"{0,-10} {1,9} {2,9} {3,10} {4,9} {5,9} {6,10} {7,8}" -f "program", "music K", "sfx K", "sfx-music", "music RMS", "sfx RMS", "sfx-music", "active"
$rows = @()
foreach ($p in $pairs) {
    $a = [LevelsWav]::Measure($p.Music); $b = [LevelsWav]::Measure($p.Sfx)
    $d = $b[0] - $a[0]
    $rows += [pscustomobject]@{ Prog = $p.Prog; MusicK = $a[0]; SfxK = $b[0]; Diff = $d }
    "{0,-10} {1,9:N1} {2,9:N1} {3,10:+0.0;-0.0;0.0} {4,9:N1} {5,9:N1} {6,10:+0.0;-0.0;0.0} {7,8}" -f $p.Prog, $a[0], $b[0], $d, $a[1], $b[1], ($b[1] - $a[1]), ("{0}/{1} s" -f [int][Math]::Min($a[3], $b[3]), [int][Math]::Min($a[4], $b[4]))
    if (-not $Quiet) { "{0,-10} peaks: music {1:N1}, effects {2:N1} dBFS" -f "", $a[2], $b[2] }
}
""
# every equal-nibble 04h value: effects move by 3 dB a nibble from the recorded one
function Get-GainMap([string]$t) {
    $m = @{}
    foreach ($kv in @($t -split ',' | Where-Object { $_.Trim() })) {
        $k, $v = $kv -split '=', 2
        if ($null -eq $v -or -not ($v.Trim() -as [double] -ne $null)) { throw "what-if '$kv': give program=dB, e.g. duke=+2.1" }
        $m[$k.Trim()] = [double]$v.Trim()
    }
    $m
}
function Show-Best($rows, [string]$title) {
    $best = $null
    foreach ($n in 0..15) {
        $shift = (NibDb $n) - (NibDb $nib)
        $worst = ($rows | ForEach-Object { [Math]::Abs($_.Diff + $shift) } | Measure-Object -Maximum).Maximum
        if ($null -eq $best -or $worst -lt $best.Worst - 1e-9 -or ([Math]::Abs($worst - $best.Worst) -lt 1e-9 -and [Math]::Abs($n - $nib) -lt [Math]::Abs($best.N - $nib))) {
            $best = [pscustomobject]@{ N = $n; Shift = $shift; Worst = $worst } }
    }
    $v = $best.N * 17
    "$title"
    "Recommended card mixer 04h (voice): {0:X2}h = {1} (effects {2:+0.0;-0.0;0.0} dB against {3:X2}h); worst music/effects imbalance left {4:N1} dB" -f $v, $v, $best.Shift, $Voice, $best.Worst
    foreach ($r in $rows) { "  {0,-10} effects minus music after: {1,6:+0.0;-0.0;0.0} dB (with no 04h change {2,5:+0.0;-0.0;0.0})" -f $r.Prog, ($r.Diff + $best.Shift), $r.Diff }
    $script:lastBest = $best
}
Show-Best $rows "As recorded:"
$v = $script:lastBest.N * 17
$mg = Get-GainMap $MusicGain; $sg = Get-GainMap $SfxGain
if ($mg.Count -or $sg.Count) {
    foreach ($k in @($mg.Keys) + @($sg.Keys)) { if (-not ($rows | Where-Object Prog -eq $k)) { "what-if: no recordings of '$k' (ignored)" } }
    $rw = @($rows | ForEach-Object {
        $m = if ($mg.ContainsKey($_.Prog)) { $mg[$_.Prog] } else { 0.0 }
        $f = if ($sg.ContainsKey($_.Prog)) { $sg[$_.Prog] } else { 0.0 }
        [pscustomobject]@{ Prog = $_.Prog; MusicK = $_.MusicK + $m; SfxK = $_.SfxK + $f; Diff = $_.Diff + $f - $m } })
    ""
    $desc = @(); foreach ($r in $rw) { $m = if ($mg.ContainsKey($r.Prog)) { $mg[$r.Prog] } else { 0 }; $f = if ($sg.ContainsKey($r.Prog)) { $sg[$r.Prog] } else { 0 }; if ($m -or $f) { $desc += ("{0} music {1:+0.0;-0.0;0} effects {2:+0.0;-0.0;0}" -f $r.Prog, $m, $f) } }
    Show-Best $rw ("What-if (predicted, not recorded): " + ($desc -join '; ') + " dB:")
    $v = $script:lastBest.N * 17
}
""
"Positive = effects louder.  Steps are 3 dB, so anything within 1.5 dB is as level as 04h can make it."
"Set it in testkit\cards\<card>.psd1 Levels.MixerVoice (or try it once with dev_sb.ps1 -MixerVoice $v)."
