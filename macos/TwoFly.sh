#!/bin/bash
# TwoFly for macOS: TwoFly.app/Contents/MacOS/TwoFly.
#
# Runs the Windows TwoFly.exe with the Wine that ships inside this app, in TwoFly's own Wine prefix:
#   ~/Library/Application Support/TwoFly/prefix      the Wine prefix ("C:" is prefix/drive_c)
#   C:\TwoFly\TwoFly.exe                             the exe; TwoFly updates it there itself
#   C:\TwoFly\Games  ->  ~/Games/TwoFly              your Windows game folders (a symlink, so Finder sees them)
#   ~/Documents/My Games/TwoFly                      TwoFly's settings, logs and cache (Wine maps Documents)
#   ~/Library/Logs/TwoFly/launcher.log               what this script and Wine said
# Arguments given to the app go to TwoFly.exe. Any TWOFLY_* variable whose value starts with "/" is turned into the
# matching Windows path (Z:\...), so the test switches from the README work with macOS paths too.
#
# For tests: TWOFLY_MAC_SUPPORT, TWOFLY_MAC_GAMES and TWOFLY_MAC_LOGS replace the three folders above;
# TWOFLY_TESTMODE=1 also means: no dialogs and no Finder window from this script.

set -u

contents="$(cd "$(dirname "$0")/.." && pwd)"
res="$contents/Resources"
support="${TWOFLY_MAC_SUPPORT:-$HOME/Library/Application Support/TwoFly}"
games="${TWOFLY_MAC_GAMES:-$HOME/Games/TwoFly}"
logs="${TWOFLY_MAC_LOGS:-$HOME/Library/Logs/TwoFly}"
quiet=0
[ "${TWOFLY_TESTMODE:-}" = 1 ] && quiet=1

mkdir -p "$support" "$logs" || exit 1
log="$logs/launcher.log"
# Keep the log small: start over when it passes 2 MB.
if [ -f "$log" ] && [ "$(stat -f %z "$log" 2>/dev/null || echo 0)" -gt 2097152 ]; then mv -f "$log" "$log.old"; fi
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

say "start: TwoFly.app $(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$contents/Info.plist" 2>/dev/null), macOS $(sw_vers -productVersion 2>/dev/null), $(uname -m)"

# --- Wine for this CPU --------------------------------------------------------------------------------------------
# Resources/wine is the x86_64 Wine (Intel Macs natively, Apple Silicon through Rosetta 2). A native arm64 Wine in
# Resources/wine-arm64 would be preferred on Apple Silicon; this release does not ship one.
wine_dir="$res/wine"
apple_silicon=0
[ "$(/usr/sbin/sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ] && apple_silicon=1
if [ "$apple_silicon" = 1 ] && [ -x "$res/wine-arm64/bin/wine" ]; then
    wine_dir="$res/wine-arm64"
elif [ "$apple_silicon" = 1 ] && ! /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; then
    say "Rosetta 2 is not installed"
    if [ "$quiet" = 1 ]; then exit 3; fi
    answer="$(/usr/bin/osascript -e 'display dialog "TwoFly runs Windows programs with Wine, which needs Rosetta 2 on this Mac.\n\nInstall Rosetta 2 now? (Apple asks for your password.)" with title "TwoFly" buttons {"Cancel", "Install"} default button "Install" with icon caution' -e 'button returned of result' 2>/dev/null)"
    [ "$answer" = Install ] || exit 3
    /usr/bin/osascript -e 'do shell script "/usr/sbin/softwareupdate --install-rosetta --agree-to-license" with administrator privileges' >>"$log" 2>&1
    if ! /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; then
        alert "Rosetta 2 could not be installed. In Terminal: softwareupdate --install-rosetta"
        exit 3
    fi
fi
wine="$wine_dir/bin/wine"
wineserver="$wine_dir/bin/wineserver"
if [ ! -x "$wine" ]; then
    alert "This copy of TwoFly.app is incomplete (no Wine inside). Download TwoFly.dmg again."
    exit 2
fi
say "wine: $wine"

export WINEPREFIX="$support/prefix"
export WINEDEBUG="${WINEDEBUG:--all}"
export MVK_CONFIG_LOG_LEVEL="${MVK_CONFIG_LOG_LEVEL:-0}"  # MoltenVK (Vulkan on Metal) lists all its extensions otherwise
# No Windows menu entries or file associations from Wine on the Mac.
export WINEDLLOVERRIDES="winemenubuilder.exe=d${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"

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
    [ -n "$note_pid" ] && kill "$note_pid" 2>/dev/null
    if [ ! -f "$WINEPREFIX/system.reg" ]; then
        alert "TwoFly could not set up Wine. See $log"
        exit 4
    fi
    touch "$WINEPREFIX/.twofly-ready"
    say "prefix ready in $(( $(date +%s) - started )) s"
    first_run=1
else
    first_run=0
fi

# --- TwoFly.exe in a writable folder ------------------------------------------------------------------------------
# Copied from the app only when the app brings a different exe than last time (a new TwoFly.dmg). In between,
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
mkdir -p "$games"
if [ ! -f "$games/Put your Windows game folders here.txt" ]; then
    cat >"$games/Put your Windows game folders here.txt" <<'EOF'
Put your Windows game folders in this folder, one folder per game, for example:

    ~/Games/TwoFly/CoD4 MW Online/CoD4 MW Online.exe

TwoFly looks two folders deep, finds the exes and shows each game as a card on GAMES.
CHECK FOR UPDATES (or F5) looks again right away.
EOF
fi
# C:\TwoFly\Games is a symlink to the games folder. A real folder that is already there is left alone.
if [ -L "$dest/Games" ] || [ ! -e "$dest/Games" ]; then
    ln -sfn "$games" "$dest/Games"
fi
if [ "$first_run" = 1 ] && [ "$quiet" = 0 ]; then
    /usr/bin/open "$games"
fi

# --- macOS paths in TWOFLY_* variables become Windows paths ------------------------------------------------------
while IFS= read -r name; do
    value="${!name}"
    case "$value" in
        /*) export "$name=Z:$(printf '%s' "$value" | tr '/' '\\')" ;;
    esac
done < <(compgen -e | grep '^TWOFLY_')

# --- Run ----------------------------------------------------------------------------------------------------------
args=()
for a in "$@"; do
    case "$a" in -psn_*) ;; *) args+=("$a") ;; esac  # Finder's process serial number on old macOS
done
say "run: C:\\TwoFly\\TwoFly.exe ${args[*]:-}"
cd "$dest" || exit 1
"$wine" 'C:\TwoFly\TwoFly.exe' ${args[@]+"${args[@]}"} >>"$log" 2>&1
code=$?
say "TwoFly.exe ended with $code"
exit "$code"
