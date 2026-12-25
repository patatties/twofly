#!/bin/bash
# TwoFly for macOS: TwoFly.app/Contents/MacOS/TwoFly.
#
# Runs the Windows TwoFly.exe with the Wine that ships inside this app, in TwoFly's own Wine prefix:
#   ~/Library/Application Support/TwoFly/prefix      the Wine prefix ("C:" is prefix/drive_c)
#   C:\TwoFly\TwoFly.exe                             the exe; TwoFly updates it there itself
#   C:\TwoFly\Games  ->  games folder of TwoFly.exe             your Windows game folders (a symlink, so Finder sees them)
#                       (the one picked on SETTINGS; else the shared OneDrive\games\Games folder when this Mac has it,
#                        else ~/Games/TwoFly: no second games folder next to the Windows one)
#   ~/Library/Application Support/TwoFly/games-location   the folder picked on SETTINGS (Resources/mac/gameslocation.sh)
#   ~/Documents/My Games/TwoFly                      TwoFly's settings, logs and cache (Wine maps Documents)
#   ~/Library/Logs/TwoFly/launcher.log               what this script and Wine said
#   C:\TwoFly\dxvk-cache                             shader cache of DXVK (never in the game folders)
#   ~/Library/Application Support/TwoFly/prereqs.state   what was on this Mac before TwoFly, and what TwoFly installed
#   C:\TwoFly\GamesMac  ->  GamesMac next to the games folder   Mac packages of Windows games (a symlink)
# The MAC tab in TwoFly.exe (TWOFLY_MAC=1) shows the prerequisites; Resources/mac/macprereqs.sh does the work, through
# a watcher this script runs next to TwoFly.exe (requests and status in <support>/prereqs, see macos/README.md).
# GamesMac (macos/README.md): a package in GamesMac says on which Wine runtime a game in Games runs on this Mac (CoD2 Online
# on Mach9: arm64 Wine, no Rosetta). TwoFly.exe sends PLAY for it to Resources/mac/gamesmac.sh, a helper this script runs
# next to TwoFly.exe (requests and status in <support>/gamesmac): it gets the runtime once into <support>/runtimes and runs
# the game in its own prefix, <support>/prefix-<runtime>. It also gets the Mac app of a game that has none in GamesMac yet.
# Arguments given to the app go to TwoFly.exe. Any TWOFLY_* variable whose value starts with "/" is turned into the
# matching Windows path (Z:\...), so the test switches from the README work with macOS paths too.
# TWOFLY_COD2_SETTINGS (dvar=value pairs) is exported for TwoFly.exe and everything it starts: the CoD2 Online launcher
# applies it to the game at every start, so a Mac gets borderless fullscreen and no frame cap without My Games settings.
#
# For tests: TWOFLY_MAC_SUPPORT, TWOFLY_MAC_GAMES and TWOFLY_MAC_LOGS replace the three folders above;
# TWOFLY_TESTMODE=1 also means: no dialogs and no Finder window from this script, and TWOFLY_TEST_ARCH=x86_64 then stands in
# for an Intel Mac (not supported: a message and exit code 7).

set -u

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
    [ "$quiet" = 1 ] && return 0
    /usr/bin/osascript - "$1" >/dev/null 2>&1 <<'EOF'
on run argv
    display dialog (item 1 of argv) with title "TwoFly" buttons {"OK"} default button "OK" with icon caution
end run
EOF
}

# --- Apple Silicon only -------------------------------------------------------------------------------------------
# Before anything is made or installed. hw.optional.arm64 is 1 on every M chip, also when this script itself runs under
# Rosetta 2 (uname -m says x86_64 then); an Intel Mac does not have it.
mac_arch=x86_64
if [ "$(/usr/sbin/sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ] || [ "$(uname -m)" = arm64 ]; then mac_arch=arm64; fi
[ "$quiet" = 1 ] && mac_arch="${TWOFLY_TEST_ARCH:-$mac_arch}"
if [ "$mac_arch" != arm64 ]; then
    [ "$quiet" = 1 ] && mkdir -p "$logs"
    alert "TwoFly needs a Mac with Apple Silicon (M1 or newer)." 2>/dev/null  # no log folder yet: then only the message
    exit 7
fi

mkdir -p "$support" "$logs" || exit 1
# Keep the log small: start over when it passes 2 MB.
if [ -f "$log" ] && [ "$(stat -f %z "$log" 2>/dev/null || echo 0)" -gt 2097152 ]; then mv -f "$log" "$log.old"; fi

# The prerequisites helper. It gets the macOS paths (the TWOFLY_* conversion below is only for TwoFly.exe).
prereqs="$res/mac/macprereqs.sh"
prereq() {
    [ -f "$prereqs" ] || return 0
    TWOFLY_MAC_SUPPORT="$support" TWOFLY_MAC_LOGS="$logs" TWOFLY_MAC_WINE="${wine_dir:-$res/wine}" /bin/bash "$prereqs" "$@"
}

say "start: TwoFly.app $(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$contents/Info.plist" 2>/dev/null), macOS $(sw_vers -productVersion 2>/dev/null), $(uname -m)"

# Before anything changes: remember what is already on this Mac (Rosetta 2, the prefix, Steam in it). Once only; an
# install from an older TwoFly (a prefix, no state yet) counts as already here, so UNDO never claims it.
prereq init || say "prereqs: init failed"

# --- Wine and Rosetta 2 -------------------------------------------------------------------------------------------
# Resources/wine is an x86_64 Wine: it runs through Rosetta 2. A native arm64 Wine in Resources/wine-arm64 would be
# preferred; this release does not ship one.
wine_dir="$res/wine"
if [ -x "$res/wine-arm64/bin/wine" ]; then
    wine_dir="$res/wine-arm64"
elif ! /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; then
    say "Rosetta 2 is not installed"
    if [ "$quiet" = 1 ]; then exit 3; fi
    answer="$(/usr/bin/osascript -e 'display dialog "TwoFly runs Windows programs with Wine, which needs Rosetta 2 on this Mac.\n\nInstall Rosetta 2 now? (Apple asks for your password.)" with title "TwoFly" buttons {"Cancel", "Install"} default button "Install" with icon caution' -e 'button returned of result' 2>/dev/null)"
    [ "$answer" = Install ] || exit 3
    # Through the helper, so prereqs.state remembers that TwoFly installed it (it is never undone: macOS manages it).
    prereq install rosetta >/dev/null 2>&1
    if ! /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; then
        alert "Rosetta 2 could not be installed. In Terminal: softwareupdate --install-rosetta"
        exit 3
    fi
fi
wine="$wine_dir/bin/wine"
wineserver="$wine_dir/bin/wineserver"
if [ ! -x "$wine" ]; then
    alert "This copy of TwoFly.app is incomplete (no Wine inside). Download TwoFly.app.zip again."
    exit 2
fi
say "wine: $wine"

export WINEPREFIX="$support/prefix"

# A removal of the prefix asked on the MAC tab that did not happen (TwoFly did not close normally): do it now, after
# every Wine program in it has ended.
if [ "$(prereq get prefix.remove_pending)" = yes ]; then
    "$wineserver" -w >>"$log" 2>&1
    prereq finish-remove || say "prereqs: the prefix could not be removed"
fi
export WINEDEBUG="${WINEDEBUG:--all}"
export MVK_CONFIG_LOG_LEVEL="${MVK_CONFIG_LOG_LEVEL:-0}"  # MoltenVK (Vulkan on Metal) lists all its extensions otherwise
# No Windows menu entries or file associations from Wine on the Mac.
own_overrides="${WINEDLLOVERRIDES:-}"
export WINEDLLOVERRIDES="winemenubuilder.exe=d${own_overrides:+;$own_overrides}"

# --- First run: the Wine prefix -----------------------------------------------------------------------------------
if [ ! -f "$WINEPREFIX/.twofly-ready" ]; then
    say "creating Wine prefix in $WINEPREFIX"
    note_pid=""
    if [ "$quiet" = 0 ]; then
        /usr/bin/osascript -e 'display dialog "Setting up TwoFly for the first time.\n\nThis takes about a minute. TwoFly opens by itself when it is ready." with title "TwoFly" buttons {"OK"} default button "OK" giving up after 600' >/dev/null 2>&1 &
        note_pid=$!
    fi
    started=$(date +%s)
    "$wine" wineboot --init >>"$log" 2>&1
    "$wineserver" -w >>"$log" 2>&1
    if [ ! -f "$WINEPREFIX/system.reg" ]; then
        [ -n "$note_pid" ] && kill "$note_pid" 2>/dev/null
        alert "TwoFly could not set up Wine. See $log"
        exit 4
    fi
    touch "$WINEPREFIX/.twofly-ready"
    say "prefix ready in $(( $(date +%s) - started )) s"
    first_run=1
else
    first_run=0
fi

# --- Direct3D 9 on Metal: DXVK and MoltenVK (Resources/dxvk) ------------------------------------------------------
# On by default, off after UNDO on the MAC tab or when the check on this Mac failed (macprereqs.sh). These variables
# go to TwoFly.exe and from there to every game it starts. "n,b": DXVK's d3d9.dll when it is in the prefix, else
# Wine's own, so INSTALL and UNDO work for the next game without restarting TwoFly. After a failed check games get none of
# this: a MoltenVK that hangs on this Mac would take Wine's own Direct3D down with it.
prereq ensure-dxvk >/dev/null 2>&1
[ -n "${note_pid:-}" ] && kill "$note_pid" 2>/dev/null
if [ -n "$(prereq get dxvk.failed_payload)" ]; then
    export TWOFLY_DXVK_OFF=1
    say "dxvk: off after a failed check; games get Wine's own Direct3D 9 and Vulkan"
elif [ -f "$res/dxvk/MoltenVK_icd.json" ] && [ "$(prereq get dxvk.existed_before)" != yes ]; then
    export WINEDLLOVERRIDES="winemenubuilder.exe=d;d3d9=n,b${own_overrides:+;$own_overrides}"
    # The MoltenVK that comes with DXVK: the one in Wine is older and refuses the memory of 32-bit programs.
    export VK_ICD_FILENAMES="$res/dxvk/MoltenVK_icd.json" VK_DRIVER_FILES="$res/dxvk/MoltenVK_icd.json"
    mkdir -p "$WINEPREFIX/drive_c/TwoFly/dxvk-cache"
    export DXVK_STATE_CACHE_PATH="${DXVK_STATE_CACHE_PATH:-C:\\TwoFly\\dxvk-cache}"
    export DXVK_LOG_PATH="${DXVK_LOG_PATH:-none}" DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-error}"
    say "dxvk: installed_by_us=$(prereq get dxvk.installed_by_us), overrides $WINEDLLOVERRIDES, Vulkan $VK_ICD_FILENAMES"
fi

# --- TwoFly.exe in a writable folder ------------------------------------------------------------------------------
# Copied from the app only when the app brings a different exe than last time (a new TwoFly.app). In between,
# TwoFly updates its own exe in C:\TwoFly like on Windows, so it is never put back to an older one.
dest="$WINEPREFIX/drive_c/TwoFly"
mkdir -p "$dest"
bundled_sha="$(cat "$res/TwoFly.exe.sha256" 2>/dev/null)"
if [ ! -f "$dest/TwoFly.exe" ] || [ "$(cat "$support/bundled-exe.sha256" 2>/dev/null)" != "$bundled_sha" ]; then
    if cp "$res/TwoFly.exe" "$dest/TwoFly.exe.copy" && mv -f "$dest/TwoFly.exe.copy" "$dest/TwoFly.exe"; then
        printf '%s\n' "$bundled_sha" >"$support/bundled-exe.sha256"
        say "installed TwoFly.exe from the app ($bundled_sha)"
    else
        alert "TwoFly could not copy TwoFly.exe to $dest"
        exit 5
    fi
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
        # The folder of the start before stays while it is there: a player who had Games next to the old TwoFly.dmg.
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

# --- GamesMac: the helper that starts games on their own runtime (TwoFly.exe cannot: it runs in this Rosetta Wine) --
# TwoFly.exe writes requests into <support>/gamesmac and reads the state of each start there; it only uses a package
# when this Mac fits its runtime (TWOFLY_MAC_ARCH, TWOFLY_MAC_OS) and the helper is alive. The helper gets a clean
# environment: nothing of this Wine (prefix, DXVK, MoltenVK) may reach the other runtime.
export TWOFLY_GAMESMAC_DIR="$support/gamesmac"
export TWOFLY_MAC_ARCH="$mac_arch"
TWOFLY_MAC_OS="$(sw_vers -productVersion 2>/dev/null)"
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

# --- Run ----------------------------------------------------------------------------------------------------------
args=()
for a in "$@"; do
    case "$a" in -psn_*) ;; *) args+=("$a") ;; esac  # Finder's process serial number on old macOS
done
say "run: C:\\TwoFly\\TwoFly.exe ${args[*]:-}"
cd "$dest" || exit 1
env ${winenv[@]+"${winenv[@]}"} "$wine" 'C:\TwoFly\TwoFly.exe' ${args[@]+"${args[@]}"} >>"$log" 2>&1 &
twofly_pid=$!
# GamesMac: the helper also serves this TwoFly.exe (when this script is stopped, TwoFly.exe still needs it)
[ -d "$TWOFLY_GAMESMAC_DIR/owners" ] && : >"$TWOFLY_GAMESMAC_DIR/owners/$twofly_pid"
watcher_pid=""
if [ -f "$prereqs" ]; then
    prereq watch "$twofly_pid" >/dev/null 2>&1 &
    watcher_pid=$!
fi
wait "$twofly_pid"
code=$?
say "TwoFly.exe ended with $code"
if [ -n "$watcher_pid" ]; then
    # The watcher stops by itself when TwoFly.exe has ended; give a running request a moment, then stop it.
    for _ in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$watcher_pid" 2>/dev/null || break; sleep 0.5; done
    kill "$watcher_pid" 2>/dev/null
fi
# REMOVE on the MAC tab: the prefix goes now that TwoFly.exe is closed, after the Wine programs in it (a game started
# from TwoFly) have ended.
if [ "$(prereq get prefix.remove_pending)" = yes ]; then
    say "removing the Windows environment as asked on the MAC tab; waiting for Wine programs in it to end"
    "$wineserver" -w >>"$log" 2>&1
    prereq finish-remove || say "prereqs: the prefix could not be removed"
fi
exit "$code"
