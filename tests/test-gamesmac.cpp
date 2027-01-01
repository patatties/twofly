// GamesMac (src/gamesmac.cpp): the Mac apps of Windows games, with a stand-in for macos/gamesmac.sh, the helper on the Mac side
// (the same files: alive, requests\<id>.req, runs\<id>.status).
#include <algorithm>

#include "harness.h"

#include "../src/util.h"

using namespace t;

namespace {

const char kManifest[] = R"({
  "schema": 1,
  "type": "mac",
  "id": "call-of-duty-2",
  "title": "Call of Duty 2 Online",
  "version": "1.0.0",
  "runtime": {
    "name": "mach9",
    "tag": "v0.8.1",
    "url": "https://github.com/athei/mach9/releases/download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz",
    "sha256": "8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25",
    "size": 114815804,
    "min_macos": "27.0",
    "arch": "arm64",
    "wine": "wine/bin/wine"
  },
  "exe": "../../Games/CoD2 Online/CoD2Online.exe",
  "args": [],
  "env": { "TWOFLY_MAC": "1", "MTLD3D_CONFIG": "cursor.software=true" },
  "settings": { "env": "TWOFLY_COD2_SETTINGS", "values": { "r_fullscreen": "0", "com_maxfps": "0" } },
  "update": { "provider": "github-releases", "repo": "patatties/cod2-online", "asset": "twofly-mac.json", "checksums": "checksums.txt" }
})";

using Block = std::vector<S>;
bool In(const Block& b, const S& line) { return std::find(b.begin(), b.end(), line) != b.end(); }
bool Any(const Block& b, const S& re) {
    return std::any_of(b.begin(), b.end(), [&](const S& l) { return Rx(l, re); });
}

struct Mac : Lab {
    S game = games + "\\CoD2 Online", app = top + "\\GamesMac\\Call of Duty 2.app", json = app + "\\Contents\\Resources\\twofly.json", bridge = dir + "\\bridge";
    explicit Mac(const S& name) : Lab(name) {
        Put(game, {{"CoD2Online.exe", StubExe()}, {"CoD2Online.bin", "fake game data"}, {"CoD2Online.bin.001", "fake game data 2"}});
        Put(games, {{"GTA2.exe", "fake GTA2"}, {"Some Tool.exe", "fake tool"}});  // no Mac app: not shown on a Mac
        Put(json, kManifest);
        Put(app + "\\Contents\\MacOS\\Call of Duty 2", "#!/bin/bash\n");
        MakeDir(top + "\\GamesMac\\Empty");  // without a manifest: harmless
        Put(saves + "\\CoD2-Online\\mod-version.txt", "0.2.27");
        MakeDir(dir + "\\macdir");
        for (const auto& kv : Env{{"TWOFLY_MAC", "1"}, {"TWOFLY_MAC_DIR", dir + "\\macdir"}, {"TWOFLY_GAMESMAC_DIR", bridge}, {"TWOFLY_MAC_ARCH", "arm64"}, {"TWOFLY_MAC_OS", "27.2"}, {"TWOFLY_NOWATCH", "1"}}) env[kv.first] = kv.second;
        Alive();
    }
    void Status(const S& id, const S& state, const S& text = "", const S& message = "", int age = 0) {
        const S at = bridge + "\\runs\\" + id + ".status";
        Put(at + ".tmp", "state=" + state + "\ntext=" + text + "\nmessage=" + message + "\nprogress=-1\ncode=0\nupdated=" + std::to_string((long long)time(nullptr) - age) +
                             "\ngame=Games\\CoD2 Online\\CoD2Online.exe\ntitle=Call of Duty 2 Online\nwhat=Playing\npid=1\n");
        Until([&] { return MoveFileExW(util::W(at + ".tmp").c_str(), util::W(at).c_str(), MOVEFILE_REPLACE_EXISTING) != 0; });
    }
    S Card(const S& out) { return Group(out, "^(card\tCall of Duty 2 Online.*)$"); }
    S Names(const S& out) {
        S all;
        for (const auto& l : Lines(out))
            if (l.compare(0, 5, "card\t") == 0) all += (all.empty() ? "" : ", ") + l.substr(5, l.find('\t', 5) - 5);
        return all;
    }
    Block Request(const S& out, const S& label) {  // the lines of one request
        Block b;
        bool in = false;
        for (const auto& l : Lines(out)) {
            if (l == "request " + label) in = true;
            else if (in && (l.compare(0, 8, "request ") == 0 || l.compare(0, 5, "card\t") == 0)) break;
            else if (in) b.push_back(l);
        }
        return b;
    }
    S Sent(S* id) {  // the one request that TwoFly wrote; the helper takes it away
        S text;
        const bool ok = Until([&] {
            for (const auto& l : Tree(bridge + "\\requests"))
                if (Has(l, ".req|")) *id = l.substr(0, l.find(".req|")), text = Read(bridge + "\\requests\\" + *id + ".req");
            return !text.empty();
        });
        if (ok) Drop(bridge + "\\requests\\" + *id + ".req");
        return text;
    }
    bool Started() { return There(game + "\\stub-args.txt"); }
};
S Four() {  // the package of Call of Duty 4
    const S four = Swap(Swap(Swap(kManifest, "call-of-duty-2", "call-of-duty-4"), "Call of Duty 2 Online", "Call of Duty 4: Modern Warfare"), "CoD2 Online/CoD2Online.exe", "CoD4 MW Online/CoD4 MW 1.7.exe");
    return Swap(Swap(four, "  \"settings\": { \"env\": \"TWOFLY_COD2_SETTINGS\", \"values\": { \"r_fullscreen\": \"0\", \"com_maxfps\": \"0\" } },\n", ""), "patatties/cod2-online", "patatties/call-of-duty-4-online");
}
S Json(const S& from, const S& to) {
    const S out = Swap(kManifest, from, to);
    if (out == kManifest) Check(false, "nothing changed in the manifest: " + from);
    return out;
}

}  // namespace

CASE("gamesmac: the route and the requests") {
    Mac p("a");
    const S r = p.Here("gamesmac");
    Check(Has(r, "package\tCall of Duty 2.app: Call of Duty 2 Online 1.0.0 (folder), runtime mach9 v0.8.1 (arm64, macOS 27.0+), game ../../Games/CoD2 Online/CoD2Online.exe"), "package read: title, version, runtime, game", r);
    Check(p.Card(r) == "card\tCall of Duty 2 Online\tmac" && Count(r, "^card\t") == 1, "Apple Silicon, macOS 27.2, helper alive: the CoD2 card goes through GamesMac (one card)", r);
    const Block play = p.Request(r, "Playing");
    Check(In(play, "version=1") && In(play, "what=Playing") && In(play, "package=call-of-duty-2"), "PLAY request: version, what, package", r);
    Check(In(play, "game=Games\\CoD2 Online\\CoD2Online.exe"), "PLAY request: the game relative to the folder of Games (no copy, no full path)", r);
    Check(!play.empty() && !Any(play, "^arg="), "PLAY request: no arguments (as the Windows route: CoD2 PLAY has none)", r);
    Check(In(play, "env=TWOFLY_MAC=1") && In(play, "env=MTLD3D_CONFIG=cursor.software=true"), "PLAY request: the package environment", r);
    Check(In(play, "env=TWOFLY_COD2_SETTINGS=r_fullscreen=0 com_maxfps=0"), "PLAY request: the dvar settings as TWOFLY_COD2_SETTINGS", r);
    Check(In(play, "runtime.sha256=8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25") && In(play, "runtime.size=114815804") && In(play, "runtime.min_macos=27.0") && In(play, "runtime.wine=wine/bin/wine"), "PLAY request: the runtime pin", r);
    const S scan = p.Here("scan", {{"TWOFLY_MAC", ""}});  // the same arguments as the Windows route builds for this card
    const S join = Group(scan, "^  join\t\"CoD2Online\\.exe\" (.*)$");
    const Block steam = p.Request(r, "Joining (Steam)");
    Check(join == "+connect_lobby 1234" && In(steam, "arg=+connect_lobby") && In(steam, "arg=1234"), "JOIN (Steam) request: the Windows route's arguments, one by one", scan + r);
    Check(Any(p.Request(r, "Joining"), "^arg="), "JOIN (address) request", r);
    const Block host = p.Request(r, "Hosting");
    Check(In(host, "arg=scr_killcam") && In(host, "arg=scr_tdm_scorelimit") && In(host, "arg=mp_toujane") &&
          !Any(host, "^error=") && !In(steam, "arg=scr_killcam"), "rules only on HOST", r);
    Check(Count(scan, "^card\t") == 3, "on Windows all three have a card", scan);
}
CASE("gamesmac: a Mac that cannot run it") {
    Mac p("a");
    const S w = "card\tCall of Duty 2 Online\twindows\t";
    Check(p.Card(p.Here("gamesmac", {{"TWOFLY_MAC_OS", "26.4"}})) == w + "macOS 26.4 is older than 27.0", "macOS 26.4: Windows route (as today)");
    Check(Has(p.Card(p.Here("gamesmac", {{"TWOFLY_GAMESMAC_DIR", ""}})), w + "this TwoFly.app has no GamesMac helper"), "older TwoFly.app (no helper): Windows route");
    Check(p.Card(p.Here("gamesmac", {{"TWOFLY_MAC", ""}})) == w + "not on a Mac", "Windows: GamesMac is ignored");
    p.Alive(-60);
    Check(p.Card(p.Here("gamesmac")) == w + "the GamesMac helper is not running", "helper silent for a minute: Windows route");
}
CASE("gamesmac: only games with a Mac app") {
    Mac p("a");
    const S two = "Call of Duty 2 Online", both = "Call of Duty 2 Online, Call of Duty 4 Online";
    Check(p.Names(p.Here("gamesmac")) == two, "GTA2 and an unknown exe in the Games folder have no card");
    Check(p.Names(p.Here("gamesmac", {{"TWOFLY_MAC_OS", "12.6"}})) == two, "macOS 12.6: the same card");
    MoveFileW(util::W(p.top + "\\GamesMac").c_str(), util::W(p.top + "\\GamesMac-away").c_str());
    Check(p.Names(p.Here("gamesmac")) == two, "without its package Call of Duty 2 has its card too");
    MoveFileW(util::W(p.top + "\\GamesMac-away").c_str(), util::W(p.top + "\\GamesMac").c_str());
    Put(p.games, {{"CoD4 MW Online\\CoD4 MW 1.7.exe", "fake CoD4"}, {"CoD4 MW Online\\CoD4 MW 1.7.dat", "fake CoD4 data"}});
    S r = p.Here("gamesmac");
    Check(p.Names(r) == both, "without its package Call of Duty 4 has its card", r);
    Check(Count(r, "^card\tCall of Duty 4 Online\twindows") == 1, "and then the Windows route", r);
    Put(p.top + "\\GamesMac\\Call of Duty 4.app\\Contents\\Resources\\twofly.json", Four());
    r = p.Here("gamesmac");
    Check(Count(r, "^card\tCall of Duty 4 Online\tmac$") == 1 && p.Card(r) == "card\tCall of Duty 2 Online\tmac", "with its package: both games go through GamesMac", r);
    const size_t at = r.find("card\tCall of Duty 4 Online\tmac");
    const Block play = p.Request(at == S::npos ? "" : r.substr(at), "Playing");
    Check(In(play, "package=call-of-duty-4") && In(play, "game=Games\\CoD4 MW Online\\CoD4 MW 1.7.exe") && In(play, "arg=--play"), "its PLAY request: package, game and --play, as on Windows", r);
    const Block host = p.Request(at == S::npos ? "" : r.substr(at), "Hosting");
    Check(In(host, "arg=scr_war_playerrespawndelay") && In(host, "arg=scr_game_allowkillcam") && In(host, "arg=+map"),
          "the CoD4 bridge carries rules and map", r);
    Drop(p.top + "\\GamesMac\\Call of Duty 4.app");
    Drop(p.games + "\\CoD4 MW Online");
    const S gta = Swap(Swap(Swap(kManifest, "call-of-duty-2", "gta2"), "Call of Duty 2 Online", "GTA2 Online"), "CoD2 Online/CoD2Online.exe", "GTA2.exe"), at2 = p.top + "\\GamesMac\\GTA2\\twofly.json";
    Put(at2, Swap(gta, "\"schema\": 1", "\"schema\": 9"));
    Check(p.Names(p.Here("gamesmac")) == two, "a package that is not valid does not count");
    Put(at2, gta);
    Check(p.Names(p.Here("gamesmac")) == two + ", GTA2 Online", "a valid package of another game: its card is there too");
    p.env["TWOFLY_TEST_LOBBIES"] = p.dir + "\\lobbies.txt";
    Put(p.dir + "\\lobbies.txt", "cod2\t\t\tname=Two lobby\tmap=mp_toujane\tcl=1\tmax=8\ngta2\t\t\tname=Gta lobby\tcl=1\tmax=4\ncod4\t\t\tname=Four lobby\tcl=1\tmax=8\n");
    auto lobbies = [&](const Env& more, const S& until) {
        const S list = p.Cards(Env{{"TWOFLY_TAB", "join"}, {"TWOFLY_JOIN_GAME", "all"}, {"TWOFLY_SOURCE", "steam"}, {"TFT_STEAM", "1"}, {"TWOFLY_MAC", more.count("TWOFLY_MAC") ? "" : "1"}}, until);
        S all;
        for (const S n : {"Four", "Gta", "Two"})
            if (Has(list, n + " lobby")) all += n + " ";
        return all;
    };
    S j = lobbies({}, "Four lobby");
    Check(j == "Four Gta Two ", "JOIN lists the games with a Mac app: " + j);
    Drop(p.top + "\\GamesMac\\GTA2");
    j = lobbies({}, "Four lobby");
    Check(j == "Four Two ", "JOIN without that package: " + j);
    j = lobbies({{"TWOFLY_MAC", ""}}, "Four lobby");
    Check(j == "Four Gta Two ", "JOIN on Windows lists them all: " + j);
    Drop(p.game);
    App& a = p.Start();
    a.Idle();
    const S cards = a.Shot();
    a.Close();
    Check(!Rx(cards, "^card\\|"), "without these games: no cards", cards);
}
CASE("gamesmac: manifests that TwoFly refuses") {
    Mac p("a");
    const struct {
        const char *why, *from, *to;
    } bad[] = {
        {"type is not \"mac\"", "\"type\": \"mac\"", "\"type\": \"mod\""},
        {"unknown schema", "\"schema\": 1", "\"schema\": 2"},
        {"runtime \"wine-x\" is not one TwoFly knows", "\"name\": \"mach9\"", "\"name\": \"wine-x\""},
        {"runtime url must start with https://github.com/athei/mach9/releases/download/", "https://github.com/athei/mach9/releases/download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz", "https://example.com/wine.tar.xz"},
        {"runtime url must be https://github.com/athei/mach9/releases/download/v0.8.1/<name>.tar.xz", "download/v0.8.1/wine-v0.8.1-macos-arm64.tar.xz", "download/v0.9.0/wine.tar.xz"},
        {"runtime sha256 is not 64 hex digits", "8919bf14223fe977c82be975122d651f3c5d4e9508d28d2f9ad1a7598b933a25", "abc"},
        {"runtime size is not a number of bytes", "114815804", "\"12\""},
        {"runtime min_macos is not a macOS version", "\"27.0\"", "\"latest\""},
        {"runtime mach9 is arm64 only", "\"arch\": \"arm64\"", "\"arch\": \"x86_64\""},
        {"runtime wine is not a relative path inside the archive", "wine/bin/wine", "../../bin/sh"},
        {"exe is outside the folder that holds Games and GamesMac", "../../Games/CoD2 Online/CoD2Online.exe", "../../../evil.exe"},
        {"exe is not a relative path to an .exe", "../../Games/CoD2 Online/CoD2Online.exe", "C:/Windows/notepad.exe"},
        {"env PATH may not be set by a package", "\"TWOFLY_MAC\": \"1\"", "\"TWOFLY_MAC\": \"1\", \"PATH\": \"/tmp\""},
        {"env DYLD_INSERT_LIBRARIES may not be set by a package", "\"TWOFLY_MAC\": \"1\"", "\"TWOFLY_MAC\": \"1\", \"DYLD_INSERT_LIBRARIES\": \"x\""},
        {"settings r_mode is not name=value without spaces", "\"r_fullscreen\": \"0\"", "\"r_fullscreen\": \"0\", \"r_mode\": \"1 2\""},
        {"version is not x.y.z", "\"version\": \"1.0.0\"", "\"version\": \"1.0\""},
    };
    for (const auto& b : bad) {
        Put(p.json, Json(b.from, b.to));
        const S r = p.Here("gamesmac");
        Check(Has(Group(r, "^(package\t.*)$"), S("not usable: ") + b.why) && Has(p.Card(r), "card\tCall of Duty 2 Online\twindows"), S("refused: ") + b.why, r);
    }
}
CASE("gamesmac: a newer package from the release") {
    Mac p("a");
    const S rel = p.dir + "\\release";
    const Env from = {{"TWOFLY_TEST_GAMESMAC_URL", rel}};
    auto release = [&](const S& version, bool right) {
        const S j = Swap(Json("\"version\": \"1.0.0\"", "\"version\": \"" + version + "\""), "cursor.software=true", "cursor.software=false");
        Put(rel + "\\twofly-mac.json", j);
        Put(rel + "\\checksums.txt", (right ? Sha(j) : S(64, '0')) + " *twofly-mac.json\n" + S(64, '1') + " *manifest.json\n");
    };
    release("1.0.1", false);
    S r = p.Here("gamesmac", from);
    Check(Rx(r, "^refresh\tnone$") && Has(r, "1.0.0 (folder)"), "release asset not in checksums.txt: not used", r);
    release("0.9.0", true);
    r = p.Here("gamesmac", from);
    Check(Rx(r, "^refresh\tnone$") && Has(r, "1.0.0 (folder)"), "older package in the release: the folder one stays", r);
    release("1.0.1", true);
    r = p.Here("gamesmac", from);
    Check(Rx(r, "^refresh\tsaved$") && Has(r, "1.0.1 (release)"), "newer package in the release: saved and used (1.0.1)", r);
    Check(In(p.Request(r, "Playing"), "env=MTLD3D_CONFIG=cursor.software=false"), "newer package: its environment goes with PLAY", r);
    r = p.Tool("gamesmac");
    Check(Has(r, "1.0.1 (release)"), "next start: the saved release package is used (no download needed)", r);
    Check(Has(p.Log(), "is not in its checksums.txt: not used") && Has(p.Log(), "package 1.0.1 from the latest release of patatties/cod2-online saved"), "log: checksum refusal and the saved package", p.Log());
}
CASE("gamesmac: UPDATE waits for the Mac") {
    Mac p("a");
    p.Status("u1", "running");
    S u = p.Here("update");
    Check(Rx(u, "^FAILED\tthe game is still running on this Mac: close it first$"), "UPDATE refused while the helper says the game runs", u);
    p.Status("u1", "running", "", "", 120);
    u = p.Here("update");
    Check(!u.empty() && !Has(u, "still running on this Mac"), "a stale status (helper gone) does not block UPDATE", u);
    p.Status("u1", "exited");
    u = p.Here("update");
    Check(!u.empty() && !Has(u, "still running on this Mac"), "after the game exited UPDATE is allowed again", u);
}
CASE("gamesmac: PLAY through the bridge") {
    Mac p("a");
    App& a = p.Start({{"TWOFLY_TEST_PLAY", "CoD2Online"}});
    S id;
    const S req = p.Sent(&id);
    Check(!req.empty() && Tree(p.bridge + "\\requests").empty(), "PLAY wrote one request into the bridge folder (requests\\<id>.req, atomically)", a.Log());
    Check(Rx(req, "^what=Playing$") && Rx(req, "^game=Games\\\\CoD2 Online\\\\CoD2Online\\.exe$") && Rx(req, "^env=TWOFLY_MAC=1$"), "the request carries the game and its Mac environment", req);
    auto bar = [&](const S& state, const S& text, const S& want, const S& what) {
        p.Status(id, state, text);
        const S t = a.ShotWhen(want);
        Check(Rx(t, want), what, t);
    };
    const S is = "bar\\|.+Call of Duty 2 Online is ", dot = "  \xC2\xB7  ";
    bar("preparing", "Getting ready", is + "starting" + dot + "Getting ready", "bar at the start");
    bar("downloading", "Getting the Apple Silicon runtime (once): 25%", is + "starting" + dot + "Getting the Apple Silicon runtime \\(once\\): 25%", "bar while the runtime comes");
    bar("downloading", "Getting the Apple Silicon runtime (once): 75%", is + "starting" + dot + "Getting the Apple Silicon runtime \\(once\\): 75%", "and further");
    bar("setup", "Setting up the Apple Silicon runtime (once)", is + "starting" + dot + "Setting up the Apple Silicon runtime \\(once\\)", "bar while the prefix is made");
    bar("running", "", is + "running" + dot + "Playing" + dot + "\\d+:", "bar while it runs");
    p.Status(id, "exited");
    a.Saw("exited, exit code 0");
    const S t = a.Shot();
    a.Close();
    Check(!Rx(t, "bar\\|") && Rx(t, "card\\|Call of Duty 2 Online\\|mac\\|v0\\.2\\.27") && Count(t, "^card\\|") == 1, "after the game: no bar, GAMES shows one CoD2 card (mac) as before", t);
    Check(!p.Started(), "nothing was started on this side (the Windows exe did not run)");
    Check(Rx(a.Log(), "Playing: Call of Duty 2 Online #\\d+ through GamesMac \\(mach9 v0\\.8\\.1, package 1\\.0\\.0, run [0-9-]+\\)"), "log: PLAY went through GamesMac", a.Log());
    Check(Rx(a.Log(), "gamesmac: Call of Duty 2 Online #\\d+ \\(run [0-9-]+\\): running"), "log: running, then exited with code 0", a.Log());
}
CASE("gamesmac: HOST and JOIN through the bridge") {
    for (const bool host : {true, false}) {
        Mac p(host ? "a" : "b");
        App& a = p.Start({{"TWOFLY_TEST_PLAY", host ? "host:CoD2Online" : "join:CoD2Online@192.168.1.20:28960"}});
        S id;
        const S req = p.Sent(&id);
        p.Status(id, "running");
        a.Saw("\\): running");
        p.Status(id, "exited");
        a.Saw("exited, exit code 0");
        a.Close();
        const S flat = Swap(req, "\n", " ");
        if (host) Check(Has(flat, " what=Hosting ") && Has(flat, " arg=+map ") && Has(flat, " arg=mp_toujane ") && Has(flat, " env=TWOFLY_MAC=1 "), "HOST through the bridge", req + a.Log());
        else Check(Has(flat, " what=Joining ") && Has(flat, " arg=+connect arg=192.168.1.20:28960 "), "JOIN through the bridge", req + a.Log());
        Check(Tree(p.bridge + "\\requests").empty() && !p.Started(), S(host ? "HOST" : "JOIN") + " started nothing on this side, and asked once");
    }
}
CASE("gamesmac: the beat of the helper is being replaced") {  // the file is away for a moment, or cannot be read
    Mac p("a");
    App& a = p.Start();
    a.Idle();
    Drop(p.bridge + "\\alive");
    Sleep(60);
    a.Press("play:CoD2Online.exe");
    S id;
    Until([&] { return !Tree(p.bridge + "\\requests").empty() || p.Started(); });
    const bool windows = p.Started();
    a.Kill();
    Check(!windows, "PLAY still goes to the Mac side, not to the Windows exe", a.Log());
}
CASE("gamesmac: a start that fails") {
    Mac p("a");
    App& a = p.Start({{"TWOFLY_TEST_PLAY", "CoD2Online"}});
    S id;
    p.Sent(&id);
    p.Status(id, "downloading", "Getting the Apple Silicon runtime (once): 10%");
    a.ShotWhen("once\\): 10%");
    p.Status(id, "failed", "", "The Apple Silicon runtime could not be downloaded. Check the internet connection and press PLAY again.");
    Check(a.Saw("failed: The Apple Silicon runtime could not be downloaded"), "a failed download is logged with its message", a.Log());
    S t = a.Shot();
    Check(!Rx(t, "bar\\|"), "after a failed start: no bar", t);
    // macOS asked whether "wine" may read OneDrive and the player said no: the hint while it starts, then the reason (not
    // "lost track", also when the helper had already said running)
    a.Press("play:CoD2Online.exe");
    p.Sent(&id);
    p.Status(id, "starting", "If macOS asks about OneDrive, choose Allow");
    t = a.ShotWhen("choose Allow");
    Check(Rx(t, "bar\\|.+Call of Duty 2 Online is starting  \xC2\xB7  If macOS asks about OneDrive, choose Allow"), "bar on the first start from OneDrive", t);
    p.Status(id, "running");
    a.Saw("\\): running");
    p.Status(id, "failed", "", "macOS does not let \"wine\" read the game in OneDrive. Allow \"wine\" for OneDrive in System Settings > Privacy & Security > Files & Folders, then press PLAY again.");
    a.Saw("failed: macOS does not let");
    t = a.Shot();
    a.Close();
    Check(!Rx(t, "bar\\|") && Has(t, "status|Call of Duty 2 Online did not start: macOS does not let \"wine\" read the game in OneDrive. Allow \"wine\" for OneDrive in System Settings > Privacy & Security > Files & Folders") && !Has(t, "lost track"),
          "Don't Allow: the reason on the status line", t);
    Check(!p.Started(), "a failed Mac start does not fall back to starting the Windows exe");
}
CASE("gamesmac: a game that still runs at the start") {
    Mac p("a");
    p.Status("adopt-1", "running");
    App& a = p.Start();
    Check(a.Saw("still runs on this Mac \\(run adopt-1, running\\): back in the bar"), "a game that still runs is back in the bar at the start", a.Log());
    S t = a.ShotWhen("bar\\|");
    Check(Rx(t, "bar\\|.+Call of Duty 2 Online is running"), "it is in the bar", t);
    p.Status("adopt-1", "exited");
    a.Saw("exited, exit code 0");
    t = a.Shot();
    a.Close();
    Check(!Rx(t, "bar\\|"), "and leaves the bar when it ends", t);
}
CASE("gamesmac: the Mac app comes while TwoFly is open") {
    Mac p("a");
    MoveFileW(util::W(p.app).c_str(), util::W(p.dir + "\\later.app").c_str());
    Drop(p.top + "\\GamesMac");
    App& a = p.Start({{"TWOFLY_NOWATCH", ""}});
    a.Idle();
    MakeDir(p.top + "\\GamesMac");
    MoveFileW(util::W(p.dir + "\\later.app").c_str(), util::W(p.app).c_str());
    a.Saw("route: the card of Call of Duty 2 Online starts it through GamesMac");
    a.Idle();
    const S t = a.Shot();
    a.Close();
    Check(Count(a.Log(), "start, version") == 1 && Count(a.Log(), "route: the card of Call of Duty 2 Online starts it through GamesMac") == 1, "no GamesMac folder at the start, then the Mac app comes: the card is on the GamesMac route without a restart", a.Log());
    Check(Rx(t, "card\\|Call of Duty 2 Online\\|mac\\|"), "GAMES shows it", t);
}

// TwoFly.app from before 0.7.0 updates its TwoFly.exe and nothing else. It does not set TWOFLY_MAC_RESTART. Call of Duty 4 shows no more than a
// black screen in the Wine of those apps; Call of Duty 2 works there.
namespace {
const char kNeeds[] = "Call of Duty 4 Online needs the new TwoFly.app";
struct OldMac : Mac {
    S four = games + "\\CoD4 MW Online", exe = four + "\\CoD4 MW 1.7.exe", app4 = top + "\\GamesMac\\Call of Duty 4.app";
    explicit OldMac(const S& name) : Mac(name) {
        Put(exe, StubExe());
        Put(four + "\\CoD4 MW 1.7.dat", "fake CoD4 data");
        Drop(top + "\\GamesMac");
    }
    bool Four() { return There(four + "\\stub-args.txt"); }
    // What this button gives: "message", "windows" (the Windows exe of that game started), "mac" (a request for the helper), and all that is not one of them.
    S Does(const Env& more, const S& press) {
        Drop(four + "\\stub-args.txt"), Drop(game + "\\stub-args.txt"), Drop(bridge + "\\requests");
        const bool timed = press.compare(0, 5, "host:") == 0 || press.compare(0, 5, "join:") == 0;
        Env all = more;
        if (timed) all["TWOFLY_TEST_PLAY"] = press;
        App& a = Start(all);
        if (!timed) {
            if (press.compare(0, 6, "lobby:") == 0) a.ShotWhen(press.substr(6));
            else a.Idle();
            a.Press(press);
        }
        auto sent = [&] { return !Tree(bridge + "\\requests").empty(); };
        Until([&] { return Four() || Started() || sent() || Has(a.Log(), kNeeds) || Has(a.Log(), "test: no "); });
        if (Has(a.Log(), kNeeds)) Sleep(300);  // and nothing starts after it
        const S text = a.Shot(), log = a.Log();
        S out;
        if (Has(log, kNeeds)) out += (Has(text, S("status|") + kNeeds) || Has(log, S("test: status ") + kNeeds)) && !Rx(text, "bar\\|") ? "message" : "message, but the window says: " + text;
        if (Four() || Started()) out += "windows";
        if (sent()) out += "mac";
        a.Kill();
        said = log;
        return out;
    }
    S said;
};
}  // namespace
CASE("gamesmac: an old Mac app does not start Call of Duty 4") {
    OldMac p("a");
    for (const S press : {"play:CoD4 MW 1.7.exe", "settings:CoD4 MW 1.7.exe", "host:CoD4 MW 1.7.exe", "join:CoD4 MW 1.7.exe@192.168.1.20:28960"})
        Check(p.Does({}, press) == "message", press + ": the message, and nothing starts", p.said);
    Check(Has(p.said, "macOS 27") && Has(p.said, "M1") && Has(p.said, "ownload"), "it says what to do, and what the Mac needs", p.said);
    Put(p.dir + "\\lobbies.txt", "cod4\t\t\tname=Four lobby\tcl=1\tmax=8\n");
    const Env online = {{"TWOFLY_TEST_LOBBIES", p.dir + "\\lobbies.txt"}, {"TWOFLY_TAB", "join"}, {"TWOFLY_JOIN_GAME", "all"}, {"TWOFLY_SOURCE", "steam"}, {"TFT_STEAM", "1"}};
    Check(p.Does(online, "lobby:Four lobby") == "message", "JOIN of a Steam lobby: the same", p.said);
    Check(p.Does({{"TWOFLY_MAC_OS", "15.6"}}, "play:CoD4 MW 1.7.exe") == "message", "macOS 15: the same", p.said);
    Put(p.app4 + "\\Contents\\Resources\\twofly.json", Four());
    p.Alive(-60);
    Check(p.Does({}, "play:CoD4 MW 1.7.exe") == "message", "the Mac app of the game is there, but the helper has stopped (0.6.1 to 0.6.3 after an update): the same", p.said);
}
CASE("gamesmac: what an old Mac app can start") {
    OldMac p("a");
    for (const S press : {"play:CoD2Online.exe", "host:CoD2Online.exe", "join:CoD2Online.exe@192.168.1.20:28960"})
        Check(p.Does({{"TWOFLY_MAC_OS", "15.6"}}, press) == "windows", press + ": Call of Duty 2 starts on the Windows route", p.said);
    Put(p.app4 + "\\Contents\\Resources\\twofly.json", Four());
    p.Alive();
    Check(p.Does({}, "play:CoD4 MW 1.7.exe") == "mac", "Call of Duty 4 with its Mac app and the helper: through GamesMac", p.said);
}
CASE("gamesmac: the message is for old Mac apps only") {
    OldMac p("a");
    Check(p.Does({{"TWOFLY_MAC_RESTART", p.dir + "\\again"}}, "play:CoD4 MW 1.7.exe") == "windows", "a new TwoFly.app that still gets the Mac app of the game: as before", p.said);
    Check(p.Does({{"TWOFLY_MAC", ""}}, "play:CoD4 MW 1.7.exe") == "windows", "Windows: as before", p.said);
}
