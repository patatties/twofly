#include "partycore.h"

#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <deque>
#include <memory>
#include <thread>

#include "json.h"
#include "net.h"
#include "util.h"

namespace party {

using json::J;
using tunnel::Kind;

namespace {

constexpr char kLetters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // no I, O, 0 and 1: a code is read out over the phone
constexpr size_t kMaxMembers = 64, kMaxChat = 600, kMaxGames = 64;

long long UnixMs() {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (long long)((((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 10000) - 11644473600000LL;
}

std::string Quote(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += c;
        else if ((unsigned char)c < 32) o += ' ';
        else o += c;
    }
    return o + "\"";
}
std::string Field(const char* k, const std::string& v) { return std::string(",\"") + k + "\":" + Quote(v); }
std::string Field(const char* k, long long v) { return std::string(",\"") + k + "\":" + std::to_string(v); }
std::string Yes(const char* k, bool v) { return std::string(",\"") + k + "\":" + (v ? "true" : "false"); }

bool True(const J& j, const char* k) {
    const J* v = j.Get(k);
    return v && v->t == J::Bool && v->n != 0;
}
long long Whole(const J& j, const char* k, long long min, long long max, long long other) {
    const J* v = j.Get(k);
    return v && v->t == J::Num && v->n >= (double)min && v->n <= (double)max ? (long long)v->n : other;
}
bool HexText(const std::string& s, size_t n) { return s.size() == n && s.find_first_not_of("0123456789abcdef") == std::string::npos; }
std::string RandomHex(size_t n) {
    std::vector<unsigned char> b(n);
    tunnel::Random(b.data(), n);
    return tunnel::Hex(b.data(), n);
}
std::string NewCode() {
    unsigned char b[6];
    tunnel::Random(b, 6);
    std::string s;
    for (unsigned char c : b) s += kLetters[c % 32];
    return s;
}
std::string Shown(const std::string& code) { return code.size() == 6 ? code.substr(0, 3) + "-" + code.substr(3) : code; }
std::vector<std::string> Texts(const J* a) {
    std::vector<std::string> out;
    if (a && a->t == J::Arr)
        for (const auto& x : a->a)
            if (x.t == J::Str && out.size() < 16) out.push_back(x.s);
    return out;
}
std::string List(const std::vector<std::string>& v) {
    std::string s = "[";
    for (const auto& x : v) s += (s.size() > 1 ? "," : "") + Quote(x);
    return s + "]";
}

// ---------------------------------------------------------------- a WebSocket

// A thread of its own receives, and nobody waits for that one: on Wine (TwoFly on a Mac) closing the handle does not wake it, so after a
// connection that went silent it can be there until the program ends. It keeps the Socket alive that long.
class Socket : public std::enable_shared_from_this<Socket> {
public:
    ~Socket() { Abort(); }
    // The status of the answer; 101 = open, 0 = no answer at all.
    DWORD Connect(const std::string& base, const std::string& path, const std::string& headers) {
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof uc;
        wchar_t host[256];
        uc.lpszHostName = host, uc.dwHostNameLength = 256;
        if (!WinHttpCrackUrl(util::W(base).c_str(), 0, 0, &uc)) return 0;
        const std::wstring where(host, uc.dwHostNameLength);
        const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
        if (!secure && where != L"127.0.0.1") return 0;
        HINTERNET s = WinHttpOpen(L"TwoFly", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) s = WinHttpOpen(L"TwoFly", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!Keep(session_, s)) return 0;
        WinHttpSetTimeouts(s, 4000, 4000, 5000, 8000);
        HINTERNET c = (HINTERNET)net::Connect(s, where, uc.nPort);
        if (!Keep(connect_, c)) return 0;
        HINTERNET r = WinHttpOpenRequest(c, L"GET", util::W(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
        if (!Keep(request_, r)) return 0;
        net::StayLocal(r);
        DWORD off = WINHTTP_DISABLE_REDIRECTS;  // the code goes to nobody else
        if (!WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off) || !WinHttpSetOption(r, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) return 0;
        const std::wstring h = util::W(headers);
        DWORD status = 0, n = sizeof status;
        if (!WinHttpSendRequest(r, h.c_str(), (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr) ||
            !WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &n, WINHTTP_NO_HEADER_INDEX))
            return 0;
        if (status != 101) return status;
        HINTERNET w = WinHttpWebSocketCompleteUpgrade(r, 0);
        if (!Keep(ws_, w)) return 0;
        DWORD never = 0;  // whether it still lives is up to Session
        WinHttpSetOption(w, WINHTTP_OPTION_RECEIVE_TIMEOUT, &never, sizeof never);
        return 101;
    }
    bool Send(const void* d, size_t n, bool text) {
        const HINTERNET w = ws_;
        return w && !dead_ && WinHttpWebSocketSend(w, text ? WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE : WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, (void*)d, (DWORD)n) == NO_ERROR;
    }
    // One whole message. False: closed, closeCode says why (0 = lost).
    bool Receive(std::string* out, bool* text, int* closeCode) {
        if (!receiving_) {
            receiving_ = true;
            std::thread([self = shared_from_this(), priority = GetThreadPriority(GetCurrentThread())] {
                SetThreadPriority(GetCurrentThread(), priority);
                self->Pump();
            }).detach();
        }
        std::unique_lock<std::mutex> l(in_);
        came_.wait(l, [&] { return dead_ || lost_ || !got_.empty(); });
        *closeCode = 0;
        if (dead_ || got_.empty()) return *closeCode = dead_ ? 0 : closed_, false;
        *out = std::move(got_.front().first), *text = got_.front().second;
        got_.pop_front(), waiting_ -= out->size();
        came_.notify_all();
        return true;
    }
    void Abort() {  // from any thread: whatever waits comes back
        std::lock_guard<std::mutex> l(m_);
        dead_ = true;
        for (auto* h : {&ws_, &request_, &connect_, &session_}) {
            const HINTERNET x = h->exchange(nullptr);
            if (x) WinHttpCloseHandle(x);
        }
        std::lock_guard<std::mutex> i(in_);
        came_.notify_all();
    }

private:
    static constexpr size_t kMost = 4u << 20;  // of one message, and of what waits
    void Pump() {
        std::string m;
        int code = 0;
        for (;;) {
            DWORD n = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE t;
            const HINTERNET w = ws_;
            if (!w || dead_ || WinHttpWebSocketReceive(w, buf_.data(), (DWORD)buf_.size(), &n, &t) != NO_ERROR) break;
            if (t == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
                USHORT c = 0;
                DWORD r = 0;
                char why[124];
                if (WinHttpWebSocketQueryCloseStatus(w, &c, why, sizeof why, &r) == NO_ERROR) code = c;
                break;
            }
            m.append(buf_.data(), n);
            if (m.size() > kMost) break;
            if (t != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE && t != WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) continue;
            std::unique_lock<std::mutex> l(in_);
            came_.wait(l, [&] { return dead_ || waiting_ < kMost; });
            if (dead_) break;
            waiting_ += m.size();
            got_.emplace_back(std::move(m), t == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE);
            m.clear();
            came_.notify_all();
        }
        std::lock_guard<std::mutex> l(in_);
        lost_ = true, closed_ = code;
        came_.notify_all();
    }
    bool Keep(std::atomic<HINTERNET>& to, HINTERNET h) {
        std::lock_guard<std::mutex> l(m_);
        if (h && dead_) WinHttpCloseHandle(h), h = nullptr;
        to = h;
        return h != nullptr;
    }
    std::mutex m_;
    std::atomic<bool> dead_{false};
    std::atomic<HINTERNET> session_{nullptr}, connect_{nullptr}, request_{nullptr}, ws_{nullptr};
    std::vector<char> buf_ = std::vector<char>(65536);
    bool receiving_ = false;  // only the thread that asks
    std::mutex in_;
    std::condition_variable came_;
    std::deque<std::pair<std::string, bool>> got_;  // text?
    size_t waiting_ = 0;
    bool lost_ = false;
    int closed_ = 0;
};

}  // namespace

std::string Clean(const std::string& text, size_t max) {
    std::string out;
    size_t count = 0;
    bool space = false;
    for (size_t i = 0; i < text.size() && count < max;) {
        const unsigned char c = (unsigned char)text[i];
        const int n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        uint32_t v = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        bool good = n && i + (size_t)n <= text.size();
        for (int k = 1; good && k < n; ++k) good = ((unsigned char)text[i + (size_t)k] & 0xC0) == 0x80, v = v << 6 | ((unsigned char)text[i + (size_t)k] & 0x3F);
        if (!good || (n == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (n == 4 && (v < 0x10000 || v > 0x10FFFF))) {
            ++i;
            continue;
        }
        // Control characters, and those that turn or hide the text around them.
        if (v <= 32 || (v >= 0x7F && v < 0xA0) || (v >= 0x200B && v <= 0x200F) || (v >= 0x2028 && v <= 0x202E) || (v >= 0x2060 && v <= 0x2069) || v == 0xFEFF) space = true;
        else {
            if (space && !out.empty()) {
                if (++count >= max) break;
                out += ' ';
            }
            space = false;
            out.append(text, i, (size_t)n), ++count;
        }
        i += (size_t)n;
    }
    return out;
}

std::string CleanCode(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == ' ' || c == '-') continue;
        if (!c || !strchr(kLetters, c) || out.size() == 6) return {};
        out += c;
    }
    return out.size() == 6 ? out : std::string();
}

// ---------------------------------------------------------------- one party, from START or JOIN to LEAVE

class Session : public tunnel::Relay {
public:
    Session(Core& core, const CoreOptions& o, const std::string& code, bool start, const std::string& name, const std::string& playing, const std::string& wasId, const std::string& wasToken)
        : core_(core), options_(o), code_(code), start_(start), resumed_(!wasId.empty()), name_(name), playing_(playing), wasId_(wasId), wasToken_(wasToken) {
        token_ = RandomHex(16);
        if (code_.empty()) code_ = NewCode();
        MakeTunnel();
    }
    ~Session() override { End(0); }

    void Begin() {
        tunnel_->Start();
        service_ = std::thread([this] { Serve(); });
        sender_ = std::thread([this] { Sender(); });
    }
    // Waits at most so long for the others to hear that this player leaves.
    void End(int ms) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (ended_) return;
            ended_ = true;
        }
        if (ms > 0) {
            {  // both ways to everybody: the connection with the service may have been lost a moment ago
                std::lock_guard<std::mutex> l(m_);
                for (auto& kv : members_) tunnel_->Post(kv.first, "{\"t\":\"bye\"}");
            }
            Text("{\"t\":\"bye\"}");
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 80)));  // two rounds of the tunnel
            for (const double until = tunnel::Now() + ms; online_ && tunnel::Now() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        over_ = true;
        {
            std::lock_guard<std::mutex> l(q_);
            wake_.notify_all();
        }
        {
            std::lock_guard<std::mutex> l(sm_);
            if (socket_) socket_->Abort();
        }
        if (service_.joinable()) service_.join();
        if (sender_.joinable()) sender_.join();
        if (tunnel_) tunnel_->Stop();
    }

    // ---- tunnel::Relay
    bool Ready(const std::string& member) override {
        std::lock_guard<std::mutex> l(r_);
        return online_ && relayOn_ && slots_.count(member);
    }
    void Send(const std::string& member, const void* data, size_t n) override {
        int slot = 0;
        {
            std::lock_guard<std::mutex> l(r_);
            const auto it = slots_.find(member);
            if (it == slots_.end() || !online_) return;
            slot = it->second;
        }
        std::lock_guard<std::mutex> l(q_);
        if (packets_.size() >= 128) packets_.pop_front();  // the connection cannot keep up: old packets are worth nothing
        packets_.push_back({(unsigned char)slot, tunnel::Now(), tunnel::Bytes((const unsigned char*)data, (const unsigned char*)data + n)});
        wake_.notify_all();
    }

    // ---- for the window
    Snapshot Now() {
        std::lock_guard<std::mutex> l(m_);
        Snapshot s;
        s.state = state_, s.error = error_;
        if (state_ == State::Off) return s;
        if (state_ != State::Connecting || !start_) s.code = Shown(code_);
        Member me;
        me.id = me_.id, me.name = name_, me.me = true, me.playing = playing_, me.route = Route::Me, me.connection = "This PC";
        s.members.push_back(me);
        int here = 1;
        for (const auto& kv : members_) {
            const One& x = kv.second;
            Member o;
            o.id = kv.first, o.name = x.name, o.playing = x.playing, o.here = x.here, o.route = x.route, o.ping = x.ping;
            o.connection = x.route == Route::Network ? "On your network" : x.route == Route::Direct ? "Direct" : x.route == Route::Relay ? "Through the party service"
                           : x.here ? "Connecting..." : "Connection lost";
            here += x.here;
            s.members.push_back(o);
        }
        std::sort(s.members.begin() + 1, s.members.end(), [](const Member& a, const Member& b) { return a.name != b.name ? a.name < b.name : a.id < b.id; });
        for (const auto& kv : games_) s.games.push_back(View(kv.first, kv.second));
        std::sort(s.games.begin(), s.games.end(), [this](const Game& a, const Game& b) { return games_.at(a.id).since != games_.at(b.id).since ? games_.at(a.id).since < games_.at(b.id).since : a.id < b.id; });
        for (const auto& x : chat_) {
            Message m;
            m.id = x.id, m.from = x.from, m.name = x.name, m.text = x.text, m.time = x.time / 1000, m.mine = x.from == me.id;
            m.sent = x.sent;
            s.messages.push_back(m);
        }
        s.pinned = {pin_.text, pin_.name, pin_.time / 1000};
        const std::string players = std::to_string(here) + (here == 1 ? " player" : " players");
        s.status = state_ == State::Connecting     ? (start_ ? "Starting the party..." : "Joining...")
                   : state_ == State::Online       ? players
                   : state_ == State::Reconnecting ? "The connection is lost. TwoFly keeps trying."
                                                   : players + ". No internet: the party goes on with whoever can be reached.";
        return s;
    }

    void SetName(const std::string& name) {
        std::lock_guard<std::mutex> l(m_);
        name_ = name;
        TellMe();
    }
    void Playing(const std::string& game) {
        std::lock_guard<std::mutex> l(m_);
        if (playing_ == game) return;
        playing_ = game;
        TellMe();
    }

    bool Open(const std::string& id, std::string* address, std::string* why) {
        std::lock_guard<std::mutex> l(m_);
        const auto it = games_.find(id);
        if (it == games_.end() || state_ == State::Off) return *why = "This game is not open any more.", false;
        HostedGame& g = it->second;
        if (g.host == me_.id) return *address = "127.0.0.1:" + std::to_string(g.port), true;
        const auto h = members_.find(g.host);
        if (h == members_.end() || (h->second.route == Route::None && !h->second.here)) return *why = "The connection with " + (h == members_.end() ? std::string("the host") : h->second.name) + " is lost.", false;
        const unsigned short port = tunnel_->Open(g.host, Number(id));
        if (!port) return *why = "Windows gives TwoFly no local address for this game.", false;
        *address = g.address = "127.0.0.1:" + std::to_string(port);
        Changed(kGames);
        return true;
    }
    void Close(const std::string& id) {
        std::lock_guard<std::mutex> l(m_);
        const auto it = games_.find(id);
        if (it == games_.end() || it->second.address.empty()) return;
        tunnel_->Close(it->second.host, Number(id));
        it->second.address.clear();
        Changed(kGames);
    }

    std::string Announce(const Hosted& h) {
        std::lock_guard<std::mutex> l(m_);
        if (state_ == State::Off || ended_ || h.port < 1024 || h.game.empty()) return "";
        std::string id;
        for (const auto& kv : games_)
            if (kv.second.host == me_.id && kv.second.game == h.game) id = kv.first;
        HostedGame g;
        if (id.empty()) id = RandomHex(4), g.since = Time();
        else g.since = games_[id].since;
        g.host = me_.id, g.game = Clean(h.game, 40), g.version = Clean(h.version, 24), g.name = Clean(h.name, 60), g.map = Clean(h.map, 40), g.mode = Clean(h.mode, 40);
        g.players = h.players, g.max = h.max, g.password = h.password, g.port = h.port;
        const bool same = games_.count(id) && About(id, games_[id]) == About(id, g) && games_[id].port == g.port;
        games_[id] = g;
        if (same) return id;
        tunnel_->Host(Number(id), g.port);
        Tell(About(id, g));
        Changed(kGames);
        return id;
    }
    void Withdraw(const std::string& id) {
        std::lock_guard<std::mutex> l(m_);
        const auto it = games_.find(id);
        if (it == games_.end() || it->second.host != me_.id) return;
        tunnel_->Unhost(Number(id));
        games_.erase(it);
        Tell("{\"t\":\"gone\"" + Field("id", id) + "}");
        Changed(kGames);
    }

    bool Say(const std::string& text) {
        std::lock_guard<std::mutex> l(m_);
        const std::string t = Clean(text, kMaxText);
        if (t.empty() || state_ == State::Off || ended_) return false;
        Said s;
        char n[17];
        std::snprintf(n, sizeof n, "%x", ++said_);
        s.id = me_.id + "-" + n, s.from = me_.id, s.name = name_, s.text = t, s.time = Time();
        s.sent = Reached();
        chat_.push_back(s);
        Tell(Line(s));
        Changed(kChat);
        return true;
    }
    void Pin(const std::string& text) {
        std::lock_guard<std::mutex> l(m_);
        if (state_ == State::Off || ended_) return;
        pin_ = {Clean(text, kMaxText), name_, std::max(Time(), pin_.time + 1)};
        pinMine_ = !online_;
        Tell(PinLine());
        Changed(kPinned);
    }

    // ---- CD keys. The keys themselves are only in answers_ (the one for this player) and in Core (the stock of this player).
    void SendStock(const std::string& game) {
        if (online_) Text(core_.Stock(game));
    }
    bool Back(const std::string& game, const std::string& guest) {
        if (online_) Text("{\"t\":\"back\"" + Field("game", game) + Field("guest", guest) + "}");
        return online_;
    }
    // The only place that makes this question. A test never uses up a key of the service: only what somebody in the party offers.
    static std::string AskLine(const std::string& game) {
        wchar_t v[4];
        const bool test = GetEnvironmentVariableW(L"TWOFLY_TESTMODE", v, 4) == 1 && v[0] == L'1';
        return "{\"t\":\"ask\"" + Field("game", game) + (test ? Yes("test", true) : "") + "}";
    }
    KeyAnswer Ask(const std::string& game, std::string* key) {
        std::lock_guard<std::mutex> l(m_);
        const double now = tunnel::Now();
        if (state_ == State::Off || ended_ || (!online_ && state_ != State::Connecting)) return KeyAnswer::NotOffered;
        Answer& a = answers_[game];
        if (a.what == KeyAnswer::Given) return *key = a.key, a.what;
        const KeyAnswer said = a.what;
        if (now - a.asked > (said == KeyAnswer::Waiting ? 5000 : 1000)) {  // a "no" of a moment ago is an answer; after that it is asked again
            a.asked = now, a.what = KeyAnswer::Waiting;
            if (online_) Text(AskLine(game));
            return KeyAnswer::Waiting;
        }
        return said;
    }

    // ---- from the local network
    std::string Code() {
        std::lock_guard<std::mutex> l(m_);
        return state_ == State::Off || ended_ ? std::string() : code_;
    }
    std::string Call() {  // what TwoFly calls on the network, "" = nothing (yet)
        std::lock_guard<std::mutex> l(m_);
        if (state_ == State::Off || ended_ || !tunnel_ || !tunnel_->Port()) return "";
        int here = 1;
        for (const auto& kv : members_) here += kv.second.here;
        return "{\"c\":" + Quote(code_) + Field("id", me_.id) + Field("key", me_.key) + Field("name", name_) + Field("playing", playing_) +
               Yes("in", state_ != State::Connecting) + Field("n", (long long)here) + Field("p", (long long)tunnel_->Port()) + "}";
    }
    void FromLan(const J& j, const std::string& ip) {
        const std::string id = j.GetStr("id"), key = j.GetStr("key");
        const long long port = Whole(j, "p", 1024, 65535, 0);
        std::lock_guard<std::mutex> l(m_);
        if (state_ == State::Off || ended_ || !port || !HexText(id, 20) || id == me_.id || left_.count(id) || CleanCode(j.GetStr("c")) != code_) return;
        if (!members_.count(id) && members_.size() >= kMaxMembers) return;
        if (!tunnel_->SetPeer(id, key, {ip + ":" + std::to_string(port)})) return;
        if (True(j, "in")) found_ = true;
        if (!members_.count(id)) {
            One& x = members_[id];
            x.key = key, x.name = Clean(j.GetStr("name"), kMaxName), x.playing = Clean(j.GetStr("playing"), 40);
            x.lan = tunnel::Now(), x.here = true;
            Changed(kMembers);
        }
        members_[id].lan = tunnel::Now();
    }

    // Four times a second: what can only be seen by looking.
    void Tick() {
        std::lock_guard<std::mutex> l(m_);
        if (state_ == State::Off || ended_ || !tunnel_) return;
        const double now = tunnel::Now();
        if (online_)
            for (auto& a : answers_)  // the owner may be back
                if (a.second.what == KeyAnswer::Waiting && now - a.second.asked > 5000) a.second.asked = now, Text(AskLine(a.first));
        bool changed = false, games = false, reached = false;
        for (auto it = members_.begin(); it != members_.end();) {
            One& x = it->second;
            const tunnel::PeerState s = tunnel_->State(it->first);
            const bool alive = s.heard >= 0 && s.heard < 14000;
            const Route r = s.kind == Kind::Network ? Route::Network : s.kind == Kind::Direct ? Route::Direct : s.kind == Kind::Relay && alive ? Route::Relay : Route::None;
            const bool here = (online_ && x.service && x.there) || alive || (x.lan > 0 && now - x.lan < 12000);
            const int ping = r == Route::None || s.rtt < 0 ? -1 : (int)std::lround(std::max(1.0, s.rtt));
            if (r != x.route) games = true;
            if (r != x.route || here != x.here || (ping < 0) != (x.ping < 0) || std::abs(ping - x.ping) > std::max(3, x.ping / 5)) changed = true, x.ping = ping;
            x.route = r, x.here = here;
            if (here) x.last = now;
            reached |= alive;
            const bool direct = !(online_ && x.service && x.there);  // the service does not bring him what we say
            if (direct && alive && !x.synced) x.synced = true, Everything(it->first);
            if (!direct || !alive) x.synced = false;
            if (!here && !x.service && now - x.last > 600000) {
                tunnel_->RemovePeer(it->first);
                Without(it->first);
                it = members_.erase(it);
                changed = true;
            } else ++it;
        }
        reached_ = reached;
        if (reached)
            for (auto& s : chat_)
                if (!s.sent) s.sent = true, Changed(kChat);
        if (state_ != State::Connecting) {
            const State was = state_;
            state_ = online_ ? State::Online : reached || !everOnline_ ? State::Local : State::Reconnecting;
            if (state_ != was) Changed(kState);
        }
        if (changed) Changed(kMembers);
        if (games) Changed(kGames);
        if (options_.keep && state_ != State::Connecting && now - kept_ > 600000) kept_ = now, options_.keep(code_, me_.id, token_);
    }

    void Cut(bool on) {
        cut_ = on;
        if (on) {
            std::lock_guard<std::mutex> l(sm_);
            if (socket_) socket_->Abort();
        }
        Hurry();
    }
    tunnel::PeerState Peer(const std::string& id) { return tunnel_->State(id); }

private:
    struct One {  // another member
        std::string key, name, playing;
        bool service = false, there = false;  // the service knows him; and he is connected with it
        int slot = 0;
        double lan = 0, last = 0;             // heard on the network; here for the last time
        bool here = false, synced = false;
        Route route = Route::None;
        int ping = -1;
    };
    struct HostedGame {
        std::string host, game, version, name, map, mode, address;
        int players = -1, max = 0;
        bool password = false;
        unsigned short port = 0;  // mine
        long long since = 0;
    };
    struct Said {
        std::string id, from, name, text;
        long long time = 0;
        bool sent = true, atService = false;
    };
    struct Answer {
        KeyAnswer what = KeyAnswer::Waiting;
        std::string key;
        double asked = -1e9;
    };
    struct PinText { std::string text, name; long long time = 0; };
    struct Packet { unsigned char slot; double at; tunnel::Bytes data; };

    static uint32_t Number(const std::string& id) { return (uint32_t)strtoul(id.c_str(), nullptr, 16); }
    void Changed(unsigned what) {
        if (options_.changed) options_.changed(what);
    }
    long long Time() const { return UnixMs() + offset_; }  // the clock of the service, when it has told
    bool Reached() const { return reached_; }

    // Lock m_ for all of these.
    Game View(const std::string& id, const HostedGame& x) {
        Game g;
        g.id = id, g.host = x.host, g.game = x.game, g.version = x.version, g.name = x.name, g.map = x.map, g.mode = x.mode;
        g.players = x.players, g.max = x.max, g.password = x.password, g.address = x.address, g.mine = x.host == me_.id;
        const auto h = members_.find(x.host);
        g.hostName = g.mine ? name_ : h == members_.end() ? "" : h->second.name;
        g.reachable = g.mine || (h != members_.end() && h->second.route != Route::None);
        return g;
    }
    std::string About(const std::string& id, const HostedGame& g) {
        return "{\"t\":\"game\"" + Field("id", id) + Field("game", g.game) + Field("version", g.version) + Field("name", g.name) + Field("map", g.map) + Field("mode", g.mode) +
               Field("players", (long long)g.players) + Field("max", (long long)g.max) + Yes("password", g.password) + "}";
    }
    std::string Line(const Said& s) { return "{\"t\":\"say\"" + Field("id", s.id) + Field("text", s.text) + Field("time", s.time) + "}"; }
    std::string PinLine() { return "{\"t\":\"pin\"" + Field("text", pin_.text) + Field("time", pin_.time) + "}"; }
    std::string MeLine() { return "{\"t\":\"me\"" + Field("name", name_) + Field("playing", playing_) + "}"; }
    void TellMe() {
        Tell(MeLine());
        Changed(kMembers | kGames);
    }
    void Tell(const std::string& line) {
        if (online_) Text(line);
        Mesh(line, false);
    }
    void Mesh(const std::string& line, bool lock) {  // to whoever the service does not reach
        std::unique_lock<std::mutex> l(m_, std::defer_lock);
        if (lock) l.lock();
        for (auto& kv : members_)
            if (!(online_ && kv.second.service && kv.second.there)) tunnel_->Post(kv.first, line);
    }
    void Everything(const std::string& to) {  // what this player has to say for himself, to somebody who may have missed it
        tunnel_->Post(to, MeLine());
        for (const auto& kv : games_)
            if (kv.second.host == me_.id) tunnel_->Post(to, About(kv.first, kv.second));
        size_t n = 0;
        for (const auto& s : chat_)
            if (s.from == me_.id && ++n <= 200) tunnel_->Post(to, Line(s));
        if (pin_.time) tunnel_->Post(to, PinLine());
    }
    void Without(const std::string& member) {  // his games go with him
        for (auto it = games_.begin(); it != games_.end();)
            if (it->second.host == member) {
                if (!it->second.address.empty()) tunnel_->Close(member, Number(it->first));
                it = games_.erase(it);
            } else ++it;
        Changed(kGames);
    }

    void MakeTunnel() {
        tunnel::Options o = options_.net;
        o.local = options_.local;
        tunnel_ = std::make_unique<tunnel::Tunnel>(me_, PartySecret(), this, o);
        // These come from the thread that carries the packets of the games: they only leave a note.
        tunnel_->onAddresses = [this] {
            if (online_) Text("{\"t\":\"net\",\"net\":" + List(tunnel_->Addresses()) + "}"), Text("p"), pinged_ = tunnel::Now();
            Hurry();
        };
        tunnel_->onMessage = [this](const std::string& from, const std::string& text) {
            std::lock_guard<std::mutex> l(q_);
            if (inbox_.size() < 2000) inbox_.push_back({from, text});
            wake_.notify_all();
        };
    }

    // ---- what comes in, from the service or from a member himself. from is who it is about, and that has been checked.
    void SetGame(const std::string& id, const std::string& host, const J& j) {
        if (!HexText(id, 8) || host == me_.id || (games_.count(id) && games_[id].host != host) || (!games_.count(id) && games_.size() >= kMaxGames)) return;
        const bool isNew = !games_.count(id);
        HostedGame& g = games_[id];
        g.host = host, g.game = Clean(j.GetStr("game"), 40), g.version = Clean(j.GetStr("version"), 24), g.name = Clean(j.GetStr("name"), 60);
        g.map = Clean(j.GetStr("map"), 40), g.mode = Clean(j.GetStr("mode"), 40);
        g.players = (int)Whole(j, "players", 0, 1000, -1), g.max = (int)Whole(j, "max", 0, 1000, 0), g.password = True(j, "password");
        if (isNew) g.since = Whole(j, "since", 1, 1LL << 52, Time());
        Changed(kGames);
    }
    void Heard(const std::string& from, const std::string& name, const J& j, bool service) {
        const std::string id = j.GetStr("id"), text = Clean(j.GetStr("text"), kMaxText);
        if (text.empty() || id.size() > 40 || id.compare(0, from.size() + 1, from + "-") != 0) return;
        const long long time = Whole(j, "time", 1, 1LL << 52, Time());
        for (auto& s : chat_)
            if (s.id == id) {
                if (service) {
                    const bool other = !s.sent || s.time != time;
                    s.sent = s.atService = true, s.time = time;
                    if (other) Sort(), Changed(kChat);
                }
                return;
            }
        Said s;
        s.id = id, s.from = from, s.name = Clean(name, kMaxName), s.text = text, s.time = service ? time : std::min(time, Time()), s.atService = service;
        chat_.push_back(s);
        Sort();
        while (chat_.size() > kMaxChat) chat_.pop_front();
        Changed(kChat);
    }
    void Sort() {
        std::stable_sort(chat_.begin(), chat_.end(), [](const Said& a, const Said& b) { return a.time < b.time; });
    }
    void SetPin(const std::string& name, const J& j) {
        const long long time = Whole(j, "time", 1, 1LL << 52, 0);
        if (time <= pin_.time && !(time == pin_.time && !pinMine_)) return;
        pin_ = {Clean(j.GetStr("text"), kMaxText), Clean(name, kMaxName), time};
        pinMine_ = false;
        Changed(kPinned);
    }

    void FromMember(const std::string& from, const std::string& text) {
        J j;
        if (!json::ParseJson(text, &j)) return;
        std::lock_guard<std::mutex> l(m_);
        const auto it = members_.find(from);
        if (it == members_.end() || state_ == State::Off || ended_) return;
        const std::string t = j.GetStr("t");
        if (t == "me") {
            const std::string n = Clean(j.GetStr("name"), kMaxName);
            if (!n.empty()) it->second.name = n;
            it->second.playing = Clean(j.GetStr("playing"), 40);
            Changed(kMembers | kGames);
        } else if (t == "game") SetGame(j.GetStr("id"), from, j);
        else if (t == "gone") Gone(j.GetStr("id"), from);
        else if (t == "say") Heard(from, it->second.name, j, false);
        else if (t == "pin") SetPin(it->second.name, j);
        else if (t == "bye") LeftBy(from);
    }
    void Gone(const std::string& id, const std::string& host) {
        const auto it = games_.find(id);
        if (it == games_.end() || (!host.empty() && it->second.host != host) || it->second.host == me_.id) return;
        if (!it->second.address.empty()) tunnel_->Close(it->second.host, Number(id));
        games_.erase(it);
        Changed(kGames);
    }
    void LeftBy(const std::string& id) {
        if (!members_.count(id)) return;
        left_.insert(id);  // a call of his that is still under way does not bring him back
        members_.erase(id);
        Without(id);
        tunnel_->RemovePeer(id);
        Slots();
        Changed(kMembers);
    }
    void SetMember(const J& j) {
        const std::string id = j.GetStr("id"), key = j.GetStr("key");
        if (!HexText(id, 20) || id == me_.id || (!members_.count(id) && members_.size() >= kMaxMembers)) return;
        if (!tunnel_->SetPeer(id, key, Texts(j.Get("net")))) return;
        One& x = members_[id];
        x.key = key, x.name = Clean(j.GetStr("name"), kMaxName), x.playing = Clean(j.GetStr("playing"), 40);
        x.slot = (int)Whole(j, "slot", 1, 255, 0), x.service = true, x.there = True(j, "here");
        if (x.there) x.here = true, x.last = tunnel::Now();
        left_.erase(id);
    }
    void Slots() {  // who can be reached through the service
        std::lock_guard<std::mutex> l(r_);
        slots_.clear(), names_.clear();
        for (const auto& kv : members_)
            if (kv.second.service && kv.second.there && kv.second.slot) slots_[kv.first] = kv.second.slot, names_[kv.second.slot] = kv.first;
    }

    void FromService(const std::string& text) {
        if (text == "q") return;
        J j;
        if (!json::ParseJson(text, &j)) return;
        const std::string t = j.GetStr("t"), id = j.GetStr("id");
        std::lock_guard<std::mutex> l(m_);
        if (t == "welcome") return Welcome(j);
        if (!online_) return;
        if (t == "member") SetMember(j), Slots(), Changed(kMembers);
        else if (t == "lost" || t == "left") {
            if (t == "left") return LeftBy(id);
            const auto it = members_.find(id);
            if (it != members_.end()) it->second.there = false;
            Slots(), Changed(kMembers);
        } else if (t == "net") {
            const auto it = members_.find(id);
            if (it != members_.end()) tunnel_->SetPeer(id, it->second.key, Texts(j.Get("net")));
        } else if (t == "me") {
            const auto it = members_.find(id);
            if (it == members_.end()) return;
            it->second.name = Clean(j.GetStr("name"), kMaxName), it->second.playing = Clean(j.GetStr("playing"), 40);
            Changed(kMembers | kGames);
        } else if (t == "game") SetGame(id, j.GetStr("host"), j);
        else if (t == "gone") Gone(id, "");
        else if (t == "say") Heard(j.GetStr("from"), j.GetStr("name"), j, true);
        else if (t == "pin") SetPin(j.GetStr("name"), j);
        else if (t == "key" || t == "nokey") {
            const auto a = answers_.find(j.GetStr("game"));
            if (a == answers_.end()) return;
            const std::string key = j.GetStr("key"), why = j.GetStr("why");
            const bool good = t == "key" && key.size() >= 4 && key.size() <= 64 && std::all_of(key.begin(), key.end(), [](unsigned char c) { return isalnum(c) || c == '-'; });
            util::Hide(good ? key : "");
            a->second.key = good ? key : "";
            a->second.what = good ? KeyAnswer::Given : why == "none" || why == "back" ? KeyAnswer::NoneLeft : why == "owner" ? KeyAnswer::Waiting : KeyAnswer::NotOffered;
            if (a->second.what != KeyAnswer::Waiting) a->second.asked = tunnel::Now();
            Changed(kKeys);
        } else if (t == "holders") {
            std::vector<KeyNote> list;
            std::vector<std::string> noted;
            const std::string game = j.GetStr("game");
            if (const J* a = j.Get("list"))
                for (const auto& x : a->a)
                    if (HexText(x.GetStr("guest"), 20) && list.size() < 100) {
                        KeyNote n;
                        n.game = game, n.mark = std::to_string(Whole(x, "n", 1, 1000, 0)), n.guest = x.GetStr("guest"), n.name = Clean(x.GetStr("name"), kMaxName), n.time = Whole(x, "time", 1, 1LL << 52, 0);
                        list.push_back(n);
                    }
            core_.Holders(game, list, &noted);
            for (const auto& g : noted) Text("{\"t\":\"noted\"" + Field("game", game) + Field("guest", g) + "}");
            Changed(kKeys);
        } else if (t == "relay") {
            std::lock_guard<std::mutex> r(r_);
            relayOn_ = True(j, "on");
        }
    }

    void Welcome(const J& j) {
        offset_ = Whole(j, "now", 1, 1LL << 52, UnixMs()) - UnixMs();
        for (auto& kv : members_) kv.second.service = kv.second.there = false;
        if (const J* a = j.Get("members"))
            for (const auto& x : a->a) SetMember(x);
        {
            std::lock_guard<std::mutex> r(r_);
            relayOn_ = True(j, "relay");
        }
        std::set<std::string> there;
        if (const J* a = j.Get("games"))
            for (const auto& x : a->a) SetGame(x.GetStr("id"), x.GetStr("host"), x), there.insert(x.GetStr("id"));
        std::vector<std::string> old;
        for (const auto& kv : games_) {
            const auto h = members_.find(kv.second.host);
            if (kv.second.host == me_.id) Text(About(kv.first, kv.second));
            else if (!there.count(kv.first) && (h == members_.end() || h->second.service)) old.push_back(kv.first);
        }
        for (const auto& id : old) Gone(id, "");
        if (const J* a = j.Get("chat"))
            for (const auto& x : a->a) Heard(x.GetStr("from"), x.GetStr("name"), x, true);
        size_t late = 0;
        for (const auto& s : chat_)  // said without internet, or just before the connection broke
            if (s.from == me_.id && !s.atService && ++late <= 30) Text(Line(s));
        if (const J* p = j.Get("pin"))
            if (p->t == J::Obj) SetPin(p->GetStr("name"), *p);
        if (pinMine_ && pin_.time) Text(PinLine()), pinMine_ = false;
        online_ = everOnline_ = true;
        start_ = false;
        Slots();
        state_ = State::Online, error_.clear();
        wasId_.clear();
        if (options_.keep) options_.keep(code_, me_.id, token_), kept_ = tunnel::Now();
        for (const auto& game : core_.Offered()) Text(core_.Stock(game));
        for (auto& a : answers_) a.second.asked = -1e9;
        Changed(~0u);
    }

    // ---- the service
    void Fail(const std::string& why) {
        std::lock_guard<std::mutex> l(m_);
        state_ = State::Off, error_ = resumed_ ? "" : why;
        if (options_.keep) options_.keep("", "", "");
        Changed(~0u);
    }
    void Hurry() {
        std::lock_guard<std::mutex> l(q_);
        hurry_ = true;
        wake_.notify_all();
    }
    void Serve() {
        int failures = 0, turns = 0;  // turns: answers that say to ask in the other way, which is at once and not after a wait
        bool create = start_;
        const double began = tunnel::Now();
        while (!over_) {
            {
                std::lock_guard<std::mutex> l(q_);
                hurry_ = false;  // what happens from here on counts
            }
            const Service where = cut_ ? Service{} : options_.service();
            DWORD status = 0;
            int closed = 0;
            auto s = std::make_shared<Socket>();
            {
                std::lock_guard<std::mutex> l(sm_);
                socket_ = s;
            }
            if (!where.base.empty() && !over_ && !cut_)
                status = s->Connect(where.base, "/p/" + code_, "Authorization: Bearer " + where.code + "\r\nX-Party: " + (create ? "start" : "join") + "\r\n");
            if (status == 101) {
                {
                    std::lock_guard<std::mutex> l(m_);
                    heard_ = pinged_ = tunnel::Now();
                    std::string hello = "{\"t\":\"hello\",\"v\":1" + Field("id", me_.id) + Field("key", me_.key) + Field("token", token_) + Field("name", name_) + Field("playing", playing_) +
                                        (options_.pc.empty() ? "" : Field("pc", options_.pc)) + ",\"net\":" + List(tunnel_->Addresses());
                    if (!wasId_.empty()) hello += ",\"was\":{\"id\":" + Quote(wasId_) + Field("token", wasToken_) + "}";
                    std::lock_guard<std::mutex> q(q_);
                    texts_.clear(), packets_.clear();
                    texts_.push_back(hello + "}");
                    connected_ = true;
                    wake_.notify_all();
                }
                std::string m;
                bool text = false;
                while (!over_ && s->Receive(&m, &text, &closed)) {
                    heard_ = tunnel::Now();
                    if (text) FromService(m);
                    else FromPackets(m);
                }
                s->Abort();
                const bool was = online_;
                {
                    std::lock_guard<std::mutex> l(m_);
                    std::lock_guard<std::mutex> q(q_);
                    connected_ = false, online_ = false;
                    texts_.clear(), packets_.clear();
                }
                if (was) failures = turns = 0, Tick();
                if (was) create = false;
                if (closed == 4001) return Fail("You joined this party with another TwoFly.");  // cannot happen with one key; never fight over it
                if (closed == 4003) return Fail("This party is full.");
                if (closed == 4005) return Fail("This TwoFly is too old or too new for the party. Update it on SETTINGS.");
            }
            if (over_) return;
            const bool known = everOnline_;
            if (status == 410) {  // the service does not know this party
                if (known || create || Settled() || found_) {
                    create = true;
                    if (++turns < 4) continue;
                } else return Fail("There is no party with this code.");
            } else if (status == 409) {
                if (!known && create && !Settled()) {  // somebody else has this code: another one. Nobody has seen ours
                    NewParty();
                    continue;
                }
                create = false;
                if (++turns < 4) continue;
            } else if (!known && !Settled()) {
                if (status == 403) return Fail("This party is full.");
                if (status == 429) return Fail("Too many wrong codes. Try again in a quarter of an hour.");
                if (status == 404) return Fail("The party service does not accept your private link. Ask for a new one.");
                // No internet: a party on this network then.
                if (create) Settle();
                else if (found_) Settle();
                else if (tunnel::Now() - began > 6000) return Fail("There is no internet, and nobody on this network has a party with this code.");
            }
            ++failures, turns = 0;
            const int wait = !known && !Settled() ? 500 : std::min(10000, 500 << std::min(failures, 5));
            std::unique_lock<std::mutex> l(q_);
            wake_.wait_until(l, std::chrono::steady_clock::now() + std::chrono::milliseconds(wait), [this] { return over_ || hurry_; });
        }
    }
    bool Settled() {
        std::lock_guard<std::mutex> l(m_);
        return state_ != State::Connecting;
    }
    void Settle() {
        std::lock_guard<std::mutex> l(m_);
        state_ = State::Local;
        if (options_.keep) options_.keep(code_, me_.id, token_), kept_ = tunnel::Now();
        Changed(~0u);
    }
    void NewParty() {
        std::lock_guard<std::mutex> l(m_);
        code_ = NewCode();
        // Somebody on this network may have been found with the first code: he is of that other party.
        for (auto it = games_.begin(); it != games_.end();) it = it->second.host == me_.id ? std::next(it) : games_.erase(it);
        members_.clear(), left_.clear(), found_ = false;
        tunnel_->SetSecret(PartySecret());
        Slots();
        Changed(kMembers | kGames);
    }
    std::string PartySecret() {
        unsigned char secret[32];
        tunnel::Hmac(options_.link.data(), options_.link.size(), "twofly party 1 " + code_, secret);
        return std::string((char*)secret, 32);
    }

    void FromPackets(const std::string& m) {
        const auto* d = (const unsigned char*)m.data();
        if (m.empty() || d[0] != 1) return;
        for (size_t i = 1; i + 3 <= m.size();) {
            const size_t n = (size_t)d[i + 1] << 8 | d[i + 2];
            if (!n || i + 3 + n > m.size()) return;
            std::string who;
            {
                std::lock_guard<std::mutex> l(r_);
                const auto it = names_.find(d[i]);
                if (it != names_.end()) who = it->second;
            }
            if (!who.empty()) tunnel_->FromRelay(who, d + i + 3, n);
            i += 3 + n;
        }
    }

    void Text(const std::string& line) {
        std::lock_guard<std::mutex> l(q_);
        if (!connected_ || texts_.size() > 500) return;
        texts_.push_back(line);
        wake_.notify_all();
    }
    // The only one that sends to the service: that can take long when the line is full, and nothing else may wait for it.
    void Sender() {
        std::vector<unsigned char> out;
        double nextText = 0;
        while (!over_) {
            std::string text;
            out.clear();
            std::deque<std::pair<std::string, std::string>> inbox;
            {
                std::lock_guard<std::mutex> l(q_);
                inbox.swap(inbox_);
            }
            for (const auto& x : inbox) FromMember(x.first, x.second);
            {
                std::unique_lock<std::mutex> l(q_);
                if (!inbox_.empty()) continue;
                const double now = tunnel::Now();
                if (packets_.empty() && (texts_.empty() || now < nextText)) {
                    const int ms = texts_.empty() ? 1000 : (int)std::max(1.0, nextText - now);
                    wake_.wait_until(l, std::chrono::steady_clock::now() + std::chrono::milliseconds(ms), [&] { return over_ || !inbox_.empty() || !packets_.empty() || (!texts_.empty() && tunnel::Now() >= nextText); });
                }
                if (!connected_) {
                    packets_.clear();
                    if (!over_) wake_.wait_until(l, std::chrono::steady_clock::now() + std::chrono::milliseconds(200), [this] { return over_ || connected_ || !inbox_.empty(); });
                    continue;
                }
                const double t = tunnel::Now();
                while (!packets_.empty() && out.size() < 40000) {  // what waits at this moment goes together: one message for the service
                    const Packet p = std::move(packets_.front());
                    packets_.pop_front();
                    if (t - p.at > 300 || p.data.size() > 20000) continue;
                    if (out.empty()) out.push_back(1);
                    out.push_back(p.slot), out.push_back((unsigned char)(p.data.size() >> 8)), out.push_back((unsigned char)p.data.size());
                    out.insert(out.end(), p.data.begin(), p.data.end());
                }
                if (!texts_.empty() && t >= nextText) text = std::move(texts_.front()), texts_.pop_front(), burst_ = std::min(20.0, burst_ + (t - lastText_) / 200) - 1, lastText_ = t, nextText = burst_ > 0 ? 0 : t + 200;
            }
            std::shared_ptr<Socket> s;
            {
                std::lock_guard<std::mutex> l(sm_);
                s = socket_;
            }
            if (!s) continue;
            const double now = tunnel::Now();
            if (now - pinged_ > 15000) pinged_ = now, s->Send("p", 1, true);
            if (pinged_ - heard_ > 0 && now - pinged_ > 8000) {  // no answer to that
                s->Abort();
                continue;
            }
            if (!out.empty()) s->Send(out.data(), out.size(), false);
            if (!text.empty()) s->Send(text.data(), text.size(), true);
        }
    }

    Core& core_;
    const CoreOptions options_;
    std::string code_;
    std::atomic<bool> start_;
    const bool resumed_;

    std::mutex m_;  // the party. Then the lock of the tunnel, then r_ or q_
    // They belong together: a key may never see the same packet number twice.
    const tunnel::Identity me_;
    std::unique_ptr<tunnel::Tunnel> tunnel_;
    std::string name_, playing_, wasId_, wasToken_, token_;
    State state_ = State::Connecting;
    std::string error_;
    std::map<std::string, One> members_;
    std::set<std::string> left_;
    std::map<std::string, HostedGame> games_;
    std::deque<Said> chat_;
    std::map<std::string, Answer> answers_;
    PinText pin_;
    bool pinMine_ = false, reached_ = false, ended_ = false;
    unsigned said_ = 0;
    long long offset_ = 0;
    double kept_ = 0;

    std::mutex r_;  // the relay
    std::map<std::string, int> slots_;
    std::map<int, std::string> names_;
    bool relayOn_ = true;

    std::mutex q_;  // what goes to the service
    std::condition_variable wake_;
    std::deque<std::string> texts_;
    std::deque<Packet> packets_;
    std::deque<std::pair<std::string, std::string>> inbox_;  // from members, over the tunnel
    bool connected_ = false, hurry_ = false;
    double burst_ = 20, lastText_ = 0;

    std::mutex sm_;
    std::shared_ptr<Socket> socket_;
    std::atomic<bool> online_{false}, everOnline_{false}, over_{false}, found_{false}, cut_{false};
    std::atomic<double> heard_{0}, pinged_{0};
    std::thread service_, sender_;
};

// ---------------------------------------------------------------- the local network

class Lan {
public:
    Lan(const CoreOptions& o, std::function<std::shared_ptr<Session>()> session) : options_(o), session_(std::move(session)) {
        unsigned char k[32];
        tunnel::Hmac(o.link.data(), o.link.size(), "twofly lan 1", k);
        cipher_ = std::make_unique<tunnel::Cipher>(k);
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        event_ = WSACreateEvent();
        thread_ = std::thread([this] { Run(); });
    }
    ~Lan() {
        SetEvent(stop_);
        thread_.join();
        if (s_ != INVALID_SOCKET) closesocket(s_);
        WSACloseEvent(event_), CloseHandle(stop_);
    }
    std::vector<Nearby> Near() {
        std::lock_guard<std::mutex> l(m_);
        std::vector<Nearby> out;
        for (const auto& kv : near_) out.push_back({Shown(kv.first), kv.second.name, kv.second.members});
        return out;
    }
    void Call() { callNext_ = 0, SetEvent(event_); }  // now
    std::atomic<bool> cut{false};

private:
    struct Seen { std::string name; int members; double at; };

    bool Open() {
        s_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s_ == INVALID_SOCKET) return false;
        SetHandleInformation((HANDLE)s_, HANDLE_FLAG_INHERIT, 0);
        BOOL on = TRUE, off = FALSE;
        DWORD n = 0;
        WSAIoctl(s_, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &off, sizeof off, nullptr, 0, &n, nullptr, nullptr);
        setsockopt(s_, SOL_SOCKET, SO_BROADCAST, (const char*)&on, sizeof on);
        if (!options_.local) setsockopt(s_, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof on);  // two TwoFly's on one PC
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(options_.local ? INADDR_LOOPBACK : INADDR_ANY);
        for (int i = 0; i < options_.lanPorts; ++i) {
            a.sin_port = htons((unsigned short)(options_.lanPort + i));
            if (!bind(s_, (sockaddr*)&a, sizeof a)) return !WSAEventSelect(s_, event_, FD_READ);
        }
        closesocket(s_), s_ = INVALID_SOCKET;
        return false;
    }
    void Broadcast(const std::string& text) {
        if (cut || s_ == INVALID_SOCKET) return;
        std::vector<unsigned char> b(16 + text.size() + 16);
        memcpy(b.data(), "TFP1", 4);
        tunnel::Random(&b[4], 12);
        if (!cipher_->Seal(&b[4], b.data(), 4, text.data(), text.size(), &b[16])) return;
        auto to = [&](uint32_t ip, unsigned short port) {
            sockaddr_in a{};
            a.sin_family = AF_INET, a.sin_addr.s_addr = ip, a.sin_port = htons(port);
            sendto(s_, (const char*)b.data(), (int)b.size(), 0, (sockaddr*)&a, sizeof a);
        };
        if (options_.local) {
            for (int i = 0; i < options_.lanPorts; ++i) to(htonl(INADDR_LOOPBACK), (unsigned short)(options_.lanPort + i));
            return;
        }
        // 255.255.255.255 leaves through one network card only: the broadcast address of each of them.
        INTERFACE_INFO info[32];
        DWORD n = 0;
        if (WSAIoctl(s_, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof info, &n, nullptr, nullptr)) n = 0;
        std::set<uint32_t> done;
        for (DWORD i = 0; i < n / sizeof info[0]; ++i) {
            if (!(info[i].iiFlags & IFF_UP) || (info[i].iiFlags & IFF_LOOPBACK)) continue;
            const uint32_t ip = info[i].iiAddress.AddressIn.sin_addr.s_addr, mask = info[i].iiNetmask.AddressIn.sin_addr.s_addr;
            if (done.insert(ip | ~mask).second) to(ip | ~mask, options_.lanPort);
        }
        to(INADDR_BROADCAST, options_.lanPort);
    }
    void Heard(const unsigned char* d, size_t n, const sockaddr_in& from) {
        if (n < 33 || n > 1400 || memcmp(d, "TFP1", 4) || cut) return;
        std::string text(n - 32, 0);
        if (!cipher_->Open(d + 4, d, 4, d + 16, n - 16, (unsigned char*)&text[0])) return;
        J j;
        if (!json::ParseJson(text, &j)) return;
        const auto s = session_();
        const std::string mine = s ? s->Code() : "", code = CleanCode(j.GetStr("c"));
        if (code.empty()) {  // somebody looks for parties
            if (!mine.empty()) callNext_ = std::min(callNext_.load(), tunnel::Now() + 50);
            return;
        }
        if (code == mine) {
            char ip[32] = "";
            inet_ntop(AF_INET, (void*)&from.sin_addr, ip, sizeof ip);
            const bool isNew = known_.insert(j.GetStr("id")).second;
            s->FromLan(j, ip);
            if (isNew) callNext_ = std::min(callNext_.load(), tunnel::Now() + 50);  // he does not know us either
            if (known_.size() > 500) known_.clear();
            return;
        }
        if (!True(j, "in")) return;
        std::lock_guard<std::mutex> l(m_);
        if (near_.size() >= 20 && !near_.count(code)) return;
        const Seen now{Clean(j.GetStr("name"), kMaxName), (int)Whole(j, "n", 1, 64, 1), tunnel::Now()};
        Seen& old = near_[code];
        const bool other = !old.at || old.members != now.members;
        old = now;
        if (other && options_.changed) options_.changed(kNearby);
    }
    void Run() {
        double retry = 0;
        const HANDLE wait[2] = {event_, stop_};
        std::vector<unsigned char> b(4096);
        while (WaitForMultipleObjects(2, wait, FALSE, 250) != WAIT_OBJECT_0 + 1) {
            WSAResetEvent(event_);
            const double now = tunnel::Now();
            if (s_ == INVALID_SOCKET && now >= retry) retry = Open() ? 0 : now + 5000;
            for (int i = 0; s_ != INVALID_SOCKET && i < 200; ++i) {
                sockaddr_in from{};
                int size = sizeof from;
                const int n = recvfrom(s_, (char*)b.data(), (int)b.size(), 0, (sockaddr*)&from, &size);
                if (n < 0) {
                    if (WSAGetLastError() == WSAEWOULDBLOCK) break;
                    continue;
                }
                Heard(b.data(), (size_t)n, from);
            }
            const auto s = session_();
            if (now >= callNext_) {
                const std::string call = s ? s->Call() : "";
                Broadcast(call.empty() ? "{\"q\":1}" : call);
                callNext_ = now + (calls_++ < 6 ? 1000 : 5000);
            }
            if (s && now >= tick_) tick_ = now + 250, s->Tick();
            std::lock_guard<std::mutex> l(m_);
            for (auto it = near_.begin(); it != near_.end();)
                if (now - it->second.at > 13000) {
                    it = near_.erase(it);
                    if (options_.changed) options_.changed(kNearby);
                } else ++it;
        }
    }

    const CoreOptions options_;
    const std::function<std::shared_ptr<Session>()> session_;
    std::unique_ptr<tunnel::Cipher> cipher_;
    std::mutex m_;
    std::map<std::string, Seen> near_;
    std::set<std::string> known_;
    SOCKET s_ = INVALID_SOCKET;
    WSAEVENT event_ = nullptr;
    HANDLE stop_ = nullptr;
    std::atomic<double> callNext_{0};
    double tick_ = 0;
    int calls_ = 0;
    std::thread thread_;
};

// ---------------------------------------------------------------- Core

Core::Core(const CoreOptions& o) : options_(o) {
    notes_ = o.notes;
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
}
Core::~Core() {
    Quit(0);
    lan_.reset();
}
std::shared_ptr<Session> Core::Get() {
    std::lock_guard<std::mutex> l(m_);
    return session_;
}
void Core::Look() {
    std::lock_guard<std::mutex> l(m_);
    if (!lan_) lan_ = std::make_unique<Lan>(options_, [this] { return Get(); });
}
void Core::Begin(const std::shared_ptr<Session>& s) {
    Leave();
    Look();
    {
        std::lock_guard<std::mutex> l(m_);
        s->Playing(playing_);
        if (cut_) s->Cut(true);
        session_ = s;
    }
    s->Begin();
    lan_->Call();
    options_.changed(~0u);
}
void Core::Start(const std::string& name) { Begin(std::make_shared<Session>(*this, options_, "", true, Clean(name, kMaxName), "", "", "")); }
void Core::Join(const std::string& code, const std::string& name, const std::string& wasId, const std::string& wasToken) {
    Begin(std::make_shared<Session>(*this, options_, CleanCode(code), false, Clean(name, kMaxName), "", wasId, wasToken));
}
void Core::Leave() {
    std::lock_guard<std::mutex> l(m_);
    if (!session_) return;
    if (options_.keep) options_.keep("", "", "");
    ending_.emplace_back([s = std::move(session_)] { s->End(400); });
    session_.reset();
    options_.changed(~0u);
}
void Core::Quit(int ms) {
    std::shared_ptr<Session> s;
    std::vector<std::thread> ending;
    {
        std::lock_guard<std::mutex> l(m_);
        s = std::move(session_), session_.reset();
        ending.swap(ending_);
    }
    if (s) {
        if (options_.keep && ms) options_.keep("", "", "");
        s->End(ms);
    }
    for (auto& t : ending) t.join();
}
Snapshot Core::Now() {
    const auto s = Get();
    Snapshot out = s ? s->Now() : Snapshot();
    std::lock_guard<std::mutex> l(m_);
    if (out.state == State::Off && lan_) out.nearby = lan_->Near();
    return out;
}
void Core::SetName(const std::string& name) {
    if (const auto s = Get()) s->SetName(Clean(name, kMaxName));
}
void Core::Playing(const std::string& game) {
    {
        std::lock_guard<std::mutex> l(m_);
        playing_ = Clean(game, 40);
    }
    if (const auto s = Get()) s->Playing(Clean(game, 40));
}
bool Core::Open(const std::string& id, std::string* address, std::string* why) {
    const auto s = Get();
    if (!s) return *why = "You are not in a party.", false;
    return s->Open(id, address, why);
}
void Core::Close(const std::string& id) {
    if (const auto s = Get()) s->Close(id);
}
std::string Core::Announce(const Hosted& game) {
    const auto s = Get();
    return s ? s->Announce(game) : "";
}
void Core::Withdraw(const std::string& id) {
    if (const auto s = Get()) s->Withdraw(id);
}
bool Core::Say(const std::string& text) {
    const auto s = Get();
    return s && s->Say(text);
}
void Core::Pin(const std::string& text) {
    if (const auto s = Get()) s->Pin(text);
}

// ---- the CD keys of this player, and who has them

std::string Core::Mark(const std::string& key) {
    unsigned char h[32];
    tunnel::Hmac(options_.link.data(), options_.link.size(), "twofly key " + key, h);
    return tunnel::Hex(h, 12);
}
std::vector<std::string> Core::Offered() {
    std::lock_guard<std::mutex> l(km_);
    std::vector<std::string> out;
    for (const auto& kv : stock_) out.push_back(kv.first);
    return out;
}
std::string Core::Stock(const std::string& game) {
    std::lock_guard<std::mutex> l(km_);
    std::string s;
    for (const auto& key : stock_[game]) {
        s += (s.empty() ? "{\"key\":" : ",{\"key\":") + Quote(key);
        const std::string mark = Mark(key);
        for (const auto& n : notes_)
            if (n.game == game && n.mark == mark) s += Field("guest", n.guest) + Field("name", n.name) + Field("time", n.time);
        s += "}";
    }
    if (stock_[game].empty()) stock_.erase(game);
    return "{\"t\":\"stock\"" + Field("game", game) + ",\"keys\":[" + s + "]}";
}
// The service says who has which key (mark is the place in the stock here). What is new is written down before it may go out.
void Core::Holders(const std::string& game, const std::vector<KeyNote>& list, std::vector<std::string>* noted) {
    std::lock_guard<std::mutex> l(km_);
    const auto stock = stock_.find(game);
    if (stock == stock_.end()) return;
    std::vector<KeyNote> now = notes_;
    std::vector<std::string> fresh;
    for (KeyNote n : list) {
        const size_t i = (size_t)atoi(n.mark.c_str());
        if (!i || i > stock->second.size()) continue;
        n.mark = Mark(stock->second[i - 1]);
        const auto old = std::find_if(now.begin(), now.end(), [&](const KeyNote& x) { return x.game == game && x.mark == n.mark; });
        if (old == now.end()) now.push_back(n);
        else if (old->guest != n.guest) continue;  // the service is behind: what this PC wrote down counts
        fresh.push_back(n.guest);
    }
    if (now.size() != notes_.size() && options_.note && !options_.note(now)) return;
    notes_ = now;
    *noted = fresh;
}
void Core::OfferKeys(const std::string& game, const std::vector<std::string>& keys) {
    std::vector<std::string> good;
    for (const auto& k : keys)
        if (k.size() >= 4 && k.size() <= 64 && good.size() < 40 && std::find(good.begin(), good.end(), k) == good.end() &&
            std::all_of(k.begin(), k.end(), [](unsigned char c) { return isalnum(c) || c == '-'; })) {
            util::Hide(k);
            good.push_back(k);
        }
    {
        std::lock_guard<std::mutex> l(km_);
        if (good.empty() && !stock_.count(game)) return;
        stock_[game] = good;
    }
    if (const auto s = Get()) s->SendStock(game);
    options_.changed(kKeys);
}
std::vector<KeyHolder> Core::KeyHolders() {
    std::lock_guard<std::mutex> l(km_);
    std::vector<KeyHolder> out;
    for (const auto& kv : stock_)
        for (size_t i = 0; i < kv.second.size(); ++i) {
            const std::string mark = Mark(kv.second[i]);
            for (const auto& n : notes_)
                if (n.game == kv.first && n.mark == mark) out.push_back({n.game, n.guest, n.name, (int)i + 1, n.time / 1000});
        }
    return out;
}
bool Core::TakeKeyBack(const std::string& game, const std::string& guest) {
    const auto s = Get();
    if (!s || !HexText(guest, 20)) return false;
    {
        std::lock_guard<std::mutex> l(km_);
        std::vector<KeyNote> now;
        for (const auto& n : notes_)
            if (n.game != game || n.guest != guest) now.push_back(n);
        if (now.size() == notes_.size()) return false;
        if (!s->Back(game, guest) || (options_.note && !options_.note(now))) return false;
        notes_ = now;
    }
    options_.changed(kKeys);
    return true;
}
KeyAnswer Core::AskKey(const std::string& game, std::string* key) {
    const auto s = Get();
    return s && !options_.pc.empty() ? s->Ask(game, key) : KeyAnswer::NotOffered;
}

void Core::CutService(bool on) {
    {
        std::lock_guard<std::mutex> l(m_);
        cut_ = on;
    }
    if (const auto s = Get()) s->Cut(on);
}
void Core::CutLan(bool on) {
    Look();
    lan_->cut = on;
}
tunnel::PeerState Core::Peer(const std::string& member) {
    const auto s = Get();
    return s ? s->Peer(member) : tunnel::PeerState();
}

}  // namespace party
