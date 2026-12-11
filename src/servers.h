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
    int players = -1, max = 0, ping = -1;
    bool pw = false;
    int source = kLan;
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

// Server names arrive as raw bytes: UTF-8 when valid, otherwise Windows-1252 (1251 for mostly-Cyrillic text).
std::string ToUtf8(const std::string& raw);

}  // namespace servers
