#include "cloud.h"

#include <windows.h>
#include <shellapi.h>

#include <cwctype>
#include <vector>

namespace cloud {
namespace {

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n && n < 1024 ? std::wstring(buf, n) : std::wstring();
}

bool Under(const std::wstring& path, std::wstring root) {
    if (root.empty()) return false;
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) root.pop_back();
    std::wstring p = Lower(path), r = Lower(root) + L"\\";
    return p.compare(0, r.size(), r) == 0;
}

}  // namespace

bool IsWine() {
    // Wine's cldapi.dll exports CfGetPlaceholderStateFromFindData as an unimplemented stub: calling it ends TwoFly
    // with "unimplemented function cldapi.dll.CfGetPlaceholderStateFromFindData". Wine has no Cloud Files
    // placeholders; the OneDrive environment fallback in Synced() is enough there.
    static const bool wine = [] {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        return nt && GetProcAddress(nt, "wine_get_version") != nullptr;
    }();
    return wine;
}

long PlaceholderState(const std::wstring& path) {
    if (IsWine()) return -1;
    // cldapi.dll is there from Windows 10 1709; load it on demand so TwoFly still starts without it.
    static HMODULE cld = LoadLibraryExW(L"cldapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!cld) return -1;
    using StateFn = ULONG(WINAPI*)(const WIN32_FIND_DATAW*);
    using ModeFn = CHAR(NTAPI*)(CHAR);
    auto state = (StateFn)(void*)GetProcAddress(cld, "CfGetPlaceholderStateFromFindData");
    auto mode = nt ? (ModeFn)(void*)GetProcAddress(nt, "RtlSetThreadPlaceholderCompatibilityMode") : nullptr;
    if (!state) return -1;
    // Without this a placeholder may be shown as a plain file (no reparse tag): expose it, on this thread only.
    CHAR before = mode ? mode(2 /* PHCM_EXPOSE_PLACEHOLDERS */) : 0;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(path.c_str(), &fd);
    if (mode && before >= 0) mode(before);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FindClose(h);
    ULONG s = state(&fd);
    return s == 0xFFFFFFFF /* CF_PLACEHOLDER_STATE_INVALID */ ? -1 : (long)s;
}

bool Synced(const std::wstring& path) {
    if (IsWine()) return false;  // no Cloud Files here; do not wait for a sync that does not exist
    long s = PlaceholderState(path);
    if (s > 0 && (s & 0x1 /* PLACEHOLDER */)) return true;
    for (const wchar_t* v : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"})
        if (Under(path, Env(v))) return true;
    return false;
}

bool InSyncedFolder(const std::wstring& folder) {
    if (IsWine()) return false;
    for (const wchar_t* v : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"}) {
        const std::wstring root = Env(v);
        if (!root.empty() && (Under(folder, root) || Lower(folder) == Lower(root))) return true;
    }
    std::wstring p = folder;
    while (p.size() > 3 && GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) p = p.substr(0, p.find_last_of(L'\\'));
    if (p.size() == 2) p += L'\\';
    static HMODULE cld = LoadLibraryExW(L"cldapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using InfoFn = HRESULT(WINAPI*)(LPCWSTR, int, void*, DWORD, DWORD*);
    auto info = cld ? (InfoFn)(void*)GetProcAddress(cld, "CfGetSyncRootInfoByPath") : nullptr;
    if (!info) return Synced(p);
    LONGLONG id = 0;
    DWORD n = 0;
    return SUCCEEDED(info(p.c_str(), 0 /* CF_SYNC_ROOT_INFO_BASIC */, &id, sizeof id, &n));
}

bool SyncPending(const std::wstring& path) {
    long s = PlaceholderState(path);
    if (s > 0) return (s & 0x1) && !(s & 0x8 /* IN_SYNC */);
    if (s != 0) return false;
    // A file just written into a synced folder is a plain file (state 0) until the sync client takes it in (measured:
    // about 2 s). Only when its folder is a placeholder: with Files On-Demand off every file stays 0.
    std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
    long d = dir.size() < path.size() ? PlaceholderState(dir) : -1;
    return d > 0 && (d & 0x1);
}

bool WaitFor(const std::function<bool()>& done, int ms) {
    DWORD start = GetTickCount();
    for (;;) {
        if (done()) return true;
        if ((int)(GetTickCount() - start) >= ms) return false;
        Sleep(250);
    }
}

bool Recycle(const std::wstring& path) {
    std::vector<wchar_t> from(path.begin(), path.end());
    from.push_back(0);
    from.push_back(0);  // double-NUL terminated list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.data();
    // FOF_ALLOWUNDO: Recycle Bin. FOF_WANTNUKEWARNING: if the bin cannot take it, the shell would ask before a hard
    // delete; with FOF_NOCONFIRMATION that question is answered "no", so nothing is deleted for good.
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
    if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) return false;
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
}

}  // namespace cloud
