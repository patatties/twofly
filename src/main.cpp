// TwoFly v2: a tool for LAN parties, and an extension for good old multiplayer games.
// Opening screen as on the old TwoFly CD, then four tabs: GAMES, LAN PARTY (partyui.h, with the HOST form behind it), ONLINE and SETTINGS.
// TwoFly starts the exe of a game with the right command line; it changes a game only for UPDATE (gameupdate.cpp)
// and for INSTALL MOD / REMOVE MOD on a player's own game folder (modfolder.cpp).
// TwoFly never closes or minimises itself: only the user closes it.
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "feedback.h"
#include "cloud.h"
#include "deletegame.h"
#include "download.h"
#include "fps.h"
#include "gameupdate.h"
#include "games.h"
#include "gamesmac.h"
#include "hosted.h"
#include "join.h"
#include "location.h"
#include "mac.h"
#include "modfolder.h"
#include "party.h"
#include "partykeys.h"
#include "partyui.h"
#include "rescan.h"
#include "resource.h"
#include "running.h"
#include "servers.h"
#include "update.h"
#include "util.h"

#ifndef TWOFLY_VERSION
#define TWOFLY_VERSION "0.0.0-dev"
#endif

int RunSteamWorker(const std::wstring& dllPath);

namespace {

// The opening screen: what TwoFly is and what it does. Keep the list in step with each release (CLAUDE.md,
// Releasen); the CD joke stays last. TwoFly is a tool: never say that it contains or ships games.
const wchar_t* const kIntro[] = {
    L"Your sidekick for LAN parties,",
    L"and an extension for good old multiplayer games.",
};
const wchar_t* const kFeatures[] = {
    L"finds games on LAN, Steam and the internet",
    L"one LAN PARTY with your friends, in one room or far apart",
    L"hosts and joins, without digging through menus",
    L"keeps your games up to date",
    L"sends debug logs to Discord",
    L"on a Mac: sets up what it needs (MAC tab)",
    L"0 CDs to burn",
};

// ---------------------------------------------------------------- state

enum Screen { kSplash, kGames, kJoin, kHost, kSettings, kMac, kPartyTab };  // kJoin: ONLINE. kHost: the form behind LAN PARTY
enum Action {
    kNone, kAccept, kTabGames, kTabJoin, kTabHost, kTabSettings, kPlay, kSettingsGame, kUpdateGame, kFilter, kSource,
    kRow, kJoinBtn, kRefresh, kFavBtn, kAddrBtn, kHostPick, kHostGo, kCheckUpdate, kDoUpdate, kLogPick, kLogDefault,
    kLogOpen, kSend, kSortCol, kFilterMenu, kToggle, kClearFilters, kModInstall, kModRemove, kHideRun, kOpenGames,
    kCheckGames, kNotes, kOwnNotes, kCheckOne, kFpsToggle, kGamesView,
    kTabMac, kMacInstall, kMacUndo, kMacRefresh,
    kDlGet, kDlPause, kDlCancel, kLinkEdit, kLinkRemove,
    kLocPick, kLocOpen, kLocRest, kLocCancel,
    kDeleteGame,
    kHostRules, kRuleReset, kHardcore,
    kTabParty, kParty, kHostBack, kHostOwn, kPartyKeys  // kParty: partyui::Act(arg)
};

constexpr UINT WM_STEAMLINE = WM_APP + 1;    // LPARAM std::string*
constexpr UINT WM_VERSIONS = WM_APP + 2;     // LPARAM Versions*
constexpr UINT WM_GAMESTATE = WM_APP + 3;    // WPARAM run (Running::id), LPARAM running::State
constexpr UINT WM_SERVERROW = WM_APP + 4;    // WPARAM scan id, LPARAM servers::Server*
constexpr UINT WM_SERVERDONE = WM_APP + 5;   // WPARAM scan id, LPARAM std::string*
constexpr UINT WM_UPDATED = WM_APP + 6;      // WPARAM update::Result, LPARAM std::string*
constexpr UINT WM_CHECKED = WM_APP + 7;      // WPARAM ok, LPARAM std::string* (newest version)
constexpr UINT WM_FEEDBACK = WM_APP + 8;     // WPARAM ok, LPARAM std::string* (error)
constexpr UINT WM_GAMEUPDATED = WM_APP + 9;  // LPARAM GameUpd* (done)
constexpr UINT WM_GAMEUPDPROG = WM_APP + 10; // LPARAM GameUpd* (percent)
constexpr UINT WM_FOLDER = WM_APP + 11;      // something changed in the games folder
constexpr UINT WM_SCANNED = WM_APP + 12;     // LPARAM Scanned*
constexpr UINT WM_MODPLAN = WM_APP + 13;     // LPARAM ModPlan*
constexpr UINT WM_MACDONE = WM_APP + 14;     // LPARAM MacDone* (the macOS helper answered a request)
constexpr UINT WM_MACRUN = WM_APP + 15;      // LPARAM gamesmac::Update* (a game started through GamesMac)

constexpr UINT WM_DOWNLOAD = WM_APP + 16;    // a private download or its list changed (download.h)
constexpr UINT WM_LINKTRIED = WM_APP + 17;   // to the link dialog: WPARAM download::Answer
constexpr UINT WM_GAMESMOVE = WM_APP + 18;   // LPARAM location::Event* (the games move to another location)
constexpr UINT WM_GAMEDELETED = WM_APP + 19; // LPARAM deletegame::Result*
constexpr UINT WM_PARTY = WM_APP + 30;       // WPARAM party::Changed
constexpr UINT WM_PARTYHOST = WM_APP + 31;   // LPARAM PartyAnswer* (partymain.h)

// Timers: 1 screenshot, 2 the running time, 3 repaint after a burst of rows, and for the games folder:
constexpr UINT_PTR kTimerHourly = 4, kTimerFolder = 5, kTimerApply = 6, kTimerPlan = 7, kTimerTestPlay = 8,
    kTimerCheck = 9, kTimerTestNotes = 10, kTimerFps = 11, kTimerMac = 12, kTimerMacTest = 13,
    kTimerDownload = 14, kTimerList = 15, kTimerTestDownload = 16, kTimerMove = 17, kTimerTestMove = 18, kTimerDeleted = 19, kTimerTestDelete = 20,
    kTimerParty = 30, kTimerPartyKey = 31;

enum ControlId {
    IDC_H_NAME = 200, IDC_H_MAP, IDC_H_TYPE, IDC_H_MAX, IDC_H_PASS, IDC_H_WHO, IDC_H_NET,
    IDC_H_XCOMBO = 220, IDC_H_XEDIT = 240,  // + extra index (games::Extra)
    IDC_S_GAME = 300, IDC_S_MSG, IDC_S_LOGS,
    IDC_J_SEARCH = 400, IDC_H_SEARCH
};
enum MenuId { IDM_JOIN = 1, IDM_FAV, IDM_COPY };

const COLORREF kSplashBg = RGB(74, 247, 231), kSplashText = RGB(0, 61, 26), kSplashGreen = RGB(0, 107, 46),
               kLink = RGB(208, 0, 0);
const COLORREF kBg = RGB(14, 31, 29), kPanel = RGB(22, 48, 44), kAccent = RGB(72, 245, 230),
               kGreen = RGB(31, 193, 90), kText = RGB(230, 245, 242), kMuted = RGB(159, 194, 188),
               kAmber = RGB(245, 185, 66), kRowAlt = RGB(19, 41, 38), kSel = RGB(36, 80, 73),
               kDarkText = RGB(6, 38, 18), kLine = RGB(46, 90, 83), kEdit = RGB(10, 24, 22),
               kRed = RGB(255, 120, 110), kTrash = RGB(232, 72, 66);

using join::Row;  // one line in the JOIN list

// What a worker found out about one game, by exe path: the list may have changed in the meantime.
struct Versions {
    games::Game g;
    unsigned round = 0;                                    // the ReadVersionsAsync it belongs to
    bool skipped = false;                                  // TwoFly is changing its files: g says nothing new
    bool last = false;                                     // the round is over:
    releases::Answer answer = releases::Answer::Cached;    //   the worst answer GitHub gave in it
};

struct Hit {
    RECT r;
    Action action;
    int arg;
};

HINSTANCE g_inst;
HWND g_wnd;
double g_scale = 1.0;
Screen g_screen = kSplash;
HBITMAP g_head;
HFONT g_fTitle, g_fTab, g_fCard, g_fBody, g_fSmall, g_fButton, g_fBig, g_fSerif, g_fSerifBold, g_fCourier,
    g_fSerifU, g_fLink, g_fSmallU;
HBRUSH g_brEdit, g_brBg;

// The MAC tab (macOS only, TWOFLY_MAC=1; mac.h): the last status.txt, and the request that is running.
struct MacResult {
    std::string verb, item, message;
    bool timedOut;
    int exitCode;
};
bool g_macOn = false;
mac::Snapshot g_mac;
bool g_macBusy = false, g_macRefreshing = false;
std::string g_macWorkId, g_macWorkItem, g_macProgress, g_macMsg;
ULONGLONG g_macMsgUntil = 0;

std::wstring g_folder;
std::vector<games::Game> g_games;
// GamesMac (macOS only, gamesmac.h): the packages in GamesMac next to Games. A usable one is the route of its game's card.
std::vector<gamesmac::Package> g_macs;
unsigned long long g_macsChanged = 0;  // gamesmac::Changed at the last look
std::map<int, int> g_gameUpdating;      // index into g_games -> percent of the update running for it
std::map<int, std::string> g_gameUpdErr;  // index into g_games -> why its last update failed
std::map<int, Action> g_gameOp;         // index into g_games -> what runs or failed: kUpdateGame, kModInstall, kModRemove
// The scan of the games folder while TwoFly is open (rescan.h).
struct Scanned {
    std::vector<games::Game> games;
    std::vector<std::wstring> busy;
    std::vector<gamesmac::Package> macs;  // GamesMac, on a Mac
    bool ok = true, full = false, check = false;
    unsigned moves = 0;                   // g_moves when it began
};
rescan::Memory g_scanMemory;
std::unique_ptr<Scanned> g_scanned;  // a result that waits for an open dialog or menu
bool g_rescanning = false, g_rescanAgain = false, g_rescanFull = false, g_rescanCheck = false, g_folderTimer = false;
ULONGLONG g_lastRescan = 0;
// Private downloads (download.h): the cards behind the installed games.
std::vector<download::Item> g_offers;
std::vector<std::string> g_offerIds;  // Hit::arg of their buttons; only grows, so an old hit never means another game
// A game that was just downloaded gets its normal UPDATE first (what the link holds may be older than the newest
// release), and PLAY after that. By exe path (Key).
struct Settling {
    std::string id;         // download::Item
    bool updating = false;  // UPDATE runs
};
std::map<std::wstring, Settling> g_settling;
std::set<std::wstring> g_notUpdated;  // that update did not work: PLAY, and UPDATE to try again
std::wstring Key(std::wstring exe) {
    if (!exe.empty()) CharLowerBuffW(&exe[0], (DWORD)exe.size());
    return exe;
}
bool IsSettling(const games::Game& g) { return !g_settling.empty() && g_settling.count(Key(g.exe)) > 0; }

// JOIN lists this game: TwoFly knows it, and on a Mac it has a Mac app.
bool ShowsGame(const std::string& id) {
    const games::Profile* p = games::ById(id);
    return p && gamesmac::Shows(g_macs, p);
}
// GAMES without games on a Mac.
std::wstring MacOnlyText() {
    std::wstring names;
    for (const auto& p : games::Profiles())
        if (p.macApp) names += (names.empty() ? L"" : L", ") + std::wstring(p.name);
    return L"On a Mac TwoFly shows the games that have a Mac app: " + names + L".";
}

// The games are moving to another location (location.h).
std::vector<std::wstring> g_moving;  // the exes of the game that is on its way now
unsigned g_moves = 0;                // counts the games that have moved: a scan from before that is old
std::string g_locMsg;                // below the location on SETTINGS
bool g_locBad = false, g_locGone = false;
location::Mac g_macLoc;              // on a Mac: what the Mac side says about it
std::atomic<bool> g_macMoving{false};  // on a Mac: the games are moving, or were just asked to
bool IsMoving(const games::Game& g);

// The red trash can (deletegame.h). One game at a time.
std::wstring g_deleting;                         // Key of the exe, until a scan has seen that it is gone
bool g_deleteBusy = false;                       // from the question until what became of it is known
std::atomic<bool> g_deleteRuns{false};           // the thread is at work
std::map<std::wstring, std::string> g_keptBecause;  // by Key: why it could not be deleted
int g_hotTrash = -1;                             // the mouse is on the one of this card
bool IsDeleting(const games::Game& g) { return !g_deleting.empty() && g_deleting == Key(g.exe); }

bool Locked(const games::Game& g) { return IsSettling(g) || IsMoving(g) || IsDeleting(g); }  // no PLAY, and nothing may change its files

// CHECK FOR UPDATES on GAMES, and the same line for the checks that TwoFly does by itself.
struct Check {
    bool pressed = false;          // the button was pressed and that check is not over yet
    unsigned round = 0;            // the round that the progress is about, 0 = none
    int done = 0, total = 0;
    ULONGLONG again = 0;           // GetTickCount64 from when the button works again
    releases::Answer problem = releases::Answer::Cached;  // why GitHub gave no answer last time (Cached, Fresh: it did)
};
Check g_check;
std::vector<Row> g_lobbies;     // Steam
std::vector<Row> g_servers;     // LAN and internet
std::vector<servers::Favorite> g_favs;
unsigned g_scanId = 0;
bool g_scanning = false, g_steamSearching = false;
std::string g_steamStatus = "Steam: connecting...", g_serverStatus;
std::string g_status;
// Check on a card: the games that are being asked now, and when each may be asked again (a few seconds apart).
std::set<std::wstring> g_checkingOne;
std::map<std::wstring, ULONGLONG> g_checkOneAgain;
int g_filter = -1;     // profile index, -1 = all
int g_source = 0;      // 0 all, 1 steam, 2 lan, 3 internet, 4 favorites (saved as this number)
std::string g_selId;   // game + "|" + key of the selected row
int g_scroll = 0;      // first visible row (JOIN) or pixel offset (GAMES)
RECT g_gamesTrack{}, g_gamesThumb{};  // the GAMES scroll bar, as last drawn (for dragging)
int g_gamesScrollMax = 0;             // largest g_scroll on GAMES
bool g_scrollDrag = false;
int g_scrollGrab = 0;                 // where the thumb was grabbed, in pixels
bool g_gamesList = false;             // GAMES shows compact rows instead of cards (twofly.ini [games] view=list)
RECT g_joinTrack{}, g_joinThumb{};    // the JOIN list's scroll bar, as last drawn
int g_joinScrollMax = 0;              // largest g_scroll on JOIN (first row)
bool g_joinDrag = false;
int g_joinGrab = 0;
int g_hostPick = -1;   // index into g_games
bool g_hostOwn = false;  // HOST in a party: the player wants the whole form, and no party
bool PartyCanHost(const std::string& id);
bool PartyCanHost(const games::Game& g);
bool HostsForParty();    // the form is for a game that goes through the party (partymain.h)
std::wstring g_hostSearch;  // "Choose a game" search on HOST
int g_hostScroll = 0;  // first visible game in the HOST chooser
RECT g_hostTrack{}, g_hostThumb{};  // the HOST chooser's scroll bar, as last drawn
int g_hostScrollMax = 0;
bool g_hostDrag = false;
int g_hostGrab = 0;
std::vector<Hit> g_hits;
std::vector<Row> g_view;  // JOIN rows in drawing order

// JOIN sorting and filters per game (join.cpp), remembered in twofly.ini [join.<game>].
std::map<std::string, join::State> g_join;
std::set<join::Col> g_unsent;  // columns that no game in the list sends (yet)
int g_total = 0;               // rows before the filters (for "N of M")
HWND g_jSearch;
std::map<join::Col, std::vector<std::string>> g_choices;  // what the filter menus offer (values in the list)

HANDLE g_steamProc, g_steamIn;

// The games TwoFly started, oldest first, until no process of them is left (running.cpp).
struct Running {
    unsigned id = 0;
    int game = -1;          // index into g_games, -1 = gone from the list
    std::wstring name;
    std::string what;
    DWORD start = 0;
    DWORD pid = 0;          // the process TwoFly started; fps.cpp follows it and the children it spawns
    bool playing = true;    // false: closed, but something of it is still open in the background
    bool hidden = false;    // the user took it off the bar
    // GamesMac: started through the Mac helper (gamesmac.h) on another Wine; TwoFly cannot see its processes, the
    // helper's status file says how it goes. starting: the helper is still getting the runtime or the prefix ready.
    std::string macId;
    bool starting = false;
    std::wstring detail;    // the helper's line while it starts ("Getting the Apple Silicon runtime (once): 42%")
};
std::vector<Running> g_runs;
unsigned g_lastRun = 0;                  // Running::id of the newest run
std::atomic<bool> g_gameRunning{false};  // one is in the bar
bool g_showFps = true;                   // discreet FPS counter over games started here (SETTINGS; twofly.ini showfps)

std::vector<DWORD> RunRoots() {
    std::vector<DWORD> roots;
    for (const auto& r : g_runs) {
        if (r.pid) roots.push_back(r.pid);
        // Steam and other programs outside our job start the game themselves; the watcher knows that process by name.
        for (DWORD pid : running::Processes(r.id))
            if (pid && std::find(roots.begin(), roots.end(), pid) == roots.end()) roots.push_back(pid);
    }
    return roots;
}

// The newest game in the bar, nullptr = none.
const Running* Playing(int* count = nullptr) {
    const Running* last = nullptr;
    if (count) *count = 0;
    for (const auto& r : g_runs)
        if (r.playing && !r.hidden) {
            last = &r;
            if (count) ++*count;
        }
    return last;
}
bool IsPlaying(int game) {
    return std::any_of(g_runs.begin(), g_runs.end(), [&](const Running& r) { return r.game == game && r.playing && !r.hidden; });
}
// Some program of it is still open, in the bar or not.
bool IsOpen(int game) {
    return std::any_of(g_runs.begin(), g_runs.end(), [&](const Running& r) { return r.game == game; });
}

// Self-update and SETTINGS.
bool g_startupUpdate = false, g_checking = false, g_updating = false, g_sending = false;
std::string g_latest, g_updateMsg, g_sendMsg;

HWND g_hName, g_hMap, g_hType, g_hMax, g_hPass, g_hWho, g_hNet, g_hSearch, g_sGame, g_sMsg, g_sLogs;
int g_formGame = -1;           // the game whose values are in the host form
int g_formFresh = -1;          // FormKind of that game when the form was filled
games::HostForm g_form;        // the form of g_formGame (per installed version)
constexpr int kExtras = 8;
std::vector<games::HostRule> g_rules;
bool g_editRules = false;
std::wstring g_ruleSection;
HWND g_hXCombo[kExtras], g_hXEdit[kExtras];  // the game-specific fields (games::Extra)
std::vector<int> g_sGameIndex;  // SETTINGS game choice -> index into g_games (-1 = TwoFly)

int S(int v) { return (int)(v * g_scale + 0.5); }

std::wstring W(const std::string& s) { return util::W(s); }

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf, n) : std::wstring();
}

// A Yes/No question. Windows names the buttons in its own language: rename them, TwoFly is in English.
LRESULT CALLBACK YesNoHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE && GetDlgItem((HWND)wp, IDYES)) {
        SetDlgItemTextW((HWND)wp, IDYES, L"&Yes");
        SetDlgItemTextW((HWND)wp, IDNO, L"&No");
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
bool AskYesNo(const std::wstring& text, const wchar_t* title, UINT icon) {
    HHOOK hook = SetWindowsHookExW(WH_CBT, YesNoHook, nullptr, GetCurrentThreadId());
    int answer = MessageBoxW(g_wnd, text.c_str(), title, MB_YESNO | icon | MB_DEFBUTTON2);
    if (hook) UnhookWindowsHookEx(hook);
    return answer == IDYES;
}

std::string RowId(const Row& r) { return r.game + "|" + r.key; }

// ---------------------------------------------------------------- MAC tab: requests to the macOS helper (mac.h)

std::string MacReminder() { return g_macOn ? mac::ReminderFor(g_mac) : std::string(); }

void MacSay(const std::string& text) {
    g_macMsg = text;
    g_macMsgUntil = GetTickCount64() + 15000;
}

// Reads status.txt and the heartbeat again; repaints only when something is different.
void MacReload() {
    mac::Snapshot s = mac::Load();
    const bool same = s.raw == g_mac.raw && s.alive == g_mac.alive && s.ok == g_mac.ok && s.error == g_mac.error;
    g_mac = std::move(s);
    if (!same) InvalidateRect(g_wnd, nullptr, FALSE);
}

// Sends one request and waits for its .done on a thread; the answer comes back as WM_MACDONE.
bool MacSend(const std::string& verb, const std::string& item) {
    const std::string id = mac::Send(item.empty() ? verb : verb + " " + item);
    if (id.empty()) {
        MacSay("Could not write the request for the macOS helper");
        return false;
    }
    util::Log("mac: request " + id + ": " + verb + (item.empty() ? "" : " " + item));
    if (verb != "refresh") g_macBusy = true, g_macWorkId = id, g_macWorkItem = item, g_macProgress.clear();
    HWND wnd = g_wnd;
    std::thread([wnd, id, verb, item] {
        auto* r = new MacResult{verb, item, "", false, -1};
        r->timedOut = !mac::WaitDone(id, verb == "refresh" ? 30000 : 30 * 60000, &r->exitCode, &r->message);
        if (!PostMessageW(wnd, WM_MACDONE, 0, (LPARAM)r)) delete r;
    }).detach();
    return true;
}

// Asks the helper to write status.txt again. user = the REFRESH button: also say so.
void MacRefresh(bool user) {
    MacReload();
    if (g_macRefreshing || g_macBusy) return;
    if (!g_mac.alive) {
        if (user) MacSay("The macOS helper is not running. Restart TwoFly.");
        return;
    }
    g_macRefreshing = true;
    if (!MacSend("refresh", "")) g_macRefreshing = false;
    else if (user) MacSay("Refreshing...");
}

// install / undo / keep an item. force = a test only: ask even when status.txt does not offer it (the helper decides).
void MacDo(const std::string& verb, const std::string& item, bool force) {
    const mac::Item* it = nullptr;
    for (const auto& i : g_mac.items)
        if (i.id == item) it = &i;
    const bool known = verb == "install" || verb == "undo" || verb == "keep";
    if (!known || !it) {
        MacSay("Nothing to do");
        util::Log("mac: not sent: " + verb + " " + item + " (unknown)");
        return;
    }
    const bool offered = verb == "install" ? it->canInstall : it->canUndo;
    if (g_macBusy) return;
    if (!force && !g_mac.alive) {
        MacSay("The macOS helper is not running. Restart TwoFly.");
        return;
    }
    if (!force && !offered) {
        MacSay(it->reason.empty() ? "Not available" : it->reason);
        util::Log("mac: not sent: " + verb + " " + item + " (not offered)");
        return;
    }
    if (verb == "undo" && !it->undoConfirm.empty()) {
        const bool test = Env(L"TWOFLY_TESTMODE") == L"1";
        const bool yes = test ? Env(L"TWOFLY_TEST_ANSWER") == L"yes" : AskYesNo(W(it->undoConfirm), L"TwoFly", MB_ICONQUESTION);
        if (!yes) {
            MacSay("Nothing was changed");
            util::Log("mac: " + verb + " " + item + " declined");
            return;
        }
    }
    MacSend(verb, item);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void MacFinished(MacResult* raw) {
    std::unique_ptr<MacResult> r(raw);
    const bool refresh = r->verb == "refresh";
    if (refresh) g_macRefreshing = false;
    else g_macBusy = false, g_macWorkItem.clear(), g_macProgress.clear();
    MacReload();
    std::string text = r->message;
    if (r->timedOut) text = "The macOS helper did not answer";
    else if (text.empty()) text = r->exitCode == 0 ? "Done" : "Failed (exit " + std::to_string(r->exitCode) + ")";
    util::Log("mac: " + r->verb + (r->item.empty() ? "" : " " + r->item) + " finished: exit=" +
              std::to_string(r->exitCode) + " " + text);
    if (!refresh) {
        MacSay(text);
        MacRefresh(false);  // after every action: a fresh look at everything
    } else if (g_macMsg == "Refreshing...") {
        MacSay(r->timedOut ? text : "Up to date");
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// Every 2 s: the helper's files, and the last line of the log of the running request.
void MacLocation(bool ask = true);
void MacTick() {
    MacReload();
    MacLocation();
    if (g_macBusy && !g_macWorkId.empty()) {
        const std::string tail = mac::LogTail(g_macWorkId);
        if (tail != g_macProgress) g_macProgress = tail, InvalidateRect(g_wnd, nullptr, FALSE);
    }
    if (g_macMsgUntil && GetTickCount64() > g_macMsgUntil) {
        g_macMsgUntil = 0;
        g_macMsg.clear();
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------- Steam worker process

void StopSteam() {
    if (!g_steamProc) return;
    CloseHandle(g_steamIn);  // end of stdin: the worker shuts Steam down and exits
    g_steamIn = nullptr;
    if (WaitForSingleObject(g_steamProc, 3000) != WAIT_OBJECT_0) TerminateProcess(g_steamProc, 0);
    CloseHandle(g_steamProc);
    g_steamProc = nullptr;
    util::Log("steam: worker stopped");
}

void StartSteam() {
    if (g_steamProc) return;
    std::wstring dll = util::DataDir() + L"\\cache\\steam_api.dll";
    if (!util::ExtractResource(IDR_STEAMAPI, dll)) {
        g_steamStatus = "Steam: could not unpack steam_api.dll";
        return;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE outR, outW, inR, inW;
    if (!CreatePipe(&outR, &outW, &sa, 0)) return;
    if (!CreatePipe(&inR, &inW, &sa, 0)) {
        CloseHandle(outR);
        CloseHandle(outW);
        return;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    std::wstring cmd = L"\"" + util::ExePath() + L"\" --steam-worker \"" + dll + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inR;
    si.hStdOutput = outW;
    si.hStdError = outW;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             util::DataDir().c_str(), &si, &pi);
    CloseHandle(inR);
    CloseHandle(outW);
    if (!ok) {
        CloseHandle(outR);
        CloseHandle(inW);
        g_steamStatus = "Steam: the worker could not start";
        return;
    }
    CloseHandle(pi.hThread);
    g_steamProc = pi.hProcess;
    g_steamIn = inW;
    g_lobbies.clear();
    HWND wnd = g_wnd;
    std::thread([outR, wnd] {
        std::string buf;
        char chunk[4096];
        DWORD r;
        while (ReadFile(outR, chunk, sizeof chunk, &r, nullptr) && r) {
            buf.append(chunk, r);
            size_t e;
            while ((e = buf.find('\n')) != std::string::npos) {
                auto* line = new std::string(buf.substr(0, e));
                buf.erase(0, e + 1);
                if (!PostMessageW(wnd, WM_STEAMLINE, 0, (LPARAM)line)) delete line;
            }
        }
        CloseHandle(outR);
    }).detach();
    util::Log("steam: worker started");
}

void RefreshSteam() {
    if (!g_steamProc) {
        StartSteam();  // a fresh worker refreshes by itself
        return;
    }
    g_lobbies.clear();
    DWORD w;
    if (!WriteFile(g_steamIn, "R\n", 2, &w, nullptr)) {
        StopSteam();
        StartSteam();
        return;
    }
    g_steamStatus = "Steam: searching lobbies...";
    g_steamSearching = true;
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t p = 0;
    while (true) {
        size_t e = s.find(sep, p);
        out.push_back(s.substr(p, e == std::string::npos ? std::string::npos : e - p));
        if (e == std::string::npos) break;
        p = e + 1;
    }
    return out;
}

void OnSteamLine(const std::string& line) {
    auto f = Split(line, '\t');
    if (f[0] == "S" && f.size() > 1) {
        g_steamStatus = f[1];
    } else if (f[0] == "L" && f.size() >= 12) {
        Row l;
        l.source = servers::kSteam;
        l.game = f[1];
        l.lobby = f[2];
        l.owner = f[3];
        l.key = "steam:" + f[3];
        l.name = f[4];
        l.map = f[5];
        l.players = f[6].empty() ? -1 : std::atoi(f[6].c_str());
        l.max = std::atoi(f[7].c_str());
        l.ver = f[8];
        l.friendName = f[9];
        l.connect = f[10];
        l.pw = f[11] == "1";
        for (size_t i = 12; i < f.size(); ++i) {
            size_t eq = f[i].find('=');
            if (eq == std::string::npos) continue;
            std::string k = f[i].substr(0, eq), v = f[i].substr(eq + 1);
            if (k == "mode") l.mode = v;
            if (k == "races") l.races = std::atoi(v.c_str());
            if (k == "weapons") l.weapons = std::atoi(v.c_str()) != 0;
            if (k == "money") l.money = std::atoi(v.c_str());
            if (k == "status") l.status = v;
            if (k == "edition") l.edition = v;
            if (k == "cars") l.cars = v;
            if (k == "laps") l.laps = std::atoi(v.c_str());
        }
        if (ShowsGame(l.game)) g_lobbies.push_back(l);
    } else if (f[0] == "E") {
        g_steamSearching = false;
        int friends = 0;
        for (const auto& l : g_lobbies) friends += !l.friendName.empty();
        g_steamStatus = std::to_string(g_lobbies.size()) + (g_lobbies.size() == 1 ? " lobby" : " lobbies") +
                        (friends ? " (" + std::to_string(friends) + " from friends)" : std::string());
    }
}

// ---------------------------------------------------------------- LAN and internet servers, favourites

void ScanServers() {
    g_servers.clear();
    ++g_scanId;
    g_scanning = true;
    g_serverStatus = "Searching LAN/internet...";
    std::vector<std::pair<std::string, std::string>> extra;
    for (const auto& f : g_favs)
        if ((f.game == "cod4" || f.game == "cod2") && f.key.rfind("steam:", 0) != 0) extra.push_back({f.game, f.key});
    servers::Scan(g_wnd, WM_SERVERROW, WM_SERVERDONE, g_scanId, extra);
}

void OnServerRow(const servers::Server& s) {
    for (auto& r : g_servers)
        if (r.game == s.game && r.key == s.key) return;
    Row r;
    static_cast<servers::Server&>(r) = s;
    if (ShowsGame(s.game)) g_servers.push_back(r);
}

bool IsFav(const std::string& key) {
    for (const auto& f : g_favs)
        if (f.key == key) return true;
    return false;
}

void ToggleFav(const Row& r) {
    if (r.key.empty()) return;
    for (size_t i = 0; i < g_favs.size(); ++i)
        if (g_favs[i].key == r.key) {
            g_favs.erase(g_favs.begin() + (long)i);
            servers::SaveFavorites(g_favs);
            g_status = "Removed from favorites: " + (r.name.empty() ? r.key : r.name);
            return;
        }
    servers::Favorite f;
    f.key = r.key;
    f.game = r.game;
    f.name = r.name.empty() ? r.key : r.name;
    f.time = (long long)std::time(nullptr);
    g_favs.insert(g_favs.begin(), f);
    servers::SaveFavorites(g_favs);
    g_status = "Added to favorites: " + f.name;
}

// ---------------------------------------------------------------- games

void LayoutControls();

const char* ShortName(const games::Profile* p) { return p ? join::ShortName(p->id) : "?"; }

// The files of a game are either read or changed. A change waits until the reading is done; reading a game that TwoFly
// is changing is skipped (its versions are read again afterwards).
class FileGate {
public:
    bool BeginRead(const std::wstring& exe) {
        std::lock_guard<std::mutex> hold(lock_);
        if (changing_.count(exe)) return false;
        reading_.insert(exe);
        return true;
    }
    void EndRead(const std::wstring& exe) {
        std::lock_guard<std::mutex> hold(lock_);
        reading_.erase(reading_.find(exe));
        done_.notify_all();
    }
    void BeginChange(const std::wstring& exe) {
        std::unique_lock<std::mutex> hold(lock_);
        changing_.insert(exe);
        done_.wait(hold, [&] { return !reading_.count(exe); });
    }
    void EndChange(const std::wstring& exe) {
        std::lock_guard<std::mutex> hold(lock_);
        changing_.erase(exe);
    }

private:
    std::mutex lock_;
    std::condition_variable done_;
    std::multiset<std::wstring> reading_;
    std::set<std::wstring> changing_;
};
FileGate& Gate() {
    static FileGate* g = new FileGate;  // never freed: threads may still use it when TwoFly ends
    return *g;
}

// Reads the versions of these games on a worker thread, one after the other. all: show the progress on GAMES. check:
// ask GitHub also when it answered in the last 15 minutes. Returns false when there is nothing to read.
bool ReadVersionsAsync(const std::vector<int>& indices, bool all = false, bool check = false) {
    std::vector<games::Game> copy;
    for (int i : indices)
        if (i >= 0 && i < (int)g_games.size() && !g_gameUpdating.count(i)) copy.push_back(g_games[i]);
    if (copy.empty()) return false;
    static unsigned rounds = 0;
    const unsigned round = ++rounds;
    if (all) g_check.round = round, g_check.done = 0, g_check.total = (int)copy.size();
    releases::Query query = releases::Automatic();
    if (check) query.notBefore = (long long)std::time(nullptr);  // two cards of one game: one question
    query.github = check && !all;  // Check on one card: also ask GitHub itself, a release can be newer than the update list
    HWND wnd = g_wnd;
    std::thread([copy, wnd, round, query]() mutable {
        auto worst = releases::Answer::Cached;
        for (size_t i = 0; i < copy.size(); ++i) {
            auto* v = new Versions;
            v->round = round;
            v->skipped = !Gate().BeginRead(copy[i].exe);
            if (!v->skipped) {
                games::ReadLocal(copy[i]);
                Gate().EndRead(copy[i].exe);
                worst = std::max(worst, games::ReadLatest(copy[i], &query));
            }
            v->g = copy[i];
            v->last = i + 1 == copy.size();
            v->answer = worst;
            if (!PostMessageW(wnd, WM_VERSIONS, 0, (LPARAM)v)) delete v;
        }
    }).detach();
    return true;
}

std::vector<int> AllGames() {
    std::vector<int> all;
    for (size_t i = 0; i < g_games.size(); ++i) all.push_back((int)i);
    return all;
}

// GamesMac: the package that runs this card on this Mac (nullptr = the Windows route, as before). exe: another
// program of the card than its own exe ("" = the card's exe).
const gamesmac::Package* MacRoute(int index, std::string* why = nullptr, const std::wstring& exe = L"") {
    if (why) why->clear();
    if (g_macs.empty() || index < 0 || index >= (int)g_games.size()) return nullptr;
    return gamesmac::RouteFor(g_macs, exe.empty() ? g_games[index].exe : exe, why);
}

// One line per package and which route its card takes, at the start and whenever that changes.
std::string g_macsLogged;
void LogMacs() {
    std::string text;
    for (const auto& p : g_macs) {
        text += gamesmac::Describe(p);
        int card = -1;
        for (size_t i = 0; i < g_games.size() && p.error.empty(); ++i)
            if (_wcsicmp(g_games[i].exe.c_str(), p.exe.c_str()) == 0) card = (int)i;
        std::string why;
        if (!p.error.empty()) text += "\n  route: none";
        else if (card < 0) text += "\n  route: none, " + util::N(p.exe) + " is not in the games folder";
        else if (MacRoute(card, &why)) text += "\n  route: the card of " + util::N(g_games[card].name) + " starts it through GamesMac";
        else text += "\n  route: " + util::N(g_games[card].name) + " keeps the Windows route: " + why;
        text += "\n";
    }
    if (text == g_macsLogged) return;
    g_macsLogged = text;
    if (g_macs.empty()) util::Log("gamesmac: no packages in " + util::N(g_folder) + "\\GamesMac");
    std::string line;
    for (char c : text) {
        if (c != '\n') line += c;
        else util::Log("gamesmac: " + line), line.clear();
    }
}

void LoadGames() {
    std::vector<std::wstring> busy;
    g_games = games::Scan(g_folder, &busy);
    // Not the ones in the folder for downloads, which every scan has.
    auto none = [](const std::vector<games::Game>& list, const std::wstring& folder) {
        return std::none_of(list.begin(), list.end(), [&](const games::Game& g) {
            return _wcsnicmp(g.exe.c_str(), (folder + L"\\").c_str(), folder.size() + 1) == 0;
        });
    };
    if (none(g_games, g_folder) && busy.empty() && Env(L"TWOFLY_GAMES_DIR").empty()) {
        // Started from somewhere else (a build folder): fall back to OneDrive\games.
        wchar_t buf[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"OneDrive", buf, MAX_PATH);
        if (n) {
            std::wstring alt = std::wstring(buf, n) + L"\\games";
            auto altGames = games::Scan(alt);
            if (!none(altGames, alt)) {
                g_folder = alt;
                g_games = altGames;
            }
        }
    }
    util::Log("games folder " + util::N(g_folder) + ": " + std::to_string(g_games.size()) + " exe(s)");
    if (mac::Enabled()) {
        g_macsChanged = gamesmac::Changed(g_folder);
        g_macs = gamesmac::Scan(g_folder);
        LogMacs();
    }
    ReadVersionsAsync(AllGames(), true);
    if (!busy.empty()) SetTimer(g_wnd, kTimerFolder, 3000, nullptr);  // an exe is being copied: look again
}

// Looks at the games folder again, on a worker thread (WM_SCANNED). full: the hourly one, which also reads every
// version and the newest releases again (GitHub's answers are kept 15 minutes). check: CHECK FOR UPDATES, the same but
// always asks GitHub.
void CheckDone();
void Rescan(bool full, bool check = false) {
    if (location::Active() || g_macMoving) {  // the games are in two places: the list follows them by itself, and a scan comes at the end
        if (check && !ReadVersionsAsync(AllGames(), true, true)) CheckDone();
        return;
    }
    g_rescanFull |= full;
    g_rescanCheck |= check;
    if (g_rescanning) {
        g_rescanAgain = true;
        return;
    }
    g_rescanning = true;
    full = g_rescanFull;
    check = g_rescanCheck;
    g_rescanFull = g_rescanCheck = false;
    g_lastRescan = GetTickCount64();
    if (full) download::Refresh();
    std::wstring folder = g_folder;
    HWND wnd = g_wnd;
    const unsigned moves = g_moves;
    std::thread([folder, wnd, full, check, moves] {
        auto* s = new Scanned;
        s->moves = moves;
        s->full = full;
        s->check = check;
        s->games = games::Scan(folder, &s->busy, &s->ok);
        if (mac::Enabled()) s->macs = gamesmac::Scan(folder);
        if (!PostMessageW(wnd, WM_SCANNED, 0, (LPARAM)s)) delete s;
    }).detach();
}

// GamesMac: the helper has put the Mac app of a game there (every 2 s: Wine on a Mac does not report folder changes).
void LookAtMacs() {
    const auto changed = gamesmac::Changed(g_folder);
    if (changed == g_macsChanged) return;
    g_macsChanged = changed;
    Rescan(false);
}

// The button on GAMES, and F5 there. Looks at the folder, reads the local versions and asks GitHub; never starts an
// update. One at a time, and not again within 10 seconds (5 when GitHub was not reached). It reads GitHub's release
// feeds, which have no hourly limit (src/releases.cpp); still, nobody needs to ask more often.
constexpr ULONGLONG kCheckPause = 10000, kCheckRetry = 5000;

int CheckWait() {  // seconds until the button works again
    const ULONGLONG now = GetTickCount64();
    return g_check.again > now ? (int)((g_check.again - now + 999) / 1000) : 0;
}

void CheckGames() {
    if (g_check.pressed || CheckWait()) return;
    g_check.pressed = true;
    g_keptBecause.clear();
    util::Log("check for updates: " + std::to_string(g_games.size()) + " game(s)");
    Rescan(true, true);
}

void CheckDone() {
    if (!g_check.pressed) return;
    g_check.pressed = false;
    const bool answered = g_check.problem == releases::Answer::Cached || g_check.problem == releases::Answer::Fresh;
    g_check.again = GetTickCount64() + (answered ? kCheckPause : kCheckRetry);
    SetTimer(g_wnd, kTimerCheck, 1000, nullptr);
    static const char* const names[] = {"ok", "ok", "over GitHub's limit", "GitHub's answer was not usable", "no connection"};
    util::Log(std::string("check for updates: done, ") + names[(int)g_check.problem]);
}

// The installed game that can host and join: one of our builds first, else a game folder with the mod in it.
int FindInstalled(const std::string& id) {
    for (bool plain : {false, true})
        for (size_t i = 0; i < g_games.size(); ++i)
            if (games::CanPlayOnline(g_games[i]) && id == g_games[i].profile->id &&
                (g_games[i].plain != games::Plain::No) == plain)
                return (int)i;
    return -1;
}

// Any card of this game, also an original without the mod.
int FindCard(const std::string& id) {
    int i = FindInstalled(id);
    for (size_t k = 0; i < 0 && k < g_games.size(); ++k)
        if (g_games[k].profile && id == g_games[k].profile->id) i = (int)k;
    return i;
}

// Why there is nothing to join with.
std::string NotInstalled(const games::Profile* p) {
    if (!p) return "This game is not in your games folder yet";
    int i = FindCard(p->id);
    if (i < 0) return util::N(p->name) + " is not in your games folder yet";
    if (g_games[i].plain == games::Plain::Original)
        return "Your " + util::N(g_games[i].name) + " has no online mod yet: press INSTALL MOD under GAMES first";
    return "Your " + util::N(g_games[i].name) + " is the original game, and cannot play online from TwoFly";
}

// Starts a game and follows it, with the processes it starts (stubs that hand over to the real game): running.cpp.
// TwoFly itself stays open and the Steam worker keeps running (see README).
// exe: another program of the game's folder ("" = the game's own exe).
void SaveScreenshot(const std::wstring& path, HWND dialog);
void DoAction(const Hit& h, bool dbl);

// Background tests of GamesMac (TWOFLY_TESTMODE=1, TWOFLY_GAMESMAC_SHOTS=<path prefix>): a screenshot of the window at
// every step of a run, <prefix>-<step>.bmp (requested, the helper's states, and the end).
void MacShot(const std::string& step) {
    const std::wstring prefix = Env(L"TWOFLY_GAMESMAC_SHOTS");
    if (prefix.empty() || Env(L"TWOFLY_TESTMODE") != L"1") return;
    SaveScreenshot(prefix + L"-" + W(step) + L".bmp", nullptr);
}

// GamesMac: the helper on the Mac side starts it on the package's runtime (gamesmac.h). Same arguments and the same bar
// as the Windows route; the helper's status file stands in for the processes TwoFly cannot see.
bool StartMacGame(int index, const games::Game& g, const gamesmac::Package& p, const std::wstring& args,
                  const games::Env& env, const char* what) {
    const std::string id = gamesmac::NewId();
    std::string err;
    const std::string req = gamesmac::Request(p, g_folder, g.exe, args, env, id, what, &err);
    if (req.empty() || !gamesmac::Send(id, req)) {
        g_status = "Starting " + util::N(g.name) + " on this Mac failed: " +
                   (req.empty() ? err : std::string("TwoFly cannot write to its Mac helper"));
        util::Log("gamesmac: " + g_status);
        return false;
    }
    Running r;
    r.id = ++g_lastRun;
    r.game = index;
    r.name = g.name;
    r.what = what;
    r.start = GetTickCount();
    r.macId = id;
    r.starting = true;
    r.detail = L"Getting ready";
    g_runs.push_back(r);
    g_gameRunning = true;
    g_status = std::string(what) + ": " + util::N(g.name);
    LayoutControls();  // the bar under the tabs moves everything down
    SetTimer(g_wnd, 2, 1000, nullptr);
    util::Log(std::string(what) + ": " + util::N(g.name) + " #" + std::to_string(r.id) + " through GamesMac (" + p.runtime.name +
              " " + p.runtime.tag + ", package " + p.version + ", run " + id + "): " + util::N(games::HidePasswords(args)));
    gamesmac::Follow(id, r.id, g_wnd, WM_MACRUN);
    MacShot("requested");
    return true;
}

bool StartGame(int index, const std::wstring& args, const games::Env& env, const char* what, const std::wstring& exe = L"") {
    if (index < 0 || index >= (int)g_games.size()) return false;
    games::Game g = g_games[index];
    if (!exe.empty()) g.exe = exe;
    if (g.plain != games::Plain::No && g_gameUpdating.count(index)) {
        g_status = util::N(g.name) + ": TwoFly is still working on its files";
        return false;
    }
    if (IsSettling(g)) {
        g_status = util::N(g.name) + " is still being updated, a moment please";
        return false;
    }
    if (IsMoving(g)) {
        g_status = util::N(g.name) + " is moving to the new games location, a moment please";
        return false;
    }
    if (IsDeleting(g)) {
        g_status = util::N(g.name) + " is being deleted";
        return false;
    }
    const std::string steam = games::SteamProblem(g);  // MW2, L4D2, R6 Vegas 2: on their own Steam app
    if (!steam.empty()) {
        g_status = steam;
        if (Env(L"TWOFLY_TESTMODE") != L"1") MessageBoxW(g_wnd, W(steam).c_str(), L"TwoFly", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (const Running* now = Playing()) {
        const std::wstring name = now->name;  // the list can change while the question is open
        std::wstring q = name + L" is still running. Start " + g.name + L" as well?";
        const bool test = Env(L"TWOFLY_TESTMODE") == L"1" && Env(L"TWOFLY_TEST_ANSWER") == L"yes";
        if (!test && !AskYesNo(q, L"TwoFly", MB_ICONQUESTION)) {
            g_status = util::N(name) + " is still running: close it first";
            return false;
        }
    }
    std::string macWhy;  // GamesMac: this Mac runs the game on the runtime of its package
    if (const gamesmac::Package* mac = MacRoute(index, &macWhy, g.exe)) return StartMacGame(index, g, *mac, args, env, what);
    if (g.profile && g.profile->macAppOnly && g.plain == games::Plain::No && gamesmac::OldApp()) {
        const std::wstring needs = g.name + L" needs the new TwoFly.app",
                           text = needs + L".\n\nDownload it where you got this one, quit TwoFly and put the new app in place of the old one.\n\n"
                                          L"The new app needs macOS 27 and a Mac with an M1 chip or newer. If your Mac does not have that, keep the "
                                          L"app you have: Call of Duty 2 still works in it.";
        g_status = util::N(needs) + ": download it where you got this one";
        std::string line = "gamesmac: not started, this TwoFly.app is older than 0.7.0" + (macWhy.empty() ? "" : " (" + macWhy + ")") + ": " + util::N(text);
        std::replace(line.begin(), line.end(), '\n', ' ');
        util::Log(line);
        if (Env(L"TWOFLY_TESTMODE") != L"1") MessageBoxW(g_wnd, text.c_str(), L"TwoFly", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (!macWhy.empty()) util::Log("gamesmac: " + util::N(g.name) + " takes the Windows route: " + macWhy);
    g_keptBecause.erase(Key(g_games[index].exe));
    HANDLE job = Env(L"TWOFLY_TESTMODE") == L"1" && Env(L"TWOFLY_TEST_NOJOB") == L"1" ? nullptr : CreateJobObjectW(nullptr, nullptr);
    HANDLE h = games::Launch(g, args, env, job);
    if (!h) {
        if (job) CloseHandle(job);
        g_status = "Starting " + util::N(g.name) + " failed (see twofly.log)";
        return false;
    }
    BOOL inJob = FALSE;
    if (job && (!IsProcessInJob(h, job, &inJob) || !inJob)) {
        CloseHandle(job);
        job = nullptr;
    }
    g_status = std::string(what) + ": " + util::N(g.name);
    if (g.cloudOnly || g.partsOnline) g_status += "  - OneDrive downloads the game first, this can take a while";
    Running r;
    r.id = ++g_lastRun;
    r.game = index;
    r.name = g.name;
    r.what = what;
    r.start = GetTickCount();
    r.pid = GetProcessId(h);
    g_runs.push_back(r);
    g_gameRunning = true;
    LayoutControls();  // the bar under the tabs moves everything down
    SetTimer(g_wnd, 2, 1000, nullptr);
    if (g_showFps && g_runs.size() == 1) SetTimer(g_wnd, kTimerFps, 500, nullptr);
    util::Log(std::string(what) + ": " + util::N(g.name) + " #" + std::to_string(r.id));
    running::Follow(h, job, g.profile ? g.profile->id : "", g.plain != games::Plain::No, g.exe, g.name, g_wnd, WM_GAMESTATE, r.id);
    return true;
}

// GamesMac, at the start: a game that the Mac helper still runs (TwoFly was closed and opened again) goes back in the
// bar, so UPDATE waits for it as for any running game.
void AdoptMacRuns() {
    for (const auto& live : gamesmac::LiveRuns()) {
        if (std::any_of(g_runs.begin(), g_runs.end(), [&](const Running& x) { return x.macId == live.first; })) continue;
        int index = -1;
        const std::wstring rel = L"\\" + W(live.second);
        for (size_t i = 0; i < g_games.size() && index < 0; ++i)
            if (g_games[i].exe.size() > rel.size() &&
                _wcsicmp(g_games[i].exe.c_str() + g_games[i].exe.size() - rel.size(), rel.c_str()) == 0)
                index = (int)i;
        if (index < 0) continue;
        const gamesmac::Status s = gamesmac::ReadStatus(live.first);
        Running r;
        r.id = ++g_lastRun;
        r.game = index;
        r.name = g_games[index].name;
        r.what = s.what.empty() ? "Playing" : s.what;
        r.start = GetTickCount();
        r.macId = live.first;
        r.starting = s.state != "running";
        r.detail = W(s.text);
        g_runs.push_back(r);
        g_gameRunning = true;
        LayoutControls();
        SetTimer(g_wnd, 2, 1000, nullptr);
        util::Log("gamesmac: " + util::N(r.name) + " still runs on this Mac (run " + live.first + ", " + s.state +
                  "): back in the bar as #" + std::to_string(r.id));
        gamesmac::Follow(live.first, r.id, g_wnd, WM_MACRUN);
    }
}

// GamesMac, at the start: a newer package from the latest release of its game (gamesmac::RefreshFromReleases), on a
// thread. A newer one is used from the next PLAY: the folder is looked at again.
void RefreshMacsAsync() {
    if (g_macs.empty()) return;
    if (Env(L"TWOFLY_NOUPDATE") == L"1" && Env(L"TWOFLY_TEST_GAMESMAC_URL").empty()) return;
    const auto pkgs = g_macs;
    const std::wstring root = g_folder;
    HWND wnd = g_wnd;
    std::thread([pkgs, root, wnd] {
        if (gamesmac::RefreshFromReleases(pkgs, root)) PostMessageW(wnd, WM_FOLDER, 0, 0);
    }).detach();
}

std::wstring Replace(std::wstring s, const std::wstring& from, const std::wstring& to) {
    size_t p;
    while ((p = s.find(from)) != std::wstring::npos) s.replace(p, from.size(), to);
    return s;
}

const Row* Selected() {
    for (const auto& r : g_view)
        if (RowId(r) == g_selId) return &r;
    return nullptr;
}

bool AskText(int mode, const std::wstring& title, const std::wstring& label, std::string* game, std::wstring* text,
             int* button);

void JoinAddress(const std::string& game, const std::string& address, const std::string& name, bool pw) {
    const games::Profile* p = games::ById(game);
    int idx = p ? FindInstalled(p->id) : -1;
    if (idx < 0) {
        g_status = NotInstalled(p);
        return;
    }
    std::wstring password;
    if (pw && games::AddressJoinPassword(g_games[idx])) {
        std::string unused;
        int button = 0;
        if (!AskText(1, L"Password", L"Password for " + W(name.empty() ? address : name) + L":", &unused,
                     &password, &button) ||
            button != IDOK)
            return;
    }
    std::wstring args;
    games::Env env;
    bool direct = games::AddressJoin(g_games[idx], address, password, &args, &env);
    if (StartGame(idx, args, env, "Joining") && !direct)
        g_status = util::N(p->name) + " started: choose LAN/Network in the game, \"" + (name.empty() ? address : name) +
                   "\" is in the list there";
}

void JoinSelected() {
    const Row* sel = Selected();
    if (!sel) {
        g_status = "Select a lobby or server in the list first";
        return;
    }
    Row l = *sel;
    if (l.source == servers::kSteam) {
        const games::Profile* p = games::ById(l.game);
        int idx = p ? FindInstalled(p->id) : -1;
        if (idx < 0) {
            g_status = NotInstalled(p);
            return;
        }
        std::wstring args;
        games::Env env;
        bool direct = true;
        std::wstring password;  // a locked lobby, where the game can take the password from TwoFly
        if (l.pw && (p->id == std::string("cod4") || p->id == std::string("deathrally")) &&
            games::HostSwitches(g_games[idx])) {
            std::string unused;
            int button = 0;
            if (!AskText(1, L"Password", L"Password for " + W(l.name) + L":", &unused, &password, &button) ||
                button != IDOK)
                return;
        }
        std::wstring special = games::SteamJoinArgs(g_games[idx], l.lobby, password);
        if (!special.empty()) {
            args = special;  // CoD4 --join-lobby, FIFA 98 -join steam:, Death Rally with -password
        } else if (p->id == std::string("swat4")) {
            // Its launcher does not know "+connect_lobby" (0.1.4): open the one of the two games that the lobby runs,
            // only that one lists it. Before the friend's connect string below, which is for a game that already runs.
            games::Swat4Command(g_games[idx], l.edition, &args, &env);
            if (StartGame(idx, args, env, "Joining"))
                g_status = std::string(l.edition == "swat4" ? "SWAT 4 (original)" : "The Stetchkov Syndicate") +
                           " started: choose Join Game, \"" + l.name + "\" is in the list there";
            return;
        } else if (!l.connect.empty()) {
            args = W(l.connect);  // exactly what the host's game hands out for a Steam "Join game"
        } else if (p->id == std::string("gta2")) {
            args = L"-N";  // GTA2 joins through its network dialog, driven by these variables
            env.push_back({L"GTA2_NET_AUTO", L"join"});
            env.push_back({L"GTA2_NET_JOIN", L"steam:" + W(l.owner)});
        } else if (!*p->joinArgs) {
            direct = false;  // no Steam join from the command line: open the game, join from its own list
            args = games::PlayArgs(g_games[idx]);
        } else {
            unsigned long long owner = std::strtoull(l.owner.c_str(), nullptr, 10);
            args = Replace(p->joinArgs, L"{lobby}", W(l.lobby));
            args = Replace(args, L"{account}", std::to_wstring((unsigned)(owner & 0xFFFFFFFFull)));
        }
        if (StartGame(idx, args, env, "Joining") && !direct)
            g_status = util::N(p->name) + " started: join \"" + l.name + "\" through Steam (friends list or the lobby list in the game)";
        return;
    }
    if (l.key.rfind("steam:", 0) == 0) {
        g_status = "This Steam favorite is not hosting now: it shows up again when a lobby opens";
        return;
    }
    JoinAddress(l.game, l.address.empty() ? l.key : l.address, l.name, l.pw);
}

// ---------------------------------------------------------------- drawing helpers

HFONT Font(const wchar_t* face, int px, int weight, bool underline = false) {
    return CreateFontW(-S(px), 0, 0, 0, weight, FALSE, underline, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

void MakeFonts() {
    for (HFONT f : {g_fTitle, g_fTab, g_fCard, g_fBody, g_fSmall, g_fButton, g_fBig, g_fSerif, g_fSerifBold,
                    g_fCourier, g_fSerifU, g_fLink, g_fSmallU})
        if (f) DeleteObject(f);
    g_fTitle = Font(L"Bahnschrift", 22, FW_BOLD);
    g_fTab = Font(L"Bahnschrift", 15, FW_BOLD);
    g_fCard = Font(L"Bahnschrift", 18, FW_BOLD);
    g_fBody = Font(L"Segoe UI", 14, FW_NORMAL);
    g_fSmall = Font(L"Segoe UI", 12, FW_NORMAL);
    g_fButton = Font(L"Bahnschrift", 14, FW_BOLD);
    g_fBig = Font(L"Bahnschrift", 26, FW_BOLD);
    g_fSerif = Font(L"Times New Roman", 20, FW_NORMAL);
    g_fSerifBold = Font(L"Times New Roman", 22, FW_BOLD);
    g_fCourier = Font(L"Courier New", 18, FW_NORMAL);
    g_fSerifU = Font(L"Times New Roman", 20, FW_NORMAL, true);
    g_fLink = Font(L"Times New Roman", 24, FW_NORMAL, true);
    g_fSmallU = Font(L"Segoe UI", 12, FW_NORMAL, true);
    for (HWND h : {g_hName, g_hMap, g_hType, g_hMax, g_hPass, g_hWho, g_hNet, g_hSearch, g_sGame, g_sMsg, g_sLogs,
                   g_jSearch})
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)g_fBody, TRUE);
    partyui::SetFonts();
    for (int i = 0; i < kExtras; ++i)
        for (HWND h : {g_hXCombo[i], g_hXEdit[i]})
            if (h) SendMessageW(h, WM_SETFONT, (WPARAM)g_fBody, TRUE);
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void Round(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int radius) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, std::max(1, S(1)), border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(radius), S(radius));
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

int Text(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT flags = DT_LEFT | DT_TOP | DT_SINGLELINE) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    return DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags | DT_NOPREFIX | DT_END_ELLIPSIS);
}

int TextWidth(HDC dc, const std::wstring& s, HFONT f) {
    SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    return sz.cx;
}

void AddHit(const RECT& r, Action a, int arg = 0) { g_hits.push_back({r, a, arg}); }

void Button(HDC dc, RECT r, const std::wstring& label, bool filled, Action a, int arg = 0, HFONT f = nullptr,
            bool enabled = true) {
    if (!enabled)
        Round(dc, r, kPanel, kLine, 8);
    else if (filled)
        Round(dc, r, kGreen, kGreen, 8);
    else
        Round(dc, r, kPanel, kAccent, 8);
    Text(dc, label, r, f ? f : g_fButton, !enabled ? kMuted : filled ? kDarkText : kText,
         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (enabled) AddHit(r, a, arg);
}

RECT Rc(int l, int t, int r, int b) { return RECT{l, t, r, b}; }

// The trash can of an installed game, as large as its hit area. Drawn here: Wine's fonts have no such sign.
constexpr int kTrashSize = 28;
bool HasTrash(const games::Game& g) {  // on a Mac only for what can be downloaded again: Wine's recycle bin is not the Mac's
    download::Offer offer;
    return !mac::Enabled() || download::Offers(g, &offer);
}
void Trash(HDC dc, int i, int x, int y) {
    const games::Game& g = g_games[i];
    const RECT r = Rc(x, y, x + S(kTrashSize), y + S(kTrashSize));
    static const std::wstring test = Env(L"TWOFLY_TESTMODE") == L"1" ? Env(L"TWOFLY_TEST_HOVER") : L"";
    const bool now = !Locked(g) && !g_gameUpdating.count(i) && !g.running && !IsOpen(i);  // else a click says why not
    const bool hot = now && (g_hotTrash == i || (!test.empty() && StrStrIW(g.exe.c_str(), test.c_str())));
    if (hot) Round(dc, r, kTrash, kTrash, 8);
    const COLORREF c = !now ? kLine : hot ? RGB(255, 255, 255) : kTrash, back = hot ? kTrash : kPanel;
    const int line = std::max(1, S(2)), w = S(5), left = (r.left + r.right) / 2 - w, right = left + 2 * w, top = r.top + S(6), bottom = r.top + S(22);
    Fill(dc, Rc(left + S(3), top, right - S(3), top + line), c);                         // the grip
    Fill(dc, Rc(left - S(2), top + line, right + S(2), top + 2 * line), c);              // the lid
    Fill(dc, Rc(left, top + 2 * line + std::max(1, S(1)), right, bottom), c);            // the can, with two slits
    const int slit = std::max(1, S(1)), t = top + 2 * line + S(4), b = bottom - S(2);
    Fill(dc, Rc(left + S(3), t, left + S(3) + slit, b), back);
    Fill(dc, Rc(right - S(3) - slit, t, right - S(3), b), back);
    AddHit(r, kDeleteGame, i);
}

// The games shown in the HOST "Choose a game" list: hostable, and matching the search above it.
std::vector<int> HostGameList() {
    std::vector<int> list;
    for (size_t i = 0; i < g_games.size(); ++i)
        if (games::CanPlayOnline(g_games[i]) &&
            (g_hostSearch.empty() || StrStrIW(g_games[i].name.c_str(), g_hostSearch.c_str()) != nullptr))
            list.push_back((int)i);
    if (partyui::InParty())  // what everybody in the party can join comes first
        std::stable_partition(list.begin(), list.end(), [](int i) { return PartyCanHost(g_games[i]); });
    return list;
}

// The game HOST shows when none is chosen (any more).
int FirstHostable() {
    std::vector<int> list = HostGameList();
    return list.empty() ? -1 : list.front();
}

// Content starts below the band, and below the "is running" bar while a game runs.
int Top() { return S(82) + (Playing() ? S(40) : 0); }

// The game search box on HOST, above the chooser.
RECT HostSearchRect() {
    int pad = S(20), y = Top() + S(28);
    return Rc(pad + S(62), y, pad + S(240), y + S(28));
}

// ---------------------------------------------------------------- screens

void PaintSplash(HDC dc, const RECT& cr) {
    Fill(dc, cr, kSplashBg);
    int w = cr.right;
    // smaller in a low window, so the link stays clear of the footer
    int logoW = std::min({w - S(80), S(760), (int)(cr.bottom - S(450)) * 4}), logoH = logoW / 4;
    int y = S(24);
    if (g_head) {
        HDC m = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(m, g_head);
        SetStretchBltMode(dc, HALFTONE);
        StretchBlt(dc, (w - logoW) / 2, y, logoW, logoH, m, 0, 0, 800, 200, SRCCOPY);
        SelectObject(m, old);
        DeleteDC(m);
    }
    y += logoH + S(4);
    Text(dc, L"v2  ·  Two flies with one swat", Rc(0, y, w, y + S(30)), g_fSerifBold, kSplashGreen,
         DT_CENTER | DT_SINGLELINE);
    y += S(46);
    for (const wchar_t* t : kIntro) {
        Text(dc, t, Rc(0, y, w, y + S(26)), g_fSerif, kSplashText, DT_CENTER | DT_SINGLELINE);
        y += S(25);
    }
    y += S(16);
    std::vector<std::wstring> lines;
    for (const wchar_t* f : kFeatures) lines.push_back(std::wstring(L"*  ") + f);
    int bw = 0;
    for (const auto& l : lines) bw = std::max(bw, TextWidth(dc, l, g_fCourier));
    for (const auto& l : lines) {
        Text(dc, l, Rc((w - bw) / 2, y, w, y + S(24)), g_fCourier, kSplashText);
        y += S(26);
    }
    y += S(16);
    std::wstring a = L"It is ", b = L"strictly required", c = L" to bring your own games,";
    int wa = TextWidth(dc, a, g_fSerif), wb = TextWidth(dc, b, g_fSerifU), wc = TextWidth(dc, c, g_fSerif);
    int x = (w - wa - wb - wc) / 2;
    Text(dc, a, Rc(x, y, x + wa + S(2), y + S(28)), g_fSerif, kSplashText);
    Text(dc, b, Rc(x + wa, y, x + wa + wb + S(2), y + S(28)), g_fSerifU, kSplashText);
    Text(dc, c, Rc(x + wa + wb, y, x + wa + wb + wc + S(4), y + S(28)), g_fSerif, kSplashText);
    y += S(25);
    for (const wchar_t* t : {L"put them in a Games folder next to TwoFly,", L"and support the developers who made them."}) {
        Text(dc, t, Rc(0, y, w, y + S(28)), g_fSerif, kSplashText, DT_CENTER | DT_SINGLELINE);
        y += S(25);
    }
    y += S(19);
    std::wstring link = L"I accept";
    int wl = TextWidth(dc, link, g_fLink);
    RECT lr = Rc((w - wl) / 2 - S(10), y - S(6), (w + wl) / 2 + S(10), y + S(36));
    Text(dc, link, Rc((w - wl) / 2, y, (w + wl) / 2 + S(4), y + S(32)), g_fLink, kLink);
    AddHit(lr, kAccept);
    std::wstring foot = L"twofly v" + W(TWOFLY_VERSION) + L"  ·  better than Twylight";
    if (g_startupUpdate) foot += L"  ·  updates...";
    else if (!g_updateMsg.empty()) foot += L"  ·  " + W(g_updateMsg);
    Text(dc, foot, Rc(0, cr.bottom - S(28), w, cr.bottom - S(8)), g_fSmall, kSplashGreen, DT_CENTER | DT_SINGLELINE);
}

std::wstring Duration(DWORD ms) {
    DWORD s = ms / 1000;
    wchar_t buf[32];
    if (s >= 3600)
        swprintf(buf, 32, L"%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
    else
        swprintf(buf, 32, L"%u:%02u", s / 60, s % 60);
    return buf;
}

// The line in the bar under the tabs. GamesMac: while the Mac helper gets the runtime or the prefix ready, its own short
// line (with the download's %) instead of what was started.
std::wstring BarText(const Running& run, int count) {
    std::wstring t = L"\x25B6  " + run.name + (run.starting ? L" is starting  ·  " : L" is running  ·  ") +
                     (run.starting && !run.detail.empty() ? run.detail : W(run.what)) + L"  ·  " +
                     Duration(GetTickCount() - run.start);
    if (count > 1) t += L"  ·  " + std::to_wstring(count) + L" games";
    return t;
}

void PaintBand(HDC dc, const RECT& cr) {
    RECT band = Rc(0, 0, cr.right, S(64));
    Fill(dc, band, kPanel);
    Fill(dc, Rc(0, S(64), cr.right, S(66)), kAccent);
    if (g_head) {
        HDC m = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(m, g_head);
        SetStretchBltMode(dc, HALFTONE);
        StretchBlt(dc, S(20), S(11), S(168), S(42), m, 0, 0, 800, 200, SRCCOPY);
        SelectObject(m, old);
        DeleteDC(m);
    }
    int x = S(204);
    struct T { const wchar_t* label; Screen s; Action a; };
    const int joinCount = (int)g_lobbies.size(), unread = partyui::Unread();
    std::vector<T> tabs = {T{L"GAMES", kGames, kTabGames}, T{L"LAN PARTY", kPartyTab, kTabParty}, T{L"ONLINE", kJoin, kTabJoin},
                           T{L"SETTINGS", kSettings, kTabSettings}};
    if (g_macOn) tabs.push_back(T{L"MAC", kMac, kTabMac});
    for (T t : tabs) {
        std::wstring label = t.label;
        if (t.s == kJoin && joinCount) label += L"  " + std::to_wstring(joinCount);
        const bool dot = t.s == kMac && g_mac.attention;  // something on the MAC tab wants a look
        const std::wstring badge = t.s != kPartyTab || !unread ? L"" : unread > 99 ? L"99+" : std::to_wstring(unread);  // new messages
        const int badgeW = badge.empty() ? 0 : std::max(S(20), TextWidth(dc, badge, g_fSmall) + S(12));
        int tw = TextWidth(dc, label, g_fTab) + S(32) + (dot ? S(14) : 0) + (badgeW ? badgeW + S(2) : 0);
        RECT r = Rc(x, S(14), x + tw, S(50));
        bool on = g_screen == t.s || (t.s == kPartyTab && g_screen == kHost);
        Round(dc, r, on ? kAccent : kPanel, kAccent, 8);
        RECT tr = r;
        if (dot) tr.right -= S(14);
        if (badgeW) {
            tr.right -= badgeW + S(2);
            const RECT b = Rc(r.right - S(9) - badgeW, r.top + S(8), r.right - S(9), r.bottom - S(8));
            Round(dc, b, kAmber, kAmber, 20);
            Text(dc, badge, b, g_fSmall, kDarkText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        Text(dc, label, tr, g_fTab, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (dot) {
            const int cx = r.right - S(20), cy = (r.top + r.bottom) / 2, rad = S(4);
            HBRUSH b = CreateSolidBrush(on ? RGB(200, 110, 0) : kAmber);
            HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, cx - rad, cy - rad, cx + rad + 1, cy + rad + 1);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(b);
        }
        AddHit(r, t.a);
        x += tw + S(8);
    }
    std::string st = g_steamStatus + (g_serverStatus.empty() ? "" : "  ·  " + g_serverStatus);
    if (g_screen != kPartyTab && g_screen != kHost) Text(dc, W(st), Rc(x + S(12), S(14), cr.right - S(20), S(50)), g_fSmall, kMuted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    int count = 0;
    if (const Running* run = Playing(&count)) {
        RECT bar = Rc(0, S(66), cr.right, S(66) + S(36));
        Fill(dc, bar, RGB(18, 64, 40));
        Fill(dc, Rc(0, bar.bottom, cr.right, bar.bottom + S(1)), kGreen);
        Text(dc, BarText(*run, count), Rc(S(20), bar.top, cr.right - S(20), bar.bottom), g_fButton, kGreen,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        // In case TwoFly has it wrong: off the bar by hand. The game itself is left alone.
        const RECT hide = Rc(cr.right - S(20) - S(90), bar.top + S(7), cr.right - S(20), bar.bottom - S(7));
        Button(dc, hide, L"Not running", false, kHideRun, (int)run->id, g_fSmall);
        Text(dc, L"TwoFly stays open", Rc(S(20), bar.top, hide.left - S(12), bar.bottom), g_fSmall,
             kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
}

std::wstring SizeText(unsigned long long b) {
    if (b >= (1ull << 30)) {
        wchar_t buf[32];
        swprintf(buf, 32, L"%.1f GB", b / 1073741824.0);
        return buf;
    }
    return std::to_wstring(b >> 20) + L" MB";
}

// An update that the UPDATE button can do.
bool UpdateReady(const games::Game& g) { return games::Outdated(g) && g.updateBlock.empty(); }

// The What's new button: on every card whose repo has releases, up to date or not.
bool HasNotes(const games::Game& g) { return g.profile && !g.latestVersion.empty(); }

// The line with the versions, with What's new and Check at the end of it. A card where TwoFly can install the
// update itself gets UPDATE in the place of Check, as soon as one is ready (and Check again once it is done).
void VersionLine(HDC dc, int i, const std::wstring& ver, int x, int y, int right) {
    if (HasNotes(g_games[i])) {
        const std::wstring label = L"What's new";
        const int w = TextWidth(dc, label, g_fSmall) + S(16);
        Button(dc, Rc(right - w, y - S(2), right, y + S(19)), label, false, kNotes, i, g_fSmall);
        right -= w + S(6);
    }
    if (Locked(g_games[i])) {  // its first update runs, or it is moving: nothing to press
    } else if (g_games[i].profile && UpdateReady(g_games[i])) {  // the same update the button at the bottom starts
        const std::wstring label = L"UPDATE";
        const int w = TextWidth(dc, label, g_fSmall) + S(16);
        Button(dc, Rc(right - w, y - S(2), right, y + S(19)), label, false, kUpdateGame, i, g_fSmall,
               g_gameUpdating.count(i) == 0);
        right -= w + S(6);
    } else if (g_games[i].profile) {  // asks GitHub for this game only
        const bool busy = g_checkingOne.count(g_games[i].exe) > 0;
        const std::wstring label = busy ? L"Checking..." : L"Check";
        const int w = TextWidth(dc, L"Checking...", g_fSmall) + S(16);
        Button(dc, Rc(right - w, y - S(2), right, y + S(19)), label, false, kCheckOne, i, g_fSmall, !busy);
        right -= w + S(6);
    }
    Text(dc, ver, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
}

// How a running or failed job on a card is called.
const wchar_t* OpText(int index, bool failed) {
    auto it = g_gameOp.find(index);
    Action a = it == g_gameOp.end() ? kUpdateGame : it->second;
    if (a == kModInstall) return failed ? L"Not installed: " : L"Installing the mod... ";
    if (a == kModRemove) return failed ? L"Not removed: " : L"Removing the mod... ";
    return failed ? L"Update failed: " : L"Updating... ";
}

// A player's own game folder (games::Plain): the lines below the name, and the buttons. x..right: the inside.
void PaintPlainCard(HDC dc, int i, int x, int y, int right, int by) {
    using games::Plain;
    const games::Game& g = g_games[i];
    const bool mod = modfolder::Supported(g.profile->id), moving = IsMoving(g) || IsDeleting(g), working = g_gameUpdating.count(i) > 0 || moving;
    const bool playing = IsPlaying(i), running = g.running || IsOpen(i);
    const bool free = !working && !running;  // the files may be changed
    auto failed = g_gameUpdErr.find(i);
    std::wstring folder = g.root.substr(g.root.find_last_of(L'\\') + 1);
    Text(dc, folder + L"\\" + g.file, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
    y += S(20);
    std::wstring ver = g.plain == Plain::Modded ? L"mod v" + W(g.localVersion) : L"original game";
    if (mod && !g.latestVersion.empty())
        ver += (g.plain == Plain::Modded ? L"  ·  newest v" : L"  ·  newest mod v") + W(g.latestVersion);
    if (g.plain != Plain::Checking) VersionLine(dc, i, ver, x, y, right);
    y += S(20);

    std::wstring st, sub;  // the state, and a small line below it
    COLORREF sc = kMuted;
    HFONT sf = g_fBody;
    bool install = false, update = false, remove = false, start = true;
    switch (g.plain) {
        case Plain::Original:
            st = g.latestVersion.empty() && g.checked ? L"Online mod: no connection to look for it" : L"Online mod available: press INSTALL MOD";
            sc = kAmber;
            sub = L"Adds LAN and Steam play, can be undone";
            install = true;
            break;
        case Plain::Unsupported:
            st = g.note.find("cannot be read") != std::string::npos ? L"Cannot look at your game now"
                                                                    : L"The mod does not support this version";
            sc = kAmber;
            sub = W(g.note);
            break;
        case Plain::NotYet:
            st = L"Original game: PLAY only";
            sub = L"TwoFly cannot add its mod to a plain folder yet";
            break;
        case Plain::Missing:
            st = L"Files missing";
            sc = kRed;
            sub = W(g.note);
            start = g.file != L"gta2 manager.exe";
            break;
        case Plain::Online:
            st = L"Only online in OneDrive";
            sub = W(g.note) + L" must be on this PC first";
            break;
        case Plain::Modded:
            remove = true;
            update = UpdateReady(g);
            if (!g.updateBlock.empty() && games::Outdated(g)) st = L"Mod installed; " + W(g.updateBlock), sc = kAmber, sf = g_fSmall;
            else if (update) st = L"Mod update ready: press UPDATE", sc = kAmber;
            else if (g.latestVersion.empty() || g.localVersion.empty()) st = L"Mod installed";
            else st = L"Mod installed, up to date", sc = kGreen;
            break;
        default:
            st = L"Looking at your game...";
    }
    const auto kept = g_keptBecause.find(Key(g.exe));
    if (moving) {
        st = IsDeleting(g) ? L"Deleting..." : L"Moving...";
        sc = kAmber;
        sf = g_fBody;
    } else if (working) {
        st = g_gameUpdating[i] < 0 ? std::wstring(L"Nothing changed yet: your choice first")
                                   : OpText(i, false) + std::to_wstring(g_gameUpdating[i]) + L"%";
        sc = kAmber;
        sf = g_fBody;
    } else if (running) {
        st = playing ? L"The game is running" : L"Something of this game is still open";
        sc = playing ? kGreen : kAmber;
        sf = g_fBody;
        if (install || remove) sub = L"Close it to change the mod";
    } else if (kept != g_keptBecause.end()) {
        st = L"Not deleted: " + W(kept->second);
        sc = kRed;
        sf = g_fSmall;
    } else if (failed != g_gameUpdErr.end()) {
        st = OpText(i, true) + W(failed->second);
        sc = kRed;
        sf = g_fSmall;
    }
    Text(dc, st, Rc(x, y, right, y + S(20)), sf, sc);
    y += S(22);
    if (remove) {
        const std::wstring label = L"REMOVE MOD";
        int w = TextWidth(dc, label, g_fSmall) + S(16);
        Button(dc, Rc(right - w, y - S(2), right, y + S(19)), label, false, kModRemove, i, g_fSmall, free);
        int open = 0;
        for (const auto& l : g_lobbies) open += l.game == g.profile->id;
        for (const auto& l : g_servers) open += l.game == g.profile->id && l.source == servers::kLan;
        if (sub.empty() || !open) sub = !sub.empty() ? sub : open ? std::to_wstring(open) + (open == 1 ? L" game open" : L" games open") : L"No games open";
        Text(dc, sub, Rc(x, y, right - w - S(6), y + S(18)), g_fSmall, open ? kGreen : kMuted);
    } else {
        Text(dc, sub, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
    }

    const int wAll = right - x, h = S(36);
    std::wstring exe, args, label;
    games::Env env;
    if (install) {
        int w = wAll * 3 / 5;
        Button(dc, Rc(x, by, x + w, by + h), L"INSTALL MOD", true, kModInstall, i, nullptr, free);
        Button(dc, Rc(x + w + S(6), by, right, by + h), L"PLAY", false, kPlay, i, nullptr, !working);
    } else if (games::Second(g, &exe, &args, &label, &env)) {
        int wPlay = update ? wAll * 2 / 5 : wAll * 3 / 5, wUpd = update ? wAll * 3 / 10 : 0;
        Button(dc, Rc(x, by, x + wPlay, by + h), L"PLAY", true, kPlay, i, nullptr, !working);
        int bx = x + wPlay + S(6);
        if (update) Button(dc, Rc(bx, by, bx + wUpd - S(6), by + h), L"UPDATE", false, kUpdateGame, i, nullptr, free);
        Button(dc, Rc(bx + wUpd, by, right, by + h), label, false, kSettingsGame, i, g_fBody, !working);
    } else if (start) {
        Button(dc, Rc(x, by, right, by + h), L"PLAY", true, kPlay, i, nullptr, !working);
    }
}

// "18:20", or "11 December, 18:20" on another day.
std::wstring ClockText(long long unix) {
    const std::time_t t = (std::time_t)unix, now = std::time(nullptr);
    const std::tm at = *std::localtime(&t), today = *std::localtime(&now);
    wchar_t buf[48];
    wcsftime(buf, 48, L"%H:%M", &at);
    if (at.tm_yday == today.tm_yday && at.tm_year == today.tm_year) return buf;
    static const wchar_t* const month[] = {L"January", L"February", L"March", L"April", L"May", L"June", L"July",
                                           L"August", L"September", L"October", L"November", L"December"};
    return std::to_wstring(at.tm_mday) + L" " + month[at.tm_mon] + L", " + buf;
}

// The row above the cards: CHECK FOR UPDATES, and what TwoFly knows. Everything up to date is said only when that is
// true for every game: a game whose version TwoFly cannot see is named instead.
struct CheckText {
    std::wstring head, sub;
    COLORREF color = kMuted;
};
CheckText Summary() {
    CheckText t;
    int ready = 0, blocked = 0, updating = 0, fine = 0, cloud = 0, unknown = 0, unasked = 0;
    long long asked = 0;  // the game that was asked longest ago
    for (size_t i = 0; i < g_games.size(); ++i) {
        const games::Game& g = g_games[i];
        if (!g.profile || (!games::CanPlayOnline(g) && g.plain != games::Plain::Online)) continue;
        if (g.asked && (!asked || g.asked < asked)) asked = g.asked;
        if (g_gameUpdating.count((int)i) || IsSettling(g)) ++updating;
        else if (g.cloudOnly || g.plain == games::Plain::Online) ++cloud;
        else if (g.noRelease) continue;
        else if (g.latestVersion.empty()) ++unasked;
        else if (g.localVersion.empty()) ++unknown;
        else if (!games::Outdated(g)) ++fine;
        else if (g.updateBlock.empty()) ++ready;
        else ++blocked;
    }
    auto count = [](int n, const wchar_t* one, const wchar_t* more) { return std::to_wstring(n) + (n == 1 ? one : more); };
    if (ready) t.head = count(ready, L" update ready", L" updates ready"), t.color = kAmber;
    else if (updating) t.head = L"Updating " + count(updating, L" game", L" games"), t.color = kAmber;
    else if (blocked + cloud + unknown + unasked) t.head = fine + blocked ? L"No updates ready" : L"Nothing to compare";
    else if (fine) t.head = L"Everything is up to date", t.color = kGreen;
    else t.head = L"No games to check";

    std::vector<std::wstring> sub;
    const long long limit = releases::LimitedUntil();
    using releases::Answer;
    Answer problem = g_check.problem;
    if (problem == Answer::Limited && !limit) problem = Answer::Cached;  // it may be tried again
    if (g_check.pressed || g_check.round) {
        t.head = g_check.round ? L"Checking " + std::to_wstring(std::min(g_check.done + 1, g_check.total)) + L" of " +
                                     std::to_wstring(g_check.total) + L"..."
                               : L"Looking in your games folder...";
        t.color = kText;
    } else if (problem == Answer::Offline || problem == Answer::Failed || problem == Answer::Limited) {
        const std::wstring old = asked ? L": these are the last known versions" : L"";
        if (asked) sub.push_back(t.head);
        t.head = problem == Answer::Offline  ? L"No connection" + old
                 : problem == Answer::Failed ? L"GitHub gave no usable answer" + old
                                             : L"GitHub's hourly limit is reached: you can check again at " + ClockText(limit + 59);
        t.color = kAmber;
    }
    sub.push_back(asked ? L"Last checked " + ClockText(asked) : L"Not checked yet");
    if (cloud) sub.push_back(std::to_wstring(cloud) + L" only online in OneDrive");
    if (unknown) sub.push_back(count(unknown, L" installed version unknown", L" installed versions unknown"));
    if (unasked && asked) sub.push_back(std::to_wstring(unasked) + L" without an answer");
    if (blocked) sub.push_back(std::to_wstring(blocked) + L" that TwoFly cannot update");
    for (const auto& s : sub) t.sub += (t.sub.empty() ? L"" : L"  \x00B7  ") + s;
    return t;
}

void PaintCheckRow(HDC dc, const RECT& cr) {
    const int y = Top() - S(8), pad = S(20);
    Fill(dc, Rc(0, Top() - S(16), cr.right, Top() + S(32)), kBg);  // the cards scroll under it
    const int wait = CheckWait();
    const std::wstring normal = L"CHECK FOR UPDATES (F5)";
    const std::wstring label = g_check.pressed ? L"CHECKING..." : wait ? L"CHECK AGAIN IN " + std::to_wstring(wait) + L" S" : normal;
    const RECT b = Rc(pad, y, pad + TextWidth(dc, normal, g_fButton) + S(28), y + S(34));
    Button(dc, b, label, false, kCheckGames, 0, nullptr, !g_check.pressed && !wait);
    // Top right: tiles or a compact list. The choice is remembered in twofly.ini.
    const int listW = TextWidth(dc, L"List", g_fBody) + S(24);
    const int tilesW = TextWidth(dc, L"Tiles", g_fBody) + S(24);
    const RECT listR = Rc(cr.right - pad - listW, y, cr.right - pad, y + S(34));
    const RECT tilesR = Rc(listR.left - S(6) - tilesW, y, listR.left - S(6), y + S(34));
    Button(dc, tilesR, L"Tiles", !g_gamesList, kGamesView, 0, g_fBody);
    Button(dc, listR, L"List", g_gamesList, kGamesView, 1, g_fBody);
    const CheckText t = Summary();
    const int x = b.right + S(14), right = tilesR.left - S(14);
    Text(dc, t.head, Rc(x, y - S(1), right, y + S(19)), g_fBody, t.color);
    Text(dc, t.sub, Rc(x, y + S(18), right, y + S(35)), g_fSmall, kMuted);
}

// The update/status line of a game card, shared by tiles and the compact list.
std::wstring GameStatus(int i, COLORREF& sc, HFONT& stFont) {
    const auto& g = g_games[i];
    std::wstring st;
    sc = kMuted;
    bool pending = g.localVersion.empty() && g.latestVersion.empty() && !g.checked;
    bool updating = g_gameUpdating.count(i) > 0;
    auto failed = g_gameUpdErr.find(i);
    stFont = g_fBody;
    const auto kept = g_keptBecause.find(Key(g.exe));
    if (IsMoving(g) || IsDeleting(g)) {
        st = IsMoving(g) ? L"Moving..." : L"Deleting...";
        sc = kAmber;
    } else if (kept != g_keptBecause.end() && !updating) {
        st = L"Not deleted: " + W(kept->second);
        sc = kRed;
        stFont = g_fSmall;
    } else if (IsSettling(g) && !updating) {
        st = L"Updating...";
        sc = kAmber;
    } else if (g.cloudOnly) {
        st = L"Not downloaded from OneDrive yet";
    } else if (g.partsOnline && !updating) {
        st = L"Game data not downloaded from OneDrive yet";
    } else if (updating) {
        st = L"Updating... " + std::to_wstring(g_gameUpdating[i]) + L"%";
        sc = kAmber;
    } else if (failed != g_gameUpdErr.end()) {
        st = L"Update failed: " + W(failed->second);
        sc = kRed;
        stFont = g_fSmall;
    } else if (pending) {
        st = L"Getting the version...";
    } else if (games::Outdated(g) && !g.updateBlock.empty()) {
        // a block that is a whole sentence (e.g. the full FIFA build) is shown as it is
        st = isupper((unsigned char)g.updateBlock[0]) ? W(g.updateBlock) : L"Update: " + W(g.updateBlock);
        sc = kAmber;
        stFont = g_fSmall;
    } else if (UpdateReady(g)) {
        st = L"Update ready: press UPDATE";
        sc = kAmber;
    } else if (!g.localVersion.empty() && !g.latestVersion.empty()) {
        st = L"Up to date";
        sc = kGreen;
    } else if (g_notUpdated.count(Key(g.exe))) {
        st = L"Not updated yet: press UPDATE";
        sc = kAmber;
    } else if (!g.profile) {
        st = L"Unknown game: start only";
    } else {
        st = g.noRelease ? L"No release to compare with yet" : g.localVersion.empty() ? L"Installed version unknown" : L"Newest version unknown";
    }
    return st;
}

// The UPDATE button of a card: an update is ready, or the one right after a download did not work.
bool WantsUpdate(const games::Game& g) {
    return UpdateReady(g) || (g_notUpdated.count(Key(g.exe)) && (g.localVersion.empty() || g.latestVersion.empty()));
}

// Compact list row: one game per line, with the same actions as its card. Used when the Tiles/List switch is on List.
constexpr int kRowEnd = kTrashSize + 18;  // at the end of every row, clear of the buttons: the trash can
void PaintGameRow(HDC dc, int i, const RECT& r) {
    using games::Plain;
    const auto& g = g_games[i];
    const int pad = S(14);
    const int x = r.left + pad, right = r.right - pad - S(kRowEnd);
    const bool updating = g_gameUpdating.count(i) > 0;
    const bool news = games::Outdated(g) && !updating && !Locked(g);
    Round(dc, r, news ? kAmber : kPanel, news ? kAmber : kPanel, 10);
    if (news) Round(dc, Rc(r.left + S(2), r.top + S(2), r.right - S(2), r.bottom - S(2)), kPanel, kPanel, 8);
    const int bh = S(34), by = r.top + ((r.bottom - r.top) - bh) / 2;
    const int btnW = std::min(right - x, S(300));
    const int bx = right - btnW;
    const int textRight = bx - S(16);
    if (HasTrash(g)) Trash(dc, i, r.right - pad - S(kTrashSize), (r.top + r.bottom - S(kTrashSize)) / 2);
    Text(dc, g.name, Rc(x, r.top + S(8), textRight, r.top + S(32)), g_fCard, kText,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (g.plain != Plain::No) {
        std::wstring folder = g.root.substr(g.root.find_last_of(L'\\') + 1);
        Text(dc, folder + L"\\" + g.file + L"  ·  " + SizeText(g.size + g.parts),
             Rc(x, r.top + S(34), textRight, r.top + S(52)), g_fSmall, kMuted,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        bool install = false, update = false, remove = false, start = true, free = false;
        const bool moving = IsMoving(g) || IsDeleting(g), working = updating || moving, playing = IsPlaying(i), running = g.running || IsOpen(i);
        free = !working && !running;
        std::wstring st;
        COLORREF sc = kMuted;
        HFONT sf = g_fSmall;
        switch (g.plain) {
            case Plain::Original:
                st = g.latestVersion.empty() && g.checked ? L"Online mod: no connection to look for it" : L"Online mod available: press INSTALL MOD";
                sc = kAmber; install = true; break;
            case Plain::Unsupported:
                st = g.note.find("cannot be read") != std::string::npos ? L"Cannot look at your game now" : L"The mod does not support this version";
                sc = kAmber; break;
            case Plain::NotYet:
                st = L"Original game: PLAY only"; break;
            case Plain::Missing:
                st = L"Files missing"; sc = kRed; start = g.file != L"gta2 manager.exe"; break;
            case Plain::Online:
                st = L"Only online in OneDrive"; break;
            case Plain::Modded:
                remove = true; update = UpdateReady(g);
                if (!g.updateBlock.empty() && games::Outdated(g)) st = L"Mod installed; " + W(g.updateBlock), sc = kAmber;
                else if (update) st = L"Mod update ready: press UPDATE", sc = kAmber;
                else if (g.latestVersion.empty() || g.localVersion.empty()) st = L"Mod installed";
                else st = L"Mod installed, up to date", sc = kGreen;
                break;
            default: st = L"Looking at your game...";
        }
        auto failed = g_gameUpdErr.find(i);
        const auto kept = g_keptBecause.find(Key(g.exe));
        if (moving) {
            st = IsDeleting(g) ? L"Deleting..." : L"Moving...";
            sc = kAmber;
        } else if (working) {
            st = g_gameUpdating[i] < 0 ? std::wstring(L"Nothing changed yet: your choice first") : OpText(i, false) + std::to_wstring(g_gameUpdating[i]) + L"%";
            sc = kAmber;
        } else if (running) {
            st = playing ? L"The game is running" : L"Something of this game is still open";
            sc = playing ? kGreen : kAmber;
        } else if (kept != g_keptBecause.end()) {
            st = L"Not deleted: " + W(kept->second); sc = kRed;
        } else if (failed != g_gameUpdErr.end()) {
            st = OpText(i, true) + W(failed->second); sc = kRed;
        }
        Text(dc, st, Rc(x, r.top + S(54), textRight, r.top + S(72)), sf, sc,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (install) {
            const int w = btnW * 3 / 5;
            Button(dc, Rc(bx, by, bx + w, by + bh), L"INSTALL MOD", true, kModInstall, i, nullptr, free);
            Button(dc, Rc(bx + w + S(6), by, right, by + bh), L"PLAY", false, kPlay, i, nullptr, !working);
        } else if (remove) {
            const int wPlay = btnW * (update ? 2 : 3) / 5;
            Button(dc, Rc(bx, by, bx + wPlay, by + bh), L"PLAY", true, kPlay, i, nullptr, !working);
            int bx2 = bx + wPlay + S(6);
            if (update) {
                const int wUpd = btnW * 3 / 10;
                Button(dc, Rc(bx2, by, bx2 + wUpd - S(6), by + bh), L"UPDATE", false, kUpdateGame, i, nullptr, free);
                bx2 += wUpd;
            }
            Button(dc, Rc(bx2, by, right, by + bh), L"REMOVE MOD", false, kModRemove, i, g_fSmall, free);
        } else if (start) {
            Button(dc, Rc(bx, by, right, by + bh), L"PLAY", true, kPlay, i, nullptr, !working);
        }
        return;
    }
    std::wstring ver;
    if (!g.localVersion.empty()) ver = L"v" + W(g.localVersion);
    if (!g.latestVersion.empty()) ver += (ver.empty() ? L"" : L"  ·  ") + (L"newest v" + W(g.latestVersion));
    std::wstring info = g.file + L"  ·  " + SizeText(g.size + g.parts) + (MacRoute(i) ? L"  ·  Apple Silicon" : L"");
    if (!ver.empty()) info += L"  ·  " + ver;
    Text(dc, info, Rc(x, r.top + S(34), textRight, r.top + S(52)), g_fSmall, kMuted,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    COLORREF sc = kMuted;
    HFONT stFont = g_fBody;
    std::wstring st = GameStatus(i, sc, stFont);
    Text(dc, st, Rc(x, r.top + S(54), textRight, r.top + S(72)), g_fSmall, sc,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    auto failed = g_gameUpdErr.find(i);
    if (g.profile) {
        const bool settling = Locked(g);
        bool retry = failed != g_gameUpdErr.end() && !updating && !g.cloudOnly;
        bool upd = ((WantsUpdate(g) && !updating) || retry) && !settling;
        const bool second = g.profile->secondLabel != nullptr;
        int wPlay = !upd ? (second ? btnW * 3 / 5 : btnW) : !second ? btnW * 3 / 5 : retry ? btnW / 3 : btnW * 2 / 5;
        int wUpd = !upd ? 0 : !second ? btnW - wPlay : retry ? btnW * 2 / 5 : btnW * 3 / 10;
        const wchar_t* play = g.profile->playLabel ? g.profile->playLabel : L"PLAY";
        if (g.profile->playShort && TextWidth(dc, play, g_fButton) > wPlay - S(12)) play = g.profile->playShort;
        Button(dc, Rc(bx, by, bx + wPlay, by + bh), play, true, kPlay, i, nullptr, !settling);
        int x2 = bx + wPlay + S(6);
        if (upd) {
            Button(dc, Rc(x2, by, x2 + wUpd - S(6), by + bh), retry ? L"Try again" : L"UPDATE", false,
                   kUpdateGame, i, retry ? g_fBody : g_fButton);
            x2 += wUpd;
        }
        if (second) Button(dc, Rc(x2, by, right, by + bh), g.profile->secondLabel, false, kSettingsGame, i, g_fBody, !settling);
    } else {
        Button(dc, Rc(bx, by, right, by + bh), L"START", true, kSettingsGame, i, nullptr, !Locked(g));
    }
}

// ---------------------------------------------------------------- private downloads on GAMES (download.h)

// Behind the installed games: what the link offers and is not here, and what is under way. A game that is on GAMES
// already, in whatever version, is never offered.
void RefreshOffers() {
    using download::State;
    g_offers.clear();
    if (g_macOn && g_locGone) return;  // C:\TwoFly\Games leads nowhere now: a download has no place, and the games are on that disk
    for (auto& it : download::Items()) {
        if (!gamesmac::Shows(g_macs, it.profile, it.exe, it.id)) continue;  // a Mac: only games with a Mac app
        const std::wstring file = it.exe.substr(it.exe.find_last_of(L'\\') + 1);
        if (it.state == State::Available || it.state == State::Placed) {
            const bool here = std::any_of(g_games.begin(), g_games.end(), [&](const games::Game& g) {
                return (it.profile && g.profile == it.profile) || _wcsicmp(g.file.c_str(), file.c_str()) == 0;
            });
            if (here || (it.state == State::Available && GetFileAttributesW(it.exe.c_str()) != INVALID_FILE_ATTRIBUTES)) continue;
        }
        g_offers.push_back(std::move(it));
    }
}

int OfferArg(const std::string& id) {
    auto at = std::find(g_offerIds.begin(), g_offerIds.end(), id);
    if (at == g_offerIds.end()) at = g_offerIds.insert(at, id);
    return (int)(at - g_offerIds.begin());
}

// "12 of 46 MB", "1.2 of 3.0 GB": both in the unit of the whole.
std::wstring AmountText(uint64_t done, uint64_t size) {
    wchar_t buf[48];
    if (size >= (1ull << 30)) swprintf(buf, 48, L"%.1f of %.1f GB", done / 1073741824.0, size / 1073741824.0);
    else swprintf(buf, 48, L"%u of %u MB", (unsigned)(done >> 20), (unsigned)(size >> 20));
    return buf;
}

std::wstring TimeLeft(int seconds) {
    if (seconds < 0) return {};
    if (seconds < 50) return L"less than a minute left";
    const int m = (seconds + 59) / 60;
    if (m < 60) return std::to_wstring(m) + L" min left";
    return std::to_wstring(m / 60) + L" h " + std::to_wstring(m % 60) + L" min left";
}

struct OfferLook {
    std::wstring info, status;
    COLORREF color = kMuted;
    bool bar = false, small = false;
};
OfferLook LookOf(const download::Item& it) {
    using download::State;
    OfferLook l;
    const std::wstring pct = std::to_wstring(it.percent) + L"%";
    const bool begun = it.state != State::Available && it.state != State::Waiting && it.done;
    l.info = begun ? AmountText(it.done, it.size) : SizeText(it.size);
    l.bar = begun;
    switch (it.state) {
        case State::Available: break;  // the button says it
        case State::Waiting: l.status = it.text.empty() ? L"Waiting" : L"Waiting for " + W(it.text); break;
        case State::Loading: {
            const std::wstring left = TimeLeft(it.secondsLeft);
            l.status = pct + (left.empty() ? L"" : L"  \x00B7  " + left);
            l.color = kAmber;
            break;
        }
        case State::Offline: l.status = L"No connection: goes on by itself", l.color = kAmber; break;
        case State::Paused: l.status = L"Paused at " + pct; break;
        case State::Checking: l.status = L"Checking the files... " + pct, l.color = kAmber; break;
        case State::Placed: l.status = L"Almost ready...", l.color = kAmber; break;
        case State::Failed: l.status = W(it.text), l.color = kRed, l.small = true, l.bar = false; break;
    }
    return l;
}

void OfferButtons(HDC dc, const download::Item& it, const RECT& r) {
    using download::State;
    const int arg = OfferArg(it.id), w = (r.right - r.left) * 3 / 5;
    const RECT left = Rc(r.left, r.top, r.left + w, r.bottom), rest = Rc(left.right + S(6), r.top, r.right, r.bottom);
    switch (it.state) {
        case State::Available: Button(dc, r, L"DOWNLOAD", false, kDlGet, arg); return;
        case State::Placed: return;
        case State::Waiting:
        case State::Checking: Button(dc, r, L"CANCEL", false, kDlCancel, arg); return;
        case State::Loading:
        case State::Offline: Button(dc, left, L"PAUSE", false, kDlPause, arg); break;
        case State::Paused: Button(dc, left, L"RESUME", true, kDlGet, arg); break;
        case State::Failed: Button(dc, left, L"TRY AGAIN", false, kDlGet, arg); break;
    }
    Button(dc, rest, L"CANCEL", false, kDlCancel, arg);
}

void ProgressBar(HDC dc, const RECT& r, int percent) {
    Fill(dc, r, kEdit);
    Fill(dc, Rc(r.left, r.top, r.left + (int)((long long)(r.right - r.left) * std::min(100, percent) / 100), r.bottom), kAccent);
}

// The same card (or row in List) as an installed game has.
void PaintOffer(HDC dc, const download::Item& it, const RECT& r) {
    const OfferLook l = LookOf(it);
    Round(dc, r, kPanel, kPanel, 10);
    int x = r.left + S(14), right = r.right - S(14), y = r.top + S(12);
    if (g_gamesList) {
        right -= S(kRowEnd);  // the buttons in line with those of the games
        const int btnW = std::min(right - x, S(300)), bh = S(34), by = r.top + ((r.bottom - r.top) - bh) / 2;
        const int textRight = right - btnW - S(16);
        Text(dc, it.name, Rc(x, r.top + S(8), textRight, r.top + S(32)), g_fCard, kText,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        Text(dc, l.info, Rc(x, r.top + S(34), textRight, r.top + S(52)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        Text(dc, l.status, Rc(x, r.top + S(54), textRight, r.top + S(72)), g_fSmall, l.color, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (l.bar) ProgressBar(dc, Rc(x + S(220), r.top + S(61), std::max(x + S(220), textRight), r.top + S(65)), it.percent);
        OfferButtons(dc, it, Rc(right - btnW, by, right, by + bh));
        return;
    }
    Text(dc, it.name, Rc(x, y, right, y + S(24)), g_fCard, kText);
    y += S(26);
    Text(dc, l.info, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
    y += S(24);
    if (l.small) Text(dc, l.status, Rc(x, y, right, y + S(52)), g_fSmall, l.color, DT_LEFT | DT_WORDBREAK);
    else Text(dc, l.status, Rc(x, y, right, y + S(20)), g_fBody, l.color);
    if (l.bar) ProgressBar(dc, Rc(x, y + S(30), right, y + S(34)), it.percent);
    const int by = r.bottom - S(12) - S(36);
    OfferButtons(dc, it, Rc(x, by, right, by + S(36)));
}

// The one place on GAMES where a link is entered: a small text link. It goes once a link is saved (SETTINGS has it then),
// and comes back when that link stops working. right: the text ends here (at the bottom), else it starts at x.
int PaintLinkEntry(HDC dc, int x, int y, int right = 0) {
    const download::ListState st = download::List();
    std::wstring t;
    COLORREF c = kMuted;
    if (st == download::ListState::None) t = L"Add a private download link";
    else if (st == download::ListState::Refused || st == download::ListState::Bad)
        t = L"Your download link does not work any more: replace it", c = kAmber;
    else if (st == download::ListState::Offline) t = L"Downloads: no connection";
    else return right;
    const bool action = st != download::ListState::Offline;
    HFONT f = action ? g_fSmallU : g_fSmall;
    const int w = TextWidth(dc, t, f);
    if (right) x = right - w;
    const RECT r = Rc(x, y, x + w + S(2), y + S(20));
    Text(dc, t, r, f, c, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (action) AddHit(Rc(r.left - S(4), r.top - S(2), r.right + S(4), r.bottom + S(2)), kLinkEdit);
    return x;
}

void PaintGames(HDC dc, const RECT& cr) {
    const int count = (int)(g_games.size() + g_offers.size());
    int pad = S(20), gap = g_gamesList ? S(6) : S(14), ch = g_gamesList ? S(78) : S(176);
    const int first = Top() + S(36);  // below the CHECK FOR UPDATES row
    auto columnsFor = [&](int right, int* cols, int* cw) {
        int avail = std::max(0, right - pad);
        if (g_gamesList) {
            *cols = 1;
            *cw = std::max(1, avail);
            return;
        }
        *cols = std::max(1, (avail + gap) / (S(300) + gap));
        *cw = std::max(1, (avail - (*cols - 1) * gap) / *cols);
    };
    int cols = 1, cw = 0, rows = 0;
    int contentRight = cr.right - pad;
    columnsFor(contentRight, &cols, &cw);
    rows = (count + cols - 1) / cols;
    int maxScroll = std::max(0, first + rows * (ch + gap) + S(32) - (int)cr.bottom);
    const bool bar = count && maxScroll > 0;
    int sbLeft = 0, sbRight = 0;
    if (bar) {
        sbRight = cr.right - S(10);
        sbLeft = sbRight - S(12);
        contentRight = sbLeft - S(8);  // keep the cards clear of the bar
        columnsFor(contentRight, &cols, &cw);
        rows = (count + cols - 1) / cols;
        maxScroll = std::max(0, first + rows * (ch + gap) + S(32) - (int)cr.bottom);
    }
    g_gamesScrollMax = maxScroll;
    g_scroll = std::max(0, std::min(g_scroll, maxScroll));
    if (!bar) {
        SetRectEmpty(&g_gamesTrack);
        SetRectEmpty(&g_gamesThumb);
        g_scrollDrag = false;
    } else {
        const int trackTop = first, trackBottom = std::max(first + S(20), (int)cr.bottom - S(34));
        const int trackH = std::max(1, trackBottom - trackTop);
        const int viewH = std::max(1, (int)cr.bottom - first);
        int thumbH = std::max(S(28), (int)((long long)trackH * viewH / (viewH + maxScroll)));
        thumbH = std::min(thumbH, trackH);
        const int thumbTop = trackTop + (int)((long long)(trackH - thumbH) * g_scroll / std::max(1, maxScroll));
        g_gamesTrack = Rc(sbLeft, trackTop, sbRight, trackBottom);
        g_gamesThumb = Rc(sbLeft, thumbTop, sbRight, thumbTop + thumbH);
        Round(dc, g_gamesTrack, kEdit, kLine, 6);
        Round(dc, g_gamesThumb, kAccent, kAccent, 6);
    }
    int top = first - g_scroll;
    if (!count) {
        top = Top();
        g_gamesScrollMax = 0;
        g_scroll = 0;
        if (g_locGone) {
            Text(dc, L"Your games folder is not there now. Is its disk connected?", Rc(pad, top, cr.right - pad, top + S(30)), g_fCard, kText);
            Text(dc, g_macOn ? W(g_macLoc.path) : location::Folder(), Rc(pad, top + S(34), cr.right - pad, top + S(56)), g_fBody, kMuted,
                 DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);
            return;
        }
        auto macOnly = [&](int y) {  // the other games in the folder are not shown there: say so
            if (g_macOn) Text(dc, MacOnlyText(), Rc(pad, y, cr.right - pad, y + S(22)), g_fSmall, kMuted, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        };
        if (download::HasLink()) {  // the games come from there: nothing to make or to open
            const download::ListState st = download::List();
            Text(dc, st == download::ListState::Asking    ? L"Looking for your games..."
                     : st == download::ListState::Offline ? L"No connection: TwoFly tries again by itself."
                     : st == download::ListState::Ok      ? L"There is nothing to download now."
                                                          : L"No games yet.",
                 Rc(pad, top, cr.right - pad, top + S(30)), g_fCard, kText);
            const bool broken = st == download::ListState::Refused || st == download::ListState::Bad;
            if (broken) PaintLinkEntry(dc, pad, top + S(36));
            macOnly(top + (broken ? S(66) : S(34)));
            return;
        }
        // The first start of someone who was given a link: that button comes first.
        Text(dc, L"No games yet.", Rc(pad, top, cr.right - pad, top + S(30)), g_fCard, kText);
        Button(dc, Rc(pad, top + S(42), pad + S(260), top + S(82)), L"ADD DOWNLOAD LINK", true, kLinkEdit);
        Button(dc, Rc(pad + S(272), top + S(42), pad + S(532), top + S(82)), L"OPEN GAMES FOLDER", false, kOpenGames);
        Text(dc, L"Were you given a private link? Add it here. Your own games go in the Games folder next to TwoFly.",
             Rc(pad, top + S(94), cr.right - pad, top + S(116)), g_fSmall, kMuted, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        macOnly(top + S(118));
        return;
    }
    auto cell = [&](int i) {
        const int l = pad + i % cols * (cw + gap), t = top + i / cols * (ch + gap);
        return Rc(l, t, l + cw, t + ch);
    };
    for (size_t k = 0; k < g_offers.size(); ++k) {
        const RECT r = cell((int)(g_games.size() + k));
        if (r.bottom >= S(66) && r.top <= cr.bottom) PaintOffer(dc, g_offers[k], r);
    }
    for (size_t i = 0; i < g_games.size(); ++i) {
        const auto& g = g_games[i];
        RECT r = cell((int)i);
        if (g_gamesList) {
            PaintGameRow(dc, (int)i, r);
            continue;
        }
        if (r.bottom < S(66) || r.top > cr.bottom) continue;
        const bool news = games::Outdated(g) && !g_gameUpdating.count((int)i) && !Locked(g);  // stands out, but stays where it is
        Round(dc, r, news ? kAmber : kPanel, news ? kAmber : kPanel, 10);
        if (news) Round(dc, Rc(r.left + S(2), r.top + S(2), r.right - S(2), r.bottom - S(2)), kPanel, kPanel, 8);
        int x = r.left + S(14), y = r.top + S(12), right = r.right - S(14);
        const bool trash = HasTrash(g);  // top right: the buttons that change with the game are lower
        if (trash) Trash(dc, (int)i, r.right - S(8 + kTrashSize), r.top + S(7));
        Text(dc, g.name, Rc(x, y, trash ? r.right - S(12 + kTrashSize) : right, y + S(24)), g_fCard, kText);
        y += S(26);
        if (g.plain != games::Plain::No) {
            PaintPlainCard(dc, (int)i, x, y, right, r.bottom - S(12) - S(36));
            continue;
        }
        // GamesMac: one small word says that PLAY starts it on the Mac's own runtime (no Rosetta).
        Text(dc, g.file + L"  ·  " + SizeText(g.size + g.parts) + (MacRoute((int)i) ? L"  ·  Apple Silicon" : L""),
             Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
        y += S(20);
        std::wstring ver;
        if (!g.localVersion.empty()) ver = L"v" + W(g.localVersion);
        if (!g.latestVersion.empty()) ver += (ver.empty() ? L"" : L"  ·  ") + (L"newest v" + W(g.latestVersion));
        VersionLine(dc, (int)i, ver, x, y, right);
        y += S(20);
        COLORREF sc = kMuted;
        HFONT stFont = g_fBody;
        const std::wstring st = GameStatus((int)i, sc, stFont);
        const bool updating = g_gameUpdating.count((int)i) > 0, settling = Locked(g);
        auto failed = g_gameUpdErr.find((int)i);
        Text(dc, st, Rc(x, y, right, y + S(20)), stFont, sc);
        y += S(22);
        int open = 0;
        if (g.profile) {
            for (const auto& l : g_lobbies) open += l.game == g.profile->id;
            for (const auto& l : g_servers) open += l.game == g.profile->id && l.source == servers::kLan;
        }
        if (g.profile && !g.profile->lobbyKey && g.profile->cardNote)  // its games are only listed in the game itself
            Text(dc, g.profile->cardNote, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
        else if (g.profile)
            Text(dc, open ? std::to_wstring(open) + (open == 1 ? L" game open" : L" games open") : L"No games open",
                 Rc(x, y, right, y + S(18)), g_fSmall, open ? kGreen : kMuted);
        int by = r.bottom - S(12) - S(36);
        if (g.profile) {
            bool retry = failed != g_gameUpdErr.end() && !updating && !g.cloudOnly;
            bool upd = ((WantsUpdate(g) && !updating) || retry) && !settling;
            int wAll = right - x;
            const bool second = g.profile->secondLabel != nullptr;
            int wPlay = !upd ? (second ? wAll * 3 / 5 : wAll) : !second ? wAll * 3 / 5 : retry ? wAll / 3 : wAll * 2 / 5;
            int wUpd = !upd ? 0 : !second ? wAll - wPlay : retry ? wAll * 2 / 5 : wAll * 3 / 10;  // no second button: up to the edge
            const wchar_t* play = g.profile->playLabel ? g.profile->playLabel : L"PLAY";
            if (g.profile->playShort && TextWidth(dc, play, g_fButton) > wPlay - S(12)) play = g.profile->playShort;
            Button(dc, Rc(x, by, x + wPlay, by + S(36)), play, true, kPlay, (int)i, nullptr, !settling);
            int bx = x + wPlay + S(6);
            if (upd) {
                Button(dc, Rc(bx, by, bx + wUpd - S(6), by + S(36)), retry ? L"Try again" : L"UPDATE", false,
                       kUpdateGame, (int)i, retry ? g_fBody : g_fButton);
                bx += wUpd;
            }
            if (second)
                Button(dc, Rc(bx, by, right, by + S(36)), g.profile->secondLabel, false, kSettingsGame, (int)i, g_fBody, !settling);
        } else {
            Button(dc, Rc(x, by, right, by + S(36)), L"START", true, kSettingsGame, (int)i, nullptr, !Locked(g));
        }
    }
    // What has scrolled under the row above or the line below cannot be clicked.
    const RECT seen = Rc(0, Top() + S(32), cr.right, cr.bottom - S(32));
    std::vector<Hit> hits;
    for (Hit h : g_hits)
        if (IntersectRect(&h.r, &h.r, &seen)) hits.push_back(h);
    g_hits = std::move(hits);
    PaintCheckRow(dc, cr);
}

// Drags or jumps the GAMES scroll bar to the mouse position y (client coordinates).
void DragGamesScroll(int y) {
    if (g_gamesScrollMax <= 0 || IsRectEmpty(&g_gamesTrack)) return;
    const int trackH = g_gamesTrack.bottom - g_gamesTrack.top;
    const int thumbH = g_gamesThumb.bottom - g_gamesThumb.top;
    const int span = std::max(1, trackH - thumbH);
    const int pos = std::max(0, std::min(span, y - g_scrollGrab - (int)g_gamesTrack.top));
    g_scroll = (int)((long long)pos * g_gamesScrollMax / span);
}

// Drags or jumps the JOIN list's scroll bar to the mouse position y (client coordinates).
void DragJoinScroll(int y) {
    if (g_joinScrollMax <= 0 || IsRectEmpty(&g_joinTrack)) return;
    const int trackH = g_joinTrack.bottom - g_joinTrack.top;
    const int thumbH = g_joinThumb.bottom - g_joinThumb.top;
    const int span = std::max(1, trackH - thumbH);
    const int pos = std::max(0, std::min(span, y - g_joinGrab - (int)g_joinTrack.top));
    g_scroll = (int)((long long)pos * g_joinScrollMax / span);
}

// Drags or jumps the HOST game chooser's scroll bar (g_hostScroll is a first row).
void DragHostScroll(int y) {
    if (g_hostScrollMax <= 0 || IsRectEmpty(&g_hostTrack)) return;
    const int trackH = g_hostTrack.bottom - g_hostTrack.top;
    const int thumbH = g_hostThumb.bottom - g_hostThumb.top;
    const int span = std::max(1, trackH - thumbH);
    const int pos = std::max(0, std::min(span, y - g_hostGrab - (int)g_hostTrack.top));
    g_hostScroll = (int)((long long)pos * g_hostScrollMax / span);
}

void Chip(HDC dc, int& x, int y, const std::wstring& label, bool on, Action a, int arg, HFONT f = nullptr, int pad = 26) {
    if (!f) f = g_fButton;
    int w = TextWidth(dc, label, f) + S(pad);
    RECT r = Rc(x, y, x + w, y + S(30));
    Round(dc, r, on ? kAccent : kPanel, on ? kAccent : kLine, 16);
    Text(dc, label, r, f, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(r, a, arg);
    x += w + S(6);
}

// The game chip's view (columns and filters) and its sort and filters.
const join::View& JoinView() {
    const auto& ps = games::Profiles();
    return join::ViewOf(g_filter >= 0 && g_filter < (int)ps.size() ? ps[g_filter].id : "all");
}
join::State& JoinState() {
    const join::View& v = JoinView();
    auto it = g_join.find(v.id);
    if (it == g_join.end()) it = g_join.emplace(v.id, join::Load(v)).first;
    return it->second;
}

// The search box follows the state (another game, filters cleared).
void ShowSearch() {
    SendMessageW(g_jSearch, EM_SETCUEBANNER, TRUE, (LPARAM)JoinView().searchCue);
    std::wstring s = JoinState().search;  // a copy: EN_CHANGE comes back here
    SetWindowTextW(g_jSearch, s.c_str());
}

void SaveJoinPrefs() {
    const auto& ps = games::Profiles();
    auto set = [](const wchar_t* k, const std::wstring& v) { util::IniSet(L"twofly.ini", L"join", k, v); };
    set(L"game", g_filter >= 0 && g_filter < (int)ps.size() ? W(ps[g_filter].id) : L"");
    set(L"source", std::to_wstring(g_source));
    join::Save(JoinView(), JoinState());
}

void LoadJoinPrefs() {
    join::MigrateIni();
    auto get = [](const wchar_t* k) { return util::IniGet(L"twofly.ini", L"join", k, L""); };
    const auto& ps = games::Profiles();
    std::string game = util::N(get(L"game"));
    for (size_t i = 0; i < ps.size(); ++i)
        if (game == ps[i].id) g_filter = (int)i;
    std::wstring v = get(L"source");
    if (!v.empty()) g_source = std::max(0, std::min(4, _wtoi(v.c_str())));
    if (g_source == 2) g_source = 0;  // LAN: those games are under LAN PARTY now
    // Up to 0.2.2 there was one sort and one set of filters for all games: dropped, they do not fit the games.
    for (const wchar_t* k : {L"sort", L"desc", L"mode", L"modded", L"notfull", L"notempty", L"nopw", L"search"})
        util::IniDeleteKey(L"twofly.ini", L"join", k);
}

// All rows for the current filters, in drawing order.
void BuildView() {
    const auto& ps = games::Profiles();
    std::vector<Row> all = g_lobbies;
    all.insert(all.end(), g_servers.begin(), g_servers.end());
    for (auto& r : all) r.fav = IsFav(r.key);
    if (g_source == 4)
        for (const auto& f : g_favs) {
            bool seen = !ShowsGame(f.game);
            for (const auto& r : all) seen |= r.key == f.key;
            if (seen) continue;
            Row r;
            r.game = f.game;
            r.key = f.key;
            r.address = f.key.rfind("steam:", 0) == 0 ? std::string() : f.key;
            r.name = f.name;
            r.online = false;
            r.fav = true;
            all.push_back(r);
        }
    all.erase(std::remove_if(all.begin(), all.end(), [&ps](const Row& r) {
        if (g_filter >= 0 && r.game != ps[g_filter].id) return true;
        if (r.source == servers::kLan && g_source != 4) return true;  // under LAN PARTY
        if (g_source == 1) return r.source != servers::kSteam;
        if (g_source == 3) return r.source != servers::kInternet;
        return g_source == 4 && !r.fav;
    }), all.end());
    const join::View& v = JoinView();
    const join::State& st = JoinState();
    g_total = (int)all.size();
    g_choices.clear();
    g_unsent = join::Unsent(v, all);
    for (const auto& c : v.columns)  // the menus offer what the game and source choices leave
        if (c.filter == join::kMenu || c.filter == join::kModMenu) g_choices[c.col] = join::Choices(all, c.col);
        else if (c.filter == join::kAtMost) g_choices[c.col] = {"50", "100", "150", "200"};
    g_view.clear();
    for (const auto& r : all)
        if (join::Matches(v, st, r)) g_view.push_back(r);
    join::Sort(st, &g_view);
}

// What a filter button says: "Map: All", "Ping: up to 100", "Mod: Yes".
std::wstring FilterText(const join::Column& c, const std::string& value) {
    if (value.empty()) return L"All";
    return (c.filter == join::kAtMost ? L"up to " : L"") + W(join::Label(c.col, value));
}

int g_perPage = 10;

// The search box (a native EDIT) sits at the right end of the source row.
RECT JoinSearchRect(const RECT& cr) {
    int pad = S(20), y = Top() + S(38);
    return Rc(cr.right - pad - S(220), y + S(2), cr.right - pad, y + S(28));
}

// While the games move: how far it is, on every tab but SETTINGS (which has the whole story).
std::wstring MoveLine() {
    if (g_macMoving) return L"Moving your games: " + std::to_wstring(g_macLoc.percent) + L"%  \x00B7  " + W(g_macLoc.game);
    const location::Progress p = location::Now();
    if (!p.active) return {};
    if (p.elsewhere) return L"Another TwoFly window is moving your games";
    if (p.cancelling) return L"Moving your games: stopping...";
    if (p.waiting) return L"Moving your games: waiting until " + p.title + L" is closed";
    return L"Moving your games: " + std::to_wstring(p.percent) + L"%  \x00B7  " + p.title;
}
std::wstring WithMove(const std::wstring& status) {
    const std::wstring move = MoveLine();
    return move.empty() ? status : status.empty() ? move : move + L"  \x00B7  " + status;
}

void PaintJoin(HDC dc, const RECT& cr) {
    int pad = S(20), y = Top();
    int x = pad;
    BuildView();
    const join::View& view = JoinView();
    const join::State& st = JoinState();
    Text(dc, L"Game", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    int chips = 0;
    for (const auto& p : games::Profiles()) chips += p.lobbyKey && gamesmac::Shows(g_macs, &p);
    // a narrow window keeps room for "N of M" and Clear filters; ten games need more room than nine
    const int wide = cr.right - S(std::max(0, chips - 8) * 90);
    const int chipPad = wide < S(960) ? 10 : wide < S(1060) ? 16 : 26;
    Chip(dc, x, y, L"All", g_filter < 0, kFilter, -1, nullptr, chipPad);
    const auto& ps = games::Profiles();
    for (size_t i = 0; i < ps.size(); ++i)
        if ((ps[i].lobbyKey && gamesmac::Shows(g_macs, &ps[i])) || g_filter == (int)i)  // games that TwoFly cannot list have no chip
            Chip(dc, x, y, W(ShortName(&ps[i])), g_filter == (int)i, kFilter, (int)i, nullptr, chipPad);
    if (join::Active(view, st)) {  // at the right, so the rows below stay where they are
        const std::wstring clear = L"\x2715 Clear filters";
        int w = TextWidth(dc, clear, g_fBody) + S(26), cx = cr.right - pad - w;
        if ((int)g_view.size() < g_total)
            Text(dc, W(util::Thousands(g_view.size()) + " of " + util::Thousands(g_total)),
                 Rc(x, y, cx - S(8), y + S(30)), g_fBody, kAmber, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        Chip(dc, cx, y, clear, false, kClearFilters, 0, g_fBody);
    }
    y += S(38);
    x = pad;
    Text(dc, L"Source", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    const wchar_t* sources[] = {L"ALL", L"STEAM", L"LAN", L"INTERNET", L"FAVORITES"};
    for (int i = 0; i < 5; ++i)
        if (i != 2) Chip(dc, x, y, sources[i], g_source == i, kSource, i);
    RECT sr = JoinSearchRect(cr);
    Text(dc, L"Search", Rc(std::max(x, (int)sr.left - S(44)), y, sr.left - S(6), y + S(30)), g_fSmall, kMuted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    y += S(42);

    // This game's filters; they go on to a next line when the window is narrow.
    Text(dc, L"Filter", Rc(pad, y, pad + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x = pad + S(50);
    auto filterChip = [&](const std::wstring& label, bool on, Action a, int arg, bool enabled) {
        int w = TextWidth(dc, label, g_fBody) + S(26);
        if (x + w > cr.right - pad && x > pad + S(50)) x = pad + S(50), y += S(34);
        if (enabled) {
            Chip(dc, x, y, label, on, a, arg, g_fBody);
        } else {  // nothing in the list has this value: nothing to choose
            Text(dc, label, Rc(x, y, x + w, y + S(30)), g_fBody, kLine, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            x += w + S(6);
        }
    };
    for (const auto& c : view.columns) {
        if (c.filter == join::kNoFilter) continue;
        auto p = st.pick.find(c.col);
        std::string value = p == st.pick.end() ? "" : p->second;
        if (value.empty() && g_unsent.count(c.col)) continue;
        filterChip(std::wstring(c.label) + L": " + FilterText(c, value) + L" \x25BE", !value.empty(), kFilterMenu, c.col,
                   !value.empty() || c.filter == join::kModMenu || !g_choices[c.col].empty());
    }
    for (const auto& t : join::Toggles())
        if ((view.toggles & t.bit) &&
            ((st.toggles & t.bit) || !g_unsent.count(t.bit == join::kNoPassword ? join::kPass : join::kPlayers)))
            filterChip(t.label, (st.toggles & t.bit) != 0, kToggle, t.bit, true);
    y += S(42);

    int listBottom = cr.bottom - S(70);
    const std::string reminder = MacReminder();
    if (!reminder.empty()) {  // macOS: Steam lobbies need Windows Steam; a calm line under the list
        listBottom -= S(22);
        Text(dc, W(reminder), Rc(pad, listBottom + S(4), cr.right - pad, listBottom + S(22)), g_fSmall, kAmber,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    const int rowTop = y + S(8) + S(28);
    g_perPage = std::max(1, (int)(listBottom - rowTop) / S(30));
    const int maxScroll = std::max(0, (int)g_view.size() - g_perPage);
    const bool bar = maxScroll > 0;
    int sbLeft = 0, sbRight = 0;
    if (bar) {
        sbRight = cr.right - pad;
        sbLeft = sbRight - S(12);
    }
    RECT box = Rc(pad, y, bar ? sbLeft - S(8) : cr.right - pad, listBottom);
    Round(dc, box, kPanel, kPanel, 10);
    int L = box.left + S(12), Rr = box.right - S(12);
    int hy = y + S(8);
    auto cols = join::Place(view, (int)((Rr - L) / g_scale), g_unsent);
    for (const auto& p : cols) {
        join::Col c = p.column->col;
        std::wstring label = p.column->title;
        if (c == st.sort) label += st.desc ? L" \x25BC" : L" \x25B2";
        int l = L + S(p.x), r = L + S(p.x + p.w);
        Text(dc, label, Rc(l, hy, r - S(4), hy + S(18)), g_fSmall, c == st.sort ? kText : kAccent,
             DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        AddHit(Rc(l - S(4), y + S(2), r - S(4), hy + S(22)), kSortCol, c);
    }
    Fill(dc, Rc(box.left, hy + S(24), box.right, hy + S(25)), kLine);
    int ry = hy + S(28);
    g_joinScrollMax = maxScroll;
    g_scroll = std::max(0, std::min(g_scroll, maxScroll));
    if (!bar) {
        SetRectEmpty(&g_joinTrack);
        SetRectEmpty(&g_joinThumb);
        g_joinDrag = false;
    } else {
        const int trackTop = ry - S(4), trackBottom = std::max(trackTop + S(20), listBottom - S(6));
        const int trackH = std::max(1, trackBottom - trackTop);
        int thumbH = std::max(S(32), (int)((long long)trackH * g_perPage / std::max(1, (int)g_view.size())));
        thumbH = std::min(thumbH, trackH);
        const int thumbTop = trackTop + (int)((long long)(trackH - thumbH) * g_scroll / std::max(1, maxScroll));
        g_joinTrack = Rc(sbLeft, trackTop, sbRight, trackBottom);
        g_joinThumb = Rc(sbLeft, thumbTop, sbRight, thumbTop + thumbH);
        Round(dc, g_joinTrack, kEdit, kLine, 6);
        Round(dc, g_joinThumb, kAccent, kAccent, 6);
    }
    if (g_view.empty()) {
        std::wstring msg;
        if (g_total > 0)
            msg = L"Nothing matches the filters (0 of " + W(util::Thousands(g_total)) +
                  L"). Click Clear filters to see everything.";
        else if (g_source == 4)
            msg = L"No favorites yet. Select a game and press Favorite, or add one with Address...";
        else if (g_scanning || g_steamSearching)
            msg = L"Searching...";
        else
            msg = L"No servers or lobbies found now. Press Refresh to look again.";
        Text(dc, msg, Rc(L, ry + S(10), Rr, ry + S(40)), g_fBody, kMuted);
    }
    for (int k = g_scroll; k < (int)g_view.size() && ry + S(30) <= listBottom; ++k) {
        const Row& l = g_view[k];
        RECT row = Rc(box.left + S(2), ry, box.right - S(2), ry + S(30));
        bool sel = RowId(l) == g_selId;
        Fill(dc, row, sel ? kSel : ((k % 2) ? kRowAlt : kPanel));
        COLORREF c = !l.online ? kMuted : l.friendName.empty() ? kText : kGreen;
        for (const auto& p : cols) {
            join::Col col = p.column->col;
            std::wstring s = W(join::Value(l, col));
            COLORREF colr = c;
            if (col == join::kName) {
                // the PW column of a game says it; "All" has no such column
                if (l.pw && !view.Find(join::kPass)) s = L"[pw] " + s;
                if (l.fav) s = L"\x2605 " + s;
            }
            if (col == join::kGame || col == join::kVersion || (col == join::kMod && l.modded == "no")) colr = kMuted;
            if (col == join::kSource) colr = l.source == servers::kSteam ? kAccent : kMuted;
            if (col == join::kFriend) colr = kGreen;
            Text(dc, s, Rc(L + S(p.x), ry, L + S(p.x + p.w) - S(8), ry + S(30)), g_fBody, colr,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        AddHit(row, kRow, k);
        ry += S(30);
    }
    int by = cr.bottom - S(56);
    int bx = pad;
    Button(dc, Rc(bx, by, bx + S(120), by + S(40)), L"JOIN", true, kJoinBtn, 0, g_fTab);
    bx += S(128);
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), L"Refresh", false, kRefresh, 0, g_fBody);
    bx += S(118);
    const Row* sel = Selected();
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), sel && sel->fav ? L"\x2605 Favorite" : L"\x2606 Favorite", false,
           kFavBtn, 0, g_fBody, sel != nullptr);
    bx += S(118);
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), L"Address...", false, kAddrBtn, 0, g_fBody);
    bx += S(124);
    const std::wstring foot = WithMove(W(g_status));
    Text(dc,
         foot.empty() ? L"Green = friends, \x2605 = favorite, pw = password. Click a header to sort."
                      : foot,
         Rc(bx, by, cr.right - pad, by + S(40)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

// A filter menu: "All" plus the values in the current list (and the current choice, also when no row has it
// now). Returns the choice, or false.
bool PickFromMenu(const RECT& at, const join::Column& c, const std::string& current, std::string* out) {
    std::vector<std::string> all = {""}, values = g_choices[c.col];
    if (c.filter == join::kModMenu) all.insert(all.end(), {"no", "yes"});
    size_t fixed = all.size();
    all.insert(all.end(), values.begin(), values.end());
    auto same = [&current](const std::string& s) { return _stricmp(s.c_str(), current.c_str()) == 0; };
    if (std::none_of(all.begin(), all.end(), same)) all.push_back(current);
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < all.size(); ++i) {
        std::wstring label = c.filter == join::kModMenu && all[i] == "yes" ? L"Yes (any mod)" : FilterText(c, all[i]);
        UINT column = i && i % 30 == 0 ? MF_MENUBARBREAK : 0;  // CoD4 has a lot of maps
        if (i == fixed && !column) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | column | (same(all[i]) ? MF_CHECKED : 0), 1000 + i, label.c_str());
    }
    POINT p{at.left, at.bottom};
    ClientToScreen(g_wnd, &p);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, g_wnd, nullptr);
    DestroyMenu(m);
    if (cmd < 1000 || cmd >= 1000 + (int)all.size()) return false;
    *out = all[cmd - 1000];
    return true;
}

// ---------------------------------------------------------------- HOST form (native controls on the panel)

struct HostLayout {
    RECT panel;
    int x, labelW, ctrlX, ctrlW, firstRow;
};

HostLayout HostGeometry(const RECT& cr) {
    HostLayout l;
    int pad = S(20);
    l.panel = Rc(pad + S(260), Top() + S(4), cr.right - pad, cr.bottom - S(40));
    l.x = l.panel.left + S(22);
    l.labelW = S(180);
    l.ctrlX = l.x + l.labelW;
    l.ctrlW = std::min(S(340), (int)(l.panel.right - S(22) - l.ctrlX));
    l.firstRow = l.panel.top + S(partyui::InParty() ? 80 : 64);  // in a party there is a line below the title
    return l;
}

const games::HostForm* CurrentForm() {
    if (g_hostPick < 0 || g_hostPick >= (int)g_games.size() || !g_games[g_hostPick].profile) return nullptr;
    if (g_formGame != g_hostPick) {  // not filled yet (FillHostForm sets it): the form as it will be
        g_form = games::HostFormFor(g_games[g_hostPick]);
    }
    return &g_form;
}

struct FieldRow {
    const wchar_t* label;
    HWND h;
    bool on;
    bool combo;
};

std::vector<FieldRow> HostRows() {
    const games::HostForm* f = CurrentForm();
    const bool party = f && HostsForParty();
    const bool rally = party && std::string(g_games[g_hostPick].profile->id) == "deathrally";
    if (party && !rally)  // the rest speaks for itself: a LAN game, with the player's name, for who is in the party
        return {{L"Map", g_hMap, f->map, true}, {L"Game type", g_hType, f->type, true}, {L"Max players", g_hMax, f->max, true}};
    // Network first: hosting from TwoFly is LAN or Steam (never a public internet server).
    std::vector<FieldRow> rows = {
        {L"Network", g_hNet, f != nullptr, true},
        {L"Who can join (Steam)", g_hWho, f != nullptr, true},
        {f ? f->nameLabel : L"", g_hName, f && f->name, false},
        {L"Map", g_hMap, f && !f->partyOnly && f->map, true},
        {L"Game type", g_hType, f && !f->partyOnly && f->type, true},
        {L"Max players", g_hMax, f && !f->partyOnly && f->max, true},
        {L"Password (optional)", g_hPass, f && f->pass, false}};
    if (rally) rows.clear();  // only races, cash, weapons and tracks
    for (int i = 0; i < kExtras; ++i) {
        bool on = f && i < (int)f->extras.size();
        bool combo = on && !f->extras[i].choices.empty();
        rows.push_back({on ? f->extras[i].label : L"", g_hXCombo[i], on && combo, true});
        rows.push_back({on ? f->extras[i].label : L"", g_hXEdit[i], on && !combo, false});
    }
    return rows;
}

// Row distance: tighter when a game has many fields (GTA2), so the notes still fit above the bottom.
int RowPitch() {
    int n = 0;
    for (const auto& r : HostRows()) n += r.on;
    if (!g_rules.empty() && n > 3) {
        RECT cr;
        GetClientRect(g_wnd, &cr);
        const auto l = HostGeometry(cr);
        return std::clamp((int)(l.panel.bottom - l.firstRow - S(88)) / n, S(30), S(40));
    }
    if (n <= 8) return S(40);
    RECT cr;
    GetClientRect(g_wnd, &cr);
    const HostLayout l = HostGeometry(cr);
    return std::max(S(30), std::min(S(34), (int)(l.panel.bottom - S(4) - l.firstRow) / n));  // a low window
}

std::wstring ComboId(HWND h, const std::vector<games::Choice>& list) {
    int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
    return i >= 0 && i < (int)list.size() ? std::wstring(list[i].id) : std::wstring();
}

int ComboIndex(const std::vector<games::Choice>& list, const std::wstring& id) {
    for (size_t i = 0; i < list.size(); ++i)
        if (id == list[i].id) return (int)i;
    return -1;
}

// Network / Who can join: enabled only where the game takes the choice from TwoFly; who only for Steam.
void UpdateNetControls() {
    const games::HostForm* f = CurrentForm();
    if (!f) return;
    bool steam = ComboId(g_hNet, f->nets) == L"steam";
    EnableWindow(g_hNet, f->netEnabled);
    EnableWindow(g_hWho, f->whoEnabled && steam);
}

// The choice as it stands, remembered per game in host.ini (GTA2: shown from GTA2's own setting instead).
void SaveNetChoice() {
    const games::HostForm* f = CurrentForm();
    if (!f) return;
    std::wstring sec = W(g_games[g_hostPick].profile->id);
    util::IniSet(L"host.ini", sec, L"net", ComboId(g_hNet, f->nets));
    util::IniSet(L"host.ini", sec, L"who", ComboId(g_hWho, f->whos));
}

void ComboFill(HWND h, const std::vector<games::Choice>& list, const std::wstring& pick) {
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    int sel = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)list[i].label);
        if (pick == list[i].id) sel = (int)i;
    }
    SendMessageW(h, CB_SETCURSEL, sel, 0);
}

std::wstring GetText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n, L'\0');
    if (n) GetWindowTextW(h, &s[0], n + 1);
    return s;
}

// What the form depends on in the installed version: 0 = no host switches, +1 = switches, +2 = invite-only.
int FormKind(const games::Game& g) { return (games::HostSwitches(g) ? 1 : 0) + (games::InviteOnly(g) ? 2 : 0); }

// The rules page reuses the native extra controls. Neither CoD has other extras.
void RefreshSabotageDelay() {
    if (g_rules.size() < 3 || g_rules[2].key != "scr_sab_playerrespawndelay") return;
    auto& delays = g_rules[2].choices;
    const auto selected = ComboId(g_hXCombo[2], delays);
    delays.front().label = ComboId(g_hXCombo[0], g_rules[0].choices) == L"1" ? L"Default (Off)" : L"Default (7.5 s)";
    ComboFill(g_hXCombo[2], delays, selected);
}

void LoadHostRules() {
    g_editRules = false;
    g_rules.clear();
    g_ruleSection.clear();
    if (g_formGame < 0 || g_formGame != g_hostPick) return;
    const std::string id = g_games[g_formGame].profile->id;
    const auto mode = ComboId(g_hType, g_form.types);
    g_rules = games::HostRules(id, mode);
    g_ruleSection = W(id) + L"." + mode;
    for (size_t i = 0; i < g_rules.size(); ++i) {
        const auto& rule = g_rules[i];
        ComboFill(g_hXCombo[i], rule.choices, util::IniGet(L"host.ini", g_ruleSection, W(rule.key).c_str(), L""));
    }
    RefreshSabotageDelay();
}

void SaveRule(size_t i, bool reset = false) {
    const auto& rule = g_rules[i];
    const auto key = W(rule.key);
    if (reset) {
        SendMessageW(g_hXCombo[i], CB_SETCURSEL, 0, 0);
        util::IniDeleteKey(L"host.ini", g_ruleSection, key.c_str());
    } else {
        util::IniSet(L"host.ini", g_ruleSection, key.c_str(), ComboId(g_hXCombo[i], rule.choices));
    }
    if (i == 0) RefreshSabotageDelay();
    const auto saved = util::IniGet(L"host.ini", g_ruleSection, key.c_str(), L"");
    if (saved != (reset ? L"" : ComboId(g_hXCombo[i], rule.choices))) {
        g_status = "Game rules not saved. You can still host this match.";
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

void FillHostForm() {
    g_formGame = -1;
    const games::HostForm* f = CurrentForm();  // recomputed for the installed version
    g_formGame = g_hostPick;
    if (!f) return;
    g_formFresh = FormKind(g_games[g_hostPick]);
    std::wstring sec = W(g_games[g_hostPick].profile->id);
    auto ini = [&](const wchar_t* k, const wchar_t* def) { return util::IniGet(L"host.ini", sec, k, def); };
    wchar_t user[128] = L"TwoFly";
    DWORD un = 128;
    GetUserNameW(user, &un);
    // GTA2, Death Rally, FIFA 98: the name is the player's name
    bool player = sec == L"fifa98" || sec == L"gta2" || sec == L"deathrally";
    std::wstring defName = player ? std::wstring(user) : std::wstring(user) + L"'s server";
    SendMessageW(g_hName, EM_LIMITTEXT, f->nameMax, 0);
    std::wstring name = ini(L"name", defName.c_str());
    if ((int)name.size() > f->nameMax) name.resize(f->nameMax);
    SetWindowTextW(g_hName, name.c_str());
    SetWindowTextW(g_hPass, L"");
    ComboFill(g_hMap, f->maps, ini(L"map", L""));
    ComboFill(g_hType, f->types, ini(L"type", L""));
    LoadHostRules();
    std::wstring net = ini(L"net", L"lan"), who = ini(L"who", L"all");
    // GTA2: older versions host over what was last chosen in GTA2 itself, so show that; newer ones start from it
    if (sec == L"gta2" && (!g_formFresh || ini(L"net", L"").empty())) {
        int cur = games::Gta2Protocol(g_games[g_hostPick]);
        if (cur >= 0) net = cur == 0 ? L"lan" : L"steam", who = cur == 2 ? L"friends" : L"all";
    }
    if (!f->whoEnabled) who = L"all";
    if (ComboIndex(f->whos, who) < 0 || !f->whos[ComboIndex(f->whos, who)].ok) who = L"all";
    ComboFill(g_hWho, f->whos, who);
    ComboFill(g_hNet, f->nets, net);
    UpdateNetControls();
    std::vector<games::Choice> maxes;
    static std::vector<std::wstring> keep;  // labels must outlive the combo fill
    keep.clear();
    for (int m : f->maxes) keep.push_back(std::to_wstring(m));
    for (const auto& k : keep) maxes.push_back({k.c_str(), k.c_str()});
    ComboFill(g_hMax, maxes, ini(L"max", std::to_wstring(f->defaultMax).c_str()));
    for (int i = 0; i < kExtras && i < (int)f->extras.size(); ++i) {
        const games::Extra& x = f->extras[i];
        std::wstring v = ini(W(x.key).c_str(), x.def);
        if (x.choices.empty()) {
            SendMessageW(g_hXEdit[i], EM_LIMITTEXT, x.maxLen, 0);
            SendMessageW(g_hXEdit[i], EM_SETCUEBANNER, TRUE, (LPARAM)x.cue);
            SetWindowTextW(g_hXEdit[i], v.c_str());
        } else {
            ComboFill(g_hXCombo[i], x.choices, ComboIndex(x.choices, v) >= 0 ? v : std::wstring(x.def));
        }
    }
}

// The rows of SETTINGS. One place for PaintSettings and LayoutControls: the painted text and the controls stay together. A low
// window has less space between the rows.
struct SettingsRows {
    int first, pitch, send, msgTop, msgBottom;
};
SettingsRows SettingsLayout(const RECT& cr) {
    SettingsRows s;
    s.first = Top() + S(4);
    s.msgBottom = cr.bottom - S(76);
    s.pitch = std::max(S(90), std::min(S(112), (s.msgBottom - S(44) - S(80) - s.first) / 3));
    s.send = s.first + 3 * s.pitch;
    s.msgTop = s.send + S(80);
    return s;
}

RECT PartyArea(const RECT& cr) { return Rc(S(20), Top(), cr.right - S(20), cr.bottom - S(38)); }

// Shared geometry for native combos and painted labels. Up to five rows in either column.
void RulesPanel(const HostLayout& l, HDC dc = nullptr) {
    int top = l.panel.top, right = l.panel.right - S(22);
    int half = (right - l.x + S(24)) / 2;
    int pitch = std::min(S(62), (int)(l.panel.bottom - top - S(118)) / 5);
    if (dc) {
        Text(dc, L"Game rules", Rc(l.x, top + S(16), right - S(245), top + S(48)), g_fTitle, kText);
        Button(dc, Rc(right - S(232), top + S(16), right - S(92), top + S(48)), L"Restore defaults", false, kRuleReset, 0, g_fBody);
        Button(dc, Rc(right - S(80), top + S(16), right, top + S(48)), L"Done", true, kHostRules);
        auto mode = GetText(g_hType);
        if (ComboId(g_hType, g_form.types) == L"sd") mode += L"   /   One life per round";
        Text(dc, mode, Rc(l.x, top + S(49), right, top + S(70)), g_fBody, kMuted);
        for (int col : {0, 1}) {
            int x = l.x + col * half;
            Text(dc, col ? L"Match limits" : L"Gameplay", Rc(x, top + S(80), x + half, top + S(102)), g_fTab, kAccent);
        }
    }
    int row[2]{};
    for (size_t i = 0; i < g_rules.size(); ++i) {
        int col = g_rules[i].matchLimit ? 1 : 0;
        int x = l.x + col * half, y = top + S(106) + row[col]++ * pitch;
        if (dc) Text(dc, g_rules[i].label, Rc(x, y, x + half - S(24), y + S(19)), g_fBody, kMuted);
        else SetWindowPos(g_hXCombo[i], nullptr, x, y + S(20), half - S(24), S(300), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void LayoutControls() {
    RECT cr;
    GetClientRect(g_wnd, &cr);
    bool host = g_screen == kHost;
    if (host) {
        std::vector<int> list = HostGameList();
        if (g_hostPick < 0 || std::find(list.begin(), list.end(), g_hostPick) == list.end()) {
            int pick = list.empty() ? -1 : list.front();
            if (pick != g_hostPick) {
                g_hostPick = pick;
                g_formGame = -1;
            }
        }
        if (g_formGame != g_hostPick) FillHostForm();
    }
    HostLayout l = HostGeometry(cr);
    int y = l.firstRow, pitch = RowPitch();
    for (HWND h : {g_hNet, g_hWho, g_hName, g_hPass})  // what HostRows leaves out for the party
        if (HostsForParty()) ShowWindow(h, SW_HIDE);
    for (int i = 0; i < kExtras && HostsForParty(); ++i)
        for (HWND h : {g_hXCombo[i], g_hXEdit[i]}) ShowWindow(h, SW_HIDE);
    for (const auto& r : HostRows()) {
        bool show = host && !g_editRules && r.on;
        if (show) {
            SetWindowPos(r.h, nullptr, l.ctrlX, y, l.ctrlW, r.combo ? S(300) : S(28), SWP_NOZORDER | SWP_NOACTIVATE);
            y += pitch;
        }
        ShowWindow(r.h, show ? SW_SHOWNA : SW_HIDE);
    }
    if (host && g_editRules && g_hostPick >= 0) RulesPanel(l);
    bool set = g_screen == kSettings;
    const int pad = S(20);
    const SettingsRows sr = SettingsLayout(cr);
    SetWindowPos(g_sGame, nullptr, pad + S(70), sr.send + S(22), S(240), S(300), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g_sLogs, nullptr, pad + S(330), sr.send + S(24), S(200), S(24), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g_sMsg, nullptr, pad, sr.msgTop, cr.right - 2 * pad, std::max(S(40), sr.msgBottom - sr.msgTop),
                 SWP_NOZORDER | SWP_NOACTIVATE);
    for (HWND h : {g_sGame, g_sLogs, g_sMsg}) ShowWindow(h, set ? SW_SHOWNA : SW_HIDE);
    RECT js = JoinSearchRect(cr);
    SetWindowPos(g_jSearch, nullptr, js.left, js.top, js.right - js.left, js.bottom - js.top, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_jSearch, g_screen == kJoin ? SW_SHOWNA : SW_HIDE);
    RECT hs = HostSearchRect();
    SetWindowPos(g_hSearch, nullptr, hs.left, hs.top, hs.right - hs.left, hs.bottom - hs.top, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_hSearch, g_screen == kHost ? SW_SHOWNA : SW_HIDE);
    partyui::Layout(PartyArea(cr), g_screen == kPartyTab);
}

void TextLink(HDC dc, int x, int y, const std::wstring& t, Action a);
void PaintHost(HDC dc, const RECT& cr) {
    const bool simple = HostsForParty();
    int pad = S(20), y = Top() + S(4);
    TextLink(dc, pad, y, L"\x2039 Back to LAN PARTY", kHostBack);
    const RECT hs = HostSearchRect();
    Text(dc, L"Search", Rc(pad, hs.top, hs.left - S(8), hs.bottom), g_fSmall, kMuted,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    std::vector<int> list = HostGameList();
    const int listTop = hs.bottom + S(10), listBottom = cr.bottom - S(42);
    const int rowH = S(42), rowPitch = S(48);
    const int visible = std::max(1, (listBottom - listTop + S(6)) / rowPitch);
    const int maxScroll = std::max(0, (int)list.size() - visible);
    g_hostScrollMax = maxScroll;
    g_hostScroll = std::max(0, std::min(g_hostScroll, maxScroll));
    const bool bar = maxScroll > 0;
    const int colRight = pad + S(240);
    int sbLeft = 0, sbRight = 0;
    if (bar) {
        sbRight = colRight;
        sbLeft = sbRight - S(12);
    }
    const int rowRight = bar ? sbLeft - S(8) : colRight;
    if (list.empty()) {
        SetRectEmpty(&g_hostTrack);
        SetRectEmpty(&g_hostThumb);
        g_hostDrag = false;
        Text(dc, g_hostSearch.empty() ? (g_macOn ? L"No games yet." : L"No known games found.") : L"No game matches the search.",
             Rc(pad, listTop, colRight, listTop + S(40)), g_fBody, kMuted);
    } else {
        y = listTop;
        for (int k = g_hostScroll; k < (int)list.size() && y + rowH <= listBottom; ++k) {
            int i = list[k];
            RECT r = Rc(pad, y, rowRight, y + rowH);
            bool on = i == g_hostPick;
            Round(dc, r, on ? kAccent : kPanel, on ? kAccent : kLine, 8);
            Text(dc, g_games[i].name, Rc(r.left + S(12), r.top, r.right - S(8), r.bottom), g_fBody,
                 on ? kDarkText : kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            AddHit(r, kHostPick, i);
            y += rowPitch;
        }
        if (bar) {
            const int trackTop = listTop, trackBottom = listBottom;
            const int trackH = std::max(1, trackBottom - trackTop);
            int thumbH = std::max(S(32), (int)((long long)trackH * visible / std::max(1, (int)list.size())));
            thumbH = std::min(thumbH, trackH);
            const int thumbTop = trackTop + (int)((long long)(trackH - thumbH) * g_hostScroll / std::max(1, maxScroll));
            g_hostTrack = Rc(sbLeft, trackTop, sbRight, trackBottom);
            g_hostThumb = Rc(sbLeft, thumbTop, sbRight, thumbTop + thumbH);
            Round(dc, g_hostTrack, kEdit, kLine, 6);
            Round(dc, g_hostThumb, kAccent, kAccent, 6);
        } else {
            SetRectEmpty(&g_hostTrack);
            SetRectEmpty(&g_hostThumb);
            g_hostDrag = false;
        }
    }
    HostLayout l = HostGeometry(cr);
    Round(dc, l.panel, kPanel, kPanel, 10);
    const std::string reminder = MacReminder();  // macOS only, and only while Steam is not ready
    if (!reminder.empty() && !simple)
        Text(dc, W(reminder), Rc(l.x, l.panel.bottom - S(22), l.panel.right - S(22), l.panel.bottom - S(4)), g_fSmall,
             kAmber, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (g_hostPick < 0) {
        Text(dc, g_hostSearch.empty() ? (g_macOn ? L"No games yet." : L"No known games found.") : L"No game matches the search.",
             Rc(l.x, l.panel.top + S(20), l.panel.right, l.panel.top + S(50)), g_fBody, kMuted);
        return;
    }
    const auto& g = g_games[g_hostPick];
    int r = l.panel.right - S(22);
    if (g_editRules) return RulesPanel(l, dc);
    Text(dc, L"Host " + g.name, Rc(l.x, l.panel.top + S(18), r, l.panel.top + S(50)), g_fTitle, kText);
    int ry = l.firstRow, pitch = RowPitch();
    for (const auto& f : HostRows()) {
        if (!f.on) continue;
        Text(dc, f.label, Rc(l.x, ry, l.ctrlX - S(8), ry + S(28)), g_fBody, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        ry += pitch;
    }
    const games::HostForm* form = CurrentForm();
    std::string id = g.profile->id;
    std::wstring net = form ? ComboId(g_hNet, form->nets) : L"", who = form ? ComboId(g_hWho, form->whos) : L"";
    int by = l.panel.bottom - S(22) - S(54);
    if (!g_rules.empty()) {
        int x = l.x;
        bool four = id == "cod4";
        if (four) {
            bool on = ComboId(g_hXCombo[0], g_rules[0].choices) == L"1";
            Button(dc, Rc(x, ry, x + S(144), ry + S(32)), on ? L"Hardcore: On" : L"Hardcore: Off", on, kHardcore, 0, g_fTab);
            x += S(156);
        }
        Button(dc, Rc(x, ry, x + S(144), ry + S(32)), L"Game rules...", false, kHostRules, 0, g_fTab);
        int camera = four ? 1 : 0;
        std::wstring summary = L"Killcam: " + GetText(g_hXCombo[camera]) + L"    /    ";
        if (ComboId(g_hType, form->types) == L"sd") summary += L"One life per round";
        else summary += std::wstring(g_rules[camera + 1].label) + L": " + GetText(g_hXCombo[camera + 1]);
        Text(dc, summary, Rc(l.x, ry + S(36), r, ry + S(56)), g_fBody, kText);
        ry += S(62);
    }
    // Notes stay left of the HOST button; each is measured so they never overlap.
    int nr = r - S(220);
    auto note = [&](const std::wstring& t, COLORREF c) {
        if (t.empty()) return;
        RECT m = Rc(l.x, 0, nr, 0);
        SelectObject(dc, g_fSmall);
        DrawTextW(dc, t.c_str(), -1, &m, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        if (ry + (m.bottom - m.top) > l.panel.bottom - S(4)) return;  // no room in a low window: the fields come first
        Text(dc, t, Rc(l.x, ry, nr, ry + (m.bottom - m.top) + S(2)), g_fSmall, c, DT_LEFT | DT_WORDBREAK);
        ry += (m.bottom - m.top) + S(8);
    };
    // Many fields in a low window: then the button is next to the title.
    const RECT go = ry > by ? Rc(r - S(110), l.panel.top + S(16), r, l.panel.top + S(50)) : Rc(r - S(200), by, r, by + S(54));
    Button(dc, go, L"HOST", true, kHostGo, g_hostPick, ry > by ? g_fTab : g_fBig);
    ry += S(2);
    if (partyui::InParty()) {
        const int py = l.panel.top + S(50);
        const bool can = PartyCanHost(g), old = !can && PartyCanHost(id);
        const std::wstring t = simple ? L"Everybody in the party can join." : can ? L"Not in the party." : old ? L"Update this game to host it in the party." : L"Not through the party yet: choose LAN or Steam.";
        Text(dc, t, Rc(l.x, py, r, py + S(20)), g_fSmall, can ? kMuted : kAmber);
        if (can) TextLink(dc, l.x + TextWidth(dc, t, g_fSmall) + S(10), py - S(4), simple ? L"Host it without the party" : L"Host it in the party", kHostOwn);
    }
    if (simple) {
        if (partykeys::Takes(id)) TextLink(dc, l.x, l.panel.bottom - S(34), L"CD keys for your guests", kPartyKeys);
        return;
    }
    note(games::HostNetNote(g, net, who), kText);
    note(form ? form->note : L"", kMuted);
    note(id == "swat4" ? L"You play too. While Steam runs, others see your game in TwoFly under ONLINE; everyone else on "
                         L"your network finds it in SWAT 4's own Join Game list. TwoFly stays open while you play."
         : id == "flatout2" ? (net == L"lan" ? L"You play too. Players on your network find your game in FlatOut 2's own LAN list. "
                                               L"TwoFly stays open while you play."
                                             : L"You play too. As soon as your game is open, others see it in TwoFly under ONLINE, "
                                               L"and in FlatOut 2's own LAN list. TwoFly stays open while you play.")
         : !g.profile->lobbyKey ? L"You play too. Others find your game in the game itself. TwoFly stays open while you play."
         : !form || !form->netEnabled ? L"You play too. As soon as your game is open, others see it in TwoFly. "
                                       L"TwoFly stays open while you play."
         : net == L"lan" && (id != "cod4" || games::HostSwitches(g)) ? L"You play too. Players on your network see your game in TwoFly under LAN PARTY. "
                         L"TwoFly stays open while you play."
                       : id == "fifa98" && who == L"invite"  // a private lobby is in no list and has no "Join game"
                           ? L"You play too. Your game is not in any list: invite your friends with Invite Friend "
                             L"in the lobby. TwoFly stays open while you play."
                       : L"You play too. As soon as your game is open, your friends see it in TwoFly under ONLINE, "
                         L"and in Steam under \"Join game\". TwoFly stays open while you play.",
         kMuted);
}

void Go(Screen s);
void PartyHosting(int index, unsigned run);
void HostGo(int index) {
    if (index < 0 || index >= (int)g_games.size() || !games::CanPlayOnline(g_games[index])) return;
    const auto& p = *g_games[index].profile;
    if (index != g_hostPick || g_formGame != g_hostPick) return;  // the form shows another game
    const games::HostForm& f = g_form;
    const bool forParty = HostsForParty();
    games::HostValues v;
    auto pick = [](HWND h, const std::vector<games::Choice>& list) {
        int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
        return i >= 0 && i < (int)list.size() ? std::wstring(list[i].id) : std::wstring();
    };
    std::wstring sec = W(p.id);
    if (f.name) v["name"] = GetText(g_hName);
    const bool fields = !f.partyOnly || forParty;
    if (fields && f.map) v["map"] = pick(g_hMap, f.maps);
    if (fields && f.type) v["type"] = pick(g_hType, f.types);
    if (fields && f.max) {
        int i = (int)SendMessageW(g_hMax, CB_GETCURSEL, 0, 0);
        if (i >= 0 && i < (int)f.maxes.size()) v["max"] = std::to_wstring(f.maxes[i]);
    }
    if (f.pass) v["pass"] = GetText(g_hPass);
    v["net"] = pick(g_hNet, f.nets);
    v["who"] = pick(g_hWho, f.whos);
    if (v["net"] != L"steam" || !f.whoEnabled) v["who"] = L"all";
    for (int i = 0; i < kExtras && i < (int)f.extras.size(); ++i) {
        const games::Extra& x = f.extras[i];
        v[x.key] = x.choices.empty() ? GetText(g_hXEdit[i]) : pick(g_hXCombo[i], x.choices);
        util::IniSet(L"host.ini", sec, W(x.key).c_str(), v[x.key]);
    }
    if (!g_rules.empty() && g_ruleSection == sec + L"." + v["type"])
        for (size_t i = 0; i < g_rules.size(); ++i) v[g_rules[i].key] = pick(g_hXCombo[i], g_rules[i].choices);
    if (forParty) {  // the LAN way, for everybody; what the whole form remembers stays as it is
        v["net"] = L"lan", v["who"] = L"all", v["for"] = L"party", v["name"] = partyui::Plain(partyui::Use().name(), 24);
        if (std::string(g_games[index].profile->id) != "deathrally") v["name"] += L"'s game";
        v.erase("pass");
    }
    for (const char* k : {"name", "map", "type", "max"})  // never the password
        if (v.count(k) && !(forParty && k == std::string("name"))) util::IniSet(L"host.ini", sec, W(k).c_str(), v[k]);
    util::IniSet(L"host.ini", sec, L"net", pick(g_hNet, f.nets));
    util::IniSet(L"host.ini", sec, L"who", pick(g_hWho, f.whos));
    std::wstring args;
    games::Env env;
    games::HostCommand(g_games[index], v, &args, &env);
    if ((sec == L"cod4" || sec == L"cod2") && args.empty()) {
        g_status = "Check server name and password: no leading --, extra spaces at either end or + ; \\ \" in passwords.";
        return;
    }
    if (forParty && std::string(g_games[index].profile->id) == "deathrally") {
        env.emplace_back(L"DR_LAN_LOOPBACK", L"1");
        env.emplace_back(L"DR_LAN_PORT", L"20480");
    }
    if (!StartGame(index, args, env, "Hosting") || !forParty) return;
    PartyHosting(index, g_lastRun);
    Go(kPartyTab);
}

// ---------------------------------------------------------------- SETTINGS

// TwoFly's own releases, for What's new on SETTINGS. Asked when that tab opens, as one of GitHub's requests per hour.
constexpr char kOwnRepo[] = "twofly";
bool OwnUpdateReady() { return !g_latest.empty() && games::CompareVersions(g_latest, TWOFLY_VERSION) > 0; }

void AskOwnNotes() {
    HWND wnd = g_wnd;
    std::thread([wnd] {
        releases::Query query = releases::Automatic();
        releases::Ask(kOwnRepo, &query);
        InvalidateRect(wnd, nullptr, FALSE);
    }).detach();
}

// ---------------------------------------------------------------- MAC tab (macOS only)

COLORREF MacStatusColor(const std::string& s) {
    if (s == "installed" || s == "ready" || s == "included") return kGreen;
    if (s == "missing" || s == "remove_pending") return kAmber;
    if (s == "error") return kRed;
    if (s == "working") return kAccent;
    return kMuted;  // not_needed and anything new
}

void PaintMac(HDC dc, const RECT& cr) {
    const int pad = S(20), r = cr.right - pad;
    int y = Top() + S(4);
    Text(dc, L"THIS MAC", Rc(pad, y, pad + S(90), y + S(18)), g_fSmall, kAccent);
    Text(dc, L"What TwoFly needs to run Windows games here. UNDO only removes what TwoFly installed itself.",
         Rc(pad + S(96), y, r, y + S(18)), g_fSmall, kMuted);
    y += S(26);
    const bool alive = g_mac.alive, actions = alive && !g_macBusy;
    if (!alive) {
        Text(dc, L"The macOS helper is not running. Restart TwoFly.", Rc(pad, y, r, y + S(22)), g_fBody, kAmber,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        y += S(26);
    }
    if (!g_mac.ok) {
        Round(dc, Rc(pad, y, r, y + S(70)), kPanel, kPanel, 10);
        Text(dc, L"No status from the macOS helper", Rc(pad + S(16), y + S(10), r - S(16), y + S(34)), g_fCard, kText);
        Text(dc, W(g_mac.error.empty() ? "status.txt is missing" : g_mac.error),
             Rc(pad + S(16), y + S(38), r - S(16), y + S(60)), g_fBody, kMuted);
    }
    const int w = r - pad, textW = w * 38 / 100, statW = w * 24 / 100;
    for (size_t i = 0; i < g_mac.items.size(); ++i) {
        const mac::Item& it = g_mac.items[i];
        RECT row = Rc(pad, y, r, y + S(80));
        Round(dc, row, kPanel, kPanel, 10);
        const int x1 = pad + S(16), x2 = pad + textW + S(8), x3 = x2 + statW + S(8);
        Text(dc, W(it.title), Rc(x1, y + S(8), x2 - S(8), y + S(32)), g_fCard, kText);
        Text(dc, W(it.detail), Rc(x1, y + S(34), x2 - S(8), y + S(76)), g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
        const bool working = it.id == g_macWorkItem && g_macBusy;
        std::wstring st = working ? L"Working..." : W(it.statusText);
        Text(dc, st, Rc(x2, y + S(8), x3 - S(8), y + S(32)), g_fBody,
             working ? kAccent : MacStatusColor(it.status), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (working && !g_macProgress.empty())
            Text(dc, W(g_macProgress), Rc(x2, y + S(34), x3 - S(8), y + S(76)), g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
        int bx = x3;
        auto button = [&](const std::string& label, bool filled, Action a) {
            const std::wstring l = W(label);
            const int bw = std::max(S(96), TextWidth(dc, l, g_fButton) + S(28));
            Button(dc, Rc(bx, y + S(23), bx + bw, y + S(57)), l, filled && actions, a, (int)i, g_fButton, actions);
            bx += bw + S(8);
        };
        if (it.canInstall) button(it.installLabel, true, kMacInstall);
        if (it.canUndo) button(it.undoLabel, false, kMacUndo);
        if (!(it.canInstall && it.canUndo) && !it.reason.empty() && r - S(14) > bx + S(40)) {
            const std::wstring why = W(it.reason);
            RECT m = Rc(bx, 0, r - S(14), 0);  // centred on the row: measure it first
            SelectObject(dc, g_fSmall);
            DrawTextW(dc, why.c_str(), -1, &m, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
            const int top = y + std::max(S(4), (S(80) - (int)(m.bottom - m.top)) / 2);
            Text(dc, why, Rc(bx, top, r - S(14), y + S(78)), g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
        }
        y += S(86);
    }
    // below: REFRESH and what happened, then what these buttons never touch
    const int by = cr.bottom - S(88);
    Button(dc, Rc(pad, by, pad + S(120), by + S(34)), L"REFRESH", false, kMacRefresh, 0, g_fButton, true);
    std::string line = g_macMsg;
    if (line.empty() && g_macBusy) line = g_macProgress.empty() ? "Working..." : g_macProgress;
    Text(dc, W(line), Rc(pad + S(132), by, r, by + S(34)), g_fBody, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Text(dc, L"Your settings in ~/Documents/My Games/TwoFly and your games are never touched by these buttons.",
         Rc(pad, cr.bottom - S(46), r, cr.bottom - S(26)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

// The Games location: where it is, CHANGE, and what is going on. x..r: the cell.
struct LocationLook {
    std::wstring path, message, rest;  // rest: a link for the games that are still somewhere else
    bool bad = false, moving = false, canCancel = false, canChange = true;
    int percent = 0;
};
LocationLook LocationNow() {
    LocationLook l;
    l.message = W(g_locMsg);
    l.bad = g_locBad;
    if (location::MacOn()) {
        const location::Mac& m = g_macLoc;
        l.path = W(m.path);
        l.moving = m.state == "moving", l.canCancel = m.canCancel;
        l.percent = m.percent;
        l.canChange = m.ok && m.alive && !g_macMoving && (m.state == "ready" || m.state == "gone");
        if (!m.ok || !m.alive) l.message = L"The Mac side of TwoFly does not answer. Open TwoFly again.", l.bad = true;
        else if (l.moving) l.path = W(m.to), l.message = W(m.game) + (m.count ? L"  (" + std::to_wstring(m.number) + L" of " + std::to_wstring(m.count) + L")" : L"");
        else if (m.state == "picking") l.message = L"Pick a folder in the window of macOS.", l.bad = false;
        else if (m.state == "gone" && l.message.empty()) l.message = L"This folder is not there now. Is its disk connected?", l.bad = true;
        else if (!m.error.empty()) l.message = W(m.error), l.bad = true;
        else if (l.message.empty()) l.message = W(m.note);
        return l;
    }
    const location::Progress p = location::Now();
    l.path = location::Folder();
    if (p.active) {
        l.moving = true;
        l.canCancel = !p.cancelling && !p.elsewhere;
        l.percent = p.percent;
        l.message = p.elsewhere    ? L"Another TwoFly window is moving your games."
                    : p.cancelling ? L"Stopping..."
                    : p.waiting    ? L"Waiting until " + p.title + L" is closed."
                    : p.count      ? p.title + L"  (" + std::to_wstring(p.number) + L" of " + std::to_wstring(p.count) + L")" +
                                         (p.online ? L", from OneDrive first: this takes longer" : L"")
                                   : L"Getting ready...";
        return l;
    }
    if (g_locGone) return l.message = L"This folder is not there now. Is its disk connected?", l.bad = true, l;
    const auto all = location::Folders();
    int rest = 0;
    std::wstring where;
    for (const auto& g : g_games)
        for (size_t i = 1; i < all.size(); ++i)
            if (Key(g.exe).compare(0, all[i].size() + 1, Key(all[i]) + L"\\") == 0) ++rest, where = all[i];
    if (rest) {
        l.rest = L"Move them here";
        if (l.message.empty()) l.message = std::to_wstring(rest) + (rest == 1 ? L" game is still in " : L" games are still in ") + where, l.bad = true;
    }
    return l;
}

void TextLink(HDC dc, int x, int y, const std::wstring& t, Action a) {
    const int w = TextWidth(dc, t, g_fSmallU);
    Text(dc, t, Rc(x, y, x + w + S(2), y + S(24)), g_fSmallU, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    AddHit(Rc(x - S(4), y, x + w + S(4), y + S(24)), a);
}

void PaintLocation(HDC dc, int x, int y, int r) {
    const LocationLook l = LocationNow();
    Text(dc, L"GAMES LOCATION", Rc(x, y, r, y + S(18)), g_fSmall, kAccent);
    const std::wstring open = L"Open folder";
    const int links = l.moving ? 0 : S(16) + TextWidth(dc, open, g_fSmallU) + (l.rest.empty() ? 0 : S(16) + TextWidth(dc, l.rest, g_fSmallU));
    const std::wstring path = (l.moving ? L"Moving to " : L"") + l.path;
    const int w = std::min(TextWidth(dc, path, g_fBody) + S(2), r - x - links);
    Text(dc, path, Rc(x, y + S(20), x + w, y + S(44)), g_fBody, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
    if (!l.moving) {
        if (!path.empty()) TextLink(dc, x + w + S(16), y + S(20), open, kLocOpen);
        if (!l.rest.empty()) TextLink(dc, x + w + S(32) + TextWidth(dc, open, g_fSmallU), y + S(20), l.rest, kLocRest);
    }
    const RECT b = Rc(x, y + S(52), x + S(130), y + S(88));
    if (l.moving) Button(dc, b, L"CANCEL", false, kLocCancel, 0, g_fButton, l.canCancel);
    else Button(dc, b, L"CHANGE...", false, kLocPick, 0, g_fButton, l.canChange);
    const int tx = b.right + S(14);
    if (l.moving) {
        const std::wstring pct = std::to_wstring(l.percent) + L"%";
        const int pw = TextWidth(dc, L"100%", g_fSmall);
        Text(dc, l.message, Rc(tx, y + S(52), r - pw - S(8), y + S(72)), g_fSmall, kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        Text(dc, pct, Rc(r - pw - S(4), y + S(52), r, y + S(72)), g_fSmall, kText, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        ProgressBar(dc, Rc(tx, y + S(78), r, y + S(82)), l.percent);
    } else if (!l.message.empty()) {
        RECT m = Rc(tx, 0, r, 0);  // one line in the middle of the button, or two
        SelectObject(dc, g_fSmall);
        DrawTextW(dc, l.message.c_str(), -1, &m, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
        const int high = std::min((int)(m.bottom - m.top), S(36));
        const int top = y + S(52) + (S(36) - high) / 2;
        Text(dc, l.message, Rc(tx, top, r, top + high), g_fSmall, l.bad ? kAmber : kMuted, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL);
    }
}

void PaintSettings(HDC dc, const RECT& cr) {
    const SettingsRows rows = SettingsLayout(cr);
    int pad = S(20), y = rows.first, r = cr.right - pad;
    // TwoFly update
    Text(dc, L"TWOFLY UPDATE", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    std::wstring line = L"This version: v" + W(TWOFLY_VERSION) + L"   ·   Newest release: ";
    if (g_checking || g_startupUpdate) line += L"checking...";
    else line += g_latest.empty() ? L"unknown" : L"v" + W(g_latest);
    Text(dc, line, Rc(pad, y + S(22), r, y + S(46)), g_fBody, kText);
    Button(dc, Rc(pad, y + S(52), pad + S(150), y + S(88)), L"Check now", false, kCheckUpdate, 0, g_fBody,
           !g_checking && !g_updating);
    Button(dc, Rc(pad + S(158), y + S(52), pad + S(308), y + S(88)), g_updating ? L"UPDATING..." : L"UPDATE", true,
           kDoUpdate, 0, g_fButton, OwnUpdateReady() && !g_updating);
    Button(dc, Rc(pad + S(316), y + S(52), pad + S(436), y + S(88)), L"What's new", false, kOwnNotes, 0, g_fBody,
           !releases::Known(kOwnRepo).list.empty());
    Text(dc, W(g_updateMsg), Rc(pad + S(452), y + S(52), r, y + S(88)), g_fSmall, kMuted,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    // Two cells per row: the games location, or on a Mac without it the logs; and the private link when there is one
    y += rows.pitch;
    const int lx = std::max(pad + S(440), (int)cr.right / 2);
    // Not under Wine without the Mac side (an old Mac app does not set TWOFLY_MAC): the location is not used there.
    const bool link = download::HasLink(), place = g_macOn ? location::MacOn() : !cloud::IsWine();
    if (place) PaintLocation(dc, pad, y, link ? lx - S(20) : r);
    if (link) {
        const auto st = download::List();
        const bool broken = st == download::ListState::Refused || st == download::ListState::Bad;
        Text(dc, L"PRIVATE DOWNLOAD LINK", Rc(lx, y, r, y + S(18)), g_fSmall, kAccent);
        Text(dc, broken ? L"The saved link does not work any more." : L"A link is saved on this PC.", Rc(lx, y + S(22), r, y + S(46)),
             g_fBody, broken ? kAmber : kText);
        Button(dc, Rc(lx, y + S(52), lx + S(130), y + S(88)), L"Replace...", false, kLinkEdit, 0, g_fBody);
        Button(dc, Rc(lx + S(138), y + S(52), lx + S(268), y + S(88)), L"Remove", false, kLinkRemove, 0, g_fBody);
    }
    if (place) y += rows.pitch;
    // Logs
    Text(dc, L"LOGS", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    Text(dc, L"Log folder: " + util::LogDir(), Rc(pad, y + S(22), place || link ? lx - S(20) : r, y + S(46)), g_fBody, kText,
         DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);
    Button(dc, Rc(pad, y + S(52), pad + S(130), y + S(88)), L"Change...", false, kLogPick, 0, g_fBody);
    Button(dc, Rc(pad + S(138), y + S(52), pad + S(268), y + S(88)), L"Default", false, kLogDefault, 0, g_fBody);
    Button(dc, Rc(pad + S(276), y + S(52), pad + S(406), y + S(88)), L"Open logs", false, kLogOpen, 0, g_fBody);
    // In-game FPS counter
    const int fx = place ? lx : pad;
    if (!place) y += rows.pitch;
    Text(dc, L"IN-GAME FPS", Rc(fx, y, r, y + S(18)), g_fSmall, kAccent);
    Text(dc, L"A small counter at the top of the screen while you play a game that TwoFly started.", Rc(fx, y + S(22), r, y + S(46)),
         g_fSmall, kMuted, DT_LEFT | DT_SINGLELINE);
    Button(dc, Rc(fx, y + S(52), fx + S(190), y + S(88)), g_showFps ? L"In-game FPS: ON" : L"In-game FPS: OFF", g_showFps, kFpsToggle, 0, g_fBody);
    y = rows.send;
    // Send debug logs (controls: game choice, checkbox, message)
    Text(dc, L"SEND DEBUG LOGS", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    Text(dc, L"About", Rc(pad, y + S(26), pad + S(66), y + S(54)), g_fBody, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Text(dc, L"Message to the makers (max 1,800 characters): what went wrong, what were you doing?",
         Rc(pad, y + S(60), r, y + S(82)), g_fSmall, kMuted);
    int by = cr.bottom - S(64);
    Button(dc, Rc(pad, by, pad + S(170), by + S(40)), g_sending ? L"SENDING..." : L"SEND", true, kSend, 0,
           g_fButton, !g_sending);
    Text(dc, W(g_sendMsg.empty() ? "You first see exactly what will be sent." : g_sendMsg),
         Rc(pad + S(186), by, r, by + S(40)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void StartCheck() {
    if (g_checking) return;
    g_checking = true;
    HWND wnd = g_wnd;
    std::thread([wnd] {
        std::string latest;
        bool ok = update::Check(&latest);
        auto* s = new std::string(latest);
        if (!PostMessageW(wnd, WM_CHECKED, ok, (LPARAM)s)) delete s;
    }).detach();
}

const wchar_t* TabName(Screen s) {
    switch (s) {
        case kJoin: return L"online";
        case kPartyTab: return L"party";
        case kHost: return L"host";
        case kSettings: return L"settings";
        case kMac: return L"mac";
        default: return L"games";
    }
}

void StartUpdate(bool userClick) {
    if (g_updating) return;
    g_updating = true;
    if (!userClick) g_startupUpdate = true;
    g_updateMsg = userClick ? "updating..." : "";
    HWND wnd = g_wnd;
    std::thread([wnd, userClick] {
        std::string msg;
        auto mayRestart = [] {
            if (g_gameRunning || location::Active() || g_macMoving) return false;
            // come back on the same tab
            SetEnvironmentVariableW(L"TWOFLY_TAB", g_screen == kSplash ? nullptr : TabName(g_screen));
            return true;
        };
        update::Result r = update::Run(TWOFLY_VERSION, mayRestart, &msg, userClick);
        auto* s = new std::string(msg);
        if (!PostMessageW(wnd, WM_UPDATED, (WPARAM)r, (LPARAM)s)) delete s;
    }).detach();
}

std::vector<std::wstring> GameLogFolders(int gameIndex) {
    std::vector<std::wstring> dirs = {util::LogDir()};  // TwoFly's own log always helps
    // On a Mac the launcher's own log (Wine, Rosetta, the dmg) is part of the picture too; the Mac launcher passes
    // its folder as a Z:\ path.
    const std::wstring macLogs = Env(L"TWOFLY_MAC_LOGS");
    if (!macLogs.empty()) dirs.push_back(macLogs);
    if (gameIndex >= 0 && g_games[gameIndex].plain != games::Plain::No) dirs.push_back(g_games[gameIndex].root);
    if (gameIndex < 0 || !g_games[gameIndex].profile || !g_games[gameIndex].profile->logDirs) return dirs;
    for (const auto& part : Split(util::N(g_games[gameIndex].profile->logDirs), ';')) {
        if (part.empty()) continue;
        if (part == "@") {
            const auto& exe = g_games[gameIndex].exe;
            dirs.push_back(exe.substr(0, exe.find_last_of(L'\\')));
        } else {
            dirs.push_back(games::MyGames() + L"\\" + W(part));
        }
    }
    return dirs;
}

void SendFeedback() {
    if (g_sending) return;
    int choice = (int)SendMessageW(g_sGame, CB_GETCURSEL, 0, 0);
    int gameIndex = choice >= 0 && choice < (int)g_sGameIndex.size() ? g_sGameIndex[choice] : -1;
    std::wstring msg = GetText(g_sMsg);
    bool withLogs = SendMessageW(g_sLogs, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::vector<feedback::LogFile> files;
    if (withLogs) files = feedback::CollectLogs(GameLogFolders(gameIndex));
    if (msg.empty() && files.empty()) {
        g_sendMsg = "Write a message or include logs";
        return;
    }
    std::wstring gameLine = L"TwoFly itself";
    std::string gameText = "TwoFly";
    if (gameIndex >= 0) {
        const auto& g = g_games[gameIndex];
        gameLine = g.name + (g.localVersion.empty() ? L"" : L" v" + W(g.localVersion));
        gameText = util::N(gameLine);
    }
    std::wstring c = L"This goes to the TwoFly channel on Discord (the makers read it):\n\n";
    c += L"Message: " + (msg.empty() ? std::wstring(L"(empty)") : msg.substr(0, 300) + (msg.size() > 300 ? L"..." : L"")) + L"\n";
    c += L"TwoFly version: v" + W(TWOFLY_VERSION) + L"\n";
    c += L"About: " + gameLine + L"\n";
    if (files.empty()) {
        c += L"Log files: none\n";
    } else {
        c += L"Log files (the last 1 MB of each, as logs.zip):\n";
        for (const auto& f : files)
            c += L"   " + f.path + L"  (" + W(util::Thousands((f.size + 1023) / 1024)) + L" KB)\n";
        c += L"\nNote: logs can contain your Windows name, your Steam name and IP addresses.\n";
    }
    c += L"\nSend this?";
    if (!AskYesNo(c, L"TwoFly: send debug logs", MB_ICONINFORMATION)) {
        g_sendMsg = "Not sent";
        return;
    }
    g_sending = true;
    g_sendMsg = "";
    std::string text = "**TwoFly v" + std::string(TWOFLY_VERSION) + "** · " + gameText + "\n" + util::N(msg);
    HWND wnd = g_wnd;
    std::thread([wnd, text, files] {
        std::wstring zip;
        std::string err;
        bool ok = true;
        if (!files.empty()) {
            zip = util::DataDir() + L"\\cache\\feedback-logs.zip";
            if (!feedback::Zip(files, zip)) {
                ok = false;
                err = "packing the logs failed";
            }
        }
        if (ok) ok = feedback::Send(text, zip, &err);
        if (!zip.empty()) DeleteFileW(zip.c_str());
        auto* s = new std::string(err);
        if (!PostMessageW(wnd, WM_FEEDBACK, ok, (LPARAM)s)) delete s;
    }).detach();
}

void PickLogFolder() {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Choose a folder for the TwoFly logs");
    if (SUCCEEDED(d->Show(g_wnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                util::SetLogDir(path);
                util::Log("log folder: " + util::N(path));
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    d->Release();
}

// ---------------------------------------------------------------- small modal dialog (address / password)

struct DlgState {
    int mode = 0;  // 0 address (game + ip:port; Join / Favorite), 1 password
    bool safe = false;  // Enter is Cancel, also when no button has the focus (after Alt+Tab)
    bool done = false;
    int button = IDCANCEL;
    HWND combo = nullptr, edit = nullptr;
    std::vector<std::string> gameIds;
    std::string game;
    std::wstring text;
};
DlgState* g_dlg;

LRESULT CALLBACK DlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == IDOK || id == IDCANCEL || id == 3 || ((id == 20 || id == 21) && HIWORD(wp) == BN_CLICKED)) {  // 20, 21: KeysDialog
                g_dlg->button = id;
                if (g_dlg->edit) g_dlg->text = GetText(g_dlg->edit);
                if (g_dlg->combo) {
                    int i = (int)SendMessageW(g_dlg->combo, CB_GETCURSEL, 0, 0);
                    if (i >= 0 && i < (int)g_dlg->gameIds.size()) g_dlg->game = g_dlg->gameIds[i];
                }
                g_dlg->done = true;
            }
            return 0;
        }
        case WM_CLOSE:
            g_dlg->button = IDCANCEL;
            g_dlg->done = true;
            return 0;
        case DM_GETDEFID:
            if (g_dlg && g_dlg->safe) return MAKELRESULT(IDCANCEL, DC_HASDEFID);
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void RegisterDlg() {
    static bool registered = [] {
        WNDCLASSEXW wc{sizeof wc};
        wc.lpfnWndProc = DlgProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"TwoFlyDlg";
        return RegisterClassExW(&wc) != 0;
    }();
    (void)registered;
}

bool AskText(int mode, const std::wstring& title, const std::wstring& label, std::string* game, std::wstring* text,
             int* button) {
    RegisterDlg();
    DlgState st;
    st.mode = mode;
    g_dlg = &st;
    RECT wr;
    GetWindowRect(g_wnd, &wr);
    int w = S(440), hgt = mode == 0 ? S(230) : S(170);
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TwoFlyDlg", title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (wr.left + wr.right - w) / 2, (wr.top + wr.bottom - hgt) / 2, w, hgt, g_wnd, nullptr,
                             g_inst, nullptr);
    auto make = [&](const wchar_t* cls, const wchar_t* t, DWORD style, int x, int y, int cw, int ch, int id) {
        HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, cw, ch, d, (HMENU)(INT_PTR)id, g_inst,
                                 nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_fBody, TRUE);
        return c;
    };
    int y = S(14), x = S(16), cw = w - S(48);
    if (mode == 0) {
        make(L"STATIC", L"Game", 0, x, y, cw, S(20), -1);
        y += S(22);
        st.combo = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, x, y, cw, S(200), 10);
        for (const auto& p : games::Profiles()) {
            std::string id = p.id;
            if ((id != "cod4" && id != "cod2" && id != "gta2") || !gamesmac::Shows(g_macs, &p)) continue;
            st.gameIds.push_back(id);
            SendMessageW(st.combo, CB_ADDSTRING, 0, (LPARAM)p.name);
        }
        int pre = 0;
        for (size_t i = 0; i < st.gameIds.size(); ++i)
            if (g_filter >= 0 && st.gameIds[i] == games::Profiles()[g_filter].id) pre = (int)i;
        SendMessageW(st.combo, CB_SETCURSEL, pre, 0);
        y += S(36);
    }
    make(L"STATIC", label.c_str(), 0, x, y, cw, S(20), -1);
    y += S(22);
    st.edit = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | (mode == 1 ? ES_PASSWORD : 0), x, y, cw,
                   S(26), 11);
    y += S(40);
    int bw = S(110);
    if (mode == 0) {
        make(L"BUTTON", L"Join", BS_DEFPUSHBUTTON | WS_TABSTOP, x, y, bw, S(30), IDOK);
        make(L"BUTTON", L"Favorite", WS_TABSTOP, x + bw + S(8), y, bw, S(30), 3);
    } else {
        make(L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, x, y, bw, S(30), IDOK);
    }
    make(L"BUTTON", L"Cancel", WS_TABSTOP, x + cw - bw, y, bw, S(30), IDCANCEL);
    ShowWindow(d, SW_SHOW);
    SetFocus(st.edit);
    EnableWindow(g_wnd, FALSE);
    MSG m;
    while (!st.done && GetMessageW(&m, nullptr, 0, 0)) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_RETURN) {
            SendMessageW(d, WM_COMMAND, IDOK, 0);
            continue;
        }
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) {
            SendMessageW(d, WM_COMMAND, IDCANCEL, 0);
            continue;
        }
        if (!IsDialogMessageW(d, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    EnableWindow(g_wnd, TRUE);
    DestroyWindow(d);
    SetForegroundWindow(g_wnd);
    g_dlg = nullptr;
    *button = st.button;
    *text = st.text;
    *game = st.game;
    return st.button != IDCANCEL;
}

// The link of a private download: one field to paste it in. It is tried first (on a thread) and saved only when it works.
// Closes when it did. TWOFLY_TEST_LINKDIALOG=<link> pastes that and presses Add, "open" only opens it.
HWND g_readDlg;  // the open ReadDialog or LinkDialog, for screenshots

struct LinkTry {
    download::Link link;
    std::vector<download::Spec> list;
};
void LinkDialog() {
    const bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    RegisterDlg();
    DlgState st;
    g_dlg = &st;
    RECT wr, cr;
    GetWindowRect(g_wnd, &wr);
    const int w = S(480), hgt = S(196);
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TwoFlyDlg", L"Private download link", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (wr.left + wr.right - w) / 2, (wr.top + wr.bottom - hgt) / 2, w, hgt, g_wnd, nullptr, g_inst, nullptr);
    GetClientRect(d, &cr);
    auto make = [&](const wchar_t* cls, const wchar_t* t, DWORD style, int x, int y, int cw, int ch, int id) {
        HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, cw, ch, d, (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_fBody, TRUE);
        return c;
    };
    const int pad = S(16), inner = cr.right - 2 * pad, bw = S(110), bh = S(30), by = cr.bottom - pad - bh;
    make(L"STATIC", L"Paste the link you were given:", 0, pad, S(14), inner, S(20), -1);
    st.edit = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, pad, S(38), inner, S(26), 11);
    SendMessageW(st.edit, EM_LIMITTEXT, 1000, 0);
    HWND say = make(L"STATIC", L"", 0, pad, S(74), inner, S(20), -1);
    HWND add = make(L"BUTTON", L"Add", BS_DEFPUSHBUTTON | WS_TABSTOP, pad, by, bw, bh, IDOK);
    make(L"BUTTON", L"Cancel", WS_TABSTOP, cr.right - pad - bw, by, bw, bh, IDCANCEL);
    ShowWindow(d, test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (test) SetWindowPos(d, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    else SetFocus(st.edit);
    EnableWindow(g_wnd, FALSE);
    g_readDlg = d;
    if (test) {
        const std::wstring paste = Env(L"TWOFLY_TEST_LINKDIALOG");
        if (!paste.empty() && paste != L"open") {
            SetWindowTextW(st.edit, paste.c_str());
            PostMessageW(d, WM_COMMAND, IDOK, 0);
        }
    }
    auto tries = std::make_shared<LinkTry>();
    auto tell = [&](const wchar_t* text) {
        SetWindowTextW(say, text);
        if (test) util::Log("link dialog: " + util::N(text));
    };
    bool busy = false, quit = false;
    MSG m;
    for (;;) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) {  // TwoFly itself closes
            quit = true;
            break;
        }
        if (m.hwnd == d && m.message == WM_LINKTRIED) {
            busy = false;
            EnableWindow(add, TRUE);
            SendMessageW(st.edit, EM_SETREADONLY, FALSE, 0);
            const auto a = (download::Answer)m.wParam;
            if (a == download::Answer::Ok) {
                download::SetLink(tries->link, tries->list);
                if (test) util::Log("link dialog: added");
                break;
            }
            tell(a == download::Answer::Refused   ? L"This link does not work. Ask for a new one."
                 : a == download::Answer::Offline ? L"No connection. Check your internet and try again."
                                                  : L"This TwoFly cannot use that link.");
            if (!test) SetFocus(st.edit);
            continue;
        }
        if (!IsDialogMessageW(d, &m)) {  // Enter = Add, Esc = Cancel
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (!st.done) continue;
        if (st.button != IDOK) break;
        st.done = false;
        if (busy) continue;
        if (!download::ParseLink(util::N(st.text), &tries->link)) {
            tell(L"That is not a download link.");
            continue;
        }
        busy = true;
        EnableWindow(add, FALSE);
        SendMessageW(st.edit, EM_SETREADONLY, TRUE, 0);
        tell(L"Trying the link...");
        std::thread([tries, d, link = tries->link] {  // the dialog may be gone when the answer comes: then nothing happens
            std::vector<download::Spec> list;
            const download::Answer a = download::FetchList(link, &list);
            tries->list = std::move(list);
            PostMessageW(d, WM_LINKTRIED, (WPARAM)a, 0);
        }).detach();
    }
    g_readDlg = nullptr;
    g_dlg = nullptr;
    if (quit) return PostQuitMessage(0);
    EnableWindow(g_wnd, TRUE);
    DestroyWindow(d);
    if (!test) SetForegroundWindow(g_wnd);
}

void AddressDialog() {
    std::string game;
    std::wstring text;
    int button = 0;
    if (!AskText(0, L"Server by address", L"Address (ip:port, for example 192.168.1.10:28960)", &game, &text, &button))
        return;
    std::string host;
    unsigned short port = 0;
    unsigned short def = servers::DefaultPort(game);
    if (!servers::ParseAddress(util::N(text), &host, &port, def)) {
        g_status = "That is not an address I understand: use ip:port";
        return;
    }
    std::string addr = port ? host + ":" + std::to_string(port) : host;
    if (button == 3) {
        Row r;
        r.game = game;
        r.key = addr;
        r.name = addr;
        if (!IsFav(addr)) ToggleFav(r);
        else g_status = "Already in your favorites: " + addr;
        if (game == "cod4" || game == "cod2") ScanServers();  // ask it right away
        return;
    }
    JoinAddress(game, addr, addr, false);
}

void CopyText(const std::wstring& t) {
    if (!OpenClipboard(g_wnd)) return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
    if (g) {
        memcpy(GlobalLock(g), t.c_str(), (t.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

void RowMenu(POINT screen) {
    const Row* sel = Selected();
    if (!sel) return;
    Row r = *sel;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_JOIN, L"Join");
    AppendMenuW(m, MF_STRING | (r.key.empty() ? MF_GRAYED : 0), IDM_FAV, r.fav ? L"Remove from favorites" : L"Add to favorites");
    AppendMenuW(m, MF_STRING | (r.address.empty() ? MF_GRAYED : 0), IDM_COPY, L"Copy address");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, g_wnd, nullptr);
    DestroyMenu(m);
    if (cmd == IDM_JOIN) JoinSelected();
    if (cmd == IDM_FAV) ToggleFav(r);
    if (cmd == IDM_COPY) {
        CopyText(W(r.address));
        g_status = "Copied: " + r.address;
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- game updates from the card

// From the worker to the window: progress (WM_GAMEUPDPROG) or the end (WM_GAMEUPDATED). By exe path: the
// index into g_games is looked up again on arrival.
struct GameUpd {
    std::wstring exe;
    int pct = 0;
    bool ok = false;
    std::string msg;
};

int IndexOfExe(const std::wstring& exe) {
    for (size_t i = 0; i < g_games.size(); ++i)
        if (_wcsicmp(g_games[i].exe.c_str(), exe.c_str()) == 0) return (int)i;
    return -1;
}

// A dialog, a menu or an open list holds on to a game by its index: a new list waits until it is closed.
bool ListInUse() {
    if (!IsWindowEnabled(g_wnd)) return true;
    GUITHREADINFO gui{sizeof gui};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) && (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE))) return true;
    return SendMessageW(g_sGame, CB_GETDROPPEDSTATE, 0, 0) != 0;
}

// Changes the files of a game on a worker thread, with the progress on the card: WM_GAMEUPDPROG, WM_GAMEUPDATED.
void RunOnCard(int index, std::function<bool(const games::Game&, const std::function<void(int)>&, std::string*)> job) {
    g_gameUpdating[index] = 0;
    const games::Game copy = g_games[index];
    HWND wnd = g_wnd;
    std::thread([copy, wnd, job] {
        int last = -1;
        auto progress = [&](int pct) {
            pct = std::max(0, std::min(99, pct));
            if (pct == last) return;
            last = pct;
            auto* u = new GameUpd{copy.exe, pct};
            if (!PostMessageW(wnd, WM_GAMEUPDPROG, 0, (LPARAM)u)) delete u;
        };
        auto* u = new GameUpd{copy.exe, 100};
        Gate().BeginChange(copy.exe);
        u->ok = job(copy, progress, &u->msg);
        Gate().EndChange(copy.exe);
        if (!PostMessageW(wnd, WM_GAMEUPDATED, 0, (LPARAM)u)) delete u;
    }).detach();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// No changes to the files of a game while anything of it is open, also when it has left the bar.
bool StillOpen(int index) {
    if (!IsOpen(index)) return false;
    g_status = util::N(g_games[index].name) + (IsPlaying(index) ? " is still running: close it first"
                                                                : " still has a program open in the background: close that first");
    InvalidateRect(g_wnd, nullptr, FALSE);
    return true;
}

// UPDATE: TwoFly itself does what the game's own updater does (gameupdate.cpp), on a worker thread, with the
// progress on the card. The game is never started; TwoFly stays open.
void UpdateGame(int index) {
    if (index < 0 || index >= (int)g_games.size() || !games::CanPlayOnline(g_games[index])) return;
    if (g_gameUpdating.count(index)) return;
    const auto& g = g_games[index];
    if (IsMoving(g) || IsDeleting(g) || StillOpen(index)) return;
    g_keptBecause.erase(Key(g.exe));
    g_notUpdated.erase(Key(g.exe));
    g_gameUpdErr.erase(index);
    g_gameOp[index] = kUpdateGame;
    g_status = util::N(g.name) + ": updating";
    util::Log("updating: " + util::N(g.exe));
    RunOnCard(index, gameupdate::Run);
}

// The update after a download is over: PLAY now. Without a connection or when it failed the game is as playable as it was
// downloaded, so that is no error: UPDATE is on the card.
void Settled(int index, bool ok, const std::string& how) {
    const games::Game& g = g_games[index];
    const std::wstring key = Key(g.exe);
    const std::string name = util::N(g.name);
    download::Forget(g_settling[key].id);
    g_settling.erase(key);
    if (!ok) g_notUpdated.insert(key);
    g_status = name + (ok ? " is ready to play" : " is ready to play. Its update did not work yet: press UPDATE to try again");
    util::Log("download: " + name + " is ready to play, " + how);
}

// The games location is watched like the games folder, from when it is there.
void WatchPlaces() {
    if (Env(L"TWOFLY_NOWATCH") == L"1") return;
    for (const auto& dir : location::Folders())
        if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) rescan::Watch(dir, g_wnd, WM_FOLDER);
}

// Private downloads: a game whose files are in place gets into the list of games, then its versions are read, then its
// own UPDATE runs (hidden, the game is not started), and then it is ready.
void AfterDownloads() {
    for (const auto& it : download::Items()) {
        if (it.state != download::State::Placed) continue;
        const std::wstring key = Key(it.exe);
        if (!g_settling.count(key)) {
            g_settling[key].id = it.id;
            WatchPlaces();
            Rescan(false);
        }
        const int i = IndexOfExe(it.exe);
        if (i < 0) {
            if (GetFileAttributesW(it.exe.c_str()) != INVALID_FILE_ATTRIBUTES) continue;  // the scan is on its way
            g_settling.erase(key);  // it was taken away again
            download::Forget(it.id);
            continue;
        }
        const games::Game& g = g_games[i];
        if (g_settling[key].updating || !g.checked) continue;
        const bool current = !g.localVersion.empty() && !g.latestVersion.empty() && !games::Outdated(g);
        if (current) Settled(i, true, "it is the newest version");
        else if (!games::CanPlayOnline(g) || !g.updateBlock.empty() || g.noRelease) Settled(i, true, "TwoFly has no update for it");
        else {
            g_settling[key].updating = true;
            UpdateGame(i);
            if (!g_gameUpdating.count(i)) Settled(i, false, "its update could not start");
        }
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

// ---------------------------------------------------------------- INSTALL MOD and REMOVE MOD (modfolder.cpp)

// A text to read before anything happens, perhaps with a checkbox. yes empty: only a Close button.
// reader: there is nothing to decide, only to read: Close instead of Cancel, and the keys scroll the text.
bool ReadDialog(const std::wstring& title, const std::wstring& text, const std::wstring& yes, const std::wstring& check,
                bool* checked, bool reader = false) {
    const bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    const std::wstring answer = test ? Env(L"TWOFLY_TEST_ANSWER") : L"";
    if (!answer.empty()) {  // background tests: yes, yes+ (with the checkbox), no
        util::Log("test: \"" + util::N(title) + "\" answered with " + util::N(answer));
        if (checked) *checked = answer == L"yes+";
        return !yes.empty() && answer != L"no";
    }
    RegisterDlg();
    DlgState st;
    g_dlg = &st;
    RECT wr, cr;
    GetWindowRect(g_wnd, &wr);
    const int w = S(680), hgt = S(yes.empty() && !reader ? 270 : 570);
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TwoFlyDlg", title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (wr.left + wr.right - w) / 2, (wr.top + wr.bottom - hgt) / 2, w, hgt, g_wnd, nullptr,
                             g_inst, nullptr);
    GetClientRect(d, &cr);
    auto make = [&](const wchar_t* cls, const wchar_t* t, DWORD style, int x, int y, int cw, int ch, int id) {
        HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, cw, ch, d, (HMENU)(INT_PTR)id, g_inst,
                                 nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_fBody, TRUE);
        return c;
    };
    const int pad = S(14), bh = S(32), bw = S(150), by = cr.bottom - pad - bh, inner = cr.right - 2 * pad;
    const int bottom = by - S(12) - (check.empty() ? 0 : S(30));
    HWND edit = make(L"EDIT", text.c_str(), WS_BORDER | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, pad,
         pad, inner, bottom - pad, 12);
    HWND box = check.empty() ? nullptr
                             : make(L"BUTTON", check.c_str(), BS_AUTOCHECKBOX | WS_TABSTOP, pad, bottom + S(6), inner, S(22), 13);
    if (!yes.empty()) make(L"BUTTON", yes.c_str(), WS_TABSTOP, pad, by, bw, bh, IDOK);
    HWND no = make(L"BUTTON", yes.empty() || reader ? L"Close" : L"Cancel", BS_DEFPUSHBUTTON | WS_TABSTOP, cr.right - pad - bw, by,
                   bw, bh, IDCANCEL);
    ShowWindow(d, test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (test) SetWindowPos(d, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    else SetFocus(reader ? edit : no);  // Enter and Esc change nothing
    if (reader) SendMessageW(edit, EM_SETSEL, 0, 0);
    EnableWindow(g_wnd, FALSE);
    g_readDlg = d;
    MSG m;
    bool quit = false;
    while (!st.done) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) {  // TwoFly itself closes
            quit = true;
            break;
        }
        if (IsDialogMessageW(d, &m)) continue;  // Esc = Cancel
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g_readDlg = nullptr;
    g_dlg = nullptr;
    if (quit) {
        PostQuitMessage(0);
        return false;
    }
    if (checked) *checked = box && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(g_wnd, TRUE);
    DestroyWindow(d);
    if (!test) SetForegroundWindow(g_wnd);
    return st.button == IDOK;
}

// The reason in full: the card has room for one line only.
void ModFailed(int index, const std::string& why) {
    g_gameUpdErr[index] = why;
    auto op = g_gameOp.find(index);
    const Action a = op == g_gameOp.end() ? kUpdateGame : op->second;
    const std::wstring title = a == kModInstall ? L"The mod is not installed"
                               : a == kModRemove ? L"The mod is not removed" : L"The mod is not updated";
    std::wstring t = W(why);
    if (!t.empty()) t[0] = (wchar_t)towupper(t[0]);
    if (!t.empty() && t.back() != L'.') t += L".";
    g_status = util::N(g_games[index].name + L": " + title);
    InvalidateRect(g_wnd, nullptr, FALSE);
    if (!ListInUse()) ReadDialog(title, g_games[index].name + L"\r\n" + g_games[index].root + L"\r\n\r\n" + t + L"\r\n", L"", L"", nullptr);
}

// What's new: the changelog, with what is newer than the installed version first. The notes come from the internet:
// shown as plain text only (releases::PlainText).
void ShowNotes(int index) {
    if (index < 0 || index >= (int)g_games.size() || !HasNotes(g_games[index])) return;
    using games::Plain;
    const games::Game g = g_games[index];
    const bool can = UpdateReady(g) && !g_gameUpdating.count(index) && !IsOpen(index) && !g.running;
    const std::wstring newest = W(g.latestVersion);
    const std::string local = g.cloudOnly || !games::CanPlayOnline(g) ? "" : g.localVersion;
    std::wstring text;
    if (!games::CanPlayOnline(g))
        text = L"This is the original game. These are the releases of its online mod; the newest is " + newest + L".\r\n" +
               (g.plain == Plain::Original      ? L"INSTALL MOD on the card adds it."
                : g.plain == Plain::Unsupported ? L"The mod does not support this version of the game."
                : g.plain == Plain::NotYet      ? L"TwoFly cannot add this mod to a plain game folder yet."
                                                : L"TwoFly cannot add it now: see the card.");
    else if (local.empty())
        text = (g.cloudOnly ? L"The game is only online in OneDrive, so TwoFly cannot see" : L"TwoFly cannot see") +
               std::wstring(L" which version you have. The newest release is ") + newest + L".";
    else if (const int c = games::CompareVersions(local, g.latestVersion); c < 0)
        text = L"You have version " + W(local) + L". The newest release is " + newest + L".";
    else
        text = L"You have version " + W(local) + (c == 0 ? L", the newest release." : L", which is newer than the newest release, " + newest + L".");
    if (g_gameUpdating.count(index)) text += L"\r\nTwoFly is working on this game now.";
    else if (games::Outdated(g) && !g.updateBlock.empty()) text += L"\r\nTwoFly cannot update it: " + W(g.updateBlock) + L".";
    else if (UpdateReady(g) && !can) text += L"\r\nClose the game to update it.";
    text += L"\r\n\r\n\r\n" + releases::Notes(g.profile->repo, releases::Known(g.profile->repo), games::PreReleases(g), local) + L"\r\n";
    if (ReadDialog(L"What's new in " + g.name, text, can ? L"UPDATE" : L"", L"", nullptr, true)) UpdateGame(IndexOfExe(g.exe));
}

// The same for TwoFly itself, on SETTINGS.
void ShowOwnNotes() {
    const releases::Info info = releases::Known(kOwnRepo);
    const std::string newest = releases::Newest(info, false);
    if (newest.empty()) return;
    const int c = games::CompareVersions(TWOFLY_VERSION, newest);
    const bool can = c < 0 && !g_updating;
    std::wstring text = L"You have version " + W(TWOFLY_VERSION) +
                        (c < 0 ? L". The newest release is " + W(newest) + L"."
                               : c == 0 ? std::wstring(L", the newest release.") : L", which is newer than the newest release, " + W(newest) + L".");
    text += L"\r\n\r\n\r\n" + releases::Notes(kOwnRepo, info, false, TWOFLY_VERSION) + L"\r\n";
    if (ReadDialog(L"What's new in TwoFly", text, can ? L"UPDATE" : L"", L"", nullptr, true)) StartUpdate(true);
}

// First a worker thread looks what would happen (GitHub, the files in the folder); WM_MODPLAN then asks.
struct ModPlan {
    std::wstring exe;
    modfolder::Plan plan;
};
std::vector<std::unique_ptr<ModPlan>> g_modPlans;  // wait until no other dialog or menu is open

void ModButton(int index, Action op) {
    if (index < 0 || index >= (int)g_games.size() || g_gameUpdating.count(index)) return;
    const games::Game copy = g_games[index];
    if (copy.plain == games::Plain::No || IsMoving(copy) || IsDeleting(copy) || StillOpen(index)) return;
    g_keptBecause.erase(Key(copy.exe));
    g_gameUpdErr.erase(index);
    g_gameOp[index] = op;
    g_gameUpdating[index] = -1;  // only looking and asking, but nothing else may touch the folder meanwhile
    HWND wnd = g_wnd;
    std::thread([copy, op, wnd] {
        auto* p = new ModPlan{copy.exe, op == kModInstall ? modfolder::PrepareInstall(copy) : modfolder::PrepareRemove(copy)};
        if (!PostMessageW(wnd, WM_MODPLAN, 0, (LPARAM)p)) delete p;
    }).detach();
}

void AskModPlan() {
    if (g_modPlans.empty()) return;
    if (ListInUse()) {
        SetTimer(g_wnd, kTimerPlan, 300, nullptr);
        return;
    }
    const std::unique_ptr<ModPlan> mp = std::move(g_modPlans.front());
    g_modPlans.erase(g_modPlans.begin());
    if (!g_modPlans.empty()) SetTimer(g_wnd, kTimerPlan, 300, nullptr);
    const modfolder::Plan& plan = mp->plan;
    int i = IndexOfExe(mp->exe);
    if (i < 0) return;
    if (!plan.error.empty()) {
        g_gameUpdating.erase(i);
        ReadVersionsAsync({i});
        ModFailed(i, plan.error);
        return;
    }
    bool changedToo = false;
    const bool yes = ReadDialog(plan.title, plan.text, plan.yes, plan.check, &changedToo);
    i = IndexOfExe(mp->exe);
    if (i < 0) return;
    if (!yes) {
        g_gameUpdating.erase(i);
        g_gameOp.erase(i);
        g_status = util::N(g_games[i].name) + ": nothing was changed";
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    g_status.clear();
    RunOnCard(i, [plan, changedToo](const games::Game& g, const std::function<void(int)>& progress, std::string* msg) {
        return plan.remove ? modfolder::Remove(g, changedToo, progress, msg) : modfolder::Install(g, plan, progress, msg);
    });
}

// ---------------------------------------------------------------- the Games location (location.h)

struct Question {
    std::wstring head, path;
    std::vector<std::wstring> lines;
    std::wstring check, note;  // a box to tick with the text below it; note without check: a warning
    bool ticked = false;
    std::wstring title = L"Games location", yes = L"Yes", no = L"No";
};

// One question before any game moves or goes. No is the default. Tests: TWOFLY_TEST_ANSWER=yes, yes+ (box ticked), yes- (not ticked), no.
bool AskMove(Question* q) {
    const bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    if (test) {
        std::wstring all = q->head + L" | " + q->path;
        for (const auto& l : q->lines) all += L" | " + l;
        util::Log("test: question: " + util::N(all + (q->check.empty() ? L"" : (q->ticked ? L" | [x] " : L" | [ ] ") + q->check) + (q->note.empty() ? L"" : L" | " + q->note)));
        const std::wstring answer = Env(L"TWOFLY_TEST_ANSWER");
        if (answer == L"yes+" || answer == L"yes-") q->ticked = answer == L"yes+";
        if (!answer.empty()) return answer != L"no";
    }
    RegisterDlg();
    DlgState st;
    st.safe = true;
    g_dlg = &st;
    const int pad = S(18), inner = S(520), bw = S(110), bh = S(32);
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TwoFlyDlg", q->title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, 10, 10, g_wnd,
                             nullptr, g_inst, nullptr);
    auto high = [&](const std::wstring& t, HFONT f, int w) {
        HDC dc = GetDC(d);
        HGDIOBJ old = SelectObject(dc, f);
        RECT m = Rc(0, 0, w, 0);
        DrawTextW(dc, t.c_str(), -1, &m, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX | DT_EDITCONTROL);
        SelectObject(dc, old);
        ReleaseDC(d, dc);
        return (int)(m.bottom - m.top) + S(2);
    };
    auto make = [&](const wchar_t* cls, const std::wstring& t, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
        HWND c = CreateWindowExW(0, cls, t.c_str(), WS_CHILD | WS_VISIBLE | style, x, y, w, h, d, (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
        return c;
    };
    int y = S(16);
    auto say = [&](const std::wstring& t, HFONT f, int indent, int space) {
        const int h = high(t, f, inner - indent);
        make(L"STATIC", t, SS_NOPREFIX | SS_EDITCONTROL, pad + indent, y, inner - indent, h, -1, f);
        y += h + space;
    };
    say(q->head, g_fCard, 0, S(4));
    if (!q->path.empty()) say(q->path, g_fBody, 0, S(14));
    for (const auto& l : q->lines) say(l, g_fBody, 0, S(8));
    HWND box = nullptr;
    if (!q->check.empty()) {
        y += S(4);
        const int h = std::max(S(20), high(q->check, g_fBody, inner - S(22)));
        box = make(L"BUTTON", q->check, BS_AUTOCHECKBOX | BS_MULTILINE | BS_TOP | WS_TABSTOP, pad, y, inner, h, 13, g_fBody);
        SendMessageW(box, BM_SETCHECK, q->ticked ? BST_CHECKED : BST_UNCHECKED, 0);
        y += h + S(4);
    }
    if (!q->note.empty()) say(q->note, g_fBody, box ? S(20) : 0, S(8));
    y += S(10);
    make(L"BUTTON", q->yes, WS_TABSTOP, pad + inner - 2 * bw - S(8), y, bw, bh, IDOK, g_fBody);
    HWND no = make(L"BUTTON", q->no, BS_DEFPUSHBUTTON | WS_TABSTOP, pad + inner - bw, y, bw, bh, IDCANCEL, g_fBody);
    RECT want = Rc(0, 0, inner + 2 * pad, y + bh + S(16)), wr;
    AdjustWindowRectEx(&want, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    GetWindowRect(g_wnd, &wr);
    const int w = want.right - want.left, h = want.bottom - want.top;
    SetWindowPos(d, test ? HWND_BOTTOM : nullptr, (wr.left + wr.right - w) / 2, (wr.top + wr.bottom - h) / 2, w, h,
                 SWP_NOACTIVATE | (test ? 0 : SWP_NOZORDER));
    ShowWindow(d, test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!test) SetFocus(no);
    EnableWindow(g_wnd, FALSE);
    g_readDlg = d;
    MSG msg;
    bool quit = false;
    while (!st.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {  // TwoFly itself closes
            quit = true;
            break;
        }
        if (IsDialogMessageW(d, &msg)) continue;  // Esc = No
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_readDlg = nullptr;
    g_dlg = nullptr;
    if (quit) {
        PostQuitMessage(0);
        return false;
    }
    if (box) q->ticked = SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(g_wnd, TRUE);
    DestroyWindow(d);
    if (!test) SetForegroundWindow(g_wnd);
    return st.button == IDOK;
}

bool Below(const std::wstring& exe, const std::wstring& at) {  // the exe itself, or in that folder
    const std::wstring e = Key(exe), a = Key(at);
    return e == a || e.compare(0, a.size() + 1, a + L"\\") == 0;
}

bool IsMoving(const games::Game& g) {
    if (g_macMoving) return Below(g.exe, g_folder + L"\\Games");  // all of them: they change places in one go
    return std::any_of(g_moving.begin(), g_moving.end(), [&](const std::wstring& m) { return _wcsicmp(m.c_str(), g.exe.c_str()) == 0; });
}

// Why the files of this game cannot move now ("" = they can). The same look at what is open as UPDATE has.
std::string MoveBlock(int i) {
    const games::Game& g = g_games[i];
    const std::string name = util::N(g.name);
    if (IsDeleting(g)) return name + " is being deleted. Wait until that is done.";
    if (g_gameUpdating.count(i) || IsSettling(g)) return name + " is being updated. Wait until that is done.";
    std::string open = IsOpen(i) || g.running || location::Running(g.plain == games::Plain::No ? g.exe : g.root) || gamesmac::RunningExe(g.exe) ? "x" : "";
    if (open.empty() && g.plain == games::Plain::No && g.profile)
        open = running::GameProcess(g.profile->id, g.profile->id == std::string("flatout2") ? games::MyGames() + L"\\FlatOut 2" : L"");
    return open.empty() ? open : name + " is still open. Close it first.";
}
std::string MoveBlock(const std::vector<location::Source>& from) {
    for (const auto& s : from)
        for (const auto& u : s.units)
            for (size_t i = 0; i < g_games.size(); ++i) {
                if (!Below(g_games[i].exe, u.root + L"\\" + u.name)) continue;
                const std::string why = MoveBlock((int)i);
                if (!why.empty()) return why;
            }
    return {};
}

void SayLocation(const std::string& text, bool bad) {
    g_locMsg = text;
    g_locBad = bad;
    if (!text.empty()) util::Log("games location: " + text);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

std::wstring GamesText(int n, unsigned long long bytes) { return std::to_wstring(n) + (n == 1 ? L" game (" : L" games (") + W(util::Gb(bytes)) + L")"; }

const wchar_t kGoneFromOneDrive[] =
    L"That folder is in OneDrive. After the move these games are gone from OneDrive, also for everyone you share the folder with.";

// CHANGE..., with the folder that was picked. The location itself: only what is still somewhere else.
void ChangeLocation(const std::wstring& picked) {
    SayLocation("", false);
    HCURSOR was = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const location::Plan p = location::Look(picked, g_games, g_folder);
    SetCursor(was);
    std::string why = !p.refuse.empty() ? p.refuse : !download::Mine() ? "Another TwoFly window is open. Close that one first." : MoveBlock(p.from);
    if (!why.empty()) return SayLocation(why, true);
    const location::Source& b = p.beside;
    Question q;
    q.path = p.to;
    auto online = [&](const location::Source& s) {
        return !s.onlineGames ? std::wstring()
                              : (s.onlineGames == 1 ? L"1 of them is" : std::to_wstring(s.onlineGames) + L" of them are") +
                                    std::wstring(L" only online: Windows downloads ") + W(util::Gb(s.online)) + L" from OneDrive first, so that takes longer.";
    };
    for (const auto& s : p.from) {
        if (s.games) q.lines.push_back(GamesText(s.games, s.bytes) + (s.games == 1 ? L" moves" : L" move") + L" there from " + s.folder);
        if (s.downloads) q.lines.push_back(s.downloads == 1 ? L"1 unfinished download goes along." : std::to_wstring(s.downloads) + L" unfinished downloads go along.");
        if (s.onlineGames) q.lines.push_back(online(s));
        if (s.synced) q.lines.push_back(kGoneFromOneDrive);
    }
    const bool only = p.same && p.from.empty();  // the Games folder next to TwoFly is all there is
    q.head = only ? L"Move your games here?" : p.same ? L"Move the rest of your games here?" : L"Keep your games here?";
    if (b.games) {
        const std::wstring text = GamesText(b.games, b.bytes);
        if (only) q.lines.push_back(text + (b.games == 1 ? L" moves" : L" move") + L" there from " + b.folder);
        else q.check = L"Also move the " + text + L" from " + b.folder;
        q.ticked = !b.synced;
        q.note = online(b);
        if (b.synced) q.note = kGoneFromOneDrive + std::wstring(q.note.empty() ? L"" : L" ") + q.note;
    }
    if (!p.same && q.lines.empty()) q.lines.push_back(L"New games go there from now on.");
    if (!AskMove(&q)) return SayLocation("Nothing was changed.", false);
    const bool beside = b.games && (only || q.ticked);
    why = beside && !p.besideNo.empty() ? p.besideNo : MoveBlock(p.from);
    if (why.empty() && beside) why = MoveBlock({b});
    if (!why.empty()) return SayLocation(why, true);
    if (p.same && p.from.empty() && !beside) return SayLocation("Nothing was changed.", false);
    location::Start(p, beside, g_wnd, WM_GAMESMOVE);
    SetTimer(g_wnd, kTimerMove, 500, nullptr);
}

// On a Mac all games change places in one go: why they cannot now ("" = they can).
std::string MacMoveBlock() {
    if (g_deleteBusy) return "TwoFly is deleting a game. Wait until that is done.";
    for (size_t i = 0; i < g_games.size(); ++i) {
        const std::string why = MoveBlock((int)i);
        if (!why.empty()) return why;
    }
    for (const auto& it : download::Items())
        if (it.state != download::State::Available && it.state != download::State::Paused && it.state != download::State::Failed)
            return util::N(it.name) + " is being downloaded. Wait until that is done, or pause it.";
    return download::Mine() ? "" : "Another TwoFly window is open. Close that one first.";
}

void PickLocation() {
    if (location::MacOn()) {  // the Mac side shows the window of macOS, and says what was picked (MacLocation)
        std::string why = MacMoveBlock(), lines;
        if (why.empty()) lines = location::MacGames(g_folder + L"\\Games", g_games, &why);
        if (!why.empty()) return SayLocation(why, true);
        SayLocation("", false);
        if (location::SendMac("pick", "", lines).empty()) SayLocation("TwoFly cannot write to its Mac side.", true);
        else g_macLoc.state = "picking";
        return;
    }
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    DWORD opts = 0;
    d->GetOptions(&opts);
    d->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Choose a folder for your games");
    std::wstring picked;
    if (SUCCEEDED(d->Show(g_wnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) picked = path, CoTaskMemFree(path);
            item->Release();
        }
    }
    d->Release();
    if (!picked.empty()) ChangeLocation(picked);
}

// ---------------------------------------------------------------- the red trash can (deletegame.h)

// Why this game cannot be deleted now ("" = it can). Looks at the running programs: for a click, not for drawing.
std::string DeleteBlock(int i) {
    const games::Game& g = g_games[i];
    if (g_deleteBusy) return "TwoFly is deleting a game. Wait until that is done.";
    if (location::Pending() || g_macMoving) return "Your games are moving. Wait until that is done.";
    std::string why = MoveBlock(i);  // an update, INSTALL MOD, or it is open
    if (!why.empty()) return why;
    for (const auto& it : download::Items())
        if (it.state != download::State::Available && ((g.profile && it.profile == g.profile) || Key(it.exe) == Key(g.exe)))
            return util::N(g.name) + " is being downloaded. Stop that first.";
    if (!download::Mine()) return "Another TwoFly window is open. Close that one first.";
    return {};
}

void SayDelete(const std::string& text) {
    g_status = text;
    util::Log("delete: " + text);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void DeleteGame(int index) {
    if (index < 0 || index >= (int)g_games.size() || IsDeleting(g_games[index])) return;
    g_keptBecause.erase(Key(g_games[index].exe));
    std::string why = DeleteBlock(index);
    if (!why.empty()) return SayDelete(why);
    HCURSOR was = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    const deletegame::Plan p = deletegame::Look(g_games[index], g_games, g_folder);
    SetCursor(was);
    const games::Game g = g_games[index];
    const std::string name = util::N(g.name);
    if (!p.refuse.empty()) return SayDelete(name + " is not deleted. " + p.refuse);
    if (g_macOn && !p.again) return;

    Question q;
    q.title = L"TwoFly";
    q.head = L"Delete " + g.name + L"?";
    q.path = p.shown;
    q.lines.push_back(W(util::Gb(p.bytes)));
    // An original game keeps its saves in its own folder, and an unknown one may.
    if (p.whole && (g.plain != games::Plain::No || !g.profile)) q.lines.push_back(L"Everything in this folder goes, also saves that are in it.");
    else q.lines.push_back(L"Your saves and settings stay.");
    q.lines.push_back(p.again ? L"You can download it again here." : L"It goes to the Recycle Bin.");
    const wchar_t* const there = L": the game also disappears there, for everyone you share it with.";
    if (g_macOn) {
        const std::string at = location::MacOn() && g_macLoc.own ? g_macLoc.path : mac::GamesFolder();  // the launcher also knows which folder is shared
        if (at.empty()) q.note = L"Is your games folder in OneDrive? Then the game also disappears there, for everyone you share it with.";
        else if (at.substr(0, at.rfind(" (")).find("OneDrive") != std::string::npos) q.note = L"This folder is in OneDrive" + std::wstring(there);
        else if (at.find("OneDrive") != std::string::npos || at.find("/CloudStorage/") != std::string::npos) q.note = L"This folder is shared" + std::wstring(there);
    } else if (cloud::InSyncedFolder(p.shown)) {
        q.note = (cloud::InOneDrive(p.shown) ? L"This folder is in OneDrive" : L"This folder is synced (OneDrive)") + std::wstring(there);
    }
    q.yes = L"DELETE";
    q.no = L"CANCEL";
    if (!AskMove(&q)) return SayDelete("Nothing is deleted.");
    index = IndexOfExe(g.exe);  // time has passed
    if (index < 0) return SayDelete(name + " is not there any more.");
    why = DeleteBlock(index);
    if (!why.empty()) return SayDelete(why);
    g_deleting = Key(g.exe);
    g_deleteBusy = g_deleteRuns = true;
    g_status.clear();
    HWND wnd = g_wnd;
    std::thread([p, wnd] {
        Gate().BeginChange(p.game.exe);
        auto* r = new deletegame::Result(deletegame::Run(p));
        Gate().EndChange(p.game.exe);
        g_deleteRuns = false;
        if (!PostMessageW(wnd, WM_GAMEDELETED, 0, (LPARAM)r)) delete r;
    }).detach();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// What became of it (WM_GAMEDELETED). A message waits until no dialog or menu is open.
std::unique_ptr<deletegame::Result> g_deleted;
void AfterDelete() {
    using deletegame::Result;
    if (!g_deleted) return;
    if (g_deleted->state != Result::kDone && g_deleted->state != Result::kKept && ListInUse()) return (void)SetTimer(g_wnd, kTimerDeleted, 300, nullptr);
    const std::unique_ptr<Result> r = std::move(g_deleted);
    const int i = IndexOfExe(g_deleting);
    const std::wstring title = i >= 0 ? g_games[i].name : L"The game", dir = i >= 0 ? g_games[i].exe.substr(0, g_games[i].exe.find_last_of(L'\\')) : L"";
    const std::string name = util::N(title);
    Question q;
    q.title = L"TwoFly";
    q.no = L"CLOSE";
    if (r->state == Result::kHalf) {
        q.head = title + L" is not completely deleted.";
        q.lines = {W(r->text), L"TwoFly deletes the rest the next time it starts, or now if you try again."};
        q.yes = L"TRY AGAIN";
        if (AskMove(&q)) {
            std::vector<std::wstring> roots = {g_folder, g_folder + L"\\Games"};
            for (const auto& f : location::Folders()) roots.push_back(f);
            HWND wnd = g_wnd;
            std::thread([roots, wnd] {
                auto* again = new Result(deletegame::Rest(roots, true));
                if (!PostMessageW(wnd, WM_GAMEDELETED, 0, (LPARAM)again)) delete again;
            }).detach();
            return;
        }
    }
    g_deleteBusy = false;
    if (r->state == Result::kKept || r->state == Result::kNoBin) {
        g_keptBecause[g_deleting] = r->text;
        g_deleting.clear();
        SayDelete(name + " is not deleted. " + r->text);
        if (i >= 0 && !g_games[i].checked) ReadVersionsAsync({i});  // that was skipped while the delete had its files
        if (r->state == Result::kNoBin) {
            q.head = title + L" is not deleted.";
            q.lines = {W(r->text), L"You can delete it yourself in its folder."};
            q.yes = L"OPEN FOLDER";
            if (!AskMove(&q)) return;
            if (Env(L"TWOFLY_TESTMODE") == L"1") util::Log("test: would open " + util::N(dir));
            else ShellExecuteW(g_wnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    g_notUpdated.erase(g_deleting);
    if (i >= 0) g_checkOneAgain.erase(g_games[i].exe);
    SayDelete(r->state == Result::kHalf ? name + " is not completely deleted yet."
              : r->othersStay           ? name + " is deleted. Other files in its folder stay."
                                        : name + " is deleted.");
    // The next scan takes the card away at once; one that began before this is old.
    g_scanMemory.gone[g_deleting] = 0;
    ++g_moves;
    Rescan(false);
}

// Background tests (TWOFLY_TESTMODE=1): TWOFLY_TEST_DELETE=<step>;<step>... presses buttons on GAMES, one after the other:
// <part of a path> (the trash can of that card), play:<part>, update:<part>, wait@<seconds>.
void TestDelete() {
    static size_t next = 0;
    static ULONGLONG since = GetTickCount64();
    wchar_t buf[2048];
    const DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_DELETE", buf, 2048);
    const auto steps = Split(util::N(std::wstring(buf, n < 2048 ? n : 0)), ';');
    if (next >= steps.size() || steps[next].empty()) return (void)KillTimer(g_wnd, kTimerTestDelete);
    if (ListInUse() || g_rescanning || download::List() == download::ListState::Asking) return;
    std::string step = steps[next];
    if (step.compare(0, 5, "wait@") == 0) {
        if (GetTickCount64() - since < 1000ull * std::atoi(step.c_str() + 5)) return;
        ++next;
        return;
    }
    const Action a = step.compare(0, 5, "play:") == 0 ? kPlay : step.compare(0, 7, "update:") == 0 ? kUpdateGame : kDeleteGame;
    if (a != kDeleteGame) step = step.substr(step.find(':') + 1);
    ++next;
    for (size_t i = 0; i < g_games.size(); ++i)
        if (StrStrIW(g_games[i].exe.c_str(), W(step).c_str())) {
            util::Log("test: " + steps[next - 1]);
            since = GetTickCount64();
            DoAction(Hit{{}, a, (int)i}, false);
            util::Log("test: status " + g_status);
            return;
        }
    util::Log("test: no card for " + step);
}

// What the thread of location.cpp says (WM_GAMESMOVE).
void OnMove(location::Event* raw) {
    std::unique_ptr<location::Event> e(raw);
    using location::Event;
    if (e->kind == Event::kAsk) {
        std::vector<std::wstring> exes;
        for (size_t i = 0; i < g_games.size(); ++i) {
            if (!Below(g_games[i].exe, e->from)) continue;
            if (!MoveBlock((int)i).empty()) return location::Answer(false);
            exes.push_back(g_games[i].exe);
        }
        if (location::Running(e->from)) return location::Answer(false);
        g_moving = exes;
        std::thread([exes] {  // waits until nobody reads them any more
            for (const auto& x : exes) Gate().BeginChange(x);
            location::Answer(true);
        }).detach();
    } else if (e->kind == Event::kMoved || e->kind == Event::kKept) {
        for (const auto& x : g_moving) Gate().EndChange(x);
        g_moving.clear();
        std::vector<int> moved;
        for (size_t i = 0; i < g_games.size() && e->kind == Event::kMoved; ++i) {
            games::Game& g = g_games[i];
            if (!Below(g.exe, e->from)) continue;
            const std::wstring old = Key(g.exe), now = e->to + g.exe.substr(e->from.size());
            if (IndexOfExe(now) >= 0) continue;  // twice on GAMES for a moment: the scan at the end takes the old one away
            if (g_notUpdated.erase(old)) g_notUpdated.insert(Key(now));
            g.exe = now;
            if (!g.root.empty()) g.root = e->to + g.root.substr(std::min(g.root.size(), e->from.size()));
            g.cloudOnly = false;
            games::Parts(g.exe, &g.parts, &g.partsOnline, nullptr);
            ++g.epoch;
            moved.push_back((int)i);
        }
        if (e->kind == Event::kMoved) ++g_moves;
        ReadVersionsAsync(moved);
    } else {
        KillTimer(g_wnd, kTimerMove);
        SayLocation(e->text, !e->ok);
        ++g_moves;
        WatchPlaces();
        RefreshOffers();
        Rescan(false);
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// On a Mac, every 2 s: what the Mac side says. It has picked a folder: ask, once.
void MacLocation(bool ask) {  // ask: may show the question now
    if (!location::MacOn()) return;
    static std::string asked;
    static ULONGLONG sent = 0;  // "move" is on its way: until the Mac side says so, or for 15 seconds
    g_macLoc = location::ReadMac();
    const bool gone = g_macLoc.state == "gone";
    if (g_macLoc.state == "moving" || (sent && GetTickCount64() - sent > 15000)) sent = 0;
    const bool moving = g_macLoc.state == "moving" || sent;
    if (g_macMoving != moving) {
        g_macMoving = moving;
        ++g_moves;  // a scan that began before this is old
        download::Hold(moving);
        if (!moving) SayLocation(g_macLoc.error, !g_macLoc.error.empty()), Rescan(false);
    }
    if (g_locGone != gone && (gone || g_macLoc.ok)) {
        g_locGone = gone;
        util::Log("games location: " + g_macLoc.path + (gone ? " is not there now" : " is there again"));
        RefreshOffers();
        Rescan(false);
    }
    if (ask && g_macLoc.state == "picked" && g_macLoc.alive && g_macLoc.id != asked && !ListInUse()) {
        asked = g_macLoc.id;
        Question q;
        q.head = L"Keep your games here?";
        q.path = W(g_macLoc.to);
        const wchar_t* const does = g_macLoc.synced ? (g_macLoc.games == 1 ? L" is copied" : L" are copied") : (g_macLoc.games == 1 ? L" moves" : L" move");
        q.lines.push_back(g_macLoc.games ? GamesText(g_macLoc.games, g_macLoc.bytes) + does + L" there from " + W(g_macLoc.from)
                                         : L"New games go there from now on.");
        if (const size_t n = download::Unfinished(g_folder + L"\\Games").size()) q.lines.push_back(n == 1 ? L"1 unfinished download goes along." : std::to_wstring(n) + L" unfinished downloads go along.");
        if (g_macLoc.free) q.lines.push_back(W(util::Gb(g_macLoc.free)) + L" is free there.");
        if (g_macLoc.synced && g_macLoc.games) q.note = L"That folder is shared: the games in it stay there. This Mac uses its own copy from then on.";
        const std::string to = g_macLoc.to;
        const bool yes = AskMove(&q);
        const std::string why = yes ? MacMoveBlock() : "Nothing was changed.";  // time has passed
        if (!why.empty()) {
            location::SendMac("cancel");
            SayLocation(why, yes);
        } else if (!location::SendMac("move", to).empty()) {
            sent = GetTickCount64();
            g_macMoving = true;
            ++g_moves;
            download::Hold(true);
        }
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// Background tests (TWOFLY_TESTMODE=1): TWOFLY_TEST_MOVE=<step>;<step>... presses the buttons on SETTINGS, one after the other:
// change:<folder> (as if that was picked), cancel@<percent>, wait@<seconds>, rest (Move them here), and on a Mac pick.
void TestMove() {
    static size_t next = 0;
    wchar_t buf[2048];
    const DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_MOVE", buf, 2048);
    const auto steps = Split(util::N(std::wstring(buf, n < 2048 ? n : 0)), ';');
    if (next >= steps.size() || steps[next].empty()) return (void)KillTimer(g_wnd, kTimerTestMove);
    const std::string step = steps[next];
    if (ListInUse() || g_rescanning) return;
    static ULONGLONG since = GetTickCount64();
    if (step.compare(0, 5, "wait@") == 0) {
        if (GetTickCount64() - since < 1000ull * std::atoi(step.c_str() + 5)) return;
    } else if (step.compare(0, 7, "cancel@") == 0) {
        if (location::MacOn() ? g_macLoc.state != "moving" : !location::Active() || location::Now().percent < std::atoi(step.c_str() + 7)) return;
    } else if (location::Active()) {
        return;
    }
    ++next;
    util::Log("test: " + step);
    if (step.compare(0, 7, "change:") == 0) ChangeLocation(W(step.substr(7)));
    else if (step == "rest" || step == "pick" || step.compare(0, 7, "cancel@") == 0) DoAction(Hit{{}, step == "rest" ? kLocRest : step == "pick" ? kLocPick : kLocCancel, 0}, false);
}

// TwoFly is changing the files of a game folder, or an exe in place (FlatOut 2): closing waits for that (a second click
// does not). The other one-file builds are only replaced when the new exe is complete.
bool ModBusy() {
    for (const auto& u : g_gameUpdating) {
        const games::Game& g = g_games[u.first];
        if (g.plain != games::Plain::No || (g.profile && g.profile->id == std::string("flatout2"))) return true;
    }
    return false;
}
bool g_closeLater;

#include "partymain.h"

// ---------------------------------------------------------------- the games folder while TwoFly is open

void FillSettingsGames();

void ApplyScan() {
    if (!g_scanned) return;
    if (ListInUse()) {
        SetTimer(g_wnd, kTimerApply, 1000, nullptr);
        return;
    }
    std::unique_ptr<Scanned> s = std::move(g_scanned);
    if (location::Active() || g_macMoving || s->moves != g_moves) {  // games have moved since it began: it is old
        Rescan(s->full, s->check);
        return;
    }
    if (!s->ok) {
        util::Log("games folder " + util::N(g_folder) + ": cannot be read now, the list stays as it is");
        if (s->check && !ReadVersionsAsync(AllGames(), true, true)) CheckDone();
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    std::set<int> pinned;
    for (const auto& u : g_gameUpdating) pinned.insert(u.first);
    if (g_deleteBusy && IndexOfExe(g_deleting) >= 0) pinned.insert(IndexOfExe(g_deleting));
    rescan::Result r = rescan::Merge(g_games, s->games, s->busy, pinned, &g_scanMemory, GetTickCount64());
    for (const auto& l : r.log) util::Log("games folder: " + l);
    if (s->full)
        util::Log("games folder: checked, " + std::to_string(r.games.size()) + " exe(s)" + (r.log.empty() ? ", no changes" : ""));

    // Everything that points into the list moves along.
    auto moved = [&r](int i) { return i >= 0 && i < (int)r.where.size() ? r.where[i] : -1; };
    auto movedMap = [&moved](auto& m) {
        auto old = std::move(m);
        m.clear();
        for (auto& kv : old)
            if (moved(kv.first) >= 0) m[moved(kv.first)] = std::move(kv.second);
    };
    const std::wstring settingsExe = [] {
        int c = (int)SendMessageW(g_sGame, CB_GETCURSEL, 0, 0);
        int i = c >= 0 && c < (int)g_sGameIndex.size() ? g_sGameIndex[c] : -1;
        return i >= 0 ? g_games[i].exe : std::wstring();
    }();
    const int settingsGame = IndexOfExe(settingsExe);
    movedMap(g_gameUpdating);
    movedMap(g_gameUpdErr);
    movedMap(g_gameOp);
    for (auto& run : g_runs) run.game = moved(run.game);
    bool formMoved = g_formGame >= 0 && g_formGame == g_hostPick;
    g_hostPick = moved(g_hostPick);
    g_formGame = formMoved ? g_hostPick : -1;  // the same form: what was typed there stays
    g_games = std::move(r.games);
    if (mac::Enabled()) {
        g_macs = std::move(s->macs);
        LogMacs();  // only what changed
    }
    if (r.changed) {
        g_hits.clear();  // they hold old indices; the repaint below makes new ones
        g_hotTrash = -1;
        FillSettingsGames();
        for (size_t c = 0; c < g_sGameIndex.size(); ++c)
            if (g_sGameIndex[c] >= 0 && g_sGameIndex[c] == moved(settingsGame)) SendMessageW(g_sGame, CB_SETCURSEL, c, 0);
        if (g_screen == kHost) LayoutControls();
        if (!r.added.empty()) {
            std::wstring names;
            for (const auto& n : r.added) names += (names.empty() ? L"" : L", ") + n;
            g_status = "New in your games folder: " + util::N(names);
        }
    }
    if (!ReadVersionsAsync(s->full ? AllGames() : r.fresh, s->full, s->check) && s->check) CheckDone();
    std::vector<std::wstring> exes = s->busy;
    for (const auto& g : g_games) exes.push_back(g.exe);
    location::Forget(exes);
    if (!g_macOn) g_locGone = location::Gone();
    if (!g_deleteBusy) g_deleting.clear();  // this scan is newer than the delete
    // Nothing tells TwoFly that a game it did not start has closed: look again while one runs.
    const bool running = std::any_of(g_games.begin(), g_games.end(), [](const games::Game& g) { return g.running; });
    if (r.again || running) SetTimer(g_wnd, kTimerFolder, r.again ? 3000 : 6000, nullptr);
    RefreshOffers();
    AfterDownloads();
    PartyGoOn();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void Paint(HDC dc, const RECT& cr) {
    g_hits.clear();
    SetBkMode(dc, TRANSPARENT);
    if (g_screen == kSplash) {
        PaintSplash(dc, cr);
        return;
    }
    Fill(dc, cr, kBg);
    if (g_screen == kGames) PaintGames(dc, cr);
    if (g_screen == kJoin) PaintJoin(dc, cr);
    if (g_screen == kHost) PaintHost(dc, cr);
    if (g_screen == kSettings) PaintSettings(dc, cr);
    if (g_screen == kMac) PaintMac(dc, cr);
    if (g_screen == kPartyTab) partyui::Paint(dc, PartyArea(cr));
    PaintBand(dc, cr);  // last: the games grid scrolls under it
    if (g_screen == kGames || g_screen == kHost || g_screen == kPartyTab) {
        std::wstring foot = L"twofly v" + W(TWOFLY_VERSION) + (g_screen == kPartyTab ? L"" : L"  ·  " + g_folder);
        if (g_startupUpdate) foot += L"  ·  updates...";
        else if (!g_updateMsg.empty()) foot += L"  ·  " + W(g_updateMsg);
        if (!g_status.empty()) foot = W(g_status);
        if (!MoveLine().empty()) foot = WithMove(W(g_status));
        if (g_screen == kGames) Fill(dc, Rc(0, cr.bottom - S(32), cr.right, cr.bottom), kBg);  // cards scroll under it
        int right = cr.right - S(20);
        if (g_screen == kGames && !(g_games.empty() && g_offers.empty()))
            right = PaintLinkEntry(dc, 0, cr.bottom - S(27), right) - S(16);
        Text(dc, foot, Rc(S(20), cr.bottom - S(28), right, cr.bottom - S(6)), g_fSmall, kMuted,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    if (g_screen == kMac)
        Text(dc, MoveLine(), Rc(S(20), cr.bottom - S(22), cr.right - S(220), cr.bottom - S(4)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (g_screen == kSettings || g_screen == kMac)
        Text(dc, L"twofly v" + W(TWOFLY_VERSION), Rc(S(20), cr.bottom - S(22), cr.right - S(20), cr.bottom - S(4)),
             g_fSmall, kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

// ---------------------------------------------------------------- window

void Go(Screen s) {
    g_editRules = false;
    g_screen = s;
    g_scroll = 0;
    if (s == kJoin && !g_steamProc) StartSteam();
    if ((s == kJoin || s == kPartyTab) && !g_scanning && g_servers.empty() && g_scanId == 0) ScanServers();
    LayoutControls();
    if (s == kPartyTab) partyui::Opened();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// A game has left the bar.
void AfterRun(const Running& r) {
    if (!Playing()) {
        g_gameRunning = false;
        KillTimer(g_wnd, 2);
        if (!g_steamProc) StartSteam();
    }
    g_status = "Done with " + util::N(r.name) + ". Welcome back!";
    ReadVersionsAsync({r.game});  // it may have updated itself
    LayoutControls();             // the bar is gone, or names another game
    PartyRuns();
}

// Check on a card: the local version and GitHub's newest for this game only, also when GitHub answered in the last 15
// minutes. Says the result on the status line. Never starts an update: when one is ready, VersionLine draws UPDATE on
// the card in its place, so it can be installed right away without restarting TwoFly.
constexpr ULONGLONG kCheckOnePause = 5000;

void CheckOne(int i) {
    if (i < 0 || i >= (int)g_games.size() || !g_games[i].profile) return;
    const std::wstring exe = g_games[i].exe;
    const ULONGLONG now = GetTickCount64();
    if (g_checkingOne.count(exe) || g_checkOneAgain[exe] > now) return;
    g_keptBecause.erase(Key(exe));
    g_checkingOne.insert(exe);
    g_checkOneAgain[exe] = now + kCheckOnePause;
    g_status = "Checking " + util::N(g_games[i].name) + "...";
    if (!ReadVersionsAsync({i}, false, true)) {
        g_checkingOne.erase(exe);
        g_status = util::N(g_games[i].name) + " is busy: check again when it is done";
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// What Check on a card found, for the status line.
std::string CheckOneResult(const games::Game& g, releases::Answer answer) {
    const std::string name = util::N(g.name);
    using releases::Answer;
    if (answer == Answer::Offline) return name + ": no connection";
    if (answer == Answer::Failed) return name + ": GitHub gave no usable answer";
    if (answer == Answer::Limited) return name + ": GitHub asks to wait a moment, try again in a few minutes";
    if (g.latestVersion.empty()) return name + ": no release yet";
    if (games::Outdated(g)) {
        std::string out = name + ": version " + g.latestVersion + " is out (you have " + g.localVersion + ")";
        if (g.updateBlock.empty()) return out + ", press UPDATE to install it";
        if (g.profile && g.profile->selfUpdating &&
            !(g.profile->updateArgs && g.profile->updateArgs[0]))
            return out + "; the game updates itself when you press PLAY";
        return out + "; TwoFly cannot install it here: " + g.updateBlock;
    }
    if (g.localVersion.empty()) return name + ": the newest version is " + g.latestVersion;
    return name + " is up to date (" + g.localVersion + ")";
}

void DoAction(const Hit& h, bool dbl) {
    switch (h.action) {
        case kAccept: Go(kGames); break;
        case kTabGames: Go(kGames); break;
        case kTabJoin: Go(kJoin); break;
        case kTabHost: Go(kHost); break;
        case kTabParty:
        case kHostBack: Go(kPartyTab); break;
        case kParty: partyui::Act(h.arg); break;
        case kPartyKeys:
            if (g_hostPick >= 0 && g_games[g_hostPick].profile) KeysDialog(g_games[g_hostPick].profile->id);
            break;
        case kHostOwn:
            g_hostOwn = !g_hostOwn;
            LayoutControls();
            break;
        case kTabMac:
            Go(kMac);
            MacRefresh(false);
            break;
        case kMacRefresh: MacRefresh(true); break;
        case kMacInstall:
        case kMacUndo:
            if (h.arg >= 0 && h.arg < (int)g_mac.items.size()) {
                const mac::Item& it = g_mac.items[h.arg];
                MacDo(h.action == kMacInstall ? "install" : it.status == "remove_pending" ? "keep" : "undo", it.id, false);
            }
            break;
        case kTabSettings:
            Go(kSettings);
            if (g_latest.empty() && !g_startupUpdate) StartCheck();
            AskOwnNotes();
            break;
        case kPlay: {
            const games::Game& g = g_games[h.arg];
            const bool swat = g.profile && g.profile->id == std::string("swat4") && g.plain == games::Plain::No;
            StartGame(h.arg, games::PlayArgs(g), {}, swat ? "Playing the expansion" : "Playing");
            break;
        }
        case kSettingsGame: {  // the second button: the game's own pre-launcher, or the original SWAT 4
            const games::Profile* p = g_games[h.arg].profile;
            std::wstring exe, args, label;
            games::Env env;
            games::Second(g_games[h.arg], &exe, &args, &label, &env);
            StartGame(h.arg, args, env, !p ? "Started" : !args.empty() ? "Playing the original" : "Settings", exe);
            break;
        }
        case kUpdateGame: UpdateGame(h.arg); break;
        case kDeleteGame: DeleteGame(h.arg); break;
        case kCheckGames: CheckGames(); break;
        case kCheckOne: CheckOne(h.arg); break;
        case kNotes: ShowNotes(h.arg); break;
        case kOwnNotes: ShowOwnNotes(); break;
        case kOpenGames: {
            const std::wstring dir = g_folder + L"\\Games";
            const int e = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            if (e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS)
                g_status = "Windows does not let TwoFly make a Games folder here (error " + std::to_string(e) + ")";
            else if (Env(L"TWOFLY_TESTMODE") == L"1")
                util::Log("test: would open " + util::N(dir));
            else
                ShellExecuteW(g_wnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case kHideRun:
            for (auto& r : g_runs)
                if ((int)r.id == h.arg) {
                    r.hidden = true;
                    util::Log("running: " + util::N(r.name) + " #" + std::to_string(r.id) + ": taken off the bar by the user");
                    AfterRun(r);
                    break;
                }
            break;
        case kModInstall:
        case kModRemove: ModButton(h.arg, h.action); break;
        case kFilter:
            g_filter = h.arg;
            g_scroll = 0;
            ShowSearch();
            SaveJoinPrefs();
            break;
        case kSource:
            g_source = h.arg;
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kSortCol: {
            join::State& s = JoinState();
            if (s.sort == h.arg) s.desc = !s.desc;
            else s.sort = (join::Col)h.arg, s.desc = h.arg == join::kPlayers;  // most players first
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        }
        case kFilterMenu: {
            const join::Column* c = JoinView().Find((join::Col)h.arg);
            std::string pick;
            if (c && PickFromMenu(h.r, *c, JoinState().pick[c->col], &pick)) {
                join::SetFilter(JoinView(), &JoinState(), join::ColKey(c->col), pick);
                g_scroll = 0;
                SaveJoinPrefs();
            }
            break;
        }
        case kToggle:
            JoinState().toggles ^= h.arg;
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kClearFilters:
            JoinState().ClearFilters();
            ShowSearch();
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kRow:
            if (h.arg >= 0 && h.arg < (int)g_view.size()) g_selId = RowId(g_view[h.arg]);
            if (dbl) JoinSelected();
            break;
        case kJoinBtn: JoinSelected(); break;
        case kRefresh:
            g_status.clear();
            RefreshSteam();
            ScanServers();
            break;
        case kFavBtn:
            if (const Row* r = Selected()) ToggleFav(Row(*r));
            break;
        case kAddrBtn: AddressDialog(); break;
        case kHostPick:
            g_hostPick = h.arg;
            LayoutControls();
            break;
        case kHostRules:
            if (!g_rules.empty()) g_editRules = !g_editRules;
            LayoutControls();
            break;
        case kRuleReset:
            if (g_editRules) for (size_t i = 0; i < g_rules.size(); ++i) SaveRule(i, true);
            break;
        case kHardcore:
            if (!g_rules.empty() && g_rules.front().key == "scr_hardcore") {
                SendMessageW(g_hXCombo[0], CB_SETCURSEL, !SendMessageW(g_hXCombo[0], CB_GETCURSEL, 0, 0), 0);
                SaveRule(0);
            }
            break;
        case kHostGo: HostGo(h.arg); break;
        case kCheckUpdate:
            StartCheck();
            AskOwnNotes();
            break;
        case kDoUpdate: StartUpdate(true); break;
        case kLogPick: PickLogFolder(); break;
        case kLogDefault:
            util::SetLogDir(L"");
            break;
        case kLogOpen: ShellExecuteW(g_wnd, L"open", util::LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kFpsToggle:
            g_showFps = !g_showFps;
            util::IniSet(L"twofly.ini", L"twofly", L"showfps", g_showFps ? L"1" : L"0");
            fps::SetEnabled(g_showFps);
            if (g_showFps && !g_runs.empty()) SetTimer(g_wnd, kTimerFps, 500, nullptr);
            if (!g_showFps) KillTimer(g_wnd, kTimerFps);
            g_status = g_showFps ? "In-game FPS counter on" : "In-game FPS counter off";
            break;
        case kGamesView:
            if (g_gamesList != (h.arg == 1)) {
                g_gamesList = h.arg == 1;
                util::IniSet(L"twofly.ini", L"games", L"view", g_gamesList ? L"list" : L"tiles");
                g_scroll = 0;
                g_status = g_gamesList ? "Games: list view" : "Games: tiles view";
                InvalidateRect(g_wnd, nullptr, FALSE);
            }
            break;
        case kSend: SendFeedback(); break;
        case kLocPick: PickLocation(); break;
        case kLocRest: ChangeLocation(location::Folder()); break;
        case kLocCancel:
            if (location::MacOn()) location::SendMac("cancel");
            else location::Cancel();
            break;
        case kLocOpen: {
            if (location::MacOn()) {
                location::SendMac("open");
                break;
            }
            const std::wstring dir = location::Folder();
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            if (Env(L"TWOFLY_TESTMODE") == L"1") util::Log("test: would open " + util::N(dir));
            else if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) SayLocation("This folder is not there now.", true);
            else ShellExecuteW(g_wnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case kDlGet:
        case kDlPause:
        case kDlCancel: {
            const std::string id = g_offerIds[h.arg];
            g_status.clear();
            if (h.action == kDlGet && !download::Get(id)) g_status = "Another TwoFly window is downloading already";
            if (h.action == kDlPause) download::Pause(id);
            if (h.action == kDlCancel) {
                auto it = std::find_if(g_offers.begin(), g_offers.end(), [&](const download::Item& x) { return x.id == id; });
                const bool ask = it != g_offers.end() && it->done > 0 && Env(L"TWOFLY_TESTMODE") != L"1";
                if (!ask || AskYesNo(L"Stop downloading " + it->name + L"?\n\nWhat is here already (" + SizeText(it->done) +
                                         L") will be deleted.", L"TwoFly", MB_ICONQUESTION))
                    download::Cancel(id);
            }
            RefreshOffers();
            break;
        }
        case kLinkEdit:
            LinkDialog();
            RefreshOffers();
            partyui::Opened();  // with a link there is a LAN PARTY
            break;
        case kLinkRemove:
            if (!download::Unfinished() || Env(L"TWOFLY_TESTMODE") == L"1" ||
                AskYesNo(L"Remove the download link?\n\nDownloads that are not finished will be deleted.", L"TwoFly", MB_ICONQUESTION))
                download::RemoveLink();
            RefreshOffers();
            partyui::Opened();
            break;
        default: break;
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// The trash cans on the screen, for the tests: the exe and where it is.
std::string TrashDump() {
    std::string dump;
    for (const auto& h : g_hits)
        if (h.action == kDeleteGame)
            dump += "trash|" + util::N(g_games[h.arg].exe) + "|" + std::to_string(h.r.left) + "|" + std::to_string(h.r.top) + "|" + std::to_string(h.r.right) + "|" + std::to_string(h.r.bottom) + "\n";
    return dump;
}

// dialog: that window as Windows draws it, instead of TwoFly's own.
void SaveScreenshot(const std::wstring& path, HWND dialog = nullptr) {
    RECT cr;
    GetClientRect(g_wnd, &cr);
    if (dialog) {
        GetWindowRect(dialog, &cr);
        cr = {0, 0, cr.right - cr.left, cr.bottom - cr.top};
    }
    HDC wdc = GetDC(g_wnd);
    HDC m = CreateCompatibleDC(wdc);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = cr.right;
    bi.bmiHeader.biHeight = cr.bottom;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(m, bmp);
    if (dialog) PrintWindow(dialog, m, 0);
    else Paint(m, cr);
    // the native controls (host form, SETTINGS) on top, as on screen
    for (HWND c = dialog ? nullptr : GetWindow(g_wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        if (!IsWindowVisible(c)) continue;
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(nullptr, g_wnd, (POINT*)&r, 2);
        HDC cdc = CreateCompatibleDC(wdc);
        HBITMAP cb = CreateCompatibleBitmap(wdc, r.right - r.left, r.bottom - r.top);
        HGDIOBJ co = SelectObject(cdc, cb);
        SendMessageW(c, WM_PRINT, (WPARAM)cdc, PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        BitBlt(m, r.left, r.top, r.right - r.left, r.bottom - r.top, cdc, 0, 0, SRCCOPY);
        SelectObject(cdc, co);
        DeleteObject(cb);
        DeleteDC(cdc);
    }
    GdiFlush();
    int stride = ((cr.right * 3 + 3) & ~3);
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader;
    fh.bfSize = fh.bfOffBits + stride * cr.bottom;
    std::string out((const char*)&fh, sizeof fh);
    out.append((const char*)&bi.bmiHeader, sizeof bi.bmiHeader);
    out.append((const char*)bits, stride * cr.bottom);
    util::WriteFile(path, out);
    if (g_screen == kJoin && !dialog) {  // the list as text, for checks: columns, "N of M", every row
        std::string list;
        for (const auto& c : JoinView().columns)
            if (!g_unsent.count(c.col)) list += std::string(join::ColKey(c.col)) + "\t";
        list += "\n" + std::to_string(g_view.size()) + " of " + std::to_string(g_total) + "\n";
        for (const auto& r : g_view) {
            for (const auto& c : JoinView().columns)
                if (!g_unsent.count(c.col)) list += join::Value(r, c.col) + "\t";
            list += "\n";
        }
        const std::string note = MacReminder();
        if (!note.empty()) list += "reminder|" + note + "\n";
        util::WriteFile(path + L".txt", list);
    }
    if (g_screen == kPartyTab && !dialog && Env(L"TWOFLY_TESTMODE") == L"1") util::WriteFile(path + L".txt", partyui::Dump() + "status|" + g_status + "\n");
    if (g_screen == kHost && !dialog && !g_macOn && Env(L"TWOFLY_TESTMODE") == L"1") {
        std::string dump = "host|" + (g_hostPick >= 0 ? util::N(g_games[g_hostPick].name) : std::string()) + "|" + (HostsForParty() ? "party" : "own") + "\n";
        for (const auto& f : HostRows())
            if (f.on) dump += "field|" + util::N(f.label) + "\n";
        for (size_t i = 0; i < g_rules.size(); ++i)
            dump += "rule|" + util::N(g_rules[i].label) + "|" + util::N(GetText(g_hXCombo[i])) + "\n";
        util::WriteFile(path + L".txt", dump + "status|" + g_status + "\n");
    }
    if (g_screen == kSettings && !dialog && Env(L"TWOFLY_TESTMODE") == L"1") {  // for the tests
        const LocationLook l = LocationNow();
        util::WriteFile(path + L".txt", util::N(L"location|" + l.path + L"|" + (l.moving ? L"moving " + std::to_wstring(l.percent) : L"") + L"|" + l.message + L"|" + l.rest) + "\n");
    }
    // the cards as text, for the tests
    if (g_screen == kGames && !dialog && (download::HasLink() || GetEnvironmentVariableW(L"TWOFLY_TEST_MOVE", nullptr, 0) || GetEnvironmentVariableW(L"TWOFLY_TEST_DELETE", nullptr, 0))) {
        std::string dump;
        for (size_t i = 0; i < g_games.size(); ++i) {
            COLORREF c;
            HFONT f;
            dump += "game|" + util::N(g_games[i].name) + "|" + util::N(GameStatus((int)i, c, f)) + "|" +
                    (Locked(g_games[i]) ? "wait" : "play") + (WantsUpdate(g_games[i]) && !IsSettling(g_games[i]) ? "+update" : "") + "\n";
        }
        for (const auto& it : g_offers) {
            const OfferLook l = LookOf(it);
            dump += "offer|" + it.id + "|" + util::N(it.name) + "|" + util::N(l.info) + "|" + util::N(l.status) + "\n";
        }
        if (GetEnvironmentVariableW(L"TWOFLY_TEST_DELETE", nullptr, 0)) dump += TrashDump();
        util::WriteFile(path + L".txt", dump + "status|" + g_status + "\n" + (MoveLine().empty() ? "" : "move|" + util::N(MoveLine()) + "\n"));
    }
    if (g_macOn && !dialog && (g_screen == kHost || g_screen == kGames)) {  // CI on the Mac reads these
        const std::string note = g_screen == kHost ? MacReminder() : std::string();  // never on GAMES
        std::string dump = util::N(TabName(g_screen)) + "\n" + (note.empty() ? "" : "reminder|" + note + "\n");
        // GamesMac: the bar and the route of each card (mac = PLAY goes through the Mac helper)
        int count = 0;
        if (const Running* run = Playing(&count)) dump += "bar|" + util::N(BarText(*run, count)) + "\n";
        if (g_screen == kGames)
            for (size_t i = 0; i < g_games.size(); ++i)
                dump += "card|" + util::N(g_games[i].name) + "|" + (MacRoute((int)i) ? "mac" : "windows") + "|v" +
                        g_games[i].localVersion + (Locked(g_games[i]) ? "|wait" : "") + "\n";
        if (g_screen == kGames)
            for (const auto& it : g_offers) dump += "offer|" + it.id + "\n";
        if (GetEnvironmentVariableW(L"TWOFLY_TEST_DELETE", nullptr, 0)) dump += TrashDump();
        if (!g_status.empty()) dump += "status|" + g_status + "\n";  // the line at the bottom (e.g. why a start failed)
        util::WriteFile(path + L".txt", dump);
    }
    if (g_screen == kMac && !dialog) util::WriteFile(path + L".txt", mac::Dump(g_mac, g_mac.alive && !g_macBusy));
    SelectObject(m, old);
    DeleteObject(bmp);
    DeleteDC(m);
    ReleaseDC(g_wnd, wdc);
}

void CreateControls() {
    auto make = [](const wchar_t* cls, DWORD style, int id) {
        HWND h = CreateWindowExW(0, cls, L"", WS_CHILD | WS_TABSTOP | style, 0, 0, 10, 10, g_wnd, (HMENU)(INT_PTR)id,
                                 g_inst, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)g_fBody, TRUE);
        if (std::wstring(cls) == L"COMBOBOX") SetWindowTheme(h, L"DarkMode_CFD", nullptr);
        return h;
    };
    g_hName = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_H_NAME);
    SendMessageW(g_hName, EM_LIMITTEXT, 40, 0);
    g_hMap = make(L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL, IDC_H_MAP);
    g_hType = make(L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL, IDC_H_TYPE);
    g_hMax = make(L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL, IDC_H_MAX);
    g_hPass = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_H_PASS);
    SendMessageW(g_hPass, EM_LIMITTEXT, 30, 0);
    g_hWho = make(L"COMBOBOX", CBS_DROPDOWNLIST, IDC_H_WHO);
    g_hNet = make(L"COMBOBOX", CBS_DROPDOWNLIST, IDC_H_NET);
    for (int i = 0; i < kExtras; ++i) {
        g_hXCombo[i] = make(L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL, IDC_H_XCOMBO + i);
        g_hXEdit[i] = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_H_XEDIT + i);
    }
    g_sGame = make(L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL, IDC_S_GAME);
    g_sMsg = make(L"EDIT", WS_BORDER | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL, IDC_S_MSG);
    SendMessageW(g_sMsg, EM_LIMITTEXT, 1800, 0);
    g_sLogs = make(L"BUTTON", BS_AUTOCHECKBOX, IDC_S_LOGS);
    SetWindowTextW(g_sLogs, L"Include logs");
    SetWindowTheme(g_sLogs, L"", L"");  // classic look, so WM_CTLCOLORSTATIC colours its text
    SendMessageW(g_sLogs, BM_SETCHECK, BST_CHECKED, 0);
    g_jSearch = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_J_SEARCH);
    SendMessageW(g_jSearch, EM_LIMITTEXT, 40, 0);
    g_hSearch = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_H_SEARCH);
    SendMessageW(g_hSearch, EM_LIMITTEXT, 40, 0);
    SendMessageW(g_hSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search games");
}

void FillSettingsGames() {
    SendMessageW(g_sGame, CB_RESETCONTENT, 0, 0);
    g_sGameIndex.clear();
    SendMessageW(g_sGame, CB_ADDSTRING, 0, (LPARAM)L"TwoFly");
    g_sGameIndex.push_back(-1);
    for (size_t i = 0; i < g_games.size(); ++i)
        if (g_games[i].profile) {
            SendMessageW(g_sGame, CB_ADDSTRING, 0, (LPARAM)g_games[i].name.c_str());
            g_sGameIndex.push_back((int)i);
        }
    SendMessageW(g_sGame, CB_SETCURSEL, 0, 0);
}

// Background tests (TWOFLY_TESTMODE=1): TWOFLY_TEST_DOWNLOAD=<step>;<step>... presses the buttons of the download cards,
// one after the other: get:<id> (once it is offered), pause:<id>@<percent>, resume:<id>, cancel:<id>@<percent>, and
// removelink. TWOFLY_TEST_LINKDIALOG opens the link dialog (LinkDialog).
void TestDownloads() {
    static size_t next = 0;
    static bool dialog = false;
    if (!dialog) {
        dialog = true;
        if (!Env(L"TWOFLY_TEST_LINKDIALOG").empty()) return DoAction(Hit{{}, kLinkEdit, 0}, false);
    }
    const auto steps = Split(util::N(Env(L"TWOFLY_TEST_DOWNLOAD")), ';');
    if (next >= steps.size() || steps[next].empty()) return (void)KillTimer(g_wnd, kTimerTestDownload);
    const auto step = Split(steps[next], ':');
    if (step[0] == "removelink") return ++next, DoAction(Hit{{}, kLinkRemove, 0}, false);
    if (step.size() < 2) return;
    const auto at = Split(step[1], '@');
    for (const auto& it : g_offers) {
        using download::State;
        if (it.id != at[0] || (at.size() > 1 && it.percent < std::atoi(at[1].c_str()))) continue;
        const bool loading = it.state == State::Loading || it.state == State::Offline;
        if (step[0] == "get" ? it.state != State::Available : step[0] == "resume" ? it.state != State::Paused : !loading) continue;
        ++next;
        util::Log("test: " + steps[next - 1]);
        return DoAction(Hit{{}, step[0] == "pause" ? kDlPause : step[0] == "cancel" ? kDlCancel : kDlGet, OfferArg(it.id)}, false);
    }
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT cr;
            GetClientRect(h, &cr);
            HDC m = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
            HGDIOBJ old = SelectObject(m, bmp);
            Paint(m, cr);
            BitBlt(dc, 0, 0, cr.right, cr.bottom, m, 0, 0, SRCCOPY);
            SelectObject(m, old);
            DeleteObject(bmp);
            DeleteDC(m);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_GETDLGCODE: return DLGC_WANTARROWS;  // for the lists, when no field has the focus
        case WM_PARTY:
            partyui::Changed((unsigned)wp);
            PartyOfferKeys();
            PartyManageKeys();
            PartyGoOn();
            return 0;
        case WM_PARTYHOST: PartyHostAnswer(*std::unique_ptr<PartyAnswer>((PartyAnswer*)lp)); return 0;
        case WM_COMMAND:
            if (!lp && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {  // Enter and Esc, by IsDialogMessage
                if (LOWORD(wp) == IDOK && g_screen == kSplash) DoAction(Hit{{}, kAccept, 0}, false);
                if (LOWORD(wp) == IDOK && g_screen == kJoin && GetFocus() == h) DoAction(Hit{{}, kJoinBtn, 0}, false);
                if (LOWORD(wp) == IDCANCEL && g_screen == kHost) {
                    if (g_editRules) DoAction(Hit{{}, kHostRules, 0}, false);
                    else Go(kPartyTab);
                }
                else if (g_screen == kPartyTab) LOWORD(wp) == IDOK ? partyui::Enter(GetFocus()) : partyui::Escape();
                return 0;
            }
            if (partyui::Command(LOWORD(wp), HIWORD(wp))) return 0;
            if (LOWORD(wp) == IDC_H_SEARCH && HIWORD(wp) == EN_CHANGE) {
                wchar_t buf[64];
                GetWindowTextW(g_hSearch, buf, 64);
                if (g_hostSearch != buf) {
                    g_hostSearch = buf;
                    g_hostScroll = 0;
                    LayoutControls();
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            if (LOWORD(wp) == IDC_J_SEARCH && HIWORD(wp) == EN_CHANGE) {
                wchar_t buf[64];
                GetWindowTextW(g_jSearch, buf, 64);
                if (JoinState().search != buf) {
                    JoinState().search = buf;
                    g_scroll = 0;
                    SaveJoinPrefs();
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            if (g_editRules && HIWORD(wp) == CBN_SELCHANGE && LOWORD(wp) >= IDC_H_XCOMBO &&
                LOWORD(wp) < IDC_H_XCOMBO + g_rules.size()) {
                SaveRule(LOWORD(wp) - IDC_H_XCOMBO);
                return 0;
            }
            if (LOWORD(wp) == IDC_H_TYPE && HIWORD(wp) == CBN_SELCHANGE) {
                LoadHostRules();
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if ((LOWORD(wp) == IDC_H_NET || LOWORD(wp) == IDC_H_WHO) && HIWORD(wp) == CBN_SELCHANGE) {
                if (const games::HostForm* f = CurrentForm()) {
                    static int lastWho = 0;
                    int i = (int)SendMessageW(g_hWho, CB_GETCURSEL, 0, 0);
                    if (i >= 0 && i < (int)f->whos.size() && !f->whos[i].ok)  // e.g. invite-only: not yet
                        SendMessageW(g_hWho, CB_SETCURSEL, lastWho < (int)f->whos.size() ? lastWho : 0, 0);
                    else if (i >= 0)
                        lastWho = i;
                    UpdateNetControls();
                    SaveNetChoice();
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            break;
        case WM_SIZE:
            if (g_hName) LayoutControls();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, kText);
            SetBkColor(dc, kEdit);
            return (LRESULT)g_brEdit;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, kText);
            SetBkColor(dc, kBg);
            return (LRESULT)g_brBg;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            SetFocus(h);
            POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
            if (g_screen == kPartyTab && partyui::Down(p)) {
                SetCapture(h);
                return 0;
            }
            if (g_screen == kHost && g_hostScrollMax > 0 && PtInRect(&g_hostTrack, p)) {
                g_hostDrag = true;
                g_hostGrab = PtInRect(&g_hostThumb, p) ? p.y - g_hostThumb.top : (g_hostThumb.bottom - g_hostThumb.top) / 2;
                DragHostScroll(p.y);
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (g_screen == kJoin && g_joinScrollMax > 0 && PtInRect(&g_joinTrack, p)) {
                g_joinDrag = true;
                g_joinGrab = PtInRect(&g_joinThumb, p) ? p.y - g_joinThumb.top : (g_joinThumb.bottom - g_joinThumb.top) / 2;
                DragJoinScroll(p.y);
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (g_screen == kGames && g_gamesScrollMax > 0 && PtInRect(&g_gamesTrack, p)) {
                g_scrollDrag = true;
                g_scrollGrab = PtInRect(&g_gamesThumb, p) ? p.y - g_gamesThumb.top : (g_gamesThumb.bottom - g_gamesThumb.top) / 2;
                DragGamesScroll(p.y);
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
                if (PtInRect(&it->r, p)) {
                    Hit hit = *it;
                    DoAction(hit, msg == WM_LBUTTONDBLCLK);
                    break;
                }
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
            if (g_screen == kPartyTab) {
                POINT at = p;
                ClientToScreen(h, &at);
                partyui::Menu(p, at);
            }
            for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
                if (it->action == kRow && PtInRect(&it->r, p)) {
                    if (it->arg >= 0 && it->arg < (int)g_view.size()) g_selId = RowId(g_view[it->arg]);
                    InvalidateRect(h, nullptr, FALSE);
                    UpdateWindow(h);
                    ClientToScreen(h, &p);
                    RowMenu(p);
                    break;
                }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (g_screen == kPartyTab && GetCapture() == h) partyui::Move({(short)LOWORD(lp), (short)HIWORD(lp)});
            if (g_scrollDrag && g_screen == kGames) {
                POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
                DragGamesScroll(p.y);
                InvalidateRect(h, nullptr, FALSE);
                UpdateWindow(h);
                return 0;
            }
            if (g_joinDrag && g_screen == kJoin) {
                POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
                DragJoinScroll(p.y);
                InvalidateRect(h, nullptr, FALSE);
                UpdateWindow(h);
                return 0;
            }
            if (g_hostDrag && g_screen == kHost) {
                POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
                DragHostScroll(p.y);
                InvalidateRect(h, nullptr, FALSE);
                UpdateWindow(h);
                return 0;
            }
            {
                const POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
                int hot = -1;
                for (const auto& hit : g_hits)
                    if (hit.action == kDeleteGame && PtInRect(&hit.r, p)) hot = hit.arg;
                if (hot != g_hotTrash) {
                    g_hotTrash = hot;
                    TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
                    if (hot >= 0) TrackMouseEvent(&t);
                    InvalidateRect(h, nullptr, FALSE);
                }
            }
            break;
        case WM_MOUSELEAVE:
            if (g_hotTrash >= 0) InvalidateRect(h, nullptr, FALSE);
            g_hotTrash = -1;
            break;
        case WM_LBUTTONUP:
            if (g_screen == kPartyTab && GetCapture() == h) ReleaseCapture();
            if (g_scrollDrag || g_joinDrag || g_hostDrag) {
                g_scrollDrag = false;
                g_joinDrag = false;
                g_hostDrag = false;
                ReleaseCapture();
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            partyui::Up();
            g_scrollDrag = false;
            g_joinDrag = false;
            g_hostDrag = false;
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (HWND)wp == h) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(h, &p);
                bool hand = false;
                for (const auto& hit : g_hits) hand |= PtInRect(&hit.r, p) && hit.action != kRow;
                SetCursor(LoadCursor(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEWHEEL: {
            int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
            if (g_screen == kJoin) g_scroll = std::max(0, std::min(g_joinScrollMax, g_scroll + d * 3));
            if (g_screen == kHost) g_hostScroll = std::max(0, std::min(g_hostScrollMax, g_hostScroll + d * 2));
            if (g_screen == kGames) g_scroll = std::max(0, std::min(g_gamesScrollMax, g_scroll + d * S(60)));
            if (g_screen == kPartyTab) {
                POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
                ScreenToClient(h, &p);
                partyui::Wheel(d * 3, p);
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (g_screen == kSplash && (wp == VK_RETURN || wp == VK_SPACE)) Go(kGames);
            if (g_screen == kPartyTab && wp == VK_F5) ScanServers();
            if (g_screen == kPartyTab) partyui::Key(wp);
            if (g_screen == kJoin && wp == VK_F5) DoAction(Hit{{}, kRefresh, 0}, false);
            if (g_screen == kGames && wp == VK_F5) DoAction(Hit{{}, kCheckGames, 0}, false);
            if (g_screen == kJoin && wp == VK_RETURN) JoinSelected();
            if (g_screen == kJoin && (wp == VK_DOWN || wp == VK_UP) && !g_view.empty()) {
                int cur = -1;
                for (size_t i = 0; i < g_view.size(); ++i)
                    if (RowId(g_view[i]) == g_selId) cur = (int)i;
                cur = std::max(0, std::min((int)g_view.size() - 1, cur + (wp == VK_DOWN ? 1 : -1)));
                g_selId = RowId(g_view[cur]);
                if (cur < g_scroll) g_scroll = cur;
                if (cur >= g_scroll + g_perPage) g_scroll = cur - g_perPage + 1;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_STEAMLINE: {
            std::unique_ptr<std::string> line((std::string*)lp);
            OnSteamLine(*line);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_SERVERROW: {
            std::unique_ptr<servers::Server> s((servers::Server*)lp);
            if (wp == g_scanId) OnServerRow(*s);
            // many rows arrive in a burst: repaint at most every 100 ms
            SetTimer(h, 3, 100, nullptr);
            return 0;
        }
        case WM_SERVERDONE: {
            std::unique_ptr<std::string> s((std::string*)lp);
            if (wp == g_scanId) {
                g_scanning = false;
                g_serverStatus = *s;
                util::Log("servers: " + *s);
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_VERSIONS: {
            std::unique_ptr<Versions> v((Versions*)lp);
            const games::Game& n = v->g;
            int i = IndexOfExe(n.exe), read = -1;
            if (v->last && v->answer != releases::Answer::Cached) g_check.problem = v->answer;
            if (v->round == g_check.round) {
                ++g_check.done;
                if (v->last) {
                    g_check.round = 0;
                    CheckDone();
                }
            }
            if (i >= 0 && !v->skipped && n.epoch == g_games[i].epoch) {  // else TwoFly changed the files in the meantime
                auto& g = g_games[i];
                bool news = !g.checked || g.localVersion != n.localVersion || g.latestVersion != n.latestVersion ||
                            g.updateBlock != n.updateBlock || g.plain != n.plain || g.note != n.note;
                g.noRelease = n.noRelease;
                g.asked = n.asked;
                g.localVersion = n.localVersion;
                g.latestVersion = n.latestVersion;
                g.updateBlock = n.updateBlock;
                g.name = n.name;
                g.plain = n.plain;
                g.note = n.note;
                if (g.plain != games::Plain::No) g.running = n.running;
                if (g.running) SetTimer(h, kTimerFolder, 6000, nullptr);
                g.checked = true;
                if (g_hostPick == i && !games::CanPlayOnline(g)) {  // it has no mod (any more)
                    g_hostPick = -1;
                    LayoutControls();
                }
                if (news && g_screen == kHost && g_hostPick < 0) LayoutControls();
                // the HOST form depends on the installed version (old exes get the old command lines)
                if (i == g_hostPick && g_formGame == g_hostPick && g_formFresh != FormKind(g)) {
                    g_formGame = -1;
                    LayoutControls();
                }
                if (news)
                    util::Log("version " + util::N(g.file) + ": local '" + n.localVersion + "', newest '" + n.latestVersion +
                              "'" + (n.updateBlock.empty() ? "" : ", cannot update: " + n.updateBlock) +
                              (n.plain == games::Plain::No ? ""
                                                           : std::string(", game folder: ") + games::PlainName(n.plain) +
                                                                 (n.note.empty() ? "" : " (" + n.note + ")")));
                if (!g_gameUpdating.count(i)) read = i;
            }
            AfterDownloads();
            PartyManageKeys();
            PartyGoOn(read);
            if (g_checkingOne.erase(n.exe)) {
                g_status = i >= 0 && !v->skipped ? CheckOneResult(g_games[i], v->answer)
                                                 : util::N(n.name) + " is busy: check again when it is done";
                util::Log("check " + util::N(n.file) + ": " + g_status);
            }
            // Background tests: TWOFLY_TEST_UPDATEGAME=<game id> presses UPDATE once all versions are known.
            static bool pressed = false;
            if (!pressed && std::all_of(g_games.begin(), g_games.end(), [](const games::Game& g) { return g.checked; })) {
                pressed = true;
                std::wstring id = Env(L"TWOFLY_TEST_UPDATEGAME");
                if (!id.empty()) UpdateGame(FindInstalled(util::N(id)));
                // TWOFLY_TEST_PLAY=<part of a path>;... presses PLAY on those cards, one second apart (dummy programs
                // only; TWOFLY_TEST_ANSWER=yes says yes to a second game, TWOFLY_TEST_NOJOB=1 starts without a job);
                // host:<part> and join:<part>@<address> press HOST (LAN) and JOIN (by address) instead.
                if (Env(L"TWOFLY_TESTMODE") == L"1" && !Env(L"TWOFLY_TEST_PLAY").empty()) SetTimer(h, kTimerTestPlay, 1000, nullptr);
                // TWOFLY_TEST_MOD=install:<game id> or remove:<game id> presses that button.
                auto mod = Split(util::N(Env(L"TWOFLY_TEST_MOD")), ':');
                if (mod.size() == 2) ModButton(FindCard(mod[1]), mod[0] == "remove" ? kModRemove : kModInstall);
                // TWOFLY_TEST_NOTES=<part of a path|twofly> opens What's new of that card (or of TwoFly itself).
                if (Env(L"TWOFLY_TESTMODE") == L"1" && !Env(L"TWOFLY_TEST_NOTES").empty()) SetTimer(h, kTimerTestNotes, 1500, nullptr);
                // TWOFLY_TEST_CHECKONE=<game id> presses Check on that card.
                if (Env(L"TWOFLY_TESTMODE") == L"1" && !Env(L"TWOFLY_TEST_CHECKONE").empty())
                    CheckOne(FindCard(util::N(Env(L"TWOFLY_TEST_CHECKONE"))));
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_DOWNLOAD:
            RefreshOffers();
            AfterDownloads();
            PartyGoOn();
            if (download::Active()) SetTimer(h, kTimerDownload, 500, nullptr);
            else KillTimer(h, kTimerDownload);
            if (download::List() == download::ListState::Offline) SetTimer(h, kTimerList, 30000, nullptr);
            else KillTimer(h, kTimerList);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_MACDONE:
            MacFinished((MacResult*)lp);
            return 0;
        case WM_GAMESMOVE:
            OnMove((location::Event*)lp);
            return 0;
        case WM_GAMEDELETED:
            g_deleted.reset((deletegame::Result*)lp);
            AfterDelete();
            return 0;
        case WM_MODPLAN:
            g_modPlans.emplace_back((ModPlan*)lp);
            AskModPlan();
            return 0;
        case WM_CLOSE:
            if (ModBusy() && !g_closeLater && g_modPlans.empty()) {
                g_closeLater = true;
                g_status = "TwoFly is still working on your game files, and closes when that is done";
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_FOLDER:  // copies come as a burst: one scan a moment later
            if (!g_folderTimer) SetTimer(h, kTimerFolder, 1000, nullptr);
            g_folderTimer = true;  // not again for every change, or a long copy would put the scan off
            return 0;
        case WM_SCANNED:
            g_rescanning = false;
            if (g_scanned) {  // the one that still waits
                ((Scanned*)lp)->full |= g_scanned->full;
                ((Scanned*)lp)->check |= g_scanned->check;
            }
            g_scanned.reset((Scanned*)lp);
            ApplyScan();
            if (g_rescanAgain) {
                g_rescanAgain = false;
                Rescan(false);
            }
            return 0;
        case WM_ACTIVATEAPP:  // back in TwoFly: look at once, the folder watch may have missed something
            if (wp && g_lastRescan && GetTickCount64() - g_lastRescan > 10000) Rescan(false);
            if (wp && g_screen == kPartyTab) partyui::Opened();  // what is on the screen is read now
            break;
        case WM_GAMEUPDPROG: {
            std::unique_ptr<GameUpd> u((GameUpd*)lp);
            int i = IndexOfExe(u->exe);
            if (i >= 0 && g_gameUpdating.count(i)) g_gameUpdating[i] = u->pct;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_GAMEUPDATED: {
            std::unique_ptr<GameUpd> u((GameUpd*)lp);
            int i = IndexOfExe(u->exe);
            if (i >= 0) {
                auto& g = g_games[i];
                g_gameUpdating.erase(i);
                ++g.epoch;  // what was read before or during the change is old
                if (g_closeLater && !ModBusy()) {
                    DestroyWindow(h);
                    return 0;
                }
                if (g.plain != games::Plain::No) {
                    ReadVersionsAsync({i});
                    if (!u->ok) {
                        ModFailed(i, u->msg);
                        return 0;
                    }
                    g.plain = games::Plain::Checking;
                    g_gameUpdErr.erase(i);
                    g_gameOp.erase(i);
                    g_status = util::N(g.name) + ": " + u->msg;
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                }
                if (IsSettling(g)) {
                    Settled(i, u->ok, (u->ok ? "update: " : "update failed: ") + u->msg);
                } else {
                    if (u->ok) g_gameUpdErr.erase(i);
                    else g_gameUpdErr[i] = u->msg;
                    g_status = util::N(g.name) + (u->ok ? ": " : ": update failed, ") + u->msg;
                }
                WIN32_FILE_ATTRIBUTE_DATA fa;
                if (GetFileAttributesExW(g.exe.c_str(), GetFileExInfoStandard, &fa))
                    g.size = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
                games::Parts(g.exe, &g.parts, &g.partsOnline, nullptr);
                PartyGoOn();
                ReadVersionsAsync({i});  // the card turns "Up to date" from the version the game now has
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_MACRUN: {  // GamesMac: how a game started through the Mac helper goes (gamesmac::Follow)
            std::unique_ptr<gamesmac::Update> u((gamesmac::Update*)lp);
            auto r = std::find_if(g_runs.begin(), g_runs.end(), [&](const Running& x) { return x.id == u->run; });
            if (r == g_runs.end()) return 0;
            util::Log("gamesmac: " + util::N(r->name) + " #" + std::to_string(r->id) + " (run " + u->id + "): " + u->state +
                      (u->text.empty() ? "" : ", " + u->text) + (u->message.empty() ? "" : ": " + u->message) +
                      (u->state == "exited" ? ", exit code " + std::to_string(u->code) : ""));
            if (u->state == "running") {
                r->starting = false;
                r->detail.clear();
            } else if (!gamesmac::Final(u->state) && u->state != "gone") {
                r->starting = true;
                if (!u->text.empty()) r->detail = W(u->text);
            } else {
                const bool started = !r->starting;  // it got as far as running
                const bool gone = u->state == "gone";
                const bool failed = u->state != "exited";
                const std::wstring name = r->name;
                r->playing = false;
                AfterRun(*r);  // the bar, the Steam worker, the versions (the launcher may have updated itself)
                g_runs.erase(std::find_if(g_runs.begin(), g_runs.end(), [&](const Running& x) { return x.id == u->run; }));
                if (g_runs.empty()) {
                    KillTimer(h, kTimerFps);
                    fps::Hide();
                }
                if (gone && started) {  // the helper went away while the game ran: it may still be open
                    g_status = "TwoFly lost track of " + util::N(name) + " (its Mac helper stopped): it may still be open";
                } else if (failed) {  // the helper's reason (also when the game stopped right after it was started)
                    const std::string why = u->message.empty() ? "see ~/Library/Logs/TwoFly/launcher.log" : u->message;
                    g_status = util::N(name) + " did not start: " + why;
                    if (Env(L"TWOFLY_TESTMODE") != L"1")
                        MessageBoxW(g_wnd, (name + L" did not start on this Mac.\n\n" + W(why)).c_str(), L"TwoFly",
                                    MB_OK | MB_ICONINFORMATION);
                }
            }
            InvalidateRect(h, nullptr, FALSE);
            MacShot(u->state);
            return 0;
        }
        case WM_GAMESTATE: {
            auto r = std::find_if(g_runs.begin(), g_runs.end(), [&](const Running& x) { return x.id == (unsigned)wp; });
            if (r == g_runs.end()) return 0;
            if (lp == running::kPlaying) {
                r->playing = true;
                if (!r->hidden) g_gameRunning = true, SetTimer(h, 2, 1000, nullptr);
                LayoutControls();
            } else if (lp == running::kOver) {
                r->playing = false;
                AfterRun(*r);
            } else {
                const int game = r->game;
                g_runs.erase(r);
                if (g_runs.empty()) {
                    KillTimer(h, kTimerFps);
                    fps::Hide();
                }
                ReadVersionsAsync({game});
            }
            PartyRuns();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_UPDATED: {
            std::unique_ptr<std::string> s((std::string*)lp);
            g_updating = false;
            g_startupUpdate = false;
            g_updateMsg = *s;
            if (!update::LatestVersion().empty()) g_latest = update::LatestVersion();
            if ((update::Result)wp == update::Result::Restarting) {
                DestroyWindow(h);
                return 0;
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_CHECKED: {
            std::unique_ptr<std::string> s((std::string*)lp);
            g_checking = false;
            if (wp) {
                g_latest = *s;
                g_updateMsg = games::CompareVersions(g_latest, TWOFLY_VERSION) > 0 ? "there is a new version"
                                                                                  : "you have the newest version";
            } else {
                g_updateMsg = "no connection";
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_FEEDBACK: {
            std::unique_ptr<std::string> s((std::string*)lp);
            g_sending = false;
            g_sendMsg = wp ? "Sent. Thank you!" : "Not sent: " + *s;
            if (wp) SetWindowTextW(g_sMsg, L"");
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_DPICHANGED: {
            g_scale = HIWORD(wp) / 96.0;
            MakeFonts();
            RECT* r = (RECT*)lp;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mm = (MINMAXINFO*)lp;
            mm->ptMinTrackSize = {S(900), S(600)};
            return 0;
        }
        case WM_TIMER:
            if (wp == 1) {
                KillTimer(h, 1);
                wchar_t buf[MAX_PATH];
                if (GetEnvironmentVariableW(L"TWOFLY_SCREENSHOT", buf, MAX_PATH)) {
                    SaveScreenshot(buf);
                    if (g_readDlg) {
                        SaveScreenshot(buf + std::wstring(L".dialog.bmp"), g_readDlg);
                        util::WriteFile(buf + std::wstring(L".dialog.txt"), util::N(GetText(GetDlgItem(g_readDlg, 12))));
                    }
                }
                DestroyWindow(h);
            }
            if (wp == 2) PartyRuns(), InvalidateRect(h, nullptr, FALSE);  // the running time in the bar
            if (wp == kTimerParty) PartyTick();
            if (wp == kTimerPartyKey) KillTimer(h, kTimerPartyKey), PartyGoOn();
            if (wp == kTimerFps && g_showFps) fps::Tick(RunRoots());
            if (wp == kTimerHourly) Rescan(true);
            if (wp == kTimerMac) MacTick(), LookAtMacs();
            if (wp == kTimerDownload) {
                RefreshOffers();
                if (g_screen == kGames || g_screen == kPartyTab) InvalidateRect(h, nullptr, FALSE);
            }
            if (wp == kTimerList) download::Refresh();
            if (wp == kTimerMove) InvalidateRect(h, nullptr, FALSE);  // how far it is
            if (wp == kTimerTestMove) TestMove();
            if (wp == kTimerTestDelete) TestDelete();
            if (wp == kTimerDeleted) {
                KillTimer(h, kTimerDeleted);
                AfterDelete();
            }
            if (wp == kTimerTestDownload) TestDownloads();
            if (wp == kTimerMacTest) {  // TWOFLY_MAC_TEST_ACTION=[!]<install|undo|keep|refresh> [item], once
                KillTimer(h, kTimerMacTest);
                std::string a = util::N(Env(L"TWOFLY_MAC_TEST_ACTION"));
                const bool force = !a.empty() && a[0] == '!';
                if (force) a.erase(0, 1);
                size_t sp = a.find(' ');
                const std::string verb = a.substr(0, sp), item = sp == std::string::npos ? "" : a.substr(sp + 1);
                if (verb == "refresh") MacRefresh(true);
                else MacDo(verb, item, force);
            }
            if (wp == kTimerCheck) {  // the seconds on the button, and then the end of GitHub's limit
                if (!CheckWait()) {
                    if (releases::LimitedUntil()) SetTimer(h, kTimerCheck, 30000, nullptr);
                    else KillTimer(h, kTimerCheck);
                }
                if (g_screen == kGames) InvalidateRect(h, nullptr, FALSE);
            }
            if (wp == kTimerFolder) {
                KillTimer(h, kTimerFolder);
                g_folderTimer = false;
                Rescan(false);
            }
            if (wp == kTimerTestPlay) {
                static size_t next = 0;
                auto parts = Split(util::N(Env(L"TWOFLY_TEST_PLAY")), ';');
                if (next >= parts.size()) return KillTimer(h, kTimerTestPlay), 0;
                // <part> presses PLAY; host:<part> presses HOST with LAN test values; join:<part>@<address> joins that
                // address (the HOST and JOIN buttons' own code paths, without their forms)
                std::wstring part = W(parts[next++]), what = L"play", address;
                if (part.rfind(L"host:", 0) == 0) what = L"host", part = part.substr(5);
                else if (part.rfind(L"join:", 0) == 0) {
                    what = L"join", part = part.substr(5);
                    const size_t at = part.find(L'@');
                    if (at != std::wstring::npos) address = part.substr(at + 1), part = part.substr(0, at);
                }
                for (size_t i = 0; i < g_games.size(); ++i)
                    if (StrStrIW(g_games[i].exe.c_str(), part.c_str())) {
                        if (what == L"host" && g_games[i].profile) {
                            std::wstring args;
                            games::Env env;
                            games::HostCommand(g_games[i], {{"net", L"lan"}, {"who", L"all"}, {"name", L"TwoFly test"},
                                                            {"map", L"mp_toujane"}, {"type", L"dm"}, {"max", L"8"}}, &args, &env);
                            StartGame((int)i, args, env, "Hosting");
                        } else if (what == L"join" && g_games[i].profile) {
                            JoinAddress(g_games[i].profile->id, util::N(address), "", false);
                        } else {
                            DoAction(Hit{{}, g_games[i].profile ? kPlay : kSettingsGame, (int)i}, false);
                        }
                        break;
                    }
            }
            if (wp == kTimerTestNotes) {
                KillTimer(h, kTimerTestNotes);
                const std::wstring part = Env(L"TWOFLY_TEST_NOTES");
                if (part == L"twofly") ShowOwnNotes();
                else for (size_t i = 0; i < g_games.size(); ++i)
                    if (StrStrIW(g_games[i].exe.c_str(), part.c_str())) {
                        ShowNotes((int)i);
                        break;
                    }
            }
            if (wp == kTimerPlan) {
                KillTimer(h, kTimerPlan);
                AskModPlan();
            }
            if (wp == kTimerApply) {
                KillTimer(h, kTimerApply);
                ApplyScan();
            }
            if (wp == 3) {
                KillTimer(h, 3);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_DESTROY:
            fps::Shutdown();
            StopSteam();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Background tests without a window: TwoFly.exe --mod-test scan|prepare|install|remove|remove+|update [part of a game
// folder's path], only with TWOFLY_TESTMODE=1 and TWOFLY_GAMES_DIR. Writes to the file TWOFLY_TEST_OUT. Starts no game:
// for every card it only writes what the buttons would start.
int ModTest(const std::string& what, const std::wstring& part) {
    std::string out;
    auto line = [&out](const std::wstring& s) { out += util::N(s) + "\n"; };
    int code = 0;
    if (what == "gamesmac") {  // GamesMac: the packages, the route of each card, and the requests its buttons would send
        const std::wstring root = Env(L"TWOFLY_GAMES_DIR");
        auto pkgs = gamesmac::Scan(root);
        if (!Env(L"TWOFLY_TEST_GAMESMAC_URL").empty()) {  // a newer package from a (fake) release first
            out += std::string("refresh\t") + (gamesmac::RefreshFromReleases(pkgs, root) ? "saved" : "none") + "\n";
            pkgs = gamesmac::Scan(root);
        }
        for (const auto& p : pkgs) out += "package\t" + gamesmac::Describe(p) + "\n";
        for (games::Game& g : games::Scan(root)) {
            std::string why;
            const gamesmac::Package* p = gamesmac::RouteFor(pkgs, g.exe, &why);
            out += "card\t" + util::N(g.name) + "\t" + (p ? "mac" : "windows") + (why.empty() ? "" : "\t" + why) + "\n";
            if (!p) continue;
            auto request = [&](const char* label, const std::wstring& args, const games::Env& env) {
                std::string err;
                const std::string r = gamesmac::Request(*p, root, g.exe, args, env, "test", label, &err);
                out += std::string("request ") + label + "\n" + (r.empty() ? "error=" + err + "\n" : r);
            };
            request("Playing", games::PlayArgs(g), {});
            std::wstring args, exe, label;
            games::Env env;
            games::HostCommand(g, {{"net", L"lan"}, {"who", L"all"}, {"name", L"Mac Test"}, {"map", L"mp_toujane"},
                                   {"type", L"tdm"}, {"max", L"16"}, {"pass", L"sec ret"}}, &args, &env);
            request("Hosting", args, env);
            if (games::AddressJoin(g, "192.168.1.20:28960", L"", &args, &env)) request("Joining", args, env);
            if (g.profile && *g.profile->joinArgs) request("Joining (Steam)", Replace(g.profile->joinArgs, L"{lobby}", L"1234"), {});
            if (games::Second(g, &exe, &args, &label, &env) && exe.empty()) request("Settings", args, env);
        }
        util::WriteFile(Env(L"TWOFLY_TEST_OUT"), out);
        return 0;
    }
    for (games::Game& g : games::Scan(Env(L"TWOFLY_GAMES_DIR"))) {
        if (!part.empty() && StrStrIW(g.exe.c_str(), part.c_str()) == nullptr) continue;
        games::ReadVersions(g);
        const std::wstring dir = Env(L"TWOFLY_GAMES_DIR");  // the exe may be in the folder for downloads: then the whole path
        line(L"card\t" + g.name + L"\t" + W(games::PlainName(g.plain)) + L"\t" + (g.exe.compare(0, dir.size(), dir) ? g.exe : g.exe.substr(dir.size())) +
             L"\tlocal=" + W(g.localVersion) + L"\tnewest=" + W(g.latestVersion) + L"\tblock=" + W(g.updateBlock) + L"\tnote=" +
             W(g.note) + (g.running ? L"\trunning" : L""));
        if (what == "scan") {
            std::wstring exe, args, label;
            if (g.profile) line(L"  play\t\"" + g.file + L"\" " + games::PlayArgs(g));
            games::Env env;
            auto all = [](std::wstring a, const games::Env& vars) {
                for (const auto& e : vars) a += L"  " + e.first + L"=" + e.second;
                return a;
            };
            if (games::Second(g, &exe, &args, &label, &env))
                line(L"  " + label + L"\t\"" + (exe.empty() ? g.exe : exe) + L"\" " + all(args, env));
            if (g.plain == games::Plain::No && g.profile && g.profile->id == std::string("swat4"))
                for (const char* edition : {"tss", "swat4", ""}) {  // HOST's Game choice, and JOIN by the lobby's title
                    games::HostCommand(g, {{"net", L"lan"}, {"edition", W(edition)}}, &args, &env);
                    line(L"  host " + W(edition) + L"\t" + all(args, env));
                    games::Swat4Command(g, edition, &args, &env);
                    line(L"  join " + W(edition) + L"\t" + all(args, env));
                }
            if (games::CanPlayOnline(g)) {
                games::HostValues hv{{"net", L"steam"}, {"who", L"all"}, {"name", L"Test"}};
                if (g.profile && g.profile->id == std::string("halflife")) {
                    hv["net"] = L"lan";
                    hv["map"] = L"crossfire";
                    hv["max"] = L"12";
                    hv["pass"] = L"secret";
                }
                games::HostCommand(g, hv, &args, &env);
                for (const auto& e : env) args += L"  " + e.first + L"=" + e.second;
                line(L"  host\t\"" + g.file + L"\" " + args);
                line(L"  join\t\"" + g.file + L"\" " + Replace(g.profile->joinArgs, L"{lobby}", L"1234"));
                if (g.profile->id == std::string("mw2")) {
                    games::AddressJoin(g, "203.0.113.7:28961", L"", &args, &env);
                    for (const auto& e : env) args += L"  " + e.first + L"=" + e.second;
                    line(L"  internet-join\t\"" + g.file + L"\" " + args);
                }
            }
            continue;
        }
        std::string msg;
        bool ok = true;
        auto none = [](int) {};
        if (what == "prepare" || what == "install" || what == "remove" || what == "remove+") {
            modfolder::Plan p = what == "prepare" || what == "install" ? modfolder::PrepareInstall(g) : modfolder::PrepareRemove(g);
            if (!p.error.empty()) ok = false, msg = p.error;
            else if (what != "prepare") ok = p.remove ? modfolder::Remove(g, what == "remove+", none, &msg) : modfolder::Install(g, p, none, &msg);
            if (what == "prepare" || p.remove) line(p.text + (p.check.empty() ? L"" : L"[ ] " + p.check));
        } else if (what == "update") {
            ok = gameupdate::Run(g, none, &msg);
        }
        out += std::string(ok ? "ok\t" : "FAILED\t") + msg + "\n";
        if (!ok) code = 1;
    }
    util::WriteFile(Env(L"TWOFLY_TEST_OUT"), out);
    return code;
}

}  // namespace

static int TwoFly(HINSTANCE inst, int show) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3 && std::wstring(argv[1]) == L"--steam-worker") return RunSteamWorker(argv[2]);
    if (argc >= 2 && std::wstring(argv[1]) == L"--version") {
        AttachConsole(ATTACH_PARENT_PROCESS);
        DWORD w;
        std::string v = std::string("twofly ") + TWOFLY_VERSION + "\n";
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), v.data(), (DWORD)v.size(), &w, nullptr);
        return 0;
    }
    if (argc >= 3 && std::wstring(argv[1]) == L"--mod-test" && Env(L"TWOFLY_TESTMODE") == L"1" && !Env(L"TWOFLY_GAMES_DIR").empty())
        return ModTest(util::N(argv[2]), argc > 3 ? argv[3] : L"");
    // Test of the feedback request without UI and without sending: only with TWOFLY_FEEDBACK_DRYRUN=1.
    if (argc >= 2 && std::wstring(argv[1]) == L"--feedback-dryrun" && Env(L"TWOFLY_FEEDBACK_DRYRUN") == L"1") {
        download::HideSavedLink();
        auto files = feedback::CollectLogs({util::LogDir()});
        std::wstring zip = util::DataDir() + L"\\cache\\feedback-logs.zip";
        std::string err;
        bool ok = feedback::Zip(files, zip) && feedback::Send(std::string("**TwoFly v") + TWOFLY_VERSION + "** · test\nDry-run", zip, &err);
        DeleteFileW(zip.c_str());
        return ok ? 0 : 1;
    }
    // Test of the cloud placeholder calls without UI: under Wine's cldapi stub these used to end TwoFly.
    if (argc >= 2 && std::wstring(argv[1]) == L"--cloud-test" && Env(L"TWOFLY_TESTMODE") == L"1") {
        const std::wstring exe = util::ExePath();
        util::Log("cloud test: state=" + std::to_string(cloud::PlaceholderState(exe)) +
                  " synced=" + (cloud::Synced(exe) ? "1" : "0"));
        return 0;
    }
    download::HideSavedLink();
    g_inst = inst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    util::Log(std::string("start, version ") + TWOFLY_VERSION);
    update::CleanupOld();
    download::SaveGivenLink();
    g_folder = Env(L"TWOFLY_GAMES_DIR");
    std::replace(g_folder.begin(), g_folder.end(), L'/', L'\\');
    if (g_folder.empty()) g_folder = util::ExeDir();
    g_head = (HBITMAP)LoadImageW(inst, MAKEINTRESOURCEW(IDB_HEAD), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    g_brEdit = CreateSolidBrush(kEdit);
    g_brBg = CreateSolidBrush(kBg);
    g_favs = servers::LoadFavorites();

    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"TwoFlyV2";
    RegisterClassExW(&wc);

    HDC sdc = GetDC(nullptr);
    g_scale = GetDeviceCaps(sdc, LOGPIXELSX) / 96.0;
    ReleaseDC(nullptr, sdc);
    MakeFonts();
    RECT r = Rc(0, 0, S(1080), S(720));
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int w = r.right - r.left, hgt = r.bottom - r.top;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"TwoFly v2 - Two flies with one swat",
                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, work.left + (work.right - work.left - w) / 2,
                            work.top + (work.bottom - work.top - hgt) / 2, w, hgt, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    g_scale = GetDpiForWindow(g_wnd) / 96.0;
    MakeFonts();
    CreateControls();
    MakeFonts();  // sets the font on the new controls
    CreateParty();

    location::Recover();
    deletegame::Recover(g_folder);
    LoadGames();
    g_locGone = location::Gone();
    FillSettingsGames();
    download::Start(g_wnd, WM_DOWNLOAD, g_folder);
    RefreshOffers();
    AfterDownloads();
    party::Init(g_wnd, WM_PARTY);
    PartyOfferKeys();
    location::Resume(g_wnd, WM_GAMESMOVE);
    if (location::Active()) SetTimer(g_wnd, kTimerMove, 500, nullptr);
    if (Env(L"TWOFLY_TESTMODE") == L"1" && GetEnvironmentVariableW(L"TWOFLY_TEST_MOVE", nullptr, 0)) SetTimer(g_wnd, kTimerTestMove, 250, nullptr);
    if (Env(L"TWOFLY_TESTMODE") == L"1" && GetEnvironmentVariableW(L"TWOFLY_TEST_DELETE", nullptr, 0)) SetTimer(g_wnd, kTimerTestDelete, 250, nullptr);
    if (Env(L"TWOFLY_TESTMODE") == L"1" && !(Env(L"TWOFLY_TEST_DOWNLOAD") + Env(L"TWOFLY_TEST_LINKDIALOG")).empty())
        SetTimer(g_wnd, kTimerTestDownload, 250, nullptr);
    g_macOn = mac::Enabled();
    if (g_macOn) {  // the MAC tab: look at the helper's status now and every 2 s (two small files)
        g_mac = mac::Load();
        MacLocation(false);
        SetTimer(g_wnd, kTimerMac, 2000, nullptr);
        if (!Env(L"TWOFLY_MAC_TEST_ACTION").empty()) SetTimer(g_wnd, kTimerMacTest, 1500, nullptr);
        AdoptMacRuns();      // GamesMac: a game that still runs on the Mac's own runtime
        RefreshMacsAsync();  // GamesMac: newer packages from the games' releases
    }
    // New games appear by themselves: a watch on the folder, a look when TwoFly gets the focus, and every hour
    // also the versions. Tests: TWOFLY_RESCAN_SECONDS=<n> instead of an hour, TWOFLY_NOWATCH=1 for only that.
    int every = _wtoi(Env(L"TWOFLY_RESCAN_SECONDS").c_str());
    SetTimer(g_wnd, kTimerHourly, (every > 0 ? every : 3600) * 1000, nullptr);
    if (Env(L"TWOFLY_NOWATCH") != L"1") {
        g_lastRescan = GetTickCount64();
        rescan::Watch(g_folder, g_wnd, WM_FOLDER);
        WatchPlaces();
    }
    StartSteam();
    StartUpdate(false);  // on a thread: the splash shows at once

    std::wstring tab = Env(L"TWOFLY_TAB");
    LoadJoinPrefs();
    g_showFps = util::IniGet(L"twofly.ini", L"twofly", L"showfps", L"1") != L"0";
    fps::SetEnabled(g_showFps);
    g_gamesList = util::IniGet(L"twofly.ini", L"games", L"view", L"tiles") == L"list";
    // Background tests: the JOIN game, and its sort and filters (saved only when the test clicks something):
    // TWOFLY_JOIN_GAME=<game id|all>, TWOFLY_SORT=<column key>[:d], TWOFLY_JOIN_FILTER=<key>=<value>;...
    std::string joinGame = util::N(Env(L"TWOFLY_JOIN_GAME"));
    if (!joinGame.empty()) g_filter = -1;
    for (size_t i = 0; i < games::Profiles().size(); ++i)
        if (joinGame == games::Profiles()[i].id) g_filter = (int)i;
    if (g_filter >= 0 && !gamesmac::Shows(g_macs, &games::Profiles()[g_filter])) g_filter = -1;
    auto sortEnv = Split(util::N(Env(L"TWOFLY_SORT")), ':');
    if (JoinView().Find(join::ColFromKey(sortEnv[0])))
        JoinState().sort = join::ColFromKey(sortEnv[0]), JoinState().desc = sortEnv.size() > 1;
    for (const auto& kv : Split(util::N(Env(L"TWOFLY_JOIN_FILTER")), ';')) {
        size_t eq = kv.find('=');
        if (eq != std::string::npos) join::SetFilter(JoinView(), &JoinState(), kv.substr(0, eq), kv.substr(eq + 1));
    }
    ShowSearch();
    std::wstring src = Env(L"TWOFLY_SOURCE");
    const wchar_t* srcNames[] = {L"all", L"steam", L"lan", L"internet", L"favorites"};
    for (int i = 0; i < 5; ++i)
        if (src == srcNames[i] && i != 2) g_source = i;
    if (src == L"alles") g_source = 0;  // the Dutch names of 0.2.3 and older
    if (src == L"favorieten") g_source = 4;
    std::wstring hostGame = Env(L"TWOFLY_HOSTGAME");
    if (!hostGame.empty()) g_hostPick = FindInstalled(util::N(hostGame));
    if (tab == L"games") Go(kGames);
    if (tab == L"online" || tab == L"join") Go(kJoin);  // up to 0.7 it was JOIN
    if (tab == L"party") Go(kPartyTab);
    if (tab == L"host") Go(kHost);
    if (tab == L"mac" && g_macOn) {
        Go(kMac);
        MacRefresh(false);
    }
    if (tab == L"settings" || tab == L"instellingen") {  // 0.2.3 and older restart into "instellingen"
        Go(kSettings);
        if (!g_startupUpdate) StartCheck();
        AskOwnNotes();
    }
    bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    int tw = 0, th = 0;  // TWOFLY_TEST_SIZE=<width>x<height>: never smaller than the minimum
    if (test && swscanf(Env(L"TWOFLY_TEST_SIZE").c_str(), L"%dx%d", &tw, &th) == 2)
        SetWindowPos(g_wnd, nullptr, 0, 0, S(tw), S(th), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_wnd, test ? SW_SHOWNOACTIVATE : show);
    if (test) SetWindowPos(g_wnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateWindow(g_wnd);
    std::wstring shotDelay = Env(L"TWOFLY_SCREENSHOT_SECONDS");
    if (!Env(L"TWOFLY_SCREENSHOT").empty())
        SetTimer(g_wnd, 1, (shotDelay.empty() ? 8 : _wtoi(shotDelay.c_str())) * 1000, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (IsDialogMessageW(g_wnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    for (int i = 0; i < 40 && g_deleteRuns; ++i) Sleep(50);  // a delete that is cut off: the next start does the rest
    party::Quit();
    location::Stop();
    download::Stop();
    CoUninitialize();
    return 0;
}

// Not by returning from here: that would destroy the globals (the profiles, the path of the log) while threads still use them. A freed path
// has made files with a garbage name in the current folder. ExitProcess stops the threads first.
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    ExitProcess((UINT)TwoFly(inst, show));
}
