// The other side of shim.h. Compiled without it.
#include "agent.h"

#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>

#include "../src/util.h"

namespace tft {

namespace {
std::wstring Var(const wchar_t* name) {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n && n < 1024 ? std::wstring(buf, n) : std::wstring();
}
double Now() {
    LARGE_INTEGER c;
    static const double per = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1000.0 / (double)f.QuadPart;
    }();
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * per;
}
void Visited(const std::string& where) {
    if (where.compare(0, 7, "OUTSIDE") != 0) return;
    static const HANDLE h = CreateFileW(Var(L"TFT_NET").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD w;
    const std::string line = where + "\n";
    ::WriteFile(h, line.data(), (DWORD)line.size(), &w, nullptr);
}
// The first of all globals, so the last one to go: with TFT_LINGER (tools\\test.ps1 -Asan) the threads that TwoFly leaves running when it
// closes get so many ms to use what has just been destroyed. Without it that is a matter of luck.
struct Linger {
    ~Linger() { ::Sleep(_wtoi(Var(L"TFT_LINGER").c_str())); }
};
__attribute__((init_priority(101))) Linger g_linger;
}  // namespace

HANDLE Open(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like) {
    static std::wstring log;  // util::Log is one at a time
    static HANDLE kept = INVALID_HANDLE_VALUE;
    const size_t n = wcslen(path);
    static bool damage = !Var(L"TFT_DAMAGE").empty();  // a disk that does not keep what was written to it, once
    if (damage && access == GENERIC_READ && n > 16 && !wcscmp(path + n - 16, L".twofly-move.tmp")) {
        const HANDLE h = ::CreateFileW(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD w;
        damage = !(h != INVALID_HANDLE_VALUE && ::WriteFile(h, "?", 1, &w, nullptr));
        CloseHandle(h);
    }
    if (access != FILE_APPEND_DATA || n < 11 || wcscmp(path + n - 11, L"\\twofly.log")) return ::CreateFileW(path, access, share, sa, how, flags, like);
    if (kept == INVALID_HANDLE_VALUE || log != path) log = path, kept = ::CreateFileW(path, access, share, sa, how, flags, like);
    HANDLE h = INVALID_HANDLE_VALUE;
    if (kept != INVALID_HANDLE_VALUE) DuplicateHandle(GetCurrentProcess(), kept, GetCurrentProcess(), &h, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return h;
}
int Speed() {
    static const int n = [] {
        const int v = _wtoi(Var(L"TFT_SPEED").c_str());
        return v > 0 ? v : 1;
    }();
    return n;
}
bool g_closing;  // TwoFly closes: what it waits for then is its own threads, and those are not faster
void Nap(DWORD ms) {
    if (g_closing) return ::Sleep(ms / 5);
    ms == INFINITE ? ::Sleep(ms) : ::Sleep(ms && ms / Speed() == 0 ? 1 : ms / Speed()); }
ULONGLONG Tick64() { return (ULONGLONG)(Now() * Speed()); }
DWORD Tick() { return (DWORD)Tick64(); }
UINT_PTR Timer(HWND h, UINT_PTR id, UINT ms, TIMERPROC f) { return ::SetTimer(h, id, ms / Speed() < 10 ? 10 : ms / Speed(), f); }

DWORD ModuleFile(HMODULE m, wchar_t* buf, DWORD n) {
    const std::wstring exe = m ? L"" : Var(L"TFT_EXE");
    if (exe.empty() || exe.size() >= n) return ::GetModuleFileNameW(m, buf, n);
    wcscpy(buf, exe.c_str());
    return (DWORD)exe.size();
}

std::string Version() {
    static const std::string v = [] {
        const std::wstring exe = Var(L"TFT_EXE");
        const std::string s = exe.empty() ? std::string() : util::ReadFile(exe);
        const size_t at = s.find(kVersionMark);
        return at == std::string::npos ? std::string(TFT_VERSION) : std::string(s.c_str() + at + sizeof kVersionMark - 1);
    }();
    return v;
}

BOOL Start(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES a, LPSECURITY_ATTRIBUTES b, BOOL inherit, DWORD flags, LPVOID env, LPCWSTR dir,
           LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi) {
    const std::wstring exe = Var(L"TFT_EXE");
    const bool self = !exe.empty() && ((app && exe == app) || (!app && cmd && std::wstring(cmd).find(L"\"" + exe + L"\"") == 0));
    if (!self) return ::CreateProcessW(app, cmd, a, b, inherit, flags | CREATE_NO_WINDOW, env, dir, si, pi);
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return SetLastError(ERROR_FILE_NOT_FOUND), FALSE;
    wchar_t me[MAX_PATH];
    ::GetModuleFileNameW(nullptr, me, MAX_PATH);
    return ::CreateProcessW(me, cmd, a, b, inherit, flags | DETACHED_PROCESS, env, dir, si, pi);
}

// Only for test-live.cpp: the real network. While the file TFT_CUT is there, nothing that goes through HTTP is reached.
bool Live() {
    static const bool live = Var(L"TFT_LIVE") == L"1";
    return live;
}
bool IsCut() { return Live() && GetFileAttributesW(Var(L"TFT_CUT").c_str()) != INVALID_FILE_ATTRIBUTES; }
std::atomic<bool> g_wine{false};
DWORD WsReceive(HINTERNET w, void* d, DWORD n, DWORD* got, WINHTTP_WEB_SOCKET_BUFFER_TYPE* t) {
    const DWORD r = ::WinHttpWebSocketReceive(w, d, n, got, t);
    while (r != NO_ERROR && g_wine) ::Sleep(5);
    return r;
}
DWORD WsSend(HINTERNET w, WINHTTP_WEB_SOCKET_BUFFER_TYPE t, void* d, DWORD n) { return IsCut() ? ERROR_WINHTTP_CONNECTION_ERROR : ::WinHttpWebSocketSend(w, t, d, n); }

HINTERNET Connect(HINTERNET s, LPCWSTR host, INTERNET_PORT port, DWORD zero) {
    if (Live()) return IsCut() ? nullptr : ::WinHttpConnect(s, host, port, zero);
    const bool here = std::wstring(host) == L"127.0.0.1";
    Visited((here ? "local " : "OUTSIDE ") + util::N(host) + ":" + std::to_string(port));
    return here ? ::WinHttpConnect(s, host, port, zero) : nullptr;
}
int SendTo(SOCKET s, const char* data, int n, int flags, const sockaddr* to, int size) {
    if (Live()) return ::sendto(s, data, n, flags, to, size);
    const unsigned ip = ntohl(((const sockaddr_in*)to)->sin_addr.s_addr);
    const bool here = ip >> 24 == 127;
    Visited((here ? "local udp " : "OUTSIDE udp ") + std::to_string(ip));
    return here ? ::sendto(s, data, n, flags, to, size) : n;
}
int Lookup(const char* host, const char* service, const addrinfo* hints, addrinfo** out) {
    if (Live()) return ::getaddrinfo(host, service, hints, out);
    if (std::string(host) == "slow.test") return ::Sleep(20000), EAI_NONAME;  // a name server that does not answer
    const bool here = std::string(host) == "127.0.0.1";
    Visited((here ? "local name " : "OUTSIDE name ") + std::string(host));
    return here ? ::getaddrinfo(host, service, hints, out) : EAI_NONAME;
}

namespace {
bool Ours(DWORD pid) {
    const HANDLE job = OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, Var(L"TFT_JOB").c_str());  // not kept: the job ends with its last handle
    BOOL in = FALSE;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) IsProcessInJob(h, job, &in), CloseHandle(h);
    if (job) CloseHandle(job);
    return !job || in;
}
}  // namespace
BOOL NextProcess(HANDLE snap, LPPROCESSENTRY32W pe) {
    while (::Process32NextW(snap, pe))
        if (Ours(pe->th32ProcessID)) return TRUE;
    return FALSE;
}
BOOL FirstProcess(HANDLE snap, LPPROCESSENTRY32W pe) { return ::Process32FirstW(snap, pe) && (Ours(pe->th32ProcessID) || NextProcess(snap, pe)); }

HWND Create(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID p) {
    static const bool really = Var(L"TFT_SHOW") == L"1", controls = really || Var(L"TFT_CONTROLS") == L"1";
    wchar_t of[32] = L"";
    if (!controls && (style & WS_CHILD) && GetClassNameW(parent, of, 32) && !wcscmp(of, L"TwoFlyV2")) return nullptr;
    // A window that only takes messages costs half: where nobody looks, TwoFly has one of those.
    if (!parent && !really) parent = HWND_MESSAGE;
    return ::CreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, p);
}

BOOL Show(HWND h, int how) {
    static const bool really = Var(L"TFT_SHOW") == L"1";
    return really || GetParent(h) ? ::ShowWindow(h, how) : FALSE;
}

}  // namespace tft
