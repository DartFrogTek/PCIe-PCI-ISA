# set_channel_mask.ps1 (2026-12-14): which DDMA channels the it8888vdma
# driver may unmask.  Writes the DWORD "ChannelAllowMask" under the IT8888's
# Enum\<instance>\Device Parameters key; the driver reads it once when it
# starts, so it takes effect after the next full power-off and boot.
# No card or bus access.  Run elevated.
#
#   .\set_channel_mask.ps1                 # show the current value
#   .\set_channel_mask.ps1 -Mask 0x0E      # channels 1, 2, 3 (floppy controller fitted: DMA 2)
#   .\set_channel_mask.ps1 -Mask 0x0A      # channels 1 and 3 (PicoGUS only, the build default)
#   .\set_channel_mask.ps1 -Remove         # back to the build default (0A)
#
# Bit n = channel n.  Bit 4 (the cascade) is always dropped by the driver.
# Allow a channel only while a fitted card drives its DREQ line: unmasking a
# channel whose DREQ floats froze the bus (rule 3).

param(
    [string]$Mask = "",
    [switch]$Remove
)
$ErrorActionPreference = "Stop"
$dev = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match 'VEN_1283&DEV_8888' } | Select-Object -First 1
if (-not $dev) { Write-Host "No IT8888 (PCI VEN_1283 DEV_8888) present."; exit 1 }
$key = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.InstanceId)\Device Parameters"
Write-Host "IT8888: $($dev.InstanceId)"
Write-Host "key:    $key"
if (-not (Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
$cur = (Get-ItemProperty -Path $key -Name ChannelAllowMask -ErrorAction SilentlyContinue).ChannelAllowMask
Write-Host ("now:    {0}" -f $(if ($null -eq $cur) { "not set (driver default 0A)" } else { "0x{0:X2}" -f $cur }))
if ($Remove) {
    Remove-ItemProperty -Path $key -Name ChannelAllowMask -ErrorAction SilentlyContinue
    Write-Host "removed: the driver uses its default (0A) after the next power-off and boot."
    exit 0
}
if ($Mask -ne "") {
    $v = [Convert]::ToInt32(($Mask -replace '^0x', ''), 16) -band 0xEF
    New-ItemProperty -Path $key -Name ChannelAllowMask -PropertyType DWord -Value $v -Force | Out-Null
    Write-Host ("set:    0x{0:X2}. It takes effect after a full power-off (wall switch, 30 s) and boot; check with it8888ctl_dev.exe state ('channel allow mask')." -f $v)
}
exit 0
