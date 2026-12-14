# dev_ne2k_prom.ps1: first NE2000 (EN-2000PXA) test on the it8888vdma driver (2026-12-14).
#
# Goal: prove the card answers through an IT8888 positive-decode window and
# read its station address (MAC) from the PROM.  NO DMA, NO IRQ, no frames
# sent: the NIC is reset, left stopped, and the PROM is read with the 8390's
# own remote-DMA read (that is programmed I/O through the data port, not ISA
# DMA).  It only uses it8888ctl `in` / `out`.
#
# What it does:
#   1. Once per boot (the shared boot marker, same gates as dev_fdc_readid.ps1):
#      init, bridge-iowin 0/3 for 8000-8FFF, cfg5C = E3008340 and
#      cfg60 = E30087F0 (unchanged from the FDC layout, so the DTK card keeps
#      working if it is still in), and the new window
#      cfg64 = E5008xxx: NE2000 base..base+1Fh (32 ports, fast, alias off).
#      The card decodes 10 address bits, so 8300h & 3FFh = 300h.
#      cfg58 is not written.  aspm off.
#   2. Read-only look at page 0 registers 00-0F (no data port, no reset port).
#   3. The Linux ne.c probe: CR=21h, page 1 MAR5 write/restore, CNTR0 clear.
#   4. Reset (read base+1Fh, write it back), wait for ISR bit 7.
#   5. Byte-mode PROM read: 32 bytes from base+10h.  A 16-bit NE2000 gives each
#      byte twice; bytes 0-5 (de-doubled) are the MAC, bytes 14-15 are 57h 57h
#      ("WW") on a real NE2000.
#
# A read sits between any two card writes, and the last card access is a read
# (rule 6).  No config access after the first card port access.
#
# Run elevated, after a full power-off (wall/PSU switch 30 s) and boot, with
# DOSBox-X closed, the EN-2000PXA in the ISA8888 slot, its I/O base jumpered
# (or set by its setup utility) to -Base (default 300h):
#
#   cd C:\Users\Neptune\Documents\GitHub\PCIe-PCI-ISA\DFT_VMDA8\it8888vdma_dosbox_bridge
#   .\dev_ne2k_prom.ps1 -DryRun
#   .\dev_ne2k_prom.ps1
#   .\dev_ne2k_prom.ps1 -Base 0x280    # other base (one base per boot)
#   .\dev_ne2k_prom.ps1 -Ram           # PROM, then word-mode buffer RAM test
#   .\dev_ne2k_prom.ps1 -Rx            # PROM, then listen on the cable 20 s (no transmit)
#   .\dev_ne2k_prom.ps1 -Arp           # PROM, then one ARP probe for the default gateway + reply
#   .\dev_ne2k_prom.ps1 -Loop          # PROM, then one frame in internal loopback
#                                       # (TCR 02h: nothing reaches the wire)
#                                       # (4000h, 6000h, 7FE0h, two patterns)
#
# First card run, 2026-12-14 11:34: base 300h, MAC 00:00:B4:B2:5E:48, PROM
# bytes doubled (16-bit card), signature 57 57, reset done in 9 ms.
#
# Running it again in the same boot (same base) skips setup and repeats the test.

param(
    [int]$Base = 0x300,        # card I/O base as the card sees it (200h-3C0h, 20h steps)
    [switch]$Ram,              # after the PROM: word-mode write/read test of the buffer RAM (4000h-7FFFh)
    [switch]$Loop,
    [switch]$Rx,               # after the PROM: listen on the cable (polled), never transmits
    [switch]$Promisc,          # with -Rx: take every frame, not only ours and broadcasts
    [int]$Seconds = 20,
    [switch]$Arp,              # after the PROM: send ONE ARP probe on the cable and wait for the reply
    [string]$Target = "",      # with -Arp: IPv4 to ask for (default: this PC's default gateway)        # with -Rx: how long to listen             # after the PROM: one 60-byte frame in internal loopback (TCR 02h), polled
    [switch]$KeepAspm,
    [switch]$DryRun
)
$ErrorActionPreference = "Stop"
$here   = Split-Path -Parent $MyInvocation.MyCommand.Path
$ctl    = Join-Path $here "..\it8888vdma_win10_predosbox\dist\Debug_x64\it8888ctl.exe"
$ctlDev = Join-Path $here "..\it8888vdma_win10_predosbox\tools\it8888ctl\x64\Debug\it8888ctl_dev.exe"
$mark   = Join-Path $env:TEMP "isa8888-setup-boot.txt"
$logf   = Join-Path $here ("ne2k-prom-{0}.log" -f (Get-Date -Format "yyyyMMdd-HHmmss"))

# ---- base check: 32-port window inside 8000-8FFF, clear of the other windows ----
if ($Base -lt 0x200 -or $Base -gt 0x3C0 -or ($Base -band 0x1F)) {
    Write-Host ("-Base {0:X}h: use 200h-3C0h in 20h steps (a 32-port window needs 32-port alignment)." -f $Base); exit 1
}
# 340h: cfg5C (8340-8347).  380h: the IT8888 DDMA block 8380-83FF.  3E0h: cfg60 FDC (87F0-87F7).
if ($Base -in @(0x340, 0x380, 0x3A0, 0x3C0, 0x3E0)) {
    Write-Host ("-Base {0:X}h overlaps a window or the IT8888 DDMA block (8340h GUS/SB, 8380h-83FFh DDMA, 87F0h FDC). Pick 300h, 320h, 360h, 280h, 2A0h, 2C0h, 2E0h, 200h, 220h, 240h or 260h." -f $Base); exit 1
}
$B    = 0x8000 -bor $Base  # NE2000 base as the CPU sees it
$cfg64 = 0xE5000000 -bor $B
$CR   = $B + 0x00
$RSAR0 = $B + 0x08; $RSAR1 = $B + 0x09
$RBCR0 = $B + 0x0A; $RBCR1 = $B + 0x0B
$RCR  = $B + 0x0C; $TCR = $B + 0x0D; $DCR = $B + 0x0E; $IMR = $B + 0x0F
$ISR  = $B + 0x07
$MAR5 = $B + 0x0D          # page 1
$CNTR0 = $B + 0x0D         # page 0 read
$DATA = $B + 0x10
$RST  = $B + 0x1F

function Invoke-Native([string]$exe, [string[]]$a) {
    $ErrorActionPreference = "Continue"
    $o = & $exe @a 2>&1 | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } }
    return (($o | Out-String).TrimEnd())
}
function Say([string]$s) {
    $line = "{0}  {1}" -f (Get-Date -Format "HH:mm:ss.fff"), $s
    Write-Host $line
    if (-not $DryRun) { Add-Content -Path $logf -Value $line -Encoding UTF8 }
}
function Finish([int]$code) { if ($DryRun) { Write-Host "(dry run: nothing was run, no marker written)" }; exit $code }
function Check-Exit([string]$what) {
    if ($LASTEXITCODE -eq 4) { Say "BUSY (exit 4) at $what : another program has the it8888vdma driver. Close it and run this again. Not a wedge."; Finish 1 }
    if ($LASTEXITCODE -eq 6) { Say "STOPPED (exit 6) at $what : the driver measured a slow access and stopped all card access. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    if ($LASTEXITCODE -ne 0) { Say "FAILED (exit $LASTEXITCODE) at $what. Stopping. Power off at the wall for 30 s before trying again."; Finish 1 }
}
function Ctl([string]$exe, [string[]]$a) {
    Say "> $(Split-Path -Leaf $exe) $($a -join ' ')"
    if ($DryRun) { return "" }
    $r = Invoke-Native $exe $a
    if ($r) { $r -split "`r?`n" | ForEach-Object { Say "    $_" } }
    Check-Exit ($a -join ' ')
    return $r
}

# ---- port helpers (one it8888ctl process per access) ----
$script:lastWasWrite = $false
function InB([int]$port) {
    $script:lastWasWrite = $false
    if ($DryRun) { Say ("  in  {0:X4}" -f $port); return 0x00 }
    $r = Invoke-Native $ctl @("in", ("0x{0:x}" -f $port), "1")
    Check-Exit ("in 0x{0:x}" -f $port)
    if ($r -match '=0x([0-9a-fA-F]+)') { return [Convert]::ToInt32($Matches[1], 16) }
    Say "cannot parse: $r"; Finish 1
}
# Every write is preceded by a read of ISR if the last access was a write:
# no back-to-back card writes.
function OutB([int]$port, [int]$val) {
    if ($script:lastWasWrite) { $null = InB $ISR }
    Say ("  out {0:X4} <- {1:X2}" -f $port, $val)
    $script:lastWasWrite = $true
    if ($DryRun) { return }
    $null = Invoke-Native $ctl @("out", ("0x{0:x}" -f $port), "1", ("0x{0:x}" -f $val))
    Check-Exit ("out 0x{0:x}" -f $port)
}
function InW([int]$port) {
    $script:lastWasWrite = $false
    if ($DryRun) { Say ("  inw {0:X4}" -f $port); return 0x0000 }
    $r = Invoke-Native $ctl @("in", ("0x{0:x}" -f $port), "2")
    Check-Exit ("in 0x{0:x} 2" -f $port)
    if ($r -match '=0x([0-9a-fA-F]+)') { return [Convert]::ToInt32($Matches[1], 16) }
    Say "cannot parse: $r"; Finish 1
}
function OutW([int]$port, [int]$val) {
    if ($script:lastWasWrite) { $null = InB $ISR }
    if ($DryRun) { Say ("  outw {0:X4} <- {1:X4}" -f $port, $val) }
    $script:lastWasWrite = $true
    if ($DryRun) { return }
    $null = Invoke-Native $ctl @("out", ("0x{0:x}" -f $port), "2", ("0x{0:x}" -f $val))
    Check-Exit ("out 0x{0:x} 2" -f $port)
}
function Hex([int[]]$a) { return (($a | ForEach-Object { "{0:X2}" -f $_ }) -join ' ') }

# ---- buffer RAM test (-Ram).  Word mode (DCR 49h), 16-bit data port. ----
# The NIC stays in monitor receive (RCR 20h) and internal loopback (TCR 02h),
# so nothing is received into the ring and nothing goes on the wire.
function Wait-Rdc([string]$what) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    do { $v = InB $ISR } while (-not $DryRun -and -not ($v -band 0x40) -and $sw.ElapsedMilliseconds -lt 200)
    if (-not $DryRun -and -not ($v -band 0x40)) { Say ("  $what : no RDC (ISR {0:X2})" -f $v); return $false }
    return $true
}
function Set-Remote([int]$addr, [int]$bytes, [int]$cmd) {
    OutB $CR 0x22                   # page 0, start, no DMA
    OutB $ISR 0x40                  # clear RDC
    OutB $RBCR0 ($bytes -band 0xFF)
    OutB $RBCR1 ($bytes -shr 8)
    OutB $RSAR0 ($addr -band 0xFF)
    OutB $RSAR1 ($addr -shr 8)
    OutB $CR $cmd                   # 12h remote write / 0Ah remote read
}
function Test-Ram() {
    Say "--- step 5: buffer RAM, word mode (DCR 49h), 16 words at 4000h, 6000h, 7FE0h, two patterns ---"
    OutB $CR 0x21
    OutB $DCR 0x49
    OutB $RCR 0x20
    OutB $TCR 0x02
    $blocks = @(0x4000, 0x6000, 0x7FE0)
    $n = 16
    $bad = 0; $total = 0
    foreach ($pass in 0, 1) {
        $xor = $(if ($pass -eq 0) { 0xA55A } else { 0x5AA5 })
        foreach ($a0 in $blocks) {
            Set-Remote $a0 ($n * 2) 0x12
            for ($i = 0; $i -lt $n; $i++) { OutW $DATA ((($a0 + 2 * $i) -bxor $xor) -band 0xFFFF) }
            if (-not (Wait-Rdc ("write {0:X4}" -f $a0))) { $bad++ }
        }
        foreach ($a0 in $blocks) {
            Set-Remote $a0 ($n * 2) 0x0A
            $got = @(); for ($i = 0; $i -lt $n; $i++) { $got += (InW $DATA) }
            $null = Wait-Rdc ("read {0:X4}" -f $a0)
            $miss = 0
            for ($i = 0; $i -lt $n; $i++) {
                $want = (($a0 + 2 * $i) -bxor $xor) -band 0xFFFF
                $total++
                if ($got[$i] -ne $want) { $miss++; $bad++ }
            }
            Say ("  pass {0} {1:X4}: {2} of {3} words right; first 4 read {4}" -f $pass, $a0, ($n - $miss), $n,
                 (($got[0..3] | ForEach-Object { "{0:X4}" -f $_ }) -join ' '))
            if ($miss) {
                $exp = (0..3 | ForEach-Object { "{0:X4}" -f ((($a0 + 2 * $_) -bxor $xor) -band 0xFFFF) }) -join ' '
                Say "           wanted $exp"
            }
        }
    }
    OutB $CR 0x21                   # stop, no DMA
    $null = InB $ISR                # last access a read
    if ($DryRun) { return $true }
    if ($bad -eq 0) { Say "end: buffer RAM OK ($total words, 16 KB range 4000h-7FFFh, 16-bit transfers). Next: a polled loopback frame, still nothing on the wire."; return $true }
    Say "end: $bad problems. If 6000h reads back the 4000h pattern, the RAM is only 8 KB or the card is in 8-bit mode. Otherwise reseat/clean the card and run again."
    return $false
}

# ---- internal loopback frame (-Loop) ----
# DP8390 loopback mode 1 (TCR 02h): the serializer output is fed back to the
# receiver inside the chip; nothing is sent to or taken from the cable.  The
# 8390 does not move a looped-back packet into the ring: the receiver checks
# address and CRC (RSR), and the last 8 bytes it saw stay in the FIFO
# (page 0 register 06h), which is read here and compared.
function Get-Crc32([byte[]]$d) {
    # PowerShell 5.1 reads 0xFFFFFFFF as -1, so the constants are decimal.
    [uint64]$c = 4294967295
    foreach ($db in $d) {
        $c = $c -bxor [uint64]$db
        for ($k = 0; $k -lt 8; $k++) { if ($c -band 1) { $c = ($c -shr 1) -bxor [uint64]3988292384 } else { $c = $c -shr 1 } }
    }
    return [uint32]($c -bxor [uint64]4294967295)
}
function Test-Loop() {
    Say "--- step 6: one 60-byte frame, internal loopback (TCR 02h), polled ---"
    $m = $script:mac
    $frame = New-Object byte[] 60
    for ($i = 0; $i -lt 6; $i++) { $frame[$i] = $m[$i]; $frame[6 + $i] = $m[$i] }
    $frame[12] = 0x88; $frame[13] = 0xB5        # local experimental EtherType
    for ($i = 14; $i -lt 60; $i++) { $frame[$i] = [byte](($i * 7 + 0x31) -band 0xFF) }
    $crc = Get-Crc32 $frame
    $fcs = @(($crc -band 0xFF), (($crc -shr 8) -band 0xFF), (($crc -shr 16) -band 0xFF), (($crc -shr 24) -band 0xFF))
    $tailCrc  = @($frame[56..59]) + $fcs           # FIFO with the CRC the chip appends
    $tailData = @($frame[52..59])                  # FIFO if the CRC is not kept
    Say ("  frame: dst=src={0}, type 88B5, 46 pattern bytes, CRC {1:X8}" -f (($m | ForEach-Object { '{0:X2}' -f $_ }) -join ':'), $crc)

    # NIC setup, as 8390.c NS8390_init: stopped while the rings are set
    OutB $CR 0x21
    OutB $DCR 0x49                  # word mode, 4-word FIFO threshold
    OutB $RBCR0 0x00
    OutB $RBCR1 0x00
    OutB $RCR 0x20                  # monitor while setting up
    OutB $TCR 0x02                  # internal loopback
    OutB ($B + 0x04) 0x40           # TPSR: transmit page 40h (4000h)
    OutB ($B + 0x01) 0x46           # PSTART
    OutB ($B + 0x02) 0x80           # PSTOP
    OutB ($B + 0x03) 0x46           # BNRY
    OutB $ISR 0xFF
    OutB $IMR 0x00
    OutB $CR 0x61                   # page 1
    for ($i = 0; $i -lt 6; $i++) { OutB ($B + 1 + $i) $m[$i] }   # PAR0-5
    OutB ($B + 0x07) 0x47           # CURR
    OutB $CR 0x21                   # page 0
    # frame into 4000h by remote write (word mode, low byte first)
    Set-Remote 0x4000 60 0x12
    for ($i = 0; $i -lt 60; $i += 2) { OutW $DATA ([int]$frame[$i] -bor ([int]$frame[$i + 1] -shl 8)) }
    if (-not (Wait-Rdc "frame write")) { Say "  the frame did not finish writing; stopping."; OutB $CR 0x21; $null = InB $ISR; return $false }
    OutB $ISR 0xFF
    OutB $CR 0x22                   # start (TCR 02h keeps it off the wire)
    OutB $RCR 0x00                  # accept frames to our own address (looped back only)
    OutB ($B + 0x05) 60             # TBCR0
    OutB ($B + 0x06) 0              # TBCR1
    OutB $CR 0x26                   # transmit
    $sw = [Diagnostics.Stopwatch]::StartNew()
    do { $iv = InB $ISR } while (-not $DryRun -and -not ($iv -band 0x0A) -and $sw.ElapsedMilliseconds -lt 300)
    $tsr = InB ($B + 0x04)
    $rsr = InB ($B + 0x0C)
    $fifo = @(); for ($i = 0; $i -lt 8; $i++) { $fifo += (InB ($B + 0x06)) }
    $cnt = @((InB ($B + 0x0D)), (InB ($B + 0x0E)), (InB ($B + 0x0F)))
    OutB $CR 0x61
    $curr = InB ($B + 0x07)
    OutB $CR 0x21                   # stop
    OutB $RCR 0x20
    OutB $TCR 0x02
    $null = InB $ISR                # last access a read
    Say ("  ISR {0:X2} after {1} ms (PTX=02 PRX=01 TXE=08 RXE=04)" -f $iv, $sw.ElapsedMilliseconds)
    Say ("  TSR {0:X2} (PTX=01 COL=04 ABT=08 CRS=10 FU=20 CDH=40)   RSR {1:X2} (PRX=01 CRC=02 FAE=04 MPA=10 PHY=20)" -f $tsr, $rsr)
    Say ("  FIFO: {0}" -f (Hex $fifo))
    Say ("  want: {0}   (last 4 data bytes + CRC)" -f (Hex $tailCrc))
    Say ("     or {0}   (last 8 data bytes)" -f (Hex $tailData))
    Say ("  tally counters (frame align, CRC, missed): {0}   CURR {1:X2} (47 = nothing put in the ring)" -f (Hex $cnt), $curr)
    if ($DryRun) { return $true }
    # The verdict is TSR PTX + RSR PRX (address matched, CRC good).  TSR CDH
    # (40h) is normal in loopback: there is no transceiver heartbeat.  The
    # FIFO bytes are printed only: on the EN-2000PXA (2026-12-14 11:43) they
    # did not match the frame tail although RSR said PRX, so this clone's
    # FIFO read-out in loopback is not the datasheet's.
    $okTx = ($iv -band 0x02) -and ($tsr -band 0x01)
    $okRx = ($rsr -band 0x01) -and -not ($rsr -band 0x06)
    $fifoMatch = ((Hex $fifo) -eq (Hex $tailCrc)) -or ((Hex $fifo) -eq (Hex $tailData))
    Say ("  FIFO {0} the frame tail (information only)" -f $(if ($fifoMatch) { 'matches' } else { 'does not match' }))
    if ($okTx -and $okRx) { Say "end: loopback OK. The 8390 sent the frame from buffer RAM and its own receiver took it with a good CRC and a matching address. Next: -Rx with the cable in."; return $true }
    if ($okTx) { Say "end: the frame was sent (PTX) but the receiver did not take it cleanly (RSR above). Paste this log."; return $false }
    Say "end: no clean transmit (no PTX). Paste this log."
    return $false
}

# ---- polled receive from the cable (-Rx) ----
# Normal mode (TCR 00h) but this script never transmits: it only listens.
# RCR 04h takes frames to our MAC and broadcasts (ARP etc.); -Promisc takes
# everything.  Ring 4600h-7FFFh, the 8390 stores each frame with a 4-byte
# header (status, next page, length).  Polled ISR, no IRQ line.
function Read-Ram([int]$addr, [int]$bytes) {
    Set-Remote $addr $bytes 0x0A
    $o = New-Object System.Collections.Generic.List[int]
    for ($i = 0; $i -lt $bytes; $i += 2) { $w = InW $DATA; $o.Add($w -band 0xFF); $o.Add(($w -shr 8) -band 0xFF) }
    $null = Wait-Rdc ("read {0:X4}" -f $addr)
    return ,$o.ToArray()
}
function Get-Curr() {
    OutB $CR 0x62                   # page 1, start, no DMA
    $c = InB ($B + 0x07)
    OutB $CR 0x22
    return $c
}
function Test-Rx() {
    $rcrv = $(if ($Promisc) { 0x14 } else { 0x04 })
    Say ("--- step 7: listen on the cable for {0} s, RCR {1:X2} ({2}), polled; nothing is transmitted ---" -f $Seconds, $rcrv, $(if ($Promisc) { 'promiscuous' } else { 'our MAC + broadcast' }))
    $m = $script:mac
    $PST = 0x46; $PSP = 0x80
    OutB $CR 0x21
    OutB $DCR 0x49
    OutB $RBCR0 0x00
    OutB $RBCR1 0x00
    OutB $RCR 0x20
    OutB $TCR 0x02
    OutB ($B + 0x04) 0x40           # TPSR (unused, nothing is sent)
    OutB ($B + 0x01) $PST
    OutB ($B + 0x02) $PSP
    OutB ($B + 0x03) $PST           # BNRY
    OutB $ISR 0xFF
    OutB $IMR 0x00
    OutB $CR 0x61
    for ($i = 0; $i -lt 6; $i++) { OutB ($B + 1 + $i) $m[$i] }
    for ($i = 0; $i -lt 8; $i++) { OutB ($B + 8 + $i) 0x00 }      # MAR: no multicast
    OutB ($B + 0x07) ($PST + 1)     # CURR
    OutB $CR 0x22                   # start
    OutB $TCR 0x00                  # normal (we never set TXP)
    OutB $RCR $rcrv
    $next = $PST + 1
    $count = 0; $shown = 0; $bad = 0; $ovw = $false
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while ($sw.Elapsed.TotalSeconds -lt $Seconds -and -not $DryRun) {
        $iv = InB $ISR
        if ($iv -band 0x10) { Say ("  ring overflow (ISR {0:X2}): stopping the listen" -f $iv); $ovw = $true; break }
        if (-not ($iv -band 0x05)) { continue }
        OutB $ISR ($iv -band 0x05)
        $curr = Get-Curr
        $guard = 0
        while ($next -ne $curr -and $guard -lt 64) {
            $guard++
            $h = Read-Ram ($next * 256) 4
            $st = $h[0]; $np = $h[1]; $len = $h[2] -bor ($h[3] -shl 8)
            if ($np -lt $PST -or $np -ge $PSP -or $len -lt 64 -or $len -gt 1522) {
                Say ("  bad ring header at page {0:X2}: {1} (stopping)" -f $next, (Hex $h)); $bad++; $ovw = $true; break
            }
            $count++
            if ($shown -lt 40) {
                $f = Read-Ram ($next * 256 + 4) 14
                $dst = ($f[0..5] | ForEach-Object { '{0:X2}' -f $_ }) -join ':'
                $src = ($f[6..11] | ForEach-Object { '{0:X2}' -f $_ }) -join ':'
                $typ = ($f[12] -shl 8) -bor $f[13]
                $tn = switch ($typ) { 0x0800 { 'IPv4' } 0x0806 { 'ARP' } 0x86DD { 'IPv6' } 0x88CC { 'LLDP' } default { if ($typ -le 1500) { '802.3 len' } else { '' } } }
                Say ("  #{0,-3} {1,6:N1} s  len {2,4}  st {3:X2}  {4} <- {5}  type {6:X4} {7}" -f $count, $sw.Elapsed.TotalSeconds, ($len - 4), $st, $dst, $src, $typ, $tn)
                $shown++
            }
            $next = $np
            $bn = $next - 1; if ($bn -lt $PST) { $bn = $PSP - 1 }
            OutB ($B + 0x03) $bn        # BNRY: give the pages back
        }
        if ($ovw) { break }
    }
    $cnt = @((InB ($B + 0x0D)), (InB ($B + 0x0E)), (InB ($B + 0x0F)))
    OutB $CR 0x21                   # stop
    OutB $TCR 0x02
    OutB $RCR 0x20
    $null = InB $ISR                # last access a read
    Say ("  tally counters (frame align, CRC, missed): {0}" -f (Hex $cnt))
    if ($DryRun) { return $true }
    if ($count -gt 0 -and $bad -eq 0) { Say "end: received $count frames from the cable in $([int]$sw.Elapsed.TotalSeconds) s. Next: send one frame (ARP request) and see the reply."; return $true }
    if ($count -eq 0) { Say "end: no frames. Check the link LED on the card and the switch, and the card's media setting (10Base-T vs BNC/AUI: a jumper or its setup utility). Most switches still do 10 Mbit half duplex; some newer ones do not. Try -Promisc and a longer -Seconds."; return $false }
    Say "end: $count frames, then a ring problem. Paste this log."
    return $false
}

# ---- one ARP request on the cable (-Arp) ----
# Sends ONE broadcast ARP probe (RFC 5227: sender IP 0.0.0.0, so this card
# claims no address and cannot clash with anything) asking who has -Target
# (default: this PC's IPv4 default gateway), then listens up to 5 s for the
# unicast ARP reply to our MAC.  Polled, no IRQ line.
function Test-Arp() {
    $t = $Target
    if (-not $t) {
        $rt = Get-NetRoute -DestinationPrefix 0.0.0.0/0 -ErrorAction SilentlyContinue | Sort-Object RouteMetric | Select-Object -First 1
        if ($rt) { $t = $rt.NextHop }
    }
    if (-not $t) { Say "no -Target and no IPv4 default gateway found; give -Target a.b.c.d"; return $false }
    $tip = ([System.Net.IPAddress]::Parse($t)).GetAddressBytes()
    Say "--- step 8: one ARP probe (sender IP 0.0.0.0) for $t, then listen 5 s for the reply ---"
    $m = $script:mac
    $fr = New-Object byte[] 60
    for ($i = 0; $i -lt 6; $i++) { $fr[$i] = 0xFF; $fr[6 + $i] = $m[$i]; $fr[22 + $i] = $m[$i] }
    $fr[12] = 0x08; $fr[13] = 0x06                # ARP
    $fr[14] = 0x00; $fr[15] = 0x01                # Ethernet
    $fr[16] = 0x08; $fr[17] = 0x00                # IPv4
    $fr[18] = 6; $fr[19] = 4
    $fr[20] = 0x00; $fr[21] = 0x01                # request
    # 28-31 sender IP 0.0.0.0, 32-37 target MAC 0
    for ($i = 0; $i -lt 4; $i++) { $fr[38 + $i] = $tip[$i] }
    $PST = 0x46; $PSP = 0x80
    OutB $CR 0x21
    OutB $DCR 0x49
    OutB $RBCR0 0x00
    OutB $RBCR1 0x00
    OutB $RCR 0x20
    OutB $TCR 0x02
    OutB ($B + 0x04) 0x40           # TPSR 40h: pages 40-45 for the frame
    OutB ($B + 0x01) $PST
    OutB ($B + 0x02) $PSP
    OutB ($B + 0x03) $PST
    OutB $ISR 0xFF
    OutB $IMR 0x00
    OutB $CR 0x61
    for ($i = 0; $i -lt 6; $i++) { OutB ($B + 1 + $i) $m[$i] }
    for ($i = 0; $i -lt 8; $i++) { OutB ($B + 8 + $i) 0x00 }
    OutB ($B + 0x07) ($PST + 1)
    OutB $CR 0x21
    Set-Remote 0x4000 60 0x12
    for ($i = 0; $i -lt 60; $i += 2) { OutW $DATA ([int]$fr[$i] -bor ([int]$fr[$i + 1] -shl 8)) }
    if (-not (Wait-Rdc "frame write")) { OutB $CR 0x21; $null = InB $ISR; return $false }
    OutB $CR 0x22                   # start
    OutB $TCR 0x00                  # normal: on the wire
    OutB $RCR 0x04                  # our MAC + broadcast
    OutB $ISR 0xFF
    OutB ($B + 0x05) 60
    OutB ($B + 0x06) 0
    OutB $CR 0x26                   # transmit, once
    $sw = [Diagnostics.Stopwatch]::StartNew()
    do { $iv = InB $ISR } while (-not $DryRun -and -not ($iv -band 0x0A) -and $sw.ElapsedMilliseconds -lt 500)
    $tsr = InB ($B + 0x04)
    Say ("  sent: ISR {0:X2}, TSR {1:X2} (PTX=01 COL=04 ABT=08 CRS=10 CDH=40), {2} ms" -f $iv, $tsr, $sw.ElapsedMilliseconds)
    $txOk = ($tsr -band 0x01)
    $next = $PST + 1; $got = $null; $seen = 0
    $sw = [Diagnostics.Stopwatch]::StartNew()
    while (-not $DryRun -and $sw.Elapsed.TotalSeconds -lt 5 -and -not $got) {
        $iv = InB $ISR
        if ($iv -band 0x10) { Say "  ring overflow"; break }
        if (-not ($iv -band 0x05)) { continue }
        OutB $ISR ($iv -band 0x05)
        $curr = Get-Curr
        $guard = 0
        while ($next -ne $curr -and $guard -lt 64) {
            $guard++
            $h = Read-Ram ($next * 256) 4
            $np = $h[1]
            if ($np -lt $PST -or $np -ge $PSP) { Say ("  bad ring header {0}" -f (Hex $h)); $sw = $null; break }
            $f = Read-Ram ($next * 256 + 4) 42
            $seen++
            $isArpReply = ($f[12] -eq 0x08 -and $f[13] -eq 0x06 -and $f[20] -eq 0 -and $f[21] -eq 2)
            $fromT = ($f[28] -eq $tip[0] -and $f[29] -eq $tip[1] -and $f[30] -eq $tip[2] -and $f[31] -eq $tip[3])
            $toUs = (($f[0..5] | ForEach-Object { '{0:X2}' -f $_ }) -join ':') -eq (($m | ForEach-Object { '{0:X2}' -f $_ }) -join ':')
            $smac = ($f[22..27] | ForEach-Object { '{0:X2}' -f $_ }) -join ':'
            Say ("  rx {0,5:N2} s: {1} <- {2} type {3:X2}{4:X2}{5}" -f $sw.Elapsed.TotalSeconds, (($f[0..5] | ForEach-Object { '{0:X2}' -f $_ }) -join ':'),
                 (($f[6..11] | ForEach-Object { '{0:X2}' -f $_ }) -join ':'), $f[12], $f[13], $(if ($isArpReply) { "  ARP reply: $(($f[28..31]) -join '.') is at $smac" } else { '' }))
            if ($isArpReply -and $fromT -and $toUs) { $got = $smac }
            $next = $np
            $bn = $next - 1; if ($bn -lt $PST) { $bn = $PSP - 1 }
            OutB ($B + 0x03) $bn
        }
        if (-not $sw) { break }
    }
    OutB $CR 0x21                   # stop
    OutB $TCR 0x02
    OutB $RCR 0x20
    $null = InB $ISR                # last access a read
    if ($DryRun) { return $true }
    if ($got) {
        $win = Get-NetNeighbor -IPAddress $t -ErrorAction SilentlyContinue | Select-Object -First 1
        $wm = $(if ($win) { $win.LinkLayerAddress -replace '-', ':' } else { '(not in the Windows ARP cache)' })
        Say "end: ARP round trip OK. $t answered our NE2000: it is at $got (Windows sees $wm). The card sends and receives on the cable."
        return $true
    }
    if (-not $txOk) { Say "end: the frame was not sent cleanly (TSR above). Check the link LED and media setting, then paste this log."; return $false }
    Say "end: sent, but no ARP reply from $t in 5 s ($seen other frames seen). Is the NE2000 cable on the same switch/LAN as $t? Try -Target with another host on that LAN."
    return $false
}

Say ("=== ISA8888 NE2000 PROM test, base {0:X}h at {1:X4}h (it8888vdma, no DMA, no IRQ){2} ===" -f $Base, $B, $(if ($DryRun) { ' (DRY RUN)' }))
if (-not $DryRun) { Say "log: $logf" }
foreach ($p in @($ctl, $ctlDev)) { if (-not (Test-Path $p)) { Say "MISSING: $p"; Finish 1 } }
if (-not $DryRun -and (Get-Process dosbox-x, it8888ctl, it8888ctl_dev -ErrorAction SilentlyContinue)) {
    Say "Close DOSBox-X and it8888ctl first (the driver allows one user at a time)."; Finish 1
}

# ---- once-per-boot setup (same gates as dev_fdc_readid.ps1) ----
$bootEv = Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-Kernel-Boot'; Id=27} -MaxEvents 1 -ErrorAction SilentlyContinue
if ($bootEv) { $boot = $bootEv.TimeCreated.ToString("o"); $bootType = [int]$bootEv.Properties[0].Value }
else { $boot = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToString("o"); $bootType = -1 }
if ($env:ISA8888_TEST_BOOT) { $tb = $env:ISA8888_TEST_BOOT -split '\|'; $boot = $tb[0]; $bootType = [int]$tb[1] }
if ($bootType -gt 0) {
    Say "This power-on was a Windows Fast Startup resume (boot type $bootType). Do a full shutdown instead: run  shutdown /s /t 0  then switch off at the wall for 30 s, and boot."
    Finish 1
}
$tag = "ne2k-{0:x}" -f $Base
$doSetup = $true
if (Test-Path $mark) {
    $mw = (Get-Content $mark -Raw).Trim() -split '\s+'
    $what = $(if ($mw.Count -gt 1) { $mw[1] } else { "gus" })
    if ($mw[0] -eq $boot) {
        if ($what -eq $tag) { Say "NE2000 setup for this base already ran this boot; repeating only the test."; $doSetup = $false }
        else {
            Say "This boot was already set up for '$what'. A second init + bridge-iowin in one boot froze the PC (2026-12-11), and a window change after card access is a config cycle after card I/O. Shut down, power off fully, boot, then run this first."
            Finish 1
        }
    }
}

Say "> $(Split-Path -Leaf $ctlDev) state"
if (-not $DryRun) {
    $sr = Invoke-Native $ctlDev @("state"); $sc = $LASTEXITCODE
    if ($sr) { $sr -split "`r?`n" | ForEach-Object { Say "    $_" } }
    if ($sc -eq 4) { Say "BUSY: another program has the driver. Close it and run this again. Not a wedge."; Finish 1 }
    if ($sc -eq 5) { Say "A program exited with a DMA channel armed. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    if ($sc -eq 6) { Say "The driver's slow stop is latched. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
}

if ($doSetup) {
    Say "> $(Split-Path -Leaf $ctlDev) alive"
    if (-not $DryRun) {
        $ar = Invoke-Native $ctlDev @("alive"); $ac = $LASTEXITCODE
        if ($ar) { $ar -split "`r?`n" | ForEach-Object { Say "    $_" } }
        if ($ac -ne 0) { Say "The IT8888 is not answering normally (alive exit $ac). Nothing else was sent. Power off at the wall for 30 s, boot, then run this again."; Finish 1 }
    }
    Say "Card setup (first run this boot):"
    Ctl $ctl @("init") | Out-Null
    Ctl $ctl @("bridge-iowin", "0", "28", "3", "0x8000", "0x8fff") | Out-Null
    Ctl $ctl @("bridge-iowin", "3", "0", "0", "0x8000", "0x8fff") | Out-Null
    Say ("Windows: cfg5C = E3008340, cfg60 = E30087F0 (unchanged), cfg64 = {0:X8} (NE2000 {1:X}h-{2:X}h at {3:X4}h, 32 ports). cfg58 is not written." -f $cfg64, $Base, ($Base + 0x1F), $B)
    Ctl $ctl @("cfgwrite", "0x5C", "4", "0xe3008340") | Out-Null
    Ctl $ctl @("cfgwrite", "0x60", "4", "0xe30087f0") | Out-Null
    Ctl $ctl @("cfgwrite", "0x64", "4", ("0x{0:x8}" -f $cfg64)) | Out-Null
    Ctl $ctl @("cfgread", "0x64", "4") | Out-Null
    if (-not $DryRun) { "$boot $tag" | Set-Content $mark }
    Say "marker: $boot $tag"
    if (-not $KeepAspm) {
        Say "> it8888ctl_dev.exe aspm off"
        if (-not $DryRun) {
            $r = Invoke-Native $ctlDev @("aspm", "off")
            $r -split "`r?`n" | Where-Object { $_ -match 'link control|writing|read back|already|refus|fail|cannot' } |
                ForEach-Object { Say ($_ -replace '^\s*[0-9.]+ ms\s+', '  ') }
        }
    }
}

# ---- NE2000 test.  No config access from here on. ----
Say "--- step 1: read-only look at 00h-0Fh (current page, no data port, no reset port) ---"
$regs = @(); for ($i = 0; $i -lt 16; $i++) { $regs += (InB ($B + $i)) }
Say ("  {0:X}h-{1:X}h: {2}" -f $Base, ($Base + 0xF), (Hex $regs))
if (-not $DryRun) {
    if (($regs | Where-Object { $_ -ne 0xFF }).Count -eq 0) {
        Say "Every register reads FF: nothing answers at this base. Check the card's base setting (jumpers or its setup utility, and that PnP/jumperless mode is not on), that it is seated, and the cfg64 read-back above. Stopping."
        Finish 1
    }
    if ($regs[0] -eq 0xFF) { Say "CR (base+0) reads FF: not an 8390 here. Stopping."; Finish 1 }
}

Say "--- step 2: ne.c probe (CR 21h, page 1 MAR5 write, page 0 CNTR0 clear-on-read) ---"
$cr0 = InB $CR
Say ("  CR = {0:X2}" -f $cr0)
OutB $CR 0x61                       # page 1, stop, no DMA
$mar5v = InB $MAR5
OutB $MAR5 0xFF
$null = InB $CR
OutB $CR 0x21                       # page 0, stop, no DMA
$c0 = InB $CNTR0
Say ("  CNTR0 after page switch: {0:X2} (00 expected on an 8390)" -f $c0)
OutB $CR 0x61
OutB $MAR5 $mar5v                    # restore
OutB $CR 0x21
$crBack = InB $CR
Say ("  CR read back: {0:X2} (21h expected)" -f $crBack)
if (-not $DryRun -and $c0 -ne 0) { Say "CNTR0 is not 00: whatever answers here does not act like an 8390. Going on anyway, the PROM bytes will tell." }

Say "--- step 3: reset (read base+1Fh, write it back), wait for ISR bit 7 ---"
$rv = InB $RST
OutB $RST $rv
$sw = [Diagnostics.Stopwatch]::StartNew()
do { $isrv = InB $ISR } while (-not $DryRun -and -not ($isrv -band 0x80) -and $sw.ElapsedMilliseconds -lt 500)
Say ("  ISR = {0:X2} after {1} ms {2}" -f $isrv, $sw.ElapsedMilliseconds, $(if ($isrv -band 0x80) { '(reset done)' } else { '(no RST bit: going on, ne.c only warns too)' }))
OutB $ISR 0xFF                      # ack all

Say "--- step 4: PROM read, byte mode (DCR 48h), remote read of 32 bytes at 0000h ---"
OutB $CR 0x21
OutB $DCR 0x48
OutB $RBCR0 0x00
OutB $RBCR1 0x00
OutB $IMR 0x00
OutB $ISR 0xFF
OutB $RCR 0x20                      # monitor: receive nothing
OutB $TCR 0x02                      # internal loopback: send nothing
OutB $RBCR0 0x20
OutB $RBCR1 0x00
OutB $RSAR0 0x00
OutB $RSAR1 0x00
OutB $CR 0x0A                       # remote read, start
$prom = @(); for ($i = 0; $i -lt 32; $i++) { $prom += (InB $DATA) }
$isrv = InB $ISR
Say ("  PROM: {0}" -f (Hex $prom[0..15]))
Say ("        {0}" -f (Hex $prom[16..31]))
Say ("  ISR after read: {0:X2} (bit 6 RDC = remote DMA complete)" -f $isrv)

# leave the NIC stopped, interrupts masked, last access a read
OutB $CR 0x21
$null = InB $ISR

if ($DryRun) { if ($Ram) { $null = Test-Ram }; if ($Loop -or $Rx -or $Arp) { $script:mac = @(0,0,0xB4,0xB2,0x5E,0x48) }; if ($Loop) { $null = Test-Loop }; if ($Rx) { $null = Test-Rx }; if ($Arp) { $null = Test-Arp }; Finish 0 }
$doubled = $true
for ($i = 0; $i -lt 32; $i += 2) { if ($prom[$i] -ne $prom[$i + 1]) { $doubled = $false } }
if ($doubled) { $mac = @(0, 2, 4, 6, 8, 10 | ForEach-Object { $prom[$_] }); $sig = @($prom[28], $prom[30]) }
else          { $mac = $prom[0..5]; $sig = @($prom[14], $prom[15]) }
$macs = ($mac | ForEach-Object { "{0:X2}" -f $_ }) -join ':'
Say ("  width: {0}" -f $(if ($doubled) { '16-bit card (each PROM byte doubled)' } else { '8-bit style PROM (NE1000-like) or no doubling' }))
Say ("  MAC:   $macs")
Say ("  signature bytes: {0} ({1})" -f (Hex $sig), $(if ($sig[0] -eq 0x57 -and $sig[1] -eq 0x57) { 'WW: NE2000' } elseif ($sig[0] -eq 0x42 -and $sig[1] -eq 0x42) { 'BB: NE2000 clone (some)' } else { 'not WW: a clone, the MAC can still be right' }))
$allSame = (($prom | Select-Object -Unique).Count -le 1)
if ($allSame) { Say "end: every PROM byte is the same ($(Hex @($prom[0]))). The data port is not returning PROM data; the card may be in a mode that needs its setup utility, or the reads are not reaching it." ; Finish 1 }
$oui = ($mac[0..2] | ForEach-Object { "{0:X2}" -f $_ }) -join '-'
Say "PROM: the card answered and gave MAC $macs (OUI $oui)."
$script:mac = $mac
if ($Ram) { if (-not (Test-Ram)) { Finish 1 } }
if ($Loop) { if (-not (Test-Loop)) { Finish 1 } }
if ($Rx) { if (-not (Test-Rx)) { Finish 1 } }
if ($Arp) { if (-not (Test-Arp)) { Finish 1 } }
if (-not $Ram -and -not $Loop -and -not $Rx -and -not $Arp) { Say "end. Next: -Ram (buffer RAM test) or -Loop (internal loopback frame)." }
Finish 0
