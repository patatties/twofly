# A copy of TwoFly.exe with a note after it (update.h ExeNote): a download link in it is used without pasting, goes to the settings,
# stays gone once removed, and is still there after an update. With signed exes: test-signing.ps1. Nothing is asked from the internet: the link points to a port of this PC
# where nothing listens. usage: powershell -ExecutionPolicy Bypass -File tools\test-note.ps1 [-Exe dist\TwoFly.exe]
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe")
$ErrorActionPreference = 'Stop'
$out = Join-Path $env:TEMP 'twofly-note-test'
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
$code = 'NOTE-TEST-CODE-1234'; $link = "http://127.0.0.1:9/#$code"; $script:failed = 0
function Check([string]$what, [bool]$ok) { if ($ok) { "PASS $what" } else { "FAIL $what"; $script:failed++ } }
function Note([string]$text) {
    $b = New-Object byte[] 512; $t = [Text.Encoding]::ASCII.GetBytes("`nTWOFLY-NOTE-1`n$text"); [Array]::Copy($t, $b, $t.Length); , $b
}
function Sha([byte[]]$b) { -join ([Security.Cryptography.SHA256]::Create().ComputeHash($b) | ForEach-Object { $_.ToString('x2') }) }
function Run([string]$name, [hashtable]$more) {  # one start of the exe in $out\$name; returns its log
    $d = "$out\$name"; $vars = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$d\data"; TWOFLY_TEST_USERPROFILE = "$d\user"; TWOFLY_GAMES_DIR = "$d\Games"
        TWOFLY_TAB = 'games'; TWOFLY_SCREENSHOT = "$d\shot.bmp"; TWOFLY_SCREENSHOT_SECONDS = '4'; TWOFLY_NOUPDATE = '1' } + @{}
    foreach ($k in $more.Keys) { $vars[$k] = $more[$k] }
    foreach ($k in $vars.Keys) { [Environment]::SetEnvironmentVariable($k, $vars[$k]) }
    $log = "$d\data\logs\twofly.log"; if (Test-Path $log) { Remove-Item $log }
    $p = Start-Process "$d\TwoFly.exe" -WorkingDirectory $d -PassThru; if (-not $p.WaitForExit(60000)) { $p.Kill(); throw "$name does not end" }
    Start-Sleep -Milliseconds 700
    foreach ($k in $vars.Keys) { [Environment]::SetEnvironmentVariable($k, $null) }
    if (Test-Path $log) { [IO.File]::ReadAllText($log) } else { '' }
}
$bare = [IO.File]::ReadAllBytes((Resolve-Path $Exe)); $note = Note $link
foreach ($n in 'plain', 'note', 'update', 'mac') { New-Item -ItemType Directory "$out\$n\Games", "$out\$n\data" -Force | Out-Null }
[IO.File]::WriteAllBytes("$out\plain\TwoFly.exe", $bare)
[IO.File]::WriteAllBytes("$out\note\TwoFly.exe", $bare + $note)
[IO.File]::WriteAllBytes("$out\update\TwoFly.exe", $bare + $note)
[IO.File]::WriteAllBytes("$out\mac\TwoFly.exe", $bare)

$l = Run 'plain' @{}
Check 'without a note there is no link' ($l -and $l -notmatch 'for the list')
$l = Run 'note' @{}
Check 'the link in the note is used' ($l -match 'no connection for the list')
Check 'the link is not in the log' ($l -notmatch $code -and $l -notmatch '127\.0\.0\.1:9')
Check 'it is in twofly.ini now' (Select-String -Path "$out\note\data\*.ini" -Pattern $code -Quiet)
$null = Run 'note' @{ TWOFLY_TEST_DOWNLOAD = 'removelink' }
$l = Run 'note' @{}
Check 'removed in SETTINGS: it stays gone' ($l -and $l -notmatch 'for the list')

# The release: the same program with one byte more behind it, called 99.0.0.
$feed = "$out\feed"; New-Item -ItemType Directory $feed | Out-Null
$new = $bare + [byte[]](, 7); [IO.File]::WriteAllBytes("$feed\TwoFly.exe", $new)
[IO.File]::WriteAllText("$feed\twofly-manifest.txt", "version 99.0.0`nlauncher 99.0.0 $(Sha $new) $($new.Length) TwoFly.exe`n")
$l = Run 'update' @{ TWOFLY_NOUPDATE = $null; TWOFLY_UPDATE_URL = $feed }
Start-Sleep 8
$now = [IO.File]::ReadAllBytes("$out\update\TwoFly.exe")
Check 'an update puts the new version in place as it was released, without the note' ((Sha $now) -eq (Sha $new))
Check 'the link is kept, and not in the log' ((Select-String -Path "$out\update\data\*.ini" -Pattern $code -Quiet) -and $l -notmatch $code)
$l = Run 'update' @{ TWOFLY_NOUPDATE = $null; TWOFLY_UPDATE_URL = $feed }
Check 'the updated copy counts as that release: nothing is written again' ($l -match 'already is v99\.0\.0' -and $l -notmatch 'updated from')
Start-Sleep 6
# The launcher of the Mac app starts the new version itself (macos/TwoFly.sh)
$l = Run 'mac' @{ TWOFLY_NOUPDATE = $null; TWOFLY_UPDATE_URL = $feed; TWOFLY_MAC_RESTART = "$out\mac\again" }
Start-Sleep 3
Check 'on a Mac: updated, the launcher is asked for the new start, and TwoFly does not start itself' ((Sha ([IO.File]::ReadAllBytes("$out\mac\TwoFly.exe"))) -eq (Sha $new) -and
    (Get-Content "$out\mac\again") -eq '99.0.0' -and $l -match 'the Mac launcher starts v99' -and ([regex]::Matches([IO.File]::ReadAllText("$out\mac\data\logs\twofly.log"), 'start, version').Count -eq 1))
if ($script:failed) { "$($script:failed) FAILED, see $out"; exit 1 }
Remove-Item $out -Recurse -Force
'ALL PASSED'
