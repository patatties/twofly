#!/bin/bash
# Temporary: which Direct3D 9 runs on the pinned Wine + MoltenVK? dxvk-probe.sh <dir with patched builds> <evidence>
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; mac="$here/.."
patched="$(cd "$1" && pwd)"; mkdir -p "$2"; ev="$(cd "$2" && pwd)"
w="$(mktemp -d)"
limit() { local s="$1"; shift; perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$s" "$@"; }
fetch() { curl -fsSL --retry 3 -o "$2" "$1"; [ "$(shasum -a 256 "$2" | cut -d' ' -f1)" = "$3" ] || { echo "hash of $1"; exit 1; }; }
eval "$(grep -E '^WINE_(URL|SHA256)=' "$mac/build-dmg.sh")"
eval "$(grep -E '^LLVM_MINGW_(TAG|URL|SHA256)=' "$mac/build-exe.sh")"
fetch "$WINE_URL" "$w/wine.tar.xz" "$WINE_SHA256"; mkdir "$w/wine" && tar -xJf "$w/wine.tar.xz" -C "$w/wine"
wine="$(find "$w/wine" -maxdepth 5 -type d -path '*/Contents/Resources/wine' | head -1)"
fetch "$LLVM_MINGW_URL" "$w/m.tar.xz" "$LLVM_MINGW_SHA256"; mkdir "$w/m" && tar -xJf "$w/m.tar.xz" -C "$w/m" --strip-components 1
"$w/m/bin/i686-w64-mingw32-clang++" -std=c++17 -O2 -static -s "$here/d3d9test.cpp" -o "$w/d3d9test.exe" -ld3d9 -luser32 || exit 1
mkdir "$w/dl"
fetch https://github.com/doitsujin/dxvk/releases/download/v3.2.1/dxvk-3.2.1.tar.gz "$w/dl/a.tgz" 18798917339c189a6b310f7f72a52fb85bbffc3b2c947b7934b5d271e522405c
fetch https://github.com/Gcenx/DXVK-macOS/releases/download/v1.10.3-20230507/dxvk-macOS-async-v1.10.3-20230507.tar.gz "$w/dl/b.tgz" f67d99d0a8eeedd7d406b283a3df9f939b5965acb00efcb33d0c6235c195a516
tar -xzf "$w/dl/a.tgz" -C "$w/dl"; tar -xzf "$w/dl/b.tgz" -C "$w/dl"
sysctl -n machdep.cpu.brand_string; system_profiler SPDisplaysDataType 2>&1 | tee "$ev/gpu.txt"
export WINEPREFIX="$w/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d"
export VK_ICD_FILENAMES="$wine/share/vulkan/icd.d/MoltenVK_icd.json"; export VK_DRIVER_FILES="$VK_ICD_FILENAMES"
export MVK_CONFIG_LOG_LEVEL=3 DXVK_LOG_LEVEL=info DXVK_LOG_PATH=none
limit 300 "$wine/bin/wine" wineboot --init >"$ev/wineboot.txt" 2>&1; "$wine/bin/wineserver" -w
sys="$WINEPREFIX/drive_c/windows/syswow64"; ls -la "$WINEPREFIX/drive_c/windows" | tee "$ev/layout.txt"
ls -la "$sys"/{d3d9,d3d8,dxgi,d3d11,d3d10core}.dll "$WINEPREFIX"/drive_c/windows/system32/{d3d9,dxgi,d3d11,d3d10core}.dll | tee -a "$ev/layout.txt"
cp "$sys/d3d9.dll" "$w/builtin-d3d9.dll"
run() {  # run <name> <d3d9.dll or ""> <override> [VAR=v ...]
    local name="$1" dll="$2" ov="$3"; shift 3
    cp "${dll:-$w/builtin-d3d9.dll}" "$sys/d3d9.dll"
    echo "=== $name"
    ( cd "$w"; env WINEDLLOVERRIDES="winemenubuilder.exe=d;d3d9=$ov" "$@" perl -e 'alarm shift @ARGV; exec @ARGV' 45 "$wine/bin/wine" "$w/d3d9test.exe" --seconds 6 >"$ev/$name.txt" 2>&1 )
    echo "exit $?" | tee -a "$ev/$name.txt"
    grep -aE 'D3D9TEST|^adapter|d3d9.dll:|pixels|err:|Skipping|equired|not support' "$ev/$name.txt" | head -40
    limit 15 "$wine/bin/wineserver" -k; limit 15 "$wine/bin/wineserver" -w
}
fetch https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar "$w/dl/m.tar" f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e
tar -xf "$w/dl/m.tar" -C "$w/dl"
new="$w/dl/MoltenVK/MoltenVK/dynamic/dylib/macOS"; ls -la "$new"; cat "$new/MoltenVK_icd.json"; lipo -info "$new/libMoltenVK.dylib"
mvk=(VK_ICD_FILENAMES="$new/MoltenVK_icd.json" VK_DRIVER_FILES="$new/MoltenVK_icd.json")
p="$patched/patched-upstream/d3d9.dll"
if [ "${3:-all}" != dxvk ]; then
run up-noargbuf "$p" n "${mvk[@]}" MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=0
run wined3d-vulkan-noargbuf "" b WINE_D3D_CONFIG=renderer=vulkan "${mvk[@]}" MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=0
fi
if [ "${3:-all}" != wine ]; then
limit 20 "$wine/bin/wine" reg add 'HKCU\Software\Wine\Mac Driver' /v AllowSoftwareRendering /d y /f
run wined3d-gl-software "" b
run gcenx-noargbuf "$patched/patched-gcenx/d3d9.dll" n "${mvk[@]}" MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=0
fi
grep -ah 'MoltenVK version' "$ev"/*.txt | sort | uniq -c
exit 0
