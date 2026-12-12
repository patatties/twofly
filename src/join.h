#pragma once
// The JOIN list, without the window: one row type, the columns and filters of every game, and sorting and
// filtering. The per-game table is at the top of join.cpp: it lists only what that game really sends (Steam
// lobby data, LAN answer, internet getinfo). A new field goes: servers.cpp / steamworker.cpp -> servers::Server
// -> Value() -> the table.
#include <map>
#include <set>
#include <string>
#include <vector>

#include "servers.h"

namespace join {

// One line in the list: a Steam lobby, a LAN/internet server or an offline favourite (source 0).
struct Row : servers::Server {
    std::string friendName, connect, lobby, owner;  // Steam
    bool online = true, fav = false;
};

enum Col {
    kGame, kName, kMap, kMode, kMod, kPlayers, kBots, kPing, kPass, kRaces, kMoney, kWeapons, kSuper, kStatus,
    kVersion, kFriend, kSource, kEdition, kCars, kLaps, kColCount, kNoCol = -1
};

enum FilterKind {
    kNoFilter,
    kMenu,     // "All" or one of the values in the list
    kModMenu,  // the same, plus "yes" (any mod) and "no"
    kAtMost    // "All" or a highest value (ping); rows that do not know the value stay
};

enum Toggle { kNotFull = 1, kNotEmpty = 2, kNoPassword = 4, kNoBots = 8 };
struct ToggleInfo {
    Toggle bit;
    const char* key;     // twofly.ini and TWOFLY_JOIN_FILTER
    const char* oldKey;  // the same up to 0.2.3 (Dutch), still read
    const wchar_t* label;
};
const std::vector<ToggleInfo>& Toggles();

struct Column {
    Col col;
    const wchar_t* title;
    int width, minWidth;  // at 96 dpi; a narrow window shrinks to minWidth
    int grow;             // share of the room that is left over
    int keep;             // when even minWidth does not fit, the lowest keep goes first
    FilterKind filter = kNoFilter;
    const wchar_t* label = nullptr;  // filter button
    bool optional = false;           // the game does not send it yet: the column shows once a row has a value
};

struct View {
    const char* id;  // profile id, "all" for all games
    std::vector<Column> columns;
    int toggles;             // Toggle bits that make sense for this game
    const wchar_t* searchCue;
    const Column* Find(Col c) const;
};

// The columns and filters of a game ("" or unknown: those of "all").
const View& ViewOf(const std::string& game);

// Sort and filters of one view, remembered in twofly.ini [join.<view id>].
struct State {
    Col sort = kNoCol;  // none: most players, then lowest ping
    bool desc = false;
    std::map<Col, std::string> pick;  // menu filters: the Id() to show
    int toggles = 0;
    std::wstring search;  // part of a name or map

    void ClearFilters();
};

const char* ColKey(Col c);                // "players", "ping", ...
Col ColFromKey(const std::string& key);  // also the Dutch keys of 0.2.3 and older

// The value as filters compare and twofly.ini saves it, never a translated text: "yes"/"no", "on"/"off", "10000",
// "open"/"full"/"busy"/"lobby", a map or mod name. "" = the game did not say.
std::string Id(const Row& r, Col c);
// How such a value is shown: "Yes", "$10,000", ...
std::string Label(Col c, const std::string& id);
// Text in the list: the label of the row's Id().
std::string Value(const Row& r, Col c);

// Whether any filter that this view has is on (the source and game choices do not count).
bool Active(const View& v, const State& s);
bool Matches(const View& v, const State& s, const Row& r);

// What the menu of a column offers, sorted: the ids in these rows.
std::vector<std::string> Choices(const std::vector<Row>& rows, Col c);

// Sorts in place: friends on top (unless sorting by friend), unknown values last in both directions.
void Sort(const State& s, std::vector<Row>* rows);

// Reads "key=value;key=value" (column keys, toggle keys, "search") into s; what the view does not have is ignored.
// Keys and values written by the Dutch versions (up to 0.2.3) work too.
void SetFilter(const View& v, State* s, const std::string& key, const std::string& text);

// Once at start: the sections and keys of twofly.ini from 0.2.3 and older get their new names (values: SetFilter).
void MigrateIni();

State Load(const View& v);
void Save(const View& v, const State& s);

struct Placed {
    const Column* column;
    int x, w;
};
// The optional columns that no row has a value for: neither the column nor its filter shows.
std::set<Col> Unsent(const View& v, const std::vector<Row>& rows);
// The columns that fit in this many pixels (96 dpi), from x = 0.
std::vector<Placed> Place(const View& v, int room, const std::set<Col>& unsent = {});

// The game's short name as in the GAME column.
const char* ShortName(const std::string& game);

}  // namespace join
