# driver_safety_check.ps1 (2026-12-14): checks for the it8888vdma safety
# changes (single owner, close record, channel allow mask, GET_STATE).
#
#   .\driver_safety_check.ps1 state         # GET_FEATURES + GET_STATE only: no hardware access at all
#   .\driver_safety_check.ps1 hold [-Seconds 60]
#        # opens the driver, makes ONE hardware call (GET_INFO: config reads only,
#        # the same as `it8888ctl info`) so this handle becomes the owner, then holds
#        # the handle open.  While it holds, another program's hardware calls must
#        # fail with error 32 (ERROR_SHARING_VIOLATION).  Run only with the card idle
#        # (no DOSBox-X, no tool stage running).
#
# Never arms DMA, never writes ports or config.
param(
    [Parameter(Mandatory)][ValidateSet("state", "hold")][string]$Mode,
    [int]$Seconds = 60
)
$ErrorActionPreference = "Stop"

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class It8888Safety {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Ansi)]
    public static extern SafeFileHandle CreateFileA(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool DeviceIoControl(SafeFileHandle h, uint code, IntPtr inBuf, uint inLen, byte[] outBuf, uint outLen, out uint ret, IntPtr ov);
    static uint Ctl(uint index) { return (0x8888u << 16) | (index << 2); }   // METHOD_BUFFERED, FILE_ANY_ACCESS
    public static readonly uint GET_INFO = Ctl(0x800), GET_FEATURES = Ctl(0x890), GET_STATE = Ctl(0x891);
    public static SafeFileHandle Open() {
        return CreateFileA(@"\\.\IT8888VDMA", 0xC0000000u, 3u, IntPtr.Zero, 3u, 0x80u, IntPtr.Zero);
    }
    public static int Call(SafeFileHandle h, uint code, byte[] outBuf) {
        uint r;
        if (!DeviceIoControl(h, code, IntPtr.Zero, 0, outBuf, (uint)outBuf.Length, out r, IntPtr.Zero))
            return -Marshal.GetLastWin32Error();
        return (int)r;
    }
}
"@

function U32([byte[]]$b, [int]$o) { [BitConverter]::ToUInt32($b, $o) }

$h = [It8888Safety]::Open()
if ($h.IsInvalid) { "cannot open \\.\IT8888VDMA (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))"; exit 1 }
try {
    $f = New-Object byte[] 4
    $n = [It8888Safety]::Call($h, [It8888Safety]::GET_FEATURES, $f)
    if ($n -lt 0) { "GET_FEATURES failed (error $(-$n)): an older driver"; exit 1 }
    $feat = U32 $f 0
    "driver features {0:X8}" -f $feat
    $names = [ordered]@{ 0x10 = "single owner"; 0x20 = "close record"; 0x40 = "channel allow mask"; 0x80 = "8237 16-bit decode fix";
                         0x100 = "DPC one-shot"; 0x200 = "WAIT_IRQ in its own queue"; 0x400 = "no DMA free while armed";
                         0x800 = "rule 6 watch (Part E)"; 0x1000 = "slow stop / gate (Part E)" }
    # GetEnumerator: an [ordered] table indexed with an int reads by position, not key.
    foreach ($e in $names.GetEnumerator()) { "  {0,-26} {1}" -f $e.Value, $(if ($feat -band $e.Key) { "ON" } else { "not in this driver" }) }

    if ($Mode -eq "hold") {
        $info = New-Object byte[] 512
        $n = [It8888Safety]::Call($h, [It8888Safety]::GET_INFO, $info)
        if ($n -lt 0) { "GET_INFO failed (error $(-$n))$(if (-$n -eq 32) { ': another program owns the driver now' })"; exit 1 }
        "this handle is now the owner (GET_INFO ok)."
    }

    $s = New-Object byte[] 80
    $n = [It8888Safety]::Call($h, [It8888Safety]::GET_STATE, $s)
    if ($n -lt 0) { "GET_STATE failed (error $(-$n)): an older driver"; exit 1 }
    $flags = U32 $s 8
    "state: owned={0} (pid {1}){2}; armed={3} (ch {4}, flags {5:X8}); abandoned={6} (ch {7}, flags {8:X8}, pid {9}, total {10})" -f `
        [bool]($flags -band 1), (U32 $s 12), $(if ($flags -band 2) { ", the caller" } else { "" }),
        [bool]($flags -band 4), $s[20], (U32 $s 24), [bool]($flags -band 8), $s[21], (U32 $s 28), (U32 $s 32), (U32 $s 36)
    "channel allow mask {0:X2}; refused: not owner {1}, channel {2}, DMA free while armed {3}" -f (U32 $s 16), (U32 $s 40), (U32 $s 44), (U32 $s 48)
    if ($feat -band 0x1800) {
        "slow stop latched={0}; rule 6 write pending={1}  (it8888ctl safety shows the counters)" -f [bool]($flags -band 0x10), [bool]($flags -band 0x20)
        if ($flags -band 0x10) { "SLOW STOP: the driver measured a slow access and refuses all card access: power off at the wall before the next card use." }
    }

    if ($Mode -eq "hold") {
        "holding the handle for $Seconds s: in another window, a hardware call (e.g. it8888ctl info) must now fail with error 32."
        Start-Sleep -Seconds $Seconds
        "releasing the handle."
    }
} finally { $h.Dispose() }
