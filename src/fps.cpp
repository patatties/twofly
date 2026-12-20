#include "fps.h"

#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "util.h"

namespace fps {
namespace {

constexpr COLORREF kKey = RGB(255, 0, 255);
constexpr wchar_t kClass[] = L"TwoFlyFpsOverlay";

using OpenAdapterFn = long(WINAPI*)(void*);
using QueryStatsFn = long(WINAPI*)(const void*);

bool g_enabled = true;
HWND g_wnd = nullptr;
bool g_shown = false;
HFONT g_font = nullptr;
int g_fontPx = 0;
std::wstring g_text;

bool g_adapterReady = false;
LUID g_luid{};

struct Sample {
    long long frames = 0;
    ULONGLONG tick = 0;
    double fps = 0;
    bool have = false;
};
std::map<DWORD, Sample> g_samples;

void Paint(HWND w) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT rc;
    GetClientRect(w, &rc);
    HBRUSH key = CreateSolidBrush(kKey);
    FillRect(dc, &rc, key);
    DeleteObject(key);
    int dpi = 96;
    if (HMODULE user = GetModuleHandleW(L"user32.dll")) {
        using DpiFn = UINT(WINAPI*)(HWND);
        if (auto getDpi = reinterpret_cast<DpiFn>(GetProcAddress(user, "GetDpiForWindow"))) dpi = (int)getDpi(w);
    }
    int radius = MulDiv(8, dpi, 96);
    HBRUSH bg = CreateSolidBrush(RGB(8, 21, 20));
    HPEN edge = CreatePen(PS_SOLID, 1, RGB(35, 73, 68));
    HGDIOBJ oldBrush = SelectObject(dc, bg), oldPen = SelectObject(dc, edge);
    RoundRect(dc, 0, 0, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(bg);
    DeleteObject(edge);
    if (g_font) {
        HGDIOBJ oldFont = SelectObject(dc, g_font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(214, 234, 231));
        DrawTextW(dc, g_text.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, oldFont);
    }
    EndPaint(w, &ps);
}

LRESULT CALLBACK WndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: Paint(w); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        default: return DefWindowProcW(w, msg, wp, lp);
    }
}

bool EnsureWindow() {
    if (g_wnd) return true;
    static bool registered = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        wc.hCursor = nullptr;
        return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!registered) return false;
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            kClass, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_wnd) return false;
    SetLayeredWindowAttributes(g_wnd, kKey, 214, LWA_COLORKEY | LWA_ALPHA);
    return true;
}

void EnsureFont(int dpi) {
    int px = -MulDiv(12, dpi, 72);
    if (g_font && px == g_fontPx) return;
    if (g_font) DeleteObject(g_font);
    g_fontPx = px;
    g_font = CreateFontW(px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

bool EnsureAdapter() {
    if (g_adapterReady) return true;
    static OpenAdapterFn open = reinterpret_cast<OpenAdapterFn>(
        GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTOpenAdapterFromHdc"));
    static QueryStatsFn query = reinterpret_cast<QueryStatsFn>(
        GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTQueryStatistics"));
    if (!open || !query) return false;
    unsigned char a[32]{};
    const int ptr = (int)sizeof(void*);
    const int luidOff = ptr == 4 ? 8 : 12;
    const int size = ptr == 4 ? 20 : 24;
    HDC dc = GetDC(nullptr);
    *reinterpret_cast<HDC*>(a) = dc;
    long st = open(a);
    ReleaseDC(nullptr, dc);
    if (st != 0) return false;
    std::memcpy(&g_luid, a + luidOff, sizeof g_luid);
    // hAdapter (at ptr==4 ? 4 : 8) is intentionally kept open for the life of TwoFly.
    (void)size;
    g_adapterReady = true;
    return true;
}

// The sum of presented frames of the process on the first four display sources. -1: not available for this process.
long long QueryFrames(HANDLE proc) {
    if (!EnsureAdapter() || !proc) return -1;
    static QueryStatsFn query = reinterpret_cast<QueryStatsFn>(
        GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTQueryStatistics"));
    const int ptr = (int)sizeof(void*);
    const int procOff = ptr == 4 ? 12 : 16;
    const int resultOff = ptr == 4 ? 16 : 24;
    const int sourceOff = ptr == 4 ? 792 : 800;
    const int size = ptr == 4 ? 800 : 808;
    unsigned char raw[808];
    long long total = 0;
    for (unsigned source = 0; source < 4; ++source) {
        std::memset(raw, 0, size);
        *reinterpret_cast<DWORD*>(raw) = 8;  // D3DKMT_QUERYSTATISTICS_PROCESS_VIDPNSOURCE
        std::memcpy(raw + 4, &g_luid, sizeof g_luid);
        *reinterpret_cast<HANDLE*>(raw + procOff) = proc;
        *reinterpret_cast<DWORD*>(raw + sourceOff) = source;
        if (query(raw) != 0) return -1;
        total += *reinterpret_cast<DWORD*>(raw + resultOff);  // ProcessVidPnSourceInformation.Frame
    }
    return total;
}

std::set<DWORD> Tree(const std::vector<DWORD>& roots) {
    std::set<DWORD> set(roots.begin(), roots.end());
    std::vector<std::pair<DWORD, DWORD>> procs;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof pe;
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
            procs.push_back({pe.th32ProcessID, pe.th32ParentProcessID});
        CloseHandle(snap);
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& p : procs)
            if (!set.count(p.first) && set.count(p.second)) {
                set.insert(p.first);
                changed = true;
            }
    }
    return set;
}

void ShowAt(int fpsValue) {
    if (!EnsureWindow()) return;
    HWND fg = GetForegroundWindow();
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    int dpi = 96;
    if (HMODULE user = GetModuleHandleW(L"user32.dll")) {
        using DpiFn = UINT(WINAPI*)(HWND);
        if (auto getDpi = reinterpret_cast<DpiFn>(GetProcAddress(user, "GetDpiForWindow"))) dpi = (int)getDpi(g_wnd);
    }
    if (!GetMonitorInfoW(mon, &mi)) {
        mi.rcMonitor = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const int w = MulDiv(94, dpi, 96), h = MulDiv(24, dpi, 96), top = MulDiv(8, dpi, 96);
    const int x = mi.rcMonitor.left + (mi.rcMonitor.right - mi.rcMonitor.left - w) / 2;
    const int y = mi.rcMonitor.top + top;
    EnsureFont(dpi);
    g_text = std::to_wstring(fpsValue) + L" FPS";
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_wnd, nullptr, FALSE);
    UpdateWindow(g_wnd);
    if (!g_shown) util::Log("fps overlay: shown, " + std::to_string(fpsValue) + " FPS");
    g_shown = true;
}

}  // namespace

void SetEnabled(bool on) {
    g_enabled = on;
    if (!on) Hide();
}

bool Enabled() { return g_enabled; }

void Tick(const std::vector<DWORD>& roots) {
    if (!g_enabled || roots.empty()) {
        Hide();
        g_samples.clear();
        return;
    }
    std::set<DWORD> tree = Tree(roots);
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    wchar_t tm[4]{};
    const bool testMode = GetEnvironmentVariableW(L"TWOFLY_TESTMODE", tm, 4) == 1 && tm[0] == L'1';
    const bool gameForeground = (fgPid != 0 && tree.count(fgPid) != 0) || testMode;
    const ULONGLONG now = GetTickCount64();
    std::set<DWORD> seen;
    double best = 0;
    for (DWORD pid : tree) {
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) continue;
        const long long frames = QueryFrames(h);
        CloseHandle(h);
        if (frames < 0) continue;
        seen.insert(pid);
        Sample& s = g_samples[pid];
        if (!s.have) {
            s.have = true;
            s.frames = frames;
            s.tick = now;
            continue;
        }
        const double dt = (double)(now - s.tick) / 1000.0;
        if (dt <= 0) continue;
        if (frames >= s.frames) {
            const double inst = (double)(frames - s.frames) / dt;
            s.fps = s.fps > 0 ? s.fps * 0.4 + inst * 0.6 : inst;
        }
        s.frames = frames;
        s.tick = now;
        if (s.fps > best) best = s.fps;
    }
    for (auto it = g_samples.begin(); it != g_samples.end();)
        it = !seen.count(it->first) ? g_samples.erase(it) : std::next(it);
    if (testMode)
        util::Log("fps tick: roots=" + std::to_string(roots.size()) + " tree=" + std::to_string(tree.size()) +
                  " fg=" + std::to_string(fgPid) + (gameForeground ? " (game)" : " (other)") + " best=" +
                  std::to_string((int)best));
    if (!gameForeground || best < 1.0) {
        if (g_shown)
            util::Log(std::string("fps overlay: hidden (") + (!gameForeground ? "game not in front" : "no frames measured") + ")");
        Hide();
        return;
    }
    ShowAt((int)std::lround(best));
}

void Hide() {
    if (g_wnd && g_shown) {
        ShowWindow(g_wnd, SW_HIDE);
        g_shown = false;
    }
}

void Shutdown() {
    Hide();
    if (g_wnd) DestroyWindow(g_wnd);
    g_wnd = nullptr;
    if (g_font) DeleteObject(g_font);
    g_font = nullptr;
    g_fontPx = 0;
}

}  // namespace fps
