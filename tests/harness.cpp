#include "harness.h"

#include <shellapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <winioctl.h>

#include <algorithm>
#include <cstdio>
#include <regex>
#include <thread>

#include "../src/exefile.h"
#include "../src/files.h"
#include "../src/net.h"
#include "../src/util.h"

namespace t {

using util::N;
using util::W;
using files::Long;

std::vector<Case>& Cases() {
    static std::vector<Case> all;
    return all;
}
Options& Opt() {
    static Options o;
    return o;
}

namespace {
std::mutex g_say;
int g_starts = 0;
}  // namespace

void Say(const S& line) {
    std::lock_guard<std::mutex> hold(g_say);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
void Check(bool ok, const S& what, const S& seen) {
    Say((ok ? "PASS " : "FAIL ") + what);
    if (!ok && !seen.empty()) {
        const S s = seen.size() > 6000 ? "..." + seen.substr(seen.size() - 6000) : seen;
        for (const auto& l : Lines(s)) Say("     | " + l);
    }
}

// ---------------------------------------------------------------- text

namespace {
const std::regex& Compiled(const S& re) {
    static std::mutex m;
    static std::map<S, std::regex> all;
    std::lock_guard<std::mutex> hold(m);
    auto it = all.find(re);
    return it != all.end() ? it->second : all.emplace(re, std::regex(re, std::regex::ECMAScript | std::regex::optimize)).first->second;
}
}  // namespace

bool Has(const S& text, const S& part) { return text.find(part) != S::npos; }
// Line by line, unless the expression itself has a line end in it: a log is long, and std::regex recurses.
bool Rx(const S& text, const S& re) {
    const std::regex& r = Compiled(re);
    if (re.find("\\n") != S::npos) return std::regex_search(text, r);
    for (const auto& l : Lines(text))
        if (std::regex_search(l, r)) return true;
    return false;
}
S Group(const S& text, const S& re, int group) {
    std::smatch m;
    for (const auto& l : Lines(text))
        if (std::regex_search(l, m, Compiled(re))) return m[group].str();
    return {};
}
int Count(const S& text, const S& re) {
    int n = 0;
    for (const auto& l : Lines(text)) n += std::regex_search(l, Compiled(re));
    return n;
}
S Esc(const S& text) {
    S o;
    for (char c : text) {
        if (strchr("\\^$.|?*+()[]{}", c)) o += '\\';
        o += c;
    }
    return o;
}
std::vector<S> Lines(const S& text) {
    std::vector<S> out;
    for (size_t p = 0; p < text.size();) {
        const size_t e = std::min(text.find('\n', p), text.size());
        size_t n = e - p;
        if (n && text[p + n - 1] == '\r') --n;
        out.push_back(text.substr(p, n));
        p = e + 1;
    }
    return out;
}
S Swap(S text, const S& from, const S& to) {
    for (size_t p = 0; !from.empty() && (p = text.find(from, p)) != S::npos; p += to.size()) text.replace(p, from.size(), to);
    return text;
}

// ---------------------------------------------------------------- files

S Bytes(size_t n, unsigned seed) {
    static const bool app = GetEnvironmentVariableW(L"TFT_ROLE", nullptr, 0) != 0;
    if (app) return S(n, '\0');  // the constants of the tests are of no use to a TwoFly
    S out(n, '\0');
    unsigned long long x = seed * 0x9E3779B97F4A7C15ull + 1;
    for (size_t i = 0; i < n; i += 8) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        memcpy(&out[i], &x, std::min<size_t>(8, n - i));
    }
    return out;
}
S Read(const S& path) { return util::ReadFile(Long(W(path))); }
bool There(const S& path) { return files::Exists(W(path)); }
void MakeDir(const S& path) { SHCreateDirectoryExW(nullptr, W(path).c_str(), nullptr); }
bool Put(const S& path, const S& bytes) {
    MakeDir(N(files::Parent(W(path))));
    const bool ok = Until([&] { return util::WriteFile(Long(W(path)), bytes); }, 3000);
    if (!ok) Check(false, "cannot write " + path + ", error " + std::to_string(GetLastError()));
    return ok;
}
void Put(const S& folder, const Files& files) {
    for (const auto& f : files) Put(folder + "\\" + f.first, f.second);
}
void Link(const S& junction, const S& to) {  // a junction, as mklink /J
    const std::wstring at = W(junction), target = L"\\??\\" + W(to), shown = W(to);
    CreateDirectoryW(at.c_str(), nullptr);
    HANDLE h = CreateFileW(at.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    std::vector<WORD> b(8);
    const WORD a = (WORD)(target.size() * 2), c = (WORD)(shown.size() * 2);
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    memcpy(&b[0], &tag, 4);
    b[2] = (WORD)(8 + a + 2 + c + 2), b[3] = 0, b[4] = 0, b[5] = a, b[6] = (WORD)(a + 2), b[7] = c;
    b.insert(b.end(), target.begin(), target.end());
    b.push_back(0);
    b.insert(b.end(), shown.begin(), shown.end());
    b.push_back(0);
    DWORD got;
    if (!DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, b.data(), (DWORD)(b.size() * 2), nullptr, 0, &got, nullptr)) Check(false, "cannot make the link " + junction);
    CloseHandle(h);
}
void Drop(const S& path) {
    const std::wstring p = W(path);
    const DWORD a = files::Attr(p);
    if (a == INVALID_FILE_ATTRIBUTES) return;
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Long(p).c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return (void)Until([&] { return DeleteFileW(Long(p).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND; }, 3000);
    if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Long(p + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring n = fd.cFileName;
                if (n != L"." && n != L"..") Drop(N(p + L"\\" + n));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    Until([&] { return RemoveDirectoryW(Long(p).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND; }, 1000);
}
S Sha(const S& bytes) { return net::ShaHex(bytes); }
bool SameFiles(const S& folder, const Files& files) {
    return std::all_of(files.begin(), files.end(), [&](const auto& f) { return There(folder + "\\" + f.first) && Read(folder + "\\" + f.first) == f.second; });
}
bool NoneOf(const S& folder, const Files& files) {
    return std::none_of(files.begin(), files.end(), [&](const auto& f) { return There(folder + "\\" + f.first); });
}
std::vector<S> Tree(const S& root) {
    std::vector<S> out;
    std::function<void(const std::wstring&, const std::wstring&)> walk = [&](const std::wstring& dir, const std::wstring& rel) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Long(dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            const S r = N(rel + n);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) out.push_back(r + "|link");
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) out.push_back(r + "|dir"), walk(dir + L"\\" + n, rel + n + L"\\");
            else {
                files::Info i;  // from the file itself: a folder knows a change through another name only later
                files::Stat(dir + L"\\" + n, &i);
                out.push_back(r + "|" + std::to_string(i.size) + "|" + (i.size > (64u << 20) ? "big" : Sha(Read(N(dir + L"\\" + n)))) + (i.attr & FILE_ATTRIBUTE_READONLY ? "|r" : ""));
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    };
    walk(W(root), L"");
    std::sort(out.begin(), out.end());
    return out;
}
bool PutWide(const S& path, const S& text) {
    const std::wstring w = L"\xFEFF" + W(text);
    return Put(path, S((const char*)w.data(), w.size() * 2));
}
void Sparse(const S& path, unsigned long long size) {
    MakeDir(N(files::Parent(W(path))));
    HANDLE h = CreateFileW(W(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    DWORD got;
    LARGE_INTEGER to;
    to.QuadPart = (LONGLONG)size;
    DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &got, nullptr);
    if (!SetFilePointerEx(h, to, nullptr, FILE_BEGIN) || !SetEndOfFile(h)) Check(false, "cannot make the sparse file " + path);
    CloseHandle(h);
}
S Ini(const S& path) {
    const S raw = Read(path);
    const size_t mark = raw.compare(0, 2, "\xFF\xFE") == 0 ? 2 : 0;
    if (raw.size() < 2 || (!mark && raw[1])) return raw;
    std::wstring w((raw.size() - mark) / 2, L'\0');
    memcpy(&w[0], raw.data() + mark, w.size() * 2);
    return N(w);
}

bool Until(const std::function<bool()>& done, int ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (int i = 0;; ++i) {
        if (done()) return true;
        if (GetTickCount64() >= end) return false;
        Sleep(i < 10 ? 2 : 8);
    }
}

// ---------------------------------------------------------------- the server

Server::Server() {
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    code = "Test-" + Sha(std::to_string(GetCurrentProcessId()) + std::to_string(GetTickCount64())).substr(0, 24);
    for (bool other : {false, true}) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int n = sizeof a;
        if (bind(s, (sockaddr*)&a, sizeof a) || listen(s, 100) || getsockname(s, (sockaddr*)&a, &n)) Check(false, "the server cannot listen");
        (other ? otherPort_ : port) = ntohs(a.sin_port);
        std::thread([this, s, other] { Listen(s, other); }).detach();
    }
}
void Server::Listen(SOCKET s, bool other) {
    for (;;) {
        const SOCKET c = accept(s, nullptr, nullptr);
        if (c == INVALID_SOCKET) return;
        std::thread([this, c, other] {
            Answer(c, other);
            closesocket(c);
        }).detach();
    }
}
void Server::Set(const S& path, const S& body) {
    std::lock_guard<std::mutex> l(m_);
    files_[path] = body;
}
void Server::Take(const S& path) {
    std::lock_guard<std::mutex> l(m_);
    files_.erase(path);
}
void Server::Hold(int n) {
    std::lock_guard<std::mutex> l(m_);
    hold_ = n, begun_ = 0;
    cv_.notify_all();
}
void Server::Bad(const S& sha, int times) {
    std::lock_guard<std::mutex> l(m_);
    bad_[sha] = times;
}
void Server::Cut(const S& name, int times) {
    std::lock_guard<std::mutex> l(m_);
    cut_[name] = times;
}
void Server::Down(bool on) {
    std::lock_guard<std::mutex> l(m_);
    down_ = on;
    cv_.notify_all();
}
void Server::Busy(bool on) {
    std::lock_guard<std::mutex> l(m_);
    busy_ = on;
}
void Server::Redirect(bool on) {
    std::lock_guard<std::mutex> l(m_);
    redirect_ = on;
}
void Server::GitHub(const S& mode) {
    std::lock_guard<std::mutex> l(m_);
    github_ = mode;
}
std::vector<S> Server::Requests(const S& re) {
    std::lock_guard<std::mutex> l(m_);
    std::vector<S> out;
    for (const auto& r : requests_)
        if (re.empty() || Rx(r, re)) out.push_back(r);
    return out;
}
void Server::Forget() {
    std::lock_guard<std::mutex> l(m_);
    requests_.clear();
}

void Server::Answer(SOCKET c, bool other) {
    S in;
    char buf[4096];
    while (in.find("\r\n\r\n") == S::npos) {
        const int n = recv(c, buf, sizeof buf, 0);
        if (n <= 0) return;
        in.append(buf, n);
    }
    const S path = in.substr(4, in.find(' ', 4) - 4);
    auto header = [&](const S& name) {
        const size_t p = in.find("\r\n" + name + ": ");
        return p == S::npos ? S() : in.substr(p + name.size() + 4, in.find("\r\n", p + 2) - p - name.size() - 4);
    };
    std::unique_lock<std::mutex> l(m_);
    if (other) return requests_.push_back("OTHER " + path + " auth=" + (header("Authorization").empty() ? "no" : "YES"));
    if (down_) return;
    S status = "200 OK", more, body, note;
    bool half = false, cut = false;
    if (path.compare(0, 7, "/repos/") == 0 || path.compare(0, 11, "/patatties/") == 0) {
        const S repo = Group(path, "patatties/([\\w.-]+)/releases"), kind = path[1] == 'r' ? "api" : Has(path, ".atom") ? "feed" : "latest";
        const auto f = files_.find("/" + kind + "/" + repo);
        const long long now = (long long)time(nullptr);
        more = "X-RateLimit-Remaining: " + S(github_ == "limit" ? "0" : "50") + "\r\nX-RateLimit-Reset: " + std::to_string(now + 1800) + "\r\n";
        if (github_ == "limit" && kind == "api") status = "403 rate limit exceeded";
        else if (github_ == "weblimit" && kind != "api") status = "429 Too Many Requests", more += "Retry-After: 120\r\n";
        else if (f == files_.end()) status = "404 Not Found";
        else if (kind == "latest") status = "302 Found", more += "Location: https://github.com/patatties/" + repo + "/releases/tag/" + f->second + "\r\n";
        else {
            const S tag = "W/\"" + Sha(f->second).substr(0, 40) + "\"";
            more += "ETag: " + tag + "\r\n";
            if (header("If-None-Match") == tag) status = "304 Not Modified";
            else body = f->second;
        }
        note = kind + " " + repo + " " + status;
    } else {
        const S name = path.substr(path.rfind('/') + 1);
        const auto f = files_.find(path);
        if (redirect_) status = "302 Found", more = "Location: http://127.0.0.1:" + std::to_string(otherPort_) + path + "\r\n";
        else if (busy_) status = "503 Busy";
        else if (path.compare(0, 3, "/u/") == 0 && f != files_.end()) {  // the update list and its files are for everybody
            const S tag = "\"" + Sha(f->second).substr(0, 32) + "\"";
            more = "ETag: " + tag + "\r\n";
            if (header("If-None-Match") == tag) status = "304 Not Modified";
            else body = f->second;
        } else if (header("Authorization") != "Bearer " + code || f == files_.end()) status = "404 Not Found";
        else body = f->second;
        note = status.substr(0, 3) + " " + path;
        const auto bad = bad_.find(name);
        if (!body.empty() && bad != bad_.end() && bad->second > 0) --bad->second, body[body.size() / 2] ^= 0x55, note += " damaged";
        const auto c = cut_.find(name);
        if (!body.empty() && c != cut_.end() && c->second > 0) --c->second, cut = true, note += " cut";
        half = !body.empty() && path.compare(0, 3, "/c/") == 0 && hold_ >= 0 && begun_++ >= hold_;
    }
    const S head = "HTTP/1.1 " + status + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n" + more + "Connection: close\r\n\r\n";
    auto send = [&](const S& s, size_t from, size_t to) {
        while (from < to) {
            const int n = ::send(c, s.data() + from, (int)std::min<size_t>(to - from, 1 << 16), 0);
            if (n <= 0) return false;
            from += n;
        }
        return true;
    };
    if (!half) {
        requests_.push_back(note);  // before the answer is whole: whoever has it finds it in the list
        l.unlock();
        if (send(head, 0, head.size())) send(body, 0, cut ? body.size() / 2 : body.size());
        return;
    }
    l.unlock();
    const size_t middle = body.size() / 2;
    const bool on = send(head, 0, head.size()) && send(body, 0, middle);
    l.lock();
    while (on && hold_ >= 0 && !down_) {
        cv_.wait_for(l, std::chrono::milliseconds(5));
        char x;  // a program that is gone, or that stopped asking, does not wait for the rest
        u_long set = 1;
        ioctlsocket(c, FIONBIO, &set);
        const int r = recv(c, &x, 1, MSG_PEEK);
        const bool gone = r == 0 || (r < 0 && WSAGetLastError() != WSAEWOULDBLOCK);
        set = 0;
        ioctlsocket(c, FIONBIO, &set);
        if (gone) return requests_.push_back("cut " + path);
    }
    if (down_ || !on) return requests_.push_back("cut " + path);
    requests_.push_back(note);
    l.unlock();
    send(body, middle, body.size());
}

const S& Nobody() {
    static const S url = [] {
        auto* s = new Server;
        s->Down(true);
        return s->Url();
    }();
    return url;
}

namespace {
S Quote(const S& s) {
    S o = "\"";
    for (unsigned char c : s) {
        char b[8];
        if (c < 32) std::snprintf(b, sizeof b, "\\u%04x", c), o += b;
        else if (c == '"' || c == '\\') o += '\\', o += (char)c;
        else o += (char)c;
    }
    return o + "\"";
}
}  // namespace
S FileJson(const S& path, const S& size, const S& sha, const std::vector<S>& chunks) {
    S c;
    for (const auto& x : chunks) c += (c.empty() ? "" : ",") + Quote(x);
    return "{\"path\":" + Quote(path) + ",\"size\":" + size + ",\"sha256\":" + Quote(sha) + ",\"chunks\":[" + c + "]}";
}
S GameJson(const S& id, const S& title, const S& version, unsigned long long size, const std::vector<S>& files) {
    S f;
    for (const auto& x : files) f += (f.empty() ? "" : ",") + x;
    return "{\"id\":" + Quote(id) + ",\"title\":" + Quote(title) + ",\"version\":" + Quote(version) + ",\"published\":\"2026-01-01T00:00:00Z\",\"size\":" +
           std::to_string(size) + ",\"files\":[" + f + "]}";
}
Offer MakeOffer(Server& s, const S& id, const S& title, const S& version, const Files& files) {
    Offer o{id, title, version, "", {}};
    std::vector<S> json;
    unsigned long long size = 0;
    for (const auto& f : files) {
        o.chunks.emplace_back();
        for (size_t at = 0; at < f.second.size(); at += kChunk) {
            const S part = f.second.substr(at, kChunk);
            o.chunks.back().push_back(Sha(part));
            s.Set("/c/" + o.chunks.back().back(), part);
        }
        size += f.second.size();
        json.push_back(FileJson(Swap(f.first, "\\", "/"), std::to_string(f.second.size()), Sha(f.second), o.chunks.back()));
    }
    o.json = GameJson(id, title, version, size, json);
    return o;
}
S ListJson(const std::vector<S>& games, size_t chunk) {
    S g;
    for (const auto& x : games) g += (g.empty() ? "" : ",") + x;
    return "{\"format\":1,\"chunk\":" + std::to_string(chunk) + ",\"games\":[" + g + "]}";
}
void Publish(Server& s, const std::vector<Offer>& offers) {
    std::vector<S> g;
    for (const auto& o : offers) g.push_back(o.json);
    s.Set("/list.json", ListJson(g));
}

// ---------------------------------------------------------------- TwoFly

namespace {
std::wstring Block(const Env& more) {  // the environment of this process with these on top; "" takes one away
    std::map<std::wstring, std::wstring> all;
    LPWCH e = GetEnvironmentStringsW();
    for (const wchar_t* p = e; *p; p += wcslen(p) + 1) {
        const wchar_t* eq = wcschr(p + 1, L'=');
        if (eq) all[files::Low(std::wstring(p, eq - p))] = p;
    }
    FreeEnvironmentStringsW(e);
    for (const auto& kv : more) {
        if (kv.second.empty()) all.erase(files::Low(W(kv.first)));
        else all[files::Low(W(kv.first))] = W(kv.first + "=" + kv.second);
    }
    std::wstring out;
    for (const auto& kv : all) out += kv.second + L'\0';
    return out + L'\0';
}
S Me() {
    wchar_t b[MAX_PATH];
    GetModuleFileNameW(nullptr, b, MAX_PATH);
    return N(b);
}
}  // namespace

HANDLE Spawn(const S& exe, const S& cmd, const Env& env, const S& dir, DWORD* pid) {
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring c = W(cmd), block = Block(env);
    if (!CreateProcessW(W(exe).c_str(), &c[0], nullptr, nullptr, FALSE, (exe == Me() ? DETACHED_PROCESS : CREATE_NO_WINDOW) | CREATE_UNICODE_ENVIRONMENT,  // no console: that is a process more
                        &block[0], dir.empty() ? nullptr : W(dir).c_str(), &si, &pi)) {
        Check(false, "cannot start " + exe + ", error " + std::to_string(GetLastError()));
        return nullptr;
    }
    CloseHandle(pi.hThread);
    if (pid) *pid = pi.dwProcessId;
    return pi.hProcess;
}

HWND Find(DWORD pid, const wchar_t* cls) {
    for (HWND top : {HWND_MESSAGE, (HWND) nullptr})
        for (HWND h = nullptr; (h = FindWindowExW(top, h, cls, nullptr));) {
            DWORD id = 0;
            GetWindowThreadProcessId(h, &id);
            if (id == pid) return h;
        }
    return nullptr;
}

S Get(const S& name) {
    wchar_t b[2048];
    return N(std::wstring(b, GetEnvironmentVariableW(W(name).c_str(), b, 2048)));
}

Lab::Lab(const S& name) {
    dir = Opt().root + "\\" + name, data = dir + "\\data", tree = dir + "\\tree", top = tree + "\\app", games = top + "\\Games";
    user = tree + "\\user\\TwoFly", saves = tree + "\\saves", out = tree + "\\outside", local = dir + "\\local", fresh = dir + "\\new";
    for (const auto& d : {data, top, tree + "\\user", saves, out, local}) MakeDir(d);
    env = {{"TWOFLY_TESTMODE", "1"}, {"TWOFLY_TEST_DATA", data}, {"TWOFLY_GAMES_DIR", top}, {"TWOFLY_NOUPDATE", "1"}, {"TWOFLY_TAB", "games"},
           {"TWOFLY_TEST_USERPROFILE", tree + "\\user"}, {"TWOFLY_TEST_PROFILE_ROOT", saves}, {"TWOFLY_TEST_LOCALAPPDATA", local},
           {"TWOFLY_TEST_LOBBIES", t::Get("TFT_LOBBIES")}, {"TWOFLY_TEST_API", Nobody()}, {"TWOFLY_SCREENSHOT", dir + "\\shot.bmp"},
           {"TWOFLY_SCREENSHOT_SECONDS", "100000"}, {"TWOFLY_TEST_STUBVERSION", "0.2.6"}, {"TFT_ROLE", "app"}, {"TFT_EXE", N(files::Parent(W(Me()))) + "\\stub.exe"},
           {"OneDrive", ""}, {"OneDriveConsumer", ""}, {"OneDriveCommercial", ""}};
}
Lab::~Lab() {
    for (auto& a : apps) a.Kill();
    CloseHandle(log);
}
App& Lab::Start(const Env& more, const S& arguments) {
    ++g_starts;
    Env all = env;
    for (const auto& kv : more) all[kv.first] = kv.second;
    App a;
    a.lab = this;
    a.from = Log().size();
    const S as = all.count("TFT_EXE") && !all["TFT_EXE"].empty() ? all["TFT_EXE"] : Me();
    a.process = Spawn(Me(), "\"" + as + "\"" + (arguments.empty() ? "" : " " + arguments), all, "", &a.pid);
    apps.push_back(a);
    return apps.back();
}
App& Lab::Next() {
    App a;
    a.lab = this;
    const HANDLE job = OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, W(Get("TFT_JOB")).c_str());
    Until([&] {
        for (HWND top : {HWND_MESSAGE, (HWND) nullptr})
            for (HWND h = nullptr; (h = FindWindowExW(top, h, L"TwoFlyV2", nullptr));) {
                DWORD id = 0;
                GetWindowThreadProcessId(h, &id);
                if (std::any_of(apps.begin(), apps.end(), [&](const App& x) { return x.pid == id; })) continue;
                BOOL ours = FALSE;
                HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, id);
                if (p && IsProcessInJob(p, job, &ours) && ours) return a.process = p, a.pid = id, true;
                if (p) CloseHandle(p);
            }
        return false;
    });
    CloseHandle(job);
    if (!a.pid) Check(false, "there is a TwoFly that was started by itself", Log());
    apps.push_back(a);
    return apps.back();
}
S Lab::Log() {
    if (log == INVALID_HANDLE_VALUE)
        log = CreateFileW(W(data + "\\logs\\twofly.log").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    LARGE_INTEGER size{};
    if (log == INVALID_HANDLE_VALUE || !GetFileSizeEx(log, &size)) return {};
    S all((size_t)size.QuadPart, '\0');
    OVERLAPPED at{};
    DWORD n = 0;
    ReadFile(log, &all[0], (DWORD)all.size(), &n, &at);
    all.resize(n);
    return all;
}
S Lab::Tool(const S& what, const Env& more) {
    Env all = more;
    all["TWOFLY_TEST_OUT"] = dir + "\\out.txt";
    Drop(dir + "\\out.txt");
    if (Start(all, "--mod-test " + what).Ended() < 0) Check(false, "--mod-test " + what + " ends");
    return Read(dir + "\\out.txt");
}
S Lab::Here(const S& what, const Env& more) {
    Env all = env;
    for (const auto& kv : more) all[kv.first] = kv.second;
    all["TWOFLY_TEST_OUT"] = dir + "\\out.txt";
    for (const S own : {"TFT_ROLE", "TFT_EXE"}) all.erase(own);
    std::map<std::wstring, std::pair<bool, std::wstring>> was;
    for (const auto& kv : all) {
        wchar_t b[2048];
        const std::wstring name = W(kv.first);
        const DWORD n = GetEnvironmentVariableW(name.c_str(), b, 2048);
        was[name] = {n != 0, std::wstring(b, n)};
        SetEnvironmentVariableW(name.c_str(), kv.second.empty() ? nullptr : W(kv.second).c_str());
    }
    Drop(dir + "\\out.txt");
    Sleep(25);  // the beat of the Mac helper is read once a second, and a second is 20 ms here
    tft::ModTest(what);
    for (const auto& w : was) SetEnvironmentVariableW(w.first.c_str(), w.second.first ? w.second.second.c_str() : nullptr);
    return Read(dir + "\\out.txt");
}
S Lab::Cards(const Env& more, const S& re) {
    App& a = Start(more);
    S text;
    if (re.empty()) a.Idle(), text = a.Shot();
    else text = a.ShotWhen(re);
    a.Close();
    return text;
}
S Lab::Section(const S& name) {
    S out;
    bool in = false;
    for (const auto& l : Lines(t::Ini(data + "\\twofly.ini"))) {
        if (!l.empty() && l[0] == '[') in = l == "[" + name + "]";
        else if (in && !l.empty()) out += l + "\n";
    }
    return out;
}
void Lab::Alive(int seconds) { Put(dir + "\\bridge\\alive", std::to_string((long long)time(nullptr) + seconds)); }
int Lab::Chunks() {
    int most = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(W(data + "\\downloads\\*.job").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        int n = 0;
        for (const auto& l : Lines(Read(data + "\\downloads\\" + N(fd.cFileName)))) n += l.size() == 68 && l.compare(0, 2, "c ") == 0 && l.back() == '1';
        most = std::max(most, n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return most;
}
bool Lab::WaitChunks(int n) {
    const bool ok = Until([&] { return Chunks() >= n; });
    if (!ok) Check(false, "there are " + std::to_string(n) + " checked chunks", Log());
    return ok;
}
std::vector<S> Lab::Leftovers() {
    std::vector<S> out;
    for (const auto& l : Tree(tree))
        if (Rx(l, "\\.tmp\\|")) out.push_back(l);
    for (const auto& l : Tree(data + "\\downloads")) out.push_back(l);
    return out;
}

HWND App::Window(const wchar_t* cls, int ms) {
    const bool main = !wcscmp(cls, L"TwoFlyV2");
    if (main && window && IsWindow(window)) return window;  // looking for it costs more than anything else here
    HWND h = nullptr;
    Until([&] { return (h = Find(pid, cls)) != nullptr || !Running(); }, ms);
    if (main) window = h;
    return h;
}
bool App::Ask(tft::Ask what, int ms) {
    const HWND h = Window();
    int times = 0;  // twice: a thread says that it is done just before it posts what the window has to do
    const bool ok = Until([&] {
        DWORD_PTR r = 0;
        times = SendMessageTimeoutW(h, tft::kAgent, what, 0, SMTO_NORMAL, 10000, &r) && r ? times + 1 : 0;
        return times == 2 || !Running();
    }, ms);
    if (!ok) Check(false, "TwoFly comes to rest", Log());
    return ok && Running();
}
int App::Percent() {
    DWORD_PTR r = 0;
    SendMessageTimeoutW(Window(), tft::kAgent, tft::kPercent, 0, SMTO_NORMAL, 10000, &r);
    return (int)r - 1;
}
void App::Press(const S& what) {
    COPYDATASTRUCT d{0, (DWORD)what.size(), (void*)what.data()};
    DWORD_PTR r = 0;
    SendMessageTimeoutW(Window(), WM_COPYDATA, 0, (LPARAM)&d, SMTO_NORMAL, 10000, &r);
}
S App::Shot() {
    const S file = lab->dir + "\\shot.bmp.txt";
    Drop(file);
    const HWND h = Window();
    Until([&] {
        DWORD_PTR r = 0;
        return (SendMessageTimeoutW(h, tft::kAgent, tft::kShot, 0, SMTO_NORMAL, 10000, &r) && r) || !Running();
    }, 10000);
    return Read(file);
}
S App::ShotWhen(const S& re, int ms) {
    S text;
    Until([&] { return Rx(text = Shot(), re) || !Running(); }, ms);
    return text;
}
S App::Log() {
    const S all = lab->Log();
    return all.size() > from ? all.substr(from) : S();
}
bool App::Saw(const S& re, int ms) {
    bool seen = false;
    size_t at = 0;  // the lines before it were looked at
    Until([&] {
        const bool over = !Running();  // looked at first: what it wrote last still counts
        const S log = Log();
        const size_t end = log.rfind('\n') + 1;  // npos + 1 = 0
        if (end > at) seen = Rx(log.substr(at, end - at), re), at = end;
        return seen || over;
    }, ms);
    if (!seen) Say("     (not in the log: " + re + ")");
    return seen;
}
bool App::Running() { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
int App::Ended(int ms) {
    DWORD code = 0;
    if (!process || WaitForSingleObject(process, ms) != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &code)) return -1;
    return (int)code;
}
void App::Close() {
    if (!Running()) return;
    if (HWND h = Window()) PostMessageW(h, WM_CLOSE, 0, 0);
    if (Ended(15000) < 0) Check(false, "TwoFly closes", Log()), Kill();
}
void App::Kill() {
    if (Running()) TerminateProcess(process, 77), WaitForSingleObject(process, 10000);
}

DWORD Icacls(const S& words) {
    DWORD code = 1;
    HANDLE h = Spawn("C:\\Windows\\SysWOW64\\icacls.exe", "icacls " + words);
    WaitForSingleObject(h, 20000);
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    return code;
}
S StubExe() {
    static const S bytes = Read(N(files::Parent(W(Me()))) + "\\stub.exe");
    return bytes;
}
HANDLE RunStub(const S& exe, const S& hold, const S& dir) {
    Put(hold, "x");
    return Spawn(exe, "\"" + exe + "\"", {{"TWOFLY_TEST_STUBHOLD", hold}}, dir, nullptr);
}
void Finish(HANDLE process, const S& hold) {
    Drop(hold);
    WaitForSingleObject(process, 10000);
    CloseHandle(process);
}

std::vector<S> Bin(const S& log) {
    std::vector<S> out;
    for (const auto& l : Lines(log))
        if (Has(l, "in the bin: ")) out.push_back(l.substr(l.find("in the bin: ") + 12));
    return out;
}
std::vector<S> FromBinBelow(const S& folder) {
    std::vector<S> out;
    HANDLE token = nullptr;
    BYTE user[256];
    DWORD n = 0;
    LPWSTR sid = nullptr;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    if (!GetTokenInformation(token, TokenUser, user, sizeof user, &n) || !ConvertSidToStringSidW(((TOKEN_USER*)user)->User.Sid, &sid)) return out;
    CloseHandle(token);
    const S bin = folder.substr(0, 2) + "\\$Recycle.Bin\\" + N(sid);
    LocalFree(sid);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(W(bin + "\\$I*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    do {
        // only what came in during the last minutes: 1 in the high part is 7 minutes
        if (now.dwHighDateTime - fd.ftLastWriteTime.dwHighDateTime > 2) continue;
        const S raw = Read(bin + "\\" + N(fd.cFileName));  // version, size, date, length, the path it had
        if (raw.size() < 30) continue;
        std::wstring was((raw.size() - 28) / 2, L'\0');
        memcpy(&was[0], raw.data() + 28, was.size() * 2);
        const S from = N(was.c_str());
        if (from.compare(0, folder.size() + 1, folder + "\\") != 0) continue;
        out.push_back(from.substr(from.rfind('\\') + 1));
        Drop(bin + "\\$R" + N(fd.cFileName).substr(2));
        Drop(bin + "\\" + N(fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}
void FromBin(const S& log) {
    for (const auto& b : Bin(log)) {
        const size_t leaf = b.rfind('\\') + 1;
        if (!Has(b, "\\$Recycle.Bin\\") || b.compare(leaf, 2, "$R") != 0) {
            Check(false, "it is in the Recycle Bin: " + b);
            continue;
        }
        Drop(b);
        Drop(b.substr(0, leaf) + "$I" + b.substr(leaf + 2));
    }
}

int Starts() { return g_starts; }

}  // namespace t
