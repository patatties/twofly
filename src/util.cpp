#include "util.h"

#include <shlobj.h>
#include <winhttp.h>

#include <cstdio>
#include <mutex>

namespace util {

std::wstring W(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string N(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::string Thousands(unsigned long long v) {
    std::string s = std::to_string(v);
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, ",");
    return s;
}

std::wstring DataDir() {
    static std::wstring dir;
    if (!dir.empty()) return dir;
    PWSTR docs = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) base = docs;
    if (docs) CoTaskMemFree(docs);
    if (base.empty()) {
        wchar_t buf[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
        base = std::wstring(buf, n) + L"\\Documents";
    }
    dir = base + L"\\My Games\\TwoFly";
    // Background tests: another folder for TwoFly's own files, so a test never touches the real ones.
    wchar_t test[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"TWOFLY_TEST_DATA", test, MAX_PATH);
    if (len && len < MAX_PATH) dir.assign(test, len);
    SHCreateDirectoryExW(nullptr, (dir + L"\\logs").c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, (dir + L"\\cache").c_str(), nullptr);
    return dir;
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return std::wstring(buf, n);
}

std::wstring ExeDir() {
    std::wstring p = ExePath();
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? L"." : p.substr(0, k);
}

namespace {
std::mutex g_logLock;
std::wstring g_logDir;
}  // namespace

std::wstring IniGet(const wchar_t* file, const std::wstring& section, const wchar_t* key, const wchar_t* def) {
    wchar_t buf[2048];
    GetPrivateProfileStringW(section.c_str(), key, def, buf, 2048, (DataDir() + L"\\" + file).c_str());
    return buf;
}

void IniSet(const wchar_t* file, const std::wstring& section, const wchar_t* key, const std::wstring& value) {
    std::wstring path = DataDir() + L"\\" + file;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) WriteFile(path, "\xFF\xFE");  // UTF-16 LE BOM
    WritePrivateProfileStringW(section.c_str(), key, value.c_str(), path.c_str());
}

void IniDeleteKey(const wchar_t* file, const std::wstring& section, const wchar_t* key) {
    std::wstring path = DataDir() + L"\\" + file;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        WritePrivateProfileStringW(section.c_str(), key, nullptr, path.c_str());
}

std::wstring LogDir() {
    std::lock_guard<std::mutex> lock(g_logLock);
    if (g_logDir.empty()) {
        std::wstring chosen = IniGet(L"twofly.ini", L"twofly", L"logdir");
        if (!chosen.empty() && SHCreateDirectoryExW(nullptr, chosen.c_str(), nullptr) != ERROR_BAD_PATHNAME &&
            (GetFileAttributesW(chosen.c_str()) & FILE_ATTRIBUTE_DIRECTORY) &&
            GetFileAttributesW(chosen.c_str()) != INVALID_FILE_ATTRIBUTES)
            g_logDir = chosen;
        else
            g_logDir = DataDir() + L"\\logs";
    }
    return g_logDir;
}

void SetLogDir(const std::wstring& dir) {
    IniSet(L"twofly.ini", L"twofly", L"logdir", dir);
    std::lock_guard<std::mutex> lock(g_logLock);
    g_logDir.clear();
}

void Log(const std::string& line) {
    std::wstring dir = LogDir();
    std::lock_guard<std::mutex> lock(g_logLock);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[32];
    std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d:%02d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    std::wstring path = dir + L"\\twofly.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string s = stamp + line + "\r\n";
    DWORD w;
    ::WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr);
    CloseHandle(h);
}

std::string ReadFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string s;
    char buf[65536];
    DWORD r;
    while (::ReadFile(h, buf, sizeof buf, &r, nullptr) && r) s.append(buf, r);
    CloseHandle(h);
    return s;
}

bool WriteFile(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    bool ok = ::WriteFile(h, text.data(), (DWORD)text.size(), &w, nullptr) && w == text.size();
    CloseHandle(h);
    return ok;
}

bool HttpsGet(const wchar_t* host, const std::wstring& path, std::string& body, int timeoutMs) {
    body.clear();
    bool ok = false;
    HINTERNET s = WinHttpOpen(L"twofly-launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET c = WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                    : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0,
                                0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        DWORD avail;
        while (WinHttpQueryDataAvailable(r, &avail) && avail) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(r, &chunk[0], avail, &got) || !got) break;
            body.append(chunk.data(), got);
            if (body.size() > (8u << 20)) break;
        }
        ok = status == 200;
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

bool ExtractResource(int id, const std::wstring& path) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!res) return false;
    HGLOBAL g = LoadResource(nullptr, res);
    DWORD size = SizeofResource(nullptr, res);
    const void* data = g ? LockResource(g) : nullptr;
    if (!data) return false;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeHigh == 0 &&
        fa.nFileSizeLow == size)
        return true;
    return WriteFile(path, std::string(static_cast<const char*>(data), size));
}

}  // namespace util
