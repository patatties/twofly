// TwoFly.exe --steam-worker <steam_api.dll>
// A separate process that reads Steam (as Spacewar, AppID 480, like all the games) and prints the
// lobbies of every known game to stdout, one per line, tab separated:
//   L <game id> <lobby> <owner> <name> <map> <players> <max> <version> <friend> <connect> <pw>
//   S <status text>
//   E                      (end of one refresh)
// A line "R" on stdin asks for a new refresh; end of stdin stops the worker (SteamAPI_Shutdown).
// Running Steam in its own process lets TwoFly drop Steam before a game starts and pick it up again
// afterwards, without the "Spacewar" session of the launcher getting in the game's way.
#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "games.h"
#include "servers.h"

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
        if (D(lobby, p.lobbyKey) == p.lobbyValue) return &p;
    return nullptr;
}

void PrintLobby(const games::Profile& p, u64 lobby, const std::string& friendName, const std::string& connect) {
    u64 owner = a.GetLobbyOwner(g_mm, lobby);
    std::string ownerKey = D(lobby, "owner");
    if (Numeric(ownerKey)) owner = std::strtoull(ownerKey.c_str(), nullptr, 10);
    if (owner == g_self) return;
    // A name that people read: the game's own field, else the host's Steam name.
    std::string name;
    for (const char* k : {"name", "hostname", "persona"}) {
        name = D(lobby, k);
        if (!name.empty()) break;
    }
    if (name.empty()) {
        std::string h = D(lobby, "host");
        if (!Numeric(h)) name = h;
    }
    std::string ownerName = Clean(a.GetFriendPersonaName(g_friends, owner));
    if (name.empty()) name = ownerName.empty() ? "Steam-game" : ownerName + "'s game";
    std::string fname = friendName;
    if (fname.empty() && a.HasFriend(g_friends, owner, kFriendFlagImmediate)) fname = ownerName;
    std::string players = D(lobby, "cl");
    if (players.empty()) players = D(lobby, "pl");  // CoD2 Online
    if (players.empty()) players = D(lobby, "players");
    if (players.empty()) players = std::to_string(a.GetNumLobbyMembers(g_mm, lobby));
    std::string ver = D(lobby, "ver");
    if (ver.empty()) ver = D(lobby, "gzh_ver");
    std::string pw = D(lobby, "pw");
    if (pw.empty()) pw = D(lobby, "pass");
    // Game mode and mod, readable (JOIN columns MODE and MODDED). Our own games run no other mods: "Nee"
    // unless the lobby says otherwise.
    std::string id = p.id, mode;
    if (id == "deathrally") {
        std::string races = D(lobby, "races");
        if (!races.empty()) mode = servers::DeathRallyMode(std::atoi(races.c_str()), std::atoi(D(lobby, "weapons").c_str()));
    } else {
        mode = D(lobby, "gt");
        if (mode.empty()) mode = D(lobby, "mode");
        mode = servers::ModeName(id, mode);
    }
    std::string fsGame = D(lobby, "fs_game");
    if (fsGame.empty()) fsGame = D(lobby, "mod");
    std::string modded = fsGame.empty() ? "Nee" : servers::ModName(fsGame, false);
    Out(std::string("L\t") + p.id + "\t" + std::to_string(lobby) + "\t" + std::to_string(owner) + "\t" + name + "\t" +
        D(lobby, "map") + "\t" + players + "\t" + D(lobby, "max") + "\t" + ver + "\t" + fname + "\t" + connect + "\t" +
        (pw == "1" ? "1" : "0") + "\t" + mode + "\t" + modded);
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
    if (!Load(dllPath)) {
        Out("S\tSteam: steam_api.dll ontbreekt of is te oud");
        Out("E");
        while (!g_stop) Sleep(200);
        return 1;
    }
    if (!Init()) {
        Out("S\tSteam draait niet of je bent niet ingelogd: start Steam om lobby's te zien");
        Out("E");
        while (!g_stop) Sleep(200);
        return 1;
    }
    Out(std::string("S\tSteam: ingelogd als ") + Clean(a.GetPersonaName(g_friends)));

    const auto& profiles = games::Profiles();
    size_t nextQuery = profiles.size();  // index of the next game to ask for; size() = idle
    u64 pending = 0;
    std::map<u64, std::pair<std::string, std::string>> friendLobbies;  // lobby -> (friend, connect)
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
                if (gi.lobby) {
                    friendLobbies[gi.lobby] = {fname, connect};
                    a.RequestLobbyData(g_mm, gi.lobby);
                } else if (connect.find("-steamJoin") != std::string::npos) {
                    // Generals keeps its game out of the lobby list; the friend's connect string is the way in.
                    Out("L\tgenerals\t0\t" + std::to_string(f) + "\t" + fname + "'s game\t\t\t\t\t" + fname + "\t" +
                        connect + "\t0");
                } else if (!connect.empty()) {
                    Out("L\t?\t0\t" + std::to_string(f) + "\t" + fname + " (Spacewar)\t\t\t\t\t" + fname + "\t" +
                        connect + "\t0");
                }
            }
        }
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
                            PrintLobby(*p, lobby, it->second.first, it->second.second);
                            friendLobbies.erase(it);
                        } else {
                            PrintLobby(*p, lobby, "", "");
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
                    if (p && shown.insert(lobby).second) PrintLobby(*p, lobby, it->second.first, it->second.second);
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
