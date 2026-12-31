#pragma once
// Carries the UDP of a game between the PCs of a party. The game itself only sees addresses on its own PC:
//
//   guest's game <-> 127.0.0.1:<port> (Open) <-> TwoFly ==== encrypted ==== TwoFly <-> 127.90.0.<n>:<own port per guest> <-> host's game
//
// Not 127.77.x.y: the mods of Call of Duty 4, SWAT 4 and FlatOut 2 keep those for their Steam players, and a hosted Call of Duty 4 then
// sent every answer to Steam (up to TwoFly 0.8.3 nobody could join one on Windows).
//
// - Per player all routes are tried at the same time: his addresses on the network, his address on the internet (a STUN server says
//   which one that is, and both sides send at once so that both routers let the other one in), an address that turns up by itself,
//   IPv6, and the relay. The fastest direct one wins; the relay is only used when there is none.
// - When a route falls silent, the same packets also go over the next one until it is clear which works. The other side takes every
//   packet once, so a game does not notice.
// - Keys: every TwoFly makes a new key pair (ECDH P-256) per party. The public one goes to the others through the party. Two keys per
//   pair of players, one for each direction (HMAC-SHA-256 over the shared secret, with the party's own secret in it); AES-128-GCM. Every packet
//   has a number that is never used twice, and is taken once (a window of 2048). What does not fit is dropped without an answer.
// - A guest reaches one thing on the PC of the host: the UDP port of a game that is hosted now. The host reaches only the
//   program on the guest's PC that sent something to the local address first.
// - Nothing waits: a packet is sent on by the thread that receives it. Only the relay has a queue (its connection can be busy),
//   and that one throws away what is old.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tunnel {

using Bytes = std::vector<unsigned char>;

double Now();  // milliseconds, never goes back
bool Random(void* p, size_t n);
std::string Hex(const void* p, size_t n);
bool FromHex(const std::string& s, void* p, size_t n);  // exactly n bytes
void Hmac(const void* key, size_t k, const std::string& text, unsigned char out[32]);

struct Addr {
    bool v6 = false;
    unsigned char ip[16] = {};
    unsigned short port = 0;
    bool operator==(const Addr& o) const { return v6 == o.v6 && port == o.port && !memcmp(ip, o.ip, 16); }
    std::string Text() const;  // "1.2.3.4:5", "[2001:db8::1]:5"
    static bool Parse(const std::string& text, Addr* out);
    int To(sockaddr_storage* out) const;
    static Addr From(const sockaddr_storage& from);
    bool Usable(bool loopback) const;  // an address of one PC (no multicast, no broadcast); loopback only in tests
    bool Private() const;              // of a network at home, or of this PC
};

// AES-128-GCM with a key that is used many times.
class Cipher {
public:
    explicit Cipher(const unsigned char key[16]);
    ~Cipher();
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;
    bool ok() const { return key_ != nullptr; }
    // out has room for n + 16
    bool Seal(const unsigned char nonce[12], const void* head, size_t h, const void* text, size_t n, unsigned char* out);
    bool Open(const unsigned char nonce[12], const void* head, size_t h, const void* sealed, size_t n, unsigned char* out);  // n - 16 bytes

private:
    BCRYPT_KEY_HANDLE key_ = nullptr;
};

// A key pair of this TwoFly, for one party. The id of a member is a hash of his public key, so nobody can be another one.
class Identity {
public:
    Identity();
    ~Identity();
    Identity(const Identity&) = delete;
    Identity& operator=(const Identity&) = delete;
    bool ok() const { return key_ != nullptr; }
    std::string id, key;  // 20 and 128 hex digits
    static std::string IdOf(const std::string& key);  // "" = not a key
    bool Agree(const std::string& other, unsigned char secret[32]) const;

private:
    BCRYPT_KEY_HANDLE key_ = nullptr;
};

// The way through a server for two PCs that cannot reach each other. The party service is one (partycore.cpp); a TURN server can
// be another one: Ready says whether a member can be reached with it now, Send may not wait, and what comes in goes to Tunnel::FromRelay.
class Relay {
public:
    virtual ~Relay() = default;
    virtual bool Ready(const std::string& member) = 0;
    virtual void Send(const std::string& member, const void* data, size_t n) = 0;
};

enum class Kind { None, Network, Direct, Relay };

struct PeerState {
    Kind kind = Kind::None;
    double rtt = -1;     // milliseconds there and back, smoothed; -1 = not known
    double jitter = 0;   // how much that varies
    double loss = 0;     // 0..1, of the last 50 questions over this route
    double heard = -1;   // milliseconds since something came from this player, -1 = never
    int changes = 0;     // how often the route changed
};

struct Options {
    bool local = false;             // tests: only 127.0.0.1
    std::string stun = "stun.cloudflare.com:3478";  // "" = none
    // Tests: what happens to a packet that goes out: < 0 lost, else so many milliseconds late. to is null for the relay.
    std::function<int(const Addr* to)> fault;
};

class Tunnel {
public:
    // secret: of the party, the same for all its members. me and relay stay alive longer than this.
    Tunnel(const Identity& me, const std::string& secret, Relay* relay, const Options& options);
    ~Tunnel();
    Tunnel(const Tunnel&) = delete;
    Tunnel& operator=(const Tunnel&) = delete;

    // Called without a lock, from a thread of this class or the one of FromRelay. Set them before Start.
    std::function<void()> onAddresses;                                            // Addresses changed: tell the others
    std::function<void(const std::string& member, const std::string&)> onMessage;  // Post of another member, once

    bool Start();
    void Stop();
    void SetSecret(const std::string& secret);  // another party: whoever was in the old one is forgotten

    std::vector<std::string> Addresses();  // of this PC, for the others
    unsigned short Port() const { return port_; }

    // Another member: his public key and addresses. Again with other addresses: those are tried as well.
    bool SetPeer(const std::string& id, const std::string& key, const std::vector<std::string>& addresses);
    void RemovePeer(const std::string& id);
    PeerState State(const std::string& id);

    void Host(uint32_t game, unsigned short port);  // members reach this UDP port on 127.0.0.1 from now on
    void Unhost(uint32_t game);
    unsigned short Open(const std::string& host, uint32_t game);  // the local port that stands for that game. 0 = not possible
    void Close(const std::string& host, uint32_t game);

    // A small text (at most 6000 bytes) to a member, over the same routes. Again until it is there, for at most a minute.
    void Post(const std::string& member, const std::string& text);

    void FromRelay(const std::string& member, const void* data, size_t n);

private:
    struct Path {
        bool relay = false;
        Addr to;
        double born = 0, pong = -1, next = 0;  // the last answer (-1 = never), and when to ask again
        double rtt = -1, jitter = 0;
        int asked = 0;                         // since the last answer
        std::deque<std::pair<uint32_t, double>> open;  // questions without an answer
        std::deque<bool> answered;             // of the last 50
    };
    struct Peer {
        std::string id;
        std::unique_ptr<Cipher> in, out;
        unsigned char saltIn[4], saltOut[4], tagIn[4], tagOut[4];
        uint64_t top = 0;  // the highest number that came in, and which of the 2048 before it did
        std::vector<uint64_t> seen = std::vector<uint64_t>(32);
        std::vector<std::unique_ptr<Path>> paths;  // [0] is the relay
        Path* route = nullptr;
        double heard = -1, active = -1e9, burst = 0;
        int changes = 0, number = 0;  // number: 127.90.0.<number>
        struct Mail { uint32_t id; std::string text; double next, until; };
        std::deque<Mail> mail;
        std::deque<uint32_t> got;
        bool gone = false;  // removed: its numbers are kept, so that an old packet stays old
    };
    struct Flow {  // host: one program of a guest
        Peer* peer;
        uint32_t game;
        unsigned short id;
        SOCKET s;
        double used;
    };
    struct Local {  // guest: the address that stands for a game
        Peer* peer;
        uint32_t game;
        SOCKET s;
        unsigned short port;
        struct Program { unsigned short id; sockaddr_in at; double used; };
        std::vector<Program> programs;
    };
    struct Late { double at; std::string member; bool relay; Addr to; Bytes data; };

    SOCKET Socket(const Addr& bindTo);
    void Run();
    // Looks up the STUN server, on a thread of its own that nobody waits for: a name lookup can take many seconds and cannot be stopped. It
    // has only this, never the Tunnel, so it may still be busy when that is gone.
    struct Lookup {
        std::mutex m;
        std::condition_variable wake;
        bool stop = false, fresh = false;
        std::vector<Addr> found;
    };
    static void Names(std::shared_ptr<Lookup> to, std::string stun);
    bool Quiet(double now) const;  // nobody plays, and nothing waits for an answer
    void Wake() { if (event_) WSASetEvent(event_); }
    void Tick(double now);
    void TickPeer(Peer& p, double now);
    void Choose(Peer& p, double now);
    void LookAtAddresses(double now);
    void AskStun(double now);
    bool FromStun(const unsigned char* d, size_t n);
    void In(Peer& p, Path* via, const Addr* from, const unsigned char* d, size_t n, double now);
    void Unpack(const unsigned char* d, size_t n, const Addr* from, const std::string* relayed, double now);
    void Out(Peer& p, Path& path, const Bytes& sealed);
    void Raw(const Addr& to, const void* d, size_t n);
    Bytes Seal(Peer& p, const unsigned char* d, size_t n);
    void SendOn(Peer& p, const unsigned char* d, size_t n, double now);  // over the route (and the next one when that is in doubt)
    void Active(Peer& p, double now);
    void Ask(Peer& p, Path& path, double now);
    void AddPath(Peer& p, const Addr& to, double now);
    void Burst(Peer& p, double now);
    bool Alive(const Peer& p, const Path& path, double now) const;
    bool Doubt(const Peer& p, const Path& path, double now) const;
    void FromLocal(Local& l, double now);
    void FromFlow(Flow& f, double now);
    void Drop(Flow& f);

    const Identity& me_;
    std::string secret_;
    Relay* const relay_;
    const Options options_;

    std::mutex m_;
    std::vector<std::function<void()>> after_;  // what to call when the lock is free
    void Unlock(std::unique_lock<std::mutex>& l);
    std::map<std::string, std::unique_ptr<Peer>> peers_;
    std::map<uint32_t, Peer*> tags_;
    std::map<uint32_t, unsigned short> hosted_;
    std::vector<std::unique_ptr<Flow>> flows_;
    std::vector<std::unique_ptr<Local>> locals_;
    std::deque<Late> late_;
    std::vector<std::string> addresses_;
    uint64_t number_ = 0;      // of the last packet, for all players together
    uint32_t question_ = 0, mail_ = 0;
    int next_ = 1;
    SOCKET s4_ = INVALID_SOCKET, s6_ = INVALID_SOCKET;
    std::atomic<unsigned short> port_{0};
    unsigned short port6_ = 0;
    WSAEVENT event_ = nullptr;
    HANDLE stop_ = nullptr;
    std::thread thread_;
    std::shared_ptr<Lookup> names_;
    std::vector<Addr> stunAt_;
    Addr mapped_;
    bool hasMapped_ = false;
    double stunNext_ = 0, addressNext_ = 0, tickNext_ = 0;
    int stunAsked_ = 0;
    unsigned char stunId_[12] = {};
};

}  // namespace tunnel
