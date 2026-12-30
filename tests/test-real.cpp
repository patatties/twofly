// The real TwoFly.exe (--exe, as it goes to players), at its own speed: does it start, draw, ask, replace itself and go on after a
// kill? Few starts that each look at much; all that is only logic is tested in the other files, with the same sources.
#include <algorithm>
#include <set>

#include "signed.h"

#include "../src/util.h"

using namespace t;

namespace {

struct Real : Lab {
    S x = top + "\\TwoFly.exe";
    explicit Real(const S& name, const S& tail = "") : Lab(name) {
        Put(x, Read(Opt().exe) + tail);
        env.erase("TFT_ROLE"), env.erase("TFT_EXE");
        env["TWOFLY_UPDATE_URL"] = dir + "\\none";
    }
    App& Go(const Env& more = {}) {
        Env all = env;
        for (const auto& kv : more) all[kv.first] = kv.second;
        App a;
        a.lab = this, a.from = Log().size();
        a.process = Spawn(x, "\"" + x + "\"", all, top, &a.pid);
        Say("REAL");
        apps.push_back(a);
        return apps.back();
    }
    S Look(App& a, const S& tab) {  // draws the window, and ends; what it shows, as text
        const HWND h = a.Window();
        const bool visible = Until([&] { return IsWindowVisible(h); });
        PostMessageW(h, WM_TIMER, 1, 0);  // the end of TWOFLY_SCREENSHOT_SECONDS
        const int code = a.Ended();
        const S bmp = Read(dir + "\\shot.bmp");
        std::set<S> colours;
        for (size_t i = 54; i + 4 <= bmp.size(); i += 27) colours.insert(bmp.substr(i, 3));
        Check(visible && code == 0 && colours.size() > 40, tab + ": a real window, drawn, and it ends well", std::to_string(visible) + " " + std::to_string(code) + " " + std::to_string(colours.size()) + "\n" + Log());
        return Read(dir + "\\shot.bmp.txt");
    }
    S Feed(const S& version, const S& exe) {
        const S at = dir + "\\feed" + version;
        Put(at + "\\TwoFly.exe", exe);
        Put(at + "\\twofly-manifest.txt", "version " + version + "\nlauncher " + version + " " + Sha(exe) + " " + std::to_string(exe.size()) + " TwoFly.exe\n");
        return at;
    }
};
}  // namespace

// Together these draw every tab: update HOST, delete GAMES, move SETTINGS, download JOIN.
SLOW_CASE("real: updates itself and starts again") {
    const S note = NoteOf(Nobody() + "/#REAL-TEST-CODE-1"), fresh = Signed(Read(Opt().exe) + S(1, '\7'));
    Real p("a", note);
    const S feed = p.Feed("99.0.0", fresh);
    p.env["TWOFLY_NOUPDATE"] = "", p.env["TWOFLY_TAB"] = "host";
    App& killed = p.Go({{"TWOFLY_UPDATE_URL", feed}, {"TWOFLY_TEST_FAILAT", "!update-linked"}});
    const int code = killed.Ended();
    Check(code == 9 && Read(p.x) == Read(Opt().exe) + note, "killed just before the swap: the old TwoFly.exe is whole", std::to_string(code) + "\n" + p.Log());
    App& a = p.Go({{"TWOFLY_UPDATE_URL", feed}});
    App& b = p.Next();
    Check(a.Ended() == 0 && Read(p.x) == fresh && Intact(fresh), "the next start replaces itself, byte for byte, and ends", p.Log());
    b.Saw("no connection for the list");
    p.Look(b, "HOST");
    Check(Count(p.Log(), "start, version") == 3 && Has(p.Log(), "to 99.0.0"), "the new one is started once", p.Log());
    Check(Has(p.Section("downloads"), "REAL-TEST-CODE-1") && !Has(p.Log(), "REAL-TEST-CODE-1"), "the link is in the settings and not in the log");
}
SLOW_CASE("real: the question, delete and PLAY") {
    Real p("a");
    Put(p.user, {{"DeathRally.exe", Bytes(90000, 5)}, {"DeathRally.bin", "data"}, {"notes.txt", "mine"}, {"Some Thing\\Thing.exe", StubExe()}});
    App& a = p.Go({{"TWOFLY_TEST_DELETE", "DeathRally.exe;DeathRally.exe;play:Thing.exe"}});
    for (const bool yes : {false, true}) {
        const HWND d = a.Window(L"TwoFlyDlg");
        Until([&] { return GetDlgItem(d, IDCANCEL) && !IsWindowEnabled(a.Window()); });
        // Enter presses the button that has the focus: CANCEL
        PostMessageW(yes ? GetDlgItem(d, IDOK) : GetDlgItem(d, IDCANCEL), yes ? BM_CLICK : WM_KEYDOWN, yes ? 0 : VK_RETURN, 0);
        const bool said = a.Saw(yes ? "delete: Death Rally is deleted" : "delete: Nothing is deleted");
        Until([&] { return !IsWindow(d); });
        Check(said && There(p.user + "\\DeathRally.exe") == !yes, yes ? "DELETE: the game goes" : "CANCEL: it stays", a.Log());
    }
    const auto bin = FromBinBelow(p.dir);
    Check(bin.size() == 2 && !There(p.user + "\\DeathRally.bin") && Read(p.user + "\\notes.txt") == "mine", "it is in the Recycle Bin, with its parts and nothing else", a.Log());
    Check(Until([&] { return There(p.user + "\\Some Thing\\stub-args.txt"); }), "PLAY starts the real process of a game", a.Log());
    const S text = p.Look(a, "GAMES");
    Check(Has(text, "|Thing|"), "GAMES shows the game that is left", text);
}
SLOW_CASE("real: a move that is killed goes on") {
    Real p("a");
    const Files game = {{"GTA2\\GTA2.exe", Bytes(400000, 4)}, {"DeathRally.exe", Bytes(90000, 5)}, {"DeathRally.bin", Bytes(250005, 6)}};
    Put(p.user, game);
    p.env["TWOFLY_TAB"] = "settings", p.env["TWOFLY_TEST_ANSWER"] = "yes", p.env["TWOFLY_TEST_MOVECOPY"] = "1";
    App& a = p.Go({{"TWOFLY_TEST_MOVE", "change:" + p.fresh}, {"TWOFLY_TEST_FAILAT", "!move-copied"}});
    Check(a.Ended() == 99 && SameFiles(p.user, game), "killed after the first copy: all games are whole in the old place", p.Log());
    App& b = p.Go();
    Check(b.Saw("move: over: ") && SameFiles(p.fresh, game) && NoneOf(p.user, game), "the next start finishes it by itself", p.Log());
    p.Look(b, "SETTINGS");
}
SLOW_CASE("real: a download over http, and nothing from outside") {
    Real p("a");
    Server& s = *new Server;
    const Files game = {{"GTA2.exe", Bytes(24 * kChunk + 5, 2)}};
    Publish(s, {MakeOffer(s, "gta2", "GTA2", "0.4.1", game)});
    PutWide(p.data + "\\twofly.ini", "[downloads]\r\nlink=" + s.Link() + "\r\n");
    // As for a player: the addresses are the real ones, and only TWOFLY_TESTMODE is in the way of them.
    p.env["TWOFLY_NOUPDATE"] = p.env["TWOFLY_UPDATE_URL"] = p.env["TWOFLY_TEST_API"] = p.env["TWOFLY_TEST_LOBBIES"] = "";
    p.env["TWOFLY_TAB"] = "join";
    App& a = p.Go({{"TWOFLY_TEST_DOWNLOAD", "get:gta2"}});
    S at;
    Until([&] {
        for (const auto& l : Tree(p.tree))
            if (Has(l, "GTA2.exe|")) at = p.tree + "\\" + l.substr(0, l.find('|'));
        return !at.empty();
    });
    Check(Read(at) == game[0].second, "it arrives whole", a.Log());
    a.Saw("update: no update information");
    a.Saw("IW4x master failed");
    p.Look(a, "JOIN");
    Check(!Has(p.Log(), s.code), "the code is not in the log");
    Check(Has(p.Log(), "no update information") && Count(p.Log(), "master unreachable") == 3 && Has(p.Log(), "0 CoD addresses from 0 master"), "GitHub and the lists of servers are not reached", p.Log());
}
