#pragma once
// The Games location on SETTINGS: the one folder where downloads go and that is always scanned, and moving the games when
// the player picks another one. Default %USERPROFILE%\TwoFly; another one is in twofly.ini [location], per PC, because
// My Games may be synced between PCs. The Games folder next to TwoFly.exe is something else and stays scanned as well.
//
// Moving is per game (Unit: its own folder as a whole, or a loose exe with its .bin and .dat parts), and a game is complete
// in at least one place at every moment:
// - the same disk: the folder is renamed (one step). Loose files get a second name (a hard link) in the new place first.
// - another disk, or out of a synced folder (a file that is renamed out of OneDrive stays a OneDrive placeholder): every
//   file is copied to "<file>.twofly-move.tmp", read back from the disk and compared (SHA-256), then all get their names,
//   the exe last, and only then the old files go, the exe first.
// Nothing at the new place is ever overwritten. My Games\TwoFly\move-<pc>.job keeps how far it is: a crash, a power cut or
// closing TwoFly costs at most one file, and the next start goes on. While there are still games in the old place that is
// scanned too (Folders).
//
// Tests (TWOFLY_TESTMODE=1), see tools\test-location.ps1: TWOFLY_TEST_MOVECOPY=1 (as if every folder is on another disk),
// TWOFLY_TEST_MOVERATE=<KB/s>, TWOFLY_TEST_MOVEFULL=<bytes> (then the disk is full), TWOFLY_TEST_FREE=<bytes>,
// TWOFLY_TEST_FAT32=1, TWOFLY_TEST_FAILAT=[!]<step> (Step in the .cpp; "!" ends TwoFly there).
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "games.h"

namespace location {

// ---------------------------------------------------------------- the place

// Where downloads go. "" on a Mac: there it is the Games folder, and only the Mac side knows where that really is.
std::wstring Folder();
// Folder() and, after a move that did not take everything along, the older places. All are scanned.
std::vector<std::wstring> Folders();
// After a scan that found these exes: an older place without a game is forgotten, and deleted when it is empty.
void Forget(const std::vector<std::wstring>& exes);
// The folder, or the disk that it is on, is not there now. Not for the default folder, which comes with the first game.
bool Gone();

// ---------------------------------------------------------------- the question

struct Unit {
    std::wstring root, name;           // root\name is what moves ...
    bool folder = true;
    std::vector<std::wstring> parts;   //   ... or, for a loose exe (name), these files in root
    std::vector<std::wstring> exes;    // below root: the ones on GAMES (none: an unfinished download)
    std::wstring title;
    std::string wrong;                 // why it cannot move
    uint64_t bytes = 0, online = 0;    // online: how much of it is only online in OneDrive
};
struct Source {
    std::wstring folder;
    bool synced = false;
    int games = 0, downloads = 0, onlineGames = 0;
    uint64_t bytes = 0, online = 0;
    std::vector<Unit> units;
};
struct Plan {
    std::string refuse;        // why this folder cannot be used
    std::wstring to;
    bool same = false;         // it is the location already: only what is still somewhere else moves
    std::vector<Source> from;  // the location now, and older places
    Source beside;             // the Games folder next to TwoFly.exe: only when the player says so
    std::string besideNo;      // why that one cannot come along
};
// picked: what the player chose. A folder with other things in it gets a folder TwoFly. games: the folder next to TwoFly.exe.
// Reads folder listings only, changes nothing.
Plan Look(const std::wstring& picked, const std::vector<games::Game>& cards, const std::wstring& games);

// ---------------------------------------------------------------- moving

// Posted to the window as LPARAM (Event*), from a thread.
struct Event {
    enum Kind {
        kAsk,    // may this one move now (no program of it runs, no update)? Answer() with yes or no
        kMoved,  // from -> to (a folder, or the exe of a loose game); what TwoFly keeps about it has moved along
        kKept,   // from stays where it is
        kOver,   // text: what to tell; Active() is false
    } kind;
    std::wstring from, to;
    std::string text;
    bool ok = true;
};
void Answer(bool yes);

void Start(const Plan& plan, bool beside, HWND wnd, UINT msg);
// Before the first scan: a game that is complete in the new place loses its last old files.
void Recover();
// After the first scan: goes on with a move that was cut off.
void Resume(HWND wnd, UINT msg);
void Cancel();  // puts back what is under way; what has moved stays moved
void Stop();    // TwoFly closes: the next start goes on

bool Active();
bool Pending();  // also when another TwoFly window does it
struct Progress {
    bool active = false, cancelling = false, waiting = false;  // waiting: until a game is closed
    bool online = false;                                       // the files come from OneDrive first
    bool elsewhere = false;                                    // another TwoFly window does it
    int number = 0, count = 0, percent = 0;
    std::wstring title, to;
};
Progress Now();

// Some program runs from this folder, or is this exe.
bool Running(const std::wstring& path);

// ---------------------------------------------------------------- on a Mac

// Only with TWOFLY_MAC_LOCATION=2 (macos/TwoFly.sh sets it when its helper can do this; an older Mac app does not): the Mac side
// picks the folder and moves the games (macos/gameslocation.sh), TwoFly shows and asks. The files are in
// %TWOFLY_MAC_DIR%\location; contract: README.md "Games location on a Mac".
bool MacOn();
struct Mac {
    bool ok = false;     // status.txt was read
    bool alive = false;  // written in the last 15 seconds
    std::string state;   // ready, gone, picking, picked, moving
    std::string id;      // of the request that it answers
    std::string path, to, from, error, note, game;
    int games = 0, percent = 0, number = 0, count = 0;
    uint64_t bytes = 0, free = 0;
    bool synced = false, canCancel = true;
    bool own = false;  // the player picked this folder on SETTINGS, so it is not a shared one
};
Mac ReadMac();
// lines: more for the request, as MacGames. The id of the request, "" = not written.
std::string SendMac(const std::string& action, const std::string& to = "", const std::string& lines = "");
// For "pick": what is on GAMES from this folder (C:\TwoFly\Games) and what of it is on the disk. *wrong: why it cannot move.
std::string MacGames(const std::wstring& folder, const std::vector<games::Game>& cards, std::string* wrong);

}  // namespace location
