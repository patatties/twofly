#include "servers.h"

#include <winsock2.h>
#include <winhttp.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "json.h"
#include "net.h"
#include "util.h"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace servers {
namespace {

double NowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

uint64_t AddrKey(uint32_t ip, uint16_t port) { return ((uint64_t)ip << 16) | port; }

std::string FormatIp(uint32_t ip) {
    return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 0xFF) + "." + std::to_string((ip >> 8) & 0xFF) +
           "." + std::to_string(ip & 0xFF);
}
std::string FormatAddress(uint32_t ip, uint16_t port) { return FormatIp(ip) + ":" + std::to_string(port); }

bool Resolve(const std::string& host, uint32_t* ip) {
    if (!net::MayReach(util::W(host))) return false;
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
    *ip = ntohl(((sockaddr_in*)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return true;
}

SOCKET UdpSocket(uint16_t bindPort, bool broadcast, bool reuse) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    BOOL on = TRUE;
    if (reuse) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&on, sizeof on);
    if (broadcast) setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&on, sizeof on);
    DWORD off = FALSE, ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &ret, nullptr, nullptr);
    int big = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char*)&big, sizeof big);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(bindPort);
    if (bind(s, (sockaddr*)&a, sizeof a) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

void SendTo(SOCKET s, uint32_t ip, uint16_t port, const std::string& data) {
    if (!net::MayReach(util::W(FormatIp(ip)))) return;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(ip);
    to.sin_port = htons(port);
    sendto(s, data.data(), (int)data.size(), 0, (sockaddr*)&to, sizeof to);
}

bool Receive(SOCKET s, int ms, std::string* data, uint32_t* ip, uint16_t* port) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    if (select(0, &fds, nullptr, nullptr, &tv) != 1) return false;
    char buf[16384];
    sockaddr_in from{};
    int fl = sizeof from;
    int n = recvfrom(s, buf, sizeof buf, 0, (sockaddr*)&from, &fl);
    if (n <= 0) return false;
    data->assign(buf, (size_t)n);
    *ip = ntohl(from.sin_addr.s_addr);
    *port = ntohs(from.sin_port);
    return true;
}

// ------------------------------------------------------------ shared state of one scan

struct Job {
    HWND wnd;
    UINT rowMsg, doneMsg;
    unsigned id;
    std::atomic<int> left{0};
    std::atomic<int> rows{0};
    std::mutex lock;
    std::vector<std::string> notes;

    void Post(Server* s) {
        ++rows;
        if (!PostMessageW(wnd, rowMsg, id, (LPARAM)s)) delete s;
    }
    void Note(const std::string& n) {
        std::lock_guard<std::mutex> l(lock);
        notes.push_back(n);
    }
    void Done() {
        if (--left) return;
        std::string st = util::Thousands((unsigned long long)rows.load()) + " LAN/internet server" + (rows == 1 ? "" : "s");
        for (const auto& n : notes) st += ", " + n;
        auto* p = new std::string(st);
        if (!PostMessageW(wnd, doneMsg, id, (LPARAM)p)) delete p;
    }
};

// ------------------------------------------------------------ Quake 3 style (CoD4, CoD2)

std::vector<std::pair<uint32_t, uint16_t>> ParseGetServers(const std::string& packet, bool* done) {
    std::vector<std::pair<uint32_t, uint16_t>> out;
    *done = false;
    static const char kHead[] = "\xff\xff\xff\xffgetserversResponse";
    const size_t headLen = sizeof kHead - 1;
    if (packet.size() < headLen || packet.compare(0, headLen, kHead) != 0) return out;
    size_t p = packet.find('\\', headLen);
    while (p != std::string::npos && p < packet.size()) {
        if (packet.compare(p + 1, 3, "EOT") == 0) {
            *done = true;
            break;
        }
        if (p + 7 > packet.size()) break;
        const auto* b = (const unsigned char*)packet.data() + p + 1;
        uint32_t ip = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
        uint16_t port = (uint16_t)((b[4] << 8) | b[5]);
        if (ip != 0 && port != 0) out.emplace_back(ip, port);
        p += 7;
        if (p < packet.size() && packet[p] != '\\') break;
    }
    return out;
}

bool ParseInfoResponse(const std::string& packet, std::map<std::string, std::string>* info) {
    static const char kHead[] = "\xff\xff\xff\xffinfoResponse";
    const size_t headLen = sizeof kHead - 1;
    if (packet.size() < headLen || packet.compare(0, headLen, kHead) != 0) return false;
    size_t pos = packet.find('\\', headLen);
    while (pos != std::string::npos && pos < packet.size()) {
        size_t k = packet.find('\\', pos + 1);
        if (k == std::string::npos) break;
        size_t v = packet.find('\\', k + 1);
        std::string key = packet.substr(pos + 1, k - pos - 1);
        std::string val = packet.substr(k + 1, v == std::string::npos ? std::string::npos : v - k - 1);
        while (!val.empty() && (val.back() == '\n' || val.back() == '\0')) val.pop_back();
        (*info)[key] = val;
        pos = v;
    }
    return true;
}

std::string StripColors(const std::string& text, bool anyCode = false) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '^' && i + 1 < text.size() &&
            (anyCode || (text[i + 1] >= '0' && text[i + 1] <= '9'))) {
            ++i;
            continue;
        }
        if (c < 32) continue;
        out.push_back((char)c);
    }
    size_t a = out.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    return out.substr(a, out.find_last_not_of(' ') - a + 1);
}

std::string Get(const std::map<std::string, std::string>& m, const char* k) {
    auto it = m.find(k);
    return it == m.end() ? std::string() : it->second;
}

// CoD4 1.7 (and CoD4x) report protocol 6..20; CoD2 1.x reports 115..118.
std::string GameOfProtocol(const std::string& proto) { return std::atoi(proto.c_str()) >= 100 ? "cod2" : "cod4"; }

// CoD2 does not send its version, only the network protocol that belongs to it.
std::string Cod2Version(const std::string& proto) {
    switch (std::atoi(proto.c_str())) {
        case 115: return "1.0";
        case 117: return "1.2";
        case 118: return "1.3";
        default: return proto.empty() ? std::string() : "protocol " + proto;
    }
}

struct Q3Target {
    uint32_t ip;
    uint16_t port;
    std::string game;
    int source;
};

void RunQ3(std::shared_ptr<Job> job, std::vector<std::pair<std::string, std::string>> extra) {
    SOCKET s = UdpSocket(0, true, false);
    if (s == INVALID_SOCKET) {
        job->Note("no network");
        job->Done();
        return;
    }
    struct Master {
        const char* host;
        uint16_t port;
        const char* game;
        const char* query;
    };
    static const Master kMasters[] = {
        {"cod4master.activision.com", 20810, "cod4", "getservers 6 full empty"},
        {"cod4master.cod4x.ovh", 20810, "cod4", "getservers 6 full empty"},
        {"cod2master.activision.com", 20710, "cod2", "getservers 118 full empty"},
    };
    std::map<uint64_t, std::string> masters;  // address -> game
    int unreachable = 0;
    for (const auto& m : kMasters) {
        uint32_t ip;
        if (!Resolve(m.host, &ip)) {
            util::Log(std::string("servers: master unreachable: ") + m.host);
            ++unreachable;
            continue;
        }
        masters[AddrKey(ip, m.port)] = m.game;
        SendTo(s, ip, m.port, std::string("\xff\xff\xff\xff") + m.query);
    }
    std::map<uint64_t, Q3Target> known;
    std::set<uint64_t> finished;
    DWORD start = GetTickCount();
    while (!masters.empty() && GetTickCount() - start < 3500 && finished.size() < masters.size()) {
        std::string data;
        uint32_t ip;
        uint16_t port;
        if (!Receive(s, 100, &data, &ip, &port)) continue;
        auto m = masters.find(AddrKey(ip, port));
        if (m == masters.end()) continue;
        bool done = false;
        for (const auto& a : ParseGetServers(data, &done)) {
            uint64_t k = AddrKey(a.first, a.second);
            if (!known.count(k)) known[k] = Q3Target{a.first, a.second, m->second, kInternet};
        }
        if (done) finished.insert(m->first);
    }
    util::Log("servers: " + std::to_string(known.size()) + " CoD addresses from " + std::to_string(masters.size()) +
              " master(s)");
    if (unreachable == (int)(sizeof kMasters / sizeof kMasters[0])) job->Note("master servers unreachable");
    for (const auto& e : extra) {
        std::string host;
        uint16_t port;
        uint32_t ip;
        if (!ParseAddress(e.second, &host, &port, 28960) || !Resolve(host, &ip)) continue;
        uint64_t k = AddrKey(ip, port);
        if (!known.count(k)) known[k] = Q3Target{ip, port, e.first, kInternet};
    }
    std::deque<Q3Target> queue;
    for (const auto& kv : known) queue.push_back(kv.second);

    static const std::string kGetInfo = "\xff\xff\xff\xffgetinfo twofly";
    std::map<uint64_t, double> sentAt;
    std::set<uint64_t> seen;
    DWORD lastSend = 0, lastBroadcast = 0, idleSince = GetTickCount();
    double broadcastAt = 0;
    int broadcasts = 0;
    for (;;) {
        DWORD now = GetTickCount();
        if (broadcasts < 3 && now - lastBroadcast > 400) {
            lastBroadcast = now;
            broadcastAt = NowMs();
            ++broadcasts;
            for (uint16_t p = 28960; p <= 28963; ++p) SendTo(s, INADDR_BROADCAST, p, kGetInfo);
            idleSince = now;
        }
        if (!queue.empty() && now - lastSend >= 25) {
            lastSend = now;
            for (int i = 0; i < 20 && !queue.empty(); ++i) {
                const Q3Target& t = queue.front();
                sentAt[AddrKey(t.ip, t.port)] = NowMs();
                SendTo(s, t.ip, t.port, kGetInfo);
                queue.pop_front();
            }
            idleSince = now;
        }
        if (queue.empty() && now - idleSince > 2000) break;
        std::string data;
        uint32_t ip;
        uint16_t port;
        if (!Receive(s, 10, &data, &ip, &port)) continue;
        std::map<std::string, std::string> info;
        if (!ParseInfoResponse(data, &info)) continue;
        uint64_t k = AddrKey(ip, port);
        if (seen.count(k)) continue;
        seen.insert(k);
        auto* row = new Server;
        auto sent = sentAt.find(k);
        auto t = known.find(k);
        if (t != known.end() && sent != sentAt.end()) {
            row->ping = std::max(1, (int)(NowMs() - sent->second + 0.5));
            row->game = t->second.game;
            row->source = t->second.source;
            bool priv = (ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 16) == 0xC0A8 ||
                        ((ip >> 24) == 172 && ((ip >> 16) & 0xF0) == 16);
            if (priv) row->source = kLan;
        } else {
            row->ping = std::max(1, (int)(NowMs() - broadcastAt + 0.5));
            row->game = GameOfProtocol(Get(info, "protocol"));
            row->source = kLan;
        }
        // Some servers sign up with the other game's master: a known protocol decides.
        int proto = std::atoi(Get(info, "protocol").c_str());
        if (proto == 6 || proto == 7 || (proto >= 115 && proto <= 118)) row->game = proto >= 100 ? "cod2" : "cod4";
        row->address = row->key = FormatAddress(ip, port);
        row->name = ToUtf8(StripColors(Get(info, "hostname")));
        row->map = Get(info, "mapname");
        std::string cl = Get(info, "clients");
        row->players = cl.empty() ? 0 : std::atoi(cl.c_str());
        row->max = std::atoi(Get(info, "sv_maxclients").c_str());
        row->pw = Get(info, "pswrd") == "1";
        row->ver = row->game == "cod2" ? Cod2Version(Get(info, "protocol")) : Get(info, "shortversion");
        std::string humans = Get(info, "g_humanplayers");  // CoD4 1.7a and CoD4x; "clients" counts the bots too
        if (!humans.empty()) row->bots = std::max(0, row->players - std::atoi(humans.c_str()));
        std::string fsGame = Get(info, "game");
        if (fsGame.empty()) fsGame = Get(info, "fs_game");
        row->mode = ModeName(row->game, Get(info, "gametype"));
        row->modded = ModName(fsGame, Get(info, "mod") == "1");
        job->Post(row);
    }
    closesocket(s);
    job->Done();
}

// ------------------------------------------------------------ GTA2 Online ("G2D1" query, M_INFO answer)

struct Reader {
    const unsigned char* p;
    size_t n, i = 0;
    bool ok = true;
    uint32_t U32() {
        if (i + 4 > n) return ok = false, 0;
        uint32_t v = p[i] | (p[i + 1] << 8) | (p[i + 2] << 16) | ((uint32_t)p[i + 3] << 24);
        i += 4;
        return v;
    }
    uint8_t U8() {
        if (i + 1 > n) return ok = false, 0;
        return p[i++];
    }
    void Skip(size_t k) {
        if (i + k > n) ok = false;
        else i += k;
    }
    std::string WStr() {
        uint32_t c = U32();
        if (!ok || c > 256 || i + c * 2 > n) return ok = false, std::string();
        std::wstring w;
        for (uint32_t k = 0; k < c; ++k) w.push_back((wchar_t)(p[i + 2 * k] | (p[i + 2 * k + 1] << 8)));
        i += c * 2;
        return util::N(w);
    }
};

void RunGta2(std::shared_ptr<Job> job) {
    SOCKET s = UdpSocket(0, true, false);
    if (s == INVALID_SOCKET) {
        job->Done();
        return;
    }
    std::string q("G2D1", 4);
    q.push_back(1);
    q.append(16, '\0');
    std::set<std::string> seen;
    double sentAt = 0;
    DWORD start = GetTickCount(), last = 0;
    while (GetTickCount() - start < 2500) {
        if (GetTickCount() - last > 800) {
            last = GetTickCount();
            sentAt = NowMs();
            for (uint16_t p = 24680; p <= 24687; ++p) {
                SendTo(s, INADDR_BROADCAST, p, q);
                SendTo(s, INADDR_LOOPBACK, p, q);
            }
        }
        std::string d;
        uint32_t ip;
        uint16_t port;
        if (!Receive(s, 50, &d, &ip, &port)) continue;
        Reader r{(const unsigned char*)d.data(), d.size()};
        if (r.U32() != 0x31443247 || r.U8() != 2) continue;
        uint32_t tcpPort = r.U32();
        std::string inst = d.substr(r.i, 16);
        r.Skip(32);
        r.U32();  // flags
        uint32_t maxP = r.U32(), curP = r.U32();
        r.Skip(16);
        std::string name = r.WStr();
        if (!r.ok || seen.count(inst)) continue;
        seen.insert(inst);
        auto* row = new Server;
        row->game = "gta2";
        row->source = kLan;
        row->modded = "no";
        row->name = name;
        row->max = (int)maxP;
        row->players = (int)curP;
        row->pw = r.U8() != 0;
        if (r.ok) {
            uint32_t people = r.U32();
            uint32_t open = r.U32();  // bot places in a running game that a joiner can take
            bool started = r.U8() != 0;
            std::string map = r.WStr();
            if (r.ok) {
                row->map = map;
                row->players = (int)people;
                if (started) row->max = (int)(people + open);
                row->status = started ? "yes" : "no";
                if (r.U32() == 0x31524556) {
                    std::string v = r.WStr();
                    if (r.ok) row->ver = v;
                }
            }
        }
        row->ping = std::max(1, (int)(NowMs() - sentAt + 0.5));
        row->address = FormatIp(ip == INADDR_LOOPBACK ? INADDR_LOOPBACK : ip);
        row->key = FormatAddress(ip, (uint16_t)tcpPort);
        job->Post(row);
    }
    closesocket(s);
    job->Done();
}

// ------------------------------------------------------------ Death Rally Online (listen for "DRL" adverts)

void RunDeathRally(std::shared_ptr<Job> job) {
    SOCKET s = INVALID_SOCKET;
    for (int p = 20487; p >= 20481 && s == INVALID_SOCKET; --p) s = UdpSocket((uint16_t)p, false, false);
    if (s == INVALID_SOCKET) {
        job->Done();
        return;
    }
    std::set<uint32_t> seen;
    DWORD start = GetTickCount();
    while (GetTickCount() - start < 2000) {
        std::string d;
        uint32_t ip;
        uint16_t port;
        if (!Receive(s, 100, &d, &ip, &port)) continue;
        if (d.size() < 52 || d.compare(0, 3, "DRL") != 0 || ((unsigned char)d[3] != 2 && (unsigned char)d[3] != 3) ||
            (unsigned char)d[4] != 2)
            continue;  // protocol 2 (up to 0.5.x) and 3 (0.6.0: the same fields, then "locked")
        uint32_t from;
        std::memcpy(&from, d.data() + 8, 4);
        if (seen.count(from)) continue;
        seen.insert(from);
        auto* row = new Server;
        row->game = "deathrally";
        row->source = kLan;
        row->name = ToUtf8(std::string(d.data() + 16, strnlen(d.data() + 16, 12)));
        row->players = (unsigned char)d[28];
        row->max = 4;
        row->status = DeathRallyStatus(false, d[29] != 0);  // a host in a race does not advertise
        row->races = (unsigned char)d[30];
        row->weapons = d[31] != 0;
        int32_t money;
        std::memcpy(&money, d.data() + 32, 4);
        row->money = money;
        if (d[3] == 3 && d.size() > 52) row->pw = d[52] != 0;
        row->mode = DeathRallyMode(row->races, row->weapons);
        row->modded = "no";
        row->ver = std::string(d.data() + 36, strnlen(d.data() + 36, 16));
        row->address = row->key = FormatAddress(ip, port);
        job->Post(row);
    }
    closesocket(s);
    job->Done();
}

// ------------------------------------------------------------ Generals Zero Hour (listen for GAME_ANNOUNCE)

void RunGenerals(std::shared_ptr<Job> job) {
    SOCKET s = UdpSocket(8086, true, true);
    if (s == INVALID_SOCKET) {
        util::Log("servers: UDP 8086 in use, not listening for Generals LAN games");
        job->Done();
        return;
    }
    // A host with a name or password (0.9.8) sends those in a second message right after the announce: every
    // row waits a moment for it.
    struct Waiting {
        Server* row;
        DWORD at;
    };
    struct Title {
        std::string name;
        bool locked;
    };
    std::map<std::string, Waiting> waiting;
    std::map<std::string, Title> titles;
    std::set<std::string> seen;
    auto post = [&](bool all) {
        for (auto it = waiting.begin(); it != waiting.end();) {
            auto t = titles.find(it->first);
            if (t == titles.end() && !all && GetTickCount() - it->second.at < 1000) {
                ++it;
                continue;
            }
            if (t != titles.end()) {
                if (!t->second.name.empty()) it->second.row->name = t->second.name;
                it->second.row->pw = t->second.locked;
            }
            job->Post(it->second.row);
            it = waiting.erase(it);
        }
    };
    DWORD start = GetTickCount();
    while (GetTickCount() - start < 11000) {
        post(false);
        std::string d;
        uint32_t ip;
        uint16_t port;
        if (!Receive(s, 200, &d, &ip, &port) || d.size() < 80) continue;
        auto* b = (unsigned char*)&d[0];
        uint32_t mask = 0xFADE;
        for (size_t i = 0; i + 4 <= d.size(); i += 4) {
            uint32_t v = ((uint32_t)b[i] << 24) | ((uint32_t)b[i + 1] << 16) | ((uint32_t)b[i + 2] << 8) | b[i + 3];
            v ^= mask;
            mask += 0x321;
            std::memcpy(b + i, &v, 4);
        }
        if (b[4] != 0x0D || b[5] != 0xF0) continue;
        uint32_t type;
        std::memcpy(&type, b + 6, 4);
        if (type != 1 && type != 16) continue;  // MSG_GAME_ANNOUNCE, MSG_ZHO_GAME_TITLE
        auto wide = [b, &d](size_t at, int count) {
            std::wstring w;
            for (int k = 0; k < count && at + 2 * k + 1 < d.size(); ++k) {
                wchar_t c = (wchar_t)(b[at + 2 * k] | (b[at + 1 + 2 * k] << 8));
                if (!c) break;
                w.push_back(c);
            }
            return w;
        };
        std::wstring gameName = wide(40, 17);
        std::string key = FormatIp(ip) + "/" + util::N(gameName);
        if (type == 16) {
            titles[key] = Title{util::N(wide(75, 33)), b[74] != 0};
            continue;
        }
        if (seen.count(key)) continue;
        seen.insert(key);
        bool inProgress = b[74] != 0;
        std::string opts((const char*)b + 75, strnlen((const char*)b + 75, d.size() - 75));
        std::string map, slots, cash, limit;
        size_t pos = 0;
        while (pos < opts.size()) {
            size_t e = opts.find(';', pos);
            if (e == std::string::npos) e = opts.size();
            std::string kv = opts.substr(pos, e - pos);
            pos = e + 1;
            if (kv.compare(0, 2, "M=") == 0 && kv.size() > 4) map = kv.substr(4);
            if (kv.compare(0, 2, "S=") == 0) slots = kv.substr(2);
            if (kv.compare(0, 3, "SC=") == 0) cash = kv.substr(3);
            if (kv.compare(0, 3, "SR=") == 0) limit = kv.substr(3);
        }
        size_t slash = map.find_last_of("\\/");
        if (slash != std::string::npos) map = map.substr(slash + 1);
        if (map.size() > 4 && _stricmp(map.c_str() + map.size() - 4, ".map") == 0) map.resize(map.size() - 4);
        int humans = 0, computers = 0, closed = 0, total = 0;
        size_t sp = 0;
        while (sp < slots.size()) {
            size_t e = slots.find(':', sp);
            if (e == std::string::npos) e = slots.size();
            if (e > sp) {
                ++total;
                if (slots[sp] == 'H') ++humans;
                if (slots[sp] == 'C') ++computers;
                if (slots[sp] == 'X') ++closed;
            }
            sp = e + 1;
        }
        auto* row = new Server;
        row->game = "generals";
        row->source = kLan;
        row->modded = "no";
        row->name = util::N(gameName);
        row->map = map;
        row->players = humans + computers;
        row->bots = computers;
        row->max = (total ? total : 8) - closed;
        row->status = inProgress ? "busy" : row->players >= row->max ? "full" : "open";
        if (!cash.empty()) row->money = std::atoi(cash.c_str());
        if (!limit.empty()) row->superLimit = std::atoi(limit.c_str()) != 0;
        row->address = FormatIp(ip);
        row->key = FormatAddress(ip, 8086);
        waiting[key] = Waiting{row, GetTickCount()};
    }
    post(true);
    closesocket(s);
    job->Done();
}

// ------------------------------------------------------------ IW4x (Modern Warfare 2) internet list

// IW4x r5550's PROTOCOL is 0x99 (src/Game/Structs.hpp in iw4x/iw4x-client at tag r5550); the MW2 mod pins r5550.
constexpr int kIw4xProtocol = 0x99;

std::wstring EnvValue(const wchar_t* name) {
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return n > 0 && n < 1024 ? std::wstring(buf, n) : std::wstring();
}

int JsonInt(const json::J& obj, const char* key, int def = -1) {
    const json::J* v = obj.Get(key);
    if (!v) return def;
    if (v->t == json::J::Num) return (int)v->n;
    if (v->t == json::J::Str) return std::atoi(v->s.c_str());
    return def;
}

std::string JsonStrOr(const json::J& obj, const char* first, const char* second = nullptr) {
    std::string s = obj.GetStr(first);
    if (s.empty() && second) s = obj.GetStr(second);
    return s;
}

bool HttpGetIw4x(std::string* body) {
    body->clear();
    const std::string url8 = "https://master.iw4x.io/v1/servers/iw4x?protocol=" + std::to_string(kIw4xProtocol);
    std::wstring url = util::W(url8);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256] = {}, path[2048] = {}, extra[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
    std::wstring pq(path, uc.dwUrlPathLength);
    pq.append(extra, uc.dwExtraInfoLength);
    HINTERNET s = WinHttpOpen(L"TwoFly", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"TwoFly", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 3000, 3000, 4000, 6000);
    DWORD status = 0;
    bool ok = false;
    HINTERNET c = net::Connect(s, std::wstring(host, uc.dwHostNameLength), uc.nPort);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", pq.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                    : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) {
                    ok = false;
                    break;
                }
                if (!avail) break;
                const size_t old = body->size();
                if (old + avail > (4u << 20)) {
                    ok = false;
                    break;
                }
                body->resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(r, &(*body)[old], avail, &got)) {
                    ok = false;
                    break;
                }
                body->resize(old + got);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok)
        util::Log("servers: IW4x master failed (http " + std::to_string(status) + ", " + std::to_string(body->size()) +
                  " bytes)");
    return ok;
}

void RunIw4x(std::shared_ptr<Job> job) {
    std::string body;
    std::wstring testFile = EnvValue(L"TWOFLY_TESTMODE") == L"1" ? EnvValue(L"TWOFLY_TEST_IW4X_FILE") : L"";
    if (!testFile.empty()) body = util::ReadFile(testFile);
    else if (!HttpGetIw4x(&body)) {
        job->Done();
        return;
    }
    json::J root;
    if (!json::ParseJson(body, &root) || root.t != json::J::Obj) {
        util::Log("servers: IW4x master answer was not readable");
        job->Done();
        return;
    }
    const json::J* list = root.Get("servers");
    if (!list || list->t != json::J::Arr) {
        util::Log("servers: IW4x master answer has no servers list");
        job->Done();
        return;
    }
    std::set<std::string> seen;
    int count = 0;
    for (const auto& s : list->a) {
        if (s.t != json::J::Obj) continue;
        const std::string ip = s.GetStr("ip");
        const int port = JsonInt(s, "port", 0);
        if (ip.empty() || port <= 0 || port > 65535) continue;
        const std::string addr = ip + ":" + std::to_string(port);
        if (!seen.insert(addr).second) continue;
        auto* row = new Server;
        row->game = "mw2";
        row->source = kInternet;
        row->address = row->key = addr;
        row->name = ToUtf8(StripColors(s.GetStr("hostname"), true));
        if (row->name.empty()) row->name = addr;
        row->map = JsonStrOr(s, "mapname_display", "mapname");
        row->mode = ModeName("mw2", JsonStrOr(s, "gametype_display", "gametype"));
        row->modded = ModName(s.GetStr("fs_game"), false);
        row->players = std::max(0, JsonInt(s, "clients", 0));
        row->max = std::max(0, JsonInt(s, "sv_maxclients", 0));
        row->bots = JsonInt(s, "bots", -1);
        row->ver = s.GetStr("version");
        row->ping = -1;
        job->Post(row);
        ++count;
    }
    util::Log("servers: " + std::to_string(count) + " IW4x servers from master");
    job->Done();
}

}  // namespace

std::string ModeName(const std::string& game, const std::string& raw0) {
    std::string raw = raw0;
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\r')) raw.pop_back();
    if (raw.empty()) return {};
    if (game != "cod4" && game != "cod2") return raw.size() > 18 ? raw.substr(0, 18) : raw;
    std::string l;
    for (char c : raw) l += (char)tolower((unsigned char)c);
    static const std::pair<const char*, const char*> kNames[] = {
        {"war", "TDM"},          {"tdm", "TDM"},           {"dm", "FFA"},        {"sd", "S&D"},
        {"dom", "Domination"},   {"sab", "Sabotage"},      {"koth", "HQ"},       {"hq", "HQ"},
        {"ctf", "CTF"},          {"ctfb", "CTF"},          {"sr", "S&R"},        {"gg", "GunGame"},
        {"gungame", "GunGame"},  {"oitc", "OITC"},         {"surv", "Survival"}, {"deathrun", "Deathrun"},
        {"dr", "Deathrun"},      {"cj", "CoDJumper"},      {"codjumper", "CoDJumper"}, {"ftag", "Freeze Tag"},
        {"zom", "Zombies"},      {"zombies", "Zombies"},   {"zombots", "Zombies"}, {"hns", "Hide&Seek"},
        {"lts", "LTS"},          {"snr", "S&R"},           {"bel", "Behind Lines"}, {"vip", "VIP"},
        {"tdef", "Team Defender"}, {"twar", "Team War"},   {"ass", "Assassination"}, {"re", "Retrieval"},
        {"ch", "Capture&Hold"},  {"cnq", "Conquest"},      {"bzmod", "Bomb Zone"},  {"battleroyale", "Battle Royale"},
    };
    for (const auto& n : kNames)
        if (l == n.first) return n.second;
    std::string out = raw;
    out[0] = (char)toupper((unsigned char)out[0]);
    return out.size() > 14 ? out.substr(0, 14) : out;
}

std::string DeathRallyMode(int races, int weapons) {
    if (races <= 0) return {};
    return std::to_string(races) + (races == 1 ? " race, " : " races, ") + (weapons ? "weapons" : "no weapons");
}

std::string DeathRallyStatus(bool racing, bool open) { return racing ? "busy" : open ? "open" : "full"; }

std::string ModName(const std::string& fsGame, bool modFlag) {
    std::string g = fsGame;
    while (!g.empty() && (g.back() == '/' || g.back() == '\\' || g.back() == ' ')) g.pop_back();
    size_t slash = g.find_last_of("/\\");
    std::string leaf = slash == std::string::npos ? g : g.substr(slash + 1);
    std::string l;
    for (char c : leaf) l += (char)tolower((unsigned char)c);
    if (l.empty() || l == "main") return modFlag && l.empty() ? "yes" : "no";
    static const std::pair<const char*, const char*> kMods[] = {
        {"rotu", "RotU"},           {"promod", "Promod"},       {"pml", "Promod"},     {"openwarfare", "OpenWarfare"},
        {"open_warfare", "OpenWarfare"}, {"modwarfare", "ModWarfare"}, {"deathrun", "Deathrun"}, {"gungame", "GunGame"},
        {"mp_bots", "Bots"},        {"pezbot", "Bots"},         {"zombie", "Zombies"},  {"codjumper", "CoDJumper"},
        {"jump", "CoDJumper"},      {"mw2", "MW2 mod"},         {"ww2", "WW2 mod"},     {"extreme", "eXtreme"},
        {"awe", "AWE"},             {"paintball", "Paintball"}, {"sniper", "Sniper"},   {"undead", "RotU"},
        {"bot", "Bots"},
    };
    for (const auto& m : kMods)
        if (l.find(m.first) != std::string::npos) return m.second;
    return leaf.size() > 14 ? leaf.substr(0, 14) : leaf;
}

std::string ToUtf8(const std::string& s) {
    if (s.empty()) return {};
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0) > 0) return s;
    int high = 0, ascii = 0;
    for (unsigned char c : s) {
        if (c >= 0xC0) ++high;
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') ++ascii;
    }
    UINT cp = high >= 3 && high > ascii ? 1251 : 1252;
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], n);
    return util::N(w);
}

void Scan(HWND wnd, UINT rowMsg, UINT doneMsg, unsigned id,
          const std::vector<std::pair<std::string, std::string>>& extra) {
    static bool wsa = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)wsa;
    auto job = std::make_shared<Job>();
    job->wnd = wnd;
    job->rowMsg = rowMsg;
    job->doneMsg = doneMsg;
    job->id = id;
    job->left = 5;
    std::thread(RunQ3, job, extra).detach();
    std::thread(RunGta2, job).detach();
    std::thread(RunDeathRally, job).detach();
    std::thread(RunGenerals, job).detach();
    std::thread(RunIw4x, job).detach();
}

bool ParseAddress(const std::string& textIn, std::string* host, unsigned short* port, unsigned short defPort) {
    std::string t = textIn;
    auto trim = [](std::string& s) {
        size_t a = s.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return s.clear();
        s = s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
    };
    trim(t);
    if (!t.empty() && (t[0] == '/' || t[0] == '\\')) t.erase(0, 1);
    if (t.compare(0, 8, "connect ") == 0) t.erase(0, 8);
    trim(t);
    if (t.empty() || t.find_first_of(" \t\"") != std::string::npos) return false;
    *port = defPort;
    size_t colon = t.rfind(':');
    if (colon != std::string::npos) {
        std::string p = t.substr(colon + 1);
        if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) return false;
        long v = std::atol(p.c_str());
        if (v <= 0 || v > 65535) return false;
        *port = (unsigned short)v;
        t = t.substr(0, colon);
    }
    if (t.empty()) return false;
    for (char c : t)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return false;
    *host = t;
    return true;
}

unsigned short DefaultPort(const std::string& game) {
    if (game == "cod4" || game == "cod2") return 28960;
    if (game == "mw2") return 28961;  // IW4x's default server port
    if (game == "generals") return 8086;
    return 0;
}

std::vector<Favorite> LoadFavorites() {
    std::vector<Favorite> out;
    std::string text = util::ReadFile(util::DataDir() + L"\\favorites.txt");
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        Favorite f;
        size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1),
               t3 = t2 == std::string::npos ? t2 : line.find('\t', t2 + 1);
        f.key = line.substr(0, t1);
        if (t1 != std::string::npos) f.game = line.substr(t1 + 1, t2 == std::string::npos ? t2 : t2 - t1 - 1);
        if (t2 != std::string::npos) f.name = line.substr(t2 + 1, t3 == std::string::npos ? t3 : t3 - t2 - 1);
        if (t3 != std::string::npos) f.time = std::atoll(line.c_str() + t3 + 1);
        bool dup = false;
        for (const auto& o : out) dup |= o.key == f.key;
        if (!f.key.empty() && !dup) out.push_back(f);
    }
    return out;
}

void SaveFavorites(const std::vector<Favorite>& list) {
    std::string out = "# twofly: key<TAB>game<TAB>name<TAB>time\n";
    for (const auto& f : list) {
        std::string name = f.name;
        for (char& c : name)
            if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        out += f.key + "\t" + f.game + "\t" + name + "\t" + std::to_string(f.time) + "\n";
    }
    util::WriteFile(util::DataDir() + L"\\favorites.txt", out);
}

}  // namespace servers
