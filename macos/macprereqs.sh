#!/bin/bash
# TwoFly for macOS: the prerequisites on the MAC tab (TwoFly.app/Contents/Resources/mac/macprereqs.sh).
# Runs on the Mac side (not in Wine), with macOS's /bin/bash 3.2. TwoFly.exe never runs it itself: it writes a
# request file that the watcher (started by TwoFly.sh) picks up. Contract and test switches: macos/README.md.
#
#   macprereqs.sh init                remember what is already on this Mac, before TwoFly changes anything
#   macprereqs.sh status              write <support>/prereqs/status.txt and print it
#   macprereqs.sh install <item>      rosetta | steam | dxvk   (prefix: same as keep while a removal is pending)
#   macprereqs.sh undo <item>         steam, dxvk (only one TwoFly installed) | prefix (marks it for removal)
#   macprereqs.sh keep <item>         prefix: cancel a pending removal
#   macprereqs.sh watch <pid>         serve requests/ while <pid> runs (TwoFly.sh starts it)
#   macprereqs.sh finish-remove       remove the prefix if a removal is pending (TwoFly.sh, while TwoFly.exe is closed)
#   macprereqs.sh ensure-dxvk         put DXVK in the prefix unless it was undone (TwoFly.sh, before TwoFly.exe starts)
#   macprereqs.sh get <key>           one value from prereqs.state (for TwoFly.sh)
#   macprereqs.sh fetch-steam <dir>   download Valve's installer to <dir> and check its pinned SHA-256 (never runs it)
#
# Items: rosetta (Rosetta 2, Apple Silicon only), prefix (TwoFly's Wine prefix), steam (Windows Steam in that prefix),
# dxvk (Direct3D 9 through DXVK and MoltenVK, from TwoFly.app, in that prefix), bundled (what TwoFly.app brings: Wine and TwoFly.exe; information only).
#
# prereqs.state (key=value) remembers per item whether it was there before TwoFly (existed_before) and whether TwoFly
# installed it (installed_by_us). UNDO only ever removes what TwoFly installed itself.
#
# Exit codes: 0 done, 1 failed, 2 refused (not allowed / nothing TwoFly may do), 3 the download is not the pinned file.

set -u

# Valve's Windows Steam installer (the "Install Steam" button on store.steampowered.com/about links here). The
# SHA-256 is pinned: a different file is refused, so a changed installer needs a TwoFly update. It is Authenticode
# signed by Valve Corp.; Last-Modified 2024-05-20, 2380800 bytes.
STEAM_URL="https://cdn.akamai.steamstatic.com/client/installer/SteamSetup.exe"
STEAM_SHA256="7d3654531c32d941b8cae81c4137fc542172bfa9635f169cb392f245a0a12bcb"

self="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
here="$(dirname "$self")"
support="${TWOFLY_MAC_SUPPORT:-$HOME/Library/Application Support/TwoFly}"
logs="${TWOFLY_MAC_LOGS:-$HOME/Library/Logs/TwoFly}"
prefix="$support/prefix"
state="$support/prereqs.state"
dir="$support/prereqs"
reqdir="$dir/requests"
log="$logs/launcher.log"
wine_dir="${TWOFLY_MAC_WINE:-$here/../wine}"
items="rosetta,prefix,dxvk,steam,bundled"
# What build-dmg.sh put in the app: x32/d3d9.dll, x64/d3d9.dll, MoltenVK with its ICD file, d3d9test.exe, SHA256SUMS.
dxvk_dir="$here/../dxvk"

# Test switches, only with TWOFLY_PREREQ_TEST=1 (see macos/README.md).
t=0
[ "${TWOFLY_PREREQ_TEST:-}" = 1 ] && t=1
tv() { [ "$t" = 1 ] && eval "printf '%s' \"\${$1:-}\""; }  # value of a test switch, "" outside test mode
if [ "$t" = 1 ]; then
    [ -n "$(tv TWOFLY_PREREQ_STEAM_URL)" ] && STEAM_URL="$(tv TWOFLY_PREREQ_STEAM_URL)"
    [ -n "$(tv TWOFLY_PREREQ_DXVK_DIR)" ] && dxvk_dir="$(tv TWOFLY_PREREQ_DXVK_DIR)"
    [ -n "$(tv TWOFLY_PREREQ_STEAM_SHA256)" ] && STEAM_SHA256="$(tv TWOFLY_PREREQ_STEAM_SHA256)"
fi

mkdir -p "$logs" 2>/dev/null
say() { printf '%s prereqs: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$*" >>"$log" 2>/dev/null; }
info() { printf '%s\n' "$*"; say "$*"; }
result() { printf 'result: %s\n' "$*"; say "result: $*"; }
now() { date '+%Y-%m-%d %H:%M:%S'; }
# Runs a command with a time limit (macOS has no timeout(1)).
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }

# --- prereqs.state ------------------------------------------------------------------------------------------------
state_get() {
    [ -f "$state" ] || return 0
    awk -v k="$1" 'index($0, k "=") == 1 { v = substr($0, length(k) + 2); f = 1 } END { if (f) print v }' "$state"
}
# state_set key value [key value ...]: one atomic write (tmp file, then mv).
state_set() {
    local keys="" pairs="" tmp
    while [ $# -ge 2 ]; do
        keys="$keys $1"
        pairs="$pairs$1=$2"$'\n'
        shift 2
    done
    mkdir -p "$support" || return 1
    tmp="$state.tmp.$$"
    {
        if [ -f "$state" ]; then
            awk -v keys="$keys" 'BEGIN { n = split(keys, a, " "); for (i = 1; i <= n; i++) drop[a[i]] = 1 }
                { e = index($0, "="); if (e > 0 && (substr($0, 1, e - 1) in drop)) next; print }' "$state"
        fi
        printf '%s' "$pairs"
    } >"$tmp" && mv -f "$tmp" "$state"
}

# --- What is on this Mac ------------------------------------------------------------------------------------------
apple_silicon() {
    local a
    a="$(tv TWOFLY_PREREQ_FAKE_ARCH)"
    if [ -n "$a" ]; then [ "$a" = arm64 ]; return; fi
    [ "$(/usr/sbin/sysctl -n hw.optional.arm64 2>/dev/null)" = 1 ]
}
rosetta_present() {
    local f
    f="$(tv TWOFLY_PREREQ_FAKE_ROSETTA)"
    if [ -n "$f" ]; then [ -e "$f" ]; return; fi
    /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null || [ -e /Library/Apple/usr/share/rosetta/rosetta ]
}
prefix_ready() { [ -f "$prefix/.twofly-ready" ]; }
# The Steam folder in the prefix ("" = none).
steam_dir() {
    local d
    for d in "$prefix/drive_c/Program Files (x86)/Steam" "$prefix/drive_c/Program Files/Steam"; do
        [ -f "$d/steam.exe" ] && { printf '%s' "$d"; return 0; }
    done
    return 1
}
steam_present() { steam_dir >/dev/null; }
# The Windows path of a path inside drive_c.
winpath() { printf 'C:%s' "$(printf '%s' "${1#"$prefix/drive_c"}" | tr '/' '\\')"; }
# A Windows Steam of this prefix is running (its processes show their Windows path).
steam_running() { ps -axo command 2>/dev/null | grep -i -e 'Steam\\steam\.exe' -e 'steamwebhelper' | grep -v grep >/dev/null; }
sha() { shasum -a 256 "$1" 2>/dev/null | cut -d' ' -f1; }
# The two d3d9.dll of the prefix: 32-bit programs load the one in syswow64, 64-bit programs the one in system32.
dxvk_target() { case "$1" in x32) printf '%s' "$prefix/drive_c/windows/syswow64/d3d9.dll" ;; x64) printf '%s' "$prefix/drive_c/windows/system32/d3d9.dll" ;; esac; }
dxvk_builtin() { case "$1" in x32) printf '%s' "$wine_dir/lib/wine/i386-windows/d3d9.dll" ;; x64) printf '%s' "$wine_dir/lib/wine/x86_64-windows/d3d9.dll" ;; esac; }
# Wine marks its own DLLs in the DOS header.
wine_dll() { head -c 1024 "$1" 2>/dev/null | LC_ALL=C grep -a -q -e 'Wine builtin DLL' -e 'Wine placeholder DLL'; }
# Is the file the one TwoFly put there (by the recorded hash)?
dxvk_ours() { local h; h="$(state_get "dxvk.$1_sha256")"; [ -n "$h" ] && [ "$(sha "$(dxvk_target "$1")")" = "$h" ]; }
# A d3d9.dll that is neither Wine's nor TwoFly's.
dxvk_foreign() {
    local a f
    for a in x32 x64; do
        f="$(dxvk_target "$a")"
        [ -f "$f" ] && ! wine_dll "$f" && ! dxvk_ours "$a" && return 0
    done
    return 1
}
dxvk_on() { [ "$(state_get dxvk.installed_by_us)" = yes ] && dxvk_ours x32 && dxvk_ours x64; }
# Apple Silicon only: MoltenVK 1.4.2 hangs on the Intel Mac it was tried on. The switch is for testing that hang.
dxvk_not_here() { ! apple_silicon && [ "$(tv TWOFLY_PREREQ_DXVK_ON_INTEL)" != 1 ]; }
dxvk_payload() { [ -f "$dxvk_dir/SHA256SUMS" ] && [ -f "$dxvk_dir/x32/d3d9.dll" ] && [ -f "$dxvk_dir/x64/d3d9.dll" ]; }
prefix_size() {
    local k
    k="$(du -sk "$prefix" 2>/dev/null | cut -f1)"
    [ -n "$k" ] || return 0
    if [ "$k" -ge 1048576 ]; then awk -v k="$k" 'BEGIN { printf "%.1f GB", k / 1048576 }'
    else printf '%s MB' "$(( (k + 1023) / 1024 ))"; fi
}
yn() { if "$@"; then printf yes; else printf no; fi; }

# --- init: before TwoFly changes anything -------------------------------------------------------------------------
# Records per item whether it is already here. Idempotent: what is recorded stays. Without a state file but with a
# prefix (an older TwoFly.dmg), everything that is there counts as already here: TwoFly never claims it.
cmd_init() {
    local rec=() legacy=0
    if [ -z "$(state_get init_done)" ] && [ -d "$prefix" ]; then
        legacy=1
        say "init: no $state yet, but a prefix from an older TwoFly.dmg: what is there counts as already here"
    fi
    if [ -z "$(state_get rosetta.existed_before)" ]; then
        if apple_silicon; then rec+=(rosetta.existed_before "$(yn rosetta_present)")
        else rec+=(rosetta.existed_before no); fi
        rec+=(rosetta.installed_by_us no)
    fi
    if [ -z "$(state_get steam.existed_before)" ]; then
        rec+=(steam.existed_before "$(yn steam_present)" steam.installed_by_us no)
    fi
    if [ -z "$(state_get dxvk.existed_before)" ]; then
        rec+=(dxvk.existed_before "$(yn dxvk_foreign)" dxvk.installed_by_us no dxvk.declined no)
    fi
    if [ -z "$(state_get prefix.existed_before)" ]; then
        rec+=(prefix.existed_before "$(yn test -d "$prefix")" prefix.created_by_us yes prefix.remove_pending no)
    fi
    if [ -z "$(state_get init_done)" ]; then
        rec+=(state_version 1 init_done "$(now)")
        [ "$legacy" = 1 ] && rec+=(init_legacy_prefix yes)
    fi
    if [ ${#rec[@]} -gt 0 ]; then
        state_set "${rec[@]}" || { say "init: cannot write $state"; return 1; }
        say "init: recorded ${rec[*]}"
    fi
    return 0
}

# --- status.txt ---------------------------------------------------------------------------------------------------
out=""
kv() { out="$out$1=$2"$'\n'; }
# item <id> title detail status status_text existed_before installed_by_us can_install can_undo attention reason
#      [install_label] [undo_label] [undo_confirm]
item() {
    local p="$1."
    kv "${p}title" "$2"; kv "${p}detail" "$3"; kv "${p}status" "$4"; kv "${p}status_text" "$5"
    kv "${p}existed_before" "$6"; kv "${p}installed_by_us" "$7"; kv "${p}can_install" "$8"; kv "${p}can_undo" "$9"
    kv "${p}attention" "${10}"; kv "${p}reason" "${11}"
    kv "${p}install_label" "${12:-INSTALL}"; kv "${p}undo_label" "${13:-UNDO}"; kv "${p}undo_confirm" "${14:-}"
}
# The item a request is working on right now (set by the watcher): status "working" with this text.
working_item="${PREREQ_WORKING_ITEM:-}"
working_text="${PREREQ_WORKING_TEXT:-}"

status_rosetta() {
    local eb by title="Rosetta 2" detail="Apple's translator that lets the Intel build of Wine in TwoFly run on Apple Silicon."
    eb="$(state_get rosetta.existed_before)"; by="$(state_get rosetta.installed_by_us)"
    eb="${eb:-unknown}"; by="${by:-no}"
    if ! apple_silicon; then
        item rosetta "$title" "$detail" not_needed "Not needed on an Intel Mac" "$eb" "$by" no no no \
            "Only Apple Silicon Macs need Rosetta 2."
    elif rosetta_present; then
        local text="Installed"
        if [ "$by" = yes ]; then text="Installed by TwoFly; managed by macOS"
        elif [ "$eb" = yes ]; then text="Installed (already on this Mac)"; fi
        item rosetta "$title" "$detail" installed "$text" "$eb" "$by" no no no \
            "Rosetta 2 is part of macOS; TwoFly cannot remove it."
    else
        item rosetta "$title" "$detail" missing "Missing: Wine needs it on Apple Silicon" "$eb" "$by" yes no yes \
            "Rosetta 2 is part of macOS; TwoFly cannot remove it."
    fi
}

status_prefix() {
    local eb pending size title="Windows environment" steam_note=""
    local detail="TwoFly's own Wine prefix (its C: drive) in ~/Library/Application Support/TwoFly/prefix."
    eb="$(state_get prefix.existed_before)"; pending="$(state_get prefix.remove_pending)"
    eb="${eb:-unknown}"
    if [ "$pending" = yes ]; then
        item prefix "$title" "$detail" remove_pending "Will be removed when TwoFly closes" "$eb" yes no yes yes \
            "KEEP cancels the removal." INSTALL KEEP ""
    elif [ -d "$prefix" ]; then
        size="$(prefix_size)"
        if steam_present; then
            steam_note=" Windows Steam in it goes too, with every game installed through that Steam."
        fi
        item prefix "$title" "$detail" ready "Ready${size:+, $size}" "$eb" yes no yes no \
            "" INSTALL REMOVE \
            "Remove TwoFly's Windows environment${size:+ ($size)} when TwoFly closes?${steam_note} Your settings in ~/Documents/My Games/TwoFly and your games in ~/Games/TwoFly stay. The next start of TwoFly sets it up again (about a minute)."
    else
        item prefix "$title" "$detail" missing "Not set up; TwoFly sets it up when it starts" "$eb" yes no no no \
            "TwoFly sets it up by itself when it starts."
    fi
}

status_steam() {
    local eb by err title="Steam for Windows"
    local detail="Optional: Steam lobbies and the Steam list on JOIN. LAN and direct IP work without it. The macOS Steam app does not count."
    eb="$(state_get steam.existed_before)"; by="$(state_get steam.installed_by_us)"; err="$(state_get steam.last_error)"
    eb="${eb:-unknown}"; by="${by:-no}"
    if steam_present; then
        if [ "$by" = yes ] && [ "$eb" != yes ]; then
            item steam "$title" "$detail" installed "Installed by TwoFly" "$eb" "$by" no yes no "" INSTALL UNDO \
                "Remove the Windows Steam that TwoFly installed? Games you installed through this Steam are removed too. Your settings in ~/Documents/My Games/TwoFly and your games in ~/Games/TwoFly stay."
        elif [ "$eb" = yes ]; then
            item steam "$title" "$detail" installed "Installed (already here before TwoFly)" "$eb" "$by" no no no \
                "Already here before TwoFly; TwoFly leaves it alone."
        else
            item steam "$title" "$detail" installed "Installed (not by TwoFly)" "$eb" "$by" no no no \
                "Not installed by TwoFly; TwoFly leaves it alone."
        fi
    elif [ "$(state_get prefix.remove_pending)" = yes ]; then
        item steam "$title" "$detail" missing "Not installed" "$eb" "$by" no no no \
            "The Windows environment will be removed when TwoFly closes."
    elif ! prefix_ready; then
        item steam "$title" "$detail" missing "Not installed" "$eb" "$by" no no yes \
            "TwoFly sets up its Windows environment first; start TwoFly again."
    elif [ -n "$err" ]; then
        item steam "$title" "$detail" error "Not installed: $err" "$eb" "$by" yes no yes ""
    else
        item steam "$title" "$detail" missing "Not installed" "$eb" "$by" yes no yes ""
    fi
}

status_dxvk() {
    local eb by err title="Direct3D 9 speed-up (DXVK)"
    local detail="Direct3D 9 games run on Metal (DXVK and MoltenVK) instead of Wine's slower OpenGL. Comes with TwoFly.app."
    eb="$(state_get dxvk.existed_before)"; by="$(state_get dxvk.installed_by_us)"; err="$(state_get dxvk.last_error)"
    eb="${eb:-unknown}"; by="${by:-no}"
    if dxvk_not_here && ! dxvk_foreign; then
        item dxvk "$title" "$detail" not_needed "Not used on Intel Macs" "$eb" "$by" no no no "Games use Wine's own Direct3D 9 here."
    elif dxvk_on; then
        item dxvk "$title" "$detail" installed "On, set up by TwoFly" "$eb" "$by" no yes no ""
    elif dxvk_foreign; then
        item dxvk "$title" "$detail" installed "Another d3d9.dll is in use" "$eb" "$by" no no no \
            "Not put there by TwoFly; TwoFly leaves it alone."
    elif [ "$(state_get prefix.remove_pending)" = yes ]; then
        item dxvk "$title" "$detail" missing "Off" "$eb" "$by" no no no \
            "The Windows environment will be removed when TwoFly closes."
    elif ! prefix_ready || ! dxvk_payload; then
        item dxvk "$title" "$detail" missing "Off" "$eb" "$by" no no no "TwoFly sets it up by itself when it starts."
    elif [ -n "$err" ]; then
        item dxvk "$title" "$detail" error "Off: $err" "$eb" "$by" yes no no ""
    else
        item dxvk "$title" "$detail" missing "Off" "$eb" "$by" yes no no ""
    fi
}

status_bundled() {
    local wv
    wv="$(head -n 1 "$here/../wine-version.txt" 2>/dev/null)"
    item bundled "Included in TwoFly.app" \
        "${wv:-Wine} (with MoltenVK and GStreamer) and TwoFly.exe come with the app; nothing to install." \
        included "Included" no no no no no "Part of TwoFly.app: deleting the app removes it."
}

cmd_status() {
    local i st
    out=""
    kv version 1
    kv updated "$(date +%s)"
    kv items "$items"
    status_rosetta; status_prefix; status_dxvk; status_steam; status_bundled
    kv steam_ready "$(yn steam_present)"
    if [ -n "$working_item" ]; then
        # The request that is running: its item shows "working", without buttons.
        out="$(printf '%s' "$out" | awk -v p="$working_item." -v txt="$working_text" '
            index($0, p "status=") == 1 { print p "status=working"; next }
            index($0, p "status_text=") == 1 { print p "status_text=" txt; next }
            index($0, p "can_install=") == 1 { print p "can_install=no"; next }
            index($0, p "can_undo=") == 1 { print p "can_undo=no"; next }
            { print }')"$'\n'
    fi
    mkdir -p "$dir" || return 1
    st="$dir/status.txt.tmp.$$"
    printf '%s' "$out" >"$st" && mv -f "$st" "$dir/status.txt" || { say "status: cannot write $dir/status.txt"; return 1; }
    printf '%s' "$out"
}

# --- Rosetta 2 ----------------------------------------------------------------------------------------------------
install_rosetta() {
    if ! apple_silicon; then result "Rosetta 2 is not needed on an Intel Mac."; return 0; fi
    if rosetta_present; then result "Rosetta 2 is already installed."; return 0; fi
    info "Installing Rosetta 2 (macOS asks for your password)"
    local f
    f="$(tv TWOFLY_PREREQ_FAKE_ROSETTA)"
    if [ -n "$f" ]; then
        [ "$(tv TWOFLY_PREREQ_FAKE_ROSETTA_FAIL)" = 1 ] || touch "$f"
    else
        /usr/bin/osascript -e 'do shell script "/usr/sbin/softwareupdate --install-rosetta --agree-to-license" with administrator privileges' >>"$log" 2>&1
    fi
    if rosetta_present; then
        state_set rosetta.installed_by_us yes rosetta.installed_at "$(now)"
        result "Rosetta 2 is installed."
        return 0
    fi
    result "Rosetta 2 could not be installed. In Terminal: softwareupdate --install-rosetta"
    return 1
}

# --- Steam --------------------------------------------------------------------------------------------------------
# Downloads Valve's installer to <dir>/SteamSetup.exe and checks the pinned SHA-256. Never runs it.
fetch_steam() {
    local to="$1" got
    mkdir -p "$to" || return 1
    info "Downloading $STEAM_URL"
    if ! curl -fsSL --retry 3 --connect-timeout 15 --max-time 300 -o "$to/SteamSetup.exe.part" "$STEAM_URL" 2>>"$log"; then
        rm -f "$to/SteamSetup.exe.part"
        result "Could not download the Steam installer from Valve. Check the internet connection and try again."
        return 1
    fi
    got="$(shasum -a 256 "$to/SteamSetup.exe.part" | cut -d' ' -f1)"
    if [ "$got" != "$STEAM_SHA256" ]; then
        rm -f "$to/SteamSetup.exe.part"
        say "Steam installer SHA-256 $got, expected $STEAM_SHA256 ($STEAM_URL)"
        result "Valve's Steam installer has changed (SHA-256 $got), so TwoFly does not run it. Update TwoFly, or install Steam yourself."
        return 3
    fi
    mv -f "$to/SteamSetup.exe.part" "$to/SteamSetup.exe"
    info "Steam installer SHA-256 $got matches"
    return 0
}

install_steam() {
    local tmp code d
    if steam_present; then result "Steam is already installed."; return 0; fi
    if [ "$(state_get prefix.remove_pending)" = yes ]; then
        result "The Windows environment will be removed when TwoFly closes; KEEP it first."; return 2
    fi
    if ! prefix_ready; then result "TwoFly's Windows environment is not set up yet; start TwoFly again."; return 2; fi
    tmp="$(mktemp -d "${TMPDIR:-/tmp}/twofly-steam.XXXXXX")" || { result "No temporary folder for the download."; return 1; }
    fetch_steam "$tmp"
    code=$?
    if [ "$code" != 0 ]; then
        rm -rf "$tmp"
        state_set steam.last_error "$( [ "$code" = 3 ] && echo "Valve's installer changed; update TwoFly" || echo "download failed")"
        return "$code"
    fi
    info "Running the Steam installer silently in TwoFly's Windows environment"
    if [ "$(tv TWOFLY_PREREQ_FAKE_STEAM_RUN)" = 1 ]; then
        d="$prefix/drive_c/Program Files (x86)/Steam"
        mkdir -p "$d" && printf 'fake steam\n' >"$d/steam.exe" && printf 'fake uninstall\n' >"$d/uninstall.exe"
    else
        # Wait for the installer itself (not wineserver -w: TwoFly.exe runs in the same Wine). At most 10 minutes.
        WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG:--all}" limit 600 "$wine_dir/bin/wine" "$tmp/SteamSetup.exe" /S >>"$log" 2>&1
        info "Steam installer ended with $?"
    fi
    rm -rf "$tmp"
    if steam_present; then
        state_set steam.installed_by_us yes steam.installed_at "$(now)" steam.last_error ""
        result "Steam for Windows is installed in TwoFly's Windows environment."
        return 0
    fi
    state_set steam.last_error "the installer did not finish"
    result "The Steam installer ended, but Steam is not there. See ~/Library/Logs/TwoFly/launcher.log"
    return 1
}

undo_steam() {
    local d eb by u
    eb="$(state_get steam.existed_before)"; by="$(state_get steam.installed_by_us)"
    if ! d="$(steam_dir)"; then result "Steam is not installed."; return 0; fi
    if [ "$eb" = yes ]; then result "Steam was already here before TwoFly; TwoFly leaves it alone."; return 2; fi
    if [ "$by" != yes ]; then result "Steam was not installed by TwoFly; TwoFly leaves it alone."; return 2; fi
    if steam_running; then result "Steam is running. Quit Steam first, then try again."; return 2; fi
    info "Removing the Windows Steam that TwoFly installed: $d"
    if [ "$(tv TWOFLY_PREREQ_FAKE_STEAM_RUN)" != 1 ] && [ -f "$d/uninstall.exe" ]; then
        # _?= keeps the NSIS uninstaller in place, so wine returns when it is done.
        u="$(winpath "$d")"
        WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG:--all}" limit 300 "$wine_dir/bin/wine" "$u\\uninstall.exe" /S "_?=$u" >>"$log" 2>&1
        info "Steam uninstaller ended with $?"
    fi
    rm -rf "$d"
    if [ -e "$d" ]; then result "Steam could not be removed completely: $d"; return 1; fi
    state_set steam.installed_by_us no steam.installed_at "" steam.removed_at "$(now)" steam.last_error ""
    result "The Windows Steam that TwoFly installed is removed."
    return 0
}

# --- DXVK: Direct3D 9 on Vulkan on Metal --------------------------------------------------------------------------
# Puts Wine's own d3d9.dll back where TwoFly's is. A file that somebody changed since then is left alone.
dxvk_restore() {
    local a f b left=0
    for a in x32 x64; do
        f="$(dxvk_target "$a")"; b="$(dxvk_builtin "$a")"
        if [ -f "$f" ] && ! dxvk_ours "$a"; then
            wine_dll "$f" || { say "dxvk: $f is not TwoFly's any more; left alone"; left=1; }
            continue
        fi
        if [ -f "$b" ] && cp "$b" "$f.twofly" && mv -f "$f.twofly" "$f"; then say "dxvk: Wine's own d3d9.dll is back in $f"
        else rm -f "$f.twofly" "$f"; say "dxvk: removed $f"; fi
    done
    return "$left"
}

# Draws a few pictures with Direct3D 9 in the prefix and checks their colours (d3d9test.exe, no visible window). A Mac
# where this fails keeps Wine's own Direct3D 9.
dxvk_check() {
    local out code secs f icd="$dxvk_dir/MoltenVK_icd.json" box="$support/dxvk-check"
    case "$(tv TWOFLY_PREREQ_FAKE_DXVK_CHECK)" in ok) return 0 ;; fail) return 1 ;; esac
    # To a file, not through a pipe: a wineserver that stays behind would keep a pipe open and TwoFly would never start.
    secs="$(tv TWOFLY_PREREQ_DXVK_CHECK_SECONDS)"
    out="$(mktemp "${TMPDIR:-/tmp}/twofly-dxvk.XXXXXX")" || return 1
    # In a throwaway copy of the prefix (only its Windows folder; a clone takes no space on APFS), so with a wineserver
    # of its own: a GPU driver that hangs leaves a stuck wineserver, and TwoFly.exe would hang in that one too.
    rm -rf "$box"
    mkdir -p "$box/drive_c/users" "$box/dosdevices"
    ln -s ../drive_c "$box/dosdevices/c:"; ln -s / "$box/dosdevices/z:"
    cp -Rc "$prefix/drive_c/windows" "$box/drive_c/" 2>/dev/null || cp -R "$prefix/drive_c/windows" "$box/drive_c/"
    for f in system.reg user.reg userdef.reg .update-timestamp; do [ -f "$prefix/$f" ] && cp "$prefix/$f" "$box/$f"; done
    cp "$dxvk_dir/x32/d3d9.dll" "$box/drive_c/windows/syswow64/d3d9.dll"
    cp "$dxvk_dir/x64/d3d9.dll" "$box/drive_c/windows/system32/d3d9.dll"
    ( cd "$dxvk_dir" && WINEPREFIX="$box" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;d3d9=n,b" \
        VK_ICD_FILENAMES="$icd" VK_DRIVER_FILES="$icd" MVK_CONFIG_LOG_LEVEL=1 DXVK_LOG_LEVEL=warn DXVK_LOG_PATH=none \
        DXVK_STATE_CACHE=0 limit "${secs:-45}" "$wine_dir/bin/wine" d3d9test.exe --hidden 1 --frames 60 --draws 200 --seconds 5 ) \
        >"$out" 2>&1 </dev/null
    code=$?
    # Everything in the throwaway prefix ends here; nothing in TwoFly's own prefix is touched.
    [ "$code" = 0 ] || pkill -9 -f 'd3d9test\.exe --hidden 1' 2>/dev/null
    [ -x "$wine_dir/bin/wineserver" ] && WINEPREFIX="$box" limit 10 "$wine_dir/bin/wineserver" -k >>"$log" 2>&1 </dev/null
    rm -rf "$box"
    tr -d '\r' <"$out" | tail -n 40 | while IFS= read -r line; do say "dxvk: check: $line"; done
    [ "$code" = 0 ] || say "dxvk: check: exit code $code"
    [ "$code" = 142 ] && say "dxvk: check: no answer within ${secs:-45} seconds"
    tr -d '\r' <"$out" | grep -q '^D3D9TEST: DONE$'
    code=$?
    rm -f "$out"
    return "$code"
}

dxvk_failed() {  # dxvk_failed <reason>: Wine's own files back, and no new try with these same files at the next starts
    dxvk_restore
    state_set dxvk.installed_by_us no dxvk.last_error "$1" dxvk.failed_payload "$(sha "$dxvk_dir/SHA256SUMS")" dxvk.checking ""
}

install_dxvk() {
    local a f h version
    if dxvk_on; then result "DXVK is already on."; return 0; fi
    if [ "$(state_get prefix.remove_pending)" = yes ]; then
        result "The Windows environment will be removed when TwoFly closes; KEEP it first."; return 2
    fi
    if ! prefix_ready; then result "TwoFly's Windows environment is not set up yet; start TwoFly again."; return 2; fi
    if dxvk_foreign; then result "Another d3d9.dll is in the Windows environment, not from TwoFly; TwoFly leaves it alone."; return 2; fi
    if ! dxvk_payload; then result "This copy of TwoFly.app has no DXVK in it. Download TwoFly.dmg again."; return 1; fi
    if ! ( cd "$dxvk_dir" && shasum -a 256 -c SHA256SUMS ) >>"$log" 2>&1; then
        state_set dxvk.last_error "TwoFly.app is damaged"
        result "The DXVK files in TwoFly.app are damaged. Download TwoFly.dmg again."
        return 3
    fi
    if dxvk_not_here; then result "DXVK is not used on Intel Macs: games use Wine's own Direct3D 9."; return 2; fi
    version="$(head -n 1 "$dxvk_dir/version.txt" 2>/dev/null)"
    info "Setting up ${version:-DXVK}"
    info "Checking Direct3D 9 on this Mac"
    state_set dxvk.checking "$$ $(sha "$dxvk_dir/SHA256SUMS")"
    if ! dxvk_check; then
        dxvk_failed "it does not work on this Mac"
        result "DXVK does not work on this Mac, so games keep Wine's own Direct3D 9. Details in ~/Library/Logs/TwoFly/launcher.log"
        return 1
    fi
    # Older files of TwoFly go first, then the new hashes, then the new files: also after an interrupted copy TwoFly
    # knows which files are its own.
    dxvk_restore
    state_set dxvk.x32_sha256 "$(sha "$dxvk_dir/x32/d3d9.dll")" dxvk.x64_sha256 "$(sha "$dxvk_dir/x64/d3d9.dll")"
    for a in x32 x64; do
        f="$(dxvk_target "$a")"
        if ! { mkdir -p "$(dirname "$f")" && cp "$dxvk_dir/$a/d3d9.dll" "$f.twofly" && mv -f "$f.twofly" "$f" && dxvk_ours "$a"; }; then
            rm -f "$f.twofly"
            dxvk_restore
            state_set dxvk.installed_by_us no dxvk.last_error "could not write the files" dxvk.checking ""
            result "DXVK could not be copied into TwoFly's Windows environment."
            return 1
        fi
        say "dxvk: $f sha256 $(state_get "dxvk.${a}_sha256")"
    done
    state_set dxvk.installed_by_us yes dxvk.installed_at "$(now)" dxvk.declined no dxvk.last_error "" dxvk.failed_payload "" \
        dxvk.checking "" dxvk.version "$version"
    # After a failed check the launcher does not give games the variables for DXVK, so that takes a new start.
    if [ "${TWOFLY_DXVK_OFF:-}" = 1 ]; then result "DXVK is on: close TwoFly and start it again, then Direct3D 9 games use it."
    else result "DXVK is on: Direct3D 9 games use it from their next start."; fi
    return 0
}

undo_dxvk() {
    if [ "$(state_get dxvk.installed_by_us)" != yes ]; then
        if dxvk_foreign; then result "This d3d9.dll was not put there by TwoFly; TwoFly leaves it alone."; return 2; fi
        result "DXVK is not on."
        return 0
    fi
    info "Putting Wine's own Direct3D 9 back"
    dxvk_restore
    state_set dxvk.installed_by_us no dxvk.installed_at "" dxvk.declined yes dxvk.removed_at "$(now)" dxvk.last_error ""
    result "DXVK is off: games use Wine's own Direct3D 9 from their next start."
    return 0
}

# At every start, before TwoFly.exe: DXVK is on unless the player undid it, it failed on this Mac with these same
# files, or there is another d3d9.dll. A new TwoFly.dmg with other files replaces TwoFly's own older ones.
cmd_ensure_dxvk() {
    local checking
    dxvk_payload && prefix_ready || return 0
    if dxvk_not_here; then
        say "dxvk: not used on Intel Macs"
        if [ "$(state_get dxvk.installed_by_us)" = yes ]; then  # a prefix moved here from an Apple Silicon Mac
            dxvk_restore
            state_set dxvk.installed_by_us no dxvk.installed_at ""
        fi
        return 0
    fi
    checking="$(state_get dxvk.checking)"
    if [ -n "$checking" ] && kill -0 "${checking%% *}" 2>/dev/null; then
        say "dxvk: another start of TwoFly is checking it now"
        return 0
    fi
    if [ "${checking#* }" = "$(sha "$dxvk_dir/SHA256SUMS")" ]; then
        say "dxvk: the last check never finished; off (INSTALL on the MAC tab tries again)"
        dxvk_failed "the check on this Mac did not finish"
        return 0
    fi
    if [ "$(state_get dxvk.installed_by_us)" = yes ]; then
        dxvk_on && [ "$(state_get dxvk.x32_sha256)" = "$(sha "$dxvk_dir/x32/d3d9.dll")" ] &&
            [ "$(state_get dxvk.x64_sha256)" = "$(sha "$dxvk_dir/x64/d3d9.dll")" ] && return 0
        say "dxvk: the files in the prefix are not those of this TwoFly.app; setting it up again"
        if dxvk_foreign; then say "dxvk: another d3d9.dll is there now; left alone"; return 0; fi
        state_set dxvk.installed_by_us no
    elif [ "$(state_get dxvk.declined)" = yes ]; then
        say "dxvk: off, undone on the MAC tab"
        return 0
    elif [ "$(state_get dxvk.failed_payload)" = "$(sha "$dxvk_dir/SHA256SUMS")" ]; then
        say "dxvk: off, it did not work on this Mac before (INSTALL on the MAC tab tries again)"
        return 0
    elif dxvk_foreign; then
        say "dxvk: another d3d9.dll is in the prefix; left alone"
        return 0
    fi
    install_dxvk
}

# --- The prefix ---------------------------------------------------------------------------------------------------
undo_prefix() {
    if [ ! -d "$prefix" ]; then result "There is no Windows environment to remove."; return 0; fi
    state_set prefix.remove_pending yes prefix.remove_asked_at "$(now)"
    result "TwoFly's Windows environment will be removed when TwoFly closes. KEEP cancels that."
}
keep_prefix() {
    state_set prefix.remove_pending no
    result "TwoFly's Windows environment stays."
}

# Removes the prefix when a removal is pending. Only TwoFly.sh calls this, while TwoFly.exe is closed.
cmd_finish_remove() {
    local games_link had_steam
    [ "$(state_get prefix.remove_pending)" = yes ] || return 0
    case "$prefix" in */prefix) ;; *) say "finish-remove: unexpected prefix path $prefix"; return 1 ;; esac
    if [ -L "$prefix" ]; then say "finish-remove: $prefix is a symlink; not removed"; return 1; fi
    if [ ! -d "$prefix" ]; then
        state_set prefix.remove_pending no
        return 0
    fi
    had_steam="$(yn steam_present)"
    say "removing TwoFly's Windows environment $prefix ($(prefix_size)), as asked on the MAC tab"
    [ -x "$wine_dir/bin/wineserver" ] && WINEPREFIX="$prefix" "$wine_dir/bin/wineserver" -k >>"$log" 2>&1
    # C:\TwoFly\Games is normally a symlink to ~/Games/TwoFly. A real folder there holds a player's games: keep it.
    games_link="$prefix/drive_c/TwoFly/Games"
    if [ -d "$games_link" ] && [ ! -L "$games_link" ]; then
        local keep="$support/Kept from the Windows environment $(date '+%Y-%m-%d %H%M%S')"
        mkdir -p "$keep" && mv "$games_link" "$keep/Games" && say "kept the games folder in $keep"
    fi
    rm -rf "$prefix"
    if [ -e "$prefix" ]; then
        say "finish-remove: $prefix could not be removed completely"
        return 1
    fi
    # Steam (any Steam) went with the prefix. What existed before referred to that prefix; a new prefix starts empty.
    state_set prefix.remove_pending no prefix.removed_at "$(now)" prefix.existed_before no \
        steam.installed_by_us no steam.installed_at "" steam.existed_before no steam.last_error "" \
        dxvk.installed_by_us no dxvk.installed_at "" dxvk.existed_before no dxvk.declined no dxvk.last_error "" \
        dxvk.failed_payload "" dxvk.x32_sha256 "" dxvk.x64_sha256 "" \
        steam.removed_with_prefix "$( [ "$had_steam" = yes ] && now || printf no)"
    rm -f "$support/bundled-exe.sha256"
    say "removed $prefix; the next start of TwoFly sets it up again"
    return 0
}

# --- One command --------------------------------------------------------------------------------------------------
run_cmd() {
    local verb="$1" what="${2:-}"
    case "$verb:$what" in
        install:rosetta) install_rosetta ;;
        install:steam) install_steam ;;
        install:dxvk) install_dxvk ;;
        undo:dxvk) undo_dxvk ;;
        install:prefix)
            if [ "$(state_get prefix.remove_pending)" = yes ]; then keep_prefix
            else result "TwoFly sets up its Windows environment by itself when it starts."; return 2; fi ;;
        undo:rosetta) result "Rosetta 2 is part of macOS; TwoFly cannot remove it."; return 2 ;;
        undo:steam) undo_steam ;;
        undo:prefix) undo_prefix ;;
        keep:prefix) keep_prefix ;;
        install:bundled | undo:bundled) result "Part of TwoFly.app: deleting the app removes it."; return 2 ;;
        keep:*) result "Nothing to keep for $what."; return 2 ;;
        *) result "Unknown request: $verb $what"; return 2 ;;
    esac
}

# --- The watcher: requests from TwoFly.exe ------------------------------------------------------------------------
last_beat=0
beat() {
    local n
    n="$(date +%s)"
    [ "$((n - last_beat))" -ge 2 ] || return 0
    last_beat="$n"
    printf '%s\n' "$n" >"$dir/watcher.alive.tmp" && mv -f "$dir/watcher.alive.tmp" "$dir/watcher.alive"
}

handle() {
    local f="$1" id line verb what extra code msg reqlog cpid
    id="$(basename "$f" .req)"
    case "$id" in '' | *[!A-Za-z0-9._-]*) say "request with an unusable name ignored: $f"; rm -f "$f"; return ;; esac
    mv -f "$f" "$reqdir/$id.work" 2>/dev/null || return 0  # claimed: never twice
    line="$(head -n 1 "$reqdir/$id.work" | tr -d '\r')"
    reqlog="$reqdir/$id.log"
    : >"$reqlog"
    set -f
    # shellcheck disable=SC2086
    set -- $line
    set +f
    verb="${1:-}"; what="${2:-}"; extra="${3:-}"
    say "request $id: $line"
    code=0
    local valid=0
    case "$verb" in
        install | undo | keep) case ",$items," in *",$what,"*) [ -z "$extra" ] && [ -n "$what" ] && valid=1 ;; esac ;;
    esac
    if [ "$verb" = refresh ] && [ -z "$what" ]; then
        msg="Status refreshed."
        printf 'result: %s\n' "$msg" >>"$reqlog"
    elif [ "$valid" = 0 ]; then
        code=2
        msg="Unknown request: $line"
        printf 'result: %s\n' "$msg" >>"$reqlog"
        say "request $id: refused, unknown"
    else
        local text="Working..."
        case "$verb" in install) text="Installing..." ;; undo) text="Removing..." ;; keep) text="Keeping..." ;; esac
        PREREQ_WORKING_ITEM="$what" PREREQ_WORKING_TEXT="$text" /bin/bash "$self" status >/dev/null 2>&1
        /bin/bash "$self" "$verb" "$what" >>"$reqlog" 2>&1 &
        cpid=$!
        while kill -0 "$cpid" 2>/dev/null; do beat; sleep 0.5; done
        wait "$cpid"
        code=$?
        msg="$(grep '^result: ' "$reqlog" | tail -n 1 | cut -c9-)"
        [ -n "$msg" ] || msg="$( [ "$code" = 0 ] && echo Done. || echo "Failed (exit $code); see ~/Library/Logs/TwoFly/launcher.log")"
    fi
    cmd_status >/dev/null
    printf 'exit=%s\nmessage=%s\n' "$code" "$msg" >"$reqdir/$id.done.tmp" && mv -f "$reqdir/$id.done.tmp" "$reqdir/$id.done"
    rm -f "$reqdir/$id.work"
    say "request $id: exit $code: $msg"
}

cmd_watch() {
    local pid="${1:?pid}" f
    mkdir -p "$reqdir" || { say "watcher: cannot create $reqdir"; return 1; }
    # Whatever a previous session left behind is not run.
    rm -f "$reqdir"/* 2>/dev/null
    say "watcher: started (pid $$) for pid $pid"
    last_beat=0
    beat
    while kill -0 "$pid" 2>/dev/null; do
        beat
        for f in "$reqdir"/*.req; do
            [ -e "$f" ] || break
            handle "$f"
        done
        sleep 0.5
    done
    rm -f "$dir/watcher.alive"
    say "watcher: stopped (pid $pid has ended)"
}

# --- Main ---------------------------------------------------------------------------------------------------------
cmd="${1:-}"
[ $# -gt 0 ] && shift
case "$cmd" in
    init) cmd_init ;;
    status) cmd_status ;;
    install | undo | keep) run_cmd "$cmd" "${1:-}" ;;
    watch) cmd_watch "${1:-}" ;;
    finish-remove) cmd_finish_remove ;;
    ensure-dxvk) cmd_ensure_dxvk ;;
    get) state_get "${1:?key}" ;;
    fetch-steam) fetch_steam "${1:?dir}" ;;
    *)
        echo "usage: macprereqs.sh init | status | install|undo|keep <item> | watch <pid> | finish-remove | ensure-dxvk | get <key> | fetch-steam <dir>" >&2
        exit 64
        ;;
esac
