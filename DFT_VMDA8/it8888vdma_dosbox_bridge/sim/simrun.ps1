param([Parameter(Mandatory)][string]$Name, [int]$Seconds = 60, [int[]]$Shots = @(),
      [string]$DoomArgs = "", [int]$LagUs = 0, [switch]$Baseline, [switch]$AckWait, [switch]$SelfAck,
      [int]$StallMs = 0, [int]$StallEvery = 2000, [switch]$Music, [switch]$OplAllWrites, [int]$OplStatus = 6, [int]$OplLog = 0,
      [ValidateSet("doom", "duke3d", "rott")][string]$Game = "doom", [string]$Cycles = "30000", [int]$DspLog = 0)
# -Game duke3d / rott: that Apogee game instead of Doom, SB 2.0 effects + AdLib music on the sim
#         card (as -Music); configs written by ..\sb_games.ps1 and put back after the run
# -Music: Doom music on AdLib (snd_musicdevice 2), guest 388h-38Bh to the sim card's OPL at 8220h
#         (the PicoGUS SB build's OPL alias at base+0..3); config DOOMSBM.CFG written from DEFAULT.ORG
# -Baseline: DOSBox-X's own emulated SB 2.0 at 220h, [isa8888] off (speed reference)
# Doom on the SIMULATED card only.  Uses only the simulator-only DOSBox-X
# (built with ISA8888_NO_DRIVER: no driver code linked).  Before every launch
# the exe is searched for the driver's device path; any hit refuses the run.
# Settings come from a conf file written here, not from the command line.
$ErrorActionPreference = "Stop"
$S = Split-Path -Parent $MyInvocation.MyCommand.Path
$exe = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\SimOnly\dosbox-x.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
$txt = [Text.Encoding]::GetEncoding(28591).GetString($bytes)
foreach ($pat in @('\\.\IT8888', 'IT8888VDMA')) {
  if ($txt.IndexOf($pat, [StringComparison]::Ordinal) -ge 0) { throw "refused: '$pat' found in $exe" }
}
$u16 = [Text.Encoding]::Unicode.GetString($bytes)
if ($u16.IndexOf('IT8888VDMA', [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "refused: UTF-16 device name found" }
if ($txt.IndexOf('simulator-only build', [StringComparison]::Ordinal) -lt 0) { throw "refused: not the simulator-only build" }
$out = Join-Path $S "runs\run-$Name"
New-Item -ItemType Directory -Force $out | Out-Null
$conf = Join-Path $out "sim.conf"
$sbtype = "none"; $sbbase = "2a0"; $isaon = "true"
if ($Game -ne "doom") { $Music = [switch]$true; $sbGame = $null }
$ports = if ($Music) { "220-22f,388-38b:8220" } else { "220-22f" }
$cfgName = "doomsb.cfg"
if ($Music -and $Game -eq "doom") {
  $doomDir = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test\doom"
  $cfgName = "DOOMSBM.CFG"
  (Get-Content (Join-Path $doomDir "DEFAULT.ORG")) `
    -replace '^(snd_sfxdevice\s+)\d+', '${1}3' -replace '^(snd_musicdevice\s+)\d+', '${1}2' `
    -replace '^(snd_sbport\s+)\d+', '${1}544' -replace '^(snd_sbirq\s+)\d+', '${1}5' `
    -replace '^(snd_sbdma\s+)\d+', '${1}1' | Set-Content -Encoding ascii (Join-Path $doomDir $cfgName)
}
$aw = if ($AckWait) { "true" } else { "false" }; $sa = if ($SelfAck) { "true" } else { "false" }
if ($Baseline) { $sbtype = "sb2"; $sbbase = "220"; $isaon = "false" }
$run = "doom -config $cfgName $DoomArgs"
if ($Game -ne "doom") {
  . (Join-Path $S "..\sb_games.ps1")
  $sbGame = Set-SbGameConfig -Game $Game -Tests "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
  "wrote $($sbGame.What)"
  $run = $sbGame.Commands -join "`r`n"
}
$cyc = if ($Cycles -match '^\d+$') { "fixed $Cycles" } else { $Cycles }
@"
[dosbox]
quit warning=false
[sdl]
output=direct3d
[mixer]
nosound=true
[log]
logfile=$out\dbx.log
[cpu]
core=dynamic
cputype=pentium
cycles=$cyc
[gus]
gus=false
[sblaster]
sbtype=$sbtype
sbbase=$sbbase
irq=5
dma=1
oplmode=none
[isa8888]
enabled=$isaon
backend=sim
card=sb
base=220
irq=5
dma=1
ports=$ports
sb lag us=$LagUs
sb self ack=$sa
sim ack wait=$aw
sim stall ms=$StallMs
sim stall every ms=$StallEvery
sb opl all writes=$(if ($OplAllWrites) { 'true' } else { 'false' })
sim opl status=$OplStatus
sb opl log=$OplLog
sb dsp log=$DspLog
sim wav=$out\sim
trace file=$out\trace.txt
[autoexec]
mount c "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test\doom"
c:
set BLASTER=A220 I5 D1 T3
$run
exit
"@ | Set-Content -Encoding ascii $conf
Add-Type -ReferencedAssemblies System.Drawing @"
using System; using System.Runtime.InteropServices; using System.Drawing;
public static class PW2 {
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  public static string Shot(IntPtr h, string path) {
    RECT r; GetClientRect(h, out r); int w = r.R - r.L, ht = r.B - r.T;
    if (w <= 0 || ht <= 0) return "no client area";
    using (var bmp = new Bitmap(w, ht)) { using (var g = Graphics.FromImage(bmp)) { var dc = g.GetHdc(); PrintWindow(h, dc, 3); g.ReleaseHdc(dc); }
      int n = 0, lit = 0;
      for (int y = 0; y < ht; y += 4) for (int x = 0; x < w; x += 4) { var c = bmp.GetPixel(x, y); n++; if (c.R + c.G + c.B > 60) lit++; }
      bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
      return String.Format("{0}x{1} lit {2:F1}%", w, ht, 100.0 * lit / n); }
  }
}
"@
$p = Start-Process -FilePath $exe -ArgumentList "-conf `"$conf`"" -WorkingDirectory (Split-Path $exe) -PassThru
"started simulator-only DOSBox-X pid $($p.Id)"
$t0 = Get-Date
foreach ($s in $Shots) {
  while (((Get-Date) - $t0).TotalSeconds -lt $s) { Start-Sleep -Milliseconds 200 }
  $p.Refresh(); if ($p.HasExited) { "exited"; break }
  "t=$s " + [PW2]::Shot($p.MainWindowHandle, "$out\shot-$s.png")
}
while (((Get-Date) - $t0).TotalSeconds -lt $Seconds -and -not $p.HasExited) { Start-Sleep -Milliseconds 500; $p.Refresh() }
# Close the window like a person would (quit warning=false above: no "a program is still
# running" dialog, which made the 13:56 runs end in the kill with no exit report), then
# wait up to 60 s for DOSBox-X to write its exit report.  Kill only as a last resort.
if (-not $p.HasExited) {
  $p.CloseMainWindow() | Out-Null
  $tc = Get-Date
  while (-not $p.HasExited -and ((Get-Date) - $tc).TotalSeconds -lt 60) { Start-Sleep -Milliseconds 500; $p.Refresh() }
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; "FORCE-KILLED after 60 s: DOSBox-X did not close, so there is no exit report (the sim WAVs still compare)" }
  else { "closed the window at the time limit; DOSBox-X exited by itself" }
} else { "DOSBox-X exited by itself (the game quit)" }
"done after $([int]((Get-Date) - $t0).TotalSeconds) s"
if ($Game -ne "doom") { Restore-SbGameConfig $sbGame }
if (Test-Path "$out\dbx.log") { Select-String "$out\dbx.log" -Pattern '^ISA8888: (SB|AdLib|port access|\d+ port reads|SIM card speaker)' | Where-Object { $_.Line -notmatch $(if ($DspLog -gt 0) { '^ISA8888: SB OPL [0-9]' } else { '^ISA8888: SB (OPL|DSP) [0-9]' }) } | ForEach-Object { $_.Line } }
