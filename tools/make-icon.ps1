# Makes res\twofly.ico: a green "TF" on the turquoise of the old TwoFly logo.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot -Parent
$sizes = 256, 48, 32, 16
$pngs = @()
foreach ($s in $sizes) {
    $b = New-Object System.Drawing.Bitmap $s, $s
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.SmoothingMode = 'AntiAlias'
    $g.TextRenderingHint = 'AntiAliasGridFit'
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.FillEllipse((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(74, 247, 231))), 0, 0, $s - 1, $s - 1)
    $font = New-Object System.Drawing.Font 'Arial Black', ([single]($s * 0.36)), ([System.Drawing.FontStyle]::Italic), ([System.Drawing.GraphicsUnit]::Pixel)
    $sf = New-Object System.Drawing.StringFormat
    $sf.Alignment = 'Center'
    $sf.LineAlignment = 'Center'
    $shadow = New-Object System.Drawing.RectangleF ([single]($s * 0.04)), ([single]($s * 0.04)), ([single]$s), ([single]$s)
    $face = New-Object System.Drawing.RectangleF 0, 0, ([single]$s), ([single]$s)
    $g.DrawString('TF', $font, (New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(0, 90, 40))), $shadow, $sf)
    $g.DrawString('TF', $font, (New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(10, 193, 66))), $face, $sf)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $b.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $pngs += , ($ms.ToArray())
    $b.Dispose()
}
$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count)
$off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]
    $d = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([uint16]1); $bw.Write([uint16]32)
    $bw.Write([uint32]$pngs[$i].Length); $bw.Write([uint32]$off)
    $off += $pngs[$i].Length
}
foreach ($p in $pngs) { $bw.Write($p) }
[System.IO.File]::WriteAllBytes("$root\res\twofly.ico", $out.ToArray())
