#!/bin/bash
# Smoke test of TwoFly.app.zip on a Mac (GitHub runner or your own), in the background test mode of TwoFly:
# no focus, no update, no game started, a throwaway data folder, games folder and Wine prefix.
#   macos/smoke-test.sh <TwoFly.app.zip, with its .sha256 next to it> <evidence dir>
# Evidence: screenshots (TwoFly's own BMP of its window, as PNG too), the logs, smoke-test.txt with every check.
set -uo pipefail

zip="$(cd "$(dirname "${1:?TwoFly.app.zip}")" && pwd)/$(basename "$1")"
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
note "zip: $zip ($(stat -f %z "$zip") bytes), sha256 $(shasum -a 256 "$zip" | cut -d' ' -f1)"

# --- The zip, as a player gets it ---------------------------------------------------------------------------------
# Safari marks a download with com.apple.quarantine and unpacks it with Archive Utility, which passes the mark on. The
# player moves the app to Applications and allows it once (README, Install); here the mark is taken off instead.
player="$t/Downloads"
mkdir -p "$player" "$t/Applications"
cp "$zip" "$player/TwoFly.app.zip"
check "TwoFly.app.zip.sha256 belongs to it" eval '( cd "$(dirname "$zip")" && shasum -a 256 -c TwoFly.app.zip.sha256 )'
check "one item in the zip: TwoFly.app" eval '[ "$(unzip -Z1 "$zip" | cut -d/ -f1 | sort -u)" = TwoFly.app ]'
xattr -w com.apple.quarantine "0081;$(printf '%x' "$(date +%s)");Safari;" "$player/TwoFly.app.zip"
how="Archive Utility"
limit 240 open -W -a "Archive Utility" "$player/TwoFly.app.zip" >>"$ev/commands.log" 2>&1
for _ in $(seq 1 20); do [ -d "$player/TwoFly.app" ] && break; sleep 1; done
if [ ! -d "$player/TwoFly.app" ]; then
    pkill -x "Archive Utility"
    how="ditto -x -k (Archive Utility did not do it here)"
    ditto -x -k "$player/TwoFly.app.zip" "$player" >>"$ev/commands.log" 2>&1
fi
note "INFO  unpacked with $how; quarantine on the app: $(xattr -p com.apple.quarantine "$player/TwoFly.app" 2>/dev/null || echo none)"
app="$t/Applications/TwoFly.app"
if ! mv "$player/TwoFly.app" "$app"; then fail "unpacking gives TwoFly.app"; cat "$report"; exit 1; fi
links="$(unzip -Z "$zip" | grep -c '^l')"
check "the $links symlinks in the zip are symlinks in the app" eval '[ "$links" -gt 0 ] && [ "$(find "$app" -type l | wc -l | tr -d " ")" = "$links" ]'
check "Wine is executable" test -x "$app/Contents/Resources/wine/bin/wine" -a -x "$app/Contents/Resources/wine/bin/wineserver"
check "Info.plist is valid (plutil -lint)" plutil -lint "$app/Contents/Info.plist"
for key in CFBundleIdentifier CFBundleShortVersionString CFBundleExecutable LSMinimumSystemVersion NSHighResolutionCapable; do
    note "      $key = $(/usr/libexec/PlistBuddy -c "Print $key" "$app/Contents/Info.plist" 2>&1)"
done
check "bundle id is nl.patatties.twofly" test "$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$app/Contents/Info.plist")" = nl.patatties.twofly
check "codesign --verify --deep --strict after unpacking" codesign --verify --deep --strict --verbose=2 "$app"
codesign -dv "$app" 2>&1 | tee -a "$report" >/dev/null
check "launcher is executable" test -x "$app/Contents/MacOS/TwoFly"
check "icon TwoFly.icns" test -s "$app/Contents/Resources/TwoFly.icns"
check "NOTICE and Wine licenses" test -s "$app/Contents/Resources/NOTICE" -a -s "$app/Contents/Resources/wine-licenses/COPYING.LIB"
check "TwoFly.exe matches its sha256" test "$(shasum -a 256 "$app/Contents/Resources/TwoFly.exe" | cut -d' ' -f1)" = "$(cat "$app/Contents/Resources/TwoFly.exe.sha256")"
# Wine's wow64cpu.dll is replaced by build-wow64cpu.sh: CrossOver's Rosetta 2 workaround for the 32<->64-bit
# transitions (WineHQ bugs 60034/60281/60494; 32-bit programs crashed at random under Rosetta 2).
check "wow64cpu.dll is the patched build (Rosetta 2 workaround)" eval '
    ( cd "$app/Contents/Resources" && shasum -a 256 -c wow64cpu.sha256 &&
      grep -aq "rosetta 2 workaround" wine/lib/wine/x86_64-windows/wow64cpu.dll )'
check "wow64cpu patch source is in the app (LGPL)" test -s "$app/Contents/Resources/wine-licenses/wow64cpu-rosetta2.patch"
note "      $(file "$app/Contents/Resources/TwoFly.exe")"
note "      $(file "$app/Contents/Resources/wine/bin/wine")"
note "      $(head -n 1 "$app/Contents/Resources/wine-version.txt")"
spctl --assess --type execute -vv "$app" >>"$report" 2>&1 \
    && note "INFO  spctl accepts the app" \
    || note "INFO  spctl rejects the app (expected: ad-hoc signed, no Developer ID; see README, Gatekeeper)"
xattr -dr com.apple.quarantine "$app"

# --- The launcher gives CoD2 Online its Mac settings --------------------------------------------------------------
# TWOFLY_COD2_SETTINGS (dvar=value pairs) is exported by the launcher, so TwoFly.exe, CoD2Online.exe and the game inherit
# it: borderless fullscreen and no frame-rate cap, owned by TwoFly instead of the player's My Games. A dry run of the
# app's own launcher with a stub Wine that records what it was started with.
check "launcher exports TWOFLY_COD2_SETTINGS (r_fullscreen=0 com_maxfps=0)" \
    grep -q '^export TWOFLY_COD2_SETTINGS="r_fullscreen=0 com_maxfps=0"' "$app/Contents/MacOS/TwoFly"
cod2app="$t/cod2-settings/TwoFly.app"
mkdir -p "$cod2app/Contents/MacOS" "$cod2app/Contents/Resources/wine/bin" "$t/cod2-settings/support/prefix" \
    "$t/cod2-settings/logs" "$t/cod2-settings/games"
cp "$app/Contents/MacOS/TwoFly" "$cod2app/Contents/MacOS/TwoFly"
printf '#!/bin/bash\nprintf "%%s\\n" "${TWOFLY_COD2_SETTINGS-}" >"%s"\nexit 0\n' "$t/cod2-settings/wine-env.txt" \
    >"$cod2app/Contents/Resources/wine/bin/wine"
chmod 755 "$cod2app/Contents/MacOS/TwoFly" "$cod2app/Contents/Resources/wine/bin/wine"
printf 'fake TwoFly.exe\n' >"$cod2app/Contents/Resources/TwoFly.exe"
printf 'fake-sha\n' >"$cod2app/Contents/Resources/TwoFly.exe.sha256"
: >"$t/cod2-settings/support/prefix/.twofly-ready"
: >"$t/cod2-settings/support/prefix/system.reg"
TWOFLY_MAC_SUPPORT="$t/cod2-settings/support" TWOFLY_MAC_LOGS="$t/cod2-settings/logs" \
    TWOFLY_MAC_GAMES="$t/cod2-settings/games" TWOFLY_TESTMODE=1 \
    limit 60 "$cod2app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
code=$?
check "launcher dry run with a stub Wine: exit code 0" test "$code" = 0
check "the Wine process inherits TWOFLY_COD2_SETTINGS=r_fullscreen=0 com_maxfps=0" \
    eval '[ "$(cat "$t/cod2-settings/wine-env.txt" 2>/dev/null)" = "r_fullscreen=0 com_maxfps=0" ]'
# A Mac with only TwoFly.app: no Games next to it, no shared games folder.
rm -rf "$t/cod2-settings/wine-env.txt" "$t/cod2-settings/games"  # to macOS "games" is a Games folder next to the app
mkdir -p "$t/cod2-settings/home"
HOME="$t/cod2-settings/home" TWOFLY_MAC_SUPPORT="$t/cod2-settings/support" TWOFLY_MAC_LOGS="$t/cod2-settings/logs" \
    TWOFLY_TESTMODE=1 limit 60 "$cod2app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
check "no Games folder anywhere: TwoFly.exe starts, its games folder is ~/Games/TwoFly" eval '[ -f "$t/cod2-settings/wine-env.txt" ] &&
    [ "$(readlink "$t/cod2-settings/support/prefix/drive_c/TwoFly/Games")" = "$t/cod2-settings/home/Games/TwoFly" ]'
# A player from before, with Games next to the TwoFly.dmg he opened: that stays his games folder.
mkdir -p "$t/cod2-settings/before/Games"
ln -sfn "$t/cod2-settings/before/Games" "$t/cod2-settings/support/prefix/drive_c/TwoFly/Games"
HOME="$t/cod2-settings/home" TWOFLY_MAC_SUPPORT="$t/cod2-settings/support" TWOFLY_MAC_LOGS="$t/cod2-settings/logs" \
    TWOFLY_TESTMODE=1 limit 60 "$cod2app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
check "the games folder of an earlier start is kept" test \
    "$(readlink "$t/cod2-settings/support/prefix/drive_c/TwoFly/Games")" = "$t/cod2-settings/before/Games"
rm -rf "$t/cod2-settings/before"

# --- Rosetta 2 ----------------------------------------------------------------------------------------------------
if arch -x86_64 /usr/bin/true 2>/dev/null; then
    note "INFO  Rosetta 2 already installed"
else
    note "INFO  no Rosetta 2: installing it (a user gets the launcher's dialog for this)"
    sudo softwareupdate --install-rosetta --agree-to-license >>"$ev/commands.log" 2>&1
fi
check "Rosetta 2 runs x86_64 code" arch -x86_64 /usr/bin/true

# --- Apple Silicon only -------------------------------------------------------------------------------------------
# The same dry run. An Intel Mac (made up here): the message, its own exit code, nothing made and no Wine started. And the
# launcher under Rosetta 2, where uname -m says x86_64: this is still an Apple Silicon Mac.
rm -rf "$t/cod2-settings/wine-env.txt" "$t/cod2-settings/home" "$t/cod2-settings/support-intel"
mkdir -p "$t/cod2-settings/home"
HOME="$t/cod2-settings/home" TWOFLY_MAC_SUPPORT="$t/cod2-settings/support-intel" TWOFLY_MAC_LOGS="$t/cod2-settings/logs-intel" \
    TWOFLY_TESTMODE=1 TWOFLY_TEST_ARCH=x86_64 limit 60 "$cod2app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
code=$?
sed 's/^/      /' "$t/cod2-settings/logs-intel/launcher.log" | tee -a "$report"
check "Intel Mac: exit code 7 and one message" eval '[ "$code" = 7 ] && [ "$(wc -l <"$t/cod2-settings/logs-intel/launcher.log" | tr -d " ")" = 1 ] &&
    grep -q "message: TwoFly needs a Mac with Apple Silicon (M1 or newer)\.$" "$t/cod2-settings/logs-intel/launcher.log"'
check "Intel Mac: nothing made, Wine not started" eval '[ ! -e "$t/cod2-settings/support-intel" ] && [ -z "$(ls -A "$t/cod2-settings/home")" ] &&
    [ ! -e "$t/cod2-settings/wine-env.txt" ]'
HOME="$t/cod2-settings/home" TWOFLY_MAC_SUPPORT="$t/cod2-settings/support" TWOFLY_MAC_LOGS="$t/cod2-settings/logs" TWOFLY_TESTMODE=1 \
    limit 60 arch -x86_64 /bin/bash "$cod2app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
code=$?
check "the launcher under Rosetta 2 ($(arch -x86_64 /usr/bin/uname -m)): TwoFly.exe starts" eval '[ "$code" = 0 ] && [ -f "$t/cod2-settings/wine-env.txt" ]'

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
# The Windows cloud-placeholder APIs must not crash TwoFly under Wine (cldapi.dll stub; used to abort at start).
check "cloud placeholder APIs do not crash under Wine" limit 90 "$app/Contents/MacOS/TwoFly" --cloud-test

# The patched wow64cpu.dll is really loaded by Wine and takes the Rosetta 2 path. WINEDEBUG=+wow is only set for this
# run; the trace line comes from the patched DLL.
before="$(wc -l <"$ev/logs/launcher.log")"
WINEDEBUG=+wow limit 90 "$app/Contents/MacOS/TwoFly" --cloud-test >>"$ev/commands.log" 2>&1
wow_code=$?
check "run with WINEDEBUG=+wow: launcher exit code 0" test "$wow_code" = 0
check "Wine's wow64cpu takes the Rosetta 2 workaround" eval '
    tail -n +"$((before + 1))" "$ev/logs/launcher.log" | grep -a "rosetta 2 workaround enabled" >/dev/null'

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

# --- DXVK: Direct3D 9 on Metal ------------------------------------------------------------------------------------
# The launcher put it in the prefix at the first start, after its own check (d3d9test.exe) drew the right pictures.
# d3d9test.exe then runs with the variables the launcher gives its programs: with DXVK, after UNDO (Wine's own), and
# as a dummy game started by TwoFly.exe through a second process, as a prelauncher does.
helper="$app/Contents/Resources/mac/macprereqs.sh"
sysdir="$t/support/prefix/drive_c/windows"
dx="$app/Contents/Resources/dxvk"
wlib="$app/Contents/Resources/wine/lib/wine"
note ""
note "--- Direct3D 9: DXVK ($(head -n 1 "$dx/version.txt")) ---"
sed 's/^/      /' "$dx/SHA256SUMS" | tee -a "$report"
ls -l "$dx" | sed 's/^/      /' | tee -a "$report"
note "      GPU: $(system_profiler SPDisplaysDataType 2>/dev/null | grep -E 'Chipset|Metal|Vendor' | tr -s ' \n' ' ' | grep . || echo 'system_profiler names none')"
check "DXVK files in the app match SHA256SUMS" eval '( cd "$dx" && shasum -a 256 -c SHA256SUMS )'
grep -a 'prereqs: dxvk\|prereqs: result: DXVK\|prereqs: Checking Direct3D' "$ev/logs/launcher.log" | sed 's/^/      /' | tee -a "$report"
hget() { /bin/bash "$helper" get "$1"; }
d3d9() {  # d3d9 <name> [arguments]: d3d9test.exe with the variables the launcher sets; output in <name>.txt
    local name="$1" icd="$dx/MoltenVK_icd.json" c
    shift
    ( cd "$dx" && WINEPREFIX="$t/support/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;d3d9=n,b" \
        VK_ICD_FILENAMES="$icd" VK_DRIVER_FILES="$icd" MVK_CONFIG_LOG_LEVEL=3 DXVK_LOG_LEVEL=info DXVK_LOG_PATH=none \
        DXVK_STATE_CACHE=0 limit 45 "$app/Contents/Resources/wine/bin/wine" d3d9test.exe --seconds 5 "$@" ) >"$ev/$name.txt" 2>&1
    c=$?
    grep -aE '^D3D9TEST|^adapter:|MoltenVK version|^info:  DXVK:|^err:' "$ev/$name.txt" | tr -d '\r' | sed 's/^/      /' | tee -a "$report"
    return "$c"
}
dxvk_in_prefix() { cmp -s "$dx/x32/d3d9.dll" "$sysdir/syswow64/d3d9.dll" && cmp -s "$dx/x64/d3d9.dll" "$sysdir/system32/d3d9.dll"; }
wine_in_prefix() { cmp -s "$wlib/i386-windows/d3d9.dll" "$sysdir/syswow64/d3d9.dll" && cmp -s "$wlib/x86_64-windows/d3d9.dll" "$sysdir/system32/d3d9.dll"; }
check "launcher log names the overrides and the Vulkan driver" grep -q 'dxvk: installed_by_us=.*d3d9=n,b.*Resources/dxvk/MoltenVK_icd.json' "$ev/logs/launcher.log"
check "first start: DXVK is on without any action" test "$(hget dxvk.installed_by_us)" = yes
check "first start: d3d9.dll in syswow64 (32-bit) and system32 (64-bit) are DXVK's" dxvk_in_prefix
check "DXVK draws the right pictures" d3d9 d3d9-dxvk
check "it really is DXVK on the newer MoltenVK" eval 'grep -aq "DXVK: v1.10.3" "$ev/d3d9-dxvk.txt" && grep -aq "MoltenVK version 1.4.2" "$ev/d3d9-dxvk.txt"'
# A dummy game: TwoFly.exe -> d3d9test.exe (as prelauncher) -> d3d9test.exe (as the game). Under the name of a game that has
# a Mac app: GAMES on a Mac may show only those.
mkdir -p "$t/games/CoD2 Online"
cp "$dx/d3d9test.exe" "$t/games/CoD2 Online/CoD2Online.exe"
# MoltenVK writes its version to launcher.log here: Wine hides VK_* from Windows programs, so the game cannot tell.
mvk_lines() { grep -a 'MoltenVK version' "$ev/logs/launcher.log" | tr -d '\r'; }
before="$(mvk_lines | wc -l | tr -d ' ')"
MVK_CONFIG_LOG_LEVEL=3 TWOFLY_TAB=games TWOFLY_TEST_PLAY=CoD2Online TWOFLY_D3D9TEST_CHILD=1 TWOFLY_D3D9TEST_LOG="$ev/d3d9-from-twofly.txt" \
    TWOFLY_SCREENSHOT="$ev/twofly-dummy.bmp" TWOFLY_SCREENSHOT_SECONDS=30 \
    limit 120 "$app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1
# The game goes on when TwoFly closes, and a slow virtual Mac needs about those 30 s for it: wait for its last line.
for _ in $(seq 1 60); do grep -q '^D3D9TEST: DONE' "$ev/d3d9-from-twofly.txt" 2>/dev/null && break; sleep 1; done
grep -aE '^env|^d3d9|^adapter|^D3D9TEST' "$ev/d3d9-from-twofly.txt" 2>/dev/null | tr -d '\r' | sed 's/^/      /' | tee -a "$report"
mvk_lines | tail -n +"$((before + 1))" | cut -c1-120 | sed 's/^/      launcher.log: /' | tee -a "$report"
check "TwoFly.exe -> prelauncher -> game: the overrides arrive" eval \
    'grep -q "d3d9test: prelauncher" "$ev/d3d9-from-twofly.txt" && grep -q "^env WINEDLLOVERRIDES=.*d3d9=n,b" "$ev/d3d9-from-twofly.txt"'
check "TwoFly.exe -> prelauncher -> game: the game loads MoltenVK 1.4.2, no other" eval \
    '[ "$(mvk_lines | tail -n +"$((before + 1))" | grep -o "MoltenVK version [0-9.]*" | sort -u)" = "MoltenVK version 1.4.2" ]'
check "TwoFly.exe -> prelauncher -> game: DXVK draws the right pictures" grep -q '^D3D9TEST: DONE' "$ev/d3d9-from-twofly.txt"
check "shader cache in C:\\TwoFly\\dxvk-cache, not in the game folder" eval \
    'ls "$t/support/prefix/drive_c/TwoFly/dxvk-cache/"*.dxvk-cache >/dev/null && [ "$(ls "$t/games/CoD2 Online")" = CoD2Online.exe ]'
rm -rf "$t/games/CoD2 Online"
check "UNDO" /bin/bash "$helper" undo dxvk
check "UNDO: Wine's own d3d9.dll is back, byte for byte" wine_in_prefix
d3d9 d3d9-wine
note "INFO  Wine's own Direct3D 9 on this virtual Mac: exit code $? ($(grep -a '^D3D9TEST' "$ev/d3d9-wine.txt" | tail -n 1 | tr -d '\r'))"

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

# --- Games next to the app: without TWOFLY_MAC_GAMES the Games folder next to TwoFly.app is used -------------------
# (A decoy OneDrive games folder in HOME proves the folder next to the app wins, as next to TwoFly.exe on Windows.)
shared_home="$t/shared-home"
mkdir -p "$shared_home/OneDrive/games/Games" "$t/Applications/Games"
( unset TWOFLY_MAC_GAMES
  HOME="$shared_home" TWOFLY_TAB=games TWOFLY_SCREENSHOT="$ev/twofly-shared.bmp" TWOFLY_SCREENSHOT_SECONDS=8 \
      limit 120 "$app/Contents/MacOS/TwoFly" >>"$ev/commands.log" 2>&1 )
code=$?
check "games next to the app: launcher exit code 0" test "$code" = 0
check "C:\\\\TwoFly\\\\Games links to Games next to TwoFly.app" test \
    "$(readlink "$t/support/prefix/drive_c/TwoFly/Games")" = "$t/Applications/Games"
check "launcher log names the folder next to TwoFly.app" grep -q "next to TwoFly.app in $t/Applications" "$ev/logs/launcher.log"
check "no Mac-only how-to file in the games folder next to the app" test ! -f "$t/Applications/Games/Put your Windows game folders here.txt"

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

# --- The MAC tab, its reminders and its helper (only with an exe built from these sources) ------------------------
# TWOFLY_SMOKE_PREREQS=1 (the workflow sets it when TwoFly.exe was built from the branch). Steam is never really
# installed: the helper's test mode swaps Valve's download for a local file and its installer for a fake steam.exe.
# Rosetta 2 is the real one. Requests go the real way: TwoFly.exe -> requests\ -> watcher -> macprereqs.sh.
if [ "${TWOFLY_SMOKE_PREREQS:-}" = 1 ]; then
    note ""
    note "--- MAC tab and prerequisites ---"
    app_run() {  # app_run <name> <tab> <seconds> [VAR=value ...]: one start through the launcher, TwoFly's screenshot
        local name="$1" tab="$2" secs="$3"
        shift 3
        rm -f "$ev/$name.bmp" "$ev/$name.bmp.txt"
        (
            for kv in "$@"; do export "$kv"; done
            export TWOFLY_TAB="$tab" TWOFLY_SCREENSHOT="$ev/$name.bmp" TWOFLY_SCREENSHOT_SECONDS="$secs"
            limit 300 "$app/Contents/MacOS/TwoFly"
        ) >>"$ev/commands.log" 2>&1
        local c=$?
        [ -f "$ev/$name.bmp" ] && sips -s format png "$ev/$name.bmp" --out "$ev/$name.png" >/dev/null 2>&1
        [ -f "$ev/$name.bmp.txt" ] && { note "      $name.bmp.txt:"; sed 's/^/        /' "$ev/$name.bmp.txt" | tee -a "$report" >/dev/null; }
        return "$c"
    }
    dump_has() { grep -q -- "$2" "$ev/$1.bmp.txt" 2>/dev/null; }
    st_get() { TWOFLY_MAC_SUPPORT="$1" /bin/bash "$app/Contents/Resources/mac/macprereqs.sh" get "$2"; }
    sup="$t/support"
    steamdir="$sup/prefix/drive_c/Program Files (x86)/Steam"
    printf 'fake SteamSetup.exe for the smoke test\n' >"$t/FakeSteamSetup.exe"
    fake=(TWOFLY_PREREQ_TEST=1 TWOFLY_PREREQ_FAKE_STEAM_RUN=1 "TWOFLY_PREREQ_STEAM_URL=file://$t/FakeSteamSetup.exe"
          "TWOFLY_PREREQ_STEAM_SHA256=$(shasum -a 256 "$t/FakeSteamSetup.exe" | cut -d' ' -f1)")

    check "helper is in the bundle" test -x "$app/Contents/Resources/mac/macprereqs.sh"
    check "prereqs.state written at the first start (init)" test -n "$(st_get "$sup" init_done)"
    note "      prereqs.state: $(tr '\n' ' ' <"$sup/prereqs.state")"
    check "steam.existed_before=no (fresh prefix)" test "$(st_get "$sup" steam.existed_before)" = no
    check "status.txt written by the launcher" test -s "$sup/prereqs/status.txt"

    # 0 DXVK on the MAC tab: undone above, so still off after the starts since then; INSTALL and UNDO from the tab
    check "undone DXVK stays off at the next starts" eval 'wine_in_prefix && [ "$(st_get "$sup" dxvk.declined)" = yes ]'
    app_run twofly-mac-dxvk-install mac 40 "TWOFLY_MAC_TEST_ACTION=install dxvk"
    check "install dxvk: request handled by the watcher" grep -q 'prereqs: request [0-9-]*: exit 0: DXVK is on' "$ev/logs/launcher.log"
    check "install dxvk: in the prefix" dxvk_in_prefix
    check "install dxvk: MAC tab shows it with UNDO" dump_has twofly-mac-dxvk-install '^item|dxvk|Direct3D 9 speed-up (DXVK)|installed|On, set up by TwoFly|UNDO|'
    app_run twofly-mac-dxvk-undo mac 20 "TWOFLY_MAC_TEST_ACTION=undo dxvk" TWOFLY_TEST_ANSWER=yes
    check "undo dxvk: Wine's own d3d9.dll is back" wine_in_prefix
    check "undo dxvk: MAC tab offers INSTALL" dump_has twofly-mac-dxvk-undo '^item|dxvk|Direct3D 9 speed-up (DXVK)|missing|Off|INSTALL|'
    /bin/bash "$helper" install dxvk >>"$ev/commands.log" 2>&1

    # 1 MAC tab, Steam missing
    app_run twofly-mac 'mac' 14
    check "MAC tab: start exit code 0" test $? = 0
    check "MAC tab: text dump written" test -s "$ev/twofly-mac.bmp.txt"
    check "MAC tab: status.txt read" dump_has twofly-mac '^status_file|ok'
    check "MAC tab: watcher alive (exe sees the host helper)" dump_has twofly-mac '^watcher|alive'
    check "MAC tab: buttons enabled" dump_has twofly-mac '^buttons|enabled'
    check "MAC tab: marker on the tab (Steam missing)" dump_has twofly-mac '^marker|yes'
    check "MAC tab: Rosetta 2 installed, no UNDO, macOS-managed reason" dump_has twofly-mac '^item|rosetta|Rosetta 2|installed|.*|-|Rosetta 2 is part of macOS'
    check "MAC tab: prefix ready with REMOVE" dump_has twofly-mac '^item|prefix|Windows environment|ready|Ready.*|REMOVE|'
    check "MAC tab: DXVK on, with UNDO" dump_has twofly-mac '^item|dxvk|Direct3D 9 speed-up (DXVK)|installed|On, set up by TwoFly|UNDO|'
    check "MAC tab: Steam missing with INSTALL" dump_has twofly-mac '^item|steam|Steam for Windows|missing|Not installed|INSTALL|'
    check "MAC tab: bundled informational, no buttons" dump_has twofly-mac '^item|bundled|Included in TwoFly.app|included|Included|-|'
    check "a refresh request went exe -> watcher -> helper" grep -q 'prereqs: request [0-9-]*: refresh' "$ev/logs/launcher.log"
    check "MAC tab screenshot" eval 'out="$(bmp_check "$ev/twofly-mac.bmp")" && note "      $out"'

    # 2 reminders while Steam is missing
    app_run twofly-host-nosteam host 8
    check "HOST: reminder while Steam is missing" dump_has twofly-host-nosteam '^reminder|Steam lobbies need Windows Steam'
    check "JOIN (open(1) start above): reminder while Steam is missing" dump_has twofly-join-open '^reminder|Steam lobbies need Windows Steam'
    app_run twofly-games-nosteam games 8
    check "GAMES: text dump written, no reminder" eval '[ -f "$ev/twofly-games-nosteam.bmp.txt" ] && ! grep -q "^reminder|" "$ev/twofly-games-nosteam.bmp.txt"'

    # 3 INSTALL Steam from the MAC tab (fake installer), the real request round trip
    app_run twofly-mac-install mac 25 "${fake[@]}" "TWOFLY_MAC_TEST_ACTION=install steam"
    check "install steam: exit code 0" test $? = 0
    check "install steam: request handled by the watcher" grep -q 'prereqs: request [0-9-]*: exit 0: Steam for Windows is installed' "$ev/logs/launcher.log"
    check "install steam: steam.exe in the prefix" test -f "$steamdir/steam.exe"
    check "install steam: state steam.installed_by_us=yes" test "$(st_get "$sup" steam.installed_by_us)" = yes
    check "install steam: MAC tab shows it with UNDO" dump_has twofly-mac-install '^item|steam|Steam for Windows|installed|Installed by TwoFly|UNDO|'
    check "install steam: no marker any more" dump_has twofly-mac-install '^marker|no'
    check "install steam: TwoFly.exe logged the answer" eval 'grep -rq "mac: install steam finished: exit=0" "$t/data"'

    # 4 reminders gone with Steam there
    app_run twofly-host-steam host 8
    check "HOST: no reminder with Steam" eval '[ -f "$ev/twofly-host-steam.bmp.txt" ] && ! grep -q "^reminder|" "$ev/twofly-host-steam.bmp.txt"'
    app_run twofly-join-steam join 8
    check "JOIN: no reminder with Steam" eval '[ -f "$ev/twofly-join-steam.bmp.txt" ] && ! grep -q "^reminder|" "$ev/twofly-join-steam.bmp.txt"'

    # 5 UNDO Steam (TwoFly installed it): confirmed, removed, the rest of the prefix stays
    app_run twofly-mac-undo mac 25 "${fake[@]}" "TWOFLY_MAC_TEST_ACTION=undo steam" TWOFLY_TEST_ANSWER=yes
    check "undo steam: Steam folder removed" test ! -e "$steamdir"
    check "undo steam: prefix still there" test -f "$sup/prefix/system.reg" -a -f "$sup/prefix/drive_c/TwoFly/TwoFly.exe"
    check "undo steam: state steam.installed_by_us=no" test "$(st_get "$sup" steam.installed_by_us)" = no
    check "undo steam: MAC tab offers INSTALL again" dump_has twofly-mac-undo '^item|steam|Steam for Windows|missing|Not installed|INSTALL|'

    # 6 an install from an older TwoFly: a prefix with Steam, no prereqs.state -> Steam is theirs, never undone
    sup2="$t/support-old"
    mkdir -p "$sup2"
    ditto "$sup/prefix" "$sup2/prefix"
    mkdir -p "$sup2/prefix/drive_c/Program Files (x86)/Steam"
    printf 'their own Steam\n' >"$sup2/prefix/drive_c/Program Files (x86)/Steam/steam.exe"
    cp "$sup/bundled-exe.sha256" "$sup2/"
    # As such a prefix is: with Wine's own d3d9.dll.
    cp "$wlib/i386-windows/d3d9.dll" "$sup2/prefix/drive_c/windows/syswow64/d3d9.dll"
    cp "$wlib/x86_64-windows/d3d9.dll" "$sup2/prefix/drive_c/windows/system32/d3d9.dll"
    app_run twofly-mac-preexisting mac 25 TWOFLY_MAC_SUPPORT="$sup2" "${fake[@]}" "TWOFLY_MAC_TEST_ACTION=!undo steam" TWOFLY_TEST_ANSWER=yes
    check "older install: DXVK is added by itself, as TwoFly's" eval \
        'cmp -s "$dx/x32/d3d9.dll" "$sup2/prefix/drive_c/windows/syswow64/d3d9.dll" && [ "$(st_get "$sup2" dxvk.existed_before)/$(st_get "$sup2" dxvk.installed_by_us)" = no/yes ]'
    check "older install: steam.existed_before=yes" test "$(st_get "$sup2" steam.existed_before)" = yes
    check "older install: Steam row without UNDO, with the reason" dump_has twofly-mac-preexisting '^item|steam|Steam for Windows|installed|Installed (already here before TwoFly)|-|Already here before TwoFly'
    check "older install: a forced undo request is refused by the helper" grep -q 'prereqs: request [0-9-]*: exit 2: Steam was already here before TwoFly' "$ev/logs/launcher.log"
    check "older install: their Steam is still there" test -f "$sup2/prefix/drive_c/Program Files (x86)/Steam/steam.exe"
    check "older install: no reminder (Steam is there)" eval '! grep -q "^steam_ready|no" "$ev/twofly-mac-preexisting.bmp.txt"'

    # 7 REMOVE the Windows environment: confirmed on the tab, removed by the launcher after TwoFly closed
    app_run twofly-mac-remove mac 20 TWOFLY_MAC_SUPPORT="$sup2" "TWOFLY_MAC_TEST_ACTION=undo prefix" TWOFLY_TEST_ANSWER=yes
    check "remove prefix: MAC tab showed KEEP while pending" dump_has twofly-mac-remove '^item|prefix|Windows environment|remove_pending|.*|KEEP|'
    check "remove prefix: prefix gone after TwoFly closed" test ! -e "$sup2/prefix"
    check "remove prefix: games folder untouched" test -f "$t/games/Wine Notepad/notepad.exe"
    check "remove prefix: settings untouched" test -d "$t/data"
    check "remove prefix: logged" grep -q "removed $sup2/prefix" "$ev/logs/launcher.log"
    check "remove prefix: state remove_pending=no, Steam not claimed" test "$(st_get "$sup2" prefix.remove_pending)/$(st_get "$sup2" steam.installed_by_us)" = no/no
    # Could a Windows program run a macOS script directly? Wine's "start /unix" (ShellExecute on a Unix path) is the
    # usual candidate; record what it does here. Information only: TwoFly uses the watcher.
    probe="$t/probe.sh"
    printf '#!/bin/bash\ntouch "%s"\n' "$t/probe-ran" >"$probe"
    chmod 755 "$probe"
    WINEPREFIX="$sup/prefix" WINEDEBUG=-all limit 30 "$app/Contents/Resources/wine/bin/wine" start /wait /unix "$probe" >>"$ev/commands.log" 2>&1
    pc=$?
    sleep 5
    if [ -e "$t/probe-ran" ]; then note "INFO  wine start /unix <script>: the script ran (exit $pc)"
    else note "INFO  wine start /unix <script>: the script did not run (exit $pc)"; fi
    ps -axo pid,command | grep -E 'Terminal|TextEdit|Xcode' | grep -v grep | sed 's/^/        open after start \/unix: /' | tee -a "$report" >/dev/null
    cp "$sup/prereqs.state" "$ev/prereqs.state" 2>/dev/null
    cp "$sup/prereqs/status.txt" "$ev/status.txt" 2>/dev/null
    cp "$sup2/prereqs.state" "$ev/prereqs-older-install.state" 2>/dev/null
fi

# --- GamesMac: a Mac app next to Games starts its game on its own runtime, through the helper ----------------------
# Only with an exe built from these sources. The package is laid out as cod2-online's Call of Duty 2.app (the manifest in
# Contents/Resources, a launcher that came without its exec bit). The runtime is the "test" one (a file:/// archive,
# accepted in test mode only) with a fake wine that records how it was started; the game is Wine's notepad named
# CoD2Online.exe, so the card is CoD2's. TWOFLY_TEST_PLAY presses PLAY; TwoFly's screenshots show each step.
if [ "${TWOFLY_SMOKE_PREREQS:-}" = 1 ]; then
    note ""
    note "--- GamesMac ---"
    gm="$t/gamesmac"
    gmgame="$gm/games/Games/CoD2 Online"
    gmapp="$gm/games/GamesMac/Call of Duty 2.app"
    gmpkg="$gmapp/Contents/Resources"
    mkdir -p "$gmgame" "$gmpkg" "$gmapp/Contents/MacOS" "$gm/games/GamesMac/Empty" "$gm/rt/fake/bin" "$gm/profile/CoD2-Online" "$gm/data"
    printf '#!/bin/bash\nexit 0\n' >"$gmapp/Contents/MacOS/Call of Duty 2"
    chmod 644 "$gmapp/Contents/MacOS/Call of Duty 2"
    cp "$app/Contents/Resources/wine/lib/wine/i386-windows/notepad.exe" "$gmgame/CoD2Online.exe"
    printf 'fake game data' >"$gmgame/CoD2Online.bin"
    printf '0.2.28' >"$gm/profile/CoD2-Online/mod-version.txt"
    rec="$gm/wine-calls.txt"
    cat >"$gm/rt/fake/bin/wine" <<EOF
#!/bin/bash
# The smoke test's runtime: records how it is started. "wineboot" makes a prefix.
if [ "\$1" = wineboot ]; then mkdir -p "\$WINEPREFIX/drive_c"; : >"\$WINEPREFIX/system.reg"; echo "wineboot \$*" >>"$rec"; exit 0; fi
# As Mach9 when it may not open the game (test e on an M4: chmod 000; macOS Don't Allow is refused the same way)
if [ ! -r ./CoD2Online.exe ]; then
    echo "Application could not be started, or no application associated with the specified file."
    echo "ShellExecuteEx failed: File not found."
    exit 1
fi
{
    echo "start: \$*"
    echo "cwd: \$(pwd)"
    echo "WINEPREFIX=\${WINEPREFIX:-}"
    echo "TWOFLY_MAC=\${TWOFLY_MAC:-}"
    echo "MTLD3D_CONFIG=\${MTLD3D_CONFIG:-}"
    echo "TWOFLY_COD2_SETTINGS=\${TWOFLY_COD2_SETTINGS:-}"
    echo "WINEDLLOVERRIDES=\${WINEDLLOVERRIDES:-}"
    echo "VK_ICD_FILENAMES=\${VK_ICD_FILENAMES:-}"
    echo "DXVK_STATE_CACHE_PATH=\${DXVK_STATE_CACHE_PATH:-}"
} >>"$rec"
sleep 8
exit 0
EOF
    printf '#!/bin/bash\nexit 0\n' >"$gm/rt/fake/bin/wineserver"
    chmod 755 "$gm/rt/fake/bin/wine" "$gm/rt/fake/bin/wineserver"
    tar -czf "$gm/fake-runtime.tar.gz" -C "$gm/rt" fake
    gmsha="$(shasum -a 256 "$gm/fake-runtime.tar.gz" | cut -d' ' -f1)"
    gmsize="$(stat -f %z "$gm/fake-runtime.tar.gz")"
    gm_manifest() {  # gm_manifest <min macOS>
        cat >"$gmpkg/twofly.json" <<EOF
{
  "schema": 1, "type": "mac", "id": "call-of-duty-2", "title": "Call of Duty 2 Online", "version": "1.0.0",
  "runtime": { "name": "test", "tag": "t1", "url": "file://$gm/fake-runtime.tar.gz", "sha256": "$gmsha", "size": $gmsize,
               "min_macos": "$1", "arch": "arm64", "wine": "fake/bin/wine" },
  "exe": "../../Games/CoD2 Online/CoD2Online.exe",
  "args": ["--from-package"],
  "env": { "TWOFLY_MAC": "1", "MTLD3D_CONFIG": "cursor.software=true" },
  "settings": { "env": "TWOFLY_COD2_SETTINGS", "values": { "r_fullscreen": "0", "com_maxfps": "0" } }
}
EOF
    }
    gm_run() {  # gm_run <name> <seconds> [VAR=value ...]: one start through the launcher, with the GamesMac test folders
        local name="$1" secs="$2" b
        shift 2
        (
            for kv in "$@"; do export "$kv"; done
            export TWOFLY_MAC_GAMES="${gmgames:-$gm/games/Games}" TWOFLY_TEST_DATA="${gmdata:-$gm/data}" TWOFLY_TEST_PROFILE_ROOT="$gm/profile" \
                TWOFLY_TAB=games TWOFLY_SCREENSHOT="$ev/$name.bmp" TWOFLY_SCREENSHOT_SECONDS="$secs" TWOFLY_GAMESMAC_SHOTS="$ev/$name"
            limit 400 "$app/Contents/MacOS/TwoFly"
        ) >>"$ev/commands.log" 2>&1
        for b in "$ev/$name"*.bmp; do [ -f "$b" ] && sips -s format png "$b" --out "${b%.bmp}.png" >/dev/null 2>&1; done
        for b in "$ev/$name"*.bmp.txt; do [ -f "$b" ] && { note "      $(basename "$b"):"; sed 's/^/        /' "$b" | tee -a "$report" >/dev/null; }; done
        return 0
    }
    gmlog="$ev/logs/gamesmac.log"
    gmtwofly() { cat "$gm/data/logs/"*.log 2>/dev/null; }

    check "GamesMac helper is in the bundle" test -x "$app/Contents/Resources/mac/gamesmac.sh"
    # The helper's front watcher (brings the game's window to the front; not run in test mode): its JXA compiles here
    awk '/^front_watch\(\) \{/{f=1} f && /<<.EOF.$/{g=1; next} g && /^EOF$/{exit} g{print}' \
        "$app/Contents/Resources/mac/gamesmac.sh" >"$gm/front.js"
    check "GamesMac: the front watcher's JXA compiles (osacompile)" eval '[ -s "$gm/front.js" ] && osacompile -l JavaScript -o "$gm/front.scpt" "$gm/front.js"'
    # 1 A Mac that is too old for the package: the card keeps the Windows route, nothing is asked of the helper
    gm_manifest 99.0
    gm_run gamesmac-old 12
    check "macOS older than the package: GAMES shows the CoD2 card on the Windows route" grep -q 'card|Call of Duty 2 Online|windows' "$ev/gamesmac-old.bmp.txt"
    check "the log says why" eval 'gmtwofly | grep -q "keeps the Windows route: macOS .* is older than 99.0"'
    check "launcher: GamesMac next to the games folder, as C:\\TwoFly\\GamesMac" eval 'grep -q "GamesMac: $gm/games/GamesMac" "$ev/logs/launcher.log" && [ -L "$t/support/prefix/drive_c/TwoFly/GamesMac" ]'
    check "launcher: the helper started" grep -q 'gamesmac: helper for ' "$ev/logs/launcher.log"
    check "launcher: the Mac app's launcher is executable again (it came without its exec bit)" eval '[ -x "$gmapp/Contents/MacOS/Call of Duty 2" ] && grep -q "the launcher of Call of Duty 2.app is executable again" "$ev/logs/launcher.log"'

    # 2 PLAY on a Mac that fits: the runtime once (SHA-256 checked), its own prefix, the game with the package's settings
    gm_manifest 11.0
    : >"$rec"
    gm_run gamesmac-play 40 TWOFLY_TEST_PLAY=CoD2Online
    note "      wine-calls.txt:"
    sed 's/^/        /' "$rec" | tee -a "$report" >/dev/null
    check "PLAY went through GamesMac (TwoFly log)" eval 'gmtwofly | grep -q "through GamesMac (test t1, package 1.0.0"'
    check "helper: runtime downloaded, SHA-256 checked, unpacked" eval 'grep -q "SHA-256 ok ($gmsha)" "$gmlog" && grep -q "runtime test t1 ready" "$gmlog" && [ -f "$t/support/runtimes/test-t1/.twofly-runtime" ]'
    check "helper: its own prefix (prefix-test), with C:\\TwoFly\\Games -> the games folder" eval '[ -f "$t/support/prefix-test/.twofly-ready" ] && [ "$(readlink "$t/support/prefix-test/drive_c/TwoFly/Games")" = "$gm/games/Games" ]'
    check "the game was started as C:\\TwoFly\\Games\\... with the package's and TwoFly's arguments" grep -qF 'start: C:\TwoFly\Games\CoD2 Online\CoD2Online.exe --from-package' "$rec"
    check "...in the game's folder" grep -qF "cwd: $(cd "$gmgame" && pwd -P)" "$rec"
    check "...in the runtime's own prefix" grep -qF "WINEPREFIX=$t/support/prefix-test" "$rec"
    check "...with the package's environment and dvar settings" eval 'grep -q "^TWOFLY_MAC=1$" "$rec" && grep -q "^MTLD3D_CONFIG=cursor.software=true$" "$rec" && grep -q "^TWOFLY_COD2_SETTINGS=r_fullscreen=0 com_maxfps=0$" "$rec"'
    check "...and nothing of TwoFly's own Wine (DLL overrides, MoltenVK, DXVK)" eval 'grep -q "^WINEDLLOVERRIDES=$" "$rec" && grep -q "^VK_ICD_FILENAMES=$" "$rec" && grep -q "^DXVK_STATE_CACHE_PATH=$" "$rec"'
    check "the bar while it runs (TwoFly's screenshot)" grep -q 'bar|.*Call of Duty 2 Online is running' "$ev/gamesmac-play-running.bmp.txt"
    check "status back after the game: exited with 0, no bar, one CoD2 card on the GamesMac route" eval 'gmtwofly | grep -q "exited, exit code 0" && ! grep -q "^bar|" "$ev/gamesmac-play.bmp.txt" && [ "$(grep -c "^card|Call of Duty 2 Online|mac|v0.2.28" "$ev/gamesmac-play.bmp.txt")" = 1 ]'

    # 3 The second PLAY: the runtime and the prefix are kept
    gm_run gamesmac-again 30 TWOFLY_TEST_PLAY=CoD2Online
    check "second PLAY: the runtime is not downloaded again, the prefix not made again" eval '[ "$(grep -c "downloading file://" "$gmlog")" = 1 ] && [ "$(grep -c "creating the prefix" "$gmlog")" = 1 ] && [ "$(grep -c "^start: " "$rec")" = 2 ]'
    sleep 3
    check "the helper stops when TwoFly and the game are gone" eval '[ ! -f "$t/support/gamesmac/helper.pid" ] && grep -q "helper stopped" "$gmlog"'

    # 4 Wine may not open the game (the folder's permissions here; macOS Don't Allow fails the same way): TwoFly says why
    chmod 000 "$gmgame/CoD2Online.exe"
    gm_run gamesmac-denied 25 TWOFLY_TEST_PLAY=CoD2Online
    chmod 644 "$gmgame/CoD2Online.exe"
    check "Wine may not read the game: the reason on TwoFly's status line (not 'lost track'), no bar" eval 'grep -q "^status|Call of Duty 2 Online did not start: Wine may not read the game (access denied)" "$ev/gamesmac-denied-failed.bmp.txt" && ! grep -q "lost track" "$ev/gamesmac-denied-failed.bmp.txt" && ! grep -q "^bar|" "$ev/gamesmac-denied-failed.bmp.txt"'
    check "...and in the helper's log" grep -q "failed: Wine may not read the game (access denied, exit code 1)" "$gmlog"
    cp "$gmpkg/twofly.json" "$ev/gamesmac-package.json"
    cp "$rec" "$ev/gamesmac-wine-calls.txt"
    cp "$t/support/gamesmac/runs/"*.status "$ev/" 2>/dev/null

    # 5 The Mac app that goes with a game comes by itself, from made-up releases: first the helper alone, as TwoFly.sh starts it
    note ""
    note "--- the Mac app that goes with a game ---"
    python3 -I - "$gm/rel" "$gmpkg/twofly.json" "$gm" <<'EOF'
import hashlib, json, os, sys, zipfile
root, manifest, out = sys.argv[1], json.load(open(sys.argv[2])), sys.argv[3]
APP, ASSET = 'Call of Duty 2.app', 'CoD2Online-mac-app.zip'
PLIST = ('<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleExecutable</key>'
         '<string>Call of Duty 2</string></dict></plist>')
def release(name, extra=(), sums='{sha} *{asset}', keep=None, app=True, **changes):
    m = json.loads(json.dumps(manifest))
    m['runtime'].update({k: changes.pop(k) for k in list(changes) if k in m['runtime']})
    m.update(changes)
    entries = [(APP + '/Contents/Info.plist', PLIST, 0o100644), (APP + '/Contents/MacOS/Call of Duty 2', '#!/bin/bash\n', 0o100644),
               (APP + '/Contents/Resources/twofly.json', json.dumps(m, indent=2), 0o100644)] if app else []
    os.makedirs(os.path.join(root, name))
    path = os.path.join(root, name, ASSET)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        for file, data, mode in entries + list(extra):
            info = zipfile.ZipInfo(file, (2026, 1, 1, 0, 0, 0))
            info.create_system, info.external_attr, info.compress_type = 3, mode << 16, zipfile.ZIP_DEFLATED
            z.writestr(info, data)
    data = open(path, 'rb').read()[:keep]
    open(path, 'wb').write(data)
    line = sums.format(sha=hashlib.sha256(data).hexdigest(), asset=ASSET)
    open(os.path.join(root, name, 'checksums.txt'), 'wb').write(('0' * 64 + ' *manifest.json\r\n' + line + '\r\n').encode())
release('good')
release('macos', min_macos='99.0')
release('cpu', arch='x86_64')
release('id', id='another-game')
release('sum', sums='1' * 64 + ' *{asset}')
release('unlisted', sums='{sha} *another.zip')
release('broken', keep=400)
release('up', [('../evil.txt', 'x', 0o100644)])
release('inside', [(APP + '/../../evil.txt', 'x', 0o100644)])
release('absolute', [(out + '/evil.txt', 'x', 0o100644)])
release('link', [(APP + '/Contents/out', out, 0o120777), (APP + '/Contents/out/evil.txt', 'x', 0o100644)])
release('two', [('Other.app/Contents/Info.plist', PLIST, 0o100644)])
release('none', [('readme.txt', 'x', 0o100644)], app=False)
EOF
    # gm_app <name> <release folder or URL> [test mode, else 1] [game exe, else CoD2's] [what happens meanwhile, else 2 s nothing]: the
    # helper's loop with that game in <name>/Games/TwoFly
    gm_app() {
        local g="$gm/app-$1" owner exe="${4:-CoD2 Online/CoD2Online.exe}"
        mkdir -p "$g/Games/TwoFly/${exe%/*}"
        : >"$g/Games/TwoFly/$exe"
        ${5:-sleep 2} &
        owner=$!
        limit 300 env -i HOME="$HOME" PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$t" LANG=en_US.UTF-8 TWOFLY_MAC_SUPPORT="$g/support" \
            TWOFLY_MAC_LOGS="$g/logs" TWOFLY_GAMESMAC_GAMES="$g/Games/TwoFly" TWOFLY_TESTMODE="${3-1}" TWOFLY_TEST_GAMESMAC_URL="$2" \
            /bin/bash "$app/Contents/Resources/mac/gamesmac.sh" serve "$owner"
        grep 'mac app' "$g/logs/gamesmac.log" | tail -n 1 | sed "s/^/      $1: /" | tee -a "$report"
        return 0
    }
    gm_placed() { [ -x "$1/GamesMac/Call of Duty 2.app/Contents/MacOS/Call of Duty 2" ] && [ "$(ls -A "$1/GamesMac")" = "Call of Duty 2.app" ]; }
    gm_nothing() {  # gm_nothing <name> <reason in the log>
        [ ! -e "$gm/app-$1/Games/GamesMac" ] && [ ! -e "$gm/app-$1/support/gamesmac/app-call-of-duty-2" ] &&
            [ -z "$(find "$gm" -name evil.txt)" ] && grep -q "not placed: .*$2" "$gm/app-$1/logs/gamesmac.log"
    }
    gm_app good "$gm/rel/good"
    check "the Mac app is next to the games folder (~/Games/TwoFly -> ~/Games/GamesMac), its launcher executable, nothing else" gm_placed "$gm/app-good/Games"
    check "...the same files as in the release, without a quarantine flag" eval 'unzip -q "$gm/rel/good/CoD2Online-mac-app.zip" -d "$gm/unzipped" && diff -r "$gm/unzipped" "$gm/app-good/Games/GamesMac" && ! xattr -r "$gm/app-good/Games/GamesMac" | grep quarantine'
    gm_app good "$gm/rel/good"
    check "the next start does not get it again" test "$(grep -c 'without its Mac app' "$gm/app-good/logs/gamesmac.log")" = 1
    gm_back() {  # once the app is there: the game deleted in TwoFly, which takes the app along, and downloaded again
        local g="$gm/app-back/Games" i=0
        until gm_placed "$g" || [ "$i" -ge 40 ]; do sleep 0.5; i=$((i + 1)); done
        rm -r "$g/TwoFly/CoD2 Online" "$g/GamesMac/Call of Duty 2.app" || return
        sleep 4
        [ -z "$(ls -A "$g/GamesMac")" ] && : >"$gm/stayed-away"
        mkdir "$g/TwoFly/CoD2 Online" && : >"$g/TwoFly/CoD2 Online/CoD2Online.exe"
        i=0
        until gm_placed "$g" || [ "$i" -ge 40 ]; do sleep 0.5; i=$((i + 1)); done
    }
    gm_app back "$gm/rel/good" 1 "" gm_back
    check "a deleted game: its Mac app stays away, and comes back after a new download, in the same session" eval '[ -e "$gm/stayed-away" ] && gm_placed "$gm/app-back/Games"'
    while IFS='|' read -r c why what; do
        gm_app "$c" "$gm/rel/$c"
        check "nothing placed: $what" gm_nothing "$c" "$why"
    done <<'EOF'
macos|needs .* and macOS 99.0|this macOS is older than the manifest's
cpu|needs .* this Mac is|a Mac with another processor
id|is not the Mac app of|a manifest of another game
sum|is not in checksums.txt|a wrong checksum
unlisted|is not in checksums.txt|not listed in checksums.txt
broken|is damaged|half a zip
up|is damaged|a path to the folder above
inside|is damaged|a path out of the app
absolute|is damaged|an absolute path
link|is damaged|a symlink
two|is damaged|two apps
none|is damaged|no app
EOF
    gm_app offline http://127.0.0.1:9
    check "nothing placed: no connection" gm_nothing offline "the download failed"
    gm_app offline "$gm/rel/good"
    check "...and the next start gets it" gm_placed "$gm/app-offline/Games"
    mkdir -p "$gm/app-own/Games/GamesMac/My CoD2.app/Contents/Resources" "$gm/app-name/Games/GamesMac/Call of Duty 2.app"
    cp "$gmpkg/twofly.json" "$gm/app-own/Games/GamesMac/My CoD2.app/Contents/Resources/"
    gm_app own "$gm/rel/good"
    check "a package of the game that is there stays the only one, nothing is asked" eval '[ "$(ls -A "$gm/app-own/Games/GamesMac")" = "My CoD2.app" ] && ! grep -q "mac app" "$gm/app-own/logs/gamesmac.log"'
    gm_app name "$gm/rel/good"
    check "an app with that name but no manifest is not overwritten" eval '[ -z "$(ls -A "$gm/app-name/Games/GamesMac/Call of Duty 2.app")" ] && [ "$(ls -A "$gm/app-name/Games/GamesMac")" = "Call of Duty 2.app" ]'
    # Not in test mode: the real release, taken when macOS is new enough
    gm_app real "" ""
    check "the real release: the whole app, or nothing and the reason" eval 'gm_placed "$gm/app-real/Games" || gm_nothing real ""'
    gm_app real4 "" "" "CoD4 MW Online/CoD4 MW 1.7.exe"
    check "the real release of Call of Duty 4: the same" eval '
        [ "$(ls -A "$gm/app-real4/Games/GamesMac" 2>/dev/null)" = "Call of Duty 4.app" ] && [ -x "$gm/app-real4/Games/GamesMac/Call of Duty 4.app/Contents/MacOS/Call of Duty 4" ] ||
            { [ ! -e "$gm/app-real4/Games/GamesMac" ] && grep -q "mac app call-of-duty-4: not placed: Call of Duty 4.app needs arm64 and macOS" "$gm/app-real4/logs/gamesmac.log"; }'

    # 6 In TwoFly itself: a release that is not right, then the next start with a good one. gm_gone: the helper of the start
    # before has ended (it takes a second; a start that finds it still there goes on with it, and with what it tried).
    gm_gone() { for _ in $(seq 1 30); do [ -f "$t/support/gamesmac/helper.pid" ] || return 0; sleep 0.5; done; }
    gmgames="$gm/start/Games/TwoFly"
    gmdata="$gm/start/data"
    mkdir -p "$gmgames" "$gmdata"
    cp -R "$gmgame" "$gmgames/"
    gm_run gamesmac-app-bad 14 TWOFLY_TEST_GAMESMAC_URL="$gm/rel/sum"
    check "a release that is not right: TwoFly shows the CoD2 card on the Windows route" eval 'grep -q "^card|Call of Duty 2 Online|windows" "$ev/gamesmac-app-bad.bmp.txt" && [ ! -e "$gm/start/Games/GamesMac" ]'
    gm_gone
    gm_run gamesmac-app-start 16 TWOFLY_TEST_GAMESMAC_URL="$gm/rel/good"
    check "the next start: the app is placed and its card on the GamesMac route, in the same session" eval 'gm_placed "$gm/start/Games" && grep -q "^card|Call of Duty 2 Online|mac" "$ev/gamesmac-app-start.bmp.txt"'

    # 7 Right after a download in TwoFly, from a small server with made-up files (the exe is Wine's hostname)
    gm_gone
    gmgames="$gm/dl/Games/TwoFly"
    gmdata="$gm/dl/data"
    mkdir -p "$gmgames" "$gmdata"
    cat >"$gm/server.py" <<'EOF'
import hashlib, json, sys
from http.server import BaseHTTPRequestHandler
from socketserver import ThreadingTCPServer  # not http.server's: that asks DNS for this Mac's name first, which can take long
exe, port_file = sys.argv[1:]
data = {'CoD2 Online/CoD2Online.exe': open(exe, 'rb').read(), 'CoD2 Online/CoD2Online.bin': b'made-up game data' * 99}
sha = lambda b: hashlib.sha256(b).hexdigest()
files = [{'path': p, 'size': len(b), 'sha256': sha(b), 'chunks': [sha(b)]} for p, b in data.items()]
game = {'id': 'call-of-duty-2', 'title': 'Call of Duty 2', 'version': '0.2.5', 'published': '2026-01-01T00:00:00Z',
        'files': files, 'size': sum(f['size'] for f in files)}
answers = {'/c/' + sha(b): b for b in data.values()}
answers['/list.json'] = json.dumps({'format': 1, 'chunk': 32 * 1048576, 'games': [game]}).encode()
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        body = answers.get(self.path) if self.headers.get('Authorization') == 'Bearer Test-0123456789abcdef' else None
        self.send_response(200 if body else 404)
        self.send_header('Content-Length', str(len(body or b'')))
        self.end_headers()
        self.wfile.write(body or b'')
server = ThreadingTCPServer(('127.0.0.1', 0), Handler)
open(port_file, 'w').write(str(server.server_address[1]))
server.serve_forever()
EOF
    python3 -I "$gm/server.py" "$app/Contents/Resources/wine/lib/wine/i386-windows/hostname.exe" "$gm/port.txt" >>"$ev/commands.log" 2>&1 &
    gmserver=$!
    for _ in $(seq 1 60); do [ -s "$gm/port.txt" ] && break; sleep 0.5; done
    gm_run gamesmac-app-download 45 TWOFLY_TEST_GAMESMAC_URL="$gm/rel/good" TWOFLY_TEST_API=http://127.0.0.1:9 \
        TWOFLY_TEST_LINK="http://127.0.0.1:$(cat "$gm/port.txt")/#Test-0123456789abcdef" TWOFLY_TEST_DOWNLOAD=get:call-of-duty-2
    kill "$gmserver" 2>/dev/null
    grep -aE 'start, version|download: |gamesmac: ' "$gmdata/logs/twofly.log" | tr -d '\r' | sed 's/^/      /' | tee -a "$report"
    check "download in TwoFly: the game is in the games folder, its Mac app next to it" eval 'cmp "$gmgames/CoD2 Online/CoD2Online.exe" "$app/Contents/Resources/wine/lib/wine/i386-windows/hostname.exe" && gm_placed "$gm/dl/Games"'
    check "...TwoFly's log: downloaded, then the card on the GamesMac route, without a restart" eval '
        [ "$(grep -c "start, version" "$gmdata/logs/twofly.log")" = 1 ] &&
        awk "/download: call-of-duty-2 .*in place/ { d = 1 } d && /route: the card of Call of Duty 2 Online starts it through GamesMac/ { r = 1 } END { exit !r }" "$gmdata/logs/twofly.log"'
    check "...and its card on GAMES" grep -q '^card|Call of Duty 2 Online|mac' "$ev/gamesmac-app-download.bmp.txt"
    cp "$gmdata/logs/twofly.log" "$ev/gamesmac-app-download.log" 2>/dev/null
    gmgames="" gmdata=""
fi

# --- Without a window: Wine itself in the same prefix -------------------------------------------------------------
wine="$app/Contents/Resources/wine/bin/wine"
out="$(WINEPREFIX="$t/support/prefix" WINEDEBUG=-all limit 120 "$wine" cmd /c echo twofly-smoke-ok 2>>"$ev/commands.log" | tr -d '\r')"
if [ "$out" = twofly-smoke-ok ]; then pass "wine cmd /c echo"; else fail "wine cmd /c echo gave '$out'"; fi
note "      $(WINEPREFIX="$t/support/prefix" limit 60 "$wine" --version 2>&1)"
WINEPREFIX="$t/support/prefix" "$app/Contents/Resources/wine/bin/wineserver" -k >/dev/null 2>&1

# --- Opened straight from Downloads (app translocation) -----------------------------------------------------------
# macOS then runs the app from a random read-only place, another one at every start. Here: a read-only copy with such a
# path that moves between two starts, in a home of its own, without test folders and without a Games folder anywhere.
note ""
note "--- an app with a read-only path that changes ---"
ro="$t/translocated"
rosup="$ro/home/Library/Application Support/TwoFly"
rologs="$ro/home/Library/Logs/TwoFly"
mkdir -p "$ro/home" "$ro/data" "$ro/AppTranslocation/first/d"
cp -Rcp "$app" "$ro/AppTranslocation/first/d/"
chmod -R a-w "$ro/AppTranslocation/first/d"
for place in first second; do
    [ "$place" = second ] && mv "$ro/AppTranslocation/first" "$ro/AppTranslocation/second"
    (
        unset TWOFLY_MAC_SUPPORT TWOFLY_MAC_GAMES TWOFLY_MAC_LOGS
        export HOME="$ro/home" TWOFLY_TEST_DATA="$ro/data" TWOFLY_TAB=games
        export TWOFLY_SCREENSHOT="$ev/twofly-readonly-$place.bmp" TWOFLY_SCREENSHOT_SECONDS=8
        limit 600 "$ro/AppTranslocation/$place/d/TwoFly.app/Contents/MacOS/TwoFly"
    ) >>"$ev/commands.log" 2>&1
    code=$?
    check "$place place: TwoFly opens and closes normally" eval '[ "$code" = 0 ] && bmp_check "$ev/twofly-readonly-$place.bmp"'
    check "$place place: Wine runs from there" grep -q "wine: $ro/AppTranslocation/$place/d/TwoFly.app/" "$rologs/launcher.log"
    check "$place place: the games folder is ~/Games/TwoFly" test "$(readlink "$rosup/prefix/drive_c/TwoFly/Games")" = "$ro/home/Games/TwoFly"
done
check "the GamesMac helper runs from TwoFly's own folder, no file of TwoFly has a path in the app" eval \
    '[ -s "$rosup/gamesmac/gamesmac.sh" ] && grep -q "helper started" "$rologs/gamesmac.log" &&
    ! grep -rq AppTranslocation "$rosup/prereqs.state" "$rosup/prereqs" "$rosup/gamesmac" "$rosup/bundled-exe.sha256"'
note "INFO  Wine's registry names the place that is gone $(cat "$rosup/prefix/"*.reg | grep -c 'AppTranslocation.*first') time(s), the one of now $(cat "$rosup/prefix/"*.reg | grep -c 'AppTranslocation.*second') time(s)"
WINEPREFIX="$rosup/prefix" limit 15 "$app/Contents/Resources/wine/bin/wineserver" -k >/dev/null 2>&1
mkdir -p "$ev/readonly-logs"
cp "$rologs"/*.log "$ev/readonly-logs/" 2>/dev/null
chmod -R u+w "$ro/AppTranslocation"
check "after all starts the app is as it was unpacked (codesign --verify --deep --strict)" codesign --verify --deep --strict "$app"

# --- The games location on SETTINGS: CHANGE..., the question, the move, and the next start --------------------------
# In that same home, with the copy that has no Games next to it. TwoFly.exe presses CHANGE... and answers yes itself; test-pick is the folder instead of the window of
# macOS. All other cases, with disks and crashes: macos/test-location.sh. (Only with an exe built from these sources.)
if [ "${TWOFLY_SMOKE_PREREQS:-}" = 1 ]; then
    note ""
    note "--- the games location ---"
    locnew="$ro/home/My games é"
    locold="$ro/home/Games/TwoFly"
    mkdir -p "$locnew" "$locold/CoD2 Online" "$rosup/prereqs/location"
    locnew="$(cd "$locnew" && pwd -P)"
    cp "$(find "$rosup"/prefix*/drive_c/windows/syswow64 -name notepad.exe 2>/dev/null | head -n 1)" "$locold/CoD2 Online/CoD2Online.exe"
    printf 'fake game data' >"$locold/CoD2 Online/CoD2Online.bin"
    printf 'my notes' >"$locold/notes.txt"
    ( cd "$locold" && find "CoD2 Online" -type f -exec shasum -a 256 {} + ) >"$t/location.sums"
    printf '%s\n' "$locnew" >"$rosup/prereqs/location/test-pick"
    loc_run() {  # loc_run <name> <seconds> [VAR=value ...]
        local name="$1" secs="$2"
        shift 2
        for _ in $(seq 1 30); do [ -f "$rosup/gamesmac/helper.pid" ] || break; sleep 0.5; done
        (
            unset TWOFLY_MAC_SUPPORT TWOFLY_MAC_GAMES TWOFLY_MAC_LOGS
            export HOME="$ro/home" TWOFLY_TEST_DATA="$ro/data" TWOFLY_SCREENSHOT="$ev/$name.bmp" TWOFLY_SCREENSHOT_SECONDS="$secs"
            for kv in "$@"; do export "$kv"; done
            limit 400 "$ro/AppTranslocation/second/d/TwoFly.app/Contents/MacOS/TwoFly"
        ) >>"$ev/commands.log" 2>&1
        [ -f "$ev/$name.bmp" ] && sips -s format png "$ev/$name.bmp" --out "$ev/$name.png" >/dev/null 2>&1
        sed 's/^/      /' "$ev/$name.bmp.txt" 2>/dev/null | tee -a "$report"
    }
    loc_run location-before 8 TWOFLY_TAB=settings
    check "SETTINGS shows ~/Games/TwoFly, not a Windows path" grep -q '^location|~/Games/TwoFly|' "$ev/location-before.bmp.txt"
    loc_run location-move 30 TWOFLY_TAB=settings TWOFLY_TEST_MOVE='wait@4;pick' TWOFLY_TEST_ANSWER=yes
    cat "$ro/data/logs/"*.log | tr -d '\r' | grep -E 'question|mac location|games location' | sed 's/^/      /' | tee -a "$report"
    check "CHANGE...: the question of TwoFly.exe names the folder, the game and the place it comes from" eval 'cat "$ro/data/logs/"*.log | grep -q "question: Keep your games here? | ~/My games é | 1 game .* moves there from ~/Games/TwoFly"'
    check "the game is in the new place with the same files, and not in the old one" eval '( cd "$locnew/Games" && shasum -a 256 -c "$t/location.sums" ) && [ ! -e "$locold/CoD2 Online" ]'
    check "the player's own file stayed" test "$(cat "$locold/notes.txt")" = "my notes"
    check "SETTINGS shows the new place, without a restart" grep -q '^location|~/My games é|' "$ev/location-move.bmp.txt"
    check "C:\\TwoFly\\Games goes there in every Wine prefix" eval '[ -z "$(for l in "$rosup"/prefix*/drive_c/TwoFly/Games; do readlink "$l"; done | grep -vxF "$locnew/Games")" ]'
    loc_run location-next 12 TWOFLY_TAB=games
    check "the next start: launcher and GAMES use the new place" eval 'grep -qF "games folder: $locnew/Games (picked on SETTINGS)" "$rologs/launcher.log" && grep -q "^card|Call of Duty 2 Online|" "$ev/location-next.bmp.txt"'
    # What else has to follow: the Mac app that comes by itself, PLAY, and the trash can
    loc_run location-app 16 TWOFLY_TAB=games TWOFLY_TEST_GAMESMAC_URL="$gm/rel/good"
    check "the Mac app that goes with the game comes in the new place" eval 'gm_placed "$locnew" && [ ! -e "$ro/home/Games/GamesMac/Call of Duty 2.app" ]'
    : >"$rec"
    loc_run location-play 40 TWOFLY_TAB=games TWOFLY_TEST_PLAY=CoD2Online
    check "PLAY starts the game in the new place" grep -qxF "cwd: $locnew/Games/CoD2 Online" "$rec"
    # The trash can is only there for a game that can be downloaded again: with the small server
    python3 -I "$gm/server.py" "$locnew/Games/CoD2 Online/CoD2Online.exe" "$gm/port2.txt" >>"$ev/commands.log" 2>&1 &
    gmserver=$!
    for _ in $(seq 1 60); do [ -s "$gm/port2.txt" ] && break; sleep 0.5; done
    loc_run location-delete 20 TWOFLY_TAB=games TWOFLY_TEST_API=http://127.0.0.1:9 TWOFLY_TEST_LINK="http://127.0.0.1:$(cat "$gm/port2.txt")/#Test-0123456789abcdef" \
        TWOFLY_TEST_DELETE='wait@4;CoD2Online' TWOFLY_TEST_ANSWER=yes
    kill "$gmserver" 2>/dev/null
    check "the trash can deletes the game and its Mac app there, and nothing else" eval '[ -d "$locnew/Games" ] && [ -z "$(ls -A "$locnew/Games")$(ls -A "$locnew/GamesMac" 2>/dev/null)" ] && [ -f "$locold/notes.txt" ]'
    cp "$rologs"/*.log "$ev/readonly-logs/" 2>/dev/null
    cat "$ro/data/logs/"*.log >"$ev/location-twofly.log" 2>/dev/null
fi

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
