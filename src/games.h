#pragma once
// The games TwoFly knows: a built-in profile per game (exe name, GitHub repo, Steam lobby tag and
// the command lines to play, join and host), and the scan of the games folder.
#include <windows.h>

#include <string>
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
    const wchar_t* joinArgs;   // join a Steam lobby: {lobby} = lobby id, {account} = host's account id
    const wchar_t* hostArgs;   // open the game where you host (its own host screen)
    const wchar_t* hostHow;    // one line for the HOST tab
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
};

// Every .exe in the folder and one level of subfolders, known games first. TwoFly itself is skipped.
std::vector<Game> Scan(const std::wstring& folder);

// Slow part, for a worker thread: local version from the exe (only when it is on disk) and the
// newest release from GitHub (cached for 15 minutes in My Games\TwoFly\cache\releases.txt).
void ReadVersions(Game& g);

// "0.4.39" < "0.4.87"; unknown parts count as 0.
int CompareVersions(const std::string& a, const std::string& b);

// Starts the game from its own folder. args may be empty. Returns the process handle (caller closes) or null.
HANDLE Launch(const Game& g, const std::wstring& args);

}  // namespace games
