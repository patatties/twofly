# Background test of the red trash can on GAMES (src/deletegame.cpp): the question, and that exactly the files of that game go.
# Small made-up files; starts no game and never takes the focus; TwoFly runs with TWOFLY_TESTMODE=1 and its own data, profile
# and games folders. After every delete the whole tree (names, sizes, SHA-256) is compared with the one before it.
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-delete.ps1 [-Exe dist\TwoFly.exe] [-Port 8490] [-Case <part of a name>]
# [-Shots <folder>] (screenshots as png). Ends with PASS or FAIL lines and a summary; output in %TEMP%\twofly-delete-test, which
# must not be in a synced folder. What goes to the real Recycle Bin is compared there and then taken out of it again.
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [int]$Port = 8490, [string]$Case = '', [string]$Shots = '')
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
$root = Join-Path $env:TEMP 'twofly-delete-test'
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Collections.Generic; using System.IO; using System.Runtime.InteropServices; using System.Security.Cryptography; using System.Text;
public static class T {
    public static string[] Tree(string root) {  // one line per file and folder; links are listed, not followed
        var o = new List<string>(); if (Directory.Exists(root)) Walk(root, "", o); o.Sort(StringComparer.OrdinalIgnoreCase); return o.ToArray();
    }
    static void Walk(string dir, string rel, List<string> o) {
        foreach (var e in new DirectoryInfo(dir).GetFileSystemInfos()) {
            string r = rel + e.Name; bool d = (e.Attributes & FileAttributes.Directory) != 0;
            if ((e.Attributes & FileAttributes.ReparsePoint) != 0) o.Add(r + "|link");
            else if (d) { o.Add(r + "|dir"); Walk(e.FullName, r + "\\", o); }
            else o.Add(r + "|" + ((FileInfo)e).Length + "|" + Sha(e.FullName) + ((e.Attributes & FileAttributes.ReadOnly) != 0 ? "|r" : ""));
        }
    }
    static string Sha(string path) {
        if (new FileInfo(path).Length > (64 << 20)) return "big";
        using (var s = SHA256.Create()) using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            return BitConverter.ToString(s.ComputeHash(f)).Replace("-", "");
    }
    public delegate bool Enum(IntPtr h, IntPtr p);
    [DllImport("user32")] static extern bool EnumWindows(Enum f, IntPtr p);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    public static IntPtr Window(int pid, string cls) {
        IntPtr found = IntPtr.Zero; var s = new StringBuilder(64);
        EnumWindows((h, p) => { uint id; GetWindowThreadProcessId(h, out id); if (id == pid && GetClassName(h, s, 64) > 0 && s.ToString() == cls) found = h; return found == IntPtr.Zero; }, IntPtr.Zero);
        return found;
    }
    public static string Button(IntPtr dialog, int id) { var s = new StringBuilder(64); GetWindowText(GetDlgItem(dialog, id), s, 64); return s.ToString(); }
    public static void Key(IntPtr dialog, int id, int vk) { PostMessage(GetDlgItem(dialog, id), 0x100, (IntPtr)vk, IntPtr.Zero); }  // WM_KEYDOWN
    public static void Click(IntPtr h, int x, int y) { PostMessage(h, 0x201, (IntPtr)1, (IntPtr)((y << 16) | x)); PostMessage(h, 0x202, IntPtr.Zero, (IntPtr)((y << 16) | x)); }
}
'@
Add-Type -AssemblyName System.Drawing, Microsoft.VisualBasic
function ClearRoot {
    if (-not (Test-Path $root)) { return }
    Get-ChildItem $root -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { cmd /c rmdir "$($_.FullName)" 2>$null }
    Get-ChildItem $root -Recurse -Force -File | Where-Object IsReadOnly | ForEach-Object { $_.IsReadOnly = $false }
    Remove-Item $root -Recurse -Force
}
ClearRoot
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
function Bytes([int]$size, [int]$seed) { $b = New-Object byte[] $size; (New-Object Random $seed).NextBytes($b); , $b }

# ------------------------------------------------------------ TwoFly

$apps = @()
function NewCase([string]$name) {
    $script:dir = "$root\cases\$name"; $script:data = "$dir\data"; $script:tree = "$dir\tree"; $script:app = "$tree\app"; $script:beside = "$tree\app\Games"
    $script:user = "$tree\user\TwoFly"; $script:out = "$tree\outside"
    New-Item -ItemType Directory -Force $data, $beside, "$tree\profile\CoD2-Online", $user, $out | Out-Null
    [IO.File]::WriteAllBytes("$tree\profile\CoD2-Online\save.dat", (Bytes 500 99)); [IO.File]::WriteAllBytes("$out\photo.jpg", (Bytes 700 98))
}
function StartApp([hashtable]$envs = @{}) {
    $all = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = $data; TWOFLY_GAMES_DIR = $app; TWOFLY_NOUPDATE = '1'; TWOFLY_TAB = 'games'; TWOFLY_TEST_ANSWER = 'yes'
              TWOFLY_TEST_USERPROFILE = "$tree\user"; TWOFLY_TEST_PROFILE_ROOT = "$tree\profile"; TWOFLY_TEST_LOCALAPPDATA = "$dir\local"; TWOFLY_TEST_LOBBIES = "$root\lobbies.txt"
              TWOFLY_TEST_API = "http://127.0.0.1:$($Port + 5)"; TWOFLY_TEST_DELETE = 'wait@0' }
    foreach ($k in $envs.Keys) { $all[$k] = $envs[$k] }
    $was = @{}
    foreach ($k in $all.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $all[$k]) }
    try { $p = Start-Process $Exe -PassThru } finally { foreach ($k in $all.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) } }
    $script:apps += $p
    $p
}
function Log { $f = "$data\logs\twofly.log"; if (Test-Path $f) { $s = New-Object IO.FileStream $f, 'Open', 'Read', 'ReadWrite'; $r = New-Object IO.StreamReader $s; $t = $r.ReadToEnd(); $r.Close(); $t } else { '' } }
function WaitLog([string]$pattern, [int]$seconds = 30, [int]$from = 0) {
    for ($i = 0; $i -lt $seconds * 10; $i++) { $t = Log; if ($t.Length -gt $from -and $t.Substring($from) -match $pattern) { return $true }; Start-Sleep -Milliseconds 100 }
    $false
}
function CloseApp($p) {
    if ($p.HasExited) { return }
    $p.Refresh(); $w = [T]::Window($p.Id, 'TwoFlyV2'); [void][T]::PostMessage($w, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not $p.WaitForExit(8000)) { $p.Kill(); $p.WaitForExit() }
}
function Kill($p) { if (-not $p.HasExited) { $p.Kill() }; $p.WaitForExit() }
$over = 'delete: .* (is deleted|is not deleted|is not completely deleted yet)\.|delete: Nothing is deleted'
function Press([string]$steps, [hashtable]$envs = @{}, [string]$until = $over, [int]$seconds = 40) {  # presses the trash can; gives the log of that
    $from = (Log).Length
    $p = StartApp ($envs + @{ TWOFLY_TEST_DELETE = $steps })
    $ok = WaitLog $until $seconds $from
    Start-Sleep -Milliseconds 900
    CloseApp $p
    if (-not $ok) { Write-Host "    (did not see: $until)" }
    (Log).Substring($from)
}
function SavePng([string]$bmp, [string]$name) {
    New-Item -ItemType Directory -Force $Shots | Out-Null
    $i = [Drawing.Image]::FromFile($bmp); $i.Save("$((Resolve-Path $Shots).Path)\$name.png", [Drawing.Imaging.ImageFormat]::Png); $i.Dispose()
}
function Shot([string]$name, [int]$seconds, [hashtable]$envs = @{}) {  # runs TwoFly that long; gives the cards as text
    $bmp = "$dir\$name.bmp"
    $p = StartApp ($envs + @{ TWOFLY_SCREENSHOT = $bmp; TWOFLY_SCREENSHOT_SECONDS = "$seconds" })
    if (-not $p.WaitForExit(($seconds + 15) * 1000)) { Kill $p }
    if ($Shots -and (Test-Path $bmp)) { if (Test-Path "$bmp.dialog.bmp") { SavePng "$bmp.dialog.bmp" $name } else { SavePng $bmp $name } }
    if (Test-Path "$bmp.txt") { , @(Get-Content "$bmp.txt" -Encoding UTF8) } else { , @() }
}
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

$cod2 = [ordered]@{ 'CoD2 Online\CoD2Online.exe' = $stub; 'CoD2 Online\CoD2Online.bin' = (Bytes (3 * $MB + 17) 1); 'CoD2 Online\CoD2Online.bin.001' = (Bytes 70000 2); 'CoD2 Online\docs\manual.txt' = (Bytes 300 3) }
$cod4 = [ordered]@{ 'CoD4 MW Online\CoD4 MW 1.7.exe' = (Bytes 30000 50); 'CoD4 MW Online\CoD4 MW 1.7.dat' = (Bytes ($MB + 9) 51) }
$rally = [ordered]@{ 'DeathRally.exe' = (Bytes 90000 5); 'DeathRally.bin' = (Bytes ($MB + 5) 6); 'DeathRally.bin.001' = (Bytes 5000 7); 'DeathRally.dat' = (Bytes 6000 8) }
$rallyLeft = [ordered]@{ 'DeathRally.exe.old' = (Bytes 80 20); 'DeathRally.exe.new' = (Bytes 81 21); 'DeathRally.bin.001.twofly.tmp' = (Bytes 82 22); 'DeathRally.exe.4120.dronline-old' = (Bytes 83 23) }
$fifa = [ordered]@{ 'FIFA98.exe' = (Bytes 70000 30); 'FIFA98.bin' = (Bytes 7000 31); 'FIFA98.exe.old' = (Bytes 90 32) }
$thing = [ordered]@{ 'Some Thing\Thing.exe' = (Bytes 40000 9); 'Some Thing\data\level 1.pak' = (Bytes 50000 10); 'Some Thing\data\empty.txt' = (New-Object byte[] 0) }
$foreign = [ordered]@{ 'notes.txt' = (Bytes 100 11); 'Photos\holiday.jpg' = (Bytes 200 12); 'DeathRally.txt' = (Bytes 101 13); 'DeathRally.bin.bak' = (Bytes 102 14); 'DeathRally2.bin' = (Bytes 103 15); 'DeathRally.bin.abc' = (Bytes 104 16) }
function Put([string]$where, $files) { foreach ($rel in $files.Keys) { $f = "$where\$rel"; New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null; [IO.File]::WriteAllBytes($f, $files[$rel]) } }
function Tree { , [T]::Tree($tree) }
# Exactly these went (files and folders, below the tree), and nothing else is gone, new or different.
function Gone($before, [string[]]$want, [string]$what) {
    $after = [T]::Tree($tree)
    $gone = @($before | Where-Object { $after -notcontains $_ } | ForEach-Object { $_.Substring(0, $_.IndexOf('|')) } | Sort-Object)
    $new = @($after | Where-Object { $before -notcontains $_ })
    $wanted = @($want | Where-Object { $_ } | Sort-Object)
    $ok = ($gone -join ';') -eq ($wanted -join ';') -and -not $new
    Check $ok "$what ($(if ($wanted) { "$($wanted.Count) gone" } else { 'nothing gone' }), $($after.Count) others the same)"
    if (-not $ok) { Write-Host "    gone: $($gone -join '; ')`n    want: $($wanted -join '; ')`n    new:  $($new -join '; ')" }
}
function In([string]$where, $files) { @($files.Keys | ForEach-Object { "$where\$_" }) }
function Question([string]$log) { [regex]::Match($log, 'test: question: (Delete [^\r\n]*)').Groups[1].Value }

# What the log says is in the bin: compared, and then out of it for good. $files: names below that folder, or the file itself.
function Bin([string]$log) { @([regex]::Matches($log, 'in the bin: ([^\r\n]+)') | ForEach-Object { $_.Groups[1].Value }) }
function FromBin([string]$log) {
    foreach ($b in Bin $log) {
        if ((Split-Path $b -Leaf) -notlike '$R*' -or $b -notlike '*\$Recycle.Bin\*') { throw "not in the bin: $b" }
        if ([IO.Directory]::Exists($b)) { [Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory($b, 'OnlyErrorDialogs', 'DeletePermanently') }  # the shell, as when the bin is emptied
        elseif ([IO.File]::Exists($b)) { [IO.File]::Delete($b) }
        $i = Join-Path (Split-Path $b) ('$I' + (Split-Path $b -Leaf).Substring(2))
        [IO.File]::Delete($i)
    }
}

# ------------------------------------------------------------ a server for downloads: the one of tools\test-download.ps1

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
$flat = Bytes (12 * $MB + 99) 40
$list = @{ format = 1; chunk = $MB; games = @(
    (Offer 'call-of-duty-2' 'Call of Duty 2' @($cod2.Keys | ForEach-Object { Entry $_.Replace('\', '/') $cod2[$_] }))
    (Offer 'call-of-duty-4' 'Call of Duty 4' @($cod4.Keys | ForEach-Object { Entry $_.Replace('\', '/') $cod4[$_] }))
    (Offer 'death-rally' 'Death Rally' @('DeathRally.exe', 'DeathRally.bin', 'DeathRally.bin.001' | ForEach-Object { Entry $_ $rally[$_] }))
    (Offer 'flatout-2' 'FlatOut 2' (Entry 'FlatOut 2 Online.exe' $flat))) }
[IO.File]::WriteAllText("$srv\list.json", ($list | ConvertTo-Json -Depth 8 -Compress), $utf8); Mode ''
$link = @{ TWOFLY_TEST_LINK = "http://127.0.0.1:$Port/#$code" }
$server = $null
try {
    $server = Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSScriptRoot\test-download.ps1`"", '-Serve', "`"$srv`"", '-Port', "$Port" -WindowStyle Hidden -PassThru
    for ($i = 0; $i -lt 100; $i++) { try { $t = New-Object Net.Sockets.TcpClient '127.0.0.1', $Port; $t.Close(); break } catch { Start-Sleep -Milliseconds 100 } }

    Run 'a loose exe between other games' {
        NewCase 'loose'; Put $user $rally; Put $user $rallyLeft; Put $user $fifa; Put $user $foreign; Put $user $thing
        $b = Tree; $log = Press 'DeathRally.exe' $link
        $q = Question $log
        Check ($q -match '^Delete Death Rally\? \| .*\\user\\TwoFly\\DeathRally\.exe \| 2 MB \| Your saves and settings stay\. \| You can download it again here\.$') "the question: $($q.Replace($tree, '...'))"
        Gone $b ((In 'user\TwoFly' $rally) + (In 'user\TwoFly' $rallyLeft)) 'the exe, its parts and its leftovers'
        Check ($log -match 'for good' -and -not (Bin $log)) 'not to the Recycle Bin'
    }
    Run 'its own folder, on the list' {
        NewCase 'folder'; Put $user $cod2; Put $user $fifa; Put $user @{ 'CoD2 Online\CoD2Online.exe.new' = (Bytes 50 1); 'CoD2 Online\CoD2Online.bin.001.twofly.tmp' = (Bytes 60 2) }
        $b = Tree; $log = Press 'CoD2Online.exe' $link
        Check ((Question $log) -match '\\user\\TwoFly\\CoD2 Online \| 4 MB \|') 'the question names the folder'
        Gone $b ((In 'user\TwoFly' $cod2) + 'user\TwoFly\CoD2 Online\CoD2Online.exe.new', 'user\TwoFly\CoD2 Online\CoD2Online.bin.001.twofly.tmp', 'user\TwoFly\CoD2 Online\docs', 'user\TwoFly\CoD2 Online') 'all of it, and the empty folder'
        Check (-not (Test-Path "$data\delete-*")) 'nothing left to do'
    }
    Run 'other files in that folder' {
        NewCase 'foreign'; Put $beside $cod2; Put $beside @{ 'CoD2 Online\my notes.txt' = (Bytes 50 1); 'CoD2 Online\docs\mine.txt' = (Bytes 60 2); 'CoD2 Online\CoD2Online.cfg' = (Bytes 60 3); 'CoD2 Online\CoD2Online.exe.bak' = (Bytes 61 4) }
        $b = Tree; $log = Press 'CoD2Online.exe' $link
        Gone $b (In 'app\Games' $cod2) 'only the files of the game'
        Check ($log -match 'delete: Call of Duty 2 Online is deleted\. Other files in its folder stay\.') 'and it says that the others stay'
    }
    Run 'two games in one folder' {
        NewCase 'both'; Put "$user\Both" $rally; Put "$user\Both" $fifa; Put "$user\Both" $foreign
        $b = Tree; $log = Press 'DeathRally.exe' $link
        Gone $b (In 'user\TwoFly\Both' $rally) 'on the list: only the files of that card'
        NewCase 'both2'; Put "$user\Both" $rally; Put "$user\Both" $fifa; Put "$user\Both" $foreign
        $b = Tree; $log = Press 'FIFA98.exe' $link
        Check ((Question $log) -match 'It goes to the Recycle Bin\.$' -and @(Bin $log).Count -eq 3) 'not on the list: three files to the Recycle Bin'
        Gone $b (In 'user\TwoFly\Both' $fifa) 'only the files of that card'
        FromBin $log
    }
    Run 'left out on purpose' {
        NewCase 'leftout'; Put "$user\Mix" $fifa; Put "$user\Mix" @{ 'PKR.exe' = (Bytes 900 1); 'data.pak' = (Bytes 901 2) }
        $b = Tree; $log = Press 'FIFA98.exe'
        Gone $b (In 'user\TwoFly\Mix' $fifa) 'a game without a card in the same folder: that folder does not go as a whole'
        FromBin $log
    }
    Run 'not on the list: the Recycle Bin' {
        NewCase 'bin'; Put $user $thing; Put $user $fifa; Put $user $foreign; (Get-Item "$user\Some Thing\data\level 1.pak").IsReadOnly = $true
        $b = Tree; $before = [T]::Tree("$user\Some Thing"); $log = Press 'Thing.exe' $link
        Check ((Question $log) -match '^Delete Thing\? \| .*\\Some Thing \| 1 MB \| Everything in this folder goes, also saves that are in it\. \| It goes to the Recycle Bin\.$') "the question: $((Question $log).Replace($tree, '...'))"
        Gone $b ((In 'user\TwoFly' $thing) + 'user\TwoFly\Some Thing\data', 'user\TwoFly\Some Thing') 'the folder as a whole'
        $in = @(Bin $log)
        Check ($in.Count -eq 1 -and ([T]::Tree($in[0]) -join ';') -eq ($before -join ';')) 'it is in the Recycle Bin, whole and the same'
        FromBin $log
        Check (-not (Test-Path -LiteralPath $in[0])) '(taken out of it again)'
        $b = Tree; $log = Press 'FIFA98.exe'
        Gone $b (In 'user\TwoFly' $fifa) 'without a link, a loose exe with its parts'
        Check (@(Bin $log).Count -eq 3 -and (Get-FileHash -LiteralPath (Bin $log)[0]).Hash -eq (Hex $fifa['FIFA98.exe'])) 'three files in the bin, the exe first'
        FromBin $log
        NewCase 'offline'; Put $user $cod2
        $b = Tree; $log = Press 'CoD2Online.exe' @{ TWOFLY_TEST_LINK = "http://127.0.0.1:$($Port + 7)/#$code" }
        Check ((Question $log) -match 'It goes to the Recycle Bin\.$' -and @(Bin $log).Count -eq 1) 'the list cannot be reached: also to the bin'
        FromBin $log
    }
    Run 'an original game folder' {
        NewCase 'original'
        $own = [ordered]@{ 'Old GTA2\GTA2.exe' = (Bytes 5000 1); 'Old GTA2\gta2 manager.exe' = (Bytes 6000 2); 'Old GTA2\data\a.gmp' = (Bytes 700 3); 'Old GTA2\mss32.dll' = (Bytes 800 4); 'Old GTA2\binkw32.dll' = (Bytes 900 5); 'Old GTA2\player\save.svg' = (Bytes 100 6) }
        Put $user $own; New-Item -ItemType Directory "$data\mods\gta2-0000000000000001\backup" -Force | Out-Null; New-Item -ItemType Directory "$data\mods\gta2-0000000000000002" -Force | Out-Null
        [IO.File]::WriteAllText("$data\mods\gta2-0000000000000001\manifest.txt", "twofly-mod 1`nid`tgta2`nfolder`t$user\Old GTA2`nend`n", $utf8)
        [IO.File]::WriteAllText("$data\mods\gta2-0000000000000002\manifest.txt", "twofly-mod 1`nid`tgta2`nfolder`t$user\Old GTA2 b`nend`n", $utf8)
        $b = Tree; $log = Press 'Old GTA2'
        Check ((Question $log) -match 'also saves that are in it\. \| It goes to the Recycle Bin') 'the question says that saves in the folder go too'
        Gone $b ((In 'user\TwoFly' $own) + 'user\TwoFly\Old GTA2', 'user\TwoFly\Old GTA2\data', 'user\TwoFly\Old GTA2\player') 'to the Recycle Bin, as a whole'
        Check (@(Get-ChildItem "$data\mods").Count -eq 1 -and (Test-Path "$data\mods\gta2-0000000000000002")) 'and the record of INSTALL MOD of this folder only'
        FromBin $log
        $shell = New-Object -ComObject Shell.Application
        $shell.NameSpace(10).Items() | Where-Object { $_.Name -eq 'gta2-0000000000000001' -and $_.ExtendedProperty('System.Recycle.DeletedFrom') -like "*twofly-delete-test*" } | ForEach-Object {
            $r = $_.Path; [IO.Directory]::Delete($r, $true); [IO.File]::Delete((Join-Path (Split-Path $r) ('$I' + (Split-Path $r -Leaf).Substring(2)))) }
    }
    Run 'the bin refuses' {
        NewCase 'nobin'; Put $user $thing; Put $user $fifa
        $b = Tree; $log = Press 'Thing.exe' @{ TWOFLY_TEST_NOBIN = '1' }
        Gone $b @() 'a folder: nothing is deleted'
        Check ($log -match 'question: Thing is not deleted\. \|  \| The Recycle Bin cannot take it\. \| You can delete it yourself in its folder\.' -and $log -match 'test: would open .*\\Some Thing') 'it says so, and opens the folder when asked'
        $log = Press 'FIFA98.exe' @{ TWOFLY_TEST_NOBIN = '3' }
        Gone $b @() 'the third of three files: the first two are put back'
        Check (@(Bin $log).Count -eq 2 -and @(Bin $log | Where-Object { Test-Path -LiteralPath $_ }).Count -eq 0 -and -not (Test-Path "$data\delete-*")) 'and nothing of it is still in the bin'
        [IO.File]::WriteAllText("$user\Some Thing\huge.pak", 'x'); & fsutil sparse setflag "$user\Some Thing\huge.pak" | Out-Null
        $s = [IO.File]::OpenWrite("$user\Some Thing\huge.pak"); $s.SetLength(8TB); $s.Close()
        $b = Tree; $log = Press 'Thing.exe'
        Gone $b @() 'really too big for the bin of this disk (a sparse file of 8 TB): nothing is deleted'
        Check ($log -match 'The Recycle Bin cannot take it') 'and it says so'
        Remove-Item "$user\Some Thing\huge.pak"
        attrib +O "$user\Some Thing\data\level 1.pak"
        $b = Tree; $log = Press 'Thing.exe'
        Gone $b @() 'a file that is only online: nothing is deleted or fetched'
        Check ($log -match 'Some of its files are only online in OneDrive') 'and it says so'
    }
    Run 'a synced folder' {
        NewCase 'cloud'; Put $beside $cod2; attrib +O "$beside\CoD2 Online\CoD2Online.bin"
        $b = Tree; $log = Press 'CoD2Online.exe' ($link + @{ OneDrive = "$tree\app" })
        Check ((Question $log) -match 'You can download it again here\. \| This folder is in OneDrive: the game also disappears there, for everyone you share it with\.$') 'the question says what happens there'
        Gone $b ((In 'app\Games' $cod2) + 'app\Games\CoD2 Online\docs', 'app\Games\CoD2 Online') 'and files that are only online go without being fetched'
    }
    Run 'CANCEL' {
        NewCase 'cancel'; Put $user $cod2; Put $user $fifa
        $b = Tree
        $log = Press 'CoD2Online.exe' ($link + @{ TWOFLY_TEST_ANSWER = 'no' })
        Gone $b @() 'answered with CANCEL'
        $front = [T]::GetForegroundWindow()
        foreach ($how in 'Esc', 'Enter', 'the X', 'CANCEL') {
            $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_DELETE = 'CoD2Online.exe' })
            for ($i = 0; $i -lt 150 -and ($d = [T]::Window($p.Id, 'TwoFlyDlg')) -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 100 }
            Start-Sleep -Milliseconds 300
            if ($how -eq 'Esc') { Check ([T]::Button($d, 1) -eq 'DELETE' -and [T]::Button($d, 2) -eq 'CANCEL') 'the buttons are DELETE and CANCEL'; [T]::Key($d, 1, 27) }
            elseif ($how -eq 'Enter') { [T]::Key($d, 2, 13) }
            elseif ($how -eq 'the X') { [void][T]::PostMessage($d, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) }
            else { [void][T]::PostMessage($d, 0x111, [IntPtr]2, [IntPtr]::Zero) }
            $ok = WaitLog 'delete: Nothing is deleted' 10 $from
            CloseApp $p
            Check $ok "$how in the real question: cancelled"
            Gone $b @() "$how"
        }
        $from = (Log).Length; $t = Shot 'cancel' 4 $link; $at = @($t -like 'trash|*CoD2Online.exe|*')[0].Split('|')
        $p = StartApp ($link + @{ TWOFLY_TEST_ANSWER = '' }); Start-Sleep 4
        [T]::Click([T]::Window($p.Id, 'TwoFlyV2'), ([int]$at[2] + 3), ([int]$at[3] + 3))
        for ($i = 0; $i -lt 50 -and ($d = [T]::Window($p.Id, 'TwoFlyDlg')) -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 100 }
        Check ($d -ne [IntPtr]::Zero -and [int]$at[4] - [int]$at[2] -ge 24 -and [int]$at[5] - [int]$at[3] -ge 24) "a real click on its corner asks the question ($([int]$at[4] - [int]$at[2]) x $([int]$at[5] - [int]$at[3]) px)"
        [T]::Key($d, 2, 27); Start-Sleep -Milliseconds 500; CloseApp $p
        Gone $b @() 'nothing changed'
        Check ([T]::GetForegroundWindow() -eq $front) 'the window in front stayed in front'
    }
    Run 'refused' {
        NewCase 'running'; Put $user $cod2; Put $user $fifa
        $env:TWOFLY_TEST_STUBSLEEP = '60000'; $g = Start-Process "$user\CoD2 Online\CoD2Online.exe" -PassThru; $env:TWOFLY_TEST_STUBSLEEP = $null; Start-Sleep 1
        $b = Tree; $log = Press 'CoD2Online.exe' $link 'delete: '
        Check ($log -match 'delete: Call of Duty 2 Online is still open\. Close it first' -and -not (Question $log)) 'started outside TwoFly: refused, no question'
        Gone $b @() 'nothing changed'; Kill $g
        NewCase 'updating'; Put $user $cod2
        $log = Press 'update:CoD2Online.exe;wait@1;CoD2Online.exe' ($link + @{ TWOFLY_TEST_STUBSLEEP = '5000' }) 'delete: '
        Check ($log -match 'delete: Call of Duty 2 Online is being updated\. Wait until that is done' -and -not (Question $log) -and (Test-Path "$user\CoD2 Online\CoD2Online.exe")) 'during an update: refused'
        NewCase 'moving'; Put $user $cod2; Put $user $fifa
        $log = Press 'wait@3;FIFA98.exe' ($link + @{ TWOFLY_TEST_MOVE = "change:$dir\new"; TWOFLY_TEST_MOVERATE = '400'; TWOFLY_TEST_MOVECOPY = '1' }) 'delete: '
        Check ($log -match 'delete: Your games are moving\. Wait until that is done' -and -not (Question $log)) 'during a move: refused'
        NewCase 'downloading'; Mode 'rate=600'
        $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_DOWNLOAD = 'get:flatout-2'; TWOFLY_TEST_DELETE = 'wait@8;FlatOut 2 Online.exe' })
        [void](WaitLog 'flatout-2: asked for'); Put $beside @{ 'FlatOut 2 Online.exe' = (Bytes 5000 3) }
        Check ((WaitLog 'delete: ' 30 $from) -and (Log) -match 'delete: FlatOut 2 Online is being downloaded\. Stop that first' -and (Test-Path "$beside\FlatOut 2 Online.exe")) 'during its download: refused'
        CloseApp $p; Mode ''
        NewCase 'busy'; Put $user $cod2; Put $user $fifa
        $log = Press 'CoD2Online.exe;play:CoD2Online.exe;update:CoD2Online.exe;FIFA98.exe' ($link + @{ TWOFLY_TEST_DELETEWAIT = '3500' }) 'delete: Call of Duty 2 Online is deleted'
        Check ($log -match 'test: status Call of Duty 2 Online is being deleted' -and $log -notmatch '(?m) (Playing:|updating:)' -and -not (Test-Path "$user\CoD2 Online")) 'while one is deleted: no PLAY, no UPDATE of it'
        Check ($log -match 'delete: TwoFly is deleting a game\. Wait until that is done' -and (Test-Path "$user\FIFA98.exe")) 'and no second delete'
        NewCase 'movebusy'; Put $user $cod2
        $log = Press 'CoD2Online.exe' ($link + @{ TWOFLY_TEST_DELETEWAIT = '5000'; TWOFLY_TEST_MOVE = "wait@4;change:$dir\new" })
        Check ($log -match 'games location: Call of Duty 2 Online is being deleted\. Wait until that is done' -and -not (Test-Path "$dir\new")) 'and the games do not move meanwhile'
        NewCase 'two'; Put $user $fifa; $p = StartApp; [void](WaitLog 'games folder'); Start-Sleep 1
        $log = Press 'FIFA98.exe' @{} 'delete: '
        Check ($log -match 'delete: Another TwoFly window is open' -and (Test-Path "$user\FIFA98.exe")) 'with another TwoFly window: refused'
        CloseApp $p
    }
    Run 'a file that is in use' {
        NewCase 'locked'; Put $user $rally; Put $user $fifa
        $b = Tree; $f = New-Object IO.FileStream "$user\DeathRally.bin.001", 'Open', 'Read', 'Read'
        $log = Press 'DeathRally.exe' $link
        Check ($log -match 'delete: Death Rally is not deleted\. DeathRally\.bin\.001 cannot be deleted now\. Another program still uses its files') 'a message that names it'
        Gone $b @() 'and nothing is deleted'
        $f.Close(); $log = Press 'DeathRally.exe' $link
        Gone $b (In 'user\TwoFly' $rally) 'again: now all of it goes'
        NewCase 'locked2'; Put $user $thing
        $b = Tree; $f = New-Object IO.FileStream "$user\Some Thing\data\level 1.pak", 'Open', 'Read', 'Read'
        $log = Press 'Thing.exe'; $f.Close()
        Check ($log -match 'level 1\.pak cannot be deleted now') 'in a folder for the Recycle Bin: the same'
        Gone $b @() 'nothing is deleted'
        NewCase 'inside'; Put $user $thing; Put $user @{ 'Some Thing\data\tools\helper.exe' = $stub }
        $env:TWOFLY_TEST_STUBSLEEP = '60000'; $g = Start-Process "$user\Some Thing\data\tools\helper.exe" -PassThru; $env:TWOFLY_TEST_STUBSLEEP = $null; Start-Sleep 1
        $b = Tree; $log = Press 'Thing.exe'
        Check ($log -match 'delete: Thing is not deleted\. ') "a program that runs from its folder: $([regex]::Match($log, 'delete: Thing is not deleted\. ([^\r\n]*)').Groups[1].Value)"
        Gone $b @() 'nothing is deleted, not even a part'; Kill $g
        $g = Start-Process cmd -ArgumentList '/k' -WorkingDirectory "$user\Some Thing\data" -WindowStyle Hidden -PassThru; Start-Sleep 1
        $b = Tree; $log = Press 'Thing.exe'
        Check ($log -match 'delete: Thing is not deleted\. ') 'a program that has its folder open: the same'
        Gone $b @() 'nothing is deleted'; Kill $g
        NewCase 'locked3'; Put $user $rally; Put $user $fifa; $b = Tree
        $log = Press 'DeathRally.exe' ($link + @{ TWOFLY_TEST_FAILAT = 'delete-fail' }) 'delete: Death Rally is deleted'
        Check ($log -match 'question: Death Rally is not completely deleted\. \|  \| DeathRally\.\S+ cannot be deleted now') 'in use after all, halfway: it says so'
        Gone $b (In 'user\TwoFly' $rally) 'TRY AGAIN does the rest'
    }
    Run 'read-only and hard links' {
        NewCase 'readonly'; Put $user $rally; Put $user $fifa
        cmd /c mklink /H "$out\second name.bin" "$user\DeathRally.bin" | Out-Null
        foreach ($n in $rally.Keys) { (Get-Item "$user\$n").IsReadOnly = $true }
        $null = Tree; $b = Tree; $log = Press 'DeathRally.exe' $link  # twice: a folder knows a change through another name only after a look at the file
        Gone $b (In 'user\TwoFly' $rally) 'read-only files go; the other name of a file stays as it was, read-only too'
        (Get-Item "$out\second name.bin").IsReadOnly = $false
    }
    Run 'links to other folders' {
        NewCase 'junction1'; Put $user $cod2; cmd /c mklink /J "$user\CoD2 Online\more" "$out" | Out-Null
        $b = Tree; $log = Press 'CoD2Online.exe' $link
        Gone $b ((In 'user\TwoFly' $cod2) + 'user\TwoFly\CoD2 Online\docs') 'on the list: a junction in the folder stays, what it points to is untouched'
        NewCase 'junction2'; Put $user $thing; cmd /c mklink /J "$user\Some Thing\data\more" "$out" | Out-Null
        $b = Tree; $log = Press 'Thing.exe'
        Gone $b ((In 'user\TwoFly' $thing) + 'user\TwoFly\Some Thing\data\more', 'user\TwoFly\Some Thing\data', 'user\TwoFly\Some Thing') 'to the Recycle Bin: the junction goes along, not what it points to'
        $b = Tree; FromBin $log
        Gone $b @() 'also after the bin is emptied'
        NewCase 'junction3'; Put $out $cod2; cmd /c mklink /J "$user\CoD2 Online" "$out\CoD2 Online" | Out-Null
        $b = Tree; $log = Press 'CoD2Online.exe' $link
        Check ($log -match 'Its folder is a link to another place' -and -not (Question $log)) 'the folder itself is a junction: refused'
        Gone $b @() 'nothing changed'
    }
    Run 'changed since the question' {
        foreach ($c in @(@('changed1', 'DeathRally.exe', { [IO.File]::AppendAllText("$user\DeathRally.bin", 'x') }), @('changed2', 'DeathRally.exe', { [IO.File]::WriteAllText("$user\DeathRally.bin.002", 'x') }), @('changed3', 'Thing.exe', { [IO.File]::WriteAllText("$user\Some Thing\save.txt", 'x') }))) {
            NewCase $c[0]; Put $user $rally; Put $user $thing
            $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_DELETE = $c[1]; TWOFLY_TEST_DELETEWAIT = '2500' })
            [void](WaitLog 'test: question' 20 $from); Start-Sleep -Milliseconds 700; & $c[2]; $b = Tree
            $ok = WaitLog 'is not deleted\. Its files have changed since you were asked' 15 $from; CloseApp $p
            Check $ok "$($c[2].ToString().Trim().Split('\')[-1].Split('"')[0]) is different or new: refused"
            Gone $b @() 'nothing is deleted'
        }
    }
    Run 'killed halfway' {
        foreach ($s in 'delete-begin', 'delete-exe', 'delete-file') {
            foreach ($bin in $false, $true) {
                $how = if ($bin) { @{} } else { $link }; $label = "$s, $(if ($bin) { 'Recycle Bin' } else { 'for good' })"
                NewCase "kill-$s-$bin"; Put $user $rally; Put $user $fifa; Put $user $foreign; $b = Tree
                $p = StartApp ($how + @{ TWOFLY_TEST_DELETE = 'DeathRally.exe'; TWOFLY_TEST_FAILAT = "!$s" })
                $killed = $p.WaitForExit(20000) -and $p.ExitCode -eq 99
                $whole = Test-Path "$user\DeathRally.exe"
                Check ($killed -and $whole -eq ($s -eq 'delete-begin') -and (Test-Path "$user\DeathRally.dat")) "${label}: killed, $(if ($whole) { 'the game is still whole' } else { 'the exe went first' })"
                $t = Shot "after-$s-$bin" 4 $how
                if ($whole) { Check (@($t -like 'game|Death Rally|*').Count -eq 1) 'the next start shows it, whole'; Gone $b @() 'nothing is deleted' }
                else { Check (@($t -like 'game|Death Rally|*').Count -eq 0) 'no card for half a game'; Gone $b (In 'user\TwoFly' $rally) 'the next start does the rest' }
                Check (-not (Test-Path "$data\delete-*")) 'and nothing is left to do'
                FromBin (Log)
            }
        }
        NewCase 'back'; Put $user $rally
        $p = StartApp ($link + @{ TWOFLY_TEST_DELETE = 'DeathRally.exe'; TWOFLY_TEST_FAILAT = '!delete-exe' }); [void]$p.WaitForExit(20000)
        Put $user $rally; $b = Tree; $t = Shot 'back' 4 $link
        Check (@($t -like 'game|Death Rally|*').Count -eq 1) 'the game was put back meanwhile: it stays'
        Gone $b @() 'nothing is deleted'
    }
    Run 'the offer comes back' {
        NewCase 'offer'; Put $user $cod2; Put $user $fifa
        $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_DELETE = 'CoD2Online.exe'; TWOFLY_SCREENSHOT = "$dir\offer.bmp"; TWOFLY_SCREENSHOT_SECONDS = '7' })
        if (-not $p.WaitForExit(25000)) { Kill $p }
        $t = @(Get-Content "$dir\offer.bmp.txt" -Encoding UTF8)
        Check (@($t -like 'offer|call-of-duty-2|*').Count -eq 1 -and @($t -like 'game|Call of Duty 2*').Count -eq 0) 'the card is gone and DOWNLOAD is there'
        Check ((Log) -notmatch 'call-of-duty-2: asked for' -and -not (Test-Path "$user\CoD2 Online")) 'nothing is downloaded by itself'
        $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2' })
        $ok = WaitLog 'Call of Duty 2 Online is ready to play' 40 $from; CloseApp $p
        Check ($ok -and @($cod2.Keys | Where-Object { (Get-FileHash "$user\$_").Hash -ne (Hex $cod2[$_]) }).Count -eq 0) 'a new download works, every file right'
        $from = (Log).Length; $p = StartApp ($link + @{ TWOFLY_TEST_DELETE = 'CoD2Online.exe' }); [void](WaitLog 'Online is deleted' 20 $from); CloseApp $p
        Check (@(Get-ChildItem "$user\CoD2 Online" -Recurse -Force).Name -join ';' -eq 'stub-args.txt' -and -not (Get-ChildItem "$data\downloads")) 'and can be deleted again (the stand-in for the game wrote a file of its own there, which stays)'
    }
    Run 'a second copy' {
        NewCase 'second'; Put $user $cod2; Put $beside $cod2
        $b = Tree; $log = Press '\user\TwoFly\CoD2 Online' $link
        Gone $b ((In 'user\TwoFly' $cod2) + 'user\TwoFly\CoD2 Online\docs', 'user\TwoFly\CoD2 Online') 'only the copy of that card'
        $t = Shot 'second' 4 $link
        Check (@($t -like 'game|Call of Duty 2*').Count -eq 1 -and @($t -like 'offer|call-of-duty-2|*').Count -eq 0) 'the other one keeps its card'
    }
    Run 'on a Mac' {
        $manifest = '{ "schema": 1, "type": "mac", "id": "ID", "title": "T", "version": "1.0.0", "runtime": { "name": "mach9", "tag": "v0.8.1", "url": "https://github.com/athei/mach9/releases/download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz", "sha256": "8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25", "size": 114815804, "min_macos": "27.0", "arch": "arm64", "wine": "wine/bin/wine" }, "exe": "../../Games/EXE", "args": [], "env": {} }'
        function MacApp([string]$name, [string]$id, [string]$exe) { Put "$app\GamesMac\$name" @{ 'Contents\Resources\twofly.json' = [Text.Encoding]::UTF8.GetBytes($manifest.Replace('ID', $id).Replace('EXE', $exe)); 'Contents\MacOS\Launcher' = (Bytes 50 1) } }
        function MacCase([string]$name) {
            NewCase $name; Put $beside $cod2; Put $beside @{ 'My Game\MyGame.exe' = (Bytes 900 1) }
            MacApp 'Call of Duty 2.app' 'call-of-duty-2' 'CoD2 Online/CoD2Online.exe'; MacApp 'My Game.app' 'my-game' 'My Game/MyGame.exe'
            Put $app @{ 'GamesMac\Empty\note.txt' = (Bytes 10 1); 'GamesMac\Runtime\wine' = (Bytes 11 2) }
            New-Item -ItemType Directory -Force "$dir\mac", "$dir\bridge" | Out-Null; [IO.File]::WriteAllText("$dir\bridge\alive", "$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + 30)")
        }
        $app2 = 'app\GamesMac\Call of Duty 2.app'
        $macGone = (In 'app\Games' $cod2) + 'app\Games\CoD2 Online\docs', 'app\Games\CoD2 Online', $app2, "$app2\Contents", "$app2\Contents\MacOS", "$app2\Contents\MacOS\Launcher", "$app2\Contents\Resources", "$app2\Contents\Resources\twofly.json"
        MacCase 'mac'
        $mac = @{ TWOFLY_MAC = '1'; TWOFLY_MAC_DIR = "$dir\mac"; TWOFLY_GAMESMAC_DIR = "$dir\bridge"; TWOFLY_MAC_ARCH = 'arm64'; TWOFLY_MAC_OS = '27.2' }
        $t = Shot 'mac-off' 4 $mac
        Check (@($t -like 'card|*').Count -eq 2 -and @($t -like 'trash|*').Count -eq 0) 'without a list: no trash can'
        $t = Shot 'mac-on' 4 ($mac + $link)
        Check (@($t -like 'trash|*').Count -eq 1 -and ($t -join '') -match 'trash\|[^|]*CoD2Online\.exe') 'with the list: only at the game that can be downloaded again'
        $b = Tree; $log = Press 'CoD2Online.exe' ($mac + $link)
        Check ((Question $log) -match 'You can download it again here\. \| Is your games folder in OneDrive\? Then the game also disappears there') 'the same question; TwoFly cannot see where the folder is, so it asks'
        Gone $b $macGone 'the game and its Mac app; the other apps, the runtime and the saves stay'
        $log = Press 'MyGame.exe' ($mac + $link) 'test: status'
        Check (-not (Question $log) -and (Test-Path "$beside\My Game\MyGame.exe")) 'the other game cannot be deleted'
        MacCase 'mackill'; $mac.TWOFLY_MAC_DIR = "$dir\mac"; $mac.TWOFLY_GAMESMAC_DIR = "$dir\bridge"; $b = Tree
        $p = StartApp ($mac + $link + @{ TWOFLY_TEST_DELETE = 'CoD2Online.exe'; TWOFLY_TEST_FAILAT = '!delete-file' }); [void]$p.WaitForExit(20000)
        $t = Shot 'mackill' 4 ($mac + $link)
        Gone $b $macGone 'killed halfway: the next start does the rest, the Mac app too'
        foreach ($c in @(@('macdefault', '', '^$'), @('maccloud', '/Users/me/Library/CloudStorage/OneDrive-Personal/games/Games (the shared OneDrive/Windows games folder in /x)', '^This folder is in OneDrive: the game also disappears there, for everyone you share it with\.$'),
                         @('macshare', '/Volumes/pc/games/Games (the shared OneDrive/Windows games folder in /Volumes/pc/games)', '^This folder is shared: the game also disappears there'), @('machome', '/Users/me/Games (next to TwoFly.app in /Users/me)', '^$'))) {
            MacCase $c[0]; $mac.TWOFLY_MAC_DIR = "$dir\mac"; $mac.TWOFLY_GAMESMAC_DIR = "$dir\bridge"; New-Item -ItemType Directory "$dir\maclogs" | Out-Null
            [IO.File]::WriteAllText("$dir\maclogs\launcher.log", "2026-01-01 10:00:00 start: TwoFly.app 1, macOS 27`n2026-01-01 10:00:00 games folder: /old/OneDrive/Games (x)`n2026-01-02 10:00:00 start: TwoFly.app 1, macOS 27`n$(if ($c[1]) { "2026-01-02 10:00:01 games folder: $($c[1])`n" })2026-01-02 10:00:02 run`n", $utf8)
            $log = Press 'CoD2Online.exe' ($mac + $link + @{ TWOFLY_MAC_LOGS = "$dir\maclogs"; TWOFLY_TEST_ANSWER = 'no' })
            $said = [regex]::Match((Question $log), 'You can download it again here\.(?: \| (.*))?$'); $where = $c[1] -replace ' [(].*', ''; if (-not $where) { $where = 'nothing in launcher.log' }
            Check ($said.Success -and $said.Groups[1].Value -match $c[2]) "$where on the Mac: '$($said.Groups[1].Value)'"
        }
        # with a Mac app that can change the games location: the warning stays, until the player has picked a folder of his own
        foreach ($c in @(@('maclocshared', '/Volumes/pc/games/Games', '', '^This folder is shared: the game also disappears there'), @('maclocown', '~/Mine', "own=yes`n", '^$'))) {
            MacCase $c[0]; $mac.TWOFLY_MAC_DIR = "$dir\mac"; $mac.TWOFLY_GAMESMAC_DIR = "$dir\bridge"; New-Item -ItemType Directory "$dir\maclogs", "$dir\mac\location" | Out-Null
            [IO.File]::WriteAllText("$dir\maclogs\launcher.log", "2026-01-02 10:00:00 start: TwoFly.app 1, macOS 27`n2026-01-02 10:00:01 games folder: /Volumes/pc/games/Games (the shared OneDrive/Windows games folder in /Volumes/pc/games)`n", $utf8)
            [IO.File]::WriteAllText("$dir\mac\location\status.txt", "version=2`nupdated=$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + 30)`npath=$($c[1])`n$($c[2])state=ready`n", $utf8)
            $log = Press 'CoD2Online.exe' ($mac + $link + @{ TWOFLY_MAC_LOGS = "$dir\maclogs"; TWOFLY_TEST_ANSWER = 'no'; TWOFLY_MAC_LOCATION = '2' })
            $said = [regex]::Match((Question $log), 'You can download it again here\.(?: \| (.*))?$')
            Check ($said.Success -and $said.Groups[1].Value -match $c[3]) "$($c[1]) on a Mac with a games location: '$($said.Groups[1].Value)'"
        }
        MacCase 'macagain'; $mac.TWOFLY_MAC_DIR = "$dir\mac"; $mac.TWOFLY_GAMESMAC_DIR = "$dir\bridge"
        $log = Press 'CoD2Online.exe' ($mac + $link); $from = (Log).Length
        $p = StartApp ($mac + $link + @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-2' }); $ok = WaitLog 'call-of-duty-2 .*in place' 40 $from; CloseApp $p
        Check ($ok -and (Test-Path "$beside\CoD2 Online\CoD2Online.exe")) 'a new download works'
        # Call of Duty 4: no .bin parts, and a dot in the name of its files
        MacCase 'maccod4'; $mac.TWOFLY_MAC_DIR = "$dir\mac"; $mac.TWOFLY_GAMESMAC_DIR = "$dir\bridge"; Put $beside $cod4
        MacApp 'Call of Duty 4.app' 'call-of-duty-4' 'CoD4 MW Online/CoD4 MW 1.7.exe'; $app4 = 'app\GamesMac\Call of Duty 4.app'
        $b = Tree; $log = Press 'CoD4 MW 1.7.exe' ($mac + $link)
        Gone $b ((In 'app\Games' $cod4) + 'app\Games\CoD4 MW Online', $app4, "$app4\Contents", "$app4\Contents\MacOS", "$app4\Contents\MacOS\Launcher", "$app4\Contents\Resources", "$app4\Contents\Resources\twofly.json") 'Call of Duty 4 and its Mac app; Call of Duty 2 and its app stay'
        $from = (Log).Length; $p = StartApp ($mac + $link + @{ TWOFLY_TEST_DOWNLOAD = 'get:call-of-duty-4' }); $ok = WaitLog 'call-of-duty-4 .*in place' 40 $from; CloseApp $p
        Check ($ok -and -not (In $beside $cod4 | Where-Object { -not (Test-Path $_) })) 'a new download of it works'
    }
    if ($Shots) {
        Run 'screenshots' {
            NewCase 'shots'; Put $user $cod2; Put $user $rally; Put $user @{ 'GTA2\GTA2.exe' = (Bytes (2 * $MB) 4); 'SWAT 4\SWAT 4.exe' = (Bytes 9000 5) }; Put $beside $fifa; Put $beside $thing; New-Item -ItemType Directory "$tree\profile\CoD2-Online" -Force | Out-Null
            $null = Shot 'tiles' 5 $link
            $null = Shot 'tiles-hover' 5 ($link + @{ TWOFLY_TEST_HOVER = 'DeathRally' })
            $null = Shot 'tiles-small' 5 ($link + @{ TWOFLY_TEST_SIZE = '960x600' })
            $null = Shot 'tiles-deleting' 5 ($link + @{ TWOFLY_TEST_DELETE = 'CoD2Online'; TWOFLY_TEST_DELETEWAIT = '60000' })
            $f = New-Object IO.FileStream "$user\DeathRally.bin", 'Open', 'Read', 'Read'
            $null = Shot 'tiles-notdeleted' 9 ($link + @{ TWOFLY_TEST_DELETE = 'DeathRally' }); $f.Close()
            $null = Shot 'question-download' 5 ($link + @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_DELETE = 'CoD2Online' })
            $null = Shot 'question-bin' 5 ($link + @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_DELETE = 'Thing.exe' })
            $null = Shot 'question-onedrive' 5 ($link + @{ TWOFLY_TEST_ANSWER = ''; TWOFLY_TEST_DELETE = 'FIFA98'; OneDrive = "$tree\app" })
            [IO.File]::WriteAllText("$data\twofly.ini", "[games]`r`nview=list`r`n", [Text.Encoding]::Unicode)
            $null = Shot 'list' 5 $link
            $null = Shot 'list-hover' 5 ($link + @{ TWOFLY_TEST_HOVER = 'DeathRally' })
            $null = Shot 'list-small' 5 ($link + @{ TWOFLY_TEST_SIZE = '960x600' })
            $null = Shot 'list-deleting' 5 ($link + @{ TWOFLY_TEST_DELETE = 'CoD2Online'; TWOFLY_TEST_DELETEWAIT = '60000' })
            Check ((Get-ChildItem "$Shots\*.png").Count -ge 12) "in $Shots"
        }
    }
} finally {
    foreach ($p in $apps) { if (-not $p.HasExited) { $p.Kill() } }
    if ($server -and -not $server.HasExited) { $server.Kill() }
}
$left = @((New-Object -ComObject Shell.Application).NameSpace(10).Items() | Where-Object { $_.ExtendedProperty('System.Recycle.DeletedFrom') -like '*\twofly-delete-test\*' }).Count
if ($left) { Write-Host "FAIL $left item(s) of this test are still in the Recycle Bin"; $fails++ }
Write-Host ''
if (-not $fails -and -not $Case) { ClearRoot } else { Write-Host "Output: $root" }
if ($fails) { Write-Host "$fails FAILED"; exit 1 } elseif (-not $ran) { Write-Host 'no such case'; exit 1 } else { Write-Host 'ALL PASSED' }
