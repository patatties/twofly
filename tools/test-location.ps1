# Background test of the Games location (src/location.cpp): SETTINGS, the question, and moving the games. Small made-up files;
# starts no game and never takes the focus; TwoFly runs with TWOFLY_TESTMODE=1 and its own data, profile and games folders.
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-location.ps1 [-Exe dist\TwoFly.exe] [-Port 8480] [-Case <part of a name>]
# [-Shots <folder>] (screenshots as png) [-Big <exe>] (also moves a copy of that exe, both ways, with times; it needs twice
# its size on this disk). Ends with PASS or FAIL lines and a summary; output in %TEMP%\twofly-location-test, which must not be
# in a synced folder: TwoFly refuses those. Another disk needs admin rights to make here, so TWOFLY_TEST_MOVECOPY=1 takes the
# route of another disk (copy, check, delete) on this one.
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [int]$Port = 8480, [string]$Case = '', [string]$Shots = '', [string]$Big = '')
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$root = Join-Path $env:TEMP 'twofly-location-test'
function Unlock { & icacls $root /reset /T /C /Q 2>&1 | Out-Null }
if (Test-Path $root) { Unlock; Remove-Item $root -Recurse -Force }
$srv = "$root\server"
New-Item -ItemType Directory -Force "$srv\c", "$root\files" | Out-Null
$code = 'Test-' + [guid]::NewGuid().ToString('N')
Set-Content "$srv\code.txt" $code
$MB = 1048576
$fails = 0; $ran = 0
$utf8 = New-Object Text.UTF8Encoding $false
function Check($ok, $what) { if ($ok) { Write-Host "  PASS $what" } else { Write-Host "  FAIL $what"; $script:fails++ } }
$sha = [Security.Cryptography.SHA256]::Create()
function Hex([byte[]]$b, [int]$from = 0, [int]$n = -1) { if ($n -lt 0) { $n = $b.Length - $from }; -join ($sha.ComputeHash($b, $from, $n) | ForEach-Object { $_.ToString('x2') }) }
function FileSha($path) {
    if (-not (Test-Path -LiteralPath $path)) { return 'missing' }
    try { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower() } catch { 'locked' }
}
function Bytes([int]$size, [int]$seed) { $b = New-Object byte[] $size; (New-Object Random $seed).NextBytes($b); , $b }

# ------------------------------------------------------------ TwoFly

$apps = @()
function NewCase([string]$name) {
    $script:dir = "$root\cases\$name"; $script:data = "$dir\data"; $script:games = "$dir\app"; $script:beside = "$dir\app\Games"
    $script:old = "$dir\user\TwoFly"; $script:new = "$dir\new"
    New-Item -ItemType Directory -Force $data, $games, "$dir\profile", "$dir\user" | Out-Null
}
function StartApp([hashtable]$envs = @{}) {
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = $data; TWOFLY_GAMES_DIR = $games; TWOFLY_NOUPDATE = '1'; TWOFLY_TAB = 'settings'; TWOFLY_TEST_ANSWER = 'yes'
              TWOFLY_TEST_USERPROFILE = "$dir\user"; TWOFLY_TEST_PROFILE_ROOT = "$dir\profile"; TWOFLY_TEST_LOCALAPPDATA = "$dir\profile"; TWOFLY_TEST_LOBBIES = "$root\lobbies.txt"
              TWOFLY_TEST_API = "http://127.0.0.1:$($Port + 5)"; TWOFLY_TEST_STUBVERSION = '0.2.6' }
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    $was = @{}
    foreach ($k in $all.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try { $p = Start-Process $Exe -PassThru } finally { foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) } }
    $script:apps += $p
    $p
}
function Log { $f = "$data\logs\twofly.log"; if (Test-Path $f) { $s = New-Object IO.FileStream $f, 'Open', 'Read', 'ReadWrite'; $r = New-Object IO.StreamReader $s; $t = $r.ReadToEnd(); $r.Close(); $t } else { '' } }
function WaitLog([string]$pattern, [int]$seconds = 40, [int]$from = 0) {
    for ($i = 0; $i -lt $seconds * 10; $i++) { $t = Log; if ($t.Length -gt $from -and $t.Substring($from) -match $pattern) { return $true }; Start-Sleep -Milliseconds 100 }
    $false
}
function CloseApp($p) {
    if ($p.HasExited) { return }
    $p.Refresh(); [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(8000)) { $p.Kill(); $p.WaitForExit() }
}
function Kill($p) { if (-not $p.HasExited) { $p.Kill() }; $p.WaitForExit() }
function Shot([string]$name, [int]$seconds, [hashtable]$envs = @{}) {  # runs TwoFly that long; gives the text of that tab
    $bmp = "$dir\$name.bmp"
    $p = StartApp ($envs + @{ TWOFLY_SCREENSHOT = $bmp; TWOFLY_SCREENSHOT_SECONDS = "$seconds" })
    if (-not $p.WaitForExit(($seconds + 15) * 1000)) { Kill $p }
    if ($Shots -and (Test-Path $bmp)) { if (Test-Path "$bmp.dialog.bmp") { SavePng "$bmp.dialog.bmp" $name } else { SavePng $bmp $name } }
    if (Test-Path "$bmp.txt") { , @(Get-Content "$bmp.txt" -Encoding UTF8) } else { , @() }
}
function SavePng([string]$bmp, [string]$name) {
    Add-Type -AssemblyName System.Drawing
    New-Item -ItemType Directory -Force $Shots | Out-Null
    $i = [Drawing.Image]::FromFile($bmp); $i.Save("$((Resolve-Path $Shots).Path)\$name.png", [Drawing.Imaging.ImageFormat]::Png); $i.Dispose()
}
function Change([string]$to, [hashtable]$envs = @{}, [string]$until = '(move: over|games location: )', [int]$seconds = 40) {  # presses CHANGE, picks $to; gives the log of that
    $from = (Log).Length
    $p = StartApp (@{ TWOFLY_TEST_MOVE = "change:$to" } + $envs)
    $ok = WaitLog $until $seconds $from
    Start-Sleep -Milliseconds 700
    CloseApp $p
    if (-not $ok) { Write-Host "    (did not see: $until)" }
    (Log).Substring($from)
}
function Ini([string]$key = '') { $f = "$data\twofly.ini"; if (Test-Path $f) { $t = Get-Content $f -Raw; if ($t -match '(?s)\[location\](.*?)(\r?\n\[|$)') { $Matches[1].Trim() } else { '' } } else { '' } }
function Run([string]$name, [scriptblock]$body) {
    if ($Case -and $name -notlike "*$Case*") { return }
    Write-Host "$name"; $script:ran++
    try { & $body } catch { Check $false "error: $_ $($_.ScriptStackTrace -split "`n" | Select-Object -First 1)" }
    foreach ($p in $script:apps) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
    Get-Process | Where-Object { $_.Path -like "$root\cases\*" } | ForEach-Object { $_.Kill() }
    $script:apps = @()
}

# ------------------------------------------------------------ the games

$Toolchain = $env:TWOFLY_TOOLCHAIN
if (-not $Toolchain) { foreach ($c in @("$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin')) { if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break } } }
if (-not $Toolchain) { throw 'llvm-mingw not found: pass TWOFLY_TOOLCHAIN' }
& "$Toolchain\i686-w64-mingw32-clang.exe" -O2 -municode -mwindows -static -s "$PSScriptRoot\cod2-test-stub.c" -o "$root\files\stub.exe" -luser32
if ($LASTEXITCODE) { throw 'stub compile failed' }
'' | Set-Content "$root\lobbies.txt"
$stub = [IO.File]::ReadAllBytes("$root\files\stub.exe")

$units = [ordered]@{  # what moves together
    'CoD2 Online' = @{ 'CoD2 Online\CoD2Online.exe' = $stub; 'CoD2 Online\CoD2Online.bin' = (Bytes (3 * $MB + 17) 1); 'CoD2 Online\CoD2Online.bin.001' = (Bytes 70000 2); 'CoD2 Online\docs\read me.txt' = (Bytes 300 3) }
    'GTA2'        = @{ 'GTA2\GTA2.exe' = (Bytes (2 * $MB) 4); 'GTA2\empty.dat' = (New-Object byte[] 0) }
    'DeathRally'  = @{ 'DeathRally.exe' = (Bytes 90000 5); 'DeathRally.bin' = (Bytes (1 * $MB + 5) 6); 'DeathRally.bin.001' = (Bytes 5000 7); 'DeathRally.dat' = (Bytes 6000 8) }
    'Thing'       = @{ 'Some Thing\Thing.exe' = (Bytes 40000 9); 'Some Thing\data\level 1.pak' = (Bytes 50000 10) }
}
$foreign = @{ 'notes.txt' = (Bytes 100 11); 'Photos\holiday.jpg' = (Bytes 200 12); 'other.dat' = (Bytes 300 13) }
function Put([string]$where, $files) {
    foreach ($rel in $files.Keys) { $f = "$where\$rel"; New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null; [IO.File]::WriteAllBytes($f, $files[$rel]) }
}
function PutGames([string]$where, [string[]]$names = @($units.Keys)) { foreach ($n in $names) { Put $where $units[$n] } }
$hashes = @{}
foreach ($u in $units.Values + $foreign) { foreach ($rel in $u.Keys) { $hashes[$rel] = Hex $u[$rel] } }
function Whole([string]$where, $files) { foreach ($rel in $files.Keys) { if ((FileSha "$where\$rel") -ne $hashes[$rel]) { return $false } }; $true }
function AllIn([string]$where, [string[]]$names = @($units.Keys)) { foreach ($n in $names) { if (-not (Whole $where $units[$n])) { return $false } }; $true }
function NoneIn([string]$where, [string[]]$names = @($units.Keys)) { foreach ($n in $names) { foreach ($rel in $units[$n].Keys) { if (Test-Path -LiteralPath "$where\$rel") { return $false } } }; $true }
# Every game is complete in at least one of the two; the words say where each one is.
function Safe([string]$a, [string]$b, [string[]]$names = @($units.Keys)) {
    $script:where = @()
    $ok = $true
    foreach ($n in $names) {
        $x = Whole $a $units[$n]; $y = Whole $b $units[$n]
        $script:where += "$n=" + $(if ($x -and $y) { 'both' } elseif ($x) { 'old' } elseif ($y) { 'new' } else { 'NOWHERE' })
        if (-not $x -and -not $y) { $ok = $false }
    }
    $ok
}
function Temps { @(Get-ChildItem $dir -Recurse -File | Where-Object { $_.Name -like '*.tmp' -or $_.Name -like 'move-*' }).Count }
$copy = @{ TWOFLY_TEST_MOVECOPY = '1' }

$server = $null
try {
    Run 'default' {
        NewCase 'default'; PutGames $old
        $t = Shot 'settings' 5
        Check ($t -contains "location|$old|||") 'SETTINGS shows the folder TwoFly in the user folder'
        Check ((Ini) -eq '') 'nothing about it in twofly.ini'
        Check (AllIn $old) 'and nothing moved'
        $from = (Log).Length
        $p = StartApp @{ TWOFLY_TEST_MOVE = "change:$new"; TWOFLY_TEST_ANSWER = 'no' }
        Check (WaitLog 'games location: Nothing was changed' 20 $from) 'the question, answered with No: nothing changes'
        CloseApp $p
        Check ((AllIn $old) -and -not (Test-Path $new) -and (Ini) -eq '') 'no folder made, no game moved, nothing saved'
    }
    Run 'the same disk' {
        NewCase 'same'; PutGames $old; Put $old $foreign; New-Item -ItemType Directory $new | Out-Null
        cmd /c mklink /H "$dir\linked.exe" "$old\GTA2\GTA2.exe" | Out-Null
        $log = Change $new
        Check ($log -match "question: Keep your games here\? \| $([regex]::Escape($new)) \| 4 games \(\d+ MB\) move there from $([regex]::Escape($old))") 'the question: how many, how big, from where, to where'
        Check ((AllIn $new) -and (NoneIn $old)) 'all four games are in the new place, whole'
        Check ((Whole $old $foreign) -and @(Get-ChildItem $new -Recurse -File).Count -eq 12) 'files that are no game stay where they were'
        Check ((FileSha "$dir\linked.exe") -eq $hashes['GTA2\GTA2.exe'] -and (& fsutil hardlink list "$new\GTA2\GTA2.exe" | Measure-Object).Count -eq 2) 'moved in one step: a second name of a file is still the same file'
        Check ((Temps) -eq 0) 'no temporary files left'
        Check ((Ini) -match [regex]::Escape("=$new") -and (Ini) -notmatch '\.old=') 'the new place is saved, the old one is not looked at any more'
        $cards = Shot 'same-games' 5 @{ TWOFLY_TAB = 'games'; TWOFLY_TEST_MOVE = 'none' }
        Check (@($cards -like 'game|*').Count -eq 4) 'the next start shows the four games'
        $t = Shot 'same-settings' 4
        Check ($t -contains "location|$new|||") 'and the new place on SETTINGS'
        $log = Change "$dir\back"
        Check ((AllIn "$dir\back") -and -not (Test-Path $new)) 'and once more: the folder that is empty now is gone'
        $log = Change "$dir\user\TwoFly"
        Check ((AllIn $old) -and (Ini) -notmatch '=.') 'back to the first place: nothing in twofly.ini'
    }
    Run 'a folder that is not empty' {
        NewCase 'notempty'; PutGames $old @('GTA2'); Put $new $foreign
        $log = Change $new
        Check ((AllIn "$new\TwoFly" @('GTA2')) -and (Whole $new $foreign)) 'the games get their own folder TwoFly in it'
        Check ($log -match "question: [^|]*\| $([regex]::Escape("$new\TwoFly"))") 'and the question says so'
        $log = Change "$new\TwoFly"
        Check ($log -match 'That is your games location already') 'that same folder again: nothing to do'
    }
    Run 'another disk' {
        NewCase 'copy'; PutGames $old; Put $old $foreign
        (Get-Item "$old\DeathRally.dat").IsReadOnly = $true
        $time = (Get-Item "$old\GTA2\GTA2.exe").LastWriteTimeUtc
        $log = Change $new $copy
        Check ((AllIn $new) -and (NoneIn $old)) 'copied, checked and then gone from the old place'
        Check ((Whole $old $foreign) -and (Temps) -eq 0) 'files that are no game stay, no temporary files'
        Check ((Get-Item "$new\DeathRally.dat").IsReadOnly -and (Get-Item "$new\GTA2\GTA2.exe").LastWriteTimeUtc -eq $time) 'read-only and the dates come along'
        (Get-Item "$new\DeathRally.dat").IsReadOnly = $false
    }
    Run 'killed halfway' {
        $steps = @(@('move-renamed', $false), @('move-copying', $true), @('move-copied', $true), @('move-naming', $true), @('move-named', $true), @('move-deleting', $true), @('move-deleted', $true), @('move-copied', $false), @('move-deleting', $false))
        foreach ($s in $steps) {
            $name = $s[0]; $how = if ($s[1]) { $copy } else { @{} }; $label = "$name, $(if ($s[1]) { 'another disk' } else { 'the same disk' })"
            NewCase "kill-$name-$($s[1])"; PutGames $old
            $times = 0; $bad = 0; $seen = @()
            $p = StartApp ($how + @{ TWOFLY_TEST_MOVE = "change:$new"; TWOFLY_TEST_FAILAT = "!$name" })
            while ($times -lt 14 -and $p.WaitForExit(15000)) {  # killed there again and again (in the same file it gets no further)
                if ($p.ExitCode -ne 99) { break }
                $times++
                if (-not (Safe $old $new)) { $bad++ }
                $seen += ($where -join ' ')
                $p = StartApp ($how + $(if ($times -lt 14) { @{ TWOFLY_TEST_FAILAT = "!$name" } } else { @{} }))
            }
            $over = WaitLog 'move: over: ' 20
            Start-Sleep -Milliseconds 500; CloseApp $p
            Check ($times -gt 0 -and $bad -eq 0) "${label}: killed $times times, every game whole in at least one place each time"
            if ($bad) { $seen | ForEach-Object { Write-Host "    $_" } }
            Check ($over -and (AllIn $new) -and (NoneIn $old) -and (Temps) -eq 0) "${label}: goes on by itself and finishes"
        }
    }
    Run 'killed at any moment' {
        NewCase 'random'; PutGames $old
        $rate = @{ TWOFLY_TEST_MOVERATE = '6000'; TWOFLY_TEST_MOVECOPY = '1' }; $bad = 0; $times = 0
        $p = StartApp ($rate + @{ TWOFLY_TEST_MOVE = "change:$new" })
        [void](WaitLog 'move: the location becomes')
        $r = New-Object Random 42
        while ($times -lt 12 -and (Log) -notmatch 'move: over: ') {
            Start-Sleep -Milliseconds ($r.Next(50, 900)); Kill $p; $times++
            if (-not (Safe $old $new)) { $bad++; Write-Host "    $where" }
            $p = StartApp $rate
            Start-Sleep -Milliseconds 700
        }
        Check ((WaitLog 'move: over: ' 60) -and $bad -eq 0) "killed $times times at random: every game whole in at least one place each time"
        Start-Sleep -Milliseconds 500; CloseApp $p
        Check ((AllIn $new) -and (NoneIn $old) -and (Temps) -eq 0) 'and all is well in the end'
    }
    Run 'closed during the move' {
      foreach ($ms in 600, 1100, 1500) {  # in a file, in the check of it, near the end of the first game
        NewCase "closed$ms"; PutGames $old
        $rate = @{ TWOFLY_TEST_MOVERATE = '3000'; TWOFLY_TEST_MOVECOPY = '1' }
        $p = StartApp ($rate + @{ TWOFLY_TEST_MOVE = "change:$new" })
        [void](WaitLog 'move: the location becomes'); Start-Sleep -Milliseconds $ms
        $w = [Diagnostics.Stopwatch]::StartNew(); CloseApp $p
        Check ($w.ElapsedMilliseconds -lt 5000 -and (Log) -match 'TwoFly closes, the next start goes on') "TwoFly closes at once ($($w.ElapsedMilliseconds) ms)"
        Check (Safe $old $new) "every game is whole ($where)"
        $p = StartApp
        Check (WaitLog 'move: going on: .*(\r?\n.*)*move: over: ') 'the next start goes on'
        Start-Sleep -Milliseconds 500; CloseApp $p
        Check ((AllIn $new) -and (NoneIn $old) -and (Temps) -eq 0) 'and finishes, here as on one disk'
      }
    }
    Run 'cancel' {
        NewCase 'cancel'; PutGames $old
        $log = Change "$new;cancel@60" @{ TWOFLY_TEST_MOVERATE = '3000'; TWOFLY_TEST_MOVECOPY = '1' }
        Check ($log -match 'Stopped\. \d games? moved\.') 'CANCEL on the way: says how many moved'
        Check ((Safe $old $new) -and $where -match '=new' -and $where -match '=old' -and $where -notmatch '=both') "what had moved stays moved, the one under way is put back ($where)"
        Check ((Temps) -eq 0 -and (Ini) -match '\.old=') 'no half files; both places are known'
        $cards = Shot 'cancel-games' 5 @{ TWOFLY_TAB = 'games'; TWOFLY_TEST_MOVE = 'none' }
        Check (@($cards -like 'game|*').Count -eq 4) 'GAMES shows the games of both places'
        $t = Shot 'rest' 5
        Check (($t -join '') -match '\|\d games? (is|are) still in .*\|Move them here') 'SETTINGS offers to move the rest'
        $from = (Log).Length; $p = StartApp @{ TWOFLY_TEST_MOVE = 'rest' }
        [void](WaitLog 'move: over' 40 $from); Start-Sleep -Milliseconds 700; CloseApp $p
        Check ((AllIn $new) -and (NoneIn $old) -and (Ini) -notmatch '\.old=') 'and does'
        NewCase 'cancelfirst'; PutGames $old
        $log = Change "$new;cancel@1" @{ TWOFLY_TEST_MOVERATE = '500'; TWOFLY_TEST_MOVECOPY = '1' }
        Check ($log -match 'Nothing was moved' -and (AllIn $old) -and -not (Test-Path $new) -and (Ini) -eq '') 'CANCEL in the first game: all as it was'
    }
    Run 'the disk is full' {
        NewCase 'space'; PutGames $old
        $log = Change $new ($copy + @{ TWOFLY_TEST_FREE = "$(50 * $MB)" })
        Check ($log -match 'games location: Not enough free space there: \d+ MB needed, 50 MB free' -and $log -notmatch 'question') 'too little space: said before anything starts'
        Check ((AllIn $old) -and -not (Test-Path $new) -and (Ini) -eq '') 'nothing changed'
        NewCase 'full'; PutGames $old
        $log = Change $new ($copy + @{ TWOFLY_TEST_MOVEFULL = "$(4 * $MB)" })
        Check ($log -match 'games location: The disk is full') 'full during the move: a clear message'
        Check ((Safe $old $new) -and $where -notmatch '=both' -and (Temps) -eq 0) "every game whole in one place, no half files ($where)"
    }
    Run 'folders that cannot be used' {
        NewCase 'refused'; PutGames $old
        New-Item -ItemType Directory "$dir\locked", "$dir\cloud\Empty" | Out-Null
        & icacls "$dir\locked" /deny "$($env:USERNAME):(OI)(CI)(W)" | Out-Null
        [IO.File]::WriteAllBytes("$dir\file", (Bytes 10 1))
        $refused = [ordered]@{ "$dir\locked" = 'does not let TwoFly write there'; "$old\Inside" = 'is inside .* where your games are now'; "$dir\user" = 'That is your games location already'
            '\\localhost\share\games' = 'network folder'; "$env:ProgramFiles\Games" = 'belongs to Windows'; "$env:SystemRoot\Temp\Games" = 'belongs to Windows'
            'Q:\Games' = 'That disk is not there'; "$dir\cloud\Empty" = 'is synced \(OneDrive\)' }
        foreach ($to in $refused.Keys) {
            $log = Change $to @{ OneDrive = "$dir\cloud" }
            Check ($log -match "games location: .*$($refused[$to])" -and $log -notmatch 'question' -and (AllIn $old) -and (Ini) -eq '') "$($to.Replace($dir, '...')): $([regex]::Match($log, 'games location: (.*)').Groups[1].Value.Trim().Replace($dir, '...'))"
        }
        & icacls "$dir\locked" /reset | Out-Null
        [IO.File]::WriteAllText("$data\twofly.ini", "[location]`r`n$env:COMPUTERNAME=$dir\TwoFly\Mine`r`n", [Text.Encoding]::Unicode); PutGames "$dir\TwoFly\Mine" @('GTA2')
        $log = Change "$dir\TwoFly"
        Check ($log -match 'Your games are in a folder inside that one now' -and $log -notmatch 'question' -and (AllIn "$dir\TwoFly\Mine" @('GTA2'))) 'the folder that the location is in'
        Remove-Item "$data\twofly.ini", "$dir\TwoFly" -Recurse
        $s = [IO.File]::Create("$old\GTA2\big.bin"); & fsutil sparse setflag "$old\GTA2\big.bin" | Out-Null; $s.SetLength(4300 * $MB); $s.Close()
        $log = Change $new ($copy + @{ TWOFLY_TEST_FAT32 = '1'; TWOFLY_TEST_FREE = "$(90000 * $MB)" })
        Check ($log -match 'FAT32, which cannot hold files over 4 GB' -and $log -notmatch 'question') 'FAT32 and a file over 4 GB'
        Remove-Item "$old\GTA2\big.bin"
    }
    Run 'a file is there already' {
        NewCase 'identical'; PutGames $old; Put $new $units['GTA2']; Put $new @{ 'DeathRally.dat' = $units['DeathRally']['DeathRally.dat'] }
        Rename-Item $new 'TwoFly'; $script:new = "$dir\TwoFly"
        $log = Change $new
        Check ($log -match '4 games moved' -and (AllIn $new) -and (NoneIn $old)) 'the same file: counts as moved'
        foreach ($how in @($copy, @{})) {
            NewCase "different$($how.Count)"; $script:new = "$dir\TwoFly"; PutGames $old
            $mine = Bytes 1234 77
            Put $new @{ 'GTA2\GTA2.exe' = $mine; 'DeathRally.bin' = $mine }
            $log = Change $new $how
            Check ($log -match 'did not move\. .* is in the new place already, and it is another file') "another file ($(if ($how.Count) { 'another disk' } else { 'the same disk' })): that game stays, with a clear message"
            Check ((FileSha "$new\GTA2\GTA2.exe") -eq (Hex $mine) -and (FileSha "$new\DeathRally.bin") -eq (Hex $mine)) 'nothing is overwritten'
            Check ((AllIn $new @('CoD2 Online', 'Thing')) -and (AllIn $old @('GTA2', 'DeathRally')) -and -not (Test-Path "$new\DeathRally.exe") -and (Temps) -eq 0) 'the other games moved, these two are whole in the old place'
        }
    }
    Run 'the Games folder next to TwoFly' {
        foreach ($c in @(@('beside-no', 'no', $false), @('beside-without', 'yes-', $false), @('beside-with', 'yes+', $true), @('beside-default', 'yes', $true))) {
            NewCase $c[0]; PutGames $old @('GTA2'); PutGames $beside @('CoD2 Online', 'DeathRally', 'Thing'); Put $beside $foreign
            $log = Change $new @{ TWOFLY_TEST_ANSWER = $c[1] }
            Check ($log -match '\[x\] Also move the 3 games \(\d+ MB\) from ' -and $log -notmatch 'gone from OneDrive') "$($c[1]): the question asks about them"
            if ($c[1] -eq 'no') { Check ((AllIn $old @('GTA2')) -and -not (Test-Path $new)) 'No: nothing moves' }
            elseif ($c[2]) { Check ((AllIn $new) -and (NoneIn $beside) -and (Whole $beside $foreign)) 'they move too, other files stay' }
            else { Check ((AllIn $new @('GTA2')) -and (AllIn $beside @('CoD2 Online', 'DeathRally', 'Thing'))) 'not ticked: only the games of the location move' }
        }
    }
    Run 'out of OneDrive' {
        foreach ($c in @(@('cloud-no', 'no', $false), @('cloud-default', 'yes', $false), @('cloud-yes', 'yes+', $true))) {
            NewCase $c[0]; PutGames $beside; Put $beside $foreign
            $log = Change $new @{ TWOFLY_TEST_ANSWER = $c[1]; OneDrive = "$dir\app" }
            Check ($log -match '\[ \] Also move the 4 games' -and $log -match 'After the move these games are gone from OneDrive, also for everyone you share the folder with') "$($c[1]): not ticked by itself, and it says what happens"
            if ($c[2]) {
                Check ((AllIn $new) -and (NoneIn $beside) -and (Whole $beside $foreign)) 'ticked: they are out of OneDrive'
                Check ((Temps) -eq 0 -and $log -notmatch 'no second name') 'copied, not renamed: a file that is renamed stays a OneDrive file'
            } else { Check ((AllIn $beside) -and (NoneIn $new)) 'they stay' }
        }
        NewCase 'cloud-only'; PutGames $beside
        $log = Change $old @{ TWOFLY_TEST_ANSWER = 'yes'; OneDrive = "$dir\app" }
        Check ($log -match 'question: Move your games here\?' -and (AllIn $old) -and (NoneIn $beside)) 'picking the location itself: the way to bring them in later'
    }
    Run 'a game that is open' {
        NewCase 'running'; PutGames $old
        $env:TWOFLY_TEST_STUBSLEEP = '60000'; $g = Start-Process "$old\CoD2 Online\CoD2Online.exe" -PassThru; $env:TWOFLY_TEST_STUBSLEEP = $null
        $log = Change $new
        Check ($log -match 'games location: Call of Duty 2 Online is still open\. Close it first' -and $log -notmatch 'question') 'refused before the question'
        Check ((AllIn $old) -and -not (Test-Path $new)) 'nothing moved'
        Kill $g
    }
    Run 'a game that opens during the move' {
        NewCase 'opens'; PutGames $old
        Copy-Item "$root\files\stub.exe" "$old\Some Thing\Thing.exe"; $keep = $hashes['Some Thing\Thing.exe']; $hashes['Some Thing\Thing.exe'] = $hashes['CoD2 Online\CoD2Online.exe']
        $p = StartApp ($copy + @{ TWOFLY_TEST_MOVE = "change:$new"; TWOFLY_TEST_MOVERATE = '2500' })
        [void](WaitLog 'move: the location becomes')
        $env:TWOFLY_TEST_STUBSLEEP = '9000'; $g = Start-Process "$old\Some Thing\Thing.exe" -PassThru; $env:TWOFLY_TEST_STUBSLEEP = $null
        [void]$g.WaitForExit(8000)
        Check (-not $g.HasExited -and (NoneIn $new @('Thing')) -and (Log) -notmatch 'move: over') 'it waits until the game is closed'
        Check (WaitLog 'move: over: 4 of 4' 40) 'and then moves it'
        Start-Sleep -Milliseconds 500; CloseApp $p
        Check ((NoneIn $old) -and (AllIn $new)) 'all moved'
        $hashes['Some Thing\Thing.exe'] = $keep
    }
    # ---- with a server for downloads: the one of tools\test-download.ps1
    function Entry([string]$path, [byte[]]$d) {
        $chunks = @()
        for ($at = 0; $at -lt $d.Length; $at += $MB) {
            $n = [Math]::Min($MB, $d.Length - $at); $h = Hex $d $at $n; $part = New-Object byte[] $n; [Array]::Copy($d, $at, $part, 0, $n)
            [IO.File]::WriteAllBytes("$srv\c\$h", $part); $chunks += $h
        }
        @{ path = $path; size = $d.Length; sha256 = (Hex $d); chunks = $chunks }
    }
    function Offer([string]$id, [string]$title, $files) { $files = @($files); @{ id = $id; title = $title; version = '1.0'; published = '2026-01-01T00:00:00Z'; files = $files; size = [long](($files | ForEach-Object { $_.size } | Measure-Object -Sum).Sum) } }
    function Mode([string]$s) { for ($i = 0; $i -lt 100; $i++) { try { return [IO.File]::WriteAllText("$srv\mode.txt", $s) } catch { Start-Sleep -Milliseconds 20 } } }
    function Link { [IO.File]::AppendAllText("$data\twofly.ini", "[downloads]`r`nlink=http://127.0.0.1:$Port/#$code`r`n", [Text.Encoding]::Unicode) }
    if (-not $Case -or 'downloads and updates' -like "*$Case*") {
        $rally = Bytes (12 * $MB + 99) 20
        $list = @{ format = 1; chunk = $MB; games = @((Offer 'flatout-2' 'FlatOut 2' (Entry 'FlatOut 2 Online.exe' $rally)), (Offer 'swat-4' 'SWAT 4' (Entry 'SWAT 4/SWAT4.exe' (Bytes 5000 21))), (Offer 'call-of-duty-4' 'Call of Duty 4' (Entry 'CoD4 MW Online/CoD4 MW 1.7.exe' (Bytes (12 * $MB) 22)))) }
        [IO.File]::WriteAllText("$srv\list.json", ($list | ConvertTo-Json -Depth 8 -Compress), $utf8); Mode ''
        $server = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSScriptRoot\test-download.ps1`"", '-Serve', "`"$srv`"", '-Port', "$Port" -WindowStyle Hidden -PassThru
        for ($i = 0; $i -lt 100; $i++) { try { $t = New-Object Net.Sockets.TcpClient '127.0.0.1', $Port; $t.Close(); break } catch { Start-Sleep -Milliseconds 100 } }
    }
    Run 'downloads and updates' {
        foreach ($how in @(@{}, $copy)) {
            NewCase "download$($how.Count)"; PutGames $old; Link; Mode 'rate=600'
            $from = (Log).Length
            $p = StartApp ($how + @{ TWOFLY_TEST_DOWNLOAD = 'get:flatout-2' })
            for ($i = 0; $i -lt 300; $i++) { $j = Get-ChildItem "$data\downloads\*.job" -ErrorAction SilentlyContinue; if ($j -and ([IO.File]::ReadAllText($j[0].FullName) -split "`n" | Where-Object { $_ -match '^c [0-9a-f]{64} 1$' }).Count -ge 3) { break }; Start-Sleep -Milliseconds 100 }
            Kill $p
            $log = Change $new $how 'move: over'
            Check ($log -match 'question: .*1 unfinished download goes along' -and (AllIn $new)) "a download that is not finished ($(if ($how.Count) { 'another disk' } else { 'the same disk' })): the question says that it goes along"
            Check ((Test-Path "$new\FlatOut 2\FlatOut 2 Online.exe.twofly.tmp") -and -not (Test-Path $old)) 'it does, and nothing is left behind'
            Remove-Item "$srv\requests.txt" -ErrorAction SilentlyContinue; Mode ''
            $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:swat-4' }
            Check (WaitLog 'FlatOut 2 Online is ready to play') 'goes on in the new place and finishes'
            Check ((FileSha "$new\FlatOut 2\FlatOut 2 Online.exe") -eq (Hex $rally)) 'SHA-256 right'
            Check ((WaitLog 'swat-4 .*in place') -and (Test-Path "$new\SWAT 4\SWAT4.exe") -and -not (Test-Path $old)) 'a new download goes to the new place'
            CloseApp $p
            $got = @([IO.File]::ReadAllLines("$srv\requests.txt") -like '200 /c/*').Count
            Check ($got -lt 14) "what was there already is not fetched again ($got of 14 pieces)"
        }
        # the same, but the download runs while CHANGE is pressed
        NewCase 'downloadlive'; PutGames $old; Link; Mode 'rate=600'
        $p = StartApp ($copy + @{ TWOFLY_TEST_DOWNLOAD = 'get:flatout-2'; TWOFLY_TEST_MOVE = "wait@4;change:$new" })
        $ok = (WaitLog 'move: over: ') ; Mode ''
        Check ($ok -and (WaitLog 'FlatOut 2 Online is ready to play')) 'pressed during a download: that waits, goes along and finishes'
        CloseApp $p
        Check ((FileSha "$new\FlatOut 2\FlatOut 2 Online.exe") -eq (Hex $rally) -and (AllIn $new) -and -not (Test-Path $old)) 'SHA-256 right, nothing left behind'

        # on a Mac: a paused one is named in the request and in the question; one that runs has to be paused first
        foreach ($c in @(@('get:call-of-duty-4;pause:call-of-duty-4@10', 'paused'), @('get:call-of-duty-4', 'running'))) {
            NewCase "mac$($c[1])"; PutGames $beside @('CoD2 Online'); Link; Mode 'rate=200'
            $bridge = "$dir\mac\location"; New-Item -ItemType Directory -Force $bridge | Out-Null
            $say = { param($l) [IO.File]::WriteAllText("$bridge\status.new", ((@('version=2', "updated=$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())", 'path=~/Games/TwoFly') + $l) -join "`n") + "`n", $utf8); Move-Item "$bridge\status.new" "$bridge\status.txt" -Force }
            & $say 'state=ready'
            $p = StartApp @{ TWOFLY_MAC = '1'; TWOFLY_MAC_DIR = "$dir\mac"; TWOFLY_MAC_LOCATION = '2'; TWOFLY_TEST_DOWNLOAD = $c[0]; TWOFLY_TEST_MOVE = 'wait@9;pick'; TWOFLY_TEST_ANSWER = 'no' }
            $req = ''; $end = (Get-Date).AddSeconds(25)
            while ((Get-Date) -lt $end -and (Log) -notmatch 'question: |is being downloaded') {
                if (-not $req -and ($f = Get-ChildItem "$bridge\requests\*.req" -ErrorAction SilentlyContinue)) { $req = [IO.File]::ReadAllText($f[0].FullName) }
                if ($req) { & $say @('state=picked', "id=$([regex]::Match($req, 'id=(\S+)').Groups[1].Value)", 'to=~/New', 'from=~/Games/TwoFly', 'games=1', 'bytes=5000000000', 'synced=no') } else { & $say 'state=ready' }
                Start-Sleep -Milliseconds 300
            }
            CloseApp $p; Mode ''
            if ($c[1] -eq 'paused') { Check ($req -match "games=1\n" -and $req -match "unit=Call of Duty 4\S*[^\n]*\nitem=CoD4 MW Online\n" -and (Log) -match 'question: .*1 unfinished download goes along') 'on a Mac: a paused download is in the request and in the question' }
            else { Check (-not $req -and (Log) -match 'games location: Call of Duty 4.* is being downloaded\. Wait until that is done, or pause it\.') 'on a Mac: a download that runs has to be paused first, nothing is asked of the Mac side' }
        }

        NewCase 'update'; PutGames $old; New-Item -ItemType Directory -Force "$dir\profile\CoD2-Online", "$data\mods\cod4-0000000000000001" | Out-Null
        Set-Content "$dir\profile\CoD2-Online\mod-version.txt" '0.2.5' -NoNewline
        [IO.File]::WriteAllText("$data\mods\cod4-0000000000000001\manifest.txt", "twofly-mod 1`nid`tcod4`nfolder`t$old\Some Thing\data`nend`n", $utf8)
        $log = Change $new
        $m = Get-ChildItem "$data\mods" -Recurse -Filter manifest.txt
        Check ($m.Count -eq 1 -and [IO.File]::ReadAllText($m.FullName).Contains("folder`t$new\Some Thing\data`n") -and $m.Directory.Name -ne 'cod4-0000000000000001') 'the record of INSTALL MOD goes along'
        $p = StartApp @{ TWOFLY_TEST_UPDATEGAME = 'cod2' }
        Check ((WaitLog 'update.*--update-only exit 0' 30) -and (Test-Path "$new\CoD2 Online\stub-args.txt")) 'UPDATE works in the new place'
        $from = (Log).Length; Put $new @{ 'Another\Another.exe' = (Bytes 2000 30) }
        Check (WaitLog '(new|added).*Another\.exe' 20 $from) 'the new place is watched: a game that is added appears'
        CloseApp $p
    }
    Run 'left out on purpose' {
        NewCase 'leftout'; PutGames $old @('GTA2')
        $out = @{ 'Velvet Table\Velvet Table.exe' = (Bytes 900 40); 'PKR\PKR.exe' = (Bytes 901 41); 'PKR\resources\elevate.exe' = (Bytes 902 42); 'PKR.exe' = (Bytes 903 43); 'VelvetTable-0.6.0.exe' = (Bytes 904 44) }
        foreach ($rel in $out.Keys) { $hashes[$rel] = Hex $out[$rel] }
        Put $old $out; Put $beside $out
        $cards = Shot 'leftout' 5 @{ TWOFLY_TAB = 'games'; TWOFLY_TEST_MOVE = 'none' }
        Check (@($cards -like 'game|*').Count -eq 1 -and ($cards -join '') -match 'game\|GTA2 Online') 'PKR and Velvet Table have no card, not as an unknown game either'
        $log = Change $new @{ TWOFLY_TEST_ANSWER = 'yes+' }
        Check ($log -match '1 game \(' -and $log -notmatch 'Also move' -and (AllIn $new @('GTA2')) -and @(Get-ChildItem $new -Recurse -File).Count -eq 2) 'the move takes only the other game along'
        Check ((Whole $old $out) -and (Whole $beside $out)) 'their files stay where they are, untouched'
    }
    Run 'its disk is away' {
        NewCase 'away'; PutGames $old
        [IO.File]::WriteAllText("$data\twofly.ini", "[location]`r`n$env:COMPUTERNAME=Q:\Games`r`n", [Text.Encoding]::Unicode)
        $t = Shot 'away' 4
        Check (($t -join '') -match 'location\|Q:\\Games\|\|This folder is not there now\. Is its disk connected\?') 'SETTINGS says so'
        Check ((Ini) -match 'Q:\\Games' -and (AllIn $old)) 'and nothing is forgotten'
    }
    Run 'two windows' {
        NewCase 'two'; PutGames $old
        $rate = @{ TWOFLY_TEST_MOVERATE = '2500'; TWOFLY_TEST_MOVECOPY = '1' }
        $p = StartApp ($rate + @{ TWOFLY_TEST_MOVE = "change:$new" })
        [void](WaitLog 'move: the location becomes'); Start-Sleep 1
        $t = Shot 'two' 4 $rate
        Check (($t -join '') -match 'Another TwoFly window is moving your games') 'the second window leaves it to the first'
        Check (WaitLog 'move: over: 4 of 4' 40) 'which finishes'
        Start-Sleep -Milliseconds 500; CloseApp $p
        Check ((AllIn $new) -and (NoneIn $old) -and (Temps) -eq 0) 'all moved'
    }
    Run 'on a Mac' {
        NewCase 'mac'; PutGames $beside @('CoD2 Online'); Put $beside $foreign
        $bridge = "$dir\mac\location"; New-Item -ItemType Directory -Force $bridge | Out-Null
        $mac = @{ TWOFLY_MAC = '1'; TWOFLY_MAC_DIR = "$dir\mac"; TWOFLY_TAB = 'settings' }
        function Say([string[]]$lines) { [IO.File]::WriteAllText("$bridge\status.new", ((@('version=2', "updated=$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())") + $lines) -join "`n") + "`n", $utf8); Move-Item "$bridge\status.new" "$bridge\status.txt" -Force }
        function Asked { @(Get-ChildItem "$bridge\requests\*.req" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | ForEach-Object { [IO.File]::ReadAllText($_.FullName) }) }
        # the Mac side goes on saying the same while TwoFly runs for a screenshot
        function MacShot([string]$name, [int]$seconds, [string[]]$lines, [hashtable]$envs) {
            $say = Start-Job -ArgumentList $bridge, $lines, $seconds { param($bridge, $lines, $seconds)
                for ($i = 0; $i -lt ($seconds + 6) * 2; $i++) {
                    [IO.File]::WriteAllText("$bridge\status.new", ((@('version=2', "updated=$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())") + $lines) -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
                    Move-Item "$bridge\status.new" "$bridge\status.txt" -Force; Start-Sleep -Milliseconds 500 } }
            try { Say $lines; Shot $name $seconds $envs } finally { Stop-Job $say; Remove-Job $say -Force }
        }
        foreach ($flag in '', '1') {  # no switch, or the one that no Mac app ever set: an older Mac app with this exe in it
            Say @('state=ready', 'path=~/Games/TwoFly')
            $t = Shot "mac-off$flag" 4 ($mac + @{ TWOFLY_MAC_LOCATION = $flag })
            Check (-not (Test-Path "$bridge\requests") -and ($t -join '') -eq 'location||||') "without a helper that can do it ('$flag'): no Games location, no button"
        }
        $on = $mac + @{ TWOFLY_MAC_LOCATION = '2' }
        Remove-Item "$bridge\status.txt"
        $t = Shot 'mac-silent' 5 $on
        Check (($t -join '') -match 'does not answer') 'switch on, but no answer: says so'
        $t = MacShot 'mac-settings' 3 @('state=ready', 'path=~/Games/TwoFly') $on
        Check (($t -join '') -eq 'location|~/Games/TwoFly|||') 'SETTINGS shows the real folder of the Mac'
        $p = StartApp ($on + @{ TWOFLY_TEST_MOVE = 'wait@3;pick;cancel@40' })
        $stage = 0; $id = ''; $end = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $end -and $stage -lt 4) {  # the stand-in for the Mac side
            $a = Asked
            if ($stage -eq 0) { Say @('state=ready', 'path=~/Games/TwoFly'); if ($a -match 'action=pick') { $stage = 1; $pick = "$a"; $id = [regex]::Match("$a", 'id=(\S+)').Groups[1].Value } }
            elseif ($stage -eq 1) { Say @('state=picked', "id=$id", 'path=~/Games/TwoFly', 'to=/Volumes/Disk/TwoFly', 'from=~/Games/TwoFly', 'games=1', 'bytes=5000000000', 'free=120000000000', 'synced=no'); if ($a -match 'action=move\nto=/Volumes/Disk/TwoFly') { $stage = 2 } }
            elseif ($stage -eq 2) { Say @('state=moving', 'path=~/Games/TwoFly', 'to=/Volumes/Disk/TwoFly', 'percent=42', 'game=Call of Duty 2', 'number=1', 'count=1'); if ($a -match 'action=cancel') { $stage = 3 } }
            else { Say @('state=ready', 'path=~/Games/TwoFly', 'note=Stopped. Nothing was moved.'); $stage = 4; Start-Sleep 3 }
            Start-Sleep -Milliseconds 300
        }
        CloseApp $p
        $log = Log
        Check ($stage -eq 4) "pick, move and cancel reach the Mac side (stage $stage)"
        Check ($pick -match "version=2\nid=\S+\naction=pick\ngames=1\nunit=Call of Duty 2 Online\nitem=CoD2 Online\n") 'pick names the games on GAMES and their folders, nothing else'
        Check ($log -match 'question: Keep your games here\? \| /Volumes/Disk/TwoFly \| 1 game \(4\.7 GB\) moves there from ~/Games/TwoFly \| 111\.8 GB is free there\.') 'the question: how many, how big, from where, to where, the free space'
        $moving = @('state=moving', 'path=~/Games/TwoFly', 'to=/Volumes/Disk/TwoFly', 'percent=42', 'game=Call of Duty 2', 'number=1', 'count=1')
        $t = MacShot 'mac-moving' 4 $moving $on
        Check (($t -join '') -match 'location\|/Volumes/Disk/TwoFly\|moving 42\|Call of Duty 2  \(1 of 1\)') 'SETTINGS shows the percentage'
        $games_ = $on.Clone(); $games_.TWOFLY_TAB = 'games'; $games_.TWOFLY_TEST_MOVE = 'none'
        $t = MacShot 'mac-games' 4 $moving $games_
        Check (@($t -match '^card\|Call of Duty 2 Online\|.*\|wait$').Count -eq 1) 'GAMES: no game can be played now'
        $refused = 'That folder is synced (OneDrive, iCloud): all your games would be uploaded. Pick another one.'
        $t = MacShot 'mac-refused' 4 @('state=ready', 'path=~/Games/TwoFly', "error=$refused") $on
        Check (($t -join '').Contains("||$refused|")) 'a refusal of the Mac side is shown'
        foreach ($c in @(@('mac-question', 'no', @('to=/Volumes/Disk/TwoFly', 'from=~/Games/TwoFly', 'free=120000000000')), @('mac-question-shared', 'yes', @('to=~/Mine', 'from=~/Library/CloudStorage/OneDrive-Personal/games/Games', 'free=120000000000')))) {
            $null = MacShot $c[0] 6 (@('state=picked', "id=$($c[0])", 'path=~/Games/TwoFly', 'games=1', 'bytes=5000000000', "synced=$($c[1])") + $c[2]) ($on + @{ TWOFLY_TEST_ANSWER = '' })
        }
        Check ((Log) -match '1 game \(4\.7 GB\) is copied there from ~/Library/CloudStorage/OneDrive-Personal/games/Games \| 111\.8 GB is free there\. \| That folder is shared: the games in it stay there') 'a shared folder: the question says copied, and that the games stay there'
        # a game that is open, a delete or a download on its way: no folder window at all
        $n = (Asked).Count
        $env:TWOFLY_TEST_STUBSLEEP = '60000'; $g = Start-Process "$beside\CoD2 Online\CoD2Online.exe" -PassThru; $env:TWOFLY_TEST_STUBSLEEP = $null
        $from = (Log).Length
        $null = MacShot 'mac-open' 5 @('state=ready', 'path=~/Games/TwoFly') ($on + @{ TWOFLY_TEST_MOVE = 'wait@1;pick' })
        Check ((Log).Substring($from) -match 'games location: Call of Duty 2 Online is still open\. Close it first\.' -and (Asked).Count -eq $n) 'a game is open: said at once, nothing is asked'
        Kill $g
        # its disk is away
        $t = MacShot 'mac-gone' 4 @('state=gone', 'path=/Volumes/Disk/TwoFly') $on
        Check (($t -join '') -eq 'location|/Volumes/Disk/TwoFly||This folder is not there now. Is its disk connected?|') 'its disk is away: SETTINGS says so'
        Check (AllIn $beside @('CoD2 Online')) 'TwoFly itself moved nothing'
        Move-Item $beside "$dir\hidden"
        $null = MacShot 'mac-gone-games' 4 @('state=gone', 'path=/Volumes/Disk/TwoFly') $games_
        Check ((Log) -match 'games location: /Volumes/Disk/TwoFly is not there now') 'and GAMES too'
        Move-Item "$dir\hidden" $beside
    }
    if ($Shots) {
        Run 'screenshots' {
            $slow = $copy + @{ TWOFLY_TEST_MOVERATE = '700' }
            NewCase 'shots'; PutGames $old @('GTA2', 'DeathRally'); PutGames $beside @('CoD2 Online', 'Thing')
            foreach ($d in 'D1', 'D2', 'D3') { New-Item -ItemType Directory -Force "$dir\$d" | Out-Null }
            $null = Shot 'question' 5 @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_MOVE = "change:$dir\D1" }
            $null = Shot 'question-onedrive' 5 @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_MOVE = "change:$dir\D1"; OneDrive = "$dir\app" }
            $null = Shot 'error' 5 @{ TWOFLY_TEST_MOVE = "change:$dir\cloud"; OneDrive = "$dir\cloud" }
            $null = Shot 'small-settings' 5 @{ TWOFLY_TEST_SIZE = '960x600' }
            $null = Shot 'moving' 6 ($slow + @{ TWOFLY_TEST_MOVE = "change:$dir\D1"; TWOFLY_TEST_ANSWER = 'yes+' })
            $null = Shot 'games-moving' 6 ($slow + @{ TWOFLY_TAB = 'games' })
            $null = Shot 'small-moving' 5 ($slow + @{ TWOFLY_TEST_SIZE = '960x600' })
            $null = Shot 'host-moving' 5 ($slow + @{ TWOFLY_TAB = 'host' })
            Check ((Get-ChildItem "$Shots\*.png").Count -ge 8) "in $Shots"
        }
    }
    if ($Big) {
        Run 'a big game' {
            NewCase 'big'; $name = Split-Path $Big -Leaf; $size = (Get-Item $Big).Length
            New-Item -ItemType Directory -Force "$old\Big" | Out-Null; Copy-Item $Big "$old\Big\$name"
            $want = FileSha $Big
            Check ((FileSha "$old\Big\$name") -eq $want) "a copy of $name, $([Math]::Round($size / 1e9, 2)) GB"
            foreach ($r in @(@('the same disk', @{}, "$dir\A"), @('another disk', $copy, "$dir\B"))) {
                $from = (Log).Length
                $p = StartApp ($r[1] + @{ TWOFLY_TEST_MOVE = "change:$($r[2])" })
                [void](WaitLog 'move: the location becomes' 30 $from); $w = [Diagnostics.Stopwatch]::StartNew()
                $ok = WaitLog 'move: over: 1 of 1' 600 $from; $w.Stop()
                CloseApp $p
                Check ($ok -and (FileSha "$($r[2])\Big\$name") -eq $want -and @(Get-ChildItem $dir -Recurse -File -Filter $name).Count -eq 1) "$($r[0]): $([Math]::Round($w.Elapsed.TotalSeconds, 1)) s, SHA-256 right, in one place only"
            }
            Remove-Item $dir -Recurse -Force
        }
    }
} finally {
    foreach ($p in $apps) { if (-not $p.HasExited) { $p.Kill() } }
    if ($server -and -not $server.HasExited) { $server.Kill() }
}
Write-Host ''
Write-Host "Output: $root"
if ($fails) { Write-Host "$fails FAILED"; exit 1 } elseif (-not $ran) { Write-Host 'no such case'; exit 1 } else { Write-Host 'ALL PASSED' }
