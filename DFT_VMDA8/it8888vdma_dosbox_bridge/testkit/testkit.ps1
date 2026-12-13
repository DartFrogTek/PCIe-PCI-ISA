# ISA8888 test kit (2026-12-13): card profiles x program profiles.
#
#   cards\<name>.psd1     what sits behind the bridge and how the bridge and
#                         DOSBox-X are set for it (ports, IRQ/DMA, BLASTER /
#                         ULTRASND, bridge options, setup marker, runners,
#                         capabilities, DSP commands already tested on it)
#   programs\<name>.psd1  one game / demo / tracker: where it lives, how to
#                         start it per sound device (sb, gus ...), the config
#                         it needs, the manual steps, what a pass looks like
#
# Dot-source this file.  Used by run_test.ps1, dev_sb.ps1 -Program and
# sim\simrun.ps1 -Program.  Program command lines may use {Base} {Irq} {Dma}
# {Blaster} {Ultrasnd}: filled in from the card profile, so the same program
# profile works with another card of the same kind.
#
# Config hooks ("Config" in a program's device entry):
#   sbgame:<game>   sb_games.ps1 Set-SbGameConfig (Duke3D, ROTT); the old file
#                   is put back by Stop-TestProgram
. (Join-Path $PSScriptRoot '..\sb_games.ps1')

function Get-TestCardNames    { @(Get-ChildItem (Join-Path $PSScriptRoot 'cards') -Filter *.psd1 | ForEach-Object { $_.BaseName }) }
function Get-TestProgramNames { @(Get-ChildItem (Join-Path $PSScriptRoot 'programs') -Filter *.psd1 | ForEach-Object { $_.BaseName }) }

function Get-TestCard([string]$Name) {
    $p = Join-Path $PSScriptRoot "cards\$Name.psd1"
    if ($Name -notmatch '^[A-Za-z0-9_.-]+$' -or -not (Test-Path $p)) { throw "no card profile '$Name' (there are: $((Get-TestCardNames) -join ', '))" }
    Import-PowerShellDataFile $p
}
function Get-TestProgram([string]$Name) {
    $p = Join-Path $PSScriptRoot "programs\$Name.psd1"
    if ($Name -notmatch '^[A-Za-z0-9_.-]+$' -or -not (Test-Path $p)) { throw "no program profile '$Name' (there are: $((Get-TestProgramNames) -join ', '))" }
    Import-PowerShellDataFile $p
}

function Expand-CardText([string]$s, $Card) {
    $s.Replace('{Base}', [string]$Card.Base).Replace('{Irq}', [string]$Card.Irq).Replace('{Dma}', [string]$Card.Dma).
       Replace('{Blaster}', [string]$Card.Blaster).Replace('{Ultrasnd}', [string]$Card.Ultrasnd)
}

# What a program needs on a card.  Writes its config (unless -DryRun) and
# returns the DOS commands for the autoexec / -c list.  Native = the runner's
# own code handles this program (Doom; the GUS -App programs).
function Start-TestProgram($Program, $Card, [string]$Tests, [switch]$DryRun, [hashtable]$Levels = @{}) {
    $dev = $Program.Devices[$Card.Kind]
    if (-not $dev) { throw "$($Program.Title) has no setup for a '$($Card.Kind)' card (it has: $($Program.Devices.Keys -join ', '))" }
    $r = [ordered]@{ Program = $Program; Card = $Card; Native = [string]$dev.Native; Commands = @(); What = ''; Steps = @();
                     Restore = $null; Dosbox = $Program.Dosbox; Cycles = [string]$Program.Cycles; ExpectDsp = @($dev.ExpectDsp); Music = [string]$dev.Music }
    if ($dev.Native) { return [pscustomobject]$r }
    if ($dev.Music -and $dev.Music -ne 'none' -and $Card.Devices -notcontains $dev.Music) {
        throw "$($Program.Title) wants $($dev.Music) music, which card $($Card.Name) does not have" }
    $root = Join-Path $Tests $Program.Dir
    if (-not (Test-Path $root)) { throw "missing: $root" }
    $what = "$($Program.Title) from $root"
    $cfg = [string]$dev.Config
    if ($cfg -like 'sbgame:*') {
        if ($Card.Base -ne '220' -or $Card.Irq -ne 5 -or $Card.Dma -ne 1) { throw "$cfg writes 220h/IRQ 5/DMA 1; card $($Card.Name) is $($Card.Base)h/$($Card.Irq)/$($Card.Dma)" }
        $g = Set-SbGameConfig -Game $cfg.Substring(7) -Tests $Tests -DryRun:$DryRun @Levels
        $r.Restore = $g; $what = "Wrote $($g.What)"
    } elseif ($cfg) { throw "unknown config hook '$cfg'" }
    $cmds = @()
    if ($Card.Blaster)  { $cmds += "set BLASTER=$($Card.Blaster)" }
    if ($Card.Ultrasnd) { $cmds += "set ULTRASND=$($Card.Ultrasnd)" }
    $cmds += @("mount d $root", "d:")
    foreach ($c in @($dev.Start)) { $cmds += (Expand-CardText $c $Card) }
    $r.Commands = $cmds; $r.What = $what
    $r.Steps = @(@($dev.Steps) | ForEach-Object { Expand-CardText $_ $Card })
    [pscustomobject]$r
}

function Stop-TestProgram($Run) {
    if ($Run -and $Run.Restore) { Restore-SbGameConfig $Run.Restore }
}

# Pass checks on the exit report lines of a run (dbx.log in the simulator,
# isa8888.log on the card).  Returns lines starting PASS / FAIL / HOLD / NOTE.
# HOLD = the run itself may be fine, but the program uses something this card
# has not been tested with yet: a tool stage comes first.
function Test-TestRun([string[]]$Lines, $Card, $Run, [switch]$Sim) {
    $o = New-Object System.Collections.Generic.List[string]
    $all = $Lines -join "`n"
    function Check([bool]$ok, [string]$what) { $o.Add($(if ($ok) { "PASS: $what" } else { "FAIL: $what" })) }
    if ($all -match 'SB DSP commands from the game: (.*?); (\d+) unknown') {
        $list = $Matches[1]; $unk = [int]$Matches[2]
        $cmds = @([regex]::Matches($list, '([0-9A-F]{2})h x(\d+)') | ForEach-Object { $_.Groups[1].Value })
        Check ($unk -eq 0) "DSP commands unknown to the bridge: $unk (must be 0)"
        foreach ($e in @($Run.ExpectDsp)) { if ($e) { Check ($cmds -contains $e) "DSP ${e}h sent, as expected for $($Run.Program.Title)" } }
        $new = @($cmds | Where-Object { $Card.TestedDsp -notcontains $_ })
        if ($new.Count) { $o.Add("HOLD: DSP command(s) not yet tested on card $($Card.Name): $(($new | ForEach-Object { "${_}h" }) -join ', ') - a tool stage first") }
        else { $o.Add("PASS: every DSP command was already tested on card $($Card.Name) ($(($cmds | ForEach-Object { "${_}h" }) -join ' '))") }
        if ($cmds -contains '90' -or $cmds -contains '91') { $o.Add("NOTE: high-speed DMA (90h/91h): the bridge stops parsing DSP writes until a DSP reset, as a real SB 2.0 does") }
    } elseif ($all -match 'SB DSP commands from the game: none') {
        $o.Add("NOTE: the program sent no DSP command")
    } else { $o.Add("FAIL: no 'SB DSP commands' line: no exit report (killed?) or not an SB run") }
    if ($all -match '(\d+) card writes right after another card write with no read between') { Check ([int]$Matches[1] -eq 0) "back-to-back card writes: $($Matches[1]) (must be 0)" }
    if ($all -match 'while the card was in a transfer: (\d+) by the bridge on its own') { Check ([int]$Matches[1] -eq 0) "card writes by the bridge itself during a transfer: $($Matches[1]) (must be 0)" }
    if ($all -match '(\d+) DDMA calls refused mid-session') { Check ([int]$Matches[1] -eq 0) "DDMA calls refused mid-session: $($Matches[1]) (must be 0)" }
    if ($all -match 'SB ring exit: (.*)') {
        $ex = $Matches[1].Trim()
        if (@($Card.TestedExits | Where-Object { $ex.StartsWith($_) }).Count -or -not $Card.TestedExits) { $o.Add("PASS: ring exit: $ex") }
        else { $o.Add("HOLD: ring exit not yet tested on card $($Card.Name): $ex - a tool stage first") }
    }
    elseif ($all -match 'SB session ring: 0 armed') { $o.Add("NOTE: the ring was never armed (no 40h / no sound started)") }
    if ($all -match 'E_Exit: (.*)') { $o.Add("FAIL: DOSBox-X stopped on an error: $($Matches[1].Trim())") }
    if ($all -match 'stopping the bridge from atexit') { $o.Add("NOTE: the bridge was stopped from its atexit handler (DOSBox-X exited past its exit functions)") }
    if ($Card.TestedRates) {
        $rates = @([regex]::Matches($all, 'SB ring: transfer \d+: .*? at (\d+) Hz') | ForEach-Object { [int]$_.Groups[1].Value } | Sort-Object -Unique)
        $newR = @($rates | Where-Object { $Card.TestedRates -notcontains $_ })
        if ($newR.Count) { $o.Add("HOLD: rate(s) not yet played on card $($Card.Name): $(($newR | ForEach-Object { "$_ Hz" }) -join ', ') - a tool stage first (first 20 transfers looked at)") }
    }
    if ($all -match '(\d+) single-cycle transfers longer than the guest''s looping 8237 buffer') {
        if ([int]$Matches[1] -gt 0 -and @($Card.TestedModes) -notcontains 'sc-loop') { $o.Add("HOLD: $($Matches[1]) single-cycle transfers over a looping 8237 buffer (sc-loop), not yet tested on card $($Card.Name) - a tool stage first") }
    }
    if ($Sim) {
        if ($all -match '(\d+) bytes compared, (\d+) differed') { Check ([int64]$Matches[2] -eq 0) "sim card against guest memory: $($Matches[1]) bytes compared, $($Matches[2]) differed (must be 0)" }
        # 2026-12-13: the compare is by ring slot (exact data; a stale lap still differs); the card's
        # offset against the bridge's clock is latency, checked on its own: constant within a transfer,
        # and small (|offset| <= 512 bytes, 25 ms at 20 kHz; the ring has 16 KB behind the card and the
        # feed at least 1 KB ahead, so the data would still be right well beyond this).
        if ($all -match 'SIM ring offset: .* transfer byte k([+-]\d+)\.\.k([+-]\d+) .*?moved at most (\d+) bytes') {
            $o1 = [int64]$Matches[1]; $o2 = [int64]$Matches[2]; $mv = [int64]$Matches[3]
            Check ($mv -le 4 -and [math]::Abs($o1) -le 512 -and [math]::Abs($o2) -le 512) "sim card ring offset (latency against the guest's 8237): $o1..$o2 bytes, moved at most $mv within a transfer (must be within 512 bytes, 4 within a transfer)"
        }
        if ($all -match '(\d+) of (\d+) bytes played with the speaker OFF( after the first D1h)?') { Check ([int64]$Matches[1] -eq 0) "bytes played with the speaker off$($Matches[3]): $($Matches[1]) of $($Matches[2]) (must be 0, or the PicoGUS is silent)" }
    }
    $o
}
