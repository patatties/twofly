#!/bin/bash
# Test of the first start of TwoFly.app: getting the runtime, and everything that can go wrong with that. With a made-up runtime
# (a few MB) from a small server on this Mac and a stub for TwoFly.exe, so also on a macOS that TwoFly itself does not support.
#   macos/test-runtime.sh [evidence dir]       writes <evidence>/test-runtime.txt
set -u
here="$(cd "$(dirname "$0")" && pwd)"
ev="${1:-$here/../build/test-runtime}"
mkdir -p "$ev"; ev="$(cd "$ev" && pwd)"
report="$ev/test-runtime.txt"; : >"$report"
root="$(mktemp -d "${TMPDIR:-/tmp}/twofly-runtime.XXXXXX")"; root="$(cd "$root" && pwd -P)"
failed=0 n=0
note() { printf '%s\n' "$*" | tee -a "$report"; }
ok() { local what="$1"; shift; n=$((n + 1)); if "$@" >>"$ev/commands.log" 2>&1; then note "PASS  $what"; else note "FAIL  $what"; failed=1; fi; }
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }
note "first start of TwoFly.app, $(date -u '+%Y-%m-%d %H:%M:%S UTC'), macOS $(sw_vers -productVersion), $(uname -m)"

# The app: the real scripts, a made-up TwoFly.exe
app="$root/TwoFly.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources/mac"
cp "$here/TwoFly.sh" "$app/Contents/MacOS/TwoFly"; chmod 755 "$app/Contents/MacOS/TwoFly"
cp "$here/gamesmac.sh" "$here/macprereqs.sh" "$app/Contents/Resources/mac/"
[ -f "$here/gameslocation.sh" ] && cp "$here/gameslocation.sh" "$app/Contents/Resources/mac/"
echo exe >"$app/Contents/Resources/TwoFly.exe"; echo sha >"$app/Contents/Resources/TwoFly.exe.sha256"
# The runtime: a wine that makes a prefix and writes down each start
mkdir -p "$root/rt/wine/bin"
cat >"$root/rt/wine/bin/wine" <<'EOF'
#!/bin/bash
if [ "$1" = wineboot ]; then mkdir -p "$WINEPREFIX/drive_c"; : >"$WINEPREFIX/system.reg"; fi
echo "$*" >>"$WINEPREFIX/../wine-calls"
EOF
printf '#!/bin/bash\nexit 0\n' >"$root/rt/wine/bin/wineserver"
chmod 755 "$root/rt/wine/bin/"*
head -c 6000000 /dev/urandom >"$root/rt/wine/data"
tar -cJf "$root/rt.tar.xz" -C "$root/rt" wine
sha="$(shasum -a 256 "$root/rt.tar.xz" | cut -d' ' -f1)"; size="$(stat -f %z "$root/rt.tar.xz")"

# /ok: the file. /cut: the first answer stops halfway. /slow: 1 MB/s. /bad: as long, but not the file. Else 404. Every request in requests.txt
cat >"$root/server.pl" <<'EOF'
use strict; use warnings; use IO::Socket::INET;
my ($file, $dir) = @ARGV; open my $h, '<:raw', $file or die; local $/; my $d = <$h>; $/ = "\n"; $SIG{CHLD} = 'IGNORE';
my $l = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 20) or die $!;
open my $p, '>', "$dir/port" or die; print $p $l->sockport; close $p;
while (1) { my $s = $l->accept or next; if (fork) { close $s; next } binmode $s; local $SIG{PIPE} = sub { exit };
    my ($path) = (<$s> // '') =~ m{^GET /(\S+)}; my $from = 0; while (defined(my $x = <$s>)) { last if $x =~ /^\r?$/; $from = $1 if $x =~ /^range: bytes=(\d+)-/i }
    $path //= '-'; open my $r, '>>', "$dir/requests.txt"; print $r "$path $from\n"; close $r;
    if ($path !~ /^(ok|cut|slow|bad)$/) { print $s "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"; exit }
    my $b = $path eq 'bad' ? 'x' x length $d : $d; my $n = length $b; my $part = substr $b, $from;
    print $s $from ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes $from-" . ($n - 1) . "/$n\r\n" : "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\n";
    print $s "Content-Length: " . length($part) . "\r\nConnection: close\r\n\r\n"; $part = substr $part, 0, $n / 2 if $path eq 'cut' && !$from;
    $s->autoflush(1); if ($path eq 'slow') { for (my $o = 0; $o < length $part; $o += 100000) { print $s substr $part, $o, 100000; select undef, undef, undef, 0.1 } } else { print $s $part }
    exit }
EOF
perl "$root/server.pl" "$root/rt.tar.xz" "$root" & server=$!
for _ in $(seq 1 40); do [ -s "$root/port" ] && break; sleep 0.25; done
base="http://127.0.0.1:$(cat "$root/port")"

# fresh <name>: a Mac where TwoFly never ran. go <path or URL> [NAME=VALUE ...]: one start; sets CODE and SECS. start: becomes the launcher
fresh() { S="$root/$1/support"; L="$root/$1/logs"; mkdir -p "$root/$1/home" "$L"; : >"$root/requests.txt"; note ""; note "--- $2"; }
start() {
    local url="$1"; shift
    case "$url" in http*) ;; *) url="$base/$url" ;; esac
    exec env -i HOME="$(dirname "$L")/home" PATH=/usr/bin:/bin:/usr/sbin:/sbin TMPDIR="${TMPDIR:-/tmp/}" USER="$(id -un)" LANG=en_US.UTF-8 \
        TWOFLY_MAC_SUPPORT="$S" TWOFLY_MAC_LOGS="$L" TWOFLY_MAC_GAMES="$(dirname "$L")/games" TWOFLY_TESTMODE=1 TWOFLY_TEST_ARCH=arm64 \
        TWOFLY_TEST_MACOS=27.0 TWOFLY_TEST_RUNTIME="t1 $url ${RTSHA:-$sha} $size" "$@" /bin/bash "$app/Contents/MacOS/TwoFly"
}
go() { local t=$SECONDS; ( start "$@" ) >>"$ev/commands.log" 2>&1; CODE=$?; SECS=$((SECONDS - t)); note "      exit code $CODE after $SECS s; $(grep 'message: ' "$L/launcher.log" | tail -1 | cut -d' ' -f3-)"; }
said() { grep 'message: ' "$L/launcher.log" | tail -1 | grep -q "$1"; }
started() { grep -q 'C:\\TwoFly\\TwoFly.exe' "$S/wine-calls" 2>/dev/null; }
whole() { [ -x "$S/runtimes/mach9-t1/wine/bin/wine" ] && cmp "$S/runtimes/mach9-t1/wine/data" "$root/rt/wine/data" && [ "$(ls -A "$S/runtimes")" = mach9-t1 ]; }
asked() { [ "$(tr '\n' ',' <"$root/requests.txt")" = "$1" ]; }

fresh first "a first start, and the second one"
go ok
ok "the runtime is there, TwoFly.exe started" eval '[ $CODE = 0 ] && whole && started && asked "ok 0,"'
go http://127.0.0.1:9/none
ok "the second start works offline, asks nothing, makes nothing again" eval '[ $CODE = 0 ] && [ $SECS -le 4 ] && asked "ok 0," && [ "$(grep -c wineboot "$S/wine-calls")" = 1 ] && [ "$(grep -c "TwoFly.exe" "$S/wine-calls")" = 2 ]'

fresh offline "no internet, then with internet"
go http://127.0.0.1:9/none
ok "no internet: said so, exit code 3, no Wine prefix, TwoFly.exe not started" eval '[ $CODE = 3 ] && said "Check your internet connection" && ! started && [ ! -e "$S/prefix-twofly" ]'
go ok
ok "the next start gets it" eval '[ $CODE = 0 ] && whole && started'

fresh gone "the server does not have the file"
go nothing
ok "said so, exit code 3" eval '[ $CODE = 3 ] && said "not available right now"'

fresh bad "a damaged download"
go bad
ok "said so, exit code 3, nothing kept, not used" eval '[ $CODE = 3 ] && said "arrived damaged" && ! started && [ -z "$(ls -A "$S/runtimes")" ]'
go ok
ok "the next start gets the right one" eval '[ $CODE = 0 ] && whole && started'

fresh cut "the connection breaks halfway"
go cut
ok "goes on by itself where it stopped" eval '[ $CODE = 0 ] && whole && started && [ "$(wc -l <"$root/requests.txt" | tr -d " ")" = 2 ] && [ "$(tail -1 "$root/requests.txt" | cut -d" " -f2)" -gt 1000000 ]'

fresh killed "stopped during the download (the Mac was switched off, or the app was forced to quit)"
start slow >>"$ev/commands.log" 2>&1 & first=$!
for _ in $(seq 1 40); do [ "$(stat -f %z "$S/runtimes/.mach9-t1.download" 2>/dev/null || echo 0)" -gt 1500000 ] && break; sleep 0.25; done
kill -9 "$first" 2>/dev/null; wait "$first" 2>/dev/null; sleep 4
ok "nothing goes on in the background" eval '! pgrep -f "$root/killed|$base/slow"'
go ok
ok "the next start goes on where it stopped" eval '[ $CODE = 0 ] && whole && started && [ "$(tail -1 "$root/requests.txt" | cut -d" " -f2)" -gt 1000000 ]'

fresh garbage "what an earlier start left is not the beginning of the file"
mkdir -p "$S/runtimes"; head -c 3000000 /dev/zero >"$S/runtimes/.mach9-t1.download"
go ok
ok "once more from the beginning, in the same start" eval '[ $CODE = 0 ] && whole && started && asked "ok 3000000,ok 0,"'

fresh closed "the player closes the window during the download"
start slow >>"$ev/commands.log" 2>&1 & first=$!
for _ in $(seq 1 40); do [ "$(stat -f %z "$S/runtimes/.mach9-t1.download" 2>/dev/null || echo 0)" -gt 1500000 ] && break; sleep 0.25; done
: >"$S/progress.closed"
wait "$first"; CODE=$?
ok "TwoFly stops, without a message" eval '[ $CODE = 0 ] && ! started && ! grep -q "message: " "$L/launcher.log" && ! pgrep -f "$base/slow"'
go ok
ok "the next start goes on" eval '[ $CODE = 0 ] && whole && started && [ "$(tail -1 "$root/requests.txt" | cut -d" " -f2)" -gt 1000000 ]'

fresh twice "two starts at the same time"
start slow >>"$ev/commands.log" 2>&1 & first=$!
sleep 1; start slow >>"$ev/commands.log" 2>&1 & second=$!
wait "$first"; c1=$?; wait "$second"; c2=$?
ok "one download, one prefix, both start" eval '[ $c1/$c2 = 0/0 ] && whole && asked "slow 0," && [ "$(grep -c wineboot "$S/wine-calls")/$(grep -c "TwoFly.exe" "$S/wine-calls")" = 1/2 ]'

fresh again "TwoFly.exe updates itself and asks for a new start"
cat >"$root/again-wine" <<'EOF'
[ "$1" = 'C:\TwoFly\TwoFly.exe' ] && [ -z "${TWOFLY_SELFUPDATED:-}" ] && { f="${TWOFLY_MAC_RESTART#Z:}"; echo 9.9.9 >"${f//\\//}"; echo new >TwoFly.exe; }
echo "selfupdated=${TWOFLY_SELFUPDATED:-} tab=${TWOFLY_TAB:-} $*" >>"$WINEPREFIX/../starts"
EOF
go ok; cat "$root/again-wine" >>"$S/runtimes/mach9-t1/wine/bin/wine"; rm -f "$S/starts"
go ok TWOFLY_TAB=host
ok "the launcher starts it once more, with what it was started with, and not in a loop" eval '[ $CODE = 0 ] && [ "$(grep -c "TwoFly.exe" "$S/starts")" = 2 ] && [ "$(grep -c "selfupdated=1 tab=host" "$S/starts")" = 1 ] && [ ! -e "$S/prereqs/restart" ] && [ "$(cat "$S/prefix-twofly/drive_c/TwoFly/TwoFly.exe")" = new ]'

# A small disk of its own for the two ways it can be full
disk() { rm -f "$root/$1.dmg"; for _ in 1 2 3; do hdiutil create -quiet -size "$2" -fs HFS+ -volname "twofly-$1" "$root/$1.dmg" && break; sleep 2; done
    mkdir -p "$root/$1-disk"; hdiutil attach -quiet -nobrowse -mountpoint "$root/$1-disk" "$root/$1.dmg"; }
fresh full "a disk that is too full from the start"
if disk full 60m; then
    S="$root/full-disk/support"; mkdir -p "$S"
    go ok
    ok "said so before downloading anything, exit code 3" eval '[ $CODE = 3 ] && said "not enough free space" && asked ""'
    hdiutil detach -quiet -force "$root/full-disk"
else note "SKIP  no disk image here"; fi
fresh fills "a disk that fills up during the download"
if disk fills 160m; then
    S="$root/fills-disk/support"; mkdir -p "$S"
    start slow >>"$ev/commands.log" 2>&1 & first=$!
    sleep 2; dd if=/dev/zero of="$root/fills-disk/other" bs=1m >/dev/null 2>&1
    wait "$first"; CODE=$?
    ok "said so, exit code 3, not started" eval '[ $CODE = 3 ] && said "not enough free space" && ! started'
    rm -f "$root/fills-disk/other"
    go ok
    ok "with room again: it works" eval '[ $CODE = 0 ] && whole && started'
    hdiutil detach -quiet -force "$root/fills-disk"
else note "SKIP  no disk image here"; fi

# The window itself: a picture of the screen (best effort)
fresh window "the window"
start slow TWOFLY_TEST_WINDOW=1 >>"$ev/commands.log" 2>&1 & first=$!
sleep 4; screencapture -x "$ev/first-start.png" >>"$ev/commands.log" 2>&1
wait "$first"; CODE=$?
ok "with the window: the same start" eval '[ $CODE = 0 ] && whole && started'
sleep 3
ok "the window is gone" eval '! pgrep -f "$S/progress"'

kill "$server" 2>/dev/null
mkdir -p "$ev/runtime-logs"; for d in "$root"/*/logs; do cp "$d/launcher.log" "$ev/runtime-logs/$(basename "$(dirname "$d")").log" 2>/dev/null; cat "$d/gamesmac.log" >>"$ev/runtime-logs/$(basename "$(dirname "$d")").log" 2>/dev/null; done
note ""; note "$n checks"
if [ "$failed" = 0 ]; then note "RESULT: all checks passed"; else note "RESULT: some checks FAILED"; fi
rm -rf "$root"
exit "$failed"
