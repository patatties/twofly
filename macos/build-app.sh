#!/bin/bash
# Builds TwoFly.app.zip on macOS: TwoFly.app = launcher script + released TwoFly.exe + pinned Wine.
#   macos/build-app.sh <dir with TwoFly.exe, TwoFly.exe.sha256 and version from fetch-twofly.sh> [out dir]
# Needs: curl, shasum, tar, python3, sips, iconutil, codesign, ditto, unzip, plutil (all on a stock Mac / GitHub runner).
# WINE_CACHE=<dir> keeps the Wine and MoltenVK downloads between runs. DXVK_DIR=<dir> has the output of
# macos/build-dxvk.sh; without it that script runs first (it needs meson, ninja, glslang and mingw-w64).
# WOW64CPU_DIR=<dir> has the output of macos/build-wow64cpu.sh (wow64cpu.dll with the Rosetta 2 workaround);
# without it that script runs first (it downloads Wine 11.23's source and llvm-mingw).
set -euo pipefail

# Pinned Wine: Gcenx's macOS build of Wine Devel 11.23 (upstream Wine plus a few upstream merge requests, x86_64 with WoW64, so it runs 32-bit
# Windows exes; Apple Silicon through Rosetta 2). https://github.com/Gcenx/macOS_Wine_builds/releases/tag/11.23
# Not Wine Stable 11.0 (11.0_1): its wineboot hangs on Intel Macs with macOS 15 (stuck in setupapi PreInstall);
# 11.23 gets through on Intel and Apple Silicon alike.
WINE_VERSION="11.23"
WINE_URL="https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-devel-11.23-macos-x64.tar.xz"
WINE_SHA256="65b8b5c9a3efce2c9048e3f1210d2e16800266fd641b4ed608a74332fad23a40"

# Pinned MoltenVK (Vulkan on Metal) for DXVK. The MoltenVK 1.4.0 in that Wine refuses the host memory that Wine uses for
# the Vulkan buffers of 32-bit programs; 1.4.2 takes it. https://github.com/KhronosGroup/MoltenVK/releases/tag/v1.4.2
MOLTENVK_VERSION="1.4.2"
MOLTENVK_URL="https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar"
MOLTENVK_SHA256="f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e"

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/.." && pwd)"
exe_dir="$(cd "${1:?dir with TwoFly.exe}" && pwd)"
out="${2:-$repo/build}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
work="$out/work"
rm -rf "$work"
mkdir -p "$work"

version="$(cat "$exe_dir/version")"
exe_sha="$(cat "$exe_dir/TwoFly.exe.sha256")"
[ "$(shasum -a 256 "$exe_dir/TwoFly.exe" | cut -d' ' -f1)" = "$exe_sha" ] || { echo "TwoFly.exe hash changed" >&2; exit 1; }
echo "build-app: TwoFly $version (repo VERSION $(cat "$repo/VERSION")), Wine $WINE_VERSION"

# --- Wine ---------------------------------------------------------------------------------------------------------
cache="${WINE_CACHE:-$out/cache}"
mkdir -p "$cache"
tarball="$cache/$(basename "$WINE_URL")"
if [ ! -f "$tarball" ] || [ "$(shasum -a 256 "$tarball" | cut -d' ' -f1)" != "$WINE_SHA256" ]; then
    curl -fsSL --retry 3 -o "$tarball.part" "$WINE_URL"
    mv -f "$tarball.part" "$tarball"
fi
got="$(shasum -a 256 "$tarball" | cut -d' ' -f1)"
if [ "$got" != "$WINE_SHA256" ]; then
    echo "build-app: Wine tarball SHA-256 $got, expected $WINE_SHA256" >&2
    exit 1
fi
mkdir -p "$work/wine-unpacked"
tar -xJf "$tarball" -C "$work/wine-unpacked"
wine_src="$(find "$work/wine-unpacked" -maxdepth 4 -type d -path '*/Contents/Resources/wine' | head -n 1)"
[ -x "$wine_src/bin/wine" ] || { echo "build-app: no bin/wine in the Wine tarball" >&2; exit 1; }
[ -d "$wine_src/lib/wine/i386-windows" ] || { echo "build-app: this Wine has no 32-bit (i386-windows) support" >&2; exit 1; }

# --- wow64cpu.dll with the Rosetta 2 workaround (macos/build-wow64cpu.sh) ------------------------------------------
# 32-bit programs run in a 64-bit Wine process under Rosetta 2 (new WoW64); Rosetta 2 sometimes keeps running the
# 64-bit code of a 32->64-bit far jump in 32-bit mode, which crashes them at random in wow64cpu (WineHQ bugs
# 60034/60281/60494). CodeWeavers' workaround (CrossOver 26.3, CW HACK 20760) is in macos/wine/wow64cpu-rosetta2.patch.
# Built from this Wine's own source (build-wow64cpu.sh) and put in place of Wine's wow64cpu.dll; on Intel Macs it
# behaves like the stock file.
# Must be built for the same Wine version (build-wow64cpu.sh pins its own; keep the two in step).
[ "$(sed -n 's/^WINE_VERSION="\([^"]*\)".*/\1/p' "$here/build-wow64cpu.sh")" = "$WINE_VERSION" ] || \
    { echo "build-app: build-wow64cpu.sh builds for another Wine than $WINE_VERSION" >&2; exit 1; }
if [ -n "${WOW64CPU_DIR:-}" ]; then
    wow64cpu_dir="$WOW64CPU_DIR"
    [ -f "$wow64cpu_dir/wow64cpu.dll" ] || bash "$here/build-wow64cpu.sh" "$wow64cpu_dir"
else
    # Always rebuild from the patch in this checkout; a prebuilt dir is only trusted when given (CI cache).
    wow64cpu_dir="$out/wow64cpu"
    bash "$here/build-wow64cpu.sh" "$wow64cpu_dir"
fi
[ -s "$wow64cpu_dir/wow64cpu.dll" ] || { echo "build-app: no wow64cpu.dll in $wow64cpu_dir" >&2; exit 1; }
wow64cpu_sha="$(shasum -a 256 "$wow64cpu_dir/wow64cpu.dll" | cut -d' ' -f1)"
if [ -f "$wow64cpu_dir/wow64cpu.dll.sha256" ] && \
   [ "$wow64cpu_sha" != "$(cut -d' ' -f1 <"$wow64cpu_dir/wow64cpu.dll.sha256")" ]; then
    echo "build-app: $wow64cpu_dir/wow64cpu.dll does not match wow64cpu.dll.sha256" >&2
    exit 1
fi
[ "$wow64cpu_sha" = "$(shasum -a 256 "$wine_src/lib/wine/x86_64-windows/wow64cpu.dll" | cut -d' ' -f1)" ] && \
    { echo "build-app: $wow64cpu_dir/wow64cpu.dll is Wine's stock wow64cpu.dll" >&2; exit 1; }
python3 -I - "$wow64cpu_dir/wow64cpu.dll" <<'EOF'
import sys
data = open(sys.argv[1], 'rb').read()
if data[:2] != b'MZ' or data[0x40:0x50] != b'Wine builtin DLL' or b'rosetta 2 workaround' not in data:
    sys.exit('build-app: wow64cpu.dll is not the patched Wine 11.23 build (build-wow64cpu.sh)')
EOF
cp -f "$wow64cpu_dir/wow64cpu.dll" "$wine_src/lib/wine/x86_64-windows/wow64cpu.dll"
echo "build-app: wow64cpu.dll with Rosetta 2 workaround ($wow64cpu_sha)"

# --- DXVK and MoltenVK --------------------------------------------------------------------------------------------
dxvk_dir="${DXVK_DIR:-$out/dxvk}"
[ -f "$dxvk_dir/x32/d3d9.dll" ] || bash "$here/build-dxvk.sh" "$dxvk_dir"
for f in x32/d3d9.dll x64/d3d9.dll d3d9test.exe LICENSE-dxvk.txt; do
    [ -s "$dxvk_dir/$f" ] || { echo "build-app: no $f in $dxvk_dir" >&2; exit 1; }
done
dxvk_version="$(sed -n 's/^DXVK_VERSION="\([^"]*\)".*/\1/p' "$here/build-dxvk.sh")"
mvk_tar="$cache/MoltenVK-macos-$MOLTENVK_VERSION.tar"
if [ ! -f "$mvk_tar" ] || [ "$(shasum -a 256 "$mvk_tar" | cut -d' ' -f1)" != "$MOLTENVK_SHA256" ]; then
    curl -fsSL --retry 3 -o "$mvk_tar.part" "$MOLTENVK_URL"
    mv -f "$mvk_tar.part" "$mvk_tar"
fi
got="$(shasum -a 256 "$mvk_tar" | cut -d' ' -f1)"
[ "$got" = "$MOLTENVK_SHA256" ] || { echo "build-app: MoltenVK SHA-256 $got, expected $MOLTENVK_SHA256" >&2; exit 1; }
mkdir -p "$work/moltenvk"
tar -xf "$mvk_tar" -C "$work/moltenvk"
mvk_src="$work/moltenvk/MoltenVK/MoltenVK/dynamic/dylib/macOS"
lipo "$mvk_src/libMoltenVK.dylib" -verify_arch x86_64 || { echo "build-app: this MoltenVK has no x86_64 code" >&2; exit 1; }

# --- TwoFly.app ---------------------------------------------------------------------------------------------------
app="$work/app/TwoFly.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$here/TwoFly.sh" "$app/Contents/MacOS/TwoFly"
chmod 755 "$app/Contents/MacOS/TwoFly"
sed -e "s/@VERSION@/$version/g" -e "s/@WINE_VERSION@/$WINE_VERSION/g" "$here/Info.plist.in" >"$app/Contents/Info.plist"
printf 'APPL????' >"$app/Contents/PkgInfo"
plutil -lint "$app/Contents/Info.plist"
cp "$exe_dir/TwoFly.exe" "$app/Contents/Resources/TwoFly.exe"
printf '%s\n' "$exe_sha" >"$app/Contents/Resources/TwoFly.exe.sha256"
ditto "$wine_src" "$app/Contents/Resources/wine"
printf 'Wine Devel %s\n%s\nsha256 %s\nwow64cpu.dll patched (Rosetta 2 workaround, macos/wine/wow64cpu-rosetta2.patch)\nsha256 %s\n' "$WINE_VERSION" "$WINE_URL" "$WINE_SHA256" "$wow64cpu_sha" >"$app/Contents/Resources/wine-version.txt"
printf '%s  wine/lib/wine/x86_64-windows/wow64cpu.dll\n' "$wow64cpu_sha" >"$app/Contents/Resources/wow64cpu.sha256"
cp "$here/NOTICE" "$app/Contents/Resources/NOTICE"
mkdir -p "$app/Contents/Resources/mac"
cp "$here/macprereqs.sh" "$app/Contents/Resources/mac/macprereqs.sh"
chmod 755 "$app/Contents/Resources/mac/macprereqs.sh"
install -m 755 "$here/gameslocation.sh" "$app/Contents/Resources/mac/gameslocation.sh"  # the games location on SETTINGS
cp "$here/gamesmac.sh" "$app/Contents/Resources/mac/gamesmac.sh"  # GamesMac: games on their own runtime (README)
chmod 755 "$app/Contents/Resources/mac/gamesmac.sh"
dx="$app/Contents/Resources/dxvk"
mkdir -p "$dx/x32" "$dx/x64"
cp "$dxvk_dir/x32/d3d9.dll" "$dx/x32/d3d9.dll"
cp "$dxvk_dir/x64/d3d9.dll" "$dx/x64/d3d9.dll"
cp "$dxvk_dir/d3d9test.exe" "$dxvk_dir/LICENSE-dxvk.txt" "$dx/"
cp "$mvk_src/libMoltenVK.dylib" "$mvk_src/MoltenVK_icd.json" "$dx/"
cp "$work/moltenvk/MoltenVK/LICENSE" "$dx/LICENSE-MoltenVK.txt"
printf 'DXVK %s and MoltenVK %s\n%s\nsha256 %s\n' "$dxvk_version" "$MOLTENVK_VERSION" "$MOLTENVK_URL" "$MOLTENVK_SHA256" >"$dx/version.txt"
# Not libMoltenVK.dylib: signing the app below may change it (version.txt has the hash of its download).
( cd "$dx" && shasum -a 256 x32/d3d9.dll x64/d3d9.dll d3d9test.exe MoltenVK_icd.json version.txt >SHA256SUMS && cat SHA256SUMS )
mkdir -p "$app/Contents/Resources/wine-licenses"
cp "$here/wine-licenses/"* "$app/Contents/Resources/wine-licenses/"
cp "$here/wine/wow64cpu-rosetta2.patch" "$app/Contents/Resources/wine-licenses/wow64cpu-rosetta2.patch"

# Icon: the 256x256 PNG inside res/twofly.ico, scaled into an iconset.
python3 -I - "$repo/res/twofly.ico" "$work/icon-256.png" <<'EOF'
import struct, sys
data = open(sys.argv[1], 'rb').read()
count = struct.unpack('<HHH', data[:6])[2]
best = None
for i in range(count):
    w, h, _, _, _, _, size, offset = struct.unpack('<BBBBHHII', data[6 + 16 * i:22 + 16 * i])
    w = w or 256
    if best is None or w > best[0]:
        best = (w, data[offset:offset + size])
if not best[1].startswith(b'\x89PNG'):
    sys.exit('largest icon is not a PNG')
open(sys.argv[2], 'wb').write(best[1])
EOF
iconset="$work/TwoFly.iconset"
mkdir -p "$iconset"
for s in 16 32 128 256 512; do
    sips -z "$s" "$s" "$work/icon-256.png" --out "$iconset/icon_${s}x${s}.png" >/dev/null
    d=$((s * 2))
    sips -z "$d" "$d" "$work/icon-256.png" --out "$iconset/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns "$iconset" -o "$app/Contents/Resources/TwoFly.icns"

# --- Sign (ad hoc: no Apple Developer ID) -------------------------------------------------------------------------
# Wine's own Mach-O files are already ad-hoc signed by Gcenx and stay as they are; this seals the bundle.
codesign --force --deep -s - "$app"
codesign --verify --deep --verbose=2 "$app"

# --- TwoFly.app.zip -----------------------------------------------------------------------------------------------
# Safari unpacks it by itself into TwoFly.app. Only plain files, folders, symlinks and modes: with extended attributes
# ditto would add a second item, __MACOSX, and the app needs none (its signature is checked again after unpacking).
zip="$out/TwoFly.app.zip"
rm -f "$zip" "$zip.sha256"
ditto -c -k --keepParent --norsrc --noextattr --noacl "$app" "$zip"
( cd "$out" && shasum -a 256 TwoFly.app.zip | tee TwoFly.app.zip.sha256 )
[ "$(unzip -Z1 "$zip" | cut -d/ -f1 | sort -u)" = TwoFly.app ] || { echo "build-app: more than TwoFly.app in the zip" >&2; exit 1; }
mkdir "$work/unpacked"
ditto -x -k "$zip" "$work/unpacked"
codesign --verify --deep --strict "$work/unpacked/TwoFly.app"
[ -x "$work/unpacked/TwoFly.app/Contents/MacOS/TwoFly" ] || { echo "build-app: TwoFly.app has no launcher" >&2; exit 1; }
rm -rf "$work/unpacked"

du -sh "$app" "$zip"
echo "build-app: $zip"
