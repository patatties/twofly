# TwoFly for macOS

TwoFly is a Windows program. On a Mac it runs with [Wine](https://www.winehq.org), and so do the Windows games it
starts. `TwoFly.dmg` has everything in one app: the released `TwoFly.exe` and a Wine to run it. Nothing else to
install.

TwoFly does not contain, ship or download any games: you bring your own Windows game folders.

## Install

1. Open `TwoFly.dmg` and drag **TwoFly** onto **Applications**.
2. The first time, macOS blocks the app, because it is not signed with an Apple Developer ID:
   - **Right-click** (or Control-click) TwoFly in Applications, choose **Open**, then **Open** again.
     On macOS 15 and newer: try to open it once, then go to **System Settings > Privacy & Security** and click
     **Open Anyway** next to "TwoFly was blocked".
   - Or in Terminal: `xattr -dr com.apple.quarantine /Applications/TwoFly.app`
3. On an Apple Silicon Mac (M1 and newer) Wine needs **Rosetta 2**. If it is missing TwoFly offers to install it
   (macOS asks for your password).

## First start

The first start sets up a Windows environment for TwoFly (a Wine prefix). That takes about a minute; a message says so
and TwoFly opens by itself when it is ready. A Finder window opens on your games folder. Every next start is quick
and silent.

## Where your games go

Put your Windows game folders in **`~/Games/TwoFly`** (the folder `Games` in your home folder, then `TwoFly`), one
folder per game, for example:

    ~/Games/TwoFly/CoD4 MW Online/CoD4 MW Online.exe

TwoFly looks two folders deep, and each game becomes a card on GAMES. After adding a game while TwoFly is open,
**CHECK FOR UPDATES** (or F5) looks again right away.

## Where TwoFly keeps things

| What | Where |
| --- | --- |
| Settings, favorites, logs, cache (`twofly.ini`, `favorites.txt`, ...) | `~/Documents/My Games/TwoFly` |
| The Windows environment ("C:" drive) | `~/Library/Application Support/TwoFly/prefix` |
| TwoFly.exe (updates itself there, as on Windows) | `~/Library/Application Support/TwoFly/prefix/drive_c/TwoFly` |
| Launcher and Wine messages | `~/Library/Logs/TwoFly/launcher.log` |

To start over completely, quit TwoFly and delete `~/Library/Application Support/TwoFly`. Your games and your settings in
Documents stay.

## How it works

`TwoFly.app/Contents/MacOS/TwoFly` is a small script. It:

1. picks the Wine for this Mac: the bundled x86_64 Wine runs natively on Intel and through Rosetta 2 on Apple Silicon;
2. creates the Wine prefix on the first start (`wineboot --init`);
3. copies `TwoFly.exe` from the app into `C:\TwoFly` when the app brings a different exe than last time (a new dmg).
   In between TwoFly updates its own exe there at every start, exactly like on Windows;
4. links `C:\TwoFly\Games` to `~/Games/TwoFly`;
5. runs `C:\TwoFly\TwoFly.exe` with `WINEDEBUG=-all` and passes on any arguments given to the app, for example
   `open -a TwoFly --args <arguments>`.

The `TWOFLY_*` test switches from the main [README](../README.md) work on a Mac too; a value that is a macOS path
(`/Users/...`) is turned into the Windows path for TwoFly.

Bundled Wine: Gcenx's macOS build of **Wine Devel 11.23** (upstream Wine, x86_64 with WoW64 for 32-bit programs,
with GStreamer), [release](https://github.com/Gcenx/macOS_Wine_builds/releases/tag/11.23), SHA-256
`65b8b5c9a3efce2c9048e3f1210d2e16800266fd641b4ed608a74332fad23a40`. Wine Stable 11.0 was tried first, but setting up
its prefix hangs on Intel Macs with macOS 15. Wine is free software under the GNU LGPL 2.1 or
later; the license, the authors and where to get the source are in `TwoFly.app/Contents/Resources/NOTICE` and
`wine-licenses`.

## Known limits

- **Steam**: Steam lobbies (hosting and joining through Steam, the Steam column on JOIN) need the Windows Steam client
  running in the same Wine prefix; the macOS Steam app does not count. LAN and direct-IP play do not need Steam.
- **Games**: every game runs in Wine. Whether a game works on a Mac depends on Wine, not on TwoFly; the
  [Wine AppDB](https://appdb.winehq.org) is a good place to look. Games using DirectX 10/11/12 or anti-cheat are the
  most likely to have trouble.
- **Apple Silicon** runs Wine through Rosetta 2. Apple has announced that Rosetta 2 stays fully available up to
  macOS 27 and is limited after that; a later TwoFly.dmg may then need a native arm64 Wine.
- The star of favorites on JOIN shows as an empty box: Wine's own fonts have no star.
- **Not notarized**: there is no Apple Developer ID, so the first start needs the Gatekeeper step above, and again
  after installing a new TwoFly.dmg.
- Tested automatically on GitHub's macOS runners (Apple Silicon with Rosetta 2, and Intel): the dmg, the app bundle,
  the first and a second start, and TwoFly's own screenshot of its window. Not tested on a real Mac with real games.

## Build

On a Mac (or GitHub Actions, `.github/workflows/macos-dmg.yml`):

    macos/fetch-twofly.sh latest build/exe      # the released TwoFly.exe, checked against twofly-manifest.txt
    macos/build-dmg.sh build/exe build           # -> build/TwoFly.dmg
    macos/smoke-test.sh build/TwoFly.dmg build/evidence
