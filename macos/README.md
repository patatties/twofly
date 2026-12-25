# TwoFly for macOS

TwoFly is a Windows program. On a Mac it runs with [Wine](https://www.winehq.org), and so do the Windows games it
starts. `TwoFly.app.zip` has everything in one app, `TwoFly.app`: the released `TwoFly.exe` and a Wine to run it. Nothing
else to install.

**TwoFly needs a Mac with Apple Silicon (M1 or newer).** Intel Macs are not supported: TwoFly says so and closes, without
installing or making anything.

TwoFly does not contain, ship or download any games: you bring your own Windows game folders.

## Install

1. Download `TwoFly.app.zip`. Safari unpacks it by itself into **TwoFly** (else double-click the zip). Drag TwoFly to
   **Applications**. (It also runs straight from Downloads.)
2. The first time, macOS blocks the app, because it is not signed with an Apple Developer ID:
   - **Right-click** (or Control-click) TwoFly in Applications, choose **Open**, then **Open** again.
     On macOS 15 and newer: try to open it once, then go to **System Settings > Privacy & Security** and click
     **Open Anyway** next to "TwoFly was blocked".
   - Or in Terminal: `xattr -dr com.apple.quarantine /Applications/TwoFly.app`
3. Wine needs **Rosetta 2**. If it is missing TwoFly offers to install it (macOS asks for your password).

## First start

The first start sets up a Windows environment for TwoFly (a Wine prefix). That takes about a minute; a message says so
and TwoFly opens by itself when it is ready. A Finder window opens on your games folder. Every next start is quick
and silent.

## The MAC tab

On a Mac TwoFly has an extra tab, **MAC**, with everything it needs on this Mac and what it put there:

| Item | INSTALL | UNDO |
| --- | --- | --- |
| **Rosetta 2** | when missing; macOS asks for your password | never: Rosetta 2 is part of macOS and cannot be removed safely |
| **Windows environment** (the Wine prefix, `~/Library/Application Support/TwoFly/prefix`) | TwoFly sets it up by itself | **REMOVE**, after a confirmation: it goes when TwoFly closes (after games started from it have ended); **KEEP** cancels. The next start sets it up again |
| **Direct3D 9 speed-up (DXVK)** (from TwoFly.app, nothing is downloaded) | TwoFly turns it on by itself; after an UNDO, or to try again | puts Wine's own `d3d9.dll` back, and it stays off until INSTALL |
| **Steam for Windows** (optional, for Steam lobbies; LAN and direct IP work without it) | downloads Valve's installer, checks its pinned SHA-256 and runs it silently in the prefix | only when TwoFly installed it; asks first, and games installed through that Steam go too |
| **Included in TwoFly.app** (Wine, DXVK, MoltenVK, GStreamer, TwoFly.exe) | - | deleting the app removes it |

While Steam for Windows is not set up, JOIN and HOST say so in one line, and the MAC tab has a dot. GAMES does not:
LAN and offline play work without Steam.

**What was here before.** At its first start (before it changes anything) TwoFly writes down what is already on this
Mac in `~/Library/Application Support/TwoFly/prereqs.state`, and later what it installed itself. UNDO only removes
what TwoFly installed: a Rosetta 2 or a Steam that was already there stays, and so does a Steam you installed in the
prefix yourself. An install from an older TwoFly (a prefix but no `prereqs.state`) counts everything in it as
already there. The buttons never touch `~/Documents/My Games/TwoFly` or `~/Games/TwoFly`.

`prereqs.state` (key=value): `init_done`, `rosetta.existed_before`, `rosetta.installed_by_us`,
`prefix.existed_before`, `prefix.remove_pending`, `steam.existed_before`, `steam.installed_by_us`,
`steam.installed_at`, `steam.last_error`, `dxvk.existed_before`, `dxvk.installed_by_us`, `dxvk.declined` (undone, so
not put back), `dxvk.x32_sha256`, `dxvk.x64_sha256` (the files TwoFly placed), `dxvk.version`, `dxvk.failed_payload`
(these files did not work here), `dxvk.checking` (a check is running, or was cut off), `dxvk.last_error`, and a few timestamps. When the prefix is removed, Steam and DXVK went
with it: `steam.*` and `dxvk.*` start over for the new prefix.

How the Windows exe asks the Mac: through files and a watcher. (Wine 11.23's `start /unix <script>` does run a macOS
script from a Windows program; the smoke test records it. TwoFly does not use it: the script
would run inside Wine's environment, give no exit code or progress back to the exe, and could not do the prefix
removal that has to wait until TwoFly.exe has closed.) The launcher runs `Contents/Resources/mac/macprereqs.sh watch <pid>` next to TwoFly.exe. In
`~/Library/Application Support/TwoFly/prereqs` TwoFly.exe reads `status.txt` (written only by the helper) and writes
`requests/<id>.req` with one line (`refresh`, `install <item>`, `undo <item>`, `keep <item>`); the watcher runs the
helper, writes `<id>.log`, rewrites `status.txt` and then `<id>.done` (`exit=<code>`, `message=<text>`), and touches
`watcher.alive` every 2 s. Without a fresh `watcher.alive` the tab says the helper is not running. Requests left from
an earlier session are dropped, not run. Everything goes to `~/Library/Logs/TwoFly/launcher.log` too.

Helper test switches (only with `TWOFLY_PREREQ_TEST=1`): `TWOFLY_PREREQ_FAKE_ROSETTA=<file>` (exists = installed; installing creates it, `TWOFLY_PREREQ_FAKE_ROSETTA_FAIL=1`
makes that fail), `TWOFLY_PREREQ_FAKE_STEAM_RUN=1` (a fake `steam.exe` instead of running the installer),
`TWOFLY_PREREQ_STEAM_URL` and `TWOFLY_PREREQ_STEAM_SHA256` (another installer and pin), `TWOFLY_PREREQ_DXVK_DIR=<folder>`
(other DXVK files than those in the app) and `TWOFLY_PREREQ_FAKE_DXVK_CHECK=ok|fail` (the outcome of the check) and
`TWOFLY_PREREQ_DXVK_CHECK_SECONDS=<n>` (its time limit, else 45). `macos/test-prereqs.sh` tests
the helper with these; `macos/smoke-test.sh` with `TWOFLY_SMOKE_PREREQS=1` tests the tab, its requests and the
reminders in the real app.

## DXVK

Wine runs Direct3D 9 on Apple's old OpenGL, which is slow. TwoFly therefore runs Direct3D 9 games (such as Call of Duty 2
and 4, and FlatOut 2) through [DXVK](https://github.com/doitsujin/dxvk) (Direct3D on Vulkan) and
[MoltenVK](https://github.com/KhronosGroup/MoltenVK) (Vulkan on Metal). Both are in TwoFly.app. Games using DirectDraw,
Direct3D 8, 10, 11 or OpenGL are not affected.

- At the first start (and once in a prefix from an older TwoFly) the launcher first **checks it on this Mac**:
  `d3d9test.exe` (`macos/tools/d3d9test.cpp`) draws without a visible window and compares pixels, for 45 seconds at most and
  in a throwaway copy of the prefix (`dxvk-check`), so a hanging graphics driver cannot take TwoFly's own Wine with it. Only
  then the 32-bit `d3d9.dll` goes to `C:\windows\syswow64` and the 64-bit one to `C:\windows\system32` of TwoFly's prefix.
  When the check fails, that prefix keeps Wine's own files, the MAC tab says so, and it is tried again only by INSTALL or
  with a newer TwoFly.app.
- A `d3d9.dll` in the prefix that is neither Wine's nor TwoFly's is never touched.
- The launcher sets `WINEDLLOVERRIDES` (`d3d9=n,b`: DXVK when it is there, else Wine's own), `VK_ICD_FILENAMES` and
  `VK_DRIVER_FILES` (the MoltenVK in `Resources/dxvk`), `DXVK_STATE_CACHE_PATH=C:\TwoFly\dxvk-cache` (so nothing is written
  next to a game), `DXVK_LOG_PATH=none` and `DXVK_LOG_LEVEL=error`. Every game started by TwoFly inherits them.
  After a failed check none of these are set, so games run as they did before TwoFly had DXVK.
  `DXVK_HUD=fps` set before starting the app shows DXVK's own counter, a quick way to see that a game uses it.

**Why a patched DXVK 1.10.3.** Released DXVK does not run on a Mac: 1.10.3, 2.7.1 and 3.2.1 all demand Vulkan features Metal
does not have (`geometryShader`, `shaderCullDistance`), and a Direct3D 9 game then stops at its start. Gcenx's macOS build of
DXVK is for Direct3D 10 and 11 only. `macos/build-dxvk.sh` builds the official v1.10.3 sources (commit
`e4fd5e9e8d335e8a2c0814829207cbd421f7e40e`) with `macos/dxvk/dxvk-1.10.3-macos.patch`: those two features become optional
(the Direct3D 9 part works without them), each kind of texture gets its own slot, because MoltenVK 1.4.2 cannot
translate shaders in which two kinds share one, and the push constant size is no longer taken from the offset (the
1.10.3 code has `pushConstSize = m_pushConstOffset` in two places, so a pixel shader with Shader Model 1 or 2 declared
an empty range and its alpha test and fog constants never reached it on MoltenVK; in Call of Duty 2 the leaves stayed
opaque polygons). The build has `d3d9.dll` only.

**Why a second MoltenVK.** The MoltenVK 1.4.0 in the bundled Wine refuses the memory that Wine uses for 32-bit programs.
The official MoltenVK 1.4.2 (`MoltenVK-macos.tar`, SHA-256
`f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e`) accepts it. The Wine in the app is not changed.

## Call of Duty 2 on a Mac

On macOS TwoFly gives CoD2 Online its settings through `TWOFLY_COD2_SETTINGS` (`r_fullscreen=0 com_maxfps=0`):
`r_fullscreen=0` is a borderless fullscreen window instead of exclusive fullscreen (exclusive fullscreen switches the
Mac's panel to 60 Hz), and `com_maxfps=0` means no frame-rate limit. The game's launcher applies them at every start, so
they do not depend on the player's `My Games` folder: a fresh `My Games` or another Mac plays the same. The resolution
stays the player's choice. TwoFly's launcher exports the variable for `TwoFly.exe` and everything it starts, so
`CoD2Online.exe` and the game inherit it.

## GamesMac: games on their own Apple Silicon runtime

A game can come with a Mac app or package in a `GamesMac` folder next to `Games`: CoD2 Online has
`OneDrive/games/GamesMac/Call of Duty 2.app` next to `OneDrive/games/Games/CoD2 Online/` (built by cod2-online, `mac/app`).
Call of Duty 4 has `Call of Duty 4.app` (built by call-of-duty-4-online), which works in the same way.
The app starts the game on its own with a double-click; TwoFly reads the same manifest inside it
(`Contents/Resources/twofly.json`; a plain package folder `GamesMac/<name>/twofly.json` works too). It holds no game files:
it names the Windows game in `Games` (a path relative to the app), the Wine runtime it runs best on, and its settings.
Both run on [Mach9](https://github.com/athei/mach9) (an arm64 Wine with FEX and its own Direct3D 9 on Metal, no
Rosetta), which is several times faster than the bundled Wine on Apple Silicon. The app and TwoFly share the runtime, its
prefix and the CD key copy below, so it does not matter which one starts the game first.

- On a Mac that fits the package (Apple Silicon, at least the macOS it names: 27 for Mach9) the game's card on GAMES
  says `Apple Silicon`, and PLAY, HOST and JOIN start it on that runtime with the same arguments as always. There is
  no second card. With an older macOS nothing changes: the game keeps the usual route.
- The first PLAY downloads the runtime once (Mach9: about 115 MB, checked by SHA-256) into
  `~/Library/Application Support/TwoFly/runtimes`; the bar under the tabs shows the progress. The runtime gets its own
  Windows environment, `~/Library/Application Support/TwoFly/prefix-mach9`, with the same `C:\TwoFly\Games`. Documents is
  the Mac's own in both, so `My Games` (settings, saves, logs) is shared. When that prefix has no CD key yet, the helper
  (and the app) copies the one of TwoFly's own prefix into it, so the player is not asked again; the key is never logged.
- The runtime is a program of its own for macOS: the first time it reads a game in OneDrive (or Downloads, Desktop,
  Documents, iCloud Drive), macOS asks once whether "wine" may access those files. Choose Allow; the bar says so during
  that first start ("If macOS asks about OneDrive, choose Allow"). After Don't Allow, PLAY ends with the reason and
  where to change it (System Settings > Privacy & Security > Files & Folders > wine) instead of failing silently.
- LAN games with Windows players are unchanged: the same game, protocol and ports.
- **The Mac app comes by itself.** When such a game is in the games folder (also right after a download in TwoFly) and no
  package of it is in `GamesMac`, TwoFly gets its Mac app from the latest public release of that game (CoD2 Online:
  `CoD2Online-mac-app.zip` of [cod2-online](https://github.com/patatties/cod2-online/releases), about 14 KB; CoD4:
  `CoD4Online-mac-app.zip` of [call-of-duty-4-online](https://github.com/patatties/call-of-duty-4-online/releases)) and puts it in
  `GamesMac` next to the games folder: `~/Games/GamesMac` for the usual `~/Games/TwoFly`. The card then changes to
  `Apple Silicon` without a restart, and the app also works with a double-click. This happens only with at least the macOS
  the app names; a package that is already there is never replaced (it updates itself). Without internet, or
  when a check fails, nothing is placed, the game keeps the usual route, and TwoFly tries again at its next start.
- **The Mac app goes with its game.** The red trash can on GAMES deletes the game and its `.app` in `GamesMac` (the one whose
  manifest has that game's id, `gamesmac::RemoveApp`). The runtime, the prefixes and other apps stay. The helper does not put
  it back while the game is gone; after a new download it does.
- A newer package comes with the game's own releases (an asset `twofly-mac.json`, listed with its SHA-256 in
  `checksums.txt`), so a new runtime or other settings need neither a new TwoFly.app nor a change in the shared folder.

How it works: `TwoFly.exe` runs in the bundled (Rosetta) Wine and cannot start a native Wine itself. The launcher
links `C:\TwoFly\GamesMac` to the `GamesMac` folder (also when that is not there yet) and runs `Resources/mac/gamesmac.sh` next to `TwoFly.exe`, a helper
that does it in a clean environment. They talk through files in `~/Library/Application Support/TwoFly/gamesmac`:

| File | Who writes it | What |
| --- | --- | --- |
| `alive` | helper, every second | unix time; TwoFly uses a package only while this is at most 10 s old |
| `requests/<id>.req` | TwoFly.exe (via `.tmp`, then renamed) | `version=1`, `id`, `package`, `title`, `what`, `game=Games\...\<name>.exe`, one `arg=` per argument, one `env=NAME=value` per variable, `runtime.name/tag/url/sha256/size/min_macos/arch/wine` |
| `runs/<id>.status` | helper (via `.tmp`, then renamed) | `state` (preparing, downloading, unpacking, setup, starting, running, exited, failed), `text` (for the bar), `message` (why it failed), `progress`, `code` (exit code), `updated` (unix time, at least every 3 s while it runs), `game`, `title`, `what`, `pid` |
| `owners/<pid>` | launcher | the helper stops when none of these is alive and no game runs |

The helper checks a request again as TwoFly checks the manifest (known runtime and source, SHA-256, a game inside
`Games`, no variables that would take Wine or the shell out of its hands), runs the game as
`C:\TwoFly\Games\...` in the runtime's prefix and follows it until that prefix's wineserver ends (a launcher may hand
over to the real game). The game's own output is in `~/Library/Logs/TwoFly/gamesmac-<package>.log`, the helper's in
`gamesmac.log`. TwoFly shows the game in the bar while its status is fresh, refuses UPDATE meanwhile, and puts a game
that still runs back in the bar when TwoFly is opened again.

Getting a Mac app is the helper's work too, not `TwoFly.exe`'s: it knows the real folders, and `curl`, `unzip` and `ditto`
keep the launcher executable and set no quarantine flag. `mac_apps` in `gamesmac.sh` has one line per game: the id in the
manifest, the repo, the release asset and the game's exe in the games folder. Every second the helper looks whether that exe is
there; one try per game and start of TwoFly, in the background, and a new one when the game was gone meanwhile. The zip must be listed with its SHA-256 in the release's
`checksums.txt` and hold exactly one app (no other files, no symlinks, no paths out of it) with a manifest of that game that
fits this Mac. It is unpacked in the helper's own folder and moved into `GamesMac` in one step. `TwoFly.exe` looks every 2 s
whether `GamesMac` changed and then reads it again. What happened is in `gamesmac.log` (`mac app ...`).

## Where your games go

**The `Games` folder next to what you run — just like next to `TwoFly.exe` on Windows.** Put it next to
`TwoFly.app` (for example in the folder where the app is installed); the launcher log says what it chose:

    games folder: .../Games (next to TwoFly.app in ...)

You can pick another folder: **CHANGE...** under GAMES LOCATION on SETTINGS. TwoFly then moves your games and their Mac apps there and
uses that folder from then on, before all others. It gets a `Games` and a `GamesMac` folder in it. An external disk is fine; when it is
not connected TwoFly says so and waits. A folder in OneDrive or iCloud is refused. If you keep a game's Mac app in the Dock, drag it there
again after a move to another disk. Your choice
is in `~/Library/Application Support/TwoFly/games-location`, what the move did in `~/Library/Logs/TwoFly/gamesmac.log`. (How it works:
[README](../README.md#games-location-on-a-mac), `gameslocation.sh`; `macos/test-location.sh <evidence dir>` tests it on a Mac with made-up
games and disk images.)

If you did not pick one and there is no `Games` folder there, TwoFly looks for the shared Windows OneDrive games folder (the `games/Games`
folder that holds the Windows `TwoFly.exe`), and only if that does not exist either it uses the folder of the start before,
or makes `~/Games/TwoFly`.

macOS runs an app that you open straight from Downloads from a temporary, read-only copy with another path every time
(app translocation). TwoFly works there too, but cannot see a `Games` folder next to it: it then uses `~/Games/TwoFly`. Once you
have moved TwoFly.app with Finder, for example to Applications, macOS runs it from its own place.

Put your Windows game folders in that `Games` folder, one folder per game, for example:

    Games/CoD4 MW Online/CoD4 MW Online.exe

TwoFly looks two folders deep, and each game becomes a card on GAMES. After adding a game while TwoFly is open,
**CHECK FOR UPDATES** (or F5) looks again right away. To force another folder, start the app with
`TWOFLY_MAC_GAMES=/path/to/Games`:

    TWOFLY_MAC_GAMES="$HOME/OneDrive/games/Games" /Applications/TwoFly.app/Contents/MacOS/TwoFly

## Where TwoFly keeps things

| What | Where |
| --- | --- |
| Settings, favorites, logs, cache (`twofly.ini`, `favorites.txt`, ...) | `~/Documents/My Games/TwoFly` |
| The Windows environment ("C:" drive) | `~/Library/Application Support/TwoFly/prefix` |
| TwoFly.exe (updates itself there, as on Windows) | `~/Library/Application Support/TwoFly/prefix/drive_c/TwoFly` |
| Launcher and Wine messages | `~/Library/Logs/TwoFly/launcher.log` |
| What was here before TwoFly, and what it installed (MAC tab) | `~/Library/Application Support/TwoFly/prereqs.state` |
| GamesMac runtimes and their Windows environments | `~/Library/Application Support/TwoFly/runtimes`, `.../prefix-<runtime>` |
| GamesMac helper and game output | `~/Library/Logs/TwoFly/gamesmac.log`, `gamesmac-<package>.log` |

To remove what TwoFly put on this Mac: on the MAC tab UNDO the Steam it installed and REMOVE the Windows environment,
close TwoFly, then delete TwoFly.app and `~/Library/Application Support/TwoFly` (or, to start over completely, quit
TwoFly and delete that folder). Your games and your settings in Documents stay.

## How it works

`TwoFly.app/Contents/MacOS/TwoFly` is a small script. It:

1. checks that this is an Apple Silicon Mac (`sysctl hw.optional.arm64`, which is right under Rosetta 2 too); if not, it
   shows a message and closes with exit code 7. The bundled x86_64 Wine runs through Rosetta 2;
2. creates the Wine prefix on the first start (`wineboot --init`);
3. copies `TwoFly.exe` from the app into `C:\TwoFly` when the app brings a different exe than last time (a new TwoFly.app).
   In between TwoFly updates its own exe there at every start, exactly like on Windows;
4. links `C:\TwoFly\Games` to the `Games` folder next to `TwoFly.app`; without one, the shared Windows OneDrive games folder, otherwise `~/Games/TwoFly`;
5. sets up DXVK for Direct3D 9 games, unless it was undone (see [DXVK](#dxvk));
6. runs `C:\TwoFly\TwoFly.exe` with `WINEDEBUG=-all` and passes on any arguments given to the app, for example
   `open -a TwoFly --args <arguments>`.

The `TWOFLY_*` test switches from the main [README](../README.md) work on a Mac too; a value that is a macOS path
(`/Users/...`) is turned into the Windows path for TwoFly.

Bundled Wine: Gcenx's macOS build of **Wine Devel 11.23** (upstream Wine, x86_64 with WoW64 for 32-bit programs,
with GStreamer), [release](https://github.com/Gcenx/macOS_Wine_builds/releases/tag/11.23), SHA-256
`65b8b5c9a3efce2c9048e3f1210d2e16800266fd641b4ed608a74332fad23a40`. Wine is free software under the GNU LGPL 2.1 or
later; the license, the authors and where to get the source are in `TwoFly.app/Contents/Resources/NOTICE` and
`wine-licenses`.

**One Wine file is patched: `wow64cpu.dll` (`macos/build-wow64cpu.sh`).** On Apple Silicon, 32-bit Windows programs
such as TwoFly.exe and most games run inside the 64-bit Wine process under Rosetta 2 (Wine's new WoW64). Rosetta 2 has
a bug there: after a far jump from 32-bit to 64-bit code it sometimes keeps running in 32-bit mode, so the program
crashes at random within seconds of starting (or a thread spins), in `wow64cpu`'s system-call entry
([WineHQ bug 60034](https://bugs.winehq.org/show_bug.cgi?id=60034), 60281, 60494; marked NOTOURBUG). CodeWeavers
works around it in CrossOver 26.3 ("CW HACK 20760") by using `lcall`/`lretq` for those transitions when the CPU
identifies itself as Rosetta 2 (`VirtualApple`). `macos/wine/wow64cpu-rosetta2.patch` is that workaround ported to
Wine 11.23's `dlls/wow64cpu/cpu.c`; `macos/build-wow64cpu.sh` compiles it into `wow64cpu.dll` with llvm-mingw from
the pinned Wine 11.23 source (the patch is also in `wine-licenses/` and the file's SHA-256 in `wow64cpu.sha256`).

## Known limits

- **Steam**: Steam lobbies (hosting and joining through Steam, the Steam column on JOIN) need the Windows Steam client
  running in the same Wine prefix; the macOS Steam app does not count. LAN and direct-IP play do not need Steam.
  INSTALL on the MAC tab puts it there. Valve's installer is pinned by SHA-256 (`macos/macprereqs.sh`); when Valve
  changes it, INSTALL refuses with a message until TwoFly is updated. Steam updates itself inside the prefix after that.
- **Games**: every game runs in Wine. Whether a game works on a Mac depends on Wine, not on TwoFly; the
  [Wine AppDB](https://appdb.winehq.org) is a good place to look. Games using DirectX 10/11/12 or anti-cheat are the
  most likely to have trouble.
- **Apple Silicon** runs Wine through Rosetta 2. Apple has announced that Rosetta 2 stays fully available up to
  macOS 27 and is limited after that; a later TwoFly.app may then need a native arm64 Wine. Games with a GamesMac
  package (see above) already run without Rosetta on macOS 27 and newer.
- **DXVK** is checked automatically on GitHub's virtual Apple Silicon Mac with a small Direct3D 9 program, not with real
  games. How much faster a game gets differs per game and Mac: that virtual Mac has no OpenGL to compare with.
- The star of favorites on JOIN shows as an empty box: Wine's own fonts have no star.
- **Not notarized**: there is no Apple Developer ID, so the first start needs the Gatekeeper step above, and again
  after installing a new TwoFly.app.
- Tested automatically on GitHub's macOS runners (Apple Silicon with Rosetta 2): the zip, the app bundle, the first and
  a second start, Direct3D 9 through DXVK, and TwoFly's own screenshot of its window. Not tested on a real Mac with real games.

## Build

On a Mac (or GitHub Actions, `.github/workflows/macos-dmg.yml`):

    macos/fetch-twofly.sh latest build/exe      # the released TwoFly.exe, checked against twofly-manifest.txt
    macos/build-exe.sh build/exe                # or: TwoFly.exe from these sources (llvm-mingw, version X.Y.Z-dev)
    macos/build-dxvk.sh build/dxvk              # the patched DXVK (also runs on Linux; needs meson, ninja, glslang, mingw-w64)
    DXVK_DIR=build/dxvk macos/build-app.sh build/exe build     # -> build/TwoFly.app.zip
    macos/smoke-test.sh build/TwoFly.app.zip build/evidence
