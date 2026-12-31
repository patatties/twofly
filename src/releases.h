#pragma once
// The releases of the games (and of TwoFly itself): their versions and release notes. Kept in
// My Games\TwoFly\cache\releases\<repo>.txt, so TwoFly knows the last answer without a connection too.
//
// First from the update list (updates.h): one request for all of them. Only without it, or when GitHub turns out to have something
// newer, read from GitHub's release feed (github.com/patatties/<repo>/releases.atom, src/atom.h: the newest 10) and the redirect
// of github.com/patatties/<repo>/releases/latest (the newest that is not a pre-release). Neither has an hourly limit.
// GitHub's API (api.github.com/repos/patatties/<repo>/releases) allows 60 requests per hour for one internet address,
// shared with the games' own updaters and every PC behind it, and counts a 304 too: it is asked only once per repo, for
// the releases older than the newest 10, stops when the limit is (nearly) reached, and leaves the last few to UPDATE.
//
// Tests (only with TWOFLY_TESTMODE=1): TWOFLY_TEST_API=http://127.0.0.1:<port> replaces api.github.com and github.com
// (see tools\test-github.ps1), and gameupdate::TestSource() still works.
#include <string>
#include <vector>

namespace releases {

struct Release {
    std::string version;  // digits and dots, without "v"
    std::string time;     // when it was published, as GitHub writes it (2026-12-11T22:21:56Z)
    std::string notes;    // as written by the maker: markdown, untrusted, at most kMaxNotes bytes
    bool pre = false;     // a pre-release
};

struct Info {
    long long time = 0;         // when GitHub last answered (Unix time), 0 = never
    std::vector<Release> list;  // newest version first; no drafts
    bool more = false;          // the repo has more (older) releases than these
};

enum class Answer {
    Cached,   // recent enough: not asked
    Fresh,    // GitHub answered (also: this repo has no releases)
    Limited,  // GitHub's limit: not before LimitedUntil()
    Failed,   // an answer that makes no sense
    Offline,  // no answer
};

// One round of questions. notBefore: an answer from this time on is recent enough.
struct Query {
    long long notBefore = 0;
    int offline = 0;  // after two games without any answer the rest is not asked
    bool github = false;  // also ask github.com whether it has a newer version than the update list (Check on a card)
};
Query Automatic();  // answers of the last 15 minutes are fine

// Blocking: for a worker thread. What was known stays known when there is no good answer.
Answer Ask(const std::string& repo, Query* query);

// GitHub was asked after the update list was compared with it (checked), and its newest version is another one than latest.
bool GitHubCounts(const std::string& repo, long long checked, const std::string& latest);

// What is known now, without asking. Never waits for the network.
Info Known(const std::string& repo);

// Unix time until when TwoFly does not ask GitHub, 0 = it may ask now.
long long LimitedUntil();

// The newest version ("" = none). pre: pre-releases count too.
std::string Newest(const Info& info, bool pre);

// The whole changelog, newest first, as plain text for a Windows edit control. With an update: what is newer than local
// first, and the rest in a part of its own. local "" = not known. Says so at the end when older releases are missing.
std::wstring Notes(const std::string& repo, const Info& info, bool pre, const std::string& local);

// Markdown to readable plain text: no markup, no control or direction characters. version: a first heading that only
// repeats it is left out.
std::wstring PlainText(const std::string& markdown, const std::string& version = "");

}  // namespace releases
