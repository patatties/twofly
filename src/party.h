#pragma once
// LAN PARTY: friends in one party, whichever network they are on. Who is here, which games are open, a chat, and a local address
// for every open game, so that the game itself thinks that it plays on this PC (tunnel.h carries its packets).
//
// - The party is kept by a small service on the internet, not by one of the PCs. TwoFly knows its address from the player's
//   private link; without that link there is no LAN PARTY (Ready). Address, link and IP addresses are never logged or shown.
// - Without internet the TwoFly's on the same network find each other, and the party, the chat and the games go on (State::Local).
//   When the internet is back the party goes on there by itself, and nothing is shown twice.
// - Everything that comes from others is cut to a length and cleaned (one line, no control characters). It is still text of
//   somebody else: show it as plain text, never as a link, a path or a command line.
//
// For the window: every function returns at once and may be called from the window's thread. What takes time goes on by itself, and
// msg (Init) says that something changed; then ask Now() again. Names, texts and codes are UTF-8.
//
// Tests (TWOFLY_TESTMODE=1): TWOFLY_TEST_PARTY=demo shows a made-up party (members, games, chat) and connects to nothing.
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace party {

enum class State {
    Off,           // in no party. error says why the last START or JOIN did not work
    Connecting,    // START or JOIN was pressed: a second or so
    Online,        // in the party
    Local,         // in the party, with the PCs on this network only: no internet, or the service does not answer
    Reconnecting,  // in the party, but nobody can be reached now. It keeps trying by itself
};

enum class Route { None, Me, Network, Direct, Relay };  // none yet; this PC; same network; through the internet; through the service

struct Member {
    std::string id;          // only to compare with
    std::string name;
    bool me = false;
    bool here = true;        // false: the connection of this member was lost; it may come back
    std::string playing;     // game id of the profile (games.h), "" = nothing
    Route route = Route::None;
    std::string connection;  // in words: "This PC", "On your network", "Direct", "Through the party service", "Connecting...", "Connection lost"
    int ping = -1;           // milliseconds there and back, -1 = not known
};

struct Game {
    std::string id;                // for Open, Close and Withdraw
    std::string host, hostName;    // the member that hosts it
    bool mine = false;             // hosted on this PC
    std::string game, version;     // game id of the profile, and the version of the host's copy
    std::string name, map, mode;   // "" = the host did not say
    int players = -1, max = 0;     // -1 / 0 = not known
    bool password = false;
    bool reachable = false;        // there is a route to the host now
    std::string address;           // after Open: "127.0.0.1:<port>", what the game connects to. "" = not open
};

struct Message {
    std::string id;
    std::string from, name;  // member id, and the name that it had then
    std::string text;
    long long time = 0;      // unix time, seconds
    bool mine = false;
    bool sent = true;        // false: waits for a connection; goes out by itself
};

struct Pinned {
    std::string text;  // "" = nothing is pinned
    std::string name;  // who did it
    long long time = 0;
};

// A party on this network that can be joined with one click (Join(code)).
struct Nearby {
    std::string code;
    std::string name;  // of a member that is in it
    int members = 0;
};

struct Snapshot {
    State state = State::Off;
    std::string code;    // "ABC-DEF", to read out to a friend. "" when Off
    std::string status;  // one line in words, for under the code
    std::string error;   // one line, "" = nothing went wrong
    std::vector<Member> members;    // this player first, then by name
    std::vector<Game> games;        // the oldest first
    std::vector<Message> messages;  // the oldest first; also what was said before this player came
    Pinned pinned;
    std::vector<Nearby> nearby;     // only while Off
};

enum class Ready {
    Yes,
    NoLink,  // there is no private link: LAN PARTY says what it needs instead of START and JOIN
};

// What changed (WPARAM of msg). Changes that come close together are one message.
// kKeys: an answer to AskKey, or what KeyHolders says.
enum Changed : unsigned { kState = 1, kMembers = 2, kGames = 4, kChat = 8, kPinned = 16, kNearby = 32, kKeys = 64 };

constexpr size_t kMaxName = 24, kMaxText = 400;  // characters: for the edit fields. Longer is cut

// Once, when there is a window. Goes on with the party of the last time when TwoFly was cut off in the middle of one (a crash) less
// than some hours ago.
void Init(HWND wnd, UINT msg);
// The player looks at LAN PARTY: from now on TwoFly also listens for parties on this network (Snapshot::nearby). Not before that, because
// Windows may ask then whether TwoFly may use the network.
void Look();
void Quit();  // TwoFly closes: at most half a second. The others see that this player is gone

Ready IsReady();
Snapshot Now();

// name: how the others see this player; it is kept in twofly.ini. "" = the one of the last time (Name()).
std::string Name();
void SetName(const std::string& name);
void Start(const std::string& name);
void Join(const std::string& code, const std::string& name);  // the code as typed: small letters, spaces and no dash are fine
bool LooksLikeCode(const std::string& text);                  // enough to make JOIN available
void Leave();                                                 // also withdraws what this PC hosts

void Playing(const std::string& gameId);  // what this player plays now, "" = nothing. Also when there is no party

// An open game of another member (or one of this PC: then its own port). False: why says in words why not. The address works from
// now on and stays the same until Close, Leave or the end of that game. Give it to the game with games::AddressJoin.
bool Open(const std::string& id, std::string* address, std::string* why);
void Close(const std::string& id);

struct Hosted {
    std::string game, version, name, map, mode;  // as in Game
    int players = -1, max = 0;
    bool password = false;
    unsigned short port = 0;  // the UDP port on this PC where the game listens. Only this port can be reached, by members only
};
// Shows this game to the others. Again for the same game id: changes what they see (map, players); its id stays. "" = not
// possible (no party, no port). It stays until Withdraw or Leave, so withdraw it when the game closes.
std::string Announce(const Hosted& game);
void Withdraw(const std::string& id);

bool Say(const std::string& text);  // false: nothing to say, or no party
void Pin(const std::string& text);  // for everybody, by anybody; "" takes it off

// ---------------------------------------------------------------- CD keys that a player owns and hands out
//
// Somebody with more copies of a game gives every guest one key of his own: never two guests the same, the same guest (his PC) the same
// one again, also in the next party. The stock is on his PC and, for as long as the party goes on, encrypted at the party service; it goes
// to nobody else. A guest only ever gets his own key. Who has which key is remembered on the owner's PC (without the keys).
// Handing out needs the party service (State::Online), and for a guest who has none yet also the owner's TwoFly in the party.
// Never in a Snapshot, the chat or a log. A guest who has a key can write it down: taking it back only makes it free for another.

// The whole stock for one game, on the PC of the owner. For this party and the next ones until TwoFly closes; {} = nothing any more.
void OfferKeys(const std::string& game, const std::vector<std::string>& keys);
struct KeyHolder {
    std::string game;
    std::string guest;   // for TakeKeyBack
    std::string name;    // that he had then
    int number = 0;      // which key of the stock, from 1
    long long time = 0;  // unix time, seconds
};
std::vector<KeyHolder> KeyHolders();             // on the PC of the owner, for the games that he offers now
int KeysGiven(const std::string& game);          // how many of them
bool TakeKeyBack(const std::string& game, const std::string& guest);  // for the next guest. False: not without the party service

enum class KeyAnswer {
    Waiting,     // kKeys says when there is an answer: ask again then. It also waits for the owner to come back
    Given,       // key is filled in
    NoneLeft,    // all keys of this game are in use
    NotOffered,  // nobody in this party hands out keys for this game, or there is no party (service)
};
KeyAnswer AskKey(const std::string& game, std::string* key);

}  // namespace party
