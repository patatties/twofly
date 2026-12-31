// Two TwoFly's, the real party service and a real server of Call of Duty 2 on the desktop that nobody sees: only when it is asked for by name,
// with TFT_LIVE_DIR: a folder with game, home and link.txt. The CD keys are made up, and the game refuses those, so the guest's game is a
// stand-in: the test plays through the address that TwoFly gave it. Nothing private is printed.
#include <winsock2.h>
#include <windows.h>
#include <psapi.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>

#include "../src/util.h"
#include "harness.h"

using namespace t;

namespace {

double Seconds(const FILETIME& f) { return ((double)f.dwHighDateTime * 4294967296.0 + f.dwLowDateTime) / 1e7; }
double Cpu(HANDLE p) {
    FILETIME a, b, k, u;
    return GetProcessTimes(p, &a, &b, &k, &u) ? Seconds(k) + Seconds(u) : 0;
}
double Mb(HANDLE p) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb = sizeof m;
    GetProcessMemoryInfo(p, (PROCESS_MEMORY_COUNTERS*)&m, sizeof m);
    return (double)m.PrivateUsage / 1048576;
}
// Seconds of processor time per thread, with its priority: 15 is the one that carries the packets.
std::map<DWORD, std::pair<int, double>> Threads(DWORD pid) {
    std::map<DWORD, std::pair<int, double>> out;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e{};
    e.dwSize = sizeof e;
    for (BOOL more = Thread32First(snap, &e); more; more = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != pid) continue;
        const HANDLE t = OpenThread(THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID);
        FILETIME a, b, k, u;
        if (t && GetThreadTimes(t, &a, &b, &k, &u)) out[e.th32ThreadID] = {GetThreadPriority(t), Seconds(k) + Seconds(u)};
        if (t) CloseHandle(t);
    }
    CloseHandle(snap);
    return out;
}
S Num(double v);
S Busiest(DWORD pid, const std::map<DWORD, std::pair<int, double>>& was, double seconds) {
    std::vector<std::pair<double, S>> all;
    for (const auto& t : Threads(pid)) {
        const auto old = was.find(t.first);
        const double used = t.second.second - (old == was.end() ? 0 : old->second.second);
        if (used > 0) all.push_back({used, Num(used / seconds * 100) + "% (priority " + std::to_string(t.second.first) + ")"});
    }
    std::sort(all.rbegin(), all.rend());
    S out;
    for (size_t i = 0; i < all.size() && i < 5; ++i) out += (i ? ", " : "") + all[i].second;
    return out;
}
S Num(double v) {
    char b[32];
    snprintf(b, sizeof b, "%.2f", v);
    return b;
}
struct Player : Lab {
    S reg, home;
    Player(const S& name, const S& nick, const S& from, bool serves) : Lab(name) {
        SetEnvironmentVariableW(L"TFT_LIVE", L"1");
        home = saves + "\\CoD2-Online", reg = "Software\\CoD2-Online-test\\twofly-live-" + name + "\\Call of Duty 2";
        for (const S f : {"CoD2Online.exe", "CoD2Online.dat", "CoD2Online.bin", "CoD2Online.bin.001"}) {
            MakeDir(games + "\\CoD2 Online"), MakeDir(dir + "\\real");
            if (Has(f, ".exe")) Put(games + "\\CoD2 Online\\" + f, StubExe());
            else Put(games + "\\CoD2 Online\\" + f, "x");
            if (!serves) continue;
            if (!CopyFileW(util::W(from + "\\game\\" + f).c_str(), util::W(dir + "\\real\\" + f).c_str(), TRUE)) Check(false, "cannot copy " + f + ", error " + std::to_string(GetLastError()));
        }
        MakeDir(home + "\\main\\players\\test"), MakeDir(dir + "\\temp");
        SHFILEOPSTRUCTW op{};
        std::wstring a = util::W(from + "\\home\\*") + L'\0', b = util::W(home) + L'\0';
        op.wFunc = FO_COPY, op.pFrom = a.c_str(), op.pTo = b.c_str(), op.fFlags = FOF_NO_UI;
        SHFileOperationW(&op);
        Put(home + "\\main\\players\\active.txt", "test");
        S cfg;
        for (const S v : {"in_mouse 0", "snd_enable2D 0", "snd_enable3D 0", "snd_enableStream 0", "snd_volume 0", "com_introPlayed 1", "r_fullscreen 0", "r_mode 640x480", "com_maxfps 60", "logfile 2",
                          "g_log games_mp.log", "g_logSync 1"}) cfg += "seta " + v.substr(0, v.find(' ')) + " \"" + v.substr(v.find(' ') + 1) + "\"\r\n";
        cfg += "seta name \"" + nick + "\"\r\n";
        Put(home + "\\main\\players\\test\\config_mp.cfg", cfg);
        PutWide(data + "\\twofly.ini", "[downloads]\r\nlink=" + Swap(Swap(Read(from + "\\link.txt"), "\r", ""), "\n", "") + "\r\n[party]\r\nname=" + nick + "\r\n");
        const Env more = {{"TFT_LIVE", "1"}, {"TFT_CUT", dir + "\\cut"}, {"TFT_SPEED", "1"}, {"TFT_CONTROLS", "1"}, {"TWOFLY_TEST_ONLINE", "1"}, {"TWOFLY_TAB", "party"}, {"TWOFLY_TEST_ANSWER", "yes"},
                          {"TWOFLY_TEST_API", ""}, {"TEMP", dir + "\\temp"}, {"TMP", dir + "\\temp"}, {"COD2ONLINE_HOME", home}, {"COD2ONLINE_TESTMODE", "1"}, {"COD2ONLINE_HEADLESS", "1"},
                          {"COD2O_UI_OFFSCREEN", "1"}, {"COD2O_LAUNCHER_LOG", dir + "\\launcher.log"}, {"COD2O_TEST_ACTIVISION_REG", reg}, {"COD2O_TEST_STEAM_REG", "Software\\CoD2-Online-test\\nosteam"}};
        for (const auto& kv : more) env[kv.first] = kv.second;
        env["TWOFLY_TEST_STUBVERSION"] = "0.2.37", env["TWOFLY_TEST_STUBWINDOW"] = "1", env["TWOFLY_TEST_STUBHOLD"] = dir + "\\hold";
        if (serves) env["TWOFLY_TEST_STUBRUN"] = dir + "\\real\\CoD2Online.exe";
        Put(dir + "\\hold", "x");
    }
    ~Player() { RegDeleteTreeW(HKEY_CURRENT_USER, util::W("Software\\CoD2-Online-test\\twofly-live-" + dir.substr(dir.rfind('\\') + 1)).c_str()); }
    S Mod() { return Read(home + "\\cod2online.log"); }
    void CloseGame() { Drop(dir + "\\hold"); }
};

// What the game that is hosted here says about itself.
S Info(int port, const char* what) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    const DWORD wait = 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait);
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_addr.s_addr = htonl(INADDR_LOOPBACK), to.sin_port = htons((u_short)port);
    const S q = S("\xff\xff\xff\xff") + what;
    sendto(s, q.data(), (int)q.size(), 0, (sockaddr*)&to, sizeof to);
    char b[4096];
    const int n = recv(s, b, sizeof b, 0);
    closesocket(s);
    return n > 4 ? S(b + 4, n - 4) : S();
}

// 60 questions a second for so long, each with a number that the server sends back.
struct Match {
    int sent = 0, back = 0;
    double gap = 0;
    std::vector<double> ms;
    S Line() {
        std::sort(ms.begin(), ms.end());
        return std::to_string(sent) + " sent, " + std::to_string(back) + " back, " + (ms.empty() ? "" : "median " + Num(ms[ms.size() / 2]) + " ms, p99 " + Num(ms[ms.size() * 99 / 100]) + " ms, ") + "longest silence " + Num(gap) + " ms";
    }
};
double Ms() {
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c), QueryPerformanceFrequency(&f);
    return (double)c.QuadPart * 1000 / (double)f.QuadPart;
}
Match Play(const S& address, int seconds) {
    Match m;
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    const DWORD wait = 1;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof wait);
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_addr.s_addr = htonl(INADDR_LOOPBACK), to.sin_port = htons((u_short)atoi(address.substr(address.find(':') + 1).c_str()));
    const double begin = Ms();
    const int count = seconds * 60;
    std::vector<double> at((size_t)count, 0);
    double last = begin;
    while (Ms() < begin + seconds * 1000 + 1000) {
        if (m.sent < count && Ms() >= begin + m.sent * 1000.0 / 60) {
            const S q = "\xff\xff\xff\xffgetinfo n" + std::to_string(m.sent);
            at[(size_t)m.sent++] = Ms();
            sendto(s, q.data(), (int)q.size(), 0, (sockaddr*)&to, sizeof to);
        }
        char b[2048];
        const int n = recv(s, b, sizeof b, 0);
        if (n <= 0) continue;
        const S number = Group(S(b, (size_t)n), "challenge\\\\n([0-9]+)");
        const int i = number.empty() ? -1 : atoi(number.c_str());
        if (i < 0 || i >= m.sent || at[(size_t)i] == 0) continue;
        const double now = Ms();
        m.ms.push_back(now - at[(size_t)i]), at[(size_t)i] = 0, ++m.back;
        m.gap = std::max(m.gap, now - last), last = now;
    }
    closesocket(s);
    return m;
}

}  // namespace

T_CASE("live: a party with a real Call of Duty 2", 2) {
    const S from = Get("TFT_LIVE_DIR");
    if (from.empty()) return Say("     only with TFT_LIVE_DIR");
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
    Player host("host", "Hosting", from, true), guest("guest", "Guesting", from, false);
    const S key = "TESTTESTTESTTEST" + std::to_string(1000 + GetTickCount() % 9000);  // made up
    {
        const S plain = "cod2\t" + key + "\n";
        DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()}, sealed{};
        CryptProtectData(&in, L"TwoFly party keys", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed);
        Put(host.data + "\\partykeys.dat", S((char*)sealed.pbData, sealed.cbData));
        LocalFree(sealed.pbData);
    }
    auto step = [&, t0 = GetTickCount64()](const S& what) { Say("     " + std::to_string((GetTickCount64() - t0) / 1000) + " s: " + what); };

    App& h = host.Start();
    h.Idle();
    const double alone = Cpu(h.process);
    Sleep(15000);
    step("no party, 15 s: TwoFly " + Num((Cpu(h.process) - alone) / 15 * 100) + "% of one core and " + Num(Mb(h.process)) + " MB");
    h.Press("party:start");
    S t = h.ShotWhen("^party\\|online\\|", 30000);
    const S code = Group(t, "^party\\|online\\|[^|]*\\|([A-Z0-9-]+)");
    Check(!code.empty(), "start a party", host.Log());
    if (code.empty()) return;
    App& g = guest.Start();
    g.Idle();
    g.Press("party:join:" + code);
    t = g.ShotWhen("^member\\|Hosting\\|here", 30000);
    Check(Has(t, "party|online") && Has(t, "member|Hosting|here"), "join it by its code", guest.Log());
    if (!Has(t, "member|Hosting|here")) return;
    step("both are in the party");
    h.Press("party:say:Hello from the host");
    Check(Has(g.ShotWhen("^last\\|Hello from the host", 15000), "last|Hello from the host"), "chat, one way");
    g.Press("party:say:Hello <b>back</b> \"+quit");
    Check(Has(h.ShotWhen("^last\\|Hello <b>back", 15000), "last|Hello <b>back</b> \"+quit"), "chat, the other way, as it was written");
    h.Press("party:pin"), h.Press("party:save:Game at nine");
    Check(Has(g.ShotWhen("^pinned\\|Game at nine", 15000), "pinned|Game at nine"), "the pinned line");
    const double cpu0h = Cpu(h.process), cpu0g = Cpu(g.process);
    Sleep(20000);
    step("party open, no game, 20 s: TwoFly of the host " + Num((Cpu(h.process) - cpu0h) / 20 * 100) + "% of one core and " + Num(Mb(h.process)) + " MB, of the guest " + Num((Cpu(g.process) - cpu0g) / 20 * 100) + "% and " +
         Num(Mb(g.process)) + " MB");

    h.Press("tab:host"), h.Press("hostgame:cod2"), h.Press("hostgo:");
    t = g.ShotWhen("^game\\|[^|]+\\|Call of Duty 2\\|[^|]*\\|JOIN\\|", 90000);
    const S id = Group(t, "^game\\|([^|]+)\\|Call of Duty 2\\|[^|]*\\|JOIN\\|");
    Check(!id.empty(), "HOST: the game is open in the party", t + host.Log() + Read(host.dir + "\\launcher.log") + host.Mod() + Ini(host.games + "\\CoD2 Online\\stub-args.txt"));
    if (id.empty()) return host.CloseGame();
    step("the hosted game is open to the guest");
    int port = 0;
    for (int p = 28960; p < 28964 && !port; ++p)
        if (Has(Info(p, "getinfo x"), "infoResponse")) port = p;
    Check(port != 0, "it answers on this PC");
    Check(!There(guest.home + "\\cdkey.dat"), "the guest has no key yet");
    g.Press("party:game:" + id);
    const S args = guest.games + "\\CoD2 Online\\stub-args.txt";
    Until([&] { return Has(Ini(args), "cwd="); });
    const S to = Group(Ini(args), "\\+connect (127\\.0\\.0\\.1:[0-9]+)");
    Check(!to.empty() && to != "127.0.0.1:" + std::to_string(port), "JOIN: the game gets the address of TwoFly's tunnel, not that of the server", Ini(args) + guest.Log());
    if (to.empty()) return host.CloseGame(), guest.CloseGame();
    S sealed = Read(guest.home + "\\cdkey.dat"), stored;
    if (!sealed.empty()) {
        DATA_BLOB b{(DWORD)sealed.size(), (BYTE*)sealed.data()}, plain{};
        if (CryptUnprotectData(&b, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) stored.assign((char*)plain.pbData, plain.cbData), LocalFree(plain.pbData);
    }
    Check(stored == key, "the guest got the made-up key of the host, in the file and the encryption of the game");
    {
        const auto th = Threads(h.pid), tg = Threads(g.pid);
        const double a = Cpu(h.process), b = Cpu(g.process);
        Sleep(15000);
        step("the game is open, nothing is sent, 15 s: host " + Num((Cpu(h.process) - a) / 15 * 100) + "% of one core: " + Busiest(h.pid, th, 15) + "; guest " + Num((Cpu(g.process) - b) / 15 * 100) + "%: " + Busiest(g.pid, tg, 15));
    }
    const auto th = Threads(h.pid), tg = Threads(g.pid);
    const double from2 = Ms(), ch = Cpu(h.process), cg = Cpu(g.process);
    const Match before = Play(to, 45);
    Put(host.dir + "\\cut", "x"), Put(guest.dir + "\\cut", "x");
    step("the party service cannot be reached now");
    Match without = Play(to, 45);
    t = g.Shot();
    Check(Rx(t, "^party\\|(reconnecting|local)\\|"), "the window says so", t.substr(0, 120));
    step("the window of the guest: " + Group(t, "^party\\|(\\w+)\\|"));
    Drop(host.dir + "\\cut"), Drop(guest.dir + "\\cut");
    Match after = Play(to, 45);
    const double seconds = (Ms() - from2) / 1000;
    step("threads of the host: " + Busiest(h.pid, th, seconds) + "; of the guest: " + Busiest(g.pid, tg, seconds));
    int part = 0;
    for (Match m : {before, without, after}) {
        const S name = !part ? "with the service" : part == 1 ? "without the service" : "and with it again";
        ++part;
        Check(m.sent - m.back <= m.sent / 200 && m.gap < 1000, "the match goes on " + name + ": " + m.Line());
    }
    step("in the match, " + Num(seconds) + " s: TwoFly of the host " + Num((Cpu(h.process) - ch) / seconds * 100) + "% of one core and " + Num(Mb(h.process)) + " MB, of the guest " + Num((Cpu(g.process) - cg) / seconds * 100) +
         "% and " + Num(Mb(g.process)) + " MB");
    Check(Rx(g.ShotWhen("^party\\|online\\|", 60000), "^party\\|online\\|") && Rx(h.ShotWhen("^party\\|online\\|", 60000), "^party\\|online\\|"), "the party comes back by itself");
    Match plain = Play("127.0.0.1:" + std::to_string(port), 10);
    step("the same without TwoFly in between: " + plain.Line());
    guest.CloseGame();
    Check(g.Saw("fake: |running: .*every process has ended", 30000), "the guest closes his game", guest.Log());
    Until([&] { return !Play(to, 1).back; }, 20000);
    Check(!Play(to, 1).back, "and the address of the tunnel is gone");
    const ULONGLONG c0 = GetTickCount64();
    h.Close();
    step("the host's TwoFly closed in " + std::to_string(GetTickCount64() - c0) + " ms");
    t = g.ShotWhen("^member\\|Hosting\\|(?!here)|^(?![^]*member\\|Hosting)", 60000);
    Check(Has(t, "party|online") && Has(t, code) && Has(t, "pinned|Game at nine"), "the host's TwoFly is closed: the party stays, with its pinned line", t);
    App& again = host.Start();
    Check(Has(again.ShotWhen("^party\\|online\\|", 30000), code), "he starts TwoFly again and is back in the same party");
    host.CloseGame();
    g.Press("party:leave"), again.Press("party:leave");
    Check(Has(g.ShotWhen("^party\\|off", 15000), "party|off") && Has(again.ShotWhen("^party\\|off", 15000), "party|off"), "both leave");
    Sleep(4000);
    g.Close(), again.Close();
    for (Player* p : {&host, &guest}) {
        int hits = 0;
        for (const auto& l : Tree(p->dir)) {
            const S name = l.substr(0, l.find('|'));
            if (Has(l, "|dir") || Has(name, "real\\CoD2Online")) continue;
            const S text = Read(p->dir + "\\" + name);
            if (Has(text, key) || Has(Swap(text, S(1, '\0'), ""), key)) ++hits, Say("     the key is in " + name);
        }
        Check(!hits, "no file of the " + S(p == &host ? "host" : "guest") + " holds the key as text");
    }
}
