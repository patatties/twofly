# tools\sign.ps1 and tools\make-manifest.ps1, the real signtool, and src\exefile.cpp on what signtool writes. Part of
# tools\test.ps1 -All (tests\test-update.cpp starts it). Nothing goes over the network: the certificate is made here and thrown away,
# none goes into a store, and signtool is called by way of a stand-in that leaves the timestamp out. That Microsoft answers with a
# timestamp is what sign.ps1 looks at itself, at every release.
#   powershell -ExecutionPolicy Bypass -File tools\test-sign.ps1 -Exe <TwoFly.exe> -Out <folder> -Small <small.exe> -Asan <exefile-test.exe>
param([string]$Exe, [string]$Out, [string]$Small, [string]$Asan)
$ErrorActionPreference = 'Stop'
function Check([string]$what, $ok, $seen = '') { if ($ok) { "PASS $what" } else { "FAIL $what"; "$seen" -split "`n" | ForEach-Object { "     | $_" } } }
function Start-Sleep { }  # sign.ps1 waits before it asks a timestamp server again
function Read([string]$f) { , [IO.File]::ReadAllBytes($f) }
function Sha([byte[]]$b) { -join ([Security.Cryptography.SHA256]::Create().ComputeHash($b) | ForEach-Object { $_.ToString('x2') }) }
function Note([string]$text) { $b = New-Object byte[] 512; $t = [Text.Encoding]::ASCII.GetBytes("`nTWOFLY-NOTE-1`n$text"); [Array]::Copy($t, $b, $t.Length); , $b }
function Status([string]$f) { (Microsoft.PowerShell.Security\Get-AuthenticodeSignature -LiteralPath $f).Status }
function Tool([string]$name, [hashtable]$named = @{}, [string[]]$files = @()) {  # in this process; its text, and $script:ended
    $global:LASTEXITCODE = 0; $script:ended = 1
    try { $t = & "$PSScriptRoot\$name" @named @files 2>&1 | Out-String; $script:ended = $global:LASTEXITCODE } catch { $t = "$_" }
    $t
}
$real = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"
[void][IO.Directory]::CreateDirectory("$Out\client\bin\x64"); [IO.File]::WriteAllText("$Out\client\bin\x64\Azure.CodeSigning.Dlib.dll", 'x')
Add-Type -OutputType ConsoleApplication -OutputAssembly "$Out\signtool.exe" -TypeDefinition @"
using System; using System.IO; using System.Collections; using System.Collections.Generic; using System.Diagnostics;
class P { static int Main(string[] a) {
  var w = new StringWriter(); w.WriteLine("args " + string.Join(" ", a));
  foreach (DictionaryEntry e in Environment.GetEnvironmentVariables()) if (e.Key.ToString().StartsWith("AZURE_")) w.WriteLine(e.Key + "=" + e.Value);
  File.AppendAllText(Environment.GetEnvironmentVariable("STUB_LOG"), w.ToString());
  string real = Environment.GetEnvironmentVariable("STUB_REAL");
  if (string.IsNullOrEmpty(real)) { Console.Error.WriteLine(Environment.GetEnvironmentVariable("STUB_SAYS")); return 1; }
  var l = new List<string>(); for (int i = 0; i < a.Length; i++) { if (a[i] == "/tr" || a[i] == "/td") i++; else l.Add("\"" + a[i] + "\""); }
  var s = new ProcessStartInfo(real, string.Join(" ", l)); s.UseShellExecute = false; s.CreateNoWindow = true;
  var p = Process.Start(s); p.WaitForExit(); return p.ExitCode; } }
"@
$stores = { (Get-ChildItem Cert:\CurrentUser -Recurse).Count, (Get-ChildItem Cert:\LocalMachine -Recurse).Count -join '/' }; $before = & $stores
$q = New-Object Security.Cryptography.X509Certificates.CertificateRequest 'CN=TwoFly test only', (New-Object Security.Cryptography.RSACng 2048), ([Security.Cryptography.HashAlgorithmName]::SHA256), ([Security.Cryptography.RSASignaturePadding]::Pkcs1)
$use = New-Object Security.Cryptography.OidCollection; $null = $use.Add((New-Object Security.Cryptography.Oid '1.3.6.1.5.5.7.3.3'))
$q.CertificateExtensions.Add((New-Object Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension $use, $true))
[IO.File]::WriteAllBytes("$Out\test.pfx", $q.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(3)).Export('Pfx', 'test'))
$env:STUB_LOG = "$Out\stub.txt"; $env:STUB_REAL = $real; $env:STUB_SAYS = 'x'
$test = @{ TestPfx = "$Out\test.pfx"; TestPassword = 'test'; SignTool = "$Out\signtool.exe" }

$bare = Read $Exe; $note = Note 'http://127.0.0.1:9/#SIGN-TEST-CODE-1234'; $x = "$Out\x.exe"
[IO.File]::WriteAllBytes($x, $bare)
$t = Tool 'sign.ps1' $test $x
Check 'without a timestamp: refused, the file is as it was, nothing is left behind' ($script:ended -eq 1 -and $t -match 'no timestamp' -and (Sha (Read $x)) -eq (Sha $bare) -and -not (Test-Path "$Out\x.signing.exe")) $t
function Get-AuthenticodeSignature { param([string]$LiteralPath)  # from here on as if there is a timestamp
    $s = Microsoft.PowerShell.Security\Get-AuthenticodeSignature -LiteralPath $LiteralPath
    [pscustomobject]@{ Status = $s.Status; StatusMessage = $s.StatusMessage; SignerCertificate = $s.SignerCertificate; TimeStamperCertificate = $s.SignerCertificate }
}
$t = Tool 'sign.ps1' $test $x
Check 'signed, and intact' ($script:ended -eq 0 -and (Status $x) -notin 'HashMismatch', 'NotSigned' -and $t -match [regex]::Escape((Sha (Read $x)))) $t
$t = Tool 'sign.ps1' @{ Verify = $true; SignTool = "$Out\signtool.exe" } $x
Check '-Verify refuses a certificate that Windows does not trust' ($script:ended -eq 1) $t
$a, $b, $c = "$Out\a.exe", "$Out\b.exe", "$Out\c.exe"; $s = Read $Small
[IO.File]::WriteAllBytes($a, $s); [IO.File]::WriteAllBytes($b, $s + $note); $t = Tool 'sign.ps1' $test $a, $b; [IO.File]::WriteAllBytes($c, (Read $a) + $note)
Check 'intact with the note inside the signature, not with a note after it' ($script:ended -eq 0 -and (Status $b) -notin 'HashMismatch', 'NotSigned' -and (Status $c) -in 'HashMismatch', 'NotSigned') "$t $(Status $b) $(Status $c)"
$ErrorActionPreference = 'Continue'; $t = & $Asan $a $b $c 2>&1 | Out-String; $e = $LASTEXITCODE; $ErrorActionPreference = 'Stop'
Check 'exefile.cpp reads what signtool wrote, whole, cut off and damaged, and no byte outside it (AddressSanitizer)' ($e -eq 0 -and $t -match '(?m)^INFO') $t
Check 'no certificate store has changed' ((& $stores) -eq $before)

$env:STUB_REAL = ''; $secret = 'Made~Up.Secret-0123456789'; $target = "$Out\target.exe"; [IO.File]::WriteAllBytes($target, $bare)
$at = @{ Signing = $Out; SignTool = "$Out\signtool.exe" }; $look = $at + @{ Check = $true }
$t = Tool 'sign.ps1' $at $target; Check 'not set up: it says so, exit 3' ($script:ended -eq 3 -and $t -match 'NOT SET UP') $t
'{"TenantId":"00000000-1111-2222-3333-444444444444","ClientId":"55555555-1111-2222-3333-444444444444"}' | Set-Content "$Out\app.json"
$t = Tool 'sign.ps1' $look; Check 'the app is known, the account not yet: still not set up, exit 3' ($script:ended -eq 3) $t
$meta = '{"Endpoint":"https://weu.codesigning.azure.net","CodeSigningAccountName":"made-up","CertificateProfileName":"' 
"$meta`"}" | Set-Content "$Out\metadata.json"
$t = Tool 'sign.ps1' $look; Check 'there is no certificate profile yet: the same' ($script:ended -eq 3 -and $t -match 'CertificateProfileName is empty') $t
"${meta}made-up`"}" | Set-Content "$Out\metadata.json"
$t = Tool 'sign.ps1' $at $target; Check 'the secret is missing: it says so, exit 1' ($script:ended -eq 1 -and $t -match 'secret is missing') $t
'01000000d08c9ddf0115d1118c7a00c04fc297eb00' | Set-Content "$Out\secret.dpapi"
$t = Tool 'sign.ps1' $at $target; Check 'a secret of another Windows user: it says so' ($script:ended -eq 1 -and $t -match 'cannot be read') $t
ConvertTo-SecureString $secret -AsPlainText -Force | ConvertFrom-SecureString | Set-Content "$Out\secret.dpapi"
$t = Tool 'sign.ps1' $look; Check 'complete: ready' ($script:ended -eq 0) $t
$env:AZURE_CLIENT_CERTIFICATE_PATH = 'another login'; $env:STUB_SAYS = "the client says $secret"; Remove-Item "$Out\stub.txt"
$t = Tool 'sign.ps1' $at $target; $env:AZURE_CLIENT_CERTIFICATE_PATH = $null; $got = Get-Content "$Out\stub.txt" -Raw
Check 'signtool gets the login in its environment, and no other one' ($got -match "AZURE_CLIENT_SECRET=$([regex]::Escape($secret))" -and $got -match 'AZURE_TENANT_ID=0000' -and $got -match 'AZURE_CLIENT_ID=5555' -and $got -notmatch 'CERTIFICATE_PATH')
Check 'the secret is on no command line and in no output' (@($got -split "`n" -match '^args' -match [regex]::Escape($secret)).Count -eq 0 -and $t -notmatch [regex]::Escape($secret) -and $t -match '\*\*\*')
Check 'it asks for SHA-256, the timestamp of Microsoft and the client' ($got -match '/fd SHA256 /tr http://timestamp\.acs\.microsoft\.com /td SHA256 /dlib \S+Dlib\.dll /dmdf \S+metadata\.json') $got.Replace($secret, '***')
Check 'this PowerShell never had it' (-not (Test-Path env:AZURE_CLIENT_SECRET))
foreach ($c in @('AADSTS7000222: The provided client secret keys are expired.', 'SECRET HAS EXPIRED'), @('AADSTS7000215: Invalid client secret provided.', 'SECRET IS WRONG'), @('AADSTS700016: Application was not found', 'check ClientId'),
    @('AADSTS90002: Tenant not found', 'check TenantId'), @('Status: 403 (Forbidden)', 'Check its role')) {
    $env:STUB_SAYS = $c[0]; $t = Tool 'sign.ps1' $at $target; Check "answer '$($c[0].Substring(0, 14))': $($c[1])" ($script:ended -eq 1 -and $t -match $c[1]) $t
}
Check 'after all these failures the file is as it was, and nothing is left behind' ((Sha (Read $target)) -eq (Sha $bare) -and -not (Test-Path "$Out\target.signing.exe"))
Check 'the secret is nowhere on the disk' (-not (@(Get-ChildItem $Out -Recurse -File -Exclude stub.txt | Select-String -SimpleMatch $secret -List).Count))
$repo = "$Out\repo"; [void][IO.Directory]::CreateDirectory("$repo\tools"); [void][IO.Directory]::CreateDirectory("$repo\dist")
Copy-Item "$PSScriptRoot\sign.ps1", "$PSScriptRoot\make-manifest.ps1" "$repo\tools"; Copy-Item "$PSScriptRoot\..\VERSION" $repo; [IO.File]::WriteAllBytes("$repo\dist\TwoFly.exe", $s)
function Manifest([string]$signing) { $ErrorActionPreference = 'Continue'; & powershell -NoProfile -ExecutionPolicy Bypass -File "$repo\tools\make-manifest.ps1" -Signing $signing 2>&1 | Out-String; $script:ended = $LASTEXITCODE }
$t = Manifest $Out; Check 'signing is set up: no manifest for an exe that is not signed' ($script:ended -ne 0 -and -not (Test-Path "$repo\dist\twofly-manifest.txt")) $t
$t = Manifest "$Out\nothing"; $version = (Get-Content "$repo\VERSION" -Raw).Trim()
Check 'signing is not set up: the manifest as always' ($script:ended -eq 0 -and [IO.File]::ReadAllText("$repo\dist\twofly-manifest.txt") -ceq "version $version`nlauncher $version $(Sha $s) $($s.Length) TwoFly.exe`n") $t
