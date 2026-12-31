#include "releases.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cwctype>
#include <ctime>
#include <map>
#include <mutex>

#include "atom.h"
#include "games.h"
#include "gameupdate.h"
#include "json.h"
#include "net.h"
#include "updates.h"
#include "util.h"

namespace releases {

namespace {

constexpr int kPerPage = 100;                    // the most that GitHub's API gives for one request
constexpr size_t kFeedSize = 10;                 // the releases in GitHub's feed
constexpr size_t kMaxAnswer = 4u << 20;          // bytes of one answer
constexpr size_t kMaxNotes = 16 * 1024;          // bytes kept of the notes of one release
constexpr size_t kMaxText = 60 * 1000;           // characters in the dialog
constexpr int kReserve = 5;                      // API requests left alone, for UPDATE
constexpr long long kTrust = 24 * 3600;          // so long after it was compared with GitHub the update list counts without a look there
constexpr char kHeader[] = "twofly-releases 4";  // first line of a cache file
constexpr char kHeader3[] = "twofly-releases 3"; //   up to 0.7.2: without the time of GitHub
constexpr char kHeader2[] = "twofly-releases 2"; //   up to 0.4.4: from the API, at most 100 releases
constexpr char kHeader1[] = "twofly-releases 1"; //   up to 0.4.1: the newest 20 releases

struct Entry {
    Info info;
    std::string etag;       // of the feed
    bool complete = false;  // the older releases came from the API once: the feed has the newest 10 only
    long long github = 0;   // when GitHub last confirmed this (updates::Now), 0 = never
};

std::mutex g_lock;  // the three below; never held while waiting for the network
std::map<std::string, Entry> g_known;
long long g_apiLimited = -1;  // until when the API is not asked; -1 = not read from the file yet
long long g_webLimited = 0;   // until when the feed is not asked (github.com said "too many")
std::mutex g_net;             // one request at a time

long long Now() { return (long long)std::time(nullptr); }

bool VersionOk(const std::string& v) {
    return !v.empty() && v.size() <= 20 && v[0] != '.' && v.find_first_not_of("0123456789.") == std::string::npos;
}

// At most max bytes, not in the middle of a character.
std::string Cut(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

// ---------------------------------------------------------------- cache files

std::wstring CachePath(const std::string& name) {
    const std::wstring dir = util::DataDir() + L"\\cache\\releases";
    static const bool made = [&dir] {
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        DeleteFileW((util::DataDir() + L"\\cache\\releases.txt").c_str());  // up to 0.4.0: versions only
        return true;
    }();
    (void)made;
    return dir + L"\\" + util::W(name) + L".txt";
}

std::string Escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c != '\r' && c != '\0') out += c;
    }
    return out;
}

std::string Unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) out += s[i];
        else if (s[++i] == 'n') out += '\n';
        else if (s[i] == 't') out += '\t';
        else out += s[i];
    }
    return out;
}

std::vector<std::string> SplitAt(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t p = 0;
    for (size_t e; (e = s.find(sep, p)) != std::string::npos; p = e + 1) out.push_back(s.substr(p, e - p));
    out.push_back(s.substr(p));
    return out;
}

// Lines: the header, "time <TAB> etag <TAB> more <TAB> complete <TAB> github", and per release "version <TAB> time <TAB> pre <TAB> notes".
Entry ReadEntry(const std::string& repo) {
    Entry e;
    const auto lines = SplitAt(util::ReadFile(CachePath(repo)), '\n');
    if (lines.size() < 2 || (lines[0] != kHeader && lines[0] != kHeader3 && lines[0] != kHeader2 && lines[0] != kHeader1)) return e;
    const bool now = lines[0] == kHeader, feed = now || lines[0] == kHeader3;
    auto f = SplitAt(lines[1], '\t');
    if (f.size() != (now ? 5u : feed ? 4u : 3u)) return e;
    e.info.time = std::atoll(f[0].c_str());
    if (e.info.time > Now()) e.info.time = 1;  // the clock was wrong then: ask again soon
    e.github = now ? std::atoll(f[4].c_str()) : e.info.time;
    if (feed) e.etag = f[1], e.complete = f[3] == "1";  // an etag of 0.4.4 and older is the API's
    else if (lines[0] == kHeader2) e.complete = true;  // the API's list of up to 100
    e.info.more = f[2] == "1";
    for (size_t i = 2; i < lines.size(); ++i) {
        f = SplitAt(lines[i], '\t');
        if (f.size() != 4 || !VersionOk(f[0])) continue;
        Release r;
        r.version = f[0];
        r.time = f[1];
        r.pre = f[2] == "1";
        r.notes = Unescape(f[3]);
        e.info.list.push_back(r);
    }
    return e;
}

void WriteEntry(const std::string& repo, const Entry& e) {
    std::string s = std::string(kHeader) + "\n" + std::to_string(e.info.time) + "\t" + Escape(e.etag) + "\t" +
                    (e.info.more ? "1" : "0") + "\t" + (e.complete ? "1" : "0") + "\t" + std::to_string(e.github) + "\n";
    for (const auto& r : e.info.list)
        s += r.version + "\t" + Escape(r.time) + "\t" + (r.pre ? "1" : "0") + "\t" + Escape(r.notes) + "\n";
    util::WriteFile(CachePath(repo), s);
}

Entry Load(const std::string& repo) {
    std::lock_guard<std::mutex> hold(g_lock);
    auto it = g_known.find(repo);
    if (it == g_known.end()) it = g_known.emplace(repo, ReadEntry(repo)).first;
    return it->second;
}

void Store(const std::string& repo, const Entry& e) {
    std::lock_guard<std::mutex> hold(g_lock);
    g_known[repo] = e;
    WriteEntry(repo, e);
}

// GitHub's API limit (60 an hour for one internet address). Only the first read of a repo's older releases uses the API.
void SetApiLimited(long long until) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        g_apiLimited = until;
        util::WriteFile(CachePath("limit"), std::to_string(until));  // a restart does not lift it
    }
    util::Log("github: API limit reached, not asking the API again for " + std::to_string(until - Now()) + " s");
}

long long ApiLimitedUntil() {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_apiLimited < 0) g_apiLimited = std::max(0ll, std::atoll(util::ReadFile(CachePath("limit")).c_str()));
    // GitHub's limit is per hour: a longer wait means that the clock was changed.
    if (g_apiLimited <= Now() || g_apiLimited > Now() + 2 * 3600) g_apiLimited = 0;
    return g_apiLimited;
}

// ---------------------------------------------------------------- the request

struct Reply {
    DWORD status = 0;  // 0 = no answer
    std::string body, etag, location;
    long long date = 0, reset = 0, retryAfter = -1, remaining = -1;
    bool whole = false;
};

std::string Header(HINTERNET r, const wchar_t* name) {
    wchar_t buf[512];
    DWORD len = sizeof buf;
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CUSTOM, name, buf, &len, WINHTTP_NO_HEADER_INDEX)) return {};
    return util::N(std::wstring(buf, len / sizeof(wchar_t)));
}

long long Number(const std::string& s) {
    return s.empty() || s.find_first_not_of("0123456789") != std::string::npos ? -1 : std::atoll(s.c_str());
}

// api: api.github.com, else github.com. follow: follow redirects (a renamed repo); not for releases/latest, whose
// redirect is the answer.
Reply Get(bool api, const std::wstring& path, const std::string& etag, bool follow = true) {
    Reply out;
    std::wstring host = api ? L"api.github.com" : L"github.com";
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    DWORD flags = WINHTTP_FLAG_SECURE;
    wchar_t test[64], mode[4];
    const std::wstring local = L"http://127.0.0.1:";
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_API", test, 64);
    if (n > local.size() && n < 64 && std::wstring(test, local.size()) == local &&
        GetEnvironmentVariableW(L"TWOFLY_TESTMODE", mode, 4) == 1 && mode[0] == L'1') {
        host = L"127.0.0.1";
        port = (INTERNET_PORT)_wtoi(test + local.size());
        flags = 0;
    }
    HINTERNET s = WinHttpOpen(L"twofly-launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return out;
    WinHttpSetTimeouts(s, 5000, 5000, 5000, 8000);
    HINTERNET c = net::Connect(s, host, port);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, flags)
                    : nullptr;
    net::StayLocal(r);
    if (r && !follow) {
        DWORD off = WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
    }
    std::wstring headers = api ? L"Accept: application/vnd.github+json\r\n" : L"Accept: application/atom+xml, */*\r\n";
    if (!etag.empty()) headers += L"If-None-Match: " + util::W(etag) + L"\r\n";
    if (r && WinHttpSendRequest(r, headers.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof out.status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &out.status, &len, WINHTTP_NO_HEADER_INDEX);
        out.etag = Header(r, L"ETag");
        out.location = Header(r, L"Location");
        out.remaining = Number(Header(r, L"X-RateLimit-Remaining"));
        out.reset = Number(Header(r, L"X-RateLimit-Reset"));
        out.retryAfter = Number(Header(r, L"Retry-After"));
        SYSTEMTIME st;
        len = sizeof st;
        FILETIME ft;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_DATE | WINHTTP_QUERY_FLAG_SYSTEMTIME, WINHTTP_HEADER_NAME_BY_INDEX, &st,
                                &len, WINHTTP_NO_HEADER_INDEX) &&
            SystemTimeToFileTime(&st, &ft))
            out.date = (long long)((((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000ull) -
                       11644473600ll;
        for (;;) {
            DWORD avail = 0, got = 0;
            if (!WinHttpQueryDataAvailable(r, &avail)) break;
            if (!avail) {
                out.whole = true;
                break;
            }
            const size_t old = out.body.size();
            if (old + avail > kMaxAnswer) break;
            out.body.resize(old + avail);
            if (!WinHttpReadData(r, &out.body[old], avail, &got)) got = 0;
            out.body.resize(old + got);
            if (!got) break;
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return out;
}

bool Parse(const std::string& body, Info* info) {
    json::J list;
    if (!json::ParseJson(body, &list) || list.t != json::J::Arr) return false;
    info->list.clear();
    info->more = list.a.size() >= (size_t)kPerPage;
    for (const auto& r : list.a) {
        const json::J *pre = r.Get("prerelease"), *draft = r.Get("draft");
        Release out;
        out.version = r.GetStr("tag_name");
        if (!out.version.empty() && (out.version[0] == 'v' || out.version[0] == 'V')) out.version.erase(0, 1);
        if (!VersionOk(out.version) || (draft && draft->n)) continue;
        out.pre = pre && pre->n;
        out.time = Cut(r.GetStr("published_at"), 20);
        out.notes = r.GetStr("body");
        if (out.notes.size() > kMaxNotes) out.notes = Cut(out.notes, kMaxNotes) + "\n\n(the rest of these notes is on GitHub)";
        info->list.push_back(out);
    }
    std::stable_sort(info->list.begin(), info->list.end(),
                     [](const Release& a, const Release& b) { return games::CompareVersions(a.version, b.version) > 0; });
    return true;
}

}  // namespace

Query Automatic() {
    Query q;
    q.notBefore = Now() - 15 * 60;
    return q;
}

Info Known(const std::string& repo) { return Load(repo).info; }

long long LimitedUntil() {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_webLimited <= Now() || g_webLimited > Now() + 2 * 3600) g_webLimited = 0;
    return g_webLimited;
}

namespace {

void SortNewestFirst(std::vector<Release>* list) {
    std::stable_sort(list->begin(), list->end(),
                     [](const Release& a, const Release& b) { return games::CompareVersions(a.version, b.version) > 0; });
}

std::string Version(std::string tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    return VersionOk(tag) ? tag : std::string();
}

// How long GitHub asks to wait, by its own clock (the one of this PC can be off).
long long Wait(const Reply& r) {
    const long long date = r.date ? r.date : Now();
    if (r.retryAfter >= 0) return std::min(std::max(r.retryAfter, 1ll), 3600ll);
    if (r.reset > date) return std::min(r.reset - date, 3600ll) + 1;
    return 60;
}

// The whole list from the API, once per repo: the feed has the newest 10 only. False: not now (limit, no answer).
bool ReadHistory(const std::string& repo, Entry* e) {
    if (ApiLimitedUntil()) return false;
    const Reply r = Get(true, L"/repos/patatties/" + util::W(repo) + L"/releases?per_page=" + std::to_wstring(kPerPage), "");
    if (r.status == 403 || r.status == 429) {
        SetApiLimited(Now() + Wait(r));
        return false;
    }
    if (r.remaining >= 0 && r.remaining <= kReserve) SetApiLimited(Now() + Wait(r));  // this answer still counts
    Info all;
    if (r.status != 200 || !r.whole || !Parse(r.body, &all)) {
        util::Log("github: no history for " + repo + " (answer " + std::to_string(r.status) + ")");
        return false;
    }
    // The newest ones as the feed has them now; the API adds the older ones, and which ones are pre-releases.
    std::map<std::string, const Release*> api;
    for (const auto& x : all.list) api[x.version] = &x;
    for (auto& x : e->info.list) {
        auto it = api.find(x.version);
        if (it == api.end()) continue;
        x.pre = it->second->pre;
        x.time = it->second->time;
        api.erase(it);
    }
    for (const auto& x : all.list)
        if (api.count(x.version)) e->info.list.push_back(x);
    SortNewestFirst(&e->info.list);
    e->info.more = all.more;
    e->complete = true;
    return true;
}

}  // namespace

namespace {

// The releases as GitHub has them.
//
// The feed (github.com/<owner>/<repo>/releases.atom) has no hourly limit like the API: CHECK FOR UPDATES can ask it as
// often as it likes. It has the newest 10 releases and does not say which are pre-releases; github.com's redirect of
// releases/latest says which one is the newest that is not. The older releases come from the API, once.
Answer AskGitHub(const std::string& repo, Query* query, Entry e) {
    if (LimitedUntil()) return Answer::Limited;
    if (query->offline >= 2) return Answer::Offline;

    const std::wstring base = L"/patatties/" + util::W(repo) + L"/releases";
    const Reply r = Get(false, base + L".atom", e.etag);
    if (!r.status) {
        ++query->offline;
        util::Log("github: no answer for " + repo);
        return Answer::Offline;
    }
    query->offline = 0;
    if (r.date) updates::SetNow(r.date);
    if (r.status == 429 || r.status == 403) {
        const long long until = Now() + Wait(r);
        {
            std::lock_guard<std::mutex> hold(g_lock);
            g_webLimited = until;
        }
        util::Log("github: too many requests for the feed, not asking again for " + std::to_string(until - Now()) + " s");
        return Answer::Limited;
    }

    if (r.status == 404) {  // no such repo (yet): the same as no releases
        e = Entry();
        e.complete = true;
    } else if (r.status == 304 && !e.etag.empty()) {
        if (!e.complete && e.info.list.size() >= kFeedSize) ReadHistory(repo, &e);
    } else if (r.status == 200) {
        std::vector<atom::Entry> feed;
        if (!r.whole || !atom::Parse(r.body, &feed)) {
            util::Log("github: unreadable feed for " + repo + " (" + std::to_string(r.body.size()) + " bytes)");
            return Answer::Failed;
        }
        // Which one is the newest that is not a pre-release: 302 to .../releases/tag/<tag>, else there is none.
        const Reply l = Get(false, base + L"/latest", "", false);
        std::string latest;
        const bool knowLatest = l.status == 302 || l.status == 301 || l.status == 404;
        const size_t at = l.location.rfind("/tag/");
        if ((l.status == 302 || l.status == 301) && at != std::string::npos) latest = Version(l.location.substr(at + 5));

        std::map<std::string, Release> old;
        for (const auto& x : e.info.list) old[x.version] = x;
        Info info;
        std::string oldest;
        for (const auto& f : feed) {
            Release x;
            x.version = Version(f.tag);
            if (x.version.empty()) continue;
            auto it = old.find(x.version);
            x.time = it != old.end() && !it->second.time.empty() ? it->second.time : f.updated;
            x.notes = f.notes;
            if (x.notes.size() > kMaxNotes) x.notes = Cut(x.notes, kMaxNotes) + "\n\n(the rest of these notes is on GitHub)";
            if (knowLatest) x.pre = latest.empty() || games::CompareVersions(x.version, latest) > 0 ||
                                    (it != old.end() && it->second.pre && x.version != latest);
            else x.pre = it != old.end() && it->second.pre;
            if (oldest.empty() || games::CompareVersions(x.version, oldest) < 0) oldest = x.version;
            info.list.push_back(x);
        }
        if (feed.size() < kFeedSize) {  // the feed has them all
            e.complete = true;
            info.more = false;
        } else {  // the older ones as they were known
            for (const auto& x : e.info.list)
                if (games::CompareVersions(x.version, oldest) < 0) info.list.push_back(x);
            info.more = e.complete ? e.info.more : true;
        }
        SortNewestFirst(&info.list);
        e.info = info;
        e.etag = r.etag;
        if (!e.complete) ReadHistory(repo, &e);
    } else {
        util::Log("github: answer " + std::to_string(r.status) + " for " + repo);
        return Answer::Failed;
    }
    e.info.time = Now();
    e.github = updates::Now();
    Store(repo, e);
    return Answer::Fresh;
}

// The version behind github.com's releases/latest: one small request. "" = no answer, or there is no release.
std::string LatestAtGitHub(const std::string& repo, Query* query) {
    if (LimitedUntil() || query->offline >= 2) return {};
    const Reply l = Get(false, L"/patatties/" + util::W(repo) + L"/releases/latest", "", false);
    if (!l.status) ++query->offline;
    else query->offline = 0;
    const size_t at = l.location.rfind("/tag/");
    return (l.status == 302 || l.status == 301) && at != std::string::npos ? Version(l.location.substr(at + 5)) : std::string();
}

// The answer of the update list for this repo. What GitHub said later than the maker of the list looked there counts more.
Answer FromList(const std::string& repo, const updates::Repo& r, Query* query, Entry e) {
    if (r.checked >= e.github || e.info.list.empty()) {
        Info info;
        for (const auto& x : r.releases) info.list.push_back({x.version, x.time, x.notes, x.pre});
        SortNewestFirst(&info.list);
        const std::string oldest = info.list.back().version;  // there is one at least
        info.more = r.more && (!e.complete || e.info.more);
        if (r.more)  // the older ones as they were known
            for (const auto& x : e.info.list)
                if (games::CompareVersions(x.version, oldest) < 0) info.list.push_back(x);
        e.info = info;
        e.complete = e.complete || !r.more;
        e.etag.clear();  // it belongs to what the feed said, and that is not this any more
    }
    e.info.time = Now();
    const std::string have = Newest(e.info, false);
    if (query->github || updates::Now() - std::max(r.checked, e.github) > kTrust) {
        const std::string there = LatestAtGitHub(repo, query);
        if (!there.empty() && there == have) {
            e.github = updates::Now();
        } else if (!there.empty()) {
            util::Log("github: " + repo + " has " + there + ", the update list has " + r.latest + ": GitHub counts");
            Store(repo, e);
            return AskGitHub(repo, query, e);
        }
    }
    Store(repo, e);
    return Answer::Fresh;
}

}  // namespace

bool GitHubCounts(const std::string& repo, long long checked, const std::string& latest) {
    const Entry e = Load(repo);
    const std::string there = Newest(e.info, false);
    return e.github > checked && !there.empty() && there != latest;
}

Answer Ask(const std::string& repo, Query* query) {
    auto recent = [&](const Entry& k) { return k.info.time && k.info.time >= query->notBefore && (!query->github || k.github >= query->notBefore); };
    if (recent(Load(repo))) return Answer::Cached;  // without waiting for the request of another thread
    std::lock_guard<std::mutex> one(g_net);
    Entry e = Load(repo);
    if (recent(e)) return Answer::Cached;

    const std::wstring folder = gameupdate::TestSource();
    if (!folder.empty()) {  // tests of INSTALL MOD: files instead of GitHub
        if (!Parse(util::ReadFile(folder + L"\\" + util::W(repo) + L"-releases.json"), &e.info)) return Answer::Offline;
        e.info.time = Now();
        e.complete = true;
        Store(repo, e);
        return Answer::Fresh;
    }
    updates::Repo r;
    if (updates::Refresh(query->notBefore) && updates::Get(repo, &r)) return FromList(repo, r, query, e);
    return AskGitHub(repo, query, e);
}

std::string Newest(const Info& info, bool pre) {
    for (const auto& r : info.list)
        if (pre || !r.pre) return r.version;
    return {};
}

// ---------------------------------------------------------------- notes as plain text

namespace {

// Nothing invisible, and nothing that turns the text around it: the notes come from the internet.
std::wstring Visible(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'\t' || c == 0xA0) out += L' ';
        else if (c == L'\n' || (c >= 0x20 && !(c >= 0x7F && c < 0xA0) && !(c >= 0x200B && c <= 0x200F && c != 0x200D) &&
                                !(c >= 0x2028 && c <= 0x202E) && !(c >= 0x2060 && c <= 0x206F) && c != 0xFEFF && c != 0x61C))
            out += c;
    }
    return out;
}

bool Has(const std::wstring& s, size_t at, const wchar_t* what) { return s.compare(at, wcslen(what), what) == 0; }

// The HTML tags that release notes use; any other <word> is text ("--join-lobby <id>").
size_t HtmlTag(const std::wstring& s, size_t at) {
    static const wchar_t* const known[] = {L"a", L"b", L"br", L"code", L"details", L"div", L"em", L"h1", L"h2", L"h3", L"h4",
                                           L"hr", L"i", L"img", L"kbd", L"li", L"ol", L"p", L"picture", L"pre", L"s", L"script",
                                           L"source", L"span", L"strong", L"style", L"sub", L"summary", L"sup", L"table",
                                           L"tbody", L"td", L"th", L"thead", L"tr", L"u", L"ul"};
    size_t b = at + 1 + (at + 1 < s.size() && s[at + 1] == L'/'), e = b;
    while (e < s.size() && e - b < 10 && iswalnum(s[e])) ++e;
    const size_t close = s.find(L'>', e);
    if (e == b || close == std::wstring::npos || close - at > 1000 || !(s[e] == L'>' || s[e] == L'/' || s[e] == L' ')) return 0;
    const std::wstring name = s.substr(b, e - b);
    for (const wchar_t* k : known)
        if (_wcsicmp(k, name.c_str()) == 0) return close + 1 - at;
    return 0;
}

std::wstring Inline(const std::wstring& s, int depth = 0) {
    if (s.size() > 4000) return s;  // not written by a person: do not spend time on it
    static const std::pair<const wchar_t*, const wchar_t*> entities[] = {
        {L"&lt;", L"<"}, {L"&gt;", L">"}, {L"&quot;", L"\""}, {L"&#39;", L"'"}, {L"&nbsp;", L" "}, {L"&amp;", L"&"}};
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const wchar_t c = s[i];
        if (c == L'\\' && i + 1 < s.size() && s[i + 1] < 128 && iswpunct(s[i + 1])) {
            out += s[i + 1];
            i += 2;
            continue;
        }
        if (c == L'`') {  // code: exactly as it is
            size_t n = 1;
            while (i + n < s.size() && s[i + n] == L'`') ++n;
            const size_t e = s.find(std::wstring(n, L'`'), i + n);
            if (e != std::wstring::npos) {
                out += s.substr(i + n, e - i - n);
                i = e + n;
            } else {
                out += s.substr(i, n);
                i += n;
            }
            continue;
        }
        if (c == L'<') {
            if (const size_t n = HtmlTag(s, i)) {
                i += n;
                continue;
            }
            const size_t e = s.find(L'>', i);  // <https://...>
            if (Has(s, i, L"<http") && e != std::wstring::npos) {
                out += s.substr(i + 1, e - i - 1);
                i = e + 1;
                continue;
            }
        }
        if (c == L'&') {
            bool hit = false;
            for (const auto& en : entities)
                if (!hit && Has(s, i, en.first)) out += en.second, i += wcslen(en.first), hit = true;
            if (hit) continue;
        }
        const bool image = c == L'!' && i + 1 < s.size() && s[i + 1] == L'[';
        if ((c == L'[' || image) && depth < 4) {  // [text](address) -> text (address); an image is only its text
            const size_t b = i + (image ? 2 : 1);
            size_t t = b;
            for (int open = 1; t < s.size(); ++t)
                if ((s[t] == L'[' && ++open) || (s[t] == L']' && --open == 0)) {
                    if (!open) break;
                }
            const size_t e = t + 1 < s.size() && s[t + 1] == L'(' ? s.find(L')', t) : std::wstring::npos;
            if (e != std::wstring::npos) {
                const std::wstring text = Inline(s.substr(b, t - b), depth + 1);
                std::wstring url = s.substr(t + 2, e - t - 2);
                url = url.substr(0, url.find(L' '));
                if (image) out += text.empty() ? L"" : L"(picture: " + text + L")";
                else out += text.empty() || text == url ? url : text + L" (" + url + L")";
                i = e + 1;
                continue;
            }
        }
        if (c == L'*' || c == L'_' || c == L'~') {
            size_t n = 1;
            while (i + n < s.size() && s[i + n] == c) ++n;
            // Markup when it hugs a word and its pair follows or went before; "2 * 3" and GTA2_NET_JOIN stay.
            const bool before = i > 0 && !iswspace(s[i - 1]), after = i + n < s.size() && !iswspace(s[i + n]);
            const std::wstring mark(n, c);
            const bool word = c == L'_' && i > 0 && i + n < s.size() && iswalnum(s[i - 1]) && iswalnum(s[i + n]);
            const bool pair = (after && s.find(mark, i + n) != std::wstring::npos) || (before && i && s.rfind(mark, i - 1) != std::wstring::npos);
            if (n > 3 || (c == L'~' && n != 2) || word || !pair) out += mark;
            i += n;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

std::wstring TrimRight(std::wstring s) {
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    return s;
}

}  // namespace

std::wstring PlainText(const std::string& markdown, const std::string& version) {
    std::wstring all = util::W(markdown);
    for (size_t b; (b = all.find(L"<!--")) != std::wstring::npos;) {
        const size_t e = all.find(L"-->", b);
        all.erase(b, e == std::wstring::npos ? e : e + 3 - b);
    }
    all = Visible(all);
    std::vector<std::wstring> lines;
    bool code = false, first = true;
    size_t p = 0;
    while (p <= all.size()) {
        size_t e = all.find(L'\n', p);
        if (e == std::wstring::npos) e = all.size();
        std::wstring line = TrimRight(all.substr(p, e - p));
        p = e + 1;
        size_t in = line.find_first_not_of(L' ');
        if (in == std::wstring::npos) in = line.size();
        if (Has(line, in, L"```") || Has(line, in, L"~~~")) {
            code = !code;
            continue;
        }
        if (code) {
            lines.push_back(L"    " + line);
            continue;
        }
        std::wstring t = line.substr(in);
        while (!t.empty() && t[0] == L'>') t.erase(0, t.size() > 1 && t[1] == L' ' ? 2 : 1);
        if (t.size() >= 3 && t.find_first_not_of(L"-=*_ |:") == std::wstring::npos) continue;  // rules, table headers
        size_t hash = t.find_first_not_of(L'#');
        if (hash != std::wstring::npos && hash >= 1 && hash <= 6 && t[hash] == L' ') {
            t = Inline(TrimRight(t.substr(hash + 1)));
            if (first && !version.empty() && t.find(util::W(version)) != std::wstring::npos && t.size() < 60) {
                first = false;
                continue;
            }
            if (!lines.empty()) lines.push_back(L"");
            lines.push_back(t);
        } else if (t.size() > 2 && (t[0] == L'-' || t[0] == L'*' || t[0] == L'+') && t[1] == L' ') {
            lines.push_back(std::wstring(std::min(in, (size_t)12), L' ') + L"\x2022 " + Inline(t.substr(2)));
        } else {
            lines.push_back(std::wstring(std::min(in, (size_t)12), L' ') + Inline(t));
        }
        if (!t.empty()) first = false;
    }
    std::wstring out;
    bool blank = true;  // no empty lines at the start, and one at a time
    for (const auto& l : lines) {
        const bool empty = TrimRight(l).empty();
        if (empty && blank) continue;
        blank = empty;
        out += (empty ? L"" : l) + L"\r\n";
    }
    return TrimRight(out);
}

namespace {

std::wstring Block(const Release& r, bool installed) {
    std::wstring when;
    SYSTEMTIME utc{}, here{};
    if (swscanf(util::W(r.time).c_str(), L"%4hu-%2hu-%2huT%2hu:%2hu", &utc.wYear, &utc.wMonth, &utc.wDay, &utc.wHour,
                &utc.wMinute) == 5 &&
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &here)) {
        static const wchar_t* const month[] = {L"January", L"February", L"March", L"April", L"May", L"June", L"July",
                                               L"August", L"September", L"October", L"November", L"December"};
        if (here.wMonth >= 1 && here.wMonth <= 12)
            when = L"  \x00B7  " + std::to_wstring(here.wDay) + L" " + month[here.wMonth - 1] + L" " + std::to_wstring(here.wYear);
    }
    std::wstring text = PlainText(r.notes, r.version);
    if (text.empty()) text = L"No notes for this version.";
    return L"VERSION " + util::W(r.version) + when + (r.pre ? L"  \x00B7  pre-release" : L"") +
           (installed ? L"  \x00B7  INSTALLED" : L"") + L"\r\n\r\n" + text;
}

}  // namespace

std::wstring Notes(const std::string& repo, const Info& info, bool pre, const std::string& local) {
    const std::wstring gap = L"\r\n\r\n\r\n", rule(40, L'\x2500');
    auto heading = [&](const std::wstring& t) { return rule + L"\r\n" + t + L"\r\n" + rule + L"\r\n\r\n"; };
    std::vector<const Release*> list;
    for (const auto& r : info.list)
        if (pre || !r.pre) list.push_back(&r);
    const bool news = !local.empty() && !list.empty() && games::CompareVersions(list[0]->version, local) > 0;
    std::wstring out = news ? heading(L"NEW IN THIS UPDATE") : L"";
    bool old = !news;
    size_t shown = 0;
    for (const Release* r : list) {
        const int c = local.empty() ? 1 : games::CompareVersions(r->version, local);
        std::wstring block = Block(*r, c == 0);
        if (!old && c <= 0) block = heading(L"ALREADY INSTALLED") + block, old = true;
        if (shown && out.size() + block.size() > kMaxText) break;
        out += (shown ? gap : L"") + block;
        ++shown;
    }
    const size_t left = list.size() - shown;
    if (left || info.more)
        out += gap + rule + L"\r\n" +
               (left ? L"The list stops here: " + std::to_wstring(left) + (info.more ? L" (or more)" : L"") +
                           (left == 1 && !info.more ? L" older release does not fit." : L" older releases do not fit.")
                     : std::wstring(L"The list stops here: TwoFly knows the newest ") + std::to_wstring(list.size()) +
                           L" releases only, so there may be older ones.") +
               L" All of them are at github.com/patatties/" + util::W(repo) + L"/releases";
    return out;
}

}  // namespace releases
