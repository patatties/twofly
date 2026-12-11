#include "games.h"

#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>

#include "gameupdate.h"
#include "util.h"

namespace games {

const std::vector<Profile>& Profiles() {
    static const std::vector<Profile> p = {
        {"cod4", L"Call of Duty 4 Online", L"CoD4*.exe", "cod4-online", "game", "cod4online", L"--play",
         L"", L"",
         L"Opent de launcher van CoD4: kies daar SERVERS en dan HOST.",
         L"Call of Duty 4 - Modern Warfare\\logs;Call of Duty 4 - Modern Warfare\\main",
         L"Call of Duty 4 - Modern Warfare\\mod-version.txt"},
        {"cod2", L"Call of Duty 2 Online", L"CoD2*.exe", "cod2-online", "game", "cod2online", L"",
         L"+connect_lobby {lobby}", L"", L"Opent de launcher van CoD2: host daar een server.",
         L"CoD2-Online\\logs;CoD2-Online;CoD2-Online\\main", nullptr, nullptr},
        {"deathrally", L"Death Rally", L"DeathRally*.exe", "death-rally-online", "game", "death-rally-online",
         L"-nolauncher", L"+connect_lobby {lobby}", L"-nolauncher",
         L"Start Death Rally: kies Multiplayer en host daar.", L"Death Rally;Death Rally\\update", nullptr,
         L"Death Rally\\update"},
        {"generals", L"Generals Zero Hour Online", L"generals*.exe", "generals-zero-hour-online", "gzh_room", "1",
         L"-nolauncher", L"-steamJoin {account}", L"",
         L"Start Generals: kies Multiplayer, Online en maak een game aan.",
         L"Command and Conquer Generals Zero Hour;Command and Conquer Generals Zero Hour\\Logs", nullptr,
         L"Command and Conquer Generals Zero Hour\\update"},
        {"gta2", L"GTA2 Online", L"GTA2*.exe", "gta2-online", "game", "gta2-online", L"", L"-N",
         L"", L"Start GTA2: kies Network game en host een game.", L"GTA2;GTA2\\update", nullptr, L"GTA2\\update"},
        {"fifa98", L"FIFA 98 Online", L"FIFA98*.exe", "fifa98-online", "game", "fifa98-online", L"",
         L"-join steam:{lobby}", L"", L"Start FIFA 98 meteen in de lobby van je eigen wedstrijd.",
         L"FIFA 98\\logs;FIFA 98;@", L"FIFA 98\\version.txt"},
    };
    return p;
}

const Profile* ById(const std::string& id) {
    for (const auto& p : Profiles())
        if (id == p.id) return &p;
    return nullptr;
}

namespace {

void AddExe(std::vector<Game>& out, const std::wstring& dir, const WIN32_FIND_DATAW& fd) {
    std::wstring file = fd.cFileName;
    std::wstring lower = file;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
    if (lower.rfind(L"twofly", 0) == 0) return;
    if (lower.find(L".old") != std::wstring::npos || lower.find(L".new") != std::wstring::npos) return;
    Game g;
    g.exe = dir + L"\\" + file;
    g.file = file;
    g.size = (static_cast<unsigned long long>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
    g.cloudOnly = (fd.dwFileAttributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE)) != 0;
    for (const auto& p : Profiles())
        if (PathMatchSpecW(file.c_str(), p.pattern)) {
            g.profile = &p;
            break;
        }
    g.name = g.profile ? g.profile->name : file.substr(0, file.size() - 4);
    out.push_back(g);
}

void ScanDir(std::vector<Game>& out, const std::wstring& dir, int depth, bool skipGames) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (skipGames && _wcsicmp(n.c_str(), L"Games") == 0) continue;  // scanned on its own, deeper
            if (depth > 0) ScanDir(out, dir + L"\\" + n, depth - 1, false);
        } else if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".exe") == 0) {
            AddExe(out, dir, fd);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

std::string ToLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Most likely version string in the first part of the exe: x.y.z with 1-3 digit parts. A match
// right after the repo name or "online" counts much more than a loose one.
std::string ScanVersion(const Game& g) {
    HANDLE h = CreateFileW(g.exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string buf(8u << 20, '\0');
    DWORD got = 0;
    ReadFile(h, &buf[0], (DWORD)buf.size(), &got, nullptr);
    CloseHandle(h);
    buf.resize(got);
    std::string repo = g.profile ? ToLower(g.profile->repo) : std::string();
    std::map<std::string, int> score;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (size_t i = 1; i + 5 < buf.size(); ++i) {
        if (!digit(buf[i]) || digit(buf[i - 1]) || buf[i - 1] == '.') continue;
        size_t j = i;
        int parts = 0, len = 0;
        bool ok = true;
        while (j < buf.size()) {
            len = 0;
            while (j < buf.size() && digit(buf[j]) && len < 4) ++j, ++len;
            if (len == 0 || len > 3) { ok = false; break; }
            ++parts;
            if (j < buf.size() && buf[j] == '.' && parts < 3) { ++j; continue; }
            break;
        }
        if (!ok || parts != 3 || (j < buf.size() && (digit(buf[j]) || buf[j] == '.'))) continue;
        std::string v = buf.substr(i, j - i);
        if (v.rfind("0.0.", 0) == 0) continue;
        size_t from = i > 32 ? i - 32 : 0;
        std::string before = ToLower(buf.substr(from, i - from));
        int w = 1;
        if ((!repo.empty() && before.find(repo) != std::string::npos) || before.find("online") != std::string::npos ||
            before.find("version") != std::string::npos || before.find("launcher v") != std::string::npos)
            w = 10;
        score[v] += w;
        i = j;
    }
    std::string best;
    int bestScore = 1;  // a single loose hit is not enough
    for (const auto& kv : score)
        if (kv.second > bestScore) best = kv.first, bestScore = kv.second;
    return best;
}

std::mutex g_cacheLock;

std::string LatestRelease(const std::string& repo) {
    std::lock_guard<std::mutex> lock(g_cacheLock);
    std::wstring path = util::DataDir() + L"\\cache\\releases.txt";
    std::string text = util::ReadFile(path);
    long long now = (long long)std::time(nullptr);
    // lines: repo<TAB>unix time<TAB>tag
    std::string out, keep;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        size_t t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
        if (t1 == std::string::npos || t2 == std::string::npos) continue;
        if (line.substr(0, t1) == repo) {
            long long when = std::atoll(line.substr(t1 + 1, t2 - t1 - 1).c_str());
            if (now - when < 15 * 60) return line.substr(t2 + 1);
            continue;
        }
        keep += line + "\n";
    }
    std::string body;
    if (!util::HttpsGet(L"api.github.com", L"/repos/patatties/" + util::W(repo) + L"/releases?per_page=5", body)) {
        util::Log("github: geen antwoord voor " + repo);
        return {};
    }
    size_t k = body.find("\"tag_name\"");
    if (k != std::string::npos) {
        size_t q1 = body.find('"', body.find(':', k) + 1), q2 = body.find('"', q1 + 1);
        if (q1 != std::string::npos && q2 != std::string::npos) out = body.substr(q1 + 1, q2 - q1 - 1);
    }
    if (!out.empty() && (out[0] == 'v' || out[0] == 'V')) out.erase(0, 1);
    keep += repo + "\t" + std::to_string(now) + "\t" + out + "\n";
    util::WriteFile(path, keep);
    return out;
}

}  // namespace

std::vector<Game> Scan(const std::wstring& folder) {
    std::vector<Game> out;
    // Layout: TwoFly.exe on top, the games in Games\ (also one folder deeper: Games\CoD4 MW Online\*.exe).
    // The old layout (games next to TwoFly.exe, or one folder down) keeps working.
    ScanDir(out, folder + L"\\Games", 2, false);
    ScanDir(out, folder, 1, true);
    std::stable_sort(out.begin(), out.end(), [](const Game& a, const Game& b) {
        if (!!a.profile != !!b.profile) return a.profile != nullptr;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

std::wstring MyGames() {
    wchar_t test[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_PROFILE_ROOT", test, MAX_PATH);
    if (n && n < MAX_PATH) return std::wstring(test, n);
    std::wstring d = util::DataDir();
    return d.substr(0, d.find_last_of(L'\\'));
}

bool LooksLikeVersion(const std::string& v) {
    if (v.empty() || v.size() > 20 || !isdigit((unsigned char)v[0])) return false;
    for (char c : v)
        if (!isdigit((unsigned char)c) && c != '.') return false;
    return v.find('.') != std::string::npos;
}

void ReadVersions(Game& g) {
    if (!g.cloudOnly) g.localVersion = ScanVersion(g);
    if (g.profile && g.profile->versionFile) {
        std::string v = util::ReadFile(MyGames() + L"\\" + g.profile->versionFile);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
        if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
        if (LooksLikeVersion(v)) g.localVersion = v;
    }
    if (g.profile && g.profile->updateDir) {
        // A downloaded update the game applies at start: newer than what the exe carries.
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((MyGames() + L"\\" + g.profile->updateDir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                std::string v = util::N(fd.cFileName);
                if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && LooksLikeVersion(v) &&
                    CompareVersions(v, g.localVersion) > 0)
                    g.localVersion = v;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    // Exact: what the game's own launcher would run (version in the exe's archive, kept updates, CoD2's mod folder).
    std::string exact = gameupdate::LocalVersion(g);
    if (!exact.empty()) g.localVersion = exact;
    if (g.profile) g.updateBlock = gameupdate::Blocker(g);
    if (g.profile) g.latestVersion = LatestRelease(g.profile->repo);
}

int CompareVersions(const std::string& a, const std::string& b) {
    const char *p = a.c_str(), *q = b.c_str();
    for (int i = 0; i < 4; ++i) {
        long x = std::strtol(p, const_cast<char**>(&p), 10), y = std::strtol(q, const_cast<char**>(&q), 10);
        if (x != y) return x < y ? -1 : 1;
        if (*p == '.') ++p;
        if (*q == '.') ++q;
    }
    return 0;
}

HANDLE Launch(const Game& g, const std::wstring& args, const std::vector<std::pair<std::wstring, std::wstring>>& env,
              HANDLE job) {
    std::wstring dir = g.exe.substr(0, g.exe.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + g.exe + L"\"";
    if (!args.empty()) cmd += L" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    // Each game sets its own SteamAppId; ours must not leak into it.
    SetEnvironmentVariableW(L"SteamAppId", nullptr);
    SetEnvironmentVariableW(L"SteamGameId", nullptr);
    for (const auto& e : env) SetEnvironmentVariableW(e.first.c_str(), e.second.c_str());
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi);
    DWORD err = GetLastError();
    for (const auto& e : env) SetEnvironmentVariableW(e.first.c_str(), nullptr);
    if (!ok) {
        util::Log("start mislukt (" + std::to_string(err) + "): " + util::N(cmd));
        return nullptr;
    }
    if (job && !AssignProcessToJobObject(job, pi.hProcess))
        util::Log("job: toewijzen mislukt (" + std::to_string(GetLastError()) + "), alleen het eerste proces wordt gevolgd");
    ResumeThread(pi.hThread);
    std::string envText;
    for (const auto& e : env) envText += " " + util::N(e.first) + "=" + (e.first.find(L"PASS") != std::wstring::npos ? "***" : util::N(e.second));
    std::string shown = util::N(cmd);  // no passwords in the log (it can be sent as feedback)
    for (const char* key : {"password ", "password \""}) {
        size_t p = 0;
        while ((p = shown.find(key, p)) != std::string::npos) {
            size_t a = p + std::strlen(key), b = shown.find_first_of(" \"", a);
            shown.replace(a, (b == std::string::npos ? shown.size() : b) - a, "***");
            p = a;
        }
    }
    util::Log("gestart: " + shown + envText);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

}  // namespace games

namespace games {

namespace {

// Quotes for the game's own command line parser: no quotes or ';' inside a value (the Quake 3 parser of
// CoD cannot escape them).
std::wstring Clean(std::wstring s) {
    std::wstring out;
    for (wchar_t c : s)
        if (c != L'"' && c != L';' && c != L'\\' && c >= 32) out.push_back(c);
    size_t a = out.find_first_not_of(L' ');
    if (a == std::wstring::npos) return {};
    return out.substr(a, out.find_last_not_of(L' ') - a + 1);
}

std::wstring Q(const std::wstring& s) { return L"\"" + Clean(s) + L"\""; }

std::wstring Val(const HostValues& v, const char* k) {
    auto it = v.find(k);
    return it == v.end() ? std::wstring() : it->second;
}

}  // namespace

const HostForm& HostFormFor(const std::string& id) {
    static std::map<std::string, HostForm> forms = [] {
        std::map<std::string, HostForm> f;
        HostForm cod4;
        cod4.name = cod4.map = cod4.type = cod4.max = cod4.pass = true;
        cod4.maps = {{L"mp_convoy", L"Ambush"},       {L"mp_backlot", L"Backlot"},     {L"mp_bloc", L"Bloc"},
                     {L"mp_bog", L"Bog"},             {L"mp_broadcast", L"Broadcast"}, {L"mp_carentan", L"Chinatown"},
                     {L"mp_countdown", L"Countdown"}, {L"mp_crash", L"Crash"},         {L"mp_creek", L"Creek"},
                     {L"mp_crossfire", L"Crossfire"}, {L"mp_citystreets", L"District"}, {L"mp_farm", L"Downpour"},
                     {L"mp_killhouse", L"Killhouse"}, {L"mp_overgrown", L"Overgrown"}, {L"mp_pipeline", L"Pipeline"},
                     {L"mp_shipment", L"Shipment"},   {L"mp_showdown", L"Showdown"},   {L"mp_strike", L"Strike"},
                     {L"mp_vacant", L"Vacant"},       {L"mp_cargoship", L"Wet Work"},  {L"mp_crash_snow", L"Winter Crash"}};
        cod4.types = {{L"war", L"Team Deathmatch"}, {L"dm", L"Free-for-all"},      {L"dom", L"Domination"},
                      {L"sd", L"Search and Destroy"}, {L"sab", L"Sabotage"},       {L"koth", L"Headquarters"}};
        cod4.maxes = {2, 4, 6, 8, 10, 12, 14, 16, 18, 24, 32};
        cod4.defaultMax = 12;
        cod4.netEnabled = true;  // remembered, but CoD4 always hosts on LAN and Steam (see HostNetNote)
        f["cod4"] = cod4;

        HostForm cod2;
        cod2.name = cod2.map = cod2.type = cod2.max = cod2.pass = true;
        cod2.netEnabled = cod2.whoEnabled = true;
        cod2.maps = {{L"mp_breakout", L"Villers-Bocage"}, {L"mp_brecourt", L"Brecourt"},
                     {L"mp_burgundy", L"Burgundy"},       {L"mp_carentan", L"Carentan"},
                     {L"mp_dawnville", L"St. Mere Eglise"}, {L"mp_decoy", L"El Alamein"},
                     {L"mp_downtown", L"Moscow"},         {L"mp_farmhouse", L"Beltot"},
                     {L"mp_harbor", L"Rostov"},           {L"mp_leningrad", L"Leningrad"},
                     {L"mp_matmata", L"Matmata"},         {L"mp_railyard", L"Stalingrad"},
                     {L"mp_rhine", L"Wallendar"},         {L"mp_toujane", L"Toujane"},
                     {L"mp_trainstation", L"Caen"}};
        cod2.types = {{L"tdm", L"Team Deathmatch"}, {L"dm", L"Deathmatch"}, {L"sd", L"Search and Destroy"},
                      {L"ctf", L"Capture the Flag"}, {L"hq", L"Headquarters"}};
        cod2.maxes = {2, 4, 6, 8, 10, 12, 16, 20, 24, 32, 48, 64};
        cod2.defaultMax = 16;
        f["cod2"] = cod2;

        HostForm gta2;
        gta2.pass = true;
        gta2.netEnabled = gta2.whoEnabled = true;
        gta2.note = L"GTA2 opent meteen zijn host-lobby. Map, speltype, politie, tijd en bots kies je daar "
                    L"(of vooraf in GTA2 Manager); je spelersnaam is de servernaam.";
        f["gta2"] = gta2;

        HostForm dr;
        dr.note = L"Nu: kies in de game Multiplayer en \"Initialize A New Game\".";
        f["deathrally"] = dr;
        HostForm gen;
        gen.note = L"Nu: kies in de game Multiplayer en maak daar een game aan.";
        f["generals"] = gen;
        HostForm fifa;
        fifa.name = true;
        fifa.netEnabled = fifa.whoEnabled = true;
        fifa.note = L"FIFA 98 opent meteen de lobby van je wedstrijd; de naam is je spelersnaam. Een wachtwoord "
                    L"kent FIFA 98 niet. Werkt vanaf FIFA 98 Online 0.3.0.";
        f["fifa98"] = fifa;

        // Every game: the same Netwerk and Wie mag joinen lists; what a game cannot do yet is marked.
        for (auto& kv : f) {
            HostForm& h = kv.second;
            h.nets = {{L"lan", L"LAN"}, {L"steam", L"Steam"}};
            bool invite = false;  // no game can host invite-only from TwoFly yet
            h.whos = {{L"all", L"Iedereen"},
                      {L"friends", L"Alleen vrienden"},
                      {L"invite", invite ? L"Alleen op uitnodiging" : L"Alleen op uitnodiging (kan nog niet)", invite}};
        }
        return f;
    }();
    static const HostForm none;
    auto it = forms.find(id);
    return it == forms.end() ? none : it->second;
}

int Gta2Protocol() {
    std::string raw = util::ReadFile(MyGames() + L"\\GTA2\\gta2-settings.ini");
    std::string text;
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {  // UTF-16 LE (regedit 5)
        for (size_t i = 2; i + 1 < raw.size(); i += 2) text.push_back(raw[i + 1] ? '?' : raw[i]);
    } else {
        text = raw;
    }
    for (auto& c : text) c = (char)std::tolower((unsigned char)c);
    // "protocol_selected"=dword:00000001 under [...\GTA2\Network]
    size_t net = text.find("\\gta2\\network]");
    size_t k = text.find("\"protocol_selected\"", net == std::string::npos ? 0 : net);
    if (k == std::string::npos) return -1;
    size_t d = text.find("dword:", k);
    size_t eol = text.find('\n', k);
    if (d == std::string::npos || (eol != std::string::npos && d > eol)) return -1;
    long v = std::strtol(text.c_str() + d + 6, nullptr, 16);
    return v >= 0 && v <= 2 ? (int)v : -1;
}

std::wstring HostNetNote(const std::string& id, const std::wstring& net, const std::wstring& who) {
    bool lan = net == L"lan";
    if (id == "cod4")
        return L"CoD4 host altijd op LAN en Steam (openbaar), wat je hier ook kiest, tot de CoD4-launcher dit "
               L"vanaf de opdrachtregel ondersteunt.";
    if (id == "cod2")
        return lan ? L"Alleen LAN: je game staat niet op Steam." : L"Alleen op uitnodiging kan CoD2 nog niet.";
    if (id == "gta2") {
        static const wchar_t* names[] = {L"LAN", L"Steam (iedereen)", L"Steam (alleen vrienden)"};
        int want = lan ? 0 : (who == L"friends" ? 2 : 1);
        int cur = Gta2Protocol();
        if (cur < 0)
            return L"GTA2 host via de verbinding die je het laatst in GTA2 zelf koos (gta2-settings.ini niet gevonden).";
        if (cur == want)
            return std::wstring(L"GTA2 host via ") + names[cur] + L": zo staat het nu in GTA2.";
        return std::wstring(L"GTA2 host nog via ") + names[cur] + L". Kies " + names[want] +
               L" een keer in GTA2 zelf (Network game), tot GTA2 dit vanaf TwoFly ondersteunt.";
    }
    const Profile* p = ById(id);
    if (!p) return {};
    if (id == "fifa98")
        return lan ? L"Alleen LAN: je wedstrijd staat niet op Steam." : L"Alleen op uitnodiging kan FIFA 98 nog niet.";
    std::wstring short_ = id == "deathrally" ? L"Death Rally" : id == "generals" ? L"Generals" : p->name;
    return L"Komt zodra " + short_ + L" hosten vanaf TwoFly ondersteunt.";
}

void HostCommand(const Profile& p, const HostValues& v, std::wstring* args, Env* env) {
    std::string id = p.id;
    args->clear();
    env->clear();
    std::wstring name = Clean(Val(v, "name")), pass = Clean(Val(v, "pass"));
    if (id == "cod4" || id == "cod2") {
        if (id == "cod4") *args = L"--play +set sv_punkbuster 0";
        if (id == "cod2")  // LAN or Steam only: no fixed port, no public-internet server settings
            *args = std::wstring(L"--no-prelauncher ") + (Val(v, "net") == L"lan" ? L"--lan" : L"--steam");
        if (!name.empty()) *args += L" +set sv_hostname " + Q(name);
        if (!Val(v, "type").empty()) *args += L" +set g_gametype " + Clean(Val(v, "type"));
        if (!Val(v, "max").empty()) *args += L" +set sv_maxclients " + Clean(Val(v, "max"));
        if (!pass.empty()) *args += L" +set g_password " + Q(pass);
        if (id == "cod2") {
            bool lan = Val(v, "net") == L"lan";
            *args += std::wstring(L" +set steam_host ") + (lan ? L"0" : L"1");
            *args += std::wstring(L" +set steam_friendsonly ") + (!lan && Val(v, "who") == L"friends" ? L"1" : L"0");
        }
        *args += L" +map " + Clean(Val(v, "map"));
        return;
    }
    if (id == "gta2") {
        *args = L"-N";
        env->push_back({L"GTA2_NET_AUTO", L"host"});
        if (!pass.empty()) env->push_back({L"GTA2_NET_PASS", pass});
        return;
    }
    if (id == "fifa98") {  // FIFA 98 Online 0.3.0+: -host lan|steam -who all|friends -name <name>
        bool lan = Val(v, "net") == L"lan";
        *args = std::wstring(L"-host ") + (lan ? L"lan" : L"steam");
        if (!lan) *args += std::wstring(L" -who ") + (Val(v, "who") == L"friends" ? L"friends" : L"all");
        if (!name.empty()) *args += L" -name " + Q(name);
        return;
    }
    *args = p.hostArgs ? p.hostArgs : L"";
}

bool AddressJoin(const Profile& p, const std::string& address, const std::wstring& password, std::wstring* args,
                 Env* env) {
    std::string id = p.id;
    args->clear();
    env->clear();
    std::wstring addr = util::W(address), pass = Clean(password);
    if (id == "cod4" || id == "cod2") {
        if (id == "cod4") *args = L"--play ";
        if (!pass.empty()) *args += L"+set password " + Q(pass) + L" ";
        *args += L"+connect " + Clean(addr);
        return true;
    }
    if (id == "gta2") {
        std::wstring host = addr.substr(0, addr.find(L':'));
        *args = L"-N";
        env->push_back({L"GTA2_NET_AUTO", L"join"});
        env->push_back({L"GTA2_NET_JOIN", L"lan:" + host});
        return true;
    }
    if (id == "fifa98") {  // FIFA 98 Online 0.3.0+ (no passwords in FIFA 98)
        *args = L"-join lan:" + Clean(addr.substr(0, addr.find(L':')));
        return true;
    }
    *args = p.playArgs ? p.playArgs : L"";
    return false;
}

}  // namespace games
