#pragma once
// Private downloads: with a link that someone gave the player, GAMES also shows what that link offers and is not on this
// PC yet, and DOWNLOAD fetches it. Without a link nothing here does anything.
//
// A game goes to <games location>\<its folder> (location.h; on a Mac to the Games folder). <its folder> is the one that its
// paths on the list begin with, else its title. A download that is not finished stays where it began, unless the games move:
// then it waits (Hold), goes along (Moved) and goes on in the new place.
//
// The link is https://<host>/#<code>. GET /list.json gives the list, GET /c/<sha256> one chunk of a file; both with
// "Authorization: Bearer <code>". A wrong code is a 404. There are no ranges: a chunk (32 MB) is what is fetched again.
//
// - The link is kept in My Games\TwoFly\twofly.ini only. It can come with a copy of TwoFly.exe that someone made for his friends
//   (update::ExeNote): the first start puts it in the ini, because an update does not take it along. It is never logged
//   (util::Hide), never sent to another host (redirects are not followed) and never part of the feedback.
// - Every chunk is written to "<file>.twofly.tmp" next to where the file goes, and counts only when its SHA-256 is right.
//   Which chunks count is kept in My Games\TwoFly\downloads\<id>-<key>.job, so a stop or a crash loses at most what was
//   under way. At the end every file is read back and checked as a whole; then the files get their names, the exe last.
// - A file that is already there is never overwritten.
// - One game at a time, over four connections; the others wait.
//
// Tests (TWOFLY_TESTMODE=1): TWOFLY_TEST_LINK=<link> is used and not saved (http://127.0.0.1 is allowed),
// TWOFLY_TEST_FREE=<bytes> and TWOFLY_TEST_FAT32=1 replace what the disk says. See tests\test-download.cpp.
#include <windows.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "games.h"

namespace download {

struct Link {
    std::string base;  // "https://host" or "https://host:port"
    std::string code;
    bool ok() const { return !base.empty(); }
};
// Takes the link out of the text (also with words around it).
bool ParseLink(const std::string& text, Link* out);
Link Current();  // the player's link now; not ok() = there is none. The party service goes by the same one (party.cpp)

struct File {
    std::string path;  // relative, with '/'
    uint64_t size = 0;
    std::string sha;
    std::vector<std::string> chunks;
};
struct Spec {
    std::string id, title, version;
    uint64_t size = 0, chunk = 0;
    std::vector<File> files;
};

enum class Answer { Ok, Refused, Offline, Bad };
// Blocking. Entries that are not right (unsafe path, wrong numbers) are left out and logged.
Answer FetchList(const Link& link, std::vector<Spec>* out);

enum class State {
    Available,  // on the list, not asked for
    Waiting,    // another game is being downloaded, or the games are moving
    Loading,
    Offline,    // no connection (or the server is busy): goes on by itself
    Paused,
    Checking,   // reading the files back
    Placed,     // the files are in place; the list of games has to pick it up
    Failed,     // text says why
};
struct Item {
    std::string id, version;
    std::wstring name;
    const games::Profile* profile = nullptr;
    std::wstring exe;  // where the game's exe is or will be
    uint64_t size = 0, done = 0;
    State state = State::Available;
    int percent = 0;       // of the download, or of the check (Checking)
    int secondsLeft = -1;  // -1 = not known yet
    std::string text;      // Failed: why. Waiting: for what (the game before it)
};

// Before anything is logged: what is saved must not appear in the log.
void HideSavedLink();

// The link that came with this copy of TwoFly goes to twofly.ini, unless the player has one of his own or removed it. At the
// start, before there is a window: nothing else writes the link then. Without a writable ini it stays in the exe.
void SaveGivenLink();
// The exe does not have to carry this note (update::ExeNote) any more: its link is in twofly.ini, the player has one of his own
// or removed it, or there is no link in the note.
bool NoteIsKept(const std::string& note);

// folder: the one that holds Games (used on a Mac). msg is posted to wnd when a state or the list changes. Reads the saved link, picks up
// the unfinished downloads and asks for the list.
void Start(HWND wnd, UINT msg, const std::wstring& folder);

enum class ListState { None, Asking, Ok, Refused, Offline, Bad };  // None: there is no link
ListState List();
bool HasLink();
void SetLink(const Link& link, const std::vector<Spec>& list);  // saves it
void RemoveLink();                                              // also drops unfinished downloads
void Refresh();                                                 // asks for the list again, on a thread

std::vector<Item> Items();  // what is on the list and what is under way, by name
bool Active();              // a download is running: the cards change all the time
bool Unfinished();          // there are downloads that RemoveLink would drop

bool Get(const std::string& id);  // DOWNLOAD, RESUME and TRY AGAIN. False: another TwoFly window is downloading
void Pause(const std::string& id);
void Cancel(const std::string& id);  // deletes what was downloaded
void Forget(const std::string& id);  // a Placed game is on GAMES and its update has been tried

// For location.cpp, while the games move. Hold(true) waits until nothing is written any more; what is asked for waits.
void Hold(bool on);
bool Mine();  // this TwoFly does the downloads (not another window)
// The downloads that are not finished in this games location: the folder below it, and the name.
std::vector<std::pair<std::wstring, std::wstring>> Unfinished(const std::wstring& base);
// This folder is below another games location now: a download in it goes on there. Also before Start.
void Moved(const std::wstring& from, const std::wstring& to, const std::wstring& folder);

// This installed game can be downloaded again: it is on the list now, with this exe. Never for a game that TwoFly does not
// know, nor for a player's own original game folder, whose exe can have the same name.
struct Offer {
    std::string id;
    std::wstring exe;                 // as on the list, with '\\': "Folder\Game.exe" or "Game.exe"
    std::vector<std::wstring> files;  // all of them, that one too
};
bool Offers(const games::Game& g, Offer* out);

void Stop();  // TwoFly closes: at most 1.5 seconds for what is under way. The next start goes on

}  // namespace download
