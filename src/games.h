#pragma once
// The games TwoFly knows: a built-in profile per game (exe name, GitHub repo, Steam lobby tag and
// the command lines to play, join and host), and the scan of the games folder.
#include <windows.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "releases.h"

namespace games {

// Extra environment variables for a game that TwoFly starts (name, value).
using Env = std::vector<std::pair<std::wstring, std::wstring>>;

struct Profile {
    const char* id;            // short id, also used by the Steam worker
    const wchar_t* name;       // shown name
    const wchar_t* pattern;    // exe file name pattern (PathMatchSpec)
    const char* repo;          // github.com/patatties/<repo>
    const char* lobbyKey;      // Steam lobby data key that marks this game's lobbies (null: TwoFly cannot see them,
                               // they are not on Spacewar or the game sets no such key)
    const char* lobbyValue;    //   ... and its value
    const wchar_t* playArgs;   // start without the game's own pre-launcher
    const wchar_t* joinArgs;   // join a Steam lobby: {lobby} = lobby id, {account} = host's account id;
                               // "" = the game cannot join from the command line (start it, pick in the game)
    const wchar_t* hostArgs;   // open the game where you host (its own host screen)
    const wchar_t* hostHow;    // one line for the HOST tab
    const wchar_t* logDirs;    // ';'-separated folders under Documents\My Games with the game's *.log (@ = game folder)
    // Version as the game itself reports it (preferred over scanning the exe), all under Documents\My Games:
    const wchar_t* versionFile = nullptr;  // a file holding just the version (CoD4: mod-version.txt)
    const wchar_t* updateDir = nullptr;    // folder with one sub folder per downloaded version (highest wins)
    // The second button of the card: the game's own pre-launcher ("Settings", no arguments), unless the game has
    // something else to start (SWAT 4: the original game, Swat4Command).
    const wchar_t* secondLabel = L"Settings";
    const wchar_t* playLabel = nullptr;     // the PLAY button, when "PLAY" alone does not say what starts ...
    const wchar_t* playShort = nullptr;     //   ... and when that does not fit
    // The games of December 2026 (gamesdev-tracker #46 to #50): TwoFly finds, starts and compares them; they update
    // themselves through UPDATE (gameupdate.cpp) and updateArgs (their own hidden headless update switch). No game is left Check-only while its launcher can run headless.
    bool selfUpdating = false;
    const wchar_t* cardNote = nullptr;  // on the card instead of "No games open", when TwoFly cannot list its games
    unsigned steamApp = 0;              // runs on this Steam app (not Spacewar): a start first checks Steam (SteamProblem)
    bool steamStarts = false;           //   ... but its launcher starts Steam itself when it is not running
    // A headless update switch of the game's own updater (e.g. Left 4 Dead 2 --update-only, UT2004/R6V2/Half-Life
    // --test --extract-only, MW2 --test --dry-run). UPDATE runs the exe hidden with these arguments in its own folder
    // and waits: exit 0 = updated or up to date, 2 = updates off, else failed. Null: the game has no UPDATE through itself.
    const wchar_t* updateArgs = nullptr;
    bool macApp = false;  // there is a Mac app of it: on a Mac TwoFly shows only these (gamesmac::Shows)
    bool macAppOnly = false;  // its Windows exe gets no further than a black screen in the Wine of old Mac apps (gamesmac::OldApp)
};

const std::vector<Profile>& Profiles();
const Profile* ById(const std::string& id);

// A player's own game folder (modfolder.h) next to our one-file builds and unknown exes, which are Plain::No.
enum class Plain {
    No,
    Checking,     // looks like an original game; the worker still has to read its files
    Original,     // the version the mod is made for, without the mod: INSTALL MOD
    Unsupported,  // another version of the game than the mod is made for (note: which file)
    NotYet,       // an original game whose mod TwoFly cannot put in a plain folder yet
    Modded,       // the mod is in the folder
    Missing,      // files of the game are missing (note: which)
    Online,       // a file that TwoFly has to read is only online in OneDrive (note: which)
};

struct Game {
    const Profile* profile = nullptr;  // null for an exe TwoFly does not know
    std::wstring name;
    std::wstring exe;                  // full path
    std::wstring file;                 // file name only
    unsigned long long size = 0;       // of the exe itself
    unsigned long long parts = 0;      // of its data files next to it: <name>.bin, <name>.bin.001..., <name>.dat
    int partsOnline = 0;               // how many of those are only online in OneDrive (PLAY downloads them first)
    unsigned long long time = 0;       // last write time (FILETIME): with the size it shows that the exe changed
    bool checked = false;              // ReadVersions has answered at least once
    bool cloudOnly = false;            // OneDrive placeholder: starting it downloads it first
    std::string localVersion;          // read from the exe ("" = unknown)
    std::string latestVersion;         // newest GitHub release ("" = unknown, or noRelease)
    bool noRelease = false;            // GitHub answered: there is no release (yet)
    long long asked = 0;               // when GitHub last answered for this game (Unix time), 0 = never
    std::string updateBlock;           // why UPDATE cannot work for this exe ("" = it can; gameupdate.cpp)
    Plain plain = Plain::No;
    std::wstring root;                 // plain: the game folder
    std::string note;                  // plain: see Plain
    unsigned long long stamp = 0;      // plain: changes when a file in the folder that matters changes
    bool running = false;              // plain: a program of this folder runs (also when TwoFly did not start it)
    unsigned epoch = 0;                // counts what TwoFly did to the files: older answers of the worker are dropped
};

// Every .exe in Games\ and the games location (location.h; two levels) and next to TwoFly (one level), known games first. TwoFly itself and
// temporary or backup names are skipped. One card per original game folder: its helper programs are left out
// (modfolder::Recognize). Reads the folder listing only, never the contents of a file.
// busy: exes that another program is still writing (being copied) are left out and returned here instead.
// ok: false when the folder could not be listed (the result then says nothing).
std::vector<Game> Scan(const std::wstring& folder, std::vector<std::wstring>* busy = nullptr, bool* ok = nullptr);

// The data files a one-file build keeps next to its exe (<name>.bin, <name>.bin.001 and on, <name>.dat): their
// total size and how many are only online in OneDrive. Reads the folder listing only. busy (may be null): true when
// another program still writes one of them (it is being copied).
void Parts(const std::wstring& exe, unsigned long long* bytes, int* online, bool* busy);

// The names of those files.
std::vector<std::wstring> PartFiles(const std::wstring& exe);
bool IsPart(const std::wstring& name, const std::wstring& stem);  // this name is one of those of <stem>.exe

// Can host and join: a known game that is not an original without the mod.
bool CanPlayOnline(const Game& g);

const char* PlainName(Plain p);  // for the log and tests

// What PLAY and the second button start. Second: false = no second button. *exe stays empty for g.exe itself.
std::wstring PlayArgs(const Game& g);
bool Second(const Game& g, std::wstring* exe, std::wstring* args, std::wstring* label, Env* env);

// The order of the cards: known games first, then by name.
bool CardOrder(const Game& a, const Game& b);

// Games that TwoFly leaves out on purpose (the table is in games.cpp): by their id on a download list, and by their exe.
bool LeftOutId(const std::string& id);
bool LeftOutExe(const std::wstring& file);

// "~x.exe", "x.old.exe", "x.exe.40412.dronline-old", "x - backup.exe": left behind by updaters and copies.
bool TemporaryName(const std::wstring& file);

// Slow parts, for a worker thread. ReadLocal: the local version from the exe (only when it is on disk), and why UPDATE
// cannot work; opens the files of the game. ReadLatest: the newest release on GitHub (releases.h); opens none of them.
void ReadLocal(Game& g);
releases::Answer ReadLatest(Game& g, releases::Query* query);
// Both, with GitHub's answers of the last 15 minutes.
void ReadVersions(Game& g);
// For a self-updating profile (profile->selfUpdating): the version from the exe's file properties and the profile's
// versionFile (highest wins), as ReadLocal reads it; "" when unknown or cloud-only. Reads those files.
std::string SelfVersion(const Game& g);

// Whether pre-releases count for this game: the same rule as its UPDATE (gameupdate.cpp). GTA2, Death Rally and
// Generals take the highest version, the others GitHub's "latest" release, and INSTALL MOD never a pre-release.
bool PreReleases(const Game& g);

// Both versions are known and the installed one is older. False for an exe that is only online in OneDrive.
bool Outdated(const Game& g);

// Documents\My Games (the parent of TwoFly's own data folder); TWOFLY_TEST_PROFILE_ROOT replaces it in tests.
std::wstring MyGames();

// "0.4.39" < "0.4.87"; unknown parts count as 0.
int CompareVersions(const std::string& a, const std::string& b);

// Starts the game from its own folder. args may be empty. Returns the process handle (caller closes) or null.
// env: extra environment variables for the game only (name, value). job: when set, the game (and every
// process it starts) is put in that job object, so TwoFly can see when the whole game has ended.
HANDLE Launch(const Game& g, const std::wstring& args, const std::vector<std::pair<std::wstring, std::wstring>>& env = {},
              HANDLE job = nullptr);


// ---------------------------------------------------------------- host form and direct joins

struct Choice {
    const wchar_t* id;
    const wchar_t* label;
    bool ok = true;  // false: listed, but the game cannot do it yet (picking it falls back)
};

// A game-specific setting below the common ones (GTA2 time limit, Death Rally races, ...).
struct Extra {
    const char* key;              // key in HostValues and host.ini
    const wchar_t* label;
    std::vector<Choice> choices;  // empty: free text
    const wchar_t* def = L"";     // default id (or text)
    const wchar_t* cue = L"";     // free text: grey hint
    int maxLen = 60;              // free text: at most this many characters
};

// The fields of the HOST form a game can really take from TwoFly. A field that is off is chosen in the game.
// Hosting from TwoFly is for LAN and Steam only (no public internet servers): every game shows the Network
// choice (lan, steam) and, for Steam, who may join (all, friends, invite). netEnabled/whoEnabled say whether
// TwoFly can pass that choice to the installed version of the game.
struct HostForm {
    bool name = false, map = false, type = false, max = false, pass = false;
    bool netEnabled = false, whoEnabled = false;
    std::vector<Choice> maps, types, whos, nets;
    std::vector<int> maxes;
    int defaultMax = 0;
    bool partyOnly = false;  // map, type and max only count for a party; else the player hosts in the game itself
    const wchar_t* nameLabel = L"Server name";
    int nameMax = 40;
    std::vector<Extra> extras;
    const wchar_t* note = L"";  // what still has to be chosen in the game
};

// True when the installed version takes TwoFly's host/join switches (CoD4 0.5.0, GTA2 0.4.88, Death Rally
// 0.6.0, FIFA 98 0.3.0, Generals 0.9.8; an unknown version counts as new, except for Generals). Older exes get the
// old command lines.
bool HostSwitches(const Game& g);

// True when the installed version can host a Steam game that is open by invitation only (CoD4 0.5.0, Death Rally
// 0.6.0, FIFA 98 0.4.0).
bool InviteOnly(const Game& g);

// The form for this installed game (what its version can take from TwoFly).
HostForm HostFormFor(const Game& g);

// GTA2 hosts over the connection last chosen in GTA2 itself: protocol_selected in
// My Games\GTA2\gta2-settings.ini (read only). 0 LAN, 1 Steam (everyone), 2 Steam (friends), -1 unknown.
// g: a plain folder has the file in the game folder itself.
int Gta2Protocol(const Game& g);

// What the Network / Who can join choice means for this game right now ("" = nothing to say).
std::wstring HostNetNote(const Game& g, const std::wstring& net, const std::wstring& who);

// Form values by key: name, map, type, max, pass, who, net (ids from the Choice lists) and the Extra keys.
using HostValues = std::map<std::string, std::wstring>;

// Shared by the form and command builder. First choice = default.
struct HostRule {
    std::string key;
    const wchar_t* label;
    std::vector<Choice> choices;
    bool matchLimit = false;
};
std::vector<HostRule> HostRules(const std::string& id, const std::wstring& mode);

// Command line and environment that start the game straight into hosting. "for" = "party": for LAN PARTY.
// For CoD an empty result rejects unsafe host text; do not launch.
void HostCommand(const Game& g, const HostValues& v, std::wstring* args, Env* env);


// Joins a LAN/internet server by address. false: the game has no way to join from the command line
// (TwoFly then just starts it and the player picks the game in its own LAN list).
bool AddressJoin(const Game& g, const std::string& address, const std::wstring& password, std::wstring* args,
                 Env* env);

// Why this game cannot start now ("" = it can): a game on its own Steam app needs the Steam client running (unless
// its launcher starts Steam itself) and the app installed, as far as Steam's registry says. TWOFLY_TEST_STEAM=off|on
// replaces the look at the running Steam in tests.
std::string SteamProblem(const Game& g);

// Whether a join by address can carry a password for this game.
bool AddressJoinPassword(const Game& g);

// Joins a Steam lobby where the game takes it from the command line beyond Profile::joinArgs ("" = use joinArgs).
std::wstring SteamJoinArgs(const Game& g, const std::string& lobby, const std::wstring& password);

// SWAT 4 has two games in one exe: edition "swat4" (the original) or "tss" (The Stetchkov Syndicate, the expansion), as
// its Steam lobbies name them. The expansion is the project's default, so anything else also starts that one.
// The original is --original from launcher 0.1.4, where --swat4 starts the expansion; before that it is --swat4.
void Swat4Command(const Game& g, const std::string& edition, std::wstring* args, Env* env);

// A command line as it may be logged: the values of password switches and variables become ***.
std::wstring HidePasswords(const std::wstring& cmd);

}  // namespace games
