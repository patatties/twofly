#pragma once
// LAN and internet server lists, and favourites.
//
// - CoD4 and CoD2: Quake 3 style. Masters ("getservers <protocol> full empty"), then "getinfo" to each
//   server; LAN is a "getinfo" broadcast to ports 28960-28963 (the protocol in the answer tells the games apart).
// - GTA2 Online: a 21-byte "G2D1" query broadcast to UDP 24680-24687, hosts answer with M_INFO.
// - Death Rally Online: hosts announce themselves ("DRL" advert, every 500 ms) to UDP 20480-20487; TwoFly
//   only listens, on the highest free port of that range.
// - Generals Zero Hour: hosts in the LAN lobby broadcast MSG_GAME_ANNOUNCE (XOR-coded) every 10 s to UDP 8086;
//   TwoFly listens there (SO_REUSEADDR) for 11 s.
// - Call of Duty: Modern Warfare 2 (IW4x): the JSON list of master.iw4x.io for the protocol of the pinned IW4x
//   client (r5550, protocol 153); rows join with the launcher's --game-args "+connect ip:port".
// - SWAT 4: answers only the LAN search of the game itself, in a form its project does not describe: not listed.
// - FlatOut 2: the same; a query to its search port (UDP 23757) is answered by broadcast, the content is not described.
// - FIFA 98: IPX-over-UDP SAP only says "a game exists" (no name, no join switch): not listed.
#include <windows.h>

#include <string>
#include <vector>

namespace servers {

enum Source { kSteam = 1, kLan = 2, kInternet = 4 };

struct Server {
    std::string game;     // profile id
    std::string key;      // "ip:port" (also the favourite key)
    std::string address;  // ip:port to connect to (Q3: game port; GTA2: host ip)
    std::string name, map, ver;  // UTF-8
    std::string mode;            // readable game mode ("TDM", "S&D", "3 races, weapons"), "" = unknown
    std::string modded;          // "no", a short mod name ("RotU", "Promod") or "yes" (some mod); "" = unknown
    int players = -1, max = 0, ping = -1;
    bool pw = false;
    int source = 0;              // Source; 0 = not online (a favourite)
    // Only what the game itself says; -1 / "" = it does not.
    int bots = -1;               // CoD4 (counted in players) and Generals (computer players)
    int races = -1, weapons = -1;  // Death Rally: number of races, weapons on (1) or off (0)
    int money = -1;              // Death Rally and Generals: starting money
    int superLimit = -1;         // Generals: superweapons limited (1) or not (0)
    std::string edition;         // SWAT 4: "swat4" or "tss" (its expansion), as the lobby's title
    std::string cars;            // FlatOut 2: the car class ("derby", "race", "street")
    int laps = -1;               // FlatOut 2
    std::string status;          // id: "open", "full", "busy", "lobby"; GTA2: started "yes" / "no" (join.cpp shows it)
};

// Runs every LAN and internet query on worker threads. Each answer is posted as WM rowMsg (LPARAM Server*,
// WPARAM scan id); at the end WM doneMsg (LPARAM std::string* status, WPARAM scan id). The receiver deletes.
// extra: favourite ip:port addresses of CoD4/CoD2 servers to ask directly (game id, address).
void Scan(HWND wnd, UINT rowMsg, UINT doneMsg, unsigned id,
          const std::vector<std::pair<std::string, std::string>>& extra);

// "1.2.3.4", "1.2.3.4:28961", "host:28960", "connect 1.2.3.4:28960". false when nothing usable is left.
bool ParseAddress(const std::string& text, std::string* host, unsigned short* port, unsigned short defPort);

// Default game port per profile id (CoD4/CoD2 28960, others 0 = no port).
unsigned short DefaultPort(const std::string& game);

// Favourites: Documents\My Games\TwoFly\favorites.txt, "key<TAB>game id<TAB>name<TAB>unix time".
struct Favorite {
    std::string key, game, name;
    long long time = 0;
};
std::vector<Favorite> LoadFavorites();
void SaveFavorites(const std::vector<Favorite>& list);

// Readable game mode from the game's own value: CoD gametype ("war" -> "TDM", "sd" -> "S&D"), FIFA's match
// type as is. Unknown gametypes keep their own name.
std::string ModeName(const std::string& game, const std::string& raw);
// Death Rally: "3 races, weapons" / "5 races, no weapons".
std::string DeathRallyMode(int races, int weapons);
// Death Rally: "busy" while racing, "full" when nobody can join, else "open".
std::string DeathRallyStatus(bool racing, bool open);
// Short mod name from a CoD "game" (fs_game) value: "" or "main" -> "no" (or "yes" when modFlag says a mod
// runs), "mods/rotu_r" -> "RotU", "mods/pml220" -> "Promod", else the folder name.
std::string ModName(const std::string& fsGame, bool modFlag);

// Server names arrive as raw bytes: UTF-8 when valid, otherwise Windows-1252 (1251 for mostly-Cyrillic text).
std::string ToUtf8(const std::string& raw);

}  // namespace servers
