// Part of main.cpp (included once, inside its namespace): what the LAN PARTY tab (partyui.h) needs to know about the games on this PC.
//
// JOIN on an open game: is it here, and not older than the host's? Else it is downloaded or updated first, and joined after that.
// HOST: a game of kPartyGames starts as a LAN game; as soon as it answers on this PC it is shown to the party, with what it says
// about its map and players, and it goes out of the party when it closes. Only that port can be reached through the party.
#pragma once

// The games that go through the party: they take an address with any port, and all of their traffic is one UDP port. The other games
// that can host or be joined keep their own way (the HOST form, and the games on this network).
struct PartyGame {
    const char* id;
    int ports;                    // it takes the first one that is free
    int protocolLow, protocolHigh;  // what it answers to getinfo
};
const PartyGame kPartyGames[] = {{"cod2", 4, 100, 199}, {"cod4", 4, 1, 99}};

const PartyGame* PartyGameOf(const std::string& id) {
    for (const auto& p : kPartyGames)
        if (id == p.id) return &p;
    return nullptr;
}

bool PartyCanHost(const std::string& id) { return PartyGameOf(id) != nullptr; }
bool HostsForParty() {
    return !g_hostOwn && partyui::InParty() && g_hostPick >= 0 && g_hostPick < (int)g_games.size() && g_games[g_hostPick].profile &&
           PartyCanHost(g_games[g_hostPick].profile->id) && games::HostSwitches(g_games[g_hostPick]);
}

std::wstring PartyGameName(const std::string& id) {
    const games::Profile* p = games::ById(id);
    if (!p) return L"A game that this TwoFly does not know";
    std::wstring n = p->name;
    if (n.size() > 7 && n.compare(n.size() - 7, 7, L" Online") == 0) n.resize(n.size() - 7);
    return n;
}
std::wstring PartyMapName(const std::string& game, const std::string& map) {
    games::Game g;
    g.profile = games::ById(game);
    g.localVersion = "9999";
    if (g.profile)
        for (const auto& m : games::HostFormFor(g).maps)
            if (W(map) == m.id) return m.label;
    return partyui::Plain(map, 24);
}

void PartyOfferKeys(bool changed = false);

// ---- JOIN

struct PartyWant {  // a game that is joined as soon as it is here, new enough, and has a key
    std::string id, host;
    ULONGLONG key = 0;    // waits for a key from the party, until this time
    bool worked = false;  // its download or update has begun
};
PartyWant g_want;

enum class PartyStep { Off, Join, Get, Getting, Update, Updating };
struct PartyLook {
    PartyStep step = PartyStep::Off;
    int game = -1;      // index into g_games
    std::string offer;  // download::Item::id
    partyui::GameRow row;
};

PartyLook LookAtGame(const party::Game& g) {
    PartyLook l;
    partyui::GameRow& r = l.row;
    const std::wstring host = partyui::Plain(g.hostName, party::kMaxName);
    auto say = [&](PartyStep step, const wchar_t* button, const std::wstring& line, partyui::GameRow::Tone tone = partyui::GameRow::kCalm) {
        l.step = step, r.button = button, r.line = line, r.tone = tone;
        r.on = step == PartyStep::Join || step == PartyStep::Get || step == PartyStep::Update;
        return l;
    };
    using Tone = partyui::GameRow;
    if (g_want.key && g_want.id == g.id) return say(PartyStep::Join, L"", L"One moment...");
    if (g.mine) return say(PartyStep::Off, L"", L"");
    const games::Profile* p = games::ById(g.game);
    if (!p || !PartyCanHost(p->id)) return say(PartyStep::Off, L"", L"Update TwoFly to join this one.", Tone::kWait);
    const int i = l.game = FindInstalled(p->id);
    if (i < 0) {
        for (const auto& it : g_offers) {
            if (it.profile != p) continue;
            l.offer = it.id;
            const OfferLook look = LookOf(it);
            if (it.state == download::State::Available) return say(PartyStep::Get, L"DOWNLOAD", L"You do not have it yet (" + SizeText(it.size) + L"). TwoFly gets it, and then you join.");
            if (it.state == download::State::Failed) return say(PartyStep::Get, L"TRY AGAIN", look.status, Tone::kBad);
            if (it.state == download::State::Paused) return say(PartyStep::Get, L"RESUME", look.status);
            r.percent = it.state == download::State::Waiting ? -1 : it.percent;
            return say(PartyStep::Getting, L"", look.status, Tone::kWait);
        }
        if (FindCard(p->id) >= 0) return say(PartyStep::Off, L"JOIN", L"Your copy has no online mod yet: see GAMES.", Tone::kWait);
        return say(PartyStep::Off, L"JOIN", L"You do not have this game yet: put it in your Games folder.", Tone::kWait);
    }
    const games::Game& mine = g_games[i];
    auto updating = g_gameUpdating.find(i);
    if (updating != g_gameUpdating.end()) {
        r.percent = updating->second;
        return say(PartyStep::Updating, L"", L"Updating...", Tone::kWait);
    }
    if (IsSettling(mine)) return say(PartyStep::Getting, L"", L"Almost ready...", Tone::kWait);
    if (IsMoving(mine) || IsDeleting(mine)) return say(PartyStep::Off, L"JOIN", L"TwoFly is moving this game.", Tone::kWait);
    const bool both = !mine.localVersion.empty() && !g.version.empty();
    const int compare = both ? games::CompareVersions(mine.localVersion, g.version) : 0;
    if (compare < 0 && mine.updateBlock.empty()) {
        if (g_gameUpdErr.count(i)) return say(PartyStep::Update, L"TRY AGAIN", L"The update did not work: " + partyui::Plain(g_gameUpdErr[i], 120), Tone::kBad);
        return say(PartyStep::Update, L"UPDATE", L"Yours is older than the one of " + host + L". TwoFly updates it, and then you join.");
    }
    if (!g.reachable) return say(PartyStep::Off, L"JOIN", L"Connecting to " + host + L"...", Tone::kWait);
    if (compare < 0) return say(PartyStep::Join, L"JOIN", L"Yours is older. If it does not work, start the game once: it updates itself.", Tone::kWait);
    if (compare > 0) return say(PartyStep::Join, L"JOIN", host + L" has an older version. If it does not work, " + host + L" has to update.", Tone::kWait);
    return say(PartyStep::Join, L"JOIN", L"");
}

const party::Game* PartyFind(const party::Snapshot& now, const std::string& id) {
    for (const auto& g : now.games)
        if (g.id == id) return &g;
    return nullptr;
}

struct PartyRun {  // a game of the party that was joined from here: its address is given back when it closes
    unsigned run = 0;
    std::string id;
};
std::vector<PartyRun> g_partyRuns;

// The key that the party has for this PC goes into the game. False: that did not work.
bool PartyStoreKey(const games::Game& mine, std::string* key) {
    const partykeys::Put did = partykeys::Store(mine, *key);
    partykeys::Wipe(key);
    if (did != partykeys::Put::Same) util::Log(std::string("party: the key of this PC for ") + mine.profile->id + (did == partykeys::Put::Stored ? " was put in the game" : " could not be put in the game"));
    return did != partykeys::Put::Failed;
}

// In the background, for guests and host alike: every game here that takes a key gets the one of this PC. Once per party and game.
void PartyManageKeys() {
    static std::string code;
    static std::set<std::string> done;
    if (g_macOn || !partyui::InParty()) return;
    const party::Snapshot now = partyui::Use().now();
    if (now.code != code) code = now.code, done.clear();
    if (now.state != party::State::Online) return;
    for (const auto& g : g_games) {
        if (!g.profile || done.count(g.profile->id) || !partykeys::Takes(g.profile->id) || !partykeys::Ready(g)) continue;
        std::string key;
        const partyui::KeyAnswer a = partyui::Use().askKey(g.profile->id, &key);
        if (a == partyui::KeyAnswer::Waiting) continue;  // kKeys comes back here
        if (a == partyui::KeyAnswer::Given) PartyStoreKey(g, &key);
        done.insert(g.profile->id);
    }
}

// JOIN: normally the key is there already. A game without any key waits a moment for it. True: the game can start now. *line: what the
// player hears about it, only when he has to do something.
bool PartyKey(const party::Game& g, int index, ULONGLONG until, std::string* line) {
    const games::Game& mine = g_games[index];
    if (g_macOn || !partykeys::Ready(mine)) return true;
    const std::string name = util::N(PartyGameName(g.game));
    std::string key;
    partyui::KeyAnswer a = partyui::Use().askKey(g.game, &key);
    if (a == partyui::KeyAnswer::Waiting) {
        if (partykeys::HasOwn(mine) || (until && GetTickCount64() >= until)) return true;  // without one: the game asks for it, as always
        if (!until) SetTimer(g_wnd, kTimerPartyKey, 8000, nullptr);
        g_want = {g.id, g.hostName, until ? until : GetTickCount64() + 7500};
        return false;
    }
    if (a == partyui::KeyAnswer::Given) {
        if (!PartyStoreKey(mine, &key)) *line = "The CD key from the party could not be put in " + name;
    } else if (a == partyui::KeyAnswer::NoneLeft && !partykeys::HasOwn(mine)) {
        *line = "The party has no CD key left for " + name + ": ask who hosts";
        util::Log("party: no key left for " + g.game);
    }
    partykeys::Wipe(&key);
    return true;
}

void PartyConnect(const party::Game& g, int index, ULONGLONG waited = 0) {
    std::string aboutKey;
    if (!PartyKey(g, index, waited, &aboutKey)) return;
    std::wstring password;
    if (g.password && games::AddressJoinPassword(g_games[index])) {
        std::string unused;
        int button = 0;
        if (!AskText(1, L"Password", L"Password for " + PartyGameName(g.game) + L":", &unused, &password, &button) || button != IDOK) return;
        index = FindInstalled(g.game);  // the list can change while the question is open
        if (index < 0) return;
    }
    std::string address, why;
    if (!partyui::Use().open(g.id, &address, &why)) {
        g_status = why;
        return;
    }
    std::wstring args;
    games::Env env;
    if (!games::AddressJoin(g_games[index], address, password, &args, &env)) {
        partyui::Use().close(g.id);
        g_status = "This version of the game cannot be joined from TwoFly";
        return;
    }
    if (StartGame(index, args, env, "Joining")) {
        g_partyRuns.push_back({g_lastRun, g.id});
        if (!aboutKey.empty()) g_status = aboutKey;
    }
    else partyui::Use().close(g.id);
}

void PartyJoin(const std::string& id) {
    const party::Snapshot now = partyui::Use().now();
    const party::Game* g = PartyFind(now, id);
    g_want = {};
    if (!g) {
        g_status = "This game is not open any more";
        return;
    }
    const PartyLook l = LookAtGame(*g);
    if (l.step == PartyStep::Join) return PartyConnect(*g, l.game);
    if (l.step != PartyStep::Get && l.step != PartyStep::Update) return;
    g_status.clear();
    if (l.step == PartyStep::Get) {
        if (!download::Get(l.offer)) g_status = "Another TwoFly window is downloading already";
        else g_want = {id, g->hostName, true};
        RefreshOffers();
    } else {
        UpdateGame(l.game);
        if (g_gameUpdating.count(l.game)) g_want = {id, g->hostName, true};
    }
}

// The game that waits for its download or update: joined when that is over. read: the version of this one was just read again.
void PartyGoOn(int read = -1) {
    if (g_want.id.empty() || !IsWindowEnabled(g_wnd)) return;
    const party::Snapshot now = partyui::Use().now();
    const party::Game* g = PartyFind(now, g_want.id);
    if (!g) {
        if (now.state == party::State::Reconnecting || now.state == party::State::Connecting) return;  // it can come back
        g_want = {};
        return;
    }
    const ULONGLONG waited = g_want.key;
    g_want.key = 0;
    const PartyLook l = LookAtGame(*g);
    if (l.step == PartyStep::Join) {
        g_want = {};
        const std::string name = util::N(PartyGameName(g->game));
        if (Playing()) g_status = name + " is ready: press JOIN when you are done playing";
        else util::Log("party: " + name + " is ready, joining"), PartyConnect(*g, l.game, waited);
        partyui::Changed(~0u);
    } else if (l.step == PartyStep::Get || (l.step == PartyStep::Update && (read == l.game || g_gameUpdErr.count(l.game)))) {
        g_want = {};  // cancelled, failed, or not new enough after the update: the row says it, and the button is there again
    }
}

// ---- HOST

struct PartyHosted {
    unsigned run = 0;  // Running::id, 0 = nothing is hosted
    std::string game, version, id;  // id: party::Game, "" = not shown yet
    std::string last;  // what the others were told
    bool asking = false;
};
PartyHosted g_hosted;

struct PartyAnswer {  // of the hosted game on this PC
    unsigned run = 0;
    party::Hosted hosted;
};

// getinfo, as in servers.cpp, but only on this PC and only to the ports of this game.
void AskHosted(HWND wnd, unsigned run, const PartyGame& game, const std::string& version, unsigned short first) {
    auto* a = new PartyAnswer;
    a->run = run, a->hosted.game = game.id, a->hosted.version = version;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const DWORD wait = 700;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait);
    for (int i = 0; i < game.ports; ++i) {
        sockaddr_in to{};
        to.sin_family = AF_INET, to.sin_addr.s_addr = htonl(INADDR_LOOPBACK), to.sin_port = htons((unsigned short)(first + i));
        sendto(s, "\xff\xff\xff\xffgetinfo party", 17, 0, (sockaddr*)&to, sizeof to);
    }
    for (int n = 0; n < 8 && !a->hosted.port; ++n) {
        char buf[2048];
        sockaddr_in from{};
        int size = sizeof from;
        const int got = recvfrom(s, buf, sizeof buf, 0, (sockaddr*)&from, &size);
        if (got < 0 && WSAGetLastError() == WSAECONNRESET) continue;  // nobody on one of the ports
        if (got <= 0) break;
        const std::string text(buf, got);
        const size_t at = text.find("infoResponse");
        if (at == std::string::npos || from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
        std::map<std::string, std::string> v;
        const auto parts = Split(text.substr(text.find('\\', at) == std::string::npos ? text.size() : text.find('\\', at) + 1), '\\');
        for (size_t i = 0; i + 1 < parts.size(); i += 2) v[parts[i]] = parts[i + 1];
        const int protocol = std::atoi(v["protocol"].c_str());
        if (protocol < game.protocolLow || protocol > game.protocolHigh) continue;
        a->hosted.port = ntohs(from.sin_port);
        a->hosted.map = v["mapname"], a->hosted.mode = servers::ModeName(game.id, v["gametype"]);
        a->hosted.name = servers::ToUtf8(v["hostname"]);
        a->hosted.players = std::max(0, std::atoi(v["clients"].c_str())), a->hosted.max = std::max(0, std::atoi(v["sv_maxclients"].c_str()));
        a->hosted.password = v["pswrd"] == "1";
    }
    closesocket(s);
    WSACleanup();
    if (!PostMessageW(wnd, WM_PARTYHOST, 0, (LPARAM)a)) delete a;
}

void PartyStopHosting() {
    if (!g_hosted.id.empty()) partyui::Use().withdraw(g_hosted.id), util::Log("party: the hosted game is closed");
    g_hosted = {};
    KillTimer(g_wnd, kTimerParty);
}

void PartyHostAnswer(const PartyAnswer& a) {
    if (a.run != g_hosted.run || !g_hosted.run) return;
    g_hosted.asking = false;
    if (!a.hosted.port || !partyui::InParty()) return;  // still loading, or changing the map
    const party::Hosted& h = a.hosted;
    const party::Snapshot now = partyui::Use().now();
    const std::string is = h.map + "\n" + h.mode + "\n" + h.name + "\n" + std::to_string(h.players) + "\n" + std::to_string(h.max) + "\n" + std::to_string(h.port);
    if (is == g_hosted.last && PartyFind(now, g_hosted.id)) return;
    const bool fresh = g_hosted.id.empty();
    g_hosted.id = partyui::Use().announce(h);
    if (g_hosted.id.empty()) return;  // no party now: again at the next look
    g_hosted.last = is;
    if (fresh) util::Log("party: the hosted game is open to the party"), g_status = "Your game is open: everybody in the party can join";
    partyui::Changed(~0u);
}

void PartyTick() {  // every few seconds while this PC hosts
    if (!g_hosted.run) return;
    const bool there = std::any_of(g_runs.begin(), g_runs.end(), [](const Running& r) { return r.id == g_hosted.run && r.playing; });
    if (!there) return PartyStopHosting(), partyui::Changed(~0u);
    if (g_hosted.asking) return;
    g_hosted.asking = true;
    std::thread(AskHosted, g_wnd, g_hosted.run, *PartyGameOf(g_hosted.game), g_hosted.version, partyui::Use().firstPort).detach();
}

void PartyHosting(int index, unsigned run) {  // the HOST form has started it for the party
    PartyStopHosting();
    g_hosted.run = run, g_hosted.game = g_games[index].profile->id, g_hosted.version = g_games[index].localVersion;
    SetTimer(g_wnd, kTimerParty, 2500, nullptr);
    g_status = util::N(PartyGameName(g_hosted.game)) + " is starting: the party sees it as soon as it is open";
}

// ---- the keys of the owner

// Tells the party what this player hands out: once per party, and after a change.
void PartyOfferKeys(bool changed) {
    static std::string told;
    const std::string code = partyui::InParty() ? partyui::Use().now().code : "";
    if (code.empty()) told.clear();
    if (code.empty() || (code == told && !changed)) return;
    told = code;
    for (const auto& p : games::Profiles()) {
        if (!partykeys::Takes(p.id)) continue;
        std::vector<std::string> keys = partykeys::Load(p.id);
        if (!keys.empty() || changed) partyui::Use().offerKeys(p.id, keys);
        partykeys::Wipe(&keys);
    }
}

// The one place where the owner's keys can be seen, and only after "Show my keys".
void KeysDialog(const std::string& game) {
    const bool test = Env(L"TWOFLY_TESTMODE") == L"1";
    enum { kAdd = IDOK, kShow = 20, kRemove, kList };
    RegisterDlg();
    DlgState st;
    g_dlg = &st;
    RECT wr, cr;
    GetWindowRect(g_wnd, &wr);
    const int w = S(480), hgt = S(420);
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME, L"TwoFlyDlg", (L"CD keys for your guests: " + PartyGameName(game)).c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             (wr.left + wr.right - w) / 2, (wr.top + wr.bottom - hgt) / 2, w, hgt, g_wnd, nullptr, g_inst, nullptr);
    GetClientRect(d, &cr);
    auto make = [&](const wchar_t* cls, const wchar_t* t, DWORD style, int x, int y, int cw, int ch, int id) {
        HWND c = CreateWindowExW(0, cls, t, WS_CHILD | WS_VISIBLE | style, x, y, cw, ch, d, (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_fBody, TRUE);
        return c;
    };
    const int pad = S(16), inner = cr.right - 2 * pad, bw = S(130), bh = S(30), by = cr.bottom - pad - bh;
    make(L"STATIC", L"Every guest gets one of these when he joins. Type or paste your own keys, one on a line:", 0, pad, S(12), inner, S(40), -1);
    HWND edit = make(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL, pad, S(56), inner, S(84), 11);
    make(L"BUTTON", L"Add", WS_TABSTOP, pad, S(148), bw, bh, kAdd);
    HWND say = make(L"STATIC", L"", SS_CENTERIMAGE, pad + bw + S(12), S(148), inner - bw - S(12), bh, -1);
    HWND list = make(L"LISTBOX", L"", WS_BORDER | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, pad, S(192), inner, by - S(204), kList);
    ShowWindow(list, SW_HIDE);
    HWND show = make(L"BUTTON", L"Show my keys", WS_TABSTOP, pad, by, bw, bh, kShow), remove = make(L"BUTTON", L"Remove", WS_TABSTOP, pad + bw + S(8), by, bw, bh, kRemove);
    ShowWindow(remove, SW_HIDE);
    make(L"BUTTON", L"Close", WS_TABSTOP, cr.right - pad - S(110), by, S(110), bh, IDCANCEL);

    std::vector<std::string> keys = partykeys::Load(game);
    bool shown = false;
    auto fill = [&](const std::wstring& news) {
        std::map<int, std::wstring> who;  // number of the key -> who has it
        for (const auto& h : partyui::Use().keyHolders())
            if (h.game == game) who[h.number] = partyui::Plain(h.name, party::kMaxName);
        const size_t given = who.size();
        std::wstring t = news + (keys.empty() ? L"No keys yet." : std::to_wstring(keys.size()) + (keys.size() == 1 ? L" key" : L" keys") + (given ? L", " + std::to_wstring(given) + L" in use" : L"") + L".");
        SetWindowTextW(say, t.c_str());
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        int number = 0;
        for (const auto& k : keys) {
            if (!shown) break;
            std::wstring line;
            for (size_t i = 0; i < k.size(); ++i) line += (i && i % 4 == 0 ? L"-" : L"") + std::wstring(1, (wchar_t)k[i]);
            if (who.count(++number)) line += L"   " + who[number];
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line.c_str());
            SecureZeroMemory(&line[0], line.size() * sizeof(wchar_t));
        }
        ShowWindow(list, shown ? SW_SHOWNA : SW_HIDE);
        ShowWindow(remove, shown ? SW_SHOWNA : SW_HIDE);
        SetWindowTextW(show, shown ? L"Hide my keys" : L"Show my keys");
        if (test) util::Log("keys dialog: " + util::N(t));
    };
    fill(L"");
    ShowWindow(d, test ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!test) SetFocus(edit);
    EnableWindow(g_wnd, FALSE);
    if (test) g_readDlg = d;  // for a picture, with made-up keys
    bool quit = false;
    MSG m;
    for (;;) {
        if (GetMessageW(&m, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        // DlgProc only knows OK and Cancel: the other buttons are read here.
        int button = 0;
        if (!IsDialogMessageW(d, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (st.done) button = st.button, st.done = false;
        if (!button) continue;
        if (button == IDCANCEL) break;
        std::vector<std::string> before = keys;
        std::wstring news;
        if (button == kShow) shown = !shown;
        else if (button == kAdd) {
            std::wstring typed = GetText(edit);
            std::string text = util::N(typed);
            int bad = 0;
            const int added = partykeys::Add(game, text, &keys, &bad);
            if (!typed.empty()) SecureZeroMemory(&typed[0], typed.size() * sizeof(wchar_t));
            partykeys::Wipe(&text);
            const bool many = keys.size() > partykeys::kMost;
            for (; keys.size() > partykeys::kMost; keys.pop_back()) partykeys::Wipe(&keys.back());
            if (!bad) SetWindowTextW(edit, L"");
            news = many ? std::to_wstring(partykeys::kMost) + L" keys is the most. " : bad ? std::to_wstring(bad) + (bad == 1 ? L" line is no key. " : L" lines are no key. ") : added ? L"Added. " : L"";
        } else if (button == kRemove) {
            const int i = (int)SendMessageW(list, LB_GETCURSEL, 0, 0);
            if (i >= 0 && i < (int)keys.size()) partykeys::Wipe(&keys[i]), keys.erase(keys.begin() + i);
        }
        if (keys != before) {
            if (!partykeys::Save(game, keys)) keys = before, news = L"Your keys could not be saved. ";
            else PartyOfferKeys(true);
        }
        partykeys::Wipe(&before);
        fill(news);
    }
    partykeys::Wipe(&keys);
    g_dlg = nullptr;
    g_readDlg = nullptr;
    if (quit) return PostQuitMessage(0);
    SetWindowTextW(edit, L"");
    EnableWindow(g_wnd, TRUE);
    DestroyWindow(d);
    if (!test) SetForegroundWindow(g_wnd);
}

// ---- after every change of what runs here

void PartyRuns() {
    static std::string told;
    std::string plays;
    if (const Running* r = Playing())
        if (r->game >= 0 && r->game < (int)g_games.size() && g_games[r->game].profile) plays = g_games[r->game].profile->id;
    if (plays != told) partyui::Use().playing(told = plays);
    for (size_t i = 0; i < g_partyRuns.size();) {
        const bool open = std::any_of(g_runs.begin(), g_runs.end(), [&](const Running& r) { return r.id == g_partyRuns[i].run; });
        if (open) {
            ++i;
            continue;
        }
        const std::string id = g_partyRuns[i].id;
        g_partyRuns.erase(g_partyRuns.begin() + (long)i);
        if (std::none_of(g_partyRuns.begin(), g_partyRuns.end(), [&](const PartyRun& r) { return r.id == id; })) partyui::Use().close(id);
    }
    if (g_hosted.run) PartyTick();
}

// ---- the games on this network that are not in the party

std::vector<partyui::LanGame> PartyLan() {
    std::vector<partyui::LanGame> out;
    const party::Snapshot now = partyui::Use().now();
    for (size_t i = 0; i < g_servers.size(); ++i) {
        const Row& r = g_servers[i];
        if (r.source != servers::kLan) continue;
        // A game of the party answers here too, when its host is on this network.
        const bool known = std::any_of(now.games.begin(), now.games.end(), [&](const party::Game& g) { return g.game == r.game && g.name == r.name; });
        if (known || out.size() >= 30) continue;
        partyui::LanGame g;
        g.arg = (int)i;
        g.title = PartyGameName(r.game);
        g.line = partyui::Plain(r.name, 40);
        const std::wstring map = PartyMapName(r.game, r.map);
        if (!map.empty()) g.line += (g.line.empty() ? L"" : L"  \x00B7  ") + map;
        if (r.players >= 0) g.line += (g.line.empty() ? L"" : L"  \x00B7  ") + std::to_wstring(r.players) + (r.max ? L" of " + std::to_wstring(r.max) : L"") + L" players";
        out.push_back(g);
    }
    return out;
}

void CreateParty() {
    partyui::Tools t;
    t.s = S, t.fill = Fill, t.round = Round, t.width = TextWidth;
    t.text = [](HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF c, UINT flags) { return Text(dc, s, r, f, c, flags); };
    t.hit = [](const RECT& r, int arg) { AddHit(r, kParty, arg); };
    t.card = &g_fCard, t.body = &g_fBody, t.small_ = &g_fSmall, t.link = &g_fSmallU, t.button = &g_fButton, t.big = &g_fBig;
    partyui::Calls c;
    c.row = [](const party::Game& g) { return LookAtGame(g).row; };
    c.joinGame = PartyJoin;
    c.lan = PartyLan;
    c.joinLan = [](int i) {
        if (i < 0 || i >= (int)g_servers.size() || g_servers[i].source != servers::kLan) return;
        const Row r = g_servers[i];
        JoinAddress(r.game, r.address.empty() ? r.key : r.address, r.name, r.pw);
    };
    c.lookAgain = [] { ScanServers(); };
    c.host = [] { g_hostOwn = false, Go(kHost); };
    c.addLink = [] { DoAction(Hit{{}, kLinkEdit, 0}, false); };
    c.gameName = PartyGameName;
    c.mapName = PartyMapName;
    c.online = [] { return download::List() != download::ListState::Offline; };
    c.ask = [](const std::wstring& q) { return Env(L"TWOFLY_TESTMODE") == L"1" ? Env(L"TWOFLY_TEST_ANSWER") == L"yes" : AskYesNo(q, L"TwoFly", MB_ICONQUESTION); };
    c.seen = [] { return Env(L"TWOFLY_TESTMODE") == L"1" ? Env(L"TWOFLY_TEST_AWAY").empty() : GetForegroundWindow() == g_wnd; };
    c.copy = [](const std::string& text) {
        if (Env(L"TWOFLY_TESTMODE") == L"1") return util::Log("test: would copy a text");
        CopyText(W(text));
    };
    c.layout = LayoutControls;
    partyui::Create(g_wnd, g_inst, t, c);
}
