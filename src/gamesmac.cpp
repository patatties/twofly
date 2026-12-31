#include "gamesmac.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <map>
#include <sstream>
#include <thread>

#include "files.h"
#include "games.h"
#include "json.h"
#include "mac.h"
#include "update.h"
#include "util.h"

namespace gamesmac {
namespace {

constexpr size_t kMaxManifest = 64 * 1024;

std::wstring EnvW(const wchar_t* name) {
    wchar_t buf[2048];
    DWORD n = GetEnvironmentVariableW(name, buf, 2048);
    return n && n < 2048 ? std::wstring(buf, n) : std::wstring();
}

void Log(const std::string& s) { util::Log("gamesmac: " + s); }

// Letters, digits and the characters in extra.
bool Safe(const std::string& s, const char* extra) {
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (!isalnum(c) && !strchr(extra, c)) return false;
    return true;
}

// No control characters (the request and status files are one value per line).
bool Printable(const std::string& s, size_t max) {
    if (s.size() > max) return false;
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

// "1.0.0": three numbers.
bool Semver(const std::string& v) {
    int parts = 0;
    size_t i = 0;
    while (i < v.size()) {
        size_t j = i;
        while (j < v.size() && isdigit((unsigned char)v[j])) ++j;
        if (j == i || j - i > 5) return false;
        ++parts;
        if (j == v.size()) break;
        if (v[j] != '.') return false;
        i = j + 1;
        if (i == v.size()) return false;
    }
    return parts == 3;
}

// "27", "27.0", "27.2.1".
bool MacosVersion(const std::string& v) {
    int parts = 0;
    size_t i = 0;
    while (i < v.size()) {
        size_t j = i;
        while (j < v.size() && isdigit((unsigned char)v[j])) ++j;
        if (j == i || j - i > 3) return false;
        ++parts;
        if (j == v.size()) break;
        if (v[j] != '.') return false;
        i = j + 1;
        if (i == v.size()) return false;
    }
    return parts >= 1 && parts <= 3;
}

bool Hex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s)
        if (!isxdigit(c)) return false;
    return true;
}

std::string Lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// Variables a package may not set: they would take the runtime, the prefix or the shell out of the helper's hands.
bool EnvName(const std::string& n) {
    if (n.empty() || n.size() > 64 || isdigit((unsigned char)n[0]) || !Safe(n, "_")) return false;
    static const char* const denied[] = {"WINEPREFIX", "WINESERVER", "WINELOADER", "WINEDLLPATH", "WINEARCH",
                                         "WINEUSERNAME", "PATH", "HOME", "USER", "LOGNAME", "SHELL", "TMPDIR",
                                         "IFS", "ENV", "BASH_ENV", "CDPATH", "PS4", "SHELLOPTS", "BASHOPTS"};
    std::string up = n;
    for (auto& c : up) c = (char)toupper((unsigned char)c);
    for (const char* d : denied)
        if (up == d) return false;
    for (const char* pre : {"DYLD_", "LD_", "BASH_FUNC"})
        if (up.rfind(pre, 0) == 0) return false;
    return true;
}

// The runtimes TwoFly knows, and where they may come from. A new runtime (or another source) needs a TwoFly update;
// a new tag of a known one only a new package.
struct Known {
    const char* name;
    const char* prefix;  // the URL starts with this
    const char* arch;    // "" = any
    bool testOnly;       // only with TWOFLY_TESTMODE=1 (macos/smoke-test.sh, tests\test-gamesmac.cpp)
};
const Known kKnown[] = {
    {"mach9", "https://github.com/athei/mach9/releases/download/", "arm64", false},
    {"test", "file:///", "", true},
};

// a\b\..\c -> a\c, without touching the disk.
std::wstring Full(const std::wstring& path) {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(path.c_str(), MAX_PATH * 4, buf, nullptr);
    if (!n || n >= MAX_PATH * 4) return {};
    std::wstring out(buf, n);
    while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    return out;
}

bool Inside(const std::wstring& path, const std::wstring& root) {
    const std::wstring r = Full(root);
    return !r.empty() && path.size() > r.size() + 1 && _wcsnicmp(path.c_str(), r.c_str(), r.size()) == 0 &&
           path[r.size()] == L'\\';
}

std::wstring CacheDir() { return util::DataDir() + L"\\cache\\gamesmac"; }
std::wstring CacheFile(const std::string& id) { return CacheDir() + L"\\" + util::W(id) + L".json"; }

std::map<std::string, std::string> KeyValues(const std::string& text) {
    std::map<std::string, std::string> kv;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos || line.empty() || line[0] == '#') continue;
        kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return kv;
}

// A release asset or a test file: base is an http(s) URL or a folder.
bool Get(const std::wstring& base, const std::string& name, std::string* body) {
    if (base.rfind(L"http://", 0) == 0 || base.rfind(L"https://", 0) == 0)
        return update::HttpGetUrl(base + (base.back() == L'/' ? L"" : L"/") + util::W(name), body, kMaxManifest);
    *body = util::ReadFile(base + (base.back() == L'\\' ? L"" : L"\\") + util::W(name));
    return !body->empty() && body->size() <= kMaxManifest;
}

// checksums.txt: "<sha256> <name>", "<sha256>  <name>" or "<sha256> *<name>".
bool Listed(const std::string& sums, const std::string& name, const std::string& sha) {
    std::istringstream in(sums);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.size() < 66) continue;
        const std::string hash = Lower(line.substr(0, 64));
        size_t a = 64;
        while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) ++a;
        if (a < line.size() && line[a] == '*') ++a;
        if (line.substr(a) == name && hash == Lower(sha)) return true;
    }
    return false;
}

}  // namespace

bool Parse(const std::string& text, const std::wstring& dir, const std::wstring& root, Package* out) {
    Package p;
    p.dir = dir;
    p.source = "folder";
    auto fail = [&](const std::string& why) {
        p.error = why;
        *out = p;
        return false;
    };
    if (text.empty()) return fail("the manifest is empty or cannot be read");
    if (text.size() > kMaxManifest) return fail("the manifest is larger than 64 KB");
    json::J j;
    if (!json::ParseJson(text, &j) || j.t != json::J::Obj) return fail("the manifest is not valid JSON");
    p.id = j.GetStr("id");
    p.title = j.GetStr("title");
    p.version = j.GetStr("version");
    if (j.GetStr("type") != "mac") return fail("type is not \"mac\"");
    if (const json::J* s = j.Get("schema"))
        if (s->t != json::J::Num || s->n != 1) return fail("unknown schema (TwoFly knows schema 1)");
    if (!Safe(p.id, "-_.") || p.id.size() > 64) return fail("id must be letters, digits, '-', '_' or '.'");
    if (p.title.empty() || !Printable(p.title, 80)) return fail("title is missing or too long");
    if (!Semver(p.version)) return fail("version is not x.y.z");

    const json::J* rt = j.Get("runtime");
    if (!rt || rt->t != json::J::Obj) return fail("runtime is missing");
    Runtime& r = p.runtime;
    r.name = rt->GetStr("name");
    r.tag = rt->GetStr("tag");
    r.url = rt->GetStr("url");
    r.sha256 = Lower(rt->GetStr("sha256"));
    r.minMacos = rt->GetStr("min_macos");
    r.arch = rt->GetStr("arch");
    r.wine = rt->GetStr("wine");
    const Known* known = nullptr;
    for (const auto& k : kKnown)
        if (r.name == k.name) known = &k;
    if (!known) return fail("runtime \"" + r.name + "\" is not one TwoFly knows");
    if (known->testOnly && util::N(EnvW(L"TWOFLY_TESTMODE")) != "1") return fail("runtime \"test\" is for tests only");
    if (!Safe(r.tag, "-_.") || r.tag.size() > 64) return fail("runtime tag is not usable");
    if (!Printable(r.url, 1024) || r.url.find(' ') != std::string::npos || r.url.rfind(known->prefix, 0) != 0)
        return fail(std::string("runtime url must start with ") + known->prefix);
    if (!known->testOnly) {
        const std::string head = std::string(known->prefix) + r.tag + "/";
        const std::string asset = r.url.size() > head.size() ? r.url.substr(head.size()) : "";
        if (r.url.rfind(head, 0) != 0 || !Safe(asset, "-_.") || asset.size() < 8 ||
            asset.compare(asset.size() - 7, 7, ".tar.xz") != 0)
            return fail("runtime url must be " + head + "<name>.tar.xz");
    }
    if (!Hex64(r.sha256)) return fail("runtime sha256 is not 64 hex digits");
    const json::J* size = rt->Get("size");
    if (!size || size->t != json::J::Num || size->n < 1 || size->n > 4e9 || size->n != (double)(unsigned long long)size->n)
        return fail("runtime size is not a number of bytes");
    r.size = (unsigned long long)size->n;
    if (!MacosVersion(r.minMacos)) return fail("runtime min_macos is not a macOS version");
    if (r.arch != "arm64" && r.arch != "x86_64") return fail("runtime arch is not arm64 or x86_64");
    if (*known->arch && r.arch != known->arch) return fail("runtime " + r.name + " is " + known->arch + " only");
    if (!Safe(r.wine, "-_./") || r.wine.size() > 200 || r.wine[0] == '/' || r.wine.find("..") != std::string::npos)
        return fail("runtime wine is not a relative path inside the archive");

    // The Windows game: a relative path from the package folder, which must stay inside the root (Games, GamesMac).
    p.exeRel = j.GetStr("exe");
    std::wstring rel = util::W(p.exeRel);
    std::replace(rel.begin(), rel.end(), L'/', L'\\');
    if (rel.empty() || !Printable(p.exeRel, 260) || rel.find(L':') != std::wstring::npos || rel[0] == L'\\' ||
        rel.size() < 5 || _wcsicmp(rel.c_str() + rel.size() - 4, L".exe") != 0)
        return fail("exe is not a relative path to an .exe");
    const std::wstring exe = Full(dir + L"\\" + rel);
    if (exe.empty() || !Inside(exe, root)) return fail("exe is outside the folder that holds Games and GamesMac");
    p.exe = exe;

    if (const json::J* a = j.Get("args")) {
        if (a->t != json::J::Arr || a->a.size() > 32) return fail("args is not a list (of at most 32)");
        for (const auto& v : a->a) {
            if (v.t != json::J::Str || v.s.empty() || !Printable(v.s, 512)) return fail("args holds an unusable value");
            p.args.push_back(v.s);
        }
    }
    if (const json::J* e = j.Get("env")) {
        if (e->t != json::J::Obj || e->o.size() > 64) return fail("env is not an object (of at most 64)");
        for (const auto& kv : e->o) {
            if (!EnvName(kv.first)) return fail("env " + kv.first + " may not be set by a package");
            if (kv.second.t != json::J::Str || !Printable(kv.second.s, 4096)) return fail("env " + kv.first + " is not text");
            p.env.push_back({kv.first, kv.second.s});
        }
    }
    // Dvar settings: one variable with "name=value name=value" (CoD2 Online's TWOFLY_COD2_SETTINGS).
    if (const json::J* s = j.Get("settings")) {
        const std::string name = s->t == json::J::Obj ? s->GetStr("env") : "";
        const json::J* values = s->t == json::J::Obj ? s->Get("values") : nullptr;
        if (!EnvName(name) || !values || values->t != json::J::Obj) return fail("settings needs env and values");
        std::string line;
        for (const auto& kv : values->o) {
            if (!Safe(kv.first, "_") || kv.first.size() > 64 || kv.second.t != json::J::Str || !Safe(kv.second.s, "_.-:") ||
                kv.second.s.size() > 64)
                return fail("settings " + kv.first + " is not name=value without spaces");
            line += (line.empty() ? "" : " ") + kv.first + "=" + kv.second.s;
        }
        for (const auto& kv : p.env)
            if (kv.first == name) return fail("settings env " + name + " is also in env");
        if (!line.empty()) p.env.push_back({name, line});
    }
    if (const json::J* u = j.Get("update")) {
        if (u->t != json::J::Obj || u->GetStr("provider") != "github-releases") return fail("update provider must be github-releases");
        p.updateRepo = u->GetStr("repo");
        p.updateAsset = u->GetStr("asset");
        p.updateChecksums = u->Get("checksums") ? u->GetStr("checksums") : "checksums.txt";
        const size_t slash = p.updateRepo.find('/');
        if (slash == std::string::npos || !Safe(p.updateRepo.substr(0, slash), "-") ||
            !Safe(p.updateRepo.substr(slash + 1), "-_.") || !Safe(p.updateAsset, "-_.") || !Safe(p.updateChecksums, "-_."))
            return fail("update needs repo (owner/name), asset and checksums file names");
    }
    *out = p;
    return true;
}

std::vector<Package> Scan(const std::wstring& root) {
    std::vector<Package> out;
    const std::wstring base = root + L"\\GamesMac";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((base + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    std::vector<std::wstring> names;
    do {
        const std::wstring n = fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !n.empty() && n[0] != L'.') names.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    for (const auto& n : names) {
        // A Mac app (<name>.app, its manifest in Contents\Resources) or a package folder (twofly.json in it). Either way the
        // folder itself is the package folder the manifest's exe is relative to (GamesMac\<name>[.app]\..\..\Games\...).
        const bool app = n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".app") == 0;
        const std::wstring dir = base + L"\\" + n;
        const std::wstring file = dir + (app ? L"\\Contents\\Resources\\twofly.json" : L"\\twofly.json");
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) continue;  // a folder without a manifest
        Package p;
        Parse(util::ReadFile(file), dir, root, &p);
        p.file = file;
        if (p.error.empty()) {  // a newer manifest that came with a release of the game
            const std::wstring cached = CacheFile(p.id);
            Package c;
            if (GetFileAttributesW(cached.c_str()) != INVALID_FILE_ATTRIBUTES &&
                Parse(util::ReadFile(cached), dir, root, &c) && c.id == p.id && games::CompareVersions(c.version, p.version) > 0) {
                c.file = cached;
                c.source = "release";
                p = c;
            }
        }
        out.push_back(p);
    }
    return out;
}

unsigned long long Changed(const std::wstring& root) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW((root + L"\\GamesMac").c_str(), GetFileExInfoStandard, &fa)) return 0;
    return ((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
}

std::wstring BridgeDir() {
    std::wstring d = EnvW(L"TWOFLY_GAMESMAC_DIR");
    while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    return d;
}

bool HelperAlive() {
    const std::wstring dir = BridgeDir();
    if (dir.empty()) return false;
    // read at most once a second: the cards ask on every paint
    static ULONGLONG lastRead = 0;
    static bool last = false;
    const ULONGLONG tick = GetTickCount64();
    if (lastRead && tick - lastRead < 1000) return last;
    lastRead = tick;
    // The file cannot be read at the moment that a new one replaces it: then the last beat that was read counts. Without that
    // a PLAY at that moment would start the Windows exe.
    static long long t = 0;
    const long long beat = atoll(util::ReadFile(dir + L"\\alive").c_str());
    if (beat > 0) t = beat;
    const long long now = (long long)time(nullptr);
    last = t > 0 && now - t <= 10 && t - now <= 10;
    return last;
}

bool OldApp() { return mac::Enabled() && EnvW(L"TWOFLY_MAC_RESTART").empty(); }

bool Usable(const Package& p, std::string* why) {
    auto no = [&](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (!p.error.empty()) return no("the package cannot be used: " + p.error);
    if (!mac::Enabled()) return no("not on a Mac");
    if (BridgeDir().empty()) return no("this TwoFly.app has no GamesMac helper (an older TwoFly.dmg)");
    const std::string arch = util::N(EnvW(L"TWOFLY_MAC_ARCH")), os = util::N(EnvW(L"TWOFLY_MAC_OS"));
    if (arch != p.runtime.arch)
        return no("this Mac is " + (arch.empty() ? std::string("unknown") : arch) + ", " + p.runtime.name + " needs " + p.runtime.arch);
    if (os.empty() || games::CompareVersions(os, p.runtime.minMacos) < 0)
        return no("macOS " + (os.empty() ? std::string("unknown") : os) + " is older than " + p.runtime.minMacos);
    if (!HelperAlive()) return no("the GamesMac helper is not running");
    if (why) why->clear();
    return true;
}

const Package* RouteFor(const std::vector<Package>& pkgs, const std::wstring& exe, std::string* why) {
    if (why) why->clear();
    for (const auto& p : pkgs) {
        if (p.exe.empty() || _wcsicmp(p.exe.c_str(), exe.c_str()) != 0) continue;
        return Usable(p, why) ? &p : nullptr;
    }
    return nullptr;
}

bool Shows(const std::vector<Package>& pkgs, const games::Profile* profile, const std::wstring& exe, const std::string& id) {
    if (!mac::Enabled() || (profile && profile->macApp)) return true;
    return std::any_of(pkgs.begin(), pkgs.end(), [&](const Package& p) {
        if (!p.error.empty()) return false;
        if (!exe.empty() || !id.empty()) return (!id.empty() && id == p.id) || _wcsicmp(p.exe.c_str(), exe.c_str()) == 0;
        return profile && PathMatchSpecW(p.exe.substr(p.exe.find_last_of(L'\\') + 1).c_str(), profile->pattern);
    });
}

std::string NewId() {
    static LONG seq = 0;
    return std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" +
           std::to_string(InterlockedIncrement(&seq));
}

std::string Request(const Package& p, const std::wstring& root, const std::wstring& exe, const std::wstring& args,
                    const std::vector<std::pair<std::wstring, std::wstring>>& env, const std::string& id,
                    const std::string& what, std::string* error) {
    auto bad = [&](const std::string& why) {
        if (error) *error = why;
        return std::string();
    };
    const std::wstring r = Full(root), full = Full(exe);
    if (r.empty() || !Inside(full, r)) return bad("the game is not in TwoFly's games folder");
    std::vector<std::string> all = p.args;
    if (!args.empty()) {  // as Windows splits a command line: the helper passes them on one by one
        int n = 0;
        LPWSTR* v = CommandLineToArgvW((L"x " + args).c_str(), &n);
        if (!v) return bad("the command line cannot be split");
        for (int i = 1; i < n; ++i) all.push_back(util::N(v[i]));
        LocalFree(v);
    }
    std::string out = "version=1\n";
    bool ok = true;
    auto add = [&](const std::string& k, const std::string& v) {
        if (!Printable(v, 8192)) ok = false;
        out += k + "=" + v + "\n";
    };
    add("id", id);
    add("package", p.id);
    add("title", p.title);
    add("what", what);
    add("game", util::N(full.substr(r.size() + 1)));
    for (const auto& a : all) add("arg", a);
    for (const auto& kv : p.env) add("env", kv.first + "=" + kv.second);
    for (const auto& kv : env) {
        if (!EnvName(util::N(kv.first))) return bad("the variable " + util::N(kv.first) + " cannot be passed");
        add("env", util::N(kv.first) + "=" + util::N(kv.second));
    }
    add("runtime.name", p.runtime.name);
    add("runtime.tag", p.runtime.tag);
    add("runtime.url", p.runtime.url);
    add("runtime.sha256", p.runtime.sha256);
    add("runtime.size", std::to_string(p.runtime.size));
    add("runtime.min_macos", p.runtime.minMacos);
    add("runtime.arch", p.runtime.arch);
    add("runtime.wine", p.runtime.wine);
    if (!ok) return bad("a value has a line break or is too long");
    return out;
}

bool Send(const std::string& id, const std::string& request) {
    const std::wstring dir = BridgeDir();
    if (dir.empty() || !Safe(id, "-_.")) return false;
    const std::wstring req = dir + L"\\requests";
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW(req.c_str(), nullptr);
    const std::wstring tmp = req + L"\\" + util::W(id) + L".tmp", fin = req + L"\\" + util::W(id) + L".req";
    if (!util::WriteFile(tmp, request)) return false;
    if (!MoveFileExW(tmp.c_str(), fin.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

Status ReadStatus(const std::string& id) {
    Status s;
    const std::wstring dir = BridgeDir();
    if (dir.empty() || !Safe(id, "-_.")) return s;
    const std::string text = util::ReadFile(dir + L"\\runs\\" + util::W(id) + L".status");
    if (text.empty()) return s;
    auto kv = KeyValues(text);
    if (!kv.count("state")) return s;
    s.found = true;
    s.state = kv["state"];
    s.text = kv["text"];
    s.message = kv["message"];
    s.game = kv["game"];
    s.title = kv["title"];
    s.what = kv["what"];
    if (kv.count("progress")) s.progress = atoi(kv["progress"].c_str());
    s.code = atoi(kv["code"].c_str());
    s.updated = atoll(kv["updated"].c_str());
    return s;
}

bool Final(const std::string& state) { return state == "exited" || state == "failed"; }

bool Fresh(const Status& s) {
    const long long now = (long long)time(nullptr);
    return s.updated > 0 && now - s.updated <= 20;
}

void Follow(const std::string& id, unsigned run, HWND wnd, UINT msg) {
    std::thread([id, run, wnd, msg] {
        const ULONGLONG start = GetTickCount64();
        std::string lastState, lastText;
        auto post = [&](const std::string& state, const std::string& text, const std::string& message, int code) {
            auto* u = new Update{run, id, state, text, message, code};
            if (!PostMessageW(wnd, msg, 0, (LPARAM)u)) delete u;
        };
        for (;;) {
            Sleep(500);
            const Status s = ReadStatus(id);
            if (!s.found) {
                if (GetTickCount64() - start > 30000) {
                    post("gone", "", "The Mac helper did not take the start. Close TwoFly and open it again.", 0);
                    return;
                }
                continue;
            }
            if (s.state != lastState || s.text != lastText) {
                post(s.state, s.text, s.message, s.code);
                lastState = s.state;
                lastText = s.text;
            }
            if (Final(s.state)) return;
            if (!Fresh(s)) {
                post("gone", "", "The Mac helper stopped answering about this game.", 0);
                return;
            }
        }
    }).detach();
}

std::vector<std::pair<std::string, std::string>> LiveRuns() {
    std::vector<std::pair<std::string, std::string>> out;
    const std::wstring dir = BridgeDir();
    if (dir.empty()) return out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\runs\\*.status").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        std::wstring n = fd.cFileName;
        const std::string id = util::N(n.substr(0, n.size() - 7));
        const Status s = ReadStatus(id);
        if (s.found && !Final(s.state) && Fresh(s) && !s.game.empty()) out.push_back({id, s.game});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

bool RunningExe(const std::wstring& exe) {
    for (const auto& r : LiveRuns()) {
        const std::wstring rel = L"\\" + util::W(r.second);
        if (exe.size() > rel.size() && _wcsicmp(exe.c_str() + exe.size() - rel.size(), rel.c_str()) == 0) return true;
    }
    return false;
}

bool RefreshFromReleases(const std::vector<Package>& pkgs, const std::wstring& root) {
    bool saved = false;
    const std::wstring test = EnvW(L"TWOFLY_TEST_GAMESMAC_URL");
    for (const auto& p : pkgs) {
        if (!p.error.empty() || p.updateRepo.empty() || p.updateAsset.empty()) continue;
        const std::wstring base = !test.empty() ? test : L"https://github.com/" + util::W(p.updateRepo) + L"/releases/latest/download/";
        std::string body, sums;
        if (!Get(base, p.updateAsset, &body) || !Get(base, p.updateChecksums, &sums)) {
            Log(p.id + ": no newer package: " + p.updateAsset + " or " + p.updateChecksums + " not in the latest release of " +
                p.updateRepo + " (or no connection)");
            continue;
        }
        const std::string sha = update::Sha256Hex(body);
        if (!Listed(sums, p.updateAsset, sha)) {
            Log(p.id + ": " + p.updateAsset + " of the latest release (SHA-256 " + sha + ") is not in its " + p.updateChecksums +
                ": not used");
            continue;
        }
        Package n;
        if (!Parse(body, p.dir, root, &n)) {
            Log(p.id + ": " + p.updateAsset + " of the latest release cannot be used: " + n.error);
            continue;
        }
        if (n.id != p.id) {
            Log(p.id + ": " + p.updateAsset + " of the latest release is for " + n.id + ": not used");
            continue;
        }
        if (games::CompareVersions(n.version, p.version) <= 0) {
            Log(p.id + ": package " + p.version + " (" + p.source + ") is up to date (latest release has " + n.version + ")");
            continue;
        }
        SHCreateDirectoryExW(nullptr, CacheDir().c_str(), nullptr);
        const std::wstring file = CacheFile(p.id), tmp = file + L".tmp";
        if (!util::WriteFile(tmp, body) || !MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmp.c_str());
            Log(p.id + ": cannot write " + util::N(file));
            continue;
        }
        Log(p.id + ": package " + n.version + " from the latest release of " + p.updateRepo + " saved (was " + p.version + ")");
        saved = true;
    }
    return saved;
}

namespace {
void DeleteTree(const std::wstring& dir) {  // links are deleted, not followed
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring n = fd.cFileName, at = dir + L"\\" + n;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(at.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(at.c_str());
        else if (!files::IsLink(fd)) DeleteTree(at);
        else if (!RemoveDirectoryW(at.c_str())) DeleteFileW(at.c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(dir.c_str());
}
}  // namespace

bool RemoveApp(const std::wstring& root, const std::string& id) {
    if (!Safe(id, "-_")) return true;
    // First to the name that macos/gamesmac.sh uses for an app that is not complete: from then on there is no icon, and what
    // a crash leaves is cleaned up here or by the helper.
    const std::wstring base = root + L"\\GamesMac", going = base + L"\\." + util::W(id) + L".new";
    DeleteTree(going);
    for (const auto& p : Scan(root)) {
        if (!p.error.empty() || p.id != id || p.dir.size() < 5 || _wcsicmp(p.dir.c_str() + p.dir.size() - 4, L".app") != 0) continue;
        if (GetFileAttributesW(p.exe.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        const bool ok = MoveFileExW(p.dir.c_str(), going.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        Log(util::N(p.dir) + (ok ? ": deleted with its game" : ": cannot be deleted (error " + std::to_string(GetLastError()) + ")"));
        if (!ok) return false;
        DeleteTree(going);
        DeleteFileW(CacheFile(id).c_str());
    }
    return true;
}

std::string Describe(const Package& p) {
    const std::wstring folder = p.dir.substr(p.dir.find_last_of(L'\\') + 1);
    if (!p.error.empty()) return util::N(folder) + ": not usable: " + p.error;
    return util::N(folder) + ": " + p.title + " " + p.version + " (" + p.source + "), runtime " + p.runtime.name + " " +
           p.runtime.tag + " (" + p.runtime.arch + ", macOS " + p.runtime.minMacos + "+), game " + p.exeRel;
}

}  // namespace gamesmac
