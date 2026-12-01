# ddma_diag.ps1 - one-shot IT8888 DDMA failure-stage diagnostic for PicoGUS (GUS mode).
#
# Run from DFT_VMDA8\it8888vdma_win10_predosbox in an elevated PowerShell:
#   Unblock-File .\ddma_diag.ps1
#   .\ddma_diag.ps1                      # ch1, RAM->ISA (GUS DRAM upload), 4096 bytes
#   .\ddma_diag.ps1 -Dir 1               # ISA->RAM
#   .\ddma_diag.ps1 -Ctrl 0x21           # different GF1 DMA control byte
#   .\ddma_diag.ps1 -NoFixBme            # observe only, don't touch bridge command regs
#
# What it does, in order:
#   1. Reads the PCI command/status of root port, IT8893 and IT8888 and reports
#      whether Bus Master Enable is set on each.  The IT8888 performs DDMA as a
#      PCI *master*; the IT8893 only forwards secondary->primary memory writes if
#      ITS OWN bit 2 is set.  Sets it on the bridges unless -NoFixBme.
#   2. Standard init (init, bridge-iowin x2, cfg 5C/60), low DMA buffer, pattern fill.
#   3. Arms DDMA on the channel and snapshots the slave block (+0..+5 current
#      address/count, +8 status) BEFORE the GUS kick.
#   4. Kicks the GF1 DMA engine, waits, snapshots again, dumps the buffer head,
#      reads IT8888 PCI status (master/target abort bits) and GUS DRAM.
#   5. Prints which stage failed, based on the deltas.
#
# POST-TC RULE (learned 2026-12-01): after a completed transfer the IT8888 stops
# claiming the DDMA slave window; reading +0..+5 then returns FF (master abort)
# and the next access hard-freezes the machine.  So after the kick this script
# reads ONLY normal ISA I/O (GUS DRAM, GUS DMA state) and the RAM buffer, reads
# +8 once (optional, -ReadStatusAfter), then master-clears the channel.
#
# Interpretation (see the summary at the end):
#   +8 bits 7:4 never set           -> PicoGUS never asserted DREQ on this channel
#   request set, count unchanged    -> IT8888 saw DREQ but ran no cycles (DACK/arbiter/BME)
#   count moved, status RMA (0x2000)-> cycles ran, memory write master-aborted (bridge BME)
#   count moved, no RMA, RAM/DRAM   -> wrong address (page/extended bit) or wrong direction
#     unchanged
#   count moved, data landed        -> DDMA works; it was the GUS side all along

param(
    [string]$Exe   = ".\dist\Debug_x64\it8888ctl.exe",
    [int]$Channel  = 1,
    [ValidateSet(1, 2)][int]$Dir = 2,      # 1 = ISA->RAM, 2 = RAM->ISA
    [string]$GusBase = "0x8240",
    [string]$DramAddr = "0x0000",
    [string]$Ctrl  = "0x01",
    [int]$Count    = 4096,
    [string]$Pattern = "0xA5",
    [string]$ArmFlags = "0x2C0",            # NO_CFG_INIT | UNMASK | MASTER_CLEAR
    [int]$SettleMs = 500,
    [int[]]$Root   = @(0, 28, 3),
    [int[]]$It8893 = @(3, 0, 0),
    [switch]$NoFixBme,
    [switch]$ReadStatusAfter     # read +8 once after the kick (was safe in testing; +0..+5 was not)
)

$ErrorActionPreference = "Continue"

function Run { param([string[]]$a) $o = & $Exe @a 2>&1; $o | ForEach-Object { Write-Host "  $_" -ForegroundColor DarkGray }; return ($o -join "`n") }
function Hex { param($s, $pat)
    if ($s -match $pat) { return [Convert]::ToUInt32($matches[1], 16) }
    if ($s -match '=0x([0-9a-fA-F]+)\s*$') { return [Convert]::ToUInt32($matches[1], 16) }
    return $null }

function CfgReadBdf { param($b, $d, $f, $off, $w)
    $o = Run @("pci-cfgread", $b, $d, $f, ("0x{0:x2}" -f $off), $w)
    return Hex $o 'value=0x([0-9a-fA-F]+)'
}
function CfgWriteBdf { param($b, $d, $f, $off, $w, $v)
    Run @("pci-cfgwrite", $b, $d, $f, ("0x{0:x2}" -f $off), $w, ("0x{0:x}" -f $v)) | Out-Null
}
function CfgRead { param($off, $w) $o = Run @("cfgread", ("0x{0:x2}" -f [int]$off), $w); return Hex $o 'value=0x([0-9a-fA-F]+)' }
function DdmaR8 { param($ch, $off) $o = Run @("ddma-r8", $ch, ("0x{0:x}" -f $off)); return Hex $o 'value=0x([0-9a-fA-F]+)' }

function Snapshot { param($label)
    Write-Host "`n--- DDMA ch$Channel slave block: $label ---" -ForegroundColor Cyan
    $a0 = DdmaR8 $Channel 0; $a1 = DdmaR8 $Channel 1; $a2 = DdmaR8 $Channel 2; $a3 = DdmaR8 $Channel 3
    $c0 = DdmaR8 $Channel 4; $c1 = DdmaR8 $Channel 5
    $st = DdmaR8 $Channel 8     # NOTE: reading +8 clears TC bits (8237 semantics); read once per snapshot
    $addr  = ($a3 -shl 24) -bor ($a2 -shl 16) -bor ($a1 -shl 8) -bor $a0
    $count = ($c1 -shl 8) -bor $c0
    $reqBit = 1 -shl (4 + ($Channel -band 3))
    $tcBit  = 1 -shl ($Channel -band 3)
    Write-Host ("  current addr = 0x{0:X8}   current count = 0x{1:X4}   status(+8) = 0x{2:X2}  [req={3} tc={4}]" -f `
        $addr, $count, $st, (($st -band $reqBit) -ne 0), (($st -band $tcBit) -ne 0))
    return @{ Addr = $addr; Count = $count; Status = $st; Req = (($st -band $reqBit) -ne 0); Tc = (($st -band $tcBit) -ne 0) }
}

function PciStatusDecode { param($cs)
    $s = $cs -shr 16
    $bits = @()
    if ($s -band 0x8000) { $bits += "DPE" }
    if ($s -band 0x4000) { $bits += "SSE" }
    if ($s -band 0x2000) { $bits += "RMA(master-abort)" }
    if ($s -band 0x1000) { $bits += "RTA(target-abort)" }
    if ($s -band 0x0800) { $bits += "STA" }
    if ($s -band 0x0100) { $bits += "MDPE" }
    if ($bits.Count -eq 0) { $bits += "clean" }
    return ("cmd=0x{0:X4} status=0x{1:X4} [{2}]  IO={3} MEM={4} BME={5}" -f ($cs -band 0xFFFF), $s, ($bits -join ","), `
        (($cs -band 1) -ne 0), (($cs -band 2) -ne 0), (($cs -band 4) -ne 0))
}

# ------------------------------------------------------------------ 1. bridges
Write-Host "==== 1. PCI command/status along the master path ====" -ForegroundColor Cyan
$csRoot = CfgReadBdf $Root[0] $Root[1] $Root[2] 0x04 4
$cs8893 = CfgReadBdf $It8893[0] $It8893[1] $It8893[2] 0x04 4
$cs8888 = CfgRead 0x04 4
Write-Host ("root port {0}:{1}.{2}  " -f $Root[0], $Root[1], $Root[2])   -NoNewline; Write-Host (PciStatusDecode $csRoot)
Write-Host ("IT8893    {0}:{1}.{2}  " -f $It8893[0], $It8893[1], $It8893[2]) -NoNewline; Write-Host (PciStatusDecode $cs8893)
Write-Host "IT8888           " -NoNewline; Write-Host (PciStatusDecode $cs8888)

$bmeFixed = $false
if (-not $NoFixBme) {
    foreach ($b in @(@{n="root port"; bdf=$Root; cs=$csRoot}, @{n="IT8893"; bdf=$It8893; cs=$cs8893})) {
        if (($b.cs -band 4) -eq 0) {
            Write-Host ("Setting Bus Master Enable on {0}" -f $b.n) -ForegroundColor Yellow
            CfgWriteBdf $b.bdf[0] $b.bdf[1] $b.bdf[2] 0x04 2 (($b.cs -band 0xFFFF) -bor 4)
            $bmeFixed = $true
        }
    }
    if ($bmeFixed) {
        $csRoot = CfgReadBdf $Root[0] $Root[1] $Root[2] 0x04 4
        $cs8893 = CfgReadBdf $It8893[0] $It8893[1] $It8893[2] 0x04 4
        Write-Host "after fix: root " -NoNewline; Write-Host (PciStatusDecode $csRoot)
        Write-Host "after fix: 8893 " -NoNewline; Write-Host (PciStatusDecode $cs8893)
    }
}

# ------------------------------------------------------------------ 2. init
Write-Host "`n==== 2. init + buffer ====" -ForegroundColor Cyan
Run @("clear-errors") | Out-Null
Run @("init") | Out-Null
Run @("bridge-iowin", $Root[0], $Root[1], $Root[2], "0x8000", "0x8fff") | Out-Null
Run @("bridge-iowin", $It8893[0], $It8893[1], $It8893[2], "0x8000", "0x8fff") | Out-Null
Run @("cfgwrite", "0x5C", "4", "0xe3008340") | Out-Null
Run @("cfgwrite", "0x60", "4", "0xe2008240") | Out-Null
$cfgCh = CfgRead (0x40 + 4 * [int][math]::Floor($Channel / 2)) 4
$field = if ($Channel % 2) { $cfgCh -shr 16 } else { $cfgCh -band 0xFFFF }
Write-Host ("ch{0} cfg field = 0x{1:X4}  base=0x{2:X4} enable={3} extaddr={4} width={5}" -f $Channel, $field, ($field -band 0xFFF0), `
    (($field -band 1) -ne 0), (($field -band 8) -ne 0), @("8-bit","16-bit","32-bit","?")[(($field -shr 1) -band 3)])
$cfg48 = CfgRead 0x48 4
Write-Host ("cfg48 = 0x{0:X8}  PPDMA global={1} per-ch mask=0x{2:X2}  (want 0 / 0x00 so DREQ goes to DDMA, not PC/PCI)" -f $cfg48, `
    ((($cfg48 -shr 4) -band 1) -ne 0), ($cfg48 -band 0xEF))
$cfg54 = CfgRead 0x54 4
Write-Host ("cfg54 = 0x{0:X8}  DDMA-concurrent={1}" -f $cfg54, ((($cfg54 -shr 31) -band 1) -ne 0))

Run @("ddma-clear") | Out-Null
Run @("dma-free") | Out-Null
Run @("dma-alloc-low", "65536") | Out-Null
$dmaInfo = Run @("dma-info")
$logical = Hex $dmaInfo 'logical[^0-9a-fA-Fx]*0x([0-9a-fA-F]+)'
if ($null -eq $logical) { $logical = Hex $dmaInfo '0x([0-9a-fA-F]{6,})' }
Write-Host ("DMA buffer logical = 0x{0:X8}  (must be < 0x01000000 while extaddr=0)" -f $logical)
Run @("dma-fill", "0", $Count, $Pattern) | Out-Null
if ($Dir -eq 2) { Run @("gus-dram-fill-safe", $GusBase, $DramAddr, $Count, "0x00") | Out-Null }

# ------------------------------------------------------------------ 3. arm + before
Write-Host "`n==== 3. arm ====" -ForegroundColor Cyan
Run @("trace-clear") | Out-Null
Run @("ddma-arm", $Channel, $Dir, "0", $Count, $ArmFlags) | Out-Null
Run @("ddma-start") | Out-Null
$before = Snapshot "armed, before kick"

# ------------------------------------------------------------------ 4. kick + after
Write-Host "`n==== 4. GF1 DMA kick ====" -ForegroundColor Cyan
$kick = Run @("gus-dma-kick", $GusBase, $DramAddr, $Ctrl, $SettleMs)
$gusAddrAfter = Hex $kick 'addr_after\s*=0x([0-9a-fA-F]+)'
$gusCtrlAfter = Hex $kick 'ctrl_after\s*=0x([0-9a-fA-F]+)'
Start-Sleep -Milliseconds 200

# Payload checks FIRST, all via ordinary ISA I/O / kernel memory - never the DDMA window.
Write-Host "`n--- payload (read before touching the DDMA window) ---" -ForegroundColor Cyan
Write-Host "GUS DRAM head:";    $dram = Run @("gus-dram-dump", $GusBase, $DramAddr, "32")
Write-Host "RAM buffer head:";  $ram  = Run @("dma-dump", "0", "32")
Run @("gus-dma-state-safe", $GusBase) | Out-Null
$cs8888b = CfgRead 0x04 4
$ss8893  = CfgReadBdf $It8893[0] $It8893[1] $It8893[2] 0x1E 2
Write-Host ("IT8888 after: {0}" -f (PciStatusDecode $cs8888b))
Write-Host ("IT8893 secondary status = 0x{0:X4}  (0x2000 = master abort seen on the ISA8888's PCI side)" -f $ss8893)

$after = @{ Addr = $before.Addr; Count = $before.Count; Status = 0; Req = $false; Tc = $false }
if ($ReadStatusAfter) {
    $st = DdmaR8 $Channel 8
    $after.Status = $st
    $after.Tc  = (($st -band (1 -shl ($Channel -band 3))) -ne 0)
    $after.Req = (($st -band (1 -shl (4 + ($Channel -band 3)))) -ne 0)
    Write-Host ("status(+8) after = 0x{0:X2} [req={1} tc={2}]" -f $st, $after.Req, $after.Tc)
}

# Tear the channel down before anything else goes near the slave window.
Run @("ddma-clear") | Out-Null

$pat = [Convert]::ToUInt32($Pattern, 16)
$dramHasPattern = ($dram -match ('(?i)(\b{0:x2}\b[\s,]*){{4,}}' -f $pat))
$dramPatCount = ([regex]::Matches($dram, ('(?i)\b{0:x2}\b' -f $pat))).Count

# ------------------------------------------------------------------ 5. verdict
Write-Host "`n==== 5. verdict ====" -ForegroundColor Cyan
$rma = (($cs8888b -shr 16) -band 0x2000) -ne 0
$gusTc = ($null -ne $gusCtrlAfter) -and (($gusCtrlAfter -band 0x40) -ne 0)
$gusMoved = ($null -ne $gusAddrAfter) -and ($gusAddrAfter -ne 0)
Write-Host ("GUS: addr_after=0x{0:X4} ctrl_after=0x{1:X2} (tc_irq={2})   IT8888 RMA={3}   DRAM pattern bytes in first 32: {4}" -f `
    $gusAddrAfter, $gusCtrlAfter, $gusTc, $rma, $dramPatCount)

if ($gusTc -and $Dir -eq 2 -and $dramPatCount -ge 24) {
    Write-Host "DDMA WORKS end to end: GUS saw TC, DRAM holds the RAM pattern. Remaining work is procedure (no slave-window reads after TC) and the DOSBox bridge." -ForegroundColor Green
} elseif ($gusTc -and $Dir -eq 2) {
    Write-Host "Cycles ran (GUS saw TC) but DRAM does not show the pattern: wrong DRAM address window / GF1 addr mode, or the IT8888 read the wrong RAM (check RMA, extaddr, buffer <16MB)." -ForegroundColor Yellow
} elseif ($gusTc -and $Dir -eq 1) {
    Write-Host "Cycles ran (GUS saw TC) for ISA->RAM; compare the RAM buffer head above with the DRAM fill value." -ForegroundColor Yellow
} elseif (-not $gusMoved) {
    Write-Host "STAGE A: GUS DMA address never advanced - no DACK cycles. PicoGUS DMA channel setting, GF1 ctrl byte, or IT8888 never saw DREQ$Channel." -ForegroundColor Yellow
} else {
    Write-Host "GUS address moved but no TC: transfer started and stalled (IT8888 lost the PCI bus / RMA / count mismatch). See status bits above." -ForegroundColor Yellow
}
Write-Host "`ntrace:"; Run @("trace") | Out-Null
