#pragma once
// Is a game that TwoFly started still being played? Looks at the real processes every second, so there is no event to
// miss. What counts is the game itself with a window. Launchers count until the game has shown up; helpers (Steam, crash
// handlers, a browser, Explorer) never do, nor does a game that stays behind without a window. No process is ever ended.
#include <windows.h>

#include <string>
#include <vector>

namespace running {

enum State {
    kOver = 0,     // not being played (any more); something of it may still be open
    kPlaying = 1,  // it is, after all: a window came back, or its launcher started it again
    kDone = 2,     // no process of it is left, helpers aside
};

// Follows a game from its first process on. Takes both handles (job: nullptr = the process could not be put in one).
// Posts msg with WPARAM run and LPARAM State when that changes; it starts as kPlaying. id: games::Profile ("" = unknown).
// plain: the exe is the game itself (a player's own game folder), not one of our one-file builds.
void Follow(HANDLE process, HANDLE job, const std::string& id, bool plain, const std::wstring& exe, const std::wstring& name,
            HWND wnd, UINT msg, unsigned run);

// File name of a program of this game that runs now, whoever started it ("" = none). For changing a one-file build, whose
// game runs from another folder than the exe. folder: only a program that runs from there (or of which Windows does not
// say where it runs from); "" = from anywhere.
std::string GameProcess(const std::string& id, const std::wstring& folder = L"");

// Process numbers of this run that are still known to its watcher: the started program, its children and the game
// itself when Steam or another program outside the job started it (found by name). For overlays that follow the game.
std::vector<DWORD> Processes(unsigned run);

}  // namespace running
