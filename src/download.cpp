#include "download.h"

#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cwctype>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "gamesmac.h"
#include "json.h"
#include "location.h"
#include "mac.h"
#include "net.h"
#include "update.h"
#include "util.h"

namespace download {

namespace {

constexpr int kConnections = 4;
constexpr size_t kMaxList = 8u << 20;                     // bytes of list.json
constexpr uint64_t kMinChunk = 64u << 10, kMaxChunk = 256u << 20;
constexpr uint64_t kMaxGame = 1ull << 40;                 // 1 TB: anything above is a mistake
constexpr uint64_t kSpare = 100ull << 20;                 // free space that stays free
constexpr int kMaxBad = 6;                                // times that one chunk may arrive damaged
constexpr wchar_t kTemp[] = L".twofly.tmp";               // games::TemporaryName; OneDrive does not sync *.tmp
constexpr char kHeader[] = "twofly-download 1";

void Log(const std::string& s) { util::Log("download: " + s); }

std::wstring Env(const wchar_t* name) {
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n && n < 1024 ? std::wstring(buf, n) : std::wstring();
}
bool Testing() { return Env(L"TWOFLY_TESTMODE") == L"1"; }

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

// ---------------------------------------------------------------- the link

std::wstring Headers(const Link& link) { return L"Authorization: Bearer " + util::W(link.code) + L"\r\n"; }

void HideLink(const Link& link) {
    util::Hide(link.code);
    util::Hide(link.base.substr(link.base.find("//") + 2));
}

// twofly.ini, [downloads]: link is the player's link, or "none" when he removed the one that came with his copy of TwoFly
// (update::ExeNote). linkfrom=exe says that it came with a copy: a copy with another link then counts more than this one.
constexpr char kNoLink[] = "none";

std::string OwnLink() { return util::N(util::IniGet(L"twofly.ini", L"downloads", L"link")); }
bool FromExe() { return util::IniGet(L"twofly.ini", L"downloads", L"linkfrom") == L"exe"; }

// A link that came with a copy of TwoFly is not needed in that copy: it is in the settings, or the player does not want it.
bool Kept(const Link& given) {
    const std::string own = OwnLink();
    Link link;
    return own == kNoLink || (ParseLink(own, &link) && (!FromExe() || (link.base == given.base && link.code == given.code)));
}

// The link that the player pasted, else the one that came with his copy of TwoFly.
Link SavedLink() {
    Link link, given;
    const std::string own = OwnLink();
    if (own == kNoLink || (ParseLink(own, &link) && !FromExe())) return link;
    return ParseLink(update::ExeNote(), &given) ? given : link;
}

// ---------------------------------------------------------------- the list

bool ReservedName(const std::wstring& segment) {  // CON, nul.txt, COM1, ...
    std::wstring stem = Lower(segment.substr(0, segment.find(L'.')));
    while (!stem.empty() && stem.back() == L' ') stem.pop_back();
    for (const wchar_t* k : {L"con", L"prn", L"aux", L"nul", L"conin$", L"conout$", L"clock$"})
        if (stem == k) return true;
    if (stem.size() != 4 || (stem.compare(0, 3, L"com") != 0 && stem.compare(0, 3, L"lpt") != 0)) return false;
    return (stem[3] >= L'0' && stem[3] <= L'9') || stem[3] == L'\xB9' || stem[3] == L'\xB2' || stem[3] == L'\xB3';
}

// "DeathRally.exe" or "Folder/Game.exe": a plain relative path, nothing else.
bool SafePath(const std::string& path) {
    if (path.empty() || path.size() > 180) return false;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), (int)path.size(), nullptr, 0);
    if (n <= 0) return false;
    const std::wstring w = util::W(path);
    int depth = 0;
    for (size_t p = 0;; ++depth) {
        const size_t e = w.find(L'/', p);
        const std::wstring s = w.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p);
        if (s.empty() || s.back() == L'.' || s.back() == L' ' || s.front() == L' ' || ReservedName(s)) return false;  // also "." and ".."
        for (wchar_t c : s)
            if (c < 32 || c == 127 || wcschr(L"\\:*?\"<>|", c)) return false;
        if (e == std::wstring::npos) break;
        p = e + 1;
    }
    return depth <= 3;
}

std::wstring Leaf(const std::string& path) { return util::W(path.substr(path.rfind('/') + 1)); }  // npos + 1 = 0

bool IsExe(const std::string& path) {
    return path.size() > 4 && _stricmp(path.c_str() + path.size() - 4, ".exe") == 0;
}

const games::Profile* ProfileOf(const Spec& s) {
    for (const auto& f : s.files)
        for (const auto& p : games::Profiles())
            if (IsExe(f.path) && PathMatchSpecW(Leaf(f.path).c_str(), p.pattern)) return &p;
    for (const auto& p : games::Profiles())
        if (s.id == p.repo || s.id + "-online" == p.repo) return &p;
    return nullptr;
}

// The exe that TwoFly will show: the one its profile knows, else the first.
int MainExe(const Spec& s) {
    const games::Profile* p = ProfileOf(s);
    int first = -1;
    for (size_t i = 0; i < s.files.size(); ++i) {
        if (!IsExe(s.files[i].path)) continue;
        if (p && PathMatchSpecW(Leaf(s.files[i].path).c_str(), p->pattern)) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;
}

// Below the folder for downloads every game has a folder of its own: the one that its paths begin with, else its title.
// "" = the paths are used as they are.
std::string OwnFolder(const Spec& s) {
    const std::string& first = s.files[0].path;
    const std::string top = first.substr(0, first.find('/') + 1);  // npos + 1 = 0
    if (!top.empty() && std::all_of(s.files.begin(), s.files.end(), [&](const File& f) { return f.path.compare(0, top.size(), top) == 0; }))
        return {};
    std::string name;
    for (char c : s.title) {
        if (strchr("\\/:*?\"<>|", c)) c = ' ';
        if (c != ' ' || (!name.empty() && name.back() != ' ')) name += c;
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    return (SafePath(name) ? name : s.id) + "/";
}

uint64_t ChunkSize(const Spec& s, int file, size_t index) {
    const uint64_t at = (uint64_t)index * s.chunk;
    return std::min(s.chunk, s.files[file].size - at);
}

bool PlainText(const std::string& s, size_t max) {
    if (s.empty() || s.size() > max) return false;
    return std::none_of(s.begin(), s.end(), [](char c) { return (unsigned char)c < 32 || c == 127; });
}

// "" = the entry can be used. The same check for the server's list and for a job file on this PC.
std::string Wrong(const Spec& s) {
    if (s.id.empty() || s.id.size() > 64 ||
        s.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos || s.id[0] == '-')
        return "bad id";
    if (ReservedName(util::W(s.id))) return "bad id";
    if (!PlainText(s.title, 80)) return "bad title";
    if (!s.version.empty() && !PlainText(s.version, 60)) return "bad version";  // only for the log
    if (s.chunk < kMinChunk || s.chunk > kMaxChunk) return "bad chunk size";
    if (s.files.empty() || s.files.size() > 200) return "bad number of files";
    uint64_t total = 0;
    std::set<std::wstring> seen;
    for (const auto& f : s.files) {
        if (!SafePath(f.path)) return "unsafe file name";
        const std::wstring leaf = Leaf(f.path), low = Lower(util::W(f.path));
        if (!seen.insert(low).second) return "a file name twice";
        if (low.size() > wcslen(kTemp) && low.compare(low.size() - wcslen(kTemp), std::wstring::npos, kTemp) == 0)
            return "unsafe file name";
        if (IsExe(f.path) && (games::TemporaryName(leaf) || _wcsnicmp(leaf.c_str(), L"twofly", 6) == 0))
            return "unsafe file name";
        if (f.size > kMaxGame || (total += f.size) > kMaxGame) return "bad size";
        if (!net::IsHex64(f.sha)) return "bad SHA-256";
        if (f.chunks.size() != (size_t)((f.size + s.chunk - 1) / s.chunk)) return "bad number of chunks";
        if (!std::all_of(f.chunks.begin(), f.chunks.end(), net::IsHex64)) return "bad SHA-256";
    }
    for (const auto& a : seen)  // "x" may not be a file and a folder at the same time
        if (std::any_of(seen.begin(), seen.end(), [&a](const std::wstring& b) { return b.compare(0, a.size() + 1, a + L"/") == 0; }))
            return "unsafe file name";
    if (!s.size || total != s.size) return "bad size";
    const int exe = MainExe(s);
    if (exe < 0) return "no exe";
    const std::string path = OwnFolder(s) + s.files[exe].path;
    if (std::count(path.begin(), path.end(), '/') > 2) return "the exe is too deep";  // GAMES looks two folders deep
    return {};
}

bool Whole(const json::J* v, uint64_t* out) {
    if (!v || v->t != json::J::Num || !(v->n >= 0 && v->n <= 9007199254740991.0) || std::floor(v->n) != v->n) return false;
    *out = (uint64_t)v->n;
    return true;
}

bool ParseList(const std::string& body, std::vector<Spec>* out) {
    using json::J;
    J doc;
    uint64_t format = 0, chunk = 0;
    if (!json::ParseJson(body, &doc) || !Whole(doc.Get("format"), &format) || format != 1 ||
        !Whole(doc.Get("chunk"), &chunk))
        return false;
    const J* list = doc.Get("games");
    if (!list || list->t != J::Arr || list->a.size() > 500) return false;
    std::set<std::string> ids;
    for (const auto& g : list->a) {
        Spec s;
        s.id = g.GetStr("id");
        s.title = g.GetStr("title");
        s.version = g.GetStr("version");
        s.chunk = chunk;
        bool numbers = Whole(g.Get("size"), &s.size);
        if (const J* files = g.Get("files"))
            for (const auto& f : files->a) {
                File x;
                x.path = f.GetStr("path");
                x.sha = f.GetStr("sha256");
                numbers = Whole(f.Get("size"), &x.size) && numbers;
                if (const J* chunks = f.Get("chunks"))
                    for (const auto& c : chunks->a) x.chunks.push_back(c.s);
                s.files.push_back(std::move(x));
            }
        if (games::LeftOutId(s.id) || std::any_of(s.files.begin(), s.files.end(), [](const File& f) { return games::LeftOutExe(Leaf(f.path)); })) {
            Log("not offered, on purpose: " + std::string(games::LeftOutId(s.id) ? s.id : "an entry with an exe that TwoFly leaves out"));
            continue;
        }
        std::string why = Wrong(s);
        const bool idOk = why != "bad id";
        if (why.empty() && !numbers) why = "bad size";
        if (why.empty() && !ids.insert(s.id).second) why = "listed twice";
        if (why.empty()) out->push_back(std::move(s));
        else Log("left out " + (idOk ? s.id : std::string("an entry")) + ": " + why);
    }
    return true;
}

bool Same(const Spec& a, const Spec& b) {
    if (a.chunk != b.chunk || a.files.size() != b.files.size()) return false;
    for (size_t i = 0; i < a.files.size(); ++i)
        if (a.files[i].path != b.files[i].path || a.files[i].size != b.files[i].size || a.files[i].sha != b.files[i].sha ||
            a.files[i].chunks != b.files[i].chunks)
            return false;
    return true;
}

// ---------------------------------------------------------------- files

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x) {}
    Handle(Handle&& o) noexcept : h(o.h) { o.h = INVALID_HANDLE_VALUE; }
    Handle& operator=(Handle&& o) noexcept {
        std::swap(h, o.h);
        return *this;
    }
    ~Handle() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

bool SizeOf(const std::wstring& path, uint64_t* size) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    *size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    return true;
}
bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool ReadAt(HANDLE h, uint64_t at, void* buf, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = (DWORD)at;
    ov.OffsetHigh = (DWORD)(at >> 32);
    DWORD got = 0;
    return ::ReadFile(h, buf, n, &got, &ov) && got == n;
}
bool WriteAt(HANDLE h, uint64_t at, const void* buf, DWORD n) {
    OVERLAPPED ov{};
    ov.Offset = (DWORD)at;
    ov.OffsetHigh = (DWORD)(at >> 32);
    DWORD put = 0;
    return ::WriteFile(h, buf, n, &put, &ov) && put == n;
}

using util::Gb;

std::string WriteError(DWORD e) {
    if (e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL) return "The disk is full.";
    if (e == ERROR_ACCESS_DENIED || e == ERROR_WRITE_PROTECT)
        return "Windows does not let TwoFly write in the folder of this game.";
    return "Cannot write in the folder of this game (error " + std::to_string(e) + ").";
}

// ---------------------------------------------------------------- the engine

enum Stage { kFetching, kPlacing, kPlaced };
enum class End { Done, Stopped, Failed, Missing, Damaged };

struct Job {
    // saved:
    Spec spec;
    std::vector<std::string> have;  // per file and chunk: '1' = on disk and checked
    std::vector<char> placed;       // per file: 0 no, 1 was there already (the same file), 2 TwoFly gave it its name
    long long order = 0;
    bool paused = false, cancelled = false;
    int stage = kFetching;
    // not saved:
    std::wstring base;                    // the games location that it goes to; its job file is named after that
    bool failed = false, checking = false;
    std::string text;
    uint64_t done = 0;                    // bytes of the checked chunks
    uint64_t checkDone = 0, checkTotal = 0;
    int missing = 0;                      // how often the server did not have a chunk
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> flight{0};      // bytes of chunks under way
    std::atomic<uint64_t> received{0};    // everything that came in, for the speed
    std::atomic<ULONGLONG> lastData{0};
    std::atomic<int> fails{0};            // connection failures since the last data
    std::deque<std::pair<ULONGLONG, uint64_t>> samples;

    void Count() {
        done = 0;
        for (size_t f = 0; f < spec.files.size(); ++f)
            for (size_t i = 0; i < have[f].size(); ++i)
                if (have[f][i] == '1') done += ChunkSize(spec, (int)f, i);
    }
    void Fresh() {
        have.clear();
        for (const auto& f : spec.files) have.push_back(std::string(f.chunks.size(), '0'));
        placed.assign(spec.files.size(), 0);
        done = 0;
    }
};
using JobPtr = std::shared_ptr<Job>;

struct Engine {
    std::mutex lock;  // everything below; never held while writing a file or waiting for the network
    std::condition_variable wake;
    HWND wnd = nullptr;
    UINT msg = 0;
    std::wstring games;      // the Games folder: where the games go on a Mac
    bool ownFolders = true;  // OwnFolder is used (not on a Mac)
    Link link;
    unsigned linkNo = 0;     // another link: an answer for the old one does not count
    bool keepLink = true;    // false: a link of a test, never saved
    std::vector<Spec> list;
    ListState state = ListState::None;
    bool asking = false;
    std::vector<JobPtr> jobs;
    JobPtr current;
    bool mine = false;       // this TwoFly does the downloads (not another window)
    bool held = false;       // the games are moving: nothing is written
    bool closing = false;
    std::mutex saving;       // one job file at a time; taken before lock
};
Engine& E() {
    static Engine* e = new Engine;  // never freed: threads may still use it when TwoFly ends
    return *e;
}
using Guard = std::lock_guard<std::mutex>;

void Notify() {
    if (E().wnd) PostMessageW(E().wnd, E().msg, 0, 0);
}

std::wstring Base() {  // where a new download goes
    const std::wstring here = location::Folder();
    return here.empty() ? E().games : here;
}
// My Games may be synced between PCs: a job belongs to one PC and one folder.
std::wstring KeyOf(const std::wstring& base) {
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(pc, &n);
    return util::W(net::ShaHex(util::N(Lower(std::wstring(pc) + L"|" + base))).substr(0, 8));
}

std::wstring FinalPath(const Spec& s, int file, const std::wstring& base) {
    std::wstring p = util::W((E().ownFolders ? OwnFolder(s) : "") + s.files[file].path);
    std::replace(p.begin(), p.end(), L'/', L'\\');
    return base + L"\\" + p;
}
std::wstring FinalPath(const Job& j, int file) { return FinalPath(j.spec, file, j.base); }
std::wstring TempPath(const Job& j, int file) { return FinalPath(j, file) + kTemp; }

// ---------------------------------------------------------------- job files

std::wstring JobDir() { return util::DataDir() + L"\\downloads"; }
std::wstring JobPath(const std::string& id, const std::wstring& base) { return JobDir() + L"\\" + util::W(id) + L"-" + KeyOf(base) + L".job"; }
std::wstring JobPath(const Job& j) { return JobPath(j.spec.id, j.base); }

std::string Serialize(const Job& j) {
    std::string s = std::string(kHeader) + "\nid " + j.spec.id + "\ntitle " + j.spec.title + "\nversion " + j.spec.version +
                    "\nchunk " + std::to_string(j.spec.chunk) + "\norder " + std::to_string(j.order) + "\nstate " +
                    (j.paused ? "1 " : "0 ") + (j.cancelled ? "1 " : "0 ") + std::to_string(j.stage) + "\n";
    for (size_t f = 0; f < j.spec.files.size(); ++f) {
        const File& x = j.spec.files[f];
        s += "file " + std::to_string(x.size) + " " + x.sha + " " + std::to_string((int)j.placed[f]) + " " + x.path + "\n";
        for (size_t i = 0; i < x.chunks.size(); ++i) s += "c " + x.chunks[i] + " " + j.have[f][i] + "\n";
    }
    return s + "end\n";
}

JobPtr Parse(const std::string& text) {
    auto j = std::make_shared<Job>();
    bool ended = false, first = true;
    for (size_t p = 0; p < text.size();) {
        const size_t e = text.find('\n', p);
        if (e == std::string::npos) break;
        const std::string line = text.substr(p, e - p);
        p = e + 1;
        if (first) {
            if (line != kHeader) return nullptr;
            first = false;
            continue;
        }
        const size_t sp = line.find(' ');
        const std::string k = line.substr(0, sp), v = sp == std::string::npos ? "" : line.substr(sp + 1);
        if (k == "end") ended = true;
        else if (k == "id") j->spec.id = v;
        else if (k == "title") j->spec.title = v;
        else if (k == "version") j->spec.version = v;
        else if (k == "chunk") j->spec.chunk = std::strtoull(v.c_str(), nullptr, 10);
        else if (k == "order") j->order = std::atoll(v.c_str());
        else if (k == "state" && v.size() == 5) j->paused = v[0] == '1', j->cancelled = v[2] == '1', j->stage = v[4] - '0';
        else if (k == "file") {
            const size_t a = v.find(' ');
            if (a == std::string::npos || v.size() < a + 1 + 64 + 3) return nullptr;
            File f;
            f.size = std::strtoull(v.c_str(), nullptr, 10);
            f.sha = v.substr(a + 1, 64);
            f.path = v.substr(a + 1 + 64 + 3);
            j->placed.push_back((char)(v[a + 1 + 65] - '0'));
            j->spec.size += f.size;
            j->spec.files.push_back(f);
            j->have.emplace_back();
        } else if (k == "c" && v.size() == 66 && !j->spec.files.empty()) {
            j->spec.files.back().chunks.push_back(v.substr(0, 64));
            j->have.back() += v[65] == '1' ? '1' : '0';
        } else return nullptr;
    }
    if (!ended || j->stage < kFetching || j->stage > kPlaced || !Wrong(j->spec).empty()) return nullptr;
    j->Count();
    return j;
}

// Writes the job file in one step: a crash leaves the old or the new one.
void Save(const Job& j) {
    Guard one(E().saving);
    std::string text;
    std::wstring path;
    {
        Guard hold(E().lock);
        text = Serialize(j);
        path = JobPath(j);
    }
    const std::wstring fresh = path + L".new";
    DWORD error = 0;
    for (int i = 0; i < 10; ++i) {  // a virus scanner or a sync client may have it open for a moment
        {
            Handle h(CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!h || !WriteAt(h.h, 0, text.data(), (DWORD)text.size()) || !FlushFileBuffers(h.h)) {
                error = GetLastError();
                Sleep(50);
                continue;
            }
        }
        if (MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        error = GetLastError();
        Sleep(50);
    }
    Log(j.spec.id + ": its progress cannot be saved now (error " + std::to_string(error) + ")");
}

void DeleteJobFile(const Job& j) {
    Guard one(E().saving);
    DeleteFileW(JobPath(j).c_str());
    DeleteFileW((JobPath(j) + L".new").c_str());
}

// The jobs that go to this folder.
std::vector<JobPtr> JobsOf(const std::wstring& base) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((JobDir() + L"\\*-" + KeyOf(base) + L".job").c_str(), &fd);
    std::vector<JobPtr> found;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring path = JobDir() + L"\\" + fd.cFileName;
            JobPtr j = Parse(util::ReadFile(path));
            if (j) j->base = base;
            if (j && _wcsicmp(JobPath(*j).c_str(), path.c_str()) == 0) {
                found.push_back(j);
                Log("unfinished: " + j->spec.id + " " + j->spec.version + ", " + Gb(j->done) + " of " + Gb(j->spec.size) +
                    (j->cancelled ? ", cancelled" : j->paused ? ", paused" : j->stage == kPlaced ? ", in place" : ""));
            } else {
                Log("a saved download cannot be read, it starts again when asked: " + util::N(fd.cFileName));
                DeleteFileW(path.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return found;
}

void LoadJobs() {
    std::vector<JobPtr> all;
    auto places = location::Folders();
    if (places.empty()) places.push_back(E().games);
    const auto apps = mac::Enabled() ? gamesmac::Scan(E().games.substr(0, E().games.find_last_of(L'\\'))) : std::vector<gamesmac::Package>();
    for (const auto& p : places)
        for (const auto& j : JobsOf(p)) {  // one game once: the newest place first
            if (games::LeftOutId(j->spec.id)) {  // dropped; what is on the disk stays, as everything of these games
                DeleteFileW(JobPath(*j).c_str());
                Log(j->spec.id + ": the unfinished download is dropped, on purpose");
                continue;
            }
            if (!gamesmac::Shows(apps, ProfileOf(j->spec), FinalPath(*j, MainExe(j->spec)), j->spec.id)) {
                Log(j->spec.id + ": the unfinished download waits, there is no Mac app of it");
                continue;
            }
            if (std::none_of(all.begin(), all.end(), [&](const JobPtr& a) { return a->spec.id == j->spec.id; })) all.push_back(j);
        }
    Guard hold(E().lock);
    E().jobs = all;
}

// ---------------------------------------------------------------- one download (on the engine's thread)

// Waits; false when the job has to stop.
bool Rest(Job& j, int ms) {
    std::unique_lock<std::mutex> hold(E().lock);
    return !E().wake.wait_for(hold, std::chrono::milliseconds(ms), [&] { return j.stop.load(); });
}
int Backoff(int n, int maxSeconds) { return std::min(maxSeconds, 1 << std::min(n, 10)) * 1000; }  // 1 s, 2 s, 4 s, ...

// The list was changed: go on with the new version, with the chunks that are the same on the same spot. Files that are not
// in it any more go.
void Rebase(Job& j, const Spec& fresh) {
    std::vector<std::wstring> drop;
    int kept = 0;
    const std::string was = j.spec.version;
    {
        Guard hold(E().lock);
        std::vector<std::string> have;
        std::set<std::string> paths;
        for (const auto& f : fresh.files) {
            paths.insert(f.path);
            std::string h(f.chunks.size(), '0');
            for (size_t o = 0; o < j.spec.files.size() && fresh.chunk == j.spec.chunk; ++o) {
                if (j.spec.files[o].path != f.path || j.placed[o]) continue;
                for (size_t i = 0; i < h.size() && i < j.have[o].size(); ++i)
                    if (j.have[o][i] == '1' && f.chunks[i] == j.spec.files[o].chunks[i]) h[i] = '1', ++kept;
            }
            have.push_back(h);
        }
        for (size_t o = 0; o < j.spec.files.size(); ++o)
            if (!paths.count(j.spec.files[o].path)) drop.push_back(TempPath(j, (int)o));
        const std::string title = j.spec.title;  // it may be the name of the folder: that stays
        j.spec = fresh;
        j.spec.title = title;
        j.have = have;
        j.placed.assign(fresh.files.size(), 0);
        j.Count();
    }
    for (const auto& p : drop) DeleteFileW(p.c_str());
    Log(j.spec.id + ": the list has another version now (" + was + " -> " + j.spec.version + "), going on with that one, " +
        std::to_string(kept) + " chunk(s) are the same");
    Save(j);
}

// Reads a whole file; "" = cannot be read or stopped.
std::string HashFile(Job& j, const std::wstring& path) {
    Handle h(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    uint64_t size = 0;
    if (!h || !SizeOf(path, &size)) return {};
    net::Sha sha;
    std::vector<char> buf(1u << 20);
    for (uint64_t at = 0; at < size && !j.stop;) {
        const DWORD n = (DWORD)std::min<uint64_t>(buf.size(), size - at);
        if (!ReadAt(h.h, at, buf.data(), n)) return {};
        sha.Update(buf.data(), n);
        at += n;
        Guard hold(E().lock);
        j.checkDone += n;
    }
    return j.stop ? std::string() : sha.Hex();
}

void Checking(Job& j, bool on, uint64_t total = 0) {
    {
        Guard hold(E().lock);
        j.checking = on;
        j.checkDone = 0;
        j.checkTotal = total;
    }
    Notify();
}

// Folder, disk and the temporary files at their full size. files: one handle per file (none for one that is in place).
End Prepare(Job& j, std::vector<Handle>* files, std::string* why) {
    const std::wstring& base = j.base;
    const int e = SHCreateDirectoryExW(nullptr, base.c_str(), nullptr);
    if (e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS)
        return *why = "Windows does not let TwoFly make the folder " + util::N(base) + " (error " + std::to_string(e) + ").", End::Failed;

    // What is there under its own name already is never overwritten: the same file is used, another one is in the way.
    for (int f = 0; f < (int)j.spec.files.size(); ++f) {
        const std::wstring path = FinalPath(j, f);
        uint64_t size = 0;
        const bool there = SizeOf(path, &size);
        if (j.placed[f] && there && size == j.spec.files[f].size) continue;
        bool same = false;
        if (there && size == j.spec.files[f].size) {
            Checking(j, true, size);
            same = HashFile(j, path) == j.spec.files[f].sha;
            Checking(j, false);
            if (j.stop) return End::Stopped;
        }
        if (!same && Exists(path))
            return *why = util::N(Leaf(j.spec.files[f].path)) +
                          " is there already, and it is another file. Move it away first.", End::Failed;
        Guard hold(E().lock);
        if (!same && !j.placed[f]) continue;
        j.placed[f] = same;
        j.have[f].assign(j.have[f].size(), same ? '1' : '0');
        j.Count();
    }

    wchar_t volume[MAX_PATH] = L"", fs[32] = L"";
    if (GetVolumePathNameW(base.c_str(), volume, MAX_PATH)) GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, nullptr, fs, 32);
    if (Testing() && Env(L"TWOFLY_TEST_FAT32") == L"1") wcscpy(fs, L"FAT32");
    const bool fat = _wcsicmp(fs, L"FAT32") == 0 || _wcsicmp(fs, L"FAT") == 0;
    uint64_t need = 0;
    for (int f = 0; f < (int)j.spec.files.size(); ++f) {
        if (j.placed[f]) continue;
        const uint64_t want = j.spec.files[f].size;
        if (fat && want > 0xFFFFFFFFull)
            return *why = "This disk is FAT32, which cannot hold files over 4 GB.", End::Failed;
        uint64_t size = 0;
        SizeOf(TempPath(j, f), &size);
        need += want - std::min(want, size);
    }
    ULARGE_INTEGER left{};
    bool known = GetDiskFreeSpaceExW(base.c_str(), &left, nullptr, nullptr) != FALSE;
    if (Testing() && !Env(L"TWOFLY_TEST_FREE").empty()) left.QuadPart = _wcstoui64(Env(L"TWOFLY_TEST_FREE").c_str(), nullptr, 10), known = true;
    if (known && need && left.QuadPart < need + kSpare)
        return *why = "Not enough free space: " + Gb(need + kSpare) + " needed, " + Gb(left.QuadPart) + " free.", End::Failed;

    files->clear();
    files->resize(j.spec.files.size());
    for (int f = 0; f < (int)j.spec.files.size(); ++f) {
        if (j.placed[f]) continue;
        const std::wstring path = TempPath(j, f);
        SHCreateDirectoryExW(nullptr, path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
        Handle h;
        DWORD error = 0;
        for (int i = 0; i < 20 && !h; ++i) {
            h = Handle(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (h) break;
            error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) break;
            if (!Rest(j, 250)) return End::Stopped;
        }
        if (!h) return *why = WriteError(error), End::Failed;
        LARGE_INTEGER size{}, want;
        GetFileSizeEx(h.h, &size);
        want.QuadPart = (LONGLONG)j.spec.files[f].size;
        {  // what the file does not hold (any more) has to come again
            Guard hold(E().lock);
            for (size_t i = 0; i < j.have[f].size(); ++i)
                if ((uint64_t)i * j.spec.chunk + ChunkSize(j.spec, f, i) > (uint64_t)size.QuadPart) j.have[f][i] = '0';
            j.Count();
        }
        // The full size at once: the space is taken, and the watch on the folder stays quiet. Not on FAT, where Windows
        // would fill the whole file with zeros when it is closed.
        if (size.QuadPart > want.QuadPart || (!fat && size.QuadPart < want.QuadPart))
            if (!SetFilePointerEx(h.h, want, nullptr, FILE_BEGIN) || !SetEndOfFile(h.h)) return *why = WriteError(GetLastError()), End::Failed;
        (*files)[f] = std::move(h);
    }
    return End::Done;
}

enum class Got { Ok, Stopped, NoConnection, Busy, Bad, Missing, Disk };

Got FetchChunk(net::Client& client, const Link& link, Job& j, int file, size_t index, HANDLE h, std::string* why) {
    const std::string& want = j.spec.files[file].chunks[index];
    const uint64_t size = ChunkSize(j.spec, file, index), start = (uint64_t)index * j.spec.chunk;
    net::Sha sha;
    std::vector<char> buf;
    buf.reserve(1u << 20);
    uint64_t got = 0, put = 0;
    bool tooLong = false;
    DWORD disk = 0;
    auto flush = [&] {
        if (!buf.empty() && !WriteAt(h, start + put, buf.data(), (DWORD)buf.size())) disk = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
        put += buf.size();
        buf.clear();
        return disk == 0;
    };
    const net::Answer a = client.Get(util::W(link.base + "/c/" + want), Headers(link), false, true,
                                     [&](const char* p, size_t n, uint64_t) {
        if (j.stop) return false;
        if (got + n > size) return tooLong = true, false;
        got += n;
        j.flight += n;
        j.received += n;
        j.lastData = GetTickCount64();
        j.fails = 0;
        sha.Update(p, n);
        buf.insert(buf.end(), p, p + n);
        return buf.size() < (960u << 10) || flush();
    });
    Got r;
    if (j.stop) r = Got::Stopped;
    else if (disk || (a.whole && got == size && !flush())) r = Got::Disk, *why = WriteError(disk);
    else if (a.status == 404 || a.status == 401 || a.status == 403 || a.status == 410) r = Got::Missing;
    else if (!a.status) r = Got::NoConnection;
    else if (a.status != 200) r = Got::Busy;
    else if (tooLong || (a.whole && got != size)) r = Got::Bad;
    else if (!a.whole) r = Got::NoConnection;  // it broke off halfway
    else r = sha.Hex() == want ? Got::Ok : Got::Bad;
    if (r == Got::Ok && !FlushFileBuffers(h)) r = Got::Disk, *why = WriteError(GetLastError());
    if (r == Got::Ok) {
        Guard hold(E().lock);
        j.have[file][index] = '1';
        j.done += size;
        j.flight -= got;
        j.missing = 0;
    } else {
        j.flight -= got;
    }
    return r;
}

// Everything that is not there yet, over a few connections.
End Fetch(Job& j, const std::vector<Handle>& files, std::string* why) {
    struct Todo {
        int file;
        size_t index;
        int bad;
        ULONGLONG at;
    };
    struct Shared {
        std::mutex m;
        std::condition_variable cv;
        std::deque<Todo> todo;
        int busy = 0, limit = kConnections, fails = 0, fetched = 0, again = 0;
        ULONGLONG notBefore = 0;
        bool over = false;
        End end = End::Done;
    } s;
    for (int f = 0; f < (int)j.spec.files.size(); ++f)
        for (size_t i = 0; i < j.have[f].size(); ++i)
            if (j.have[f][i] != '1') s.todo.push_back({f, i, 0, 0});
    if (s.todo.empty()) return End::Done;
    Link link;
    {
        Guard hold(E().lock);
        link = E().link;
        j.samples.clear();
    }
    if (!link.ok()) return *why = "There is no download link any more.", End::Failed;
    j.fails = 0;
    j.lastData = GetTickCount64();
    Log(j.spec.id + " " + j.spec.version + ": " + std::to_string(s.todo.size()) + " chunk(s) to get, " +
        Gb(j.spec.size - j.done) + " of " + Gb(j.spec.size));

    auto worker = [&] {
        net::Client client(L"TwoFly", 10000, 10000, 15000);
        for (;;) {
            Todo t{};
            {
                std::unique_lock<std::mutex> hold(s.m);
                for (;;) {
                    if (j.stop && !s.over) s.over = true, s.end = End::Stopped;
                    if (s.over || (s.todo.empty() && !s.busy)) return s.cv.notify_all();
                    const ULONGLONG now = GetTickCount64();
                    if (s.busy < s.limit && now >= s.notBefore) {
                        auto it = std::find_if(s.todo.begin(), s.todo.end(), [now](const Todo& x) { return x.at <= now; });
                        if (it != s.todo.end()) {
                            t = *it;
                            s.todo.erase(it);
                            ++s.busy;
                            break;
                        }
                    }
                    s.cv.wait_for(hold, std::chrono::milliseconds(200));
                }
            }
            std::string reason;
            const Got g = FetchChunk(client, link, j, t.file, t.index, files[t.file].h, &reason);
            if (g == Got::Ok) Save(j);
            const std::string chunk = j.spec.id + ": chunk " + std::to_string(t.index + 1) + " of file " + std::to_string(t.file + 1);
            std::lock_guard<std::mutex> hold(s.m);
            --s.busy;
            const ULONGLONG now = GetTickCount64();
            auto finish = [&](End end) {
                if (!s.over) s.over = true, s.end = end, *why = reason;
            };
            switch (g) {
                case Got::Ok:
                    if (s.fails) Log(j.spec.id + ": the connection is back");
                    s.fails = 0;
                    ++s.fetched;
                    s.limit = std::min(kConnections, s.limit + 1);
                    break;
                case Got::Stopped: finish(End::Stopped); break;
                case Got::NoConnection:
                case Got::Busy: {
                    // Fewer connections on a bad line: then a chunk is finished sooner, and less is lost each time.
                    s.todo.push_front(t);
                    s.limit = std::max(1, s.limit / 2);
                    if (now >= s.notBefore) {  // the others that failed with it count as one
                        if (!s.fails) Log(j.spec.id + (g == Got::Busy ? ": the server is busy" : ": no connection") + ", trying again by itself");
                        s.notBefore = now + Backoff(s.fails++, 15);
                    }
                    ++j.fails;
                    break;
                }
                case Got::Bad:
                    ++s.again;
                    Log(chunk + " arrived damaged, again (" + std::to_string(t.bad + 1) + ")");
                    if (++t.bad >= kMaxBad) {
                        reason = "The files on the server are damaged. Try again later.";
                        finish(End::Failed);
                    } else {
                        t.at = now + Backoff(t.bad - 1, 30);
                        s.todo.push_back(t);
                    }
                    break;
                case Got::Missing: finish(End::Missing); break;
                case Got::Disk: finish(End::Failed); break;
            }
            s.cv.notify_all();
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < kConnections; ++i) threads.emplace_back(worker);
    for (auto& t : threads) t.join();
    Log(j.spec.id + ": " + std::to_string(s.fetched) + " chunk(s) fetched" +
        (s.again ? ", " + std::to_string(s.again) + " arrived damaged" : "") + (s.end == End::Stopped ? ", stopped" : ""));
    return s.end;
}

// Reads every file back from the disk: each chunk and the whole. A chunk that is wrong counts no longer.
End Verify(Job& j, const std::vector<Handle>& files, std::string* why) {
    uint64_t total = 0;
    for (size_t f = 0; f < files.size(); ++f)
        if (files[f]) total += j.spec.files[f].size;
    Checking(j, true, total);
    std::vector<char> buf(1u << 20);
    bool damaged = false;
    for (size_t f = 0; f < files.size(); ++f) {
        if (!files[f]) continue;
        const File& x = j.spec.files[f];
        net::Sha all;
        bool good = true;
        for (size_t i = 0; i < x.chunks.size(); ++i) {
            net::Sha one;
            const uint64_t size = ChunkSize(j.spec, (int)f, i);
            bool read = true;
            for (uint64_t at = 0; at < size && read;) {
                if (j.stop) return Checking(j, false), End::Stopped;
                const DWORD n = (DWORD)std::min<uint64_t>(buf.size(), size - at);
                read = ReadAt(files[f].h, (uint64_t)i * j.spec.chunk + at, buf.data(), n);
                one.Update(buf.data(), n);
                all.Update(buf.data(), n);
                at += n;
                Guard hold(E().lock);
                j.checkDone += n;
            }
            if (read && one.Hex() == x.chunks[i]) continue;
            good = false;
            Log(j.spec.id + ": chunk " + std::to_string(i + 1) + " of file " + std::to_string(f + 1) + " is not right on disk, again");
            Guard hold(E().lock);
            j.have[f][i] = '0';
            j.Count();
        }
        if (good && all.Hex() != x.sha) {
            Checking(j, false);
            Log(j.spec.id + ": file " + std::to_string(f + 1) + " does not have the SHA-256 of the list");
            return *why = "The files on the server do not match the list. Try again later.", End::Failed;
        }
        damaged |= !good;
    }
    Checking(j, false);
    if (!damaged) return Log(j.spec.id + ": all files checked, SHA-256 right"), End::Done;
    Save(j);
    return End::Damaged;
}

// Every file gets its name, the exe that TwoFly shows last: a game that is not complete is never on GAMES.
End Place(Job& j, std::string* why) {
    std::vector<int> order;
    const int main = MainExe(j.spec);
    for (int pass = 0; pass < 2; ++pass)
        for (int f = 0; f < (int)j.spec.files.size(); ++f)
            if (f != main && IsExe(j.spec.files[f].path) == (pass == 1)) order.push_back(f);
    order.push_back(main);
    for (int f : order) {
        if (j.placed[f]) continue;
        const std::wstring temp = TempPath(j, f), path = FinalPath(j, f);
        uint64_t size = 0;
        if (!Exists(temp)) {  // done before a crash?
            if (!SizeOf(path, &size) || size != j.spec.files[f].size) return End::Damaged;
        } else {
            DWORD error = 0;
            for (int i = 0; i < 60; ++i) {  // a virus scanner may still read it
                if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {  // never over another file
                    error = 0;
                    break;
                }
                error = GetLastError();
                if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) break;
                if (!Rest(j, 250)) return End::Stopped;
            }
            if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
                return *why = util::N(Leaf(j.spec.files[f].path)) + " is there already. Move it away first.", End::Failed;
            if (error) return *why = WriteError(error), End::Failed;
        }
        Guard hold(E().lock);
        j.placed[f] = 2;
    }
    return End::Done;
}

// The server does not have a chunk, or not for this link: the list tells which.
End AskAgain(Job& j, std::string* why) {
    for (int tries = 0;; ++tries) {
        Link link;
        unsigned no;
        {
            Guard hold(E().lock);
            link = E().link;
            no = E().linkNo;
        }
        std::vector<Spec> list;
        const Answer a = FetchList(link, &list);
        if (j.stop) return End::Stopped;
        if (a == Answer::Ok || a == Answer::Refused) {
            Guard hold(E().lock);
            if (no != E().linkNo) continue;
            E().state = a == Answer::Ok ? ListState::Ok : ListState::Refused;
            E().list = list;
        }
        Notify();
        if (a == Answer::Refused) return *why = "The download link does not work any more.", End::Failed;
        if (a == Answer::Ok) {
            auto it = std::find_if(list.begin(), list.end(), [&](const Spec& s) { return s.id == j.spec.id; });
            if (it == list.end()) return *why = "This game is not on the list any more.", End::Failed;
            if (!Same(*it, j.spec)) return Rebase(j, *it), End::Done;
            if (++j.missing > 5) return *why = "The server does not have all files right now. Try again later.", End::Failed;
            return Rest(j, Backoff(j.missing - 1, 30)) ? End::Done : End::Stopped;
        }
        ++j.fails;
        if (!Rest(j, Backoff(tries, 15))) return End::Stopped;
    }
}

End Work(Job& j, std::string* why) {
    {  // the list may have a newer version: wait for it for a moment
        std::unique_lock<std::mutex> hold(E().lock);
        E().wake.wait_for(hold, std::chrono::seconds(15), [&] { return !E().asking || j.stop; });
    }
    for (int damaged = 0;;) {
        if (j.stop) return End::Stopped;
        if (j.stage == kFetching) {
            Spec fresh;
            {
                Guard hold(E().lock);
                for (const auto& s : E().list)
                    if (s.id == j.spec.id) fresh = s;
            }
            if (!fresh.id.empty() && !Same(fresh, j.spec)) Rebase(j, fresh);
            std::vector<Handle> files;
            End e = Prepare(j, &files, why);
            if (e == End::Done) e = Fetch(j, files, why);
            if (e == End::Missing) {
                files.clear();
                e = AskAgain(j, why);
                if (e == End::Done) continue;
            }
            if (e == End::Done) e = Verify(j, files, why);
            if (e == End::Damaged) {
                if (++damaged < 3) continue;
                return *why = "The files keep getting damaged on this disk.", End::Failed;
            }
            if (e != End::Done) return e;
            {
                Guard hold(E().lock);
                j.stage = kPlacing;
            }
            Save(j);
        }
        const End e = Place(j, why);
        if (e == End::Damaged && ++damaged < 3) {  // someone took a file away
            Guard hold(E().lock);
            j.stage = kFetching;
            continue;
        }
        if (e != End::Done) return e == End::Damaged ? (*why = "Files disappeared from the folder of this game.", End::Failed) : e;
        {
            Guard hold(E().lock);
            j.stage = kPlaced;
        }
        Save(j);
        Log(j.spec.id + " " + j.spec.version + ": in place");
        return End::Done;
    }
}

// CANCEL: what this download put on the disk goes, and nothing else.
void Clean(Job& j) {
    for (int f = 0; f < (int)j.spec.files.size(); ++f) {
        DeleteFileW(TempPath(j, f).c_str());
        if (j.placed[f] == 2 && j.stage != kPlaced) DeleteFileW(FinalPath(j, f).c_str());
        for (std::wstring dir = FinalPath(j, f); (dir = dir.substr(0, dir.find_last_of(L'\\'))).size() > j.base.size();)
            RemoveDirectoryW(dir.c_str());  // only when it is empty
    }
    DeleteJobFile(j);
    Log(j.spec.id + ": cancelled, its files are deleted");
}

JobPtr Find(const std::string& id) {  // under the lock
    for (const auto& j : E().jobs)
        if (j->spec.id == id && !j->cancelled) return j;
    return nullptr;
}

// Another TwoFly window that downloads has the same name, wherever the games go. Kept until this TwoFly ends.
bool Own() {
    HANDLE h = CreateMutexW(nullptr, FALSE, (L"Local\\TwoFly-download-" + KeyOf(JobDir())).c_str());
    if (h && GetLastError() == ERROR_ALREADY_EXISTS) return CloseHandle(h), false;
    return true;
}

void Manage() {
    Engine& e = E();
    if (!e.mine) {
        Log("another TwoFly window does the downloads");
        while (!Own()) Sleep(2000);
        LoadJobs();
        {
            Guard hold(e.lock);
            e.mine = true;
        }
        Notify();
    }
    for (;;) {
        JobPtr job;
        bool clean = false;
        {
            std::unique_lock<std::mutex> hold(e.lock);
            e.wake.wait(hold, [&] {
                job.reset();
                if (e.closing || e.held) return false;
                for (const auto& j : e.jobs) {
                    if (j->cancelled) return job = j, clean = true;
                    if (!j->paused && !j->failed && j->stage != kPlaced && e.link.ok() && (!job || j->order < job->order)) job = j;
                }
                return job != nullptr;
            });
            if (!clean) {
                job->stop = false;
                job->text.clear();
                job->samples.clear();
                e.current = job;
            }
        }
        if (clean) {
            Clean(*job);
        } else {
            Notify();
            std::string why;
            const End end = Work(*job, &why);
            Guard hold(e.lock);
            e.current.reset();
            e.wake.notify_all();
            job->checking = false;
            if (end == End::Failed && !job->cancelled && !job->paused) {
                job->failed = true;
                job->text = why;
                Log(job->spec.id + ": stopped: " + why);
            }
        }
        if (clean) {
            JobPtr again;
            {
                Guard hold(e.lock);
                e.jobs.erase(std::remove(e.jobs.begin(), e.jobs.end(), job), e.jobs.end());
                again = Find(job->spec.id);
            }
            if (again) Save(*again);  // DOWNLOAD was pressed again already, and its file had the same name
        }
        Notify();
    }
}

std::wstring NameOf(const Spec& s) {
    const games::Profile* p = ProfileOf(s);
    return p ? p->name : util::W(s.title);
}

}  // namespace

// ---------------------------------------------------------------- public

bool ParseLink(const std::string& text, Link* out) {
    size_t p = text.find("https://");
    const bool local = p == std::string::npos && Testing() && (p = text.find("http://127.0.0.1:")) != std::string::npos;
    if (p == std::string::npos) return false;
    size_t e = p;
    while (e < text.size() && (unsigned char)text[e] > 32 && !strchr("\"'<>", text[e])) ++e;
    const std::string link = text.substr(p, e - p);
    const size_t host = link.find("//") + 2, slash = link.find_first_of("/#", host);
    if (slash == std::string::npos) return false;
    std::string name = link.substr(host, slash - host), rest = link.substr(slash);
    for (auto& c : name) c = (char)tolower((unsigned char)c);
    if (name.empty() || name.size() > 200 || (!local && name.find('.') == std::string::npos) ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-:") != std::string::npos)
        return false;
    const size_t mark = rest[0] == '/' ? 1 : 0;
    if (rest.size() < mark + 2 || rest[mark] != '#') return false;
    const std::string code = rest.substr(mark + 1);
    if (code.size() < 8 || code.size() > 256 ||
        code.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._~+/=-") != std::string::npos)
        return false;
    out->base = link.substr(0, host) + name;
    out->code = code;
    return true;
}

Answer FetchList(const Link& link, std::vector<Spec>* out) {
    out->clear();
    std::string body;
    net::Client client(L"TwoFly", 10000, 10000, 15000);
    const net::Answer a = client.Get(util::W(link.base + "/list.json"), Headers(link), false, true, [&](const char* p, size_t n, uint64_t) {
        if (body.size() + n > kMaxList) return false;
        body.append(p, n);
        return true;
    });
    Answer r;
    if (a.status == 404 || a.status == 401 || a.status == 403) r = Answer::Refused;
    else if (!a.status || a.status == 429 || a.status >= 500 || (a.status == 200 && !a.whole && body.size() < kMaxList / 2)) r = Answer::Offline;
    else r = a.status == 200 && a.whole && ParseList(body, out) ? Answer::Ok : Answer::Bad;
    Log(r == Answer::Ok        ? "the list has " + std::to_string(out->size()) + " game(s)"
        : r == Answer::Refused ? "the link does not work"
        : r == Answer::Offline ? "no connection for the list"
                               : "the list cannot be used (answer " + std::to_string(a.status) + ")");
    return r;
}

void HideSavedLink() {
    const Link link = SavedLink();
    if (link.ok()) HideLink(link);
}

bool NoteIsKept(const std::string& note) {
    Link given;
    return !ParseLink(note, &given) || Kept(given);
}

void SaveGivenLink() {
    Link given;
    if (!ParseLink(update::ExeNote(), &given) || Kept(given)) return;
    util::IniSet(L"twofly.ini", L"downloads", L"link", util::W(given.base + "/#" + given.code));
    Link now;  // read back: only what is really there counts
    if (!ParseLink(OwnLink(), &now) || now.base != given.base || now.code != given.code)
        return Log("the link that came with TwoFly cannot be saved in the settings: it stays in TwoFly.exe");
    util::IniSet(L"twofly.ini", L"downloads", L"linkfrom", L"exe");
    Log("the link that came with TwoFly is in the settings now");
}

void Start(HWND wnd, UINT msg, const std::wstring& folder) {
    Engine& e = E();
    e.wnd = wnd;
    e.msg = msg;
    e.games = folder + L"\\Games";
    e.ownFolders = !location::Folder().empty();
    e.link = SavedLink();
    if (Testing()) {
        Link test;
        if (ParseLink(util::N(Env(L"TWOFLY_TEST_LINK")), &test)) {
            HideLink(test);
            e.link = test;
            e.keepLink = false;
        }
        SetEnvironmentVariableW(L"TWOFLY_TEST_LINK", nullptr);  // not for the programs that TwoFly starts
    }
    if (e.link.ok()) e.state = ListState::Asking;
    SHCreateDirectoryExW(nullptr, JobDir().c_str(), nullptr);
    e.mine = Own();
    if (e.mine) LoadJobs();
    Refresh();
    std::thread(Manage).detach();
}

Link Current() {
    {
        Guard hold(E().lock);
        if (E().link.ok()) return E().link;
    }
    return SavedLink();
}

ListState List() {
    Guard hold(E().lock);
    return E().state;
}

bool HasLink() {
    Guard hold(E().lock);
    return E().link.ok();
}

void SetLink(const Link& link, const std::vector<Spec>& list) {
    HideLink(link);
    Engine& e = E();
    bool keep;
    {
        Guard hold(e.lock);
        e.link = link;
        ++e.linkNo;
        e.asking = false;
        e.list = list;
        e.state = ListState::Ok;
        for (const auto& j : e.jobs) j->failed = false;  // it may work now
        keep = e.keepLink;
    }
    if (keep) {
        util::IniDeleteKey(L"twofly.ini", L"downloads", L"linkfrom");
        util::IniSet(L"twofly.ini", L"downloads", L"link", util::W(link.base + "/#" + link.code));
    }
    Log("a link was saved");
    e.wake.notify_all();
}

void RemoveLink() {
    Engine& e = E();
    std::vector<JobPtr> dropped;
    {
        Guard hold(e.lock);
        e.link = Link();
        ++e.linkNo;
        e.asking = false;
        e.list.clear();
        e.state = ListState::None;
        for (const auto& j : e.jobs)
            if (j->stage != kPlaced && !j->cancelled) j->cancelled = true, j->stop = true, dropped.push_back(j);
    }
    Link given;
    if (ParseLink(update::ExeNote(), &given) || FromExe()) util::IniSet(L"twofly.ini", L"downloads", L"link", util::W(kNoLink));
    else util::IniDeleteKey(L"twofly.ini", L"downloads", L"link");
    util::IniDeleteKey(L"twofly.ini", L"downloads", L"linkfrom");
    for (const auto& j : dropped) Save(*j);
    Log("the link was removed");
    e.wake.notify_all();
}

void Refresh() {
    Engine& e = E();
    Link link;
    unsigned no;
    {
        Guard hold(e.lock);
        if (!e.link.ok() || e.asking) return;
        e.asking = true;
        link = e.link;
        no = e.linkNo;
    }
    std::thread([link, no] {
        std::vector<Spec> list;
        const Answer a = FetchList(link, &list);
        Engine& e = E();
        {
            Guard hold(e.lock);
            if (no != e.linkNo) return;
            e.asking = false;
            if (a == Answer::Ok) e.list = list;
            if (a == Answer::Refused) e.list.clear();
            // Without a connection the last known list stays.
            if (a != Answer::Offline || e.state != ListState::Ok)
                e.state = a == Answer::Ok ? ListState::Ok : a == Answer::Refused ? ListState::Refused
                          : a == Answer::Offline ? ListState::Offline : ListState::Bad;
        }
        e.wake.notify_all();
        Notify();
    }).detach();
}

std::vector<Item> Items() {
    std::vector<Item> out;
    Engine& e = E();
    Guard hold(e.lock);
    const ULONGLONG now = GetTickCount64();
    const std::wstring base = Base();
    auto add = [&](const Spec& s, const Job* j) {
        Item it;
        it.id = s.id;
        it.version = s.version;
        it.name = NameOf(s);
        it.profile = ProfileOf(s);
        it.exe = FinalPath(s, MainExe(s), j ? j->base : base);
        it.size = s.size;
        if (!j) return out.push_back(it);
        it.done = std::min<uint64_t>(j->done + j->flight, s.size);
        it.percent = (int)(it.done * 100 / s.size);
        const bool running = e.current.get() == j;
        if (j->stage == kPlaced) it.state = State::Placed;
        else if (j->paused) it.state = State::Paused;
        else if (j->failed) it.state = State::Failed, it.text = j->text;
        else if (!running) {
            it.state = State::Waiting;
            if (e.held) it.text = "the move of your games";
            else if (e.current) it.text = util::N(NameOf(e.current->spec));
        } else if (j->checking) {
            it.state = State::Checking;
            it.percent = j->checkTotal ? (int)(j->checkDone * 100 / j->checkTotal) : 0;
        } else {
            it.state = j->done < s.size && (j->fails > 0 || (j->lastData && now - j->lastData > 10000)) ? State::Offline : State::Loading;
        }
        if (it.state == State::Loading) {  // the speed of the last 15 seconds
            auto& q = const_cast<Job*>(j)->samples;
            if (q.empty() || now - q.back().first >= 400) q.push_back({now, j->received});
            while (q.size() > 2 && now - q.front().first > 15000) q.pop_front();
            const ULONGLONG ms = q.back().first - q.front().first;
            const uint64_t bytes = q.back().second - q.front().second;
            if (ms >= 3000 && bytes) it.secondsLeft = (int)std::min(360000.0, (double)(s.size - it.done) * ms / 1000.0 / (double)bytes);
        }
        out.push_back(it);
    };
    for (const auto& j : e.jobs)
        if (!j->cancelled) add(j->spec, j.get());
    for (const auto& s : e.list)
        if (!Find(s.id)) add(s, nullptr);
    std::stable_sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
    return out;
}

bool Active() {
    Guard hold(E().lock);
    return E().current != nullptr;
}

bool Unfinished() {
    Guard hold(E().lock);
    return std::any_of(E().jobs.begin(), E().jobs.end(), [](const JobPtr& j) { return !j->cancelled && j->stage != kPlaced; });
}

bool Get(const std::string& id) {
    Engine& e = E();
    JobPtr job;
    {
        Guard hold(e.lock);
        if (!e.mine) return false;
        job = Find(id);
        if (job) {
            job->paused = job->failed = false;
            job->missing = 0;
        } else {
            for (const auto& s : e.list)
                if (s.id == id) {
                    job = std::make_shared<Job>();
                    job->spec = s;
                    job->base = Base();
                    job->Fresh();
                    for (const auto& j : e.jobs) job->order = std::max(job->order, j->order + 1);
                }
            if (!job) return true;
            e.jobs.push_back(job);  // behind one of the same game that is still being cancelled: Manage does that first
        }
    }
    Log(id + ": asked for");
    Save(*job);
    e.wake.notify_all();
    return true;
}

void Pause(const std::string& id) {
    JobPtr job;
    {
        Guard hold(E().lock);
        job = Find(id);
        if (!job || job->stage != kFetching) return;
        job->paused = job->stop = true;
    }
    Log(id + ": paused");
    Save(*job);
    E().wake.notify_all();
}

void Cancel(const std::string& id) {
    JobPtr job;
    {
        Guard hold(E().lock);
        job = Find(id);
        if (!job || job->stage == kPlaced) return;
        job->cancelled = job->stop = true;
    }
    Save(*job);  // when TwoFly closes now, the next start cleans up
    E().wake.notify_all();
}

void Forget(const std::string& id) {
    JobPtr job;
    {
        Guard hold(E().lock);
        job = Find(id);
        if (!job || job->stage != kPlaced) return;
        E().jobs.erase(std::remove(E().jobs.begin(), E().jobs.end(), job), E().jobs.end());
    }
    DeleteJobFile(*job);
}

void Hold(bool on) {
    Engine& e = E();
    {
        std::unique_lock<std::mutex> hold(e.lock);
        e.held = on;
        if (on && e.current) {
            e.current->stop = true;
            e.wake.notify_all();
            e.wake.wait_for(hold, std::chrono::seconds(60), [&] { return !e.current; });
        }
    }
    e.wake.notify_all();
    Notify();
}

bool Mine() {
    Guard hold(E().lock);
    return E().mine;
}

std::wstring TopFolder(const Spec& s) {
    const std::string p = OwnFolder(s) + s.files[0].path;
    return util::W(p.substr(0, p.find('/')));
}

std::vector<std::pair<std::wstring, std::wstring>> Unfinished(const std::wstring& base) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    Guard hold(E().lock);
    for (const auto& j : E().jobs)
        if (_wcsicmp(j->base.c_str(), base.c_str()) == 0) out.push_back({TopFolder(j->spec), NameOf(j->spec)});
    return out;
}

void Moved(const std::wstring& from, const std::wstring& to, const std::wstring& folder) {
    Engine& e = E();
    Guard one(e.saving);
    for (const auto& j : JobsOf(from)) {
        if (_wcsicmp(TopFolder(j->spec).c_str(), folder.c_str()) != 0) continue;
        MoveFileExW(JobPath(*j).c_str(), JobPath(j->spec.id, to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        Log(j->spec.id + ": goes on in " + util::N(to));
        Guard hold(e.lock);
        for (const auto& x : e.jobs)
            if (x->spec.id == j->spec.id && _wcsicmp(x->base.c_str(), from.c_str()) == 0) x->base = to;
    }
}

bool Offers(const games::Game& g, Offer* out) {
    Engine& e = E();
    Guard hold(e.lock);
    if (!g.profile || g.plain != games::Plain::No || !e.link.ok() || e.state != ListState::Ok) return false;
    for (const auto& s : e.list) {
        const int exe = MainExe(s);
        if (ProfileOf(s) != g.profile || _wcsicmp(Leaf(s.files[exe].path).c_str(), g.file.c_str()) != 0) continue;
        out->id = s.id;
        out->files.clear();
        for (const auto& f : s.files) out->files.push_back(FinalPath(s, (int)(&f - &s.files[0]), L"").substr(1));
        out->exe = out->files[exe];
        return true;
    }
    return false;
}

void Stop() {
    std::unique_lock<std::mutex> hold(E().lock);
    E().closing = true;
    if (!E().current) return;
    E().current->stop = true;
    E().wake.notify_all();
    E().wake.wait_for(hold, std::chrono::milliseconds(1500), [] { return !E().current; });
}

}  // namespace download
