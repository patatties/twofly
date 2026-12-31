// The Games location (src/location.cpp): SETTINGS, the question, and moving the games. Another disk needs admin rights to make, so
// TWOFLY_TEST_MOVECOPY=1 takes the route of another disk (copy, check, delete) on this one.
#include <algorithm>
#include <map>

#include "harness.h"

#include "../src/util.h"

using namespace t;

namespace {

using Units = std::map<S, Files>;  // what moves together
Units& All() {
    static Units u = {{"CoD2 Online", {{"CoD2 Online\\CoD2Online.exe", StubExe()}, {"CoD2 Online\\CoD2Online.bin", Bytes(500017, 1)}, {"CoD2 Online\\CoD2Online.bin.001", Bytes(70000, 2)}, {"CoD2 Online\\docs\\read me.txt", Bytes(300, 3)}}},
                      {"GTA2", {{"GTA2\\GTA2.exe", Bytes(400000, 4)}, {"GTA2\\empty.dat", ""}}},
                      {"DeathRally", {{"DeathRally.exe", Bytes(90000, 5)}, {"DeathRally.bin", Bytes(250005, 6)}, {"DeathRally.bin.001", Bytes(5000, 7)}, {"DeathRally.dat", Bytes(6000, 8)}}},
                      {"Thing", {{"Some Thing\\Thing.exe", Bytes(40000, 9)}, {"Some Thing\\data\\level 1.pak", Bytes(50000, 10)}}}};
    return u;
}
const Files kForeign = {{"notes.txt", Bytes(100, 11)}, {"Photos\\holiday.jpg", Bytes(200, 12)}, {"other.dat", Bytes(300, 13)}};
using Names = std::vector<S>;
const Names kAll = {"CoD2 Online", "GTA2", "DeathRally", "Thing"};
const Env kCopy = {{"TWOFLY_TEST_MOVECOPY", "1"}};
const Env kSlow = {{"TWOFLY_TEST_MOVECOPY", "1"}, {"TWOFLY_TEST_MOVERATE", "40"}};  // 4 KB at a time
Env operator+(Env a, const Env& b) {
    for (const auto& kv : b) a[kv.first] = kv.second;
    return a;
}
const char kOver[] = "move: over|games location: ";

struct Pc : Lab {
    S old = user, beside = games, to = fresh, pc, where;
    explicit Pc(const S& name) : Lab(name) {
        wchar_t b[64];
        DWORD n = 64;
        GetComputerNameW(b, &n);
        pc = util::N(b);
        env["TWOFLY_TAB"] = "settings";
        env["TWOFLY_TEST_ANSWER"] = "yes";
    }
    void PutGames(const S& at, const Names& names = kAll) {
        for (const auto& n : names) Put(at, All()[n]);
    }
    bool AllIn(const S& at, const Names& names = kAll) {
        return std::all_of(names.begin(), names.end(), [&](const S& n) { return SameFiles(at, All()[n]); });
    }
    bool NoneIn(const S& at, const Names& names = kAll) {
        return std::all_of(names.begin(), names.end(), [&](const S& n) { return NoneOf(at, All()[n]); });
    }
    bool Safe() {  // every game is complete in at least one of the two; where says in which
        bool ok = true;
        where.clear();
        for (const auto& n : kAll) {
            const bool x = SameFiles(old, All()[n]), y = SameFiles(to, All()[n]);
            where += n + "=" + (x && y ? "both " : x ? "old " : y ? "new " : "NOWHERE ");
            ok = ok && (x || y);
        }
        return ok;
    }
    bool Clean() {  // no temporary files, no saved move
        for (const auto& l : Tree(dir)) {
            const S name = l.substr(0, l.find('|')), leaf = name.substr(name.rfind('\\') + 1);
            if (!Has(l, "|dir") && (Rx(leaf, "\\.tmp$") || leaf.compare(0, 5, "move-") == 0)) return Say("     left: " + name), false;
        }
        return true;
    }
    bool Done(const S& from) { return AllIn(to) && NoneIn(from) && Clean(); }
    S Place() { return Section("location"); }
    S Change(const S& target, const Env& more = {}, const S& until = kOver) {  // presses CHANGE, picks target; the log of that
        App& a = Start(Env{{"TWOFLY_TEST_MOVE", "change:" + target}} + more);
        a.Saw(until);
        a.Idle();
        a.Close();
        return a.Log();
    }
    S Settings(const Env& more = {}, const S& re = "") {
        const S t = Cards(more, re);
        return t.substr(0, t.find_last_not_of("\r\n") + 1);
    }
    S GamesTab(const Env& more = {}, const S& re = "") { return Cards(Env{{"TWOFLY_TAB", "games"}, {"TWOFLY_TEST_MOVE", "none"}} + more, re); }
    App& Slow(const Env& more = {}) {  // a move that goes on
        App& a = Start(Env{{"TWOFLY_TEST_MOVE", "change:" + to}} + kSlow + more);
        a.Saw("move: the location becomes");
        return a;
    }
};
S Asked(const S& log) { return Group(log, "test: question: (.*)"); }

}  // namespace

CASE("location: the default") {
    Pc p("a");
    p.PutGames(p.old);
    const S t = p.Settings();
    Check(t == "location|" + p.old + "|||", "SETTINGS shows the folder TwoFly in the user folder", t);
    Check(p.Place().empty(), "nothing about it in twofly.ini");
    Check(p.AllIn(p.old), "and nothing moved");
    const S log = p.Change(p.to, {{"TWOFLY_TEST_ANSWER", "no"}});
    Check(Has(log, "games location: Nothing was changed"), "the question, answered with No: nothing changes", log);
    Check(p.AllIn(p.old) && !There(p.to) && p.Place().empty(), "no folder made, no game moved, nothing saved");
}
CASE("location: the same disk") {
    Pc p("a");
    p.PutGames(p.old);
    Put(p.old, kForeign);
    MakeDir(p.to);
    CreateHardLinkW(util::W(p.dir + "\\linked.exe").c_str(), util::W(p.old + "\\GTA2\\GTA2.exe").c_str(), nullptr);
    S log = p.Change(p.to);
    Check(Rx(Asked(log), "^Keep your games here\\? \\| " + Esc(p.to) + " \\| 4 games \\(\\d+ MB\\) move there from " + Esc(p.old)), "the question: how many, how big, from where, to where", log);
    Check(p.AllIn(p.to) && p.NoneIn(p.old), "all four games are in the new place, whole");
    int files = 0;
    for (const auto& l : Tree(p.to)) files += !Has(l, "|dir");
    Check(SameFiles(p.old, kForeign) && files == 12, "files that are no game stay where they were");
    HANDLE h = CreateFileW(util::W(p.to + "\\GTA2\\GTA2.exe").c_str(), 0, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    BY_HANDLE_FILE_INFORMATION bi{};
    GetFileInformationByHandle(h, &bi);
    CloseHandle(h);
    Check(Read(p.dir + "\\linked.exe") == All()["GTA2"][0].second && bi.nNumberOfLinks == 2, "moved in one step: a second name of a file is still the same file");
    Check(p.Clean(), "no temporary files left");
    Check(Has(p.Place(), "=" + p.to) && !Has(p.Place(), ".old="), "the new place is saved, the old one is not looked at any more", p.Place());
    const S cards = p.GamesTab();
    Check(Count(cards, "^game\\|") == 4, "the next start shows the four games", cards);
    const S t = p.Settings();
    Check(t == "location|" + p.to + "|||", "and the new place on SETTINGS", t);
    p.Change(p.dir + "\\back");
    Check(p.AllIn(p.dir + "\\back") && !There(p.to), "and once more: the folder that is empty now is gone");
    p.Change(p.old);
    Check(p.AllIn(p.old) && !Rx(p.Place(), "=."), "back to the first place: nothing in twofly.ini", p.Place());
}
CASE("location: a folder that is not empty") {
    Pc p("a");
    p.PutGames(p.old, {"GTA2"});
    Put(p.to, kForeign);
    S log = p.Change(p.to);
    Check(p.AllIn(p.to + "\\TwoFly", {"GTA2"}) && SameFiles(p.to, kForeign), "the games get their own folder TwoFly in it");
    Check(Rx(Asked(log), "^[^|]*\\| " + Esc(p.to + "\\TwoFly")), "and the question says so", log);
    log = p.Change(p.to + "\\TwoFly");
    Check(Has(log, "That is your games location already"), "that same folder again: nothing to do", log);
}
CASE("location: another disk") {
    Pc p("a");
    p.PutGames(p.old);
    Put(p.old, kForeign);
    SetFileAttributesW(util::W(p.old + "\\DeathRally.dat").c_str(), FILE_ATTRIBUTE_READONLY);
    auto written = [](const S& f) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        GetFileAttributesExW(util::W(f).c_str(), GetFileExInfoStandard, &a);
        return std::make_pair(a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime);
    };
    HANDLE h = CreateFileW(util::W(p.old + "\\GTA2\\GTA2.exe").c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    const FILETIME ft{0x12345678, 0x01D00000};
    SetFileTime(h, nullptr, nullptr, &ft);
    CloseHandle(h);
    const auto time = written(p.old + "\\GTA2\\GTA2.exe");
    p.Change(p.to, kCopy);
    Check(p.AllIn(p.to) && p.NoneIn(p.old), "copied, checked and then gone from the old place");
    Check(SameFiles(p.old, kForeign) && p.Clean(), "files that are no game stay, no temporary files");
    Check((GetFileAttributesW(util::W(p.to + "\\DeathRally.dat").c_str()) & FILE_ATTRIBUTE_READONLY) && time.first == 0x01D00000 && written(p.to + "\\GTA2\\GTA2.exe") == time, "read-only and the dates come along");
}
static void Killed(const S& step, bool copy, int most = 3) {  // killed there again and again (in the same file it gets no further)
    const S label = step + ", " + (copy ? "another disk" : "the same disk");
    Pc p("a");
    p.PutGames(p.old);
    int times = 0, bad = 0;
    S seen;
    const Env how = copy ? kCopy : Env();
    App* a = &p.Start(Env{{"TWOFLY_TEST_MOVE", "change:" + p.to}, {"TWOFLY_TEST_FAILAT", "!" + step}} + how);
    while (times < most) {
        Until([&] { return !a->Running() || Rx(a->Log(), kOver); });
        if (a->Ended(0) != 99) break;
        ++times;
        bad += !p.Safe();
        seen += p.where + "\n";
        a = &p.Start((times < most ? Env{{"TWOFLY_TEST_FAILAT", "!" + step}} : Env()) + how);
    }
    const bool over = a->Saw("move: over: ");
    a->Idle();
    a->Close();
    Check(times > 0 && !bad, label + ": killed " + std::to_string(times) + " times, every game whole in at least one place each time", seen);
    Check(over && p.Done(p.old), label + ": goes on by itself and finishes", p.Log());
}
SLOW_CASE("location: killed, move-renamed") { Killed("move-renamed", false); }
CASE("location: killed, move-copying") { Killed("move-copying", true); }
SLOW_CASE("location: killed, move-copied") { Killed("move-copied", true); }
SLOW_CASE("location: killed, move-naming") { Killed("move-naming", true); }
SLOW_CASE("location: killed, move-named") { Killed("move-named", true); }
CASE("location: killed, move-deleting") { Killed("move-deleting", true); }
SLOW_CASE("location: killed, move-deleted") { Killed("move-deleted", true); }
SLOW_CASE("location: killed, move-copied, same disk") { Killed("move-copied", false); }
SLOW_CASE("location: killed, move-deleting, same disk") { Killed("move-deleting", false); }
SLOW_CASE("location: killed 14 times, move-copying") { Killed("move-copying", true, 14); }
SLOW_CASE("location: killed 14 times, move-copied") { Killed("move-copied", true, 14); }
SLOW_CASE("location: killed 14 times, move-naming") { Killed("move-naming", true, 14); }
SLOW_CASE("location: killed 14 times, move-deleting") { Killed("move-deleting", true, 14); }
SLOW_CASE("location: killed 14 times, move-copied, same disk") { Killed("move-copied", false, 14); }
SLOW_CASE("location: killed at any moment") {
    Pc p("a");
    p.PutGames(p.old);
    int times = 0, bad = 0;
    unsigned r = GetTickCount();
    Say("     seed " + std::to_string(r));
    App* a = &p.Slow();
    // From here on the move is written down. Killed before that there is no move: every game is where it was, and nothing goes on.
    const bool begun = Until([&] { const auto all = Tree(p.data); return std::any_of(all.begin(), all.end(), [](const S& l) { return l.compare(0, 5, "move-") == 0 && Has(l, ".job|"); }); });
    Check(begun, "the move is written down", p.Log());
    while (times < 12 && !Has(p.Log(), "move: over: ")) {
        r = r * 1103515245 + 12345;
        Sleep(10 + (r >> 16) % 90);
        a->Kill();
        ++times;
        if (!p.Safe()) ++bad, Say("     " + p.where);
        a = &p.Start(kSlow);
        a->Saw("move: (going on|over)|games folder");
    }
    Check((Has(p.Log(), "move: over: ") || a->Saw("move: over: ")) && !bad && times > 2, "killed " + std::to_string(times) + " times at random: every game whole in at least one place each time", p.Log());
    a->Idle();
    a->Close();
    Check(p.Done(p.old), "and all is well in the end", p.Log());
}
SLOW_CASE("location: closed during the move") {
    for (const int percent : {5, 20, 30}) {  // in a file, in the next one, near the end of the first game
        Pc p("a" + std::to_string(percent));
        p.PutGames(p.old);
        App& a = p.Slow();
        Until([&] { return a.Percent() >= percent; });
        const ULONGLONG t = GetTickCount64();
        a.Close();
        const S n = " (" + std::to_string(percent) + "%)";
        Check(GetTickCount64() - t < 5000 && Has(a.Log(), "TwoFly closes, the next start goes on"), "TwoFly closes at once" + n, a.Log());
        Check(p.Safe(), "every game is whole" + n, p.where);
        App& b = p.Start();
        Check(b.Saw("move: going on: ") && b.Saw("move: over: "), "the next start goes on" + n, b.Log());
        b.Idle();
        b.Close();
        Check(p.Done(p.old), "and finishes, here as on one disk" + n, b.Log());
    }
}
CASE("location: CANCEL") {
    {
        Pc p("a");
        p.PutGames(p.old);
        const S log = p.Change(p.to + ";cancel@60", kSlow);
        Check(Rx(log, "Stopped\\. \\d games? moved\\."), "CANCEL on the way: says how many moved", log);
        Check(p.Safe() && Has(p.where, "=new") && Has(p.where, "=old") && !Has(p.where, "=both"), "what had moved stays moved, the one under way is put back", p.where);
        Check(p.Clean() && Has(p.Place(), ".old="), "no half files; both places are known", p.Place());
        const S cards = p.GamesTab();
        Check(Count(cards, "^game\\|") == 4, "GAMES shows the games of both places", cards);
        App& a = p.Start();
        a.Idle();
        const S t = a.Shot();
        Check(Rx(t, "\\|\\d games? (is|are) still in .*\\|Move them here"), "SETTINGS offers to move the rest", t);
        a.Press("rest");
        a.Saw("move: over");
        a.Idle();
        a.Close();
        Check(p.AllIn(p.to) && p.NoneIn(p.old) && !Has(p.Place(), ".old="), "and does", a.Log());
    }
    Pc p("b");
    p.PutGames(p.old);
    const S log = p.Change(p.to + ";cancel@1", kSlow);
    Check(Has(log, "Nothing was moved") && p.AllIn(p.old) && !There(p.to) && p.Place().empty(), "CANCEL in the first game: all as it was", log);
}
CASE("location: a copy that is damaged, a file that changes") {
    {
        Pc p("a");
        p.PutGames(p.old);
        const S log = p.Change(p.to, kCopy + Env{{"TFT_DAMAGE", "1"}});
        Check(Has(log, "does not arrive undamaged on that disk") && p.AllIn(p.old), "a copy that is not what was written: it says so, the games stay whole where they were", log);
    }
    Pc p("b");
    p.PutGames(p.old, {"GTA2"});
    p.Start(Env{{"TWOFLY_TEST_MOVE", "change:" + p.to}, {"TWOFLY_TEST_FAILAT", "!move-named"}} + kCopy).Ended();
    const S file = p.old + "\\GTA2\\empty.dat";
    Put(file, "new");
    App& a = p.Start();
    a.Saw("move: over: ");
    a.Idle();
    a.Close();
    Check(Read(file) == "new" && Has(p.Log(), "stays: it is not what was moved") && !There(p.old + "\\GTA2\\GTA2.exe") && p.AllIn(p.to, {"GTA2"}), "killed after the copy, then a file in the old place changes: that one stays", p.Log());
}
CASE("location: the disk is full") {
    {
        Pc p("a");
        p.PutGames(p.old);
        const S log = p.Change(p.to, kCopy + Env{{"TWOFLY_TEST_FREE", std::to_string(50 << 20)}});
        Check(Rx(log, "games location: Not enough free space there: \\d+ MB needed, 50 MB free") && Asked(log).empty(), "too little space: said before anything starts", log);
        Check(p.AllIn(p.old) && !There(p.to) && p.Place().empty(), "nothing changed");
    }
    Pc p("b");
    p.PutGames(p.old);
    const S log = p.Change(p.to, kCopy + Env{{"TWOFLY_TEST_MOVEFULL", "800000"}});
    Check(Has(log, "games location: The disk is full"), "full during the move: a clear message", log);
    Check(p.Safe() && !Has(p.where, "=both") && p.Clean(), "every game whole in one place, no half files", p.where);
}
CASE("location: folders that cannot be used") {
    Pc p("a");
    p.PutGames(p.old);
    const S locked = p.dir + "\\locked", cloud = p.dir + "\\cloud";
    MakeDir(locked);
    MakeDir(cloud + "\\Empty");
    if (Icacls("\"" + locked + "\" /deny \"" + Get("USERNAME") + ":(OI)(CI)(W)\"")) Check(false, "icacls");
    const Env refused = {{locked, "does not let TwoFly write there"}, {p.old + "\\Inside", "is inside .* where your games are now"}, {p.tree + "\\user", "That is your games location already"},
                         {"\\\\localhost\\share\\games", "network folder"}, {Get("ProgramW6432") + "\\Games", "belongs to Windows"}, {Get("ProgramFiles") + "\\Games", "belongs to Windows"}, {Get("SystemRoot") + "\\Temp\\Games", "belongs to Windows"},
                         {"Q:\\Games", "That disk is not there"}, {cloud + "\\Empty", "is synced \\(OneDrive\\)"}};
    App& a = p.Start({{"OneDrive", cloud}});
    a.Idle();
    for (const auto& r : refused) {
        a.from = p.Log().size();
        a.Press("change:" + r.first);
        a.Saw("games location: ");
        a.Idle();
        Check(Rx(a.Log(), "games location: .*" + r.second) && Asked(a.Log()).empty() && p.AllIn(p.old) && p.Place().empty(), Swap(r.first, p.dir, "...") + ": " + r.second, a.Log());
    }
    a.Close();
    Icacls("\"" + locked + "\" /reset");
    {
        Pc q("b");
        q.PutGames(q.dir + "\\TwoFly\\Mine", {"GTA2"});
        PutWide(q.data + "\\twofly.ini", "[location]\r\n" + q.pc + "=" + q.dir + "\\TwoFly\\Mine\r\n");
        const S log = q.Change(q.dir + "\\TwoFly");
        Check(Has(log, "Your games are in a folder inside that one now") && Asked(log).empty() && q.AllIn(q.dir + "\\TwoFly\\Mine", {"GTA2"}), "the folder that the location is in", log);
    }
    Sparse(p.old + "\\GTA2\\big.bin", 4300ull << 20);
    const S log = p.Change(p.to, kCopy + Env{{"TWOFLY_TEST_FAT32", "1"}, {"TWOFLY_TEST_FREE", "94371840000"}});
    Check(Has(log, "FAT32, which cannot hold files over 4 GB") && Asked(log).empty(), "FAT32 and a file over 4 GB", log);
}
CASE("location: a file is there already") {
    {
        Pc p("a");
        p.to = p.dir + "\\TwoFly";
        p.PutGames(p.old);
        p.PutGames(p.to, {"GTA2"});
        Put(p.to, {{"DeathRally.dat", All()["DeathRally"][3].second}});
        const S log = p.Change(p.to);
        Check(Has(log, "4 games moved") && p.AllIn(p.to) && p.NoneIn(p.old), "the same file: counts as moved", log);
    }
    for (const bool copy : {true, false}) {
        Pc p(copy ? "b" : "c");
        const S label = copy ? " (another disk)" : " (the same disk)", mine = Bytes(1234, 77);
        p.to = p.dir + "\\TwoFly";
        p.PutGames(p.old);
        Put(p.to, {{"GTA2\\GTA2.exe", mine}, {"DeathRally.bin", mine}});
        const S log = p.Change(p.to, copy ? kCopy : Env());
        Check(Rx(log, "did not move\\. .* is in the new place already, and it is another file"), "another file: that game stays, with a clear message" + label, log);
        Check(Read(p.to + "\\GTA2\\GTA2.exe") == mine && Read(p.to + "\\DeathRally.bin") == mine, "nothing is overwritten" + label);
        Check(p.AllIn(p.to, {"CoD2 Online", "Thing"}) && p.AllIn(p.old, {"GTA2", "DeathRally"}) && !There(p.to + "\\DeathRally.exe") && p.Clean(), "the other games moved, these two are whole in the old place" + label);
    }
}
CASE("location: the Games folder next to TwoFly") {
    const Names rest = {"CoD2 Online", "DeathRally", "Thing"};
    for (const S answer : {"no", "yes-", "yes+", "yes"}) {
        Pc p(answer);
        p.PutGames(p.old, {"GTA2"});
        p.PutGames(p.beside, rest);
        Put(p.beside, kForeign);
        const S log = p.Change(p.to, {{"TWOFLY_TEST_ANSWER", answer}});
        Check(Rx(log, "\\[x\\] Also move the 3 games \\(\\d+ MB\\) from ") && !Has(log, "gone from OneDrive"), answer + ": the question asks about them", log);
        if (answer == "no") Check(p.AllIn(p.old, {"GTA2"}) && p.AllIn(p.beside, rest) && !There(p.to), "No: nothing moves");
        else if (answer == "yes-") Check(p.AllIn(p.to, {"GTA2"}) && p.AllIn(p.beside, rest), "not ticked: only the games of the location move");
        else Check(p.AllIn(p.to) && p.NoneIn(p.beside) && SameFiles(p.beside, kForeign), "they move too, other files stay (" + answer + ")");
    }
}
CASE("location: out of OneDrive") {
    for (const S answer : {"no", "yes", "yes+"}) {
        Pc p(answer);
        p.PutGames(p.beside);
        Put(p.beside, kForeign);
        const S log = p.Change(p.to, {{"TWOFLY_TEST_ANSWER", answer}, {"OneDrive", p.top}});
        Check(Has(log, "[ ] Also move the 4 games") && Has(log, "After the move these games are gone from OneDrive, also for everyone you share the folder with"), answer + ": not ticked by itself, and it says what happens", log);
        if (answer != "yes+") {
            Check(p.AllIn(p.beside) && p.NoneIn(p.to), "they stay (" + answer + ")");
            continue;
        }
        Check(p.AllIn(p.to) && p.NoneIn(p.beside) && SameFiles(p.beside, kForeign), "ticked: they are out of OneDrive");
        Check(p.Clean() && !Has(log, "no second name"), "copied, not renamed: a file that is renamed stays a OneDrive file", log);
    }
    Pc p("only");
    p.PutGames(p.beside);
    const S log = p.Change(p.old, {{"OneDrive", p.top}});
    Check(Has(Asked(log), "Move your games here?") && p.AllIn(p.old) && p.NoneIn(p.beside), "picking the location itself: the way to bring them in later", log);
}
CASE("location: a game that is open") {
    {
        Pc p("a");
        p.PutGames(p.old);
        const HANDLE g = RunStub(p.old + "\\CoD2 Online\\CoD2Online.exe", p.dir + "\\hold");
        const S log = p.Change(p.to);
        Check(Has(log, "games location: Call of Duty 2 Online is still open. Close it first") && Asked(log).empty(), "refused before the question", log);
        Check(p.AllIn(p.old) && !There(p.to), "nothing moved");
        Finish(g, p.dir + "\\hold");
    }
    All()["Thing"][0].second = StubExe();
    Pc p("b");
    p.PutGames(p.old);
    App& a = p.Slow();
    const HANDLE g = RunStub(p.old + "\\Some Thing\\Thing.exe", p.dir + "\\hold");
    const S t = a.ShotWhen("[Ww]aiting until ");
    Check(Has(t, "Thing is closed") && p.NoneIn(p.to, {"Thing"}) && p.AllIn(p.to, {"CoD2 Online", "GTA2", "DeathRally"}) && !Has(a.Log(), "move: over"), "opened during the move: it waits until the game is closed", t + a.Log());
    App& second = p.Start(kSlow);
    const S other = second.ShotWhen("Another TwoFly");
    Check(Has(other, "Another TwoFly window is moving your games"), "two windows: the second leaves it to the first", other);
    second.Close();
    Finish(g, p.dir + "\\hold");
    Check(a.Saw("move: over: 4 of 4"), "and then moves it", a.Log());
    a.Idle();
    a.Close();
    Check(p.Done(p.old), "all moved");
}

// ---------------------------------------------------------------- with downloads

namespace {
struct Dl : Pc {
    Server& s = *new Server;
    S flatout = Bytes(12 * kChunk + 99, 20);
    explicit Dl(const S& name) : Pc(name) {
        Publish(s, {MakeOffer(s, "flatout-2", "FlatOut 2", "1.0", {{"FlatOut 2 Online.exe", flatout}}), MakeOffer(s, "swat-4", "SWAT 4", "1.0", {{"SWAT 4\\SWAT4.exe", Bytes(5000, 21)}}),
                    MakeOffer(s, "call-of-duty-4", "Call of Duty 4", "1.0", {{"CoD4 MW Online\\CoD4 MW 1.7.exe", Bytes(12 * kChunk, 22)}})});
        PutWide(data + "\\twofly.ini", "[downloads]\r\nlink=" + s.Link() + "\r\n");
    }
    App& Halfway(const S& id, int chunks, const Env& more = {}) {
        s.Hold(chunks);
        App& a = Start(Env{{"TWOFLY_TEST_DOWNLOAD", "get:" + id}} + more);
        WaitChunks(chunks);
        return a;
    }
    bool Right() { return Read(to + "\\FlatOut 2\\FlatOut 2 Online.exe") == flatout; }
};
}  // namespace

CASE("location: a download that is not finished") {
    for (const bool copy : {false, true}) {
        const S label = copy ? " (another disk)" : " (the same disk)";
        Dl p(copy ? "b" : "a");
        p.PutGames(p.old);
        p.Halfway("flatout-2", 3).Kill();
        p.s.Down(true);
        const S log = p.Change(p.to, copy ? kCopy : Env(), "move: over");
        Check(Has(Asked(log), "1 unfinished download goes along") && p.AllIn(p.to), "the question says that it goes along" + label, log);
        Check(There(p.to + "\\FlatOut 2\\FlatOut 2 Online.exe.twofly.tmp") && !There(p.old), "it does, and nothing is left behind" + label);
        p.s.Hold(-1);
        p.s.Down(false);
        p.s.Forget();
        App& a = p.Start({{"TWOFLY_TEST_DOWNLOAD", "get:swat-4"}});
        Check(a.Saw("FlatOut 2 Online is ready to play") && p.Right(), "goes on in the new place and finishes, SHA-256 right" + label, a.Log());
        Check(a.Saw("swat-4 .*in place") && There(p.to + "\\SWAT 4\\SWAT4.exe") && !There(p.old), "a new download goes to the new place" + label, a.Log());
        a.Close();
        const int got = (int)p.s.Requests("^200 /c/").size();
        Check(got == 13 - 3 + 1, "what was there already is not fetched again (" + std::to_string(got) + " of 14 pieces)" + label);
    }
}
CASE("location: during a download") {
    Dl p("a");
    p.PutGames(p.old);
    App& a = p.Halfway("flatout-2", 3, kCopy);
    a.Press("change:" + p.to);
    a.Saw("move: the location becomes");
    Sleep(100);  // the move stops the download first; that waits for what is under way
    p.s.Hold(-1);
    Check(a.Saw("flatout-2: goes on in ") && a.Saw("move: over: ") && a.Saw("FlatOut 2 Online is ready to play"), "pressed during a download: that waits, goes along and finishes", a.Log());
    a.Idle();
    a.Close();
    Check(p.Right() && p.AllIn(p.to) && !There(p.old), "SHA-256 right, nothing left behind");
}
CASE("location: an update and a mod in the new place") {
    Pc p("a");
    p.PutGames(p.old);
    Put(p.saves + "\\CoD2-Online\\mod-version.txt", "0.2.5");
    Put(p.data + "\\mods\\cod4-0000000000000001\\manifest.txt", "twofly-mod 1\nid\tcod4\nfolder\t" + p.old + "\\Some Thing\\data\nend\n");
    p.Change(p.to);
    Names m;
    for (const auto& l : Tree(p.data + "\\mods"))
        if (Has(l, "manifest.txt|")) m.push_back(l.substr(0, l.find('|')));
    Check(m.size() == 1 && Has(Read(p.data + "\\mods\\" + m[0]), "folder\t" + p.to + "\\Some Thing\\data\n") && !Has(m[0], "cod4-0000000000000001"), "the record of INSTALL MOD goes along");
    App& a = p.Start({{"TWOFLY_TEST_UPDATEGAME", "cod2"}});
    Check(a.Saw("update.*--update-only exit 0") && There(p.to + "\\CoD2 Online\\stub-args.txt"), "UPDATE works in the new place", a.Log());
    a.Idle();
    a.from = p.Log().size();
    Put(p.to, {{"Another\\Another.exe", Bytes(2000, 30)}});
    Check(a.Saw("(new|added).*Another\\.exe"), "the new place is watched: a game that is added appears", a.Log());
    a.Close();
}
CASE("location: left out on purpose") {
    Pc p("a");
    p.PutGames(p.old, {"GTA2"});
    const Files out = {{"Velvet Table\\Velvet Table.exe", Bytes(900, 40)}, {"PKR\\PKR.exe", Bytes(901, 41)}, {"PKR\\resources\\elevate.exe", Bytes(902, 42)}, {"PKR.exe", Bytes(903, 43)}, {"VelvetTable-0.6.0.exe", Bytes(904, 44)}};
    Put(p.old, out);
    Put(p.beside, out);
    const S cards = p.GamesTab();
    Check(Count(cards, "^game\\|") == 1 && Rx(cards, "^game\\|GTA2 Online"), "PKR and Velvet Table have no card, not as an unknown game either", cards);
    const S log = p.Change(p.to, {{"TWOFLY_TEST_ANSWER", "yes+"}});
    Check(Has(log, "1 game (") && !Has(log, "Also move") && p.AllIn(p.to, {"GTA2"}) && Tree(p.to).size() == 3, "the move takes only the other game along", log);
    Check(SameFiles(p.old, out) && SameFiles(p.beside, out), "their files stay where they are, untouched");
}
CASE("location: its disk is away") {
    Pc p("a");
    p.PutGames(p.old);
    PutWide(p.data + "\\twofly.ini", "[location]\r\n" + p.pc + "=Q:\\Games\r\n");
    const S t = p.Settings();
    Check(Has(t, "location|Q:\\Games||This folder is not there now. Is its disk connected?"), "SETTINGS says so", t);
    Check(Has(p.Place(), "Q:\\Games") && p.AllIn(p.old), "and nothing is forgotten");
}

// ---------------------------------------------------------------- on a Mac: the helper of the Mac app moves them

namespace {
struct Mac : Dl {
    S bridge = dir + "\\mac\\location";
    explicit Mac(const S& name) : Dl(name) {
        PutGames(beside, {"CoD2 Online"});
        Put(beside, kForeign);
        MakeDir(bridge);
        env["TWOFLY_MAC"] = "1";
        env["TWOFLY_MAC_DIR"] = dir + "\\mac";
        env["TWOFLY_MAC_LOCATION"] = "2";
        env["TWOFLY_TEST_LINK"] = "";
        env["TWOFLY_TEST_ANSWER"] = "";
    }
    void Say(const S& lines) {
        Put(bridge + "\\status.new", "version=2\nupdated=" + std::to_string((long long)time(nullptr)) + "\n" + lines);
        Until([&] { return MoveFileExW(util::W(bridge + "\\status.new").c_str(), util::W(bridge + "\\status.txt").c_str(), MOVEFILE_REPLACE_EXISTING) != 0; });
    }
    Names Requests() {
        Names out;
        for (const auto& l : Tree(bridge + "\\requests"))
            if (Has(l, ".req|")) out.push_back(Read(bridge + "\\requests\\" + l.substr(0, l.find('|'))));
        return out;
    }
    S Request(const S& action, int ms = 15000) {
        S r;
        Until([&] {
            for (const auto& x : Requests())
                if (Has(x, "\naction=" + action + "\n")) r = x;
            return !r.empty();
        }, ms);
        return r;
    }
};
const S kReady = "state=ready\npath=~/Games/TwoFly\n", kPath = "path=~/Games/TwoFly\n";
const S kMoving = "state=moving\n" + kPath + "to=/Volumes/Disk/TwoFly\npercent=42\ngame=Call of Duty 2\nnumber=1\ncount=1\n";
}  // namespace

SLOW_CASE("location: on a Mac, SETTINGS") {
    Mac p("a");
    for (const S flag : {"", "1"}) {  // no switch, or the one that no Mac app ever set: an older Mac app with this exe in it
        p.Say(kReady);
        const S t = p.Settings({{"TWOFLY_MAC_LOCATION", flag}});
        Check(p.Requests().empty() && t == "location||||", "without a helper that can do it ('" + flag + "'): no Games location, no button", t);
    }
    Drop(p.bridge + "\\status.txt");
    S t = p.Settings({}, "does not answer");
    Check(Has(t, "does not answer"), "switch on, but no answer: says so", t);
    p.Say(kReady);
    t = p.Settings();
    Check(t == "location|~/Games/TwoFly|||", "SETTINGS shows the real folder of the Mac", t);
    p.Say(kMoving);
    t = p.Settings();
    Check(Has(t, "location|/Volumes/Disk/TwoFly|moving 42|Call of Duty 2  (1 of 1)"), "SETTINGS shows the percentage", t);
    t = p.GamesTab();
    Check(Count(t, "^card\\|Call of Duty 2 Online\\|.*\\|wait$") == 1, "GAMES: no game can be played now", t);
    const S refused = "That folder is synced (OneDrive, iCloud): all your games would be uploaded. Pick another one.";
    p.Say(kReady + "error=" + refused + "\n");
    t = p.Settings();
    Check(Has(t, "||" + refused + "|"), "a refusal of the Mac side is shown", t);
    p.Say("state=gone\npath=/Volumes/Disk/TwoFly\n");
    t = p.Settings();
    Check(t == "location|/Volumes/Disk/TwoFly||This folder is not there now. Is its disk connected?|", "its disk is away: SETTINGS says so", t);
    Check(p.AllIn(p.beside, {"CoD2 Online"}), "TwoFly itself moved nothing");
    Drop(p.beside);
    p.GamesTab();
    Check(Has(p.Log(), "games location: /Volumes/Disk/TwoFly is not there now"), "and GAMES too", p.Log());
}
CASE("location: on a Mac, pick, move and cancel") {
    Mac p("a");
    p.Say(kReady);
    App& a = p.Start({{"TWOFLY_TEST_ANSWER", "yes"}});
    a.ShotWhen("^location\\|~/Games/TwoFly");
    a.Press("pick");
    const S pick = p.Request("pick");
    p.Say("state=picked\nid=" + Group(pick, "^id=(\\S+)") + "\n" + kPath + "to=/Volumes/Disk/TwoFly\nfrom=~/Games/TwoFly\ngames=1\nbytes=5000000000\nfree=120000000000\nsynced=no\n");
    const S move = p.Request("move");
    p.Say(kMoving);
    a.ShotWhen("moving 42");
    a.Press("stop");
    const S cancel = p.Request("cancel");
    p.Say(kReady + "note=Stopped. Nothing was moved.\n");
    a.ShotWhen("Stopped\\. Nothing was moved");
    a.Close();
    Check(!pick.empty() && Has(move, "action=move\nto=/Volumes/Disk/TwoFly\n") && !cancel.empty(), "pick, move and cancel reach the Mac side", a.Log());
    Check(Has(Swap(pick, Group(pick, "^id=(\\S+)"), "ID"), "version=2\nid=ID\naction=pick\ngames=1\nunit=Call of Duty 2 Online\nitem=CoD2 Online\n") && !Has(pick, "notes") && !Has(pick, "Photos"), "pick names the games on GAMES and their folders, nothing else", pick);
    Check(Has(a.Log(), "question: Keep your games here? | /Volumes/Disk/TwoFly | 1 game (4.7 GB) moves there from ~/Games/TwoFly | 111.8 GB is free there."), "the question: how many, how big, from where, to where, the free space", a.Log());
}
SLOW_CASE("location: on a Mac, a shared folder and an open game") {
    Mac p("a");
    p.Say("state=picked\nid=q1\n" + kPath + "to=~/Mine\nfrom=~/Library/CloudStorage/OneDrive-Personal/games/Games\ngames=1\nbytes=5000000000\nfree=120000000000\nsynced=yes\n");
    App& a = p.Start({{"TWOFLY_TEST_ANSWER", "no"}});
    Check(a.Saw("1 game \\(4\\.7 GB\\) is copied there from ~/Library/CloudStorage/OneDrive-Personal/games/Games \\| 111\\.8 GB is free there\\. \\| That folder is shared: the games in it stay there"),
          "a shared folder: the question says copied, and that the games stay there", a.Log());
    a.Close();
    const size_t n = p.Requests().size();
    const HANDLE g = RunStub(p.beside + "\\CoD2 Online\\CoD2Online.exe", p.dir + "\\hold");
    p.Say(kReady);
    App& b = p.Start();
    b.ShotWhen("^location\\|~/Games/TwoFly");
    b.Press("pick");
    Check(b.Saw("games location: Call of Duty 2 Online is still open\\. Close it first\\.") && p.Requests().size() == n, "a game is open: said at once, nothing is asked", b.Log());
    b.Close();
    Finish(g, p.dir + "\\hold");
}
SLOW_CASE("location: on a Mac, downloads") {
    for (const bool paused : {true, false}) {
        Mac p(paused ? "a" : "b");
        p.Say(kReady);
        App& a = p.Halfway("call-of-duty-4", 2, {{"TWOFLY_TEST_ANSWER", "no"}});
        if (paused) {
            a.Press("pause:call-of-duty-4");
            a.Saw("call-of-duty-4: paused");
            p.s.Hold(-1);
            a.Saw("chunk\\(s\\) fetched.*, stopped");
        }
        a.ShotWhen("^location\\|~/Games/TwoFly");
        a.Press("pick");
        if (!paused) {
            Check(a.Saw("games location: Call of Duty 4.* is being downloaded\\. Wait until that is done, or pause it\\.") && p.Requests().empty(), "a download that runs has to be paused first, nothing is asked of the Mac side", a.Log());
            a.Kill();
            continue;
        }
        const S req = p.Request("pick");
        p.Say("state=picked\nid=" + Group(req, "^id=(\\S+)") + "\n" + kPath + "to=~/New\nfrom=~/Games/TwoFly\ngames=1\nbytes=5000000000\nsynced=no\n");
        const bool asked = a.Saw("question: .*1 unfinished download goes along");
        a.Close();
        Check(asked && Has(req, "games=1\n") && Rx(req, "unit=Call of Duty 4[^\\n]*\\nitem=CoD4 MW Online\\n"), "a paused download is in the request and in the question", req + a.Log());
    }
}
T_CASE("location: a game of 2 GB", 2) {
    for (const bool copy : {false, true}) {
        Pc p(copy ? "b" : "a");
        const S big = Bytes(64 << 20, 5), path = "\\Big\\Big Game.exe";
        MakeDir(p.old + "\\Big");
        HANDLE h = CreateFileW(util::W(p.old + path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        DWORD n;
        for (int i = 0; i < 32; ++i) WriteFile(h, big.data(), (DWORD)big.size(), &n, nullptr);
        CloseHandle(h);
        App& a = p.Start(Env{{"TWOFLY_TEST_MOVE", "change:" + p.to}} + (copy ? kCopy : Env()));
        const ULONGLONG t = GetTickCount64();
        Until([&] { return Rx(a.Log(), "move: over"); }, 600000);
        Say("     " + std::to_string((GetTickCount64() - t) / 1000) + " s");
        a.Close();
        bool same = true;
        h = CreateFileW(util::W(p.to + path).c_str(), GENERIC_READ, 1, nullptr, OPEN_EXISTING, 0, nullptr);
        S buf(big.size(), 0);
        for (int i = 0; i < 32; ++i) same = same && ReadFile(h, &buf[0], (DWORD)buf.size(), &n, nullptr) && n == big.size() && buf == big;
        CloseHandle(h);
        Check(Has(a.Log(), "move: over: 1 of 1") && same && !There(p.old + path), copy ? "another disk: whole, in one place only" : "the same disk: whole, in one place only", a.Log());
    }
}
