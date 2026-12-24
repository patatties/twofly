#pragma once
// Games that come and go while TwoFly is open: what a new scan of the games folder changes in the list, and a
// cheap watch on that folder. No window code here (main.cpp keeps its indices right with Result::where).
#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "games.h"

namespace rescan {

struct Result {
    std::vector<games::Game> games;  // the new list, in card order
    std::vector<int> where;          // old index -> new index, -1 = gone
    std::vector<int> fresh;          // new indices that are new or changed: read their versions (again)
    std::vector<std::wstring> added; // names, for the status line
    std::vector<std::string> log;    // what changed, one line each
    bool changed = false;            // games were added, removed or renamed
    bool again = false;              // look again in a few seconds (an exe is being copied, or has just gone)
};

// What Merge remembers between scans.
struct Memory {
    std::map<std::wstring, ULONGLONG> gone;  // exe -> when a scan first missed it
    std::set<std::wstring> copying;          // exes that were still being written (logged once)
};

// old: the list now. found, busy: from games::Scan. pinned: old indices that stay whatever the scan says (TwoFly
// is updating them, and swaps the file). A missing exe goes only when it is still missing 2.5 s later: updaters
// take an exe away for a moment. An exe with a new name but the same size and time is the same game, renamed.
Result Merge(const std::vector<games::Game>& old, const std::vector<games::Game>& found,
             const std::vector<std::wstring>& busy, const std::set<int>& pinned, Memory* memory, ULONGLONG now);

// Posts msg to wnd when a file or folder in this folder (or below) is added, removed, renamed or changes size.
// Runs on its own thread until the process ends or the folder goes; does nothing when the folder cannot be watched, or is
// already.
void Watch(const std::wstring& folder, HWND wnd, UINT msg);

}  // namespace rescan
