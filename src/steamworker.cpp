// TwoFly.exe --steam-worker <steam_api.dll>
// A separate process that reads Steam (as Spacewar, AppID 480, like all the games) and prints the
// lobbies of every known game to stdout, one per line, tab separated:
//   L <game id> <lobby> <owner> <name> <map> <players> <max> <version> <friend> <connect> <pw> [<key>=<value>...]
//                          (keys: mode modded races weapons money status edition cars laps; only what the lobby says)
//   S <status text>
//   E                      (end of one refresh)
// A line "R" on stdin asks for a new refresh; end of stdin stops the worker (SteamAPI_Shutdown).
// Running Steam in its own process lets TwoFly drop Steam before a game starts and pick it up again
// afterwards, without the "Spacewar" session of the launcher getting in the game's way.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "games.h"
#include "servers.h"
#include "util.h"

namespace {

using u64 = unsigned long long;
using HSteamPipe = int;

#pragma pack(push, 8)
struct CallbackMsg {
    int user;
    int callback;
    unsigned char* param;
    int paramSize;
};
struct FriendGameInfo {
    u64 gameId;
    unsigned gameIp;
    unsigned short gamePort, queryPort;
    u64 lobby;
};
#pragma pack(pop)

#define STEAM_FN(ret, name, ...) using name##_t = ret(__cdecl*)(__VA_ARGS__); name##_t name = nullptr;
struct Api {
    STEAM_FN(int, SteamAPI_InitFlat, char*)
    STEAM_FN(bool, SteamAPI_InitSafe)
    STEAM_FN(bool, SteamAPI_Init)
    STEAM_FN(void, SteamAPI_Shutdown)
    STEAM_FN(void, SteamAPI_ManualDispatch_Init)
    STEAM_FN(HSteamPipe, SteamAPI_GetHSteamPipe)
    STEAM_FN(void, SteamAPI_ManualDispatch_RunFrame, HSteamPipe)
    STEAM_FN(bool, SteamAPI_ManualDispatch_GetNextCallback, HSteamPipe, CallbackMsg*)
    STEAM_FN(void, SteamAPI_ManualDispatch_FreeLastCallback, HSteamPipe)
    STEAM_FN(bool, SteamAPI_ManualDispatch_GetAPICallResult, HSteamPipe, u64, void*, int, int, bool*)
    STEAM_FN(void*, Matchmaking)
    STEAM_FN(void*, Friends)
    STEAM_FN(void*, User)
    STEAM_FN(u64, RequestLobbyList, void*)
    STEAM_FN(void, AddStringFilter, void*, const char*, const char*, int)
    STEAM_FN(void, AddDistanceFilter, void*, int)
    STEAM_FN(void, AddResultCountFilter, void*, int)
    STEAM_FN(u64, GetLobbyByIndex, void*, int)
    STEAM_FN(const char*, GetLobbyData, void*, u64, const char*)
    STEAM_FN(u64, GetLobbyOwner, void*, u64)
    STEAM_FN(int, GetNumLobbyMembers, void*, u64)
    STEAM_FN(bool, RequestLobbyData, void*, u64)
    STEAM_FN(int, GetFriendCount, void*, int)
    STEAM_FN(u64, GetFriendByIndex, void*, int, int)
    STEAM_FN(bool, GetFriendGamePlayed, void*, u64, FriendGameInfo*)
    STEAM_FN(const char*, GetFriendPersonaName, void*, u64)
    STEAM_FN(const char*, GetFriendRichPresence, void*, u64, const char*)
    STEAM_FN(const char*, GetPersonaName, void*)
    STEAM_FN(bool, HasFriend, void*, u64, int)
    STEAM_FN(u64, GetSteamID, void*)
};
#undef STEAM_FN

constexpr int kLobbyDataUpdate = 505;
constexpr int kLobbyMatchList = 510;
constexpr int kApiCallCompleted = 703;
constexpr int kFriendFlagImmediate = 4;
constexpr int kDistanceWorldwide = 3;

Api a;
HMODULE g_dll;
void *g_mm, *g_friends, *g_user;
HSteamPipe g_pipe;
u64 g_self;
std::atomic<bool> g_stop{false}, g_refresh{true};
HANDLE g_out;

void Out(std::string line) {
    for (auto& c : line)
        if (c == '\n' || c == '\r') c = ' ';
    line += "\n";
    DWORD w;
    WriteFile(g_out, line.data(), (DWORD)line.size(), &w, nullptr);
}

std::string Clean(const char* s) {
    std::string r = s ? s : "";
    for (auto& c : r)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    // strip Quake colour codes ^0-^9
    std::string o;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] == '^' && i + 1 < r.size() && r[i + 1] >= '0' && r[i + 1] <= '9') {
            ++i;
            continue;
        }
        o += r[i];
    }
    return o;
}

template <typename T>
bool R(T* fn, const char* name) {
    *fn = reinterpret_cast<T>(GetProcAddress(g_dll, name));
    return *fn != nullptr;
}

bool Load(const std::wstring& path) {
    g_dll = LoadLibraryW(path.c_str());
    if (!g_dll) return false;
    R(&a.SteamAPI_InitFlat, "SteamAPI_InitFlat");
    R(&a.SteamAPI_InitSafe, "SteamAPI_InitSafe");
    R(&a.SteamAPI_Init, "SteamAPI_Init");
    bool ok = R(&a.SteamAPI_Shutdown, "SteamAPI_Shutdown");
    ok &= R(&a.SteamAPI_ManualDispatch_Init, "SteamAPI_ManualDispatch_Init");
    ok &= R(&a.SteamAPI_GetHSteamPipe, "SteamAPI_GetHSteamPipe");
    ok &= R(&a.SteamAPI_ManualDispatch_RunFrame, "SteamAPI_ManualDispatch_RunFrame");
    ok &= R(&a.SteamAPI_ManualDispatch_GetNextCallback, "SteamAPI_ManualDispatch_GetNextCallback");
    ok &= R(&a.SteamAPI_ManualDispatch_FreeLastCallback, "SteamAPI_ManualDispatch_FreeLastCallback");
    ok &= R(&a.SteamAPI_ManualDispatch_GetAPICallResult, "SteamAPI_ManualDispatch_GetAPICallResult");
    ok &= R(&a.Matchmaking, "SteamAPI_SteamMatchmaking_v009");
    if (!R(&a.Friends, "SteamAPI_SteamFriends_v018")) ok &= R(&a.Friends, "SteamAPI_SteamFriends_v017");
    if (!R(&a.User, "SteamAPI_SteamUser_v023") && !R(&a.User, "SteamAPI_SteamUser_v022") &&
        !R(&a.User, "SteamAPI_SteamUser_v021"))
        ok &= R(&a.User, "SteamAPI_SteamUser_v020");
    ok &= R(&a.RequestLobbyList, "SteamAPI_ISteamMatchmaking_RequestLobbyList");
    ok &= R(&a.AddStringFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter");
    ok &= R(&a.AddDistanceFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter");
    ok &= R(&a.AddResultCountFilter, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter");
    ok &= R(&a.GetLobbyByIndex, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex");
    ok &= R(&a.GetLobbyData, "SteamAPI_ISteamMatchmaking_GetLobbyData");
    ok &= R(&a.GetLobbyOwner, "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
    ok &= R(&a.GetNumLobbyMembers, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    ok &= R(&a.RequestLobbyData, "SteamAPI_ISteamMatchmaking_RequestLobbyData");
    ok &= R(&a.GetFriendCount, "SteamAPI_ISteamFriends_GetFriendCount");
    ok &= R(&a.GetFriendByIndex, "SteamAPI_ISteamFriends_GetFriendByIndex");
    ok &= R(&a.GetFriendGamePlayed, "SteamAPI_ISteamFriends_GetFriendGamePlayed");
    ok &= R(&a.GetFriendPersonaName, "SteamAPI_ISteamFriends_GetFriendPersonaName");
    ok &= R(&a.GetFriendRichPresence, "SteamAPI_ISteamFriends_GetFriendRichPresence");
    ok &= R(&a.GetPersonaName, "SteamAPI_ISteamFriends_GetPersonaName");
    ok &= R(&a.HasFriend, "SteamAPI_ISteamFriends_HasFriend");
    ok &= R(&a.GetSteamID, "SteamAPI_ISteamUser_GetSteamID");
    return ok && (a.SteamAPI_InitFlat || a.SteamAPI_InitSafe || a.SteamAPI_Init);
}

bool Init() {
    SetEnvironmentVariableW(L"SteamAppId", L"480");
    SetEnvironmentVariableW(L"SteamGameId", L"480");
    bool ok;
    if (a.SteamAPI_InitFlat) {
        char err[1024] = {};
        ok = a.SteamAPI_InitFlat(err) == 0;
    } else {
        ok = a.SteamAPI_InitSafe ? a.SteamAPI_InitSafe() : a.SteamAPI_Init();
    }
    if (!ok) return false;
    a.SteamAPI_ManualDispatch_Init();
    g_pipe = a.SteamAPI_GetHSteamPipe();
    g_mm = a.Matchmaking();
    g_friends = a.Friends();
    g_user = a.User();
    if (!g_mm || !g_friends || !g_user) return false;
    g_self = a.GetSteamID(g_user);
    return true;
}

std::string D(u64 lobby, const char* key) { return Clean(a.GetLobbyData(g_mm, lobby, key)); }

bool Numeric(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// Which game a lobby belongs to, from its data; null when none.
const games::Profile* Classify(u64 lobby) {
    for (const auto& p : games::Profiles())
        if (p.lobbyKey && D(lobby, p.lobbyKey) == p.lobbyValue) return &p;
    return nullptr;
}

// Everything TwoFly shows of a lobby, from its data (get), as one "L" line. friendStatus: the friend's rich
// presence "status" (Generals).
using Getter = std::function<std::string(const char*)>;
std::string LobbyLine(const std::string& id, const Getter& get, const std::string& lobby, const std::string& owner,
                      const std::string& ownerName, int members, const std::string& friendName,
                      const std::string& connect, const std::string& friendStatus) {
    // A name that people read: the game's own field, else the host's Steam name.
    std::string name;
    for (const char* k : {"name", "hostname", "persona"}) {
        name = get(k);
        if (!name.empty()) break;
    }
    std::string host = get("host");
    if (!host.empty() && !Numeric(host) && (id == "deathrally" || name.empty())) name = host;  // the name in the game
    std::string players = get("cl");
    if (players.empty()) players = get("pl");  // CoD2 Online
    if (players.empty()) players = get("players");
    if (players.empty()) players = std::to_string(members);
    std::string max = get("max");
    if (max.empty()) max = get("maxplayers");  // UT2004
    size_t slash = players.find('/');  // FIFA 98: "1/8"
    if (slash != std::string::npos) {
        max = players.substr(slash + 1);
        players.resize(slash);
    }
    std::string ver = get("ver");
    if (ver.empty()) ver = get("modver");  // UT2004, R6 Vegas 2
    std::string pw = get("pw");
    if (pw.empty()) pw = get("pass");
    std::string extra;
    auto add = [&extra](const char* key, const std::string& value) {
        if (!value.empty()) extra += std::string("\t") + key + "=" + value;
    };
    if (id == "deathrally") {
        std::string races = get("races"), weapons = get("weapons");
        add("races", races);
        add("weapons", weapons);
        add("money", get("money"));
        if (!races.empty()) add("mode", servers::DeathRallyMode(std::atoi(races.c_str()), std::atoi(weapons.c_str())));
        if (!get("state").empty()) add("status", servers::DeathRallyStatus(get("state") == "racing", get("open") == "1"));
        max = "4";
    } else if (id == "generals") {
        // The lobby is the online lobby of one build, not a game: only a friend's status says that he hosts.
        bool hosting = friendStatus.rfind("Hosting", 0) == 0;
        name = hosting ? friendName + "'s game" : "Online lobby" + (ownerName.empty() ? "" : " (" + ownerName + ")");
        if (hosting) players.clear();
        add("status", hosting ? "open" : "lobby");
    } else if (id == "swat4") {
        // 0.1.3 says which game and version, nothing else. The lobby's members are not the players: who joins
        // leaves it. So players only when the game says it itself, as with the other keys TwoFly asks for.
        add("edition", get("title"));
        add("mode", get("mode"));
        players = get("players");
    } else if (id == "flatout2") {
        // Its first version says only who hosts; players join without the lobby. The rest: the keys TwoFly asks for.
        add("mode", get("mode"));
        add("cars", get("cars"));
        add("laps", get("laps"));
        if (!get("state").empty()) add("status", get("state") == "racing" ? "busy" : "open");
        players = get("players");
    } else {
        std::string mode = get("gt");
        if (mode.empty()) mode = get("mode");
        if (mode.empty()) mode = get("gametype");  // UT2004
        add("mode", servers::ModeName(id, mode));
    }
    if (id == "gta2" && !get("state").empty()) {
        bool running = get("state") == "running";
        add("status", running ? "yes" : "no");
        if (running) max = std::to_string(std::atoi(players.c_str()) + std::atoi(get("open").c_str()));
    }
    if (name.empty()) name = ownerName.empty() ? "Steam game" : ownerName + "'s game";
    return "L\t" + id + "\t" + lobby + "\t" + owner + "\t" + name + "\t" + get("map") + "\t" + players + "\t" + max +
           "\t" + ver + "\t" + friendName + "\t" + connect + "\t" + (pw == "1" ? "1" : "0") + extra;
}

void PrintLobby(const games::Profile& p, u64 lobby, const std::string& friendName, const std::string& connect,
                const std::string& friendStatus) {
    u64 owner = a.GetLobbyOwner(g_mm, lobby);
    for (const char* k : {"owner", "host", "sid"}) {  // who hosts, as the game itself says it
        std::string id = D(lobby, k);
        if (id.size() >= 15 && Numeric(id)) {
            owner = std::strtoull(id.c_str(), nullptr, 10);
            break;
        }
    }
    if (owner == g_self) return;
    std::string ownerName = Clean(a.GetFriendPersonaName(g_friends, owner));
    if (ownerName == "[unknown]") ownerName.clear();  // Steam does not know this player's name yet
    std::string fname = friendName;
    if (fname.empty() && a.HasFriend(g_friends, owner, kFriendFlagImmediate)) fname = ownerName;
    Out(LobbyLine(p.id, [lobby](const char* k) { return D(lobby, k); }, std::to_string(lobby), std::to_string(owner),
                  ownerName, a.GetNumLobbyMembers(g_mm, lobby), fname, connect, friendStatus));
}

// Background tests without Steam: TWOFLY_TEST_LOBBIES=<file>, one lobby per line:
// <game id> TAB <friend or empty> TAB <friend's status> TAB <key>=<value> TAB ... (the keys the game sets).
int TestLobbies(const std::wstring& path) {
    while (!g_stop) {
        if (g_refresh.exchange(false)) {
            std::string text = util::ReadFile(path);
            int n = 0;
            for (size_t p = 0; p < text.size();) {
                size_t e = std::min(text.find('\n', p), text.size());
                std::string line = text.substr(p, e - p);
                p = e + 1;
                while (!line.empty() && line.back() == '\r') line.pop_back();
                std::vector<std::string> f;
                for (size_t q = 0;;) {
                    size_t t = line.find('\t', q);
                    f.push_back(line.substr(q, t == std::string::npos ? t : t - q));
                    if (t == std::string::npos) break;
                    q = t + 1;
                }
                if (f.size() < 4) continue;
                std::map<std::string, std::string> kv;
                for (size_t i = 3; i < f.size(); ++i) {
                    size_t eq = f[i].find('=');
                    if (eq != std::string::npos) kv[f[i].substr(0, eq)] = Clean(f[i].c_str() + eq + 1);
                }
                std::string id = std::to_string(90000 + ++n);
                Out(LobbyLine(f[0], [&kv](const char* k) { return kv.count(k) ? kv[k] : std::string(); }, id, id,
                              f[1], 1, f[1], "", f[2]));
            }
            Out("E");
        }
        Sleep(50);
    }
    return 0;
}

void StdinReader() {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    char buf[64];
    DWORD r;
    while (ReadFile(in, buf, sizeof buf, &r, nullptr) && r)
        if (std::memchr(buf, 'R', r)) g_refresh = true;
    g_stop = true;
}

}  // namespace

int RunSteamWorker(const std::wstring& dllPath) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    std::thread(StdinReader).detach();
    wchar_t test[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"TWOFLY_TEST_LOBBIES", test, MAX_PATH);
    if (len && len < MAX_PATH) return TestLobbies(test);
    if (!Load(dllPath)) {
        Out("S\tSteam: steam_api.dll is missing or too old");
        Out("E");
        while (!g_stop) Sleep(200);
        return 1;
    }
    if (!Init()) {
        Out("S\tSteam is not running or you are not signed in: start Steam to see lobbies");
        Out("E");
        while (!g_stop) Sleep(200);
        return 1;
    }
    Out(std::string("S\tSteam: signed in as ") + Clean(a.GetPersonaName(g_friends)));

    const auto& profiles = games::Profiles();
    size_t nextQuery = profiles.size();  // index of the next game to ask for; size() = idle
    u64 pending = 0;
    struct Friend {
        std::string name, connect, status;
    };
    std::map<u64, Friend> friendLobbies;
    std::set<u64> shown;
    DWORD refreshAt = 0;
    while (!g_stop) {
        if (g_refresh.exchange(false) && !pending) {
            shown.clear();
            friendLobbies.clear();
            nextQuery = 0;
            refreshAt = GetTickCount();
            // Friends playing Spacewar: their lobby (also friends-only ones) and their "connect" string.
            int n = a.GetFriendCount(g_friends, kFriendFlagImmediate);
            for (int i = 0; i < n; ++i) {
                u64 f = a.GetFriendByIndex(g_friends, i, kFriendFlagImmediate);
                FriendGameInfo gi{};
                if (!a.GetFriendGamePlayed(g_friends, f, &gi) || (gi.gameId & 0xFFFFFF) != 480) continue;
                std::string fname = Clean(a.GetFriendPersonaName(g_friends, f));
                std::string connect = Clean(a.GetFriendRichPresence(g_friends, f, "connect"));
                std::string status = Clean(a.GetFriendRichPresence(g_friends, f, "status"));
                if (gi.lobby) {
                    friendLobbies[gi.lobby] = {fname, connect, status};
                    a.RequestLobbyData(g_mm, gi.lobby);
                } else if (connect.find("-steamJoin") != std::string::npos) {
                    // Generals keeps its game out of the lobby list; the friend's connect string is the way in.
                    bool hosting = status.rfind("Hosting", 0) == 0;
                    Out("L\tgenerals\t0\t" + std::to_string(f) + "\t" + fname + (hosting ? "'s game" : " (online lobby)") +
                        "\t\t\t\t\t" + fname + "\t" + connect + "\t0\tstatus=" + (hosting ? "open" : "lobby"));
                } else if (!connect.empty()) {
                    Out("L\t?\t0\t" + std::to_string(f) + "\t" + fname + " (Spacewar)\t\t\t\t\t" + fname + "\t" +
                        connect + "\t0");
                }
            }
        }
        while (nextQuery < profiles.size() && !profiles[nextQuery].lobbyKey) ++nextQuery;  // lobbies TwoFly cannot see
        if (!pending && nextQuery < profiles.size()) {
            const auto& p = profiles[nextQuery++];
            a.AddStringFilter(g_mm, p.lobbyKey, p.lobbyValue, 0);
            a.AddDistanceFilter(g_mm, kDistanceWorldwide);
            a.AddResultCountFilter(g_mm, 100);
            pending = a.RequestLobbyList(g_mm);
        }
        a.SteamAPI_ManualDispatch_RunFrame(g_pipe);
        CallbackMsg m;
        while (a.SteamAPI_ManualDispatch_GetNextCallback(g_pipe, &m)) {
            if (m.callback == kApiCallCompleted) {
                u64 call;
                std::memcpy(&call, m.param, 8);
                unsigned char buf[16] = {};
                bool failed = false;
                if (call && call == pending &&
                    a.SteamAPI_ManualDispatch_GetAPICallResult(g_pipe, call, buf, sizeof buf, kLobbyMatchList,
                                                               &failed)) {
                    pending = 0;
                    unsigned count;
                    std::memcpy(&count, buf, 4);
                    for (unsigned i = 0; i < count && !failed; ++i) {
                        u64 lobby = a.GetLobbyByIndex(g_mm, (int)i);
                        const games::Profile* p = Classify(lobby);
                        if (!p || !shown.insert(lobby).second) continue;
                        auto it = friendLobbies.find(lobby);
                        if (it != friendLobbies.end()) {
                            PrintLobby(*p, lobby, it->second.name, it->second.connect, it->second.status);
                            friendLobbies.erase(it);
                        } else {
                            PrintLobby(*p, lobby, "", "", "");
                        }
                    }
                }
            } else if (m.callback == kLobbyDataUpdate) {
                u64 lobby, member;
                std::memcpy(&lobby, m.param, 8);
                std::memcpy(&member, m.param + 8, 8);
                auto it = friendLobbies.find(lobby);
                if (lobby == member && it != friendLobbies.end()) {
                    const games::Profile* p = Classify(lobby);
                    if (p && shown.insert(lobby).second) PrintLobby(*p, lobby, it->second.name, it->second.connect, it->second.status);
                    friendLobbies.erase(it);
                }
            }
            a.SteamAPI_ManualDispatch_FreeLastCallback(g_pipe);
        }
        if (refreshAt && !pending && nextQuery >= profiles.size() && GetTickCount() - refreshAt > 1500) {
            refreshAt = 0;
            Out("E");
        }
        Sleep(30);
    }
    a.SteamAPI_Shutdown();
    return 0;
}
