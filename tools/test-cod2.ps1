# Background test of TwoFly's Call of Duty 2 card (gamesdev-tracker #57), without a window and without starting a game.
# A fake CoD2Online.exe (tools\cod2-test-stub.c, FileVersion 0.3.2 as the real launcher) + small fake .bin parts,
# mod-version.txt 0.2.5, and a fake GitHub release v0.2.6 (tools\test-github.ps1).
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-cod2.ps1 [-Exe dist\TwoFly.exe] [-Port 8463] [-Screenshot]
# Output in %TEMP%\twofly-cod2-test; ends with PASS/FAIL lines. Needs llvm-mingw (same search as tools\build.ps1).
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [int]$Port = 8463, [switch]$Screenshot)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path

# llvm-mingw, as tools\build.ps1 finds it
$Toolchain = $env:TWOFLY_TOOLCHAIN
if (-not $Toolchain) {
    foreach ($c in @("$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin')) {
        if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break }
    }
}
if (-not $Toolchain) { throw 'llvm-mingw not found: pass TWOFLY_TOOLCHAIN' }

$root = Join-Path $env:TEMP 'twofly-cod2-run'
if (Test-Path $root) { Remove-Item $root -Recurse -Force }
$srv = New-Item -ItemType Directory -Force "$root\server"
$data = New-Item -ItemType Directory -Force "$root\data"
$profileRoot = New-Item -ItemType Directory -Force "$root\profile"
$gamesDir = New-Item -ItemType Directory -Force "$root\games\Games\CoD2 Online"
$fails = 0
function Check($ok, $what) {
    if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what"; $script:fails++ }
}
function Save([Parameter(Position = 0)][string]$path, [Parameter(ValueFromPipeline)][string]$text) {
    process { [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding $false)) }
}

# 1. Fake CoD2Online.exe with FileVersion 0.3.2 (the launcher version) and the stub's logging/exit behaviour.
@'
1 VERSIONINFO
FILEVERSION 0,3,2,0
PRODUCTVERSION 0,3,2,0
FILEOS 0x4
FILETYPE 0x1
BEGIN
 BLOCK "StringFileInfo"
 BEGIN
  BLOCK "040904B0"
  BEGIN
   VALUE "FileVersion", "0.3.2"
   VALUE "ProductVersion", "0.3.2"
  END
 END
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x409, 1200
 END
END
'@ | Set-Content "$root\stub.rc" -Encoding ascii
& "$Toolchain\i686-w64-mingw32-windres.exe" -O coff -o "$root\stub.res.o" "$root\stub.rc"
if ($LASTEXITCODE) { throw 'windres failed' }
$cc = if (Test-Path "$Toolchain\i686-w64-mingw32-clang.exe") { "$Toolchain\i686-w64-mingw32-clang.exe" } else { "$Toolchain\i686-w64-mingw32-clang++.exe" }
& $cc -O2 -municode -mwindows -static -s "$PSScriptRoot\cod2-test-stub.c" "$root\stub.res.o" -o "$gamesDir\CoD2Online.exe" -luser32
if ($LASTEXITCODE) { throw 'stub compile failed' }
'fake game data' | Set-Content "$gamesDir\CoD2Online.bin" -NoNewline
'fake game data 2' | Set-Content "$gamesDir\CoD2Online.bin.001" -NoNewline
New-Item -ItemType Directory -Force "$profileRoot\CoD2-Online" | Out-Null
'0.2.5' | Set-Content "$profileRoot\CoD2-Online\mod-version.txt" -NoNewline

# 2. The fake GitHub: a newer release v0.2.6 of cod2-online (feed + API + latest redirect).
$rel = @(@{ tag_name = 'v0.2.6'; prerelease = $false; draft = $false; published_at = '2026-12-17T10:00:00Z'
            body = 'New: mod 0.2.6.'; assets = @() })
($rel | ConvertTo-Json -Depth 5) | Save "$srv\cod2-online.json"
$feed = @"
<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>tag:github.com,2008:Repository/1/v0.2.6</id>
    <updated>2026-12-17T10:00:00Z</updated>
    <content type="html">&lt;p&gt;New: mod 0.2.6.&lt;/p&gt;</content>
  </entry>
</feed>
"@
$feed | Save "$srv\cod2-online.atom"
'v0.2.6' | Set-Content "$srv\cod2-online.latest"
'ok' | Set-Content "$srv\mode.txt"

$server = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$PSScriptRoot\test-github.ps1",
    '-Folder', "$srv", '-Port', "$Port" -WindowStyle Hidden -PassThru
Start-Sleep 2

function RunScan([string]$what = 'scan', [string]$shot = '', [int]$seconds = 8, [hashtable]$envs = @{}) {
    $out = "$root\out.txt"
    Remove-Item $out -ErrorAction SilentlyContinue
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$data"; TWOFLY_TEST_API = "http://127.0.0.1:$Port"
              TWOFLY_NOUPDATE = '1'; TWOFLY_GAMES_DIR = "$root\games"; TWOFLY_NOWATCH = '1'
              TWOFLY_TEST_PROFILE_ROOT = "$profileRoot"; TWOFLY_TEST_OUT = $out; TWOFLY_TEST_STUBVERSION = '0.2.6' }
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    if ($shot) { $all['TWOFLY_SCREENSHOT'] = $shot; $all['TWOFLY_SCREENSHOT_SECONDS'] = "$seconds" }
    $old = @{}
    foreach ($k in $all.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try {
        if ($what -eq 'scan') {
            $p = Start-Process $Exe -ArgumentList '--mod-test', 'scan' -PassThru -WindowStyle Hidden
            if (-not $p.WaitForExit(60000)) { $p.Kill(); $p.WaitForExit() }
        } else {
            $p = Start-Process $Exe -PassThru
            if (-not $p.WaitForExit(($seconds + 20) * 1000)) { $p.Kill(); $p.WaitForExit() }
        }
    } finally {
        foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }
    if (Test-Path $out) { Get-Content $out }
}
function RunUpdate([string]$exitCode) {
    "$exitCode" | Set-Content "$gamesDir\stub-exit.txt" -NoNewline
    '0.2.5' | Set-Content "$profileRoot\CoD2-Online\mod-version.txt" -NoNewline
    Remove-Item "$gamesDir\stub-args.txt" -ErrorAction SilentlyContinue
    $out = "$root\out.txt"
    Remove-Item $out -ErrorAction SilentlyContinue
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$data"; TWOFLY_NOUPDATE = '1'
              TWOFLY_GAMES_DIR = "$root\games"; TWOFLY_TEST_PROFILE_ROOT = "$profileRoot"
              TWOFLY_TEST_OUT = $out; TWOFLY_TEST_STUBVERSION = '0.2.6' }
    $old = @{}
    foreach ($k in $all.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try {
        $p = Start-Process $Exe -ArgumentList '--mod-test', 'update' -PassThru -WindowStyle Hidden
        if (-not $p.WaitForExit(60000)) { $p.Kill(); $p.WaitForExit() }
    } finally {
        foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }
    if (Test-Path $out) { Get-Content $out }
}

try {
    # 3. Scan: the card shows the mod version 0.2.5 (from mod-version.txt), not the launcher's 0.3.2; newest 0.2.6;
    #    no blocker (the old "not a one-file exe" is gone).
    $scan = RunScan 'scan'
    Write-Host ($scan -join "`n")
    $card = ($scan | Where-Object { $_ -like "card`tCall of Duty 2 Online*" }) -join ''
    Check ($card -match 'local=0\.2\.5') 'card: local version is the mod version 0.2.5'
    Check ($card -notmatch 'local=0\.3\.2') 'card: launcher FileVersion 0.3.2 is not used as the version'
    Check ($card -match 'newest=0\.2\.6') 'card: newest release is 0.2.6'
    Check ($card -match 'block=\t') 'card: no update blocker'

    # 4. Missing mod-version.txt (fresh install): version unknown, still no blocker.
    Move-Item "$profileRoot\CoD2-Online\mod-version.txt" "$root\mod-version.bak"
    $scan = RunScan 'scan'
    $card = ($scan | Where-Object { $_ -like "card`tCall of Duty 2 Online*" }) -join ''
    Check ($card -match 'local=\t' -and $card -match 'block=\t') 'fresh install: version unknown, no blocker'
    Move-Item "$root\mod-version.bak" "$profileRoot\CoD2-Online\mod-version.txt"

    # 5. Missing .bin: blocked like SWAT 4's .bin.
    Move-Item "$gamesDir\CoD2Online.bin" "$root\bin.bak"
    $scan = RunScan 'scan'
    $card = ($scan | Where-Object { $_ -like "card`tCall of Duty 2 Online*" }) -join ''
    Check ($card -match 'block=the \.bin next to the exe is missing') 'missing .bin: blocked with the SWAT 4 message'
    Move-Item "$root\bin.bak" "$gamesDir\CoD2Online.bin"

    # 6. UPDATE runs CoD2Online.exe --update-only --no-ui hidden in its own folder: exit 0, 1, 2.
    '0.2.5' | Set-Content "$profileRoot\CoD2-Online\mod-version.txt" -NoNewline
    $u = RunUpdate 0
    Write-Host ($u -join "`n")
    $args1 = Get-Content "$gamesDir\stub-args.txt" -Raw -Encoding Unicode -ErrorAction SilentlyContinue
    Check ($u -match '^ok') 'update exit 0: ok'
    Check ($u -match 'exit 0') 'update exit 0: message says exit 0'
    Check ($args1 -match '--update-only --no-ui') 'update: runs with --update-only --no-ui'
    Check ($args1 -match "cwd=$([regex]::Escape($gamesDir))") 'update: runs in the game folder'
    Check ((Get-Content "$profileRoot\CoD2-Online\mod-version.txt" -Raw).Trim() -eq '0.2.6') 'update: mod-version.txt now 0.2.6'
    $after = RunScan 'scan'
    $card = ($after | Where-Object { $_ -like "card`tCall of Duty 2 Online*" }) -join ''
    Check ($card -match 'local=0\.2\.6') 'after update: card shows 0.2.6'

    $u = RunUpdate 1
    Write-Host ($u -join "`n")
    Check ($u -match '^FAILED' -and $u -match 'exit 1') 'update exit 1: failed'
    $u = RunUpdate 2
    Write-Host ($u -join "`n")
    Check ($u -match '^FAILED' -and $u -match 'updates are turned off.*exit 2') 'update exit 2: updates off'
    Remove-Item "$gamesDir\stub-exit.txt" -ErrorAction SilentlyContinue

    # 7. Optional screenshot of the card with an update ready (local 0.2.5, newest 0.2.6, UPDATE button).
    if ($Screenshot) {
        '0.2.5' | Set-Content "$profileRoot\CoD2-Online\mod-version.txt" -NoNewline
        $shot = "$root\cod2-card.bmp"
        RunScan 'ui' $shot 8 @{ TWOFLY_TAB = 'games' } | Out-Null
        Check (Test-Path $shot) "screenshot written: $shot"
        $log = Get-Content "$data\logs\*.log" -ErrorAction SilentlyContinue | Out-String
        Check ($log -match "CoD2Online\.exe: local '0\.2\.5', newest '0\.2\.6'") 'log: local 0.2.5, newest 0.2.6'
        Check ($log -notmatch 'not a one-file exe') 'log: no one-file blocker'
    }
} finally {
    'stop' | Set-Content "$srv\stop.txt"
    Start-Sleep 1
    if (-not $server.HasExited) { $server.Kill() }
}
Write-Host ''
Write-Host "Work folder: $root"
if ($fails) { Write-Host "$fails FAILED"; exit 1 } else { Write-Host 'ALL PASSED' }
