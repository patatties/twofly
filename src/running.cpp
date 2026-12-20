#include "running.h"

#include <tlhelp32.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "util.h"

namespace running {
namespace {

// The programs that are the game itself, from the source of each launcher (December 2026). Everything else that a start
// brings along (our one-file exe, CoD2Online-Prelauncher.exe, gta2 manager.exe, ...) is a launcher.
const std::map<std::string, std::vector<std::wstring>>& GameExes() {
    static const std::map<std::string, std::vector<std::wstring>> g = {
        {"cod4", {L"iw3mp.exe", L"iw3sp.exe"}},
        {"cod2", {L"cod2mp_s.exe", L"cod2mp_s_retail.exe", L"cod2sp_s.exe"}},
        {"deathrally", {L"dr.exe"}},
        {"generals", {L"generalszh.exe"}},
        {"gta2", {L"gta2.exe"}},
        {"fifa98", {L"fifartwc.exe"}},
        {"swat4", {L"swat4.exe", L"swat4x.exe"}},
        {"flatout2", {L"flatout2.exe"}},
        // Velvet Table's exe is the game itself: like an unknown game, anything with a window counts.
        {"ut2004", {L"ut2004.exe"}},
        {"mw2", {L"iw4x.exe", L"iw4mp.exe"}},
        {"l4d2", {L"left4dead2.exe"}},
        {"r6v2", {L"r6vegas2_game.exe"}},  // started by Steam, not by its launcher: found by name
        {"halflife", {L"hl.exe"}},
    };
    return g;
}

// Programs that outlive a game, or that a game or its settings window merely opens.
bool HelperName(const std::wstring& n) {
    static const std::set<std::wstring> names = {
        L"steam.exe", L"steamwebhelper.exe", L"steamservice.exe", L"steamerrorreporter.exe", L"steamerrorreporter64.exe",
        L"gameoverlayui.exe", L"gameoverlayui64.exe", L"crashpad_handler.exe", L"crashhandler.exe", L"crashhandler64.exe",
        L"crashreporter.exe", L"unitycrashhandler32.exe", L"unitycrashhandler64.exe", L"werfault.exe", L"wermgr.exe",
        L"explorer.exe", L"conhost.exe", L"openwith.exe", L"rundll32.exe", L"dllhost.exe", L"tar.exe", L"notepad.exe",
        L"splwow64.exe", L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe", L"discord.exe"};
    return names.count(n) > 0;
}

// How long without a window before a game counts as closed, and without any activity before a launcher does.
constexpr ULONGLONG kNoWindow = 20000, kIdle = 60000, kHandOver = 5000;

std::wstring Low(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

struct Proc {
    DWORD pid = 0, parent = 0;
    std::wstring name;             // lower case
    unsigned long long born = 0;   // 0 = Windows does not say (another user's, or more rights)
    unsigned long long work = 0;   // processor time and bytes read and written so far
    std::wstring path;             // lower case
};

unsigned long long U64(const FILETIME& f) { return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime; }

void Details(Proc* p, bool work) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p->pid);
    if (!h) return;
    FILETIME born, ended, kernel, user;
    if (GetProcessTimes(h, &born, &ended, &kernel, &user)) {
        p->born = U64(born);
        IO_COUNTERS io{};
        // a few ms of processor time are nothing: a hung message loop uses those too
        if (work) p->work = (U64(kernel) + U64(user)) / 500000 + (GetProcessIoCounters(h, &io) ? io.ReadTransferCount + io.WriteTransferCount : 0);
    }
    if (p->path.empty()) {
        wchar_t img[MAX_PATH * 4];
        DWORD len = MAX_PATH * 4;
        if (QueryFullProcessImageNameW(h, 0, img, &len)) p->path = Low(std::wstring(img, len));
    }
    CloseHandle(h);
}

bool Snapshot(std::map<DWORD, Proc>* out) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    for (BOOL more = Process32FirstW(snap, &pe); more; more = Process32NextW(snap, &pe)) {
        Proc p;
        p.pid = pe.th32ProcessID;
        p.parent = pe.th32ParentProcessID;
        p.name = Low(pe.szExeFile);
        (*out)[p.pid] = p;
    }
    CloseHandle(snap);
    return !out->empty();
}

std::set<DWORD> JobMembers(HANDLE job) {
    std::set<DWORD> out;
    if (!job) return out;
    std::vector<char> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 1024 * sizeof(ULONG_PTR));
    auto* list = (JOBOBJECT_BASIC_PROCESS_ID_LIST*)buf.data();
    if (QueryInformationJobObject(job, JobObjectBasicProcessIdList, list, (DWORD)buf.size(), nullptr) ||
        GetLastError() == ERROR_MORE_DATA)
        for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) out.insert((DWORD)list->ProcessIdList[i]);
    return out;
}

BOOL CALLBACK AddWindow(HWND h, LPARAM lp) {
    RECT r;
    if (IsWindowVisible(h) && (IsIconic(h) || (GetWindowRect(h, &r) && r.right - r.left > 1 && r.bottom - r.top > 1))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        ((std::set<DWORD>*)lp)->insert(pid);
    }
    return TRUE;
}

// Processes with a window that the user can see (a minimized one counts).
std::set<DWORD> WithWindow() {
    std::set<DWORD> out;
    EnumWindows(AddWindow, (LPARAM)&out);
    return out;
}

std::mutex g_lock;
std::map<DWORD, std::pair<unsigned, unsigned long long>> g_owner;  // process -> the run that started it, and its birth

struct Watch {
    HANDLE process, job;
    std::string id;
    bool plain;         // a player's own game folder: the exe is the game, not a launcher
    std::wstring exe, name;
    std::wstring self;  // the exe as Windows names it, lower case
    HWND wnd;
    UINT msg;
    unsigned run;

    enum Kind { kHelper, kLauncher, kGame };
    struct Member {
        Proc p;
        Kind kind;
        ULONGLONG active;  // last sign of life
        bool alive = true;
    };
    std::map<DWORD, Member> members;
    unsigned long long started = 0;
    bool playing = true, gameSeen = false;
    ULONGLONG lastGood = 0;  // when it last was clearly being played
    int logged = 0;
    std::set<std::wstring> helpersLogged;

    void Log(const std::string& s) { util::Log("running: " + util::N(name) + " #" + std::to_string(run) + ": " + s); }

    bool GameName(const std::wstring& n) const {
        auto it = GameExes().find(id);
        return it != GameExes().end() && std::find(it->second.begin(), it->second.end(), n) != it->second.end();
    }

    Kind KindOf(const Proc& p) const {
        if (HelperName(p.name)) return kHelper;
        if (!GameExes().count(id)) return kGame;  // unknown game: anything with a window
        // GTA2.exe is our one-file build and, unpacked elsewhere, the game itself
        return GameName(p.name) && (plain || p.path != self) ? kGame : kLauncher;
    }

    void Post(State s) { PostMessageW(wnd, msg, run, s); }

    // Finds new members and those that have gone. false: Windows gave no list this time.
    bool Look(ULONGLONG now) {
        std::map<DWORD, Proc> all;
        if (!Snapshot(&all)) return false;
        std::string gone;
        for (auto& kv : members) {
            Member& m = kv.second;
            if (!m.alive) continue;
            auto it = all.find(kv.first);
            if (it != all.end()) {
                Proc p = it->second;
                p.path = m.p.path;
                Details(&p, true);
                if (!p.born || !m.p.born || p.born == m.p.born) {
                    if (p.work != m.p.work) m.active = now;
                    m.p.work = p.work;
                    continue;
                }
            }
            m.alive = false;
            if (m.kind != kHelper) Left(m);
        }
        const std::set<DWORD> inJob = JobMembers(job);
        for (bool more = true; more;) {  // children of children
            more = false;
            for (auto& kv : all) {
                Proc& p = kv.second;
                auto old = members.find(p.pid);
                if (p.pid == GetCurrentProcessId() || !p.pid || (old != members.end() && old->second.alive)) continue;
                auto parent = members.find(p.parent);
                const bool child = parent != members.end();
                const bool named = GameName(p.name);
                if (!inJob.count(p.pid) && !child && !named) continue;
                if (!p.born) Details(&p, true);
                bool mine = inJob.count(p.pid) > 0;
                // a process number is used again: a child is younger than its parent, and that parent is still ours
                if (!mine && child && p.born && p.born >= parent->second.p.born) {
                    auto now2 = all.find(p.parent);
                    if (parent->second.alive || now2 == all.end()) mine = parent->second.kind != kHelper || named;
                }
                std::lock_guard<std::mutex> hold(g_lock);
                auto owner = g_owner.find(p.pid);
                const bool others = owner != g_owner.end() && owner->second.second == p.born && owner->second.first != run;
                // handed over to a process outside the job (by Steam, or a restart): known by its name
                const bool byName = !mine && named && p.born && p.born >= started && !others;
                if (!mine && !byName) continue;
                g_owner[p.pid] = {run, p.born};
                Member m;
                m.p = p;
                m.active = now;
                m.kind = KindOf(p);
                if (mine && child && parent->second.kind == kHelper && m.kind != kGame) m.kind = kHelper;
                members[p.pid] = m;
                Joined(m, byName, now);
                more = true;
            }
        }
        return true;
    }

    void Joined(const Member& m, bool byName, ULONGLONG now) {
        if (m.kind == kHelper) {
            if (helpersLogged.insert(m.p.name).second) Log("+ " + util::N(m.p.name) + " (helper, does not count)");
            return;
        }
        // Launched again (a self-update, or PLAY in the game's own launcher window): as at the start
        if (m.kind == kGame || m.p.name == self.substr(self.find_last_of(L'\\') + 1)) {
            gameSeen = false;
            lastGood = now;
        }
        if (++logged <= 60)
            Log("+ " + util::N(m.p.name) + (m.kind == kGame ? " (game)" : " (launcher)") + (byName ? ", started outside" : ""));
    }
    void Left(const Member& m) {
        if (++logged <= 60) Log("- " + util::N(m.p.name));
    }

    void Loop() {
        Proc first;
        first.pid = GetProcessId(process);
        started = 0;
        FILETIME b, e, k, u;
        if (GetProcessTimes(process, &b, &e, &k, &u)) started = U64(b);
        wchar_t img[MAX_PATH * 4];
        DWORD len = MAX_PATH * 4;
        self = Low(QueryFullProcessImageNameW(process, 0, img, &len) ? std::wstring(img, len) : exe);
        const std::wstring file = self.substr(self.find_last_of(L'\\') + 1);
        lastGood = GetTickCount64();
        ULONGLONG empty = 0;
        {
            Member m;  // also when it is gone before the first look: its children still point to it
            m.p = first;
            m.p.name = file;
            m.p.path = self;
            m.p.born = started;
            m.kind = KindOf(m.p);
            m.active = lastGood;
            members[first.pid] = m;
            std::lock_guard<std::mutex> hold(g_lock);
            g_owner[first.pid] = {run, started};
        }
        Log("+ " + util::N(members[first.pid].p.name) + (members[first.pid].kind == kGame ? " (game)" : " (launcher)") +
            (job ? "" : ", not in a job"));
        for (;; Sleep(playing ? 1000 : 2000)) {
            const ULONGLONG now = GetTickCount64();
            if (!Look(now)) continue;
            const std::set<DWORD> windows = WithWindow();
            bool any = false, game = false, gameWindow = false, window = false, active = false;
            std::string left;
            for (const auto& kv : members) {
                const Member& m = kv.second;
                if (!m.alive || m.kind == kHelper) continue;
                any = true;
                const bool w = windows.count(kv.first) > 0;
                window = window || w;
                active = active || now - m.active < kIdle;
                if (m.kind == kGame) game = true, gameWindow = gameWindow || w;
                if (left.find(util::N(m.p.name)) == std::string::npos) left += (left.empty() ? "" : ", ") + util::N(m.p.name);
            }
            if (gameWindow && !gameSeen) gameSeen = true, Log("the game is up");
            // Before the game is up its launcher counts (settings window, unpacking); after that only the game does.
            const bool good = gameSeen ? gameWindow : (window || active);
            if (good) lastGood = now;
            if (any) empty = 0;
            else if (!empty) empty = now;

            const ULONGLONG quiet = now - lastGood;
            if (good && !playing) {
                playing = true;
                Log("being played again: " + left);
                Post(kPlaying);
            } else if (playing && !any && (gameSeen || now - empty >= kHandOver)) {
                Over("every process has ended");
            } else if (playing && any && !good && (!gameSeen || quiet >= (game ? kNoWindow : kHandOver))) {
                Over(gameSeen ? (game ? "no window for " + std::to_string(quiet / 1000) + " s, left behind: " + left
                                      : "the game has ended, still open: " + left)
                              : "nothing happened for " + std::to_string(kIdle / 1000) + " s, left behind: " + left);
            }
            if (!any && !playing && now - empty >= kHandOver) break;
        }
        Log("done, no process left");
        {
            std::lock_guard<std::mutex> hold(g_lock);
            for (auto it = g_owner.begin(); it != g_owner.end();) it = it->second.first == run ? g_owner.erase(it) : std::next(it);
        }
        CloseHandle(process);
        if (job) CloseHandle(job);  // ends nothing: the job has no limits
        Post(kDone);
    }

    void Over(const std::string& why) {
        playing = false;
        Log("not being played any more: " + why);
        Post(kOver);
    }
};

}  // namespace

void Follow(HANDLE process, HANDLE job, const std::string& id, bool plain, const std::wstring& exe, const std::wstring& name,
            HWND wnd, UINT msg, unsigned run) {
    auto* w = new Watch{};
    w->process = process, w->job = job, w->id = id, w->plain = plain, w->exe = exe, w->name = name;
    w->wnd = wnd, w->msg = msg, w->run = run;
    std::thread([w] {
        w->Loop();
        delete w;
    }).detach();
}

std::string GameProcess(const std::string& id, const std::wstring& folder) {
    auto it = GameExes().find(id);
    std::map<DWORD, Proc> all;
    if (it == GameExes().end() || !Snapshot(&all)) return {};
    const std::wstring in = folder.empty() ? L"" : Low(folder) + L"\\";
    for (auto& kv : all) {
        if (std::find(it->second.begin(), it->second.end(), kv.second.name) == it->second.end()) continue;
        if (!in.empty()) Details(&kv.second, false);
        if (in.empty() || kv.second.path.empty() || kv.second.path.compare(0, in.size(), in) == 0) return util::N(kv.second.name);
    }
    return {};
}

std::vector<DWORD> Processes(unsigned run) {
    std::vector<DWORD> out;
    std::map<DWORD, Proc> all;
    if (!Snapshot(&all)) return out;
    std::lock_guard<std::mutex> hold(g_lock);
    for (const auto& kv : g_owner) {
        if (kv.second.first != run || !kv.first) continue;
        auto it = all.find(kv.first);
        if (it != all.end() && !HelperName(it->second.name)) out.push_back(kv.first);
    }
    return out;
}

}  // namespace running
