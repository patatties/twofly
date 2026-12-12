#pragma once
// What GitHub says about the releases of the games (and of TwoFly itself): their versions and release notes, from one request per game
// (api.github.com/repos/patatties/<repo>/releases). Kept in My Games\TwoFly\cache\releases\<repo>.txt, so TwoFly
// knows the last answer without a connection too.
//
// GitHub allows 60 of these requests per hour for one internet address, and counts a "nothing changed" answer (304 on
// our ETag) as well: the ETag saves the download only. So TwoFly asks as little as it can, stops asking when the limit
// is (nearly) reached, and leaves the last few requests to UPDATE.
//
// Tests (only with TWOFLY_TESTMODE=1): TWOFLY_TEST_API=http://127.0.0.1:<port> replaces api.github.com (see
// tools\test-github.ps1), and gameupdate::TestSource() still works.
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
};
Query Automatic();  // answers of the last 15 minutes are fine

// Blocking: for a worker thread. What was known stays known when there is no good answer.
Answer Ask(const std::string& repo, Query* query);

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
