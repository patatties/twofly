// A made-up party for the LAN PARTY tab, in the place of party.h (partyui::Use). Part of app.cpp. TFT_PARTY=<word>,<word>... says
// what it is like:
//   nolink, off, nearby, error, connecting            no party
//   one, some, many                                   a party of 1, 5 and 32 players
//   games, version=<v>                                a row of every kind; the version of the host's Call of Duty 2
//   chat, long, pinned, bigpin, odd                   what was said; long names and words; texts that try something
//   keys, nokeys                                      somebody hands out CD keys (made up); there are none left
//   local, lost                                       no internet; no connection at all
// What the tab asks for is in the log as "fake: ...", never the code.
#pragma once

namespace fake {

party::Snapshot g_p;
std::string g_words, g_name = "Peter";
bool g_link = true;
int g_next = 1;

bool Is(const std::string& w) { return ("," + g_words + ",").find("," + w + ",") != std::string::npos; }
std::string Of(const std::string& w) {
    const size_t at = ("," + g_words).find("," + w + "=");
    return at == std::string::npos ? "" : g_words.substr(at + w.size() + 1, g_words.find(',', at + 1) == std::string::npos ? std::string::npos : g_words.find(',', at + 1) - at - w.size() - 1);
}
void Tell() { PostMessageW(g_wnd, WM_PARTY, 63, 0); }
void Heard(const std::string& what) { util::Log("fake: " + what); }

party::Member Somebody(const std::string& id, const std::string& name, const std::string& playing = "", bool here = true) {
    party::Member m;
    m.id = id, m.name = name, m.playing = playing, m.here = here, m.route = party::Route::Direct;
    return m;
}
party::Game Open(const std::string& id, const std::string& host, const std::string& game, const std::string& version, const std::string& map, const std::string& mode, int n, int max) {
    party::Game g;
    g.id = id, g.host = host, g.hostName = host, g.game = game, g.version = version, g.name = host + "'s game", g.map = map, g.mode = mode, g.players = n, g.max = max, g.reachable = true;
    return g;
}
void Line(const std::string& from, const std::string& text, long long ago, bool sent = true) {
    party::Message m;
    m.id = "x" + std::to_string(g_next++), m.from = m.name = from, m.text = text, m.time = (long long)time(nullptr) - ago, m.mine = from == g_name, m.sent = sent;
    g_p.messages.push_back(m);
}
void Fill() {
    using namespace party;
    g_p = Snapshot();
    g_p.state = Is("local") ? State::Local : Is("lost") ? State::Reconnecting : State::Online;
    g_p.code = "KRT-7XM";
    Member me = Somebody("me", g_name);
    me.me = true, me.route = Route::Me;
    g_p.members = {me};
    const std::string version = Of("version").empty() ? "0.2.6" : Of("version");
    if (!Is("one")) {
        for (const auto& m : {Somebody("a", "Anna", "cod2"), Somebody("b", "Bram"), Somebody("c", "Chris", "cod2"), Somebody("d", "Daan", "", false)}) g_p.members.push_back(m);
        if (!Is("nogames")) g_p.games = {Open("1", "Anna", "cod2", version, "mp_toujane", "TDM", 3, 16)};
    }
    if (Is("lost")) for (auto& g : g_p.games) g.reachable = false;
    if (Is("games")) {
        g_p.games.push_back(Open("2", "Bram", "cod4", "0.6.1", "mp_crash", "S&D", 7, 12));
        g_p.games.push_back(Open("3", "Chris", "gta2", "0.4.90", "", "", 1, 0));
        g_p.games.push_back(Open("4", "Daan", "some-new-game", "1.0", "x", "", 2, 4));
        g_p.games.push_back(Open("5", "Chris", "cod2", version, "mp_carentan", "CTF", 0, 32));
        g_p.games.back().reachable = false;
    }
    if (Is("many")) {
        static const char* const names[] = {"Eva", "Finn", "Gijs", "Hanna", "Isa", "Jan", "Koen", "Lisa", "Milan", "Noor", "Otto", "Pim", "Quinten", "Roos", "Sem", "Tess", "Umar", "Vera", "Wout", "Xander", "Yara", "Zoë",
                                            "Bas", "Cato", "Dex", "Emma", "Fay"};
        for (const char* n : names) g_p.members.push_back(Somebody(n, n, strlen(n) == 3 ? "cod4" : ""));
        static const char* const maps[] = {"mp_farmhouse", "mp_downtown", "mp_decoy", "mp_rhine", "mp_matmata", "mp_harbor", "mp_brecourt"};
        int i = 0;
        for (const char* m : maps) g_p.games.push_back(Open("m" + std::to_string(i), names[i], "cod2", version, m, i % 2 ? "CTF" : "S&D", i * 2, 16)), ++i;
    }
    if (Is("long")) {
        g_p.members.push_back(Somebody("w", "WWWWWWWWWWWWWWWWWWWWWWWW", "cod2"));
        g_p.members.push_back(Somebody("v", "The Man With The Long Na", "l4d2"));
        g_p.games.push_back(Open("9", "WWWWWWWWWWWWWWWWWWWWWWWW", "ut2004", "", "A map with a name that goes on and on", "A mode that nobody can remember", 10, 32));
        Line("WWWWWWWWWWWWWWWWWWWWWWWW", std::string(400, 'W'), 4000);
        Line("The Man With The Long Na", "https://example.com/" + std::string(200, 'a'), 3000);
    }
    if (Is("rally")) g_p.games.push_back(Open("deathrally", "Anna", "deathrally", Is("oldhost") ? "0.6.4" : "0.6.5", "", "", 1, 4));
    if (Is("others"))
        for (const char* id : {"halflife", "ut2004"}) g_p.games.push_back(Open(id, "Anna", id, "", "a_map", "", 1, 8));
    if (Is("odd")) {
        g_p.members.push_back(Somebody("o", "\xE2\x80\xAEreteP\n<b>&amp;"));
        Line("o", "one\ntwo\r\n\x01\x07three \xE2\x80\xAE" "evil", 2000);
        Line("Anna", "%s%n%d {0} <a href=x>C:\\Windows\\system32\\calc.exe</a> && del", 1900);
        g_p.games.push_back(Open("8", "\xE2\x80\xAEreteP", "cod2", "0.2.6\" +quit", "mp_x\" +quit", "\n\n", -5, -1));
    }
    if (Is("chat") || Is("many")) {
        const int n = Is("many") ? 300 : 0;
        for (int i = 0; i < n; ++i) Line(i % 3 ? "Bram" : i % 2 ? "Eva" : g_name, "Message " + std::to_string(i + 1) + (i % 5 ? "" : ". This one is a little longer, so that it takes more than one line in the chat, as people do."), 90000 - i * 200);
        Line("Anna", "Pizza at eight. Who brings a spare network cable?", 1800);
        Line("Bram", "I do.", 1700);
        Line("Bram", "And a switch with eight ports, for who sits upstairs.", 1690);
        Line(g_name, "Great, thanks! First round starts when everybody is in.", 900);
        Line("Chris", "Is it Toujane again?", 60);
        if (Is("lost")) Line(g_name, "Hello?", 5, false);
    }
    if (Is("pinned")) g_p.pinned = {"Finals at 21:30 on Toujane. Anna and Bram against Chris and Daan. Food is in the kitchen.", "Anna", 1};
    if (Is("bigpin")) g_p.pinned = {std::string(390, 'W') + "end", "WWWWWWWWWWWWWWWWWWWWWWWW", 1};
}

party::Ready IsReady() { return g_link ? party::Ready::Yes : party::Ready::NoLink; }
party::Snapshot Now() { return g_p; }
std::string Name() { return g_name; }
void SetName(const std::string& n) {
    Heard("name " + n);
    g_name = n;
    for (auto& m : g_p.members)
        if (m.me) m.name = n;
    Tell();
}
void Join(const std::string& code, const std::string& name) {
    Heard("join as " + (name.empty() ? g_name : name));
    if (!name.empty()) g_name = name;
    if (code != "KRT-7XM") g_p = {}, g_p.error = "There is no party with this code.";
    else Fill();
    Tell();
}
void Start(const std::string& name) {
    Heard("start as " + (name.empty() ? g_name : name));
    g_words = "one";
    Fill();
    Tell();
}
void Leave() { Heard("leave"), g_p = {}, Tell(); }
void Playing(const std::string& id) { Heard("playing " + (id.empty() ? "nothing" : id)); }
bool OpenGame(const std::string& id, std::string* address, std::string*) { return Heard("open " + id), *address = "127.0.0.1:28999", true; }
void Close(const std::string& id) { Heard("close " + id); }
std::string Announce(const party::Hosted& h) {
    Heard("announce " + h.game + " " + h.version + " " + h.map + " " + h.mode + " " + std::to_string(h.players) + "/" + std::to_string(h.max) + (h.port ? " with a port" : ""));
    for (auto& g : g_p.games)
        if (g.mine) return g.map = h.map, g.players = h.players, Tell(), g.id;
    party::Game g = Open("mine", g_name, h.game, h.version, h.map, h.mode, h.players, h.max);
    g.mine = true;
    g_p.games.push_back(g);
    Tell();
    return g.id;
}
void Withdraw(const std::string& id) {
    Heard("withdraw " + id);
    g_p.games.erase(std::remove_if(g_p.games.begin(), g_p.games.end(), [&](const party::Game& g) { return g.id == id; }), g_p.games.end());
    Tell();
}
bool Say(const std::string& t) { return Heard("say " + t), Line(g_name, t, 0), Tell(), true; }
void Pin(const std::string& t) { Heard("pin " + t), g_p.pinned = {t, g_name, 1}, Tell(); }

int g_asked = 0;
partyui::KeyAnswer AskKey(const std::string& game, std::string* key) {
    Heard("asked for a key of " + game);
    if (!Is("keys") && !Is("nokeys")) return partyui::KeyAnswer::NotOffered;
    if (!g_asked++) return Tell(), partyui::KeyAnswer::Waiting;  // the answer comes a moment later
    if (Is("nokeys")) return partyui::KeyAnswer::NoneLeft;
    return *key = "MADEUPKEY00000000001", partyui::KeyAnswer::Given;
}
void OfferKeys(const std::string& game, const std::vector<std::string>& keys) { Heard("offered " + std::to_string(keys.size()) + " key(s) for " + game); }

void Use(const std::string& words) {
    g_words = words;
    g_link = !Is("nolink");
    if (Is("off") || Is("nolink")) {
        if (Is("nearby")) g_p.nearby = {{"KRT-7XM", "Anna", 5}, {"QQQ-222", "WWWWWWWWWWWWWWWWWWWWWWWW", 1}};
        if (Is("error")) g_p.error = "There is no party with this code. Ask for it again.";
        if (Is("connecting")) g_p.state = party::State::Connecting;
    } else Fill();
    partyui::Service& s = partyui::Use();
    s.isReady = IsReady, s.now = Now, s.name = Name, s.setName = SetName, s.start = Start, s.join = Join, s.leave = Leave, s.playing = Playing;
    s.looksLikeCode = [](const std::string& c) { return c.size() == 7; };
    s.open = OpenGame, s.close = Close, s.announce = Announce, s.withdraw = Withdraw, s.say = Say, s.pin = Pin;
    s.askKey = AskKey, s.offerKeys = OfferKeys, s.look = [] {};
    s.keyHolders = [] { return std::vector<party::KeyHolder>{{"cod2", "a", "Anna", 1, 1}}; };
    const int port = _wtoi(Env(L"TFT_PARTYPORT").c_str());
    if (port) s.firstPort = (unsigned short)port;
}

// "party:<button>:<text>" presses it, "partynews:<name>:<text>" is said by somebody else, "partylan:<n>" finds games on this network.
bool Press(const std::string& button, const std::string& rest) {
    const size_t c = rest.find(':');
    const std::string what = rest.substr(0, c), arg = c == std::string::npos ? "" : rest.substr(c + 1);
    if (button == "party") return partyui::Do(what, arg) || (util::Log("test: no such button"), true);
    if (button == "partynews") return Line(what, arg, 0), Tell(), true;
    if (button == "partyback") {  // scrolls the chat back
        partyui::Key(VK_PRIOR), partyui::Key(VK_PRIOR);
        return true;
    }
    if (button == "partykey") return partyui::Key(atoi(what.c_str())), partyui::Enter(nullptr), true;
    if (button == "partylan") {
        for (const char* game : {"gta2", "deathrally", "cod2"}) {
            servers::Server s;
            s.game = game, s.key = s.address = std::string("192.168.1.2") + (game[0] == 'g' ? "" : ":28960") , s.name = game[0] == 'c' ? "Anna's game" : "Friday night", s.players = 2, s.max = 6, s.source = servers::kLan;
            OnServerRow(s);
        }
        return true;
    }
    if (button == "tab") return Go(what == "party" ? kPartyTab : what == "online" ? kJoin : what == "host" ? kHost : kGames), true;
    if (button == "pick") return false;
    if (button == "hostclick") {  // party form, relative to the panel
        RECT cr;
        GetClientRect(g_wnd, &cr);
        auto l = HostGeometry(cr);
        int x = l.x + S(what == "hardcore" ? 70 : 235), y = l.firstRow + 3 * RowPitch() + S(15);
        if (what == "reset" || what == "done") {
            x = l.panel.right - S(what == "reset" ? 195 : 60);
            y = l.panel.top + S(32);
        }
        UpdateWindow(g_wnd);
        SendMessageW(g_wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        SendMessageW(g_wnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
        return true;
    }
    if (button == "hostrule") {
        int i = atoi(what.c_str());
        if (i >= 0 && i < kExtras && IsWindowVisible(g_hXCombo[i])) {
            SendMessageW(g_hXCombo[i], CB_SETCURSEL, atoi(arg.c_str()), 0);
            SendMessageW(g_wnd, WM_COMMAND, MAKEWPARAM(IDC_H_XCOMBO + i, CBN_SELCHANGE), (LPARAM)g_hXCombo[i]);
        }
        return true;
    }
    if (button == "hostescape") return SendMessageW(g_wnd, WM_COMMAND, IDCANCEL, 0), true;
    if (button == "hostmode") {
        SendMessageW(g_hType, CB_SETCURSEL, ComboIndex(g_form.types, W(what)), 0);
        SendMessageW(g_wnd, WM_COMMAND, MAKEWPARAM(IDC_H_TYPE, CBN_SELCHANGE), (LPARAM)g_hType);
        return true;
    }
    if (button == "hostgame") {  // chooses it in the form
        g_hostPick = FindInstalled(what), LayoutControls();
        return true;
    }
    if (button == "keys") return DoAction(Hit{{}, kPartyKeys, 0}, false), true;
    if (button == "hostown") return DoAction(Hit{{}, kHostOwn, 0}, false), true;
    if (button == "hostgo") return DoAction(Hit{{}, kHostGo, g_hostPick}, false), util::Log("test: status " + g_status), true;
    if (button == "scale") {  // another screen
        g_scale = atof(what.c_str()), MakeFonts(), LayoutControls();
        return true;
    }
    return false;
}

}  // namespace fake
