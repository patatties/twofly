// The mod on a player's own game folder: see modfolder.h. The file steps are those of the mods' own installers:
//   Death Rally  death-rally-online mod/package/install.ps1
//   GTA2         gta2-online mod/package/install.ps1 and uninstall.ps1
#include "modfolder.h"

#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#include "cloud.h"
#include "gameupdate.h"
#include "util.h"

namespace modfolder {
namespace {

using games::Game;
using games::Plain;

// ---------------------------------------------------------------- what TwoFly recognizes

struct Known {  // a file of the original game as the mod needs it
    const wchar_t* file;
    unsigned long long size;
    const char* sha;  // SHA-256, lower case
};

struct Signature {
    const char* id;
    const wchar_t* name;                 // on the card
    const wchar_t* exe;                  // the original's own exe
    bool ownName;                        // no other program is called that (our one-file builds neither)
    std::vector<const wchar_t*> need;    // must be there too, or files are missing
    std::vector<const wchar_t*> helper;  // programs of the game that get no card of their own
    unsigned long long size;             // of the exe, when one edition is known (0 = none)
    // Only for games whose mod TwoFly can put in the folder:
    std::vector<Known> original;         // the files the mod is made for
    const wchar_t* dll;                  // the mod's own DLL
    const char* marker;                  //   ... and the text before the version in it
};

const std::vector<Signature>& Signatures() {
    static const std::vector<Signature> s = {
        {"deathrally", L"Death Rally", L"dr.exe", false,
         {L"SDL.dll", L"fmod.dll", L"msvcr71.dll", L"ENGINE.BPA", L"MENU.BPA", L"MUSICS.BPA", L"IBFILES.BPA", L"TR0.BPA"},
         {L"uninstall.exe"}, 365952,
         {{L"dr.exe", 365952, "54fe789faca583d67b8e73e7c58908f3f1468c5c8f75942239a60483ae9be58c"},
          {L"SDL.dll", 321536, "15537c9176d7e6d5c28c607c4b147c8c2a7c45102b1b8e836b38d2f9449fc8ce"}},
         L"SDL.dll", "DRONLINE-VERSION="},
        {"gta2", L"GTA2", L"gta2.exe", false,
         {L"gta2 manager.exe", L"data", L"mss32.dll", L"binkw32.dll"},
         {L"gta2 manager.exe", L"dgVoodooCpl.exe"}, 1667072,
         {{L"gta2.exe", 1667072, "420af867036b1a66ef94c54b8db2e7e654da359031987c6602bcfa74972e089f"},
          {L"gta2 manager.exe", 479232, "e1d2a0b31f52e643a0d1aedca36346de45e16660978e6850e316f2137fa0657e"}},
         L"dplayx.dll", "GTA2ONLINE-VERSION="},
        // Recognized only: TwoFly cannot put the mods of these games in a plain folder yet.
        {"cod4", L"Call of Duty 4", L"iw3mp.exe", true, {L"main", L"zone"}, {L"iw3sp.exe"}, 0, {}, nullptr, nullptr},
        {"cod2", L"Call of Duty 2", L"CoD2MP_s.exe", true, {L"main"}, {L"CoD2SP_s.exe"}, 0, {}, nullptr, nullptr},
        {"generals", L"Generals Zero Hour", L"Generals.exe", false, {L"Game.dat", L"INIZH.big"}, {L"WorldBuilder.exe"}, 0,
         {}, nullptr, nullptr},
        {"fifa98", L"FIFA 98", L"fifartwc.exe", true, {}, {}, 1616384, {}, nullptr, nullptr},
        {"swat4", L"SWAT 4", L"Swat4.exe", true, {}, {L"Swat4DedicatedServer.exe"}, 0, {}, nullptr, nullptr},
        {"flatout2", L"FlatOut 2", L"FlatOut2.exe", false, {L"fo2a.bfs", L"filesystem"}, {}, 2990080, {}, nullptr, nullptr},
    };
    return s;
}

const Signature* Sig(const std::string& id) {
    for (const auto& s : Signatures())
        if (id == s.id) return &s;
    return nullptr;
}
const Signature* Sig(const Game& g) { return g.profile ? Sig(g.profile->id) : nullptr; }

// dgVoodoo2, which GTA2 needs on today's Windows: the version and hash that the mod's own installer names.
const char kDgvUrl[] = "https://github.com/dege-diosg/dgVoodoo2/releases/download/2.87.6/dgVoodoo2_87_6.zip";
const char kDgvSha[] = "9afa493396feec7108f42a2d97661eef96bbaac5addf0dfb5cfbc3001cd76a0a";
constexpr unsigned long long kDgvSize = 9244362;
const char kDdrawSha[] = "f68cd82bfb585c9b6676c6282b0fac713c9567eae624bc991c5bcfe5881c7bef";
const char kD3dimmSha[] = "85aa1d15d6880dbe927458f6a045a631264ba128528010b7296ec5c3a640e0ac";
// Valve's steam_api.dll as both mods have shipped it so far (to tell whose it is in a folder TwoFly did not mod).
const char kSteamApiSha[] = "8d36de57cc6436f4e82ee672023f17a7f83a7a55af558582c2c139f83fb33ed0";

const wchar_t kAttr3[] = L"data\\attract\\attr3.rep", kAttr1[] = L"data\\attract\\attr1.rep";

// ---------------------------------------------------------------- small file helpers

constexpr DWORD kNotHere = FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE;

void Log(const std::string& s) { util::Log("mod: " + s); }

DWORD Attr(const std::wstring& p) { return GetFileAttributesW(p.c_str()); }
bool Exists(const std::wstring& p) { return Attr(p) != INVALID_FILE_ATTRIBUTES; }
bool IsFolder(const std::wstring& p) { return Exists(p) && (Attr(p) & FILE_ATTRIBUTE_DIRECTORY); }
bool CloudOnly(const std::wstring& p) { return Exists(p) && (Attr(p) & kNotHere); }
std::wstring DirOf(const std::wstring& p) { return p.substr(0, p.find_last_of(L'\\')); }
std::wstring NameOf(const std::wstring& p) { return p.substr(p.find_last_of(L'\\') + 1); }
std::wstring Low(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
bool Under(const std::wstring& path, const std::wstring& dir) {
    return path.size() > dir.size() && _wcsnicmp(path.c_str(), dir.c_str(), dir.size()) == 0 && path[dir.size()] == L'\\';
}

void Delete(const std::wstring& p) {
    if (!Exists(p)) return;
    if (!DeleteFileW(p.c_str())) {
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);  // read-only
        DeleteFileW(p.c_str());
    }
}

void DeleteTree(const std::wstring& dir) {  // only for folders of TwoFly itself, in My Games\TwoFly
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) Delete(dir + L"\\" + n);
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        else DeleteTree(dir + L"\\" + n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(dir.c_str());
}

std::string Hash(const std::wstring& p) {  // "" = not there (or not readable)
    uint64_t size;
    std::string hex;
    return !p.empty() && Exists(p) && gameupdate::FileSha256(p, &size, &hex) ? hex : std::string();
}

bool WriteAll(const std::wstring& p, const std::string& data) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = (data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size())) &&
              FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}

std::string ErrText(DWORD e) {
    switch (e) {
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
        case ERROR_USER_MAPPED_FILE: return "it is in use by another program. Close that and try again";
        case ERROR_ACCESS_DENIED: return "Windows does not allow it (in use, or protected)";
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL: return "the disk is full";
        default: return "error " + std::to_string(e);
    }
}

// SHA-256 of the files of the games, remembered by path, size and date (My Games\TwoFly\cache\hashes.txt).
struct Hashes {
    std::mutex lock;
    std::map<std::string, std::string> seen;  // "<size> <date> <path>" -> hash
    bool loaded = false;

    static std::wstring File() { return util::DataDir() + L"\\cache\\hashes.txt"; }
    void Load() {
        if (loaded) return;
        loaded = true;
        std::string text = util::ReadFile(File());
        for (size_t p = 0; p < text.size();) {
            size_t e = text.find('\n', p);
            if (e == std::string::npos) break;
            if (e - p > 65 && text[p + 64] == ' ') seen[text.substr(p + 65, e - p - 65)] = text.substr(p, 64);
            p = e + 1;
        }
        if (seen.size() > 500) seen.clear();
    }
    void Save() {
        std::string out;
        for (const auto& kv : seen) out += kv.second + " " + kv.first + "\n";
        util::WriteFile(File(), out);
    }
};
Hashes& Known() {
    static Hashes* h = new Hashes;  // never freed: threads may still use it when TwoFly ends
    return *h;
}

std::string CachedHash(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & kNotHere)) return {};
    const std::string key =
        std::to_string(((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow) + " " +
        std::to_string(((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime) +
        " " + util::N(Low(path));
    Hashes& h = Known();
    std::lock_guard<std::mutex> hold(h.lock);
    h.Load();
    auto it = h.seen.find(key);
    if (it != h.seen.end()) return it->second;
    std::string hex = Hash(path);
    if (hex.empty()) return hex;
    h.seen[key] = hex;
    h.Save();
    return hex;
}

// The images of all running programs (not TwoFly's own), lower case.
std::vector<std::wstring> RunningImages() {
    std::vector<std::wstring> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    const std::wstring self = Low(util::ExePath());
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        wchar_t img[MAX_PATH * 4];
        DWORD len = MAX_PATH * 4;
        if (QueryFullProcessImageNameW(h, 0, img, &len)) {
            std::wstring i = Low(std::wstring(img, len));
            if (i != self) out.push_back(i);
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return out;
}

bool RunningIn(const std::wstring& root, const std::vector<std::wstring>& images) {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetLongPathNameW(root.c_str(), buf, MAX_PATH * 4);
    std::wstring dir = Low(n && n < MAX_PATH * 4 ? std::wstring(buf, n) : root);
    for (const auto& i : images)
        if (Under(i, dir)) return true;
    return false;
}

// May TwoFly add files to this folder? Asks Windows, writes nothing.
bool Writable(const std::wstring& dir) {
    HANDLE h = CreateFileW(dir.c_str(), FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

bool EnoughSpace(const std::wstring& dir, unsigned long long need, std::string* why) {
    ULARGE_INTEGER avail;
    if (!GetDiskFreeSpaceExW(dir.c_str(), &avail, nullptr, nullptr) || avail.QuadPart >= need) return true;
    *why = "there is not enough free space on the disk of " + util::N(dir) + " (" + std::to_string(need >> 20) + " MB needed)";
    return false;
}

// ---------------------------------------------------------------- the record of a modded folder

struct Entry {
    std::wstring rel;           // path below the game folder
    std::string before, after;  // SHA-256 of the old and the new file ("" = there is none)
    std::wstring source;        // where the old file can be read ("" = there is none)
};

struct Manifest {
    bool recorded = false;  // made by TwoFly; false: put together from what the mod's own installer left
    std::string game, version;
    std::wstring folder;
    std::vector<Entry> files;
    std::set<std::wstring> had;      // Leftovers names (lower case) that were there before the mod: not the mod's
    std::vector<std::wstring> dirs;  // folders TwoFly made
    Entry* Find(const std::wstring& rel) {
        for (auto& e : files)
            if (Same(e.rel, rel)) return &e;
        return nullptr;
    }
};

// Every path the mod may touch. Also the check on what a manifest says: nothing outside this list is ever changed.
std::vector<std::wstring> ModFiles(const std::string& id) {
    if (id == "deathrally") return {L"SDL_remedy.dll", L"steam_api.dll", L"SDL.dll"};
    return {L"DDraw.dll", L"D3DImm.dll", L"dgVoodoo.conf", kAttr3, L"steam_api.dll", L"dplayx.dll"};
}

// What else the mod's zip, its installer or its own updater can leave in the folder. REMOVE MOD deletes it only when
// it was not there before and (the texts and scripts) its contents are the mod's.
std::vector<std::wstring> Leftovers(const std::string& id) {
    if (id == "deathrally")
        return {L"install.cmd", L"install.ps1", L"uninstall.cmd", L"README-death-rally-online.txt",
                L"THIRD-PARTY-NOTICES.md", L"LICENSE"};
    return {L"install.cmd", L"install.ps1", L"uninstall.cmd", L"uninstall.ps1", L"README-gta2-online.txt",
            L"THIRD-PARTY-NOTICES.md", L"LICENSE", L"gta2-online.log", L"dplayx.dll.gta2online-backup",
            L"steam_api.dll.gta2online-backup", L"DDraw.dll.gta2online-backup", L"D3DImm.dll.gta2online-backup",
            L"dgVoodoo.conf.gta2online-created", std::wstring(kAttr3) + L".gta2online-created"};
}

bool ModText(const std::wstring& path) {  // a readme, licence or script that came with the mod
    const std::wstring n = Low(NameOf(path));
    if (n.find(L".gta2online-") != std::wstring::npos || n == L"gta2-online.log") return true;
    if (CloudOnly(path)) return false;
    std::string t = util::ReadFile(path);
    if (t.size() > (1u << 20)) return false;
    for (auto& c : t) c = (char)tolower((unsigned char)c);
    for (const char* k : {"patatties", "gta2-online", "gta2 online", "death-rally-online", "death rally online"})
        if (t.find(k) != std::string::npos) return true;
    return false;
}

// My Games\TwoFly\mods\<game>-<folder id>
std::wstring RecordDir(const std::string& id, const std::wstring& root) {
    unsigned long long h = 1469598103934665603ull;  // FNV-1a of the path
    for (wchar_t c : Low(root)) {
        h = (h ^ (c & 0xFF)) * 1099511628211ull;
        h = (h ^ (c >> 8)) * 1099511628211ull;
    }
    wchar_t hex[20];
    swprintf(hex, 20, L"%016llx", h);
    return util::DataDir() + L"\\mods\\" + util::W(id) + L"-" + hex;
}

std::vector<std::string> Fields(const std::string& line) {
    std::vector<std::string> f;
    for (size_t p = 0;;) {
        size_t e = line.find('\t', p);
        f.push_back(line.substr(p, e == std::string::npos ? e : e - p));
        if (e == std::string::npos) return f;
        p = e + 1;
    }
}

template <class F>
void Lines(const std::string& text, F f) {
    for (size_t p = 0; p < text.size();) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) return;  // an unfinished last line does not count
        f(Fields(text.substr(p, e - p)));
        p = e + 1;
    }
}

std::string Hex(const std::string& s) {  // a hash from a file of ours, or ""
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos ? s : std::string();
}
std::string Dash(const std::string& s) { return s.empty() ? "-" : s; }

// The old file with this hash in the record folder.
std::wstring BackupPath(const std::wstring& dir, const std::wstring& rel, const std::string& sha) {
    return dir + L"\\backup\\" + util::W(sha.substr(0, 12)) + L"-" + NameOf(rel);
}

std::string Serialize(const Manifest& m) {
    std::string t = "twofly-mod\t1\ngame\t" + m.game + "\nversion\t" + m.version + "\nfolder\t" + util::N(m.folder) + "\n";
    for (const auto& e : m.files) t += "file\t" + util::N(e.rel) + "\t" + Dash(e.before) + "\t" + Dash(e.after) + "\n";
    for (const auto& h : m.had) t += "had\t" + util::N(h) + "\n";
    for (const auto& d : m.dirs) t += "dir\t" + util::N(d) + "\n";
    return t + "end\n";
}

bool Load(const std::string& id, const std::wstring& dir, Manifest* m) {
    *m = Manifest();
    bool head = false, end = false;
    const auto allowed = ModFiles(id);
    Lines(util::ReadFile(dir + L"\\manifest.txt"), [&](const std::vector<std::string>& f) {
        if (f[0] == "end") end = true;
        if (f.size() < 2) return;
        if (f[0] == "twofly-mod") head = f[1] == "1";
        if (f[0] == "game") m->game = f[1];
        if (f[0] == "version") m->version = f[1];
        if (f[0] == "folder") m->folder = util::W(f[1]);
        if (f[0] == "had") m->had.insert(util::W(f[1]));
        if (f[0] == "dir" && f[1] == "player") m->dirs.push_back(L"player");
        if (f[0] == "file" && f.size() == 4) {
            Entry e;
            e.rel = util::W(f[1]);
            e.before = Hex(f[2]);
            e.after = Hex(f[3]);
            if (!e.before.empty()) e.source = BackupPath(dir, e.rel, e.before);
            if (std::any_of(allowed.begin(), allowed.end(), [&](const std::wstring& a) { return Same(a, e.rel); }))
                m->files.push_back(e);
        }
    });
    return m->recorded = head && end && m->game == id;
}

std::string ModVersionIn(const Signature& s, const std::wstring& root) {
    return gameupdate::MarkerVersion(util::ReadFile(root + L"\\" + s.dll), s.marker);
}

// The record of this folder. A folder that was moved or copied keeps it: the record whose files are all in it.
// No record: what the mod's own installer (install.ps1) is known to have done, as far as it can be proven.
Manifest RecordOf(const Signature& s, const std::wstring& root) {
    Manifest m;
    if (Load(s.id, RecordDir(s.id, root), &m)) return m;
    const std::wstring mods = util::DataDir() + L"\\mods\\";
    std::vector<std::wstring> others;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((mods + util::W(s.id) + L"-*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do others.push_back(mods + fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (const auto& o : others) {
        Manifest c;
        if (!Load(s.id, o, &c) || c.files.empty()) continue;
        bool all = true;
        for (const auto& e : c.files)  // dgVoodoo.conf is the player's to change
            if (!e.after.empty() && !Same(e.rel, L"dgVoodoo.conf")) all = all && Hash(root + L"\\" + e.rel) == e.after;
        if (!all) continue;
        Log(util::N(root) + ": uses the record of " + util::N(c.folder) + " (a moved or copied folder)");
        return c;
    }
    m = Manifest();
    m.game = s.id;
    m.folder = root;
    m.version = ModVersionIn(s, root);
    auto at = [&](const std::wstring& rel) { return root + L"\\" + rel; };
    auto add = [&](const std::wstring& rel, const std::string& after, const std::wstring& old) {
        if (!Exists(at(rel))) return;
        Entry e;
        e.rel = rel;
        e.after = after;
        e.before = Hash(old);
        if (!e.before.empty()) e.source = old;
        else if (Hash(at(rel)) != after) return;  // not known to be the mod's: it stays
        m.files.push_back(e);
    };
    if (std::string(s.id) == "deathrally") {
        add(L"SDL_remedy.dll", Hash(at(L"SDL_remedy.dll")), L"");
        add(L"steam_api.dll", kSteamApiSha, L"");
        add(L"SDL.dll", Hash(at(L"SDL.dll")), at(L"SDL_remedy.dll"));
    } else {
        const std::wstring b = L".gta2online-backup";
        add(L"DDraw.dll", kDdrawSha, at(L"DDraw.dll" + b));
        add(L"D3DImm.dll", kD3dimmSha, at(L"D3DImm.dll" + b));
        for (const std::wstring& rel : {std::wstring(L"dgVoodoo.conf"), std::wstring(kAttr3)})
            if (Exists(at(rel + L".gta2online-created"))) add(rel, Hash(at(rel)), L"");
        add(L"steam_api.dll", kSteamApiSha, at(L"steam_api.dll" + b));
        add(L"dplayx.dll", Hash(at(L"dplayx.dll")), at(L"dplayx.dll" + b));
    }
    return m;
}

// ---------------------------------------------------------------- changing files, all or nothing

struct Op {
    std::wstring rel;
    std::string have, want;  // SHA-256 now and afterwards ("" = no file)
    std::wstring source;     // the file whose contents go there (want not "")
};

const wchar_t kNew[] = L".twofly-new", kOld[] = L".twofly-old";

// Background tests: TWOFLY_TEST_FAILAT=<step> fails there, "!<step>" ends TwoFly there as if it was killed. Steps:
// download, unpack, backup:<n>, write:<n>, swap:<n> (the old file has gone, the new one is not there yet), verify,
// commit, cleanup.
bool Step(const std::string& name, std::string* why) {
    if (gameupdate::TestSource().empty()) return true;
    wchar_t buf[64];
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_FAILAT", buf, 64);
    const std::string at = n && n < 64 ? util::N(std::wstring(buf, n)) : std::string();
    if (at == "!" + name) TerminateProcess(GetCurrentProcess(), 99);
    if (at != name) return true;
    *why = "test: failed at " + name;
    return false;
}

struct Lock {  // one TwoFly at a time works on a folder
    HANDLE h;
    bool held = false;
    Lock(const std::wstring& dir, DWORD wait) {
        h = CreateMutexW(nullptr, FALSE, (L"Local\\TwoFlyMod-" + NameOf(dir)).c_str());
        DWORD r = h ? WaitForSingleObject(h, wait) : WAIT_FAILED;
        held = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    ~Lock() {
        if (held) ReleaseMutex(h);
        if (h) CloseHandle(h);
    }
};

// journal.txt: changes that are being made. Renaming it to journal.done is the moment they count.
struct Journal {
    std::wstring root;
    std::vector<Op> ops;
    bool remove = false, keepBackup = false;
};

bool LoadJournal(const std::string& id, const std::wstring& path, Journal* j) {
    *j = Journal();
    bool end = false;
    auto allowed = ModFiles(id);
    for (const auto& l : Leftovers(id)) allowed.push_back(l);
    Lines(util::ReadFile(path), [&](const std::vector<std::string>& f) {
        if (f[0] == "end") end = true;
        if (f[0] == "remove") j->remove = true;
        if (f[0] == "keep-backup") j->keepBackup = true;
        if (f[0] == "folder" && f.size() > 1) j->root = util::W(f[1]);
        if (f[0] == "op" && f.size() == 4) {
            Op o;
            o.rel = util::W(f[1]);
            o.have = Hex(f[2]);
            o.want = Hex(f[3]);
            if (std::any_of(allowed.begin(), allowed.end(), [&](const std::wstring& a) { return Same(a, o.rel); }))
                j->ops.push_back(o);
        }
    });
    return end && !j->root.empty();
}

// After the commit: the record gets its final form and the old files go. Can be repeated (after a crash).
void Finish(const std::wstring& dir, const Journal& j) {
    if (!j.remove) {
        if (Exists(dir + L"\\manifest.next"))
            MoveFileExW((dir + L"\\manifest.next").c_str(), (dir + L"\\manifest.txt").c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } else if (j.keepBackup) {
        MoveFileExW((dir + L"\\manifest.txt").c_str(), (dir + L"\\removed.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    } else {
        Delete(dir + L"\\manifest.txt");
        // removed.txt: an earlier REMOVE MOD left files that someone had changed, so backups of then still count.
        if (!Exists(dir + L"\\removed.txt")) DeleteTree(dir + L"\\backup");
    }
    bool clean = true;
    for (const auto& o : j.ops) {
        const std::wstring old = j.root + L"\\" + o.rel + kOld;
        Delete(old);
        clean = clean && !Exists(old);
    }
    if (!clean) return Log("an old file is still in use, it is deleted later");  // journal.done stays: next time
    Delete(dir + L"\\journal.done");
    if (j.remove && !j.keepBackup) RemoveDirectoryW(dir.c_str());  // only when it is empty
}

// Before the commit: every file back to what it was. false: something is in the way (the journal stays, so that it
// is tried again later).
bool RollBack(const std::wstring& dir, const Journal& j) {
    bool ok = true;
    for (auto it = j.ops.rbegin(); it != j.ops.rend(); ++it) {
        const std::wstring at = j.root + L"\\" + it->rel, old = at + kOld;
        Delete(at + kNew);
        if (Exists(old)) {
            if (!it->want.empty() && Exists(at) && Hash(at) == it->want) Delete(at);
            if (!MoveFileExW(old.c_str(), at.c_str(), MOVEFILE_WRITE_THROUGH)) {
                Log("cannot put back " + util::N(at) + ": " + ErrText(GetLastError()));
                ok = false;
            }
        } else if (it->have.empty() && Exists(at) && Hash(at) == it->want) {
            Delete(at);
            ok = ok && !Exists(at);
        }
    }
    if (ok) {
        Delete(dir + L"\\manifest.next");
        Delete(dir + L"\\journal.txt");
    }
    return ok;
}

// What an earlier TwoFly could not finish (killed, power cut). The caller holds the lock.
bool Recover(const std::string& id, const std::wstring& root) {
    const std::wstring dir = RecordDir(id, root);
    Journal j;
    if (Exists(dir + L"\\journal.done")) {
        if (LoadJournal(id, dir + L"\\journal.done", &j)) Finish(dir, j);
        return !Exists(dir + L"\\journal.done");
    }
    if (!Exists(dir + L"\\journal.txt")) return true;
    if (!LoadJournal(id, dir + L"\\journal.txt", &j)) {  // cut off while it was written: nothing was changed yet
        Delete(dir + L"\\journal.txt");
        return true;
    }
    Log("an earlier change of " + util::N(root) + " was cut off: putting the old files back");
    return RollBack(dir, j);
}

// Carries out the changes. next: the record afterwards (nullptr = the mod is gone).
bool Apply(const std::wstring& dir, const std::wstring& root, const std::vector<Op>& ops, const Manifest* next,
           bool keepBackup, const Progress& progress, std::string* why) {
    Journal j;
    j.root = root;
    j.ops = ops;
    j.remove = !next;
    j.keepBackup = keepBackup;
    std::string text = "folder\t" + util::N(root) + "\n" + (j.remove ? "remove\n" : "") + (keepBackup ? "keep-backup\n" : "");
    for (const auto& o : ops) text += "op\t" + util::N(o.rel) + "\t" + Dash(o.have) + "\t" + Dash(o.want) + "\n";
    for (const auto& o : ops)  // never over something that is not ours
        for (const wchar_t* s : {kNew, kOld})
            if (Exists(root + L"\\" + o.rel + s)) return *why = util::N(o.rel + s) + " is in the way in the game folder", false;
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (!WriteAll(dir + L"\\journal.txt", text + "end\n") || (next && !WriteAll(dir + L"\\manifest.next", Serialize(*next)))) {
        Delete(dir + L"\\journal.txt");
        return *why = "TwoFly cannot write in " + util::N(dir), false;
    }
    auto run = [&]() -> bool {
        int n = 0;
        for (const auto& o : ops) {
            if (o.want.empty()) continue;
            if (!Step("write:" + std::to_string(++n), why)) return false;
            const std::wstring to = root + L"\\" + o.rel + kNew;
            if (!CopyFileW(o.source.c_str(), to.c_str(), TRUE))
                return *why = "cannot write " + util::N(o.rel) + ": " + ErrText(GetLastError()), false;
            if (Hash(to) != o.want) return *why = util::N(o.rel) + " was not written correctly (a virus scanner?)", false;
        }
        n = 0;
        for (const auto& o : ops) {
            const std::wstring at = root + L"\\" + o.rel;
            if (Hash(at) != o.have || (o.have.empty() && Exists(at)))
                return *why = util::N(o.rel) + " cannot be read, or was changed while TwoFly was working", false;
            if (!o.have.empty() && !MoveFileExW(at.c_str(), (at + kOld).c_str(), 0))
                return *why = "cannot replace " + util::N(o.rel) + ": " + ErrText(GetLastError()), false;
            if (!Step("swap:" + std::to_string(++n), why)) return false;
            if (!o.want.empty() && !MoveFileExW((at + kNew).c_str(), at.c_str(), MOVEFILE_WRITE_THROUGH))
                return *why = "cannot put " + util::N(o.rel) + " in place: " + ErrText(GetLastError()), false;
            progress(80 + 15 * n / (int)ops.size());
        }
        if (!Step("verify", why)) return false;
        for (const auto& o : ops)
            if (Hash(root + L"\\" + o.rel) != o.want || (o.want.empty() && Exists(root + L"\\" + o.rel)))
                return *why = util::N(o.rel) + " is not what it should be afterwards (a virus scanner?)", false;
        if (!Step("commit", why)) return false;
        if (!MoveFileExW((dir + L"\\journal.txt").c_str(), (dir + L"\\journal.done").c_str(), MOVEFILE_WRITE_THROUGH))
            return *why = "TwoFly cannot write in " + util::N(dir), false;
        return true;
    };
    if (!run()) {
        Log(*why + ": putting the old files back");
        if (!RollBack(dir, j))
            *why += ". Not every file could be put back. Close other programs: TwoFly tries again by itself (copies of your "
                    "files are in " + util::N(dir) + "\\backup)";
        return false;
    }
    std::string ignored;
    Step("cleanup", &ignored);
    Finish(dir, j);
    return true;
}

// ---------------------------------------------------------------- checks shared by install, update and remove

const char kUnreadable[] = " cannot be read: another program uses it";

// "" when the files may be changed now.
std::string Obstacle(const Signature& s, const std::wstring& root) {
    if (RunningIn(root, RunningImages())) return "the game is running. Close it first";
    std::vector<std::wstring> files = ModFiles(s.id);
    for (const auto& k : s.original) files.push_back(k.file);
    for (const auto& f : files) {
        if (CloudOnly(root + L"\\" + f))
            return util::N(f) + " is only online in OneDrive. Right-click the game folder, choose \"Always keep on this "
                                "device\" and try again when it is there";
        if (IsFolder(root + L"\\" + f)) return util::N(f) + " is a folder, not a file";
    }
    if (!Writable(root))
        return "Windows does not let TwoFly write in " + util::N(root) + ". Copy your game folder to a place of your own, "
               "for example into the Games folder next to TwoFly, and try it there. TwoFly does not ask for administrator "
               "rights";
    return {};
}

// "" when the original files are the ones the mod is made for. cached: for the card; else everything is hashed again.
std::string NotOriginal(const Signature& s, const std::wstring& root, bool cached, bool modded) {
    for (const auto& k : s.original) {
        if (modded && Same(k.file, s.dll)) continue;  // the mod's by now
        const std::wstring p = root + L"\\" + k.file;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa)) return util::N(k.file) + " is missing";
        const bool size = !fa.nFileSizeHigh && fa.nFileSizeLow == k.size;
        const std::string hex = !size ? std::string() : cached ? CachedHash(p) : Hash(p);
        if (size && hex.empty()) return util::N(k.file) + kUnreadable;
        if (hex != k.sha) return util::N(k.file) + " is another version than the mod is made for";
    }
    return {};
}

// Copies the old files into the record folder; every entry's source then points there. lenient (UPDATE): a backup
// that was lost earlier does not stop it.
bool SaveBackups(const std::wstring& dir, const std::wstring& root, Manifest* m, bool lenient, std::string* why) {
    SHCreateDirectoryExW(nullptr, (dir + L"\\backup").c_str(), nullptr);
    int n = 0;
    for (auto& e : m->files) {
        if (e.before.empty()) continue;
        if (!Step("backup:" + std::to_string(++n), why)) return false;
        const std::wstring to = BackupPath(dir, e.rel, e.before);
        // The file itself is better than a copy from an earlier time: that one may have another date or attributes.
        const bool here = !e.source.empty() && !Same(e.source, to) && Hash(e.source) == e.before;
        if (here || Hash(to) != e.before) {
            Delete(to);
            for (const std::wstring& from : {e.source, root + L"\\SDL_remedy.dll"})
                if (!Exists(to) && Hash(from) == e.before) CopyFileW(from.c_str(), to.c_str(), TRUE);
            if (Hash(to) != e.before) {
                if (!lenient) return *why = "cannot make a backup of " + util::N(e.rel), false;
                Log("no backup any more of " + util::N(e.rel));
            }
        }
        e.source = to;
    }
    return true;
}

// dgVoodoo.conf as the mod's install.ps1 writes it: dgVoodoo's own defaults with what GTA2 needs.
std::string DgvConf(const std::string& def) {
    static const std::map<std::string, std::map<std::string, std::string>> set = {
        {"General", {{"ScalingMode", "stretched_ar"}, {"KeepWindowAspectRatio", "true"}, {"CaptureMouse", "true"}}},
        {"DirectX",
         {{"dgVoodooWatermark", "false"}, {"VideoCard", "internal3D"}, {"VRAM", "256"},
          {"DisableAltEnterToToggleScreenMode", "false"}, {"AppControlledScreenMode", "true"}}},
        {"DirectXExt",
         {{"ExtraEnumeratedResolutions",
           "max, 1280x720, 1366x768, 1600x900, 1920x1080, 2560x1080, 2560x1440, 3440x1440, 3840x2160"}}}};
    std::string out, section;
    for (size_t p = 0; p < def.size();) {
        size_t e = def.find('\n', p);
        if (e == std::string::npos) e = def.size();
        std::string l = def.substr(p, e - p);
        p = e + 1;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        size_t k = 0;
        while (k < l.size() && (isalnum((unsigned char)l[k]) || l[k] == '_')) ++k;
        size_t eq = l.find_first_not_of(" \t", k);
        auto sec = set.find(section);
        if (!l.empty() && l[0] == '[' && l.find(']') != std::string::npos) {
            section = l.substr(1, l.rfind(']') - 1);
        } else if (k && eq != std::string::npos && l[eq] == '=' && sec != set.end()) {
            auto v = sec->second.find(l.substr(0, k));
            if (v != sec->second.end()) {
                std::string key = v->first;
                key.resize(std::max<size_t>(key.size(), 36), ' ');
                l = key + "= " + v->second;
            }
        }
        out += l + "\r\n";
    }
    return out;
}

// My Games\TwoFly\mod-staging\<game>-<folder id>: everything is downloaded and checked here first.
struct Stage {
    std::wstring dir;
    explicit Stage(const std::wstring& record) : dir(util::DataDir() + L"\\mod-staging\\" + NameOf(record)) {
        DeleteTree(dir);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
    ~Stage() {
        DeleteTree(dir);
        RemoveDirectoryW(DirOf(dir).c_str());
    }
    // Writes a file and reads it back: its hash, "" = failed.
    std::string Put(const std::wstring& name, const std::string& data) const {
        const std::wstring p = dir + L"\\" + name;
        return WriteAll(p, data) ? Hash(p) : std::string();
    }
};
using Staged = std::map<std::wstring, std::string>;  // file name in the staging folder -> hash

// Downloads a zip into the staging folder; its SHA-256 there must be the given one.
bool Fetch(const std::string& url, const std::string& sha, unsigned long long size, size_t max, int from, int to,
           const Stage& stage, const Progress& progress, std::string* zip, std::string* why) {
    auto tick = [&](uint64_t done, uint64_t total) {
        if (!total) total = size;
        if (total) progress(from + (int)((to - from) * std::min<uint64_t>(done, total) / total));
    };
    const std::string name = url.substr(url.find_last_of('/') + 1);
    Log("download " + url);
    if (!Step("download", why)) return false;
    if (!gameupdate::Download(url, zip, max, tick)) return *why = "the download of " + name + " failed", false;
    const std::string hex = stage.Put(util::W(name), *zip);
    if (hex.empty()) return *why = "TwoFly cannot write in " + util::N(stage.dir), false;
    if (hex != sha) {
        Log(name + ": SHA-256 is " + hex + ", expected " + sha);
        return *why = name + " is not the file that its makers published (the SHA-256 differs). Nothing was changed", false;
    }
    Log(name + ": SHA-256 is right");
    return true;
}

bool Win32Dll(const std::string& d) {
    auto u32 = [&](size_t o) {
        return (uint32_t)(uint8_t)d[o] | (uint32_t)(uint8_t)d[o + 1] << 8 | (uint32_t)(uint8_t)d[o + 2] << 16 |
               (uint32_t)(uint8_t)d[o + 3] << 24;
    };
    if (d.size() < 4096 || d[0] != 'M' || d[1] != 'Z') return false;
    const uint32_t pe = u32(0x3C);
    return pe < d.size() - 32 && u32(pe) == 0x00004550 && (u32(pe + 4) & 0xFFFF) == 0x14C && (u32(pe + 22) & 0x2000);
}

// The mod's DLLs from its release zip.
bool StageMod(const Signature& s, const gameupdate::Release& rel, int to, const Stage& stage, const Progress& progress,
              Staged* staged, std::string* why) {
    if (rel.sha.empty()) return *why = "GitHub gave no SHA-256 for " + rel.file + ", so TwoFly cannot check it", false;
    std::string zip;
    if (!Fetch(rel.url, rel.sha, rel.size, 32u << 20, 0, to, stage, progress, &zip, why)) return false;
    // Only the two DLLs are used. Texts and scripts are skipped, anything else does not belong in this zip.
    const std::string dll = util::N(s.dll);
    std::set<std::string> seen;
    auto accept = [&](const std::string& n) {
        if (n.empty() || n.size() > 60 || n.find_first_of("/\\:*?\"<>|") != std::string::npos || n[0] == '.' ||
            n.find("..") != std::string::npos || !seen.insert(n).second)
            return -1;
        if (n == dll || n == "steam_api.dll") return 1;
        if (n == "LICENSE") return 0;
        const std::string ext = n.find('.') == std::string::npos ? "" : n.substr(n.find_last_of('.'));
        return ext == ".txt" || ext == ".md" || ext == ".ps1" || ext == ".cmd" ? 0 : -1;
    };
    std::vector<gameupdate::ZipFile> files;
    if (!Step("unpack", why)) return false;
    if (!gameupdate::Unzip(zip, accept, &files))
        return *why = rel.file + " is damaged, or holds a file that does not belong there. Nothing was changed", false;
    for (const auto& f : files) {
        if (f.name == dll ? !gameupdate::ModDll(f.data, s.marker, rel.version) : !Win32Dll(f.data))
            return *why = f.name + " in " + rel.file + " is not a DLL of version " + rel.version, false;
        const std::string hex = stage.Put(util::W(f.name), f.data);
        if (hex.empty()) return *why = "TwoFly cannot write in " + util::N(stage.dir), false;
        (*staged)[util::W(f.name)] = hex;
    }
    if (!staged->count(s.dll)) return *why = rel.file + " has no " + dll, false;
    return true;
}

bool StageDgVoodoo(const Stage& stage, const Progress& progress, Staged* staged, std::string* why) {
    std::string zip;
    if (!Fetch(kDgvUrl, kDgvSha, kDgvSize, 64u << 20, 15, 75, stage, progress, &zip, why)) return false;
    std::vector<gameupdate::ZipFile> files;
    auto accept = [](const std::string& n) {
        return n == "MS/x86/DDraw.dll" || n == "MS/x86/D3DImm.dll" || n == "dgVoodoo.conf" ? 1 : 0;
    };
    if (!gameupdate::Unzip(zip, accept, &files) || files.size() != 3)
        return *why = "the dgVoodoo2 zip cannot be unpacked", false;
    for (const auto& f : files) {
        const std::wstring name = util::W(f.name.substr(f.name.find_last_of('/') + 1));
        const std::string hex = stage.Put(name, name == L"dgVoodoo.conf" ? DgvConf(f.data) : f.data);
        if (hex.empty()) return *why = "TwoFly cannot write in " + util::N(stage.dir), false;
        (*staged)[name] = hex;
    }
    return true;
}

// Deletes what the mod's own updater left behind (DLLs it replaced).
void SweepUpdaterFiles(const std::wstring& root) {
    for (const wchar_t* pat : {L"*.dronline-old", L"*.dronline-new", L"*.gta2online-old", L"*.gta2online-new"}) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((root + L"\\" + pat).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) Delete(root + L"\\" + fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

// What REMOVE MOD would do with the folder as it is now.
struct Removal {
    Manifest m;
    std::vector<Op> ops;             // certain: the mod's own files
    std::vector<Op> changed;         // files that someone else changed since
    std::vector<std::wstring> lost;  // the old file cannot be found any more
};

Removal PlanRemoval(const Signature& s, const std::wstring& root) {
    Removal r;
    r.m = RecordOf(s, root);
    for (const auto& e : r.m.files) {
        const std::wstring at = root + L"\\" + e.rel;
        Op o;
        o.rel = e.rel;
        o.have = Hash(at);
        o.want = e.before;
        if (o.have == e.before) continue;
        if (!e.before.empty()) {
            o.source = e.source;
            const std::wstring remedy = root + L"\\SDL_remedy.dll";  // the same file, kept by the mod itself
            if (Hash(o.source) != e.before && Same(e.rel, L"SDL.dll")) o.source = remedy;
            if (Hash(o.source) != e.before) {
                r.lost.push_back(e.rel);
                continue;
            }
        }
        // The mod updates its own DLL by itself: one with its marker is the mod's, whatever the version.
        const bool ours = o.have.empty() || o.have == e.after ||
                          (Same(e.rel, s.dll) && !gameupdate::MarkerVersion(util::ReadFile(at), s.marker).empty());
        (ours ? r.ops : r.changed).push_back(o);
    }
    for (const auto& l : Leftovers(s.id)) {
        const std::wstring at = root + L"\\" + l;
        if (!Exists(at) || IsFolder(at) || r.m.had.count(Low(l)) || !ModText(at)) continue;
        Op o;
        o.rel = l;
        o.have = Hash(at);
        if (!o.have.empty()) r.ops.push_back(o);
    }
    return r;
}

std::wstring Mb(unsigned long long b) {
    wchar_t buf[32];
    if (b >= 1048576) swprintf(buf, 32, L"%.1f MB", b / 1048576.0);
    else swprintf(buf, 32, L"%llu KB", (b + 1023) / 1024);
    return buf;
}

// The old games read their folder name in the PC's own code page: does this one survive that?
bool OddPath(const std::wstring& root) {
    wchar_t cp[8] = L"";
    GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE, cp, 8);
    int page = _wtoi(cp);
    if (page <= 0 || page == CP_UTF8) page = 1252;
    BOOL lost = FALSE;
    int n = WideCharToMultiByte(page, WC_NO_BEST_FIT_CHARS, root.c_str(), -1, nullptr, 0, nullptr, &lost);
    return !n || lost;
}

bool InstallOrUpdate(const Game& g, const gameupdate::Release& rel, bool update, const Progress& progress, std::string* msg) {
    const Signature& s = *Sig(g);
    const std::string id = s.id;
    const bool gta2 = id == "gta2";
    const std::wstring& root = g.root;
    const std::wstring dir = RecordDir(id, root);
    std::string why;
    auto fail = [&](const std::string& w) { return *msg = w, false; };
    Lock lock(dir, 2000);
    if (!lock.held) return fail("another TwoFly is working on this folder");
    why = Obstacle(s, root);
    if (!why.empty()) return fail(why);
    if (!Recover(id, root)) return fail("an earlier change could not be undone yet. Close programs that use the game folder");
    const bool modded = !ModVersionIn(s, root).empty();
    if (modded != update) return fail(update ? "the mod is not in this folder any more" : "the mod is already in this folder");
    why = NotOriginal(s, root, false, modded);
    if (!why.empty()) return fail(why);
    if (!EnoughSpace(root, 32u << 20, &why) || !EnoughSpace(util::DataDir(), 64u << 20, &why)) return fail(why);

    Stage stage(dir);
    Staged staged;
    const bool dgv = gta2 && !update;
    if (!StageMod(s, rel, dgv ? 15 : 75, stage, progress, &staged, &why)) return fail(why);
    if (dgv && !StageDgVoodoo(stage, progress, &staged, &why)) return fail(why);
    progress(78);

    // The record: what was there before the mod. An older record of this folder still counts for a file that is as
    // that record left it (an update, or a mod that was half removed by something else).
    Manifest old;
    if (update) old = RecordOf(s, root);
    else if (!Load(id, dir, &old)) old = Manifest();
    Manifest next;
    next.game = id;
    next.version = rel.version;
    next.folder = root;
    next.dirs = old.dirs;
    next.had = old.had;
    if (update) next.files = old.files;
    if (!update && !old.recorded)
        for (const auto& l : Leftovers(id))
            if (Exists(root + L"\\" + l)) next.had.insert(Low(l));

    std::vector<Op> ops;
    auto put = [&](const std::wstring& name, const std::wstring& source, const std::string& want) {
        const std::wstring at = root + L"\\" + name;
        Op o;
        o.rel = name;
        o.have = Hash(at);
        o.want = want;
        o.source = source;
        Entry e;
        e.rel = name;
        e.before = o.have;
        e.after = want;
        if (!o.have.empty()) e.source = at;
        if (const Entry* was = old.Find(name)) {
            if (o.have == was->after || (modded && Same(name, s.dll))) e.before = was->before, e.source = was->source;
            else if (update && !o.have.empty()) return;  // changed by someone else since: stays theirs
        }
        if (Entry* n = next.Find(name)) *n = e;
        else if (e.before != e.after) next.files.push_back(e);
        if (o.have != want) ops.push_back(o);
    };
    auto fromStage = [&](const std::wstring& name) {
        if (staged.count(name)) put(name, stage.dir + L"\\" + name, staged[name]);
    };
    bool madeDir = false;
    if (!update && !gta2) {  // Remedy's SDL.dll lives on as SDL_remedy.dll, which the mod loads
        const std::wstring copy = stage.dir + L"\\SDL_remedy.dll";
        const std::string hex = Hash(root + L"\\SDL.dll");
        if (hex.empty() || !CopyFileW((root + L"\\SDL.dll").c_str(), copy.c_str(), TRUE) || Hash(copy) != hex)
            return fail("cannot copy SDL.dll");
        put(L"SDL_remedy.dll", copy, hex);
    }
    if (!update && gta2) {
        fromStage(L"DDraw.dll");
        fromStage(L"D3DImm.dll");
        const std::wstring conf = root + L"\\dgVoodoo.conf", a1 = root + L"\\" + kAttr1;
        const Entry* was = old.Find(L"dgVoodoo.conf");
        if (!Exists(conf) || (was && Hash(conf) == was->after)) {
            fromStage(L"dgVoodoo.conf");
        } else {  // the player's own settings stay (as with the mod's installer); a copy is kept all the same
            const std::string hex = Hash(conf);
            const std::wstring to = BackupPath(dir, L"dgVoodoo.conf", hex);
            SHCreateDirectoryExW(nullptr, DirOf(to).c_str(), nullptr);
            if (hex.empty() || (Hash(to) != hex && !CopyFileW(conf.c_str(), to.c_str(), FALSE)))
                return fail("cannot make a backup of dgVoodoo.conf");
        }
        if (CloudOnly(a1)) return fail(util::N(kAttr1) + " is only online in OneDrive");
        if (!Exists(root + L"\\" + kAttr3) && Exists(a1)) put(kAttr3, a1, Hash(a1));
        if (!Exists(root + L"\\player")) madeDir = true, next.dirs = {L"player"};
    }
    fromStage(L"steam_api.dll");
    fromStage(s.dll);  // last: with this one the folder counts as modded
    if (!SaveBackups(dir, root, &next, update, &why)) return fail(why);
    if (RunningIn(root, RunningImages())) return fail("the game is running. Close it first");
    if (!Apply(dir, root, ops, &next, false, progress, &why)) return fail(why);
    if (madeDir) CreateDirectoryW((root + L"\\player").c_str(), nullptr);
    Log(util::N(root) + ": " + id + " mod " + rel.version + (update ? " updated, " : " installed, ") +
        std::to_string(ops.size()) + " file(s) changed, record in " + util::N(dir));
    return true;
}

}  // namespace

// ---------------------------------------------------------------- public

bool Supported(const std::string& id) {
    const Signature* s = Sig(id);
    return s && s->dll;
}

std::wstring ModName(const std::string& id) { return id == "deathrally" ? L"Death Rally Online" : L"GTA2 Online"; }

void Recognize(std::vector<Game>* found, const std::vector<std::wstring>& busy, const std::vector<std::wstring>& tops) {
    struct Folder {
        const Signature* s;
        std::wstring root;
        int at;  // index in found, -1: its exe is still being copied
    };
    std::vector<Folder> folders;
    std::vector<bool> drop(found->size());
    auto rootOf = [](const Signature& s, const std::wstring& exe) {
        return s.id == std::string("swat4") ? DirOf(DirOf(DirOf(exe))) : DirOf(exe);  // <root>\Content\System\Swat4.exe
    };
    for (size_t i = 0; i < found->size(); ++i) {
        Game& g = (*found)[i];
        for (const auto& s : Signatures()) {
            if (!Same(g.file, s.exe)) continue;
            if (g.size >= (32u << 20)) break;  // a one-file build: the exes of the old games are a few MB at most
            const std::wstring root = rootOf(s, g.exe);
            if (s.id == std::string("swat4") && !Same(g.exe, root + L"\\Content\\System\\Swat4.exe")) break;
            size_t there = 0;
            for (const wchar_t* n : s.need) there += Exists(root + L"\\" + n);
            // Our one-file builds can have the same name (GTA2.exe, generals.exe, FlatOut2.exe): those need more proof.
            // Inspect looks inside and has the last word.
            const bool sure = (s.size && g.size == s.size) || (!s.need.empty() && there == s.need.size());
            if (!s.ownName && !sure && (g.cloudOnly || !there)) break;
            g.profile = games::ById(s.id);
            g.name = s.name;
            g.plain = Plain::Checking;
            g.root = root;
            folders.push_back({&s, root, (int)i});
            break;
        }
    }
    for (const auto& b : busy)
        for (const auto& s : Signatures())
            if (Same(NameOf(b), s.exe)) folders.push_back({&s, rootOf(s, b), -1});
    // A helper without the game itself ("gta2 manager.exe" alone): the folder lacks its exe.
    for (auto& g : *found) {
        const Signature* s = g.plain == Plain::No ? Sig(g) : nullptr;
        if (!s) continue;
        bool helper = false, has = false;
        for (const wchar_t* h : s->helper) helper = helper || Same(g.file, h);
        for (const auto& f : folders) has = has || (f.s == s && Same(f.root, DirOf(g.exe)));
        if (!helper || has) continue;
        g.name = s->name;
        g.plain = Plain::Checking;
        g.root = DirOf(g.exe);
    }
    for (const auto& f : folders) {
        const bool top = std::any_of(tops.begin(), tops.end(), [&](const std::wstring& t) { return Same(t, f.root); });
        for (size_t i = 0; i < found->size(); ++i) {
            const Game& g = (*found)[i];
            if ((int)i == f.at || g.plain != Plain::No || !Under(g.exe, f.root)) continue;
            for (const wchar_t* h : f.s->helper)
                if (Same(g.file, h)) drop[i] = true;
            if (!g.profile && !top) drop[i] = true;  // an uninstaller, an editor, ...
        }
        if (f.at < 0) continue;
        for (size_t i = 0; i < found->size(); ++i) {  // our build next to the original (FIFA98.exe): that is the card
            const Game& g = (*found)[i];
            if (!drop[i] && g.plain == Plain::No && g.profile && g.profile->id == std::string(f.s->id) &&
                Same(DirOf(g.exe), f.root))
                drop[f.at] = true;
        }
    }
    std::vector<std::wstring> images;
    bool asked = false;
    for (auto& g : *found) {
        if (g.plain == Plain::No) continue;
        if (!asked) images = RunningImages(), asked = true;
        g.running = RunningIn(g.root, images);
        // The stamp changes when a file that matters does, so that the card is looked at again.
        const Signature& s = *Sig(g);
        std::vector<std::wstring> watch(s.need.begin(), s.need.end());
        for (const auto& k : s.original) watch.push_back(k.file);
        if (s.dll)
            for (const auto& f : ModFiles(s.id)) watch.push_back(f);
        unsigned long long h = 1469598103934665603ull;
        auto mix = [&h](unsigned long long v) {
            for (int k = 0; k < 8; ++k) h = (h ^ ((v >> (8 * k)) & 0xFF)) * 1099511628211ull;
        };
        for (const auto& w : watch) {
            WIN32_FILE_ATTRIBUTE_DATA fa{};
            if (!GetFileAttributesExW((g.root + L"\\" + w).c_str(), GetFileExInfoStandard, &fa)) {
                mix(1);
                continue;
            }
            mix(2 + (unsigned long long)(fa.dwFileAttributes & kNotHere));
            if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;  // its date changes all the time
            mix(((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow);
            mix(((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime);
        }
        g.stamp = h;
    }
    std::vector<Game> keep;
    for (size_t i = 0; i < found->size(); ++i)
        if (!drop[i]) keep.push_back(std::move((*found)[i]));
    *found = std::move(keep);
}

void Inspect(Game* g) {
    const Signature* s = Sig(*g);
    if (!s) return;
    const std::string id = s->id;
    g->note.clear();
    g->localVersion.clear();
    g->updateBlock.clear();
    auto at = [&](const std::wstring& f) { return g->root + L"\\" + f; };
    auto set = [&](Plain p, const std::string& note) { g->plain = p, g->note = note; };
    g->running = RunningIn(g->root, RunningImages());
    const std::wstring exe = at(id == "swat4" ? std::wstring(L"Content\\System\\") + s->exe : s->exe);
    if (!Exists(exe)) return set(Plain::Missing, util::N(s->exe));
    if (CloudOnly(exe)) return set(Plain::Online, util::N(s->exe));
    if (gameupdate::OneFileBuild(id, exe)) {  // one of ours after all
        g->plain = Plain::No;
        g->name = g->profile->name;
        return;
    }
    if (s->dll && !g->running) {
        const std::wstring dir = RecordDir(id, g->root);
        Lock lock(dir, 0);
        if (lock.held) {
            Recover(id, g->root);
            DeleteTree(util::DataDir() + L"\\mod-staging\\" + NameOf(dir));  // of a TwoFly that was killed
        }
    }
    std::string missing;
    for (const wchar_t* n : s->need)
        if (!Exists(at(n))) missing += (missing.empty() ? "" : ", ") + util::N(n);
    if (!missing.empty()) return set(Plain::Missing, missing);
    if (!s->dll) return set(Plain::NotYet, "");
    for (const auto& f : ModFiles(id))
        if (CloudOnly(at(f))) return set(Plain::Online, util::N(f));
    for (const auto& k : s->original)
        if (CloudOnly(at(k.file))) return set(Plain::Online, util::N(k.file));
    const std::string version = Exists(at(s->dll)) ? ModVersionIn(*s, g->root) : std::string();
    if (!version.empty()) {
        if (id == "deathrally" && !Exists(at(L"SDL_remedy.dll"))) return set(Plain::Missing, "SDL_remedy.dll");
        g->localVersion = version;
        if (!NotOriginal(*s, g->root, true, true).empty()) g->updateBlock = "this version of the game is not supported";
        return set(Plain::Modded, "");
    }
    const std::string why = NotOriginal(*s, g->root, true, false);
    set(why.empty() ? Plain::Original : Plain::Unsupported, why);
}

Plan PrepareInstall(const Game& g) {
    Plan p;
    const Signature* s = Sig(g);
    if (!s || !s->dll) return p.error = "TwoFly cannot put this mod in a plain game folder yet", p;
    p.error = Obstacle(*s, g.root);
    if (p.error.empty()) p.error = NotOriginal(*s, g.root, true, false);
    if (!p.error.empty()) return p;
    gameupdate::Release rel;
    if (!gameupdate::NewestRelease(g.profile->repo, &rel, &p.error)) return p;
    if (rel.sha.empty()) return p.error = "GitHub gave no SHA-256 for " + rel.file + ", so TwoFly cannot check it", p;
    p.version = rel.version;
    p.url = rel.url;
    p.sha = rel.sha;
    p.size = rel.size;

    const std::wstring name = ModName(s->id);
    const bool gta2 = s->id == std::string("gta2");
    auto there = [&](const wchar_t* f) { return Exists(g.root + L"\\" + f); };
    p.title = L"Install mod: " + name + L" " + util::W(rel.version);
    p.yes = L"INSTALL MOD";
    std::wstring& t = p.text;
    t = L"TwoFly puts " + name + L" " + util::W(rel.version) + L" in your own game folder:\r\n" + g.root + L"\r\n\r\n";
    t += L"TwoFly downloads mod files only. No game files are downloaded.\r\n\r\n";
    t += L"DOWNLOADS\r\n-  The mod, " + Mb(rel.size) + L", from its makers:\r\n   " + util::W(rel.url) + L"\r\n";
    if (gta2)
        t += L"-  dgVoodoo2 2.87.6 by Dege, " + Mb(kDgvSize) +
             L", from its maker. GTA2 needs it on today's Windows:\r\n   " + util::W(kDgvUrl) + L"\r\n";
    t += L"TwoFly checks the SHA-256 of each download before it changes anything, and runs no downloaded script.\r\n\r\n";
    t += L"FILES ADDED\r\n";
    std::wstring replaced;
    auto file = [&](const wchar_t* f, const wchar_t* what) {
        if (there(f)) replaced += std::wstring(L"-  ") + f + L": yours is backed up, then replaced (" + what + L")\r\n";
        else t += std::wstring(L"-  ") + f + L": " + what + L"\r\n";
    };
    if (gta2) {
        file(L"dplayx.dll", L"the mod");
        file(L"steam_api.dll", L"Valve's Steam library, comes with the mod");
        file(L"DDraw.dll", L"dgVoodoo2");
        file(L"D3DImm.dll", L"dgVoodoo2");
        if (there(L"dgVoodoo.conf")) replaced += L"-  dgVoodoo.conf: yours stays as it is; a copy is kept\r\n";
        else t += L"-  dgVoodoo.conf: settings of dgVoodoo2 for GTA2\r\n";
        if (!there(kAttr3) && there(kAttr1)) t += L"-  data\\attract\\attr3.rep: a copy of your own attr1.rep (GTA2 lacks this one)\r\n";
        if (!there(L"player")) t += L"-  player: an empty folder for saved games\r\n";
    } else {
        t += L"-  SDL.dll: the mod\r\n";
        file(L"steam_api.dll", L"Valve's Steam library, comes with the mod");
        replaced += L"-  SDL.dll (Remedy's): backed up, and renamed to SDL_remedy.dll, which the mod uses\r\n";
        if (there(L"SDL_remedy.dll")) replaced += L"-  SDL_remedy.dll: yours is backed up, then replaced\r\n";
    }
    t += L"\r\nFILES RENAMED OR REPLACED\r\n" + (replaced.empty() ? std::wstring(L"-  none\r\n") : replaced);
    t += L"Backups are kept in " + RecordDir(s->id, g.root) + L"\r\n\r\n";
    t += L"UNDO\r\nREMOVE MOD on the card of this game puts your files back as they were. Saved games and settings are "
         L"never touched.\r\n\r\n";
    t += L"FILES FROM OTHERS\r\n-  steam_api.dll is Valve Corporation's, under the Steamworks SDK Access Agreement.\r\n";
    if (gta2) t += L"-  dgVoodoo2 is Dege's; its terms are on https://github.com/dege-diosg/dgVoodoo2\r\n";
    t += L"-  The mod has the MIT licence: https://github.com/patatties/" + util::W(g.profile->repo) + L"\r\n";
    t += gta2 ? L"-  GTA2 is Rockstar's. Neither TwoFly nor the mod contains its files.\r\n"
              : L"-  Death Rally is Remedy's. Neither TwoFly nor the mod contains its files.\r\n";
    t += L"\r\nFrom then on the mod also looks for its own updates when the game starts.\r\n";
    if (OddPath(g.root))
        t += L"\r\nNOTE: the name of this folder has characters that this old game may not be able to read. If it does not "
             L"start, give the folder a plain name.\r\n";
    return p;
}

Plan PrepareRemove(const Game& g) {
    Plan p;
    p.remove = true;
    const Signature* s = Sig(g);
    if (!s || !s->dll) return p.error = "there is no mod here that TwoFly can remove", p;
    p.error = Obstacle(*s, g.root);
    if (!p.error.empty()) return p;
    const Removal r = PlanRemoval(*s, g.root);
    p.version = g.localVersion;
    p.title = L"Remove mod: " + ModName(s->id) + L" " + util::W(g.localVersion);
    p.yes = L"REMOVE MOD";
    std::wstring& t = p.text;
    t = L"TwoFly takes " + ModName(s->id) + L" out of your game folder:\r\n" + g.root + L"\r\n\r\n";
    if (!r.m.recorded)
        t += L"TwoFly has no record of this one: the mod's own installer put it here. TwoFly removes what it knows to be "
             L"the mod's, and puts back the old files that installer kept.\r\n\r\n";
    std::wstring back, gone, odd;
    for (const auto& o : r.ops) (o.want.empty() ? gone : back) += L"-  " + o.rel + L"\r\n";
    for (const auto& o : r.changed)
        odd += L"-  " + o.rel + (o.want.empty() ? L" (you had none before the mod)\r\n" : L" (there is a backup of your own)\r\n");
    if (!back.empty()) t += L"PUT BACK AS IT WAS\r\n" + back + L"\r\n";
    if (!gone.empty()) t += L"DELETED (the mod added these)\r\n" + gone + L"\r\n";
    if (!odd.empty()) {
        t += L"CHANGED BY SOMEONE ELSE SINCE\r\n" + odd + L"These stay as they are, unless you tick the box below.\r\n\r\n";
        p.check = L"Also undo the files that were changed since";
    }
    if (!r.lost.empty()) {
        t += L"NO BACKUP ANY MORE\r\n";
        for (const auto& l : r.lost) t += L"-  " + l + L"\r\n";
        t += L"These stay as they are.\r\n\r\n";
    }
    t += L"Saved games and settings are not touched.\r\n";
    for (const auto& l : r.lost)
        if (Same(l, s->dll))
            p.error = "the backup of your own " + util::N(l) + " has gone from My Games\\TwoFly, so TwoFly cannot put it back. "
                      "Let Steam verify the game files, or copy that file from your own game";
    return p;
}

bool Install(const Game& g, const Plan& plan, const Progress& progress, std::string* msg) {
    gameupdate::Release rel;  // exactly what the dialog named
    rel.version = plan.version;
    rel.url = plan.url;
    rel.sha = plan.sha;
    rel.size = plan.size;
    rel.file = plan.url.substr(plan.url.find_last_of('/') + 1);
    Log("installing " + rel.file + " in " + util::N(g.root));
    if (!InstallOrUpdate(g, rel, false, progress, msg)) return Log("not installed: " + *msg), false;
    *msg = util::N(ModName(g.profile->id)) + " " + rel.version + " is installed";
    return true;
}

bool Update(const Game& g, const Progress& progress, std::string* msg) {
    gameupdate::Release rel;
    if (!gameupdate::NewestRelease(g.profile->repo, &rel, msg)) return false;
    const std::string now = ModVersionIn(*Sig(g), g.root);
    if (!now.empty() && games::CompareVersions(rel.version, now) <= 0) return *msg = "already up to date (" + now + ")", true;
    Log("updating " + util::N(g.root) + " from " + now + " to " + rel.version);
    if (!InstallOrUpdate(g, rel, true, progress, msg)) return Log("not updated: " + *msg), false;
    *msg = "updated to " + rel.version;
    return true;
}

void Moved(const std::wstring& from, const std::wstring& to) {
    const std::wstring mods = util::DataDir() + L"\\mods\\";
    std::vector<std::wstring> records;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((mods + L"*-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do records.push_back(fd.cFileName);
    while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& r : records) {
        const std::string id = util::N(r.substr(0, r.find_last_of(L'-')));
        std::wstring root;
        for (const wchar_t* name : {L"\\manifest.txt", L"\\manifest.next", L"\\journal.txt", L"\\journal.done"}) {
            const std::wstring file = mods + r + name;
            std::string text = util::ReadFile(file);
            size_t p = text.compare(0, 7, "folder\t") == 0 ? 0 : text.find("\nfolder\t");
            if (p == std::string::npos) continue;
            p = text.find('\t', p) + 1;
            const size_t e = text.find('\n', p);
            if (e == std::string::npos) continue;
            root = util::W(text.substr(p, e - p));
            if (!Same(root, from) && !Under(root, from)) continue;
            root = to + root.substr(from.size());
            text.replace(p, e - p, util::N(root));
            if (!WriteAll(file + L".tmp", text) || !MoveFileExW((file + L".tmp").c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                Log("the record of " + util::N(root) + " cannot be written");
        }
        const std::wstring want = RecordDir(id, root);
        if (!root.empty() && (Same(root, to) || Under(root, to)) && !Same(mods + r, want) && !Exists(want)) {
            MoveFileExW((mods + r).c_str(), want.c_str(), MOVEFILE_WRITE_THROUGH);
            Log("the record of the mod goes along to " + util::N(root));
        }
    }
}

void Forget(const std::wstring& folder) {
    {
        Hashes& h = Known();
        std::lock_guard<std::mutex> hold(h.lock);
        h.Load();
        const std::string at = " " + util::N(Low(folder)) + "\\";  // after "<size> <date>"
        const size_t before = h.seen.size();
        for (auto it = h.seen.begin(); it != h.seen.end();) it = it->first.find(at) != std::string::npos ? h.seen.erase(it) : std::next(it);
        if (h.seen.size() != before) h.Save();
    }
    const std::wstring mods = util::DataDir() + L"\\mods\\";
    std::vector<std::wstring> records;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((mods + L"*-*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do records.push_back(mods + fd.cFileName);
    while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const auto& r : records) {
        std::wstring root;
        Lines(util::ReadFile(r + L"\\manifest.txt"), [&](const std::vector<std::string>& f) {
            if (f[0] == "folder" && f.size() > 1) root = util::W(f[1]);
        });
        if (!Same(root, folder) && !Under(root, folder)) continue;
        const bool gone = cloud::Recycle(r) == cloud::Binned::Yes;
        Log("the record of the mod in " + util::N(root) + (gone ? " is in the Recycle Bin as well" : " stays: the Recycle Bin does not take it"));
    }
}

bool Remove(const Game& g, bool changedToo, const Progress& progress, std::string* msg) {
    const Signature& s = *Sig(g);
    const std::wstring dir = RecordDir(s.id, g.root);
    auto fail = [&](const std::string& w) { return *msg = w, Log("not removed: " + w), false; };
    Log("removing the mod from " + util::N(g.root));
    Lock lock(dir, 2000);
    if (!lock.held) return fail("another TwoFly is working on this folder");
    std::string why = Obstacle(s, g.root);
    if (!why.empty()) return fail(why);
    if (!Recover(s.id, g.root)) return fail("an earlier change could not be undone yet. Close programs that use the game folder");
    if (ModVersionIn(s, g.root).empty()) return fail("the mod is not in this folder any more");
    progress(20);
    Removal r = PlanRemoval(s, g.root);
    for (const auto& l : r.lost)
        if (Same(l, s.dll)) return fail("the backup of your own " + util::N(l) + " has gone");
    if (changedToo) r.ops.insert(r.ops.end(), r.changed.begin(), r.changed.end());
    const bool some = (!changedToo && !r.changed.empty()) || !r.lost.empty();
    bool own = false;  // a file stays although there is a backup of the player's own
    for (const auto& o : r.changed) own = own || (!changedToo && !o.want.empty());
    if (!Apply(dir, g.root, r.ops, nullptr, some && r.m.recorded, progress, &why)) return fail(why);
    SweepUpdaterFiles(g.root);
    for (const auto& d : r.m.dirs) RemoveDirectoryW((g.root + L"\\" + d).c_str());  // only when it is empty
    *msg = some ? "the mod is removed; files that were changed by someone else stayed as they are"
                : "the mod is removed, your own files are back";
    if (own && r.m.recorded) *msg += " (backups: " + util::N(dir) + "\\backup)";
    Log(util::N(g.root) + ": " + *msg);
    return true;
}

}  // namespace modfolder
