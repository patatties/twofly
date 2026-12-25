#pragma once
// Paths and files, for what changes the games on the disk: location.cpp (moves them) and deletegame.cpp (deletes one).
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>

#include "cloud.h"
#include "util.h"

namespace files {

constexpr DWORD kNotHere = FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_OFFLINE;  // only online

inline std::wstring Low(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
inline bool Same(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
inline bool Under(const std::wstring& path, const std::wstring& dir) {
    const std::wstring d = Low(dir) + (dir.empty() || dir.back() == L'\\' ? L"" : L"\\");
    return path.size() > d.size() && Low(path).compare(0, d.size(), d) == 0;
}
inline std::wstring Leaf(const std::wstring& p) { return p.substr(p.find_last_of(L'\\') + 1); }  // npos + 1 = 0
inline std::wstring Parent(const std::wstring& p) {
    const size_t k = p.find_last_of(L'\\');
    return k == std::wstring::npos ? std::wstring() : k == 2 ? p.substr(0, 3) : p.substr(0, k);
}
inline std::wstring Long(const std::wstring& p) { return p.compare(0, 2, L"\\\\") == 0 ? p : L"\\\\?\\" + p; }
inline DWORD Attr(const std::wstring& p) { return GetFileAttributesW(Long(p).c_str()); }
inline bool Exists(const std::wstring& p) { return Attr(p) != INVALID_FILE_ATTRIBUTES; }

inline std::wstring Full(std::wstring p) {
    std::replace(p.begin(), p.end(), L'/', L'\\');
    wchar_t buf[2048];
    const DWORD n = GetFullPathNameW(p.c_str(), 2048, buf, nullptr);
    if (n && n < 2048) p.assign(buf, n);
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    return p;
}

inline bool OfWindows(const std::wstring& p) {
    wchar_t windows[MAX_PATH] = L"";
    GetWindowsDirectoryW(windows, MAX_PATH);
    if (Same(p, windows) || Under(p, windows)) return true;
    for (const wchar_t* v : {L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432", L"ProgramData"}) {
        wchar_t d[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(v, d, MAX_PATH);
        if (n && n < MAX_PATH && (Same(p, d) || Under(p, d))) return true;
    }
    return false;
}

// A relative path that stays inside: files are deleted by it.
inline bool Inside(const std::wstring& rel) {
    if (rel.empty() || rel.front() == L'\\' || rel.find(L':') != std::wstring::npos || rel.find(L'/') != std::wstring::npos) return false;
    return (L"\\" + rel + L"\\").find(L"\\..\\") == std::wstring::npos;
}

inline bool IsExe(const std::wstring& p) { return p.size() > 4 && Same(p.substr(p.size() - 4), L".exe"); }

struct Info {
    uint64_t size = 0, time = 0;
    DWORD attr = 0;
};
inline bool Stat(const std::wstring& path, Info* e) {  // false: there is no such file
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(Long(path).c_str(), GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    e->size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    e->time = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
    e->attr = fa.dwFileAttributes;
    return true;
}

// A link to another place (junction, symbolic link): what it points to is not the game's, and must never be deleted. The
// placeholders of OneDrive are no links. Wine shows a link of the Mac to a folder like this, without saying which kind.
inline bool IsLink(const WIN32_FIND_DATAW& fd) {
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (IsReparseTagNameSurrogate(fd.dwReserved0) || cloud::IsWine());
}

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

inline bool DiskFull(DWORD e) { return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL; }

inline std::string Reason(DWORD e) {
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_USER_MAPPED_FILE)
        return "Another program still uses its files, or Windows protects them.";
    if (DiskFull(e)) return "The disk is full.";
    if ((e >= 362 && e <= 398) || e == 426 || e == 434) return "OneDrive could not download its files. Is there an internet connection?";  // ERROR_CLOUD_FILE_*
    return "Windows gives error " + std::to_string(e) + ".";
}

inline std::wstring PcName() {  // My Games may be synced between PCs
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(pc, &n);
    return pc[0] ? pc : L"pc";
}

}  // namespace files
