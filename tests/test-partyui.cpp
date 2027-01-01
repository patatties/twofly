// The LAN PARTY tab (src/partyui.cpp, src/partymain.h) with a made-up party (fakeparty.h): what it shows, and what its buttons do.
#include "../src/partykeys.h"
#include "../src/util.h"
#include "harness.h"

#include <wincrypt.h>

#include <atomic>
#include <thread>

using namespace t;

namespace {

struct Pc : Lab {
    explicit Pc(const S& name, const S& party) : Lab(name) {
        env["TWOFLY_TAB"] = "party", env["TFT_PARTY"] = party, env["TWOFLY_NOWATCH"] = "1", env["TWOFLY_TEST_ANSWER"] = "yes";
    }
    S game = games + "\\CoD2 Online", args = game + "\\stub-args.txt", hold = dir + "\\hold";
    void Cod2(const S& version) {
        Put(game, {{"CoD2Online.exe", StubExe()}, {"CoD2Online.bin", "data"}});
        Put(saves + "\\CoD2-Online\\mod-version.txt", version);
    }
    S Look(App& a) { return a.Idle(), a.Shot(); }
};
S Row(const S& text, const S& id) { return Group(text, "^(game\\|" + id + "\\|.*)$"); }

// A hosted game as it answers on this PC.
struct Answers {
    SOCKET s = INVALID_SOCKET;
    int port = 0;
    std::atomic<int> players{1};
    Answers() {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        s = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, (sockaddr*)&a, sizeof a);
        int n = sizeof a;
        getsockname(s, (sockaddr*)&a, &n);
        port = ntohs(a.sin_port);
        std::thread([this] {
            for (;;) {
                char b[256];
                sockaddr_in f{};
                int n = sizeof f;
                const int got = recvfrom(s, b, sizeof b, 0, (sockaddr*)&f, &n);
                if (got == SOCKET_ERROR && WSAGetLastError() != WSAECONNRESET) return;
                if (got < 11) continue;
                const S r = "\xff\xff\xff\xffinfoResponse\n\\protocol\\118\\hostname\\Peter's game\\mapname\\mp_toujane\\clients\\" + std::to_string(players) + "\\sv_maxclients\\16\\gametype\\tdm";
                sendto(s, r.data(), (int)r.size(), 0, (sockaddr*)&f, n);
            }
        }).detach();
    }
};

}  // namespace

CASE("partyui: no link, no party, and START") {
    Pc p("a", "nolink");
    App& n = p.Start();
    S t = p.Look(n);
    n.Close();
    Check(Has(t, "|no link|") && Has(t, "button|link|") && !Has(t, "button|start|") && !Has(t, "button|join|"), "without a link: one button, to add it", t);
    Check(Has(t, "button|host|"), "without a link: hosting is still there", t);
    p.env["TFT_PARTY"] = "off,nearby,error";
    App& a = p.Start();
    t = p.Look(a);
    Check(Has(t, "party|off|link|") && Has(t, "button|start|") && Has(t, "nearby|Anna|5") && Has(t, "button|nearby|KRT-7XM"), "a party on this network has its own JOIN", t);
    Check(Has(t, "note|There is no party with this code"), "why the last JOIN did not work", t);
    a.Press("party:start");
    t = p.Look(a);
    Check(Has(t, "party|online|link|KRT-7XM") && Has(t, "button|copy|") && Has(a.Log(), "fake: start as "), "START A PARTY: in the party, with the code to copy", t);
    a.Press("party:copy");
    a.Press("party:leave");
    t = p.Look(a);
    Check(Has(t, "party|off|") && Has(a.Log(), "fake: leave"), "Leave", t);
    a.Press("party:nearby:KRT-7XM");
    t = p.Look(a);
    Check(Has(t, "party|online|"), "JOIN on a party nearby", t);
    a.Close();
    Check(!Rx(p.Log(), "^(?!.*test: press).*(KRT|7XM)"), "the code is not in the log", p.Log());
}
CASE("partyui: who is here, the games, and the connection") {
    Pc p("a", "some,games,pinned,chat");
    p.Cod2("0.2.6");
    App& a = p.Start();
    S t = p.Look(a);
    Check(Has(t, "member|Peter|me|") && Has(t, "member|Anna|here|cod2") && Has(t, "member|Daan|lost|"), "who is here and what they play", t);
    Check(Has(Row(t, "1"), "Call of Duty 2|Anna  \xC2\xB7  Toujane  \xC2\xB7  TDM  \xC2\xB7  3 of 16 players|JOIN|"), "an open game: JOIN, and nothing else to say", t);
    Check(Has(Row(t, "2"), "|JOIN (off)|You do not have this game yet"), "a game that is not here and cannot be downloaded", t);
    Check(Has(Row(t, "3"), "||Update TwoFly"), "a game that this TwoFly cannot bring through the party", t);
    Check(Has(Row(t, "4"), "||Update TwoFly"), "a game that this TwoFly does not know", t);
    Check(Has(Row(t, "5"), "|JOIN (off)|Connecting to Chris"), "no route to the host yet", t);
    Check(Has(t, "pinned|Finals at 21:30"), "the pinned line", t);
    a.Close();
    for (const S& s : {S("local"), S("lost")}) {
        p.env["TFT_PARTY"] = "some,chat," + s;
        App& b = p.Start();
        t = p.Look(b);
        Check(Has(t, s == "local" ? "note|No internet now. Everybody on this network is still here." : "note|Connection lost. TwoFly keeps trying"), s + ": one calm line", t);
        Check(Has(t, "member|Anna|here|") && Has(t, "messages|"), s + ": the party stays on the screen", t);
        b.Close();
    }
}
CASE("partyui: JOIN, and what happens when that game closes") {
    Pc p("a", "some");
    p.Cod2("0.2.6");
    Put(p.hold, "x");
    p.env["TWOFLY_TEST_STUBHOLD"] = p.hold;
    App& a = p.Start();
    a.Idle();
    a.Press("partykey:40");  // arrow down and Enter
    Check(Until([&] { return Has(Ini(p.args), "+connect 127.0.0.1:28999"); }), "the game connects to the address of the party", Ini(p.args) + a.Log());
    Check(a.Saw("fake: playing cod2"), "the others see what is played", a.Log());
    Drop(p.hold);
    Check(a.Saw("fake: close 1") && a.Saw("fake: playing nothing"), "the game is closed: its address is given back", a.Log());
    a.Close();
}
CASE("partyui: a game that is older is updated first, then joined") {
    Pc p("a", "some,version=0.2.6");
    p.Cod2("0.2.5");
    Server& s = *new Server;
    p.env["TWOFLY_TEST_API"] = s.Url();
    App& a = p.Start();
    S t = p.Look(a);
    Check(Has(Row(t, "1"), "|UPDATE|Yours is older than the one of Anna"), "an older copy: UPDATE", t);
    a.Press("party:game:1");
    Check(a.Saw("party: Call of Duty 2 is ready, joining") && Until([&] { return Has(Ini(p.args), "+connect 127.0.0.1:28999"); }), "after the update it joins by itself", Ini(p.args) + a.Log());
    a.Idle();
    a.Close();
    // the update does not bring what the host has
    p.Cod2("0.2.5");
    Drop(p.args);
    p.env["TFT_PARTY"] = "some,version=0.3.0";
    App& b = p.Start();
    b.Idle();
    b.Press("party:game:1");
    b.Saw("version CoD2Online.exe: local '0.2.6'");
    t = p.Look(b);
    b.Close();
    Check(Has(Row(t, "1"), "|UPDATE|") && !Has(Ini(p.args), "+connect") && Count(p.Log(), "updating: ") == 2, "still older after the update: no join, no second try by itself", t + p.Log());
    // the other way around, and a failing update
    p.Cod2("0.3.1");
    App& c = p.Start();
    t = p.Look(c);
    c.Close();
    Check(Has(Row(t, "1"), "|JOIN|Anna has an older version"), "the host is older: JOIN, and what to do when it does not work", t);
    p.Cod2("0.2.5");
    Put(p.game + "\\stub-exit.txt", "1");
    App& d = p.Start();
    d.Idle();
    d.Press("party:game:1");
    t = d.ShotWhen("TRY AGAIN");
    d.Close();
    Check(Has(Row(t, "1"), "|TRY AGAIN|The update did not work"), "a failed update: said on the row", t);
}
CASE("partyui: a game that is missing is downloaded first, then joined") {
    Pc p("a", "some,nothing");
    Server& s = *new Server;
    p.env["TWOFLY_TEST_API"] = s.Url();
    Publish(s, {MakeOffer(s, "call-of-duty-2", "Call of Duty 2", "0.2.6", {{"CoD2 Online\\CoD2Online.exe", StubExe()}, {"CoD2 Online\\CoD2Online.bin", Bytes(3 * kChunk, 4)}})});
    PutWide(p.data + "\\twofly.ini", "[downloads]\r\nlink=" + s.Link() + "\r\n");
    App& a = p.Start();
    S t = p.Look(a);
    Check(Has(Row(t, "1"), "|DOWNLOAD|You do not have it yet"), "a game that can be downloaded: DOWNLOAD", t);
    a.Press("party:game:1");
    const S args = p.user + "\\CoD2 Online\\stub-args.txt";
    Check(a.Saw("party: Call of Duty 2 is ready, joining") && Until([&] { return Has(Ini(args), "+connect 127.0.0.1:28999"); }), "it is downloaded, updated and joined", Ini(args) + a.Log());
    a.Idle();
    a.Close();
    Check(!Has(p.Log(), s.code), "the link is not in the log");
}
CASE("partyui: HOST shows the game to the party until it closes") {
    Answers game;
    Pc p("a", "some,nogames");
    p.Cod2("0.2.6");
    Put(p.hold, "x");
    p.env["TFT_SPEED"] = "2";  // the stand-in has no window and does nothing: after 60 s TwoFly calls it left behind, and on the fast clock that is too soon for a busy PC
    p.env["TWOFLY_TEST_STUBHOLD"] = p.hold, p.env["TFT_PARTYPORT"] = std::to_string(game.port), p.env["TFT_CONTROLS"] = "1";
    App& a = p.Start();
    a.Idle();
    a.Press("party:host");
    S t = a.Shot();
    Check(Has(t, "host|Call of Duty 2 Online|party") && Count(t, "^field\\|") == 3 && Has(t, "field|Map\n") && !Has(t, "Network"), "HOST A GAME: the map, the game type and how many", t);
    a.Press("hostown:");
    t = a.Shot();
    Check(Has(t, "|own") && Has(t, "field|Network"), "the whole form is still there, behind a link", t);
    a.Press("hostown:");
    a.Press("hostgo:");
    Check(a.Saw("fake: announce cod2 0.2.6 mp_toujane TDM 1/16 with a port"), "as soon as it answers, the party sees it", a.Log());
    Until([&] { return Has(Ini(p.args), "cwd="); });  // the stand-in for its getinfo answers at once, the game itself still has to start
    const S args = Ini(p.args);
    Check(Has(args, "--lan") && Has(args, "+set sv_hostname \"Peter's game\"") && Has(args, "+map ") && !Has(args, "g_password"), "it was started as a LAN game", args);
    Check(Has(args, "+set scr_killcam 1 ") && Has(args, "+set scr_tdm_scorelimit 300 ") && !Has(args, "scr_hardcore"),
          "LAN PARTY uses CoD2 rules", args);
    t = a.ShotWhen("game\\|mine");
    Check(Has(t, "party|online") && Has(Row(t, "mine"), "|You host  \xC2\xB7  Toujane"), "back on LAN PARTY, with the own game on top of nothing", t);
    game.players = 5;
    Check(a.Saw("fake: announce cod2 0.2.6 mp_toujane TDM 5/16"), "more players: the others see that", a.Log());
    Drop(p.hold);
    Check(a.Saw("fake: withdraw mine"), "the game closes: it goes out of the party", a.Log());
    a.Close();
}
CASE("partyui: the chat, and the counter for what is new") {
    Pc p("a", "some,chat");
    App& a = p.Start();
    a.Idle();
    a.Press("party:say:Hello there");
    S t = a.ShotWhen("last\\|Hello there");
    Check(Has(t, "last|Hello there") && Has(t, "unread|0"), "what I say is in the chat, and is not new to me", t);
    a.Press("tab:games");
    a.Press("partynews:Anna:one");
    a.Press("partynews:Bram:two");
    a.Press("tab:party");
    t = a.Shot();
    Check(Has(t, "unread|0"), "opening the tab reads them", t);
    a.Close();
    App& away = p.Start({{"TWOFLY_TEST_AWAY", "1"}});  // TwoFly is behind another window
    away.Idle();
    away.Press("partynews:Anna:three");
    away.Press("partynews:Bram:four");
    t = away.ShotWhen("last\\|four");
    Check(Rx(t, "^unread\\|[1-9]"), "nobody is looking: the counter counts", t);
    away.Close();
    p.env["TFT_PARTY"] = "many";
    App& m = p.Start();
    m.Idle();
    t = m.Shot();
    Check(Has(t, "messages|305|") && Has(t, "|newest"), "a long chat begins at the newest", t);
    m.Press("partyback:");
    m.Press("partynews:Anna:news while reading back");
    t = m.ShotWhen("news while");
    Check(Has(t, "|back") && Has(t, "unread|1") && Has(t, "button|newest|"), "who reads back stays there, and sees that there is more", t);
    m.Press("party:newest");
    t = m.Shot();
    Check(Has(t, "|newest") && Until([&] { return Has(m.Shot(), "unread|0"); }), "one press brings the newest", t);
    m.Close();
}
CASE("partyui: pinned text, a new name, and texts that try something") {
    Pc p("a", "some,odd");
    p.Cod2("0.2.6");
    App& a = p.Start();
    S t = p.Look(a);
    Check(!Has(t, "\xE2\x80\xAE") && !Has(t, "\x07") && Has(t, "member|reteP <b>&amp;|here|"), "nothing turns the text around, and nothing is markup", t);
    Check(Has(t, "last|%s%n%d {0} <a href=x>C:\\Windows\\system32\\calc.exe</a> && del"), "a message is only text", t);
    a.Press("party:game:8");
    a.Saw("Joining: ");
    Check(Until([&] { return Has(Ini(p.args), "cwd="); }) && !Has(Ini(p.args), "quit"), "nothing that the host wrote is on the command line", Ini(p.args));
    a.Press("party:pin");
    a.Press("party:save:Next: Carentan at ten");
    t = a.ShotWhen("pinned\\|Next");
    Check(Has(t, "pinned|Next: Carentan at ten"), "anybody can pin", t);
    a.Press("party:name");
    a.Press("party:save:Piet");
    t = a.ShotWhen("member\\|Piet");
    Check(Has(t, "member|Piet|me|"), "another name", t);
    a.Close();
}
CASE("partyui: the other games on this network, and ONLINE without them") {
    Pc p("a", "some");
    App& a = p.Start();
    a.Idle();
    a.Press("partylan:");
    S t = a.Shot();
    Check(Has(t, "lan|GTA2|Friday night") && Has(t, "lan|Death Rally|"), "games of the network that are not in the party", t);
    Check(!Has(t, "lan|Call of Duty 2|"), "the game of the party that also answers here is there once", t);
    a.Press("tab:online");
    t = a.Shot();
    Check(Has(t, "0 of 0"), "ONLINE has servers and lobbies only", t);
    a.Close();
    for (const S& tab : {S("join"), S("online"), S("host")}) {
        App& b = p.Start({{"TWOFLY_TAB", tab}});
        b.Idle();
        t = b.Shot();
        Check(Rx(t, tab == "host" ? "^host\\|" : " of 0"), "TWOFLY_TAB=" + tab + ", as an older TwoFly starts this one", t);
        b.Close();
    }
}

// CD keys: all of them made up.
CASE("partyui: every PC in a party gets its own CD key, in the background") {
    const S key = "MADEUPKEY00000000001";
    auto opened = [](const S& file) {
        S b = Read(file), out;
        DATA_BLOB in{(DWORD)b.size(), (BYTE*)b.data()}, plain{};
        if (!b.empty() && CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) out.assign((char*)plain.pbData, plain.cbData), LocalFree(plain.pbData);
        return out;
    };
    auto run = [&](Pc& p, const S& version) {
        p.Cod2(version);
        Drop(p.args);
        Put(p.hold, "x");  // the game stays open
        App& a = p.Start({{"TWOFLY_TEST_STUBHOLD", p.hold}});
        a.Idle();
        a.Press("party:game:1");
        const bool joined = Until([&] { return Has(Ini(p.args), "+connect 127.0.0.1:28999"); });
        a.Idle();
        Check(joined && Count(a.Log(), "^.*started: ") == 1, "it joins, once", a.Log());
        const S t = a.Shot();
        Drop(p.hold);
        a.Saw("fake: playing nothing");
        a.Idle();
        a.Close();
        return t;
    };
    Pc p("a", "some,keys,version=0.2.40");
    const S file = p.saves + "\\CoD2-Online\\cdkey.dat", kept = p.saves + "\\CoD2-Online\\cdkey.own";
    p.env["TWOFLY_TEST_STUBVERSION"] = "0.2.40";
    p.env["TFT_SPEED"] = "2";  // see HOST above
    S t = run(p, "0.2.40");
    Check(!Has(t, "CD key"), "not a word about it", t);
    Check(opened(file) == key && !Has(Read(file), key), "the game has the key, encrypted as it does that itself");
    Check(!Has(Ini(p.args), key) && !Has(p.Log(), key) && !Has(t, key), "the key is not on the command line, in the log or on the screen", p.Log());
    Check(!There(kept), "there was none before, so nothing to keep");
    const S first = Read(file);
    t = run(p, "0.2.40");
    Check(Read(file) == first && !There(kept), "the next time it is there already: the file is left alone");
    // another key is there: maybe somebody else has the same one. No click at all, only being in the party
    const S own = "somebody's own file";
    Put(file, own);
    {
        App& a = p.Start();
        Check(Until([&] { return opened(file) == key; }) && Read(kept) == own, "another key: replaced by itself, and kept beside it", a.Log());
        a.Idle();
        Check(!Has(a.Shot(), "CD key") && !Has(a.Log(), "started: "), "without a word, and no game was started", a.Log());
        a.Close();
    }
    Put(file, "a later one");
    run(p, "0.2.40");
    Check(opened(file) == key && Read(kept) == own, "only the first one is kept");
    p.env["TFT_PARTY"] = "some,nokeys,version=0.2.40";
    Put(file, own);
    t = run(p, "0.2.40");
    Check(Read(file) == own && !Has(t, "CD key"), "none left: who has a key plays on with it, and hears nothing", t);
    p.env["TFT_PARTY"] = "off,keys";
    p.Start().Close();
    Check(Read(file) == own, "no party: nothing happens to it");
    Drop(file);
    p.env["TFT_PARTY"] = "some,nokeys,version=0.2.40";
    t = run(p, "0.2.40");
    Check(Has(t, "status|The party has no CD key left for Call of Duty 2") && !There(file), "none left: one line, and the game starts all the same", t);
    p.env["TFT_PARTY"] = "some,version=0.2.40";
    t = run(p, "0.2.40");
    Check(!Has(t, "CD key") && !There(file), "nobody hands out keys: not a word", t);
    p.env["TFT_PARTY"] = "some,keys,version=0.2.6", p.env["TWOFLY_TEST_STUBVERSION"] = "0.2.6";
    t = run(p, "0.2.6");
    Check(!There(file) && !Has(p.Log().substr(p.Log().rfind("start, version")), "asked for a key"), "a version that would not find the key there: no key is used up", p.Log());
}
// The game runs in another Wine prefix there: its registry is a text file next to the bridge of the helper, and cdkey.dat is the same one.
CASE("partyui: CD keys on a Mac") {
    const S key = "MADEUPKEY00000000001";
    Pc p("a", "some,keys,version=0.2.40");
    p.Cod2("0.2.40");
    const S support = p.dir + "\\support", file = p.saves + "\\CoD2-Online\\cdkey.dat";
    MakeDir(support + "\\gamesmac"), MakeDir(p.dir + "\\macdir");
    for (const auto& kv : Env{{"TWOFLY_MAC", "1"}, {"TWOFLY_MAC_DIR", p.dir + "\\macdir"}, {"TWOFLY_GAMESMAC_DIR", support + "\\gamesmac"}, {"TWOFLY_MAC_ARCH", "arm64"}, {"TWOFLY_MAC_OS", "27.2"}}) p.env[kv.first] = kv.second;
    p.env["TWOFLY_TEST_STUBVERSION"] = "0.2.40";
    {
        App& a = p.Start();
        Check(Until([&] { return There(file); }) && !Has(Read(file), key), "in the background, as on Windows", a.Log());
        a.Idle();
        Check(!Has(a.Shot(), "CD key") && !Has(a.Log(), key), "without a word", a.Log());
        a.Press("party:host");
        a.Press("keys:");
        const HWND d = a.Window(L"TwoFlyDlg");
        Check(d != nullptr, "the owner's own keys can be typed there too");
        PostMessageW(d, WM_COMMAND, IDCANCEL, 0);
        a.Idle();
        a.Close();
    }
    // None left: only a player without any key hears about it, and the one in the game's own prefix counts.
    const S none = "The party has no CD key left", reg = support + "\\prefix-mach9\\system.reg";
    auto join = [&] {
        Drop(file), Drop(p.args), Put(p.hold, "x");
        App& a = p.Start({{"TWOFLY_TEST_STUBHOLD", p.hold}});
        a.Idle();
        a.Press("party:game:1");
        Check(Until([&] { return Has(Ini(p.args), "+connect 127.0.0.1:28999"); }), "it joins", a.Log());
        a.Idle();
        const S t = a.Shot();
        Drop(p.hold);
        a.Saw("fake: playing nothing");
        a.Close();
        return t;
    };
    p.env["TFT_PARTY"] = "some,nokeys,version=0.2.40", p.env["TFT_SPEED"] = "2";
    Put(reg, "WINE REGISTRY Version 2\n\n[Software\\\\Wow6432Node\\\\Activision\\\\Call of Duty 2] 1734567890\n\"InstallPath\"=\"C:\\\\x\"\n\n[Software\\\\Wow6432Node\\\\Activision\\\\Call of Duty 4] 1734567890\n\"codkey\"=\"MADEUPKEY00000000009\"\n");
    S t = join();
    Check(Has(t, none), "the key of another game is not one of this game", t);
    Put(reg, "WINE REGISTRY Version 2\n\n[Software\\\\Wow6432Node\\\\Activision\\\\Call of Duty 2] 1734567890\n#time=1db\n\"codkey\"=\"MADEUPKEY00000000009\"\n\"version\"=\"1.3\"\n");
    t = join();
    Check(!Has(t, none) && !Has(p.Log(), "MADEUPKEY"), "who has one in the game's own prefix hears nothing", t);
}
CASE("partyui: a key in the file of both games") {
    const std::pair<S, S> games[] = {{"cod2", "\\CoD2-Online"}, {"cod4", "\\Call of Duty 4 - Modern Warfare"}};
    const S root = Get("TWOFLY_TEST_PROFILE_ROOT"), key = "MADEUPKEY00000000002";
    MakeDir(root);
    for (const auto& x : games) {
        games::Game g;
        g.profile = games::ById(x.first), g.localVersion = "99.0.0";
        const S file = root + x.second + "\\cdkey.dat";
        Check(!partykeys::HasOwn(g) && partykeys::Store(g, key) == partykeys::Put::Stored && There(file) && !Has(Read(file), key), x.first + ": stored, and not as text");
        const S was = Read(file);
        Check(partykeys::HasOwn(g) && partykeys::Store(g, key) == partykeys::Put::Same && Read(file) == was, x.first + ": the same key again: nothing is written");
        const HANDLE busy = CreateFileW(util::W(file).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        Check(partykeys::Store(g, "MADEUPKEY00000000003") == partykeys::Put::Failed, x.first + ": another program has the file: it does not work, and says so");
        CloseHandle(busy);
        Check(Read(file) == was, x.first + ": and the key that was there is whole");
        Drop(file);
        Check(partykeys::Store(g, "TOOSHORT") == partykeys::Put::Failed && !There(file), x.first + ": what is no key is not stored");
        Put(file, was);
    }
}
CASE("partyui: the owner's CD keys") {
    Pc p("a", "some,nogames");
    p.Cod2("0.2.40");
    const S one = "AAAA-BBBB-CCCC-DDDD-0001", store = p.data + "\\partykeys.dat";
    auto dialog = [&](App& a) {
        a.Press("party:host");
        a.Press("keys:");
        const HWND d = a.Window(L"TwoFlyDlg");
        Until([&] { return GetDlgItem(d, IDCANCEL) && !IsWindowEnabled(a.Window()); });
        return d;
    };
    auto type = [](HWND d, const wchar_t* text) {
        SendMessageW(GetDlgItem(d, 11), WM_SETTEXT, 0, (LPARAM)text);
        PostMessageW(d, WM_COMMAND, IDOK, 0);
    };
    App& a = p.Start();
    a.Idle();
    HWND d = dialog(a);
    type(d, L"AAAA-BBBB-CCCC-DDDD-0001\r\naaaabbbbccccdddd0002\r\nAAAA-BBBB-CCCC-DDDD-0001");
    Check(a.Saw("keys dialog: Added. 2 keys, 1 in use.") && a.Saw("fake: offered 2 key\\(s\\) for cod2"), "two keys, one of them typed twice; the party can hand them out", a.Log());
    Check(SendMessageW(GetDlgItem(d, 22), LB_GETCOUNT, 0, 0) == 0 && !(GetWindowLongW(GetDlgItem(d, 22), GWL_STYLE) & WS_VISIBLE), "the list is hidden, and empty");
    type(d, L"too short");
    Check(a.Saw("1 line is no key. 2 keys"), "what is no key is not taken", a.Log());
    PostMessageW(d, WM_COMMAND, 20, 0);
    Check(Until([&] { return SendMessageW(GetDlgItem(d, 22), LB_GETCOUNT, 0, 0) == 2; }), "Show my keys");
    SendMessageW(GetDlgItem(d, 22), LB_SETCURSEL, 0, 0);
    PostMessageW(d, WM_COMMAND, 21, 0);
    Check(a.Saw("keys dialog: 1 key, 1 in use.") && a.Saw("fake: offered 1 key"), "Remove", a.Log());
    PostMessageW(d, WM_COMMAND, IDCANCEL, 0);
    Until([&] { return !IsWindow(d); });
    a.Idle();
    a.Close();
    const S kept = Read(store);
    Check(!kept.empty() && !Has(kept, "0002") && !Has(kept, "AAAA"), "kept encrypted");
    App& b = p.Start();
    Check(b.Saw("fake: offered 1 key\\(s\\) for cod2"), "the next time it is still there", b.Log());
    b.Idle();
    b.Close();
    Put(store, "damaged");
    App& c = p.Start();
    c.Idle();
    d = dialog(c);
    type(d, L"AAAA-BBBB-CCCC-DDDD-0003");
    Check(c.Saw("could not be saved") && Read(store) == "damaged", "a file that cannot be read is never written over", c.Log());
    PostMessageW(d, WM_COMMAND, IDCANCEL, 0);
    c.Idle();
    c.Close();
    Check(!Has(Swap(p.Log(), "-", ""), "AAAABBBB") && !Has(p.Log(), "0002"), "no key is in the log", p.Log());
}

// Pictures of every state, to look at: TWOFLY_SHOTS=<folder>, -Only "pictures of LAN PARTY".
T_CASE("partyui: pictures of LAN PARTY", 2) {
    const S to = t::Get("TWOFLY_SHOTS");
    if (to.empty()) return Check(false, "TWOFLY_SHOTS=<folder> says where");
    MakeDir(to);
    struct View {
        S name, party, press;
        bool link;
    };
    const std::vector<View> views = {
        {"nolink", "nolink", "", false}, {"start", "off,nearby", "partylan:", false}, {"start-empty", "off", "", false}, {"start-error", "off,error", "", false}, {"start-connecting", "off,connecting", "", false},
        {"start-offline", "off", "", true}, {"one", "one", "", false}, {"some", "some,chat,pinned", "", false}, {"games", "some,games,chat,pinned", "", false}, {"many", "many,pinned", "", false},
        {"many-back", "many,pinned", "partyback:;partynews:Anna:Who wants coffee?", false}, {"long", "some,long,bigpin,chat", "", false}, {"local", "some,chat,pinned,local", "", false}, {"lost", "some,chat,lost", "", false},
        {"older", "some,games,chat,version=0.3.0", "partylan:", false}, {"edit-pin", "some,chat,pinned", "party:pin", false}, {"edit-name", "some,chat", "party:name", false},
        {"unread", "some,chat", "tab:games;partynews:Anna:one;partynews:Bram:two;partynews:Bram:three", false}, {"host", "some,chat", "party:host", false},
        {"keys", "some,chat", "party:host;keys:", false}, {"host-own", "some,chat", "party:host;hostown:", false}, {"host-gta2", "some,chat", "party:host;hostgame:gta2", false}, {"online", "some,chat", "tab:online", false}};
    for (const S& size : {S("900x600"), S("1080x720"), S("1920x1080"), S("1350x900@1.5"), S("2880x1620@2")})
        for (const auto& v : views) {
            const S scale = Has(size, "@") ? size.substr(size.find('@') + 1) : "";
            if (!scale.empty() && !(v.name == "some" || v.name == "start" || v.name == "games" || v.name == "host" || v.name == "long")) continue;
            if (There(to + "\\" + v.name + "-" + Swap(size, "@", "-") + ".bmp")) continue;  // made just now, before somebody else needed this PC
            Pc p(v.name + "-" + Swap(size, "@", "-"), v.party);
            p.Cod2("0.2.6");
            Put(p.games + "\\GTA2\\GTA2.exe", StubExe());
            p.env["TFT_SHOW"] = "1", p.env["TWOFLY_TEST_SIZE"] = size.substr(0, size.find('@'));
            if (v.link) PutWide(p.data + "\\twofly.ini", "[downloads]\r\nlink=" + Nobody() + "/#PICTURE-TEST-CODE\r\n");
            App& a = p.Start();
            a.Ask(tft::kRead);
            if (!scale.empty()) a.Press("scale:" + scale);
            if (!v.press.empty())
                for (S rest = v.press + ";"; !rest.empty(); rest = rest.substr(rest.find(';') + 1)) a.Press(rest.substr(0, rest.find(';')));
            Sleep(120);
            if (v.name == "keys") {
                const HWND d = a.Window(L"TwoFlyDlg");
                Until([&] { return GetDlgItem(d, IDCANCEL) != nullptr; });
                SendMessageW(GetDlgItem(d, 11), WM_SETTEXT, 0, (LPARAM)L"AAAA-BBBB-CCCC-DDDD-0001\r\nAAAA-BBBB-CCCC-DDDD-0002");
                PostMessageW(d, WM_COMMAND, IDOK, 0);
                a.Saw("Added");
                a.Shot();
                Put(to + "\\keys-dialog-" + size + ".bmp", Read(p.dir + "\\shot.bmp.dialog.bmp"));
                PostMessageW(d, WM_COMMAND, IDCANCEL, 0);
                Until([&] { return !IsWindow(d); });
            }
            a.Shot();
            a.Close();
            Put(to + "\\" + v.name + "-" + Swap(size, "@", "-") + ".bmp", Read(p.dir + "\\shot.bmp"));
        }
    Check(true, "pictures made");
}
