// TwoFly v2: one launcher for all of Peter's multiplayer games.
// Opening screen as on the old TwoFly CD, then four tabs: GAMES, JOIN, HOST and INSTELLINGEN.
// The games themselves are not changed: TwoFly starts their exe with the right command line.
// TwoFly never closes or minimises itself: only the user closes it.
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "feedback.h"
#include "gameupdate.h"
#include "games.h"
#include "resource.h"
#include "servers.h"
#include "update.h"
#include "util.h"

#ifndef TWOFLY_VERSION
#define TWOFLY_VERSION "0.0.0-dev"
#endif

int RunSteamWorker(const std::wstring& dllPath);

namespace {

// The opening screen's "TwoFly bevat;" list (after the game count). Keep it in step with each release
// (CLAUDE.md, Releasen); the CD joke stays last.
const wchar_t* const kFeatures[] = {
    L"1 lobby-browser voor Steam, LAN en internet",
    L"hosten via LAN en Steam vanuit TwoFly",
    L"automatische updates",
    L"games bijwerken vanuit TwoFly",
    L"debuglogs naar Discord",
    L"0 CD's die je moet branden",
};

// ---------------------------------------------------------------- state

enum Screen { kSplash, kGames, kJoin, kHost, kSettings };
enum Action {
    kNone, kAccept, kTabGames, kTabJoin, kTabHost, kTabSettings, kPlay, kSettingsGame, kUpdateGame, kFilter, kSource,
    kRow, kJoinBtn, kRefresh, kFavBtn, kAddrBtn, kHostPick, kHostGo, kCheckUpdate, kDoUpdate, kLogPick, kLogDefault,
    kLogOpen, kSend, kSortCol, kModeMenu, kModMenu, kToggle
};

constexpr UINT WM_STEAMLINE = WM_APP + 1;    // LPARAM std::string*
constexpr UINT WM_VERSIONS = WM_APP + 2;     // WPARAM index, LPARAM Versions*
constexpr UINT WM_GAMEEXIT = WM_APP + 3;     // WPARAM generation
constexpr UINT WM_SERVERROW = WM_APP + 4;    // WPARAM scan id, LPARAM servers::Server*
constexpr UINT WM_SERVERDONE = WM_APP + 5;   // WPARAM scan id, LPARAM std::string*
constexpr UINT WM_UPDATED = WM_APP + 6;      // WPARAM update::Result, LPARAM std::string*
constexpr UINT WM_CHECKED = WM_APP + 7;      // WPARAM ok, LPARAM std::string* (newest version)
constexpr UINT WM_FEEDBACK = WM_APP + 8;     // WPARAM ok, LPARAM std::string* (error)
constexpr UINT WM_GAMEUPDATED = WM_APP + 9;  // LPARAM GameUpd* (done)
constexpr UINT WM_GAMEUPDPROG = WM_APP + 10; // LPARAM GameUpd* (percent)

enum ControlId {
    IDC_H_NAME = 200, IDC_H_MAP, IDC_H_TYPE, IDC_H_MAX, IDC_H_PASS, IDC_H_WHO, IDC_H_NET,
    IDC_H_XCOMBO = 220, IDC_H_XEDIT = 240,  // + extra index (games::Extra)
    IDC_S_GAME = 300, IDC_S_MSG, IDC_S_LOGS,
    IDC_J_SEARCH = 400
};
enum MenuId { IDM_JOIN = 1, IDM_FAV, IDM_COPY };

const COLORREF kSplashBg = RGB(74, 247, 231), kSplashText = RGB(0, 61, 26), kSplashGreen = RGB(0, 107, 46),
               kLink = RGB(208, 0, 0);
const COLORREF kBg = RGB(14, 31, 29), kPanel = RGB(22, 48, 44), kAccent = RGB(72, 245, 230),
               kGreen = RGB(31, 193, 90), kText = RGB(230, 245, 242), kMuted = RGB(159, 194, 188),
               kAmber = RGB(245, 185, 66), kRowAlt = RGB(19, 41, 38), kSel = RGB(36, 80, 73),
               kDarkText = RGB(6, 38, 18), kLine = RGB(46, 90, 83), kEdit = RGB(10, 24, 22),
               kRed = RGB(255, 120, 110);

// One line in the JOIN list: a Steam lobby, a LAN/internet server or an offline favourite.
struct Row {
    std::string game, key, address, name, map, ver, friendName, connect, lobby, owner;
    std::string mode, modded;  // readable game mode and mod (JOIN columns MODE and MODDED), "" = unknown
    int players = -1, max = 0, ping = -1;
    bool pw = false, online = true, fav = false;
    int source = 0;  // servers::Source, 0 for an offline favourite
};

struct Versions {
    std::string local, latest, block;
    bool initial = false;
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
    g_fSerifU, g_fLink;
HBRUSH g_brEdit, g_brBg;

std::wstring g_folder;
std::vector<games::Game> g_games;
std::map<int, int> g_gameUpdating;      // index into g_games -> percent of the update running for it
std::map<int, std::string> g_gameUpdErr;  // index into g_games -> why its last update failed
int g_versionsPending = 0;
std::vector<Row> g_lobbies;     // Steam
std::vector<Row> g_servers;     // LAN and internet
std::vector<servers::Favorite> g_favs;
unsigned g_scanId = 0;
bool g_scanning = false;
std::string g_steamStatus = "Steam: verbinden...", g_serverStatus;
std::string g_status;
int g_filter = -1;     // profile index, -1 = all
int g_source = 0;      // 0 alles, 1 steam, 2 lan, 3 internet, 4 favorieten
std::string g_selId;   // game + "|" + key of the selected row
int g_scroll = 0;      // first visible row (JOIN) or pixel offset (GAMES)
int g_hostPick = -1;   // index into g_games
std::vector<Hit> g_hits;
std::vector<Row> g_view;  // JOIN rows in drawing order

// JOIN sorting and filters, remembered in twofly.ini [join].
enum Col { kColGame, kColName, kColMap, kColMode, kColMod, kColPlayers, kColPing, kColSrc, kColInfo, kCols };
int g_sortCol = -1;            // -1: friends, then most players, then lowest ping
bool g_sortDesc = false;
std::string g_fMode, g_fMod;   // "" = all; g_fMod also "Nee", "Ja" (any mod) or one mod name
bool g_fNotFull = false, g_fNotEmpty = false, g_fNoPw = false;
std::wstring g_search;         // part of a name or map
HWND g_jSearch;
std::vector<std::string> g_modeChoices, g_modChoices;  // what the menus offer (values in the current list)

HANDLE g_steamProc, g_steamIn;

// The game TwoFly started last (and how many still run).
struct Running {
    int count = 0;
    unsigned gen = 0;
    int game = -1;
    std::wstring name;
    std::string what;
    DWORD start = 0;
} g_run;
std::atomic<bool> g_gameRunning{false};

// Self-update and INSTELLINGEN.
bool g_startupUpdate = false, g_checking = false, g_updating = false, g_sending = false;
std::string g_latest, g_updateMsg, g_sendMsg;

HWND g_hName, g_hMap, g_hType, g_hMax, g_hPass, g_hWho, g_hNet, g_sGame, g_sMsg, g_sLogs;
int g_formGame = -1;           // the game whose values are in the host form
int g_formFresh = -1;          // games::HostSwitches of that game when the form was filled
games::HostForm g_form;        // the form of g_formGame (per installed version)
constexpr int kExtras = 6;
HWND g_hXCombo[kExtras], g_hXEdit[kExtras];  // the game-specific fields (games::Extra)
std::vector<int> g_sGameIndex;  // INSTELLINGEN game choice -> index into g_games (-1 = TwoFly)

int S(int v) { return (int)(v * g_scale + 0.5); }

std::wstring W(const std::string& s) { return util::W(s); }

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf, n) : std::wstring();
}

std::string RowId(const Row& r) { return r.game + "|" + r.key; }

// ---------------------------------------------------------------- Steam worker process

void StopSteam() {
    if (!g_steamProc) return;
    CloseHandle(g_steamIn);  // end of stdin: the worker shuts Steam down and exits
    g_steamIn = nullptr;
    if (WaitForSingleObject(g_steamProc, 3000) != WAIT_OBJECT_0) TerminateProcess(g_steamProc, 0);
    CloseHandle(g_steamProc);
    g_steamProc = nullptr;
    util::Log("steam: worker gestopt");
}

void StartSteam() {
    if (g_steamProc) return;
    std::wstring dll = util::DataDir() + L"\\cache\\steam_api.dll";
    if (!util::ExtractResource(IDR_STEAMAPI, dll)) {
        g_steamStatus = "Steam: steam_api.dll kon niet uitgepakt worden";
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
        g_steamStatus = "Steam: worker kon niet starten";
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
    util::Log("steam: worker gestart");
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
    g_steamStatus = "Steam: lobby's zoeken...";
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
        l.players = std::atoi(f[6].c_str());
        l.max = std::atoi(f[7].c_str());
        l.ver = f[8];
        l.friendName = f[9];
        l.connect = f[10];
        l.pw = f[11] == "1";
        if (f.size() >= 14) {
            l.mode = f[12];
            l.modded = f[13];
        } else {
            l.modded = "Nee";
        }
        g_lobbies.push_back(l);
    } else if (f[0] == "E") {
        int friends = 0;
        for (const auto& l : g_lobbies) friends += !l.friendName.empty();
        g_steamStatus = std::to_string(g_lobbies.size()) + (g_lobbies.size() == 1 ? " lobby" : " lobby's") +
                        (friends ? " (" + std::to_string(friends) + " van vrienden)" : std::string());
    }
}

// ---------------------------------------------------------------- LAN and internet servers, favourites

void ScanServers() {
    g_servers.clear();
    ++g_scanId;
    g_scanning = true;
    g_serverStatus = "LAN/internet zoeken...";
    std::vector<std::pair<std::string, std::string>> extra;
    for (const auto& f : g_favs)
        if ((f.game == "cod4" || f.game == "cod2") && f.key.rfind("steam:", 0) != 0) extra.push_back({f.game, f.key});
    servers::Scan(g_wnd, WM_SERVERROW, WM_SERVERDONE, g_scanId, extra);
}

void OnServerRow(const servers::Server& s) {
    for (auto& r : g_servers)
        if (r.game == s.game && r.key == s.key) return;
    Row r;
    r.game = s.game;
    r.key = s.key;
    r.address = s.address;
    r.name = s.name;
    r.map = s.map;
    r.ver = s.ver;
    r.mode = s.mode;
    r.modded = s.modded;
    r.players = s.players;
    r.max = s.max;
    r.ping = s.ping;
    r.pw = s.pw;
    r.source = s.source;
    g_servers.push_back(r);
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
            g_status = "Uit favorieten: " + (r.name.empty() ? r.key : r.name);
            return;
        }
    servers::Favorite f;
    f.key = r.key;
    f.game = r.game;
    f.name = r.name.empty() ? r.key : r.name;
    f.time = (long long)std::time(nullptr);
    g_favs.insert(g_favs.begin(), f);
    servers::SaveFavorites(g_favs);
    g_status = "Favoriet: " + f.name;
}

// ---------------------------------------------------------------- games

const char* ShortName(const games::Profile* p) {
    if (!p) return "?";
    std::string id = p->id;
    if (id == "cod4") return "CoD4";
    if (id == "cod2") return "CoD2";
    if (id == "deathrally") return "Death Rally";
    if (id == "generals") return "Generals";
    if (id == "gta2") return "GTA2";
    if (id == "fifa98") return "FIFA 98";
    return p->id;
}

void ReadVersionsAsync(int index, bool initial) {
    if (index < 0 || index >= (int)g_games.size()) return;
    games::Game copy = g_games[index];
    HWND wnd = g_wnd;
    std::thread([copy, wnd, index, initial]() mutable {
        games::ReadVersions(copy);
        auto* v = new Versions{copy.localVersion, copy.latestVersion, copy.updateBlock, initial};
        if (!PostMessageW(wnd, WM_VERSIONS, index, (LPARAM)v)) delete v;
    }).detach();
}

void LoadGames() {
    g_games = games::Scan(g_folder);
    if (g_games.empty()) {
        // Started from somewhere else (a build folder): fall back to OneDrive\games.
        wchar_t buf[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"OneDrive", buf, MAX_PATH);
        if (n) {
            std::wstring alt = std::wstring(buf, n) + L"\\games";
            auto altGames = games::Scan(alt);
            if (!altGames.empty()) {
                g_folder = alt;
                g_games = altGames;
            }
        }
    }
    util::Log("games-map " + util::N(g_folder) + ": " + std::to_string(g_games.size()) + " exe's");
    g_versionsPending = (int)g_games.size();
    std::vector<games::Game> copy = g_games;
    HWND wnd = g_wnd;
    std::thread([copy, wnd]() mutable {
        for (size_t i = 0; i < copy.size(); ++i) {
            games::ReadVersions(copy[i]);
            auto* v = new Versions{copy[i].localVersion, copy[i].latestVersion, copy[i].updateBlock, true};
            if (!PostMessageW(wnd, WM_VERSIONS, i, (LPARAM)v)) delete v;
        }
    }).detach();
}

int FindInstalled(const std::string& id) {
    for (size_t i = 0; i < g_games.size(); ++i)
        if (g_games[i].profile && id == g_games[i].profile->id) return (int)i;
    return -1;
}

// Starts a game and follows it (and every process it starts: stubs that hand over to the real game)
// through a job object. TwoFly itself stays open and the Steam worker keeps running (see README).
bool StartGame(int index, const std::wstring& args, const games::Env& env, const char* what) {
    if (index < 0 || index >= (int)g_games.size()) return false;
    const auto& g = g_games[index];
    if (g_run.count > 0) {
        std::wstring q = g_run.name + L" draait nog. Toch ook " + g.name + L" starten?";
        if (MessageBoxW(g_wnd, q.c_str(), L"TwoFly", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
            g_status = util::N(g_run.name) + " draait nog: sluit die eerst";
            return false;
        }
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT acp{job, port};
    bool useJob = job && port && SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &acp, sizeof acp);
    HANDLE h = games::Launch(g, args, env, useJob ? job : nullptr);
    if (!h) {
        if (job) CloseHandle(job);
        if (port) CloseHandle(port);
        g_status = "Starten van " + util::N(g.name) + " is mislukt (zie twofly.log)";
        return false;
    }
    BOOL inJob = FALSE;
    if (useJob) IsProcessInJob(h, job, &inJob);
    g_status = std::string(what) + ": " + util::N(g.name);
    if (g.cloudOnly) g_status += "  - OneDrive downloadt de game eerst, dat kan even duren";
    ++g_run.count;
    g_run.gen++;
    g_run.game = index;
    g_run.name = g.name;
    g_run.what = what;
    g_run.start = GetTickCount();
    g_gameRunning = true;
    SetTimer(g_wnd, 2, 1000, nullptr);
    HWND wnd = g_wnd;
    unsigned gen = g_run.gen;
    std::thread([h, job, port, inJob, wnd, gen] {
        if (inJob) {
            DWORD msg;
            ULONG_PTR key;
            LPOVERLAPPED ov;
            while (GetQueuedCompletionStatus(port, &msg, &key, &ov, INFINITE) &&
                   msg != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) {
            }
        } else {
            WaitForSingleObject(h, INFINITE);
        }
        CloseHandle(h);
        if (job) CloseHandle(job);
        if (port) CloseHandle(port);
        PostMessageW(wnd, WM_GAMEEXIT, gen, 0);
    }).detach();
    util::Log(std::string(what) + ": " + util::N(g.name) + (inJob ? " (gevolgd via job)" : " (alleen eerste proces)"));
    return true;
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
        g_status = std::string("Je hebt ") + (p ? util::N(p->name) : "deze game") + " nog niet in de games-map";
        return;
    }
    std::wstring password;
    if (pw && games::AddressJoinPassword(g_games[idx])) {
        std::string unused;
        int button = 0;
        if (!AskText(1, L"Wachtwoord", L"Wachtwoord voor " + W(name.empty() ? address : name) + L":", &unused,
                     &password, &button) ||
            button != IDOK)
            return;
    }
    std::wstring args;
    games::Env env;
    bool direct = games::AddressJoin(g_games[idx], address, password, &args, &env);
    if (StartGame(idx, args, env, "Joinen") && !direct)
        g_status = util::N(p->name) + " gestart: kies in de game LAN/Netwerk, \"" + (name.empty() ? address : name) +
                   "\" staat daar in de lijst";
}

void JoinSelected() {
    const Row* sel = Selected();
    if (!sel) {
        g_status = "Kies eerst een lobby of server in de lijst";
        return;
    }
    Row l = *sel;
    if (l.source == servers::kSteam) {
        const games::Profile* p = games::ById(l.game);
        int idx = p ? FindInstalled(p->id) : -1;
        if (idx < 0) {
            g_status = std::string("Je hebt ") + (p ? util::N(p->name) : "deze game") + " nog niet in de games-map";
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
            if (!AskText(1, L"Wachtwoord", L"Wachtwoord voor " + W(l.name) + L":", &unused, &password, &button) ||
                button != IDOK)
                return;
        }
        std::wstring special = games::SteamJoinArgs(g_games[idx], l.lobby, password);
        if (!special.empty()) {
            args = special;  // CoD4 --join-lobby, FIFA 98 -join steam:, Death Rally with -password
        } else if (!l.connect.empty()) {
            args = W(l.connect);  // exactly what the host's game hands out for a Steam "Join game"
        } else if (p->id == std::string("gta2")) {
            args = L"-N";  // GTA2 joins through its network dialog, driven by these variables
            env.push_back({L"GTA2_NET_AUTO", L"join"});
            env.push_back({L"GTA2_NET_JOIN", L"steam:" + W(l.owner)});
        } else if (!*p->joinArgs) {
            direct = false;  // no Steam join from the command line: open the game, join from its own list
            args = p->playArgs;
        } else {
            unsigned long long owner = std::strtoull(l.owner.c_str(), nullptr, 10);
            args = Replace(p->joinArgs, L"{lobby}", W(l.lobby));
            args = Replace(args, L"{account}", std::to_wstring((unsigned)(owner & 0xFFFFFFFFull)));
        }
        if (StartGame(idx, args, env, "Joinen") && !direct)
            g_status = util::N(p->name) + " gestart: join \"" + l.name + "\" via Steam (vriendenlijst of de lobby-lijst in de game)";
        return;
    }
    if (l.key.rfind("steam:", 0) == 0) {
        g_status = "Deze Steam-favoriet host nu niets: hij verschijnt weer zodra hij een lobby opent";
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
                    g_fCourier, g_fSerifU, g_fLink})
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
    for (HWND h : {g_hName, g_hMap, g_hType, g_hMax, g_hPass, g_hWho, g_hNet, g_sGame, g_sMsg, g_sLogs})
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)g_fBody, TRUE);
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

// Content starts below the band, and below the "game draait" bar while a game runs.
int Top() { return S(82) + (g_run.count > 0 ? S(40) : 0); }

// ---------------------------------------------------------------- screens

void PaintSplash(HDC dc, const RECT& cr) {
    Fill(dc, cr, kSplashBg);
    int w = cr.right;
    int logoW = std::min(w - S(80), S(760)), logoH = logoW / 4;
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
    Text(dc, L"v2  ·  Twee vliegen in één klap", Rc(0, y, w, y + S(30)), g_fSerifBold, kSplashGreen,
         DT_CENTER | DT_SINGLELINE);
    y += S(46);
    int count = (int)games::Profiles().size();  // what TwoFly supports, also when fewer are installed
    std::vector<std::wstring> lines = {L"TwoFly bevat;",
                                       L"*  " + std::to_wstring(count) + L" volledige multiplayer spellen"};
    for (const wchar_t* f : kFeatures) lines.push_back(std::wstring(L"*  ") + f);
    int bw = 0;
    for (const auto& l : lines) bw = std::max(bw, TextWidth(dc, l, g_fCourier));
    for (const auto& l : lines) {
        Text(dc, l, Rc((w - bw) / 2, y, w, y + S(24)), g_fCourier, kSplashText);
        y += S(26);
    }
    y += S(16);
    std::wstring a = L"Het is ten ", b = L"strengste verboden", c = L" om dit artikel te vermenigvuldigen.";
    int wa = TextWidth(dc, a, g_fSerif), wb = TextWidth(dc, b, g_fSerifU), wc = TextWidth(dc, c, g_fSerif);
    int x = (w - wa - wb - wc) / 2;
    Text(dc, a, Rc(x, y, x + wa + S(2), y + S(28)), g_fSerif, kSplashText);
    Text(dc, b, Rc(x + wa, y, x + wa + wb + S(2), y + S(28)), g_fSerifU, kSplashText);
    Text(dc, c, Rc(x + wa + wb, y, x + wa + wb + wc + S(4), y + S(28)), g_fSerif, kSplashText);
    y += S(44);
    std::wstring link = L"Ik accepteer dit";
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
    int joinCount = (int)g_lobbies.size();
    for (const auto& r : g_servers) joinCount += r.source == servers::kLan;
    for (T t : {T{L"GAMES", kGames, kTabGames}, T{L"JOIN", kJoin, kTabJoin}, T{L"HOST", kHost, kTabHost},
                T{L"INSTELLINGEN", kSettings, kTabSettings}}) {
        std::wstring label = t.label;
        if (t.s == kJoin && joinCount) label += L"  " + std::to_wstring(joinCount);
        int tw = TextWidth(dc, label, g_fTab) + S(32);
        RECT r = Rc(x, S(14), x + tw, S(50));
        bool on = g_screen == t.s;
        Round(dc, r, on ? kAccent : kPanel, kAccent, 8);
        Text(dc, label, r, g_fTab, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHit(r, t.a);
        x += tw + S(8);
    }
    std::string st = g_steamStatus + (g_serverStatus.empty() ? "" : "  ·  " + g_serverStatus);
    Text(dc, W(st), Rc(x + S(12), S(14), cr.right - S(20), S(50)), g_fSmall, kMuted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    if (g_run.count > 0) {
        RECT bar = Rc(0, S(66), cr.right, S(66) + S(36));
        Fill(dc, bar, RGB(18, 64, 40));
        Fill(dc, Rc(0, bar.bottom, cr.right, bar.bottom + S(1)), kGreen);
        std::wstring t = L"\x25B6  " + g_run.name + L" draait  ·  " + W(g_run.what) + L"  ·  " +
                         Duration(GetTickCount() - g_run.start);
        if (g_run.count > 1) t += L"  ·  " + std::to_wstring(g_run.count) + L" games";
        Text(dc, t, Rc(S(20), bar.top, cr.right - S(20), bar.bottom), g_fButton, kGreen,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        Text(dc, L"TwoFly blijft open: JOIN blijft live", Rc(S(20), bar.top, cr.right - S(20), bar.bottom), g_fSmall,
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

bool UpdateReady(const games::Game& g) {
    return g.profile && !g.cloudOnly && !g.localVersion.empty() && !g.latestVersion.empty() &&
           games::CompareVersions(g.localVersion, g.latestVersion) < 0;
}

void PaintGames(HDC dc, const RECT& cr) {
    int top = Top() - g_scroll, pad = S(20), gap = S(14);
    int avail = cr.right - 2 * pad;
    int cols = std::max(1, (avail + gap) / (S(300) + gap));
    int cw = (avail - (cols - 1) * gap) / cols, ch = S(176);
    if (g_games.empty()) {
        Text(dc, L"Geen games gevonden in " + g_folder + L"\\Games. Zet TwoFly.exe boven de map Games.",
             Rc(pad, top, cr.right - pad, top + S(30)), g_fBody, kMuted);
        return;
    }
    for (size_t i = 0; i < g_games.size(); ++i) {
        const auto& g = g_games[i];
        int col = (int)i % cols, row = (int)i / cols;
        RECT r = Rc(pad + col * (cw + gap), top + row * (ch + gap), pad + col * (cw + gap) + cw,
                    top + row * (ch + gap) + ch);
        if (r.bottom < S(66) || r.top > cr.bottom) continue;
        Round(dc, r, kPanel, kPanel, 10);
        int x = r.left + S(14), y = r.top + S(12), right = r.right - S(14);
        Text(dc, g.name, Rc(x, y, right, y + S(24)), g_fCard, kText);
        y += S(26);
        Text(dc, g.file + L"  ·  " + SizeText(g.size), Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
        y += S(20);
        std::wstring ver;
        if (!g.localVersion.empty()) ver = L"v" + W(g.localVersion);
        if (!g.latestVersion.empty()) ver += (ver.empty() ? L"" : L"  ·  ") + (L"nieuwste v" + W(g.latestVersion));
        Text(dc, ver, Rc(x, y, right, y + S(18)), g_fSmall, kMuted);
        y += S(20);
        std::wstring st;
        COLORREF sc = kMuted;
        bool pending = g.localVersion.empty() && g.latestVersion.empty() && g_versionsPending > 0;
        bool updating = g_gameUpdating.count((int)i) > 0;
        auto failed = g_gameUpdErr.find((int)i);
        HFONT stFont = g_fBody;
        if (g.cloudOnly) {
            st = L"Nog niet gedownload uit OneDrive";
        } else if (updating) {
            st = L"Bijwerken... " + std::to_wstring(g_gameUpdating[(int)i]) + L"%";
            sc = kAmber;
        } else if (failed != g_gameUpdErr.end()) {
            st = L"Update mislukt: " + W(failed->second);
            sc = kRed;
            stFont = g_fSmall;
        } else if (pending) {
            st = L"Versie ophalen...";
        } else if (UpdateReady(g) && !g.updateBlock.empty()) {
            // a block that is a whole sentence (e.g. the full FIFA build) is shown as it is
            st = isupper((unsigned char)g.updateBlock[0]) ? W(g.updateBlock) : L"Update: " + W(g.updateBlock);
            sc = kAmber;
            stFont = g_fSmall;
        } else if (UpdateReady(g)) {
            st = L"Update klaar: UPDATEN werkt hem bij";
            sc = kAmber;
        } else if (!g.localVersion.empty() && !g.latestVersion.empty()) {
            st = L"Up-to-date";
            sc = kGreen;
        } else if (!g.profile) {
            st = L"Onbekende game: alleen starten";
        } else {
            st = L"Versie onbekend";
        }
        Text(dc, st, Rc(x, y, right, y + S(20)), stFont, sc);
        y += S(22);
        int open = 0;
        if (g.profile) {
            for (const auto& l : g_lobbies) open += l.game == g.profile->id;
            for (const auto& l : g_servers) open += l.game == g.profile->id && l.source == servers::kLan;
        }
        if (g.profile)
            Text(dc, open ? std::to_wstring(open) + (open == 1 ? L" game open" : L" games open") : L"Geen games open",
                 Rc(x, y, right, y + S(18)), g_fSmall, open ? kGreen : kMuted);
        int by = r.bottom - S(12) - S(36);
        if (g.profile) {
            bool retry = failed != g_gameUpdErr.end() && !updating && !g.cloudOnly;
            bool upd = (UpdateReady(g) && g.updateBlock.empty() && !updating) || retry;
            int wAll = right - x;
            int wPlay = retry ? wAll / 3 : upd ? wAll * 2 / 5 : wAll * 3 / 5;
            int wUpd = retry ? wAll * 2 / 5 : upd ? wAll * 3 / 10 : 0;
            Button(dc, Rc(x, by, x + wPlay, by + S(36)), L"SPELEN", true, kPlay, (int)i);
            int bx = x + wPlay + S(6);
            if (upd) {
                Button(dc, Rc(bx, by, bx + wUpd - S(6), by + S(36)), retry ? L"Probeer opnieuw" : L"UPDATEN", false,
                       kUpdateGame, (int)i, retry ? g_fBody : g_fButton);
                bx += wUpd;
            }
            Button(dc, Rc(bx, by, right, by + S(36)), L"Instellingen", false, kSettingsGame, (int)i, g_fBody);
        } else {
            Button(dc, Rc(x, by, right, by + S(36)), L"STARTEN", true, kSettingsGame, (int)i);
        }
    }
}

void Chip(HDC dc, int& x, int y, const std::wstring& label, bool on, Action a, int arg, HFONT f = nullptr) {
    if (!f) f = g_fButton;
    int w = TextWidth(dc, label, f) + S(26);
    RECT r = Rc(x, y, x + w, y + S(30));
    Round(dc, r, on ? kAccent : kPanel, on ? kAccent : kLine, 16);
    Text(dc, label, r, f, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(r, a, arg);
    x += w + S(6);
}

const wchar_t* SourceName(int source) {
    switch (source) {
        case servers::kSteam: return L"Steam";
        case servers::kLan: return L"LAN";
        case servers::kInternet: return L"Internet";
        default: return L"offline";
    }
}

std::wstring LowerW(std::wstring s) {
    CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

void SaveJoinPrefs() {
    const auto& ps = games::Profiles();
    auto set = [](const wchar_t* k, const std::wstring& v) { util::IniSet(L"twofly.ini", L"join", k, v); };
    set(L"game", g_filter >= 0 && g_filter < (int)ps.size() ? W(ps[g_filter].id) : L"");
    set(L"source", std::to_wstring(g_source));
    set(L"sort", std::to_wstring(g_sortCol));
    set(L"desc", g_sortDesc ? L"1" : L"0");
    set(L"mode", W(g_fMode));
    set(L"modded", W(g_fMod));
    set(L"notfull", g_fNotFull ? L"1" : L"0");
    set(L"notempty", g_fNotEmpty ? L"1" : L"0");
    set(L"nopw", g_fNoPw ? L"1" : L"0");
    set(L"search", g_search);
}

void LoadJoinPrefs() {
    auto get = [](const wchar_t* k) { return util::IniGet(L"twofly.ini", L"join", k, L""); };
    const auto& ps = games::Profiles();
    std::string game = util::N(get(L"game"));
    for (size_t i = 0; i < ps.size(); ++i)
        if (game == ps[i].id) g_filter = (int)i;
    std::wstring v = get(L"source");
    if (!v.empty()) g_source = std::max(0, std::min(4, _wtoi(v.c_str())));
    v = get(L"sort");
    if (!v.empty()) g_sortCol = std::max(-1, std::min((int)kCols - 1, _wtoi(v.c_str())));
    g_sortDesc = get(L"desc") == L"1";
    g_fMode = util::N(get(L"mode"));
    g_fMod = util::N(get(L"modded"));
    g_fNotFull = get(L"notfull") == L"1";
    g_fNotEmpty = get(L"notempty") == L"1";
    g_fNoPw = get(L"nopw") == L"1";
    g_search = get(L"search");
}

int SourceOrder(int s) { return s == servers::kSteam ? 0 : s == servers::kLan ? 1 : s == servers::kInternet ? 2 : 3; }

// <0, 0, >0 for one column; empty and unknown values sort last in both directions (handled by the caller).
int CompareCol(const Row& a, const Row& b, int col) {
    auto str = [](const std::string& x, const std::string& y) { return _stricmp(x.c_str(), y.c_str()); };
    switch (col) {
        case kColGame: return str(ShortName(games::ById(a.game)), ShortName(games::ById(b.game)));
        case kColName: return str(a.name.empty() ? a.key : a.name, b.name.empty() ? b.key : b.name);
        case kColMap: return str(a.map, b.map);
        case kColMode: return str(a.mode, b.mode);
        case kColMod: return str(a.modded, b.modded);
        case kColPlayers: return a.players != b.players ? (a.players < b.players ? -1 : 1) : (a.max < b.max ? -1 : a.max > b.max);
        case kColPing: return a.ping < b.ping ? -1 : a.ping > b.ping;
        case kColSrc: return SourceOrder(a.source) - SourceOrder(b.source);
        case kColInfo: return str(a.friendName.empty() ? a.ver : a.friendName, b.friendName.empty() ? b.ver : b.friendName);
    }
    return 0;
}

bool MissingCol(const Row& r, int col) {
    switch (col) {
        case kColMap: return r.map.empty();
        case kColMode: return r.mode.empty();
        case kColMod: return r.modded.empty();
        case kColPlayers: return r.players < 0;
        case kColPing: return r.ping < 0;
        case kColInfo: return r.friendName.empty() && r.ver.empty();
    }
    return false;
}

bool ModMatches(const Row& r) {
    if (g_fMod.empty()) return true;
    if (g_fMod == "Ja") return !r.modded.empty() && r.modded != "Nee";
    return r.modded == g_fMod;
}

// All rows for the current filters, in drawing order.
void BuildView() {
    const auto& ps = games::Profiles();
    std::vector<Row> all = g_lobbies;
    all.insert(all.end(), g_servers.begin(), g_servers.end());
    for (auto& r : all) r.fav = IsFav(r.key);
    if (g_source == 4)
        for (const auto& f : g_favs) {
            bool seen = false;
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
    g_view.clear();
    std::set<std::string> modes, mods;
    std::wstring needle = LowerW(g_search);
    for (const auto& r : all) {
        if (g_filter >= 0 && r.game != ps[g_filter].id) continue;
        if (g_source == 1 && r.source != servers::kSteam) continue;
        if (g_source == 2 && r.source != servers::kLan) continue;
        if (g_source == 3 && r.source != servers::kInternet) continue;
        if (g_source == 4 && !r.fav) continue;
        if (!r.mode.empty()) modes.insert(r.mode);  // the menus offer what the game and source filters leave
        if (!r.modded.empty() && r.modded != "Nee" && r.modded != "Ja") mods.insert(r.modded);
        if (!g_fMode.empty() && r.mode != g_fMode) continue;
        if (!ModMatches(r)) continue;
        if (g_fNotFull && r.max > 0 && r.players >= r.max) continue;
        if (g_fNotEmpty && r.players <= 0) continue;
        if (g_fNoPw && r.pw) continue;
        if (!needle.empty() && LowerW(W(r.name)).find(needle) == std::wstring::npos &&
            LowerW(W(r.map)).find(needle) == std::wstring::npos)
            continue;
        g_view.push_back(r);
    }
    g_modeChoices.assign(modes.begin(), modes.end());
    g_modChoices.assign(mods.begin(), mods.end());
    std::stable_sort(g_view.begin(), g_view.end(), [](const Row& a, const Row& b) {
        bool fa = !a.friendName.empty(), fb = !b.friendName.empty();
        if (g_sortCol != kColInfo && fa != fb) return fa;  // friends stay on top
        if (g_sortCol < 0) {
            if (a.players != b.players) return a.players > b.players;
            if (a.ping != b.ping) return (unsigned)a.ping < (unsigned)b.ping;  // unknown (-1) last
            if (a.fav != b.fav) return a.fav;
            return SourceOrder(a.source) < SourceOrder(b.source);
        }
        bool ma = MissingCol(a, g_sortCol), mb = MissingCol(b, g_sortCol);
        if (ma != mb) return mb;
        int c = CompareCol(a, b, g_sortCol);
        if (c) return g_sortDesc ? c > 0 : c < 0;
        if (a.players != b.players) return a.players > b.players;
        return (unsigned)a.ping < (unsigned)b.ping;
    });
}

int g_perPage = 10;

// The third filter row starts here; the search box (a native EDIT) sits at its right end.
int JoinFilterTop() { return Top() + S(80); }
RECT JoinSearchRect(const RECT& cr) {
    int pad = S(20), y = JoinFilterTop();
    return Rc(cr.right - pad - S(220), y + S(2), cr.right - pad, y + S(28));
}

void PaintJoin(HDC dc, const RECT& cr) {
    int pad = S(20), y = Top();
    int x = pad;
    Text(dc, L"Game", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    Chip(dc, x, y, L"Alle", g_filter < 0, kFilter, -1);
    const auto& ps = games::Profiles();
    for (size_t i = 0; i < ps.size(); ++i) Chip(dc, x, y, W(ShortName(&ps[i])), g_filter == (int)i, kFilter, (int)i);
    y += S(38);
    x = pad;
    Text(dc, L"Bron", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    const wchar_t* sources[] = {L"ALLES", L"STEAM", L"LAN", L"INTERNET", L"FAVORIETEN"};
    for (int i = 0; i < 5; ++i) Chip(dc, x, y, sources[i], g_source == i, kSource, i);
    y += S(42);

    BuildView();  // before the filter row: its menus offer the values in the list
    y = JoinFilterTop();
    x = pad;
    Text(dc, L"Filter", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    Chip(dc, x, y, L"Mode: " + (g_fMode.empty() ? std::wstring(L"Alle") : W(g_fMode)) + L" \x25BE", !g_fMode.empty(),
         kModeMenu, 0, g_fBody);
    Chip(dc, x, y, L"Modded: " + (g_fMod.empty() ? std::wstring(L"Alle") : W(g_fMod)) + L" \x25BE", !g_fMod.empty(),
         kModMenu, 0, g_fBody);
    Chip(dc, x, y, L"Niet vol", g_fNotFull, kToggle, 0, g_fBody);
    Chip(dc, x, y, L"Niet leeg", g_fNotEmpty, kToggle, 1, g_fBody);
    Chip(dc, x, y, L"Zonder wachtwoord", g_fNoPw, kToggle, 2, g_fBody);
    RECT sr = JoinSearchRect(cr);
    Text(dc, L"Zoek", Rc(sr.left - S(44), y, sr.left - S(6), y + S(30)), g_fSmall, kMuted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    y += S(42);

    int listBottom = cr.bottom - S(70);
    RECT box = Rc(pad, y, cr.right - pad, listBottom);
    Round(dc, box, kPanel, kPanel, 10);
    int L = box.left + S(12), Rr = box.right - S(12);
    int cx[kCols + 1];
    cx[kCols] = Rr;
    cx[kColInfo] = Rr - S(112);
    cx[kColSrc] = cx[kColInfo] - S(66);
    cx[kColPing] = cx[kColSrc] - S(50);
    cx[kColPlayers] = cx[kColPing] - S(68);
    cx[kColMod] = cx[kColPlayers] - S(100);
    cx[kColMode] = cx[kColMod] - S(96);
    cx[kColMap] = cx[kColMode] - S(132);
    cx[kColGame] = L;
    cx[kColName] = L + S(84);
    const wchar_t* heads[kCols] = {L"GAME", L"NAAM", L"MAP", L"MODE", L"MODDED", L"SPELERS", L"PING", L"BRON",
                                   L"VRIEND / VERSIE"};
    int hy = y + S(8);
    for (int c = 0; c < kCols; ++c) {
        std::wstring label = heads[c];
        if (c == g_sortCol) label += g_sortDesc ? L" \x25BC" : L" \x25B2";
        Text(dc, label, Rc(cx[c], hy, cx[c + 1] - S(4), hy + S(18)), g_fSmall, c == g_sortCol ? kText : kAccent,
             DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        AddHit(Rc(cx[c] - S(4), y + S(2), cx[c + 1] - S(4), hy + S(22)), kSortCol, c);
    }
    Fill(dc, Rc(box.left, hy + S(24), box.right, hy + S(25)), kLine);
    int ry = hy + S(28);
    g_perPage = std::max(1, (int)(listBottom - ry) / S(30));
    g_scroll = std::max(0, std::min(g_scroll, std::max(0, (int)g_view.size() - g_perPage)));
    if (g_view.empty()) {
        std::wstring msg;
        bool filtered = !g_fMode.empty() || !g_fMod.empty() || g_fNotFull || g_fNotEmpty || g_fNoPw || !g_search.empty();
        if (g_source == 4)
            msg = L"Nog geen favorieten. Selecteer een game en druk op Favoriet, of voeg er een toe met Adres...";
        else if (g_scanning || g_steamStatus.find("zoeken") != std::string::npos)
            msg = L"Zoeken...";
        else if (filtered)
            msg = L"Niets dat bij de filters past. Zet een filter uit om meer te zien.";
        else
            msg = L"Niets gevonden. Iemand moet eerst hosten, of druk op Verversen.";
        Text(dc, msg, Rc(L, ry + S(10), Rr, ry + S(40)), g_fBody, kMuted);
    }
    for (int k = g_scroll; k < (int)g_view.size() && ry + S(30) <= listBottom; ++k) {
        const Row& l = g_view[k];
        RECT row = Rc(box.left + S(2), ry, box.right - S(2), ry + S(30));
        bool sel = RowId(l) == g_selId;
        Fill(dc, row, sel ? kSel : ((k % 2) ? kRowAlt : kPanel));
        COLORREF c = !l.online ? kMuted : l.friendName.empty() ? kText : kGreen;
        auto cell = [&](int col, const std::wstring& s, COLORREF colr) {
            Text(dc, s, Rc(cx[col], ry, cx[col + 1] - S(8), ry + S(30)), g_fBody, colr,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        };
        cell(kColGame, W(ShortName(games::ById(l.game))), kMuted);
        std::wstring name = (l.fav ? L"\x2605 " : L"") + (l.pw ? std::wstring(L"[ww] ") : L"") +
                            W(l.name.empty() ? l.key : l.name);
        cell(kColName, name, c);
        cell(kColMap, W(l.map), c);
        cell(kColMode, W(l.mode), c);
        cell(kColMod, W(l.modded), l.modded == "Nee" ? kMuted : c);
        std::wstring pl;
        if (l.players >= 0) pl = std::to_wstring(l.players) + (l.max > 0 ? L"/" + std::to_wstring(l.max) : L"");
        cell(kColPlayers, pl, c);
        cell(kColPing, l.ping >= 0 ? std::to_wstring(l.ping) : L"", c);
        cell(kColSrc, SourceName(l.source), l.source == servers::kSteam ? kAccent : kMuted);
        cell(kColInfo, W(l.friendName.empty() ? l.ver : l.friendName), l.friendName.empty() ? kMuted : kGreen);
        AddHit(row, kRow, k);
        ry += S(30);
    }
    int by = cr.bottom - S(56);
    int bx = pad;
    Button(dc, Rc(bx, by, bx + S(120), by + S(40)), L"JOIN", true, kJoinBtn, 0, g_fTab);
    bx += S(128);
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), L"Verversen", false, kRefresh, 0, g_fBody);
    bx += S(118);
    const Row* sel = Selected();
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), sel && sel->fav ? L"\x2605 Favoriet" : L"\x2606 Favoriet", false,
           kFavBtn, 0, g_fBody, sel != nullptr);
    bx += S(118);
    Button(dc, Rc(bx, by, bx + S(110), by + S(40)), L"Adres...", false, kAddrBtn, 0, g_fBody);
    bx += S(124);
    Text(dc,
         g_status.empty() ? L"Groen = vrienden, \x2605 = favoriet, [ww] = wachtwoord. Klik een kolomkop om te sorteren."
                          : W(g_status),
         Rc(bx, by, cr.right - pad, by + S(40)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

// The Mode / Modded menus: "Alle" plus the values in the current list. Returns the choice, or false.
bool PickFromMenu(const RECT& at, const std::vector<std::string>& extra, const std::vector<std::string>& items,
                  const std::string& current, std::string* out) {
    HMENU m = CreatePopupMenu();
    std::vector<std::string> all = {""};
    all.insert(all.end(), extra.begin(), extra.end());
    all.insert(all.end(), items.begin(), items.end());
    for (size_t i = 0; i < all.size(); ++i) {
        std::wstring label = all[i].empty() ? L"Alle" : all[i] == "Ja" ? L"Ja (elke mod)" : W(all[i]);
        AppendMenuW(m, MF_STRING | (all[i] == current ? MF_CHECKED : 0), 1000 + i, label.c_str());
        if (i == extra.size() && !items.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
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
    l.firstRow = l.panel.top + S(64);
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
    // Netwerk first: hosting from TwoFly is LAN or Steam (never a public internet server).
    std::vector<FieldRow> rows = {
        {L"Netwerk", g_hNet, f != nullptr, true},
        {L"Wie mag joinen (Steam)", g_hWho, f != nullptr, true},
        {f ? f->nameLabel : L"", g_hName, f && f->name, false},
        {L"Map", g_hMap, f && f->map, true},
        {L"Speltype", g_hType, f && f->type, true},
        {L"Max. spelers", g_hMax, f && f->max, true},
        {L"Wachtwoord (optioneel)", g_hPass, f && f->pass, false}};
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
    return n > 8 ? S(34) : S(40);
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

// Netwerk / Wie mag joinen: enabled only where the game takes the choice from TwoFly; who only for Steam.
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

void FillHostForm() {
    g_formGame = -1;
    const games::HostForm* f = CurrentForm();  // recomputed for the installed version
    g_formGame = g_hostPick;
    if (!f) return;
    g_formFresh = games::HostSwitches(g_games[g_hostPick]);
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
    std::wstring net = ini(L"net", L"lan"), who = ini(L"who", L"all");
    // GTA2: older versions host over what was last chosen in GTA2 itself, so show that; newer ones start from it
    if (sec == L"gta2" && (!g_formFresh || ini(L"net", L"").empty())) {
        int cur = games::Gta2Protocol();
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

void LayoutControls() {
    RECT cr;
    GetClientRect(g_wnd, &cr);
    bool host = g_screen == kHost;
    if (host && g_formGame != g_hostPick) FillHostForm();
    HostLayout l = HostGeometry(cr);
    int y = l.firstRow, pitch = RowPitch();
    for (const auto& r : HostRows()) {
        bool show = host && r.on;
        if (show) {
            SetWindowPos(r.h, nullptr, l.ctrlX, y, l.ctrlW, r.combo ? S(300) : S(28), SWP_NOZORDER | SWP_NOACTIVATE);
            y += pitch;
        }
        ShowWindow(r.h, show ? SW_SHOWNA : SW_HIDE);
    }
    bool set = g_screen == kSettings;
    int pad = S(20), top = Top();
    int y2 = top + S(232);
    SetWindowPos(g_sGame, nullptr, pad + S(70), y2 + S(26), S(240), S(300), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(g_sLogs, nullptr, pad + S(330), y2 + S(28), S(200), S(24), SWP_NOZORDER | SWP_NOACTIVATE);
    int msgTop = y2 + S(84), msgBottom = cr.bottom - S(76);
    SetWindowPos(g_sMsg, nullptr, pad, msgTop, cr.right - 2 * pad, std::max(S(60), msgBottom - msgTop),
                 SWP_NOZORDER | SWP_NOACTIVATE);
    for (HWND h : {g_sGame, g_sLogs, g_sMsg}) ShowWindow(h, set ? SW_SHOWNA : SW_HIDE);
    RECT js = JoinSearchRect(cr);
    SetWindowPos(g_jSearch, nullptr, js.left, js.top, js.right - js.left, js.bottom - js.top, SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_jSearch, g_screen == kJoin ? SW_SHOWNA : SW_HIDE);
}

void PaintHost(HDC dc, const RECT& cr) {
    int pad = S(20), y = Top() + S(4);
    Text(dc, L"KIES EEN GAME", Rc(pad, y, pad + S(240), y + S(18)), g_fSmall, kAccent);
    y += S(26);
    std::vector<int> list;
    for (size_t i = 0; i < g_games.size(); ++i)
        if (g_games[i].profile) list.push_back((int)i);
    if (g_hostPick < 0 && !list.empty()) g_hostPick = list[0];
    for (int i : list) {
        RECT r = Rc(pad, y, pad + S(240), y + S(42));
        bool on = i == g_hostPick;
        Round(dc, r, on ? kAccent : kPanel, on ? kAccent : kLine, 8);
        Text(dc, g_games[i].name, Rc(r.left + S(12), r.top, r.right - S(8), r.bottom), g_fBody,
             on ? kDarkText : kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        AddHit(r, kHostPick, i);
        y += S(48);
    }
    HostLayout l = HostGeometry(cr);
    Round(dc, l.panel, kPanel, kPanel, 10);
    if (g_hostPick < 0) {
        Text(dc, L"Geen bekende games gevonden.", Rc(l.x, l.panel.top + S(20), l.panel.right, l.panel.top + S(50)),
             g_fBody, kMuted);
        return;
    }
    const auto& g = g_games[g_hostPick];
    int r = l.panel.right - S(22);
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
    // Notes stay left of the HOST button; each is measured so they never overlap.
    int nr = r - S(220);
    auto note = [&](const std::wstring& t, COLORREF c) {
        if (t.empty()) return;
        RECT m = Rc(l.x, 0, nr, 0);
        SelectObject(dc, g_fSmall);
        DrawTextW(dc, t.c_str(), -1, &m, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        Text(dc, t, Rc(l.x, ry, nr, ry + (m.bottom - m.top) + S(2)), g_fSmall, c, DT_LEFT | DT_WORDBREAK);
        ry += (m.bottom - m.top) + S(8);
    };
    ry += S(2);
    note(games::HostNetNote(g, net, who), kText);
    note(form ? form->note : L"", kMuted);
    note(!form || !form->netEnabled ? L"Je speelt zelf mee. Zodra je game open staat, zien anderen hem in TwoFly onder JOIN. "
                                       L"TwoFly blijft open terwijl je speelt."
         : net == L"lan" && (id != "cod4" || games::HostSwitches(g)) ? L"Je speelt zelf mee. Spelers op je netwerk zien je game in TwoFly onder JOIN (LAN). "
                         L"TwoFly blijft open terwijl je speelt."
                       : L"Je speelt zelf mee. Zodra je game open staat, zien je vrienden hem in TwoFly onder JOIN, "
                         L"en in Steam onder \"Join game\". TwoFly blijft open terwijl je speelt.",
         kMuted);
    Button(dc, Rc(r - S(200), by, r, by + S(54)), L"HOST", true, kHostGo, g_hostPick, g_fBig);
}

void HostGo(int index) {
    if (index < 0 || index >= (int)g_games.size() || !g_games[index].profile) return;
    const auto& p = *g_games[index].profile;
    if (index != g_hostPick || g_formGame != g_hostPick) return;  // the form shows another game
    const games::HostForm& f = g_form;
    games::HostValues v;
    auto pick = [](HWND h, const std::vector<games::Choice>& list) {
        int i = (int)SendMessageW(h, CB_GETCURSEL, 0, 0);
        return i >= 0 && i < (int)list.size() ? std::wstring(list[i].id) : std::wstring();
    };
    std::wstring sec = W(p.id);
    if (f.name) v["name"] = GetText(g_hName);
    if (f.map) v["map"] = pick(g_hMap, f.maps);
    if (f.type) v["type"] = pick(g_hType, f.types);
    if (f.max) {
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
    for (const char* k : {"name", "map", "type", "max"})  // never the password
        if (v.count(k)) util::IniSet(L"host.ini", sec, W(k).c_str(), v[k]);
    util::IniSet(L"host.ini", sec, L"net", pick(g_hNet, f.nets));
    util::IniSet(L"host.ini", sec, L"who", pick(g_hWho, f.whos));
    std::wstring args;
    games::Env env;
    games::HostCommand(g_games[index], v, &args, &env);
    StartGame(index, args, env, "Hosten");
}

// ---------------------------------------------------------------- INSTELLINGEN

void PaintSettings(HDC dc, const RECT& cr) {
    int pad = S(20), y = Top() + S(4), r = cr.right - pad;
    // TwoFly bijwerken
    Text(dc, L"TWOFLY BIJWERKEN", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    std::wstring line = L"Deze versie: v" + W(TWOFLY_VERSION) + L"   ·   Nieuwste release: ";
    if (g_checking || g_startupUpdate) line += L"controleren...";
    else line += g_latest.empty() ? L"onbekend" : L"v" + W(g_latest);
    Text(dc, line, Rc(pad, y + S(22), r, y + S(46)), g_fBody, kText);
    bool newer = !g_latest.empty() && games::CompareVersions(g_latest, TWOFLY_VERSION) > 0;
    Button(dc, Rc(pad, y + S(52), pad + S(150), y + S(88)), L"Nu controleren", false, kCheckUpdate, 0, g_fBody,
           !g_checking && !g_updating);
    Button(dc, Rc(pad + S(158), y + S(52), pad + S(308), y + S(88)), g_updating ? L"BIJWERKEN..." : L"BIJWERKEN", true,
           kDoUpdate, 0, g_fButton, newer && !g_updating);
    Text(dc, W(g_updateMsg), Rc(pad + S(324), y + S(52), r, y + S(88)), g_fSmall, kMuted,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    // Logs
    y += S(112);
    Text(dc, L"LOGS", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    Text(dc, L"Loglocatie: " + util::LogDir(), Rc(pad, y + S(22), r, y + S(46)), g_fBody, kText, DT_LEFT | DT_SINGLELINE | DT_PATH_ELLIPSIS);
    Button(dc, Rc(pad, y + S(52), pad + S(130), y + S(88)), L"Wijzigen...", false, kLogPick, 0, g_fBody);
    Button(dc, Rc(pad + S(138), y + S(52), pad + S(268), y + S(88)), L"Standaard", false, kLogDefault, 0, g_fBody);
    Button(dc, Rc(pad + S(276), y + S(52), pad + S(406), y + S(88)), L"Logs openen", false, kLogOpen, 0, g_fBody);
    // Debuglogs sturen (controls: game choice, checkbox, message)
    y += S(120);
    Text(dc, L"DEBUGLOGS STUREN", Rc(pad, y, r, y + S(18)), g_fSmall, kAccent);
    Text(dc, L"Over", Rc(pad, y + S(26), pad + S(66), y + S(54)), g_fBody, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Text(dc, L"Bericht aan de makers (max. 1800 tekens): wat ging er mis, wat deed je net?",
         Rc(pad, y + S(60), r, y + S(82)), g_fSmall, kMuted);
    int by = cr.bottom - S(64);
    Button(dc, Rc(pad, by, pad + S(170), by + S(40)), g_sending ? L"VERSTUREN..." : L"VERSTUREN", true, kSend, 0,
           g_fButton, !g_sending);
    Text(dc, W(g_sendMsg.empty() ? "Je ziet eerst precies wat er verstuurd wordt." : g_sendMsg),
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
        case kJoin: return L"join";
        case kHost: return L"host";
        case kSettings: return L"instellingen";
        default: return L"games";
    }
}

void StartUpdate(bool userClick) {
    if (g_updating) return;
    g_updating = true;
    if (!userClick) g_startupUpdate = true;
    g_updateMsg = userClick ? "bijwerken..." : "";
    HWND wnd = g_wnd;
    std::thread([wnd, userClick] {
        std::string msg;
        auto mayRestart = [] {
            if (g_gameRunning) return false;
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
        g_sendMsg = "Schrijf een bericht of stuur logs mee";
        return;
    }
    std::wstring gameLine = L"TwoFly zelf";
    std::string gameText = "TwoFly";
    if (gameIndex >= 0) {
        const auto& g = g_games[gameIndex];
        gameLine = g.name + (g.localVersion.empty() ? L"" : L" v" + W(g.localVersion));
        gameText = util::N(gameLine);
    }
    std::wstring c = L"Dit gaat naar het TwoFly-kanaal op Discord (de makers lezen mee):\n\n";
    c += L"Bericht: " + (msg.empty() ? std::wstring(L"(leeg)") : msg.substr(0, 300) + (msg.size() > 300 ? L"..." : L"")) + L"\n";
    c += L"TwoFly-versie: v" + W(TWOFLY_VERSION) + L"\n";
    c += L"Over: " + gameLine + L"\n";
    if (files.empty()) {
        c += L"Logbestanden: geen\n";
    } else {
        c += L"Logbestanden (van elk de laatste 1 MB, als logs.zip):\n";
        for (const auto& f : files)
            c += L"   " + f.path + L"  (" + std::to_wstring((f.size + 1023) / 1024) + L" KB)\n";
        c += L"\nLet op: logs kunnen je Windows-naam, je Steam-naam en IP-adressen bevatten.\n";
    }
    c += L"\nVersturen?";
    if (MessageBoxW(g_wnd, c.c_str(), L"TwoFly: debuglogs sturen", MB_YESNO | MB_ICONINFORMATION | MB_DEFBUTTON2) !=
        IDYES) {
        g_sendMsg = "Niet verstuurd";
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
                err = "logs inpakken mislukt (tar.exe)";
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
    d->SetTitle(L"Kies een map voor de logs van TwoFly");
    if (SUCCEEDED(d->Show(g_wnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                util::SetLogDir(path);
                util::Log("loglocatie: " + util::N(path));
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    d->Release();
}

// ---------------------------------------------------------------- small modal dialog (address / password)

struct DlgState {
    int mode = 0;  // 0 address (game + ip:port; Join / Favoriet), 1 password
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
            if (id == IDOK || id == IDCANCEL || id == 3) {
                g_dlg->button = id;
                g_dlg->text = GetText(g_dlg->edit);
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
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool AskText(int mode, const std::wstring& title, const std::wstring& label, std::string* game, std::wstring* text,
             int* button) {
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
            if (id != "cod4" && id != "cod2" && id != "gta2") continue;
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
        make(L"BUTTON", L"Favoriet", WS_TABSTOP, x + bw + S(8), y, bw, S(30), 3);
    } else {
        make(L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, x, y, bw, S(30), IDOK);
    }
    make(L"BUTTON", L"Annuleren", WS_TABSTOP, x + cw - bw, y, bw, S(30), IDCANCEL);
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

void AddressDialog() {
    std::string game;
    std::wstring text;
    int button = 0;
    if (!AskText(0, L"Server op adres", L"Adres (ip:poort, bijvoorbeeld 192.168.1.10:28960)", &game, &text, &button))
        return;
    std::string host;
    unsigned short port = 0;
    unsigned short def = servers::DefaultPort(game);
    if (!servers::ParseAddress(util::N(text), &host, &port, def)) {
        g_status = "Dat adres snap ik niet: gebruik ip:poort";
        return;
    }
    std::string addr = port ? host + ":" + std::to_string(port) : host;
    if (button == 3) {
        Row r;
        r.game = game;
        r.key = addr;
        r.name = addr;
        if (!IsFav(addr)) ToggleFav(r);
        else g_status = "Staat al in je favorieten: " + addr;
        if (game == "cod4" || game == "cod2") ScanServers();  // ask it right away
        return;
    }
    JoinAddress(game, addr, addr, false);
}

void RowMenu(POINT screen) {
    const Row* sel = Selected();
    if (!sel) return;
    Row r = *sel;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_JOIN, L"Join");
    AppendMenuW(m, MF_STRING | (r.key.empty() ? MF_GRAYED : 0), IDM_FAV, r.fav ? L"Favoriet uit" : L"Favoriet aan");
    AppendMenuW(m, MF_STRING | (r.address.empty() ? MF_GRAYED : 0), IDM_COPY, L"Adres kopiëren");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, g_wnd, nullptr);
    DestroyMenu(m);
    if (cmd == IDM_JOIN) JoinSelected();
    if (cmd == IDM_FAV) ToggleFav(r);
    if (cmd == IDM_COPY && OpenClipboard(g_wnd)) {
        std::wstring t = W(r.address);
        EmptyClipboard();
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
        if (g) {
            memcpy(GlobalLock(g), t.c_str(), (t.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(g);
            if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
        }
        CloseClipboard();
        g_status = "Gekopieerd: " + r.address;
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

// UPDATEN: TwoFly itself does what the game's own updater does (gameupdate.cpp), on a worker thread, with the
// progress on the card. The game is never started; TwoFly stays open.
void UpdateGame(int index) {
    if (index < 0 || index >= (int)g_games.size() || !g_games[index].profile) return;
    if (g_gameUpdating.count(index)) return;
    const auto& g = g_games[index];
    if (g_run.count > 0 && g_run.game == index) {
        g_status = util::N(g.name) + " draait nog: sluit de game eerst, dan kan hij worden bijgewerkt";
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    g_gameUpdErr.erase(index);
    g_gameUpdating[index] = 0;
    g_status = util::N(g.name) + " wordt bijgewerkt";
    util::Log("bijwerken: " + util::N(g.exe));
    games::Game copy = g;
    HWND wnd = g_wnd;
    std::thread([copy, wnd] {
        int last = -1;
        auto progress = [&](int pct) {
            pct = std::max(0, std::min(99, pct));
            if (pct == last) return;
            last = pct;
            auto* u = new GameUpd{copy.exe, pct};
            if (!PostMessageW(wnd, WM_GAMEUPDPROG, 0, (LPARAM)u)) delete u;
        };
        auto* u = new GameUpd{copy.exe, 100};
        u->ok = gameupdate::Run(copy, progress, &u->msg);
        if (!PostMessageW(wnd, WM_GAMEUPDATED, 0, (LPARAM)u)) delete u;
    }).detach();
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
    PaintBand(dc, cr);  // last: the games grid scrolls under it
    if (g_screen == kGames || g_screen == kHost) {
        std::wstring foot = L"twofly v" + W(TWOFLY_VERSION) + L"  ·  " + g_folder;
        if (g_startupUpdate) foot += L"  ·  updates...";
        else if (!g_updateMsg.empty()) foot += L"  ·  " + W(g_updateMsg);
        if (!g_status.empty()) foot = W(g_status);
        Text(dc, foot, Rc(S(20), cr.bottom - S(28), cr.right - S(20), cr.bottom - S(6)), g_fSmall, kMuted,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    if (g_screen == kSettings)
        Text(dc, L"twofly v" + W(TWOFLY_VERSION), Rc(S(20), cr.bottom - S(22), cr.right - S(20), cr.bottom - S(4)),
             g_fSmall, kMuted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

// ---------------------------------------------------------------- window

void Go(Screen s) {
    g_screen = s;
    g_scroll = 0;
    if (s == kJoin && !g_steamProc) StartSteam();
    if (s == kJoin && !g_scanning && g_servers.empty() && g_scanId == 0) ScanServers();
    LayoutControls();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void DoAction(const Hit& h, bool dbl) {
    switch (h.action) {
        case kAccept: Go(kGames); break;
        case kTabGames: Go(kGames); break;
        case kTabJoin: Go(kJoin); break;
        case kTabHost: Go(kHost); break;
        case kTabSettings:
            Go(kSettings);
            if (g_latest.empty() && !g_startupUpdate) StartCheck();
            break;
        case kPlay: StartGame(h.arg, g_games[h.arg].profile->playArgs, {}, "Spelen"); break;
        case kSettingsGame: StartGame(h.arg, L"", {}, g_games[h.arg].profile ? "Instellingen" : "Gestart"); break;
        case kUpdateGame: UpdateGame(h.arg); break;
        case kFilter:
            g_filter = h.arg;
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kSource:
            g_source = h.arg;
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kSortCol:
            if (g_sortCol == h.arg) g_sortDesc = !g_sortDesc;
            else g_sortCol = h.arg, g_sortDesc = h.arg == kColPlayers;  // most players first
            g_scroll = 0;
            SaveJoinPrefs();
            break;
        case kModeMenu:
        case kModMenu: {
            std::string pick;
            bool mode = h.action == kModeMenu;
            if (PickFromMenu(h.r, mode ? std::vector<std::string>() : std::vector<std::string>{"Nee", "Ja"},
                             mode ? g_modeChoices : g_modChoices, mode ? g_fMode : g_fMod, &pick)) {
                (mode ? g_fMode : g_fMod) = pick;
                g_scroll = 0;
                SaveJoinPrefs();
            }
            break;
        }
        case kToggle:
            if (h.arg == 0) g_fNotFull = !g_fNotFull;
            if (h.arg == 1) g_fNotEmpty = !g_fNotEmpty;
            if (h.arg == 2) g_fNoPw = !g_fNoPw;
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
        case kHostGo: HostGo(h.arg); break;
        case kCheckUpdate: StartCheck(); break;
        case kDoUpdate: StartUpdate(true); break;
        case kLogPick: PickLogFolder(); break;
        case kLogDefault:
            util::SetLogDir(L"");
            break;
        case kLogOpen: ShellExecuteW(g_wnd, L"open", util::LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kSend: SendFeedback(); break;
        default: break;
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void SaveScreenshot(const std::wstring& path) {
    RECT cr;
    GetClientRect(g_wnd, &cr);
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
    Paint(m, cr);
    // the native controls (host form, INSTELLINGEN) on top, as on screen
    for (HWND c = GetWindow(g_wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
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
    SetWindowTextW(g_sLogs, L"Logs meesturen");
    SetWindowTheme(g_sLogs, L"", L"");  // classic look, so WM_CTLCOLORSTATIC colours its text
    SendMessageW(g_sLogs, BM_SETCHECK, BST_CHECKED, 0);
    g_jSearch = make(L"EDIT", WS_BORDER | ES_AUTOHSCROLL, IDC_J_SEARCH);
    SendMessageW(g_jSearch, EM_LIMITTEXT, 40, 0);
    SendMessageW(g_jSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"naam of map");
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
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_J_SEARCH && HIWORD(wp) == EN_CHANGE) {
                wchar_t buf[64];
                GetWindowTextW(g_jSearch, buf, 64);
                if (g_search != buf) {
                    g_search = buf;
                    g_scroll = 0;
                    SaveJoinPrefs();
                    InvalidateRect(h, nullptr, FALSE);
                }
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
            if (g_screen == kJoin) g_scroll = std::max(0, g_scroll + d * 3);
            if (g_screen == kGames) g_scroll = std::max(0, g_scroll + d * S(60));
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (g_screen == kSplash && (wp == VK_RETURN || wp == VK_SPACE)) Go(kGames);
            if (g_screen == kJoin && wp == VK_F5) DoAction(Hit{{}, kRefresh, 0}, false);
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
            if (wp < g_games.size()) {
                g_games[wp].localVersion = v->local;
                g_games[wp].latestVersion = v->latest;
                g_games[wp].updateBlock = v->block;
                // the HOST form depends on the installed version (old exes get the old command lines)
                if ((int)wp == g_hostPick && g_formGame == g_hostPick && g_formFresh != (int)games::HostSwitches(g_games[wp])) {
                    g_formGame = -1;
                    LayoutControls();
                }
                util::Log("versie " + util::N(g_games[wp].file) + ": lokaal '" + v->local + "', nieuwste '" +
                          v->latest + "'" + (v->block.empty() ? "" : ", updaten kan niet: " + v->block));
            }
            if (v->initial && --g_versionsPending == 0) {
                // Background tests: TWOFLY_TEST_UPDATEGAME=<game id> presses UPDATEN once all versions are known.
                wchar_t id[32];
                DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_UPDATEGAME", id, 32);
                if (n && n < 32) UpdateGame(FindInstalled(util::N(std::wstring(id, n))));
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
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
                if (u->ok) g_gameUpdErr.erase(i);
                else g_gameUpdErr[i] = u->msg;
                g_status = util::N(g.name) + (u->ok ? ": " : ": update mislukt, ") + u->msg;
                WIN32_FILE_ATTRIBUTE_DATA fa;
                if (GetFileAttributesExW(g.exe.c_str(), GetFileExInfoStandard, &fa))
                    g.size = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
                ReadVersionsAsync(i, false);  // the card turns "Up-to-date" from the version the game now has
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_GAMEEXIT:
            if (g_run.count > 0) --g_run.count;
            if (g_run.count == 0) {
                g_gameRunning = false;
                KillTimer(h, 2);
                g_status = "Klaar met " + util::N(g_run.name) + ". Welkom terug!";
                if (!g_steamProc) StartSteam();
            }
            ReadVersionsAsync(g_run.game, false);  // it may have updated itself
            LayoutControls();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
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
                g_updateMsg = games::CompareVersions(g_latest, TWOFLY_VERSION) > 0 ? "er is een nieuwe versie"
                                                                                  : "je hebt de nieuwste versie";
            } else {
                g_updateMsg = "geen verbinding met GitHub";
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_FEEDBACK: {
            std::unique_ptr<std::string> s((std::string*)lp);
            g_sending = false;
            g_sendMsg = wp ? "Verstuurd. Bedankt!" : "Niet verstuurd: " + *s;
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
                if (GetEnvironmentVariableW(L"TWOFLY_SCREENSHOT", buf, MAX_PATH)) SaveScreenshot(buf);
                DestroyWindow(h);
            }
            if (wp == 2) InvalidateRect(h, nullptr, FALSE);  // the running time in the bar
            if (wp == 3) {
                KillTimer(h, 3);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_DESTROY:
            StopSteam();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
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
    // Test of the feedback request without UI and without sending: only with TWOFLY_FEEDBACK_DRYRUN=1.
    if (argc >= 2 && std::wstring(argv[1]) == L"--feedback-dryrun" && Env(L"TWOFLY_FEEDBACK_DRYRUN") == L"1") {
        auto files = feedback::CollectLogs({util::LogDir()});
        std::wstring zip = util::DataDir() + L"\\cache\\feedback-logs.zip";
        std::string err;
        bool ok = feedback::Zip(files, zip) && feedback::Send("**TwoFly v" TWOFLY_VERSION "** · test\nDry-run", zip, &err);
        DeleteFileW(zip.c_str());
        return ok ? 0 : 1;
    }
    g_inst = inst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    util::Log(std::string("start, versie ") + TWOFLY_VERSION);
    update::CleanupOld();
    g_folder = Env(L"TWOFLY_GAMES_DIR");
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
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"TwoFly v2 - Twee vliegen in één klap",
                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, work.left + (work.right - work.left - w) / 2,
                            work.top + (work.bottom - work.top - hgt) / 2, w, hgt, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    g_scale = GetDpiForWindow(g_wnd) / 96.0;
    MakeFonts();
    CreateControls();
    MakeFonts();  // sets the font on the new controls

    LoadGames();
    FillSettingsGames();
    StartSteam();
    StartUpdate(false);  // on a thread: the splash shows at once

    std::wstring tab = Env(L"TWOFLY_TAB");
    LoadJoinPrefs();
    // Background tests: TWOFLY_SORT=<column 0-8>[d] and TWOFLY_JOIN_MODE / _MODDED / _SEARCH (not saved).
    std::wstring sortEnv = Env(L"TWOFLY_SORT");
    if (!sortEnv.empty()) g_sortCol = std::max(-1, std::min((int)kCols - 1, _wtoi(sortEnv.c_str()))), g_sortDesc = sortEnv.back() == L'd';
    if (!Env(L"TWOFLY_JOIN_MODE").empty()) g_fMode = util::N(Env(L"TWOFLY_JOIN_MODE"));
    if (!Env(L"TWOFLY_JOIN_MODDED").empty()) g_fMod = util::N(Env(L"TWOFLY_JOIN_MODDED"));
    if (!Env(L"TWOFLY_JOIN_SEARCH").empty()) g_search = Env(L"TWOFLY_JOIN_SEARCH");
    SetWindowTextW(g_jSearch, g_search.c_str());
    std::wstring src = Env(L"TWOFLY_SOURCE");
    const wchar_t* srcNames[] = {L"alles", L"steam", L"lan", L"internet", L"favorieten"};
    for (int i = 0; i < 5; ++i)
        if (src == srcNames[i]) g_source = i;
    std::wstring hostGame = Env(L"TWOFLY_HOSTGAME");
    if (!hostGame.empty()) g_hostPick = FindInstalled(util::N(hostGame));
    if (tab == L"games") Go(kGames);
    if (tab == L"join") Go(kJoin);
    if (tab == L"host") Go(kHost);
    if (tab == L"instellingen" || tab == L"settings") {
        Go(kSettings);
        if (!g_startupUpdate) StartCheck();
    }
    bool test = Env(L"TWOFLY_TESTMODE") == L"1";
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
    CoUninitialize();
    return 0;
}
