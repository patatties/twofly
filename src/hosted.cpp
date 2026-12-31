#include "hosted.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>

#include "servers.h"

namespace hosted {
namespace {

// Protocols: Call of Duty 2 is 115 to 118, Call of Duty 4 is 6 or 7 (CoD4x up to 20), and Half-Life is 47.
const Game kGames[] = {
    {"cod2", Way::GetInfo, 28960, 4, 100, 199, ""},
    {"cod4", Way::GetInfo, 28960, 4, 1, 99, ""},
    {"halflife", Way::A2s, 27015, 4, 47, 48, ""},
    {"deathrally", Way::Rally, 20480, 8, 0, 0, "0.6.5"},
    {"ut2004", Way::Unreal, 7778, 1, 0, 0, "0.3.2"},
};

struct Reader {
    const std::string& d;
    size_t i;
    bool ok = true;
    int U8() { return i < d.size() ? (unsigned char)d[i++] : (ok = false, 0); }
    long long U32() {
        long long v = 0;
        for (int k = 0; k < 4; ++k) v |= (long long)U8() << (8 * k);
        return v;
    }
    void Skip(size_t n) { i + n <= d.size() ? (void)(i += n) : (void)(ok = false); }
    std::string Text() {  // up to a zero
        const size_t end = d.find('\0', i);
        if (end == std::string::npos) return ok = false, std::string();
        const std::string s = d.substr(i, end - i);
        i = end + 1;
        return s;
    }
    std::string Counted() {  // a length, and that many characters, the last one a zero. Unreal puts colours in it: 27 and three bytes
        const int n = U8();
        if (n > 127 || i + n > d.size() || (n && d[i + n - 1] != '\0')) return ok = false, std::string();
        std::string s;
        for (int k = 0; k + 1 < n; ++k) {
            if (d[i + k] == 27) {
                if (k + 4 >= n) return ok = false, std::string();
                k += 3;
            } else if (d[i + k] == 0) return ok = false, std::string();
            else if ((unsigned char)d[i + k] >= 32) s += d[i + k];
        }
        i += n;
        return s;
    }
};

int Count(long long n) { return n < 0 || n > 1000 ? 0 : (int)n; }

sockaddr_in Here(int port) {
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_addr.s_addr = htonl(INADDR_LOOPBACK), a.sin_port = htons((unsigned short)port);
    return a;
}

const std::string kA2s("\xff\xff\xff\xffTSource Engine Query\0", 25);

}  // namespace

const Game* Find(const std::string& id) {
    for (const auto& g : kGames)
        if (id == g.id) return &g;
    return nullptr;
}

bool ReadGetInfo(const Game& game, const std::string& text, unsigned short port, party::Hosted* out) {
    const size_t at = text.find("infoResponse");
    if (at != 4 || text.compare(0, 4, "\xff\xff\xff\xff") || text.size() < 17 || text[16] != '\n') return false;
    std::map<std::string, std::string> v;
    for (size_t k = text.find('\\', at); k != std::string::npos;) {
        const size_t e = text.find('\\', k + 1);
        if (e == std::string::npos) break;
        const size_t next = text.find('\\', e + 1);
        v[text.substr(k + 1, e - k - 1)] = text.substr(e + 1, next == std::string::npos ? next : next - e - 1);
        k = next;
    }
    auto number = [](const std::string& value) {
        const size_t digits = value.find_first_not_of("0123456789");
        const size_t n = digits == std::string::npos ? value.size() : digits;
        if (!n || n > 4 || value.find_first_not_of("\r\n", n) != std::string::npos) return 0;
        return std::atoi(value.c_str());
    };
    const int protocol = number(v["protocol"]);
    if (protocol < game.protocolLow || protocol > game.protocolHigh) return false;
    out->port = port, out->map = v["mapname"], out->mode = servers::ModeName(game.id, v["gametype"]), out->name = servers::ToUtf8(v["hostname"]);
    out->players = number(v["clients"]), out->max = number(v["sv_maxclients"]);
    out->password = v["pswrd"] == "1" || v["isPrivate"] == "1";
    return true;
}

bool ReadA2s(const Game& game, const std::string& d, unsigned short port, party::Hosted* out) {
    if (d.size() < 6 || d.compare(0, 4, "\xff\xff\xff\xff") != 0 || (d[4] != 'm' && d[4] != 'I')) return false;
    Reader r{d, 5};
    int protocol = 0;
    if (d[4] == 'I') protocol = r.U8();
    else r.Text();  // its own address, of any network card: of no use
    party::Hosted h = *out;
    h.name = servers::ToUtf8(r.Text()), h.map = r.Text();
    r.Text(), r.Text();  // folder and game
    if (d[4] == 'I') r.Skip(2);
    h.players = r.U8(), h.max = r.U8();
    if (d[4] == 'I') r.U8();  // bots
    else protocol = r.U8();
    r.Skip(2);  // dedicated or not, and on what
    h.password = r.U8() != 0;
    if (!r.ok || protocol < game.protocolLow || protocol > game.protocolHigh || h.map.empty()) return false;
    h.port = port;
    *out = h;
    return true;
}

bool ReadUnreal(const std::string& d, unsigned short port, party::Hosted* out) {
    if (port < 2 || d.size() < 6 || d.compare(1, 4, std::string(4, '\0')) != 0) return false;
    Reader r{d, 5};
    r.Skip(4);      // its number
    r.Counted();    // its address: empty
    r.Skip(8);      // both ports: 0 on some versions
    party::Hosted h = *out;
    h.name = servers::ToUtf8(r.Counted()), h.map = r.Counted(), h.mode = r.Counted();
    h.players = Count(r.U32()), h.max = Count(r.U32());
    if (!r.ok || h.map.empty()) return false;
    if (h.mode.size() > 1 && h.mode[0] == 'x') h.mode.erase(0, 1);  // xDeathMatch
    h.port = (unsigned short)(port - 1);
    *out = h;
    return true;
}

// Protocol 3 predates guest relay. Require a release number, not a numeric prefix of a preview tag.
bool RallyVersion(const std::string& version) {
    if (version.size() > 15) return false;
    int v[3]{};
    size_t i = 0;
    for (int& part : v) {
        if (i && (i == version.size() || version[i++] != '.')) return false;
        const size_t start = i;
        while (i < version.size() && version[i] >= '0' && version[i] <= '9') {
            if (i - start >= 5 || (i > start && version[start] == '0')) return false;
            part = part * 10 + version[i++] - '0';
        }
        if (start == i) return false;
    }
    return i == version.size() && (v[0] || v[1] > 6 || (v[1] == 6 && v[2] >= 5));
}

bool ReadRally(const std::string& d, unsigned short port, party::Hosted* out) {
    if (!Find("deathrally")->QueryPort(port) || d.size() != 56 || d.compare(0, 5, "DRL\x03\x02")) return false;
    if (d.compare(8, 4, std::string(4, '\0')) == 0 || d.compare(12, 4, std::string(4, '\0')) != 0) return false;
    const size_t name = d.find('\0', 16), version = d.find('\0', 36);
    if (name <= 16 || name >= 28 || version >= 52) return false;
    const std::string release = d.substr(36, version - 36);
    if (!RallyVersion(release) || d[28] < 1 || d[28] > 4 || d[29] != (d[28] < 4) ||
        d[30] < 1 || d[30] > 9 || (unsigned char)d[31] > 1 || (unsigned char)d[52] > 1) return false;
    out->version = release, out->port = port, out->name = servers::ToUtf8(d.substr(16, name - 16));
    out->players = d[28], out->max = 4, out->password = d[52] != 0;
    out->mode = servers::DeathRallyMode(d[30], d[31]);
    return true;
}

bool Ask(const Game& game, unsigned short first, party::Hosted* out) {
    // Only the test service can substitute a single local responder for the fixed game ports.
    const bool rally = game.way == Way::Rally;
    if (rally && first) return false;
    Game probe = game;
    if (first) {
        wchar_t test[2]{};
        if (GetEnvironmentVariableW(L"TWOFLY_TESTMODE", test, 2) != 1 || test[0] != L'1' || first < 1025) return false;
        probe.port = first;
        probe.ports = 1;
    }
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const DWORD wait = rally ? 1200 : 700;
    if (s == INVALID_SOCKET || setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait)) {
        if (s != INVALID_SOCKET) closesocket(s);
        WSACleanup();
        return false;
    }
    bool found = false;
    if (rally) {  // Listen on a spare slot, leaving the low ports for the game. Never broadcast or query.
        int port = probe.port + probe.ports - 1;
        for (; port >= probe.port; --port) {
            const sockaddr_in here = Here(port);
            if (!bind(s, (const sockaddr*)&here, sizeof here)) break;
        }
        if (port < probe.port) {
            closesocket(s);
            WSACleanup();
            return false;
        }
    } else {
        const std::string q = game.way == Way::GetInfo ? std::string("\xff\xff\xff\xffgetinfo party") : game.way == Way::A2s ? kA2s : std::string("\x79\0\0\0\0", 5);
        for (int port = probe.port; probe.QueryPort(port); ++port) {
            const sockaddr_in to = Here(port);
            sendto(s, q.data(), (int)q.size(), 0, (const sockaddr*)&to, sizeof to);
        }
    }
    const auto started = GetTickCount64();
    for (int n = 0; n < 12 && !found && GetTickCount64() - started < wait; ++n) {
        char buf[2048];
        sockaddr_in from{};
        int size = sizeof from;
        const int got = recvfrom(s, buf, sizeof buf, 0, (sockaddr*)&from, &size);
        if (got < 0 && WSAGetLastError() == WSAECONNRESET) continue;  // nobody on one of the ports
        if (got <= 0) break;
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
        const std::string packet(buf, got);
        const unsigned short port = ntohs(from.sin_port);
        if (!probe.QueryPort(port)) continue;  // including challenge replies, before sending anything back
        if (game.way == Way::A2s && got == 9 && packet.compare(0, 5, "\xff\xff\xff\xff" "A") == 0) {  // first the same question with this number in it
            const std::string q = kA2s + packet.substr(5);
            sendto(s, q.data(), (int)q.size(), 0, (const sockaddr*)&from, sizeof from);
            continue;
        }
        found = game.way == Way::GetInfo ? ReadGetInfo(game, packet, port, out)
                : game.way == Way::A2s   ? ReadA2s(game, packet, port, out)
                : rally                  ? ReadRally(packet, port, out)
                : ReadUnreal(packet, port, out);
    }
    closesocket(s);
    WSACleanup();
    return found;
}

}  // namespace hosted
