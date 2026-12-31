# Builds dist\TwoFly.exe (32-bit, statically linked) with llvm-mingw.
# Usage: powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-Toolchain <llvm-mingw\bin>]
param([string]$Toolchain = $env:TWOFLY_TOOLCHAIN)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Toolchain) {
    foreach ($c in @("$env:USERPROFILE\Downloads\FIFA 98\mod\tools\llvm-mingw\bin", 'C:\llvm-mingw\bin')) {
        if (Test-Path "$c\i686-w64-mingw32-clang++.exe") { $Toolchain = $c; break }
    }
}
if (-not $Toolchain) { throw 'llvm-mingw not found: pass -Toolchain <path to its bin folder>' }
$cxx = Join-Path $Toolchain 'i686-w64-mingw32-clang++.exe'
$rc = Join-Path $Toolchain 'i686-w64-mingw32-windres.exe'
$version = (Get-Content "$root\VERSION" -Raw).Trim()
$parts = ($version -replace '-.*$', '').Split('.')
New-Item -ItemType Directory -Force "$root\build", "$root\dist" | Out-Null
if (-not (Test-Path "$root\res\twofly.ico")) { & "$PSScriptRoot\make-icon.ps1" }

@"
#define TF_VER_MAJOR $($parts[0])
#define TF_VER_MINOR $($parts[1])
#define TF_VER_PATCH $($parts[2])
#define TF_VER_STRING "$version"
#define TWOFLY_VERSION "$version"
"@ | Set-Content "$root\build\version.h" -Encoding ascii
& $rc -I "$root\res" -I "$root\build" -O coff -o "$root\build\twofly.res.o" "$root\res\twofly.rc"
if ($LASTEXITCODE) { throw 'windres failed' }

$src = Get-ChildItem "$root\src\*.cpp" | ForEach-Object { $_.FullName }
& $cxx -std=c++17 -O2 -municode -mwindows -static -s -I "$root\build" -include version.h -DUNICODE -D_UNICODE `
    -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -Wall -Wno-unused-function `
    @src "$root\build\twofly.res.o" -o "$root\dist\TwoFly.exe" `
    -lwinhttp -lws2_32 -lbcrypt -lshlwapi -lshell32 -lole32 -ldwmapi -luxtheme -lcomctl32 -lgdi32 -luser32 -luuid -lversion -lcrypt32
if ($LASTEXITCODE) { throw 'compile failed' }
Write-Host "dist\TwoFly.exe $version ($((Get-Item "$root\dist\TwoFly.exe").Length) bytes)"
