// The update list (src/updates.cpp): versions, notes, files and TwoFly's own update from the signed list, from GitHub when that does not
// work, and what is known when nothing works. The address of the list is the server in harness.cpp, signed here with a key of the test.
#include "signed.h"

#include <bcrypt.h>

#include <ctime>
#include <functional>

#include "../src/updates.h"
#include "../src/util.h"

using namespace t;

namespace {

S Hex(const unsigned char* p, size_t n) {
    S out;
    for (size_t i = 0; i < n; ++i) out += "0123456789abcdef"[p[i] >> 4], out += "0123456789abcdef"[p[i] & 15];
    return out;
}
struct Signer {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    S open;
    Signer() {
        BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
        BCryptGenerateKeyPair(alg, &key, 256, 0);
        BCryptFinalizeKeyPair(key, 0);
        unsigned char b[72];
        ULONG n = 0;
        BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, b, sizeof b, &n, 0);
        open = Hex(b + 8, 64);
    }
    S Sign(const S& body) const {
        unsigned char digest[32], sig[64];
        const S hex = Sha(body);
        for (int i = 0; i < 32; ++i) digest[i] = (unsigned char)strtoul(hex.substr(i * 2, 2).c_str(), nullptr, 16);
        ULONG n = 0;
        BCryptSignHash(key, nullptr, digest, 32, sig, 64, &n, 0);
        return "updates 1 " + Hex(sig, 64) + "\n" + body;
    }
};
S Iso(long long ago) {
    const time_t at = time(nullptr) - ago;
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", gmtime(&at));
    return b;
}
S RepoJson(const S& repo, const S& version, const Files& files, long long ago = 60, const S& older = "") {
    S f, o;
    for (const auto& x : files) f += S(f.empty() ? "" : ",") + "{\"name\":\"" + x.first + "\",\"size\":" + std::to_string(x.second.size()) + ",\"sha256\":\"" + Sha(x.second) + "\"}";
    if (!older.empty()) o = ",{\"version\":\"" + older + "\",\"tag\":\"v" + older + "\",\"time\":\"2026-12-01T10:00:00Z\",\"notes\":\"Listed notes of " + older + "\"}";
    return "\"" + repo + "\":{\"latest\":\"" + version + "\",\"checked\":\"" + Iso(ago) + "\",\"more\":false,\"releases\":[{\"version\":\"" + version + "\",\"tag\":\"v" + version +
           "\",\"time\":\"2026-12-30T10:00:00Z\",\"notes\":\"Listed notes of " + version + "\\n- one\",\"assets\":[" + f + "]}" + o + "]}";
}
S List(int serial, const std::vector<S>& repos, const S& more = "") {
    S r;
    for (const auto& x : repos) r += S(r.empty() ? "" : ",") + x;
    return "{\"format\":1,\"serial\":" + std::to_string(serial) + more + ",\"repos\":{" + r + "}}";
}
S Feed(const S& tag) {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<feed xmlns=\"http://www.w3.org/2005/Atom\">\n<entry>\n<id>tag:github.com,2008:Repository/1/" + tag +
           "</id>\n<updated>2026-12-13T01:49:12Z</updated>\n<content type=\"html\">&lt;p&gt;GitHub notes of " + tag + "&lt;/p&gt;</content>\n</entry>\n</feed>\n";
}
const S& Old() { static const S s = [] { S f = StubExe() + tft::kVersionMark + "1.0.0"; f.resize((f.size() / 512 + 1) * 512); return f; }(); return s; }
S Exe(const S& version) { return Swap(Old(), S(tft::kVersionMark) + "1.0.0", S(tft::kVersionMark) + version); }
S Manifest(const S& version, const S& exe) { return "version " + version + "\nlauncher " + version + " " + Sha(exe) + " " + std::to_string(exe.size()) + " TwoFly.exe\n"; }

struct Pc : Lab {
    Server& s = *new Server;
    Signer key;
    S x = top + "\\TwoFly.exe";
    int serial = 0;
    explicit Pc(const S& name) : Lab(name) {
        Put(x, Old());
        env["TFT_EXE"] = x;
        env["TWOFLY_NOUPDATE"] = env["TWOFLY_SELFUPDATED"] = "";
        env["TWOFLY_NOWATCH"] = "1", env["TWOFLY_TEST_MOVE"] = "none";
        env["TWOFLY_TEST_API"] = s.Url();
        env["TWOFLY_UPDATE_URL"] = dir + "\\github";  // the files of TwoFly's latest release at GitHub
        env["TWOFLY_TEST_UPDATES"] = s.Url() + "/u/";
        env["TWOFLY_TEST_UPDATES_KEY"] = key.open;
        Put(games, {{"GTA2\\GTA2.exe", StubExe()}});
    }
    Files Own(const S& version) { return {{"TwoFly.exe", Exe(version)}, {"twofly-manifest.txt", Manifest(version, Exe(version))}}; }
    void Offer(const S& repo, const S& version, const Files& files) {
        for (const auto& f : files) s.Set("/u/r/" + repo + "/" + version + "/" + f.first, f.second);
    }
    void OnList(const S& own, const S& gta, long long ago = 60) {
        Offer("twofly", own, Own(own)), Offer("gta2-online", gta, {{"gta2-online-" + gta + ".zip", "zip"}});
        s.Set("/u/list.json", key.Sign(List(++serial, {RepoJson("twofly", own, Own(own), ago), RepoJson("gta2-online", gta, {{"gta2-online-" + gta + ".zip", "zip"}}, ago)})));
    }
    void OnGitHub(const S& own, const S& gta) {
        Put(dir + "\\github", Own(own));
        for (const auto& r : {std::make_pair(S("twofly"), own), std::make_pair(S("gta2-online"), gta)}) s.Set("/feed/" + r.first, Feed("v" + r.second)), s.Set("/latest/" + r.first, "v" + r.second);
    }
    S Known(const S& repo) { return Read(data + "\\cache\\releases\\" + repo + ".txt"); }
    void Later() {  // the answers are old, so that TwoFly asks again
        for (const S repo : {"twofly", "gta2-online"}) {
            const S f = data + "\\cache\\releases\\" + repo + ".txt", c = Read(f);
            const size_t line = c.find('\n') + 1, tab = c.find('\t', line);
            if (line && tab != S::npos) Put(f, c.substr(0, line) + "1000" + c.substr(tab));
        }
        const S f = data + "\\cache\\updates\\list.txt", c = Read(f);
        if (!c.empty()) Put(f, "1000" + c.substr(c.find('\t')));
    }
    S Go(const Env& more = {}) {  // one start and the ones that follow from it: the log
        const size_t from = Log().size();
        App* a = &Start(more);
        for (int i = 0; i < 3; ++i) {
            const HWND w = a->Window();
            if (more.count("TWOFLY_TEST_CHECKONE")) Until([&] { return Rx(Log().substr(from), "check GTA2"); });
            int times = 0;
            Until([&] {
                DWORD_PTR r = 0;
                times = SendMessageTimeoutW(w, tft::kAgent, tft::kIdle, 0, SMTO_NORMAL, 10000, &r) && r ? times + 1 : 0;
                return times == 2 || !a->Running();
            });
            if (a->Running()) {
                a->Close();
                break;
            }
            if (!Rx(Log().substr(from), "restarting as v")) break;
            a = &Next();
        }
        return Log().substr(from);
    }
    bool Is(const S& version) { return Read(x) == Exe(version); }
    S Asked() {
        S out;
        for (const auto& r : s.Requests()) out += r + "\n";
        s.Forget();
        return out;
    }
};

}  // namespace

CASE("updates: only the list") {
    Pc p("a");
    p.env["TWOFLY_TEST_API"] = Nobody();
    p.OnList("2.0.0", "0.4.95");
    S l = p.Go(), asked = p.Asked();
    Check(p.Is("2.0.0") && Has(l, "TwoFly updated from 1.0.0 to 2.0.0") && Has(l, "start, version 2.0.0"), "TwoFly updates itself from the list while GitHub is gone", l);
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.95\t.*Listed notes of 0\\.4\\.95"), "the newest version of a game and its notes are from the list", p.Known("gta2-online"));
    Check(Count(asked, "list\\.json") <= 2 && Count(asked, "TwoFly\\.exe") == 1 && Count(asked, "manifest") == 1, "every file is asked once", asked);
    p.Later();
    l = p.Go(), asked = p.Asked();
    Check(asked == "304 /u/list.json\n" && Has(l, "TwoFly is up to date"), "a start without news: one request, and the answer to that is 'not changed'", asked + l);
    p.OnList("2.0.0", "0.4.96");
    p.Later();
    p.Go();
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.96\t") && !Has(p.Known("gta2-online"), "0.4.95"), "a new release of a game is there at the next start", p.Known("gta2-online"));
    p.OnList("2.0.0", "0.4.94");
    p.Later();
    p.Go();
    Check(!Has(p.Known("gta2-online"), "0.4.96"), "a release that was taken back is gone too", p.Known("gta2-online"));
}
CASE("updates: only GitHub") {
    for (const S how : {"gone", "404", "503"}) {
        Pc p(how);
        if (how == "gone") p.env["TWOFLY_TEST_UPDATES"] = Nobody() + "/";
        if (how == "503") p.OnList("9.0.0", "9.9.9"), p.s.Set("/u/list.json", "<html>busy</html>");
        p.OnGitHub("2.0.0", "0.4.95");
        const S l = p.Go();
        Check(p.Is("2.0.0") && Has(l, "start, version 2.0.0"), how + ": TwoFly updates itself from GitHub", l);
        Check(Has(p.Known("gta2-online"), "GitHub notes of v0.4.95"), how + ": the versions are from GitHub", p.Known("gta2-online"));
    }
}
CASE("updates: neither of the two") {
    Pc p("a");
    p.OnList("1.0.0", "0.4.95");
    p.Go();
    p.s.Down(true);
    p.Later();
    p.env["TWOFLY_UPDATE_URL"] = p.dir + "\\none";
    const S l = p.Go();
    Check(p.Is("1.0.0") && Has(l, "no update information") && Rx(p.Known("gta2-online"), "^0\\.4\\.95\t"), "TwoFly starts, and knows what it knew", l);
}
CASE("updates: a list that is not right") {
    const struct {
        const char* what;
        std::function<S(Pc&, const S&)> make;
        const char* log;
    } bad[] = {
        {"signed by somebody else", [](Pc&, const S& b) { return Signer().Sign(b); }, "its signature is wrong"},
        {"changed after signing", [](Pc& p, const S& b) { return Swap(p.key.Sign(b), "\"9.0.0\"", "\"9.0.1\""); }, "its signature is wrong"},
        {"without a signature", [](Pc&, const S& b) { return b; }, "this is not a list"},
        {"signed, but no list", [](Pc& p, const S&) { return p.key.Sign("{\"format\":1,\"serial\":"); }, "it cannot be read"},
        {"signed, with a path as a name", [](Pc& p, const S& b) { return p.key.Sign(Swap(b, "TwoFly.exe", "../TwoFly.exe")); }, "it cannot be read"},
        {"with a lower serial", [](Pc& p, const S& b) { return p.key.Sign(Swap(b, "\"serial\":7", "\"serial\":4")); }, "serial 4 is older than 5"},
    };
    int i = 0;
    for (const auto& b : bad) {
        Pc p(std::to_string(i++));
        p.serial = 4, p.OnList("1.0.0", "0.4.90");
        p.Go();
        p.Later();
        p.Offer("twofly", "9.0.0", p.Own("9.0.0"));
        p.s.Set("/u/list.json", b.make(p, List(7, {RepoJson("twofly", "9.0.0", p.Own("9.0.0")), RepoJson("gta2-online", "9.9.9", {{"a.zip", "zip"}})})));
        p.OnGitHub("2.0.0", "0.4.95");
        const S l = p.Go();
        Check(Has(l, b.log), S(b.what) + ": not used, and the log says why", l);
        Check(p.Is("2.0.0") && Rx(p.Known("gta2-online"), "^0\\.4\\.95\t") && !Has(p.Known("gta2-online"), "9.9.9"), S(b.what) + ": GitHub is asked", l + p.Known("gta2-online"));
    }
}
CASE("updates: files that are not right") {
    for (const S how : {"damaged", "half", "missing"}) {
        for (const bool github : {true, false}) {
            Pc p(how + (github ? "1" : "0"));
            p.OnList("2.0.0", "0.4.95");
            if (how == "damaged") p.s.Bad("TwoFly.exe", 9);
            if (how == "half") p.s.Cut("TwoFly.exe", 9);
            if (how == "missing") p.s.Take("/u/r/twofly/2.0.0/TwoFly.exe");
            if (github) p.OnGitHub("2.0.0", "0.4.95");
            const S l = p.Go(), what = "TwoFly.exe " + how + (github ? ": " : ", and no GitHub: ");
            Check(Has(l, "2.0.0 TwoFly.exe: not used"), what + "not used", l);
            if (github) Check(p.Is("2.0.0") && Has(l, "start, version 2.0.0"), what + "GitHub has a good one", l);
            else Check(p.Is("1.0.0") && !There(p.x + ".new") && Count(l, "start, version") == 1, what + "the old one stays and goes on", l);
        }
    }
    Pc p("list");  // half a list
    p.OnList("2.0.0", "0.4.95");
    p.s.Cut("list.json", 9);
    p.OnGitHub("1.0.0", "0.4.94");
    const S l = p.Go();
    Check(Has(l, "no list (answer 200") && p.Is("1.0.0") && Rx(p.Known("gta2-online"), "^0\\.4\\.94\t"), "half a list: GitHub is asked", l);
}
CASE("updates: GitHub has a newer release than the list") {
    Pc p("a");
    p.OnList("1.0.0", "0.4.95", 3600);
    p.OnGitHub("2.0.0", "0.4.96");
    S l = p.Go(), asked = p.Asked();
    Check(!Rx(asked, "^(feed|latest|api)") && p.Is("1.0.0"), "the maker compared them an hour ago: GitHub is not asked", asked);
    p.Later();
    l = p.Go({{"TWOFLY_TEST_CHECKONE", "gta2"}, {"TWOFLY_NOUPDATE", "1"}}), asked = p.Asked();
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.96\t") && Rx(asked, "^latest gta2-online") && !Has(asked, "twofly 200"), "Check on the card: GitHub is asked about that game, and its version counts", asked + l);
    p.Later();
    l = p.Go({{"TWOFLY_NOUPDATE", "1"}}), asked = p.Asked();
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.96\t") && !Rx(asked, "^(feed|latest|api) gta2"), "and it stays known, without another question", asked + p.Known("gta2-online"));
    p.OnList("1.0.0", "0.4.95", 25 * 3600);
    p.Later();
    l = p.Go(), asked = p.Asked();
    Check(p.Is("2.0.0") && Rx(asked, "^latest twofly") && Has(l, "GitHub counts"), "compared more than a day ago: TwoFly looks at GitHub itself, and updates from there", asked + l);
    Pc q("b");
    q.OnList("1.0.0", "0.4.95", 25 * 3600);
    q.OnGitHub("1.0.0", "0.4.95");
    q.Go(), q.Asked(), q.Later();
    q.Go(), asked = q.Asked();
    Check(asked == "304 /u/list.json\n", "when they are the same that look counts for a day too", asked);
}
CASE("updates: the address moves") {
    Pc p("a");
    p.OnList("1.0.0", "0.4.95");
    p.s.Set("/u/new/list.json", p.key.Sign(List(9, {RepoJson("gta2-online", "0.4.97", {{"a.zip", "zip"}})})));
    p.s.Set("/u/list.json", p.key.Sign(List(8, {RepoJson("gta2-online", "0.4.96", {{"a.zip", "zip"}})}, ",\"base\":\"" + p.s.Url() + "/u/new/\"")));
    p.env["TWOFLY_NOUPDATE"] = "1";
    p.Go(), p.Later(), p.Go();
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.97\t"), "the next question goes to the address in the list", p.Known("gta2-online"));
    p.s.Take("/u/new/list.json");
    p.s.Set("/u/list.json", p.key.Sign(List(10, {RepoJson("gta2-online", "0.4.98", {{"a.zip", "zip"}})}, ",\"base\":\"" + p.s.Url() + "/u/new/\"")));
    p.Later(), p.Go();
    Check(Rx(p.Known("gta2-online"), "^0\\.4\\.98\t") || Rx(p.Known("gta2-online"), "^0\\.4\\.97\t"), "nobody there: the first address is still tried", p.Known("gta2-online"));
}
CASE("updates: how many questions one start asks") {
    const std::vector<std::pair<S, S>> all = {{"call-of-duty-4-online", "CoD4\\CoD4 MW.exe"}, {"cod2-online", "CoD2\\CoD2Online.exe"}, {"death-rally-online", "DR\\DeathRally.exe"}, {"generals-zero-hour-online", "G\\generals.exe"},
        {"gta2-online", "GTA2\\GTA2.exe"}, {"fifa98-online", "F\\FIFA98.exe"}, {"swat-4-online", "S\\SWAT 4.exe"}, {"flatout-2-online", "FO\\FlatOut 2 Online.exe"}, {"unreal-tournament-2004-online", "U\\Unreal Tournament 2004.exe"},
        {"call-of-duty-mw2-online", "M\\Call of Duty Modern Warfare 2.exe"}, {"left-4-dead-2-online", "L\\Left 4 Dead 2.exe"}, {"rainbow-six-vegas-2-online", "R\\Rainbow Six Vegas 2.exe"}, {"half-life-online", "H\\Half-Life.exe"}};
    int n[2];
    for (const bool list : {false, true}) {
        Pc p(list ? "list" : "github");
        std::vector<S> repos = {RepoJson("twofly", "1.0.0", p.Own("1.0.0"))};
        for (const auto& g : all) {
            Put(p.games + "\\" + g.second, StubExe());
            p.s.Set("/feed/" + g.first, Feed("v0.0.1")), p.s.Set("/latest/" + g.first, "v0.0.1");
            repos.push_back(RepoJson(g.first, "0.0.1", {{"a.zip", "zip"}}));
        }
        if (list) p.Offer("twofly", "1.0.0", p.Own("1.0.0")), p.s.Set("/u/list.json", p.key.Sign(List(1, repos)));
        else p.env["TWOFLY_TEST_UPDATES"] = "", Put(p.dir + "\\github", p.Own("1.0.0"));
        p.Go();
        const S first = p.Asked();
        n[list] = (int)Lines(first).size();
        if (list) Check(Count(first, "list\\.json") == 1 && n[1] == 2, "13 games and TwoFly: the list, and once the manifest of TwoFly", first);
        else Check(n[0] >= 26, "without the list: two or more for each game", first);
    }
    Say("requests of a first start with 13 games: " + std::to_string(n[0]) + " (and TwoFly's own manifest) before, " + std::to_string(n[1]) + " now");
}
CASE("updates: files and answers by their address at GitHub") {
    Pc p("a");
    const Files f = {{"gta2-online-0.4.95.zip", "a zip"}, {"checksums.txt", "sums"}};
    p.Offer("gta2-online", "0.4.95", f);
    p.s.Set("/u/list.json", p.key.Sign(List(3, {RepoJson("gta2-online", "0.4.95", f, 60, "0.4.94")})));
    for (const auto& kv : p.env) SetEnvironmentVariableW(util::W(kv.first).c_str(), util::W(kv.second).c_str());
    const S at = "https://github.com/patatties/gta2-online/releases/", api = "https://api.github.com/repos/patatties/gta2-online/releases";
    S b;
    Check(updates::File(at + "latest/download/gta2-online-0.4.95.zip", &b, 1000) && b == "a zip", "a file of the latest release");
    Check(updates::File(at + "download/v0.4.95/checksums.txt", &b, 1000) && b == "sums", "a file by its tag");
    p.s.Forget();
    Check(updates::File(at + "latest/download/checksums.txt", &b, 1000) && b == "sums" && p.s.Requests().empty(), "a small file is kept");
    for (const S& no : {at + "download/v0.4.94/gta2-online-0.4.94.zip", at + "latest/download/other.zip", at + "latest/download/../x", S("https://github.com/athei/mach9/releases/latest/download/checksums.txt"),
                       S("https://github.com/patatties/other/releases/latest/download/checksums.txt"), S("https://evil.example/patatties/gta2-online/releases/latest/download/checksums.txt")})
        Check(!updates::File(no, &b, 1000), "not from the list: " + no);
    Check(!updates::File(at + "latest/download/gta2-online-0.4.95.zip", &b, 3), "never more than was asked for");
    Check(updates::Api(api + "/latest", &b) && Has(b, "\"tag_name\":\"v0.4.95\"") && Has(b, "sha256:" + Sha("a zip")) && b[0] == '{', "the API's latest release", b);
    Check(updates::Api(api + "?per_page=20", &b) && b[0] == '[' && !Has(b, "0.4.94"), "the API's list: only what has files", b);
    Check(updates::Pinned(at + "latest/download/a.zip") == at + "download/v0.4.95/a.zip" && updates::Pinned("https://x/y") == "https://x/y", "GitHub is asked for the same version");
    updates::List l;
    S why;
    const S good = p.key.Sign(List(3, {RepoJson("gta2-online", "0.4.95", f)}));
    int taken = 0;
    for (size_t i = 0; i < good.size(); i += 3) {
        S x = good;
        x[i] ^= 1;
        taken += updates::Open(x, p.key.open, &l, &why) || updates::Open(good.substr(0, i), p.key.open, &l, &why);
    }
    Check(updates::Open(good, p.key.open, &l, &why) && l.serial == 3 && !taken, "no list with one other bit, or cut off anywhere, is taken", std::to_string(taken));
}
