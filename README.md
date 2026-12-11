# TwoFly v2

*Twee vliegen in één klap.* One launcher for a folder full of single-exe multiplayer games:
[cod4-online](https://github.com/patatties/cod4-online), [cod2-online](https://github.com/patatties/cod2-online),
[death-rally-online](https://github.com/patatties/death-rally-online),
[generals-zero-hour-online](https://github.com/patatties/generals-zero-hour-online),
[gta2-online](https://github.com/patatties/gta2-online) and [fifa98-online](https://github.com/patatties/fifa98-online).

The opening screen is a tribute to the TwoFly CD-ROM from the nineties. After "Ik accepteer dit" there are three tabs:

- **GAMES**: every game in the folder, its version against the newest GitHub release, and SPELEN
  (start without the game's own pre-launcher) or Instellingen (open the game's own pre-launcher).
- **JOIN**: the Steam lobbies of all games together, friends first, with a filter per game.
  JOIN starts the right game straight into that lobby.
- **HOST**: pick a game and open it where you host.

TwoFly does not change the games. It starts their exe with the command line each game already understands.

## Use

Put `TwoFly.exe` in the folder with the game exe's (also one level of subfolders is scanned) and start it.
Everything TwoFly writes goes to `Documents\My Games\TwoFly` (logs, cache, the extracted `steam_api.dll`).

## How it works

| Part | File | What |
|---|---|---|
| Window | `src/main.cpp` | Win32, self-drawn, DPI aware. Opening screen, tabs, game cards, lobby list, host panel |
| Games | `src/games.cpp` | Built-in profile per game (exe pattern, repo, Steam lobby tag, play/join/host command lines), folder scan, version from the exe, newest release from the GitHub API (cached 15 min) |
| Steam | `src/steamworker.cpp` | `TwoFly.exe --steam-worker` runs as a child process as Spacewar (AppID 480, like the games), lists the lobbies of every game tag plus friends' lobbies and their "connect" string, and prints them as lines. TwoFly stops it before a game starts and picks it up again when you come back |

Steam lobby tags: `game=cod4online`, `game=cod2online`, `game=death-rally-online`, `game=gta2-online`,
`game=fifa98`, and `gzh_room=1` for Generals (friends' rich presence `-steamJoin <account>`).

Test switches: `TWOFLY_GAMES_DIR=<folder>`, `TWOFLY_TAB=games|join|host`, `TWOFLY_TESTMODE=1` (no focus),
`TWOFLY_SCREENSHOT=<file.bmp>` with `TWOFLY_SCREENSHOT_SECONDS=<n>` (saves the window and exits).

## Build

32-bit, statically linked, with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw):

```
powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-Toolchain <llvm-mingw\bin>]
```

Result: `dist\TwoFly.exe`. `res\steam_api.dll` is Valve's 32-bit Steamworks redistributable, as in the game repos.

## Not yet in the prototype

- Self-update of TwoFly itself (the games keep updating themselves when they start).
- LAN and internet server lists (only Steam lobbies for now).
- Host settings (name, map, password, who may join) inside TwoFly: you choose them in the game for now.
- Joining from the command line is confirmed for CoD2 (`+connect_lobby`); the other games still need a test with a real lobby.
