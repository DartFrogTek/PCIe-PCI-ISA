# One-click SB Doom test: PicoGUS in Sound Blaster mode behind the IT8888 ->
# DOSBox-X -> report.  The card setup is NOT done here: run dev_sb_setup.ps1
# once after a full power-on first (it writes the boot marker "<boot> sb").
#
#   .\dev_sb.ps1                 # Doom, SB sound effects (220h, IRQ 5, DMA 1), no music
#   .\dev_sb.ps1 -Music          # + music on DOSBox-X's emulated OPL at 388h (AdLib; muted on card runs)
#   .\dev_sb.ps1 -CardOpl        # + music on the PicoGUS's own OPL: AdLib 388h-38Bh to real 8220h-8223h
#                                #   (the SB build decodes OPL at its base+0..3, inside the proven SB
#                                #   window; no new IT8888 window).  Doom snd_musicdevice 2 (AdLib).
#                                #   UNPROVEN: run sb-step-test 8, 9, 10 and 7 session=1 opl= first.
#   .\dev_sb.ps1 -Game duke3d   # Duke Nukem 3D shareware instead of Doom: SB 2.0 effects + AdLib
#   .\dev_sb.ps1 -Game rott     #   music on the card (as -CardOpl); Rise of the Triad shareware.
#                                #   Game configs written by sb_games.ps1 (and put back after).
#                                #   UNPROVEN: run sim\simrun.ps1 -Game first.
#   .\dev_sb.ps1 -Program st3   # any program profile in testkit\programs (doom, duke3d, rott, st3,
#                                #   secondreality ...) on the card profile -Card (testkit\cards,
#                                #   default sb20-picogus): ports, IRQ/DMA, BLASTER, bridge options,
#                                #   the program's config, commands and steps from the profiles;
#                                #   pass checks at the end of the report.  run_test.ps1 calls this.
#   .\dev_sb.ps1 -Segments       # the older segments (sb ring=false) instead of the session ring
#   .\dev_sb.ps1 -ArmViaDriver   # session ring armed with the driver's auto-init flag (feature 08h,
#                                #   isa8888 sb arm via driver=true): UNPROVEN on the card; default
#                                #   is the proven arm path on every driver (2026-12-14)
#   .\dev_sb.ps1 -NoMixerRestore # do not put the card's mixer index back to 82h after a game's
#                                #   mixer access mid-transfer (default: put back; proven 2026-12-14)
#   .\dev_sb.ps1 -TimeIrq        # session ring with guest IRQs from the host clock only
#                                #   (sb irq from card=false; default: the card's block IRQ)
#   .\dev_sb.ps1 -Lag            # session ring with a one-block delay: the card plays the
#                                #   game's data 11.5 ms later (isa8888 sb lag us=11520);
#                                #   more margin against Windows pausing DOSBox-X
#   .\dev_sb.ps1 -Emulated       # same Doom on DOSBox-X's own emulated SB 2.0: no card (A/B)
#   .\dev_sb.ps1 -NoDoom         # stop at the C:\> prompt
#   .\dev_sb.ps1 -KeepAspm       # leave the root port's ASPM as it is
#   .\dev_sb.ps1 -ReportOnly     # report from the last run's files, run nothing
#   .\dev_sb.ps1 -DryRun         # print what would run, touch nothing
#
# What the bridge does (core/isa8888_bridge.c, card=sb): DSP port I/O goes to
# the card; the guest's 8237 count/address are answered from DOSBox-X's own
# 8237 model, which the bridge advances by the sample clock (no DDMA-window
# reads); DSP 14h/1Ch/48h... arm the IT8888 channel through the driver's
# DDMA_ARM/START/FINISH (each settled by a config read, driver feature 2).
# Default since 2026-12-13 (sb ring=true): the channel is armed ONCE, right
# after Doom's first DSP 40h time constant, as an 8237 auto-init ring over a
# 32 KB host buffer, and finished only at exit; no DDMA call in between.
# -Segments: the older finish + arm per segment.  A card port access of 20 ms or more stops the bridge
# (channel finished, no more card access, silence).  The bridge refuses to
# start unless cfg5C = E3008340 and cfg60 = E4008220 (dev_sb_setup.ps1).
#
# SB 2.0 (DSP 2.01, BLASTER T3) for games: 8-bit mono only, single-cycle,
# auto-init and high-speed DMA (up to ~44 kHz), no SB Pro stereo and no SB Pro
# mixer: choose "Sound Blaster" (not Pro/16) in a game's setup.
param(
    [ValidateSet("doom", "duke3d", "rott")][string]$Game = "doom",
    [string]$Program = "",  # a program profile (testkit\programs); -Game X is -Program X
    [string]$Card = "sb20-picogus",  # a card profile (testkit\cards) of kind sb
    [string]$Cycles = "30000",
    [switch]$Music,         # music on DOSBox-X's emulated OPL (snd_musicdevice 2, AdLib)
    [switch]$CardOpl,       # music on the card's OPL: isa8888 ports=220-22f,388-38b:8220, DOSBox-X OPL off
    [switch]$OplAllWrites,  # with -CardOpl: isa8888 sb opl all writes=true (no skipping of unchanged OPL values; reads after writes stay)
    [int]$MusicVol = 8,     # Doom music_volume 0-15 (8 = DEFAULT.ORG, the stock default; 15 from 2026-12-13 to 12-14); Duke3D/ROTT MusicVolume 0-255 (default: the file's)
    [int]$SfxVol = 8,       # Doom sfx_volume 0-15; Duke3D/ROTT FXVolume 0-255 (default: the file's)
    [int]$MixerFm = -1,     # -CardOpl: card mixer 26h (FM volume) written once at start, card idle; -1 leave, 255 = FFh loudest
    [int]$MixerVoice = -1,  # card mixer 04h (voice volume) the same way; -1 leave
    [int]$OplLog = 0,
    [int]$DspLog = 0,       # log the game's first N DSP commands and resets (isa8888 sb dsp log; each line about 3 ms, so keep it small)       # -CardOpl: log the game's first N OPL writes to isa8888.log (slows startup; 0 = none)
    [string]$DoomArgs = "",  # extra Doom arguments, e.g. "-playdemo demo2" or "-warp 1 3"
    [switch]$NoSfx,         # music only, no SB DMA at all: Doom snd_sfxdevice 0 (with -CardOpl), Duke3D FXDevice 13, ROTT FXMode 0
    [switch]$Stereo,        # Duke3D/ROTT: SB Pro 2 stereo setup (sb_games.ps1 -Stereo), 11000 Hz a side; for card sbpro-picogus (2026-12-14)
    [int]$Rate = 0,         # the program profile's Rate variable (ST3 -m); 0 = its default (2026-12-14)
    [switch]$Ring,          # accepted for old command lines: the session ring is the default now
    [switch]$Segments,      # isa8888 sb ring=false
    [switch]$ArmViaDriver,  # isa8888 sb arm via driver=true (unproven driver auto-init arm)
    [switch]$TimeIrq,       # isa8888 sb irq from card=false
    [switch]$MixerRestore,  # no-op since 2026-12-14 00:50: sb mixer restore is the default (kept so old command lines work)
    [switch]$NoMixerRestore, # isa8888 sb mixer restore=false: IRQs from the clock while a game's mixer index is on the card (the old way)
    [switch]$Lag,           # isa8888 sb lag us=11520 (one 128-byte block at 11111 Hz)
    [switch]$Emulated,      # bridge off, DOSBox-X's emulated SB 2.0 on (no card access)
    [switch]$NoDoom,
    [switch]$KeepAspm,
    [switch]$ReportOnly,
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
if ($Program -and $PSBoundParameters.ContainsKey('Game')) { Write-Host "-Game or -Program, not both." -ForegroundColor Red; exit 2 }
if (-not $Program) { $Program = $Game }
. (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "testkit\testkit.ps1")
$cardP = Get-TestCard $Card
if ($cardP.Kind -ne "sb") { Write-Host "dev_sb.ps1 runs Sound Blaster cards; card $Card is '$($cardP.Kind)' (run_test.ps1 picks the runner)." -ForegroundColor Red; exit 2 }
$progP = Get-TestProgram $Program
if ($Program -ne "doom" -and -not $PSBoundParameters.ContainsKey('Cycles') -and $progP.Cycles) { $Cycles = $progP.Cycles }
# Other programs: the card's OPL is mapped (emulated OPL with -Emulated).
if ($Program -ne "doom") {
    if ($Emulated) { $Music = [switch]$true } else { $CardOpl = [switch]$true }
    $gameLevels = @{}
    if ($Program -in @("duke3d", "rott")) {
        # 2026-12-13: their own MusicVolume / FXVolume (0-255) and effects device off
        if ($PSBoundParameters.ContainsKey('MusicVol')) { $gameLevels.MusicVol = $MusicVol }
        if ($PSBoundParameters.ContainsKey('SfxVol'))   { $gameLevels.SfxVol = $SfxVol }
        if ($NoSfx) { $gameLevels.NoSfx = [switch]$true }
        if ($Stereo) { $gameLevels.Stereo = [switch]$true }
        # 2026-12-14: on an SB16 card profile (SbType 6) the games are set up as SB16
        # (sb_games.ps1 -Sb16: type 6, 16-bit, 16-bit DMA 1); NOT YET RUN
        if ([int]$cardP.SbType -eq 6) { $gameLevels.Sb16 = [switch]$true }
        foreach ($v in $gameLevels.Values) { if ($v -is [int] -and ($v -lt 0 -or $v -gt 255)) { Write-Host "-MusicVol/-SfxVol 0-255 for $Program" -ForegroundColor Red; exit 2 } }
        $MusicVol = 8; $SfxVol = 8; $NoSfx = [switch]$false   # the Doom checks below
    } elseif ($Stereo) {
        Write-Host "-Stereo: Duke3D and ROTT only." -ForegroundColor Red; exit 2
    } elseif ($NoSfx -or $PSBoundParameters.ContainsKey('MusicVol') -or $PSBoundParameters.ContainsKey('SfxVol')) {
        Write-Host "-NoSfx, -MusicVol and -SfxVol: Doom, Duke3D and ROTT only." -ForegroundColor Red; exit 2 }
    if ($DoomArgs) { Write-Host "-DoomArgs is Doom's." -ForegroundColor Red; exit 2 }
}

$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$cardMark = Join-Path (Split-Path -Parent $ctlDev) "sb-card-dirty.txt"  # as it8888ctl and dev_sb_setup.ps1
$dosbox = "C:\Users\Neptune\Documents\GitHub\dosbox-x\bin\x64\Release SDL2\dosbox-x.exe"
$t      = "C:\Users\Neptune\Documents\GitHub\dosbox-x\isa8888-test"
$conf   = Join-Path $t "sb-doom.conf"
$trace  = Join-Path $t "trace.txt"
$log    = Join-Path $t "isa8888.log"
$report = Join-Path $t $(if ($ReportOnly) { "report-only.txt" } else { "last-report.txt" })
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$doomDir = Join-Path $t "doom"
$gameName = $progP.Title
$tk = $null

$out = New-Object System.Collections.Generic.List[string]
# Run an it8888ctl program; stdout and stderr together as plain text.
# Windows PowerShell 5.1 makes each stderr line of a native program an error
# record under 2>&1, and $ErrorActionPreference = "Stop" then ends the script
# at once (2026-12-14 23:34: pgus_set_sb_mode_safe.ps1 stopped between two
# card writes on the tool's rule 6 warning).  Here only the exit code decides.
function Invoke-Native([string]$exe, [string[]]$a) {
    $ErrorActionPreference = "Continue"
    $o = & $exe @a 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } }
    return (($o | Out-String).TrimEnd())
}
function Say([string]$s) { Write-Host $s; $out.Add($s) }
function Finish {
    if ($DryRun) { Write-Host "`n(dry run: nothing was run, no report written)"; exit }
    $out | Set-Content -Encoding UTF8 $report
    if (-not $ReportOnly) { try { ($out -join "`r`n") | Set-Clipboard } catch {} }
    Write-Host ""
    Write-Host $(if ($ReportOnly) { "Report saved as $report" } else { "Report copied to clipboard, paste it to Claude.  (Also saved as $report)" })
    exit
}
function Stamp([string]$path) { (Get-Item $path).LastWriteTime.ToString("yyyyMMdd-HHmmss") }
function Write-Report {
    Say ""
    Say "--- isa8888.log, ISA8888 and Sound Blaster lines:"
    if (Test-Path $log) {
        Select-String -Path $log -Pattern "ISA8888|Sound ?Blaster|SBLASTER" | Where-Object { $_.Line -notmatch '^ISA8888: (trace|SB OPL [0-9]|SB DSP [0-9])' } |
            Select-Object -First 80 | ForEach-Object { Say $_.Line }
        if (-not $Emulated) {
            $tkRun = if ($tk) { $tk } else { [pscustomobject]@{ Program = $progP; ExpectDsp = @($progP.Devices[$cardP.Kind].ExpectDsp) } }
            Say ""
            Say "--- pass checks: $gameName on $($cardP.Name), card run:"
            Test-TestRun -Lines @(Select-String -Path $log -Pattern '^ISA8888:' | ForEach-Object { $_.Line }) -Card $cardP -Run $tkRun | ForEach-Object { Say $_ }
        }
        # the bridge's trace of the last 256 accesses, written when it stops on a slow access
        $trl = @(Select-String -Path $log -Pattern '^ISA8888: trace')
        if ($trl.Count) { Say ""; Say "--- bridge trace ($($trl.Count) lines):"; $trl | ForEach-Object { Say $_.Line } }
    }
    if (Test-Path $trace) {
        $tr = @(Get-Content $trace)
        Say ""
        Say "--- trace.txt: $($tr.Count) lines. Errors and warnings:"
        $tr | Select-String "ERROR|WARN|refused|not started|NOT RESPONDING|not responding|took .* us|not supported|failed" |
            Select-Object -First 20 | ForEach-Object { Say $_.Line }
        $lastT = $tr | Where-Object { $_ -match '^\s*([\d.]+) \[emu\s+([\d.]+)\]' } | Select-Object -Last 1
        if ($lastT -and $lastT -match '^\s*([\d.]+) \[emu\s+([\d.]+)\]') {
            $real = [double]$Matches[1] / 1000; $emu = [double]$Matches[2] / 1000
            if ($real -gt 0) { Say ("Speed: {0:N1} s emulated in {1:N1} s real = {2:N0}%" -f $emu, $real, (100 * $emu / $real)) }
        }
        Say "--- trace.txt, last 30 lines:"
        $tr | Select-Object -Last 30 | ForEach-Object { Say $_ }
    }
}

Say "=== ISA8888 SB $gameName dev run $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')$(if ($DryRun) {' (DRY RUN)'}) ==="
foreach ($p in @($dosbox, $conf)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish } }
if ($ReportOnly) { Say "(-ReportOnly: report from the existing files, nothing was run)"; Write-Report; Finish }

if (Test-Path $trace) {
    $prev = @(Get-Content $trace)
    if ($prev.Count -gt 0 -and -not ($prev | Select-String -SimpleMatch "bridge stopped")) {
        Say ""
        Say "--- previous run ended in a lock (trace has no clean shutdown). Last 40 lines:"
        $prev | Select-Object -Last 40 | ForEach-Object { Say $_ }
    }
}
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish
}

# Same boot, set up for SB (see dev_gus_doom.ps1 for the boot identity).
$bootEv = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Boot'; Id=27} -MaxEvents 1 -ErrorAction SilentlyContinue
if ($bootEv) { $boot = $bootEv.TimeCreated.ToString("o"); $bootType = [int]$bootEv.Properties[0].Value }
else { $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o"); $bootType = -1 }
if ($env:ISA8888_TEST_BOOT) { $tb = $env:ISA8888_TEST_BOOT -split '\|'; $boot = $tb[0]; $bootType = [int]$tb[1] }
$markBoot = ""; $markWhat = ""
if (Test-Path $mark) { $mw = ((Get-Content $mark -Raw).Trim() -split '\s+'); $markBoot = $mw[0]; $markWhat = $(if ($mw.Count -gt 1) { $mw[1] } else { "gus" }) }
Say ""
if ($Emulated) {
    Say "EMULATED SB 2.0 (A/B reference): the bridge is off, the card is not touched."
} else {
    if ($bootType -gt 0) { Say "This power-on was a Windows Fast Startup resume (boot type $bootType): do a full shutdown and boot. (-Emulated still works.)"; Finish }
    if ($markBoot -ne $boot -or $markWhat -ne $cardP.SetupMarker) {
        Say "This boot is not set up for SB (marker: '$markBoot $markWhat', this boot: $boot)."
        Say "Run .\dev_sb_setup.ps1 once after a full power-on (card already in SB mode), then this. (-Emulated still works.)"
        Finish
    }
    Say "Boot set up for SB by dev_sb_setup.ps1 ($boot)."
    # The card-state marker it8888ctl writes, also written by this script after a
    # card run whose bridge did not reach its ring exit (E_Exit, crash, kill).
    if (Test-Path $cardMark) {
        Say "Card-state marker present: $((Get-Content $cardMark -Raw).Trim())"
        Say "An earlier SB run did not end cleanly; the card may still hold its DMA request. Nothing was run."
        Say "Report this to Claude; the way back is in dev_sb_setup.ps1's message (warm=1 after a restart, cardoff=1 after a power-off)."
        Finish
    }
    $dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match 'VEN_1283&DEV_8888' } | Select-Object -First 1
    if ($dev) {
        $inst = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_InstallDate -ErrorAction SilentlyContinue).Data
        $bootT = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime
        if ($inst -and $inst -gt $bootT) { Say "The it8888vdma driver was (re)installed at $inst, after this boot started: no DDMA until a full power-on. Not started."; Finish }
    }
    # 2026-12-14: the one-owner driver: refuse to start when another program has it
    # (not a wedge) or a program left a DMA channel armed (power off).  No bus cycle.
    if (-not $DryRun -and (Test-Path $ctlDev)) {
        $sr = Invoke-Native $ctlDev @("state")
        $sc = $LASTEXITCODE
        if ($sc -eq 4) { $sr -split "`r?`n" | ForEach-Object { Say "  $_" }; Say "BUSY: the it8888vdma driver is in use by another program (pid above): close it (another DOSBox-X, it8888ctl, or driver_safety_check.ps1 hold) and run this again. Not started; not a wedge."; Finish }
        if ($sc -eq 5) { $sr -split "`r?`n" | ForEach-Object { Say "  $_" }; Say "A program exited with a DMA channel still armed (above): power off at the wall for 30 s, boot, set up, then run this again. Not started."; Finish }
        if ($sc -eq 6) { $sr -split "`r?`n" | ForEach-Object { Say "  $_" }; Say "The driver measured a slow card access earlier and stopped all card access (above). Treat it as a wedge: power off at the wall for 30 s, boot, set up, then run this again. Not started."; Finish }
    }
    # Root port ASPM off (idempotent; dev_sb_setup.ps1 already did it this boot).
    if (-not $KeepAspm) {
        $aspmExe = $null
        if ((Test-Path $ctl) -and (Select-String -Path $ctl -SimpleMatch -Quiet "aspm show|off|restore")) { $aspmExe = $ctl }
        elseif (Test-Path $ctlDev) { $aspmExe = $ctlDev }
        if ($aspmExe) {
            Say "> $(Split-Path -Leaf $aspmExe) aspm off"
            if (-not $DryRun) {
                Push-Location $t
                $r = Invoke-Native $aspmExe @("aspm", "off")
                Pop-Location
                $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot|BUSY|NOTE' } |
                    ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
            }
        } else { Say "ASPM: skipped, no it8888ctl with the aspm command." }
    }
}

# Doom config: sfx on the SB (device 3) at 220h IRQ 5 DMA 1; music none, or
# AdLib (device 2) on DOSBox-X's emulated OPL.  Doom 1.9 devices: 0 none,
# 1 PC speaker, 2 AdLib, 3 Sound Blaster, 4 PAS, 5 GUS.
# 2026-12-13 07:14: -CardOpl -SfxVol 4 -MixerFm 255 -MixerVoice 170 "works way better" (Doom's
# AdLib music was about 20 dB below its effects): the -CardOpl defaults now, unless given.
if ($CardOpl) {
    # 12:59: -SfxVol 8 sounded best (demo2); the rest left for a later volume tool
    # the card profile's Levels (sb20-picogus since 2026-12-14: empty = card defaults, no mixer write;
    # -MixerFm/-MixerVoice still write a value for one run)
    $cl = if ($cardP.Levels) { $cardP.Levels } else { @{} }
    if (-not $PSBoundParameters.ContainsKey('MixerFm') -and $cl.ContainsKey('MixerFm'))       { $MixerFm = [int]$cl.MixerFm }
    if (-not $PSBoundParameters.ContainsKey('MixerVoice') -and $cl.ContainsKey('MixerVoice')) { $MixerVoice = [int]$cl.MixerVoice }
}
if ($MusicVol -lt 0 -or $MusicVol -gt 15 -or $SfxVol -lt 0 -or $SfxVol -gt 15 -or $MixerFm -lt -1 -or $MixerFm -gt 255 -or $MixerVoice -lt -1 -or $MixerVoice -gt 255) { Write-Host "-MusicVol/-SfxVol 0-15, -MixerFm/-MixerVoice -1..255" -ForegroundColor Red; exit 2 }
if (($OplAllWrites -or $NoSfx) -and -not $CardOpl) { Write-Host "-OplAllWrites and -NoSfx go with -CardOpl." -ForegroundColor Red; exit 2 }
if ($CardOpl -and ($Music -or $Emulated)) { Write-Host "-CardOpl is the card's own OPL: not with -Music or -Emulated." -ForegroundColor Red; exit 2 }
$anyMusic = $Music -or $CardOpl
$cfgName = $(if ($anyMusic) { "DOOMSBM.CFG" } else { "DOOMSB.CFG" })
$cfgPath = Join-Path $doomDir $cfgName
if (-not $DryRun -and $Program -eq "doom") {
    (Get-Content (Join-Path $doomDir "DEFAULT.ORG")) `
        -replace '^(snd_sfxdevice\s+)\d+', $(if ($NoSfx) { '${1}0' } else { '${1}3' }) `
        -replace '^(snd_musicdevice\s+)\d+', $(if ($anyMusic) { '${1}2' } else { '${1}0' }) `
        -replace '^(snd_sbport\s+)\d+', '${1}544' `
        -replace '^(music_volume\s+)\d+', "`${1}$MusicVol" `
        -replace '^(sfx_volume\s+)\d+', "`${1}$SfxVol" `
        -replace '^(snd_sbirq\s+)\d+', '${1}5' `
        -replace '^(snd_sbdma\s+)\d+', '${1}1' | Set-Content -Encoding ascii $cfgPath
}
$tk = Start-TestProgram -Program $progP -Card $cardP -Tests $t -DryRun:$DryRun -Levels $(if ($gameLevels) { $gameLevels } else { @{} }) -Vars $(if ($Rate) { @{ Rate = [string]$Rate } } else { @{} })
if ($Program -ne "doom") {
    if ($tk.Native) { Say "$gameName on a '$($cardP.Kind)' card has no setup in its profile."; Finish }
    Say "$($tk.What)."
    foreach ($st in $tk.Steps) { Say "Step for you: $st" }
}
else { Say "Wrote $cfgPath ($(if ($NoSfx) { 'snd_sfxdevice 0 = no sound effects (-NoSfx: no SB DMA at all)' } else { 'snd_sfxdevice 3 = SB at 220h IRQ 5 DMA 1' }), music_volume $MusicVol, sfx_volume $SfxVol, snd_musicdevice $(if ($CardOpl) { '2 = AdLib on the card''s OPL' } elseif ($Music) { '2 = AdLib on the emulated OPL' } else { '0 = none' }))." }

foreach ($f in @($trace, $log)) {
    if (Test-Path $f) {
        $new = [IO.Path]::GetFileNameWithoutExtension($f) + "-" + (Stamp $f) + [IO.Path]::GetExtension($f)
        Say "Keeping old $(Split-Path -Leaf $f) as $new"
        if (-not $DryRun) { Rename-Item $f $new -Force }
    }
}

# DOSBox-X.  Without -CardOpl the port list is 220-22F only, and -Music turns
# on DOSBox-X's own OPL with sbbase moved to 2A0h, so its mirrors at sbbase
# and sbbase+8 stay off 220h.  -CardOpl adds 388-38b:8220 (the PicoGUS SB
# build's OPL at base+0..3; the bridge answers the 388h status itself while
# no OPL timer runs, and 389h/38Bh reads always) and keeps DOSBox-X's OPL off.
$dbArgs = @("-conf", $conf,
            "-set", "log logfile=$log",
            "-set", "cpu cycles=$(if ($Cycles -match '^\d+$') { "fixed $Cycles" } else { $Cycles })",
            "-set", "isa8888 trace file=$trace",
            "-set", "isa8888 ports=$(if ($CardOpl) { $cardP.Ports } else { ($cardP.Ports -split ',')[0] })",
            "-set", "isa8888 sb opl log=$(if ($CardOpl) { $OplLog } else { 0 })",
            "-set", "isa8888 sb dsp log=$DspLog",
            "-set", "isa8888 sb opl all writes=$(if ($OplAllWrites) { 'true' } else { 'false' })",
            "-set", "isa8888 sb mixer fm=$MixerFm",
            "-set", "isa8888 sb mixer voice=$MixerVoice",
            # sb-doom.conf says output=opengl; on this PC that is the 1.1 software
            # renderer (21:50 run: black window, 95% speed).  The GUS runs used direct3d.
            "-set", "sdl output=direct3d")
if ($Emulated) {
    $dbArgs += @("-set", "isa8888 enabled=false", "-set", "sblaster sbtype=sb2", "-set", "sblaster sbbase=220",
                 "-set", "sblaster irq=5", "-set", "sblaster dma=1",
                 "-set", "sblaster oplmode=$(if ($Music) { 'opl2' } else { 'none' })")
} else {
    # From the card profile (sb20-picogus: sblaster off at 2A0h, mixer nosound, no PC
    # speaker, session ring, IRQs from the card, no lag), with this script's switches on top.
    $dbx = [ordered]@{}; foreach ($k in $cardP.Dosbox.Keys) { $dbx[$k] = $cardP.Dosbox[$k] }
    if ($Music) { $dbx['sblaster oplmode'] = 'opl2' }
    $brg = [ordered]@{}; foreach ($k in $cardP.Bridge.Keys) { if ($k -notlike 'sb mixer *') { $brg[$k] = $cardP.Bridge[$k] } }
    if ($Segments) { $brg['sb ring'] = 'false' }
    if ($ArmViaDriver) { $brg['sb arm via driver'] = 'true' }
    if ($TimeIrq)  { $brg['sb irq from card'] = 'false' }
    # 2026-12-14: index 82h back after a game's mixer access mid-transfer; proven on
    # the card (tool stage mixwrite=200, 00:44; Duke3D 3393/0 card/timed IRQs, ROTT
    # 4950/0 with 19 restores, 00:45-00:48); -NoMixerRestore for the old fallback
    $brg['sb mixer restore'] = $(if ($NoMixerRestore) { 'false' } else { 'true' })
    if ($Lag)      { $brg['sb lag us'] = '11520' }
    # 2026-12-13: every card write followed by a read of 8220 (OPL as select, read,
    # data, read: 600 000 clean during DMA); forced here, so neither a conf file nor
    # a card profile can turn it off by accident
    $brg['sb opl read after write'] = 'true'
    $brg['sb read after write during transfer'] = 'true'
    foreach ($k in $dbx.Keys) { $dbArgs += @("-set", "$k=$($dbx[$k])") }
    foreach ($k in $brg.Keys) { $dbArgs += @("-set", "isa8888 $k=$($brg[$k])") }
}
# the program's own DOSBox-X settings (e.g. dos ems=true for ST3 and Second Reality)
if ($tk) { foreach ($k in @($tk.Dosbox.Keys)) { $dbArgs += @("-set", "$k=$($tk.Dosbox[$k])") } }
if ($DoomArgs -notmatch '^[A-Za-z0-9 _.-]*$') { Write-Host "-DoomArgs: letters, digits, spaces, - _ . only" -ForegroundColor Red; exit 2 }
if ($Program -ne "doom") { foreach ($c in $tk.Commands) { $dbArgs += @("-c", $c) } }
elseif (-not $NoDoom) { $dbArgs += @("-c", ("doom -config $($cfgName.ToLower()) " + $DoomArgs).Trim()) }
$quoted = $dbArgs | ForEach-Object { if ($_ -match '[\s=]') { "`"$_`"" } else { $_ } }
Say ""
if (-not $Emulated) { Say "DOSBox-X's own audio is OFF for this card run (mixer nosound=true, pcspeaker=false): any sound you hear comes from the PicoGUS.$(if ($Music) { ' The emulated OPL music is muted too.' })" }
Say "> dosbox-x $($quoted -join ' ')"
Say "$(if ($Emulated) { 'Emulated SB 2.0' } else { "Real SB (PicoGUS), DMA $(if ($Segments) { 'in segments (-Segments)' } else { "by the session ring, armed once after the first 40h; IRQs $(if ($TimeIrq) { 'from time (-TimeIrq)' } else { 'from the card (mixer 82h)' }); delay $(if ($Lag) { 'one block, 11.5 ms (-Lag)' } else { 'none (add -Lag for a one-block delay)' })" })" }). Music: $(if ($CardOpl) { "the card's OPL (388h-38Bh -> 8220h-8223h)" } elseif ($Music) { 'emulated OPL' } else { 'off' }). Quit $gameName, then close the DOSBox-X window."
if ($DryRun) { Finish }
$p = Start-Process -FilePath $dosbox -ArgumentList $quoted -WorkingDirectory $t -PassThru
$p.WaitForExit()
Say "DOSBox-X exited (code $($p.ExitCode))."
# 2026-12-13 (ST3 E_Exit in the simulator): DOSBox-X's E_Exit calls exit(1)
# directly, past its exit functions; the bridge now also stops from an atexit
# handler.  If the ring was armed and the log has no ring exit line, the card
# was left mid-session: leave the card-state marker so no card run (tool or
# DOSBox-X) starts until the card is cleared.
# 2026-12-13 (Second Reality card run): a wrong Select-String call threw here
# and the script stopped with no marker decision and no report.  Now any
# error in this check counts as "not known good": the marker is written.
if (-not $Emulated) { try {
  if (-not (Test-Path $log)) { throw "no log at $log" }
    $armedL = Select-String -Path $log -SimpleMatch -Quiet -Pattern "SB ring: armed once", "SB ring: LATE arm"
    $exitL  = Select-String -Path $log -SimpleMatch -Quiet -Pattern "SB ring exit:"
    $eexit  = @(Select-String -Path $log -SimpleMatch -Pattern "E_Exit:" | ForEach-Object { $_.Line })
    if ($eexit.Count) { Say "DOSBox-X stopped on an error: $($eexit[0])" }
    if ($armedL -and -not $exitL) {
        "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') dev_sb ${gameName}: ring armed, no ring exit in the log (DOSBox-X exit code $($p.ExitCode)), log $log" |
            Set-Content -Encoding ascii $cardMark
        Say "THE BRIDGE DID NOT REACH ITS RING EXIT: the card may still be in a transfer. Card-state marker written ($cardMark); no SB card run starts until it is cleared. Report this to Claude."
    } elseif ($armedL -and $p.ExitCode -ne 0) {
        Say "Exit code $($p.ExitCode), but the bridge's ring exit is in the log (it stopped the card)."
    }
} catch {
    "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') dev_sb ${gameName}: the post-run card-state check failed ($($_.Exception.Message)); log $log" |
        Set-Content -Encoding ascii $cardMark
    Say "THE POST-RUN CARD-STATE CHECK FAILED ($($_.Exception.Message)): card-state marker written ($cardMark) to be safe. Report this to Claude."
} }
try { $rs = Stop-TestProgram $tk; if ($rs) { Say $rs } } catch { Say "putting the program's configs back failed: $($_.Exception.Message)" }
try { Write-Report } catch { Say "the run report failed: $($_.Exception.Message)" }
Finish
