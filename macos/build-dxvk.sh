#!/bin/bash
# Builds the Direct3D 9 of DXVK for TwoFly.dmg: the official v1.10.3 sources plus macos/dxvk/dxvk-1.10.3-macos.patch.
#   macos/build-dxvk.sh <out dir>
# Writes <out dir>/x32/d3d9.dll (32-bit games), <out dir>/x64/d3d9.dll, <out dir>/LICENSE-dxvk.txt and
# <out dir>/d3d9test.exe (macos/tools/d3d9test.cpp: the check that TwoFly runs on a Mac before it keeps DXVK on).
# Why not a released DXVK: they (checked: 1.10.3, 2.7.1, 3.2.1) want Vulkan features that Metal does not have, and then
# every Direct3D 9 game stops at its start. See macos/README.md, "DXVK".
# Needs git, meson, ninja, glslangValidator and mingw-w64 GCC. Ubuntu: apt-get install meson ninja-build glslang-tools
# g++-mingw-w64-i686 g++-mingw-w64-x86-64. macOS: brew install meson ninja glslang mingw-w64.
set -euo pipefail

DXVK_VERSION="1.10.3"  # the last DXVK for Vulkan 1.1/1.2 (2.0 and newer need Vulkan 1.3 plus geometry shaders)
DXVK_REPO="https://github.com/doitsujin/dxvk"
DXVK_COMMIT="e4fd5e9e8d335e8a2c0814829207cbd421f7e40e"  # tag v1.10.3

here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?out dir}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
work="$(mktemp -d "${TMPDIR:-/tmp}/twofly-dxvk.XXXXXX")"
trap 'rm -rf "$work"' EXIT

git clone -q -c advice.detachedHead=false --depth 1 -b "v$DXVK_VERSION" "$DXVK_REPO" "$work/dxvk"
cd "$work/dxvk"
got="$(git rev-parse HEAD)"
[ "$got" = "$DXVK_COMMIT" ] || { echo "build-dxvk: v$DXVK_VERSION is $got, expected $DXVK_COMMIT" >&2; exit 1; }
git apply "$here/dxvk/dxvk-$DXVK_VERSION-macos.patch"

for arch in "x32 build-win32.txt i686" "x64 build-win64.txt x86_64"; do
    set -- $arch
    # Debian's GCC with POSIX threads (std::mutex) has a -posix name; Homebrew's is always built that way.
    suffix=""
    command -v "$3-w64-mingw32-g++-posix" >/dev/null && suffix="-posix"
    sed -E "s/$3-w64-mingw32-(gcc|g\+\+)'/$3-w64-mingw32-\1$suffix'/" "$2" >"$work/cross-$1.txt"
    meson setup --cross-file "$work/cross-$1.txt" --buildtype release --strip \
        -Denable_dxgi=false -Denable_d3d10=false -Denable_d3d11=false \
        -Dcpp_args="-include cstdint" -Dcpp_link_args="-Wl,--no-insert-timestamp" "$work/$1"
    ninja -C "$work/$1" src/d3d9/d3d9.dll
    mkdir -p "$out/$1"
    cp "$work/$1/src/d3d9/d3d9.dll" "$out/$1/d3d9.dll"
done
cxx=i686-w64-mingw32-g++
command -v "$cxx-posix" >/dev/null && cxx="$cxx-posix"
"$cxx" -std=c++17 -O2 -Wall -static -s -Wl,--no-insert-timestamp "$here/tools/d3d9test.cpp" -o "$out/d3d9test.exe" -ld3d9 -luser32
cp LICENSE "$out/LICENSE-dxvk.txt"
ls -l "$out"/x32/d3d9.dll "$out"/x64/d3d9.dll
echo "build-dxvk: DXVK $DXVK_VERSION d3d9.dll in $out"
