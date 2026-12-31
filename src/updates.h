#pragma once
// The update list: one small signed file on a public address of our own that says, for every game and for TwoFly itself, what the
// newest release is, with its notes and the size and SHA-256 of its files. One request instead of questions to GitHub per
// game, and no limit that everybody behind one internet address shares (a LAN party). Order everywhere: the list and
// the files next to it, else GitHub as before, else what is already known.
//
//   "updates 1 <128 hex>\n" + JSON     the signature (ECDSA P-256, r and s) is over the SHA-256 of everything after the first line
//   {"format":1,"serial":7,"base":"https://.../","repos":{"gta2-online":{"latest":"0.4.94","checked":"2026-12-31T02:00:00Z",
//    "more":true,"releases":[{"version","tag","time","pre","notes","assets":[{"name","size","sha256"}]}]}}}
//   the files: <base>r/<repo>/<version>/<name>
//
// Not an answer, so GitHub is asked: a wrong signature, a lower serial than the last one, a file that is not whole or has another
// SHA-256. base (optional) moves the list and the files to another address without a new TwoFly.
//
// A release that is on GitHub but not on the list yet: "checked" says when the maker last compared the repo with GitHub. When that
// and TwoFly's own last look are both more than a day ago, releases.cpp asks github.com for the newest version (one small
// request for that repo), and Check on a card always does. When GitHub has another version, GitHub counts for that repo until the
// list is newer again. So a forgotten list hides a release for a day at most, and a list that is looked after costs no request.
//
// Kept in My Games\TwoFly\cache\updates: the last good list and the small text files of releases by their SHA-256.
// Tests (only with TWOFLY_TESTMODE=1): TWOFLY_TEST_UPDATES=http://127.0.0.1:<port>/ with TWOFLY_TEST_UPDATES_KEY=<public key,
// 128 hex>. Without it a test has no list, unless TWOFLY_TEST_ONLINE=1.
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace updates {

struct Asset {
    std::string name, sha;
    uint64_t size = 0;
};
struct Release {
    std::string version, tag, time, notes;
    bool pre = false;
    std::vector<Asset> assets;  // empty: its files are only on GitHub
};
struct Repo {
    std::string latest;
    long long checked = 0;  // Unix time
    bool more = false;      // there are older releases than these
    std::vector<Release> releases;
};
struct List {
    long long serial = 0;
    std::string base;
    std::map<std::string, Repo> repos;
};

// Blocking. True: there is a good list that was asked for at notBefore (Unix time) or later. One request at a time; after a
// request without a good answer the next one is a minute later.
bool Refresh(long long notBefore);
bool Get(const std::string& repo, Repo* out);  // of the last good answer

// A file of a release of ours by its address at GitHub (.../releases/latest/download/<name> or .../releases/download/<tag>/<name>).
// True: it came from the address of the list, and its size and SHA-256 are right. False: get it from GitHub.
bool File(const std::string& githubUrl, std::string* body, size_t maxBytes, const std::function<void(uint64_t, uint64_t)>& progress = nullptr);
// The answer of GitHub's API about the releases of one of our repos (.../releases/latest or .../releases?...), made from the list: tag, files,
// sizes and digests, no notes. False: ask GitHub.
bool Api(const std::string& apiUrl, std::string* body);
// .../releases/latest/download/<name> with the version of the list in it: GitHub's "latest" can be a newer one by now, and files
// of two versions do not go together. Any other address, or no list: as it was.
std::string Pinned(const std::string& githubUrl);

long long Now();  // Unix time by the clock of the servers: the one of this PC can be wrong
void SetNow(long long date);
long long Time(const std::string& iso);  // "2026-12-31T02:00:00Z", 0 = not a time

bool Open(const std::string& raw, const std::string& publicKey, List* out, std::string* why);  // checks the signature and reads it

}  // namespace updates
