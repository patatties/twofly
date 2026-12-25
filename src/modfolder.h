#pragma once
// "Bring your own game": a player's own, unmodified game folder in the games folder. TwoFly recognizes it, and for
// Death Rally and GTA2 it can put the mod in it and take it out again. TwoFly downloads mod files only (the mod's
// GitHub release, and dgVoodoo2 from its maker for GTA2), never game files, and never runs a downloaded script:
// it does the file steps of the mod's own install.ps1 / uninstall.ps1 itself.
//
// Everything that is replaced is first copied to My Games\TwoFly\mods\<game>-<folder id>\backup, with a manifest of
// the old and new SHA-256 of every file. A change is all or nothing: new files are written as <name>.twofly-new,
// swapped in by renaming (the old one waits as <name>.twofly-old), and a journal lets TwoFly roll back even when it
// was killed halfway. Tests: TWOFLY_TEST_MODSOURCE (gameupdate.h) and TWOFLY_TEST_FAILAT=<step> (Step() in the .cpp).
#include <functional>
#include <string>
#include <vector>

#include "games.h"

namespace modfolder {

using Progress = std::function<void(int)>;

// For games::Scan: marks the original (or modded) game folders among the exes found, by file names, sizes and dates
// only, and drops their helper programs, so that one folder is one card. tops: folders that hold several games.
void Recognize(std::vector<games::Game>* found, const std::vector<std::wstring>& busy,
               const std::vector<std::wstring>& tops);

// Worker thread: reads the files (hashes are cached by path, size and date) and sets plain, note, localVersion,
// updateBlock and running. A folder that turns out to be one of our one-file builds gets plain = No.
// Never opens a file that is only online in OneDrive.
void Inspect(games::Game* g);

// TwoFly can put the mod in a plain folder of this game.
bool Supported(const std::string& id);

// The name of the mod as shown ("Death Rally Online").
std::wstring ModName(const std::string& id);

// A dialog to show before anything changes. error: why it cannot be done ("" = it can).
struct Plan {
    bool remove = false;
    std::string error;
    std::wstring title, text, yes;
    std::wstring check;  // REMOVE: a checkbox for files that someone changed since ("" = there are none)
    std::string version, url, sha;
    unsigned long long size = 0;
};
Plan PrepareInstall(const games::Game& g);  // asks GitHub for the newest release; changes nothing
Plan PrepareRemove(const games::Game& g);   // file reads only

// Blocking (worker thread). false: the folder is as it was; msg says why.
bool Install(const games::Game& g, const Plan& plan, const Progress& progress, std::string* msg);
bool Update(const games::Game& g, const Progress& progress, std::string* msg);
// The games location changed (location.h): this folder, or the one it was in, is somewhere else now. Its record goes along.
void Moved(const std::wstring& from, const std::wstring& to);
// This folder was deleted. Its record goes to the Recycle Bin too: it holds the player's own files that the mod replaced.
void Forget(const std::wstring& folder);
// changedToo: also put back or delete the files that were changed by someone else since (Plan::check).
bool Remove(const games::Game& g, bool changedToo, const Progress& progress, std::string* msg);

}  // namespace modfolder
