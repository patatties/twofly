# Background test of the private downloads (src/download.cpp) against a small server on this PC with made-up files.
# Starts no game and never takes the focus; TwoFly runs with TWOFLY_TESTMODE=1 and its own data and games folders.
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-download.ps1 [-Exe dist\TwoFly.exe] [-Port 8470] [-Case <part of a name>]
# Ends with PASS or FAIL lines and a summary; output in %TEMP%\twofly-download-test. Needs llvm-mingw for the stand-in
# updater (tools\cod2-test-stub.c). -Big: also a file of 5 GB (writes that much). -Serve <folder>: only the server (list.json, c\<sha256>, code.txt and mode.txt in that
# folder; what was asked goes to requests.txt).
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [int]$Port = 8470, [string]$Case = '', [switch]$Big, [string]$Serve = '')
$ErrorActionPreference = 'Stop'

if ($Serve) {
    # mode.txt, read again for every request, one setting per line: rate=<KB/s per connection>, bad=<sha256>:<times>
    # (that chunk arrives damaged), redirect=1 (every answer sends to another port), busy=1 (503).
    Add-Type -TypeDefinition @"
using System; using System.Collections.Generic; using System.IO; using System.Net; using System.Net.Sockets; using System.Text; using System.Threading;
public static class FakeServer {
    static string dir; static int port; static object gate = new object(); static Dictionary<string,int> bad = new Dictionary<string,int>();
    static void Note(string s) { lock (gate) File.AppendAllText(dir + "\\requests.txt", s + "\r\n"); }
    static string Setting(string key) {
        for (int i = 0; i < 20; i++) try {
            foreach (var l in File.ReadAllLines(dir + "\\mode.txt")) if (l.StartsWith(key + "=")) return l.Substring(key.Length + 1).Trim();
            return "";
        } catch (IOException) { Thread.Sleep(10); }
        return "";
    }
    public static void Run(string folder, int p) {
        dir = folder; port = p;
        new Thread(() => Listen(p + 1, true)) { IsBackground = true }.Start();
        Listen(p, false);
    }
    static void Listen(int p, bool other) {
        var l = new TcpListener(IPAddress.Loopback, p); l.Start(100);
        while (true) { var c = l.AcceptTcpClient(); new Thread(() => { try { Answer(c, other); } catch (Exception) { } finally { c.Close(); } }) { IsBackground = true }.Start(); }
    }
    static void Answer(TcpClient c, bool other) {
        var s = c.GetStream(); s.ReadTimeout = 5000;
        var r = new StreamReader(s, Encoding.ASCII); string first = r.ReadLine(), line, auth = "";
        while (!string.IsNullOrEmpty(line = r.ReadLine())) if (line.StartsWith("Authorization: ")) auth = line.Substring(15);
        string path = first.Split(' ')[1];
        if (other) { Note("OTHER " + path + " auth=" + (auth == "" ? "no" : "YES")); return; }
        string file = dir + path.Replace('/', '\\'), status = "200 OK", more = "";
        byte[] body = new byte[0];
        bool ok = auth == "Bearer " + File.ReadAllText(dir + "\\code.txt").Trim();
        if (Setting("redirect") == "1") { status = "302 Found"; more = "Location: http://127.0.0.1:" + (port + 1) + path + "\r\n"; }
        else if (Setting("busy") == "1") status = "503 Busy";
        else if (!ok || !File.Exists(file)) status = "404 Not Found";
        else body = File.ReadAllBytes(file);
        string name = path.Substring(path.LastIndexOf('/') + 1), damage = "";
        foreach (var b in Setting("bad").Split(',')) {
            var parts = b.Split(':');
            if (parts.Length == 2 && parts[0] == name && body.Length > 0) lock (gate) {
                int n; bad.TryGetValue(name, out n);
                if (n < int.Parse(parts[1])) { bad[name] = n + 1; body[body.Length / 2] ^= 0x55; damage = " damaged"; }
            }
        }
        var head = Encoding.ASCII.GetBytes("HTTP/1.1 " + status + "\r\nContent-Length: " + body.Length + "\r\n" + more + "Connection: close\r\n\r\n");
        s.Write(head, 0, head.Length);
        int sent = 0;
        try {
            while (sent < body.Length) {
                int rate = 0; int.TryParse(Setting("rate"), out rate);
                int n = Math.Min(rate > 0 ? Math.Max(1024, rate * 1024 / 20) : 1 << 20, body.Length - sent);
                s.Write(body, sent, n); sent += n;
                if (rate > 0) Thread.Sleep(50);
            }
            s.Flush(); c.Client.Shutdown(SocketShutdown.Send); s.ReadTimeout = 2000; try { s.ReadByte(); } catch (Exception) { }
            Note(status.Substring(0, 3) + " " + path + damage);
        } catch (Exception) { Note("cut " + path); }
    }
}
"@
    [FakeServer]::Run($Serve, $Port)
    exit
}

$Exe = (Resolve-Path $Exe).Path
$root = Join-Path $env:TEMP 'twofly-download-test'
if (Test-Path $root) { Remove-Item $root -Recurse -Force }
$srv = "$root\server"
New-Item -ItemType Directory -Force "$srv\c", "$root\files" | Out-Null
$code = 'Test-' + [guid]::NewGuid().ToString('N')
$link = "http://127.0.0.1:$Port/#$code"
Set-Content "$srv\code.txt" $code
$MB = 1048576
$fails = 0; $ran = 0
function Check($ok, $what) {
    if ($ok) { Write-Host "  PASS $what" } else { Write-Host "  FAIL $what"; $script:fails++ }
}
$utf8 = New-Object Text.UTF8Encoding $false
$sha = [Security.Cryptography.SHA256]::Create()
function Hex([byte[]]$b, [int]$from = 0, [int]$n = -1) {
    if ($n -lt 0) { $n = $b.Length - $from }
    -join ($sha.ComputeHash($b, $from, $n) | ForEach-Object { $_.ToString('x2') })
}
function FileSha($path) { if (Test-Path $path) { (Get-FileHash $path -Algorithm SHA256).Hash.ToLower() } else { 'missing' } }
function Bytes([int]$size, [int]$seed) { $b = New-Object byte[] $size; (New-Object Random $seed).NextBytes($b); , $b }

# ------------------------------------------------------------ the server's files

function Entry([string]$path, [byte[]]$data) {  # puts the chunks on the server
    $chunks = @()
    for ($at = 0; $at -lt $data.Length; $at += $MB) {
        $n = [Math]::Min($MB, $data.Length - $at)
        $h = Hex $data $at $n
        $part = New-Object byte[] $n; [Array]::Copy($data, $at, $part, 0, $n)
        [IO.File]::WriteAllBytes("$srv\c\$h", $part)
        $chunks += $h
    }
    @{ path = $path; size = $data.Length; sha256 = (Hex $data); chunks = $chunks }
}
function Game([string]$id, [string]$title, [string]$version, $files) {
    $files = @($files)
    @{ id = $id; title = $title; version = $version; published = '2026-01-01T00:00:00Z'; files = $files
       size = [long](($files | ForEach-Object { $_.size } | Measure-Object -Sum).Sum) }
}
function Publish($games) {
    $json = @{ format = 1; chunk = $MB; games = @($games) } | ConvertTo-Json -Depth 8 -Compress
    [IO.File]::WriteAllText("$srv\list.new", $json, $utf8)
    Move-Item "$srv\list.new" "$srv\list.json" -Force
}
function Mode([string[]]$lines) {
    for ($i = 0; $i -lt 100; $i++) { try { return [IO.File]::WriteAllText("$srv\mode.txt", ($lines -join "`r`n")) } catch { Start-Sleep -Milliseconds 20 } }  # the server reads it all the time
    throw 'mode.txt cannot be written'
}
function Requests([string]$like = '*') {
    if (-not (Test-Path "$srv\requests.txt")) { return @() }
    for ($i = 0; $i -lt 20; $i++) { try { return @([IO.File]::ReadAllLines("$srv\requests.txt") | Where-Object { $_ -like $like }) } catch { Start-Sleep -Milliseconds 50 } }
}
function ForgetRequests { Start-Sleep -Milliseconds 300; Remove-Item "$srv\requests.txt" -ErrorAction SilentlyContinue }
$server = $null
function StartServer {
    $script:server = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Serve', "`"$srv`"", '-Port', "$Port" -WindowStyle Hidden -PassThru
    for ($i = 0; $i -lt 100; $i++) {
        try { $t = New-Object Net.Sockets.TcpClient '127.0.0.1', $Port; $t.Close(); return } catch { Start-Sleep -Milliseconds 100 }
    }
    throw 'the server does not start'
}
function StopServer { if ($server -and -not $server.HasExited) { $server.Kill(); $server.WaitForExit() } }

# ------------------------------------------------------------ TwoFly

$apps = @()
function NewCase([string]$name, [bool]$withLink = $true) {
    $script:dir = "$root\cases\$name"; $script:data = "$dir\data"; $script:games = "$dir\games"; $script:to = "$dir\user\TwoFly"
    New-Item -ItemType Directory -Force $data, $games, "$dir\profile" | Out-Null
    if ($withLink) { [IO.File]::WriteAllText("$data\twofly.ini", "[downloads]`r`nlink=$link`r`n", [Text.Encoding]::Unicode) }
    Mode @(); ForgetRequests
}
function StartApp([hashtable]$envs = @{}, [string[]]$arguments = @()) {
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = $data; TWOFLY_GAMES_DIR = $games; TWOFLY_NOUPDATE = '1'; TWOFLY_TAB = 'games'
              TWOFLY_TEST_USERPROFILE = "$dir\user"; TWOFLY_TEST_PROFILE_ROOT = "$dir\profile"; TWOFLY_TEST_LOCALAPPDATA = "$dir\profile"; TWOFLY_TEST_LOBBIES = "$root\lobbies.txt"
              TWOFLY_TEST_API = "http://127.0.0.1:$($Port + 5)"; TWOFLY_TEST_STUBVERSION = '0.2.6' }  # nothing listens there: no GitHub
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    $old = @{}
    foreach ($k in $all.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try { $p = if ($arguments) { Start-Process $Exe -ArgumentList $arguments -PassThru } else { Start-Process $Exe -PassThru } }
    finally { foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) } }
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
function Shot([hashtable]$envs, [int]$seconds, [string]$name) {  # runs TwoFly that long; gives the cards as text
    $bmp = "$dir\$name.bmp"
    $p = StartApp ($envs + @{ TWOFLY_SCREENSHOT = $bmp; TWOFLY_SCREENSHOT_SECONDS = "$seconds" })
    if (-not $p.WaitForExit(($seconds + 15) * 1000)) { $p.Kill(); $p.WaitForExit() }
    if (Test-Path "$bmp.txt") { , @(Get-Content "$bmp.txt" -Encoding UTF8) } else { , @() }  # always a list, also of one line
}
function Leftovers { @(Get-ChildItem $games, "$dir\user" -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -like '*.tmp' }) + @(Get-ChildItem "$data\downloads" -File -ErrorAction SilentlyContinue) }
function HaveChunks { $t = Get-ChildItem "$data\downloads\*.job" -ErrorAction SilentlyContinue | Select-Object -First 1; if ($t) { ([IO.File]::ReadAllText($t.FullName) -split "`n" | Where-Object { $_ -match '^c [0-9a-f]{64} 1$' }).Count } else { 0 } }
function WaitChunks([int]$n, [int]$seconds = 40) { for ($i = 0; $i -lt $seconds * 20; $i++) { try { if ((HaveChunks) -ge $n) { return } } catch { }; Start-Sleep -Milliseconds 50 } }
function Run([string]$name, [scriptblock]$body) {
    if ($Case -and $name -notlike "*$Case*") { return }
    Write-Host "$name"; $script:ran++
    try { & $body } catch { Check $false "error: $_ $($_.ScriptStackTrace -split "`n" | Select-Object -First 1)" }
    foreach ($p in $script:apps) { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
    $script:apps = @()
}

# The stand-in for a game that updates itself (it only writes down how it was started).
$Toolchain = $env:TWOFLY_TOOLCHAIN
if (-not $Toolchain) { foreach ($c in @("$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin')) { if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break } } }
if (-not $Toolchain) { throw 'llvm-mingw not found: pass TWOFLY_TOOLCHAIN' }
& "$Toolchain\i686-w64-mingw32-clang.exe" -O2 -municode -mwindows -static -s "$PSScriptRoot\cod2-test-stub.c" -o "$root\files\stub.exe" -luser32
if ($LASTEXITCODE) { throw 'stub compile failed' }
'' | Set-Content "$root\lobbies.txt"

$rally = Bytes (4 * $MB + 12345) 1
$gta = Bytes (24 * $MB) 2
$gta2 = [byte[]]$gta.Clone()
$new = Bytes (6 * $MB) 3  # version 2: chunks 6 to 8 and 20 to 22 are different
[Array]::Copy($new, 0, $gta2, 5 * $MB, 3 * $MB); [Array]::Copy($new, 3 * $MB, $gta2, 19 * $MB, 3 * $MB)
$stub = [IO.File]::ReadAllBytes("$root\files\stub.exe")
$bin = Bytes (2 * $MB + 777) 4
$bin1 = Bytes 5000 5
$GRally = Game 'death-rally' 'Death Rally' '0.6.2' (Entry 'DeathRally.exe' $rally)
$GGta = Game 'gta2' 'GTA2' '0.4.1' (Entry 'GTA2.exe' $gta)
$GGtaNew = Game 'gta2' 'GTA2' '0.4.2' (Entry 'GTA2.exe' $gta2)
$GCod = Game 'call-of-duty-2' 'Call of Duty 2' '0.2.5' @((Entry 'CoD2 Online/CoD2Online.exe' $stub), (Entry 'CoD2 Online/CoD2Online.bin' $bin), (Entry 'CoD2 Online/CoD2Online.bin.001' $bin1))
$all = @($GRally, $GGta, $GCod)
Mode @(); Publish $all
$allText = ''

StartServer
try {
    Run 'no link' {
        NewCase 'nolink' $false
        $null = Shot @{} 4 'nolink'
        Check ((Requests).Count -eq 0) 'nothing is asked'
        Check ((Log) -notmatch 'download: (the list|a link)') 'nothing in the log about a list'
        Check (-not (Test-Path "$data\twofly.ini") -or (Get-Content "$data\twofly.ini" -Raw) -notmatch 'downloads') 'nothing is saved'
    }
    Run 'link dialog' {
        NewCase 'dialog' $false
        foreach ($t in @(@('hello', 'That is not a download link'), @("http://example.com/#$code", 'That is not a download link'),
                         @("http://127.0.0.1:$Port/#wrong-code-123", 'This link does not work'), @("http://127.0.0.1:$($Port + 5)/#$code", 'No connection'))) {
            $from = (Log).Length
            $p = StartApp @{ TWOFLY_TEST_LINKDIALOG = $t[0] }
            Check (WaitLog "link dialog: $($t[1])" 20 $from) "'$($t[1])'"
            $p.Kill(); $p.WaitForExit()
        }
        Check (-not (Test-Path "$data\twofly.ini") -or (Get-Content "$data\twofly.ini" -Raw) -notmatch 'link=') 'a link that does not work is not saved'
        $p = StartApp @{ TWOFLY_TEST_LINKDIALOG = "Here it is: $link" }
        Check (WaitLog 'link dialog: added') 'the right link (with words around it) is added'
        CloseApp $p
        Check ((Get-Content "$data\twofly.ini" -Raw) -match [regex]::Escape("link=$link")) 'and saved in twofly.ini'
        $cards = Shot @{} 4 'offers'
        Check (@($cards -like 'offer|*').Count -eq 3) 'the next start offers the 3 games'
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'removelink' }
        Check (WaitLog 'the link was removed') 'removed from SETTINGS'
        CloseApp $p
        Check ((Get-Content "$data\twofly.ini" -Raw) -notmatch 'link=') 'and gone from twofly.ini'
    }
    Run 'clean download, then its update, then PLAY' {
        NewCase 'clean'  # no Games folder: only TwoFly and the link
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2' }
        Check (WaitLog 'Call of Duty 2 Online is ready to play') 'ready to play'
        CloseApp $p
        $d = "$to\CoD2 Online"
        Check ((FileSha "$d\CoD2Online.exe") -eq (Hex $stub) -and (FileSha "$d\CoD2Online.bin") -eq (Hex $bin) -and (FileSha "$d\CoD2Online.bin.001") -eq (Hex $bin1)) 'the three files are right, in their sub folder'
        Check ((Leftovers).Count -eq 0) 'no temporary files and no job left'
        Check (-not (Test-Path "$games\Games") -and @(Get-ChildItem "$dir\profile" -Recurse -File).Count -eq 1) 'no Games folder was made, and My Games has only what the update wrote'
        $t = Log
        $order = @('all files checked', 'call-of-duty-2 0.2.5: in place', 'updating: .*CoD2Online.exe', '--update-only --no-ui \(hidden\)', '--update-only exit 0', 'is ready to play, update: ') | ForEach-Object { [regex]::Match($t, $_).Index }
        Write-Host "    order in the log: $($order -join ' < ')"
        Check (($order -notcontains 0) -and (($order | Sort-Object) -join ',') -eq ($order -join ',')) 'order: checked, in place, UPDATE, ready'
        Check ((Get-Content "$d\stub-args.txt" -Raw -Encoding Unicode) -match '--update-only --no-ui') 'only its update switch was used'
        Check ((Get-Content "$dir\profile\CoD2-Online\mod-version.txt" -Raw) -eq '0.2.6') 'the update did its work'
    }
    Run 'where the games go' {
        NewCase 'folder'
        Check (-not (Test-Path "$dir\user")) 'the folder for downloads is not there before'
        $x = Entry 'Start.exe' (Bytes 3000 8)
        Publish @($GRally, $GGta, (Game 'other-game' ' Some: "Game"?  Two. ' '1.0' $x))
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:other-game;get:gta2' }
        Check (WaitLog 'GTA2 Online is ready to play') 'two games downloaded'
        Check ((Test-Path "$to\Some Game Two\Start.exe") -and (Test-Path "$to\GTA2\GTA2.exe")) 'each in a folder with its title, without the characters that Windows forbids'
        $from = (Log).Length; Remove-Item "$to\Some Game Two" -Recurse
        Check (WaitLog 'removed: .*Start\.exe' 15 $from) 'the folder is watched: a game that goes, goes from GAMES'
        CloseApp $p
        $cards = Shot @{} 5 'next'
        Check (@($cards -like 'game|GTA2 Online|*').Count -eq 1 -and @($cards -like 'offer|gta2|*').Count -eq 0) 'the next start has it on GAMES and does not offer it'
        Remove-Item "$data\twofly.ini"; $out = "$dir\scan.txt"
        foreach ($where in @($games, $to, "$dir\user")) {  # TwoFly.exe somewhere else, in that folder, and next to it
            $p = StartApp @{ TWOFLY_TEST_OUT = $out; TWOFLY_GAMES_DIR = $where } @('--mod-test', 'scan'); $p.WaitForExit(30000) | Out-Null
            Check (@((Get-Content $out) -like "card`tGTA2 Online*").Count -eq 1 -and ((Get-Content $out) -match '^  play')) "one card, also without a link, with TwoFly in $(Split-Path $where -Leaf)"
        }
        NewCase 'mac'
        Publish (@($all) + (Game 'call-of-duty-4' 'Call of Duty 4' '0.5.2' @((Entry 'CoD4 MW Online/CoD4 MW 1.7.exe' (Bytes 3000 10)), (Entry 'CoD4 MW Online/CoD4 MW 1.7.dat' (Bytes 5000 11)))))
        $cards = Shot @{ TWOFLY_MAC = '1'; TWOFLY_MAC_OS = '12.6' } 5 'macoffers'
        Check ((@($cards -like 'offer|*') | Sort-Object) -join ',' -eq 'offer|call-of-duty-2,offer|call-of-duty-4') 'on a Mac only the games with a Mac app are offered, whatever the macOS version'
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2'; TWOFLY_MAC = '1' }
        Check (WaitLog 'Call of Duty 2 Online is ready to play') 'on a Mac: finishes'
        CloseApp $p
        Check ((FileSha "$games\Games\CoD2 Online\CoD2Online.exe") -eq (Hex $stub) -and -not (Test-Path "$dir\user")) 'on a Mac it goes to the Games folder, as before'
    }
    Run 'left out on purpose' {
        NewCase 'leftout'; Mode @('rate=1024')
        $x = Entry 'PKR.exe' (Bytes 3000 8)
        Publish (@($all) + (Game 'velvet-table' 'Velvet Table' '0.6.0' (Entry 'Velvet Table.exe' (Bytes 3000 9))) + (Game 'pkr' 'PKR' '1.2.0' $x) + (Game 'poker' 'Poker' '1.0' $x))
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }; WaitChunks 5; $p.Kill(); $p.WaitForExit()
        $job = Get-ChildItem "$data\downloads\gta2-*.job"; $t = [IO.File]::ReadAllText($job.FullName)
        [IO.File]::WriteAllText($job.FullName.Replace('gta2-', 'pkr-'), $t.Replace('gta2', 'pkr'), $utf8); Remove-Item $job.FullName  # as if PKR was under way
        ForgetRequests
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:pkr;get:velvet-table' } 6 'leftout'
        Check (@($cards -like 'offer|*').Count -eq 3 -and ($cards -join '') -notmatch 'pkr|poker|velvet') 'PKR and Velvet Table on the list are not offered'
        Check ((Log) -match 'pkr: the unfinished download is dropped' -and @(Get-ChildItem "$data\downloads" -File).Count -eq 0 -and @(Requests '*/c/*').Count -eq 0) 'an unfinished download of it is dropped'
        Check (Test-Path "$to\GTA2\GTA2.exe.twofly.tmp") 'nothing on the disk is deleted'
        NewCase 'macwaits'; Publish $all; Mode @('rate=200')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2'; TWOFLY_MAC = '1' }; WaitChunks 1; $p.Kill(); $p.WaitForExit()
        $job = Get-ChildItem "$data\downloads\call-of-duty-2-*.job"; $t = [IO.File]::ReadAllText($job.FullName)
        [IO.File]::WriteAllText($job.FullName.Replace('call-of-duty-2-', 'gta2-'), $t.Replace('call-of-duty-2', 'gta2').Replace('CoD2', 'GTA2'), $utf8); Remove-Item $job.FullName
        $cards = Shot @{ TWOFLY_MAC = '1' } 5 'macwaits'
        Check ((Log) -match 'gta2: the unfinished download waits, there is no Mac app of it' -and ($cards -join '') -notmatch 'gta2' -and (Test-Path "$data\downloads\gta2-*.job")) 'on a Mac an unfinished download of another game waits, unseen'
        Publish $all
    }
    Run 'the card while it updates' {
        NewCase 'updating'
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2'; TWOFLY_TEST_STUBSLEEP = '15000' } 9 'updating'
        $cards | ForEach-Object { Write-Host "    $_" }
        Check (@($cards -match '^game\|Call of Duty 2 Online\|Updating\.\.\..*\|wait$').Count -eq 1) "says Updating, PLAY is not ready yet"
        Get-Process | Where-Object { $_.Path -like "$root\*CoD2Online.exe" } | ForEach-Object { $_.WaitForExit(15000) } | Out-Null
        $cards = Shot @{} 5 'after'
        Check ((Log) -match 'unfinished: call-of-duty-2 0.2.5, .*in place' -and (Log) -match 'is ready to play') 'TwoFly closed in the middle: the next start does the update'
        Check (@($cards -match '^game\|Call of Duty 2 Online\|.*\|play').Count -eq 1) 'and then PLAY'
    }
    Run 'the update does not work' {
        NewCase 'updatefails'
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2'; TWOFLY_TEST_STUBEXIT = '1' } 9 'updatefails'
        $cards | ForEach-Object { Write-Host "    $_" }
        Check (@($cards -match '^game\|Call of Duty 2 Online\|Not updated yet: press UPDATE\|play\+update$').Count -eq 1) 'PLAY and UPDATE, no error in the way'
        Check ((Log) -match 'is ready to play, update failed: ') 'the log says why'
    }
    Run 'wrong code' {
        NewCase 'wrongcode'
        [IO.File]::WriteAllText("$data\twofly.ini", "[downloads]`r`nlink=http://127.0.0.1:$Port/#another-code-99`r`n", [Text.Encoding]::Unicode)
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:death-rally' } 5 'wrongcode'
        Check (@($cards -like 'offer|*').Count -eq 0 -and (Log) -match 'the link does not work') 'nothing is offered, the log says that the link does not work'
        Check (@(Requests '404 /list.json').Count -ge 1 -and @(Requests '*/c/*').Count -eq 0) 'the server said 404, no chunk was asked'
    }
    Run 'killed halfway, then again' {
        NewCase 'killed'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 9
        $p.Kill(); $p.WaitForExit()
        $have = HaveChunks
        Check (-not (Test-Path "$to\GTA2\GTA2.exe")) 'half a game has no exe'
        Check (@(Shot @{ TWOFLY_TEST_LINK = "http://127.0.0.1:$($Port + 5)/#$code" } 3 'half' | Where-Object { $_ -like 'game|*' }).Count -eq 0) 'and is not a game on GAMES'
        ForgetRequests; Mode @()
        $p = StartApp
        Check (WaitLog 'GTA2 Online is ready to play') 'the next start goes on by itself and finishes'
        CloseApp $p
        $second = @(Requests '200 /c/*').Count
        Write-Host "    24 chunks: $have checked before the kill, $second fetched after it, $($have + $second - 24) of them for the second time"
        Check ($have -ge 9 -and $second -eq 24 - $have) 'only what was not checked yet is fetched again'
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
        Check ((Leftovers).Count -eq 0) 'nothing left behind'
    }
    Run 'a chunk arrives damaged' {
        NewCase 'damaged'
        Mode @("bad=$($GGta.files[0].chunks[3]):2")
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        Check (WaitLog 'GTA2 Online is ready to play') 'finishes'
        CloseApp $p
        Check (@(Requests "200 /c/$($GGta.files[0].chunks[3]) damaged").Count -eq 2 -and @(Requests '200 /c/*').Count -eq 26) 'the bad chunk came 3 times, the others once'
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
        NewCase 'damagedalways'
        Mode @("bad=$($GRally.files[0].chunks[1]):99")
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:death-rally' }
        Check (WaitLog 'stopped: The files on the server are damaged' 60) 'always damaged: it stops with a clear message'
        Check (-not (Test-Path "$to\Death Rally\DeathRally.exe")) 'and there is no exe'
        CloseApp $p
    }
    Run 'the file on disk changes' {
        NewCase 'diskdamage'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 9
        $p.Kill(); $p.WaitForExit()
        $s = [IO.File]::Open("$to\GTA2\GTA2.exe.twofly.tmp", 'Open', 'ReadWrite'); $s.Position = 100; $s.WriteByte(1); $s.WriteByte(2); $s.WriteByte(3); $s.Close()
        ForgetRequests; Mode @()
        $p = StartApp
        Check (WaitLog 'GTA2 Online is ready to play') 'finishes'
        CloseApp $p
        Check ((Log) -match 'chunk 1 of file 1 is not right on disk' -and @(Requests "200 /c/$($GGta.files[0].chunks[0])").Count -eq 1) 'the changed chunk was found and fetched again'
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
    }
    Run 'the server is away for a while' {
        NewCase 'away'
        Mode @('rate=1024')
        $bmp = "$dir\away.bmp"
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2'; TWOFLY_SCREENSHOT = $bmp; TWOFLY_SCREENSHOT_SECONDS = '9' }
        WaitChunks 5
        StopServer
        $p.WaitForExit(20000) | Out-Null
        $cards = @(Get-Content "$bmp.txt" -Encoding UTF8)
        $cards | ForEach-Object { Write-Host "    $_" }
        Check (@($cards -match '^offer\|gta2\|.*No connection: goes on by itself').Count -eq 1) 'the card says so'
        $p = StartApp
        Start-Sleep 4
        Mode @(); StartServer
        Check (WaitLog 'the connection is back') 'it goes on by itself when the server is back'
        Check (WaitLog 'GTA2 Online is ready to play') 'and finishes'
        CloseApp $p
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
        NewCase 'busy'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 5
        Mode @('busy=1'); Check (WaitLog 'the server is busy') 'a server that says 503 is tried again'
        Mode @(); Check (WaitLog 'GTA2 Online is ready to play') 'and it finishes'
        CloseApp $p
    }
    Run 'the list changes halfway' {
        NewCase 'listchange1'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 9
        Publish @($GRally, $GGtaNew, $GCod); Mode @()  # the old chunks are still there
        Check (WaitLog 'GTA2 Online is ready to play') 'old chunks still there: finishes'
        CloseApp $p
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'with the version it began with'

        Publish $all; NewCase 'listchange2'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 7
        Publish @($GRally, $GGtaNew, $GCod)
        foreach ($c in $GGta.files[0].chunks) { if ($GGtaNew.files[0].chunks -notcontains $c) { Move-Item "$srv\c\$c" "$root\files\$c" } }
        $gone = $GGta.files[0].chunks | Where-Object { $GGtaNew.files[0].chunks -notcontains $_ }
        $p.Kill(); $p.WaitForExit(); $had = HaveChunks; ForgetRequests; Mode @()
        $p = StartApp
        Check (WaitLog 'the list has another version now \(0\.4\.1 -> 0\.4\.2\)') 'old chunks gone: goes on with the new version'
        Check (WaitLog 'GTA2 Online is ready to play') 'finishes'
        CloseApp $p
        $kept = [int][regex]::Match((Log), '(\d+) chunk\(s\) are the same').Groups[1].Value
        $again = @(Requests '200 /c/*').Count
        Write-Host "    had $had chunks, $kept are the same in the new version, $again fetched"
        Check ($kept -ge 4 -and $again -eq 24 - $kept) 'equal chunks are used again'
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta2)) 'SHA-256 of the new version, nothing mixed'

        foreach ($c in $gone) { Move-Item "$root\files\$c" "$srv\c\$c" -Force }
        Publish $all; NewCase 'listchange3'
        Mode @('rate=512')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 2
        Publish @($GRally, $GGtaNew, $GCod)
        foreach ($c in $gone) { Move-Item "$srv\c\$c" "$root\files\$c" }  # taken away while TwoFly runs: a 404 in the middle
        Mode @()
        Check (WaitLog 'the list has another version now') 'a 404 in the middle: asks for the list again and goes on with the new version'
        Check (WaitLog 'GTA2 Online is ready to play') 'finishes'
        CloseApp $p
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta2)) 'SHA-256 of the new version, nothing mixed'
        foreach ($c in $gone) { Move-Item "$root\files\$c" "$srv\c\$c" -Force }
        Publish $all
    }
    Run 'bad entries in the list' {
        NewCase 'malicious'
        $f = Entry 'x' (Bytes 2000 9)
        $i = 0
        $evil = foreach ($path in @('../evil.exe', '..\evil.exe', 'a/../../evil.exe', 'C:/evil.exe', 'C:evil.exe', '/evil.exe', '//pc/share/evil.exe', '\evil.exe',
                                    'CON.exe', 'sub/nul.exe', 'com1.exe', 'evil.exe:stream.exe', 'evil.exe.', 'evil.exe ', './evil.exe', 'a//evil.exe', "ev`til.exe", 'a/b/c/evil.exe', 'TwoFly.exe', 'evil.old.exe', 'evil?.exe', '')) {
            $i++; $x = $f.Clone(); $x.path = $path; Game "evil-$i" "Evil $i" '1.0' $x
        }
        $n = $evil.Count
        $x = $f.Clone(); $x.path = 'size.exe'; $g = Game 'bad-size' 'S' '1.0' $x; $g.size = 1; $evil += $g
        $x = $f.Clone(); $x.path = 'neg.exe'; $x.size = -5; $evil += Game 'bad-neg' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'huge.exe'; $x.size = 9e18; $evil += Game 'bad-huge' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'hash.exe'; $x.sha256 = 'zz'; $evil += Game 'bad-hash' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'chunk.exe'; $x.chunks = @('../../list.json'); $evil += Game 'bad-chunk' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'more.exe'; $x.chunks = @($f.chunks[0], $f.chunks[0]); $evil += Game 'bad-count' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'data.bin'; $evil += Game 'no-exe' 'S' '1.0' $x
        $x = $f.Clone(); $x.path = 'twice.exe'; $y = $f.Clone(); $y.path = 'TWICE.exe'; $evil += Game 'twice' 'S' '1.0' @($x, $y)
        $x = $f.Clone(); $x.path = 'id.exe'; $evil += Game '../id' 'S' '1.0' $x
        Publish (@($evil) + $GRally)
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:evil-1' } 5 'malicious'
        $offers = @($cards -like 'offer|*')
        Check ($offers.Count -eq 1 -and $offers[0] -like 'offer|death-rally|*') "$($evil.Count) bad entries left out, the good one is offered"
        Check (@([regex]::Matches((Log), 'left out ')).Count -eq $evil.Count) 'each one is in the log'
        Check (@(Get-ChildItem $dir -Recurse -File | Where-Object { $_.Name -like '*evil*' }).Count -eq 0) 'nothing was written'
        Publish 'nonsense'; [IO.File]::WriteAllText("$srv\list.json", '{"format":1,"chunk":')
        $cards = Shot @{} 4 'garbage'
        Check ((Log) -match 'the list cannot be used' -and @($cards -like 'offer|*').Count -eq 0) 'a list that is no JSON is refused'
        [IO.File]::WriteAllText("$srv\list.json", ('[' * 100000))
        $cards = Shot @{} 4 'deep'
        Check (@([regex]::Matches((Log), 'the list cannot be used')).Count -ge 2) 'and one that is nested without end'
        $s = [IO.File]::Create("$srv\list.json"); $s.SetLength(9 * $MB); $s.Close()
        $null = Shot @{} 4 'toobig'
        Check (@([regex]::Matches((Log), 'the list cannot be used')).Count -ge 3) 'and one of 9 MB'
        Publish $all
    }
    Run 'the disk' {
        NewCase 'space'
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2'; TWOFLY_TEST_FREE = "$(50 * $MB)" } 6 'space'
        $cards | ForEach-Object { Write-Host "    $_" }
        Check (@($cards -match '^offer\|gta2\|.*Not enough free space: 124 MB needed, 50 MB free').Count -eq 1) 'too little free space: a clear message'
        Check (@(Requests '*/c/*').Count -eq 0 -and @(Get-ChildItem $games, "$dir\user" -Recurse -File).Count -eq 0) 'before anything is downloaded'
        NewCase 'fat32'
        $size = 5 * 1024 * $MB
        $big = @{ path = 'Big Game.exe'; size = $size; sha256 = ('ab' * 32); chunks = @(@('cd' * 32) * 5120) }
        Publish @((Game 'big-game' 'Big Game' '1.0' $big))
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:big-game'; TWOFLY_TEST_FAT32 = '1' } 6 'fat32'
        $cards | ForEach-Object { Write-Host "    $_" }
        Check (@($cards -match '^offer\|big-game\|Big Game\|5\.0 GB.*FAT32, which cannot hold files over 4 GB').Count -eq 1) 'a file over 4 GB on FAT32: a clear message'
        Publish $all
    }
    Run 'what is there stays' {
        NewCase 'installed'
        New-Item -ItemType Directory "$games\Games\Old" | Out-Null
        $mine = Bytes 30000 7
        [IO.File]::WriteAllBytes("$games\Games\Old\GTA2 mine.exe", $mine)
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' } 5 'installed'
        Check (@($cards -like 'game|GTA2 Online|*').Count -eq 1 -and @($cards -like 'offer|gta2|*').Count -eq 0 -and @($cards -like 'offer|*').Count -eq 2) 'a game that is there is not offered, whatever its version or name'
        Check ((FileSha "$games\Games\Old\GTA2 mine.exe") -eq (Hex $mine) -and @(Requests '*/c/*').Count -eq 0) 'and not touched'
        NewCase 'intheway'
        New-Item -ItemType Directory "$to\CoD2 Online" | Out-Null
        [IO.File]::WriteAllBytes("$to\CoD2 Online\CoD2Online.bin", $mine)
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2' } 6 'intheway'
        Check (@($cards -match 'CoD2Online\.bin is there already, and it is another file').Count -eq 1) 'another file with that name: a clear message'
        Check ((FileSha "$to\CoD2 Online\CoD2Online.bin") -eq (Hex $mine)) 'and it is not overwritten'
        NewCase 'appears'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 5
        [IO.File]::WriteAllBytes("$to\GTA2\GTA2.exe", $mine); Mode @()
        Check (WaitLog 'stopped: GTA2.exe is there already') 'an exe that appears during the download: it stops'
        CloseApp $p
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $mine)) 'and does not overwrite it'
        NewCase 'halfcopied'
        New-Item -ItemType Directory "$to\CoD2 Online" | Out-Null
        [IO.File]::WriteAllBytes("$to\CoD2 Online\CoD2Online.bin", $bin)
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2' }
        Check (WaitLog 'Call of Duty 2 Online is ready to play') 'the same file is there already: finishes'
        CloseApp $p
        Check (@(Requests '200 /c/*').Count -eq 2) 'without fetching it'
    }
    Run 'pause, resume, cancel, queue' {
        NewCase 'pause'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2;pause:gta2@20;resume:gta2' }
        Check (WaitLog 'gta2: paused') 'pause'
        Mode @(); Check (WaitLog 'GTA2 Online is ready to play') 'resume, and it finishes'
        CloseApp $p
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
        NewCase 'staypaused'
        Mode @('rate=1024')
        $cards = Shot @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2;pause:gta2@20' } 9 'paused'
        Check (@($cards -match '^offer\|gta2\|.*Paused at \d+%').Count -eq 1) 'the card says Paused'
        ForgetRequests
        $cards = Shot @{} 5 'stillpaused'
        Check (@($cards -match '^offer\|gta2\|.*Paused at \d+%').Count -eq 1 -and @(Requests '*/c/*').Count -eq 0) 'the next start leaves it paused'
        NewCase 'cancel'
        Mode @('rate=512')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2;cancel:call-of-duty-2@10' }
        Check (WaitLog 'cancelled, its files are deleted') 'cancel'
        CloseApp $p
        Check ((Leftovers).Count -eq 0 -and -not (Test-Path "$to\CoD2 Online")) 'its files and its sub folder are gone'
        NewCase 'queue'
        Mode @('rate=1024')
        $bmp = "$dir\queue.bmp"
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2;get:death-rally'; TWOFLY_SCREENSHOT = $bmp; TWOFLY_SCREENSHOT_SECONDS = '4' }
        $p.WaitForExit(20000) | Out-Null
        Check (@((Get-Content "$bmp.txt" -Encoding UTF8) -match '^offer\|death-rally\|.*Waiting for GTA2 Online').Count -eq 1) 'the second one waits for the first'
        Mode @(); $p = StartApp
        Check (WaitLog 'Death Rally is ready to play') 'after a restart both finish'
        CloseApp $p
        Check ((Log).IndexOf('gta2 0.4.1: in place') -lt (Log).IndexOf('death-rally 0.6.2: in place') -and (Leftovers).Count -eq 0) 'in the order they were asked'
    }
    if ($Big) {
        Run 'a file of 5 GB' {
            NewCase 'big'
            $c32 = 32 * $MB  # 160 chunks out of two that alternate, and a short one: a piece on the wrong spot is noticed
            $a = Bytes $c32 11; $b = Bytes $c32 12; $c = Bytes 4321 13
            $ha = Hex $a; $hb = Hex $b; $hc = Hex $c
            [IO.File]::WriteAllBytes("$srv\c\$ha", $a); [IO.File]::WriteAllBytes("$srv\c\$hb", $b); [IO.File]::WriteAllBytes("$srv\c\$hc", $c)
            $s = [Security.Cryptography.SHA256]::Create()
            for ($i = 0; $i -lt 80; $i++) { [void]$s.TransformBlock($a, 0, $c32, $null, 0); [void]$s.TransformBlock($b, 0, $c32, $null, 0) }
            [void]$s.TransformFinalBlock($c, 0, $c.Length)
            $size = [long]160 * $c32 + $c.Length
            $file = @{ path = 'FlatOut 2 Online.exe'; size = $size; sha256 = (-join ($s.Hash | ForEach-Object { $_.ToString('x2') })); chunks = @(@($ha, $hb) * 80) + $hc }
            $json = @{ format = 1; chunk = $c32; games = @((Game 'flatout-2' 'FlatOut 2' '0.1.2' $file)) } | ConvertTo-Json -Depth 8 -Compress
            [IO.File]::WriteAllText("$srv\list.json", $json, $utf8)
            $watch = [Diagnostics.Stopwatch]::StartNew(); $peak = 0
            $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:flatout-2' }
            while ($watch.Elapsed.TotalSeconds -lt 400 -and (Log) -notmatch 'is ready to play|stopped:') { $p.Refresh(); $peak = [Math]::Max($peak, $p.PeakWorkingSet64); Start-Sleep -Milliseconds 500 }
            Write-Host "    $([int]$watch.Elapsed.TotalSeconds) s, at most $([int]($peak / $MB)) MB of memory"
            Check ((Log) -match 'is ready to play') 'finishes'
            CloseApp $p
            $got = Get-Item "$to\FlatOut 2\FlatOut 2 Online.exe"
            Check ($got.Length -eq $size -and (FileSha $got.FullName) -eq $file.sha256) "$size bytes, SHA-256 right"
            Check ($peak -lt 150 * $MB) 'never more than a few chunks in memory'
            Remove-Item $got.FullName
            Publish $all
        }
    }
    Run 'two windows' {
        NewCase 'twowindows'
        Mode @('rate=1024')
        $p = StartApp @{ TWOFLY_TEST_DOWNLOAD = 'get:gta2' }
        WaitChunks 2
        $q = StartApp
        Check (WaitLog 'another TwoFly window does the downloads') 'the second one leaves it to the first'
        $p.Kill(); $p.WaitForExit(); Mode @()
        Check (WaitLog 'GTA2 Online is ready to play') 'and takes over when the first is gone'
        CloseApp $q
        Check ((FileSha "$to\GTA2\GTA2.exe") -eq (Hex $gta)) 'SHA-256 right'
    }
    Run 'the code goes nowhere else' {
        NewCase 'redirect'
        Mode @('redirect=1')
        $null = Shot @{} 5 'redirect'
        Check (@(Requests '302 /list.json').Count -ge 1 -and @(Requests 'OTHER*').Count -eq 0) 'a redirect to another address is not followed'
    }
    Run 'logs and feedback' {
        # every file that TwoFly wrote in all cases above, but for the ini that holds the link
        $files = @(Get-ChildItem "$root\cases" -Recurse -File | Where-Object { $_.Name -ne 'twofly.ini' -and $_.Length -lt 20MB })
        $found = foreach ($f in $files) {
            $b = [IO.File]::ReadAllBytes($f.FullName)
            foreach ($t in @([Text.Encoding]::ASCII.GetString($b), [Text.Encoding]::Unicode.GetString($b))) { if ($t.Contains($code) -or $t.Contains("127.0.0.1:$Port")) { $f.FullName } }
        }
        Write-Host "    $($files.Count) files searched, $(@($files -like '*.log').Count) of them logs"
        Check ($files.Count -gt 0 -and -not $found) "the link and its code are in none of them $found"
        NewCase 'feedback'
        New-Item -ItemType Directory -Force "$data\logs" | Out-Null
        Set-Content "$data\logs\other.log" "a game wrote $link here, and $code" -Encoding ascii
        $p = StartApp @{ TWOFLY_FEEDBACK_DRYRUN = '1' } @('--feedback-dryrun')
        $p.WaitForExit(20000) | Out-Null
        $sent = [IO.File]::ReadAllText("$data\feedback-dryrun.txt", [Text.Encoding]::ASCII)
        Check ($sent.Contains('other.log') -and $sent.Contains('a game wrote http://***/#*** here, and ***')) 'feedback: also a log of something else is cleaned'
        Check (-not $sent.Contains($code) -and -not $sent.Contains("127.0.0.1:$Port") -and -not $sent.Contains('twofly.ini')) 'feedback: no link, no code, no twofly.ini'
    }
} finally {
    foreach ($p in $apps) { if (-not $p.HasExited) { $p.Kill() } }
    StopServer
}
Write-Host ''
Write-Host "Output: $root"
if ($fails) { Write-Host "$fails FAILED"; exit 1 } elseif (-not $ran) { Write-Host 'no such case'; exit 1 } else { Write-Host 'ALL PASSED' }
