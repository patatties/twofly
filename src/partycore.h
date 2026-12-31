#pragma once
// What is behind party.h: the connection with the party service, the search on the local network, and what everybody in the party
// knows (members, games, chat). party.cpp has one of these for the window; the tests have more in one program.
//
// - The service (a WebSocket) introduces the members and keeps the chat. While it is there everything goes through it.
// - Without it the same messages go from PC to PC over the tunnel, only about the sender himself (his name, his games, what he said),
//   so nobody can speak for another. Everything has an id: what comes twice, on two ways, is shown once.
// - On the network TwoFly calls every 5 seconds which party it is in (a UDP broadcast, encrypted with the private link).
#include "tunnel.h"

#include <condition_variable>
#include <set>

#include "party.h"

namespace party {

struct Service {
    std::string base;  // "https://host", "" = not known
    std::string code;  // of the private link
};

// Which guest has which key of this player. mark stands for the key, and says nothing about it.
struct KeyNote {
    std::string game, mark, guest, name;
    long long time = 0;  // milliseconds
};

struct CoreOptions {
    std::function<Service()> service;  // may take seconds. The code is always filled in, also without internet
    std::string link;                  // the code of the private link
    std::function<void(unsigned)> changed;                                            // Changed, from any thread
    std::function<void(const std::string& code, const std::string& id, const std::string& token)> keep;  // for after a crash; "" = forget it
    std::string pc;                    // 32 hex digits, made once on this PC: by that a guest is known again. "" = no keys
    std::vector<KeyNote> notes;
    std::function<bool(const std::vector<KeyNote>&)> note;  // writes them down; a key goes out only when that has worked
    unsigned short lanPort = 24788;
    int lanPorts = 1;                  // tests: so many ports on 127.0.0.1, one for each TwoFly
    bool local = false;                // tests: only this PC
    tunnel::Options net;
};

std::string Clean(const std::string& text, size_t max);  // one line of plain UTF-8, at most so many characters
std::string CleanCode(const std::string& text);          // "" = not a party code; else 6 characters

class Session;
class Lan;

class Core {
public:
    explicit Core(const CoreOptions& options);
    ~Core();
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;

    Snapshot Now();
    void Look();  // for parties on this network, from now on
    void Start(const std::string& name);
    void Join(const std::string& code, const std::string& name, const std::string& wasId = "", const std::string& wasToken = "");
    void Leave();
    void Quit(int ms);
    void SetName(const std::string& name);
    void Playing(const std::string& game);
    bool Open(const std::string& id, std::string* address, std::string* why);
    void Close(const std::string& id);
    std::string Announce(const Hosted& game);
    void Withdraw(const std::string& id);
    bool Say(const std::string& text);
    void Pin(const std::string& text);

    void OfferKeys(const std::string& game, const std::vector<std::string>& keys);
    std::vector<KeyHolder> KeyHolders();
    bool TakeKeyBack(const std::string& game, const std::string& guest);
    KeyAnswer AskKey(const std::string& game, std::string* key);

    // Tests.
    void CutService(bool on);  // as if the service (or the internet) is not there
    void CutLan(bool on);
    tunnel::PeerState Peer(const std::string& member);

private:
    friend class Session;
    std::shared_ptr<Session> Get();
    std::vector<std::string> Offered();
    std::string Stock(const std::string& game);  // for the service: the keys with who has them
    void Holders(const std::string& game, const std::vector<KeyNote>& list, std::vector<std::string>* noted);
    std::string Mark(const std::string& key);
    std::mutex km_;
    std::map<std::string, std::vector<std::string>> stock_;
    std::vector<KeyNote> notes_;
    void Begin(const std::shared_ptr<Session>& s);
    CoreOptions options_;
    std::mutex m_;
    std::shared_ptr<Session> session_;
    std::unique_ptr<Lan> lan_;
    std::string playing_;
    std::vector<std::thread> ending_;
    bool cut_ = false;
};

}  // namespace party
