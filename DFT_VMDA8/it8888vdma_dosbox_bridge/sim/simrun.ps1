param([Parameter(Mandatory)][string]$Name, [int]$Seconds = 60, [int[]]$Shots = @(),
      [string]$DoomArgs = "", [int]$LagUs = 0, [switch]$Baseline, [switch]$AckWait, [switch]$SelfAck,
      [int]$StallMs = 0, [int]$StallEvery = 2000, [switch]$Music, [switch]$OplAllWrites, [int]$OplStatus = 6, [int]$OplLog = 0,
      [ValidateSet("doom", "duke3d", "rott")][string]$Game = "doom", [string]$Cycles = "30000", [int]$DspLog = 0,
      [string]$Program = "", [string]$Card = "sb20-picogus", [switch]$DryRun)
# -Program <name>: any program profile in ..\testkit\programs (doom, duke3d, rott, st3,
#         secondreality ...) on the card profile -Card (..\testkit\cards; the simulator models
#         SB cards only).  Ports, IRQ/DMA, BLASTER, the program's config, start commands and
#         manual steps come from the profiles; configs are put back after the run; the pass
#         checks (testkit.ps1 Test-TestRun) are printed at the end.  run_test.ps1 -Sim calls this.
# -Game duke3d / rott: the same as -Program duke3d / rott (kept for old command lines)
# -DryRun: write the conf and print it, start nothing, change no program config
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
if (-not $Program) { $Program = $Game }
. (Join-Path $S "..\testkit\testkit.ps1")
$cardP = Get-TestCard $Card
if ($cardP.Kind -ne "sb" -or -not $cardP.SimRunner) { throw "the simulator models Sound Blaster cards only; card $Card is '$($cardP.Kind)'" }
$progP = Get-TestProgram $Program
if ($Program -ne "doom") {
  $Music = [switch]$true
  if (-not $PSBoundParameters.ContainsKey('Cycles') -and $progP.Cycles) { $Cycles = $progP.Cycles }
}
$ports = if ($Music) { $cardP.Ports } else { ($cardP.Ports -split ',')[0] }
$cbase = $cardP.Base; $cirq = $cardP.Irq; $cdma = $cardP.Dma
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
$tk = Start-TestProgram -Program $progP -Card $cardP -Tests "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test" -DryRun:$DryRun
if ($Program -ne "doom") {
  if ($tk.Native) { throw "$($progP.Title) on a '$($cardP.Kind)' card runs only in the card runner" }
  $tk.What
  $run = $tk.Commands -join "`r`n"
  foreach ($st in $tk.Steps) { "step for you: $st" }
}
# the program's own DOSBox-X settings ("section key" = value), e.g. dos ems
$extra = ""
foreach ($k in @($tk.Dosbox.Keys)) { $sk = $k -split ' ', 2; $extra += "[$($sk[0])]`r`n$($sk[1])=$($tk.Dosbox[$k])`r`n" }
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
base=$cbase
irq=$cirq
dma=$cdma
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
$extra[autoexec]
mount c "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test\doom"
c:
set BLASTER=$($cardP.Blaster)
$run
exit
"@ | Set-Content -Encoding ascii $conf
if ($DryRun) {
  "DRY RUN: $conf written (below); DOSBox-X not started, no program config changed"
  Get-Content $conf
  Stop-TestProgram $tk
  return
}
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
Stop-TestProgram $tk
if (Test-Path "$out\dbx.log") { Select-String "$out\dbx.log" -Pattern '^ISA8888: (SB|AdLib|port access|\d+ port reads|SIM card speaker|SIM ring offset)' | Where-Object { $_.Line -notmatch $(if ($DspLog -gt 0) { '^ISA8888: SB OPL [0-9]' } else { '^ISA8888: SB (OPL|DSP) [0-9]' }) } | ForEach-Object { $_.Line } }
if (-not $Baseline -and (Test-Path "$out\dbx.log")) {
  ""
  "--- pass checks: $($progP.Title) on $($cardP.Name), simulator:"
  Test-TestRun -Lines @(Get-Content "$out\dbx.log" | Where-Object { $_ -match '^ISA8888:' }) -Card $cardP -Run $tk -Sim
}
