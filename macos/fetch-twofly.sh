#!/bin/bash
# Downloads the released TwoFly.exe and checks it against the release's twofly-manifest.txt.
#   macos/fetch-twofly.sh <latest|vX.Y.Z> <out dir>
# Writes <out dir>/TwoFly.exe, <out dir>/twofly-manifest.txt and <out dir>/version (the exe's version).
# TwoFly.app always carries an exe that was really released: same SHA-256 and size as the manifest's launcher line.
set -euo pipefail

tag="${1:-latest}"
out="${2:?out dir}"
repo="patatties/twofly"
if [[ ! "$tag" =~ ^(latest|v[0-9]+\.[0-9]+\.[0-9]+)$ ]]; then
    echo "fetch-twofly: tag must be 'latest' or vX.Y.Z, not '$tag'" >&2
    exit 1
fi
if [ "$tag" = latest ]; then base="https://github.com/$repo/releases/latest/download"
else base="https://github.com/$repo/releases/download/$tag"; fi

mkdir -p "$out"
curl -fsSL --retry 3 -o "$out/twofly-manifest.txt" "$base/twofly-manifest.txt"
curl -fsSL --retry 3 -o "$out/TwoFly.exe" "$base/TwoFly.exe"

# launcher X.Y.Z <sha256> <size> TwoFly.exe
read -r _ version sha size name < <(grep '^launcher ' "$out/twofly-manifest.txt" | head -n 1)
if [ "${name:-}" != TwoFly.exe ] || [ -z "${sha:-}" ]; then
    echo "fetch-twofly: no 'launcher' line for TwoFly.exe in the manifest" >&2
    exit 1
fi
got_sha="$(shasum -a 256 "$out/TwoFly.exe" | cut -d' ' -f1)"
got_size="$(wc -c <"$out/TwoFly.exe" | tr -d ' ')"
if [ "$got_sha" != "$sha" ] || [ "$got_size" != "$size" ]; then
    echo "fetch-twofly: TwoFly.exe does not match the manifest (sha $got_sha size $got_size, expected $sha $size)" >&2
    exit 1
fi
if [ "$tag" != latest ] && [ "v$version" != "$tag" ]; then
    echo "fetch-twofly: release $tag carries version $version" >&2
    exit 1
fi
printf '%s\n' "$version" >"$out/version"
printf '%s\n' "$sha" >"$out/TwoFly.exe.sha256"
echo "fetch-twofly: TwoFly.exe $version from $base, sha256 $sha, $size bytes"
