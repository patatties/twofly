#pragma once
// The test program: every CASE runs in a process of its own (TwoFly keeps its state in globals), many side by side, each with
// its own folder below %LOCALAPPDATA%\Temp\twofly-tests and its own server on 127.0.0.1. See README.md, "Testing".
#include "agent.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace t {

using S = std::string;
using Env = std::map<S, S>;
using Files = std::vector<std::pair<S, S>>;  // a path below some folder, and the bytes

struct Case {
    const char* name;  // "delete: a file that is in use"
    void (*run)();
    int kind;  // 0 fast, 1 only with --all, 2 only when it is asked for by name
};
std::vector<Case>& Cases();
struct Add {
    Add(const char* name, void (*run)(), int kind) { Cases().push_back({name, run, kind}); }
};
#define T_CAT2(a, b) a##b
#define T_CAT(a, b) T_CAT2(a, b)
#define T_CASE(name, kind)                                     \
    static void T_CAT(Case, __LINE__)();                       \
    static const t::Add T_CAT(add, __LINE__)(name, T_CAT(Case, __LINE__), kind); \
    static void T_CAT(Case, __LINE__)()
#define CASE(name) T_CASE(name, 0)
#define SLOW_CASE(name) T_CASE(name, 1)

void Check(bool ok, const S& what, const S& seen = "");
void Say(const S& line);

// ---- text
bool Has(const S& text, const S& part);
bool Rx(const S& text, const S& re);
S Group(const S& text, const S& re, int group = 1);
int Count(const S& text, const S& re);
S Esc(const S& text);  // for in a regex
std::vector<S> Lines(const S& text);
S Swap(S text, const S& from, const S& to);

// ---- files
S Bytes(size_t n, unsigned seed);
S Read(const S& path);
bool Put(const S& path, const S& bytes);  // makes the folder; tries again while a scanner has the file open
void Put(const S& folder, const Files& files);
bool There(const S& path);
void Drop(const S& path);  // a file, or a folder with all in it (not what links in it point to)
void MakeDir(const S& path);
void Link(const S& junction, const S& to);
bool SameFiles(const S& folder, const Files& files);  // all there, byte for byte
bool NoneOf(const S& folder, const Files& files);
std::vector<S> Tree(const S& root);  // one line per file, folder and link: name, size, SHA-256, read-only
S Sha(const S& bytes);
bool PutWide(const S& path, const S& text);  // in UTF-16, as Windows writes an .ini
void Sparse(const S& path, unsigned long long size);  // that big, and it takes no room
S Ini(const S& path);  // a file in UTF-16 as UTF-8

// ---- one thing after another, without a fixed wait
bool Until(const std::function<bool()>& done, int ms = 40000);

// ---- a server on this PC: the private downloads, and GitHub
struct Server {
    Server();  // never ends: make it static or with new, its threads go with the process
    int port = 0;
    S code;
    S Url() const { return "http://127.0.0.1:" + std::to_string(port); }
    S Link() const { return Url() + "/#" + code; }

    void Set(const S& path, const S& body);  // "/list.json"
    void Take(const S& path);
    // The first n chunks arrive; of the ones after that half, and then nothing more comes until Hold(-1).
    void Hold(int n);
    void Bad(const S& sha, int times);  // arrives damaged, so many times
    void Cut(const S& name, int times);  // half of it arrives, and then the connection is gone
    void Down(bool on);                 // nobody answers: every connection is cut, also those under way
    void Busy(bool on);                 // 503
    void Redirect(bool on);             // every answer sends to another port
    void GitHub(const S& mode);         // ok, limit (the API says 403), weblimit (github.com says 429)
    std::vector<S> Requests(const S& re = "");
    void Forget();

private:
    void Listen(SOCKET s, bool other);
    void Answer(SOCKET c, bool other);
    std::mutex m_;
    std::condition_variable cv_;
    std::map<S, S> files_;
    std::map<S, int> bad_, cut_;
    std::vector<S> requests_;
    int hold_ = -1, begun_ = 0, otherPort_ = 0;
    bool down_ = false, busy_ = false, redirect_ = false;
    S github_ = "ok";
};
const S& Nobody();  // an address on this PC where every connection is cut at once

// What the list of the downloads says about a game.
constexpr size_t kChunk = 64 << 10;
struct Offer {
    S id, title, version, json;
    std::vector<std::vector<S>> chunks;
};
S FileJson(const S& path, const S& size, const S& sha, const std::vector<S>& chunks);
S GameJson(const S& id, const S& title, const S& version, unsigned long long size, const std::vector<S>& files);
Offer MakeOffer(Server& s, const S& id, const S& title, const S& version, const Files& files);  // also puts the chunks there
void Publish(Server& s, const std::vector<Offer>& offers);
S ListJson(const std::vector<S>& games, size_t chunk = kChunk);

// ---- TwoFly
struct Lab;
struct App {
    Lab* lab = nullptr;
    HANDLE process = nullptr;
    DWORD pid = 0;
    HWND window = nullptr;
    size_t from = 0;  // where its log begins
    HWND Window(const wchar_t* cls = L"TwoFlyV2", int ms = 40000);
    bool Ask(tft::Ask what, int ms = 40000);
    int Percent();  // of the move that goes on, -1 = there is none
    bool Idle(int ms = 40000) { return Ask(tft::kIdle, ms); }
    void Press(const S& what);                   // "delete:FIFA98.exe", "change:C:\\Games", "get:gta2", ...: app.cpp
    S Shot();                                    // the tab as text, now
    S ShotWhen(const S& re, int ms = 40000);     // as soon as it says this
    S Log();                                     // what was logged since it started
    bool Saw(const S& re, int ms = 40000);
    bool Running();
    int Ended(int ms = 40000);                   // its exit code, -1 = it runs on
    void Close();                                // as with the X
    void Kill();
};

// A PC: TwoFly's settings, its folder with Games, the folder for downloads, saves, and a folder that is none of its business.
struct Lab {
    explicit Lab(const S& name);
    ~Lab();
    S dir, data, tree, top, games, user, saves, local, out, fresh;
    Env env;
    std::deque<App> apps;
    App& Start(const Env& more = {}, const S& arguments = "");
    App& Next();                                  // the TwoFly that one of them started in its place
    S Log();
    S Tool(const S& what, const Env& more = {});  // --mod-test: its answer
    S Here(const S& what, const Env& more = {});  // the same without a start, for what does not remember anything
    S Cards(const Env& more = {}, const S& re = "");  // one start, until it is idle (or says this): the tab as text
    HANDLE log = INVALID_HANDLE_VALUE;            // stays open, as in shim.cpp
    S Section(const S& name);                     // of twofly.ini
    void Alive(int seconds = 8);  // at most 10 s off counts
                    // the helper of the Mac app is there
    int Chunks();                                 // checked chunks of the unfinished download that has the most
    bool WaitChunks(int n);
    std::vector<S> Leftovers();                   // temporary files and jobs
};
S Get(const S& variable);  // of the environment
unsigned long Icacls(const S& words);  // 0 = done
S StubExe();  // stands in for a game: writes down how it was started
HANDLE Spawn(const S& exe, const S& cmd, const Env& env = {}, const S& dir = "", DWORD* pid = nullptr);
HANDLE RunStub(const S& exe, const S& hold, const S& dir = "");  // runs until the file hold is gone
void Finish(HANDLE process, const S& hold);
HWND Find(DWORD pid, const wchar_t* cls);

// The files that a test put in the Recycle Bin from below this folder: out of it again; their names.
std::vector<S> FromBinBelow(const S& folder);
// What a delete put in the Recycle Bin, by the log; and out of it again.
std::vector<S> Bin(const S& log);
void FromBin(const S& log);

struct Options {
    S exe, root, tools;  // the real TwoFly.exe (--exe), the folder of this case, the folder tools of the repo
};
Options& Opt();

}  // namespace t
