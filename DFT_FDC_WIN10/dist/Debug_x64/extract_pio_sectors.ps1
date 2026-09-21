$base = (Get-Location).Path
$imgPath = Join-Path $base "disk360_a.img"

if (!(Test-Path $imgPath)) {
    throw "Missing $imgPath"
}

$img = [IO.File]::ReadAllBytes($imgPath)

0,1,2,3,18 | % {
    $lba = $_
    $out = Join-Path $base ("pio_from_img_lba{0:D3}.bin" -f $lba)

    $buf = New-Object byte[] 512
    [Array]::Copy($img, $lba * 512, $buf, 0, 512)

    [IO.File]::WriteAllBytes($out, $buf)
    "wrote $out"
}
