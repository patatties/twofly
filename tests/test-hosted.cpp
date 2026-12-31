// The games that go through the party besides Call of Duty (src/hosted.cpp): what they answer, how they are hosted and how they are joined.
#include "../src/hosted.h"

#include <atomic>
#include <thread>

#include "harness.h"

using namespace t;

namespace {

// Answers as the real games give them, on ports of its own.
struct Fake {
    SOCKET s = INVALID_SOCKET;
    unsigned short port = 0;
    std::atomic<bool> stop{false};
    std::thread worker;
    Fake(const S& want, const S& answer, const S& challenge = "") {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        s = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, (sockaddr*)&a, sizeof a);
        int n = sizeof a;
        getsockname(s, (sockaddr*)&a, &n);
        port = ntohs(a.sin_port);
        const DWORD timeout = 100;
        if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof timeout)) return;
        worker = std::thread([this, want, answer, challenge] {
            while (!stop) {
                char b[600];
                sockaddr_in f{};
                int n = sizeof f;
                const int got = recvfrom(s, b, sizeof b, 0, (sockaddr*)&f, &n);
                if (got == SOCKET_ERROR && WSAGetLastError() != WSAECONNRESET && WSAGetLastError() != WSAETIMEDOUT) return;
                if (got <= 0) continue;
                const S q(b, got);
                const S& r = q == want + challenge ? answer : q == want ? S("\xff\xff\xff\xff" "A") + challenge : S();
                if (!r.empty()) sendto(s, r.data(), (int)r.size(), 0, (sockaddr*)&f, n);
            }
        });
    }
    ~Fake() {
        stop = true;
        if (worker.joinable()) worker.join();
        closesocket(s);
        WSACleanup();
    }
};
S Z(const S& t) { return t + S(1, '\0'); }
S Le(unsigned v) { return {(char)v, (char)(v >> 8), (char)(v >> 16), (char)(v >> 24)}; }
S Counted(const S& t) { return S(1, (char)(t.size() + 1)) + Z(t); }
S Line(const party::Hosted& h) { return h.name + "|" + h.map + "|" + h.mode + "|" + std::to_string(h.players) + "/" + std::to_string(h.max) + (h.password ? "|locked|" : "|") + std::to_string(h.port); }

const S kAsk = S("\xff\xff\xff\xffTSource Engine Query\0", 25);
const S kOld = "\xff\xff\xff\xffm" + Z("192.168.1.9:27015") + Z("Peter's game") + Z("crossfire") + Z("hlmod") + Z("Half-Life") + S("\x02\x0c\x2f" "lw\x01\x00", 7);
const S kNew = S("\xff\xff\xff\xffI\x30", 6) + Z("Anna") + Z("boot_camp") + Z("valve") + Z("Half-Life") + S("\x46\x00\x03\x08\x00lw\x00\x00", 9);
const S kUnreal = S("\x80\0\0\0\0", 5) + Le(0) + S("\x01\0", 2) + Le(7777) + Le(7778) + Counted("\x1b\xff\x01\x01UT game") + Counted("DM-Rankin") + Counted("xDeathMatch") + Le(1) + Le(8) + Le(0) + Le(0);
struct Pc : Lab {
    S hold = dir + "\\hold", folder, args;
    Pc(const S& name, const S& party, const S& exe) : Lab(name) {
        env["TWOFLY_TAB"] = "party", env["TFT_PARTY"] = party, env["TWOFLY_NOWATCH"] = "1", env["TWOFLY_TEST_ANSWER"] = "yes", env["TFT_SPEED"] = "2", env["TFT_CONTROLS"] = "1", env["TWOFLY_TEST_STUBHOLD"] = hold;
        folder = games + "\\Game", args = folder + "\\stub-args.txt";
        Put(folder + "\\" + exe, StubExe());
        Put(hold, "x");
    }
};

}  // namespace

CASE("hosted: what the games answer") {
    party::Hosted h;
    const auto &hl = *hosted::Find("halflife"), &duty = *hosted::Find("cod4");
    Check(hosted::ReadA2s(hl, kOld, 27015, &h) && Line(h) == "Peter's game|crossfire||2/12|locked|27015", "Half-Life", Line(h));
    h = {};
    Check(hosted::ReadA2s(hl, kNew, 27016, &h) && Line(h) == "Anna|boot_camp||3/8|27016", "the newer answer", Line(h));
    h = {};
    Check(hosted::ReadUnreal(kUnreal, 7778, &h) && Line(h) == "UT game|DM-Rankin|DeathMatch|1/8|7777", "Unreal Tournament 2004: the game is on the port before it", Line(h));
    h = {};
    h = {};
    const S match = "\xff\xff\xff\xffinfoResponse\n\\protocol\\6\\hostname\\Peter\\mapname\\mp_crash\\clients\\1\\sv_maxclients\\12\\gametype\\war\\pswrd\\0";
    Check(hosted::ReadGetInfo(duty, match, 28960, &h) && h.map == "mp_crash" && h.players == 1 && h.max == 12 && !h.password, "Call of Duty 4", Line(h));
    Check(!hosted::ReadGetInfo(*hosted::Find("cod2"), match, 28960, &h), "not for another game on the same ports");
    Check(!hosted::Find("l4d2") && !hosted::Find("mw2") && !hosted::Find("gta2"), "the others are not in the list");
    const auto& ut = *hosted::Find("ut2004");
    Check(hl.QueryPort(27015) && hl.QueryPort(27018) && !hl.QueryPort(27014) && !hl.QueryPort(27019), "Half-Life query range");
    Check(ut.QueryPort(7778) && !ut.QueryPort(7777) && !ut.QueryPort(7779), "only the UT query port, not the game port");
    for (const char* id : {"cod2", "cod4"}) {
        const auto& cod = *hosted::Find(id);
        Check(cod.QueryPort(28960) && cod.QueryPort(28963) && !cod.QueryPort(28959) && !cod.QueryPort(28964), S(id) + " query range");
    }
    Check(!hosted::ReadGetInfo(duty, "junk" + match, 28960, &h), "reject a misplaced header");
    S bad = match;
    bad.insert(bad.find("6") + 1, "junk");
    Check(!hosted::ReadGetInfo(duty, bad, 28960, &h), "protocol is a number");
    bad = kUnreal;
    bad[bad.find("DM-Rankin") + 9] = 'x';
    Check(!hosted::ReadUnreal(bad, 7778, &h), "counted text needs a terminator");
    bad = kUnreal;
    bad[bad.find("DM-Rankin") + 8] = 27;
    Check(!hosted::ReadUnreal(bad, 7778, &h), "reject a truncated colour escape");
    Check(!hosted::ReadUnreal(kUnreal, 1, &h), "never announce port zero");
    // cut off anywhere: refused, or read without going past the end (the tests with -Asan see that)
    for (const S& whole : {kOld, kNew, kUnreal})
        for (size_t n = 0; n < whole.size(); ++n) {
            const S part = whole.substr(0, n);
            hosted::ReadA2s(hl, part, 1, &h), hosted::ReadUnreal(part, 2, &h), hosted::ReadGetInfo(duty, part, 4, &h);
        }
    h = {};
    Check(!hosted::ReadA2s(hl, kOld.substr(0, 40), 1, &h) && !hosted::ReadUnreal(kUnreal.substr(0, 40), 2, &h) && !h.port, "half an answer is no answer");
}

CASE("hosted: Death Rally party adverts and versions") {
    const auto* game = hosted::Find("deathrally");
    Check(game && S(game->from) == "0.6.5", "only a relay-capable release");
    for (const S v : {"", "0.6.4", "0.6.5-dev", "0.6.5.", "1", "1..5", "-1.6.5", "0.06.5"})
        Check(!hosted::RallyVersion(v), "reject bad or old version", v);
    Check(hosted::RallyVersion("0.6.5") && hosted::RallyVersion("0.6.10") && hosted::RallyVersion("1.0.0"), "current or newer");
    S d(56, '\0');
    d.replace(0, 5, "DRL\x03\x02").replace(16, 4, "Host").replace(36, 5, "0.6.5");
    d[8] = d[29] = d[30] = d[31] = d[52] = 1, d[28] = 3;
    party::Hosted h;
    for (int port : {20480, 20487})
        Check(hosted::ReadRally(d, port, &h) && h.port == port && h.players == 3 && h.max == 4 && h.name == "Host" && h.password && h.version == "0.6.5", "waiting room");
    for (int port : {0, 20479, 20488, 65535}) Check(!hosted::ReadRally(d, port, &h), "fixed source ports only");
    for (size_t n = 0; n < d.size(); ++n) Check(!hosted::ReadRally(d.substr(0, n), 20480, &h), "short packet");
    Check(!hosted::ReadRally(d + "x", 20480, &h), "unexpected extension");
    for (int i : {0, 3, 4, 12, 28, 29, 30, 31, 52}) {
        S bad = d;
        bad[i] = 10;
        Check(!hosted::ReadRally(bad, 20480, &h), "invalid field", std::to_string(i));
    }
    d[40] = '4';
    Check(!hosted::ReadRally(d, 20480, &h) && h.port == 20487, "old host rejected without changing last good answer");
}

CASE("hosted: asking them") {
    party::Hosted h;
    Fake old(kAsk, kOld), fresh(kAsk, kNew, "\x01\x02\x03\x04"), unreal(S("\x79\0\0\0\0", 5), kUnreal);
    const auto& one = *hosted::Find("halflife");  // each test override permits just one port
    Check(hosted::Ask(one, old.port, &h) && h.map == "crossfire" && h.port == old.port, "Half-Life", Line(h));
    Check(hosted::Ask(one, fresh.port, &h) && h.map == "boot_camp", "a server that wants its number back first", Line(h));
    Check(hosted::Ask(*hosted::Find("ut2004"), unreal.port, &h) && h.port == unreal.port - 1, "Unreal Tournament 2004", Line(h));
}

CASE("hosted: HOST and JOIN of Half-Life in a party") {
    Fake game(kAsk, kOld);
    Pc p("a", "some,nogames", "Half-Life.exe");
    p.env["TFT_PARTYPORT"] = std::to_string(game.port);
    App& a = p.Start();
    a.Idle();
    a.Press("party:host"), a.Press("hostgame:halflife");
    S t = a.Shot();
    Check(Has(t, "host|Half-Life Online|party") && Has(t, "field|Map\n") && !Has(t, "field|Network"), "the short form", t);
    a.Press("hostgo:");
    Check(a.Saw("fake: announce halflife") && Has(a.Log(), "crossfire"), "the party sees it", a.Log());
    Until([&] { return Has(Ini(p.args), "cwd="); });
    Check(Has(Ini(p.args), "+map ") && Has(Ini(p.args), " -- "), "the map starts at once", Ini(p.args));
    Drop(p.hold);
    Check(a.Saw("fake: withdraw mine"), "it closes, and is out of the party", a.Log());
    a.Close();
}

CASE("hosted: HOST of Unreal Tournament 2004 in a party") {
    Fake game(S("\x79\0\0\0\0", 5), kUnreal);
    Pc p("a", "some,nogames", "Unreal Tournament 2004.exe");
    p.env["TFT_PARTYPORT"] = std::to_string(game.port);
    App& a = p.Start();
    a.Idle();
    a.Press("party:host"), a.Press("hostgame:ut2004");
    S t = a.Shot();
    Check(Has(t, "|party") && Has(t, "field|Map\n") && Has(t, "field|Max players") && !Has(t, "field|Network"), "a map and how many", t);
    a.Press("hostown:");
    t = a.Shot();
    Check(Has(t, "|own") && !Has(t, "field|Map\n"), "without the party it hosts in its own menu, as before", t);
    a.Press("hostown:"), a.Press("hostgo:");
    Check(a.Saw("fake: announce ut2004 0.3.2 DM-Rankin DeathMatch 1/8"), "the party sees it", a.Log());
    Until([&] { return Has(Ini(p.args), "cwd="); });
    Check(Has(Ini(p.args), "--no-steam -- DM-Rankin?Game=XGame.xDeathMatch?MaxPlayers=8?Listen"), "it opens the map for others", Ini(p.args));
    Drop(p.hold);
    Check(a.Saw("fake: withdraw mine"), "it closes, and is out of the party", a.Log());
    a.Close();
}

CASE("hosted: a game that does not go through the party keeps its own way") {
    Pc p("a", "some,nogames", "Call of Duty Modern Warfare 2.exe");
    p.env["TWOFLY_TEST_STEAM"] = "on";
    App& a = p.Start();
    a.Idle();
    a.Press("party:host"), a.Press("hostgame:mw2");
    const S t = a.Shot();
    Check(!Has(t, "|party") && Has(t, "field|Network") && !Has(t, "field|Map\n"), "the form of before", t);
    a.Press("hostgo:");
    Until([&] { return Has(Ini(p.args), "cwd="); });
    Check(!Has(Ini(p.args), "--game-args") && !Has(a.Log(), "fake: announce"), "and it only opens the game", Ini(p.args));
    Drop(p.hold);
    a.Close();
}

CASE("hosted: Death Rally party needs the updated mod at both ends") {
    for (int old : {0, 1, 2}) {
        Pc p("rally" + std::to_string(old), old == 2 ? "some,nogames,rally,oldhost" : "some,nogames,rally", "DeathRally.exe");
        S footer(512, '\0');
        footer.replace(0, 8, "DRPAK002").replace(8, 4, Le(2)).replace(12, 4, Le(512));
        footer.replace(201, 5, old == 1 ? "0.6.4" : "0.6.5").replace(504, 8, "DRPAKEND");
        Put(p.folder + "\\DeathRally.exe", StubExe() + "DRONLINE-STUB-VERSION=0.6.4" + footer);
        App& a = p.Start();
        a.Idle();
        a.Press("party:game:deathrally");
        if (old) {
            a.Idle();
            Check(!Has(a.Log(), "fake: open deathrally") && !Has(Ini(p.args), "cwd="), "no tunnel or launch for an older mod", a.Log());
        } else {
            Check(Until([&] { return Has(Ini(p.args), "+connect 127.0.0.1:28999"); }), "new mod in an older starter", a.Log());
        }
        Drop(p.hold);
        a.Close();
    }
}

CASE("hosted: JOIN gives every game the address in its own words") {
    struct Way { S id, exe, words; };
    for (const Way& w : {Way{"halflife", "Half-Life.exe", " -- +connect 127.0.0.1:28999"}, Way{"ut2004", "Unreal Tournament 2004.exe", "--no-steam -- 127.0.0.1:28999"}}) {
        Pc p(w.id, "some,nogames,others", w.exe);
        p.env["TWOFLY_TEST_STEAM"] = "on";
        App& a = p.Start();
        a.Idle();
        a.Press("party:game:" + w.id);
        Check(Until([&] { return Has(Ini(p.args), "cwd="); }) && Has(Ini(p.args), w.words), w.id, Ini(p.args) + a.Log());
        Drop(p.hold);
        Check(a.Saw("fake: close " + w.id), "its address is given back", a.Log());
        a.Close();
    }
}
