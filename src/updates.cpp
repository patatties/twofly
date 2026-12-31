#include "updates.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>

#include "json.h"
#include "net.h"
#include "releases.h"
#include "util.h"

namespace updates {
namespace {

const char kAddress[] = "https://pub-6d88bf66a8a74ce9a05b48099553c365.r2.dev/";
// The other half is only on the PC that makes the releases.
const char kPublicKey[] = "32a3d645d74101cfa100f4fd55c67a3ca9a30290baceace904590ab5bd858453922c042fdbd487bb6a402ba1cffed54eb8225924af4520872d1f02051fe3d412";
constexpr size_t kMaxList = 4u << 20, kSmall = 64u << 10;
constexpr uint64_t kMaxFile = 256u << 20;
constexpr long long kRecent = 15 * 60;
const std::string kGitHub = "https://github.com/patatties/", kApi = "https://api.github.com/repos/patatties/";

void Log(const std::string& s) { util::Log("updates: " + s); }

std::string Env(const wchar_t* name) {
    wchar_t v[512];
    const DWORD n = GetEnvironmentVariableW(name, v, 512);
    return n && n < 512 ? util::N(std::wstring(v, n)) : std::string();
}
bool Testing() { return Env(L"TWOFLY_TESTMODE") == "1"; }
bool Local(const std::string& url) { return url.compare(0, 17, "http://127.0.0.1:") == 0; }
std::string TestAddress() {
    const std::string t = Testing() ? Env(L"TWOFLY_TEST_UPDATES") : std::string();
    return Local(t) && t.back() == '/' ? t : std::string();
}

bool Only(const std::string& s, const char* more, size_t max) {
    if (s.empty() || s.size() > max || s[0] == '.' || s.find("..") != std::string::npos) return false;
    return std::all_of(s.begin(), s.end(), [&](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || strchr(more, c); });
}
bool VersionOk(const std::string& v) { return !v.empty() && v.size() <= 20 && v[0] != '.' && v.find_first_not_of("0123456789.") == std::string::npos; }

bool AddressOk(const std::string& u) {
    if (u.size() > 200 || u.empty() || u.back() != '/') return false;
    if (Local(u)) return !TestAddress().empty();
    return u.compare(0, 8, "https://") == 0 && Only(u.substr(8), "/.-", 192);
}

bool Unhex(const std::string& s, size_t bytes, unsigned char* out) {
    auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    if (s.size() != bytes * 2) return false;
    for (size_t i = 0; i < bytes; ++i) {
        const int a = digit(s[i * 2]), b = digit(s[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (unsigned char)(a << 4 | b);
    }
    return true;
}

// Windows' own code; Wine has it as well, from the same library that it needs for https.
bool SignatureOk(const std::string& hex, const char* data, size_t size, const std::string& publicKey) {
    struct {
        BCRYPT_ECCKEY_BLOB head;
        unsigned char xy[64];
    } blob{{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32}, {}};
    unsigned char sig[64], digest[32];
    if (!Unhex(hex, 64, sig) || !Unhex(publicKey, 64, blob.xy)) return false;
    net::Sha sha;
    sha.Update(data, size);
    sha.Final(digest);
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    LONG status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
    if (status == 0) status = BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)&blob, sizeof blob, 0);
    if (status == 0) {
        status = BCryptVerifySignature(key, nullptr, digest, sizeof digest, sig, sizeof sig, 0);
    } else {
        char x[16];
        std::snprintf(x, sizeof x, "0x%08lx", (unsigned long)status);
        Log(std::string("this system cannot check a signature (") + x + ")");
    }
    if (key) BCryptDestroyKey(key);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return status == 0;
}

// ---------------------------------------------------------------- what is known

struct State {
    std::mutex net, lock;  // net: one request at a time; lock: the rest, never held while waiting for the network
    bool loaded = false;
    List list;             // serial 0 = there is none
    std::string etag;
    long long asked = 0;   // when the list was last confirmed
    long long failed = 0;  // when there was no good answer
};
State& S() {
    static State* s = new State;  // never freed: threads may still use it when TwoFly ends
    return *s;
}
long long g_ahead = 0;  // the clock of the servers minus the one of this PC

std::wstring Dir() {
    const std::wstring d = util::DataDir() + L"\\cache\\updates";
    SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    return d;
}
bool Keep(const std::wstring& path, const std::string& bytes) {  // whole or not at all
    const std::wstring tmp = path + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
    if (util::WriteFile(tmp, bytes) && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}

std::string Key() { return TestAddress().empty() ? kPublicKey : Env(L"TWOFLY_TEST_UPDATES_KEY"); }

void Load() {  // with lock held
    State& s = S();
    if (s.loaded) return;
    s.loaded = true;
    const std::string raw = util::ReadFile(Dir() + L"\\list.json"), when = util::ReadFile(Dir() + L"\\list.txt");
    std::string why;
    if (raw.empty() || !Open(raw, Key(), &s.list, &why)) return;
    const size_t tab = when.find('\t');  // "<time>\t<sha of the list>\t<etag>"
    if (tab == std::string::npos || when.compare(tab + 1, 65, net::ShaHex(raw) + "\t") != 0) return;
    s.asked = std::atoll(when.c_str());
    if (s.asked > std::time(nullptr)) s.asked = 1;  // the clock was wrong then
    s.etag = when.substr(tab + 66);
}

std::string Base(const List& l) {
    return !l.base.empty() ? l.base : !TestAddress().empty() ? TestAddress() : std::string(kAddress);
}

net::Answer Fetch(const std::string& url, const std::string& etag, size_t max, int seconds, std::string* body,
                  const std::function<void(uint64_t, uint64_t)>& progress = nullptr) {
    body->clear();
    net::Client client(L"twofly-updates", 3000, 5000, 5000);
    const DWORD t0 = GetTickCount();
    const net::Answer a = client.Get(util::W(url), etag.empty() ? L"" : L"If-None-Match: " + util::W(etag) + L"\r\n", false, !TestAddress().empty(),
                                     [&](const char* p, size_t n, uint64_t total) {
        if (body->size() + n > max || GetTickCount() - t0 > (DWORD)seconds * 1000) return false;
        body->append(p, n);
        if (progress) progress(body->size(), total);
        return true;
    });
    if (a.date) SetNow(a.date);
    return a;
}

// One address. True: s.list is what it says now.
bool AskAt(const std::string& base) {
    State& s = S();
    std::string etag, body;
    long long serial;
    {
        std::lock_guard<std::mutex> hold(s.lock);
        etag = s.list.serial ? s.etag : "", serial = s.list.serial;
    }
    const net::Answer a = Fetch(base + "list.json", etag, kMaxList, 12, &body);
    const bool same = a.status == 304 && !etag.empty();
    if (!same && !a.whole) return Log("no list (answer " + std::to_string(a.status) + ", " + std::to_string(body.size()) + " bytes)"), false;
    List fresh;
    std::string why;
    if (!same) {
        if (!Open(body, Key(), &fresh, &why)) return Log("the list is not used: " + why), false;
        if (fresh.serial < serial) return Log("the list is not used: serial " + std::to_string(fresh.serial) + " is older than " + std::to_string(serial)), false;
    }
    std::lock_guard<std::mutex> hold(s.lock);
    s.asked = std::time(nullptr);
    if (!same) s.list = fresh, s.etag = a.etag.size() < 200 && a.etag.find_first_of("\r\n\t") == std::string::npos ? a.etag : "";
    Log("list " + std::to_string(s.list.serial) + (same ? ", not changed" : ", " + std::to_string(s.list.repos.size()) + " repos, " + std::to_string(body.size()) + " bytes"));
    if (!same) {
        Keep(Dir() + L"\\list.json", body);
        std::string used;  // the text files of older releases can go
        for (const auto& r : s.list.repos)
            for (const auto& x : r.second.releases)
                for (const auto& f : x.assets) used += f.sha + " ";
        WIN32_FIND_DATAW fd;
        const HANDLE h = FindFirstFileW((Dir() + L"\\*").c_str(), &fd);
        for (BOOL more = h != INVALID_HANDLE_VALUE; more; more = FindNextFileW(h, &fd)) {
            const std::string n = util::N(fd.cFileName);
            if (net::IsHex64(n) && used.find(n) == std::string::npos) DeleteFileW((Dir() + L"\\" + fd.cFileName).c_str());
        }
        if (h != INVALID_HANDLE_VALUE) FindClose(h);
    }
    const std::string sha = net::ShaHex(same ? util::ReadFile(Dir() + L"\\list.json") : body);
    Keep(Dir() + L"\\list.txt", std::to_string(s.asked) + "\t" + sha + "\t" + s.etag);
    return true;
}

// ---------------------------------------------------------------- addresses at GitHub

struct Wanted {
    std::string repo, tag, name;  // tag "" = the latest
};
bool Split(const std::string& url, Wanted* w) {
    if (url.compare(0, kGitHub.size(), kGitHub) != 0) return false;
    const std::string rest = url.substr(kGitHub.size()), latest = "/releases/latest/download/", tagged = "/releases/download/";
    const size_t e = rest.find('/');
    if (e == std::string::npos) return false;
    w->repo = rest.substr(0, e);
    if (rest.compare(e, latest.size(), latest) == 0) {
        w->tag.clear(), w->name = rest.substr(e + latest.size());
    } else if (rest.compare(e, tagged.size(), tagged) == 0) {
        const size_t b = e + tagged.size(), slash = rest.find('/', b);
        if (slash == std::string::npos || slash == b) return false;
        w->tag = rest.substr(b, slash - b), w->name = rest.substr(slash + 1);
    } else {
        return false;
    }
    return Only(w->name, "._-", 100);
}

// The repo as the list has it, unless GitHub said something else after that.
bool Current(const std::string& repo, Repo* r) {
    return Refresh(std::time(nullptr) - kRecent) && Get(repo, r) && !releases::GitHubCounts(repo, r->checked, r->latest);
}
const Release* Latest(const Repo& r) {
    for (const auto& x : r.releases)
        if (x.version == r.latest) return &x;
    return nullptr;
}

}  // namespace

// ---------------------------------------------------------------- public

void SetNow(long long date) { InterlockedExchange64((volatile LONG64*)&g_ahead, date - (long long)std::time(nullptr)); }
long long Now() { return (long long)std::time(nullptr) + InterlockedCompareExchange64((volatile LONG64*)&g_ahead, 0, 0); }

long long Time(const std::string& iso) {
    SYSTEMTIME st{};
    FILETIME ft;
    if (iso.size() != 20 || std::sscanf(iso.c_str(), "%4hu-%2hu-%2huT%2hu:%2hu:%2huZ", &st.wYear, &st.wMonth, &st.wDay, &st.wHour, &st.wMinute, &st.wSecond) != 6 ||
        !SystemTimeToFileTime(&st, &ft))
        return 0;
    return (long long)((((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000ull) - 11644473600ll;
}

bool Open(const std::string& raw, const std::string& publicKey, List* out, std::string* why) {
    const std::string head = "updates 1 ";
    const size_t body = head.size() + 128 + 1;
    if (raw.size() <= body || raw.compare(0, head.size(), head) != 0 || raw[body - 1] != '\n') return *why = "this is not a list", false;
    if (!SignatureOk(raw.substr(head.size(), 128), raw.data() + body, raw.size() - body, publicKey)) return *why = "its signature is wrong", false;
    *why = "it cannot be read";
    json::J j;
    if (!json::ParseJson(raw.substr(body), &j)) return false;
    const json::J *format = j.Get("format"), *serial = j.Get("serial"), *repos = j.Get("repos");
    if (!format || format->n != 1 || !serial || !(serial->n >= 1 && serial->n < 1e15) || !repos || repos->t != json::J::Obj || repos->o.size() > 200) return false;
    List l;
    l.serial = (long long)serial->n;
    l.base = j.GetStr("base");
    if (!l.base.empty() && !AddressOk(l.base)) return false;
    for (const auto& kv : repos->o) {
        Repo r;
        r.latest = kv.second.GetStr("latest");
        r.checked = Time(kv.second.GetStr("checked"));
        const json::J *more = kv.second.Get("more"), *list = kv.second.Get("releases");
        r.more = more && more->n;
        if (!Only(kv.first, "._-", 100) || !VersionOk(r.latest) || !list || list->t != json::J::Arr || list->a.size() > 200) return false;
        for (const auto& x : list->a) {
            Release e;
            e.version = x.GetStr("version"), e.tag = x.GetStr("tag"), e.time = x.GetStr("time"), e.notes = x.GetStr("notes");
            const json::J *pre = x.Get("pre"), *assets = x.Get("assets");
            e.pre = pre && pre->n;
            if (!VersionOk(e.version) || (e.tag != e.version && e.tag != "v" + e.version) || (!e.time.empty() && !Time(e.time)) || e.notes.size() > kSmall) return false;
            if (assets && (assets->t != json::J::Arr || assets->a.size() > 200)) return false;
            for (const auto& f : assets ? assets->a : std::vector<json::J>()) {
                const json::J* size = f.Get("size");
                Asset a{f.GetStr("name"), f.GetStr("sha256"), size && size->n >= 0 && size->n <= (double)kMaxFile ? (uint64_t)size->n : kMaxFile + 1};
                if (!Only(a.name, "._-", 100) || !net::IsHex64(a.sha) || a.size > kMaxFile) return false;
                e.assets.push_back(a);
            }
            r.releases.push_back(e);
        }
        if (!Latest(r)) return false;
        l.repos[kv.first] = r;
    }
    *out = l;
    why->clear();
    return true;
}

bool Refresh(long long notBefore) {
    State& s = S();
    if (Testing() && TestAddress().empty() && Env(L"TWOFLY_TEST_ONLINE") != "1") return false;
    auto good = [&] {
        std::lock_guard<std::mutex> hold(s.lock);
        Load();
        return s.list.serial && s.asked && s.asked >= notBefore;
    };
    if (good()) return true;
    std::lock_guard<std::mutex> one(s.net);
    if (good()) return true;  // another thread asked in the meantime
    std::string base;
    {
        std::lock_guard<std::mutex> hold(s.lock);
        if (s.failed && std::time(nullptr) - s.failed < 60 && std::time(nullptr) >= s.failed) return false;
        base = Base(s.list);
    }
    const std::string first = Base(List());
    if (AskAt(base) || (base != first && AskAt(first))) {
        std::lock_guard<std::mutex> hold(s.lock);
        s.failed = 0;
        return true;
    }
    std::lock_guard<std::mutex> hold(s.lock);
    s.failed = std::time(nullptr);
    return false;
}

bool Get(const std::string& repo, Repo* out) {
    State& s = S();
    std::lock_guard<std::mutex> hold(s.lock);
    const auto it = s.list.repos.find(repo);
    if (it == s.list.repos.end()) return false;
    *out = it->second;
    return true;
}

bool File(const std::string& githubUrl, std::string* body, size_t maxBytes, const std::function<void(uint64_t, uint64_t)>& progress) {
    Wanted w;
    Repo r;
    if (!Split(githubUrl, &w)) return false;
    if (w.tag.empty() ? !Current(w.repo, &r) : !Refresh(std::time(nullptr) - kRecent) || !Get(w.repo, &r)) return false;
    for (const auto& x : r.releases) {
        if (w.tag.empty() ? x.version != r.latest : x.tag != w.tag) continue;
        for (const auto& a : x.assets) {
            if (a.name != w.name) continue;
            if (a.size > maxBytes) return false;
            const std::wstring kept = a.size <= kSmall ? Dir() + L"\\" + util::W(a.sha) : L"";
            if (!kept.empty()) {  // a manifest that did not change is not asked again
                *body = util::ReadFile(kept);
                if (body->size() == a.size && net::ShaHex(*body) == a.sha) return true;
            }
            std::string base;
            {
                std::lock_guard<std::mutex> hold(S().lock);
                base = Base(S().list);
            }
            const std::string what = w.repo + " " + x.version + " " + a.name;
            const net::Answer got = Fetch(base + "r/" + w.repo + "/" + x.version + "/" + a.name, "", (size_t)a.size, 600, body, progress);
            if (!got.whole || body->size() != a.size || net::ShaHex(*body) != a.sha) {
                Log(what + ": not used (answer " + std::to_string(got.status) + ", " + std::to_string(body->size()) + " of " + std::to_string(a.size) + " bytes" +
                    (got.whole && body->size() == a.size ? ", another SHA-256" : "") + "), GitHub is next");
                body->clear();
                return false;
            }
            Log(what + ": " + std::to_string(a.size) + " bytes, SHA-256 is right");
            if (!kept.empty()) Keep(kept, *body);
            return true;
        }
        return false;
    }
    return false;
}

bool Api(const std::string& apiUrl, std::string* body) {
    if (apiUrl.compare(0, kApi.size(), kApi) != 0) return false;
    const std::string rest = apiUrl.substr(kApi.size());
    const size_t e = rest.find('/');
    const std::string repo = rest.substr(0, e), what = e == std::string::npos ? "" : rest.substr(e);
    const bool one = what == "/releases/latest";
    Repo r;
    if ((!one && what.compare(0, 10, "/releases?") != 0) || !Current(repo, &r)) return false;
    std::string out;
    bool newest = true;
    for (const auto& x : r.releases) {  // newest first
        if (one && x.version != r.latest) continue;
        if (newest && x.assets.empty()) return false;  // its files are only on GitHub
        newest = false;
        if (x.assets.empty()) continue;
        std::string files;
        for (const auto& a : x.assets)  // nothing in it needs an escape: Open let only plain names through
            files += std::string(files.empty() ? "" : ",") + "{\"name\":\"" + a.name + "\",\"size\":" + std::to_string(a.size) + ",\"digest\":\"sha256:" + a.sha +
                     "\",\"browser_download_url\":\"" + kGitHub + repo + "/releases/download/" + x.tag + "/" + a.name + "\"}";
        out += std::string(out.empty() ? "" : ",") + "{\"tag_name\":\"" + x.tag + "\",\"draft\":false,\"prerelease\":" + (x.pre ? "true" : "false") + ",\"published_at\":\"" + x.time +
               "\",\"assets\":[" + files + "]}";
    }
    if (out.empty()) return false;
    *body = one ? out : "[" + out + "]";
    return true;
}

std::string Pinned(const std::string& githubUrl) {
    Wanted w;
    Repo r;
    if (!Split(githubUrl, &w) || !w.tag.empty() || !Current(w.repo, &r)) return githubUrl;
    const Release* x = Latest(r);
    return x ? kGitHub + w.repo + "/releases/download/" + x->tag + "/" + w.name : githubUrl;
}

}  // namespace updates
