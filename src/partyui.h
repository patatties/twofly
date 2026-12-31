#pragma once
// The LAN PARTY tab: what it shows and what its buttons do. The party itself is party.h; what has to do with the games on this PC
// (is it here, is it the right version, start it) is in partymain.h, and gets here through Calls.
//
// Text of other players is only ever drawn (Plain): never a link, a path, a file or a command line.
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "party.h"

namespace partyui {

using KeyAnswer = party::KeyAnswer;

// The party that the tab shows: party.h, or in the tests a made-up one (tests\app.cpp).
struct Service {
    decltype(&party::IsReady) isReady = &party::IsReady;
    decltype(&party::Now) now = &party::Now;
    decltype(&party::Name) name = &party::Name;
    decltype(&party::SetName) setName = &party::SetName;
    decltype(&party::Start) start = &party::Start;
    decltype(&party::Join) join = &party::Join;
    decltype(&party::LooksLikeCode) looksLikeCode = &party::LooksLikeCode;
    decltype(&party::Leave) leave = &party::Leave;
    decltype(&party::Playing) playing = &party::Playing;
    decltype(&party::Open) open = &party::Open;
    decltype(&party::Close) close = &party::Close;
    decltype(&party::Announce) announce = &party::Announce;
    decltype(&party::Withdraw) withdraw = &party::Withdraw;
    decltype(&party::Say) say = &party::Say;
    decltype(&party::Pin) pin = &party::Pin;
    decltype(&party::Look) look = &party::Look;
    // The keys that somebody hands out in his party (partykeys.h).
    decltype(&party::OfferKeys) offerKeys = &party::OfferKeys;
    decltype(&party::KeyHolders) keyHolders = &party::KeyHolders;
    decltype(&party::AskKey) askKey = &party::AskKey;
    unsigned short firstPort = 0;  // tests: where a hosted game answers (hosted.h), 0 = where it always does
};
Service& Use();

// What stands on the row of an open game: one line, and one button.
struct GameRow {
    enum Tone { kCalm, kWait, kBad } tone = kCalm;
    std::wstring line;    // "" = nothing to say
    std::wstring button;  // "" = none
    bool on = true;       // the button can be pressed
    int percent = -1;     // of a download or update that is running
};

// A game on this network that is not in the party: any TwoFly game that its own LAN list knows.
struct LanGame {
    int arg = 0;  // for joinLan
    std::wstring title, line;
};

struct Tools {  // the drawing of main.cpp
    int (*s)(int) = nullptr;  // pixels at 96 dpi -> on this screen
    void (*fill)(HDC, const RECT&, COLORREF) = nullptr;
    void (*round)(HDC, const RECT&, COLORREF, COLORREF, int) = nullptr;
    int (*text)(HDC, const std::wstring&, RECT, HFONT, COLORREF, UINT) = nullptr;
    int (*width)(HDC, const std::wstring&, HFONT) = nullptr;
    void (*hit)(const RECT&, int) = nullptr;  // a click there calls Act with this number
    HFONT *card = nullptr, *body = nullptr, *small_ = nullptr, *link = nullptr, *button = nullptr, *big = nullptr;
};

struct Calls {  // the games, and the rest of TwoFly
    std::function<GameRow(const party::Game&)> row;
    std::function<void(const std::string&)> joinGame;  // party::Game::id. Also downloads or updates it first
    std::function<std::vector<LanGame>()> lan;
    std::function<void(int)> joinLan;
    std::function<void()> lookAgain, host, addLink;
    std::function<std::wstring(const std::string&)> gameName;                    // of a profile id
    std::function<std::wstring(const std::string&, const std::string&)> mapName;  // game id, map
    std::function<bool()> online;                                                 // false: a link, but no connection now
    std::function<bool(const std::wstring&)> ask;                                 // Yes or No
    std::function<bool()> seen;  // somebody can be looking: TwoFly is the window in front
    std::function<void(const std::string&)> copy;
    std::function<void()> layout;  // the native fields have to move
};

void Create(HWND wnd, HINSTANCE inst, const Tools& tools, const Calls& calls);  // the fields: once
void SetFonts();
void Layout(const RECT& area, bool visible);
void Paint(HDC dc, const RECT& area);

void Changed(unsigned what);  // party::Changed
void Opened();                // the tab was opened, or TwoFly came to the front on it
bool InParty();
int Unread();                 // messages of others that were not on the screen yet

void Act(int number);                         // a click on what Tools::hit was told
bool Do(const std::string& what, const std::string& arg = "");  // the same by name, for the tests
bool Command(int id, int code);               // WM_COMMAND of one of the fields
bool Enter(HWND focus);                       // Enter; false: it is not for this tab
bool Escape();
bool Key(WPARAM key);                         // arrows and page keys, when no field has the focus
void Wheel(int lines, POINT p);
bool Down(POINT p);  // true: a scroll bar was taken. Then Move until Up
void Move(POINT p);
void Up();
void Menu(POINT p, POINT screen);  // the right button, on a message: Copy and Pin

std::wstring Plain(const std::string& utf8, size_t most = 400);  // one line, without anything that is no letter
std::string Dump();  // the tab as text, for the tests

constexpr int kFirstControl = 500, kLastControl = 509;

}  // namespace partyui
