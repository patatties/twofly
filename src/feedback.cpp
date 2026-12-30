#include "feedback.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>

#include <cstdint>
#include <cstdio>
#include <set>

#include "net.h"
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

bool ReadTail(const std::wstring& from, std::string* out) {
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
    *out = std::move(buf);
    return ok;
}

uint32_t Crc32(const std::string& s) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char ch : s) c = table[(c ^ ch) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void Put16(std::string& o, unsigned v) {
    o += (char)(v & 0xFF);
    o += (char)((v >> 8) & 0xFF);
}
void Put32(std::string& o, uint32_t v) {
    o += (char)(v & 0xFF);
    o += (char)((v >> 8) & 0xFF);
    o += (char)((v >> 16) & 0xFF);
    o += (char)((v >> 24) & 0xFF);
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
    // One plain .zip with every log in it. Written here, not with an external tar.exe: that is not there in Wine.
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const unsigned date = (unsigned)(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);
    const unsigned time = (unsigned)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    struct Entry {
        std::string name;
        uint32_t crc, size, off;
    };
    std::vector<Entry> entries;
    std::set<std::string> used;
    std::string z;
    for (const auto& f : files) {
        std::string data;
        if (!ReadTail(f.path, &data)) continue;
        data = util::Scrub(data);
        std::string name = util::N(f.shown.empty() ? f.path : f.shown);
        for (auto& c : name)
            if (c == '\\') c = '/';
        if (name.empty()) continue;
        std::string unique = name;
        for (int n = 2; used.count(unique); ++n)
            unique = name + " (" + std::to_string(n) + ")";
        used.insert(unique);
        const uint32_t crc = Crc32(data), size = (uint32_t)data.size(), off = (uint32_t)z.size();
        Put32(z, 0x04034b50u);
        Put16(z, 20);
        Put16(z, 0x0800);  // UTF-8 names
        Put16(z, 0);       // stored: no deflate needed, logs are small and every unzipper reads it
        Put16(z, time);
        Put16(z, date);
        Put32(z, crc);
        Put32(z, size);
        Put32(z, size);
        Put16(z, (unsigned)unique.size());
        Put16(z, 0);
        z += unique;
        z += data;
        entries.push_back({unique, crc, size, off});
    }
    if (entries.empty()) return false;
    const uint32_t cdOff = (uint32_t)z.size();
    for (const auto& e : entries) {
        Put32(z, 0x02014b50u);
        Put16(z, 20);
        Put16(z, 20);
        Put16(z, 0x0800);
        Put16(z, 0);
        Put16(z, time);
        Put16(z, date);
        Put32(z, e.crc);
        Put32(z, e.size);
        Put32(z, e.size);
        Put16(z, (unsigned)e.name.size());
        Put16(z, 0);
        Put16(z, 0);
        Put16(z, 0);
        Put16(z, 0);
        Put32(z, 0);
        Put32(z, e.off);
        z += e.name;
    }
    const uint32_t cdSize = (uint32_t)z.size() - cdOff;
    Put32(z, 0x06054b50u);
    Put16(z, 0);
    Put16(z, 0);
    Put16(z, (unsigned)entries.size());
    Put16(z, (unsigned)entries.size());
    Put32(z, cdSize);
    Put32(z, cdOff);
    Put16(z, 0);
    return util::WriteFile(zipPath, z);
}

bool Send(const std::string& text, const std::wstring& zipPath, std::string* err) {
    std::wstring url = util::W(update::FeedbackUrl());
    if (url.empty()) url = kWebhook;
    const std::string clean = util::Scrub(text);
    std::string content = clean.size() > 1800 ? clean.substr(0, 1800) + "..." : clean;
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
            *err = "logs too large";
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
        util::Log("feedback: dry-run, " + std::to_string(body.size()) + " bytes to feedback-dryrun.txt");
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
        *err = "invalid webhook";
        return false;
    }
    HINTERNET s = WinHttpOpen(L"twofly-feedback", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"twofly-feedback", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) {
        *err = "no network";
        return false;
    }
    WinHttpSetTimeouts(s, 5000, 5000, 60000, 30000);
    HINTERNET c = net::Connect(s, std::wstring(host, uc.dwHostNameLength), uc.nPort);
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
    if (!ok) *err = status ? "Discord answered with code " + std::to_string(status) : std::string("no connection to Discord");
    util::Log(ok ? "feedback sent" : "sending feedback failed: " + *err);
    return ok;
}

}  // namespace feedback
