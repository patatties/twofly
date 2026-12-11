#include "update.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>

#include <cstdio>
#include <mutex>
#include <sstream>
#include <vector>

#include "games.h"
#include "util.h"

namespace update {
namespace {

const wchar_t kDefaultBase[] = L"https://github.com/patatties/twofly/releases/latest/download/";
constexpr DWORD kTimeoutMs = 3000;
constexpr size_t kMaxAsset = 64u << 20;

std::wstring Env(const wchar_t* name) {
    wchar_t buf[2048];
    DWORD n = GetEnvironmentVariableW(name, buf, 2048);
    return n && n < 2048 ? std::wstring(buf, n) : std::wstring();
}

// GET of a full http(s) URL. Follows redirects (github.com -> objects.githubusercontent.com).
bool HttpGet(const std::wstring& url, std::string* body, size_t maxBytes) {
    body->clear();
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256], path[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    HINTERNET s = WinHttpOpen(L"twofly-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"twofly-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs * 10);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         secure ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) {
                    ok = false;
                    break;
                }
                if (!avail) break;
                size_t old = body->size();
                if (old + avail > maxBytes) {
                    ok = false;
                    break;
                }
                body->resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(r, &(*body)[old], avail, &got)) {
                    ok = false;
                    break;
                }
                body->resize(old + got);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

// The release folder: GitHub by default, TWOFLY_UPDATE_URL (http(s) URL or a local folder) for tests.
bool Fetch(const std::string& asset, std::string* body, size_t maxBytes) {
    std::wstring base = Env(L"TWOFLY_UPDATE_URL");
    if (base.empty()) base = kDefaultBase;
    if (base.rfind(L"http://", 0) != 0 && base.rfind(L"https://", 0) != 0) {
        if (base.back() != L'\\' && base.back() != L'/') base += L"\\";
        *body = util::ReadFile(base + util::W(asset));
        return !body->empty() && body->size() <= maxBytes;
    }
    if (base.back() != L'/') base += L"/";
    return HttpGet(base + util::W(asset), body, maxBytes);
}

bool SafeName(const std::string& s) {
    if (s.empty() || s.size() > 128) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) return false;
    return true;
}

// "cache\foo.dll", "data/x.txt": relative, no "..", no drive.
bool SafePath(std::string& p) {
    for (char& c : p)
        if (c == '/') c = '\\';
    if (p.empty() || p.size() > 200 || p[0] == '\\' || p.find(':') != std::string::npos ||
        p.find("..") != std::string::npos)
        return false;
    for (char c : p)
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_' || c == '\\' || c == ' ')) return false;
    return true;
}

struct FileLine {
    std::string sha, path, asset;
    unsigned long long size = 0;
};

struct Manifest {
    std::string feedback;
    std::string version, launcherVersion, launcherSha, launcherAsset;
    unsigned long long launcherSize = 0;
    std::vector<FileLine> files;
};

bool ParseManifest(const std::string& text, Manifest* m) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "version") {
            ls >> m->version;
        } else if (kind == "feedback") {
            std::string u;
            ls >> u;
            if (u.rfind("https://discord.com/api/webhooks/", 0) == 0) m->feedback = u;
        } else if (kind == "launcher") {
            std::string v, sha, asset;
            unsigned long long size = 0;
            ls >> v >> sha >> size >> asset;
            if (!v.empty() && sha.size() == 64 && size > 0 && size <= kMaxAsset && SafeName(asset)) {
                m->launcherVersion = v;
                m->launcherSha = sha;
                m->launcherSize = size;
                m->launcherAsset = asset;
            }
        } else if (kind == "file") {
            FileLine f;
            ls >> f.sha >> f.size;
            ls >> std::ws;
            // the path may contain spaces: everything up to the last word (the asset name)
            std::string rest;
            std::getline(ls, rest);
            size_t sp = rest.find_last_of(' ');
            if (sp == std::string::npos) continue;
            f.path = rest.substr(0, sp);
            f.asset = rest.substr(sp + 1);
            while (!f.path.empty() && f.path.back() == ' ') f.path.pop_back();
            if (f.sha.size() == 64 && f.size <= kMaxAsset && SafePath(f.path) && SafeName(f.asset))
                m->files.push_back(f);
        }
    }
    return !m->version.empty();
}

bool HasHash(const std::wstring& path, unsigned long long size, const std::string& sha) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    if ((((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow) != size) return false;
    return Sha256Hex(util::ReadFile(path)) == sha;
}

std::mutex g_lock;
std::string g_latest, g_feedback;

void Remember(const Manifest& m) {
    std::lock_guard<std::mutex> l(g_lock);
    g_latest = m.launcherVersion.empty() ? m.version : m.launcherVersion;
    if (!m.feedback.empty()) g_feedback = m.feedback;
}

}  // namespace

std::string LatestVersion() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_latest;
}

std::string FeedbackUrl() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_feedback;
}

bool Check(std::string* latest) {
    std::string text;
    Manifest m;
    if (!Fetch("twofly-manifest.txt", &text, 64 * 1024) || !ParseManifest(text, &m)) return false;
    Remember(m);
    *latest = LatestVersion();
    return true;
}

std::string Sha256Hex(const std::string& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        BCryptHashData(hash, (PUCHAR)data.data(), (ULONG)data.size(), 0);
        BCryptFinishHash(hash, digest, sizeof digest, 0);
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    char hex[65];
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

void CleanupOld() {
    std::wstring exe = util::ExePath();
    DeleteFileW((exe + L".old").c_str());
    DeleteFileW((exe + L".new").c_str());
}

Result Run(const std::string& current, const std::function<bool()>& mayRestart, std::string* msg, bool userClick) {
    if (current.find("-dev") != std::string::npos || (!userClick && Env(L"TWOFLY_SELFUPDATED") == L"1") ||
        Env(L"TWOFLY_NOUPDATE") == L"1") {
        *msg = "";
        util::Log("update: overgeslagen (dev-build, net bijgewerkt of TWOFLY_NOUPDATE)");
        return Result::Skipped;
    }
    std::string text;
    Manifest m;
    if (!Fetch("twofly-manifest.txt", &text, 64 * 1024) || !ParseManifest(text, &m)) {
        util::Log("update: geen update-informatie (offline of geen release)");
        *msg = "";
        return Result::Offline;
    }
    Remember(m);

    // 1. Separate files under My Games\TwoFly: download what differs into update-staging, then apply all.
    std::wstring data = util::DataDir(), staging = data + L"\\update-staging";
    std::vector<std::pair<std::wstring, std::wstring>> moves;  // staged -> target
    bool filesOk = true;
    for (const auto& f : m.files) {
        std::wstring target = data + L"\\" + util::W(f.path);
        if (HasHash(target, f.size, f.sha)) continue;
        std::string body;
        if (!Fetch(f.asset, &body, kMaxAsset) || body.size() != f.size || Sha256Hex(body) != f.sha) {
            util::Log("update: download mislukt of hash klopt niet: " + f.asset + ", bestanden niet bijgewerkt");
            filesOk = false;
            break;
        }
        SHCreateDirectoryExW(nullptr, staging.c_str(), nullptr);
        std::wstring staged = staging + L"\\" + util::W(f.asset);
        if (!util::WriteFile(staged, body)) {
            filesOk = false;
            break;
        }
        moves.emplace_back(staged, target);
    }
    int applied = 0;
    if (filesOk) {
        for (const auto& mv : moves) {
            std::wstring dir = mv.second.substr(0, mv.second.find_last_of(L'\\'));
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            if (MoveFileExW(mv.first.c_str(), mv.second.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
                ++applied;
            else
                util::Log("update: plaatsen mislukt: " + util::N(mv.second));
        }
        if (applied) util::Log("update: " + std::to_string(applied) + " bestand(en) bijgewerkt");
    } else {
        for (const auto& mv : moves) DeleteFileW(mv.first.c_str());
    }
    RemoveDirectoryW(staging.c_str());

    // 2. The exe itself.
    std::wstring exe = util::ExePath();
    std::string mine = util::ReadFile(exe);
    if (m.launcherSha.empty() || Sha256Hex(mine) == m.launcherSha ||
        games::CompareVersions(m.launcherVersion, current) < 0) {
        util::Log("update: TwoFly is up-to-date (" + current + ", release " + m.version + ")");
        *msg = filesOk ? (applied ? "bestanden bijgewerkt" : "") : "update mislukt (zie log)";
        return filesOk ? (applied ? Result::FilesUpdated : Result::UpToDate) : Result::Failed;
    }
    std::string body;
    if (!Fetch(m.launcherAsset, &body, kMaxAsset) || body.size() != m.launcherSize ||
        Sha256Hex(body) != m.launcherSha) {
        util::Log("update: download van " + m.launcherAsset + " mislukt of hash klopt niet");
        *msg = "update mislukt (zie log)";
        return Result::Failed;
    }
    std::wstring fresh = exe + L".new", old = exe + L".old";
    if (!util::WriteFile(fresh, body)) {
        util::Log("update: kan " + util::N(fresh) + " niet schrijven (map alleen-lezen?)");
        *msg = "update mislukt: map alleen-lezen";
        return Result::Failed;
    }
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        util::Log("update: kan de draaiende exe niet hernoemen, fout " + std::to_string(GetLastError()));
        DeleteFileW(fresh.c_str());
        *msg = "update mislukt (zie log)";
        return Result::Failed;
    }
    if (!MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        util::Log("update: nieuwe exe plaatsen mislukt, oude teruggezet");
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(fresh.c_str());
        *msg = "update mislukt (zie log)";
        return Result::Failed;
    }
    util::Log("update: TwoFly bijgewerkt van " + current + " naar " + m.launcherVersion);
    if (!mayRestart()) {
        *msg = "v" + m.launcherVersion + " staat klaar voor de volgende start";
        return Result::FilesUpdated;
    }
    SetEnvironmentVariableW(L"TWOFLY_SELFUPDATED", L"1");
    std::wstring cmd = GetCommandLineW();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        util::Log("update: herstart mislukt, fout " + std::to_string(GetLastError()));
        SetEnvironmentVariableW(L"TWOFLY_SELFUPDATED", nullptr);
        *msg = "v" + m.launcherVersion + " staat klaar voor de volgende start";
        return Result::FilesUpdated;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    util::Log("update: herstart als v" + m.launcherVersion);
    *msg = "herstarten...";
    return Result::Restarting;
}

}  // namespace update
