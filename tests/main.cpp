// The runner: every case in a process of its own, side by side, on a desktop that nobody sees and below normal priority.
//   twofly-tests [--only <part>]... [--all] [--exe <TwoFly.exe>] [--tools <folder>] [--jobs <n>] [--keep] [--list] [--verbose]
#include "harness.h"

#include <timeapi.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "../src/util.h"

namespace t {
int Starts();
}
using namespace t;
using util::N;
using util::W;

namespace {

double Now() {
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (double)c.QuadPart / (double)f.QuadPart;
}

int RunCase(const Case& c) {
    timeBeginPeriod(1);
    c.run();
    for (const auto& l : Lines(Read(Opt().root + "\\net.txt")))
        if (Has(l, "OUTSIDE")) Check(false, "nothing outside this PC is asked", l);
    Say("STARTS " + std::to_string(Starts()));
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);  // the threads of the server do not matter any more
    return 0;
}

struct Busy {
    const Case* c;
    HANDLE process, job;
    S dir;
    double from;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    wchar_t role[16] = L"";
    GetEnvironmentVariableW(L"TFT_ROLE", role, 16);
    if (std::wstring(role) == L"app") {
        timeBeginPeriod(1);
        return tft::RunApp(GetModuleHandleW(nullptr));
    }
    std::vector<S> only;
    bool all = false, keep = false, list = false, verbose = false;
    int one = -1, jobs = 0;
    Options& o = Opt();
    for (int i = 1; i < argc; ++i) {
        const S a = N(argv[i]), next = i + 1 < argc ? N(argv[i + 1]) : "";
        if (a == "--only") only.push_back(next), ++i;
        else if (a == "--exe") o.exe = next, ++i;
        else if (a == "--tools") o.tools = next, ++i;
        else if (a == "--root") o.root = next, ++i;
        else if (a == "--case") one = atoi(next.c_str()), ++i;
        else if (a == "--jobs") jobs = atoi(next.c_str()), ++i;
        else if (a == "--all") all = true;
        else if (a == "--keep") keep = true;
        else if (a == "--list") list = true;
        else if (a == "--verbose") verbose = true;
        else return std::printf("what is %s?\n", a.c_str()), 2;
    }
    if (one >= 0) return RunCase(Cases()[one]);

    std::vector<const Case*> todo;
    for (const auto& c : Cases()) {
        const bool asked = std::any_of(only.begin(), only.end(), [&](const S& p) { return Has(c.name, p) && (c.kind != 2 || p == S(c.name).substr(S(c.name).find(' ') + 1)); });
        // killed 14 times says all that killed 3 times says
        if (all && only.empty() && std::any_of(Cases().begin(), Cases().end(), [&](const Case& x) { return Has(x.name, " 14 times") && Swap(x.name, " 14 times", "") == c.name; })) continue;
        if (only.empty() ? c.kind == 0 || (all && c.kind == 1) : asked) todo.push_back(&c);
    }
    if (list) {
        for (const auto* c : todo) std::printf("%s%s\n", c->name, c->kind == 2 ? "  (only with -Only and its whole name, without the part before the colon)" : c->kind ? "  (-All)" : "");
        return 0;
    }
    if (todo.empty()) return std::printf("no such test\n"), 2;
    wchar_t tmp[MAX_PATH], me[MAX_PATH];
    GetEnvironmentVariableW(L"LOCALAPPDATA", tmp, MAX_PATH);  // not below a folder that is synced: TwoFly refuses those
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    const S base = N(tmp) + "\\Temp\\twofly-tests", times = N(me) + ".times";
    // The ones that took longest the last time go first.
    std::map<S, double> took;
    for (const auto& l : Lines(Read(times))) took[l.substr(l.find(' ') + 1)] = atof(l.c_str());
    auto before = [&](const Case* c) { return took.count(c->name) ? took[c->name] : 9.0; };
    std::stable_sort(todo.begin(), todo.end(), [&](const Case* a, const Case* b) { return before(a) > before(b); });

    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const HDESK desk = CreateDesktopW(L"TwoFlyTests", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk) return std::printf("no desktop for the tests, error %lu\n", GetLastError()), 2;
    const S root = base + "\\" + std::to_string(GetCurrentProcessId());
    WIN32_FIND_DATAW fd;  // what earlier runs left, for who wanted to look at it
    const HANDLE find = FindFirstFileW(W(base + "\\*").c_str(), &fd);
    for (BOOL more = find != INVALID_HANDLE_VALUE; more; more = FindNextFileW(find, &fd)) {
        const DWORD id = (DWORD)_wtoi(fd.cFileName);
        const HANDLE p = id ? OpenProcess(SYNCHRONIZE, FALSE, id) : nullptr;
        if (p) CloseHandle(p);
        else if (id) Drop(base + "\\" + N(fd.cFileName));
    }
    FindClose(find);
    MakeDir(root);
    SetFileAttributesW(W(root).c_str(), FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);  // Windows Search has no use for them
    Put(root + "\\lobbies.txt", "");  // JOIN is empty; one file for all of them: a virus scanner looks at every new file
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (jobs <= 0) jobs = std::min(60, (int)si.dwNumberOfProcessors * 3 / 2);  // most of them wait for something

    const double begin = Now();
    std::vector<Busy> busy;
    size_t next = 0;
    int pass = 0, fail = 0, starts = 0, broken = 0, real = 0;
    double cpu = 0;
    int processes = 0;
    while (next < todo.size() || !busy.empty()) {
        while (next < todo.size() && (int)busy.size() < jobs) {
            const int index = (int)(todo[next] - &Cases()[0]);
            Busy r{todo[next++], nullptr, nullptr, root + "\\" + std::to_string(index), Now()};
            MakeDir(r.dir);
            const std::wstring name = L"Local\\twofly-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(index);
            r.job = CreateJobObjectW(nullptr, name.c_str());
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
            li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(r.job, JobObjectExtendedLimitInformation, &li, sizeof li);
            SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
            const HANDLE out = CreateFileW(W(r.dir + ".out").c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, nullptr);
            // Whatever a case forgets to set, it never finds the real settings, saves and games.
            const std::map<std::wstring, S> vars = {{L"TFT_JOB", N(name)}, {L"TFT_NET", r.dir + "\\net.txt"}, {L"TFT_LOBBIES", root + "\\lobbies.txt"}, {L"TFT_SPEED", Get("TFT_CLOCK").empty() ? S("50") : Get("TFT_CLOCK")}, {L"TWOFLY_TESTMODE", "1"}, {L"TWOFLY_TEST_ONLINE", ""},
                {L"TWOFLY_TEST_DATA", r.dir + "\\none\\data"}, {L"TWOFLY_GAMES_DIR", r.dir + "\\none\\games"}, {L"TWOFLY_TEST_USERPROFILE", r.dir + "\\none\\user"},
                {L"TWOFLY_TEST_PROFILE_ROOT", r.dir + "\\none\\saves"}, {L"TWOFLY_TEST_LOCALAPPDATA", r.dir + "\\none\\local"}};
            for (const auto& v : vars) SetEnvironmentVariableW(v.first.c_str(), W(v.second).c_str());
            std::wstring cmd = L"\"" + std::wstring(me) + L"\" --case " + std::to_wstring(index) + L" --root \"" + W(r.dir) + L"\" --exe \"" + W(o.exe) + L"\" --tools \"" + W(o.tools) + L"\"";
            wchar_t deskName[] = L"TwoFlyTests";
            STARTUPINFOW s{};
            s.cb = sizeof s;
            s.lpDesktop = deskName;
            s.dwFlags = STARTF_USESTDHANDLES;
            s.hStdOutput = s.hStdError = out;
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(me, &cmd[0], nullptr, nullptr, TRUE, DETACHED_PROCESS | CREATE_SUSPENDED, nullptr, nullptr, &s, &pi)) return std::printf("cannot start\n"), 2;
            AssignProcessToJobObject(r.job, pi.hProcess);
            ResumeThread(pi.hThread);
            CloseHandle(pi.hThread);
            CloseHandle(out);
            r.process = pi.hProcess;
            busy.push_back(r);
        }
        std::vector<HANDLE> wait;
        for (const auto& r : busy) wait.push_back(r.process);
        WaitForMultipleObjects((DWORD)wait.size(), wait.data(), FALSE, 1000);
        for (size_t i = 0; i < busy.size();) {
            const Busy r = busy[i];
            const bool late = Now() - r.from > (r.c->kind == 2 ? 900 : 90);
            if (WaitForSingleObject(r.process, 0) != WAIT_OBJECT_0 && !late) {
                ++i;
                continue;
            }
            DWORD code = 1;
            GetExitCodeProcess(r.process, &code);
            CloseHandle(r.process);
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION used{};
            QueryInformationJobObject(r.job, JobObjectBasicAccountingInformation, &used, sizeof used, nullptr);
            cpu += (double)(used.TotalUserTime.QuadPart + used.TotalKernelTime.QuadPart) / 1e7, processes += used.TotalProcesses;
            TerminateJobObject(r.job, 1);
            CloseHandle(r.job);  // and with it whatever the case left running
            const S text = Read(r.dir + ".out");
            int p = 0, f = 0, n = 0;
            for (const auto& l : Lines(text)) {
                p += l.compare(0, 5, "PASS ") == 0, f += l.compare(0, 5, "FAIL ") == 0;
                if (l.compare(0, 7, "STARTS ") == 0) n = atoi(l.c_str() + 7);
                real += l == "REAL";
            }
            const bool crashed = late || code || !Has(text, "STARTS ");
            const double sec = Now() - r.from;
            took[r.c->name] = sec;
            pass += p, fail += f, starts += n, broken += crashed;
            if (f || crashed || verbose) {
                std::printf("%s  (%.1f s, %d starts)\n", r.c->name, sec, n);
                for (const auto& l : Lines(text))
                    if (l.compare(0, 7, "STARTS ") != 0 && l != "REAL" && (verbose || l.compare(0, 5, "PASS ") != 0)) std::printf("  %s\n", l.c_str());
                if (crashed) std::printf("  FAIL %s\n", late ? "it does not end" : ("it ended with " + std::to_string(code)).c_str());
                std::fflush(stdout);
            }
            else for (const auto& l : Lines(text))
                if (Has(l, "(not in the log:")) std::printf("%s waited for nothing%s\n", r.c->name, l.c_str());
            if (!f && !crashed && !keep) Drop(r.dir), Drop(r.dir + ".out");
            busy.erase(busy.begin() + i);
        }
    }
    S out;
    char num[32];
    for (const auto& kv : took) std::snprintf(num, sizeof num, "%.2f ", kv.second), out += num + kv.first + "\n";
    Put(times, out);
    CloseDesktop(desk);
    Drop(root + "\\lobbies.txt");
    RemoveDirectoryW(W(root).c_str());
    if (fail || broken || keep) std::printf("Output: %s\n", root.c_str());
    std::printf("%d cases, %d checks, %d failed, TwoFly started %d times inside the test program and %d times as the real TwoFly.exe, %.1f s\n", (int)todo.size(), pass + fail, fail + broken, starts, real, Now() - begin);
    if (verbose) std::printf("%.1f s of processor time in %d processes\n", cpu, processes);
    std::printf(fail || broken ? "FAILED\n" : "ALL PASSED\n");
    return fail || broken ? 1 : 0;
}
