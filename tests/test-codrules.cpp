#include <algorithm>

#include "harness.h"
#include "../src/games.h"
#include "../src/util.h"

using namespace t;

namespace {
std::string Host(const char* game, games::HostValues values) {
    games::Game g;
    g.profile = games::ById(game);
    g.localVersion = "1.0.0";
    std::wstring args;
    games::Env env;
    games::HostCommand(g, values, &args, &env);
    return util::N(args);
}
}

CASE("codrules: reject injected host settings") {
    for (auto game : {"cod4", "cod2"}) {
        for (auto key : {"map", "type", "max", "name", "pass"}) {
            games::HostValues v{{"map", L"mp_carentan"}, {"type", L"dm"}, {"max", L"8"}};
            v[key] += L" +exec bad";
            auto args = Host(game, v);
            Check(!Has(args, "+exec"), key, args);
        }
    }
}

CASE("codrules: Hardcore does not impose a countdown or hide the camera") {
    for (auto mode : {"war", "dom", "sab", "koth", "dm", "sd"}) {
        games::HostValues v{{"type", util::W(mode)}, {"net", L"lan"}, {"map", L"mp_crash"}, {"scr_hardcore", L"1"}};
        auto args = Host("cod4", v);
        Check(Has(args, "--lobby-type none --play") && Has(args, " +set scr_hardcore 1 ") &&
              Has(args, " +set scr_game_allowkillcam 1 ") && Rx(args, " \\+map mp_crash$"), mode, args);
        if (S(mode) == "sd") {
            Check(!Has(args, "respawn") && !Has(args, "lives"), "round gates intact", args);
            continue;
        }
        S prefix = S("scr_") + mode + "_";
        Check(Has(args, prefix + "playerrespawndelay -1 ") && Has(args, prefix + "waverespawndelay 0 ") &&
              Has(args, "scr_player_forcerespawn 1 "), "no countdown or wave", args);
        v["scr_game_allowkillcam"] = L"0";
        v[prefix + "playerrespawndelay"] = L"5";
        args = Host("cod4", v);
        Check(Has(args, "scr_game_allowkillcam 0 ") && Has(args, prefix + "playerrespawndelay 5 "), "independent", args);
        v["scr_hardcore"] = L"0";
        v[prefix + "playerrespawndelay"] = L"50 +exec bad";
        args = Host("cod4", v);
        Check(!Has(args, "bad") && Has(args, prefix + "playerrespawndelay " + (S(mode) == "sab" ? "7.5 " : "0 ")), "normal default", args);
        v.erase(prefix + "playerrespawndelay");
        Check(Has(Host("cod4", v), prefix + "playerrespawndelay " + (S(mode) == "sab" ? "7.5 " : "0 ")), "untouched mode");
        v[prefix + "playerrespawndelay"] = L"0";
        Check(Has(Host("cod4", v), prefix + "playerrespawndelay 0 "), "explicit off");
    }
}

CASE("codrules: stock limits, teams and round rules follow the mode") {
    for (auto game : {"cod2", "cod4"}) {
        bool four = S(game) == "cod4";
        games::Game g;
        g.profile = games::ById(game);
        for (auto mode : games::HostFormFor(g).types) {
            S type = util::N(mode.id), prefix = "scr_" + type + "_";
            games::HostValues v{{"type", mode.id}, {"net", L"steam"}, {"who", L"friends"}, {"max", L"8"},
                                {"name", L"My server"}, {"pass", L"test"}, {prefix + "timelimit", L"5"},
                                {prefix + "scorelimit", L"500 +quit"}, {"scr_team_fftype", L"2"}, {"scr_friendlyfire", L"3"},
                                {"scr_teambalance", L"1"}, {"scr_sd_roundlength", L"6"}, {"scr_killcam", L"0"}};
            auto args = Host(game, v);
            Check(Has(args, prefix + "timelimit 5 ") && !Has(args, "quit") && Has(args, prefix + "scorelimit "), type, args);
            Check(Has(args, four ? "--lobby-type friends" : "--steam") && std::count(args.begin(), args.end(), '+') < 20 && args.size() < 800, "command budget", args);
            Check(Has(args, "scr_teambalance 1 ") == (type != "dm") &&
                  Has(args, four ? "scr_team_fftype 2 " : "scr_friendlyfire 3 ") == (type != "dm"), "team rules", args);
            Check(Has(args, "scr_killcam 0 ") == !four && Has(args, "scr_hardcore 0 ") == four, "game rules", args);
            Check(Has(args, "scr_sd_roundlength 6 ") == (!four && type == "sd") &&
                  Has(args, "scr_forcerespawn 1 ") == (!four && type != "sd"), "mode only", args);
        }
    }
    Check(games::HostRules("mw2", L"dm").empty() && games::HostRules("cod4", L"war +quit").empty(), "no made-up modes");
}

CASE("codrules: party and own forms reload only the selected game's mode") {
    Lab p("host");
    Put(p.games, {{"CoD2Online.exe", StubExe()}, {"CoD2Online.bin", "data"}, {"CoD4Online.exe", StubExe()}});
    Put(p.saves + "\\CoD2-Online\\mod-version.txt", "0.2.6");
    Put(p.data + "\\host.ini", "[cod2.tdm]\r\nscr_killcam=0\r\n[cod2.sd]\r\nscr_killcam=1\r\nscr_sd_roundlength=6\r\n"
                              "scr_friendlyfire=1 +exec bad\r\n[cod4.war]\r\nscr_hardcore=1\r\n");
    auto& a = p.Start({{"TWOFLY_TAB", "party"}, {"TFT_PARTY", "some,nogames"}, {"TFT_CONTROLS", "1"}});
    a.Idle();
    a.Press("party:host");
    a.Press("hostgame:cod2");
    S s = a.Shot();
    Check(Has(s, "|party") && Has(s, "rule|Killcam|Off"), "party TDM", s);
    a.Press("hostgame:cod4");
    s = a.Shot();
    Check(Has(s, "rule|Hardcore|On") && Has(s, "rule|Killcam|On") && Has(s, "rule|Respawn delay|Off"), "CoD4", s);
    a.Press("hostgame:cod2");
    a.Press("hostmode:sd");
    a.Press("hostown:");
    s = a.Shot();
    Check(Has(s, "|own") && !Has(s, "Hardcore") && !Has(s, "respawn") && Has(s, "rule|Round (min)|6"), "own SD", s);
    a.Press("hostgo:");
    S file = p.games + "\\stub-args.txt";
    Until([&] { return Has(Ini(file), "cwd="); });
    S args = Ini(file);
    Check(Has(args, "scr_sd_roundlength 6") && Has(args, "scr_killcam 1") && !Has(args, "bad") && !Has(args, "respawn"), "stub receives SD", args);
    a.Close();
}

CASE("codrules: party Hardcore switch, game rules, remember and reset") {
    Lab p("host");
    Put(p.games, {{"CoD4Online.exe", StubExe()}});
    p.env["TWOFLY_TAB"] = "party", p.env["TFT_PARTY"] = "some,nogames", p.env["TFT_SHOW"] = "1";  // paint and hit-test on the harness desktop
    auto& a = p.Start();
    a.Idle();
    a.Press("party:host");
    a.Press("hostclick:hardcore");
    S s = a.Shot();
    Check(Has(s, "rule|Hardcore|On") && Has(s, "rule|Killcam|On") && Has(s, "rule|Respawn delay|Off"), "quick Hardcore", s);
    a.Press("hostclick:rules");
    a.Press("hostrule:1:1");
    a.Press("hostrule:2:3");
    a.Press("hostclick:done");
    a.Press("hostmode:sd");
    s = a.Shot();
    Check(Has(s, "rule|Hardcore|Off") && !Has(s, "Respawn delay"), "different mode", s);
    a.Close();
    auto& b = p.Start();
    b.Idle();
    b.Press("party:host");
    b.Press("hostmode:war");
    s = b.Shot();
    Check(Has(s, "rule|Hardcore|On") && Has(s, "rule|Killcam|Off") && Has(s, "rule|Respawn delay|5 s"), "saved settings", s);
    b.Press("hostclick:rules");
    b.Press("hostclick:reset");
    b.Press("hostclick:done");
    b.Press("hostmode:sd");
    b.Press("hostmode:war");
    s = b.Shot();
    Check(Has(s, "rule|Hardcore|Off") && Has(s, "rule|Killcam|On") && Has(s, "rule|Respawn delay|Off") && Has(s, "rule|Team balance|Off"), "stock reset", s);
    b.Press("hostmode:sab");
    Check(Has(b.Shot(), "rule|Respawn delay|Default (7.5 s)"), "standard Sabotage");
    b.Press("hostclick:hardcore");
    Check(Has(b.Shot(), "rule|Respawn delay|Default (Off)"), "Hardcore Sabotage");
    b.Press("hostclick:rules");
    b.Press("hostrule:2:1");
    b.Press("hostrule:0:0");
    Check(Has(b.Shot(), "rule|Respawn delay|Off"), "explicit choice stays off");
    b.Press("hostclick:reset");
    Check(Has(b.Shot(), "rule|Respawn delay|Default (7.5 s)"), "restore Sabotage");
    b.Close();
}

CASE("codrules: quoted host text cannot turn into a launcher switch or silently weaken a password") {
    for (auto game : {"cod4", "cod2"}) {
        for (auto password : {L"--update-only", L"+exec", L"abc;quit", L"\\", L" \" "})
            Check(Host(game, {{"pass", password}}).empty(), "refuse invalid password");
        Check(Host(game, {{"name", L" --game-dir "}}).empty(), "refuse launcher switch");
        auto args = Host(game, {{"pass", L"a b"}, {"name", L"Two friends"}});
        Check(Has(args, "g_password \"a b\"") && Has(args, "sv_hostname \"Two friends\""), "keep spaces", args);
    }
}

CASE("codrules: closing game rules stays on HOST and warns about unsaved choices") {
    Lab p("host");
    Put(p.games, {{"CoD4Online.exe", StubExe()}});
    MakeDir(p.data + "\\host.ini");  // not writable as a file
    auto& a = p.Start({{"TWOFLY_TAB", "party"}, {"TFT_PARTY", "some,nogames"}, {"TFT_SHOW", "1"}});
    a.Idle();
    a.Press("party:host");
    a.Press("hostclick:rules");
    a.Press("hostrule:1:1");
    a.Press("hostescape:");
    S s = a.Shot();
    Check(Has(s, "host|") && Has(s, "rule|Killcam|Off") && Has(s, "not saved"), "session choice still usable", s);
    a.Close();
}

CASE("codrules: largest forms leave space for the launcher's own settings") {
    for (auto game : {"cod4", "cod2"}) {
        games::Game g;
        g.profile = games::ById(game);
        auto form = games::HostFormFor(g);
        int peak = 0;
        size_t bytes = 0;
        for (auto mode : form.types) {
            games::HostValues v{{"name", std::wstring(40, L'a')}, {"pass", std::wstring(30, L'b')},
                                {"net", L"steam"}, {"who", L"friends"}, {"max", L"12"}, {"type", mode.id}};
            for (auto map : form.maps) if (wcslen(map.id) > v["map"].size()) v["map"] = map.id;
            auto rules = games::HostRules(game, mode.id);
            Check(!rules.empty() && rules.size() <= 8, "fits the native controls");
            for (const auto& rule : rules)
                for (auto c : rule.choices) if (wcslen(c.id) >= v[rule.key].size()) v[rule.key] = c.id;
            auto args = Host(game, v);
            int commands = std::count(args.begin(), args.end(), '+');
            if (commands > peak) peak = commands;
            if (args.size() > bytes) bytes = args.size();
            Check(commands >= 7 && commands <= 15 && Has(args, " +map ") && args.size() < 700, "bounded host command", args);
        }
        Say(S(game) + ": peak commands = " + std::to_string(peak) + ", peak ASCII bytes = " + std::to_string(bytes));
    }
}
