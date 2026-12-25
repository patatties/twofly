#include "deletegame.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "cloud.h"
#include "files.h"
#include "gamesmac.h"
#include "gameupdate.h"
#include "location.h"
#include "mac.h"
#include "modfolder.h"
#include "net.h"
#include "util.h"

namespace deletegame {

namespace {

using namespace files;

void Log(const std::string& s) { util::Log("delete: " + s); }

std::wstring TestEnv(const wchar_t* name) {
    wchar_t mode[8] = L"", buf[256];
    if (!GetEnvironmentVariableW(L"TWOFLY_TESTMODE", mode, 8) || wcscmp(mode, L"1") != 0) return {};
    const DWORD n = GetEnvironmentVariableW(name, buf, 256);
    return n && n < 256 ? std::wstring(buf, n) : std::wstring();
}

// Background tests: TWOFLY_TEST_FAILAT=<step> fails there, once; "!<step>" ends TwoFly there as if it was killed. Steps:
// delete-begin (nothing is gone yet), delete-exe (the exe is), delete-file (the first other file is), and
// delete-fail (that one is in use after all).
bool Step(const wchar_t* name) {
    static bool failed = false;
    const std::wstring at = TestEnv(L"TWOFLY_TEST_FAILAT");
    if (at == std::wstring(L"!") + name) TerminateProcess(GetCurrentProcess(), 99);
    return at != name || std::exchange(failed, true);
}

std::vector<std::wstring> Roots(const std::wstring& folder) {
    std::vector<std::wstring> roots = {Full(folder), Full(folder + L"\\Games")};
    for (const auto& r : location::Folders()) roots.push_back(Full(r));
    return roots;
}

// ---------------------------------------------------------------- what belongs to the game

struct Here {
    std::wstring name;
    File file;
    DWORD attr;
    bool link;
};
std::vector<Here> List(const std::wstring& dir) {
    std::vector<Here> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Long(dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        out.push_back({n, {dir + L"\\" + n, ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow,
                           ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime}, fd.dwFileAttributes, IsLink(fd)});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

bool IsDirLink(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Long(dir).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return IsLink(fd);
}
// No folder between root and this file is a link: the file is really in there.
bool Direct(const std::wstring& path, const std::wstring& root) {
    for (std::wstring d = Parent(path); Under(d, root); d = Parent(d))
        if (IsDirLink(d)) return false;
    return Under(path, root);
}

std::wstring Stem(const std::wstring& exe) {
    const std::wstring n = Leaf(exe);
    return n.substr(0, n.find_last_of(L'.'));
}

// "Game.exe.old", "Game.bin.001.twofly.tmp", "Game.exe.4120.zho-old": the name of the file that it was left behind of (one of
// these; none = it is no leftover).
std::vector<std::wstring> LeftoverOf(const std::wstring& name) {
    for (const wchar_t* s : {L".old", L".new", L".twofly.tmp", L".twofly-move.tmp", L".twofly-old", L".twofly-new", L".zho-old", L".zho-new",
                             L".dronline-old", L".dronline-new", L".gta2online-old", L".gta2online-new"}) {
        const size_t n = wcslen(s);
        if (name.size() <= n || !Same(name.substr(name.size() - n), s)) continue;
        const std::wstring base = name.substr(0, name.size() - n);
        const size_t dot = base.find_last_of(L'.');
        const bool number = dot != std::wstring::npos && dot + 1 < base.size() && base.find_first_not_of(L"0123456789", dot + 1) == std::wstring::npos;
        return number ? std::vector<std::wstring>{base, base.substr(0, dot)} : std::vector<std::wstring>{base};
    }
    return {};
}

// This file is of the game with this exe: the exe, a part, or a leftover of those.
bool OfExe(const std::wstring& name, const std::wstring& exe) {
    const std::wstring stem = Stem(exe);
    auto own = [&](const std::wstring& n) { return Same(n, Leaf(exe)) || games::IsPart(n, stem); };
    if (own(name) || Same(name, stem + L".old.exe") || Same(name, stem + L".new.exe")) return true;
    const auto bases = LeftoverOf(name);
    return std::any_of(bases.begin(), bases.end(), own);
}

// The files of the game by name: the exe, its parts, what the list names, and their leftovers.
void ByName(Plan* p) {
    std::vector<std::wstring> named;  // full paths
    if (p->again) {
        // The folder may have another name here than on the list, but below it everything has to be in the same place.
        const std::wstring rel = p->exe.substr(p->folder.empty() ? p->root.size() + 1 : p->folder.size() + 1);
        const size_t cut = p->offer.exe.find(L'\\') + 1;  // npos + 1 = 0
        for (const auto& f : p->offer.files) {
            const std::wstring r = f.substr(std::min(cut, f.size()));
            if (!Inside(r) || !Same(p->offer.exe.substr(cut), rel)) continue;
            // A loose exe has other games around it: only what carries its name.
            if (p->folder.empty() && (r.find(L'\\') != std::wstring::npos || !Same(r.substr(0, Stem(p->exe).size() + 1), Stem(p->exe) + L"."))) continue;
            named.push_back((p->folder.empty() ? p->root : p->folder) + L"\\" + r);
        }
    }
    std::vector<std::wstring> dirs = {Parent(p->exe)};
    for (const auto& n : named)
        if (std::none_of(dirs.begin(), dirs.end(), [&](const std::wstring& d) { return Same(d, Parent(n)); })) dirs.push_back(Parent(n));
    for (const auto& dir : dirs) {
        if (!Direct(dir + L"\\x", p->root)) continue;
        for (const auto& h : List(dir)) {
            if (h.attr & FILE_ATTRIBUTE_DIRECTORY) continue;
            bool mine = Same(dir, dirs[0]) && OfExe(h.name, p->exe);
            auto bases = LeftoverOf(h.name);
            bases.push_back(h.name);
            for (const auto& n : named)
                for (const auto& b : bases) mine = mine || (Same(Parent(n), dir) && Same(Leaf(n), b));
            if (!mine || std::any_of(p->others.begin(), p->others.end(), [&](const std::wstring& o) { return Same(Parent(o), dir) && OfExe(h.name, o); })) continue;
            p->files.push_back(h.file);
            p->online = p->online || (h.attr & kNotHere);
        }
    }
}

// Every file in the folder. Links are listed, not followed. false: something in it is not of this game.
bool Everything(const std::wstring& dir, Plan* p) {
    for (const auto& h : List(dir)) {
        if ((h.attr & FILE_ATTRIBUTE_DIRECTORY) && !h.link) {
            if (!Everything(h.file.path, p)) return false;
            continue;
        }
        if (IsExe(h.name) && games::LeftOutExe(h.name)) return false;
        p->files.push_back(h.file);
        p->online = p->online || (h.attr & kNotHere);
    }
    return true;
}

// Fills in the files, from what is on the disk now.
void Collect(Plan* p) {
    p->files.clear();
    p->bytes = 0;
    p->whole = p->online = false;
    p->shown = p->exe;
    if (!p->again && !p->folder.empty()) {
        // The highest folder that holds this game only (and all of it, when it is an original game folder).
        const std::wstring self = Full(util::ExeDir()), saves = Full(games::MyGames()), own = p->game.root.empty() ? Parent(p->exe) : Full(p->game.root);
        std::vector<std::wstring> up;
        for (std::wstring d = own; Under(d, p->root); d = Parent(d)) up.push_back(d);
        for (auto d = up.rbegin(); d != up.rend() && !p->whole; ++d) {
            auto holds = [&](const std::wstring& x) { return Same(x, *d) || Under(x, *d); };
            if (holds(self) || holds(saves) || std::any_of(p->others.begin(), p->others.end(), holds) || std::any_of(p->roots.begin(), p->roots.end(), holds)) continue;
            p->files.clear();
            p->online = false;
            p->whole = Everything(*d, p);
            if (p->whole) p->shown = *d;
        }
        if (!p->whole) p->files.clear(), p->online = false;
    }
    if (!p->whole) ByName(p);
    if (p->again && !p->folder.empty() && std::none_of(p->others.begin(), p->others.end(), [&](const std::wstring& o) { return Under(o, p->folder); }))
        p->shown = p->folder;
    std::stable_sort(p->files.begin(), p->files.end(), [&](const File& a, const File& b) { return Same(a.path, p->exe) && !Same(b.path, p->exe); });
    for (const auto& f : p->files) p->bytes += f.size;
}

// ---------------------------------------------------------------- one file

HANDLE Open(const std::wstring& path) {  // never fetches a file that is only online, and opens a link itself
    return CreateFileW(Long(path).c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

bool Unchanged(HANDLE h, const File& f) {
    BY_HANDLE_FILE_INFORMATION i;
    return GetFileInformationByHandle(h, &i) && (((uint64_t)i.nFileSizeHigh << 32) | i.nFileSizeLow) == f.size &&
           (((uint64_t)i.ftLastWriteTime.dwHighDateTime << 32) | i.ftLastWriteTime.dwLowDateTime) == f.time;
}

// Deletes this name of the file (another hard link of it stays as it is, also its read-only mark), and closes the handle.
DWORD Drop(HANDLE h, const std::wstring& path) {
    struct { DWORD flags; } how{0x1 | 0x2 | 0x4 | 0x10};  // delete, the name goes at once, not a program that runs, also read-only
    if (SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)21 /* FileDispositionInfoEx */, &how, sizeof how)) return CloseHandle(h), 0;
    CloseHandle(h);
    const DWORD attr = Attr(path);  // an older Windows, a disk that is not NTFS, or Wine
    if (attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(path).c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
    if (DeleteFileW(Long(path).c_str())) return 0;
    const DWORD error = GetLastError();
    if (attr & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(path).c_str(), attr);
    return error;
}

std::string Cannot(const std::wstring& path, DWORD e) { return util::N(Leaf(path)) + " cannot be deleted now. " + Reason(e); }

// ---------------------------------------------------------------- what still has to go, on the disk

struct Job {
    bool bin = false;
    std::wstring root, folder, exe, title, macRoot;
    std::string macId;
    std::vector<File> files;  // the exe first
};

std::wstring JobPath() { return util::DataDir() + L"\\delete-" + PcName() + L".job"; }
constexpr char kHeader[] = "twofly-delete 1";

bool Save(const Job& j) {
    std::string t = std::string(kHeader) + "\nbin\t" + (j.bin ? "1" : "0") + "\nroot\t" + util::N(j.root) + "\nfolder\t" + util::N(j.folder) + "\nexe\t" +
                    util::N(j.exe) + "\ntitle\t" + util::N(j.title) + "\nmacroot\t" + util::N(j.macRoot) + "\nmac\t" + j.macId + "\n";
    for (const auto& f : j.files) t += "file\t" + std::to_string(f.size) + "\t" + std::to_string(f.time) + "\t" + util::N(f.path) + "\n";
    t += "end\n";
    const std::wstring path = JobPath(), fresh = path + L".new";
    HANDLE h = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr) && n == t.size() && FlushFileBuffers(h);
    CloseHandle(h);
    return ok && !Try([&] { return MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); });
}

bool Load(Job* j) {
    const std::string text = util::ReadFile(JobPath());
    bool first = true, ended = false;
    for (size_t p = 0; p < text.size();) {
        const size_t e = text.find('\n', p);
        if (e == std::string::npos) break;
        const std::string line = text.substr(p, e - p);
        p = e + 1;
        if (std::exchange(first, false) && line != kHeader) return false;
        if (line == "end") ended = true;
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const std::string key = line.substr(0, tab), v = line.substr(tab + 1);
        if (key == "bin") j->bin = v == "1";
        else if (key == "root") j->root = util::W(v);
        else if (key == "folder") j->folder = util::W(v);
        else if (key == "exe") j->exe = util::W(v);
        else if (key == "title") j->title = util::W(v);
        else if (key == "macroot") j->macRoot = util::W(v);
        else if (key == "mac") j->macId = v;
        else if (key == "file") {
            const size_t a = v.find('\t'), b = v.find('\t', a + 1);
            if (a == std::string::npos || b == std::string::npos) return false;
            File f{util::W(v.substr(b + 1)), strtoull(v.c_str(), nullptr, 10), strtoull(v.c_str() + a + 1, nullptr, 10)};
            if (!Under(f.path, j->root) || !Inside(f.path.substr(j->root.size() + (j->root.back() == L'\\' ? 0 : 1)))) return false;
            j->files.push_back(f);
        }
    }
    return ended && !j->exe.empty() && !j->files.empty();
}

void DeleteJob() {
    DeleteFileW(JobPath().c_str());
    DeleteFileW((JobPath() + L".new").c_str());
}

// One delete at a time, also of another TwoFly window with the same settings.
class Own {
public:
    explicit Own(DWORD ms) : h_(CreateMutexW(nullptr, FALSE, (L"Local\\TwoFly-delete-" + util::W(net::ShaHex(util::N(Low(JobPath()))).substr(0, 16))).c_str())) {
        const DWORD r = h_ ? WaitForSingleObject(h_, ms) : WAIT_FAILED;
        ok = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
    }
    ~Own() {
        if (ok) ReleaseMutex(h_);
        if (h_) CloseHandle(h_);
    }
    bool ok;

private:
    HANDLE h_;
};

// The folders of the files, from the deepest up to the game's own one, as far as they are empty.
void DeleteFolders(const Job& j) {
    if (j.folder.empty()) return;
    std::vector<std::wstring> dirs;
    for (const auto& f : j.files)
        for (std::wstring d = Parent(f.path); Same(d, j.folder) || Under(d, j.folder); d = Parent(d))
            if (std::none_of(dirs.begin(), dirs.end(), [&](const std::wstring& x) { return Same(x, d); })) dirs.push_back(d);
    std::sort(dirs.begin(), dirs.end(), [](const std::wstring& a, const std::wstring& b) { return a.size() > b.size(); });
    for (const auto& d : dirs) {
        if (!Under(d, j.root) || IsDirLink(d)) continue;
        const DWORD e = Try([&] { return RemoveDirectoryW(Long(d).c_str()); }, 8);
        if (e && e != ERROR_DIR_NOT_EMPTY && e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND)
            Log("the empty folder " + util::N(d) + " stays (error " + std::to_string(e) + ")");
    }
}

// The game is gone, and so is what TwoFly kept about this copy. Favorites and settings stay.
Result Done(const Job& j) {
    DeleteFolders(j);
    if (!j.macId.empty()) gamesmac::RemoveApp(j.macRoot, j.macId);
    gameupdate::Forget(j.exe);
    DeleteJob();
    Log(util::N(j.title) + (j.bin ? " is in the Recycle Bin" : " is deleted"));
    Result r;
    r.othersStay = !j.folder.empty() && Exists(j.folder) && !List(j.folder).empty();
    return r;
}

}  // namespace

// ---------------------------------------------------------------- public

Plan Look(const games::Game& g, const std::vector<games::Game>& cards, const std::wstring& folder) {
    Plan p;
    p.game = g;
    p.exe = Full(g.exe);
    p.roots = Roots(folder);
    for (const auto& c : cards)
        if (!Same(Full(c.exe), p.exe)) p.others.push_back(Full(c.exe));
    for (const auto& r : p.roots)
        if (Under(p.exe, r) && r.size() > p.root.size()) p.root = r;
    if (p.root.empty()) return p.refuse = "It is not in your games folders.", p;
    if (OfWindows(p.exe)) return p.refuse = "Its folder belongs to Windows.", p;
    if (Under(p.exe, Full(games::MyGames()))) return p.refuse = "It is between your saves.", p;
    if (!Direct(p.exe, p.root)) return p.refuse = "Its folder is a link to another place: TwoFly leaves that alone.", p;
    if (p.root.back() == L'\\') p.root.pop_back();  // "D:"
    const std::wstring rel = p.exe.substr(p.root.size() + 1);
    if (rel.find(L'\\') != std::wstring::npos) p.folder = p.root + L"\\" + rel.substr(0, rel.find(L'\\'));
    for (const auto& d : download::Unfinished(p.root))
        if (!p.folder.empty() && Same(d.first, Leaf(p.folder))) return p.refuse = "A download in its folder is not finished.", p;
    p.again = download::Offers(g, &p.offer);
    if (mac::Enabled())
        for (const auto& m : gamesmac::Scan(folder))
            if (m.error.empty() && Same(m.exe, p.exe)) p.macId = m.id, p.macRoot = folder;
    Collect(&p);
    if (p.files.empty() || !Same(p.files[0].path, p.exe)) p.refuse = "Its files are not there now.";
    return p;
}

Result Rest(const std::vector<std::wstring>& roots, bool wait) {
    Own own(wait ? 5000 : 0);
    Job j;
    if (!own.ok || !Exists(JobPath())) return {};
    const bool read = Load(&j);
    const bool known = read && std::any_of(roots.begin(), roots.end(), [&](const std::wstring& r) { return Same(Full(j.root + L"\\"), r); });
    if (known && !Exists(j.root + L"\\")) return {};  // its disk is away
    if (!known || Exists(j.exe)) {            // not begun, or the game is back
        Log(!read ? "the saved delete cannot be read: nothing is deleted" : "the rest of " + util::N(j.title) + " stays: " + (known ? "the game is there" : "its folder is not one of your games folders now"));
        DeleteJob();
        return {};
    }
    for (const auto& d : download::Unfinished(j.root))
        if (Same(d.first, Leaf(j.folder))) return {};  // it is being downloaded again, and may use what is there
    Log("going on with " + util::N(j.title));
    Result r;
    for (const auto& f : j.files) {
        Info now;
        if (!Stat(f.path, &now) || now.size != f.size || now.time != f.time || !Direct(f.path, j.root)) continue;
        DWORD e = 0;
        if (j.bin) {
            std::wstring in;
            if (cloud::Recycle(f.path, &in) != cloud::Binned::Yes) e = ERROR_SHARING_VIOLATION;
            else Log("in the bin: " + util::N(in));
        } else {
            HANDLE h = INVALID_HANDLE_VALUE;
            e = Try([&] { return (h = Open(f.path)) != INVALID_HANDLE_VALUE; }, wait ? 8 : 2);
            if (!e) e = Drop(h, f.path);
        }
        if (!e) continue;
        r.state = Result::kHalf;
        if (r.text.empty()) r.text = Cannot(f.path, e);
        Log(util::N(f.path) + " stays (error " + std::to_string(e) + ")");
    }
    return r.state == Result::kHalf ? r : Done(j);
}

void Recover(const std::wstring& folder) {
    if (Exists(JobPath())) Rest(Roots(folder), false);
}

Result Run(const Plan& plan) {
    auto kept = [&](Result::State state, const std::string& why) {
        Log(util::N(plan.game.name) + " stays: " + why);
        Result r;
        r.state = state;
        r.text = why;
        return r;
    };
    const Result before = Rest(plan.roots, true);  // of an earlier one
    if (before.state == Result::kHalf) return kept(Result::kKept, "The rest of the last one has to go first: " + before.text);
    Own own(5000);
    if (!own.ok) return kept(Result::kKept, "Another TwoFly window is deleting a game. Try again in a moment.");
    if (const int ms = _wtoi(TestEnv(L"TWOFLY_TEST_DELETEWAIT").c_str())) Sleep(ms);

    // What the question was about, and nothing else.
    Plan now = plan;
    if (!Direct(plan.exe, plan.root)) return kept(Result::kKept, "Its folder has changed since you were asked.");
    Collect(&now);
    if (now.files != plan.files || now.whole != plan.whole) return kept(Result::kKept, "Its files have changed since you were asked. Nothing is deleted: try again.");
    if (!plan.again && plan.online) return kept(Result::kNoBin, "Some of its files are only online in OneDrive.");

    // All of them must be free before the first one goes.
    struct Handles : std::vector<HANDLE> {
        ~Handles() {
            for (HANDLE h : *this)
                if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    } open;
    for (const auto& f : plan.files) {
        HANDLE h = INVALID_HANDLE_VALUE;
        const DWORD e = Try([&] { return (h = Open(f.path)) != INVALID_HANDLE_VALUE; }, 12);
        if (e) return kept(Result::kKept, Cannot(f.path, e));
        const bool same = Unchanged(h, f);
        if (plan.again) open.push_back(h);
        else CloseHandle(h);  // the shell opens it itself
        if (!same) return kept(Result::kKept, util::N(Leaf(f.path)) + " has changed since you were asked. Nothing is deleted: try again.");
    }

    Job j{!plan.again, plan.root, plan.folder, plan.exe, plan.game.name, plan.macRoot, plan.macId, plan.files};
    Log(util::N(plan.game.name) + ", " + (plan.whole ? util::N(plan.shown) + " as a whole, " : "") + std::to_string(plan.files.size()) + " file(s), " +
        util::Gb(plan.bytes) + (plan.again ? ", for good" : ", to the Recycle Bin"));
    const size_t nobin = _wtoi(TestEnv(L"TWOFLY_TEST_NOBIN").c_str());
    const std::string full = "The Recycle Bin cannot take it.";
    if (plan.whole) {  // in one step
        std::wstring in;
        const cloud::Binned b = nobin ? cloud::Binned::NoBin : cloud::Recycle(plan.shown, &in);
        if (b == cloud::Binned::NoBin) return kept(Result::kNoBin, full);
        if (b == cloud::Binned::Failed) return kept(Result::kKept, "Windows cannot move it to the Recycle Bin now. Is something of it still open?");
        Log("in the bin: " + util::N(in));
        modfolder::Forget(plan.shown);
        j.folder.clear();
        return Done(j);
    }
    if (!Save(j)) return kept(Result::kKept, "TwoFly cannot write in My Games\\TwoFly.");
    Step(L"delete-begin");
    Result r;
    std::vector<std::pair<std::wstring, std::wstring>> binned;  // in the bin, and where it was
    for (size_t i = 0; i < plan.files.size(); ++i) {
        const std::wstring& path = plan.files[i].path;
        std::string why;
        if (plan.again) {
            const HANDLE h = std::exchange(open[i], INVALID_HANDLE_VALUE);
            const bool fail = i && !Step(L"delete-fail");
            const DWORD e = fail ? CloseHandle(h), ERROR_SHARING_VIOLATION : Drop(h, path);
            if (e) why = Cannot(path, e);
        } else {
            std::wstring in;
            const cloud::Binned b = nobin && i + 1 >= nobin ? cloud::Binned::NoBin : cloud::Recycle(path, &in);
            if (b == cloud::Binned::Yes) {
                Log("in the bin: " + util::N(in));
                binned.push_back({in, path});
            } else if (b == cloud::Binned::NoBin) {  // all or nothing: back with what went before, the exe last
                bool back = true;
                for (auto x = binned.rbegin(); x != binned.rend(); ++x) back = cloud::Restore(x->first, x->second) && back;
                if (back) DeleteJob();
                else Log("not everything could be put back");
                return kept(Result::kNoBin, full);
            } else {
                why = util::N(Leaf(path)) + " cannot be moved to the Recycle Bin now. Is it still open?";
            }
        }
        if (!why.empty()) {
            Log(why);
            if (!i) return DeleteJob(), kept(Result::kKept, why);
            if (r.text.empty()) r.text = why;
            r.state = Result::kHalf;
        }
        Step(i ? L"delete-file" : L"delete-exe");
    }
    return r.state == Result::kHalf ? r : Done(j);
}

}  // namespace deletegame
