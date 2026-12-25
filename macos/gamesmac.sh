#!/bin/bash
# GamesMac helper of TwoFly.app (macOS): runs the games of the GamesMac packages on their own Wine runtime.
#
# A GamesMac package (GamesMac/<name>/twofly.json next to the Games folder, "type": "mac") says on which runtime one of the
# Windows games in Games runs on a Mac: CoD2 Online on Mach9 (arm64 Wine + FEX + mtld3d). TwoFly.exe runs on it too, in
# a Wine prefix of its own, and stays open there, so it writes a launch request into the bridge folder and this helper,
# started by TwoFly.sh next to TwoFly.exe, does the rest:
#   - the runtime: downloaded once into <support>/runtimes/<name>-<tag>/ (size and SHA-256 checked, unpacked with tar,
#     which keeps the permissions and the runtime's own code signature; nothing in it is changed). TwoFly.exe runs on one of
#     these too: TwoFly.sh gets it with the same steps (get_runtime), so the same version is there only once;
#   - the Wine prefix of the games, <support>/prefix-<name>, made on first use, with C:\TwoFly\Games -> the games folder, so
#     a game has the same Windows path as in TwoFly.exe; Documents is the Mac's own (Wine maps it), so My Games, the
#     settings, the saves and the logs are the same in both;
#   - the game: started with the package's environment and TwoFly's arguments, followed until the runtime's wineserver of
#     that prefix has ended (a stub may hand over to the real game), and the state written to runs/<id>.status.
#
# It also gets the Mac app that goes with a game (mac_apps below) when the game is there and its app is not.
#
#   gamesmac.sh serve <owner pid>     the loop TwoFly.sh starts; it ends when no owner is left and no game runs
#   gamesmac.sh handle <id>           one request (the loop runs this in the background)
#   gamesmac.sh app <line>            one line of mac_apps (the same)
#   gamesmac.sh runtime <file> <name> <tag> <URL> <SHA-256> <size> <its wine>    for TwoFly.sh: get_runtime, with what is going on
#                                     in <file> (text=, progress=, detail=). Exit code: 0 it is there, 10 no internet, 11 the
#                                     server does not have it, 12 no room, 13 damaged, 14 it cannot be unpacked
#
# Environment: TWOFLY_MAC_SUPPORT (support folder), TWOFLY_MAC_LOGS (log folder), TWOFLY_GAMESMAC_GAMES (the games folder,
# C:\TwoFly\Games of TwoFly.exe), TWOFLY_TESTMODE=1 (allows the "test" runtime: a file:/// archive, for the smoke test; the
# Mac apps then come only from TWOFLY_TEST_GAMESMAC_URL, a folder or URL instead of the game's latest release).
# The bridge folder <support>/gamesmac (TWOFLY_GAMESMAC_DIR for TwoFly.exe) and the request and status files:
# macos/README.md, "GamesMac". macOS /bin/bash 3.2: no associative arrays.

set -u

support="${TWOFLY_MAC_SUPPORT:-$HOME/Library/Application Support/TwoFly}"
logs="${TWOFLY_MAC_LOGS:-$HOME/Library/Logs/TwoFly}"
games="${TWOFLY_GAMESMAC_GAMES:-}"  # the start value: <bridge>/games is what counts, the player can move the games (gameslocation.sh)
bridge="$support/gamesmac"
[ -s "$bridge/games" ] && IFS= read -r games <"$bridge/games"
log="$logs/gamesmac.log"
mkdir -p "$logs" "$bridge/requests" "$bridge/runs" "$bridge/owners" 2>/dev/null
if [ -f "$log" ] && [ "$(stat -f %z "$log" 2>/dev/null || echo 0)" -gt 2097152 ]; then mv -f "$log" "$log.old"; fi
say() { printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$log"; }

# front_watch <runtime dir>: for 60 s, every normal window of a process that runs from that runtime (the game, and first a
# launcher dialog of it, two processes) gets macOS asked to activate its process, at most 10 times and only until it was
# active once. Since macOS 14 an app that is not active may not take the front by itself, so the game could open behind
# TwoFly. The same step as Call of Duty 2.app's launcher (cod2-online, measured on macOS 27 with Mach9: active 0.2 s after
# its window shows); here the game's processes are found by their program's place, not by the window owner's name.
front_watch() {
    /usr/bin/osascript -l JavaScript - "$1" >>"$log" 2>&1 <<'EOF'
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');
function run(argv) {
    var root = argv[0].replace(/\/+$/, '') + '/', until = Date.now() + 60000, asked = {}, seen = 0;
    $.NSApplication.sharedApplication.setActivationPolicy(1);  // an accessory, as the app's start window: no Dock icon
    while (Date.now() < until) {
        var list = ObjC.castRefToObject($.CGWindowListCopyWindowInfo(1 | 16, 0));
        for (var i = 0; i < list.count; i++) {
            var w = list.objectAtIndex(i);
            var layer = w.objectForKey('kCGWindowLayer'), pidn = w.objectForKey('kCGWindowOwnerPID');
            if (!pidn || pidn.isNil() || (layer && !layer.isNil() && layer.intValue !== 0)) continue;
            var pid = pidn.intValue;
            if (asked[pid] === 'done') continue;
            var a = $.NSRunningApplication.runningApplicationWithProcessIdentifier(pid);
            if (!a || a.isNil()) continue;
            var exe = a.executableURL.isNil() ? '' : a.executableURL.path.js;
            if (exe.indexOf(root) !== 0) continue;
            var n = asked[pid] || 0;
            if (n === 0) { seen++; console.log('gamesmac: front: game window of process ' + pid + ' (' + exe.substring(root.length) + ')'); }
            if (a.active || n >= 10) {
                console.log('gamesmac: front: process ' + pid + (a.active ? ' is active' : ' did not become active') + ' after ' + n + ' requests');
                asked[pid] = 'done';
                continue;
            }
            a.activateWithOptions(1);
            asked[pid] = n + 1;
        }
        $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(0.25));
    }
    return 'gamesmac: front: watched 60 s, ' + seen + ' game process(es) with a window';
}
EOF
}

# Runtimes TwoFly knows and where they may come from (as gamesmac.cpp): a new runtime needs a new TwoFly, a new tag of
# a known one only a new package.
runtime_source() {  # <name> -> URL prefix; "" = unknown
    case "$1" in
        mach9) printf '%s' 'https://github.com/athei/mach9/releases/download/' ;;
        test) [ "${TWOFLY_TESTMODE:-}" = 1 ] && printf '%s' 'file:///' ;;
    esac
}

# Variables a package may not set (as gamesmac.cpp).
env_allowed() {
    case "$1" in
        '' | [0-9]* | *[!A-Za-z0-9_]*) return 1 ;;
    esac
    local up
    up="$(printf '%s' "$1" | tr '[:lower:]' '[:upper:]')"
    case "$up" in
        WINEPREFIX | WINESERVER | WINELOADER | WINEDLLPATH | WINEARCH | WINEUSERNAME | PATH | HOME | USER | LOGNAME | SHELL | \
            TMPDIR | IFS | ENV | BASH_ENV | CDPATH | PS4 | SHELLOPTS | BASHOPTS | DYLD_* | LD_* | BASH_FUNC*) return 1 ;;
    esac
    return 0
}

# "27.2" >= "27": 0 (true) or 1.
version_at_least() {
    local have="$1" need="$2" a b i
    for i in 1 2 3; do
        a="$(printf '%s' "$have" | cut -d. -f"$i")"
        b="$(printf '%s' "$need" | cut -d. -f"$i")"
        a="${a:-0}"
        b="${b:-0}"
        case "$a$b" in *[!0-9]*) return 1 ;; esac
        [ "$a" -gt "$b" ] && return 0
        [ "$a" -lt "$b" ] && return 1
    done
    return 0
}

this_arch() { if [ "$(/usr/sbin/sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ]; then echo arm64; else echo x86_64; fi; }

# The CD key of a game (CoD2: "codkey" under Activision\Call of Duty 2, HKLM and the prelauncher's VirtualStore copy in HKCU) from
# the prefix of TwoFly.app up to 0.6.3, where the game ran before, into the runtime's prefix, when that has none: the player is not asked again. reg.exe imports it from a
# private .reg file in the prefix's C:\TwoFly that is deleted right after: never on a command line, in a log or on screen.
# Uses the caller's pfx, wine, wineserver and base (the same steps as Call of Duty 2.app of cod2-online).
key_into_prefix() {
    local from="$support/prefix" f n=0 c kind root inprefix="$pfx/drive_c/TwoFly/twofly-key.reg"
    local keyawk='
        /^\[/ { sec = $0; sub(/\][^]]*$/, "", sec); sub(/^\[/, "", sec); next }
        /^"codkey"="[A-Za-z0-9-]*"$/ { printf "[%s\\%s]\r\n%s\r\n\r\n", root, sec, $0 >> out; count++ }
        END { print count + 0 }'
    if grep -q '^"codkey"=' "$pfx/system.reg" "$pfx/user.reg" 2>/dev/null; then return 0; fi
    [ -f "$from/system.reg" ] || [ -f "$from/user.reg" ] || return 0
    rm -f "$inprefix"
    ( umask 077; printf 'REGEDIT4\r\n\r\n' >"$inprefix" )
    for kind in system user; do
        f="$from/$kind.reg"
        [ -f "$f" ] || continue
        root=HKEY_LOCAL_MACHINE
        [ "$kind" = user ] && root=HKEY_CURRENT_USER
        c="$(awk -v root="$root" -v out="$inprefix" "$keyawk" "$f" 2>/dev/null)"
        case "$c" in '' | *[!0-9]*) c=0 ;; esac
        n=$(( n + c ))
    done
    if [ "$n" -gt 0 ]; then
        /usr/bin/sed -i '' '/^\[HKEY_/ s/\\\\/\\/g' "$inprefix"
        env -i "${base[@]}" "$wine" reg import 'C:\TwoFly\twofly-key.reg' >/dev/null 2>&1
        [ -x "$wineserver" ] && env -i "${base[@]}" "$wineserver" -w >/dev/null 2>&1
        if grep -q '^"codkey"=' "$pfx/system.reg" "$pfx/user.reg" 2>/dev/null; then
            say "CD key: copied from the prefix of the older TwoFly.app ($n value(s))"
        else
            say "CD key: could not be copied from the prefix of the older TwoFly.app"
        fi
    fi
    rm -f "$inprefix"
}

# The macOS privacy area a folder is in, for the player: macOS asks once per program ("wine" wants to access files
# managed by "OneDrive") before that program may read there. Prints "OneDrive" (or another cloud folder in
# ~/Library/CloudStorage), "iCloud Drive", "the Downloads folder", ... or nothing.
privacy_place() {
    local d="$1" p
    case "$d" in
        "$HOME"/Library/CloudStorage/*)
            p="${d#"$HOME"/Library/CloudStorage/}"
            p="${p%%/*}"
            printf '%s' "${p%%-*}" ;;
        "$HOME/Library/Mobile Documents" | "$HOME/Library/Mobile Documents"/*) printf 'iCloud Drive' ;;
        "$HOME"/Downloads | "$HOME"/Downloads/*) printf 'the Downloads folder' ;;
        "$HOME"/Desktop | "$HOME"/Desktop/*) printf 'the Desktop folder' ;;
        "$HOME"/Documents | "$HOME"/Documents/*) printf 'the Documents folder' ;;
        /Volumes/*)
            p="${d#/Volumes/}"
            printf 'the disk %s' "${p%%/*}" ;;
    esac
}

# --- A runtime, once ------------------------------------------------------------------------------------------------
# get_runtime <name> <tag> <URL> <SHA-256> <size> <its wine>: <support>/runtimes/<name>-<tag>, for a game or for TwoFly.exe. Another
# start (or a game's own Mac app) may be getting the same one: the lock and the names are the same there. A download that was cut
# off goes on where it stopped. The caller has rt_step <waiting|downloading|unpacking> [percent] [bytes], called at least every
# 2 s. When it fails: rt_fail = offline, server, space, damaged or unpack, and rt_why for the log.
rt_lock=""
rt_curl=""
get_runtime() {
    local name="$1" tag="$2" url="$3" want="$4" size="$5" inner="$6" root="$support/runtimes" dir tmp part
    local holder waited=0 free need got code sha pct pid tries=0 begun=""
    dir="$root/$name-$tag"
    tmp="$root/.$name-$tag.download"
    part="$dir.partial"
    rt_fail=""
    rt_why=""
    rt_no() { rt_fail="$1"; rt_why="$2"; rm -rf "$rt_lock"; rt_lock=""; return 1; }
    here_kb() { df -Pk "$root" 2>/dev/null | awk 'NR == 2 { print $4 }'; }
    have() { stat -f %z "$tmp" 2>/dev/null || echo 0; }
    mkdir -p "$root"
    until mkdir "$root/.$name-$tag.lock" 2>/dev/null; do
        # left behind by a start that is gone (its number may belong to another program now), or older than an hour
        holder="$(cat "$root/.$name-$tag.lock/pid" 2>/dev/null)"
        if [ -n "$holder" ] && ! ps -p "$holder" -o command= 2>/dev/null | grep -qE 'gamesmac\.sh|/Contents/MacOS/|launcher'; then
            rm -rf "$root/.$name-$tag.lock"
            continue
        fi
        rt_step waiting
        waited=$((waited + 1))
        if [ "$waited" -gt 3600 ] || [ -n "$(find "$root/.$name-$tag.lock" -maxdepth 0 -mmin +60 2>/dev/null)" ]; then rm -rf "$root/.$name-$tag.lock"; fi
        sleep 1
    done
    rt_lock="$root/.$name-$tag.lock"
    printf '%s\n' "$$" >"$rt_lock/pid"
    if [ -x "$dir/$inner" ] && [ "$(cat "$dir/.twofly-runtime" 2>/dev/null)" = "$name $tag $want" ]; then
        rm -rf "$rt_lock"
        rt_lock=""
        return 0
    fi
    rm -rf "$part"
    got="$(have)"
    need=$(( size / 1024 * 17 - got / 1024 ))  # unpacked about 9x the archive, and the prefix that comes after it
    free="$(here_kb)"
    if [ -n "$free" ] && [ "$free" -lt "$need" ]; then rt_no space "free $free KB, need $need KB"; return 1; fi
    say "runtime $name $tag: downloading $url ($size bytes)$([ "$got" -gt 0 ] && echo ", going on at $got")"
    [ "$got" -gt 0 ] && begun=1
    while :; do
        code=0
        if [ "$got" -lt "$size" ]; then
            rt_step downloading $(( got * 100 / size )) "$got"
            /usr/bin/curl -fL -C - --connect-timeout 20 --speed-limit 1000 --speed-time 30 -sS -o "$tmp" "$url" >>"$log" 2>&1 &
            rt_curl=$!
            while kill -0 "$rt_curl" 2>/dev/null; do
                got="$(have)"
                pct=$(( got * 100 / size ))
                [ "$pct" -gt 99 ] && pct=99
                rt_step downloading "$pct" "$got"
                sleep 0.5
            done
            wait "$rt_curl"
            code=$?
            rt_curl=""
            got="$(have)"
        fi
        if [ "$got" = "$size" ]; then
            sha="$(shasum -a 256 "$tmp" | cut -d' ' -f1)"
            [ "$sha" = "$want" ] && break
        elif [ "$got" -lt "$size" ] && [ "$code" != 0 ] && [ "$code" != 33 ]; then
            # cut off: once more, and what came stays for the next start
            free="$(here_kb)"
            if [ "$code" = 23 ] || { [ -n "$free" ] && [ "$free" -lt 10240 ]; }; then rt_no space "curl exit $code, free $free KB"; return 1; fi
            tries=$((tries + 1))
            say "runtime $name $tag: curl exit $code at $got of $size bytes (try $tries)"
            [ "$tries" -lt 4 ] && { sleep 2; continue; }
            if [ "$code" = 22 ]; then rt_no server "curl exit 22"; else rt_no offline "curl exit $code, $got of $size bytes"; fi
            return 1
        else
            sha="$got bytes"
        fi
        # Not the file it should be. The first part may come from an earlier start: then once more from the beginning.
        rm -f "$tmp"
        got=0
        if [ -z "$begun" ]; then rt_no damaged "SHA-256 $sha, expected $want"; return 1; fi
        begun=""
        say "runtime $name $tag: SHA-256 $sha, expected $want: once more from the beginning"
    done
    say "runtime $name $tag: SHA-256 ok ($sha), unpacking"
    mkdir -p "$part"
    /usr/bin/tar -xf "$tmp" -C "$part" >>"$log" 2>&1 &
    pid=$!
    rt_curl=$pid
    while kill -0 "$pid" 2>/dev/null; do
        rt_step unpacking
        sleep 1
    done
    wait "$pid"
    code=$?
    rt_curl=""
    if [ "$code" != 0 ] || [ ! -x "$part/$inner" ]; then
        rm -rf "$part"
        free="$(here_kb)"
        if [ -n "$free" ] && [ $(( free * 1024 )) -lt $(( size * 10 )) ]; then rt_no space "tar exit $code, free $free KB"; return 1; fi
        rm -f "$tmp"
        rt_no unpack "tar exit $code, or no $inner"
        return 1
    fi
    rm -f "$tmp"
    printf '%s %s %s\n' "$name" "$tag" "$want" >"$part/.twofly-runtime"
    rm -rf "$dir"
    if ! mv "$part" "$dir"; then rt_no unpack "no $dir"; return 1; fi
    say "runtime $name $tag: ready in $dir"
    rm -rf "$rt_lock"
    rt_lock=""
}

# runtime <file> <name> <tag> <URL> <SHA-256> <size> <its wine>: for TwoFly.sh. Stopped (the window was closed, or TwoFly.sh is gone):
# the download stays as far as it came.
runtime() {
    local file="$1" parent="$PPID"
    shift
    rt_step() {
        local detail="" pct=-1
        case "$1" in
            waiting) detail="Waiting for another start that is downloading it." ;;
            downloading) pct="$2"; detail="Downloading: $(( $3 / 1000000 )) of $(( size / 1000000 )) MB" ;;
            unpacking) detail="Unpacking" ;;
        esac
        printf 'text=Setting up TwoFly (only the first time)\nprogress=%s\ndetail=%s\n' "$pct" "$detail" >"$file.rt" && mv -f "$file.rt" "$file"
        kill -0 "$parent" 2>/dev/null || kill -TERM "$$"
    }
    trap 'say "runtime: stopped"; [ -n "$rt_curl" ] && kill "$rt_curl" 2>/dev/null; [ -n "$rt_lock" ] && rm -rf "$rt_lock"; rm -f "$file.rt"; exit 15' TERM INT HUP
    get_runtime "$@" && return 0
    say "runtime: failed ($rt_fail): $rt_why"
    case "$rt_fail" in offline) return 10 ;; server) return 11 ;; space) return 12 ;; damaged) return 13 ;; esac
    return 14
}

# --- One request ---------------------------------------------------------------------------------------------------
handle() {
    local id="$1"
    case "$id" in '' | *[!A-Za-z0-9._-]*) say "request with an unusable id ignored"; return 1 ;; esac
    local file="$bridge/requests/$id.taken"
    local status_file="$bridge/runs/$id.status"
    local package="" title="" what="" game="" rt_name="" rt_tag="" rt_url="" rt_sha="" rt_size="" rt_min="" rt_arch="" rt_wine=""
    local args=() envs=() bad="" line key value gpid=""
    # status <state> <text> <message> [progress] [code]: one value per line, replaced in one step
    status() {
        local tmp="$status_file.tmp"
        {
            printf 'state=%s\n' "$1"
            printf 'text=%s\n' "$(printf '%s' "$2" | tr -d '\r\n')"
            printf 'message=%s\n' "$(printf '%s' "$3" | tr -d '\r\n')"
            printf 'progress=%s\n' "${4:--1}"
            printf 'code=%s\n' "${5:-0}"
            printf 'updated=%s\n' "$(date +%s)"
            printf 'game=%s\n' "$game"
            printf 'title=%s\n' "$title"
            printf 'what=%s\n' "$what"
            printf 'pid=%s\n' "$gpid"
        } >"$tmp" && mv -f "$tmp" "$status_file"
    }
    fail() {  # fail <message for the player> <for the log>
        say "run $id ($package): failed: ${2:-$1}"
        status failed "" "$1"
        rm -f "$file"
        return 1
    }
    # beat <state> <text> <command...>: a long step (unpacking, wineboot) in the background, the status kept fresh meanwhile
    # (TwoFly gives up on a run whose status is older than 20 s)
    beat() {
        local st="$1" tx="$2" p
        shift 2
        "$@" >>"$log" 2>&1 &
        p=$!
        while kill -0 "$p" 2>/dev/null; do
            status "$st" "$tx" ""
            sleep 2
        done
        wait "$p"
    }
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line%$'\r'}"
        key="${line%%=*}"
        value="${line#*=}"
        [ "$key" = "$line" ] && continue
        case "$key" in
            version) [ "$value" = 1 ] || bad="request version $value" ;;
            package) package="$value" ;;
            title) title="$value" ;;
            what) what="$value" ;;
            game) game="$value" ;;
            arg) args+=("$value") ;;
            env) envs+=("$value") ;;
            runtime.name) rt_name="$value" ;;
            runtime.tag) rt_tag="$value" ;;
            runtime.url) rt_url="$value" ;;
            runtime.sha256) rt_sha="$(printf '%s' "$value" | tr '[:upper:]' '[:lower:]')" ;;
            runtime.size) rt_size="$value" ;;
            runtime.min_macos) rt_min="$value" ;;
            runtime.arch) rt_arch="$value" ;;
            runtime.wine) rt_wine="$value" ;;
        esac
    done <"$file"
    status preparing "Getting ready" ""
    say "run $id: $what $title ($package): game $game, runtime $rt_name $rt_tag, ${#args[@]} argument(s), ${#envs[@]} variable(s)"

    # The request comes from a Windows program: check it as gamesmac.cpp checks the manifest.
    [ -z "$bad" ] || { fail "TwoFly sent a request this helper does not know. Update TwoFly." "$bad"; return 1; }
    local prefix_ok
    prefix_ok="$(runtime_source "$rt_name")"
    [ -n "$prefix_ok" ] || { fail "This TwoFly.app does not know the runtime \"$rt_name\". Update TwoFly." "unknown runtime $rt_name"; return 1; }
    case "$rt_url" in "$prefix_ok"*) ;; *) fail "The runtime of this game comes from a place TwoFly does not trust." "url $rt_url"; return 1 ;; esac
    case "$rt_url" in *[[:space:]]*) fail "The runtime address is not usable." "url $rt_url"; return 1 ;; esac
    case "$rt_tag" in '' | *[!A-Za-z0-9._-]*) fail "The runtime tag is not usable." "tag $rt_tag"; return 1 ;; esac
    case "$rt_sha" in *[!0-9a-f]* | '') fail "The runtime checksum is not usable." "sha $rt_sha"; return 1 ;; esac
    [ "${#rt_sha}" = 64 ] || { fail "The runtime checksum is not usable." "sha $rt_sha"; return 1; }
    case "$rt_size" in '' | *[!0-9]*) fail "The runtime size is not usable." "size $rt_size"; return 1 ;; esac
    case "/$rt_wine/" in '//' | *'/../'* | '///'*) fail "The runtime's wine path is not usable." "wine $rt_wine"; return 1 ;; esac
    case "$rt_wine" in /* | *[!A-Za-z0-9._/-]*) fail "The runtime's wine path is not usable." "wine $rt_wine"; return 1 ;; esac

    # The game: Games\<folder>\...\<name>.exe inside the games folder of this TwoFly.app.
    local rel="${game//\\//}" sub
    case "$rel" in Games/*) sub="${rel#Games/}" ;; *) fail "The game is not in TwoFly's games folder." "game $game"; return 1 ;; esac
    case "/$sub/" in *'/../'* | *'/./'* | *'//'*) fail "The game is not in TwoFly's games folder." "game $game"; return 1 ;; esac
    case "$sub" in *.[eE][xX][eE]) ;; *) fail "The game is not an .exe." "game $game"; return 1 ;; esac
    [ -n "$games" ] && [ -d "$games" ] || { fail "TwoFly's games folder is not there." "games folder '$games'"; return 1; }
    local exe_unix="$games/$sub"
    [ -f "$exe_unix" ] || { fail "The game was not found: $rel" "no $exe_unix"; return 1; }
    local e name
    for e in ${envs[@]+"${envs[@]}"}; do
        name="${e%%=*}"
        env_allowed "$name" || { fail "The game's settings set $name, which TwoFly does not allow." "env $name"; return 1; }
    done

    # This Mac.
    local os arch
    os="$(sw_vers -productVersion 2>/dev/null)"
    arch="$(this_arch)"
    if [ "$rt_arch" != "$arch" ]; then
        fail "This runtime needs a Mac with $([ "$rt_arch" = arm64 ] && echo 'Apple Silicon' || echo "$rt_arch")." "arch $arch, runtime $rt_arch"
        return 1
    fi
    version_at_least "$os" "$rt_min" || { fail "This needs macOS $rt_min or newer; this Mac has macOS $os." "macOS $os < $rt_min"; return 1; }
    rm -f "$file"

    # --- The runtime, once -----------------------------------------------------------------------------------------
    local wine="$support/runtimes/$rt_name-$rt_tag/$rt_wine"
    rt_step() {  # what get_runtime is doing
        case "$1" in
            waiting) status downloading "Waiting for the runtime download" "" ;;
            downloading) status downloading "Getting the Apple Silicon runtime (once): $2%" "" "$2" ;;
            unpacking) status unpacking "Unpacking the Apple Silicon runtime (once)" "" ;;
        esac
    }
    if ! get_runtime "$rt_name" "$rt_tag" "$rt_url" "$rt_sha" "$rt_size" "$rt_wine"; then
        case "$rt_fail" in
            space) fail "Not enough free disk space for the Apple Silicon runtime (about 2 GB needed)." "$rt_why" ;;
            damaged) fail "The downloaded runtime did not match its checksum. Press PLAY again to download it again." "$rt_why" ;;
            unpack) fail "The Apple Silicon runtime could not be unpacked (see ~/Library/Logs/TwoFly/gamesmac.log)." "$rt_why" ;;
            *) fail "The Apple Silicon runtime could not be downloaded. Check the internet connection and press PLAY again." "$rt_why" ;;
        esac
        return 1
    fi

    # --- Its own prefix, once ----------------------------------------------------------------------------------------
    local pfx="$support/prefix-$rt_name"
    local wineserver
    wineserver="$(dirname "$wine")/wineserver"
    # The game's environment: the Mac's basics, the prefix, then the package's variables and TwoFly's (they win).
    local base=(HOME="$HOME" USER="${USER:-$(id -un)}" LOGNAME="${LOGNAME:-$(id -un)}" PATH=/usr/bin:/bin:/usr/sbin:/sbin
                TMPDIR="${TMPDIR:-/tmp/}" LANG="${LANG:-en_US.UTF-8}" WINEPREFIX="$pfx" WINEDEBUG=fixme-all)
    [ -n "${__CF_USER_TEXT_ENCODING:-}" ] && base+=(__CF_USER_TEXT_ENCODING="$__CF_USER_TEXT_ENCODING")
    if [ ! -f "$pfx/.twofly-ready" ]; then
        say "run $id: creating the prefix $pfx"
        local t0
        t0=$(date +%s)
        mkdir -p "$pfx"
        beat setup "Setting up the Apple Silicon runtime (once)" env -i "${base[@]}" "$wine" wineboot --init
        [ -x "$wineserver" ] && beat setup "Setting up the Apple Silicon runtime (once)" env -i "${base[@]}" "$wineserver" -w
        if [ ! -f "$pfx/system.reg" ]; then
            fail "Windows could not be set up for the Apple Silicon runtime (see ~/Library/Logs/TwoFly/gamesmac.log)." "wineboot made no system.reg"
            return 1
        fi
        touch "$pfx/.twofly-ready"
        say "run $id: prefix ready in $(( $(date +%s) - t0 )) s"
    fi
    # C:\TwoFly\Games -> the games folder (a real folder that is already there is left alone)
    mkdir -p "$pfx/drive_c/TwoFly"
    if [ -L "$pfx/drive_c/TwoFly/Games" ] || [ ! -e "$pfx/drive_c/TwoFly/Games" ]; then
        ln -sfn "$games" "$pfx/drive_c/TwoFly/Games"
    fi
    key_into_prefix

    # --- The game ----------------------------------------------------------------------------------------------------
    local game_log="$logs/gamesmac-$package.log"
    [ -f "$game_log" ] && mv -f "$game_log" "$game_log.old"
    local win_exe="C:\\TwoFly\\$game"
    local real_dir place hint=""
    real_dir="$(cd "$(dirname "$exe_unix")" 2>/dev/null && pwd -P)"
    place="$(privacy_place "${real_dir:-$(dirname "$exe_unix")}")"
    # The first start from such a place: macOS asks the player once whether this Wine may read there. TwoFly's bar says
    # what to choose while that question may be on screen.
    [ -n "$place" ] && [ ! -f "$pfx/.twofly-read-ok" ] && hint="If macOS asks about $place, choose Allow"
    status starting "${hint:-Starting}" ""
    say "run $id: starting $win_exe ${args[*]:-} (output in $game_log; the game is in ${real_dir:-?}${place:+, $place})"
    local t_start
    t_start=$(date +%s)
    (
        cd "$(dirname "$exe_unix")" || exit 1
        exec env -i "${base[@]}" ${envs[@]+"${envs[@]}"} "$wine" "$win_exe" ${args[@]+"${args[@]}"}
    ) >>"$game_log" 2>&1 &
    gpid=$!
    # The game is another process than TwoFly, and since macOS 14 an app that is not active may not take the front: its
    # window could open behind TwoFly. Ask macOS to activate it (not in test mode: off screen, no focus taken).
    [ "${TWOFLY_TESTMODE:-}" = 1 ] || front_watch "$rt_dir" &
    if [ -n "$hint" ]; then
        local i
        for i in 1 2 3 4; do
            sleep 2
            kill -0 "$gpid" 2>/dev/null || break
            status starting "$hint" ""
        done
    fi
    kill -0 "$gpid" 2>/dev/null && status running "" ""
    while kill -0 "$gpid" 2>/dev/null; do
        sleep 3
        kill -0 "$gpid" 2>/dev/null && status running "" ""
    done
    wait "$gpid"
    local code=$?
    local secs=$(( $(date +%s) - t_start ))
    say "run $id: $win_exe ended with $code after $secs s; waiting for the rest of its Wine session"
    # A stub may have handed over to the real game: the session ends with the last Windows program in this prefix.
    if [ -x "$wineserver" ]; then
        env -i "${base[@]}" "$wineserver" -w >/dev/null 2>&1 &
        local wpid=$!
        while kill -0 "$wpid" 2>/dev/null; do
            status running "" ""
            sleep 3
        done
        wait "$wpid"
    fi
    secs=$(( $(date +%s) - t_start ))
    if [ "$code" != 0 ] && [ "$secs" -lt 10 ]; then
        # Wine could not open the game. Mach9 then says "Application could not be started ... ShellExecuteEx failed: File
        # not found" (test e on an M4); plain Wine says c0000022 (STATUS_ACCESS_DENIED, from EPERM or EACCES). This
        # helper reads as TwoFly: if TwoFly may read the game and Wine may not, macOS refused this Wine (the player chose
        # Don't Allow when macOS asked); if TwoFly may not either, it is the folder's permissions.
        local msg="" why=""
        if grep -qiE 'c0000022|access denied|operation not permitted|permission denied|ShellExecuteEx failed|could not be started' "$game_log" 2>/dev/null; then
            if [ ! -r "$exe_unix" ]; then
                why="access denied"
                msg="Wine may not read the game (access denied): ${real_dir:-$(dirname "$exe_unix")}. Check that folder's permissions, then press PLAY again."
            elif [ -n "$place" ]; then
                why="macOS did not allow it for $place"
                msg="macOS does not let \"wine\" read the game in $place. Allow \"wine\" for $place in System Settings > Privacy & Security > Files & Folders, then press PLAY again."
            fi
        fi
        if [ -n "$msg" ]; then
            say "run $id: failed: Wine may not read the game ($why, exit code $code)"
            status failed "" "$msg" -1 "$code"
            return 1
        fi
        say "run $id: failed: the game stopped right after the start (exit code $code)"
        status failed "" "The game stopped right after the start (exit code $code). See ~/Library/Logs/TwoFly/gamesmac-$package.log" -1 "$code"
        return 1
    fi
    : >"$pfx/.twofly-read-ok"  # it got going: this Wine may read the game's folder (no more hint about macOS asking)
    say "run $id: exited with $code after $secs s"
    status exited "" "" -1 "$code"
    return 0
}

# --- The Mac app that goes with a game ---------------------------------------------------------------------------------
# One line per game: id in the app's manifest|repo|asset of its latest release|the game's exe in the games folder
mac_apps=(
    'call-of-duty-2|patatties/cod2-online|CoD2Online-mac-app.zip|CoD2 Online/CoD2Online.exe'
    'call-of-duty-4|patatties/call-of-duty-4-online|CoD4Online-mac-app.zip|CoD4 MW Online/CoD4 MW 1.7.exe'
)

# mac_app <line>: the game is there. When no package of it is in GamesMac and this Mac can use its app, the app comes from the
# game's latest release: checked in a folder of the helper, then moved into GamesMac in one step (TwoFly.exe sees that
# folder change). Anything wrong: nothing is placed and the game keeps the Windows route until the next start.
mac_app() {
    local id repo asset exe from sha names app m launcher arch min
    IFS='|' read -r id repo asset exe <<<"$1"
    local dir tmp="$bridge/app-$id"
    dir="$(dirname "$games")/GamesMac"
    from="https://github.com/$repo/releases/latest/download"  # a redirect, not GitHub's API (60 requests per hour)
    if [ "${TWOFLY_TESTMODE:-}" = 1 ]; then
        from="${TWOFLY_TEST_GAMESMAC_URL:-}"
        case "$from" in '') return 0 ;; /*) from="file://$from" ;; esac
    fi
    # A package of this game, whatever its name, stays as it is: it updates itself.
    grep -qs "\"id\"[[:space:]]*:[[:space:]]*\"$id\"" "$dir"/*/Contents/Resources/twofly.json "$dir"/*/twofly.json && return 0
    no() {
        say "mac app $id: not placed: $1. The game keeps the Windows route; next try at the next start"
        rm -rf "$tmp" "$dir/.$id.new"
        return 1
    }
    value() { plutil -extract "$2" raw -o - "$1" 2>/dev/null; }  # reads JSON too
    say "mac app $id: $exe is there without its Mac app, getting $from/$asset"
    rm -rf "$tmp" "$dir/.$id.new"
    mkdir -p "$tmp/x"
    curl -fsSL --fail-early --retry 2 --connect-timeout 20 --max-time 120 \
        -o "$tmp/checksums.txt" "$from/checksums.txt" -o "$tmp/app.zip" "$from/$asset" >>"$log" 2>&1 ||
        { no "the download failed"; return 1; }
    sha="$(shasum -a 256 "$tmp/app.zip" | cut -d' ' -f1)"
    tr -d '\r' <"$tmp/checksums.txt" | grep -qiE "^$sha [ *]?$asset\$" ||
        { no "$asset (SHA-256 $sha) is not in checksums.txt"; return 1; }
    # exactly one <name>.app, nothing outside it, only plain files and folders
    names="$(unzip -Z1 "$tmp/app.zip" 2>/dev/null)"
    app="$(printf '%s\n' "$names" | cut -d/ -f1 | sort -u)"
    case "$app" in
        .* | *[!A-Za-z0-9\ ._-]*) app="" ;;
        *.app) ;;
        *) app="" ;;
    esac
    if [ -z "$app" ] || printf '%s\n' "$names" | grep -qE '(^|/)\.\.(/|$)|\\' ||
        ! unzip -q "$tmp/app.zip" -d "$tmp/x" </dev/null >>"$log" 2>&1 || [ -n "$(find "$tmp/x" ! -type f ! -type d)" ]; then
        no "$asset is damaged or holds something else than one app"
        return 1
    fi
    m="$tmp/x/$app/Contents/Resources/twofly.json"
    launcher="$tmp/x/$app/Contents/MacOS/$(value "$tmp/x/$app/Contents/Info.plist" CFBundleExecutable)"
    if [ "$(value "$m" type)/$(value "$m" id)" != "mac/$id" ] || [ ! -f "$launcher" ] || ! chmod 755 "$launcher"; then
        no "$app is not the Mac app of $id"
        return 1
    fi
    arch="$(value "$m" runtime.arch)"
    min="$(value "$m" runtime.min_macos)"
    if [ "$arch" != "$(this_arch)" ] || [ -z "$min" ] || ! version_at_least "$(sw_vers -productVersion)" "$min"; then
        no "$app needs $arch and macOS $min, this Mac is $(this_arch) with macOS $(sw_vers -productVersion)"
        return 1
    fi
    [ ! -e "$dir/$app" ] || { no "there is another $app in $dir, which stays"; return 1; }
    { mkdir -p "$dir" && ditto "$tmp/x/$app" "$dir/.$id.new" && mv "$dir/.$id.new" "$dir/$app"; } >>"$log" 2>&1 ||
        { no "$dir cannot be written"; return 1; }
    rm -rf "$tmp"
    say "mac app $id: $app $(value "$dir/$app/Contents/Resources/twofly.json" version) is in $dir"
}

# --- The games location on SETTINGS: another file, next to this one ------------------------------------------------------
if [ -f "$(dirname "$0")/gameslocation.sh" ]; then
    . "$(dirname "$0")/gameslocation.sh"
else
    loc_begin() { :; }
    loc_tick() { :; }
    loc_between() { return 1; }
    loc_stop() { :; }
fi

# --- The loop TwoFly.sh starts ---------------------------------------------------------------------------------------
serve() {
    local owner="$1"
    : >"$bridge/owners/$owner"
    local other
    other="$(cat "$bridge/helper.pid" 2>/dev/null)"
    # another helper serves already (a pid of a helper that is gone may belong to another program by now)
    if [ -n "$other" ] && [ "$other" != "$$" ] && kill -0 "$other" 2>/dev/null &&
        { ! ps -p "$other" -o command= >/dev/null 2>&1 || ps -p "$other" -o command= 2>/dev/null | grep -q 'gamesmac.sh serve'; }; then
        say "helper $other already serves $bridge; it serves TwoFly.sh $owner too"
        return 0
    fi
    printf '%s\n' "$$" >"$bridge/helper.pid"
    say "helper started (pid $$) for TwoFly.sh $owner: games folder $games"
    # old status files (a week) go
    find "$bridge/runs" -name '*.status' -mtime +7 -delete 2>/dev/null
    local req id o pid alive_owner line asked="|" placing=""
    loc_begin
    while :; do
        for pid in $placing; do kill -0 "$pid" 2>/dev/null || placing="${placing/ $pid/}"; done
        loc_tick $placing
        date +%s >"$bridge/alive.tmp" && mv -f "$bridge/alive.tmp" "$bridge/alive"
        for req in "$bridge"/requests/*.req; do
            [ -f "$req" ] || continue
            id="$(basename "$req" .req)"
            mv -f "$req" "$bridge/requests/$id.taken" 2>/dev/null || continue
            /bin/bash "$0" handle "$id" </dev/null >/dev/null 2>&1 &
        done
        # a game that is there, or has just been downloaded (its exe comes last): its Mac app, one try per start
        # (a game that was deleted in TwoFly took its app along: downloaded again, it gets a new try)
        for line in "${mac_apps[@]}"; do
            loc_between && break  # the games are on their way: after that
            [ -f "$games/${line##*|}" ] || { asked="${asked/|${line%%|*}|/|}"; continue; }
            case "$asked" in *"|${line%%|*}|"*) continue ;; esac
            asked="$asked${line%%|*}|"
            /bin/bash "$0" app "$line" </dev/null >/dev/null 2>&1 &
            placing="$placing $!"
        done
        alive_owner=0
        for o in "$bridge"/owners/*; do
            [ -f "$o" ] || continue
            pid="$(basename "$o")"
            if kill -0 "$pid" 2>/dev/null; then alive_owner=1; else rm -f "$o"; fi
        done
        [ "$alive_owner" = 1 ] || loc_stop
        if [ "$alive_owner" = 0 ] && [ -z "$(jobs -rp)" ]; then
            rm -f "$bridge/helper.pid" "$bridge/alive"
            # one more look: a TwoFly.sh that came just now
            for o in "$bridge"/owners/*; do [ -f "$o" ] && kill -0 "$(basename "$o")" 2>/dev/null && alive_owner=1; done
            [ "$alive_owner" = 0 ] && break
            printf '%s\n' "$$" >"$bridge/helper.pid"
        fi
        sleep 1
    done
    say "helper stopped (no TwoFly and no game left)"
}

case "${1:-}" in
    serve) serve "${2:-$PPID}" ;;
    handle) handle "${2:-}" ;;
    app) mac_app "${2:-}" ;;
    runtime) shift; runtime "$@" ;;
    *) echo "usage: gamesmac.sh serve <owner pid> | handle <id> | app <line> | runtime <file> <name> <tag> <URL> <SHA-256> <size> <wine>" >&2; exit 2 ;;
esac
