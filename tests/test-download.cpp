// The private downloads (src/download.cpp) against the server in harness.cpp, with chunks of 64 KB.
#include "harness.h"

#include <psapi.h>

#include <algorithm>

#include "../src/net.h"
#include "../src/util.h"

using namespace t;

namespace {

const S kRally = Bytes(4 * kChunk + 12345, 1), kGta = Bytes(24 * kChunk, 2), kBin = Bytes(2 * kChunk + 777, 4), kBin1 = Bytes(5000, 5);
const S kGtaNew = [] {  // version 2: chunks 6 to 8 and 20 to 22 are different
    S s = kGta;
    const S fresh = Bytes(6 * kChunk, 3);
    s.replace(5 * kChunk, 3 * kChunk, fresh, 0, 3 * kChunk);
    s.replace(19 * kChunk, 3 * kChunk, fresh, 3 * kChunk, 3 * kChunk);
    return s;
}();
const Files& Cod() {
    static const Files f = {{"CoD2 Online\\CoD2Online.exe", StubExe()}, {"CoD2 Online\\CoD2Online.bin", kBin}, {"CoD2 Online\\CoD2Online.bin.001", kBin1}};
    return f;
}

struct Dl : Lab {
    Server& s = *new Server;
    Offer rally = MakeOffer(s, "death-rally", "Death Rally", "0.6.2", {{"DeathRally.exe", kRally}});
    Offer gta = MakeOffer(s, "gta2", "GTA2", "0.4.1", {{"GTA2.exe", kGta}});
    Offer cod = MakeOffer(s, "call-of-duty-2", "Call of Duty 2", "0.2.5", Cod());
    explicit Dl(const S& name, bool link = true) : Lab(name) {
        if (link) SetLink(s.Link());
        All();
    }
    ~Dl() {  // everything that TwoFly wrote, but for the ini that holds the link
        for (auto& a : apps) a.Kill();
        S found;
        for (const auto& l : Tree(dir)) {
            const S name = l.substr(0, l.find('|'));
            if (Has(l, "|dir") || Has(l, "|link") || Has(l, "|big") || Has(name, "twofly.ini") || Has(name, "other.log")) continue;
            S b = Read(dir + "\\" + name), narrow = b;
            narrow.erase(std::remove(narrow.begin(), narrow.end(), '\0'), narrow.end());
            for (const S& t : {s.code, "127.0.0.1:" + std::to_string(s.port)})
                if (Has(b, t) || Has(narrow, t)) found += name + "\n";
        }
        Check(found.empty(), "the link and its code are in no log or other file", found);
    }
    void All() { Publish(s, {rally, gta, cod}); }
    void SetLink(const S& link) {
        PutWide(data + "\\twofly.ini", "[downloads]\r\nlink=" + link + "\r\n");
    }
    S IniText() { return t::Ini(data + "\\twofly.ini"); }
    Offer NewGta() { return MakeOffer(s, "gta2", "GTA2", "0.4.2", {{"GTA2.exe", kGtaNew}}); }
    std::vector<S> Gone() {  // chunks that only the old GTA2 has
        std::vector<S> out;
        const auto fresh = NewGta().chunks[0];
        for (const auto& c : gta.chunks[0])
            if (std::find(fresh.begin(), fresh.end(), c) == fresh.end()) out.push_back(c);
        return out;
    }
    App& Get(const S& id, const Env& more = {}) {
        Env e = more;
        e["TWOFLY_TEST_DOWNLOAD"] = "get:" + id;
        return Start(e);
    }
    App& Halfway(const S& id, int chunks, const Env& more = {}) {  // so many chunks are there, and no more come until s.Hold(-1)
        s.Hold(chunks);
        App& a = Get(id, more);
        WaitChunks(chunks);
        return a;
    }
    S Job(const S& id) {  // a kill may leave a .job.new next to it, the next save writes over that
        for (const auto& l : Tree(data + "\\downloads"))
            if (l.compare(0, id.size() + 1, id + "-") == 0 && Has(l, ".job|")) return data + "\\downloads\\" + l.substr(0, l.find('|'));
        return {};
    }
    bool Right(const S& bytes = kGta) { return Read(user + "\\GTA2\\GTA2.exe") == bytes; }
};
int Fetched(Server& s) { return (int)s.Requests("^200 /c/").size(); }
int Asked(Server& s) { return (int)s.Requests("^[0-9]+ /c/").size(); }
const char kGtaReady[] = "GTA2 Online is ready to play";

}  // namespace

CASE("download: no link") {
    Dl p("a", false);
    App& a = p.Start();
    a.Idle();
    a.Close();
    Check(p.s.Requests().empty(), "nothing is asked");
    Check(!Rx(p.Log(), "download: (the list|a link)"), "nothing in the log about a list", p.Log());
    Check(!Has(p.IniText(), "downloads"), "nothing is saved");
}
CASE("download: the link dialog") {
    Dl p("a", false);
    const S code = p.s.code;
    for (const auto& c : Env{{"hello", "That is not a download link"}, {"http://example.com/#" + code, "That is not a download link"}, {p.s.Url() + "/#wrong-code-123", "This link does not work"}, {Nobody() + "/#" + code, "No connection"}}) {
        App& a = p.Start({{"TWOFLY_TEST_LINKDIALOG", c.first}});
        Check(a.Saw("link dialog: " + c.second), "'" + c.second + "' for " + Swap(c.first, code, "<code>"), a.Log());
        a.Kill();
    }
    Check(!Has(p.IniText(), "link="), "a link that does not work is not saved");
    App& a = p.Start({{"TWOFLY_TEST_LINKDIALOG", "Here it is: " + p.s.Link()}});
    Check(a.Saw("link dialog: added"), "the right link (with words around it) is added", a.Log());
    a.Close();
    Check(Has(p.IniText(), "link=" + p.s.Link()), "and saved in twofly.ini");
    const S cards = p.Cards();
    Check(Count(cards, "^offer\\|") == 3, "the next start offers the 3 games", cards);
    App& b = p.Start({{"TWOFLY_TEST_DOWNLOAD", "removelink"}});
    Check(b.Saw("the link was removed"), "removed from SETTINGS", b.Log());
    b.Close();
    Check(!Has(p.IniText(), "link="), "and gone from twofly.ini", p.IniText());
}
CASE("download: clean, then its update, then PLAY") {
    Dl p("a");  // no Games folder: only TwoFly and the link
    App& a = p.Get("call-of-duty-2");
    Check(a.Saw("Call of Duty 2 Online is ready to play"), "ready to play", a.Log());
    a.Idle();
    a.Close();
    Check(SameFiles(p.user, Cod()), "the three files are right, in their sub folder");
    Check(p.Leftovers().empty(), "no temporary files and no job left");
    int files = 0;
    for (const auto& d : {p.saves, p.local})
        for (const auto& l : Tree(d)) files += !Has(l, "|dir");
    Check(!There(p.games) && files == 1, "no Games folder was made, and My Games has only what the update wrote");
    const S log = a.Log();
    size_t at = 0;
    bool order = true;
    const auto lines = Lines(log);
    for (const S re : {"all files checked", "call-of-duty-2 0\\.2\\.5: in place", "updating: .*CoD2Online.exe", "--update-only --no-ui \\(hidden\\)", "--update-only exit 0", "is ready to play, update: "}) {
        while (at < lines.size() && !Rx(lines[at], re)) ++at;
        order = order && at++ < lines.size();
    }
    Check(order, "order: checked, in place, UPDATE, ready", log);
    Check(Has(Ini(p.user + "\\CoD2 Online\\stub-args.txt"), "--update-only --no-ui"), "only its update switch was used");
    Check(Read(p.saves + "\\CoD2-Online\\mod-version.txt") == "0.2.6", "the update did its work");
}
CASE("download: where the games go") {
    Dl p("a");
    Check(!There(p.user), "the folder for downloads is not there before");
    Publish(p.s, {p.rally, p.gta, MakeOffer(p.s, "other-game", " Some: \"Game\"?  Two. ", "1.0", {{"Start.exe", Bytes(3000, 8)}})});
    App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:other-game;get:gta2"}, {"TWOFLY_TAB", "games"}});
    Check(a.Saw(kGtaReady), "two games downloaded", a.Log());
    Check(There(p.user + "\\Some Game Two\\Start.exe") && There(p.user + "\\GTA2\\GTA2.exe"), "each in a folder with its title, without the characters that Windows forbids");
    a.Idle();
    a.from = p.Log().size();
    Drop(p.user + "\\Some Game Two");
    Check(a.Saw("removed: .*Start\\.exe"), "the folder is watched: a game that goes, goes from GAMES", a.Log());
    a.Close();
    const S cards = p.Cards();
    Check(Count(cards, "^game\\|GTA2 Online\\|") == 1 && Count(cards, "^offer\\|gta2\\|") == 0, "the next start has it on GAMES and does not offer it", cards);
    Drop(p.data + "\\twofly.ini");
    for (const S& where : {p.top, p.user, p.tree + "\\user"}) {  // TwoFly.exe somewhere else, in that folder, and next to it
        const S out = p.Tool("scan", {{"TWOFLY_GAMES_DIR", where}});
        Check(Count(out, "^card\tGTA2 Online") == 1 && Rx(out, "^  play"), "one card, also without a link, with TwoFly in " + where.substr(where.rfind('\\') + 1), out);
    }
}
CASE("download: on a Mac") {
    Dl p("a");
    Publish(p.s, {p.rally, p.gta, p.cod, MakeOffer(p.s, "call-of-duty-4", "Call of Duty 4", "0.5.2", {{"CoD4 MW Online\\CoD4 MW 1.7.exe", Bytes(3000, 10)}, {"CoD4 MW Online\\CoD4 MW 1.7.dat", Bytes(5000, 11)}})});
    const S cards = p.Cards({{"TWOFLY_MAC", "1"}, {"TWOFLY_MAC_OS", "12.6"}});
    Check(Count(cards, "^offer\\|") == 2 && Count(cards, "^offer\\|call-of-duty-[24]") == 2, "on a Mac only the games with a Mac app are offered, whatever the macOS version", cards);
    App& a = p.Get("call-of-duty-2", {{"TWOFLY_MAC", "1"}});
    Check(a.Saw("Call of Duty 2 Online is ready to play"), "on a Mac: finishes", a.Log());
    a.Close();
    Check(Read(p.games + "\\CoD2 Online\\CoD2Online.exe") == StubExe() && !There(p.user), "on a Mac it goes to the Games folder, as before");
}
CASE("download: left out on purpose") {
    {
        Dl p("a");
        const S pkr = Bytes(3000, 8);
        Publish(p.s, {p.rally, p.gta, p.cod, MakeOffer(p.s, "velvet-table", "Velvet Table", "0.6.0", {{"Velvet Table.exe", Bytes(3000, 9)}}), MakeOffer(p.s, "pkr", "PKR", "1.2.0", {{"PKR.exe", pkr}}), MakeOffer(p.s, "poker", "Poker", "1.0", {{"PKR.exe", pkr}})});
        p.Halfway("gta2", 5).Kill();
        const S job = p.Job("gta2");
        Put(Swap(job, "gta2-", "pkr-"), Swap(Read(job), "gta2", "pkr"));  // as if PKR was under way
        Drop(job);
        p.s.Hold(-1);
        p.s.Forget();
        const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:pkr;get:velvet-table"}});
        Check(Count(cards, "^offer\\|") == 3 && !Rx(cards, "pkr|poker|velvet"), "PKR and Velvet Table on the list are not offered", cards);
        Check(Has(p.Log(), "pkr: the unfinished download is dropped") && p.Job("pkr").empty() && !Asked(p.s), "an unfinished download of it is dropped", p.Log());
        Check(There(p.user + "\\GTA2\\GTA2.exe.twofly.tmp"), "nothing on the disk is deleted");
    }
    Dl p("b");
    p.Halfway("call-of-duty-2", 1, {{"TWOFLY_MAC", "1"}}).Kill();
    p.s.Hold(-1);
    const S job = p.Job("call-of-duty-2");
    Put(Swap(job, "call-of-duty-2-", "gta2-"), Swap(Swap(Read(job), "call-of-duty-2", "gta2"), "CoD2", "GTA2"));
    Drop(job);
    const S cards = p.Cards({{"TWOFLY_MAC", "1"}});
    Check(Has(p.Log(), "gta2: the unfinished download waits, there is no Mac app of it") && !Has(cards, "gta2") && !p.Job("gta2").empty(), "on a Mac an unfinished download of another game waits, unseen", cards + p.Log());
}
CASE("download: the card while it updates") {
    Dl p("a");
    const S hold = p.dir + "\\hold";
    Put(hold, "x");
    App& a = p.Get("call-of-duty-2", {{"TWOFLY_TEST_STUBHOLD", hold}});
    S cards = a.ShotWhen("^game\\|Call of Duty 2 Online\\|Updating");
    Check(Count(cards, "^game\\|Call of Duty 2 Online\\|Updating\\.\\.\\..*\\|wait$") == 1, "says Updating, PLAY is not ready yet", cards);
    a.Saw("--update-only --no-ui");
    a.Close();
    Drop(hold);
    cards = p.Cards();
    Check(Rx(p.Log(), "unfinished: call-of-duty-2 0\\.2\\.5, .*in place") && Has(p.Log(), "is ready to play"), "TwoFly closed in the middle: the next start does the update", p.Log());
    Check(Count(cards, "^game\\|Call of Duty 2 Online\\|.*\\|play") == 1, "and then PLAY", cards);
}
CASE("download: the update does not work") {
    Dl p("a");
    App& a = p.Get("call-of-duty-2", {{"TWOFLY_TEST_STUBEXIT", "1"}});
    a.Saw("is ready to play");
    a.Idle();
    const S cards = a.Shot();
    a.Close();
    Check(Count(cards, "^game\\|Call of Duty 2 Online\\|Not updated yet: press UPDATE\\|play\\+update$") == 1, "PLAY and UPDATE, no error in the way", cards);
    Check(Has(a.Log(), "is ready to play, update failed: "), "the log says why", a.Log());
}
CASE("download: a wrong code") {
    Dl p("a");
    p.SetLink(p.s.Url() + "/#another-code-99");
    const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:death-rally"}});
    Check(Count(cards, "^offer\\|") == 0 && Has(p.Log(), "the link does not work"), "nothing is offered, the log says that the link does not work", cards + p.Log());
    Check(!p.s.Requests("^404 /list.json").empty() && !Asked(p.s), "the server said 404, no chunk was asked");
}
CASE("download: killed halfway, then again") {
    Dl p("a");
    p.Halfway("gta2", 9).Kill();
    const int have = p.Chunks();
    Check(!There(p.user + "\\GTA2\\GTA2.exe") && There(p.user + "\\GTA2\\GTA2.exe.twofly.tmp"), "half a game has no exe");
    const S cards = p.Cards({{"TWOFLY_TEST_LINK", Nobody() + "/#" + p.s.code}});
    Check(!Rx(cards, "^game\\|") && Rx(cards, "^offer\\|gta2\\|"), "and is not a game on GAMES", cards);
    p.s.Hold(-1);
    p.s.Forget();
    App& a = p.Start();
    Check(a.Saw(kGtaReady), "the next start goes on by itself and finishes", a.Log());
    a.Idle();
    a.Close();
    Check(have >= 9 && Fetched(p.s) == 24 - have, "only what was not checked yet is fetched again (" + std::to_string(have) + " + " + std::to_string(Fetched(p.s)) + ")");
    Check(p.Right(), "SHA-256 right");
    Check(p.Leftovers().empty(), "nothing left behind");
}
CASE("download: a chunk arrives damaged") {
    {
        Dl p("a");
        p.s.Bad(p.gta.chunks[0][3], 2);
        App& a = p.Get("gta2");
        Check(a.Saw(kGtaReady), "finishes", a.Log());
        a.Close();
        Check(p.s.Requests("^200 /c/" + p.gta.chunks[0][3] + " damaged").size() == 2 && Fetched(p.s) == 26, "the bad chunk came 3 times, the others once");
        Check(p.Right(), "SHA-256 right");
    }
    Dl p("b");
    p.s.Bad(p.rally.chunks[0][1], 99);
    App& a = p.Get("death-rally");
    Check(a.Saw("stopped: The files on the server are damaged"), "always damaged: it stops with a clear message", a.Log());
    Check(!There(p.user + "\\Death Rally\\DeathRally.exe"), "and there is no exe");
    a.Close();
}
CASE("download: the file on disk changes") {
    Dl p("a");
    p.Halfway("gta2", 9).Kill();
    const S temp = p.user + "\\GTA2\\GTA2.exe.twofly.tmp";
    Put(temp, Read(temp).replace(100, 3, "\1\2\3"));
    p.s.Hold(-1);
    p.s.Forget();
    App& a = p.Start();
    Check(a.Saw(kGtaReady), "finishes", a.Log());
    a.Close();
    Check(Has(a.Log(), "chunk 1 of file 1 is not right on disk") && p.s.Requests("^200 /c/" + p.gta.chunks[0][0]).size() == 1, "the changed chunk was found and fetched again", a.Log());
    Check(p.Right(), "SHA-256 right");
}
CASE("download: the server is away for a while") {
    {
        Dl p("a");
        App& a = p.Halfway("gta2", 5);
        p.s.Down(true);
        const S cards = a.ShotWhen("^offer\\|gta2\\|.*No connection");
        Check(Rx(cards, "^offer\\|gta2\\|.*No connection: goes on by itself"), "the card says so", cards);
        a.Close();
        App& b = p.Start();
        b.Saw("gta2: no connection, trying again by itself");
        p.s.Hold(-1);
        p.s.Down(false);
        Check(b.Saw("gta2: the connection is back"), "it goes on by itself when the server is back", b.Log());
        Check(b.Saw(kGtaReady), "and finishes", b.Log());
        b.Close();
        Check(p.Right(), "SHA-256 right");
    }
    Dl p("b");
    App& a = p.Halfway("gta2", 5);
    p.s.Busy(true);
    p.s.Hold(-1);
    Check(a.Saw("the server is busy"), "a server that says 503 is tried again", a.Log());
    p.s.Busy(false);
    Check(a.Saw(kGtaReady) && p.Right(), "and it finishes", a.Log());
    a.Close();
}
CASE("download: the list changes halfway") {
    {
        Dl p("a");
        App& a = p.Halfway("gta2", 9);
        Publish(p.s, {p.rally, p.NewGta(), p.cod});  // the old chunks are still there
        p.s.Hold(-1);
        Check(a.Saw(kGtaReady), "old chunks still there: finishes", a.Log());
        a.Close();
        Check(p.Right(), "with the version it began with");
    }
    {
        Dl p("b");
        p.Halfway("gta2", 7).Kill();
        Publish(p.s, {p.rally, p.NewGta(), p.cod});
        for (const auto& c : p.Gone()) p.s.Take("/c/" + c);
        p.s.Hold(-1);
        p.s.Forget();
        App& a = p.Start();
        Check(a.Saw("the list has another version now \\(0\\.4\\.1 -> 0\\.4\\.2\\)"), "old chunks gone: goes on with the new version", a.Log());
        Check(a.Saw(kGtaReady), "finishes", a.Log());
        a.Close();
        const int kept = atoi(Group(a.Log(), "(\\d+) chunk\\(s\\) are the same").c_str());
        Check(kept >= 4 && Fetched(p.s) == 24 - kept, "equal chunks are used again", a.Log());
        Check(p.Right(kGtaNew), "SHA-256 of the new version, nothing mixed");
    }
    Dl p("c");
    App& a = p.Halfway("gta2", 2);
    Publish(p.s, {p.rally, p.NewGta(), p.cod});
    for (const auto& c : p.Gone()) p.s.Take("/c/" + c);  // taken away while TwoFly runs: a 404 in the middle
    p.s.Hold(-1);
    Check(a.Saw("the list has another version now"), "a 404 in the middle: asks for the list again and goes on with the new version", a.Log());
    Check(a.Saw(kGtaReady), "finishes (404)", a.Log());
    a.Close();
    Check(p.Right(kGtaNew), "SHA-256 of the new version, nothing mixed (404)");
}
CASE("download: bad entries in the list") {
    Dl p("a");
    const S f = Bytes(2000, 9), h = Sha(f);
    std::vector<S> evil;
    auto add = [&](const S& id, const std::vector<S>& files, int size = 2000) { evil.push_back(GameJson(id, "S", "1.0", size, files)); };
    for (const S path : {"../evil.exe", "..\\evil.exe", "a/../../evil.exe", "C:/evil.exe", "C:evil.exe", "/evil.exe", "//pc/share/evil.exe", "\\evil.exe", "CON.exe", "sub/nul.exe", "com1.exe",
                         "evil.exe:stream.exe", "evil.exe.", "evil.exe ", "./evil.exe", "a//evil.exe", "ev\til.exe", "a/b/c/evil.exe", "TwoFly.exe", "evil.old.exe", "evil?.exe", ""})
        add("evil-" + std::to_string(evil.size() + 1), {FileJson(path, "2000", h, {h})});
    add("bad-size", {FileJson("size.exe", "2000", h, {h})}, 1);
    add("bad-neg", {FileJson("neg.exe", "-5", h, {h})});
    add("bad-huge", {FileJson("huge.exe", "9e18", h, {h})});
    add("bad-hash", {FileJson("hash.exe", "2000", "zz", {h})});
    add("bad-chunk", {FileJson("chunk.exe", "2000", h, {"../../list.json"})});
    add("bad-count", {FileJson("more.exe", "2000", h, {h, h})});
    add("no-exe", {FileJson("data.bin", "2000", h, {h})});
    add("twice", {FileJson("twice.exe", "2000", h, {h}), FileJson("TWICE.exe", "2000", h, {h})}, 4000);
    add("../id", {FileJson("id.exe", "2000", h, {h})});
    const int bad = (int)evil.size();
    evil.push_back(p.rally.json);
    p.s.Set("/list.json", ListJson(evil));
    const auto before = Tree(p.tree);
    const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:evil-1"}});
    Check(Count(cards, "^offer\\|") == 1 && Rx(cards, "^offer\\|death-rally\\|"), std::to_string(bad) + " bad entries left out, the good one is offered", cards);
    Check(Count(p.Log(), "left out ") == bad, "each one is in the log", p.Log());
    Check(Tree(p.tree) == before && !Asked(p.s), "nothing was written");
    const S words = "the list cannot be used";
    p.s.Set("/list.json", "{\"format\":1,\"chunk\":");
    Check(Count(p.Cards(), "^offer\\|") == 0 && Count(p.Log(), words) == 1, "a list that is no JSON is refused", p.Log());
    p.s.Set("/list.json", S(100000, '['));
    p.Cards();
    Check(Count(p.Log(), words) == 2, "and one that is nested without end", p.Log());
    p.s.Set("/list.json", S(9 << 20, '\0'));
    p.Cards();
    Check(Count(p.Log(), words) == 3, "and one of 9 MB", p.Log());
}
CASE("download: the disk") {
    {
        Dl p("a");
        const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:gta2"}, {"TWOFLY_TEST_FREE", std::to_string(50 << 20)}}, "Not enough");
        Check(Rx(cards, "^offer\\|gta2\\|.*Not enough free space: 10[12] MB needed, 50 MB free"), "too little free space: a clear message", cards);
        Check(!Asked(p.s) && !There(p.user + "\\GTA2\\GTA2.exe.twofly.tmp"), "before anything is downloaded");
    }
    Dl p("b");
    const S file = FileJson("Big Game.exe", "5368709120", S(32, 'a') + S(32, 'b'), std::vector<S>(5120, S(64, 'c')));
    p.s.Set("/list.json", ListJson({GameJson("big-game", "Big Game", "1.0", 5368709120ull, {file})}, 1 << 20));
    const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:big-game"}, {"TWOFLY_TEST_FAT32", "1"}}, "FAT32");
    Check(Rx(cards, "^offer\\|big-game\\|Big Game\\|5\\.0 GB.*FAT32, which cannot hold files over 4 GB"), "a file over 4 GB on FAT32: a clear message", cards);
}
CASE("download: what is there stays") {
    const S mine = Bytes(30000, 7);
    {
        Dl p("a");
        Put(p.games + "\\Old\\GTA2 mine.exe", mine);
        const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:gta2"}});
        Check(Count(cards, "^game\\|GTA2 Online\\|") == 1 && Count(cards, "^offer\\|gta2\\|") == 0 && Count(cards, "^offer\\|") == 2, "a game that is there is not offered, whatever its version or name", cards);
        Check(Read(p.games + "\\Old\\GTA2 mine.exe") == mine && !Asked(p.s), "and not touched");
    }
    {
        Dl p("b");
        const S bin = p.user + "\\CoD2 Online\\CoD2Online.bin";
        Put(bin, mine);
        const S cards = p.Cards({{"TWOFLY_TEST_DOWNLOAD", "get:call-of-duty-2"}}, "there already");
        Check(Rx(cards, "CoD2Online\\.bin is there already, and it is another file"), "another file with that name: a clear message", cards);
        Check(Read(bin) == mine, "and it is not overwritten");
    }
    {
        Dl p("c");
        App& a = p.Halfway("gta2", 5);
        Put(p.user + "\\GTA2\\GTA2.exe", mine);
        p.s.Hold(-1);
        Check(a.Saw("stopped: GTA2.exe is there already"), "an exe that appears during the download: it stops", a.Log());
        a.Close();
        Check(p.Right(mine), "and does not overwrite it");
    }
    Dl p("d");
    Put(p.user + "\\CoD2 Online\\CoD2Online.bin", kBin);
    App& a = p.Get("call-of-duty-2");
    Check(a.Saw("Call of Duty 2 Online is ready to play"), "the same file is there already: finishes", a.Log());
    a.Close();
    int want = 0;
    for (const auto& c : p.cod.chunks) want += (int)c.size();
    Check(Fetched(p.s) == want - (int)p.cod.chunks[1].size(), "without fetching it");
}
CASE("download: pause, resume, cancel") {
    {
        Dl p("a");
        App& a = p.Halfway("gta2", 6);
        a.Press("pause:gta2");
        Check(a.Saw("gta2: paused"), "pause", a.Log());
        p.s.Hold(-1);
        const S cards = a.ShotWhen("Paused at");
        Check(Rx(cards, "^offer\\|gta2\\|.*Paused at (2[5-9]|3\\d)%"), "the card says Paused", cards);
        a.Saw("chunk\\(s\\) fetched.*, stopped");
        a.Press("get:gta2");
        Check(a.Saw(kGtaReady), "resume, and it finishes", a.Log());
        a.Close();
        Check(p.Right(), "SHA-256 right");
    }
    {
        Dl p("b");
        App& a = p.Halfway("gta2", 6);
        a.Press("pause:gta2");
        a.Saw("gta2: paused");
        p.s.Hold(-1);
        a.Close();
        p.s.Forget();
        const S cards = p.Cards();
        Check(Rx(cards, "^offer\\|gta2\\|.*Paused at \\d+%") && !Asked(p.s), "the next start leaves it paused", cards);
    }
    Dl p("c");
    App& a = p.Halfway("call-of-duty-2", 2);
    a.Press("cancel:call-of-duty-2");
    p.s.Hold(-1);
    Check(a.Saw("cancelled, its files are deleted"), "cancel", a.Log());
    a.Close();
    Check(p.Leftovers().empty() && !There(p.user + "\\CoD2 Online"), "its files and its sub folder are gone");
}
CASE("download: one after the other") {
    Dl p("a");
    p.s.Hold(3);
    App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:gta2;get:death-rally"}});
    p.WaitChunks(3);
    const S cards = a.ShotWhen("^offer\\|death-rally\\|.*Waiting");
    Check(Rx(cards, "^offer\\|death-rally\\|.*Waiting for GTA2 Online"), "the second one waits for the first", cards);
    a.Kill();
    p.s.Hold(-1);
    App& b = p.Start();
    Check(b.Saw("Death Rally is ready to play") && b.Saw(kGtaReady), "after a restart both finish", b.Log());
    b.Idle();
    b.Close();
    const S log = b.Log();
    const size_t first = log.find("gta2 0.4.1: in place"), second = log.find("death-rally 0.6.2: in place");
    Check(first < second && second != S::npos && p.Leftovers().empty(), "in the order they were asked", log);
}
CASE("download: two windows") {
    Dl p("a");
    App& a = p.Halfway("gta2", 2);
    App& b = p.Start();
    Check(b.Saw("another TwoFly window does the downloads"), "the second one leaves it to the first", b.Log());
    a.Kill();
    p.s.Hold(-1);
    Check(b.Saw(kGtaReady), "and takes over when the first is gone", b.Log());
    b.Close();
    Check(p.Right(), "SHA-256 right");
}
CASE("download: the code goes nowhere else") {
    Dl p("a");
    p.s.Redirect(true);
    App& a = p.Start();
    a.Idle();
    a.Close();
    Check(!p.s.Requests("^302 /list.json").empty() && p.s.Requests("^OTHER").empty(), "a redirect to another address is not followed (in the tests)");
}
// Outside a test nothing stops TwoFly but the policy of the request itself.
CASE("net: a redirect does not get the code") {
    SetEnvironmentVariableW(L"TWOFLY_TESTMODE", nullptr);
    Server& s = *new Server;
    s.Redirect(true);
    net::Client client(L"test", 5000, 5000, 5000);
    const net::Answer a = client.Get(util::W(s.Url() + "/list.json"), L"Authorization: Bearer abc\r\n", false, true, [](const char*, size_t, uint64_t) { return true; });
    Check(a.status == 302 && s.Requests("^302").size() == 1 && s.Requests("^OTHER").empty(), "as for a player: not followed");
}
CASE("net: nothing but this PC in a test") {
    Check(net::MayReach(L"127.0.0.1"), "this PC may be reached");
    for (const wchar_t* host : {L"github.com", L"api.github.com", L"127.0.0.1.example.com", L"10.0.0.1", L"localhost", L""}) {
        Check(!net::MayReach(host) && !net::Connect(nullptr, host, 443), "not " + util::N(host));
    }
    SetEnvironmentVariableW(L"TWOFLY_TEST_ONLINE", L"1");
    Check(net::MayReach(L"github.com"), "TWOFLY_TEST_ONLINE=1: a release can still be proven with the real GitHub");
    SetEnvironmentVariableW(L"TWOFLY_TEST_ONLINE", nullptr);
    SetEnvironmentVariableW(L"TWOFLY_TESTMODE", nullptr);
    Check(net::MayReach(L"github.com"), "for a player everything is as it was");
}
CASE("download: feedback without the link") {
    Dl p("a");
    Put(p.data + "\\logs\\other.log", "a game wrote " + p.s.Link() + " here, and " + p.s.code + "\r\n");
    p.Start({{"TWOFLY_FEEDBACK_DRYRUN", "1"}}, "--feedback-dryrun").Ended();
    const S sent = Read(p.data + "\\feedback-dryrun.txt");
    Check(Has(sent, "other.log") && Has(sent, "a game wrote http://***/#*** here, and ***"), "feedback: also a log of something else is cleaned", sent);
    Check(!sent.empty() && !Has(sent, p.s.code) && !Has(sent, "127.0.0.1:" + std::to_string(p.s.port)) && !Has(sent, "twofly.ini"), "feedback: no link, no code, no twofly.ini");
}
T_CASE("download: a file of 5 GB", 2) {  // only when it is asked for: it writes that much
    Dl p("a");
    const size_t c32 = 32u << 20;  // 160 chunks out of two that alternate, and a short one: a piece on the wrong spot is noticed
    const S a = Bytes(c32, 11), b = Bytes(c32, 12), c = Bytes(4321, 13), ha = Sha(a), hb = Sha(b), hc = Sha(c);
    p.s.Set("/c/" + ha, a), p.s.Set("/c/" + hb, b), p.s.Set("/c/" + hc, c);
    net::Sha all;
    std::vector<S> chunks;
    for (int i = 0; i < 80; ++i) all.Update(a.data(), c32), all.Update(b.data(), c32), chunks.push_back(ha), chunks.push_back(hb);
    all.Update(c.data(), c.size());
    chunks.push_back(hc);
    const unsigned long long size = 160ull * c32 + c.size();
    const S sha = all.Hex();
    p.s.Set("/list.json", ListJson({GameJson("flatout-2", "FlatOut 2", "0.1.2", size, {FileJson("FlatOut 2 Online.exe", std::to_string(size), sha, chunks)})}, c32));
    App& x = p.Get("flatout-2");
    Until([&] { return Rx(x.Log(), "is ready to play|stopped:"); }, 400000);
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof m;
    GetProcessMemoryInfo(x.process, &m, sizeof m);
    Check(Has(x.Log(), "is ready to play"), "finishes", x.Log());
    x.Close();
    const S path = p.user + "\\FlatOut 2\\FlatOut 2 Online.exe";
    HANDLE h = CreateFileW(util::W(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    net::Sha got;
    S buf(1 << 22, '\0');
    DWORD n = 0;
    unsigned long long total = 0;
    while (ReadFile(h, &buf[0], (DWORD)buf.size(), &n, nullptr) && n) got.Update(buf.data(), n), total += n;
    CloseHandle(h);
    Check(total == size && got.Hex() == sha, std::to_string(size) + " bytes, SHA-256 right");
    Check(m.PeakWorkingSetSize && m.PeakWorkingSetSize < (150u << 20), "never more than a few chunks in memory (" + std::to_string(m.PeakWorkingSetSize >> 20) + " MB)");
}
