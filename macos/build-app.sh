#!/bin/bash
# Builds TwoFly.app.zip on macOS: TwoFly.app = launcher scripts + released TwoFly.exe. The Wine it runs on (Mach9, for Apple
# Silicon) is not in it: the first start downloads that as its makers released it (macos/TwoFly.sh names and checks it).
#   macos/build-app.sh <dir with TwoFly.exe, TwoFly.exe.sha256 and version from fetch-twofly.sh> [out dir]
# Needs: shasum, python3, sips, iconutil, codesign, ditto, unzip, plutil (all on a stock Mac / GitHub runner).
set -euo pipefail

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
echo "build-app: TwoFly $version (repo VERSION $(cat "$repo/VERSION")), on $(sed -n 's/^rt_tag=/Mach9 /p' "$here/TwoFly.sh")"

# --- TwoFly.app ---------------------------------------------------------------------------------------------------
app="$work/app/TwoFly.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$here/TwoFly.sh" "$app/Contents/MacOS/TwoFly"
chmod 755 "$app/Contents/MacOS/TwoFly"
sed "s/@VERSION@/$version/g" "$here/Info.plist.in" >"$app/Contents/Info.plist"
printf 'APPL????' >"$app/Contents/PkgInfo"
plutil -lint "$app/Contents/Info.plist"
cp "$exe_dir/TwoFly.exe" "$app/Contents/Resources/TwoFly.exe"
printf '%s\n' "$exe_sha" >"$app/Contents/Resources/TwoFly.exe.sha256"
cp "$here/NOTICE" "$app/Contents/Resources/NOTICE"
mkdir -p "$app/Contents/Resources/mac"
cp "$here/macprereqs.sh" "$app/Contents/Resources/mac/macprereqs.sh"
chmod 755 "$app/Contents/Resources/mac/macprereqs.sh"
install -m 755 "$here/gameslocation.sh" "$app/Contents/Resources/mac/gameslocation.sh"  # the games location on SETTINGS
cp "$here/gamesmac.sh" "$app/Contents/Resources/mac/gamesmac.sh"  # GamesMac: games on their own runtime (README)
chmod 755 "$app/Contents/Resources/mac/gamesmac.sh"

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
# There is no program for macOS in the app (its launcher is a script); this seals the bundle.
codesign --force -s - "$app"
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
