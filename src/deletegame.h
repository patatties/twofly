#pragma once
// The red trash can on GAMES: deletes one installed game, exactly its own files. No window code here (main.cpp asks).
//
// - It is on the list of the private download link now (download::Offers): its files are deleted for good, since DOWNLOAD
//   brings them back: the exe, its .bin and .dat parts, the files that the list names for it, and what an update, a download
//   or a move left behind of those (.old, .new, .twofly.tmp, ...). Any other file stays, and then its folder stays too.
// - Everything else goes to the Recycle Bin: a game with its own folder as a whole, else the exe with its parts. A bin that
//   cannot take it (too big, switched off, a disk without one, files that are only online) means that nothing is deleted.
// - A folder that also holds another card, TwoFly itself or another scanned folder never goes as a whole.
// - Links to other places are not followed; saves and settings (Documents\My Games) are never touched.
//
// The exe goes first, so half a game is never a card. All files are opened before the first one goes: one that is in use
// means that nothing is deleted. My Games\TwoFly\delete-<pc>.job has what still has to go: after a crash or a power cut the
// next start, or the next delete, does the rest, but only files with the same size and date, and only while the exe is gone.
//
// Tests (TWOFLY_TESTMODE=1), see tools\test-delete.ps1: TWOFLY_TEST_FAILAT=[!]<step> (Step in the .cpp; "!" ends TwoFly
// there), TWOFLY_TEST_NOBIN=<n> (the bin refuses, from the n-th file on), TWOFLY_TEST_DELETEWAIT=<ms> (before the first file goes).
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "download.h"
#include "games.h"

namespace deletegame {

struct File {
    std::wstring path;
    uint64_t size = 0, time = 0;
    bool operator==(const File& o) const { return path == o.path && size == o.size && time == o.time; }
};

struct Plan {
    std::string refuse;            // why TwoFly does not delete it
    games::Game game;
    std::wstring exe, root;        // root: the scanned folder that it is in
    std::wstring folder;           // its own folder there, "" = a loose exe
    std::wstring shown;            // what the question names: the folder, or the exe
    bool again = false;            // it can be downloaded again: deleted for good. Else to the Recycle Bin
    bool whole = false;            //   the folder as a whole (shown)
    bool online = false;           // some of it is only online in OneDrive
    download::Offer offer;
    std::vector<File> files;       // the exe first
    uint64_t bytes = 0;
    std::vector<std::wstring> others, roots;  // the exes of the other cards; every scanned folder
    std::string macId;             // its app in GamesMac
    std::wstring macRoot;
};
// folder: the one that holds Games and GamesMac. Reads folder listings only, changes nothing.
Plan Look(const games::Game& g, const std::vector<games::Game>& cards, const std::wstring& folder);

struct Result {
    enum State {
        kDone,
        kKept,   // nothing is deleted; text says why
        kNoBin,  // nothing is deleted: the Recycle Bin cannot take it
        kHalf,   // the exe is gone, something else is still there: Rest(), or the next start
    } state = kDone;
    std::string text;
    bool othersStay = false;  // its folder is still there, with files that are not the game's
};
// Blocking (a worker thread). Looks again first: deletes only what the plan has.
Result Run(const Plan& plan);
// What a delete that was cut off left behind (kDone when there is nothing).
Result Rest(const std::vector<std::wstring>& roots, bool wait);
// Before the first scan: the same.
void Recover(const std::wstring& folder);

}  // namespace deletegame
