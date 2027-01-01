#include "games.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <map>
#include <set>

#include "cloud.h"
#include "gamesmac.h"
#include "gameupdate.h"
#include "location.h"
#include "mac.h"
#include "modfolder.h"
#include "util.h"

namespace games {

const std::vector<Profile>& Profiles() {
    static const std::vector<Profile> p = {
        {"cod4", L"Call of Duty 4 Online", L"CoD4*.exe", "call-of-duty-4-online", "game", "cod4online", L"--play",
         L"", L"",
         L"Opens the CoD4 launcher: choose SERVERS there, then HOST.",
         L"Call of Duty 4 - Modern Warfare\\logs;Call of Duty 4 - Modern Warfare\\main",
         L"Call of Duty 4 - Modern Warfare\\mod-version.txt", nullptr, L"Settings", nullptr, nullptr, false, nullptr, 0,
         false, nullptr, true, true},
        // CoD2 (#57): the VFS repack is CoD2Online.exe + .bin + .bin.001..., and the launcher updates itself at start
        // and has a production --update-only switch (--no-ui: no window). The exe's file properties carry the
        // launcher version (0.3.x), not the mod version: SelfVersion takes the mod version from mod-version.txt.
        {"cod2", L"Call of Duty 2 Online", L"CoD2*.exe", "cod2-online", "game", "cod2online", L"",
         L"+connect_lobby {lobby}", L"", L"Opens the CoD2 launcher: host a server there.",
         L"CoD2-Online\\logs;CoD2-Online;CoD2-Online\\main", L"CoD2-Online\\mod-version.txt", nullptr, L"Settings", nullptr,
         nullptr, true, nullptr, 0, false, L"--update-only --no-ui", true},
        {"deathrally", L"Death Rally", L"DeathRally*.exe", "death-rally-online", "game", "death-rally-online",
         L"-nolauncher", L"+connect_lobby {lobby}", L"-nolauncher",
         L"Starts Death Rally: choose Multiplayer and host there.", L"Death Rally;Death Rally\\update", nullptr,
         L"Death Rally\\update"},
        {"generals", L"Generals Zero Hour Online", L"generals*.exe", "generals-zero-hour-online", "gzh_room", "1",
         L"-nolauncher", L"-steamJoin {account}", L"",
         L"Starts Generals: choose Multiplayer, Online and create a game.",
         L"Command and Conquer Generals Zero Hour;Command and Conquer Generals Zero Hour\\Logs", nullptr,
         L"Command and Conquer Generals Zero Hour\\update"},
        {"gta2", L"GTA2 Online", L"GTA2*.exe", "gta2-online", "game", "gta2-online", L"", L"-N",
         L"", L"Starts GTA2: choose Network game and host a game.", L"GTA2;GTA2\\update", nullptr, L"GTA2\\update"},
        {"fifa98", L"FIFA 98 Online", L"FIFA98*.exe", "fifa98-online", "game", "fifa98-online", L"",
         L"", L"", L"Starts FIFA 98 right in the lobby of your own match.",  // join: SteamJoinArgs (0.3.0)
         L"FIFA 98\\logs;FIFA 98;@", L"FIFA 98\\version.txt"},
        // No join or host switches yet (0.1.4): TwoFly opens the game, the rest happens in its own menu. PLAY is the
        // expansion, as the exe itself starts without switches; the second button is the original (Swat4Command).
        {"swat4", L"SWAT 4 Online", L"SWAT 4*.exe", "swat-4-online", "game", "swat4online", L"--tss",
         L"", L"", L"Starts SWAT 4: host a game in its own menu.", L"SWAT 4\\logs", nullptr, nullptr,
         L"Original", L"PLAY EXPANSION", L"EXPANSION"},
        // The one-file build is "FlatOut 2 Online.exe"; FlatOut2.exe is the original game (modfolder.cpp). It starts the
        // game right away (no settings window) and passes its arguments on, but up to 0.1.2 it has no host or join
        // switches, and the original's -host and -join are not tried with the mod yet. LAN or Steam: FO2_STEAM
        // (HostCommand). From 0.1.2 it updates itself at start and writes update.log next to its other log.
        {"flatout2", L"FlatOut 2 Online", L"FlatOut 2 Online*.exe;FlatOut2Online*.exe;FlatOut2-Online*.exe", "flatout-2-online",
         "game", "flatout2-online", L"", L"", L"", L"Starts FlatOut 2: create a LAN game in its own multiplayer menu.",
         L"FlatOut 2", nullptr, nullptr, nullptr},
        // December 2026, gamesdev-tracker #46 to #50: each has its own launcher that updates the game at start (no
        // second button), and the one-file repacks carry their game data in .bin parts next to the exe. UPDATE works
        // for all of them through their own hidden headless switch (updateArgs:
        // UT2004/R6V2/Half-Life --test --extract-only, MW2 --test --dry-run --no-input-capture, L4D2 --update-only).
        // The patterns take the repack exe and the launcher of the mod zip, never the original game's exe.
        // Unreal Tournament 2004 (#46): UT2004Online.exe (mod) or the repack. Steam lobbies on Spacewar (game=
        // unreal-tournament-2004, keys name map gametype players maxplayers modver); joining them is in the game.
        {"ut2004", L"Unreal Tournament 2004 Online", L"Unreal Tournament 2004*.exe;UT2004Online*.exe",
         "unreal-tournament-2004-online", "game", "unreal-tournament-2004", L"", L"", L"",
         L"Starts UT2004: host from its main menu (Steam: Host).", L"Unreal Tournament 2004\\logs",
         L"Unreal Tournament 2004\\cache\\modversion.txt", nullptr, nullptr, nullptr, nullptr, true, nullptr, 0, false,
         L"--test --extract-only"},
        // Call of Duty: Modern Warfare 2 (#47): mw2-launcher.exe (mod) or the repack; plays through IW4x on top of
        // the Steam game (app 10190). Its internet servers come from master.iw4x.io (servers.cpp); no Steam lobbies.
        {"mw2", L"Call of Duty MW2 Online", L"Call of Duty Modern Warfare 2*.exe;mw2-launcher*.exe",
         "call-of-duty-mw2-online", nullptr, nullptr, L"", L"", L"",
         L"Starts MW2: host in its own multiplayer menu.", L"Call of Duty Modern Warfare 2\\logs", nullptr, nullptr,
         nullptr, nullptr, nullptr, true, nullptr, 10190, false, L"--test --dry-run --no-input-capture"},
        // Left 4 Dead 2 (#48): launcher\left-4-dead-2.exe (mod) or the repack; Steam's own game (app 550), always
        // -insecure. Its updater keeps mod_version= in cache\updater.state and has a production --update-only
        // switch: UPDATE runs the exe hidden with it (updateArgs), so the game is never started. From 0.2.0 it starts
        // Steam itself; an older one updates itself first.
        {"l4d2", L"Left 4 Dead 2 Online", L"Left 4 Dead 2*.exe;left-4-dead-2*.exe", "left-4-dead-2-online", nullptr,
         nullptr, L"", L"", L"", L"Starts Left 4 Dead 2: create a lobby with Server Type Local Server.",
         L"Left 4 Dead 2\\logs", L"Left 4 Dead 2\\cache\\updater.state", nullptr, nullptr, nullptr, nullptr, true,
         L"Lobbies: in the game, through Steam", 550, true, L"--update-only"},
        // Rainbow Six Vegas 2 (#49): R6V2Launcher.exe (mod) or the repack, which keeps its launcher in cache\mod.
        // The game starts through Steam (app 15120); the launcher starts Steam itself. Steam lobbies on Spacewar
        // (game=rainbow-six-vegas-2) from its helper; "+connect_lobby <id>" joins one.
        {"r6v2", L"Rainbow Six Vegas 2 Online", L"Rainbow Six Vegas 2*.exe;R6V2Launcher*.exe",
         "rainbow-six-vegas-2-online", "game", "rainbow-six-vegas-2", L"", L"+connect_lobby {lobby}", L"",
         L"Starts R6 Vegas 2: F8 opens Steam online, then Versus, LAN, Host a match.",
         L"Tom Clancy's Rainbow Six Vegas 2\\logs", L"Tom Clancy's Rainbow Six Vegas 2\\cache\\mod\\R6V2Launcher.exe",
         nullptr, nullptr, nullptr, nullptr, true, nullptr, 15120, true, L"--test --extract-only"},
        // Half-Life (#50): the non-Steam line. One self-updating Half-Life.exe: the stub with the mod zip and the
        // vanilla bin inside, and a 512-byte trailer (HLCPEXE ... HLCPEND) that carries the mod's version. No Steam:
        // it starts without the client and plays on LAN only, through the game's own server browser.
        {"halflife", L"Half-Life Online", L"Half-Life*.exe", "half-life-online", nullptr, nullptr, L"", L"",
         L"", L"Starts Half-Life and hosts a LAN server on the chosen map.", L"Half-Life\\logs", nullptr, nullptr,
         nullptr, nullptr, nullptr, true, L"LAN games: in the game (Multiplayer)", 0, false, L"--test --extract-only"},
    };
    return p;
}

const Profile* ById(const std::string& id) {
    for (const auto& p : Profiles())
        if (id == p.id) return &p;
    return nullptr;
}

namespace {
// Left out on purpose (Peter, 2026-12-24): TwoFly does not know, show, download, update or move these games, not even as an
// unknown exe. Do not add them back until Peter says so. Their files on disk are left alone.
struct LeftOutGame {
    const char* id;         // on a private download list
    const wchar_t* exes;    // the game and its launchers
};
constexpr LeftOutGame kLeftOut[] = {
    {"velvet-table", L"Velvet Table*.exe;VelvetTable*.exe;Velvet-Table*.exe;Velvet_Table*.exe"},
    {"pkr", L"PKR.exe;PKR *.exe;PKR-*.exe;PKR_*.exe;PKROnline*.exe;PKRLauncher*.exe"},
};
}  // namespace

bool LeftOutId(const std::string& id) {
    return std::any_of(std::begin(kLeftOut), std::end(kLeftOut), [&](const LeftOutGame& g) { return id == g.id; });
}
bool LeftOutExe(const std::wstring& file) {
    return std::any_of(std::begin(kLeftOut), std::end(kLeftOut), [&](const LeftOutGame& g) { return PathMatchSpecW(file.c_str(), g.exes) != FALSE; });
}

bool TemporaryName(const std::wstring& file) {
    std::wstring lower = file;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
    if (lower.rfind(L"~", 0) == 0 || lower.rfind(L".", 0) == 0) return true;
    for (const wchar_t* k : {L".old", L".new", L".bak", L".tmp", L".temp", L".part", L".backup", L"-old.", L"_old.",
                             L"-new.", L"_new.", L"-bak.", L"_bak.", L"-backup.", L"_backup.", L" backup."})
        if (lower.find(k) != std::wstring::npos) return true;
    return false;
}

bool CardOrder(const Game& a, const Game& b) {
    if (!!a.profile != !!b.profile) return a.profile != nullptr;
    return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
}

namespace {

constexpr DWORD kNotHere = FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE;

// Another program has the file open for writing: it is still being copied (Windows sets the full size of a
// copy at once, so the size says nothing). Never asked of a cloud-only file. Opening reads nothing.
bool BeingWritten(const std::wstring& exe) {
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return false;
    }
    return GetLastError() == ERROR_SHARING_VIOLATION;
}

void AddExe(std::vector<Game>& out, const std::wstring& dir, const WIN32_FIND_DATAW& fd, std::vector<std::wstring>* busy) {
    std::wstring file = fd.cFileName;
    if (_wcsnicmp(file.c_str(), L"twofly", 6) == 0 || TemporaryName(file)) return;
    Game g;
    g.exe = dir + L"\\" + file;
    g.file = file;
    g.size = (static_cast<unsigned long long>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
    g.time = (static_cast<unsigned long long>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
    g.cloudOnly = (fd.dwFileAttributes & kNotHere) != 0;
    bool partBusy = false;
    Parts(g.exe, &g.parts, &g.partsOnline, &partBusy);
    if (partBusy || (!g.cloudOnly && (g.size == 0 || BeingWritten(g.exe)))) {
        if (busy) busy->push_back(g.exe);
        return;
    }
    for (const auto& p : Profiles())
        if (PathMatchSpecW(file.c_str(), p.pattern)) {  // may be more patterns, with ';'
            g.profile = &p;
            break;
        }
    g.name = g.profile ? g.profile->name : file.substr(0, file.size() - 4);
    out.push_back(g);
}

// false: the folder is there but cannot be listed (or, for the top folder, is not there).
bool ScanDir(std::vector<Game>& out, const std::wstring& dir, int depth, bool skipGames, std::vector<std::wstring>* busy) {
    WIN32_FIND_DATAW fd;
    if (depth < 2) {  // an original SWAT 4 keeps its exe two folders down; deeper than the scan goes
        const std::wstring system = dir + L"\\Content\\System";
        HANDLE s = FindFirstFileW((system + L"\\Swat4.exe").c_str(), &fd);
        if (s != INVALID_HANDLE_VALUE) {
            FindClose(s);
            AddExe(out, system, fd, busy);
        }
    }
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return !skipGames && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND);
    }
    bool ok = true;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (skipGames && _wcsicmp(n.c_str(), L"Games") == 0) continue;  // scanned on its own, deeper
            if (depth > 0) ok = ScanDir(out, dir + L"\\" + n, depth - 1, false, busy) && ok;
        } else if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".exe") == 0) {
            AddExe(out, dir, fd, busy);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

std::string ToLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Most likely version string in the first part of the exe: x.y.z with 1-3 digit parts. A match
// right after the repo name or "online" counts much more than a loose one.
std::string ScanVersion(const Game& g) {
    HANDLE h = CreateFileW(g.exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string buf(8u << 20, '\0');
    DWORD got = 0;
    ReadFile(h, &buf[0], (DWORD)buf.size(), &got, nullptr);
    CloseHandle(h);
    buf.resize(got);
    std::string repo = g.profile ? ToLower(g.profile->repo) : std::string();
    std::map<std::string, int> score;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (size_t i = 1; i + 5 < buf.size(); ++i) {
        if (!digit(buf[i]) || digit(buf[i - 1]) || buf[i - 1] == '.') continue;
        size_t j = i;
        int parts = 0, len = 0;
        bool ok = true;
        while (j < buf.size()) {
            len = 0;
            while (j < buf.size() && digit(buf[j]) && len < 4) ++j, ++len;
            if (len == 0 || len > 3) { ok = false; break; }
            ++parts;
            if (j < buf.size() && buf[j] == '.' && parts < 3) { ++j; continue; }
            break;
        }
        if (!ok || parts != 3 || (j < buf.size() && (digit(buf[j]) || buf[j] == '.'))) continue;
        std::string v = buf.substr(i, j - i);
        if (v.rfind("0.0.", 0) == 0) continue;
        size_t from = i > 32 ? i - 32 : 0;
        std::string before = ToLower(buf.substr(from, i - from));
        int w = 1;
        if ((!repo.empty() && before.find(repo) != std::string::npos) || before.find("online") != std::string::npos ||
            before.find("version") != std::string::npos || before.find("launcher v") != std::string::npos)
            w = 10;
        score[v] += w;
        i = j;
    }
    std::string best;
    int bestScore = 1;  // a single loose hit is not enough
    for (const auto& kv : score)
        if (kv.second > bestScore) best = kv.first, bestScore = kv.second;
    return best;
}

// "v0.5.1-dev+abc", "0.5.1.0", "UT2004Online v0.2.0" -> "0.5.1", "0.5.1", "0.2.0"; "1.2" -> "": the first x.y.z.
std::string Semver(const std::string& text) {
    for (size_t start = 0; start < text.size(); ++start) {
        if (!isdigit((unsigned char)text[start]) || (start && isdigit((unsigned char)text[start - 1]))) continue;
        std::string out;
        size_t i = start;
        for (int parts = 0;;) {
            size_t j = i;
            while (j < text.size() && isdigit((unsigned char)text[j])) ++j;
            if (j == i || j - i > 5) break;
            out += text.substr(i, j - i);
            if (++parts == 3) return out;
            if (j >= text.size() || text[j] != '.') break;
            out += '.';
            i = j + 1;
        }
    }
    return {};
}

bool HereOnDisk(const std::wstring& file) {
    DWORD a = GetFileAttributesW(file.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY) && !(a & kNotHere);
}

// The version in an exe's file properties: ProductVersion, else FileVersion (as text, which the launchers of these
// games fill with the mod's version), else the numbers. Reads only the resources (Windows maps them).
std::string ExeVersion(const std::wstring& exe) {
    if (!HereOnDisk(exe)) return {};  // never make OneDrive download a game for its version
    DWORD unused = 0, size = GetFileVersionInfoSizeW(exe.c_str(), &unused);
    if (!size) return {};
    std::vector<char> data(size);
    if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data())) return {};
    struct Lang {
        WORD lang, codepage;
    }* langs = nullptr;
    UINT len = 0;
    std::vector<std::wstring> blocks;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &len) && langs)
        for (UINT k = 0; k < len / sizeof(Lang); ++k) {
            wchar_t b[16];
            swprintf(b, 16, L"%04x%04x", langs[k].lang, langs[k].codepage);
            blocks.push_back(b);
        }
    blocks.push_back(L"040904b0");
    blocks.push_back(L"040904e4");
    for (const wchar_t* key : {L"ProductVersion", L"FileVersion"})
        for (const auto& b : blocks) {
            wchar_t* text = nullptr;
            UINT n = 0;
            if (VerQueryValueW(data.data(), (L"\\StringFileInfo\\" + b + L"\\" + key).c_str(), (void**)&text, &n) &&
                text && n) {
                std::string v = Semver(util::N(std::wstring(text, wcsnlen(text, n))));
                if (!v.empty() && v != "0.0.0") return v;
            }
        }
    VS_FIXEDFILEINFO* fixed = nullptr;
    if (VerQueryValueW(data.data(), L"\\", (void**)&fixed, &len) && fixed &&
        (fixed->dwProductVersionMS || fixed->dwProductVersionLS))
        return std::to_string(HIWORD(fixed->dwProductVersionMS)) + "." + std::to_string(LOWORD(fixed->dwProductVersionMS)) +
               "." + std::to_string(HIWORD(fixed->dwProductVersionLS));
    return {};
}

// Death Rally's mod-only update changes the DRPAK002 trailer, not the version embedded in the starter.
// This is display/launch metadata only. It does not enable the legacy DRPAK001 updater for this format.
bool RallyTrailer(const std::wstring& exe, std::string* version) {
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char t[512]{};
    DWORD got = 0;
    LARGE_INTEGER at;
    at.QuadPart = -512;
    const bool ok = SetFilePointerEx(h, at, nullptr, FILE_END) && ReadFile(h, t, sizeof t, &got, nullptr) && got == sizeof t;
    CloseHandle(h);
    if (!ok || memcmp(t, "DRPAK002", 8)) return false;
    version->clear();
    const size_t n = strnlen(t + 201, 48);
    if (!memcmp(t + 504, "DRPAKEND", 8) && !memcmp(t + 8, "\x02\0\0\0\0\x02\0\0", 8) && n < 48)
        version->assign(t + 201, n);
    return true;
}

// Half-Life's repack: the exe ends in a trailer of 512 bytes with the version of the mod part it carries. The current
// non-Steam repack uses the classic format (half-life-online, src/repack/classic_format.h): "HLCPEXE" ... "HLCPEND",
// with the version at byte 113. The older Steam line used "HLRPKEXE" ... "HLRPKEND" with it at byte 105 (hlrpk.h).
// The stub rewrites the trailer when it updates the mod.
std::string HalfLifeRepackVersion(const std::wstring& exe) {
    if (!HereOnDisk(exe)) return {};
    HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    char t[512] = {};
    DWORD got = 0;
    LARGE_INTEGER at;
    at.QuadPart = -512;
    bool ok = SetFilePointerEx(h, at, nullptr, FILE_END) && ReadFile(h, t, sizeof t, &got, nullptr) && got == sizeof t;
    CloseHandle(h);
    if (!ok) return {};
    if (memcmp(t, "HLRPKEXE", 8) == 0 && memcmp(t + 504, "HLRPKEND", 8) == 0)
        return Semver(std::string(t + 105, strnlen(t + 105, 48)));
    if (memcmp(t, "HLCPEXE", 8) == 0 && memcmp(t + 504, "HLCPEND", 8) == 0)  // both with their \0
        return Semver(std::string(t + 113, strnlen(t + 113, 48)));
    return {};
}

// A version that a game keeps under My Games: an exe (its file properties), a "key=value" file (the value of the
// first key that ends in "version", e.g. mod_version=), or a file with just the version.
std::string KeptVersion(const std::wstring& file) {
    if (file.size() > 4 && _wcsicmp(file.c_str() + file.size() - 4, L".exe") == 0) return ExeVersion(file);
    if (!HereOnDisk(file)) return {};
    std::string text = util::ReadFile(file);
    if (text.empty() || text.size() > 64 * 1024) return {};
    if (text.find('=') == std::string::npos) return Semver(text);
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(start, end - start);
        size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string key = ToLower(line.substr(0, eq));
            while (!key.empty() && key.back() == ' ') key.pop_back();
            if (key.size() >= 7 && key.compare(key.size() - 7, 7, "version") == 0) return Semver(line.substr(eq + 1));
        }
        start = end + 1;
    }
    return {};
}

}  // namespace

bool IsPart(const std::wstring& name, const std::wstring& stem) {
    if (name.size() <= stem.size() || _wcsnicmp(name.c_str(), stem.c_str(), stem.size()) != 0) return false;
    const wchar_t* rest = name.c_str() + stem.size();
    if (!_wcsicmp(rest, L".bin") || !_wcsicmp(rest, L".dat")) return true;
    if (_wcsnicmp(rest, L".bin.", 5) != 0 || !rest[5]) return false;  // .bin.001, .bin.002, ...
    for (const wchar_t* c = rest + 5; *c; ++c)
        if (!iswdigit(*c)) return false;
    return true;
}

void Parts(const std::wstring& exe, unsigned long long* bytes, int* online, bool* busy) {
    *bytes = 0;
    *online = 0;
    if (busy) *busy = false;
    const size_t slash = exe.find_last_of(L"\\/"), dot = exe.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return;
    const std::wstring dir = slash == std::wstring::npos ? std::wstring() : exe.substr(0, slash + 1);
    const std::wstring stem = exe.substr(dir.size(), dot - dir.size());
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((exe.substr(0, dot) + L".*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !IsPart(fd.cFileName, stem)) continue;
        *bytes += (static_cast<unsigned long long>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (fd.dwFileAttributes & kNotHere) ++*online;
        else if (busy && !*busy && BeingWritten(dir + fd.cFileName)) *busy = true;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::vector<std::wstring> PartFiles(const std::wstring& exe) {
    std::vector<std::wstring> names;
    const size_t slash = exe.find_last_of(L'\\'), dot = exe.find_last_of(L'.');
    if (slash == std::wstring::npos || dot == std::wstring::npos || dot < slash) return names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((exe.substr(0, dot) + L".*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsPart(fd.cFileName, exe.substr(slash + 1, dot - slash - 1)))
            names.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return names;
}

namespace {
// kLeftOut goes from what was found, and so do the unknown programs in its own folder (PKR\resources\elevate.exe).
void LeaveOut(std::vector<Game>* out, std::vector<std::wstring>* busy, const std::vector<std::wstring>& tops) {
    std::vector<std::wstring> dirs;  // with a backslash at the end
    for (const auto& g : *out) {
        const std::wstring dir = g.exe.substr(0, g.exe.size() - g.file.size());
        if (LeftOutExe(g.file) && std::none_of(tops.begin(), tops.end(), [&](const std::wstring& t) { return _wcsicmp((t + L"\\").c_str(), dir.c_str()) == 0; }))
            dirs.push_back(dir);
    }
    out->erase(std::remove_if(out->begin(), out->end(), [&](const Game& g) {
        return LeftOutExe(g.file) || (!g.profile && std::any_of(dirs.begin(), dirs.end(), [&](const std::wstring& d) { return _wcsnicmp(g.exe.c_str(), d.c_str(), d.size()) == 0; }));
    }), out->end());
    busy->erase(std::remove_if(busy->begin(), busy->end(), [](const std::wstring& b) { return LeftOutExe(b.substr(b.find_last_of(L'\\') + 1)); }), busy->end());
}
}  // namespace

std::vector<Game> Scan(const std::wstring& folder, std::vector<std::wstring>* busy, bool* ok) {
    std::vector<Game> out;
    std::vector<std::wstring> copying;
    if (!busy) busy = &copying;
    // Layout: TwoFly.exe on top, the games in Games\ (also one folder deeper: Games\CoD4 MW Online\*.exe).
    // The old layout (games next to TwoFly.exe, or one folder down) keeps working.
    bool games = ScanDir(out, folder + L"\\Games", 2, false, busy);
    bool top = ScanDir(out, folder, 1, true, busy);
    std::vector<std::wstring> tops = {folder, folder + L"\\Games"};
    const auto places = location::Folders();
    for (const auto& p : places) {
        games = ScanDir(out, p, 2, false, busy) && games;
        tops.push_back(p);
    }
    if (!places.empty()) {  // TwoFly.exe may be in that folder, or next to it: one card per exe
        std::set<std::wstring> seen;
        out.erase(std::remove_if(out.begin(), out.end(), [&seen](const Game& g) {
            std::wstring key = g.exe;
            CharLowerBuffW(&key[0], (DWORD)key.size());
            return !seen.insert(key).second;
        }), out.end());
    }
    if (ok) *ok = games && top;
    LeaveOut(&out, busy, tops);
    modfolder::Recognize(&out, *busy, tops);
    if (mac::Enabled()) {
        const auto apps = gamesmac::Scan(folder);
        out.erase(std::remove_if(out.begin(), out.end(), [&](const Game& g) { return !gamesmac::Shows(apps, g.profile, g.exe); }), out.end());
    }
    std::stable_sort(out.begin(), out.end(), CardOrder);
    return out;
}

std::wstring MyGames() {
    wchar_t test[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_PROFILE_ROOT", test, MAX_PATH);
    if (n && n < MAX_PATH) return std::wstring(test, n);
    std::wstring d = util::DataDir();
    return d.substr(0, d.find_last_of(L'\\'));
}

bool LooksLikeVersion(const std::string& v) {
    if (v.empty() || v.size() > 20 || !isdigit((unsigned char)v[0])) return false;
    for (char c : v)
        if (!isdigit((unsigned char)c) && c != '.') return false;
    return v.find('.') != std::string::npos;
}

std::string SelfVersion(const Game& g) {
    if (!g.profile || !g.profile->selfUpdating || g.cloudOnly) return {};
    // The newest of what the exe says (file properties; Half-Life's repack: the mod part it carries) and what the
    // game keeps in My Games. A repack updates only its mod part, which the stub's own version does not show, and
    // a mod's launcher updates itself in place: the highest one is what starts.
    if (g.profile->id == std::string("cod2")) {
        // CoD2's exe FileVersion is the launcher version (0.3.x); the mod version is only in mod-version.txt, which
        // the launcher writes at every start and on --update-only. Without the file (fresh install, never started)
        // the version is unknown: the launcher version is not a fallback (it would look newer than every release).
        return g.profile->versionFile ? KeptVersion(MyGames() + L"\\" + g.profile->versionFile) : std::string();
    }
    std::string best;
    auto take = [&best](const std::string& v) {
        if (!v.empty() && (best.empty() || CompareVersions(v, best) > 0)) best = v;
    };
    take(ExeVersion(g.exe));
    if (g.profile->id == std::string("halflife")) take(HalfLifeRepackVersion(g.exe));
    if (g.profile->versionFile) take(KeptVersion(MyGames() + L"\\" + g.profile->versionFile));
    return best;
}

void ReadLocal(Game& g) {
    if (g.plain != Plain::No) modfolder::Inspect(&g);
    if (g.plain != Plain::No) return;
    DWORD attr = GetFileAttributesW(g.exe.c_str());  // OneDrive may have freed the space since the scan
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & kNotHere)) g.cloudOnly = true;
    if (g.profile && g.profile->selfUpdating) {
        g.localVersion = SelfVersion(g);
        g.updateBlock = gameupdate::Blocker(g);
        return;
    }
    // Not FlatOut 2: its version is in its starter or the hook.dll it carries (gameupdate::LocalVersion).
    if (!g.cloudOnly && !(g.profile && g.profile->id == std::string("flatout2"))) g.localVersion = ScanVersion(g);
    if (g.profile && g.profile->versionFile) {
        std::string v = util::ReadFile(MyGames() + L"\\" + g.profile->versionFile);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
        if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
        if (LooksLikeVersion(v)) g.localVersion = v;
    }
    if (g.profile && g.profile->updateDir) {
        // A downloaded update the game applies at start: newer than what the exe carries.
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((MyGames() + L"\\" + g.profile->updateDir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::string v = util::N(fd.cFileName);
                if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && LooksLikeVersion(v) &&
                    CompareVersions(v, g.localVersion) > 0)
                    g.localVersion = v;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    // Exact: what the game's own launcher would run (version in the exe's archive, kept updates, CoD2's mod folder).
    std::string exact = gameupdate::LocalVersion(g);
    if (!exact.empty()) g.localVersion = exact;
    else if (!g.cloudOnly && g.profile && std::string(g.profile->id) == "deathrally") RallyTrailer(g.exe, &g.localVersion);
    if (g.profile) g.updateBlock = gameupdate::Blocker(g);
}

releases::Answer ReadLatest(Game& g, releases::Query* query) {
    if (!g.profile) return releases::Answer::Cached;
    const releases::Answer answer = releases::Ask(g.profile->repo, query);
    const releases::Info info = releases::Known(g.profile->repo);
    g.latestVersion = releases::Newest(info, PreReleases(g));
    g.noRelease = info.time && g.latestVersion.empty();
    g.asked = info.time;
    return answer;
}

void ReadVersions(Game& g) {
    ReadLocal(g);
    releases::Query query = releases::Automatic();
    ReadLatest(g, &query);
}

bool PreReleases(const Game& g) {
    if (!g.profile || (g.plain != Plain::No && modfolder::Supported(g.profile->id))) return false;
    const std::string id = g.profile->id;
    return id == "gta2" || id == "deathrally" || id == "generals";
}

bool Outdated(const Game& g) {
    return CanPlayOnline(g) && !g.cloudOnly && !g.localVersion.empty() && !g.latestVersion.empty() &&
           CompareVersions(g.localVersion, g.latestVersion) < 0;
}

bool CanPlayOnline(const Game& g) { return g.profile && (g.plain == Plain::No || g.plain == Plain::Modded); }

const char* PlainName(Plain p) {
    static const char* const n[] = {"no", "checking", "original", "unsupported", "not yet", "modded", "missing", "online"};
    return n[(int)p];
}

std::wstring PlayArgs(const Game& g) {
    if (!g.profile) return {};
    if (g.plain == Plain::No) return g.profile->playArgs;
    // The original exe knows no switches of ours; with the mod, Death Rally skips its settings window.
    return g.plain == Plain::Modded && g.profile->id == std::string("deathrally") ? g.profile->playArgs : L"";
}

bool Second(const Game& g, std::wstring* exe, std::wstring* args, std::wstring* label, Env* env) {
    exe->clear();
    args->clear();
    env->clear();
    *label = L"Settings";
    if (g.plain == Plain::No) {
        if (!g.profile || !g.profile->secondLabel) return false;
        if (g.profile->id == std::string("swat4")) Swat4Command(g, "swat4", args, env);
        *label = g.profile->secondLabel;
        return true;
    }
    if (g.plain != Plain::Modded) return false;
    // GTA2's settings are in GTA2 Manager; Death Rally shows the mod's own settings window without switches.
    if (g.profile->id == std::string("gta2")) *exe = g.root + L"\\gta2 manager.exe";
    return true;
}

int CompareVersions(const std::string& a, const std::string& b) {
    const char *p = a.c_str(), *q = b.c_str();
    for (int i = 0; i < 4; ++i) {
        long x = std::strtol(p, const_cast<char**>(&p), 10), y = std::strtol(q, const_cast<char**>(&q), 10);
        if (x != y) return x < y ? -1 : 1;
        if (*p == '.') ++p;
        if (*q == '.') ++q;
    }
    return 0;
}

std::wstring HidePasswords(const std::wstring& cmd) {
    std::wstring out = cmd;
    const std::wstring key = L"password ";  // -password x, --password "x y", +set g_password "x"
    for (size_t p = 0; (p = out.find(key, p)) != std::wstring::npos;) {
        size_t a = p + key.size();
        bool quoted = a < out.size() && out[a] == L'"';
        size_t b = out.find(quoted ? L'"' : L' ', a + (quoted ? 1 : 0));
        b = b == std::wstring::npos ? out.size() : quoted ? b + 1 : b;
        out.replace(a, b - a, L"***");
        p = a + 3;
    }
    return out;
}

HANDLE Launch(const Game& g, const std::wstring& args, const std::vector<std::pair<std::wstring, std::wstring>>& env,
              HANDLE job) {
    std::wstring dir = g.exe.substr(0, g.exe.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + g.exe + L"\"";
    if (!args.empty()) cmd += L" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    // Each game sets its own SteamAppId; ours must not leak into it.
    SetEnvironmentVariableW(L"SteamAppId", nullptr);
    SetEnvironmentVariableW(L"SteamGameId", nullptr);
    for (const auto& e : env) SetEnvironmentVariableW(e.first.c_str(), e.second.c_str());
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi);
    DWORD err = GetLastError();
    for (const auto& e : env) SetEnvironmentVariableW(e.first.c_str(), nullptr);
    if (!ok) {
        util::Log("start failed (" + std::to_string(err) + "): " + util::N(cmd));
        return nullptr;
    }
    if (job && !AssignProcessToJobObject(job, pi.hProcess))
        util::Log("job: assigning failed (" + std::to_string(GetLastError()) + "), only the first process is followed");
    ResumeThread(pi.hThread);
    std::string envText;
    for (const auto& e : env) envText += " " + util::N(e.first) + "=" + (e.first.find(L"PASS") != std::wstring::npos ? "***" : util::N(e.second));
    util::Log("started: " + util::N(HidePasswords(cmd)) + envText);  // the log can be sent as feedback
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

}  // namespace games

namespace games {

namespace {

// Quotes for the game's own command line parser: no quotes or ';' inside a value (the Quake 3 parser of
// CoD cannot escape them).
std::wstring Clean(std::wstring s) {
    std::wstring out;
    for (wchar_t c : s)
        if (c != L'"' && c != L';' && c != L'\\' && c >= 32) out.push_back(c);
    size_t a = out.find_first_not_of(L' ');
    if (a == std::wstring::npos) return {};
    return out.substr(a, out.find_last_not_of(L' ') - a + 1);
}

std::wstring Q(const std::wstring& s) { return L"\"" + Clean(s) + L"\""; }

std::wstring Val(const HostValues& v, const char* k) {
    auto it = v.find(k);
    return it == v.end() ? std::wstring() : it->second;
}

}  // namespace

namespace {

const std::map<std::string, HostForm>& BaseForms() {
    static const std::map<std::string, HostForm> forms = [] {
        std::map<std::string, HostForm> f;
        HostForm cod4;
        cod4.name = cod4.map = cod4.type = cod4.max = cod4.pass = true;
        cod4.netEnabled = cod4.whoEnabled = true;  // --lobby-type (0.5.0)
        cod4.maps = {{L"mp_convoy", L"Ambush"},       {L"mp_backlot", L"Backlot"},     {L"mp_bloc", L"Bloc"},
                     {L"mp_bog", L"Bog"},             {L"mp_broadcast", L"Broadcast"}, {L"mp_carentan", L"Chinatown"},
                     {L"mp_countdown", L"Countdown"}, {L"mp_crash", L"Crash"},         {L"mp_creek", L"Creek"},
                     {L"mp_crossfire", L"Crossfire"}, {L"mp_citystreets", L"District"}, {L"mp_farm", L"Downpour"},
                     {L"mp_killhouse", L"Killhouse"}, {L"mp_overgrown", L"Overgrown"}, {L"mp_pipeline", L"Pipeline"},
                     {L"mp_shipment", L"Shipment"},   {L"mp_showdown", L"Showdown"},   {L"mp_strike", L"Strike"},
                     {L"mp_vacant", L"Vacant"},       {L"mp_cargoship", L"Wet Work"},  {L"mp_crash_snow", L"Winter Crash"}};
        cod4.types = {{L"war", L"Team Deathmatch"}, {L"dm", L"Free-for-all"},      {L"dom", L"Domination"},
                      {L"sd", L"Search and Destroy"}, {L"sab", L"Sabotage"},       {L"koth", L"Headquarters"}};
        cod4.maxes = {2, 4, 6, 8, 10, 12, 14, 16, 18, 24, 32};
        cod4.defaultMax = 12;
        f["cod4"] = cod4;

        HostForm cod2;
        cod2.name = cod2.map = cod2.type = cod2.max = cod2.pass = true;
        cod2.netEnabled = cod2.whoEnabled = true;
        cod2.maps = {{L"mp_breakout", L"Villers-Bocage"}, {L"mp_brecourt", L"Brecourt"},
                     {L"mp_burgundy", L"Burgundy"},       {L"mp_carentan", L"Carentan"},
                     {L"mp_dawnville", L"St. Mere Eglise"}, {L"mp_decoy", L"El Alamein"},
                     {L"mp_downtown", L"Moscow"},         {L"mp_farmhouse", L"Beltot"},
                     {L"mp_harbor", L"Rostov"},           {L"mp_leningrad", L"Leningrad"},
                     {L"mp_matmata", L"Matmata"},         {L"mp_railyard", L"Stalingrad"},
                     {L"mp_rhine", L"Wallendar"},         {L"mp_toujane", L"Toujane"},
                     {L"mp_trainstation", L"Caen"}};
        cod2.types = {{L"tdm", L"Team Deathmatch"}, {L"dm", L"Deathmatch"}, {L"sd", L"Search and Destroy"},
                      {L"ctf", L"Capture the Flag"}, {L"hq", L"Headquarters"}};
        cod2.maxes = {2, 4, 6, 8, 10, 12, 16, 20, 24, 32, 48, 64};
        cod2.defaultMax = 16;
        f["cod2"] = cod2;

        // GTA2 Online 0.4.88: GTA2_NET_* (mod/dplay/netauto.c; speed and labels as GTA2 Manager > Online)
        HostForm gta2;
        gta2.name = gta2.map = gta2.type = gta2.pass = true;
        gta2.netEnabled = gta2.whoEnabled = true;
        gta2.nameLabel = L"Player name";
        gta2.nameMax = 15;
        gta2.maps = {{L"1", L"Downtown"},    {L"2", L"Face Off"},    {L"3", L"Hidden surprise"},
                     {L"4", L"Industrial"},  {L"5", L"Residential"}, {L"6", L"Tiny Town"}};
        gta2.types = {{L"frags", L"Frag Game"}, {L"points", L"Points Game"}, {L"tag", L"Tag Game"}};
        gta2.extras = {
            {"limit", L"Frags/points",
             {{L"5", L"5"}, {L"10", L"10"}, {L"15", L"15"}, {L"20", L"20"}, {L"25", L"25"}, {L"30", L"30"},
              {L"50", L"50"}, {L"99", L"99"}}, L"10"},
            {"time", L"Time limit",
             {{L"0", L"None"}, {L"5", L"5 min"}, {L"10", L"10 min"}, {L"15", L"15 min"}, {L"20", L"20 min"},
              {L"30", L"30 min"}, {L"60", L"60 min"}}, L"0"},
            {"speed", L"Speed", {{L"0", L"Slow"}, {L"1", L"Normal"}, {L"2", L"Fast"}}, L"1"},
            {"cops", L"Police", {{L"1", L"On"}, {L"0", L"Off"}}, L"1"},
            {"bots", L"Bots", {{L"0", L"0"}, {L"1", L"1"}, {L"2", L"2"}, {L"3", L"3"}, {L"4", L"4"}, {L"5", L"5"}}, L"0"},
        };
        gta2.note = L"GTA2 opens its host lobby right away with these settings; press Start there.";
        f["gta2"] = gta2;

        // Death Rally Online 0.6.0: -host lan|steam -who -name -password -races -money -weapons -tracks
        HostForm dr;
        dr.name = dr.pass = true;
        dr.netEnabled = dr.whoEnabled = true;
        dr.nameLabel = L"Driver name";
        dr.nameMax = 10;
        dr.extras = {
            {"races", L"Races",
             {{L"1", L"1"}, {L"2", L"2"}, {L"3", L"3"}, {L"4", L"4"}, {L"5", L"5"}, {L"6", L"6"}, {L"7", L"7"},
              {L"8", L"8"}, {L"9", L"9"}}, L"3"},
            {"money", L"Starting cash",
             {{L"", L"As set in the game"}, {L"500", L"$500"}, {L"1000", L"$1,000"}, {L"2000", L"$2,000"},
              {L"5000", L"$5,000"}, {L"10000", L"$10,000"}, {L"50000", L"$50,000"}, {L"1000000", L"$1,000,000"}}, L""},
            {"weapons", L"Weapons", {{L"on", L"On"}, {L"off", L"Off"}}, L"on"},
            {"tracks", L"Tracks (optional)", {}, L"", L"numbers 0-17, e.g. 3,7,1; empty = random", 60},
        };
        dr.note = L"Death Rally goes straight to the waiting room; Enter starts the race.";
        f["deathrally"] = dr;

        // Generals 0.9.8: -host lan|online -gameName -hostMap -players -startingCash -superweapons -who -password
        HostForm gen;
        gen.name = gen.max = gen.pass = true;
        gen.netEnabled = gen.whoEnabled = true;
        gen.nameLabel = L"Game name";
        gen.nameMax = 32;
        gen.maxes = {2, 3, 4, 5, 6, 7, 8};
        gen.defaultMax = 8;
        gen.extras = {
            {"hostmap", L"Map (optional)", {}, L"", L"e.g. Tournament Desert; empty = the last map", 60},
            {"money", L"Starting cash",
             {{L"", L"As set in the game"}, {L"5000", L"$5,000"}, {L"10000", L"$10,000"}, {L"20000", L"$20,000"},
              {L"50000", L"$50,000"}}, L""},
            {"super", L"Superweapons",
             {{L"", L"As set in the game"}, {L"on", L"Unlimited"}, {L"off", L"Limited"}}, L""},
        };
        gen.note = L"Generals opens the setup screen of your game right away; press Start there.";
        f["generals"] = gen;

        // SWAT 4 Online 0.1.4: no host switches, only which of the two games to start (Swat4Command)
        HostForm swat;
        swat.extras = {{"edition", L"Game", {{L"tss", L"The Stetchkov Syndicate (expansion)"}, {L"swat4", L"SWAT 4 (original)"}}, L"tss"}};
        swat.note = L"HOST opens the game: host in its own multiplayer menu and choose LAN there (Internet needs the "
                    L"old GameSpy servers). A password there keeps others out.";
        f["swat4"] = swat;

        // FlatOut 2 Online (0.1.0 to 0.1.2): Steam on or off. Its friends-only lobby (FO2_LOBBY=1) is in no
        // list and the game takes no invitations, so nobody could join that one.
        HostForm fo2;
        fo2.netEnabled = true;
        fo2.note = L"HOST opens the game: choose Multiplayer and create a LAN game there (also for Steam).";
        f["flatout2"] = fo2;

        // FIFA 98 Online 0.3.0: -host lan|steam -who all|friends -name; 0.4.0: also -who private
        HostForm fifa;
        fifa.name = true;
        fifa.netEnabled = fifa.whoEnabled = true;
        fifa.nameLabel = L"Player name";
        fifa.note = L"FIFA 98 opens the lobby of your match right away. FIFA 98 has no passwords.";
        f["fifa98"] = fifa;

        // Half-Life: the stub passes everything after "--" to hl.exe; +map starts a listen server at once (LAN only).
        HostForm hl;
        hl.name = hl.map = hl.max = hl.pass = true;
        hl.nameLabel = L"Server name";
        hl.nameMax = 40;
        hl.maps = {{L"crossfire", L"Crossfire"}, {L"boot_camp", L"Boot Camp"}, {L"bounce", L"Bounce"},
                   {L"datacore", L"Datacore"}, {L"frenzy", L"Frenzy"},       {L"gasworks", L"Gasworks"},
                   {L"lambda_bunker", L"Lambda Bunker"}, {L"rapidcore", L"Rapid Core"}, {L"snark_pit", L"Snark Pit"},
                   {L"stalkyard", L"Stalkyard"}, {L"subtransit", L"Subtransit"}, {L"undertow", L"Undertow"}};
        hl.maxes = {2, 4, 6, 8, 10, 12, 16, 20, 24, 32};
        hl.defaultMax = 12;
        f["halflife"] = hl;

        // The other games of December 2026 host in their own menu (hostHow): TwoFly only opens them.
        // For a party UT2004 starts with the map right away: the others can only join a game that is open.
        HostForm ut;
        ut.maps = {{L"DM-Rankin", L"Rankin"}, {L"DM-Deck17", L"Deck 17"}, {L"DM-Antalus", L"Antalus"}, {L"DM-Asbestos", L"Asbestos"},
                   {L"DM-Compressed", L"Compressed"}, {L"DM-Corrugation", L"Corrugation"}, {L"DM-Curse4", L"Curse 4"}, {L"DM-Flux2", L"Flux 2"},
                   {L"DM-Gael", L"Gael"}, {L"DM-Goliath", L"Goliath"}, {L"DM-Metallurgy", L"Metallurgy"}, {L"DM-Morpheus3", L"Morpheus 3"},
                   {L"DM-Rrajigar", L"Rrajigar"}, {L"DM-Rustatorium", L"Rustatorium"}, {L"CTF-FaceClassic", L"Facing Worlds (CTF)"},
                   {L"CTF-Face3", L"Face 3 (CTF)"}, {L"CTF-BridgeOfFate", L"Bridge of Fate (CTF)"}, {L"CTF-Citadel", L"Citadel (CTF)"},
                   {L"CTF-Chrome", L"Chrome (CTF)"}, {L"CTF-Grendelkeep", L"Grendelkeep (CTF)"}, {L"CTF-Maul", L"Maul (CTF)"},
                   {L"ONS-Torlan", L"Torlan (Onslaught)"}, {L"ONS-ArcticStronghold", L"Arctic Stronghold (Onslaught)"},
                   {L"ONS-Crossfire", L"Crossfire (Onslaught)"}, {L"ONS-Dawn", L"Dawn (Onslaught)"}, {L"ONS-Dria", L"Dria (Onslaught)"},
                   {L"ONS-FrostBite", L"Frostbite (Onslaught)"}, {L"ONS-Primeval", L"Primeval (Onslaught)"}, {L"ONS-RedPlanet", L"Red Planet (Onslaught)"},
                   {L"ONS-Severance", L"Severance (Onslaught)"}, {L"AS-Convoy", L"Convoy (Assault)"}, {L"AS-FallenCity", L"Fallen City (Assault)"},
                   {L"AS-Glacier", L"Glacier (Assault)"}, {L"AS-Junkyard", L"Junkyard (Assault)"}, {L"AS-MotherShip", L"Mothership (Assault)"},
                   {L"AS-RobotFactory", L"Robot Factory (Assault)"}, {L"BR-Anubis", L"Anubis (Bombing Run)"}, {L"BR-Colossus", L"Colossus (Bombing Run)"},
                   {L"BR-Serenity", L"Serenity (Bombing Run)"}, {L"DOM-Core", L"Core (Double Domination)"}, {L"DOM-SunTemple", L"Sun Temple (Double Domination)"}};
        ut.map = ut.max = ut.partyOnly = true;  // the map says what is played
        ut.maxes = {2, 4, 6, 8, 10, 12, 16, 20, 24, 32};
        ut.defaultMax = 8;
        f["ut2004"] = ut;

        for (const char* id : {"ut2004", "mw2", "l4d2", "r6v2"}) {
            HostForm h = f[id];
            h.note = ById(id)->hostHow;
            f[id] = h;
        }

        // Every game: the same Network and Who can join lists; what a game cannot do is marked per game below.
        for (auto& kv : f) {
            HostForm& h = kv.second;
            h.nets = {{L"lan", L"LAN"}, {L"steam", L"Steam"}};
            if (kv.first == "halflife") h.nets.pop_back();
            bool invite = kv.first == "cod4" || kv.first == "deathrally" || kv.first == "fifa98";
            h.whos = {{L"all", L"Everyone"},
                      {L"friends", L"Friends only"},
                      {L"invite", invite ? L"Invite only" : L"Invite only (not yet)", invite}};
        }
        return f;
    }();
    return forms;
}

// Minimum version that takes TwoFly's host/join switches.
const char* SwitchVersion(const std::string& id) {
    if (id == "cod4") return "0.5.0";
    if (id == "gta2") return "0.4.88";
    if (id == "deathrally") return "0.6.0";
    if (id == "fifa98") return "0.3.0";
    if (id == "generals") return "0.9.8";
    return nullptr;
}

std::wstring ShortName(const std::string& id) {
    if (id == "cod4") return L"CoD4";
    if (id == "cod2") return L"CoD2";
    if (id == "deathrally") return L"Death Rally";
    if (id == "generals") return L"Generals";
    if (id == "fifa98") return L"FIFA 98";
    if (id == "swat4") return L"SWAT 4";
    if (id == "flatout2") return L"FlatOut 2";
    if (id == "gta2") return L"GTA2";
    const Profile* p = ById(id);
    return p ? p->name : L"?";
}

std::string Version(const Game& g) {
    if (g.profile && std::string(g.profile->id) == "cod4") {  // the launcher takes the switches, not the mod
        std::string l = gameupdate::Cod4Launcher(g);
        if (!l.empty()) return l;
    }
    return g.localVersion;
}

}  // namespace

bool HostSwitches(const Game& g) {
    if (!g.profile) return false;
    const char* need = SwitchVersion(g.profile->id);
    if (!need) return true;
    std::string v = Version(g);
    // An unknown Generals does not count as new: most are older, and those ignore the switches.
    if (v.empty()) return g.profile->id != std::string("generals");
    return CompareVersions(v, need) >= 0;
}

bool InviteOnly(const Game& g) {
    if (!g.profile) return false;
    std::string id = g.profile->id;
    if (id == "cod4" || id == "deathrally") return HostSwitches(g);
    // An unknown version does not count as new here: an older FIFA 98 would open the game to everyone.
    return id == "fifa98" && !Version(g).empty() && CompareVersions(Version(g), "0.4.0") >= 0;
}

HostForm HostFormFor(const Game& g) {
    if (!g.profile) return {};
    auto it = BaseForms().find(g.profile->id);
    if (it == BaseForms().end()) return {};
    HostForm h = it->second;
    if (g.profile->id == std::string("fifa98") && !InviteOnly(g))
        h.whos.back() = {L"invite", L"Invite only (from 0.4.0)", false};
    if (HostSwitches(g)) return h;
    std::string id = g.profile->id;
    if (id == "cod4") {  // old launcher: always LAN + public Steam
        h.netEnabled = true;
        h.whoEnabled = false;
    } else if (id == "gta2") {  // old GTA2: password only, the rest as last chosen in GTA2
        h.name = h.map = h.type = false;
        h.extras.clear();
        h.note = L"GTA2 opens its host lobby right away. Choose map, game type, police, time and bots there "
                 L"(or beforehand in GTA2 Manager); your player name is the server name.";
    } else {  // Death Rally, FIFA 98, Generals before their switches: the game opens, host in its own menu
        h.name = h.map = h.type = h.max = h.pass = h.netEnabled = h.whoEnabled = false;
        h.extras.clear();
        h.note = id == "deathrally" ? L"For now: choose Multiplayer and \"Initialize A New Game\" in the game."
                 : id == "generals" ? L"For now: choose Multiplayer in the game and create a game there."
                                    : L"For now: choose a network match in the game.";
    }
    return h;
}

int Gta2Protocol(const Game& g) {
    std::string raw = util::ReadFile((g.plain == Plain::No ? MyGames() + L"\\GTA2" : g.root) + L"\\gta2-settings.ini");
    std::string text;
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {  // UTF-16 LE (regedit 5)
        for (size_t i = 2; i + 1 < raw.size(); i += 2) text.push_back(raw[i + 1] ? '?' : raw[i]);
    } else {
        text = raw;
    }
    for (auto& c : text) c = (char)std::tolower((unsigned char)c);
    // "protocol_selected"=dword:00000001 under [...\GTA2\Network]
    size_t net = text.find("\\gta2\\network]");
    size_t k = text.find("\"protocol_selected\"", net == std::string::npos ? 0 : net);
    if (k == std::string::npos) return -1;
    size_t d = text.find("dword:", k);
    size_t eol = text.find('\n', k);
    if (d == std::string::npos || (eol != std::string::npos && d > eol)) return -1;
    long v = std::strtol(text.c_str() + d + 6, nullptr, 16);
    return v >= 0 && v <= 2 ? (int)v : -1;
}

std::wstring HostNetNote(const Game& g, const std::wstring& net, const std::wstring& who) {
    if (!g.profile) return {};
    std::string id = g.profile->id;
    if (id == "halflife")
        return L"LAN only: Half-Life starts a local server on the chosen map. Others join through Find Servers or "
               L"connect <your IP>:27015.";
    if (g.profile->selfUpdating && id != "cod2") return L"LAN or Steam: you choose in the game itself.";
    bool lan = net == L"lan", fresh = HostSwitches(g);
    const char* need = SwitchVersion(id);
    std::wstring update = need ? L"Update " + ShortName(id) + L" to " + util::W(need) + L" or newer" : L"";
    if (id == "cod4") {
        if (!fresh)
            return L"This CoD4 always hosts on LAN and Steam (public), whatever you choose here. " + update +
                   L" to make this choice work.";
        return lan ? L"LAN only: no Steam lobby." : L"";
    }
    if (id == "gta2" && !fresh) {
        static const wchar_t* names[] = {L"LAN", L"Steam (everyone)", L"Steam (friends only)"};
        int want = lan ? 0 : (who == L"friends" ? 2 : 1);
        int cur = Gta2Protocol(g);
        if (cur < 0)
            return L"GTA2 hosts over the connection you last chose in GTA2 itself. " + update +
                   L" to choose it here.";
        if (cur == want) return std::wstring(L"GTA2 hosts over ") + names[cur] + L": that is how GTA2 is set now.";
        return std::wstring(L"GTA2 still hosts over ") + names[cur] + L". Choose " + names[want] +
               L" once in GTA2 itself (Network game), or u" + update.substr(1) + L".";
    }
    if (id == "generals" && !fresh && !g.latestVersion.empty() && CompareVersions(g.latestVersion, need) < 0)
        return L"Hosting from TwoFly comes with Generals " + util::W(need) + L", which is not released yet.";
    if ((id == "deathrally" || id == "fifa98" || id == "generals") && !fresh) return update + L" to host from TwoFly.";
    if (id == "flatout2")
        return lan ? L"LAN only: your game is not on Steam." : L"On Steam everyone can join: FlatOut 2 has no friends-only games yet.";
    if (id == "swat4")
        return L"SWAT 4 cannot take these choices from TwoFly yet. While Steam runs, a LAN game you host is always a "
               L"public Steam game too.";
    if (lan) return L"LAN only: your game is not on Steam.";
    if (id == "fifa98")
        return InviteOnly(g) ? L"" : L"Invite only works from FIFA 98 0.4.0.";
    auto it = BaseForms().find(id);
    if (it != BaseForms().end() && !it->second.whos.empty() && !it->second.whos.back().ok)
        return ShortName(id) + L" cannot host invite-only games yet.";
    return {};
}

std::vector<HostRule> HostRules(const std::string& id, const std::wstring& mode) {
    const bool four = id == "cod4", sd = mode == L"sd";
    if (!four && id != "cod2") return {};
    const auto& types = BaseForms().at(id).types;
    if (std::none_of(types.begin(), types.end(), [&](const Choice& c) { return mode == c.id; })) return {};
    const std::string prefix = "scr_" + util::N(mode) + "_";
    const std::vector<Choice> on{{L"1", L"On"}, {L"0", L"Off"}}, off{{L"0", L"Off"}, {L"1", L"On"}};
    std::vector<HostRule> rules;
    if (four) rules.push_back({"scr_hardcore", L"Hardcore", off});
    rules.push_back({four ? "scr_game_allowkillcam" : "scr_killcam", L"Killcam", on});
    auto numbers = [&](std::string suffix, const wchar_t* label, std::initializer_list<const wchar_t*> values) {
        HostRule r{prefix + suffix, label, {}, true};
        for (auto v : values) r.choices.push_back({v, *v == L'0' ? L"Off" : v});
        rules.push_back(std::move(r));
    };
    if (!sd) {
        if (four)
            rules.push_back({prefix + "playerrespawndelay", L"Respawn delay",
                             {{L"0", L"Off"}, {L"1", L"1 s"}, {L"3", L"3 s"}, {L"5", L"5 s"}, {L"10", L"10 s"}, {L"15", L"15 s"}}});
        else rules.push_back({"scr_forcerespawn", L"Auto respawn", on});
        if (four && mode == L"sab") {
            auto& delays = rules.back().choices;
            delays.insert(delays.begin(), {L"default", L"Default (7.5 s)"});
        }
    }
    if (mode != L"dm") {
        rules.push_back({four ? "scr_team_fftype" : "scr_friendlyfire", L"Friendly fire",
                         {{L"0", L"Off"}, {L"1", L"On"}, {L"2", L"Reflect"}, {L"3", L"Shared"}}});
        rules.push_back({"scr_teambalance", L"Team balance", off});
    }
    // Stock defaults first. CoD2 SD has a match clock AND a round clock.
    auto limits = [&](std::initializer_list<const wchar_t*> times, std::initializer_list<const wchar_t*> scores) {
        numbers("timelimit", four && sd ? L"Round (min)" : L"Time limit (min)", times);
        numbers("scorelimit", sd ? L"Wins needed" : L"Score limit", scores);
    };
    if (four) {
        if (mode == L"war") limits({L"10", L"0", L"5", L"20", L"30"}, {L"750", L"0", L"250", L"500", L"1000", L"1500"});
        if (mode == L"dm") limits({L"10", L"0", L"5", L"20", L"30"}, {L"150", L"0", L"100", L"300", L"500", L"700"});
        if (mode == L"dom") limits({L"0", L"5", L"10", L"20", L"30"}, {L"200", L"0", L"50", L"100", L"500", L"750"});
        if (mode == L"sab") limits({L"20", L"0", L"2.5", L"5", L"10", L"30"}, {L"1", L"0", L"2", L"4", L"8", L"12"});
        if (sd) limits({L"2.5", L"0", L"3", L"5", L"8", L"10"}, {L"4", L"0", L"1", L"8", L"12", L"24"});
        if (mode == L"koth") limits({L"15", L"0", L"5", L"10", L"20", L"30"}, {L"250", L"0", L"100", L"500", L"750", L"1000"});
    } else if (sd) {
        limits({L"0", L"5", L"10", L"15", L"20", L"30"}, {L"10", L"0", L"4", L"6", L"8", L"12", L"16"});
        numbers("roundlength", L"Round (min)", {L"4", L"1", L"2", L"3", L"5", L"6", L"8", L"10"});
        numbers("roundlimit", L"Round limit", {L"0", L"4", L"6", L"8", L"10", L"12", L"16", L"20"});
        numbers("bombtimer", L"Bomb timer (s)", {L"60", L"30", L"45", L"90", L"120"});
    } else {
        numbers("timelimit", L"Time limit (min)", {L"30", L"0", L"5", L"10", L"15", L"20", L"45", L"60"});
        if (mode == L"tdm") numbers("scorelimit", L"Score limit", {L"300", L"0", L"50", L"100", L"200", L"500"});
        if (mode == L"dm") numbers("scorelimit", L"Score limit", {L"50", L"0", L"10", L"25", L"75", L"100"});
        if (mode == L"ctf") numbers("scorelimit", L"Captures", {L"5", L"0", L"1", L"3", L"7", L"10"});
        if (mode == L"hq") numbers("scorelimit", L"Score limit", {L"600", L"0", L"100", L"300", L"500", L"1000"});
    }
    return rules;
}

void HostCommand(const Game& g, const HostValues& v, std::wstring* args, Env* env) {
    args->clear();
    env->clear();
    if (!g.profile) return;
    const Profile& p = *g.profile;
    std::string id = p.id;
    bool fresh = HostSwitches(g), lan = Val(v, "net") == L"lan";
    std::wstring who = Val(v, "who");
    std::wstring name = Clean(Val(v, "name")), pass = Clean(Val(v, "pass"));
    if (id == "cod4" || id == "cod2") {
        const auto& form = BaseForms().at(id);
        auto listed = [&](const char* key, const std::vector<Choice>& choices) {
            for (const auto& c : choices) if (Val(v, key) == c.id) return c.id;
            return choices.front().id;
        };
        const std::wstring mode = listed("type", form.types);
        const std::wstring map = listed("map", form.maps);
        // The launchers parse switches even inside quotes. Never silently change a password.
        name.erase(std::remove(name.begin(), name.end(), L'+'), name.end());
        name = Clean(name);
        if (name.rfind(L"--", 0) == 0 || pass.rfind(L"--", 0) == 0 || pass.find(L'+') != std::wstring::npos ||
            pass != Val(v, "pass")) return;
        if (id == "cod4") {
            // 0.5.0: --lobby-type before --play (none = LAN only, no Steam lobby)
            if (fresh)
                *args = std::wstring(L"--lobby-type ") +
                        (lan ? L"none" : who == L"friends" ? L"friends" : who == L"invite" ? L"private" : L"public") + L" ";
            *args += L"--play +set sv_punkbuster 0";
        }
        if (id == "cod2")  // LAN or Steam only: no fixed port, no public-internet server settings
            *args = std::wstring(L"--no-prelauncher ") + (lan ? L"--lan" : L"--steam");
        if (!name.empty()) *args += L" +set sv_hostname " + Q(name);
        *args += L" +set g_gametype " + mode;
        for (int n : form.maxes)
            if (Val(v, "max") == std::to_wstring(n)) *args += L" +set sv_maxclients " + std::to_wstring(n);
        if (!pass.empty()) *args += L" +set g_password " + Q(pass);
        if (id == "cod2") {
            *args += std::wstring(L" +set steam_host ") + (lan ? L"0" : L"1");
            *args += std::wstring(L" +set steam_friendsonly ") + (!lan && who == L"friends" ? L"1" : L"0");
        }
        const std::wstring prefix = L"scr_" + mode + L"_";
        for (const auto& rule : HostRules(id, mode)) {
            std::wstring value = listed(rule.key.c_str(), rule.choices);
            const std::wstring key = util::W(rule.key);
            if (key == L"scr_sab_playerrespawndelay" && value == L"default")
                value = Val(v, "scr_hardcore") == L"1" ? L"0" : L"7.5";
            // CoD4 TimeUntilSpawn substitutes ten seconds for zero in Hardcore.
            // -1 is nonzero but has no countdown. Never override SD's one-life rounds.
            if (key == prefix + L"playerrespawndelay" && value == L"0" && Val(v, "scr_hardcore") == L"1") value = L"-1";
            *args += L" +set " + key + L" " + value;
        }
        if (id == "cod4" && mode != L"sd")
            *args += L" +set " + prefix + L"waverespawndelay 0 +set scr_player_forcerespawn 1";
        *args += L" +map " + map;
        return;
    }
    if (id == "gta2") {
        *args = L"-N";
        env->push_back({L"GTA2_NET_AUTO", L"host"});
        if (!pass.empty()) env->push_back({L"GTA2_NET_PASS", pass});
        if (!fresh) return;  // older GTA2: the rest as last chosen in GTA2
        env->push_back({L"GTA2_NET_PROTO", lan ? L"lan" : L"steam"});
        if (!lan) env->push_back({L"GTA2_NET_WHO", who == L"friends" ? L"friends" : L"all"});
        if (!name.empty()) env->push_back({L"GTA2_NET_NAME", name.substr(0, 15)});
        std::wstring type = Clean(Val(v, "type"));
        for (auto kv : {std::make_pair("map", L"GTA2_NET_MAP"), std::make_pair("type", L"GTA2_NET_TYPE"),
                        std::make_pair("time", L"GTA2_NET_TIME"), std::make_pair("speed", L"GTA2_NET_SPEED"),
                        std::make_pair("cops", L"GTA2_NET_COPS"), std::make_pair("bots", L"GTA2_NET_BOTS")})
            if (!Clean(Val(v, kv.first)).empty()) env->push_back({kv.second, Clean(Val(v, kv.first))});
        if (type != L"tag" && !Clean(Val(v, "limit")).empty()) env->push_back({L"GTA2_NET_LIMIT", Clean(Val(v, "limit"))});
        return;
    }
    if (id == "deathrally" && fresh) {  // 0.6.0
        *args = std::wstring(L"-host ") + (lan ? L"lan" : L"steam");
        if (!lan) *args += std::wstring(L" -who ") + (who == L"friends" ? L"friends" : who == L"invite" ? L"private" : L"all");
        if (!name.empty()) *args += L" -name " + Q(name.substr(0, 10));
        if (!Clean(Val(v, "races")).empty()) *args += L" -races " + Clean(Val(v, "races"));
        if (!Clean(Val(v, "money")).empty()) *args += L" -money " + Clean(Val(v, "money"));
        if (!Clean(Val(v, "weapons")).empty()) *args += L" -weapons " + Clean(Val(v, "weapons"));
        std::wstring tracks;  // digits and commas only
        for (wchar_t c : Val(v, "tracks"))
            if ((c >= L'0' && c <= L'9') || c == L',') tracks.push_back(c);
        while (!tracks.empty() && tracks.back() == L',') tracks.pop_back();
        while (!tracks.empty() && tracks.front() == L',') tracks.erase(0, 1);
        *args += L" -tracks " + (tracks.empty() ? std::wstring(L"random") : tracks);
        if (!pass.empty()) *args += L" -password " + Q(pass);
        return;
    }
    if (id == "fifa98" && fresh) {  // 0.3.0
        *args = std::wstring(L"-host ") + (lan ? L"lan" : L"steam");
        if (!lan)  // "invite" with an older version: friends, never wider than asked
            *args += std::wstring(L" -who ") +
                     (who == L"invite" ? (InviteOnly(g) ? L"private" : L"friends") : who == L"friends" ? L"friends" : L"all");
        if (!name.empty()) *args += L" -name " + Q(name);
        return;
    }
    if (id == "generals" && fresh) {  // 0.9.8
        *args = std::wstring(L"-host ") + (lan ? L"lan" : L"online");
        if (!lan) *args += std::wstring(L" -who ") + (who == L"all" ? L"all" : L"friends");
        if (!name.empty()) *args += L" -gameName " + Q(name.substr(0, 32));
        for (auto kv : {std::make_pair("hostmap", L" -hostMap "), std::make_pair("max", L" -players "),
                        std::make_pair("money", L" -startingCash "), std::make_pair("super", L" -superweapons "),
                        std::make_pair("pass", L" -password ")})
            if (!Clean(Val(v, kv.first)).empty()) *args += kv.second + Q(Val(v, kv.first));
        return;
    }
    if (id == "halflife") {  // the stub passes everything after "--" to hl.exe; +map starts a listen server at once
        std::wstring map = Clean(Val(v, "map"));
        map.erase(std::remove_if(map.begin(), map.end(), [](wchar_t c) { return !(iswalnum((wint_t)c) || c == L'_'); }),
                  map.end());
        if (map.empty()) map = L"crossfire";
        int maxPlayers = _wtoi(Val(v, "max").c_str());
        if (maxPlayers < 2 || maxPlayers > 32) maxPlayers = 12;
        *args = L"--";
        if (!name.empty()) *args += L" +hostname " + Q(name.substr(0, 40));
        *args += L" +maxplayers " + std::to_wstring(maxPlayers);
        if (!pass.empty()) *args += L" +sv_password " + Q(pass);
        *args += L" +map " + map;
        return;
    }
    if (id == "ut2004" && Val(v, "for") == L"party") {
        std::wstring map;  // letters, digits, _ and - only
        for (wchar_t c : Val(v, "map"))
            if (c < 128 && (iswalnum((wint_t)c) || c == L'_' || c == L'-')) map += c;
        const std::wstring max = std::to_wstring(std::max(2, std::min(32, _wtoi(Val(v, "max").c_str()))));
        // The first word after "--" is the address that UT2004 opens. Not its own --host: that is for Steam, and says so in a window when there is none.
        static const std::pair<const wchar_t*, const wchar_t*> kinds[] = {{L"CTF-", L"XGame.xCTFGame"}, {L"ONS-", L"Onslaught.ONSOnslaughtGame"},
            {L"AS-", L"UT2k4Assault.ASGameInfo"}, {L"BR-", L"XGame.xBombingRun"}, {L"DOM-", L"XGame.xDoubleDom"}};
        const wchar_t* kind = L"XGame.xDeathMatch";
        for (const auto& k : kinds)
            if (map.rfind(k.first, 0) == 0) kind = k.second;
        *args = L"--no-steam -- " + map + L"?Game=" + kind + L"?MaxPlayers=" + max + L"?Listen";
        return;
    }
    if (id == "flatout2") env->push_back({L"FO2_STEAM", lan ? L"0" : L"1"});  // start.cpp: kept when set, else 1
    if (id == "swat4") {
        Swat4Command(g, util::N(Val(v, "edition")), args, env);
        return;
    }
    *args = p.hostArgs ? p.hostArgs : L"";
}

void Swat4Command(const Game& g, const std::string& edition, std::wstring* args, Env* env) {
    env->clear();
    *args = L"--tss";  // every version knows it
    if (edition != "swat4") return;
    const std::string launcher = gameupdate::Swat4Launcher(g);
    *args = launcher.empty() || CompareVersions(launcher, "0.1.4") >= 0 ? L"--original" : L"--swat4";
    // An older launcher can update itself first and then start again with the same --swat4, which by then means the
    // expansion. So not at this start; UPDATE on the card does it.
    if (*args == L"--swat4") env->push_back({L"SWAT4ONLINE_NOUPDATE", L"1"});
}

bool AddressJoinPassword(const Game& g) {
    if (!g.profile) return false;
    std::string id = g.profile->id;
    return id == "cod4" || id == "cod2" || ((id == "deathrally" || id == "generals") && HostSwitches(g));
}

bool AddressJoin(const Game& g, const std::string& address, const std::wstring& password, std::wstring* args,
                 Env* env) {
    args->clear();
    env->clear();
    if (!g.profile) return false;
    const Profile& p = *g.profile;
    std::string id = p.id;
    std::wstring addr = util::W(address), pass = Clean(password);
    if (id == "cod4" || id == "cod2") {
        if (id == "cod4") *args = L"--play ";
        if (!pass.empty()) *args += L"+set password " + Q(pass) + L" ";
        *args += L"+connect " + Clean(addr);
        return true;
    }
    if (id == "mw2") {  // mw2-launcher passes only its --game-args value on to IW4x
        *args = L"--game-args " + Q(L"+connect " + Clean(addr));
        return true;
    }
    if (id == "gta2") {
        std::wstring host = addr.substr(0, addr.find(L':'));
        *args = L"-N";
        env->push_back({L"GTA2_NET_AUTO", L"join"});
        env->push_back({L"GTA2_NET_JOIN", L"lan:" + host});
        if (HostSwitches(g)) env->push_back({L"GTA2_NET_PROTO", L"lan"});
        return true;
    }
    if (id == "deathrally" && HostSwitches(g)) {  // 0.6.0: +connect <ip>[:port] (default 20480)
        *args = L"+connect " + Clean(addr);
        if (!pass.empty()) *args += L" -password " + Q(pass);
        return true;
    }
    if (id == "generals" && HostSwitches(g)) {  // 0.9.8
        *args = L"-join " + Clean(addr.substr(0, addr.find(L':')));
        if (!pass.empty()) *args += L" -password " + Q(pass);
        return true;
    }
    if (id == "fifa98" && HostSwitches(g)) {  // 0.3.0 (no passwords in FIFA 98)
        *args = L"-join lan:" + Clean(addr.substr(0, addr.find(L':')));
        return true;
    }
    *args = p.playArgs ? p.playArgs : L"";
    return false;
}

std::wstring SteamJoinArgs(const Game& g, const std::string& lobby, const std::wstring& password) {
    if (!g.profile || !HostSwitches(g)) return {};
    std::string id = g.profile->id;
    if (id == "cod4") {  // 0.5.0: the launcher looks up the host and Steam port itself
        std::wstring a = L"--join-lobby " + Clean(util::W(lobby));
        if (!Clean(password).empty()) a += L" --password " + Q(password);
        return a;
    }
    if (id == "fifa98") return L"-join steam:" + Clean(util::W(lobby));
    if (id == "deathrally" && !Clean(password).empty())
        return L"+connect_lobby " + Clean(util::W(lobby)) + L" -password " + Q(password);
    return {};
}

namespace {

bool SteamClientRunning() {
    wchar_t test[8];
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_STEAM", test, 8);
    if (n && n < 8) return _wcsicmp(test, L"on") == 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;  // cannot tell: let the game's own launcher say it
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL more = Process32FirstW(snap, &pe); more && !found; more = Process32NextW(snap, &pe))
        found = _wcsicmp(pe.szExeFile, L"steam.exe") == 0;
    CloseHandle(snap);
    return found;
}

}  // namespace

std::string SteamProblem(const Game& g) {
    if (!g.profile || !g.profile->steamApp || g.plain != Plain::No) return {};
    std::string game = util::N(g.profile->name);
    if (game.size() > 7 && game.compare(game.size() - 7, 7, " Online") == 0) game.resize(game.size() - 7);
    const bool test = GetEnvironmentVariableW(L"TWOFLY_TEST_STEAM", nullptr, 0) > 0;
    if (!g.profile->steamStarts && !SteamClientRunning())
        return "Start Steam first: " + game + " plays on Steam, signed in with the game in your library";
    // The mod's launcher plays the installed Steam game, and R6 Vegas 2 always starts through Steam; a repack brings
    // the game's files itself and only needs it in the library. Steam writes Installed=0 for a game it knows but has
    // not installed; no key says nothing (then the game's own launcher tells).
    const bool usesInstall = g.profile->id == std::string("r6v2") ||
                             PathMatchSpecW(g.file.c_str(), L"mw2-launcher*.exe;left-4-dead-2*.exe");
    DWORD installed = 1, size = sizeof installed;
    const std::wstring key = L"Software\\Valve\\Steam\\Apps\\" + std::to_wstring(g.profile->steamApp);
    if (usesInstall && !test && RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Installed", RRF_RT_REG_DWORD, nullptr, &installed, &size) ==
                     ERROR_SUCCESS &&
        installed == 0)
        return game + " is not installed in Steam: install it there first, this mod plays on top of it";
    return {};
}

}  // namespace games
