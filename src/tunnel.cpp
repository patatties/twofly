#include "tunnel.h"

#include <mstcpip.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "net.h"

namespace tunnel {

namespace {

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

constexpr size_t kHead = 12, kTag = 16, kMaxPacket = 65000;
constexpr double kActive = 10000;  // so long after the last packet of a game its routes are watched closely

enum Type : unsigned char { kPing = 1, kPong = 2, kToHost = 3, kToGuest = 4, kMail = 5, kMailThere = 6 };

void Put16(unsigned char* p, unsigned v) { p[0] = (unsigned char)(v >> 8), p[1] = (unsigned char)v; }
void Put32(unsigned char* p, uint32_t v) { Put16(p, v >> 16), Put16(p + 2, v & 0xFFFF); }
unsigned Get16(const unsigned char* p) { return (unsigned)p[0] << 8 | p[1]; }
uint32_t Get32(const unsigned char* p) { return (uint32_t)Get16(p) << 16 | Get16(p + 2); }
void Put64(unsigned char* p, uint64_t v) { Put32(p, (uint32_t)(v >> 32)), Put32(p + 4, (uint32_t)v); }
uint64_t Get64(const unsigned char* p) { return (uint64_t)Get32(p) << 32 | Get32(p + 4); }

struct Algorithms {  // opened once: that is slow, and they can be used by every thread
    BCRYPT_ALG_HANDLE aes = nullptr, ecdh = nullptr, hmac = nullptr;
    Algorithms() {
        BCryptOpenAlgorithmProvider(&aes, BCRYPT_AES_ALGORITHM, nullptr, 0);
        if (aes) BCryptSetProperty(aes, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, 0);
        BCryptOpenAlgorithmProvider(&ecdh, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0);
        BCryptOpenAlgorithmProvider(&hmac, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    }
};
const Algorithms& Alg() {
    static const Algorithms a;
    return a;
}

struct Socks {
    Socks() {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
    }
};

// Windows makes a program in the background slow to save power (and its timers with it); not this one while a party goes on.
void FullSpeed(bool on) {
    static std::mutex m;
    static int parties = 0;  // the old one may still say goodbye while the next one starts
    std::lock_guard<std::mutex> l(m);
    parties += on ? 1 : -1;
    if (parties != (on ? 1 : 0)) return;
    using Set = BOOL(WINAPI*)(HANDLE, int, void*, DWORD);
    if (auto set = (Set)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")) {
        struct { ULONG version, control, state; } throttle{1, on ? 1u | 4u : 0u, 0};  // execution speed, ignore timer resolution: never; or up to Windows
        set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &throttle, sizeof throttle);
    }
}

bool LoopbackIp(const sockaddr_in& a) { return (ntohl(a.sin_addr.s_addr) >> 24) == 127; }

}  // namespace

double Now() {
    static const double per = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1000.0 / (double)f.QuadPart;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * per;
}

bool Random(void* p, size_t n) { return BCryptGenRandom(nullptr, (PUCHAR)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0; }

std::string Hex(const void* p, size_t n) {
    static const char d[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) s += d[((const unsigned char*)p)[i] >> 4], s += d[((const unsigned char*)p)[i] & 15];
    return s;
}

bool FromHex(const std::string& s, void* p, size_t n) {
    if (s.size() != n * 2) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        unsigned char& b = ((unsigned char*)p)[i / 2];
        b = (unsigned char)(i % 2 ? b | v : v << 4);
    }
    return true;
}

void Hmac(const void* key, size_t k, const std::string& text, unsigned char out[32]) {
    BCRYPT_HASH_HANDLE h = nullptr;
    memset(out, 0, 32);
    if (BCryptCreateHash(Alg().hmac, &h, nullptr, 0, (PUCHAR)key, (ULONG)k, 0) < 0) return;
    BCryptHashData(h, (PUCHAR)text.data(), (ULONG)text.size(), 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
}

// ---------------------------------------------------------------- addresses

std::string Addr::Text() const {
    char b[64] = "";
    inet_ntop(v6 ? AF_INET6 : AF_INET, (void*)ip, b, sizeof b);
    return (v6 ? "[" + std::string(b) + "]" : std::string(b)) + ":" + std::to_string(port);
}
bool Addr::Parse(const std::string& text, Addr* out) {
    const size_t colon = text.rfind(':');
    if (colon == std::string::npos || text.size() > 64) return false;
    const std::string p = text.substr(colon + 1);
    if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) return false;
    const int n = atoi(p.c_str());
    if (n < 1 || n > 65535) return false;
    std::string host = text.substr(0, colon);
    Addr a;
    a.port = (unsigned short)n;
    a.v6 = !host.empty() && host[0] == '[';
    if (a.v6) {
        if (host.size() < 4 || host.back() != ']') return false;
        host = host.substr(1, host.size() - 2);
    }
    if (inet_pton(a.v6 ? AF_INET6 : AF_INET, host.c_str(), a.ip) != 1) return false;
    *out = a;
    return true;
}
int Addr::To(sockaddr_storage* out) const {
    memset(out, 0, sizeof *out);
    if (v6) {
        auto* a = (sockaddr_in6*)out;
        a->sin6_family = AF_INET6, a->sin6_port = htons(port), memcpy(&a->sin6_addr, ip, 16);
        return sizeof *a;
    }
    auto* a = (sockaddr_in*)out;
    a->sin_family = AF_INET, a->sin_port = htons(port), memcpy(&a->sin_addr, ip, 4);
    return sizeof *a;
}
Addr Addr::From(const sockaddr_storage& f) {
    Addr a;
    a.v6 = f.ss_family == AF_INET6;
    if (a.v6) a.port = ntohs(((const sockaddr_in6&)f).sin6_port), memcpy(a.ip, &((const sockaddr_in6&)f).sin6_addr, 16);
    else a.port = ntohs(((const sockaddr_in&)f).sin_port), memcpy(a.ip, &((const sockaddr_in&)f).sin_addr, 4);
    return a;
}
bool Addr::Usable(bool loopback) const {
    if (port < 1024) return false;  // no game and no TwoFly: nobody can make the others send to a DNS server
    if (v6) return !loopback && ((ip[0] & 0xE0) == 0x20 || (ip[0] & 0xFE) == 0xFC);
    if (loopback) return ip[0] == 127;
    return ip[0] != 0 && ip[0] != 127 && ip[0] < 224 && !(ip[0] == 169 && ip[1] == 254) && ip[3] != 255;
}
bool Addr::Private() const {
    if (v6) return (ip[0] & 0xFE) == 0xFC;
    return ip[0] == 10 || ip[0] == 127 || (ip[0] == 172 && (ip[1] & 0xF0) == 16) || (ip[0] == 192 && ip[1] == 168);
}

// ---------------------------------------------------------------- keys

Cipher::Cipher(const unsigned char key[16]) {
    if (BCryptGenerateSymmetricKey(Alg().aes, &key_, nullptr, 0, (PUCHAR)key, 16, 0) < 0) key_ = nullptr;
}
Cipher::~Cipher() {
    if (key_) BCryptDestroyKey(key_);
}
bool Cipher::Seal(const unsigned char nonce[12], const void* head, size_t h, const void* text, size_t n, unsigned char* out) {
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO i;
    BCRYPT_INIT_AUTH_MODE_INFO(i);
    i.pbNonce = (PUCHAR)nonce, i.cbNonce = 12, i.pbAuthData = (PUCHAR)head, i.cbAuthData = (ULONG)h, i.pbTag = out + n, i.cbTag = kTag;
    ULONG got = 0;
    return key_ && BCryptEncrypt(key_, (PUCHAR)text, (ULONG)n, &i, nullptr, 0, out, (ULONG)n, &got, 0) >= 0 && got == n;
}
bool Cipher::Open(const unsigned char nonce[12], const void* head, size_t h, const void* sealed, size_t n, unsigned char* out) {
    if (!key_ || n <= kTag) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO i;
    BCRYPT_INIT_AUTH_MODE_INFO(i);
    i.pbNonce = (PUCHAR)nonce, i.cbNonce = 12, i.pbAuthData = (PUCHAR)head, i.cbAuthData = (ULONG)h;
    i.pbTag = (PUCHAR)sealed + n - kTag, i.cbTag = kTag;
    ULONG got = 0;
    return BCryptDecrypt(key_, (PUCHAR)sealed, (ULONG)(n - kTag), &i, nullptr, 0, out, (ULONG)(n - kTag), &got, 0) >= 0 && got == n - kTag;
}

Identity::Identity() {
    BCRYPT_KEY_HANDLE k = nullptr;
    if (BCryptGenerateKeyPair(Alg().ecdh, &k, 256, 0) < 0) return;
    unsigned char blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    ULONG n = 0;
    if (BCryptFinalizeKeyPair(k, 0) < 0 || BCryptExportKey(k, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob, sizeof blob, &n, 0) < 0 || n != sizeof blob) {
        BCryptDestroyKey(k);
        return;
    }
    key_ = k;
    key = Hex(blob + sizeof(BCRYPT_ECCKEY_BLOB), 64);
    id = IdOf(key);
}
Identity::~Identity() {
    if (key_) BCryptDestroyKey(key_);
}
std::string Identity::IdOf(const std::string& key) {
    unsigned char raw[64];
    return FromHex(key, raw, 64) ? net::ShaHex(raw, 64).substr(0, 20) : std::string();
}
bool Identity::Agree(const std::string& other, unsigned char secret[32]) const {
    unsigned char blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    if (!key_ || !FromHex(other, blob + sizeof(BCRYPT_ECCKEY_BLOB), 64)) return false;
    auto* head = (BCRYPT_ECCKEY_BLOB*)blob;
    head->dwMagic = BCRYPT_ECDH_PUBLIC_P256_MAGIC, head->cbKey = 32;
    BCRYPT_KEY_HANDLE k = nullptr;
    if (BCryptImportKeyPair(Alg().ecdh, nullptr, BCRYPT_ECCPUBLIC_BLOB, &k, blob, sizeof blob, 0) < 0) return false;  // also a point that is not on the curve
    BCRYPT_SECRET_HANDLE s = nullptr;
    bool ok = BCryptSecretAgreement(key_, k, &s, 0) >= 0;
    if (ok) {
        BCryptBuffer b{sizeof BCRYPT_SHA256_ALGORITHM, KDF_HASH_ALGORITHM, (void*)BCRYPT_SHA256_ALGORITHM};
        BCryptBufferDesc d{BCRYPTBUFFER_VERSION, 1, &b};
        ULONG n = 0;
        ok = BCryptDeriveKey(s, BCRYPT_KDF_HASH, &d, secret, 32, &n, 0) >= 0 && n == 32;
        BCryptDestroySecret(s);
    }
    BCryptDestroyKey(k);
    return ok;
}

// ---------------------------------------------------------------- start and stop

Tunnel::Tunnel(const Identity& me, const std::string& secret, Relay* relay, const Options& options)
    : me_(me), secret_(secret), relay_(relay), options_(options) {
    static const Socks socks;
}
Tunnel::~Tunnel() { Stop(); }

SOCKET Tunnel::Socket(const Addr& bindTo) {
    SOCKET s = socket(bindTo.v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);  // not for the games that TwoFly starts
    BOOL off = FALSE;
    DWORD n = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &n, nullptr, nullptr);  // "nobody listens there" is no reason to stop
    const int room = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&room, sizeof room);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char*)&room, sizeof room);
    if (bindTo.v6) {
        const DWORD only = 1;
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&only, sizeof only);
    }
    sockaddr_storage a;
    const int size = bindTo.To(&a);
    if (bind(s, (sockaddr*)&a, size) || WSAEventSelect(s, event_, FD_READ)) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

namespace {
unsigned short PortOf(SOCKET s) {
    sockaddr_storage a{};
    int n = sizeof a;
    return getsockname(s, (sockaddr*)&a, &n) ? 0 : Addr::From(a).port;
}
}  // namespace

bool Tunnel::Start() {
    if (thread_.joinable()) return true;
    if (!me_.ok()) return false;
    event_ = WSACreateEvent();
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Addr any;
    if (options_.local) any.ip[0] = 127, any.ip[3] = 1;
    s4_ = Socket(any);
    if (s4_ == INVALID_SOCKET) return false;
    port_ = PortOf(s4_);
    if (!options_.local) {
        Addr six;
        six.v6 = true;
        s6_ = Socket(six);  // without IPv6 it goes on
        if (s6_ != INVALID_SOCKET) port6_ = PortOf(s6_);
    }
    LookAtAddresses(Now());
    FullSpeed(true);
    thread_ = std::thread([this] { Run(); });
    SetThreadPriority((HANDLE)thread_.native_handle(), THREAD_PRIORITY_TIME_CRITICAL);  // it does little, but that at once, next to a heavy game
    if (!options_.stun.empty()) {
        names_ = std::make_shared<Lookup>();
        std::thread(Names, names_, options_.stun).detach();
    }
    return true;
}

void Tunnel::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join(), FullSpeed(false);
    if (names_) {
        std::lock_guard<std::mutex> l(names_->m);
        names_->stop = true, names_->wake.notify_all();
    }
    names_.reset();
    std::lock_guard<std::mutex> l(m_);
    for (auto& f : flows_) closesocket(f->s);
    for (auto& x : locals_) closesocket(x->s);
    flows_.clear(), locals_.clear(), tags_.clear(), peers_.clear(), hosted_.clear(), late_.clear(), after_.clear();
    for (SOCKET* s : {&s4_, &s6_})
        if (*s != INVALID_SOCKET) closesocket(*s), *s = INVALID_SOCKET;
    if (event_) WSACloseEvent(event_), event_ = nullptr;
    if (stop_) CloseHandle(stop_), stop_ = nullptr;
}

void Tunnel::SetSecret(const std::string& secret) {
    std::lock_guard<std::mutex> l(m_);
    if (secret == secret_) return;
    secret_ = secret;
    // The keys of a player come from the secret as well: with the old ones nobody of the new party could be understood.
    for (auto& f : flows_) closesocket(f->s);
    for (auto& x : locals_) closesocket(x->s);
    flows_.clear(), locals_.clear(), tags_.clear(), peers_.clear();
}

void Tunnel::Unlock(std::unique_lock<std::mutex>& l) {
    std::vector<std::function<void()>> calls;
    calls.swap(after_);
    l.unlock();
    for (auto& c : calls) c();
}

void Tunnel::Names(std::shared_ptr<Lookup> to, std::string stun) {
    const size_t colon = stun.rfind(':');
    const std::string host = stun.substr(0, colon), port = stun.substr(colon + 1);
    for (;;) {  // also later: the PC may get another network
        addrinfo hints{}, *list = nullptr;
        hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
        std::vector<Addr> found;
        if (!getaddrinfo(host.c_str(), port.c_str(), &hints, &list)) {
            for (auto* a = list; a && found.size() < 2; a = a->ai_next) {
                sockaddr_storage s{};
                memcpy(&s, a->ai_addr, std::min(sizeof s, (size_t)a->ai_addrlen));
                found.push_back(Addr::From(s));
            }
            freeaddrinfo(list);
        }
        std::unique_lock<std::mutex> l(to->m);
        if (!found.empty()) to->found = found, to->fresh = true;
        if (to->wake.wait_for(l, std::chrono::milliseconds(found.empty() ? 5000 : 600000), [&] { return to->stop; })) return;
    }
}

// ---------------------------------------------------------------- the thread

void Tunnel::Run() {
    std::vector<unsigned char> buf(kMaxPacket + 100);
    const HANDLE wait[2] = {event_, stop_};
    for (;;) {
        DWORD ms;
        {
            std::lock_guard<std::mutex> l(m_);
            ms = !late_.empty() ? 1 : Quiet(Now()) ? 100 : 25;
        }
        if (WaitForMultipleObjects(2, wait, FALSE, ms) == WAIT_OBJECT_0 + 1) return;
        WSAResetEvent(event_);  // first this: what comes from now on sets it again
        std::unique_lock<std::mutex> l(m_);
        const double now = Now();
        for (SOCKET s : {s4_, s6_}) {
            if (s == INVALID_SOCKET) continue;
            for (int i = 0; i < 256; ++i) {
                sockaddr_storage from{};
                int size = sizeof from;
                const int n = recvfrom(s, (char*)buf.data(), (int)buf.size(), 0, (sockaddr*)&from, &size);
                if (n < 0) {
                    if (WSAGetLastError() == WSAEWOULDBLOCK) break;
                    continue;
                }
                const Addr a = Addr::From(from);
                if (!FromStun(buf.data(), (size_t)n)) Unpack(buf.data(), (size_t)n, &a, nullptr, now);
            }
        }
        for (size_t i = 0; i < locals_.size(); ++i) FromLocal(*locals_[i], now);
        for (size_t i = 0; i < flows_.size(); ++i) FromFlow(*flows_[i], now);
        if (now >= tickNext_) tickNext_ = now + 25, Tick(now);
        for (size_t i = 0; i < late_.size();)  // tests only
            if (late_[i].at <= now) {
                Late x = std::move(late_[i]);
                late_.erase(late_.begin() + (long)i);
                if (x.relay) relay_->Send(x.member, x.data.data(), x.data.size());
                else Raw(x.to, x.data.data(), x.data.size());
            } else ++i;
        Unlock(l);
    }
}

bool Tunnel::Quiet(double now) const {
    return std::all_of(peers_.begin(), peers_.end(), [&](const auto& x) {
        const Peer& p = *x.second;
        return p.gone || (now - p.active > kActive && now > p.burst && p.mail.empty());
    });
}

void Tunnel::Tick(double now) {
    if (now >= addressNext_) LookAtAddresses(now);
    if (now >= stunNext_) AskStun(now);
    for (auto& p : peers_)
        if (!p.second->gone) TickPeer(*p.second, now);
    for (size_t i = 0; i < flows_.size();)
        if (now - flows_[i]->used > 600000) Drop(*flows_[i]);
        else ++i;
}

// ---------------------------------------------------------------- the addresses of this PC

void Tunnel::LookAtAddresses(double now) {
    addressNext_ = now + 5000;
    std::vector<std::string> list;
    auto add = [&](Addr a) {
        if (a.Usable(options_.local) && list.size() < 14 && std::find(list.begin(), list.end(), a.Text()) == list.end()) list.push_back(a.Text());
    };
    if (options_.local) {
        Addr a;
        a.ip[0] = 127, a.ip[3] = 1, a.port = port_;
        add(a);
    }
    for (SOCKET s : {s4_, s6_}) {
        if (s == INVALID_SOCKET || options_.local) continue;
        std::vector<char> b(16384);
        DWORD n = 0;
        if (WSAIoctl(s, SIO_ADDRESS_LIST_QUERY, nullptr, 0, b.data(), (DWORD)b.size(), &n, nullptr, nullptr)) continue;
        const auto* l = (const SOCKET_ADDRESS_LIST*)b.data();
        int six = 0;
        for (int i = 0; i < l->iAddressCount; ++i) {
            sockaddr_storage x{};
            memcpy(&x, l->Address[i].lpSockaddr, std::min(sizeof x, (size_t)l->Address[i].iSockaddrLength));
            Addr a = Addr::From(x);
            a.port = a.v6 ? port6_ : port_.load();
            if (a.v6 && ++six > 4) break;
            add(a);
        }
    }
    if (hasMapped_) add(mapped_);
    if (list != addresses_) {
        const bool first = addresses_.empty();
        addresses_ = list;
        if (!first) {  // another network, or the internet is back
            stunNext_ = std::min(stunNext_, now + 200);
            for (auto& p : peers_) Burst(*p.second, now);
        }
        if (onAddresses) after_.push_back(onAddresses);
    }
}

std::vector<std::string> Tunnel::Addresses() {
    std::lock_guard<std::mutex> l(m_);
    return addresses_;
}

// RFC 5389, only the question which address the internet sees. It also keeps the way through the router open.
void Tunnel::AskStun(double now) {
    if (names_) {
        std::lock_guard<std::mutex> l(names_->m);
        if (names_->fresh) stunAt_ = names_->found, names_->fresh = false;
    }
    if (stunAt_.empty()) {
        stunNext_ = now + 250;
        return;
    }
    if (stunAsked_ >= 4 && hasMapped_) hasMapped_ = false, addressNext_ = 0;  // no internet any more
    stunNext_ = now + (stunAsked_ < 4 ? 500 : 5000);
    unsigned char q[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42};
    if (!stunAsked_) Random(stunId_, 12);
    memcpy(q + 8, stunId_, 12);
    Raw(stunAt_[(size_t)stunAsked_ % stunAt_.size()], q, 20);
    ++stunAsked_;
}

bool Tunnel::FromStun(const unsigned char* d, size_t n) {
    if (n < 20 || d[0] != 1 || d[1] != 1 || Get32(d + 4) != 0x2112A442 || memcmp(d + 8, stunId_, 12)) return false;
    for (size_t i = 20; i + 4 <= n;) {
        const unsigned type = Get16(d + i), len = Get16(d + i + 2);
        if (i + 4 + len > n) break;
        if (type == 0x20 && len >= 8 && d[i + 5] == 1) {
            Addr a;
            a.port = (unsigned short)(Get16(d + i + 6) ^ 0x2112);
            const uint32_t ip = Get32(d + i + 8) ^ 0x2112A442;
            Put32(a.ip, ip);
            stunAsked_ = 0, stunNext_ = Now() + 20000;
            if (!hasMapped_ || !(mapped_ == a)) mapped_ = a, hasMapped_ = true, LookAtAddresses(Now());
            return true;
        }
        i += 4 + ((len + 3) & ~3u);
    }
    return true;
}

// ---------------------------------------------------------------- players

bool Tunnel::SetPeer(const std::string& id, const std::string& key, const std::vector<std::string>& addresses) {
    if (id == me_.id || Identity::IdOf(key) != id) return false;
    std::unique_lock<std::mutex> l(m_);
    auto& slot = peers_[id];
    const double now = Now();
    if (!slot) {
        unsigned char shared[32], prk[32], in[32], out[32];
        if (peers_.size() > 200 || !me_.Agree(key, shared)) return peers_.erase(id), false;
        Hmac(secret_.data(), secret_.size(), std::string((char*)shared, 32), prk);
        Hmac(prk, 32, "twofly party 1 " + id + " " + me_.id, in);
        Hmac(prk, 32, "twofly party 1 " + me_.id + " " + id, out);
        auto p = std::make_unique<Peer>();
        p->id = id;
        p->in = std::make_unique<Cipher>(in), p->out = std::make_unique<Cipher>(out);
        memcpy(p->saltIn, in + 16, 4), memcpy(p->saltOut, out + 16, 4), memcpy(p->tagIn, in + 20, 4), memcpy(p->tagOut, out + 20, 4);
        SecureZeroMemory(shared, 32), SecureZeroMemory(prk, 32), SecureZeroMemory(in, 32), SecureZeroMemory(out, 32);
        if (!p->in->ok() || !p->out->ok()) return peers_.erase(id), false;
        p->number = next_++;
        p->paths.push_back(std::make_unique<Path>());
        p->paths[0]->relay = true;
        tags_[Get32(p->tagIn)] = p.get();
        slot = std::move(p);
        Burst(*slot, now);
    }
    if (slot->gone) slot->gone = false, Burst(*slot, now);
    size_t tried = 0;
    for (const auto& t : addresses) {
        Addr a;
        if (++tried <= 16 && Addr::Parse(t, &a) && a.Usable(options_.local)) AddPath(*slot, a, now);
    }
    Unlock(l);
    return true;
}

void Tunnel::RemovePeer(const std::string& id) {
    std::unique_lock<std::mutex> l(m_);
    const auto it = peers_.find(id);
    if (it == peers_.end()) return;
    Peer& p = *it->second;
    p.gone = true, p.route = nullptr, p.mail.clear(), p.heard = -1;
    p.paths.resize(1);
    *p.paths[0] = Path();
    p.paths[0]->relay = true;
    for (size_t i = 0; i < flows_.size();)
        if (flows_[i]->peer == &p) Drop(*flows_[i]);
        else ++i;
    for (size_t i = 0; i < locals_.size();)
        if (locals_[i]->peer == &p) closesocket(locals_[i]->s), locals_.erase(locals_.begin() + (long)i);
        else ++i;
    Unlock(l);
}

PeerState Tunnel::State(const std::string& id) {
    std::lock_guard<std::mutex> l(m_);
    PeerState s;
    const auto it = peers_.find(id);
    if (it == peers_.end() || it->second->gone) return s;
    const Peer& p = *it->second;
    if (p.heard >= 0) s.heard = Now() - p.heard;
    s.changes = p.changes;
    if (!p.route) return s;
    s.kind = p.route->relay ? Kind::Relay : p.route->to.Private() ? Kind::Network : Kind::Direct;
    if (p.route->to.v6 && s.kind == Kind::Direct)  // at home IPv6 has addresses of the internet too: the first half is the network
        for (const auto& t : addresses_) {
            Addr a;
            if (Addr::Parse(t, &a) && a.v6 && !memcmp(a.ip, p.route->to.ip, 8)) s.kind = Kind::Network;
        }
    s.rtt = p.route->rtt, s.jitter = p.route->jitter;
    if (!p.route->answered.empty())
        s.loss = (double)std::count(p.route->answered.begin(), p.route->answered.end(), false) / (double)p.route->answered.size();
    return s;
}

void Tunnel::AddPath(Peer& p, const Addr& to, double now) {
    for (auto& x : p.paths)
        if (!x->relay && x->to == to) return;
    if (p.paths.size() > 24) {  // the one that is silent the longest makes room
        size_t worst = 0;
        for (size_t i = 1; i < p.paths.size(); ++i)
            if (p.paths[i].get() != p.route && !Alive(p, *p.paths[i], now) && (!worst || p.paths[i]->born < p.paths[worst]->born)) worst = i;
        if (!worst) return;
        p.paths.erase(p.paths.begin() + (long)worst);
    }
    auto x = std::make_unique<Path>();
    x->to = to, x->born = now;
    p.paths.push_back(std::move(x));
    if (p.burst < now + 5000) p.burst = now + 5000;
}

// For some seconds every address is asked four times a second. Both sides do so at the same time, that is what opens the routers.
void Tunnel::Burst(Peer& p, double now) {
    p.burst = now + 8000;
    Wake();
    for (auto& x : p.paths)
        if (!x->relay) x->next = std::min(x->next, now);
}

bool Tunnel::Alive(const Peer& p, const Path& x, double now) const {
    if (x.relay) return relay_ && relay_->Ready(p.id);
    return x.pong >= 0 && now - x.pong < (now - p.active < kActive ? 2000 : 16000);
}
bool Tunnel::Doubt(const Peer& p, const Path& x, double now) const {
    if (x.relay) return false;
    return now - x.pong > std::max(250.0, 150 + 2.5 * x.rtt) && x.asked >= 2 && now - p.active < kActive;
}

void Tunnel::Choose(Peer& p, double now) {
    auto cost = [](const Path& x) { return x.rtt + (x.to.Private() ? 0 : 1); };  // about the same: then the one on the network
    Path* best = nullptr;
    for (auto& x : p.paths)
        if (!x->relay && Alive(p, *x, now) && !Doubt(p, *x, now) && (!best || cost(*x) < cost(*best))) best = x.get();
    Path* now_ = p.route;
    if (now_ && !Alive(p, *now_, now)) now_ = nullptr;
    Path* to = now_;
    if (best && (!now_ || now_->relay || Doubt(p, *now_, now) || cost(*best) < cost(*now_) * 0.8 - 0.5)) to = best;
    if (!to && Alive(p, *p.paths[0], now)) to = p.paths[0].get();
    if (to == p.route) return;
    if (to && p.route) ++p.changes;
    p.route = to;
    if (to && to->relay) to->next = 0;
}

void Tunnel::TickPeer(Peer& p, double now) {
    const bool active = now - p.active < kActive;
    Choose(p, now);
    for (size_t i = 0; i < p.paths.size(); ++i) {
        Path& x = *p.paths[i];
        while (!x.open.empty() && now - x.open.front().second > 2000) {
            x.open.pop_front();
            x.answered.push_back(false);
            if (x.answered.size() > 50) x.answered.pop_front();
        }
        if (now < x.next) continue;
        if (x.relay) {  // costs a message each time: only when it is what we use, or to say hello when there is nothing else yet
            if (!Alive(p, x, now) || (p.route && p.route != &x)) {
                x.next = now + 250;
                continue;
            }
            Ask(p, x, now);
            x.next = now + (active ? 1000 : x.pong < 0 && x.asked < 10 ? 1000 : 30000);
        } else {
            const bool alive = Alive(p, x, now);
            Ask(p, x, now);
            if (alive) x.next = now + (&x == p.route ? (active ? 100 : 4000) : active ? 500 : 5000);
            else x.next = now + (now < p.burst ? 250 : now - x.born < 60000 || active ? 3000 : 15000);
        }
    }
    for (size_t i = 0; i < p.mail.size();) {
        auto& m = p.mail[i];
        if (now > m.until) {
            p.mail.erase(p.mail.begin() + (long)i);
            continue;
        }
        if (p.route && now >= m.next && i < 32) {
            m.next = now + std::max(300.0, 3 * p.route->rtt);
            Bytes b(5 + m.text.size());
            b[0] = kMail, Put32(&b[1], m.id), memcpy(b.data() + 5, m.text.data(), m.text.size());
            Out(p, *p.route, Seal(p, b.data(), b.size()));
        }
        ++i;
    }
}

void Tunnel::Ask(Peer& p, Path& x, double now) {
    unsigned char b[6] = {kPing};
    Put32(b + 1, ++question_);
    b[5] = !p.route || p.route->relay;  // there is no direct route yet: try now
    x.open.push_back({question_, now});
    if (x.open.size() > 64) x.open.pop_front();
    ++x.asked;
    Out(p, x, Seal(p, b, sizeof b));
}

// ---------------------------------------------------------------- packets

Bytes Tunnel::Seal(Peer& p, const unsigned char* d, size_t n) {
    Bytes b(kHead + n + kTag);
    unsigned char nonce[12];
    memcpy(b.data(), p.tagOut, 4), Put64(&b[4], ++number_);
    memcpy(nonce, p.saltOut, 4), memcpy(nonce + 4, &b[4], 8);
    if (!p.out->Seal(nonce, b.data(), kHead, d, n, b.data() + kHead)) b.clear();
    return b;
}

void Tunnel::Raw(const Addr& to, const void* d, size_t n) {
    const SOCKET s = to.v6 ? s6_ : s4_;
    if (s == INVALID_SOCKET) return;
    sockaddr_storage a;
    const int size = to.To(&a);
    sendto(s, (const char*)d, (int)n, 0, (const sockaddr*)&a, size);
}

void Tunnel::Out(Peer& p, Path& x, const Bytes& b) {
    if (b.empty()) return;
    if (options_.fault) {
        const int ms = options_.fault(x.relay ? nullptr : &x.to);
        if (ms < 0) return;
        if (ms > 0) return late_.push_back({Now() + ms, p.id, x.relay, x.to, b});
    }
    if (x.relay) {
        if (relay_) relay_->Send(p.id, b.data(), b.size());
    } else Raw(x.to, b.data(), b.size());
}

// A packet of a game, in or out. With the first one all routes are watched more closely, and what was good enough a moment ago
// gets the time to answer.
void Tunnel::Active(Peer& p, double now) {
    if (now - p.active >= kActive)
        for (auto& x : p.paths) {
            if (!x->relay && Alive(p, *x, now)) x->pong = now;
            x->next = now, x->asked = 0;
        }
    p.active = now;
}

void Tunnel::SendOn(Peer& p, const unsigned char* d, size_t n, double now) {
    Active(p, now);
    if (!p.route) Choose(p, now);
    if (!p.route) return;
    const Bytes b = Seal(p, d, n);
    Out(p, *p.route, b);
    if (Doubt(p, *p.route, now)) {
        Path* other = nullptr;
        for (auto& x : p.paths)
            if (x.get() != p.route && !x->relay && Alive(p, *x, now) && (!other || x->rtt < other->rtt)) other = x.get();
        if (!other && Alive(p, *p.paths[0], now)) other = p.paths[0].get();
        if (other) Out(p, *other, b);
    }
}

void Tunnel::Unpack(const unsigned char* d, size_t n, const Addr* from, const std::string* relayed, double now) {
    if (n <= kHead + kTag || n > kMaxPacket) return;
    const auto it = tags_.find(Get32(d));
    if (it == tags_.end()) return;
    Peer& p = *it->second;
    if (p.gone || (relayed && *relayed != p.id) || (from && !from->Usable(options_.local))) return;
    const uint64_t number = Get64(d + 4);
    if (!number || number + 2048 <= p.top) return;
    if (number <= p.top && (p.seen[(number / 64) % 32] >> (number % 64) & 1)) return;
    unsigned char nonce[12];
    memcpy(nonce, p.saltIn, 4), memcpy(nonce + 4, d + 4, 8);
    static thread_local Bytes text;
    text.resize(n);
    if (!p.in->Open(nonce, d, kHead, d + kHead, n - kHead, text.data())) return;
    // Only now it is certain that this is of that player, and new.
    if (number > p.top) {
        const uint64_t a = p.top / 64, b = number / 64;
        for (uint64_t i = a + 1; i <= b && i <= a + 32; ++i) p.seen[i % 32] = 0;
        p.top = number;
    }
    p.seen[(number / 64) % 32] |= 1ull << (number % 64);
    p.heard = now;
    Path* via = relayed ? p.paths[0].get() : nullptr;
    if (from) {
        auto look = [&] {
            for (auto& x : p.paths)
                if (!x->relay && x->to == *from) via = x.get();
        };
        look();
        if (!via) AddPath(p, *from, now), look();  // his router uses another port for us than for the STUN server
    }
    if (via) In(p, via, from, text.data(), n - kHead - kTag, now);
}

void Tunnel::In(Peer& p, Path* via, const Addr*, const unsigned char* d, size_t n, double now) {
    switch (d[0]) {
        case kPing: {
            if (n != 6) return;
            unsigned char b[5] = {kPong};
            memcpy(b + 1, d + 1, 4);
            Out(p, *via, Seal(p, b, sizeof b));
            if (!via->relay && via->pong < 0) via->next = std::min(via->next, now);  // it gets here, so ask the same way back at once
            if (via->relay && d[5] && p.burst < now - 5000) Burst(p, now);
            return;
        }
        case kPong: {
            if (n != 5) return;
            const uint32_t id = Get32(d + 1);
            for (size_t i = 0; i < via->open.size(); ++i) {
                if (via->open[i].first != id) continue;
                const double rtt = now - via->open[i].second;
                via->open.erase(via->open.begin() + (long)i);
                via->answered.push_back(true);
                if (via->answered.size() > 50) via->answered.pop_front();
                if (via->rtt < 0) via->rtt = rtt, via->jitter = 0;
                else via->jitter += (std::fabs(rtt - via->rtt) - via->jitter) / 8, via->rtt += (rtt - via->rtt) / 8;
                via->pong = now, via->asked = 0;
                Choose(p, now);
                return;
            }
            return;
        }
        case kToHost: {
            if (n < 7) return;
            const uint32_t game = Get32(d + 1);
            const auto h = hosted_.find(game);
            if (h == hosted_.end()) return;
            const unsigned short id = (unsigned short)Get16(d + 5);
            Active(p, now);
            Flow *flow = nullptr, *oldest = nullptr;
            int count = 0;
            for (auto& f : flows_) {
                if (f->peer != &p || f->game != game) continue;
                ++count;
                if (f->id == id) flow = f.get();
                if (!oldest || f->used < oldest->used) oldest = f.get();
            }
            if (!flow) {
                if (count >= 16) {
                    if (now - oldest->used < 10000) return;
                    Drop(*oldest);
                }
                Addr a;  // an address of its own for every guest, where the PC has those (a Mac has only 127.0.0.1). Never 127.77: see tunnel.h
                a.ip[0] = 127, a.ip[1] = 90, a.ip[2] = (unsigned char)(p.number >> 8), a.ip[3] = (unsigned char)p.number;
                SOCKET s = Socket(a);
                if (s == INVALID_SOCKET) a.ip[1] = a.ip[2] = 0, a.ip[3] = 1, s = Socket(a);
                if (s == INVALID_SOCKET) return;
                flows_.push_back(std::make_unique<Flow>(Flow{&p, game, id, s, now}));
                flow = flows_.back().get();
            }
            flow->used = now;
            sockaddr_in to{};
            to.sin_family = AF_INET, to.sin_port = htons(h->second), to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            sendto(flow->s, (const char*)d + 7, (int)n - 7, 0, (sockaddr*)&to, sizeof to);
            return;
        }
        case kToGuest: {
            if (n < 7) return;
            const uint32_t game = Get32(d + 1);
            const unsigned short id = (unsigned short)Get16(d + 5);
            Active(p, now);
            for (auto& l : locals_)
                if (l->peer == &p && l->game == game)
                    for (auto& x : l->programs)
                        if (x.id == id) sendto(l->s, (const char*)d + 7, (int)n - 7, 0, (sockaddr*)&x.at, sizeof x.at);
            return;
        }
        case kMail: {
            if (n < 6 || n > 6100) return;
            unsigned char b[5] = {kMailThere};
            memcpy(b + 1, d + 1, 4);
            Out(p, *via, Seal(p, b, sizeof b));
            const uint32_t id = Get32(d + 1);
            if (std::find(p.got.begin(), p.got.end(), id) != p.got.end()) return;
            p.got.push_back(id);
            if (p.got.size() > 1024) p.got.pop_front();
            if (onMessage) after_.push_back([f = onMessage, who = p.id, text = std::string((const char*)d + 5, n - 5)] { f(who, text); });
            return;
        }
        case kMailThere: {
            if (n != 5) return;
            const uint32_t id = Get32(d + 1);
            for (size_t i = 0; i < p.mail.size(); ++i)
                if (p.mail[i].id == id) return void(p.mail.erase(p.mail.begin() + (long)i));
            return;
        }
    }
}

void Tunnel::FromRelay(const std::string& member, const void* data, size_t n) {
    std::unique_lock<std::mutex> l(m_);
    Unpack((const unsigned char*)data, n, nullptr, &member, Now());
    Unlock(l);
}

void Tunnel::Post(const std::string& member, const std::string& text) {
    std::lock_guard<std::mutex> l(m_);
    const auto it = peers_.find(member);
    if (it == peers_.end() || it->second->gone || text.empty() || text.size() > 6000 || it->second->mail.size() >= 1000) return;
    it->second->mail.push_back({++mail_, text, 0, Now() + 60000});
    Wake();
}

// ---------------------------------------------------------------- the games on this PC

void Tunnel::Host(uint32_t game, unsigned short port) {
    std::lock_guard<std::mutex> l(m_);
    if (port >= 1024) hosted_[game] = port;
}
void Tunnel::Unhost(uint32_t game) {
    std::lock_guard<std::mutex> l(m_);
    hosted_.erase(game);
    for (size_t i = 0; i < flows_.size();)
        if (flows_[i]->game == game) Drop(*flows_[i]);
        else ++i;
}
void Tunnel::Drop(Flow& f) {
    closesocket(f.s);
    for (size_t i = 0; i < flows_.size(); ++i)
        if (flows_[i].get() == &f) return void(flows_.erase(flows_.begin() + (long)i));
}

unsigned short Tunnel::Open(const std::string& host, uint32_t game) {
    std::lock_guard<std::mutex> l(m_);
    const auto it = peers_.find(host);
    if (it == peers_.end() || it->second->gone || !event_) return 0;
    for (auto& x : locals_)
        if (x->peer == it->second.get() && x->game == game) return x->port;
    if (locals_.size() >= 32) return 0;
    Addr a;
    a.ip[0] = 127, a.ip[3] = 1;
    const SOCKET s = Socket(a);
    if (s == INVALID_SOCKET) return 0;
    const unsigned short port = PortOf(s);
    locals_.push_back(std::make_unique<Local>(Local{it->second.get(), game, s, port, {}}));
    Burst(*it->second, Now());
    return port;
}
void Tunnel::Close(const std::string& host, uint32_t game) {
    std::lock_guard<std::mutex> l(m_);
    for (size_t i = 0; i < locals_.size(); ++i)
        if (locals_[i]->peer->id == host && locals_[i]->game == game) {
            closesocket(locals_[i]->s);
            locals_.erase(locals_.begin() + (long)i);
            return;
        }
}

namespace {
// 7 bytes stay free in front of what comes in, so that nothing is copied.
int Take(SOCKET s, Bytes& b, sockaddr_in* from) {
    int size = sizeof *from;
    b.resize(kMaxPacket);
    for (int i = 0; i < 8; ++i) {
        const int n = recvfrom(s, (char*)b.data() + 7, (int)b.size() - 7 - 64, 0, (sockaddr*)from, &size);
        if (n >= 0) return n;
        if (WSAGetLastError() == WSAEWOULDBLOCK) break;
    }
    return -1;
}
}  // namespace

void Tunnel::FromLocal(Local& l, double now) {
    static thread_local Bytes b;
    for (int i = 0; i < 64; ++i) {
        sockaddr_in from{};
        const int n = Take(l.s, b, &from);
        if (n < 0) return;
        if (!LoopbackIp(from)) continue;
        Local::Program* who = nullptr;
        for (auto& x : l.programs)
            if (x.at.sin_port == from.sin_port && x.at.sin_addr.s_addr == from.sin_addr.s_addr) who = &x;
        if (!who) {
            if (l.programs.size() >= 16) l.programs.erase(std::min_element(l.programs.begin(), l.programs.end(), [](const auto& x, const auto& y) { return x.used < y.used; }));
            unsigned short id = 0;
            Random(&id, 2);
            l.programs.push_back({id, from, now});
            who = &l.programs.back();
        }
        who->used = now;
        b[0] = kToHost, Put32(&b[1], l.game), Put16(&b[5], who->id);
        SendOn(*l.peer, b.data(), (size_t)n + 7, now);
    }
}

void Tunnel::FromFlow(Flow& f, double now) {
    static thread_local Bytes b;
    const auto h = hosted_.find(f.game);
    for (int i = 0; i < 64; ++i) {
        sockaddr_in from{};
        const int n = Take(f.s, b, &from);
        if (n < 0) return;
        if (h == hosted_.end() || !LoopbackIp(from) || ntohs(from.sin_port) != h->second) continue;  // only the game itself
        f.used = now;
        b[0] = kToGuest, Put32(&b[1], f.game), Put16(&b[5], f.id);
        SendOn(*f.peer, b.data(), (size_t)n + 7, now);
    }
}

}  // namespace tunnel
