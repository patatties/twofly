#include "partykeys.h"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>

#include "util.h"

namespace partykeys {
namespace {

// Where a game keeps its key. Both of these are our own builds, whose mod gives the key of cdkey.dat to the game: 20 characters, encrypted
// with DPAPI (call-of-duty-2: src\core\cdkeystore.h, from mod 0.2.37; call-of-duty-4: src\common\cdkey.cpp, src\mod\registry.cpp).
struct Way {
    const char* game;
    const char* since;             // the first version that reads the file on every way it is started
    const wchar_t* folder;         // below My Games
    const wchar_t* about;          // the description that the game itself writes with it
    const wchar_t* registry[2];    // where the original game keeps one: HKLM (32-bit) and what Windows makes of that for a normal user
};
const Way kWays[] = {
    {"cod2", "0.2.37", L"CoD2-Online", L"CoD2 Online CD key",
     {L"SOFTWARE\\Activision\\Call of Duty 2", L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\Activision\\Call of Duty 2"}},
    // The game opens its registry key with RegOpenKeyA, which the mod only answers from 0.6.3: before that cdkey.dat never reached the game.
    {"cod4", "0.6.3", L"Call of Duty 4 - Modern Warfare", L"cod4-online cd-key",
     {L"SOFTWARE\\Activision\\Call of Duty 4", L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\Activision\\Call of Duty 4"}},
};
constexpr size_t kLength = 20;

const Way* WayOf(const std::string& game) {
    for (const auto& w : kWays)
        if (game == w.game) return &w;
    return nullptr;
}
std::wstring KeyFile(const Way& w) { return games::MyGames() + L"\\" + w.folder + L"\\cdkey.dat"; }
std::wstring StockFile() { return util::DataDir() + L"\\partykeys.dat"; }

bool Test() {
    wchar_t v[4];
    return GetEnvironmentVariableW(L"TWOFLY_TESTMODE", v, 4) == 1 && v[0] == L'1';
}
// There is a value; it is not read.
bool HasValue(HKEY root, const wchar_t* path, REGSAM extra) {
    HKEY k;
    if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | extra, &k) != ERROR_SUCCESS) return false;
    DWORD size = 0;
    const bool there = RegQueryValueExW(k, L"codkey", nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS && size > 2;
    RegCloseKey(k);
    return there;
}

// On a Mac the game runs in a Wine prefix of its own. cdkey.dat is the same file in both: Documents is the Mac's, and Wine's DPAPI goes by the
// name of the user, not by the prefix. The registry of the game is not ours to open there; it is a text file (macos/gamesmac.sh copies the key
// of an older TwoFly.app from "prefix" into the prefix of the games). The key in it is not kept.
bool MacHasValue(const std::wstring& support, const wchar_t* path) {
    std::string section = util::N(std::wstring(wcsrchr(path, L'\\') + 1)) + "]";
    bool there = false;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW((support + L"\\prefix*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        for (const wchar_t* file : {L"\\system.reg", L"\\user.reg"}) {
            std::string text = util::ReadFile(support + L"\\" + fd.cFileName + file);
            for (size_t p = text.find(section); p != std::string::npos && !there; p = text.find(section, p + 1)) {
                const size_t value = text.find("\n\"codkey\"=\"", p);
                there = value != std::string::npos && value < text.find("\n[", p) && value + 11 < text.size() && text[value + 11] != '"';
            }
            Wipe(&text);
        }
    } while (!there && FindNextFileW(h, &fd));
    FindClose(h);
    return there;
}

bool Protect(const std::string& plain, const wchar_t* about, std::string* out) {
    DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()}, sealed{};
    if (!CryptProtectData(&in, about, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed)) return false;
    out->assign((const char*)sealed.pbData, sealed.cbData);
    LocalFree(sealed.pbData);
    return true;
}
bool Unprotect(const std::string& sealed, std::string* out) {
    DATA_BLOB in{(DWORD)sealed.size(), (BYTE*)sealed.data()}, plain{};
    if (sealed.empty() || !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return false;
    out->assign((const char*)plain.pbData, plain.cbData);
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return true;
}

// All games, one "game<TAB>key" on a line. False: there is a file that this Windows user cannot read.
bool ReadStore(std::vector<std::pair<std::string, std::string>>* all) {
    all->clear();
    const DWORD there = GetFileAttributesW(StockFile().c_str());
    if (there == INVALID_FILE_ATTRIBUTES && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) return true;
    std::string text;
    if (!Unprotect(util::ReadFile(StockFile()), &text)) return false;
    for (size_t p = 0; p < text.size();) {
        const size_t e = std::min(text.find('\n', p), text.size()), tab = text.find('\t', p);
        if (tab < e) all->push_back({text.substr(p, tab - p), text.substr(tab + 1, e - tab - 1)});
        p = e + 1;
    }
    Wipe(&text);
    return true;
}

}  // namespace

void Wipe(std::string* s) {
    if (!s->empty()) SecureZeroMemory(&(*s)[0], s->size());
    s->clear();
}
void Wipe(std::vector<std::string>* keys) {
    for (auto& k : *keys) Wipe(&k);
    keys->clear();
}

bool Takes(const std::string& game) { return WayOf(game) != nullptr; }
bool Ready(const games::Game& g) {
    const Way* w = g.profile ? WayOf(g.profile->id) : nullptr;
    return w && !g.localVersion.empty() && games::CompareVersions(g.localVersion, w->since) >= 0;
}

bool HasOwn(const games::Game& g) {
    const Way* w = g.profile ? WayOf(g.profile->id) : nullptr;
    if (!w) return true;
    SetLastError(0);
    if (GetFileAttributesW(KeyFile(*w).c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    const DWORD why = GetLastError();
    if (why != ERROR_FILE_NOT_FOUND && why != ERROR_PATH_NOT_FOUND) return true;  // cannot be told: leave it alone
    wchar_t bridge[1024];  // <support>\gamesmac
    const DWORD n = GetEnvironmentVariableW(L"TWOFLY_GAMESMAC_DIR", bridge, 1024);
    if (n && n < 1024 && w->registry[0] && MacHasValue(std::wstring(bridge).substr(0, std::wstring(bridge).find_last_of(L'\\')), w->registry[0])) return true;
    if (Test()) return false;  // a test never looks at the player's registry
    if (w->registry[0] && HasValue(HKEY_LOCAL_MACHINE, w->registry[0], KEY_WOW64_32KEY)) return true;
    return w->registry[1] && HasValue(HKEY_CURRENT_USER, w->registry[1], 0);
}

Put Store(const games::Game& g, const std::string& key) {
    const Way* w = g.profile ? WayOf(g.profile->id) : nullptr;
    if (!w || !Valid(w->game, key) || !Ready(g)) return Put::Failed;
    const std::wstring file = KeyFile(*w), temp = file + L".new", own = file.substr(0, file.find_last_of(L'\\')) + L"\\cdkey.own";
    std::string now;
    const bool same = Unprotect(util::ReadFile(file), &now) && now == key;
    Wipe(&now);
    if (same) return Put::Same;
    CreateDirectoryW(file.substr(0, file.find_last_of(L'\\')).c_str(), nullptr);
    // What the player had before the party gave him one is kept once, as it is (encrypted), in cdkey.own.
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES && !CopyFileW(file.c_str(), own.c_str(), TRUE) && GetLastError() != ERROR_FILE_EXISTS) return Put::Failed;
    std::string sealed;
    if (!Protect(key, w->about, &sealed)) return Put::Failed;
    if (!util::WriteFile(temp, sealed) || util::ReadFile(temp) != sealed || !MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return DeleteFileW(temp.c_str()), Put::Failed;
    return Put::Stored;
}

std::string Clean(const std::string& typed) {
    std::string out;
    for (char c : typed) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out += c;
    }
    return out;
}
bool Valid(const std::string& game, const std::string& key) { return Takes(game) && key.size() == kLength && Clean(key) == key; }

std::vector<std::string> Load(const std::string& game) {
    std::vector<std::pair<std::string, std::string>> all;
    std::vector<std::string> out;
    ReadStore(&all);
    for (auto& a : all) {
        if (a.first == game && Valid(game, a.second)) out.push_back(a.second);
        Wipe(&a.second);
    }
    return out;
}

bool Save(const std::string& game, const std::vector<std::string>& keys) {
    std::vector<std::pair<std::string, std::string>> all;
    if (!ReadStore(&all)) return false;  // of another user or damaged: never write over it
    std::string text;
    for (auto& a : all) {
        if (a.first != game) text += a.first + "\t" + a.second + "\n";
        Wipe(&a.second);
    }
    for (const auto& k : keys) text += game + "\t" + k + "\n";
    std::string sealed;
    if (text.empty()) return DeleteFileW(StockFile().c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    const bool ok = Protect(text, L"TwoFly party keys", &sealed);
    Wipe(&text);
    if (!ok) return false;
    const std::wstring temp = StockFile() + L".new";
    if (!util::WriteFile(temp, sealed) || util::ReadFile(temp) != sealed) return DeleteFileW(temp.c_str()), false;
    return MoveFileExW(temp.c_str(), StockFile().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

int Add(const std::string& game, const std::string& typed, std::vector<std::string>* keys, int* bad) {
    int added = 0;
    *bad = 0;
    for (size_t p = 0; p < typed.size();) {
        const size_t e = std::min(typed.find_first_of("\r\n,;", p), typed.size());
        std::string line = typed.substr(p, e - p), key = Clean(line);
        p = e + 1;
        if (key.empty()) continue;
        if (!Valid(game, key)) ++*bad;
        else if (std::find(keys->begin(), keys->end(), key) == keys->end()) keys->push_back(key), ++added;
        Wipe(&key), Wipe(&line);
    }
    return added;
}

}  // namespace partykeys
