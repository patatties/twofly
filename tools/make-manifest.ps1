# Writes dist\twofly-manifest.txt (LF line endings) for a GitHub release of TwoFly.
#   version <x.y.z>
#   launcher <x.y.z> <sha256> <size> TwoFly.exe
#   file <sha256> <size> <path under Documents\My Games\TwoFly> <asset name>   (one per file in dist\data, if any)
#   feedback <discord webhook url>                                             (only with -Feedback)
# Every file named in it must be uploaded as a release asset with exactly that asset name.
# It holds the hash of the exe, so sign first (tools\sign.ps1): as soon as signing is set up on this PC an exe without a right
# signature is refused, unless you say -Unsigned.
# Usage: powershell -ExecutionPolicy Bypass -File tools\make-manifest.ps1 [-Feedback <webhook url>] [-Unsigned]
param([string]$Feedback = '', [switch]$Unsigned, [string]$Signing = 'C:\DEV\GamesDev\_tools\signing')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$version = (Get-Content "$root\VERSION" -Raw).Trim()
$exe = "$root\dist\TwoFly.exe"
if (-not (Test-Path $exe)) { throw 'dist\TwoFly.exe is missing: build first (tools\build.ps1)' }
if (-not $Unsigned) {
    & "$PSScriptRoot\sign.ps1" -Check -Signing $Signing | Out-Null
    if ($LASTEXITCODE -ne 3) {  # 3 = signing is not set up here
        & "$PSScriptRoot\sign.ps1" -Verify $exe -Signing $Signing | Write-Host
        if ($LASTEXITCODE) { throw 'dist\TwoFly.exe has no right signature: first tools\sign.ps1 dist\TwoFly.exe (or give -Unsigned)' }
    }
}
function Hash($p) { (Get-FileHash -Algorithm SHA256 $p).Hash.ToLower() }
$lines = @("version $version", "launcher $version $(Hash $exe) $((Get-Item $exe).Length) TwoFly.exe")
# Separate files TwoFly keeps under My Games\TwoFly: put them in dist\data\<path>. The asset name is the
# path with '\' replaced by '-' (asset names cannot hold folders).
$data = "$root\dist\data"
if (Test-Path $data) {
    Get-ChildItem $data -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($data.Length + 1)
        $asset = $rel -replace '[\\/ ]', '-'
        $lines += "file $(Hash $_.FullName) $($_.Length) $rel $asset"
    }
}
if ($Feedback) { $lines += "feedback $Feedback" }
$text = ($lines -join "`n") + "`n"
[IO.File]::WriteAllText("$root\dist\twofly-manifest.txt", $text, (New-Object Text.UTF8Encoding $false))
Write-Host "dist\twofly-manifest.txt:"
Write-Host $text
