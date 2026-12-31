#include "party.h"

#include <cstdlib>
#include <ctime>
#include <thread>

#include "download.h"
#include "json.h"
#include "net.h"
#include "partycore.h"
#include "partydemo.h"
#include "util.h"

namespace party {
namespace {

constexpr wchar_t kIni[] = L"twofly.ini", kPart[] = L"party";
constexpr long long kGoOn = 6 * 3600;  // so many seconds after a crash TwoFly goes back to the party by itself

struct All {
    HWND wnd = nullptr;
    UINT msg = 0;
    std::mutex m;
    std::unique_ptr<Core> core;
    std::string link;  // the code of the link that core was made with
    std::atomic<unsigned> what{0};
    std::string service;  // the address of the party service, "" = not known yet
    double asked = -1e9;
};
All& A() {
    static All* a = new All;  // its threads may outlive main
    return *a;
}

std::string Ini(const wchar_t* key) { return util::N(util::IniGet(kIni, kPart, key)); }
void Set(const wchar_t* key, const std::string& v) {
    if (Ini(key) != v) util::IniSet(kIni, kPart, key, util::W(v));
}

bool GoodAddress(const std::string& s) {
    if (s.size() < 12 || s.size() > 200 || s.find_first_of("\"<> \r\n#?@") != std::string::npos) return false;
    return s.compare(0, 8, "https://") == 0 || s.compare(0, 17, "http://127.0.0.1:") == 0;  // the second only in tests (net::MayReach)
}
void Hide(const std::string& s) {
    if (s.size() > 8) util::Hide(s.substr(s.find("//") + 2));
}

// The list behind the private link says where the party service is. Kept, so that it is also there when only the list is not.
Service Where() {
    All& a = A();
    const download::Link link = download::Current();
    Service out;
    out.code = link.code;
    {
        std::lock_guard<std::mutex> l(a.m);
        out.base = a.service;
        const bool first = a.asked < 0;
        if (first && out.base.empty()) out.base = a.service = Ini(L"service");
        if ((first && !out.base.empty()) || tunnel::Now() - a.asked < 30000) {
            if (first) a.asked = 0;
            return out;
        }
        a.asked = tunnel::Now();
    }
    std::string body;
    net::Client client(L"TwoFly", 4000, 4000, 6000);
    const net::Answer r = client.Get(util::W(link.base + "/list.json"), L"Authorization: Bearer " + util::W(link.code) + L"\r\n", false, true, [&](const char* p, size_t n, uint64_t) {
        body.append(p, n);
        return body.size() < (16u << 20);
    });
    json::J j;
    if (r.status != 200 || !r.whole || !json::ParseJson(body, &j)) return out;
    std::string base = j.GetStr("party");
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!GoodAddress(base)) return out;
    Hide(base);
    Set(L"service", base);
    std::lock_guard<std::mutex> l(a.m);
    out.base = a.service = base;
    return out;
}

// Which guest has which key: My Games\\TwoFly\\party-keys.txt, without the keys. Lines of game, mark, guest, time and name, with tabs.
std::wstring NotesFile() { return util::DataDir() + L"\\party-keys.txt"; }
std::vector<KeyNote> Notes() {
    std::vector<KeyNote> out;
    const std::string text = util::ReadFile(NotesFile());
    for (size_t at = 0; at < text.size() && out.size() < 1000;) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::vector<std::string> f(1);
        for (size_t i = at; i < end; ++i)
            if (text[i] == '\t' && f.size() < 5) f.push_back("");
            else if (text[i] != '\r') f.back() += text[i];
        if (f.size() == 5) out.push_back({f[0], f[1], f[2], f[4], _strtoi64(f[3].c_str(), nullptr, 10)});
        at = end + 1;
    }
    return out;
}
bool Note(const std::vector<KeyNote>& notes) {
    std::string text;
    for (const auto& n : notes) text += n.game + "\t" + n.mark + "\t" + n.guest + "\t" + std::to_string(n.time) + "\t" + n.name + "\n";
    const std::wstring file = NotesFile(), fresh = file + L".new";
    return util::WriteFile(fresh, text) && util::ReadFile(fresh) == text && MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
std::string Pc() {  // by this number a guest is known again
    std::string pc = Ini(L"pc");
    if (pc.size() == 32) return pc;
    unsigned char b[16];
    if (!tunnel::Random(b, sizeof b)) return "";
    pc = tunnel::Hex(b, sizeof b);
    Set(L"pc", pc);
    return Ini(L"pc") == pc ? pc : "";
}

void Tell(unsigned what) {
    All& a = A();
    if (((a.what.fetch_or(what) & what) != what) && a.wnd) PostMessageW(a.wnd, a.msg, what, 0);
}

// Made when it is needed, with the link of that moment. nullptr: there is no link.
Core* Get() {
    All& a = A();
    const download::Link link = download::Current();
    std::unique_lock<std::mutex> l(a.m);
    if (a.core && (link.code == a.link || a.core->Now().state != State::Off)) return a.core.get();
    if (!link.ok()) return nullptr;
    auto old = std::move(a.core);
    CoreOptions o;
    o.service = Where;
    o.link = a.link = link.code;
    o.changed = Tell;
    o.pc = Pc(), o.notes = Notes(), o.note = Note;
    o.keep = [](const std::string& code, const std::string& id, const std::string& token) {
        Set(L"code", code), Set(L"id", id), Set(L"token", token), Set(L"time", code.empty() ? "" : std::to_string((long long)time(nullptr)));
    };
    wchar_t v[4];
    if (GetEnvironmentVariableW(L"TWOFLY_TESTMODE", v, 4) == 1 && v[0] == L'1' && !(GetEnvironmentVariableW(L"TWOFLY_TEST_ONLINE", v, 4) == 1 && v[0] == L'1'))
        o.local = true, o.net.stun.clear(), o.lanPorts = 4;
    a.core = std::make_unique<Core>(o);
    Core* c = a.core.get();
    l.unlock();
    if (old) std::thread([core = std::move(old)]() mutable { core.reset(); }).detach();  // it may wait for the network, the window does not
    return c;
}

}  // namespace

void Init(HWND wnd, UINT msg) {
    if (demo::On()) return demo::Init(wnd, msg);
    A().wnd = wnd, A().msg = msg;
    Hide(Ini(L"service"));
    const std::string code = Ini(L"code"), id = Ini(L"id"), token = Ini(L"token");
    util::Hide(token.size() == 32 ? token : "");
    if (code.empty()) return;
    if (time(nullptr) - _strtoi64(Ini(L"time").c_str(), nullptr, 10) > kGoOn || CleanCode(code).empty()) return Set(L"code", "");
    if (Core* c = Get()) c->Join(code, Name(), id, token);
}
void Look() {
    if (demo::On()) return;
    if (Core* c = Get()) c->Look();
}
void Quit() {
    if (demo::On()) return;
    All& a = A();
    a.wnd = nullptr;
    std::unique_lock<std::mutex> l(a.m);
    Core* c = a.core.get();
    l.unlock();
    if (!c) return;
    // The others hear it within half a second. A name lookup or a server that does not answer can hold a thread much longer: TwoFly does not wait
    // for that, it closes.
    std::thread bye([c] { c->Quit(400); });
    WaitForSingleObject((HANDLE)bye.native_handle(), 1500);
    bye.detach();
}
Ready IsReady() { return demo::On() || download::Current().ok() ? Ready::Yes : Ready::NoLink; }
Snapshot Now() {
    if (demo::On()) return demo::Now();
    A().what = 0;
    std::unique_lock<std::mutex> l(A().m);
    Core* c = A().core.get();
    l.unlock();
    return c ? c->Now() : Snapshot();
}
std::string Name() {
    if (demo::On()) return demo::Name();
    std::string name = Clean(Ini(L"name"), kMaxName);
    if (!name.empty()) return name;
    wchar_t user[128] = L"";
    DWORD n = 128;
    GetUserNameW(user, &n);
    name = Clean(util::N(user), kMaxName);
    return name.empty() ? "Player" : name;
}
void SetName(const std::string& name) {
    if (demo::On()) return demo::SetName(name);
    const std::string n = Clean(name, kMaxName);
    if (n.empty()) return;
    Set(L"name", n);
    if (Core* c = Get()) c->SetName(n);
}
void Start(const std::string& name) {
    if (demo::On()) return demo::Start(name);
    if (!Clean(name, kMaxName).empty()) Set(L"name", Clean(name, kMaxName));
    if (Core* c = Get()) c->Start(Name());
}
void Join(const std::string& code, const std::string& name) {
    if (demo::On()) return demo::Join(code, name);
    if (!Clean(name, kMaxName).empty()) Set(L"name", Clean(name, kMaxName));
    if (CleanCode(code).empty()) return;
    if (Core* c = Get()) c->Join(code, Name());
}
bool LooksLikeCode(const std::string& text) { return !CleanCode(text).empty(); }
void Leave() {
    if (demo::On()) return demo::Leave();
    if (Core* c = Get()) c->Leave();
}
void Playing(const std::string& gameId) {
    if (demo::On()) return demo::Playing(gameId);
    if (Core* c = Get()) c->Playing(gameId);
}
bool Open(const std::string& id, std::string* address, std::string* why) {
    if (demo::On()) return demo::Open(id, address, why);
    Core* c = Get();
    if (!c) return *why = "You are not in a party.", false;
    return c->Open(id, address, why);
}
void Close(const std::string& id) {
    if (demo::On()) return demo::Close(id);
    if (Core* c = Get()) c->Close(id);
}
std::string Announce(const Hosted& game) {
    if (demo::On()) return demo::Announce(game);
    Core* c = Get();
    return c ? c->Announce(game) : "";
}
void Withdraw(const std::string& id) {
    if (demo::On()) return demo::Withdraw(id);
    if (Core* c = Get()) c->Withdraw(id);
}
bool Say(const std::string& text) {
    if (demo::On()) return demo::Say(text);
    Core* c = Get();
    return c && c->Say(text);
}
void Pin(const std::string& text) {
    if (demo::On()) return demo::Pin(text);
    if (Core* c = Get()) c->Pin(text);
}

void OfferKeys(const std::string& game, const std::vector<std::string>& keys) {
    if (demo::On()) return demo::OfferKeys(game, keys);
    if (Core* c = Get()) c->OfferKeys(game, keys);
}
std::vector<KeyHolder> KeyHolders() {
    if (demo::On()) return demo::KeyHolders();
    Core* c = Get();
    return c ? c->KeyHolders() : std::vector<KeyHolder>();
}
int KeysGiven(const std::string& game) {
    int n = 0;
    for (const auto& h : KeyHolders()) n += h.game == game;
    return n;
}
bool TakeKeyBack(const std::string& game, const std::string& guest) {
    if (demo::On()) return demo::TakeKeyBack(game, guest);
    Core* c = Get();
    return c && c->TakeKeyBack(game, guest);
}
KeyAnswer AskKey(const std::string& game, std::string* key) {
    if (demo::On()) return demo::AskKey(game, key);
    Core* c = Get();
    return c ? c->AskKey(game, key) : KeyAnswer::NotOffered;
}

}  // namespace party
