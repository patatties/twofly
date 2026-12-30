// The note with a link behind a TwoFly.exe, the signature, and how TwoFly replaces itself (src/exefile.cpp, src/update.cpp). The
// TwoFly.exe here is a small program with a version in it (signed.h). The real one: test-real.cpp; the real signtool:
// tools\test-sign.ps1.
#include "signed.h"

#include <functional>
#include <random>

#include "../src/exefile.h"
#include "../src/util.h"

using namespace t;

namespace {

S Exe(const S& version) {
    S f = StubExe() + tft::kVersionMark + version;
    f.resize((f.size() / 512 + 1) * 512);  // as a linker makes it
    return f;
}

const S kCode = "SIGN-TEST-CODE-1234";
const S& Link1() {
    static const S s = Nobody() + "/#" + kCode;
    return s;
}
const S& Link2() {
    static const S s = Nobody() + "/#SIGN-TEST-CODE-5678";
    return s;
}
const S& Note() {
    static const S s = NoteOf(Link1());
    return s;
}
const S &U7() { static const S s = Exe("0.7.1"); return s; }  // not signed
const S &U8() { static const S s = Exe("8.7.1"); return s; }
const S &S8() { static const S s = Signed(U8()); return s; }
const S &S9() { static const S s = Signed(Exe("9.7.1")); return s; }
const S &F9() { static const S s = Signed(Exe("9.7.1") + Note()); return s; }  // a signed copy for friends

struct Pc : Lab {
    S app = top, x = top + "\\TwoFly.exe";
    Pc(const S& name, const S& exe, const S& ini = "") : Lab(name) {
        Put(x, exe);
        if (!ini.empty()) PutWide(data + "\\twofly.ini", "[downloads]\r\n" + ini + "\r\n");
        env["TWOFLY_NOUPDATE"] = "";
        env["TWOFLY_SELFUPDATED"] = "";
        env["TFT_EXE"] = x;
        env["TWOFLY_UPDATE_URL"] = dir + "\\none";
    }
    ~Pc() {
        for (auto& a : apps) a.Kill();
        Check(!Has(Log(), kCode) && !Has(Log(), Nobody().substr(7)), "the link is in no log");
    }
    S Feed(const S& version, const S& exe, S sha = "") {
        const S at = dir + "\\feed" + version;
        if (sha.empty()) sha = Sha(exe);
        Put(at + "\\TwoFly.exe", exe);
        Put(at + "\\twofly-manifest.txt", "version " + version + "\nlauncher " + version + " " + sha + " " + std::to_string(exe.size()) + " TwoFly.exe\n");
        return at;
    }
    S Links() { return Section("downloads"); }
    bool Is(const S& bytes) { return Read(x) == bytes; }
    S Go(const Env& more = {}, const std::function<void(App&)>& during = nullptr) {  // one start, and the one that follows from it; the log of them
        const size_t from = Log().size();
        App* a = &Start(more);
        if (during) during(*a);
        for (int i = 0; i < 3; ++i) {
            bool idle = false;
            const HWND w = a->Window();
            int times = 0;
            Until([&] {
                DWORD_PTR r = 0;
                times = SendMessageTimeoutW(w, tft::kAgent, tft::kIdle, 0, SMTO_NORMAL, 10000, &r) && r ? times + 1 : 0;
                return (idle = times == 2) || !a->Running();
            });
            if (idle) {
                a->Close();
                break;
            }
            if (a->Running()) Check(false, "TwoFly comes to rest", Log().substr(from)), a->Kill();
            if (!Rx(Log().substr(from), "restarting as v") || i == 2) break;  // killed, or the Mac side starts it
            a = &Next();
        }
        return Log().substr(from);
    }
};
S Last(const S& log) { return log.substr(std::min(log.size(), log.rfind("start, version"))); }  // what the last start wrote
int Starts(const S& log) { return Count(log, "start, version"); }
const char kUsed[] = "no connection for the list";

}  // namespace

CASE("exefile: whole, cut off and damaged files") {
    const S plain = S8(), inside = Signed(U8() + Note()), after = S8() + Note();
    size_t size = 0;
    Check(Intact(plain) && Intact(inside) && !Intact(after) && !Intact(U8()), "control: a note after the signature breaks it, one inside does not");
    Check(exefile::NoteAt(plain) == S::npos && !exefile::NoteAfterSignature(plain, &size), "a signed exe has no note");
    Check(exefile::NoteText(inside) == Link1(), "the note before the signature is found");
    Check(!exefile::NoteAfterSignature(inside, &size), "it counts as a whole signed file, not as a note after one");
    Check(exefile::NoteText(after) == Link1() && exefile::NoteText(U8() + Note()) == Link1(), "the note after the signature is found, and one after an exe that is not signed");
    Check(exefile::NoteAfterSignature(after, &size) && after.substr(0, size) == plain, "and it is known where the signed file ends");
    Check(!exefile::NoteAfterSignature(U8() + Note(), &size), "an exe that is not signed has no end of a signature");
    Check(exefile::SameProgram(plain, inside) && exefile::SameProgram(after, plain) && exefile::SameProgram(inside, after) && exefile::SameProgram(U8(), after), "all of them are the same program");
    S other = inside;
    other[other.size() / 3] ^= 1;
    Check(!exefile::SameProgram(plain, other) && !exefile::SameProgram(plain, S9()), "with one other bit, or another version, they are not");
    Check(after.substr(after.size() - 512) == exefile::Note(exefile::NoteText(after)) && exefile::Note(Link1()) == Note(), "a note built again is the same");
    const Pe p(inside);
    unsigned cert;
    memcpy(&cert, &inside[p.directory], 4);
    S pads;
    for (unsigned pad = 1; pad < 9; ++pad) {  // zeros between the note and the signature, up to 7; it begins at a multiple of 8
        const S program = U8() + S((8 - (U8().size() + 512 + pad) % 8) % 8, '\0') + Note() + S(pad, '\0');
        S f = program + inside.substr(cert);
        const unsigned at = (unsigned)program.size(), table = 1024;
        memcpy(&f[p.directory], &at, 4), memcpy(&f[p.directory + 4], &table, 4);
        if (at % 8 || (exefile::NoteAt(f) != S::npos) != (pad < 8)) pads += std::to_string(pad) + " ";
    }
    Check(pads.empty(), "up to 7 zeros before the signature", pads);
    // Whatever is in the file: every answer lies inside it. The same with AddressSanitizer: tools\exefile-test.cpp (-All).
    auto sane = [](const S& s) {
        size_t n = 0;
        const S f(s.data(), s.size());
        const size_t at = exefile::NoteAt(f);
        bool ok = at == S::npos || (at < f.size() && f.size() - at >= exefile::kNote);
        ok = ok && exefile::NoteText(f).size() < exefile::kNote;
        if (exefile::NoteAfterSignature(f, &n)) ok = ok && n == f.size() - exefile::kNote;
        return ok && !exefile::SameProgram(f, "MZ");
    };
    bool cut = true, damaged = true;
    std::mt19937 rnd(1);
    const unsigned odd[] = {0, 7, 0x7fffffff, 0x80000000, 0xfffffff8, 0xffffffff, (unsigned)inside.size(), (unsigned)inside.size() - 1, cert, cert + 8};
    const size_t head = p.directory + 600;
    for (const S* f : {&plain, &inside, &after}) {
        for (size_t n = 0; n <= f->size(); n += n < 1200 || f->size() - n < 700 ? 1 : 997) cut = cut && sane(f->substr(0, n));
        S d = *f;
        for (size_t at = 0; at + 4 <= head; at += 2)
            for (unsigned v : odd) {
                memcpy(&d[at], &v, 4);
                damaged = damaged && sane(d);
                d.replace(at, 4, *f, at, 4);
            }
        for (int k = 0; k < 1000; ++k) {
            S e = *f;
            for (int i = rnd() % 6; i >= 0; --i) e[rnd() % 2 ? rnd() % head : cert + rnd() % (e.size() - cert)] = (char)rnd();
            if (rnd() % 4 == 0) e.resize(rnd() % e.size());
            damaged = damaged && sane(e);
        }
    }
    Check(cut, "cut off anywhere");
    Check(damaged, "damaged headers and tables");
}
SLOW_CASE("sign: tools\\sign.ps1 and the real signtool") {
    const S d = Opt().root + "\\sign", out = Opt().root + "\\sign.txt";
    MakeDir(d);
    Put(Opt().root + "\\small.exe", StubExe());
    HANDLE h = Spawn("C:\\Windows\\System32\\cmd.exe", "cmd /c \"powershell -NoProfile -ExecutionPolicy Bypass -File \"" + Opt().tools + "\\test-sign.ps1\" -Exe \"" + Opt().exe + "\" -Out \"" + d + "\" -Small \"" + Opt().root + "\\small.exe\" -Asan \"" + Get("TFT_ASAN") + "\" > \"" + out + "\" 2>&1\"");
    WaitForSingleObject(h, INFINITE);
    int n = 0;
    for (const auto& l : Lines(Read(out))) Say(l), n += l.compare(0, 5, "PASS ") == 0 || l.compare(0, 5, "FAIL ") == 0;
    Check(n == 25, "all of tools\\test-sign.ps1 was done: " + std::to_string(n));
}

CASE("update: the link goes to the settings") {
    {
        Pc p("a", U7() + Note());
        S l = p.Go();
        Check(Has(p.Links(), "link=" + Link1() + "\n") && Has(l, "is in the settings now"), "first start: the link is in twofly.ini", l);
        Check(Has(l, kUsed), "it is used", l);
        Check(p.Is(U7() + Note()), "an exe that is not signed keeps its note");
        Put(p.x, U7());
        l = p.Go();
        Check(Has(l, kUsed), "an exe without the note still has the link", l);
        Put(p.x, U7() + NoteOf(Link2()));
        p.Go();
        Check(Has(p.Links(), Link2()), "a newer copy with another link: that one counts", p.Links());
        Put(p.x, U7());
        p.Go({{"TWOFLY_TEST_DOWNLOAD", "removelink"}});
        Check(Has(p.Links(), "link=none\n") && !Has(p.Links(), "linkfrom"), "removed in SETTINGS, by an exe without a note: none", p.Links());
        Put(p.x, F9());
        l = p.Go();
        Check(Has(p.Links(), "link=none\n") && !l.empty() && !Has(l, "for the list"), "none stays none, also with a copy that brings a link", p.Links() + l);
    }
    {
        Pc p("b", S8() + Note());
        const S l = p.Go();
        Check(p.Is(S8()) && Intact(Read(p.x)) && Has(l, "is again as it was signed") && Has(p.Links(), Link1()), "a signed exe: the note behind it is gone again", l);
    }
    {
        Pc p("c", S8() + Note(), "link=none");
        const S l = p.Go();
        Check(Has(p.Links(), "link=none\n") && !Has(l, "for the list") && p.Is(S8()), "none stays none when the note goes", l);
    }
    {
        Pc p("d", U7() + Note(), "link=" + Link2());
        p.Go();
        Check(Has(p.Links(), Link2()) && !Has(p.Links(), kCode), "a link that the player pasted stays", p.Links());
    }
    {
        Pc p("e", U7());
        const S l = p.Go();
        Check(!l.empty() && !Has(l, "for the list"), "without a note there is no link", l);
    }
    Pc p("f", U7() + Note());
    p.Go({{"TWOFLY_TEST_DOWNLOAD", "removelink"}});
    const S l = p.Go();
    Check(!l.empty() && !Has(l, "for the list"), "removed in SETTINGS: it stays gone, also with the note still there", l);
}
CASE("update: to a new release") {
    {
        Pc p("a", U7() + Note());
        const S feed = p.Feed("8.7.1", S8());
        S l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(Has(l, "start, version 0.7.1") && Has(l, "updated from 0.7.1 to 8.7.1") && Has(l, "start, version 8.7.1"), "TwoFly updates itself to the signed one, and starts it", l);
        Check(p.Is(S8()) && Intact(Read(p.x)), "the file is the release, its signature is intact");
        Check(Starts(l) == 2, "quietly: one start of the old one, one of the new version", l);
        Check(Has(p.Links(), Link1()) && Has(Last(l), kUsed), "the link is kept and works", l);
        l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        int files = 0;
        for (const auto& f : Tree(p.app)) files += !Has(f, "|dir");
        Check(Has(l, "is up to date") && Starts(l) == 1 && Has(l, kUsed) && p.Is(S8()) && files == 1, "the next start: up to date, the link works, nothing is left behind", l);
        l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("9.7.1", S9())}});
        Check(p.Is(S9()) && Intact(Read(p.x)) && Has(l, "start, version 9.7.1") && Has(Last(l), kUsed), "from signed to a newer signed one: exactly the release, intact, with the link", l);
        l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(p.Is(S9()) && Starts(l) == 1, "an older release in the feed: nothing is written", l);
    }
    {  // TwoFly 0.5.1 to 0.7.0 put their note behind the new exe, also behind a signed one, and start it
        Pc p("b", S8() + Note());
        Put(p.x + ".old", U7() + Note());
        const S l = p.Go({{"TWOFLY_SELFUPDATED", "1"}, {"TWOFLY_UPDATE_URL", p.Feed("8.7.1", S8())}});
        Check(Has(l, "is again as it was signed") && p.Is(S8()) && Starts(l) == 1 && Has(l, kUsed), "what 0.7.0 leaves behind is put right in the first start", l);
    }
    {  // the release has another version in the manifest than in itself: no loop
        Pc p("c", U7() + Note());
        const S fresh = U7() + S(1, '\7'), feed = p.Feed("99.0.0", fresh);
        S l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(p.Is(fresh) && Starts(l) == 2 && Has(p.Links(), kCode), "an update puts the new version in place as it was released, without the note, and starts it once", l);
        l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(Has(l, "already is v99.0.0") && !Has(l, "updated from") && Starts(l) == 2, "the updated copy counts as that release: nothing is written again", l);
    }
    {  // the launcher of the Mac app starts the new version itself (macos/TwoFly.sh)
        Pc p("d", U7());
        const S l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("9.7.1", S9())}, {"TWOFLY_MAC_RESTART", p.dir + "\\again"}});
        Check(p.Is(S9()) && Read(p.dir + "\\again") == "9.7.1\n" && Has(l, "the Mac launcher starts v9.7.1") && Starts(l) == 1, "on a Mac: updated, the launcher is asked for the new start, and TwoFly does not start itself", l);
    }
}
CASE("update: what is refused") {
    const struct {
        const char* what;
        std::function<S(Pc&)> feed;
    } bad[] = {
        {"another file than the manifest says (its SHA-256)", [](Pc& p) { return p.Feed("9.7.1", S9(), Sha("x")); }},
        {"a file that is cut off", [](Pc& p) { const S f = p.Feed("9.7.1", S9()); Put(f + "\\TwoFly.exe", S9().substr(0, 9000)); return f; }},
        {"a manifest without a hash", [](Pc& p) { return p.Feed("9.7.1", S9(), "abc"); }},
        {"a release without its exe", [](Pc& p) { const S f = p.Feed("9.7.1", S9()); Drop(f + "\\TwoFly.exe"); return f; }},
        {"the same version", [](Pc& p) { return p.Feed("8.7.1", S9()); }},
    };
    int i = 0;
    for (const auto& b : bad) {
        Pc p(std::to_string(i++), S8());
        const S l = p.Go({{"TWOFLY_UPDATE_URL", b.feed(p)}});
        Check(p.Is(S8()) && !There(p.x + ".new") && Starts(l) == 1, S(b.what) + ": TwoFly.exe stays", l);
    }
    Pc p("http", S8());  // the same over http, and the files that go to My Games
    Server& s = *new Server;
    const S good = "new words", files = "file " + Sha(good) + " 9 cache/words one.txt words.txt\nfile " + Sha(good) + " 9 ..\\evil.txt words.txt\n";
    s.Set("/latest/x", "");
    Put(p.dir + "\\web\\words.txt", good);
    Put(p.dir + "\\web\\TwoFly.exe", S9());
    Put(p.dir + "\\web\\twofly-manifest.txt", "version 9.7.1\nlauncher 9.7.1 " + Sha(S9()) + " " + std::to_string(S9().size()) + " TwoFly.exe\n" + files);
    const S l = p.Go({{"TWOFLY_UPDATE_URL", p.dir + "\\web"}});
    Check(Read(p.data + "\\cache\\words one.txt") == good && !There(p.dir + "\\evil.txt") && p.Is(S9()), "separate files: in My Games\\TwoFly and nowhere else", l);
}
CASE("update: a signed copy for friends") {
    {
        Pc p("a", F9());
        S l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("9.7.1", S9())}});
        Check(Has(l, "is up to date") && p.Is(F9()) && Starts(l) == 1, "the same version as the release: up to date, untouched, one start", l);
        Check(Has(p.Links(), Link1()) && Has(l, kUsed), "its link is found inside the signature", l);
        l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("95.7.1", S8())}});
        Check(p.Is(S8()) && Intact(Read(p.x)), "the next release replaces it by the public exe", l);
    }
    {
        Pc p("b", S8());
        const S l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("9.7.1", S9())}, {"OneDrive", p.dir}, {"TFT_SPEED", "4"}}, [&](App& a) {
            a.Saw("waiting up to 5 s");
            MoveFileW(util::W(p.x).c_str(), util::W(p.dir + "\\running.exe").c_str());
            Put(p.x, F9());
        });
        Check(Has(l, "after waiting for the sync: nothing written") && p.Is(F9()) && Has(l, "start, version 9.7.1"), "the sync brings it during an update: started, not written over", l);
    }
    Pc p("c", S9());
    Put(p.data + "\\cache\\twofly-releases.txt", "8.7.1 " + Sha(S8()) + " " + std::to_string(S8().size()) + "\n");
    Put(p.app, {{"TwoFly-PC1.exe", S8()}, {"TwoFly-PC2.exe", S8() + Note()}, {"TwoFly-PC3.exe", F9()}, {"TwoFly-PC4.exe", U8()}});
    const S l = p.Go({{"TWOFLY_UPDATE_URL", p.Feed("9.7.1", S9())}});
    const auto bin = FromBinBelow(p.dir);
    Check(bin == std::vector<S>{"TwoFly-PC1.exe", "TwoFly-PC2.exe"} && !There(p.app + "\\TwoFly-PC1.exe") && !There(p.app + "\\TwoFly-PC2.exe"), "OneDrive conflict copies: the releases go to the bin, with or without a note", l);
    Check(Read(p.app + "\\TwoFly-PC3.exe") == F9() && Read(p.app + "\\TwoFly-PC4.exe") == U8() && Count(l, "left alone") == 2, "a signed copy with a note and an unknown exe stay, and the log says so", l);
}
CASE("update: what cannot be written waits") {
    {
        Pc p("a", S8() + Note(), "other=1");
        const S ini = p.data + "\\twofly.ini";
        SetFileAttributesW(util::W(ini).c_str(), FILE_ATTRIBUTE_READONLY);
        S l = p.Go();
        Check(p.Is(S8() + Note()) && Has(l, "cannot be saved") && Has(l, kUsed), "twofly.ini cannot be written: the note stays, the link works", l);
        const S feed = p.Feed("9.7.1", S9());
        l = p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(p.Is(S9() + Note()) && Has(Last(l), kUsed), "and it goes along with an update", l);
        SetFileAttributesW(util::W(ini).c_str(), FILE_ATTRIBUTE_NORMAL);
        l = p.Go();
        Check(Has(p.Links(), Link1()) && p.Is(S9()) && Intact(Read(p.x)), "writable again: the link is in the settings, the signature is intact", l);
    }
    {
        Pc p("b", S8() + Note());
        const S who = Get("USERDOMAIN") + "\\" + Get("USERNAME");
        if (Icacls("\"" + p.app + "\" /deny \"" + who + ":(WD,AD,DC)\"")) Check(false, "icacls");
        const S l = p.Go();
        Check(p.Is(S8() + Note()) && Has(l, "the folder cannot be written: next start") && Has(l, kUsed), "a read-only folder: left as it is, TwoFly runs", l);
        Icacls("\"" + p.app + "\" /remove:d \"" + who + "\"");
        p.Go();
        Check(p.Is(S8()) && Intact(Read(p.x)), "writable again: put right");
    }
    Pc p("c", S8() + Note());
    S l = p.Go({{"OneDrive", p.dir}, {"TWOFLY_TEST_SYNCPENDING", "1"}});
    Check(p.Is(S8() + Note()) && Has(l, "the sync is still busy: next start"), "the sync is busy with the file: left as it is", l);
    l = p.Go({{"OneDrive", p.dir}});
    Check(p.Is(S8()) && Intact(Read(p.x)), "the sync is done: put right", l);
}
CASE("update: killed in the middle") {
    for (const S step : {"update-written", "update-linked"}) {
        Pc p(step, S8() + Note());
        p.Go({{"TWOFLY_TEST_FAILAT", "!" + step}});
        const bool left = There(p.x + ".new"), there = p.Is(S8() + Note());
        p.Go();
        Check(left && there && p.Is(S8()) && !There(p.x + ".new"), step + ": there was a whole TwoFly.exe, and the next start puts it right");
    }
    {
        Pc p("update", S8(), "link=" + Link1());
        const S feed = p.Feed("9.7.1", S9());
        p.Go({{"TWOFLY_TEST_FAILAT", "!update-linked"}, {"TWOFLY_UPDATE_URL", feed}});
        const bool there = p.Is(S8());
        p.Go({{"TWOFLY_UPDATE_URL", feed}});
        Check(there && p.Is(S9()), "the same during an update");
    }
    {
        Pc p("nolink", S8() + Note());
        p.Go({{"TWOFLY_TEST_FAILAT", "nolink"}});
        Check(p.Is(S8()) && Read(p.x + ".old") == S8() + Note(), "a disk without hard links: the exe is renamed, as before");
    }
    Pc p("moved", S8() + Note());
    p.Go({{"TWOFLY_TEST_FAILAT", "nolink!update-moved"}});
    Check(!There(p.x) && Read(p.x + ".old") == S8() + Note() && Read(p.x + ".new") == S8(), "killed there between its two renames: no TwoFly.exe, but the old and the new one are both whole");
}
