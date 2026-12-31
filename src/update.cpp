#include "update.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>

#include <cstdio>
#include <ctime>
#include <cwctype>
#include <iterator>
#include <mutex>
#include <sstream>
#include <vector>

#include "cloud.h"
#include "download.h"
#include "exefile.h"
#include "gameupdate.h"
#include "games.h"
#include "net.h"
#include "releases.h"
#include "updates.h"
#include "util.h"

namespace update {
namespace {

const wchar_t kDefaultBase[] = L"https://github.com/patatties/twofly/releases/latest/download/";
constexpr char kOwnRepo[] = "twofly";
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
    HINTERNET c = net::Connect(s, host, uc.nPort);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         secure ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    net::StayLocal(r);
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

// Asks for the update list now, and takes from it what it says about TwoFly itself.
void Listed(bool userClick) {
    if (!Env(L"TWOFLY_UPDATE_URL").empty() && Env(L"TWOFLY_TESTMODE") != L"1") return;
    releases::Query q;
    q.notBefore = std::time(nullptr);
    q.github = userClick;
    updates::Repo own;
    if (!updates::Refresh(q.notBefore) || !updates::Get(kOwnRepo, &own)) return;
    releases::Ask(kOwnRepo, &q);  // once a day this also looks at GitHub, and when that has another version Fetch goes there
}

// The release folder: by the update list (then every file has the size and SHA-256 that are in it), else GitHub.
// TWOFLY_UPDATE_URL (http(s) URL or a local folder) stands in for GitHub in tests.
bool Fetch(const std::string& asset, std::string* body, size_t maxBytes) {
    std::wstring base = Env(L"TWOFLY_UPDATE_URL");
    if ((base.empty() || Env(L"TWOFLY_TESTMODE") == L"1") && updates::File(util::N(kDefaultBase) + asset, body, maxBytes)) return true;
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

using exefile::kNote;

// The file without the note after it. A note inside a signature stays: without it the file would be no release either.
std::string ReadBare(const std::wstring& path) {
    std::string body = util::ReadFile(path);
    if (body.size() > kNote && exefile::NoteAt(body) == body.size() - kNote) body.resize(body.size() - kNote);
    return body;
}

bool HasHash(const std::wstring& path, unsigned long long size, const std::string& sha) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    const unsigned long long have = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (have != size && have != size + kNote) return false;
    const std::string body = have == size ? util::ReadFile(path) : ReadBare(path);
    return body.size() == size && Sha256Hex(body) == sha;
}

// Every released TwoFly.exe (GitHub asset digests). A OneDrive conflict copy is only recycled when it is exactly one
// of these (or the launcher of a manifest seen later, kept in cache\twofly-releases.txt) and not newer than the
// running TwoFly. New releases need no line here: they arrive through the manifest.
struct Known {
    std::string version, sha;
    unsigned long long size = 0;
};
const Known kReleased[] = {
    {"0.4.3", "e37ec5f73c5997fa67aa16be7aa4944206e77083495519b9d43d92a2ddf2e107", 3072512},
    {"0.4.2", "242bf2c74d372ea9dbf9d28a133a44049eb2fd14475108a3e4c6c11eab28afc0", 3039744},
    {"0.4.1", "be30fff7329d15db6596bb255d41bb2d0c0887c2b7a563683285095a6e1a9c49", 2997248},
    {"0.4.0", "f7de7fa46e06f13c6fd2d3c8adaaab8d2c3eea6671aea8faa6fa0b432443f0d0", 2909184},
    {"0.3.1", "b1d9dd294a3cef928f97ea91ea3e90ed1dad145942f4518e07b4fd9fd2383616", 2567680},
    {"0.3.0", "1962e37b48a0e069b4a47af5f7cce2298484ffcaa4b7eb255a285ce4516b7ab7", 2482688},
    {"0.2.3", "4d19836bd78766de300d8068f584096516b964428c329107763673386cb8c6cd", 2477056},
    {"0.2.2", "c4349deccb7e649d1cdaac0e59790ff57590833efb737d764a18da4104e36c17", 2396160},
    {"0.2.1", "df3cf07241b05f675396253d98e7c4cf8a128c53d23bd6650a6a7ad831080196", 2338816},
    {"0.2.0", "2caab4b526130bae8cc9532c3b7a516939ed8f206f2e995b3d7f6bb745902b81", 2058240},
    {"0.1.0", "ee2bf1bdf56d3a1ea36926a0bbfe971bee84ab101c499d8f1e379789ef9207c4", 1354752},
};

std::wstring KnownCache() { return util::DataDir() + L"\\cache\\twofly-releases.txt"; }

std::vector<Known> KnownReleases() {
    std::vector<Known> all(std::begin(kReleased), std::end(kReleased));
    std::istringstream in(util::ReadFile(KnownCache()));
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        Known k;
        ls >> k.version >> k.sha >> k.size;
        if (!k.version.empty() && k.sha.size() == 64 && k.size) all.push_back(k);
    }
    return all;
}

// Keeps the launcher line of a manifest, so later builds still know that release's exe.
void RememberRelease(const std::string& version, const std::string& sha, unsigned long long size) {
    if (version.empty() || sha.size() != 64 || !size) return;
    for (const auto& k : KnownReleases())
        if (k.sha == sha) return;
    std::string text = util::ReadFile(KnownCache());
    if (text.size() > 64 * 1024) return;
    util::WriteFile(KnownCache(), text + version + " " + sha + " " + std::to_string(size) + "\n");
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// "TwoFly-Gaming-Pc.exe" next to "TwoFly.exe": the name OneDrive gives the losing side of a sync conflict.
bool ConflictName(const std::wstring& name, const std::wstring& stem) {
    std::wstring n = Lower(name), s = Lower(stem) + L"-";
    return n.size() > s.size() + 4 && n.compare(0, s.size(), s) == 0 && n.compare(n.size() - 4, 4, L".exe") == 0;
}

// Recycles OneDrive conflict copies of TwoFly next to it: only "<stem>-<anything>.exe" whose size and SHA-256 are
// exactly those of a released TwoFly.exe not newer than the running one. Everything else stays, and is logged: also a signed
// copy with a note, because no manifest knows its hash.
void CleanupConflictCopies(const std::string& current) {
    std::wstring exe = util::ExePath();
    size_t slash = exe.find_last_of(L'\\');
    std::wstring dir = exe.substr(0, slash), name = exe.substr(slash + 1);
    size_t dot = name.find_last_of(L'.');
    std::wstring stem = dot == std::wstring::npos ? name : name.substr(0, dot);
    std::vector<Known> known;
    for (const auto& k : KnownReleases())
        if (games::CompareVersions(k.version, current) <= 0) known.push_back(k);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\" + stem + L"-*.exe").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring file = fd.cFileName;
        if (!ConflictName(file, stem) || Lower(file) == Lower(name)) continue;
        std::wstring path = dir + L"\\" + file;
        std::string label = util::N(file);
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE)) {
            util::Log("update: " + label + " left alone (only online in OneDrive, not opened)");
            continue;
        }
        unsigned long long size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        const Known* match = nullptr;
        bool sizeFits = false;
        for (const auto& k : known) sizeFits |= k.size == size || k.size + kNote == size;
        if (sizeFits) {
            const std::string bare = ReadBare(path), sha = Sha256Hex(bare);
            for (const auto& k : known)
                if (k.size == bare.size() && k.sha == sha) match = &k;
        }
        if (!match) {
            util::Log("update: " + label + " left alone (not a released TwoFly.exe up to v" + current + ")");
            continue;
        }
        if (gameupdate::RunningFrom(path)) {
            util::Log("update: " + label + " (TwoFly v" + match->version + ") left alone: it is running");
            continue;
        }
        if (cloud::Recycle(path) == cloud::Binned::Yes)
            util::Log("update: " + label + " is a OneDrive conflict copy of TwoFly v" + match->version +
                      ", moved to the Recycle Bin");
        else
            util::Log("update: " + label + " (TwoFly v" + match->version + ") could not be moved to the Recycle Bin");
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// The exe on disk is the release already (another PC or OneDrive put it there).
bool ExeIs(const std::wstring& exe, unsigned long long size, const std::string& sha) { return HasHash(exe, size, sha); }

// The sync is not done with the exe. Test: TWOFLY_TEST_SYNCPENDING=1 (with TWOFLY_TESTMODE=1) acts as if it never finishes.
bool SyncBusy(const std::wstring& exe) {
    return cloud::SyncPending(exe) || (Env(L"TWOFLY_TESTMODE") == L"1" && Env(L"TWOFLY_TEST_SYNCPENDING") == L"1");
}

// Background tests: TWOFLY_TEST_FAILAT=!<step> ends TwoFly there as if it was killed (update-written, update-linked, update-moved),
// and "nolink" takes the route of a disk without hard links.
bool TestAt(const wchar_t* what) { return Env(L"TWOFLY_TESTMODE") == L"1" && Env(L"TWOFLY_TEST_FAILAT").find(what) != std::wstring::npos; }
void Step(const wchar_t* name) {
    if (TestAt((std::wstring(L"!") + name).c_str())) TerminateProcess(GetCurrentProcess(), 9);
}

// The whole file is on the disk before it gets the name of the exe: a power cut must not leave an exe of zeros.
bool WriteFresh(const std::wstring& path, const std::string& body) {
    // A reader can briefly keep the .new left by an interrupted update open, even through CleanupOld.
    HANDLE h = INVALID_HANDLE_VALUE;
    cloud::WaitFor([&] {
        h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION;
    }, 2000);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(h, body.data(), (DWORD)body.size(), &w, nullptr) && w == body.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str());
    else Step(L"update-written");
    return ok;
}

// <exe>.new takes the place of the exe (which may be running), and that becomes <exe>.old. Where the disk can do it (NTFS)
// there is a TwoFly.exe at every moment: .old is a second name of the same file, and .new takes the first name over in one
// step. Elsewhere, and under Wine, the exe is renamed first. "" or what went wrong; the exe is then as it was.
std::string SwapIn(const std::wstring& exe) {
    const std::wstring fresh = exe + L".new", old = exe + L".old";
    DeleteFileW(old.c_str());
    if (!cloud::IsWine() && !TestAt(L"nolink") && !(GetFileAttributesW(exe.c_str()) & FILE_ATTRIBUTE_READONLY) &&
        CreateHardLinkW(old.c_str(), exe.c_str(), nullptr)) {
        Step(L"update-linked");
        if (MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) return {};
        DeleteFileW(old.c_str());
    }
    std::string wrong;
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        wrong = "cannot rename the running exe, error " + std::to_string(GetLastError());
    } else {
        Step(L"update-moved");
        if (MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) return {};
        wrong = "putting the new exe in place failed, old one restored";
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    DeleteFileW(fresh.c_str());
    return wrong;
}

// TwoFly 0.5.1 to 0.7.0 put their note behind every new exe, also behind a signed one, and that breaks its signature. As soon as
// the link is in the settings the note has no use there: the file becomes what was signed. This TwoFly just runs on.
// What does not work now (a folder that cannot be written, a sync that is busy) waits for the next start.
void DropNote() {
    const std::wstring exe = util::ExePath(), fresh = exe + L".new", old = exe + L".old";
    const std::string mine = util::ReadFile(exe);
    size_t size = 0;
    if (!exefile::NoteAfterSignature(mine, &size)) return;
    const std::string name = util::N(exe), what = "update: the note behind " + name + " breaks its signature, ";
    if (!download::NoteIsKept(exefile::NoteText(mine))) return util::Log(what + "but its link is not in the settings: it stays");
    if (cloud::Synced(exe) && SyncBusy(exe)) return util::Log(what + "but the sync is still busy: next start");
    // The TwoFly that wrote this file may still be closing: it runs from .old.
    if (!cloud::WaitFor([&] { return DeleteFileW(old.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND; }, 15000))
        return util::Log(what + "but the previous one is still in use: next start");
    if (!WriteFresh(fresh, mine.substr(0, size))) return util::Log(what + "but the folder cannot be written: next start");
    if (util::ReadFile(exe) != mine) {  // the sync brought another one
        DeleteFileW(fresh.c_str());
        return util::Log(what + "but the file has just changed: next start");
    }
    const std::string wrong = SwapIn(exe);
    util::Log(wrong.empty() ? "update: " + name + " is again as it was signed, without the note behind it" : what + "but " + wrong);
}

std::wstring PostponeFile() { return util::DataDir() + L"\\cache\\update-postponed.txt"; }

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

std::string ExeNote() {
    static const std::string note = exefile::NoteText(util::ReadFile(util::ExePath()));
    return note;
}

std::string FeedbackUrl() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_feedback;
}

bool Check(std::string* latest) {
    std::string text;
    Manifest m;
    Listed(true);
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

bool HttpGetUrl(const std::wstring& url, std::string* body, size_t maxBytes) {
    return updates::File(util::N(url), body, maxBytes) || HttpGet(util::W(updates::Pinned(util::N(url))), body, maxBytes);
}

void CleanupOld() {
    std::wstring exe = util::ExePath();
    DeleteFileW((exe + L".old").c_str());
    DeleteFileW((exe + L".new").c_str());
}

namespace {

Result Update(const std::string& current, const std::function<bool()>& mayRestart, std::string* msg, bool userClick) {
    if (current.find("-dev") != std::string::npos || (!userClick && Env(L"TWOFLY_SELFUPDATED") == L"1") ||
        Env(L"TWOFLY_NOUPDATE") == L"1") {
        if (!userClick) CleanupConflictCopies(current);
        *msg = "";
        util::Log("update: skipped (dev build, just updated or TWOFLY_NOUPDATE)");
        return Result::Skipped;
    }
    std::string text;
    Manifest m;
    Listed(userClick);
    if (!Fetch("twofly-manifest.txt", &text, 64 * 1024) || !ParseManifest(text, &m)) {
        if (!userClick) CleanupConflictCopies(current);
        util::Log("update: no update information (offline or no release)");
        *msg = "";
        return Result::Offline;
    }
    Remember(m);
    RememberRelease(m.launcherVersion, m.launcherSha, m.launcherSize);
    if (!userClick) CleanupConflictCopies(current);

    // 1. Separate files under My Games\TwoFly: download what differs into update-staging, then apply all.
    std::wstring data = util::DataDir(), staging = data + L"\\update-staging";
    std::vector<std::pair<std::wstring, std::wstring>> moves;  // staged -> target
    bool filesOk = true;
    for (const auto& f : m.files) {
        std::wstring target = data + L"\\" + util::W(f.path);
        if (HasHash(target, f.size, f.sha)) continue;
        std::string body;
        if (!Fetch(f.asset, &body, kMaxAsset) || body.size() != f.size || Sha256Hex(body) != f.sha) {
            util::Log("update: download failed or its hash is wrong: " + f.asset + ", files not updated");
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
                util::Log("update: putting in place failed: " + util::N(mv.second));
        }
        if (applied) util::Log("update: " + std::to_string(applied) + " file(s) updated");
    } else {
        for (const auto& mv : moves) DeleteFileW(mv.first.c_str());
    }
    RemoveDirectoryW(staging.c_str());

    // 2. The exe itself.
    std::wstring exe = util::ExePath();
    const bool newer = !m.launcherSha.empty() && games::CompareVersions(m.launcherVersion, current) > 0;
    auto upToDate = [&] {
        util::Log("update: TwoFly is up to date (" + current + ", release " + m.version + ")");
        *msg = filesOk ? (applied ? "files updated" : "") : "update failed (see the log)";
        return filesOk ? (applied ? Result::FilesUpdated : Result::UpToDate) : Result::Failed;
    };
    // Starts the exe on disk (the new version) and tells the caller to exit.
    auto restart = [&]() -> Result {
        DeleteFileW(PostponeFile().c_str());
        if (!mayRestart()) {
            *msg = "v" + m.launcherVersion + " is ready for the next start";
            return Result::FilesUpdated;
        }
        // On a Mac the launcher starts it when it finds this file (macos/TwoFly.sh); older launchers do not set the variable.
        const std::wstring mac = Env(L"TWOFLY_MAC_RESTART");
        if (!mac.empty() && util::WriteFile(mac, m.launcherVersion + "\n")) {
            util::Log("update: the Mac launcher starts v" + m.launcherVersion);
            *msg = "restarting...";
            return Result::Restarting;
        }
        SetEnvironmentVariableW(L"TWOFLY_SELFUPDATED", L"1");
        std::wstring cmd = GetCommandLineW();
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            util::Log("update: restart failed, error " + std::to_string(GetLastError()));
            SetEnvironmentVariableW(L"TWOFLY_SELFUPDATED", nullptr);
            *msg = "v" + m.launcherVersion + " is ready for the next start";
            return Result::FilesUpdated;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        util::Log("update: restarting as v" + m.launcherVersion);
        *msg = "restarting...";
        return Result::Restarting;
    };
    // Another PC or the sync (OneDrive) already put the release here: write nothing, so the sync sees no second
    // edit of the same file (that is what makes OneDrive keep "TwoFly-<PC name>.exe" next to it).
    auto delivered = [&](const char* when) {
        util::Log(std::string("update: ") + util::N(exe) + " already is v" + m.launcherVersion + " " + when +
                  ": nothing written, starting it");
        return restart();
    };
    if (m.launcherSha.empty() || !newer) return upToDate();
    if (ExeIs(exe, m.launcherSize, m.launcherSha)) return delivered("on disk");

    std::string body;
    if (!Fetch(m.launcherAsset, &body, kMaxAsset) || body.size() != m.launcherSize ||
        Sha256Hex(body) != m.launcherSha) {
        util::Log("update: download of " + m.launcherAsset + " failed or its hash is wrong");
        *msg = "update failed (see the log)";
        return Result::Failed;
    }
    // A signed copy with a note (exefile.h) has a hash of its own: it is the release when it is the same program.
    auto arrived = [&] { return ExeIs(exe, m.launcherSize, m.launcherSha) || exefile::SameProgram(util::ReadFile(exe), body); };
    if (arrived()) return delivered("on disk, as a copy of its own");

    // A synced folder (OneDrive on several PCs): give the sync a few seconds to deliver the same release, and do
    // not write over a TwoFly.exe the sync is still busy with (postponed for at most 3 starts).
    if (cloud::Synced(exe)) {
        long state = cloud::PlaceholderState(exe);
        util::Log("update: " + util::N(exe) + " is in a synced folder (placeholder state " + std::to_string(state) +
                  "), waiting up to 5 s for v" + m.launcherVersion + " to arrive");
        if (cloud::WaitFor(arrived, 5000)) return delivered("after waiting for the sync");
        if (SyncBusy(exe)) {
            int n = atoi(util::ReadFile(PostponeFile()).c_str());
            if (n < 3) {
                util::WriteFile(PostponeFile(), std::to_string(n + 1));
                util::Log("update: the sync of " + util::N(exe) + " is still busy: not written now (postponed " +
                          std::to_string(n + 1) + " of 3)");
                *msg = "v" + m.launcherVersion + " waits for OneDrive, next start";
                return filesOk ? Result::UpToDate : Result::Failed;
            }
            util::Log("update: the sync has been busy for 3 starts: writing anyway");
        } else {
            util::Log("update: the sync has nothing pending for this file: writing v" + m.launcherVersion);
        }
    }

    // A link that is not in the settings (they cannot be written) goes along in the exe. That breaks the signature of a signed one,
    // but the player keeps his link; DropNote puts it right at a later start.
    std::string note = exefile::NoteText(util::ReadFile(exe));
    if (note.empty()) note = ExeNote();
    const bool carry = !download::NoteIsKept(note);
    if (carry) util::Log("update: the link that came with TwoFly is not in the settings: it goes along in the new TwoFly.exe");

    const std::wstring fresh = exe + L".new";
    if (!WriteFresh(fresh, carry ? body + exefile::Note(note) : body)) {
        util::Log("update: cannot write " + util::N(fresh) + " (read-only folder?)");
        *msg = "update failed: read-only folder";
        return Result::Failed;
    }
    // Last look before the swap: did the release arrive while downloading?
    if (arrived()) {
        DeleteFileW(fresh.c_str());
        return delivered("just before the swap");
    }
    const std::string wrong = SwapIn(exe);
    if (!wrong.empty()) {
        util::Log("update: " + wrong);
        *msg = "update failed (see the log)";
        return Result::Failed;
    }
    util::Log("update: TwoFly updated from " + current + " to " + m.launcherVersion);
    return restart();
}

}  // namespace

Result Run(const std::string& current, const std::function<bool()>& mayRestart, std::string* msg, bool userClick) {
    const Result r = Update(current, mayRestart, msg, userClick);
    // Not before the update: a new exe makes it needless, and two swaps in one start get in each other's way (.old is in use).
    const bool off = current.find("-dev") != std::string::npos || Env(L"TWOFLY_NOUPDATE") == L"1";
    if (!userClick && !off && r != Result::Restarting) DropNote();
    return r;
}

}  // namespace update
