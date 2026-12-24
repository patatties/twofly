#!/bin/bash
# Builds wow64cpu.dll from the pinned Wine source with the Rosetta 2 workaround (macos/wine/wow64cpu-rosetta2.patch).
# On Apple Silicon, Windows programs run as 32-bit code in a 64-bit Wine process under Rosetta 2 (new WoW64). Rosetta 2
# sometimes keeps running the 64-bit code of a 32->64-bit far jump in 32-bit mode; the program then crashes at random
# in wow64cpu!syscall_32to64 (WineHQ bugs 60034/60281/60494). The patch (CodeWeavers' CrossOver 26.3 "CW HACK 20760")
# uses lcall/lretq for those transitions when the CPU brand string is VirtualApple (Rosetta 2); otherwise this is the
# stock Wine 11.23 DLL. build-app.sh puts it in TwoFly.app in place of Wine's own wow64cpu.dll.
#   macos/build-wow64cpu.sh [out dir]
# Writes <out dir>/wow64cpu.dll and <out dir>/wow64cpu.dll.sha256. Needs curl, tar (xz), patch, python3.
# WOW64CPU_CACHE=<dir> keeps the Wine source and llvm-mingw downloads between runs.
# LLVM_MINGW_DIR=<dir> uses an unpacked llvm-mingw instead of downloading it.
set -euo pipefail

# Must match WINE_VERSION in build-app.sh: the DLL is loaded by that Wine's ntdll.
WINE_VERSION="11.23"
WINE_SRC_URL="https://dl.winehq.org/wine/source/11.x/wine-11.23.tar.xz"
WINE_SRC_SHA256="b3eeee8837383b3eefb65e5b95851a2568d1dc54702cb100207dd0082b1a227f"

# Pinned llvm-mingw, the same one build-exe.sh uses (universal macOS build): clang and llvm-dlltool make the x86_64 PE DLL.
LLVM_MINGW_TAG="20261215"
LLVM_MINGW_URL="https://github.com/mstorsjo/llvm-mingw/releases/download/$LLVM_MINGW_TAG/llvm-mingw-$LLVM_MINGW_TAG-ucrt-macos-universal.tar.xz"
LLVM_MINGW_SHA256="b4351e7d29b9b0a706802a29e9006b0c617e06608d8d781d521d463c783bf46c"

here="$(cd "$(dirname "$0")" && pwd)"
out="${1:-build/wow64cpu}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
cache="${WOW64CPU_CACHE:-$out/cache}"
mkdir -p "$cache"
work="$out/work"
rm -rf "$work"
mkdir -p "$work"

sha() { if command -v shasum >/dev/null; then shasum -a 256 "$1"; else sha256sum "$1"; fi | cut -d' ' -f1; }
fetch() { # url sha file
    local url="$1" want="$2" file="$3"
    if [ ! -f "$file" ] || [ "$(sha "$file")" != "$want" ]; then
        curl -fsSL --retry 3 -o "$file.part" "$url"
        mv -f "$file.part" "$file"
    fi
    local got
    got="$(sha "$file")"
    [ "$got" = "$want" ] || { echo "build-wow64cpu: SHA-256 of $(basename "$file") is $got, expected $want" >&2; exit 1; }
}

echo "build-wow64cpu: Wine $WINE_VERSION with macos/wine/wow64cpu-rosetta2.patch"

# --- llvm-mingw ---------------------------------------------------------------------------------------------------
if [ -n "${LLVM_MINGW_DIR:-}" ]; then
    tc="$LLVM_MINGW_DIR"
else
    tc="$out/llvm-mingw"
    if [ ! -x "$tc/bin/x86_64-w64-mingw32-clang" ]; then
        acquire="$cache/$(basename "$LLVM_MINGW_URL")"
        fetch "$LLVM_MINGW_URL" "$LLVM_MINGW_SHA256" "$acquire"
        rm -rf "$tc" && mkdir -p "$tc"
        tar -xJf "$acquire" -C "$tc" --strip-components 1
    fi
fi
cc="$tc/bin/x86_64-w64-mingw32-clang"
dlltool="$tc/bin/llvm-dlltool"
readobj="$tc/bin/llvm-readobj"
[ -x "$cc" ] && [ -x "$dlltool" ] && [ -x "$readobj" ] || { echo "build-wow64cpu: no llvm-mingw toolchain in $tc" >&2; exit 1; }

# --- Wine 11.23 source (only what cpu.c needs) ---------------------------------------------------------------------
srcball="$cache/$(basename "$WINE_SRC_URL")"
fetch "$WINE_SRC_URL" "$WINE_SRC_SHA256" "$srcball"
src="$out/wine-src"
if [ ! -f "$src/dlls/wow64cpu/cpu.c" ] || [ ! -f "$src/include/winternl.h" ]; then
    rm -rf "$src" && mkdir -p "$src"
    tar -xJf "$srcball" -C "$src" --strip-components=1 \
        "wine-$WINE_VERSION/include" "wine-$WINE_VERSION/dlls/wow64cpu/cpu.c"
fi

b="$work/build"
mkdir -p "$b/dlls/wow64cpu"
cp "$src/dlls/wow64cpu/cpu.c" "$b/dlls/wow64cpu/cpu.c"
patch -p1 -s -d "$b" < "$here/wine/wow64cpu-rosetta2.patch"

# Import libraries for the exact ntdll/wow64 functions cpu.c calls.
cat >"$b/ntdll.def" <<'EOF'
LIBRARY ntdll.dll
EXPORTS
LdrDisableThreadCalloutsForDll
LdrGetDllHandle
NtProtectVirtualMemory
NtQuerySystemInformation
RtlCaptureContext
RtlFindExportedRoutineByName
RtlIsProcessorFeaturePresent
RtlWow64GetThreadContext
RtlWow64SetThreadContext
__wine_dbg_header
__wine_dbg_output
_vsnprintf
memcpy
EOF
cat >"$b/wow64.def" <<'EOF'
LIBRARY wow64.dll
EXPORTS
Wow64SystemServiceEx
EOF
cat >"$b/exports.def" <<'EOF'
LIBRARY wow64cpu.dll
EXPORTS
BTCpuGetBopCode
BTCpuGetContext
BTCpuIsProcessorFeaturePresent
BTCpuProcessInit
BTCpuResetToConsistentState
BTCpuSetContext
BTCpuSimulate
BTCpuTurboThunkControl
__wine_get_unix_opcode
EOF
"$dlltool" -m i386:x86-64 -k -d "$b/ntdll.def" -l "$b/libntdll.a"
"$dlltool" -m i386:x86-64 -k -d "$b/wow64.def" -l "$b/libwow64.a"

# Wine's flags: no CRT, image base 0x10000000 (the thunks store 32-bit addresses), 4 KiB file alignment like Wine's
# linker, plus -fPIC. DllMain is the entry point (as in Wine's DllMainCRTStartup for a DLL without initializers).
"$cc" -c "$b/dlls/wow64cpu/cpu.c" -o "$b/cpu.o" -I "$src/include" \
    -D__WINE_PE_BUILD -D__WINESRC__ -Dvsnprintf=_vsnprintf -O2 -fPIC -Wall
"$cc" -shared -nostdlib -Wl,--image-base,0x10000000 -Wl,--entry,DllMain -Wl,--no-insert-timestamp \
    -Wl,--file-alignment,4096 -Wl,--subsystem,console -Wl,-s \
    -o "$b/wow64cpu.dll" "$b/cpu.o" "$b/libntdll.a" "$b/libwow64.a" "$b/exports.def"

# Wine only accepts a PE file as a builtin DLL when the 32-byte area after the DOS header says "Wine builtin DLL"
# (server/mapping.c looks at offset 64). Wine's winebuild writes that over the DOS stub; do the same here.
python3 -I - "$b/wow64cpu.dll" "$b/wow64cpu.patched.dll" <<'EOF'
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
data = bytearray(open(src, 'rb').read())
assert data[:2] == b'MZ', 'not a PE file'
pe = struct.unpack('<I', data[0x3c:0x40])[0]
assert pe == 0x78, 'unexpected e_lfanew %#x' % pe
assert data[pe:pe + 4] == b'PE\0\0', 'no PE header'
data[0x40:0x60] = b'Wine builtin DLL'.ljust(32, b'\0')
open(dst, 'wb').write(data)
EOF
"$readobj" --coff-exports "$b/wow64cpu.patched.dll" >"$b/exports.txt"
for name in BTCpuGetBopCode BTCpuGetContext BTCpuIsProcessorFeaturePresent BTCpuProcessInit \
            BTCpuResetToConsistentState BTCpuSetContext BTCpuSimulate BTCpuTurboThunkControl __wine_get_unix_opcode; do
    grep -qF "Name: $name" "$b/exports.txt" || { echo "build-wow64cpu: $name is not exported" >&2; exit 1; }
done
python3 -I - "$b/wow64cpu.patched.dll" <<'EOF'
import sys
data = open(sys.argv[1], 'rb').read()
for needle in (b'Wine builtin DLL', b'rosetta 2 workaround', b'BTCpuProcessInit', b'NtQuerySystemInformation'):
    if needle not in data:
        sys.exit('build-wow64cpu: %s missing from wow64cpu.dll' % needle.decode())
if len(data) > 0x10000:
    sys.exit('build-wow64cpu: wow64cpu.dll is unexpectedly large (%d bytes)' % len(data))
EOF

mv -f "$b/wow64cpu.patched.dll" "$out/wow64cpu.dll"
rm -rf "$work"
printf '%s  wow64cpu.dll\n' "$(sha "$out/wow64cpu.dll")" >"$out/wow64cpu.dll.sha256"
echo "build-wow64cpu: $out/wow64cpu.dll ($(wc -c <"$out/wow64cpu.dll" | tr -d ' ') bytes, sha256 $(sha "$out/wow64cpu.dll"))"
