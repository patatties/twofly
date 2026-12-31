# TwoFly for macOS

TwoFly is a Windows program. On a Mac it runs with [Mach9](https://github.com/athei/mach9), a [Wine](https://www.winehq.org) for
Apple Silicon, and so do the Windows games it starts. `TwoFly.app.zip` holds one small app, `TwoFly.app`: the released `TwoFly.exe`
and a launcher. The first start downloads Mach9 (once, about 115 MB). Nothing else to install, no Rosetta 2.

**TwoFly needs a Mac with Apple Silicon (M1 or newer) and macOS 27 or newer.** On an older macOS a double-click gives macOS's own
message about that (`LSMinimumSystemVersion`); the launcher checks both too, and closes without installing or making anything.
TwoFly.app 0.6.3 and older has its own x86_64 Wine and keeps working on older versions of macOS: do not replace it there.

TwoFly does not contain, ship or download any games: you bring your own Windows game folders.

## Install

1. Download `TwoFly.app.zip`. Safari unpacks it by itself into **TwoFly** (else double-click the zip). Drag TwoFly to
   **Applications**. (It also runs straight from Downloads.)
2. The first time, macOS blocks the app, because it is not signed with an Apple Developer ID:
   - **Right-click** (or Control-click) TwoFly in Applications, choose **Open**, then **Open** again.
     On macOS 15 and newer: try to open it once, then go to **System Settings > Privacy & Security** and click
     **Open Anyway** next to "TwoFly was blocked".
   - Or in Terminal: `xattr -dr com.apple.quarantine /Applications/TwoFly.app`

## First start

A small window shows what the first start does: it downloads Mach9 (about 115 MB) from its makers' release on GitHub, checks its size and
SHA-256, unpacks it, and sets up a Windows environment for TwoFly (a Wine prefix). On a fast connection that takes about a minute, and
it needs about 2 GB of disk space. TwoFly then opens by itself, with a Finder window on your games folder. Every next start is quick,
silent and works offline.

| What goes wrong | What TwoFly does |
| --- | --- |
| No internet, or the connection breaks | tries again, then says so; the next start goes on where the download stopped |
| Not enough disk space | says so, before the download when it can |
| The download is damaged | never uses it, says so, and the next start downloads it again |
| You close the window, or the Mac is switched off | stops; the next start goes on |

**One Mach9 for everything.** It is in `~/Library/Application Support/TwoFly/runtimes/mach9-<version>`, as its makers released and
signed it; TwoFly changes nothing in it. The Mac apps of the games ask for a version by name, and use this one when it is the
same: it is on your Mac only once. When a game later asks for a newer Mach9, that comes next to it at the next PLAY of that game, and
TwoFly itself stays on its own until a new TwoFly.app names the newer one. TwoFly does not delete older ones by itself.

**Coming from TwoFly.app 0.6.3 or older.** Replace the app. Your games, settings, link and favorites stay: the settings are in Documents and
the new app takes over the games folder. The Windows environment of the older app (`~/Library/Application Support/TwoFly/prefix`) is not
used, changed or deleted; the MAC tab says how big it is, and you may delete that folder yourself.

## The MAC tab

On a Mac TwoFly has an extra tab, **MAC**, with everything it needs on this Mac and what it put there:

| Item | INSTALL | UNDO |
| --- | --- | --- |
| **Mach9** (the Wine that TwoFly and the games run on) | TwoFly gets it by itself | - |
| **Windows environment** (the Wine prefix, `~/Library/Application Support/TwoFly/prefix-twofly`) | TwoFly sets it up by itself | **REMOVE**, after a confirmation: it goes when TwoFly closes (after games started from it have ended); **KEEP** cancels. The next start sets it up again |
| **Steam for Windows** (optional, for Steam lobbies; LAN and direct IP work without it) | downloads Valve's installer, checks its pinned SHA-256 and runs it silently in the prefix | only when TwoFly installed it; asks first, and games installed through that Steam go too |
| **From the older TwoFly.app** (only when that left something here) | - | - (only its size; TwoFly leaves it alone) |

While Steam for Windows is not set up, JOIN and HOST say so in one line, and the MAC tab has a dot. GAMES does not:
LAN and offline play work without Steam.

**What was here before.** At its first start (before it changes anything) TwoFly writes down what is already on this
Mac in `~/Library/Application Support/TwoFly/prereqs-twofly.state`, and later what it installed itself. UNDO only removes
what TwoFly installed: a Steam that was already there stays, and so does a Steam you installed in the
prefix yourself. A prefix without `prereqs-twofly.state` counts everything in it as already there. The buttons never touch `~/Documents/My Games/TwoFly` or `~/Games/TwoFly`.

`prereqs-twofly.state` (key=value): `init_done`, `prefix.existed_before`, `prefix.remove_pending`, `steam.existed_before`,
`steam.installed_by_us`, `steam.installed_at`, `steam.last_error`, `runtime.size`, `older.size`, and a few timestamps. When the prefix is
removed, Steam went with it: `steam.*` starts over for the new prefix.

How the Windows exe asks the Mac: through files and a watcher. The launcher runs `Contents/Resources/mac/macprereqs.sh watch <pid>` next to TwoFly.exe. In
`~/Library/Application Support/TwoFly/prereqs` TwoFly.exe reads `status.txt` (written only by the helper) and writes
`requests/<id>.req` with one line (`refresh`, `install <item>`, `undo <item>`, `keep <item>`); the watcher runs the
helper, writes `<id>.log`, rewrites `status.txt` and then `<id>.done` (`exit=<code>`, `message=<text>`), and touches
`watcher.alive` every 2 s. Without a fresh `watcher.alive` the tab says the helper is not running. Requests left from
an earlier session are dropped, not run. Everything goes to `~/Library/Logs/TwoFly/launcher.log` too.

Helper test switches (only with `TWOFLY_PREREQ_TEST=1`): `TWOFLY_PREREQ_FAKE_STEAM_RUN=1` (a fake `steam.exe` instead of running the installer),
`TWOFLY_PREREQ_STEAM_URL` and `TWOFLY_PREREQ_STEAM_SHA256` (another installer and pin). `macos/test-prereqs.sh` tests
the helper with these; `macos/smoke-test.sh` with `TWOFLY_SMOKE_PREREQS=1` tests the tab, its requests and the
reminders in the real app.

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
Rosetta), as TwoFly itself. The app and TwoFly share the runtime, its
prefix and the CD key copy below, so it does not matter which one starts the game first.

- On a Mac that fits the package (Apple Silicon, at least the macOS it names: 27 for Mach9) the game's card on GAMES
  says `Apple Silicon`, and PLAY, HOST and JOIN start it on that runtime with the same arguments as always. There is
  no second card. With an older macOS nothing changes: the game keeps the usual route.
- The game uses the runtime that TwoFly runs on when that is the version its package names. Another version is downloaded
  once at the first PLAY (checked by SHA-256) into `~/Library/Application Support/TwoFly/runtimes`; the bar under the tabs shows the
  progress. The games have their own Windows environment, apart from TwoFly's: `~/Library/Application Support/TwoFly/prefix-mach9`, with the same `C:\TwoFly\Games`. Documents is
  the Mac's own in both, so `My Games` (settings, saves, logs) is shared. When that prefix has no CD key yet, the helper
  (and the app) copies the one of the older TwoFly.app's prefix into it, so the player is not asked again; the key is never logged.
- In a LAN PARTY TwoFly puts the key of this Mac in the game's `cdkey.dat` in `My Games`, as on Windows. That works although the
  game runs in another prefix: the file is the same one in both, and Wine's DPAPI goes by the user name, not by the prefix. The game takes
  that key before one in the registry of its prefix. The party's tunnel is on `127.0.0.1`, which all prefixes share.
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

How it works: `TwoFly.exe` stays open in its own prefix while a game runs in the prefix of the games, which the helper follows until
its last program has ended. The launcher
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
| The Windows environment ("C:" drive) | `~/Library/Application Support/TwoFly/prefix-twofly` |
| TwoFly.exe (updates itself there, as on Windows) | `~/Library/Application Support/TwoFly/prefix-twofly/drive_c/TwoFly` |
| Launcher and Wine messages | `~/Library/Logs/TwoFly/launcher.log` |
| What was here before TwoFly, and what it installed (MAC tab) | `~/Library/Application Support/TwoFly/prereqs-twofly.state` |
| Mach9, and the Windows environment of the games | `~/Library/Application Support/TwoFly/runtimes`, `.../prefix-mach9` |
| GamesMac helper and game output | `~/Library/Logs/TwoFly/gamesmac.log`, `gamesmac-<package>.log` |

To remove what TwoFly put on this Mac: on the MAC tab UNDO the Steam it installed and REMOVE the Windows environment,
close TwoFly, then delete TwoFly.app and `~/Library/Application Support/TwoFly` (or, to start over completely, quit
TwoFly and delete that folder). Your games and your settings in Documents stay.

## How it works

`TwoFly.app/Contents/MacOS/TwoFly` is a small script. It:

1. checks that this is an Apple Silicon Mac (`sysctl hw.optional.arm64`, exit code 7) with macOS 27 or newer (exit code 8); if not, it
   shows a message and closes;
2. gets Mach9 on the first start (`gamesmac.sh runtime`, the same code that gets a runtime for a game; exit code 3 when that fails) and
   creates the Wine prefix `prefix-twofly` (`wineboot --init`; `--update` when a new TwoFly.app names another Mach9);
3. copies `TwoFly.exe` from the app into `C:\TwoFly` when the app brings a different exe than last time (a new TwoFly.app).
   In between TwoFly updates its own exe there at every start, exactly like on Windows;
4. links `C:\TwoFly\Games` to the folder picked on SETTINGS; without one, to the `Games` folder next to `TwoFly.app`, the shared Windows
   OneDrive games folder, or `~/Games/TwoFly`. A move that was cut off is finished before that;
5. runs `C:\TwoFly\TwoFly.exe` with `WINEDEBUG=-all` and passes on any arguments given to the app, for example
   `open -a TwoFly --args <arguments>`. After an update of itself TwoFly.exe makes the file in `TWOFLY_MAC_RESTART` and ends, and
   the launcher opens the app again: macOS gives the icon in the Dock and the front only to the first program with a window that
   the launcher starts (so the window of the first start is started by a subshell that has ended).

The `TWOFLY_*` test switches from the main [README](../README.md) work on a Mac too; a value that is a macOS path
(`/Users/...`) is turned into the Windows path for TwoFly.

`TWOFLY_TESTMODE=1` also means: no messages, no window of the first start (unless `TWOFLY_TEST_WINDOW=1`) and no Finder window. With
it, `TWOFLY_TEST_ARCH=x86_64` and `TWOFLY_TEST_MACOS=26.4` stand in for a Mac that is not supported, and
`TWOFLY_TEST_RUNTIME="<tag> <URL> <SHA-256> <size>"` for Mach9.

Mach9 v0.8.1 is pinned at the top of `macos/TwoFly.sh`: its URL, SHA-256
`8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25` and size. Take the version that the games' packages name, so that it
stays one download. It must stay outside the app: signing it again breaks its loader. Its licenses, and where to get the source, are in
`wine/wine.app/Contents/SharedSupport/wine/share/licenses`; see also `TwoFly.app/Contents/Resources/NOTICE`.

The app before this one (0.6.3) had an x86_64 Wine 11.23 with a patched `wow64cpu.dll`, DXVK and MoltenVK in it, for Rosetta 2; its
sources are in the tag `v0.6.3`. `TwoFly.exe` updates itself in that app too, so it must keep working there.

## Known limits

- **Steam**: Steam lobbies (hosting and joining through Steam, the Steam column on JOIN) need the Windows Steam client
  running in the same Wine prefix; the macOS Steam app does not count. LAN and direct-IP play do not need Steam.
  INSTALL on the MAC tab puts it there. Valve's installer is pinned by SHA-256 (`macos/macprereqs.sh`); when Valve
  changes it, INSTALL refuses with a message until TwoFly is updated. Steam updates itself inside the prefix after that.
- **Games**: every game runs in Wine. Whether a game works on a Mac depends on Wine, not on TwoFly; the
  [Wine AppDB](https://appdb.winehq.org) is a good place to look. Games using DirectX 10/11/12 or anti-cheat are the
  most likely to have trouble.
- The star of favorites on JOIN shows as an empty box: Wine's own fonts have no star.
- **Not notarized**: there is no Apple Developer ID, so the first start needs the Gatekeeper step above, and again
  after installing a new TwoFly.app.
- Tested automatically on GitHub's macOS 27 runner (Apple Silicon): the zip, the app bundle, the first and a second start, the MAC tab,
  the helper, and TwoFly's own screenshots of its window. Not with real games.

## Build

On a Mac (or GitHub Actions, `.github/workflows/macos-dmg.yml`):

    macos/fetch-twofly.sh latest build/exe      # the released TwoFly.exe, checked against twofly-manifest.txt
    macos/build-exe.sh build/exe                # or: TwoFly.exe from these sources (llvm-mingw, version X.Y.Z-dev)
    macos/build-app.sh build/exe build          # -> build/TwoFly.app.zip
    macos/smoke-test.sh build/TwoFly.app.zip build/evidence      # needs macOS 27
    macos/test-runtime.sh build/evidence        # the first start and what can go wrong with it, with a made-up runtime
