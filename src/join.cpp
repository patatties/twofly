#include "join.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "games.h"
#include "util.h"

namespace join {

// ---------------------------------------------------------------- the columns per game

// What each game sends (read in its own source, December 2026):
// - CoD4:  getinfo (LAN, internet): hostname mapname gametype game/mod clients sv_maxclients g_humanplayers pswrd
//          shortversion; Steam: host map gt cl max pw ver (no mod, no bots).
// - CoD2:  getinfo: the same without g_humanplayers and shortversion (the version follows from protocol);
//          Steam: name map gt pl max pw ver.
// - Death Rally: LAN advert and Steam: host races money weapons players open ver pw; Steam also state. No map:
//          the tracks are drawn by the game and not sent.
// - Generals: LAN announce: name, in progress, map, starting cash, superweapon limit, slots; 0.9.8+ also a title
//          and a password flag. Steam: only the online lobby (a room) and friends who host. The version goes out as
//          a checksum only, and only over Steam: no column.
// - GTA2:  LAN answer: name people max started map password version; Steam also mode. The score limit is not sent.
// - FIFA 98: Steam: name mode players ver. No password, no map; LAN games send no details and are not listed.
// - SWAT 4 (0.1.3): Steam: title (swat4 or tss, the expansion) and ver only, so the name is the host's Steam name.
//          Not the players either: joiners do not stay in the lobby. LAN games are not listed.
// - FlatOut 2 (up to 0.1.2): Steam: only its tag and the host. LAN games are not listed.
// The optional columns of these two are the lobby keys that TwoFly asks them for in gamesdev-tracker (name map mode
// players max pw; FlatOut 2 also cars laps state): they show as soon as a game sends them.
const View& ViewOf(const std::string& game) {
    static const std::vector<View> views = {
        {"all",
         {{kGame, L"GAME", 84, 74, 0, 9},
          {kName, L"NAME", 250, 150, 3, 9},
          {kMap, L"MAP", 140, 90, 1, 6},
          {kMode, L"GAME TYPE", 130, 90, 1, 5},
          {kPlayers, L"PLAYERS", 76, 74, 0, 8},
          {kPing, L"PING", 56, 52, 0, 4},
          {kSource, L"SOURCE", 72, 64, 0, 7},
          {kFriend, L"FRIEND", 110, 70, 0, 3}},
         kNotFull | kNotEmpty | kNoPassword, L"name or map"},
        {"cod4",
         {{kName, L"NAME", 200, 130, 3, 9},
          {kMap, L"MAP", 130, 90, 1, 8, kMenu, L"Map"},
          {kMode, L"GAME TYPE", 96, 82, 0, 8, kMenu, L"Game type"},
          {kMod, L"MOD", 96, 70, 0, 7, kModMenu, L"Mod"},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9},
          {kBots, L"BOTS", 56, 54, 0, 4},
          {kPing, L"PING", 54, 52, 0, 6, kAtMost, L"Ping"},
          {kPass, L"PW", 44, 40, 0, 5},
          {kVersion, L"VERSION", 66, 64, 0, 3, kMenu, L"Version"},
          {kFriend, L"FRIEND", 76, 66, 0, 2},
          {kSource, L"SOURCE", 66, 62, 0, 7}},
         kNotFull | kNotEmpty | kNoPassword | kNoBots, L"name or map"},
        {"cod2",
         {{kName, L"NAME", 210, 130, 3, 9},
          {kMap, L"MAP", 130, 90, 1, 8, kMenu, L"Map"},
          {kMode, L"GAME TYPE", 100, 82, 0, 8, kMenu, L"Game type"},
          {kMod, L"MOD", 110, 70, 0, 7, kModMenu, L"Mod"},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9},
          {kPing, L"PING", 54, 52, 0, 6, kAtMost, L"Ping"},
          {kPass, L"PW", 44, 40, 0, 5},
          {kVersion, L"VERSION", 70, 64, 0, 3, kMenu, L"Version"},
          {kFriend, L"FRIEND", 90, 66, 0, 2},
          {kSource, L"SOURCE", 66, 62, 0, 7}},
         kNotFull | kNotEmpty | kNoPassword, L"name or map"},
        {"deathrally",
         {{kName, L"HOST", 180, 120, 3, 9},
          {kRaces, L"RACES", 70, 64, 0, 8, kMenu, L"Races"},
          {kMoney, L"CASH", 104, 94, 0, 7, kMenu, L"Starting cash"},
          {kWeapons, L"WEAPONS", 80, 74, 0, 7, kMenu, L"Weapons"},
          {kPlayers, L"PLAYERS", 78, 74, 0, 9},
          {kStatus, L"STATUS", 80, 70, 0, 6, kMenu, L"Status"},
          {kPass, L"PW", 48, 40, 0, 5},
          {kVersion, L"VERSION", 76, 64, 0, 4, kMenu, L"Version"},
          {kFriend, L"FRIEND", 110, 66, 1, 2},
          {kSource, L"SOURCE", 66, 56, 0, 5}},
         kNotFull | kNoPassword, L"name"},
        {"generals",
         {{kName, L"NAME", 190, 120, 3, 9},
          {kMap, L"MAP", 170, 100, 2, 8, kMenu, L"Map"},
          {kMoney, L"CASH", 100, 94, 0, 7, kMenu, L"Starting cash"},
          {kSuper, L"SUPERWEAPONS", 116, 112, 0, 6, kMenu, L"Superweapons"},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9},
          {kBots, L"BOTS", 56, 54, 0, 3},
          {kStatus, L"STATUS", 76, 66, 0, 7, kMenu, L"Status"},
          {kPass, L"PW", 44, 40, 0, 4},
          {kFriend, L"FRIEND", 90, 66, 0, 2},
          {kSource, L"SOURCE", 60, 54, 0, 5}},
         kNotFull | kNoPassword, L"name or map"},
        {"gta2",
         {{kName, L"NAME", 200, 130, 3, 9},
          {kMap, L"MAP", 170, 100, 2, 8, kMenu, L"Map"},
          {kMode, L"GAME TYPE", 110, 84, 0, 7, kMenu, L"Game type"},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9},
          {kStatus, L"STARTED", 80, 78, 0, 6, kMenu, L"Started"},
          {kPass, L"PW", 48, 40, 0, 5},
          {kVersion, L"VERSION", 76, 64, 0, 4, kMenu, L"Version"},
          {kFriend, L"FRIEND", 100, 66, 0, 2},
          {kSource, L"SOURCE", 62, 54, 0, 5}},
         kNotFull | kNoPassword, L"name or map"},
        {"fifa98",
         {{kName, L"HOST", 220, 130, 2, 9},
          {kMode, L"MATCH TYPE", 180, 130, 1, 8, kMenu, L"Match type"},
          {kPlayers, L"PLAYERS", 90, 74, 0, 9},
          {kVersion, L"VERSION", 90, 64, 0, 5, kMenu, L"Version"},
          {kFriend, L"FRIEND", 140, 66, 1, 3},
          {kSource, L"SOURCE", 70, 56, 0, 5}},
         kNotFull, L"name"},
        {"swat4",
         {{kName, L"HOST", 260, 140, 2, 9},
          {kEdition, L"GAME", 160, 150, 1, 8, kMenu, L"Game"},
          {kMap, L"MAP", 150, 90, 1, 7, kMenu, L"Map", true},
          {kMode, L"GAME TYPE", 120, 84, 0, 6, kMenu, L"Game type", true},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9, kNoFilter, nullptr, true},
          {kPass, L"PW", 44, 40, 0, 4, kNoFilter, nullptr, true},
          {kVersion, L"VERSION", 80, 64, 0, 5, kMenu, L"Version"},
          {kFriend, L"FRIEND", 120, 66, 1, 3},
          {kSource, L"SOURCE", 66, 56, 0, 5}},
         kNotFull | kNoPassword, L"name or map"},
        {"flatout2",
         {{kName, L"HOST", 200, 120, 2, 9},
          {kMap, L"TRACK", 150, 90, 1, 8, kMenu, L"Track", true},
          {kMode, L"RACE TYPE", 100, 84, 0, 7, kMenu, L"Race type", true},
          {kCars, L"CARS", 80, 60, 0, 6, kMenu, L"Cars", true},
          {kLaps, L"LAPS", 54, 48, 0, 6, kMenu, L"Laps", true},
          {kPlayers, L"PLAYERS", 76, 74, 0, 9, kNoFilter, nullptr, true},
          {kStatus, L"STATUS", 76, 66, 0, 5, kMenu, L"Status", true},
          {kPass, L"PW", 44, 40, 0, 4, kNoFilter, nullptr, true},
          {kVersion, L"VERSION", 76, 64, 0, 3, kMenu, L"Version", true},
          {kFriend, L"FRIEND", 110, 66, 1, 2},
          {kSource, L"SOURCE", 66, 56, 0, 5}},
         kNotFull | kNoPassword, L"name or track"},
    };
    for (const auto& v : views)
        if (game == v.id) return v;
    return views[0];
}

const std::vector<ToggleInfo>& Toggles() {
    static const std::vector<ToggleInfo> t = {
        {kNotFull, "notfull", "nietvol", L"Not full"},
        {kNotEmpty, "notempty", "nietleeg", L"Not empty"},
        {kNoBots, "nobots", "zonderbots", L"No bots"},
        {kNoPassword, "nopassword", "zonderww", L"No password"},
    };
    return t;
}

const Column* View::Find(Col c) const {
    for (const auto& k : columns)
        if (k.col == c) return &k;
    return nullptr;
}

const char* ColKey(Col c) {
    static const char* const keys[kColCount] = {"game",         "name",   "map",     "mode",   "mod",   "players",
                                                "bots",         "ping",   "password", "races", "money", "weapons",
                                                "superweapons", "status", "version", "friend", "source", "edition",
                                                "cars", "laps"};
    return c >= 0 && c < kColCount ? keys[c] : "";
}

// The Dutch keys of 0.2.3 and older (twofly.ini, test switches).
static const char* OldColKey(Col c) {
    static const char* const keys[kColCount] = {"game",        "naam",   "map",    "mode",   "mod",       "spelers",
                                                "bots",        "ping",   "ww",     "races",  "startgeld", "wapens",
                                                "superwapens", "status", "versie", "vriend", "bron", "edition",
                                                "cars", "laps"};
    return c >= 0 && c < kColCount ? keys[c] : "";
}

Col ColFromKey(const std::string& key) {
    for (int c = 0; c < kColCount; ++c)
        if (key == ColKey((Col)c) || key == OldColKey((Col)c)) return (Col)c;
    return kNoCol;
}

const char* ShortName(const std::string& id) {
    static const std::pair<const char*, const char*> names[] = {
        {"cod4", "CoD4"}, {"cod2", "CoD2"}, {"deathrally", "Death Rally"},
        {"generals", "Generals"}, {"gta2", "GTA2"}, {"fifa98", "FIFA 98"}, {"swat4", "SWAT 4"},
        {"flatout2", "FlatOut 2"}, {"velvet", "Velvet Table"}, {"ut2004", "UT2004"}, {"mw2", "MW2"},
        {"l4d2", "L4D2"}, {"r6v2", "R6 Vegas 2"}, {"halflife", "Half-Life"}};
    for (const auto& n : names)
        if (id == n.first) return n.second;
    return "?";
}

// ---------------------------------------------------------------- values

namespace {

// A filter value as TwoFly 0.2.3 and older saved it (the Dutch text in the list) -> the id used now.
std::string FromOldValue(Col c, const std::string& v) {
    if (c == kMoney) {  // "$10.000"
        std::string digits;
        for (char ch : v)
            if (ch >= '0' && ch <= '9') digits += ch;
        return digits;
    }
    if (c != kMod && c != kWeapons && c != kSuper && c != kStatus) return v;
    static const std::pair<const char*, const char*> names[] = {
        {"Ja", "yes"},   {"Nee", "no"},         {"Aan", "on"},   {"Uit", "off"},    {"Beperkt", "limited"},
        {"Vrij", "unlimited"}, {"Vol", "full"}, {"Bezig", "busy"}, {"Open", "open"}, {"Lobby", "lobby"}};
    for (const auto& n : names)
        if (_stricmp(v.c_str(), n.first) == 0) return n.second;
    return v;
}

int Num(const Row& r, Col c) {
    switch (c) {
        case kPlayers: return r.players;
        case kBots: return r.bots;
        case kPing: return r.ping;
        case kPass: return r.pw ? 1 : 0;
        case kRaces: return r.races;
        case kMoney: return r.money;
        case kLaps: return r.laps;
        default: return -1;
    }
}
bool IsNumber(Col c) {
    return c == kPlayers || c == kBots || c == kPing || c == kPass || c == kRaces || c == kMoney || c == kLaps;
}

int SourceOrder(int s) { return s == servers::kSteam ? 0 : s == servers::kLan ? 1 : s == servers::kInternet ? 2 : 3; }

int Sign(int a, int b) { return a < b ? -1 : a > b; }

int CompareVersionText(const std::string& a, const std::string& b) {
    auto digit = [](const std::string& s) { return !s.empty() && s[0] >= '0' && s[0] <= '9'; };
    if (digit(a) != digit(b)) return digit(a) ? -1 : 1;  // "x21" (CoD4x) after the plain numbers
    if (digit(a))
        if (int c = games::CompareVersions(a, b)) return c;
    return _stricmp(a.c_str(), b.c_str());
}

int Compare(const Row& a, const Row& b, Col c) {
    if (c == kSource) return Sign(SourceOrder(a.source), SourceOrder(b.source));
    if (IsNumber(c)) {
        int s = Sign(Num(a, c), Num(b, c));
        return s || c != kPlayers ? s : Sign(a.max, b.max);
    }
    if (c == kVersion) return CompareVersionText(a.ver, b.ver);
    return _wcsicmp(util::W(Value(a, c)).c_str(), util::W(Value(b, c)).c_str());
}

bool Missing(const Row& r, Col c) { return c != kPass && Value(r, c).empty(); }

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

}  // namespace

std::string Label(Col c, const std::string& id) {
    if (id.empty()) return {};
    if (c == kMoney) return "$" + util::Thousands(std::strtoull(id.c_str(), nullptr, 10));  // as in the HOST form
    if (c == kEdition) return id == "swat4" ? "SWAT 4" : id == "tss" ? "Stetchkov Syndicate" : id;
    if (c == kCars || c == kWeapons || c == kSuper || c == kStatus || c == kPass || (c == kMod && (id == "yes" || id == "no"))) {
        std::string s = id;
        s[0] = (char)std::toupper((unsigned char)s[0]);
        return s;
    }
    return id;
}

std::string Value(const Row& r, Col c) { return Label(c, Id(r, c)); }

std::string Id(const Row& r, Col c) {
    auto num = [](int v) { return v < 0 ? std::string() : std::to_string(v); };
    switch (c) {
        case kGame: return ShortName(r.game);
        case kName: return r.name.empty() ? r.key : r.name;
        case kMap: return r.map;
        case kMode: return r.mode;
        case kMod: return r.modded;
        case kPlayers: return r.players < 0 ? "" : num(r.players) + (r.max > 0 ? "/" + num(r.max) : "");
        case kBots: return num(r.bots);
        case kPing: return num(r.ping);
        case kPass: return r.pw ? "yes" : "";
        case kRaces: return num(r.races);
        case kMoney: return num(r.money);
        case kWeapons: return r.weapons < 0 ? "" : r.weapons ? "on" : "off";
        case kSuper: return r.superLimit < 0 ? "" : r.superLimit ? "limited" : "unlimited";
        case kStatus: return r.status;
        case kEdition: return r.edition;
        case kCars: return r.cars;
        case kLaps: return num(r.laps);
        case kVersion: return r.ver;
        case kFriend: return r.friendName;
        case kSource:
            return r.source == servers::kSteam ? "Steam"
                   : r.source == servers::kLan ? "LAN"
                   : r.source == servers::kInternet ? "Internet" : "offline";
        default: return {};
    }
}

// ---------------------------------------------------------------- filters

void State::ClearFilters() {
    pick.clear();
    toggles = 0;
    search.clear();
}

bool Active(const View& v, const State& s) {
    if ((s.toggles & v.toggles) || !s.search.empty()) return true;
    for (const auto& p : s.pick) {
        const Column* c = v.Find(p.first);
        if (c && c->filter != kNoFilter && !p.second.empty()) return true;
    }
    return false;
}

bool Matches(const View& v, const State& s, const Row& r) {
    for (const auto& p : s.pick) {
        const Column* c = v.Find(p.first);
        if (!c || c->filter == kNoFilter || p.second.empty()) continue;
        std::string have = Id(r, p.first);
        if (c->filter == kAtMost) {
            if (Num(r, p.first) > std::atoi(p.second.c_str())) return false;
        } else if (c->filter == kModMenu && p.second == "yes") {
            if (have.empty() || have == "no") return false;
        } else if (_stricmp(have.c_str(), p.second.c_str()) != 0) {
            return false;
        }
    }
    int t = s.toggles & v.toggles;
    if ((t & kNotFull) && r.max > 0 && r.players >= r.max) return false;
    if ((t & kNotEmpty) && r.players == 0) return false;  // unknown is not empty
    if ((t & kNoPassword) && r.pw) return false;
    if ((t & kNoBots) && r.bots > 0) return false;
    if (!s.search.empty()) {
        std::wstring needle = Lower(s.search);
        if (Lower(util::W(Value(r, kName))).find(needle) == std::wstring::npos &&
            (!v.Find(kMap) || Lower(util::W(r.map)).find(needle) == std::wstring::npos))
            return false;
    }
    return true;
}

std::vector<std::string> Choices(const std::vector<Row>& rows, Col c) {
    std::vector<Row> one;
    auto less = [](const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) < 0; };
    std::set<std::string, decltype(less)> seen(less);
    for (const auto& r : rows) {
        std::string t = Id(r, c);
        if (!t.empty() && !(c == kMod && (t == "no" || t == "yes")) && seen.insert(t).second) one.push_back(r);
    }
    std::stable_sort(one.begin(), one.end(), [c](const Row& a, const Row& b) { return Compare(a, b, c) < 0; });
    std::vector<std::string> out;
    for (const auto& r : one) out.push_back(Id(r, c));
    return out;
}

void Sort(const State& s, std::vector<Row>* rows) {
    std::stable_sort(rows->begin(), rows->end(), [&s](const Row& a, const Row& b) {
        bool fa = !a.friendName.empty(), fb = !b.friendName.empty();
        if (s.sort != kFriend && fa != fb) return fa;
        if (s.sort != kNoCol) {
            bool ma = Missing(a, s.sort), mb = Missing(b, s.sort);
            if (ma != mb) return mb;
            if (int c = Compare(a, b, s.sort)) return s.desc ? c > 0 : c < 0;
        }
        if (a.players != b.players) return a.players > b.players;
        if (a.ping != b.ping) return (unsigned)a.ping < (unsigned)b.ping;  // unknown (-1) last
        if (a.fav != b.fav) return a.fav;
        return SourceOrder(a.source) < SourceOrder(b.source);
    });
}

void SetFilter(const View& v, State* s, const std::string& key, const std::string& text) {
    if (key == "search" || key == "zoek") {
        s->search = util::W(text);
        return;
    }
    for (const auto& t : Toggles())
        if ((key == t.key || key == t.oldKey) && (v.toggles & t.bit))
            s->toggles = text == "1" ? s->toggles | t.bit : s->toggles & ~t.bit;
    const Column* c = v.Find(ColFromKey(key));
    if (!c || c->filter == kNoFilter) return;
    std::string value = FromOldValue(c->col, text);
    if (value.empty() || (c->filter == kAtMost && std::atoi(value.c_str()) <= 0)) s->pick.erase(c->col);
    else s->pick[c->col] = value;
}

// ---------------------------------------------------------------- twofly.ini

namespace {
std::wstring Section(const View& v) { return L"join." + util::W(v.id); }
}

void MigrateIni() {
    const wchar_t* file = L"twofly.ini";
    const std::wstring none = L"\x01";  // "not in the file", which is not the same as empty
    auto move = [&](const std::wstring& fromSec, const std::string& from, const std::wstring& toSec, const std::string& to) {
        if (fromSec == toSec && from == to) return;
        std::wstring old = util::IniGet(file, fromSec, util::W(from).c_str(), none.c_str());
        if (old == none) return;
        if (util::IniGet(file, toSec, util::W(to).c_str(), none.c_str()) == none)
            util::IniSet(file, toSec, util::W(to).c_str(), old);
        util::IniDeleteKey(file, fromSec, util::W(from).c_str());
    };
    for (const char* id : {"all", "cod4", "cod2", "deathrally", "generals", "gta2", "fifa98"}) {
        const View& v = ViewOf(id);
        std::wstring sec = Section(v), oldSec = std::string(id) == "all" ? L"join.alle" : sec;
        for (const char* k : {"sort", "desc"}) move(oldSec, k, sec, k);
        for (const auto& t : Toggles()) move(oldSec, t.oldKey, sec, t.key);
        for (const auto& c : v.columns)
            if (c.filter != kNoFilter) move(oldSec, OldColKey(c.col), sec, ColKey(c.col));
        move(oldSec, "zoek", sec, "search");
    }
}

State Load(const View& v) {
    State s;
    auto get = [&v](const std::string& k) {
        return util::N(util::IniGet(L"twofly.ini", Section(v), util::W(k).c_str()));
    };
    Col sort = ColFromKey(get("sort"));
    if (v.Find(sort)) s.sort = sort, s.desc = get("desc") == "1";
    for (const auto& t : Toggles()) SetFilter(v, &s, t.key, get(t.key));
    for (const auto& c : v.columns) SetFilter(v, &s, ColKey(c.col), get(ColKey(c.col)));
    SetFilter(v, &s, "search", get("search"));
    return s;
}

void Save(const View& v, const State& s) {
    auto set = [&v](const std::string& k, const std::string& val) {
        util::IniSet(L"twofly.ini", Section(v), util::W(k).c_str(), util::W(val));
    };
    set("sort", ColKey(s.sort));
    set("desc", s.desc ? "1" : "0");
    for (const auto& t : Toggles())
        if (v.toggles & t.bit) set(t.key, s.toggles & t.bit ? "1" : "0");
    for (const auto& c : v.columns) {
        if (c.filter == kNoFilter) continue;
        auto it = s.pick.find(c.col);
        set(ColKey(c.col), it == s.pick.end() ? "" : it->second);
    }
    set("search", util::N(s.search));
}

// ---------------------------------------------------------------- column widths

std::set<Col> Unsent(const View& v, const std::vector<Row>& rows) {
    std::set<Col> out;
    for (const auto& c : v.columns)
        if (c.optional && std::all_of(rows.begin(), rows.end(), [&c](const Row& r) { return Id(r, c.col).empty(); }))
            out.insert(c.col);
    return out;
}

std::vector<Placed> Place(const View& v, int room, const std::set<Col>& unsent) {
    std::vector<Placed> out;
    for (const auto& c : v.columns)
        if (!unsent.count(c.col)) out.push_back({&c, 0, c.width});
    auto sum = [&out](bool min) {
        int n = 0;
        for (const auto& p : out) n += min ? p.column->minWidth : p.column->width;
        return n;
    };
    while (out.size() > 1 && sum(true) > room)
        out.erase(std::min_element(out.begin(), out.end(),
                                   [](const Placed& a, const Placed& b) { return a.column->keep < b.column->keep; }));
    int want = sum(false), least = sum(true), grow = 0;
    for (const auto& p : out) grow += p.column->grow;
    int x = 0;
    for (auto& p : out) {
        const Column& c = *p.column;
        if (want > room)
            p.w = c.minWidth + (want > least ? (c.width - c.minWidth) * std::max(0, room - least) / (want - least) : 0);
        else if (grow)
            p.w = c.width + (room - want) * c.grow / grow;
        p.x = x;
        x += p.w;
    }
    return out;
}

}  // namespace join
