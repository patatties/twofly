#!/bin/bash
# Temporary diagnosis: does the pinned Wine start on this runner, untouched and after ad-hoc re-signing?
set -uo pipefail
url="https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.0_1/wine-stable-11.0_1-macos-x64.tar.xz"
t="$(mktemp -d)"
cd "$t"
curl -fsSL -o w.tar.xz "$url"
mkdir x && tar -xJf w.tar.xz -C x
w="$t/x/Wine Stable.app/Contents/Resources/wine"
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }
echo "== host"; sw_vers; uname -a; sysctl -n machdep.cpu.brand_string; sysctl kern.hv_support hw.optional.arm64 2>&1
echo "== files"; ls -la "$w/bin" | head -30; file "$w/bin/wine" "$w/bin/wineserver"; ls "$w/lib" | head; ls "$w/lib/wine/x86_64-unix" | head -50
echo "== signatures (untouched)"; for f in "$w/bin/wine" "$w/bin/wineserver" "$w/lib/wine/x86_64-unix/ntdll.so"; do codesign -dv "$f" 2>&1 | grep -E 'Signature|flags|Format' ; done
echo "== otool -l bin/wine segments"; otool -l "$w/bin/wine" | grep -E 'segname|vmaddr|vmsize' | head -40
try() {
    local name="$1" dir="$2"
    echo "== run: $name"
    export WINEPREFIX="$t/prefix-$name"
    WINEDEBUG=-all limit 30 "$dir/bin/wine" --version; echo "exit $?"
    WINEDEBUG=err+all,+loaddll,+module limit 180 "$dir/bin/wine" wineboot --init >"$t/$name.log" 2>&1; echo "wineboot exit $?"
    grep -v '^	\|mvk' "$t/$name.log" | head -120
    echo "... lines: $(wc -l <"$t/$name.log")"
    WINEDEBUG=-all limit 60 "$dir/bin/wine" cmd /c echo diag-ok 2>&1 | tail -5; echo "cmd exit $?"
    "$dir/bin/wineserver" -k 2>/dev/null
}
try untouched "$w"
cp -R "$t/x/Wine Stable.app" "$t/resigned.app"
r="$t/resigned.app/Contents/Resources/wine"
find "$r" -type f -print0 | xargs -0 file | grep 'Mach-O' | cut -d: -f1 | while IFS= read -r f; do codesign --force -s - "$f"; done
echo "== signatures (resigned)"; codesign -dv "$r/bin/wine" 2>&1 | grep -E 'Signature|flags'
try resigned "$r"
exit 0
