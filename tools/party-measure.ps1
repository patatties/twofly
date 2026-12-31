# Builds build\party-measure.exe, which measures the tunnel of LAN PARTY between two PCs (see tools\party-measure.cpp).
param([string]$Toolchain = $env:TWOFLY_TOOLCHAIN)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Toolchain) { $Toolchain = 'C:\DEV\GamesDev\_tools\llvm-mingw\bin' }
[void][IO.Directory]::CreateDirectory("$root\build")
& "$Toolchain\i686-w64-mingw32-clang++.exe" -std=c++17 -O2 -static -s -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Wall "$root\tools\party-measure.cpp" "$root\src\partycore.cpp" "$root\src\tunnel.cpp" "$root\src\net.cpp" "$root\src\util.cpp" -o "$root\build\party-measure.exe" -lwinhttp -lws2_32 -lbcrypt -lshlwapi -lshell32 -lole32 -luuid -lwinmm
if ($LASTEXITCODE) { throw 'compile failed' }
