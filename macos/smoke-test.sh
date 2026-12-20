#!/bin/bash
# Smoke test of TwoFly.dmg on a Mac (GitHub runner or your own), in the background test mode of TwoFly:
# no focus, no update, no game started, a throwaway data folder, games folder and Wine prefix.
#   macos/smoke-test.sh <TwoFly.dmg> <evidence dir>
# Evidence: screenshots (TwoFly's own BMP of its window, as PNG too), the logs, smoke-test.txt with every check.
set -uo pipefail

dmg="$(cd "$(dirname "${1:?TwoFly.dmg}")" && pwd)/$(basename "$1")"
ev="${2:?evidence dir}"
mkdir -p "$ev"
ev="$(cd "$ev" && pwd)"
tmpbase="${TMPDIR:-/tmp}"
t="$(mktemp -d "${tmpbase%/}/twofly-smoke.XXXXXX")"
report="$ev/smoke-test.txt"
: >"$report"
failed=0
note() { printf '%s\n' "$*" | tee -a "$report"; }
pass() { note "PASS  $*"; }
fail() { note "FAIL  $*"; failed=1; }
check() { local what="$1"; shift; if "$@" >>"$ev/commands.log" 2>&1; then pass "$what"; else fail "$what"; fi; }
# Runs a command with a time limit (macOS has no timeout(1)).
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }

note "TwoFly macOS smoke test, $(date -u '+%Y-%m-%d %H:%M:%S UTC')"
note "host: macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion)), $(uname -m), $(sysctl -n machdep.cpu.brand_string 2>/dev/null)"
note "dmg: $dmg ($(du -h "$dmg" | cut -f1)), sha256 $(shasum -a 256 "$dmg" | cut -d' ' -f1)"

# --- The dmg and the bundle ---------------------------------------------------------------------------------------
mnt="$t/mnt"
mkdir -p "$mnt"
check "hdiutil verify" hdiutil verify "$dmg"
if ! hdiutil attach -nobrowse -readonly -noautoopen -mountpoint "$mnt" "$dmg" >>"$ev/commands.log" 2>&1; then
    fail "hdiutil attach"; cat "$report"; exit 1
fi
pass "hdiutil attach"
ls -la "$mnt" | tee -a "$report"
check "dmg has TwoFly.app" test -d "$mnt/TwoFly.app"
check "dmg has an Applications link" test -L "$mnt/Applications"
check "dmg has README.md" test -f "$mnt/README.md"
app_on_dmg="$mnt/TwoFly.app"
check "Info.plist is valid (plutil -lint)" plutil -lint "$app_on_dmg/Contents/Info.plist"
for key in CFBundleIdentifier CFBundleShortVersionString CFBundleExecutable LSMinimumSystemVersion NSHighResolutionCapable; do
    note "      $key = $(/usr/libexec/PlistBuddy -c "Print $key" "$app_on_dmg/Contents/Info.plist" 2>&1)"
done
check "bundle id is nl.patatties.twofly" test "$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$app_on_dmg/Contents/Info.plist")" = nl.patatties.twofly
check "codesign --verify --deep --strict on the dmg" codesign --verify --deep --strict --verbose=2 "$app_on_dmg"
codesign -dv "$app_on_dmg" 2>&1 | tee -a "$report" >/dev/null
check "launcher is executable" test -x "$app_on_dmg/Contents/MacOS/TwoFly"
check "icon TwoFly.icns" test -s "$app_on_dmg/Contents/Resources/TwoFly.icns"
check "NOTICE and Wine licenses" test -s "$app_on_dmg/Contents/Resources/NOTICE" -a -s "$app_on_dmg/Contents/Resources/wine-licenses/COPYING.LIB"
check "TwoFly.exe matches its sha256" test "$(shasum -a 256 "$app_on_dmg/Contents/Resources/TwoFly.exe" | cut -d' ' -f1)" = "$(cat "$app_on_dmg/Contents/Resources/TwoFly.exe.sha256")"
note "      $(file "$app_on_dmg/Contents/Resources/TwoFly.exe")"
note "      $(file "$app_on_dmg/Contents/Resources/wine/bin/wine")"
note "      $(head -n 1 "$app_on_dmg/Contents/Resources/wine-version.txt")"
spctl --assess --type execute -vv "$app_on_dmg" >>"$report" 2>&1 \
    && note "INFO  spctl accepts the app" \
    || note "INFO  spctl rejects the app (expected: ad-hoc signed, no Developer ID; see README, Gatekeeper)"
app="$t/Applications/TwoFly.app"
mkdir -p "$t/Applications"
ditto "$app_on_dmg" "$app"
check "hdiutil detach" hdiutil detach "$mnt"
check "codesign --verify after copying out of the dmg" codesign --verify --deep --strict "$app"

# --- Rosetta on Apple Silicon -------------------------------------------------------------------------------------
if [ "$(sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ]; then
    if arch -x86_64 /usr/bin/true 2>/dev/null; then
        note "INFO  Apple Silicon, Rosetta 2 already installed"
    else
        note "INFO  Apple Silicon without Rosetta 2: installing it (a user gets the launcher's dialog for this)"
        sudo softwareupdate --install-rosetta --agree-to-license >>"$ev/commands.log" 2>&1
    fi
    check "Rosetta 2 runs x86_64 code" arch -x86_64 /usr/bin/true
fi

# --- First start through the launcher: Wine prefix, TwoFly on GAMES, its own screenshot ---------------------------
export TWOFLY_MAC_SUPPORT="$t/support" TWOFLY_MAC_GAMES="$t/games" TWOFLY_MAC_LOGS="$ev/logs"
export TWOFLY_TESTMODE=1 TWOFLY_NOUPDATE=1 TWOFLY_NOWATCH=1 TWOFLY_TEST_DATA="$t/data"
mkdir -p "$t/data" "$t/games/Wine Notepad"
# A Windows exe in the games folder (Wine's own notepad), so GAMES shows a card through the ~/Games symlink.
cp "$app/Contents/Resources/wine/lib/wine/i386-windows/notepad.exe" "$t/games/Wine Notepad/notepad.exe"
shot="$ev/twofly-games.bmp"
start=$(date +%s)
TWOFLY_TAB=games TWOFLY_SCREENSHOT="$shot" TWOFLY_SCREENSHOT_SECONDS=20 \
    limit 600 "$app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1 &
pid=$!
# A macOS screenshot of the whole screen while TwoFly is open (best effort: needs a window server session).
for _ in $(seq 1 120); do
    sleep 2
    kill -0 "$pid" 2>/dev/null || break
    if [ -f "$t/support/prefix/.twofly-ready" ] && [ ! -f "$ev/desktop.png" ]; then
        sleep 14
        screencapture -x "$ev/desktop.png" >>"$ev/commands.log" 2>&1 || note "INFO  screencapture failed"
    fi
done
wait "$pid"
code=$?
note "INFO  first start took $(( $(date +%s) - start )) s, launcher exit code $code"
check "first start: launcher exit code 0" test "$code" = 0
check "Wine prefix created" test -f "$t/support/prefix/.twofly-ready" -a -f "$t/support/prefix/system.reg"
check "TwoFly.exe installed in C:\\TwoFly" cmp "$app/Contents/Resources/TwoFly.exe" "$t/support/prefix/drive_c/TwoFly/TwoFly.exe"
check "C:\\TwoFly\\Games links to the games folder" test "$(readlink "$t/support/prefix/drive_c/TwoFly/Games")" = "$t/games"
check "games folder has its how-to file" test -f "$t/games/Put your Windows game folders here.txt"

# TwoFly's screenshot: a 24-bit BMP of its window that is more than one colour.
bmp_check() {
    python3 -I - "$1" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read()
assert d[:2] == b'BM', 'not a BMP'
off = struct.unpack('<I', d[10:14])[0]
w, h = struct.unpack('<ii', d[18:26])
bpp = struct.unpack('<H', d[28:30])[0]
px = d[off:]
colours = len({px[i:i + 3] for i in range(0, min(len(px), 3 * w * abs(h)), 3 * 7)})
print(f'BMP {w}x{abs(h)}, {bpp} bit, {len(d)} bytes, {colours} distinct colours (sampled)')
sys.exit(0 if w >= 400 and abs(h) >= 300 and colours >= 8 else 1)
EOF
}
if [ -f "$shot" ]; then
    if out="$(bmp_check "$shot")"; then pass "TwoFly screenshot: $out"; else fail "TwoFly screenshot: $out"; fi
    sips -s format png "$shot" --out "${shot%.bmp}.png" >/dev/null 2>&1
    note "      $(sips -g pixelWidth -g pixelHeight "$shot" 2>/dev/null | tail -n 2 | tr -s ' \n' ' ')"
else
    fail "TwoFly screenshot $shot was not written"
fi

# --- Second start: prefix and exe are kept, TwoFly starts again ---------------------------------------------------
start=$(date +%s)
TWOFLY_TAB=settings TWOFLY_SCREENSHOT="$ev/twofly-settings.bmp" TWOFLY_SCREENSHOT_SECONDS=8 \
    limit 300 "$app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
code=$?
note "INFO  second start took $(( $(date +%s) - start )) s, launcher exit code $code"
check "second start: launcher exit code 0" test "$code" = 0
check "second start: TwoFly.exe not copied again" test "$(grep -c 'installed TwoFly.exe' "$ev/logs/launcher.log")" = 1
if [ -f "$ev/twofly-settings.bmp" ] && out="$(bmp_check "$ev/twofly-settings.bmp")"; then
    pass "second screenshot: $out"
    sips -s format png "$ev/twofly-settings.bmp" --out "$ev/twofly-settings.png" >/dev/null 2>&1
else
    fail "second screenshot missing or empty"
fi

# --- Third start the way Finder does it: open(1) through Launch Services --------------------------------------------
# Launch Services does not pass this shell's environment on, hence --env (macOS 13 and newer).
start=$(date +%s)
limit 300 open -n -W \
    --env "TWOFLY_MAC_SUPPORT=$TWOFLY_MAC_SUPPORT" --env "TWOFLY_MAC_GAMES=$TWOFLY_MAC_GAMES" \
    --env "TWOFLY_MAC_LOGS=$TWOFLY_MAC_LOGS" --env TWOFLY_TESTMODE=1 --env TWOFLY_NOUPDATE=1 --env TWOFLY_NOWATCH=1 \
    --env "TWOFLY_TEST_DATA=$TWOFLY_TEST_DATA" --env TWOFLY_TAB=join \
    --env "TWOFLY_SCREENSHOT=$ev/twofly-join-open.bmp" --env TWOFLY_SCREENSHOT_SECONDS=8 \
    "$app" >>"$ev/commands.log" 2>&1
code=$?
note "INFO  start through open(1) took $(( $(date +%s) - start )) s, exit code $code"
check "start through open(1) / Launch Services" test "$code" = 0
if [ -f "$ev/twofly-join-open.bmp" ] && out="$(bmp_check "$ev/twofly-join-open.bmp")"; then
    pass "screenshot after open(1): $out"
    sips -s format png "$ev/twofly-join-open.bmp" --out "$ev/twofly-join-open.png" >/dev/null 2>&1
else
    fail "screenshot after open(1) missing or empty"
fi

# --- Without a window: Wine itself in the same prefix -------------------------------------------------------------
wine="$app/Contents/Resources/wine/bin/wine"
out="$(WINEPREFIX="$t/support/prefix" WINEDEBUG=-all limit 120 "$wine" cmd /c echo twofly-smoke-ok 2>>"$ev/commands.log" | tr -d '\r')"
if [ "$out" = twofly-smoke-ok ]; then pass "wine cmd /c echo"; else fail "wine cmd /c echo gave '$out'"; fi
note "      $(WINEPREFIX="$t/support/prefix" limit 60 "$wine" --version 2>&1)"
WINEPREFIX="$t/support/prefix" "$app/Contents/Resources/wine/bin/wineserver" -k >/dev/null 2>&1

# --- Logs ---------------------------------------------------------------------------------------------------------
mkdir -p "$ev/twofly-data"
cp -R "$t/data/." "$ev/twofly-data/" 2>/dev/null
note ""
note "--- launcher.log ---"
cat "$ev/logs/launcher.log" | tee -a "$report"
for f in $(find "$ev/twofly-data" -name '*.log' 2>/dev/null); do
    note "--- $f (last 40 lines) ---"
    tail -n 40 "$f" | tee -a "$report"
done
note ""
if [ "$failed" = 0 ]; then note "RESULT: all checks passed"; else note "RESULT: some checks FAILED"; fi
rm -rf "$t"
exit "$failed"
