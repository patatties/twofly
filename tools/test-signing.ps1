# The signature of TwoFly.exe and the private link in it: tools\sign.ps1, src\exefile.cpp, and what a friend's TwoFly.exe goes
# through from the released 0.7.0 to signed ones. The exes are signed with a certificate that this script makes as a file and throws
# away: none goes into a certificate store. Windows does not trust it, so a signature is judged by whether the file is intact.
# Two newer versions are built from the sources here; -Exe is the one under test, signed (as a release) or not.
# The link is made up and points to a port of this PC where nothing listens. TwoFly runs with TWOFLY_TESTMODE=1 (no focus, no games).
# From the internet: the timestamps, and the released 0.7.0 (only in memory; on the disk comes a copy with a note, as friends have).
# usage: powershell -ExecutionPolicy Bypass -File tools\test-signing.ps1 [-Exe dist\TwoFly.exe] [-Toolchain <llvm-mingw\bin>]
param([string]$Exe = "$PSScriptRoot\..\dist\TwoFly.exe", [string]$Toolchain = $env:TWOFLY_TOOLCHAIN)
$ErrorActionPreference = 'Stop'
$out = Join-Path $env:TEMP 'twofly-signing-test'; $script:failed = 0; $script:passed = 0
$me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
$code = 'SIGN-TEST-CODE-1234'; $link = "http://127.0.0.1:9/#$code"; $link2 = 'http://127.0.0.1:9/#SIGN-TEST-CODE-5678'
function Check([string]$what, $ok) { if ($ok) { "PASS $what"; $script:passed++ } else { "FAIL $what"; $script:failed++ } }
function Clean {
    if (-not (Test-Path $out)) { return }
    Get-ChildItem $out -Directory | ForEach-Object { icacls $_.FullName /remove:d $me 2>&1 | Out-Null }
    Get-ChildItem $out -Recurse -File | Where-Object IsReadOnly | ForEach-Object { $_.IsReadOnly = $false }
    Remove-Item $out -Recurse -Force
}
function Read([string]$f) { , [IO.File]::ReadAllBytes($f) }
function Sha([byte[]]$b) { -join ([Security.Cryptography.SHA256]::Create().ComputeHash($b) | ForEach-Object { $_.ToString('x2') }) }
function Is([string]$f, [byte[]]$b) { (Test-Path $f) -and (Sha (Read $f)) -eq (Sha $b) }
function Note([string]$text) { $b = New-Object byte[] 512; $t = [Text.Encoding]::ASCII.GetBytes("`nTWOFLY-NOTE-1`n$text"); [Array]::Copy($t, $b, $t.Length); , $b }
function Intact([string]$f) { (Get-AuthenticodeSignature -LiteralPath $f).Status -notin 'HashMismatch', 'NotSigned' }
function Tool([string]$name, [string[]]$words) {  # one of the scripts here, in a process of its own; its text, and $script:ended
    $ErrorActionPreference = 'Continue'
    $text = & powershell -NoProfile -ExecutionPolicy Bypass -File $name @words 2>&1 | Out-String
    $script:ended = $LASTEXITCODE; $text
}
function Signed([byte[]]$bytes) {  # those bytes, signed by tools\sign.ps1
    [IO.File]::WriteAllBytes("$out\s.exe", $bytes)
    $t = Tool "$PSScriptRoot\sign.ps1" '-TestPfx', "$out\test.pfx", '-TestPassword', 'test', "$out\s.exe"
    if ($script:ended) { throw "signing failed: $t" }
    Read "$out\s.exe"
}
function Build([string[]]$versions) {  # these sources as other versions, side by side (about a minute)
    $jobs = foreach ($v in $versions) {
        $r = "$out\src-$v"; New-Item -ItemType Directory $r | Out-Null
        foreach ($k in 'src', 'res', 'tools') { Copy-Item "$PSScriptRoot\..\$k" $r -Recurse }
        [IO.File]::WriteAllText("$r\VERSION", "$v`n")
        Start-Process powershell -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$r\tools\build.ps1`"", '-Toolchain', "`"$Toolchain`"" -WindowStyle Hidden -PassThru -RedirectStandardOutput "$r\build.txt" -RedirectStandardError "$r\errors.txt"
    }
    $jobs | ForEach-Object { $_.WaitForExit() }
    foreach ($v in $versions) { if (-not (Test-Path "$out\src-$v\dist\TwoFly.exe")) { throw "TwoFly $v was not built: $(Get-Content "$out\src-$v\errors.txt" -Raw)" } }
}
function Feed([string]$name, [string]$v, [byte[]]$b) {
    New-Item -ItemType Directory "$out\feed\$name" -Force | Out-Null; [IO.File]::WriteAllBytes("$out\feed\$name\TwoFly.exe", $b)
    [IO.File]::WriteAllText("$out\feed\$name\twofly-manifest.txt", "version $v`nlauncher $v $(Sha $b) $($b.Length) TwoFly.exe`n"); "$out\feed\$name"
}
function Place([string]$name, [byte[]]$b, [string]$ini = '') {  # a PC: its TwoFly.exe and its twofly.ini
    $script:d = "$out\$name"; $script:x = "$d\app\TwoFly.exe"
    New-Item -ItemType Directory "$d\app", "$d\data", "$d\user", "$d\Games" -Force | Out-Null
    Put ($b); if ($ini) { [IO.File]::WriteAllText("$d\data\twofly.ini", "[downloads]`r`n$ini`r`n", [Text.Encoding]::Unicode) }
}
function Put([byte[]]$b) {  # another TwoFly.exe there; a scanner may still look at the one that just ended
    for ($i = 0; ; $i++) { try { return [IO.File]::WriteAllBytes($x, $b) } catch { if ($i -ge 20) { throw }; Start-Sleep -Milliseconds 250 } }
}
function Ini { if (Test-Path "$d\data\twofly.ini") { (Get-Content "$d\data\twofly.ini" -Raw) } else { '' } }
function Mine { @(Get-Process -Name 'TwoFly*' -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$d\*" }) }
function Log { $f = "$d\data\logs\twofly.log"; if (Test-Path $f) { $s = New-Object IO.FileStream $f, 'Open', 'Read', 'ReadWrite'; $r = New-Object IO.StreamReader $s; $t = $r.ReadToEnd(); $r.Close(); $t } else { '' } }
function Last([string]$log) { $log.Substring([Math]::Max(0, $log.LastIndexOf('start, version'))) }  # what the last start wrote
function Go([hashtable]$more = @{}, [scriptblock]$during = $null) {  # one start, and the ones that follow from it; returns the log of them
    $vars = @{ TWOFLY_TESTMODE = '1'; TWOFLY_TEST_DATA = "$d\data"; TWOFLY_TEST_USERPROFILE = "$d\user"; TWOFLY_GAMES_DIR = $d; TWOFLY_TAB = 'games'
        TWOFLY_TEST_API = 'http://127.0.0.1:9'; TWOFLY_TEST_LOBBIES = "$out\lobbies.txt"; TWOFLY_SCREENSHOT = "$d\shot.bmp"; TWOFLY_SCREENSHOT_SECONDS = '6'
        TWOFLY_UPDATE_URL = "$out\feed\none"; TWOFLY_SELFUPDATED = $null }
    foreach ($k in $more.Keys) { $vars[$k] = $more[$k] }
    $was = @{}; foreach ($k in $vars.Keys) { $was[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $vars[$k]) }
    if (Test-Path "$d\data\logs\twofly.log") { Remove-Item "$d\data\logs\twofly.log" }
    try {
        if (-not (Test-Path $x)) { throw "$x is gone: did a virus scanner take it? (Get-MpThreatDetection)" }
        $null = Start-Process $x -WorkingDirectory "$d\app" -PassThru
        if ($during) { & $during }
        for ($i = 0; $i -lt 300 -and ($i -lt 4 -or (Mine)); $i++) { Start-Sleep -Milliseconds 200 }
        if (Mine) { Mine | ForEach-Object { $_.Kill() }; throw 'TwoFly does not end' }
    } finally { foreach ($k in $was.Keys) { [Environment]::SetEnvironmentVariable($k, $was[$k]) } }
    Log
}
function FromBin {  # what this test put in the Recycle Bin goes out of it again; returns the names
    foreach ($i in @((New-Object -ComObject Shell.Application).Namespace(10).Items())) {
        if ($i.ExtendedProperty('System.Recycle.DeletedFrom') -notlike "$out\*") { continue }
        $i.Name; $p = $i.Path; if ((Split-Path $p -Leaf) -notlike '$R*') { throw "not in the bin: $p" }
        Remove-Item -LiteralPath $p -Force; Remove-Item -LiteralPath "$(Split-Path $p)\`$I$((Split-Path $p -Leaf).Substring(2))" -Force -ErrorAction SilentlyContinue
    }
}

if (-not $Toolchain) { foreach ($c in "$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin') { if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break } } }
if (-not $Toolchain) { throw 'llvm-mingw not found: pass -Toolchain <path to its bin folder>' }
Clean; New-Item -ItemType Directory "$out\feed\none" -Force | Out-Null; '' | Set-Content "$out\lobbies.txt"
$version = (Get-Content "$PSScriptRoot\..\VERSION" -Raw).Trim(); $v8 = '8' + $version.Substring(1); $v9 = '9' + $version.Substring(1)
$stores = { (Get-ChildItem Cert:\CurrentUser -Recurse).Count, (Get-ChildItem Cert:\LocalMachine -Recurse).Count -join '/' }; $before = & $stores
$q = New-Object Security.Cryptography.X509Certificates.CertificateRequest 'CN=TwoFly test only', (New-Object Security.Cryptography.RSACng 2048), ([Security.Cryptography.HashAlgorithmName]::SHA256), ([Security.Cryptography.RSASignaturePadding]::Pkcs1)
$use = New-Object Security.Cryptography.OidCollection; $null = $use.Add((New-Object Security.Cryptography.Oid '1.3.6.1.5.5.7.3.3'))
$q.CertificateExtensions.Add((New-Object Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension $use, $true))
[IO.File]::WriteAllBytes("$out\test.pfx", $q.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(3)).Export('Pfx', 'test'))
[Net.ServicePointManager]::SecurityProtocol = 'Tls12'
$old070 = (New-Object Net.WebClient).DownloadData('https://github.com/patatties/twofly/releases/download/v0.7.0/TwoFly.exe'); $note = Note $link
if ((Sha $old070) -ne '1b3098f1a4b78c0fb83dbabbb0d724e0a1ffcfcd99876e7d5d0b6e202f3614ce') { throw 'this is not the released TwoFly 0.7.0' }

'== tools\sign.ps1 and tools\make-manifest.ps1'
$bare = Read (Resolve-Path $Exe).Path; Build $v8, $v9; $u8 = Read "$out\src-$v8\dist\TwoFly.exe"; $u9 = Read "$out\src-$v9\dist\TwoFly.exe"
$s8 = Signed $u8; $s9 = Signed $u9; $f9 = Signed ($u9 + $note)
[IO.File]::WriteAllBytes("$out\s8.exe", $s8); [IO.File]::WriteAllBytes("$out\s8note.exe", $s8 + $note); [IO.File]::WriteAllBytes("$out\f9.exe", $f9)
Check 'a signed exe is intact and has a timestamp' ((Intact "$out\s8.exe") -and (Get-AuthenticodeSignature "$out\s8.exe").TimeStamperCertificate)
Check 'so is a copy with the note inside the signature' (Intact "$out\f9.exe")
Check 'control: a note after the signature breaks it' (-not (Intact "$out\s8note.exe"))
Check 'no certificate store has changed' ((& $stores) -eq $before)
$t = Tool "$PSScriptRoot\sign.ps1" '-Verify', "$out\s8.exe"; Check '-Verify refuses a certificate that Windows does not trust' ($script:ended -eq 1)
$g = "$out\signing"; New-Item -ItemType Directory "$g\client\bin\x64" -Force | Out-Null; 'x' | Set-Content "$g\client\bin\x64\Azure.CodeSigning.Dlib.dll"
Add-Type -OutputType ConsoleApplication -OutputAssembly "$out\stub.exe" -TypeDefinition @"
using System; using System.IO; using System.Collections;
class P { static int Main(string[] a) { var w = new StringWriter(); w.WriteLine("args " + string.Join(" ", a));
  foreach (DictionaryEntry e in Environment.GetEnvironmentVariables()) if (e.Key.ToString().StartsWith("AZURE_")) w.WriteLine(e.Key + "=" + e.Value);
  File.AppendAllText(Environment.GetEnvironmentVariable("STUB_LOG"), w.ToString()); Console.Error.WriteLine(Environment.GetEnvironmentVariable("STUB_SAYS")); return 1; } }
"@
$secret = 'Made~Up.Secret-0123456789'; $env:STUB_LOG = "$out\stub.txt"; $env:STUB_SAYS = 'x'; $target = "$out\target.exe"; [IO.File]::WriteAllBytes($target, $u8)
$sign = '-Signing', $g, '-SignTool', "$out\stub.exe"
$t = Tool "$PSScriptRoot\sign.ps1" (@($target) + $sign); Check 'not set up: it says so, exit 3' ($script:ended -eq 3 -and $t -match 'NOT SET UP')
'{"TenantId":"00000000-1111-2222-3333-444444444444","ClientId":"55555555-1111-2222-3333-444444444444"}' | Set-Content "$g\app.json"
$t = Tool "$PSScriptRoot\sign.ps1" (@('-Check') + $sign); Check 'the app is known, the account not yet: still not set up, exit 3' ($script:ended -eq 3)
'{"Endpoint":"https://weu.codesigning.azure.net","CodeSigningAccountName":"made-up","CertificateProfileName":""}' | Set-Content "$g\metadata.json"
$t = Tool "$PSScriptRoot\sign.ps1" (@('-Check') + $sign); Check 'there is no certificate profile yet: the same' ($script:ended -eq 3 -and $t -match 'CertificateProfileName is empty')
'{"Endpoint":"https://weu.codesigning.azure.net","CodeSigningAccountName":"made-up","CertificateProfileName":"made-up"}' | Set-Content "$g\metadata.json"
$t = Tool "$PSScriptRoot\sign.ps1" (@($target) + $sign); Check 'the secret is missing: it says so, exit 1' ($script:ended -eq 1 -and $t -match 'secret is missing')
'01000000d08c9ddf0115d1118c7a00c04fc297eb00' | Set-Content "$g\secret.dpapi"
$t = Tool "$PSScriptRoot\sign.ps1" (@($target) + $sign); Check 'a secret of another Windows user: it says so' ($script:ended -eq 1 -and $t -match 'cannot be read')
ConvertTo-SecureString $secret -AsPlainText -Force | ConvertFrom-SecureString | Set-Content "$g\secret.dpapi"
$t = Tool "$PSScriptRoot\sign.ps1" (@('-Check') + $sign); Check 'complete: ready' ($script:ended -eq 0)
$env:AZURE_CLIENT_CERTIFICATE_PATH = 'another login'; $env:STUB_SAYS = "the client says $secret"; Remove-Item "$out\stub.txt" -ErrorAction SilentlyContinue
$t = Tool "$PSScriptRoot\sign.ps1" (@($target) + $sign); $env:AZURE_CLIENT_CERTIFICATE_PATH = $null; $got = Get-Content "$out\stub.txt" -Raw
Check 'signtool gets the login in its environment, and no other one' ($got -match "AZURE_CLIENT_SECRET=$([regex]::Escape($secret))" -and $got -match 'AZURE_TENANT_ID=0000' -and $got -match 'AZURE_CLIENT_ID=5555' -and $got -notmatch 'CERTIFICATE_PATH')
Check 'the secret is on no command line and in no output' (@($got -split "`n" -match '^args' -match [regex]::Escape($secret)).Count -eq 0 -and $t -notmatch [regex]::Escape($secret) -and $t -match '\*\*\*')
Check 'it asks for SHA-256, the timestamp of Microsoft and the client' ($got -match '/fd SHA256 /tr http://timestamp\.acs\.microsoft\.com /td SHA256 /dlib \S+Dlib\.dll /dmdf \S+metadata\.json')
Check 'this PowerShell never had it' (-not (Test-Path env:AZURE_CLIENT_SECRET))
foreach ($c in @('AADSTS7000222: The provided client secret keys are expired.', 'SECRET HAS EXPIRED'), @('AADSTS7000215: Invalid client secret provided.', 'SECRET IS WRONG'), @('AADSTS700016: Application was not found', 'check ClientId'),
    @('AADSTS90002: Tenant not found', 'check TenantId'), @('Status: 403 (Forbidden)', 'Check its role')) {
    $env:STUB_SAYS = $c[0]; $t = Tool "$PSScriptRoot\sign.ps1" (@($target) + $sign); Check "answer '$($c[0].Substring(0, 14))': $($c[1])" ($script:ended -eq 1 -and $t -match $c[1])
}
Check 'after all these failures the file is as it was, and nothing is left behind' ((Is $target $u8) -and -not (Test-Path "$out\target.signing.exe"))
Check 'the secret is nowhere on the disk' (-not (@(Get-ChildItem $g -Recurse -File | Select-String -SimpleMatch $secret -List).Count))
New-Item -ItemType Directory "$out\repo\tools", "$out\repo\dist" -Force | Out-Null; Copy-Item "$PSScriptRoot\sign.ps1", "$PSScriptRoot\make-manifest.ps1" "$out\repo\tools"; Copy-Item "$PSScriptRoot\..\VERSION" "$out\repo"; [IO.File]::WriteAllBytes("$out\repo\dist\TwoFly.exe", $u8)
$t = Tool "$out\repo\tools\make-manifest.ps1" '-Signing', $g; Check 'signing is set up: no manifest for an exe that is not signed' ($script:ended -ne 0 -and -not (Test-Path "$out\repo\dist\twofly-manifest.txt"))
[IO.File]::WriteAllBytes("$out\repo\dist\TwoFly.exe", $bare); $t = Tool "$out\repo\tools\make-manifest.ps1" '-Signing', "$out\nothing"
Check 'signing is not set up: the manifest as always' ($script:ended -eq 0 -and [IO.File]::ReadAllText("$out\repo\dist\twofly-manifest.txt") -ceq "version $version`nlauncher $version $(Sha $bare) $($bare.Length) TwoFly.exe`n")

'== src\exefile.cpp: whole, cut off and damaged files'
& "$Toolchain\i686-w64-mingw32-clang.exe" -O2 -municode -mwindows -static -s "$PSScriptRoot\cod2-test-stub.c" -o "$out\small.exe" -luser32
& "$Toolchain\i686-w64-mingw32-clang++.exe" -std=c++17 -O1 -fsanitize=address "$PSScriptRoot\exefile-test.cpp" -o "$out\exefile-test.exe"
$small = Read "$out\small.exe"; $a = Signed $small; [IO.File]::WriteAllBytes("$out\a.exe", $a); [IO.File]::WriteAllBytes("$out\b.exe", (Signed ($small + $note))); [IO.File]::WriteAllBytes("$out\c.exe", $a + $note)
$path = $env:PATH; $env:PATH = "$Toolchain\..\i686-w64-mingw32\bin;$path"
$ErrorActionPreference = 'Continue'; $t = & "$out\exefile-test.exe" "$out\a.exe" "$out\b.exe" "$out\c.exe" 2>&1 | ForEach-Object { "$_" }; $e = $LASTEXITCODE; $ErrorActionPreference = 'Stop'; $env:PATH = $path
$t | Select-Object -First 40; Check 'exefile-test' ($e -eq 0 -and $t -match '^INFO')

'== the link goes to the settings'
Place 'link' ($bare + $note); $l = Go
Check 'first start: the link is in twofly.ini' ((Ini) -match "(?m)^link=$([regex]::Escape($link))\r?$" -and $l -match 'is in the settings now')
Check 'it is used, and not in the log' ($l -match 'no connection for the list' -and $l -notmatch $code -and $l -notmatch '127\.0\.0\.1:9')
if (Intact (Resolve-Path $Exe).Path) { Check 'this exe is signed: the note behind it is gone again' ((Is $x $bare) -and (Intact $x)) }
else { Check 'an exe that is not signed keeps its note' (Is $x ($bare + $note)) }
Put ($bare); $l = Go; Check 'an exe without the note still has the link' ($l -match 'no connection for the list' -and $l -notmatch $code)
Put ($bare + (Note $link2)); $null = Go; Check 'a newer copy with another link: that one counts' ((Ini) -match [regex]::Escape($link2))
Put ($bare); $null = Go @{ TWOFLY_TEST_DOWNLOAD = 'removelink' }
Check 'removed in SETTINGS, by an exe without a note: none' ((Ini) -match '(?m)^link=none\r?$' -and (Ini) -notmatch 'linkfrom')
Put ($f9); $l = Go; Check 'none stays none, also with a copy that brings a link' ((Ini) -match '(?m)^link=none\r?$' -and $l -and $l -notmatch 'for the list')
Place 'none' ($s8 + $note) 'link=none'; $l = Go; Check 'none stays none when the note goes' ((Ini) -match '(?m)^link=none\r?$' -and $l -notmatch 'for the list' -and (Is $x $s8))
Place 'own' ($bare + $note) "link=$link2"; $null = Go; Check 'a link that the player pasted stays' ((Ini) -match [regex]::Escape($link2) -and (Ini) -notmatch $code)

'== from the released 0.7.0 with a link to signed ones'
$to8 = Feed 'to8' $v8 $s8; $to9 = Feed 'to9' $v9 $s9
Place 'chain' ($old070 + $note); $l = Go @{ TWOFLY_UPDATE_URL = $to8; TWOFLY_SCREENSHOT_SECONDS = '12' }
Check '0.7.0 updates itself to the signed one' ($l -match 'start, version 0\.7\.0' -and $l -match "updated from 0\.7\.0 to $([regex]::Escape($v8))")
Check 'the note behind it is gone again: the file is the release' ($l -match 'is again as it was signed' -and (Is $x $s8))
Check 'the signature is intact' (Intact $x)
Check 'quietly: one start of 0.7.0, one of the new version' ([regex]::Matches($l, 'start, version').Count -eq 2)
Check 'the link works and is in no log' ((Ini) -match [regex]::Escape($link) -and (Last $l) -match 'no connection for the list' -and $l -notmatch $code)
$l = Go @{ TWOFLY_UPDATE_URL = $to8 }
Check 'the next start: up to date, the link works, nothing is left behind' ($l -match 'is up to date' -and $l -match 'no connection for the list' -and (Is $x $s8) -and @(Get-ChildItem "$d\app").Count -eq 1)
$l = Go @{ TWOFLY_UPDATE_URL = $to9 }
Check 'from signed to a newer signed one: exactly the release, intact, with the link' ((Is $x $s9) -and (Intact $x) -and $l -match "start, version $([regex]::Escape($v9))" -and (Last $l) -match 'no connection for the list')

'== a signed copy for friends'
Place 'friend' $f9; $l = Go @{ TWOFLY_UPDATE_URL = $to9 }
Check 'the same version as the release: up to date, untouched, one start' ($l -match 'is up to date' -and (Is $x $f9) -and [regex]::Matches($l, 'start, version').Count -eq 1)
Check 'its link is found inside the signature' ((Ini) -match [regex]::Escape($link) -and $l -match 'no connection for the list')
$l = Go @{ TWOFLY_UPDATE_URL = (Feed 'to95' ('95' + $version.Substring(1)) $s8) }
Check 'the next release replaces it by the public exe' ((Is $x $s8) -and (Intact $x))
Place 'delivered' $s8; $l = Go @{ TWOFLY_UPDATE_URL = $to9; OneDrive = $d } {
    for ($i = 0; $i -lt 100 -and (Log) -notmatch 'waiting up to 5 s'; $i++) { Start-Sleep -Milliseconds 50 }
    Move-Item $x "$d\app\running.exe"; [IO.File]::WriteAllBytes($x, $f9)
}
Check 'the sync brings it during an update: started, not written over' ($l -match 'after waiting for the sync: nothing written' -and (Is $x $f9) -and $l -match "start, version $([regex]::Escape($v9))")
Place 'conflict' $s9; "$v8 $(Sha $s8) $($s8.Length)" | ForEach-Object { New-Item -ItemType Directory "$d\data\cache" -Force | Out-Null; [IO.File]::WriteAllText("$d\data\cache\twofly-releases.txt", "$_`n") }
[IO.File]::WriteAllBytes("$d\app\TwoFly-PC1.exe", $s8); [IO.File]::WriteAllBytes("$d\app\TwoFly-PC2.exe", $s8 + $note); [IO.File]::WriteAllBytes("$d\app\TwoFly-PC3.exe", $f9); [IO.File]::WriteAllBytes("$d\app\TwoFly-PC4.exe", $u8)
$l = Go @{ TWOFLY_UPDATE_URL = $to9 }; $bin = @(FromBin)
Check 'OneDrive conflict copies: the releases go to the bin, with or without a note' ($bin.Count -eq 2 -and -not (Test-Path "$d\app\TwoFly-PC1.exe") -and -not (Test-Path "$d\app\TwoFly-PC2.exe"))
Check 'a signed copy with a note and an unknown exe stay, and the log says so' ((Is "$d\app\TwoFly-PC3.exe" $f9) -and (Is "$d\app\TwoFly-PC4.exe" $u8) -and [regex]::Matches($l, 'left alone').Count -eq 2)

'== what cannot be written waits'
Place 'ini' ($s8 + $note) 'other=1'; Set-ItemProperty "$d\data\twofly.ini" IsReadOnly $true
$l = Go; Check 'twofly.ini cannot be written: the note stays, the link works' ((Is $x ($s8 + $note)) -and $l -match 'cannot be saved' -and $l -match 'no connection for the list')
$l = Go @{ TWOFLY_UPDATE_URL = $to9 }; Check 'and it goes along with an update' ((Is $x ($s9 + $note)) -and (Last $l) -match 'no connection for the list')
Set-ItemProperty "$d\data\twofly.ini" IsReadOnly $false
$l = Go; Check 'writable again: the link is in the settings, the signature is intact' ((Ini) -match [regex]::Escape($link) -and (Is $x $s9) -and (Intact $x) -and $l -notmatch $code)
Place 'folder' ($s8 + $note); icacls "$d\app" /deny "${me}:(WD,AD,DC)" | Out-Null
$l = Go; Check 'a read-only folder: left as it is, TwoFly runs' ((Is $x ($s8 + $note)) -and $l -match 'the folder cannot be written: next start' -and $l -match 'no connection for the list')
icacls "$d\app" /remove:d $me | Out-Null
$null = Go; Check 'writable again: put right' ((Is $x $s8) -and (Intact $x))
Place 'sync' ($s8 + $note)
$l = Go @{ OneDrive = $d; TWOFLY_TEST_SYNCPENDING = '1' }; Check 'the sync is busy with the file: left as it is' ((Is $x ($s8 + $note)) -and $l -match 'the sync is still busy: next start')
$l = Go @{ OneDrive = $d }; Check 'the sync is done: put right' ((Is $x $s8) -and (Intact $x))

'== killed in the middle'
foreach ($step in 'update-written', 'update-linked') {
    Place "kill-$step" ($s8 + $note); $null = Go @{ TWOFLY_TEST_FAILAT = "!$step" }
    $left = Test-Path "$x.new"; $there = Is $x ($s8 + $note)
    $null = Go; Check "$step`: there was a whole TwoFly.exe, and the next start puts it right" ($left -and $there -and (Is $x $s8) -and -not (Test-Path "$x.new"))
}
Place 'kill-update' $s8 "link=$link"; $null = Go @{ TWOFLY_TEST_FAILAT = '!update-linked'; TWOFLY_UPDATE_URL = $to9 }
$there = Is $x $s8; $null = Go @{ TWOFLY_UPDATE_URL = $to9 }; Check 'the same during an update' ($there -and (Is $x $s9))
Place 'nolink' ($s8 + $note); $null = Go @{ TWOFLY_TEST_FAILAT = 'nolink' }; Check 'a disk without hard links: the exe is renamed, as before' ((Is $x $s8) -and (Is "$x.old" ($s8 + $note)))
Place 'kill-nolink' ($s8 + $note); $null = Go @{ TWOFLY_TEST_FAILAT = 'nolink!update-moved' }
Check 'killed there between its two renames: no TwoFly.exe, but the old and the new one are both whole' (-not (Test-Path $x) -and (Is "$x.old" ($s8 + $note)) -and (Is "$x.new" $s8))

$leak = @(Get-ChildItem $out -Recurse -File -Include *.log, *.txt | Select-String -SimpleMatch $code -List)
Check 'the link is in no log of all these starts' ($leak.Count -eq 0)
Check 'no certificate store has changed after all of it' ((& $stores) -eq $before)
"$($script:passed) passed, $($script:failed) failed"
if ($script:failed) { "FAILED, see $out"; exit 1 }
Clean
'ALL PASSED'
