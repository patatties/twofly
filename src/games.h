#pragma once
// The games TwoFly knows: a built-in profile per game (exe name, GitHub repo, Steam lobby tag and
// the command lines to play, join and host), and the scan of the games folder.
#include <windows.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace games {

struct Profile {
    const char* id;            // short id, also used by the Steam worker
    const wchar_t* name;       // shown name
    const wchar_t* pattern;    // exe file name pattern (PathMatchSpec)
    const char* repo;          // github.com/patatties/<repo>
    const char* lobbyKey;      // Steam lobby data key that marks this game's lobbies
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
};

const std::vector<Profile>& Profiles();
const Profile* ById(const std::string& id);

struct Game {
    const Profile* profile = nullptr;  // null for an exe TwoFly does not know
    std::wstring name;
    std::wstring exe;                  // full path
    std::wstring file;                 // file name only
    unsigned long long size = 0;
    bool cloudOnly = false;            // OneDrive placeholder: starting it downloads it first
    std::string localVersion;          // read from the exe ("" = unknown)
    std::string latestVersion;         // newest GitHub release ("" = unknown)
    std::string updateBlock;           // why UPDATEN cannot work for this exe ("" = it can; gameupdate.cpp)
};

// Every .exe in the folder and one level of subfolders, known games first. TwoFly itself is skipped.
std::vector<Game> Scan(const std::wstring& folder);

// Slow part, for a worker thread: local version from the exe (only when it is on disk) and the
// newest release from GitHub (cached for 15 minutes in My Games\TwoFly\cache\releases.txt).
void ReadVersions(Game& g);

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

using Env = std::vector<std::pair<std::wstring, std::wstring>>;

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
// Hosting from TwoFly is for LAN and Steam only (no public internet servers): every game shows the Netwerk
// choice (lan, steam) and, for Steam, who may join (all, friends, invite). netEnabled/whoEnabled say whether
// TwoFly can pass that choice to the installed version of the game.
struct HostForm {
    bool name = false, map = false, type = false, max = false, pass = false;
    bool netEnabled = false, whoEnabled = false;
    std::vector<Choice> maps, types, whos, nets;
    std::vector<int> maxes;
    int defaultMax = 0;
    const wchar_t* nameLabel = L"Naam van de server";
    int nameMax = 40;
    std::vector<Extra> extras;
    const wchar_t* note = L"";  // what still has to be chosen in the game
};

// True when the installed version takes TwoFly's host/join switches (CoD4 0.5.0, GTA2 0.4.88, Death Rally
// 0.6.0, FIFA 98 0.3.0; an unknown version counts as new). Older exes get the old command lines.
bool HostSwitches(const Game& g);

// True when the installed version can host a Steam game that is open by invitation only (CoD4 0.5.0, Death Rally
// 0.6.0, FIFA 98 0.4.0).
bool InviteOnly(const Game& g);

// The form for this installed game (what its version can take from TwoFly).
HostForm HostFormFor(const Game& g);

// GTA2 hosts over the connection last chosen in GTA2 itself: protocol_selected in
// My Games\GTA2\gta2-settings.ini (read only). 0 LAN, 1 Steam (iedereen), 2 Steam (vrienden), -1 unknown.
int Gta2Protocol();

// What the Netwerk / Wie mag joinen choice means for this game right now ("" = nothing to say).
std::wstring HostNetNote(const Game& g, const std::wstring& net, const std::wstring& who);

// Form values by key: name, map, type, max, pass, who, net (ids from the Choice lists) and the Extra keys.
using HostValues = std::map<std::string, std::wstring>;

// Command line and environment that start the game straight into hosting with these values.
void HostCommand(const Game& g, const HostValues& v, std::wstring* args, Env* env);

// Joins a LAN/internet server by address. false: the game has no way to join from the command line
// (TwoFly then just starts it and the player picks the game in its own LAN list).
bool AddressJoin(const Game& g, const std::string& address, const std::wstring& password, std::wstring* args,
                 Env* env);

// Whether a join by address can carry a password for this game.
bool AddressJoinPassword(const Game& g);

// Joins a Steam lobby where the game takes it from the command line beyond Profile::joinArgs ("" = use joinArgs).
std::wstring SteamJoinArgs(const Game& g, const std::string& lobby, const std::wstring& password);

}  // namespace games
