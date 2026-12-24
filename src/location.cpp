#include "location.h"

#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "cloud.h"
#include "download.h"
#include "gameupdate.h"
#include "mac.h"
#include "modfolder.h"
#include "net.h"
#include "util.h"

namespace location {

namespace {

constexpr wchar_t kTemp[] = L".twofly-move.tmp";  // games::TemporaryName
constexpr char kHeader[] = "twofly-move 1";
constexpr uint64_t kSpare = 100ull << 20;  // free space that stays free
constexpr DWORD kNotHere = FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE;
constexpr DWORD kKeepAttr = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE;

void Log(const std::string& s) { util::Log("move: " + s); }

std::wstring Env(const wchar_t* name) {
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n && n < 1024 ? std::wstring(buf, n) : std::wstring();
}
bool Testing() { return Env(L"TWOFLY_TESTMODE") == L"1"; }
std::wstring TestEnv(const wchar_t* name) { return Testing() ? Env(name) : std::wstring(); }

// Background tests: TWOFLY_TEST_FAILAT=<step> fails there, "!<step>" ends TwoFly there as if it was killed. Steps:
// move-renamed (a folder has its new place, nothing else knows it yet), move-copying (halfway a file), move-copied (a file is
// checked), move-naming (the first file has its name), move-named (the new place is complete), move-deleting (the first old
// file is gone), move-deleted (all are).
bool Step(const std::wstring& name) {
    const std::wstring at = TestEnv(L"TWOFLY_TEST_FAILAT");
    if (at == L"!" + name) TerminateProcess(GetCurrentProcess(), 99);
    return at != name;
}

// ---------------------------------------------------------------- paths and files

std::wstring Low(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
bool Under(const std::wstring& path, const std::wstring& dir) {
    const std::wstring d = Low(dir) + (dir.empty() || dir.back() == L'\\' ? L"" : L"\\");
    return path.size() > d.size() && Low(path).compare(0, d.size(), d) == 0;
}
std::wstring Leaf(const std::wstring& p) { return p.substr(p.find_last_of(L'\\') + 1); }  // npos + 1 = 0
std::wstring Parent(const std::wstring& p) {
    const size_t k = p.find_last_of(L'\\');
    return k == std::wstring::npos ? std::wstring() : k == 2 ? p.substr(0, 3) : p.substr(0, k);
}
std::wstring Long(const std::wstring& p) { return p.compare(0, 2, L"\\\\") == 0 ? p : L"\\\\?\\" + p; }
DWORD Attr(const std::wstring& p) { return GetFileAttributesW(Long(p).c_str()); }
bool Exists(const std::wstring& p) { return Attr(p) != INVALID_FILE_ATTRIBUTES; }

std::wstring Full(std::wstring p) {
    std::replace(p.begin(), p.end(), L'/', L'\\');
    wchar_t buf[2048];
    const DWORD n = GetFullPathNameW(p.c_str(), 2048, buf, nullptr);
    if (n && n < 2048) p.assign(buf, n);
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    return p;
}

// The folder itself, or the nearest one above it that is there ("" = not even the disk).
std::wstring There(std::wstring p) {
    while (!p.empty() && !Exists(p)) {
        const std::wstring up = Parent(p);
        p = up == p ? std::wstring() : up;
    }
    return p;
}

// Without junctions and subst drives, also when the last part is not there yet.
std::wstring Resolve(const std::wstring& p) {
    const std::wstring top = There(p);
    if (top.empty()) return p;
    HANDLE h = CreateFileW(Long(top).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return p;
    wchar_t buf[2048];
    const DWORD n = GetFinalPathNameByHandleW(h, buf, 2048, VOLUME_NAME_DOS);
    CloseHandle(h);
    if (!n || n >= 2048) return p;
    std::wstring r(buf, n);
    if (r.compare(0, 8, L"\\\\?\\UNC\\") == 0) r = L"\\\\" + r.substr(8);
    else if (r.compare(0, 4, L"\\\\?\\") == 0) r = r.substr(4);
    while (r.size() > 3 && r.back() == L'\\') r.pop_back();
    std::wstring rest = p.substr(std::min(p.size(), top.size()));
    if (!rest.empty() && rest[0] != L'\\') rest = L"\\" + rest;
    if (!rest.empty() && r.back() == L'\\') r.pop_back();
    return r + rest;
}

bool SameVolume(const std::wstring& a, const std::wstring& b) {
    DWORD serial[2] = {0, 0};
    int i = 0;
    for (const auto* p : {&a, &b}) {
        HANDLE h = CreateFileW(Long(There(*p)).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION fi{};
        const bool ok = GetFileInformationByHandle(h, &fi) != FALSE;
        CloseHandle(h);
        if (!ok) return false;
        serial[i++] = fi.dwVolumeSerialNumber;
    }
    return serial[0] == serial[1];
}
bool AsOtherDisk() { return TestEnv(L"TWOFLY_TEST_MOVECOPY") == L"1"; }

struct Entry {  // a file of the game that moves
    std::wstring rel;
    uint64_t size = 0, time = 0;
    DWORD attr = 0;
    std::string sha;  // of the source, when it has been read
    int placed = 0;   // 1: the new place had it already (the same file), 2: TwoFly puts it there
};

bool Stat(const std::wstring& path, Entry* e) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(Long(path).c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    e->size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    e->time = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
    e->attr = fa.dwFileAttributes;
    return true;
}

bool SameFile(const std::wstring& a, const std::wstring& b) {  // two names of one file
    BY_HANDLE_FILE_INFORMATION fi[2]{};
    int i = 0;
    for (const auto* p : {&a, &b}) {
        HANDLE h = CreateFileW(Long(*p).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        const bool ok = GetFileInformationByHandle(h, &fi[i++]) != FALSE;
        CloseHandle(h);
        if (!ok) return false;
    }
    return fi[0].dwVolumeSerialNumber == fi[1].dwVolumeSerialNumber && fi[0].nFileIndexHigh == fi[1].nFileIndexHigh &&
           fi[0].nFileIndexLow == fi[1].nFileIndexLow;
}

// Everything in a folder. false: something in it cannot be read, or is a link to another place (what it points to is not
// the game's, and must never be deleted).
bool List(const std::wstring& dir, const std::wstring& rel, std::vector<Entry>* files, std::vector<std::wstring>* dirs, std::string* why) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Long(dir + L"\\" + rel + (rel.empty() ? L"*" : L"\\*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return *why = "Windows does not let TwoFly read its folder.", false;
    bool ok = true;
    do {
        const std::wstring n = fd.cFileName, r = rel.empty() ? n : rel + L"\\" + n;
        if (n == L"." || n == L"..") continue;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0)) {
            *why = "It holds a link to another folder (" + util::N(n) + ").";
            ok = false;
        } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            dirs->push_back(r);
            ok = List(dir, r, files, dirs, why);
        } else {
            Entry e;
            e.rel = r;
            e.size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            e.time = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            e.attr = fd.dwFileAttributes;
            files->push_back(e);
        }
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool IsExe(const std::wstring& p) { return p.size() > 4 && Same(p.substr(p.size() - 4), L".exe"); }

// A virus scanner or a sync client may have a file open for a moment. 0 or the error.
template <class F>
DWORD Try(F f, int times = 24) {
    DWORD e = 0;
    for (int i = 0; i < times; ++i) {
        if (i) Sleep(250);
        if (f()) return 0;
        e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION && e != ERROR_USER_MAPPED_FILE) break;
    }
    return e ? e : ERROR_GEN_FAILURE;
}

bool DiskFull(DWORD e) { return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL; }

std::string Reason(DWORD e) {
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_USER_MAPPED_FILE)
        return "Another program still uses its files, or Windows protects them.";
    if (DiskFull(e)) return "The disk is full.";
    if ((e >= 362 && e <= 398) || e == 426 || e == 434) return "OneDrive could not download its files. Is there an internet connection?";  // ERROR_CLOUD_FILE_*
    return "Windows gives error " + std::to_string(e) + ".";
}

// ---------------------------------------------------------------- the place, in twofly.ini [location]

std::wstring PcName() {
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(pc, &n);
    return pc[0] ? pc : L"pc";
}

struct Places {
    std::mutex lock;
    bool read = false;
    std::wstring now;
    std::vector<std::wstring> old;
};
Places& P() {
    static Places* p = new Places;  // never freed: threads may still use it when TwoFly ends
    return *p;
}

std::wstring Default() {
    wchar_t test[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_USERPROFILE", test, MAX_PATH);
    if (n && n < MAX_PATH) return Full(std::wstring(test, n)) + L"\\TwoFly";
    if (GetEnvironmentVariableW(L"TWOFLY_TEST_DATA", nullptr, 0)) return Full(util::DataDir()) + L"\\profile\\TwoFly";
    static const std::wstring dir = [] {
        PWSTR profile = nullptr;
        std::wstring d;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile)) && profile) d = profile;
        if (profile) CoTaskMemFree(profile);
        return d.empty() ? d : d + L"\\TwoFly";
    }();
    return dir;
}

bool Here() { return !cloud::IsWine() && !mac::Enabled(); }

void Read() {  // under the lock
    if (P().read) return;
    P().read = true;
    const std::wstring now = util::IniGet(L"twofly.ini", L"location", PcName().c_str());
    P().now = now.empty() ? Default() : Full(now);
    const std::wstring old = util::IniGet(L"twofly.ini", L"location", (PcName() + L".old").c_str());
    for (size_t p = 0; p < old.size();) {
        const size_t e = std::min(old.find(L'|', p), old.size());
        if (e > p) P().old.push_back(old.substr(p, e - p));
        p = e + 1;
    }
}

void SetPlaces(const std::wstring& now, const std::vector<std::wstring>& old) {
    std::lock_guard<std::mutex> hold(P().lock);
    Read();
    P().now = now;
    P().old.clear();
    std::wstring all;
    for (const auto& o : old) {
        if (Same(o, now) || std::any_of(P().old.begin(), P().old.end(), [&](const std::wstring& x) { return Same(x, o); })) continue;
        P().old.push_back(o);
        all += (all.empty() ? L"" : L"|") + o;
    }
    const std::wstring key = PcName();
    if (Same(now, Default())) util::IniDeleteKey(L"twofly.ini", L"location", key.c_str());
    else util::IniSet(L"twofly.ini", L"location", key.c_str(), now);
    if (all.empty()) util::IniDeleteKey(L"twofly.ini", L"location", (key + L".old").c_str());
    else util::IniSet(L"twofly.ini", L"location", (key + L".old").c_str(), all);
}

// ---------------------------------------------------------------- what is moving, on the disk

struct Job {
    std::wstring to, was;           // the new place, and the location before
    std::vector<std::wstring> old;  // the older places before
    bool made = false;              // the new place was not there
    int count = 0, moved = 0, games = 0;
    uint64_t total = 0, done = 0;
    std::vector<Unit> units;        // the first one is under way:
    enum { kWaiting, kCopying, kDeleting } state = kWaiting;
    std::vector<Entry> files;
    std::vector<std::wstring> dirs;  // that TwoFly makes in the new place
};

std::wstring JobPath() { return util::DataDir() + L"\\move-" + PcName() + L".job"; }

std::string Dash(const std::string& s) { return s.empty() ? "-" : s; }

std::string Serialize(const Job& j) {
    std::string t = std::string(kHeader) + "\nto\t" + util::N(j.to) + "\nwas\t" + util::N(j.was) + "\n";
    for (const auto& o : j.old) t += "old\t" + util::N(o) + "\n";
    t += "sum\t" + std::to_string(j.made) + "\t" + std::to_string(j.count) + "\t" + std::to_string(j.moved) + "\t" + std::to_string(j.games) +
         "\t" + std::to_string(j.total) + "\t" + std::to_string(j.done) + "\n";
    for (const auto& u : j.units) {
        t += "unit\t" + util::N(u.root) + "\t" + util::N(u.name) + "\t" + (u.folder ? "1" : "0") + "\t" + util::N(u.title) + "\t" +
             std::to_string(u.bytes) + "\t" + Dash(u.wrong) + "\n";
        for (const auto& p : u.parts) t += "part\t" + util::N(p) + "\n";
        for (const auto& e : u.exes) t += "exe\t" + util::N(e) + "\n";
    }
    t += "state\t" + std::to_string((int)j.state) + "\n";
    for (const auto& d : j.dirs) t += "dir\t" + util::N(d) + "\n";
    for (const auto& f : j.files)
        t += "file\t" + std::to_string(f.size) + "\t" + std::to_string(f.time) + "\t" + std::to_string(f.attr) + "\t" + Dash(f.sha) + "\t" +
             std::to_string(f.placed) + "\t" + util::N(f.rel) + "\n";
    return t + "end\n";
}

// A relative path that stays inside: files are deleted by it.
bool Inside(const std::wstring& rel) {
    if (rel.empty() || rel.front() == L'\\' || rel.find(L':') != std::wstring::npos || rel.find(L'/') != std::wstring::npos) return false;
    return (L"\\" + rel + L"\\").find(L"\\..\\") == std::wstring::npos;
}

bool Load(Job* j) {
    const std::string text = util::ReadFile(JobPath());
    *j = Job();
    bool ended = false, first = true, ok = true;
    for (size_t p = 0; p < text.size() && ok;) {
        const size_t e = text.find('\n', p);
        if (e == std::string::npos) break;
        const std::string line = text.substr(p, e - p);
        p = e + 1;
        if (first) {
            first = false;
            ok = line == kHeader;
            continue;
        }
        std::vector<std::string> f;
        for (size_t a = 0;;) {
            const size_t b = line.find('\t', a);
            f.push_back(line.substr(a, b == std::string::npos ? b : b - a));
            if (b == std::string::npos) break;
            a = b + 1;
        }
        auto num = [&](size_t i) { return std::strtoull(f[i].c_str(), nullptr, 10); };
        const std::wstring v = f.size() > 1 ? util::W(f[1]) : std::wstring();
        if (f[0] == "end") ended = true;
        else if (f[0] == "to") j->to = v;
        else if (f[0] == "was") j->was = v;
        else if (f[0] == "old") j->old.push_back(v);
        else if (f[0] == "sum" && f.size() == 7)
            j->made = num(1), j->count = (int)num(2), j->moved = (int)num(3), j->games = (int)num(4), j->total = num(5), j->done = num(6);
        else if (f[0] == "unit" && f.size() == 7) {
            Unit u;
            u.root = v;
            u.name = util::W(f[2]);
            u.folder = f[3] == "1";
            u.title = util::W(f[4]);
            u.bytes = num(5);
            u.wrong = f[6] == "-" ? "" : f[6];
            ok = Inside(u.name) && u.name.find(L'\\') == std::wstring::npos && u.root.size() > 2;
            j->units.push_back(u);
        } else if ((f[0] == "part" || f[0] == "exe") && !j->units.empty()) {
            ok = Inside(v);
            (f[0] == "part" ? j->units.back().parts : j->units.back().exes).push_back(v);
        } else if (f[0] == "state") j->state = v == L"2" ? Job::kDeleting : v == L"1" ? Job::kCopying : Job::kWaiting;
        else if (f[0] == "dir") ok = v.empty() || Inside(v), j->dirs.push_back(v);
        else if (f[0] == "file" && f.size() == 7) {
            Entry x;
            x.size = num(1), x.time = num(2), x.attr = (DWORD)num(3), x.placed = (int)num(5);
            x.sha = net::IsHex64(f[4]) ? f[4] : "";
            x.rel = util::W(f[6]);
            ok = Inside(x.rel);
            j->files.push_back(x);
        }
    }
    return ok && ended && j->to.size() > 3 && j->was.size() > 3;
}

bool Save(const Job& j) {  // in one step: a crash leaves the old or the new one
    const std::wstring path = JobPath(), fresh = path + L".new";
    const std::string text = Serialize(j);
    const DWORD e = Try([&] {
        HANDLE h = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        DWORD n = 0;
        const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr) && n == text.size() && FlushFileBuffers(h);
        const DWORD error = GetLastError();
        CloseHandle(h);
        SetLastError(error);
        return ok && MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    });
    if (e) Log("the progress cannot be saved (error " + std::to_string(e) + ")");
    return !e;
}

void DeleteJob() {
    DeleteFileW(JobPath().c_str());
    DeleteFileW((JobPath() + L".new").c_str());
}

// ---------------------------------------------------------------- the worker

struct Worker {
    std::mutex lock;  // now, unit, unitTotal, answer
    std::condition_variable wake;
    HWND wnd = nullptr;
    UINT msg = 0;
    std::atomic<bool> active{false}, stop{false}, cancel{false}, ended{true};
    int answer = -1;
    Progress now;
    uint64_t before = 0, bytes = 0, total = 0;  // of the units that are done, of this one, of all
    uint64_t work = 0, workTotal = 0;           // of this one
    bool own = false;                           // this TwoFly may move (not another window)
};
Worker& W() {
    static Worker* w = new Worker;
    return *w;
}
using Guard = std::lock_guard<std::mutex>;

bool Halt() { return W().stop || W().cancel; }

void Post(Event::Kind kind, const std::wstring& from = L"", const std::wstring& to = L"", const std::string& text = "", bool ok = true) {
    auto* e = new Event{kind, from, to, text, ok};
    if (!W().wnd || !PostMessageW(W().wnd, W().msg, 0, (LPARAM)e)) delete e;
}

void Worked(uint64_t n) {
    Guard hold(W().lock);
    W().work += n;
}

// Another TwoFly window with the same settings has the same name. Kept until this TwoFly ends.
bool Own() {
    if (W().own) return true;
    HANDLE h = CreateMutexW(nullptr, FALSE, (L"Local\\TwoFly-move-" + util::W(net::ShaHex(util::N(Low(JobPath()))).substr(0, 16))).c_str());
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) return CloseHandle(h), false;
    return W().own = true;
}

struct Buffer {  // aligned, for reads around the cache
    static constexpr DWORD kSize = 4u << 20;
    char* p = (char*)VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ~Buffer() { VirtualFree(p, 0, MEM_RELEASE); }
};

// SHA-256 of a file; "" = cannot be read, or stopped. disk: what is on the disk, not what Windows still has in memory.
std::string HashFile(const std::wstring& path, uint64_t size, bool disk, bool count) {
    HANDLE h = INVALID_HANDLE_VALUE;
    Try([&] {
        for (DWORD flags : {disk ? FILE_FLAG_NO_BUFFERING : FILE_FLAG_SEQUENTIAL_SCAN, FILE_FLAG_SEQUENTIAL_SCAN})
            if (h == INVALID_HANDLE_VALUE)
                h = CreateFileW(Long(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, flags, nullptr);
        return h != INVALID_HANDLE_VALUE;
    });
    if (h == INVALID_HANDLE_VALUE) return {};
    Buffer buf;
    net::Sha sha;
    uint64_t at = 0;
    DWORD n = 0;
    while (buf.p && !Halt() && ReadFile(h, buf.p, Buffer::kSize, &n, nullptr) && n) {
        sha.Update(buf.p, n);
        at += n;
        if (count) Worked(n);
    }
    CloseHandle(h);
    return at == size && !Halt() ? sha.Hex() : std::string();
}

enum class Copied { Ok, Halted, Source, Target };

// Copies one file to the temporary name and reads it back.
Copied CopyFile(const std::wstring& from, const std::wstring& to, Entry* e, std::string* why) {
    static const uint64_t rate = _wcstoui64(TestEnv(L"TWOFLY_TEST_MOVERATE").c_str(), nullptr, 10) * 1024;
    static uint64_t room = TestEnv(L"TWOFLY_TEST_MOVEFULL").empty() ? ~0ull : _wcstoui64(TestEnv(L"TWOFLY_TEST_MOVEFULL").c_str(), nullptr, 10);
    HANDLE in = INVALID_HANDLE_VALUE, out = INVALID_HANDLE_VALUE;
    struct Closer {
        HANDLE &a, &b;
        ~Closer() {
            if (a != INVALID_HANDLE_VALUE) CloseHandle(a);
            if (b != INVALID_HANDLE_VALUE) CloseHandle(b);
        }
    } closer{in, out};
    DWORD error = Try([&] {  // nobody may write in it meanwhile
        in = CreateFileW(Long(from).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        return in != INVALID_HANDLE_VALUE;
    });
    if (error) return *why = Reason(error), Copied::Source;
    SetFileAttributesW(Long(to).c_str(), FILE_ATTRIBUTE_NORMAL);
    error = Try([&] {
        out = CreateFileW(Long(to).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return out != INVALID_HANDLE_VALUE;
    });
    auto bad = [&](DWORD x) {
        *why = DiskFull(x) ? "The disk is full." : "TwoFly cannot write in the new place (error " + std::to_string(x) + ").";
        return Copied::Target;
    };
    if (error) return bad(error);
    LARGE_INTEGER end;  // the space is taken at once
    end.QuadPart = (LONGLONG)e->size;
    if (e->size >= Buffer::kSize && SetFilePointerEx(out, end, nullptr, FILE_BEGIN)) {
        if (!SetEndOfFile(out) && DiskFull(GetLastError())) return bad(ERROR_DISK_FULL);
        end.QuadPart = 0;
        SetFilePointerEx(out, end, nullptr, FILE_BEGIN);
    }
    Buffer buf;
    if (!buf.p) return bad(ERROR_NOT_ENOUGH_MEMORY);
    net::Sha sha;
    uint64_t at = 0;
    const DWORD piece = rate ? (DWORD)std::min<uint64_t>(Buffer::kSize, std::max<uint64_t>(4096, rate / 20)) : Buffer::kSize;
    while (at < e->size) {
        if (Halt()) return Copied::Halted;
        DWORD n = 0, put = 0;
        if (!ReadFile(in, buf.p, piece, &n, nullptr)) return *why = Reason(GetLastError()), Copied::Source;
        if (!n || at + n > e->size) return *why = "It changed while TwoFly was moving it.", Copied::Source;
        if (n > room) return bad(ERROR_DISK_FULL);
        if (!WriteFile(out, buf.p, n, &put, nullptr) || put != n) return bad(GetLastError());
        if (room != ~0ull) room -= n;
        sha.Update(buf.p, n);
        at += n;
        Worked(n);
        if (at >= e->size / 2 && !Step(L"move-copying")) return bad(ERROR_WRITE_FAULT);
        if (rate) Sleep(50);
    }
    e->sha = sha.Hex();
    FILETIME made{}, written{};
    GetFileTime(in, &made, nullptr, &written);
    SetFileTime(out, &made, nullptr, &written);
    if (!FlushFileBuffers(out)) return bad(GetLastError());
    CloseHandle(out);
    out = INVALID_HANDLE_VALUE;
    const std::string got = HashFile(to, e->size, true, true);
    if (Halt()) return Copied::Halted;
    if (got != e->sha) return *why = util::N(Leaf(e->rel)) + " does not arrive undamaged on that disk.", Copied::Target;
    return Copied::Ok;
}

enum class Out { Done, Kept, Halted, Fatal };

// What TwoFly keeps by path: records of INSTALL MOD, an UPDATE that was cut off, downloads that are not finished.
void Tell(const Unit& u, const std::wstring& to) {
    if (u.folder) {
        const std::wstring src = u.root + L"\\" + u.name, dst = to + L"\\" + u.name;
        modfolder::Moved(src, dst);
        download::Moved(u.root, to, u.name);
        std::vector<Entry> files;
        std::vector<std::wstring> dirs;
        std::string why;
        if (Exists(dst)) List(dst, L"", &files, &dirs, &why);
        for (const auto& f : files)
            if (IsExe(f.rel)) gameupdate::Moved(src + L"\\" + f.rel, dst + L"\\" + f.rel);
    } else {
        gameupdate::Moved(u.root + L"\\" + u.name, to + L"\\" + u.name);
    }
}

Out Finish(Job& j) {
    const Unit u = j.units.front();
    Tell(u, j.to);
    j.units.erase(j.units.begin());
    j.files.clear();
    j.dirs.clear();
    j.state = Job::kWaiting;
    ++j.moved;
    j.games += (int)u.exes.size();
    j.done += u.bytes;
    Save(j);
    Log(util::N(u.root + L"\\" + u.name) + ": is in " + util::N(j.to) + " now");
    Post(Event::kMoved, u.root + L"\\" + u.name, j.to + L"\\" + u.name);
    return Out::Done;
}

void RemoveEmpty(const std::wstring& dir) {  // only folders, and only empty ones
    std::vector<Entry> files;
    std::vector<std::wstring> dirs;
    std::string why;
    if (!Exists(dir)) return;
    List(dir, L"", &files, &dirs, &why);
    std::sort(dirs.begin(), dirs.end(), [](const std::wstring& a, const std::wstring& b) { return a.size() > b.size(); });
    for (const auto& d : dirs) RemoveDirectoryW(Long(dir + L"\\" + d).c_str());
    RemoveDirectoryW(Long(dir).c_str());
}

// The new place is complete: the old files go, the exe first, so that half a game is never on GAMES. A file that is not
// (any more) what was copied stays.
Out Delete(Job& j) {
    const Unit& u = j.units.front();
    const std::wstring src = u.folder ? u.root + L"\\" + u.name : u.root, dst = u.folder ? j.to + L"\\" + u.name : j.to;
    for (auto f = j.files.rbegin(); f != j.files.rend(); ++f) {
        if (W().stop) return Out::Halted;
        const std::wstring from = src + L"\\" + f->rel, to = dst + L"\\" + f->rel;
        Entry a, b;
        if (!Stat(from, &a)) continue;  // before TwoFly was closed
        if (a.size != f->size || a.time != f->time || !Stat(to, &b) || b.size != f->size) {
            Log(util::N(from) + " stays: it is not what was moved");
            continue;
        }
        if (a.attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(from).c_str(), FILE_ATTRIBUTE_NORMAL);
        const DWORD e = Try([&] { return DeleteFileW(Long(from).c_str()); });
        if (a.attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(to).c_str(), f->attr & kKeepAttr);  // may be one file with two names
        if (e) {
            Log(util::N(from) + " cannot be deleted (error " + std::to_string(e) + ")");
            if (f == j.files.rbegin()) break;  // the old place stays complete too
        }
        Step(L"move-deleting");
    }
    if (u.folder) RemoveEmpty(src);
    Step(L"move-deleted");
    return Finish(j);
}

// Nothing of the old place has gone: what TwoFly put in the new one goes.
void Undo(Job& j) {
    const Unit& u = j.units.front();
    const std::wstring src = u.folder ? u.root + L"\\" + u.name : u.root, dst = u.folder ? j.to + L"\\" + u.name : j.to;
    for (auto f = j.files.rbegin(); f != j.files.rend(); ++f) {
        const std::wstring to = dst + L"\\" + f->rel, temp = to + kTemp;
        const bool unnamed = Exists(temp);
        if (unnamed) Try([&] { return DeleteFileW(Long(temp).c_str()); });
        Entry a;
        if (f->placed != 2 || unnamed || !Stat(src + L"\\" + f->rel, &a) || a.size != f->size || a.time != f->time || !Exists(to)) continue;
        if (Attr(to) & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(to).c_str(), FILE_ATTRIBUTE_NORMAL);
        const DWORD e = Try([&] { return DeleteFileW(Long(to).c_str()); });
        if (e) Log(util::N(to) + " cannot be deleted (error " + std::to_string(e) + ")");
        if (a.attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(src + L"\\" + f->rel).c_str(), a.attr & kKeepAttr);
    }
    for (auto d = j.dirs.rbegin(); d != j.dirs.rend(); ++d) RemoveDirectoryW(Long(d->empty() ? dst : dst + L"\\" + *d).c_str());
    if (!j.files.empty()) Log(util::N(u.root + L"\\" + u.name) + ": stays, what was copied is deleted");
    j.files.clear();
    j.dirs.clear();
    j.state = Job::kWaiting;
}

uint64_t Free(const std::wstring& dir) {
    if (!TestEnv(L"TWOFLY_TEST_FREE").empty()) return _wcstoui64(TestEnv(L"TWOFLY_TEST_FREE").c_str(), nullptr, 10);
    ULARGE_INTEGER left{};
    return GetDiskFreeSpaceExW((There(dir) + L"\\").c_str(), &left, nullptr, nullptr) ? left.QuadPart : ~0ull;
}
bool Fat32(const std::wstring& dir) {
    wchar_t volume[MAX_PATH] = L"", fs[32] = L"";
    if (GetVolumePathNameW(There(dir).c_str(), volume, MAX_PATH)) GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, nullptr, fs, 32);
    return Same(fs, L"FAT32") || Same(fs, L"FAT") || TestEnv(L"TWOFLY_TEST_FAT32") == L"1";
}
std::string NoRoom(uint64_t need, uint64_t left) { return "Not enough free space there: " + util::Gb(need) + " needed, " + util::Gb(left) + " free."; }

Out Move(Job& j, std::string* why) {
    Unit& u = j.units.front();
    if (!u.wrong.empty()) return *why = u.wrong, Out::Kept;
    if (j.state == Job::kDeleting) return Delete(j);
    const std::wstring src = u.folder ? u.root + L"\\" + u.name : u.root, dst = u.folder ? j.to + L"\\" + u.name : j.to;
    for (int again = 0;; ++again) {
        std::vector<Entry> files;
        std::vector<std::wstring> dirs;
        auto list = [&](std::vector<Entry>* out) {
            dirs.clear();
            if (u.folder) return List(src, L"", out, &dirs, why);
            for (const auto& p : u.parts) {
                Entry e;
                e.rel = p;
                if (Stat(src + L"\\" + p, &e)) out->push_back(e);
            }
            return true;
        };
        if (!Exists(u.root + L"\\" + u.name)) {  // renamed before TwoFly was closed; a download without a file yet; or taken away
            const bool there = j.state == Job::kWaiting && Exists(j.to + L"\\" + u.name);
            return there || u.exes.empty() ? Finish(j) : Out::Kept;
        }
        if (!list(&files)) return Out::Kept;
        const bool online = std::any_of(files.begin(), files.end(), [](const Entry& e) { return (e.attr & kNotHere) != 0; });
        const bool close = SameVolume(u.root, j.to) && !AsOtherDisk();
        bool copy = !close || online || cloud::InSyncedFolder(u.root);
        {
            Guard hold(W().lock);
            W().now.online = online;
        }
        if (!copy && j.state == Job::kWaiting && (u.folder || files.size() == 1) && !Exists(j.to + L"\\" + u.name)) {
            const DWORD e = Try([&] {
                return MoveFileExW(Long(u.root + L"\\" + u.name).c_str(), Long(j.to + L"\\" + u.name).c_str(), MOVEFILE_WRITE_THROUGH);
            });
            if (!e) return Step(L"move-renamed"), Finish(j);
            if (e == ERROR_NOT_SAME_DEVICE) copy = true;
            else if (e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) return *why = Reason(e), Out::Kept;
        }

        // The exes that are on GAMES last, the other exes before them.
        auto rank = [&](const Entry& e) {
            for (const auto& x : u.exes)
                if (Same(x, u.folder ? u.name + L"\\" + e.rel : e.rel)) return 2;
            return IsExe(e.rel) ? 1 : 0;
        };
        std::stable_sort(files.begin(), files.end(), [&](const Entry& a, const Entry& b) { return rank(a) < rank(b); });
        for (auto& f : files)  // what an earlier start did
            for (const auto& k : j.files)
                if (k.rel == f.rel && k.size == f.size && k.time == f.time) f.sha = k.sha, f.placed = k.placed;
        for (const auto& k : j.files) {  // copied from a file that has changed since
            const bool still = std::any_of(files.begin(), files.end(), [&](const Entry& f) { return k.rel == f.rel && k.size == f.size && k.time == f.time; });
            const std::wstring to = dst + L"\\" + k.rel;
            if (still) continue;
            if (!DeleteFileW(Long(to + kTemp).c_str()) && k.placed == 2 && !SameFile(src + L"\\" + k.rel, to)) DeleteFileW(Long(to).c_str());
        }
        j.files = files;
        j.state = Job::kCopying;
        if (j.dirs.empty()) {
            if (u.folder && !Exists(dst)) j.dirs.push_back(L"");
            for (const auto& d : dirs)
                if (!Exists(dst + L"\\" + d)) j.dirs.push_back(d);
        }
        uint64_t need = 0, work = 0;
        for (const auto& f : files) {
            if (!Exists(dst + L"\\" + f.rel)) work += f.size;
            if (!Exists(dst + L"\\" + f.rel) && !Exists(dst + L"\\" + f.rel + kTemp)) need += f.size + (close && (f.attr & kNotHere) ? f.size : 0);
        }
        {
            Guard hold(W().lock);
            W().work = 0;
            W().workTotal = work * 2;  // written and read back
        }
        if (copy) {
            const uint64_t left = Free(j.to);
            if (need && left < need + kSpare) return *why = NoRoom(need + kSpare, left), Out::Fatal;
            for (const auto& f : files)
                if (f.size > 0xFFFFFFFFull && Fat32(j.to)) return *why = "That disk is FAT32, which cannot hold files over 4 GB.", Out::Kept;
        }
        if (!Save(j)) return *why = "TwoFly cannot write in My Games\\TwoFly.", Out::Fatal;
        if (u.folder) CreateDirectoryW(Long(dst).c_str(), nullptr);
        for (const auto& d : dirs) CreateDirectoryW(Long(dst + L"\\" + d).c_str(), nullptr);

        ULONGLONG saved = GetTickCount64();
        for (auto& f : j.files) {
            if (Halt()) return Out::Halted;
            const std::wstring from = src + L"\\" + f.rel, to = dst + L"\\" + f.rel, temp = to + kTemp;
            const std::string name = util::N(Leaf(f.rel));
            Entry there;
            if (Exists(to)) {
                if (SameFile(from, to)) {  // a second name that TwoFly gave it
                    f.placed = 2;
                    DeleteFileW(Long(temp).c_str());
                    continue;
                }
                if (f.placed != 2 || Exists(temp)) f.placed = 0;
                bool same = Stat(to, &there) && there.size == f.size;
                if (same) {
                    if (f.sha.empty()) f.sha = HashFile(from, f.size, false, false);
                    same = !f.sha.empty() && HashFile(to, f.size, false, false) == f.sha;
                    if (Halt()) return Out::Halted;
                }
                if (!same) return *why = name + " is in the new place already, and it is another file. Move it away first.", Out::Kept;
                if (!f.placed) f.placed = 1;
                DeleteFileW(Long(temp).c_str());
                continue;
            }
            f.placed = 0;
            if (!copy) {
                if (CreateHardLinkW(Long(to).c_str(), Long(from).c_str(), nullptr)) {
                    f.placed = 2;
                    DeleteFileW(Long(temp).c_str());  // an earlier start was copying it
                    if (!Step(L"move-copied")) return *why = "test", Out::Kept;
                    continue;
                }
                Log(util::N(from) + ": no second name possible (error " + std::to_string(GetLastError()) + "), copying");
            }
            if (!f.sha.empty() && Stat(temp, &there) && there.size == f.size && HashFile(temp, f.size, true, true) == f.sha) continue;
            if (Halt()) return Out::Halted;
            const Copied c = CopyFile(from, temp, &f, why);
            if (c == Copied::Halted) return Out::Halted;
            if (c == Copied::Source) return Out::Kept;
            if (c == Copied::Target) return Out::Fatal;
            if (f.size > (16u << 20) || GetTickCount64() - saved > 1000) Save(j), saved = GetTickCount64();
            if (!Step(L"move-copied")) return *why = "test", Out::Kept;
        }

        // All files are there and checked: they get their names.
        for (auto& f : j.files)
            if (!f.placed) f.placed = 2;
        if (!Save(j)) return *why = "TwoFly cannot write in My Games\\TwoFly.", Out::Fatal;
        for (const auto& f : j.files) {
            const std::wstring to = dst + L"\\" + f.rel, temp = to + kTemp;
            if (!Exists(temp)) continue;
            if (W().cancel) return Out::Halted;
            const DWORD e = Try([&] { return MoveFileExW(Long(temp).c_str(), Long(to).c_str(), MOVEFILE_WRITE_THROUGH); });
            if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS)
                return *why = util::N(Leaf(f.rel)) + " is in the new place already. Move it away first.", Out::Kept;
            if (e) return *why = Reason(e), Out::Kept;
            if (f.attr & (kKeepAttr & ~FILE_ATTRIBUTE_ARCHIVE)) SetFileAttributesW(Long(to).c_str(), f.attr & kKeepAttr);
            Step(L"move-naming");
        }

        // Did anything in the old place change meanwhile? Then that has to come along too.
        std::vector<Entry> after;
        if (!list(&after)) return Out::Kept;
        bool same = after.size() == j.files.size();
        for (const auto& a : after)
            same = same && std::any_of(j.files.begin(), j.files.end(), [&](const Entry& f) { return a.rel == f.rel && a.size == f.size && a.time == f.time; });
        for (const auto& f : j.files) {
            Entry b;
            same = same && Stat(dst + L"\\" + f.rel, &b) && b.size == f.size;
        }
        if (same) break;
        if (again == 2) return *why = "Its files keep changing. Is it still open?", Out::Kept;
        Log(util::N(src) + " changed meanwhile, looking again");
    }
    j.state = Job::kDeleting;
    if (!Save(j)) return *why = "TwoFly cannot write in My Games\\TwoFly.", Out::Fatal;
    Step(L"move-named");
    return Delete(j);
}

// 1: this one may move now, 0: not now, -1: closing or cancelled.
int Ask(const Unit& u) {
    std::unique_lock<std::mutex> hold(W().lock);
    W().answer = -1;
    Post(Event::kAsk, u.root + L"\\" + u.name);
    W().wake.wait(hold, [] { return W().answer >= 0 || Halt(); });
    return Halt() ? -1 : W().answer;
}

void Work(bool resumed) {
    bool waited = false;
    while (!Own()) {  // another window moves them; when that one is gone there may be something left
        if (!waited) {
            Guard hold(W().lock);
            W().now.elsewhere = true;
        }
        waited = true;
        if (W().stop) return (void)(W().ended = true);
        Sleep(500);
    }
    Job j;
    if (!Load(&j)) {
        if (Exists(JobPath())) Log("the saved move cannot be read: the games stay where they are"), DeleteJob();
        {
            Guard hold(P().lock);  // that window has written where they are now
            P().read = false;
            P().old.clear();
        }
        W().active = false;
        if (waited) Post(Event::kOver);
        W().ended = true;
        return;
    }
    {
        Guard hold(W().lock);
        W().now.elsewhere = false;
    }
    if (resumed) Log("going on: " + std::to_string(j.units.size()) + " of " + std::to_string(j.count) + " to " + util::N(j.to));
    std::vector<std::wstring> roots = j.old;
    roots.push_back(j.was);
    SetPlaces(j.to, roots);
    for (const auto& u : j.units) roots.push_back(u.root);
    download::Hold(true);

    std::string stopped;                                  // why the whole move ended
    std::vector<std::pair<std::wstring, std::string>> kept;
    const int e = SHCreateDirectoryExW(nullptr, j.to.c_str(), nullptr);
    bool later = false;  // the disk is away: the next start tries again
    if (e != ERROR_SUCCESS && !(Attr(j.to) != INVALID_FILE_ATTRIBUTES && (Attr(j.to) & FILE_ATTRIBUTE_DIRECTORY))) {
        stopped = "Windows does not let TwoFly make the folder " + util::N(j.to) + " (error " + std::to_string(e) + ").";
        later = j.moved || j.state != Job::kWaiting;
    }
    size_t busy = 0;  // this many in a row are being played or updated
    while (stopped.empty() && !j.units.empty()) {
        const Unit u = j.units.front();
        {
            Guard hold(W().lock);
            W().before = j.done, W().bytes = u.bytes, W().total = j.total, W().work = W().workTotal = 0;
            W().now.number = j.count - (int)j.units.size() + 1, W().now.count = j.count;
            W().now.title = u.title, W().now.waiting = busy >= j.units.size(), W().now.online = false;
        }
        if (busy >= j.units.size()) Sleep(1000);
        const int may = Ask(u);
        Out r = Out::Halted;
        std::string why;
        if (may == 0) {  // the others first; one that is half in the new place cannot wait behind another
            ++busy;
            if (j.state == Job::kWaiting) std::rotate(j.units.begin(), j.units.begin() + 1, j.units.end());
            else busy = j.units.size();
            continue;
        }
        if (may > 0) {
            busy = 0;
            r = Move(j, &why);
        }
        if (r == Out::Done) continue;
        if (r == Out::Halted && W().stop) {  // the next start goes on from here
            Save(j);
            Log("TwoFly closes, the next start goes on");
            break;
        }
        const bool away = !Exists(j.to);
        if (!away) Undo(j);
        if (r == Out::Halted || r == Out::Fatal) {
            stopped = r == Out::Fatal ? why : "Stopped.";
            later = away && r == Out::Fatal;
        } else if (!why.empty()) {
            kept.push_back({u.title, why});
        }
        if (!why.empty()) Log(util::N(u.title) + " stays: " + why);
        if (r == Out::Kept) j.units.erase(j.units.begin()), j.done += u.bytes;
        Save(j);
        if (may > 0) Post(Event::kKept, u.root + L"\\" + u.name);
    }
    if (W().stop && stopped.empty() && !j.units.empty()) return (void)(W().ended = true);

    if (!later) {
        for (const auto& r : roots)
            if (!Same(r, j.to)) RemoveDirectoryW(Long(r).c_str());  // only when it is empty
        if (!j.moved && (j.count || !stopped.empty()) && !Same(j.was, j.to)) {  // nothing moved: as it was
            SetPlaces(j.was, j.old);
            if (j.made) RemoveDirectoryW(Long(j.to).c_str());
        }
        DeleteJob();
    }
    std::string text;
    if (!stopped.empty() && stopped != "Stopped.") text = stopped;
    if (!kept.empty()) {
        text += (text.empty() ? "" : " ") + util::N(kept[0].first) + " did not move. " + kept[0].second;
        if (kept.size() > 1) text += " (And " + std::to_string(kept.size() - 1) + " more.)";
    }
    const bool ok = text.empty();
    if (ok && j.count) {
        const std::string n = std::to_string(j.games) + (j.games == 1 ? " game" : " games");
        text = stopped == "Stopped." ? (j.moved ? "Stopped. " + n + " moved." : "Stopped. Nothing was moved.") : j.games ? n + " moved." : "";
    }
    Log("over: " + std::to_string(j.moved) + " of " + std::to_string(j.count) + " moved" + (text.empty() ? "" : ". " + text));
    download::Hold(false);
    {
        Guard hold(W().lock);
        W().now = Progress();
        W().active = false;
    }
    Post(Event::kOver, L"", L"", text, ok);
    W().ended = true;
}

void Begin(HWND wnd, UINT msg, bool resumed, const std::wstring& to) {
    Worker& w = W();
    w.wnd = wnd;
    w.msg = msg;
    w.cancel = false;
    w.ended = false;
    {
        Guard hold(w.lock);
        w.now = Progress();
        w.now.active = true;
        w.now.to = to;
        w.before = w.bytes = w.total = w.work = w.workTotal = 0;
        w.active = true;
    }
    std::thread([resumed] { Work(resumed); }).detach();
}

// ---------------------------------------------------------------- what would move

struct Extra {  // of a unit, for the checks
    uint64_t largest = 0;
    size_t longest = 0;
};

Source Collect(const std::wstring& root, const std::vector<games::Game>& cards, const std::vector<std::wstring>& roots,
               std::vector<Extra>* extra) {
    Source s;
    s.folder = root;
    s.synced = cloud::InSyncedFolder(root);
    const std::wstring self = Full(util::ExeDir());
    for (const auto& g : cards) {
        const std::wstring exe = Full(g.exe);
        if (!Under(exe, root)) continue;
        // Games may be a folder in the location, or the other way round: the nearest one counts.
        if (std::any_of(roots.begin(), roots.end(), [&](const std::wstring& r) { return r.size() > root.size() && Under(r, root) && Under(exe, r); })) continue;
        const std::wstring rel = exe.substr(root.size() + 1), top = rel.substr(0, rel.find(L'\\'));
        const bool folder = top.size() < rel.size();
        ++s.games;
        s.onlineGames += g.cloudOnly || g.partsOnline;
        auto u = std::find_if(s.units.begin(), s.units.end(), [&](const Unit& x) { return x.folder == folder && Same(x.name, top); });
        if (u == s.units.end()) {
            Unit n;
            n.root = root;
            n.name = top;
            n.folder = folder;
            if (!folder) {
                n.parts = games::PartFiles(exe);
                n.parts.push_back(top);
                if (g.plain != games::Plain::No) n.wrong = "Its files have no folder of their own.";
            } else if (Same(self, root + L"\\" + top) || Under(self, root + L"\\" + top)) {
                n.wrong = "TwoFly itself is in its folder.";
            }
            u = s.units.insert(s.units.end(), n);
        }
        u->exes.push_back(rel);
        u->title += (u->title.empty() ? L"" : L", ") + g.name;
    }
    for (const auto& d : download::Unfinished(root)) {
        ++s.downloads;
        if (std::any_of(s.units.begin(), s.units.end(), [&](const Unit& x) { return x.folder && Same(x.name, d.first); })) continue;
        Unit n;
        n.root = root;
        n.name = d.first;
        n.title = d.second;
        s.units.push_back(n);
    }
    for (auto& u : s.units) {
        std::vector<Entry> files;
        std::vector<std::wstring> dirs;
        std::string why;
        if (u.folder) {
            if (Exists(root + L"\\" + u.name)) List(root + L"\\" + u.name, L"", &files, &dirs, &why);
        } else {
            for (const auto& p : u.parts) {
                Entry e;
                e.rel = p;
                if (Stat(root + L"\\" + p, &e)) files.push_back(e);
            }
        }
        Extra x;
        for (const auto& f : files) {
            u.bytes += f.size;
            if (f.attr & kNotHere) u.online += f.size;
            x.largest = std::max(x.largest, f.size);
            x.longest = std::max(x.longest, f.rel.size() + (u.folder ? u.name.size() + 1 : 0));
        }
        s.bytes += u.bytes;
        s.online += u.online;
        extra->push_back(x);
    }
    return s;
}

// Does it fit? copied from another disk everything has to; on the same disk at most one game at a time is there twice.
std::string Fits(const std::vector<const Source*>& from, const std::vector<Extra>& extra, const std::wstring& to) {
    uint64_t all = 0, most = 0, largest = 0;
    size_t longest = 0, k = 0;
    for (const Source* s : from) {
        const bool close = SameVolume(s->folder, to) && !AsOtherDisk();
        uint64_t fetch = 0;
        for (const auto& u : s->units) {
            const Extra& x = extra[k++];
            longest = std::max(longest, x.longest);
            if (close && !s->synced && !u.online) continue;
            largest = std::max(largest, x.largest);
            fetch = std::max(fetch, u.online);
            if (close) most = std::max(most, u.bytes + u.online);
            else all += u.bytes;
        }
        if (!close && fetch && Free(s->folder) < fetch + kSpare)
            return "Not enough free space on the disk of " + util::N(s->folder) + " to download the games from OneDrive first: " +
                   util::Gb(fetch + kSpare) + " needed.";
    }
    if (to.size() + 1 + longest + wcslen(kTemp) >= MAX_PATH) return "That path is too long for some games. Pick a shorter one.";
    if (largest > 0xFFFFFFFFull && Fat32(to)) return "That disk is FAT32, which cannot hold files over 4 GB.";
    const uint64_t need = all + most, left = need ? Free(to) : 0;
    return need && left < need + kSpare ? NoRoom(need + kSpare, left) : std::string();
}

bool Network(const std::wstring& p) {
    return p.compare(0, 2, L"\\\\") == 0 || GetDriveTypeW(p.substr(0, 3).c_str()) == DRIVE_REMOTE;
}

bool Empty(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Long(dir + (dir.back() == L'\\' ? L"*" : L"\\*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool empty = true;
    do {
        const std::wstring n = fd.cFileName;
        empty = n == L"." || n == L".." || Same(n, L"desktop.ini");
    } while (empty && FindNextFileW(h, &fd));
    FindClose(h);
    return empty;
}

// Asks Windows, writes nothing.
bool Writable(const std::wstring& dir) {
    HANDLE h = CreateFileW(Long(There(dir)).c_str(), FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

bool OfWindows(const std::wstring& p) {
    wchar_t windows[MAX_PATH] = L"";
    GetWindowsDirectoryW(windows, MAX_PATH);
    for (const std::wstring& d : {std::wstring(windows), Env(L"ProgramFiles"), Env(L"ProgramFiles(x86)"), Env(L"ProgramW6432"), Env(L"ProgramData")})
        if (!d.empty() && (Same(p, d) || Under(p, d))) return true;
    return false;
}

// "" = the folder can be used.
std::string Wrong(const std::wstring& to, const std::vector<std::wstring>& roots) {
    if (There(to).empty()) return "That disk is not there.";
    const std::wstring real = Resolve(to);
    if (Network(real)) return "TwoFly cannot keep games in a network folder.";
    if (OfWindows(real)) return "That folder belongs to Windows. Pick another one.";
    if (Exists(to) && !(Attr(to) & FILE_ATTRIBUTE_DIRECTORY)) return "There is a file with that name.";
    if (cloud::InSyncedFolder(to) || cloud::InSyncedFolder(real))
        return "That folder is synced (OneDrive): all your games would be uploaded. Pick another one.";
    for (const auto& r : roots) {
        if (!Exists(r)) continue;
        const std::wstring now = Resolve(r);
        if (Same(real, now)) return "That is the same folder as " + util::N(r) + ".";
        if (Under(real, now)) return "That folder is inside " + util::N(r) + ", where your games are now. Pick one outside it.";
        if (Under(now, real)) return "Your games are in a folder inside that one now. Pick another one.";
    }
    if (!Writable(to)) return "Windows does not let TwoFly write there. Pick another folder.";
    return {};
}

}  // namespace

// ---------------------------------------------------------------- public

std::wstring Folder() {
    if (!Here()) return {};
    std::lock_guard<std::mutex> hold(P().lock);
    Read();
    return P().now;
}

std::vector<std::wstring> Folders() {
    if (!Here()) return {};
    std::lock_guard<std::mutex> hold(P().lock);
    Read();
    std::vector<std::wstring> all = {P().now};
    all.insert(all.end(), P().old.begin(), P().old.end());
    return all;
}

void Forget(const std::vector<std::wstring>& exes) {
    if (Active()) return;
    const auto all = Folders();
    std::vector<std::wstring> keep;
    for (size_t i = 1; i < all.size(); ++i) {
        const bool games = std::any_of(exes.begin(), exes.end(), [&](const std::wstring& e) { return Under(Full(e), all[i]); });
        if (games || !download::Unfinished(all[i]).empty() || There(all[i]).empty()) keep.push_back(all[i]);
        else RemoveDirectoryW(Long(all[i]).c_str()), Log(util::N(all[i]) + " has no games any more: not looked at from now on");
    }
    if (keep.size() + 1 < all.size()) SetPlaces(all[0], keep);
}

bool Gone() {
    const std::wstring f = Folder();
    return !f.empty() && !Same(f, Default()) && There(f).empty();
}

Plan Look(const std::wstring& picked, const std::vector<games::Game>& cards, const std::wstring& games) {
    Plan p;
    std::wstring dir = Full(picked);
    p.to = dir;
    if (Active()) return p.refuse = "TwoFly is moving games already.", p;
    if (Network(dir)) return p.refuse = "TwoFly cannot keep games in a network folder.", p;
    const std::wstring beside = Full(games + L"\\Games"), now = Folder();
    std::vector<std::wstring> known = Folders();
    known.push_back(Default());
    known.push_back(beside);
    const bool ours = Same(Leaf(dir), L"TwoFly") || std::any_of(known.begin(), known.end(), [&](const std::wstring& k) { return Same(k, dir); });
    if (dir.size() <= 3) dir = dir.substr(0, 2) + L"\\TwoFly";
    else if (!ours && !Empty(dir)) dir += L"\\TwoFly";
    p.to = dir;
    p.same = Same(dir, now);

    std::vector<std::wstring> roots = Folders();
    roots.push_back(beside);
    std::vector<Extra> extra, besideExtra;
    std::vector<const Source*> from, all;
    for (const auto& r : Folders())
        if (!Same(r, dir)) {
            Source s = Collect(r, cards, roots, &extra);
            if (!s.units.empty()) p.from.push_back(s);
        }
    if (!Same(beside, dir) && std::none_of(known.begin(), known.end() - 1, [&](const std::wstring& k) { return Same(k, beside); }))
        p.beside = Collect(beside, cards, roots, &besideExtra);
    p.beside.folder = beside;
    if (p.same && p.from.empty() && p.beside.units.empty()) return p.refuse = "That is your games location already.", p;
    if (!p.same) {
        std::vector<std::wstring> mine;
        for (const auto& r : Folders())
            if (!Same(r, dir)) mine.push_back(r);
        if (!p.beside.units.empty()) mine.push_back(beside);
        p.refuse = Wrong(dir, mine);
        if (!p.refuse.empty()) return p;
    }
    for (const auto& s : p.from) from.push_back(&s);
    p.refuse = Fits(from, extra, dir);
    if (p.beside.units.empty()) return p;
    from.push_back(&p.beside);
    extra.insert(extra.end(), besideExtra.begin(), besideExtra.end());
    p.besideNo = Fits(from, extra, dir);
    return p;
}

void Answer(bool yes) {
    {
        Guard hold(W().lock);
        W().answer = yes;
    }
    W().wake.notify_all();
}

void Start(const Plan& plan, bool beside, HWND wnd, UINT msg) {
    if (Active()) return;
    Job j;
    j.to = plan.to;
    const auto all = Folders();
    j.was = all[0];
    j.old.assign(all.begin() + 1, all.end());
    j.made = !Exists(plan.to);
    for (const auto& s : plan.from) j.units.insert(j.units.end(), s.units.begin(), s.units.end());
    if (beside) j.units.insert(j.units.end(), plan.beside.units.begin(), plan.beside.units.end());
    j.count = (int)j.units.size();
    for (const auto& u : j.units) j.total += u.bytes;
    Log("the location becomes " + util::N(j.to) + " (was " + util::N(j.was) + "), " + std::to_string(j.count) + " to move, " + util::Gb(j.total));
    if (!Own() || !Save(j)) {
        W().wnd = wnd;
        W().msg = msg;
        return Post(Event::kOver, L"", L"", W().own ? "TwoFly cannot write in My Games\\TwoFly." : "Another TwoFly window is open. Close that one first.", false);
    }
    Begin(wnd, msg, false, j.to);
}

void Recover() {
    Job j;
    if (!Here() || !Exists(JobPath()) || !Own() || !Load(&j) || j.units.empty() || j.state != Job::kDeleting || !Exists(j.to)) return;
    Log("a game is in its new place already, the rest of its old files goes");
    Delete(j);
}

void Resume(HWND wnd, UINT msg) {
    if (!Here() || !Exists(JobPath())) return;
    Job j;
    Load(&j);
    Begin(wnd, msg, true, j.to);
}

void Cancel() {
    if (!Active()) return;
    Log("CANCEL");
    W().cancel = true;
    {
        Guard hold(W().lock);
        W().now.cancelling = true;
    }
    W().wake.notify_all();
}

void Stop() {
    W().stop = true;
    W().wake.notify_all();
    for (int i = 0; i < 40 && !W().ended; ++i) Sleep(50);  // cut off or not: the next start goes on
}

bool Active() { return W().active; }

Progress Now() {
    Guard hold(W().lock);
    Progress p = W().now;
    if (!p.active) return p;
    const double part = W().workTotal ? std::min(1.0, (double)W().work / (double)W().workTotal) : 0;
    p.percent = W().total ? std::min(99, (int)(((double)W().before + part * (double)W().bytes) * 100 / (double)W().total)) : 0;
    return p;
}

bool Running(const std::wstring& path) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    const std::wstring want = Resolve(path);
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL more = Process32FirstW(snap, &pe); more && !found; more = Process32NextW(snap, &pe)) {
        HANDLE h = pe.th32ProcessID == GetCurrentProcessId() ? nullptr : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        wchar_t img[2048];
        DWORD len = 2048;
        if (QueryFullProcessImageNameW(h, 0, img, &len)) found = Same(img, want) || Under(img, want);
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

// ---------------------------------------------------------------- on a Mac

namespace {
std::wstring MacDir() {
    const std::wstring d = Env(L"TWOFLY_MAC_DIR");
    return d.empty() ? d : d + L"\\location";
}
}  // namespace

bool MacOn() { return mac::Enabled() && Env(L"TWOFLY_MAC_LOCATION") == L"1" && !MacDir().empty(); }

Mac ReadMac() {
    Mac m;
    if (!MacOn()) return m;
    std::map<std::string, std::string> kv;
    std::istringstream in(util::ReadFile(MacDir() + L"\\status.txt"));
    for (std::string line; std::getline(in, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (kv["version"] != "1" || kv["path"].empty()) return m;
    m.ok = true;
    const long long at = std::atoll(kv["updated"].c_str()), now = (long long)std::time(nullptr);
    m.alive = at && now - at <= 15 && at - now <= 15;
    m.state = kv["state"], m.id = kv["id"], m.path = kv["path"], m.to = kv["to"], m.from = kv["from"], m.error = kv["error"];
    m.note = kv["note"], m.game = kv["game"], m.folder = kv["folder"];
    m.games = std::atoi(kv["games"].c_str()), m.percent = std::atoi(kv["percent"].c_str());
    m.number = std::atoi(kv["number"].c_str()), m.count = std::atoi(kv["count"].c_str());
    m.bytes = std::strtoull(kv["bytes"].c_str(), nullptr, 10);
    m.synced = kv["synced"] == "yes";
    return m;
}

std::string SendMac(const std::string& action, const std::string& to) {
    if (!MacOn() || to.find_first_of("\r\n") != std::string::npos) return {};
    static LONG seq = 0;
    const std::string id = std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" + std::to_string(InterlockedIncrement(&seq));
    const std::wstring dir = MacDir() + L"\\requests";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::wstring tmp = dir + L"\\" + util::W(id) + L".tmp", fin = dir + L"\\" + util::W(id) + L".req";
    if (!util::WriteFile(tmp, "version=1\nid=" + id + "\naction=" + action + "\n" + (to.empty() ? "" : "to=" + to + "\n"))) return {};
    if (!MoveFileExW(tmp.c_str(), fin.c_str(), MOVEFILE_REPLACE_EXISTING)) return DeleteFileW(tmp.c_str()), std::string();
    util::Log("mac location: asked: " + action + (to.empty() ? "" : " " + to));
    return id;
}

}  // namespace location
