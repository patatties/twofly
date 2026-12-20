#!/bin/bash
# Temporary diagnosis: which Wine build gets through wineboot on this runner, and where does it hang?
set -uo pipefail
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }
echo "== host"; sw_vers; uname -m; sysctl -n machdep.cpu.brand_string; sysctl -n machdep.cpu.features machdep.cpu.leaf7_features 2>&1
t="$(mktemp -d)"
for url in \
    https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.0_1/wine-stable-11.0_1-macos-x64.tar.xz \
    https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-devel-11.23-macos-x64.tar.xz \
    https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-staging-11.23-macos-x64.tar.xz; do
    name="$(basename "$url" .tar.xz)"
    d="$t/$name"
    mkdir -p "$d"
    curl -fsSL -o "$d/w.tar.xz" "$url" && tar -xJf "$d/w.tar.xz" -C "$d" && rm "$d/w.tar.xz"
    w="$(find "$d" -maxdepth 4 -type d -path '*/Contents/Resources/wine' | head -n 1)"
    echo "=================== $name"
    export WINEPREFIX="$d/prefix"
    start=$(date +%s)
    WINEDEBUG=err+all,+loaddll,+process limit 150 "$w/bin/wine" wineboot --init >"$d/boot.log" 2>&1
    echo "wineboot exit $? after $(( $(date +%s) - start )) s, $(wc -l <"$d/boot.log") lines"
    grep -v '^	\|mvk' "$d/boot.log" | grep -E 'err:|c0000|could not|process:create|Loaded L"C:\\\\windows\\\\(syswow64|system32)\\\\[a-z]+\.exe' | head -60
    echo "--- last 40 lines"
    grep -v '^	\|mvk' "$d/boot.log" | tail -n 40
    echo "--- processes"
    ps -axo pid,stat,etime,command | grep -i '[w]ine\|\.exe' | cut -c1-200
    WINEDEBUG=-all limit 60 "$w/bin/wine" cmd /c echo diag-ok 2>&1 | tail -3; echo "cmd exit $?"
    "$w/bin/wineserver" -k 2>/dev/null; sleep 2
    pkill -9 -f "$d" 2>/dev/null
done
exit 0
