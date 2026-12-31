// Measures the tunnel of LAN PARTY between two PCs, next to the plain path. Not part of TwoFly. tools\party-measure.ps1 builds it.
//   PARTY_URL, PARTY_LINK: the party service and the code of the private link (environment only: never on a command line or in a log)
//   party-measure host             starts a party and prints its code; answers until it is stopped (or PARTY_SECONDS are over); PARTY_CODEFILE: writes the code there and does not print it
//   party-measure guest <code>     joins, and plays PARTY_TEST seconds (130) per route at PARTY_RATE packets per second each way (60)
//   party-measure share <port>     starts a party with the game on that UDP port of this PC in it
//   party-measure open <code>      joins, and writes the address for that game to PARTY_ADDRESSFILE. PARTY_RELAY=1: only through the service
// It prints numbers only, no addresses.
#include "../src/partycore.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

using namespace party;
using tunnel::Addr;

namespace {
std::string Var(const char* n, const char* def = "") {
    const char* v = getenv(n);
    return v && *v ? v : def;
}
std::atomic<bool> g_noDirect{false};
double Ms() { return tunnel::Now(); }

SOCKET Udp(bool any, unsigned short* port) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(any ? INADDR_ANY : INADDR_LOOPBACK);
    bind(s, (sockaddr*)&a, sizeof a);
    int n = sizeof a;
    getsockname(s, (sockaddr*)&a, &n);
    *port = ntohs(a.sin_port);
    BOOL off = FALSE;
    DWORD got;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
    return s;
}
bool Take(SOCKET s, double until, char* b, int* n, sockaddr_in* from) {
    fd_set f;
    FD_ZERO(&f);
    FD_SET(s, &f);
    const long us = (long)std::max(0.0, (until - Ms()) * 1000);
    timeval tv{us / 1000000, us % 1000000};
    if (select(0, &f, nullptr, nullptr, &tv) <= 0) return false;
    int size = sizeof *from;
    *n = recvfrom(s, b, 2000, 0, (sockaddr*)from, &size);
    return *n >= 0;
}
void Echo(SOCKET s) {
    std::thread([s] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        char b[2000];
        for (;;) {
            sockaddr_in from{};
            int n;
            if (Take(s, Ms() + 1000, b, &n, &from) && n >= 12) sendto(s, b, n, 0, (sockaddr*)&from, sizeof from);
        }
    }).detach();
}

// A socket of its own for the plain path: the same routers, but no layer of ours.
std::string Mapped(SOCKET s) {
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo("stun.cloudflare.com", "3478", &hints, &list)) return "";
    for (int i = 0; i < 6; ++i) {
        unsigned char q[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42};
        tunnel::Random(q + 8, 12);
        sendto(s, (char*)q, 20, 0, list->ai_addr, (int)list->ai_addrlen);
        unsigned char b[2000];
        int n;
        sockaddr_in from{};
        if (!Take(s, Ms() + 500, (char*)b, &n, &from)) continue;
        for (int k = 20; k + 12 <= n; k += 4 + (b[k + 3] + 3) / 4 * 4)
            if (b[k] == 0 && b[k + 1] == 0x20 && b[k + 5] == 1) {
                Addr a;
                a.port = (unsigned short)((b[k + 6] << 8 | b[k + 7]) ^ 0x2112);
                const unsigned char x[4] = {0x21, 0x12, 0xA4, 0x42};
                for (int c = 0; c < 4; ++c) a.ip[c] = b[k + 8 + c] ^ x[c];
                return a.Text();
            }
    }
    return "";
}

struct Line {
    const char* name;
    SOCKET s;
    sockaddr_storage to;
    int size;
    std::vector<double> sent, back;
    int twice = 0;
};
void Report(Line& l) {
    std::vector<double> rtt;
    double jitter = 0, before = -1, last = -1, gap = 0;
    for (size_t i = 0; i < l.sent.size(); ++i) {
        if (l.back[i] < 0) continue;
        const double r = l.back[i] - l.sent[i];
        if (before >= 0) jitter += std::fabs(r - before);
        if (last >= 0) gap = std::max(gap, l.back[i] - last);
        before = r, last = l.back[i];
        rtt.push_back(r);
    }
    std::sort(rtt.begin(), rtt.end());
    auto p = [&](double q) { return rtt.empty() ? -1.0 : rtt[std::min(rtt.size() - 1, (size_t)((double)rtt.size() * q))]; };
    std::printf("%-26s sent %6u  lost %5.2f%%  rtt median %7.2f  p95 %7.2f  p99 %7.2f  max %7.2f  jitter %5.2f  longest gap %6.1f ms\n", l.name, (unsigned)l.sent.size(),
                100.0 * (double)(l.sent.size() - rtt.size()) / (double)std::max<size_t>(1, l.sent.size()), p(0.5), p(0.95), p(0.99), rtt.empty() ? -1 : rtt.back(), rtt.size() > 1 ? jitter / (double)(rtt.size() - 1) : 0, gap);
    std::fflush(stdout);
}
// All lines at the same time, so that they see the same network: per line rate packets a second out, and as many back.
void Play(std::vector<Line*> lines, double seconds, double rate) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    const size_t count = (size_t)(seconds * rate);
    for (auto* l : lines) l->sent.assign(count, 0), l->back.assign(count, -1);
    const double begin = Ms();
    auto take = [&](double until) {
        while (Ms() < until) {
            fd_set f;
            FD_ZERO(&f);
            for (auto* l : lines) FD_SET(l->s, &f);
            const long us = (long)std::max(0.0, (until - Ms()) * 1000);
            timeval tv{us / 1000000, us % 1000000};
            if (select(0, &f, nullptr, nullptr, &tv) <= 0) return;
            for (auto* l : lines) {
                if (!FD_ISSET(l->s, &f)) continue;
                char b[2000];
                sockaddr_in from{};
                int size = sizeof from;
                const int n = recvfrom(l->s, b, sizeof b, 0, (sockaddr*)&from, &size);
                unsigned v[3];
                if (n < 12) continue;
                memcpy(v, b, 12);
                if (v[0] != 0x54455354 || v[1] >= count) continue;
                if (l->back[v[1]] >= 0) ++l->twice;
                else l->back[v[1]] = Ms();
            }
        }
    };
    for (size_t i = 0; i < count; ++i) {
        for (auto* l : lines) {
            char b[160] = {};  // between a command packet of the player (60) and a snapshot of the server (some hundreds)
            const unsigned v[3] = {0x54455354, (unsigned)i, 0};
            memcpy(b, v, 12);
            l->sent[i] = Ms();
            sendto(l->s, b, sizeof b, 0, (sockaddr*)&l->to, l->size);
        }
        take(begin + (double)(i + 1) * 1000 / rate);
    }
    take(Ms() + 1500);
}
const char* Words(tunnel::Kind k) { return k == tunnel::Kind::Network ? "same network" : k == tunnel::Kind::Direct ? "direct" : k == tunnel::Kind::Relay ? "relay" : "none"; }
template <class F>
bool Until(double ms, F f) {
    for (const double end = Ms() + ms; Ms() < end; Sleep(20))
        if (f()) return true;
    return false;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string role = argc > 1 ? argv[1] : "", url = Var("PARTY_URL"), link = Var("PARTY_LINK");
    if (url.empty() || link.empty() || (role != "host" && !((role == "guest" || role == "share" || role == "open") && argc > 2))) return std::puts("see the source"), 2;
    timeBeginPeriod(1);
    CoreOptions o;
    o.service = [&] { return Service{url, link}; };
    o.link = link;
    o.changed = [](unsigned) {};
    o.net.fault = [](const Addr* to) { return to && g_noDirect ? -1 : 0; };
    Core c(o);
    const double began = Ms();
    g_noDirect = Var("PARTY_RELAY") == "1";
    role == "host" || role == "share" ? c.Start("host") : c.Join(argv[2], Var("PARTY_NAME", "guest"));
    if (!Until(20000, [&] { return c.Now().state == State::Online; })) return std::printf("not in the party: %s\n", c.Now().error.c_str()), 1;
    std::printf("in the party after %.0f ms\n", Ms() - began);
    const std::string codeFile = Var("PARTY_CODEFILE");
    auto write = [](const std::string& file, const std::string& text) {
        if (FILE* f = fopen(file.c_str(), "wb")) std::fputs(text.c_str(), f), fclose(f);
    };
    auto stop = [] { return GetFileAttributesA("stop.txt") != INVALID_FILE_ATTRIBUTES; };
    if (role == "share" || role == "open") {
        if (role == "share") {
            Hosted h;
            h.game = "cod2", h.port = (unsigned short)atoi(argv[2]);
            c.Announce(h);
            write(codeFile, c.Now().code);
        } else {
            std::string address, why;
            if (!Until(20000, [&] { return !c.Now().games.empty() && c.Now().games[0].reachable; }) || !c.Open(c.Now().games[0].id, &address, &why)) return std::printf("not open: %s\n", why.c_str()), 1;
            write(Var("PARTY_ADDRESSFILE"), address);
        }
        for (const double end = Ms() + atof(Var("PARTY_SECONDS", "300").c_str()) * 1000; Ms() < end && !stop(); Sleep(5000))
            for (const auto& m : c.Now().members)
                if (!m.me) {
                    const auto s = c.Peer(m.id);
                    std::printf("route: %s, %.2f ms, jitter %.2f, loss %.1f%%, changes %d\n", Words(s.kind), s.rtt, s.jitter, s.loss * 100, s.changes), std::fflush(stdout);
                }
        c.Quit(400);
        return 0;
    }
    unsigned short port, plainPort;
    const SOCKET plain = Udp(true, &plainPort);
    std::string mapped = Mapped(plain);
    c.Say("plain " + mapped);
    auto plainOf = [&](const char* who) {
        Addr a;
        for (const auto& m : c.Now().messages)
            if (m.name == who && m.text.compare(0, 6, "plain ") == 0) Addr::Parse(m.text.substr(6), &a);
        return a;
    };
    if (role == "host") {
        const SOCKET game = Udp(false, &port);
        Echo(game);
        Echo(plain);
        Hosted h;
        h.game = "test", h.port = port;
        c.Announce(h);
        const std::string file = Var("PARTY_CODEFILE");
        if (file.empty()) std::printf("CODE %s\n", c.Now().code.c_str());
        else if (FILE* f = fopen(file.c_str(), "wb")) std::fputs(c.Now().code.c_str(), f), fclose(f);
        std::fflush(stdout);
        const double end = Ms() + atof(Var("PARTY_SECONDS", "900").c_str()) * 1000;
        std::map<std::string, tunnel::Kind> known;
        while (Ms() < end) {
            Sleep(250);
            for (const auto& m : c.Now().messages) {
                Addr a;
                if (m.mine || m.text.compare(0, 6, "plain ") || !Addr::Parse(m.text.substr(6), &a)) continue;
                sockaddr_storage to;
                const int size = a.To(&to);
                sendto(plain, "open", 4, 0, (sockaddr*)&to, size);  // keeps the way through our router open
            }
            for (const auto& m : c.Now().members)
                if (!m.me) {
                    const auto s = c.Peer(m.id);
                    auto& was = known[m.name];
                    if (s.kind != was) was = s.kind, std::printf("route to %s: %s, %.1f ms\n", m.name.c_str(), Words(was), s.rtt), std::fflush(stdout);
                }
            if (stop()) break;
        }
        c.Quit(400);
        return 0;
    }
    const double seconds = atof(Var("PARTY_TEST", "130").c_str()), rate = atof(Var("PARTY_RATE", "60").c_str());
    if (!Until(20000, [&] { return !c.Now().games.empty() && plainOf("host").port; })) return std::puts("no host"), 1;
    std::string host = c.Now().games[0].host, address, why;
    auto kind = [&] { return c.Peer(host).kind; };
    const bool direct = Until(15000, [&] { return kind() == tunnel::Kind::Direct || kind() == tunnel::Kind::Network; });
    std::printf("route to the host: %s after %.0f ms\n", Words(kind()), Ms() - began);
    if (!c.Open(c.Now().games[0].id, &address, &why)) return std::printf("%s\n", why.c_str()), 1;
    Line a{"plain UDP", plain, {}, 0, {}, {}}, b{"through TwoFly", Udp(false, &port), {}, 0, {}, {}};
    Addr to = plainOf("host");
    a.size = to.To(&a.to);
    Addr::Parse(address, &to);
    b.size = to.To(&b.to);
    if (direct) {
        Play({&a, &b}, seconds, rate);
        std::printf("--- direct (%s at the end)\n", Words(kind()));
        Report(a), Report(b);
        const auto s = c.Peer(host);
        std::printf("the layer itself measured %.1f ms, jitter %.1f, loss %.1f%%, %d changes of route\n", s.rtt, s.jitter, s.loss * 100, s.changes);
    }
    g_noDirect = true;
    Until(8000, [&] { return kind() == tunnel::Kind::Relay; });
    Sleep(1000);
    Play({&a, &b}, seconds, rate);
    std::printf("--- relay (%s at the end)\n", Words(kind()));
    Report(a), Report(b);
    c.Quit(400);
    return 0;
}
