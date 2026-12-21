#!/bin/bash
# Unit test of macos/macprereqs.sh with fakes in temporary folders: never installs Rosetta or Steam for real.
#   macos/test-prereqs.sh [evidence dir]
# Runs the helper with macOS's /bin/bash (3.2) when there is one. Writes <evidence>/test-prereqs.txt.
# NO_NETWORK=1 skips the check of Valve's real installer against the pinned SHA-256 (it is downloaded, never run).
set -u

here="$(cd "$(dirname "$0")" && pwd)"
helper="$here/macprereqs.sh"
ev="${1:-$here/../build/test-prereqs}"
mkdir -p "$ev"
ev="$(cd "$ev" && pwd)"
report="$ev/test-prereqs.txt"
: >"$report"
sh_="/bin/bash"
[ -x "$sh_" ] || sh_="bash"
tmpbase="${TMPDIR:-/tmp}"
root="$(mktemp -d "${tmpbase%/}/twofly-prereqs.XXXXXX")"
failed=0
n=0
note() { printf '%s\n' "$*" | tee -a "$report"; }
pass() { n=$((n + 1)); note "PASS  $*"; }
fail() { n=$((n + 1)); note "FAIL  $*"; failed=1; }
ok() { local what="$1"; shift; if "$@"; then pass "$what"; else fail "$what"; fi; }

note "macprereqs.sh unit test, $(date -u '+%Y-%m-%d %H:%M:%S UTC'), $(uname -sm), $("$sh_" --version | head -n 1)"

# A fresh Mac for one case: own support, logs, prefix and fakes. Sets S (support), P (prefix), L (log).
case_no=0
fresh() {
    case_no=$((case_no + 1))
    C="$root/case$case_no"
    S="$C/support"; P="$S/prefix"; L="$C/logs/launcher.log"
    mkdir -p "$C/logs"
    export TWOFLY_MAC_SUPPORT="$S" TWOFLY_MAC_LOGS="$C/logs" TWOFLY_PREREQ_TEST=1
    export TWOFLY_PREREQ_FAKE_ARCH="${1:-arm64}" TWOFLY_PREREQ_FAKE_ROSETTA="$C/rosetta-installed"
    export TWOFLY_PREREQ_FAKE_STEAM_RUN=1 TWOFLY_PREREQ_FAKE_DXVK_CHECK=ok
    export TWOFLY_PREREQ_DXVK_DIR="$C/dxvk" TWOFLY_MAC_WINE="$C/wine"
    unset TWOFLY_DXVK_OFF TWOFLY_PREREQ_DXVK_CHECK_SECONDS TWOFLY_PREREQ_STEAM_URL TWOFLY_PREREQ_STEAM_SHA256 TWOFLY_PREREQ_FAKE_ROSETTA_FAIL
    note ""
    note "--- case $case_no: $2"
}
h() { "$sh_" "$helper" "$@"; }
hq() { "$sh_" "$helper" "$@" >>"$C/out.txt" 2>&1; }
g() { h get "$1"; }
sv() { awk -v k="$1" 'index($0, k "=") == 1 { print substr($0, length(k) + 2) }' "$S/prereqs/status.txt"; }
eq() { [ "$1" = "$2" ] || { note "      got '$1', expected '$2'"; return 1; }; }
make_prefix() { mkdir -p "$P/drive_c/users/me" && touch "$P/.twofly-ready" "$P/system.reg"; }
put_steam() { mkdir -p "$P/drive_c/Program Files (x86)/Steam" && echo theirs >"$P/drive_c/Program Files (x86)/Steam/steam.exe"; }
steam_exe() { [ -f "$P/drive_c/Program Files (x86)/Steam/steam.exe" ]; }
# A Wine with its own two d3d9.dll, the same in the prefix, and a TwoFly.app with DXVK files (named after $1).
sys32() { printf '%s' "$P/drive_c/windows/syswow64/d3d9.dll"; }
sys64() { printf '%s' "$P/drive_c/windows/system32/d3d9.dll"; }
make_wine_d3d9() {
    mkdir -p "$C/wine/lib/wine/i386-windows" "$C/wine/lib/wine/x86_64-windows" "$(dirname "$(sys32)")" "$(dirname "$(sys64)")"
    printf 'MZ Wine builtin DLL 32\n' >"$C/wine/lib/wine/i386-windows/d3d9.dll"
    printf 'MZ Wine builtin DLL 64\n' >"$C/wine/lib/wine/x86_64-windows/d3d9.dll"
    cp "$C/wine/lib/wine/i386-windows/d3d9.dll" "$(sys32)"; cp "$C/wine/lib/wine/x86_64-windows/d3d9.dll" "$(sys64)"
}
make_dxvk() {
    mkdir -p "$C/dxvk/x32" "$C/dxvk/x64"
    printf 'MZ dxvk %s 32\n' "$1" >"$C/dxvk/x32/d3d9.dll"; printf 'MZ dxvk %s 64\n' "$1" >"$C/dxvk/x64/d3d9.dll"
    printf 'DXVK %s\n' "$1" >"$C/dxvk/version.txt"
    ( cd "$C/dxvk" && shasum -a 256 x32/d3d9.dll x64/d3d9.dll version.txt >SHA256SUMS )
}
dxvk_files() { cmp -s "$C/dxvk/x32/d3d9.dll" "$(sys32)" && cmp -s "$C/dxvk/x64/d3d9.dll" "$(sys64)"; }
wine_files() { cmp -s "$C/wine/lib/wine/i386-windows/d3d9.dll" "$(sys32)" && cmp -s "$C/wine/lib/wine/x86_64-windows/d3d9.dll" "$(sys64)"; }
fake_installer() {
    printf 'not really SteamSetup.exe %s\n' "$1" >"$C/SteamSetup.exe"
    export TWOFLY_PREREQ_STEAM_URL="file://$C/SteamSetup.exe"
    export TWOFLY_PREREQ_STEAM_SHA256="$(shasum -a 256 "$C/SteamSetup.exe" | cut -d' ' -f1)"
}
# Git Bash (a quick run on Windows) has sha256sum but no shasum.
if ! command -v shasum >/dev/null; then
    mkdir -p "$root/bin"
    printf '#!/bin/sh\nshift 2\nexec sha256sum "$@"\n' >"$root/bin/shasum"
    chmod +x "$root/bin/shasum"
    PATH="$root/bin:$PATH"
fi

ok "bash 3.2 syntax: macprereqs.sh" "$sh_" -n "$helper"
for f in "$here"/*.sh; do ok "syntax: $(basename "$f")" "$sh_" -n "$f"; done

# 1 fresh Apple Silicon Mac with Rosetta, no prefix yet
fresh arm64 "fresh Apple Silicon Mac with Rosetta, first start"
touch "$C/rosetta-installed"
ok "init succeeds" hq init
ok "rosetta.existed_before=yes" eq "$(g rosetta.existed_before)" yes
ok "rosetta.installed_by_us=no" eq "$(g rosetta.installed_by_us)" no
ok "steam.existed_before=no" eq "$(g steam.existed_before)" no
ok "prefix.existed_before=no" eq "$(g prefix.existed_before)" no
ok "init_done set" test -n "$(g init_done)"
cp "$S/prereqs.state" "$C/state.1"
sleep 1
make_prefix  # the launcher creates the prefix after init
ok "init again succeeds" hq init
ok "init is idempotent (state unchanged byte for byte)" cmp -s "$S/prereqs.state" "$C/state.1"
ok "status succeeds" hq status
st="$S/prereqs/status.txt"
ok "status.txt written" test -s "$st"
cp "$st" "$ev/status-example.txt"
ok "version=1" eq "$(sv version)" 1
ok "updated is unix seconds" eval '[ "$(sv updated)" -gt 1700000000 ]'
ok "items=rosetta,prefix,dxvk,steam,bundled" eq "$(sv items)" rosetta,prefix,dxvk,steam,bundled
for it in rosetta prefix dxvk steam bundled; do
    missing=""
    for f in title detail status status_text existed_before installed_by_us can_install can_undo install_label \
        undo_label undo_confirm reason attention; do
        grep -q "^$it\.$f=" "$st" || missing="$missing $f"
    done
    ok "$it has every contract field${missing:+ (missing:$missing)}" test -z "$missing"
    ok "$it.status is a contract value ($(sv "$it.status"))" eval \
        'case "$(sv $it.status)" in installed|missing|not_needed|ready|remove_pending|included|working|error) true;; *) false;; esac'
    for f in existed_before; do ok "$it.$f is yes|no|unknown" eval 'case "$(sv $it.$f)" in yes|no|unknown) true;; *) false;; esac'; done
    for f in installed_by_us can_install can_undo attention; do ok "$it.$f is yes|no" eval 'case "$(sv $it.$f)" in yes|no) true;; *) false;; esac'; done
done
ok "status.txt has LF line ends only" eval '! grep -q $'"'"'\r'"'"' "$st"'
ok "steam_ready=no" eq "$(sv steam_ready)" no
ok "rosetta installed (already on this Mac), no undo" eq "$(sv rosetta.status)/$(sv rosetta.status_text)/$(sv rosetta.can_undo)" "installed/Installed (already on this Mac)/no"
ok "steam missing, INSTALL offered, attention" eq "$(sv steam.status)/$(sv steam.can_install)/$(sv steam.attention)" missing/yes/yes
ok "prefix ready, REMOVE with confirm" eq "$(sv prefix.status)/$(sv prefix.undo_label)/$(sv prefix.can_undo)" ready/REMOVE/yes
ok "prefix confirm says settings and games stay" eval 'sv prefix.undo_confirm | grep -q "Documents/My Games/TwoFly.*Games/TwoFly stay"'
ok "bundled included, no buttons" eq "$(sv bundled.status)/$(sv bundled.can_install)/$(sv bundled.can_undo)" included/no/no
ok "status prints status.txt too" eval '[ "$(h status | grep -c =)" -eq "$(grep -c = "$st")" ]'

# 2 Rosetta missing, installed by TwoFly, never undone
fresh arm64 "Apple Silicon without Rosetta: TwoFly installs it"
ok "init" hq init
ok "rosetta.existed_before=no" eq "$(g rosetta.existed_before)" no
hq status
ok "rosetta missing, INSTALL offered, attention" eq "$(sv rosetta.status)/$(sv rosetta.can_install)/$(sv rosetta.attention)" missing/yes/yes
TWOFLY_PREREQ_FAKE_ROSETTA_FAIL=1 hq install rosetta
ok "failed Rosetta install: exit 1, state not claimed" eq "$?/$(g rosetta.installed_by_us)" 1/no
ok "install rosetta (fake)" hq install rosetta
ok "rosetta.installed_by_us=yes" eq "$(g rosetta.installed_by_us)" yes
hq status
ok "status: Installed by TwoFly; managed by macOS, no UNDO" eq "$(sv rosetta.status_text)/$(sv rosetta.can_undo)" "Installed by TwoFly; managed by macOS/no"
cp "$S/prereqs.state" "$C/state.before"
hq undo rosetta
ok "undo rosetta refused (exit 2)" eq "$?" 2
ok "undo rosetta: state untouched" cmp -s "$S/prereqs.state" "$C/state.before"
ok "undo rosetta: Rosetta still there" test -e "$C/rosetta-installed"
ok "init after a restart keeps installed_by_us" eval 'hq init && [ "$(g rosetta.installed_by_us)" = yes ]'

# 3 Intel Mac
fresh x86_64 "Intel Mac"
hq init; hq status
ok "rosetta not_needed, no buttons" eq "$(sv rosetta.status)/$(sv rosetta.can_install)/$(sv rosetta.can_undo)/$(sv rosetta.attention)" not_needed/no/no/no
hq install rosetta; code=$?
ok "install rosetta on Intel does nothing (exit 0, fake file not created)" eval '[ $code = 0 ] && [ ! -e "$C/rosetta-installed" ]'

# 4 Steam installed by TwoFly, then undone: only Steam goes
fresh arm64 "Steam installed by TwoFly, then UNDO"
touch "$C/rosetta-installed"; hq init; make_prefix
echo mine >"$P/drive_c/users/me/mine.txt"
fake_installer good
ok "install steam (fake installer, pinned hash override)" hq install steam
ok "steam.exe in the prefix" steam_exe
ok "steam.installed_by_us=yes, existed_before=no" eq "$(g steam.installed_by_us)/$(g steam.existed_before)" yes/no
ok "steam.installed_at set" test -n "$(g steam.installed_at)"
ok "the log says what happened" grep -q "result: Steam for Windows is installed" "$L"
hq init; hq status
ok "restart keeps installed_by_us=yes" eq "$(g steam.installed_by_us)" yes
ok "status: Installed by TwoFly, UNDO offered with confirm" eval '[ "$(sv steam.status_text)/$(sv steam.can_undo)" = "Installed by TwoFly/yes" ] && [ -n "$(sv steam.undo_confirm)" ]'
ok "steam undo_confirm warns about games installed through Steam" eval 'sv steam.undo_confirm | grep -q "Games you installed through this Steam are removed too"'
ok "steam_ready=yes" eq "$(sv steam_ready)" yes
ok "prefix REMOVE confirm mentions Steam goes too" eval 'sv prefix.undo_confirm | grep -q "Windows Steam in it goes too"'
ok "undo steam" hq undo steam
ok "Steam folder gone" eval '[ ! -e "$P/drive_c/Program Files (x86)/Steam" ]'
ok "the rest of the prefix stays" eval '[ -f "$P/drive_c/users/me/mine.txt" ] && [ -f "$P/system.reg" ]'
ok "steam.installed_by_us=no after undo" eq "$(g steam.installed_by_us)" no
hq status
ok "steam missing again, INSTALL offered" eq "$(sv steam.status)/$(sv steam.can_install)" missing/yes

# 5 Steam already in the prefix before TwoFly's state: never claimed, never undone
fresh arm64 "Steam already there (prefix from an older dmg, no state file)"
touch "$C/rosetta-installed"; make_prefix; put_steam
ok "init (legacy prefix)" hq init
ok "steam.existed_before=yes" eq "$(g steam.existed_before)" yes
ok "rosetta.existed_before=yes" eq "$(g rosetta.existed_before)" yes
ok "prefix.existed_before=yes" eq "$(g prefix.existed_before)" yes
ok "legacy prefix noted" eq "$(g init_legacy_prefix)" yes
ok "log says what is there counts as already here" grep -q "counts as already here" "$L"
hq status
ok "status: Installed (already here before TwoFly), no UNDO, reason" eq "$(sv steam.status_text)/$(sv steam.can_undo)/$(sv steam.reason)" "Installed (already here before TwoFly)/no/Already here before TwoFly; TwoFly leaves it alone."
cp "$S/prereqs.state" "$C/state.before"
hq undo steam
ok "undo of preexisting Steam refused (exit 2)" eq "$?" 2
ok "preexisting Steam still there" steam_exe
ok "state untouched" cmp -s "$S/prereqs.state" "$C/state.before"
hq install steam
ok "install steam when it is there: nothing claimed" eq "$(g steam.installed_by_us)" no

# 6 Steam installed by someone else after init: not TwoFly's either
fresh arm64 "Steam appeared later, not through TwoFly"
touch "$C/rosetta-installed"; hq init; make_prefix; put_steam; hq status
ok "status: Installed (not by TwoFly), no UNDO" eq "$(sv steam.status_text)/$(sv steam.can_undo)" "Installed (not by TwoFly)/no"
hq undo steam; code=$?
ok "undo refused (exit 2), Steam stays" eval '[ $code = 2 ] && steam_exe'

# 7 Valve's installer changed: hash mismatch
fresh arm64 "the downloaded installer does not match the pinned SHA-256"
touch "$C/rosetta-installed"; hq init; make_prefix
fake_installer changed
export TWOFLY_PREREQ_STEAM_SHA256=0000000000000000000000000000000000000000000000000000000000000000
cp "$S/prereqs.state" "$C/state.before"
h install steam >"$C/out.txt" 2>&1
ok "refused with exit 3" eq "$?" 3
ok "no steam.exe" eval '! steam_exe'
ok "installed_by_us stays no" eq "$(g steam.installed_by_us)" no
ok "clear English message" grep -q "^result: Valve's Steam installer has changed (SHA-256 [0-9a-f]*), so TwoFly does not run it. Update TwoFly, or install Steam yourself." "$C/out.txt"
ok "log line with both hashes" grep -q "Steam installer SHA-256 [0-9a-f]*, expected 0000" "$L"
hq status
ok "status shows the error, INSTALL offered again" eq "$(sv steam.status)/$(sv steam.can_install)" error/yes
note "      steam.status_text=$(sv steam.status_text)"
unset TWOFLY_PREREQ_STEAM_SHA256
TWOFLY_PREREQ_STEAM_URL="file://$C/does-not-exist.exe" h install steam >"$C/out.txt" 2>&1; code=$?
ok "download failure: exit 1 with a message" eval '[ $code = 1 ] && grep -q "Could not download" "$C/out.txt"'
TWOFLY_PREREQ_TEST=0 TWOFLY_PREREQ_STEAM_SHA256=00 TWOFLY_PREREQ_STEAM_URL="file://$C/SteamSetup.exe" h fetch-steam "$C/dl" >"$C/out.txt" 2>&1
code=$?
if [ "${NO_NETWORK:-}" = 1 ]; then
    note "SKIP  test overrides ignored outside test mode (NO_NETWORK=1)"
else
    ok "overrides ignored outside test mode: the real URL and pin are used (exit $code)" eval '[ $code = 0 ] && grep -q "Downloading https://cdn.akamai.steamstatic.com/client/installer/SteamSetup.exe" "$C/out.txt"'
fi

# 8 removing the prefix: pending, keep, finish
fresh arm64 "REMOVE the Windows environment, KEEP, and the removal after TwoFly closed"
touch "$C/rosetta-installed"; hq init; make_prefix
mkdir -p "$C/games" "$C/settings" "$P/drive_c/TwoFly"
echo game >"$C/games/game.exe"; echo ini >"$C/settings/twofly.ini"
ln -s "$C/games" "$P/drive_c/TwoFly/Games"
ln -s "$C/settings" "$P/drive_c/users/me/Documents"
fake_installer good; hq install steam
ok "undo prefix" hq undo prefix
ok "prefix.remove_pending=yes" eq "$(g prefix.remove_pending)" yes
ok "prefix still there until TwoFly closes" test -f "$P/system.reg"
hq status
ok "status remove_pending, KEEP via undo" eq "$(sv prefix.status)/$(sv prefix.undo_label)/$(sv prefix.can_undo)/$(sv prefix.undo_confirm)" remove_pending/KEEP/yes/
ok "steam cannot be installed meanwhile" eq "$(sv steam.can_undo)$(sv steam.can_install)" yesno
ok "keep prefix" hq keep prefix
ok "prefix.remove_pending=no" eq "$(g prefix.remove_pending)" no
ok "finish-remove without a pending removal does nothing" eval 'hq finish-remove && [ -f "$P/system.reg" ]'
ok "install prefix while pending = keep" eval 'hq undo prefix && hq install prefix && [ "$(g prefix.remove_pending)" = no ]'
hq undo prefix
ok "finish-remove" hq finish-remove
ok "prefix gone" test ! -e "$P"
ok "games folder untouched (symlink not followed)" test -f "$C/games/game.exe"
ok "settings untouched (symlink not followed)" test -f "$C/settings/twofly.ini"
ok "state: remove_pending=no, steam.installed_by_us=no, steam.existed_before=no" eq "$(g prefix.remove_pending)/$(g steam.installed_by_us)/$(g steam.existed_before)" no/no/no
ok "state remembers Steam went with the prefix" test "$(g steam.removed_with_prefix)" != no
ok "log says the prefix was removed" grep -q "removed $P" "$L"
hq status
ok "status: prefix missing, no buttons" eq "$(sv prefix.status)/$(sv prefix.can_undo)" missing/no
# A real games folder inside the prefix (not the symlink) is kept.
make_prefix; mkdir -p "$P/drive_c/TwoFly/Games/Old Game"; echo x >"$P/drive_c/TwoFly/Games/Old Game/old.exe"
hq undo prefix; hq finish-remove
ok "a real C:\\TwoFly\\Games folder is kept" eval 'ls "$S"/Kept*/Games/"Old Game"/old.exe >/dev/null 2>&1'

# 9 the watcher: requests from TwoFly.exe
fresh arm64 "watcher round trip"
touch "$C/rosetta-installed"; hq init; make_prefix; hq status
fake_installer good
sleep 600 &
sleeper=$!
"$sh_" "$helper" watch "$sleeper" >>"$C/watch.out" 2>&1 &
watcher=$!
R="$S/prereqs/requests"
req() {  # req <id> <line>: like the exe, write .tmp then rename; wait for .done
    local i
    for i in $(seq 1 40); do [ -d "$R" ] && break; sleep 0.25; done
    printf '%s\n' "$2" >"$R/$1.tmp" && mv "$R/$1.tmp" "$R/$1.req"
    for i in $(seq 1 120); do [ -f "$R/$1.done" ] && return 0; sleep 0.25; done
    return 1
}
ok "refresh: .done written" req 100-1 refresh
ok "refresh: exit=0 and a message" eq "$(cat "$R/100-1.done")" $'exit=0\nmessage=Status refreshed.'
ok "refresh: .log written" test -f "$R/100-1.log"
ok "refresh: .req and .work gone" eval '[ ! -e "$R/100-1.req" ] && [ ! -e "$R/100-1.work" ]'
ok "watcher.alive is fresh unix seconds" eval '[ $(( $(date +%s) - $(cat "$S/prereqs/watcher.alive") )) -le 10 ]'
ok "install steam: .done" req 100-2 "install steam"
ok "install steam: exit=0" eq "$(head -n 1 "$R/100-2.done")" exit=0
ok "install steam: message" eq "$(sed -n 2p "$R/100-2.done")" "message=Steam for Windows is installed in TwoFly's Windows environment."
ok "install steam: status.txt rewritten before .done" eq "$(sv steam.status)/$(sv steam_ready)" installed/yes
ok "install steam: helper output in .log" grep -q "Downloading file://" "$R/100-2.log"
ok "undo rosetta via request: refused" eval 'req 100-3 "undo rosetta" && [ "$(head -n 1 "$R/100-3.done")" = exit=2 ]'
ok "unknown request refused" eval 'req 100-4 "rm -rf /" && [ "$(head -n 1 "$R/100-4.done")" = exit=2 ] && grep -q "Unknown request" "$R/100-4.done"'
ok "unknown item refused" eval 'req 100-5 "install ../../x" && [ "$(head -n 1 "$R/100-5.done")" = exit=2 ]'
ok "CRLF request works (written by a Windows program)" eval 'printf "refresh\r\n" >"$R/100-6.tmp" && mv "$R/100-6.tmp" "$R/100-6.req" && for i in $(seq 1 40); do [ -f "$R/100-6.done" ] && break; sleep 0.25; done; [ "$(head -n 1 "$R/100-6.done")" = exit=0 ]'
ok "every request in launcher.log" eval '[ $(grep -c "prereqs: request 100-[0-9]*: exit" "$L") -ge 6 ]'
kill "$sleeper"
for i in $(seq 1 20); do kill -0 "$watcher" 2>/dev/null || break; sleep 0.25; done
ok "watcher stops when the watched process ends" eval '! kill -0 $watcher 2>/dev/null'
ok "watcher.alive removed" test ! -e "$S/prereqs/watcher.alive"
ok "watcher start and stop logged" eval 'grep -q "watcher: started" "$L" && grep -q "watcher: stopped" "$L"'
# stale requests of an earlier session are not run
mkdir -p "$R"; printf 'undo steam\n' >"$R/old.req"
sleep 600 & sleeper=$!
"$sh_" "$helper" watch "$sleeper" >>"$C/watch.out" 2>&1 & watcher=$!
sleep 2
ok "a stale request from an earlier session is dropped, not run" eval '[ ! -e "$R/old.req" ] && [ ! -e "$R/old.done" ] && steam_exe'
kill "$sleeper"; wait "$watcher" 2>/dev/null
cp "$L" "$ev/launcher-watcher-case.log"

# 11 DXVK: on by default, UNDO, declined, INSTALL again
fresh arm64 "DXVK by default, UNDO, stays off, INSTALL again"
touch "$C/rosetta-installed"; hq init; make_dxvk one
ok "ensure-dxvk without a prefix does nothing" eval 'hq ensure-dxvk && [ ! -e "$P" ]'
make_prefix; make_wine_d3d9; hq init; hq status
ok "dxvk.existed_before=no" eq "$(g dxvk.existed_before)" no
ok "status before: Off, INSTALL, no attention" eq "$(sv dxvk.status)/$(sv dxvk.status_text)/$(sv dxvk.can_install)/$(sv dxvk.can_undo)/$(sv dxvk.attention)" missing/Off/yes/no/no
ok "ensure-dxvk puts it in" hq ensure-dxvk
ok "32-bit in syswow64, 64-bit in system32" dxvk_files
ok "dxvk.installed_by_us=yes" eq "$(g dxvk.installed_by_us)" yes
ok "both hashes in the state" eq "$(g dxvk.x32_sha256) $(g dxvk.x64_sha256)" "$(shasum -a 256 "$(sys32)" | cut -d' ' -f1) $(shasum -a 256 "$(sys64)" | cut -d' ' -f1)"
ok "logged" grep -q "prereqs: result: DXVK is on" "$L"
hq status
ok "status: On, set up by TwoFly, UNDO" eq "$(sv dxvk.status)/$(sv dxvk.status_text)/$(sv dxvk.can_install)/$(sv dxvk.can_undo)" "installed/On, set up by TwoFly/no/yes"
cp "$S/prereqs.state" "$C/state.before"
ok "next start: nothing to do" eval 'hq ensure-dxvk && cmp -s "$S/prereqs.state" "$C/state.before"'
ok "undo dxvk" hq undo dxvk
ok "Wine's own d3d9.dll is back, byte for byte" wine_files
ok "state: not installed, declined" eq "$(g dxvk.installed_by_us)/$(g dxvk.declined)" no/yes
ok "next start: stays off" eval 'hq init && hq ensure-dxvk && wine_files'
hq status
ok "status: Off, INSTALL" eq "$(sv dxvk.status)/$(sv dxvk.can_install)/$(sv dxvk.can_undo)" missing/yes/no
ok "undo again: nothing to do (exit 0)" eval 'hq undo dxvk && wine_files'
ok "install dxvk from the tab" hq install dxvk
ok "on again, not declined any more" eval 'dxvk_files && [ "$(g dxvk.installed_by_us)/$(g dxvk.declined)" = yes/no ]'
ok "no temporary files left" eval '! ls "$P"/drive_c/windows/*/*.twofly >/dev/null 2>&1'

# 12 a new TwoFly.dmg, a changed file, an interrupted copy
note ""; note "--- still case $case_no: other files in a new TwoFly.app"
make_dxvk two
ok "a new TwoFly.app replaces TwoFly's own older files" eval 'hq ensure-dxvk && dxvk_files && [ "$(g dxvk.version)" = "DXVK two" ]'
cp "$C/wine/lib/wine/i386-windows/d3d9.dll" "$(sys32)"
ok "Wine put its own d3d9.dll back (prefix update): set up again" eval 'hq ensure-dxvk && dxvk_files'
cp "$C/wine/lib/wine/x86_64-windows/d3d9.dll" "$(sys64)"
sed -i.bak 's/^dxvk.installed_by_us=yes/dxvk.installed_by_us=no/' "$S/prereqs.state"
ok "interrupted halfway: finished at the next start" eval 'hq ensure-dxvk && dxvk_files && [ "$(g dxvk.installed_by_us)" = yes ]'
printf 'MZ somebody else\n' >"$(sys32)"
ok "somebody else's d3d9.dll is not overwritten" eval 'hq ensure-dxvk; grep -q "somebody else" "$(sys32)"'
hq undo dxvk
ok "nor removed by UNDO" grep -q "somebody else" "$(sys32)"

# 13 DXVK does not work on this Mac
fresh arm64 "the check on this Mac fails"
hq init; make_prefix; make_wine_d3d9; make_dxvk one
TWOFLY_PREREQ_FAKE_DXVK_CHECK=fail hq ensure-dxvk; code=$?
ok "exit 1, Wine's own files back, not claimed" eval '[ $code = 1 ] && wine_files && [ "$(g dxvk.installed_by_us)" = no ]'
hq status
ok "status says so, INSTALL offered" eq "$(sv dxvk.status)/$(sv dxvk.status_text)/$(sv dxvk.can_install)" "error/Off: it does not work on this Mac/yes"
ok "not tried again at every start" eval 'hq ensure-dxvk && wine_files'
make_dxvk two
ok "tried again with other files in a new TwoFly.app" eval 'hq ensure-dxvk && dxvk_files'


# 13b the check itself, with a fake Wine: one that leaves a process behind, one that hangs, one that was cut off
fresh arm64 "the check on this Mac: a process stays behind, a hang, a check that never finished"
hq init; make_prefix; make_wine_d3d9; make_dxvk one; mkdir -p "$C/wine/bin"
unset TWOFLY_PREREQ_FAKE_DXVK_CHECK
fake_wine() { printf '#!/bin/bash\n%s\n' "$1" >"$C/wine/bin/wine"; chmod +x "$C/wine/bin/wine"; }
quick() { local t0=$SECONDS; "$@"; code=$?; [ $((SECONDS - t0)) -lt 15 ] || { note "      took $((SECONDS - t0)) s"; return 1; }; }
fake_wine 'printf "%s\n" "$WINEPREFIX" >"${0%/bin/wine}/ran-in"; cmp -s x32/d3d9.dll "$WINEPREFIX/drive_c/windows/syswow64/d3d9.dll" && echo ok >"${0%/bin/wine}/had-dxvk"; sleep 25 & echo "D3D9TEST: DONE"'
ok "a process that stays behind does not hold up the start" quick h ensure-dxvk
ok "DXVK is on" eval '[ $code = 0 ] && dxvk_files && [ "$(g dxvk.installed_by_us)/$(g dxvk.checking)" = yes/ ]'
ok "the check ran in a throwaway prefix with DXVK in it, removed afterwards" eval '[ "$(cat "$C/wine/ran-in")" = "$S/dxvk-check" ] && [ -f "$C/wine/had-dxvk" ] && [ ! -e "$S/dxvk-check" ]'
hq undo dxvk; fake_wine 'touch "$WINEPREFIX/../hung"; cmp -s "$WINEPREFIX/../prefix/drive_c/windows/syswow64/d3d9.dll" "${0%/bin/wine}/lib/wine/i386-windows/d3d9.dll" && touch "$WINEPREFIX/../untouched"; sleep 25 & exec sleep 25'
export TWOFLY_PREREQ_DXVK_CHECK_SECONDS=2
ok "a hang is cut off" quick h install dxvk
ok "TwoFly's own prefix still had Wine's files during the check" test -f "$S/hung" -a -f "$S/untouched"
ok "exit 1, Wine's own files there, logged" eval '[ $code = 1 ] && wine_files && grep -q "no answer within 2 seconds" "$L"'
export TWOFLY_PREREQ_FAKE_DXVK_CHECK=ok TWOFLY_DXVK_OFF=1
h install dxvk >"$C/out.txt" 2>&1
ok "INSTALL after a failed check: asks for a new start of TwoFly" grep -q '^result: DXVK is on: close TwoFly and start it again' "$C/out.txt"
unset TWOFLY_DXVK_OFF
sum="$(shasum -a 256 "$C/dxvk/SHA256SUMS" | cut -d' ' -f1)"
sed -i.bak -e 's/^dxvk.installed_by_us=yes/dxvk.installed_by_us=no/' -e "s/^dxvk.checking=.*/dxvk.checking=999999 $sum/" "$S/prereqs.state"
ok "a check that never finished: off at the next start, not tried again" eval 'hq ensure-dxvk && wine_files && [ "$(g dxvk.failed_payload)/$(g dxvk.checking)" = "$sum/" ]'
sed -i.bak -e "s/^dxvk.checking=.*/dxvk.checking=$$ $sum/" -e 's/^dxvk.failed_payload=.*/dxvk.failed_payload=/' "$S/prereqs.state"
ok "a check still running in another start is left alone" eval 'hq ensure-dxvk && wine_files && [ "$(g dxvk.checking)" = "$$ $sum" ]'

# 13c Intel: never used
fresh x86_64 "an Intel Mac"
hq init; make_prefix; make_wine_d3d9; make_dxvk one; hq ensure-dxvk
ok "ensure-dxvk changes nothing" eval 'wine_files && [ "$(g dxvk.installed_by_us)" = no ] && grep -q "not used on Intel Macs" "$L"'
hq install dxvk
ok "INSTALL refused (exit 2)" eq "$?" 2
hq status
ok "status: not needed, no buttons" eq "$(sv dxvk.status)/$(sv dxvk.status_text)/$(sv dxvk.can_install)/$(sv dxvk.can_undo)" "not_needed/Not used on Intel Macs/no/no"
TWOFLY_PREREQ_FAKE_ARCH=arm64 hq ensure-dxvk
ok "a prefix that comes from an Apple Silicon Mac gets Wine's own files back" eval 'dxvk_files && hq ensure-dxvk && wine_files && [ "$(g dxvk.installed_by_us)" = no ]'

# 14 a native d3d9.dll that was there before TwoFly
fresh arm64 "somebody's own d3d9.dll in an older prefix"
make_prefix; make_wine_d3d9; make_dxvk one; printf 'MZ their own\n' >"$(sys32)"
hq init
ok "dxvk.existed_before=yes" eq "$(g dxvk.existed_before)" yes
ok "ensure-dxvk leaves it alone" eval 'hq ensure-dxvk; grep -q "their own" "$(sys32)"'
hq status
ok "status: no buttons, with the reason" eq "$(sv dxvk.status)/$(sv dxvk.can_install)/$(sv dxvk.can_undo)/$(sv dxvk.reason)" "installed/no/no/Not put there by TwoFly; TwoFly leaves it alone."
hq install dxvk; code=$?; hq undo dxvk; code="$code/$?"
ok "INSTALL and UNDO refused (exit 2)" eq "$code" 2/2
ok "still theirs" grep -q "their own" "$(sys32)"

# 15 damaged files in the app, no files in the app, a pending removal, the state after a removal
fresh arm64 "damaged TwoFly.app, app without DXVK, prefix removal"
hq init; make_prefix; make_wine_d3d9; make_dxvk one; printf 'x' >>"$C/dxvk/x64/d3d9.dll"
h install dxvk >"$C/out.txt" 2>&1
ok "hash mismatch: refused with exit 3" eq "$?" 3
ok "hash mismatch: nothing copied, clear message" eval 'wine_files && grep -q "^result: The DXVK files in TwoFly.app are damaged" "$C/out.txt"'
mv "$C/dxvk" "$C/dxvk.away"
ok "app without DXVK: a start changes nothing" eval 'hq ensure-dxvk && wine_files'
hq status
ok "app without DXVK: no INSTALL" eq "$(sv dxvk.can_install)" no
make_dxvk one; hq undo prefix; hq install dxvk
ok "pending removal: install refused (exit 2)" eq "$?" 2
hq keep prefix; hq install dxvk; hq undo dxvk; hq undo prefix; hq finish-remove
ok "after the removal nothing of DXVK is remembered" eq "$(g dxvk.installed_by_us)/$(g dxvk.declined)/$(g dxvk.existed_before)/$(g dxvk.x32_sha256)" no/no/no/
make_prefix; make_wine_d3d9
ok "the new prefix gets DXVK again" eval 'hq ensure-dxvk && dxvk_files'

# 10 the real Valve installer still matches the pin (downloaded, never run)
note ""
if [ "${NO_NETWORK:-}" = 1 ]; then
    note "SKIP  Valve's installer against the pinned SHA-256 (NO_NETWORK=1)"
else
    unset TWOFLY_PREREQ_TEST
    TWOFLY_MAC_SUPPORT="$root/real" TWOFLY_MAC_LOGS="$root/real" h fetch-steam "$root/real/dl" >"$root/real-fetch.txt" 2>&1
    code=$?
    cat "$root/real-fetch.txt" >>"$report"
    ok "Valve's SteamSetup.exe still matches the pinned SHA-256 (exit $code)" test "$code" = 0
fi

note ""
note "$n checks"
if [ "$failed" = 0 ]; then note "RESULT: all checks passed"; else note "RESULT: some checks FAILED"; fi
rm -rf "$root"
exit "$failed"
