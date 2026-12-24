#!/bin/bash
# Builds TwoFly.exe from this checkout on macOS (or Linux) with llvm-mingw, the same way tools/build.ps1 does on
# Windows (32-bit, statically linked, same flags). For testing branch sources in TwoFly.app; releases still come from
# tools/build.ps1 and the release agent.
#   macos/build-exe.sh <out dir> [version]
# Writes <out dir>/TwoFly.exe, TwoFly.exe.sha256 and version (the layout of fetch-twofly.sh, for build-app.sh).
# The version defaults to VERSION plus "-dev": a dev build never updates itself to the release.
# LLVM_MINGW_CACHE=<dir> keeps the toolchain download between runs.
set -euo pipefail

# Pinned llvm-mingw (https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215), universal macOS build.
LLVM_MINGW_TAG="20261215"
LLVM_MINGW_URL="https://github.com/mstorsjo/llvm-mingw/releases/download/$LLVM_MINGW_TAG/llvm-mingw-$LLVM_MINGW_TAG-ucrt-macos-universal.tar.xz"
LLVM_MINGW_SHA256="b4351e7d29b9b0a706802a29e9006b0c617e06608d8d781d521d463c783bf46c"

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
out="${1:?out dir}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
version="${2:-$(tr -d ' \r\n' <"$repo/VERSION")-dev}"
base="${version%%-*}"
IFS=. read -r major minor patch <<<"$base"

sha() { if command -v shasum >/dev/null; then shasum -a 256 "$1"; else sha256sum "$1"; fi | cut -d' ' -f1; }

cache="${LLVM_MINGW_CACHE:-$out/cache}"
mkdir -p "$cache"
tarball="$cache/$(basename "$LLVM_MINGW_URL")"
if [ ! -f "$tarball" ] || [ "$(sha "$tarball")" != "$LLVM_MINGW_SHA256" ]; then
    curl -fsSL --retry 3 -o "$tarball.part" "$LLVM_MINGW_URL"
    mv -f "$tarball.part" "$tarball"
fi
got="$(sha "$tarball")"
if [ "$got" != "$LLVM_MINGW_SHA256" ]; then
    echo "build-exe: llvm-mingw SHA-256 $got, expected $LLVM_MINGW_SHA256" >&2
    exit 1
fi
tc="$out/toolchain"
if [ ! -x "$tc/bin/i686-w64-mingw32-clang++" ]; then
    rm -rf "$tc" && mkdir -p "$tc"
    tar -xJf "$tarball" -C "$tc" --strip-components 1
fi
cxx="$tc/bin/i686-w64-mingw32-clang++"
rc="$tc/bin/i686-w64-mingw32-windres"

b="$out/obj"
mkdir -p "$b"
cat >"$b/version.h" <<EOF
#define TF_VER_MAJOR $major
#define TF_VER_MINOR $minor
#define TF_VER_PATCH $patch
#define TF_VER_STRING "$version"
#define TWOFLY_VERSION "$version"
EOF
"$rc" -I "$repo/res" -I "$b" -O coff -o "$b/twofly.res.o" "$repo/res/twofly.rc"
"$cxx" -std=c++17 -O2 -municode -mwindows -static -s -I "$b" -include version.h -DUNICODE -D_UNICODE \
    -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 -Wall -Wno-unused-function \
    "$repo"/src/*.cpp "$b/twofly.res.o" -o "$out/TwoFly.exe" \
    -lwinhttp -lws2_32 -lbcrypt -lshlwapi -lshell32 -lole32 -ldwmapi -luxtheme -lcomctl32 -lgdi32 -luser32 -luuid -lversion
printf '%s\n' "$version" >"$out/version"
sha "$out/TwoFly.exe" >"$out/TwoFly.exe.sha256"
echo "build-exe: $out/TwoFly.exe $version ($(wc -c <"$out/TwoFly.exe" | tr -d ' ') bytes, sha256 $(cat "$out/TwoFly.exe.sha256"))"
