# The tests of TwoFly. One native program (tests\) holds the sources of TwoFly and starts its cases side by side, on a desktop that
# nobody sees, below normal priority, in %LOCALAPPDATA%\Temp\twofly-tests. Nothing outside this PC is asked.
#   powershell -ExecutionPolicy Bypass -File tools\test.ps1                what a normal change needs
#   ... tools\test.ps1 -All [-Exe dist\TwoFly.exe]                         everything: also the real TwoFly.exe and tools\sign.ps1
#   ... tools\test.ps1 -Only <part of a name>[,<part>]                     only those; -List shows the names
# -Details shows every check, -Keep leaves the files of the tests. Ends with ALL PASSED and exit code 0, or not.
# -Asan: the same tests with AddressSanitizer (slower): memory that is used after it was freed, or past its end. Reports: build\asan\report.*
param([switch]$All, [string]$Only = '', [switch]$List, [string]$Exe = '', [string]$Toolchain = $env:TWOFLY_TOOLCHAIN, [switch]$BuildOnly, [switch]$Keep, [switch]$Details, [switch]$Asan, [int]$Jobs = 0)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$watch = [Diagnostics.Stopwatch]::StartNew()
if (-not $Toolchain) {
    foreach ($c in 'C:\DEV\GamesDev\_tools\llvm-mingw\bin', "$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin') {
        if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break }
    }
}
if (-not $Toolchain) { throw 'llvm-mingw not found: pass -Toolchain <path to its bin folder>' }
$cxx = "$Toolchain\i686-w64-mingw32-clang++.exe"
$out = "$root\build\$(if ($Asan) { 'asan' } else { 'tests' })"
[void][IO.Directory]::CreateDirectory($out)

# Only what changed is compiled, all of it at the same time. An .o is good while it is newer than every file in its .d.
function Newer([string]$target, [string[]]$from) {
    if (-not [IO.File]::Exists($target)) { return $true }
    $t = [IO.File]::GetLastWriteTimeUtc($target)
    foreach ($f in $from) { if ([IO.File]::GetLastWriteTimeUtc($f) -gt $t -or -not [IO.File]::Exists($f)) { return $true } }
    $false
}
function Depends([string]$d) {
    if (-not [IO.File]::Exists($d)) { return @('?') }
    $text = [IO.File]::ReadAllText($d) -replace '\\\r?\n', ' '
    @(($text.Substring($text.IndexOf(': ') + 2) -split '(?<!\\)\s+') | Where-Object { $_ } | ForEach-Object { $_.Replace('\ ', ' ') })
}
function Launch([string]$file, [string]$words) {
    $i = New-Object Diagnostics.ProcessStartInfo $file, $words
    $i.UseShellExecute = $false; $i.CreateNoWindow = $true; $i.RedirectStandardError = $true; $i.WorkingDirectory = $root
    $p = [Diagnostics.Process]::Start($i)
    try { $p.PriorityClass = 'BelowNormal' } catch { }
    @{ p = $p; err = $p.StandardError.ReadToEndAsync() }
}
function Finish($jobs) {
    $bad = $false
    foreach ($j in $jobs) { $j.p.WaitForExit(); $t = $j.err.Result; if ($t) { Write-Host $t }; if ($j.p.ExitCode) { $bad = $true } }
    if ($bad) { Write-Host 'THE TESTS CANNOT BE BUILT'; exit 1 }
}
$version = [IO.File]::ReadAllText("$root\VERSION").Trim()
$flags = "-std=c++17 -municode -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -Wall -Wno-unused-function -DTFT_VERSION=\`"$version\`" -I tests -MMD"
if ($Asan) { $flags += ' -fsanitize=address -fno-omit-frame-pointer -gline-tables-only' }
$jobs_ = @(); $objects = @()
foreach ($f in [IO.Directory]::GetFiles("$root\src", '*.cpp') + [IO.Directory]::GetFiles("$root\tests", '*.cpp')) {
    $name = [IO.Path]::GetFileNameWithoutExtension($f); $src = $f -like "$root\src\*"
    if ($src -and $name -eq 'main') { continue }  # it is in tests\app.cpp
    $o = "$out\$(if ($src) { 'src' } else { 'tests' })-$name.o"; $objects += "`"$o`""
    if (-not (Newer $o (@("$root\VERSION", $PSCommandPath) + @(Depends ($o -replace 'o$', 'd') | ForEach-Object { [IO.Path]::Combine($root, $_) })))) { continue }
    $shim = if ($src -or $name -eq 'app') { '-include tests/shim.h' } else { '' }
    $jobs_ += Launch $cxx "$flags -O1 $shim -c `"$f`" -o `"$o`""
}
if (Newer "$out\stub.exe" "$PSScriptRoot\cod2-test-stub.c", "$root\tests\stub.rc") {
    & "$Toolchain\i686-w64-mingw32-windres.exe" -O coff -o "$out\stub.res.o" "$root\tests\stub.rc"
    $jobs_ += Launch "$Toolchain\i686-w64-mingw32-clang.exe" "-O2 -municode -mwindows -static -s `"$PSScriptRoot\cod2-test-stub.c`" `"$out\stub.res.o`" -o `"$out\stub.exe`" -luser32"
}
if (Newer "$out\twofly.res.o" ([IO.Directory]::GetFiles("$root\res") + "$root\VERSION")) {
    $v = $version -replace '-.*$', '' -split '\.'
    [IO.File]::WriteAllText("$out\version.h", "#define TF_VER_MAJOR $($v[0])`n#define TF_VER_MINOR $($v[1])`n#define TF_VER_PATCH $($v[2])`n#define TF_VER_STRING `"$version`"`n")
    & "$Toolchain\i686-w64-mingw32-windres.exe" -I "$root\res" -I $out -O coff -o "$out\twofly.res.o" "$root\res\twofly.rc"
}
if ($Asan) {
    $env:PATH = "$Toolchain\..\i686-w64-mingw32\bin;$env:PATH"
    [IO.Directory]::GetFiles($out, 'report.*') | ForEach-Object { [IO.File]::Delete($_) }
    $env:ASAN_OPTIONS = "log_path='$($out.Replace('\', '/'))/report':abort_on_error=0:exitcode=99:symbolize=0"
    $env:TFT_LINGER = '400'
}
if ($All) {
    if (Newer "$out\exefile-test.exe" "$PSScriptRoot\exefile-test.cpp", "$root\src\exefile.cpp", "$root\src\exefile.h") {
        $jobs_ += Launch $cxx "-std=c++17 -O1 -fsanitize=address `"$PSScriptRoot\exefile-test.cpp`" -o `"$out\exefile-test.exe`""
    }
    $env:PATH = "$Toolchain\..\i686-w64-mingw32\bin;$env:PATH"; $env:TFT_ASAN = "$out\exefile-test.exe"
}
Finish $jobs_
$program = "$out\twofly-tests.exe"
# There are hundreds of starts: a DLL is loaded when it is needed.
$lazy = ('winhttp', 'dwmapi', 'uxtheme', 'comctl32', 'ole32', 'shell32', 'crypt32', 'bcrypt', 'version', 'imm32', 'winmm', 'ws2_32' | ForEach-Object { "-Wl,-Xlink=-delayload:$_.dll" }) -join ' '
if (Newer $program (@($objects | ForEach-Object { $_.Trim('"') }) + "$out\twofly.res.o")) {
    $how = if ($Asan) { "-municode -fsanitize=address" } else { "-municode -static -s $lazy" }
    Finish @(Launch $cxx "$how $($objects -join ' ') `"$out\twofly.res.o`" -o `"$program`" -lwinhttp -lws2_32 -lbcrypt -lshlwapi -lshell32 -lole32 -ldwmapi -luxtheme -lcomctl32 -lgdi32 -luser32 -luuid -lversion -lwinmm -lcrypt32 -limm32 -lpsapi -ldelayimp")
}
if ($jobs_) { Write-Host "built in $([Math]::Round($watch.Elapsed.TotalSeconds, 1)) s" }
if ($BuildOnly) { exit 0 }

$words = @('--tools', $PSScriptRoot)
if ($Keep) { $words += "--keep" }
if ($Details) { $words += "--verbose" }
if ($Jobs) { $words += "--jobs", $Jobs }
if ($All) { $words += '--all' }
if ($List) { $words += '--list' }
foreach ($o in $Only -split ',') { if ($o) { $words += '--only', $o } }
if (-not $Exe) { $Exe = "$root\dist\TwoFly.exe" }
if ([IO.File]::Exists($Exe)) { $words += '--exe', (Resolve-Path $Exe).Path }
elseif ($All) { throw "$Exe is not there: tools\build.ps1 first" }
& $program @words
$code = $LASTEXITCODE
if ($Asan) {
    $reports = [IO.Directory]::GetFiles($out, 'report.*')
    Write-Host "$($reports.Count) reports of AddressSanitizer$(if ($reports) { ': ' + $out + '\report.*' })"
    if ($reports) { $code = 1 }
}
if (-not $List) { Write-Host "$([Math]::Round($watch.Elapsed.TotalSeconds, 1)) s in all" }
exit $code
