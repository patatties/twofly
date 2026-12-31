#pragma once
// In front of every source of TwoFly in the test program (clang -include): the same code, but its clock runs faster, its window
// is never shown, and what it starts, asks and connects to is seen by the tests. src itself knows nothing of this.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace tft {

int Speed();  // so many times faster than a real clock (TFT_SPEED)
void Nap(DWORD ms);
DWORD Tick();
ULONGLONG Tick64();
UINT_PTR Timer(HWND h, UINT_PTR id, UINT ms, TIMERPROC f);

// TFT_EXE: the TwoFly.exe that this process stands for: a small file with a version in it (test-update.cpp).
DWORD ModuleFile(HMODULE m, wchar_t* buf, DWORD n);
std::string Version();
// The log stays open: a virus scanner looks at every file that is closed after it was written to, and that is one line here.
HANDLE Open(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD how, DWORD flags, HANDLE like);
BOOL Start(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES a, LPSECURITY_ATTRIBUTES b, BOOL inherit, DWORD flags, LPVOID env, LPCWSTR dir,
           LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi);

// Every address that TwoFly goes to is written down (TFT_NET); one that is not on this PC is not visited, and fails the test.
HINTERNET Connect(HINTERNET s, LPCWSTR host, INTERNET_PORT port, DWORD zero);
int SendTo(SOCKET s, const char* data, int n, int flags, const sockaddr* to, int size);
int Lookup(const char* host, const char* service, const addrinfo* hints, addrinfo** out);
// g_wine: closing the handle does not wake who receives, as on Wine: it comes back only when the test says so.
extern std::atomic<bool> g_wine;
DWORD WsReceive(HINTERNET w, void* d, DWORD n, DWORD* got, WINHTTP_WEB_SOCKET_BUFFER_TYPE* t);
DWORD WsSend(HINTERNET w, WINHTTP_WEB_SOCKET_BUFFER_TYPE t, void* d, DWORD n);

// Other programs on this PC (a game of the player, another test) do not count: only what this test started.
BOOL FirstProcess(HANDLE snap, LPPROCESSENTRY32W pe);
BOOL NextProcess(HANDLE snap, LPPROCESSENTRY32W pe);

ATOM Register(const WNDCLASSEXW* wc);  // the main window also listens to the tests (agent.h)
BOOL Show(HWND h, int how);
// Making a window can cost 10 to 50 ms, one after the other for the whole PC, and TwoFly has 20 controls for HOST and SETTINGS. They are left out,
// unless a test needs them (TFT_CONTROLS=1); the buttons that TwoFly draws itself, and the questions, are there.
HWND Create(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID p);

// Waits in milliseconds are pauses: faster. Waits in seconds, and the 1.5 s at the end, are for something that comes: as they are.
struct Condition : std::condition_variable {
    template <class P>
    bool wait_for(std::unique_lock<std::mutex>& l, std::chrono::milliseconds t, P p) {
        return std::condition_variable::wait_for(l, std::chrono::microseconds(t.count() * 1000 / (t.count() == 1500 ? 1 : Speed())), p);
    }
    std::cv_status wait_for(std::unique_lock<std::mutex>& l, std::chrono::milliseconds t) {
        return std::condition_variable::wait_for(l, std::chrono::microseconds(t.count() * 1000 / Speed()));
    }
    template <class P>
    bool wait_for(std::unique_lock<std::mutex>& l, std::chrono::seconds t, P p) {
        return std::condition_variable::wait_for(l, t, p);
    }
};

}  // namespace tft
namespace std {
using tft_condition = ::tft::Condition;
}

#define condition_variable tft_condition
#define Sleep(ms) ::tft::Nap(ms)
#define GetTickCount() ::tft::Tick()
#define GetTickCount64() ::tft::Tick64()
#define SetTimer(h, id, ms, f) ::tft::Timer(h, id, ms, f)
#define GetModuleFileNameW(m, b, n) ::tft::ModuleFile(m, b, n)
#define CreateFileW(p, a, s, sa, h, f, t) ::tft::Open(p, a, s, sa, h, f, t)
#define CreateProcessW ::tft::Start
#define WinHttpConnect(s, h, p, z) ::tft::Connect(s, h, p, z)
#define WinHttpWebSocketReceive(w, d, n, g, t) ::tft::WsReceive(w, d, n, g, t)
#define WinHttpWebSocketSend(w, t, d, n) ::tft::WsSend(w, t, d, n)
#define sendto ::tft::SendTo
#define getaddrinfo ::tft::Lookup
#define Process32FirstW ::tft::FirstProcess
#define Process32NextW ::tft::NextProcess
#define RegisterClassExW(c) ::tft::Register(c)
#define ShowWindow(h, how) ::tft::Show(h, how)
#define CreateWindowExW ::tft::Create
#define TWOFLY_VERSION ::tft::Version()
