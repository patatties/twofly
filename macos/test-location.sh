#!/bin/bash
# Tests macos/gameslocation.sh (the games location on SETTINGS) through the loop of gamesmac.sh, with requests as TwoFly.exe
# writes them. No Wine, no TwoFly.exe, no real game: made-up files in throwaway home folders and on disk images that it makes.
#   macos/test-location.sh <evidence dir> [part of a case name]
# Every case compares all files (kind, size, SHA-256, path) before and after. macOS only. MAC_APPS=<folder with
# CoD2Online-mac-app.zip and CoD4Online-mac-app.zip>: else the released ones are downloaded. TEST_CHOOSER=1 also opens the real
# folder window (it needs a screen; for a GitHub runner).
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
ev="${1:?evidence dir}"
only="${2:-}"
mkdir -p "$ev"
ev="$(cd "$ev" && pwd)"
t="$(mktemp -d "${TMPDIR:-/tmp}/twofly-location.XXXXXX")"
t="$(cd "$t" && pwd -P)"
report="$ev/test-location.txt"
: >"$report"
failed=0 passed=0
note() { printf '%s\n' "$*" | tee -a "$report"; }
check() {
    local what="$1"; shift
    if "$@" >>"$ev/commands.log" 2>&1; then passed=$((passed + 1)); note "PASS  $what"; else failed=$((failed + 1)); note "FAIL  $what"; return 1; fi
}
note "TwoFly games location test, $(date -u '+%Y-%m-%d %H:%M:%S UTC'), macOS $(sw_vers -productVersion), $(uname -m)"

# --- Disk images ------------------------------------------------------------------------------------------------------------
images=()
disk() {  # disk <file system> <name> <MB>: makes and mounts it; its mount point is in $vol
    local i="$t/image-${#images[@]}.dmg" k
    for k in 1 2 3; do hdiutil create -size "$3m" -fs "$1" -volname "$2" "$i" >>"$ev/commands.log" 2>&1 && break; sleep 2; done
    images+=("$i")
    vol="/Volumes/$2"
    attach "$i"
    [ -d "$vol" ] || note "INFO  no $vol"
}
attach() { hdiutil attach "$1" -nobrowse ${2:-} >>"$ev/commands.log" 2>&1; }
detach() { local k; for k in 1 2 3; do hdiutil detach "$1" -force >>"$ev/commands.log" 2>&1 && return 0; sleep 1; done; return 1; }

# --- A home folder with games -------------------------------------------------------------------------------------------------
if [ -z "${MAC_APPS:-}" ]; then
    MAC_APPS="$t/apps"
    mkdir -p "$MAC_APPS"
    curl -fsSL --retry 3 -o "$MAC_APPS/CoD2Online-mac-app.zip" https://github.com/patatties/cod2-online/releases/latest/download/CoD2Online-mac-app.zip
    curl -fsSL --retry 3 -o "$MAC_APPS/CoD4Online-mac-app.zip" https://github.com/patatties/call-of-duty-4-online/releases/latest/download/CoD4Online-mac-app.zip
fi
mkdir -p "$t/seed"
dd if=/dev/urandom of="$t/seed/big" bs=1048576 count=90 2>/dev/null
dd if=/dev/urandom of="$t/seed/mid" bs=1048576 count=20 2>/dev/null
for a in CoD2 CoD4; do ditto -x -k "$MAC_APPS/${a}Online-mac-app.zip" "$t/seed/apps"; done
for a in "$t/seed/apps"/*.app; do codesign --verify --deep --strict "$a" 2>/dev/null || codesign -s - "$a" >>"$ev/commands.log" 2>&1; done
note "      the released Mac apps: $(ls "$t/seed/apps" | tr '\n' ',') signed here where the release is not"

put_games() {  # put_games <games folder> <GamesMac folder>
    mkdir -p "$1/CoD2 Online/docs é/empty" "$1/CoD4 MW Online" "$1/GTA2" "$2/Other.app/Contents"
    printf 'MZ cod2 %s' "$RANDOM$RANDOM" >"$1/CoD2 Online/CoD2Online.exe"
    cp "$t/seed/big" "$1/CoD2 Online/CoD2Online.bin"
    printf 'read me' >"$1/CoD2 Online/docs é/lees mij é.txt"
    ln -s "docs é/lees mij é.txt" "$1/CoD2 Online/link"
    printf '#!/bin/sh\n' >"$1/CoD2 Online/run.sh"
    chmod 750 "$1/CoD2 Online/run.sh"
    : >"$1/CoD2 Online/nothing.dat"
    printf 'MZ cod4 %s' "$RANDOM$RANDOM" >"$1/CoD4 MW Online/CoD4 MW 1.7.exe"
    cp "$t/seed/mid" "$1/CoD4 MW Online/CoD4 MW 1.7.dat"
    printf 'MZ loose' >"$1/Loose.exe"
    printf 'loose data' >"$1/Loose.bin"
    printf 'my own notes' >"$1/notes.txt"          # these three are nobody's game on GAMES
    printf 'MZ gta2' >"$1/GTA2/GTA2.exe"
    printf 'x' >"$2/Other.app/Contents/x"
    ditto "$t/seed/apps" "$2"
}
home() {  # home <name>: a home folder where TwoFly.sh has been: games in ~/Games/TwoFly, their Mac apps in ~/Games/GamesMac
    h="$t/$1"
    sup="$h/Library/Application Support/TwoFly"
    lg="$h/Library/Logs/TwoFly"
    loc="$sup/prereqs/location"
    old="$h/Games/TwoFly" oldmac="$h/Games/GamesMac"
    mkdir -p "$sup/prefix/drive_c/TwoFly" "$sup/prefix-twofly/drive_c/TwoFly" "$sup/prefix-mach9/drive_c/TwoFly" "$sup/gamesmac/owners" "$loc" "$lg"
    [ "${2:-}" = bare ] || put_games "$old" "$oldmac"
}
links() {  # as TwoFly.sh does at its start
    local p
    printf '%s\n' "$1" >"$sup/gamesmac/games"
    for p in prefix prefix-twofly; do  # the one of the older TwoFly.app, and TwoFly's own
        ln -sfn "$1" "$sup/$p/drive_c/TwoFly/Games"
        ln -sfn "$(dirname "$1")/GamesMac" "$sup/$p/drive_c/TwoFly/GamesMac"
    done
    ln -sfn "$1" "$sup/prefix-mach9/drive_c/TwoFly/Games"
}

# --- The helper ---------------------------------------------------------------------------------------------------------------
owner="" helper=""
start() { env -i HOME="$h" PATH=/usr/bin:/bin:/usr/sbin:/sbin TWOFLY_MAC_SUPPORT="$sup" TWOFLY_MAC_LOGS="$lg" /bin/bash "$here/gameslocation.sh" start; }
serve() {  # what TwoFly.sh does: where are the games, then the helper next to TwoFly.exe
    local g
    rm -f "$sup/gamesmac/alive" "$loc/status.txt"
    cp "$here/gamesmac.sh" "$here/gameslocation.sh" "$sup/gamesmac/"
    g="$(start 2>>"$ev/commands.log")"
    links "${g:-${1:-$old}}"
    sleep 100000 &
    owner=$!
    env -i HOME="$h" USER="${USER:-$(id -un)}" PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$t" LANG=en_US.UTF-8 TWOFLY_MAC_SUPPORT="$sup" TWOFLY_MAC_LOGS="$lg" \
        TWOFLY_GAMESMAC_GAMES="${g:-${1:-$old}}" TWOFLY_TESTMODE="${testmode-1}" /bin/bash "$sup/gamesmac/gamesmac.sh" serve "$owner" >/dev/null 2>&1 &
    helper=$!
    for _ in $(seq 1 50); do [ -f "$loc/status.txt" ] && break; sleep 0.1; done
}
close() { kill "$owner" 2>/dev/null; wait "$owner" 2>/dev/null; for _ in $(seq 1 100); do kill -0 "$helper" 2>/dev/null || break; sleep 0.1; done; }
killed() {  # a crash: everything of the helper at once
    local p
    kill -KILL "$helper" 2>/dev/null
    for p in $(cat "$loc/mover.pid" 2>/dev/null); do kill -KILL "$p" 2>/dev/null; done
    kill "$owner" 2>/dev/null
    wait "$helper" "$owner" 2>/dev/null
    rm -f "$loc/test-hold" "$loc/test-held"
}
st() { sed -n "s/^$1=//p" "$loc/status.txt" 2>/dev/null | head -n 1; }
until_state() {  # until_state <state|state> [seconds]
    local i=0
    while [ "$i" -lt $((${2:-60} * 5)) ]; do case "|$1|" in *"|$(st state)|"*) return 0 ;; esac; sleep 0.2; i=$((i + 1)); done
    note "      still $(st state) ($(st game))"
    return 1
}
seq_=0
ask() {  # ask <action> [line...]
    seq_=$((seq_ + 1))
    { printf 'version=2\nid=%s\naction=%s\n' "t$seq_" "$1"; shift; [ $# = 0 ] || printf '%s\n' "$@"; } >"$loc/requests/t$seq_.tmp"
    mkdir -p "$loc/requests"
    mv "$loc/requests/t$seq_.tmp" "$loc/requests/t$seq_.req"
}
on_games=("games=3" "unit=Call of Duty 2 Online" "item=CoD2 Online" "unit=Call of Duty 4 Online" "item=CoD4 MW Online" "unit=Loose" "item=Loose.bin" "item=Loose.exe")
pick() {  # pick <folder> : as if that was picked; until the answer is there
    ask cancel  # as "No" on a question that is still there: then an error that is seen below is of this pick
    for _ in $(seq 1 50); do [ "$(st state)$(st error)" = ready ] || [ "$(st state)" = gone ] && [ -z "$(ls "$loc/requests")" ] && break; sleep 0.1; done
    printf '%s\n' "$1" >"$loc/test-pick"
    ask pick "${on_games[@]}"
    for _ in $(seq 1 80); do [ "$(st state)" = picking ] && break; [ "$(st id)" = "t$seq_" ] && break; [ -n "$(st error)" ] && break; sleep 0.1; done
    until_state 'picked|ready|gone' 60
}
move() { ask move "to=$(st to)"; until_state moving 15; }
moved() { until_state ready "${1:-120}"; }
go() { pick "$1" && [ "$(st state)" = picked ] && move && moved; }
hold() { rm -f "$loc/test-held"; printf '%s\n' "$1" >"$loc/test-hold"; }
held() { local i=0; while [ ! -f "$loc/test-held" ] && [ "$i" -lt 300 ]; do sleep 0.1; i=$((i + 1)); done; [ -f "$loc/test-held" ]; }
release() { rm -f "$loc/test-hold" "$loc/test-held"; }

# --- Comparing -------------------------------------------------------------------------------------------------------------------
tree() {  # every file and link below the folders: "<SHA-256 or -> target>  <path>"
    local d
    for d in "$@"; do [ -d "$d" ] && (
        cd "$d" && { find . -type f ! -name .DS_Store ! -path './.fseventsd*' ! -path './.Trashes*' ! -path './.Spotlight*' -exec shasum -a 256 {} +
            find . -type l -exec sh -c 'for l; do printf "%s  %s\n" "-> $(readlink "$l")" "$l"; done' sh {} +; } 2>/dev/null
    ); done | iconv -f UTF-8-MAC -t UTF-8 | LC_ALL=C sort -k 2
}
only_games() { grep -E '  \./(CoD2 Online|CoD4 MW Online|Loose\.)' ; }
only_apps() { grep -E '  \./Call of Duty [24]\.app/'; }
the_rest() { grep -vE '  \./(CoD2 Online|CoD4 MW Online|Loose\.|Call of Duty [24]\.app/)'; }
before() { tree "$old" >"$t/was.games"; tree "$oldmac" >"$t/was.mac"; { echo "== $case: before"; cat "$t/was.games" "$t/was.mac"; } >>"$ev/trees.txt"; }
same() { cmp "$1" "$2" || { diff "$1" "$2" | head -20; return 1; }; }
all_moved() {  # all_moved <new folder>: games and their apps are there and nowhere else, the rest is where it was
    { echo "== $case: after, in ${1##*/}"; tree "$1"; } >>"$ev/trees.txt"
    tree "$1/Games" >"$t/now.games"; tree "$1/GamesMac" >"$t/now.mac"
    only_games <"$t/was.games" >"$t/a"; same "$t/a" "$t/now.games" || return 1
    only_apps <"$t/was.mac" >"$t/a"; same "$t/a" "$t/now.mac" || return 1
    if [ "${2:-}" = copied ]; then tree "$old" >"$t/b"; same "$t/was.games" "$t/b" || return 1; tree "$oldmac" >"$t/b"; same "$t/was.mac" "$t/b" || return 1
    else the_rest <"$t/was.games" >"$t/a"; tree "$old" >"$t/b"; same "$t/a" "$t/b" || return 1; the_rest <"$t/was.mac" >"$t/a"; tree "$oldmac" >"$t/b"; same "$t/a" "$t/b" || return 1; fi
}
as_was() {  # as_was [new folder]: nothing changed, nothing was made
    tree "$old" >"$t/b"; same "$t/was.games" "$t/b" || return 1
    tree "$oldmac" >"$t/b"; same "$t/was.mac" "$t/b" || return 1
    [ -z "${1:-}" ] || [ ! -e "$1" ] || { find "$1"; return 1; }
    [ "$(readlink "$sup/prefix/drive_c/TwoFly/Games")" = "$old" ] && [ ! -d "$loc/move" ] && { [ -n "${2:-}" ] || [ ! -f "$sup/games-location" ]; }
}
no_rests() { [ -z "$(find "$h/Games" "$@" \( -name '.*twofly*' -o -name '*.new' \) 2>/dev/null)" ]; }
links_to() {  # every link, the choice and the helper's own idea of it
    local p
    for p in prefix prefix-twofly; do
        [ "$(readlink "$sup/$p/drive_c/TwoFly/Games")" = "$1/Games" ] && [ "$(readlink "$sup/$p/drive_c/TwoFly/GamesMac")" = "$1/GamesMac" ] || return 1
    done
    [ "$(readlink "$sup/prefix-mach9/drive_c/TwoFly/Games")" = "$1/Games" ] && [ "$(cat "$sup/gamesmac/games")" = "$1/Games" ] &&
        grep -qxF "path=$1" "$sup/games-location"
}
whole() {  # whole <old games> <new games>: every game complete, under its own name, in at least one of the two
    local g at n ok=0
    where=""
    for g in 'CoD2 Online' 'CoD4 MW Online'; do
        n=""
        for at in "$1" "$2"; do
            tree "$at/$g" >"$t/w"
            grep -F "  ./$g/" "$t/was.games" | sed "s#  \./$g/#  ./#" | LC_ALL=C sort -k 2 >"$t/v"
            [ -s "$t/v" ] && cmp -s "$t/v" "$t/w" && n="$n$([ "$at" = "$1" ] && echo old || echo new) "
        done
        where="$where$g: ${n:-NOWHERE }"
        [ -n "$n" ] || ok=1
    done
    return "$ok"
}
app_finds() {  # app_finds <folder with GamesMac>: the released launchers, started from there, find their game
    local a exe l
    for a in 'Call of Duty 2|CoD2 Online/CoD2Online.exe' 'Call of Duty 4|CoD4 MW Online/CoD4 MW 1.7.exe'; do
        exe="${a#*|}" a="${a%%|*}"
        l="$t/applog"
        rm -rf "$l" "$t/appsup"
        mkdir -p "$l" "$t/appsup"
        codesign --verify --deep --strict "$1/GamesMac/$a.app" || return 1
        env -i HOME="$h" PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="$t/" TWOFLY_MAC_SUPPORT="$t/appsup" TWOFLY_MAC_LOGS="$l" COD2APP_TESTMODE=1 COD2APP_MACOS=27.2 \
            COD4APP_TESTMODE=1 COD4APP_MACOS=27.2 "$1/GamesMac/$a.app/Contents/MacOS/$a" >/dev/null 2>&1 &
        for _ in $(seq 1 100); do grep -qhE ' (game|message): ' "$l"/*.log 2>/dev/null && break; sleep 0.1; done
        pkill -f "$1/GamesMac/$a.app/Contents/MacOS/" ; pkill -f "$t/appsup"
        grep -hE ' (game|message): ' "$l"/*.log
        grep -qhF " game: $1/Games/$exe" "$l"/*.log || return 1
    done
}
run() {
    case="$1"
    case "$1" in *"$only"*) ;; *) return 0 ;; esac
    note "--- $1"
    "$2"
    release 2>/dev/null
    close 2>/dev/null
    [ -f "$lg/gamesmac.log" ] && { echo "== $1"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"
    helper="" owner=""
    [ "${3:-}" = keep ] || rm -rf "${t:?}/${h##*/}"
}

# ================================================================================================================================
case_same() {
    home "same é disk"; before; serve
    local x="$h/My stuff é" ino
    check "SETTINGS knows the location: ~/Games/TwoFly" test "$(st path)/$(st state)/$(st own)" = "~/Games/TwoFly/ready/"
    mkdir -p "$x"; printf 'a letter' >"$x/letter.txt"
    ino="$(stat -f %i "$old/CoD2 Online/CoD2Online.bin")"
    pick "$x/"
    sed 's/^/      /' "$loc/status.txt" | tee -a "$report"
    check "picked: a folder with something in it gets a folder TwoFly; 3 games, their size, from where, no free space needed" eval \
        '[ "$(st state)|$(st to)|$(st from)|$(st games)|$(st free)|$(st synced)" = "picked|~/My stuff é/TwoFly|~/Games/TwoFly|3||no" ] && [ "$(st bytes)" -gt 115000000 ]'
    check "until the answer nothing is changed or made" as_was "$x/TwoFly"
    ask cancel; until_state ready
    check "the question answered with No: nothing is changed" as_was "$x/TwoFly"
    check "the move" go "$x"
    check "games and their Mac apps are in the new place, every other file where it was" all_moved "$x/TwoFly"
    check "renamed, not copied: the same file on the disk" test "$(stat -f %i "$x/TwoFly/Games/CoD2 Online/CoD2Online.bin")" = "$ino"
    check "the links in both Wine prefixes, the choice and the helper follow" links_to "$x/TwoFly"
    check "SETTINGS: $(st path), $(st note)" test "$(st path)|$(st note)|$(st own)" = "~/My stuff é/TwoFly|3 games moved.|yes"
    check "the released Mac apps pass codesign and find their game by a double-click there" app_finds "$x/TwoFly"
    check "no rests" no_rests "$x"
    pick "$x"; check "the same folder again: $(st error)" test "$(st error)" = "That is your games location already."
    pick "$x/TwoFly/Games"; check "...also the Games folder in it" test "$(st error)" = "That is your games location already."
    pick "$x/TwoFly/Games/CoD2 Online"; check "a folder inside it: $(st error)" eval 'st error | grep -q "is inside ~/My stuff é/TwoFly, where your games are now"'
    # and on from there: X/Games and X/GamesMac go when they are empty
    mkdir -p "$h/Second"
    old="$x/TwoFly/Games" oldmac="$x/TwoFly/GamesMac"; before
    check "to an empty folder: that is the location itself" go "$h/Second"
    check "all there" all_moved "$h/Second"
    check "the place before is gone, the letter next to it stays" eval '[ ! -e "$x/TwoFly" ] && [ -f "$x/letter.txt" ]'
    close; serve
    check "the next start of TwoFly uses it" eval 'links_to "$h/Second" && [ "$(st path)" = "~/Second" ]'
}
case_disks() {
    local fs name x n=0
    while IFS='|' read -r fs name <&5; do
        n=$((n + 1))
        case="another disk, $fs"
        home "disk$n"; before; serve
        disk "$fs" "$name" 300
        note "      $(df -h "$vol" | tail -1)"
        x="$vol/TwoFly"
        pick "$vol"
        check "$fs: picked $(st to), $(st free) bytes free there" eval '[ "$(st state)|$(st to)" = "picked|$x" ] && [ "$(st free)" -gt 150000000 ]'
        check "$fs: the move" eval 'move && moved'
        check "$fs: the same files there, gone from the old place, the rest stays" all_moved "$x"
        check "$fs: links, choice" links_to "$x"
        [ "$fs" = "MS-DOS FAT32" ] || [ "$fs" = ExFAT ] || check "$fs: modes and dates come along" eval \
            '[ "$(stat -f %Lp "$x/Games/CoD2 Online/run.sh")" = 750 ] && [ "$(stat -f %Lp "$x/GamesMac/Call of Duty 2.app/Contents/MacOS/Call of Duty 2")" = "$(stat -f %Lp "$t/seed/apps/Call of Duty 2.app/Contents/MacOS/Call of Duty 2")" ]'
        check "$fs: codesign, and the Mac apps find their game" app_finds "$x"
        check "$fs: no rests, no ._ files" eval 'no_rests "$vol" && [ -z "$(find "$x" -name "._*")" ]'
        # the disk goes away and comes back
        detach "$vol"
        check "$fs: disk away: SETTINGS says so" until_state gone 10
        ls -la /Volumes >>"$ev/commands.log"
        check "$fs: ...nothing is made in its place, the choice stays" eval '[ ! -e "$vol" ] && grep -qxF "path=$x" "$sup/games-location"'
        close; serve
        check "$fs: ...also after a new start" eval '[ "$(st state)|$(st path)" = "gone|$x" ] && [ ! -e "$vol" ]'
        attach "${images[${#images[@]} - 1]}"
        check "$fs: back: it goes on without a restart" until_state ready 15
        # back home
        tree "$x/Games" >"$t/was.games"; tree "$x/GamesMac" >"$t/was.mac"
        old="$x/Games" oldmac="$x/GamesMac"
        mkdir -p "$h/Back"
        check "$fs: back to the Mac's own disk" go "$h/Back"
        check "$fs: all there again, the disk is clean" eval 'all_moved "$h/Back" && [ ! -e "$x" ] && links_to "$h/Back"'
        close
        detach "$vol"
        { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"
        rm -rf "$h"
    done 5<<'EOF'
APFS|Disk é 100% ok
ExFAT|USB STICK
HFS+|Old Disk é
MS-DOS FAT32|FATDISK
EOF
}
case_killed() {
    local how step x n first
    disk APFS "Kill Disk" 400
    for how in disk same; do
        for step in copying copied ready named commit chosen deleting; do
            [ "$how" = same ] && case "$step" in copying | copied | deleting) continue ;; esac
            case="killed at $step, $how"
            home "kill-$how-$step"; before; serve
            if [ "$how" = disk ]; then x="$vol/$step/TwoFly"; mkdir -p "$vol/$step"; printf x >"$vol/$step/x"; else x="$h/New"; mkdir -p "$x"; fi
            pick "$( [ "$how" = disk ] && echo "$vol/$step" || echo "$x" )"
            n=0 first=""
            hold "$step"; move
            while held && [ "$n" -lt 3 ]; do  # three times at the same point, in a row
                killed
                n=$((n + 1))
                whole "$old" "$x/Games" || first="$first try $n: $where"
                [ "$n" -lt 3 ] && hold "$step"
                serve
                [ "$n" -lt 3 ] || break
                [ "$(st state)" = moving ] || until_state moving 5 >/dev/null || break
            done
            check "$how, $step: killed $n time(s), every game whole in one of the two each time ($where)" test "$n" -gt 0 -a -z "$first"
            [ -z "$first" ] || note "     $first"
            release
            check "$how, $step: the next start goes on by itself and finishes" eval 'until_state ready 60 && all_moved "$x" && links_to "$x" && no_rests "$vol" && [ ! -d "$loc/move" ]'
            close
            { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"
            rm -rf "$h" "$vol/$step"
        done
    done
    # and at any moment
    case="killed at any moment"
    home "kill-random"; before; serve
    x="$vol/TwoFly"; pick "$vol"; move
    n=0 first=""
    while [ "$n" -lt 12 ] && [ "$(st state)" != ready ]; do
        sleep "0.$((RANDOM % 9))$((RANDOM % 10))"
        killed; n=$((n + 1))
        whole "$old" "$x/Games" || first="$first; $n: $where"
        serve
        sleep 0.3
    done
    check "killed $n times at random moments: every game whole each time" test -z "$first"
    check "...and it finishes" eval 'until_state ready 90 && all_moved "$x" && links_to "$x" && no_rests "$vol"'
    detach "$vol"
}
case_cancel() {
    home cancel; before; serve
    rm -f "$loc/test-pick"; ask pick "${on_games[@]}"; sleep 2; until_state ready
    check "Cancel in the folder window: nothing changes, no message" eval 'as_was "$h/New" && [ -z "$(st error)$(st note)" ]'
    disk APFS "Cancel Disk" 300
    pick "$vol"; hold copying; move; held; sleep 1.5
    check "a copy is under way: $(st percent)% $(st game) ($(st number) of $(st count))" eval '[ "$(st number) of $(st count)" = "1 of 3" ] && [ -n "$(st game)" ] && [ -n "$(find "$vol/TwoFly" -type f)" ]'
    ask cancel; sleep 1.5; release; moved 20
    check "a move to another folder than the one of the question: refused, and CHANGE... can be used again" eval 'pick "$vol" && ask move "to=/somewhere/else" && until_state ready 10 && st error | grep -q "^That did not work"'
    ask cancel; sleep 1.5; until_state ready
    pick "$vol"; hold copying; move; held; ask cancel; sleep 1.5; release; moved 20
    check "CANCEL during the move: $(st note)" test "$(st note)" = "Stopped. Nothing was moved."
    check "...as it was, the copies are gone" as_was "$vol/TwoFly"
    # TwoFly is closed during the move
    pick "$vol"; hold copying; move; held
    kill "$owner"; sleep 1.5; release
    for _ in $(seq 1 100); do kill -0 "$helper" 2>/dev/null || break; sleep 0.1; done
    check "TwoFly is closed during the move: the helper stops too" eval '! kill -0 "$helper" 2>/dev/null'
    check "...the old place is still the location" eval '[ "$(readlink "$sup/prefix/drive_c/TwoFly/Games")" = "$old" ] && whole "$old" "$vol/TwoFly/Games"'
    serve
    check "...the next start goes on and finishes" eval 'until_state ready 60 && all_moved "$vol/TwoFly" && links_to "$vol/TwoFly"'
    detach "$vol"
}
case_space() {
    home space; before; serve
    disk APFS "Small Disk" 100
    pick "$vol"
    check "too little space, said before anything starts: $(st error)" eval 'st error | grep -qE "^Not enough free space there: [0-9]+ MB needed, [0-9]+ MB free\.$"'
    check "...nothing changed" as_was "$vol/TwoFly"
    detach "$vol"
    disk APFS "Full Disk" 330
    pick "$vol"; hold copying; move; held
    dd if=/dev/zero of="$vol/filler" bs=1048576 count=400 2>/dev/null
    release; moved 60
    check "the disk gets full during the move: $(st error)" test "$(st error)" = "The disk is full."
    check "...as it was, the copies are gone" as_was "$vol/TwoFly"
    detach "$vol"
    disk "MS-DOS FAT32" "FATBIG" 300
    # 4300 MB that take no space here
    dd if=/dev/zero of="$old/CoD4 MW Online/huge.bin" bs=1 count=1 seek=4508876799 2>/dev/null
    pick "$vol"
    check "FAT32 and a file over 4 GB: $(st error)" test "$(st error)" = "That disk is FAT32, which cannot hold files over 4 GB."
    rm "$old/CoD4 MW Online/huge.bin"
    detach "$vol"
}
case_unplug() {
    home unplug; before; serve
    disk APFS "Loose Cable" 300
    pick "$vol"; hold copying; move; held
    detach "$vol"
    release; until_state ready 30
    check "the new disk is pulled out during the copy: $(st error)" eval 'st error | grep -q "^The disk is gone, so your games did not move\. TwoFly goes on when it is back\.$"'
    check "...the games are in the old place, whole" eval 'tree "$old" >"$t/b"; same "$t/was.games" "$t/b" && [ "$(readlink "$sup/prefix/drive_c/TwoFly/Games")" = "$old" ] && [ ! -e "$vol" ]'
    attach "${images[${#images[@]} - 1]}"
    check "...it is back: the move goes on by itself" until_state moving 15
    check "...and finishes" eval 'moved && all_moved "$vol/TwoFly" && links_to "$vol/TwoFly" && no_rests "$vol"'
    # the old disk goes away before its files are deleted
    old="$vol/TwoFly/Games" oldmac="$vol/TwoFly/GamesMac"; tree "$old" >"$t/was.games"; tree "$oldmac" >"$t/was.mac"
    mkdir -p "$h/Home"; pick "$h/Home"; hold deleting; move; held
    detach "$vol"; release; until_state ready 30
    check "the old disk is pulled out when its files are being deleted: the new place is in use, whole" eval 'links_to "$h/Home" && tree "$h/Home/Games" >"$t/b" && same "$t/was.games" "$t/b"'
    attach "${images[${#images[@]} - 1]}"
    sleep 3; until_state ready 30
    check "...it is back: the rest goes" test ! -e "$vol/TwoFly"
    detach "$vol"
}
refused() {  # refused <what> <folder> <part of the message>
    local want="$3"
    pick "$2"
    check "$1: $(st error)" eval 'st error | grep -qE "$want"'
    check "...nothing changed" as_was "" keep
}
case_refused() {
    home refused; before; serve
    local cloud="$h/Library/CloudStorage/OneDrive-Personal" docs="$h/Library/Mobile Documents/com~apple~CloudDocs"
    mkdir -p "$cloud/Stuff" "$docs/Stuff" "$h/OneDrive/x" "$h/Dropbox/x" "$h/Desktop" "$h/Documents/Sub" "$h/locked" "$h/closed" "$h/Library/Preferences" "$t/elsewhere"
    refused "OneDrive" "$cloud/Stuff" 'is synced'
    refused "iCloud Drive" "$docs/Stuff" 'is synced'
    refused "OneDrive in the home folder" "$h/OneDrive/x" 'is synced'
    refused "Dropbox" "$h/Dropbox/x" 'is synced'
    ln -s "$cloud/Stuff" "$h/looks local"
    refused "a link to OneDrive" "$h/looks local" 'is synced'
    refused "...and a folder below that link" "$h/looks local" 'is synced'
    mkdir -p "$docs/Documents"
    refused "Documents, which iCloud syncs" "$h/Documents/Sub" 'is synced'
    rmdir "$docs/Documents"
    defaults write "$h/Library/Preferences/com.apple.finder" FXICloudDriveDesktop -bool true
    refused "Desktop, which iCloud syncs" "$h/Desktop" 'is synced'
    defaults write "$h/Library/Preferences/com.apple.finder" FXICloudDriveDesktop -bool false
    sleep 1
    pick "$h/Desktop"; check "Desktop, not synced: can be used ($(st to))" test "$(st state)" = picked
    ask cancel; until_state ready
    refused "a folder inside the games folder" "$old/GTA2" 'is inside ~/Games/TwoFly, where your games are now'
    refused "the location itself" "$old" 'your games location already'
    refused "the folder above it (it gets TwoFly in it, which is the location)" "$h/Games" 'your games location already'
    refused "inside GamesMac" "$oldmac" 'where your games are now'
    chmod 555 "$h/locked"
    refused "no write access" "$h/locked" '^TwoFly cannot write there\. Pick another folder\.$'
    chmod 755 "$h/locked"
    chflags uchg "$h/closed"
    refused "macOS refuses it (as after Don't Allow)" "$h/closed" 'macOS does not let TwoFly use that folder\. Allow TwoFly in System Settings > Privacy & Security > Files & Folders'
    chflags nouchg "$h/closed"
    refused "a folder of macOS" /Library/Fonts 'belongs to macOS'
    refused "...and in ~/Library" "$h/Library/Preferences" 'belongs to macOS'
    refused "in an app" "$t/seed/apps/Call of Duty 2.app/Contents" 'belongs to macOS'
    refused "the disk of macOS itself" / 'cannot write there'
    refused "a folder that is not there" "$h/nope" 'is not there'
    disk ExFAT "READONLY" 60; mkdir "$vol/x"; detach "$vol"; attach "${images[${#images[@]} - 1]}" -readonly
    refused "a read-only disk" "$vol" '^That disk is read-only\. Pick another one\.$'
    detach "$vol"
    ln -s "$t/elsewhere" "$old/CoD5"; on_games+=("unit=Call of Duty 5" "item=CoD5")
    pick "$h/closed"; check "a game that is a link: $(st error)" eval 'st error | grep -q "^Call of Duty 5 is a link to another folder"'
    rm "$old/CoD5"; unset 'on_games[9]' 'on_games[8]'
    # The games in a folder inside the one that is picked
    mkdir -p "$h/TwoFly"
    check "to ~/TwoFly/Deep" eval 'mkdir -p "$h/TwoFly/Deep" && go "$h/TwoFly/Deep"'
    pick "$h/TwoFly"; check "the folder that the location is in: $(st error)" test "$(st error)" = "Your games are in a folder inside that one now. Pick another one."
}
case_shared() {
    home shared bare
    local b="$h/Library/CloudStorage/OneDrive-Personal/games"
    old="$b/Games" oldmac="$b/GamesMac"
    put_games "$old" "$oldmac"; printf 'MZ' >"$b/TwoFly.exe"; before; serve
    mkdir -p "$h/Mine"
    pick "$h/Mine"
    check "the games are in a shared OneDrive folder: the question knows it, and that they take space" eval '[ "$(st state)|$(st synced)" = "picked|yes" ] && [ "$(st free)" -gt 0 ]'
    move; moved
    check "this Mac gets a copy" eval 'all_moved "$h/Mine" copied && links_to "$h/Mine"'
    check "...and the shared folder keeps everything: $(st note)" test "$(st note)" = "3 games copied. The shared folder keeps its own."
    check "...the Mac apps in the copy find the copy, not the shared game" app_finds "$h/Mine"
}
case_names() {
    home names; before; serve
    local x="$h/TwoFly"
    mkdir -p "$x/Games"
    ditto "$old/CoD2 Online" "$x/Games/CoD2 Online"
    check "the same game is there already: it counts as moved" go "$x"
    check "...all there, once" all_moved "$x"
    close; rm -rf "$h"
    home names2; before; serve; x="$h/TwoFly"
    mkdir -p "$x/Games/CoD4 MW Online"; printf 'mine' >"$x/Games/CoD4 MW Online/CoD4 MW 1.7.exe"
    pick "$x"
    check "another game with that name is there: $(st error)" test "$(st error)" = "CoD4 MW Online is in that folder already, and it is another one. Move it away first."
    check "...nothing moved, nothing overwritten" eval 'as_was && [ "$(cat "$x/Games/CoD4 MW Online/CoD4 MW 1.7.exe")" = mine ]'
    rm -rf "$x"; mkdir -p "$x/Games"
    ditto "$old/CoD4 MW Online" "$x/Games/CoD4 MW Online"  # the same names and sizes, one byte different
    local byte=X
    [ "$(dd if="$old/CoD4 MW Online/CoD4 MW 1.7.dat" bs=1 skip=5000 count=1 2>/dev/null | tr -d '\0')" = X ] && byte=Y
    printf "$byte" | dd of="$x/Games/CoD4 MW Online/CoD4 MW 1.7.dat" bs=1 seek=5000 conv=notrunc 2>/dev/null
    check "(the two really differ)" eval '! cmp -s "$old/CoD4 MW Online/CoD4 MW 1.7.dat" "$x/Games/CoD4 MW Online/CoD4 MW 1.7.dat"'
    tree "$x" >"$t/mine"
    pick "$x"; move; moved
    check "same size, one byte different: $(st error)" eval 'st error | grep -q "is in that folder already, and it is another one"'
    check "...nothing moved, nothing overwritten" eval 'as_was && tree "$x" >"$t/b" && same "$t/mine" "$t/b"'
    # A SHA-256 program that does not work is no proof that two games are the same, or that a copy is right
    printf '/usr/bin/false\n' >"$loc/test-sha"
    pick "$x"; move; moved
    check "no SHA-256 possible, a game with that name is there: $(st error)" eval 'st error | grep -q "is in that folder already, and it is another one"'
    check "...nothing moved, nothing overwritten" eval 'as_was && tree "$x" >"$t/b" && same "$t/mine" "$t/b"'
    rm -rf "$x"
    disk APFS "Name Disk" 300; pick "$vol"; move; moved
    check "no SHA-256 possible, to another disk: $(st error)" eval '[ -n "$(st error)" ]'
    check "...nothing moved, the copies are gone" as_was "$vol/TwoFly"
    rm -f "$loc/test-sha"
    pick "$vol"; hold ready; move; held
    mkdir -p "$vol/TwoFly/Games/CoD4 MW Online"; printf 'mine' >"$vol/TwoFly/Games/CoD4 MW Online/new.txt"
    release; moved
    check "it appears during the move: $(st error)" test "$(st error)" = "CoD4 MW Online is in that folder already. Move it away first."
    check "...nothing moved, nothing overwritten" eval 'as_was && [ "$(cat "$vol/TwoFly/Games/CoD4 MW Online/new.txt")" = mine ] && [ "$(find "$vol/TwoFly" -type f | wc -l | tr -d " ")" = 1 ]'
    detach "$vol"
}
in_use() {  # where TwoFly looks at its next start (the choice, else the old place) is every game, whole and under its own name
    local g
    g="$(sed -n 's/^path=//p' "$sup/games-location" 2>/dev/null)"
    where="${g:-${old%/Games}}"
    only_games <"$t/was.games" >"$t/a"
    if [ -n "$g" ]; then tree "$g/Games"; else tree "$old"; fi | only_games >"$t/b"
    same "$t/a" "$t/b"
}
shut() {  # what this Mac does not take any more: the state of the move, the choice, or anything new in the support folder
    case "$1" in state) mkdir "$loc/move/job.new" ;; choice) mkdir "$sup/games-location.new" ;; support) chmod 555 "$sup" ;; esac
}
opened() { chmod 755 "$sup"; rmdir "$sup/games-location.new" "$loc/move/job.new" 2>/dev/null; return 0; }
says() { local i=0; until st error | grep -q "$1"; do i=$((i + 1)); [ "$i" -lt "${2:-150}" ] || return 1; sleep 0.2; done; }
new_place() {  # new_place <same|disk> <name>: the folder to pick is $to, the location that comes from it $x
    if [ "$1" = disk ]; then to="$vol/$2" x="$vol/$2/TwoFly"; mkdir -p "$to"; printf x >"$to/x"; else to="$h/New" x="$h/New"; mkdir -p "$to"; fi
}
case_unwritable() {
    local how what step to x n
    disk APFS "Write Disk" 500
    for how in same disk; do
        for what in state choice support; do
            case="$how, no write: $what"
            home "shut-$how-$what"; before; serve; new_place "$how" "$what"
            pick "$to"; hold "$([ "$what" = state ] && echo ready || echo commit)"; move; held
            shut "$what"; release; moved 60
            check "$how: the $what cannot be written: $(st error)" says 'so nothing was moved\.$' 5
            check "...every game and app is in the old place under its own name, nothing in the new one" as_was "$x/Games"
            opened
            check "...it can be written again: the same move works" eval 'go "$to" && all_moved "$x" && links_to "$x" && no_rests "$to"'
            close; { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h" "${vol:?}/$what"
        done
        # TwoFly was killed when the names were done, and the choice cannot be written at the next start (gameslocation.sh start)
        case="$how, no write at the start"
        home "start-$how"; before; serve; new_place "$how" start
        pick "$to"; hold commit; move; held; killed; shut choice
        check "$how: killed after the new names, no choice possible at the next start: that start looks in the old place" test -z "$(start 2>>"$ev/commands.log")"
        check "...and there they are, whole" in_use
        serve; until_state ready 60
        check "...SETTINGS says why: $(st error)" says 'so nothing was moved\.$' 5
        check "...and all is as it was" as_was "$x/Games"
        opened; check "...it can be written again: the same move works" eval 'go "$to" && all_moved "$x" && links_to "$x"'
        close; { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h" "$vol/start"
        home "start2-$how"; before; serve; new_place "$how" start2
        pick "$to"; hold commit; move; held; killed; shut choice
        start >>"$ev/commands.log" 2>&1; opened; serve
        check "$how: ...writable again right after that: the move goes on by itself" eval 'until_state ready 60 && all_moved "$x" && links_to "$x" && no_rests "$to"'
        close; { echo "== $case 2"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h" "$vol/start2"
        # The names cannot go back either
        case="$how, no way back"
        home "stuck-$how"; before; serve; new_place "$how" stuck
        pick "$to"; hold commit; move; held; shut choice
        if [ "$how" = disk ]; then chmod 555 "$x/Games"; else chmod 555 "$old"; fi
        release
        check "$how: the names cannot go back either: said so" says 'stopped halfway: some of your games are in .* now\. Open TwoFly again, then it goes on\.$'
        note "      $(st error)"
        sleep 12
        check "...the job stays, also after some more tries, and every game is whole in one of the two" eval '[ "$(sed -n "s/^state=//p" "$loc/move/job")" = commit ] && whole "$old" "$x/Games"'
        note "      $where"
        mkdir -p "$h/Other"; pick "$h/Other"; ask move "to=$(st to)"
        check "...another folder has to wait: $(says 'An earlier move' 100; st error)" eval 'says "^An earlier move, to .*, is not finished" 5 && grep -qxF "to=$x" "$loc/move/job"'
        close; opened; chmod 755 "$old" "$x/Games"
        serve
        check "...the next start goes on and finishes" eval 'until_state ready 60 && all_moved "$x" && links_to "$x" && no_rests "$to" && [ ! -d "$loc/move" ]'
        close; { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h" "$vol/stuck"
        case="$how, killed on the way back"
        home "back-$how"; before; serve; new_place "$how" back
        pick "$to"; shut choice; hold back; move; held; killed
        check "$how: killed while the names go back: every game is whole in one of the two" whole "$old" "$x/Games"
        note "      $where"
        opened; serve
        check "...the next start goes on and finishes" eval 'until_state ready 60 && all_moved "$x" && links_to "$x" && no_rests "$to"'
        close; { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h" "$vol/back"
    done
    detach "$vol"
    # A disk that is really full: that of the support folder
    for step in ready named commit chosen; do
        case="full at $step"
        disk APFS "Support $step" 60
        home "full-$step"; mv "$sup" "$vol/sup"; sup="$vol/sup" loc="$vol/sup/prereqs/location"
        before; serve; new_place same full
        pick "$to"; hold "$step"; move; held
        for n in 1048576 4096 512; do dd if=/dev/zero of="$vol/filler.$n" bs="$n" 2>/dev/null; done
        note "      $(df -k "$vol" | tail -1)"
        release
        for n in $(seq 1 100); do ps -p "$(cat "$loc/mover.pid")" >/dev/null 2>&1 || break; sleep 0.2; done
        sleep 9
        check "the disk of the support folder is full at $step: every game is whole where TwoFly looks" in_use
        note "      that is $where; $(st state) $(st error)"
        rm -f "$vol"/filler.*
        close; serve; until_state ready 60
        check "...with room again: all in one place, and that is where every link goes" eval '{ all_moved "$x" && links_to "$x"; } || as_was "$x/Games"'
        note "      $([ -e "$x/Games" ] && echo "in the new place" || echo "in the old place")"
        close; { echo "== $case"; cat "$lg/gamesmac.log"; } >>"$ev/helper-logs.txt"; rm -rf "$h"
        detach "$vol"
    done
}
case_open() {
    home open; before; serve
    # a program that looks like a game under Wine: a file of the game open, and its name in the process list
    printf '#!/bin/bash\nexec 7<"$1"\nwhile :; do sleep 0.2; done\n' >"$t/wine-game"
    /bin/bash "$t/wine-game" "$old/CoD4 MW Online/CoD4 MW 1.7.dat" & local g=$!
    mkdir -p "$h/New"
    pick "$h/New"; move; moved 30
    check "a game is open: $(st error)" test "$(st error)" = "Call of Duty 4 Online is still open. Close it first."
    check "...nothing moved" as_was "$h/New/Games"
    kill "$g"; wait "$g" 2>/dev/null
    disk APFS "Open Disk" 300
    pick "$vol"; hold copied; move; held
    /bin/bash "$t/wine-game" "$old/CoD2 Online/CoD2Online.exe" & g=$!
    release
    for _ in $(seq 1 150); do st game | grep -q Waiting && break; sleep 0.2; done
    check "a game that is opened during the move: $(st game)" test "$(st game)" = "Waiting until Call of Duty 2 Online is closed."
    check "...it is still in the old place, whole, and that is where TwoFly looks" eval 'whole "$old" "$vol/TwoFly/Games" && [ "$(readlink "$sup/prefix/drive_c/TwoFly/Games")" = "$old" ]'
    printf 'saved while it was open' >"$old/CoD2 Online/nothing.dat"
    kill "$g"; wait "$g" 2>/dev/null
    moved
    tree "$old" | the_rest >"$t/a"
    check "...it is closed: the move goes on, with what the game wrote meanwhile" eval '[ "$(cat "$vol/TwoFly/Games/CoD2 Online/nothing.dat")" = "saved while it was open" ] && [ ! -e "$old/CoD2 Online" ] && links_to "$vol/TwoFly" && no_rests "$vol"'
    detach "$vol"
}
case_none() {
    home none bare; before; serve
    mkdir -p "$old" "$h/New"; printf 'Put your games here' >"$old/Put your Windows game folders here.txt"
    on=("${on_games[@]}"); on_games=("games=0")
    pick "$h/New"
    check "no games yet: the question has none to move" test "$(st state)|$(st games)" = "picked|0"
    move; moved
    on_games=("${on[@]}")
    check "...the location is changed, the old one with only TwoFly's own note is gone" eval 'links_to "$h/New" && [ -d "$h/New/Games" ] && [ ! -e "$old" ]'
}
case_window() {
    awk '/^loc_choose\(\) \{/{f=1} f && /<<.EOF.( &)?$/{n++; g=1; next} g && /^EOF$/{g=0; next} g{print > (out "/window" n)} f && /^}/{exit}' out="$t" "$here/gameslocation.sh"
    check "the script of the folder window compiles (osacompile)" eval '[ -s "$t/window1" ] && osacompile -o "$t/window1.scpt" "$t/window1"'
    check "...and the one that gives it the keyboard" eval '[ -s "$t/window2" ] && osacompile -l JavaScript -o "$t/window2.scpt" "$t/window2"'
    home window; before
    [ -n "${TEST_CHOOSER:-}" ] || return 0
    printf 'hello\n' >"$t/note.txt"; open -a TextEdit "$t/note.txt"; sleep 4
    testmode="" serve
    ask pick "${on_games[@]}"
    sleep 6
    screencapture -x "$ev/folder-window.png" 2>/dev/null
    local p front
    p="$(cat "$loc/chooser.pid" 2>/dev/null)"
    front="$(osascript -l JavaScript -e 'ObjC.import("Cocoa"); $.NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier' 2>/dev/null)"
    check "the real folder window is open while SETTINGS says picking" test -n "$p" -a "$(st state)" = picking
    check "...it has the keyboard, with TextEdit open before it (active: $front, the window: $p)" test "$front" = "$p"
    osascript -e 'tell application "System Events" to key code 53' >>"$ev/commands.log" 2>&1; sleep 3
    check "Esc closes it: nothing is changed" eval '[ "$(st state)$(st error)" = ready ] && as_was "$h/New"'
    ask pick "${on_games[@]}"; sleep 4
    close
    check "TwoFly closes: the folder window goes too" eval '! kill -0 "$(cat "$loc/chooser.pid" 2>/dev/null || echo 999999)" 2>/dev/null && ! kill -0 "$helper" 2>/dev/null'
    killall TextEdit 2>/dev/null
}

run "the same disk" case_same
run "another disk, and one that goes away" case_disks
run "killed halfway" case_killed
run "cancel, and TwoFly closed" case_cancel
run "too little space" case_space
run "a disk that is pulled out" case_unplug
run "folders that cannot be used" case_refused
run "the shared folder" case_shared
run "names that are there already" case_names
run "a Mac that does not take what TwoFly writes" case_unwritable
run "a game that is open" case_open
run "no games yet" case_none
run "the folder window" case_window

for i in ${images[@]+"${images[@]}"}; do rm -f "$i"; done
rm -rf "$t"
note ""
note "$passed PASS, $failed FAIL"
[ "$failed" = 0 ]
