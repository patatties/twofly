// What TwoFly reads from GitHub's release feeds (src/releases.cpp, src/atom.cpp), Check on a card, and the card and the UPDATE of
// Call of Duty 2 (src/gameupdate.cpp). The GitHub here is the server in harness.cpp.
#include "harness.h"

using namespace t;

namespace {

S Xml(const S& s) { return Swap(Swap(Swap(Swap(s, "&", "&amp;"), "<", "&lt;"), ">", "&gt;"), "\"", "&quot;"); }
S Atom(const std::vector<S>& tags) {
    S e;
    for (const auto& t : tags)
        e += "  <entry>\n    <id>tag:github.com,2008:Repository/1/" + t + "</id>\n    <updated>2026-12-13T01:49:12Z</updated>\n    <content type=\"html\">" +
             Xml("<p>What's new in " + t + "<br>\nNew: <code>--update-only</code> &amp; 2 * 3 stays.</p>\n<ul>\n<li>One</li>\n<li>Two <a class=\"commit-link\" href=\"https://github.com/x/commit/abc\">abc1234</a></li>\n</ul>") +
             "</content>\n  </entry>\n";
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<feed xmlns=\"http://www.w3.org/2005/Atom\">\n" + e + "</feed>\n";
}
S Api(const std::vector<S>& tags, const S& pre = "") {
    S e;
    for (const auto& t : tags)
        e += S(e.empty() ? "" : ",") + "{\"tag_name\":\"" + t + "\",\"prerelease\":" + (t == pre ? "true" : "false") + ",\"draft\":false,\"published_at\":\"2026-12-01T10:00:00Z\",\"body\":\"API notes of " + t + "\"}";
    return "[" + e + "]";
}
std::vector<S> Range(int from, int to) {
    std::vector<S> out;
    for (int i = from; i >= to; --i) out.push_back("v0.4." + std::to_string(i));
    return out;
}
void Release(Server& s, const S& repo, const std::vector<S>& feed, const S& latest, const S& api) {
    s.Set("/feed/" + repo, Atom(feed));
    s.Set("/latest/" + repo, latest);
    s.Set("/api/" + repo, api);
}
struct Pc : Lab {
    Server& s = *new Server;
    explicit Pc(const S& name) : Lab(name) { env["TWOFLY_TEST_API"] = s.Url(), env["TWOFLY_NOWATCH"] = "1", env["TWOFLY_TEST_MOVE"] = "none"; }
    S File(const S& repo) { return data + "\\cache\\releases\\" + repo + ".txt"; }
    S Cache(const S& repo) { return Read(File(repo)); }
    void Age(const S& repo, const S& time = "1000") {  // an old answer, so that TwoFly asks again
        const S c = Cache(repo);
        const size_t line = c.find('\n') + 1, tab = c.find('\t', line);
        Put(File(repo), c.substr(0, line) + time + c.substr(tab));
    }
    void Settings(const S& until) {  // SETTINGS looks for a newer TwoFly
        App& a = Start({{"TWOFLY_TAB", "settings"}});
        Until([&] { return Rx(Cache("twofly"), until); });
        a.Idle();
        a.Close();
    }
    bool Complete(const S& repo) {
        const auto l = Lines(Cache(repo));
        return l.size() > 1 && Rx(l[1], "^[^\t]*\t[^\t]*\t[^\t]*\t1(\t|$)");
    }
};

}  // namespace

CASE("releases: a short feed, and the limit of the API") {
    Pc p("a");
    Release(p.s, "twofly", {"v0.5.0", "v0.4.9", "v0.4.8"}, "v0.4.9", Api({"v0.5.0", "v0.4.9", "v0.4.8"}, "v0.5.0"));  // 0.5.0 is newer than latest, so a pre-release
    p.Settings("^0\\.5\\.0\t");
    const S c = p.Cache("twofly");
    Check(c.compare(0, 18, "twofly-releases 3\n") == 0, "short feed: cache written in format 3", c);
    Check(p.Complete("twofly"), "short feed: complete without the API", c);
    Check(Rx(c, "^0\\.5\\.0\t[^\t]*\t1\t"), "short feed: 0.5.0 is a pre-release", c);
    Check(Rx(c, "^0\\.4\\.9\t[^\t]*\t0\t"), "short feed: 0.4.9 is not", c);
    Check(Has(Swap(c, "\\", ""), "--update-only"), "short feed: notes kept", c);
    Check(!p.s.Requests("^feed twofly").empty() && p.s.Requests("^api ").empty(), "short feed: the API was not asked");
    p.s.GitHub("limit");
    p.Age("twofly");
    Release(p.s, "twofly", {"v0.5.1", "v0.5.0", "v0.4.9", "v0.4.8"}, "v0.5.1", Api({"v0.5.0"}));
    p.Settings("^0\\.5\\.1\t");
    Check(Rx(p.Cache("twofly"), "^0\\.5\\.1\t"), "API limit: the feed still brings 0.5.1", p.Cache("twofly"));
}
CASE("releases: a full feed, and Check on a card") {
    Pc p("a");
    Release(p.s, "gta2-online", Range(20, 11), "v0.4.20", Api(Range(20, 1)));
    Put(p.games, {{"GTA2\\GTA2.exe", StubExe()}});
    p.Cards();
    const S c = p.Cache("gta2-online");
    Check(Count(c, "^0\\.4\\.\\d+\t") == 20, "full feed: 20 releases after the one API read", c);
    Check(p.Complete("gta2-online"), "full feed: complete", c);
    Check(p.s.Requests("^api gta2-online").size() == 1, "full feed: the API asked once");
    p.Age("gta2-online", std::to_string((long long)time(nullptr) - 60));
    p.s.Forget();
    p.Cards();
    Check(p.s.Requests("gta2-online").empty(), "an answer of a minute ago counts: nothing is asked at the start");
    App& a = p.Start({{"TWOFLY_TEST_CHECKONE", "gta2"}});
    Check(a.Saw("check .*GTA2"), "Check on a card: the result is logged", a.Log());
    a.Idle();
    a.Close();
    Check(!p.s.Requests("^feed gta2-online").empty(), "Check on a card: the feed is asked");
    Check(p.s.Requests("^api ").empty(), "Check on a card: the API is not");
    p.s.GitHub("weblimit");
    p.Age("gta2-online");
    p.s.Forget();
    p.Cards();
    Check(!p.s.Requests("^feed gta2-online 429").empty(), "feed limit: the feed was asked and said 429");
    Check(Rx(p.Cache("gta2-online"), "^0\\.4\\.20\t"), "feed limit: the last known list stays");
    p.s.Forget();
    App& b = p.Start({{"TWOFLY_TEST_CHECKONE", "gta2"}});  // the start asks, and then Check on the card does not
    b.Saw("check .*GTA2");
    b.Idle();
    b.Close();
    Check(p.s.Requests("^feed").size() <= 1, "feed limit: after that nothing is asked for a while");
}
CASE("cod2: the card and UPDATE") {
    Pc p("a");
    Release(p.s, "cod2-online", {"v0.2.6"}, "v0.2.6", Api({"v0.2.6"}));
    const S game = p.games + "\\CoD2 Online", version = p.saves + "\\CoD2-Online\\mod-version.txt";
    Put(game, {{"CoD2Online.exe", StubExe()}, {"CoD2Online.bin", "fake game data"}, {"CoD2Online.bin.001", "fake game data 2"}});  // the stand-in has FileVersion 0.3.2, as the real launcher
    Put(version, "0.2.5");
    auto card = [&] { return Group(p.Here("scan"), "^(card\tCall of Duty 2 Online.*)$"); };
    S c = card();
    Check(Has(c, "local=0.2.5"), "card: local version is the mod version 0.2.5", c);
    Check(!c.empty() && !Has(c, "local=0.3.2"), "card: launcher FileVersion 0.3.2 is not used as the version", c);
    Check(Has(c, "newest=0.2.6"), "card: newest release is 0.2.6", c);
    Check(Has(c, "block=\t"), "card: no update blocker", c);
    Drop(version);
    c = card();
    Check(Has(c, "local=\t") && Has(c, "block=\t"), "fresh install: version unknown, no blocker", c);
    Drop(game + "\\CoD2Online.bin");
    c = card();
    Check(Has(c, "block=the .bin next to the exe is missing"), "missing .bin: blocked with the SWAT 4 message", c);
    Put(game + "\\CoD2Online.bin", "fake game data");
    auto update = [&](const S& code) {
        Put(game + "\\stub-exit.txt", code);
        Put(version, "0.2.5");
        Drop(game + "\\stub-args.txt");
        return p.Here("update");
    };
    S u = update("0");
    const S args = Ini(game + "\\stub-args.txt");
    Check(Rx(u, "^ok"), "update exit 0: ok", u);
    Check(Has(u, "exit 0"), "update exit 0: message says exit 0", u);
    Check(Has(args, "--update-only --no-ui"), "update: runs with --update-only --no-ui", args);
    Check(Has(args, "cwd=" + game), "update: runs in the game folder", args);
    Check(Read(version) == "0.2.6", "update: mod-version.txt now 0.2.6");
    c = card();
    Check(Has(c, "local=0.2.6"), "after update: card shows 0.2.6", c);
    u = update("1");
    Check(Rx(u, "^FAILED.*exit 1"), "update exit 1: failed", u);
    u = update("2");
    Check(Rx(u, "^FAILED.*updates are turned off.*exit 2"), "update exit 2: updates off", u);
    Drop(game + "\\stub-exit.txt");
    Put(version, "0.2.5");
    p.Cards();
    Check(Has(p.Log(), "CoD2Online.exe: local '0.2.5', newest '0.2.6'") && !Has(p.Log(), "not a one-file exe"), "in the window: local 0.2.5, newest 0.2.6, no one-file blocker", p.Log());
}
