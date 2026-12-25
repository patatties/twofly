# Background test of GamesMac (macOS packages of Windows games, src\gamesmac.cpp) on Windows: no game, no Mac, no window
# in the way (TwoFly's own screenshots). TWOFLY_MAC=1 and the TWOFLY_MAC_* / TWOFLY_GAMESMAC_DIR variables stand in for
# macos/TwoFly.sh; a PowerShell script stands in for macos/gamesmac.sh, the helper on the Mac side (same files: alive,
# requests\<id>.req, runs\<id>.status).
#   powershell -ExecutionPolicy Bypass -File tools\test-gamesmac.ps1 [-Exe dist\TwoFly.exe] [-NoUi]
# Work folder: build\gamesmac-test (in this worktree). Ends with PASS/FAIL lines.
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [switch]$NoUi)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$repo = (Resolve-Path "$PSScriptRoot\..").Path

$Toolchain = $env:TWOFLY_TOOLCHAIN
if (-not $Toolchain) {
    foreach ($c in @("$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin', 'C:\DEV\GamesDev\_tools\llvm-mingw\bin')) {
        if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break }
    }
}
if (-not $Toolchain) { throw 'llvm-mingw not found: pass TWOFLY_TOOLCHAIN' }

$root = Join-Path $repo 'build\gamesmac-test'
if (Test-Path $root) { Remove-Item $root -Recurse -Force }
$top = New-Item -ItemType Directory -Force "$root\games"                    # TwoFly's folder: Games and GamesMac
$gameDir = New-Item -ItemType Directory -Force "$top\Games\CoD2 Online"
# The Mac app as cod2-online ships it (GamesMac\Call of Duty 2.app, its manifest in Contents\Resources), plus a package folder
# (GamesMac\<name>\twofly.json) of another game and a folder without a manifest: both must be harmless.
$appDir = New-Item -ItemType Directory -Force "$top\GamesMac\Call of Duty 2.app"
$pkgDir = New-Item -ItemType Directory -Force "$appDir\Contents\Resources"
New-Item -ItemType Directory -Force "$appDir\Contents\MacOS" | Out-Null
[IO.File]::WriteAllText("$appDir\Contents\MacOS\Call of Duty 2", "#!/bin/bash`n")
New-Item -ItemType Directory -Force "$top\GamesMac\Empty" | Out-Null
$data = New-Item -ItemType Directory -Force "$root\data"
$profileRoot = New-Item -ItemType Directory -Force "$root\profile"
$bridge = New-Item -ItemType Directory -Force "$root\bridge"
$macDir = New-Item -ItemType Directory -Force "$root\macdir"
$shots = New-Item -ItemType Directory -Force "$root\shots"
$fails = 0
function Check($ok, $what) { if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what"; $script:fails++ } }
function Save([string]$path, [string]$text) { [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding $false)) }
function Now { [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() }

# The fake CoD2Online.exe of tools\test-cod2.ps1 (records its arguments): it must never run here, the Mac route starts nothing.
$cc = if (Test-Path "$Toolchain\i686-w64-mingw32-clang.exe") { "$Toolchain\i686-w64-mingw32-clang.exe" } else { "$Toolchain\i686-w64-mingw32-clang++.exe" }
& $cc -O2 -municode -mwindows -static -s "$PSScriptRoot\cod2-test-stub.c" -o "$gameDir\CoD2Online.exe" -luser32
if ($LASTEXITCODE) { throw 'stub compile failed' }
Save "$gameDir\CoD2Online.bin" 'fake game data'
Save "$top\Games\GTA2.exe" 'fake GTA2'  # no Mac app: TwoFly does not show these two on a Mac
Save "$top\Games\Some Tool.exe" 'fake tool'
Save "$gameDir\CoD2Online.bin.001" 'fake game data 2'
New-Item -ItemType Directory -Force "$profileRoot\CoD2-Online" | Out-Null
Save "$profileRoot\CoD2-Online\mod-version.txt" '0.2.27'

# The manifest as cod2-online ships it (mac\app\twofly.json), with an mtld3d option to see it pass.
$manifest = @'
{
  "schema": 1,
  "type": "mac",
  "id": "call-of-duty-2",
  "title": "Call of Duty 2 Online",
  "version": "1.0.0",
  "runtime": {
    "name": "mach9",
    "tag": "v0.8.1",
    "url": "https://github.com/athei/mach9/releases/download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz",
    "sha256": "8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25",
    "size": 114815804,
    "min_macos": "27.0",
    "arch": "arm64",
    "wine": "wine/bin/wine"
  },
  "exe": "../../Games/CoD2 Online/CoD2Online.exe",
  "args": [],
  "env": { "TWOFLY_MAC": "1", "MTLD3D_CONFIG": "cursor.software=true" },
  "settings": { "env": "TWOFLY_COD2_SETTINGS", "values": { "r_fullscreen": "0", "com_maxfps": "0" } },
  "update": { "provider": "github-releases", "repo": "patatties/cod2-online", "asset": "twofly-mac.json", "checksums": "checksums.txt" }
}
'@
Save "$pkgDir\twofly.json" $manifest

$base = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$data"; TWOFLY_NOUPDATE = '1'; TWOFLY_NOWATCH = '1'; TWOFLY_TEST_API = 'http://127.0.0.1:9'
           TWOFLY_GAMES_DIR = "$top"; TWOFLY_TEST_PROFILE_ROOT = "$profileRoot"; TWOFLY_MAC = '1'; TWOFLY_MAC_DIR = "$macDir"
           TWOFLY_GAMESMAC_DIR = "$bridge"; TWOFLY_MAC_ARCH = 'arm64'; TWOFLY_MAC_OS = '27.2' }
function WithEnv([hashtable]$envs, [scriptblock]$body) {
    $all = $base.Clone()
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    $old = @{}
    foreach ($k in $all.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try { & $body } finally { foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) } }
}
function ModTest([string]$what = 'gamesmac', [hashtable]$envs = @{}) {
    $out = "$root\out.txt"
    Remove-Item $out -ErrorAction SilentlyContinue
    $envs['TWOFLY_TEST_OUT'] = $out
    WithEnv $envs {
        $p = Start-Process $Exe -ArgumentList '--mod-test', $what -PassThru -WindowStyle Hidden
        if (-not $p.WaitForExit(60000)) { $p.Kill(); $p.WaitForExit() }
    }
    if (Test-Path $out) { return @(Get-Content $out) } else { return @() }
}
function Alive([long]$t = (Now)) { Save "$bridge\alive" "$t" }
function Card($lines) { ($lines | Where-Object { $_ -like "card`tCall of Duty 2 Online*" }) -join '' }
function Req($lines, $label) {  # the lines of one request block
    $i = [array]::IndexOf($lines, "request $label")
    if ($i -lt 0) { return @() }
    $block = @()
    for ($j = $i + 1; $j -lt $lines.Count -and $lines[$j] -notlike 'request *' -and $lines[$j] -notlike "card`t*"; $j++) { $block += $lines[$j] }
    return $block
}

# --- 1. The route and the requests -------------------------------------------------------------------------------------
Alive
$r = ModTest
Write-Host ($r -join "`n")
Check (($r -join "`n") -match "package`tCall of Duty 2\.app: Call of Duty 2 Online 1\.0\.0 \(folder\), runtime mach9 v0\.8\.1 \(arm64, macOS 27\.0\+\), game \.\./\.\./Games/CoD2 Online/CoD2Online\.exe") 'package read: title, version, runtime, game'
Check ((Card $r) -eq "card`tCall of Duty 2 Online`tmac") 'Apple Silicon, macOS 27.2, helper alive: the CoD2 card goes through GamesMac (one card)'
$play = Req $r 'Playing'
Check ($play -contains 'version=1' -and $play -contains 'what=Playing' -and $play -contains 'package=call-of-duty-2') 'PLAY request: version, what, package'
Check ($play -contains 'game=Games\CoD2 Online\CoD2Online.exe') 'PLAY request: the game relative to the folder of Games (no copy, no full path)'
Check (-not ($play | Where-Object { $_ -like 'arg=*' })) 'PLAY request: no arguments (as the Windows route: CoD2 PLAY has none)'
Check ($play -contains 'env=TWOFLY_MAC=1' -and $play -contains 'env=MTLD3D_CONFIG=cursor.software=true') 'PLAY request: the package environment'
Check ($play -contains 'env=TWOFLY_COD2_SETTINGS=r_fullscreen=0 com_maxfps=0') 'PLAY request: the dvar settings as TWOFLY_COD2_SETTINGS'
Check ($play -contains 'runtime.sha256=8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25' -and $play -contains 'runtime.size=114815804' -and
       $play -contains 'runtime.min_macos=27.0' -and $play -contains 'runtime.wine=wine/bin/wine') 'PLAY request: the runtime pin'
# HOST and JOIN: the same arguments as the Windows route builds for this card (--mod-test scan prints them)
$scan = ModTest 'scan' @{ TWOFLY_MAC = ''; TWOFLY_TEST_API = 'http://127.0.0.1:9' }
$winJoin = (($scan | Where-Object { $_ -like "  join`t`"CoD2Online*" }) -join '') -replace '^  join\t"CoD2Online\.exe" ', ''
$join = Req $r 'Joining (Steam)'
Check ($winJoin -eq '+connect_lobby 1234' -and $join -contains 'arg=+connect_lobby' -and $join -contains 'arg=1234') "JOIN (Steam) request: the Windows route's arguments, one by one ($winJoin)"
$ajoin = Req $r 'Joining'
Check (($ajoin | Where-Object { $_ -like 'arg=*' }).Count -ge 1) "JOIN (address) request: $((($ajoin | Where-Object { $_ -like 'arg=*' }) -join ' '))"
$host1 = Req $r 'Hosting'
Check ($host1.Count -gt 0 -and -not ($host1 | Where-Object { $_ -like 'error=*' })) "HOST request: $((($host1 | Where-Object { $_ -like 'arg=*' -or $_ -like 'env=*' }) -join ' '))"

# --- 2. A Mac that cannot run it keeps the Windows route ----------------------------------------------------------------
Alive
$r = ModTest 'gamesmac' @{ TWOFLY_MAC_OS = '26.4' }
Check ((Card $r) -eq "card`tCall of Duty 2 Online`twindows`tmacOS 26.4 is older than 27.0") 'macOS 26.4: Windows route (as today)'
$r = ModTest 'gamesmac' @{ TWOFLY_GAMESMAC_DIR = '' }
Check ((Card $r) -like "card`tCall of Duty 2 Online`twindows`tthis TwoFly.app has no GamesMac helper*") 'older TwoFly.app (no helper): Windows route'
$r = ModTest 'gamesmac' @{ TWOFLY_MAC = '' }
Check ((Card $r) -eq "card`tCall of Duty 2 Online`twindows`tnot on a Mac") 'Windows: GamesMac is ignored'
Alive ((Now) - 60)
$r = ModTest
Check ((Card $r) -eq "card`tCall of Duty 2 Online`twindows`tthe GamesMac helper is not running") 'helper silent for a minute: Windows route'
Alive

# --- 2b. Only games with a Mac app are shown on a Mac (Call of Duty 2 and 4, and any game with a valid package) --------
function Cards($lines) { (@($lines | Where-Object { $_ -like "card`t*" }) | ForEach-Object { ($_ -split "`t")[1] }) -join ', ' }
Alive
Check ((Cards (ModTest)) -eq 'Call of Duty 2 Online') 'GTA2 and an unknown exe in the Games folder have no card'
Check ((Cards (ModTest 'gamesmac' @{ TWOFLY_MAC_OS = '12.6' })) -eq 'Call of Duty 2 Online') 'macOS 12.6: the same card'
Rename-Item "$top\GamesMac" 'GamesMac-away'
Check ((Cards (ModTest)) -eq 'Call of Duty 2 Online') 'without its package Call of Duty 2 has its card too'
Rename-Item "$top\GamesMac-away" 'GamesMac'
# Call of Duty 4: a card without its package, and with the package as call-of-duty-4-online ships it the GamesMac route
$fourDir = New-Item -ItemType Directory -Force "$top\Games\CoD4 MW Online"
Save "$fourDir\CoD4 MW 1.7.exe" 'fake CoD4'
Save "$fourDir\CoD4 MW 1.7.dat" 'fake CoD4 data'
$r = ModTest
Check ((Cards $r) -eq 'Call of Duty 2 Online, Call of Duty 4 Online') 'without its package Call of Duty 4 has its card'
Check (@($r -like "card`tCall of Duty 4 Online`twindows*").Count -eq 1) 'and then the Windows route'
$fourPkg = New-Item -ItemType Directory -Force "$top\GamesMac\Call of Duty 4.app\Contents\Resources"
Save "$fourPkg\twofly.json" $manifest.Replace('call-of-duty-2', 'call-of-duty-4').Replace('Call of Duty 2 Online', 'Call of Duty 4: Modern Warfare').Replace('CoD2 Online/CoD2Online.exe', 'CoD4 MW Online/CoD4 MW 1.7.exe').Replace("  `"settings`": { `"env`": `"TWOFLY_COD2_SETTINGS`", `"values`": { `"r_fullscreen`": `"0`", `"com_maxfps`": `"0`" } },`r`n", '').Replace("  `"settings`": { `"env`": `"TWOFLY_COD2_SETTINGS`", `"values`": { `"r_fullscreen`": `"0`", `"com_maxfps`": `"0`" } },`n", '').Replace('patatties/cod2-online', 'patatties/call-of-duty-4-online')
$r = ModTest
Check (@($r -like "card`tCall of Duty 4 Online`tmac").Count -eq 1 -and (Card $r) -eq "card`tCall of Duty 2 Online`tmac") 'with its package: both games go through GamesMac'
$i = [array]::IndexOf($r, "card`tCall of Duty 4 Online`tmac")
$play = Req @($r[$i..($r.Count - 1)]) 'Playing'
Check ($play -contains 'package=call-of-duty-4' -and $play -contains 'game=Games\CoD4 MW Online\CoD4 MW 1.7.exe' -and $play -contains 'arg=--play') 'its PLAY request: package, game and --play, as on Windows'
Remove-Item "$top\GamesMac\Call of Duty 4.app", $fourDir -Recurse
$gtaPkg = New-Item -ItemType Directory -Force "$top\GamesMac\GTA2"
Save "$gtaPkg\twofly.json" $manifest.Replace('call-of-duty-2', 'gta2').Replace('Call of Duty 2 Online', 'GTA2 Online').Replace('../../Games/CoD2 Online/CoD2Online.exe', '../../Games/GTA2.exe').Replace('"schema": 1', '"schema": 9')
Check ((Cards (ModTest)) -eq 'Call of Duty 2 Online') 'a package that is not valid does not count'
Save "$gtaPkg\twofly.json" $manifest.Replace('call-of-duty-2', 'gta2').Replace('Call of Duty 2 Online', 'GTA2 Online').Replace('../../Games/CoD2 Online/CoD2Online.exe', '../../Games/GTA2.exe')
$lobbies = "$root\lobbies.txt"
Save $lobbies "cod2`t`t`tname=Two lobby`tmap=mp_toujane`tcl=1`tmax=8`ngta2`t`t`tname=Gta lobby`tcl=1`tmax=4`ncod4`t`t`tname=Four lobby`tcl=1`tmax=8`n"
function Join([hashtable]$envs) {
    WithEnv ($envs + @{ TWOFLY_TAB = 'join'; TWOFLY_JOIN_GAME = 'all'; TWOFLY_SOURCE = 'steam'; TWOFLY_TEST_LOBBIES = $lobbies; TWOFLY_SCREENSHOT = "$shots\join.bmp"; TWOFLY_SCREENSHOT_SECONDS = '5' }) {
        $p = Start-Process $Exe -PassThru; if (-not $p.WaitForExit(30000)) { $p.Kill(); $p.WaitForExit() } }
    (@(Get-Content "$shots\join.bmp.txt") | Where-Object { $_ -match '(\w+) lobby' } | ForEach-Object { [regex]::Match($_, '(\w+) lobby').Groups[1].Value } | Sort-Object) -join ', '
}
Check ((Cards (ModTest)) -eq 'Call of Duty 2 Online, GTA2 Online') 'a valid package of another game: its card is there too'
if (-not $NoUi) { $j = Join @{}; Check ($j -eq 'Four, Gta, Two') "JOIN lists the games with a Mac app: $j" }
Remove-Item $gtaPkg -Recurse
if (-not $NoUi) {
    $j = Join @{}; Check ($j -eq 'Four, Two') "JOIN without that package: $j"
    $j = Join @{ TWOFLY_MAC = '' }; Check ($j -eq 'Four, Gta, Two') "JOIN on Windows lists them all: $j"
    Move-Item $gameDir "$root\cod2-away"
    WithEnv @{ TWOFLY_TAB = 'games'; TWOFLY_SCREENSHOT = "$shots\empty.bmp"; TWOFLY_SCREENSHOT_SECONDS = '4' } { $p = Start-Process $Exe -PassThru; if (-not $p.WaitForExit(30000)) { $p.Kill(); $p.WaitForExit() } }
    Check (-not ((Get-Content "$shots\empty.bmp.txt") -like 'card|*')) 'without these games: no cards, and the text says which games there can be (shots\empty.bmp)'
    Move-Item "$root\cod2-away" $gameDir
}
$r = ModTest 'scan' @{ TWOFLY_MAC = '' }
Check (@($r -like "card`t*").Count -eq 3) 'on Windows all three have a card'

# --- 3. Manifests TwoFly refuses (the card keeps the Windows route) -----------------------------------------------------
$bad = [ordered]@{
    'type is not "mac"'                                  = { param($j) $j.type = 'mod' }
    'unknown schema'                                     = { param($j) $j.schema = 2 }
    'runtime "wine-x" is not one TwoFly knows'           = { param($j) $j.runtime.name = 'wine-x' }
    'runtime url must start with https://github.com/athei/mach9/releases/download/' = { param($j) $j.runtime.url = 'https://example.com/wine.tar.xz' }
    'runtime url must be https://github.com/athei/mach9/releases/download/v0.8.1/<name>.tar.xz' = { param($j) $j.runtime.url = 'https://github.com/athei/mach9/releases/download/v0.9.0/wine.tar.xz' }
    'runtime sha256 is not 64 hex digits'                = { param($j) $j.runtime.sha256 = 'abc' }
    'runtime size is not a number of bytes'              = { param($j) $j.runtime.size = '12' }
    'runtime min_macos is not a macOS version'           = { param($j) $j.runtime.min_macos = 'latest' }
    'runtime mach9 is arm64 only'                        = { param($j) $j.runtime.arch = 'x86_64' }
    'runtime wine is not a relative path inside the archive' = { param($j) $j.runtime.wine = '../../bin/sh' }
    'exe is outside the folder that holds Games and GamesMac' = { param($j) $j.exe = '../../../evil.exe' }
    'exe is not a relative path to an .exe'              = { param($j) $j.exe = 'C:/Windows/notepad.exe' }
    'env PATH may not be set by a package'               = { param($j) $j.env | Add-Member -NotePropertyName PATH -NotePropertyValue '/tmp' }
    'env DYLD_INSERT_LIBRARIES may not be set by a package' = { param($j) $j.env | Add-Member -NotePropertyName DYLD_INSERT_LIBRARIES -NotePropertyValue 'x' }
    'settings r_mode is not name=value without spaces'   = { param($j) $j.settings.values | Add-Member -NotePropertyName r_mode -NotePropertyValue '1 2' }
    'version is not x.y.z'                               = { param($j) $j.version = '1.0' }
}
Alive
foreach ($why in $bad.Keys) {
    $j = $manifest | ConvertFrom-Json
    & $bad[$why] $j
    Save "$pkgDir\twofly.json" ($j | ConvertTo-Json -Depth 6)
    $r = ModTest
    $pkg = ($r | Where-Object { $_ -like "package`t*" }) -join ''
    Check ($pkg -like "*not usable: $why*" -and (Card $r) -like "card`tCall of Duty 2 Online`twindows*") "refused: $why"
}
Save "$pkgDir\twofly.json" $manifest

# --- 4. A newer package from the game's release (twofly-mac.json + checksums.txt, SHA-256 checked) ------------------
Alive
$rel = New-Item -ItemType Directory -Force "$root\release"
function Release([string]$version, [string]$cursor, [switch]$WrongSum) {
    $j = $manifest | ConvertFrom-Json
    $j.version = $version
    $j.env.MTLD3D_CONFIG = $cursor
    Save "$rel\twofly-mac.json" ($j | ConvertTo-Json -Depth 6)
    $sha = (Get-FileHash -Algorithm SHA256 "$rel\twofly-mac.json").Hash.ToLower()
    if ($WrongSum) { $sha = '0' * 64 }
    Save "$rel\checksums.txt" "$sha *twofly-mac.json`n1111111111111111111111111111111111111111111111111111111111111111 *manifest.json`n"
}
Remove-Item "$data\cache\gamesmac" -Recurse -Force -ErrorAction SilentlyContinue
Release '1.0.1' 'cursor.software=false' -WrongSum
$r = ModTest 'gamesmac' @{ TWOFLY_TEST_GAMESMAC_URL = "$rel" }
Check ($r -contains "refresh`tnone" -and ($r -join "`n") -match '1\.0\.0 \(folder\)') 'release asset not in checksums.txt: not used'
Release '0.9.0' 'cursor.software=false'
$r = ModTest 'gamesmac' @{ TWOFLY_TEST_GAMESMAC_URL = "$rel" }
Check ($r -contains "refresh`tnone" -and ($r -join "`n") -match '1\.0\.0 \(folder\)') 'older package in the release: the folder one stays'
Release '1.0.1' 'cursor.software=false'
$r = ModTest 'gamesmac' @{ TWOFLY_TEST_GAMESMAC_URL = "$rel" }
Check ($r -contains "refresh`tsaved" -and ($r -join "`n") -match '1\.0\.1 \(release\)') 'newer package in the release: saved and used (1.0.1)'
Check ((Req $r 'Playing') -contains 'env=MTLD3D_CONFIG=cursor.software=false') 'newer package: its environment goes with PLAY'
$r = ModTest
Check (($r -join "`n") -match '1\.0\.1 \(release\)') 'next start: the saved release package is used (no download needed)'
$log = Get-Content "$data\logs\*.log" -Raw -ErrorAction SilentlyContinue
Check ($log -match 'is not in its checksums\.txt: not used' -and $log -match 'package 1\.0\.1 from the latest release of patatties/cod2-online saved') 'log: checksum refusal and the saved package'
Remove-Item "$data\cache\gamesmac" -Recurse -Force -ErrorAction SilentlyContinue

# --- 5. UPDATE waits while the Mac runs the game (status file of the helper) -------------------------------------------
New-Item -ItemType Directory -Force "$bridge\runs" | Out-Null
function RunStatus([string]$id, [string]$state, [long]$t = (Now)) {
    Save "$bridge\runs\$id.status" "state=$state`ntext=`nmessage=`nprogress=-1`ncode=0`nupdated=$t`ngame=Games\CoD2 Online\CoD2Online.exe`ntitle=Call of Duty 2 Online`nwhat=Playing`npid=1`n"
}
RunStatus 'u1' 'running'
$u = ModTest 'update'
Check ((($u | Where-Object { $_ -like 'FAILED*' }) -join '') -eq "FAILED`tthe game is still running on this Mac: close it first") 'UPDATE refused while the helper says the game runs'
RunStatus 'u1' 'running' ((Now) - 120)
$u = ModTest 'update'
Check (-not ($u -match 'still running on this Mac')) 'a stale status (helper gone) does not block UPDATE'
RunStatus 'u1' 'exited'
$u = ModTest 'update'
Check (-not ($u -match 'still running on this Mac')) 'after the game exited UPDATE is allowed again'
Remove-Item "$bridge\runs\u1.status" -Force

# --- 6. The window: PLAY through the bridge, the bar, the end (a fake helper writes the states) ------------------------
if (-not $NoUi) {
    $helper = "$root\fake-helper.ps1"
    Save $helper @'
param([string]$Bridge, [string]$Scenario, [int]$Seconds = 70)
function Now { [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() }
function W([string]$p, [string]$t) { [IO.File]::WriteAllText("$p.tmp", $t); Move-Item -Force "$p.tmp" $p }
function Status($id, $state, $text = '', $msg = '', $code = 0) {
    W "$Bridge\runs\$id.status" "state=$state`ntext=$text`nmessage=$msg`nprogress=-1`ncode=$code`nupdated=$(Now)`ngame=Games\CoD2 Online\CoD2Online.exe`ntitle=Call of Duty 2 Online`nwhat=Playing`npid=4242`n"
}
New-Item -ItemType Directory -Force "$Bridge\requests", "$Bridge\runs" | Out-Null
$steps = @()
if ($Scenario -eq 'ok') {
    $steps = @(@('preparing', 'Getting ready', '', 0, 1), @('downloading', 'Getting the Apple Silicon runtime (once): 25%', '', 0, 1.5),
               @('downloading', 'Getting the Apple Silicon runtime (once): 75%', '', 0, 1.5), @('unpacking', 'Unpacking the Apple Silicon runtime (once)', '', 0, 1.5),
               @('setup', 'Setting up the Apple Silicon runtime (once)', '', 0, 1.5), @('starting', 'Starting', '', 0, 1), @('running', '', '', 0, 6),
               @('exited', '', '', 0, 0))
} elseif ($Scenario -eq 'fail') {
    $steps = @(@('preparing', 'Getting ready', '', 0, 1), @('downloading', 'Getting the Apple Silicon runtime (once): 10%', '', 0, 1.5),
               @('failed', '', 'The Apple Silicon runtime could not be downloaded. Check the internet connection and press PLAY again.', 0, 0))
} elseif ($Scenario -eq 'adopt') {
    $id = 'adopt-1'
    $steps = @(@('running', '', '', 0, 8), @('exited', '', '', 0, 0))
} elseif ($Scenario -eq 'app') {  # the helper gets the Mac app of the game while TwoFly is open (moved in as one folder)
    $app = Get-Date
} elseif ($Scenario -eq 'denied') {  # macOS: the player chose Don't Allow when asked whether "wine" may read OneDrive
    $steps = @(@('preparing', 'Getting ready', '', 0, 0.5), @('starting', 'If macOS asks about OneDrive, choose Allow', '', 0, 2),
               @('running', '', '', 0, 1.5),
               @('failed', '', 'macOS does not let "wine" read the game in OneDrive. Allow "wine" for OneDrive in System Settings > Privacy & Security > Files & Folders, then press PLAY again.', 0, 0))
}
$end = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $end) {
    W "$Bridge\alive" "$(Now)"
    if ($app -and ((Get-Date) - $app).TotalSeconds -ge 10) {
        $app = $null
        New-Item -ItemType Directory -Force "$Bridge\..\games\GamesMac" | Out-Null
        Move-Item "$Bridge\..\later\Call of Duty 2.app" "$Bridge\..\games\GamesMac\Call of Duty 2.app"
    }
    if ($Scenario -ne 'adopt') {
        $req = Get-ChildItem "$Bridge\requests\*.req" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($req) { $id = $req.BaseName; Copy-Item $req.FullName "$Bridge\seen-$id.req"; Remove-Item $req.FullName }
    }
    if ($id -and $steps.Count) {
        $s = $steps[0]
        if (-not $script:since) { $script:since = Get-Date }
        Status $id $s[0] $s[1] $s[2] $s[3]
        if ($s[0] -eq 'exited' -or $s[0] -eq 'failed') { $steps = @() }
        elseif (((Get-Date) - $script:since).TotalSeconds -ge $s[4]) { $steps = @($steps | Select-Object -Skip 1); $script:since = Get-Date }
    }
    Start-Sleep -Milliseconds 300
}
'@
    function Ui([string]$scenario, [string]$name, [int]$seconds, [hashtable]$envs = @{}) {
        Remove-Item "$bridge\runs\*", "$bridge\requests\*", "$bridge\seen-*" -Force -ErrorAction SilentlyContinue
        $fake = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $helper, '-Bridge', "$bridge", '-Scenario', $scenario,
            '-Seconds', "$($seconds + 10)" -WindowStyle Hidden -PassThru
        Start-Sleep 2
        $envs['TWOFLY_TAB'] = 'games'
        $envs['TWOFLY_SCREENSHOT'] = "$shots\$name-end.bmp"
        $envs['TWOFLY_SCREENSHOT_SECONDS'] = "$seconds"
        $envs['TWOFLY_GAMESMAC_SHOTS'] = "$shots\$name"
        WithEnv $envs {
            $p = Start-Process $Exe -PassThru
            if (-not $p.WaitForExit(($seconds + 30) * 1000)) { $p.Kill(); $p.WaitForExit() }
        }
        if (-not $fake.HasExited) { $fake.Kill() }
    }
    function Dump($file) { if (Test-Path $file) { (Get-Content -Encoding UTF8 $file) -join ' | ' } else { '' } }

    Remove-Item "$gameDir\stub-args.txt" -ErrorAction SilentlyContinue
    Ui 'ok' 'play' 24 @{ TWOFLY_TEST_PLAY = 'CoD2Online' }
    $seen = @(Get-ChildItem "$bridge\seen-*.req" -ErrorAction SilentlyContinue)
    Check ($seen.Count -eq 1) 'PLAY wrote one request into the bridge folder (requests\<id>.req, atomically)'
    if ($seen.Count) {
        $req = Get-Content $seen[0].FullName
        Check ($req -contains 'what=Playing' -and $req -contains 'game=Games\CoD2 Online\CoD2Online.exe' -and $req -contains 'env=TWOFLY_MAC=1') 'the request carries the game and its Mac environment'
    }
    Check (-not (Test-Path "$gameDir\stub-args.txt")) 'nothing was started on this side (the Windows exe did not run)'
    $d = Dump "$shots\play-downloading.bmp.txt"
    Check ($d -match 'bar\|.+Call of Duty 2 Online is starting  \u00B7  Getting the Apple Silicon runtime \(once\): 75%') "bar while the runtime comes: $d"
    $d = Dump "$shots\play-setup.bmp.txt"
    Check ($d -match 'is starting  \u00B7  Setting up the Apple Silicon runtime \(once\)') "bar while the prefix is made: $d"
    $d = Dump "$shots\play-running.bmp.txt"
    Check ($d -match 'bar\|.+Call of Duty 2 Online is running  \u00B7  Playing  \u00B7  0:') "bar while it runs: $d"
    $d = Dump "$shots\play-exited.bmp.txt"
    Check ($d -notmatch 'bar\|' -and $d -match 'card\|Call of Duty 2 Online\|mac\|v0\.2\.27') "after the game: no bar, the card as before: $d"
    $d = Dump "$shots\play-end.bmp.txt"
    Check ($d -match 'card\|Call of Duty 2 Online\|mac\|v0\.2\.27' -and ($d -split 'card\|').Count -eq 2) "GAMES shows one CoD2 card (mac): $d"
    $log = Get-Content "$data\logs\*.log" -Raw
    Check ($log -match 'Playing: Call of Duty 2 Online #\d+ through GamesMac \(mach9 v0\.8\.1, package 1\.0\.0, run [0-9-]+\)') 'log: PLAY went through GamesMac'
    Check ($log -match 'gamesmac: Call of Duty 2 Online #\d+ \(run [0-9-]+\): running' -and $log -match 'exited, exit code 0') 'log: running, then exited with code 0'

    # HOST and JOIN on the Mac route: the same requests through the bridge (test hooks host:/join: press the buttons' code)
    Ui 'ok' 'host' 14 @{ TWOFLY_TEST_PLAY = 'host:CoD2Online' }
    $seen = @(Get-ChildItem "$bridge\seen-*.req" -ErrorAction SilentlyContinue)
    $req = if ($seen.Count) { Get-Content $seen[0].FullName } else { @() }
    Check ($seen.Count -eq 1 -and $req -contains 'what=Hosting' -and $req -contains 'arg=+map' -and $req -contains 'arg=mp_toujane' -and $req -contains 'env=TWOFLY_MAC=1') "HOST through the bridge: $((($req | Where-Object { $_ -like 'what=*' -or $_ -like 'arg=*' }) -join ' '))"
    Ui 'ok' 'join' 14 @{ TWOFLY_TEST_PLAY = 'join:CoD2Online@192.168.1.20:28960' }
    $seen = @(Get-ChildItem "$bridge\seen-*.req" -ErrorAction SilentlyContinue)
    $req = if ($seen.Count) { Get-Content $seen[0].FullName } else { @() }
    Check ($seen.Count -eq 1 -and $req -contains 'what=Joining' -and ($req -join ' ') -match 'arg=\+connect arg=192\.168\.1\.20:28960|arg=\+connect 192\.168\.1\.20:28960') "JOIN through the bridge: $((($req | Where-Object { $_ -like 'what=*' -or $_ -like 'arg=*' }) -join ' '))"
    Check (-not (Test-Path "$gameDir\stub-args.txt")) 'HOST and JOIN started nothing on this side'

    Ui 'fail' 'fail' 12 @{ TWOFLY_TEST_PLAY = 'CoD2Online' }
    $log = Get-Content "$data\logs\*.log" -Raw
    Check ($log -match 'failed: The Apple Silicon runtime could not be downloaded') 'a failed download is logged with its message'
    $d = Dump "$shots\fail-failed.bmp.txt"
    Check ($d -notmatch 'bar\|') "after a failed start: no bar: $d"
    Check (-not (Test-Path "$gameDir\stub-args.txt")) 'a failed Mac start does not fall back to starting the Windows exe'

    # macOS asked whether "wine" may read OneDrive and the player said no: the hint while it starts, then the reason (not
    # "lost track", also when the helper had already said running)
    Ui 'denied' 'denied' 14 @{ TWOFLY_TEST_PLAY = 'CoD2Online' }
    $d = Dump "$shots\denied-starting.bmp.txt"
    Check ($d -match 'bar\|.+Call of Duty 2 Online is starting  \u00B7  If macOS asks about OneDrive, choose Allow') "bar on the first start from OneDrive: $d"
    $d = Dump "$shots\denied-failed.bmp.txt"
    Check ($d -notmatch 'bar\|' -and $d -match 'status\|Call of Duty 2 Online did not start: macOS does not let "wine" read the game in OneDrive\. Allow "wine" for OneDrive in System Settings > Privacy & Security > Files & Folders' -and $d -notmatch 'lost track') "Don't Allow: the reason on the status line: $d"
    Check (-not (Test-Path "$gameDir\stub-args.txt")) 'Don''t Allow does not fall back to starting the Windows exe'

    # TwoFly closed and opened again while the Mac still runs the game: back in the bar, until it ends
    Ui 'adopt' 'adopt' 14
    $log = Get-Content "$data\logs\*.log" -Raw
    Check ($log -match 'still runs on this Mac \(run adopt-1, running\): back in the bar') 'a game that still runs is back in the bar at the start'
    $d = Dump "$shots\adopt-exited.bmp.txt"
    Check ($d -notmatch 'bar\|') "and leaves the bar when it ends: $d"

    # The Mac app of a game comes while TwoFly is open (macos/gamesmac.sh gets it): the card takes the Mac route by itself
    New-Item -ItemType Directory -Force "$root\later" | Out-Null
    Move-Item "$appDir" "$root\later\Call of Duty 2.app"
    Remove-Item "$top\GamesMac" -Recurse -Force
    $from = (Get-Content "$data\logs\*.log" -Raw).Length
    Ui 'app' 'app' 18
    $log = (Get-Content "$data\logs\*.log" -Raw).Substring($from)
    Check (([regex]::Matches($log, 'start, version')).Count -eq 1 -and ([regex]::Matches($log, 'route: the card of Call of Duty 2 Online starts it through GamesMac')).Count -eq 1) 'no GamesMac folder at the start, then the Mac app comes: the card is on the GamesMac route without a restart'
    $d = Dump "$shots\app-end.bmp.txt"
    Check ($d -match 'card\|Call of Duty 2 Online\|mac\|') "GAMES shows it: $d"
}

Write-Host ''
Write-Host "Work folder: $root"
if ($fails) { Write-Host "$fails FAILED"; exit 1 } else { Write-Host 'ALL PASSED' }
