#!/bin/bash
# The games location of TwoFly.app (SETTINGS, CHANGE...): where the games are on this Mac, and moving them to another folder.
#
# A location that the player picked is a folder X with the Windows games in X/Games and their Mac apps in X/GamesMac. In that
# layout a double-click on the released Mac apps of Call of Duty 2 and 4 keeps working: they look in ../Games next to the
# GamesMac folder they are in. The choice is in <support>/games-location (path=X, volume=<mount point> when X is not on the
# Mac's own disk), so per Mac and not in My Games. Without that file TwoFly.sh looks for a games folder as before.
#
# gamesmac.sh reads this file and calls loc_tick every second. The requests and the status that TwoFly.exe reads are in
# <support>/prereqs/location; contract: README.md "Games location on a Mac". By itself:
#   gameslocation.sh start   for TwoFly.sh, before Wine starts: finishes a switch that was cut off, prints X/Games (or nothing)
#   gameslocation.sh pick    the folder window of macOS, and a look at what was picked (request in <location>/ask)
#   gameslocation.sh move    does or goes on with the move in <location>/move
#
# A move is all or nothing, because C:\TwoFly\Games is one link:
#   copy    on another disk (and out of a shared folder) every game is copied to X/Games/.<name>.twofly-move, both sides are
#           read back and compared (SHA-256). TwoFly still uses the old place, and CANCEL deletes the copies.
#   commit  nothing of it is open and nothing changed meanwhile: the copies get their names; on the same disk the folders are
#           renamed, which is all there is to it then. The choice is saved and the links in the Wine prefixes follow.
#   delete  the old files go, each game in one step out of sight first. Not when they were in a shared folder.
# <location>/move/job says which of the three it is, so a crash or a power cut goes on there. Nothing is ever overwritten, and
# only what TwoFly.exe asks for (the games on GAMES) and the Mac apps of those games move.
# When this Mac does not take what TwoFly writes (its disk is full): no step without its state in the job, so nothing gets a new name
# without "commit" and nothing is deleted without "delete". The choice is the turning point. While it cannot be written the names go
# back, and when that fails too the job stays, so that the next start goes on. Once it is written there is only on.
#
# Tests (TWOFLY_TESTMODE=1), files in <location>: test-pick (the folder instead of the window; none = cancel), test-sha (another program
# for the SHA-256) and test-hold (the
# name of a loc_step: it waits there as long as the file is there, and makes test-held). macOS /bin/bash 3.2.

set -u

support="${TWOFLY_MAC_SUPPORT:-$HOME/Library/Application Support/TwoFly}"
logs="${TWOFLY_MAC_LOGS:-$HOME/Library/Logs/TwoFly}"
bridge="$support/gamesmac"
games="${TWOFLY_GAMESMAC_GAMES:-}"
[ -s "$bridge/games" ] && IFS= read -r games <"$bridge/games"
loc="$support/prereqs/location"
loc_choice="$support/games-location"
loc_self="${BASH_SOURCE[0]}"
loc_home="$(cd "$HOME" 2>/dev/null && pwd -P)"
loc_spare=104857600  # free space that stays free
loc_error=""
loc_pid=""     # the pick or the move that runs
loc_tries=0
mkdir -p "$loc/requests" "$logs" 2>/dev/null

loc_say() { printf '%s location: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$logs/gamesmac.log"; }
loc_value() { [ -f "$1" ] && sed -n "s/^$2=//p" "$1" | head -n 1; }
loc_low() { printf '%s' "$1" | tr '[:upper:]' '[:lower:]'; }
loc_write() { cat >"$1.new" && mv -f "$1.new" "$1" || { rm -f "$1.new"; return 1; }; }  # in one step, or 1 and what was there stays
loc_gb() { awk -v b="$1" 'BEGIN { if (b >= 1073741824) printf "%.1f GB", int(b / 107374182.4 + 0.99) / 10; else printf "%d MB", (b + 1048575) / 1048576 }'; }
loc_short() {  # as the player knows it
    case "$1" in
        "$HOME" | "$loc_home") printf '~' ;;
        "$HOME"/*) printf '~%s' "${1#"$HOME"}" ;;
        "$loc_home"/*) printf '~%s' "${1#"$loc_home"}" ;;
        *) printf '%s' "$1" ;;
    esac
}
loc_state() {  # loc_state <state> [key=value...]: what loc_tick puts in status.txt
    { printf 'state=%s\n' "$1"; shift; [ $# = 0 ] || printf '%s\n' "$@"; } | tr -d '\r' | loc_write "$loc/state"
}
loc_step() {
    [ "${TWOFLY_TESTMODE:-}" = 1 ] && [ "$(cat "$loc/test-hold" 2>/dev/null)" = "$1" ] || return 0
    [ -n "${2:-}" ] && kill -STOP -- "-$2" 2>/dev/null
    : >"$loc/test-held"
    while [ -f "$loc/test-hold" ]; do sleep 0.1; done
    [ -n "${2:-}" ] && kill -CONT -- "-$2" 2>/dev/null
    return 0
}

# --- Disks and folders ----------------------------------------------------------------------------------------------

loc_near() {  # the folder, or the nearest one above it that is there
    local p="$1"
    while [ ! -d "$p" ] && [ "$p" != / ] && [ "$p" != . ]; do p="$(dirname "$p")"; done
    printf '%s' "$p"
}
loc_real() {  # without links, also when the last part is not there yet
    local n r
    n="$(loc_near "$1")"
    r="$(cd "$n" 2>/dev/null && pwd -P)" || r="$n"
    [ "$r" = / ] && [ "$n" != "$1" ] && r=""
    printf '%s%s' "$r" "${1#"$n"}"
}
loc_mount() { df -Pk "$1" 2>/dev/null | awk 'NR == 2 && match($0, /[0-9]+%[ \t]+\//) { print substr($0, RSTART + RLENGTH - 1) }'; }
loc_free() { df -Pk "$1" 2>/dev/null | awk 'NR == 2 && match($0, /[0-9]+%[ \t]+\//) { $0 = substr($0, 1, RSTART + RLENGTH - 1); printf "%.0f", $(NF - 2) * 1024 }'; }
loc_options() {  # "exfat, local, nodev, ...": kind of disk first
    mount | awk -v at=" on $(loc_mount "$1") (" '(i = index($0, at)) { s = substr($0, i + length(at)); sub(/\)$/, "", s); print s; exit }'
}
loc_volume() {  # the mount point, nothing for the Mac's own disk
    local m
    m="$(loc_mount "$1")"
    case "$m" in / | /System/Volumes/*) ;; *) printf '%s' "$m" ;; esac
}
# Is that disk connected? A folder that stayed behind where it is mounted is on the disk of the folder above.
loc_there() { [ -z "$1" ] || { [ -d "$1" ] && [ "$(stat -f %d "$1" 2>/dev/null)" != "$(stat -f %d "$(dirname "$1")" 2>/dev/null)" ]; }; }
loc_network() {
    case "$(loc_options "$1")" in smbfs* | nfs* | afpfs* | webdav* | cifs* | ftp* | macfuse* | osxfuse*) return 0 ;; esac
    return 1
}
loc_synced() {  # a real path in a folder that is uploaded somewhere
    local p
    case "$1/" in
        "$loc_home"/Library/CloudStorage/* | "$loc_home/Library/Mobile Documents"/* | "$loc_home"/Dropbox*/* | "$loc_home/Google Drive"*/* | \
            */OneDrive/* | */OneDrive\ -*/* | */OneDrive-*/*) return 0 ;;
    esac
    for p in Desktop Documents; do  # iCloud Drive can take these two along
        case "$1/" in "$loc_home/$p"/*) ;; *) continue ;; esac
        [ "$(defaults read "$loc_home/Library/Preferences/com.apple.finder" "FXICloudDrive$p" 2>/dev/null)" = 1 ] && return 0
        [ -e "$loc_home/Library/Mobile Documents/com~apple~CloudDocs/$p" ] && return 0
    done
    [ "$(osascript -l JavaScript -e 'ObjC.import("Foundation"); function run(a) { return $.NSFileManager.defaultManager.isUbiquitousItemAtURL($.NSURL.fileURLWithPath(a[0])) ? "yes" : "no" }' "$(loc_near "$1")" 2>/dev/null)" = yes ]
}
loc_own() {  # this Mac does not take what TwoFly writes in its own folder: why
    local free
    free="$(loc_free "$support")"
    if [ "${free:-0}" -lt 10485760 ]; then printf 'The disk of this Mac is full'; else printf 'TwoFly cannot write in its own folder on this Mac'; fi
}
loc_why() {  # what macOS said -> a line for the player
    case "$1" in
        *"Operation not permitted"*) printf 'macOS does not let TwoFly use that folder. Allow TwoFly in System Settings > Privacy & Security > Files & Folders, or pick another one.' ;;
        *"Read-only file system"*) printf 'That disk is read-only. Pick another one.' ;;
        *"No space left"* | *"isk quota"*) printf 'The disk is full.' ;;
        *) printf 'TwoFly cannot write there. Pick another folder.' ;;
    esac
}

# --- What is in a game ------------------------------------------------------------------------------------------------

# loc_list <folder or file>: one line per thing in it, sorted: kind, size, time, path, link target. 1: it cannot be read, or holds
# something that TwoFly does not copy. (iconv: a Mac OS Extended disk spells an accent in another way.)
loc_list() {
    if [ -L "$1" ]; then return 1; fi
    if [ -f "$1" ]; then stat -f 'f%t%z%t%Fm%t.' "$1"; return; fi
    (
        cd "$1" 2>/dev/null || exit 1
        [ -z "$(find . \( ! -type f ! -type d ! -type l \) -o -name $'*\t*' -o -name $'*\n*' 2>&1)" ] || exit 1
        { find . -type d -exec stat -f 'd%t0%t0%t%N' {} + && find . -type f -exec stat -f 'f%t%z%t%Fm%t%N' {} + &&
            find . -type l -exec stat -f 'l%t0%t0%t%N%t%Y' {} +; } | iconv -f UTF-8-MAC -t UTF-8 | LC_ALL=C sort -t "$(printf '\t')" -k 4
        [ "${PIPESTATUS[0]}${PIPESTATUS[1]}${PIPESTATUS[2]}" = 000 ]
    )
}
loc_untimed() { cut -f 1,2,4- "$1"; }  # another disk rounds the times
loc_bytes() { awk -F '\t' '{ n += $2 } END { printf "%.0f", n }' "$1"; }

if [ -x /sbin/sha256sum ]; then loc_sha=/sbin/sha256sum; else loc_sha="shasum -a 256"; fi  # the first is 7 times faster
[ "${TWOFLY_TESTMODE:-}" = 1 ] && [ -s "$loc/test-sha" ] && loc_sha="$(cat "$loc/test-sha")"
# loc_sums <folder or file> <its list> <out> [progress]: "<SHA-256>  <path>" per file. Big ones in pieces: they show how far it is.
# No <out> at all when one is missing: two lists with the same gap would look like two equal games.
loc_pieces() {  # <file> <size> <progress> <bytes before it>
    local at=0 upto
    while [ $((at * 1048576)) -lt "$2" ]; do
        dd if="$1" bs=1048576 skip="$at" count=64 2>/dev/null || return 1
        at=$((at + 64)) upto=$((at * 1048576))
        [ -z "$3" ] || printf '%s\n' $(($4 + (upto < $2 ? upto : $2))) >"$3"
    done
}
loc_sums() (
    small=67108864
    if [ -f "$1" ]; then small=-1; else cd "$1" || exit 1; fi
    awk -F '\t' -v s="$small" '$1 == "f" && $2 <= s { print $4 }' "$2" | tr '\n' '\0' >"$3.small"
    : >"$3.part"
    [ -s "$3.small" ] && xargs -0 $loc_sha <"$3.small" >"$3.part"
    done="$(awk -F '\t' -v s="$small" '$1 == "f" && $2 <= s { n += $2 } END { printf "%.0f", n }' "$2")"
    while IFS=$'\t' read -r kind size time path; do
        [ "$kind" = f ] && [ "$size" -gt "$small" ] || continue
        printf '%s  %s\n' "$(loc_pieces "$([ "$path" = . ] && printf '%s' "$1" || printf '%s' "$path")" "$size" "${4:-}" "$done" | $loc_sha | cut -c 1-64)" "$path" >>"$3.part"
        done=$((done + size))
    done <"$2"
    LC_ALL=C sort -k 2 "$3.part" >"$3"
    rm -f "$3.part" "$3.small"
    [ "$(LC_ALL=C grep -cE '^.?[0-9a-f]{64} [ *].' "$3")" = "$(grep -c '^f' "$2")" ] && return
    loc_say "no SHA-256 of every file in $1"
    rm -f "$3"
    exit 1
)

# --- CHANGE...: the folder window, and a look at what was picked ---------------------------------------------------------

loc_choose() {
    if [ "${TWOFLY_TESTMODE:-}" = 1 ]; then cat "$loc/test-pick" 2>/dev/null; return; fi
    local chooser
    osascript - "Choose a folder for your games" "$(loc_near "$(dirname "$(loc_shown)")")" 2>>"$logs/gamesmac.log" <<'EOF' &
on run argv
    activate
    try
        set d to choose folder with prompt (item 1 of argv) default location ((POSIX file (item 2 of argv)) as alias)
    on error number n
        if n is -128 then return ""
        set d to choose folder with prompt (item 1 of argv)
    end try
    return POSIX path of d
end run
EOF
    chooser=$!
    printf '%s\n' "$chooser" >"$loc/chooser.pid"
    # The window comes above the others, but macOS gives it the keyboard only when another process asks for that.
    osascript -l JavaScript - "$chooser" >/dev/null 2>&1 <<'EOF' &
ObjC.import('Cocoa');
function run(argv) {
    $.NSApplication.sharedApplication.setActivationPolicy(1);
    for (var i = 0; i < 20; i++) {
        $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(0.25));
        var a = $.NSRunningApplication.runningApplicationWithProcessIdentifier(parseInt(argv[0], 10));
        if (a.isNil() || a.active) { if (i > 2) return; continue; }
        a.activateWithOptions(1);
    }
}
EOF
    wait "$chooser"
    rm -f "$loc/chooser.pid"
}

loc_shown() {  # the location now, as a folder
    local p
    p="$(loc_value "$loc_choice" path)"
    if [ -n "$p" ] && [ "$p/Games" = "$games" ]; then printf '%s' "$p"; else printf '%s' "$games"; fi
}

loc_pick() {
    local plan="$loc/plan" id picked
    id="$(loc_value "$loc/ask" id)"
    picked="$(loc_choose)"
    [ -n "$picked" ] || { loc_say "nothing picked"; loc_state ready; return 0; }
    rm -rf "$plan"
    mkdir -p "$plan"
    if loc_look "$picked" "$plan"; then
        loc_say "picked $picked: $(loc_value "$plan/job" to), $(loc_value "$plan/job" bytes) bytes, $(wc -l <"$plan/items" | tr -d ' ') item(s)"
        loc_state picked "id=$id" "to=$(loc_short "$(loc_value "$plan/job" to)")" "from=$(loc_short "$(loc_shown)")" \
            "games=$(loc_value "$plan/job" games)" "bytes=$(loc_value "$plan/job" bytes)" "free=$(loc_value "$plan/job" free)" \
            "synced=$([ -n "$(loc_value "$plan/job" keep)" ] && echo yes || echo no)"
    else
        loc_say "picked $picked: refused: $loc_error"
        rm -rf "$plan"
        loc_state ready "error=$loc_error"
    fi
}

loc_no() { loc_error="$1"; return 1; }

# loc_look <picked> <plan>: fills the plan, or gives 1 and loc_error. Changes nothing but a test file that goes right away.
loc_look() {
    local p="${1%/}" plan="$2" x near vol opts shown mac real keep="" links="" text line key value title="" n=0 name src dst how
    local bytes=0 need=0 largest=0 free size online=0 games_n=0 made=""
    case "$p" in *$'\n'* | *$'\t'* | *$'\r'*) loc_no "TwoFly cannot use a folder with that name."; return ;; esac
    if [ -z "$p" ]; then loc_no "TwoFly cannot write there. Pick another folder."; return; fi
    if [ ! -d "$p" ]; then loc_no "That folder is not there."; return; fi
    if ! text="$(cd "$p" 2>&1 && pwd -P && ls . 2>&1 >/dev/null)"; then loc_no "$(loc_why "$text")"; return; fi
    p="$(cd "$p" && pwd -P)"
    shown="$(loc_real "$(loc_shown)")"
    real="$(loc_real "$games")"
    mac="$(loc_real "$(dirname "$games")/GamesMac")"
    if [ "$p" -ef "$games" ] || [ "$p" -ef "$shown" ]; then loc_no "That is your games location already."; return; fi
    # A folder with other things in it gets a folder TwoFly, as on Windows.
    case "$(loc_low "$p")" in
        */twofly/games | */twofly/gamesmac) x="$(dirname "$p")" ;;
        */twofly) x="$p" ;;
        *) if [ -z "$(ls "$p")" ] && ! [ "$p" -ef "$(loc_mount "$p")" ]; then x="$p"; else x="$p/TwoFly"; fi ;;
    esac
    [ -d "$x" ] && x="$(cd "$x" && pwd -P)"
    if [ "$x" -ef "$games" ] || [ "$x" -ef "$shown" ]; then loc_no "That is your games location already."; return; fi
    if [ -e "$x" ] && [ ! -d "$x" ]; then loc_no "There is a file with that name."; return; fi
    if loc_synced "$x"; then loc_no "That folder is synced (OneDrive, iCloud): all your games would be uploaded. Pick another one."; return; fi
    case "$x/" in /System/* | /Library/* | /usr/* | /bin/* | /sbin/* | "$loc_home"/Library/* | *.app/*) loc_no "That folder belongs to macOS. Pick another one."; return ;; esac
    case "$(loc_low "$x")/" in "$(loc_low "$shown")"/* | "$(loc_low "$real")"/* | "$(loc_low "$mac")"/*)
        loc_no "That folder is inside $(loc_short "$(loc_shown)"), where your games are now. Pick one outside it."; return ;; esac
    case "$(loc_low "$real")/" in "$(loc_low "$x")"/*) loc_no "Your games are in a folder inside that one now. Pick another one."; return ;; esac
    near="$(loc_near "$x")"
    if loc_network "$near"; then loc_no "TwoFly cannot keep games in a network folder."; return; fi
    vol="$(loc_volume "$near")"
    opts="$(loc_options "$near")"
    # macOS may ask the player here whether TwoFly may use that folder or disk.
    if ! text="$(mktemp -d "$near/.twofly-XXXXXX" 2>&1)"; then loc_no "$(loc_why "$text")"; return; fi
    if ! { printf x >"$text/x" && [ "$(cat "$text/x")" = x ]; } 2>/dev/null; then rm -rf "$text"; loc_no "$(loc_why "")"; return; fi
    ln -s x "$text/link" 2>/dev/null && [ "$(cat "$text/link" 2>/dev/null)" = x ] && links=yes
    rm -rf "$text"

    # Games that others use too stay where they are, and this Mac gets a copy: a synced folder, a network folder, or the
    # folder of a TwoFly on Windows. (On Windows such a folder is only emptied when the player ticks a box for it.)
    if loc_synced "$real" || { [ -d "$games" ] && loc_network "$games"; } || [ -f "$(dirname "$games")/TwoFly.exe" ]; then keep=yes; fi

    : >"$plan/items"
    # loc_add <games|mac> <name> <title>
    loc_add() {
        name="$2"
        case "$name" in '' | . | .. | */*) return 0 ;; esac
        if [ "$1" = games ]; then src="$games/$name" dst="$x/Games/$name"; else src="$(dirname "$games")/GamesMac/$name" dst="$x/GamesMac/$name"; fi
        [ -e "$src" ] || [ -L "$src" ] || return 0
        awk -F '\t' -v k="$1" -v n="$name" 'tolower($3) == k && tolower($4) == tolower(n) { f = 1 } END { exit !f }' "$plan/items" && return 0
        n=$((n + 1))
        if [ -L "$src" ]; then loc_no "$3 is a link to another folder. TwoFly does not move that."; return; fi
        if ! loc_list "$src" >"$plan/list.$n"; then loc_no "TwoFly cannot read all files of $3."; return; fi
        if [ -z "$links" ] && grep -q '^l' "$plan/list.$n"; then loc_no "That disk cannot hold the links in $3."; return; fi
        size="$(loc_bytes "$plan/list.$n")"
        if [ -e "$dst" ] || [ -L "$dst" ]; then
            loc_list "$dst" >"$plan/there" 2>/dev/null
            loc_untimed "$plan/list.$n" >"$plan/a"
            loc_untimed "$plan/there" >"$plan/b"
            if ! cmp -s "$plan/a" "$plan/b"; then loc_no "$name is in that folder already, and it is another one. Move it away first."; return; fi
            how=there
        elif [ -z "$keep" ] && [ "$(stat -f %d "$src")" = "$(stat -f %d "$near")" ]; then how=rename
        else
            how=copy
            need=$((need + size))
            value="$(awk -F '\t' '$2 > m { m = $2 } END { printf "%.0f", m }' "$plan/list.$n")"
            [ "$value" -gt "$largest" ] && largest="$value"
        fi
        [ "$1" = games ] && bytes=$((bytes + size))
        [ -n "$keep" ] && [ "$how" = copy ] &&
            online=$((online + $(find "$src" -type f -flags +dataless -exec stat -f %z {} + 2>/dev/null | awk '{ n += $1 } END { printf "%.0f", n }')))
        printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$n" "$how" "$1" "$name" "$size" "$3" >>"$plan/items"
    }
    if [ -d "$games" ]; then
        while IFS= read -r line; do
            value="${line#*=}"
            case "${line%%=*}" in
                games) case "$value" in '' | *[!0-9]*) ;; *) games_n="$value" ;; esac ;;
                unit) title="$value" ;;
                item) loc_add games "$value" "$title" || return 1 ;;
            esac
        done <"$loc/ask"
        # The Mac apps of those games: a package whose manifest names an exe in one of the folders above.
        for src in "$(dirname "$games")"/GamesMac/*/; do
            src="${src%/}"
            [ -d "$src" ] && [ ! -L "$src" ] || continue
            line="$src/Contents/Resources/twofly.json"
            [ -f "$line" ] || line="$src/twofly.json"
            key="$(plutil -extract exe raw -o - "$line" 2>/dev/null)"
            case "$key" in ../../Games/*) key="${key#../../Games/}" ;; *) continue ;; esac
            title="$(awk -F '\t' -v n="${key%%/*}" '$3 == "games" && tolower($4) == tolower(n) { print $6; exit }' "$plan/items")"
            [ -z "$title" ] || loc_add mac "${src##*/}" "$title" || return 1
        done
    fi
    free="$(loc_free "$near")"
    if [ "$need" -gt 0 ]; then
        if [ "$largest" -gt 4294967295 ]; then
            case "$opts" in msdos*) loc_no "That disk is FAT32, which cannot hold files over 4 GB."; return ;; esac
        fi
        if [ "${free:-0}" -lt $((need + loc_spare)) ]; then
            loc_no "Not enough free space there: $(loc_gb $((need + loc_spare))) needed, $(loc_gb "${free:-0}") free."; return
        fi
        if [ "$online" -gt 0 ] && [ "$(loc_free "$games")" -lt $((online + loc_spare)) ]; then
            loc_no "Not enough free space on this Mac to download the games from the shared folder first: $(loc_gb $((online + loc_spare))) needed."; return
        fi
    fi
    for value in "$x" "$x/Games" "$x/GamesMac"; do [ -d "$value" ] || made="$made|${value#"$x"}"; done
    {
        printf 'state=copy\nto=%s\nvolume=%s\nold=%s\nold_volume=%s\n' "$x" "$vol" "$games" "$([ -d "$games" ] && loc_volume "$games")"
        printf 'keep=%s\nplain=%s\ngames=%s\nbytes=%s\nneed=%s\nfree=%s\nmade=%s\n' "$keep" \
            "$(loc_plain "$opts")" "$games_n" "$bytes" "$need" "$([ "$need" -gt 0 ] && printf '%s' "$free")" "$made"
    } >"$plan/job"
    # A game that is missing in the plan would stay behind
    [ "$(grep -c '' "$plan/items")" = "$n" ] && [ "$(loc_value "$plan/job" made)" = "$made" ] || loc_no "$(loc_own). Make some room first."
}
# A disk that has no place for what only macOS keeps with a file: then cp leaves that out (it would write "._" files).
loc_plain() { case "$1" in apfs* | hfs*) ;; *) printf yes ;; esac; }

# --- The move --------------------------------------------------------------------------------------------------------------

loc_job() { loc_value "$loc/move/job" "$1"; }
loc_set() {  # loc_set <copy|commit|delete>: the step that comes now is on the disk. 1: it is not, and the job is as it was
    local job
    [ "$(loc_job state)" = "$1" ] && return 0
    job="$(sed "s/^state=.*/state=$1/" "$loc/move/job")" && printf '%s\n' "$job" | loc_write "$loc/move/job" && [ "$(loc_job state)" = "$1" ] && sync
}
loc_order() {  # loc_order <0|1>: the things of this move, an exe first (0) or last (1)
    awk -F '\t' -v exe="$1" '{ print (tolower($4) ~ /\.exe$/ ? exe : 1 - exe) "\t" $0 }' "$loc/move/items" | sort -s -n -k 1,1 | cut -f 2-
}
loc_src() { if [ "$1" = games ]; then printf '%s/%s' "$old" "$2"; else printf '%s/GamesMac/%s' "$(dirname "$old")" "$2"; fi; }
loc_dst() { if [ "$1" = games ]; then printf '%s/Games/%s' "$to" "$2"; else printf '%s/GamesMac/%s' "$to" "$2"; fi; }
loc_tmp() { printf '%s/.%s.%s' "$(dirname "$1")" "$(basename "$1")" "$2"; }
loc_drop() { [ -e "$1" ] || [ -L "$1" ] || return 0; chflags -R nouchg "$1" 2>/dev/null; rm -rf "$1" 2>>"$logs/gamesmac.log"; }
loc_halt() { [ -e "$loc/cancel" ] || [ -e "$loc/stop" ] || ! kill -0 "$PPID" 2>/dev/null; }
loc_present() { loc_there "$(loc_job volume)" && loc_there "$(loc_job old_volume)"; }  # both disks

loc_tell() {  # loc_tell <bytes done of this step> [text instead of the game]
    local pct=0
    [ "$loc_total" -gt 0 ] && pct=$(((loc_done + $1) * 100 / loc_total))
    [ "$pct" -gt 99 ] && pct=99
    if [ -n "${2:-}" ]; then loc_state moving "to=$(loc_short "$to")" "percent=$pct" "game=$2"
    else loc_state moving "to=$(loc_short "$to")" "percent=$pct" "game=$loc_title" "number=$loc_number" "count=$loc_count"; fi
}

# loc_wait <what is done, in bytes: a command> <process group...>: follows them; 1 when it has to stop.
loc_wait() {
    local how="$1" p alive=1
    shift
    printf '%s\n' "$@" >>"$loc/move/children"
    while [ "$alive" = 1 ]; do
        alive=0
        for p in "$@"; do kill -0 "$p" 2>/dev/null && alive=1; done
        if loc_halt; then
            for p in "$@"; do kill -- "-$p" 2>/dev/null; done
            wait "$@" 2>/dev/null
            return 1
        fi
        [ "$alive" = 0 ] || { loc_tell "$($how)"; sleep 0.4; }
    done
    return 0
}

# loc_copy <source> <temporary name> <n> <size>: 0 the copy is right; 1 stopped; 2 the source changed; 3 it cannot (loc_error)
loc_copy() {
    local src="$1" tmp="$2" n="$3" size="$4" m="$loc/move" try flags=-Rpn cp_pid a b path
    [ -n "$(loc_job plain)$(loc_job keep)" ] && flags=-RpnX
    loc_copied() { local k; k="$(du -sk "$tmp" 2>/dev/null | cut -f 1)"; k=$((${k:-0} * 1024)); echo $((k < size ? k : size)); }
    loc_read() { local k; k="$(cat "$m/read" 2>/dev/null)"; echo $((size + ${k:-0})); }
    for try in 1 2 3; do
        # What an earlier start copied stays when it has the right size; whether it is right is seen below.
        if [ -e "$tmp" ] || [ -L "$tmp" ]; then
            if ! loc_list "$tmp" >"$m/have"; then loc_drop "$tmp"
            elif [ -d "$tmp" ] && [ -d "$src" ]; then
                loc_untimed "$m/list.$n" >"$m/a"
                loc_untimed "$m/have" | grep -vxFf "$m/a" | sort -r | while IFS=$'\t' read -r a b path; do
                    [ "$a" = l ] && path="${path%%$'\t'*}"
                    [ "$a" = d ] && [ "$path" = . ] || rm -rf "${tmp:?}/${path#./}"
                done
            elif [ "$(loc_bytes "$m/have")" != "$size" ]; then loc_drop "$tmp"; fi
        fi
        loc_say "copying $src ($size bytes)${try:+, try $try}"
        if [ -d "$src" ]; then
            case "$src" in
                *.app) loc_drop "$tmp"; if [ "$flags" = -RpnX ]; then ditto --norsrc --noextattr --noacl "$src" "$tmp"; else ditto "$src" "$tmp"; fi ;;
                *) mkdir -p "$tmp" && cp "$flags" "$src/." "$tmp/" ;;
            esac >/dev/null 2>"$m/cp.txt" &
        else cp "$flags" "$src" "$tmp" >/dev/null 2>"$m/cp.txt" & fi
        cp_pid=$!
        if [ "$(cat "$loc/test-hold" 2>/dev/null)" = copying ]; then while kill -0 "$cp_pid" 2>/dev/null && [ "$(loc_copied)" -lt 1048576 ]; do :; done; loc_step copying "$cp_pid"; fi
        loc_wait loc_copied "$cp_pid" || return 1
        loc_step copied
        if ! loc_list "$tmp" >"$m/have" || ! loc_untimed "$m/have" | cmp -s - <(loc_untimed "$m/list.$n"); then
            loc_say "the copy of $src is not complete: $(head -n 3 "$m/cp.txt" | tr '\n' ' ')"
            loc_present || { loc_error=away; return 3; }
            loc_list "$src" >"$m/now" 2>/dev/null
            cmp -s "$m/now" "$m/list.$n" || return 2
            grep -q 'No space left\|not permitted\|Read-only\|Permission denied' "$m/cp.txt" && { loc_error="$(loc_why "$(cat "$m/cp.txt")")"; return 3; }
            continue
        fi
        # Read both sides back.
        rm -f "$m/read"
        [ -s "$m/sha.$n" ] || loc_sums "$src" "$m/list.$n" "$m/sha.$n" 2>/dev/null &
        a=$!
        loc_sums "$tmp" "$m/have" "$m/got" "$m/read" 2>/dev/null &
        b=$!
        loc_wait loc_read "$a" "$b" || { rm -f "$m/sha.$n"; return 1; }
        cmp -s "$m/sha.$n" "$m/got" && return 0
        loc_present || { loc_error=away; return 3; }
        loc_list "$src" >"$m/now" 2>/dev/null
        cmp -s "$m/now" "$m/list.$n" || return 2
        loc_say "the copy of $src is not the same, again"
        [ -d "$tmp" ] || loc_drop "$tmp"
        LC_ALL=C comm -13 <(LC_ALL=C sort "$m/sha.$n") <(LC_ALL=C sort "$m/got") | cut -c 67- | while IFS= read -r path; do rm -f "$tmp/${path#./}"; done
        rm -f "$m/sha.$n"
    done
    loc_error="$loc_title does not arrive undamaged on that disk."
    return 3
}

# The game that is open now, or nothing: one that this helper runs, a Mac app that was opened by itself, or any Wine program
# with one of the files (or its folder) open.
loc_open() {
    local f p n how kind name size title at
    for f in "$bridge"/runs/*.status; do
        [ -f "$f" ] || continue
        case "$(loc_value "$f" state)" in exited | failed | '') continue ;; esac
        [ $(($(date +%s) - $(loc_value "$f" updated))) -le 20 ] && { loc_value "$f" title; return; }
    done
    for f in "$support"/.*-app.pid; do
        p="$(cat "$f" 2>/dev/null)"
        [ -n "$p" ] && ps -p "$p" -o command= 2>/dev/null | grep -q '\.app/Contents/MacOS/' && { basename "$(ps -p "$p" -o command= | sed 's#\.app/Contents/MacOS/.*##')"; return; }
    done
    lsof -nPw -u "$(id -un)" -Fpn 2>/dev/null >"$loc/move/lsof"
    while IFS=$'\t' read -r n how kind name size title; do
        at="$(loc_src "$kind" "$name")"
        [ -e "$at" ] || continue
        at="$(cd "$(dirname "$at")" && pwd -P)/$name"
        for p in $(awk -v at="$at/" '/^p/ { p = substr($0, 2) } /^n/ && index(substr($0, 2) "/", at) == 1 { print p }' "$loc/move/lsof" | sort -u); do
            ps -ww -p "$p" -o command= 2>/dev/null | grep -qi 'wine\|mach9\|\.exe' && { printf '%s\n' "$title"; return; }
        done
    done <"$loc/move/items"
}
loc_closed() {  # waits until nothing is open: at most <seconds> (then 1), without a number until it is or it has to stop
    local i=0 who
    while who="$(loc_open)"; [ -n "$who" ]; do
        i=$((i + 1))
        loc_error="$who is still open. Close it first."
        [ -n "${1:-}" ] && [ "$i" -gt "$1" ] && return 1
        loc_halt && return 1
        [ "$i" -gt 2 ] && loc_tell 0 "Waiting until $who is closed."
        sleep 1
    done
    return 0
}

loc_undo() {  # nothing of the old place has gone: the copies go
    local n how kind name size title d
    while IFS=$'\t' read -r n how kind name size title; do
        [ "$how" = copy ] && loc_drop "$(loc_tmp "$(loc_dst "$kind" "$name")" twofly-move)"
    done <"$loc/move/items"
    for d in /GamesMac /Games ''; do case "$(loc_job made)|" in *"|$d|"*) rmdir "$to$d" 2>/dev/null ;; esac; done
    rm -rf "$loc/move"
}
loc_end() {  # loc_end <why> [note]: the move ends without a move
    loc_say "over: nothing moved. $1"
    loc_undo
    if [ "${2:-}" = note ]; then loc_state ready "note=$1"; else loc_state ready "error=$1"; fi
}
loc_away() {  # a disk went away: loc_tick goes on when it is back
    loc_say "a disk is away, the rest waits for it"
    loc_state ready "error=The disk is gone, so your games did not move. TwoFly goes on when it is back."
}

loc_link() {  # in one step, and only a link: a real folder there is left alone. 1: it goes where it went
    [ -L "$2" ] || return 0
    rm -f "$2.new"
    { ln -s "$1" "$2.new" && mv -fh "$2.new" "$2"; } 2>/dev/null
    [ "$(readlink "$2")" = "$1" ] || { rm -f "$2.new"; return 1; }
}
loc_chosen() { [ "$(loc_value "$loc_choice" path)" = "$to" ]; }  # the choice says $to: from now on the games are there
loc_use() {  # what else says where the games are follows the choice: the helper, and the links in the Wine prefixes. 1: not all of it
    local p r=0
    printf '%s\n' "$to/Games" | loc_write "$bridge/games" || r=1
    for p in "$support"/prefix "$support"/prefix-*; do
        loc_link "$to/Games" "$p/drive_c/TwoFly/Games" || r=1
        loc_link "$to/GamesMac" "$p/drive_c/TwoFly/GamesMac" || r=1
    done
    games="$to/Games"
    return "$r"
}

# loc_names <forward|back>: the copies get their names, or on the same disk the folders their new place; an exe last. Which ones are
# done can be seen: the thing it comes from is not there any more. 1: not all of them.
loc_names() {
    local n how kind name size title from dst seen=0 left=""
    [ "$1" = forward ] && { mkdir -p "$to/Games" 2>/dev/null || return 1; }
    while IFS=$'\t' read -r n how kind name size title <&3; do
        seen=$((seen + 1))
        dst="$(loc_dst "$kind" "$name")"
        if [ "$how" = rename ]; then from="$(loc_src "$kind" "$name")"; elif [ "$how" = copy ]; then from="$(loc_tmp "$dst" twofly-move)"; else continue; fi
        if [ "$1" = forward ]; then
            [ -e "$from" ] || { [ -e "$dst" ] && continue; loc_say "$from is not there any more"; return 1; }
            { [ -e "$dst" ] || [ -L "$dst" ]; } && { loc_error="$name is in that folder already. Move it away first."; return 1; }
            { mkdir -p "$(dirname "$dst")" && mv "$from" "$dst"; } 2>>"$logs/gamesmac.log" || return 1
            loc_step named
        elif [ ! -e "$from" ] && [ -e "$dst" ]; then
            mv "$dst" "$from" 2>>"$logs/gamesmac.log" || left=1
            loc_step back
        fi
    done 3< <(loc_order 1)
    [ "$seen" = "$(grep -c '' "$loc/move/items")" ] && [ -z "$left" ] || return 1
    [ "$1" = forward ] || loc_present  # what is on a disk that is away did not go back
}
# loc_commit: 0 the games are in $to now. 1 nothing has changed, every name is as it was. 2 halfway: the job has to stay, the next try or
# start goes on from there. 1 and 2: why is in loc_error (or nothing: $to cannot be written).
loc_commit() {
    if ! loc_chosen; then
        loc_set commit || { loc_error="$(loc_own), so nothing was moved."; return 1; }
        if loc_names forward; then
            loc_step commit
            printf 'path=%s\nvolume=%s\n' "$to" "$(loc_job volume)" | loc_write "$loc_choice"
            loc_chosen || loc_error="$(loc_own), so nothing was moved."
        fi
        if ! loc_chosen; then
            loc_say "the switch to $to does not work, the names go back: ${loc_error:-no access there}"
            if loc_names back; then loc_set copy; return 1; fi
            loc_error="The move stopped halfway: some of your games are in $(loc_short "$to") now. Open TwoFly again, then it goes on."
            return 2
        fi
    fi
    loc_step chosen
    loc_use && loc_set delete && return 0
    loc_error="$(loc_own). Your games are in $(loc_short "$to") now. Open TwoFly again, then it does the rest."
    return 2
}

loc_delete() {  # loc_delete <go on after a break: then everything is read once more>
    local n how kind name size title src dst going m="$loc/move" ok
    [ -n "$(loc_job keep)" ] && return 0
    while IFS=$'\t' read -r n how kind name size title <&3; do
        [ "$how" = rename ] && continue
        src="$(loc_src "$kind" "$name")" dst="$(loc_dst "$kind" "$name")"
        going="$(loc_tmp "$src" twofly-old)"
        if [ -e "$src" ] || [ -e "$going" ]; then
            ok=""
            loc_list "$dst" >"$m/have" 2>/dev/null && loc_untimed "$m/have" | cmp -s - <(loc_untimed "$m/list.$n") && ok=1
            if [ -n "$ok" ] && [ -n "${1:-}" ]; then loc_sums "$dst" "$m/have" "$m/got" && cmp -s "$m/got" "$m/sha.$n" || ok=""; fi
            if [ -n "$ok" ] && [ -e "$src" ]; then { loc_list "$src" >"$m/now" 2>/dev/null && cmp -s "$m/now" "$m/list.$n"; } || ok=""; fi
            if [ -z "$ok" ]; then loc_say "$src stays: it is not what was moved"; continue; fi
            [ -e "$src" ] && { mv "$src" "$going" 2>>"$logs/gamesmac.log" || continue; }
            loc_step deleting
            loc_drop "$going"
        fi
    done 3< <(loc_order 0)
}
loc_tidy() {  # the old folders, only when nothing of the player is in them
    local d left
    [ -d "$old" ] && [ -z "$(loc_job keep)" ] || return 0
    left="$old/Put your Windows game folders here.txt"
    [ "$(ls "$old")" = "${left##*/}" ] && rm -f "$left"
    for d in "$old" "$(dirname "$old")/GamesMac" "$(dirname "$old")"; do
        [ "$d" = "$(dirname "$old")" ] && [ "$(basename "$old")" != Games ] && continue
        [ -d "$d" ] && [ "$(ls -A "$d")" = .DS_Store ] && rm -f "$d/.DS_Store"
        rmdir "$d" 2>/dev/null
    done
}

loc_move() {
    local m="$loc/move" to old state again="" try r n how kind name size title p changed text
    set -m  # every step its own process group: to stop it at once, and to find what a killed one left behind
    printf '%s\n' "$$" >"$loc/mover.pid"
    [ -s "$m/children" ] && while read -r p; do
        ps -ax -o pgid=,command= | awk -v g="$p" '$1 == g' | grep -q 'gameslocation\.sh\|twofly-move' && kill -KILL -- "-$p" 2>/dev/null
    done <"$m/children"
    : >"$m/children"
    caffeinate -i -w $$ >/dev/null 2>&1 &
    to="$(loc_job to)" old="$(loc_job old)" state="$(loc_job state)"
    [ -f "$m/begun" ] && again=1
    : >"$m/begun"
    loc_title="" loc_number=0 loc_done=0
    loc_count="$(awk -F '\t' '$3 == "games" { print $6 }' "$m/items" | sort -u | wc -l | tr -d ' ')"  # a loose exe has its parts
    loc_total="$(awk -F '\t' '$2 != "rename" { n += 2 * $5 } END { printf "%.0f", n }' "$m/items")"
    loc_say "${again:+going on: }$state, to $to from $old$([ -n "$(loc_job keep)" ] && echo ' (a copy: the old folder is shared)')"
    if [ "$state" = copy ]; then
        loc_tell 0 "Getting ready..."
        if [ -z "$again" ] && ! loc_closed 5; then loc_end "$loc_error"; return; fi
        for try in 1 2 3 4; do
            [ "$try" = 4 ] && { loc_end "The files of $loc_title keep changing. Is it still open?"; return; }
            changed="" loc_title="" loc_number=0 loc_done=0
            while IFS=$'\t' read -r n how kind name size title <&4; do
                [ "$kind" = games ] && [ "$title" != "$loc_title" ] && loc_number=$((loc_number + 1))
                loc_title="$title"
                r=0
                [ "$how" = rename ] || loc_tell 0
                if [ ! -e "$(loc_src "$kind" "$name")" ] && [ "$how" != rename ]; then loc_error="$title is not there any more."; r=3
                elif [ "$how" = copy ]; then
                    mkdir -p "$(dirname "$(loc_dst "$kind" "$name")")" 2>"$m/cp.txt" || { loc_error="$(loc_why "$(cat "$m/cp.txt")")"; r=3; }
                    [ "$r" = 0 ] && { loc_copy "$(loc_src "$kind" "$name")" "$(loc_tmp "$(loc_dst "$kind" "$name")" twofly-move)" "$n" "$size"; r=$?; }
                elif [ "$how" = there ]; then
                    loc_sums "$(loc_src "$kind" "$name")" "$m/list.$n" "$m/sha.$n"
                    loc_sums "$(loc_dst "$kind" "$name")" "$m/list.$n" "$m/got"
                    cmp -s "$m/sha.$n" "$m/got" || { loc_error="$name is in that folder already, and it is another one. Move it away first."; r=3; }
                fi
                case "$r" in
                    1) break ;;
                    2) changed=1 ;;
                    3) loc_present || { loc_away; return; }; loc_end "$loc_error"; return ;;
                esac
                [ "$how" = rename ] || loc_done=$((loc_done + 2 * size))
            done 4<"$m/items"
            if [ -z "$changed" ] && ! loc_halt; then
                loc_step ready
                loc_closed
            fi
            if [ -e "$loc/cancel" ]; then loc_end "Stopped. Nothing was moved." note; return; fi
            if loc_halt; then loc_say "TwoFly closes, the next start goes on"; loc_state ready; return; fi
            # Did anything in the old place change meanwhile? Then that has to come along too.
            : >"$m/fresh"
            while IFS=$'\t' read -r n how kind name size title <&4; do
                if ! loc_list "$(loc_src "$kind" "$name")" >"$m/now"; then changed=1
                elif ! cmp -s "$m/now" "$m/list.$n"; then
                    loc_say "$name changed meanwhile"
                    mv -f "$m/now" "$m/list.$n"
                    rm -f "$m/sha.$n"
                    size="$(loc_bytes "$m/list.$n")"
                    [ "$how" = rename ] || changed=1
                fi
                printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$n" "$how" "$kind" "$name" "$size" "$title" >>"$m/fresh"
            done 4<"$m/items"
            # The same list with other sizes: a full disk cuts it off, and what is not in it would stay behind
            if ! { [ "$(cut -f 1-4,6 "$m/fresh")" = "$(cut -f 1-4,6 "$m/items")" ] && mv -f "$m/fresh" "$m/items"; }; then loc_end "$(loc_own), so nothing was moved."; return; fi
            [ -n "$changed" ] || break
        done
    elif [ "$state" = commit ]; then  # (time may have passed: a disk was away)
        loc_closed || { loc_state ready; return; }
    fi
    if [ "$state" != delete ]; then
        loc_error=""
        loc_commit
        r=$?
        if [ "$r" != 0 ]; then
            loc_present || { loc_away; return; }
            if [ "$r" = 1 ]; then loc_end "${loc_error:-TwoFly cannot write there. Pick another folder.}"; return; fi
            loc_say "halfway: $loc_error"
            loc_state ready "error=$loc_error"
            return
        fi
        loc_say "the games are in $to now"
    fi
    loc_state moving "to=$(loc_short "$to")" percent=99 "game=Cleaning up..." cancel=no
    loc_delete "$again"
    loc_present || { loc_say "a disk is away: the old files go when it is back"; loc_state ready; return; }
    loc_tidy
    n="$(loc_job games)"
    text=""
    if [ -n "$(loc_job keep)" ] && [ "$n" -gt 0 ]; then text="$n $([ "$n" = 1 ] && echo game || echo games) copied. The shared folder keeps its own."
    elif [ "$n" -gt 0 ]; then text="$n $([ "$n" = 1 ] && echo game || echo games) moved."; fi
    loc_say "over: ${text:-the location is changed}"
    rm -rf "$m"
    loc_state ready "note=$text"
}

# --- In the loop of gamesmac.sh ---------------------------------------------------------------------------------------------

loc_run() { /bin/bash "$loc_self" "$1" </dev/null >/dev/null 2>>"$logs/gamesmac.log" & loc_pid=$!; }
loc_moving() { grep -qs '^state=moving' "$loc/state"; }
loc_between() { loc_moving || [ "$(loc_job state)" = commit ]; }  # the games are, or can be, in two places: no Mac app comes now

loc_begin() {  # when the helper starts: nothing of an earlier TwoFly is asked any more
    rm -f "$loc"/requests/* "$loc/cancel" "$loc/stop" "$loc/ask"
    rm -rf "$loc/plan"
    loc_state ready
    loc_tick
}

# loc_tick [busy]: busy = a Mac app is being placed in GamesMac now, a move waits for that
loc_tick() {
    local req action p v gone="" to old
    [ -s "$bridge/games" ] && IFS= read -r games <"$bridge/games"
    export TWOFLY_GAMESMAC_GAMES="$games"  # for "handle" and "app"
    if [ -n "$loc_pid" ] && ! kill -0 "$loc_pid" 2>/dev/null; then
        loc_pid=""
        if grep -qs '^state=picking' "$loc/state" || { [ -f "$loc/move/job" ] && loc_moving; }; then loc_state ready; fi
        rm -f "$loc/cancel"
    fi
    if [ -z "$loc_pid" ] && [ ! -f "$loc/move/job" ]; then  # over, but it could not say so: a full disk
        if loc_moving; then loc_state ready "error=The move stopped: $(loc_own). Your games are in $(loc_short "$(loc_shown)")."
        elif grep -qs '^state=picking' "$loc/state"; then loc_state ready; fi
    fi
    for req in "$loc"/requests/*.req; do
        [ -f "$req" ] || continue
        action="$(loc_value "$req" action)"
        [ "$action" = move ] && [ -n "$loc_pid" ] && ! loc_moving && continue  # the look at that folder is just ending
        loc_say "asked: $action $(loc_value "$req" to)"
        case "$action" in
            pick) [ -z "$loc_pid" ] && { mv -f "$req" "$loc/ask"; loc_state picking; loc_run pick; } ;;
            move)
                if [ -z "$loc_pid" ] && [ -f "$loc/plan/job" ] && [ "$(loc_value "$req" to)" = "$(loc_value "$loc/state" to)" ]; then
                    if [ -d "$loc/move" ]; then  # an older one that waited, for its disk for example: the player wants something else now
                        to="$(loc_job to)" old="$(loc_job old)"
                        if [ "$(loc_job state)" = commit ] && loc_present && { loc_chosen || ! loc_names back; }; then
                            loc_say "the move to $to is halfway and cannot go back: it stays"
                            rm -rf "$loc/plan"
                            loc_state ready "error=An earlier move, to $(loc_short "$to"), is not finished. Open TwoFly again, then it goes on."
                            rm -f "$req"
                            continue
                        fi
                        loc_say "the move to $to that was not finished is dropped"
                        case "$(loc_job state)" in copy | commit) loc_chosen || loc_undo ;; esac
                        rm -rf "$loc/move"
                    fi
                    mv "$loc/plan" "$loc/move"
                    loc_tries=0
                    loc_state moving "to=$(loc_short "$(loc_job to)")" percent=0 "game=Getting ready..."
                elif [ -z "$loc_pid" ]; then
                    loc_state ready "error=That did not work, nothing was moved. Press CHANGE... again."
                fi ;;
            cancel) if loc_moving; then : >"$loc/cancel"; elif [ -z "$loc_pid" ]; then rm -rf "$loc/plan"; loc_state ready; fi ;;
            open) if [ "${TWOFLY_TESTMODE:-}" = 1 ]; then loc_say "test: would open $(loc_shown)"; else open "$(loc_shown)" 2>>"$logs/gamesmac.log"; fi ;;
        esac
        rm -f "$req"
    done
    if [ -z "$loc_pid" ] && [ -f "$loc/move/job" ] && [ -z "${1:-}" ] && [ "$loc_tries" -lt 5 ] && loc_present; then
        p="$(cat "$loc/mover.pid" 2>/dev/null)"
        if [ -z "$p" ] || ! ps -p "$p" -o command= 2>/dev/null | grep -q 'gameslocation\.sh move'; then  # else one of a killed helper still stops
            loc_tries=$((loc_tries + 1))
            rm -f "$loc/stop"
            loc_state moving "to=$(loc_short "$(loc_job to)")" percent=0 "game=Getting ready..."
            loc_run move
        fi
    fi
    # Gone: the folder that was picked is on a disk that is not connected. Nothing is made in its place.
    v="$(loc_value "$loc_choice" path)"
    [ -n "$v" ] && [ "$v/Games" = "$games" ] || v=""
    if [ -n "$v" ] && ! { loc_there "$(loc_value "$loc_choice" volume)" && [ -d "$games" ]; }; then gone=1; fi
    {
        printf 'version=2\nupdated=%s\npath=%s\n' "$(date +%s)" "$(loc_short "$(loc_shown)")"
        [ -z "$v" ] || printf 'own=yes\n'
        if [ -n "$gone" ] && grep -qs '^state=ready' "$loc/state"; then printf 'state=gone\n'; else cat "$loc/state" 2>/dev/null; fi
    } | loc_write "$loc/status.txt"
}

loc_stop() {  # TwoFly is closed: a move stops here, the next start goes on; the folder window closes
    [ -n "$loc_pid" ] || return 0
    : >"$loc/stop"
    [ -s "$loc/chooser.pid" ] && kill "$(cat "$loc/chooser.pid")" 2>/dev/null
    return 0
}

# --- For TwoFly.sh, before Wine starts -----------------------------------------------------------------------------------------

loc_start() {
    local to old v p i=0
    p="$(cat "$loc/mover.pid" 2>/dev/null)"
    # The one of a TwoFly that was just closed may be busy with it: a matter of seconds
    while [ "$(loc_job state)" = commit ] && [ "$i" -lt 150 ] && ps -p "${p:-0}" -o command= 2>/dev/null | grep -q 'gameslocation\.sh move'; do sleep 0.2; i=$((i + 1)); done
    if [ "$(loc_job state)" = commit ] && [ "$i" -lt 150 ] && loc_present; then
        to="$(loc_job to)" old="$(loc_job old)"
        loc_say "going on: the switch to $to"
        loc_commit || loc_say "not yet: ${loc_error:-no access there}"  # the helper tries again, and tells the player
    fi
    v="$(loc_value "$loc_choice" path)"
    [ -n "$v" ] || return 0
    [ -z "$(loc_value "$loc_choice" volume)" ] && mkdir -p "$v/Games" 2>/dev/null
    printf '%s/Games\n' "$v"
}

if [ "${BASH_SOURCE[0]}" = "$0" ]; then
    case "${1:-}" in
        start) loc_start ;;
        pick) loc_pick ;;
        move) loc_move ;;
        *) echo "usage: gameslocation.sh start | pick | move" >&2; exit 2 ;;
    esac
fi
