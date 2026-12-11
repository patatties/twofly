#include "feedback.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>

#include <cstdio>

#include "update.h"
#include "util.h"

namespace feedback {
namespace {

const wchar_t kWebhook[] =
    L"https://discord.com/api/webhooks/1581058737307648110/"
    L"Q_kCcGI75ozplznBL3kcnR7Co0I49MPmHyXSlIdnrwq4QbtkyWshUka9rkTpxMOrdSAA";

constexpr unsigned long long kTailBytes = 1024 * 1024;

std::string JsonEscape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += (char)c;
                }
        }
    }
    return out;
}

bool CopyTail(const std::wstring& from, const std::wstring& to) {
    HANDLE in = CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(in, &size);
    LARGE_INTEGER start{};
    start.QuadPart = size.QuadPart > (LONGLONG)kTailBytes ? size.QuadPart - (LONGLONG)kTailBytes : 0;
    SetFilePointerEx(in, start, nullptr, FILE_BEGIN);
    std::string buf((size_t)(size.QuadPart - start.QuadPart), '\0');
    DWORD got = 0;
    bool ok = buf.empty() || ReadFile(in, &buf[0], (DWORD)buf.size(), &got, nullptr);
    CloseHandle(in);
    buf.resize(got);
    return ok && util::WriteFile(to, buf);
}

std::wstring Env(const wchar_t* name) {
    wchar_t buf[64];
    DWORD n = GetEnvironmentVariableW(name, buf, 64);
    return n && n < 64 ? std::wstring(buf, n) : std::wstring();
}

}  // namespace

std::vector<LogFile> CollectLogs(const std::vector<std::wstring>& folders) {
    std::vector<LogFile> out;
    for (const auto& dir : folders) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.log").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        std::wstring tail = dir.substr(dir.find_last_of(L'\\') + 1);
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            unsigned long long size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            std::wstring shown = tail + L"_" + fd.cFileName;
            for (auto& c : shown)
                if (c == L' ') c = L'-';
            out.push_back({dir + L"\\" + fd.cFileName, shown, size < kTailBytes ? size : kTailBytes});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return out;
}

bool Zip(const std::vector<LogFile>& files, const std::wstring& zipPath) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring stage = std::wstring(tmp) + L"twofly-feedback";
    SHCreateDirectoryExW(nullptr, stage.c_str(), nullptr);
    for (const auto& f : files) CopyTail(f.path, stage + L"\\" + f.shown);
    DeleteFileW(zipPath.c_str());
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring tar = std::wstring(sys) + L"\\tar.exe";
    std::wstring cmd = L"\"" + tar + L"\" -a -c -f \"" + zipPath + L"\" -C \"" + stage + L"\" .";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    DWORD code = 1;
    if (CreateProcessW(tar.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    for (const auto& f : files) DeleteFileW((stage + L"\\" + f.shown).c_str());
    RemoveDirectoryW(stage.c_str());
    return code == 0 && GetFileAttributesW(zipPath.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool Send(const std::string& text, const std::wstring& zipPath, std::string* err) {
    std::wstring url = util::W(update::FeedbackUrl());
    if (url.empty()) url = kWebhook;
    std::string content = text.size() > 1800 ? text.substr(0, 1800) + "..." : text;
    const std::string boundary = "----twofly5e2b8c41";
    std::string body;
    body += "--" + boundary +
            "\r\nContent-Disposition: form-data; name=\"payload_json\"\r\n"
            "Content-Type: application/json\r\n\r\n";
    body += "{\"username\":\"twofly feedback\",\"allowed_mentions\":{\"parse\":[]},\"content\":\"" +
            JsonEscape(content) + "\"}\r\n";
    if (!zipPath.empty()) {
        std::string zip = util::ReadFile(zipPath);
        if (zip.size() > 9 * 1024 * 1024) {
            *err = "logs te groot";
            return false;
        }
        body += "--" + boundary +
                "\r\nContent-Disposition: form-data; name=\"files[0]\"; filename=\"logs.zip\"\r\n"
                "Content-Type: application/zip\r\n\r\n" +
                zip + "\r\n";
    }
    body += "--" + boundary + "--\r\n";

    if (Env(L"TWOFLY_FEEDBACK_DRYRUN") == L"1") {
        std::string dump = "POST " + util::N(url.substr(0, url.find(L"/webhooks/") + 10)) + "...\r\n" +
                           "Content-Type: multipart/form-data; boundary=" + boundary + "\r\n\r\n" + body;
        util::WriteFile(util::DataDir() + L"\\feedback-dryrun.txt", dump);
        util::Log("feedback: dry-run, " + std::to_string(body.size()) + " bytes naar feedback-dryrun.txt");
        return true;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[128], path[512];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 128;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 512;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        *err = "ongeldige webhook";
        return false;
    }
    HINTERNET s = WinHttpOpen(L"twofly-feedback", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"twofly-feedback", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        *err = "geen netwerk";
        return false;
    }
    WinHttpSetTimeouts(s, 5000, 5000, 60000, 30000);
    HINTERNET c = WinHttpConnect(s, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", std::wstring(path, uc.dwUrlPathLength).c_str(), nullptr,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                    : nullptr;
    std::wstring headers = L"Content-Type: multipart/form-data; boundary=" + util::W(boundary);
    DWORD status = 0;
    if (r && WinHttpSendRequest(r, headers.c_str(), (DWORD)-1, &body[0], (DWORD)body.size(), (DWORD)body.size(), 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    bool ok = status >= 200 && status < 300;
    if (!ok) *err = status ? "Discord gaf code " + std::to_string(status) : std::string("geen verbinding met Discord");
    util::Log(ok ? "feedback verstuurd" : "feedback versturen mislukt: " + *err);
    return ok;
}

}  // namespace feedback
