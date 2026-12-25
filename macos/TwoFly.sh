#!/bin/bash
# TwoFly for macOS: TwoFly.app/Contents/MacOS/TwoFly.
#
# Runs the Windows TwoFly.exe on Mach9, a Wine for Apple Silicon (no Rosetta 2), in TwoFly's own Wine prefix. The app has no
# Wine inside: the first start gets it once, the same one as the games use:
#   ~/Library/Application Support/TwoFly/runtimes/mach9-<tag>    Mach9 as its makers released and signed it (gamesmac.sh gets
#                       it: size and SHA-256 checked, nothing in it is changed)
#   ~/Library/Application Support/TwoFly/prefix-twofly    the Wine prefix ("C:" is prefix-twofly/drive_c); the games have
#                       their own, prefix-mach9
#   C:\TwoFly\TwoFly.exe                             the exe; TwoFly updates it there itself
#   C:\TwoFly\Games  ->  games folder of TwoFly.exe             your Windows game folders (a symlink, so Finder sees them)
#                       (the one picked on SETTINGS; else the shared OneDrive\games\Games folder when this Mac has it,
#                        else ~/Games/TwoFly: no second games folder next to the Windows one)
#   ~/Library/Application Support/TwoFly/games-location   the folder picked on SETTINGS (Resources/mac/gameslocation.sh)
#   ~/Documents/My Games/TwoFly                      TwoFly's settings, logs and cache (Wine maps Documents)
#   ~/Library/Logs/TwoFly/launcher.log               what this script and Wine said
#   ~/Library/Application Support/TwoFly/prereqs-twofly.state   what was in the prefix before TwoFly, and what TwoFly installed
#   C:\TwoFly\GamesMac  ->  GamesMac next to the games folder   Mac packages of Windows games (a symlink)
# TwoFly.app up to 0.6.3 brought an x86_64 Wine for Rosetta 2, with the prefix ~/Library/Application Support/TwoFly/prefix. That
# one is not used or deleted here (the MAC tab says how big it is); its games folder is taken over, and its links to the games
# follow when the player picks another folder on SETTINGS, so that the older app still finds them.
# The MAC tab in TwoFly.exe (TWOFLY_MAC=1) shows what is there; Resources/mac/macprereqs.sh does the work, through
# a watcher this script runs next to TwoFly.exe (requests and status in <support>/prereqs, see macos/README.md).
# GamesMac (macos/README.md): a package in GamesMac says on which Wine runtime a game in Games runs on this Mac. TwoFly.exe
# sends PLAY for it to Resources/mac/gamesmac.sh, a helper this script runs next to TwoFly.exe (requests and status in
# <support>/gamesmac): it runs the game in the prefix of the games. It also gets the Mac app of a game that has none in
# GamesMac yet.
# Arguments given to the app go to TwoFly.exe. Any TWOFLY_* variable whose value starts with "/" is turned into the
# matching Windows path (Z:\...), so the test switches from the README work with macOS paths too.
# TWOFLY_COD2_SETTINGS (dvar=value pairs) is exported for TwoFly.exe and everything it starts: the CoD2 Online launcher
# applies it to the game at every start, so a Mac gets borderless fullscreen and no frame cap without My Games settings.
#
# For tests: TWOFLY_MAC_SUPPORT, TWOFLY_MAC_GAMES and TWOFLY_MAC_LOGS replace the three folders above;
# TWOFLY_TESTMODE=1 also means: no dialogs, no progress window and no Finder window from this script. With it,
# TWOFLY_TEST_ARCH=x86_64 and TWOFLY_TEST_MACOS=26.4 stand in for a Mac that TwoFly does not support, and
# TWOFLY_TEST_RUNTIME="<tag> <URL> <SHA-256> <size>" for the runtime.
# Exit codes: 2 the app is not complete, 3 no runtime, 4 no Wine prefix, 5 no TwoFly.exe, 7 not an Apple Silicon Mac, 8 macOS
# is too old; 0 also when the player closed the progress window (the next start goes on).

set -u

# The Wine that TwoFly.exe runs on: a Mach9 release (https://github.com/athei/mach9). The one the games name in their own
# packages is shared when it is the same; when a game asks for a newer one that comes next to it, and TwoFly stays on this.
rt_name=mach9
rt_tag=v0.8.1
rt_url="https://github.com/athei/mach9/releases/download/$rt_tag/wine-$rt_tag-macos-arm64.tar.xz"
rt_sha=8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25
rt_size=114815804
rt_macos=27  # what it needs

given=(--env "HOME=$HOME")  # for a new start of this app (after an update): what this one was started with
while IFS= read -r name; do given+=(--env "$name=${!name}"); done < <(compgen -e | grep '^TWOFLY_')
contents="$(cd "$(dirname "$0")/.." && pwd)"
res="$contents/Resources"
support="${TWOFLY_MAC_SUPPORT:-$HOME/Library/Application Support/TwoFly}"
logs="${TWOFLY_MAC_LOGS:-$HOME/Library/Logs/TwoFly}"
export TWOFLY_MAC_LOGS="$logs"                # debug logs sent from TwoFly.exe include launcher.log
bundle="$(cd "$contents/.." && pwd)"          # .../TwoFly.app
app_dir="$(dirname "$bundle")"                # the folder TwoFly.app is in
quiet=0
[ "${TWOFLY_TESTMODE:-}" = 1 ] && quiet=1

log="$logs/launcher.log"
say() { printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$log"; }

# A message box; in test mode only the log.
alert() {
    say "message: $1"
    progress_close
    [ "$quiet" = 1 ] && return 0
    /usr/bin/osascript - "$1" >/dev/null 2>&1 <<'EOF'
on run argv
    activate
    display dialog (item 1 of argv) with title "TwoFly" buttons {"OK"} default button "OK" with icon caution
end run
EOF
}

# The window of the first start: what is going on, a bar and one line below it. Closing it stops the start.
# progress <text> [percent, -1 = just busy] [line below]: shows it (once) and says this in it; in test mode only with TWOFLY_TEST_WINDOW=1
# macOS gives TwoFly's icon in the Dock and the front to the first program with a window that this script starts itself. That has
# to be TwoFly.exe, so the window is started by a subshell that ends at once.
window_file="$support/progress"
window_pid=""
progress() {
    [ "$quiet" = 1 ] && [ "${TWOFLY_TEST_WINDOW:-}" != 1 ] && return 0
    printf 'text=%s\nprogress=%s\ndetail=%s\n' "$1" "${2:--1}" "${3:-}" >"$window_file.tmp" && mv -f "$window_file.tmp" "$window_file"
    [ -n "$window_pid" ] && return 0
    rm -f "$window_file.closed" "$window_file.pid"
    (
        /usr/bin/osascript -l JavaScript - "$window_file" "$res/TwoFly.icns" >>"$log" 2>&1 <<'EOF' &
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');
ObjC.bindFunction('kill', ['int', ['int', 'int']]);
var file, win, label, detail, bar, busy = null, ticks = 0;
function status() {
    var o = {}, s = $.NSString.stringWithContentsOfFileEncodingError(file, $.NSUTF8StringEncoding, null);
    if (s && !s.isNil()) s.js.split('\n').forEach(function (l) { var i = l.indexOf('='); if (i > 0) o[l.slice(0, i)] = l.slice(i + 1); });
    return o;
}
function shows(pid) {  // does this process have a window on the screen?
    var list = ObjC.castRefToObject($.CGWindowListCopyWindowInfo(1 | 16, 0));
    for (var i = 0; i < list.count; i++) {
        var w = list.objectAtIndex(i), p = w.objectForKey('kCGWindowOwnerPID'), l = w.objectForKey('kCGWindowLayer');
        if (p && !p.isNil() && p.intValue === pid && l && !l.isNil() && l.intValue === 0) return true;
    }
    return false;
}
function tick() {
    var o = status();
    ticks++;
    if (!win.isVisible && !o.until && o.done !== '1') $.NSFileManager.defaultManager.createFileAtPathContentsAttributes(file + '.closed', $.NSData.data, null);
    if (o.done === '1' || !win.isVisible || (o.until && (shows(parseInt(o.until, 10)) || $.kill(parseInt(o.until, 10), 0) !== 0 || ticks > 120))) { $.NSApplication.sharedApplication.terminate(null); return; }
    if (o.until) return;
    ticks = 0;
    label.stringValue = o.text || '';
    detail.stringValue = o.detail || '';
    var p = parseInt(o.progress, 10);
    if (isNaN(p) || p < 0) {
        if (busy !== true) { bar.indeterminate = true; bar.startAnimation(null); busy = true; }
    } else {
        if (busy !== false) { bar.stopAnimation(null); bar.indeterminate = false; busy = false; }
        bar.doubleValue = p;
    }
}
ObjC.registerSubclass({ name: 'TwoFlyTicker', methods: { 'tick:': { types: ['void', ['id']], implementation: function (t) { try { tick(); } catch (e) {} } } } });
function run(argv) {
    file = argv[0];
    var app = $.NSApplication.sharedApplication;
    app.setActivationPolicy(1);  // no Dock icon of its own
    win = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer($.NSMakeRect(0, 0, 460, 112), 3, 2, false);
    win.title = 'TwoFly';
    win.releasedWhenClosed = false;
    var v = win.contentView, img = $.NSImage.alloc.initWithContentsOfFile(argv[1]);
    if (img && !img.isNil()) {
        var iv = $.NSImageView.alloc.initWithFrame($.NSMakeRect(20, 24, 64, 64));
        iv.image = img;
        v.addSubview(iv);
    }
    function text(y, size) {
        var t = $.NSTextField.labelWithString('');
        t.frame = $.NSMakeRect(100, y, 345, 20);
        t.font = $.NSFont.systemFontOfSize(size);
        v.addSubview(t);
        return t;
    }
    label = text(66, 13);
    detail = text(17, 11);
    detail.textColor = $.NSColor.secondaryLabelColor;
    bar = $.NSProgressIndicator.alloc.initWithFrame($.NSMakeRect(100, 44, 340, 16));
    bar.style = 0;
    bar.minValue = 0;
    bar.maxValue = 100;
    v.addSubview(bar);
    win.center;
    win.makeKeyAndOrderFront(null);
    win.orderFrontRegardless;
    app.activateIgnoringOtherApps(true);
    tick();
    $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(0.25, $.TwoFlyTicker.alloc.init, 'tick:', null, true);
    app.run;
}
EOF
        echo $! >"$window_file.pid"
    )
    window_pid="$(cat "$window_file.pid")"
    rm -f "$window_file.pid"
}
progress_close() {
    [ -n "$window_pid" ] || return 0
    printf 'done=1\n' >"$window_file.tmp" && mv -f "$window_file.tmp" "$window_file"
    for _ in 1 2 3 4 5 6 7 8; do kill -0 "$window_pid" 2>/dev/null || break; sleep 0.25; done
    kill "$window_pid" 2>/dev/null
    window_pid=""
    rm -f "$window_file" "$window_file.closed"
}
# step <pid> <command that stops it>: waits for a long step. When the player closes the window it is stopped, and TwoFly too.
step() {
    local pid="$1"
    shift
    while kill -0 "$pid" 2>/dev/null; do
        if [ -f "$window_file.closed" ]; then
            rm -f "$window_file.closed"
            say "the window was closed: stopped, the next start goes on"
            "$@" >>"$log" 2>&1
            wait "$pid" 2>/dev/null
            exit 0
        fi
        sleep 0.3
    done
    wait "$pid"
}
free_mb() { df -Pk "$support" 2>/dev/null | awk 'NR == 2 { print int($4 / 1024) }'; }
no_room="There is not enough free space on this Mac. TwoFly needs about 2 GB the first time. Make some room, then open TwoFly again."

# --- Apple Silicon and macOS 27 ---------------------------------------------------------------------------------------
# Before anything is made or downloaded. hw.optional.arm64 is 1 on every M chip, also when this script itself runs under
# Rosetta 2 (uname -m says x86_64 then); an Intel Mac does not have it. Opened with a double-click, a macOS older than
# LSMinimumSystemVersion in Info.plist gives its own message instead of this one.
mac_arch=x86_64
if [ "$(/usr/sbin/sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ] || [ "$(uname -m)" = arm64 ]; then mac_arch=arm64; fi
TWOFLY_MAC_OS="$(sw_vers -productVersion 2>/dev/null)"
if [ "$quiet" = 1 ]; then
    mac_arch="${TWOFLY_TEST_ARCH:-$mac_arch}"
    TWOFLY_MAC_OS="${TWOFLY_TEST_MACOS:-$TWOFLY_MAC_OS}"
    [ -n "${TWOFLY_TEST_RUNTIME:-}" ] && read -r rt_tag rt_url rt_sha rt_size <<<"$TWOFLY_TEST_RUNTIME"
fi
sorry=""
if [ "$mac_arch" != arm64 ]; then
    sorry="TwoFly needs a Mac with Apple Silicon (M1 or newer)."
    code=7
elif [ "${TWOFLY_MAC_OS%%.*}" -lt "$rt_macos" ] 2>/dev/null; then
    sorry="TwoFly needs macOS $rt_macos or newer; this Mac has macOS $TWOFLY_MAC_OS. You can update it in System Settings > General > Software Update. A TwoFly that already works on this Mac keeps working."
    code=8
fi
if [ -n "$sorry" ]; then
    [ "$quiet" = 1 ] && mkdir -p "$logs"
    alert "$sorry" 2>/dev/null  # no log folder yet: then only the message
    exit "$code"
fi

mkdir -p "$support" "$logs" || exit 1
# Keep the log small: start over when it passes 2 MB.
if [ -f "$log" ] && [ "$(stat -f %z "$log" 2>/dev/null || echo 0)" -gt 2097152 ]; then mv -f "$log" "$log.old"; fi
# Mach9 writes some 20 lines about itself for every program it starts: those of earlier starts go.
if grep -aq '^compatdb: ' "$log" 2>/dev/null; then
    grep -av '^compatdb: \|^msync: ' "$log" >"$log.tmp"
    cat "$log.tmp" >"$log"
    rm -f "$log.tmp"
fi
setup_lock=""
trap 'progress_close; [ -n "$setup_lock" ] && rm -rf "$setup_lock"' EXIT

wine_dir="$support/runtimes/$rt_name-$rt_tag/wine"
wine="$wine_dir/bin/wine"
wineserver="$wine_dir/bin/wineserver"
# The helper of the MAC tab. It gets the macOS paths (the TWOFLY_* conversion below is only for TwoFly.exe).
prereqs="$res/mac/macprereqs.sh"
prereq() {
    [ -f "$prereqs" ] || return 0
    TWOFLY_MAC_SUPPORT="$support" TWOFLY_MAC_LOGS="$logs" TWOFLY_MAC_WINE="$wine_dir" /bin/bash "$prereqs" "$@"
}

say "start: TwoFly.app $(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$contents/Info.plist" 2>/dev/null), macOS $TWOFLY_MAC_OS, $(uname -m)"
if [ ! -f "$res/mac/gamesmac.sh" ] || [ ! -f "$res/TwoFly.exe" ]; then
    alert "This copy of TwoFly.app is not complete. Download TwoFly.app.zip again."
    exit 2
fi

# Before anything changes: remember what is already there (the prefix, Steam in it). Once only.
prereq init || say "prereqs: init failed"

# --- The runtime, once ------------------------------------------------------------------------------------------------
if [ ! -x "$wine" ] || [ "$(cat "$support/runtimes/$rt_name-$rt_tag/.twofly-runtime" 2>/dev/null)" != "$rt_name $rt_tag $rt_sha" ]; then
    say "getting $rt_name $rt_tag (once)"
    progress "Setting up TwoFly (only the first time)" -1 ""
    /bin/bash "$res/mac/gamesmac.sh" runtime "$window_file" "$rt_name" "$rt_tag" "$rt_url" "$rt_sha" "$rt_size" wine/bin/wine >>"$log" 2>&1 &
    rt_pid=$!
    step "$rt_pid" kill "$rt_pid"
    code=$?
    if [ "$code" != 0 ]; then
        case "$code" in
            10) alert "TwoFly could not download what it needs. Check your internet connection, then open TwoFly again: it goes on where it stopped." ;;
            11) alert "The download that TwoFly needs is not available right now. Open TwoFly again later." ;;
            12) alert "$no_room" ;;
            13) alert "The download arrived damaged, so TwoFly does not use it. Open TwoFly again to download it again." ;;
            *) alert "TwoFly could not unpack its download. Open TwoFly again. If this happens again, look in $logs/gamesmac.log" ;;
        esac
        exit 3
    fi
fi
say "wine: $wine"

export WINEPREFIX="$support/prefix-twofly"
export WINEDEBUG="${WINEDEBUG:--all}"
# No Windows menu entries or file associations from Wine on the Mac.
export WINEDLLOVERRIDES="winemenubuilder.exe=d${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"

# A removal of the prefix asked on the MAC tab that did not happen (TwoFly did not close normally): do it now, after
# every Wine program in it has ended.
if [ "$(prereq get prefix.remove_pending)" = yes ]; then
    "$wineserver" -w >>"$log" 2>&1
    prereq finish-remove || say "prereqs: the prefix could not be removed"
fi

# --- First run: the Wine prefix -----------------------------------------------------------------------------------
# Also when a newer TwoFly.app brings another runtime: Wine then brings its own files in the prefix up to date.
ready="$WINEPREFIX/.twofly-ready"
first_run=0
if [ "$(cat "$ready" 2>/dev/null)" != "$rt_name $rt_tag" ]; then
    # one start at a time (a second one waits for the first)
    lock="$support/.prefix-twofly.lock"
    until mkdir "$lock" 2>/dev/null; do
        holder="$(cat "$lock/pid" 2>/dev/null)"
        if { [ -n "$holder" ] && ! kill -0 "$holder" 2>/dev/null; } || [ -n "$(find "$lock" -maxdepth 0 -mmin +10 2>/dev/null)" ]; then rm -rf "$lock"; fi
        sleep 0.5
    done
    setup_lock="$lock"
    printf '%s\n' "$$" >"$lock/pid"
fi
if [ -n "$setup_lock" ] && [ "$(cat "$ready" 2>/dev/null)" != "$rt_name $rt_tag" ]; then
    how=--update
    if [ ! -f "$ready" ]; then
        how=--init
        first_run=1
        # what an unfinished first start left: nothing of the player is in it yet
        [ -e "$WINEPREFIX/drive_c/TwoFly" ] || rm -rf "$WINEPREFIX"
    fi
    if [ "$(free_mb)" -lt $((rt_size / 130000)) ]; then  # about 880 MB: a new prefix is 770
        alert "$no_room"
        exit 4
    fi
    say "wineboot $how for $WINEPREFIX"
    progress "Setting up TwoFly (only the first time)" -1 "Almost there: this takes about half a minute."
    started=$(date +%s)
    ( "$wine" wineboot "$how"; "$wineserver" -w ) >>"$log" 2>&1 &
    step $! "$wineserver" -k
    if [ ! -f "$WINEPREFIX/system.reg" ]; then
        if [ "$(free_mb)" -lt 100 ]; then alert "$no_room"; else alert "TwoFly could not set up Wine. See $log"; fi
        exit 4
    fi
    printf '%s\n' "$rt_name $rt_tag" >"$ready"
    say "prefix ready in $(( $(date +%s) - started )) s"
fi
[ -n "$setup_lock" ] && rm -rf "$setup_lock"
setup_lock=""

# --- TwoFly.exe in a writable folder ------------------------------------------------------------------------------
# Copied from the app only when the app brings a different exe than last time (a new TwoFly.app). In between,
# TwoFly updates its own exe in C:\TwoFly like on Windows, so it is never put back to an older one.
dest="$WINEPREFIX/drive_c/TwoFly"
mkdir -p "$dest"
bundled_sha="$(cat "$res/TwoFly.exe.sha256" 2>/dev/null)"
if [ ! -f "$dest/TwoFly.exe" ] || [ "$(cat "$WINEPREFIX/.twofly-exe" 2>/dev/null)" != "$bundled_sha" ]; then
    if cp "$res/TwoFly.exe" "$dest/TwoFly.exe.copy" && mv -f "$dest/TwoFly.exe.copy" "$dest/TwoFly.exe"; then
        printf '%s\n' "$bundled_sha" >"$WINEPREFIX/.twofly-exe"
        say "installed TwoFly.exe from the app ($bundled_sha)"
    else
        alert "TwoFly could not copy TwoFly.exe to $dest"
        exit 5
    fi
fi
# The games folder of the TwoFly.app before this one (0.6.3 and older), as if it was the start before: where its link goes,
# or that folder itself when the games are really in there.
before="$support/prefix/drive_c/TwoFly/Games"
if [ -d "$before" ] && [ ! -e "$dest/Games" ] && [ ! -L "$dest/Games" ]; then
    [ -L "$before" ] && before="$(readlink "$before")"
    ln -s "$before" "$dest/Games"
    say "games folder of the older TwoFly.app: $before"
fi

# --- The games folder ---------------------------------------------------------------------------------------------
# Like TwoFly.exe on Windows: look for Games next to what you run, so next to TwoFly.app; if there is none, the shared
# Windows OneDrive games folder; only then ~/Games/TwoFly. The folder that the player picked on SETTINGS comes before all of
# these (gameslocation.sh); its disk may be away, and then nothing is made in its place. TWOFLY_MAC_GAMES sets the folder directly.
# An app that is opened straight from Downloads runs from a random read-only place (app translocation), another one at
# every start: nothing is next to it there, and no path in it is kept.
games_shared=""
games_where=""
games_picked=""
if [ -z "${TWOFLY_MAC_GAMES:-}" ] && [ -f "$res/mac/gameslocation.sh" ]; then
    games_picked="$(TWOFLY_MAC_SUPPORT="$support" TWOFLY_MAC_LOGS="$logs" /bin/bash "$res/mac/gameslocation.sh" start)"
fi
if [ -n "${TWOFLY_MAC_GAMES:-}" ]; then
    games="$TWOFLY_MAC_GAMES"
elif [ -n "$games_picked" ]; then
    games="$games_picked"
else
    if [ -d "$app_dir/Games" ] && [[ "$app_dir" != */AppTranslocation/* ]]; then
        games="$app_dir/Games"
        games_shared="$app_dir"
        games_where="next to TwoFly.app in $app_dir"
    fi
    if [ -z "$games_shared" ]; then
        for base in "$HOME"/OneDrive* "$HOME"/Library/CloudStorage/OneDrive* /Volumes/*; do
            if [ -d "$base/games/Games" ]; then
                games="$base/games/Games"
                games_shared="$base/games"
                games_where="the shared OneDrive/Windows games folder in $base/games"
                break
            fi
            # The contents of Windows' games folder synced as the top folder (TwoFly.exe and Games next to each other).
            if [ -f "$base/TwoFly.exe" ] && [ -d "$base/Games" ]; then
                games="$base/Games"
                games_shared="$base"
                games_where="the shared OneDrive/Windows games folder in $base"
                break
            fi
        done
    fi
    # OneDrive (or a share) synced to a custom place: let Spotlight find the TwoFly.exe of Windows and use its Games.
    # (No case inside $( ): macOS /bin/bash 3.2 ends the $( ) at the ")" of its pattern, and this script stopped here.)
    if [ -z "$games_shared" ] && command -v mdfind >/dev/null 2>&1; then
        while IFS= read -r exe; do
            dir="$(dirname "$exe")"
            case "$dir" in *"/Library/Application Support/TwoFly"*) continue ;; esac
            [ -d "$dir/Games" ] || continue
            games="$dir/Games"
            games_shared="$dir"
            games_where="the shared OneDrive/Windows games folder in $dir"
            break
        done < <(mdfind -name 'TwoFly.exe' 2>/dev/null)
    fi
    if [ -z "$games_shared" ]; then
        games="$HOME/Games/TwoFly"
        # The folder of the start before stays while it is there: a player who had Games next to an older TwoFly.
        before="$(readlink "$dest/Games" 2>/dev/null)"
        if [ -n "$before" ] && [ "$before" != "$games" ] && [ -d "$before" ]; then
            games="$before"
            games_shared="$(dirname "$before")"
            games_where="as at the start before"
        fi
    fi
fi
if [ -n "$games_picked" ]; then
    say "games folder: $games (picked on SETTINGS$([ -d "$games" ] || printf ', not there now'))"
elif [ -n "$games_shared" ]; then
    say "games folder: $games ($games_where)"
    mkdir -p "$games" || exit 6
else
    mkdir -p "$games"
    if [ ! -f "$games/Put your Windows game folders here.txt" ]; then
        cat >"$games/Put your Windows game folders here.txt" <<'EOF'
Put your Windows game folders in this folder, one folder per game, for example:

    Games/CoD4 MW Online/CoD4 MW Online.exe

TwoFly looks two folders deep, finds the exes and shows each game as a card on GAMES.
CHECK FOR UPDATES (or F5) looks again right away.
EOF
    fi
fi
# C:\TwoFly\Games is a symlink to the games folder. A real folder that is already there is left alone.
if [ -L "$dest/Games" ] || [ ! -e "$dest/Games" ]; then
    ln -sfn "$games" "$dest/Games"
fi
# GamesMac next to the games folder (OneDrive\games\GamesMac next to OneDrive\games\Games): C:\TwoFly\GamesMac, which
# TwoFly.exe scans next to C:\TwoFly\Games. The symlink is there before the folder: gamesmac.sh may make that later.
gamesmac_dir="$(dirname "$games")/GamesMac"
if [ -L "$dest/GamesMac" ] || [ ! -e "$dest/GamesMac" ]; then
    ln -sfn "$gamesmac_dir" "$dest/GamesMac"
fi
if [ -d "$gamesmac_dir" ]; then
    say "GamesMac: $gamesmac_dir"
    # A Mac app in GamesMac (cod2-online's Call of Duty 2.app) that came as cloud placeholders, or out of a zip that kept
    # no Unix modes, does not open on a double-click: read its few small files once (OneDrive downloads them) and make
    # its launcher executable again. In the background: TwoFly does not wait for it.
    for gm_app in "$gamesmac_dir"/*.app; do
        [ -d "$gm_app/Contents/MacOS" ] || continue
        (
            find "$gm_app" -type f -size -4096k -print0 2>/dev/null | xargs -0 cat >/dev/null 2>&1
            for gm_exe in "$gm_app"/Contents/MacOS/*; do
                if [ -f "$gm_exe" ] && [ ! -x "$gm_exe" ] && chmod a+x "$gm_exe" 2>/dev/null; then
                    say "GamesMac: the launcher of $(basename "$gm_app") is executable again"
                fi
            done
        ) &
    done
fi
if [ "$first_run" = 1 ] && [ "$quiet" = 0 ]; then
    /usr/bin/open "$games"
fi

# --- The MAC tab: status now, and the watcher for its requests while TwoFly runs ---------------------------------
export TWOFLY_MAC=1 TWOFLY_MAC_DIR="$support/prereqs"
# CoD2 Online on a Mac: borderless fullscreen (exclusive fullscreen switches the panel to 60 Hz), no frame-rate cap.
# TwoFly owns these, so they do not depend on the player's My Games; the resolution stays the player's choice.
export TWOFLY_COD2_SETTINGS="r_fullscreen=0 com_maxfps=0"
prereq status >/dev/null 2>&1 || say "prereqs: status failed"

# --- GamesMac: the helper that starts games in the prefix of the games ------------------------------------------------
# TwoFly.exe writes requests into <support>/gamesmac and reads the state of each start there; it only uses a package
# when this Mac fits its runtime (TWOFLY_MAC_ARCH, TWOFLY_MAC_OS) and the helper is alive. The helper gets a clean
# environment: nothing of TwoFly's own Wine session may reach the game's. The games have a prefix of their own because the
# helper waits until every program in it has ended, and TwoFly.exe stays open.
export TWOFLY_GAMESMAC_DIR="$support/gamesmac"
export TWOFLY_MAC_ARCH="$mac_arch"
export TWOFLY_MAC_OS
# A copy of it runs, not the one in the app: the helper stays as long as a game runs, and the app may have another path at
# the next start (see the games folder above). mv: a helper that still runs keeps its own file.
gamesmac="$TWOFLY_GAMESMAC_DIR/gamesmac.sh"
location="$TWOFLY_MAC_DIR/location"  # GAMES LOCATION on SETTINGS: the helper does that too, with gameslocation.sh next to it
if [ -f "$res/mac/gamesmac.sh" ] && mkdir -p "$TWOFLY_GAMESMAC_DIR/owners" &&
    cp "$res/mac/gameslocation.sh" "$gamesmac.new" && mv -f "$gamesmac.new" "$TWOFLY_GAMESMAC_DIR/gameslocation.sh" &&
    printf '%s\n' "$games" >"$gamesmac.new" && mv -f "$gamesmac.new" "$TWOFLY_GAMESMAC_DIR/games" &&
    rm -f "$location/status.txt" &&
    cp "$res/mac/gamesmac.sh" "$gamesmac.new" && mv -f "$gamesmac.new" "$gamesmac"; then
    helper_env=(HOME="$HOME" PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="${TMPDIR:-/tmp/}" LANG="${LANG:-en_US.UTF-8}"
                USER="${USER:-$(id -un)}" LOGNAME="${LOGNAME:-$(id -un)}" TWOFLY_MAC_SUPPORT="$support" TWOFLY_MAC_LOGS="$logs"
                TWOFLY_GAMESMAC_GAMES="$games" TWOFLY_TESTMODE="${TWOFLY_TESTMODE:-}"
                TWOFLY_TEST_GAMESMAC_URL="${TWOFLY_TEST_GAMESMAC_URL:-}")
    [ -n "${__CF_USER_TEXT_ENCODING:-}" ] && helper_env+=(__CF_USER_TEXT_ENCODING="$__CF_USER_TEXT_ENCODING")
    env -i "${helper_env[@]}" /bin/bash "$gamesmac" serve "$$" </dev/null >/dev/null 2>&1 &
    # TwoFly.exe looks at it at its start: give the helper a moment for its first sign of life
    for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do [ -f "$TWOFLY_GAMESMAC_DIR/alive" ] && [ -f "$location/status.txt" ] && break; sleep 0.2; done
    # Only when this helper can do it (an older one that still runs with a game cannot), and the player has the choice
    [ -f "$location/status.txt" ] && [ -z "${TWOFLY_MAC_GAMES:-}" ] && export TWOFLY_MAC_LOCATION=2
    say "gamesmac: helper for $TWOFLY_GAMESMAC_DIR (this Mac: $TWOFLY_MAC_ARCH, macOS $TWOFLY_MAC_OS)"
fi

# --- macOS paths in TWOFLY_* variables become Windows paths (for TwoFly.exe only) --------------------------------
winenv=()
while IFS= read -r name; do
    value="${!name}"
    case "$value" in
        /*) winenv+=("$name=Z:$(printf '%s' "$value" | tr '/' '\\')") ;;
    esac
done < <(compgen -e | grep '^TWOFLY_')

# After an update of itself TwoFly.exe makes this file and ends, and this script starts it again (see the end). One that TwoFly.exe
# starts itself would have no icon in the Dock and would stay behind other windows.
again="$support/prereqs/restart"
rm -f "$again"
winenv+=("TWOFLY_MAC_RESTART=Z:$(printf '%s' "$again" | tr '/' '\\')")

# --- Run ----------------------------------------------------------------------------------------------------------
args=()
for a in "$@"; do
    case "$a" in -psn_*) ;; *) args+=("$a") ;; esac  # Finder's process serial number on old macOS
done
say "run: C:\\TwoFly\\TwoFly.exe ${args[*]:-}"
cd "$dest" || exit 1
exe_now() { stat -f '%i %m %z' "$dest/TwoFly.exe" 2>/dev/null; }
exe_before="$(exe_now)"
env ${winenv[@]+"${winenv[@]}"} "$wine" 'C:\TwoFly\TwoFly.exe' ${args[@]+"${args[@]}"} >>"$log" 2>&1 &
twofly_pid=$!
# The window of the first start goes when TwoFly's own is there (after 30 s in any case).
if [ -n "$window_pid" ]; then
    printf 'until=%s\n' "$twofly_pid" >"$window_file.tmp" && mv -f "$window_file.tmp" "$window_file"
    window_pid=""
fi
# GamesMac: the helper also serves this TwoFly.exe (when this script is stopped, TwoFly.exe still needs it)
[ -d "$TWOFLY_GAMESMAC_DIR/owners" ] && : >"$TWOFLY_GAMESMAC_DIR/owners/$twofly_pid"
prereq watch "$$" >/dev/null 2>&1 &
watcher_pid=$!
wait "$twofly_pid"
code=$?
say "TwoFly.exe ended with $code"
# After an update by a TwoFly.exe that does not know $again, it has started itself again, as another process: this script and its two
# helpers stay for that one.
if [ ! -f "$again" ] && [ "$(exe_now)" != "$exe_before" ]; then
    say "TwoFly.exe was updated and started again"
    "$wineserver" -w >>"$log" 2>&1
fi
kill "$watcher_pid" 2>/dev/null  # (it takes its watcher.alive away itself, unless a new TwoFly is there already)
# REMOVE on the MAC tab: once TwoFly.exe is closed and every Wine program of this prefix has ended, the prefix goes.
if [ "$(prereq get prefix.remove_pending)" = yes ]; then
    say "removing the Windows environment as asked on the MAC tab"
    "$wineserver" -w >>"$log" 2>&1
    prereq finish-remove || say "prereqs: the prefix could not be removed"
fi
if [ -f "$again" ]; then
    rm -f "$again"
    say "TwoFly.exe was updated: starting it again"
    # Opened by Finder or the Dock (launchd is the parent): once more in the same way, for the icon and the front.
    given+=(--env TWOFLY_SELFUPDATED=1)
    [ ${#args[@]} -gt 0 ] && given+=(--args "${args[@]}")
    if [ "$PPID" = 1 ] && /usr/bin/open -n "$bundle" "${given[@]}" >>"$log" 2>&1; then exit 0; fi
    trap - EXIT
    TWOFLY_SELFUPDATED=1 exec /bin/bash "$0" ${args[@]+"${args[@]}"}
fi
exit "$code"
