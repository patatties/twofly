// The red trash can on GAMES (src/deletegame.cpp): the question, and that exactly the files of that game go. After every delete
// the whole tree (names, sizes, SHA-256) is compared with the one before it.
#include <algorithm>
#include <memory>

#include "harness.h"

#include "../src/util.h"

using namespace t;

namespace {

const size_t MB = 1 << 20;
const Files& Cod2() {
    static const Files f = {{"CoD2 Online\\CoD2Online.exe", StubExe()}, {"CoD2 Online\\CoD2Online.bin", Bytes(MB + 17, 1)}, {"CoD2 Online\\CoD2Online.bin.001", Bytes(70000, 2)}, {"CoD2 Online\\docs\\manual.txt", Bytes(300, 3)}};
    return f;
}
const Files kCod4 = {{"CoD4 MW Online\\CoD4 MW 1.7.exe", Bytes(30000, 50)}, {"CoD4 MW Online\\CoD4 MW 1.7.dat", Bytes(90009, 51)}};
const Files kRally = {{"DeathRally.exe", Bytes(90000, 5)}, {"DeathRally.bin", Bytes(MB + 5, 6)}, {"DeathRally.bin.001", Bytes(5000, 7)}, {"DeathRally.dat", Bytes(6000, 8)}};
const Files kRallyLeft = {{"DeathRally.exe.old", Bytes(80, 20)}, {"DeathRally.exe.new", Bytes(81, 21)}, {"DeathRally.bin.001.twofly.tmp", Bytes(82, 22)}, {"DeathRally.exe.4120.dronline-old", Bytes(83, 23)}};
const Files kFifa = {{"FIFA98.exe", Bytes(70000, 30)}, {"FIFA98.bin", Bytes(7000, 31)}, {"FIFA98.exe.old", Bytes(90, 32)}};
const Files kThing = {{"Some Thing\\Thing.exe", Bytes(40000, 9)}, {"Some Thing\\data\\level 1.pak", Bytes(50000, 10)}, {"Some Thing\\data\\empty.txt", ""}};
const Files kForeign = {{"notes.txt", Bytes(100, 11)}, {"Photos\\holiday.jpg", Bytes(200, 12)}, {"DeathRally.txt", Bytes(101, 13)}, {"DeathRally.bin.bak", Bytes(102, 14)}, {"DeathRally2.bin", Bytes(103, 15)}, {"DeathRally.bin.abc", Bytes(104, 16)}};

using Names = std::vector<S>;
Names In(const S& where, const Files& f, const Names& more = {}) {
    Names out;
    for (const auto& x : f) out.push_back(where + "\\" + x.first);
    for (const auto& m : more) out.push_back(where + "\\" + m);
    return out;
}
Names operator+(Names a, const Names& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// The list of the downloads: these four can be downloaded again.
Server& List() {
    static Server* s = [] {
        auto* s = new Server;
        Publish(*s, {MakeOffer(*s, "call-of-duty-2", "Call of Duty 2", "1.0", Cod2()), MakeOffer(*s, "call-of-duty-4", "Call of Duty 4", "1.0", kCod4),
                     MakeOffer(*s, "death-rally", "Death Rally", "1.0", Files(kRally.begin(), kRally.begin() + 3)),
                     MakeOffer(*s, "flatout-2", "FlatOut 2", "1.0", {{"FlatOut 2 Online.exe", Bytes(8 * kChunk + 99, 40)}})});
        return s;
    }();
    return *s;
}

const char kOver[] = "delete: .* (is deleted|is not deleted|is not completely deleted yet)\\.|delete: Nothing is deleted";

struct Pc : Lab {
    std::vector<S> was;
    explicit Pc(const S& name) : Lab(name) {
        Put(saves + "\\CoD2-Online\\save.dat", Bytes(500, 99));
        Put(out + "\\photo.jpg", Bytes(700, 98));
        env["TWOFLY_TEST_ANSWER"] = "yes";
        env["TWOFLY_TEST_DELETE"] = "wait@0";
        env["TWOFLY_TEST_LINK"] = List().Link();
    }
    void NoList() { env["TWOFLY_TEST_LINK"] = ""; }
    void Look() { was = Tree(tree); }
    S Press(const S& steps, const Env& more = {}, const S& until = kOver) {  // presses the trash can; the log of that
        Env e = more;
        e["TWOFLY_TEST_DELETE"] = steps;
        App& a = Start(e);
        a.Saw(until);
        a.Idle();
        a.Close();
        return a.Log();
    }
    // Exactly these went (files and folders, below the tree), and nothing else is gone, new or different.
    void Gone(Names want, const S& what) {
        const auto now = Tree(tree);
        Names gone, fresh;
        for (const auto& x : was)
            if (!std::binary_search(now.begin(), now.end(), x)) gone.push_back(x.substr(0, x.find('|')));
        for (const auto& x : now)
            if (!std::binary_search(was.begin(), was.end(), x)) fresh.push_back(x);
        std::sort(gone.begin(), gone.end());
        std::sort(want.begin(), want.end());
        S seen;
        for (const auto& x : gone) seen += "gone: " + x + "\n";
        for (const auto& x : want) seen += "want: " + x + "\n";
        for (const auto& x : fresh) seen += "new:  " + x + "\n";
        Check(gone == want && fresh.empty(), what + " (" + (want.empty() ? "nothing" : std::to_string(want.size())) + " gone, the rest the same)", seen + Log());
    }
};
S Question(const S& log) { return Group(log, "test: question: (Delete .*)"); }
bool NoJob(const Pc& p) {
    const auto all = Tree(p.data);
    return std::none_of(all.begin(), all.end(), [](const S& l) { return l.compare(0, 7, "delete-") == 0; });
}
struct Locked {  // as a program that reads it
    HANDLE h;
    explicit Locked(const S& path) : h(CreateFileW(util::W(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)) {}
    ~Locked() { Free(); }
    void Free() {
        if (h) CloseHandle(h);
        h = nullptr;
    }
};
void Mark(const S& path, DWORD attr) { SetFileAttributesW(util::W(path).c_str(), attr); }

}  // namespace

CASE("delete: a loose exe between other games") {
    Pc p("a");
    for (const auto* f : {&kRally, &kRallyLeft, &kFifa, &kForeign, &kThing}) Put(p.user, *f);
    p.Look();
    const S log = p.Press("DeathRally.exe");
    Check(Rx(Question(log), "^Delete Death Rally\\? \\| .*\\\\user\\\\TwoFly\\\\DeathRally\\.exe \\| 2 MB \\| Your saves and settings stay\\. \\| You can download it again here\\.$"), "the question", log);
    p.Gone(In("user\\TwoFly", kRally) + In("user\\TwoFly", kRallyLeft), "the exe, its parts and its leftovers");
    Check(Has(log, "for good") && Bin(log).empty(), "not to the Recycle Bin", log);
}
CASE("delete: its own folder, on the list") {
    Pc p("a");
    Put(p.user, Cod2());
    Put(p.user, kFifa);
    Put(p.user, {{"CoD2 Online\\CoD2Online.exe.new", "x"}, {"CoD2 Online\\CoD2Online.bin.001.twofly.tmp", "y"}});
    p.Look();
    const S log = p.Press("CoD2Online.exe");
    Check(Rx(Question(log), "\\\\user\\\\TwoFly\\\\CoD2 Online \\| 2 MB \\|"), "the question names the folder", log);
    p.Gone(In("user\\TwoFly", Cod2(), {"CoD2 Online\\CoD2Online.exe.new", "CoD2 Online\\CoD2Online.bin.001.twofly.tmp", "CoD2 Online\\docs", "CoD2 Online"}), "all of it, and the empty folder");
    Check(NoJob(p), "nothing left to do");
}
CASE("delete: other files in that folder") {
    Pc p("a");
    Put(p.games, Cod2());
    Put(p.games, {{"CoD2 Online\\my notes.txt", "1"}, {"CoD2 Online\\docs\\mine.txt", "2"}, {"CoD2 Online\\CoD2Online.cfg", "3"}, {"CoD2 Online\\CoD2Online.exe.bak", "4"}});
    p.Look();
    const S log = p.Press("CoD2Online.exe");
    p.Gone(In("app\\Games", Cod2()), "only the files of the game");
    Check(Has(log, "delete: Call of Duty 2 Online is deleted. Other files in its folder stay."), "and it says that the others stay", log);
}
CASE("delete: two games in one folder") {
    for (const bool listed : {true, false}) {
        Pc p(listed ? "a" : "b");
        for (const auto* f : {&kRally, &kFifa, &kForeign}) Put(p.user + "\\Both", *f);
        p.Look();
        const S log = p.Press(listed ? "DeathRally.exe" : "FIFA98.exe");
        if (listed) {
            p.Gone(In("user\\TwoFly\\Both", kRally), "on the list: only the files of that card");
            continue;
        }
        Check(Rx(Question(log), "It goes to the Recycle Bin\\.$") && Bin(log).size() == 3, "not on the list: three files to the Recycle Bin", log);
        p.Gone(In("user\\TwoFly\\Both", kFifa), "only the files of that card");
        FromBin(log);
    }
}
CASE("delete: left out on purpose") {
    Pc p("a");
    p.NoList();
    Put(p.user + "\\Mix", kFifa);
    Put(p.user + "\\Mix", {{"PKR.exe", Bytes(900, 1)}, {"data.pak", Bytes(901, 2)}});
    p.Look();
    const S log = p.Press("FIFA98.exe");
    p.Gone(In("user\\TwoFly\\Mix", kFifa), "a game without a card in the same folder: that folder does not go as a whole");
    FromBin(log);
}
CASE("delete: not on the list, the Recycle Bin") {
    Pc p("a");
    for (const auto* f : {&kThing, &kFifa, &kForeign}) Put(p.user, *f);
    Mark(p.user + "\\Some Thing\\data\\level 1.pak", FILE_ATTRIBUTE_READONLY);
    p.Look();
    const auto before = Tree(p.user + "\\Some Thing");
    S log = p.Press("Thing.exe");
    Check(Rx(Question(log), "^Delete Thing\\? \\| .*\\\\Some Thing \\| 1 MB \\| Everything in this folder goes, also saves that are in it\\. \\| It goes to the Recycle Bin\\.$"), "the question", log);
    p.Gone(In("user\\TwoFly", kThing, {"Some Thing\\data", "Some Thing"}), "the folder as a whole");
    auto in = Bin(log);
    Check(in.size() == 1 && Tree(in[0]) == before, "it is in the Recycle Bin, whole and the same", log);
    FromBin(log);
    Check(in.size() == 1 && !There(in[0]), "(taken out of it again)");
    p.NoList();
    p.Look();
    log = p.Press("FIFA98.exe");
    p.Gone(In("user\\TwoFly", kFifa), "without a link, a loose exe with its parts");
    in = Bin(log);
    Check(in.size() == 3 && Read(in[0]) == kFifa[0].second, "three files in the bin, the exe first", log);
    FromBin(log);
}
CASE("delete: the list cannot be reached") {
    Pc p("a");
    p.env["TWOFLY_TEST_LINK"] = Nobody() + "/#" + List().code;
    Put(p.user, Cod2());
    const S log = p.Press("CoD2Online.exe");
    Check(Rx(Question(log), "It goes to the Recycle Bin\\.$") && Bin(log).size() == 1, "the list cannot be reached: also to the bin", log);
    FromBin(log);
}
CASE("delete: an original game folder") {
    Pc p("a");
    p.NoList();
    const Files own = {{"Old GTA2\\GTA2.exe", Bytes(5000, 1)}, {"Old GTA2\\gta2 manager.exe", Bytes(6000, 2)}, {"Old GTA2\\data\\a.gmp", Bytes(700, 3)}, {"Old GTA2\\mss32.dll", Bytes(800, 4)}, {"Old GTA2\\binkw32.dll", Bytes(900, 5)}, {"Old GTA2\\player\\save.svg", Bytes(100, 6)}};
    Put(p.user, own);
    MakeDir(p.data + "\\mods\\gta2-0000000000000001\\backup");
    Put(p.data + "\\mods\\gta2-0000000000000001\\manifest.txt", "twofly-mod 1\nid\tgta2\nfolder\t" + p.user + "\\Old GTA2\nend\n");
    Put(p.data + "\\mods\\gta2-0000000000000002\\manifest.txt", "twofly-mod 1\nid\tgta2\nfolder\t" + p.user + "\\Old GTA2 b\nend\n");
    p.Look();
    const S log = p.Press("Old GTA2");
    Check(Rx(Question(log), "also saves that are in it\\. \\| It goes to the Recycle Bin"), "the question says that saves in the folder go too", log);
    p.Gone(In("user\\TwoFly", own, {"Old GTA2", "Old GTA2\\data", "Old GTA2\\player"}), "to the Recycle Bin, as a whole");
    Check(!There(p.data + "\\mods\\gta2-0000000000000001") && There(p.data + "\\mods\\gta2-0000000000000002"), "and the record of INSTALL MOD of this folder only", log);
    FromBin(log);
}
CASE("delete: the bin refuses") {
    Pc p("a");
    p.NoList();
    Put(p.user, kThing);
    Put(p.user, kFifa);
    p.Look();
    S log = p.Press("Thing.exe", {{"TWOFLY_TEST_NOBIN", "1"}});
    p.Gone({}, "a folder: nothing is deleted");
    Check(Has(log, "question: Thing is not deleted. |  | The Recycle Bin cannot take it. | You can delete it yourself in its folder.") && Rx(log, "test: would open .*\\\\Some Thing"), "it says so, and opens the folder when asked", log);
    log = p.Press("FIFA98.exe", {{"TWOFLY_TEST_NOBIN", "3"}});
    p.Gone({}, "the third of three files: the first two are put back");
    const auto in = Bin(log);
    Check(in.size() == 2 && !There(in[0]) && !There(in[1]) && NoJob(p), "and nothing of it is still in the bin", log);
    Mark(p.user + "\\Some Thing\\data\\level 1.pak", FILE_ATTRIBUTE_OFFLINE);
    p.Look();
    log = p.Press("Thing.exe");
    p.Gone({}, "a file that is only online: nothing is deleted or fetched");
    Check(Has(log, "Some of its files are only online in OneDrive"), "and it says so (online)", log);
}
CASE("delete: too big for the bin") {
    Pc p("a");
    p.NoList();
    Put(p.user, kThing);
    const S huge = p.user + "\\Some Thing\\huge.pak";
    Sparse(huge, 8ull << 40);
    p.Look();
    const S log = p.Press("Thing.exe");
    p.Gone({}, "really too big for the bin of this disk (a sparse file of 8 TB): nothing is deleted");
    Check(Has(log, "The Recycle Bin cannot take it"), "and it says so (too big)", log);
}
CASE("delete: a synced folder") {
    Pc p("a");
    p.env["OneDrive"] = p.top;
    Put(p.games, Cod2());
    Mark(p.games + "\\CoD2 Online\\CoD2Online.bin", FILE_ATTRIBUTE_OFFLINE);
    p.Look();
    const S log = p.Press("CoD2Online.exe");
    Check(Rx(Question(log), "You can download it again here\\. \\| This folder is in OneDrive: the game also disappears there, for everyone you share it with\\.$"), "the question says what happens there", log);
    p.Gone(In("app\\Games", Cod2(), {"CoD2 Online\\docs", "CoD2 Online"}), "and files that are only online go without being fetched");
}
CASE("delete: CANCEL") {
    Pc p("a");
    Put(p.user, Cod2());
    Put(p.user, kFifa);
    p.Look();
    p.Press("CoD2Online.exe", {{"TWOFLY_TEST_ANSWER", "no"}});
    p.Gone({}, "answered with CANCEL");
    p.env["TWOFLY_TEST_ANSWER"] = "";
    App& a = p.Start();
    a.Idle();
    auto button = [](HWND d, int id) {
        wchar_t b[64] = L"";
        GetWindowTextW(GetDlgItem(d, id), b, 64);
        return util::N(b);
    };
    for (const S how : {"Esc", "Enter", "the X", "CANCEL"}) {
        a.from = p.Log().size();
        a.Press("delete:CoD2Online.exe");
        const HWND d = a.Window(L"TwoFlyDlg");
        Until([&] { return GetDlgItem(d, IDCANCEL) && !IsWindowEnabled(a.Window()); });  // it is complete, and waits
        if (how == "Esc") {
            Check(button(d, IDOK) == "DELETE" && button(d, IDCANCEL) == "CANCEL", "the buttons are DELETE and CANCEL");
            PostMessageW(GetDlgItem(d, IDOK), WM_KEYDOWN, VK_ESCAPE, 0);
        } else if (how == "Enter") PostMessageW(GetDlgItem(d, IDCANCEL), WM_KEYDOWN, VK_RETURN, 0);
        else PostMessageW(d, how == "the X" ? WM_CLOSE : WM_COMMAND, how == "the X" ? 0 : IDCANCEL, 0);
        Check(a.Saw("delete: Nothing is deleted"), how + " in the real question: cancelled", a.Log());
        a.Idle();
        p.Gone({}, how);
    }
    // a real click on the corner of the trash can
    int x = 0, y = 0, right = 0, bottom = 0;
    for (const auto& l : Lines(a.Shot()))
        if (l.compare(0, 6, "trash|") == 0 && Has(l, "CoD2Online.exe|")) sscanf(l.c_str() + l.rfind(".exe|") + 5, "%d|%d|%d|%d", &x, &y, &right, &bottom);
    PostMessageW(a.Window(), WM_LBUTTONDOWN, 1, MAKELPARAM(x + 3, y + 3));
    PostMessageW(a.Window(), WM_LBUTTONUP, 0, MAKELPARAM(x + 3, y + 3));
    const HWND d = a.Window(L"TwoFlyDlg", 5000);
    Check(d && right - x >= 24 && bottom - y >= 24, "a real click on its corner asks the question", a.Shot());
    Until([&] { return GetDlgItem(d, IDCANCEL) && !IsWindowEnabled(a.Window()); });
    PostMessageW(GetDlgItem(d, IDCANCEL), WM_KEYDOWN, VK_ESCAPE, 0);
    a.Idle();
    a.Close();
    p.Gone({}, "nothing changed");
}
CASE("delete: refused while it is open, updated, moved or downloaded") {
    const S hold = Opt().root + "\\hold";
    {
        Pc p("running");
        Put(p.user, Cod2());
        Put(p.user, kFifa);
        const HANDLE g = RunStub(p.user + "\\CoD2 Online\\CoD2Online.exe", hold);
        Until([&] { return !Read(p.user + "\\CoD2 Online\\stub-args.txt").empty(); });
        p.Look();
        const S log = p.Press("CoD2Online.exe", {}, "delete: ");
        Check(Has(log, "delete: Call of Duty 2 Online is still open. Close it first") && Question(log).empty(), "started outside TwoFly: refused, no question", log);
        p.Gone({}, "nothing changed");
        Finish(g, hold);
    }
    {
        Pc p("updating");
        Put(p.user, Cod2());
        Put(hold, "x");
        App& a = p.Start({{"TWOFLY_TEST_DELETE", "update:CoD2Online.exe;wait@1;CoD2Online.exe"}, {"TWOFLY_TEST_STUBHOLD", hold}});
        a.Saw("delete: ");
        Drop(hold);
        a.Idle();
        a.Close();
        Check(Has(a.Log(), "delete: Call of Duty 2 Online is being updated. Wait until that is done") && Question(a.Log()).empty() && There(p.user + "\\CoD2 Online\\CoD2Online.exe"), "during an update: refused", a.Log());
    }
    {
        Pc p("moving");
        Put(p.user, Cod2());
        Put(p.user, kFifa);
        App& a = p.Start({{"TWOFLY_TEST_MOVE", "change:" + p.fresh}, {"TWOFLY_TEST_MOVERATE", "40"}, {"TWOFLY_TEST_MOVECOPY", "1"}});
        a.Saw("move: the location becomes");
        a.Press("delete:FIFA98.exe");
        a.Saw("delete: ");
        a.Kill();
        Check(Has(a.Log(), "delete: Your games are moving. Wait until that is done") && Question(a.Log()).empty(), "during a move: refused", a.Log());
    }
    {
        Pc p("downloading");
        List().Hold(3);
        App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:flatout-2"}});
        a.Saw("flatout-2: asked for");
        Put(p.games, {{"FlatOut 2 Online.exe", Bytes(5000, 3)}});
        a.ShotWhen("^game\\|FlatOut 2");
        a.Press("delete:FlatOut 2 Online.exe");
        a.Saw("delete: ");
        a.Kill();
        List().Hold(-1);
        Check(Has(a.Log(), "delete: FlatOut 2 Online is being downloaded. Stop that first") && There(p.games + "\\FlatOut 2 Online.exe"), "during its download: refused", a.Log());
    }
}
CASE("delete: refused while another delete runs") {
    {
        Pc p("busy");
        Put(p.user, Cod2());
        Put(p.user, kFifa);
        const S log = p.Press("CoD2Online.exe;play:CoD2Online.exe;update:CoD2Online.exe;FIFA98.exe", {{"TWOFLY_TEST_DELETEWAIT", "25000"}}, "delete: Call of Duty 2 Online is deleted");
        Check(Has(log, "test: status Call of Duty 2 Online is being deleted") && !Rx(log, " (Playing:|updating:)") && !There(p.user + "\\CoD2 Online"), "while one is deleted: no PLAY, no UPDATE of it", log);
        Check(Has(log, "delete: TwoFly is deleting a game. Wait until that is done") && There(p.user + "\\FIFA98.exe"), "and no second delete", log);
    }
    {
        Pc p("movebusy");
        Put(p.user, Cod2());
        App& a = p.Start({{"TWOFLY_TEST_DELETE", "CoD2Online.exe"}, {"TWOFLY_TEST_DELETEWAIT", "25000"}});
        a.Saw("test: status");
        a.Press("change:" + p.fresh);
        a.Saw("games location: ");
        a.Saw(kOver);
        a.Idle();
        a.Close();
        Check(Has(a.Log(), "games location: Call of Duty 2 Online is being deleted. Wait until that is done") && !There(p.fresh), "and the games do not move meanwhile", a.Log());
    }
    {
        Pc p("two");
        p.NoList();
        Put(p.user, kFifa);
        App& first = p.Start();
        first.Idle();
        const S log = p.Press("FIFA98.exe", {}, "delete: ");
        Check(Has(log, "delete: Another TwoFly window is open") && There(p.user + "\\FIFA98.exe"), "with another TwoFly window: refused", log);
        first.Close();
    }
}
CASE("delete: a file that is in use") {
    Pc p("a");
    Put(p.user, kRally);
    Put(p.user, kFifa);
    p.Look();
    Locked f(p.user + "\\DeathRally.bin.001");
    S log = p.Press("DeathRally.exe");
    Check(Has(log, "delete: Death Rally is not deleted. DeathRally.bin.001 cannot be deleted now. Another program still uses its files"), "a message that names it", log);
    p.Gone({}, "and nothing is deleted");
    f.Free();
    p.Press("DeathRally.exe");
    p.Gone(In("user\\TwoFly", kRally), "again: now all of it goes");
}
CASE("delete: a file in use, for the bin") {
    Pc p("a");
    p.NoList();
    Put(p.user, kThing);
    p.Look();
    Locked f(p.user + "\\Some Thing\\data\\level 1.pak");
    S log = p.Press("Thing.exe");
    f.Free();
    Check(Has(log, "level 1.pak cannot be deleted now"), "in a folder for the Recycle Bin: the same", log);
    p.Gone({}, "nothing is deleted (in use, bin)");
    const S hold = p.dir + "\\hold", helper = p.user + "\\Some Thing\\data\\tools\\helper.exe";
    Put(helper, StubExe());
    HANDLE g = RunStub(helper, hold);
    Until([&] { return !Read(p.user + "\\Some Thing\\data\\tools\\stub-args.txt").empty(); });
    p.Look();
    log = p.Press("Thing.exe");
    Check(Has(log, "delete: Thing is not deleted. "), "a program that runs from its folder", log);
    p.Gone({}, "nothing is deleted, not even a part");
    Finish(g, hold);
    Put(p.out + "\\stub.exe", StubExe());
    g = RunStub(p.out + "\\stub.exe", hold, p.user + "\\Some Thing\\data");
    Until([&] { return !Read(p.out + "\\stub-args.txt").empty(); });
    p.Look();
    log = p.Press("Thing.exe");
    Check(Has(log, "delete: Thing is not deleted. "), "a program that has its folder open: the same", log);
    p.Gone({}, "nothing is deleted (folder open)");
    Finish(g, hold);
}
CASE("delete: in use after all, halfway") {
    Pc p("a");
    Put(p.user, kRally);
    Put(p.user, kFifa);
    p.Look();
    const S log = p.Press("DeathRally.exe", {{"TWOFLY_TEST_FAILAT", "delete-fail"}}, "delete: Death Rally is deleted");
    Check(Rx(log, "question: Death Rally is not completely deleted\\. \\|  \\| DeathRally\\.\\S+ cannot be deleted now"), "in use after all, halfway: it says so", log);
    p.Gone(In("user\\TwoFly", kRally), "TRY AGAIN does the rest");
}
CASE("delete: read-only and hard links") {
    Pc p("a");
    Put(p.user, kRally);
    Put(p.user, kFifa);
    CreateHardLinkW(util::W(p.out + "\\second name.bin").c_str(), util::W(p.user + "\\DeathRally.bin").c_str(), nullptr);
    for (const auto& f : kRally) Mark(p.user + "\\" + f.first, FILE_ATTRIBUTE_READONLY);
    p.Look();
    p.Press("DeathRally.exe");
    p.Gone(In("user\\TwoFly", kRally), "read-only files go; the other name of a file stays as it was, read-only too");
}
CASE("delete: links to other folders") {
    {
        Pc p("a");
        Put(p.user, Cod2());
        Link(p.user + "\\CoD2 Online\\more", p.out);
        p.Look();
        p.Press("CoD2Online.exe");
        p.Gone(In("user\\TwoFly", Cod2(), {"CoD2 Online\\docs"}), "on the list: a junction in the folder stays, what it points to is untouched");
    }
    {
        Pc p("b");
        p.NoList();
        Put(p.user, kThing);
        Link(p.user + "\\Some Thing\\data\\more", p.out);
        p.Look();
        const S log = p.Press("Thing.exe");
        p.Gone(In("user\\TwoFly", kThing, {"Some Thing\\data\\more", "Some Thing\\data", "Some Thing"}), "to the Recycle Bin: the junction goes along, not what it points to");
        p.Look();
        FromBin(log);
        p.Gone({}, "also after the bin is emptied");
    }
    {
        Pc p("c");
        Put(p.out, Cod2());
        MakeDir(p.user);
        Link(p.user + "\\CoD2 Online", p.out + "\\CoD2 Online");
        p.Look();
        const S log = p.Press("CoD2Online.exe");
        Check(Has(log, "Its folder is a link to another place") && Question(log).empty(), "the folder itself is a junction: refused", log);
        p.Gone({}, "nothing changed");
    }
}
CASE("delete: changed since the question") {
    struct Way {
        const char *exe, *file, *what;
    };
    for (const Way& w : {Way{"DeathRally.exe", "DeathRally.bin", "DeathRally.bin is different or new: refused"}, Way{"DeathRally.exe", "DeathRally.bin.002", "DeathRally.bin.002 is different or new: refused"},
                         Way{"Thing.exe", "Some Thing\\save.txt", "save.txt is different or new: refused"}}) {
        Pc p(S("a") + Swap(w.file, "\\", "-"));
        Put(p.user, kRally);
        Put(p.user, kThing);
        App& a = p.Start({{"TWOFLY_TEST_DELETE", w.exe}, {"TWOFLY_TEST_DELETEWAIT", "15000"}});
        a.Saw("test: question");
        const S path = p.user + "\\" + w.file;
        Put(path, Read(path) + "x");
        p.Look();
        const bool ok = a.Saw("is not deleted\\. Its files have changed since you were asked");
        a.Close();
        Check(ok, w.what, a.Log());
        p.Gone({}, "nothing is deleted (" + S(w.file) + ")");
    }
}
static void Killed(const S& step, bool bin) {
    const S label = step + ", " + (bin ? "Recycle Bin" : "for good");
    Pc p("a");
    if (bin) p.NoList();
    for (const auto* f : {&kRally, &kFifa, &kForeign}) Put(p.user, *f);
    p.Look();
    App& a = p.Start({{"TWOFLY_TEST_DELETE", "DeathRally.exe"}, {"TWOFLY_TEST_FAILAT", "!" + step}});
    const int code = a.Ended();
    const bool whole = There(p.user + "\\DeathRally.exe");
    Check(code == 99 && whole == (step == "delete-begin") && There(p.user + "\\DeathRally.dat"), label + ": killed, " + (whole ? "the game is still whole" : "the exe went first"), a.Log());
    const S cards = p.Cards();
    if (whole) {
        Check(Count(cards, "^game\\|Death Rally\\|") == 1, label + ": the next start shows it, whole", cards);
        p.Gone({}, label + ": nothing is deleted");
    } else {
        Check(Count(cards, "^game\\|Death Rally\\|") == 0, label + ": no card for half a game", cards);
        p.Gone(In("user\\TwoFly", kRally), label + ": the next start does the rest");
    }
    Check(NoJob(p), label + ": and nothing is left to do");
    FromBin(p.Log());
}
SLOW_CASE("delete: killed, delete-begin") { Killed("delete-begin", false); }
CASE("delete: killed, delete-begin, bin") { Killed("delete-begin", true); }
CASE("delete: killed, delete-exe") { Killed("delete-exe", false); }
SLOW_CASE("delete: killed, delete-exe, bin") { Killed("delete-exe", true); }
CASE("delete: killed, delete-file") { Killed("delete-file", false); }
SLOW_CASE("delete: killed, delete-file, bin") { Killed("delete-file", true); }
CASE("delete: put back after a kill") {
    Pc p("a");
    Put(p.user, kRally);
    p.Start({{"TWOFLY_TEST_DELETE", "DeathRally.exe"}, {"TWOFLY_TEST_FAILAT", "!delete-exe"}}).Ended();
    Put(p.user, kRally);
    p.Look();
    const S cards = p.Cards();
    Check(Count(cards, "^game\\|Death Rally\\|") == 1, "the game was put back meanwhile: it stays", cards);
    p.Gone({}, "nothing is deleted");
}
CASE("delete: a file changes after a kill") {
    Pc p("a");
    Put(p.user, kRally);
    p.Start({{"TWOFLY_TEST_DELETE", "DeathRally.exe"}, {"TWOFLY_TEST_FAILAT", "!delete-exe"}}).Ended();
    Put(p.user + "\\DeathRally.dat", "new");
    p.Cards();
    Check(Read(p.user + "\\DeathRally.dat") == "new" && !There(p.user + "\\DeathRally.bin"), "that one stays, the rest goes", p.Log());
}
CASE("delete: the offer comes back") {
    Pc p("a");
    Put(p.user, Cod2());
    Put(p.user, kFifa);
    App& a = p.Start({{"TWOFLY_TEST_DELETE", "CoD2Online.exe"}});
    a.Saw("Online is deleted");
    a.Idle();
    const S cards = a.Shot();
    a.Close();
    Check(Count(cards, "^offer\\|call-of-duty-2\\|") == 1 && Count(cards, "^game\\|Call of Duty 2") == 0, "the card is gone and DOWNLOAD is there", cards);
    Check(!Has(a.Log(), "call-of-duty-2: asked for") && !There(p.user + "\\CoD2 Online"), "nothing is downloaded by itself", a.Log());
    App& b = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:call-of-duty-2"}});
    const bool ready = b.Saw("Call of Duty 2 Online is ready to play");
    b.Close();
    Check(ready && SameFiles(p.user, Cod2()), "a new download works, every file right", b.Log());
    const S log = p.Press("CoD2Online.exe");
    const auto left = Tree(p.user + "\\CoD2 Online");
    Check(left.size() == 1 && Has(left[0], "stub-args.txt|") && Tree(p.data + "\\downloads").empty(), "and can be deleted again (the stand-in for the game wrote a file of its own there, which stays)", log);
}
CASE("delete: a second copy") {
    Pc p("a");
    Put(p.user, Cod2());
    Put(p.games, Cod2());
    p.Look();
    p.Press("\\user\\TwoFly\\CoD2 Online");
    p.Gone(In("user\\TwoFly", Cod2(), {"CoD2 Online\\docs", "CoD2 Online"}), "only the copy of that card");
    const S cards = p.Cards();
    Check(Count(cards, "^game\\|Call of Duty 2") == 1 && Count(cards, "^offer\\|call-of-duty-2\\|") == 0, "the other one keeps its card", cards);
}

// ---------------------------------------------------------------- on a Mac

namespace {
struct Mac : Pc {
    explicit Mac(const S& name) : Pc(name) {
        Put(games, Cod2());
        Put(games, {{"My Game\\MyGame.exe", Bytes(900, 1)}});
        AppOf("Call of Duty 2.app", "call-of-duty-2", "CoD2 Online/CoD2Online.exe");
        AppOf("My Game.app", "my-game", "My Game/MyGame.exe");
        Put(top, {{"GamesMac\\Empty\\note.txt", Bytes(10, 1)}, {"GamesMac\\Runtime\\wine", Bytes(11, 2)}});
        MakeDir(dir + "\\mac");
        Alive();
        for (const auto& kv : Env{{"TWOFLY_MAC", "1"}, {"TWOFLY_MAC_DIR", dir + "\\mac"}, {"TWOFLY_GAMESMAC_DIR", dir + "\\bridge"}, {"TWOFLY_MAC_ARCH", "arm64"}, {"TWOFLY_MAC_OS", "27.2"}}) env[kv.first] = kv.second;
    }
    void AppOf(const S& name, const S& id, const S& exe) {
        Put(top + "\\GamesMac\\" + name + "\\Contents\\Resources\\twofly.json",
            "{ \"schema\": 1, \"type\": \"mac\", \"id\": \"" + id + "\", \"title\": \"T\", \"version\": \"1.0.0\", \"runtime\": { \"name\": \"mach9\", \"tag\": \"v0.8.1\", \"url\": \"https://github.com/athei/mach9/releases/download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz\", \"sha256\": \"8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25\", \"size\": 114815804, \"min_macos\": \"27.0\", \"arch\": \"arm64\", \"wine\": \"wine/bin/wine\" }, \"exe\": \"../../Games/" + exe + "\", \"args\": [], \"env\": {} }");
        Put(top + "\\GamesMac\\" + name + "\\Contents\\MacOS\\Launcher", Bytes(50, 1));
    }
    static Names OfApp(const S& name) {
        const S a = "app\\GamesMac\\" + name;
        return {a, a + "\\Contents", a + "\\Contents\\MacOS", a + "\\Contents\\MacOS\\Launcher", a + "\\Contents\\Resources", a + "\\Contents\\Resources\\twofly.json"};
    }
};
Names MacGone() { return In("app\\Games", Cod2(), {"CoD2 Online\\docs", "CoD2 Online"}) + Mac::OfApp("Call of Duty 2.app"); }
}  // namespace

CASE("delete: on a Mac") {
    Mac p("a");
    p.NoList();
    S cards = p.Cards();
    Check(Count(cards, "^card\\|") == 2 && Count(cards, "^trash\\|") == 0, "without a list: no trash can", cards);
    p.env["TWOFLY_TEST_LINK"] = List().Link();
    cards = p.Cards();
    Check(Count(cards, "^trash\\|") == 1 && Rx(cards, "trash\\|[^|]*CoD2Online\\.exe"), "with the list: only at the game that can be downloaded again", cards);
    p.Look();
    S log = p.Press("CoD2Online.exe");
    Check(Has(Question(log), "You can download it again here. | Is your games folder in OneDrive? Then the game also disappears there"), "the same question; TwoFly cannot see where the folder is, so it asks", log);
    p.Gone(MacGone(), "the game and its Mac app; the other apps, the runtime and the saves stay");
    log = p.Press("MyGame.exe", {}, "test: status");
    Check(Question(log).empty() && There(p.games + "\\My Game\\MyGame.exe"), "the other game cannot be deleted", log);
}
SLOW_CASE("delete: killed on a Mac") {
    Mac p("a");
    p.Look();
    p.Start({{"TWOFLY_TEST_DELETE", "CoD2Online.exe"}, {"TWOFLY_TEST_FAILAT", "!delete-file"}}).Ended();
    p.Cards();
    p.Gone(MacGone(), "killed halfway: the next start does the rest, the Mac app too");
}
SLOW_CASE("delete: where the folder of a Mac is") {
    struct At {
        const char *name, *where, *say;
    };
    const char cloud[] = "^This folder is in OneDrive: the game also disappears there, for everyone you share it with\\.$", shared[] = "^This folder is shared: the game also disappears there";
    auto asks = [](Mac& p, const Env& more) {
        const S log = p.Press("CoD2Online.exe", more);
        const S q = Question(log), again = "You can download it again here.";
        const size_t at = q.find(again);
        return at == S::npos ? S("no question") : q.substr(at + again.size()).substr(0, 3) == " | " ? q.substr(at + again.size() + 3) : q.substr(at + again.size());
    };
    for (const At& c : {At{"default", "", "^$"}, At{"cloud", "/Users/me/Library/CloudStorage/OneDrive-Personal/games/Games (the shared OneDrive/Windows games folder in /x)", cloud},
                        At{"share", "/Volumes/pc/games/Games (the shared OneDrive/Windows games folder in /Volumes/pc/games)", shared}, At{"home", "/Users/me/Games (next to TwoFly.app in /Users/me)", "^$"}}) {
        Mac p(c.name);
        Put(p.dir + "\\maclogs\\launcher.log", "2026-01-01 10:00:00 start: TwoFly.app 1, macOS 27\n2026-01-01 10:00:00 games folder: /old/OneDrive/Games (x)\n2026-01-02 10:00:00 start: TwoFly.app 1, macOS 27\n" +
                                                   (*c.where ? "2026-01-02 10:00:01 games folder: " + S(c.where) + "\n" : S()) + "2026-01-02 10:00:02 run\n");
        const S said = asks(p, {{"TWOFLY_MAC_LOGS", p.dir + "\\maclogs"}, {"TWOFLY_TEST_ANSWER", "no"}});
        Check(Rx(said.empty() ? "\n" : said, c.say), S("on the Mac: ") + (*c.where ? S(c.where).substr(0, S(c.where).find(" (")) : "nothing in launcher.log"), said);
    }
    // with a Mac app that can change the games location: the warning stays, until the player has picked a folder of his own
    for (const At& c : {At{"locshared", "/Volumes/pc/games/Games", shared}, At{"locown", "~/Mine", "^$"}}) {
        Mac p(c.name);
        Put(p.dir + "\\maclogs\\launcher.log", "2026-01-02 10:00:00 start: TwoFly.app 1, macOS 27\n2026-01-02 10:00:01 games folder: /Volumes/pc/games/Games (the shared OneDrive/Windows games folder in /Volumes/pc/games)\n");
        Put(p.dir + "\\mac\\location\\status.txt", "version=2\nupdated=" + std::to_string(time(nullptr) + 10) + "\npath=" + c.where + "\n" + (c.where[0] == '~' ? "own=yes\n" : "") + "state=ready\n");
        const S said = asks(p, {{"TWOFLY_MAC_LOGS", p.dir + "\\maclogs"}, {"TWOFLY_TEST_ANSWER", "no"}, {"TWOFLY_MAC_LOCATION", "2"}});
        Check(Rx(said.empty() ? "\n" : said, c.say), S("on a Mac with a games location: ") + c.where, said);
    }
}
SLOW_CASE("delete: again on a Mac") {
    {
        Mac p("a");
        p.Press("CoD2Online.exe");
        App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:call-of-duty-2"}});
        const bool ok = a.Saw("call-of-duty-2 .*in place");
        a.Close();
        Check(ok && There(p.games + "\\CoD2 Online\\CoD2Online.exe"), "a new download works", a.Log());
    }
    {  // Call of Duty 4: no .bin parts, and a dot in the name of its files
        Mac p("b");
        Put(p.games, kCod4);
        p.AppOf("Call of Duty 4.app", "call-of-duty-4", "CoD4 MW Online/CoD4 MW 1.7.exe");
        p.Look();
        p.Press("CoD4 MW 1.7.exe");
        p.Gone(In("app\\Games", kCod4, {"CoD4 MW Online"}) + Mac::OfApp("Call of Duty 4.app"), "Call of Duty 4 and its Mac app; Call of Duty 2 and its app stay");
        App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:call-of-duty-4"}});
        const bool ok = a.Saw("call-of-duty-4 .*in place");
        a.Close();
        Check(ok && SameFiles(p.games, kCod4), "a new download of it works", a.Log());
    }
}
