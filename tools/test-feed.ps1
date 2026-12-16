# Background test of how TwoFly reads GitHub's release feeds (src/releases.cpp, src/atom.cpp) and of Check on a card,
# against tools\test-github.ps1. Starts no game; TwoFly runs with TWOFLY_TESTMODE=1 and its own data folder.
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-feed.ps1 [-Exe dist\TwoFly.exe] [-Port 8462]
# Ends with PASS or FAIL lines and a summary; output in %TEMP%\twofly-feed-test.
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [int]$Port = 8462)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$root = Join-Path $env:TEMP 'twofly-feed-test'
if (Test-Path $root) { Remove-Item $root -Recurse -Force }
$srv = New-Item -ItemType Directory -Force "$root\server"
$data = New-Item -ItemType Directory -Force "$root\data"
$gamesDir = New-Item -ItemType Directory -Force "$root\games\Games\GTA2"
$fails = 0
function Check($ok, $what) {
    if ($ok) { Write-Host "PASS $what" } else { Write-Host "FAIL $what"; $script:fails++ }
}

function Feed([string[]]$tags) {
    $entries = foreach ($t in $tags) {
        $html = "<p>What's new in $t<br>`nNew: <code>--update-only</code> &amp; 2 * 3 stays.</p>`n<ul>`n<li>One</li>`n<li>Two <a class=""commit-link"" href=""https://github.com/x/commit/abc"">abc1234</a></li>`n</ul>"
        $esc = [Security.SecurityElement]::Escape($html)
        "  <entry>`n    <id>tag:github.com,2008:Repository/1/$t</id>`n    <updated>2026-12-13T01:49:12Z</updated>`n    <content type=""html"">$esc</content>`n  </entry>"
    }
    "<?xml version=""1.0"" encoding=""UTF-8""?>`n<feed xmlns=""http://www.w3.org/2005/Atom"">`n$($entries -join "`n")`n</feed>`n"
}
function Api([string[]]$tags, [string[]]$pre) {
    $list = foreach ($t in $tags) {
        @{ tag_name = $t; prerelease = ($pre -contains $t); draft = $false; published_at = '2026-12-01T10:00:00Z'; body = "API notes of $t" }
    }
    ConvertTo-Json @($list) -Depth 3
}
function Save([Parameter(Position = 0)][string]$path, [Parameter(ValueFromPipeline)][string]$text) {  # without a BOM, as GitHub sends it
    process { [IO.File]::WriteAllText($path, $text, (New-Object Text.UTF8Encoding $false)) }
}
function Age($repo) {  # an answer of more than 15 minutes ago, so that TwoFly asks again
    $f = "$data\cache\releases\$repo.txt"
    if (-not (Test-Path $f)) { return }
    $lines = [IO.File]::ReadAllLines($f)
    $parts = $lines[1] -split "`t"; $parts[0] = '1000'; $lines[1] = $parts -join "`t"
    [IO.File]::WriteAllText($f, ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding $false))
}
function Cache($repo) { Get-Content "$data\cache\releases\$repo.txt" -ErrorAction SilentlyContinue }
function Requests() { if (Test-Path "$srv\requests.txt") { Get-Content "$srv\requests.txt" } else { @() } }
function Run([hashtable]$envs, [int]$seconds = 8, [string]$shot = '') {
    $old = @{}
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$data"; TWOFLY_TEST_API = "http://127.0.0.1:$Port"; TWOFLY_NOUPDATE = '1'
              TWOFLY_GAMES_DIR = "$root\games"; TWOFLY_NOWATCH = '1' }
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    if ($shot) { $all['TWOFLY_SCREENSHOT'] = $shot; $all['TWOFLY_SCREENSHOT_SECONDS'] = "$seconds" }
    foreach ($k in $all.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try {
        $p = Start-Process $Exe -PassThru
        if (-not $p.WaitForExit(($seconds + 10) * 1000)) { $p.Kill(); $p.WaitForExit() }
    } finally {
        foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }
}

# The fake GitHub, in its own process.
'ok' | Set-Content "$srv\mode.txt"
$server = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$PSScriptRoot\test-github.ps1",
    '-Folder', "$srv", '-Port', "$Port" -WindowStyle Hidden -PassThru
Start-Sleep 2
try {
    # 1. TwoFly itself, a short list: the feed has them all, 0.5.0 is newer than latest (0.4.9), so a pre-release. No API.
    Feed @('v0.5.0', 'v0.4.9', 'v0.4.8') | Save "$srv\twofly.atom"
    'v0.4.9' | Set-Content "$srv\twofly.latest"
    Api @('v0.5.0', 'v0.4.9', 'v0.4.8') @('v0.5.0') | Save "$srv\twofly.json"
    Run @{ TWOFLY_TAB = 'settings' } 6
    $c = Cache 'twofly'
    Check ($c -and $c[0] -eq 'twofly-releases 3') 'short feed: cache written in format 3'
    Check ($c -and ($c[1] -split "`t")[3] -eq '1') 'short feed: complete without the API'
    Check (($c | Where-Object { $_ -like "0.5.0`t*" }) -match "^0\.5\.0`t[^`t]*`t1`t") 'short feed: 0.5.0 is a pre-release'
    Check (($c | Where-Object { $_ -like "0.4.9`t*" }) -match "^0\.4\.9`t[^`t]*`t0`t") 'short feed: 0.4.9 is not'
    Check ((($c -join "`n") -replace '\\', '') -match '--update-only') 'short feed: notes kept'
    Check (-not ((Requests) -match ' api ')) 'short feed: the API was not asked'

    # 2. A full feed (10) of a game: the API is asked once for the older ones.
    $tags = 20..11 | ForEach-Object { "v0.4.$_" }
    Feed $tags | Save "$srv\gta2-online.atom"
    'v0.4.20' | Set-Content "$srv\gta2-online.latest"
    Api (20..1 | ForEach-Object { "v0.4.$_" }) @() | Save "$srv\gta2-online.json"
    Copy-Item $Exe "$gamesDir\GTA2.exe"
    Remove-Item "$srv\requests.txt" -ErrorAction SilentlyContinue
    Run @{ TWOFLY_TAB = 'games' } 8 "$root\games1.bmp"
    $c = Cache 'gta2-online'
    Check ($c -and ($c | Where-Object { $_ -match '^0\.4\.\d+\t' }).Count -eq 20) 'full feed: 20 releases after the one API read'
    Check ($c -and ($c[1] -split "`t")[3] -eq '1') 'full feed: complete'
    Check (((Requests) -match ' api gta2-online').Count -eq 1) 'full feed: the API asked once'

    # 3. Check on the card: the feed again, the API not.
    Remove-Item "$srv\requests.txt" -ErrorAction SilentlyContinue
    Run @{ TWOFLY_TAB = 'games'; TWOFLY_TEST_CHECKONE = 'gta2' } 10 "$root\checkone.bmp"
    $r = Requests
    Check (($r -match ' feed gta2-online').Count -ge 1) 'Check on a card: the feed is asked'
    Check (-not ($r -match ' api ')) 'Check on a card: the API is not'
    $log = Get-Content "$data\logs\*.log" -ErrorAction SilentlyContinue
    Check (($log -match 'check .*GTA2').Count -ge 1) 'Check on a card: the result is logged'

    # 4. The API's limit does not matter any more for the cards.
    'limit' | Set-Content "$srv\mode.txt"
    Age 'twofly'
    Feed @('v0.5.1', 'v0.5.0', 'v0.4.9', 'v0.4.8') | Save "$srv\twofly.atom"
    'v0.5.1' | Set-Content "$srv\twofly.latest"
    Run @{ TWOFLY_TAB = 'settings' } 6
    Check ((Cache 'twofly') -like "0.5.1`t*") 'API limit: the feed still brings 0.5.1'

    # 5. github.com says too many: TwoFly waits and keeps what it knew.
    'weblimit' | Set-Content "$srv\mode.txt"
    Age 'gta2-online'
    Remove-Item "$srv\requests.txt" -ErrorAction SilentlyContinue
    Run @{ TWOFLY_TAB = 'games' } 8 "$root\weblimit.bmp"
    Check (((Requests) -match ' feed gta2-online 429').Count -ge 1) 'feed limit: the feed was asked and said 429'
    Check ((Cache 'gta2-online') -like "0.4.20`t*") 'feed limit: the last known list stays'
} finally {
    'stop' | Set-Content "$srv\stop.txt"
    Start-Sleep 1
    if (-not $server.HasExited) { $server.Kill() }
}
Write-Host ''
Write-Host "Requests: $srv\requests.txt  Screenshots: $root\*.bmp"
if ($fails) { Write-Host "$fails FAILED"; exit 1 } else { Write-Host 'ALL PASSED' }
