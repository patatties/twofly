#pragma once
// GamesMac (macOS only): Mac packages in the GamesMac folder next to Games: a Mac app (OneDrive\games\GamesMac\<name>.app,
// its manifest in Contents\Resources\twofly.json, e.g. Call of Duty 2.app of cod2-online) or a package folder
// (GamesMac\<name>\twofly.json); "type": "mac". A package holds no game files: it says on which Wine runtime one of the Windows games in Games runs on
// a Mac (name, tag, URL, SHA-256, size, minimum macOS: CoD2 Online on Mach9, arm64 Wine + FEX + mtld3d, no Rosetta),
// the relative path of that game's exe, its environment, dvar settings and extra arguments, and where newer versions of
// the package come from (a release asset with checksums.txt).
//
// On a Mac that can run it (Apple Silicon, macOS >= the minimum, the helper alive) the package is the route of the game's
// own card: no second card. PLAY, HOST and JOIN pass the same arguments as on the Windows route. TwoFly.exe runs in the
// Rosetta Wine and cannot start the native runtime itself: it writes a launch request into the bridge folder
// (TWOFLY_GAMESMAC_DIR, set by macos/TwoFly.sh) and macos/gamesmac.sh on the Mac side downloads the runtime once, starts
// the game in its own prefix and writes the run's status. Contract: macos/README.md "GamesMac".
#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "games.h"

namespace gamesmac {

struct Runtime {
    std::string name, tag, url, sha256, minMacos, arch, wine;
    unsigned long long size = 0;
};

struct Package {
    std::wstring dir;    // the package folder: <root>\GamesMac\<name>
    std::wstring file;   // the manifest in use (the folder's, or a newer one from the release)
    std::string source;  // "folder" or "release"
    std::string id, title, version;
    Runtime runtime;
    std::string exeRel;  // as in the manifest ("../../Games/CoD2 Online/CoD2Online.exe")
    std::wstring exe;    // that exe as a full Windows path
    std::vector<std::string> args;                         // before TwoFly's own arguments
    std::vector<std::pair<std::string, std::string>> env;  // the manifest's env, then the settings variable
    std::string updateRepo, updateAsset, updateChecksums;
    std::string error;   // why the manifest cannot be used ("" = it can)
};

// Reads and checks one manifest. dir: the package folder; root: the folder that holds Games and GamesMac (the exe
// must be inside it). Returns false (and out->error) for anything it does not accept.
bool Parse(const std::string& text, const std::wstring& dir, const std::wstring& root, Package* out);

// Every package in <root>\GamesMac, each with the newer manifest from the release cache when there is one.
std::vector<Package> Scan(const std::wstring& root);
// When something was last added to or taken from <root>\GamesMac (0 = there is no such folder).
unsigned long long Changed(const std::wstring& root);

// The bridge folder (TWOFLY_GAMESMAC_DIR, "" = this TwoFly.app has no GamesMac helper) and whether the helper is alive.
std::wstring BridgeDir();
bool HelperAlive();

// A TwoFly.app from before 0.7.0: it updates its TwoFly.exe and nothing else, and does not set TWOFLY_MAC_RESTART (later ones always do).
bool OldApp();

// Can this Mac run the package now? why: the reason when not (for the log).
bool Usable(const Package& p, std::string* why);
// The usable package that runs this exe (nullptr = the Windows route; why says why, "" = no package for it).
const Package* RouteFor(const std::vector<Package>& pkgs, const std::wstring& exe, std::string* why);

// On a Mac TwoFly shows only games that have a Mac app (Peter, 2026-12-24): those with games::Profile::macApp, and those
// with a valid package in GamesMac. For cards, download offers (id: on the list) and the games on JOIN (no exe). Which Mac or
// macOS it is does not matter: a package that cannot run here leaves the Windows route. Always true on Windows.
bool Shows(const std::vector<Package>& pkgs, const games::Profile* profile, const std::wstring& exe = L"", const std::string& id = "");

// The launch request for the helper. exe: the game (inside root); args: TwoFly's own command line for it (PLAY,
// HOST, JOIN); env: TwoFly's own variables for it. "" and *error when a value cannot be passed safely.
std::string Request(const Package& p, const std::wstring& root, const std::wstring& exe, const std::wstring& args,
                    const std::vector<std::pair<std::wstring, std::wstring>>& env, const std::string& id,
                    const std::string& what, std::string* error);
std::string NewId();
// Writes requests\<id>.req (atomically). false: the bridge folder cannot be written.
bool Send(const std::string& id, const std::string& request);

// The status of a run (runs\<id>.status, written by the helper).
struct Status {
    bool found = false;
    std::string state;    // preparing, downloading, unpacking, setup, starting, running, exited, failed
    std::string text;     // a short line for the bar while it starts
    std::string message;  // failed: why, for the player
    std::string game;     // the exe relative to the root (Games\...)
    std::string title, what;
    int progress = -1, code = 0;
    long long updated = 0;  // unix seconds of the helper's last word on it
};
Status ReadStatus(const std::string& id);
bool Final(const std::string& state);  // exited or failed
bool Fresh(const Status& s);           // the helper still looks after it

// What a run reports to the window (WM, LPARAM Update*). state "gone": the helper stopped answering.
struct Update {
    unsigned run = 0;
    std::string id, state, text, message;
    int code = 0;
};
// Follows a run on a thread until it ends: posts msg (WPARAM 0, LPARAM new Update) when something changes.
void Follow(const std::string& id, unsigned run, HWND wnd, UINT msg);

// Runs that are still going (after TwoFly was closed and opened again): id and the game relative to the root.
std::vector<std::pair<std::string, std::string>> LiveRuns();
// A run of this exe is still going (UPDATE waits for it). exe: a full path; matched on its end (Games\...).
bool RunningExe(const std::wstring& exe);

// Looks for a newer manifest in the latest release of each package's repo (asset + checksums.txt, SHA-256 checked) and
// keeps it in My Games\TwoFly\cache\gamesmac\<id>.json. Blocking: call on a thread. Returns true when one was saved.
// TWOFLY_TEST_GAMESMAC_URL=<folder or http(s) URL> replaces https://github.com/<repo>/releases/latest/download/.
bool RefreshFromReleases(const std::vector<Package>& pkgs, const std::wstring& root);

// The game with this id was deleted: its Mac app (GamesMac\<name>.app with that id in its manifest) goes too, or its icon
// would stay without a game. Nothing else in GamesMac is touched, and an app whose game is still there stays. false: it
// could not go.
bool RemoveApp(const std::wstring& root, const std::string& id);

// For tests and the log: one line per package.
std::string Describe(const Package& p);

}  // namespace gamesmac
