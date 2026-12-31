# TwoFly v2

*Two flies with one swat.* TwoFly is a tool for LAN parties, and an extension for good old multiplayer games. It finds
games on LAN, Steam and the internet, brings your friends together in one LAN PARTY, hosts and joins without digging
through menus, and keeps your games up to date.

TwoFly does not contain or ship any games: you bring your own (see "Bring your own game"). It knows these
exes when they are in your games folder:
[cod4-online](https://github.com/patatties/cod4-online), [cod2-online](https://github.com/patatties/cod2-online),
[death-rally-online](https://github.com/patatties/death-rally-online),
[generals-zero-hour-online](https://github.com/patatties/generals-zero-hour-online),
[gta2-online](https://github.com/patatties/gta2-online), [fifa98-online](https://github.com/patatties/fifa98-online),
[swat-4-online](https://github.com/patatties/swat-4-online) and
[flatout-2-online](https://github.com/patatties/flatout-2-online) (`FlatOut 2 Online.exe`). Any other exe shows up too,
with only a START button. PKR and Velvet Table are left out on purpose, and stay out until Peter says otherwise (`kLeftOut` in
`src/games.cpp`): no card, no download, no update; their files are left alone.

The opening screen is a tribute to the TwoFly CD-ROM from the nineties. After "I accept" there are four tabs:

- **GAMES**: every game in the folder, its version against the newest GitHub release, PLAY (start without the
  game's own pre-launcher), Settings (open the game's own pre-launcher; SWAT 4 has PLAY EXPANSION for The Stetchkov
  Syndicate and Original for SWAT 4 itself) and UPDATE when an update is ready. Top right, **Tiles / List**
  switches between the cards and a compact one-line-per-game list with the same status and buttons; the choice is
  remembered in `twofly.ini` (`[games] view`). When the cards or rows do not all fit, a scroll bar on the right shows
  where you are and can be dragged; the mouse wheel scrolls too:
  TwoFly then updates the game itself (progress on the card, the game is never started), exactly like the game's
  own updater would (`src/gameupdate.cpp`).
  **CHECK FOR UPDATES** (or F5) looks in the games folder again, reads the installed versions and asks for the
  newest release of every game (the signed list, else GitHub). Next to it: how far it is, then for example "2 updates ready" and
  when that was last asked. It never starts an update, and leaves a game that is being updated alone. A card with a newer release gets an
  amber border and stays where it is. A game whose version TwoFly cannot see (unknown, or only online in OneDrive) is
  named as such, not called up to date. **What's new** is on every card of a game with releases, up to date or not,
  and on an original game folder for its online mod. It shows the changelog as plain text, newest first: with an update
  the new versions come first (and an UPDATE button when TwoFly can do it) and the older ones below them under
  "Already installed"; else all of them, with the installed one marked. When the list does not hold every release it
  says so. It also works without a connection, with what was known last.
  **Check** on a card also asks GitHub about that game and says the result at the bottom of the window. When the check
  finds a newer version that TwoFly can install itself, the button becomes **UPDATE** on the same spot, so it can be
  installed right away; after the update it is Check again. That works for **every** game: TwoFly either installs the
  release itself (GTA2, Death Rally, Generals, CoD4, FIFA 98, SWAT 4, FlatOut 2) or runs the game's own
  updater hidden with its headless update switch (Left 4 Dead 2 and CoD2 `--update-only`; UT2004, R6 Vegas 2 and
  Half-Life `--test --extract-only`; MW2 `--test --dry-run --no-input-capture`), so the game itself never starts.
  TwoFly first
  asks one small signed list for the versions, notes and files of all games together (`src/updates.h`), so a start
  without news costs one request. When that list does not answer or is not right it reads
  GitHub's release feed of each game (`github.com/<owner>/<repo>/releases.atom`, the newest 10 releases with their notes),
  which has no hourly limit, and github.com's `releases/latest` redirect to tell the pre-releases apart. GitHub's API
  (60 questions per hour for one internet connection, shared with the games' own updaters and every PC behind it) is used
  only once per game, for the releases older than the newest 10, and by UPDATE. The button works again after 10 seconds.
  Without a connection the last known versions stay on the cards.
  **Add a private download link** (small, at the bottom of GAMES): for a private link that someone gave you. Paste it once;
  what it offers and you do not have yet then stands behind your own games with a DOWNLOAD button. See "Private download
  link" below.
- **LAN PARTY**: everything of one evening of playing in one place, for friends in the same room or each at home. START A PARTY
  gives a short code; a friend types it and presses JOIN. See "LAN PARTY" below.
- **ONLINE**: one list of the Steam lobbies and public internet servers of others, for all games, with a game filter and a
  source filter (ALL, STEAM, INTERNET, FAVORITES). There is no hosting here. Games on your own network are under LAN PARTY. Every game has its own columns and filters (table below);
  "All" shows the common ones. Menu filters offer the values in the list, a search box looks in names and maps. When
  there are more rows than fit, a scroll bar on the right shows where you are and can be dragged; the mouse wheel
  scrolls the list too.
  Click a column header to sort (again = reverse); friends stay on top unless sorting by FRIEND. Sort and filters are
  kept per game in `twofly.ini` [join.<game>]. While a filter is on, "Clear filters" and "N of M" show at the top
  right; a saved filter the game does not have is ignored. Favourites (button, right-click menu or
  Address... for an ip:port) stay listed with their saved name when they are offline. JOIN starts the right game
  straight into that lobby or server where the game allows it.
- **HOST A GAME**, on LAN PARTY: in a party, a game that goes through it asks for the map, the game type and how many players, and
  HOST opens it to everybody in the party. Without a party, for the other games, or with "Host it without the party" there is the whole
  form, for LAN and Steam, not for public internet servers. The games at the left have a search box above them; when there are more games than fit, the list scrolls with a bar and the mouse wheel.
  Every form starts with
  **Network** (LAN or Steam) and, for Steam, **Who can join** (Everyone, Friends only, Invite only);
  what a game cannot take from TwoFly yet is greyed out with a one-line note. Then only the settings that game
  takes from the command line (name, map, game type, max players, password); HOST starts the game straight into
  hosting. The last choices are kept per game in `host.ini` (not the password). The switches below need the
  game version named; with an older exe TwoFly uses the old command line and says which version is needed.
- **SETTINGS**: TwoFly's own update (check and install, and What's new in TwoFly), the **Games location** (where your
  games are; CHANGE... moves them, see "Games location"), the log folder, an **In-game FPS**
  switch (on by default: a small "60 FPS" counter at the top centre of the screen while a game started by TwoFly is in
  the foreground; counted from Windows' per-process present statistics, nothing is injected into the game), and
  "send debug logs" to the makers' Discord channel (a dialog shows exactly what leaves the computer first).

TwoFly never closes or minimises itself. While a game runs, a bar under the tabs shows which game, how it was
started and for how long; the lists stay live. TwoFly looks every second at the real processes (`src/running.cpp`): the
game itself with its window counts, its launcher only until the game is up, and helpers (Steam, crash handlers, a
browser) never. So a launcher that hands over to the real game or restarts after an update is followed, and the bar
goes away when the game closes, also when something of it stays behind: after 5 seconds, or 20 for a game that still
runs without a window. TwoFly never ends a process for this. **Not running** takes the game off the bar by hand. The
log says which programs came and went and why a game counted as closed. Changing a game's files (UPDATE, INSTALL MOD,
REMOVE MOD) waits until all of its programs are closed, also when the bar is gone.

Put your own games in a `Games` folder next to TwoFly; while there are none, the GAMES tab says so and has a button that
makes and opens that folder. Games that you add while TwoFly is open appear by themselves, and removed ones disappear:
TwoFly watches the folder, looks again when you come back to it, and every hour checks the folder and the newest
releases. An exe that is still being copied waits until it is complete, temporary and backup copies (`.old`, `.new`,
`.bak`, `-old`, ...) are skipped, and a game that is only online in OneDrive is listed without downloading it.

TwoFly starts the exe of a game with the command line it already understands. It changes the files of a game only
when you press UPDATE, INSTALL MOD, REMOVE MOD or the red trash can.

A game goes with the red trash can on its card: see "Deleting a game".

## LAN PARTY

A party needs the private link that you and your friends share (the same one as for downloads, below). Without it the tab says so, and still
shows the games on your own network.

- **The code** is on top, with a button to copy it. The party does not hang on one PC: it stays when the one who started it leaves.
  Leave is at the right, and the code stays in the field to come back with one press. A party on your own network shows up by itself.
- **Open games**: every game that is open, with one JOIN button. If you do not have the game, or the one who hosts has a newer version, TwoFly
  offers to download or update it first, and then joins. When you are playing something else by then, it waits for you to press JOIN.
- **HOST A GAME**: see above. The others see the game as soon as it is really open, with its map and players, until it closes. Only that
  game can be reached, and only by people in the party.
- **Who is here**, and what they play.
- **The pinned line** on top, for the times, the address or what is next. Anybody can change it.
- **The chat** is for everybody in the party, also for who comes later. An amber number on the tab counts the messages that you have not seen.
  The right mouse button on a message copies or pins it. Nothing of this is ever shown inside a game.
- TwoFly finds the way to the others itself. There is nothing to choose; when something is wrong one line says what. Without internet the
  party goes on with everybody on the same network.

- **CD keys**: in a party TwoFly makes sure by itself that no two players have the same key (Call of Duty 2 and Call of Duty 4). When the
  party has a key for your PC, TwoFly puts it in the game in the background, also over another one; the first one that it replaces stays beside
  it, encrypted, as `cdkey.own`. Do you own several copies of a game? HOST A GAME has "CD keys for your guests": type your own keys there once,
  and every guest gets one of them. Yours are kept encrypted on your PC (`partykeys.dat`), hidden until you press
  "Show my keys", and are never in a log, in the chat, on a command line or in "send debug logs".
  It works the same on a Mac. Call of Duty 4 uses the key from its mod 0.6.3; with an older one TwoFly does not ask for a key.

Which games go through the party is in `src/hosted.cpp`, with how each of them is asked what it hosts: Call of Duty 2, Call of Duty 4, Half-Life,
Unreal Tournament 2004 (0.3.2+) and Death Rally (0.6.5+). HOST A GAME starts them with the game already open,
because the others can only join a game that runs. A copy that is too old, and every other game, keeps the way that it had: HOST A GAME has the whole
form for them, and "Also on your network" on LAN PARTY lists what is open there. A game fits when it can join an address with any port and all of its
traffic is one UDP port of the host. The usual LAN and Steam routes outside the party are unchanged.
Old names of tabs still work: `TWOFLY_TAB=join` opens ONLINE and
`TWOFLY_TAB=host` the form.

Text of others is cut to a length, cleaned and only drawn: never a link, a path or part of a command line.

## Bring your own game

Have an original game, from a CD, Steam or GOG? Copy its whole folder into `Games\` next to TwoFly. TwoFly recognizes
it by its files and shows one card for that folder:

| Your own game | What TwoFly does |
|---|---|
| Death Rally (Remedy's free Windows version, also on Steam) | INSTALL MOD, UPDATE, REMOVE MOD, then PLAY, and host and join |
| GTA2 (Rockstar's PC version 9.6) | the same |
| Call of Duty 4, Call of Duty 2, Generals Zero Hour, FIFA 98, SWAT 4, FlatOut 2 | shows the game and starts it. Its online mod cannot be added to a plain folder from TwoFly yet |

**INSTALL MOD** first shows what will happen: the version, size and address of every download, the files that are
added, the files that are replaced, and where the backups go. Nothing changes until you agree.

- INSTALL MOD downloads mod files only, never game files: the mod from its own GitHub release, and for GTA2 also
  [dgVoodoo2](https://github.com/dege-diosg/dgVoodoo2) from its maker Dege. The SHA-256 of each download must be right.
- It does the file steps itself. No downloaded script or program is run, and it never asks for administrator rights: a
  game in `Program Files` that Windows protects has to be copied to a folder of your own first.
- The mod is made for one version of each game. With another version TwoFly says so and changes nothing.
- All or nothing: if a step fails, your files go back to what they were. If the PC stops halfway, TwoFly puts them back
  the next time it looks at that folder.

**REMOVE MOD** puts the folder back as it was before. Good to know:

- Saved games and settings are never touched, so those that the game made after the mod was installed stay.
- A file that someone else changed after the mod was installed is left alone, unless you tick the box in the dialog.
- The backups are in `Documents\My Games\TwoFly\mods`. Without them TwoFly cannot put back a file that the mod replaced
  (Death Rally also keeps the original as `SDL_remedy.dll`).
- A mod that you installed earlier with its own `install.cmd` is recognized, and can be updated and removed as well.

The mod also looks for its own updates when the game starts. `steam_api.dll` in both mods is Valve's, dgVoodoo2 is
Dege's, and the games are Remedy's and Rockstar's; none of them has anything to do with TwoFly.

## Private download link

A private link is something between you and the person who gave it to you; TwoFly comes without one and works the same
without it. With a link:

- A download goes to your games location, `C:\Users\<you>\TwoFly\<game>` unless you change it in SETTINGS. You need no
  `Games` folder for it. Saved games and settings stay where each game keeps them. (On a Mac: `~/Games/TwoFly`.)
- PAUSE, RESUME and CANCEL are on the card. One download at a time, the others wait. A lost connection, closing TwoFly or
  a crash costs little: it goes on by itself, also at the next start.
- Every piece is checked (SHA-256) before it counts, and every file once more as a whole. Files get their real name only
  after that, the exe last, so a half download never looks like a game. A file that is there already is never overwritten.
- When the files are in place the game's normal UPDATE runs once (the game is not started), then PLAY is ready. If that
  update does not work, PLAY is there anyway, with UPDATE next to it.
- The link is kept in `twofly.ini` on your PC only. The TwoFly.exe that someone made for you can bring it: then there is nothing
  to paste, and the first start puts it in `twofly.ini`, so it stays after an update. It is never in a log or in "send debug
  logs". Replace or remove it in SETTINGS; a link that you removed does not come back by itself.

## Deleting a game

Every installed game has a small red trash can: top right on its card, at the end of its row in List. One question first, with
the folder or file and its size; Esc and Enter are CANCEL. Then exactly that game goes:

- Can you download it again with your private link? Then its files are deleted for good: the exe, its `.bin` and `.dat` parts,
  what the list names for it, and leftovers of an update or download of those files. Other files in its folder stay, and then
  the folder stays too. DOWNLOAD is back on GAMES right away; nothing is downloaded by itself.
- Any other game goes to the Recycle Bin, with its whole folder when that holds only this game. A folder of an original or
  unknown game can hold saves too: the question says that they go along. If the bin cannot take it (too big, switched off, a
  disk without one, files that are only online), nothing is deleted, and TwoFly offers to open the folder.
- Saves and settings in Documents\My Games stay. So do your other games, also in the same folder, and what a link
  (junction) in the folder points to.
- Is the folder in OneDrive, then the question says that the game also disappears there, for everyone you share it with.
- Not while the game is open, or being updated, moved or downloaded. If a file is in use, nothing is deleted and TwoFly names
  that file. The exe goes first, so half a game never shows up; if TwoFly is cut off, the next start deletes the rest.
- On a Mac only games that you can download again have the trash can (its Recycle Bin is not the Mac's), and the game's small
  Mac app in `GamesMac` goes along. It comes back after a new download.

## Games location

One folder where downloads go and that TwoFly always looks in: `C:\Users\<you>\TwoFly`, or another one that you pick with
**CHANGE...** on SETTINGS. TwoFly then moves your games there. The `Games` folder next to TwoFly.exe keeps working as well.

- One question first: how many games, how big, from where to where. If there are games in the `Games` folder next to
  TwoFly.exe you can let them come along. Is that folder in OneDrive, then the question says that they disappear from
  OneDrive, also for everyone you share it with, and the box is not ticked by itself.
- Only games move: the folder of a game as a whole, or a loose exe with its `.bin` and `.dat` parts. Other files stay, and
  the old folder only goes when it is empty. Saved games and settings are not touched.
- A folder with other things in it gets a folder `TwoFly` for the games. TwoFly refuses a folder in OneDrive (everything would
  be uploaded), on the network, of Windows itself, or one that cannot be written to, and says so when there is too little space.
- On the same disk it takes a moment. To another disk (and out of OneDrive) every file is copied, read back and compared
  (SHA-256), and only then the old one is deleted, so a game is always complete in at least one place. Files that are only
  online in OneDrive are downloaded first, which takes longer. Nothing in the new place is ever overwritten.
- The other games can be played meanwhile. CANCEL puts back the game under way; what has moved stays moved, and TwoFly
  looks in both places. Closing TwoFly, or a crash, costs little: the next start goes on.
- A game that is open or being updated does not move. An unfinished download waits, goes along and goes on in the new place.

### Games location on a Mac

The same on SETTINGS, with the real folder of the Mac (`~/Games/TwoFly` until you pick another one). `C:\TwoFly\Games` is a link to it
there, so only the Mac side knows and changes it: TwoFly.exe shows, asks and sends requests; `macos/gameslocation.sh` opens the
folder window of macOS and moves the games. What is different from Windows:

- The folder that you pick gets the games in `Games` and their Mac apps in `GamesMac`, so that a double-click on those apps still
  finds the game. The apps move with their games; other apps and other files stay.
- All games move together: they are copied and compared first, TwoFly keeps using the old place, and then it changes to the new
  one at once. CANCEL before that leaves everything as it was. No game can be played meanwhile.
- Not while a game is open, updating, downloading or being deleted. A paused download goes along.
- When the Mac cannot write down where the games are now (its own disk is full), every game goes back under its old name and SETTINGS
  says why. When that is not possible either, or TwoFly is cut off halfway, the next start goes on with the move.
- Games in a shared folder (OneDrive, a network folder, or next to a TwoFly.exe of Windows) are copied and stay there too. (On Windows
  they stay unless you tick the box; then they are gone for everyone.)
- The choice is kept per Mac, in `~/Library/Application Support/TwoFly/games-location`. If its disk is not connected, SETTINGS and
  GAMES say so, and nothing is made in its place. `TWOFLY_MAC_GAMES` goes before it; then the section is not there.

The contract. The Mac launcher sets `TWOFLY_MAC_LOCATION=2` when its helper can do this; without it (an older Mac app, also with a
TwoFly.exe that has updated itself) the section is not there. The files are in `%TWOFLY_MAC_DIR%\location`: UTF-8, one `key=value`
per line, written to a temporary name and renamed.

- `status.txt`, from the Mac side, rewritten every second (older than 15 seconds counts as no answer):
  `version=2`, `updated=<unix time>`, `path=<the location now, as the player knows it>`, `own=yes` when the player picked it on SETTINGS
  (so it is not a shared folder: the trash can does not warn about others then) and `state=`
  - `ready`; with `error=<text>` or `note=<text>` for the line next to the button (what went wrong, or "3 games moved.")
  - `gone`: that folder is on a disk that is not connected
  - `picking`: the folder window of macOS is open
  - `picked`: `id=<id of the pick request>`, `to=<final path>`, `from=<path>`, `games=<n>`, `bytes=<n>`, `free=<bytes free there, when it takes
    space>`, `synced=yes|no` (yes: a shared folder, the games are copied and stay there). TwoFly asks its question once per id
  - `moving`: `to=`, `percent=<0-100>`, `game=<name, or what it waits for>`, `number=<n>`, `count=<n>`, and `cancel=no`
    when it is too late for CANCEL. All cards say "Moving...", and no download is written
- `requests\<id>.req`, from TwoFly (the Mac side deletes it): `version=2`, `id=<id>`, `action=pick` (with what is on GAMES: `games=<n>`, and per
  thing that moves `unit=<name of the game>` and `item=<folder or file in Games>`, more than one for a loose exe with its parts), `move`
  (with `to=<the path of picked>`: the player said yes), `cancel` (said no, or CANCEL during the move) or `open` (show the folder in Finder)

TwoFly checks that nothing is open, updating, downloading or being deleted before it sends `pick`, and again before `move`; the Mac side
looks itself at what is open before the games change places.

## Use

Folder layout (as in `OneDrive\games`):

```
TwoFly.exe
Games\CoD2Online.exe, DeathRally.exe, FIFA98.exe, generals.exe, GTA2.exe, SWAT 4.exe
Games\CoD4 MW Online\CoD4 MW 1.7.exe and CoD4 MW 1.7.dat
Games\CoD6 MW2 Online\Call of Duty Modern Warfare 2.exe and its .bin, .bin.001, .bin.002, .bin.003
Games\Death Rally\dr.exe and the other files of your own copy
```

TwoFly looks in `Games\` (two folder levels deep), in the games location (`%USERPROFILE%\TwoFly` or the one on SETTINGS, the
same) and, for the old layout, next to itself (one level deep).
A game that is an exe with data parts next to it (`<name>.bin`, `<name>.bin.001` and on, `<name>.dat`) is one card,
and its size counts all parts. While a part is still being copied the card waits; a part that is only online in
OneDrive shows "Game data not downloaded from OneDrive yet".
Everything TwoFly writes goes to `Documents\My Games\TwoFly`: logs (folder can be moved in SETTINGS,
`twofly.ini`), cache, the extracted `steam_api.dll`, `favorites.txt`, `host.ini`, `mods` (backups and records of INSTALL MOD), `downloads` (how far an unfinished private download is), `move-<PC>.job` (how far a move of the games is). The settings files hold language-neutral ids; those of the Dutch versions (up to 0.2.3) are
read and renamed at start.

TwoFly updates itself at start: from the signed list and the file next to it, else from the latest GitHub release of this repo (see `src/update.h`). Off with
`TWOFLY_NOUPDATE=1`; never for versions containing `-dev`.

**One folder synced to several PCs (OneDrive)?** Fine: TwoFly first looks whether the sync already brought the new
TwoFly.exe or game, and then writes nothing. While OneDrive is still busy with TwoFly.exe it waits a few seconds, and
otherwise updates at a later start. If you still find a `TwoFly-<PC name>.exe` next to TwoFly.exe (OneDrive's copy
when two PCs changed the file at the same time), TwoFly moves it to the Recycle Bin at the next start, but only when it
is exactly a released TwoFly.exe that is not newer than the one running. Anything else stays where it is.

## How it works

| Part | File | What |
|---|---|---|
| Window | `src/main.cpp` | Win32, self-drawn, DPI aware. Opening screen, tabs, game cards, server list, host form, settings |
| Games | `src/games.cpp` | Built-in profile per game (exe pattern, repo, Steam lobby tag, play/join/host command lines, log folders, version file), folder scan, version from the exe or My Games, host form fields and command lines, address joins |
| Releases | `src/releases.cpp` | The newest versions and release notes from GitHub's release feed (`src/atom.cpp` turns its HTML into markdown) and the `releases/latest` redirect, per game and for TwoFly itself when SETTINGS opens (kept in `cache\releases`; asked again after 15 minutes, or by CHECK FOR UPDATES and Check on a card); the API only once per repo for the older releases, with GitHub's request limit; release notes as plain text. `src/json.h` reads the JSON |
| Steam | `src/steamworker.cpp` | `TwoFly.exe --steam-worker` runs as a child process as Spacewar (AppID 480, like the games), lists the lobbies of every game tag plus friends' lobbies and their "connect" string, and prints them as lines. Read-only (no lobby, no rich presence, no networking), so it keeps running next to a game |
| LAN PARTY, the tab | `src/partyui.cpp` | Draws the two pages (no party, the party), the chat and its counter, from what `src/party.h` says; `partyui::Service` is where the tests put a made-up party |
| LAN PARTY, the games | `src/partymain.h` | Part of `main.cpp`: what stands on the row of an open game, download or update before a join, and hosting: a game that TwoFly started for the party is shown while TwoFly can detect it locally (server queries or, for Death Rally 0.6.5+, LAN adverts) |
| LAN PARTY, hosted games | `src/hosted.cpp` | The list of games that go through the party, and the question that each of them answers: is it open, on which port, which map, how many players |
| LAN PARTY, CD keys | `src/partykeys.cpp` | The encrypted list of the owner, and one small part per game: where it keeps its key, and since which version |
| Games folder | `src/rescan.cpp` | What a new scan changes in the list (added, removed, renamed, changed, still being copied) and the watch on the folder |
| JOIN list | `src/join.cpp` | The columns and filters per game (one table), cell texts, sorting, filtering, column widths, twofly.ini [join.<game>] |
| LAN / internet | `src/servers.cpp` | CoD4 and CoD2 master servers and LAN (Quake 3 `getservers`/`getinfo`), GTA2 Online LAN query, Death Rally and Generals LAN announcements (listen only), the IW4x master's JSON server list for MW2, favourites file |
| In-game FPS | `src/fps.cpp` | Click-through topmost counter at the top centre of the screen while a game TwoFly started is in the foreground; follows the launched process, its children and the game process `src/running.cpp` found when Steam or another program outside the job started it (MW2, L4D2, R6 Vegas 2), and counts their presented frames through Windows' `D3DKMTQueryStatistics` (no injection); hides and logs why when the game leaves the foreground or shows no frames; switched in SETTINGS (`twofly.ini` `showfps`) |
| Self-update | `src/update.cpp` | Incremental: `twofly-manifest.txt` of the latest release lists every file with SHA-256 and size; only what differs is downloaded, the exe is swapped via `.new`/`.old` and TwoFly restarts |
| Game updates | `src/gameupdate.cpp` | UPDATE per game, the same downloads, checks and result as its own updater: GTA2 / Death Rally (release zip, mod DLLs kept in `My Games\<game>\update\<v>`, archive in the exe rewritten), Generals (`zh-online-<v>.pak` kept in `update\`, exe pak rewritten), CoD4 (`mod-manifest.txt`: launcher, mod files appended to the `.dat`, CoD4x in My Games), CoD2 (`CoD2Online.exe --update-only --no-ui` hidden: the launcher updates itself, the mod package and the prelauncher in place without touching the `.bin` parts; the version comes from `My Games\CoD2-Online\mod-version.txt`, not from the exe's file properties, which hold the launcher version), FIFA 98 (`FIFA98.exe --update-only` hidden: patch build from 0.3.0, full build from 0.4.0; older patch builds get the exe from the release; an older full build must be replaced once by hand, the release exe is only the patch build and never overwrites it), SWAT 4 (`mod-manifest.txt`: launcher with the game's icon into the first 4 MB of the exe, mod files appended to the archive behind it, or both next to each other as exe and `.bin`), FlatOut 2 (`FlatOut2Online-update.txt` and `.bin`: the new online part into a free slot and the new starter over the first 2 MB, all inside the first 4 MB of the exe, which 0.1.0 and 0.1.1 have too although they cannot update themselves; the game files behind it are not copied or touched, and a copy of the old bytes in `cache\flatout2-*.undo` puts them back when it fails or the PC stops halfway), and the self-updaters through their own headless switches (`updateArgs` in `src/games.cpp`, run hidden by `UpdateOnly`): Left 4 Dead 2 `--update-only`, UT2004 / R6 Vegas 2 / Half-Life `--test --extract-only`, MW2 `--test --dry-run --no-input-capture`; exit 0 is updated or up to date, exit 2 means updates are off, anything else failed. All or nothing; a running game is never touched |
| Own game folders | `src/modfolder.cpp` | Table of the original games (exe, size, SHA-256, files that must be there, helper programs that get no card), and INSTALL MOD, UPDATE and REMOVE MOD on a plain Death Rally or GTA2 folder: staging folder, SHA-256 and file name checks, backups and `manifest.txt` with the old and new hash per file in `My Games\TwoFly\mods\<game>-<id>`, `.twofly-new`/`.twofly-old` swap with a journal for roll back |
| Private downloads | `src/download.cpp` | Only with a private link: reads its list (strict checks on names, sizes and hashes), fetches 32 MB pieces over four https connections straight into `<file>.twofly.tmp` next to the final place, keeps in `My Games\TwoFly\downloads` which pieces are checked, reads everything back at the end and renames. `src/net.cpp` (HTTP and SHA-256) is shared with the game updates |
| Games location | `src/location.cpp` | Where the games are (`twofly.ini` `[location]`, one per PC, only when changed), the checks before a move, and the move: rename on the same disk, else copy to `<file>.twofly-move.tmp`, compare SHA-256, rename, delete the old files, exe last; `move-<PC>.job` keeps how far it is. What TwoFly keeps by path (records of INSTALL MOD, unfinished downloads, a cut-off FlatOut 2 update) goes along. On a Mac: `macos/gameslocation.sh` |
| Deleting a game | `src/deletegame.cpp` | The red trash can: which files are the game's, the look at them again right before the delete (path, size, date, all free), then the exe first. For good only what `src/download.cpp` can offer again, else `cloud::Recycle` (`src/cloud.cpp`: stops when the shell says that the bin cannot take it). `delete-<PC>.job` has what still has to go after a crash |
| Feedback | `src/feedback.cpp` | Message plus all logs (last 1 MB per file) in one `logs.zip` written by TwoFly itself (no tar.exe, so it also works under Wine); on a Mac the launcher log is in the same zip |

ONLINE columns and filters per game (`src/join.cpp`, only what the game really sends):

| Game | Columns | Filters (besides source and search) | From |
|---|---|---|---|
| All | game, name, map, game type, players, ping, source, friend | Not full, Not empty, No password | all |
| CoD4 | name, map, game type, mod, players, bots, ping, pw, version, friend, source | Map, Game type, Mod, Ping, Version, Not full, Not empty, No bots, No password | `getinfo`; Steam lobbies do not send mod, bots or ping |
| CoD2 | as CoD4 without bots | as CoD4 without No bots | `getinfo` (version from the protocol number); Steam lobbies do not send mod or ping |
| Death Rally | host, races, cash, weapons, players, status, pw, version, friend, source | Races, Starting cash, Weapons, Status, Version, Not full, No password | LAN advert (protocol 2 and 3), Steam lobby |
| Generals | name, map, cash, superweapons, players, bots, status, pw, friend, source | Map, Starting cash, Superweapons, Status, Not full, No password | LAN announce and its options string (name and password from 0.9.8); over Steam only the online lobby and hosting friends, without details |
| GTA2 | name, map, game type, players, started, pw, version, friend, source | Map, Game type, Started, Version, Not full, No password | LAN answer (no game type), Steam lobby |
| FIFA 98 | host, match type, players, version, friend, source | Match type, Version, Not full | Steam lobby |
| SWAT 4 | host, game (SWAT 4 or Stetchkov Syndicate), version, friend, source; map, game type, players, pw once a game sends them | Game, Version; Map, Game type, Not full, No password once sent | Steam lobby, which says no name, map or players yet (0.1.4); LAN games are not listed |
| FlatOut 2 | host, friend, source; track, race type, cars, laps, players, status, pw, version once a game sends them | Track, Race type, Cars, Laps, Status, Version, Not full, No password once sent | Steam lobby; LAN games are not listed |

An empty cell means the game did not say. Ping and the on/off filters never hide a row that does not know the value.

Steam lobby tags: `game=cod4online`, `game=cod2online`, `game=death-rally-online`, `game=gta2-online`,
`game=fifa98-online`, `game=swat4online`, `game=flatout2-online`, and `gzh_room=1` for Generals (friends' rich presence `-steamJoin <account>`).

What each game can do from TwoFly today:

| Game | LAN list | Internet list | Join LAN/internet | Join Steam | Host from the form |
|---|---|---|---|---|---|
| CoD4 | yes (getinfo broadcast) | yes (Activision + CoD4x masters) | `+connect ip:port` | `--join-lobby <id> [--password]` (0.5.0+) | `--lobby-type none\|public\|friends\|private --play` + name, map, type, max, password (0.5.0+; older: always LAN + public Steam) |
| CoD2 | yes | yes (Activision master) | `+connect ip:port` | `+connect_lobby` | LAN (`--lan`, `steam_host 0`) or Steam (`--steam`, `steam_host 1`, `steam_friendsonly`), all fields, no invite-only |
| GTA2 | yes (G2D1 query) | no | `-N` + `GTA2_NET_JOIN=lan:ip` | `-N` + `GTA2_NET_JOIN=steam:id` | `-N` + `GTA2_NET_AUTO=host`, `GTA2_NET_PROTO`, `_WHO`, `_NAME`, `_PASS`, `_MAP`, `_TYPE`, `_LIMIT`, `_TIME`, `_SPEED`, `_COPS`, `_BOTS` (0.4.88+; older: password only, network as last chosen in GTA2) |
| Death Rally | yes (listens to adverts; LAN PARTY requires 0.6.5+) | no | `+connect ip[:port] [-password]` (0.6.0+) | `+connect_lobby` (`-password` for locked lobbies) | `-host lan\|steam -who all\|friends\|private -name -password -races -money -weapons -tracks` (0.6.0+) |
| Generals | yes (listens to announces, 11 s) | no | `-join ip [-password]` (0.9.8+; older: opens the game) | `-steamJoin` | `-host lan\|online -who all\|friends -gameName -hostMap -players -startingCash -superweapons -password` (0.9.8+, not released yet; older: no) |
| FIFA 98 | no | no | `-join lan:ip` (0.3.0+) | `-join steam:<lobby>` (0.3.0+) | `-host lan\|steam -who all\|friends -name` (0.3.0+), `-who private` (0.4.0+) |
| SWAT 4 | no | no | no | opens the game that the lobby runs: expansion `--tss`, original `--original` (0.1.4+) or `--swat4` (older, with `SWAT4ONLINE_NOUPDATE=1`, or an update at that start would turn it into the expansion); pick the lobby under Join Game there | no: opens the chosen game with the same switches, host in its own menu |
| FlatOut 2 | no | no | no | opens the game; pick the lobby in its LAN list | LAN or Steam (`FO2_STEAM=0\|1`); the game itself is made in its own menu |
| UT2004 | no | no | no | lobbies listed (Spacewar, `game=unreal-tournament-2004`); opens the game, join from its lobby list | no: host in the game (Steam: Host) |
| MW2 | no | yes (IW4x master, protocol 153) | `--game-args "+connect ip:port"` | no (IW4x servers in TwoFly; no Steam lobbies) | no: in the game |
| Left 4 Dead 2 | no | no | no | no (Steam's own lobbies, app 550) | no: in the game (Server Type: Local Server) |
| R6 Vegas 2 | no | no | no | lobbies listed (Spacewar, `game=rainbow-six-vegas-2`); `+connect_lobby <id>` | no: F8 in the game |
| Half-Life | no | no | no | no Steam (LAN only) | yes: `+hostname`, `+maxplayers N`, optional `+sv_password`, `+map <map>` start a LAN server at once |

UT2004, MW2, Left 4 Dead 2, R6 Vegas 2 and Half-Life (gamesdev-tracker #46 to #50): TwoFly finds the repack
exe (and the launcher of the mod zip where there is one), shows the version (file properties; Half-Life's repack: the
trailer of its mod part, HLCPEXE; UT2004 `cache\modversion.txt`, Left 4 Dead 2 `cache\updater.state`, R6 Vegas 2's repack
`cache\mod\R6V2Launcher.exe`, the highest wins) against the latest release, and What's new. They update themselves at
start. UPDATE works on every one of them: Left 4 Dead 2 and CoD2 run hidden with `--update-only` (CoD2 adds `--no-ui`;
launcher 0.2.3+: updates launcher exe, mod package and prelauncher in place, never touches the `.bin` parts; the
card checks that `CoD2Online.bin` and the further `.bin` parts are present, on disk and not still being copied;
CoD2's version is the mod version from `mod-version.txt` in `My Games\\CoD2-Online`); UT2004, R6 Vegas 2 and
Half-Life run hidden with `--test --extract-only` (update check + in-place update, loader subset prepared and
removed, game not started); MW2 runs hidden with `--test --dry-run --no-input-capture` (updates and stops before
unpacking/starting). Each of these is a `updateArgs` entry in `src/games.cpp`, run by `gameupdate::UpdateOnly`
which waits, maps exit 0 to updated/up to date and 2 to updates switched off, and reports anything else as failed.
Half-Life is the non-Steam line: it starts without the Steam client and plays on LAN
only, from the game's own server browser. HOST for Half-Life passes the chosen map, server name, max players and optional
password straight to the game (`-- +hostname ... +maxplayers N +sv_password ... +map <map>`), so a LAN server starts
right away instead of the main menu. MW2 needs the Steam client running: PLAY says so first instead of starting. Left 4
Dead 2 (0.2.0+) and R6 Vegas 2 start Steam themselves. A mod launcher (and R6 Vegas 2) also needs the Steam game
installed, as far as Steam's registry says. `TWOFLY_TEST_STEAM=on|off` fakes the running Steam client in tests.

Test switches: `TWOFLY_GAMES_DIR=<folder>`, `TWOFLY_TAB=games|party|online|host|settings`,
`TWOFLY_SOURCE=all|steam|internet|favorites`, `TWOFLY_HOSTGAME=<game id>`, `TWOFLY_TESTMODE=1` (no focus),
`TWOFLY_SCREENSHOT=<file.bmp>` with `TWOFLY_SCREENSHOT_SECONDS=<n>` (saves the window and exits; on ONLINE, LAN PARTY and the HOST form also what is there as `<file.bmp>.txt`),
`TWOFLY_NOUPDATE=1`, `TWOFLY_UPDATE_URL=<folder or URL>` (release folder for update tests),
`TWOFLY_TEST_SYNCPENDING=1` (acts as if OneDrive never finishes syncing TwoFly.exe; a test folder counts as synced
when `%OneDrive%` points above it),
`TWOFLY_FEEDBACK_DRYRUN=1` (writes the request to `My Games\TwoFly\feedback-dryrun.txt` instead of sending;
`TwoFly.exe --feedback-dryrun` builds one without UI).
macOS only (set by the Mac launcher, see [macos/README.md](macos/README.md)): `TWOFLY_MAC=1` adds the MAC tab
(`TWOFLY_TAB=mac`) and the Steam reminders on JOIN and HOST, `TWOFLY_MAC_DIR=<folder>` is where the helper's
`status.txt`, `requests\` and `watcher.alive` are. `TWOFLY_MAC_TEST_ACTION=[!]install|undo|keep|refresh <item>` sends
that request 1.5 s after the start (`!` = also when the tab does not offer it, to test that the helper refuses it;
a confirmation is answered by `TWOFLY_TEST_ANSWER=yes`). With `TWOFLY_MAC=1` a screenshot also writes
`<file.bmp>.txt` on MAC (`item|<id>|<title>|<status>|<status text>|<buttons or ->|<reason>` and the lines
`status_file|`, `watcher|`, `steam_ready|`, `marker|`, `buttons|`), on HOST and GAMES, and the line
`reminder|<text>` on JOIN and HOST while Steam is not set up.
GamesMac (macOS only, [macos/README.md](macos/README.md) "GamesMac"): `TWOFLY_GAMESMAC_DIR=<folder>` is the helper's
bridge folder (`alive`, `requests\`, `runs\`), `TWOFLY_MAC_ARCH=arm64|x86_64` and `TWOFLY_MAC_OS=<macOS version>`
describe the Mac; the launcher sets all three. `TWOFLY_MAC_RESTART=<file>` (from the launcher): after an update of itself TwoFly
makes that file and ends, and the launcher starts it again. Without it the Mac app is older than 0.7.0: a game with `macAppOnly` in
`src\games.cpp` (Call of Duty 4) that cannot go through GamesMac then does not start, and TwoFly says that the new TwoFly.app is needed. Tests: `TwoFly.exe --mod-test gamesmac` (with `TWOFLY_TESTMODE=1`,
`TWOFLY_GAMES_DIR`, `TWOFLY_TEST_OUT`) writes the packages, the route of each card and the requests its buttons would
send; `TWOFLY_TEST_GAMESMAC_URL=<folder or URL>` replaces the games' release downloads for `twofly-mac.json`,
the Mac app (`macos/gamesmac.sh`) and `checksums.txt`; `TWOFLY_GAMESMAC_SHOTS=<path prefix>` (test mode) saves `<prefix>-<state>.bmp` at every step of a run.
A screenshot on GAMES with `TWOFLY_MAC=1` also writes `bar|<text>`, `card|<name>|mac or windows|v<version>` and
`status|<the line at the bottom>` lines. `tests\test-gamesmac.cpp` does all of it on Windows with a stand-in for the helper.
On a Mac the launcher also sets `TWOFLY_COD2_SETTINGS` (`r_fullscreen=0 com_maxfps=0`), the CoD2 Online settings string:
`CoD2Online.exe` applies it to the game at every start (borderless fullscreen window, no frame-rate limit; the resolution
stays the player's choice), so the settings do not depend on `My Games`. A `card|` line ends with `|wait` when that game cannot
be played now, and `offer|<id>` is a download that is offered.
`TWOFLY_JOIN_GAME=<game id|all>`, `TWOFLY_SORT=<column>[:d]` and `TWOFLY_JOIN_FILTER=<key>=<value>;...` (JOIN game,
sort and filters for a test; keys as in `ColKey` and `Toggles` in `src/join.cpp`, plus `search`; the Dutch names of 0.2.3 still work), `TWOFLY_TEST_DATA=<folder>` (replaces
`Documents\My Games\TwoFly`, so a test never touches the real favourites and settings), `TWOFLY_TEST_LOBBIES=<file>`
(made-up Steam lobbies instead of Steam, format in `src/steamworker.cpp`),
`TWOFLY_RESCAN_SECONDS=<n>` (the hourly check of the games folder every n seconds), `TWOFLY_NOWATCH=1` (only that
check, no folder watch), `TWOFLY_TEST_UPDATEGAME=<game id>` (presses UPDATE on that card once the versions are known),
`TWOFLY_TEST_PROFILE_ROOT=<folder>` (replaces `Documents\My Games` for the games' profiles) keeps update tests away
from real profiles.

### Testing

`powershell -ExecutionPolicy Bypass -File tools\test.ps1` builds what changed and runs what a normal change needs, `-All` runs
everything (also the real `dist\TwoFly.exe`, so `tools\build.ps1` first, and `tools\sign.ps1`), `-Only <part of a name>[,<part>]` a few,
`-List` shows the names. `-Details` shows every check, `-Keep` leaves the files. It ends with `ALL PASSED` and exit code 0, or not. Two
cases only run when they are named: `-Only "a file of 5 GB"` and `-Only "a game of 2 GB"`.

It is one native program (`tests\`) that holds the sources of TwoFly. Every case is a process of its own, and they run side by side, on a
desktop that nobody sees, below normal priority, each in its own folder below `%LOCALAPPDATA%\Temp\twofly-tests` and with its own server on
127.0.0.1. `tests\shim.h` comes before every TwoFly source: the clock runs 50 times as fast, windows are never shown, and nothing outside
this PC is asked. `src` itself knows nothing of that. A new check goes into the `tests\test-*.cpp` of its subject: wait for a line in the
log (`Saw`), for rest (`Idle`) or for the screen (`ShotWhen`), never for a time. Use `SLOW_CASE` for a variant of something that `CASE`
tests already, and `tests\test-real.cpp` only for what needs the real exe, because a start of that takes seconds.

With `TWOFLY_TESTMODE=1` TwoFly.exe itself reaches nothing but 127.0.0.1 (`net::MayReach`). `TWOFLY_TEST_ONLINE=1` next to it lifts that,
for the proof of a release with the real GitHub.

`tools\live-games.py <game> <its folder> <work folder>` proves a game with the real one: it hosts, TwoFly's own code finds it and opens the tunnel, and
a second copy joins through that, on desktops that nobody sees. LAN PARTY (`tests\test-partyui.cpp`) runs with the made-up party of `tests\fakeparty.h` (`TFT_PARTY=<words>`). Pictures of every state, in five
sizes, to look at: `$env:TWOFLY_SHOTS='<folder>'` and `-Only "pictures of LAN PARTY"`. `TWOFLY_TEST_AWAY=1` acts as if TwoFly is behind another window.

CHECK FOR UPDATES (`tests\test-releases.cpp`). For a look by hand `tools\test-github.ps1` stands in for GitHub's API, release feeds and `releases/latest`
redirects on this PC (answers, delays, the request limits, errors, and a list of what was asked); `TWOFLY_TEST_API=http://127.0.0.1:<port>` with `TWOFLY_TESTMODE=1` makes
TwoFly ask it. A port where nothing listens is a PC without a connection. UPDATE itself still goes to GitHub.
`TWOFLY_TEST_CHECKONE=<game id>` presses Check on that card. `TWOFLY_TEST_NOTES=<part of a path|twofly>` opens What's new of that card (or of TwoFly itself), and the screenshot then
also saves the dialog (`<file.bmp>.dialog.bmp`) and its text (`.dialog.txt`). `TWOFLY_TEST_SIZE=<width>x<height>` sets the
window size (not below the minimum).

The private downloads (`tests\test-download.cpp`). Switches, only with `TWOFLY_TESTMODE=1`: `TWOFLY_TEST_LINK=<link>` uses a link without
saving it (`http://127.0.0.1:<port>/#<code>` is allowed then), `TWOFLY_TEST_DOWNLOAD=<step>;...` presses the buttons on the
cards (`get:<id>`, `pause:<id>@<percent>`, `resume:<id>`, `cancel:<id>@<percent>`, `removelink`),
`TWOFLY_TEST_LINKDIALOG=<link>|open` opens the link dialog, `TWOFLY_TEST_USERPROFILE=<folder>` replaces `%USERPROFILE%` (with only
`TWOFLY_TEST_DATA` it is a folder in there), and `TWOFLY_TEST_FREE=<bytes>` and `TWOFLY_TEST_FAT32=1` replace what the
disk says. With a link, a screenshot of GAMES also writes the cards as text (`<file.bmp>.txt`). `tools\cod2-test-stub.c` stands
in for a game that updates itself (`TWOFLY_TEST_STUBSLEEP=<ms>`, `TWOFLY_TEST_STUBEXIT=<code>`).

The signature and the note in TwoFly.exe: `tests\test-update.cpp`, and `tools\test-sign.ps1` for `tools\sign.ps1` with the real signtool
(a throwaway certificate as a file, no timestamp; `-All` runs it). `TWOFLY_TEST_FAILAT=!<step>` with
`TWOFLY_TESTMODE=1` ends TwoFly while it replaces itself (`Step` in `src/update.cpp`), `nolink` takes the route of a disk without
hard links.

The Games location (`tests\test-location.cpp`). Switches, only with `TWOFLY_TESTMODE=1`:
`TWOFLY_TEST_MOVE=<step>;...` presses the buttons (`change:<folder>`, `cancel@<percent>`, `rest`, `wait@<seconds>`, on a Mac `pick`),
`TWOFLY_TEST_ANSWER=yes|yes+|yes-|no` answers the question (`+` ticks the box, `-` clears it), `TWOFLY_TEST_MOVECOPY=1` takes the
route of another disk, `TWOFLY_TEST_MOVERATE=<KB/s>` makes it slow, `TWOFLY_TEST_MOVEFULL=<bytes>` fills the disk after that much,
and `TWOFLY_TEST_FAILAT=[!]<step>` fails or ends TwoFly at a step (`Step` in `src/location.cpp`). A screenshot of SETTINGS also
writes `location|<path>|<moving and percent>|<message>|<link>` as text.

The red trash can (`tests\test-delete.cpp`: every delete is checked against the whole tree before it, and what went to the real
Recycle Bin is taken out again). Switches, only
with `TWOFLY_TESTMODE=1`: `TWOFLY_TEST_DELETE=<step>;...` presses buttons on GAMES (`<part of a path>` the trash can of that card,
`play:<part>`, `update:<part>`, `wait@<seconds>`), `TWOFLY_TEST_ANSWER=yes|no` answers the question, `TWOFLY_TEST_NOBIN=<n>` lets the
bin refuse from the n-th file on, `TWOFLY_TEST_DELETEWAIT=<ms>` waits before the first file goes, `TWOFLY_TEST_HOVER=<part of a
path>` draws the mouse on that trash can, and `TWOFLY_TEST_FAILAT=[!]<step>` fails or ends TwoFly at a step (`Step` in
`src/deletegame.cpp`). With `TWOFLY_TEST_DELETE` a screenshot of GAMES also writes `trash|<exe>|<left>|<top>|<right>|<bottom>`.

Tests of UPDATE for FlatOut 2 (on an exe with made-up game files, packed as `spike\pack.ps1` of that repo does it):
`--mod-test update` with `TWOFLY_TEST_MODSOURCE=<folder>` that holds `flatout-2-online-releases.json` and the two files of the
release. `TWOFLY_TEST_FAILAT=<step>` fails at a step, `!<step>` ends TwoFly there, `~<step>` waits 6 seconds there (steps:
`Fo2Step` in `src/gameupdate.cpp`).

Tests of the running bar, with dummy programs only and `TWOFLY_TESTMODE=1`: `TWOFLY_TEST_PLAY=<part of a path>;...`
presses PLAY on those cards, `TWOFLY_TEST_ANSWER=yes` agrees to a second game, `TWOFLY_TEST_NOJOB=1` starts without a job
object.

Tests of INSTALL MOD and REMOVE MOD (only with `TWOFLY_TESTMODE=1`, and only on copies in a temporary folder):
`TwoFly.exe --mod-test scan|prepare|install|update|remove|remove+ [part of a path]` works without a window on the games in
`TWOFLY_GAMES_DIR` and writes the result to `TWOFLY_TEST_OUT=<file>` (`scan` also writes what PLAY, HOST and JOIN would
start; no game is started). `TWOFLY_TEST_MODSOURCE=<folder>` replaces GitHub: `<repo>-releases.json` (the answer of the
releases API) and the zips. `TWOFLY_TEST_FAILAT=<step>` fails at a step, `!<step>` ends TwoFly there (steps: `Step` in
`src/modfolder.cpp`). `TWOFLY_TEST_MOD=install:<game id>` or `remove:<game id>` presses the button in the window,
`TWOFLY_TEST_ANSWER=yes|yes+|no` answers the dialog (`yes+` ticks the box); without an answer the screenshot also saves
the dialog as `<file.bmp>.dialog.bmp`.

## Build

32-bit, statically linked, with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw):

```
powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-Toolchain <llvm-mingw\bin>]
powershell -ExecutionPolicy Bypass -File tools\make-manifest.ps1
```

Result: `dist\TwoFly.exe` and `dist\twofly-manifest.txt`. `res\steam_api.dll` is Valve's 32-bit Steamworks
redistributable, as in the game repos.

## macOS

`TwoFly.app.zip` (Safari unpacks it by itself into `TwoFly.app`) runs
this same Windows `TwoFly.exe` on a Mac with Apple Silicon (M1 or newer; Intel Macs are not supported) and macOS 27 or newer. It is small:
the first start downloads the Wine that TwoFly and the games run on ([Mach9](https://github.com/athei/mach9), for Apple Silicon, so without
Rosetta 2), once, checked by size and SHA-256. It uses the `Games` folder next to `TwoFly.app`, like next to `TwoFly.exe` on Windows; without one it
falls back to the shared OneDrive games folder, then `~/Games/TwoFly`. It is built and smoke-tested
by GitHub Actions (`.github/workflows/macos-dmg.yml`); installing, the Gatekeeper step, limits and the build are in
[macos/README.md](macos/README.md). On a Mac TwoFly has an extra **MAC** tab: what it needs there (Mach9, its
Windows environment, Windows Steam) with INSTALL and UNDO, where UNDO only ever removes what TwoFly installed itself.
On a Mac TwoFly gives CoD2 Online its settings with `TWOFLY_COD2_SETTINGS` (`r_fullscreen=0` borderless fullscreen
window, `com_maxfps=0` no limit); the game's launcher applies them at every start, so they do not depend on `My Games`,
and the resolution stays the player's choice.

On a Mac TwoFly shows only games that have a Mac app, on GAMES (also what a private link offers), HOST and JOIN: Call of
Duty 2 and Call of Duty 4 (`Profile::macApp` in `src/games.cpp`) and any game with a valid package in `GamesMac` (`gamesmac::Shows`). This does
not depend on the macOS version. Other games in the folder are left alone, and an unfinished download of one waits.

## Not yet

- INSTALL MOD on an original folder of Call of Duty 4, Call of Duty 2, Generals Zero Hour, FIFA 98, SWAT 4 and
  FlatOut 2, and on other versions of Death Rally and GTA2 than the one the mod is made for.
- LAN/IP joins and hosting from the form for Generals before 0.9.8 (that version is not released yet), and Steam/IP
  joins for game versions older than the ones named in the table.
- SWAT 4 and FlatOut 2 (up to 0.1.2): their LAN list, joining straight into a game and hosting from the form; the games
  have no switches for them yet.
- Steam lobbies of Left 4 Dead 2 (app 550), which TwoFly
  as Spacewar cannot see, hosting UT2004, MW2, Left 4 Dead 2 and R6 Vegas 2 from TwoFly, and joining UT2004, Left 4
  Dead 2 and R6 Vegas 2 straight from TwoFly: they have no switches for that yet (MW2 joins IW4x servers from JOIN;
  Half-Life hosts from the form, LAN only).
- Downloading and unpacking the mod zip of these games into a folder (their `type: mod` and `type: game` manifests):
  put the repack exe (with its .bin parts) or the unpacked mod in the games folder.
- Invite-only for CoD2, GTA2 and Generals (CoD4, Death Rally and FIFA 98 0.4.0 have it).
- Internet server lists for the games without a master server (they use Steam lobbies), and FIFA 98's LAN list.
- UPDATE for a full FIFA98.exe older than 0.4.0: replace it once by a new full build, which then updates itself.
