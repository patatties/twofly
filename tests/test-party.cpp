// LAN PARTY: the party (src/partycore.cpp) and the tunnel (src/tunnel.cpp), with two and three players in one program, a stand-in for the
// party service, and small UDP programs that stand in for the games. Time is real here: these cases wait for what comes, a few
// seconds at most.
#include "harness.h"

#include "../src/partycore.h"
#include "../src/hosted.h"
#include "../src/json.h"
#include "../src/util.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

using namespace t;
using party::Core;
using party::Route;
using party::State;
using tunnel::Addr;

namespace {

double Ms() { return tunnel::Now(); }
S F(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", v);
    return b;
}
struct Net {
    Net() {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
    }
} net_;

// ---------------------------------------------------------------- the party service: what party.js does, as far as TwoFly can see it

S Base64(const unsigned char* d, size_t n) {
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    S o;
    for (size_t i = 0; i < n; i += 3) {
        const unsigned v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o += k[v >> 18], o += k[v >> 12 & 63], o += i + 1 < n ? k[v >> 6 & 63] : '=', o += i + 2 < n ? k[v & 63] : '=';
    }
    return o;
}
S Str(const S& s) { return "\"" + Swap(Swap(s, "\\", "\\\\"), "\"", "\\\"") + "\""; }

struct FakeService {
    struct Key { S owner, key, guest, name; bool noted; };  // of one game: that is enough here
    struct Member { S id, key, token, name, playing, net = "[]", pc; int slot = 0; SOCKET s = INVALID_SOCKET; };
    struct Party { std::map<S, Member> members; std::map<S, S> games, hosts; std::vector<std::pair<S, S>> chat; S pin = "null"; std::vector<Key> keys; };
    std::recursive_mutex m;
    std::map<S, Party> parties;
    std::atomic<int> relayed{0}, asks{0}, real{0};  // questions for a key, and those that the real service would answer from its own stock
    SOCKET listen_;
    int port = 0;

    FakeService() {
        listen_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(listen_, (sockaddr*)&a, sizeof a), listen(listen_, 20);
        int n = sizeof a;
        getsockname(listen_, (sockaddr*)&a, &n);
        port = ntohs(a.sin_port);
        std::thread([this] {
            for (;;) {
                const SOCKET s = accept(listen_, nullptr, nullptr);
                if (s != INVALID_SOCKET) std::thread([this, s] { Talk(s); }).detach();
            }
        }).detach();
    }
    static bool All(SOCKET s, void* p, int n) {
        for (int at = 0; at < n;) {
            const int k = recv(s, (char*)p + at, n - at, 0);
            if (k <= 0) return false;
            at += k;
        }
        return true;
    }
    static void Frame(SOCKET s, const S& d, int op) {
        S h(1, (char)(0x80 | op));
        if (d.size() < 126) h += (char)d.size();
        else if (d.size() < 65536) h += (char)126, h += (char)(d.size() >> 8), h += (char)d.size();
        else h += (char)127, h += S(4, 0), h += (char)(d.size() >> 24), h += (char)(d.size() >> 16), h += (char)(d.size() >> 8), h += (char)d.size();
        h += d;
        send(s, h.data(), (int)h.size(), 0);
    }
    static S MemberJson(const Member& x) {
        return "\"id\":" + Str(x.id) + ",\"key\":" + Str(x.key) + ",\"name\":" + Str(x.name) + ",\"playing\":" + Str(x.playing) + ",\"slot\":" + std::to_string(x.slot) +
               ",\"here\":" + (x.s != INVALID_SOCKET ? "true" : "false") + ",\"net\":" + (x.s != INVALID_SOCKET ? x.net : "[]");
    }
    void Tell(Party& p, const S& text, SOCKET except = INVALID_SOCKET) {
        for (auto& x : p.members)
            if (x.second.s != INVALID_SOCKET && x.second.s != except) Frame(x.second.s, text, 1);
    }
    void To(Party& p, const S& pc, const S& text) {
        for (auto& x : p.members)
            if (x.second.pc == pc && x.second.s != INVALID_SOCKET) Frame(x.second.s, text, 1);
    }
    void Holders(Party& p, const S& owner) {
        S list;
        for (size_t i = 0; i < p.keys.size(); ++i)
            if (!p.keys[i].guest.empty()) list += (list.empty() ? "" : ",") + S("{\"n\":") + std::to_string(i + 1) + ",\"guest\":" + Str(p.keys[i].guest) + ",\"name\":" + Str(p.keys[i].name) + ",\"time\":5000}";
        To(p, owner, "{\"t\":\"holders\",\"game\":\"cod2\",\"list\":[" + list + "]}");
    }
    void Keys(Party& p, const Member& me, const S& t, const json::J& j) {
        const S guest = j.GetStr("guest"), game = "\"game\":\"cod2\"";
        if (t == "stock") {
            const auto old = p.keys;
            p.keys.clear();
            for (const auto& k : j.Get("keys")->a) {
                Key x{me.pc, k.GetStr("key"), k.GetStr("guest"), k.GetStr("name"), true};
                for (const auto& o : old)
                    if (o.key == x.key && x.guest.empty()) x = o;
                p.keys.push_back(x);
            }
            return Holders(p, me.pc);
        }
        if (t == "ask") {
            ++asks, real += !j.Get("test");
            for (auto& k : p.keys)
                if (k.guest == me.pc) return k.noted ? To(p, me.pc, "{\"t\":\"key\"," + game + ",\"key\":" + Str(k.key) + "}") : Holders(p, k.owner);
            for (auto& k : p.keys)
                if (k.guest.empty()) return k.guest = me.pc, k.name = me.name, k.noted = false, Holders(p, k.owner);
            return To(p, me.pc, "{\"t\":\"nokey\"," + game + ",\"why\":" + (p.keys.empty() ? "\"no\"" : "\"none\"") + "}");
        }
        for (auto& k : p.keys) {
            if (k.guest != guest || k.owner != me.pc) continue;
            if (t == "noted") k.noted = true, To(p, guest, "{\"t\":\"key\"," + game + ",\"key\":" + Str(k.key) + "}");
            else k.guest.clear(), To(p, guest, "{\"t\":\"nokey\"," + game + ",\"why\":\"back\"}"), Holders(p, me.pc);
            return;
        }
    }
    static S Out(const json::J& j) {
        using json::J;
        if (j.t == J::Str) return Str(j.s);
        if (j.t == J::Num) return std::to_string((long long)j.n);
        if (j.t == J::Bool) return j.n != 0 ? "true" : "false";
        S o = j.t == J::Arr ? "[" : "{";
        for (const auto& x : j.a) o += (o.size() > 1 ? "," : "") + Out(x);
        for (const auto& x : j.o) o += (o.size() > 1 ? "," : "") + Str(x.first) + ":" + Out(x.second);
        return o + (j.t == J::Arr ? "]" : "}");
    }
    void Talk(SOCKET s) {
        BOOL on = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&on, sizeof on);
        S head;
        char c;
        while (head.find("\r\n\r\n") == S::npos)
            if (recv(s, &c, 1, 0) != 1) return void(closesocket(s));
            else head += c;
        const S code = Group(head, "GET /p/([A-Z2-9]{6}) "), key = Group(head, "Sec-WebSocket-Key: (\\S+)");
        const bool start = Has(head, "X-Party: start");
        S status;
        {
            std::lock_guard<std::recursive_mutex> l(m);
            if (!Has(head, "Bearer the-link\r")) status = "404 no";
            else if (start && parties.count(code)) status = "409 no";
            else if (!start && !parties.count(code)) status = "410 no";
            else parties[code];
        }
        if (!status.empty()) {
            const S a = "HTTP/1.1 " + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            send(s, a.data(), (int)a.size(), 0);
            shutdown(s, SD_SEND), recv(s, &c, 1, 0);
            return void(closesocket(s));
        }
        unsigned char sha[20];
        const S mix = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE h = nullptr;
        BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, nullptr, 0);
        BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0);
        BCryptHashData(h, (PUCHAR)mix.data(), (ULONG)mix.size(), 0), BCryptFinishHash(h, sha, 20, 0), BCryptDestroyHash(h), BCryptCloseAlgorithmProvider(alg, 0);
        const S a = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + Base64(sha, 20) + "\r\n\r\n";
        send(s, a.data(), (int)a.size(), 0);
        S me, d;
        for (;;) {
            unsigned char b[14];
            if (!All(s, b, 2)) break;
            size_t n = b[1] & 127;
            const int op = b[0] & 15;
            if (n == 126) {
                if (!All(s, b + 2, 2)) break;
                n = b[2] << 8 | b[3];
            } else if (n == 127) break;
            unsigned char mask[4];
            d.assign(n, 0);
            if (!All(s, mask, 4) || (n && !All(s, &d[0], (int)n))) break;
            for (size_t i = 0; i < n; ++i) d[i] = (char)(d[i] ^ mask[i % 4]);
            if (op == 8) break;
            if (op == 9) {
                Frame(s, d, 10);
                continue;
            }
            std::lock_guard<std::recursive_mutex> l(m);
            Party& p = parties[code];
            if (op == 2) {
                ++relayed;
                for (size_t i = 1; i + 3 <= n;) {
                    const size_t len = (unsigned char)d[i + 1] << 8 | (unsigned char)d[i + 2];
                    S out(1, 1);
                    out += (char)p.members[me].slot, out += d.substr(i + 1, 2 + len);
                    for (auto& x : p.members)
                        if (x.second.slot == d[i] && x.second.s != INVALID_SOCKET) Frame(x.second.s, out, 2);
                    i += 3 + len;
                }
                continue;
            }
            if (d == "p") {
                Frame(s, "q", 1);
                continue;
            }
            json::J j;
            if (op != 1 || !json::ParseJson(d, &j)) continue;
            const S t = j.GetStr("t"), id = j.GetStr("id");
            if (t == "hello") {
                Member& x = p.members[me = id];
                x.id = id, x.key = j.GetStr("key"), x.name = j.GetStr("name"), x.playing = j.GetStr("playing"), x.net = Out(*j.Get("net")), x.s = s;
                x.pc = j.GetStr("pc").empty() ? "" : t::Sha(j.GetStr("pc")).substr(0, 20);
                if (!x.slot) x.slot = (int)p.members.size();
                S w = "{\"t\":\"welcome\",\"now\":" + std::to_string((long long)time(nullptr) * 1000) + ",\"relay\":true,\"members\":[", c2, g2;
                bool first = true;
                for (auto& y : p.members) w += (first ? "{" : ",{") + MemberJson(y.second) + "}", first = false;
                for (auto& g : p.games) g2 += (g2.empty() ? "" : ",") + g.second;
                for (auto& y : p.chat) c2 += (c2.empty() ? "" : ",") + y.second;
                Frame(s, w + "],\"games\":[" + g2 + "],\"chat\":[" + c2 + "],\"pin\":" + p.pin + "}", 1);
                Tell(p, "{\"t\":\"member\"," + MemberJson(x) + "}", s);
            } else if (me.empty()) continue;
            else if (t == "net") p.members[me].net = Out(*j.Get("net")), Tell(p, "{\"t\":\"net\",\"id\":" + Str(me) + ",\"net\":" + p.members[me].net + "}", s);
            else if (t == "me") Tell(p, "{\"t\":\"me\",\"id\":" + Str(me) + ",\"name\":" + Str(j.GetStr("name")) + ",\"playing\":" + Str(j.GetStr("playing")) + "}");
            else if (t == "game") p.hosts[id] = me, p.games[id] = d.substr(0, d.size() - 1) + ",\"host\":" + Str(me) + "}", Tell(p, p.games[id]);
            else if (t == "gone") p.games.erase(id), Tell(p, d);
            else if (t == "say") {
                S line = d.substr(0, d.size() - 1) + ",\"from\":" + Str(me) + ",\"name\":" + Str(p.members[me].name) + "}";
                const auto old = std::find_if(p.chat.begin(), p.chat.end(), [&](const auto& y) { return y.first == id; });
                if (old == p.chat.end()) p.chat.push_back({id, line}), Tell(p, line);
                else Frame(s, old->second, 1);
            } else if (t == "pin") p.pin = d.substr(0, d.size() - 1) + ",\"name\":" + Str(p.members[me].name) + "}", Tell(p, p.pin);
            else if (t == "stock" || t == "ask" || t == "noted" || t == "back") Keys(p, p.members[me], t, j);
            else if (t == "bye") {
                for (auto it = p.games.begin(); it != p.games.end();)
                    if (p.hosts[it->first] == me) Tell(p, "{\"t\":\"gone\",\"id\":" + Str(it->first) + "}"), it = p.games.erase(it);
                    else ++it;
                p.members.erase(me);
                Tell(p, "{\"t\":\"left\",\"id\":" + Str(me) + "}");
                me.clear();
                break;
            }
        }
        std::lock_guard<std::recursive_mutex> l(m);
        Party& p = parties[code];
        if (!me.empty() && p.members.count(me) && p.members[me].s == s) p.members[me].s = INVALID_SOCKET, Tell(p, "{\"t\":\"lost\",\"id\":" + Str(me) + "}");
        closesocket(s);
    }
};

// ---------------------------------------------------------------- a player, and his games

int LanBase() {  // cases run side by side: each its own ports
    static const int base = 30000 + (int)(GetCurrentProcessId() % 8000) * 4;
    return base;
}
struct Player {
    std::atomic<bool> noDirect{false};
    std::atomic<int> late{0}, lossPercent{0};
    std::atomic<unsigned> seed{1};
    std::unique_ptr<Core> core;
    std::mutex m;
    std::vector<party::KeyNote> notes;  // what is on the disk of this player
    std::atomic<bool> diskFull{false};
    explicit Player(FakeService* service, const S& link = "the-link", const S& pc = "", const std::vector<party::KeyNote>& had = {}) : notes(had) {
        party::CoreOptions o;
        o.pc = pc, o.notes = had;
        o.note = [this](const std::vector<party::KeyNote>& n) {
            std::lock_guard<std::mutex> l(m);
            if (diskFull) return false;
            notes = n;
            return true;
        };
        const int port = service ? service->port : 0;
        o.service = [port, link] { return party::Service{port ? "http://127.0.0.1:" + std::to_string(port) : "", link}; };
        o.link = link;
        o.changed = [](unsigned) {};
        o.local = true, o.lanPort = (unsigned short)LanBase(), o.lanPorts = 4;
        o.net.stun = "";
        o.net.fault = [this](const Addr* to) {
            if (to && noDirect) return -1;
            seed = seed * 1103515245u + 12345u;
            if (lossPercent && (int)((seed >> 16) % 100) < lossPercent) return -1;
            return late.load();
        };
        core = std::make_unique<Core>(o);
    }
    party::Snapshot Now() { return core->Now(); }
    bool Is(State s, int ms = 8000) { return Until([&] { return Now().state == s; }, ms); }
    party::Member Other(const S& name) {
        for (const auto& m : Now().members)
            if (m.name == name) return m;
        return {};
    }
    bool Sees(const S& name, Route r, int ms = 8000) { return Until([&] { return Other(name).route == r; }, ms); }
    S Chat() {
        S o;
        for (const auto& m : Now().messages) o += m.name + ": " + m.text + (m.sent ? "" : " (waits)") + "\n";
        return o;
    }
    S Seen() {
        S o = "state " + std::to_string((int)Now().state) + " " + Now().error + " |";
        for (const auto& m : Now().members) o += " " + m.name + "=" + m.connection;
        for (const auto& g : Now().games) o += " [" + g.game + " " + g.map + " of " + g.hostName + (g.reachable ? "" : ", unreachable") + "]";
        return o;
    }
};

SOCKET Udp(unsigned short* port) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(s, (sockaddr*)&a, sizeof a);
    int n = sizeof a;
    getsockname(s, (sockaddr*)&a, &n);
    *port = ntohs(a.sin_port);
    const DWORD wait = 200;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait);
    BOOL off = FALSE;
    DWORD got;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
    return s;
}
// Stands in for a game that is hosted: sends everything back, and knows from how many players it came. As with the mods of Call of Duty 4
// and SWAT 4 (their src\mod\net.cpp), 127.77.x.y are its Steam players: what it sends there never leaves the game.
struct Echo {
    unsigned short port = 0;
    std::mutex m;
    std::set<S> from;
    std::atomic<int> count{0};
    Echo() {
        const SOCKET s = Udp(&port);
        std::thread([this, s] {
            char b[70000];
            for (;;) {
                sockaddr_in a{};
                int size = sizeof a;
                const int n = recvfrom(s, b, sizeof b, 0, (sockaddr*)&a, &size);
                if (n < 0) continue;
                if ((ntohl(a.sin_addr.s_addr) & 0xFFFF0000) != 0x7F4D0000) sendto(s, b, n, 0, (sockaddr*)&a, size);
                ++count;
                std::lock_guard<std::mutex> l(m);
                from.insert(Addr::From((const sockaddr_storage&)a).Text());
            }
        }).detach();
    }
    size_t Players() {
        std::lock_guard<std::mutex> l(m);
        return from.size();
    }
};
struct Run {
    int sent = 0, got = 0, twice = 0;
    double median = -1, p95 = -1, p99 = -1, gap = 0;  // gap: the longest time without an answer
    S Text() const { return std::to_string(got) + " of " + std::to_string(sent) + ", median " + F(median) + " ms, p95 " + F(p95) + ", p99 " + F(p99) + ", longest gap " + F(gap) + " ms, twice " + std::to_string(twice); }
};
// A game that plays: packets of 60 bytes, so many per second, and looks when each of them is back.
Run Play(const S& address, int packets, int perSecond, const std::function<void(int)>& at = {}) {
    unsigned short own;
    const SOCKET s = Udp(&own);
    Addr a;
    Run r;
    if (!Addr::Parse(address, &a)) return r;
    sockaddr_storage to;
    const int size = a.To(&to);
    std::vector<double> sent((size_t)packets), rtt;
    std::set<int> seen;
    double last = Ms();
    auto take = [&](double until) {
        while (Ms() < until && (int)seen.size() < packets) {
            fd_set f;
            FD_ZERO(&f);
            FD_SET(s, &f);
            const long us = (long)std::max(0.0, (until - Ms()) * 1000);
            timeval tv{us / 1000000, us % 1000000};
            if (select(0, &f, nullptr, nullptr, &tv) <= 0) continue;
            char b[2000];
            if (recv(s, b, sizeof b, 0) < 4) continue;
            int i;
            memcpy(&i, b, 4);
            if (i < 0 || i >= packets) continue;  // from another test that had this port before
            const double now = Ms();
            if (!seen.insert(i).second) ++r.twice;
            else rtt.push_back(now - sent[(size_t)i]);
            r.gap = std::max(r.gap, now - last), last = now;
        }
    };
    const double begin = Ms();
    for (int i = 0; i < packets; ++i) {
        if (at) at(i);
        char b[60] = {};
        memcpy(b, &i, 4);
        sent[(size_t)i] = Ms();
        sendto(s, b, sizeof b, 0, (sockaddr*)&to, size);
        ++r.sent;
        take(begin + (i + 1) * 1000.0 / perSecond);
    }
    take(Ms() + 700);
    closesocket(s);
    r.got = (int)seen.size();
    std::sort(rtt.begin(), rtt.end());
    if (!rtt.empty()) r.median = rtt[rtt.size() / 2], r.p95 = rtt[rtt.size() * 95 / 100], r.p99 = rtt[rtt.size() * 99 / 100];
    return r;
}
S OpenGame(Player& p, S* why = nullptr) {
    S address, w;
    const auto g = p.Now().games;
    if (g.empty() || !p.core->Open(g[0].id, &address, &w)) address.clear();
    if (why) *why = w;
    return address;
}
party::Hosted Cod2(const Echo& e, const S& map = "mp_toujane") {
    party::Hosted h;
    h.game = "cod2", h.version = "1.3", h.name = "Test", h.map = map, h.players = 1, h.max = 16, h.port = e.port;
    return h;
}

}  // namespace

CASE("party: texts, codes and addresses from others") {
    Check(party::Clean(" a\r\nb\t\tc ", 20) == "a b c", "one line", party::Clean(" a\r\nb\t\tc ", 20));
    Check(party::Clean("x\xE2\x80\xAEy\x01\x7F", 20) == "x y", "no characters that turn the text around");
    Check(party::Clean("\xC3\xA9\xC3\xA9\xC3\xA9", 2) == "\xC3\xA9\xC3\xA9", "cut between characters");
    Check(party::Clean("a\xC3(\xFF\xF0\x9F\x8D\x95", 20) == "a(\xF0\x9F\x8D\x95", "broken UTF-8 is left out");
    Check(party::CleanCode("krt-7xm") == "KRT7XM" && party::CleanCode(" k r t 7 x m") == "KRT7XM" && party::CleanCode("KRT7X").empty() && party::CleanCode("KRT7X0").empty(), "codes as people type them");
    Addr a;
    for (const char* t : {"", "1.2.3.4", "1.2.3.4:0", "1.2.3.4:70000", "1.2.3:5", "[::1:5", "host:5", "1.2.3.4:5x"}) Check(!Addr::Parse(t, &a), S("not an address: ") + t);
    for (const char* t : {"0.0.0.0:5000", "127.0.0.1:5000", "224.0.0.1:5000", "255.255.255.255:5000", "192.168.1.255:5000", "1.2.3.4:53", "[::1]:5000", "[ff02::1]:5000", "[fe80::1]:5000", "169.254.1.1:5000"})
        Check(Addr::Parse(t, &a) && !a.Usable(false), S("never sent to: ") + t);
    Check(Addr::Parse("[2001:db8::1]:5000", &a) && a.Usable(false) && a.Text() == "[2001:db8::1]:5000", "IPv6");
    party::Snapshot none = Core([] { party::CoreOptions o; o.changed = [](unsigned) {}; return o; }()).Now();
    Check(none.state == State::Off, "nothing happens without being asked");
}

CASE("party: three players, a game, the chat") {
    FakeService service;
    Player a(&service), b(&service), c(&service), stranger(&service, "another-link");
    a.core->Start("Anna");
    Check(a.Is(State::Online), "START", a.Seen());
    const S code = a.Now().code;
    Check(Rx(code, "^[A-Z2-9]{3}-[A-Z2-9]{3}$"), "a code to read out", code);
    b.core->Join("AAA-AAA", "Bram");
    Check(Until([&] { return !b.Now().error.empty(); }, 8000) && b.Now().state == State::Off && b.Now().error == "There is no party with this code.", "a wrong code", b.Seen());
    stranger.core->Join(code, "Eve");
    Check(Until([&] { return !stranger.Now().error.empty(); }, 8000) && stranger.Now().members.empty(), "without the link nobody gets in", stranger.Now().error);
    b.core->Join(code, "Bram");
    c.core->Join(code, "Chris");
    Check(a.Sees("Bram", Route::Network) && a.Sees("Chris", Route::Network) && b.Sees("Chris", Route::Network) && c.Sees("Anna", Route::Network), "everybody reaches everybody", a.Seen() + " / " + c.Seen());

    Echo game;
    S why;
    const S id = a.core->Announce(Cod2(game));
    Check(!id.empty() && Until([&] { return b.Now().games.size() == 1 && c.Now().games.size() == 1; }, 3000), "the game is on the list of the others", b.Seen());
    Check(a.core->Announce(Cod2(game, "mp_burgundy")) == id && Until([&] { return !b.Now().games.empty() && b.Now().games[0].map == "mp_burgundy"; }, 3000), "another map: the same game", b.Seen());
    const S ab = OpenGame(b, &why), ac = OpenGame(c);
    Check(Rx(ab, "^127\\.0\\.0\\.1:\\d+$") && OpenGame(b) == ab, "an address on this PC, and it stays", ab + why);
    const Run plain = Play("127.0.0.1:" + std::to_string(game.port), 300, 125), through = Play(ab, 300, 125);
    Say("plain    " + plain.Text());
    Say("through  " + through.Text());
    Check(through.got == through.sent && !through.twice, "every packet is there and back, once", through.Text());
    Check(through.median - plain.median < 1.5, "the layer adds less than 1.5 ms there and back", F(through.median - plain.median));
    Play(ac, 20, 100);
    Check(game.Players() == 3, "the host sees every guest as a player of his own", std::to_string(game.Players()));
    Check([&] { std::lock_guard<std::mutex> l(game.m); std::set<S> ips; for (const auto& f : game.from) ips.insert(f.substr(0, f.find(':'))); return ips.size() == 3; }(), "with an address of his own");
    const S big = Bytes(4000, 1);
    unsigned short own;
    const SOCKET s = Udp(&own);
    Addr to;
    Addr::Parse(ab, &to);
    sockaddr_storage sa;
    const int size = to.To(&sa);
    sendto(s, big.data(), (int)big.size(), 0, (sockaddr*)&sa, size);
    S back(5000, 0);
    const int n = recv(s, &back[0], 5000, 0);
    Check(n == 4000 && back.substr(0, 4000) == big, "a big packet", std::to_string(n));

    b.core->Say("Hi\nthere <b>");
    c.core->Pin("Pizza at eight");
    Check(Until([&] { return a.Chat() == "Bram: Hi there <b>\n" && b.Now().pinned.text == "Pizza at eight"; }, 3000), "chat and the pinned text", a.Chat());
    c.core->Playing("cod2");
    Check(Until([&] { return a.Other("Chris").playing == "cod2"; }, 3000), "who plays what");
    a.core->Withdraw(id);
    Check(Until([&] { return b.Now().games.empty(); }, 3000), "the game is over");
    const int had = game.count;
    Play(ab, 5, 100);
    Check(game.count == had, "and cannot be reached any more");
    c.core->Leave();
    Check(Until([&] { return a.Now().members.size() == 2; }, 3000) && c.Now().state == State::Off, "LEAVE", a.Seen());
    c.core->Join(code, "Chris");
    Check(c.Is(State::Online) && Has(c.Chat(), "Bram: Hi there") && c.Now().pinned.text == "Pizza at eight", "who comes later reads it too", c.Chat());
}

SLOW_CASE("party: a route falls away") {
    FakeService service;
    Player a(&service), b(&service);
    a.core->Start("Anna"), a.Is(State::Online);
    b.core->Join(a.Now().code, "Bram");
    Check(b.Sees("Anna", Route::Network), "direct first", b.Seen());
    Echo game;
    a.core->Announce(Cod2(game));
    Until([&] { return !b.Now().games.empty(); }, 3000);
    const S address = OpenGame(b);
    const Run r = Play(address, 480, 60, [&](int i) {
        if (i == 120) a.noDirect = b.noDirect = true;
    });
    Say("the direct route is cut after 2 s: " + r.Text());
    Check(r.gap < 700, "the game goes on over the relay within 0.7 s", r.Text());
    Check(b.Sees("Anna", Route::Relay, 3000), "and the window says so", b.Seen());
    Check(service.relayed > 100, "through the service");
    a.noDirect = b.noDirect = false;
    Check(b.Sees("Anna", Route::Network, 12000), "back to the direct one by itself", b.Seen());
    const Run after = Play(address, 60, 60);
    Check(after.got == 60 && !after.twice, "with everything there", after.Text());
}

CASE("party: only through the service, from the beginning") {
    FakeService service;
    Player a(&service), b(&service);
    a.noDirect = b.noDirect = true;
    a.core->Start("Anna"), a.Is(State::Online);
    b.core->Join(a.Now().code, "Bram");
    Check(b.Sees("Anna", Route::Relay) && a.Sees("Bram", Route::Relay), "through the service", b.Seen());
    Echo game;
    a.core->Announce(Cod2(game));
    Until([&] { return !b.Now().games.empty(); }, 3000);
    const Run r = Play(OpenGame(b), 240, 60);
    Say("over the relay on this PC: " + r.Text());
    Check(r.got == r.sent && !r.twice && r.median < 8, "every packet, quickly", r.Text());
}

CASE("party: a bad line") {
    FakeService service;
    Player a(&service), b(&service);
    a.lossPercent = b.lossPercent = 5, a.late = b.late = 20;
    a.core->Start("Anna"), a.Is(State::Online);
    b.core->Join(a.Now().code, "Bram");
    Check(b.Sees("Anna", Route::Network), "found", b.Seen());
    Echo game;
    a.core->Announce(Cod2(game));
    Until([&] { return !b.Now().games.empty(); }, 3000);
    const Run r = Play(OpenGame(b), 480, 60);
    Say("5% loss and 20 ms each way: " + r.Text());
    Check(r.got > 480 * 0.8 && r.got < 480 && !r.twice, "what the line loses is lost, no more", r.Text());
    Check(r.median > 38 && r.median < 60, "and it is not slower than the line", r.Text());
    const auto st = b.core->Peer(b.Other("Anna").id);
    Check(st.kind == tunnel::Kind::Network && st.changes < 6, "without going back and forth between routes", std::to_string(st.changes));
}

CASE("party: the service drops out during a match") {
    FakeService service;
    Player a(&service), b(&service);
    a.core->Start("Anna"), a.Is(State::Online);
    b.core->Join(a.Now().code, "Bram");
    b.Sees("Anna", Route::Network);
    Echo game;
    a.core->Announce(Cod2(game));
    Until([&] { return !b.Now().games.empty(); }, 3000);
    b.core->Say("before");
    Until([&] { return Has(a.Chat(), "before"); }, 3000);
    const S address = OpenGame(b);
    const Run r = Play(address, 240, 60, [&](int i) {
        if (i == 60) a.core->CutService(true), b.core->CutService(true);
    });
    Check(r.got == r.sent, "the match does not notice", r.Text());
    Check(a.Is(State::Local) && b.Is(State::Local), "the window does", b.Seen());
    a.core->Say("during"), b.core->Say("also during"), b.core->Pin("without internet");
    Check(Until([&] { return Has(b.Chat(), "Anna: during\n") && Has(a.Chat(), "Bram: also during\n") && a.Now().pinned.text == "without internet"; }, 4000), "the chat goes on", a.Chat() + b.Chat());
    a.core->Announce(Cod2(game, "mp_carentan"));
    Check(Until([&] { return !b.Now().games.empty() && b.Now().games[0].map == "mp_carentan"; }, 4000), "the games too", b.Seen());
    a.core->CutService(false), b.core->CutService(false);
    Check(a.Is(State::Online, 14000) && b.Is(State::Online, 14000), "back by itself", b.Seen());
    Until([&] { std::lock_guard<std::recursive_mutex> l(service.m); return service.parties.begin()->second.chat.size() == 3; }, 4000);
    Check(service.parties.begin()->second.chat.size() == 3, "the service has what was said meanwhile");
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    for (Player* p : {&a, &b})
        Check(p->Now().messages.size() == 3 && p->Now().members.size() == 2 && p->Now().games.size() == 1 && !Has(p->Chat(), "waits"), "nothing is there twice", p->Seen() + "\n" + p->Chat());
    Check(OpenGame(b) == address, "and the game has the same address");
    Player c(&service);
    c.core->Join(a.Now().code, "Chris");
    Check(c.Is(State::Online) && Until([&] { return c.Now().messages.size() == 3 && c.Now().games.size() == 1; }, 3000) && c.Now().pinned.text == "without internet", "a third one sees all of it", c.Seen() + c.Chat());
}

// TwoFly on a Mac. Before, the thread that talks to the service stayed in its receive for ever: nobody came back after a change of Wi-Fi.
CASE("party: closing a connection wakes nobody, as on Wine") {
    FakeService service;
    tft::g_wine = true;
    {
        Player a(&service), b(&service);
        a.core->Start("Anna"), a.Is(State::Online);
        b.core->Join(a.Now().code, "Bram");
        Check(b.Sees("Anna", Route::Network), "in the party", b.Seen());
        b.core->CutService(true);
        Check(b.Is(State::Local, 3000), "the connection is gone, and the window says so", b.Seen());
        b.core->CutService(false);
        Check(b.Is(State::Online, 14000), "back by itself", b.Seen());
        double from = Ms();
        b.core->Leave();
        b.core->Quit(0);
        Check(Ms() - from < 1500, "LEAVE ends", F(Ms() - from));
        from = Ms();
        a.core->Quit(400);
        Check(Ms() - from < 1500, "and so does closing", F(Ms() - from));
    }
    tft::g_wine = false;
}

SLOW_CASE("party: no internet at all, and then there is") {
    FakeService service;
    Player a(&service), b(&service), c(&service);
    for (Player* p : {&a, &b, &c}) p->core->CutService(true);
    b.core->Look();
    a.core->Start("Anna");
    Check(a.Is(State::Local, 3000), "START without internet", a.Seen());
    Check(Until([&] { return b.Now().nearby.size() == 1; }, 7000) && b.Now().nearby[0].name == "Anna", "the others on the network see the party");
    c.core->Join("AAA-AAA", "Chris");
    b.core->Join(b.Now().nearby.empty() ? "" : b.Now().nearby[0].code, "Bram");
    Check(b.Sees("Anna", Route::Network) && b.Is(State::Local) && a.Sees("Bram", Route::Network), "JOIN", b.Seen() + " / " + a.Seen());
    Check(Until([&] { return !c.Now().error.empty(); }, 12000), "a wrong code says so", c.Seen());
    Echo game;
    a.core->Announce(Cod2(game));
    b.core->Say("hello");
    Check(Until([&] { return b.Now().games.size() == 1 && Has(a.Chat(), "Bram: hello"); }, 4000), "games and chat", b.Seen() + a.Chat());
    const Run r = Play(OpenGame(b), 60, 60);
    Check(r.got == 60, "and playing", r.Text());
    for (Player* p : {&a, &b, &c}) p->core->CutService(false);
    Check(a.Is(State::Online, 14000) && b.Is(State::Online, 14000), "the internet is there: the same party goes on", a.Seen() + " / " + b.Seen());
    c.core->Join(a.Now().code, "Chris");
    Check(c.Is(State::Online) && Until([&] { return c.Now().members.size() == 3 && c.Now().games.size() == 1 && c.Now().messages.size() == 1; }, 4000), "with its code from elsewhere too", c.Seen() + c.Chat());
    for (Player* p : {&a, &b}) Check(p->Now().members.size() == 3 && p->Now().messages.size() == 1 && p->Now().games.size() == 1, "nothing is there twice", p->Seen() + p->Chat());
    Check(service.parties.size() == 1, "it is one party");
    b.core->CutService(true), a.core->CutService(true), a.core->Leave();
    Check(Until([&] { return b.Now().members.size() == 2 && b.Now().games.empty(); }, 4000), "LEAVE without internet is seen too", b.Seen());
}

CASE("party: keys of the owner, one for every guest") {
    using party::KeyAnswer;
    FakeService service;
    Player a(&service, "the-link", S(32, 'a')), b(&service, "the-link", S(32, 'b')), c(&service, "the-link", S(32, 'c'));
    auto ask = [](Player& p) {  // as the window does: again until there is an answer
        S key;
        KeyAnswer k = KeyAnswer::Waiting;
        Until([&] { return (k = p.core->AskKey("cod2", &key)) != KeyAnswer::Waiting; }, 3000);
        return k == KeyAnswer::Given ? key : S(k == KeyAnswer::NoneLeft ? "none left" : k == KeyAnswer::NotOffered ? "not offered" : "waiting");
    };
    const std::vector<S> stock = {"MADEUP0001", "MADEUP0002"};
    Check(ask(b) == "not offered", "not without a party");
    a.core->Start("Anna"), a.Is(State::Online);
    b.core->Join(a.Now().code, "Bram"), c.core->Join(a.Now().code, "Chris");
    b.Is(State::Online), c.Is(State::Online);
    Check(ask(b) == "not offered", "nobody offers them");
    a.core->OfferKeys("cod2", stock);
    a.diskFull = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    S key;
    b.core->AskKey("cod2", &key);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    Check(b.core->AskKey("cod2", &key) == KeyAnswer::Waiting, "no key while the owner cannot write down who gets it");
    a.diskFull = false;
    a.core->OfferKeys("cod2", stock);
    const S one = ask(b), two = ask(c);
    Check(one != two && Has("MADEUP0001 MADEUP0002", one) && Has("MADEUP0001 MADEUP0002", two), "two guests, two keys", one + " " + two);
    Check(ask(b) == one, "and the same again");
    const auto list = a.core->KeyHolders();
    Check(list.size() == 2 && list[0].name != list[1].name && b.core->KeyHolders().empty(), "only the owner sees who has one");
    S disk;
    for (const auto& n : a.notes) disk += n.game + n.mark + n.guest + n.name;
    Check(a.notes.size() == 2 && !Has(disk, "MADEUP"), "his notes do not hold the keys", disk);

    // The next party, after everybody closed TwoFly.
    const auto notes = a.notes;
    Player a2(&service, "the-link", S(32, 'a'), notes), b2(&service, "the-link", S(32, 'b')), d(&service, "the-link", S(32, 'd'));
    a.core->Leave(), b.core->Leave();
    a2.core->OfferKeys("cod2", stock);
    a2.core->Start("Anna"), a2.Is(State::Online);
    b2.core->Join(a2.Now().code, "Bram"), d.core->Join(a2.Now().code, "Daan");
    b2.Is(State::Online), d.Is(State::Online);
    Check(ask(d) == "none left", "in the next party they are still theirs", ask(d));
    Check(ask(b2) == one, "and the same guest has the same one");
    S chris;
    for (const auto& h : a2.core->KeyHolders())
        if (h.name == "Chris") chris = h.guest;
    Check(!b2.core->TakeKeyBack("cod2", chris) && a2.core->TakeKeyBack("cod2", chris) && a2.core->KeyHolders().size() == 1, "the owner takes one back");
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    Check(ask(d) == two, "and it goes to the next guest");
    S all;
    for (Player* p : {&a2, &b2, &d}) all += p->Chat() + p->Seen();
    Check(!Has(all, "MADEUP"), "a key is never in what the window shows of the party");
    // Also when TwoFly asks again by itself, because the owner is away or has not answered
    Check(service.asks > 5 && !service.real, "a test says so in every question, or it uses up a real key", std::to_string(service.real) + " of " + std::to_string(service.asks));
}

// Two tunnels without a party, and somebody in between who writes down everything and sends what he likes.
CASE("party: packets of somebody else") {
    tunnel::Identity ia, ib, ic;
    tunnel::Options o;
    o.local = true, o.stun = "";
    const S secret(32, 's');
    tunnel::Tunnel a(ia, secret, nullptr, o), b(ib, secret, nullptr, o), c(ic, S(32, 'x'), nullptr, o);
    unsigned short inPort;
    const SOCKET in = Udp(&inPort);  // where b thinks that a is
    a.Start(), b.Start(), c.Start();
    std::atomic<int> mails{0};
    b.onMessage = [&](const S&, const S&) { ++mails; };
    Check(!b.SetPeer(ia.id, ib.key, {}), "a key that does not belong to the id");
    Check(!b.SetPeer(ia.id, S(128, '0'), {}), "a key that is no key");
    const S aPort = "127.0.0.1:" + std::to_string(a.Port()), bPort = "127.0.0.1:" + std::to_string(b.Port());
    b.SetPeer(ia.id, ia.key, {});
    a.SetPeer(ib.id, ib.key, {"127.0.0.1:" + std::to_string(inPort)});
    std::vector<S> seen;
    a.Post(ib.id, "first");
    Echo game, secretGame;
    b.Host(7, game.port);
    const unsigned short local = a.Open(ib.id, 7), notHosted = a.Open(ib.id, 8);
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_addr.s_addr = htonl(INADDR_LOOPBACK), to.sin_port = htons(b.Port());
    auto pass = [&](double ms, bool forward) {  // from a to b and back, and keeps a copy
        for (const double until = Ms() + ms; Ms() < until;) {
            S d(3000, 0);
            sockaddr_in from{};
            int size = sizeof from;
            const int n = recvfrom(in, &d[0], 3000, 0, (sockaddr*)&from, &size);
            if (n <= 0) continue;
            d.resize((size_t)n);
            if (ntohs(from.sin_port) == a.Port()) {
                seen.push_back(d);
                if (forward) sendto(in, d.data(), n, 0, (sockaddr*)&to, sizeof to);
            } else if (ntohs(from.sin_port) == b.Port()) {
                sockaddr_in back = to;
                back.sin_port = htons(a.Port());
                sendto(in, d.data(), n, 0, (sockaddr*)&back, sizeof back);
            }
        }
    };
    pass(700, true);
    Check(mails == 1 && !seen.empty(), "the real ones arrive", std::to_string(mails));
    unsigned short own;
    const SOCKET program = Udp(&own);
    sockaddr_in at = to;
    at.sin_port = htons(local);
    sendto(program, "hit", 3, 0, (sockaddr*)&at, sizeof at);
    at.sin_port = htons(notHosted);
    sendto(program, "hit", 3, 0, (sockaddr*)&at, sizeof at);
    pass(400, true);
    Check(game.count == 1 && secretGame.count == 0, "only the port of the game that is hosted", std::to_string(game.count));
    Check(std::none_of(seen.begin(), seen.end(), [](const S& d) { return Has(d, "hit") || Has(d, "first"); }), "nothing can be read on the way");
    const int before = game.count, mail = mails;
    for (const auto& d : seen) sendto(in, d.data(), (int)d.size(), 0, (sockaddr*)&to, sizeof to);  // all of it once more
    for (const auto& d : seen)
        for (size_t i = 0; i < d.size(); i += 5) {
            S x = d;
            x[i] = (char)(x[i] ^ 1);
            sendto(in, x.data(), (int)x.size(), 0, (sockaddr*)&to, sizeof to);
        }
    for (int i = 0; i < 300; ++i) {
        const S x = Bytes((size_t)(i % 90), (unsigned)i);
        sendto(in, x.data(), (int)x.size(), 0, (sockaddr*)&to, sizeof to);
    }
    c.SetPeer(ib.id, ib.key, {bPort});  // knows the keys of both, but not the secret of the party
    b.SetPeer(ic.id, ic.key, {"127.0.0.1:" + std::to_string(c.Port())});
    c.Post(ib.id, "let me in");
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    Check(game.count == before && mails == mail, "sent again, changed or made up: nothing happens", std::to_string(game.count) + " " + std::to_string(mails));
    Check(b.State(ic.id).heard < 0, "nor from somebody of another party");
    a.Post(ib.id, "second");
    pass(700, true);
    Check(mails == mail + 1, "and the real one still gets through");
    b.Unhost(7);
    at.sin_port = htons(local);
    sendto(program, "hit", 3, 0, (sockaddr*)&at, sizeof at);
    pass(300, true);
    Check(game.count == before, "after the game its port is closed");
}

CASE("party: closing does not wait for a name or a server that does not answer") {
    FakeService service;
    {
        tunnel::Identity id;
        tunnel::Options o;
        o.local = true, o.stun = "slow.test:3478";
        tunnel::Tunnel t(id, "s", nullptr, o);
        t.Start();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const double from = Ms();
        t.Stop();
        Check(Ms() - from < 300, "the name of the STUN server", F(Ms() - from));
    }
    // A list and a party service that take the connection and then say nothing. TwoFly itself, with a party that it goes back to.
    const SOCKET silent = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = sizeof a;
    if (bind(silent, (sockaddr*)&a, sizeof a) || listen(silent, 50) || getsockname(silent, (sockaddr*)&a, &n)) Check(false, "a server that says nothing");
    const S url = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port));
    for (const S& known : {S(), "service=" + url + "\r\n"}) {
        Lab p(known.empty() ? "list" : "service");
        p.env["TWOFLY_TAB"] = "party", p.env["TWOFLY_NOWATCH"] = "1";
        PutWide(p.data + "\\twofly.ini", "[downloads]\r\nlink=" + url + "/#the-link-the-link\r\n[party]\r\ncode=KRT7XM\r\nid=" + S(20, 'a') + "\r\ntoken=" + S(32, 'b') + "\r\ntime=" +
                                              std::to_string((long long)time(nullptr)) + "\r\n" + known);
        App& x = p.Start();
        x.Window();
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        const double from = Ms();
        PostMessageW(x.Window(), WM_CLOSE, 0, 0);
        const int code = x.Ended(12000);
        Check(code == 0 && Ms() - from < 2500, known.empty() ? "TwoFly closes while the list does not answer" : "and while the party service does not", std::to_string(code) + " after " + F(Ms() - from) + "\n" + p.Log());
    }
}

// The code that a new party had chosen is taken: it gets another one, with other keys, also when somebody was already found.
CASE("party: another secret with somebody already there") {
    tunnel::Identity ia, ib;
    tunnel::Options o;
    o.local = true, o.stun = "";
    tunnel::Tunnel a(ia, "one", nullptr, o), b(ib, "one", nullptr, o);
    std::atomic<int> mails{0};
    b.onMessage = [&](const S&, const S&) { ++mails; };
    a.Start(), b.Start();
    const S atA = "127.0.0.1:" + std::to_string(a.Port()), atB = "127.0.0.1:" + std::to_string(b.Port());
    auto meet = [&] { a.SetPeer(ib.id, ib.key, {atB}), b.SetPeer(ia.id, ia.key, {atA}); };
    meet();
    a.Post(ib.id, "1");
    Check(Until([&] { return mails == 1; }, 3000), "in the first party");
    a.SetSecret("two");
    Check(a.State(ib.id).heard < 0, "the others of the first one are forgotten");
    a.SetPeer(ib.id, ib.key, {atB}), a.Post(ib.id, "2");
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    Check(mails == 1, "nothing gets through to who has the old secret", std::to_string(mails));
    b.SetSecret("two");
    b.SetPeer(ia.id, ia.key, {atA});
    Check(Until([&] { return mails == 2; }, 3000), "and with the new one it does", std::to_string(mails));
}

// The route of a real game that runs on this PC already, for tools/live-games.py: TFT_LIVE_GAME (games::Profile id) and TFT_LIVE_OUT, a
// folder. TwoFly's own question finds the server, the party shows it, and guest n gets his address in address<n>.txt. It ends with the file stop.
T_CASE("live: a real game through the party", 2) {
    const S id = Get("TFT_LIVE_GAME"), dir = Get("TFT_LIVE_OUT");
    if (id.empty() || dir.empty()) return Say("     only for tools/live-games.py");
    const hosted::Game* game = hosted::Find(id);
    Check(game, "it is a game that goes through the party", id);
    if (!game) return;
    party::Hosted h;
    h.game = id, h.version = "1.0";
    if (id == "deathrally") Put(dir + "\\core-pid.txt", std::to_string(GetCurrentProcessId()));
    const double began = Ms();
    Check(Until([&] { return hosted::Ask(*game, 0, &h); }, 150000), "the hosted game answers");
    if (!h.port) return;
    auto line = [&] { return h.name + " | " + h.map + " | " + h.mode + " | " + std::to_string(h.players) + "/" + std::to_string(h.max) + (h.password ? " locked" : "") + " | port " + std::to_string(h.port); };
    Say("     after " + F((Ms() - began) / 1000) + " s: " + line());
    FakeService service;
    Player host(&service);
    std::vector<std::unique_ptr<Player>> guests;
    const int count = std::max(1, atoi(Get("TFT_LIVE_GUESTS").c_str()));
    host.core->Start("Host");
    Check(host.Is(State::Online), "a party");
    for (int i = 1; i <= count; ++i) {
        guests.push_back(std::make_unique<Player>(&service));
        guests.back()->core->Join(host.Now().code, "Guest " + std::to_string(i));
        Check(guests.back()->Sees("Host", Route::Network), "guest " + std::to_string(i) + " is in it");
    }
    const S shown = host.core->Announce(h);
    int n = 0;
    for (auto& g : guests) {
        Check(Until([&] { return !g->Now().games.empty(); }, 5000), "he sees the game");
        S why;
        const S to = OpenGame(*g, &why);
        Check(!to.empty(), "and has an address for it", why);
        Put(dir + "\\address" + std::to_string(++n) + ".txt", to);
    }
    S last = line();
    for (const double until = Ms() + 600000; Ms() < until && !There(dir + "\\stop");) {
        Sleep(1000);
        if (!hosted::Ask(*game, 0, &h)) continue;
        host.core->Announce(h);
        if (line() != last) Say("     after " + F((Ms() - began) / 1000) + " s: " + (last = line()));
        Put(dir + "\\answer.txt", last);
    }
    if (Get("TFT_REQUIRE_PLAYERS") == "1")
        Check(h.players >= count + 1, "the host reports all guests in the match", last);
    host.core->Withdraw(shown);
    Check(Until([&] { return guests[0]->Now().games.empty(); }, 5000), "closed: it is out of the party");
}
