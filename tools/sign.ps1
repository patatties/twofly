# Signs files with Azure Artifact Signing and checks the result. The last step before the manifest: whatever is written to an exe
# after this breaks its signature. A file is replaced only when its signed copy is right, so a failure leaves it as it was.
#   powershell -ExecutionPolicy Bypass -File tools\sign.ps1 <file> [<file> ...]
#   ... tools\sign.ps1 -Check              is signing set up on this PC? And what is missing
#   ... tools\sign.ps1 -Verify <file>...   signed by a certificate that Windows trusts, with a timestamp, nothing changed since
#   ... tools\sign.ps1 -TestPfx <file.pfx> [-TestPassword <text>] <file>...   for tests, with a certificate that nobody trusts
# Exit code 0 = right, 3 = signing is not set up on this PC (nothing was done), 1 = failed, or something is missing. It counts as set
# up as soon as metadata.json has a CertificateProfileName: fill that in last.
#
# The account, the login and the client of Microsoft are in the folder -Signing, outside this repo (its README.md says how): never
# put a name or an id of them here. The login is an app registration that may only sign. Its secret is encrypted for this Windows
# user; it is decrypted in memory and only signtool gets it, in its environment. Nothing goes into a certificate store.
# The certificates of Artifact Signing live for days: only the timestamp keeps a signature valid after that, so a file without
# one is a failure.
param([Parameter(Position = 0, ValueFromRemainingArguments = $true)][string[]]$Files, [switch]$Check, [switch]$Verify,
    [string]$TestPfx = '', [string]$TestPassword = '', [string]$Signing = 'C:\DEV\GamesDev\_tools\signing',
    [string]$SignTool = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe")
$ErrorActionPreference = 'Stop'
$dlib = "$Signing\client\bin\x64\Azure.CodeSigning.Dlib.dll"; $meta = "$Signing\metadata.json"; $app = "$Signing\app.json"; $locked = "$Signing\secret.dpapi"
$ask = "run $Signing\save-secret.ps1"

function Read-Json([string]$file) { try { Get-Content -LiteralPath $file -Raw | ConvertFrom-Json } catch { $null } }
function Secret {  # a SecureString, or nothing when this Windows user cannot decrypt it
    try { (Get-Content -LiteralPath $locked -Raw).Trim() | ConvertTo-SecureString } catch { $null }
}
function Missing {  # what still has to be done before the first signature
    if (-not (Test-Path -LiteralPath $SignTool)) { "signtool is not there: $SignTool" }
    if ($TestPfx) { if (-not (Test-Path -LiteralPath $TestPfx)) { "no such file: $TestPfx" }; return }
    if (-not (Test-Path -LiteralPath $dlib)) { "the client of Microsoft is not there: $dlib" }
    if (-not (Test-Path -LiteralPath $meta)) { "no $meta (copy metadata.sample.json and fill in CertificateProfileName)" }
    elseif (-not ($m = Read-Json $meta)) { "$meta is not valid JSON" }
    else {
        foreach ($k in 'CodeSigningAccountName', 'CertificateProfileName') { if (-not "$($m.$k)".Trim() -or "$($m.$k)" -match '[<>]') { "$k is empty in $meta" } }
        if ("$($m.Endpoint)" -notmatch '^https://[a-z0-9]+\.codesigning\.azure\.net/?$') { "Endpoint in $meta is not an address of Artifact Signing (https://<region>.codesigning.azure.net, the region of the account)" }
    }
    if (-not (Test-Path -LiteralPath $app)) { "no $app (copy app.sample.json and fill in the two ids)" }
    elseif (-not ($a = Read-Json $app)) { "$app is not valid JSON" }
    else { foreach ($k in 'TenantId', 'ClientId') { if ("$($a.$k)" -notmatch '^[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}$') { "$k in $app is empty or not an id" } } }
    if (-not (Test-Path -LiteralPath $locked)) { "the client secret is missing: $ask" }
    elseif (-not (Secret)) { "the client secret cannot be read, it was saved by another Windows user or on another PC: $ask" }
}
function Wrong([string]$file) {  # '' = the signature is right
    $s = Get-AuthenticodeSignature -LiteralPath $file
    if ($s.Status -in 'NotSigned', 'HashMismatch', 'NotSupportedFileFormat', 'Incompatible' -or -not $s.SignerCertificate) { return "its signature is not there or broken ($($s.Status))" }
    if (-not $s.TimeStamperCertificate) { return 'it has no timestamp: the signature would be worth nothing within days' }
    if ($TestPfx) { return '' }  # nobody trusts that certificate; the rest counts
    if ($s.Status -ne 'Valid') { return "$($s.Status): $($s.StatusMessage)" }
    $r = Run @('verify', '/pa', '/all', '/tw', $file) $false
    if ($r.code) { "signtool verify: $($r.text)" } else { '' }
}
function Run([string[]]$words, [bool]$login) {  # signtool; only this process gets the login
    $i = New-Object Diagnostics.ProcessStartInfo $SignTool, (($words | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' ')
    $i.UseShellExecute = $false; $i.CreateNoWindow = $true; $i.RedirectStandardOutput = $i.RedirectStandardError = $true
    foreach ($k in @($i.EnvironmentVariables.Keys)) { if ($k -like 'AZURE_*') { $i.EnvironmentVariables.Remove($k) } }  # no other login by accident
    $plain = ''
    if ($login) {
        $a = Read-Json $app; $b = [Runtime.InteropServices.Marshal]::SecureStringToBSTR((Secret))
        try { $plain = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($b) } finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($b) }
        $i.EnvironmentVariables['AZURE_TENANT_ID'] = $a.TenantId; $i.EnvironmentVariables['AZURE_CLIENT_ID'] = $a.ClientId
        $i.EnvironmentVariables['AZURE_CLIENT_SECRET'] = $plain
        if (Test-Path "$Signing\dotnet") { $i.EnvironmentVariables['DOTNET_ROOT'] = "$Signing\dotnet" }
    }
    $p = [Diagnostics.Process]::Start($i)
    $out = $p.StandardOutput.ReadToEndAsync(); $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit(300000)) { $p.Kill(); return @{ code = 1; text = 'no answer within 5 minutes' } }
    $text = "$($out.Result)`r`n$($err.Result)".Trim()
    if ($plain) { $text = $text.Replace($plain, '***') }
    $text = ($text -split '\r?\n' | Where-Object { $_ -notmatch '^\s+(at |--- End of)' }) -join "`r`n"  # not the inside of the client
    @{ code = $p.ExitCode; text = $text }
}
function Why([string]$text) {  # what to do about an answer of Azure; '' = something else
    if ($text -match 'AADSTS7000222') { return "THE CLIENT SECRET HAS EXPIRED. Make a new one in the app registration, then $ask" }
    if ($text -match 'AADSTS7000215') { return "THE CLIENT SECRET IS WRONG. Take the Value of the secret, not its Secret ID, and $ask" }
    if ($text -match 'AADSTS700016') { return "Azure does not know this app: check ClientId and TenantId in $app" }
    if ($text -match 'AADSTS90002|AADSTS900023') { return "Azure does not know this tenant: check TenantId in $app" }
    if ($text -match 'AADSTS\d+') { return "Azure refuses the login ($($Matches[0]))" }
    if ($text -match '\b403\b|Forbidden') { return "Azure knows the app but does not let it sign. Check its role (Artifact Signing Certificate Profile Signer), and Endpoint and both names in $meta" }
    if ($text -match 'No connection could be made|No such host|actively refused') { return 'No connection to Azure: check the internet and try again' }
    ''
}

if ($Verify) {
    $bad = 0
    foreach ($f in $Files) { $w = Wrong (Resolve-Path -LiteralPath $f).Path; if ($w) { $bad++; "NOT RIGHT: $f, $w" } else { "signed and right: $f" } }
    exit [int]($bad -gt 0 -or -not $Files)
}
$missing = @(Missing)
if ($missing) {
    $m = if (Test-Path -LiteralPath $meta) { Read-Json $meta } else { @{} }
    $never = -not $TestPfx -and $null -ne $m -and -not "$($m.CertificateProfileName)".Trim()
    if ($never) { 'SIGNING IS NOT SET UP on this PC, nothing was signed. Still to do:' } else { 'SIGNING CANNOT WORK, nothing was signed:' }
    $missing | ForEach-Object { "  - $_" }
    exit $(if ($never) { 3 } else { 1 })
}
if ($Check) { 'signing is set up'; exit 0 }
if (-not $Files) { 'which files?'; exit 1 }
$how = if ($TestPfx) { @('/f', $TestPfx) + $(if ($TestPassword) { '/p', $TestPassword }) } else { '/dlib', $dlib, '/dmdf', $meta }
foreach ($f in @($Files | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })) {
    $copy = Join-Path (Split-Path $f) ([IO.Path]::GetFileNameWithoutExtension($f) + '.signing' + [IO.Path]::GetExtension($f))
    for ($try = 1; $try -le 3; $try++) {  # the timestamp server can be busy
        if ($try -gt 1) { Start-Sleep (5 * $try) }
        Copy-Item -LiteralPath $f $copy -Force
        $r = Run (@('sign', '/v', '/fd', 'SHA256', '/tr', 'http://timestamp.acs.microsoft.com', '/td', 'SHA256') + $how + $copy) (-not $TestPfx)
        $why = if ($r.code) { Why $r.text } else { '' }
        $w = if ($why) { $why } elseif ($r.code) { "signtool ended with $($r.code)" } else { Wrong $copy }
        if (-not $w -or $why) { break }  # asking again does not help against a refusal
    }
    if ($w) {
        Remove-Item -LiteralPath $copy -Force -ErrorAction SilentlyContinue
        "SIGNING FAILED, $f is as it was. $w"
        if ($r.code) { '--- signtool:'; $r.text }
        exit 1
    }
    Move-Item -LiteralPath $copy $f -Force
    "signed: $f"
    "  $((Get-Item -LiteralPath $f).Length) bytes, sha256 $((Get-FileHash -Algorithm SHA256 -LiteralPath $f).Hash.ToLower())"
    "  by $((Get-AuthenticodeSignature -LiteralPath $f).SignerCertificate.Subject)$(if ($TestPfx) { ' (TEST: nobody trusts this certificate)' })"
}
exit 0
