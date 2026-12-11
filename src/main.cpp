// TwoFly v2: one launcher for all of Peter's multiplayer games.
// Opening screen as on the old TwoFly CD, then three tabs: GAMES, JOIN and HOST.
// The games themselves are not changed: TwoFly starts their exe with the right command line.
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "games.h"
#include "resource.h"
#include "util.h"

#ifndef TWOFLY_VERSION
#define TWOFLY_VERSION "0.0.0-dev"
#endif

int RunSteamWorker(const std::wstring& dllPath);

namespace {

// ---------------------------------------------------------------- state

enum Screen { kSplash, kGames, kJoin, kHost };
enum Action {
    kNone, kAccept, kTabGames, kTabJoin, kTabHost, kPlay, kSettings, kFilter, kRow, kJoinBtn, kRefresh,
    kHostPick, kHostGo, kOpenFolder
};

constexpr UINT WM_STEAMLINE = WM_APP + 1;   // LPARAM std::string*
constexpr UINT WM_VERSIONS = WM_APP + 2;    // WPARAM index, LPARAM std::pair<std::string,std::string>*
constexpr UINT WM_GAMEEXIT = WM_APP + 3;

const COLORREF kSplashBg = RGB(74, 247, 231), kSplashText = RGB(0, 61, 26), kSplashGreen = RGB(0, 107, 46),
               kLink = RGB(208, 0, 0);
const COLORREF kBg = RGB(14, 31, 29), kPanel = RGB(22, 48, 44), kAccent = RGB(72, 245, 230),
               kGreen = RGB(31, 193, 90), kText = RGB(230, 245, 242), kMuted = RGB(159, 194, 188),
               kAmber = RGB(245, 185, 66), kRowAlt = RGB(19, 41, 38), kSel = RGB(36, 80, 73),
               kDarkText = RGB(6, 38, 18), kLine = RGB(46, 90, 83);

struct Lobby {
    std::string game, lobby, owner, name, map, players, max, ver, friendName, connect;
    bool pw = false;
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

std::wstring g_folder;
std::vector<games::Game> g_games;
int g_versionsPending = 0;
std::vector<Lobby> g_lobbies;
std::string g_steamStatus = "Steam: verbinden...";
std::string g_status;
int g_filter = -1;     // profile index, -1 = all
int g_sel = -1;        // index into the filtered lobby list
int g_scroll = 0;      // first visible row (JOIN) or pixel offset (GAMES)
int g_hostPick = -1;   // index into g_games
std::vector<Hit> g_hits;
std::vector<int> g_visibleRows;  // filtered lobby indexes, in drawing order

HANDLE g_steamProc, g_steamIn;
bool g_steamWanted = true;
HANDLE g_running;  // the game TwoFly started last, while it runs

int S(int v) { return (int)(v * g_scale + 0.5); }

std::wstring W(const std::string& s) { return util::W(s); }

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
    g_sel = -1;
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
    g_sel = -1;
    DWORD w;
    WriteFile(g_steamIn, "R\n", 2, &w, nullptr);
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
        Lobby l;
        l.game = f[1];
        l.lobby = f[2];
        l.owner = f[3];
        l.name = f[4];
        l.map = f[5];
        l.players = f[6];
        l.max = f[7];
        l.ver = f[8];
        l.friendName = f[9];
        l.connect = f[10];
        l.pw = f[11] == "1";
        g_lobbies.push_back(l);
        std::stable_sort(g_lobbies.begin(), g_lobbies.end(),
                         [](const Lobby& a, const Lobby& b) { return !a.friendName.empty() && b.friendName.empty(); });
    } else if (f[0] == "E") {
        int friends = 0;
        for (const auto& l : g_lobbies) friends += !l.friendName.empty();
        g_steamStatus = std::to_string(g_lobbies.size()) + (g_lobbies.size() == 1 ? " lobby" : " lobby's") +
                        " gevonden" + (friends ? ", " + std::to_string(friends) + " van vrienden" : std::string());
    }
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

void LoadGames() {
    g_games = games::Scan(g_folder);
    if (g_games.empty()) {
        // Started from somewhere else (a build folder): fall back to OneDrive\games.
        wchar_t buf[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"OneDrive", buf, MAX_PATH);
        if (n) {
            std::wstring alt = std::wstring(buf, n) + L"\\games";
            auto alt_games = games::Scan(alt);
            if (!alt_games.empty()) {
                g_folder = alt;
                g_games = alt_games;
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
            auto* v = new std::pair<std::string, std::string>(copy[i].localVersion, copy[i].latestVersion);
            if (!PostMessageW(wnd, WM_VERSIONS, i, (LPARAM)v)) delete v;
        }
    }).detach();
}

int FindInstalled(const std::string& id) {
    for (size_t i = 0; i < g_games.size(); ++i)
        if (g_games[i].profile && id == g_games[i].profile->id) return (int)i;
    return -1;
}

void StartGame(int index, const std::wstring& args, const char* what) {
    if (index < 0 || index >= (int)g_games.size()) return;
    const auto& g = g_games[index];
    StopSteam();  // the game runs Steam (Spacewar) itself
    HANDLE h = games::Launch(g, args);
    if (!h) {
        g_status = "Starten van " + util::N(g.name) + " is mislukt (zie logs\\twofly.log)";
        StartSteam();
        return;
    }
    g_status = std::string(what) + ": " + util::N(g.name) + (args.empty() ? "" : "  (" + util::N(args) + ")");
    if (g.cloudOnly) g_status += "  - OneDrive downloadt de game eerst, dat kan even duren";
    if (g_running) CloseHandle(g_running);
    g_running = h;
    HWND wnd = g_wnd;
    HANDLE wait;
    DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &wait, SYNCHRONIZE, FALSE, 0);
    std::thread([wait, wnd] {
        WaitForSingleObject(wait, INFINITE);
        CloseHandle(wait);
        PostMessageW(wnd, WM_GAMEEXIT, 0, 0);
    }).detach();
    g_steamWanted = false;  // Steam comes back when you return to TwoFly
    ShowWindow(g_wnd, SW_MINIMIZE);
}

std::wstring Replace(std::wstring s, const std::wstring& from, const std::wstring& to) {
    size_t p;
    while ((p = s.find(from)) != std::wstring::npos) s.replace(p, from.size(), to);
    return s;
}

void JoinSelected() {
    if (g_sel < 0 || g_sel >= (int)g_visibleRows.size()) {
        g_status = "Kies eerst een lobby in de lijst";
        return;
    }
    const Lobby& l = g_lobbies[g_visibleRows[g_sel]];
    const games::Profile* p = games::ById(l.game);
    int idx = p ? FindInstalled(p->id) : -1;
    if (idx < 0) {
        g_status = std::string("Je hebt ") + (p ? util::N(p->name) : "deze game") + " nog niet in de games-map";
        return;
    }
    std::wstring args;
    if (!l.connect.empty()) {
        args = W(l.connect);  // exactly what the host's game hands out for a Steam "Join game"
    } else {
        unsigned long long owner = std::strtoull(l.owner.c_str(), nullptr, 10);
        args = Replace(p->joinArgs, L"{lobby}", W(l.lobby));
        args = Replace(args, L"{account}", std::to_wstring((unsigned)(owner & 0xFFFFFFFFull)));
    }
    StartGame(idx, args, "Joinen");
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

void Button(HDC dc, RECT r, const std::wstring& label, bool filled, Action a, int arg = 0, HFONT f = nullptr) {
    if (filled)
        Round(dc, r, kGreen, kGreen, 8);
    else
        Round(dc, r, kPanel, kAccent, 8);
    Text(dc, label, r, f ? f : g_fButton, filled ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(r, a, arg);
}

RECT Rc(int l, int t, int r, int b) { return RECT{l, t, r, b}; }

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
    int known = 0;
    for (const auto& g : g_games) known += g.profile != nullptr;
    std::vector<std::wstring> lines = {L"TwoFly bevat;",
                                       L"*  " + std::to_wstring(known) + L" volledige multiplayer spellen",
                                       L"*  1 lobby-browser voor allemaal", L"*  0 CD's die je moet branden"};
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
    Text(dc, L"twofly v" + W(TWOFLY_VERSION) + L"  ·  better than Twylight",
         Rc(0, cr.bottom - S(28), w, cr.bottom - S(8)), g_fSmall, kSplashGreen, DT_CENTER | DT_SINGLELINE);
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
    for (T t : {T{L"GAMES", kGames, kTabGames}, T{L"JOIN", kJoin, kTabJoin}, T{L"HOST", kHost, kTabHost}}) {
        std::wstring label = t.label;
        if (t.s == kJoin && joinCount) label += L"  " + std::to_wstring(joinCount);
        int tw = TextWidth(dc, label, g_fTab) + S(36);
        RECT r = Rc(x, S(14), x + tw, S(50));
        bool on = g_screen == t.s;
        Round(dc, r, on ? kAccent : kPanel, kAccent, 8);
        Text(dc, label, r, g_fTab, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHit(r, t.a);
        x += tw + S(8);
    }
    Text(dc, W(g_steamStatus), Rc(x + S(16), S(14), cr.right - S(20), S(50)), g_fSmall, kMuted,
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

std::wstring SizeText(unsigned long long b) {
    if (b >= (1ull << 30)) {
        wchar_t buf[32];
        swprintf(buf, 32, L"%.1f GB", b / 1073741824.0);
        return buf;
    }
    return std::to_wstring(b >> 20) + L" MB";
}

void PaintGames(HDC dc, const RECT& cr) {
    int top = S(82) - g_scroll, pad = S(20), gap = S(14);
    int avail = cr.right - 2 * pad;
    int cols = std::max(1, (avail + gap) / (S(300) + gap));
    int cw = (avail - (cols - 1) * gap) / cols, ch = S(176);
    if (g_games.empty()) {
        Text(dc, L"Geen games gevonden in " + g_folder + L". Zet TwoFly.exe in je games-map.",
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
        if (g.cloudOnly) {
            st = L"Nog niet gedownload uit OneDrive";
        } else if (pending) {
            st = L"Versie ophalen...";
        } else if (!g.localVersion.empty() && !g.latestVersion.empty() &&
                   games::CompareVersions(g.localVersion, g.latestVersion) < 0) {
            st = L"Update klaar: werkt zichzelf bij bij starten";
            sc = kAmber;
        } else if (!g.localVersion.empty() && !g.latestVersion.empty()) {
            st = L"Up-to-date";
            sc = kGreen;
        } else if (!g.profile) {
            st = L"Onbekende game: alleen starten";
        } else {
            st = L"Versie onbekend";
        }
        Text(dc, st, Rc(x, y, right, y + S(20)), g_fBody, sc);
        y += S(22);
        int open = 0;
        if (g.profile)
            for (const auto& l : g_lobbies) open += l.game == g.profile->id;
        if (g.profile)
            Text(dc, open ? std::to_wstring(open) + (open == 1 ? L" lobby open" : L" lobby's open") : L"Geen lobby's open",
                 Rc(x, y, right, y + S(18)), g_fSmall, open ? kGreen : kMuted);
        int by = r.bottom - S(12) - S(36);
        if (g.profile) {
            int half = (right - x - S(8)) * 3 / 5;
            Button(dc, Rc(x, by, x + half, by + S(36)), L"SPELEN", true, kPlay, (int)i);
            Button(dc, Rc(x + half + S(8), by, right, by + S(36)), L"Instellingen", false, kSettings, (int)i,
                   g_fBody);
        } else {
            Button(dc, Rc(x, by, right, by + S(36)), L"STARTEN", true, kSettings, (int)i);
        }
    }
}

void Chip(HDC dc, int& x, int y, const std::wstring& label, bool on, Action a, int arg) {
    int w = TextWidth(dc, label, g_fButton) + S(26);
    RECT r = Rc(x, y, x + w, y + S(30));
    Round(dc, r, on ? kAccent : kPanel, on ? kAccent : kLine, 16);
    Text(dc, label, r, g_fButton, on ? kDarkText : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHit(r, a, arg);
    x += w + S(6);
}

int JoinRowsVisible(const RECT& cr) { return std::max(1, (int)(cr.bottom - S(82 + 40 + 34 + 70)) / S(30)); }

void PaintJoin(HDC dc, const RECT& cr) {
    int pad = S(20), y = S(82);
    int x = pad;
    Text(dc, L"Game", Rc(x, y, x + S(50), y + S(30)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    x += S(50);
    Chip(dc, x, y, L"Alle", g_filter < 0, kFilter, -1);
    const auto& ps = games::Profiles();
    for (size_t i = 0; i < ps.size(); ++i) Chip(dc, x, y, W(ShortName(&ps[i])), g_filter == (int)i, kFilter, (int)i);
    y += S(42);

    g_visibleRows.clear();
    for (size_t i = 0; i < g_lobbies.size(); ++i)
        if (g_filter < 0 || g_lobbies[i].game == ps[g_filter].id) g_visibleRows.push_back((int)i);

    int listBottom = cr.bottom - S(70);
    RECT box = Rc(pad, y, cr.right - pad, listBottom);
    Round(dc, box, kPanel, kPanel, 10);
    // columns: game, lobby, map, players, friend, version
    int L = box.left + S(12), Rr = box.right - S(12);
    int cGame = L, cName = L + S(110), cVer = Rr - S(70), cFriend = cVer - S(150), cPlayers = cFriend - S(70),
        cMap = cPlayers - S(150);
    int hy = y + S(8);
    for (auto c : {std::make_pair(cGame, L"GAME"), std::make_pair(cName, L"LOBBY"), std::make_pair(cMap, L"MAP"),
                   std::make_pair(cPlayers, L"SPELERS"), std::make_pair(cFriend, L"VRIEND"),
                   std::make_pair(cVer, L"VERSIE")})
        Text(dc, c.second, Rc(c.first, hy, c.first + S(140), hy + S(18)), g_fSmall, kAccent);
    Fill(dc, Rc(box.left, hy + S(24), box.right, hy + S(25)), kLine);
    int ry = hy + S(28);
    int per = JoinRowsVisible(cr);
    g_scroll = std::max(0, std::min(g_scroll, std::max(0, (int)g_visibleRows.size() - per)));
    if (g_visibleRows.empty()) {
        Text(dc,
             g_steamProc ? L"Nog geen lobby's gevonden. Iemand moet eerst hosten, of druk op Verversen."
                         : L"Steam staat uit zolang je een game speelt. Druk op Verversen om weer te zoeken.",
             Rc(L, ry + S(10), Rr, ry + S(40)), g_fBody, kMuted);
    }
    for (int k = g_scroll; k < (int)g_visibleRows.size() && ry + S(30) <= listBottom; ++k) {
        const Lobby& l = g_lobbies[g_visibleRows[k]];
        RECT row = Rc(box.left + S(2), ry, box.right - S(2), ry + S(30));
        Fill(dc, row, k == g_sel ? kSel : ((k % 2) ? kRowAlt : kPanel));
        COLORREF c = l.friendName.empty() ? kText : kGreen;
        auto cell = [&](int x0, int x1, const std::string& s, COLORREF col) {
            Text(dc, W(s), Rc(x0, ry, x1 - S(8), ry + S(30)), g_fBody, col, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        };
        cell(cGame, cName, ShortName(games::ById(l.game)), kMuted);
        cell(cName, cMap, l.name + (l.pw ? "  (wachtwoord)" : ""), c);
        cell(cMap, cPlayers, l.map, c);
        cell(cPlayers, cFriend, l.max.empty() ? l.players : l.players + "/" + l.max, c);
        cell(cFriend, cVer, l.friendName, kGreen);
        cell(cVer, Rr, l.ver, kMuted);
        AddHit(row, kRow, k);
        ry += S(30);
    }
    int by = cr.bottom - S(56);
    Button(dc, Rc(pad, by, pad + S(140), by + S(40)), L"JOIN", true, kJoinBtn, 0, g_fTab);
    Button(dc, Rc(pad + S(150), by, pad + S(280), by + S(40)), L"Verversen", false, kRefresh, 0, g_fBody);
    Text(dc, g_status.empty() ? L"Groen = vrienden. Dubbelklik of JOIN start de juiste game meteen in die lobby."
                              : W(g_status),
         Rc(pad + S(296), by, cr.right - pad, by + S(40)), g_fSmall, kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void PaintHost(HDC dc, const RECT& cr) {
    int pad = S(20), y = S(86);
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
    RECT panel = Rc(pad + S(260), S(86), cr.right - pad, cr.bottom - S(40));
    Round(dc, panel, kPanel, kPanel, 10);
    if (g_hostPick < 0) {
        Text(dc, L"Geen bekende games gevonden.", Rc(panel.left + S(20), panel.top + S(20), panel.right, panel.top + S(50)),
             g_fBody, kMuted);
        return;
    }
    const auto& g = g_games[g_hostPick];
    int x = panel.left + S(22), r = panel.right - S(22), py = panel.top + S(20);
    Text(dc, L"Host " + g.name, Rc(x, py, r, py + S(32)), g_fTitle, kText);
    py += S(46);
    Text(dc, g.profile->hostHow, Rc(x, py, r, py + S(60)), g_fBody, kText, DT_LEFT | DT_WORDBREAK);
    py += S(56);
    Text(dc,
         L"Je speelt zelf mee. Zodra je game open staat, zien je vrienden hem in TwoFly onder JOIN, en in Steam "
         L"onder \"Join game\".",
         Rc(x, py, r, py + S(60)), g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
    py += S(52);
    Text(dc,
         L"In dit prototype kies je naam, map, wachtwoord en wie er mag joinen nog in de game zelf. Later "
         L"kan dat hier, als de games het via de opdrachtregel ondersteunen.",
         Rc(x, py, r, py + S(60)), g_fSmall, kMuted, DT_LEFT | DT_WORDBREAK);
    int by = panel.bottom - S(22) - S(54);
    Button(dc, Rc(r - S(200), by, r, by + S(54)), L"HOST", true, kHostGo, g_hostPick, g_fBig);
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
    PaintBand(dc, cr);  // last: the games grid scrolls under it
    std::wstring foot = L"twofly v" + W(TWOFLY_VERSION) + L"  ·  " + g_folder;
    if (g_screen != kJoin && !g_status.empty()) foot = W(g_status);
    if (g_screen != kJoin)
        Text(dc, foot, Rc(S(20), cr.bottom - S(28), cr.right - S(20), cr.bottom - S(6)), g_fSmall, kMuted,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

// ---------------------------------------------------------------- window

void Go(Screen s) {
    g_screen = s;
    g_scroll = 0;
    if (s == kJoin && !g_steamProc) StartSteam();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void DoAction(const Hit& h, bool dbl) {
    switch (h.action) {
        case kAccept: Go(kGames); break;
        case kTabGames: Go(kGames); break;
        case kTabJoin: Go(kJoin); break;
        case kTabHost: Go(kHost); break;
        case kPlay: StartGame(h.arg, g_games[h.arg].profile->playArgs, "Spelen"); break;
        case kSettings: StartGame(h.arg, L"", "Gestart"); break;
        case kFilter:
            g_filter = h.arg;
            g_sel = -1;
            g_scroll = 0;
            break;
        case kRow:
            g_sel = h.arg;
            if (dbl) JoinSelected();
            break;
        case kJoinBtn: JoinSelected(); break;
        case kRefresh:
            g_status.clear();
            RefreshSteam();
            break;
        case kHostPick: g_hostPick = h.arg; break;
        case kHostGo: StartGame(h.arg, g_games[h.arg].profile->hostArgs, "Hosten"); break;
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
        case WM_SIZE: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            POINT p{(short)LOWORD(lp), (short)HIWORD(lp)};
            for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
                if (PtInRect(&it->r, p)) {
                    Hit hit = *it;
                    DoAction(hit, msg == WM_LBUTTONDBLCLK);
                    break;
                }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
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
            if (g_screen == kJoin && wp == VK_F5) RefreshSteam();
            if (g_screen == kJoin && wp == VK_RETURN) JoinSelected();
            if (g_screen == kJoin && (wp == VK_DOWN || wp == VK_UP)) {
                g_sel = std::max(0, std::min((int)g_visibleRows.size() - 1, g_sel + (wp == VK_DOWN ? 1 : -1)));
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_ACTIVATE:
            // Back in TwoFly after a game: pick Steam up again.
            if (LOWORD(wp) != WA_INACTIVE && !g_steamWanted && !g_running) {
                g_steamWanted = true;
                StartSteam();
            }
            break;
        case WM_STEAMLINE: {
            std::unique_ptr<std::string> line((std::string*)lp);
            OnSteamLine(*line);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_VERSIONS: {
            std::unique_ptr<std::pair<std::string, std::string>> v((std::pair<std::string, std::string>*)lp);
            if (wp < g_games.size()) {
                g_games[wp].localVersion = v->first;
                g_games[wp].latestVersion = v->second;
                util::Log("versie " + util::N(g_games[wp].file) + ": lokaal '" + v->first + "', nieuwste '" +
                          v->second + "'");
            }
            --g_versionsPending;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_GAMEEXIT:
            if (g_running) CloseHandle(g_running);
            g_running = nullptr;
            g_status = "Klaar met spelen. Welkom terug!";
            if (GetForegroundWindow() == h) {
                g_steamWanted = true;
                StartSteam();
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            g_scale = HIWORD(wp) / 96.0;
            MakeFonts();
            RECT* r = (RECT*)lp;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mm = (MINMAXINFO*)lp;
            mm->ptMinTrackSize = {S(760), S(560)};
            return 0;
        }
        case WM_TIMER:
            if (wp == 1) {
                KillTimer(h, 1);
                wchar_t buf[MAX_PATH];
                if (GetEnvironmentVariableW(L"TWOFLY_SCREENSHOT", buf, MAX_PATH)) SaveScreenshot(buf);
                DestroyWindow(h);
            }
            return 0;
        case WM_DESTROY:
            StopSteam();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(buf, n) : std::wstring();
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
    g_inst = inst;
    (void)g_inst;
    util::Log(std::string("start, versie ") + TWOFLY_VERSION);
    g_folder = Env(L"TWOFLY_GAMES_DIR");
    if (g_folder.empty()) g_folder = util::ExeDir();
    g_head = (HBITMAP)LoadImageW(inst, MAKEINTRESOURCEW(IDB_HEAD), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);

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
    RECT r = Rc(0, 0, S(1040), S(700));
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int w = r.right - r.left, hgt = r.bottom - r.top;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"TwoFly v2 - Twee vliegen in één klap", WS_OVERLAPPEDWINDOW,
                            work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - hgt) / 2,
                            w, hgt, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    g_scale = GetDpiForWindow(g_wnd) / 96.0;
    MakeFonts();

    LoadGames();
    StartSteam();

    std::wstring tab = Env(L"TWOFLY_TAB");
    if (tab == L"games") g_screen = kGames;
    if (tab == L"join") g_screen = kJoin;
    if (tab == L"host") g_screen = kHost;
    bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    ShowWindow(g_wnd, test ? SW_SHOWNOACTIVATE : show);
    if (test) SetWindowPos(g_wnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    UpdateWindow(g_wnd);
    std::wstring shotDelay = Env(L"TWOFLY_SCREENSHOT_SECONDS");
    if (!Env(L"TWOFLY_SCREENSHOT").empty())
        SetTimer(g_wnd, 1, (shotDelay.empty() ? 8 : _wtoi(shotDelay.c_str())) * 1000, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
