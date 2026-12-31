// A made-up party for the tests of the window (TWOFLY_TESTMODE=1, TWOFLY_TEST_PARTY=demo): nothing here connects to anything.
#include "partydemo.h"

#include <ctime>
#include <mutex>

#include "util.h"

namespace party {
namespace demo {
namespace {

std::mutex g_m;
HWND g_wnd = nullptr;
UINT g_msg = 0;
Snapshot g_now;
std::string g_name;
int g_next = 1;

bool Asked() {
    wchar_t v[8];
    return GetEnvironmentVariableW(L"TWOFLY_TESTMODE", v, 8) == 1 && v[0] == L'1' && GetEnvironmentVariableW(L"TWOFLY_TEST_PARTY", v, 8) == 4 &&
           std::wstring(v, 4) == L"demo";
}
void Tell(unsigned what) {
    if (g_wnd) PostMessageW(g_wnd, g_msg, what, 0);
}
std::string Clean(const std::string& code) {
    std::string out;
    for (char c : code) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out += c;
    }
    return out;
}
void Fill(const std::string& code) {
    g_now = Snapshot();
    g_now.state = State::Online;
    g_now.code = code;
    g_now.status = "4 players";
    auto member = [](const char* id, const std::string& name, const char* playing, Route r, const char* words, int ping, bool here = true) {
        Member m;
        m.id = id, m.name = name, m.playing = playing, m.route = r, m.connection = words, m.ping = ping, m.here = here;
        m.me = r == Route::Me;
        return m;
    };
    g_now.members = {member("me", g_name, "", Route::Me, "This PC", -1), member("a", "Anna", "cod2", Route::Network, "On your network", 1),
                     member("b", "Bram", "", Route::Direct, "Direct", 14), member("c", "Chris", "cod2", Route::Relay, "Through the party service", 41),
                     member("d", "Daan", "", Route::None, "Connection lost", -1, false)};
    Game g;
    g.id = "1", g.host = "a", g.hostName = "Anna", g.game = "cod2", g.version = "1.3", g.name = "Anna's game", g.map = "mp_toujane", g.mode = "TDM";
    g.players = 3, g.max = 16, g.reachable = true;
    g_now.games = {g};
    const long long t = (long long)time(nullptr);
    Message m;
    m.id = "a-1", m.from = "a", m.name = "Anna", m.text = "Pizza at eight. Who brings a spare network cable?", m.time = t - 1800;
    g_now.messages.push_back(m);
    m.id = "b-1", m.from = "b", m.name = "Bram", m.text = "I do.", m.time = t - 1700;
    g_now.messages.push_back(m);
    g_now.pinned = {"Teams: Anna and Bram against Chris and Daan. Next map at 21:30.", "Anna", t - 900};
}

}  // namespace

bool On() {
    static const bool on = Asked();
    return on;
}
void Init(HWND wnd, UINT msg) {
    std::lock_guard<std::mutex> l(g_m);
    g_wnd = wnd, g_msg = msg;
    g_name = util::N(util::IniGet(L"twofly.ini", L"party", L"name"));
    g_now.nearby = {{"KRT-7XM", "Anna", 3}};
}
Snapshot Now() {
    std::lock_guard<std::mutex> l(g_m);
    return g_now;
}
std::string Name() {
    std::lock_guard<std::mutex> l(g_m);
    if (!g_name.empty()) return g_name;
    wchar_t user[64] = L"";
    DWORD n = 64;
    GetUserNameW(user, &n);
    return util::N(user);
}
void SetName(const std::string& name) {
    std::lock_guard<std::mutex> l(g_m);
    g_name = name;
    for (auto& m : g_now.members)
        if (m.me) m.name = name;
    util::IniSet(L"twofly.ini", L"party", L"name", util::W(name));
    Tell(kMembers);
}
void Start(const std::string& name) { Join("KRT-7XM", name); }
void Join(const std::string& code, const std::string& name) {
    if (!name.empty()) SetName(name);
    const std::string me = Name();
    std::lock_guard<std::mutex> l(g_m);
    g_name = me;
    const std::string c = Clean(code);
    if (c.size() == 6) Fill(c.substr(0, 3) + "-" + c.substr(3));
    else g_now = Snapshot(), g_now.error = "There is no party with this code.";
    Tell(~0u);
}
void Leave() {
    std::lock_guard<std::mutex> l(g_m);
    g_now = Snapshot();
    Tell(~0u);
}
void Playing(const std::string& gameId) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto& m : g_now.members)
        if (m.me) m.playing = gameId;
    Tell(kMembers);
}
bool Open(const std::string& id, std::string* address, std::string* why) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto& g : g_now.games)
        if (g.id == id) {
            *address = g.address = "127.0.0.1:28999";
            Tell(kGames);
            return true;
        }
    *why = "This game is not open any more.";
    return false;
}
void Close(const std::string& id) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto& g : g_now.games)
        if (g.id == id) g.address.clear();
    Tell(kGames);
}
std::string Announce(const Hosted& h) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_now.state == State::Off || !h.port) return "";
    Game g;
    for (auto& x : g_now.games)
        if (x.mine && x.game == h.game) g = x;
    const bool fresh = g.id.empty();
    if (fresh) g.id = "m" + std::to_string(g_next++);
    g.host = "me", g.hostName = g_name, g.mine = g.reachable = true;
    g.game = h.game, g.version = h.version, g.name = h.name, g.map = h.map, g.mode = h.mode, g.players = h.players, g.max = h.max, g.password = h.password;
    if (fresh) g_now.games.push_back(g);
    for (auto& x : g_now.games)
        if (x.id == g.id) x = g;
    Tell(kGames);
    return g.id;
}
void Withdraw(const std::string& id) {
    std::lock_guard<std::mutex> l(g_m);
    for (size_t i = 0; i < g_now.games.size(); ++i)
        if (g_now.games[i].id == id && g_now.games[i].mine) g_now.games.erase(g_now.games.begin() + (long)i--);
    Tell(kGames);
}
bool Say(const std::string& text) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_now.state == State::Off || text.empty()) return false;
    Message m;
    m.id = "me-" + std::to_string(g_next++), m.from = "me", m.name = g_name, m.text = text, m.time = (long long)time(nullptr), m.mine = true;
    g_now.messages.push_back(m);
    Tell(kChat);
    return true;
}
void Pin(const std::string& text) {
    std::lock_guard<std::mutex> l(g_m);
    g_now.pinned = {text, g_name, (long long)time(nullptr)};
    Tell(kPinned);
}

namespace {
std::vector<KeyHolder> g_holders;
}
void OfferKeys(const std::string& game, const std::vector<std::string>& keys) {
    std::lock_guard<std::mutex> l(g_m);
    g_holders.clear();
    if (!keys.empty()) g_holders.push_back({game, "00000000000000000001", "Anna", 1, (long long)time(nullptr) - 600});
    Tell(kKeys);
}
std::vector<KeyHolder> KeyHolders() {
    std::lock_guard<std::mutex> l(g_m);
    return g_holders;
}
bool TakeKeyBack(const std::string&, const std::string&) {
    std::lock_guard<std::mutex> l(g_m);
    g_holders.clear();
    Tell(kKeys);
    return true;
}
KeyAnswer AskKey(const std::string& game, std::string* key) {
    std::lock_guard<std::mutex> l(g_m);
    if (g_now.state == State::Off) return KeyAnswer::NotOffered;
    if (game == "cod2") return *key = "DEMODEMODEMODEMODEMO", KeyAnswer::Given;
    return game == "cod4" ? KeyAnswer::NoneLeft : KeyAnswer::NotOffered;
}

}  // namespace demo
}  // namespace party
